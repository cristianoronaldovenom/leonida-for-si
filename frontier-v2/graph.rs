// SPDX-License-Identifier: GPL-3.0-or-later
//! Frontier V2 queue dependency model. No driver calls, no command reordering.
//! Queue-local fence values are hypothetical until a native backend implements
//! queue-specific recording. A resource ID must identify the entire alias group;
//! unclassified/aliased operations must use an opaque barrier.
use std::collections::{HashMap, VecDeque};

const N: usize = 3;
const HISTORY_LIMIT: usize = 4096;
const RESOURCE_LIMIT: usize = 8192;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
#[repr(usize)]
pub(crate) enum Queue {
    Direct = 0,
    Compute = 1,
    Copy = 2,
}
impl Queue {
    const ALL: [Self; N] = [Self::Direct, Self::Compute, Self::Copy];
    fn index(self) -> usize { self as usize }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(crate) enum Access {
    // The legacy submission probe cannot distinguish reads yet. This variant
    // is exercised in the standalone model tests and reserved for typed IR.
    #[allow(dead_code)]
    Read,
    Write,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(crate) struct Use {
    pub(crate) resource: usize,
    pub(crate) access: Access,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
struct Ticket {
    queue: Queue,
    value: u64,
}
#[derive(Default)]
struct Hazard {
    writer: Option<Ticket>,
    readers: [u64; N],
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(crate) struct Plan {
    pub(crate) queue: Queue,
    pub(crate) signal: u64,
    pub(crate) waits: [u64; N],
    pub(crate) serialized: bool,
}

#[derive(Default)]
pub(crate) struct Graph {
    sent: [u64; N],
    completed: [u64; N],
    waited: [[u64; N]; N],
    last_number: u64,
    retired_number: u64,
    global: Option<Ticket>,
    resources: HashMap<usize, Hazard>,
    history: VecDeque<(u64, Ticket)>,
}

impl Graph {
    /// Retire a *confirmed contiguous prefix* of submissions. The existing
    /// DIRECT backend supplies its actual completed prefix for shadow analysis.
    /// A future multi-queue backend must obtain it from all real fences.
    pub(crate) fn retire_prefix(&mut self, number: u64) {
        self.retired_number = self.retired_number.max(number.min(self.last_number));
        // Retiring a prefix must still work after old explicit IDs were
        // evicted. The per-queue completion may remain conservative then.
        while self.history.front().is_some_and(|(n, _)| *n <= self.retired_number) {
            if let Some((_, t)) = self.history.pop_front() {
                let q = t.queue.index();
                self.completed[q] = self.completed[q].max(t.value);
            }
        }
    }

    /// Plan one submission in original submission order. Unknown explicit
    /// dependencies, global side effects and resource-table saturation use
    /// a conservative full-queue barrier, not an optimistic no-wait plan.
    pub(crate) fn plan(
        &mut self, number: u64, queue: Queue, uses: &[Use], opaque: bool, after: u64,
    ) -> Option<Plan> {
        if number == 0 || number <= self.last_number || after >= number {
            return None;
        }
        let q = queue.index();
        let signal = self.sent[q].checked_add(1)?;
        let dependency = if after > self.retired_number {
            self.history.iter().find(|(n, _)| *n == after).map(|(_, t)| *t)
        } else {
            None
        };
        let unknown = after > self.retired_number && dependency.is_none();
        let saturated = self.resources.len().saturating_add(uses.len()) > RESOURCE_LIMIT;
        let serialized = opaque || unknown || saturated;
        let mut needs = [0; N];
        let mut add = |ticket: Ticket| {
            let p = ticket.queue.index();
            needs[p] = needs[p].max(ticket.value);
        };
        if let Some(t) = self.global { add(t); }
        if let Some(t) = dependency { add(t); }
        if serialized {
            for queue in Queue::ALL {
                add(Ticket { queue, value: self.sent[queue.index()] });
            }
        } else {
            // Evaluate all accesses before updating any history, including
            // duplicates in a single submission (no self-dependencies).
            for usage in uses {
                if let Some(h) = self.resources.get(&usage.resource) {
                    if let Some(t) = h.writer { add(t); }
                    if usage.access == Access::Write {
                        for queue in Queue::ALL {
                            add(Ticket { queue, value: h.readers[queue.index()] });
                        }
                    }
                }
            }
        }
        let mut waits = [0; N];
        for p in 0..N {
            if p != q && needs[p] > self.completed[p] && needs[p] > self.waited[q][p] {
                waits[p] = needs[p];
                self.waited[q][p] = needs[p];
            }
        }
        let ticket = Ticket { queue, value: signal };
        if serialized {
            // All prior accesses are behind this ticket. Subsequent queues
            // wait on it, so clearing old resource state cannot lose a hazard.
            self.resources.clear();
            self.global = Some(ticket);
        } else {
            for usage in uses {
                let h = self.resources.entry(usage.resource).or_default();
                match usage.access {
                    Access::Read => h.readers[q] = signal,
                    Access::Write => {
                        h.writer = Some(ticket);
                        h.readers = [0; N];
                    }
                }
            }
        }
        self.sent[q] = signal;
        self.last_number = number;
        self.history.push_back((number, ticket));
        if self.history.len() > HISTORY_LIMIT { self.history.pop_front(); }
        Some(Plan { queue, signal, waits, serialized })
    }
}

/// Backpressure for the existing DIRECT submission path. Explicit limits
/// remain authoritative. Adaptive mode never increases the baseline cap.
pub(crate) fn flight_limit(base: usize, adaptive: bool, small: bool, pressured: bool) -> usize {
    let base = base.max(1);
    if !adaptive || !pressured { return base; }
    base.min(if small { 64 } else { 128 })
}

#[cfg(test)]
mod tests {
    use super::*;
    fn r(id: usize) -> Use { Use { resource: id, access: Access::Read } }
    fn w(id: usize) -> Use { Use { resource: id, access: Access::Write } }
    #[test]
    fn readers_overlap_and_writer_waits_for_both() {
        let mut g = Graph::default();
        let a = g.plan(1, Queue::Direct, &[r(5)], false, 0).unwrap();
        let b = g.plan(2, Queue::Compute, &[r(5)], false, 0).unwrap();
        assert_eq!(a.waits, [0; N]);
        assert_eq!(b.waits, [0; N]);
        let c = g.plan(3, Queue::Copy, &[w(5)], false, 0).unwrap();
        assert_eq!(c.waits, [1, 1, 0]);
        assert_eq!(c.queue, Queue::Copy);
        assert_eq!(c.signal, 1);
        assert_eq!(g.plan(4, Queue::Direct, &[r(5)], false, 0).unwrap().waits, [0, 0, 1]);
    }
    #[test]
    fn explicit_waits_deduplicate_and_completed_fences_are_not_waited() {
        let mut g = Graph::default();
        g.plan(1, Queue::Direct, &[w(1)], false, 0).unwrap();
        assert_eq!(g.plan(2, Queue::Compute, &[r(1)], false, 1).unwrap().waits, [1, 0, 0]);
        assert_eq!(g.plan(3, Queue::Compute, &[r(1)], false, 1).unwrap().waits, [0; N]);
        g.retire_prefix(3);
        assert_eq!(g.plan(4, Queue::Copy, &[w(1)], false, 1).unwrap().waits, [0; N]);
    }
    #[test]
    fn global_barrier_orders_old_and_future_queues() {
        let mut g = Graph::default();
        g.plan(1, Queue::Direct, &[w(1)], false, 0).unwrap();
        g.plan(2, Queue::Copy, &[w(2)], false, 0).unwrap();
        let barrier = g.plan(3, Queue::Compute, &[], true, 0).unwrap();
        assert!(barrier.serialized);
        assert_eq!(barrier.waits, [1, 0, 1]);
        assert_eq!(g.plan(4, Queue::Direct, &[r(2)], false, 0).unwrap().waits, [0, 1, 0]);
    }
    #[test]
    fn missing_dependency_and_saturation_do_not_drop_hazards() {
        let mut g = Graph::default();
        g.plan(1, Queue::Copy, &[w(1)], false, 0).unwrap();
        let missing = g.plan(3, Queue::Direct, &[], false, 2).unwrap();
        assert!(missing.serialized);
        assert_eq!(missing.waits, [0, 0, 1]);
        let uses: Vec<_> = (0..=RESOURCE_LIMIT).map(w).collect();
        let saturated = g.plan(4, Queue::Compute, &uses, false, 0).unwrap();
        assert!(saturated.serialized);
        assert_eq!(saturated.waits, [1, 0, 1]);
        assert!(g.resources.is_empty());
        assert_eq!(g.plan(5, Queue::Copy, &[r(1)], false, 0).unwrap().waits, [0, 1, 0]);
    }
    #[test]
    fn invalid_submission_is_rejected_without_mutation() {
        let mut g = Graph::default();
        g.plan(1, Queue::Direct, &[], false, 0).unwrap();
        assert!(g.plan(1, Queue::Copy, &[], false, 0).is_none());
        assert!(g.plan(2, Queue::Copy, &[], false, 2).is_none());
        assert_eq!(g.plan(2, Queue::Copy, &[], false, 1).unwrap().signal, 1);
    }
    #[test]
    fn duplicate_access_does_not_create_self_wait() {
        let mut g = Graph::default();
        assert_eq!(g.plan(1, Queue::Direct, &[w(2), r(2), w(2)], false, 0).unwrap().waits, [0; N]);
        assert_eq!(g.plan(2, Queue::Compute, &[r(2)], false, 0).unwrap().waits, [1, 0, 0]);
    }
    #[test]
    fn adaptive_cap_only_reduces_under_pressure() {
        assert_eq!(flight_limit(256, true, true, true), 64);
        assert_eq!(flight_limit(256, true, false, true), 128);
        assert_eq!(flight_limit(32, true, true, true), 32);
        assert_eq!(flight_limit(256, true, true, false), 256);
        assert_eq!(flight_limit(256, false, true, true), 256);
        assert_eq!(flight_limit(0, true, true, true), 1);
    }
}
