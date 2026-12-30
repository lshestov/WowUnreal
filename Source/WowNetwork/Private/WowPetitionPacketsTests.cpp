#include "Misc/AutomationTest.h"
#include "WowPacketHandler.h"
#include <initializer_list>

#if WITH_DEV_AUTOMATION_TESTS
namespace
{
constexpr uint64 PlayerGuid = 10;
constexpr uint64 OwnerGuid = 11;
constexpr uint64 FirstSigner = 12;
constexpr uint64 OtherCharacter = 13;
constexpr uint64 GuildNpc = 0xF130000000000011ULL;
constexpr uint64 ArenaNpc = 0xF130000000000022ULL;
constexpr uint64 GuildItem = 0x4000000000000033ULL;
constexpr uint64 ArenaItem = 0x4000000000000044ULL;
constexpr uint32 GuildId = 0x7FFFFF31;
constexpr uint32 ArenaId = 0x7FFFFF42;

struct FWire
{
    TArray<uint8> Bytes;
    template <typename T> FWire& Add(T Value)
    {
        for (int32 Byte = 0; Byte < int32(sizeof(T)); ++Byte) Bytes.Add(uint8(Value >> (8 * Byte)));
        return *this;
    }
    FWire& Text(const char* Value)
    {
        Bytes.Append(reinterpret_cast<const uint8*>(Value), FCStringAnsi::Strlen(Value) + 1);
        return *this;
    }
    FWire& Zeros(int32 Count) { Bytes.AddZeroed(Count); return *this; }
};

FWire Vendor(uint64 Guid, bool bArena)
{
    FWire Wire;
    Wire.Add(Guid).Add(uint8(bArena ? 3 : 1));
    if (!bArena) return Wire.Add(1u).Add(5863u).Add(16161u).Add(1000u).Add(0u).Add(9u);
    // Reversed input makes the 1-based choice independent of wire ordering.
    return Wire.Add(3u).Add(23562u).Add(16161u).Add(1200000u).Add(5u).Add(5u)
               .Add(2u).Add(23561u).Add(16161u).Add(800000u).Add(3u).Add(3u)
               .Add(1u).Add(23560u).Add(16161u).Add(400000u).Add(2u).Add(2u);
}

FWire Signatures(uint64 Guid, uint64 Sender, uint32 Id, std::initializer_list<uint64> Rows = {})
{
    FWire Wire;
    Wire.Add(Guid).Add(Sender).Add(Id).Add(uint8(Rows.size()));
    for (uint64 Signer : Rows) Wire.Add(Signer).Add(0u);
    return Wire;
}

FWire Details(uint32 Id, uint64 Owner, uint32 Size, uint32 Required, const char* Title)
{
    return FWire().Add(Id).Add(Owner).Text(Title).Text("").Add(Required).Add(Required).Add(Size)
        .Zeros(30).Zeros(10).Add(0u).Add(uint32(Size != 0));
}

FWire Signed(uint64 Guid, uint64 Signer, uint32 Result)
{
    return FWire().Add(Guid).Add(Signer).Add(Result);
}

FWire Buy(uint64 Guid, const char* Name, uint32 Index)
{
    FWire Wire;
    // The registrar reads the index 74 bytes past the start plus the title length.
    Wire.Bytes.SetNumZeroed(82 + FCStringAnsi::Strlen(Name));
    const FWire Prefix = FWire().Add(Guid);
    FMemory::Memcpy(Wire.Bytes.GetData(), Prefix.Bytes.GetData(), 8);
    FMemory::Memcpy(Wire.Bytes.GetData() + 20, Name, FCStringAnsi::Strlen(Name));
    Wire.Bytes[74 + FCStringAnsi::Strlen(Name)] = uint8(Index);
    return Wire;
}

struct FPetitionFixture
{
    struct FPacket { uint32 Opcode; TArray<uint8> Bytes; };
    FWowPacketHandler Packets;
    TArray<FPacket> Requests;

    FPetitionFixture()
    {
        auto& Entities = Packets.EntityManager;
        Entities.LocalPlayerGuid = PlayerGuid;
        for (uint64 Guid : {PlayerGuid, OwnerGuid, FirstSigner, OtherCharacter})
            Entities.PromoteToTyped(Guid, WowTypeMask::PLAYER | WowTypeMask::UNIT);
        Entities.PromoteToTyped(GuildNpc, WowTypeMask::UNIT).SetField(UnitField::NPC_FLAGS, 0xC0000);
        Entities.PromoteToTyped(ArenaNpc, WowTypeMask::UNIT).SetField(UnitField::NPC_FLAGS, 0x40000);
        for (uint64 Guid : {PlayerGuid, OwnerGuid, FirstSigner, OtherCharacter})
            Packets.PlayerNameCache.Add(Guid, FString::Printf(TEXT("Qa%llu"), Guid));
        Packets.OnSendPacket.BindLambda([this](uint32 Op, const TArray<uint8>& Bytes)
        {
            Requests.Add({Op, Bytes});
        });
    }

    void AddItem(uint64 Guid, uint32 Entry, uint32 Id, uint16 Slot = PlayerField::PACK_SLOT_START)
    {
        auto& Item = Packets.EntityManager.PromoteToTyped(Guid, WowTypeMask::ITEM);
        Item.Entry = Entry;
        Item.SetField(ItemField::ENCHANTMENT_1_1, Id);
        auto* Player = Packets.EntityManager.GetLocalPlayer();
        Player->SetField(Slot, uint32(Guid));
        Player->SetField(Slot + 1, uint32(Guid >> 32));
    }

    void Read(uint16 Op, const FWire& Wire = {}) { Packets.HandlePacket(Op, Wire.Bytes); }
    void ReadPrefixes(uint16 Op, const FWire& Wire)
    {
        for (int32 Size = 0; Size < Wire.Bytes.Num(); ++Size)
            Packets.HandlePacket(Op, TArray<uint8>(Wire.Bytes.GetData(), Size));
    }
    bool LastIs(uint32 Op, const FWire& Wire) const
    {
        return !Requests.IsEmpty() && Requests.Last().Opcode == Op && Requests.Last().Bytes == Wire.Bytes;
    }
    void OpenArena(uint32 Entry, uint32 TeamSize)
    {
        AddItem(ArenaItem, Entry, ArenaId);
        Packets.OpenPetitionItem(ArenaItem);
        Read(0x01BF, Signatures(ArenaItem, PlayerGuid, ArenaId));
        Read(0x01C7, Details(ArenaId, PlayerGuid, TeamSize, TeamSize - 1, "The arena"));
    }
};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowPetitionRegistrarTest, "WowUnreal.Network.PetitionRegistrar",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FWowPetitionRegistrarTest::RunTest(const FString&)
{
    FPetitionFixture F;
    auto& H = F.Packets;
    const auto& P = H.Petition;
    const auto Guild = Vendor(GuildNpc, false);
    const auto Arena = Vendor(ArenaNpc, true);
    TestTrue(TEXT("Charter catalog wires have the expected lengths"), Guild.Bytes.Num() == 33 && Arena.Bytes.Num() == 81);
    TestTrue(TEXT("Direct registrar interaction sends the full NPC GUID"),
        H.RequestPetitionRegistrar(GuildNpc) && F.LastIs(0x01BB, FWire().Add(GuildNpc)));
    const int32 Before = F.Requests.Num();
    F.ReadPrefixes(0x01BC, Guild);
    F.Read(0x01BC, Arena);
    auto ExtendedGuild = Guild;
    ExtendedGuild.Bytes.Add(0);
    F.Read(0x01BC, ExtendedGuild);
    TestTrue(TEXT("Invalid, foreign and extended registrar packets change nothing"),
        !P.Registrar.Guid && !P.RegistrarRevision && F.Requests.Num() == Before);
    F.Read(0x01BC, Guild);
    if (!TestTrue(TEXT("Petitioner and tabard flags identify the guild catalog"), P.Registrar.Guid == GuildNpc &&
        !P.Registrar.bArena && P.Registrar.Offers.Num() == 1 && P.Registrar.Offers[0].RequiredSignatures == 9))
        return false;
    TestTrue(TEXT("Guild buy serializes the whole 12340 charter record"),
        H.BuyPetition(1, TEXT("Guild Alpha")) && F.LastIs(0x01BD, Buy(GuildNpc, "Guild Alpha", 1)));
    TestFalse(TEXT("An unlisted guild index cannot be sent"), H.BuyPetition(2, TEXT("Guild Alpha")));
    H.ClosePetitionRegistrar();
    F.Read(0x01BC, Guild);
    TestEqual(TEXT("An unsolicited reply does not reopen a closed vendor"), P.Registrar.Guid, uint64(0));

    F.Read(0x017D, FWire().Add(ArenaNpc).Add(17u).Add(0u).Add(1u)
        .Add(4u).Add(uint8(0)).Add(uint8(0)).Add(0u).Text("Register an arena team").Text("").Add(0u));
    TestTrue(TEXT("Normal gossip starts the registrar without another 01BB"),
        H.SubmitGossipOption(H.GossipMenu.Revision, 4, false) == EWowGossipSelectionResult::Sent &&
        F.LastIs(0x017C, FWire().Add(ArenaNpc).Add(17u).Add(4u)));
    F.Read(0x017E); // AzerothCore closes gossip before sending the charter list.
    F.Read(0x01BC, Arena);
    if (!TestTrue(TEXT("Arena catalog retains server prices and orders the three choices by index"),
        P.Registrar.Guid == ArenaNpc && P.Registrar.bArena && P.Registrar.Offers.Num() == 3 &&
        P.Registrar.Offers[0].Cost == 400000 && P.Registrar.Offers[1].Cost == 800000 &&
        P.Registrar.Offers[2].Cost == 1200000))
        return false;
    for (uint32 Index : {1u, 2u, 3u})
        TestTrue(TEXT("Each arena index produces its own complete buy record"),
            H.BuyPetition(Index, TEXT("Arena Alpha")) && F.LastIs(0x01BD, Buy(ArenaNpc, "Arena Alpha", Index)));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowPetitionOwnerTest, "WowUnreal.Network.PetitionOwner",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FWowPetitionOwnerTest::RunTest(const FString&)
{
    FPetitionFixture F;
    auto& H = F.Packets;
    const auto& P = H.Petition;
    F.AddItem(GuildItem, 5863, GuildId, PlayerField::BANK_SLOT_START);
    TestFalse(TEXT("A bank-only charter cannot be opened through the bag route"), H.OpenPetitionItem(GuildItem));
    F.AddItem(GuildItem, 5863, GuildId);
    if (!TestTrue(TEXT("Open uses the full owned item GUID in 01BE"),
        H.OpenPetitionItem(GuildItem) && F.LastIs(0x01BE, FWire().Add(GuildItem)))) return false;

    const auto Empty = Signatures(GuildItem, PlayerGuid, GuildId);
    const auto Info = Details(GuildId, PlayerGuid, 0, 2, "Guild Alpha");
    int32 Before = F.Requests.Num();
    const uint32 Revision = P.CharterRevision;
    F.ReadPrefixes(0x01BF, Empty);
    F.Read(0x01BF, Signatures(ArenaItem, PlayerGuid, GuildId));
    F.Read(0x01BF, Signatures(GuildItem, PlayerGuid, GuildId + 1));
    F.Read(0x01C7, Info);
    TestTrue(TEXT("No matched signature reply means no charter details or query"),
        !P.Charter.IsReady() && P.CharterRevision == Revision && F.Requests.Num() == Before);
    F.Read(0x01BF, Empty);
    TestTrue(TEXT("A matching empty signature list requests by 31-bit ID and full GUID"),
        P.Charter.bHasSignatures && !P.Charter.IsReady() && F.LastIs(0x01C6, FWire().Add(GuildId).Add(GuildItem)));
    F.ReadPrefixes(0x01C7, Info);
    F.Read(0x01C7, Details(GuildId, OwnerGuid, 0, 2, "Other Owner"));
    F.Read(0x01C7, Details(ArenaId, PlayerGuid, 0, 2, "Other ID"));
    TestFalse(TEXT("Malformed, foreign ID and foreign owner details cannot open an owned charter"), P.Charter.IsReady());
    F.Read(0x01C7, Info);
    TestTrue(TEXT("Guild charter details are ready and read the server's actual minimum"),
        P.Charter.IsReady() && P.Charter.OwnerGuid == PlayerGuid && P.Charter.RequiredSignatures == 2 &&
        P.Charter.MaxSignatures == 2 && P.Charter.Name == TEXT("Guild Alpha"));
    TestTrue(TEXT("Offer targets the selected player with guild type zero"),
        H.OfferPetition(FirstSigner) && F.LastIs(0x01C3, FWire().Add(0u).Add(GuildItem).Add(FirstSigner)));
    F.Read(0x01C1, Signed(ArenaItem, FirstSigner, 0));
    TestTrue(TEXT("An unrelated item cannot add a signature"), P.Charter.Signatures.IsEmpty() && !P.SignResultRevision);
    F.Read(0x01C1, Signed(GuildItem, FirstSigner, 0));
    F.Read(0x01C1, Signed(GuildItem, FirstSigner, 0));
    F.Read(0x01C1, Signed(GuildItem, OtherCharacter, 1));
    TestTrue(TEXT("Owner sees a single signer, even for replay and another character's duplicate result"),
        P.Charter.Signatures == TArray<uint64>{FirstSigner} && P.SignResultRevision == 2 &&
        !P.SignResult.bLocalSigner && P.SignResult.SignerGuid == OtherCharacter && P.SignResult.Code == 1);
    TestTrue(TEXT("A second recipient can be offered the same charter"), H.OfferPetition(OtherCharacter));
    F.Read(0x01C2, FWire().Add(OwnerGuid));
    TestEqual(TEXT("Untracked decline cannot affect the displayed offer"), P.DeclineRevision, 0u);
    F.Read(0x01C2, FWire().Add(OtherCharacter));
    TestTrue(TEXT("Decline carries the known target GUID, without removing a signature"),
        P.DeclineRevision == 1 && P.DeclinerGuid == OtherCharacter && P.Charter.Signatures.Num() == 1);
    TestTrue(TEXT("Rename sends item GUID and a terminated name"), H.RenamePetition(GuildItem, TEXT("Guild Beta")) &&
        F.LastIs(0x02C1, FWire().Add(GuildItem).Text("Guild Beta")));
    F.ReadPrefixes(0x02C1, FWire().Add(GuildItem).Text("Guild Beta"));
    F.Read(0x02C1, FWire().Add(ArenaItem).Text("Wrong Item"));
    F.Read(0x02C1, FWire().Add(GuildItem).Text("Earlier Name"));
    TestEqual(TEXT("The proposed name is not displayed before the matching reply"), P.Charter.Name, FString(TEXT("Guild Alpha")));
    F.Read(0x02C1, FWire().Add(GuildItem).Text("Guild Beta"));
    TestTrue(TEXT("Confirmed rename preserves the signers"),
        P.Charter.Name == TEXT("Guild Beta") && P.Charter.Signatures.Num() == 1);

    Before = F.Requests.Num();
    const auto Renamed = Details(GuildId, PlayerGuid, 0, 2, "Guild Beta");
    F.Read(0x01C7, Renamed);
    F.Read(0x01C7, Renamed);
    TestTrue(TEXT("Unsolicited detail updates coalesce to one 01BE for a possible signature removal"),
        F.Requests.Num() == Before + 1 && F.LastIs(0x01BE, FWire().Add(GuildItem)));
    F.Read(0x01BF, Empty);
    TestTrue(TEXT("Replacing the signature list removes missing names without another 01C6"),
        P.Charter.Signatures.IsEmpty() && P.Charter.IsReady() && F.Requests.Num() == Before + 1);

    TestTrue(TEXT("Guild turn-in sends just the item GUID"),
        H.TurnInPetition(GuildItem) && F.LastIs(0x01C4, FWire().Add(GuildItem)));
    F.ReadPrefixes(0x01C5, FWire().Add(4u));
    F.Read(0x0093, FWire().Add(0u).Text("Guild Beta").Add(0u));
    TestFalse(TEXT("A second turn-in cannot overtake the first, even after the guild notification"),
        H.TurnInPetition(GuildItem));
    F.Read(0x01C5, FWire().Add(4u));
    TestTrue(TEXT("Insufficient signatures retain the charter and item"),
        P.TurnInResult.Code == 4 && P.TurnInResult.Guid == GuildItem && P.Charter.IsReady() &&
        H.EntityManager.FindItem(GuildItem));
    TestTrue(TEXT("The same charter can be retried after failure"), H.TurnInPetition(GuildItem));
    H.EntityManager.Remove(GuildItem); // Inventory removal can precede the turn-in result.
    H.RequestPetitionRegistrar(ArenaNpc);
    F.Read(0x01BC, Vendor(ArenaNpc, true));
    F.Read(0x01C5, FWire().Add(0u));
    TestTrue(TEXT("Turn-in success is still associated with the consumed item"),
        !P.Charter.Guid && P.TurnInResult.Code == 0 && P.TurnInResult.Guid == GuildItem &&
        P.TurnInResultRevision == 2);
    TestEqual(TEXT("Turn-in success cannot close a different registrar opened while waiting"), P.Registrar.Guid, ArenaNpc);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowPetitionOffersTest, "WowUnreal.Network.PetitionOffersAndReset",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FWowPetitionOffersTest::RunTest(const FString&)
{
    FPetitionFixture F;
    auto& H = F.Packets;
    const auto& P = H.Petition;
    const auto Offer = Signatures(ArenaItem, FirstSigner, ArenaId, {OtherCharacter});
    const auto Info = Details(ArenaId, OwnerGuid, 3, 2, "Arena Alpha");
    F.ReadPrefixes(0x01BF, Offer);
    TestTrue(TEXT("A truncated incoming offer is ignored"), F.Requests.IsEmpty() && !P.Charter.Guid);
    F.Read(0x01BF, Offer);
    TestTrue(TEXT("An incoming offer has a sender, but waits for the server to identify the owner"),
        P.Charter.bOffer && !P.Charter.IsReady() && P.Charter.SenderGuid == FirstSigner &&
        P.Charter.OwnerGuid == 0 && F.LastIs(0x01C6, FWire().Add(ArenaId).Add(ArenaItem)));
    F.Read(0x01C7, Info);
    TestTrue(TEXT("Arena details use the owner from the query and preserve existing signers"),
        P.Charter.IsReady() && P.Charter.OwnerGuid == OwnerGuid && P.Charter.TeamSize == 3 &&
        P.Charter.RequiredSignatures == 2 && P.Charter.Signatures == TArray<uint64>{OtherCharacter});
    TestTrue(TEXT("Sign sends GUID and choice 1 and waits for an authoritative reply"),
        H.SignPetition() && P.Charter.bSignPending && F.LastIs(0x01C0, FWire().Add(ArenaItem).Add(uint8(1))));
    F.Read(0x01C1, Signed(ArenaItem, FirstSigner, 0));
    F.Read(0x01C1, Signed(GuildItem, PlayerGuid, 0));
    TestTrue(TEXT("Neither another player nor a different charter satisfies a local sign request"),
        P.Charter.bSignPending && !P.SignResultRevision);
    F.Read(0x01C1, Signed(ArenaItem, PlayerGuid, 1));
    TestTrue(TEXT("An account duplicate preserves visible rows and clears only the local request"),
        P.Charter.IsReady() && !P.Charter.bSignPending && P.SignResult.bLocalSigner && P.SignResult.Code == 1 &&
        P.Charter.Signatures == TArray<uint64>{OtherCharacter});
    TestTrue(TEXT("A second local request can be issued after the duplicate result"), H.SignPetition(2));
    TestTrue(TEXT("The requested choice byte is preserved"), F.LastIs(0x01C0, FWire().Add(ArenaItem).Add(uint8(2))));
    F.Read(0x01C1, Signed(ArenaItem, PlayerGuid, 0));
    TestTrue(TEXT("Successful signing closes without sending a decline"),
        !P.Charter.Guid && P.SignResult.bLocalSigner && P.SignResult.Code == 0 &&
        F.LastIs(0x01C0, FWire().Add(ArenaItem).Add(uint8(2))));
    F.Read(0x01BF, Offer);
    F.Read(0x01C7, Info);
    H.ClosePetition();
    TestTrue(TEXT("Closing an unsigned offer declines by full item GUID"),
        !P.Charter.Guid && F.LastIs(0x01C2, FWire().Add(ArenaItem)));

    const FWowPetitionBanner Banner{0xFF112233, 7, 0xFF445566, 9, 0xFF778899};
    F.AddItem(ArenaItem, 23562, ArenaId);
    TestFalse(TEXT("An arena charter cannot be submitted without its banner"), H.TurnInPetition(ArenaItem));
    TestTrue(TEXT("An arena bag charter can be turned in without an open window and uses a 28-byte body"),
        H.TurnInPetition(ArenaItem, &Banner) && F.LastIs(0x01C4,
            FWire().Add(ArenaItem).Add(0xFF112233u).Add(7u).Add(0xFF445566u).Add(9u).Add(0xFF778899u)));
    F.Read(0x01C5, FWire().Add(4u));

    for (uint32 Size : {2u, 3u, 5u})
    {
        const uint32 Entry = Size == 2 ? 23560 : Size == 3 ? 23561 : 23562;
        H.ClosePetition();
        F.OpenArena(Entry, Size);
        TestTrue(TEXT("Every owned arena type reads size and minimum from the details reply"),
            P.Charter.IsReady() && P.Charter.TeamSize == Size && P.Charter.RequiredSignatures == Size - 1);
    }
    TestTrue(TEXT("Arena offers put the team size before the item and recipient GUIDs"),
        H.OfferPetition(FirstSigner) && F.LastIs(0x01C3, FWire().Add(5u).Add(ArenaItem).Add(FirstSigner)));
    F.ReadPrefixes(0x038F, FWire().Add(FirstSigner));
    F.Read(0x038F, FWire().Add(OwnerGuid));
    TestEqual(TEXT("Legacy arena offer error requires the matching recipient"), P.OfferErrorRevision, 0u);
    F.Read(0x038F, FWire().Add(FirstSigner));
    TestTrue(TEXT("Legacy offer error exposes the named recipient and keeps the charter intact"),
        P.OfferErrorRevision == 1 && P.OfferErrorGuid == FirstSigner && P.Charter.IsReady());
    TestTrue(TEXT("Begin turn-in and a registrar request so reset exercises pending commands"),
        H.TurnInPetition(ArenaItem, &Banner) && H.RequestPetitionRegistrar(ArenaNpc));
    H.ResetPetitionState();
    const int32 Before = F.Requests.Num();
    const uint32 ResultRevision = P.TurnInResultRevision;
    F.Read(0x01BC, Vendor(ArenaNpc, true));
    F.Read(0x01BF, Signatures(ArenaItem, PlayerGuid, ArenaId));
    F.Read(0x01C7, Details(ArenaId, PlayerGuid, 5, 4, "Late"));
    F.Read(0x01C1, Signed(ArenaItem, FirstSigner, 0));
    F.Read(0x01C5, FWire().Add(0u));
    TestTrue(TEXT("Reset drops pending registrar, charter, result and all follow-up requests"),
        !P.Registrar.Guid && !P.Charter.Guid && !P.TurnInResult.Guid && !P.OfferErrorGuid &&
        P.TurnInResultRevision == ResultRevision && F.Requests.Num() == Before);
    TestTrue(TEXT("The same item can start a fresh turn-in after resetting the transport state"),
        H.TurnInPetition(ArenaItem, &Banner));
    return true;
}
#endif
