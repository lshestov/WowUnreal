"""Confirm exact Freeze request, acknowledgment and observed aura from a saved client log."""

import re
import sys
from pathlib import Path


PHASE = re.compile(r'QA_MOVE (freeze-[a-z-]+)\s*$')
PAIR = re.compile(r'QA_FREEZE pair (0x[0-9a-fA-F]+) (0x[0-9a-fA-F]+)\s*$')
REQUEST = re.compile(r'controlled-spell-request guid=(\d+) counter=(\d+) spell=33395 flags=(0x[0-9a-fA-F]+) targets=(0x[0-9a-fA-F]+)\s*$')
LAUNCH = re.compile(r'spell-go guid=(\d+) counter=(\d+) spell=33395\s*$')
AURA = re.compile(r'QA_FREEZE (applied|removed) (0x[0-9a-fA-F]+) (0x[0-9a-fA-F]+) 33395\s*$')
FRAME = re.compile(r'LogWowPacketAudit:\s*channel=world direction=(rx|tx) opcode=(0x[0-9a-fA-F]+)(?: bytes=(\d+))?\s*$')


def require(condition, detail):
    if not condition:
        raise ValueError(detail)


def verify(path):
    phase = ''
    pairs, requests, launches, auras, frames, cleared = [], [], [], [], [], []
    with path.open(encoding='utf-8-sig', errors='replace') as stream:
        for line_number, line in enumerate(stream, 1):
            if match := PHASE.search(line):
                phase = match[1]
            if match := PAIR.search(line):
                pairs.append(tuple(int(guid, 16) for guid in match.groups()))
            if match := REQUEST.search(line):
                requests.append((phase, line_number, int(match[1]), int(match[2]), int(match[3], 16), int(match[4], 16)))
            if match := LAUNCH.search(line):
                launches.append((phase, line_number, int(match[1]), int(match[2])))
            if match := AURA.search(line):
                auras.append((phase, line_number, match[1], int(match[2], 16), int(match[3], 16)))
            if match := FRAME.search(line):
                frames.append((phase, line_number, match[1], int(match[2], 16), int(match[3] or 0)))
            if 'QA_FREEZE reticle-cleared-on-pet-loss' in line:
                cleared.append((phase, line_number))

    require(len(pairs) == 1, f'Expected one saved pet and target pair. Found {pairs!r}.')
    pet, victim = pairs[0]
    require(len(requests) == 1, f'Expected one Freeze request. Found {requests!r}.')
    request_phase, requested, caster, counter, flags, targets = requests[0]
    require((request_phase, caster, flags, targets) == ('freeze-place', pet, 0, 0x40), f'Wrong Freeze request. {requests[0]!r}.')
    require(len(launches) == 1, f'Expected one Freeze launch. Found {launches!r}.')
    launch_phase, launched, source, sequence = launches[0]
    require((launch_phase, source, sequence) == ('freeze-place', pet, counter) and requested < launched, f'Freeze launch does not match the request. {launches[0]!r}.')

    require([(entry[2], entry[3], entry[4]) for entry in auras] == [('applied', pet, victim), ('removed', pet, victim)],
            f'Expected a root application and removal on the saved target. Found {auras!r}.')
    require(auras[0][0] == 'freeze-place' and auras[1][0] in ('freeze-place', 'freeze-expiry') and auras[0][1] < auras[1][1],
            f'Root application or removal occurred outside its expected phase. {auras!r}.')
    require(len(cleared) == 1 and cleared[0][0] == 'freeze-expiring-pet', f'Missing reticle cleanup on pet loss. {cleared!r}.')

    casts = [(name, size) for name, _, direction, opcode, size in frames if direction == 'tx' and opcode == 0x01F0]
    require(casts == [('freeze-place', 31)], f'Wrong controlled cast count or size. {casts!r}.')
    logout = [frame for frame in frames if frame[3] in (0x004B, 0x004C, 0x004D)]
    sequence = [(name, direction, opcode, size) for name, _, direction, opcode, size in logout]
    require(sequence == [('freeze-logout', 'tx', 0x004B, 0), ('freeze-logout', 'rx', 0x004C, 5), ('freeze-logout', 'rx', 0x004D, 0)]
            and logout[0][1] > cleared[0][1],
            f'Server did not finish one ordinary logout after the scenario. {logout!r}.')
    return {'pet': pet, 'target': victim, 'counter': counter}


def main():
    evidence = verify(Path(sys.argv[1]))
    print('Freeze confirmed on source {pet}, counter {counter}, target {target}.'.format(**evidence))


if __name__ == '__main__':
    main()
