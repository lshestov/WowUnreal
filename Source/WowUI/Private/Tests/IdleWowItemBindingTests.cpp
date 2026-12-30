#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
#include "../LuaApi/LuaApiRegistry.h"
#include "Formats/Dbc/DbcStore.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/ScopeExit.h"
#include "Mpq/MpqManager.h"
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
        Client->CancelDeferredItemAction() && !Client->HasCursorPayload());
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
        Lua.ExecuteString(TEXT("UseContainerItem(0,2)")) && Client->DeferredItemAction.IsSet() &&
        !Handler.AppearanceOnlyItemQueries.Contains(DeniedEntry) && Socket.SendQueue.IsEmpty());
    const uint32 RejectedWireEntry = DeniedEntry | 0x80000000u;
    TArray<uint8> Rejected;
    Rejected.Append(reinterpret_cast<const uint8*>(&RejectedWireEntry), sizeof(RejectedWireEntry));
    Handler.HandlePacket(WowOpcode::SMSG_ITEM_QUERY_SINGLE_RESPONSE, Rejected);
    TestTrue(TEXT("A negative reply cancels the equipment wait without an inventory update"),
        !Client->DeferredItemAction && Handler.MissingItemTemplates.Contains(DeniedEntry) && Socket.SendQueue.IsEmpty());
    TestTrue(TEXT("Repeated input cannot revive a denied wait"),
        Lua.ExecuteString(TEXT("UseContainerItem(0,2); UseContainerItem(0,2)")) &&
        !Client->DeferredItemAction && Socket.SendQueue.IsEmpty());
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

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDeferredItemActionsTest, "WowUnreal.Hud.DeferredItemActions",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FDeferredItemActionsTest::RunTest(const FString&)
{
    auto& Dbc = FDbcStore::Get();
    if (!Dbc.IsLoaded())
    {
        FString DataPath;
        FMpqManager Mpq;
        if (!TestTrue(TEXT("Load the client spell records"),
            FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath) &&
            Mpq.Initialize(DataPath) && Dbc.LoadAll(Mpq))) return false;
    }

    TStrongObjectPtr<UWowConnectionManager> Client{NewObject<UWowConnectionManager>()};
    Client->State = EWowSessionState::WorldInGame;
    Client->WorldSocket = MakeShared<FWowWorldSocket, ESPMode::ThreadSafe>();
    auto& Queue = Client->WorldSocket->SendQueue;
    auto& H = Client->PacketHandler;
    H.EntityManager.LocalPlayerGuid = 1;
    auto& Player = H.EntityManager.PromoteToTyped(1, WowTypeMask::PLAYER | WowTypeMask::UNIT);
    Player.SetField(UnitField::LEVEL, 20);
    FWowLuaVM Lua;
    if (!TestTrue(TEXT("Initialize Lua"), Lua.Initialize(false))) return false;
    FWowLuaContext Context;
    Context.ConnectionManager = Client.Get();
    Context.EntityManager = &H.EntityManager;
    WowLuaApi::RegisterAll(Lua.GetState());
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT { WowLuaApi::ClearContext(Lua.GetState()); };

    const auto AddCold = [&](uint32 Guid, uint32 Entry)
    {
        auto& Item = H.EntityManager.PromoteToTyped(Guid, WowTypeMask::ITEM);
        Item.Entry = Entry;
        Item.SetField(ItemField::STACK_COUNT, 2);
        Item.SetField(ItemField::OWNER, 1);
        Player.SetField(PlayerField::PACK_SLOT_START, Guid);
        H.OnPlayerInventoryUpdate.Broadcast();
    };
    const auto ReadPacket = [&](uint16 ExpectedOpcode) -> TArray<uint8>
    {
        FWowWorldSocket::FQueuedPacket Packet;
        if (!Queue.Dequeue(Packet) || Packet.Opcode != ExpectedOpcode || Packet.Frame.Num() < 6) return {};
        return TArray<uint8>(Packet.Frame.GetData() + 6, Packet.Frame.Num() - 6);
    };
    const auto ExpectsQuery = [&](uint32 Entry)
    {
        const auto Payload = ReadPacket(WowOpcode::CMSG_ITEM_QUERY_SINGLE);
        return Payload.Num() == 4 && FMemory::Memcmp(Payload.GetData(), &Entry, 4) == 0 && Queue.IsEmpty();
    };
    const auto Answer = [&](uint32 Entry, uint32 InventoryType, uint32 Bonding, uint32 Class = 4,
        uint32 Subclass = 0, uint32 Spell = 0)
    {
        TArray<uint8> Reply;
        const auto Word = [&](int32 Offset, uint32 Value) { FMemory::Memcpy(Reply.GetData() + Offset, &Value, sizeof(Value)); };
        Reply.AddZeroed(16); // Entry, class, subclass, sound override.
        Word(0, Entry);
        Word(4, Class);
        Word(8, Subclass);
        Reply.Append({'T', 'e', 's', 't', 0, 0, 0, 0});
        const int32 Fixed = Reply.AddZeroed(88 + 196);
        Word(Fixed + 24, InventoryType);
        Word(Fixed + 88 + 72, Spell); // First use spell, after scaling, damage, armor and resistances.
        Word(Fixed + 88 + 196 - 4, Bonding);
        Reply.AddZeroed(1 + 116);
        H.HandlePacket(WowOpcode::SMSG_ITEM_QUERY_SINGLE_RESPONSE, Reply);
    };
    const auto Used = [&](uint64 Guid, uint32 Spell, uint64 Target)
    {
        const auto Payload = ReadPacket(WowOpcode::CMSG_USE_ITEM);
        if (Payload.Num() < 24) return false;
        return Payload == UWowConnectionManager::BuildUseItemPacket(255, 23, Guid, Spell, Target, 0, Payload[2]) &&
            Queue.IsEmpty();
    };
    constexpr int32 Button = 11;
    H.ActionButtons.SetNumZeroed(144);
    const auto Assign = [&](uint32 Packed)
    {
        H.ActionButtons[Button] = Packed;
        H.OnActionButtonsUpdated.Broadcast();
    };
    const TArray<uint8> AutoEquip{255, 23};
    uint32 Consent = 0;
    int32 Prompts = 0;
    Client->OnItemBindPrompt.BindLambda([&](EWowItemBindPrompt Prompt, uint32 Index)
    {
        TestTrue(TEXT("Cold explicit equipment has the stock equip prompt"), Prompt == EWowItemBindPrompt::Equip);
        Consent = Index;
        ++Prompts;
        return true;
    });

    AddCold(20, 38);
    TestTrue(TEXT("The /equip item reference retains the owned item while looking up stats"),
        Lua.ExecuteString(TEXT("EquipItemByName('item:38'); EquipItemByName('item:38')")) && ExpectsQuery(38));
    Answer(38, 4, 0);
    TestTrue(TEXT("The original /equip reference writes one auto-equip"),
        ReadPacket(WowOpcode::CMSG_AUTOEQUIP_ITEM) == AutoEquip && Queue.IsEmpty());
    Answer(38, 4, 0);
    TestTrue(TEXT("A subsequent duplicate reply is silent"), Queue.IsEmpty());

    AddCold(21, 6238);
    TestTrue(TEXT("The /equipslot entry defers an unknown BoE robe"),
        Lua.ExecuteString(TEXT("EquipItemByName('item:6238',5)")) && ExpectsQuery(6238));
    Answer(6238, 20, 2);
    TestTrue(TEXT("Stats alone do not consent to deferred BoE"), Prompts == 1 && Consent && Queue.IsEmpty());
    const TArray<uint8> EquipToChest{21, 0, 0, 0, 0, 0, 0, 0, 4};
    TestTrue(TEXT("The BoE confirmation writes the original GUID to the specified slot once"),
        Client->FinishItemEquipBinding(Consent, true) &&
        ReadPacket(WowOpcode::CMSG_AUTOEQUIP_ITEM_SLOT) == EquipToChest && !Client->FinishItemEquipBinding(Consent, true));

    AddCold(22, 10045);
    Assign(0x80000000u | 10045);
    Client->UseActionSlot(Button);
    TestTrue(TEXT("An item button pins the owned source, not a reconstruction after the reply"), ExpectsQuery(10045));
    Answer(10045, 7, 0);
    TestTrue(TEXT("The unchanged button auto-equips once"),
        ReadPacket(WowOpcode::CMSG_AUTOEQUIP_ITEM) == AutoEquip && Queue.IsEmpty());

    AddCold(23, 2572);
    Assign(0x40000001u);
    Client->OnMacroUse.BindLambda([&](uint32)
    {
        return Lua.ExecuteString(TEXT("EquipItemByName('item:2572')"));
    });
    Client->UseActionSlot(Button);
    TestTrue(TEXT("The action bar macro issues one query"), ExpectsQuery(2572));
    Assign(0);
    Assign(0x40000001u);
    Answer(2572, 20, 2);
    TestTrue(TEXT("Replacing and restoring a macro button revokes the earlier choice"), Prompts == 1 && Queue.IsEmpty());

    AddCold(24, 4540);
    Assign(0x80000000u | 4540);
    Client->UseActionSlot(Button);
    Client->UseActionSlot(Button);
    TestTrue(TEXT("A cold food button starts one metadata lookup"), ExpectsQuery(4540));
    Answer(4540, 0, 0, 0, 5, 433);
    TestTrue(TEXT("The self-only food consumes from the original GUID without another click"), Used(24, 433, 0));
    Client->UseActionSlot(Button);
    TestTrue(TEXT("An extra click cannot use the same stack twice before a response"), Queue.IsEmpty());

    AddCold(25, 118);
    TestTrue(TEXT("The /use item reference captures the explicit player target"),
        Lua.ExecuteString(TEXT("UseItemByName('item:118','player')")) && ExpectsQuery(118));
    Answer(118, 0, 0, 0, 1, 439);
    TestTrue(TEXT("The ordinary potion preserves the captured target and original stack"), Used(25, 439, 1));

    AddCold(26, 117);
    TestTrue(TEXT("A bag click on a cold consumable also waits for the template"),
        Lua.ExecuteString(TEXT("UseContainerItem(0,1)")) && ExpectsQuery(117));
    Answer(117, 0, 0, 0, 5, 433);
    TestTrue(TEXT("The bag cold path uses the original stack rather than treating it as equipment"), Used(26, 433, 0));

    AddCold(27, 159);
    Assign(0x80000000u | 159);
    Client->UseActionSlot(Button);
    TestTrue(TEXT("An unconfirmed action is pending before changing pages"), ExpectsQuery(159));
    TestTrue(TEXT("Paging away and back changes the visible context twice"), Client->ChangeActionBarPage(2) &&
        Client->ChangeActionBarPage(1));
    Answer(159, 0, 0, 0, 5, 433);
    TestTrue(TEXT("Returning to the original page does not revive that use"), Queue.IsEmpty());

    AddCold(28, 858);
    TestTrue(TEXT("A pending /use has a selected-target snapshot"),
        Lua.ExecuteString(TEXT("UseItemByName('item:858')")) && ExpectsQuery(858));
    Client->SendSetSelection(100);
    ReadPacket(WowOpcode::CMSG_SET_SELECTION);
    Client->SendSetSelection(0);
    ReadPacket(WowOpcode::CMSG_SET_SELECTION);
    Answer(858, 0, 0, 0, 1, 439);
    TestTrue(TEXT("Changing the target and returning cancels the queued use"), Queue.IsEmpty());

    AddCold(29, 2862);
    TestTrue(TEXT("Unknown bag contents also use the usual metadata query"),
        Lua.ExecuteString(TEXT("UseContainerItem(0,1)")) && ExpectsQuery(2862));
    Answer(2862, 0, 0, 0, 6, 433);
    TestTrue(TEXT("A cold item enhancement never begins targeting or emits a use"),
        !Client->HasPendingItemSpell() && !Client->HasCursorPayload() && Queue.IsEmpty());

    AddCold(30, 2455);
    TestTrue(TEXT("The class alone is insufficient to resume a cold potion use"),
        Lua.ExecuteString(TEXT("UseItemByName('item:2455')")) && ExpectsQuery(2455));
    Answer(2455, 0, 0, 0, 1, 1538);
    TestTrue(TEXT("Effects that select a game object cannot replay as an ordinary consumable"),
        !Client->HasPendingWorldItemSpell() && Queue.IsEmpty());

    AddCold(31, 6098);
    TestTrue(TEXT("A named equip waits for the chosen instance"),
        Lua.ExecuteString(TEXT("EquipItemByName('item:6098')")) && ExpectsQuery(6098));
    AddCold(32, 6098);
    Player.SetField(PlayerField::PACK_SLOT_START, 31);
    Answer(6098, 20, 0);
    TestTrue(TEXT("Replacing the source with a second copy invalidates the first click even if its item returns"),
        Queue.IsEmpty());

    AddCold(34, 1205);
    Assign(0x80000000u | 1205);
    Client->UseActionSlot(Button);
    TestTrue(TEXT("The drink waits for item information"), ExpectsQuery(1205));
    Player.SetField(UnitField::FLAGS, 0x00080000u);
    H.EntityManager.OnEntityUpdated.Broadcast(Player);
    Player.SetField(UnitField::FLAGS, 0);
    H.EntityManager.OnEntityUpdated.Broadcast(Player);
    Answer(1205, 0, 0, 0, 5, 430);
    TestTrue(TEXT("A combat interruption invalidates the drink even after leaving combat"), Queue.IsEmpty());


    AddCold(33, 6264);
    Assign(0x40000001u);
    Client->OnMacroUse.BindLambda([&](uint32)
    {
        return Lua.ExecuteString(TEXT("EquipItemByName('item:6264')"));
    });
    Client->UseActionSlot(Button);
    TestTrue(TEXT("The cold macro has a pending item lookup"), ExpectsQuery(6264));
    Client->InvalidateDeferredMacroItem();
    Answer(6264, 20, 0);
    TestTrue(TEXT("Editing the macro body cancels its pending action without changing its button"), Queue.IsEmpty());
    return true;
}
#endif
