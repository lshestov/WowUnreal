#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Formats/Dbc/DbcStore.h"
#include "Mpq/MpqManager.h"
#include "WowOpcodes.h"
#include "WowPacketHandler.h"

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowHunterServiceWireTest, "WowUnreal.Network.HunterServices",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FWowHunterServiceWireTest::RunTest(const FString&)
{
    FWowPacketHandler Handler;
    TArray<uint32> Sent;
    TArray<TArray<uint8>> Bodies;
    Handler.OnSendPacket.BindLambda([&](uint32 Op, const TArray<uint8>& Body)
    {
        Sent.Add(Op);
        Bodies.Add(Body);
    });
    Handler.SetAmmo(2512);
    Handler.SetAmmo(0);
    TestTrue(TEXT("Setting and removing ammo use a four-byte item ID"), Sent == TArray<uint32>({0x0268, 0x0268}) &&
        Bodies[0] == TArray<uint8>({0xD0, 0x09, 0, 0}) && Bodies[1] == TArray<uint8>({0, 0, 0, 0}));

    const TArray<uint8> Npc{0x34, 0x12, 0, 0, 0x17, 0x27, 0x30, 0xF1};
    constexpr uint64 NpcGuid = 0xF130271700001234ULL;
    TArray<uint8> List = Npc;
    List.Append({2, 1, 0x41, 0, 0, 0, 119, 0, 0, 0, 10, 0, 0, 0, 'W', 0, 2,
        0x42, 0, 0, 0, 113, 0, 0, 0, 11, 0, 0, 0, 'B', 0, 1});
    int32 Opens = 0, Updates = 0;
    Handler.OnStableList.AddLambda([&](bool bOpening) { if (bOpening) ++Opens; else ++Updates; });
    for (int32 Size = 0; Size < List.Num(); ++Size)
        Handler.HandlePacket(0x026F, TArray<uint8>(List.GetData(), Size));
    TestFalse(TEXT("Truncated stable lists leave the panel closed"), Handler.Stable.Guid != 0);
    Handler.HandlePacket(0x026F, List);
    TestTrue(TEXT("One stored pet and one separately indexed current pet"), Opens == 1 && Handler.Stable.Guid == NpcGuid &&
        Handler.Stable.Stored.Num() == 1 && Handler.Stable.Slots == 1 && Handler.Stable.Active.IsSet() &&
        Handler.Stable.Active->Number == 0x42 && Handler.Stable.Stored[0].Name == TEXT("W"));
    Handler.Stable.SelectedNumber = 0x41;
    Handler.RequestStableAction(0x0275, 0x41);
    Handler.RequestStableAction(0x0275, 0x41);
    TArray<uint8> Swap = Npc;
    Swap.Append({0x41, 0, 0, 0});
    TestTrue(TEXT("Pending swaps use one full NPC GUID and pet number"), Sent.Num() == 3 && Sent.Last() == 0x0275 && Bodies.Last() == Swap);
    Handler.HandlePacket(0x0273, {9});
    TestTrue(TEXT("A stable success requests a fresh realm snapshot"), Sent.Num() == 4 && Sent.Last() == 0x026F && Bodies.Last() == Npc);
    Handler.HandlePacket(0x026F, List);
    TestTrue(TEXT("Same-master refresh keeps the selected pet number"), Opens == 1 && Updates == 1 && Handler.Stable.GetSelectedIndex() == 1);
    Handler.RequestStableList(NpcGuid);
    Handler.CloseStable();
    Handler.HandlePacket(0x026F, List);
    TestFalse(TEXT("Closing during a refresh discards the delayed response"), Handler.Stable.Guid != 0);

    uint32 Cost = MAX_uint32;
    int32 TalentRejections = 0;
    Handler.OnTalentWipeOffer.AddLambda([&](uint32 Copper) { Cost = Copper; });
    Handler.OnTalentWipeRejected.AddLambda([&] { ++TalentRejections; });
    TArray<uint8> Quote = Npc;
    Quote.Append({0x10, 0x27, 0, 0});
    Handler.HandlePacket(0x02AA, Quote);
    TestEqual(TEXT("Talent reset price is a four-byte copper amount"), Cost, uint32(10000));
    Handler.ConfirmTalentWipe();
    Handler.ConfirmTalentWipe();
    TestTrue(TEXT("The offer is consumed once and replies with only the trainer GUID"), Sent.Num() == 6 && Sent.Last() == 0x02AA && Bodies.Last() == Npc);
    Handler.HandlePacket(0x02AA, {0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0});
    Handler.HandlePacket(0x02AA, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0});
    TestEqual(TEXT("Malformed offers do not signal a refusal"), TalentRejections, 0);
    Handler.HandlePacket(0x02AA, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0});
    TestTrue(TEXT("The realm's empty talent wipe reply clears the trainer and signals a refusal"),
        Handler.TalentWipeTrainerGuid == 0 && TalentRejections == 1 && Cost == 10000);
    TArray<uint8> FreeWipe = Npc;
    FreeWipe.Append({0, 0, 0, 0});
    Handler.HandlePacket(0x02AA, FreeWipe);
    TestTrue(TEXT("A trainer can offer a free talent reset"), Handler.TalentWipeTrainerGuid == NpcGuid && Cost == 0 && TalentRejections == 1);

    Handler.EntityManager.LocalPlayerGuid = 22;
    auto& Player = Handler.EntityManager.PromoteToTyped(22, WowTypeMask::PLAYER);
    Player.SetField(UnitField::HEALTH, 100);
    Handler.PlayerNameCache.Add(42, TEXT("Peer"));
    const TArray<uint8> Summon{42, 0, 0, 0, 0, 0, 0, 0, 12, 0, 0, 0, 0xC0, 0xD4, 1, 0};
    int32 Requests = 0;
    Handler.OnSummonOffer.AddLambda([&] { ++Requests; });
    Handler.HandlePacket(0x02AB, Summon);
    TestTrue(TEXT("Summon uses zone and milliseconds from the realm"), Requests == 1 && Handler.SummonOffer.Area == 12 &&
        Handler.SummonTimeLeft() > 119.0 && Handler.SummonTimeLeft() <= 120.0);
    Player.SetField(UnitField::FLAGS, 0x80000);
    Handler.RespondToSummon(true);
    TestEqual(TEXT("Combat leaves the summon pending"), Sent.Num(), 6);
    Handler.RespondToSummon(false);
    TestTrue(TEXT("Decline uses one zero byte after the full summoner GUID"), Sent.Num() == 7 && Sent.Last() == 0x02AC &&
        Bodies.Last() == TArray<uint8>({42, 0, 0, 0, 0, 0, 0, 0, 0}));
    Player.SetField(UnitField::FLAGS, 0);
    Handler.HandlePacket(0x02AB, Summon);
    Handler.RespondToSummon(true);
    TestTrue(TEXT("Accept uses one nonzero byte after the full summoner GUID"), Sent.Num() == 8 && Sent.Last() == 0x02AC &&
        Bodies.Last() == TArray<uint8>({42, 0, 0, 0, 0, 0, 0, 0, 1}));

    int32 Cancellations = 0;
    Handler.OnSummonCancelled.AddLambda([&]
    {
        ++Cancellations;
        TestTrue(TEXT("The cancellation event sees a cleared summon"), !Handler.SummonOffer.Guid && Handler.SummonTimeLeft() == 0.0);
    });
    Handler.HandlePacket(0x02AB, Summon);
    const TArray<uint8> LeaveRefused{2, 0, 0, 0, 'P', 0, 6, 0, 0, 0, 0, 0, 0, 0};
    const TArray<uint8> LeaveAccepted{2, 0, 0, 0, 'P', 0, 0, 0, 0, 0, 0, 0, 0, 0};
    Handler.HandlePacket(0x007F, LeaveRefused);
    TestTrue(TEXT("A refused party leave preserves the offer"), Handler.SummonOffer.Guid == 42 && Cancellations == 0);
    Handler.HandlePacket(0x007F, LeaveAccepted);
    Handler.HandlePacket(0x007C, {});
    TestEqual(TEXT("A successful leave and a redundant disband cancel the offer once"), Cancellations, 1);

    Handler.HandlePacket(0x02AB, Summon);
    Handler.GroupInfo.GroupGuid = 99;
    Handler.GroupInfo.MemberCount = 2;
    Handler.RemoteGroupMembers.FindOrAdd(42);
    int32 GroupUpdates = 0;
    Handler.OnGroupUpdated.AddLambda([&] { ++GroupUpdates; });
    Handler.HandlePacket(0x007C, {1});
    TestTrue(TEXT("Malformed disband leaves both party and summon intact"), Handler.GroupInfo.GroupGuid == 99 &&
        Handler.SummonOffer.Guid == 42 && GroupUpdates == 0 && Cancellations == 1);
    Handler.HandlePacket(0x007C, {});
    TestTrue(TEXT("Disbanding clears the party and cancels the summon with one update each"), Handler.GroupInfo.GroupGuid == 0 &&
        Handler.GroupInfo.MemberCount == 0 && Handler.RemoteGroupMembers.IsEmpty() && GroupUpdates == 1 && Cancellations == 2);

    Handler.HandlePacket(0x02AB, Summon);
    Handler.HandlePacket(0x0077, {});
    Handler.RespondToSummon(true);
    TestEqual(TEXT("Removal from the group cancels the offer"), Cancellations, 3);
    TestEqual(TEXT("Realm-driven cancellation sends no summon response"), Sent.Num(), 8);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowCoinageUpdateTest, "WowUnreal.Network.CoinageUpdate",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FWowCoinageUpdateTest::RunTest(const FString&)
{
    constexpr uint8 LocalGuid = 22;
    constexpr uint8 RemoteGuid = 42;
    FWowPacketHandler Handler;
    Handler.EntityManager.LocalPlayerGuid = LocalGuid;
    auto& Local = Handler.EntityManager.PromoteToTyped(LocalGuid, WowTypeMask::PLAYER);
    Handler.EntityManager.PromoteToTyped(RemoteGuid, WowTypeMask::PLAYER);
    Local.SetField(PlayerField::COINAGE, 30000);
    TArray<uint32> PublishedCoinage;
    Handler.OnPlayerInventoryUpdate.AddLambda([&] { PublishedCoinage.Add(Local.GetField(PlayerField::COINAGE)); });

    const auto UpdateCoinage = [&Handler](uint8 Guid, uint32 Copper)
    {
        constexpr uint8 MaskWords = PlayerField::COINAGE / 32 + 1;
        constexpr uint32 Mask = 1u << (PlayerField::COINAGE % 32);
        TArray<uint8> Packet{1, 0, 0, 0, 0, 1, Guid, MaskWords};
        Packet.AddZeroed((MaskWords - 1) * sizeof(uint32));
        Packet.Append(reinterpret_cast<const uint8*>(&Mask), sizeof(Mask));
        Packet.Append(reinterpret_cast<const uint8*>(&Copper), sizeof(Copper));
        Handler.HandlePacket(WowOpcode::SMSG_UPDATE_OBJECT, Packet);
    };

    UpdateCoinage(RemoteGuid, 29500);
    UpdateCoinage(LocalGuid, 30000);
    TestTrue(TEXT("An unrelated or repeated coinage update leaves the wallet event silent"), PublishedCoinage.IsEmpty());
    UpdateCoinage(LocalGuid, 29500);
    UpdateCoinage(LocalGuid, 29500);
    TestTrue(TEXT("A realm debit alone refreshes the wallet after updating the amount"), PublishedCoinage == TArray<uint32>{29500});
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowRemoteStableAuraTest, "WowUnreal.Network.RemoteStableAura",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FWowRemoteStableAuraTest::RunTest(const FString&)
{
    auto& Dbc = FDbcStore::Get();
    if (!Dbc.IsDeferredLoaded())
    {
        FString Path;
        FMpqManager Mpq;
        if (!TestTrue(TEXT("Original Spell.dbc is available"),
            FParse::Value(FCommandLine::Get(), TEXT("wowdata="), Path) && Mpq.Initialize(Path))) return false;
        if (!Dbc.IsLoaded()) Dbc.LoadAll(Mpq);
        Dbc.LoadDeferred(Mpq);
    }

    constexpr uint32 CallStabledPet = 62757;
    constexpr uint32 TestOpenStable = 63264;
    const auto* Call = Dbc.Spells().GetById(CallStabledPet);
    const auto* Alternate = Dbc.Spells().GetById(TestOpenStable);
    if (!TestTrue(TEXT("Both original spells apply the open-stable aura"),
        Call && Call->EffectApplyAuraName[0] == 292 && Alternate && Alternate->EffectApplyAuraName[0] == 292)) return false;

    FWowPacketHandler Handler;
    constexpr uint8 LocalGuid = 22;
    constexpr uint8 OtherGuid = 42;
    Handler.EntityManager.LocalPlayerGuid = LocalGuid;
    Handler.EntityManager.PromoteToTyped(LocalGuid, WowTypeMask::PLAYER);
    Handler.EntityManager.PromoteToTyped(OtherGuid, WowTypeMask::PLAYER);
    const TArray<uint8> RemoteList{LocalGuid, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    uint64 NpcGuid = 0xF130000000000001ULL;
    const TArray<uint8> NpcList{1, 0, 0, 0, 0, 0, 0x30, 0xF1, 0, 0};
    int32 Closes = 0;
    Handler.OnStableClosed.AddLambda([&] { ++Closes; });

    const auto ApplyAura = [&Handler](uint8 Guid, uint8 Slot, uint32 Spell)
    {
        Handler.HandlePacket(WowOpcode::SMSG_AURA_UPDATE,
            {1, Guid, Slot, uint8(Spell), uint8(Spell >> 8), 0, 0, 0x09, 80, 1});
    };
    const auto RemoveAura = [&Handler](uint8 Guid, uint8 Slot)
    {
        Handler.HandlePacket(WowOpcode::SMSG_AURA_UPDATE, {1, Guid, Slot, 0, 0, 0, 0});
    };

    Handler.HandlePacket(WowOpcode::MSG_LIST_STABLED_PETS, RemoteList);
    RemoveAura(LocalGuid, 0);
    TestTrue(TEXT("An unrelated aura update preserves a self-GUID stable already open without an aura"),
        Handler.Stable.Guid == LocalGuid && Closes == 0);

    ApplyAura(LocalGuid, 0, CallStabledPet);
    ApplyAura(OtherGuid, 0, CallStabledPet);
    RemoveAura(OtherGuid, 0);
    TestTrue(TEXT("Another player's aura removal preserves the local stable"), Handler.Stable.Guid == LocalGuid && Closes == 0);

    ApplyAura(LocalGuid, 1, TestOpenStable);
    RemoveAura(LocalGuid, 0);
    TestTrue(TEXT("A second stable aura keeps the window open"), Handler.Stable.Guid == LocalGuid && Closes == 0);
    RemoveAura(LocalGuid, 1);
    TestTrue(TEXT("Removing the last stable aura closes the remote stable once"), !Handler.Stable.Guid && Closes == 1);

    ApplyAura(LocalGuid, 0, CallStabledPet);
    Handler.HandlePacket(WowOpcode::MSG_LIST_STABLED_PETS, NpcList);
    RemoveAura(LocalGuid, 0);
    TestTrue(TEXT("Removing the stable aura leaves the NPC stable open"), Handler.Stable.Guid == NpcGuid && Closes == 1);
    return true;
}
#endif
