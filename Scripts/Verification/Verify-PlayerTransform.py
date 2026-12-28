"""Check native, transformed and restored render snapshots for Snowman or Manabonked."""

import argparse
import json
from math import dist, isfinite
from pathlib import Path
import re
import struct


FORMS = {
    'snowman': re.compile(r'(?:^|[\\/])snowman01\.blp(?:_\d+)?$', re.I),
    'sheep': re.compile(r'(?:^|[\\/])sheep(?:black)?\.blp(?:_\d+)?$', re.I),
}
MISSING = ('whitesquaretexture', 'defaulttexture')


def normalized_base_texture(name):
    # Native clothing overlays build a fresh transient atlas on restoration.
    if re.fullmatch(r'texture2d(?:_\d+)?', name, re.I):
        return 'composited-equipment-atlas'
    return name.casefold()


def material_signature(player):
    # Rebuilding an equipment component assigns a fresh UObject instance suffix.
    # Preserve the display ID in Equip_<display> and the exact slot and BLP.
    def mesh_key(value):
        return re.sub(r'^(Equip_\d+)_\d+$', r'\1', value)
    return sorted((mesh_key(slot['mesh']), slot['slot'], normalized_base_texture(slot.get('baseTexture', '')))
                  for slot in player['materials'])


def verify(probe, form):
    if probe.get('passed') is not True:
        raise ValueError('The route did not finish its Lua/gear assertions')
    scenes = []
    for label in ('morph-native', f'morph-{form}', 'morph-restored'):
        phase = probe['ui']['unit-lighting:' + label]
        players = [actor for actor in phase['actors'] if actor.get('localPlayer') is True]
        if len(players) != 1 or not players[0].get('recentlyRendered'):
            raise ValueError(f'{label} requires one rendered local player')
        player = players[0]
        if not isinstance(player.get('instance'), int):
            raise ValueError(f'{label} has no pawn instance')
        position = player['serverPosition']
        if len(position) != 3 or not all(isfinite(v) for v in position):
            raise ValueError(f'{label} has no valid server position')
        scenes.append((player, material_signature(player)))

    (native, before), (transformed, current), (restored, after) = scenes
    if len({p['instance'] for p in (native, transformed, restored)}) != 1:
        raise ValueError('The morph route replaced the local pawn')
    if any(dist(p['serverPosition'], native['serverPosition']) > .75 for p in (transformed, restored)):
        raise ValueError('The local pawn moved away from the test position')
    if not any(FORMS[form].search(tex) for _, _, tex in current):
        raise ValueError(f'The transformed player does not use the expected {form} texture')
    if any(FORMS[form].search(tex) for _, _, tex in before + after):
        raise ValueError('The transformed skin leaked into the native display')
    if not any(tex and not any(missing in tex for missing in MISSING) for _, _, tex in before):
        raise ValueError('The native appearance has no usable texture')
    if before != after:
        raise ValueError('Native material slots or textures differ after restoration')
    return {'pawnRetained': True, 'verifiedForm': form, 'nativeMaterialSlotsRestored': len(after)}


def verify_captures(directory, form):
    names = ('01-native-gear.png', f'02-genderless-{form}.png', '03-native-gear-restored.png')
    frames = [(directory / name).read_bytes() for name in names]
    for name, frame in zip(names, frames):
        if (len(frame) < 33 or not frame.startswith(b'\x89PNG\r\n\x1a\n')
                or frame[12:16] != b'IHDR' or struct.unpack_from('>2I', frame, 16) != (1280, 900)):
            raise ValueError(f'{name} is missing the 1280x900 PNG header')
    if frames[1] in (frames[0], frames[2]):
        raise ValueError('The transformed capture repeats a native PNG')
    return len(frames)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--form', choices=FORMS, required=True)
    parser.add_argument('--probe', required=True, type=Path, help='probe.json emitted during the selected transform')
    parser.add_argument('--captures', type=Path, help='directory containing the three public PNGs')
    args = parser.parse_args()
    try:
        result = verify(json.loads(args.probe.read_text(encoding='utf-8-sig')), args.form)
        if args.captures:
            result['pngCaptures'] = verify_captures(args.captures, args.form)
    except (OSError, KeyError, TypeError, ValueError) as error:
        parser.exit(1, f'Morph verification failed: {error}\n')
    print(json.dumps(result, indent=2))


if __name__ == '__main__':
    main()
