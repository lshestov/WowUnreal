"""Generate the paired note routes for a guild with Supplies visible and Reserve hidden."""

import argparse
import json
from pathlib import Path
import runpy


ADMIN = runpy.run_path(str(Path(__file__).with_name("make_vault_admin_routes.py")))
VAULT = ADMIN["V"]
LUA, WAIT, CAPTURE, CLICK = (ADMIN[name] for name in ("LUA", "WAIT", "CAPTURE", "CLICK"))
OPEN, CLOSE, TAB = (VAULT[name] for name in ("open_side", "CLOSE", "CLICK"))
MEMBER, LEADER = (VAULT[name] for name in ("MEMBER", "LEADER"))
NOTE_BOX = ADMIN["NOTE_BOX"]

# Ordered by the one-based Lua tabs (Supplies and Reserve).
OLD_NOTES = ("Снабжение рейда.", "Резерв до проверки.")
NEW_NOTES = ("Общие припасы: семь мотков шерсти.", "Резерв: закрытая заметка хранителя.")
WRITES = ("03E9", "03EA", "03EB", "03EC", "03ED", "0231", "040B")


def text_size(text):
    return len(text.encode("utf-8")) + 2


def quoted(text):
    return ADMIN["quoted"](text)


def phase(name):
    return LUA(f"print('QA_MOVE vaultint-note-{name}')")


def frame(label, direction, opcode, count, size=None, stage=None):
    return VAULT["frame"](label, direction, opcode, count, size, f"note-{stage}" if stage else None)


def signal(to, message):
    return VAULT["signal"](to, f"broadcast {message}")


def seen(message):
    return VAULT["seen"](f"broadcast {message}")


def note_visible(tab, expected):
    return (f"GuildBankFrame:IsVisible() and GuildBankFrame.mode=='tabinfo' "
            f"and GuildBankInfo:IsVisible() and GetCurrentGuildBankTab()=={tab} "
            f"and GetGuildBankText({tab})=={quoted(expected)} and {NOTE_BOX}:GetText()=={quoted(expected)}")


def read_note(tab, text, stage):
    return [
        phase(stage),
        CLICK("GuildBankFrameTab4"),
        WAIT(note_visible(tab, text)),
    ]


def prepare_note(tab, stage):
    return [
        *read_note(tab, OLD_NOTES[tab - 1], stage),
        WAIT(f"CanEditGuildTabInfo({tab}) and GuildBankInfoSaveButton:IsVisible()"),
        *ADMIN["type_text"](NOTE_BOX, NEW_NOTES[tab - 1]),
    ]


def save_note(tab, stage, capture_name):
    return [
        phase(stage),
        CLICK("GuildBankInfoSaveButton"),
        WAIT(note_visible(tab, NEW_NOTES[tab - 1])),
        CAPTURE(capture_name),
    ]


def member_route():
    hidden = ("not select(3,GetGuildBankTabInfo(2)) and GuildBankTab2Button:IsEnabled()==0 "
              "and GetGuildBankText(2)==nil")
    read_only = f"{hidden} and not CanEditGuildTabInfo(1) and not GuildBankInfoSaveButton:IsVisible()"
    steps = [
        *OPEN(MEMBER, LEADER),
        WAIT(f"select(3,GetGuildBankTabInfo(1)) and {hidden}"),
        *read_note(1, OLD_NOTES[0], "member-read"),
        WAIT(read_only),
        CAPTURE("01-supplies-before"),
        LUA("""
            QANoteEvents = {0, 0}
            local listener = CreateFrame('Frame')
            listener:RegisterEvent('GUILDBANK_UPDATE_TEXT')
            listener:SetScript('OnEvent', function(_, _, tab)
                if tab == 1 or tab == 2 then
                    QANoteEvents[tab] = QANoteEvents[tab] + 1
                end
            end)

            local nextHello = 0
            function QANoteHiddenSaved()
                if QAVaultSignals['vault QA broadcast reserve saved'] then return true end
                local now = GetTime()
                if now >= nextHello then
                    nextHello = now + 5
                    SendChatMessage('vault QA broadcast member ready', 'WHISPER', nil, 'Bankkeeper')
                end
                return false
            end
        """),
        phase("member-hidden"),
        WAIT("QANoteHiddenSaved()", 150),
        VAULT["delay"](1),
        LUA(f"assert({note_visible(1, OLD_NOTES[0])} and {read_only}); "
            "assert(QANoteEvents[1]==0 and QANoteEvents[2]==0)"),
        CAPTURE("02-supplies-after-hidden-save"),
        phase("member-visible"),
        signal(LEADER, "ready for supplies"),
        WAIT(f"{note_visible(1, NEW_NOTES[0])} and {read_only} and QANoteEvents[1]==1 "
             "and QANoteEvents[2]==0", 90),
        LUA("assert(QABankOpened==1 and QABankClosed==0)"),
        CAPTURE("03-supplies-live-update"),
        signal(LEADER, "supplies verified"),
        *CLOSE(),
    ]
    frames = [
        frame("one-note-request-for-session", "tx", "040A", 1),
        frame("only-read-and-authorized-live-note-received", "rx", "040A", 2),
        frame("initial-supplies-query", "tx", "040A", 1, 1, "member-read"),
        frame("initial-supplies-reply", "rx", "040A", 1, text_size(OLD_NOTES[0]), "member-read"),
        frame("no-hidden-reserve-packet", "rx", "040A", 0, stage="member-hidden"),
        frame("visible-supplies-broadcast", "rx", "040A", 1, text_size(NEW_NOTES[0]), "member-visible"),
        frame("visible-note-not-requested-again", "tx", "040A", 0, stage="member-visible"),
        *[frame(f"no-write-{opcode}", "tx", opcode, 0) for opcode in WRITES],
    ]
    return VAULT["route"](MEMBER, "Observe live Supplies notes with Reserve inaccessible", steps, frames)


def leader_route():
    steps = [
        *OPEN(LEADER, MEMBER),
        TAB(2),
        WAIT(VAULT["RESERVE"]),
        *prepare_note(2, "leader-read-reserve"),
        seen("member ready"),
        *save_note(2, "leader-save-reserve", "01-saved-reserve"),
        signal(MEMBER, "reserve saved"),
        CLICK("GuildBankFrameTab1"),
        WAIT("GuildBankFrame.mode=='bank'"),
        TAB(1),
        WAIT(VAULT["SUPPLIES"]),
        *prepare_note(1, "leader-read-supplies"),
        seen("ready for supplies"),
        *save_note(1, "leader-save-supplies", "02-saved-supplies"),
        seen("supplies verified"),
        LUA("assert(QABankOpened==1 and QABankClosed==0)"),
        *CLOSE(),
    ]
    frames = [
        frame("two-edits-in-total", "tx", "040B", 2),
        frame("two-reads-in-total", "tx", "040A", 2),
        frame("two-read-replies-and-two-broadcasts", "rx", "040A", 4),
        *[frame(f"no-write-{opcode}", "tx", opcode, 0) for opcode in WRITES if opcode != "040B"],
    ]
    for tab, name in enumerate(("supplies", "reserve")):
        frames.extend([
            frame(f"query-{name}", "tx", "040A", 1, 1, f"leader-read-{name}"),
            frame(f"read-{name}", "rx", "040A", 1, text_size(OLD_NOTES[tab]), f"leader-read-{name}"),
            frame(f"save-{name}", "tx", "040B", 1, text_size(NEW_NOTES[tab]), f"leader-save-{name}"),
            frame(f"broadcast-{name}", "rx", "040A", 1, text_size(NEW_NOTES[tab]), f"leader-save-{name}"),
        ])
    return VAULT["route"](LEADER, "Save Reserve and Supplies notes in the guild bank UI", steps, frames)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    args.output.mkdir(exist_ok=True, parents=True)
    for role, recipe in (("member", member_route()), ("leader", leader_route())):
        recipe.pop("qaIsolatedGuildWriter")
        (args.output / f"{role}.json").write_text(
            json.dumps(recipe, ensure_ascii=False, indent=2) + "\n", encoding="utf-8"
        )
