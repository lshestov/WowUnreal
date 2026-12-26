"""Generate the four sessions for the isolated vault interruption checks."""

import argparse
import json
import runpy
from pathlib import Path

HERE = Path(__file__).resolve().parent
SHARED = HERE / "make_vault_sync_routes.py"
SYNC = runpy.run_path(str(SHARED))
OPEN, CLOSE, CLICK, LUA, WAIT, CAPTURE = (SYNC[name] for name in (
    "open_vault", "close_vault", "click_tab", "lua", "wait", "capture"))
MEMBER, LEADER, ENTRY = "Banktester", "Bankkeeper", 187329
SUPPLIES = "QABankSlot(1,14,2592,7) and QABankEmpty(1,13)"
RESERVE = "QABankSlot(2,14,2589,11) and QABankEmpty(2,13)"
HIDDEN = "not select(3,GetGuildBankTabInfo(2)) and QABankEmpty(2,14)"
NO_CLOTH = "GetItemCount(2592)==0 and GetItemCount(2589)==0"
SHOW_BACKPACK = "if not ContainerFrame1 or not ContainerFrame1:IsVisible() then ToggleBackpack() end"


def phase(name):
    return LUA(f"print('QA_MOVE vaultint-{name}')")


def frame(name, direction, opcode, count, size=None, stage=None):
    result = SYNC["packet"](name, direction, opcode, count, size)
    if stage:
        result["phase"] = f"vaultint-{stage}"
    return result


def qa(action, **fields):
    return {"op": "qa_guild_interrupt", "action": action, **fields}


def snapshot(label):
    return qa("snapshot", label=label)


def delay(seconds=0.6):
    return {"op": "wait", "seconds": seconds}


def open_side(character, other, balance=123456):
    steps = OPEN(character, character == LEADER, ENTRY)
    steps += [LUA(f"""
        assert({NO_CLOTH} and GetGuildBankMoney()=={balance} and not GetCursorInfo())
        QAVaultCopper = GetMoney()
        QAVaultSignals = {{}}
        local receiver = CreateFrame('Frame')
        receiver:RegisterEvent('CHAT_MSG_WHISPER')
        receiver:SetScript('OnEvent', function(self, event, message, from)
            if from == '{other}' then QAVaultSignals[message] = true end
        end)
    """)]
    return steps


def signal(other, name):
    return LUA(f"SendChatMessage('vault QA {name}', 'WHISPER', nil, '{other}')")


def seen(name):
    return WAIT(f"QAVaultSignals['vault QA {name}']", 120)


def route(character, description, steps, frames):
    return {"description": description, "character": character, "width": 1280, "height": 900,
            "qaIsolatedGuildWriter": True, "qaPacketFrames": frames, "steps": steps}


def revoke_member():
    steps = [
        *open_side(MEMBER, LEADER), WAIT(HIDDEN), phase("member-ready"),
        # A new permission can arrive before the reopened tab has its name and enabled button.
        WAIT("select(3,GetGuildBankTabInfo(2)) and GuildBankFrame:IsVisible() and GuildBankTab2Button:IsVisible() "
             "and GuildBankTab2Button:IsEnabled()==1 and GuildBankTab2Button.tooltip=='Reserve'", 90),
        CLICK(2), WAIT(RESERVE),
        qa("stage_revoked_move"), snapshot("beforeRevocation"), CAPTURE("01-reserve-visible-before-revocation"),
        phase("revoke"), signal(LEADER, "withdrawal staged"),
        WAIT(f"{SUPPLIES} and {HIDDEN}", 120),
        LUA("assert(QABankOpened==1 and QABankClosed==0 and not GetCursorInfo())"),
        snapshot("afterRevocation"), CAPTURE("02-reserve-cleared-without-close"), delay(),
        phase("stale-move"), qa("send_revoked_move"),
        LUA("QueryGuildBankTab(2); QueryGuildBankTab(1)"), delay(),
        LUA(f"assert({SUPPLIES} and {HIDDEN} and {NO_CLOTH} and GetMoney()==QAVaultCopper and not GetCursorInfo())"),
        snapshot("afterRejectedMove"), signal(LEADER, "rejected move checked"), *CLOSE(),
    ]
    frames = [
        frame("revoked-fresh-permissions", "rx", "03FD", 1, 61, "revoke"),
        frame("revoked-resubscribed-vault", "tx", "03E6", 1, 9, "revoke"),
        frame("stale-inventory-move", "tx", "03E9", 1, 25, "stale-move"),
        frame("only-visible-supplies-queried", "tx", "03E7", 1, 10, "stale-move"),
        frame("visible-balance-and-items-confirmed", "rx", "03E8", 1, 121, "stale-move"),
        frame("no-guild-result", "rx", "0093", 0, stage="stale-move"),
        frame("no-bag-rejection-popup", "rx", "0112", 0, stage="stale-move"),
    ]
    return route(MEMBER, "A staged linen withdrawal loses Reserve access before the server receives it", steps, frames)


def revoke_leader():
    steps = [
        *open_side(LEADER, MEMBER), CLICK(2), WAIT(RESERVE), snapshot("beforeGrant"),
        phase("grant"), {"op": "qa_guild_sync", "action": "grant"}, seen("withdrawal staged"),
        phase("leader-revoke"), {"op": "qa_guild_sync", "action": "revoke"}, seen("rejected move checked"),
        phase("leader-check"), LUA("QueryGuildBankTab(2); QueryGuildBankLog(2)"), delay(),
        LUA(f"assert({RESERVE} and {NO_CLOTH} and GetMoney()==QAVaultCopper and GetNumGuildBankTransactions(2)==0)"),
        snapshot("reserveAfterRejectedMove"), CAPTURE("03-reserve-still-stocked-for-leader"), *CLOSE(),
    ]
    frames = [
        frame("temporary-reserve-visibility-grant", "tx", "0231", 1, stage="grant"),
        frame("reserve-visibility-revocation", "tx", "0231", 1, stage="leader-revoke"),
        frame("fresh-reserve-list", "rx", "03E8", 1, 38, "leader-check"),
        frame("no-reserve-ledger-entry", "rx", "03EE", 1, 2, "leader-check"),
    ]
    return route(LEADER, "The guild master grants and revokes Reserve visibility and verifies the rejected move", steps, frames)


def disconnect():
    steps = [
        *OPEN(MEMBER, False, ENTRY),
        LUA(f"assert({HIDDEN} and {NO_CLOTH} and GetGuildBankMoney()==123456 and not GetCursorInfo()); {SHOW_BACKPACK}"),
        snapshot("beforeDisconnect"), CAPTURE("01-before-disconnect"),
        phase("disconnect"), qa("arm_disconnect_on_withdrawal"),
        {"op": "click_frame", "name": "GuildBankColumn1Button14", "button": "RightButton",
         "label": "withdrawOnDisconnect", "nativeMouse": True},
        {"op": "wait_disconnect_notice", "timeout": 15}, CAPTURE("02-disconnect-notice"),
        {"op": "reenter_own_world", "timeout": 15}, {"op": "check_reentry", "timeout": 120},
        {"op": "wait_world", "timeout": 120}, {"op": "wait_floor", "timeout": 60},
        phase("reentered"),
        # A new UI session loads Blizzard_GuildBankUI on demand.
        LUA("assert((not GuildBankFrame or not GuildBankFrame:IsVisible()) and GetGuildBankMoney()==0 and not GetCursorInfo())"),
        {"op": "frame_camera_target", "gameObjectEntry": ENTRY, "minYards": 0.1, "maxYards": 5,
         "distance": 250, "timeout": 13},
        delay(0.4), {"op": "click_world_object", "entry": ENTRY, "nativeMouse": True, "timeout": 11},
        WAIT("""GuildBankFrame and GuildBankFrame:IsVisible() and GetGuildBankMoney()==123456 and GetItemCount(2589)==0
            and ((select(2,GetGuildBankItemInfo(1,14))==7 and GetItemCount(2592)==0)
                or (not GetGuildBankItemLink(1,14) and GetItemCount(2592)==7))"""),
        LUA(f"assert(not GetCursorInfo()); {SHOW_BACKPACK}"),
        snapshot("afterReentry"), CAPTURE("03-confirmed-vault-and-bag"),
        phase("disconnect-closed"), LUA("CloseGuildBankFrame()"),
        WAIT("not GuildBankFrame:IsVisible() and GetGuildBankMoney()==0"),
    ]
    frames = [
        frame("one-in-flight-move", "tx", "03E9", 1, 25, "disconnect"),
        frame("no-bank-result-before-reentry", "rx", "03E8", 0, stage="disconnect"),
        frame("real-vault-reactivation-after-reentry", "tx", "03E6", 1, 9, "reentered"),
        frame("reloaded-bank-after-reentry", "rx", "03E8", 2, stage="reentered"),
    ]
    return route(MEMBER, "Send one real withdrawal and interrupt the socket before its response is consumed", steps, frames)


def money():
    steps = [
        *OPEN(LEADER, True, ENTRY), CLICK(2), WAIT(RESERVE), CLICK(1), WAIT(SUPPLIES), delay(),
        LUA(f"assert({NO_CLOTH} and GetMoney()==10000 and GetGuildBankMoney()==123456 and not GetCursorInfo())"),
        LUA(SHOW_BACKPACK),
        snapshot("beforeRejectedMoney"), CAPTURE("01-money-before-request"),
        phase("money-refused"), qa("reject_money"),
        LUA("QueryGuildBankTab(1); QueryGuildBankLog(7)"), delay(),
        LUA(f"assert({SUPPLIES} and {NO_CLOTH} and GetMoney()==10000 and GetGuildBankMoney()==123456 "
            "and GetNumGuildBankMoneyTransactions()==0 and not GetCursorInfo())"),
        snapshot("afterRejectedMoney"), CAPTURE("02-money-after-confirmed-snapshot"), *CLOSE(),
    ]
    frames = [
        frame("withdrawal-one-copper-over-balance", "tx", "03ED", 1, 12, "money-refused"),
        frame("fresh-bank-balance", "rx", "03E8", 1, 121, "money-refused"),
        frame("no-money-ledger-entry", "rx", "03EE", 1, 2, "money-refused"),
        frame("no-guild-result-on-overdraw", "rx", "0093", 0, stage="money-refused"),
        frame("no-money-change-event", "rx", "0092", 0, stage="money-refused"),
    ]
    return route(LEADER, "Verify the silent refusal to withdraw one copper above the balance", steps, frames)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, default=HERE / "bank")
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    for build_route in (revoke_member, revoke_leader, disconnect, money):
        filename = build_route.__name__.replace("_", "-") + ".json"
        (args.output / filename).write_text(json.dumps(build_route(), indent=2) + "\n", encoding="utf-8")
