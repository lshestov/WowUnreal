"""Verify that packet absence has an observed time window."""

from pathlib import Path
import runpy
import tempfile
import unittest


native = runpy.run_path(str(Path(__file__).with_name('Run-NativePacketChecks.py')))


class NativePacketPhases(unittest.TestCase):
    def test_numeric_markers_and_silent_phases(self):
        messages = [
            'LogWowLuaFrame: ScrollingMessageFrame:AddMessage: QA_MOVE quest54-request',
            'LogWowPacketAudit: channel=world direction=tx opcode=0x0056 bytes=4',
            'LogWowPacketAudit: channel=world direction=rx opcode=0x0058 bytes=435',
            '[Lua] QA_MOVE quest54-fixed',
            '[Lua] QA_MOVE submitted',
            'LogWowPacketAudit: channel=world direction=tx opcode=0x0095 bytes=22',
        ]
        with tempfile.TemporaryDirectory() as folder:
            log = Path(folder) / 'client.log'
            log.write_text('\n'.join(messages), encoding='utf-8')
            seen = set()
            timeline = native['extract_timeline'](log, log.with_suffix('.tsv'), 'protocol',
                                                  {0x56, 0x58, 0x95}, observed_phases=seen)
        self.assertEqual(timeline, [('quest54-request', 'tx', 0x56, 4),
                                    ('quest54-request', 'rx', 0x58, 435),
                                    ('submitted', 'tx', 0x95, 22)])
        absent = dict(direction='tx', opcode='0095', minCount=0, maxCount=0)
        expectations = [dict(absent, name=phase, phase=phase)
                        for phase in ('quest54-fixed', 'missing', 'submitted')]
        self.assertEqual(native['frame_checks'](timeline, expectations, observed_phases=seen),
                         {'quest54-fixed': True, 'missing': False, 'submitted': False})


if __name__ == '__main__':
    unittest.main()
