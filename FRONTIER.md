# Frontier — build and qualification

Frontier is a build-and-validation layer for the pinned VIctory-NVIDIA source, with one native shader-cache hot-path overlay. It makes no title compatibility or FPS claims. All test steps use source or synthetic fixtures only.

## Requirements

- Native x64 Windows 10/11, Git, Rustup, and Visual Studio Build Tools with Desktop development with C++ and a Windows SDK.
- Upstream recommends 32 GB RAM, SSD, and a recent NVIDIA RTX driver for its runtime. This is not a guarantee. The GTX 1660 Super and non-NVIDIA GPUs are not qualified.

## Reproducible build

From a Git checkout of this branch, in x64 PowerShell:

    .\Frontier-Build.ps1 -Initialize -Validate

Initialize fetches the pinned upstream Git submodule only if missing and installs the exact Rust toolchain from its manifest. Validate runs both upstream Clippy gates and the workspace test suite. All Cargo operations are locked to the upstream Cargo.lock. The script refuses modified or mismatched upstream checkouts and applies the reviewed native shader-cache patch to an isolated temporary Git worktree. The build receipt includes the patch SHA-256; the pinned upstream stays clean.

An optional synthetic device test, on a real Windows GPU, is:

    .\Frontier-Build.ps1 -GpuSmoke

This invokes the existing upstream list_memory smoke example (bounded upload workload), not a title executable. A pass does not establish complete game or shader compatibility. If you want the entire suite and GPU smoke in one receipt, pass both -Validate and -GpuSmoke.

## Output

- frontier-build/x86_64-pc-windows-msvc/release/victory.exe (local build; no title data)
- frontier-build/build-receipt.json (upstream pin, toolchain, SHA-256 and completed checks)

CI runs on Windows and publishes a receipt if all build/test gates pass. GitHub-hosted runners are not real gaming GPU qualification machines. Do not report a passed build until a successful workflow and receipt exist.

## Release acceptance

1. CI: both Clippy gates, workspace tests, release compilation and CLI startup.
2. Hardware: synthetic GPU smoke on each actual PC, then vendor-specific driver and shader model verification.
3. Runtime: separately measure application stability, frame time and VRAM on authorized software only. No title artifacts or derived game data are committed.

The parent repository retains the historical patches for review; they are not used by the Frontier build. Active patches are frontier-patches/shader-cache-prefix.patch and frontier-patches/upstream-lint-fixes.patch. The second addresses the three failures found in Windows CI run 46511808671: two unused diagnostic/reference items and one test-only manual divisibility check. Strict Clippy gates are retained. A fresh run must confirm whether more issues remain. Upstream GPL-3.0-or-later licensing applies to the native code and built executable.

## Performance and hardware integration

The shader-cache overlay prehashes the invariant translator settings once and clones the incremental BLAKE3 state per lookup. The per-GPU and live settings are still appended in their original order; the hash algorithm and cache keys are unchanged. A synthetic Rust regression test covers block and chunk boundaries. This targets CPU overhead during shader cache lookup, not draw throughput; any FPS change must be measured.

`./Frontier-GpuProbe.ps1` runs the upstream device/upscaler probe with synthetic textures; add `-Present` for its optional presentation probe. The required vendor SDK must already be set up according to upstream. Inspect its report; no GPU capability is inferred from a successful exit alone.

`python frontier-frame-metrics.py capture.csv` summarizes the upstream frame CSV (`frame,elapsed_ms,frame_ms,draws`); defaults exclude the first ten seconds and frames below 500 draws, requiring 120 valid samples. It reports base presents, 1% lows and frame-time percentiles, not generated display FPS. Compare the same workload and settings, separately cold/warm, with at least three runs. No title files or captured content should be committed.

Windows CI run 46526837754 passed the synthetic frame metrics self-test but failed at the first Git patch application. The wrapper now enforces LF for patch files and normalizes them to LF before checking or applying; the receipt hashes the normalized bytes. A new CI run is required to verify this fix.

## Render queue integration

`frontier-patches/render-queue.patch` changes the native D3D12 upload and presentation paths. The optional upstream COPY queue selects the smallest sufficient retired bounce buffer rather than arbitrary LIFO selection, tracks retained bytes incrementally, caps free slots at 32 and keeps resource destruction outside the queue mutex when admission fails. It retains the existing 256 MiB cap and DIRECT-fence retirement condition. Present-ahead lists are bounded at eight; when all are busy, the existing synchronous path is used. This is a memory/backpressure improvement, not a guarantee of faster frames. Regression tests cover slot selection and admission; real GPU fence, frame generation, and frame-pacing tests are required before release.

## Adaptive upload recycling

The optional buffer recycler now searches only matching-size entries on the hot path, leaving other COM reference queries and idle eviction to the existing one-second host sweep. On hosts with less than 24 GiB RAM, retained buffers are capped at 256 MiB and 128 objects per kind, versus 1 GiB and 512 objects on other hosts. Under existing host memory pressure, no new pool entries are retained and sole-reference idle resources are retired. Releases are outside the recycler lock. The 100 ms reuse rest remains. These policies are not new FPS measurements. The Windows CI run 46527970084 passed patch application and reached Clippy, exposing one additional existing HLE manual_unwrap_or_default lint; the narrowly scoped equivalent expression is included in upstream-lint-fixes.patch. Fresh validation remains required.

## Present measurement integrity

The new CSV adds an outcome field: accepted (synchronous S_OK), failed (negative HRESULT), status (other successful status), or deferred (worker acceptance is not observable at this call site). The Python metrics now identify attempt cadence separately from confirmed synchronous acceptance; old CSVs and captures containing deferred attempts intentionally return null acceptance FPS. Neither metric is physical-display FPS or generated frame rate. The Rust test covers all four outcomes and the Python self-test covers failed/deferred/legacy samples. This changes optional instrumentation only; no frame-generation speedup is claimed.

The optional COPY queue also now falls back to the original DIRECT upload path under host residency pressure, rejects newly retired slots while pressure persists, and releases the completed free list at the existing host sweep. In-flight slots remain owned by their DIRECT fences. A synthetic gate test covers pressure and normal behavior; physical GPU testing is still required.

## Present safety and pipeline scheduling

The native patch routes lost-device HRESULTs through the existing GPU failure reporter, checks asynchronous present fence signals and completion before reuse, and stops on failed copy instead of falsely reporting completion. It preserves the no-tearing retry result if the worker could not spawn. This is fail-safe handling, not live device recreation. Pipeline slow limits now follow the actual configured worker count, a general worker is reserved by default on pools of at least four, and sorted slow queues respect the compute reservation. Explicit VICTORY_PIPELINE_KEEP_FREE=0 restores the former reserve policy. Synthetic tests are included. No FPS gain is asserted.

CI now runs release compilation and strict validation independently. Previous lint failure copystat::mb is addressed by a scoped allowance. Full Windows and physical GPU qualification remain required.

Worker reservations now use the number of general-purpose threads actually started. If none start, the existing synchronous path remains usable instead of indefinitely queueing unserviceable jobs. Each queue owns its reservation accounting. Copy-queue CPU fallback validates the fence value before allowing DIRECT consumption, rejecting the device-loss sentinel. Added queue-level reserve test; no FPS gain is asserted.

## Texture streaming integrity

The optional ahead-of-frame texture COPY path now applies atomic in-flight reservations to every admitted texture, not just when contention is reported. Host memory pressure rejects new speculative claims (existing pending jobs remain available). Worker startup retains the usable queue when only one worker starts. A batch cannot mark texture uploads complete, flip descriptors, or release staging unless its GPU fence completed; failed copies stop via the existing GPU failure reporter. Added concurrent reservation and fence-sentinel unit tests. This is a correctness fix; the cap may reduce speculative overlap and needs real GPU profiling.

## Frontier V2 architecture foundation

The standalone GPL Rust module `frontier-v2/graph.rs` implements a three-queue dependency model, whole-resource read/write hazard tracking, explicit waits, per-queue fence timelines, bounded history and a conservative global barrier on missing dependencies or resource-table saturation. All nine earlier engine patches remain active. The build copies the module into the native workspace and hashes the exact integrated source. Linux CI compiles its seven standalone tests; Windows workspace validation also sees the same source.

Enable the shadow planner only for authorized workloads with both VICTORY_ASYNC_QUEUE=plan and FRONTIER_GRAPH_PLAN=1. It receives the existing submission probe, which is incomplete: known textures are conservatively exclusive and recognized global effects are barriers. Its compute candidates are estimates, NOT a proof of safe parallel execution. Guest command lists remain DIRECT; there is no real three-queue guest executor yet. The existing completion prefix is a measurement from the actual DIRECT backend, not a simulated multi-queue execution trace. No title assets, game-specific executable changes or claimed gameplay compatibility are included.

FRONTIER_ADAPTIVE_FLIGHTS=1 optionally bounds the current late-submission list count at 64 on small-RAM hosts or 128 on other hosts while the existing residency monitor indicates pressure. Otherwise the baseline cap remains 256; an explicit VICTORY_LATE_WAIT_LISTS setting always takes precedence. This is a memory/latency policy, not a measured FPS boost. It can lower throughput if it triggers more waits.

## Native execution budget and residency

Real buffer COPY-to-DIRECT transfers reserve their entire bounce capacity before acquiring or allocating a slot, and retain the reservation through DIRECT retirement. Live bounce capacity defaults to 512 MiB, separately from the 256 MiB idle pool; FRONTIER_COPY_ACTIVE_MIB can reduce the live budget to 4–512 MiB. Rejection uses the existing DIRECT fallback. This is not a whole-renderer VRAM limit. Published and immediate DIRECT batches check residency before each nonempty command group, and the COPY queue checks residency before its transfer. CPU/GPU residency wait failures and lost-device fence sentinels use the existing fatal reporter; deferred card-fill waits no longer ignore errors. Empty submission slices are skipped, preserving nonempty guest cuts. Two synthetic reservation tests are added; real GPU profiling is outstanding.

## Validation inventory repair

Run 46531192242 compiled the Windows release and passed CLI smoke; strict validation reached victory-gpu tests (1141 passed, 2 failed, 66 ignored). The failing coverage inventory omitted BEGIN_QUERY and END_QUERY from its work classifications, while the shader-switch inventory referenced four removed differential-fuzzer controls (no oracle source file remains in the pinned tree). Update those inventories without weakening the exhaustive classification or key coverage assertions. These are test maintenance changes, not a runtime speedup; a fresh complete CI run must verify the result.

## Scratch allocator and barrier hot path

The live scratch allocator uses atomic shared-budget admission across its upload and shared pools, including early retirement. Pressure trimming uses the existing linear prefix algorithm; window trimming compacts once while preserving first-fit eviction semantics. OOM retry now frees both scratch pools, not just the upload pool. Barrier deduplication uses hash membership while preserving first-seen emission order and all real resource barriers. Oversized scratch alignment and pool arithmetic reject overflow. Added synthetic tests for trim parity and concurrent budget admission. Performance improvements are algorithmic, not measured gameplay gains.

## Native command recording scheduler

The existing opt-in thin recording path now time-slices work in batches of eight stream chunks and requeues incomplete recordings at the tail, preserving one worker per recording and intra-list FIFO order. If all worker starts fail, thin mode is not activated. The reusable command-word cache is limited to 16 MiB and 256 entries, with oversized buffers released outside its mutex. Untranslated streams explicitly release their boxed upload allocations and external work on abandonment; translated streams are never visited by that cleanup. Synthetic tests cover scheduling ownership, cache capacity and callback destruction. No change to actual GPU command-queue assignment or measured FPS is claimed. Previous revision 734ffb3 compiled on Windows and passed 1154 GPU-crate tests (66 ignored), but strict workspace validation failed on a shader barrier-coalescing pattern assertion. The latest revision needs fresh CI.

The observed shader barrier negative-control failure is addressed by making the UAV load result observable in a fourth output range. Previously its result was unused, allowing the DEFAULT pass set to remove the load before barrier folding. Both barrier pattern assertions and dispatch parity remain in place. The scheduler test ends with an actual CLOSE token, preventing its test-only fake back list from entering the real close path on drop. Both changes require CI verification.

## Native three-queue execution qualification

A standalone native D3D12 diagnostic records actual COPY, COMPUTE and DIRECT lists on an isolated device. A private 64 KiB buffer is uploaded on COPY, transformed by a compute shader, and copied to readback on DIRECT. Explicit queue fence waits order the phases; resource-state handoffs use COMMON. Sixteen rounds check 262,144 words against the CPU result and reuse allocators only after all three fences complete. A 30-second fence timeout or lost device fails the process. Strict Windows validation runs this with Microsoft WARP; -GpuSmoke runs it with the default adapter (not necessarily hardware). Neither route executes guest commands or establishes gameplay FPS. The renderer uses actual thin-mode activation rather than requested mode when capturing deferred presentation state. Build receipts hash both new source files.

The private thin-recording backing-list pool is bounded to 32 idle wrappers on limited-RAM hosts or 64 otherwise, reduced to 8 or 16 respectively under existing residency pressure. On return, surplus oldest idle wrappers are destroyed outside the pool lock. Only the final Recording owner returns its private wrapper; submitted HostLists have been detached into the existing fence-retired flights. Test-only dangling backing pointers are never closed or freed. This limits idle retention, not live GPU allocations; actual memory and FPS effects still need profiling.

## Pipelined queue qualification and synthetic metadata

The isolated native diagnostic now uses four independent resource/allocator slots across one COPY, one COMPUTE and one DIRECT queue. It submits 64 rounds with up to four outstanding, instead of waiting after every round. Each slot is checked and reused only after all three fence timelines have reached its prior round. Errors after submission terminate the diagnostic rather than releasing live resources. This exercises actual asynchronous queue overlap and 1,048,576 checked words, not guest execution or game FPS. The previous revision cbf19b7 passed Windows release, WARP queue qualification, 1158 GPU tests and 536 shader tests; full validation failed on the pinned upstream title-derived metadata fixture. The build now replaces that test with independently constructed schema-based metadata, preserving the asset policy and parser coverage without copying its payload into this repository. New validation is required.

## Fence-indexed native UAV retirement

Live renderer retirement now indexes device-local scratch buffers by completion fence instead of assuming returns arrive in FIFO order. Completed batches are reclaimed even when older arrivals have later fence values, equal-fence batches merge, and recycling happens outside the retirement mutex in one batch. A fresh completion snapshot under that mutex closes the insertion/drain race. Disabling pooling no longer bypasses the completion check; completed buffers are then released rather than cached. Lost-device sentinel is not retirement. Synthetic tests cover shuffled arrival (4096 entries), equal fences and sentinel behavior. This changes the live renderer, not the isolated queue diagnostic. GPU performance has not been measured.

## Native ready-head submission and Windows mapping preflight

The live asynchronous submission lane now takes the oldest unconditional job directly under one mutex acquisition, avoiding construction and scanning of a vector of queue heads. For a satisfied fence it checks readiness outside the lock and takes the same oldest job; blocked work retains the original cross-queue search, present ordering and fallback semantics. Batching stops its search at the submission snapshot boundary. Regression tests count readiness probes over 1024 distinct queued jobs and check the snapshot boundary. The Windows HLE page-alias preflight no longer takes an exclusive whole-address-space remapping lock for a metadata-only source check; the Physical mutex protects that check, and actual remapping still uses the existing range-aware locks. No game FPS measurement is claimed. Baseline 2ef00fc completed all Windows jobs, including strict workspace qualification and pipelined WARP execution. Revision 992622c passed release and 1160 GPU tests but failed an upstream range-lock isolation assertion; the HLE change removes one known global lock source without changing the failing assertion. Fresh validation remains required.

The live buffer-view preparation pass now merges sorted periodic and dirty descriptor slot sets into one unique work list, then merges taken-over-window slots using the same linear algorithm. Each distinct requested slot is still visited, including dirty slots which no longer describe a buffer. Overlapping inputs no longer schedule duplicate simultaneous mirror work; the grow path avoids sorting the entire combined set. The inputs are sorted and unique by the existing bitmap and HeapRanges implementations. Regression coverage compares the merge with sort/dedup for 323 input combinations plus boundary cases. No measured FPS improvement is claimed.

## Range synchronization and no-op Windows mapping

The native memory range lock now uses compact active readers and recycled direct-index handles, giving constant-time reader removal instead of scanning active tickets. The waiting writer counts overlapping readers once; only the last conflicting reader wakes it. New conflicting reads remain excluded and unrelated reads proceed. The Windows HLE map-pages path checks identical mappings under the existing Physical and page-table metadata locks before acquiring exclusive range protection; changed mappings still take the original remap lock and recheck. Impossible address arithmetic is rejected before touching the page array. New tests cover 4096 reader handles, last-reader wakeup, and overflow; the existing mapping tests remain unchanged. This targets runtime CPU cost and contention but is not a measured FPS gain.

The Windows memory layer now normalizes and merges protected intervals before remapping, and uses binary search to check the revalidated view ranges. Large scatter batches no longer compare every touched range against every protected range; retries merge their additions rather than retaining redundant entries. The protection union remains unchanged, including gaps. Tests compare byte-level coverage against a simple reference and exercise 8192 disjoint ranges. Latest CI and hardware performance remain unverified.

## Adaptive device-memory admission

The native shadow allocator uses checked atomic compare/update for device-local copies, mapped windows, ordinary windows and arenas, replacing add-then-rollback that exposed transient over-budget counters and could wrap. Existing per-class limits and failure release paths remain. FRONTIER_COPY_ADAPTIVE=1 optionally reduces the live COPY bounce reservation limit using the current DXGI local budget and usage: at most the configured cap, one-sixteenth of the budget (floor 64 MiB before the remaining-room check), and room below 90% usage. This is deliberately a soft admission policy, not a global VRAM guarantee; DIRECT fallback remains available and actual GPU timing is necessary. Added counter overflow and adaptive limit tests. Baseline 50b6235 passed full Windows CI. Fresh qualification required.

Pipeline priority scans (requested compute, quicker requested compute, shortest and longest slow jobs) now read one consistent historical-timing view instead of locking the timing cache once per candidate. Queue ordering and compute caps remain unchanged; driver compilation is outside the timing lock. Existing scheduler selection tests cover the same algorithms. This reduces mutex acquisition count from O(n) to O(1) per scan, not the search complexity or actual compilation latency. Fresh CI required.
