#include "WowPacketHandler.h"
#include "WowOpcodes.h"
#include "Formats/Dbc/DbcStore.h"

namespace
{
using V=FWowCombatValue;

bool HiddenFromCombatLog(const FSpellDbcEntry* Spell)
{
    return Spell && ((Spell->Attributes & 0x180) != 0 || Spell->SpellName.IsEmpty());
}

bool HasOpenStableAura(const TArray<FAuraInfo>& Auras)
{
    constexpr uint32 OpenStableAura = 292;
    const auto& Spells = FDbcStore::Get().Spells();
    return Auras.ContainsByPredicate([&Spells](const FAuraInfo& Aura)
    {
        if (!Aura.bActive) return false;
        const auto* Spell = Spells.GetById(Aura.SpellId);
        if (!Spell) return false;
        for (int32 Effect = 0; Effect < UE_ARRAY_COUNT(Spell->EffectApplyAuraName); ++Effect)
        {
            if ((Aura.Flags & (1u << Effect)) && Spell->EffectApplyAuraName[Effect] == OpenStableAura)
                return true;
        }
        return false;
    });
}

uint32 PowerMod(uint32 Power) {return Power==1 || Power==6?10:Power==4?1000:1;}
bool Guid(FPacketReader& R,uint64& Out)
{
    if(!R.CanRead(1)) return false;
    const uint8 Mask=R.ReadU8(); int32 Bytes=0; for(int32 I=0;I<8;++I) if(Mask&(1<<I)) ++Bytes;
    if(!R.CanRead(Bytes)) return false;
    Out=0; for(int32 I=0;I<8;++I) if(Mask&(1<<I)) Out|=uint64(R.ReadU8())<<(8*I);
    return true;
}
FString MissName(uint8 Id)
{
    static const TCHAR* Names[]={TEXT(""),TEXT("MISS"),TEXT("RESIST"),TEXT("DODGE"),TEXT("PARRY"),TEXT("BLOCK"),TEXT("EVADE"),TEXT("IMMUNE"),TEXT("IMMUNE"),TEXT("DEFLECT"),TEXT("ABSORB"),TEXT("REFLECT")};
    return Id<UE_ARRAY_COUNT(Names)?Names[Id]:TEXT("");
}
void ExtraSpell(FWowCombatEntry& E,uint32 Id)
{
    const auto* S=FDbcStore::Get().Spells().GetById(Id);
    E.Values.Add(V::N(Id)); E.Values.Add(S?V::S(S->SpellName):V::Nil()); E.Values.Add(V::N(S?S->SchoolMask:0));
}
void SpellDamage(FWowCombatEntry& E,uint32 Amount,uint32 Overkill,uint32 School,uint32 Absorb,uint32 Resist,uint32 Block,bool Critical,bool Periodic,bool Split=false)
{
    const auto* S=FDbcStore::Get().Spells().GetById(E.Spell); const bool Ranged=S && (S->AttributesEx3&0x8000);
    E.School=School;
    if(!Split && !Amount && (Absorb || Resist || Block)) {E.Event=Periodic?TEXT("SPELL_PERIODIC_MISSED"):Ranged?TEXT("RANGE_MISSED"):TEXT("SPELL_MISSED"); E.Values={V::S(Absorb?TEXT("ABSORB"):Block?TEXT("BLOCK"):TEXT("RESIST")),V::N(Absorb?Absorb:Block?Block:Resist)};}
    else if(Split || Amount) {E.Event=Split?TEXT("DAMAGE_SPLIT"):Periodic?TEXT("SPELL_PERIODIC_DAMAGE"):Ranged?TEXT("RANGE_DAMAGE"):TEXT("SPELL_DAMAGE"); E.Values={V::N(Amount),V::N(Overkill),V::N(School),V::Optional(Resist),V::Optional(Block),V::Optional(Absorb),V::B(Critical),V::B(false),V::B(false)};}
}
bool Targets(FPacketReader& R,uint64& Target,FWowSpellLaunch* Launch=nullptr)
{
    if(!R.CanRead(4)) return false; const uint32 Mask=R.ReadU32(); uint64 Ignored;
    if((Mask&0x18A02) && !Guid(R,Target)) return false;
    if((Mask&0x1010) && !Guid(R,Ignored)) return false;
    if(Launch) Launch->TargetMask=Mask;
    for(uint32 Flag:{0x20u,0x40u}) if(Mask&Flag)
    {
        if(!Guid(R,Ignored) || !R.CanRead(12)) return false;
        const float X=R.ReadFloat(),Y=R.ReadFloat(),Z=R.ReadFloat();
        if(!FMath::IsFinite(X) || !FMath::IsFinite(Y) || !FMath::IsFinite(Z)) return false;
        if(Launch) {if(Flag==0x20) {Launch->HasSource=true; Launch->Source=FVector(X,Y,Z); Launch->SourceTransport=Ignored;}
            else {Launch->HasDestination=true; Launch->Destination=FVector(X,Y,Z); Launch->DestinationTransport=Ignored;}}
    }
    if(Mask&0x2000) {int32 N=0; while(N<R.Remaining() && R.Data[R.Pos+N]) ++N; if(N==R.Remaining() || N>1024) return false; R.ReadCString();}
    return true;
}
// Validate every flagged trailer before changing cast state or publishing rows.
bool CastTail(FPacketReader& R,FWowSpellLaunch& Cast,bool Go)
{
    const uint32 Flags = Cast.CastFlags, TargetMask = Cast.TargetMask;
    const auto Skip=[&](int32 Bytes) {if(!R.CanRead(Bytes)) return false; R.Skip(Bytes); return true;};
    if (Flags & 0x800)
    {
        if (!R.CanRead(4)) return false;
        Cast.PowerRemaining = R.ReadU32();
    }
    if(Flags&0x200000) // before/after rune masks, then cooldowns of spent runes
    {
        if(!R.CanRead(2)) return false;
        Cast.RunesBefore=R.ReadU8();
        Cast.RunesAfter=R.ReadU8();
        for (int32 Slot=0; Slot<6; ++Slot)
        {
            if (!(Cast.RunesBefore & ~Cast.RunesAfter & (1 << Slot))) continue;
            if (!R.CanRead(1)) return false;
            Cast.RuneProgress[Slot] = R.ReadU8();
        }
    }
    if(Go && (Flags&0x20000))
    {
        if(!R.CanRead(8)) return false;
        Cast.TrajectoryElevation=R.ReadFloat();
        if(!FMath::IsFinite(Cast.TrajectoryElevation)) return false;
        Cast.TrajectoryDelayMs=R.ReadU32();
    }
    if((Flags&0x20) && !Skip(8)) return false; // ammo display and inventory type
    if(Go && (Flags&0x80000) && !Skip(8)) return false; // visual chain
    // AzerothCore's UNKNOWN_23 trailer and the client's immunity trailer.
    if(!Go && (Flags&0x400000) && !Skip(8)) return false;
    if(!Go && (Flags&0x4000000) && !Skip(8)) return false;
    if(Go && (TargetMask&0x40) && !Skip(1)) return false; // destination sequence
    if(Go && (TargetMask&0x80000))
    {
        if(!R.CanRead(4)) return false; const uint32 Count=R.ReadU32();
        if(Count>uint32(R.Remaining()/20)) return false;
        for(uint32 I=0;I<Count;++I)
        {
            for(int32 Axis=0;Axis<3;++Axis) if(!FMath::IsFinite(R.ReadFloat())) return false;
            R.ReadU64(); // target point transport is a full GUID
        }
    }
    return R.Remaining()==0;
}
void PowerDrain(FWowCombatEntry& E,uint32 Amount,uint32 Power,float Multiplier,bool Periodic)
{
    const uint32 Mod=PowerMod(Power); const double RawExtra=FMath::TruncToDouble(double(float(Amount)*Multiplier));
    const double Extra=FMath::TruncToDouble(RawExtra/Mod);
    E.Event=RawExtra?(Periodic?TEXT("SPELL_PERIODIC_LEECH"):TEXT("SPELL_LEECH")):(Periodic?TEXT("SPELL_PERIODIC_DRAIN"):TEXT("SPELL_DRAIN"));
    E.Values={V::N(Amount/Mod),V::N(Power),V::Optional(Extra)};
}
}
void FWowPacketHandler::RecordCombat(FWowCombatEntry Entry)
{
    if(OnResolveCombatFlags.IsBound()) {Entry.SourceFlags=OnResolveCombatFlags.Execute(Entry.Source); Entry.DestinationFlags=OnResolveCombatFlags.Execute(Entry.Destination); Entry.FlagsCaptured=true;}
    const auto Copy=CombatHistory.Append(MoveTemp(Entry));
    OnCombatLog.ExecuteIfBound(Copy);
}
void FWowPacketHandler::RecordSpellCombat(FWowCombatEntry Entry)
{
    if(const auto* Spell=FDbcStore::Get().Spells().GetById(Entry.Spell))
    {
        if (HiddenFromCombatLog(Spell)) return;
        Entry.School = Spell->SchoolMask;
    }
    RecordCombat(MoveTemp(Entry));
}
void FWowPacketHandler::RecordUnitDeath(uint64 Target)
{
    Casts.Remove(Target);
    if(Target && Target==EntityManager.LocalPlayerGuid) SetLocalQueuedMeleeSpell(0);
    FWowCombatEntry E; E.Event=TEXT("UNIT_DIED"); E.Destination=Target;
    if(const auto* Entity=EntityManager.Find(Target))
    {
        if(CreatureTypes.FindRef(Entity->Entry)==13) E.Event=TEXT("UNIT_DISSIPATES");
        else if(const auto* Spell=FDbcStore::Get().Spells().GetById(Entity->GetField(UnitField::CREATED_BY_SPELL)); Spell && Spell->Effect[0]==28)
        {const uint32 Slot=FDbcStore::Get().SummonSlot(Spell->EffectMiscValueB[0]); if(Slot>=1 && Slot<=4) E.Event=TEXT("UNIT_DESTROYED");}
    }
    RecordCombat(MoveTemp(E));
}
void FWowPacketHandler::HandleSpellStart(FPacketReader& R)
{
    uint64 Object=0,Caster=0,Target=0;
    if(!Guid(R,Object) || !Guid(R,Caster) || !R.CanRead(13)) return;
    FWowSpellLaunch TargetInfo;
    const uint8 Counter=R.ReadU8(); const uint32 Spell=R.ReadU32(),Flags=R.ReadU32(); const int32 Time=int32(R.ReadU32());
    TargetInfo.CastFlags=Flags;
    TargetInfo.CasterGuid=Caster;
    if(!Targets(R,Target,&TargetInfo) || !CastTail(R,TargetInfo,false)) return;
    const auto* Definition=FDbcStore::Get().Spells().GetById(Spell);
    ApplyCastResources(TargetInfo, Definition, false);
    if (Definition && Caster && Caster == EntityManager.LocalPlayerGuid && Object == Caster && !(Flags & 0x1))
    {
        const auto* Request = PendingLocalSpellCooldowns.Find(Counter);
        if (Request && Request->SpellId == Spell && StartGlobalSpellCooldown(*Definition, Request->SentAt, Counter))
            NotifySpellCooldownChanged(Spell);
    }
    const bool NextSwing=Definition && Definition->IsNextMeleeSwing();
    if(NextSwing && Caster && Caster==EntityManager.LocalPlayerGuid) SetLocalQueuedMeleeSpell(Spell,Counter);
    if(Time>0 && !NextSwing) {const double Now=FPlatformTime::Seconds(); if(Casts.Num()>256) for(auto It=Casts.CreateIterator();It;++It) if(It.Value().Ends<Now) It.RemoveCurrent(); Casts.Add(Caster,{Spell,Counter,Now,Now+Time/1000.,false});}
    if(Time>0 && !NextSwing) {FWowCombatEntry E; E.Source=Caster; E.Spell=Spell; E.Event=TEXT("SPELL_CAST_START"); RecordSpellCombat(MoveTemp(E));}
    CastFailures.Remove(Caster);
    if(!NextSwing) OnCastState.ExecuteIfBound(Caster,Spell,0,Counter);
    OnSpellStart.Broadcast(Caster,Spell,Flags,Time);
}
void FWowPacketHandler::SetLocalQueuedMeleeSpell(uint32 Spell,uint8 Counter)
{
    if(!Spell) Counter=0;
    if(LocalQueuedMeleeSpell==Spell && LocalQueuedMeleeCounter==Counter) return;
    LocalQueuedMeleeSpell=Spell;LocalQueuedMeleeCounter=Counter;
    OnActionStateChanged.ExecuteIfBound();
}
bool FWowPacketHandler::IsLocalCurrentSpell(uint32 Spell) const
{
    if(!Spell) return false;
    if(LocalQueuedMeleeSpell==Spell) return true;
    const auto* Definition=FDbcStore::Get().Spells().GetById(Spell);
    return LocalMeleeAttacking && Definition && Definition->Effect[0]==78; // SPELL_EFFECT_ATTACK
}
void FWowPacketHandler::SetLocalAutoRepeatSpell(uint32 Spell)
{
    if(LocalAutoRepeatSpell==Spell) return;
    if(LocalAutoRepeatSpell)
    {
        LocalAutoRepeatSpell=0;
        OnAttackModeChanged.ExecuteIfBound(true,false);
    }
    if(Spell)
    {
        LocalAutoRepeatSpell=Spell;
        OnAttackModeChanged.ExecuteIfBound(true,true);
    }
}

void FWowPacketHandler::HandleCancelAutoRepeat(FPacketReader& R)
{
    uint64 Caster=0;
    if(Guid(R,Caster) && !R.Remaining() && Caster && Caster==EntityManager.LocalPlayerGuid)
        SetLocalAutoRepeatSpell(0);
}

void FWowPacketHandler::TrackLocalSpellCooldownRequest(uint8 Counter, uint32 SpellId, uint64 ItemGuid, uint32 ItemId)
{
    const double SentAt = FPlatformTime::Seconds();
    PendingLocalSpellCooldowns.Add(Counter, {SpellId, SentAt, ItemGuid, ItemId});
    if (ItemGuid) return;
    if (IsSpellOnCooldown(SpellId)) return; // A known unavailable spell cannot predict another global cooldown.
    if (const auto* Spell = FDbcStore::Get().Spells().GetById(SpellId))
        if (StartGlobalSpellCooldown(*Spell, SentAt, Counter)) NotifySpellCooldownChanged(SpellId);
}

void FWowPacketHandler::StartLocalCastCooldown(const FWowSpellLaunch& Launch, const FSpellDbcEntry* Spell)
{
    constexpr uint32 CastFlagPending = 0x00000001;
    if (!Launch.CasterGuid || Launch.CasterGuid != EntityManager.LocalPlayerGuid || (Launch.CastFlags & CastFlagPending)) return;

    const auto* Request = PendingLocalSpellCooldowns.Find(Launch.Counter);
    if (!Request || Request->SpellId != Launch.SpellId ||
        (Launch.CastObjectGuid != Launch.CasterGuid && Launch.CastObjectGuid != Request->ItemGuid)) return;
    const double SentAt = Request->SentAt;
    const uint32 ItemId = Request->ItemId;
    PendingLocalSpellCooldowns.Remove(Launch.Counter);

    if (!Spell) return;
    const auto* Previous = SpellCooldowns.Find(Launch.SpellId);
    if (Previous && Previous->bServerAuthoritative && Previous->Duration == 0.0 && Previous->Start >= SentAt)
        return; // A targeted clear also cancels this cast's inferred category timer.

    constexpr uint32 CooldownOnEvent = 0x02000000;
    constexpr uint32 CategoryStartsOnEvent = 0x04;
    const uint32 CategoryFlags = FDbcStore::Get().Spells().GetCategoryFlags(Spell->Category);
    const bool bWaitForEvent = (Spell->Attributes & CooldownOnEvent) || (CategoryFlags & CategoryStartsOnEvent);
    if (ItemId)
    {
        const auto* Item = ItemTemplates.Find(ItemId);
        const bool bPotion = Item && Item->Class == 0 && Item->Subclass == 1;
        if (StoreEventCooldown(Launch.SpellId, ItemId, Launch.ReceivedAt, bWaitForEvent || bPotion, false))
            NotifySpellCooldownChanged(Launch.SpellId);
        return;
    }

    bool bChanged = StartGlobalSpellCooldown(*Spell, SentAt, Launch.Counter);

    constexpr uint32 Passive = 0x00000040;
    constexpr uint32 AutoRepeatRanged = 0x00000020;
    if ((Spell->Attributes & Passive) || (Spell->AttributesEx2 & AutoRepeatRanged))
    {
        if (bChanged) NotifySpellCooldownChanged(Launch.SpellId);
        return;
    }
    if (bWaitForEvent)
    {
        bChanged |= StoreEventCooldown(Launch.SpellId, 0, Launch.ReceivedAt, true, false);
        if (bChanged) NotifySpellCooldownChanged(Launch.SpellId);
        return;
    }

    constexpr uint32 CategoryScalesWithWeaponSpeed = 0x01;
    constexpr uint32 UsesRangedSlot = 0x00000002;
    constexpr uint32 DoNotResetCombatTimers = 0x00020000;
    const bool bUsesWeaponRecovery = (CategoryFlags & CategoryScalesWithWeaponSpeed) ||
        ((Spell->Attributes & UsesRangedSlot) && !(Spell->AttributesEx2 & DoNotResetCombatTimers));
    if (!bUsesWeaponRecovery)
    {
        const auto IsAuthoritative = [&](const FCooldownInfo* Timer)
        {
            return Timer && Timer->bServerAuthoritative && (Timer->Start >= SentAt || Timer->End() > Launch.ReceivedAt);
        };
        const double Recovery = Spell->RecoveryTime ? ApplySpellModifier(*Spell, ESpellModifierOp::Cooldown, Spell->RecoveryTime) : 0;
        const double CategoryRecovery = Spell->CategoryRecoveryTime
            ? ApplySpellModifier(*Spell, ESpellModifierOp::Cooldown, Spell->CategoryRecoveryTime) : 0;
        if (Recovery > 0 && !IsAuthoritative(Previous))
        {
            SpellCooldowns.Add(Launch.SpellId, {Launch.ReceivedAt, Recovery / 1000.0});
            bChanged = true;
        }
        if (Spell->Category && CategoryRecovery > 0)
        {
            auto& Timers = CategoryCooldowns.FindOrAdd(Spell->Category);
            if (!IsAuthoritative(Timers.Find(Launch.SpellId)))
            {
                Timers.Add(Launch.SpellId, {Launch.ReceivedAt, CategoryRecovery / 1000.0});
                bChanged = true;
            }
        }
    }
    if (bChanged) NotifySpellCooldownChanged(Launch.SpellId);
}

void FWowPacketHandler::HandleSpellGo(FPacketReader& R)
{
    uint64 Object=0,Caster=0,Target=0;
    if(!Guid(R,Object) || !Guid(R,Caster) || !R.CanRead(14)) return;
    FWowSpellLaunch Launch; Launch.CastObjectGuid=Object; Launch.CasterGuid=Caster;
    const uint8 Counter=R.ReadU8(); const uint32 Spell=R.ReadU32(),Flags=R.ReadU32(); Launch.Counter=Counter; Launch.SpellId=Spell; Launch.CastFlags=Flags; Launch.ServerTimeMs=R.ReadU32(); const uint8 Hits=R.ReadU8();
    if(!R.CanRead(int32(Hits)*8+1)) return; for(uint8 I=0;I<Hits;++I) {const uint64 Hit=R.ReadU64(); Launch.HitTargets.Add(Hit); if(!Target) Target=Hit;}
    const uint8 Misses=R.ReadU8(); TArray<FWowCombatEntry> Missed;
    const auto* Definition=FDbcStore::Get().Spells().GetById(Spell);
    for(uint8 I=0;I<Misses;++I)
    {
        if(!R.CanRead(9)) return; FWowCombatEntry E; E.Source=Caster; E.Destination=R.ReadU64(); E.Spell=Spell;
        const uint8 Reason=R.ReadU8(); const auto Miss=MissName(Reason); if(Miss.IsEmpty()) return;
        uint8 Reflect=0; if(Reason==11) {if(!R.CanRead(1)) return; Reflect=R.ReadU8(); if(Reflect && MissName(Reflect).IsEmpty()) return;}
        Launch.MissedTargets.Add({E.Destination,Reason,Reflect});
        E.Event=Definition && (Definition->AttributesEx3&0x8000)?TEXT("RANGE_MISSED"):TEXT("SPELL_MISSED"); E.Values={V::S(Miss)}; if(Reason==2 || Reason==5 || Reason==10) E.Values.Add(V::N(0)); Missed.Add(MoveTemp(E));
        if(Reflect)
        {
            auto Reflected=Missed.Last(); Reflected.Destination=Caster; Reflected.Values={V::S(MissName(Reflect))};
            if(Reflect==2 || Reflect==5 || Reflect==10) Reflected.Values.Add(V::N(0));
            Missed.Add(MoveTemp(Reflected));
        }
    }
    uint64 ExplicitTarget=0; if(!Targets(R,ExplicitTarget,&Launch) || !CastTail(R,Launch,true)) return; if(ExplicitTarget) Target=ExplicitTarget;
    ApplyCastResources(Launch, Definition, true);
    Launch.ExplicitTargetGuid=ExplicitTarget;
    if(Caster==EntityManager.LocalPlayerGuid && LocalQueuedMeleeSpell==Spell && LocalQueuedMeleeCounter==Counter)
        SetLocalQueuedMeleeSpell(0);
    // SPELL_ATTR2_AUTO_REPEAT distinguishes ranged auto attacks from ordinary shots.
    if(Caster && Caster==EntityManager.LocalPlayerGuid && Definition && (Definition->AttributesEx2&0x20))
        SetLocalAutoRepeatSpell(Spell);
    Launch.ReceivedAt=FPlatformTime::Seconds();
    if(RecentSpellLaunches.Num()>=256) for(auto It=RecentSpellLaunches.CreateIterator();It;++It) if(Launch.ReceivedAt-It.Value().ReceivedAt>5) It.RemoveCurrent();
    if(RecentSpellLaunches.Num()<256 || RecentSpellLaunches.Contains(Caster)) RecentSpellLaunches.Add(Caster,Launch);
    StartLocalCastCooldown(Launch, Definition);
    if (Definition && Caster == PetActionBar.PetGuid && !(Flags & 1u) && IsControlledSpellCastPending(Counter, Spell))
    {
        ControlledCastRequests.Remove(Counter);
        const uint32 CooldownMs = FMath::Max(Definition->RecoveryTime, Definition->CategoryRecoveryTime);
        if (CooldownMs)
        {
            PetActionBar.SpellCooldowns.Add(Spell, {Launch.ReceivedAt, CooldownMs / 1000.0});
            if (HasOrdinaryPetActionBar()) OnPetCooldownEvent.Broadcast();
            else NotifySpellCooldownChanged(Spell);
        }
    }
    const auto& Spells=FDbcStore::Get().Spells(); const bool HasCastTime=Definition && Spells.CastTime(Definition->CastingTimeIndex)>0;
    bool OpenLock=false; if(Definition) for(uint32 Effect:Definition->Effect) OpenLock|=Effect==33;
    if(!HasCastTime && !OpenLock) {FWowCombatEntry E; E.Source=Caster; E.Destination=Target; E.Spell=Spell; E.Event=TEXT("SPELL_CAST_SUCCESS"); RecordSpellCombat(MoveTemp(E));}
    for(auto& E:Missed) RecordSpellCombat(MoveTemp(E));
    const auto* Active=Casts.Find(Caster); const bool Stop=Active && Active->Spell==Spell && Active->Counter==Counter && !Active->Channel;
    if(Active && Active->Spell==Spell && Active->Counter==Counter) Casts.Remove(Caster);
    OnCastResult.ExecuteIfBound(Caster,Spell,Counter,true,0); OnCastState.ExecuteIfBound(Caster,Spell,1,Counter); OnSpellGo.Broadcast(Caster,Spell,Flags);
    OnSpellLaunch.Broadcast(Launch);
    if(Stop) OnCastState.ExecuteIfBound(Caster,Spell,8,Counter);
}
void FWowPacketHandler::HandleSpellFailure(FPacketReader& R)
{
    ReadSpellFailure(R, ECastFailurePacket::Failure);
}
void FWowPacketHandler::HandleSpellFailedOther(FPacketReader& R)
{
    ReadSpellFailure(R, ECastFailurePacket::FailedOther);
}
void FWowPacketHandler::ReadSpellFailure(FPacketReader& R, ECastFailurePacket Source)
{
    uint64 Caster=0;
    if (!Guid(R,Caster) || !Caster || R.Remaining()!=6) return;
    const uint8 Counter=R.ReadU8();
    const uint32 Spell=R.ReadU32();
    const uint8 Reason=R.ReadU8();
    HandleCastFailure(Caster,Spell,Counter,Reason,Source);
}
namespace
{
FIntPoint CastFailureWordRange(uint8 Reason)
{
    // Spell::WriteCastResultInfo on the paired 3.3.5a server.
    switch (Reason)
    {
        case 29: case 30: case 31: // Equipped item class and subclass mask
        case 55: case 150:        // Item count, skill rank
            return {2,2};
        case 54: case 100: case 101: case 102: // Ammo, reagent, area, focus
        case 147: case 172: case 181:          // Mechanic, custom error, fishing rank
            return {1,1};
        case 129: return {0,1}; // Item limit category, if set
        case 130: case 131: return {0,2}; // Totem categories or items
        default: return {0,0};
    }
}
}

const TCHAR* FWowPacketHandler::SpellFailureKey(uint8 Reason)
{
    static const TCHAR* Keys[] = {
#include "WowSpellFailureKeys.inl"
    };
    return Reason < UE_ARRAY_COUNT(Keys) ? Keys[Reason] : TEXT("SPELL_FAILED_ERROR");
}

namespace
{
const TCHAR* PetSpellFailureKey(uint8 Reason)
{
    switch (Reason)
    {
        case 1: return TEXT("ERR_PET_SPELL_AFFECTING_COMBAT");
        case 23: return TEXT("ERR_PET_SPELL_DEAD");
        case 56: return TEXT("ERR_PET_SPELL_NOPATH");
        case 57: return TEXT("ERR_PET_SPELL_NOT_BEHIND");
        case 97: return TEXT("ERR_PET_SPELL_OUT_OF_RANGE");
        case 103: return TEXT("ERR_PET_SPELL_ROOTED");
        case 109: return TEXT("ERR_PET_SPELL_TARGETS_DEAD");
        default: return FWowPacketHandler::SpellFailureKey(Reason);
    }
}
}
void FWowPacketHandler::HandleCastFailure(uint64 Caster,uint32 Spell,uint8 Counter,uint8 Reason,ECastFailurePacket Source,
    const FWowCastFailureArgs& Args, bool bOrdinaryPet, bool bControlledRequest)
{
    const bool bLocal = Caster && Caster == EntityManager.LocalPlayerGuid;
    const bool bVehicle = Caster && Caster == PetActionBar.PetGuid && HasControlledVehicleActionBar();
    const bool bPrivate = Source == ECastFailurePacket::Private;
    const bool bLocalRequest = bLocal && Spell && LocalCastRequests.FindRef(Counter) == Spell;
    const auto* PendingCooldown = bLocal ? PendingLocalSpellCooldowns.Find(Counter) : nullptr;
    const bool bMatchingCooldown = PendingCooldown && PendingCooldown->SpellId == Spell;
    const auto* Active = Casts.Find(Caster);
    const bool bMatchingCast = Active && Active->Spell == Spell && Active->Counter == Counter;
    const bool bCorrelated = bLocalRequest || bMatchingCooldown || bControlledRequest ||
        (bVehicle && IsControlledSpellCastPending(Counter, Spell)) || ((bLocal || bVehicle) && bMatchingCast);

    // A start or a locally issued request clears this record. An observer or an
    // untracked pet can reuse the same counter (often zero) without either boundary.
    const uint8 SourceBit = static_cast<uint8>(Source);
    auto* Failure = CastFailures.Find(Caster);
    const bool bSameAttempt = Failure && Failure->Spell == Spell && Failure->Counter == Counter &&
        (Failure->bCorrelated || !(Failure->Received & SourceBit));
    if (!bSameAttempt)
    {
        if (CastFailures.Num() >= 256) CastFailures.Reset();
        Failure = &CastFailures.Add(Caster, {Spell, Counter});
    }
    Failure->Received |= SourceBit;
    Failure->bCorrelated |= bCorrelated;
    Failure->bHiddenRequest |= bLocalRequest && HiddenFromCombatLog(FDbcStore::Get().Spells().GetById(Spell));

    // Public result zero can be the only failure packet for a caster. End the
    // cast once, but let a later private reason publish the missing diagnostic.
    Failure->bPrivateSuppressesMessage |= bPrivate && Reason == 27;
    const bool bMeaningfulReason = Reason != 0 && Reason != 27 && !Failure->bPrivateSuppressesMessage;
    const bool bNeedsPrivateDetails = (bLocal || bVehicle) && CastFailureWordRange(Reason).Y != 0;
    const bool bReport = bMeaningfulReason && !Failure->bReported && (bPrivate || !bNeedsPrivateDetails);
    const bool bDirect = bPrivate && bMeaningfulReason && !Failure->bDirectMessageReported &&
        (bOrdinaryPet || Failure->bHiddenRequest);
    Failure->bReported |= bReport;
    Failure->bDirectMessageReported |= bDirect;

    if (!bSameAttempt)
    {
        const bool bDifferentCast = Active && !bMatchingCast;
        const bool bDifferentQueue = bLocal && LocalQueuedMeleeSpell &&
            (LocalQueuedMeleeSpell != Spell || LocalQueuedMeleeCounter != Counter);
        if (bMatchingCast) Casts.Remove(Caster);
        if (bMatchingCooldown) PendingLocalSpellCooldowns.Remove(Counter);
        if (bLocal && GlobalSpellCooldown.IsSet() && GlobalSpellCooldown->SpellId == Spell &&
            GlobalSpellCooldown->RequestCounter.IsSet() && GlobalSpellCooldown->RequestCounter.GetValue() == Counter)
        {
            GlobalSpellCooldown.Reset();
            NotifySpellCooldownChanged(Spell);
        }
        if (bLocal && LocalQueuedMeleeSpell == Spell && LocalQueuedMeleeCounter == Counter)
            SetLocalQueuedMeleeSpell(0);
        if (bReport) RecordCastFailure(Caster, Spell, Reason, Args);
        OnCastResult.ExecuteIfBound(Caster, Spell, Counter, false, Reason);
        OnCastState.ExecuteIfBound(Caster, Spell, Reason == 40 ? 7 : 2, Counter);
        if (!bDifferentCast && !bDifferentQueue) OnSpellFailure.Broadcast(Caster, Spell, Reason);
    }
    else if (bReport)
        RecordCastFailure(Caster, Spell, Reason, Args);

    if (bDirect)
    {
        FWowCombatEntry Message;
        Message.Source = Caster;
        Message.Spell = Spell;
        Message.CastFailureArgs = Args;
        Message.Values = {V::L(bOrdinaryPet ? PetSpellFailureKey(Reason) : SpellFailureKey(Reason))};
        OnDirectCastFailureMessage.ExecuteIfBound(Message);
    }
}
void FWowPacketHandler::RecordCastFailure(uint64 Caster,uint32 Spell,uint8 Reason,const FWowCastFailureArgs& Args)
{
    if(Reason && Reason!=27) {FWowCombatEntry E; E.CastFailureArgs=Args; E.Source=Caster; E.Spell=Spell; E.Event=TEXT("SPELL_CAST_FAILED"); E.Values={V::L(SpellFailureKey(Reason))}; RecordSpellCombat(MoveTemp(E));}
}
void FWowPacketHandler::HandleAttackerStateUpdate(FPacketReader& R)
{
    if(!R.CanRead(4)) return;
    const uint32 Hit=R.ReadU32(); FWowCombatEntry E;
    if(!Guid(R,E.Source) || !Guid(R,E.Destination) || !R.CanRead(9)) return;
    const uint32 Damage=R.ReadU32(),Overkill=R.ReadU32(); const uint8 Count=R.ReadU8();
    if(!Count || Count>2 || !R.CanRead(Count*12)) return;
    uint32 School=0,FirstSchool=0,Absorb=0,Resist=0,Blocked=0;
    for(uint8 I=0;I<Count;++I)
    {
        const uint32 Mask=R.ReadU32();
        if (!I) FirstSchool=Mask;
        School|=Mask;
        R.ReadFloat(); R.ReadU32();
    }
    if(Hit&0x60) { if(!R.CanRead(Count*4)) return; for(uint8 I=0;I<Count;++I) Absorb+=R.ReadU32(); }
    if(Hit&0x180) { if(!R.CanRead(Count*4)) return; for(uint8 I=0;I<Count;++I) Resist+=R.ReadU32(); }
    if(!R.CanRead(9)) return;
    const uint8 State=R.ReadU8(); R.ReadU32(); R.ReadU32();
    if(Hit&0x2000) { if(!R.CanRead(4)) return; Blocked=R.ReadU32(); }
    if(Hit&0x800000) { if(!R.CanRead(4)) return; R.ReadU32(); }
    if(Hit&1) { if(!R.CanRead(48)) return; R.Pos+=48; }
    if(R.Remaining()) return;
    if (State <= uint8(FWowUnitCombat::EAction::Deflect) && Damage <= uint32(MAX_int32))
    {
        E.UnitCombat = FWowUnitCombat{FWowUnitCombat::EAction(State), int32(Damage), FirstSchool, Hit};
    }
    FString Miss;
    if(Hit&0x10) Miss=TEXT("MISS");
    else if(State==2) Miss=TEXT("DODGE"); else if(State==3) Miss=TEXT("PARRY");
    else if(State==6) Miss=TEXT("EVADE"); else if(State==7) Miss=TEXT("IMMUNE"); else if(State==8) Miss=TEXT("DEFLECT");
    else if(!Damage && Absorb) Miss=TEXT("ABSORB"); else if(!Damage && Resist) Miss=TEXT("RESIST"); else if(!Damage && Blocked) Miss=TEXT("BLOCK");
    if(!Miss.IsEmpty()) { E.Event=TEXT("SWING_MISSED"); E.Values={V::S(Miss)}; if(Miss==TEXT("ABSORB") || Miss==TEXT("RESIST") || Miss==TEXT("BLOCK")) E.Values.Add(V::N(Miss==TEXT("ABSORB")?Absorb:Miss==TEXT("RESIST")?Resist:Blocked)); }
    else { E.Event=TEXT("SWING_DAMAGE"); E.Values={V::N(Damage),V::N(Overkill),V::N(School?School:1),V::Optional(Resist),V::Optional(Blocked),V::Optional(Absorb),V::B((Hit&0x200)!=0),V::B((Hit&0x10000)!=0),V::B((Hit&0x20000)!=0)}; }
    const uint64 Source=E.Source,Destination=E.Destination;
    if (Source == EntityManager.LocalPlayerGuid) LocalSwingError=0;
    RecordCombat(MoveTemp(E));
    OnAttackerStateUpdate.Broadcast(Source,Destination,Hit,Damage);
}
void FWowPacketHandler::HandleSpellDamageLog(FPacketReader& R)
{
    FWowCombatEntry E;
    if(!Guid(R,E.Destination) || !Guid(R,E.Source) || !R.CanRead(32)) return;
    E.Spell=R.ReadU32(); const uint32 Damage=R.ReadU32(),Overkill=R.ReadU32(); E.School=R.ReadU8();
    const uint32 Absorb=R.ReadU32(),Resist=R.ReadU32(); const bool Periodic=R.ReadU8()!=0; R.ReadU8(); const uint32 Blocked=R.ReadU32(),Hit=R.ReadU32(); R.ReadU8();
    if(R.Remaining()) return;
    if((Hit&0x10) && !(Hit&8)) E.Source=E.Destination;
    SpellDamage(E,Damage,Overkill,E.School,Absorb,Resist,Blocked,(Hit&2)!=0,Periodic,(Hit&8)!=0);
    const auto* Spell = FDbcStore::Get().Spells().GetById(E.Spell);
    if (Spell && !(Spell->Attributes & 0x100) && Damage <= uint32(MAX_int32))
    {
        const uint32 Flags = ((Hit & 2) ? 0x200u : 0u) | (Absorb ? 0x20u : 0u) |
            (Blocked ? 0x2000u : 0u) | (Resist ? 0x80u : 0u);
        E.UnitCombat = FWowUnitCombat{FWowUnitCombat::EAction::Wound, int32(Damage), E.School, Flags};
    }
    if(!E.Event.IsEmpty()) RecordSpellCombat(MoveTemp(E));
}
void FWowPacketHandler::HandleSpellHealLog(FPacketReader& R)
{
    FWowCombatEntry E;
    if(!Guid(R,E.Destination) || !Guid(R,E.Source) || !R.CanRead(18)) return;
    E.Spell=R.ReadU32(); const uint32 Amount=R.ReadU32(),Overheal=R.ReadU32(),Absorb=R.ReadU32(); const bool Critical=R.ReadU8()!=0; R.ReadU8();
    const auto* Spell=FDbcStore::Get().Spells().GetById(E.Spell);
    E.Event=Spell && (Spell->AttributesEx3&0x2000000)?TEXT("SPELL_PERIODIC_HEAL"):TEXT("SPELL_HEAL"); E.Values={V::N(Amount),V::N(Overheal),V::N(Absorb),V::B(Critical)};
    if (Spell && !(Spell->Attributes & 0x100) && Amount > 0 && Amount <= uint32(MAX_int32))
    {
        E.UnitCombat = FWowUnitCombat{FWowUnitCombat::EAction::Heal, int32(Amount), 1, Critical ? 0x200u : 0u};
    }
    if(!R.Remaining() && (Amount || Overheal || Absorb)) RecordSpellCombat(MoveTemp(E));
}

void FWowPacketHandler::HandleCombatPacket(uint32 Opcode,FPacketReader& R)
{
    FWowCombatEntry Base; TArray<FWowCombatEntry> Entries;
    const auto Push=[&](const FString& Event){Base.Event=Event; Entries.Add(Base);};
    if(Opcode==0x01E2)
    {
        uint64 Caster=0; if(!Guid(R,Caster) || R.Remaining()!=4) return;
        const uint32 Delay=R.ReadU32(); auto* Cast=Casts.Find(Caster);
        if(!Cast || Cast->Channel || Delay>60000) return;
        Cast->Ends+=Delay/1000.; OnCastState.ExecuteIfBound(Caster,Cast->Spell,9,Cast->Counter); return;
    }
    if(Opcode==0x0139 || Opcode==0x013A)
    {
        uint64 Caster=0; if(!Guid(R,Caster) || !R.CanRead(Opcode==0x0139?8:4)) return;
        const uint32 Spell=Opcode==0x0139?R.ReadU32():(Casts.Find(Caster)?Casts[Caster].Spell:0); const uint32 Duration=R.ReadU32(); if(R.Remaining()) return;
        const auto* Old=Casts.Find(Caster); const auto* Launch=RecentSpellLaunches.Find(Caster);
        const uint8 Counter=Old?Old->Counter:Launch && Launch->SpellId==Spell && FPlatformTime::Seconds()-Launch->ReceivedAt<5?Launch->Counter:0;
        const double Started=Old?Old->Started:FPlatformTime::Seconds();
        if(!Duration) Casts.Remove(Caster);
        else if(Spell) {const double Now=FPlatformTime::Seconds(); Casts.Add(Caster,{Spell,Counter,Started,Now+Duration/1000.,true});}
        OnCastState.ExecuteIfBound(Caster,Spell,!Duration?5:Opcode==0x139?3:4,Counter); return;
    }
    else if(Opcode==0x0032)
    {
        uint64 Owner=0; if(!Guid(R,Base.Destination) || !Guid(R,Base.Source) || !Guid(R,Owner) || !R.CanRead(8)) return;
        const int32 Damage=int32(R.ReadU32()); Base.Spell=R.ReadU32(); const auto* Spell=FDbcStore::Get().Spells().GetById(Base.Spell); const uint32 School=Spell?Spell->SchoolMask:1;
        if(Damage>0) {Base.Values={V::N(Damage),V::N(0),V::N(School),V::Nil(),V::Nil(),V::Nil(),V::B(false),V::B(false),V::B(false)}; Push(TEXT("SPELL_BUILDING_DAMAGE"));}
        else {Base.Values={V::N(-int64(Damage)),V::N(0),V::N(0),V::B(false)}; Push(TEXT("SPELL_BUILDING_HEAL"));}
    }
    else if(Opcode==WowOpcode::SMSG_CAST_FAILED || Opcode==WowOpcode::SMSG_PET_CAST_FAILED)
    {
        if(!R.CanRead(6)) return; const uint8 Counter=R.ReadU8(); const uint32 Spell=R.ReadU32(); const uint8 Reason=R.ReadU8();
        const FIntPoint Range = CastFailureWordRange(Reason);
        if ((R.Remaining() % 4) || R.Remaining() < 4 * Range.X || R.Remaining() > 4 * Range.Y) return;
        FWowCastFailureArgs Args;
        Args.Count = R.Remaining() / 4;
        if (Args.Count > 0) Args.First = R.ReadU32();
        if (Args.Count > 1) Args.Second = R.ReadU32();
        uint64 Caster = EntityManager.LocalPlayerGuid;
        bool bOrdinaryPet = false;
        bool bControlledRequest = false;
        if (Opcode == WowOpcode::SMSG_PET_CAST_FAILED)
        {
            if (IsControlledSpellCastPending(Counter, Spell))
            {
                bControlledRequest = true;
                ControlledCastRequests.Remove(Counter);
                bOrdinaryPet = HasOrdinaryPetActionBar();
            }
            else
            {
                // PET_ACTION does not provide a cast counter. The private result has no caster GUID.
                if (Counter || !Spell || !HasOrdinaryPetActionBar()) return;
                if (!PetActionBar.KnownSpells.Contains(Spell) && !PetActionBar.ActionSlots.ContainsByPredicate(
                    [Spell](const FWowPetActionSlot& Slot) { return Slot.IsSpell() && Slot.ActionId == Spell; })) return;
                bOrdinaryPet = true;
            }
            Caster = PetActionBar.PetGuid;
        }
        HandleCastFailure(Caster, Spell, Counter, Reason, ECastFailurePacket::Private, Args, bOrdinaryPet, bControlledRequest);
        return;
    }
    else if(Opcode==0x024E) // periodic aura log; every effect is validated before publishing any
    {
        if(!Guid(R,Base.Destination) || !Guid(R,Base.Source) || !R.CanRead(8)) return;
        Base.Spell=R.ReadU32(); const uint32 Count=R.ReadU32(); if(!Count || Count>64) return;
        for(uint32 I=0;I<Count;++I)
        {
            if(!R.CanRead(4)) return; const uint32 Type=R.ReadU32(); auto E=Base;
            if(Type==3 || Type==89)
            {if(!R.CanRead(21)) return; const uint32 Amount=R.ReadU32(),Over=R.ReadU32(),School=R.ReadU32(),Absorb=R.ReadU32(),Resist=R.ReadU32(); const bool Critical=R.ReadU8()!=0; SpellDamage(E,Amount,Over,School,Absorb,Resist,0,Critical,true);}
            else if(Type==8 || Type==20)
            {if(!R.CanRead(13)) return; E.Event=TEXT("SPELL_PERIODIC_HEAL"); const uint32 Amount=R.ReadU32(),Over=R.ReadU32(),Absorb=R.ReadU32(); E.Values={V::N(Amount),V::N(Over),V::N(Absorb),V::B(R.ReadU8()!=0)}; if(!Amount && !Over && !Absorb) continue;}
            else if(Type==21 || Type==24 || Type==64)
            {if(!R.CanRead(Type==64?12:8)) return; const uint32 Power=R.ReadU32(),Amount=R.ReadU32(); E.Event=TEXT("SPELL_PERIODIC_ENERGIZE"); E.Values={V::N(Amount/PowerMod(Power)),V::N(Power)}; if(Type==64) {const float Multiplier=R.ReadFloat(); if(!FMath::IsFinite(Multiplier) || Multiplier<0) return; if(Power==4 || !Amount) continue; PowerDrain(E,Amount,Power,Multiplier,true);} if(!Amount) continue;}
            else return;
            if(!E.Event.IsEmpty()) Entries.Add(MoveTemp(E));
        }
    }
    else if(Opcode==0x0151)
    {
        if(!Guid(R,Base.Destination) || !Guid(R,Base.Source) || !R.CanRead(12)) return;
        Base.Spell=R.ReadU32(); const uint32 Power=R.ReadU32(),Amount=R.ReadU32(); Base.Values={V::N(Amount/PowerMod(Power)),V::N(Power)};
        const auto* Spell=FDbcStore::Get().Spells().GetById(Base.Spell); if(Amount) Push(Spell && (Spell->AttributesEx3&0x2000000)?TEXT("SPELL_PERIODIC_ENERGIZE"):TEXT("SPELL_ENERGIZE"));
    }
    else if(Opcode==0x024B)
    {
        if(!R.CanRead(17)) return; Base.Spell=R.ReadU32(); Base.Source=R.ReadU64(); const bool Debug=R.ReadU8()!=0; const uint32 Count=R.ReadU32(); if(Count>256 || R.Remaining()!=int64(Count)*(Debug?17:9)) return;
        for(uint32 I=0;I<Count;++I)
        {
            Base.Destination=R.ReadU64(); const auto Miss=MissName(R.ReadU8()); if(Miss.IsEmpty()) return;
            if(Debug) {R.ReadFloat(); R.ReadFloat(); continue;} // diagnostic rolls do not create combat entries
            Base.Values={V::S(Miss)}; if(Miss==TEXT("ABSORB") || Miss==TEXT("BLOCK") || Miss==TEXT("RESIST")) Base.Values.Add(V::N(0)); Push(TEXT("DAMAGE_SHIELD_MISSED"));
        }
    }
    else if(Opcode==0x014F || Opcode==0x027B || Opcode==0x0333)
    {
        if(!Guid(R,Base.Destination) || !Guid(R,Base.Source) || !R.CanRead(9)) return;
        Base.Spell=R.ReadU32(); R.ReadU8(); const uint32 Count=R.ReadU32(); if(Count>256 || R.Remaining()!=int64(Count)*5) return;
        for(uint32 I=0;I<Count;++I)
        {
            const uint32 Removed=R.ReadU32(); const bool Harmful=R.ReadU8()!=0; Base.Values.Reset(); auto E=Base;
            if(Opcode==0x014F) {E.Spell=Removed; E.Event=Base.Spell?TEXT("SPELL_AURA_BROKEN_SPELL"):TEXT("SPELL_AURA_BROKEN"); if(Base.Spell) ExtraSpell(E,Base.Spell);}
            else {E.Event=Opcode==0x0333?TEXT("SPELL_STOLEN"):TEXT("SPELL_DISPEL"); ExtraSpell(E,Removed);}
            E.Values.Add(V::S(Harmful?TEXT("DEBUFF"):TEXT("BUFF"))); Entries.Add(MoveTemp(E));
        }
    }
    else if(Opcode==0x0262)
    {
        if(!R.CanRead(24) || (R.Remaining()-20)%4) return; Base.Source=R.ReadU64(); Base.Destination=R.ReadU64(); Base.Spell=R.ReadU32();
        while(R.CanRead(4)) {auto E=Base; E.Event=TEXT("SPELL_DISPEL_FAILED"); ExtraSpell(E,R.ReadU32()); Entries.Add(MoveTemp(E));}
    }
    else if(Opcode==0x0260 || Opcode==0x0263)
    {
        if(!R.CanRead(21)) return; Base.Source=R.ReadU64(); Base.Destination=R.ReadU64(); Base.Spell=R.ReadU32(); const bool Debug=R.ReadU8()!=0; Base.Values={V::S(Opcode==0x0260?TEXT("RESIST"):TEXT("IMMUNE"))}; if(Opcode==0x0260) Base.Values.Add(V::N(0)); Push(Opcode==0x0260?TEXT("SPELL_MISSED"):Debug?TEXT("SPELL_PERIODIC_MISSED"):TEXT("DAMAGE_SHIELD_MISSED"));
    }
    else if(Opcode==0x024F)
    {
        if(!R.CanRead(32)) return; Base.Source=R.ReadU64(); Base.Destination=R.ReadU64(); Base.Spell=R.ReadU32(); const uint32 Amount=R.ReadU32(),Over=R.ReadU32(),School=R.ReadU32(); Base.School=School;
        Base.Values={V::N(Amount),V::N(Over),V::N(School),V::Nil(),V::Nil(),V::Nil(),V::B(false),V::B(false),V::B(false)}; Push(TEXT("DAMAGE_SHIELD"));
    }
    else if(Opcode==0x01F5 || Opcode==0x032F)
    {
        if(!R.CanRead(Opcode==0x01F5?16:20)) return; Base.Source=R.ReadU64(); Base.Destination=R.ReadU64(); if(Opcode==0x032F) Base.Spell=R.ReadU32(); Push(Opcode==0x01F5?TEXT("PARTY_KILL"):TEXT("SPELL_INSTAKILL"));
    }
    else if(Opcode==0x01D7)
    {
        if(!Guid(R,Base.Destination) || !Guid(R,Base.Source) || !R.CanRead(8)) return; const uint32 Item=R.ReadU32(),Enchant=R.ReadU32(); const auto* Row=FDbcStore::Get().ItemUi().Enchant(Enchant); if(!Row || (Row->Flags&2)) return;
        const auto* Template=ItemTemplates.Find(Item); Base.Values={V::S(Row->Name),V::N(Item),V::S(Template?Template->Name:FString::FromInt(Item))}; Push(Base.Source?TEXT("ENCHANT_APPLIED"):TEXT("ENCHANT_REMOVED"));
    }
    else if(Opcode==0x024C)
    {
        if(!Guid(R,Base.Source) || !R.CanRead(8)) return; Base.Spell=R.ReadU32(); const uint32 Count=R.ReadU32(); if(!Count || Count>32) return;
        for(uint32 I=0;I<Count;++I)
        {
            if(!R.CanRead(8)) return; const uint32 Effect=R.ReadU32(),Targets=R.ReadU32(); if(Targets>256) return;
            for(uint32 J=0;J<Targets;++J)
            {
                auto E=Base;
                if(Effect==24 || Effect==59 || Effect==101 || Effect==157) {if(!R.CanRead(4)) return; R.ReadU32(); continue;} // trade-skill/item messages are not combat events
                if(!Guid(R,E.Destination)) return;
                switch(Effect)
                {
                case 8: case 62: {if(!R.CanRead(12)) return; const uint32 Amount=R.ReadU32(),Power=R.ReadU32(); const float Multiplier=R.ReadFloat(); if(!FMath::IsFinite(Multiplier) || Multiplier<0) return; if(Power==4 || !Amount) continue; const auto* Spell=FDbcStore::Get().Spells().GetById(E.Spell); PowerDrain(E,Amount,Power,Multiplier,Spell && (Spell->AttributesEx3&0x2000000)); break;}
                case 18: case 113: E.Event=TEXT("SPELL_RESURRECT"); break;
                case 19: {if(!R.CanRead(4)) return; const uint32 Amount=R.ReadU32(); if(!Amount) continue; E.Event=TEXT("SPELL_EXTRA_ATTACKS"); E.Values={V::N(Amount)}; break;}
                case 28: case 56: case 104:
                case 50: case 76: case 81: case 83: case 105: case 106: case 107:
                    E.Event=((E.Destination>>32)&0xF0F00000)==0xF0100000?TEXT("SPELL_CREATE"):TEXT("SPELL_SUMMON"); break;
                case 68: if(!R.CanRead(4)) return; E.Event=TEXT("SPELL_INTERRUPT"); ExtraSpell(E,R.ReadU32()); break;
                case 111: {if(!R.CanRead(8)) return; const int32 Item=int32(R.ReadU32()),Slot=int32(R.ReadU32()); E.Event=Item==-1 && Slot==-1?TEXT("SPELL_DURABILITY_DAMAGE_ALL"):TEXT("SPELL_DURABILITY_DAMAGE"); if(E.Event==TEXT("SPELL_DURABILITY_DAMAGE")) {const auto* Template=ItemTemplates.Find(Item); E.Values={V::N(Item),V::S(Template?Template->Name:FString::FromInt(Item))};} break;}
                case 33: case 102: continue; // open-lock and dismiss-pet have no combat-log row
                default: return; // unknown record length: preserve history rather than desynchronize
                }
                Entries.Add(MoveTemp(E));
            }
        }
    }
    if(R.Remaining()) return;
    for(auto& E:Entries) {if(E.Spell) RecordSpellCombat(MoveTemp(E)); else RecordCombat(MoveTemp(E));}
}

void FWowPacketHandler::HandleAuraUpdate(FPacketReader& R) {uint64 Target=0; if(Guid(R,Target)) HandleAuraRecords(R,Target);}

void FWowPacketHandler::HandleComboPointsUpdate(FPacketReader& R)
{
    uint64 TargetGuid = 0;
    if (!Guid(R, TargetGuid) || R.Remaining() != 1)
    {
        return;
    }

    ComboTargetGuid = TargetGuid;
    ComboPoints = R.ReadU8();
    OnComboPointsUpdated.Broadcast();
}
void FWowPacketHandler::HandleAuraUpdateAll(FPacketReader& R) {uint64 Target=0; if(Guid(R,Target)) HandleAuraRecords(R,Target,true);}
void FWowPacketHandler::HandleAuraRecords(FPacketReader& R,uint64 TargetGuid,bool All)
{
    auto* Entity=EntityManager.Find(TargetGuid); if(!Entity) return;
    const auto Previous=Entity->Auras; auto Next=Previous; if(All) for(auto& Aura:Next) Aura=FAuraInfo();
    TSet<uint8> Slots;
    while(R.Remaining())
    {
        if(!R.CanRead(5)) return; const uint8 Slot=R.ReadU8(); const uint32 Id=R.ReadU32();
        if(!Next.IsValidIndex(Slot) || Slots.Contains(Slot)) return; Slots.Add(Slot);
        FAuraInfo Aura; Aura.SpellId=Id;
        if(Id)
        {
            if(!R.CanRead(3)) return; Aura.Flags=R.ReadU8(); Aura.Level=R.ReadU8(); Aura.Charges=R.ReadU8();
            if(Aura.Flags&0x08) Aura.CasterGuid=TargetGuid; else if(!Guid(R,Aura.CasterGuid)) return;
            if(Aura.Flags&0x20) {if(!R.CanRead(8)) return; Aura.DurationMs=R.ReadU32(); Aura.RemainingMs=R.ReadU32();}
            Aura.bActive=true; Aura.UpdatedAt=FPlatformTime::Seconds();
        }
        Next[Slot]=Aura;
    }
    Entity->Auras = MoveTemp(Next);
    if (Stable.Guid == TargetGuid && TargetGuid == EntityManager.LocalPlayerGuid
        && HasOpenStableAura(Previous) && !HasOpenStableAura(Entity->Auras))
    {
        CloseStable();
    }
    RecordAuraChanges(TargetGuid, Previous, All);
    OnUnitAuraUpdate.Broadcast(TargetGuid);
}
void FWowPacketHandler::RecordAuraChanges(uint64 Target,const TArray<FAuraInfo>& Previous,bool Initial)
{
    const auto* Entity=EntityManager.Find(Target); if(!Entity || Initial) return;
    const auto Emit=[&](const FAuraInfo& Aura,const TCHAR* Event,bool Dose=false)
    {
        const auto* Spell=FDbcStore::Get().Spells().GetById(Aura.SpellId);
        if(Spell && ((Spell->Attributes&0x40) || (Spell->AttributesEx6&0x400))) return;
        FWowCombatEntry E; E.Source=Aura.CasterGuid; E.Destination=Target; E.Spell=Aura.SpellId; E.Event=Event;
        E.Values.Add(V::S(Aura.Flags&0x80?TEXT("DEBUFF"):TEXT("BUFF"))); if(Dose) E.Values.Add(V::N(Aura.Charges)); RecordSpellCombat(MoveTemp(E));
    };
    for(int32 I=0;I<Previous.Num() && I<Entity->Auras.Num();++I)
    {
        const auto& Old=Previous[I]; const auto& Current=Entity->Auras[I]; const bool Same=Old.bActive && Current.bActive && Old.SpellId==Current.SpellId && Old.CasterGuid==Current.CasterGuid;
        if(Same)
        {
            const auto* Spell=FDbcStore::Get().Spells().GetById(Current.SpellId);
            if(Current.Charges!=Old.Charges && (!Spell || Spell->StackAmount>1)) Emit(Current,Current.Charges>Old.Charges?TEXT("SPELL_AURA_APPLIED_DOSE"):TEXT("SPELL_AURA_REMOVED_DOSE"),true);
            else if(Current.UpdatedAt!=Old.UpdatedAt) Emit(Current,TEXT("SPELL_AURA_REFRESH"));
        }
        else
        {
            if(Old.bActive && Entity->GetHealth()>0) Emit(Old,TEXT("SPELL_AURA_REMOVED"));
            if(Current.bActive) Emit(Current,TEXT("SPELL_AURA_APPLIED"));
        }
    }
}
