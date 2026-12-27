"""Compare captures with the stock SDR glow passes and the same camera."""
import argparse
from functools import cache
import json
import math
from pathlib import Path
import statistics
import struct
import zlib


def read_png(path):
    data = path.read_bytes()
    if not data.startswith(b'\x89PNG\r\n\x1a\n'):
        raise ValueError(f'Expected a PNG capture at {path}')
    offset = 8
    image_data = []
    while offset < len(data):
        size, kind = struct.unpack_from('>I4s', data, offset)
        payload = data[offset + 8:offset + 8 + size]
        if kind == b'IHDR':
            width, height, depth, mode, _, _, interlaced = struct.unpack('>2I5B', payload)
        if kind == b'IDAT':
            image_data.append(payload)
        offset += size + 12
    if depth != 8 or mode not in (2, 6) or interlaced:
        raise ValueError(f'Unsupported PNG encoding in {path}')
    channels = 3 if mode == 2 else 4
    stride = width * channels
    data = zlib.decompress(b''.join(image_data))
    rows = []
    previous = bytearray(stride)
    for y in range(height):
        offset = y * (stride + 1)
        mode = data[offset]
        row = bytearray(data[offset + 1:offset + 1 + stride])
        for x, val in enumerate(row):
            a, c = (row[x - channels], previous[x - channels]) if x >= channels else (0, 0)
            b = previous[x]
            p = a + b - c
            pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
            paeth = a if pa <= pb and pa <= pc else b if pb <= pc else c
            row[x] = (val + (0, a, b, (a + b) // 2, paeth)[mode]) % 256
        rows.append(row)
        previous = row

    def pixel(x, y):
        return tuple(rows[y][x * channels:x * channels + 3])

    return width, height, pixel


def filter_texture(pixel, width, height, x, y):
    x = min(max(x, 0.0), width - 1.0)
    y = min(max(y, 0.0), height - 1.0)
    i, j = int(x), int(y)
    u, v = x - i, y - j
    pixels = (pixel(i, j), pixel(min(i + 1, width - 1), j),
              pixel(i, min(j + 1, height - 1)), pixel(min(i + 1, width - 1), min(j + 1, height - 1)))
    return weighted(pixels, ((1 - u) * (1 - v), u * (1 - v), (1 - u) * v, u * v))


def weighted(colors, weights):
    return tuple(sum(value * weight for value, weight in zip(channel, weights))
                 for channel in zip(*colors))


def quantize(rgb):
    return tuple(round(min(max(0, ch), 255)) for ch in rgb)


def stock_effect(width, height, color, glow, blur):
    w, h = max(1, width // 4), max(1, height // 4)

    @cache
    def box(x, y):
        center_x, center_y = x * width / w, y * height / h
        return quantize(weighted([
            filter_texture(color, width, height, center_x + u, center_y + v)
            for u, v in ((-1.5, -1.5), (0.5, -1.5), (0.5, 0.5), (-1.5, 0.5))
        ], (0.25,) * 4))

    offsets = (-2.5, -0.5, 0.5, 2.5)
    weights = (0.125, 0.375, 0.375, 0.125)

    @cache
    def horizontal(x, y):
        return quantize(weighted([filter_texture(box, w, h, x + offset, y) for offset in offsets], weights))

    @cache
    def vertical(x, y):
        return quantize(weighted([filter_texture(horizontal, w, h, x, y + offset) for offset in offsets], weights))

    def result(x, y):
        blurred = filter_texture(vertical, w, h, x * w / width, y * h / height)
        scene = color(x, y)
        return quantize((direct * (1 - blur) + diffuse * blur + (diffuse ** 2) * glow / 255
                         for direct, diffuse in zip(scene, blurred)))

    return result


def self_test():
    base = (70, 116, 179)
    uniform = stock_effect(1280, 900, lambda *_: base, .647, 0)
    expected = quantize(c + .647 * c * c / 255 for c in base)
    assert uniform(0, 0) == uniform(490, 180) == uniform(1279, 899) == expected
    # A striped odd-sized viewport detects transposed coordinates and edge bleed.
    gradient = lambda x, y: (min(x, 255), max(0, 255 - y), 30)
    scaled = stock_effect(531, 301, gradient, 0, 1)
    assert scaled(530, 150)[0] == 255 and scaled(250, 300)[1] == 0
    assert scaled(52, 126)[1] > scaled(52, 244)[1] and scaled(380, 126)[1] == scaled(52, 126)[1]
    assert scaled(380, 126)[0] > scaled(52, 126)[0] and scaled(52, 244)[0] == scaled(52, 126)[0]


def run(arguments):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('off', type=Path)
    parser.add_argument('on', type=Path, nargs='?')
    parser.add_argument('--glow', type=float, default=165 / 255)
    parser.add_argument('--blur', type=float, default=0.0)
    parser.add_argument('--rect', type=int, nargs=4, metavar=('X', 'Y', 'WIDTH', 'HEIGHT'), default=(920, 318, 17, 6))
    parser.add_argument('--max-error', type=float, help='Fail if any mean absolute channel error exceeds this value on the 0..255 scale')
    args = parser.parse_args(arguments)
    if args.max_error is not None and (not args.on or not math.isfinite(args.max_error) or args.max_error < 0):
        parser.error('--max-error requires an on capture and a nonnegative, finite tolerance')
    width, height, base = read_png(args.off)
    x, y, w, h = args.rect
    if not (0 <= x < x + w <= width and 0 <= y < y + h <= height):
        raise ValueError('Sample rectangle lies outside the viewport')
    predicted = stock_effect(width, height, base, args.glow, args.blur)
    patch = [(i, j) for j in range(y, y+h) for i in range(x, x+w)]
    by_channel = lambda fn: [round(statistics.mean(values), 2) for values in zip(*(fn(*p) for p in patch))]
    result = dict(rect=args.rect, count=len(patch), glow=args.glow, blur=args.blur,
                  off=by_channel(base), predicted=by_channel(predicted))
    if args.on:
        enabled_width, enabled_height, enabled = read_png(args.on)
        if (width, height) != (enabled_width, enabled_height):
            raise ValueError('The captures must cover the same viewport')
        measured_error = lambda i, j: tuple(abs(a - b) for a, b in zip(enabled(i, j), predicted(i, j)))
        result['on'] = by_channel(enabled)
        errors = [statistics.mean(values) for values in zip(*(measured_error(*p) for p in patch))]
        result['meanAbsoluteRgbError'] = [round(error, 2) for error in errors]
    print(json.dumps(result, indent=2))
    if args.max_error is not None and max(errors) > args.max_error:
        raise SystemExit('Measured glow is outside the requested tolerance')


if __name__ == '__main__':
    import sys

    self_test()
    if sys.argv[1:] == ['--self-test']:
        print('Uniform and odd-size view-rect controls passed')
    else:
        run(sys.argv[1:])
