"""Offline regression cases for the native route log evidence."""

import json
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest

from native_client_log import inspect_client_log


class NativeClientLogTests(unittest.TestCase):
    def setUp(self):
        directory = TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.path = Path(directory.name) / 'client.log'

    def inspect(self, *lines: str) -> dict:
        self.path.write_text('\n'.join(lines) + '\n', encoding='utf-8-sig')
        return inspect_client_log(self.path)

    def test_ensure_headers_count_once_and_record_source(self):
        result = self.inspect(
            '[2026.11.21-17.41.29:405][ 35]LogOutputDevice: Error: === Handled ensure: ===',
            'LogOutputDevice: Error:',
            'LogOutputDevice: Error: Ensure condition failed: Ready [File:D:/local/First.cpp] [Line: 12]',
            'LogOutputDevice: Error: [Callstack] function',
            'LogOutputDevice: Error: Ensure condition failed: Attached [File:Second.cpp] [Line: 42]',
        )
        self.assertEqual(result['status'], 'errors')
        self.assertEqual(result['ensures'], [
            {'logLine': 1, 'sourceFile': 'First.cpp', 'sourceLine': 12},
            {'logLine': 5, 'sourceFile': 'Second.cpp', 'sourceLine': 42},
        ])
        self.assertEqual(result['otherErrors'], [])

    def test_event_errors_group_frames_without_messages(self):
        result = self.inspect(
            'LogWowEvent: Error: OnEvent error [frame 20] CHAT_MSG_WHISPER: raw-private-message',
            'LogWowEvent: Error: OnEvent error [frame 11] CHAT_MSG_WHISPER: raw-private-token',
            'LogWowEvent: Error: OnEvent error [frame 20] CHAT_MSG_WHISPER: another-error',
            'LogWowEvent: Error: OnEvent error [frame 23] QUEST_LOG_UPDATE: arbitrary-error',
        )
        self.assertEqual(result['status'], 'errors')
        self.assertEqual(result['onEventErrors'], [
            {'event': 'CHAT_MSG_WHISPER', 'count': 3, 'firstLogLine': 1, 'frames': [11, 20]},
            {'event': 'QUEST_LOG_UPDATE', 'count': 1, 'firstLogLine': 4, 'frames': [23]},
        ])
        self.assertEqual(result['otherErrors'], [])
        self.assertNotIn('raw-private', json.dumps(result))

    def test_project_and_engine_errors_group_by_category_and_severity(self):
        result = self.inspect(
            'LogWowPacket: Error: raw-private-message',
            'LogWowEvent: Error: OnLoad error [12] Frame: raw-private-message',
            'LogWowPacket: Error: raw-private-token',
            'LogWowPacket: Fatal: raw-private-token',
            'LogCore: Fatal: raw-private-token',
            'LogWindows: Error: === Critical error: ===',
            'LogWindows: Error: Fatal error!',
            'LogWindows: Error: [Callstack] function',
        )
        self.assertEqual(result['status'], 'errors')
        self.assertEqual(result['otherErrors'], [
            {'category': 'LogWowPacket', 'severity': 'Error', 'count': 2, 'firstLogLine': 1},
            {'category': 'LogWowEvent', 'severity': 'Error', 'count': 1, 'firstLogLine': 2},
            {'category': 'LogWowPacket', 'severity': 'Fatal', 'count': 1, 'firstLogLine': 4},
            {'category': 'LogCore', 'severity': 'Fatal', 'count': 1, 'firstLogLine': 5},
            {'category': 'LogWindows', 'severity': 'Error', 'count': 1, 'firstLogLine': 6},
        ])
        self.assertEqual(result['onEventErrors'], [])
        self.assertNotIn('raw-private', json.dumps(result))

    def test_on_update_failure_that_disables_handler_is_blocking(self):
        result = self.inspect(
            'LogWowEvent: Warning: OnUpdate error [frame 1] Frame: [string "Interface\\FrameXML\\PlayerFrame.lua"]:291: '
            "attempt to call global 'UnitVehicleSkin' (a nil value) — disabling OnUpdate for this frame raw-private-token"
        )
        self.assertEqual(result['status'], 'errors')
        self.assertEqual(result['otherErrors'], [
            {'category': 'LogWowEvent', 'severity': 'Warning', 'count': 1, 'firstLogLine': 1},
        ])
        self.assertEqual(result['onUpdateErrors'], [{
            'logLine': 1, 'handlerDisabled': True, 'frame': 1, 'sourceFile': 'PlayerFrame.lua',
            'sourceLine': 291, 'missingGlobal': 'UnitVehicleSkin',
        }])
        self.assertNotIn('raw-private', json.dumps(result))

    def test_invalid_cooked_shaders_invalidate_an_otherwise_passing_route(self):
        result = self.inspect(
            'LogMaterial: Error: Loading a material resource None with an invalid ShaderMap!',
            'LogMaterial: Error: Tried to access an uncooked shader map ID in a cooked application',
            'LogShaderCompilers: Error: Compilation failed',
            'LogTemp: Display: GameplayProbe: PASS')
        self.assertEqual(result['status'], 'errors')
        self.assertEqual([(group['category'], group['count']) for group in result['otherErrors']],
                         [('LogMaterial', 2), ('LogShaderCompilers', 1)])

    def test_invisible_buttons_invalidate_an_otherwise_passing_route(self):
        result = self.inspect(
            'LogWowFrame: Warning: Viewport size not available yet, defaulting to 1920x1080',
            '[2026.12.27-17.59.00:715][774]LogWowFrame: Warning: Failed to read UI texture: private-art.blp',
            'LogWowFrame: Warning: Failed to parse UI texture: private-art.blp',
            'LogWowFrame: Warning: Failed to create UI texture: private-art.blp',
            'LogTemp: GameplayProbe: PASS step=28 reason=',
        )
        self.assertEqual(result['status'], 'errors')
        self.assertEqual(result['otherErrors'], [
            {'category': 'LogWowFrame', 'severity': 'Warning', 'count': 3, 'firstLogLine': 2},
        ])
        self.assertNotIn('private-art', json.dumps(result))

    def test_other_channels_and_callstack_text_do_not_count(self):
        result = self.inspect(
            'LogOutputDevice: Error: [Callstack] FakeEnsure',
            'LogWowChat: Display: OnEvent error [frame 3] CHAT_MSG_SAY: message',
            'LogWowEvent: Warning: OnEvent error [frame 4] CHAT_MSG_SAY: message',
            'LogWowEvent: Warning: OnUpdate memory pressure [frame 1] Frame: retrying',
            'LogTemp: Error: Recoverable engine problem',
        )
        self.assertEqual(result, {'status': 'clean', 'ensures': [], 'onEventErrors': [], 'onUpdateErrors': [], 'otherErrors': []})

    def test_missing_empty_and_unreadable_logs_are_unknown(self):
        self.assertEqual(inspect_client_log(self.path)['reason'], 'missing')
        result = self.inspect('')
        self.assertEqual((result['status'], result['reason']), ('unknown', 'no-log-records'))
        result = inspect_client_log(self.path.parent)
        self.assertEqual((result['status'], result['reason']), ('unknown', 'unreadable'))


if __name__ == '__main__':
    unittest.main()
