"""Ground opt-in outdoor QA peers on the realm's terrain at their own XY."""

import math
import struct


def terrain_height(directory, map_id, x, y):
    # AzerothCore GridTerrainData stores 128 x 128 squares, four triangles
    # per square. Transposing the V9 and V8 axes gives another part of the map.
    u, v = (128 * (32 - axis / (1600 / 3)) for axis in (x, y))
    if not (0 <= u < 8192 and 0 <= v < 8192 and 0 <= map_id <= 999):
        raise ValueError('Peer outside map bounds')
    tile = directory / f'{map_id:03d}{int(u) // 128:02d}{int(v) // 128:02d}.map'
    data = tile.read_bytes()
    magic, version, build, _, _, offset, size, _, _, holes, hole_size = struct.unpack_from('<4s10I', data)
    if (magic, version, build) != (b'MAPS', 9, 12340) or not offset or size < 16 or offset + size > len(data):
        raise ValueError(f'Unsupported terrain in {tile.name}')
    row, col = int(u) % 128, int(v) % 128
    if holes:
        if hole_size != 512 or holes + hole_size > len(data):
            raise ValueError('Invalid holes section')
        bits, = struct.unpack_from('<H', data, holes + 2 * (row // 8 * 16 + col // 8))
        if bits & (1 << (row % 8 // 2 * 4 + col % 8 // 2)):
            raise ValueError('Peer above a terrain hole')
    tag, flags, low, high = struct.unpack_from('<4sIff', data, offset)
    if tag != b'MHGT' or flags & 6 == 6:
        raise ValueError('Unknown height encoding')
    if flags & 1:
        return low
    fmt, scale = ('H', 65535) if flags & 2 else ('B', 255) if flags & 4 else ('f', None)
    if size < 16 + 33025 * struct.calcsize(fmt):
        raise ValueError('Incomplete terrain heights')
    vertices = struct.unpack_from('<33025' + fmt, data, offset + 16)
    corner = row * 129 + col
    a, b, c, d = (vertices[corner + i] for i in (0, 129, 1, 130))
    center = vertices[129 * 129 + row * 128 + col]
    du, dv = u % 1, v % 1
    # Barycentric weights of the centre and the two corners on the nearest edge.
    if du + dv > 1:
        a, b, c, du, dv = d, c, b, 1 - du, 1 - dv
    value = a * (1 - du - dv) + (b if du >= dv else c) * abs(du - dv) + center * 2 * min(du, dv)
    return low + value * (high - low) / scale if scale else value


def place_owned_peer(peer, fixture, directory):
    secondary = fixture['secondary']
    guid, account = int(secondary['guid']), int(secondary['accountId'])
    if account == int(fixture['accountId']) or peer.owned_account(secondary) != account:
        raise RuntimeError('Ground placement requires the owned secondary account')
    table = 'idlewow_characters.characters'
    where = f'WHERE guid={guid} AND account={account} AND online=0'
    rows = peer.sql(f'SELECT name,map,position_x+0e0,position_y+0e0,position_z+0e0 FROM {table} {where};')
    if len(rows) != 1 or rows[0][0] != secondary['character']:
        raise RuntimeError('Expected the offline QA peer')
    map_id = int(rows[0][1])
    x, y, old = map(float, rows[0][2:])
    ground = terrain_height(directory, map_id, x, y)
    if not math.isfinite(ground) or abs(ground - old) > 1:
        raise RuntimeError('Expected a nearby outdoor surface')
    z = ground + .02
    match = f'{where} AND map={map_id} AND ABS(position_x-({x}))<.002 AND ABS(position_y-({y}))<.002'
    peer.sql(f'UPDATE {table} SET position_z={z} {match} AND ABS(position_z-({old}))<.002;')
    if peer.sql(f'SELECT guid FROM {table} {match} AND ABS(position_z-({z}))<.002;') != [[str(guid)]]:
        raise RuntimeError('Peer placement did not persist')
    return {'guid': guid, 'x': x, 'y': y, 'originalZ': old, 'terrainZ': ground, 'placedZ': z}


def check_ground_samples(inspections, relogged, directory):
    phases = ('entry', 'start', 'stride', 'stop') if relogged else ('entry',)
    samples = {phase: inspections[phase] for phase in phases if phase in inspections}
    checks = {'completeGroundSamples': len(samples) == len(phases)}
    if not checks['completeGroundSamples']:
        return samples, checks
    entry = samples['entry']
    checks['beforeFirstMovement'] = entry['create'] and entry['flags'] == 0
    checks['bothBootsSampled'] = all(row[side + 'Samples'] >= 3 for side in ('left', 'right') for row in samples.values())
    gaps = ('rootGapCm', 'leftGapCm', 'rightGapCm')
    if not relogged:
        checks['copiedHeightReproducesClipping'] = max(entry[k] for k in gaps) < -9
        return samples, checks
    start, stride, stop = (samples[k] for k in ('start', 'stride', 'stop'))
    checks['walkAndStop'] = (not any(row['create'] for row in (start, stride, stop))
                             and start['flags'] & 1 == stride['flags'] & 1 == 1 and stop['flags'] == 0
                             and abs(start['x'] - entry['x']) < .01 and abs(stop['x'] - entry['x'] - 3) < .01
                             and start['x'] < stride['x'] < stop['x'])
    checks['networkFollowsMap'] = all(abs(terrain_height(directory, 0, row['x'], row['y']) * 100
                                         + 2 - row['networkZCm']) < .8 for row in samples.values())
    checks['standingOnSurface'] = all(-4 < row[k] < 8 for row in (entry, stop) for k in gaps)
    checks['noBuriedSoleInMotion'] = all(row[k] > -5 for row in (start, stride) for k in gaps[1:])
    return samples, checks
