// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "scheduler.hpp"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d12.h>
#include <wrl/client.h>
#include <cstdlib>
#include <iostream>
#include <utility>
#include <unordered_set>

namespace frontier::native {
using Microsoft::WRL::ComPtr;
constexpr unsigned slots = 3;
constexpr D3D12_COMMAND_LIST_TYPE types[] = {
    D3D12_COMMAND_LIST_TYPE_DIRECT, D3D12_COMMAND_LIST_TYPE_COMPUTE, D3D12_COMMAND_LIST_TYPE_COPY
};
inline void check(HRESULT hr, const char* where) {
    if (FAILED(hr)) {
        std::cerr << where << " HRESULT=0x" << std::hex << static_cast<uint32_t>(hr) << "\n";
        // Never unwind GPU-owned allocations on an ambiguous submission failure.
        std::exit(1);
    }
}
struct Event {
    HANDLE handle = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    Event() { if (!handle) std::exit(1); }
    ~Event() { CloseHandle(handle); }
    Event(const Event&) = delete;
    Event& operator=(const Event&) = delete;
};
struct Lane {
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12Fence> fence;
    std::array<ComPtr<ID3D12CommandAllocator>,slots> allocator;
    std::array<ComPtr<ID3D12GraphicsCommandList>,slots> list;
    std::array<uint64_t,slots> last{};
    void init(ID3D12Device* device, D3D12_COMMAND_LIST_TYPE type) {
        D3D12_COMMAND_QUEUE_DESC desc{};
        desc.Type = type;
        check(device->CreateCommandQueue(&desc,IID_PPV_ARGS(&queue)), "queue");
        check(device->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&fence)), "fence");
        for (unsigned i=0;i<slots;++i) {
            check(device->CreateCommandAllocator(type,IID_PPV_ARGS(&allocator[i])), "allocator");
            check(device->CreateCommandList(0,type,allocator[i].Get(),nullptr,IID_PPV_ARGS(&list[i])), "list");
            check(list[i]->Close(),"initial close");
        }
    }
    uint64_t completed() const { return fence->GetCompletedValue(); }
    void wait(uint64_t value, Event& event) {
        if (!value) return;
        auto done=completed();
        if (done!=UINT64_MAX && done<value) {
            check(fence->SetEventOnCompletion(value,event.handle),"fence event");
            if (WaitForSingleObject(event.handle,30000)!=WAIT_OBJECT_0) {
                std::cerr<<"Fence timeout\n"; std::exit(1);
            }
        }
        done=completed();
        if (done==UINT64_MAX || done<value) {
            std::cerr<<"Fence incomplete or device lost\n"; std::exit(1);
        }
    }
    ID3D12GraphicsCommandList* reset(unsigned slot) {
        check(allocator[slot]->Reset(),"allocator reset");
        check(list[slot]->Reset(allocator[slot].Get(),nullptr),"list reset");
        return list[slot].Get();
    }
};

// Single-owner native executor. Callers declare ALL hazards (including
// aliases). Registered resources are strongly retained until all native
// fences retire; callers retain other referenced objects (PSOs, descriptor
// heaps, root signatures) until their tickets retire. Recording callbacks
// own resource-state transitions.
class Executor {
    std::array<Lane,queues> lanes_;
    Event event_;
    Scheduler scheduler_;
    ComPtr<ID3D12Device> device_;
    std::unordered_map<uint64_t,ComPtr<ID3D12Resource>> owned_;
    std::unordered_set<ID3D12Resource*> identities_;
    std::vector<Resource> deferred_;
    std::vector<Use> batch_uses_;
    uint64_t gpu_waits_=0, slot_waits_=0, execute_calls_=0, recorded_tasks_=0;
    void release_registered(Resource resource) {
        auto it=owned_.find(resource.id);
        if(it==owned_.end()) std::exit(1);
        identities_.erase(it->second.Get());
        owned_.erase(it);
    }
    void collect_deferred() {
        // Called only after actual progress or when a handle is closed.
        // Swap-removal does not allocate or move COM resources.
        for(size_t i=0;i<deferred_.size();) {
            if(!scheduler_.retire(deferred_[i])) {++i;continue;}
            release_registered(deferred_[i]);
            deferred_[i]=deferred_.back();
            deferred_.pop_back();
        }
    }
public:
    explicit Executor(ID3D12Device* device, uint64_t budget, bool reduce_waits=true)
        : scheduler_({slots,slots,slots},budget,65536,reduce_waits),device_(device) {
        for(unsigned q=0;q<queues;++q) lanes_[q].init(device,types[q]);
    }
    Executor(const Executor&)=delete;
    Executor& operator=(const Executor&)=delete;
    // Normal destruction cannot release outstanding native command lists.
    ~Executor() { drain(); }
    std::optional<Resource> register_resource(uint64_t id,ID3D12Resource* object) {
        if(!id||!object||owned_.contains(id)||identities_.contains(object)) return {};
        // Driver allocation size, rather than logical buffer width.
        // This is a total registered-resource budget, not DXGI residency.
        ComPtr<ID3D12Device> owner;
        if(FAILED(object->GetDevice(IID_PPV_ARGS(&owner)))||owner.Get()!=device_.Get()) return {};
        const auto desc=object->GetDesc();
        const auto allocation=device_->GetResourceAllocationInfo(0,1,&desc);
        if(!allocation.SizeInBytes||allocation.SizeInBytes==UINT64_MAX) return {};
        owned_.emplace(id,ComPtr<ID3D12Resource>(object));
        try {
            identities_.insert(object);
            auto handle=scheduler_.register_resource(id,allocation.SizeInBytes);
            if(handle) return handle;
        } catch(...) {
            identities_.erase(object);
            owned_.erase(id);
            throw;
        }
        identities_.erase(object);
        owned_.erase(id);
        return {};
    }
    bool retire(Resource resource) {
        // An explicitly deferred handle belongs to the collector.
        observe();
        if(!scheduler_.retire(resource)) return false;
        release_registered(resource);
        std::erase_if(deferred_,[&](Resource x){
            return x.id==resource.id && x.generation==resource.generation;
        });
        return true;
    }
    bool defer_retire(Resource resource) {
        observe();
        // Grow tracking memory before changing the scheduler state.
        deferred_.push_back(resource);
        if(!scheduler_.defer_retire(resource)) {
            deferred_.pop_back();
            return false;
        }
        collect_deferred();
        return true;
    }
    size_t pending_retirements() const { return deferred_.size(); }
    uint64_t bytes() const { return scheduler_.bytes(); }
    uint64_t gpu_waits() const { return gpu_waits_; }
    uint64_t slot_waits() const { return slot_waits_; }
    uint64_t execute_calls() const { return execute_calls_; }
    uint64_t recorded_tasks() const { return recorded_tasks_; }
    // Same-queue tasks with no externally visible intermediate fence.
    // All declared hazards are unioned before recording. Dependencies
    // apply to the entire batch; callbacks retain original task order and
    // are responsible for barriers between their own commands.
    template<class Record>
    Outcome submit_batch(Queue queue,std::span<const std::span<const Use>> tasks,
                         std::span<const Ticket> dependencies,Record&& record) {
        constexpr size_t max_tasks=64, max_uses=4096;
        if(tasks.empty()||tasks.size()>max_tasks) return {Result::invalid,{}};
        size_t count=0;
        for(auto task:tasks) {
            if(task.size()>max_uses-count) return {Result::invalid,{}};
            count+=task.size();
        }
        batch_uses_.clear();
        batch_uses_.reserve(count);
        for(auto task:tasks) batch_uses_.insert(batch_uses_.end(),task.begin(),task.end());
        auto result=submit(queue,batch_uses_,dependencies,[&](ID3D12GraphicsCommandList* list){
            for(size_t i=0;i<tasks.size();++i) record(list,i);
        });
        if(result.result==Result::submitted) recorded_tasks_+=tasks.size()-1;
        return result;
    }
    Values sent() const { return scheduler_.sent(); }
    Values observe() {
        Values done{};
        for(unsigned q=0;q<queues;++q) done[q]=lanes_[q].completed();
        const auto before=scheduler_.completed();
        if(!scheduler_.observe(done)) {
            std::cerr<<"Invalid fence snapshot or poisoned execution\n"; std::exit(1);
        }
        if(before!=done && !deferred_.empty()) collect_deferred();
        return done;
    }
    void wait(Ticket ticket) {
        auto q=index(ticket.queue);
        if(q>=queues||ticket.value>scheduler_.sent()[q]) std::exit(1);
        lanes_[q].wait(ticket.value,event_);
        observe();
    }
    void drain() {
        auto sent=scheduler_.sent();
        for(unsigned q=0;q<queues;++q) lanes_[q].wait(sent[q],event_);
        observe();
    }
    template<class Record>
    Outcome submit(Queue queue,std::span<const Use> uses,
                   std::span<const Ticket> dependencies,Record&& record) {
        auto q=index(queue);
        if(q>=queues) return {Result::invalid,{}};
        auto& lane=lanes_[q];
        auto done=observe();
        unsigned slot=static_cast<unsigned>(scheduler_.sent()[q]%slots);
        if(lane.last[slot]>done[q]) {
            ++slot_waits_;
            lane.wait(lane.last[slot],event_);
            observe();
        }
        // All resource/dependency validation happens before recording. The
        // scheduler commits only after successful execution and fence signal.
        auto out=scheduler_.submit(queue,uses,dependencies,[&](const Plan& plan) {
            auto* list=lane.reset(slot);
            std::forward<Record>(record)(list);
            check(list->Close(),"list close");
            for(unsigned p=0;p<queues;++p) if(plan.waits[p]) {
                check(lane.queue->Wait(lanes_[p].fence.Get(),plan.waits[p]),"GPU cross-queue wait");
                ++gpu_waits_;
            }
            ID3D12CommandList* lists[]={list};
            lane.queue->ExecuteCommandLists(1,lists);
            check(lane.queue->Signal(lane.fence.Get(),plan.signal.value),"queue signal");
            lane.last[slot]=plan.signal.value;
            ++execute_calls_;
            ++recorded_tasks_;
            return true;
        });
        return out;
    }
};
}
