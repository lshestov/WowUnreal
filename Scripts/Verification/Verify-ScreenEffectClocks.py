"""Validate the clock and restoration evidence from 289-screen-effect-clocks.json."""

import argparse
import json
import math
from pathlib import Path
import sys


# Effect IDs come from ScreenEffect.dbc. Filter modes identify the active SDR pass.
EXPECTED_FILTERS = {
    'zone-before': (0, 0),
    'mist-running': (41, 3),
    'mist-per-effect-off': (41, 0),
    'mist-resumed': (41, 3),
    'mist-master-off': (41, 0),
    'mist-master-resumed': (41, 3),
    'mist-cleared': (0, 0),
    'mist-reapplied': (41, 3),
    'clear-before-nether': (0, 0),
    'nether-running': (221, 2),
    'nether-off': (221, 0),
    'nether-resumed': (221, 2),
    'nether-cleared': (0, 0),
    'nether-reapplied': (221, 2),
    'zone-restored': (0, 0),
}
MIST_SAMPLES = ('mist-running', 'mist-resumed', 'mist-master-resumed', 'mist-reapplied')
NETHER_SAMPLES = ('nether-running', 'nether-resumed', 'nether-reapplied')
RESTORED_FIELDS = (
    'cameraType', 'fogStartYards', 'fogEndYards', 'fogDensity', 'lightParam',
    'soundAmbience', 'zoneMusic', 'horizontalFov',
)


def number(value):
    if type(value) is int:
        return -2**53 <= value <= 2**53
    return type(value) is float and math.isfinite(value)


def rgb(value):
    return isinstance(value, list) and len(value) == 3 and all(
        number(channel) and channel == int(channel) and 0 <= channel <= 255 for channel in value
    )


def restored(before, after):
    return (
        rgb(before.get('fogRgb'))
        and rgb(after.get('fogRgb'))
        and before['fogRgb'] == after['fogRgb']
        and all(number(before.get(key)) and number(after.get(key)) and before[key] == after[key]
                for key in RESTORED_FIELDS)
    )


def validate(report):
    if not isinstance(report, dict) or report.get('passed') is not True:
        raise ValueError('The probe did not report a successful run')
    # The route contains 48 steps. A fixture driver can append cleanup steps.
    completed = report.get('completedSteps')
    if type(completed) is not int or completed < 48:
        raise ValueError('The probe did not complete the screen-effect clock route')
    rows = report.get('ui')
    if not isinstance(rows, dict):
        raise ValueError('The probe is missing its UI observations')
    for label in EXPECTED_FILTERS:
        if not isinstance(rows.get(label), dict):
            raise ValueError(f'The probe is missing the {label} observation')
        for field in ('screenEffect', 'filter', 'effectAge', 'netherMotionSeconds'):
            if not number(rows[label].get(field)) or rows[label][field] < 0:
                raise ValueError(f'The {label} observation has invalid {field}')

    mist_start, mist_resume, mist_master, mist_new = [rows[label]['effectAge'] for label in MIST_SAMPLES]
    nether_start, nether_resume, nether_new = [rows[label]['effectAge'] for label in NETHER_SAMPLES]
    motion_start, motion_resume, motion_new = [rows[label]['netherMotionSeconds'] for label in NETHER_SAMPLES]

    # The route waits two seconds with each pass disabled. These bounds allow
    # the active capture/settle frames and reject time accumulated in that wait.
    checks = {
        'sdrFilterSequence': all(
            rows[label]['screenEffect'] == effect and rows[label]['filter'] == active
            and rows[label].get('hdr') is False
            for label, (effect, active) in EXPECTED_FILTERS.items()
        ),
        'mistPerEffectPause': mist_start >= 1.25 and 0 <= mist_resume - mist_start < .95,
        'mistMasterPause': 0 <= mist_master - mist_resume < .85,
        'mistReapplication': 0 <= mist_new <= .30,
        'netherPerEffectPause': (
            nether_start >= 1.25 and 0 <= nether_resume - nether_start < .95
            and 0 <= motion_resume - motion_start < .95
        ),
        'netherReappliedBlend': 0 < nether_new <= .30,
        'netherMotionOutlivesApplication': (
            0 < motion_new - motion_resume < .65 and motion_new - nether_new >= 1.25
        ),
        'restoredZone': restored(rows['zone-before'], rows['zone-restored']),
    }
    return {
        'acceptedState': all(checks.values()),
        'checks': checks,
        'mistAgeSeconds': [mist_start, mist_resume, mist_master, mist_new],
        'netherAgeSeconds': [nether_start, nether_resume, nether_new],
        'netherMotionSeconds': [motion_start, motion_resume, motion_new],
    }


def rejects_nether_motion_reset(report):
    """Use the same receipt and regress only the Nether motion on reapplication."""
    original = report['ui']['nether-reapplied']
    reset = dict(original, netherMotionSeconds=original['effectAge'])
    changed = {**report, 'ui': {**report['ui'], 'nether-reapplied': reset}}
    checks = validate(changed)['checks']
    return [name for name, passed in checks.items() if not passed] == ['netherMotionOutlivesApplication']


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--probe', required=True, type=Path, help='Read one completed probe.json receipt')
    parser.add_argument('--negative-control', action='store_true',
                        help='Also verify that resetting the Nether phase in the same receipt causes rejection')
    args = parser.parse_args()
    try:
        report = json.loads(args.probe.read_text(encoding='utf-8-sig'))
    except (OSError, UnicodeError, json.JSONDecodeError):
        print('Could not read the probe as JSON', file=sys.stderr)
        return 2
    try:
        result = validate(report)
    except ValueError as error:
        print(error, file=sys.stderr)
        return 2
    accepted = result['acceptedState']
    if args.negative_control:
        rejected = accepted and rejects_nether_motion_reset(report)
        result['negativeControlRejected'] = rejected
        accepted = accepted and rejected
    print(json.dumps(result, indent=2, allow_nan=False))
    return int(not accepted)


if __name__ == '__main__':
    raise SystemExit(main())
