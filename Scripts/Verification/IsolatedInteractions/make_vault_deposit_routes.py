"""Generate two paired GameplayProbe routes for the isolated guild bank fixture."""

import argparse
import json
from pathlib import Path
import runpy

HERE = Path(__file__).resolve().parent
ROLES = ("member", "leader")
CASES = ("deposit", "replace")
VAULT = runpy.run_path(str(HERE / "make_vault_interruption_routes.py"))
LUA, WAIT, CAPTURE, CLICK_TAB, CLOSE, SNAPSHOT, PACKET = (
    VAULT[key] for key in ("LUA", "WAIT", "CAPTURE", "CLICK", "CLOSE", "snapshot", "frame")
)


def phase(name):
    return LUA(f"print('QA_MOVE vault-{name}')")


def packet(label, opcode, count, size=None, stage=None):
    frame = PACKET(label, "tx", opcode, count, size)
    if stage:
        frame["phase"] = f"vault-{stage}"
    return frame


def click(frame, mouse="LeftButton"):
    return {"op": "click_frame", "name": frame, "button": mouse, "label": frame, "nativeMouse": True, "timeout": 12}


def pause():
    return {"op": "wait", "seconds": 0.6}


def route(case, role):
    member = role == "member"
    player, peer = ((VAULT["MEMBER"], VAULT["LEADER"]) if member else (VAULT["LEADER"], VAULT["MEMBER"]))
    steps = VAULT["open_side"](player, peer)
    if case == "deposit":
        specific, frames = deposit(member)
    else:
        specific, frames = replace(member)
    return VAULT["route"](player, f"Guild vault {case}, {role}", [*steps, *specific, *CLOSE()], frames)


def deposit(member):
    stages = [
        LUA("""
assert(GetMoney()==10000 and GuildBankFrameDepositButton:IsEnabled()==1)
assert(GuildBankFrameWithdrawButton:IsEnabled()==(IsGuildLeader() and 1 or 0))
local errors = CreateFrame('Frame')
errors:RegisterEvent('UI_ERROR_MESSAGE')
errors:SetScript('OnEvent', function(_, _, message) if message==ERR_NOT_ENOUGH_MONEY then QAOverdraw=true end end)
function QADepositDialog()
    return StaticPopup_FindVisible('GUILDBANK_DEPOSIT')
end
function QASetDeposit(amount)
    local dialog = assert(QADepositDialog())
    MoneyInputFrame_SetCopper(dialog.moneyInputFrame, amount)
    assert(MoneyInputFrame_GetCopper(dialog.moneyInputFrame)==amount)
end
"""),
        phase("ready")
    ]
    frames = []
    if member:
        stages += [
            LUA("assert(not select(4,GetGuildBankTabInfo(1)) and not select(3,GetGuildBankTabInfo(2)))"),
            phase("cancel"),
            click("GuildBankFrameDepositButton"),
            WAIT("QADepositDialog()"),
            LUA("QASetDeposit(123)"),
            CAPTURE("01-deposit-dialog"),
            LUA("local dialog=QADepositDialog(); _G[dialog:GetName()..'Button2']:Click()"),
            WAIT("not QADepositDialog()"),
            LUA("assert(GetMoney()==10000 and GetGuildBankMoney()==123456 and not QAOverdraw)"),
            phase("overdraw"),
            click("GuildBankFrameDepositButton"),
            WAIT("QADepositDialog()"),
            LUA("QASetDeposit(10001); local dialog=QADepositDialog(); _G[dialog:GetName()..'Button1']:Click()"),
            WAIT("QAOverdraw and not QADepositDialog()"),
            LUA("assert(GetMoney()==10000 and GetGuildBankMoney()==123456)"),
            CAPTURE("02-one-copper-overdraw"),
            phase("commit"),
            click("GuildBankFrameDepositButton"),
            WAIT("QADepositDialog()"),
            LUA("QASetDeposit(123); local dialog=QADepositDialog(); _G[dialog:GetName()..'Button1']:Click()"),
        ]
        frames += [
            packet("cancel-sends-no-deposit", "03EC", 0, stage="cancel"),
            packet("overdraw-sends-no-deposit", "03EC", 0, stage="overdraw"),
            packet("one-confirmed-deposit", "03EC", 1, 12, "commit"),
        ]
    else:
        stages += [CAPTURE("01-observer-before")]
        frames += [packet("observer-sends-no-deposit", "03EC", 0)]

    wallet = 9877 if member else 10000
    stages += [
        WAIT(f"GetMoney()=={wallet} and GetGuildBankMoney()==123579 and QABankMoneyEvents==1", 35 if member else 155),
        LUA(f"assert(GuildBankFrame:IsVisible() and not GetCursorInfo() and {VAULT['NO_CLOTH']})"),
        CAPTURE("03-updated-balance"),
        click("GuildBankFrameTab3"),
        WAIT("GuildBankFrame.mode=='moneylog' and GetNumGuildBankMoneyTransactions()==1"),
        WAIT("(function() local kind,name,amount=GetGuildBankMoneyTransaction(1); "
             "return kind=='deposit' and name=='Banktester' and amount==123 end)()"),
        LUA(f"print('QA_VAULT_DEPOSIT {role_name(member)} '..GetMoney()..' '..GetGuildBankMoney())"),
        # The packet cache can precede the FrameXML event that paints the row.
        WAIT("GuildBankMessageFrame:IsVisible() and GuildBankMessageFrame:GetNumMessages()==1 "
             "and GuildBankMessageFrame:GetNumLinesDisplayed()==1 "
             "and GuildBankMessageFrame:GetMessageInfo(1):find('Banktester',1,true) "
             "and GuildBankMessageFrame:GetMessageInfo(1):find(GetDenominationsFromCopper(123),1,true)"),
        CAPTURE("04-money-journal"),
    ]
    return stages, frames


def role_name(member):
    return "member" if member else "leader"


def replace(member):
    signal, seen = VAULT["signal"], VAULT["seen"]
    linen = "QABankSlot(1,14,2589,7)"
    retry = "QABankEmpty(1,14) and not GuildBankColumn1Button14Count:IsVisible()"
    if member:
        return [
            WAIT(VAULT["HIDDEN"]),
            WAIT("GuildBankColumn1Button14IconTexture:GetTexture() and "
                 "GuildBankColumn1Button14IconTexture:GetTexture()==GetGuildBankItemInfo(1,14) and "
                 "not GuildBankColumn1Button14IconTexture:GetTexture():lower():find('questionmark',1,true)"),
            LUA("""
QAVaultRepaint = GuildBankFrame_Update
QAWoolTexture = GuildBankColumn1Button14IconTexture:GetTexture()
-- Freeze the painted view before the swap, including the interval before the linen link resolves.
GuildBankFrame_Update = function() end
"""),
            SNAPSHOT("before"),
            CAPTURE("01-wool-seven"),
            phase("ready"),
            signal(VAULT["LEADER"], "replacement observer ready"),
            WAIT(linen),
            LUA("""
assert(GuildBankColumn1Button14IconTexture:GetTexture()==QAWoolTexture, 'paint changed during hold')
assert(tonumber(GuildBankColumn1Button14Count:GetText())==7)
print('QA_VAULT_REPLACE cache=2589 visible=2592 count=7')
"""),
            phase("stale"),
            click("GuildBankColumn1Button14", "RightButton"),
            pause(),
            LUA(f"assert({VAULT['NO_CLOTH']} and select(6,GetGuildBankTabInfo(1))==3 and {linen})"),
            SNAPSHOT("afterStale"),
            CAPTURE("02-held-wool-paint"),
            LUA("""
GuildBankFrame_Update=QAVaultRepaint
QAVaultRepaint=nil
GuildBankFrame_Update()
"""),
            WAIT(f"{linen} and GuildBankColumn1Button14IconTexture:GetTexture()~=QAWoolTexture"),
            CAPTURE("03-linen-seven"),
            phase("fresh"),
            click("GuildBankColumn1Button14", "RightButton"),
            WAIT(f"{retry} and GetItemCount(2589)==7 and GetItemCount(2592)==0 "
                 "and select(6,GetGuildBankTabInfo(1))==2"),
            SNAPSHOT("after"),
            CAPTURE("04-linen-withdrawn"),
        ], [
            packet("unchanged-count-stale-click-suppressed", "03E9", 0, stage="stale"),
            packet("fresh-linen-withdrawal", "03E9", 1, 25, "fresh"),
        ]
    return [
        CLICK_TAB(2),
        WAIT("QABankSlot(2,14,2589,7)"),
        CLICK_TAB(1),
        WAIT(VAULT["SUPPLIES"]),
        SNAPSHOT("before"),
        phase("ready"),
        seen("replacement observer ready"),
        phase("swap"),
        {"op": "qa_guild_sync", "action": "replace_equal_stack"},
        WAIT(linen),
        WAIT(retry, 40),
        CLICK_TAB(2),
        WAIT("QABankSlot(2,14,2592,7)"),
        SNAPSHOT("after"),
        CAPTURE("02-wool-in-reserve"),
    ], [packet("ordinary-bank-slot-swap", "03E9", 1, 26, "swap")]


def limit():
    # AzerothCore Guild.h defines GUILD_BANK_MONEY_LIMIT. Leave one copper free.
    cap = 0x7FFFFFFFFFFFF
    steps = VAULT["open_side"](VAULT["MEMBER"], VAULT["LEADER"], balance=cap - 1)
    steps += [
        LUA("""
assert(GetMoney()==10000 and GuildBankFrameDepositButton:IsEnabled()==1)
assert(ERR_GUILD_BANK_FULL and ERR_GUILD_BANK_FULL~='')
QAErrors=0
local errors = CreateFrame('Frame')
errors:RegisterEvent('UI_ERROR_MESSAGE')
errors:SetScript('OnEvent', function(_,_,msg) QAErrors=QAErrors+1; QALastError=msg end)
function QATryCopper(value)
    local dialog = assert(StaticPopup_FindVisible('GUILDBANK_DEPOSIT'))
    MoneyInputFrame_SetCopper(dialog.moneyInputFrame, value)
    assert(MoneyInputFrame_GetCopper(dialog.moneyInputFrame)==value)
    _G[dialog:GetName()..'Button1']:Click()
end
"""),
        phase("reject"),
        click("GuildBankFrameDepositButton"),
        WAIT("StaticPopup_FindVisible('GUILDBANK_DEPOSIT')"),
        LUA("QATryCopper(2)"),
        WAIT("QAErrors==1 and QALastError==ERR_GUILD_BANK_FULL", 5),
        LUA(f"assert(GetMoney()==10000 and GetGuildBankMoney()=={cap-1} and GuildBankFrame:IsVisible())"),
        CAPTURE("01-vault-full"),
        phase("retry"),
        click("GuildBankFrameDepositButton"),
        WAIT("StaticPopup_FindVisible('GUILDBANK_DEPOSIT')"),
        LUA("QATryCopper(1)"),
        WAIT(f"GetMoney()==9999 and GetGuildBankMoney()=={cap}", 5),
        {"op": "wait", "seconds": 10.1},
        LUA("assert(QAErrors==1 and GuildBankFrame:IsVisible() and QABankMoneyEvents==1)"),
        CAPTURE("02-retry-one-copper"),
        *CLOSE(),
    ]
    frames = [packet("rejected", "03EC", 1, 12, "reject"),
              packet("retry", "03EC", 1, 12, "retry")]
    return VAULT["route"](VAULT["MEMBER"], "Deposit at the guild balance cap", steps, frames)


def generate(output):
    output.mkdir(parents=True, exist_ok=True)
    (output / "cap-member.json").write_text(json.dumps(limit(), indent=2) + "\n", encoding="utf-8")
    for case in CASES:
        for role in ROLES:
            dest = output / f"{case}-{role}.json"
            dest.write_text(json.dumps(route(case, role), ensure_ascii=False, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    generate(parser.parse_args().output)
