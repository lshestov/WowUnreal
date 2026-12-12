"""Compare renderer feedback with portal paths and decode minimap transitions."""

import argparse
import json
import math
from pathlib import Path
import re


FULL_SCREEN = (-1., -1., 1., 1.)
EXTERIOR = 0x8
SKIP_RENDER = 0x10000
MAX_DEPTH = 10
LOG_TIME = r'^\[(\d{4}\.\d\d\.\d\d-\d\d\.\d\d\.\d\d:\d{3})\]'
ROOM = re.compile(LOG_TIME + r'.*WMO location: root=(\d+) nameset=(\d+) group=(-?\d+) area=(\d+) floor=(\d+) indoors=(\d+) minimap=(\d+)')
TRANSFER = re.compile(LOG_TIME + r'.*LogWowPacket: (?:NEW_WORLD|LOGIN_VERIFY_WORLD): map=(\d+)')


def write_json(path, value):
    path.write_text(json.dumps(value, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')


def clip_polygon(vertices, plane):
    if not vertices:
        return []
    result = []
    previous = vertices[-1]
    distance = plane(previous)
    for point in vertices:
        next_distance = plane(point)
        if (distance >= 0) != (next_distance >= 0):
            t = distance / (distance - next_distance)
            result.append(tuple(a + (b - a) * t for a, b in zip(previous, point)))
        if next_distance >= 0:
            result.append(point)
        previous, distance = point, next_distance
    return result


def portal_rectangle(vertices):
    # UE view-projection uses Direct3D clip space, with reversed Z. Clip
    # homogeneous edges before the perspective divide, including near plane.
    if not all(len(point) == 4 and all(math.isfinite(v) for v in point) for point in vertices):
        return None
    planes = (lambda p: p[3] - 1e-6, lambda p: p[3] + p[0], lambda p: p[3] - p[0],
              lambda p: p[3] + p[1], lambda p: p[3] - p[1], lambda p: p[2], lambda p: p[3] - p[2])
    for plane in planes:
        vertices = clip_polygon(vertices, plane)
    if len(vertices) < 3:
        return None
    xs = [x / w for x, _, _, w in vertices]
    ys = [y / w for _, y, _, w in vertices]
    return min(xs), min(ys), max(xs), max(ys)


def intersection(a, b):
    result = max(a[0], b[0]), max(a[1], b[1]), min(a[2], b[2]), min(a[3], b[3])
    return result if min(result[2] - result[0], result[3] - result[1]) > .001 else None


def covers(a, b):
    return a[0] <= b[0] and a[1] <= b[1] and a[2] >= b[2] and a[3] >= b[3]


def traverse(root):
    groups = {g['index']: g for g in root['groups'] if g['hasGroupData']}
    room = root['cameraGroup']
    if room in groups:
        seeds, basis = [room], 'physical-camera-room'
    else:
        interior_boxes = [i for i, g in groups.items() if g['eyeInBounds'] and not g['flags'] & EXTERIOR]
        exterior_frustum = [i for i, g in groups.items() if g['flags'] & EXTERIOR and g.get('inFrustum')]
        seeds = sorted(set(interior_boxes + exterior_frustum))
        basis = 'uncertain-bounds-and-exterior' if interior_boxes else 'exterior-frustum'
    rects = [portal_rectangle(p['clipVertices']) for p in root['portals']]
    stack = [(group, -1, FULL_SCREEN, []) for group in seeds]
    coverage, paths, exterior_exits, unavailable = {}, {}, set(), set()
    while stack:
        group, previous, rect, path = stack.pop()
        if group not in groups:
            unavailable.add(group)
            continue
        if groups[group]['flags'] & SKIP_RENDER:
            continue
        key = group, previous
        visited = coverage.setdefault(key, [])
        if any(depth <= len(path) and covers(other, rect) for depth, other in visited):
            continue
        visited.append((len(path), rect))
        if group not in paths or len(path) < len(paths[group]):
            paths[group] = path
        if len(path) >= MAX_DEPTH:
            continue
        for edge in groups[group]['exits']:
            portal, target, side = edge['portal'], edge['to'], edge['side']
            if target in (previous, 0xFFFF) or not 0 <= portal < len(rects) or rects[portal] is None:
                continue
            if root['portals'][portal]['eyeSide'] * (-1 if side < 0 else 1) < -.01:
                continue
            window = intersection(rect, rects[portal])
            if window is None:
                continue
            if target in groups and groups[target]['flags'] & EXTERIOR:
                if not groups[group]['flags'] & EXTERIOR:
                    exterior_exits.add(target)
                continue
            stack.append((target, group, window, [*path, portal]))
    return paths, seeds, basis, sorted(exterior_exits), sorted(unavailable)


def compare_root(root):
    paths, seeds, basis, exits, unavailable = traverse(root)
    visible = {g['index'] for g in root['groups'] if g.get('meshVisible') and g.get('recentOnScreen')}
    frustum = {g['index'] for g in root['groups'] if g.get('meshVisible') and g.get('inFrustum')}
    claimed = set(paths) | set(exits)
    eligible = {g['index'] for g in root['groups'] if not g['flags'] & (EXTERIOR | SKIP_RENDER)}
    unexplained = sorted(visible & frustum & eligible - claimed)
    rows = {g['index']: g for g in root['groups']}
    return {
        'root': root['root'], 'path': root['path'], 'moving': root['moving'], 'seedBasis': basis, 'seedGroups': seeds,
        'reachableByPortalPath': paths, 'exteriorEndsOfPortalPaths': exits, 'missingConnectedGroups': unavailable,
        'frustumEligibleGroups': sorted(frustum), 'recentlyOnScreenGroups': sorted(visible),
        'observedInteriorGroupsOutsidePrediction': unexplained,
        'outsidePredictionLod0Triangles': sum(rows[i].get('lod0Triangles', 0) for i in unexplained),
        'outsidePredictionNaniteAssetTriangles': sum(rows[i].get('naniteAssetTriangles', 0) for i in unexplained),
        'outsidePredictionCollisionGroups': [i for i in unexplained if any(rows[i].get(f) for f in ('blocksPawn', 'blocksCamera', 'blocksVisibility'))],
        'outsidePredictionShadowCasters': [i for i in unexplained if rows[i].get('castsShadow')],
    }


def analyze(probe):
    report = json.loads(probe.read_text(encoding='utf-8-sig'))
    profiles = {step['label']: step['profile'] for step in report.get('steps', []) if step.get('op') == 'profile' and 'label' in step}
    draws = {}
    for key, sample in report.get('ui', {}).items():
        if not key.startswith('wmo:'):
            continue
        label = key.removeprefix('wmo:')
        details = {'map': sample['mapId'], 'cameraRoom': sample['cameraRoom'], 'physicalFloor': sample['physicalFloor'],
                   'deckParentRoom': sample.get('deckParentRoom'), 'cameraCollisionRays': sample['cameraCollisionRays'],
                   'roots': [compare_root(root) for root in sample['roots']]}
        end = report['ui'].get(f'wmo:{label}-after-profile')
        if label in profiles and end:
            shift = math.dist(sample['cameraUE'], end['cameraUE']) / 100
            details['profile'] = {metric: value for metric, value in profiles[label].items()
                                  if metric in ('frameMs', 'renderThreadMs', 'gameThreadMs', 'gpuMs', 'drawCalls')}
            details['profileCameraShiftYards'] = shift
            details['profileCameraRotationDelta'] = max(abs((a - b + 180) % 360 - 180)
                for a, b in zip(sample['cameraRotation'], end['cameraRotation']))
            details['profileFloorStable'] = all(sample['physicalFloor'][field] == end['physicalFloor'][field]
                for field in ('root', 'group', 'floor'))
            details['profileStreamingIdleAtBothEnds'] = bool(sample.get('streamingIdle') and end.get('streamingIdle'))
            details['profileCandidateSetsStable'] = [compare_root(r)['observedInteriorGroupsOutsidePrediction'] for r in end['roots']] == [
                r['observedInteriorGroupsOutsidePrediction'] for r in details['roots']]
        draws[label] = details
    return {'nativeProbePassed': report.get('passed'), 'samples': draws}


def read_transitions(log):
    rooms, transfers = [], []
    with log.open(encoding='utf-8-sig', errors='replace') as stream:
        for line in stream:
            if match := ROOM.search(line):
                rooms.append(dict(zip(('time', 'root', 'nameset', 'group', 'area', 'floor', 'indoors', 'minimap'),
                                      (match[1], *map(int, match.groups()[1:])))))
            if match := TRANSFER.search(line):
                transfers.append({'time': match[1], 'map': int(match[2])})
    return {'worldPackets': transfers, 'minimapSelection': rooms}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest='command', required=True)
    for name in ('analyze', 'transitions'):
        command = commands.add_parser(name)
        command.add_argument('input', type=Path)
        command.add_argument('output', type=Path)
    args = parser.parse_args()
    write_json(args.output, (analyze if args.command == 'analyze' else read_transitions)(args.input))


if __name__ == '__main__':
    main()
