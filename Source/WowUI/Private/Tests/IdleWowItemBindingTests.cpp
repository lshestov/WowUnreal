#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
#include "../LuaApi/LuaApiRegistry.h"
#include "Misc/ScopeExit.h"
#include "Net/WowWorldSocket.h"
#include "UObject/StrongObjectPtr.h"
#include "WowConnectionManager.h"
#include "WowLuaVM.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowItemBindingTest, "WowUnreal.Hud.InventoryBindingConfirmation",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowItemBindingTest::RunTest(const FString&)
{
    TStrongObjectPtr<UWowConnectionManager> Client{NewObject<UWowConnectionManager>()};
    Client->State = EWowSessionState::WorldInGame;
    Client->WorldSocket = MakeShared<FWowWorldSocket, ESPMode::ThreadSafe>();
    auto& Socket = *Client->WorldSocket;
    auto& Handler = Client->PacketHandler;
    auto& Entities = Handler.EntityManager;
    Entities.LocalPlayerGuid = 1;
    Entities.PromoteToTyped(1, WowTypeMask::PLAYER | WowTypeMask::UNIT);
    auto& Player = *Entities.FindPlayer(1);
    constexpr uint8 Chest = 4, DiceSlot = 23, BagRobe = 24;
    const auto SetSlot = [&](uint8 Slot, uint32 Item) { Player.SetField(PlayerField::INV_SLOT_HEAD + Slot * 2, Item); };
    const auto AddItem = [&](uint32 Guid, uint32 Entry, uint32 Bonding, bool bBound) {
        auto& Item = Entities.PromoteToTyped(Guid, WowTypeMask::ITEM);
        Item.Entry = Entry;
        Item.SetField(ItemField::STACK_COUNT, 1);
        Item.SetField(ItemField::FLAGS, bBound ? 1 : 0);
        auto& Template = Handler.ItemTemplates.FindOrAdd(Entry);
        Template.Id = Entry;
        Template.Bonding = Bonding;
    };
    AddItem(10, 36862, 3, false);
    AddItem(11, 36862, 3, false);
    AddItem(20, 2572, 2, true);
    AddItem(21, 6238, 2, false);
    AddItem(22, 6238, 2, false);
    SetSlot(DiceSlot, 10);
    SetSlot(BagRobe, 21);
    SetSlot(Chest, 20);

    FWowLuaContext Context;
    Context.ConnectionManager = Client.Get();
    Context.EntityManager = &Entities;
    FWowLuaVM Lua;
    if (!TestTrue(TEXT("Initialize Lua"), Lua.Initialize(false))) return false;
    WowLuaApi::RegisterAll(Lua.GetState());
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT { WowLuaApi::ClearContext(Lua.GetState()); };

    EWowItemBindPrompt Prompt = EWowItemBindPrompt::Equip;
    uint32 Index = 0;
    int32 Requests = 0;
    Client->OnItemBindPrompt.BindLambda([&](EWowItemBindPrompt Received, uint32 Token) {
        Prompt = Received;
        Index = Token;
        ++Requests;
        return true;
    });
    const auto ReadPacket = [&](uint16 Opcode) -> TArray<uint8> {
        FWowWorldSocket::FQueuedPacket Packet;
        if (!Socket.SendQueue.Dequeue(Packet) || Packet.Opcode != Opcode || Packet.Frame.Num() < 6) return {};
        return TArray<uint8>(Packet.Frame.GetData() + 6, Packet.Frame.Num() - 6);
    };
    const auto Equip = [&](uint32 Token) {
        return Lua.ExecuteString(FString::Printf(TEXT("EquipPendingItem(%u)"), Token));
    };

    Client->SendUseItem(255, DiceSlot, 10, 47776, 222);
    TestTrue(TEXT("An unbound use stages the exact cast without writing it"), Prompt == EWowItemBindPrompt::Use && Requests == 1 && Socket.SendQueue.IsEmpty());
    Client->FinishItemUseBinding(false);
    TestTrue(TEXT("Cancel discards consent even if Lua subsequently invokes confirm"),
        Lua.ExecuteString(TEXT("ConfirmBindOnUse()")) && Socket.SendQueue.IsEmpty());
    Client->SendUseItem(255, DiceSlot, 10, 47776, 222);
    SetSlot(DiceSlot, 11);
    TestTrue(TEXT("An identical entry at the original position cannot inherit consent"),
        Lua.ExecuteString(TEXT("ConfirmBindOnUse()")) && Socket.SendQueue.IsEmpty());
    SetSlot(DiceSlot, 10);
    Client->SendUseItem(255, DiceSlot, 10, 47776, 222);
    Client->SendSetSelection(333);
    TestEqual(TEXT("Selection changes while the use prompt is open"), ReadPacket(WowOpcode::CMSG_SET_SELECTION).Num(), 8);
    TestTrue(TEXT("Lua confirms only once"), Lua.ExecuteString(TEXT("ConfirmBindOnUse(); ConfirmBindOnUse()")));
    const auto Packet = ReadPacket(WowOpcode::CMSG_USE_ITEM);
    const auto Expected = UWowConnectionManager::BuildUseItemPacket(255, DiceSlot, 10, 47776, 222, 0, 0);
    TestTrue(TEXT("Use preserves the original item and target on the wire"), Packet == Expected && Socket.SendQueue.IsEmpty());

    Client->PickupInventoryItemCursor(Chest, 2572, FString());
    TestTrue(TEXT("A reverse drag stages the bind while leaving the cursor held"),
        !Client->PlaceCursorIntoContainerSlot(255, BagRobe) && Prompt == EWowItemBindPrompt::Equip &&
        Client->HasCursorItemPayload() && Socket.SendQueue.IsEmpty());
    const uint32 StaleIndex = Index;
    SetSlot(BagRobe, 22);
    TestTrue(TEXT("Confirmation cannot equip a replacement robe with the same entry"),
        Equip(StaleIndex) && !Client->HasCursorItemPayload() && Socket.SendQueue.IsEmpty());
    Client->PickupInventoryItemCursor(Chest, 2572, FString());
    Client->PlaceCursorIntoContainerSlot(255, BagRobe);
    TestTrue(TEXT("The previous popup cannot approve a later swap"), Equip(StaleIndex) && Socket.SendQueue.IsEmpty());
    const TArray<uint8> Swap{255, BagRobe, 255, Chest};
    TestTrue(TEXT("The current popup writes the original reverse exchange exactly once"),
        Equip(Index) && ReadPacket(WowOpcode::CMSG_SWAP_ITEM) == Swap && !Client->HasCursorItemPayload() && Socket.SendQueue.IsEmpty());

    TestTrue(TEXT("Auto-equip stages a separate stock prompt"), !Client->SendAutoEquipItem(255, BagRobe) &&
        Prompt == EWowItemBindPrompt::AutoEquip && Client->HasCursorItemPayload() && Socket.SendQueue.IsEmpty());
    const TArray<uint8> AutoEquip{255, BagRobe};
    TestTrue(TEXT("Confirmed auto-equip preserves the two-byte server action"),
        Equip(Index) && ReadPacket(WowOpcode::CMSG_AUTOEQUIP_ITEM) == AutoEquip && Socket.SendQueue.IsEmpty());
    Client->PickupBagItemCursor(255, DiceSlot, 36862);
    const int32 BeforeBlocked = Requests;
    TestTrue(TEXT("A different cursor item cannot authorize or be replaced by an equip request"),
        !Client->SendAutoEquipItem(255, BagRobe) && Client->GetCursorItem() && Client->GetCursorItem()->Guid == 10 &&
        Requests == BeforeBlocked && Socket.SendQueue.IsEmpty());
    Client->ClearCursorPayload();
    Handler.ItemTemplates.FindChecked(6238).RequiredLevel = 5;
    Player.SetField(UnitField::LEVEL, 4);
    TestTrue(TEXT("An item above the player level gives no binding dialog or packet"),
        !Client->SendAutoEquipItem(255, BagRobe) && Requests == BeforeBlocked && Socket.SendQueue.IsEmpty());
    Player.SetField(UnitField::LEVEL, 5);
    Handler.CurrentBankerGuid = 99;
    AddItem(30, 21841, 2, false);
    SetSlot(25, 30);
    TestTrue(TEXT("Storage before the bank bag sockets does not bind"),
        Client->SendSwapItem(255, 25, 255, 66) && ReadPacket(WowOpcode::CMSG_SWAP_ITEM).Num() == 4);
    for (uint8 BankSlot : {uint8(67), uint8(73)})
    {
        TestTrue(TEXT("Bank bag sockets require confirmation"),
            !Client->SendSwapItem(255, 25, 255, BankSlot) && Prompt == EWowItemBindPrompt::Equip && Socket.SendQueue.IsEmpty());
        Client->ClearPendingItemBinding();
        TestTrue(TEXT("Closing the window revokes consent"), Equip(Index) && Socket.SendQueue.IsEmpty());
    }
    Handler.CurrentBankerGuid = 0;
    Client->OnItemBindPrompt.BindLambda([](EWowItemBindPrompt, uint32) { return false; });
    Client->SendUseItem(255, DiceSlot, 10, 47776);
    TestTrue(TEXT("A prompt that cannot be shown discards its pending cast"),
        Lua.ExecuteString(TEXT("ConfirmBindOnUse()")) && Socket.SendQueue.IsEmpty());
    Entities.FindItem(10)->SetField(ItemField::FLAGS, 1);
    const int32 PreviousRequests = Requests;
    Client->SendUseItem(255, DiceSlot, 10, 47776);
    TestTrue(TEXT("A bound instance goes directly to the server"), Requests == PreviousRequests &&
        !ReadPacket(WowOpcode::CMSG_USE_ITEM).IsEmpty() && Socket.SendQueue.IsEmpty());

    Client->OnItemBindPrompt.BindLambda([&](EWowItemBindPrompt Received, uint32 Token)
    {
        Prompt = Received;
        Index = Token;
        ++Requests;
        return true;
    });
    const auto AddCold = [&](uint32 Guid, uint32 Entry, uint8 Slot)
    {
        AddItem(Guid, Entry, 0, false);
        Handler.ItemTemplates.Remove(Entry);
        SetSlot(Slot, Guid);
    };
    const auto ExpectsQuery = [&](uint32 Entry)
    {
        TArray<uint8> Expected;
        Expected.Append(reinterpret_cast<const uint8*>(&Entry), sizeof(Entry));
        return ReadPacket(WowOpcode::CMSG_ITEM_QUERY_SINGLE) == Expected && Socket.SendQueue.IsEmpty();
    };
    const auto TemplateReply = [](uint32 Entry, uint32 Type, uint32 Bonding)
    {
        TArray<uint8> Reply;
        Reply.Append(reinterpret_cast<const uint8*>(&Entry), sizeof(Entry));
        Reply.AddZeroed(12); // Class, subclass, sound override.
        Reply.Append({'T', 'e', 's', 't', 0, 0, 0, 0});
        const int32 Fixed = Reply.AddZeroed(88 + 196);
        FMemory::Memcpy(Reply.GetData() + Fixed + 24, &Type, sizeof(Type));
        FMemory::Memcpy(Reply.GetData() + Fixed + 88 + 196 - 4, &Bonding, sizeof(Bonding));
        Reply.AddZeroed(1 + 116); // Empty description and trailing template fields.
        return Reply;
    };
    const auto Answer = [&](uint32 Entry, uint32 Type, uint32 Bonding)
    {
        Handler.HandlePacket(WowOpcode::SMSG_ITEM_QUERY_SINGLE_RESPONSE, TemplateReply(Entry, Type, Bonding));
    };

    constexpr uint32 ColdOrdinary = 10045;
    AddCold(40, ColdOrdinary, DiceSlot);
    TestTrue(TEXT("One right click against a cold template requests only metadata even during repeated input"),
        Lua.ExecuteString(TEXT("UseContainerItem(0,1); UseContainerItem(0,1); UseContainerItem(0,1)")) &&
        ExpectsQuery(ColdOrdinary));
    auto Partial = TemplateReply(ColdOrdinary, 7, 0);
    Partial.Pop();
    Handler.HandlePacket(WowOpcode::SMSG_ITEM_QUERY_SINGLE_RESPONSE, Partial);
    TestTrue(TEXT("Neither an unrelated inventory repaint nor a truncated template runs the action"),
        Socket.SendQueue.IsEmpty() && !Handler.ItemTemplates.Contains(ColdOrdinary));
    Handler.OnPlayerInventoryUpdate.Broadcast();
    TestTrue(TEXT("An inventory repaint alone remains silent"), Socket.SendQueue.IsEmpty());
    Answer(ColdOrdinary, 7, 0);
    const TArray<uint8> EquipFromBackpack{255, DiceSlot};
    TestTrue(TEXT("The valid response equips once without another click"),
        ReadPacket(WowOpcode::CMSG_AUTOEQUIP_ITEM) == EquipFromBackpack && Socket.SendQueue.IsEmpty());
    Answer(ColdOrdinary, 7, 0);
    TestTrue(TEXT("A duplicate reply or repeated click against the unconfirmed move sends nothing"),
        Lua.ExecuteString(TEXT("UseContainerItem(0,1)")) && Socket.SendQueue.IsEmpty());

    AddCold(41, 2575, BagRobe);
    Client->RequestItemTemplate(2575, /*bAppearanceOnly=*/true);
    TestTrue(TEXT("Appearance queues one query before the user acts"), ExpectsQuery(2575));
    const int32 BeforePrompt = Requests;
    TestTrue(TEXT("Reverse drag joins the appearance query and keeps the original worn item on the cursor"),
        Lua.ExecuteString(TEXT("PickupInventoryItem(5); PickupContainerItem(0,2); PickupContainerItem(0,2); assert(CursorHasItem())")) &&
        Socket.SendQueue.IsEmpty() && !Handler.AppearanceOnlyItemQueries.Contains(2575) && Requests == BeforePrompt);
    Answer(2575, 20, 2);
    TestTrue(TEXT("The delayed BoE swap stages exactly one normal confirmation and waits for consent"),
        Requests == BeforePrompt + 1 && Prompt == EWowItemBindPrompt::Equip &&
        Client->GetCursorItem() && Client->GetCursorItem()->Guid == 20 && Socket.SendQueue.IsEmpty());
    const uint32 ColdSwapIndex = Index;
    Answer(2575, 20, 2);
    int32 ReentrantSwaps = 0;
    const auto ReentrantSwap = Client->OnCursorChanged.AddLambda([&]
    {
        if (Client->HasCursorPayload()) return;
        ++ReentrantSwaps;
        Client->SendSwapItem(255, Chest, 255, BagRobe);
    });
    TestTrue(TEXT("Only the valid confirmation sends one swap even during a reentrant cursor update"),
        Requests == BeforePrompt + 1 && Equip(ColdSwapIndex) && ReentrantSwaps == 1 &&
        Requests == BeforePrompt + 1 && ReadPacket(WowOpcode::CMSG_SWAP_ITEM) == Swap &&
        Equip(ColdSwapIndex) && Socket.SendQueue.IsEmpty());
    Client->OnCursorChanged.Remove(ReentrantSwap);

    AddCold(42, 6098, BagRobe);
    TestTrue(TEXT("A cold item dropped into the chest slot is deferred"),
        Lua.ExecuteString(TEXT("PickupContainerItem(0,2); PickupInventoryItem(5); assert(CursorHasItem())")) &&
        ExpectsQuery(6098));
    AddItem(43, 2572, 2, true);
    SetSlot(Chest, 43);
    Handler.OnPlayerInventoryUpdate.Broadcast();
    SetSlot(Chest, 20);
    Answer(6098, 20, 0);
    TestTrue(TEXT("Replacing the destination even with the same entry cancels the old drop"),
        Socket.SendQueue.IsEmpty() && Client->HasCursorItemPayload());
    Client->ClearCursorPayload();

    AddCold(44, 6264, BagRobe);
    TestTrue(TEXT("The cold model drop is pending"), Lua.ExecuteString(TEXT("PickupContainerItem(0,2); AutoEquipCursorItem()")) &&
        ExpectsQuery(6264));
    TestTrue(TEXT("Clearing the cursor and picking the identical item up again cancels the earlier drop"),
        Lua.ExecuteString(TEXT("ClearCursor(); PickupContainerItem(0,2); assert(CursorHasItem())")));
    Answer(6264, 20, 0);
    TestTrue(TEXT("The second cursor selection cannot resume the canceled drop"),
        Socket.SendQueue.IsEmpty() && Client->HasCursorItemPayload());
    Client->ClearCursorPayload();

    AddCold(45, 3328, BagRobe);
    TestTrue(TEXT("A cold right click awaiting a reply can be explicitly canceled with no cursor"),
        Lua.ExecuteString(TEXT("UseContainerItem(0,2)")) && ExpectsQuery(3328) &&
        Client->CancelDeferredEquipment() && !Client->HasCursorPayload());
    Answer(3328, 20, 0);
    TestTrue(TEXT("Canceled right click stays canceled"), Socket.SendQueue.IsEmpty());

    AddCold(46, 2562, BagRobe);
    Client->SendAutoEquipItemToSlot(255, BagRobe, 46, Chest);
    TestTrue(TEXT("A direct equip-to-slot defers while the current template is missing"),
        ExpectsQuery(2562));
    TArray<uint8> NewWorld;
    NewWorld.AddZeroed(20);
    NewWorld[0] = 1;
    Handler.HandlePacket(WowOpcode::SMSG_NEW_WORLD, NewWorld);
    Answer(2562, 20, 0);
    TestTrue(TEXT("World replacement cancels an action even though the same player still owns the item"),
        Handler.CurrentMapId == 1 && Handler.EntityManager.FindItem(46) && Socket.SendQueue.IsEmpty());

    AddCold(47, 118, BagRobe);
    TestTrue(TEXT("A right click with no template cannot guess an item type"),
        Lua.ExecuteString(TEXT("UseContainerItem(0,2)")) && ExpectsQuery(118));
    Answer(118, 0, 0);
    TestTrue(TEXT("An eventual non-equipment template never turns the old click into an equip"),
        Socket.SendQueue.IsEmpty() && Requests == BeforePrompt + 1);

    AddCold(48, 2576, BagRobe);
    Client->SendAutoEquipItemToSlot(255, BagRobe, 48, Chest);
    TestTrue(TEXT("An eligible specified slot also queries first"), ExpectsQuery(2576));
    Answer(2576, 20, 0);
    const TArray<uint8> SpecifiedSlot{48, 0, 0, 0, 0, 0, 0, 0, Chest};
    TestTrue(TEXT("A ready template sends the original item GUID and selected equipment slot"),
        ReadPacket(WowOpcode::CMSG_AUTOEQUIP_ITEM_SLOT) == SpecifiedSlot && Socket.SendQueue.IsEmpty());

    constexpr uint32 DeniedEntry = 2577;
    AddCold(49, DeniedEntry, BagRobe);
    Client->RequestItemTemplate(DeniedEntry, /*bAppearanceOnly=*/true);
    TestTrue(TEXT("The denied item starts with one appearance request"), ExpectsQuery(DeniedEntry));
    TestTrue(TEXT("A real click raises the request and waits for its result"),
        Lua.ExecuteString(TEXT("UseContainerItem(0,2)")) && Client->DeferredEquipment.IsSet() &&
        !Handler.AppearanceOnlyItemQueries.Contains(DeniedEntry) && Socket.SendQueue.IsEmpty());
    const uint32 RejectedWireEntry = DeniedEntry | 0x80000000u;
    TArray<uint8> Rejected;
    Rejected.Append(reinterpret_cast<const uint8*>(&RejectedWireEntry), sizeof(RejectedWireEntry));
    Handler.HandlePacket(WowOpcode::SMSG_ITEM_QUERY_SINGLE_RESPONSE, Rejected);
    TestTrue(TEXT("A negative reply cancels the equipment wait without an inventory update"),
        !Client->DeferredEquipment && Handler.MissingItemTemplates.Contains(DeniedEntry) && Socket.SendQueue.IsEmpty());
    TestTrue(TEXT("Repeated input cannot revive a denied wait"),
        Lua.ExecuteString(TEXT("UseContainerItem(0,2); UseContainerItem(0,2)")) &&
        !Client->DeferredEquipment && Socket.SendQueue.IsEmpty());
    Answer(DeniedEntry, 20, 0);
    TestTrue(TEXT("A later successful cache fill cannot execute denied input"), Socket.SendQueue.IsEmpty());

    AddCold(50, 2578, BagRobe);
    TestTrue(TEXT("A cold item on the cursor waits before changing a slot"),
        Lua.ExecuteString(TEXT("PickupContainerItem(0,2); PickupInventoryItem(5); assert(CursorHasItem())")) &&
        ExpectsQuery(2578));
    Answer(2578, 20, 2);
    const uint32 SupersededPrompt = Index;
    TestTrue(TEXT("The delayed item is ready for confirmation"), Client->PendingItemBinding.IsSet());
    SetSlot(Chest, 43);
    Handler.OnPlayerInventoryUpdate.Broadcast();
    SetSlot(Chest, 20);
    TestTrue(TEXT("A slot replacement invalidates the consent even if the original item returns"),
        !Client->PendingItemBinding && Equip(SupersededPrompt) && Socket.SendQueue.IsEmpty());
    Client->ClearCursorPayload();

    AddCold(51, 2579, BagRobe);
    TestTrue(TEXT("A replacement action waits on its own template"),
        Lua.ExecuteString(TEXT("PickupContainerItem(0,2); PickupInventoryItem(5); assert(CursorHasItem())")) &&
        ExpectsQuery(2579));
    Answer(2579, 20, 2);
    const uint32 OldCursorPrompt = Index;
    TestTrue(TEXT("The second delayed item is ready for confirmation"), Client->PendingItemBinding.IsSet());
    TestTrue(TEXT("Replacing the cursor revokes consent even after picking up the same item again"),
        Lua.ExecuteString(TEXT("ClearCursor(); PickupContainerItem(0,2); assert(CursorHasItem())")) &&
        !Client->PendingItemBinding && Equip(OldCursorPrompt) && Socket.SendQueue.IsEmpty());
    Client->ClearCursorPayload();
    return true;
}
#endif
