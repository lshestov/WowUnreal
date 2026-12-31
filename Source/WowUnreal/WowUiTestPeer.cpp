#include "WowUiTestPeer.h"
#include "WowQaPlayerFixtures.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Formats/Dbc/DbcStore.h"

namespace
{
TSharedPtr<FJsonObject> ReadPeerJson(const FString& Path)
{
    FString Text; TSharedPtr<FJsonObject> Json;
    if(FFileHelper::LoadFileToString(Text,*Path)) FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text),Json);
    return Json;
}
}
bool FWowUiTestPeer::Start(const FString& Fixture, uint64 MainGuid, bool CleanupOnly, uint64 ExpectedFounderGuid,
    uint32 ArenaFounderSize)
{
    if(Client.IsValid() || FPaths::GetCleanFilename(Fixture)!=TEXT("wowunreal-ui-peer-fixture.json")) return false;
    const auto Config=ReadPeerJson(Fixture); FString Account,Password;
    if(!Config || !Config->TryGetStringField(TEXT("account"),Account) || !Config->TryGetStringField(TEXT("password"),Password) || !Config->TryGetStringField(TEXT("character"),Character) || !Config->TryGetStringField(TEXT("token"),Token)) return false;
    if(!Account.StartsWith(TEXT("QA_UI_")) || !Character.StartsWith(TEXT("Uiq")) || Character.Len()>12 || Token.Len()!=32 || uint64(Config->GetNumberField(TEXT("masterGuid")))!=MainGuid) return false;
    for(TCHAR C:Token) if(!FChar::IsHexDigit(C)) return false;
    for(TCHAR C:Character) if(!FChar::IsAlpha(C)) return false;
    bool bPreserveGuildFounder = false, bPreserveArenaFounder = false;
    if ((Config->HasField(TEXT("qaPreserveGuildFounder")) &&
            !Config->TryGetBoolField(TEXT("qaPreserveGuildFounder"), bPreserveGuildFounder)) ||
        (Config->HasField(TEXT("qaPreserveArenaFounder")) &&
            !Config->TryGetBoolField(TEXT("qaPreserveArenaFounder"), bPreserveArenaFounder))) return false;
    const bool bPreserveFounder = bPreserveGuildFounder || bPreserveArenaFounder;
    if ((bPreserveGuildFounder && bPreserveArenaFounder) || bPreserveFounder != (ExpectedFounderGuid != 0) ||
        bPreserveArenaFounder != (ArenaFounderSize != 0) ||
        (bPreserveArenaFounder && WowQaPlayerFixtures::ArenaFounderSlot(ArenaFounderSize) == INDEX_NONE)) return false;
    if (bPreserveFounder)
    {
#if UE_BUILD_SHIPPING
        return false;
#else
        double Guid = 0;
        if (CleanupOnly || ExpectedFounderGuid == MainGuid || Account.Len() != 14 ||
            !WowQaPlayerFixtures::IsQaCharacterName(Character) ||
            !Config->HasTypedField<EJson::Number>(TEXT("guid")) || !Config->TryGetNumberField(TEXT("guid"), Guid) ||
            !WowQaPlayerFixtures::IsPlayerGuid(Guid) || uint64(Guid) != ExpectedFounderGuid) return false;
        for (int32 Index = 6; Index < Account.Len(); ++Index)
            if (!FChar::IsHexDigit(Account[Index])) return false;
#endif
    }
    FounderGuid = ExpectedFounderGuid;
    FounderArenaSize = ArenaFounderSize;
    Path=Fixture; MasterGuid=MainGuid; Cleanup=CleanupOnly;
    Client.Reset(NewObject<UWowConnectionManager>());
    Client->PacketHandler.OnTeleportRequest.AddLambda([this](uint64 Guid,uint32 Order,uint32 Time,FVector Position,float Orientation)
    {
        if(!Client.IsValid() || Guid!=Client->PacketHandler.EntityManager.LocalPlayerGuid) return;
        if(auto* P=Client->PacketHandler.EntityManager.GetLocalPlayer()) {P->Movement.Position=Position; P->Movement.Orientation=Orientation;}
        Client->SendTeleportAck(Guid,Order,Time);
    });
    Client->PacketHandler.OnMapTransfer.AddLambda([this](uint32,float,float,float,float,uint32)
    {
        // NEW_WORLD has already updated the peer's authoritative map/position.
        if(Client.IsValid()) Client->SendRawPacket(WowOpcode::MSG_MOVE_WORLDPORT_ACK,{});
    });
    Client->Login(Account,Password,TEXT("127.0.0.1"),3724); Status(TEXT("connecting")); return true;
}
void FWowUiTestPeer::Status(const FString& Phase)
{
    if(Path.IsEmpty() || LastPhase==Phase) return;
    LastPhase=Phase; const auto Json=MakeShared<FJsonObject>(); Json->SetStringField(TEXT("token"),Token); Json->SetStringField(TEXT("phase"),Phase); Json->SetNumberField(TEXT("guid"),double(CharacterGuid));
    FString Text; FJsonSerializer::Serialize(Json,TJsonWriterFactory<>::Create(&Text)); FFileHelper::SaveStringToFile(Text,*(Path+TEXT(".status.json")));
}
void FWowUiTestPeer::Fail(const TCHAR* Message)
{
    if(Failure.IsEmpty()) Failure=Message; Status(TEXT("error")); Stop();
}
bool FWowUiTestPeer::Ready() const
{
    return Client.IsValid() && Client->GetState()==EWowSessionState::WorldInGame && Client->PacketHandler.EntityManager.GetLocalPlayer() && !Stopping && Failure.IsEmpty();
}
void FWowUiTestPeer::Stop()
{
    if(Stopping || Finished) return;
    Stopping=true; StopAt=FPlatformTime::Seconds();
    if(!Client.IsValid()) { Finished=true; return; }
    if (FounderGuid)
    {
        // Only the Python lifecycle may delete founders after checking disband.
        if (Client->GetState() == EWowSessionState::WorldInGame) Client->RequestLogout();
        else { Client->Disconnect(); Finished = true; Status(TEXT("preserved")); }
        return;
    }
    if(auto* Player=Client->PacketHandler.EntityManager.GetLocalPlayer()) Client->SendMovement(WowOpcode::MSG_MOVE_STOP,Player->Movement.Position,Player->Movement.Orientation,0);
    Walking=false;
    Client->SendCancelTrade();
    const auto& Duel=Client->PacketHandler.CurrentDuel;
    if(Duel.ArbiterGuid && Duel.InitiatorGuid==MasterGuid) Client->SendCancelDuel(int64(Duel.ArbiterGuid));
    if(Client->PacketHandler.GroupInfo.FindMember(MasterGuid)) Client->SendRawPacket(0x007B,{});
    if(Client->GetState()==EWowSessionState::WorldInGame) Client->RequestLogout();
}

bool FWowUiTestPeer::LogoutKeepingCharacter()
{
    if (KeepCharacterOnLogout) return true;
    if (Cleanup || !Ready() || CharacterGuid == 0) return false;
    KeepCharacterOnLogout = true;
    Stop();
    return true;
}

void FWowUiTestPeer::Tick()
{
    if(!Client.IsValid() || Finished) return;
    const double Now=FPlatformTime::Seconds(); const auto State=Client->GetState();
    if(Stopping && Now-StopAt>65) { Client->Disconnect(); Finished=true; Failure=TEXT("QA peer cleanup timed out"); Status(TEXT("cleanup_failed")); return; }
    if(State==EWowSessionState::Error || State==EWowSessionState::Disconnected)
    {
        if (Stopping && FounderGuid)
        {
            Finished = true;
            if (Failure.IsEmpty()) Failure = TEXT("QA founder disconnected before logout was confirmed");
            Status(TEXT("cleanup_failed"));
            return;
        }
        if(Stopping && !CharacterGuid) {Finished=true; Status(TEXT("deleted")); return;}
        if(!Stopping) Fail(TEXT("QA peer connection failed")); return;
    }
    if(State==EWowSessionState::AuthHaveRealmList)
    {
        const auto Realms=Client->GetCachedRealms();
        if(Realms.Num()!=1 || Realms[0].Address!=TEXT("127.0.0.1") || Realms[0].Port!=8085) { Fail(TEXT("QA peer requires the project loopback realm")); return; }
        Client->SelectRealm(0); return;
    }
    if(State==EWowSessionState::WorldAuthenticated) {Client->RequestCharacterList(); return;}
    if(State==EWowSessionState::WorldHaveCharList)
    {
        const auto Characters=Client->GetCachedCharacters();
        if (FounderGuid && (Characters.Num() != 1 || Characters[0].Name != Character ||
            uint64(Characters[0].Guid) != FounderGuid ||
            (!Stopping && (Characters[0].GuildId || (FounderArenaSize && Characters[0].Level != 80)))))
        {
            if (Failure.IsEmpty()) Failure = TEXT("QA founder character identity or starting state changed");
            Client->Disconnect();
            Finished = true;
            Status(TEXT("cleanup_failed"));
            return;
        }
        if (Stopping && (KeepCharacterOnLogout || FounderGuid))
        {
            if (Characters.Num() != 1 || Characters[0].Name != Character || uint64(Characters[0].Guid) != CharacterGuid)
            {
                Client->Disconnect();
                Failure = TEXT("QA peer character identity changed during logout");
                Finished = true;
                Status(TEXT("cleanup_failed"));
                return;
            }
            Client->Disconnect();
            Finished = true;
            Status(TEXT("offline"));
            return;
        }
        if(Characters.Num()>1 || (Characters.Num()==1 && Characters[0].Name!=Character)) {Fail(TEXT("QA peer account contains an unexpected character")); return;}
        if(Characters.Num()==1) CharacterGuid=uint64(Characters[0].Guid);
        if(Stopping || Cleanup)
        {
            if(Characters.IsEmpty()) {Client->Disconnect(); Finished=true; Status(TEXT("deleted")); return;}
            if(!Deleting) {Deleting=true; Client->DeleteCharacter(int64(CharacterGuid));} return;
        }
        if(Characters.IsEmpty())
        {
            if(!Creating) {Creating=true; Client->CreateCharacter(Character,1,1,0);} return;
        }
        Status(TEXT("character_ready"));
        const auto Gate=ReadPeerJson(Path+TEXT(".ready.json"));
        if(!Entering && Gate && Gate->GetStringField(TEXT("token"))==Token && uint64(Gate->GetNumberField(TEXT("guid")))==CharacterGuid && Gate->GetBoolField(TEXT("login"))) {Entering=true; Client->EnterWorld(int64(CharacterGuid));}
        return;
    }
    if(State==EWowSessionState::WorldInGame)
    {
        if(Stopping) return;
        if(!WorldReady)
        {
            WorldReady=true; TArray<uint8> Data; Data.Append(reinterpret_cast<const uint8*>(&CharacterGuid),8);
            Client->SendRawPacket(0x026A,Data); Client->SendNameQuery(int64(MasterGuid)); Status(TEXT("in_world"));
        }
        // The headless peer cannot play a camera track.
        auto& Packets = Client->PacketHandler;
        if (Packets.GetCinematicSequence()) Packets.FinishCinematic(Packets.GetCinematicRevision());
        if(Now-LastPing>10) {Client->SendKeepAlive(); LastPing=Now;}
        if(Walking && Now-WalkAt>=.1)
        {
            const double Elapsed=FMath::Min(Now-WalkAt,.25); WalkAt=Now;
            WalkDistance=FMath::Min(WalkDistance+Elapsed*6.,double(FMath::Abs(WalkRequest)));
            const FVector Position=WalkOrigin+FVector(FMath::Sign(WalkRequest)*WalkDistance,0,0);
            const bool Done=WalkDistance>=FMath::Abs(WalkRequest);
            if(auto* Player=Client->PacketHandler.EntityManager.GetLocalPlayer()) {Player->Movement.Position=Position; Player->Movement.Orientation=WalkRequest>=0?0:PI;}
            Client->SendMovement(Done?WowOpcode::MSG_MOVE_STOP:WowOpcode::MSG_MOVE_HEARTBEAT,Position,WalkRequest>=0?0:PI,Done?0:1);
            if(Done) {Walking=false; WalkComplete=true;}
        }
        auto& T=Client->PacketHandler.CurrentTrade;
        if(T.TraderGuid && T.TraderGuid!=MasterGuid) {Client->SendCancelTrade(); return;}
        if(T.Status==WowTradeStatus::BEGIN_TRADE) Client->SendBeginTrade();
        Client->TickTradeState();
        Client->PacketHandler.TickAuctionHouse();
    }
}
bool FWowUiTestPeer::Command(const FString& Action,int32 Slot,uint32 Value)
{
    if(!Ready()) return false;
    if (FounderGuid)
    {
        const bool bSign = Action == TEXT("petition_sign");
        const uint32 ExpectedValue = bSign ? FounderArenaSize : 0;
        if (Slot != 0 || Value != ExpectedValue || (!bSign && Action != TEXT("petition_wait_signed"))) return false;
        if (bSign && FounderArenaSize)
        {
            using namespace WowQaPlayerFixtures;
            const auto* Player = Client->PacketHandler.EntityManager.GetLocalPlayer();
            const int32 TeamField = UnitField::END + ArenaTeamFieldOffset(ArenaFounderSlot(FounderArenaSize));
            if (!Player || Player->Guid != FounderGuid || Player->GetField(TeamField)) return false;
        }
    }
    if (Action == TEXT("petition_decline") || Action == TEXT("petition_sign"))
    {
        auto& Packets = Client->PacketHandler;
        const auto& Charter = Packets.Petition.Charter;
        if (!Charter.IsReady() || !Charter.bOffer || Charter.bSignPending ||
            !Charter.Guid || !Charter.PetitionId || Charter.OwnerGuid != MasterGuid ||
            Charter.SenderGuid != MasterGuid || Charter.TeamSize != Value ||
            (FounderGuid && Charter.RequiredSignatures !=
                (FounderArenaSize ? FounderArenaSize - 1 : uint32(WowQaPlayerFixtures::GuildSignerCount))) ||
            Charter.Signatures.Contains(CharacterGuid))
        {
            return false;
        }
        const uint64 ItemGuid = Charter.Guid;
        const uint32 PetitionId = Charter.PetitionId;
        const bool bSign = Action == TEXT("petition_sign");
        const bool bSent = bSign ? Packets.SignPetition() : Packets.DeclinePetition();
        if (!bSent) return false;
        if (bSign)
        {
            SigningPetitionGuid = ItemGuid;
            SigningPetitionId = PetitionId;
        }
        UE_LOG(LogTemp, Log, TEXT("QA_CHARTER_PEER %s %llu %u %llu %llu"), *Action,
            ItemGuid, PetitionId, MasterGuid, CharacterGuid);
        return true;
    }
    if (Action == TEXT("petition_wait_signed"))
    {
        const auto& State = Client->PacketHandler.Petition;
        const auto& Result = State.SignResult;
        if (!SigningPetitionGuid || !SigningPetitionId || !State.SignResultRevision ||
            Result.Guid != SigningPetitionGuid || Result.SignerGuid != CharacterGuid ||
            Result.Code != 0 || !Result.bLocalSigner)
        {
            return false;
        }
        UE_LOG(LogTemp, Log, TEXT("QA_CHARTER_PEER signed %llu %u %llu %llu"),
            SigningPetitionGuid, SigningPetitionId, MasterGuid, CharacterGuid);
        SigningPetitionGuid = 0;
        SigningPetitionId = 0;
        return true;
    }
#if !UE_BUILD_SHIPPING
    if (Action == TEXT("petition_owner_registrar") || Action == TEXT("petition_owner_buy") ||
        Action == TEXT("petition_owner_open") || Action == TEXT("petition_owner_offer"))
    {
        constexpr uint32 RegistrarEntry = 4974, CharterEntry = 5863;
        constexpr uint32 CharterCost = 1000, RequiredSignatures = 9;
        auto& Packets = Client->PacketHandler;
        auto& Entities = Packets.EntityManager;
        const auto* Owner = Entities.GetLocalPlayer();
        const auto* Signer = Entities.FindPlayer(MasterGuid);
        if (Cleanup || Slot != 0 || !Owner || Owner->Guid != CharacterGuid ||
            !Signer || Signer->Guid == CharacterGuid || Packets.CurrentMapId != 0 ||
            Owner->GetField(PlayerField::GUILD_ID) || Signer->GetField(PlayerField::GUILD_ID) ||
            (Action == TEXT("petition_owner_offer") ? Value > 1 : Value != 0))
            return false;

        FString Title = TEXT("QA UI ");
        for (int32 Index = 0; Index < 8; ++Index)
        {
            const TCHAR Digit = FChar::ToLower(Token[Index]);
            const int32 Offset = FChar::IsDigit(Digit) ? Digit - TEXT('0') : Digit - TEXT('a') + 10;
            Title.AppendChar(TCHAR(TEXT('a') + Offset));
        }
        const FWowItemEntity* CharterItem = nullptr;
        for (const auto* Item : Entities.GetInventoryItems(false, false))
        {
            if (Item->Entry != CharterEntry) continue;
            if (CharterItem || Item->GetOwnerGuid() != CharacterGuid) return false;
            CharterItem = Item;
        }

        if (Action == TEXT("petition_owner_registrar"))
        {
            if (Owner->GetCoinage() != CharterCost || CharterItem) return false;
            for (const auto& Pair : Entities.GetAll())
            {
                const auto* Npc = Pair.Value.Get();
                if (Npc && Npc->IsUnit() && Npc->Entry == RegistrarEntry && FVector::DistSquared(Owner->Movement.Position, Npc->Movement.Position) <= 25.0)
                    return Packets.RequestPetitionRegistrar(Npc->Guid);
            }
            return false;
        }
        if (Action == TEXT("petition_owner_buy"))
        {
            const auto& Registrar = Packets.Petition.Registrar;
            const auto* Npc = Entities.FindUnit(Registrar.Guid);
            if (Owner->GetCoinage() != CharterCost || CharterItem || !Npc || Npc->Entry != RegistrarEntry ||
                FVector::DistSquared(Owner->Movement.Position, Npc->Movement.Position) > 25.0 || Registrar.bArena || Registrar.Offers.Num() != 1)
                return false;
            const auto& Offer = Registrar.Offers[0];
            if (Offer.Index != 1 || Offer.ItemEntry != CharterEntry || Offer.Cost != CharterCost ||
                Offer.TeamSize != 0 || Offer.RequiredSignatures != RequiredSignatures)
                return false;
            if (!Packets.BuyPetition(Offer.Index, Title)) return false;
            // Keep the charter available for proof after logout. The owned fixture driver deletes the peer.
            KeepCharacterOnLogout = true;
            return true;
        }

        if (!CharterItem || Owner->GetCoinage() != 0) return false;
        if (Action == TEXT("petition_owner_open")) return Packets.OpenPetitionItem(CharterItem->Guid);

        const auto& State = Packets.Petition;
        const auto& Charter = State.Charter;
        if (!Charter.IsReady() || Charter.bOffer || Charter.TeamSize != 0 ||
            Charter.Guid != CharterItem->Guid || Charter.OwnerGuid != CharacterGuid || Charter.Name != Title ||
            Charter.RequiredSignatures != RequiredSignatures || Charter.MaxSignatures != RequiredSignatures ||
            Charter.Signatures.Num() != int32(Value))
            return false;
        if (Value == 1 && (!Charter.Signatures.Contains(MasterGuid) || !State.SignResultRevision ||
            State.SignResult.Guid != Charter.Guid || State.SignResult.SignerGuid != MasterGuid ||
            State.SignResult.bLocalSigner || State.SignResult.Code != 0))
            return false;
        if (!Packets.OfferPetition(MasterGuid)) return false;
        UE_LOG(LogTemp, Log, TEXT("QA_SIGNER_OFFER %llu %u %llu %llu %u"),
            Charter.Guid, Charter.PetitionId, CharacterGuid, MasterGuid, Value);
        return true;
    }
#endif
    if (Action == TEXT("auction_open"))
    {
        auto& H = Client->PacketHandler;
        if (H.Auction.Guid) return true;
        if (H.Auction.RequestedGuid) return false;
        for (const auto& Pair : H.EntityManager.GetAll())
        {
            const auto* Npc = Pair.Value.Get();
            if (!Npc || !Npc->IsUnit() || Npc->Entry != Value || !(Npc->GetField(UnitField::NPC_FLAGS) & WowNpcFlags::AUCTIONEER)) continue;
            H.RequestAuctionHouse(Npc->Guid);
            break;
        }
        return false;
    }
    if (Action == TEXT("auction_sell"))
    {
        auto& H = Client->PacketHandler;
        if (!H.Auction.Guid || H.Auction.PendingAction || Slot < 1) return false;
        for (const auto* Item : H.EntityManager.GetInventoryItems())
        {
            uint8 Bag = 0, Position = 0;
            if (Item->Entry != Value || Item->GetStackCount() < 1 || !Client->FindCarriedItemPosition(Item->Guid, Bag, Position)) continue;
            H.SetAuctionSellItem(Item->Guid);
            FWowAuctionSale Sale;
            Sale.Sources = {{Item->Guid, 1}};
            Sale.StartBid = Sale.Buyout = uint32(Slot);
            Sale.Duration = 720;
            Sale.StackSize = Sale.Total = 1;
            H.StartAuctionSale(MoveTemp(Sale));
            // The owned-account runner cancels any still-active lots before deleting the seller.
            if (H.Auction.PendingAction) KeepCharacterOnLogout = true;
            return H.Auction.PendingAction.IsSet();
        }
        return false;
    }
    if (Action == TEXT("auction_buy_primary"))
    {
        auto& H = Client->PacketHandler;
        if (!H.Auction.Guid || H.Auction.PendingAction || Slot < 1 || !Value) return false;
        const auto Browse = EWowAuctionList::Browse;
        const auto* Row = H.Auction.List(Browse).Rows.FindByPredicate([&](const auto& Lot)
            { return Lot.Owner == MasterGuid && Lot.Item.ItemEntry == uint32(Slot) && Lot.Buyout == Value; });
        if (Row)
        {
            H.BidOnAuction(Browse, Row->Id, Value);
            return H.Auction.PendingAction.IsSet();
        }
        const auto* Item = H.ItemTemplates.Find(uint32(Slot));
        if (!Item) { Client->RequestItemTemplate(uint32(Slot)); return false; }
        FWowAuctionQuery Query;
        Query.Name = Item->Name;
        H.QueryAuctions(Browse, Query);
        return false;
    }
    if (Action == TEXT("quest_share") || Action == TEXT("quest_decline") || Action == TEXT("quest_accept"))
    {
        const auto& Packets = Client->PacketHandler;
        if (!Value || !Packets.GroupInfo.FindMember(MasterGuid)) return false;
        if (Action == TEXT("quest_share"))
        {
            Client->RequestQuestTemplate(Value);
            return Client->SendQuestShare(Value);
        }
        const auto& Offer = Packets.QuestDetails;
        if (Offer.QuestId != Value || Offer.GetSharingPlayer(CharacterGuid) != MasterGuid || Offer.bShareResponseSent)
            return false;
        if (Action == TEXT("quest_decline")) return Client->SendSharedQuestDecline(Value);
        Client->SendQuestAccept(int64(Offer.QuestGiverGuid), int32(Value));
        return Offer.bShareResponseSent;
    }
#if !UE_BUILD_SHIPPING
    if (Action == TEXT("outfit_remove_recruits_shirt"))
    {
        constexpr uint8 ShirtSlot = PlayerField::EQUIPMENT_SLOT_SHIRT;
        constexpr uint32 RecruitsShirt = 38;
        const auto& Entities = Client->PacketHandler.EntityManager;
        const auto* Player = Entities.GetLocalPlayer();
        if (Slot != ShirtSlot || Value != RecruitsShirt || !Player || Player->Guid != CharacterGuid ||
            Player->GetRaceId() != 1 || Player->GetClassId() != 1 || Player->GetGenderId() != 0 ||
            !Entities.Find(MasterGuid)) return false;
        const auto* Shirt = Entities.FindItem(Player->GetEquipmentItemGuid(ShirtSlot));
        if (!Shirt || Shirt->Entry != RecruitsShirt) return false;
        for (uint8 Index = 0; Index < 16; ++Index)
        {
            if (!Player->GetBackpackItemGuid(Index))
                return Client->SendSwapItem(255, ShirtSlot, 255, 23 + Index);
        }
        return false;
    }
#endif
    if(Action==TEXT("equip_carried_item"))
    {
        for(const auto* Item:Client->PacketHandler.EntityManager.GetInventoryItems())
        {
            uint8 Bag=0,Position=0;
            if(Item->Entry!=Value || !Client->FindCarriedItemPosition(Item->Guid,Bag,Position)) continue;
            // The test peer polls this command. Resolve the template before dispatch so it
            // cannot enqueue a deferred user action and then wait for a second dispatch.
            if (!Client->PacketHandler.ItemTemplates.Contains(Item->Entry))
            {
                Client->RequestItemTemplate(Item->Entry);
                return false;
            }
            return Client->SendAutoEquipItem(Bag,Position);
        }
        return false;
    }
    if (Action == TEXT("summon_primary"))
    {
        constexpr uint32 SummonSpell = 48955;
        const auto& Packets = Client->PacketHandler;
        const auto* Target = Packets.EntityManager.Find(MasterGuid);
        if (!Target || !Target->IsPlayer() || !Packets.KnownSpells.Contains(SummonSpell)) return false;
        Client->SendSetSelection(int64(MasterGuid));
        Client->SendCastSpell(SummonSpell, MasterGuid);
        return true;
    }
#if !UE_BUILD_SHIPPING
    if (Action == TEXT("observe_primary_vehicle_seat"))
    {
        constexpr uint32 ChopperKit = 318;
        constexpr int32 PassengerSeat = 1;
        if ((Slot != PassengerSeat && Slot != -1) || Value != ChopperKit || CharacterGuid == MasterGuid)
            return false;
        const auto& Packets = Client->PacketHandler;
        const auto* Passenger = Packets.EntityManager.GetLocalPlayer();
        const auto* Driver = Packets.EntityManager.Find(MasterGuid);
        if (!Passenger || Passenger->Guid != CharacterGuid || !Driver || !Driver->IsPlayer() ||
            Driver->VehicleId != ChopperKit || !Packets.GroupInfo.FindMember(MasterGuid))
            return false;

        const auto& Move = Passenger->Movement;
        const uint64 ExpectedTransport = Slot == PassengerSeat ? MasterGuid : 0;
        if (Move.TransportGuid != ExpectedTransport || Move.TransportSeat != Slot) return false;
        UE_LOG(LogTemp, Log, TEXT("QA_PASSENGER32_SEAT %llu %llu %llu %d %u"),
            CharacterGuid, MasterGuid, Move.TransportGuid, int32(Move.TransportSeat), Driver->VehicleId);
        return true;
    }
#endif
    if (Action == TEXT("ride_primary")) return Client->PacketHandler.RequestSpellClick(MasterGuid);
    if (Action == TEXT("leave_primary_vehicle"))
    {
        const auto& Packets = Client->PacketHandler;
        const auto* Vehicle = Packets.GetRiddenVehicle(Packets.EntityManager.GetLocalPlayer());
        return Vehicle && Vehicle->Guid == MasterGuid && Client->PacketHandler.RequestVehicleExit();
    }
#if !UE_BUILD_SHIPPING
    if (Action == TEXT("start_fishing"))
    {
        constexpr uint32 Fishing = 7620, PoleEntry = 6256;
        const auto& Packets = Client->PacketHandler;
        const auto* Player = Packets.EntityManager.GetLocalPlayer();
        const auto* Pole = Player ? Packets.EntityManager.FindItem(Player->GetEquipmentItemGuid(15)) : nullptr;
        if (Slot != 0 || Value != 0 || !Player || !Pole || Pole->Entry != PoleEntry ||
            Client->GetTargetGuid() || Player->GetField64(UnitField::CHANNEL_OBJECT) ||
            !Packets.KnownSpells.Contains(Fishing)) return false;
        // Same untargeted cast as the observer's ordinary 221 spell action.
        Client->SendCastSpell(Fishing);
        return true;
    }
#endif
    if(Action==TEXT("cast_owned"))
    {
        if(Slot<0 || Slot>1 || !Client->PacketHandler.KnownSpells.Contains(Value)) return false;
        const auto* Player=Client->PacketHandler.EntityManager.GetLocalPlayer(); const auto* Target=Client->PacketHandler.EntityManager.Find(Slot?CharacterGuid:MasterGuid);
        if(!Player || !Target) return false;
        const FVector Direction=Target->Movement.Position-Player->Movement.Position;
        if(!Direction.IsNearlyZero()) Client->SendMovement(WowOpcode::MSG_MOVE_SET_FACING,Player->Movement.Position,FMath::Atan2(Direction.Y,Direction.X),0);
        Client->SendCastSpell(Value,Slot?CharacterGuid:MasterGuid); return true;
    }
    if(Action==TEXT("duel_accept") || Action==TEXT("duel_forfeit"))
    {
        const auto& D=Client->PacketHandler.CurrentDuel;
        if(D.InitiatorGuid!=MasterGuid || !D.ArbiterGuid) return false;
        if (Action==TEXT("duel_accept")) Client->SendAcceptDuel(int64(D.ArbiterGuid));
        else Client->SendCancelDuel(int64(D.ArbiterGuid));
        return true;
    }
    if(Action.StartsWith(TEXT("lfg_")))
    {
        const auto& H=Client->PacketHandler; const auto* P=H.EntityManager.GetLocalPlayer();
        const bool Solo=H.GroupInfo.IsEmpty() && (Action==TEXT("lfg_join") || Action==TEXT("lfg_proposal") || Action==TEXT("lfg_leave") || Action==TEXT("lfg_comment"));
        if(!P || (!Solo && !H.GroupInfo.FindMember(MasterGuid))) return false;
        const uint8 Class=P->GetClassId(); const uint32 Available=9u|((Class==1 || Class==2 || Class==6 || Class==11)?2u:0u)|((Class==2 || Class==5 || Class==7 || Class==11)?4u:0u);
        const auto Packet=[&](uint32 Op,const TArray<uint8>& Bytes){Client->SendRawPacket(Op,Bytes); return true;};
        const auto Append=[](TArray<uint8>& Bytes,auto V){Bytes.Append(reinterpret_cast<const uint8*>(&V),sizeof(V));}; TArray<uint8> Bytes;
        if(Action==TEXT("lfg_join"))
        {
            const auto* D=FDbcStore::Get().LfgUi().Dungeon(Value); if(!D || (!Solo && H.GroupInfo.LeaderGuid!=CharacterGuid) || Slot<0 || (uint32(Slot)&~Available) || !(Slot&14)) return false;
            Append(Bytes,uint32(Slot)); Bytes.Add(0); Bytes.Add(0); Bytes.Add(1); Append(Bytes,D->Entry()); Bytes.Add(3); Bytes.AddZeroed(4); return Packet(0x35C,Bytes);
        }
        if(Action==TEXT("lfg_role"))
        {
            if(H.Lfg.RoleCheck.State!=2 || Slot<0 || (uint32(Slot)&~Available)) return false; Bytes.Add(uint8(Slot)); return Packet(0x36A,Bytes);
        }
        if(Action==TEXT("lfg_proposal"))
        {
            const auto& Proposal=H.Lfg.Proposal; if(!Proposal.Valid || Proposal.State!=0 || Slot<0 || Slot>1) return false;
            for(const auto& M:Proposal.Members) if(M.Self && M.Answered) return true;
            Append(Bytes,Proposal.Id); Bytes.Add(uint8(Slot)); return Packet(0x362,Bytes);
        }
        if(Action==TEXT("lfg_teleport")) {if(!H.GroupInfo.IsLfgGroup() || Slot<0 || Slot>1) return false; Bytes.Add(uint8(Slot)); return Packet(0x370,Bytes);}
        if(Action==TEXT("lfg_vote")) {if(!H.Lfg.Boot.Progress || Slot<0 || Slot>1) return false; if(H.Lfg.Boot.Voted) return true; Bytes.Add(uint8(Slot)); return Packet(0x36C,Bytes);}
        if(Action==TEXT("lfg_boot")) {if(!H.GroupInfo.IsLfgGroup() || !Value || uint64(Value)==CharacterGuid || !H.GroupInfo.FindMember(Value)) return false; Append(Bytes,uint64(Value)); const char* Reason="Owned QA vote verification"; Bytes.Append(reinterpret_cast<const uint8*>(Reason),FCStringAnsi::Strlen(Reason)+1); return Packet(0x76,Bytes);}
        if(Action==TEXT("lfg_leave")) return Packet(0x35D,Bytes);
        if(Action==TEXT("lfg_comment")) {const char* Comment="Owned QA raid listing"; Bytes.Append(reinterpret_cast<const uint8*>(Comment),FCStringAnsi::Strlen(Comment)+1); return Packet(0x366,Bytes);}
        return false;
    }
    if(Action==TEXT("arena_queue"))
    {
        if(Slot<0 || Slot>2 || Value!=19911) return false;
        const auto& H=Client->PacketHandler;
        const auto* P=H.EntityManager.GetLocalPlayer(); uint64 Vendor=0;
        for(const auto& Pair:H.EntityManager.GetAll()) if(Pair.Value->IsUnit() && Pair.Value->Entry==Value && P
            && FVector::DistSquared(P->Movement.Position,Pair.Value->Movement.Position)<400) {Vendor=Pair.Key; break;}
        if(!Vendor) return false;
        TArray<uint8> Bytes; Bytes.Append(reinterpret_cast<const uint8*>(&Vendor),8); Bytes.Add(uint8(Slot)); Bytes.Add(0); Bytes.Add(0);
        Client->SendRawPacket(0x358,Bytes); return true;
    }
    if(Action==TEXT("arena_enter") || Action==TEXT("arena_leave"))
    {
        const auto& H=Client->PacketHandler;
        for(const auto& Q:H.Pvp.Queues) if(Q.Status && Q.Arena)
        {
            if(Action==TEXT("arena_enter") && Q.Status!=2) return Q.Status==3;
            TArray<uint8> Bytes; Bytes.Add(Q.Arena); Bytes.Add(0); Bytes.Append(reinterpret_cast<const uint8*>(&Q.Type),4);
            const uint16 Marker=0x1F90; Bytes.Append(reinterpret_cast<const uint8*>(&Marker),2);
            if(Action==TEXT("arena_enter") || Q.Status!=3) Bytes.Add(Action==TEXT("arena_enter")?1:0);
            Client->SendRawPacket(Q.Status==3 && Action==TEXT("arena_leave")?0x2E1:0x2D5,Bytes); return true;
        }
        return Action==TEXT("arena_leave");
    }
    if(Action==TEXT("arena_accept"))
    {
        auto& H=Client->PacketHandler; const FString MasterName=H.PlayerNameCache.FindRef(MasterGuid);
        if(MasterName.IsEmpty() || H.Pvp.Inviter!=MasterName || H.Pvp.Invitation.IsEmpty()) return false;
        Client->SendRawPacket(0x351,{}); H.Pvp.Inviter.Empty(); H.Pvp.Invitation.Empty(); return true;
    }
    if(Action==TEXT("guild_accept"))
    {
        auto& H=Client->PacketHandler; const FString MasterName=H.PlayerNameCache.FindRef(MasterGuid);
        if(MasterName.IsEmpty() || H.GuildInviter!=MasterName || H.GuildInvitation.IsEmpty()) return false;
        Client->SendRawPacket(0x84,{}); H.GuildInviter.Empty(); H.GuildInvitation.Empty(); return true;
    }
    if(Action==TEXT("guild_leave"))
    {
        const auto* P=Client->PacketHandler.EntityManager.GetLocalPlayer();
        if(!P || !P->GetField(PlayerField::GUILD_ID) || P->GetField(PlayerField::GUILD_RANK)==0) return false;
        Client->SendRawPacket(0x8D,{}); return true;
    }
    if(Action==TEXT("loot_roll"))
    {
        if(Slot<0 || Slot>3 || !Value || !Client->PacketHandler.GroupInfo.FindMember(MasterGuid)) return false;
        FWowLootRoll* Selected=nullptr;
        for(auto& Pair:Client->PacketHandler.LootRolls) if(Pair.Value.ItemId==Value && !Pair.Value.Finished && Pair.Value.Choice<0 && Pair.Value.PendingChoice<0 && Pair.Value.MillisecondsLeft()>0)
        {if(Selected) return false; Selected=&Pair.Value;}
        if(!Selected || !(Selected->VoteMask&(1<<Slot))) return false;
        TArray<uint8> Bytes; Bytes.Append(reinterpret_cast<const uint8*>(&Selected->Guid),8); Bytes.Append(reinterpret_cast<const uint8*>(&Selected->Slot),4); Bytes.Add(uint8(Slot));
        Client->SendRawPacket(0x02A0,Bytes); Selected->PendingChoice=Slot; return true;
    }
    if(Action.StartsWith(TEXT("group_")))
    {
        auto& H=Client->PacketHandler; const auto& G=H.GroupInfo;
        const FString MasterName=H.PlayerNameCache.FindRef(MasterGuid);
        if(Action==TEXT("group_invite"))
        {
            if(MasterName.IsEmpty()) return false;
            FTCHARToUTF8 Name(*MasterName); TArray<uint8> Bytes; Bytes.Append(reinterpret_cast<const uint8*>(Name.Get()),Name.Length()); Bytes.Add(0); Bytes.AddZeroed(4);
            Client->SendRawPacket(0x006E,Bytes); return true;
        }
        if (Action == TEXT("group_accept") || Action == TEXT("group_decline"))
        {
            if (MasterName.IsEmpty() || H.PendingGroupInviter != MasterName) return false;
            if (Action == TEXT("group_decline")) Client->SendRawPacket(WowOpcode::CMSG_GROUP_DECLINE);
            else Client->SendRawPacket(WowOpcode::CMSG_GROUP_ACCEPT, {0, 0, 0, 0});
            H.PendingGroupInviter.Empty();
            return true;
        }
        if(!G.FindMember(MasterGuid)) return false;
        if(Action==TEXT("group_promote"))
        {
            if(G.LeaderGuid!=CharacterGuid) return false;
            TArray<uint8> Bytes; Bytes.Append(reinterpret_cast<const uint8*>(&MasterGuid),8); Client->SendRawPacket(0x0078,Bytes); return true;
        }
        if (Action == TEXT("group_uninvite_primary"))
        {
            if (MasterName.IsEmpty() || G.LeaderGuid != CharacterGuid || G.MemberCount != 3) return false;
            TArray<uint8> Bytes;
            Bytes.Append(reinterpret_cast<const uint8*>(&MasterGuid), sizeof(MasterGuid));
            Bytes.Add(0);
            Client->SendRawPacket(0x0076, Bytes);
            return true;
        }
        if(Action==TEXT("group_ready")) {if(!H.ReadyCheck.bActive) return false; Client->SendReadyCheckConfirm(true); return true;}
        if(Action==TEXT("group_leave")) {Client->SendRawPacket(0x007B,{}); return true;}
        if(Action==TEXT("group_walk"))
        {
            if(Slot==0 || FMath::Abs(Slot)>150 || H.CurrentMapId!=0) return false;
            if(WalkComplete && WalkRequest==Slot) {WalkComplete=false; return true;}
            if(!Walking)
            {
                const auto* Player=H.EntityManager.GetLocalPlayer(); if(!Player) return false;
                WalkOrigin=Player->Movement.Position; WalkRequest=Slot; WalkAt=FPlatformTime::Seconds(); WalkDistance=0; Walking=true;
                Client->SendMovement(WowOpcode::MSG_MOVE_START_FORWARD,WalkOrigin,Slot>=0?0:PI,1);
            }
            return false;
        }
        return false;
    }
    if (Action == TEXT("join_test_channel") || Action == TEXT("leave_test_channel"))
    {
        if (Slot != 0 || Value != 0 || !CharacterGuid || CharacterGuid == MasterGuid) return false;
        const FString Channel = FString::Printf(TEXT("QaRoster%llu"), CharacterGuid);
        const auto* Joined = Client->PacketHandler.FindChannel(Channel);
        if (Action == TEXT("join_test_channel"))
        {
            if (Joined) return !Joined->Leaving;
            Client->JoinChannel(Channel, TEXT("OwnedRosterProbe"));
            return false;
        }
        if (!Joined) return true;
        Client->LeaveChannel(Channel);
        return false;
    }
#if !UE_BUILD_SHIPPING
    if (Action.StartsWith(TEXT("trade_ignore_")))
    {
        auto& Packets = Client->PacketHandler;
        const auto& Trade = Packets.CurrentTrade;
        const FString MasterName = Packets.PlayerNameCache.FindRef(MasterGuid);
        const auto* Master = Packets.EntityManager.Find(MasterGuid);
        if (Slot != 0 || !Master || !Master->IsPlayer() || MasterGuid == CharacterGuid ||
            !WowQaPlayerFixtures::IsQaCharacterName(MasterName)) return false;

        if (Action == TEXT("trade_ignore_watch"))
        {
            if (Value || bWatchTradeIgnores || !Packets.IgnoreList.IsEmpty() || Trade.TraderGuid || Trade.bTradeOpen)
                return false;
            bWatchTradeIgnores = true;
            return true;
        }
        if (!bWatchTradeIgnores) return false;
        if (Action == TEXT("trade_ignore_wait_cleared"))
        {
            if (Value || Trade.TraderGuid || Trade.bTradeOpen ||
                !Packets.IgnoreList.ContainsByPredicate([this](const FWowFriendInfo& Row)
                    { return Row.Guid == MasterGuid; })) return false;
            UE_LOG(LogTemp, Log, TEXT("QA_TRADE_IGNORE_PEER cleared %llu %llu 0"), CharacterGuid, MasterGuid);
            return true;
        }
        if (Action == TEXT("trade_ignore_wait_status"))
        {
            const bool bOpen = Value == WowTradeStatus::OPEN_WINDOW;
            if ((!bOpen && Value != WowTradeStatus::BUSY && Value != WowTradeStatus::IGNORE_YOU &&
                Value != WowTradeStatus::TRADE_CANCELED) ||
                Trade.Status != Value || Trade.bTradeOpen != bOpen ||
                Trade.TraderGuid != (bOpen ? MasterGuid : 0)) return false;
            UE_LOG(LogTemp, Log, TEXT("QA_TRADE_IGNORE_PEER status %llu %llu %u"),
                CharacterGuid, MasterGuid, Trade.Status);
            return true;
        }
        if (Value || Trade.TraderGuid || Trade.bTradeOpen) return false;
        const bool bIgnore = Action == TEXT("trade_ignore_add");
        if (!bIgnore && Action != TEXT("trade_ignore_remove")) return false;
        const bool bIgnored = Packets.IgnoreList.ContainsByPredicate([this](const FWowFriendInfo& Row)
        {
            return Row.Guid == MasterGuid;
        });
        if (PendingIgnoreRevision.IsSet())
        {
            if (bIgnore != bPendingIgnoreState || Packets.IgnoreRevision == PendingIgnoreRevision.GetValue() ||
                bIgnored != bIgnore || Packets.IgnoreList.Num() != (bIgnore ? 1 : 0)) return false;
            PendingIgnoreRevision.Reset();
            UE_LOG(LogTemp, Log, TEXT("QA_TRADE_IGNORE_PEER social %llu %llu %d"),
                CharacterGuid, MasterGuid, int32(bIgnore));
            return true;
        }
        if (bIgnored == bIgnore || Packets.IgnoreList.Num() != (bIgnored ? 1 : 0)) return false;

        PendingIgnoreRevision = Packets.IgnoreRevision;
        bPendingIgnoreState = bIgnore;
        TArray<uint8> Data;
        if (bIgnore)
        {
            const FTCHARToUTF8 Name(*MasterName);
            Data.Append(reinterpret_cast<const uint8*>(Name.Get()), Name.Length());
            Data.Add(0);
        }
        else
            Data.Append(reinterpret_cast<const uint8*>(&MasterGuid), sizeof(MasterGuid));
        Client->SendRawPacket(bIgnore ? WowOpcode::CMSG_ADD_IGNORE : WowOpcode::CMSG_DEL_IGNORE, Data);
        return false;
    }
#endif
    auto& T=Client->PacketHandler.CurrentTrade;
    if(T.TraderGuid && T.TraderGuid!=MasterGuid) return false;
    if(Action==TEXT("initiate")) {Client->SendInitiateTrade(int64(MasterGuid)); return true;}
    if(Action==TEXT("cancel")) {Client->SendCancelTrade(); return true;}
    if(Action==TEXT("unaccept")) {Client->SendUnacceptTrade(); return true;}
    if(Action==TEXT("money") && Value<=100) {Client->SendSetTradeGold(int32(Value)); return true;}
    if(Action==TEXT("accept"))
    {
        // A typo in a probe must never complete a trade of the user's real items.
        if(T.PendingKind || !T.bTradeOpen || T.PlayerSpell || T.TargetSpell || T.PlayerMoney>100 || T.TargetMoney>100) return false;
        for(const auto& Item:T.TargetItems) if(Item.Slot<6 && Item.ItemId && Item.ItemId!=17184) return false;
        Client->SendAcceptTrade(); return true;
    }
    if(Action==TEXT("clear") && Slot>=1 && Slot<=7) return Client->ClickTradeItem(Slot-1,true);
    if(Action==TEXT("item") && Value==17184 && Slot>=1 && Slot<=6)
    {
        for(const auto* Item:Client->PacketHandler.EntityManager.GetInventoryItems()) if(Item->Entry==Value)
        {
            uint8 Bag=0,Position=0; if(!Client->FindCarriedItemPosition(Item->Guid,Bag,Position)) continue;
            Client->RequestItemTemplate(Item->Entry); if(!Client->PacketHandler.ItemTemplates.Contains(Item->Entry)) return false;
            Client->PickupBagItemCursor(Bag,Position,Item->Entry); return Client->ClickTradeItem(Slot-1);
        }
    }
    return false;
}
