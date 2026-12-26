"""Generate player-facing withdrawal checks on the two-tab disposable guild."""

import argparse
import json
import runpy
from pathlib import Path

VAULT = runpy.run_path(str(Path(__file__).with_name("make_vault_interruption_routes.py")))
OPEN, CLOSE, LUA, WAIT, CAPTURE, SNAPSHOT, PACKET = (VAULT[name] for name in (
    "OPEN", "CLOSE", "LUA", "WAIT", "CAPTURE", "snapshot", "frame"))
MEMBER = VAULT["MEMBER"]
BUTTON = "GuildBankColumn1Button14"


def full_backpack(count):
    return ("ContainerFrame1Item16 and ContainerFrame1Item16:IsVisible() and ContainerFrame1Item16:GetID()==1 "
            "and GetContainerNumSlots(0)==16 and GetContainerNumFreeSlots(0)==0 and GetContainerItemID(0,1)==2592 "
            f"and select(2,GetContainerItemInfo(0,1))=={count} and GetItemCount(2592)=={count} "
            f"and ContainerFrame1Item16Count:IsVisible() and tonumber(ContainerFrame1Item16Count:GetText())=={count}")


def merged(restart=False):
    return WAIT("QABankEmpty(1,14) and QABankEmpty(1,13) and GuildBankFrame:IsVisible() "
                "and not GuildBankColumn1Button14Count:IsVisible() and GuildBankLimitLabel:IsVisible() "
                "and GuildBankLimitLabel:GetText():find(format(STACKS, 2), 1, true) "
                "and select(6,GetGuildBankTabInfo(1))==2 and GetGuildBankMoney()==123456 and not GetCursorInfo() and "
                + (VAULT["HIDDEN"] + " and " if restart else "") + full_backpack(20))


def route(case):
    if case == "merge-restart":
        steps = [
            *OPEN(MEMBER, False, VAULT["ENTRY"], after_merge=True),
            LUA(VAULT["SHOW_BACKPACK"]), merged(restart=True), SNAPSHOT("afterRestart"),
            CAPTURE("01-after-world-restart"), *CLOSE(),
        ]
        frames = [
            VAULT["SYNC"]["packet"]("fresh-vault-activation", "tx", "03E6", 1, 9, "open"),
            dict(VAULT["SYNC"]["packet"]("read-back-vault-on-login", "rx", "03E8", stage="open"),
                 minCount=1, maxCount=255),
            PACKET("no-withdrawal-on-login", "tx", "03E9", 0),
        ]
        return VAULT["route"](MEMBER, "Reopen the vault and backpack after restarting the world", steps, frames)
    success = case in ("withdraw", "double", "merge", "merge-run", "scaled")
    remaining = 0 if case == "limit" else 3
    before = 13 if case in ("merge", "merge-run") else 0
    steps = [
        *OPEN(MEMBER, False, VAULT["ENTRY"]),
        LUA(f"""assert({VAULT['HIDDEN']} and not GetCursorInfo() and GetItemCount(2592)=={before})
assert(select(6,GetGuildBankTabInfo(1))=={remaining})
{VAULT['SHOW_BACKPACK']}
QABankErrors, QALockEvents = 0, 0
local receiver = CreateFrame('Frame')
receiver:RegisterEvent('GUILDBANK_ITEM_LOCK_CHANGED')
receiver:RegisterEvent('UI_ERROR_MESSAGE')
receiver:SetScript('OnEvent',function(_,event,msg)
    if event=='UI_ERROR_MESSAGE' then
        QABankErrors = QABankErrors + 1
        QALastError = msg
    elseif select(3,GetGuildBankItemInfo(1,14)) then
        QALockEvents = QALockEvents + 1
    end
end)"""),
        SNAPSHOT("beforeClick"), CAPTURE("01-vault-and-bag"),
    ]
    if case == "scaled":
        steps[-2:-2] = [
            LUA("""QAVaultScale, QAVaultOverride = GetCVar('uiScale'), GetCVar('useUiScale')
QAVaultButtonScale = GuildBankColumn1Button14:GetEffectiveScale() / UIParent:GetScale()
SetCVar('uiScale', .75)
SetCVar('useUiScale', 1)"""),
            WAIT("math.abs(UIParent:GetScale()-.75)<.001 and "
                 "math.abs(GuildBankColumn1Button14:GetEffectiveScale()-QAVaultButtonScale*.75)<.001"),
            {"op": "wait", "seconds": .35},
        ]
    if case == "merge-run":
        steps.insert(-2, WAIT(full_backpack(13)))
        steps.append(LUA("print('QA_MOVE merge-withdraw')"))
    if case == "double":
        steps.append(LUA(f"""{BUTTON}:Click('RightButton')
assert(select(3,GetGuildBankItemInfo(1,14)) and GetItemCount(2592)==0)
assert(select(6,GetGuildBankTabInfo(1))==3 and select(2,GetGuildBankItemInfo(1,14))==7)
{BUTTON}:Click('RightButton')"""))
    else:
        steps.append({"op": "click_frame", "name": BUTTON, "button": "RightButton",
                      "label": "withdraw", "nativeMouse": True})
    if success:
        steps += [
            WAIT(f"QABankEmpty(1,14) and GetItemCount(2592)=={before + 7} and select(6,GetGuildBankTabInfo(1))==2"),
            WAIT("GuildBankFrame:IsVisible() and not GuildBankColumn1Button14Count:IsVisible() "
                 "and GuildBankLimitLabel:IsVisible() and GuildBankLimitLabel:GetText():find(format(STACKS, 2), 1, true)"),
            LUA("assert(QALockEvents==1 and QABankErrors==0 and not GetCursorInfo())"),
            # Allow the updated FrameXML widgets to reach the captured viewport.
            {"op": "wait", "seconds": 0.25},
        ]
    else:
        steps += [WAIT("QABankErrors>0 and not select(3,GetGuildBankItemInfo(1,14))", 12),
                  LUA(f"assert({VAULT['SUPPLIES']} and GetItemCount(2592)==0 "
                      f"and select(6,GetGuildBankTabInfo(1))=={remaining} and not GetCursorInfo())")]
        if case == "limit":
            steps.append(LUA("assert(QALockEvents==0 and QALastError==ERR_GUILD_WITHDRAW_LIMIT)"))
        else:
            steps.append(LUA("assert(QALockEvents==1 and QALastError==ERR_INV_FULL)"))
    if case == "merge-run":
        steps.append(merged())
    steps += [SNAPSHOT("afterClick"), CAPTURE("02-result"), *CLOSE()]
    if case == "merge-run":
        frames = [
            VAULT["SYNC"]["packet"]("real-vault-open", "tx", "03E6", 1, 9, "open"),
            dict(PACKET("one-full-stack-withdrawal", "tx", "03E9", 1, 25), phase="merge-withdraw"),
        ]
        return VAULT["route"](MEMBER, "Right-click seven Wool Cloth into the existing stack of 13 in a full backpack",
                              steps, frames)
    if case == "scaled":
        steps.append(LUA("SetCVar('useUiScale', QAVaultOverride); SetCVar('uiScale', QAVaultScale)"))
    frames = [PACKET("withdrawal-count", "tx", "03E9", 0 if case == "limit" else 1, 25)]
    return VAULT["route"](MEMBER, f"Right-click a guild stack, {case}", steps, frames)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    for name in ("withdraw", "double", "limit", "full", "merge", "merge-run", "merge-restart", "scaled"):
        (args.output / f"{name}.json").write_text(json.dumps(route(name), indent=2) + "\n", encoding="utf-8")
