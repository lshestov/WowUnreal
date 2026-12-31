"""Run the isolated calendar route using the installed WowUnreal and QA fixture driver."""

import argparse
import base64
from collections.abc import Callable
from configparser import ConfigParser, Error as ConfigError
from contextlib import contextmanager
from datetime import datetime
import hashlib
import importlib.util
import json
from pathlib import Path
import re
import shutil
import subprocess
import sys
import time
import traceback

from calendar_driver import Event, Invite, NativeEvidence, Participant, Rows, require, retire_pair, run_calendar
from calendar_route import ALL_WRITES


SPECS = Path(__file__).resolve().parent.parent
ROOT = SPECS.parents[3]
WORLD_CONFIG = ROOT / "runtime/server/configs/worldserver.conf"


def load(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def identities(fixture):
    return tuple(Participant(data["accountId"], data["guid"], data["character"])
                 for data in (fixture, fixture["secondary"]))


@contextmanager
def realm_lock(path):
    import msvcrt

    with path.open("a+b") as lock:
        lock.seek(0)
        try:
            msvcrt.locking(lock.fileno(), msvcrt.LK_NBLCK, 1)
        except OSError as error:
            raise RuntimeError("Another calendar coordinator holds the local realm lease") from error
        try:
            yield
        finally:
            lock.seek(0)
            msvcrt.locking(lock.fileno(), msvcrt.LK_UNLCK, 1)


class NativePort:
    def __init__(self, primary, native, inspect_log, args, public, private, receipt):
        self.primary = primary
        self.peer = primary.peer
        self.native = native
        self.inspect_log = inspect_log
        self.args = args
        self.public = public
        self.private = private
        self.receipt = receipt
        self.registry = None
        self.players = ()
        self.sessions = []
        self.event_ids = set()
        self.realm_id = None
        self.stage = None
        self.guest_credentials_created = False
        self.provisioning_cleaned = False
        self.recovery_path = private / "calendar-recovery.json"

    def require_isolation(self):
        mysql_config = ConfigParser(interpolation=None)
        try:
            with self.peer.CNF.open(encoding="utf-8-sig") as source:
                mysql_config.read_file(source)
        except (ConfigError, OSError, UnicodeError):
            raise RuntimeError("Could not validate the project's local MySQL profile") from None
        require(mysql_config.has_section("client"), "Expected the project loopback MySQL client profile")
        mysql = dict(mysql_config["client"])
        if mysql_config.has_section("mysql"):
            mysql.update(mysql_config["mysql"])
        require((mysql.get("host"), mysql.get("port"), mysql.get("protocol", "").upper()) ==
                ("127.0.0.1", "3307", "TCP"), "Expected the project loopback MySQL config")
        settings = {}
        for line in WORLD_CONFIG.read_text(encoding="utf-8-sig").splitlines():
            match = re.fullmatch(r'\s*((?:Character|Login)Database\.WorkerThreads|CharDelete\.Method)\s*=\s*(\d+)\s*(?:#.*)?', line)
            if match:
                require(match[1] not in settings, "Ambiguous realm cleanup settings")
                settings[match[1]] = int(match[2])
        require(settings == {"CharacterDatabase.WorkerThreads": 1, "LoginDatabase.WorkerThreads": 1, "CharDelete.Method": 0},
                "Calendar requires the local realm's serial database workers and hard character deletion")
        realm = self.peer.sql("SELECT id,address,port FROM idlewow_auth.realmlist ORDER BY id;")
        require(len(realm) == 1 and realm[0][1:] == ["127.0.0.1", "8085"], "Expected the single local QA realm")
        self.realm_id = int(realm[0][0])
        require(self.peer.sql("SELECT COUNT(*) FROM idlewow_characters.characters WHERE online<>0;") == [["0"]],
                "Calendar QA requires an empty realm")

    def attach(self, fixture):
        self.registry = fixture
        self.players = identities(fixture)

    def persist(self):
        if self.stage is not None:
            self.peer.write_json(self.recovery_path, self.registry)
        self.peer.write_json(self.primary.FIXTURE, self.registry)

    def fixture_for(self, player):
        require(player in self.players, "Unexpected calendar participant")
        return self.registry if player == self.players[0] else self.registry["secondary"]

    def prove_owned_offline(self, player):
        fixture = self.fixture_for(player)
        require(self.peer.owned_account(fixture) == player.account_id, "Calendar registration proof failed")
        roster = self.peer.sql(f"SELECT guid,name,online,race FROM idlewow_characters.characters WHERE account={player.account_id};")
        require(roster == [[str(player.guid), player.name, "0", "1"]], "Expected the exact offline Human QA character")
        self.settle(lambda: self.realm_characters(player) == [["1"]])

    def realm_characters(self, player):
        return self.peer.sql(f"SELECT numchars FROM idlewow_auth.realmcharacters "
                             f"WHERE acctid={player.account_id} AND realmid={self.realm_id};")

    def realm_date(self):
        # The repository runs worldserver and the verification client on this host.
        return datetime.now().date()

    def read_rows(self, pair, title):
        require(pair == self.players and re.fullmatch(r"QA Calendar [a-f0-9]{16}", title), "Invalid calendar query scope")
        members = ",".join(str(player.guid) for player in self.players)
        title_hex = title.encode("ascii").hex()
        event_scope = f"e.creator IN ({members}) OR BINARY e.title=UNHEX('{title_hex}')"
        invite_scope = f"i.sender IN ({members}) OR i.invitee IN ({members})"
        mail_event_ids = ",".join(map(str, sorted(self.event_ids))) or "0"
        rows = self.peer.sql(
            "START TRANSACTION WITH CONSISTENT SNAPSHOT, READ ONLY; "
            "SELECT 'event',e.id,e.creator,HEX(e.title),HEX(e.description),e.eventtime,e.type,e.flags "
            f"FROM idlewow_characters.calendar_events e WHERE {event_scope} OR EXISTS "
            f"(SELECT 1 FROM idlewow_characters.calendar_invites i WHERE i.event=e.id AND ({invite_scope})) ORDER BY e.id; "
            "SELECT 'invite',i.id,i.event,i.invitee,i.sender,i.status,i.rank "
            f"FROM idlewow_characters.calendar_invites i WHERE {invite_scope} OR EXISTS "
            f"(SELECT 1 FROM idlewow_characters.calendar_events e WHERE e.id=i.event AND ({event_scope})) ORDER BY i.id; "
            "SELECT 'mail',COUNT(*) FROM idlewow_characters.mail "
            f"WHERE messageType=5 AND (receiver IN ({members}) OR sender IN ({mail_event_ids})); COMMIT;"
        )
        events = tuple(Event(int(row[1]), int(row[2]), bytes.fromhex(row[3]).decode(),
                             bytes.fromhex(row[4]).decode(), datetime.fromtimestamp(int(row[5])).date(),
                             int(row[6]), int(row[7])) for row in rows if row[0] == "event")
        invites = tuple(Invite(*map(int, row[1:])) for row in rows if row[0] == "invite")
        mail, = [int(row[1]) for row in rows if row[0] == "mail"]
        return Rows(events, invites, mail)

    def settle(self, check: Callable[[], bool]):
        deadline = time.monotonic() + 40
        matches = 0
        while time.monotonic() < deadline:
            matches = matches + 1 if check() else 0
            if matches == 2:
                return
            time.sleep(0.5)
        raise RuntimeError("Calendar persistence deadline expired")

    def user_dir(self, player):
        fixture = self.fixture_for(player)
        require(re.fullmatch(r"[a-f0-9]{32}", fixture["token"]), "Unexpected calendar fixture token")
        private_root = (ROOT / "runtime/private").resolve()
        directory = private_root / ("wowunreal-ui-primary-" + fixture["token"])
        require(directory.resolve() == directory and (directory / "Saved").resolve() == directory / "Saved",
                "Unexpected redirect in the owned UserDir")
        if player == self.players[0]:
            require(directory.resolve() == Path(fixture["userDir"]).resolve(), "Unexpected primary UserDir")
        return directory

    def write_guest_credentials(self, player):
        directory = self.user_dir(player)
        require(not directory.exists(), "A guest credential directory already exists")
        saved = directory / "Saved"
        saved.mkdir(parents=True, exist_ok=False)
        self.guest_credentials_created = True
        fixture = self.fixture_for(player)
        password = fixture["password"].encode("ascii")
        encoded = base64.b64encode(bytes(value ^ 0xA5 ^ (index & 255) for index, value in enumerate(password))).decode()
        account = fixture["account"]
        self.peer.write_json(saved / "WowCredentials.json",
                             [{"alias": account, "username": account, "server": "127.0.0.1",
                               "port": 3724, "default": True, "pw": encoded}])

    def run(self, phase, player, spec):
        self.require_isolation()
        require(self.native.digest(self.native.EXE) == self.receipt["installedRuntimeSha256"].lower(),
                "The installed executable changed")
        launch = self.private / phase
        launch.mkdir()
        output = launch / "captures"
        spec_path = launch / "route.json"
        client_log = launch / "client.log"
        self.peer.write_json(spec_path, {**spec, "output": str(output), "qaLogoutOnFailure": True,
                                       "steps": [*spec["steps"], *self.native.LOGOUT_STEPS]})
        directory = self.user_dir(player)
        require((directory / "Saved/WowCredentials.json").is_file(), "Missing owned client credentials")
        launch_args = [str(self.native.EXE), f"-wowdata={self.peer.read_json(ROOT / 'runtime/client-wowunreal/idle-wow.json')['DataPath']}",
                       f"-UserDir={directory}", f"-abslog={client_log}", f"-character={player.name}",
                       f"-gameplayprobe={spec_path}", "-autologin", "-autologintimeout=120", "-windowed",
                       "-nosplash", "-WowPacketAudit", "-resx=1280", "-resy=900"]
        startup = subprocess.STARTUPINFO()
        startup.dwFlags |= subprocess.STARTF_USESHOWWINDOW
        startup.wShowWindow = subprocess.SW_HIDE
        fixture = self.fixture_for(player)
        fixture["userDir"] = str(directory)
        fixture["manifest"] = str(launch / "process.json")
        with subprocess.Popen(launch_args, cwd=self.native.EXE.parents[3], startupinfo=startup,
                              stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL) as process:
            try:
                self.peer.write_json(Path(fixture["manifest"]), {"pid": process.pid, "steps": str(spec_path), "output": str(output)})
                self.persist()
                exit_code = process.wait(timeout=320)
            finally:
                if process.poll() is None:
                    process.kill()
                    process.wait(timeout=10)
        self.peer.wait_offline(player.guid, player.account_id)
        report = self.peer.read_json(output / "probe.json")
        passed = bool(exit_code == 0 and report and report.get("passed") and len(report["steps"]) == len(spec["steps"]) + 2)
        log_check = self.inspect_log(client_log)
        public = self.public / phase
        public.mkdir()
        packets, malformed = self.native.extract_packets(client_log, public / "packets.tsv")
        expectations = spec["qaPacketFrames"]
        observed_phases = set()
        timeline = self.native.extract_timeline(client_log, public / "timeline.tsv", "protocol",
                        ALL_WRITES | {int(row["opcode"], 16) for row in expectations} | {0x43D, 0x4B, 0x4D},
                        observed_phases=observed_phases)
        checks = self.native.frame_checks(timeline, expectations, observed_phases=observed_phases)
        checks["noCalendarCommandError"] = not any(direction == "rx" and opcode == 0x43D for _, direction, opcode, _ in timeline)
        ordinary_logout = {("tx", 0x4B), ("rx", 0x4D)} <= {(direction, opcode) for _, direction, opcode, _ in timeline}
        writes = tuple(opcode for _, direction, opcode, _ in timeline if direction == "tx" and opcode in ALL_WRITES)
        summary = {"nativeProcessExit": exit_code, "nativeRoutePassed": passed, "nativeClientLog": log_check,
                   "metadataRows": sum(row["count"] for row in packets), "rejectedMetadataRows": malformed,
                   "packets": packets, "checks": checks, "ordinaryLogout": ordinary_logout}
        if passed and not malformed:
            for screenshot in output.glob("*.png"):
                shutil.copyfile(screenshot, public / screenshot.name)
        self.sessions.append((phase, summary))
        return NativeEvidence(passed, log_check["status"] == "clean", ordinary_logout, not malformed and all(checks.values()), writes)

    def retire(self, player):
        fixture = self.fixture_for(player)
        if fixture.get("manifest"):
            self.primary.stop_owned_client(fixture)
        # Keep the parent registration open until both owned participants are gone.
        original_tool = self.primary.temporary_tool

        def fenced_tool(owned, primary, mode, name):
            original_tool(owned, primary, mode, name)
            if mode == "delete":
                # This row was 1 before gameplay. The realm callback enqueues this
                # zero only after the char worker processed the delete and calendar work.
                self.settle(lambda: self.realm_characters(player) == [["0"]])

        self.primary.temporary_tool = fenced_tool
        try:
            role = "owner" if player == self.players[0] else "guest"
            self.primary.remove_registered_account(fixture, self.registry, self.args.name + "-" + role)
        finally:
            self.primary.temporary_tool = original_tool
        require(self.peer.owned_account(fixture) is None, "A disposable registration remains after cleanup")
        (self.user_dir(player) / "Saved/WowCredentials.json").unlink(missing_ok=True)
        fixture["password"] = ""
        if player == self.players[1]:
            fixture.update(closed=True, restored=True)
            current = self.peer.read_json(self.peer.FIXTURE)
            require(current and current.get("token") == fixture["token"], "Guest registry changed during cleanup")
            self.peer.write_json(self.peer.FIXTURE, fixture)
            Path(str(self.peer.FIXTURE) + ".ready.json").unlink(missing_ok=True)
        self.persist()

    def fingerprint(self):
        tables = {}
        for query in (*self.native.STATE_QUERIES,
                      "SELECT id,creator,HEX(title),HEX(description),type,dungeon,eventtime,flags,time2 "
                      "FROM idlewow_characters.calendar_events ORDER BY id;",
                      "SELECT id,event,invitee,sender,status,statustime,`rank`,HEX(text) "
                      "FROM idlewow_characters.calendar_invites ORDER BY id;",
                      "SELECT realmid,acctid,numchars FROM idlewow_auth.realmcharacters ORDER BY realmid,acctid;"):
            table = query.split(" FROM ", 1)[1].split()[0]
            rows = self.peer.sql(query)
            tables[table] = len(rows), hashlib.sha256(json.dumps(rows, ensure_ascii=False).encode()).hexdigest()
        return tables

    def closed(self, pair):
        require(pair == self.players, "Unexpected calendar recovery pair")
        for player in pair:
            if self.peer.owned_account(self.fixture_for(player)) is not None:
                return False
            if (self.user_dir(player) / "Saved/WowCredentials.json").exists():
                return False
            if self.peer.sql(f"SELECT guid FROM idlewow_characters.characters "
                             f"WHERE account={player.account_id} OR guid={player.guid};"):
                return False
            if self.realm_characters(player):
                # The two server callbacks may write a late zero after the
                # account transaction. The old ID must still be unregistered.
                self.peer.sql("DELETE rc FROM idlewow_auth.realmcharacters rc "
                              "LEFT JOIN idlewow_auth.account a ON a.id=rc.acctid "
                              f"WHERE rc.acctid={player.account_id} AND rc.realmid={self.realm_id} "
                              "AND rc.numchars=0 AND a.id IS NULL;")
                return False
        return self.peer.sql("SELECT COUNT(*) FROM idlewow_characters.characters WHERE online<>0;") == [["0"]]

    def journal(self, phase, title, event_id):
        self.stage = phase
        if event_id is not None:
            self.event_ids.add(event_id)
        self.registry["calendar"] = {"name": self.args.name, "stage": phase, "title": title, "eventId": event_id}
        if phase == "closed":
            self.registry.update(closed=True, restored=True)
        self.persist()

    def cleanup_before_calendar(self, fixture, name, original_cleanup):
        # Provisioning failures can use the original fixture guard. Once a
        # calendar stage is recorded, never bypass its scope proof on recovery.
        if self.stage is None:
            original_cleanup(fixture, name)
            if self.guest_credentials_created:
                (self.user_dir(self.players[1]) / "Saved/WowCredentials.json").unlink(missing_ok=True)
            self.provisioning_cleaned = bool(fixture.get("closed") and fixture.get("restored"))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("name")
    parser.add_argument("--receipt", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--recovery-coverage", action="store_true", help="Delete the owner while its pending invite still exists")
    parser.add_argument("--recover", action="store_true", help="Resume cleanup from this run's private registry")
    parser.add_argument("--isolated-local-realm", action="store_true",
                        help="Confirm the project start-world configuration and reserve the realm for this route")
    args = parser.parse_args()
    if not re.fullmatch(r"calendar-[a-z0-9-]{1,23}", args.name) or not args.isolated_local_realm:
        parser.error("Use a fresh calendar-... name and confirm --isolated-local-realm")
    native = load("_calendar_native", SPECS / "Run-NativePacketChecks.py")
    primary = load("_calendar_owned_fixture", ROOT / "scripts/test-wowunreal-ui-primary.py")
    inspect_log = load("_calendar_native_log", SPECS / "native_client_log.py").inspect_client_log
    receipt = json.loads(args.receipt.read_text(encoding="utf-8-sig"))
    require(native.digest(native.EXE) == receipt["installedRuntimeSha256"].lower(), "Install receipt does not match the client")
    with realm_lock(ROOT / "runtime/private/wowunreal-calendar.lock"):
        public = args.output.resolve() / args.name
        private = native.PRIVATE / args.name
        if not args.recover:
            public.mkdir(parents=True, exist_ok=False)
            private.mkdir(parents=True, exist_ok=False)
        primary.LOGS = primary.peer.LOGS = private
        port = NativePort(primary, native, inspect_log, args, public, private, receipt)
        if args.recover:
            fixture = port.peer.read_json(port.recovery_path)
            current = port.peer.read_json(primary.FIXTURE)
            log = port.peer.read_json(private / "protected-baseline.json")
            checkpoint = fixture and fixture.get("calendar")
            require(checkpoint and checkpoint.get("name") == args.name and log and current
                    and current.get("token") in {fixture["token"], fixture["secondary"]["token"]},
                    "No matching calendar recovery registry")
            port.attach(fixture)
            for player in port.players:
                owned = port.fixture_for(player)
                manifest = owned.get("manifest")
                if manifest:
                    launch = Path(manifest).resolve()
                    require(launch.parent.parent == private.resolve() and launch.name == "process.json",
                            "Unexpected recovery process manifest")
                    port.user_dir(player)
                    primary.stop_owned_client(owned)
                    port.peer.wait_offline(player.guid, player.account_id)
            port.require_isolation()
            if checkpoint["eventId"] is not None:
                require(type(checkpoint["eventId"]) is int and checkpoint["eventId"] > 0, "Invalid stored calendar event ID")
                port.event_ids.add(checkpoint["eventId"])
            retire_pair(port, port.players, {table: tuple(record) for table, record in log.items()},
                        checkpoint["title"], checkpoint["eventId"])
            port.peer.write_json(public / "cleanup-recovery.json", {"calendarCleanupVerified": True})
            print("Calendar cleanup verified")
            return 0
        port.require_isolation()
        baseline = port.fingerprint()
        port.peer.write_json(private / "protected-baseline.json", baseline)
        route = private / "provision.json"
        port.peer.write_json(route, {"qaPeer": True, "qaClass": 8, "qaLevel": 12, "qaGm": False,
                                     "qaSpawnEntry": 823, "qaSpawnOffset": 8, "steps": []})
        original_cleanup = primary.cleanup
        primary.cleanup = lambda fixture, name: port.cleanup_before_calendar(fixture, name, original_cleanup)

        def run(fixture, name, scenario):
            port.attach(fixture)
            owner, guest = port.players
            port.prove_owned_offline(owner)
            port.prove_owned_offline(guest)
            port.write_guest_credentials(guest)
            run_calendar(port, owner, guest, baseline, recovery_only=args.recovery_coverage)
            return None, True

        primary.run_native_probe = run
        original_argv = sys.argv
        sys.argv = [str(primary.__file__), "--steps", str(route), "--name", args.name]
        result = {"runtimeSha256": receipt["installedRuntimeSha256"].lower(), "sourceRevision": receipt["sourceRevision"],
                  "recoveryCoverage": args.recovery_coverage, "auditEnabled": True}
        try:
            result["routeExit"] = primary.main()
        except Exception as error:
            result["routeExit"] = 1
            stack = [f"{Path(item.filename).name} {item.name} {item.lineno}" for item in traceback.extract_tb(error.__traceback__)]
            (private / "failure.txt").write_text(f"{type(error).__name__}: {error}\n" + "\n".join(stack), encoding="utf-8")
        finally:
            sys.argv = original_argv
        result["ownedFixtureClosed"] = result["credentialsRemoved"] = port.stage == "closed" or port.provisioning_cleaned
        result["preexistingStateMatched"] = port.stage == "closed" or (port.provisioning_cleaned and port.fingerprint() == baseline)
        result["runtimeUnchanged"] = native.digest(native.EXE) == result["runtimeSha256"]
        result["accepted"] = result["routeExit"] == 0 and port.stage == "closed" and result["runtimeUnchanged"]
        result["sessions"] = [phase for phase, _ in port.sessions]
        for phase, session in port.sessions:
            port.peer.write_json(public / phase / "result.json", {**result, **session})
        port.peer.write_json(public / "result.json", result)
        print(f"Calendar route accepted={result['accepted']} cleanup={result['ownedFixtureClosed']}")
        return 0 if result["accepted"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
