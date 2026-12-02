# Pipeline compilation isolation

Default PSO completion now wakes only its own waiters, preserving existing wait budgets and retry semantics. Reserve one general worker on 2–11 workers, two on 12 or more, with the existing explicit VICTORY_PIPELINE_KEEP_FREE override. This trades speculative prewarm throughput for demand responsiveness.

Cache writes are coalesced onto a single lower-priority writer with a bounded two-bit mailbox. Existing throttling and shutdown serialization remain, and spawn failure falls back to synchronous saves. Driver serialization can still hold shared locks. Memory overhead includes a completion pair per pending PSO. The changes target cold-cache stalls; they are not proof of higher steady-state FPS.
