#!/usr/bin/env python3
"""Independent PresentMon v2 displayed-frame regression gate."""
import argparse
import csv
import hashlib
import io
import json
import math
from pathlib import Path
import re
import statistics
import sys

FIELDS = {"Application", "ProcessID", "SwapChainAddress", "FrameType", "DisplayedTime", "DisplayLatency"}
MIN_MS = 60_000
MIN_FRAMES = 300

def require(condition, message):
    if not condition:
        raise ValueError(message)

def number(value):
    n = float(value)
    require(math.isfinite(n) and n > 0, "Invalid positive metric")
    return n

def percentile(values, fraction):
    ordered = sorted(values)
    return ordered[math.ceil(len(ordered) * fraction) - 1]

def summarize(rows, pid, chain, application):
    intervals, latencies = [], []
    dropped = 0
    for row in rows:
        if (row["ProcessID"], row["SwapChainAddress"].lower()) != (pid, chain.lower()):
            continue
        require(row["Application"].casefold() == application.casefold(), "Unexpected application")
        require(row["FrameType"] == "Application", "Non-application or unknown frame type")
        if row["DisplayedTime"].strip().upper() == "NA":
            dropped += 1
            continue
        intervals.append(number(row["DisplayedTime"]))
        latencies.append(number(row["DisplayLatency"]))
    # Discard edge intervals, which may straddle the capture boundary.
    intervals = intervals[1:-1]
    latencies = latencies[1:-1]
    require(len(intervals) >= MIN_FRAMES, "Insufficient displayed frames")
    duration = math.fsum(intervals)
    require(duration >= MIN_MS, "Need at least 60 seconds of displayed-frame intervals after warmup")
    worst = sorted(intervals, reverse=True)[:math.ceil(len(intervals) / 100)]
    return {
        "displayed_frames": len(intervals),
        "duration_ms": duration,
        "displayed_fps": 1000 * len(intervals) / duration,
        "one_percent_low_fps": 1000 / statistics.mean(worst),
        "p99_frame_ms": percentile(intervals, .99),
        "p95_display_latency_ms": percentile(latencies, .95),
        "drop_fraction": dropped / (dropped + len(intervals) + 2),
    }

def capture(root, entry, hashes):
    raw = (root / entry["file"]).read_bytes()
    digest = hashlib.sha256(raw).hexdigest()
    require(digest not in hashes, "Duplicate capture contents")
    hashes.add(digest)
    reader = csv.DictReader(io.StringIO(raw.decode("utf-8-sig")))
    require(FIELDS <= set(reader.fieldnames or []), "Require PresentMon v2 display and frame-type columns")
    result = summarize(reader, str(entry["pid"]), str(entry["swapchain"]), entry["application"])
    result["sha256"] = digest
    return result

def compare(pairs):
    require(len(pairs) >= 3, "Need three matched pairs")
    ratios = []
    for b, c in pairs:
        require(abs(c["duration_ms"] / b["duration_ms"] - 1) <= .05, "Unmatched capture duration")
        ratios.append({
            **{k: c[k] / b[k] for k in ("displayed_fps", "one_percent_low_fps",
                                        "p99_frame_ms", "p95_display_latency_ms")},
            "drop_fraction_delta": c["drop_fraction"] - b["drop_fraction"],
        })
    med = {k: statistics.median(row[k] for row in ratios) for k in ratios[0]}
    passed = (
        med["displayed_fps"] >= 1.10 and med["one_percent_low_fps"] >= 1.05
        and med["p99_frame_ms"] <= 1 and med["p95_display_latency_ms"] <= 1
        and med["drop_fraction_delta"] <= 0
        and all(x["displayed_fps"] >= .98 and x["one_percent_low_fps"] >= .98
                and x["p99_frame_ms"] <= 1.02 and x["p95_display_latency_ms"] <= 1.02
                and x["drop_fraction_delta"] <= .005 for x in ratios)
    )
    return {"performance_gate_pass": passed, "median_ratios": med, "pair_ratios": ratios,
            "production_qualified": False,
            "scope": "displayed application-frame timing only; hardware, visuals, crashes and memory require independent evidence"}

def manifest(path):
    doc = json.loads(path.read_text(encoding="utf-8"))
    for k in ("baseline_commit", "candidate_commit"):
        require(re.fullmatch("[a-f0-9]{40}", doc[k]), "Full commit SHA required")
    require(doc["baseline_commit"] != doc["candidate_commit"], "Commits must differ")
    for k in ("cpu", "gpu", "driver", "os", "resolution", "settings", "scenario",
              "presentmon_version", "refresh_rate", "power_profile"):
        require(isinstance(doc["conditions"][k], str) and doc["conditions"][k].strip(), "Missing condition: " + k)
    for k in ("matched_conditions_attested", "frame_generation_disabled_attested",
              "warmup_complete_attested", "all_presents_captured_attested"):
        require(doc[k] is True, "Missing attestation: " + k)
    hashes = set()
    pairs = []
    for i, pair in enumerate(doc["pairs"]):
        require(pair["order"] == ("AB" if i % 2 == 0 else "BA"), "Alternate baseline/candidate order")
        pairs.append((capture(path.parent, pair["baseline"], hashes),
                      capture(path.parent, pair["candidate"], hashes)))
    result = compare(pairs)
    result.update(baseline_commit=doc["baseline_commit"], candidate_commit=doc["candidate_commit"],
                  conditions=doc["conditions"], raw_capture_metrics=pairs, conditions_self_reported=True)
    return result

def self_test():
    def rows(ms, count, drops=0):
        for i in range(count + drops):
            yield {"Application": "fixture.exe", "ProcessID": "1", "SwapChainAddress": "0x1",
                   "FrameType": "Application", "DisplayedTime": "NA" if i < drops else str(ms),
                   "DisplayLatency": str(ms)}
    b = summarize(rows(20, 3302), "1", "0x1", "fixture.exe")
    c = summarize(rows(16, 4127), "1", "0x1", "fixture.exe")
    assert compare([(b, c)] * 3)["performance_gate_pass"]
    assert not compare([(b, b)] * 3)["performance_gate_pass"]
    worse = summarize(rows(16, 4127, 100), "1", "0x1", "fixture.exe")
    assert not compare([(b, worse)] * 3)["performance_gate_pass"]
    for fixture in (rows(20, 10), rows(float("nan"), 4000)):
        try:
            summarize(fixture, "1", "0x1", "fixture.exe")
        except ValueError:
            pass
        else:
            raise AssertionError("Invalid fixture accepted")
    print("Displayed-frame synthetic qualification tests passed")

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("manifest", nargs="?", type=Path)
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args()
    if args.self_test:
        self_test()
        return 0
    if args.manifest is None:
        parser.error("Supply a capture manifest")
    try:
        result = manifest(args.manifest)
        print(json.dumps(result, indent=2, allow_nan=False))
        return 0 if result["performance_gate_pass"] else 2
    except (OSError, ValueError, KeyError, TypeError, ZeroDivisionError) as exc:
        print(f"Invalid qualification evidence: {exc}", file=sys.stderr)
        return 1

if __name__ == "__main__":
    sys.exit(main())
