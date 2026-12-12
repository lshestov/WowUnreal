"""Check packet evidence classification independently of the installed game."""

import hashlib
import json
from pathlib import Path
from runpy import run_path
import tempfile
import unittest


SCRIPTS = Path(__file__).resolve().parent
builder = run_path(str(SCRIPTS / "Build-PacketAuditSlice.py"))
report = run_path(str(SCRIPTS / "Report-ClientPackets.py"))
review = run_path(str(SCRIPTS / "Reconcile-PacketCoverage.py"))


class PacketAuditTests(unittest.TestCase):
    def test_partial_ledger_alias_and_invalid_status(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "reviews.json"
            for status in ("partial", "reviewed_partial", "typo"):
                builder["write"](path, {"reviews": [{"name": "example", "status": status}]})
                if status == "typo":
                    with self.assertRaisesRegex(ValueError, "unknown field status"):
                        report["load_reviews"]([path])
                else:
                    self.assertEqual(report["load_reviews"]([path])[0]["status"], "partial")

    def test_relay_does_not_depend_on_the_route_sample(self):
        registration = {"target": "HandleMovementOpcodes", "status": "STATUS_LOGGEDIN"}
        ref = {"name": "CMSG_MOVE_SET_FLY", "server": {"registrations": [registration]}}
        row = dict(report["empty_row"](("world", "rx", 0x346), ref["name"]),
                   reference="opposite_direction", current=None, historical=None)
        applicable = review["server_applicability"]
        self.assertEqual(applicable(row, ref, None), "paired_rx_static_writer_candidate")
        row["historical"] = {"count": 1}
        self.assertEqual(applicable(row, ref, None), "paired_rx_historically_observed")
        row["current"] = {"count": 1}
        self.assertEqual(applicable(row, ref, None), "paired_rx_live")
        self.assertEqual(applicable(dict(row, opcode=0x345), ref, None), "direction_conflict_or_unmapped")
        registration["status"] = "STATUS_NEVER"
        self.assertEqual(applicable(row, ref, None), "direction_conflict_or_unmapped")

    def test_frozen_source_and_library_hashes(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            source, lib = root / "input", root / "test.lib"
            source.write_bytes(b"frozen")
            lib.write_bytes(b"library")
            inputs = {"input": builder["digest"](source).upper()}
            sha = hashlib.sha256(json.dumps(inputs, sort_keys=True).encode()).hexdigest().upper()
            install = dict(sourceRevision="rev", sourceManifestSha256=sha)
            stage = dict(install, releaseReady=True, stagedManifestSha256=sha, differences=[],
                         runtimeSourceCount=1, stagingLibraries={lib.name: builder["digest"](lib).upper()})
            verify = builder["verify_stage"]
            self.assertEqual(verify(stage, install, root), sha)
            with self.assertRaisesRegex(ValueError, "manifests differ"):
                verify(stage, dict(install, sourceManifestSha256="different"), root)
            source.write_bytes(b"changed")
            with self.assertRaisesRegex(ValueError, "Source snapshot"):
                verify(stage, install, root)
            lib.write_bytes(b"changed")
            with self.assertRaisesRegex(ValueError, "Staging library"):
                verify(stage, install, root)

    def test_normalized_staging_receipts(self):
        stage = dict(sourceRevision="rev", releaseReady=True, unexpectedSourceDifferences=[], stagedChanges=[],
                     normalizedSourceManifestSha256="original", normalizedStagedManifestSha256="original")
        install = dict(sourceRevision="rev")
        self.assertEqual(builder["verify_stage"](stage, install, SCRIPTS), "original")
        with self.assertRaisesRegex(ValueError, "runtime source manifest"):
            builder["verify_stage"](dict(stage, normalizedStagedManifestSha256="other"), install, SCRIPTS)

    def test_mapped_packet_checks_are_positive_and_still_exist(self):
        for name, checks in review["GAMEPLAY_CHECKS"].items():
            with self.subTest(scenario=name):
                scenario = builder["read"](SCRIPTS / name)
                positive = {check["name"] for key in ("qaPacketFrames", "qaRelogPacketFrames")
                            for check in scenario.get(key, []) if int(check.get("minCount", 1)) > 0}
                self.assertEqual(checks - positive, set())

    def test_equip_cooldown_and_expected_ride_lengths(self):
        rules = {c["name"]: c for c in builder["read"](SCRIPTS / "PacketShapeContracts.json")["contracts"]}
        for name, size in (("SMSG_ITEM_COOLDOWN", 12), ("SMSG_ON_CANCEL_EXPECTED_RIDE_VEHICLE_AURA", 0)):
            rule = rules[name]
            self.assertEqual(rule["direction"], "rx")
            sample = {"sizes": {str(size): 2, str(size + 1): 1}, "count": 3}
            self.assertEqual(report["check_sizes"](rule, sample)["different_sizes"], {str(size + 1): 1})

    def test_live_unhandled_packets_remain_visible_after_size_check(self):
        row = dict(report["empty_row"](("world", "rx", 0xB0), "SMSG_ITEM_COOLDOWN"),
                   historical=None, current={"count": 1, "first": {"path": "packets.tsv", "line": 2}},
                   shape={"layout": "test"}, shape_current={"frames_checked": 1, "different_sizes": {}},
                   assessment="no_static_path", field_review=None)
        dormant = dict(row, name="SMSG_OTHER", opcode=1, hex="0x0001", current=None, shape_current=None)
        summary = report["summarize"]([row, dormant], {"runs": [{}]}, {"runs": []})
        self.assertEqual(summary["current_field_review_pending"], ["rx SMSG_ITEM_COOLDOWN"])
        evidence = {"rows": [dict(row, implementation_scope="ordinary_active_or_source_candidate",
                                  live_frames=1, client_path="no_regular_path", ordinary_behavior_oracles=[],
                                  native_field_oracles=[])],
                    "ordinary_client_paths": {"no_regular_path": 1}, "ordinary_implemented_fields": {}}
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            for paired in (False, True):
                report["write_html"]([row, dormant], summary, root, root, evidence=evidence if paired else None,
                                     manifest={"phase": 4, "installation_timestamp": "example"})
                html = (root / "packets.html").read_text(encoding="utf-8")
                self.assertEqual('value="unimplemented"' in html, paired)
                self.assertEqual('?q=0x00B0&amp;d=rx' in html, paired)
                self.assertEqual(html.count(" pending"), 1)


if __name__ == "__main__":
    unittest.main()
