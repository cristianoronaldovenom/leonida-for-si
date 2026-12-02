# Paired regression qualification

This change adds a size-class-indexed D3D12 resource recycler. It keeps the
existing opt-in VICTORY_BUFFER_POOL=1, memory ceilings, mutex and COM
reference/retirement checks. It does not enable additional native queues.

Run the original Leonida build and candidate on the same PC, with the same
driver, resolution, graphics settings and reproducible scenario. Capture
at least three paired runs in alternating order, with a 10-second warmup
and at least 300 subsequent frames per run. Use the synchronous present
path, with all outcomes recorded. Do not reuse captures or change workload.
For the baseline use a legally obtained source-only build; record its exact
commit. If the baseline cannot produce compatible traces, instrument it
equivalently before comparing.

Create a JSON manifest, e.g.:

```json
{
  "baseline_commit": "REPLACE_WITH_40_HEX_COMMIT",
  "candidate_commit": "REPLACE_WITH_40_HEX_COMMIT",
  "same_conditions_attested": true,
  "conditions": {
    "cpu": "actual CPU", "gpu": "actual GPU", "driver": "actual version",
    "resolution": "actual resolution", "settings": "actual settings",
    "scenario": "repeatable workload", "os": "actual OS build"
  },
  "pairs": [
    {"baseline": "base1.csv", "candidate": "new1.csv"},
    {"baseline": "base2.csv", "candidate": "new2.csv"},
    {"baseline": "base3.csv", "candidate": "new3.csv"}
  ]
}
```

Run `python frontier-compare.py manifest.json`. Exit 0 requires at least
5% median improvement in synchronous acceptance rate, no median
regression in 1% low or p99, and no individual paired regression beyond
2%. Exit 1 means invalid evidence; exit 2 means regression or insufficient
improvement. This is an engineering threshold, not a statistical proof
or a displayed-FPS/game compatibility claim. Independently verify
correctness, visual output, memory use and stability on physical hardware.
