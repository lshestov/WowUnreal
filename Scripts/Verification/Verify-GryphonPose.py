"""Numerical 12340 gryphon wing landmarks and phase scoring. No image output."""

import argparse
import bisect
import struct
from functools import cache
import hashlib
import json
import math
from pathlib import Path
from statistics import median

M2_SHA256 = 'e80222d29bd4b79a513a5ee8bbc7d45e21037ec9b26a992fbd5c3eb16b6911bb'
LEFT = (10, 17, 25, 34)
RIGHT = (11, 18, 26, 35)
BONES = LEFT + RIGHT
STEP_MS = 5
CYCLE_MS = 2000
POSE_TOLERANCE = .03
SEEDED_STEPS = {
    '01-base-41-0-upper': (0, 560, 680),
    '02-rare-41-1-upper': (1, 560, 680),
    '03-rare-41-1-late-upper': (1, 1540, 1680),
    '04-base-41-0-restored': (0, 560, 680),
}


def read(data, offset, fmt):
    return struct.unpack_from("<" + fmt, data, offset)


def array(data, offset, fmt):
    count, start = read(data, offset, "II")
    size = struct.calcsize("<" + fmt)
    return [read(data, start + i * size, fmt) for i in range(count)]


def vadd(a, b):
    return tuple(x + y for x, y in zip(a, b))


def vsub(a, b):
    return tuple(x - y for x, y in zip(a, b))


def cross(a, b):
    return (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0])


def quat_rotate(q, p):
    u = q[:3]
    uv = cross(u, p)
    return tuple(x + 2 * (q[3] * y + z) for x, y, z in zip(p, uv, cross(u, uv)))


def normalized(value):
    length = math.hypot(*value)
    return tuple(x / length for x in value) if length else (0, 0, 0, 1)


def unpack_quat(value):
    return normalized([(v + 32768 if v < 0 else v - 32767) / 32767 for v in value])


def slerp(a, b, weight):
    dot = sum(x * y for x, y in zip(a, b))
    if dot < 0:
        b, dot = tuple(-y for y in b), -dot
    if dot > 0.9995:
        return normalized([x + (y - x) * weight for x, y in zip(a, b)])
    angle = math.acos(dot)
    return tuple((math.sin((1 - weight) * angle) * x + math.sin(weight * angle) * y) / math.sin(angle)
                 for x, y in zip(a, b))


def track(m2, block, clip, time, durations, fmt, default):
    interpolation, global_sequence, nt, ot, nv, ov = read(m2, block, "HhIIII")
    if global_sequence >= 0:
        clip = 0
        duration = durations[global_sequence]
        time = time % duration if duration else 0
    if clip >= min(nt, nv):
        return default
    times, values = (array(m2, offset + clip * 8, fmt) for offset, fmt in ((ot, "I"), (ov, fmt)))
    if not times:
        return default
    if len(times) != len(values) or interpolation not in (0, 1):
        raise ValueError('Unexpected wing track')
    convert = unpack_quat if fmt == "4h" else lambda x: x
    right = bisect.bisect_right([x[0] for x in times], time)
    if right == 0:
        return convert(values[0])
    a = convert(values[right - 1])
    if right == len(times) or not interpolation:
        return a
    b = convert(values[right])
    f = (time - times[right - 1][0]) / (times[right][0] - times[right - 1][0])
    return slerp(a, b, f) if fmt == "4h" else tuple(x + (y - x) * f for x, y in zip(a, b))


class Gryphon:
    def __init__(self, path):
        self.data = path.read_bytes()
        if hashlib.sha256(self.data).hexdigest() != M2_SHA256:
            raise ValueError('This phase table is calibrated to the known 12340 Gryphon_Mount.m2')
        self.clips = {row[1]: i for i, row in enumerate(array(self.data, 28, 'HHIfI4I7fhH'))
                      if row[0] == 41 and row[2] == CYCLE_MS and row[4] & 0x20}
        if set(self.clips) != {0, 1}:
            raise ValueError('Expected two embedded 2000 ms hover variations')
        self.globals = [duration for (duration,) in array(self.data, 20, 'I')]
        count, start = read(self.data, 44, 'II')
        controls = {}
        for bone in BONES:
            ancestor = bone
            while ancestor >= 0 and ancestor not in controls:
                if ancestor >= count:
                    raise ValueError('Invalid wing chain')
                offset = start + 88 * ancestor
                flags, parent = read(self.data, offset + 4, 'Ih')
                if parent >= ancestor or flags & 0x78:
                    raise ValueError('Projection requires the known non-billboard parent chain')
                controls[ancestor] = offset, parent, read(self.data, offset + 76, '3f')
                ancestor = parent
        self.controls = sorted(controls.items())
        # A bone driven by a nonconstant global clock makes clip milliseconds
        # insufficient for phase recovery. Do not silently use t mod period.
        for bone, (offset, _, _) in self.controls:
            for block, fmt in ((16, '3f'), (36, '4h'), (56, '3f')):
                _, global_id, _, _, values, at = read(self.data, offset + block, 'Hh4I')
                if global_id >= 0 and values and len(set(array(self.data, at, fmt))) > 1:
                    raise ValueError(f'Bone {bone} needs an independent global clock')

    @cache
    def sample(self, variation, ms):
        clip = self.clips[variation]
        transforms = {}
        for bone, (offset, parent, pivot) in self.controls:
            translate = track(self.data, offset+16, clip, ms, self.globals, '3f', (0., 0., 0.))
            rot = track(self.data, offset+36, clip, ms, self.globals, '4h', (0., 0., 0., 1.))
            scale = track(self.data, offset+56, clip, ms, self.globals, '3f', (1., 1., 1.))

            def transform(point, before=transforms.get(parent), p=pivot, t=translate, r=rot, s=scale):
                local = vadd(vadd(p, t), quat_rotate(r, tuple(a*b for a, b in zip(s, vsub(point, p)))))
                return before(local) if before else local

            transforms[bone] = transform
        return {bone: transforms[bone](pivot) for bone, (_, _, pivot) in self.controls if bone in BONES}

    def series(self):
        return [(variation, ms, self.sample(variation, ms))
                for variation in sorted(self.clips) for ms in range(0, CYCLE_MS, STEP_MS)]


def cyclic(a, b):
    delta = abs(a-b) % CYCLE_MS
    return min(delta, CYCLE_MS-delta)


def rms(a, b):
    return math.sqrt(sum(math.dist(p, q)**2 for p, q in zip(a, b, strict=True)) / len(a))


def signature(landmarks, kind):
    if kind == 'tip-height':
        return ((sum(landmarks[i][2] for i in (34, 35)) / 2,),)
    if kind == 'front-orthographic':
        return tuple(landmarks[i][1:] for i in BONES)
    return tuple(landmarks[i] for i in BONES)


def summarize(model):
    series = model.series()
    result = {}
    for kind in ('tip-height', 'front-orthographic', 'eight-bones-3d'):
        values = [(v, t, signature(bones, kind)) for v, t, bones in series]
        ambiguous, separations = 0, []
        closest = None
        for variation, ms, expected in values:
            error, other, tm = min((rms(expected, observed), v, t) for v, t, observed in values
                                   if v != variation or cyclic(ms, t) >= 80)
            ambiguous += error <= POSE_TOLERANCE
            separations.append(error)
            if closest is None or error < closest['rmsModelUnits']:
                closest = {'first': [variation, ms], 'second': [other, tm], 'rmsModelUnits': error}
        result[kind] = {'gridRows': len(values), 'ambiguousWithin030ModelUnits': ambiguous,
                        'medianAlternativeRms': median(separations), 'closestAlternative': closest}
    return {'modelSha256': M2_SHA256, 'sampleStepMs': STEP_MS, 'landmarks': BONES,
            'alternativesIncludeOtherVariationOrSameAtLeastMs': 80, 'signatureSeparation': result}


def ranked(model, observations, transform):
    candidates = []
    for variant, ms, landmarks in model.series():
        expected = [transform(landmarks[bone]) for bone in observations]
        if all(point is not None for point in expected):
            candidates.append((rms(expected, list(observations.values())), variant, ms))
    if not candidates:
        raise ValueError('No valid phase candidates in the calibrated view')
    candidates.sort()
    first = candidates[0]
    alternatives = [row for row in candidates if row[1] != first[1] or cyclic(row[2], first[2]) >= 80]
    return first, alternatives[0] if alternatives else None


def project(point, matrix, rect):
    values = (*point, 1.)
    x, y, _, w = (sum(values[row]*matrix[row*4+column] for row in range(4)) for column in range(4))
    if w <= 0.:
        return None
    left, top, right, bottom = rect
    return left + (x/w+1)*(right-left)/2, top + (1-y/w)*(bottom-top)/2


def match(model, path):
    sample = json.loads(path.read_bytes())
    observations = {int(key): value for key, value in sample['landmarksPixels'].items()}
    if not set(observations) <= set(BONES) or len(set(LEFT)&observations.keys()) < 2 or len(set(RIGHT)&observations.keys()) < 2:
        raise ValueError('Supply at least two unambiguous corresponding landmarks per wing')
    matrix, rect = sample['modelToClipRowMajor'], sample['viewportRect']
    if len(matrix) != 16 or len(rect) != 4 or rect[2] <= rect[0] or rect[3] <= rect[1]:
        raise ValueError('Supply an independently calibrated model-to-clip matrix and viewport rectangle')
    best, other = ranked(model, observations, lambda point: project(point, matrix, rect))
    return {'phaseCandidateOnly': True, 'rmsPixelsVariationMs': best, 'alternateRmsPixelsVariationMs': other}


def verify(model, path, seeded=False):
    report = json.loads(path.read_bytes())
    if not report.get('passed'):
        raise ValueError('Use a successful Development probe')
    frames = []
    for label, row in report['ui'].items():
        if not label.startswith('mount-phase:'):
            continue
        observations = {pose['m2Bone']: pose['modelUnits'] for pose in row.get('bones', [])}
        if not row.get('valid') or set(observations) != set(BONES) or row['displayId'] != 17697:
            raise ValueError(f'{label}: missing gryphon/bone snapshot')
        best, other = ranked(model, observations, lambda point: point)
        reported_ms = row['seconds'] * 1000.
        reported_variant = row['variation']
        clip_residual = (rms(tuple(observations.values()),
            tuple(model.sample(reported_variant, reported_ms)[bone] for bone in observations))
            if row['clip'] == 41 and reported_variant in model.clips else None)
        frame_delta = (row['screenshotEngineFrame'] - row['boneFrame']) % (1 << 32)
        frames.append({'frame': label.removeprefix('mount-phase:'), 'reportedMs': reported_ms,
            'reportedVariation': reported_variant, 'clip': row['clip'], 'boneFrame': row['boneFrame'],
            'screenshotEngineFrame': row['screenshotEngineFrame'], 'boneFrameAge': frame_delta,
            'blending': row['blending'], 'duration': row['duration'], 'playRate': row['playRate'],
            'fitRmsModelUnitsVariationMs': best,
            'alternateRmsModelUnitsVariationMs': other, 'reportedPoseRmsModelUnits': clip_residual,
            'alternateWithinTolerance': bool(other and other[0] <= POSE_TOLERANCE),
            'phaseDistanceMs': cyclic(reported_ms, best[2])})
    if not frames:
        raise ValueError('No sampled screenshots. Use mountPhase on the Development capture steps.')
    steady = [f for f in frames if not f['blending'] and f['clip'] == 41]
    accepted = bool(steady) and all(f['boneFrameAge'] <= 1 and f['reportedPoseRmsModelUnits'] is not None
               and f['reportedPoseRmsModelUnits'] <= POSE_TOLERANCE for f in steady)
    if seeded:
        accepted = accepted and len(steady) == len(frames) == len(SEEDED_STEPS)
        accepted = accepted and {f['frame'] for f in frames} == set(SEEDED_STEPS)
        for frame in steady:
            expected = SEEDED_STEPS.get(frame['frame'])
            if expected:
                variant, start, end = expected
                frame['matchesSeededWindow'] = (frame['reportedVariation'] == variant
                    and start <= frame['reportedMs'] <= end + 50
                    and abs(frame['duration'] - 2.) < 1e-4 and abs(frame['playRate'] - 1.) < 1e-4)
                accepted = accepted and frame['matchesSeededWindow']
    return {'acceptedSteadyPose': accepted, 'steadyFrameCount': len(steady),
            'pngCallbackIsNotRenderThreadPoseProof': True, 'frames': frames}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument('--summarize', action='store_true')
    mode.add_argument('--probe', type=Path)
    mode.add_argument('--calibrated', type=Path)
    parser.add_argument('--seeded', action='store_true', help='Require all four captures in 290-gryphon-phase-review.json')
    parser.add_argument('--m2', type=Path, required=True, help='Local Gryphon_Mount.m2 from build 12340')
    args = parser.parse_args()
    model = Gryphon(args.m2)
    result = (summarize(model) if args.summarize else verify(model, args.probe, args.seeded) if args.probe
              else match(model, args.calibrated))
    print(json.dumps(result, indent=2))
    return int(args.probe is not None and not result['acceptedSteadyPose'])


if __name__ == '__main__':
    raise SystemExit(main())
