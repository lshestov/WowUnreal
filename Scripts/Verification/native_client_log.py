"""Inspect native verification logs without copying raw log messages into evidence."""
from __future__ import annotations

from pathlib import Path
import re


LOG_RECORD = re.compile(r'^(?:\[[^\]\r\n]*\]\s*){0,2}(Log\w+):\s*(.*)$')
ENSURE_HEADER = re.compile(r'=== (?:Handled )?ensure: ===', re.IGNORECASE)
ENSURE_SOURCE = re.compile(r'\[File:(?:[^\]\r\n]*[\\/])?([\w.-]+)\]\s*\[Line:\s*(\d+)\]')
EVENT_HEADER = re.compile(r'OnEvent error \[frame (-?\d+)\] ([A-Z][A-Z0-9_]{0,127}):')
UPDATE_HEADER = re.compile(r'OnUpdate error \[frame (-?\d+)\]')
LUA_SOURCE = re.compile(r'\[string "[^"\r\n]*[\\/]([\w.-]+\.lua)"\]:(\d+)')
LUA_MISSING_GLOBAL = re.compile(r"attempt to call global '([A-Za-z_]\w*)' \(a nil value\)")


def inspect_client_log(path: Path) -> dict:
    result = {'status': 'unknown', 'ensures': [], 'onEventErrors': [], 'onUpdateErrors': [], 'otherErrors': []}
    event_groups = {}
    error_groups = {}
    saw_record = False
    ensure_header = None

    try:
        with path.open(encoding='utf-8-sig', errors='replace') as log:
            for line_number, line in enumerate(log, 1):
                record = LOG_RECORD.match(line)
                if not record:
                    if line.strip():
                        ensure_header = None
                    continue
                saw_record = True
                category, message = record.groups()
                severity, _, message = message.partition(':')
                message = message.strip()

                if category == 'LogOutputDevice' and severity == 'Error':
                    if ENSURE_HEADER.fullmatch(message):
                        ensure_header = {'logLine': line_number}
                        result['ensures'].append(ensure_header)
                        continue
                    if message.startswith('Ensure condition failed:'):
                        if ensure_header is None:
                            ensure_header = {'logLine': line_number}
                            result['ensures'].append(ensure_header)
                        source = ENSURE_SOURCE.search(message)
                        if source:
                            ensure_header.update(sourceFile=source[1], sourceLine=int(source[2]))
                    elif not message:
                        continue
                ensure_header = None

                if (category == 'LogWowEvent' and severity in ('Error', 'Fatal')
                        and message.startswith('OnEvent error ')):
                    event_header = EVENT_HEADER.match(message)
                    event = event_header[2] if event_header else None
                    group = event_groups.setdefault(event, {'event': event, 'count': 0,
                                                            'firstLogLine': line_number, 'frames': set()})
                    group['count'] += 1
                    if event_header:
                        group['frames'].add(int(event_header[1]))
                    continue

                project_error = severity == 'Error' and (
                    category.startswith('LogWow') or category in ('LogMaterial', 'LogShaderCompilers'))
                # This warning removes the frame's OnUpdate handler after a Lua failure.
                disabled_update = (category == 'LogWowEvent' and severity == 'Warning'
                                   and message.startswith('OnUpdate error [frame '))
                if disabled_update:
                    update = {'logLine': line_number, 'handlerDisabled': 'disabling OnUpdate for this frame' in message}
                    if header := UPDATE_HEADER.match(message):
                        update['frame'] = int(header[1])
                    if source := LUA_SOURCE.search(message):
                        update.update(sourceFile=source[1], sourceLine=int(source[2]))
                    if missing := LUA_MISSING_GLOBAL.search(message):
                        update['missingGlobal'] = missing[1]
                    result['onUpdateErrors'].append(update)
                critical_error = (category in ('LogWindows', 'LogOutputDevice') and severity == 'Error'
                                  and message == '=== Critical error: ===')
                # The frame can still receive a click when its artwork failed to load.
                missing_texture = (category == 'LogWowFrame' and severity == 'Warning'
                                   and message.startswith(('Failed to read UI texture:', 'Failed to parse UI texture:',
                                                           'Failed to create UI texture:')))
                if severity == 'Fatal' or project_error or disabled_update or critical_error or missing_texture:
                    group = error_groups.setdefault((category, severity), {
                        'category': category, 'severity': severity, 'count': 0, 'firstLogLine': line_number,
                    })
                    group['count'] += 1
    except FileNotFoundError:
        result['reason'] = 'missing'
    except OSError:
        result['reason'] = 'unreadable'
    else:
        if saw_record:
            result['status'] = 'errors' if result['ensures'] or event_groups or error_groups else 'clean'
        else:
            result['reason'] = 'no-log-records'

    for group in event_groups.values():
        group['frames'] = sorted(group['frames'])
        result['onEventErrors'].append(group)
    result['otherErrors'] = list(error_groups.values())
    return result
