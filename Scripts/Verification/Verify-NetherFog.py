import argparse
import json
import math
from pathlib import Path


parser = argparse.ArgumentParser(description='Check zonal fog restoration after the Nether FFX route')
parser.add_argument('probe', type=Path)
args = parser.parse_args()
probe = json.loads(args.probe.read_text(encoding='utf-8-sig'))
assert probe['passed']
rows = probe['ui']
baseline, restored = rows['baseline'], rows['restored']
for key in ('fogRgb', 'screenEffect', 'filter', 'heightFog', 'lightParam', 'soundAmbience', 'zoneMusic'):
    assert baseline[key] == restored[key], (key, baseline[key], restored[key])
for key, tolerance in (('fogStartYards', .05), ('fogEndYards', .05), ('fogDensity', .0001), ('fogRate', .0001)):
    assert math.isclose(baseline[key], restored[key], rel_tol=0, abs_tol=tolerance), (key, baseline[key], restored[key])
print(json.dumps({
    'restoredFogRgb': restored['fogRgb'],
    'restoredFogYards': [restored['fogStartYards'], restored['fogEndYards']],
    'netherAgeBeforePause': rows['white-running']['effectAge'],
    'netherAgeAfterResume': rows['white-resumed']['effectAge'],
}, indent=2))
