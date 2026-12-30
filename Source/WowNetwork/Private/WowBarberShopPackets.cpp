#include "WowPacketHandler.h"

namespace
{
constexpr double BarberReplyTimeout = 15.0;

FWowBarberAppearance ReadBarberAppearance(const FWowPlayerEntity& Player)
{
    return {Player.GetFieldByte(PlayerField::BYTES, 0), Player.GetFieldByte(PlayerField::BYTES, 2),
        Player.GetFieldByte(PlayerField::BYTES, 3), Player.GetFieldByte(PlayerField::BYTES_2, 0)};
}
}

void FWowPacketHandler::BeginBarberInteraction(uint64 ChairGuid)
{
    UpdateBarberShop();
    if (Barber.Open || Barber.Submitted.IsSet()) return;

    const auto* Player = EntityManager.GetLocalPlayer();
    const auto* Chair = EntityManager.FindGameObject(ChairGuid);
    if (!Player || Player->IsDead() || GetActiveMover() != Player->Guid ||
        !Chair || Chair->GetGameObjectType() != WowGameObjectType::BARBER_CHAIR) return;

    Barber.PlayerGuid = Player->Guid;
    Barber.DisplayId = Player->GetDisplayId();
    Barber.Interrupted = false;
    Barber.ChairGuid = ChairGuid;
    Barber.Enabled = false;
    Barber.Deadline = FPlatformTime::Seconds() + BarberReplyTimeout;
}

void FWowPacketHandler::HandleEnableBarberShop(FPacketReader& R)
{
    if (R.Remaining() || !Barber.ChairGuid || Barber.Enabled) return;
    Barber.Enabled = true;
    UpdateBarberShop();
}

void FWowPacketHandler::CloseBarberShop()
{
    Barber.Interrupted = false;
    Barber.ChairGuid = 0;
    Barber.Enabled = false;
    if (!Barber.Submitted.IsSet()) Barber.Deadline = 0;
    if (!Barber.Open) return;
    Barber.Open = false;
    ++Barber.Revision;
    Barber.Events.Add(EWowBarberEvent::Close);
}

void FWowPacketHandler::UpdateBarberShop()
{
    if (!Barber.ChairGuid && !Barber.Submitted.IsSet()) return;
    const auto* Player = EntityManager.GetLocalPlayer();
    if (!Player || Player->Guid != Barber.PlayerGuid ||
        (Barber.Deadline > 0 && FPlatformTime::Seconds() >= Barber.Deadline))
    {
        Barber.Submitted.Reset();
        Barber.Pending = false;
        CloseBarberShop();
        return;
    }

    // A successful response, standing up and the appearance fields are separate updates.
    // In particular, do not announce a new portrait until the actual player data matches.
    const FWowBarberAppearance Appearance = ReadBarberAppearance(*Player);
    if (Barber.Submitted.IsSet() && !Barber.Pending && Barber.Submitted.GetValue() == Appearance)
    {
        Barber.Submitted.Reset();
        Barber.Events.Add(EWowBarberEvent::Applied);
        CloseBarberShop();
        return;
    }
    if (!Barber.ChairGuid) return;

    const auto* Chair = EntityManager.FindGameObject(Barber.ChairGuid);
    if (!Chair || Chair->GetGameObjectType() != WowGameObjectType::BARBER_CHAIR ||
        Player->IsDead() || GetActiveMover() != Player->Guid || Player->GetDisplayId() != Barber.DisplayId)
    {
        CloseBarberShop();
        return;
    }

    // AzerothCore enables the shop before sending the new chair pose.
    const uint8 Pose = GetLocalStandState();
    if (Barber.Interrupted)
    {
        if (Pose >= WowStandState::SIT_LOW && Pose <= WowStandState::SIT_HIGH)
        {
            CloseBarberShop();
            RequestLocalStandState(WowStandState::STAND);
        }
        return;
    }
    if (!Barber.Enabled || Pose < WowStandState::SIT_LOW || Pose > WowStandState::SIT_HIGH ||
        FVector::DistSquared(Player->Movement.Position, Chair->Movement.Position) > 25.0)
    {
        if (Barber.Open) CloseBarberShop();
        return;
    }
    if (Barber.Open)
    {
        if (!Barber.Submitted.IsSet() && !(Appearance == Barber.Selection.Original)) CloseBarberShop();
        return;
    }
    if (!Barber.Selection.Initialize(Player->GetRaceId(), Player->GetGenderId(), Player->GetClassId(),
        Player->GetLevel(), Appearance))
    {
        CloseBarberShop();
        return;
    }
    Barber.Deadline = 0;
    Barber.Open = true;
    ++Barber.Revision;
    Barber.Events.Add(EWowBarberEvent::Open);
}

bool FWowPacketHandler::CanEditBarberStyle()
{
    UpdateBarberShop();
    return Barber.Open && !Barber.Submitted.IsSet();
}

bool FWowPacketHandler::CancelBarberShop()
{
    if (!Barber.Open)
    {
        // A short movement tap may finish before the realm acknowledges the chair.
        if (!Barber.ChairGuid || Barber.Interrupted) return false;
        Barber.Interrupted = true;
        UpdateBarberShop();
        return true;
    }
    const bool bStand = Barber.PlayerGuid == EntityManager.LocalPlayerGuid && GetActiveMover() == Barber.PlayerGuid;
    CloseBarberShop();
    if (bStand) RequestLocalStandState(WowStandState::STAND);
    return true;
}

bool FWowPacketHandler::ResetBarberShop()
{
    if (!CanEditBarberStyle()) return false;
    Barber.Selection.Reset();
    ++Barber.Revision;
    return true;
}

bool FWowPacketHandler::NextBarberStyle(int32 Slot, bool bBackward)
{
    if (!CanEditBarberStyle() || !Barber.Selection.Next(Slot, bBackward)) return false;
    ++Barber.Revision;
    return true;
}

bool FWowPacketHandler::ApplyBarberStyle()
{
    if (!CanEditBarberStyle() || !OnSendPacket.IsBound()) return false;
    const auto& Selection = Barber.Selection;
    if (Selection.Current == Selection.Original) return false;
    if (Selection.TotalCost() > EntityManager.GetLocalPlayer()->GetCoinage())
    {
        Barber.Events.Add(EWowBarberEvent::NoMoney);
        return false;
    }

    // Color is the character's color index. All other fields are BarberShopStyle DBC record IDs.
    const uint32 Fields[] = {Selection.StyleId(1), Selection.Current.Color, Selection.StyleId(3),
        Selection.CanAlterSkin() ? Selection.StyleId(4) : 0u};
    if (!Fields[0] || !Fields[2] || (Selection.CanAlterSkin() && !Fields[3])) return false;
    TArray<uint8> Body;
    Body.Append(reinterpret_cast<const uint8*>(Fields), sizeof(Fields));
    Barber.Submitted = Selection.Current;
    Barber.Pending = true;
    Barber.Deadline = FPlatformTime::Seconds() + BarberReplyTimeout;
    OnSendPacket.Execute(WowOpcode::CMSG_ALTER_APPEARANCE, Body);
    return true;
}

void FWowPacketHandler::HandleBarberShopResult(FPacketReader& R)
{
    if (R.Remaining() != 4 || !Barber.Pending) return;
    const uint32 Result = R.ReadU32();
    if (Result > 3) return;
    UpdateBarberShop();
    if (!Barber.Pending) return;
    Barber.Pending = false;
    if (!Result)
    {
        Barber.Events.Add(EWowBarberEvent::Success);
        UpdateBarberShop();
        return;
    }

    Barber.Submitted.Reset();
    Barber.Deadline = 0;
    if (Result == 2)
    {
        Barber.Events.Add(EWowBarberEvent::NotSeated);
        CloseBarberShop();
    }
    else
    {
        Barber.Events.Add(EWowBarberEvent::NoMoney);
        UpdateBarberShop();
    }
}
