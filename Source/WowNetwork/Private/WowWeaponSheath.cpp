#include "WowPacketHandler.h"
#include "WowOpcodes.h"
#include "Formats/Dbc/DbcStore.h"

void FWowPacketHandler::ResetLocalSheathRequest()
{
    PendingSheathMode.Reset();
    PendingSheathUntil = 0.0;
}

bool FWowPacketHandler::RequestToggleSheath()
{
    const auto* Player = EntityManager.GetLocalPlayer();
    if (!Player || !OnSendPacket.IsBound() || GetActiveMover() != Player->Guid || Player->IsDead()
        || Player->GetMountDisplayId() || (Player->GetField(UnitField::FLAGS) & 0x40000u)
        || GetLocalStandState() != WowStandState::STAND || LocalMeleeAttacking || LocalAutoRepeatSpell
        || Player->GetField(UnitField::CHANNEL_SPELL)) return false;

    const double Now = FPlatformTime::Seconds();
    if (const auto* Cast = Casts.Find(Player->Guid); Cast && (Cast->Channel || Cast->Ends > Now))
        return false;

    constexpr uint8 Sheathed = 0;
    constexpr uint8 Melee = 1;
    constexpr uint8 Ranged = 2;
    const uint8 Current = Player->GetSheathState();
    if (Current > Ranged || (PendingSheathMode.IsSet() && PendingSheathMode.GetValue() != Current && Now < PendingSheathUntil))
        return false;

    const bool bHasMelee = Player->GetEquipmentItemGuid(PlayerField::EQUIPMENT_SLOT_MAINHAND)
        || Player->GetEquipmentItemGuid(PlayerField::EQUIPMENT_SLOT_OFFHAND);
    const bool bHasRanged = Player->GetEquipmentItemGuid(PlayerField::EQUIPMENT_SLOT_RANGED)
        && FDbcStore::Get().CharacterCreation().AllowsRangedWeaponDraw(Player->GetClassId());
    uint8 Next = Sheathed;
    if (Current == Sheathed && bHasMelee) Next = Melee;
    else if (Current != Ranged && bHasRanged) Next = Ranged;
    if (Current == Next) return false;

    // Wait for the authoritative sheath byte before accepting the next toggle.
    PendingSheathMode = Next;
    PendingSheathUntil = Now + 1.0;
    OnSendPacket.Execute(WowOpcode::CMSG_SET_SHEATHED, {Next, 0, 0, 0});
    return true;
}
