#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "UObject/StrongObjectPtr.h"
#include "WowConnectionManager.h"
#include "WowOpcodes.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowItemAppearanceQueriesTest, "WowUnreal.Network.ItemAppearanceQueries",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowItemAppearanceQueriesTest::RunTest(const FString&)
{
    TStrongObjectPtr<UWowConnectionManager> Client{NewObject<UWowConnectionManager>()};
    Client->State = EWowSessionState::WorldInGame;
    auto& Handler = Client->PacketHandler;
    auto& Entities = Handler.EntityManager;
    constexpr uint64 LocalGuid = 1;
    Entities.LocalPlayerGuid = LocalGuid;
    auto& Local = Entities.PromoteToTyped(LocalGuid, WowTypeMask::PLAYER);
    constexpr uint32 Remote = 38, Shared = 39, Owned = 40, Foreground = 45, Negative = 46, Reset = 47, Cancelled = 48;

    const auto Reply = [&](uint32 Entry, bool bFound = true)
    {
        TArray<uint8> Packet;
        const uint32 WireEntry = bFound ? Entry : Entry | 0x80000000u;
        Packet.Append(reinterpret_cast<const uint8*>(&WireEntry), sizeof(WireEntry));
        if (bFound)
        {
            Packet.AddZeroed(12);
            Packet.Append({'T', 0, 0, 0, 0}); // Name and alternate names.
            Packet.AddZeroed(88 + 196 + 1 + 116);
        }
        Handler.HandlePacket(WowOpcode::SMSG_ITEM_QUERY_SINGLE_RESPONSE, Packet);
    };

    const uint32 InitialRevision = Handler.PlayerInventoryRevision;
    int32 InventoryNotifications = 0;
    Handler.OnPlayerInventoryUpdate.AddLambda([&] { ++InventoryNotifications; });
    TArray<uint32> AppearanceNotifications;
    Handler.OnItemTemplateReceived.AddLambda([&](uint32 Entry) { AppearanceNotifications.Add(Entry); });

    Client->RequestItemTemplate(Remote, true);
    Reply(Remote);
    TestTrue(TEXT("A visual reply caches metadata and announces it without dirtying the inventory"),
        Handler.ItemTemplates.Contains(Remote) && AppearanceNotifications.Contains(Remote) &&
        InventoryNotifications == 0 && Handler.PlayerInventoryRevision == InitialRevision);

    int32 DepartedObserverNotifications = 0;
    const auto DepartedObserver = Handler.OnItemTemplateReceived.AddLambda(
        [&](uint32 Entry) { if (Entry == Cancelled) ++DepartedObserverNotifications; });
    Client->RequestItemTemplate(Cancelled, true);
    Handler.OnItemTemplateReceived.Remove(DepartedObserver);
    Reply(Cancelled);
    TestTrue(TEXT("A reply after the requester leaves still fills the cache without a local update"),
        Handler.ItemTemplates.Contains(Cancelled) && DepartedObserverNotifications == 0 && InventoryNotifications == 0);

    Client->RequestItemTemplate(Shared, true);
    Client->RequestItemTemplate(Shared);
    Client->RequestItemTemplate(Shared, true);
    TestFalse(TEXT("Further appearance requests cannot demote an existing real consumer"),
        Handler.AppearanceOnlyItemQueries.Contains(Shared));
    Reply(Shared);
    TestEqual(TEXT("The real consumer gets an inventory refresh from its shared reply"), InventoryNotifications, 1);

    Client->RequestItemTemplate(Owned, true);
    constexpr uint64 BagGuid = 2, StackGuid = 3;
    auto& Bag = Entities.PromoteToTyped(BagGuid, WowTypeMask::ITEM | WowTypeMask::CONTAINER);
    Bag.SetField(ContainerField::NUM_SLOTS, 1);
    Bag.SetField(ContainerField::SLOT_1, uint32(StackGuid));
    Local.SetField(PlayerField::INV_SLOT_HEAD + 19 * 2, uint32(BagGuid));
    auto& Stack = Entities.PromoteToTyped(StackGuid, WowTypeMask::ITEM);
    Stack.SetField(ObjectField::ENTRY, Owned);
    TestTrue(TEXT("The asynchronously acquired stack is now in a real bag"),
        Entities.HasInventoryItemEntry(Owned) && Handler.AppearanceOnlyItemQueries.Contains(Owned));
    Reply(Owned);
    TestEqual(TEXT("An item acquired during the query refreshes its current bag"), InventoryNotifications, 2);

    Client->RequestItemTemplate(Foreground);
    Client->RequestItemTemplate(Foreground, true);
    Reply(Foreground);
    TestEqual(TEXT("A real request made first retains its inventory refresh"), InventoryNotifications, 3);

    Client->RequestItemTemplate(Negative, true);
    Reply(Negative, false);
    TestTrue(TEXT("A negative reply wakes appearance waiters, consumes its classification and leaves inventory alone"),
        Handler.MissingItemTemplates.Contains(Negative) && !Handler.AppearanceOnlyItemQueries.Contains(Negative) &&
        AppearanceNotifications.Contains(Negative) && InventoryNotifications == 3);

    Client->RequestItemTemplate(Reset, true);
    Handler.ResetWorldQueryCaches();
    TestTrue(TEXT("Reset clears in-flight appearance-only markings and the ordinary query cache"),
        Handler.AppearanceOnlyItemQueries.IsEmpty() && Handler.RequestedItems.IsEmpty() && Handler.MissingItemTemplates.IsEmpty());
    Client->RequestItemTemplate(Reset);
    Reply(Reset);
    TestEqual(TEXT("An item queried in the new world uses the normal notification"),
        Handler.PlayerInventoryRevision, InitialRevision + 4);
    return true;
}

#endif
