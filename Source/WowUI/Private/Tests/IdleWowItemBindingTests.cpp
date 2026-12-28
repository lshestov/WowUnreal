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
    return true;
}
#endif
