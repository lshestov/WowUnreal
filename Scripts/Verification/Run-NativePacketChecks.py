"""Run native packet checks using the disposable game fixture."""

import argparse
from collections import Counter
import csv
import hashlib
import importlib.util
import json
import math
from pathlib import Path
import re
import shutil
import subprocess
import sys
import time


SPECS = Path(__file__).resolve().parent
ROOT = SPECS.parents[3]
PRIVATE = ROOT / 'runtime/private/wowunreal-packet-audit-runs'
EXE = ROOT / 'runtime/client-wowunreal/WowUnreal/Binaries/Win64/WowUnreal.exe'
CASES = {'ground': '82-ground-movement-packets.json', 'flight': '83-flight-permission-packets.json'}
PHASES = re.compile(r'(?:\[Lua\]|ScrollingMessageFrame:AddMessage:) QA_(MOVE|FLIGHT) ([a-z0-9-]+)\s*$')
AUDIT_RECORD = re.compile(r'^(?:\[[^\]\r\n]*\]\s*){0,2}LogWowPacketAudit:\s*'
                          r'channel=(auth|world) direction=(rx|tx) opcode=(0x[0-9A-Fa-f]{1,8})(?: bytes=(\d{1,7}))?\s*$')
FLIGHT_AUDIT = re.compile(r'LogWowPacketAudit(?:Flight)?: flight direction=(rx|tx) opcode=(0x03[0-9A-F]{2}) '
                          r'guid=(\d+) counter=(\d+)(?: flags=(0x[0-9A-F]{8}) z=(-?\d+\.\d+) apply=([01]\.0))?\s*$')
ACCOUNT_TIMES = re.compile(r'LogWowPacket: ACCOUNT_DATA_TIMES mode=(\d+) mask=0x([0-9A-F]{2}) count=(\d+)\s*$')
INSTANCE_DIFFICULTY = re.compile(r'LogWowPacket: INSTANCE_DIFFICULTY difficulty=(\d+) dynamic=(\d+)\s*$')
MOVEMENT_ORDER = re.compile(r'LogWowPacketAuditMovement: movement direction=(rx|tx) opcode=(0x[0-9A-F]{4}) '
                            r'guid=(\d+) counter=(\d+)(?: flags=(0x[0-9A-F]{8}) z=(-?\d+\.\d+))?'
                            r'(?: height=(\d+\.\d+))?(?: apply=([01]\.0))?\s*$')
COLLISION_HEIGHT = re.compile(r'LogWowPlayerChar: Server collision height (\d+\.\d+) '
                              r'capsule height cm (\d+\.\d+) center delta cm (-?\d+\.\d+)\s*$')
COMPOUND_CHILD = re.compile(r'LogWowPacketAuditMovement: movement direction=rx opcode=0x051E child=(0x[0-9A-F]{4})\s*$')
TRANSPORT_ROOT_ACK = re.compile(r'LogWowPacketAuditMovement: movement-ack-transport opcode=(0x[0-9A-F]{4}) '
                                r'guid=(\d+) counter=(\d+) transport=(\d+) seat=(-?\d+)\s*$')
TRANSPORT_SPLINE = re.compile(r'LogWowPacketAuditMovement: movement-transport-spline guid=(\d+) '
                             r'transport=(\d+) seat=(-?\d+)\s*$')
CONTROLLED_SPELL_REQUEST = re.compile(r'LogWowPacketAuditSpell: controlled-spell-request guid=(\d+) counter=(\d+) '
                                      r'spell=(\d+) flags=(0x[0-9A-F]{2}) targets=(0x[0-9A-F]{8})\s*$')
SPELL_GO_IDENTITY = re.compile(r'LogWowPacketAuditSpell: spell-go guid=(\d+) counter=(\d+) spell=(\d+)\s*$')
CONTROLLED_SPELL_FAILURE = re.compile(r'LogWowPacketAuditSpell: controlled-spell-failure counter=(\d+) spell=(\d+) result=(\d+)\s*$')
MOVER_PITCH = re.compile(r'LogWowPacketAuditMovement: mover-pitch direction=(tx|rx) opcode=(0x[0-9A-F]{4}) '
                        r'guid=(\d+) pitch=(-?\d+\.\d+)\s*$')
WORLD_STATE_AUDIT = re.compile(r'LogWowPacketAuditWorldState: ([a-z-]+) (.+)$')
SPLINE_FLAG = re.compile(r'LogWowMovement: spline-(swim|gravity) guid=([0-9A-F]{16}) enabled=([01]) flags=([0-9A-F]{8})\s*$')
SPLINE_FLIGHT = re.compile(r'LogWowMovement: spline-flight guid=([0-9A-F]{16}) enabled=([01]) '
                           r'before=([0-9A-F]{8}) flags=([0-9A-F]{8})\s*$')
CREATE_SPLINE = re.compile(r'LogWowObjectUpdate: create-spline entry=(\d+) elapsed=(\d+) duration=(\d+) mode=(linear|catmull-rom) points=(\d+)\s*$')
LOOT_ASSIGNMENTS = re.compile(r'LogWowLootAssignments: loot-owners unit=([0-9A-F]{16}) master=([0-9A-F]{16}) looter=([0-9A-F]{16})\s*$')
DIRECT_SPELL_KIT = re.compile(r'LogTemp: Direct spell kit=(\d+) phase=([a-z-]+) animation=(-?\d+) played=([01]) components=(\d+)\s*$')
MOUNT_ATTACHED = re.compile(r'LogWowMountPresentation: mount-attached display=(\d+) local=([01]) attachment=(\d+) pose=(\d+) seat-z=(-?\d+\.\d+)\s*$')
MOUNT_REMOVED = re.compile(r'LogWowMountPresentation: mount-removed display=(\d+) rider-restored=([01])\s*$')
MOUNT_FLIGHT = re.compile(r'LogWowMountPresentation: mount-flight display=(\d+) animation=(\d+)\s*$')
VEHICLE_SEAT_VISUAL = re.compile(r'LogWowVehicleRider: vehicle-seat-visual kit=(\d+) seat=(-?\d+) '
                                 r'attachment=(\d+) ride=(-?\d+) local=([01])\s*$')
SEAT_POINT = r'\((-?\d+\.\d+),(-?\d+\.\d+),(-?\d+\.\d+)\)'
CONTROLLED_TRAJECTORY = re.compile(r'LogWowPacketAuditSpell: controlled-trajectory guid=(\d+) counter=(\d+) spell=(\d+) '
                                   r'source=' + SEAT_POINT + r' destination=' + SEAT_POINT
                                   + r' pitch=(-?\d+\.\d+) speed=(\d+\.\d+)\s*$')
TRAJECTORY_MOVEMENT = re.compile(r'LogWowPacketAuditSpell: controlled-trajectory-movement guid=(\d+) counter=(\d+) spell=(\d+) '
                                 r'opcode=(0x[0-9A-F]{4}) mover=(\d+) time=(\d+) flags=(0x[0-9A-F]{8}) flags2=(0x[0-9A-F]{4}) position='
                                 + SEAT_POINT + r' orientation=(-?\d+\.\d+) pitch=(-?\d+\.\d+)\s*$')
RENDERED_TRAJECTORY = re.compile(r'LogTemp: aimed-ground-missile guid=(\d+) counter=(\d+) spell=(\d+) '
                                  r'source=' + SEAT_POINT + r' start=' + SEAT_POINT + r'\s*$')
VEHICLE_AIM_STATE = re.compile(r'QA_VEHICLE_AIM norm=(\d+\.\d+) radians=(\d+\.\d+) marker=(-?\d+\.\d+) updates=(\d+)\s*$')
RAM_RECOVERY = re.compile(r'QA_VEHICLE_RAM_RECOVERY start=(\d+\.\d+) duration=(\d+\.\d+) ready=(\d+)\s*$')
VEHICLE_SEAT_WORLD = re.compile(r'LogWowVehicleRider: vehicle-seat-world kit=(\d+) seat=(-?\d+) attachment=(\d+) '
                                r'base-loop=(-?\d+) rider=' + SEAT_POINT + r' driver=' + SEAT_POINT
                                + r' model=' + SEAT_POINT + r' up-z=(-?\d+\.\d+)\s*$')
MOUNT_FLIGHT_ORIENTATION = re.compile(
    r'LogWowMountPresentation: mount-flight-orientation local=([01]) vertical=(ground|ascending|descending) '
    r'elapsed=(\d+\.\d+) pawn-up-z=(-?\d+\.\d+) mount-up-z=(-?\d+\.\d+) '
    r'seat-up-z=(-?\d+\.\d+) rider-up-z=(-?\d+\.\d+)\s*$')
MOUNT_FLIGHT_PITCH = re.compile(
    r'LogWowMountPresentation: mount-flight-pitch local=1 movement=(forward|backward|strafe) '
    r'vertical=(ascending|descending) elapsed=(\d+\.\d+) forward-z=(-?\d+\.\d+) '
    r'pawn-up-z=(-?\d+\.\d+) heading-dot=(-?\d+\.\d+)\s*$')
FLIGHT_MOUSE_PITCH = re.compile(
    r'LogWowPacketAuditFlight: flight-pitch direction=(tx|rx) opcode=(0x[0-9A-F]{4}) guid=(\d+) '
    r'flags=(0x[0-9A-F]{8}) pitch=(-?\d+\.\d+) z=(-?\d+\.\d+)\s*$')
MOTION_EDGE = re.compile(
    r'LogWowPacketAuditMovement: motion-edge direction=(tx|rx) opcode=(0x[0-9A-F]{4}) guid=(\d+) '
    r'flags=(0x[0-9A-F]{8}) facing=(-?\d+\.\d+)\s*$')
OBSERVER_FLIGHT = re.compile(
    r'LogWowMovement: observer-flight opcode=(0x[0-9A-F]{4}) guid=([0-9A-F]{16}) '
    r'before=([0-9A-F]{8}) flags=([0-9A-F]{8}) pitch=(-?\d+\.\d+) z=(-?\d+\.\d+)\s*$')
GAMEOBJECT_DESPAWN = re.compile(r'LogWowGameObjectVisuals: gameobject-despawn entry=(\d+) animation=(\d+) duration-ms=(\d+)\s*$')
QUEST_INTERACTION = re.compile(r'LogWowPacketAuditQuest: (gameobject-use|quest-details|quest-accept) guid=(\d+)'
                               r'(?: quest=(\d+))?\s*$')
WORLD_OBJECT_CLICK = re.compile(r'GameplayProbe: click_world_object entry=(\d+) guid=(\d+) viewport=')
FISHING_INTERACTION = re.compile(r'LogWowPacketAuditGameObject: (fishing-bite|fishing-loot) guid=(\d+) '
                                 r'(?:animation|items)=(\d+)\s*$')
KNOCKBACK = re.compile(r'LogWowMovement: knockback mover=([0-9A-F]{16}) counter=(\d+) cos=(-?\d+\.\d+) sin=(-?\d+\.\d+) '
                       r'xy=(-?\d+\.\d+) z=(-?\d+\.\d+) flags=([0-9A-F]{8})\s*$')
OBSERVER_KNOCKBACK = re.compile(r'LogWowMovement: knockback-observer mover=([0-9A-F]{16}) xy=(-?\d+\.\d+) z=(-?\d+\.\d+)\s*$')
CLIENT_CONTROL = re.compile(r'LogWowMovement: client-control guid=([0-9A-F]{16}) allowed=([01]) active=([0-9A-F]{16})\s*$')
ACTIVE_MOVER = re.compile(r'LogWowPacketAuditMovement: set-active-mover guid=(\d+)\s*$')
REALM_CONTROL_POSE = re.compile(r'QA_REALM_CONTROL_POSE ([a-z-]+) (-?\d+(?:\.\d+)?) (-?\d+(?:\.\d+)?)\s*$')
PRE_RESURRECT = re.compile(r'LogWowDirectFeedback: pre-resurrect target=([0-9A-F]{16})\s*$')
KILL_XP = re.compile(r'LogWowPacket: xp-gain victim=([0-9A-F]{16}) amount=(\d+) kind=(\d+) base=(\d+) group=(\d+\.\d+) raf=([01])\s*$')
MOTION_IDS = {0xB5, 0xB6, 0xB7, 0xB8, 0xB9, 0xBA, 0xBB, 0xC9, 0xEE, 0x343, 0x344, 0x345, 0x346, 0x359, 0x35A}
SOCIAL_IDS = {0x66, 0x67, 0x68, 0x69, 0x6A, 0x6B, 0x6C, 0x6D, 0x6E}
STATE_QUERIES = (
    'SELECT * FROM idlewow_characters.characters ORDER BY guid;',
    'SELECT * FROM idlewow_characters.character_inventory ORDER BY guid,bag,slot,item;',
    'SELECT * FROM idlewow_characters.item_instance ORDER BY guid;',
    'SELECT * FROM idlewow_characters.character_social ORDER BY guid,friend,flags;',
    'SELECT * FROM idlewow_characters.character_equipmentsets ORDER BY guid,setindex,setguid;',
    'SELECT * FROM idlewow_characters.character_queststatus ORDER BY guid,quest;',
    'SELECT * FROM idlewow_characters.character_queststatus_rewarded ORDER BY guid,quest;',
    'SELECT * FROM idlewow_characters.mail ORDER BY id;',
    'SELECT * FROM idlewow_characters.mail_items ORDER BY mail_id,item_guid;',
    'SELECT * FROM idlewow_characters.auctionhouse ORDER BY id;',
    'SELECT accountId,type,time,SHA2(data,256) FROM idlewow_characters.account_data ORDER BY accountId,type;',
)
LOGOUT_STEPS = (
    {'op': 'lua', 'code': "QAPacketDeparture=false; QAPacketLogout=CreateFrame('Frame'); "
     "QAPacketLogout:RegisterEvent('PLAYER_LEAVING_WORLD'); "
     "QAPacketLogout:SetScript('OnEvent',function() QAPacketDeparture=true end); Logout()"},
    {'op': 'lua_wait', 'condition': 'QAPacketDeparture', 'timeout': 45},
)


def load(name, path):
    module_spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(module_spec)
    module_spec.loader.exec_module(module)
    return module


def digest(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def extract_packets(log_file, file):
    packets = Counter()
    rejected = 0
    with log_file.open(encoding='utf-8-sig', errors='replace') as stream, file.open('w', encoding='utf-8', newline='') as out:
        writer = csv.writer(out, delimiter='\t', lineterminator='\n')
        writer.writerow(('channel', 'direction', 'opcode', 'body_bytes'))
        for line in stream:
            if 'LogWowPacketAudit:' not in line:
                continue
            match = AUDIT_RECORD.fullmatch(line.rstrip('\r\n'))
            if not match or (match[1] == 'world') != (match[4] is not None):
                rejected += 1
                continue
            channel, direction, opcode, size = match.groups()
            opcode = f'0x{int(opcode, 16):04X}'
            packets[channel, direction, opcode] += 1
            writer.writerow((channel, direction, opcode, size or ''))
    return [dict(channel=channel, direction=direction, opcode=opcode, count=count)
            for (channel, direction, opcode), count in sorted(packets.items())], rejected


def motion_checks(timeline):
    rows = {phase: [opcode for name, direction, opcode, _ in timeline if name == phase and direction == 'tx']
            for phase in ('backward', 'strafe', 'forward', 'jump')}
    edges = {0xB5, 0xB6, 0xB7, 0xB8, 0xB9, 0xBA, 0xBB, 0xC9}
    expected = {'backward': [0xB6, 0xB7], 'strafe': [0xB8, 0xB6, 0xB7, 0xBA],
                'forward': [0xB5, 0xB7], 'jump': [0xBB, 0xC9]}
    result = {name: [opcode for opcode in data if opcode in edges] == expected[name]
              for name, data in rows.items()}
    back = rows['backward']
    result['heartbeatWhileHeld'] = result['backward'] and 0xEE in back[back.index(0xB6)+1:back.index(0xB7)]
    observed_back = [opcode for name, direction, opcode, _ in timeline if name == 'backward' and direction == 'rx' and opcode in edges]
    result['observerReceivedEdges'] = observed_back == [0xB6, 0xB7]
    return result


def flight_checks(timeline):
    pairs = {phase: [(direction, opcode) for name, direction, opcode, _ in timeline
                     if name == phase and opcode in {0x343, 0x344, 0x345}]
             for phase in ('login', 'grant', 'revoke')}
    retry = [opcode for name, direction, opcode, _ in timeline if name == 'retry' and direction == 'tx']
    return {
        'initialUnsetAcknowledged': pairs['login'][:2] == [('rx', 0x344), ('tx', 0x345)],
        'grantAcknowledged': pairs['grant'][:2] == [('rx', 0x343), ('tx', 0x345)],
        'airborneBeforeRevoke': any(phase == 'airborne' for phase, *_ in timeline),
        'airborneUnsetAcknowledged': pairs['revoke'][:2] == [('rx', 0x344), ('tx', 0x345)],
        'ordinaryJumpAfterRevoke': 0xBB in retry and 0x346 not in retry,
    }


def social_checks(timeline, relog):
    tx = {opcode for _, direction, opcode, _ in timeline if direction == 'tx'}
    rx = [(opcode, size) for _, direction, opcode, size in timeline if direction == 'rx']
    checks = {
        'populatedContactList': any(opcode == 0x67 and size > 8 for opcode, size in rx),
        'friendStatus': any(opcode == 0x68 for opcode, _ in rx),
    }
    if relog:
        checks.update(removedFriend=0x6A in tx, addedAndRemovedIgnore={0x6C, 0x6D} <= tx)
    else:
        checks.update(addedFriend=0x69 in tx, updatedNoteAndRefetchedList={0x66, 0x6B} <= tx)
    return checks


def extract_timeline(log_file, file, route, expected_ids=(), *, observed_phases=None):
    phase = 'login'
    if route == 'social':
        relevant = SOCIAL_IDS
    elif route == 'ground':
        relevant = MOTION_IDS | set(expected_ids)
    elif route == 'flight':
        relevant = {0x343, 0x344, 0x345, 0x346, 0xBB, 0xC9, 0x136} | set(expected_ids)
    else:
        relevant = set(expected_ids)
    timeline = []
    with log_file.open(encoding='utf-8-sig', errors='replace') as stream:
        for line in stream:
            marker = PHASES.search(line)
            if marker:
                phase = marker[2]
                timeline.append((phase, '', 0, 0))
            packet = AUDIT_RECORD.fullmatch(line.rstrip('\r\n'))
            if packet and packet[1] == 'world' and int(packet[3], 16) in relevant:
                timeline.append((phase, packet[2], int(packet[3], 16), int(packet[4])))
    with file.open('w', encoding='utf-8', newline='') as stream:
        writer = csv.writer(stream, delimiter='\t', lineterminator='\n')
        writer.writerow(('phase', 'direction', 'opcode', 'body_bytes'))
        for name, direction, opcode, size in timeline:
            writer.writerow((name, direction, f'0x{opcode:04X}' if opcode else '', size if opcode else ''))
    if observed_phases is not None:
        # A marker matters even if this phase deliberately sends no packets.
        observed_phases.add('login')
        observed_phases.update(row[0] for row in timeline if not row[1])
    return [row for row in timeline if row[1]] if route != 'flight' else timeline


def frame_checks(timeline, expectations, *, observed_phases=None):
    checks = {}
    for expected in expectations:
        direction, opcode = expected['direction'], int(expected['opcode'], 16)
        phase = expected.get('phase')
        if phase is not None and observed_phases is not None and phase not in observed_phases:
            checks[expected['name']] = False
            continue
        minimum, maximum = expected.get('minBytes', 0), expected.get('maxBytes', 0xFFFFFF)
        count = sum((phase is None or observed_phase == phase) and observed_direction == direction
                    and observed_opcode == opcode and minimum <= size <= maximum
                    for observed_phase, observed_direction, observed_opcode, size in timeline)
        checks[expected['name']] = expected.get('minCount', 1) <= count <= expected.get('maxCount', 0xFFFFFF)
    return checks


def check_logout_responses(log_file, expected):
    responses = []
    phase = 'login'
    for line in log_file.read_text(encoding="utf-8-sig", errors="replace").splitlines():
        if marker := PHASES.search(line):
            phase = marker[2]
        if reply := re.search(r'LogWowNet: Logout response: reason=(\d+) instant=([01])$', line):
            responses.append(dict(phase=phase, reason=int(reply[1]), instant=int(reply[2])))
    return responses == expected


def check_natural_exit(log_file, expected, steps, report):
    """Distinguish a client Quit from a successful probe closing its own process."""
    from datetime import datetime
    text = log_file.read_text(encoding="utf-8-sig", errors="replace")
    lines = text.splitlines()
    kind = expected['kind']
    if kind not in ('exit-now', 'countdown', 'instant'):
        raise ValueError('Unknown natural exit policy')
    checks = {
        'quitLastAction': (len(steps) == expected['actionStep'] == report.get('completedSteps')
                           and len(report.get('steps', [])) == len(steps)),
        'quitClientOwnedExit': ('GameplayProbe: observing natural client exit' in text
                                and 'GameplayProbe: FAIL' not in text and 'Log file closed' in text),
    }
    armed = next((i for i, line in enumerate(lines) if expected['armedMarker'] in line), None)
    action = next((i for i, line in enumerate(lines)
                   if line.endswith(f"GameplayProbe: step {len(steps)-1} {steps[-1]['op']}")), None)
    shutdown = next((i for i, line in enumerate(lines) if 'LogCore: Engine exit requested' in line), None)
    responses = [i for i, line in enumerate(lines) if 'direction=rx opcode=0x004C bytes=5' in line]
    completes = [i for i, line in enumerate(lines) if 'direction=rx opcode=0x004D bytes=0' in line]
    if None in (armed, action, shutdown) or not responses:
        return {**checks, 'quitTimingMarkers': False}, {}
    response = responses[-1]
    expected_instant = int(kind == 'instant')
    checks['quitNoUnexpectedPopup'] = not any(marker in text for marker in expected.get('forbiddenMarkers', []))
    checks['quitActionInPhase'] = any('QA_MOVE ' + expected['phase'] in line for line in lines[:action])
    checks['quitResponse'] = (f'Logout response: reason=0 instant={expected_instant}' in '\n'.join(lines[response:shutdown+1]))
    checks['quitOrder'] = armed <= action <= shutdown and (
        (action < response if expected_instant else response < action))
    checks['quitCompletion'] = (not completes if kind == 'exit-now' else
                                len(completes) == 1 and max(action, response) < completes[0] <= shutdown)
    checks['quitNoCancel'] = not any(re.search(r'opcode=0x004[AEF]\b', line) for line in lines[response:])
    def stamp(i):
        return datetime.strptime(lines[i].split(']')[0], '[%Y.%m.%d-%H.%M.%S:%f')
    elapsed = (stamp(shutdown) - stamp(action)).total_seconds()
    checks['quitElapsed'] = expected['minElapsedSeconds'] <= elapsed <= expected['maxElapsedSeconds']
    measurement = dict(kind=kind, elapsedSeconds=elapsed)
    if kind == 'countdown':
        request = next((i for i, line in enumerate(lines) if 'direction=tx opcode=0x004B bytes=0' in line), None)
        if request is None or not any('QA_MOVE ' + expected['requestPhase'] in line for line in lines[:request]):
            return {**checks, 'quitRequest': False}, measurement
        duration = (stamp(shutdown) - stamp(request)).total_seconds()
        measurement['requestSeconds'] = duration
        checks['quitFullTimer'] = expected['minRequestElapsedSeconds'] <= duration <= expected['maxRequestElapsedSeconds']
    return checks, measurement


def check_world_session_fields(log_file, timeline):
    account_times, instance = [], []
    with log_file.open(encoding='utf-8-sig', errors='replace') as stream:
        for line in stream:
            times = ACCOUNT_TIMES.search(line)
            difficulty = INSTANCE_DIFFICULTY.search(line)
            if times:
                account_times.append({'mode': int(times[1]), 'mask': f'0x{times[2]}', 'count': int(times[3])})
            if difficulty:
                instance.append({'difficulty': int(difficulty[1]), 'dynamic': int(difficulty[2])})
    ready = ('login', 'tx', 0x4FF, 0)
    global_times = ('login', 'rx', 0x209, 21)
    return {'accountDataTimes': account_times, 'instanceDifficulty': instance}, {
        'loginRequestsGlobalTimes': ready in timeline and global_times in timeline and timeline.index(ready) < timeline.index(global_times),
        'decodedGlobalMask': {'mode': 1, 'mask': '0x15', 'count': 3} in account_times,
        'decodedCharacterMask': {'mode': 1, 'mask': '0xEA', 'count': 5} in account_times,
        'decodedInstanceDifficulty': bool(instance),
    }


def check_world_state(log_file, own_guid, expected):
    fields = {'cacheVersions': [], 'learnedDanceMasks': [], 'dismountDisplays': [], 'creatureReactions': [], 'addonReplies': [], 'directSoundKits': []}
    with log_file.open(encoding='utf-8-sig', errors='replace') as stream:
        for line in stream:
            if sound := re.search(r'LogWowAudio: server-direct-sound kit=(\d+)\s*$', line):
                fields['directSoundKits'].append(int(sound[1]))
            event = WORLD_STATE_AUDIT.search(line)
            if not event:
                continue
            kind, body = event.groups()
            if kind == 'addon-info' and (match := re.fullmatch(r'replies=(\d+)', body)):
                fields['addonReplies'].append(int(match[1]))
            elif kind == 'cache-version' and (match := re.fullmatch(r'value=(\d+)', body)):
                fields['cacheVersions'].append(int(match[1]))
            elif kind == 'learned-dance' and (match := re.fullmatch(r'mask=([0-9A-Fa-f]{16})', body)):
                fields['learnedDanceMasks'].append(match[1].upper())
            elif kind == 'dismount' and (match := re.fullmatch(r'guid=([0-9A-Fa-f]{16}) display-before=(\d+)', body)):
                if int(match[1], 16) == own_guid:
                    fields['dismountDisplays'].append(int(match[2]))
            elif kind == 'ai-reaction' and (match := re.fullmatch(r'guid=[0-9A-Fa-f]{16} type=(\d+) display=(\d+) kit=(\d+)', body)):
                fields['creatureReactions'].append({'type': int(match[1]), 'display': int(match[2]), 'kit': int(match[3])})
    checks = {}
    if 'addonReplies' in expected:
        checks['decodedRealmAddonPolicy'] = fields['addonReplies'] == expected['addonReplies']
    if 'directSoundKits' in expected:
        checks['directServerSoundsPlayed'] = fields['directSoundKits'] == expected['directSoundKits']
    if 'cacheVersion' in expected:
        checks['decodedRealmCacheVersion'] = expected['cacheVersion'] in fields['cacheVersions']
    if 'learnedDanceMask' in expected:
        checks['decodedLearnedDanceMask'] = expected['learnedDanceMask'] in fields['learnedDanceMasks']
    if expected.get('localDismount'):
        checks['decodedLocalServerDismount'] = bool(fields['dismountDisplays'])
    if 'creatureReaction' in expected:
        checks['decodedCreatureReaction'] = expected['creatureReaction'] in fields['creatureReactions']
    return fields, checks


def check_spline_flag(log_file, mode, bit, enabled_sets_flag):
    rows, actors = [], {}
    started = set()
    saw_transition = False
    with log_file.open(encoding='utf-8-sig', errors='replace') as stream:
        for line in stream:
            if (match := SPLINE_FLAG.search(line)) and match[1] == mode:
                actor = actors.setdefault(match[2], len(actors) + 1)
                enabled = match[3] == '1'
                rows.append({'actor': actor, 'enabled': enabled, 'flags': f'0x{match[4]}'})
                if enabled == enabled_sets_flag:
                    started.add(actor)
                elif actor in started:
                    saw_transition = True
    correct_flags = all(bool(int(row['flags'], 16) & bit) == (row['enabled'] == enabled_sets_flag) for row in rows)
    return rows, saw_transition, bool(rows) and correct_flags


def check_create_spline(log_file, entry):
    rows = []
    with log_file.open(encoding='utf-8-sig', errors='replace') as stream:
        for line in stream:
            if (match := CREATE_SPLINE.search(line)) and int(match[1]) == entry:
                rows.append({'entry': entry, 'elapsedMs': int(match[2]), 'durationMs': int(match[3]),
                             'mode': match[4], 'points': int(match[5])})
    return rows, {'decodedCreatureCreateSplineInProgress': any(0 < row['elapsedMs'] < row['durationMs'] and row['points'] for row in rows)}


def check_spline_flight(log_file):
    rows, actors, progress, correct_flags = [], {}, {}, True
    forced_flight_acks = set()
    expected = (('flight', True), ('gravity', False), ('flight', False), ('gravity', True))
    can_fly, pending_root, flying = 0x01000000, 0x00100000, 0x02000000
    flight_motion_flags = flying | 0x00400000 | 0x00800000 | 0x00000040 | 0x00000080
    with log_file.open(encoding='utf-8-sig', errors='replace') as stream:
        for line in stream:
            if match := SPLINE_FLIGHT.search(line):
                guid, enabled, before, flags = match.groups()
                enabled, before, flags = enabled == '1', int(before, 16), int(flags, 16)
                kind = 'flight'
                if enabled:
                    may_fly = (before & can_fly) and not (before & pending_root)
                    correct_flags &= bool(flags & flying) == bool(may_fly or (before & flying))
                else:
                    correct_flags &= (flags & flight_motion_flags) == 0
            elif (match := SPLINE_FLAG.search(line)) and match[1] == 'gravity':
                kind, guid, enabled, flags = match.groups()
                enabled, before, flags = enabled == '1', None, int(flags, 16)
            else:
                if (match := FLIGHT_AUDIT.search(line)) and match[1] == 'tx' and match[2] == '0x0345':
                    forced_flight_acks.add(int(match[3]))
                continue
            actor = actors.setdefault(guid, len(actors) + 1)
            row = {'actor': actor, 'order': kind, 'enabled': enabled, 'flags': f'0x{flags:08X}'}
            if before is not None:
                row['previousFlags'] = f'0x{before:08X}'
            rows.append(row)
            index = progress.get(actor, 0)
            if index < len(expected) and (kind, enabled) == expected[index]:
                progress[actor] = index + 1
    companions = {int(guid, 16) for guid, actor in actors.items() if progress.get(actor, 0) == len(expected)}
    return rows, {'matchedFlightAndGravityOrdersForSameCompanion': bool(companions),
                  'splineFlightFlagsFollowOriginalPermission': bool(rows) and correct_flags,
                  'noForcedFlightAcknowledgementForCompanion': bool(companions) and not (companions & forced_flight_acks)}


def check_loot_assignments(log_file, fixture):
    actors, rows = {}, []
    names = {0: 'none', fixture['guid']: 'primary', fixture['secondary']['guid']: 'peer'}
    with log_file.open(encoding='utf-8-sig', errors='replace') as stream:
        for line in stream:
            if match := LOOT_ASSIGNMENTS.search(line):
                unit = actors.setdefault(match[1], len(actors) + 1)
                rows.append({'corpse': unit, 'master': names.get(int(match[2], 16), 'other'),
                             'looter': names.get(int(match[3], 16), 'other')})
    solo = {row['corpse'] for row in rows if row['master'] == row['looter'] == 'none'}
    assigned = {row['corpse'] for row in rows if row['looter'] in ('primary', 'peer')}
    return rows, {'soloLootHasNoAssignment': bool(solo), 'anotherCorpseHasOwnedPartyLooter': bool(assigned - solo)}


def check_direct_spell_kits(log_file, expected):
    rows = []
    with log_file.open(encoding='utf-8-sig', errors='replace') as stream:
        for line in stream:
            if match := DIRECT_SPELL_KIT.search(line):
                rows.append({'kit': int(match[1]), 'phase': match[2], 'animation': int(match[3]),
                             'played': match[4] == '1', 'components': int(match[5])})
    return rows, {'playedOriginalTrainingVisualKits': all(kit in rows for kit in expected)}


def check_mount_presentation(log_file, display):
    rows, attached, flew, restored = [], False, False, False
    with log_file.open(encoding='utf-8-sig', errors='replace') as stream:
        for line in stream:
            if (record := MOUNT_ATTACHED.search(line)) and int(record[1]) == display and record[2] == '1':
                attachment, pose = int(record[3]), int(record[4])
                rows.append({'display': display, 'attachment': attachment, 'riderPose': pose, 'seatZ': float(record[5])})
                attached |= attachment == 0 and pose == 91
            elif (record := MOUNT_FLIGHT.search(line)) and int(record[1]) == display:
                clip = int(record[2])
                rows.append({'display': display, 'flightAnimation': clip})
                flew |= attached and clip == 41
            elif (record := MOUNT_REMOVED.search(line)) and int(record[1]) == display:
                restored |= flew and record[2] == '1'
                rows.append({'display': display, 'riderRestored': record[2] == '1'})
    return rows, {'renderedGryphonAndRiderSeat': attached, 'playedOriginalGryphonFlightClip': flew,
                  'reattachedRiderAfterServerDismount': restored}


def check_knockback(log_file, own_guid):
    orders, wire, observed, pending = [], [], [], set()
    echoed = set()
    with log_file.open(encoding='utf-8-sig', errors='replace') as stream:
        for line in stream:
            if (record := MOVEMENT_ORDER.search(line)) and int(record[3]) == own_guid and record[2] in ('0x00EF', '0x00F0'):
                counter = int(record[4])
                frame = {'direction': record[1], 'opcode': record[2], 'counter': counter}
                if record[1] == 'rx':
                    pending.add(counter)
                else:
                    frame.update(flags=record[5], z=float(record[6]))
                    if counter in pending and int(record[5], 16) & 0x1000:
                        echoed.add(counter)
                wire.append(frame)
            elif (record := KNOCKBACK.search(line)) and int(record[1], 16) == own_guid:
                orders.append({'counter': int(record[2]), 'cos': float(record[3]), 'sin': float(record[4]),
                               'horizontalSpeed': float(record[5]), 'verticalWireSpeed': float(record[6]), 'flags': f'0x{record[7]}'})
            elif (record := OBSERVER_KNOCKBACK.search(line)) and int(record[1], 16) == own_guid:
                observed.append({'horizontalSpeed': float(record[2]), 'verticalWireSpeed': float(record[3])})
    impulse = next((row for row in orders if row['counter'] in echoed and row['horizontalSpeed'] > 0 and row['verticalWireSpeed'] < 0
                    and abs(row['cos'] ** 2 + row['sin'] ** 2 - 1) < .005), None)
    return {'frames': wire, 'orders': orders, 'observedRelays': observed}, {
        'matchedActualKnockbackAck': bool(impulse),
        'observerDecodedSameKnockback': bool(impulse and any(all(row[k] == impulse[k] for k in row) for row in observed)),
    }


def check_mount_orientation(log_file, expected):
    rows = []
    measurements = ('elapsedSeconds', 'pawnUpZ', 'mountUpZ', 'seatUpZ', 'riderUpZ')
    with log_file.open(encoding='utf-8-sig', errors='replace') as stream:
        for line in stream:
            if (record := MOUNT_FLIGHT_ORIENTATION.search(line)) and record[1] == '1':
                rows.append({'vertical': record[2], **dict(zip(measurements, map(float, record.groups()[2:])))})
    ascending = [row for row in rows if row['vertical'] == 'ascending' and row['elapsedSeconds'] >= expected['ascentSeconds']]
    grounded = [row for row in rows if row['vertical'] == 'ground']

    def upright(phase):
        return bool(phase) and all(
            all(row[axis] >= minimum for axis, minimum in expected['minimumUpZ'].items())
            and abs(row['seatUpZ'] - row['riderUpZ']) <= expected['seatRiderTolerance']
            for row in phase
        )

    return rows, {'sampledUprightMountAndRiderOnGround': upright(grounded),
                  'sampledUprightMountAndRiderDuringAscent': upright(ascending)}


def check_directional_flight_pitch(log_file, expected):
    rows = []
    with log_file.open(encoding='utf-8-sig', errors='replace') as stream:
        for line in stream:
            if match := MOUNT_FLIGHT_PITCH.search(line):
                movement, vertical, elapsed, forward, up, heading = match.groups()
                rows.append(dict(movement=movement, vertical=vertical, elapsedSeconds=float(elapsed),
                                 forwardZ=float(forward), pawnUpZ=float(up), headingDot=float(heading)))
    checks = {}
    for case in expected['cases']:
        matching = [row for row in rows if row['movement'] == case['movement'] and row['vertical'] == case['vertical']
                    and row['elapsedSeconds'] >= expected['minimumSeconds']]
        low, high = case['forwardZ']
        checks[case['name']] = bool(matching) and all(
            low <= row['forwardZ'] <= high and row['pawnUpZ'] >= expected['minimumPawnUpZ']
            and row['headingDot'] >= expected['minimumHeadingDot'] for row in matching)
    return rows, checks


def check_pet_control(log_file, report):
    ui = (report or {}).get('ui', {})
    labels = ('pet-controlled', 'pet-away', 'pet-after-reload', 'hunter-again')
    camera = {label: ui.get(label, {}) for label in labels}
    first = camera[labels[0]]
    hunter, pet = int(first.get('hunterGuid', 0)), int(first.get('petGuid', 0))
    phase = 'login'
    active, edges, control, poses = [], [], [], {}
    with log_file.open(encoding='utf-8-sig', errors='replace') as stream:
        for line in stream:
            if marker := PHASES.search(line):
                phase = marker[2]
            if frame := ACTIVE_MOVER.search(line):
                active.append(dict(phase=phase, guid=int(frame[1])))
            if (frame := MOTION_EDGE.search(line)) and frame[1] == 'tx' and int(frame[2], 16) in (0xB5, 0xB7):
                edges.append(dict(phase=phase, opcode=int(frame[2], 16), guid=int(frame[3])))
            if frame := CLIENT_CONTROL.search(line):
                control.append(dict(phase=phase, guid=int(frame[1], 16), allowed=int(frame[2])))
            if pose := REALM_CONTROL_POSE.search(line):
                poses[pose[1]] = float(pose[2]), float(pose[3])

    def travelled(before, after):
        return math.dist(poses[before], poses[after]) if before in poses and after in poses else None

    pet_travel = travelled('pet-before', 'pet-after')
    hunter_drift = travelled('hunter-before', 'hunter-held')
    return {'activeMoverFrames': active, 'movementEdges': edges, 'controlOrders': control, 'realmPoses': poses,
            'petTravelYards': pet_travel, 'hunterDriftYards': hunter_drift, 'camera': camera}, {
        'realmGrantedThenRevokedPetControl': bool(hunter and pet and hunter != pet)
            and [(row['guid'], row['allowed']) for row in control if row['guid'] == pet] == [(pet, 1), (pet, 0)]
            and any(row['guid'] == hunter and row['allowed'] and row['phase'] == 'release' for row in control),
        'activeMoverNamesThePetThenTheHunter': [row['guid'] for row in active if row['phase'] in ('possess', 'release')] == [pet, hunter],
        'onlyTheCorrectMoverSendsForwardAndStop': all(
            [(row['opcode'], row['guid']) for row in edges if row['phase'] == step] == [(0xB5, guid), (0xB7, guid)]
            for step, guid in [('pet-move', pet), ('hunter-move', hunter)]),
        'realmObservedThePetMovingAndTheHunterStayingPut': pet_travel is not None and pet_travel >= 3
            and hunter_drift is not None and hunter_drift < .15,
        'cameraFollowedPetAcrossReloadAndReturnedToHunter': all(
            camera[label].get('moverGuid') == str(guid) and camera[label].get('cameraPivotErrorYards', 1000) < .25
            for label, guid in zip(labels, (pet, pet, pet, hunter))),
    }


def check_gameobject_despawn(log_file, expected):
    rows = []
    with log_file.open(encoding='utf-8-sig', errors='replace') as stream:
        for line in stream:
            if record := GAMEOBJECT_DESPAWN.search(line):
                rows.append(dict(zip(('entry', 'animation', 'durationMs'), map(int, record.groups()))))
    return rows, {'playedOriginalGameObjectDespawnAnimation': expected in rows}


def check_gameobject_quest(log_file, expected, peer, fixture, passed):
    frames, clicks = [], []
    with log_file.open(encoding='utf-8-sig', errors='replace') as stream:
        for number, line in enumerate(stream, 1):
            if frame := QUEST_INTERACTION.search(line):
                frames.append(dict(line=number, event=frame[1], guid=int(frame[2]), quest=int(frame[3] or 0)))
            if (click := WORLD_OBJECT_CLICK.search(line)) and int(click[1]) == expected['entry']:
                clicks.append(dict(line=number, guid=int(click[2])))
    guid = clicks[-1]['guid'] if clicks else 0
    quest = int(expected['quest'])
    status = []
    if passed:
        account, player = int(fixture['accountId']), int(fixture['guid'])
        if peer.owned_account(fixture) == account:
            peer.wait_offline(player, account)
            status = peer.sql('SELECT q.status FROM idlewow_characters.character_queststatus q '
                              'JOIN idlewow_characters.characters c ON c.guid=q.guid '
                              f'WHERE c.guid={player} AND c.account={account} AND q.quest={quest} AND c.online=0;')
    return {'viewportClicks': clicks, 'decodedFrames': frames, 'realmQuestStatus': status}, {
        'bothClicksPickedTheSameGameObject': len(clicks) == 2 and clicks[0]['guid'] == guid
            and guid >> 48 == 0xF110 and (guid >> 24) & 0xFFFFFF == expected['entry'],
        'sameGameObjectOpenedAndAcceptedTheQuest': [(row['event'], row['guid'], row['quest']) for row in frames] == [
            ('gameobject-use', guid, 0), ('quest-details', guid, quest), ('quest-accept', guid, quest)],
        'realmPersistedQuestAsIncomplete': status == [['3']],
    }


def check_fishing_bobber(log_file, report):
    clicks, uses, bites, catches = [], [], [], []
    with log_file.open(encoding='utf-8-sig', errors='replace') as stream:
        for number, line in enumerate(stream, 1):
            if (click := WORLD_OBJECT_CLICK.search(line)) and int(click[1]) == 35591:
                clicks.append(dict(line=number, guid=int(click[2])))
            if (use := QUEST_INTERACTION.search(line)) and use[1] == 'gameobject-use':
                uses.append(dict(line=number, guid=int(use[2])))
            if frame := FISHING_INTERACTION.search(line):
                record = dict(line=number, guid=int(frame[2]))
                if frame[1] == 'fishing-bite':
                    bites.append({**record, 'customAnimation': int(frame[3])})
                else:
                    catches.append({**record, 'items': int(frame[3])})
    ui = (report or {}).get('ui', {})
    samples = [ui.get(label, {}) for label in ('earlyBobber', 'waitingBobber', 'bitingBobber')]
    early, waiting, biting = [int(sample.get('guid', 0)) for sample in samples]
    return {'viewportClicks': clicks, 'uses': uses, 'bites': bites, 'catches': catches, 'visualSamples': samples}, {
        'earlyAndReadyClicksUsedDifferentOwnedBobbers': early > 0 and waiting == biting > 0 and early != waiting
            and [row['guid'] for row in clicks] == [early, biting] and [row['guid'] for row in uses] == [early, biting],
        'serverBitePrecededOneUseAndLootFromThatBobber': len(bites) == len(catches) == 1 and len(uses) == 2
            and uses[0]['line'] < bites[0]['line'] < uses[1]['line'] < catches[0]['line']
            and bites[0]['guid'] == catches[0]['guid'] == biting and bites[0]['customAnimation'] == 0 and catches[0]['items'] > 0,
        'visibleSplashAndExtendedRange': all(5 < sample.get('distanceYards', 0) < 100 for sample in samples)
            and samples[0].get('animation') == samples[1].get('animation') == 0
            and samples[2].get('animation') == 153 and samples[2].get('particles', 0) > 0,
    }


def check_world_item_quest(log_file, expected, peer, fixture, passed):
    item_use = re.compile(r'LogWowPacketAuditQuest: gameobject-item-use guid=(\d+) mask=0x([0-9A-Fa-f]+) '
                          r'spell=(\d+) item=(\d+) bag=(\d+) slot=(\d+) cast=(\d+)\s*$')
    quest_credit = re.compile(r'LogWowPacketAuditQuest: gameobject-quest-credit guid=(\d+) entry=(\d+) '
                              r'quest=(\d+) count=(\d+)/(\d+)\s*$')
    camera = re.compile(r'GameplayProbe: frame_camera_target entry=(\d+) guid=(\d+) yards=([\d.]+) origin=' + SEAT_POINT + r'\s*$')
    object_state = re.compile(r'GameplayProbe: entry=(\d+) guid=(\d+) state=(\d+) dynamic=0x([\da-fA-F]+)\s*$')
    clicks, uses, credits, distances, states = [], [], [], [], []
    phase = ''
    with log_file.open(encoding='utf-8-sig', errors='replace') as stream:
        for number, line in enumerate(stream, 1):
            if marker := PHASES.search(line):
                phase = marker[2]
            if click := WORLD_OBJECT_CLICK.search(line):
                clicks.append(dict(line=number, phase=phase, entry=int(click[1]), guid=int(click[2])))
            if use := item_use.search(line):
                fields = dict(zip(('spell', 'item', 'bag', 'slot', 'cast'), map(int, use.groups()[2:])))
                uses.append(dict(line=number, phase=phase, guid=int(use[1]), mask=int(use[2], 16), **fields))
            if (credit := quest_credit.search(line)) and int(credit[3]) == expected['quest']:
                fields = dict(zip(('guid', 'entry', 'quest', 'count', 'required'), map(int, credit.groups())))
                credits.append(dict(line=number, phase=phase, **fields))
            if position := camera.search(line):
                distances.append(dict(phase=phase, entry=int(position[1]), guid=int(position[2]), yards=float(position[3]),
                                      origin=list(map(float, position.groups()[3:]))))
            if expected.get('inactiveControl') and (state := object_state.search(line)) and int(state[1]) == expected['entry']:
                states.append(dict(phase=phase, guid=int(state[2]), state=int(state[3]), activation=int(state[4], 16) & 1))
    clicks_in_cast = [click for click in clicks if click['phase'] == 'cast']
    guid = clicks_in_cast[0]['guid'] if len(clicks_in_cast) == 1 else 0
    matched_click = bool(guid and guid >> 48 == 0xF110 and (guid >> 24) & 0xFFFFFF == expected['entry']
                         and clicks_in_cast[0]['entry'] == expected['entry'])
    matched_use = len(uses) == 1 and matched_click and (
        uses[0]['line'] > clicks_in_cast[0]['line'] and uses[0]['phase'] == 'cast' and uses[0]['guid'] == guid
        and uses[0]['mask'] == 0x0800 and uses[0]['spell'] == expected['spell'])
    matched_credit = len(credits) == 1 and matched_use and (
        credits[0]['line'] > uses[0]['line'] and credits[0]['guid'] == guid and credits[0]['entry'] == expected['entry']
        and credits[0]['count'] == credits[0]['required'] == 1)

    expected_counts = list(map(str, expected['counts']))
    columns = ','.join(f'q.mobcount{index}' for index in range(1, len(expected_counts) + 1))
    expected_item_count = expected.get('remainingItems')
    item_columns = 'i.guid,i.count' if expected_item_count is not None else 'i.guid'
    counts, owned_items, placements = [], [], []
    if passed:
        account, player = int(fixture['accountId']), int(fixture['guid'])
        if peer.owned_account(fixture) == account:
            peer.wait_offline(player, account)
            quest, item_entry = int(expected['quest']), int(expected['item'])
            counts = peer.sql(f'SELECT {columns} FROM idlewow_characters.character_queststatus q '
                              'JOIN idlewow_characters.characters c ON c.guid=q.guid '
                              f'WHERE c.guid={player} AND c.account={account} AND q.quest={quest} AND c.online=0;')
            owned_items = peer.sql(f'SELECT {item_columns} FROM idlewow_characters.item_instance i '
                                   'JOIN idlewow_characters.characters c ON c.guid=i.owner_guid '
                                   f'WHERE c.guid={player} AND c.account={account} AND i.itemEntry={item_entry} AND c.online=0;')
            spawn, entry, map_id = int(expected['spawn']), int(expected['entry']), int(expected.get('map', 0))
            placements = peer.sql('SELECT position_x,position_y,position_z FROM idlewow_world.gameobject '
                                  f'WHERE guid={spawn} AND id={entry} AND map={map_id};')
    matched_item = matched_use and len(owned_items) == 1 and uses[0]['item'] == ((0x4000 << 48) | int(owned_items[0][0]))
    matched_placement = len(placements) == 1 and any(
        row['guid'] == guid and row['phase'] == 'cast' and math.dist(row['origin'], list(map(float, placements[0]))) <= 0.1
        for row in distances)
    fields = {'viewportClicks': clicks, 'decodedUses': uses, 'decodedCredits': credits, 'distances': distances,
              'realmObjectiveCounts': counts, 'ownedItemInstances': owned_items}
    checks = {
        'oneClickSentOneGameObjectItemCast': matched_use,
        'realmPersistedOnlyTheSelectedObjective': counts == [expected_counts],
    }
    if expected.get('inactiveControl'):
        fields['objectStates'] = states
        checks.update(
            targetingPickedThePermanentQuestObject=matched_click and matched_placement,
            realmCreditedTheSameQuestObject=matched_credit,
            castUsedTheFixtureOwnedQuestItem=matched_item,
            sameVisibleObjectChangedFromInactiveToActive=any(
                row['phase'] == 'inactive' and row['guid'] == guid and row['state'] == 1 and row['activation'] == 0
                for row in states) and any(
                row['phase'] == 'cast' and row['guid'] == guid and row['state'] == 1 and row['activation'] == 1
                for row in states),
        )
    else:
        checks.update(targetingPickedThePermanentFlame=matched_click and matched_placement,
                      realmCreditedTheSameFlame=matched_credit, castUsedTheFixtureOwnedQuestRod=matched_item)
    if expected_item_count is not None:
        checks['realmPersistedTheExpectedRemainingItemCount'] = sum(int(row[1]) for row in owned_items) == expected_item_count
    return fields, checks


def check_taxi_splines(log_file, guid, expected):
    orders, acks, requests, transfers = [], [], [], []
    for number, line in enumerate(log_file.read_text(encoding='utf-8-sig', errors='replace').splitlines(), 1):
        if match := re.search(r'LogWowPacketAuditMovement: taxi-request npc=(\d+) from=(\d+) to=(\d+)', line):
            npc, origin, destination = map(int, match.groups())
            requests.append({'line': number, 'npc': npc, 'from': origin, 'to': destination})
        if match := re.search(r'LogWowPacketAuditMovement: flying-spline guid=(\d+) id=(\d+) duration=(\d+) points=(\d+)', line):
            mover, identifier, duration, points = map(int, match.groups())
            if mover == guid:
                orders.append({'line': number, 'id': identifier, 'duration': duration, 'points': points})
        if match := re.search(r'LogWowPacketAuditMovement: spline-ack guid=(\d+) id=(\d+) pos=\(([-.\d]+),([-.\d]+),([-.\d]+)\)', line):
            mover, identifier, x, y, z = match.groups()
            if int(mover) == guid:
                acks.append({'line': number, 'id': int(identifier), 'position': list(map(float, (x, y, z)))})
        if match := re.search(r'LogWowPacket: NEW_WORLD: map=(\d+) pos=\(([-.\d]+),([-.\d]+),([-.\d]+)\)', line):
            world, x, y, z = match.groups()
            transfers.append({'line': number, 'map': int(world), 'position': list(map(float, (x, y, z)))})
    checkpoints = expected['ends']
    paired = len(orders) == len(acks) == len(checkpoints) and all(
        order['line'] < ack['line'] and order['id'] == ack['id'] and order['duration'] > 0 and order['points'] > 0
        for order, ack in zip(orders, acks))
    valid_world = (len(checkpoints) == 1 and not transfers) or (paired and len(checkpoints) == 2 and len(transfers) == 1
        and transfers[0]['map'] == expected.get('transferMap')
        and math.dist(transfers[0]['position'], expected['transferPosition']) <= 1
        and acks[0]['line'] < transfers[0]['line'] < acks[1]['line'])
    return {'request': requests, 'splines': orders, 'acknowledgements': acks, 'transfers': transfers}, {
        'theStockTaxiButtonSentTheDirectRoute': len(requests) == 1 and requests[0]['npc'] > 0
            and (requests[0]['from'], requests[0]['to']) == (expected['from'], expected['to']),
        'eachLocalSplineEchoedItsServerIdOnce': paired and len({row['id'] for row in acks}) == len(acks),
        'splineAcksAreAtTheDbcEndpoints': paired and all(math.dist(a['position'], p) <= 1 for a, p in zip(acks, checkpoints)),
        'correctWorldHandoffAtSplineEnd': valid_world,
    }


def check_vehicle_seat_visual(log_file, expected):
    with log_file.open(encoding='utf-8-sig', errors='replace') as stream:
        rows = [dict(zip(('kit', 'seat', 'attachment', 'ride', 'local'), map(int, visual.groups())))
                for line in stream if (visual := VEHICLE_SEAT_VISUAL.search(line))]
    return rows, {'renderedSeatUsesDbcAttachmentAndRideClip': expected in rows}


def check_vehicle_reboard_ack(log_file, rider_guid, expected):
    orders, placements, acks = [], [], []
    phase = ''
    with log_file.open(encoding='utf-8-sig', errors='replace') as stream:
        for line_number, line in enumerate(stream, 1):
            if marker := PHASES.search(line):
                phase = marker[2]
            if phase != expected['phase']:
                continue
            if ((order := MOVEMENT_ORDER.search(line)) and order[1] == 'rx'
                    and order[2] == '0x00E8' and int(order[3]) == rider_guid):
                orders.append({'line': line_number, 'counter': int(order[4])})
            if (spline := TRANSPORT_SPLINE.search(line)) and int(spline[1]) == rider_guid:
                placements.append({'line': line_number, 'transport': int(spline[2]), 'seat': int(spline[3])})
            if ((ack := TRANSPORT_ROOT_ACK.search(line)) and ack[1] == '0x00E9' and int(ack[2]) == rider_guid):
                acks.append({'line': line_number, 'counter': int(ack[3]), 'transport': int(ack[4]), 'seat': int(ack[5])})
    valid = [ack for ack in acks if ack['transport'] and ack['seat'] == expected['seat']
             and any(order['counter'] == ack['counter'] and order['line'] < ack['line'] for order in orders)
             and any(spline['line'] < ack['line'] and spline['transport'] == ack['transport'] and spline['seat'] == ack['seat']
                     for spline in placements)]
    checks = {'rootAcknowledgementUsedConfirmedVehicleAndSeat': bool(orders and acks) and valid == acks
              and {ack['counter'] for ack in acks} == {order['counter'] for order in orders}}
    return {'riderGuid': rider_guid, 'orders': orders, 'placements': placements, 'acknowledgements': acks}, checks


def check_vehicle_driver_actions(log_file, vehicle_guid, expected):
    spell_by_phase = {expected['ramPhase']: expected['ramSpell'], expected['hurlPhase']: expected['hurlSpell'],
                      expected['refusalPhase']: expected['ramSpell']}
    requests = {phase: [] for phase in spell_by_phase}
    launches = {phase: [] for phase in spell_by_phase}
    angles, trajectories, movement_tails, rendered, failures = [], [], [], [], []
    aim = None
    recovery = None
    phase = ''
    with log_file.open(encoding='utf-8-sig', errors='replace') as stream:
        for line_number, line in enumerate(stream, 1):
            if marker := PHASES.search(line):
                phase = marker[2]
            spell = spell_by_phase.get(phase)
            if spell is not None:
                if (request := CONTROLLED_SPELL_REQUEST.search(line)) and int(request[3]) == spell:
                    requests[phase].append(dict(line=line_number, guid=int(request[1]), counter=int(request[2]),
                                                spell=int(request[3]), flags=int(request[4], 16), targets=int(request[5], 16)))
                if (cast := SPELL_GO_IDENTITY.search(line)) and int(cast[3]) == spell:
                    launches[phase].append(dict(line=line_number, guid=int(cast[1]), counter=int(cast[2]), spell=int(cast[3])))
            if phase == expected['hurlPhase'] and (trajectory := CONTROLLED_TRAJECTORY.search(line)):
                trajectories.append(dict(guid=int(trajectory[1]), counter=int(trajectory[2]), spell=int(trajectory[3]),
                                         source=tuple(map(float, trajectory.groups()[3:6])),
                                         destination=tuple(map(float, trajectory.groups()[6:9])),
                                         radians=float(trajectory[10]), speed=float(trajectory[11])))
            if phase == expected['hurlPhase'] and (movement := TRAJECTORY_MOVEMENT.search(line)):
                movement_tails.append(dict(guid=int(movement[1]), counter=int(movement[2]), spell=int(movement[3]), opcode=movement[4],
                                           mover=int(movement[5]), timestamp=int(movement[6]), flags=int(movement[7], 16),
                                           flags2=int(movement[8], 16), position=tuple(map(float, movement.groups()[8:11])),
                                           orientation=float(movement[12]), radians=float(movement[13])))
            if phase == expected['hurlPhase'] and (missile := RENDERED_TRAJECTORY.search(line)):
                rendered.append(dict(line=line_number, guid=int(missile[1]), counter=int(missile[2]), spell=int(missile[3]),
                                     realmSource=tuple(map(float, missile.groups()[3:6])),
                                     renderedStart=tuple(map(float, missile.groups()[6:9]))))
            if phase == expected['refusalPhase'] and (failure := CONTROLLED_SPELL_FAILURE.search(line)):
                failures.append(dict(line=line_number, counter=int(failure[1]), spell=int(failure[2]), reason=int(failure[3])))
            if phase == expected['refusalPhase'] and (cooldown := RAM_RECOVERY.search(line)):
                recovery = dict(line=line_number, start=float(cooldown[1]), duration=float(cooldown[2]),
                                ready=bool(int(cooldown[3])))
            if phase == expected['anglePhase'] and (state := VEHICLE_AIM_STATE.search(line)):
                aim = dict(normalized=float(state[1]), radians=float(state[2]), markerY=float(state[3]), updates=int(state[4]))
            if phase == expected['anglePhase'] and (sample := MOVER_PITCH.search(line)):
                angles.append(dict(line=line_number, direction=sample[1], opcode=sample[2], guid=int(sample[3]),
                                   radians=float(sample[4])))
    ram = requests[expected['ramPhase']]
    hurl = requests[expected['hurlPhase']]
    repeat = requests[expected['refusalPhase']]
    valid_ram = bool(vehicle_guid and len(ram) == 1 and ram[0]['guid'] == vehicle_guid
                     and ram[0]['flags'] == 0 and ram[0]['targets'] == 0)
    valid_hurl = bool(vehicle_guid and len(hurl) == 1 and hurl[0]['guid'] == vehicle_guid
                      and hurl[0]['flags'] == 2 and hurl[0]['targets'] == 0x60)
    sent_angles = [row for row in angles if row['direction'] == 'tx']
    pitch_opcodes = {row['opcode'] for row in sent_angles}
    pitch_range = [row['radians'] for row in sent_angles]
    checks = {'ramUsesVehicleGuidWithoutExplicitTarget': valid_ram,
              'realmConfirmedRamFromTheVehicle': valid_ram and any(
                  row['guid'] == vehicle_guid and row['line'] > ram[0]['line'] for row in launches[expected['ramPhase']]),
              'hurlUsesVehicleAndAimedTrajectory': valid_hurl and aim is not None and any(
                  row['guid'] == vehicle_guid and row['spell'] == expected['hurlSpell'] and row['counter'] == hurl[0]['counter']
                  and math.isclose(row['speed'], expected['missileSpeed'], abs_tol=0.01) and math.dist(row['source'], row['destination']) > 1
                  and math.isclose(row['radians'], aim['radians'], abs_tol=0.05) for row in trajectories),
              'realmConfirmedHurlFromTheVehicle': valid_hurl and any(
                  row['guid'] == vehicle_guid and row['line'] > hurl[0]['line'] for row in launches[expected['hurlPhase']]),
              'realmRefusedOnlyTheRepeatedRam': bool(vehicle_guid and len(repeat) == 1 and repeat[0]['guid'] == vehicle_guid
                  and repeat[0]['flags'] == 0 and repeat[0]['targets'] == 0 and not launches[expected['refusalPhase']] and any(
                      row['counter'] == repeat[0]['counter'] and row['spell'] == expected['ramSpell']
                      and row['reason'] == expected['refusalReason'] and row['line'] > repeat[0]['line'] for row in failures)),
              'ramCooldownRecoversAfterPrivateFailure': bool(recovery and recovery['ready'] and recovery['start'] > 0
                  and math.isclose(recovery['duration'], 4.0, abs_tol=0.03)
                  and any(row['reason'] == expected['refusalReason'] and row['line'] < recovery['line'] for row in failures)),
              'aimControlsSendWithTheVehicleGuid': bool(vehicle_guid and {'0x00BF', '0x00C0', '0x00C1'} <= pitch_opcodes
                                                       and all(row['guid'] == vehicle_guid for row in sent_angles)),
              'vehicleAimChangesTheWireAngle': bool(pitch_range and max(pitch_range) - min(pitch_range) >= expected['minimumPitchSpanRadians'])}
    if expected.get('requireEmbeddedStop'):
        checks['hurlCarriesCompleteVehicleStop'] = bool(valid_hurl and any(
            row['guid'] == vehicle_guid == row['mover'] and row['counter'] == hurl[0]['counter']
            and row['spell'] == expected['hurlSpell'] and row['opcode'] == '0x00B7' and row['timestamp'] > 0 and not (row['flags'] & 0xF)
            and any(sample['counter'] == row['counter'] and math.dist(sample['source'][:2], row['position'][:2]) <= 6
                    and 0.3 < sample['source'][2] - row['position'][2] < 4.0
                    and math.isclose(sample['radians'], row['radians'], abs_tol=0.025) for sample in trajectories)
            for row in movement_tails))
    if expected.get('requireAimedRender'):
        checks['hurlMissileStartsAtRealmConfirmedSource'] = bool(valid_hurl and any(
            row['guid'] == vehicle_guid and row['counter'] == hurl[0]['counter'] and row['spell'] == expected['hurlSpell']
            and math.dist(row['realmSource'], row['renderedStart']) < 0.015
            and any(cast['guid'] == row['guid'] and cast['counter'] == row['counter'] and cast['line'] < row['line']
                    for cast in launches[expected['hurlPhase']]) for row in rendered))
    return {'vehicleGuid': vehicle_guid, 'requests': requests, 'launches': launches, 'refusals': failures,
            'ramRecovery': recovery, 'aim': aim, 'trajectories': trajectories, 'trajectoryMovement': movement_tails,
            'renderedTrajectory': rendered, 'pitchFrames': angles}, checks


def check_vehicle_seat_world_pose(log_file, expected):
    rows = []
    with log_file.open(encoding='utf-8-sig', errors='replace') as stream:
        for line in stream:
            if not (sample := VEHICLE_SEAT_WORLD.search(line)):
                continue
            kit, seat, attachment, base_loop = map(int, sample.groups()[:4])
            if (kit, seat, attachment, base_loop) != tuple(expected[key] for key in ('kit', 'seat', 'attachment', 'baseLoop')):
                continue
            rider = tuple(map(float, sample.groups()[4:7]))
            driver = tuple(map(float, sample.groups()[7:10]))
            model = tuple(map(float, sample.groups()[10:13]))
            rows.append(dict(kit=kit, seat=seat, attachment=attachment, baseLoop=base_loop,
                             riderWorldYards=rider, driverWorldYards=driver, riderModelYards=model,
                             driverGapYards=math.dist(rider[:2], driver[:2]), heightDifferenceYards=rider[2] - driver[2],
                             riderUpZ=float(sample[14])))
    return rows, {'occupiedSidecarUnfoldedAndRiderSeparated': any(
        row['driverGapYards'] >= expected['minimumDriverGapYards']
        and row['heightDifferenceYards'] >= expected['minimumHeightDifferenceYards']
        and row['riderUpZ'] >= expected['minimumUpZ'] for row in rows)}


def check_relayed_movement_edges(log_file, own_guid, cases):
    samples = []
    phase = ''
    phases = {case['phase'] for case in cases}
    with log_file.open(encoding='utf-8-sig', errors='replace') as stream:
        for line in stream:
            if marker := PHASES.search(line):
                phase = marker[2]
            if phase in phases and (event := MOTION_EDGE.search(line)) and int(event[3]) == own_guid:
                samples.append(dict(phase=phase, direction=event[1], opcode=event[2], flags=event[4], facing=float(event[5])))
    checks = {}
    for case in cases:
        mask, value = int(case['mask'], 16), int(case['value'], 16)
        matched = [r for r in samples if r['phase'] == case['phase'] and r['opcode'] == case['opcode']]
        sent = [r for r in matched if r['direction'] == 'tx']
        relayed = [r for r in matched if r['direction'] == 'rx']
        checks[case['name']] = bool(sent and relayed) and (
            all(int(r['flags'], 16) & mask == value for r in matched)
            and any(abs(tx['facing'] - rx['facing']) < .001 for tx in sent for rx in relayed))
    return samples, checks


def check_observer_flight(log_file, primary_guid):
    records = []
    phase = ''
    with log_file.open(encoding='utf-8-sig', errors='replace') as stream:
        for line in stream:
            if marker := PHASES.search(line):
                phase = marker[2]
            if (event := OBSERVER_FLIGHT.search(line)) and int(event[2], 16) == primary_guid:
                records.append(dict(phase=phase, opcode=event[1], before=event[3], after=event[4],
                                    pitchRadians=float(event[5]), zYards=float(event[6])))
    grant = [i for i,r in enumerate(records) if r['phase'] == 'mount-grant' and r['opcode'] == '0x03AD'
             and int(r['after'], 16) & 0x03000000 == 0x01000000]
    takeoff = [i for i,r in enumerate(records) if r['phase'] == 'mount-takeoff' and r['opcode'] == '0x0346'
               and int(r['before'], 16) & 0x03000000 == 0x01000000
               and int(r['after'], 16) & 0x03000000 == 0x03000000]
    revoke = [i for i,r in enumerate(records) if r['phase'] == 'revoke' and r['opcode'] == '0x03AD'
              and int(r['before'], 16) & 0x03000000 and int(r['after'], 16) & 0x03001000 == 0x00001000
              and r['pitchRadians'] == 0.0]
    return records, dict(observerAppliedFlightPermission=bool(grant),
                         observerAppliedTakeoffRelay=bool(takeoff),
                         observerAppliedAirborneRevoke=bool(grant and takeoff and revoke and grant[0] < takeoff[0] < revoke[-1]))


def check_flight_mouse_look(log_file, own_guid):
    samples = []
    phase = None
    phases = {'look-up', 'climb', 'look-down', 'dive'}
    with log_file.open(encoding='utf-8-sig', errors='replace') as stream:
        for line in stream:
            if marker := PHASES.search(line):
                phase = marker[2]
            if phase not in phases or not (wire := FLIGHT_MOUSE_PITCH.search(line)):
                continue
            direction, opcode, guid, flags, pitch, z = wire.groups()
            if int(guid) == own_guid:
                samples.append(dict(phase=phase, direction=direction, opcode=opcode, flags=flags,
                                    pitchRadians=float(pitch), zYards=float(z)))
    checks = {}
    for look, motion, sign in [('look-up', 'climb', 1), ('look-down', 'dive', -1)]:
        stationary = [r for r in samples if r['phase'] == look and r['opcode'] == '0x00DB'
                      and not (int(r['flags'], 16) & 0x00C0000F) and 0.18 < sign * r['pitchRadians'] < 1.55]
        sent = [r['pitchRadians'] for r in stationary if r['direction'] == 'tx']
        relayed = [r['pitchRadians'] for r in stationary if r['direction'] == 'rx']
        checks[look + '-stationary-pitch-relayed'] = bool(sent) and any(abs(sent[-1] - p) < .002 for p in relayed)
        for direction in ('tx', 'rx'):
            rows = [r for r in samples if r['phase'] == motion and r['direction'] == direction]
            starts = [r for r in rows if r['opcode'] == '0x00B5' and int(r['flags'], 16) & 1]
            stops = [r for r in rows if r['opcode'] == '0x00B7' and not (int(r['flags'], 16) & 0xF)]
            checks[motion + '-' + direction + '-uses-released-mouse-pitch'] = bool(sent and starts and stops) and (
                all(not (int(r['flags'], 16) & 0x00C00000) and abs(r['pitchRadians'] - sent[-1]) < .002 for r in rows)
                and sign * (stops[-1]['zYards'] - starts[0]['zYards']) >= 2.0)
    return samples, checks


def check_client_control(log_file, own_guid):
    rows = []
    with log_file.open(encoding='utf-8-sig', errors='replace') as stream:
        for line in stream:
            if (record := CLIENT_CONTROL.search(line)) and int(record[1], 16) == own_guid:
                active = int(record[3], 16)
                rows.append({'allowed': record[2] == '1', 'activeMover': 'self' if active == own_guid else 'other' if active else 'none'})
    relinquished = {'allowed': False, 'activeMover': 'none'}
    restored = {'allowed': True, 'activeMover': 'self'}
    return rows, {'serverRelinquishedAndRestoredLocalControl': relinquished in rows and restored in rows[rows.index(relinquished)+1:]}


def check_player_feedback(log_file, own_guid):
    feedback = {'ownPreResurrect': 0, 'durabilityLoss': 0, 'experience': []}
    with log_file.open(encoding='utf-8-sig', errors='replace') as stream:
        for line in stream:
            if (record := PRE_RESURRECT.search(line)) and int(record[1], 16) == own_guid:
                feedback['ownPreResurrect'] += 1
            elif line.rstrip().endswith('LogWowDirectFeedback: durability-death'):
                feedback['durabilityLoss'] += 1
            elif record := KILL_XP.search(line):
                feedback['experience'].append({'hasVictim': int(record[1], 16) != 0, 'amount': int(record[2]), 'kind': int(record[3]),
                                               'base': int(record[4]), 'groupMultiplier': float(record[5]), 'raf': record[6] == '1'})
    return feedback


def check_movement_orders(log_file, own_guid, family):
    frames, capsules, children = [], [], []
    with log_file.open(encoding='utf-8-sig', errors='replace') as stream:
        for line in stream:
            order = MOVEMENT_ORDER.search(line)
            if order and int(order[3]) == own_guid:
                frame = {'direction': order[1], 'opcode': order[2], 'counter': int(order[4])}
                if order[5]:
                    frame.update(flags=order[5], z=float(order[6]))
                if order[7]:
                    frame['height'] = float(order[7])
                if order[8]:
                    frame['apply'] = float(order[8])
                frames.append(frame)
            capsule = COLLISION_HEIGHT.search(line)
            if capsule:
                capsules.append({'serverHeight': float(capsule[1]), 'capsuleHeightCm': float(capsule[2]), 'centerDeltaCm': float(capsule[3])})
            child = COMPOUND_CHILD.search(line)
            if child:
                children.append(child[1])

    def matched_orders(request, reply):
        pairs = []
        pending = {}
        for frame in frames:
            counter = frame['counter']
            if frame['opcode'] == request and frame['direction'] == 'rx':
                pending[counter] = frame
            elif frame['opcode'] == reply and frame['direction'] == 'tx' and counter in pending:
                pairs.append((pending.pop(counter), frame))
        return pairs

    if family == 'root':
        checks = {
            'echoedRootWithRootFlag': any(int(ack['flags'], 16) & 0x00000800 for _, ack in matched_orders('0x00E8', '0x00E9')),
            'echoedUnrootWithClearFlags': any(not int(ack['flags'], 16) & 0x00100800 for _, ack in matched_orders('0x00EA', '0x00EB')),
        }
    elif family == 'collision':
        pairs = matched_orders('0x0516', '0x0517')
        heights = {request.get('height') for request, ack in pairs if request.get('height') == ack.get('height')}
        checks = {'twoDistinctEchoedCollisionHeights': len(heights) >= 2,
                  'echoedHeightsReachedCapsule': len(heights) >= 2 and all(
                      any(abs(sample['serverHeight'] - height) < 0.001 and
                          abs(sample['capsuleHeightCm'] - height * 100) < 0.02 for sample in capsules) for height in heights)}
    elif family in ('water-walk', 'hover-slow-fall'):
        expected = {'waterWalk': ('0x00DE', '0x00DF', '0x02D0', 0x10000000)} if family == 'water-walk' else {
            'hover': ('0x00F4', '0x00F5', '0x00F6', 0x40000000),
            'slowFall': ('0x00F2', '0x00F3', '0x02CF', 0x20000000),
        }
        checks = {}
        for name, (enable, disable, reply, flag) in expected.items():
            checks[name + 'Enabled'] = any(ack.get('apply') == 1 and int(ack['flags'], 16) & flag
                                           for _, ack in matched_orders(enable, reply))
            checks[name + 'Cleared'] = any(ack.get('apply') == 0 and not int(ack['flags'], 16) & flag
                                           for _, ack in matched_orders(disable, reply))
    else:
        checks = {'compoundMovementChildren': {'0x00DE', '0x00F2'} <= set(children)}
        if family == 'compound-aura-acks':
            checks['compoundHoverChild'] = '0x00F4' in children
            for enable, reply, flag in (('0x00DE', '0x02D0', 0x10000000), ('0x00F2', '0x02CF', 0x20000000),
                                        ('0x00F4', '0x00F6', 0x40000000)):
                checks[f'echoedCompoundOrder{enable}'] = any(ack.get('apply') == 1 and int(ack['flags'], 16) & flag
                                                            for _, ack in matched_orders(enable, reply))
    return {'framesForOwnedCharacter': frames, 'capsuleUpdates': capsules, 'compoundChildren': children}, checks


def prepare_owned_first_login_cinematic(peer, fixture):
    guid, account = int(fixture['guid']), int(fixture['accountId'])
    if fixture.get('closed') is not False or peer.owned_account(fixture) != account:
        raise RuntimeError('First-login cinematic requires a verified disposable account')
    # AzerothCore sets AT_LOGIN_FIRST (0x20) on creation and removes it on first entry.
    target = f'account={account} AND online=0 AND cinematic=1 AND (at_login & 32) <> 0'
    if peer.sql(f'SELECT guid,name FROM idlewow_characters.characters WHERE {target};') != [[str(guid), fixture['character']]]:
        raise RuntimeError('Expected the owned offline character before its first login')
    updated = peer.sql(f'UPDATE idlewow_characters.characters SET cinematic=0 WHERE guid={guid} AND {target}; '
                       'SELECT ROW_COUNT();')
    if updated != [['1']]:
        raise RuntimeError('Expected to enable exactly one owned first-login cinematic')


def seed_equipment_baseline(peer, fixture):
    guid, account = int(fixture['guid']), int(fixture['accountId'])
    if peer.owned_account(fixture) != account:
        raise RuntimeError('Equipment baseline requires a verified disposable account')
    item = peer.sql(
        'SELECT i.item FROM idlewow_characters.character_inventory i '
        'JOIN idlewow_characters.item_instance item ON item.guid=i.item AND item.owner_guid=i.guid '
        'JOIN idlewow_characters.characters c ON c.guid=i.guid '
        f'WHERE c.guid={guid} AND c.account={account} AND c.online=0 AND i.bag=0 AND i.slot=15;'
    )
    if len(item) != 1 or peer.sql(f'SELECT setguid FROM idlewow_characters.character_equipmentsets WHERE guid={guid};'):
        raise RuntimeError('Equipment baseline requires one owned equipped starter weapon and no existing sets')
    inserted = peer.sql(
        'INSERT INTO idlewow_characters.character_equipmentsets (guid,setindex,name,iconname,ignore_mask,item15) '
        f"SELECT guid,0,'QA Baseline','Interface\\\\Icons\\\\INV_Sword_04',512,{int(item[0][0])} "
        f'FROM idlewow_characters.characters WHERE guid={guid} AND account={account} AND online=0; SELECT ROW_COUNT();'
    )
    if inserted != [['1']]:
        raise RuntimeError('Expected one populated equipment set on the verified account')


def enchant_owned_mail_fixture(peer, fixture):
    guid, account = int(fixture['guid']), int(fixture['accountId'])
    if peer.owned_account(fixture) != account:
        raise RuntimeError('Mail fixture requires a verified disposable account')
    owned_attachment = (
        'FROM idlewow_characters.item_instance i '
        'JOIN idlewow_characters.mail_items a ON a.item_guid=i.guid AND a.receiver=i.owner_guid '
        'JOIN idlewow_characters.mail m ON m.id=a.mail_id AND m.receiver=a.receiver '
        'JOIN idlewow_characters.characters c ON c.guid=a.receiver '
        f"WHERE c.guid={guid} AND c.account={account} AND c.online=0 AND m.sender={guid} "
        "AND m.subject='QA Enchanted Mail' AND i.itemEntry=2496 AND i.count=1"
    )
    rows = peer.sql(f'SELECT i.guid,i.enchantments {owned_attachment};')
    if len(rows) != 1 or len(rows[0][1].split()) != 36 or any(int(value) for value in rows[0][1].split()):
        raise RuntimeError('Expected one unenchanted, mailed sword on the owned offline account')
    enchanted = '1900 ' + '0 ' * 35
    updated = peer.sql(
        'UPDATE idlewow_characters.item_instance i '
        f"SET enchantments='{enchanted}' WHERE i.guid={int(rows[0][0])} AND i.owner_guid={guid} "
        f'AND EXISTS (SELECT 1 FROM idlewow_characters.characters c WHERE c.guid=i.owner_guid AND c.account={account} AND c.online=0); '
        'SELECT ROW_COUNT();'
    )
    if updated != [['1']]:
        raise RuntimeError('Expected to prepare one enchantment on the owned offline attachment')


def prepare_owned_saved_letters(peer, fixture):
    guid, account = int(fixture['guid']), int(fixture['accountId'])
    if peer.owned_account(fixture) != account:
        raise RuntimeError('Saved-letter fixture requires a verified disposable account')
    messages = (
        ('QA Saved Letter Amber', 'Amber feathers are tucked into the small wooden chest.'),
        ('QA Saved Letter Blue', 'Blue lantern stands beside the window.'),
    )
    exact_messages = ' OR '.join(f"(BINARY m.subject='{subject}' AND BINARY m.body='{body}')" for subject, body in messages)
    owned = (
        f'WHERE c.guid={guid} AND c.account={account} AND c.online=0 AND m.sender={guid} '
        f'AND m.messageType=0 AND m.stationery=61 AND m.mailTemplateId=0 AND m.has_items=0 '
        f'AND m.money=0 AND m.cod=0 AND (m.checked & 4)=0 AND ({exact_messages})'
    )
    tables = 'idlewow_characters.mail m JOIN idlewow_characters.characters c ON c.guid=m.receiver'
    rows = peer.sql(f'SELECT m.id,m.subject,m.body FROM {tables} {owned} ORDER BY m.subject;')
    if [tuple(row[1:]) for row in rows] != list(messages):
        raise RuntimeError('Expected exactly two matching unsaved letters on the owned offline account')
    ids = ','.join(str(int(row[0])) for row in rows)
    # GM commands send support stationery. The stock mailbox saves letters only from normal mail.
    updated = peer.sql(f'UPDATE {tables} SET m.stationery=41 {owned} AND m.id IN ({ids}); SELECT ROW_COUNT();')
    if updated != [['2']]:
        raise RuntimeError('Expected to prepare normal stationery on both owned, offline letters')


def deliver_owned_auction_payout(peer, fixture):
    seller = int(fixture['guid'])
    secondary = fixture['secondary']
    buyer, buyer_account = int(secondary['guid']), int(secondary['accountId'])
    account = int(fixture['accountId'])
    if not fixture.get('qaAuctionFixture') or peer.owned_account(fixture) != account or peer.owned_account(secondary) != buyer_account:
        raise RuntimeError('Auction payout requires the recorded seller and buyer registrations')
    peer.wait_offline(seller, account)
    peer.wait_offline(buyer, buyer_account)
    if peer.sql(f'SELECT account,name,money FROM idlewow_characters.characters WHERE guid={seller} AND online=0;') != [
        [str(account), fixture['character'], '7900']
    ]:
        raise RuntimeError('Auction payout requires the exact offline seller with the deposit charged')
    if peer.sql(f'SELECT account,name,money FROM idlewow_characters.characters WHERE guid={buyer} AND online=0;') != [
        [str(buyer_account), secondary['character'], '6000']
    ]:
        raise RuntimeError('Auction payout requires the exact offline buyer with the buyout charged')
    rows = peer.sql(
        'SELECT id,subject,body,money,deliver_time,UNIX_TIMESTAMP() FROM idlewow_characters.mail '
        f'WHERE receiver={seller} AND messageType=2 AND has_items=0 ORDER BY id;')
    letters = {}
    for row in rows:
        subject, body = row[1].split(':'), row[2].split(':')
        if (len(subject) != 5 or subject[:2] != ['2589', '0'] or subject[2] not in {'2', '6'} or
            subject[4] != '1' or len(body) != 7 or int(body[0], 16) != buyer or
            body[1:5] != ['4000', '4000', '100', '200'] or subject[2] in letters):
            raise RuntimeError('Unexpected letter in the owned auction settlement')
        letters[subject[2]] = (subject, body, row)
    if set(letters) != {'2', '6'}:
        raise RuntimeError('Expected exactly one pending receipt and one delayed auction payout')
    paid, paid_body, payout = letters['2']
    pending, pending_body, notice = letters['6']
    if (paid[3] != pending[3] or payout[3] != '3900' or notice[3] != '0' or pending_body[5] != '3600' or
        int(payout[4]) - int(notice[4]) != 3600 or int(payout[4]) <= int(payout[5]) or paid_body[5:] != ['0', '0']):
        raise RuntimeError('Deposit, commission, payout or configured delivery delay differs from AzerothCore')
    mail_id, due, auction_id = int(payout[0]), int(payout[4]), int(paid[3])
    body_hash = hashlib.sha256(payout[2].encode('utf-8')).hexdigest()
    updated = peer.sql(
        'UPDATE idlewow_characters.mail m JOIN idlewow_characters.characters c ON c.guid=m.receiver '
        'SET m.deliver_time=UNIX_TIMESTAMP()-1 '
        f'WHERE m.id={mail_id} AND m.receiver={seller} AND m.messageType=2 AND m.subject=\'2589:0:2:{auction_id}:1\' '
        f'AND m.has_items=0 AND m.cod=0 AND SHA2(m.body,256)=\'{body_hash}\' '
        f'AND m.money=3900 AND m.deliver_time={due} AND c.money=7900 AND c.account={account} AND c.online=0; SELECT ROW_COUNT();')
    if updated != [['1']]:
        raise RuntimeError('The exact owned payout mail did not advance to its delivery time')
    return {'priceCopper': 4000, 'depositCopper': 100, 'commissionCopper': 200, 'payoutCopper': 3900,
            'serverDeliveryDelaySeconds': 3600, 'ownedPayoutDeliveryAdvanced': True}


def check_flight_fields(log_file, own_guid, landing_z, require_phases):
    phase = 'login'
    audit_rows = []
    recognized_standard_rows = 0
    with log_file.open(encoding='utf-8-sig', errors='replace') as stream:
        for line in stream:
            marker = PHASES.search(line)
            if marker:
                phase = marker[2]
            wire = FLIGHT_AUDIT.search(line)
            if wire:
                direction, opcode, guid, counter, flags, z, apply = wire.groups()
                if (direction == 'tx') != (flags is not None):
                    continue
                recognized_standard_rows += 'LogWowPacketAudit:' in line
                entry = {'phase': phase, 'direction': direction, 'opcode': opcode, 'guidMatchesFixture': int(guid) == own_guid,
                         'counter': int(counter)}
                if flags:
                    entry.update(flags=flags, z=float(z), apply=float(apply))
                audit_rows.append(entry)
    if not require_phases:
        return audit_rows, recognized_standard_rows, {}

    def find_pair(phase, opcode, apply, required=0, forbidden=0):
        rows = [row for row in audit_rows if row['phase'] == phase and row['guidMatchesFixture']]
        if len(rows) != 2:
            return None
        rx, tx = rows
        if rx['direction'] != 'rx' or rx['opcode'] != opcode or tx['direction'] != 'tx' or tx['opcode'] != '0x0345':
            return None
        flags = int(tx['flags'], 16)
        if rx['counter'] != tx['counter'] or tx['apply'] != apply or flags & required != required or flags & forbidden:
            return None
        return tx

    can_fly, flying, falling = 0x01000000, 0x02000000, 0x00001000
    login = find_pair('login', '0x0344', 0, forbidden=can_fly | flying)
    grant = find_pair('grant', '0x0343', 1, required=can_fly, forbidden=flying)
    revoke = find_pair('revoke', '0x0344', 0, required=falling, forbidden=can_fly | flying)
    return audit_rows, recognized_standard_rows, {
        'initialUnsetFields': bool(login), 'grantFields': bool(grant), 'airborneUnsetFields': bool(revoke),
        'measuredClimbAndLanding': bool(grant and revoke and landing_z is not None and
                                       revoke['z'] - grant['z'] > 1 and revoke['z'] - landing_z > 1),
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('route', choices=(*CASES, 'social', 'protocol'))
    parser.add_argument('name')
    parser.add_argument('--spec', type=Path)
    parser.add_argument('--receipt', required=True, type=Path)
    parser.add_argument('--output', required=True, type=Path)
    parser.add_argument('--baseline', action='store_true')
    parser.add_argument('--seed-equipment-baseline', action='store_true')
    args = parser.parse_args()
    if not re.fullmatch(r'[a-z0-9-]{1,32}', args.name):
        parser.error('Use a simple unique run name')
    if not args.spec and args.route not in CASES:
        parser.error('Supply the scenario with --spec')
    if args.seed_equipment_baseline and (not args.baseline or args.route != 'protocol'):
        parser.error('Seeding a saved set is only for the disposable protocol baseline')
    source = (args.spec or SPECS / CASES[args.route]).resolve()
    if source.parent != SPECS.resolve():
        parser.error('Use a scenario in the source verification directory')
    spec_bytes = source.read_bytes()
    spec = json.loads(spec_bytes.decode('utf-8-sig'))
    first_login_cinematic = spec.get('qaFirstLoginCinematic', False)
    if type(first_login_cinematic) is not bool:
        parser.error('qaFirstLoginCinematic must be true or false')

    driver_path = ROOT / 'scripts/test-wowunreal-ui-primary.py'
    driver_hash = digest(driver_path)
    primary = load('owned_primary', driver_path)
    from native_client_log import inspect_client_log

    runtime_hash = digest(EXE)
    receipt = json.loads(args.receipt.read_text(encoding='utf-8-sig'))
    if runtime_hash != receipt['installedRuntimeSha256'].lower():
        raise RuntimeError('Installed executable differs from the selected receipt')
    public = args.output.resolve() / args.name
    private = PRIVATE / args.name
    public.mkdir(exist_ok=False)
    private.mkdir(exist_ok=False)
    primary.LOGS = private
    peer = primary.peer
    peer.LOGS = private

    def state_fingerprint():
        tables = {}
        for query in STATE_QUERIES:
            table = query.split()[query.split().index('FROM') + 1]
            # A missing stdout read is indistinguishable from an empty table.
            # Only retry this read-only snapshot, never a fixture mutation.
            for attempt in range(3):
                result_rows = peer.sql(query + "\nSELECT 'qa_snapshot_complete';")
                if result_rows and result_rows[-1] == ['qa_snapshot_complete']:
                    rows = result_rows[:-1]
                    break
            else:
                raise RuntimeError(f'Incomplete verification snapshot of {table}')
            tables[table] = (len(rows), hashlib.sha256(json.dumps(rows, ensure_ascii=False).encode()).hexdigest())
        return tables

    baseline = state_fingerprint()
    generated = private / 'route.json'
    peer.write_json(generated, spec)
    sessions = []
    result = {'route': args.route, 'runtimeSha256': runtime_hash, 'sourceRevision': receipt['sourceRevision'],
              'spec': source.name, 'specSha256': hashlib.sha256(spec_bytes).hexdigest(),
              'fixtureDriverSha256': driver_hash, 'baseline': args.baseline, 'sessions': sessions}

    def hold_auction_settlement(fixture):
        fixture['qaAuctionSettlementHold'] = True
        result['ownedAuctionSettlementHeld'] = True

    def run_native_probe(fixture, run_name, scenario):
        if scenario.get('qaRelogPeerOnTerrain' if sessions else 'qaPeerOnTerrain'):
            from native_peer_ground import place_owned_peer
            placement = place_owned_peer(peer, fixture, ROOT / 'runtime/server/data/maps')
            result.setdefault('terrainPlacements', []).append(placement)
            scenario = {**scenario, 'qaOutfitPeerGuid': placement['guid']}
            if any(step['op'].startswith('peer_crowd_') for step in scenario['steps']):
                scenario['qaCrowdPeerGuid'] = placement['guid']
        elif scenario.get('qaRelogPeerOnTerrain') and not sessions:
            # Observe the copied height in the control run, prior to correcting it.
            scenario = {**scenario, 'qaOutfitPeerGuid': int(fixture['secondary']['guid'])}
        if args.seed_equipment_baseline and not sessions:
            seed_equipment_baseline(peer, fixture)
        if sessions and scenario.get('qaMailEnchantFixture'):
            enchant_owned_mail_fixture(peer, fixture)
        if sessions and scenario.get('qaSavedLettersFixture'):
            prepare_owned_saved_letters(peer, fixture)
        if sessions and scenario.get('qaAuctionSellerPayout'):
            try:
                result['auctionSettlement'] = deliver_owned_auction_payout(peer, fixture)
            except Exception:
                hold_auction_settlement(fixture)
                raise
        selection = bool(sessions and scenario.get('qaRelogCharacterSelectionPet'))
        # A first session may need to observe asynchronous work after its own
        # logout. The relog session still gets the normal logout sequence.
        if not selection and (sessions or not scenario.get('qaInitialOwnLogout')):
            scenario = {**scenario, 'qaLogoutOnFailure': True, 'steps': [*scenario['steps'], *LOGOUT_STEPS]}
        launch = private / run_name
        launch.mkdir()
        manifest = launch / 'process.json'
        launch_spec = launch / 'route.json'
        log_file = launch / 'client.log'
        scenario['output'] = str(launch / 'captures')
        peer.write_json(launch_spec, scenario)
        fixture['manifest'] = str(manifest)
        peer.write_json(primary.FIXTURE, fixture)
        cfg = peer.read_json(ROOT / 'runtime/client-wowunreal/idle-wow.json')
        startup = subprocess.STARTUPINFO()
        if not any(step.get('nativeMouse') for step in scenario['steps']):
            startup.dwFlags |= subprocess.STARTF_USESHOWWINDOW
            startup.wShowWindow = subprocess.SW_HIDE
        probe_argument = f'-gameplayprobe={launch_spec}'
        if selection:
            Path(scenario['output']).mkdir()
            probe_argument = f'-qacharacterpetcapture={scenario["output"]}'
        launch_args = [str(EXE), f'-wowdata={cfg["DataPath"]}', f'-UserDir={fixture["userDir"]}',
                       f'-abslog={log_file}', f'-character={fixture["character"]}', probe_argument,
                       '-autologin', '-autologintimeout=120', '-windowed', '-nosplash', '-WowPacketAudit',
                       f'-resx={scenario.get("width", 1280)}', f'-resy={scenario.get("height", 720)}']
        if scenario.get('qaStreamProfile'):
            launch_args.append('-wowstreamprofile')
        if scenario.get('qaTramMinimapTrace'):
            launch_args.append('-wowtramminimapprobe')
        # The primary driver gives the relog a different run name. The unique
        # launch directory above prevents preparing this initial run twice.
        if first_login_cinematic and run_name == args.name:
            prepare_owned_first_login_cinematic(peer, fixture)
        with subprocess.Popen(launch_args, cwd=EXE.parents[3], startupinfo=startup,
                              stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL) as process:
            try:
                owned = {'pid': process.pid, 'output': scenario['output'],
                         'steps': scenario['output'] if selection else str(launch_spec)}
                peer.write_json(manifest, owned)
                process_exit = process.wait(timeout=210 if scenario.get('qaExpectedNaturalExit') else 720)
            finally:
                if process.poll() is None:
                    process.kill()
                    process.wait(timeout=10)
        captures = Path(scenario['output'])
        report = peer.read_json(captures / 'probe.json')
        passed = bool(report and report.get('passed') and process_exit == 0)
        run = public / ('relog' if sessions else 'initial')
        run.mkdir()
        packets, malformed = extract_packets(log_file, run / 'packets.tsv')
        expectations = scenario.get('qaRelogPacketFrames' if sessions else 'qaPacketFrames', [])
        observed_phases = set()
        timeline = extract_timeline(log_file, run / 'timeline.tsv', args.route,
                                    (int(row['opcode'], 16) for row in expectations), observed_phases=observed_phases)
        if args.route == 'ground':
            checks = motion_checks(timeline)
        elif args.route == 'flight':
            checks = flight_checks(timeline)
            if source.name == '83-flight-mount-aura-packets.json':
                checks['normalMountAuraCancel'] = ('revoke', 'tx', 0x136, 4) in timeline
        elif args.route == 'social':
            checks = social_checks(timeline, relog=bool(sessions))
        else:
            checks = {}
        checks.update(frame_checks(timeline, expectations, observed_phases=observed_phases))
        if expected := scenario.get('qaLogoutResponses'):
            checks['logoutReplies'] = check_logout_responses(log_file, expected)
        if expected := scenario.get('qaExpectedNaturalExit'):
            terminal, measurement = check_natural_exit(log_file, expected, scenario['steps'], report or {})
            checks.update(terminal)
            peer.write_json(run / 'client-exit.json', measurement)
        if selection:
            preview = report.get('preview', {}) if report else {}
            checks['renderedPetFromOwnedRealmCharacter'] = (preview.get('class') == fixture['class']
                and preview.get('petDisplayId', 0) > 0 and preview.get('petLevel', 0) > 0
                and all(preview.get(field) == value for field, value in scenario.get('qaExpectedRosterPet', {}).items()))
            peer.write_json(run / 'character-selection-pet.json', preview)
        if expected := scenario.get('qaRelogVerifyWorldState' if sessions and 'qaRelogVerifyWorldState' in scenario else 'qaVerifyWorldState'):
            fields, field_checks = check_world_state(log_file, fixture['guid'], expected)
            checks.update(field_checks)
            peer.write_json(run / 'world-state-fields.json', fields)
        if taxi := scenario.get('qaVerifyTaxiSplines'):
            fields, field_checks = check_taxi_splines(log_file, fixture['guid'], taxi)
            checks.update(field_checks)
            peer.write_json(run / 'taxi-spline-wire.json', fields)
        if scenario.get('qaVerifyExpectedRideCancellation'):
            rows = re.findall(r'LogWowVehiclePackets: Cancelled expected vehicle ride: guid=(\d+)',
                log_file.read_text(encoding='utf-8-sig', errors='replace'))
            checks['realmClearedThePendingRideOnEachAttempt'] = len(rows) == 2 and rows[0] == rows[1] and int(rows[0]) > 0
        if scenario.get('qaVerifySplineSwim'):
            fields, transitioned, flags_valid = check_spline_flag(log_file, 'swim', 0x00200000, True)
            checks.update(decodedSplineSwimStartAndStop=transitioned, splineSwimFlagMatchesState=flags_valid)
            peer.write_json(run / 'spline-swim-fields.json', fields)
        if scenario.get('qaVerifySplineGravity'):
            fields, transitioned, flags_valid = check_spline_flag(log_file, 'gravity', 0x00000400, False)
            checks.update(decodedSplineGravityDisabledAndRestored=transitioned, splineGravityFlagMatchesState=flags_valid)
            peer.write_json(run / 'spline-gravity-fields.json', fields)
        if scenario.get('qaVerifySplineFlight'):
            fields, field_checks = check_spline_flight(log_file)
            checks.update(field_checks)
            peer.write_json(run / 'spline-flight-fields.json', fields)
        if entry := scenario.get('qaVerifyCreateSplineEntry'):
            fields, field_checks = check_create_spline(log_file, entry)
            checks.update(field_checks)
            peer.write_json(run / 'create-spline-fields.json', fields)
        if scenario.get('qaVerifyLootAssignments'):
            fields, field_checks = check_loot_assignments(log_file, fixture)
            checks.update(field_checks)
            peer.write_json(run / 'loot-assignments-fields.json', fields)
        if kits := scenario.get('qaVerifyDirectSpellKits'):
            fields, field_checks = check_direct_spell_kits(log_file, kits)
            checks.update(field_checks)
            peer.write_json(run / 'direct-spell-kits-fields.json', fields)
        if display := scenario.get('qaVerifyMountPresentation'):
            fields, field_checks = check_mount_presentation(log_file, display)
            checks.update(field_checks)
            peer.write_json(run / 'mount-presentation-fields.json', fields)
        if orientation := scenario.get('qaVerifyMountOrientation'):
            fields, field_checks = check_mount_orientation(log_file, orientation)
            checks.update(field_checks)
            peer.write_json(run / 'mount-flight-orientation.json', fields)
        if directional_pitch := scenario.get('qaVerifyDirectionalFlightPitch'):
            fields, field_checks = check_directional_flight_pitch(log_file, directional_pitch)
            checks.update(field_checks)
            peer.write_json(run / 'directional-flight-pitch.json', fields)
        if scenario.get('qaVerifyFlightMouseLook'):
            fields, field_checks = check_flight_mouse_look(log_file, fixture['guid'])
            checks.update(field_checks)
            peer.write_json(run / 'flight-mouse-look-wire.json', fields)
        if edge_cases := scenario.get('qaRelayedMovementEdges'):
            fields, field_checks = check_relayed_movement_edges(log_file, fixture['guid'], edge_cases)
            checks.update(field_checks)
            peer.write_json(run / 'movement-edge-fields.json', fields)
        if mover_cases := scenario.get('qaVerifyVehicleMoverEdges'):
            samples = (report or {}).get('ui', {})
            vehicle_guid = int(samples.get(mover_cases['vehicleSample'], {}).get('moverGuid', '0'))
            player_guid = fixture['guid']
            checks['controlledVehicleDistinctFromRider'] = bool(vehicle_guid and vehicle_guid != player_guid)
            evidence = {'vehicleGuid': vehicle_guid, 'playerGuid': player_guid}
            for role, guid, other_guid in (('vehicle', vehicle_guid, player_guid), ('player', player_guid, vehicle_guid)):
                cases = mover_cases[role]
                fields, field_checks = check_relayed_movement_edges(log_file, guid, cases)
                wrong_mover, _ = check_relayed_movement_edges(log_file, other_guid, cases)
                relevant_edges = {(case['phase'], case['opcode']) for case in cases}
                checks.update(field_checks)
                checks[f'{role}UsesExpectedMoverOnly'] = not any(
                    row['direction'] == 'tx' and (row['phase'], row['opcode']) in relevant_edges for row in wrong_mover)
                evidence[role] = fields
            peer.write_json(run / 'vehicle-mover-fields.json', evidence)
        if seat_visual := scenario.get('qaVerifyVehicleSeatVisual'):
            fields, field_checks = check_vehicle_seat_visual(log_file, seat_visual)
            checks.update(field_checks)
            peer.write_json(run / 'vehicle-seat-visuals.json', fields)
        if vehicle_reboard_ack := scenario.get('qaVerifyVehicleReboardAck'):
            fields, field_checks = check_vehicle_reboard_ack(log_file, fixture['guid'], vehicle_reboard_ack)
            checks.update(field_checks)
            peer.write_json(run / 'vehicle-reboard-ack.json', fields)
        if driver_actions := scenario.get('qaVerifyVehicleDriverActions'):
            sample = (report or {}).get('ui', {}).get(driver_actions['vehicleSample'], {})
            fields, field_checks = check_vehicle_driver_actions(log_file, int(sample.get('moverGuid', '0')), driver_actions)
            checks.update(field_checks)
            peer.write_json(run / 'vehicle-driver-actions.json', fields)
        if seat_world := scenario.get('qaVerifyVehicleSeatWorldPose'):
            fields, field_checks = check_vehicle_seat_world_pose(log_file, seat_world)
            checks.update(field_checks)
            peer.write_json(run / 'vehicle-seat-world-pose.json', fields)
        if scenario.get('qaVerifyObserverFlight'):
            fields, field_checks = check_observer_flight(log_file, fixture['guid'])
            checks.update(field_checks)
            peer.write_json(run / 'observer-flight-state.json', fields)
        if scenario.get('qaVerifyKnockback'):
            fields, field_checks = check_knockback(log_file, fixture['guid'])
            checks.update(field_checks)
            peer.write_json(run / 'knockback-fields.json', fields)
        if expected_despawn := scenario.get('qaVerifyGameObjectDespawn'):
            fields, field_checks = check_gameobject_despawn(log_file, expected_despawn)
            checks.update(field_checks)
            peer.write_json(run / 'gameobject-despawn-fields.json', fields)
        if expected_quest := scenario.get('qaVerifyGameObjectQuest'):
            fields, field_checks = check_gameobject_quest(log_file, expected_quest, peer, fixture, passed)
            checks.update(field_checks)
            peer.write_json(run / 'gameobject-quest-fields.json', fields)
        if expected_item_quest := scenario.get('qaVerifyWorldItemQuest'):
            fields, field_checks = check_world_item_quest(log_file, expected_item_quest, peer, fixture, passed)
            checks.update(field_checks)
            peer.write_json(run / 'world-item-quest-fields.json', fields)
        if scenario.get('qaVerifyFishingBobber'):
            fields, field_checks = check_fishing_bobber(log_file, report)
            checks.update(field_checks)
            peer.write_json(run / 'fishing-bobber-fields.json', fields)
        if scenario.get('qaVerifyPetControl'):
            fields, field_checks = check_pet_control(log_file, report)
            checks.update(field_checks)
            peer.write_json(run / 'pet-control-fields.json', fields)
        if scenario.get('qaVerifyClientControl'):
            fields, field_checks = check_client_control(log_file, fixture['guid'])
            checks.update(field_checks)
            peer.write_json(run / 'client-control-fields.json', fields)
        if scenario.get('qaVerifyDeathNotifications') or scenario.get('qaVerifyKillExperience'):
            fields = check_player_feedback(log_file, fixture['guid'])
            if scenario.get('qaVerifyDeathNotifications'):
                checks.update(decodedPreResurrectForOwnedPlayer=bool(fields['ownPreResurrect']), decodedDurabilityLoss=bool(fields['durabilityLoss']))
            if scenario.get('qaVerifyKillExperience'):
                checks['decodedOrdinarySoloKillExperience'] = any(row['hasVictim'] and row['kind'] == 0 and row['amount'] >= row['base'] > 0
                                                                 and row['groupMultiplier'] == 1 and not row['raf'] for row in fields['experience'])
            peer.write_json(run / 'player-feedback-fields.json', fields)
        if scenario.get('qaVerifyAccountDataTimes'):
            fields, field_checks = check_world_session_fields(log_file, timeline)
            checks.update(field_checks)
            peer.write_json(run / 'world-session-fields.json', fields)
        if family := scenario.get('qaVerifyRelogMovementOrders' if sessions else 'qaVerifyMovementOrders'):
            fields, field_checks = check_movement_orders(log_file, fixture['guid'], family)
            checks.update(field_checks)
            peer.write_json(run / 'movement-orders.json', fields)
        audit_rows, recognized, field_checks = check_flight_fields(
            log_file, fixture['guid'], report.get('z') if report else None, args.route == 'flight')
        checks.update(field_checks)
        malformed -= recognized
        if audit_rows and args.route == 'flight':
            peer.write_json(run / 'flight-fields.json', {'frames': audit_rows, 'finalActorZ': report.get('z') if report else None})
        if passed or args.baseline:
            for screenshot in captures.glob('*.png'):
                shutil.copyfile(screenshot, run / screenshot.name)
        summary = {'nativeProcessExit': process_exit, 'nativeRoutePassed': passed, 'plannedSteps': len(scenario['steps']),
                   'reportedSteps': len(report['steps']) if report else 0, 'nativeClientLog': inspect_client_log(log_file),
                   'metadataRows': sum(packet['count'] for packet in packets), 'rejectedMetadataRows': malformed,
                   'packets': packets,
                   'checks': checks}
        if report:
            inspections = report.get('ui', {})
            if any(step.get('coldAction') or step.get('coldBackpackBread') for step in scenario['steps']):
                source = next(step for step in scenario['steps'] if step.get('coldAction') or step.get('coldBackpackBread'))
                consumable = source.get('coldBackpackBread') or source.get('coldAction') == 'action-consumable'
                evidence = inspections.get('coldAction', {})
                checks['coldInput'] = (evidence.get('cachedBeforeClick') is False and
                                       evidence.get('requestedBeforeClick') is False and bool(evidence.get('receivedAt')))
                checks['singleItemResolved'] = (evidence.get('inOriginalBackpackSlot') is False and
                                                 evidence.get('equippedSameItem') is (not consumable) and
                                                 evidence.get('stillOwned') is (not consumable))
                if source.get('coldAction'):
                    button = inspections.get('BonusActionButton12', {})
                    checks['clickedActiveStanceButton'] = (button.get('hit') == 'BonusActionButton12' and
                                                            button.get('drawn') is True and button.get('inViewport') is True)
                summary['coldItemAction'] = evidence
            if any(step['op'] == 'peer_ground_sample' for step in scenario['steps']):
                from native_peer_ground import check_ground_samples
                summary['groundSamples'], report_checks = check_ground_samples(
                    inspections, bool(sessions), ROOT / 'runtime/server/data/maps')
                checks.update(report_checks)
            if any(step['op'] == 'peer_crowd_finish' for step in scenario['steps']):
                data = inspections.get('crowdQueries', {})
                rows = data.get('items', [])
                sent = {row['entry']: row['requestedByMs'] for row in rows}
                direct = sent.pop(data.get('directEntry'), None)
                background = sorted(sent.values())
                checks['completeOutfitObserved'] = (data.get('coldCreateOutfit') is True and len(rows) == 11
                                                    and len(background) == 10 and all('receivedMs' in row for row in rows))
                # A tooltip request can share a socket frame with the first background group.
                # Check the two paths by entry, including every later background request.
                checks['initialItemRequestLimit'] = (len(background) == 10 and
                    1 <= data.get('firstBatch', 0) == background.count(background[0]) <= 4)
                checks['subsequentItemRequestLimit'] = (len(background) == 10 and
                    all(t - background[0] >= (i - 3) * 125 - 50 for i, t in enumerate(background) if i >= 4))
                checks['foregroundItemPriority'] = (direct is not None and data.get('directImmediate') is True
                    and data.get('directEntry') == 11364 and data.get('backgroundBeforeDirect') == data.get('firstBatch')
                    and bool(background) and direct == background[0] < background[-1])
                summary['outfitQueries'] = data
            outputs = {key: value for key, value in inspections.items() if key.startswith('audio:')}
            if outputs:
                summary['audioOutputs'] = outputs
            if scenario.get('qaVerifyWorldReentry'):
                log = log_file.read_text(encoding='utf-8-sig', errors='replace')
                notice = 'World connection lost. Returned to login.'
                before, _, after = log.partition(notice)
                entry = 'World entry complete'
                checks.update(
                    oneDisconnectNotice=log.count(notice) == 1,
                    oneEntryOnEachSideOfDisconnect=before.count(entry) == after.count(entry) == 1,
                    sameProcessReentered=inspections.get('interruptedPid') == process.pid == inspections.get('reentryPid'))
                summary['reentry'] = {key: inspections.get(key) for key in ('interruptedPid', 'reentryPid')}
            measured = {step['label']: inspections[step['label']] for step in scenario['steps']
                        if step['op'] in ('inspect_vertical_motion', 'inspect_waterline', 'peer_wait_for_primary_run_speed',
                                          'peer_wait_for_primary_displacement', 'peer_wait_for_mover_displacement',
                                          'wait_position_changed', 'wait_camera_distance', 'observe_create_spline')
                        and step['label'] in inspections}
            if measured:
                summary['movementMeasurements'] = measured
            painted_frames = {step['name']: inspections[step['name']] for step in scenario['steps']
                              if step['op'] == 'inspect_frame' and (step.get('requirePaintedTexture') or step.get('expectedHit'))
                              and step['name'] in inspections}
            if painted_frames:
                summary['paintedFrameMeasurements'] = painted_frames
        if report and not passed:
            step = len(report['steps'])
            summary['failedStep'] = scenario['steps'][step]['op'] if step < len(scenario['steps']) else 'shutdown'
        sessions.append(summary)
        if not passed and scenario.get('qaAuctionSellerPayout') and fixture.get('qaAuctionFixture'):
            account, seller = int(fixture['accountId']), int(fixture['guid'])
            if peer.owned_account(fixture) == account and peer.sql(
                'SELECT 1 FROM idlewow_characters.mail m JOIN idlewow_characters.characters c ON c.guid=m.receiver '
                f'WHERE m.receiver={seller} AND m.messageType=2 AND c.account={account} LIMIT 1;'):
                hold_auction_settlement(fixture)
        return owned, passed

    primary.run_native_probe = run_native_probe
    sys.argv = [str(primary.__file__), '--steps', str(generated), '--name', args.name]
    if not spec.get('qaPeer'):
        sys.argv += ['--fixture-slot', args.name]
    try:
        result['routeExit'] = primary.main()
    except Exception as error:
        result['routeExit'] = 1
        result['exceptionType'] = type(error).__name__
        (private / 'failure.txt').write_text(str(error), encoding='utf-8')
    finally:
        fixture = peer.read_json(primary.FIXTURE)
        result['ownedFixtureClosed'] = bool(fixture and fixture.get('closed') and fixture.get('restored'))
        result['credentialsRemoved'] = bool(fixture and not fixture.get('password') and
                                            not (Path(fixture['userDir']) / 'Saved/WowCredentials.json').exists())
        final_state = state_fingerprint()
        # A realm may still be completing an asynchronous deletion. Preserve the
        # initial discrepancy and require two exact reads of the original state.
        if final_state != baseline and result['ownedFixtureClosed'] and result['credentialsRemoved']:
            result['initialStateDifferences'] = {
                table: {'beforeRows': before[0], 'observedRows': final_state[table][0]}
                for table, before in baseline.items() if final_state[table] != before}
            time.sleep(1)
            settled = state_fingerprint()
            if settled == baseline:
                final_state = state_fingerprint()
                result['stateRecheckMatchedTwice'] = final_state == baseline
        result['changedStateTables'] = sorted(table for table, before in baseline.items() if final_state[table] != before)
        result['preexistingStateMatched'] = not result['changedStateTables']
        result['runtimeUnchanged'] = runtime_hash == digest(EXE)
        result['realmOffline'] = peer.sql('SELECT COUNT(*) FROM idlewow_characters.characters WHERE online<>0;') == [['0']]
    cleanup = all(result[k] for k in ('ownedFixtureClosed', 'credentialsRemoved', 'preexistingStateMatched', 'runtimeUnchanged', 'realmOffline'))
    complete = len(sessions) == (2 if spec.get('qaRelogSteps') else 1)
    accepted = complete and result['routeExit'] == 0 and all(
        s['nativeRoutePassed'] and s['nativeClientLog']['status'] == 'clean' and s['metadataRows'] and
        not s['rejectedMetadataRows'] and all(s['checks'].values()) for s in sessions)
    result['accepted'] = accepted and cleanup
    for directory, session in zip(('initial', 'relog'), sessions):
        evidence = {'runtimeSha256': runtime_hash, 'auditEnabled': True, 'ownedFixtureClosed': result['ownedFixtureClosed'],
                    'credentialsRemoved': result['credentialsRemoved'], 'preexistingStateMatched': result['preexistingStateMatched'],
                    'runtimeUnchanged': result['runtimeUnchanged']}
        peer.write_json(public / directory / 'result.json', {**evidence, **session})
    peer.write_json(public / 'result.json', result)
    print(f'{args.name}: {len(sessions)} sessions, acceptance={accepted}, fixture cleanup={cleanup}', flush=True)
    return int(not cleanup or (not args.baseline and not accepted))


if __name__ == '__main__':
    raise SystemExit(main())
