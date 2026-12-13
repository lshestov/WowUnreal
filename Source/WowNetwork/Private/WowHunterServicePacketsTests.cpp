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

    // StablePet and BuyStableSlot read just the NPC. UnstablePet also
    // consumes the pet number, like the swap request above.
    for (const uint16 Action : TArray<uint16>{0x0270, 0x0271, 0x0272})
    {
        Handler.Stable.Guid = NpcGuid;
        const int32 Before = Sent.Num();
        Handler.RequestStableAction(Action, Action == 0x0271 ? 0x41 : 0);
        TestTrue(TEXT("Stable request matches the realm field layout"),
            Sent.Num() == Before + 1 && Sent.Last() == Action && Bodies.Last() == (Action == 0x0271 ? Swap : Npc));
        Handler.CloseStable();
    }
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowLocalPetNamePacketsTest, "WowUnreal.Network.LocalPetName",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FWowLocalPetNamePacketsTest::RunTest(const FString&)
{
    constexpr uint64 First = 0xF14000000B000001ULL, Second = 0xF140000016000002ULL, Replacement = 0xF140000016000003ULL;
    FWowPacketHandler Handler;
    Handler.EntityManager.LocalPlayerGuid = 1;
    Handler.EntityManager.PromoteToTyped(1, WowTypeMask::PLAYER);
    const auto AddPet = [&Handler](uint64 Guid, uint32 Number, uint32 Stamp) -> FWowEntity&
    {
        auto& Pet = Handler.EntityManager.PromoteToTyped(Guid, WowTypeMask::UNIT);
        Pet.SetField(UnitField::PETNUMBER, Number);
        Pet.SetField(UnitField::PET_NAME_TIMESTAMP, Stamp);
        return Pet;
    };
    AddPet(First, 11, 77);
    auto& SecondPet = AddPet(Second, 22, 78);
    AddPet(Replacement, 22, 79);

    TArray<TArray<uint8>> Queries;
    Handler.OnSendPacket.BindLambda([&](uint32 Opcode, const TArray<uint8>& Body)
    {
        TestEqual(TEXT("Pet name query uses the stock opcode"), Opcode, uint32(WowOpcode::CMSG_PET_NAME_QUERY));
        Queries.Add(Body);
    });
    TArray<uint64> Named;
    Handler.OnLocalPetName.AddLambda([&](uint64 Guid) { Named.Add(Guid); });
    const auto Activate = [&Handler](uint64 Guid)
    {
        constexpr uint32 Mask = 3u << UnitField::SUMMON;
        TArray<uint8> Update{1, 0, 0, 0, 0, 1, 1, 1};
        Update.Append(reinterpret_cast<const uint8*>(&Mask), sizeof(Mask));
        Update.Append(reinterpret_cast<const uint8*>(&Guid), sizeof(Guid));
        Handler.HandlePacket(WowOpcode::SMSG_UPDATE_OBJECT, Update);
    };

    Activate(First);
    Activate(First);
    TestTrue(TEXT("The request carries the pet number and full GUID exactly once"),
        Queries.Num() == 1 && Queries[0] == TArray<uint8>({11, 0, 0, 0, 1, 0, 0, 11, 0, 0, 0x40, 0xF1}));
    Activate(Second);
    const TArray<uint8> OldName{11, 0, 0, 0, 'O', 'l', 'd', 0, 77, 0, 0, 0, 0};
    Handler.HandlePacket(WowOpcode::SMSG_PET_NAME_QUERY_RESPONSE, OldName);
    TestTrue(TEXT("A reply for the previous pet cannot name the active one"), Queries.Num() == 2 && Named.IsEmpty() &&
        !Handler.FindLocalPetName(First) && !Handler.FindLocalPetName(Second));

    const TArray<uint8> NameWithCases{22, 0, 0, 0, 'B', 'o', 'a', 'r', 0, 78, 0, 0, 0, 1,
        'a', 0, 'b', 0, 'c', 0, 'd', 0, 'e', 0};
    const TArray<uint8> TruncatedCases(NameWithCases.GetData(), NameWithCases.Num() - 1);
    Handler.HandlePacket(WowOpcode::SMSG_PET_NAME_QUERY_RESPONSE, TruncatedCases);
    TArray<uint8> TrailingByte = NameWithCases;
    TrailingByte.Add(0);
    Handler.HandlePacket(WowOpcode::SMSG_PET_NAME_QUERY_RESPONSE, TrailingByte);
    const TArray<uint8> UnterminatedName{22, 0, 0, 0, 'N', 'o', ' ', 'e', 'n', 'd'};
    Handler.HandlePacket(WowOpcode::SMSG_PET_NAME_QUERY_RESPONSE, UnterminatedName);
    TestTrue(TEXT("Malformed names leave the valid request pending"), Named.IsEmpty() && !Handler.FindLocalPetName(Second));
    Handler.HandlePacket(WowOpcode::SMSG_PET_NAME_QUERY_RESPONSE, NameWithCases);
    const auto* Current = Handler.FindLocalPetName(Second);
    TestTrue(TEXT("Exactly five grammatical forms may follow the base name"),
        Current && *Current == TEXT("Boar") && Named == TArray<uint64>{Second});

    SecondPet.SetField(UnitField::PET_NAME_TIMESTAMP, 79);
    Activate(Second);
    TestTrue(TEXT("The name timestamp invalidates the displayed name and triggers a new request"),
        Queries.Num() == 3 && !Handler.FindLocalPetName(Second));
    Activate(Replacement);
    TestEqual(TEXT("Do not overlap requests when the persistent number is reused"), Queries.Num(), 3);
    const TArray<uint8> OldGuidName{22, 0, 0, 0, 'O', 'l', 'd', 0, 79, 0, 0, 0, 0};
    Handler.HandlePacket(WowOpcode::SMSG_PET_NAME_QUERY_RESPONSE, OldGuidName);
    TestTrue(TEXT("The same number and timestamp still require a matching GUID"),
        Named.Num() == 1 && !Handler.FindLocalPetName(Replacement) && Queries.Num() == 4 &&
        Queries.Last() == TArray<uint8>({22, 0, 0, 0, 3, 0, 0, 22, 0, 0, 0x40, 0xF1}));

    Handler.HandlePacket(WowOpcode::SMSG_PET_NAME_QUERY_RESPONSE, NameWithCases);
    TestTrue(TEXT("An older name timestamp cannot replace the display"), Named.Num() == 1 && !Handler.FindLocalPetName(Replacement));
    Activate(Replacement);
    const TArray<uint8> Renamed{22, 0, 0, 0, 'B', 'r', 'a', 'm', 'b', 'l', 'e', 0, 79, 0, 0, 0, 0};
    Handler.HandlePacket(WowOpcode::SMSG_PET_NAME_QUERY_RESPONSE, Renamed);
    Handler.HandlePacket(WowOpcode::SMSG_PET_NAME_QUERY_RESPONSE, OldGuidName);
    Current = Handler.FindLocalPetName(Replacement);
    TestTrue(TEXT("The fresh name is retained and broadcast only for the current pet"),
        Current && *Current == TEXT("Bramble") && Queries.Num() == 5 && Named == TArray<uint64>({Second, Replacement}));

    Activate(0);
    TestTrue(TEXT("A dismissed pet has no active name"), !Handler.FindLocalPetName(Replacement));
    Activate(First);
    const TArray<uint8> Missing{11, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    Handler.HandlePacket(WowOpcode::SMSG_PET_NAME_QUERY_RESPONSE, Missing);
    Activate(First);
    TestTrue(TEXT("The stock not-found reply leaves no name or repeated requests"),
        !Handler.FindLocalPetName(First) && Queries.Num() == 6 && Named.Num() == 2);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowHunterPetManagementTest, "WowUnreal.Network.HunterPetManagement",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FWowHunterPetManagementTest::RunTest(const FString&)
{
    constexpr uint64 PetGuid = 0xF14000000B000002ULL;
    const TArray<uint8> WireGuid{2, 0, 0, 11, 0, 0, 0x40, 0xF1};
    FWowPacketHandler Handler;
    auto& Entities = Handler.EntityManager;
    Entities.LocalPlayerGuid = 1;
    auto& Player = Entities.PromoteToTyped(1, WowTypeMask::PLAYER);
    auto& Pet = Entities.PromoteToTyped(PetGuid, WowTypeMask::UNIT);
    Pet.SetField(UnitField::SUMMONEDBY, 1);
    Pet.SetField(UnitField::PETNUMBER, 11);
    Pet.SetField(UnitField::PET_NAME_TIMESTAMP, 71);
    Pet.SetField(UnitField::BYTES_2, 3u << 16);

    TArray<uint32> Sent;
    TArray<TArray<uint8>> Bodies;
    TArray<uint32> Rejections;
    Handler.OnSendPacket.BindLambda([&](uint32 Op, const TArray<uint8>& Body)
    {
        Sent.Add(Op);
        Bodies.Add(Body);
    });
    Handler.OnPetRenameRejected.AddLambda([&](uint32 Reason) { Rejections.Add(Reason); });
    const auto UpdateSummon = [&]
    {
        constexpr uint32 Mask = 3u << UnitField::SUMMON;
        TArray<uint8> Update{1, 0, 0, 0, 0, 1, 1, 1};
        Update.Append(reinterpret_cast<const uint8*>(&Mask), sizeof(Mask));
        Update.Append(WireGuid);
        Handler.HandlePacket(0x00A9, Update);
    };

    UpdateSummon();
    const TArray<uint8> OldName{11, 0, 0, 0, 'W', 'o', 'l', 'f', 0, 71, 0, 0, 0, 0};
    Handler.HandlePacket(0x0053, OldName);
    Handler.RenameHunterPet(TEXT("A"));
    Handler.AbandonHunterPet();
    Player.SetField(UnitField::BYTES_0, 3u << 8);
    Player.SetField(UnitField::CHARM, 3);
    Handler.RenameHunterPet(TEXT("A"));
    Handler.AbandonHunterPet();
    Player.SetField(UnitField::CHARM, 0);
    Pet.SetField(UnitField::SUMMONEDBY, 99);
    Handler.RenameHunterPet(TEXT("A"));
    Handler.AbandonHunterPet();
    TestTrue(TEXT("A non-hunter, charmed unit, or pet with a different owner cannot send either action"),
        Sent == TArray<uint32>{0x0052});

    Pet.SetField(UnitField::SUMMONEDBY, 1);
    const TArray<uint8> Rejected{3, 0, 0, 0, 'A', 0, 0};
    Handler.HandlePacket(0x0178, Rejected);
    Handler.RenameHunterPet(TEXT("A"));
    Handler.RenameHunterPet(TEXT("A"));
    TArray<uint8> ExpectedRename = WireGuid;
    ExpectedRename.Append({'A', 0, 0});
    TestTrue(TEXT("Rename sends the full GUID, a terminated UTF-8 name and the declined flag once"),
        Sent == TArray<uint32>({0x0052, 0x0177}) && Bodies.Last() == ExpectedRename);
    for (int32 Length = 0; Length < Rejected.Num(); ++Length)
        Handler.HandlePacket(0x0178, TArray<uint8>(Rejected.GetData(), Length));
    Handler.HandlePacket(0x0178, {3, 0, 0, 0, 'a', 0, 0});
    Handler.HandlePacket(0x0178, {3, 0, 0, 0, 'A', 0, 0, 0});
    Handler.HandlePacket(0x0178, {3, 0, 0, 0, 'A', 0, 1, 'a', 0});
    TestTrue(TEXT("Malformed and unrelated rejections have no user-facing effect"), Rejections.IsEmpty());
    Handler.HandlePacket(0x0178, Rejected);
    Handler.HandlePacket(0x0178, Rejected);
    const auto* Current = Handler.FindLocalPetName(PetGuid);
    TestTrue(TEXT("The exact server rejection preserves the name and rename permission and allows a retry"),
        Rejections == TArray<uint32>{3} && Current && *Current == TEXT("Wolf") && Handler.CanRenameHunterPet());

    Handler.Stable.Guid = 9;
    Handler.Stable.Active = FWowPacketHandler::FStablePet{11, 299, 40, TEXT("Wolf")};
    Pet.SetField(UnitField::PET_NAME_TIMESTAMP, 72);
    UpdateSummon();
    Handler.RenameHunterPet(TEXT("Ashrunner"));
    Pet.SetField(UnitField::BYTES_2, 2u << 16);
    UpdateSummon();
    TestTrue(TEXT("Server acceptance does not publish an optimistic name or overlap the old query"),
        Sent == TArray<uint32>({0x0052, 0x0177, 0x0052, 0x0177}) && !Handler.FindLocalPetName(PetGuid) &&
        !Handler.CanRenameHunterPet() && Handler.Stable.Active->Name == TEXT("Wolf"));
    const TArray<uint8> OldNameSameSecond{11, 0, 0, 0, 'W', 'o', 'l', 'f', 0, 72, 0, 0, 0, 0};
    Handler.HandlePacket(0x0053, OldNameSameSecond);
    TestTrue(TEXT("An old reply in the same second cannot publish the old name after acceptance"),
        Sent.Num() == 5 && Sent.Last() == 0x0052 && !Handler.FindLocalPetName(PetGuid));
    Handler.HandlePacket(0x0053, {11, 0, 0, 0, 'A', 's', 'h', 'r', 'u', 'n', 'n', 'e', 'r', 0, 72, 0, 0, 0, 0});
    Current = Handler.FindLocalPetName(PetGuid);
    TestTrue(TEXT("The authoritative pet name updates the active stable row too"),
        Current && *Current == TEXT("Ashrunner") && Handler.Stable.Active->Name == *Current);

    Handler.AbandonHunterPet();
    TestTrue(TEXT("Abandon sends the full GUID and waits for the realm to remove the pet"),
        Sent.Last() == 0x0176 && Bodies.Last() == WireGuid && Handler.FindLocalPetName(PetGuid));
    const int32 SentAfterAbandon = Sent.Num();
    Handler.AbandonHunterPet();
    Pet.SetField(UnitField::PET_NAME_TIMESTAMP, 73);
    Handler.AbandonHunterPet();
    TestEqual(TEXT("Repeated abandon before removal sends no duplicate, even if the name timestamp changes"),
        Sent.Num(), SentAfterAbandon);
    TArray<uint8> Destroy = WireGuid;
    Destroy.Add(0);
    Handler.HandlePacket(0x00AA, Destroy);
    TestTrue(TEXT("Authoritative removal clears the local pet name and refreshes the open stable"),
        !Handler.FindLocalPetName(PetGuid) && !Handler.CanAbandonHunterPet() && Sent.Last() == 0x026F);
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
