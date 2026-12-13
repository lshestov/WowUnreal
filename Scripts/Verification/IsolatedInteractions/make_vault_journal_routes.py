"""Prepare independent bank journal routes for the isolated sync fixture."""

import argparse
import json
from pathlib import Path

from make_vault_sync_routes import capture, close_vault, lua, open_vault, wait

HERE = Path(__file__).resolve().parent


def phase(name):
    return lua(f"print('QA_MOVE journal-{name}')")


def packet(name, direction, opcode, count, size=None, stage=None):
    frame = {"name": name, "direction": direction, "opcode": opcode, "minCount": count, "maxCount": count}
    if size is not None:
        frame.update(minBytes=size, maxBytes=size)
    if stage is not None:
        frame["phase"] = f"journal-{stage}"
    return frame


def mode(number):
    return {"op": "click_frame", "name": f"GuildBankFrameTab{number}", "timeout": 7}


class Route:
    def __init__(self, leader):
        self.character = "Bankkeeper" if leader else "Banktester"
        self.leader = leader
        self.balance = 123456
        open_steps = open_vault(self.character, leader, 187329)
        world_ready, *open_at_vault = open_steps
        self.steps = [world_ready, lua((HERE / "vault_journal.lua").read_text(encoding="utf-8")),
                      *open_at_vault, wait("QAJournalTabUpdates > 0")]
        self.packets = [{
            "name": "real-vault-open", "direction": "tx", "opcode": "03E6",
            "minCount": 1, "maxCount": 1, "minBytes": 9, "maxBytes": 9, "phase": "sync-open",
        }]

    def select_bank(self, tab=None):
        # A stock bank click sends 03E7. Let its full reply and the consequent
        # GUILDBANK_UPDATE_TABS run while the frame is still in bank mode.
        self.steps += [lua("QAJournalSelectBank()"), wait("QAJournalTabReady()")]
        if tab is not None:
            self.steps += [lua(f"QAJournalSelectTab({tab})"), wait("QAJournalTabReady()")]

    def log(self, name, rows, tab=None, condition=None, screenshot=None):
        self.select_bank(tab)
        mode_name = "moneylog" if tab is None else "log"
        ready = f"QAJournalReady('{mode_name}', {rows}{'' if tab is None else ', ' + str(tab)})"
        self.steps += [phase(name), lua("QAJournalBegin()"), mode(3 if tab is None else 2),
                       wait(ready if condition is None else f"{ready} and ({condition})")]
        if screenshot:
            self.steps.append(capture(screenshot))
        # Query is one uint8. Empty replies are tab+count, money rows are 17
        # bytes and cross-tab transfer rows are 22 bytes each.
        self.packets += [
            packet(f"{name}-query", "tx", "03EE", 1, 1, name),
            packet(f"{name}-reply", "rx", "03EE", 1, 2 + rows * (17 if tab is None else 22), name),
        ]

    def action(self, name, opcode, condition):
        marker = name.replace("_", "-")
        self.steps += [phase(marker), {"op": "qa_guild_sync", "action": name}, wait(condition)]
        self.packets.append(packet(f"{marker}-write", "tx", opcode, 1, 12 if opcode != "03E9" else 26, marker))

    def finish(self):
        self.steps += close_vault() + [
            phase("closed-query"),
            lua("assert(QAJournalClosed()); QueryGuildBankLog(1); QueryGuildBankLog(7)"),
            {"op": "wait", "seconds": 0.6},
            lua("assert(QAJournalClosed())"),
        ]
        self.packets.append(packet("closed-bank-no-query", "tx", "03EE", 0, stage="closed-query"))
        return {
            "description": f"{self.character} reads the isolated guild bank journal",
            "character": self.character,
            "width": 1280,
            "height": 900,
            "qaIsolatedGuildWriter": self.leader,
            "qaPacketFrames": self.packets,
            "steps": self.steps,
        }


def leader_route():
    route = Route(True)
    balance = route.balance
    route.select_bank(2)
    route.steps += [wait("QABankSlot(2,14,2589,11) and QABankEmpty(2,13)")]
    route.select_bank(1)
    route.steps += [wait("QABankSlot(1,14,2592,7) and QABankEmpty(1,13)"),
                    lua(f"assert(GetGuildBankMoney()=={balance} and GetMoney()==10000)")]
    route.log("initial-money", 0)
    route.log("initial-source", 0, tab=1)
    route.action("deposit", "03EC", f"GetGuildBankMoney()=={balance + 123} and GetMoney()==9877")
    route.log("deposit-money", 1, condition="QAJournalCopper(1,'deposit')", screenshot="01-money-deposit")
    route.select_bank(1)
    route.action("move", "03E9", "QABankSlot(1,13,2592,7) and QABankEmpty(1,14)")
    route.log("same-tab-empty", 0, tab=1, screenshot="02-same-tab-empty-log")
    route.select_bank(1)
    route.action("restore_item", "03E9", "QABankSlot(1,14,2592,7) and QABankEmpty(1,13)")
    route.action("cross_move", "03E9", "QABankEmpty(1,14)")
    route.select_bank(2)
    route.steps += [wait("QABankSlot(2,13,2592,7) and QABankSlot(2,14,2589,11)")]
    route.log("destination-empty", 0, tab=2, screenshot="03-destination-empty-log")
    route.log("cross-source", 1, tab=1, condition="QAJournalTransfer(1,2)", screenshot="04-source-transfer-log")
    route.select_bank(2)
    route.steps += [wait("QABankSlot(2,13,2592,7)")]
    route.action("cross_restore", "03E9", "QABankSlot(2,14,2589,11) and QABankEmpty(2,13)")
    route.select_bank(1)
    route.steps += [wait("QABankSlot(1,14,2592,7) and QABankEmpty(1,13)")]
    route.log("reverse-source", 1, tab=2, condition="QAJournalTransfer(2,1)", screenshot="05-reverse-transfer-log")
    route.action("withdraw", "03ED", f"GetGuildBankMoney()=={balance} and GetMoney()==10000")
    route.log("final-money", 2, condition="QAJournalCopper(1,'deposit') and QAJournalCopper(2,'withdraw')",
              screenshot="06-money-deposit-and-withdraw")
    return route.finish()


def member_route():
    route = Route(False)
    route.steps += [
        phase("hidden-query"),
        lua("""
            assert(not select(3, GetGuildBankTabInfo(2)))
            QueryGuildBankLog(2)
            assert(GetNumGuildBankTransactions(2) == 0 and GetGuildBankTransaction(2, 1) == nil)
        """),
        {"op": "wait", "seconds": 0.6},
    ]
    route.packets += [
        packet("hidden-tab-no-query", "tx", "03EE", 0, stage="hidden-query"),
        *[packet(f"member-no-write-{opcode}", "tx", opcode, 0)
          for opcode in ("03E9", "03EA", "03EB", "03EC", "03ED", "0231")],
    ]
    route.log("member-source", 1, tab=1, condition="QAJournalTransfer(1,2)", screenshot="01-member-transfer-log")
    route.log("member-money", 2, condition="QAJournalCopper(1,'deposit') and QAJournalCopper(2,'withdraw')",
              screenshot="02-member-money-log")
    return route.finish()


def split_route():
    route = Route(True)
    route.select_bank(2)
    route.steps += [wait("QABankSlot(2,14,2589,11) and QABankEmpty(2,13)")]
    route.select_bank(1)
    route.steps += [
        wait("QABankSlot(1,14,2592,7) and QABankEmpty(1,13)"),
        lua("""
            QASplitRejects = 0
            local watcher = CreateFrame("Frame")
            watcher:RegisterEvent("UI_ERROR_MESSAGE")
            watcher:SetScript("OnEvent", function(_, event, message)
                if message == ERR_CANT_STACK then QASplitRejects = QASplitRejects + 1 end
            end)
        """),
    ]
    route.action("split_reject", "03E9", "QASplitRejects == 1 and QABankSlot(1,14,2592,7) and QABankEmpty(1,13)")
    route.steps += [capture("01-incompatible-stack-rejected")]
    route.select_bank(2)
    route.steps += [wait("QABankSlot(2,14,2589,11) and QABankEmpty(2,13)")]
    route.packets.append(packet("server-rejected-incompatible-stack", "rx", "0112", 1, 18, "split-reject"))
    route.log("reject-destination", 1, tab=2, condition="QAJournalTransfer(2,1)")
    route.log("reject-source", 1, tab=1, condition="QAJournalTransfer(1,2)")
    route.select_bank(1)
    route.action("split_move", "03E9", "QABankSlot(1,14,2592,4) and QABankEmpty(1,13)")
    route.steps += [capture("02-source-retained-four")]
    route.select_bank(2)
    route.steps += [wait("QABankSlot(2,13,2592,3) and QABankSlot(2,14,2589,11)"),
                    capture("03-destination-received-three")]
    route.log("split-source", 2, tab=1, condition="QAJournalTransfer(1,2) and QAJournalTransfer(1,2,2,3)",
              screenshot="04-partial-transfer-log")
    route.select_bank(2)
    route.steps += [wait("QABankSlot(2,13,2592,3)")]
    route.action("split_restore", "03E9", "QABankSlot(2,14,2589,11) and QABankEmpty(2,13)")
    route.select_bank(1)
    route.steps += [wait("QABankSlot(1,14,2592,7) and QABankEmpty(1,13)")]
    route.log("split-return", 2, tab=2, condition="QAJournalTransfer(2,1) and QAJournalTransfer(2,1,2,3)",
              screenshot="05-partial-return-log")
    # Stay in the item journal while changing the side tab. The tab snapshot and
    # the log can arrive together. Neither reply should trigger a second request.
    for tab, destination in ((1, 2), (2, 1)):
        stage = "switch-log-supplies" if tab == 1 else "switch-log-reserve"
        route.steps += [
            phase(stage), lua("QAJournalBegin(); QAJournalTabBefore = QAJournalTabUpdates"),
            {"op": "click_frame", "name": f"GuildBankTab{tab}Button", "timeout": 7},
            wait(f"QAJournalTabReady() and QAJournalReady('log', 2, {tab}) "
                 f"and QAJournalTransfer({tab},{destination},2,3)"),
            {"op": "wait", "seconds": 0.3},
        ]
        route.packets += [
            packet(stage + "-tab", "tx", "03E7", 1, stage=stage),
            packet(stage + "-request", "tx", "03EE", 1, 1, stage),
            packet(stage + "-reply", "rx", "03EE", 1, 46, stage),
        ]
    result = route.finish()
    result["description"] = "Bankkeeper checks a rejected split, a partial transfer and its merge into the original stack"
    return result


def property_route(leader):
    route = Route(leader)
    route.steps += [lua((HERE / "vault_properties.lua").read_text(encoding="utf-8"))]
    fixtures = (
        (10, "item:21865:3832:0:2728:2731:0:0:0:", "Soulcloth Vest",
         ("+10 All Stats", "Yellow Socket", "+9 Spell Power", "+12 Stamina"), "01-enchant-and-gems"),
        (11, "item:24583:0:0:0:0:0:-6:37:", "Outlander's Tunic of the Eagle",
         ("+24 Intellect", "+37 Stamina"), "02-suffix-and-stats"),
        (12, "item:20750:0:0:0:0:0:0:0:", "Wizard Oil", ("3 Charges",), "03-remaining-charges"),
    )
    for slot, attributes, title, labels, frame in fixtures:
        title_string = json.dumps(title)
        route.steps += [
            wait(f"QAPropertyAvailable({slot}, {title_string})"),
            {"op": "hover_frame", "name": f"GuildBankColumn1Button{slot}", "timeout": 8},
            wait(f"GameTooltip:IsVisible() and GameTooltip:IsOwned(GuildBankColumn1Button{slot})"),
            *([wait("QAPropertyLine('Soulcloth Shoulders') and QAPropertyLine('Soulcloth Gloves')")]
              if slot == 10 else []),
            lua(f"QAPropertyShow({slot}, {json.dumps(attributes)}, {title_string})"),
            lua("; ".join(f"assert(QAPropertyLine({json.dumps(label)}), {json.dumps(label)})" for label in labels)),
            capture(frame),
            lua("GameTooltip:Hide()"),
        ]
    route.packets += [
        # The sync fixture's 121-byte snapshot gains 33, 27 and 23 bytes.
        {"name": "property-snapshot", "direction": "rx", "opcode": "03E8",
         "minCount": 1, "minBytes": 204, "maxBytes": 204, "phase": "sync-open"},
        *[packet(f"property-no-write-{opcode}", "tx", opcode, 0)
          for opcode in ("03E9", "03EA", "03EB", "03EC", "03ED", "0231")],
    ]
    result = route.finish()
    result["description"] = f"{route.character} verifies isolated bank item links and tooltips"
    result["qaIsolatedGuildWriter"] = False
    return result


CHAT_CHECKS = (
    (10, "gems", "Soulcloth Vest", """assert(QAVaultChatLine('+10 All Stats') and
        QAVaultChatLine('+9 Spell Power') and QAVaultChatLine('+12 Stamina') and
        QAVaultChatLine('Yellow Socket'))"""),
    (11, "suffix", "Outlander's Tunic of the Eagle", """assert(QAVaultChatLine('+24 Intellect') and
        QAVaultChatLine('+37 Stamina'))"""),
    (12, "oil", "Wizard Oil", """assert(QAVaultChatLine('Use:'))"""),
)

def chat_route():
    route = Route(False)
    route.steps.append(lua((HERE / "vault_chat.lua").read_text(encoding="utf-8")))
    for slot, _, title, _ in CHAT_CHECKS:
        route.steps.append(wait(f"QAVaultChatRead({slot}, {json.dumps(title)})"))
    result = route.finish()
    result["description"] = "Read real guild-bank hyperlinks after sending them to self through stock chat"

    for index, (slot, topic, title, assertions) in enumerate(CHAT_CHECKS, 1):
        marker = f"chat-{topic}"
        result["steps"] += [
            phase(marker), lua(f"QAVaultChatSend({slot})"), wait("QAVaultChatVisible()", 25),
            {"op": "click_link", "name": "ChatFrame1", "dataFromGlobal": "QAVaultChatPayload", "timeout": 12},
            *([wait("QAVaultChatLine('Soulcloth Shoulders') and QAVaultChatLine('Soulcloth Gloves')")]
              if slot == 10 else []),
            lua(f"QAVaultChatAssert({slot}, {json.dumps(title)})\n{assertions}"),
            capture(f"0{index}-chat-{topic}"),
        ]
        result["qaPacketFrames"] += [
            packet(f"{marker}-send", "tx", "0095", 1, stage=marker),
            {"name": f"{marker}-message", "direction": "rx", "opcode": "0096",
             "minCount": 1, "phase": f"journal-{marker}"},
        ]

    result["steps"].append(lua("ItemRefTooltip:Hide()"))
    result["qaPacketFrames"] += [packet(f"chat-no-write-{opcode}", "tx", opcode, 0)
                                 for opcode in ("03E9", "03EA", "03EB", "03EC", "03ED", "0231")]
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    output = parser.parse_args().output
    output.mkdir(parents=True, exist_ok=True)
    for name, route in (
        ("leader", leader_route()), ("member", member_route()), ("split", split_route()),
        ("properties-leader", property_route(True)), ("properties-member", property_route(False)),
        ("chat", chat_route()),
    ):
        (output / f"{name}.json").write_text(json.dumps(route, indent=2) + "\n", encoding="utf-8")
