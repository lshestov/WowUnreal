"""Draft calendar route for the owned native packet coordinator."""

from collections.abc import Callable, Mapping
from dataclasses import dataclass
from datetime import date
import re
import secrets
from typing import Protocol

from calendar_route import ALL_WRITES, make_probe


@dataclass(frozen=True)
class Participant:
    account_id: int
    guid: int
    name: str


@dataclass(frozen=True)
class Event:
    id: int
    creator: int
    title: str
    description: str
    day: date
    event_type: int
    flags: int


@dataclass(frozen=True)
class Invite:
    id: int
    event_id: int
    invitee: int
    sender: int
    status: int
    rank: int


@dataclass(frozen=True)
class Rows:
    events: tuple[Event, ...] = ()
    invites: tuple[Invite, ...] = ()
    calendar_mail: int = 0


@dataclass(frozen=True)
class NativeEvidence:
    route_passed: bool
    clean_log: bool
    ordinary_logout: bool
    expected_replies: bool
    calendar_writes: tuple[int, ...]


class Port(Protocol):
    def require_isolation(self) -> None:
        """Verify loopback realm, exclusive fixture run, one character DB worker, hard deletion."""

    def prove_owned_offline(self, player: Participant) -> None:
        """Validate ownership registry, account proof, exact roster/GUID and absence of live session."""

    def realm_date(self) -> date:
        """Return the realm calendar clock date for comparison with the first cold launch."""

    def read_rows(self, pair: tuple[Participant, Participant], title: str) -> Rows:
        """Read the owned/matching scope consistently, including parent events and their invitees."""

    def settle(self, check: Callable[[], bool]) -> None:
        """Sample until the predicate succeeds twice or a bounded deadline expires."""

    def run(self, phase: str, player: Participant, spec: dict) -> NativeEvidence:
        """Run stock UI on the exact owned character and always reap the exact child process."""

    def retire(self, player: Participant) -> None:
        """Idempotent protocol character deletion, persistence fence, then account and credential cleanup."""

    def fingerprint(self) -> Mapping[str, tuple[int, str]]:
        """Return row counts and stable hashes for the protected tables."""

    def closed(self, pair: tuple[Participant, Participant]) -> bool:
        """Check both registrations, credentials and logout, including delayed realm counts."""

    def journal(self, phase: str, title: str, event_id: int | None) -> None:
        """Write a private durable checkpoint. Provisioning persists both fixture identities first."""


def require(condition: bool, message: str) -> None:
    if not condition:
        raise RuntimeError(message)


def next_month(today: date) -> date:
    return date(today.year + (today.month == 12), today.month % 12 + 1, 15)


def scoped_rows(port: Port, pair: tuple[Participant, Participant], title: str, event_id: int | None) -> Rows:
    owner, guest = pair
    rows = port.read_rows(pair, title)
    require(len(rows.events) <= 1 and all(e.id > 0 and e.creator == owner.guid and e.title == title
            and (event_id is None or e.id == event_id) for e in rows.events), "Unexpected calendar event scope")
    require(all(i.id > 0 and i.event_id > 0 and i.sender == owner.guid and i.invitee in {owner.guid, guest.guid}
            and (event_id is None or i.event_id == event_id) for i in rows.invites)
            and len({i.event_id for i in rows.invites} | {e.id for e in rows.events}) <= 1,
            "Unexpected calendar invitation scope")
    return rows


def retire_pair(port: Port, pair: tuple[Participant, Participant], baseline: Mapping[str, tuple[int, str]],
                title: str, event_id: int | None) -> None:
    # Foreign rows require recovery before any fixture deletion.
    scoped_rows(port, pair, title, event_id)
    port.journal("cleanup", title, event_id)
    problems = []
    for participant in pair:
        try:
            scoped_rows(port, pair, title, event_id)
            port.retire(participant)
            if participant == pair[0]:
                port.settle(lambda: scoped_rows(port, pair, title, event_id) == Rows())
        except Exception as error:
            problems.append(type(error).__name__)
    require(not problems, "Calendar fixture cleanup incomplete; preserve the private recovery journal")
    port.settle(lambda: scoped_rows(port, pair, title, event_id) == Rows()
                and port.closed(pair) and port.fingerprint() == baseline)
    port.journal("closed", title, event_id)


def run_calendar(port: Port, owner: Participant, guest: Participant, baseline: Mapping[str, tuple[int, str]],
                 *, recovery_only: bool = False) -> None:
    """Run inside the primary coordinator's guard after both fixtures are prepared."""
    pair = owner, guest
    name_pattern = r"Uiq[a-z]{2,9}"
    require(len({p.account_id for p in pair}) == len({p.guid for p in pair}) == len({p.name for p in pair}) == 2
            and all(0 < p.account_id <= 0xFFFFFFFF and 0 < p.guid <= 0xFFFFFFFF
                    and re.fullmatch(name_pattern, p.name) for p in pair), "Invalid calendar participant pair")
    title = "QA Calendar " + secrets.token_hex(8)
    description = "Disposable calendar check"
    event_id = None
    creator_invite = None
    guest_invite = None

    def scoped() -> Rows:
        return scoped_rows(port, pair, title, event_id)

    def proof() -> None:
        for participant in pair:
            port.prove_owned_offline(participant)

    def phase(name: str, player: Participant) -> None:
        proof()
        port.journal(name, title, event_id)
        probe, writes = make_probe(name, player.name, owner.name, guest.name, title, description, today, target)
        evidence = port.run(name, player, probe)
        require(all((evidence.route_passed, evidence.clean_log, evidence.ordinary_logout, evidence.expected_replies))
                and evidence.calendar_writes == writes and set(writes) <= ALL_WRITES, "Unexpected native calendar evidence")
        proof()

    ready = False
    try:
        port.require_isolation()
        proof()
        today = port.realm_date()
        target = next_month(today)
        ready = True
        port.journal("preflight", title, event_id)
        require(scoped() == Rows(), "Disposable calendar scope must start empty")
        phase("create", owner)

        def created() -> bool:
            nonlocal event_id, creator_invite
            rows = scoped()
            if not rows.events or not rows.invites:
                return False
            event, = rows.events
            require(event.description == description and event.day == target and event.event_type == 4
                    and event.flags & 0x450 == 0, "Persisted event fields differ from the stock personal event")
            require(len(rows.invites) == 1 and not rows.calendar_mail, "Unexpected effect during event creation")
            invite, = rows.invites
            require((invite.event_id, invite.invitee, invite.status, invite.rank) == (event.id, owner.guid, 1, 2),
                    "Expected only a creator invite after creating the event")
            event_id, creator_invite = event.id, invite
            return True

        port.settle(created)
        phase("invite", owner)

        def invited(status: int) -> bool:
            nonlocal guest_invite
            rows = scoped()
            if len(rows.invites) < 2:
                return False
            matches = [i for i in rows.invites if i.invitee == guest.guid]
            require(len(rows.events) == 1 and len(rows.invites) == 2 and creator_invite in rows.invites
                    and len(matches) == 1 and not rows.calendar_mail, "Unexpected effect during invitation")
            current, = matches
            require((current.event_id, current.rank) == (event_id, 0)
                    and current.id != creator_invite.id and (guest_invite is None or current.id == guest_invite.id),
                    "Expected one invitation to the owned guest")
            if status == 1 and current.status == 0:
                return False
            require(current.status == status, "Unexpected persisted attendance status")
            guest_invite = current
            return True

        port.settle(lambda: invited(0))
        if recovery_only:
            port.journal("recover-with-invite", title, event_id)
            return
        phase("received", guest)
        port.settle(lambda: invited(1))
        phase("remove", owner)
        port.settle(lambda: scoped() == Rows())
        phase("absent", guest)
        require(scoped() == Rows(), "The removed event or invitation reappeared")
    finally:
        if ready:
            retire_pair(port, pair, baseline, title, event_id)
