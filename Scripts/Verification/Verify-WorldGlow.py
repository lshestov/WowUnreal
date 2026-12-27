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


def stock_wave_sampler(time_seconds):
    # PassGlowWave creates a signed V8U8 texture from the engine's cubic sine.
    lut = []
    for i in range(128):
        whole, part = divmod(i / 64 - 0.5, 1)
        amplitude = 1 - (6 - 4 * part) * part ** 2
        signed = -amplitude if whole % 2 else amplitude
        lut.append(max(-1, min(127, int(signed * 128)) / 127))

    time_ms = int(time_seconds * 1000)
    phase_x, phase_y = (time_ms % period / period for period in (3174, 2805))
    angle = math.radians(10)
    cosine, sine = math.cos(angle), math.sin(angle)

    def sample(coord):
        texel = coord * 128 - 0.5
        index = math.floor(texel)
        blend = texel - index
        return lut[index % 128] * (1 - blend) + lut[(index + 1) % 128] * blend

    def wave(x, y):
        u, v = (x + 0.5) / 128, (y + 0.5) / 128
        return (sample(u * cosine - v * sine + phase_x),
                sample((u * sine + v * cosine) * 0.88 + phase_y))

    return wave


def stock_effect(width, height, color, glow, blur, wave_time=None, death=False):
    w, h = max(1, width // 4), max(1, height // 4)
    wave = stock_wave_sampler(wave_time) if wave_time is not None else None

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
        quarter_x, quarter_y = x * w / width, y * h / height
        if wave is None:
            scene = color(x, y)
        else:
            dx, dy = wave(x, y)
            scene = filter_texture(color, width, height, x + 3 * dx, y + 3 * dy)
            quarter_x += 0.75 * dx
            quarter_y += 0.75 * dy
        blurred = filter_texture(vertical, w, h, quarter_x, quarter_y)
        if death:
            # 12340 applies its death tint to the boosted scene before clipping.
            rgb = [(s + b*b*glow/255) / 255 for s, b in zip(scene, blurred)]
            y0 = min(1.0, sum(c*w for c, w in zip(rgb, (.299, .587, .144))))
            return quantize(255*y0 + k*4*y0*(1-y0) for k in (83, 147, 168))
        return quantize((direct * (1 - blur) + diffuse * blur + (diffuse ** 2) * glow / 255
                         for direct, diffuse in zip(scene, blurred)))

    return result


def self_test():
    base = (70, 116, 179)
    uniform = stock_effect(1280, 900, lambda *_: base, .647, 0)
    expected = quantize(c + .647 * c * c / 255 for c in base)
    assert uniform(0, 0) == uniform(490, 180) == uniform(1279, 899) == expected
    # Black and white are fixed points. A half-tone picks up the full tint.
    half = stock_effect(32, 32, lambda *_: (124, 124, 124), 0, 0, death=True)
    assert half(16, 16) == (211, 255, 255)
    assert stock_effect(32, 32, lambda *_: (0, 0, 0), 1, 0, death=True)(0, 0) == (0, 0, 0)
    # A striped odd-sized viewport detects transposed coordinates and edge bleed.
    gradient = lambda x, y: (min(x, 255), max(0, 255 - y), 30)
    scaled = stock_effect(531, 301, gradient, 0, 1)
    assert scaled(530, 150)[0] == 255 and scaled(250, 300)[1] == 0
    assert scaled(52, 126)[1] > scaled(52, 244)[1] and scaled(380, 126)[1] == scaled(52, 126)[1]
    assert scaled(380, 126)[0] > scaled(52, 126)[0] and scaled(52, 244)[0] == scaled(52, 126)[0]

    # At (32, 48) the ramp changes by four code values per source pixel.
    # Test the moving taps separately from the half-pixel bias in the box pass.
    ramp = lambda x, y: (min(255, max(0, 128 + (x - 32) * 4)),
                        min(255, max(0, 128 + (y - 48) * 4)), 30)
    assert stock_effect(128, 128, ramp, 0, 0)(32, 48) == (128, 128, 30)
    assert stock_effect(128, 128, ramp, 0, 0, 0.0)(32, 48) == (139, 137, 30)
    assert stock_effect(128, 128, ramp, 0, 0, 0.8)(32, 48) == (133, 119, 30)
    assert stock_effect(128, 128, ramp, 0, 1, 0.8)(32, 48) == (131, 117, 30)
    border = lambda x, y: (255 if x == 0 else 0, 255 if y == 127 else 0, 30)
    assert stock_effect(128, 128, border, 0, 0, 0.8)(127, 127) == (0, 255, 30)


def run(arguments):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('off', type=Path)
    parser.add_argument('on', type=Path, nargs='?')
    parser.add_argument('--glow', type=float, default=165 / 255)
    parser.add_argument('--blur', type=float, help='Blend with the blurred image. Defaults to 84/255 underwater and 0 otherwise.')
    parser.add_argument('--death', action='store_true', help='Use the released-spirit filter on the same lighting')
    parser.add_argument('--wave-time', type=float, metavar='SECONDS', help='Apply underwater distortion at this elapsed time')
    parser.add_argument('--rect', type=int, nargs=4, metavar=('X', 'Y', 'WIDTH', 'HEIGHT'), default=(920, 318, 17, 6))
    parser.add_argument('--max-error', type=float, help='Fail if any mean absolute channel error exceeds this value on the 0..255 scale')
    args = parser.parse_args(arguments)
    if args.max_error is not None and (not args.on or not math.isfinite(args.max_error) or args.max_error < 0):
        parser.error('--max-error requires an on capture and a nonnegative, finite tolerance')
    if args.wave_time is not None and (not math.isfinite(args.wave_time * 1000) or args.wave_time < 0):
        parser.error('--wave-time requires nonnegative, finite seconds')
    if args.death and (args.wave_time is not None or args.blur not in (None, 0)):
        parser.error('Death replaces the wave and blur passes')
    blur = args.blur
    if blur is None:
        blur = 0.0 if args.wave_time is None else 84 / 255
    width, height, base = read_png(args.off)
    x, y, w, h = args.rect
    if not (0 <= x < x + w <= width and 0 <= y < y + h <= height):
        raise ValueError('Sample rectangle lies outside the viewport')
    predicted = stock_effect(width, height, base, args.glow, blur, args.wave_time, death=args.death)
    patch = [(i, j) for j in range(y, y+h) for i in range(x, x+w)]
    by_channel = lambda fn: [round(statistics.mean(values), 2) for values in zip(*(fn(*p) for p in patch))]
    result = dict(rect=args.rect, count=len(patch), glow=args.glow, blur=blur,
                  off=by_channel(base), predicted=by_channel(predicted))
    if args.wave_time is not None:
        result['waveTimeSeconds'] = args.wave_time
    if args.death:
        result['death'] = True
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
        print('Uniform, death, odd-size view-rect and underwater wave controls passed')
    else:
        run(sys.argv[1:])
