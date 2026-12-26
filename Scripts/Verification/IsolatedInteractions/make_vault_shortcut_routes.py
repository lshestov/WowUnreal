"""Generate stock bag and bank button checks for the disposable two-tab guild."""

import argparse
import json
from pathlib import Path
import runpy

HERE = Path(__file__).resolve().parent
COMMON = runpy.run_path(str(HERE / 'make_vault_transfer_routes.py'))
V, LUA, WAIT, CAPTURE, CLICK, PHASE, PACKET, SLOT, EMPTY, BAG = (
    COMMON[key] for key in ('V', 'LUA', 'WAIT', 'CAPTURE', 'CLICK', 'PHASE', 'PACKET', 'SLOT', 'EMPTY', 'BAG')
)


def route(case):
    leader = case == 'cash'
    character = V['LEADER'] if leader else V['MEMBER']
    steps = [
        *V['OPEN'](character, leader, V['ENTRY']),
        LUA(V['SHOW_BACKPACK']),
        WAIT(f"{BAG}:IsVisible() and {BAG}:GetID()==1"),
    ]
    if leader:
        steps += [
            PHASE('cancel-money'),
            LUA('PickupGuildBankMoney(123)'),
            WAIT("GetCursorInfo()=='guildbankmoney' and select(2,GetCursorInfo())==123 and GetCursorMoney()==123"),
            CLICK(EMPTY),
            WAIT("not GetCursorInfo() and GetCursorMoney()==0 and GetMoney()==10000 and GetGuildBankMoney()==123456"),
            PHASE('withdraw'),
            LUA('PickupGuildBankMoney(123)'),
            WAIT("GetCursorInfo()=='guildbankmoney' and GetCursorMoney()==123"),
            CLICK(BAG),
            WAIT("not GetCursorInfo() and GetMoney()==10123 and GetGuildBankMoney()==123333 "
                 "and GuildBankMoneyFrame.staticMoney==123333"),
            CAPTURE('01-withdraw'),
            PHASE('deposit'),
            LUA('PickupPlayerMoney(123)'),
            WAIT("GetCursorInfo()=='money' and GetCursorMoney()==123"),
            CLICK(EMPTY),
            WAIT("not GetCursorInfo() and GetMoney()==10000 and GetGuildBankMoney()==123456 "
                 "and GuildBankMoneyFrame.staticMoney==123456"),
            CAPTURE('02-deposit'),
            LUA("PickupGuildBankMoney(1); assert(GetCursorInfo()=='guildbankmoney')"),
        ]
        frames = [PACKET('cancel-does-not-send', '03ED', 0, stage='cancel-money'),
                  PACKET('one-withdraw', '03ED', 1, 12, 'withdraw'),
                  PACKET('one-deposit', '03EC', 1, 12, 'deposit')]
    elif case == 'shortcut':
        steps += [
            WAIT("QABankSlot(1,12,2592,19) and not GetContainerItemLink(0,1) and GetItemCount(2592)==0"),
            PHASE('auto-withdraw'),
            CLICK(SLOT, 'RightButton'),
            WAIT("GetContainerItemLink(0,1) and GetItemCount(2592)==7 and QABankEmpty(1,14) "
                 "and not GetCursorInfo() and GetItemInfo(2592) and select(6,GetGuildBankTabInfo(1))==2"),
            CAPTURE('01-from-vault'),
            PHASE('auto-deposit'),
            CLICK(BAG, 'RightButton'),
            WAIT("not GetContainerItemLink(0,1) and GetItemCount(2592)==0 and not GetCursorInfo() "
                 "and QABankSlot(1,12,2592,20) and QABankSlot(1,1,2592,6) and QABankEmpty(1,14) "
                 "and not select(3,GetGuildBankItemInfo(1,1)) and select(6,GetGuildBankTabInfo(1))==2"),
            CAPTURE('02-distributed'),
        ]
        frames = [PACKET('auto-withdraw', '03E9', 1, stage='auto-withdraw'),
                  PACKET('auto-deposit', '03E9', 1, stage='auto-deposit')]
    else:
        steps += [
            WAIT("GetContainerItemLink(0,1) and GetItemInfo(2572) and not select(4,GetGuildBankTabInfo(1))"),
            PHASE('blocked'),
            CLICK(BAG, 'RightButton'),
            V['delay'](),
            LUA("assert(GetContainerItemLink(0,1):find('item:2572:',1,true) and not GetCursorInfo())"),
            CAPTURE('01-unchanged'),
        ]
        frames = [PACKET('no-deposit', '03E9', 0), PACKET('no-use', '00AB', 0), PACKET('no-equip', '010A', 0)]
    steps += [*V['CLOSE'](), LUA("assert(not GetCursorInfo() and GetCursorMoney()==0)")]
    return V['route'](character, f'Guild bank shortcuts, {case}', steps, frames)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    for case in ('cash', 'shortcut', 'readonly'):
        (args.output / f'{case}.json').write_text(json.dumps(route(case), indent=2) + '\n', encoding='utf-8')
