#include "WowGameplayController.h"
#include "WowAnimationController.h"
#include "WowConnectionManager.h"
#include "WowLocalPlayerModel.h"
#include "WowPlayerCharacter.h"

bool AWowGameplayController::IsBarberPreviewFor(const FWowEntity& Entity) const
{
    if (!ConnectionManager || !Entity.IsPlayer()) return false;
    const auto& Handler = ConnectionManager->PacketHandler;
    const auto& Barber = Handler.Barber;
    return Barber.Open && Entity.Guid == Barber.PlayerGuid && Entity.Guid == Handler.EntityManager.LocalPlayerGuid &&
        Entity.GetDisplayId() == Barber.DisplayId && !WowLocalPlayerModel::DisplayOverride(Entity);
}

void AWowGameplayController::UpdateBarberPresentation()
{
    const auto* Handler = ConnectionManager ? &ConnectionManager->PacketHandler : nullptr;
    const auto* Self = Handler ? Handler->EntityManager.GetLocalPlayer() : nullptr;
    auto* LocalPawn = Cast<AWowPlayerCharacter>(GetPawn());
    const bool bPreview = LocalPawn && Self && IsBarberPreviewFor(*Self) &&
        ConnectionManager->GetState() == EWowSessionState::WorldInGame;
    auto* PreviousPawn = BarberCameraPawn.Get();
    if (bPreview)
    {
        if (PreviousPawn != LocalPawn || BarberPresentationRevision != Handler->Barber.Revision)
        {
            if (PreviousPawn && PreviousPawn != LocalPawn) PreviousPawn->SetBarberCameraPose({});
            BarberCameraPawn = LocalPawn;
            BarberPresentationRevision = Handler->Barber.Revision;
            LocalPawn->SetBarberCameraPose(uint16(GetAnimationIdForStandState(Handler->GetLocalStandState())));
            SetupLocalPlayerCharacterModel(*Self);
        }
    }
    else
    {
        if (PreviousPawn) PreviousPawn->SetBarberCameraPose({});
        BarberCameraPawn.Reset();
        if (!BarberPreviewAppearance.IsEmpty() && Self && LocalPawn)
            SetupLocalPlayerCharacterModel(*Self);
    }
}

void AWowGameplayController::CancelBarberShopForMovement()
{
    if (!ConnectionManager) return;
    auto& Handler = ConnectionManager->PacketHandler;
    if (!Handler.Barber.Open)
    {
        if (Handler.Barber.ChairGuid) Handler.CancelBarberShop();
        return;
    }
    Handler.CancelBarberShop();
    // Drop the close-up immediately. Movement will use the normal view and
    // will not send another stand request while the realm's reply is in flight.
    UpdateBarberPresentation();
}
