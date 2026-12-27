"""Inspect Lua 5.1 SELF instructions and global references in a stock UI tree.
Never executes the source files. A referenced name does not prove a widget type,
a reachable path or a missing implementation. Confirm candidates in the client.
"""
import argparse
from collections import defaultdict
from io import BytesIO
import json
from pathlib import Path
import re
import struct
import subprocess
from tempfile import TemporaryDirectory
from xml.etree import ElementTree as ET


COMPILER = """
local source = assert(io.open(arg[1], "rb"))
local output = assert(io.open(arg[2], "wb"))
local index = 0
while true do
    local size = source:read("*l")
    if not size then break end
    index = index + 1
    local code = assert(source:read(tonumber(size)))
    local fn,err = loadstring(code, "=source"..index)
    if not fn then error(err) end
    local binary = string.dump(fn)
    output:write(#binary, "\\n", binary)
end
source:close()
output:close()
"""


def sources(root):
    for path in sorted(root.rglob('*')):
        ext = path.suffix.lower()
        if ext not in ('.xml', '.lua'):
            continue
        label = path.relative_to(root).as_posix()
        text = path.read_text(encoding='utf-8-sig')
        if ext == '.lua':
            yield label, text
            continue
        tree = ET.fromstring(text)
        for i, element in enumerate(tree.iter()):
            tag = element.tag.rsplit('}', 1)[-1]
            if (tag.startswith('On') or tag in ('Script', 'PreClick', 'PostClick')) and (element.text or '').strip():
                yield f'{label}#{tag}[{i}]', element.text


def compile_all(lua, batch):
    with TemporaryDirectory() as tmp:
        base = Path(tmp)
        loader, src, dest = (base / name for name in ['load.lua', 'sources', 'chunks'])
        loader.write_text(COMPILER, encoding='ascii')
        with src.open('wb') as stream:
            for label, code in batch:
                raw = code.encode('utf-8')
                if raw.startswith(b'\x1b'):
                    raise ValueError(f'Binary chunk in {label}')
                stream.write(f'{len(raw)}\n'.encode() + raw)
        result = subprocess.run([lua, loader, src, dest], capture_output=True, text=True)
        if result.returncode:
            match = re.search(r'source(\d+)', result.stderr)
            path = batch[int(match[1]) - 1][0] if match else 'compiler'
            raise ValueError(f'{path}: {result.stderr}')
        with dest.open('rb') as stream:
            for label, _ in batch:
                yield label, stream.read(int(stream.readline()))


def scan(binary):
    f = BytesIO(binary)
    if f.read(8) != b'\x1bLua\x51\x00\x01\x04':
        raise ValueError('Expected little-endian Lua 5.1 with 32-bit ints')
    size_width, opcode_width, number_width, _ = f.read(4)
    if size_width not in (4, 8) or opcode_width != 4:
        raise ValueError('Unsupported bytecode layout')

    def word(width=4):
        return int.from_bytes(f.read(width), 'little')

    def string():
        return f.read(word(size_width))[:-1].decode('utf-8', 'replace')

    def function():
        string()
        f.read(12)
        code = [word() for _ in range(word())]
        constants = []
        for _ in range(word()):
            tag = word(1)
            if tag == 4:
                constants.append(string())
            else:
                f.read({0: 0, 1: 1, 3: number_width}[tag])
                constants.append(None)
        for _ in range(word()):
            yield from function()
        lines = [word() for _ in range(word())]
        for _ in range(word()):
            string()
            f.read(8)
        for _ in range(word()):
            string()
        registers = {}
        for line, instruction in zip(lines, code):
            op = instruction & 63
            reg = (instruction >> 6) & 255
            # A CALL in the same basic block as its GETGLOBAL and with the
            # same base register identifies common direct function calls.
            if op in (28, 29):
                if reg in registers:
                    yield 'directCall', registers[reg], line
                registers = {k: v for k, v in registers.items() if k < reg}
            elif op == 5:
                registers[reg] = constants[instruction >> 14]
            elif 22 <= op <= 27 or 30 <= op <= 33:
                registers.clear()
            elif op not in (7, 8, 9, 34, 35):
                registers.pop(reg, None)
                if op == 11:
                    registers.pop(reg + 1, None)
            if op in (5, 7):  # GETGLOBAL, SETGLOBAL
                yield ('globalRead' if op == 5 else 'globalWrite'), constants[instruction >> 14], line
            if op == 11 and instruction & (1 << 22):  # SELF with constant name
                yield 'method', constants[(instruction >> 14) & 255], line

    yield from function()
    if f.read(1):
        raise ValueError('Unexpected trailing data')



def runtime_probe(calls):
    # Avoid indexing _G via the missing-global fallback. Only sample types.
    globals_ = sorted(calls['directCall'].keys() - calls['globalWrite'].keys())
    methods = sorted(calls['method'])
    steps = [dict(op='lua_wait', condition="PlayerFrame and UnitLevel('player')==42 and ChatFrame1", timeout=30)]
    def code(text):
        steps.append(dict(op='lua', code=text))

    code("AuditWidgets={Frame=CreateFrame('Frame'),Tooltip=GameTooltip,Chat=ChatFrame1,Button=CreateFrame('Button')}; "
         "AuditWidgets.Texture=AuditWidgets.Button:CreateTexture(); AuditWidgets.Font=AuditWidgets.Button:CreateFontString()")

    def probe(key, names, lookup):
        for i in range(0, len(names), 70):
            batch = names[i:i + 70]
            if not all(re.fullmatch('[a-zA-Z0-9_]+', name) for name in batch):
                raise ValueError(f'Unexpected non-identifier in {batch}')
            values = ','.join(json.dumps(name) for name in batch)
            code("local t={} for _,key in ipairs({" + values + "}) do t[#t+1]=type(" + lookup +
                 "):sub(1,1) end print('UIMAP " + key + " " + str(i) + " '..table.concat(t))")

    probe("raw", globals_, "rawget(_G,key)")
    for widget in ("Frame", "Tooltip", "Chat", "Button", "Texture", "Font"):
        probe(widget, methods, "AuditWidgets." + widget + "[key]")
    code("AuditWidgets=nil")
    steps.append(dict(op='capture', name='audit-hud'))
    return dict(character='', steps=steps), dict(raw=globals_, method=methods)


def check_log(log, keys):
    seen = defaultdict(dict)
    text = log.read_text(encoding='utf-8-sig', errors='replace')
    for kind, index, codes in re.findall(r'(?:\[Lua\]|ScrollingMessageFrame:AddMessage:) UIMAP (\w+) (\d+) ([a-z]+)', text):
        names = keys['raw' if kind == 'raw' else 'method']
        for name, code in zip(names[int(index):], codes):
            if name in seen[kind]:
                raise ValueError(f'Duplicate {kind}.{name} in log')
            seen[kind][name] = code
    expected = {'Frame', 'Tooltip', 'Chat', 'Button', 'Texture', 'Font', 'raw'}
    if set(seen) != expected:
        raise ValueError(f'Incomplete runtime sample. Found {sorted(seen)}')
    for kind, values in seen.items():
        if len(values) != len(keys['raw' if kind == 'raw' else 'method']):
            raise ValueError(f'Incomplete results for {kind}')
    return {k: sorted(name for name, code in values.items() if code != 'f') for k, values in seen.items()}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('interface', type=Path)
    parser.add_argument('lua51', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('--probe', type=Path, help='Write a matching Invoke-OfflineHudCapture scenario')
    parser.add_argument('--log', type=Path, help='Read the client.log from that same scenario')
    args = parser.parse_args()
    batch = list(sources(args.interface))
    if not batch:
        parser.error('No UI sources')
    sample = ('control', 'function T(o) o:Show() return GlobalValue(1) end')
    chunks = compile_all(args.lua51.resolve(), [sample] + batch)
    assert set(scan(next(chunks)[1])) == {('method', 'Show', 1), ('globalRead', 'GlobalValue', 1),
                                          ('globalWrite', 'T', 1), ('directCall', 'GlobalValue', 1)}
    calls = defaultdict(lambda: defaultdict(list))
    for label, bytecode in chunks:
        for kind, name, line in scan(bytecode):
            calls[kind][name].append(f'{label}:{line}')
    counts = {k: {'names': len(v), 'sites': sum(map(len, v.values()))} for k, v in calls.items()}
    report = dict(sources=len(batch), counts=counts, sites=calls)
    if args.probe or args.log:
        spec, keys = runtime_probe(calls)
        report['sampled'] = keys
        if args.probe:
            args.probe.write_text(json.dumps(spec, indent=2), encoding='utf-8')
        if args.log:
            report['nonFunctions'] = check_log(args.log, keys)
    args.output.write_text(json.dumps(report, sort_keys=True, indent=2), encoding='utf-8')
    print(len(batch), counts)


if __name__ == '__main__':
    main()
