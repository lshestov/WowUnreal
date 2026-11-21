"""Inventory Wrath creature opacity and find visual controls differing only in ID and alpha."""
import argparse
from collections import Counter, defaultdict
import hashlib
import json
from pathlib import Path
import struct


def read_table(path, min_columns):
    data = path.read_bytes()
    if len(data) < 20 or data[:4] != b"WDBC":
        raise ValueError(f"{path} is not a Wrath DBC")
    count, fields, row_size, string_size = struct.unpack_from("<4I", data, 4)
    strings_offset = 20 + count * row_size
    if fields < min_columns or row_size != fields * 4 or len(data) != strings_offset + string_size:
        raise ValueError(f"Unexpected DBC layout in {path}")
    records = list(struct.iter_unpack(f"<{fields}I", memoryview(data)[20:strings_offset]))
    return records, data[strings_offset:], hashlib.sha256(data).hexdigest()


def string_at(strings, offset):
    if offset >= len(strings):
        raise ValueError(f"Invalid DBC string offset {offset}")
    return strings[offset:strings.index(0, offset)].decode("utf-8")


def inventory(directory):
    displays, strings, display_hash = read_table(directory / "CreatureDisplayInfo.dbc", 16)
    models, paths, model_hash = read_table(directory / "CreatureModelData.dbc", 3)
    model_paths = {row[0]: string_at(paths, row[2]) for row in models}
    histogram = Counter()
    appearances = defaultdict(dict)
    for row in displays:
        display, model, alpha = row[0], row[1], row[5]
        if alpha > 255:
            raise ValueError(f"Invalid creature alpha {alpha} for display {display}")
        histogram[alpha] += 1
        # Compare string values even when the offsets in the string block differ.
        key = (*row[1:5], *(string_at(strings, pos) for pos in row[6:10]), *row[10:])
        appearances[key].setdefault(alpha, display)

    controls = []
    zero_controls = []
    matched_groups = 0
    for key, variants in appearances.items():
        if 255 not in variants:
            continue
        common = {"modelId": key[0], "modelPath": model_paths[key[0]], "opaqueDisplay": variants[255]}
        partial = sorted(a for a in variants if 0 < a < 255)
        if partial:
            matched_groups += 1
            controls.extend({**common, "translucentDisplay": variants[a], "translucentAlpha": a} for a in partial)
        if 0 in variants:
            zero_controls.append({**common, "zeroAlphaDisplay": variants[0]})
    controls.sort(key=lambda pair: (pair["modelPath"], pair["opaqueDisplay"], pair["translucentAlpha"]))
    zero_controls.sort(key=lambda pair: (pair["modelPath"], pair["opaqueDisplay"]))
    return {"sha256": {"CreatureDisplayInfo.dbc": display_hash, "CreatureModelData.dbc": model_hash},
            "totalDisplays": len(displays), "opaque": histogram[255], "zeroAlpha": histogram[0],
            "partialAlpha": sum(count for a, count in histogram.items() if 0 < a < 255),
            "groupsWithMatchedControls": matched_groups, "controls": controls, "zeroAlphaControls": zero_controls}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("dbc_directory", type=Path)
    args = parser.parse_args()
    print(json.dumps(inventory(args.dbc_directory), indent=2))
