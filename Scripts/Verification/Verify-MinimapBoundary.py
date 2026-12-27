"""Read the exact 1280x900 captures from 252-minimap-boundary.json."""

import argparse
import json
from pathlib import Path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('run', type=Path, help='Run directory, or one reference screenshot with --baseline')
    parser.add_argument('--baseline', action='store_true', help='Require the measured original leaked scanline')
    args = parser.parse_args()
    from PIL import Image

    def frame(path):
        with Image.open(path) as image:
            if image.size != (1280, 900):
                raise ValueError(f'{path} must be a 1280x900 capture')
            return image.convert('RGB')

    def count(image, box, threshold):
        return sum(max(image.getpixel((x, y))) > threshold
                   for y in range(box[1], box[3]) for x in range(box[0], box[2]))

    overlap = frame(args.run if args.baseline else args.run / '01-border-zoom0.png')
    report = {
        'colored_at_seam': count(overlap, (1152, 48, 1220, 52), 2),
        'colored_on_southern_shore': count(overlap, (1170, 155, 1207, 163), 18),
    }
    if args.baseline:
        passes = report['colored_at_seam'] == 68 and report['colored_on_southern_shore'] >= 150
    else:
        zoom5 = frame(args.run / '02-void-zoom5.png')
        ground = frame(args.run / '03-hellfire-ground-zoom0.png')
        report['colored_at_zoom5_control'] = count(zoom5, (1166, 112, 1211, 142), 2)
        report['colored_at_hellfire_control'] = count(ground, (1166, 112, 1211, 142), 18)
        passes = (report['colored_at_seam'] == report['colored_at_zoom5_control'] == 0
                  and report['colored_on_southern_shore'] >= 150
                  and report['colored_at_hellfire_control'] >= 900)
    print(json.dumps(dict(passed=passes, **report), indent=2))
    return int(not passes)


if __name__ == '__main__':
    raise SystemExit(main())
