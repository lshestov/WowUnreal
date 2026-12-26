"""Generate vault repaint and stale stack split routes using the stock UI."""

import argparse
import json
from pathlib import Path
import runpy

SHARED = runpy.run_path(str(Path(__file__).resolve().with_name('make_vault_slot_routes.py')))
V, LUA, WAIT, CAPTURE, CLICK, PHASE, PACKET = (
    SHARED[key] for key in ('V', 'LUA', 'WAIT', 'CAPTURE', 'CLICK', 'PHASE', 'PACKET')
)
SLOT, TAB, SPLIT, ESCAPE, SHIFT_SPLIT = (
    SHARED[key] for key in ('slot', 'tab', 'split', 'escape', 'SHIFT_SPLIT')
)
CASES = ('slot-tooltip', 'slot-selection-observer', 'slot-selection-writer')
BUTTON = 'GuildBankColumn1Button14'
ICON = BUTTON + 'IconTexture'
TITLE = 'GameTooltipTextLeft1:GetText()'
WOOL = 2592
LINEN = 2589


def hover(index):
    return {'op': 'hover_frame', 'name': f'GuildBankColumn1Button{index}', 'timeout': 8}


def tooltip(title):
    return f"GameTooltip:IsVisible() and GameTooltip:IsOwned({BUTTON}) and {TITLE}=='{title}'"


def painted(tab, item, count):
    return f'QASlot({tab},14,{item},{count})'


def data(tab, item, count):
    return f'QASlotData({tab},14,{item},{count})'


def write_check(stage, count):
    return PACKET(stage, '03E9', count, 26 if count else None, stage)


def ready_icon(tab_number, item, count):
    return WAIT(f"{painted(tab_number, item, count)} and {ICON}:GetTexture() "
                f"and not {ICON}:GetTexture():lower():find('questionmark',1,true)")


def tooltip_swap(linen_count, observe):
    steps = [
        WAIT('select(4,GetGuildBankTabInfo(1)) and select(4,GetGuildBankTabInfo(2))'),
        ready_icon(1, WOOL, 7), hover(14), WAIT(tooltip('Wool Cloth')), CAPTURE('01-wool-icon-and-tooltip'),
        TAB(2), ready_icon(2, LINEN, linen_count), SLOT(14), WAIT("GetCursorInfo()=='item'"),
        TAB(1), ready_icon(1, WOOL, 7), V['delay'](),
        LUA(f"""
QATipWoolIcon={ICON}:GetTexture()
QATipRepaint=GuildBankFrame_Update
GuildBankFrame_Update=function() end
""".strip()),
        PHASE('tip-swap'), SLOT(14),
        WAIT(f'not GetCursorInfo() and {data(1, LINEN, linen_count)} and {data(2, WOOL, 7)}'),
        WAIT(f"GetItemInfo({LINEN})=='Linen Cloth' and {ICON}:GetTexture()==QATipWoolIcon"),
        PHASE('tip-stale'), hover(13), hover(14), V['delay'](),
        LUA(f"""
assert({ICON}:GetTexture()==QATipWoolIcon and tonumber({BUTTON}Count:GetText())==7)
QATipCoherent=not GameTooltip:IsVisible() or ({tooltip('Wool Cloth')})
print('QA_VAULT_TOOLTIP painted=Wool bank=Linen visible='..tostring(GameTooltip:IsVisible())..' title='..tostring({TITLE}))
""".strip()),
        CAPTURE('02-wool-paint-with-linen-on-the-server'),
        CLICK(BUTTON, 'RightButton'), V['delay'](),
        LUA(f"assert(not GetCursorInfo() and {V['NO_CLOTH']} and {data(1, LINEN, linen_count)})"),
        LUA('GuildBankFrame_Update=QATipRepaint; GuildBankFrame_Update()'),
        WAIT(f'{painted(1, LINEN, linen_count)} and {ICON}:GetTexture()~=QATipWoolIcon'),
        hover(13), hover(14), WAIT(tooltip('Linen Cloth')), CAPTURE('03-linen-icon-and-tooltip'),
        TAB(2), WAIT(f'{painted(2, WOOL, 7)} and not GameTooltip:IsOwned({BUTTON})'),
        LUA("assert(select(6,GetGuildBankTabInfo(1))==2 and select(6,GetGuildBankTabInfo(2))==2)"),
    ]
    if not observe:
        steps.append(LUA("assert(QATipCoherent, 'Linen tooltip was visible while the button still painted Wool')"))
    return steps, [write_check('tip-swap', 1), write_check('tip-stale', 0), PACKET('one-real-swap', '03E9', 1, 26)]


def selection_observer(linen_count):
    steps = [
        ready_icon(1, WOOL, 7), hover(14), WAIT(tooltip('Wool Cloth')),
        *SHIFT_SPLIT(), CLICK('StackSplitRightButton'), WAIT('StackSplitFrame.split==2'),
        CAPTURE('01-split-two-wool'),
        LUA(f"QASplitWool = {ICON}:GetTexture()"),
        PHASE('selection-wait-replacement'), V['signal'](V['LEADER'], 'stale split ready'),
        WAIT('QASlot(1,11,2592,19) and QASlot(1,12,0,0)', 120),
        LUA('assert(StackSplitFrame:IsVisible() and StackSplitFrame.owner==GuildBankColumn1Button14 and StackSplitFrame.split==2)'),
        CAPTURE('01b-neighbor-does-not-cancel'), V['signal'](V['LEADER'], 'neighbor changed'),
        WAIT(f"{painted(1, LINEN, linen_count)} and {ICON}:GetTexture() and {ICON}:GetTexture()~=QASplitWool "
             f"and not {ICON}:GetTexture():lower():find('questionmark',1,true)", 120),
        CAPTURE('02-replacement-while-selecting'),
        PHASE('selection-confirm-stale'),
        LUA('assert(not StackSplitFrame:IsVisible() and not GetCursorInfo())'),
        WAIT(f"not StackSplitFrame:IsVisible() and not GetCursorInfo() and {painted(1, LINEN, linen_count)}"),
        LUA(f"assert({V['NO_CLOTH']} and select(6,GetGuildBankTabInfo(1))==3)"),
        PHASE('selection-fresh'), hover(13), hover(14), WAIT(tooltip('Linen Cloth')), V['delay'](),
        *SPLIT(14, two=True),
        LUA("local kind,id=GetCursorInfo(); assert(kind=='item' and id==2589)"),
        CAPTURE('03-fresh-selection-is-linen'), *ESCAPE(),
        WAIT(f'not GetCursorInfo() and {painted(1, LINEN, linen_count)}'),
        V['signal'](V['LEADER'], 'stale split checked'),
    ]
    return steps, [write_check('selection-confirm-stale', 0), write_check('selection-fresh', 0),
                   PACKET('observer-never-sends-an-item-write', '03E9', 0)]


def selection_writer(linen_count):
    steps = [
        ready_icon(1, WOOL, 7), WAIT('QASlot(1,12,2592,19)'), V['seen']('stale split ready'),
        PHASE('selection-neighbor'), SLOT(12), WAIT("GetCursorInfo()=='item'"), SLOT(11),
        WAIT("not GetCursorInfo() and QASlot(1,11,2592,19) and QASlot(1,12,0,0)"), V['seen']('neighbor changed'),
        TAB(2), ready_icon(2, LINEN, linen_count),
        PHASE('selection-swap'), SLOT(14), WAIT("GetCursorInfo()=='item'"),
        TAB(1), ready_icon(1, WOOL, 7), V['delay'](), SLOT(14),
        WAIT(f'not GetCursorInfo() and {painted(1, LINEN, linen_count)} and {data(2, WOOL, 7)}'),
        CAPTURE('01-peer-swapped-two-stacks'), V['seen']('stale split checked'),
    ]
    return steps, [write_check('selection-neighbor', 1), write_check('selection-swap', 1),
                   PACKET('writer-moves-neighbor-and-swaps-source', '03E9', 2, 26)]


def route(case, linen_count=7, observe=False):
    leader = case == 'slot-selection-writer'
    character, peer = (V['LEADER'], V['MEMBER']) if leader else (V['MEMBER'], V['LEADER'])
    if case == 'slot-tooltip':
        opening = V['OPEN'](character, False, V['ENTRY'])
        steps, frames = tooltip_swap(linen_count, observe)
    else:
        opening = V['open_side'](character, peer)
        steps, frames = (selection_writer if leader else selection_observer)(linen_count)
    return V['route'](character, f'Guild bank {case}',
                      [*opening, LUA(SHARED['READ_SLOTS']), *steps, *V['CLOSE']()], frames)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--linen-count', type=int, choices=(7, 11), default=7)
    parser.add_argument('--observe', action='store_true', help='Record the tooltip mismatch without failing the route.')
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    for case in CASES:
        spec = route(case, args.linen_count, args.observe)
        (args.output / f'{case}.json').write_text(json.dumps(spec, indent=2) + '\n', encoding='utf-8')
