# Production-candidate upload staging

This overlay changes the live default submission-owned upload path in the pinned native renderer. The spare pool is size-ordered, uses binary best-fit search and maintains byte accounting incrementally. The memory cap and existing pressure trim selection rules remain. Buffer lifetimes still end only at the original retirement points.

Deferred driver releases use a two-slot nonblocking queue with a 256 MiB combined pending-byte cap (including the active release). Critical commit pressure, oversized batches and saturated or unavailable workers release synchronously outside the pool mutex. This bounds the asynchronous backlog, not total GPU or host memory, and synchronous fallback can increase frame latency. Concurrent readers of one upload snapshot now wait for the same copy completion instead of seeing an empty pending slot during another caller's join.

Build and validation receipts include the exact parent commit and new overlay hash. The build requires clean tracked source at start and before receipt publication; CI checks receipt provenance against its checkout. Avoid running multiple builds in the same checkout simultaneously. The added tests exercise pool selection and cap accounting against a reference implementation, pressure trim and overflow-safe admission.

Release qualification remains pending physical GPU tests. Windows CI and WARP are necessary, not proof of displayed FPS, visual accuracy, or stability on real hardware. Run the paired comparison protocol and independently collect actual displayed frame timing, peak RAM/VRAM, and visual/stability evidence on matched hardware and workload. Do not mark this a production release without those results.
