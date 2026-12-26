"""Generate ordinary-click routes for within-vault item transfers."""

import argparse
import json
from pathlib import Path
import runpy

HERE = Path(__file__).resolve().parent
SHARED = runpy.run_path(str(HERE / 'make_vault_transfer_routes.py'))
V = SHARED['V']
LUA, WAIT, CAPTURE, CLICK, PHASE, PACKET = (
    SHARED[key] for key in ('LUA', 'WAIT', 'CAPTURE', 'CLICK', 'PHASE', 'PACKET')
)
SHIFT_SPLIT = SHARED['shift_split']
CASES = ('slot-local', 'slot-cross', 'slot-denied')

READ_SLOTS = """
function QASlotData(tab,slot,item,count)
    local icon,n = GetGuildBankItemInfo(tab,slot)
    local link = GetGuildBankItemLink(tab,slot)
    if item == 0 then return not icon and not link and n == 0 end
    return icon and n == count and link and link:find('item:'..item..':',1,true)
end
function QASlot(tab,slot,item,count)
    if not GuildBankFrame:IsVisible() or GuildBankFrame.mode ~= 'bank' or GetCurrentGuildBankTab() ~= tab
        or not QASlotData(tab,slot,item,count) or select(3,GetGuildBankItemInfo(tab,slot)) then return false end
    local label = _G['GuildBankColumn1Button'..slot..'Count']
    if count > 1 then return label:IsVisible() and tonumber(label:GetText()) == count end
    return not label:IsVisible()
end
QASlotErrors = 0
local errors = CreateFrame('Frame')
errors:RegisterEvent('UI_ERROR_MESSAGE')
errors:SetScript('OnEvent',function(_,_,msg) QASlotErrors = QASlotErrors+1; QASlotError=msg end)
""".strip()


def slot(index):
    return CLICK(f'GuildBankColumn1Button{index}')


def tab(index):
    return CLICK(f'GuildBankTab{index}Button')


def escape():
    return [{'op': 'input_key', 'name': 'Escape', 'event': event} for event in ('press', 'release')]


def split(index, two=False):
    steps = SHIFT_SPLIT(f'GuildBankColumn1Button{index}')
    if two:
        steps += [CLICK('StackSplitRightButton'), WAIT('StackSplitFrame.split==2')]
    return [*steps, CLICK('StackSplitOkayButton'), WAIT("GetCursorInfo()=='item' and not StackSplitFrame:IsVisible()")]


def writes(stage, count):
    return PACKET(stage, '03E9', count, 26 if count else None, stage)


def local_slots():
    steps = [
        WAIT('select(4,GetGuildBankTabInfo(1)) and select(6,GetGuildBankTabInfo(1))==0 and QASlot(1,12,2592,19)'),
        PHASE('slot-cancel'),
        *SHIFT_SPLIT(), CLICK('StackSplitCancelButton'),
        WAIT('not StackSplitFrame:IsVisible() and not GetCursorInfo()'),
        slot(14), WAIT("GetCursorInfo()=='item' and select(3,GetGuildBankItemInfo(1,14))"),
        *escape(), WAIT('not GetCursorInfo() and QASlot(1,14,2592,7) and QASlot(1,13,0,0)'),
        PHASE('slot-split'),
        *split(14, two=True), CAPTURE('01-held-split'), slot(13),
        WAIT('not GetCursorInfo() and QASlot(1,14,2592,5) and QASlot(1,13,2592,2)'),
        PHASE('slot-merge'),
        LUA("QASlotRepaint=GuildBankFrame_Update; GuildBankFrame_Update=function() end"),
        slot(13), WAIT("GetCursorInfo()=='item'"), slot(12),
        WAIT('not GetCursorInfo() and QASlotData(1,12,2592,20) and QASlotData(1,13,2592,1) '
             'and tonumber(GuildBankColumn1Button13Count:GetText())==2'),
        PHASE('slot-stale'),
        slot(13), V['delay'](),
        LUA("assert(not GetCursorInfo() and QASlotErrors==0 and QASlotData(1,13,2592,1))"),
        CAPTURE('02-stale-paint'),
        LUA('GuildBankFrame_Update=QASlotRepaint; GuildBankFrame_Update()'),
        WAIT('QASlot(1,12,2592,20) and QASlot(1,13,2592,1)'),
        slot(13), WAIT("GetCursorInfo()=='item'"), slot(13), WAIT('not GetCursorInfo()'),
        PHASE('slot-whole'),
        slot(14), WAIT("GetCursorInfo()=='item'"), slot(11),
        WAIT('not GetCursorInfo() and QASlot(1,11,2592,5) and QASlot(1,12,2592,20) and QASlot(1,13,2592,1) '
             'and QASlot(1,14,0,0) and select(6,GetGuildBankTabInfo(1))==0'),
        CAPTURE('03-final-supplies'),
        LUA("assert(QASlotErrors==0 and GetItemCount(2592)==0 and QABankOpened==1 and QABankClosed==0)"),
    ]
    return steps, [writes(f'slot-{stage}', count) for stage, count in (
        ('cancel', 0), ('split', 1), ('merge', 1), ('stale', 0), ('whole', 1))]


def cross_slots():
    steps = [
        WAIT('select(4,GetGuildBankTabInfo(1)) and select(6,GetGuildBankTabInfo(1))==3 '
             'and select(4,GetGuildBankTabInfo(2))'),
        PHASE('slot-outbound'),
        slot(14), WAIT("GetCursorInfo()=='item'"), tab(2),
        WAIT("QASlot(2,14,2589,11) and QASlot(2,13,0,0) and GetCursorInfo()=='item'"),
        slot(13), WAIT('not GetCursorInfo() and QASlot(2,13,2592,7) and QASlotData(1,14,0,0) '
                       'and select(6,GetGuildBankTabInfo(1))==2 and select(6,GetGuildBankTabInfo(2))==3'),
        PHASE('slot-partial-refused'),
        *split(13), slot(14),
        WAIT("QASlotErrors==1 and QASlotError==ERR_CANT_STACK and GetCursorInfo()=='item'"),
        *escape(), WAIT('not GetCursorInfo() and QASlot(2,13,2592,7) and QASlot(2,14,2589,11)'),
        PHASE('slot-return'),
        slot(14), WAIT("GetCursorInfo()=='item'"), tab(1),
        WAIT("QASlot(1,14,0,0) and GetCursorInfo()=='item'"), V['delay'](), slot(14),
        WAIT('not GetCursorInfo() and QASlot(1,14,2589,11) and QASlotData(2,14,0,0) '
             'and select(6,GetGuildBankTabInfo(1))==2 and select(6,GetGuildBankTabInfo(2))==2'),
        PHASE('slot-exchange'),
        tab(2), WAIT('QASlot(2,13,2592,7)'), V['delay'](), slot(13), WAIT("GetCursorInfo()=='item'"), tab(1),
        WAIT("QASlot(1,14,2589,11) and GetCursorInfo()=='item'"), V['delay'](), slot(14),
        WAIT('not GetCursorInfo() and QASlot(1,14,2592,7) and QASlotData(2,13,2589,11) '
             'and select(6,GetGuildBankTabInfo(1))==1 and select(6,GetGuildBankTabInfo(2))==1'),
        CAPTURE('01-exchange-supplies'),
        tab(2), WAIT('QASlot(2,13,2589,11) and QASlot(2,14,0,0)'),
        CAPTURE('02-exchange-reserve'),
        LUA("assert(QASlotErrors==1 and GetItemCount(2589)==0 and GetItemCount(2592)==0 and QABankOpened==1 and QABankClosed==0)"),
    ]
    return steps, [writes(f'slot-{stage}', count) for stage, count in (
        ('outbound', 1), ('partial-refused', 0), ('return', 1), ('exchange', 1))]


def denied_slots():
    steps = [
        WAIT('select(4,GetGuildBankTabInfo(1)) and select(3,GetGuildBankTabInfo(2)) '
             'and not select(4,GetGuildBankTabInfo(2))'),
        PHASE('slot-permission'),
        slot(14), WAIT("GetCursorInfo()=='item'"), tab(2),
        WAIT("QASlot(2,14,2589,11) and QASlot(2,13,0,0) and GetCursorInfo()=='item'"), slot(13),
        WAIT("QASlotErrors==1 and QASlotError==ERR_GUILD_PERMISSIONS and GetCursorInfo()=='item'"),
        CAPTURE('01-read-only-reserve'),
        *escape(), WAIT('not GetCursorInfo() and QASlot(2,13,0,0) and QASlot(2,14,2589,11)'),
        tab(1), WAIT('QASlot(1,14,2592,7) and QASlot(1,13,0,0)'),
        LUA("assert(QASlotErrors==1 and GetItemCount(2592)==0 and QABankOpened==1 and QABankClosed==0 "
            "and select(6,GetGuildBankTabInfo(1))==3 and select(6,GetGuildBankTabInfo(2))==3)"),
    ]
    return steps, [writes('slot-permission', 0)]


def route(case):
    build = {'slot-local': local_slots, 'slot-cross': cross_slots, 'slot-denied': denied_slots}[case]
    steps, frames = build()
    expected_writes = 0 if case == 'slot-denied' else 3
    frames += [PACKET('total-vault-slot-writes', '03E9', expected_writes, 26 if expected_writes else None)]
    opening = V['OPEN'](V['MEMBER'], False, V['ENTRY'])
    return V['route'](V['MEMBER'], f'Guild bank controls, {case}', [*opening, LUA(READ_SLOTS), *steps, *V["CLOSE"]()], frames)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    for case in CASES:
        (args.output / f'{case}.json').write_text(json.dumps(route(case), indent=2) + '\n', encoding='utf-8')
