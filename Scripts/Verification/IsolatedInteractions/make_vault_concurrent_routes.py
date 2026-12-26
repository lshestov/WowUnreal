"""Generate paired routes for concurrent withdrawal from an isolated guild vault."""

import argparse
import json
from pathlib import Path
import runpy


HERE = Path(__file__).resolve().parent
CASES = ("race", "split")
ROLES = ("member", "leader")


def route(case, role, vault):
    OPEN, CLOSE, CLICK, LUA, WAIT, CAPTURE, SNAPSHOT, PACKET = (vault[name] for name in (
        "OPEN", "CLOSE", "CLICK", "LUA", "WAIT", "CAPTURE", "snapshot", "frame"
    ))
    def phase(name):
        return LUA(f"print('QA_MOVE concurrent-{name}')")

    leader = role == "leader"
    split = case == "split"
    player, peer = ((vault["LEADER"], vault["MEMBER"]) if leader else (vault["MEMBER"], vault["LEADER"]))
    limit = -1 if leader else 3
    steps = OPEN(player, leader, vault["ENTRY"])
    if leader:
        steps += [CLICK(2), WAIT(vault["RESERVE"]), CLICK(1), WAIT(vault["SUPPLIES"])]
    else:
        steps += [WAIT(vault["HIDDEN"])]
    split_member = split and not leader
    hold_paint = """
QAVaultRepaint = GuildBankFrame_Update
GuildBankFrame_Update = function(...)
    -- Hold only the changed slot paint. Actual realm packets still update the cache.
    if GetCurrentGuildBankTab()==1 and select(2,GetGuildBankItemInfo(1,14))==4 then return end
    return QAVaultRepaint(...)
end
""" if split_member else ""
    steps += [
        LUA(f"""
assert({vault['NO_CLOTH']} and GetGuildBankMoney()==123456 and not GetCursorInfo())
assert(select(6,GetGuildBankTabInfo(1))=={limit})
{vault['SHOW_BACKPACK']}
local receiver = CreateFrame('Frame')
receiver:RegisterEvent('CHAT_MSG_WHISPER')
receiver:SetScript('OnEvent', function(_, _, message, from)
    if from ~= '{peer}' then return end
    if message == 'vault concurrent ready' then QARacePeerReady = true end
    local planned = tonumber(string.match(message, '^vault concurrent at ([%d%.]+)$'))
    if planned then QARaceAt = planned end
end)
function QARaceEvidence(stage)
    assert(GuildBankFrame:IsVisible() and GetCurrentGuildBankTab()==1 and not GetCursorInfo())
    local link = GetGuildBankItemLink(1,14)
    local item = link and tonumber(string.match(link, 'item:(%d+):')) or 0
    local count = select(2,GetGuildBankItemInfo(1,14)) or 0
    local label = GuildBankColumn1Button14Count
    local rendered = label:IsVisible() and tonumber(label:GetText()) or 0
    print(string.format('QA_VAULT_RACE %s %.6f %.6f %d %d %d',stage,GetTime(),QARaceAt,item,count,rendered))
end
function QARaceAction(withdraw, waitForSplit)
    if not QARaceAt or GetTime() < QARaceAt - (withdraw and 0 or 0.18) then return false end
    if waitForSplit and select(2,GetGuildBankItemInfo(1,14))~=4 then return false end
    if waitForSplit then assert(tonumber(GuildBankColumn1Button14Count:GetText())==7) end
    QARaceEvidence('action')
    if withdraw then GuildBankColumn1Button14:Click('RightButton') end
    return true
end
{hold_paint}
"""),
        {"op": "wait", "seconds": 0.6},
        SNAPSHOT("before"), CAPTURE("01-before"), phase("ready"),
    ]
    if leader:
        steps += [WAIT("QARacePeerReady", 165), LUA(f"""
QARaceAt = GetTime() + 4
SendChatMessage(string.format('vault concurrent at %.6f', QARaceAt), 'WHISPER', nil, '{peer}')
""")]
    else:
        steps += [LUA(f"SendChatMessage('vault concurrent ready', 'WHISPER', nil, '{peer}')")]
    action = "QARaceAction(false)" if split and leader else "QARaceAction(true, true)" if split_member else "QARaceAction(true)"
    steps += [phase("action"), WAIT(action, 25)]
    if split and leader:
        steps += [{"op": "qa_guild_sync", "action": "split_move"}]
    if split_member:
        no_transfer = "assert(GetItemCount(2592)==0 and select(6,GetGuildBankTabInfo(1))==3 and not GetCursorInfo())"
        steps += [
            {"op": "wait", "seconds": 0.6}, LUA(no_transfer),
            SNAPSHOT("afterStale"), CAPTURE("02-stale-seven"),
            LUA("""
local button = GuildBankColumn1Button14
local press = button:GetScript('OnMouseDown')
assert(press and tonumber(GuildBankColumn1Button14Count:GetText())==7)
press(button,'RightButton')
GuildBankFrame_Update = QAVaultRepaint
QAVaultRepaint = nil
GuildBankFrame_Update()
"""),
            WAIT("QABankSlot(1,14,2592,4)"),
            phase("release"), LUA("QARaceEvidence('release'); GuildBankColumn1Button14:Click('RightButton')"),
            {"op": "wait", "seconds": 0.6}, LUA(no_transfer),
            SNAPSHOT("afterHeldRelease"), CAPTURE("03-repainted-four"),
            phase("retry"), LUA("QARaceEvidence('retry')"),
            {"op": "click_frame", "name": "GuildBankColumn1Button14", "button": "RightButton", "timeout": 8},
            WAIT("GetItemCount(2592)==4 and select(6,GetGuildBankTabInfo(1))==2"),
        ]
    steps += [
        WAIT("QABankEmpty(1,14) and not GuildBankColumn1Button14Count:IsVisible() and not GetCursorInfo()"),
        # Allow the realm's inventory replication and any silent-refusal readback to arrive.
        {"op": "wait", "seconds": 4},
        LUA("assert(GuildBankFrame:IsVisible() and QABankEmpty(1,14) and GetItemCount(2589)==0); QueryGuildBankLog(1)"),
        WAIT("GetNumGuildBankTransactions(1)>0"),
        LUA("print('QA_VAULT_RACE journal '..GetNumGuildBankTransactions(1))"),
        SNAPSHOT("after"), CAPTURE("04-after" if split_member else "02-after"), *CLOSE(),
    ]
    if split_member:
        frames = [PACKET("stale-click-suppressed", "tx", "03E9", 0),
                  PACKET("held-release-suppressed", "tx", "03E9", 0),
                  PACKET("fresh-retry-withdraws", "tx", "03E9", 1, 25)]
        for frame, stage in zip(frames, ("action", "release", "retry")):
            frame["phase"] = f"concurrent-{stage}"
    else:
        frame = PACKET("split-size" if split else "withdrawal-size", "tx", "03E9", 1, 26 if split else 25)
        frame["phase"] = "concurrent-action"
        frames = [frame]
    return vault["route"](player, f"Concurrent vault {case}, {role}", steps, frames)



def generate(output, helper_dir=HERE):
    vault = runpy.run_path(str(helper_dir / "make_vault_interruption_routes.py"))
    output.mkdir(parents=True, exist_ok=True)
    for case in CASES:
        for role in ROLES:
            path = output / f"{case}-{role}.json"
            path.write_text(json.dumps(route(case, role, vault), indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, default=HERE / "concurrent")
    parser.add_argument("--helper-dir", type=Path, default=HERE)
    args = parser.parse_args()
    generate(args.output, args.helper_dir)
