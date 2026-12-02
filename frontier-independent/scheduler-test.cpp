// SPDX-License-Identifier: GPL-3.0-or-later
#include "scheduler.hpp"
#include <cassert>
#include <iostream>
#include <random>
using namespace frontier;
int main() {
    Scheduler s({4,4,4}, 1024);
    auto a = *s.register_resource(1, 512);
    auto b = *s.register_resource(2, 512);
    assert(!s.register_resource(3, 1));
    auto ok = [](const Plan&){return true;};
    auto submit = [&](Queue q, std::initializer_list<Use> uses) {
        return s.submit(q, {uses.begin(),uses.size()}, {}, ok);
    };
    assert(submit(Queue::copy, {{a,Access::write}}).result == Result::submitted);
    auto c = submit(Queue::compute, {{a,Access::read},{b,Access::write}});
    assert(c.plan->waits[2] == 1);
    auto d = submit(Queue::direct, {{a,Access::read},{b,Access::read}});
    assert(d.plan->waits[1] == 1 && d.plan->waits[2] == 0);
    auto e = submit(Queue::copy, {{a,Access::read},{a,Access::write}});
    assert(e.plan->waits[0] == 1 && e.plan->waits[1] == 0);
    assert(!s.retire(a));
    assert(s.observe(s.sent()));
    assert(s.retire(a));
    auto newer = *s.register_resource(1, 512);
    assert(newer.generation != a.generation);
    assert(submit(Queue::copy, {{a,Access::write}}).result == Result::invalid);
    assert(s.bytes() == 1024);
    Scheduler cap({1,1,1}, 10);
    assert(cap.submit(Queue::direct, {}, {}, ok).result == Result::submitted);
    assert(cap.submit(Queue::direct, {}, {}, ok).result == Result::busy);
    assert(cap.observe({1,0,0}));
    assert(cap.submit(Queue::direct, {}, {}, [](const Plan&){return false;}).result == Result::poisoned);
    assert(cap.submit(Queue::copy, {}, {}, ok).result == Result::poisoned);
    Scheduler bounded({4,4,4}, 100, 2);
    auto x = *bounded.register_resource(9, 1);
    auto y = *bounded.register_resource(10, 1);
    assert(!bounded.register_resource(11, 1));
    const Use duplicates[] = {{x,Access::read},{x,Access::write},{y,Access::read}};
    const Ticket future{Queue::compute,1};
    bool called = false;
    assert(bounded.submit(Queue::direct,duplicates,std::span(&future,1),[&](const Plan&){
        called=true;return true;
    }).result==Result::invalid);
    assert(!called && bounded.sent()==Values{});
    assert(bounded.submit(Queue::direct,duplicates,{},ok).result==Result::submitted);
    const Use read_x{x,Access::read};
    auto next=bounded.submit(Queue::compute,std::span(&read_x,1),{},ok);
    assert(next.plan->waits[0]==1);
    assert(!bounded.retire(x));
    assert(bounded.observe(bounded.sent()));
    assert(bounded.retire(x));
    assert(bounded.register_resource(11,1));
    Scheduler deferred({2,2,2},64);
    auto retired=*deferred.register_resource(1,64);
    Use write_retired{retired,Access::write};
    assert(deferred.submit(Queue::copy,std::span(&write_retired,1),{},ok).result==Result::submitted);
    assert(deferred.defer_retire(retired));
    assert(!deferred.defer_retire(retired));
    assert(!deferred.retire(retired));
    assert(deferred.bytes()==64 && !deferred.register_resource(2,1));
    assert(deferred.submit(Queue::direct,std::span(&write_retired,1),{},ok).result==Result::invalid);
    assert(deferred.observe({0,0,1}));
    assert(deferred.retire(retired) && deferred.bytes()==0);
    assert(deferred.register_resource(1,64)->generation!=retired.generation);
    Scheduler exception({1,1,1},10);
    try {
        exception.submit(Queue::direct,{},{},[](const Plan&)->bool{throw std::runtime_error("backend");});
        assert(false);
    } catch(const std::runtime_error&) {}
    assert(exception.poisoned());
    Scheduler lost({1,1,1}, 10);
    assert(!lost.observe({0,UINT64_MAX,0}) && lost.poisoned());
    // Randomized dependency oracle: each conflicting previous operation
    // must be ordered transitively before this one, with queue FIFO edges.
    // An older compute ticket must not inherit the dependencies of a
    // newer compute ticket. Independent waits must both remain.
    Scheduler exact({2,2,2},64);
    auto c1=exact.submit(Queue::compute,{},{},ok).plan->signal;
    auto p1=exact.submit(Queue::copy,{},{},ok).plan->signal;
    auto c2=exact.submit(Queue::compute,{},std::span(&p1,1),ok).plan->signal;
    Ticket old_deps[]={c1,p1};
    auto separate=exact.submit(Queue::direct,{},old_deps,ok);
    assert(separate.plan->waits[1]==1 && separate.plan->waits[2]==1);
    assert(exact.observe(exact.sent()));
    // Repeated ring wraps: completion makes old dependencies safe.
    for(unsigned i=0;i<1000;++i) {
        auto a1=exact.submit(Queue::copy,{},std::span(&c2,1),ok);
        assert(a1.result==Result::submitted && a1.plan->waits==Values{});
        auto b1=exact.submit(Queue::compute,{},std::span(&a1.plan->signal,1),ok);
        assert(b1.plan->waits[2]==a1.plan->signal.value);
        Ticket both[]={a1.plan->signal,b1.plan->signal};
        auto d1=exact.submit(Queue::direct,{},both,ok);
        assert(d1.plan->waits[1]==b1.plan->signal.value && d1.plan->waits[2]==0);
        assert(exact.observe(exact.sent()));
    }
    Scheduler model({10000,10000,10000}, 64);
    Scheduler baseline({10000,10000,10000},64,65536,false);
    unsigned reduced_waits=0, legacy_waits=0;
    std::array<Resource, 16> resources{};
    for (unsigned i=0;i<resources.size();++i) {
        resources[i]=*model.register_resource(i+1,4);
        auto old=baseline.register_resource(i+1,4);
        assert(old && old->generation==resources[i].generation);
    }
    struct Node { Use use; Ticket ticket; Values ancestors; };
    std::array<std::vector<Values>, queues> ancestry;
    for (auto& q: ancestry) q.push_back({});
    std::array<std::vector<Node>,16> history;
    std::mt19937 rng(12345);
    for (unsigned i=0;i<4000;++i) {
        auto q=static_cast<Queue>(rng()%queues);
        std::vector<Use> uses;
        for(unsigned n=0, count=1+rng()%8;n<count;++n)
            uses.push_back({resources[rng()%resources.size()],rng()%3==0?Access::write:Access::read});
        auto out=model.submit(q,uses,{},ok);
        assert(out.result==Result::submitted);
        auto plan=*out.plan;
        auto old=baseline.submit(q,uses,{},ok);
        assert(old.result==Result::submitted);
        for(unsigned p=0;p<queues;++p) {
            reduced_waits+=plan.waits[p]!=0;
            legacy_waits+=old.plan->waits[p]!=0;
        }
        auto qi=index(q);
        Values prev=ancestry[qi].back();
        for(unsigned p=0;p<queues;++p) if(plan.waits[p]) {
            auto dep=ancestry[p].at(plan.waits[p]);
            for(unsigned k=0;k<queues;++k) prev[k]=std::max(prev[k],dep[k]);
        }
        for(const auto& u:uses) for(const auto& old:history[u.resource.id-1])
            if(old.use.resource.id==u.resource.id &&
               (old.use.access==Access::write || u.access==Access::write))
                assert(prev[index(old.ticket.queue)]>=old.ticket.value);
        prev[qi]=plan.signal.value;
        ancestry[qi].push_back(prev);
        for(const auto& u:uses) history[u.resource.id-1].push_back({u,plan.signal,prev});
    }
    assert(reduced_waits<legacy_waits);
    std::cout<<"Scheduler: 4000 randomized multi-resource submissions, hazard oracle and admission tests passed\n"
        <<"Cross-queue waits: "<<legacy_waits<<" baseline, "<<reduced_waits<<" reduced\n";
}
