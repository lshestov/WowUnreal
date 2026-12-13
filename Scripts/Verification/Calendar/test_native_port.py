"""Dry checks of the local-project adapter. All fixture and SQL calls are mocked."""

from datetime import datetime
from pathlib import Path
from types import SimpleNamespace
import unittest
from unittest.mock import Mock, patch

from calendar_driver import Participant
from run_native_calendar import NativePort, realm_lock


HERE = Path(__file__).resolve().parent
OWNER = Participant(101, 501, "Uiqatest")
GUEST = Participant(102, 502, "Uiqobtest")
TITLE = "QA Calendar 0123456789abcdef"


def adapter():
    primary = SimpleNamespace(peer=Mock(), temporary_tool=Mock(), remove_registered_account=Mock(),
                              stop_owned_client=Mock(), FIXTURE=HERE / "mock-registry.json")
    port = NativePort(primary, None, None, SimpleNamespace(name="calendar-dry"), HERE, HERE, {})
    fixture = {"accountId": OWNER.account_id, "guid": OWNER.guid, "character": OWNER.name, "token": "a" * 32,
               "secondary": {"accountId": GUEST.account_id, "guid": GUEST.guid, "character": GUEST.name, "token": "b" * 32}}
    port.attach(fixture)
    port.realm_id = 1
    return port


class NativePortTest(unittest.TestCase):
    def test_calendar_snapshot_reads_ownership_and_parents_without_mutation(self):
        port = adapter()
        port.event_ids.add(187)
        stamp = int(datetime(2027, 1, 15, 12).timestamp())
        port.peer.sql.return_value = [
            ["event", "187", "501", TITLE.encode().hex(), "fixture".encode().hex(), str(stamp), "4", "0"],
            ["invite", "780", "187", "502", "501", "1", "0"],
            ["mail", "0"],
        ]
        rows = port.read_rows((OWNER, GUEST), TITLE)
        self.assertEqual((rows.events[0].day.isoformat(), rows.invites[0].status), ("2027-01-15", 1))
        query = port.peer.sql.call_args.args[0]
        self.assertIn("START TRANSACTION WITH CONSISTENT SNAPSHOT, READ ONLY", query)
        self.assertIn("e.creator IN (501,502)", query)
        self.assertIn("i.sender IN (501,502) OR i.invitee IN (501,502)", query)
        self.assertIn("messageType=5 AND (receiver IN (501,502) OR sender IN (187))", query)
        self.assertNotIn(TITLE, query)

    def test_retirement_waits_for_realm_count_after_protocol_commandlet(self):
        port = adapter()
        port.peer.owned_account.return_value = None
        token = port.registry["token"]
        wire = []
        original_tool = port.primary.temporary_tool
        original_tool.side_effect = lambda *unused: wire.append("protocol")
        port.primary.remove_registered_account.side_effect = lambda owner, primary, name: (
            port.primary.temporary_tool(owner, primary, "delete", name), wire.append("account")
        )
        port.realm_characters = Mock(side_effect=lambda *unused: wire.append("count") or [["0"]])
        port.settle = lambda check: (check(), check())
        fake_dir = Mock()
        fake_dir.__truediv__ = Mock(return_value=fake_dir)
        with patch.object(port, "user_dir", return_value=fake_dir):
            port.retire(OWNER)
        self.assertEqual(wire, ["protocol", "count", "count", "account"])
        self.assertIs(port.primary.temporary_tool, original_tool)
        self.assertEqual(port.registry["token"], token)
        self.assertEqual(port.registry["password"], "")

    def test_windows_lease_releases_after_exception(self):
        from tempfile import TemporaryDirectory

        with TemporaryDirectory(dir=HERE) as directory:
            path = Path(directory) / "lease.lock"
            with self.assertRaisesRegex(RuntimeError, "test exception"):
                with realm_lock(path):
                    with self.assertRaisesRegex(RuntimeError, "holds the local realm lease"):
                        with realm_lock(path):
                            self.fail("A concurrent run acquired the lease")
                    raise RuntimeError("test exception")
            with realm_lock(path):
                self.assertTrue(path.is_file())


if __name__ == "__main__":
    unittest.main()
