"""Regression checks for indirect world sends and movement acknowledgements."""

from pathlib import Path
from runpy import run_path
from types import SimpleNamespace
import unittest


scanner = run_path(str(Path(__file__).with_name("Inventory-WorldOpcodes.py")))
review_forwarding = scanner["review_forwarding"]


class ServiceSendInventoryTests(unittest.TestCase):
    auction = """
uint32 ListOpcode(EWowAuctionList List) {
    switch (List) {
    case EWowAuctionList::Owner: return WowOpcode::CMSG_AUCTION_LIST_OWNER_ITEMS;
    case EWowAuctionList::Bidder: return WowOpcode::CMSG_AUCTION_LIST_BIDDER_ITEMS;
    default: return WowOpcode::CMSG_AUCTION_LIST_ITEMS;
    }
}
void FWowPacketHandler::QueryAuctions(EWowAuctionList List, const FWowAuctionQuery& Query) {
    OnSendPacket.Execute(ListOpcode(List), Data);
}
"""
    stable = """
void FWowPacketHandler::RequestStableAction(uint16 Opcode, uint32 PetNumber) {
    OnSendPacket.Execute(Opcode, Data);
}
"""
    callers = """
Packets->RequestStableAction(HunterPet(Context) ? WowOpcode::CMSG_STABLE_SWAP_PET : WowOpcode::CMSG_UNSTABLE_PET, Held);
Packets->RequestStableAction(WowOpcode::CMSG_STABLE_PET);
Packets->RequestStableAction(WowOpcode::CMSG_BUY_STABLE_SLOT);
"""

    def scan(self, auction, stable, callers):
        sites = []
        def record(source, offset, expression, kind, sender):
            for value in scanner["values_in_expression"](expression) or [expression]:
                sites.append(value.removeprefix("WowOpcode::"))
        sources = [SimpleNamespace(path="Source/" + name, code=text) for name, text in (
            ("WowAuctionPackets.cpp", auction), ("WowHunterServicePackets.cpp", stable),
            ("LuaPetStableApi.cpp", callers))]
        scanner["scan_send_calls"](SimpleNamespace(out=record), sources)
        return sites

    def test_scoped_returns_and_lua_callers(self):
        self.assertCountEqual(self.scan(self.auction, self.stable, self.callers), [
            "CMSG_AUCTION_LIST_OWNER_ITEMS", "CMSG_AUCTION_LIST_BIDDER_ITEMS", "CMSG_AUCTION_LIST_ITEMS",
            "CMSG_STABLE_SWAP_PET", "CMSG_UNSTABLE_PET", "CMSG_STABLE_PET", "CMSG_BUY_STABLE_SLOT"])

    def test_keep_unknown_expressions_and_ignore_unwired_callers(self):
        auction = self.auction.replace("WowOpcode::CMSG_AUCTION_LIST_ITEMS", "OtherSelector(List)")
        sites = self.scan(auction, self.stable.replace("RequestStableAction", "Unrelated"), self.callers)
        self.assertIn("ListOpcode(List)", sites)
        self.assertIn("Opcode", sites)
        self.assertNotIn("CMSG_STABLE_PET", sites)
        self.assertIn("Unknown", self.scan("", self.stable, "Packets->RequestStableAction(Unknown);"))


class RootAcknowledgementInventoryTests(unittest.TestCase):
    def test_maps_only_root_order_and_keeps_deferred_send_a_forwarder(self):
        code = """
bool FWowPacketHandler::HandleMovementOrder(uint16 Opcode) {
    const uint16 AckOpcode = bRooted ? CMSG_FORCE_MOVE_ROOT_ACK : CMSG_FORCE_MOVE_UNROOT_ACK;
    SendMovementOrderAck(AckOpcode, Guid, Counter, Report);
}
void FWowPacketHandler::FinishVehicleSeatChange() {
    SendMovementOrderAck(Order.AckOpcode, Guid, Order.Counter, Pose);
}
void Unrelated() {
    SendMovementOrderAck(AckOpcode, Guid, Counter, Report);
    SendMovementOrderAck(Order.AckOpcode, Guid, Counter, Report);
}
"""
        sites = []
        inventory = SimpleNamespace(out=lambda source, offset, opcode, kind, sender: sites.append(opcode))
        source = SimpleNamespace(code=code, path="WowMovementPackets.cpp")
        call = "SendMovementOrderAck("

        def resolves(expression, position):
            offset = code.index(call + expression, position) + len(call)
            return review_forwarding(inventory, source, source.path, "SendMovementOrderAck", expression, offset, None)

        self.assertTrue(resolves("AckOpcode", 0))
        self.assertTrue(resolves("Order.AckOpcode", 0))
        self.assertFalse(resolves("AckOpcode", code.index("Unrelated")))
        self.assertFalse(resolves("Order.AckOpcode", code.index("Unrelated")))
        self.assertEqual(sites, ["CMSG_FORCE_MOVE_ROOT_ACK", "CMSG_FORCE_MOVE_UNROOT_ACK"])

        source.code = code.replace("bRooted ?", "bFlying ?")
        self.assertFalse(resolves("AckOpcode", 0))
        self.assertEqual(len(sites), 2)


if __name__ == "__main__":
    unittest.main()
