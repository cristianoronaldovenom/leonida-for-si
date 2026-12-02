# Texture streaming registry and bounded upload batches

The opt-in native texture COPY lane indexes outstanding uploads by host texture serial. A reservation marker is registered under the same mutex used by a competing list upload, before staging is published. A failed staging admission removes that marker and wakes waiters. Concurrent list uploads cannot silently overlap an outstanding speculative texture write; a 30-second retirement timeout invokes the existing GPU failure path instead of recording a competing write.

The admission budget covers the larger of guest bytes and actual linear staging bytes. The registry is limited to 1024 outstanding preparations/uploads; existing 32/96 MiB and contention limits remain. Worker batches are FIFO and bounded by 16 MiB or 64 jobs, with a single oversized job allowed to make progress. Worker vectors are reused across batches. Indexed lookup and retirement avoid scanning unrelated work. These caps describe outstanding upload jobs, not all resident staging caches.

No setting is enabled by default. These changes can trade upload latency for safety under contention and do not establish physical GPU FPS. New tests cover size and batch boundaries; prior native upload tests remain in the workspace suite.
