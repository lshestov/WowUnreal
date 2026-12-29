"""Verify the 3911 Freeze outcome in a saved native client log.

A server LOS refusal and a Spell Go without an observed effect are reported
separately. Use --require-los when the server must identify the obstruction.
"""

import argparse
import json
import re
import runpy
from pathlib import Path


PROTOCOL = runpy.run_path(str(Path(__file__).resolve().with_name('Verify-PetGroundSpell.py')))
PHASE = PROTOCOL['PHASE']
FRAME = PROTOCOL['FRAME']
REQUEST = PROTOCOL['REQUEST']
LAUNCH = PROTOCOL['LAUNCH']
PAIR = PROTOCOL['PAIR']
AURA = PROTOCOL['AURA']
require = PROTOCOL['require']

FAILURE = re.compile(r'controlled-spell-failure counter=(\d+) spell=33395 result=(\d+)\s*$')
BASELINE = re.compile(r'QA_ROCK baseline pet=(0x[0-9a-fA-F]+) target=(0x[0-9a-fA-F]+) health=(\d+)\s*$')
OBSERVED = re.compile(
    r'QA_ROCK observed pet=(0x[0-9a-fA-F]+) target=(0x[0-9a-fA-F]+) health=(\d+) '
    r'aura=(\d+) effects=(\d+) samples=(\d+) seconds=(\d+(?:\.\d+)?)\s*$'
)
EFFECT = re.compile(r'QA_ROCK effect (SPELL_\w+)\s*$')
CLEARED = re.compile(r'QA_ROCK pet-cleared\s*$')

PLACE = 'freeze-place'
LOS = 47  # SPELL_FAILED_LINE_OF_SIGHT in 12340.


def verify_stream(stream, require_los=False):
    patterns = {
        'frame': FRAME, 'request': REQUEST, 'go': LAUNCH, 'failure': FAILURE,
        'pair': PAIR, 'aura': AURA, 'effect': EFFECT,
        'baseline': BASELINE, 'observed': OBSERVED, 'cleared': CLEARED,
    }
    hits = {name: [] for name in patterns}
    phase = ''
    for line_number, line in enumerate(stream, 1):
        if match := PHASE.search(line):
            phase = match[1]
        for name, pattern in patterns.items():
            if match := pattern.search(line):
                hits[name].append((phase, line_number, *match.groups()))

    def one(name):
        rows = hits[name]
        require(len(rows) == 1, f'Expected one {name} row; found {rows!r}.')
        return rows[0]

    _, paired, pet_hex, victim_hex = one('pair')
    pet, victim = int(pet_hex, 16), int(victim_hex, 16)
    require(pet > 0 and victim > 0 and pet != victim, 'Invalid pet and target pair.')
    base_phase, baseline, source, target, base_health = one('baseline')
    obs_phase, observed, source_after, target_after, health, aura, effects, samples, seconds = one('observed')
    require(base_phase == obs_phase == PLACE and paired < baseline < observed, 'Wrong observation phase or order.')
    require((int(source, 16), int(target, 16)) == (int(source_after, 16), int(target_after, 16)) == (pet, victim),
            'Observation did not retain the saved pet and target GUIDs.')
    require(int(base_health) == int(health) > 0 and int(aura) == int(effects) == 0,
            'Target health or Freeze effect changed.')
    require(int(samples) >= 4 and float(seconds) >= 4.0, 'Freeze observation window was too short.')
    require(not hits['aura'] and not hits['effect'], f'Observed a Freeze aura or hit: {hits["aura"] + hits["effect"]!r}.')

    req_phase, requested, caster, counter, flags, targets = one('request')
    require(req_phase == PLACE and int(caster) == pet and baseline < requested < observed and
            int(flags, 16) == 0 and int(targets, 16) == 0x40, 'Unexpected destination-only pet request.')
    frames = [(p, line, direction, int(opcode, 16), int(size or 0))
              for p, line, direction, opcode, size in hits['frame']]
    casts = [row for row in frames if row[2:4] == ('tx', 0x01F0)]
    require(len(casts) == 1 and casts[0][0] == PLACE and casts[0][4] == 31 and
            baseline < casts[0][1] < requested, f'Unexpected 01F0 wire frame: {casts!r}.')
    require(not any(p == PLACE and direction == 'tx' and opcode in (0x012E, 0x0175)
                    for p, _, direction, opcode, _ in frames), 'Placement also sent a player cast or ordinary pet action.')

    go, failures = hits['go'], hits['failure']
    require(len(go) + len(failures) == 1, f'Expected exactly one terminal Freeze server reply; got {go + failures!r}.')
    failure_frames = [row for row in frames if row[0] == PLACE and row[2:4] == ('rx', 0x0138)]
    if go:
        reply_phase, replied, source, sequence = go[0]
        require(int(source) == pet and int(sequence) == int(counter), 'Spell Go does not acknowledge the saved cast.')
        require(not failure_frames, 'An unexpected pet failure also arrived during placement.')
        require(not require_los, 'Server sent Spell Go; absence of an effect alone does not establish LOS.')
        outcome = 'spell-go-no-observed-effect'
        reply_opcode = 0x0132
    else:
        reply_phase, replied, sequence, reason = failures[0]
        require(int(sequence) == int(counter), 'Pet cast failure has a different cast counter.')
        require(int(reason) == LOS, f'Expected server LOS failure {LOS}; received result {reason}.')
        require(len(failure_frames) == 1 and failure_frames[0][4] >= 6,
                f'Unexpected 0138 wire frame: {failure_frames!r}.')
        outcome = 'server-line-of-sight'
        reply_opcode = 0x0138
    require(reply_phase == PLACE and requested < replied < observed and
            any(p == PLACE and direction == 'rx' and opcode == reply_opcode and requested < line < replied
                for p, line, direction, opcode, _ in frames), 'Matching wire reply did not arrive during the observation.')

    cleared_phase, cleared = one('cleared')
    require(cleared_phase == 'freeze-expiring-pet' and cleared > observed, 'Missing natural pet cleanup after observation.')
    logout = [row for row in frames if row[3] in (0x004B, 0x004C, 0x004D)]
    require([(p, direction, opcode, size) for p, _, direction, opcode, size in logout] == [
        ('freeze-logout', 'tx', 0x004B, 0), ('freeze-logout', 'rx', 0x004C, 5), ('freeze-logout', 'rx', 0x004D, 0)
    ] and cleared < logout[0][1] < logout[1][1] < logout[2][1], 'Missing completed ordinary logout after the check.')

    return {'outcome': outcome, 'pet': pet_hex, 'target': victim_hex, 'counter': int(counter),
            'unchangedHealth': int(health), 'samples': int(samples), 'seconds': float(seconds),
            'requestLine': requested, 'replyLine': replied, 'observationLine': observed}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('log', type=Path, help='Saved native client log with packet audit enabled')
    parser.add_argument('--require-los', action='store_true', help='Require an explicit server line-of-sight refusal')
    args = parser.parse_args()
    try:
        with args.log.open(encoding='utf-8-sig', errors='replace') as stream:
            print(json.dumps(verify_stream(stream, args.require_los), indent=2))
    except (OSError, ValueError) as error:
        parser.exit(1, f'Freeze obstruction check failed: {error}\n')


if __name__ == '__main__':
    main()
