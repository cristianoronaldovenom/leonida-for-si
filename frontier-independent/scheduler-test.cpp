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
    assert(d.plan->waits[1] == 1 && d.plan->waits[2] == 1);
    auto e = submit(Queue::copy, {{a,Access::read},{a,Access::write}});
    assert(e.plan->waits[0] == 1 && e.plan->waits[1] == 1);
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
    Scheduler lost({1,1,1}, 10);
    assert(!lost.observe({0,UINT64_MAX,0}) && lost.poisoned());
    // Randomized dependency oracle: each conflicting previous operation
    // must be ordered transitively before this one, with queue FIFO edges.
    Scheduler model({10000,10000,10000}, 64);
    std::array<Resource, 16> resources{};
    for (unsigned i=0;i<resources.size();++i) resources[i]=*model.register_resource(i+1,4);
    struct Node { Use use; Ticket ticket; Values ancestors; };
    std::array<std::vector<Values>, queues> ancestry;
    for (auto& q: ancestry) q.push_back({});
    std::vector<Node> history;
    std::mt19937 rng(12345);
    for (unsigned i=0;i<4000;++i) {
        auto q=static_cast<Queue>(rng()%queues);
        Use u{resources[rng()%resources.size()],rng()%3==0?Access::write:Access::read};
        auto out=model.submit(q,std::span(&u,1),{},ok);
        assert(out.result==Result::submitted);
        auto plan=*out.plan;
        auto qi=index(q);
        Values prev=ancestry[qi].back();
        for(unsigned p=0;p<queues;++p) if(plan.waits[p]) {
            auto dep=ancestry[p].at(plan.waits[p]);
            for(unsigned k=0;k<queues;++k) prev[k]=std::max(prev[k],dep[k]);
        }
        for(const auto& old:history) if(old.use.resource.id==u.resource.id &&
            (old.use.access==Access::write || u.access==Access::write))
            assert(prev[index(old.ticket.queue)]>=old.ticket.value);
        prev[qi]=plan.signal.value;
        ancestry[qi].push_back(prev);
        history.push_back({u,plan.signal,prev});
    }
    std::cout<<"Scheduler: 4000 randomized submissions, hazard oracle and admission tests passed\n";
}
