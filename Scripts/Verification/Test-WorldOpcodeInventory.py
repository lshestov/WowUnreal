"""Regression checks for the ordinary root and unroot acknowledgement classifier."""

from pathlib import Path
from runpy import run_path
from types import SimpleNamespace
import unittest


review_forwarding = run_path(str(Path(__file__).with_name("Inventory-WorldOpcodes.py")))["review_forwarding"]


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
