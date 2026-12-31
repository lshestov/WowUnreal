#include "WowWorldCinematic.h"
#include "WowGameplayController.h"
#include "WowConnectionManager.h"
#include "WowUIManager.h"
#include "WowGameUI.h"
#include "WowPlayerCharacter.h"
#include "WowWorldManager.h"
#include "WowAudioManager.h"
#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "Camera/PlayerCameraManager.h"
#include "Kismet/GameplayStatics.h"

namespace
{
constexpr double CinematicFadeSeconds = 0.25;
constexpr double MaxStreamingWaitSeconds = 4.0;

bool PlaceCamera(FWowWorldCinematic& Scene, const APlayerController& Controller)
{
    int32 Width = 0, Height = 0;
    Controller.GetViewportSize(Width, Height);
    const float Aspect = Width > 0 && Height > 0 ? float(Width) / Height : 4.f / 3.f;
    FVector Eye;
    FRotator Rotation;
    float Fov;
    if (!Scene.Tracks[Scene.Segment].Sample(Scene.Elapsed, Eye, Rotation, Fov, Aspect)) return false;
    Scene.Camera->SetActorLocationAndRotation(Eye, Rotation);
    Scene.Camera->GetCameraComponent()->SetFieldOfView(Fov);
    return true;
}
}

void AWowGameplayController::RequestCinematicStop()
{
    if (WorldCinematic && !WorldCinematic->StopTime)
        WorldCinematic->StopTime = FPlatformTime::Seconds();
}

void AWowGameplayController::EndWorldCinematic(bool bNotifyServer)
{
    if (!WorldCinematic) return;
    auto Scene = MoveTemp(WorldCinematic);
    if (auto* Audio = Scene->Audio.Get()) Audio->StopCinematicSound();
    if (auto* Manager = Scene->WorldManager.Get()) Manager->SetCinematicFocus(nullptr);
    if (auto* Camera = Scene->Camera.Get())
    {
        if (GetViewTarget() == Camera)
        {
            AActor* Target = Scene->PreviousView.Get();
            SetViewTarget(Target ? Target : GetPawn().Get());
            if (PlayerCameraManager) PlayerCameraManager->SetGameCameraCutThisFrame();
        }
        Camera->Destroy();
    }
    if (PlayerCameraManager) PlayerCameraManager->StopCameraFade();
    bShowMouseCursor = Scene->bShowCursor;
    if (bNotifyServer && ConnectionManager)
        ConnectionManager->PacketHandler.FinishCinematic(Scene->Revision);
    if (IsValid(GameUI)) GameUI->SetCinematicMode(false);
    if (IsValid(UIManager)) UIManager->EndWorldCinematic();
    UE_LOG(LogTemp, Log, TEXT("World cinematic %u ended segment=%d elapsed=%.3f reason=%s"),
        Scene->Sequence, Scene->Segment, Scene->Elapsed, !bNotifyServer ? TEXT("reset") :
        Scene->StopTime ? TEXT("skip") : Scene->Segment >= Scene->Tracks.Num() ? TEXT("complete") : TEXT("unavailable"));
}

void AWowGameplayController::TickWorldCinematic()
{
    auto* Packets = ConnectionManager ? &ConnectionManager->PacketHandler : nullptr;
    if (WorldCinematic && (!Packets || WorldCinematic->Revision != Packets->GetCinematicRevision()))
        EndWorldCinematic(false);

    // A login trigger can precede both the pawn and the final world verification.
    if (!Packets || !Packets->GetCinematicSequence() ||
        ConnectionManager->GetState() != EWowSessionState::WorldInGame || bDeferSpawnTeleport) return;
    const double Now = FPlatformTime::Seconds();
    if (!WorldCinematic)
    {
        if (!GetPawn() || !PlayerCameraManager) return;
        auto* Manager = Cast<AWowWorldManager>(UGameplayStatics::GetActorOfClass(this, AWowWorldManager::StaticClass()));
        auto* Mpq = Manager ? Manager->GetMpqManager() : nullptr;
        auto Scene = MakeShared<FWowWorldCinematic>();
        Scene->Sequence = Packets->GetCinematicSequence();
        Scene->Revision = Packets->GetCinematicRevision();
        if (!Mpq || !LoadWowCinematicTracks(*Mpq, Scene->Sequence, Scene->Tracks) || Scene->Tracks.IsEmpty())
        {
            UE_LOG(LogTemp, Log, TEXT("World cinematic %u has no playable camera"), Scene->Sequence);
            Packets->FinishCinematic(Scene->Revision);
            return;
        }
        Scene->Camera = GetWorld()->SpawnActor<ACameraActor>();
        if (!Scene->Camera.IsValid())
        {
            Packets->FinishCinematic(Scene->Revision);
            return;
        }
        Scene->Camera->GetCameraComponent()->SetConstraintAspectRatio(false);
        Scene->PreviousView = GetViewTarget();
        Scene->WorldManager = Manager;
        Scene->Audio = Cast<AWowAudioManager>(UGameplayStatics::GetActorOfClass(this, AWowAudioManager::StaticClass()));
        Scene->bShowCursor = bShowMouseCursor;
        WorldCinematic = Scene;
        CancelAutoFollow();
        FlushPressedKeys();
        if (auto* LocalCharacter = Cast<AWowPlayerCharacter>(GetPawn())) LocalCharacter->bIsAutoRunning = false;
        LeftWorldPress = RightWorldPress = FWorldMousePress();
        PressedLeftMouseFrameHandle = PressedRightMouseFrameHandle = -1;
        bLeftMouseWasDown = bRightMouseWasDown = bDraggingUi = false;
        SetGroundSpellReticleState(EGroundSpellReticle::Hidden);
        UpdateGameObjectHover(0);
        bShowMouseCursor = false;
        if (GameUI) GameUI->SetCinematicMode(true);
        if (UIManager) UIManager->BeginWorldCinematic();
    }

    auto& Scene = *WorldCinematic;
    if (!Scene.Camera.IsValid() || !Scene.WorldManager.IsValid() || !GetPawn() || !PlayerCameraManager)
    {
        EndWorldCinematic(true);
        return;
    }
    if (UIManager && UIManager->ConsumeWorldCinematicStop()) RequestCinematicStop();
    if (Scene.StopTime)
    {
        const double Fade = FMath::Max(0., Now - *Scene.StopTime) / CinematicFadeSeconds;
        if (!Scene.StartTime || Fade >= 1.0) EndWorldCinematic(true);
        else PlayerCameraManager->SetManualCameraFade(float(Fade), FLinearColor::Black, false);
        return;
    }

    if (Scene.StartTime)
    {
        // Use the same real-time clock as the voice, including any streaming stalls.
        Scene.Elapsed = Now - *Scene.StartTime;
        if (Scene.Elapsed >= Scene.Tracks[Scene.Segment].Duration)
        {
            if (++Scene.Segment == Scene.Tracks.Num())
            {
                EndWorldCinematic(true);
                return;
            }
            if (Scene.Audio.IsValid()) Scene.Audio->StopCinematicSound();
            Scene.StartTime.Reset();
            Scene.FocusTime.Reset();
            Scene.Elapsed = 0;
        }
    }
    if (!PlaceCamera(Scene, *this))
    {
        EndWorldCinematic(true);
        return;
    }
    if (!Scene.FocusTime)
    {
        Scene.WorldManager->SetCinematicFocus(Scene.Camera.Get());
        Scene.FocusTime = Now;
        PlayerCameraManager->SetManualCameraFade(1.f, FLinearColor::Black, false);
        return; // Give the streamer at least one tick to enqueue the remote terrain.
    }
    if (!Scene.StartTime)
    {
        if (Now - *Scene.FocusTime < MaxStreamingWaitSeconds &&
            (Scene.WorldManager->GetPendingTileCount() || Scene.WorldManager->GetPendingWmoGroupCount() ||
             Scene.WorldManager->GetPendingDoodadJobs())) return;
        if (!Packets->NotifyCinematicCamera(Scene.Revision, Scene.Segment))
        {
            EndWorldCinematic(true);
            return;
        }
        const auto& Track = Scene.Tracks[Scene.Segment];
        SetViewTarget(Scene.Camera.Get());
        PlayerCameraManager->SetGameCameraCutThisFrame();
        if (Scene.Audio.IsValid()) Scene.Audio->PlayCinematicSound(Track.SoundId);
        Scene.StartTime = FPlatformTime::Seconds();
        UE_LOG(LogTemp, Log, TEXT("World cinematic %u segment=%d camera=%u duration=%.3f sound=%u load=%.3f"),
            Scene.Sequence, Scene.Segment, Track.Id, Track.Duration, Track.SoundId, *Scene.StartTime - *Scene.FocusTime);
    }
    const double Edge = FMath::Min(Scene.Elapsed, Scene.Tracks[Scene.Segment].Duration - Scene.Elapsed);
    if (Edge < CinematicFadeSeconds)
        PlayerCameraManager->SetManualCameraFade(float(1.0 - Edge / CinematicFadeSeconds), FLinearColor::Black, false);
    else if (Scene.bFading)
        PlayerCameraManager->StopCameraFade();
    Scene.bFading = Edge < CinematicFadeSeconds;
}
