// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <unordered_map>
#include <optional>
#include <span>
#include <stdexcept>
#include <vector>

namespace frontier {
constexpr unsigned queues = 3;
using Values = std::array<uint64_t, queues>;
enum class Queue : unsigned { direct, compute, copy };
enum class Access { read, write };
struct Resource { uint64_t id, generation; };
struct Use { Resource resource; Access access; };
struct Ticket { Queue queue; uint64_t value; };
struct Plan { Ticket signal; Values waits{}; };
enum class Result { submitted, busy, invalid, poisoned };
struct Outcome { Result result; std::optional<Plan> plan; };

inline unsigned index(Queue q) { return static_cast<unsigned>(q); }
class Scheduler {
    struct Record {
        uint64_t generation, bytes;
        Values readers{}, last{};
        std::optional<Ticket> writer;
        uint64_t staging_epoch = 0;
        size_t staging_index = 0;
        bool retiring = false;
    };
    struct Staged { Record* record; Access access; };
    std::unordered_map<uint64_t, Record> resources_;
    std::vector<Staged> staged_;
    uint64_t epoch_ = 0;
    size_t resource_limit_;
    Values sent_{}, completed_{};
    // Per-ticket causal closure, stored in fixed-size rings bounded by
    // each queue's admission limit. A later ticket must never stand in
    // for an older dependency that did not actually cover that work.
    std::array<std::vector<Values>, queues> causal_;
    std::array<Values, queues> tail_{}, waited_{};
    Values limits_;
    bool reduce_waits_;
    static void merge(Values& into, const Values& from) {
        for(unsigned p=0;p<queues;++p) into[p]=std::max(into[p],from[p]);
    }
    const Values& clock(unsigned q,uint64_t ticket) const {
        return causal_[q][static_cast<size_t>((ticket-1)%limits_[q])];
    }
    uint64_t budget_, bytes_ = 0, generation_ = 0;
    bool poisoned_ = false;
public:
    explicit Scheduler(Values limits, uint64_t budget, size_t resource_limit = 65536,
                       bool reduce_waits = true)
        : resource_limit_(resource_limit), limits_(limits), reduce_waits_(reduce_waits), budget_(budget) {
        if (!budget || !resource_limit || std::any_of(limits.begin(), limits.end(),
            [](auto n){return n == 0 || n > 65536;}))
            throw std::invalid_argument("invalid admission limit");
        for(unsigned q=0;q<queues;++q) causal_[q].resize(static_cast<size_t>(limits_[q]));
        // Small common workloads are allocation-free from the first submit.
        staged_.reserve(std::min<size_t>(resource_limit, 64));
    }
    Scheduler(const Scheduler&) = delete;
    Scheduler& operator=(const Scheduler&) = delete;
    Scheduler(Scheduler&&) = delete;
    Scheduler& operator=(Scheduler&&) = delete;
    std::optional<Resource> register_resource(uint64_t id, uint64_t bytes) {
        if (poisoned_ || !id || !bytes || resources_.contains(id) ||
            resources_.size() >= resource_limit_ ||
            bytes > budget_ - bytes_ || generation_ == UINT64_MAX) return {};
        const auto generation = generation_ + 1;
        resources_.emplace(id, Record{generation, bytes, {}, {}, {}});
        generation_ = generation; bytes_ += bytes;
        return Resource{id, generation};
    }
    // Close a handle to future submissions immediately, but preserve
    // all outstanding hazards and its byte reservation until retirement.
    bool defer_retire(Resource r) {
        auto it=resources_.find(r.id);
        if(poisoned_ || it==resources_.end() || it->second.generation!=r.generation ||
           it->second.retiring) return false;
        it->second.retiring=true;
        return true;
    }
    bool retire(Resource r) {
        auto it = resources_.find(r.id);
        if (poisoned_ || it == resources_.end() || it->second.generation != r.generation) return false;
        for (unsigned q = 0; q < queues; ++q)
            if (it->second.last[q] > completed_[q]) return false;
        bytes_ -= it->second.bytes;
        resources_.erase(it);
        return true;
    }
    // Only accept a complete, consistent snapshot of actual native fences.
    // UINT64_MAX is D3D12's device-loss sentinel, never a completion.
    bool observe(Values done) {
        if (poisoned_) return false;
        for (unsigned q = 0; q < queues; ++q) {
            if (done[q] == UINT64_MAX || done[q] < completed_[q] || done[q] > sent_[q]) {
                poisoned_ = true; return false;
            }
        }
        completed_ = done;
        return true;
    }
    uint64_t bytes() const { return bytes_; }
    Values sent() const { return sent_; }
    Values completed() const { return completed_; }
    bool poisoned() const { return poisoned_; }
    // Single-owner scheduler: backend runs synchronously on the submitting
    // thread, must not reenter. false or exception poisons the scheduler:
    // it may have partially enqueued a wait, list or signal.
    template<class Backend>
    Outcome submit(Queue queue, std::span<const Use> uses,
                   std::span<const Ticket> dependencies, Backend&& backend) {
        if (poisoned_) return {Result::poisoned, {}};
        const unsigned q = index(queue);
        if (q >= queues || sent_[q] >= UINT64_MAX - 1) return {Result::invalid, {}};
        if (sent_[q] - completed_[q] >= limits_[q]) return {Result::busy, {}};
        // Normalize in one pass, reusing scratch rather than allocating a
        // tree node per resource per submission. Hash table references stay
        // stable and no registration or retirement can run during submit.
        // Epoch tags are temporary only; an invalid submission commits no
        // hazard, fence or resource lifetime state.
        staged_.clear();
        if (epoch_ == UINT64_MAX) {
            for (auto& entry : resources_) entry.second.staging_epoch = 0;
            epoch_ = 0;
        }
        ++epoch_;
        for (auto use : uses) {
            auto it = resources_.find(use.resource.id);
            if (it == resources_.end() || it->second.generation != use.resource.generation ||
                it->second.retiring ||
                (use.access != Access::read && use.access != Access::write)) return {Result::invalid, {}};
            auto& record = it->second;
            if (record.staging_epoch != epoch_) {
                record.staging_index = staged_.size();
                staged_.push_back({&record, use.access});
                record.staging_epoch = epoch_;
            } else if (use.access == Access::write) {
                staged_[record.staging_index].access = Access::write;
            }
        }
        Values needs{};
        auto add = [&](Ticket ticket) {
            const unsigned p = index(ticket.queue);
            needs[p] = std::max(needs[p], ticket.value);
        };
        for (auto ticket : dependencies) {
            const unsigned p = index(ticket.queue);
            if (p >= queues || !ticket.value || ticket.value > sent_[p]) return {Result::invalid, {}};
            add(ticket);
        }
        for (auto [record, access] : staged_) {
            const auto& r = *record;
            if (r.writer) add(*r.writer);
            if (access == Access::write)
                for (unsigned p = 0; p < queues; ++p) needs[p] = std::max(needs[p], r.readers[p]);
        }
        Plan plan{{queue, sent_[q] + 1}, {}};
        Values covered=reduce_waits_?tail_[q]:waited_[q];
        merge(covered,completed_);
        for (unsigned p = 0; p < queues; ++p)
            if (p != q && needs[p] > covered[p]) plan.waits[p] = needs[p];
        if (reduce_waits_) {
            // If waiting for B necessarily orders A, remove A's explicit
            // wait. Tickets form an acyclic graph (only older signals may
            // be dependencies), so mutual coverage is impossible.
            for(unsigned p=0;p<queues;++p) if(plan.waits[p]) {
                for(unsigned other=0;other<queues;++other) {
                    if(other!=p && plan.waits[other] &&
                       clock(other,plan.waits[other])[p]>=plan.waits[p]) {
                        plan.waits[p]=0;
                        break;
                    }
                }
            }
        }
        Values closure=tail_[q];
        merge(closure,completed_);
        for(unsigned p=0;p<queues;++p) if(plan.waits[p]) merge(closure,clock(p,plan.waits[p]));
        closure[q]=plan.signal.value;
        try {
            if (!backend(plan)) { poisoned_ = true; return {Result::poisoned, {}}; }
        } catch (...) { poisoned_ = true; throw; }
        // All potentially allocating work happened before backend submission.
        for (auto [record, access] : staged_) {
            auto& r = *record;
            r.last[q] = plan.signal.value;
            if (access == Access::write) {
                r.writer = plan.signal;
                r.readers = {};
            } else r.readers[q] = plan.signal.value;
        }
        for (unsigned p = 0; p < queues; ++p) waited_[q][p] = std::max(waited_[q][p], plan.waits[p]);
        causal_[q][static_cast<size_t>((plan.signal.value-1)%limits_[q])]=closure;
        tail_[q]=closure;
        sent_[q] = plan.signal.value;
        return {Result::submitted, plan};
    }
};
}
