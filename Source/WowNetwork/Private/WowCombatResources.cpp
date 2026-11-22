#include "WowPacketHandler.h"
#include "Formats/Dbc/DbcStore.h"

void FWowPacketHandler::ResetLocalCombatResources()
{
    LocalSwingError = 0;
    ClientControlOrders.Reset();
    ActiveMoverOverride.Reset();
    NextSwingErrorAt = 0;
    RuneCount = MaxRunes;
    for (int32 Slot = 0; Slot < MaxRunes; ++Slot)
    {
        Runes[Slot] = {};
        Runes[Slot].Type = uint8(Slot / 2);
    }
}

void FWowPacketHandler::HandleMeleeRangeError(FPacketReader& Reader)
{
    if (Reader.Remaining() || !EntityManager.LocalPlayerGuid) return;
    LocalSwingError = WowOpcode::SMSG_ATTACKSWING_NOTINRANGE;
    NextSwingErrorAt = 0;
}

void FWowPacketHandler::HandleMeleeFacingError(FPacketReader& Reader)
{
    if (Reader.Remaining() || !EntityManager.LocalPlayerGuid) return;
    LocalSwingError = WowOpcode::SMSG_ATTACKSWING_BADFACING;
    NextSwingErrorAt = 0;
}

const char* FWowPacketHandler::PollMeleeSwingError(double Now)
{
    if (!LocalSwingError || !LocalMeleeAttacking || Now < NextSwingErrorAt) return nullptr;
    NextSwingErrorAt = Now + 4.0;
    return LocalSwingError == WowOpcode::SMSG_ATTACKSWING_NOTINRANGE ? "ERR_BADATTACKPOS" : "ERR_BADATTACKFACING";
}

double FWowPacketHandler::GetRuneDuration(int32 Slot) const
{
    const auto* Player = EntityManager.GetLocalPlayer();
    if (!Player || Slot < 0 || Slot >= RuneCount) return 0;
    const float Rate = Player->GetFieldFloat(PlayerField::RUNE_REGEN_1 + Runes[Slot].Type);
    return FMath::IsFinite(Rate) && Rate > 0.01f ? 1.0 / Rate : 0;
}

bool FWowPacketHandler::HasSpellPower(const FWowUnitEntity& Caster, uint32 SpellId) const
{
    const auto& Spells = FDbcStore::Get().Spells();
    const auto* Spell = Spells.GetById(SpellId);
    if (!Spell || SpellId == 6603) return true;
    if (Spell->PowerType != 5)
    {
        return Spell->PowerType > 6 || Caster.GetPower(Spell->PowerType)
            >= ApplySpellModifier(*Spell, ESpellModifierOp::Cost, Spell->ManaCost);
    }
    if (&Caster != EntityManager.GetLocalPlayer()) return false;

    const auto* RuneCost = Spells.GetRuneCost(Spell->RuneCostId);
    if (!RuneCost) return true;
    const double Percent = ApplySpellModifier(*Spell, ESpellModifierOp::Cost, 100.0);
    if (Percent <= 0.0) return true;

    int32 Ready[4] = {};
    for (int32 Slot = 0; Slot < RuneCount; ++Slot)
        if (!Runes[Slot].Started) ++Ready[Runes[Slot].Type];

    // Stock rune eligibility applies increases to each whole-rune requirement.
    const double Scale = FMath::Max(Percent, 100.0) / 100.0;
    const uint32 Cost[] = {RuneCost->Blood, RuneCost->Unholy, RuneCost->Frost};
    double Missing = 0.0;
    for (int32 Type = 0; Type < UE_ARRAY_COUNT(Cost); ++Type)
        Missing += FMath::Max(0.0, FMath::FloorToDouble(Cost[Type] * Scale) - Ready[Type]);
    return Missing <= Ready[3];
}

void FWowPacketHandler::ApplyRuneProgress(int32 Slot, uint8 Progress, double Now)
{
    FRuneSlot& Rune = Runes[Slot];
    Rune.Duration = GetRuneDuration(Slot);
    const double Fraction = Progress / 255.0;
    // Wrath backdates the last-use timestamp against the base ten-second rune cooldown.
    Rune.Started = Now - 10.0 * Fraction;
    Rune.Deadline = Now + Rune.Duration * (1.0 - Fraction);
    OnRunePowerChanged.Broadcast(Slot + 1, false);
}

void FWowPacketHandler::UpdateRuneTimers(double Now)
{
    for (int32 Slot = 0; Slot < RuneCount; ++Slot)
    {
        auto& Rune = Runes[Slot];
        if (!Rune.Started) continue;
        const double Duration = GetRuneDuration(Slot);
        if (Duration != Rune.Duration && Duration > 0 && Rune.Duration > 0)
        {
            const double Remaining = FMath::Clamp((Rune.Deadline - Now) / Rune.Duration, 0., 1.);
            Rune.Started = Now - (1.0 - Remaining) * Duration;
            Rune.Deadline = Now + Remaining * Duration;
            Rune.Duration = Duration;
        }
        if (Now < Rune.Deadline) continue;
        Rune.Started = Rune.Deadline = 0;
        OnRunePowerChanged.Broadcast(Slot + 1, true);
    }
}

void FWowPacketHandler::ApplyCastResources(const FWowSpellLaunch& Cast, const FSpellDbcEntry* Definition, bool bLaunched)
{
    if (!Cast.PowerRemaining.IsSet()) return;
    auto* Unit = EntityManager.FindUnit(Cast.CasterGuid);
    if (!Unit || (!bLaunched && (Unit->GetUnitFlags2() & 0x100))) return;
    if ((Cast.CastFlags & 0x200000) && Cast.CasterGuid == EntityManager.LocalPlayerGuid
        && (!Definition || Definition->PowerType == 5))
    {
        const double Now = FPlatformTime::Seconds();
        for (int32 Slot = 0; Slot < RuneCount; ++Slot)
        {
            const uint8 Bit = 1 << Slot;
            FRuneSlot& Rune = Runes[Slot];
            if (Cast.RunesAfter & Bit)
            {
                if (!Rune.Started) continue;
                Rune.Started = Rune.Deadline = 0;
                OnRunePowerChanged.Broadcast(Slot + 1, true);
            }
            else if ((Cast.RunesBefore & Bit) && !Rune.Started)
                ApplyRuneProgress(Slot, Cast.RuneProgress[Slot], Now);
        }
    }
    if (!Definition || Definition->PowerType == 5 || (Unit->GetUnitFlags2() & 0x100)) return;
    if (Definition->PowerType > 6 && Definition->PowerType != 0xFFFFFFFEu) return;
    const uint16 Field = Definition->PowerType <= 6 ? UnitField::POWER1 + Definition->PowerType : UnitField::HEALTH;
    if (Unit->GetField(Field) == Cast.PowerRemaining.GetValue()) return;
    Unit->SetField(Field, Cast.PowerRemaining.GetValue());
    EntityManager.OnEntityUpdated.Broadcast(*Unit);
}

void FWowPacketHandler::HandleConvertRune(FPacketReader& Reader)
{
    if (!EntityManager.LocalPlayerGuid || Reader.Remaining() != 2) return;
    const uint8 Slot = Reader.ReadU8(), Type = Reader.ReadU8();
    if (Slot >= RuneCount || Type > 3) return;
    Runes[Slot].Type = Type;
    OnRuneTypeChanged.Broadcast(Slot + 1);
}

void FWowPacketHandler::HandleResyncRunes(FPacketReader& Reader)
{
    if (!EntityManager.LocalPlayerGuid || !Reader.CanRead(4)) return;
    const uint32 Count = Reader.ReadU32();
    if (Count > MaxRunes || Reader.Remaining() != int32(Count * 2)) return;
    for (uint32 Slot = 0; Slot < Count; ++Slot)
        if (Reader.Data[Reader.Pos + Slot * 2] > 3) return;
    RuneCount = uint8(Count);
    const double Now = FPlatformTime::Seconds();
    for (int32 Slot = 0; Slot < RuneCount; ++Slot)
    {
        Runes[Slot].Type = Reader.ReadU8();
        ApplyRuneProgress(Slot, Reader.ReadU8(), Now);
    }
    UpdateRuneTimers(Now);
}

void FWowPacketHandler::HandleAddRunePower(FPacketReader& Reader)
{
    if (!EntityManager.LocalPlayerGuid || Reader.Remaining() != 4) return;
    const uint32 Mask = Reader.ReadU32();
    const double Now = FPlatformTime::Seconds();
    for (int32 Slot = 0; Slot < RuneCount; ++Slot)
        if ((Mask & (1u << Slot)) && Runes[Slot].Started) ApplyRuneProgress(Slot, 255, Now);
    UpdateRuneTimers(Now);
}
