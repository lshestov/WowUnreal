"""Generate isolated FrameXML routes for buying guild bank tabs and editing their details.

Run leader then member on the same guild. Start with two tabs and 123456 copper
in the bank. Bankkeeper holds 5010000 and Banktester holds 10010000 copper.
Supplies has the note in SUPPLIES_NOTE and rank 4 has view-only access.
After the leader logs out, the member can read the third tab if granted view-only
access on database TabId 2. Otherwise the route reads Supplies.

Reset before edit-first; it uses the original two tabs and Bankkeeper's original
10000 copper. Reset before first-purchase; it uses zero tabs, no bank item or rank
tab rows, and 1010000 copper on Bankkeeper. Use the default AzerothCore tab prices.
"""

import argparse
import json
import runpy
from pathlib import Path

HERE = Path(__file__).resolve().parent
SHARED = HERE / "make_vault_deposit_routes.py"
HELPERS = runpy.run_path(str(SHARED))
V = HELPERS["VAULT"]
LUA, WAIT, CAPTURE, CLICK = (HELPERS[key] for key in ("LUA", "WAIT", "CAPTURE", "click"))
FRAME = V["frame"]

BANK_COPPER = 123456
MEMBER_COPPER = 10010000
SUPPLIES_NOTE = "Общий запас для рейда."
THIRD_NAME = "Резерв"
THIRD_NOTE = "Запас для рейда: ткань и зелья."
FIRST_NAME = "Припасы"
FIRST_NOTE = "Проверьте запас перед рейдом."
BUY_DIALOG = "StaticPopup_FindVisible('CONFIRM_BUY_GUILDBANK_TAB')"
NOTE_BOX = "GuildBankTabInfoEditBox"


def quoted(value):
    return json.dumps(value, ensure_ascii=False)


def phase(name):
    return LUA(f"print('QA_MOVE vaultint-admin-{name}')")


def vault_click():
    entry = V["ENTRY"]
    return [
        {"op": "frame_camera_target", "gameObjectEntry": entry, "minYards": 0.1, "maxYards": 5,
         "distance": 250, "timeout": 13},
        {"op": "wait", "seconds": 0.4},
        {"op": "click_world_object", "entry": entry, "nativeMouse": True, "timeout": 11},
    ]


def open_bank(character, tabs, copper):
    leader = character == V["LEADER"]
    rank = 0 if leader else 4
    return [
        {"op": "wait_world", "timeout": 140},
        {"op": "wait_floor", "timeout": 60},
        WAIT(f"IsInGuild() and GetNumGuildBankTabs()=={tabs} and GetMoney()=={copper}"),
        LUA(f"""assert(UnitName('player') == '{character}' and not UnitIsDead('player'))
local guild, _, rank = GetGuildInfo('player')
assert(guild=='Vault Packet QA' and rank=={rank})
QAAdminOpens, QAAdminCloses = 0, 0
local events = CreateFrame('Frame')
events:RegisterEvent('GUILDBANKFRAME_OPENED')
events:RegisterEvent('GUILDBANKFRAME_CLOSED')
events:SetScript('OnEvent', function(_, event)
    if event=='GUILDBANKFRAME_OPENED' then QAAdminOpens=QAAdminOpens+1
    else QAAdminCloses=QAAdminCloses+1 end
end)"""),
        phase("open"),
        *vault_click(),
        WAIT(f"GuildBankFrame and GuildBankFrame:IsVisible() and GetNumGuildBankTabs()=={tabs} "
             f"and GuildBankMoneyFrame.staticMoney=={BANK_COPPER} and QAAdminOpens==1"),
        LUA(f"assert(GetMoney()=={copper} and GetGuildBankMoney()=={BANK_COPPER})"),
    ]


def close_bank():
    return [
        LUA("CloseGuildBankFrame()"),
        WAIT("not GuildBankFrame:IsVisible() and GetGuildBankMoney()==0 and not GetGuildBankText(1) "
             "and not GetGuildBankText(3)"),
    ]


def purchase(tab, cost, wallet):
    return [
        WAIT(f"GuildBankTab{tab}Button:IsVisible() and GuildBankTab{tab}Button.tooltip==BUY_GUILDBANK_TAB"),
        # With zero purchased tabs FrameXML already selects the first purchase tab.
        *([CLICK(f"GuildBankTab{tab}Button")] if tab > 1 else []),
        WAIT(f"GuildBankFrameBuyInfo:IsVisible() and GuildBankFramePurchaseButton:IsEnabled()==1 "
             f"and GetGuildBankTabCost()=={cost} and GuildBankFrameTabCostMoneyFrame.staticMoney=={cost}"),
        CAPTURE("01-tab-price"),
        phase("buy-cancel"),
        CLICK("GuildBankFramePurchaseButton"),
        WAIT(BUY_DIALOG),
        LUA(f"""local dialog=assert({BUY_DIALOG})
assert(dialog.guildBankPurchaseTab=={tab} and dialog.guildBankPurchaseCost=={cost})
assert(dialog.moneyFrame.staticMoney=={cost})
_G[dialog:GetName()..'Button2']:Click()"""),
        WAIT(f"not {BUY_DIALOG} and GetNumGuildBankTabs()=={tab-1} and GetMoney()=={wallet}"),
        phase("buy"),
        CLICK("GuildBankFramePurchaseButton"),
        WAIT(BUY_DIALOG),
        CAPTURE("02-confirm-purchase"),
        LUA(f"local dialog=assert({BUY_DIALOG}); _G[dialog:GetName()..'Button1']:Click()"),
        WAIT(f"not {BUY_DIALOG} and GetNumGuildBankTabs()=={tab} and GetMoney()=={wallet-cost} "
             f"and GetGuildBankMoney()=={BANK_COPPER} and select(3,GetGuildBankTabInfo({tab}))"),
        WAIT(f"GuildBankTab{tab}Button:IsEnabled()==1 and not GuildBankFrameBuyInfo:IsVisible() "
             f"and GuildBankMoneyFrame.staticMoney=={BANK_COPPER}"),
        CAPTURE("03-purchased-tab"),
    ]


def type_text(frame, value):
    return [
        LUA(f"{frame}:SetFocus(); {frame}:HighlightText()"),
        WAIT(f"{frame}:HasFocus()"),
        {"op": "input_text", "text": value},
        WAIT(f"{frame}:GetText()=={quoted(value)}"),
    ]


def edit_metadata(tab, name, cancel=False):
    finish = "GuildBankPopupCancelButton" if cancel else "GuildBankPopupOkayButton"
    return [
        phase("rename-cancel" if cancel else "rename"),
        LUA(f"QAOriginalName, QAOriginalIcon = GetGuildBankTabInfo({tab})"),
        CLICK(f"GuildBankTab{tab}Button", "RightButton"),
        WAIT(f"GetCurrentGuildBankTab()=={tab} and GuildBankPopupFrame:IsVisible()"),
        *type_text("GuildBankPopupEditBox", name),
        WAIT("GuildBankPopupButton2:IsVisible() and GetMacroItemIconInfo(2) "
             "and FauxScrollFrame_GetOffset(GuildBankPopupScrollFrame)==0"),
        LUA("QAAdminIcon=GetMacroItemIconInfo(2); assert(QAAdminIcon~=QAOriginalIcon)"),
        CLICK("GuildBankPopupButton2"),
        WAIT("GuildBankPopupFrame.selectedIcon==2 and GuildBankPopupButton2:GetChecked()"),
        CAPTURE("04-cancel-draft" if cancel else "04-name-and-icon"),
        CLICK(finish),
        WAIT("not GuildBankPopupFrame:IsVisible()"),
        WAIT(f"GetGuildBankTabInfo({tab})==QAOriginalName and select(2,GetGuildBankTabInfo({tab}))==QAOriginalIcon"
             if cancel else
             f"GetGuildBankTabInfo({tab})=={quoted(name)} and select(2,GetGuildBankTabInfo({tab}))==QAAdminIcon "
             f"and GuildBankTabTitle:GetText()=={quoted(name)} "
             f"and GuildBankTab{tab}ButtonIconTexture:GetTexture()==QAAdminIcon"),
    ]


def read_note(tab, text):
    expected = quoted(text)
    return [
        CLICK("GuildBankFrameTab4"),
        WAIT(f"GuildBankFrame.mode=='tabinfo' and GuildBankInfo:IsVisible() and GetCurrentGuildBankTab()=={tab} "
             f"and GetGuildBankText({tab})=={expected} and {NOTE_BOX}:GetText()=={expected}"),
    ]


def write_note(tab, old_text, new_text):
    return [
        *read_note(tab, old_text),
        WAIT(f"CanEditGuildTabInfo({tab}) and GuildBankInfoSaveButton:IsVisible()"),
        phase("note-unchanged"),
        CLICK("GuildBankInfoSaveButton"),
        *type_text(NOTE_BOX, new_text),
        phase("save-note"),
        CLICK("GuildBankInfoSaveButton"),
        WAIT(f"GetGuildBankText({tab})=={quoted(new_text)} and {NOTE_BOX}:GetText()=={quoted(new_text)}"),
        CAPTURE("05-saved-note"),
    ]


def recheck_metadata(tab, tab_count, name, note, copper):
    return [
        *close_bank(),
        phase("reopen"),
        *vault_click(),
        WAIT(f"GuildBankFrame:IsVisible() and QAAdminOpens==2 and QAAdminCloses==1 "
             f"and GetNumGuildBankTabs()=={tab_count} and GetMoney()=={copper}"),
        WAIT(f"GuildBankTab{tab}Button:IsVisible() and GuildBankTab{tab}Button:IsEnabled()==1"),
        CLICK(f"GuildBankTab{tab}Button"),
        WAIT(f"GetCurrentGuildBankTab()=={tab} and GetGuildBankTabInfo({tab})=={quoted(name)} "
             f"and select(2,GetGuildBankTabInfo({tab}))==QAAdminIcon "
             f"and GuildBankTab{tab}ButtonIconTexture:GetTexture()==QAAdminIcon "
             f"and GuildBankMoneyFrame.staticMoney=={BANK_COPPER}"),
        LUA(f"print('QA_BANK_ADMIN tab={tab} icon='..QAAdminIcon)"),
        phase("read-after-reopen"),
        *read_note(tab, note),
        CAPTURE("06-reopened-note"),
    ]


def no_other_writes(expected):
    return [
        FRAME(f"no-write-{opcode}", "tx", opcode, 0)
        for opcode in ("03E9", "03EA", "03EB", "03EC", "03ED", "040B", "0231")
        if opcode not in expected
    ]


def metadata_frames(note):
    text_size = len(note.encode("utf-8")) + 2
    return [
        FRAME("rename-and-icon-once", "tx", "03EB", 1),
        FRAME("save-utf8-note-once", "tx", "040B", 1),
        FRAME("unchanged-note-does-not-write", "tx", "040B", 0, stage="admin-note-unchanged"),
        FRAME("utf8-note-size", "tx", "040B", 1, text_size, "admin-save-note"),
        FRAME("fresh-note-read", "tx", "040A", 1, 1, "admin-read-after-reopen"),
        FRAME("fresh-note-reply", "rx", "040A", 1, text_size, "admin-read-after-reopen"),
        FRAME("reopen-vault-packet", "tx", "03E6", 1, 9, "admin-reopen"),
    ]


def purchase_frames():
    return [
        FRAME("purchase-cancelled", "tx", "03EA", 0, stage="admin-buy-cancel"),
        FRAME("purchase-once", "tx", "03EA", 1),
        FRAME("purchase-size", "tx", "03EA", 1, 9, "admin-buy"),
    ]


def leader():
    character = V["LEADER"]
    steps = [
        *open_bank(character, 2, 5010000),
        *purchase(3, 5000000, 5010000),
        *edit_metadata(3, THIRD_NAME),
        *write_note(3, "", THIRD_NOTE),
        *recheck_metadata(3, 3, THIRD_NAME, THIRD_NOTE, 10000),
        *close_bank(),
    ]
    frames = [*purchase_frames(), *metadata_frames(THIRD_NOTE), *no_other_writes({"03EA", "03EB", "040B"})]
    return V["route"](character, "Buy the third guild bank tab, then edit and reopen it", steps, frames)


def edit_first():
    character = V["LEADER"]
    steps = [
        *open_bank(character, 2, 10000),
        *edit_metadata(1, "Черновик", cancel=True),
        *edit_metadata(1, FIRST_NAME),
        *write_note(1, SUPPLIES_NOTE, FIRST_NOTE),
        *recheck_metadata(1, 2, FIRST_NAME, FIRST_NOTE, 10000),
        *close_bank(),
    ]
    frames = [
        *metadata_frames(FIRST_NOTE),
        FRAME("cancel-keeps-tab-metadata", "tx", "03EB", 0, stage="admin-rename-cancel"),
        *no_other_writes({"03EB", "040B"}),
    ]
    return V["route"](character, "Cancel a draft then edit and reopen the first tab", steps, frames)


def first_purchase():
    character = V["LEADER"]
    steps = [
        *open_bank(character, 0, 1010000),
        LUA("assert(not select(3,GetGuildBankTabInfo(1)) and GuildBankFrameTab4:IsEnabled()==0)"),
        *purchase(1, 1000000, 1010000),
        *close_bank(),
        phase("reopen"),
        *vault_click(),
        WAIT("GuildBankFrame:IsVisible() and QAAdminOpens==2 and QAAdminCloses==1 "
             "and GetNumGuildBankTabs()==1 and GetMoney()==10000 and select(3,GetGuildBankTabInfo(1))"),
        *read_note(1, ""),
        CAPTURE("04-first-tab-reopened"),
        *close_bank(),
    ]
    frames = [*purchase_frames(), *no_other_writes({"03EA"})]
    return V["route"](character, "Buy the first tab from an empty guild bank", steps, frames)


def note_editor():
    # A member can have UPDATE_TEXT without DEPOSIT or permission to rename a tab.
    steps = [
        *open_bank(V["MEMBER"], 2, 0),
        LUA("""assert(CanEditGuildTabInfo(1) and not CanEditGuildTabInfo(2))
assert(not select(4, GetGuildBankTabInfo(1)))
assert(not SetGuildBankTabInfo(1, 'Altered', 2))
assert(not SetGuildBankText(2, 'Hidden'))"""),
        *write_note(1, SUPPLIES_NOTE, FIRST_NOTE),
        phase("erase"),
        LUA(f"{NOTE_BOX}:SetFocus(); {NOTE_BOX}:HighlightText()"),
        {"op": "input_key", "name": "Delete", "event": "press", "slate": True},
        {"op": "input_key", "name": "Delete", "event": "release", "slate": True},
        WAIT(f"{NOTE_BOX}:GetText()==''"),
        CLICK("GuildBankInfoSaveButton"),
        WAIT("GetGuildBankText(1)==''"),
        *close_bank(),
        phase("reopen"),
        *vault_click(),
        WAIT("GuildBankFrame:IsVisible() and QAAdminOpens==2 and GetNumGuildBankTabs()==2"),
        *read_note(1, ""),
        CAPTURE("06-cleared-note"),
        *close_bank(),
    ]
    frames = [
        FRAME("new-note-and-erase", "tx", "040B", 2),
        FRAME("save-utf8-note", "tx", "040B", 1, len(FIRST_NOTE.encode()) + 2, "admin-save-note"),
        FRAME("erase-note", "tx", "040B", 1, 2, "admin-erase"),
        FRAME("read-empty-after-reopen", "rx", "040A", 1, 2, "admin-reopen"),
        *no_other_writes({"040B"}),
    ]
    return V["route"](V["MEMBER"], "Edit and erase a note as a non-leader with UPDATE_TEXT", steps, frames)


def short_funds():
    steps = [
        *open_bank(V["LEADER"], 2, 4999999),
        WAIT("GuildBankTab3Button:IsVisible()"),
        CLICK("GuildBankTab3Button"),
        WAIT("GuildBankFrameBuyInfo:IsVisible() and GuildBankFramePurchaseButton:IsEnabled()==0 "
             "and GetGuildBankTabCost()==5000000 and GuildBankFrameTabCostMoneyFrame.staticMoney==5000000"),
        LUA("assert(not WowCanBuyGuildBankTab()); BuyGuildBankTab()"),
        V["delay"](),
        LUA("assert(GetNumGuildBankTabs()==2 and GetMoney()==4999999 and GetGuildBankMoney()==123456)"),
        CAPTURE("01-insufficient-funds"),
        *close_bank(),
    ]
    return V["route"](V["LEADER"], "Stop a purchase one copper below the third tab price", steps, no_other_writes(set()))


def full_bank():
    costs = (1000000, 2500000, 5000000, 10000000, 25000000, 50000000)
    wallet = sum(costs)
    steps = open_bank(V["LEADER"], 0, wallet)
    for tab, cost in enumerate(costs, 1):
        for step in purchase(tab, cost, wallet):
            if step["op"] == "capture":
                if tab not in (1, 6):
                    continue
                step = {key: f"tab{tab}-{value}" if key in ("label", "name", "file") else value
                        for key, value in step.items()}
            steps.append(step)
        wallet -= cost
    steps += [
        LUA("assert(not GetGuildBankTabCost() and not WowCanBuyGuildBankTab()); BuyGuildBankTab()"),
        *close_bank(), phase("reopen"), *vault_click(),
        WAIT("GuildBankFrame:IsVisible() and QAAdminOpens==2 and GetNumGuildBankTabs()==6 "
             "and GetMoney()==0 and GetGuildBankMoney()==123456 and not GetGuildBankTabCost()"),
        CLICK("GuildBankTab6Button"),
        WAIT("GetCurrentGuildBankTab()==6 and not GuildBankFrameBuyInfo:IsVisible()"),
        CAPTURE("07-full-bank"),
        *close_bank(),
    ]
    frames = [FRAME("six-purchases", "tx", "03EA", 6, 9), *no_other_writes({"03EA"})]
    return V["route"](V["LEADER"], "Buy all six tabs with exact funds, then reopen the last tab", steps, frames)


def member():
    character = V["MEMBER"]
    steps = [
        *open_bank(character, 3, MEMBER_COPPER),
        WAIT(f"GetGuildBankTabInfo(3)=={quoted(THIRD_NAME)} and select(3,GetGuildBankTabInfo(1))"),
        LUA(f"""QAReadTab=select(3,GetGuildBankTabInfo(3)) and 3 or 1
QAExpectedNote=QAReadTab==3 and {quoted(THIRD_NOTE)} or {quoted(SUPPLIES_NOTE)}
assert(not CanEditGuildTabInfo(1) and not CanEditGuildTabInfo(QAReadTab))
assert(not GuildBankTab4:IsVisible() and not WowCanBuyGuildBankTab())
assert(GetGuildBankTabCost()==10000000 and GetMoney()=={MEMBER_COPPER})
assert(not GuildBankFramePurchaseButton:IsVisible())
GuildBankTab1Button:Click('RightButton')
assert(not GuildBankPopupFrame:IsVisible())
_G['GuildBankTab'..QAReadTab..'Button']:Click('RightButton')
assert(not GuildBankPopupFrame:IsVisible())"""),
        phase("member-read"),
        CLICK("GuildBankFrameTab4"),
        WAIT(f"GuildBankFrame.mode=='tabinfo' and GetCurrentGuildBankTab()==QAReadTab "
             f"and GetGuildBankText(QAReadTab)==QAExpectedNote and {NOTE_BOX}:GetText()==QAExpectedNote "
             "and not GuildBankInfoSaveButton:IsVisible()"),
        CAPTURE("01-member-read-only"),
        phase("member-denials"),
        LUA(f"""GuildBankInfoScrollFrame:GetScript('OnMouseDown')(GuildBankInfoScrollFrame)
assert(not {NOTE_BOX}:HasFocus())
assert(not SetGuildBankTabInfo(QAReadTab, 'Altered', 2))
assert(not SetGuildBankText(QAReadTab, 'Altered'))
if QAReadTab~=1 then
    assert(not SetGuildBankTabInfo(1, 'Altered', 2) and not SetGuildBankText(1, 'Altered'))
else
    QueryGuildBankText(3)
    assert(not GetGuildBankText(3))
end
BuyGuildBankTab()
assert(not {BUY_DIALOG})"""),
        V["delay"](),
        LUA(f"""assert(GetNumGuildBankTabs()==3 and GetMoney()=={MEMBER_COPPER} and GetGuildBankMoney()=={BANK_COPPER})
assert(GetGuildBankTabInfo(3)=={quoted(THIRD_NAME)} and GetGuildBankTabInfo(1)=='Supplies')
assert(GetGuildBankText(QAReadTab)==QAExpectedNote and {NOTE_BOX}:GetText()==QAExpectedNote)
print('QA_BANK_ADMIN member-read-tab='..QAReadTab)"""),
        *close_bank(),
    ]
    frames = [
        FRAME("one-authorized-note-read", "tx", "040A", 1, 1, "admin-member-read"),
        FRAME("one-authorized-note-reply", "rx", "040A", 1, stage="admin-member-read"),
        FRAME("no-extra-note-read", "tx", "040A", 0, stage="admin-member-denials"),
        *no_other_writes(set()),
    ]
    return V["route"](character, "Read notes as a member with no guild bank administration rights", steps, frames)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    output = parser.parse_args().output
    output.mkdir(parents=True, exist_ok=True)
    for make_route in (leader, member, edit_first, first_purchase, full_bank, short_funds, note_editor):
        destination = output / (make_route.__name__.replace("_", "-") + ".json")
        destination.write_text(json.dumps(make_route(), ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
