"""Exercise the calendar route without importing the live fixture/packet scripts."""

from dataclasses import replace
from datetime import date
import re
import unittest
from unittest.mock import patch

from calendar_driver import Event, Invite, NativeEvidence, Participant, Rows, next_month, run_calendar
from calendar_route import ALL_WRITES, PHASE_WRITES


OWNER = Participant(101, 501, "Uiqatest")
GUEST = Participant(102, 502, "Uiqobtest")
BASELINE = {"calendar_events": (1, "dummy-event"), "calendar_invites": (2, "dummy-invites"),
            "mail": (3, "dummy-mail"), "characters": (7, "dummy-realm")}
FAKE_TITLE_SUFFIX = "0123456789abcdef"


class FixtureDouble:
    def __init__(self):
        self.rows = Rows()
        self.fingerprint_rows = BASELINE.copy()
        self.queue = []
        self.launched = []
        self.retired = []
        self.closed_roles = set()
        self.stages = []
        self.proofs = []
        self.failure = None

    def require_isolation(self):
        if self.failure == "busy-realm":
            raise RuntimeError("Busy realm")

    def prove_owned_offline(self, player):
        self.proofs.append(player)
        if self.failure == "bad-proof" and player == GUEST:
            raise RuntimeError("Guest registration failed")

    def realm_date(self):
        return date(2026, 12, 31)

    def read_rows(self, pair, title):
        assert pair == (OWNER, GUEST)
        assert title == f"QA Calendar {FAKE_TITLE_SUFFIX}"
        return self.rows

    def settle(self, check):
        matches = 0
        for sample in range(10):
            matches = matches + 1 if check() else 0
            if matches == 2:
                return
            if sample and self.queue:
                self.queue.pop(0)()
        raise RuntimeError("Persistence deadline")

    def run(self, phase, player, spec):
        assert spec["character"] == player.name
        assert spec["qaGm"] is False
        assert spec["steps"][0]["op"] == "wait_world"
        assert all(step["op"] in {"wait_world", "wait_floor", "lua", "lua_wait", "click_frame", "capture"}
                   for step in spec["steps"])
        self.launched.append((phase, player, spec))
        if phase == "create":
            event = Event(1001, OWNER.guid, f"QA Calendar {FAKE_TITLE_SUFFIX}", "Disposable calendar check",
                          date(2027, 1, 15), 4, 0)
            creator = Invite(11, event.id, OWNER.guid, OWNER.guid, 1, 2)
            self.queue.append(lambda: setattr(self, "rows", Rows((), (creator,))))
            self.queue.append(lambda: setattr(self, "rows", Rows((event,), (creator,))))
            if self.failure == "lost-create-probe":
                raise RuntimeError("Process died after sending create")
        if phase == "invite":
            event, = self.rows.events
            invite = Invite(12, event.id, GUEST.guid, OWNER.guid, 0, 0)
            if self.failure == "wrong-guest":
                invite = replace(invite, invitee=777)
            self.queue.append(lambda: setattr(self, "rows", replace(self.rows, invites=(*self.rows.invites, invite))))
        if phase == "received":
            if self.failure == "wrong-opcode":
                return NativeEvidence(True, True, True, True, (0x430,))
            self.queue.append(lambda: setattr(self, "rows",
                            replace(self.rows, invites=(self.rows.invites[0], replace(self.rows.invites[1], status=1)))))
        if phase == "remove" and self.failure != "lost-delete":
            self.queue.append(lambda: setattr(self, "rows", replace(self.rows, invites=self.rows.invites[:1])))
            self.queue.append(lambda: setattr(self, "rows", Rows()))
        return NativeEvidence(True, True, True, True, PHASE_WRITES[phase])

    def retire(self, player):
        self.retired.append(player)
        if player == OWNER and self.failure == "retire-owner-fails":
            raise RuntimeError("Owner deletion unavailable")
        # Model the queued hard character delete fence and protocol cleanup.
        while self.queue:
            self.queue.pop(0)()
        if player == OWNER:
            self.rows = Rows()
        self.closed_roles.add(player)

    def fingerprint(self):
        return self.fingerprint_rows

    def closed(self, pair):
        return self.closed_roles == set(pair)

    def journal(self, phase, title, event_id):
        self.stages.append((phase, title, event_id))


class CalendarDriverTest(unittest.TestCase):
    def setUp(self):
        self.port = FixtureDouble()
        mock_title = patch("calendar_driver.secrets.token_hex", return_value=FAKE_TITLE_SUFFIX)
        mock_title.start()
        self.addCleanup(mock_title.stop)

    def execute(self):
        run_calendar(self.port, OWNER, GUEST, BASELINE)

    def test_exact_native_path_and_owned_cleanup_through_new_year(self):
        self.execute()
        self.assertEqual(next_month(date(2026, 12, 31)), date(2027, 1, 15))
        self.assertEqual([(phase, player) for phase, player, _ in self.port.launched],
                         [("create", OWNER), ("invite", OWNER), ("received", GUEST),
                          ("remove", OWNER), ("absent", GUEST)])
        self.assertEqual(self.port.retired, [OWNER, GUEST])
        self.assertEqual(self.port.rows, Rows())
        self.assertEqual(self.port.stages[-1][0], "closed")
        self.assertEqual([r[2] for r in self.port.stages], [None, None, 1001, 1001, 1001, 1001, 1001, 1001])
        for phase, _, spec in self.port.launched:
            tx = tuple(int(row["opcode"], 16) for row in spec["qaPacketFrames"]
                       if row["direction"] == "tx" and int(row["opcode"], 16) in ALL_WRITES)
            self.assertEqual(tx, PHASE_WRITES[phase])
            self.assertTrue(any(step["op"] == "capture" for step in spec["steps"]))
            lua = "\n".join(step.get("code", "") for step in spec["steps"])
            self.assertIsNone(re.search(r"Calendar(?:AddEvent|EventInvite|ContextEventRemove|EventRemoveInvite)\s*\(", lua))
        removal = self.port.launched[3][2]["steps"]
        revoke = next(i for i, step in enumerate(removal) if "QAMenu(REMOVE," in step.get("code", ""))
        confirmed_absence = next(i for i, step in enumerate(removal) if "and not QAGuestIndex()" in step.get("condition", ""))
        delete = next(i for i, step in enumerate(removal) if "QAMenu(CALENDAR_DELETE_EVENT," in step.get("code", ""))
        self.assertLess(revoke, confirmed_absence)
        self.assertLess(confirmed_absence, delete)

    def test_proof_or_realm_failure_refuses_to_launch(self):
        for failure, error in (("bad-proof", "registration"), ("busy-realm", "Busy realm")):
            with self.subTest(failure=failure), self.assertRaisesRegex(RuntimeError, error):
                self.port.failure = failure
                self.execute()
        self.assertEqual(self.port.launched, [])
        self.assertEqual(self.port.retired, [])

    def test_owner_protocol_delete_cascades_a_still_pending_guest(self):
        run_calendar(self.port, OWNER, GUEST, BASELINE, recovery_only=True)
        self.assertEqual([r[0] for r in self.port.launched], ["create", "invite"])
        self.assertEqual([r[0] for r in self.port.stages][-3:], ["recover-with-invite", "cleanup", "closed"])
        self.assertEqual(self.port.retired, [OWNER, GUEST])
        self.assertEqual(self.port.rows, Rows())

    def test_partial_write_after_client_crash_is_reaped_without_false_pass(self):
        self.port.failure = "lost-create-probe"
        with self.assertRaisesRegex(RuntimeError, "Process died"):
            self.execute()
        self.assertEqual(self.port.retired, [OWNER, GUEST])
        self.assertEqual(self.port.rows, Rows())
        self.assertEqual(self.port.stages[-1][0], "closed")

    def test_foreign_invite_stops_mutations_and_preserves_recovery_state(self):
        self.port.failure = "wrong-guest"
        with self.assertRaisesRegex(RuntimeError, "Unexpected calendar invitation scope"):
            self.execute()
        self.assertEqual([r[0] for r in self.port.launched], ["create", "invite"])
        self.assertEqual(self.port.retired, [])

    def test_unexpected_packet_fails_even_when_native_probe_claims_pass(self):
        self.port.failure = "wrong-opcode"
        with self.assertRaisesRegex(RuntimeError, "Unexpected native calendar evidence"):
            self.execute()
        self.assertEqual(self.port.retired, [OWNER, GUEST])

    def test_timing_out_ordinary_deletion_still_invokes_fallback(self):
        self.port.failure = "lost-delete"
        with self.assertRaisesRegex(RuntimeError, "Persistence deadline"):
            self.execute()
        self.assertEqual(self.port.retired, [OWNER, GUEST])
        self.assertEqual(self.port.rows, Rows())
        self.assertEqual(self.port.stages[-1][0], "closed")

    def test_cleanup_error_on_first_account_does_not_skip_second(self):
        self.port.failure = "retire-owner-fails"
        with self.assertRaisesRegex(RuntimeError, "cleanup incomplete"):
            self.execute()
        self.assertEqual(self.port.retired, [OWNER, GUEST])
        self.assertEqual(self.port.stages[-1][0], "cleanup")

    def test_changed_preexisting_fingerprint_rejects_all_other_success(self):
        self.port.fingerprint_rows["mail"] = (3, "different")
        with self.assertRaisesRegex(RuntimeError, "Persistence deadline"):
            self.execute()
        self.assertEqual(self.port.stages[-1][0], "cleanup")


if __name__ == "__main__":
    unittest.main()
