"""Generate the isolated vault denial, overlapping reward and cash recovery checks."""

import argparse
import json
from pathlib import Path
import runpy

HERE = Path(__file__).resolve().parent
T = runpy.run_path(str(HERE / 'make_vault_transfer_routes.py'))
V, LUA, WAIT, CAPTURE, CLICK, PHASE, PACKET = (
    T[key] for key in ('V', 'LUA', 'WAIT', 'CAPTURE', 'CLICK', 'PHASE', 'PACKET')
)
CASES = ('debit-overlap', 'protected', 'cash-overlap', 'deposit-drop', 'withdraw-drop',
         'deposit-unsent', 'withdraw-unsent')


def protected_items():
    steps = [
        LUA(V['SHOW_BACKPACK']),
        WAIT("ContainerFrame1Item16:IsVisible() and select(4,GetGuildBankTabInfo(1))"),
        LUA("""QABlocked=0
local f=CreateFrame('Frame')
f:RegisterEvent('UI_ERROR_MESSAGE')
f:SetScript('OnEvent',function(_,_,msg) QABlocked=QABlocked+1; QALast=msg end)"""),
        V['snapshot']('before'),
    ]
    for index, (entry, kind) in enumerate(((5043, 'WRAPPED'), (1113, 'CONJURED'), (1164, 'CONJURED'),
                                          (25, 'BOUND'), (2572, 'BOUND')), 1):
        steps += [
            PHASE(f'blocked-{index}'),
            WAIT(f"GetItemInfo({entry}) and GetContainerItemLink(0,{index}) and GetContainerItemLink(0,{index}):find('item:{entry}:',1,true)"),
            CLICK(f'ContainerFrame1Item{17-index}'),
            WAIT("GetCursorInfo()=='item'"),
            CLICK(T['EMPTY']),
            WAIT(f"QABlocked=={index} and QALast==ERR_GUILD_BANK_{kind}_ITEM and GetCursorInfo()=='item'"),
            CAPTURE(f'0{index}-{kind.lower()}'),
            LUA("ClearCursor()"),
            WAIT("not GetCursorInfo() and QABankEmpty(1,13) and not select(3,GetGuildBankItemInfo(1,13))"),
        ]
    steps += [V['delay'](2.4), LUA("assert(QABlocked==5)"), V['snapshot']('final')]
    return steps + V['CLOSE'](), [PACKET('no-protected-writes', '03E9', 0)]


def cash_drop(deposit, unsent=False):
    key, opcode = ('deposit', '03EC') if deposit else ('withdraw', '03ED')
    after = 9877 if deposit else 10123
    balance = 123579 if deposit else 123333
    allowance = 140 if deposit else 17
    if unsent:
        after, balance, allowance = 10000, 123456, 140
    steps = [
        WAIT("GetMoney()==10000 and GetGuildBankWithdrawMoney()==140"),
        CAPTURE('01-open'),
        PHASE('disconnect'),
        V['qa'](f'arm_disconnect_on_{key}_money'),
        *T['dialog'](123, 'enter', deposit)[:-1],
        {'op': 'wait_disconnect_notice', 'timeout': 15},
        CAPTURE('02-notice'),
        {'op': 'reenter_own_world', 'timeout': 15},
        {'op': 'check_reentry', 'timeout': 120},
        {'op': 'wait_world', 'timeout': 120},
        {'op': 'wait_floor', 'timeout': 60},
        PHASE('fresh-session'),
        LUA("assert((not GuildBankFrame or not GuildBankFrame:IsVisible()) and GetGuildBankMoney()==0 "
            "and not GetCursorInfo() and not StaticPopup_FindVisible('GUILDBANK_DEPOSIT') "
            "and not StaticPopup_FindVisible('GUILDBANK_WITHDRAW'))"),
        *V['OPEN'](V['MEMBER'], False, V['ENTRY'], can_withdraw=True),
        WAIT(f"GetMoney()=={after} and GetGuildBankMoney()=={balance} and GetGuildBankWithdrawMoney()=={allowance}"),
        *([LUA("assert(GetNumGuildBankMoneyTransactions()==0)")] if unsent else [
            CLICK('GuildBankFrameTab3'),
            WAIT("GetNumGuildBankMoneyTransactions()==1 and GuildBankMessageFrame:GetNumMessages()==1"),
        ]),
        CAPTURE('03-reloaded'),
        *V['CLOSE'](),
    ]
    count = 0 if unsent else 1
    frames = [PACKET('writes-at-disconnect', opcode, count, 12, 'disconnect'),
              PACKET('writes-in-both-sessions', opcode, count, 12),
              PACKET('fresh-activation', '03E6', 2, 9)]
    return steps, frames


def overlap():
    # The world is private. The member has temporary test privileges to credit
    # their own wallet without interacting with another player or opening a vendor.
    steps = [
        WAIT("GetMoney()==10000 and GetGuildBankWithdrawMoney()==140"),
        PHASE('overlap'),
        *T['dialog'](123)[:-2],
        LUA("""assert(UnitName('player')=='Banktester' and GetGuildInfo('player')=='Vault Packet QA')
ClearTarget()
_G[QABox:GetName()..'Button1']:Click()
SendChatMessage('.modify money 17','SAY')"""),
        WAIT("GetMoney()==10140 and GetGuildBankMoney()==123333 and GetGuildBankWithdrawMoney()==17"),
        CAPTURE('01-reward-and-withdrawal'),
        PHASE('retry'),
        *T['dialog'](17),
        WAIT("GetMoney()==10157 and GetGuildBankMoney()==123316 and GetGuildBankWithdrawMoney()==0"),
        *T['dialog'](157, 'enter', True),
        WAIT("GetMoney()==10000 and GetGuildBankMoney()==123473"),
        CLICK('GuildBankFrameTab3'),
        WAIT("GetNumGuildBankMoneyTransactions()==3 and GuildBankMessageFrame:GetNumMessages()==3"),
        CAPTURE('02-restored'),
        *V['CLOSE'](),
    ]
    return steps, [PACKET('overlap', '03ED', 1, 12, 'overlap'), PACKET('last-17', '03ED', 1, 12, 'retry'),
                   PACKET('return-157', '03EC', 1, 12)]


def debit_overlap():
    steps = [
        WAIT("GetMoney()==10000 and GetGuildBankWithdrawMoney()==140"),
        PHASE('spend'),
        *T['dialog'](123, deposit=True)[:-2],
        LUA("""assert(UnitName('player')=='Banktester' and GetGuildInfo('player')=='Vault Packet QA')
ClearTarget()
_G[QABox:GetName()..'Button1']:Click()
SendChatMessage('.modify money -17','SAY')"""),
        WAIT("GetMoney()==9860 and GetGuildBankMoney()==123579 and GetGuildBankWithdrawMoney()==140"),
        CAPTURE('01-purchase-and-deposit'),
        PHASE('retry'),
        *T['dialog'](17, deposit=True),
        WAIT("GetMoney()==9843 and GetGuildBankMoney()==123596 and GetGuildBankWithdrawMoney()==140"),
        CLICK('GuildBankFrameTab3'),
        WAIT("GetNumGuildBankMoneyTransactions()==2 and GuildBankMessageFrame:GetNumMessages()==2"),
        CAPTURE('02-deposits'),
        *V['CLOSE'](),
    ]
    return steps, [PACKET('first-deposit', '03EC', 1, 12, 'spend'),
                   PACKET('next-deposit', '03EC', 1, 12, 'retry')]


def route(case):
    if case == 'protected':
        steps, frames = protected_items()
    elif case == 'debit-overlap':
        steps, frames = debit_overlap()
    elif case == 'cash-overlap':
        steps, frames = overlap()
    else:
        steps, frames = cash_drop(case.startswith('deposit-'), case.endswith('-unsent'))
    start = V['OPEN'](V['MEMBER'], False, V['ENTRY'], can_withdraw=case != 'protected')
    result = V['route'](V['MEMBER'], 'Vault recovery and refusal, ' + case, start + steps, frames)
    if case in ('cash-overlap', 'debit-overlap'):
        result['qaGm'] = True
    return result


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    for case in CASES:
        (args.output / f'{case}.json').write_text(json.dumps(route(case), indent=2) + '\n', encoding='utf-8')
