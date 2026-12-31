#include "WowPacketHandler.h"
#include "WowQuestItemProgress.h"
#include "WowUpdateFields.h"
#include "HAL/PlatformTime.h"

DEFINE_LOG_CATEGORY_STATIC(LogWowInteraction, Log, All);

namespace
{
bool ReadQuests(FPacketReader& R, uint32 Count, TArray<FWowGossipQuest>& Quests)
{
    if (Count > 64) return false;
    for (uint32 I=0; I<Count; ++I)
    {
        if (!R.CanRead(18)) return false;
        FWowGossipQuest Q;
        Q.Id=R.ReadU32(); Q.Icon=R.ReadU32(); Q.Level=static_cast<int32>(R.ReadU32());
        Q.Flags=R.ReadU32(); Q.bRepeatable=R.ReadU8()!=0; Q.Title=R.ReadCString();
        Quests.Add(MoveTemp(Q));
    }
    return true;
}
bool ReadRewards(FPacketReader& R, FWowQuestDetails& Quest, bool bOffer)
{
    for (auto* Items : {&Quest.ChoiceRewards, &Quest.RewardItems})
    {
        if (!R.CanRead(4)) return false;
        const uint32 Count=R.ReadU32();
        const uint32 MaxCount=Items==&Quest.ChoiceRewards ? 6 : 4;
        if (Count>MaxCount || !R.CanRead(Count*12)) return false;
        for (uint32 I=0; I<Count; ++I)
        {
            FWowQuestRewardItem Item;
            Item.ItemId=R.ReadU32(); Item.Count=R.ReadU32(); Item.DisplayId=R.ReadU32(); Items->Add(Item);
        }
    }
    if (!R.CanRead(bOffer ? 104 : 100)) return false;
    const int32 Money = static_cast<int32>(R.ReadU32());
    if (Money < 0)
        Quest.RequiredMoney = static_cast<uint32>(-static_cast<int64>(Money));
    else
        Quest.RewardMoney = static_cast<uint32>(Money);
    Quest.RewardXP = R.ReadU32();
    Quest.HonorTenths=R.ReadU32(); Quest.HonorMultiplier=R.ReadFloat();
    if (bOffer) R.ReadU32(); // additional offer field in build 12340
    Quest.DisplaySpell=R.ReadU32(); Quest.CastSpell=int32(R.ReadU32()); Quest.TitleId=R.ReadU32();
    Quest.Talents=R.ReadU32(); Quest.ArenaPoints=R.ReadU32(); Quest.FactionMask=R.ReadU32();
    for (auto& Id:Quest.RewardFactions) Id=R.ReadU32();
    for (auto& Value:Quest.RewardFactionValues) Value=int32(R.ReadU32());
    for (auto& Value:Quest.RewardFactionOverrides) Value=int32(R.ReadU32());
    return FMath::IsFinite(Quest.HonorMultiplier);
}
}

void FWowPacketHandler::ExpectInitialGossipMenu(uint64 Guid, bool bSelected)
{
    CancelExpectedGossipMenu();
    if (!Guid) return;

    // 017D has no request id. Overlapping hellos to the same NPC cannot safely
    // authorize either response. Keep track even if the player closed the UI.
    const double Now = FPlatformTime::Seconds();
    for (auto It = PendingGossipHellos.CreateIterator(); It; ++It)
        if (It.Value().Deadline <= Now) It.RemoveCurrent();
    auto& Pending = PendingGossipHellos.FindOrAdd(Guid);
    Pending.Deadline = Now + 5.0;
    ++Pending.Count;
    if (bSelected && Pending.Count == 1) InitialGossipGuid = Guid;
}

void FWowPacketHandler::CancelExpectedGossipMenu()
{
    InitialGossipGuid = 0;
    GossipMenu.AutoSelectDeadline = 0.0;
}

double FWowPacketHandler::ConsumeGossipHello(uint64 Guid)
{
    double Deadline = 0.0;
    if (auto* Pending = PendingGossipHellos.Find(Guid))
    {
        if (Guid == InitialGossipGuid && Pending->Count == 1) Deadline = Pending->Deadline;
        if (--Pending->Count == 0) PendingGossipHellos.Remove(Guid);
    }
    // An older reply for another speaker cannot consume the player's newer click.
    if (Guid == InitialGossipGuid) InitialGossipGuid = 0;
    GossipMenu.AutoSelectDeadline = 0.0;
    return Deadline;
}

TOptional<bool> FWowPacketHandler::GetForceGossip(uint64 Guid) const
{
    const auto* Unit = EntityManager.Find(Guid);
    if (!Unit || !Unit->IsUnit() || Unit->IsPlayer()) return {};
    const auto* Creature = CreatureQueryDetails.Find(Unit->Entry);
    if (!Creature) return {};

    constexpr uint32 ForceGossipFlag = 0x08000000;
    return TOptional<bool>((Creature->TypeFlags & ForceGossipFlag) != 0);
}

TOptional<uint32> FWowPacketHandler::GetAutomaticGossipOption(uint64 Revision, uint64 SelectedGuid, double NowSeconds) const
{
    const auto& Menu = GossipMenu;
    if (!Menu.CanSelectRow(Revision, NowSeconds) || Menu.Guid != SelectedGuid || Menu.bQuestList ||
        Menu.AutoSelectDeadline <= NowSeconds || !Menu.Quests.IsEmpty() || Menu.Options.Num() != 1 ||
        !Menu.TextId || Menu.Greeting.IsEmpty() || GetForceGossip(Menu.Guid).Get(true))
        return {};

    const auto& Option = Menu.Options[0];
    // Build 12340 treats icons 1-10 as services. Other icons are conversation or reserved.
    if (Option.Icon < 1 || Option.Icon > 10 || Option.bCoded || Option.RequiresConfirmation()) return {};
    return TOptional<uint32>(Option.Id);
}

void FWowPacketHandler::HandleGossipMessage(FPacketReader& R)
{
    if (!R.CanRead(20)) return;
    FWowGossipMenu Menu;
    Menu.Guid=R.ReadU64(); Menu.MenuId=R.ReadU32(); Menu.TextId=R.ReadU32();
    const uint32 Count=R.ReadU32();
    if (Count>64) return;
    for (uint32 I=0; I<Count; ++I)
    {
        if (!R.CanRead(12)) return;
        FWowGossipOption Option;
        Option.Id=R.ReadU32(); Option.Icon=R.ReadU8(); Option.bCoded=R.ReadU8()!=0; Option.Money=R.ReadU32();
        Option.Text=R.ReadCString(); Option.Confirmation=R.ReadCString(); Menu.Options.Add(MoveTemp(Option));
    }
    if (!R.CanRead(4) || !ReadQuests(R,R.ReadU32(),Menu.Quests)) return;
    // A cold creature template leaves this opening manual, even if its flags arrive later.
    const double Deadline = ConsumeGossipHello(Menu.Guid);
    if (!R.Remaining() && Deadline > 0.0 && !GetForceGossip(Menu.Guid).Get(true))
        Menu.AutoSelectDeadline = Deadline;
    PendingBinderGuid=0;
    bShowBinderConfirmation=false;
    ClosePetitionRegistrar();
    Menu.Revision = ++GossipMenuRevision;
    GossipMenu=MoveTemp(Menu);
    if (const auto* Cached = NpcTextCache.Find(GossipMenu.TextId))
    {
        SelectGossipGreeting(*Cached);
    }
    else if (GossipMenu.TextId && GossipMenu.Guid)
    {
        TArray<uint8> Query;
        Query.Append(reinterpret_cast<const uint8*>(&GossipMenu.TextId), sizeof(GossipMenu.TextId));
        Query.Append(reinterpret_cast<const uint8*>(&GossipMenu.Guid), sizeof(GossipMenu.Guid));
        OnSendPacket.ExecuteIfBound(WowOpcode::CMSG_NPC_TEXT_QUERY, Query);
    }
    UE_LOG(LogWowInteraction,Log,TEXT("Gossip: guid=%llu menu=%u options=%d quests=%d"),GossipMenu.Guid,GossipMenu.MenuId,GossipMenu.Options.Num(),GossipMenu.Quests.Num());
    OnGossipMessage.Broadcast(GossipMenu.Guid,GossipMenu.TextId,GossipMenu.MenuId);
    OnGossipMenu.Broadcast(GossipMenu);
}

const FWowGossipQuest* FWowPacketHandler::ClaimGossipQuestSelection(uint64 Revision, uint32 QuestId, double NowSeconds)
{
    if (!QuestId || !OnSendPacket.IsBound() || !GossipMenu.CanSelectRow(Revision, NowSeconds)) return nullptr;
    const auto* Quest = GossipMenu.Quests.FindByPredicate([QuestId](const FWowGossipQuest& Row) { return Row.Id == QuestId; });
    if (Quest)
    {
        // A questgiver can reject a request without returning a replacement menu.
        constexpr double QuestSelectionRetryDelay = 2.0;
        GossipMenu.PendingQuestId = QuestId;
        GossipMenu.QuestSelectionDeadline = NowSeconds + QuestSelectionRetryDelay;
    }
    return Quest;
}

EWowGossipSelectionResult FWowPacketHandler::SubmitGossipOption(uint64 Revision, uint32 OptionId, bool bConfirmed)
{
    using EResult = EWowGossipSelectionResult;
    if (!OnSendPacket.IsBound() || !GossipMenu.CanSelectRow(Revision, FPlatformTime::Seconds()))
        return EResult::Rejected;

    const auto* Option = GossipMenu.Options.FindByPredicate([OptionId](const FWowGossipOption& Row) { return Row.Id == OptionId; });
    if (!Option || Option->bCoded || Option->RequiresConfirmation() != bConfirmed) return EResult::Rejected;
    const auto* Player = EntityManager.GetLocalPlayer();
    if (Option->Money && (!Player || Player->GetCoinage() < Option->Money)) return EResult::NotEnoughMoney;

    TArray<uint8> Request;
    Request.Reserve(16);
    Request.Append(reinterpret_cast<const uint8*>(&GossipMenu.Guid), sizeof(GossipMenu.Guid));
    Request.Append(reinterpret_cast<const uint8*>(&GossipMenu.MenuId), sizeof(GossipMenu.MenuId));
    Request.Append(reinterpret_cast<const uint8*>(&OptionId), sizeof(OptionId));
    // Build 12340 consumes the choices after 017C. A paid service may not
    // return a fresh menu, so this revision must never submit another choice.
    GossipMenu.bSelectionSubmitted = true;
    CancelExpectedGossipMenu();
    GossipMenu.ClearQuestSelection();
    ExpectPetitionRegistrarFromGossip(GossipMenu.Guid);
    GossipMenu.Options.Reset();
    GossipMenu.Quests.Reset();
    OnSendPacket.Execute(WowOpcode::CMSG_GOSSIP_SELECT_OPTION, Request);
    return EResult::Sent;
}

void FWowPacketHandler::ResetGossipState()
{
    ResetHunterServices();
    TaxiNodeKnown.Reset();
    PendingTaxiNodeStatus.Reset();
    CloseTrainer();
    UnlearnedTrainerSpells.Reset();
    PendingGossipHellos.Reset();
    CancelExpectedGossipMenu();
    GossipMenu = FWowGossipMenu();
    QuestDetails = {};
    PendingBinderGuid=0;
    BindAreaId=0;
    bShowBinderConfirmation=false;
    NpcTextCache.Reset();
}

void FWowPacketHandler::RequestTaxiNodeStatus(uint64 Guid)
{
    const auto* Npc = EntityManager.Find(Guid);
    if (!Npc || !Npc->IsUnit() || !(Npc->GetField(UnitField::NPC_FLAGS) & WowNpcFlags::FLIGHTMASTER) || TaxiNodeKnown.Contains(Guid) ||
        PendingTaxiNodeStatus.Contains(Guid) || !OnSendPacket.IsBound()) return;

    PendingTaxiNodeStatus.Add(Guid);
    TArray<uint8> Query;
    Query.Append(reinterpret_cast<const uint8*>(&Guid), sizeof(Guid));
    OnSendPacket.Execute(WowOpcode::CMSG_TAXINODE_STATUS_QUERY, Query);
}

bool FWowPacketHandler::IsUndiscoveredTaxiNode(uint64 Guid) const
{
    const bool* Known = TaxiNodeKnown.Find(Guid);
    return Known && !*Known;
}

void FWowPacketHandler::HandleTaxiNodeStatus(FPacketReader& R)
{
    if (R.Remaining() != 9) return;
    const uint64 Guid = R.ReadU64();
    const uint8 Status = R.ReadU8();
    const auto* Npc = EntityManager.Find(Guid);
    if (!Guid || Status > 1 || (!PendingTaxiNodeStatus.Contains(Guid) &&
        (!Npc || !Npc->IsUnit() || !(Npc->GetField(UnitField::NPC_FLAGS) & WowNpcFlags::FLIGHTMASTER)))) return;

    PendingTaxiNodeStatus.Remove(Guid);
    TaxiNodeKnown.Add(Guid, Status != 0);
}

void FWowPacketHandler::SelectGossipGreeting(const TArray<FNpcTextOption>& Options)
{
    GossipMenu.Greeting.Reset();
    GossipMenu.Emotes.Reset();
    GossipMenu.Language=0;
    if (Options.IsEmpty()) return;
    double TotalWeight = 0;
    for (const auto& Option : Options) TotalWeight += Option.Weight;
    // Some server greetings (including its generic greeting) have only zero weights.
    const FNpcTextOption* Selected = &Options[0];
    double Roll = TotalWeight * FMath::FRand();
    for (const auto& Option : Options)
    {
        if (Option.Weight <= 0) continue;
        Selected = &Option;
        Roll -= Option.Weight;
        if (Roll <= 0) break;
    }
    const auto* Speaker = EntityManager.FindUnit(GossipMenu.Guid);
    const bool Female = Speaker && Speaker->GetGenderId() == 1;
    const bool UseFemaleText = Selected->Male.IsEmpty() || (Female && !Selected->Female.IsEmpty());
    GossipMenu.Greeting = UseFemaleText ? Selected->Female : Selected->Male;
    GossipMenu.Language=Selected->Language;
    GossipMenu.Emotes=Selected->Emotes;
}

void FWowPacketHandler::HandleNpcTextUpdate(FPacketReader& R)
{
    if (!R.CanRead(4)) return;
    const uint32 TextId = R.ReadU32();
    if (!TextId) return;
    TArray<FNpcTextOption> Options;
    // 12340 sends all eight records, each with two C strings, a language and three emote pairs.
    for (int32 Index = 0; Index < 8; ++Index)
    {
        if (!R.CanRead(34)) return;
        FNpcTextOption Option;
        Option.Weight = R.ReadFloat();
        if (!FMath::IsFinite(Option.Weight) || Option.Weight < 0) return;
        Option.Male = R.ReadCString();
        Option.Female = R.ReadCString();
        if (!R.CanRead(28)) return;
        Option.Language=R.ReadU32();
        bool EndOfQueue=false;
        for (int32 I=0; I<3; ++I)
        {
            const FWowDialogEmote Emote{R.ReadU32(),R.ReadU32()};
            if (!Emote.Id) EndOfQueue=true;
            if (!EndOfQueue) Option.Emotes.Add(Emote);
        }
        if (!Option.Male.IsEmpty() || !Option.Female.IsEmpty()) Options.Add(MoveTemp(Option));
    }
    if (R.Remaining()) return;
    const auto& Cached = NpcTextCache.Add(TextId, MoveTemp(Options));
    if (GossipMenu.Guid && GossipMenu.TextId == TextId)
    {
        SelectGossipGreeting(Cached);
        OnGossipGreetingUpdated.Broadcast(GossipMenu);
    }
}

void FWowPacketHandler::HandleGossipComplete(FPacketReader& R)
{
    if (R.Remaining()) return;
    CancelExpectedGossipMenu();
    GossipMenu = {};
    if (QuestDetails.GetSharingPlayer(EntityManager.LocalPlayerGuid)) QuestDetails = {};
    OnGossipClosed.Broadcast();
}

void FWowPacketHandler::CloseGossip()
{
    CancelExpectedGossipMenu();
    SpiritHealerGuid = 0;
    if (!GossipMenu.Guid) return;
    GossipMenu = FWowGossipMenu();
    OnGossipClosed.Broadcast();
}

void FWowPacketHandler::HandleBinderConfirm(FPacketReader& R)
{
    if(R.Remaining()!=sizeof(uint64)) return;
    const uint64 Guid=R.ReadU64();
    if(!Guid) return;
    PendingBinderGuid=Guid;
    bShowBinderConfirmation=true;
}

bool FWowPacketHandler::ReopenQuestGiver()
{
    const uint64 Guid = QuestDetails.QuestGiverGuid;
    if (!Guid || !QuestDetails.QuestId || QuestDetails.bAutoAccepted ||
        QuestDetails.GetSharingPlayer(EntityManager.LocalPlayerGuid)) return false;

    const auto* Source = EntityManager.Find(Guid);
    if (!Source || Source->IsPlayer() || Source->IsItem()) return false;
    // 12340 checks NPC_FLAG_GOSSIP before the page's autoLaunched flag.
    const bool bGossip = Source->IsUnit() && (Source->GetField(UnitField::NPC_FLAGS) & WowNpcFlags::GOSSIP);
    if (!bGossip && QuestDetails.Activate) return false;
    if (Source->IsGameObject())
    {
        const auto* Object = EntityManager.FindGameObject(Guid);
        if (!Object || Object->GetGameObjectType() != WowGameObjectType::QUESTGIVER) return false;
        return OnReopenQuestObject.ExecuteIfBound(*Object);
    }
    if (!Source->IsUnit() || !OnSendPacket.IsBound()) return false;

    // A return to a conversation is not a new right click on a service.
    if (bGossip) ExpectInitialGossipMenu(Guid, false);
    TArray<uint8> Data;
    Data.Append(reinterpret_cast<const uint8*>(&Guid), sizeof(Guid));
    OnSendPacket.Execute(bGossip ? WowOpcode::CMSG_GOSSIP_HELLO : WowOpcode::CMSG_QUESTGIVER_HELLO, Data);
    return true;
}

void FWowPacketHandler::HandleQuestgiverQuestList(FPacketReader& R)
{
    if (!R.CanRead(9)) return;
    FWowGossipMenu Menu;
    Menu.bQuestList=true; Menu.Guid=R.ReadU64(); Menu.Greeting=R.ReadCString();
    if (!R.CanRead(9)) return;
    const FWowDialogEmote Emote{R.ReadU32(),R.ReadU32()};
    if (Emote.Id) Menu.Emotes.Add(Emote);
    const uint8 Count=R.ReadU8();
    if (!ReadQuests(R,Count,Menu.Quests) || R.Remaining()) return;
    ConsumeGossipHello(Menu.Guid);
    Menu.Revision = ++GossipMenuRevision;
    GossipMenu=MoveTemp(Menu);
    UE_LOG(LogWowInteraction,Log,TEXT("QuestList: guid=%llu quests=%d"),GossipMenu.Guid,GossipMenu.Quests.Num());
    OnGossipMenu.Broadcast(GossipMenu);
}

void FWowPacketHandler::HandleQuestgiverQuestDetails(FPacketReader& R)
{
    if (!R.CanRead(20)) return;
    FWowQuestDetails Quest;
    Quest.QuestGiverGuid=R.ReadU64(); Quest.DividerGuid=R.ReadU64();
    Quest.QuestId=R.ReadU32(); Quest.Title=R.ReadCString(); Quest.Details=R.ReadCString(); Quest.Objectives=R.ReadCString();
    if (!R.CanRead(10)) return;
    Quest.Activate=R.ReadU8(); Quest.Flags=R.ReadU32();
    Quest.bAutoAccepted=(Quest.Flags & 0x00080000u)!=0;
    Quest.SuggestedPlayers=R.ReadU32(); Quest.Finished=R.ReadU8();
    if (!ReadRewards(R,Quest,false) || !R.CanRead(4)) return;
    const uint32 Count=R.ReadU32();
    if (Count>4 || R.Remaining()!=Count*8) return;
    for (uint32 Index=0; Index<Count; ++Index)
    {
        const uint32 Id=R.ReadU32(), Delay=R.ReadU32();
        if (Id) Quest.Emotes.Add({Delay,Id});
    }
    ConsumeGossipHello(Quest.QuestGiverGuid);
    QuestDetails=MoveTemp(Quest);
    UE_LOG(LogWowInteraction,Log,TEXT("QuestDetails: id=%u title=%s choices=%d"),QuestDetails.QuestId,*QuestDetails.Title,QuestDetails.ChoiceRewards.Num());
    OnQuestDialog.Broadcast(QuestDetails);
}

void FWowPacketHandler::HandleQuestShareResult(FPacketReader& R)
{
    if (R.Remaining() != sizeof(uint64) + sizeof(uint8)) return;
    const uint64 Guid = R.ReadU64();
    const uint8 Result = R.ReadU8();
    if (Result > 11) return;

    // Results 8–10 are localized standalone messages with no player name.
    FString Name = PlayerNameCache.FindRef(Guid);
    if (Name.IsEmpty())
        if (const auto* Member = GroupInfo.FindMember(Guid)) Name = Member->Name;
    if ((Result < 8 || Result == 11) && Name.IsEmpty()) return;
    OnQuestShareResult.Broadcast(Result, Name);
}

void FWowPacketHandler::HandleQuestgiverRequestItems(FPacketReader& R)
{
    if (!R.CanRead(12)) return;
    FWowQuestDetails Quest;
    Quest.QuestGiverGuid = R.ReadU64();
    Quest.QuestId = R.ReadU32();
    Quest.Title = R.ReadCString();
    Quest.Details = R.ReadCString();
    if (!Quest.QuestGiverGuid || !Quest.QuestId || !R.CanRead(28)) return;
    const FWowDialogEmote Emote{R.ReadU32(),R.ReadU32()};
    if (Emote.Id) Quest.Emotes.Add(Emote);
    Quest.Activate = R.ReadU32() != 0; // 018B carries close-on-cancel as a uint32.
    Quest.Flags=R.ReadU32(); Quest.SuggestedPlayers=R.ReadU32();
    auto& Request = Quest.RequestedItems.Emplace();
    Request.Money = R.ReadU32();
    const uint32 Count = R.ReadU32();
    if (Count > 6 || R.Remaining() != Count * 12 + 16) return;
    for (uint32 Index = 0; Index < Count; ++Index)
    {
        const FWowQuestRewardItem Item{R.ReadU32(), R.ReadU32(), R.ReadU32()};
        if (!Item.ItemId || !Item.Count) return;
        Request.Items.Add(Item);
    }
    // Build 12340 enables Continue only when all four server completion flags are set.
    Request.bCanComplete = true;
    for (int32 Index = 0; Index < 4; ++Index)
    {
        const uint32 Flag = R.ReadU32();
        if (!Flag) Request.bCanComplete = false;
    }
    UE_LOG(LogWowInteraction, Log, TEXT("QuestRequestItems: id=%u items=%u canComplete=%d"), Quest.QuestId, Count, Request.bCanComplete);
    ConsumeGossipHello(Quest.QuestGiverGuid);
    QuestDetails = MoveTemp(Quest);
    OnQuestDialog.Broadcast(QuestDetails);
}

void FWowPacketHandler::HandleQuestgiverOfferReward(FPacketReader& R)
{
    if (!R.CanRead(12)) return;
    FWowQuestDetails Quest;
    Quest.QuestGiverGuid=R.ReadU64(); Quest.QuestId=R.ReadU32(); Quest.Title=R.ReadCString(); Quest.Details=R.ReadCString();
    if (!R.CanRead(13)) return;
    Quest.Activate=R.ReadU8(); Quest.Flags=R.ReadU32(); Quest.SuggestedPlayers=R.ReadU32();
    const uint32 Emotes=R.ReadU32();
    if (Emotes>4 || !R.CanRead(Emotes*8)) return;
    for (uint32 Index=0; Index<Emotes; ++Index)
    {
        const FWowDialogEmote Emote{R.ReadU32(),R.ReadU32()};
        if (Emote.Id) Quest.Emotes.Add(Emote);
    }
    if (!ReadRewards(R,Quest,true) || R.Remaining()) return;
    ConsumeGossipHello(Quest.QuestGiverGuid);
    QuestDetails=MoveTemp(Quest);
    UE_LOG(LogWowInteraction,Log,TEXT("QuestReward: id=%u choices=%d"),QuestDetails.QuestId,QuestDetails.ChoiceRewards.Num());
    OnQuestRewardDialog.Broadcast(QuestDetails);
}

void FWowPacketHandler::HandleQuestgiverQuestComplete(FPacketReader& R)
{
    if (R.Remaining() != 6 * sizeof(uint32)) return;
    FQuestRewardReceipt Reward;
    Reward.QuestId = R.ReadU32();
    Reward.Experience = R.ReadU32();
    Reward.Money = static_cast<int32>(R.ReadU32());
    Reward.HonorTenths = R.ReadU32();
    Reward.Talents = R.ReadU32();
    Reward.ArenaPoints = R.ReadU32();
    if (!Reward.QuestId) return;
    LastQuestReward = Reward;
    OnQuestRewarded.Broadcast(Reward.QuestId, Reward.Experience);
}

void FWowPacketHandler::HandleLootResponse(FPacketReader& R)
{
    if (!R.CanRead(9)) return;
    FWowLootState State; State.Guid=R.ReadU64(); State.Type=R.ReadU8();
    if (!State.Type)
    {
        if(R.Remaining()!=1) return;
        LastLootError=R.ReadU8(); LastLootErrorGuid=State.Guid; ++LootErrorRevision;
        if(PendingLootGuid==State.Guid) PendingLootGuid=0;
        UE_LOG(LogWowInteraction,Log,TEXT("Loot denied: guid=%llu reason=%u"),State.Guid,LastLootError);
        return;
    }
    if (!R.CanRead(5)) return;
    State.Gold=R.ReadU32(); const uint8 Count=R.ReadU8();
    if (!State.Guid || R.Remaining()!=Count*22)
    {UE_LOG(LogWowInteraction,Verbose,TEXT("Rejected loot response: guid=%llu type=%u count=%u remaining=%d"),State.Guid,State.Type,Count,R.Remaining()); return;}
    TSet<uint8> Slots;
    for (uint32 I=0; I<Count; ++I)
    {
        FWowLootItem Item;
        Item.Index=R.ReadU8(); Item.ItemId=R.ReadU32(); Item.Count=R.ReadU32(); Item.DisplayId=R.ReadU32();
        Item.RandomSuffix=R.ReadU32(); Item.RandomProperty=R.ReadU32(); Item.SlotType=R.ReadU8();
        if(!Item.ItemId || !Item.Count || Item.SlotType>4 || Slots.Contains(Item.Index))
        {UE_LOG(LogWowInteraction,Verbose,TEXT("Rejected loot row: index=%u item=%u count=%u slotType=%u"),Item.Index,Item.ItemId,Item.Count,Item.SlotType); return;}
        Slots.Add(Item.Index);
        State.Items.Add(Item);
    }
    State.Open=true; State.HasMoneySlot=State.Gold>0; State.Revision=Loot.Revision+1; State.OpenSerial=++LootOpenSerial;
    if (PendingLootGuid == State.Guid) PendingLootGuid = 0;
    Loot=MoveTemp(State);
    UE_LOG(LogWowInteraction,Log,TEXT("LootOpened: guid=%llu gold=%u items=%d"),Loot.Guid,Loot.Gold,Loot.Items.Num());
    OnLootOpened.Broadcast(Loot.Guid,Loot.Type,Loot.Gold,Loot.Items);
}

void FWowPacketHandler::HandleLootRemoved(FPacketReader& R)
{
    if (R.Remaining()!=1 || !Loot.Open) return;
    const uint8 Slot=R.ReadU8();
    auto* Item=Loot.Items.FindByPredicate([Slot](const auto& I){return I.Index==Slot;});
    if(!Item || Item->bLooted) return; Item->bLooted=true; ++Loot.Revision;
    OnLootOpened.Broadcast(Loot.Guid,Loot.Type,Loot.Gold,Loot.Items);
}

void FWowPacketHandler::HandleLootClearMoney(FPacketReader& R)
{
    if(R.Remaining() || !Loot.Open || !Loot.Gold) return;
    Loot.Gold=0; ++Loot.Revision;
    OnLootOpened.Broadcast(Loot.Guid,Loot.Type,Loot.Gold,Loot.Items);
}

void FWowPacketHandler::ReleaseActiveLootSource()
{
    if (!Loot.Open) return;

    const uint64 Guid = Loot.Guid;
    const uint32 Revision = Loot.Revision + 1;
    Loot = FWowLootState();
    Loot.Revision = Revision;
    if (PendingLootGuid == Guid) PendingLootGuid = 0;
    MasterLootGuid = 0;
    MasterLootCandidates.Reset();
    ++MasterLootRevision;
    OnLootSourceReleased.Broadcast(Guid);
    OnLootClosed.Broadcast();
}

void FWowPacketHandler::HandleLootReleaseResponse(FPacketReader& R)
{
    if (R.Remaining() != 9) return;
    const uint64 Guid = R.ReadU64();
    const uint8 Released = R.ReadU8();
    if (!Guid || Released > 1) return;

    // The local close already ended its window. The realm acknowledges in
    // request order; a newer open of this GUID is a different loot session.
    if (auto* LocalCloses = PendingLocalLootReleases.Find(Guid))
    {
        if (--*LocalCloses == 0) PendingLocalLootReleases.Remove(Guid);
        return;
    }

    if (PendingLootGuid == Guid && Loot.Guid != Guid)
    {
        PendingLootGuid = 0;
        LastLootErrorGuid = Guid;
        LastLootError = 255;
        ++LootErrorRevision;
    }

    if (Released && Loot.Open && Guid == Loot.Guid)
        ReleaseActiveLootSource();
}

void FWowPacketHandler::HandleItemPushResult(FPacketReader& R)
{
    if (R.Remaining()!=45) return;
    FWowLootNotification Notice; Notice.Player=R.ReadU64(); const uint32 Received=R.ReadU32(),Created=R.ReadU32(),Show=R.ReadU32();
    const uint8 Bag=R.ReadU8(); const uint32 Slot=R.ReadU32(); Notice.Item=R.ReadU32(); Notice.RandomSuffix=R.ReadU32(); Notice.RandomProperty=int32(R.ReadU32());
    Notice.Count=R.ReadU32(); const uint32 Total=R.ReadU32();
    if(!Notice.Player || !Notice.Item || !Notice.Count || Received>1 || Created>1 || Show>1) return;
    Notice.Received=Received!=0; Notice.Created=Created!=0;
    Notice.bShowInChat=Show!=0;
    // The base inventory's keyring slots use FrameXML's negative container ID.
    // UINT32_MAX means the item went into an existing stack.
    constexpr uint32 FirstKeyringSlot=86, KeyringSlots=32;
    Notice.ItemPushBag=Bag==255
        ? (Slot-FirstKeyringSlot<KeyringSlots ? -2 : 0)
        : int32(Bag)+1;
    if(Show || Notice.Player==EntityManager.LocalPlayerGuid) RecordLootNotification(Notice);
    UE_LOG(LogWowInteraction,Log,TEXT("ItemReceived: player=%llu item=%u count=%u total=%u bag=%u slot=%u"),Notice.Player,Notice.Item,Notice.Count,Total,Bag,Slot);
}

void FWowPacketHandler::RefreshQuestLog()
{
    const auto* Player=EntityManager.GetLocalPlayer();
    if (!Player) return;
    TArray<FWowQuestLogEntry> Updated;
    bool Changed=false;
    for (int32 I=0; I<25; ++I)
    {
        const uint16 Field=PlayerField::BASE+0x000A+I*5;
        const uint32 Id=Player->GetField(Field);
        if (!Id) continue;
        FWowQuestLogEntry Quest;
        if (const auto* Old=QuestLog.FindByPredicate([Id](const auto& Q){return Q.QuestId==Id;})) Quest=*Old;
        Quest.QuestId=Id; Quest.State=Player->GetField(Field+1);
        Quest.ObjectiveCounts=Player->GetField64(Field+2);
        if (Quest.bTimerExpired) Quest.State |= 2;
        Updated.Add(Quest);
    }
    Changed=Updated.Num()!=QuestLog.Num();
    for (int32 I=0; !Changed && I<Updated.Num(); ++I)
        Changed=Updated[I].QuestId!=QuestLog[I].QuestId || Updated[I].State!=QuestLog[I].State ||
            Updated[I].ObjectiveCounts!=QuestLog[I].ObjectiveCounts;
    if (Changed) { QuestLog=MoveTemp(Updated); OnQuestLogChanged.Broadcast(); }
}

void FWowPacketHandler::HandleItemQueryResponse(FPacketReader& R)
{
    if (!R.CanRead(4)) return;
    FWowItemTemplate Item;
    Item.Id = R.ReadU32();
    if (Item.Id & 0x80000000u)
    {
        const uint32 Entry = Item.Id & 0x7fffffffu;
        if (R.Remaining() == 0 && RequestedItems.Contains(Entry) && !ItemTemplates.Contains(Entry))
        {
            MissingItemTemplates.Add(Entry);
            AppearanceOnlyItemQueries.Remove(Entry);
            OnItemTemplateReceived.Broadcast(Entry);
        }
        return;
    }
    if (!Item.Id || !R.CanRead(12)) return;
    Item.Class = R.ReadU32();
    Item.Subclass = R.ReadU32();
    R.Skip(4); // Sound override subclass.

    const auto ReadString = [&](FString* Out)
    {
        int32 Length = 0;
        while (Length < R.Remaining() && R.Data[R.Pos + Length]) ++Length;
        if (Length == R.Remaining()) return false;
        if (Out) *Out = R.ReadCString();
        else R.Skip(Length + 1);
        return true;
    };
    if (!ReadString(&Item.Name)) return;
    for (int32 Alternate = 0; Alternate < 3; ++Alternate)
        if (!ReadString(nullptr)) return;
    if (!R.CanRead(88)) return;

    Item.DisplayId = R.ReadU32();
    Item.Quality = R.ReadU32();
    Item.Flags = R.ReadU32();
    Item.Flags2 = R.ReadU32();
    Item.BuyPrice = R.ReadU32();
    Item.SellPrice = R.ReadU32();
    Item.InventoryType = R.ReadU32();
    Item.AllowableClass = R.ReadU32();
    Item.AllowableRace = R.ReadU32();
    Item.ItemLevel = R.ReadU32();
    Item.RequiredLevel = R.ReadU32();
    Item.RequiredSkill = R.ReadU32();
    Item.RequiredSkillRank = R.ReadU32();
    Item.RequiredSpell = R.ReadU32();
    R.Skip(8); // Honor rank, city rank.
    Item.RequiredReputationFaction = R.ReadU32();
    Item.RequiredReputationRank = R.ReadU32();
    R.Skip(4); // Max owned copies.
    Item.MaxStack = FMath::Max(int32(R.ReadU32()), 1);
    Item.ContainerSlots = R.ReadU32();
    const uint32 StatCount = R.ReadU32();
    constexpr int32 BeforeDescription = 196;
    constexpr int32 AfterDescription = 116;
    if (StatCount > 10 || !R.CanRead(int32(StatCount) * 8 + BeforeDescription + 1 + AfterDescription)) return;
    for (uint32 Index = 0; Index < StatCount; ++Index)
    {
        const uint32 Type = R.ReadU32();
        Item.Stats.Emplace(Type, int32(R.ReadU32()));
    }
    R.Skip(8); // Scaling distribution and value.
    Item.DamageMin = R.ReadFloat();
    Item.DamageMax = R.ReadFloat();
    R.Skip(16); // First damage school, then the second damage record.
    Item.Armor = R.ReadU32();
    for (int32& Resistance : Item.Resistances) Resistance = int32(R.ReadU32());
    Item.Delay = R.ReadU32();
    R.Skip(8); // Ammo class and ranged range modifier.
    for (auto& Spell : Item.Spells)
    {
        Spell.Id = R.ReadU32();
        Spell.Trigger = R.ReadU32();
        Spell.Charges = int32(R.ReadU32());
        Spell.Cooldown = int32(R.ReadU32());
        Spell.Category = R.ReadU32();
        Spell.CategoryCooldown = int32(R.ReadU32());
        if (Spell.Id && (Spell.Trigger == 0 || Spell.Trigger == 5) && !Item.UseSpellId)
        {
            Item.UseSpellId = Spell.Id;
        }
    }
    Item.Bonding = R.ReadU32();
    if (!ReadString(&Item.Description) || R.Remaining() != AfterDescription) return;
    Item.PageText = R.ReadU32();
    Item.PageLanguage = R.ReadU32();
    Item.PageMaterial = R.ReadU32();
    Item.StartQuest = R.ReadU32();
    R.Skip(24); // Lock ID through block.
    Item.ItemSet = R.ReadU32();
    Item.MaxDurability = R.ReadU32();
    Item.RestrictedArea = R.ReadU32();
    Item.RestrictedMap = R.ReadU32();
    Item.BagFamily = R.ReadU32();
    Item.TotemCategory = R.ReadU32();
    for (auto& Socket : Item.Sockets)
    {
        Socket.Color = R.ReadU32();
        Socket.Content = R.ReadU32();
    }
    Item.SocketBonus = R.ReadU32();
    Item.GemProperties = R.ReadU32();
    Item.RequiredDisenchantSkill = R.ReadU32();
    R.Skip(4); // Armor damage modifier.
    Item.DurationSeconds = R.ReadU32();
    R.Skip(8); // Item limit category, holiday.

    const bool bAppearanceOnly = AppearanceOnlyItemQueries.Remove(Item.Id) != 0;
    MissingItemTemplates.Remove(Item.Id);
    const auto& Stored=ItemTemplates.Add(Item.Id,MoveTemp(Item));
    OnItemTemplateReceived.Broadcast(Stored.Id);
    // WatchFrame decides whether to allocate an item button on QUEST_LOG_UPDATE.
    // The item query can finish after the owned stack and quest have arrived.
    const bool bRefreshTracker = Stored.UseSpellId && QuestLog.ContainsByPredicate([&](const auto& Row)
    {
        const auto* Quest = QuestTemplates.Find(Row.QuestId);
        return Quest && WowQuestItemProgress::IsTrackerSource(*Quest, Stored.Id);
    });
    RefreshAuctionLists(Stored.Id);
    bool LootChanged=false;
    for (auto& LootItem : Loot.Items) if (LootItem.ItemId==Stored.Id) { LootItem.Name=Stored.Name; LootItem.Quality=Stored.Quality; LootChanged=true; }
    if (LootChanged) {++Loot.Revision; OnLootOpened.Broadcast(Loot.Guid,Loot.Type,Loot.Gold,Loot.Items);}
    // A stack can enter a local bag while an appearance request is in flight.
    // Consult current owned slots even if no UI consumer requested the stack yet.
    if (!bAppearanceOnly || EntityManager.HasInventoryItemEntry(Stored.Id, CurrentBankerGuid != 0))
        OnPlayerInventoryUpdate.Broadcast();
    if (bRefreshTracker) OnQuestLogChanged.Broadcast();
}
