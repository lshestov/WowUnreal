#include "Misc/AutomationTest.h"
#include "WowOpcodes.h"
#include "WowPacketHandler.h"

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowItemDurationPacketsTest, "WowUnreal.Network.ItemDuration",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FWowItemDurationPacketsTest::RunTest(const FString&)
{
    constexpr uint64 ItemGuid = 0x4000000000000011ull;
    constexpr uint32 Entry = 36748;
    const TArray<uint8> Packet{0x11, 0, 0, 0, 0, 0, 0, 0x40, 20, 0, 0, 0};
    FWowPacketHandler Handler;
    auto& Entities = Handler.EntityManager;
    Handler.HandlePacket(WowOpcode::SMSG_ITEM_TIME_UPDATE, Packet);
    TestEqual(TEXT("A character session is required"), Entities.GetItemLifetimeSecondsLeft(ItemGuid), 0u);
    Entities.LocalPlayerGuid = 1;

    for (int32 Size = 0; Size < Packet.Num(); ++Size)
        Handler.HandlePacket(WowOpcode::SMSG_ITEM_TIME_UPDATE, TArray<uint8>(Packet.GetData(), Size));
    auto Extended = Packet;
    Extended.Add(0);
    Handler.HandlePacket(WowOpcode::SMSG_ITEM_TIME_UPDATE, Extended);
    TestEqual(TEXT("Incomplete or extended updates leave the lifetime unset"), Entities.GetItemLifetimeSecondsLeft(ItemGuid), 0u);

    Handler.HandlePacket(WowOpcode::SMSG_ITEM_TIME_UPDATE, Packet);
    TestNull(TEXT("The lifetime update can precede the item"), Entities.FindItem(ItemGuid));
    auto& Item = Entities.PromoteToTyped(ItemGuid, WowTypeMask::ITEM);
    Item.SetField(ItemField::DURATION, 20);
    TestTrue(TEXT("The pending packet is retrieved in seconds for the created item"), Entities.GetItemLifetimeSecondsLeft(ItemGuid) >= 19);
    Entities.UpdateItemEnchantTime(ItemGuid, ItemField::TEMP_ENCHANTMENT_SLOT, 1800);
    TestTrue(TEXT("The independent enchant timer does not replace the item's lifetime"),
        Entities.GetItemLifetimeSecondsLeft(ItemGuid) <= 20 &&
        Entities.GetItemEnchantMillisecondsLeft(ItemGuid, ItemField::TEMP_ENCHANTMENT_SLOT) > 1799000);

    auto ClearLifetime = Packet;
    ClearLifetime[8] = 0;
    Handler.HandlePacket(WowOpcode::SMSG_ITEM_TIME_UPDATE, ClearLifetime);
    TestTrue(TEXT("Clearing the countdown leaves removal to the realm's object update"),
        !Entities.GetItemLifetimeSecondsLeft(ItemGuid) && Entities.FindItem(ItemGuid) && Item.GetField(ItemField::DURATION) == 20);
    Handler.HandlePacket(WowOpcode::SMSG_ITEM_TIME_UPDATE, Packet);
    Entities.Remove(ItemGuid);
    TestEqual(TEXT("Removal clears the previous item lifetime"), Entities.GetItemLifetimeSecondsLeft(ItemGuid), 0u);
    Handler.HandlePacket(WowOpcode::SMSG_ITEM_TIME_UPDATE, Packet);
    Entities.Clear();
    TestEqual(TEXT("Clearing the session also discards pending lifetimes"), Entities.GetItemLifetimeSecondsLeft(ItemGuid), 0u);

    // Minimal ITEM_QUERY_SINGLE_RESPONSE with a name, no stats and an empty description.
    TArray<uint8> Query{0x8c, 0x8f, 0, 0};
    Query.AddZeroed(12);
    const ANSICHAR Name[] = "Short-lived item";
    Query.Append(reinterpret_cast<const uint8*>(Name), UE_ARRAY_COUNT(Name));
    Query.AddZeroed(3 + 88 + 196 + 1 + 116);
    // ItemHandler writes area and map directly between max durability and bag family.
    Query[Query.Num() - 72] = 45;
    Query[Query.Num() - 68] = 12;
    Query[Query.Num() - 64] = 0x71;
    Query[Query.Num() - 63] = 0x01;
    Query[Query.Num() - 60] = 4;
    Query[Query.Num() - 12] = 20;
    Handler.HandlePacket(WowOpcode::SMSG_ITEM_QUERY_SINGLE_RESPONSE, Query);
    const auto* Template = Handler.ItemTemplates.Find(Entry);
    TestTrue(TEXT("Location restrictions keep separate fields and preserve the adjacent equipment data"),
        Template && Template->MaxDurability == 45 && Template->RestrictedArea == 12 &&
        Template->RestrictedMap == 369 && Template->BagFamily == 4);
    TestTrue(TEXT("The query tail decodes the template lifetime separately from the instance clock"),
        Template && Template->DurationSeconds == 20 && Template->Name == TEXT("Short-lived item"));
    return true;
}
#endif
