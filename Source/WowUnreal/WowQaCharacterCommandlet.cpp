#include "WowQaCharacterCommandlet.h"
#include "WowQaPlayerFixtures.h"
#include "WowConnectionManager.h"
#include "Async/TaskGraphInterfaces.h"
#include "Containers/Ticker.h"
#include "Dom/JsonObject.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "UObject/StrongObjectPtr.h"

DEFINE_LOG_CATEGORY_STATIC(LogWowQaCharacter,Log,All);

int32 UWowQaCharacterCommandlet::Main(const FString& Params)
{
    FString Path,Mode,Text,Account,Password,Name,Token;
    TSharedPtr<FJsonObject> Config;
    if(!FParse::Value(*Params,TEXT("fixture="),Path) || !FParse::Value(*Params,TEXT("mode="),Mode)
        || FPaths::GetCleanFilename(Path)!=TEXT("wowunreal-ui-primary-fixture.json") || (Mode!=TEXT("prepare") && Mode!=TEXT("delete") && Mode!=TEXT("disband") && Mode!=TEXT("disband_arena") && Mode!=TEXT("cancel_auctions"))
        || !FFileHelper::LoadFileToString(Text,*Path) || Text.Len()>16384
        || !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text),Config) || !Config) return 1;
    if(!Config->TryGetStringField(TEXT("account"),Account) || !Config->TryGetStringField(TEXT("password"),Password)
        || !Config->TryGetStringField(TEXT("character"),Name) || !Config->TryGetStringField(TEXT("token"),Token)
        || Account.Len()!=14 || !Account.StartsWith(TEXT("QA_UI_")) || Password.IsEmpty() || Password.Len()>64
        || !Name.StartsWith(TEXT("Uiq")) || Name.Len()<8 || Name.Len()>12 || Token.Len()!=32) return 1;
    for(int32 I=6;I<Account.Len();++I) if(!FChar::IsHexDigit(Account[I])) return 1;
    for(TCHAR C:Name) if(!FChar::IsAlpha(C) || C>127) return 1;
    for(TCHAR C:Token) if(!FChar::IsHexDigit(C)) return 1;
    double ExpectedNumber=0; Config->TryGetNumberField(TEXT("guid"),ExpectedNumber);
    if(ExpectedNumber<0 || ExpectedNumber>MAX_uint32 || FMath::FloorToDouble(ExpectedNumber)!=ExpectedNumber) return 1;
    const uint64 Expected=uint64(ExpectedNumber); if(Mode!=TEXT("prepare") && !Expected) return 1;
    bool bGuildFounders = false, bPreserveGuildFounder = false, bArenaFounders = false, bPreserveArenaFounder = false;
    if ((Config->HasField(TEXT("qaGuildFounders")) && !Config->TryGetBoolField(TEXT("qaGuildFounders"), bGuildFounders)) ||
        (Config->HasField(TEXT("qaArenaFounders")) && !Config->TryGetBoolField(TEXT("qaArenaFounders"), bArenaFounders)) ||
        (Config->HasField(TEXT("qaPreserveGuildFounder")) &&
            !Config->TryGetBoolField(TEXT("qaPreserveGuildFounder"), bPreserveGuildFounder)) ||
        (Config->HasField(TEXT("qaPreserveArenaFounder")) &&
            !Config->TryGetBoolField(TEXT("qaPreserveArenaFounder"), bPreserveArenaFounder))) return 1;
    const int32 FounderFlags = int32(bGuildFounders) + int32(bPreserveGuildFounder) +
        int32(bArenaFounders) + int32(bPreserveArenaFounder);
    if (FounderFlags > 1) return 1;
#if UE_BUILD_SHIPPING
    if (FounderFlags) return 1;
#endif
    if (FounderFlags && Mode != TEXT("prepare") && Mode != TEXT("delete") &&
        !(bGuildFounders && Mode == TEXT("disband")) && !(bArenaFounders && Mode == TEXT("disband_arena"))) return 1;
    uint32 ArenaFounderSize = 0;
    if (bArenaFounders && !WowQaPlayerFixtures::ReadArenaFounderTeamSize(*Config, ArenaFounderSize)) return 1;
    const bool bCheckArenaBeforeDelete = Mode == TEXT("delete") && (bArenaFounders || bPreserveArenaFounder);
    double ClassNumber=8,RaceNumber=1,GenderNumber=0;
    Config->TryGetNumberField(TEXT("class"),ClassNumber);Config->TryGetNumberField(TEXT("race"),RaceNumber);Config->TryGetNumberField(TEXT("gender"),GenderNumber);
    const TSet<double> Classes={1,2,3,4,5,6,7,8,9,11},Races={1,2,3,4,5,6,7,8,10,11};
    if(!Classes.Contains(ClassNumber) || !Races.Contains(RaceNumber) || (GenderNumber!=0 && GenderNumber!=1)) return 1;
    // Keep the non-human pairs in sync with the disposable character driver.
    // Deletion also accepts a UI-created participant, requiring an exact
    // race/class/gender match in addition to the registration/name/GUID guards.
    const bool HumanFixture = RaceNumber == 1 && (ClassNumber == 1 || ClassNumber == 2 || ClassNumber == 4 || ClassNumber == 5 || ClassNumber == 6 || ClassNumber == 8 || ClassNumber == 9);
    const bool ShamanFixture = RaceNumber == 11 && ClassNumber == 7;
    const bool UndeadFixture = RaceNumber == 5 && ClassNumber == 1;
    const bool HunterFixture = RaceNumber == 3 && ClassNumber == 3;
    if (Mode != TEXT("delete") && (GenderNumber != 0 || !(HumanFixture || ShamanFixture || UndeadFixture || HunterFixture))) return 1;
    FString GuildName; double GuildNumber=0; TSet<uint64> Owned;
    TArray<uint64> ExpectedFounderMembers;
    const bool ArenaDisband=Mode==TEXT("disband_arena");
    const bool CancelAuctions = Mode == TEXT("cancel_auctions");
    TSet<uint32> AuctionIds;
    if (CancelAuctions)
    {
        const TArray<TSharedPtr<FJsonValue>>* Ids = nullptr;
        if (!Config->TryGetArrayField(TEXT("qaAuctionCleanupIds"), Ids) || Ids->Num() > 160) return 1;
        for (const auto& Entry : *Ids)
        {
            double Id = 0;
            if (!Entry->TryGetNumber(Id) || Id < 1 || Id > MAX_uint32 || FMath::FloorToDouble(Id) != Id) return 1;
            AuctionIds.Add(uint32(Id));
        }
    }
    if(Mode==TEXT("disband") || ArenaDisband)
    {
        if(!Config->TryGetStringField(ArenaDisband?TEXT("qaArenaName"):TEXT("qaGuildName"),GuildName) || !Config->TryGetNumberField(ArenaDisband?TEXT("qaArenaId"):TEXT("qaGuildId"),GuildNumber)
            || !GuildName.StartsWith(ArenaDisband?TEXT("QA Arena "):TEXT("QA UI ")) || GuildName.Len()!=(ArenaDisband?17:14) || GuildNumber<1 || GuildNumber>MAX_uint32 || FMath::FloorToDouble(GuildNumber)!=GuildNumber) return 1;
        Owned.Add(Expected);
        if (bGuildFounders || bArenaFounders)
        {
            using namespace WowQaPlayerFixtures;
            TArray<uint64> Founders;
            const int32 Signers = bArenaFounders ? int32(ArenaFounderSize) - 1 : GuildSignerCount;
            constexpr int32 MinimumMembers = 1; // Interrupted registration may leave only the owner.
            if ((bArenaFounders ? !IsArenaFixtureName(GuildName) : !IsGuildFixtureName(GuildName)) ||
                !ReadPlayerGuids(*Config, bArenaFounders ? TEXT("qaArenaFounderGuids") : TEXT("qaGuildFounderGuids"),
                    Signers, Signers, Founders) || Founders.Contains(Expected) ||
                !ReadPlayerGuids(*Config, bArenaFounders ? TEXT("qaArenaMemberGuids") : TEXT("qaGuildMemberGuids"),
                    MinimumMembers, Signers + 1, ExpectedFounderMembers) ||
                !ExpectedFounderMembers.Contains(Expected)) return 1;
            for (const uint64 Founder : Founders) Owned.Add(Founder);
            for (const uint64 Member : ExpectedFounderMembers) if (!Owned.Contains(Member)) return 1;
        }
        else
        {
            const TSharedPtr<FJsonObject>* Secondary = nullptr;
            if (Config->TryGetObjectField(TEXT("secondary"), Secondary))
            {
                double Peer = 0;
                (*Secondary)->TryGetNumberField(TEXT("guid"), Peer);
                if (Peer >= 1 && Peer <= MAX_uint32) Owned.Add(uint64(Peer));
            }
        }
    }

    TStrongObjectPtr<UWowConnectionManager> Client(NewObject<UWowConnectionManager>());
    Client->Login(Account,Password,TEXT("127.0.0.1"),3724);
    const double End=FPlatformTime::Seconds()+90;
    bool Creating=false,Deleting=false,Entering=false,Queried=false,Disbanding=false,LoggingOut=false; uint64 Guid=0; FString Result;
    uint32 AuctionError = 0;
    if (CancelAuctions) Client->PacketHandler.OnAuctionResult.AddLambda([&](EWowAuctionAction Action, uint32 Error)
    {
        if (Action == EWowAuctionAction::Cancel) AuctionError = Error;
    });
    while(FPlatformTime::Seconds()<End)
    {
        FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread);
        FTSTicker::GetCoreTicker().Tick(.01f);
        const auto State=Client->GetState();
        if(State==EWowSessionState::Error || State==EWowSessionState::Disconnected) break;
        if(State==EWowSessionState::AuthHaveRealmList)
        {
            const auto Realms=Client->GetCachedRealms();
            if(Realms.Num()!=1 || Realms[0].Address!=TEXT("127.0.0.1") || Realms[0].Port!=8085) break;
            Client->SelectRealm(0);
        }
        else if(State==EWowSessionState::WorldAuthenticated) Client->RequestCharacterList();
        else if(State==EWowSessionState::WorldHaveCharList)
        {
            const auto Characters=Client->GetCachedCharacters();
            if(Characters.Num()>1 || (Characters.Num()==1 && Characters[0].Name!=Name)) break;
            if(Characters.Num()==1)
            {
                Guid=uint64(Characters[0].Guid); if(Expected && Guid!=Expected) break;
                if(Characters[0].Class!=uint8(ClassNumber) || Characters[0].Race!=uint8(RaceNumber) || Characters[0].Gender!=uint8(GenderNumber)) break;
                if(Mode==TEXT("prepare")) {Result=TEXT("prepared"); break;}
                if (CancelAuctions && LoggingOut) {Result=TEXT("auctions_cancelled"); break;}
                if(Mode==TEXT("disband") || ArenaDisband || CancelAuctions) {if(!Entering) {Entering=true; Client->EnterWorld(int64(Guid));}}
                else if (!Deleting)
                {
                    if (FounderFlags && Characters[0].GuildId) break;
                    if (bCheckArenaBeforeDelete && !LoggingOut)
                    {
                        if (!Entering) { Entering = true; Client->EnterWorld(int64(Guid)); }
                    }
                    else
                    {
                        Deleting = true;
                        Client->DeleteCharacter(int64(Guid));
                    }
                }
            }
            else if(Mode==TEXT("delete")) {Result=TEXT("deleted"); break;}
            else if(Mode==TEXT("prepare") && !Creating) {Creating=true; Client->CreateCharacter(Name,uint8(RaceNumber),uint8(ClassNumber),uint8(GenderNumber));}
        }
        else if (State == EWowSessionState::WorldInGame && CancelAuctions && !LoggingOut)
        {
            auto& H = Client->PacketHandler;
            const auto* Player = H.EntityManager.GetLocalPlayer();
            if (AuctionError) break;
            if (Player && Player->Guid == Expected)
            {
                if (!H.Auction.Guid && !H.Auction.RequestedGuid)
                {
                    for (const auto& Pair : H.EntityManager.GetAll())
                    {
                        constexpr uint32 AuctioneerJaxon = 15659;
                        const auto* Npc = Pair.Value.Get();
                        if (!Npc || !Npc->IsUnit() || Npc->Entry != AuctioneerJaxon ||
                            !(Npc->GetField(UnitField::NPC_FLAGS) & WowNpcFlags::AUCTIONEER) ||
                            FVector::DistSquared(Npc->Movement.Position, Player->Movement.Position) > 25) continue;
                        H.RequestAuctionHouse(Npc->Guid);
                        break;
                    }
                }
                if (H.Auction.Guid)
                {
                    constexpr auto Owner = EWowAuctionList::Owner;
                    auto& List = H.Auction.List(Owner);
                    if (!Queried) {Queried = true; H.QueryAuctions(Owner, {});}
                    H.TickAuctionHouse();
                    if (List.NextQuery && !List.ReplyDeadline && !List.bRefresh && !H.Auction.PendingAction)
                    {
                        const auto* Active = List.Rows.FindByPredicate([](const auto& Row) { return !Row.bSold; });
                        if (Active)
                        {
                            if (Active->Owner != Expected || Active->Bidder || !AuctionIds.Contains(Active->Id)) break;
                            H.CancelAuction(Active->Id);
                        }
                        else { LoggingOut = true; Client->RequestLogout(); }
                    }
                }
            }
        }
        else if (State == EWowSessionState::WorldInGame && bCheckArenaBeforeDelete && !LoggingOut)
        {
            using namespace WowQaPlayerFixtures;
            const auto* Player = Client->PacketHandler.EntityManager.GetLocalPlayer();
            if (Player)
            {
                if (Player->Guid != Expected || Player->GetField(PlayerField::GUILD_ID)) break;
                bool bHasArenaTeam = false;
                for (int32 Slot = 0; Slot < ArenaTeamSlotCount; ++Slot)
                    bHasArenaTeam |= Player->GetField(UnitField::END + ArenaTeamFieldOffset(Slot)) != 0;
                if (bHasArenaTeam) break;
                LoggingOut = true;
                Client->RequestLogout();
            }
        }
        else if(State==EWowSessionState::WorldInGame && ArenaDisband)
        {
            auto& H=Client->PacketHandler; const auto* P=H.EntityManager.GetLocalPlayer();
            if(P)
            {
                using namespace WowQaPlayerFixtures;
                const uint32 Id = uint32(GuildNumber);
                int32 Slot = INDEX_NONE;
                for (int32 I = 0; I < ArenaTeamSlotCount; ++I)
                    if (P->GetField(UnitField::END + ArenaTeamFieldOffset(I)) == Id) Slot = I;
                if (bArenaFounders)
                {
                    const int32 ExpectedSlot = ArenaFounderSlot(ArenaFounderSize);
                    const int32 TeamField = UnitField::END + ArenaTeamFieldOffset(ExpectedSlot);
                    if (P->Guid != Expected || (Slot != INDEX_NONE && Slot != ExpectedSlot)) break;
                    if (Disbanding && Slot == INDEX_NONE && !P->GetField(TeamField))
                    {
                        UE_LOG(LogWowQaCharacter, Display, TEXT("QA_ARENA_FOUNDERS_DISBAND cleared %u %llu"), Id, Expected);
                        Result = TEXT("arena_disbanded");
                        break;
                    }
                    if (Slot != ExpectedSlot || P->GetField(TeamField + 1) != ArenaFounderSize) break;
                }
                if (Slot == INDEX_NONE)
                {
                    if (Disbanding) Result = TEXT("arena_disbanded");
                    if (Disbanding || Queried) break;
                }
                else
                {
                    if (P->GetField(UnitField::END + ArenaTeamFieldOffset(Slot) + 2) != 0) break;
                    if (!Queried)
                    {
                        Queried = true;
                        TArray<uint8> Body;
                        Body.Append(reinterpret_cast<const uint8*>(&Id), 4);
                        Client->SendRawPacket(0x34B, Body);
                        Client->SendRawPacket(0x34D, Body);
                    }
                    const auto* Identity = H.ArenaIdentities.Find(Id);
                    const auto* Team = H.Pvp.ArenaTeams.Find(Id);
                    if (Identity && Team && !Team->Members.IsEmpty() && !Disbanding)
                    {
                        bool bSafe = Identity->Name == GuildName;
                        for (const auto& Member : Team->Members) bSafe &= Owned.Contains(Member.Guid);
                        if (bArenaFounders)
                        {
                            bSafe &= Identity->Size == ArenaFounderSize && Team->Size == ArenaFounderSize &&
                                Team->Members.Num() == ExpectedFounderMembers.Num();
                            for (const auto& Member : Team->Members)
                            {
                                const bool bCaptain = Member.Guid == Expected;
                                bSafe &= ExpectedFounderMembers.Contains(Member.Guid) && IsQaCharacterName(Member.Name) &&
                                    ((Member.Rank == 0) == bCaptain) && Member.Online == bCaptain;
                            }
                        }
                        if (!bSafe) break;
                        if (bArenaFounders)
                        {
                            UE_LOG(LogWowQaCharacter, Display, TEXT("QA_ARENA_FOUNDERS_DISBAND verified %u %llu %d"),
                                Id, Expected, Team->Members.Num());
                        }
                        Disbanding = true;
                        TArray<uint8> Body;
                        Body.Append(reinterpret_cast<const uint8*>(&Id), 4);
                        Client->SendRawPacket(0x355, Body);
                    }
                }
            }
        }
        else if(State==EWowSessionState::WorldInGame && Mode==TEXT("disband"))
        {
            auto& H=Client->PacketHandler; const auto* P=H.EntityManager.GetLocalPlayer();
            if(P)
            {
                const uint32 Guild=P->GetField(PlayerField::GUILD_ID);
                if (!Guild && Disbanding)
                {
                    if (bGuildFounders)
                    {
                        UE_LOG(LogWowQaCharacter, Display, TEXT("QA_GUILD_FOUNDERS_DISBAND cleared %u %llu"),
                            uint32(GuildNumber), Expected);
                    }
                    Result=TEXT("disbanded");
                    break;
                }
                if (P->Guid != Expected || Guild != uint32(GuildNumber) || P->GetField(PlayerField::GUILD_RANK) != 0) break;
                if(!Queried) {Queried=true; TArray<uint8> B; B.Append(reinterpret_cast<const uint8*>(&Guild),4); Client->SendRawPacket(0x54,B); Client->SendRawPacket(0x89,{});}
                const auto* G=H.Guilds.Find(Guild);
                if(G && !H.GuildRoster.IsEmpty() && !Disbanding)
                {
                    bool Safe=G->Name==GuildName; for(const auto& Member:H.GuildRoster) Safe&=Owned.Contains(Member.Guid);
                    if (bGuildFounders)
                    {
                        Safe &= H.GuildRoster.Num() == ExpectedFounderMembers.Num();
                        for (const auto& Member : H.GuildRoster)
                        {
                            Safe &= ExpectedFounderMembers.Contains(Member.Guid) &&
                                WowQaPlayerFixtures::IsQaCharacterName(Member.Name) &&
                                ((Member.RankId == 0) == (Member.Guid == Expected));
                        }
                    }
                    if (!Safe) break;
                    if (bGuildFounders)
                    {
                        UE_LOG(LogWowQaCharacter, Display, TEXT("QA_GUILD_FOUNDERS_DISBAND verified %u %llu %d"),
                            uint32(GuildNumber), Expected, H.GuildRoster.Num());
                    }
                    Disbanding = true;
                    Client->SendRawPacket(0x8F, {});
                }
            }
        }
        FPlatformProcess::Sleep(.01f);
    }
    Client->Disconnect();
    if(Result.IsEmpty()) {UE_LOG(LogWowQaCharacter,Error,TEXT("Owned QA character operation failed or timed out")); return 2;}
    const auto Status=MakeShared<FJsonObject>(); Status->SetStringField(TEXT("token"),Token);
    Status->SetStringField(TEXT("state"),Result); Status->SetNumberField(TEXT("guid"),double(Guid));
    FString Output; FJsonSerializer::Serialize(Status,TJsonWriterFactory<>::Create(&Output));
    if(!FFileHelper::SaveStringToFile(Output,*(Path+TEXT(".status.json")))) return 3;
    UE_LOG(LogWowQaCharacter,Display,TEXT("Owned QA character %s"),*Result); return 0;
}
