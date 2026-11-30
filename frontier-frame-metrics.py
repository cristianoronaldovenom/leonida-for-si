#!/usr/bin/env python3
"""Summarize present attempts and confirmed synchronous DXGI acceptance, not display FPS."""
import argparse
import csv
import json
import math
import statistics

def percentile(values, p):
    return values[max(0, math.ceil(len(values) * p) - 1)]

def summarize(rows, warmup=10.0, minimum=120, min_draws=500):
    frames = []
    previous_frame, previous_time = None, None
    discarded = 0
    outcomes = dict.fromkeys(("accepted", "failed", "status", "deferred", "unknown"), 0)
    for row in rows:
        frame, elapsed, ms, draws = (int(row['frame']), float(row['elapsed_ms']),
                                      float(row['frame_ms']), int(row['draws']))
        if (frame < 1 or draws < 0 or not math.isfinite(elapsed) or elapsed < 0
                or not math.isfinite(ms) or ms <= 0):
            raise ValueError('Invalid frame sample')
        if previous_frame is not None and (frame != previous_frame + 1 or elapsed <= previous_time):
            raise ValueError('Missing, duplicated or non-monotonic frame sample')
        previous_frame, previous_time = frame, elapsed
        if elapsed < warmup * 1000 or draws < min_draws:
            discarded += 1
            continue
        outcome = row.get("outcome", "unknown")
        if outcome not in outcomes:
            raise ValueError("Unknown present outcome")
        outcomes[outcome] += 1
        frames.append(ms)
    if len(frames) < minimum:
        raise ValueError(f'Only {len(frames)} qualifying frames; need {minimum}')
    ordered = sorted(frames)
    slow = ordered[-max(1, math.ceil(len(ordered) * 0.01)):]
    qualified = not (outcomes["deferred"] or outcomes["unknown"])
    elapsed_seconds = sum(frames) / 1000
    return {'present_attempt_samples': len(frames), 'excluded_samples': discarded,
            'present_outcomes': outcomes,
            'average_attempt_fps': 1000 / statistics.mean(frames),
            'attempt_one_percent_low_fps': 1000 / statistics.mean(slow),
            'confirmed_sync_acceptance_fps': outcomes["accepted"] / elapsed_seconds if qualified else None,
            'physical_display_fps': None,
            'median_frame_ms': statistics.median(frames),
            'p95_frame_ms': percentile(ordered, .95),
            'p99_frame_ms': percentile(ordered, .99),
            'over_33ms': sum(x > 1000/30 for x in frames),
            'over_16ms': sum(x > 1000/60 for x in frames),
            'over_8ms': sum(x > 1000/120 for x in frames),
            'generated_display_fps': None}

def self_test():
    rows = [{'frame': str(i+1), 'elapsed_ms': str((i+1)*10), 'frame_ms': '10', 'draws': '1000'} for i in range(200)]
    report = summarize(rows, 0)
    assert report['average_attempt_fps'] == 100 and report['attempt_one_percent_low_fps'] == 100
    assert report['confirmed_sync_acceptance_fps'] is None
    for row in rows:
        row['outcome'] = 'accepted'
    assert summarize(rows, 0)['confirmed_sync_acceptance_fps'] == 100
    rows[0]['outcome'] = 'failed'
    assert summarize(rows, 0)['confirmed_sync_acceptance_fps'] == 99.5
    rows[0]['outcome'] = 'deferred'
    assert summarize(rows, 0)['confirmed_sync_acceptance_fps'] is None
    rows[0]['outcome'] = 'accepted'
    assert report['p99_frame_ms'] == 10 and report['generated_display_fps'] is None
    rows[-1]['frame_ms'] = '100'
    rows[-1]['elapsed_ms'] = str(1990+100)
    assert summarize(rows, 0)['attempt_one_percent_low_fps'] < 20
    try:
        summarize(rows[:2], 0)
    except ValueError:
        pass
    else:
        raise AssertionError('Short captures must be rejected')
    rows[1]['frame'] = '3'
    try:
        summarize(rows, 0)
    except ValueError:
        pass
    else:
        raise AssertionError('Noncontiguous samples must be rejected')

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('csv', nargs='?')
    parser.add_argument('--warmup', type=float, default=10)
    parser.add_argument('--minimum', type=int, default=120)
    parser.add_argument('--min-draws', type=int, default=500)
    parser.add_argument('--self-test', action='store_true')
    args = parser.parse_args()
    if args.self_test:
        self_test()
        print('Synthetic frame analysis tests passed')
        return
    if not args.csv or not math.isfinite(args.warmup) or args.warmup < 0 or args.minimum < 1 or args.min_draws < 0:
        parser.error('Provide a CSV and nonnegative warmup/min-draws, positive minimum')
    try:
        with open(args.csv, encoding='utf-8-sig', newline='') as file:
            result = summarize(csv.DictReader(file), args.warmup, args.minimum, args.min_draws)
    except (OSError, ValueError, KeyError, TypeError) as exc:
        parser.exit(1, f'Invalid capture: {exc}\n')
    print(json.dumps(result, indent=2, allow_nan=False))

if __name__ == '__main__':
    main()
