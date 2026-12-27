"""Check visible and hidden skull pairs from the raid-mark fixtures with Pillow."""

import argparse
import json
from pathlib import Path


def changed_skull_pixels(shown, hidden, cx, cy, icon_width):
    radius = icon_width / 2 + 2
    points = []
    for y in range(max(0, round(cy - radius)), min(shown.height, round(cy + radius) + 1)):
        for x in range(max(0, round(cx - radius)), min(shown.width, round(cx + radius) + 1)):
            before = hidden.getpixel((x, y))
            after = shown.getpixel((x, y))
            if min(after) >= 180 and max(after) - min(after) <= 25 and sum(after) - sum(before) >= 75:
                points.append((x, y))
    if not points:
        return {'brightChangedPixels': 0, 'bounds': None}
    xs, ys = zip(*points)
    return {'brightChangedPixels': len(points), 'bounds': [min(xs), min(ys), max(xs), max(ys)]}


def check_pair(shown, hidden, owner, player):
    if shown.size != hidden.size:
        raise ValueError(f'Capture size changed from {shown.size} to {hidden.size}')
    if not owner['drawn'] or not player['drawn'] or owner['width'] <= 0:
        raise ValueError('TargetFrameTextureFrame and PlayerFrame must both be drawn')
    screen_scale = shown.height / 768
    icon_scale = owner['width'] / 232 * screen_scale
    target_x = (owner['x'] + owner['width']) * screen_scale - 73 * icon_scale
    y = owner['y'] * screen_scale + 14 * icon_scale
    stale_x = target_x - owner['width'] * screen_scale
    icon_width = 26 * icon_scale
    player_left = player['x'] * screen_scale
    player_right = (player['x'] + player['width']) * screen_scale
    good = changed_skull_pixels(shown, hidden, target_x, y, icon_width)
    bad = changed_skull_pixels(shown, hidden, stale_x, y, icon_width)
    bounds = good['bounds']
    if bounds:
        centered = all(abs(actual - expected) <= 3 for actual, expected in (
            ((bounds[0] + bounds[2]) / 2, target_x), ((bounds[1] + bounds[3]) / 2, y)))
        spans_icon = all(icon_width * 0.6 <= extent <= icon_width + 3 for extent in (
            bounds[2] - bounds[0] + 1, bounds[3] - bounds[1] + 1))
    else:
        centered = spans_icon = False
    accepted = bool(target_x > player_right and player_left <= stale_x <= player_right and centered and spans_icon
                    and good['brightChangedPixels'] >= icon_width**2 * 0.12
                    and bad['brightChangedPixels'] <= icon_width**2 * 0.04)
    return {'accepted': accepted, 'targetCenter': [target_x, y], 'oldCenter': [stale_x, y],
            'playerHorizontalBounds': [player_left, player_right], 'targetEvidence': good, 'oldEvidence': bad}


def verify(leader, assistant):
    from PIL import Image

    rows = {}
    for folder, labels in ((leader, ('01-party-skull', '03-raid-assistant-skull')),
                         (assistant, ('02-observer-skull',))):
        probe = json.loads((folder / 'probe.json').read_text(encoding='utf-8-sig'))
        if not probe.get('passed'):
            raise ValueError(f'Native route failed in {folder}')
        for label in labels:
            with Image.open(folder / f'{label}.png') as shown, Image.open(folder / f'{label}-hidden.png') as hidden:
                rows[label] = check_pair(shown.convert('RGB'), hidden.convert('RGB'),
                                         probe['ui'][f'{label}-target'], probe['ui'][f'{label}-player'])
    return {'accepted': all(row['accepted'] for row in rows.values()), 'captures': rows}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('leader', type=Path, help='Directory with probe.json and leader PNGs')
    parser.add_argument('assistant', type=Path, help='Directory with probe.json and assistant PNGs')
    args = parser.parse_args()
    evidence = verify(args.leader, args.assistant)
    print(json.dumps(evidence, indent=2))
    return 0 if evidence['accepted'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
