"""Compare Hellfire motion PNGs against legacy fallback and same-POV static sky captures."""

import argparse
from dataclasses import dataclass
from functools import cache
import json
import math
from pathlib import Path
import runpy
import statistics


HERE = Path(__file__).resolve().parent
DEFAULT_ROUTE = HERE/'291-sky-probe.json'
PNG = runpy.run_path(str(HERE/'Verify-WorldGlow.py'))
READ_PNG, FILTER = PNG['read_png'], PNG['filter_texture']
# Independently marked top of the control renders. The region avoids the
# silhouette of the WDL, higher cliff on the right, and legacy moon at x1200.
ROI = (.08, .07, .88, .43)
MIN_SUPPORT = 400
LAGS_MS = (2, 4, 8, 16, 33, 66, 100)


@dataclass(frozen=True)
class View:
    position: tuple
    target: tuple
    fov: float

    def rot(self):
        # WowPerformanceTestGameMode reports -UEYaw. The determinant of the
        # WowToUE transform flips the Y coordinate used to get UEYaw.
        x, y, z = (b-a for a, b in zip(self.position, self.target))
        return math.atan2(y,x), math.atan2(z, math.hypot(x,y))

    def basis(self):
        yaw, pitch = self.rot()
        cp, sp, cy, sy = math.cos(pitch), math.sin(pitch), math.cos(yaw), math.sin(yaw)
        return (
            (cp*cy, cp*sy, sp),
            (sy, -cy, 0.),
            (-sp*cy, -sp*sy, cp),
        )


def load_json(path):
    return json.loads(path.read_bytes())


def read_route(path):
    steps = load_json(path)['steps']
    step = next(s for s in steps if s['name'] == 'hellfire-jerk')
    if step['map'] != 530 or step['position'] == step['end'] or not step['motionFrames']:
        raise ValueError('Expected paired Hellfire motion samples on map 530')
    return step, next(s for s in steps if s['name'] == 'hellfire-full')


def read_motion(directory, step):
    report = load_json(directory / 'runtime.json')
    if not report['passed'] or report['networkLogin']:
        raise ValueError(f'Use a successful offline route: {directory}')
    row = next(s for s in report['steps'] if s['name'] == step['name'])
    samples = row['motionSamples']
    if len(samples) != step['motionFrames'] or any(a['alpha'] >= b['alpha'] for a,b in zip(samples,samples[1:])):
        raise ValueError('Incomplete or unordered motion sample list')
    landmarks = [('initial', 0., None)]
    for i, sample in enumerate(samples, 1):
        name = f'{step["name"]}-move-{i:03d}'
        alpha = sample['alpha']
        if sample['file'] != name+'.png' or not 0. < alpha < 1.:
            raise ValueError(f'Invalid motion sample {sample}')
        landmarks.append((name, alpha, sample))
        check_view(sample, at_alpha(step, alpha))
    landmarks.append((step['name'], 1., None))
    return landmarks


def at_alpha(step, alpha):
    position = tuple(a+(b-a)*alpha for a,b in zip(step['position'], step['end'], strict=True))
    return View(position, tuple(step['target']), step['horizontalFov'])


def check_view(sample, view):
    angles = tuple(math.degrees(x) for x in view.rot())
    errors = [abs(((got-expected+180)%360)-180)
              for got, expected in zip((sample['yaw'],sample['pitch']), angles)]
    if (max(errors) > .01 or math.dist(tuple(sample[k] for k in ('x','y','z')),view.position) > .005
            or abs(sample['horizontalFov']-view.fov) > .005):
        raise ValueError(f'Motion request coordinates disagree with known route: {sample}')


def stop_name(name):
    return f'stop-{name}'


def stop_spec(step, poses):
    return {'steps':[{'name':stop_name(name), 'map':step['map'], 'position':list(view.position),
                      'target':list(view.target), 'horizontalFov':view.fov, 'initial':1, 'settle':4, 'duration':1}
                     for name,alpha,_ in poses for view in (at_alpha(step,alpha),)]}


def in_sky(x, y, w, h):
    left, top, right, bottom = ROI
    return left*w <= x+.5 <= right*w and top*h <= y+.5 <= bottom*h


def dot(a,b):
    return sum(x*y for x,y in zip(a,b))


def ray_matrix(to_view, source_view, tw, th, sw, sh):
    target, source = to_view.basis(), source_view.basis()
    target_f = (tw/2) / math.tan(math.radians(to_view.fov/2))
    source_f = (sw/2) / math.tan(math.radians(source_view.fov/2))
    # Coefficients mapping a target pixel to source camera space. This
    # reprojects the sky's angles only. It never warps terrain for a claim.
    coefficients = [[dot(t,s) for t in target] for s in source]

    def warp(x, y):
        ray = (1., (x+.5-tw/2)/target_f, (th/2-y-.5)/target_f)
        z, sx, sy = (dot(row, ray) for row in coefficients)
        if z <= 0.:
            return None
        u, v = sw/2-.5 + source_f*sx/z, sh/2-.5 - source_f*sy/z
        return (u,v) if in_sky(u,v,sw,sh) else None
    return warp


@cache
def read_image(path):
    return READ_PNG(path)


def lookup(image, u, v):
    width, height, pixel = image
    return FILTER(pixel, width, height, u, v)


def sampled(image):
    width, height, pixel = image
    return [(x,y,pixel(x,y)) for y in range(0,height,6) for x in range(0,width,6) if in_sky(x,y,width,height)]


def distance(a,b):
    return max(abs(x-y) for x,y in zip(a,b))


def metrics(errors):
    if not errors:
        return {'support':0, 'mean':None, 'p90':None}
    ordered = sorted(errors)
    return {'support':len(ordered), 'mean':statistics.mean(ordered), 'p90':ordered[(len(ordered)-1)*90//100]}


def prediction(view, source_view, to_image, source_image):
    warp = ray_matrix(view, source_view, *to_image[:2], *source_image[:2])
    def pixel(x,y):
        transformed = warp(x,y)
        return lookup(source_image,*transformed) if transformed is not None else None
    return pixel


def direct(image, size):
    if image[:2] != size:
        raise ValueError('Matched 1280×900 render configuration is required for direct pixel controls')
    return image[2]


def compare(samples, current, other):
    errors = [[],[],[]]
    for x,y,observed in samples:
        a,b = current(x,y),other(x,y)
        if a is not None and b is not None:
            errors[0].append(distance(observed,a))
            errors[1].append(distance(observed,b))
            errors[2].append(distance(a,b))
    return dict(zip(('current','alternative','separation'), map(metrics,errors)))


def close(row):
    return row['support'] >= MIN_SUPPORT and row['mean'] <= 4. and row['p90'] <= 8.


def identifiable(pair):
    return pair['separation']['support'] >= MIN_SUPPORT and pair['separation']['mean'] >= 5.


def stronger(pair):
    return identifiable(pair) and pair['alternative']['mean']+2. <= pair['current']['mean']*.70


def verdict(legacy_pixel, accepted, distinguish, alternatives):
    if close(legacy_pixel):
        return 'legacy-fallback'
    if any(stronger(pair) and close(pair['alternative']) for pair in alternatives.values()):
        if stronger(alternatives.get('frozen-start', {'separation':{'support':0}})):
            return 'frozen-start'
        return 'lagged-pov'
    if accepted is None or not identifiable(distinguish):
        return 'inconclusive-current-template'
    if not close(accepted):
        return 'different-from-current-pov'
    if not any(map(identifiable,alternatives.values())):
        return 'inconclusive-pov-separation'
    return 'current-pov'


def inspect_stops(stops, spec):
    runtime = load_json(stops/'runtime.json')
    expected = [s['name'] for s in spec['steps']]
    got = [s['name'] for s in runtime['steps']]
    if not runtime['passed'] or runtime['networkLogin'] or got != expected:
        raise ValueError(f'Stop capture report does not match the offline spec: {expected}')


def analyze(directory, legacy_dir, baseline_dir, stops, spec, step, baseline, poses):
    first = read_image(baseline_dir/'hellfire-full.png')
    same = read_image(baseline_dir/'hellfire-return.png')
    first_view = View(tuple(baseline['position']),tuple(baseline['target']),baseline['horizontalFov'])
    first_legacy = read_image(legacy_dir/'hellfire-full.png')
    first_samples = sampled(first)
    baseline_repeat = compare(first_samples,first[2],direct(same,first[:2]))
    baseline_separation = compare(first_samples,first[2],direct(first_legacy,first[:2]))
    legacy_poses = {name:at_alpha(step,alpha) for name,alpha,_ in read_motion(legacy_dir,step)}
    if stops:
        inspect_stops(stops,spec)
    output = []
    eye = at_alpha(step,0.)
    initial_stop = read_image(stops/(stop_name('initial')+'.png')) if stops else None
    for index,(frame,alpha,meta) in enumerate(poses[1:],1):
        filename = frame+'.png'
        image, legacy = (read_image(f/filename) for f in (directory,legacy_dir))
        if image[:2] != legacy[:2] or image[:2] != first[:2]:
            raise ValueError('Inconsistent sky framebuffer sizes')
        samples = sampled(image)
        size = image[:2]
        view = at_alpha(step,alpha)
        legacy_pixel = direct(legacy,size)
        fallback = metrics([distance(p,legacy_pixel(x,y)) for x,y,p in samples])
        reference_angle = prediction(view,first_view,image,first)
        anchor = metrics([distance(p,b) for x,y,p in samples if (b:=reference_angle(x,y)) is not None])
        prior = at_alpha(step,poses[index-1][1])
        accepted = distinguish = None
        alternatives = {}
        if stops:
            static = read_image(stops/(stop_name(frame)+'.png'))
            current = direct(static,size)
            accepted = metrics([distance(p,current(x,y)) for x,y,p in samples])
            # Keep fallback comparison at the same camera when there is enough
            # overlap. The direct off-image comparison remains visible in JSON.
            fallback_matching = prediction(view,legacy_poses[frame],image,legacy)
            distinguish = compare(samples,current,fallback_matching)
            alternatives['frozen-start'] = compare(samples,current,direct(initial_stop,size))
            previous_image = read_image(stops/(stop_name(poses[index-1][0])+'.png'))
            alternatives['previous-sample'] = compare(samples,current,direct(previous_image,size))
            alternatives['frozen-hellfire-full'] = compare(samples,current,direct(first,size))
            for delay in LAGS_MS:
                alpha_lag = max(0.,alpha-delay/1000/step['duration'])
                lag = at_alpha(step,alpha_lag)
                alternatives[f'lag-{delay}ms'] = compare(samples,current,prediction(lag,view,image,static))
        result = verdict(fallback, accepted, distinguish, alternatives)
        output.append({'file':filename, 'classification':result, 'runtimePose':meta,
                       'actualOrExpectedYawPitchDeg':[math.degrees(x) for x in view.rot()],
                       'priorSampleYawPitchDeg':[math.degrees(x) for x in prior.rot()],
                       'legacyOffDirect':fallback, 'knownStaticAngularOverlap':anchor,
                       'matchedCurrent':accepted, 'matchedCurrentVsLegacy':distinguish, 'hypotheses':alternatives})
    return {'roiLeftTopRightBottomNormalized':ROI, 'frames':output,
            'baselineStaticRepeatControl':baseline_repeat,'baselineLegacySeparation':baseline_separation,
            'matchedStaticStops':bool(stops), 'pass':all(f['classification']=='current-pov' for f in output)}


def self_test():
    size = (1280,900)
    pose = View((0.,0.,0.),(1.,.1,.2),72.)
    warp = ray_matrix(pose,pose,*size,*size)
    assert math.dist(warp(520,260),(520,260)) < 1e-10
    turn = View(pose.position,(1.,.15,.2),72.)
    assert abs(ray_matrix(turn,pose,*size,*size)(520,260)[0]-520) > 20.
    points = [(x,y,(x%251,y%255,5)) for x in range(650) for y in (70,)]
    foreground = lambda x,y: (x%251,y%255,5)
    stale = lambda x,y: ((x+45)%251,(y+75)%255,150)
    gray = lambda x,y: (164,160,161)
    assert verdict(metrics([0.]*650),None,None,{}) == 'legacy-fallback'
    for query, goal in [(foreground,'current-pov'), (stale,'frozen-start')]:
        candidate = [(x,y,query(x,y)) for x,y,_ in points]
        expected = compare(candidate,foreground,gray)
        alt = {'frozen-start':compare(candidate,foreground,stale)}
        assert verdict(expected['alternative'],expected['current'],expected,alt) == goal
        if goal == 'frozen-start':
            assert verdict(expected['alternative'],expected['current'],expected,
                           {'lag-16ms':alt['frozen-start']}) == 'lagged-pov'
        else:
            assert verdict(expected['alternative'],expected['current'],expected,{}) == 'inconclusive-pov-separation'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('candidate', type=Path, nargs='?')
    parser.add_argument('--route', type=Path, default=DEFAULT_ROUTE)
    parser.add_argument('--legacy', type=Path, help='Output directory of the same route without the sky models')
    parser.add_argument('--old-static', type=Path, help='Output directory of the fixed-phase reference run')
    parser.add_argument('--stops', type=Path)
    parser.add_argument('--stop-spec', type=Path)
    parser.add_argument('--write-stop-spec', type=Path)
    parser.add_argument('--output', type=Path)
    parser.add_argument('--expect-pass', action='store_true')
    parser.add_argument('--self-test', action='store_true')
    args = parser.parse_args()
    self_test()
    if args.self_test:
        print('Projection, current, stale, lagged, fallback and insufficient-evidence controls pass')
        return 0
    if not args.candidate:
        parser.error('Supply a motion capture directory')
    step, baseline = read_route(args.route)
    poses = read_motion(args.candidate, step)
    spec = stop_spec(step, poses)
    if args.write_stop_spec:
        args.write_stop_spec.write_text(json.dumps(spec, indent=2)+'\n',encoding='utf-8')
        return 0
    if not args.legacy or not args.old_static:
        parser.error('Supply --legacy and --old-static controls')
    if args.stops and (args.stop_spec is None or load_json(args.stop_spec) != spec):
        parser.error('Supply --stop-spec generated from this exact candidate runtime.json')
    result = analyze(args.candidate,args.legacy,args.old_static,args.stops,spec,step,baseline,poses)
    report = json.dumps(result, indent=2)+'\n'
    if args.output:
        args.output.write_text(report,encoding='utf-8')
    else:
        print(report,end='')
    return int(args.expect_pass and not result['pass'])


if __name__ == '__main__':
    raise SystemExit(main())
