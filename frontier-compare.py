#!/usr/bin/env python3
"""Fail-closed paired frame-attempt regression gate; never reports display FPS."""
import argparse
import csv
import json
import math
import pathlib
import re
import runpy
import statistics

summarize = runpy.run_path(str(pathlib.Path(__file__).with_name("frontier-frame-metrics.py")))["summarize"]

def gate(baseline, candidate):
    if len(baseline) != len(candidate) or len(baseline) < 3:
        raise ValueError("At least three matched capture pairs required")
    results = []
    for b, c in zip(baseline, candidate):
        for report in (b, c):
            if report["present_attempt_samples"] < 300:
                raise ValueError("Too few frame samples")
            if report["confirmed_sync_acceptance_fps"] is None:
                raise ValueError("Unconfirmed presentation outcome")
            if any(report["present_outcomes"][x] for x in ("failed", "status", "deferred", "unknown")):
                raise ValueError("Capture has non-accepted presents")
        if abs(b["present_attempt_samples"] - c["present_attempt_samples"]) > 0.05 * b["present_attempt_samples"]:
            raise ValueError("Capture sample counts differ by more than five percent")
        ratios = {key: c[key] / b[key] for key in (
            "confirmed_sync_acceptance_fps", "attempt_one_percent_low_fps", "p99_frame_ms")}
        if not all(math.isfinite(v) and v > 0 for v in ratios.values()):
            raise ValueError("Invalid metric")
        results.append(ratios)
    median = {key: statistics.median(r[key] for r in results) for key in results[0]}
    passed = (
        median["confirmed_sync_acceptance_fps"] >= 1.05
        and median["attempt_one_percent_low_fps"] >= 1.0
        and median["p99_frame_ms"] <= 1.0
        and all(r["confirmed_sync_acceptance_fps"] >= 0.98
                and r["attempt_one_percent_low_fps"] >= 0.98
                and r["p99_frame_ms"] <= 1.02 for r in results)
    )
    return {"pass": passed, "pairs": results, "median_candidate_over_baseline": median,
            "scope": "synchronous present acceptance only; not displayed frames or gameplay certification"}

def read_run(entry, root):
    with (root / entry).open(encoding="utf-8-sig", newline="") as f:
        return summarize(csv.DictReader(f), warmup=10, minimum=300, min_draws=0)

def self_test():
    def report(ms):
        rows = [{"frame": i+1, "elapsed_ms": 10000 + (i+1)*ms, "frame_ms": ms,
                 "draws": 500, "outcome": "accepted"} for i in range(400)]
        return summarize(rows, minimum=300, min_draws=0)
    a, b, c = report(20), report(18), report(25)
    assert gate([a]*3, [b]*3)["pass"]
    assert not gate([a]*3, [a]*3)["pass"]
    assert not gate([a]*3, [b,b,c])["pass"]
    bad = dict(b, confirmed_sync_acceptance_fps=None)
    try:
        gate([a]*3,[b,b,bad])
    except ValueError:
        pass
    else:
        raise AssertionError("Unknown outcome accepted")
    print("Synthetic paired comparison tests passed")

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("manifest", nargs="?")
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args()
    if args.self_test:
        self_test()
        return
    if not args.manifest:
        parser.error("Supply a paired capture manifest")
    try:
        path = pathlib.Path(args.manifest)
        doc = json.loads(path.read_text(encoding="utf-8"))
        if not all(re.fullmatch(r"[0-9a-f]{40}", doc[k]) for k in ("baseline_commit","candidate_commit")):
            raise ValueError("Both full source commit IDs required")
        if doc["baseline_commit"] == doc["candidate_commit"]:
            raise ValueError("Commits must differ")
        required = ("cpu","gpu","driver","resolution","settings","scenario","os")
        if any(not isinstance(doc["conditions"][k], str) or not doc["conditions"][k].strip() for k in required):
            raise ValueError("Missing matched conditions")
        if doc["same_conditions_attested"] is not True:
            raise ValueError("Matched conditions must be attested")
        pairs = doc["pairs"]
        files = [str((path.parent / pair[k]).resolve()) for pair in pairs for k in ("baseline","candidate")]
        if len(set(files)) != len(files):
            raise ValueError("Each capture must use a different file")
        result = gate([read_run(p["baseline"],path.parent) for p in pairs],
                      [read_run(p["candidate"],path.parent) for p in pairs])
        result.update(baseline_commit=doc["baseline_commit"], candidate_commit=doc["candidate_commit"],
                      conditions=doc["conditions"], conditions_self_reported=True)
        print(json.dumps(result, indent=2, allow_nan=False))
        raise SystemExit(0 if result["pass"] else 2)
    except (OSError, KeyError, TypeError, ValueError, ZeroDivisionError) as exc:
        parser.exit(1, f"Invalid comparison: {exc}\n")

if __name__ == "__main__":
    main()
