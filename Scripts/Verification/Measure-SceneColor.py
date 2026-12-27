"""Summarize CopySceneColor and its parent GPU pass in a stationary grid sweep."""
from collections import Counter, defaultdict
import csv
import json
from pathlib import Path
import math
import statistics
import argparse


def stats(values):
    ordered = sorted(values)
    return dict(count=len(ordered), median_us=statistics.median(ordered),
                p95_us=ordered[math.ceil(0.95 * len(ordered)) - 1]) if values else dict(count=0)


def inspect(path):
    steps = json.loads((path / 'runtime.json').read_text(encoding='utf-8-sig'))['steps']
    offsets = {}
    with (path / 'frames.csv').open(encoding='utf-8-sig') as file:
        for row in csv.DictReader(file):
            stamp = float(row['intervalEndSinceSetupMs']) / 1000
            offsets.setdefault(row['phase'], stamp - float(row['elapsedSeconds']))
    assert len(steps) == len(offsets) == 6
    samples = []
    with (path / 'events.csv').open(encoding='utf-8-sig') as file:
        for row in csv.DictReader(file):
            if row['ThreadName'] != 'GPU0-Graphics0':
                continue
            if row['TimerName'] == 'RenderTranslucency':
                samples.append((float(row['StartTime']), float(row['EndTime']),
                                float(row['Duration']) * 1e6, []))
            elif row['TimerName'] == 'CopySceneColor':
                assert samples[-1][0] <= float(row['StartTime']) <= float(row['EndTime']) <= samples[-1][1]
                samples[-1][-1].append(float(row['Duration']) * 1e6)
    # The GPU export uses a different time origin. Align at the last render.
    # Take only the inner 2.5 seconds of each 6.2s phase for timestamp slack.
    origin = samples[-1][1] - stamp
    report = {}
    for step in steps:
        key = step['name']
        group = [s for s in samples if 2.8 <= s[0] - origin - offsets[key] < 5.3]
        if len(group) < 120:
            raise ValueError(f'Insufficient samples for {key}')
        report[key] = dict(instances=step['wmoAdditiveCopies'],
                           copy=stats([x for row in group for x in row[3]]),
                           passTotal=stats([row[2] for row in group]),
                           copiesPerPass=dict(Counter(len(row[3]) for row in group)))
    return report


if __name__ == '__main__':
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('current', type=Path)
    cli.add_argument('linear', type=Path)
    args = cli.parse_args()
    pair = {'current': inspect(args.current), 'linear': inspect(args.linear)}
    print(json.dumps(pair, indent=2))
    for mode, counts in [('current', {1}), ('linear', {0})]:
        for phase in pair[mode].values():
            if set(phase['copiesPerPass']) != counts:
                raise SystemExit('Unexpected number of copies per pass')
