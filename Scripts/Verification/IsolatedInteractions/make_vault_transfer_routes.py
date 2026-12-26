"""Create stock window routes for the isolated Supplies and Reserve guild fixture."""

import argparse
import json
from pathlib import Path
import runpy

HERE = Path(__file__).resolve().parent
SHARED = runpy.run_path(str(HERE / 'make_vault_deposit_routes.py'))
V = SHARED['VAULT']
LUA, WAIT, CAPTURE, CLICK, PHASE, PACKET = (
    SHARED[k] for k in ('LUA', 'WAIT', 'CAPTURE', 'click', 'phase', 'packet')
)
SLOT = 'GuildBankColumn1Button14'
EMPTY = 'GuildBankColumn1Button13'
BAG = 'ContainerFrame1Item16'
CASES = ('items', 'merge', 'room', 'bound', 'restricted', 'allowance', 'wallet', 'leader', 'restart', 'inflight')


def shift_split(button=SLOT):
    return [
        {'op': 'input_key', 'name': 'LeftShift', 'event': 'press'},
        WAIT("IsModifiedClick('SPLITSTACK') and IsShiftKeyDown()"),
        CLICK(button),
        {'op': 'input_key', 'name': 'LeftShift', 'event': 'release'},
        WAIT(f"StackSplitFrame:IsVisible() and StackSplitFrame.owner=={button} and not IsShiftKeyDown()"),
    ]


def item_steps(case):
    restricted = case == 'restricted'
    merge = case == 'merge'
    room = case == 'room'
    steps = [
        LUA(V['SHOW_BACKPACK']),
        WAIT(f"{BAG}:IsVisible() and {BAG}:GetID()==1 and not GetContainerItemLink(0,1)"),
        LUA(f"assert({V['HIDDEN']} and select(6,GetGuildBankTabInfo(1))==3)"),
        V['snapshot']('before'),
        PHASE('cancel-split'),
        *shift_split(),
        CLICK('StackSplitCancelButton'),
        WAIT('not StackSplitFrame:IsVisible() and not GetCursorInfo()'),
        LUA(f"assert({V['SUPPLIES']} and GetItemCount(2592)==0)"),
        *shift_split(),
        CLICK('StackSplitRightButton'),
        WAIT("StackSplitFrame.split==2 and tonumber(StackSplitText:GetText())==2"),
        CAPTURE('01-split-two'),
        CLICK('StackSplitOkayButton'),
        WAIT("not StackSplitFrame:IsVisible() and GetCursorInfo()"),
        LUA("assert(GetItemCount(2592)==0 and select(2,GetGuildBankItemInfo(1,14))==7)"),
    ]
    if case == 'items':
        steps += [
            WAIT("CursorHasItem() and GetCursorInfo()=='item'"),
            {'op': 'input_key', 'name': 'Escape', 'event': 'press'},
            {'op': 'input_key', 'name': 'Escape', 'event': 'release'},
            WAIT("not GetCursorInfo() and not CursorHasItem() and QABankSlot(1,14,2592,7)"),
            *shift_split(),
            CLICK('StackSplitRightButton'),
            CLICK('StackSplitOkayButton'),
            WAIT("GetCursorInfo()=='item' and not StackSplitFrame:IsVisible()"),
        ]
    steps += [
        PHASE('take-two'),
        CLICK(BAG),
        WAIT("QABankSlot(1,14,2592,5) and GetItemCount(2592)==2 and not GetCursorInfo() "
             "and GetContainerItemLink(0,1) and GetContainerItemLink(0,1):find('item:2592:',1,true) "
             "and select(6,GetGuildBankTabInfo(1))==2 and not select(3,GetGuildBankItemInfo(1,14))"),
        V['snapshot']('inBag'),
        CAPTURE('02-in-backpack'),
        PHASE('put-two'),
    ]
    if merge:
        steps += [*shift_split(BAG), CLICK('StackSplitOkayButton')]
    else:
        steps.append(CLICK(BAG))
    target = SLOT if merge else 'GuildBankColumn1Button12' if room else EMPTY
    if room:
        steps.append(WAIT("QABankSlot(1,12,2592,19)"))
    steps += [WAIT("GetCursorInfo()=='item'"), CLICK(target)]
    if restricted:
        steps += [
            V['delay'](),
            LUA("ClearCursor(); assert(QABankEmpty(1,13) and GetItemCount(2592)==2 and not GetCursorInfo())"),
            LUA("assert(not CanWithdrawGuildBankMoney() and GuildBankFrameWithdrawButton:IsEnabled()==0)"),
            LUA("WithdrawGuildBankMoney(1)"),
            V['delay'](),
            LUA("assert(GetMoney()==0 and GetGuildBankMoney()==123456 and GetGuildBankWithdrawMoney()==140)"),
        ]
    elif room:
        steps += [
            WAIT("QABankSlot(1,12,2592,20) and GetItemCount(2592)==1 and not GetCursorInfo() "
                 "and not select(3,GetGuildBankItemInfo(1,12))"),
        ]
    elif merge:
        steps += [
            WAIT("QABankEmpty(1,13) and QABankSlot(1,14,2592,6) and GetItemCount(2592)==1 "
                 "and not GetCursorInfo() and not select(3,GetGuildBankItemInfo(1,14))"),
        ]
    else:
        steps += [
            WAIT("QABankSlot(1,13,2592,2) and GetItemCount(2592)==0 and not GetContainerItemLink(0,1)"
                 " and not GetCursorInfo() and not select(3,GetGuildBankItemInfo(1,13))"),
        ]
    if room or merge:
        steps += [
            {'op': 'hover_frame', 'name': EMPTY, 'timeout': 8},
            V['delay'](),
            WAIT(f"{BAG}.count==1 and not {BAG}Count:IsVisible()"),
        ]
    steps += [
        LUA(f"assert(QABankSlot(1,14,2592,{6 if merge else 5}) and select(6,GetGuildBankTabInfo(1))==2)"),
        V['snapshot']('final'),
        CAPTURE('03-final'),
    ]
    frames = [
        PACKET('cancel-without-write', '03E9', 0, stage='cancel-split'),
        PACKET('split-to-bag', '03E9', 1, 23, 'take-two'),
        PACKET('put-to-vault', '03E9', 0 if restricted else 1, 23, 'put-two'),
        PACKET('no-cash', '03ED', 0),
    ]
    return steps, frames


def bound_steps():
    steps = [
        LUA(V['SHOW_BACKPACK']),
        WAIT(f"{BAG}:IsVisible() and {BAG}:GetID()==1 and GetItemCount(2572)==1"),
        LUA("""QAErrors=0
local f=CreateFrame('Frame')
f:RegisterEvent('UI_ERROR_MESSAGE')
f:SetScript('OnEvent',function(_,_,msg) QAErrors=QAErrors+1; QALast=msg end)
assert(select(4,GetGuildBankTabInfo(1)) and GetContainerItemLink(0,1):find('item:2572:',1,true))"""),
        PHASE('bound'),
        CLICK(BAG),
        WAIT("GetCursorInfo()=='item'"),
        CLICK(EMPTY),
        WAIT("QAErrors==1 and QALast==ERR_GUILD_BANK_BOUND_ITEM and GetCursorInfo()=='item'"),
        CAPTURE('01-bound'),
        LUA("ClearCursor()"),
        V['delay'](),
        LUA("assert(QAErrors==1 and QABankEmpty(1,13) and GetItemCount(2572)==1 and not GetCursorInfo())"),
        V['snapshot']('final'),
    ]
    return steps, [PACKET('bound-without-write', '03E9', 0)]


def dialog(amount, action='accept', deposit=False, capture=None):
    key = 'GUILDBANK_DEPOSIT' if deposit else 'GUILDBANK_WITHDRAW'
    button = 'GuildBankFrameDepositButton' if deposit else 'GuildBankFrameWithdrawButton'
    steps = [
        CLICK(button),
        WAIT(f"StaticPopup_FindVisible('{key}')"),
        LUA(f"""QABox=assert(StaticPopup_FindVisible('{key}'))
MoneyInputFrame_SetCopper(QABox.moneyInputFrame,{amount})
assert(MoneyInputFrame_GetCopper(QABox.moneyInputFrame)=={amount})"""),
    ]
    if capture:
        steps.append(CAPTURE(capture))
    if action == 'enter':
        steps += [
            LUA("_G[QABox.moneyInputFrame:GetName()..'Copper']:SetFocus()"),
            WAIT("_G[QABox.moneyInputFrame:GetName()..'Copper']:HasFocus()"),
            {'op': 'input_text', 'text': '\n'},
        ]
    else:
        number = 2 if action == 'cancel' else 1
        steps += [LUA(f"_G[QABox:GetName()..'Button{number}']:Click()")]
    return [*steps, WAIT(f"not StaticPopup_FindVisible('{key}')")]


def cash_steps(case):
    leader = case == 'leader'
    wallet = case == 'wallet'
    start = 10000 if leader else 2147483644 if wallet else 0
    limit = -1 if leader else 140
    invalid = 123457 if leader else 2 if wallet else 141
    valid = 1 if wallet else 123
    steps = [
        WAIT(f"CanWithdrawGuildBankMoney() and GetGuildBankWithdrawMoney()=={limit}"),
        WAIT('GuildBankMoneyUnlimitedLabel:IsVisible()' if leader else
             'GuildBankWithdrawMoneyFrame:IsVisible() and not GuildBankMoneyUnlimitedLabel:IsVisible()'),
        LUA(f"""assert(GetMoney()=={start} and GetGuildBankMoney()==123456)
QAErrors=0
local f=CreateFrame('Frame')
f:RegisterEvent('UI_ERROR_MESSAGE')
f:SetScript('OnEvent',function(_,_,msg) QAErrors=QAErrors+1; QALast=msg end)"""),
        PHASE('cash-cancel'),
        *dialog(valid, 'cancel', capture='01-withdraw'),
        LUA('assert(QAErrors==0)'),
        PHASE('cash-excess'),
        *dialog(invalid),
        WAIT('QAErrors==1 and QALast and QALast~=""'),
        LUA(f"assert(GetMoney()=={start} and GetGuildBankMoney()==123456 and GuildBankFrame:IsVisible())"),
        CAPTURE('02-refused'),
        PHASE('cash-accept'),
        *dialog(valid, 'enter' if leader else 'accept'),
        WAIT(f"GetMoney()=={start+valid} and GetGuildBankMoney()=={123456-valid} "
             f"and GetGuildBankWithdrawMoney()=={-1 if leader else limit-valid} and QABankMoneyEvents==1"),
        LUA("assert(QAErrors==1 and not GetCursorInfo())"),
        CAPTURE('03-paid'),
    ]
    frames = [
        PACKET('cash-cancel', '03ED', 0, stage='cash-cancel'),
        PACKET('cash-refused', '03ED', 0, stage='cash-excess'),
        PACKET('cash-confirmed', '03ED', 1, 12, 'cash-accept'),
    ]
    if leader:
        steps += [
            PHASE('return'),
            *dialog(valid, 'enter', True),
            WAIT(f"GetMoney()=={start} and GetGuildBankMoney()==123456 and QABankMoneyEvents==2"),
        ]
        frames.append(PACKET('deposit-enter', '03EC', 1, 12, 'return'))
    if case == 'allowance':
        steps += [
            PHASE('cash-remainder'),
            *dialog(17),
            WAIT("GetMoney()==140 and GetGuildBankMoney()==123316 and GetGuildBankWithdrawMoney()==0"),
        ]
        frames.append(PACKET('cash-last-17', '03ED', 1, 12, 'cash-remainder'))
    rows = 1 if wallet else 2
    steps += [
        CLICK('GuildBankFrameTab3'),
        WAIT(f"GuildBankFrame.mode=='moneylog' and GetNumGuildBankMoneyTransactions()=={rows} "
             f"and GuildBankMessageFrame:GetNumMessages()=={rows} and GuildBankMessageFrame:GetNumLinesDisplayed()=={rows}"),
        LUA("assert(QAErrors==1 and GuildBankFrame:IsVisible())"),
        CAPTURE('04-money-log'),
    ]
    return steps, frames


def restart_route():
    """Reconnect to the same database after spending the daily allowance and restarting worldserver."""
    steps = [
        *V['OPEN'](V['MEMBER'], False, V['ENTRY'], can_withdraw=True),
        WAIT('GetGuildBankMoney()==123316 and GetMoney()==140 and GuildBankWithdrawMoneyFrame:IsVisible()'),
        CLICK('GuildBankFrameTab3'),
        WAIT("GuildBankFrame.mode=='moneylog' and GetNumGuildBankMoneyTransactions()==2 "
             "and GuildBankMessageFrame:GetNumMessages()==2 and GuildBankMessageFrame:GetNumLinesDisplayed()==2"),
        LUA("""assert(GetGuildBankWithdrawMoney()==0 and CanWithdrawGuildBankMoney())
QAErrors=0
local frame=CreateFrame('Frame')
frame:RegisterEvent('UI_ERROR_MESSAGE')
frame:SetScript('OnEvent',function() QAErrors=QAErrors+1 end)
WithdrawGuildBankMoney(1)"""),
        WAIT('QAErrors==1 and GetGuildBankWithdrawMoney()==0 and GetGuildBankMoney()==123316 and GetMoney()==140'),
        CAPTURE('01-after-restart'),
        *V['CLOSE'](),
    ]
    return V['route'](V['MEMBER'], 'Spent allowance after world restart', steps, [PACKET('no-cash', '03ED', 0)])


def inflight_route():
    """Both tabs have seven cloth. Change the type while the original withdrawal is in flight."""
    steps = [
        *V['OPEN'](V['LEADER'], True, V['ENTRY']),
        V['CLICK'](2),
        WAIT("QABankSlot(2,14,2589,7) and " + V['NO_CLOTH']),
        V['snapshot']('before'),
        LUA("""QAVaultErrors = {}
local listener = CreateFrame('Frame')
listener:RegisterEvent('UI_ERROR_MESSAGE')
listener:SetScript('OnEvent', function(_, _, message) table.insert(QAVaultErrors, message) end)"""),
        PHASE('swap'),
        {'op': 'qa_guild_sync', 'action': 'swap_then_withdraw_reserve'},
        WAIT("QABankSlot(2,14,2592,7)"),
        V['CLICK'](1),
        WAIT("QABankSlot(1,14,2589,7)"),
        V['CLICK'](2),
        WAIT("QABankSlot(2,14,2592,7)"),
        LUA(V['SHOW_BACKPACK']),
        WAIT("ContainerFrame1:IsVisible() and not GetCursorInfo() and " + V['NO_CLOTH']),
        WAIT("QABankSlot(2,14,2592,7) and not select(3,GetGuildBankItemInfo(2,14))", 6),
        WAIT("#QAVaultErrors==1 and QAVaultErrors[1]==ERR_ITEM_NOT_FOUND"),
        V['snapshot']('after'),
        CAPTURE('01-wool-remains'),
        *V['CLOSE'](),
    ]
    frames = [
        PACKET('exchange-seven', '03E9', 1, 26, 'swap'),
        PACKET('original-withdrawal', '03E9', 1, 25, 'swap'),
    ]
    return V['route'](V['LEADER'], 'Withdrawal overlapping a same-count swap', steps, frames)


def route(case):
    if case == 'inflight':
        return inflight_route()
    if case == 'restart':
        return restart_route()
    leader = case == 'leader'
    name = V['LEADER'] if leader else V['MEMBER']
    cash = case in ('wallet', 'allowance', 'leader')
    opening = V['OPEN'](name, leader, V['ENTRY'], can_withdraw=cash)
    if case == 'bound':
        steps, frames = bound_steps()
    elif cash:
        steps, frames = cash_steps(case)
    else:
        steps, frames = item_steps(case)
    return V['route'](name, f'Guild bank controls, {case}', [*opening, *steps, *V["CLOSE"]()], frames)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    for case in CASES:
        (args.output / f'{case}.json').write_text(json.dumps(route(case), indent=2) + '\n', encoding='utf-8')
