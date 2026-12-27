"""Score fixed-camera PNGs of isolated additive layers against display-space blending and fog."""

import argparse
from collections import defaultdict
from dataclasses import dataclass
from functools import lru_cache
import json
from pathlib import Path
import runpy
import statistics


read_png = runpy.run_path(str(Path(__file__).with_name('Verify-WorldGlow.py')))['read_png']


def clip(value):
    return max(0, min(255, value))


def linear(code):
    value = clip(code) / 255.0
    return value / 12.92 if value <= 0.04045 else ((value + 0.055) / 1.055) ** 2.4


def srgb(value):
    return clip(255 * (12.92 * value if value <= 0.0031308 else 1.055 * value ** (1 / 2.4) - 0.055))


def visibility(depth, start, end, exponent):
    if end <= start or exponent <= 0:
        raise ValueError('Expected fog end > start and exponent > 0')
    return (max(0.0, min(1.0, (end - depth) / (end - start)))) ** exponent


@dataclass(frozen=True)
class Captures:
    none: object
    first: object
    second: object
    both: object

    def at(self, x, y):
        return tuple(sample(x, y) for sample in (self.none, self.first, self.second, self.both))


def summarize(errors):
    if not errors:
        return {'channels': 0}
    ordered = sorted(abs(error) for error in errors)
    return {'channels': len(errors), 'mae': statistics.mean(ordered),
            'signed_mean': statistics.mean(errors), 'p95_absolute': ordered[int((len(errors) - 1) * .95)],
            'max_absolute': ordered[-1]}


def inspect(off, on, rect, vis, minimum_gain):
    errors = defaultdict(list)
    overlap_pixels = 0
    active_pixels = 0
    x0, y0, width, height = rect
    for y in range(y0, y0 + height):
        for x in range(x0, x0 + width):
            off_values = off.at(x, y)
            on_values = on.at(x, y) if on else None
            pixel_overlap = False
            pixel_active = False
            for channel, (background, first, second, both) in enumerate(zip(*off_values)):
                # The exact source gain is ambiguous after the isolated layer clips.
                if max(background, first, second) >= 253:
                    continue
                first_gain, second_gain = first - background, second - background
                if first_gain < -1 or second_gain < -1:
                    errors['darkened_by_additive'].append(min(first_gain, second_gain))
                    continue
                first_gain, second_gain = max(0, first_gain), max(0, second_gain)
                if max(first_gain, second_gain) < minimum_gain:
                    errors['inactive_control'].append(both - background)
                    continue
                pixel_active = True
                if min(first_gain, second_gain) >= minimum_gain:
                    pixel_overlap = True
                    errors['overlap_display'].append(both - clip(background + first_gain + second_gain))
                    errors['overlap_opaque_copy'].append(both - srgb(linear(first) + linear(second) - linear(background)))
                if on_values:
                    fog_base, fog_first, fog_second, fog_both = (value[channel] for value in on_values)
                    if first_gain >= minimum_gain:
                        errors['fog_first'].append(fog_first - clip(fog_base + first_gain * vis[0]))
                    if second_gain >= minimum_gain:
                        errors['fog_second'].append(fog_second - clip(fog_base + second_gain * vis[1]))
                    errors['fog_both'].append(fog_both - clip(fog_base + first_gain * vis[0] + second_gain * vis[1]))
            overlap_pixels += pixel_overlap
            active_pixels += pixel_active
    return {'active_pixels': active_pixels, 'overlap_pixels': overlap_pixels,
            'errors': {name: summarize(values) for name, values in errors.items()}}


def self_test():
    def rgb(value):
        return lambda x, y: (value,) * 3

    off = Captures(*(rgb(value) for value in (80, 120, 110, 150)))
    on = Captures(*(rgb(value) for value in (100, 140, 115, 155)))
    stats = inspect(off, on, (0, 0, 4, 3), (1.0, 0.5), 3)
    assert stats['overlap_pixels'] == 12
    assert stats['errors']['overlap_display']['mae'] == 0
    assert stats['errors']['overlap_opaque_copy']['mae'] > 9
    assert stats['errors']['fog_both']['mae'] == 0
    assert visibility(50, 0, 100, 2) == 0.25
    print('PASS blend, fog visibility, and opaque-copy discrepancy')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--self-test', action='store_true')
    parser.add_argument('--off', nargs=4, type=Path, metavar=('NONE', 'FIRST', 'SECOND', 'BOTH'))
    parser.add_argument('--on', nargs=4, type=Path, metavar=('NONE', 'FIRST', 'SECOND', 'BOTH'))
    parser.add_argument('--rect', nargs=4, type=int, required=False, metavar=('X', 'Y', 'W', 'H'))
    parser.add_argument('--control', nargs=4, type=int, action='append', default=[])
    parser.add_argument('--visibility', nargs=2, type=float, default=(1.0, 1.0))
    parser.add_argument('--min-gain', type=int, default=3)
    parser.add_argument('--min-active', type=int, default=16)
    parser.add_argument('--min-overlap', type=int, default=16)
    parser.add_argument('--max-error', type=float, help='Fail if display-blend, fog or inactive control MAE exceeds this')
    args = parser.parse_args()
    if args.self_test:
        return self_test()
    if not args.off or not args.rect or any(not 0 <= v <= 1 for v in args.visibility):
        parser.error('Supply --off and --rect and keep visibility between 0 and 1')

    read = lru_cache(maxsize=8)(read_png)
    images = [read(path) for path in args.off + (args.on or [])]
    width, height = images[0][:2]
    if any((w, h) != (width, height) for w, h, _ in images):
        parser.error('The captures must share the same dimensions')
    for x, y, w, h in [args.rect, *args.control]:
        if x < 0 or y < 0 or w <= 0 or h <= 0 or x + w > width or y + h > height:
            parser.error('A region is outside the captures')

    off = Captures(*(sample for _, _, sample in images[:4]))
    on = Captures(*(sample for _, _, sample in images[4:])) if args.on else None
    result = inspect(off, on, args.rect, args.visibility, args.min_gain)
    controls = [inspect(off, on, rect, args.visibility, args.min_gain) for rect in args.control]
    print(json.dumps({'region': result, 'controls': controls}, indent=2))
    if result['active_pixels'] < args.min_active or result['overlap_pixels'] < args.min_overlap:
        raise SystemExit('Too few lit or overlapping pixels at this view/phase')
    if any(c['active_pixels'] or c['errors'].get('darkened_by_additive') for c in controls):
        raise SystemExit('The control region changed with layer selection')
    if args.max_error is not None:
        rows = [value for name, value in result['errors'].items() if name != 'overlap_opaque_copy']
        rows.extend(value for control in controls for value in control['errors'].values())
        if any(row['mae'] > args.max_error for row in rows):
            raise SystemExit('The RGB error exceeded the limit')


if __name__ == '__main__':
    main()
