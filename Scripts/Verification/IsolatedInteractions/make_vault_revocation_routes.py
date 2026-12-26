"""Exercise a real permission change during a held cross-tab vault move.

Use the isolated Bankkeeper and Banktester fixture with two tabs and its
original stacks. Set rank 4 flags to 3 with three withdrawals on both tabs
before starting the realm. The leader's only write removes Reserve's view
and deposit flags while its withdrawal limit and the Supplies rights stay put.
Run the generated member and leader routes concurrently.
"""

import argparse
import json
import runpy
from pathlib import Path


HERE = Path(__file__).resolve().parent
HELPERS = HERE / "make_vault_interruption_routes.py"
VAULT = runpy.run_path(str(HELPERS))
OPEN, CLOSE, CLICK_TAB, LUA, WAIT, CAPTURE, SNAPSHOT, PACKET = (
    VAULT[key] for key in ("OPEN", "CLOSE", "CLICK", "LUA", "WAIT", "CAPTURE", "snapshot", "frame")
)
MEMBER, LEADER, ENTRY = (VAULT[key] for key in ("MEMBER", "LEADER", "ENTRY"))
SUPPLIES, RESERVE, NO_CLOTH = (VAULT[key] for key in ("SUPPLIES", "RESERVE", "NO_CLOTH"))
SIGNAL, SEEN = (VAULT[key] for key in ("signal", "seen"))


def phase(name):
    return LUA(f"print('QA_MOVE vaultint-ui-revocation-{name}')")


def packet(label, direction, opcode, count, size=None, stage=None):
    return PACKET(label, direction, opcode, count, size, f"ui-revocation-{stage}" if stage else None)


def click(frame):
    # Route through each client's own frame hit testing without changing desktop focus.
    return {"op": "click_frame", "name": frame, "button": "LeftButton", "label": frame, "timeout": 12}


def no_other_writes(lead=False):
    opcodes = ("03E9", "03EA", "03EB", "03EC", "03ED", "040B")
    if not lead:
        opcodes += ("0231",)
    return [packet(f"no-write-{opcode}", "tx", opcode, 0) for opcode in opcodes]


def member():
    steps = [
        *VAULT["open_side"](MEMBER, LEADER),
        LUA("""
            for tab=1,2 do
                local name, _, view, deposit, limit, remaining = GetGuildBankTabInfo(tab)
                assert(name==(tab==1 and 'Supplies' or 'Reserve') and view and deposit and limit==3 and remaining==3,
                       'Revocation fixture needs rank 4 flags 3 and three withdrawals on both tabs')
            end
            QAVaultNextHello = 0
            function QARevocationReady()
                if QAVaultSignals['vault QA revocation officer ready'] then return true end
                local now = GetTime()
                if now >= QAVaultNextHello then
                    QAVaultNextHello = now + 5
                    SendChatMessage('vault QA revocation member ready','WHISPER',nil,'Bankkeeper')
                end
                return false
            end
        """),
        WAIT("QARevocationReady()", 120),
        phase("hold"),
        click("GuildBankColumn1Button14"),
        WAIT("GetCursorInfo()=='item' and select(2,GetCursorInfo())==2592 and select(3,GetGuildBankItemInfo(1,14))"),
        CLICK_TAB(2),
        WAIT(f"{RESERVE} and GetCursorInfo()=='item' and select(2,GetCursorInfo())==2592"),
        # Preserve the destination press so the eventual release exercises the old tab binding.
        LUA("""
            local slot = GuildBankColumn1Button13
            assert(slot:IsVisible() and WowGuildBankSlotIdentity(2,13)~=nil)
            slot:GetScript('OnMouseDown')(slot,'LeftButton')
            print('QA_VAULT_REVOCATION holding=2592 destination=Reserve:13')
        """),
        SNAPSHOT("heldBeforeRevocation"),
        CAPTURE("01-member-holding-over-reserve"),
        phase("permission-change"),
        SIGNAL(LEADER, "revocation move held"),
        WAIT(f"{SUPPLIES} and not GetCursorInfo() and not select(3,GetGuildBankTabInfo(2)) "
             "and GuildBankTab2Button:IsEnabled()==0 and QABankEmpty(2,14) "
             "and WowGuildBankSlotIdentity(2,14)==nil and GetGuildBankText(2)==nil", 100),
        LUA("assert(QABankOpened==1 and QABankClosed==0 and GuildBankFrame.mode=='bank')"),
        SNAPSHOT("afterRevocation"),
        CAPTURE("02-member-fallback-without-cursor"),
        phase("stale-release"),
        LUA("GuildBankColumn1Button13:Click('LeftButton')"),
        VAULT["delay"](),
        LUA(f"assert({SUPPLIES} and QABankEmpty(2,14) and {NO_CLOTH} and not GetCursorInfo() "
            "and select(6,GetGuildBankTabInfo(1))==3 and GetMoney()==QAVaultCopper "
            "and GetGuildBankMoney()==123456 and QABankOpened==1 and QABankClosed==0)"),
        SNAPSHOT("afterStaleRelease"),
        SIGNAL(LEADER, "revocation member checked"),
        SEEN("revocation stacks confirmed"),
        *CLOSE(),
    ]
    frames = [
        packet("one-fresh-permission-reply", "rx", "03FD", 1, 61, "permission-change"),
        packet("refreshes-the-open-vault", "tx", "03E6", 1, 9, "permission-change"),
        packet("stale-release-sends-no-move", "tx", "03E9", 0, stage="stale-release"),
        *no_other_writes(),
    ]
    return VAULT["route"](MEMBER, "Lose Reserve access while holding wool from Supplies", steps, frames)


def leader():
    steps = [
        {"op": "wait_world", "timeout": 140},
        {"op": "wait_floor", "timeout": 60},
        WAIT("IsGuildLeader() and GetGuildInfo('player')=='Vault Packet QA' and GetNumGuildBankTabs()==2"),
        LUA("""
            assert(UnitName('player')=='Bankkeeper' and not UnitIsDead('player'))
            QAVaultSignals = {}
            local receiver = CreateFrame('Frame')
            receiver:RegisterEvent('CHAT_MSG_WHISPER')
            receiver:SetScript('OnEvent',function(_,_,message,from)
                if from=='Banktester' then QAVaultSignals[message]=true end
            end)
            ToggleFriendsFrame(3)
        """),
        WAIT("GuildFrame:IsVisible() and GuildControlPopupFrame.initialized and GuildFrameControlButton:IsVisible()"),
        click("GuildFrameControlButton"),
        WAIT("GuildControlPopupFrame:IsVisible() and GuildControlGetRankName(5)=='Quartermaster'"),
        click("GuildControlPopupFrameDropDownButton"),
        WAIT("DropDownList1Button5:IsVisible() and DropDownList1Button5:GetText()=='Quartermaster'"),
        click("DropDownList1Button5"),
        WAIT("UIDropDownMenu_GetSelectedID(GuildControlPopupFrameDropDown)==5"),
        click("GuildBankTabPermissionsTab2"),
        WAIT("GuildControlPopupFrameTabPermissions.selectedTab==2 and GuildControlTabPermissionsViewTab:GetChecked() "
             "and GuildControlTabPermissionsDepositItems:GetChecked()"),
        LUA("""
            local view,put,edit,slots = GetGuildBankTabPermissions(2)
            assert(view and put and not edit and slots==3)
            assert(GuildControlTabPermissionsViewTab:GetChecked() and GuildControlTabPermissionsDepositItems:GetChecked())
        """),
        SEEN("revocation member ready"),
        SIGNAL(MEMBER, "revocation officer ready"),
        SEEN("revocation move held"),
        phase("change-rank"),
        click("GuildControlTabPermissionsDepositItems"),
        WAIT("not GuildControlTabPermissionsDepositItems:GetChecked() and GuildControlTabPermissionsViewTab:GetChecked()"),
        click("GuildControlTabPermissionsViewTab"),
        WAIT("not GuildControlTabPermissionsViewTab:GetChecked() and not GuildControlTabPermissionsDepositItems:GetChecked() "
             "and GuildControlPopupAcceptButton:IsEnabled()==1"),
        CAPTURE("01-leader-revokes-reserve"),
        click("GuildControlPopupAcceptButton"),
        WAIT("not GuildControlPopupFrame:IsVisible()"),
        SEEN("revocation member checked"),
        LUA("HideUIPanel(FriendsFrame)"),
        phase("confirm-original-stacks"),
        *OPEN(LEADER, True, ENTRY),
        WAIT(SUPPLIES),
        CAPTURE("02-leader-original-supplies"),
        CLICK_TAB(2),
        WAIT(RESERVE),
        LUA(f"assert({NO_CLOTH} and not GetCursorInfo() and GetGuildBankMoney()==123456)"),
        SNAPSHOT("leaderBothOriginalStacks"),
        CAPTURE("03-leader-original-reserve"),
        SIGNAL(MEMBER, "revocation stacks confirmed"),
        *CLOSE(),
    ]
    frames = [
        packet("one-guild-control-write", "tx", "0231", 1),
        packet("guild-control-accept-sets-rank", "tx", "0231", 1, stage="change-rank"),
        *no_other_writes(lead=True),
    ]
    return VAULT["route"](LEADER, "Revoke Reserve in Guild Control and confirm both original stacks", steps, frames)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, default=HERE)
    args = parser.parse_args()
    for build_route in (member, leader):
        destination = args.output / f"revocation-{build_route.__name__}.json"
        destination.write_text(json.dumps(build_route(), indent=2) + "\n", encoding="utf-8")
