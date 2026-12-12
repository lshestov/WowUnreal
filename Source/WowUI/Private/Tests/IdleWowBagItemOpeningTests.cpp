#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
#include "Misc/ScopeExit.h"
#include "Net/WowWorldSocket.h"
#include "UObject/StrongObjectPtr.h"
#include "WowConnectionManager.h"
#include "WowLuaVM.h"
#include "../LuaApi/LuaApiRegistry.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowBagItemOpeningTest, "WowUnreal.Hud.BagItemOpening",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowBagItemOpeningTest::RunTest(const FString&)
{
    const TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    Connection->State = EWowSessionState::WorldInGame;
    Connection->WorldSocket = MakeShared<FWowWorldSocket, ESPMode::ThreadSafe>();
    auto& Socket = *Connection->WorldSocket;
    auto& Packets = Connection->PacketHandler;
    auto& Entities = Packets.EntityManager;

    Entities.LocalPlayerGuid = 1;
    auto& Player = Entities.PromoteToTyped(1, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    const auto AddItem = [&Entities, &Packets](uint32 Guid, uint32 Id, uint32 Flags, uint32 InstanceFlags, uint32 Spell = 0)
    {
        auto& Item = Entities.PromoteToTyped(Guid, WowTypeMask::OBJECT | WowTypeMask::ITEM);
        Item.Entry = Id;
        Item.SetField(ItemField::OWNER, 1);
        Item.SetField(ItemField::STACK_COUNT, 1);
        Item.SetField(ItemField::FLAGS, InstanceFlags);
        FWowItemTemplate& Template = Packets.ItemTemplates.Add(Id);
        Template.Id = Id;
        Template.Flags = Flags;
        Template.UseSpellId = Spell;
    };
    AddItem(2, 9539, 4, 0);
    AddItem(3, 4632, 4, 0);
    AddItem(4, 118, 0, 0, 439);
    AddItem(5, 5043, 0x200, 8);
    AddItem(6, 2589, 0, 0);
    Player.SetField(PlayerField::PACK_SLOT_START, 2);
    Player.SetField(PlayerField::PACK_SLOT_START + 2, 3);
    Player.SetField(PlayerField::PACK_SLOT_START + 4, 4);
    Player.SetField(PlayerField::PACK_SLOT_START + 6, 6);
    Player.SetField(PlayerField::INV_SLOT_HEAD + 19 * 2, 7);
    auto& Bag = Entities.PromoteToTyped(7, WowTypeMask::OBJECT | WowTypeMask::ITEM | WowTypeMask::CONTAINER);
    Bag.SetField(ContainerField::NUM_SLOTS, 6);
    Bag.SetField(ContainerField::SLOT_1 + 2, 5);

    FWowLuaVM Lua;
    if (!TestTrue(TEXT("Initialize Lua with its production bag bindings"), Lua.Initialize())) return false;
    FWowLuaContext Context;
    Context.ConnectionManager = Connection.Get();
    Context.EntityManager = &Entities;
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT { WowLuaApi::ClearContext(Lua.GetState()); };

    const auto ExpectFrame = [this, &Socket](const TArray<uint8>& Expected)
    {
        FWowWorldSocket::FQueuedPacket Packet;
        if (TestTrue(TEXT("Action queues a packet"), Socket.SendQueue.Dequeue(Packet)))
            TestTrue(TEXT("World header, opcode, bag, and slot bytes match"), Packet.Frame == Expected);
    };

    TestTrue(TEXT("Backpack item advertises loot and ignores duplicate clicks in flight"), Lua.ExecuteString(TEXT(
        "assert(select(6,GetContainerItemInfo(0,1))); UseContainerItem(0,1); UseContainerItem(0,1)")));
    ExpectFrame({0,6, 0xAC,0,0,0, 0xFF,0x17});
    TestTrue(TEXT("Only one request for the pending item"), Packets.PendingLootGuid == 2 && Socket.SendQueue.IsEmpty());

    Packets.HandlePacket(WowOpcode::SMSG_LOOT_RESPONSE, {2,0,0,0,0,0,0,0, 1,0,0,0,0,0});
    TestTrue(TEXT("The normal loot handler receives the matching response"), Packets.Loot.Open && Packets.Loot.Guid == 2 && !Packets.PendingLootGuid);
    TestTrue(TEXT("Use a locked item while an older loot window is open"), Lua.ExecuteString(TEXT("UseContainerItem(0,2)")));
    ExpectFrame({0,12, 0x5F,0x01,0,0, 2,0,0,0,0,0,0,0});
    ExpectFrame({0,6, 0xAC,0,0,0, 0xFF,0x18});
    Packets.HandlePacket(WowOpcode::SMSG_LOOT_RELEASE_RESPONSE, {2,0,0,0,0,0,0,0, 1});
    TestEqual(TEXT("Release for the old window preserves the new item request"), Packets.PendingLootGuid, uint64(3));
    Packets.HandlePacket(WowOpcode::SMSG_INVENTORY_CHANGE_FAILURE, {36, 3,0,0,0,0,0,0,0, 0,0,0,0,0,0,0,0, 0});
    TestTrue(TEXT("The server's locked-item error clears the request without loot"), !Packets.PendingLootGuid && !Packets.Loot.Open);
    TestTrue(TEXT("Retry the denied item"), Lua.ExecuteString(TEXT("UseContainerItem(0,2)")));
    ExpectFrame({0,6, 0xAC,0,0,0, 0xFF,0x18});
    Packets.HandlePacket(WowOpcode::SMSG_INVENTORY_CHANGE_FAILURE, {36, 3,0,0,0,0,0,0,0, 0,0,0,0,0,0,0,0, 0});

    TestTrue(TEXT("The actual wrapped instance uses its equipped bag wire slot and does not start loot"), Lua.ExecuteString(TEXT(
        "assert(not select(6,GetContainerItemInfo(1,2))); UseContainerItem(1,2)")));
    ExpectFrame({0,6, 0xAC,0,0,0, 0x13,0x01});
    TestEqual(TEXT("A gift waits for an inventory update, without pending loot"), Packets.PendingLootGuid, uint64(0));
    if (auto* Gift = Entities.FindItem(5)) Gift->SetField(ItemField::FLAGS, 0);
    TestTrue(TEXT("The same template without the wrapped flag cannot send open"), Lua.ExecuteString(TEXT("UseContainerItem(1,2)")));
    TestTrue(TEXT("An ordinary inert item does not send a request"), Lua.ExecuteString(TEXT("UseContainerItem(0,4)")) && Socket.SendQueue.IsEmpty());

    TestTrue(TEXT("Use a normal consumable"), Lua.ExecuteString(TEXT("UseContainerItem(0,3)")));
    FWowWorldSocket::FQueuedPacket Use;
    if (TestTrue(TEXT("A consumable queues its normal use packet"), Socket.SendQueue.Dequeue(Use)))
        TestEqual(TEXT("Consumable uses CMSG_USE_ITEM"), Use.Opcode, uint32(0xAB));
    TestTrue(TEXT("The consumable sends no second packet"), Socket.SendQueue.IsEmpty());
    Packets.QuestLog.AddDefaulted_GetRef().QuestId = 783;
    Packets.QuestTemplates.Add(783).SourceItemId = 118;
    Packets.Merchant.Open = true;
    TestTrue(TEXT("A tracker row uses its inventory instance even with a vendor open"),
        Lua.ExecuteString(TEXT("UseQuestLogSpecialItem(1)")));
    FWowWorldSocket::FQueuedPacket Tracked;
    if (TestTrue(TEXT("One tracker click produces a request"), Socket.SendQueue.Dequeue(Tracked)))
    {
        TestEqual(TEXT("Tracker use cannot sell the item"), Tracked.Opcode, uint32(0xAB));
        TestTrue(TEXT("Backpack slot 25, spell 439, GUID 4, no explicit target"), Tracked.Frame.Num() == 30 &&
            Tracked.Frame[6] == 255 && Tracked.Frame[7] == 25 && Tracked.Frame[9] == 0xb7 && Tracked.Frame[10] == 1 &&
            Tracked.Frame[13] == 4 && Tracked.Frame[26] == 0);
    }
    Player.SetField(PlayerField::PACK_SLOT_START + 4, 0);
    TestTrue(TEXT("A cached item outside the bag and a quest ID used as a row cannot dispatch"),
        Lua.ExecuteString(TEXT("UseQuestLogSpecialItem(1); UseQuestLogSpecialItem(783)")) && Socket.SendQueue.IsEmpty());
    return true;
}
#endif
