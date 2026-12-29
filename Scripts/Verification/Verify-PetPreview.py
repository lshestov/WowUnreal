"""Measure the visible model against the empty background of the same stock sheet."""

import argparse
import json
from pathlib import Path
import runpy


HERE = Path(__file__).resolve().parent
PNG_READER = HERE / 'Verify-WorldGlow.py'
FRAMES = ('01-pet-sheet-first', '02-pet-sheet-settled', '03-pet-sheet-rotated')


def point_bounds(points, width, height):
    xs, ys = (sorted(axis) for axis in zip(*points, strict=True))
    tail = len(points) // 50
    left, top = xs[tail] / width, ys[tail] / height
    right, bottom = (xs[-1-tail] + 1) / width, (ys[-1-tail] + 1) / height
    return {'left': left, 'top': top, 'right': right, 'bottom': bottom,
            'width': right-left, 'height': bottom-top}


def silhouette(read_png, path, empty, rect):
    width, height, image = read_png(path)
    if (width, height) != empty[:2]:
        raise ValueError(f'Viewport differs from the empty control in {path}')
    left, top, w, h = rect
    background = empty[2]
    points = set()
    for y in range(h):
        for x in range(w):
            a, b = image(left+x, top+y), background(left+x, top+y)
            if max(abs(p-q) for p, q in zip(a, b, strict=True)) >= 24:
                points.add((x, y))
    return points


def intersection_ratio(a, b):
    return len(a & b) / max(1, len(a | b))


def center(points):
    # Idle animation can move the whole silhouette between screenshots.
    # Remove translation only. Keep the actual dimensions and proportions.
    if not points:
        return points
    cx, cy = (round(sum(axis) / len(points)) for axis in zip(*points, strict=True))
    return {(x-cx, y-cy) for x, y in points}


def evaluate(captures, authority_rect=None, raw_probe=None):
    read_png = runpy.run_path(str(PNG_READER))['read_png']
    empty = read_png(captures / '04-pet-sheet-empty.png')
    if raw_probe:
        frame = json.loads(raw_probe.read_bytes())['ui']['PetModelFrame']
        if not (frame['inViewport'] and frame['drawn'] and abs(frame['width']/frame['height']-318/224) < .01):
            raise ValueError('The raw probe does not describe the visible stock pet model frame')
        scale = empty[1] / 768
        authority_rect = tuple(round(scale * frame[key]) for key in ('x', 'y', 'width', 'height'))
    if not authority_rect:
        if empty[:2] != (1280, 900):
            raise ValueError('Supply --rect or --probe for a different viewport or UI scale')
        authority_rect = (26, 191, 336, 237)
    x, y, w, h = authority_rect
    if x < 0 or y < 0 or min(w, h) <= 0 or x+w > empty[0] or y+h > empty[1]:
        raise ValueError('The model rectangle must be inside the PNG')
    masks = [silhouette(read_png, captures / f'{name}.png', empty, authority_rect) for name in FRAMES]
    metrics = {}
    for name, mask in zip(FRAMES, masks, strict=True):
        fraction = len(mask) / (w*h)
        bounds = point_bounds(mask, w, h) if mask else None
        contained = bounds is not None and bounds['left'] > .025 and bounds['right'] < .975
        edge_pixels = sum(1 for x, y in mask if min(x, w-1-x, y, h-1-y) < 3)
        metrics[name] = {'visibleFraction': fraction, 'projectedBounds': bounds, 'edgePixels': edge_pixels,
                         'presentAndInsideSides': fraction >= .008 and contained}
    first_overlap = intersection_ratio(masks[0], masks[1])
    centered_overlap = intersection_ratio(center(masks[0]), center(masks[1]))
    rotated_overlap = intersection_ratio(masks[1], masks[2])
    checks = {'presentAndInsideSides': all(row['presentAndInsideSides'] for row in metrics.values()),
              'clearOfAllFourEdges': all(row['edgePixels'] == 0 for row in metrics.values()),
              'firstAndSettledShapeOverlap': centered_overlap >= .24,
              'rotationChangesSilhouette': rotated_overlap < .94}
    return {'pass': all(checks.values()), 'rectangle': authority_rect, 'checks': checks,
            'frames': metrics, 'firstSettledIoU': first_overlap, 'centeredIoU': centered_overlap,
            'settledRotatedIoU': rotated_overlap}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('capture_directory', type=Path)
    rectangle = parser.add_mutually_exclusive_group()
    rectangle.add_argument('--rect', type=int, nargs=4, metavar=('X', 'Y', 'WIDTH', 'HEIGHT'))
    rectangle.add_argument('--probe', type=Path, help='Raw probe.json with inspect_frame for PetModelFrame')
    args = parser.parse_args()
    result = evaluate(args.capture_directory, args.rect, args.probe)
    print(json.dumps(result, indent=2))
    return int(not result['pass'])


if __name__ == '__main__':
    raise SystemExit(main())
