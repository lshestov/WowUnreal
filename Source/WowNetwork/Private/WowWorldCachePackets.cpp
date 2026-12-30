#include "WowPacketHandler.h"
#include "Formats/Dbc/DbcStore.h"
#include "Net/WowPacketAudit.h"

DEFINE_LOG_CATEGORY_STATIC(LogWowPacketAuditWorldState, Log, All);

void FWowPacketHandler::HandleAddonInfo(FPacketReader& Reader)
{
    if (RealmAddonRules.Apply(Reader) && WowPacketAudit::Enabled())
        UE_LOG(LogWowPacketAuditWorldState, Log, TEXT("addon-info replies=%u"), RealmAddonRules.GetMessageCount());
}

void FWowPacketHandler::ResetWorldQueryCaches()
{
    ItemTemplates.Reset();
    RequestedItems.Reset();
    MissingItemTemplates.Reset();
    AppearanceOnlyItemQueries.Reset();
    QuestTemplates.Reset();
    ++QuestTemplateRevision;
    RequestedQuestTemplates.Reset();
    QuestPois.Reset();
    QuestPoiRequests.Reset();
    GameObjectTemplates.Reset();
    GameObjectQueries.Reset();
    MissingGameObjects.Reset();
    CreatureNameCache.Reset();
    CreatureTitleCache.Reset();
    CreatureTypes.Reset();
    CreatureQueryDetails.Reset();
    CreatureFamilies.Reset();
    NpcTextCache.Reset();
    PlayerNameCache.Reset();
    PlayerIdentities.Reset();
    PendingContactNames.Reset();
    MissingContactNames.Reset();
    RequestedMailNames.Reset();
    RequestedMailCreatures.Reset();
    Guilds.Reset();
    GuildQueries.Reset();
    ArenaIdentities.Reset();
}

void FWowPacketHandler::HandleClientCacheVersion(FPacketReader& R)
{
    if (R.Remaining() != 4) return;
    const uint32 Version = R.ReadU32();
    if (ClientCacheVersion.IsSet() && ClientCacheVersion.GetValue() != Version)
        ResetWorldQueryCaches();
    ClientCacheVersion = Version;
    if (WowPacketAudit::Enabled()) UE_LOG(LogWowPacketAuditWorldState, Log, TEXT("cache-version value=%u"), Version);
}

void FWowPacketHandler::HandleLearnedDanceMoves(FPacketReader& R)
{
    if (R.Remaining() != 8) return;
    LearnedDanceMoves = R.ReadU64();
    if (WowPacketAudit::Enabled()) UE_LOG(LogWowPacketAuditWorldState, Log, TEXT("learned-dance mask=%016llX"), LearnedDanceMoves);
}

bool FWowPacketHandler::RequestDismount()
{
    const auto* Player = EntityManager.GetLocalPlayer();
    constexpr uint32 Ghost = 0x10;
    if (!OnSendPacket.IsBound() || !Player || Player->IsDead() || (Player->GetPlayerFlags() & Ghost)
        || Player->IsOnTaxi() || !Player->GetMountDisplayId()) return false;

    OnSendPacket.Execute(WowOpcode::CMSG_CANCEL_MOUNT_AURA, {});
    return true;
}

void FWowPacketHandler::HandleDismount(FPacketReader& R)
{
    if (!R.CanRead(1) || R.Remaining() != 1 + int32(FMath::CountBits(R.Data[R.Pos]))) return;
    const uint64 Guid = R.ReadPackedGuid();
    const auto* Unit = EntityManager.FindUnit(Guid);
    if (WowPacketAudit::Enabled() && Unit)
        UE_LOG(LogWowPacketAuditWorldState, Log, TEXT("dismount guid=%016llX display-before=%u"), Guid, Unit->GetMountDisplayId());
    if (!Unit || !Unit->GetMountDisplayId()) return;
    DeferredDismounts.Add(Guid, Unit->GetMountDisplayId());
}

void FWowPacketHandler::FinishDeferredDismounts()
{
    TArray<uint64,TInlineAllocator<2>> Changed;
    for (auto It = DeferredDismounts.CreateIterator(); It; ++It)
    {
        const uint64 Guid = It.Key();
        auto* Unit = EntityManager.FindUnit(Guid);
        if (Unit && Unit->GetMountDisplayId() == It.Value())
        {
            bool Occupied = false;
            for (const auto& Pair : EntityManager.GetAll())
            {
                if (Pair.Value->IsUnit() && Pair.Value->Movement.TransportGuid == Guid)
                {
                    Occupied = true;
                    break;
                }
            }
            if (Occupied) continue;
            Unit->SetField(UnitField::MOUNTDISPLAYID, 0);
            Changed.Add(Guid);
        }
        It.RemoveCurrent();
    }
    for (const uint64 Guid : Changed)
    {
        if (const auto* Unit = EntityManager.Find(Guid))
        {
            EntityManager.OnEntityUpdated.Broadcast(*Unit);
            // The original identifies this kit by its reserved SoundEntries name at startup.
            constexpr uint32 DismountSound = 3089; // "SpiritWolf (DONOTRENAME)", build 12340.
            OnObjectSound.Broadcast(DismountSound, Guid);
        }
    }
}

void FWowPacketHandler::HandleAiReaction(FPacketReader& R)
{
    if (R.Remaining() != 12) return;
    const uint64 Guid = R.ReadU64();
    const uint32 Reaction = R.ReadU32();
    if (Reaction != 0 && Reaction != 2) return;
    const auto* Unit = EntityManager.Find(Guid);
    if (!Unit || !Unit->IsUnit()) return;
    const auto* Sounds = FDbcStore::Get().CreatureReactionSounds(Unit->GetDisplayId());
    const uint32 Kit = Sounds ? (Reaction == 0 ? Sounds->Alert : Sounds->Aggro) : 0;
    if (WowPacketAudit::Enabled())
        UE_LOG(LogWowPacketAuditWorldState, Log, TEXT("ai-reaction guid=%016llX type=%u display=%u kit=%u"),
            Guid, Reaction, Unit->GetDisplayId(), Kit);
    if (Kit) OnCreatureReactionSound.Broadcast(Kit,Guid);
}
