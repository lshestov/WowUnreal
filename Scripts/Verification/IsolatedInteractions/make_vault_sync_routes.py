"""Generate the two live guild bank synchronization routes for the isolated fixture."""

import argparse
import json
from pathlib import Path


MEMBER = "Banktester"
LEADER = "Bankkeeper"


def lua(code):
    return {"op": "lua", "code": code}


def wait(condition, timeout=15):
    return {"op": "lua_wait", "condition": condition, "timeout": timeout}


def phase(name):
    return lua(f"print('QA_MOVE sync-{name}')")


def capture(name):
    return {"op": "capture", "name": name}


def click_tab(tab):
    # Make the stock button invoke its OnClick inside each client's own window.
    return {"op": "click_frame", "name": f"GuildBankTab{tab}Button", "timeout": 7}


def packet(name, direction, opcode, count=None, size=None, stage=None):
    result = {"name": name, "direction": direction, "opcode": opcode}
    if count is not None:
        result.update(minCount=count, maxCount=count)
    if size is not None:
        result.update(minBytes=size, maxBytes=size)
    if stage is not None:
        result["phase"] = f"sync-{stage}"
    return result


def open_vault(character, leader, entry, *, can_withdraw=None, after_merge=False):
    cash = leader if can_withdraw is None else can_withdraw
    return [
        {"op": "wait_world", "timeout": 140},
        {"op": "wait_floor", "timeout": 60},
        wait("IsInGuild() and GetNumGuildBankTabs()==2 and GetGuildInfo('player')=='Vault Packet QA'", 12),
        lua(f"""
assert(UnitName('player') == '{character}' and not UnitIsDead('player'))
assert({'IsGuildLeader()' if leader else 'not IsGuildLeader()'})
local guild, rank, index = GetGuildInfo('player')
assert(guild == 'Vault Packet QA' and rank == '{'Guild Master' if leader else 'Quartermaster'}'
    and index == {0 if leader else 4})
QABankOpened, QABankClosed, QABankMoneyEvents = 0, 0, 0
local frame = CreateFrame('Frame')
frame:RegisterEvent('GUILDBANKFRAME_OPENED')
frame:RegisterEvent('GUILDBANKFRAME_CLOSED')
frame:RegisterEvent('GUILDBANK_UPDATE_MONEY')
frame:SetScript('OnEvent', function(_, event)
    if event == 'GUILDBANKFRAME_OPENED' then QABankOpened = QABankOpened + 1
    elseif event == 'GUILDBANKFRAME_CLOSED' then QABankClosed = QABankClosed + 1
    else QABankMoneyEvents = QABankMoneyEvents + 1 end
end)
function QABankSlot(tab, slot, item, count)
    if not GuildBankFrame:IsVisible() or GetCurrentGuildBankTab() ~= tab then return false end
    local tex, stack = GetGuildBankItemInfo(tab, slot)
    local link = GetGuildBankItemLink(tab, slot)
    local label = _G['GuildBankColumn1Button' .. slot .. 'Count']
    return tex and stack == count and link and link:find('item:' .. item .. ':', 1, true)
        and label and label:IsVisible() and tonumber(label:GetText()) == count
end
function QABankEmpty(tab, slot)
    return not GetGuildBankItemInfo(tab, slot) and not GetGuildBankItemLink(tab, slot)
end
function QABankTab(tab, title, icon)
    local name, texture, view = GetGuildBankTabInfo(tab)
    return view and name == title and texture and texture:find(icon, 1, true)
        and GuildBankTabTitle:GetText() == title
end
""".strip()),
        phase("open"),
        {"op": "frame_camera_target", "gameObjectEntry": entry, "minYards": 0.1, "maxYards": 5,
         "distance": 250, "timeout": 13},
        {"op": "wait", "seconds": 0.4},
        {"op": "click_world_object", "entry": entry, "nativeMouse": True, "timeout": 11},
        wait("GuildBankFrame and GuildBankFrame:IsVisible() and GetNumGuildBankTabs()==2"),
        wait("GetGuildBankMoney()==123456 and QABankTab(1,'Supplies','INV_Misc_Bag_10')" if after_merge else
             "QABankSlot(1,14,2592,7) and QABankEmpty(1,13)"),
        lua("assert(QABankOpened==1 and QABankClosed==0); "
            f"assert(GuildBankFrameDepositButton:IsEnabled()==1 and GuildBankFrameWithdrawButton:IsEnabled()=={int(cash)})"),
    ]


def close_vault():
    return [
        phase("close"),
        lua("CloseGuildBankFrame()"),
        wait("not GuildBankFrame:IsVisible() and QABankEmpty(1,14) and QABankEmpty(2,14) and GetGuildBankMoney()==0"),
        lua("assert(QABankOpened==1 and QABankClosed==1)"),
    ]


def member_route(entry, balance):
    steps = [
        *open_vault(MEMBER, False, entry),
        wait("QABankTab(1,'Supplies','INV_Misc_Bag_10')"),
        lua(f"assert(GetGuildBankMoney()=={balance}); "
            "local name,_,view,put,limit,left=GetGuildBankTabInfo(2); "
            "assert(name=='Reserve' and not view and not put and limit==0 and left==0 and QABankEmpty(2,14))"),
        capture("01-member-before"),
        phase("observer-ready"),
        wait(f"GetGuildBankMoney()=={balance + 123} and QABankMoneyEvents>=1", 170),
        capture("02-live-deposit"),
        phase("rename"),
        wait("QABankTab(1,'Shared','INV_Misc_Coin_01')"),
        capture("03-live-rename"),
        phase("move"),
        wait("QABankSlot(1,13,2592,7) and QABankEmpty(1,14)"),
        capture("04-live-slot-move"),
        lua("print('QA_MOVE sync-grant'); GuildBankTab2Button:HookScript('OnClick',"
            "function() print('QA_VAULT_CLICK '..GetCurrentGuildBankTab()) end)"),
        # The permission reply can precede FrameXML enabling and naming the button.
        wait("select(3,GetGuildBankTabInfo(2)) and GuildBankFrame:IsVisible() and GuildBankTab2Button:IsVisible() "
             "and GuildBankTab2Button:IsEnabled()==1 and GuildBankTab2Button.tooltip=='Reserve'"),
        click_tab(2),
        wait("QABankSlot(2,14,2589,11) and QABankTab(2,'Reserve','INV_Misc_Coin_01')"),
        lua("local _,_,view,put,limit,left=GetGuildBankTabInfo(2); "
            "assert(view and not put and limit==3 and left==3)"),
        capture("05-live-grant-second-tab"),
        phase("revoke"),
        wait("GuildBankFrame:IsVisible() and GetCurrentGuildBankTab()==1 and QABankSlot(1,13,2592,7) "
             "and not select(3,GetGuildBankTabInfo(2)) and QABankEmpty(2,14)"),
        capture("06-live-revoke-falls-back"),
        phase("restore-item"),
        wait("QABankSlot(1,14,2592,7) and QABankEmpty(1,13)"),
        capture("07-live-slot-after-rights-change"),
        phase("restore-tab"),
        wait("QABankTab(1,'Supplies','INV_Misc_Bag_10')"),
        phase("withdraw"),
        wait(f"GetGuildBankMoney()=={balance} and QABankMoneyEvents>=2"),
        lua("assert(QABankOpened==1 and QABankClosed==0 and QABankEmpty(2,14)); "
            "assert(QABankSlot(1,14,2592,7) and QABankTab(1,'Supplies','INV_Misc_Bag_10'))"),
        capture("08-member-restored-without-reopen"),
        *close_vault(),
        phase("observer-complete"),
    ]
    packets = [
        packet("real-vault-open", "tx", "03E6", 1, 9, "open"),
        packet("balance-event", "rx", "0092", size=19, stage="observer-ready"),
        packet("title-event", "rx", "0092", stage="rename"),
        packet("initial-live-slot-delta", "rx", "03E8", size=43, stage="move"),
        packet("initial-move-no-tab-query", "tx", "03E7", 0, stage="move"),
        packet("fresh-grant-permissions", "rx", "03FD", size=61, stage="grant"),
        packet("resubscribe-after-grant", "tx", "03E6", 1, 9, "grant"),
        packet("queried-newly-readable-tab", "tx", "03E7", size=10, stage="grant"),
        packet("fresh-revoke-permissions", "rx", "03FD", size=61, stage="revoke"),
        packet("resubscribe-after-revoke", "tx", "03E6", 1, 9, "revoke"),
        packet("resubscribed-live-slot-delta", "rx", "03E8", size=43, stage="restore-item"),
        packet("resubscribed-move-no-tab-query", "tx", "03E7", 0, stage="restore-item"),
        packet("restored-balance-event", "rx", "0092", size=19, stage="withdraw"),
        *[packet(f"member-no-write-{opcode}", "tx", opcode, 0)
          for opcode in ("03E9", "03EA", "03EB", "03EC", "03ED", "0231")],
    ]
    return steps, packets


def leader_route(entry, balance, original_icon):
    steps = [
        *open_vault(LEADER, True, entry),
        lua(f"assert(GetGuildBankMoney()=={balance} and GetMoney()>=123); QALeaderMoneyBefore=GetMoney()"),
    ]
    action_params = (
        ("deposit", "03EC", {"amount": 123}, f"GetGuildBankMoney()=={balance + 123}"),
        ("rename", "03EB", {"name": "Shared", "icon": r"Interface\Icons\INV_Misc_Coin_01"}, "QABankTab(1,'Shared','INV_Misc_Coin_01')"),
        ("move", "03E9", {"tab": 0, "source": 13, "destination": 12}, "QABankSlot(1,13,2592,7) and QABankEmpty(1,14)"),
        ("grant", "0231", {}, None),
        ("revoke", "0231", {}, None),
        ("restore_item", "03E9", {"tab": 0, "source": 12, "destination": 13}, "QABankSlot(1,14,2592,7) and QABankEmpty(1,13)"),
        ("restore_tab", "03EB", {"name": "Supplies", "icon": original_icon}, "QABankTab(1,'Supplies','INV_Misc_Bag_10')"),
        ("withdraw", "03ED", {"amount": 123}, f"GetGuildBankMoney()=={balance} and GetMoney()==QALeaderMoneyBefore"),
    )
    packets = [packet("real-vault-open", "tx", "03E6", 1, 9, "open")]
    for action, opcode, fields, condition in action_params:
        marker = f"leader-{action.replace('_', '-')}"
        steps += [phase(marker), {"op": "qa_guild_sync", "action": action, **fields}]
        if condition:
            steps.append(wait(condition))
        steps.append({"op": "wait", "seconds": 3})
        packets.append(packet(f"leader-{action}", "tx", opcode, 1, stage=marker))
    steps += [capture("01-leader-restored"), *close_vault(), phase("leader-complete")]
    return steps, packets


def make_routes():
    entry, balance = 187329, 123456
    routes = []
    for character, (steps, packets) in (
        (MEMBER, member_route(entry, balance)),
        (LEADER, leader_route(entry, balance, r"Interface\Icons\INV_Misc_Bag_10")),
    ):
        route = {
            "description": f"{character} in the live guild bank synchronization and reversal check",
            "character": character,
            "width": 1280,
            "height": 900,
            "qaPacketFrames": packets,
            "steps": steps,
        }
        if character == LEADER:
            route["qaIsolatedGuildWriter"] = True
        routes.append(route)
    return routes


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    for role, route in zip(("observer", "leader"), make_routes()):
        (args.output / f"sync-{role}.json").write_text(json.dumps(route, indent=2) + "\n", encoding="utf-8")
