# Independent displayed-frame qualification

The existing engine-specific present-attempt gate does not measure displayed frames.
This independent checker reads PresentMon v2 CSVs (official documentation:
https://github.com/GameTechDev/PresentMon/blob/main/README-ConsoleApplication.md).
Use it only with authorized workloads/builds. Capture after warmup, for at least
65 seconds, with display tracking, frame-type tracking, and frame generation
disabled. Do not exclude dropped presents. Select a single process and swap
chain, and inspect the trace to confirm it is the actual workload.

Example capture options: --process_id PID --v2_metrics --track_frame_type
--timed 70 --output_file capture.csv. Do not use --exclude_dropped.
The checker intentionally rejects unknown or generated frame types and
insufficient display evidence. A tool that cannot identify application frames
cannot qualify via this schema.

JSON manifest fields:
baseline_commit, candidate_commit (40 lowercase hexadecimal characters);
matched_conditions_attested, frame_generation_disabled_attested,
warmup_complete_attested, all_presents_captured_attested (true);
conditions (nonempty strings cpu, gpu, driver, os, resolution, settings,
scenario, presentmon_version, refresh_rate, power_profile);
pairs (at least three objects with order AB, BA, AB, ... and baseline/candidate
objects each containing file, pid, swapchain, application). Record the actual
process ID and swapchain address independently for each capture.

Run python frontier-display-qualify.py manifest.json. Exit 0 means the
display-timing target passes, 2 means it fails, 1 means invalid evidence.
The gate requires at least 10% median displayed FPS gain, 5% improvement
in worst-1%-mean-derived FPS, no median p99 or p95 display latency regression,
and no median dropped-present rate increase. Individual pairs have small
regression tolerances. Raw capture hashes prevent identical file reuse;
they do not authenticate evidence. Captures must have comparable durations.
This is not a complete production certification and does not independently
establish visual correctness, memory use, stability, or hardware identity.

As of December 1, 2026, the pinned upstream was inaccessible via GitHub
HTTP 451. This diagnostic is standalone and does not retrieve, modify, or
replace that dependency.
