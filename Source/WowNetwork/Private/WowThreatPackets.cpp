#include "WowPacketHandler.h"

namespace
{
bool TryReadPackedThreatGuid(FPacketReader& Reader, uint64& Guid)
{
    if (!Reader.CanRead(1)) return false;
    const uint8 Mask = Reader.Data[Reader.Pos];
    int32 Length = 1;
    for (int32 Bit = 0; Bit != 8; ++Bit)
    {
        Length += (Mask >> Bit) & 1;
    }
    if (!Reader.CanRead(Length)) return false;
    Guid = Reader.ReadPackedGuid();
    return true;
}

uint8 ComputeRawPercent(int32 Threat, int32 TankThreat)
{
    if (!TankThreat) return 100;
    if (Threat <= 0) return 0;
    return static_cast<uint8>(FMath::Min(int64(250), int64(100) * Threat / TankThreat));
}
}

void FWowPacketHandler::RegisterThreatHandlers()
{
    Handlers.Add(WowOpcode::SMSG_HIGHEST_THREAT_UPDATE, &FWowPacketHandler::HandleHighestThreatUpdate);
    Handlers.Add(WowOpcode::SMSG_THREAT_UPDATE, &FWowPacketHandler::HandleThreatUpdate);
    Handlers.Add(WowOpcode::SMSG_THREAT_REMOVE, &FWowPacketHandler::HandleThreatRemove);
    Handlers.Add(WowOpcode::SMSG_THREAT_CLEAR, &FWowPacketHandler::HandleThreatClear);
    EntityManager.OnEntityDestroyed.AddRaw(this, &FWowPacketHandler::ClearThreatList);
}

void FWowPacketHandler::HandleHighestThreatUpdate(FPacketReader& Reader)
{
    ReadThreatUpdate(Reader, true);
}

void FWowPacketHandler::HandleThreatUpdate(FPacketReader& Reader)
{
    ReadThreatUpdate(Reader, false);
}

void FWowPacketHandler::ReadThreatUpdate(FPacketReader& Reader, bool bHasTank)
{
    uint64 MobGuid = 0;
    uint64 TankGuid = 0;
    if (!TryReadPackedThreatGuid(Reader, MobGuid) || !EntityManager.FindUnit(MobGuid)
        || (bHasTank && !TryReadPackedThreatGuid(Reader, TankGuid)) || !Reader.CanRead(4)) return;

    const uint32 Count = Reader.ReadU32();
    if (Count > static_cast<uint32>(Reader.Remaining() / 6)) return;
    TMap<uint64, int32> Rows;
    Rows.Reserve(static_cast<int32>(Count));
    for (uint32 Index = 0; Index < Count; ++Index)
    {
        uint64 ParticipantGuid = 0;
        if (!TryReadPackedThreatGuid(Reader, ParticipantGuid) || !ParticipantGuid || !Reader.CanRead(4)) return;
        Rows.Add(ParticipantGuid, static_cast<int32>(Reader.ReadU32()));
    }
    if (Reader.Remaining()) return;

    PendingThreatEvents.Lists.Add(MobGuid);
    if (Rows.IsEmpty() && !TankGuid && !ThreatLists.Contains(MobGuid)) return;
    FThreatList& List = ThreatLists.FindOrAdd(MobGuid);
    if (bHasTank)
    {
        List.TankGuid = TankGuid;
        if (TankGuid) List.Entries.FindOrAdd(TankGuid);
    }
    for (const auto& Row : Rows)
    {
        List.Entries.FindOrAdd(Row.Key).Threat = Row.Value;
    }

    const FThreatEntry* Tank = List.Entries.Find(List.TankGuid);
    if (!Tank) return;
    const bool bRefreshAll = bHasTank || Rows.Contains(List.TankGuid);
    bool bStatusChanged = false;
    for (auto& Pair : List.Entries)
    {
        if (Pair.Key == List.TankGuid || (!bRefreshAll && !Rows.Contains(Pair.Key))) continue;
        FThreatEntry& Entry = Pair.Value;
        Entry.RawPercent = ComputeRawPercent(Entry.Threat, Tank->Threat);
        const uint8 Status = Entry.RawPercent < 100 ? 0 : 1;
        if (Status != Entry.Status)
        {
            Entry.Status = Status;
            PendingThreatEvents.Situations.Add(Pair.Key);
            bStatusChanged = true;
        }
    }
    if (bHasTank || bStatusChanged) UpdateThreatTankStatus(List);
}

void FWowPacketHandler::UpdateThreatTankStatus(FThreatList& List)
{
    FThreatEntry* Tank = List.Entries.Find(List.TankGuid);
    if (!Tank) return;
    uint8 Status = 3;
    for (const auto& Pair : List.Entries)
    {
        if (Pair.Key != List.TankGuid && Pair.Value.Status == 1)
        {
            Status = 2;
            break;
        }
    }
    if (Tank->Status != Status)
    {
        Tank->Status = Status;
        PendingThreatEvents.Situations.Add(List.TankGuid);
    }
}

void FWowPacketHandler::HandleThreatRemove(FPacketReader& Reader)
{
    uint64 MobGuid = 0;
    uint64 ParticipantGuid = 0;
    if (!TryReadPackedThreatGuid(Reader, MobGuid) || !TryReadPackedThreatGuid(Reader, ParticipantGuid)
        || Reader.Remaining()) return;

    FThreatList* List = ThreatLists.Find(MobGuid);
    FThreatEntry Removed;
    if (!List || !List->Entries.RemoveAndCopyValue(ParticipantGuid, Removed)) return;
    PendingThreatEvents.Situations.Add(ParticipantGuid);
    if (ParticipantGuid == List->TankGuid) List->TankGuid = 0;
    else if (Removed.Status > 0) UpdateThreatTankStatus(*List);
    if (List->Entries.IsEmpty()) ThreatLists.Remove(MobGuid);
    PendingThreatEvents.Lists.Add(MobGuid);
}

void FWowPacketHandler::HandleThreatClear(FPacketReader& Reader)
{
    uint64 MobGuid = 0;
    if (TryReadPackedThreatGuid(Reader, MobGuid) && !Reader.Remaining()) ClearThreatList(MobGuid);
}

void FWowPacketHandler::ClearThreatList(uint64 MobGuid)
{
    FThreatList Removed;
    if (!ThreatLists.RemoveAndCopyValue(MobGuid, Removed)) return;
    for (const auto& Pair : Removed.Entries)
    {
        PendingThreatEvents.Situations.Add(Pair.Key);
    }
    PendingThreatEvents.Lists.Add(MobGuid);
}

TOptional<FWowPacketHandler::FThreatSituation> FWowPacketHandler::FindThreatSituation(uint64 ParticipantGuid, uint64 MobGuid) const
{
    const FThreatList* List = ThreatLists.Find(MobGuid);
    const FThreatEntry* Entry = List ? List->Entries.Find(ParticipantGuid) : nullptr;
    if (!Entry) return {};
    if (!List->TankGuid) return FThreatSituation{};

    FThreatSituation Result;
    Result.bTanking = ParticipantGuid == List->TankGuid;
    Result.Status = Entry->Status;
    Result.RawPercent = Entry->RawPercent;
    Result.Threat = Entry->Threat;
    if (Result.bTanking)
    {
        Result.ScaledPercent = 100;
        return Result;
    }

    const FWowEntity* Mob = EntityManager.Find(MobGuid);
    const FWowEntity* Participant = EntityManager.Find(ParticipantGuid);
    bool bInMeleeRange = false;
    if (Mob && Participant)
    {
        const float Reach = FMath::Max(5.f, Mob->GetFieldFloat(UnitField::COMBATREACH)
            + Participant->GetFieldFloat(UnitField::COMBATREACH) + 4.f / 3.f);
        bInMeleeRange = FVector::DistSquared(Mob->Movement.Position, Participant->Movement.Position) <= FMath::Square(Reach);
    }
    Result.ScaledPercent = Result.RawPercent * (bInMeleeRange ? 100.f / 110.f : 100.f / 130.f);
    return Result;
}

TOptional<uint8> FWowPacketHandler::FindThreatStatus(uint64 ParticipantGuid) const
{
    TOptional<uint8> Status;
    for (const auto& Combat : ThreatLists)
    {
        const FThreatEntry* Entry = Combat.Value.Entries.Find(ParticipantGuid);
        if (!Entry) continue;
        const uint8 Level = Combat.Value.TankGuid ? Entry->Status : 0;
        // A contested tank takes precedence over an uncontested tank on another mob.
        if (!Status.IsSet() || (Status.GetValue() <= 1 && Level > Status.GetValue())
            || (Status.GetValue() == 3 && Level == 2))
        {
            Status = Level;
        }
    }
    return Status;
}

FWowPacketHandler::FThreatEvents FWowPacketHandler::TakeThreatEvents()
{
    FThreatEvents Events;
    Swap(Events, PendingThreatEvents);
    return Events;
}

void FWowPacketHandler::ResetThreatState()
{
    ThreatLists.Reset();
    PendingThreatEvents = FThreatEvents{};
}
