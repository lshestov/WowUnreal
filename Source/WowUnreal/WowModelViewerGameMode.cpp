#include "WowModelViewerGameMode.h"
#include "WowModelViewerWidget.h"
#include "WowOrbitCamera.h"
#include "WowWorldManager.h"
#include "WowCharacterBuilder.h"
#include "WowEquipmentManager.h"
#include "WowAnimationController.h"
#include "WowM2AnimInstance.h"
#include "WowM2EmitterComponent.h"
#include "UnrealClient.h"
#include "WowDebugHUD.h"
#include "Formats/Dbc/DbcStore.h"
#include "Formats/Dbc/CharStartOutfitDbc.h"
#include "Engine/World.h"
#include "Engine/PointLight.h"
#include "Components/PointLightComponent.h"
#include "Kismet/GameplayStatics.h"
#include "Framework/Application/SlateApplication.h"
#include "Widgets/SOverlay.h"
#include "Widgets/Layout/SBox.h"

DEFINE_LOG_CATEGORY_STATIC(LogModelViewer, Log, All);

AWowModelViewerGameMode::AWowModelViewerGameMode()
{
    DefaultPawnClass = AWowOrbitCamera::StaticClass();
    HUDClass = AWowDebugHUD::StaticClass();
}

void AWowModelViewerGameMode::SetupTestScene(UWorld* World, AWowWorldManager* WorldManager)
{
    UE_LOG(LogModelViewer, Log, TEXT("Setting up Model Viewer scene"));

    WorldMgr = WorldManager;

    // Disable terrain loading — we only need MPQ/DBC access
    if (WorldManager)
    {
        WorldManager->LoadRadius = 0;
        WorldManager->UnloadRadius = 0;
        WorldManager->WdlRadius = 0;
        WorldManager->WdlUnloadRadius = 0;
        WorldManager->Lod1Radius = 0;
        WorldManager->MaxActiveDoodads = 0;
        WorldManager->MaxActiveWmoGroups = 0;
        // Keep tick enabled for auto-screenshot but terrain is disabled by LoadRadius=0
        // WorldManager->SetActorTickEnabled(false);
    }

    // Scene setup: sky, lights, ground
    SpawnSkyManager(World);
    SpawnDirectionalLight(World);
    SpawnGroundPlane(World, FVector(0.0f, 0.0f, -5.0f), 30.0f);

    // Front key light — neutral white
    if (APointLight* FillLight = World->SpawnActor<APointLight>(
        APointLight::StaticClass(), FTransform(FRotator::ZeroRotator, FVector(-400.0f, -200.0f, 300.0f))))
    {
        if (UPointLightComponent* LC = Cast<UPointLightComponent>(FillLight->GetLightComponent()))
        {
            LC->SetIntensity(8000.0f);
            LC->SetAttenuationRadius(2000.0f);
            LC->SetLightColor(FLinearColor(1.0f, 1.0f, 1.0f));
        }
    }

    // Back rim light — slight blue
    if (APointLight* BackLight = World->SpawnActor<APointLight>(
        APointLight::StaticClass(), FTransform(FRotator::ZeroRotator, FVector(400.0f, 200.0f, 300.0f))))
    {
        if (UPointLightComponent* LC = Cast<UPointLightComponent>(BackLight->GetLightComponent()))
        {
            LC->SetIntensity(5000.0f);
            LC->SetAttenuationRadius(2000.0f);
            LC->SetLightColor(FLinearColor(0.9f, 0.95f, 1.0f));
        }
    }

    // Side fill — neutral
    if (APointLight* SideLight = World->SpawnActor<APointLight>(
        APointLight::StaticClass(), FTransform(FRotator::ZeroRotator, FVector(0.0f, -400.0f, 200.0f))))
    {
        if (UPointLightComponent* LC = Cast<UPointLightComponent>(SideLight->GetLightComponent()))
        {
            LC->SetIntensity(4000.0f);
            LC->SetAttenuationRadius(2000.0f);
            LC->SetLightColor(FLinearColor(1.0f, 1.0f, 1.0f));
        }
    }

    // Create UI after a brief delay so the viewport is ready
    FTimerHandle UITimer;
    World->GetTimerManager().SetTimer(UITimer, [this]()
    {
        FString CaptureDisplays, CaptureOutput;
        if (FParse::Value(FCommandLine::Get(), TEXT("capturecreatures="), CaptureDisplays, false)
            && FParse::Value(FCommandLine::Get(), TEXT("capturecreatureoutput="), CaptureOutput))
        {
            TArray<FString> Fields;
            CaptureDisplays.ParseIntoArray(Fields, TEXT(","));
            TArray<uint32> Displays;
            for (const FString& Field : Fields)
            {
                uint32 Display = 0;
                if (LexTryParseString(Display, *Field) && Display > 0) Displays.Add(Display);
            }
            IFileManager::Get().MakeDirectory(*CaptureOutput, true);
            CaptureCreaturePose(MoveTemp(Displays), MoveTemp(CaptureOutput));
            return;
        }

        CreateUI();
        RespawnCharacter();

        // Position orbit camera to look at character waist height
        if (APlayerController* PC = UGameplayStatics::GetPlayerController(this, 0))
        {
            if (AWowOrbitCamera* OrbitCam = Cast<AWowOrbitCamera>(PC->GetPawn()))
            {
                OrbitCam->SetFocalPoint(FVector(0.0f, 0.0f, 80.0f));
                uint32 CaptureSpell=0;
                if(FParse::Value(FCommandLine::Get(),TEXT("capturespell="),CaptureSpell) && CaptureSpell)
                {
                    OrbitCam->OrbitDistance=380.f;
                    OrbitCam->SetFocalPoint(FVector(0,0,115));
                }
            }
        }
    }, 0.2f, false);
}

void AWowModelViewerGameMode::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
    if (ViewerWidgetContainer.IsValid())
    {
        if (GEngine && GEngine->GameViewport)
        {
            GEngine->GameViewport->RemoveViewportWidgetContent(ViewerWidgetContainer.ToSharedRef());
        }
        ViewerWidgetContainer.Reset();
        ViewerWidget.Reset();
    }

    Super::EndPlay(EndPlayReason);
}

void AWowModelViewerGameMode::CreateUI()
{
    if (!GEngine || !GEngine->GameViewport) return;

    ViewerWidget = SNew(SWowModelViewerWidget);

    ViewerWidget->OnCharacterChanged.BindLambda([this]()
    {
        RespawnCharacter();
    });

    ViewerWidget->OnCreatureSpawn.BindLambda([this](uint32 DisplayId)
    {
        SpawnCreature(DisplayId);
    });

    ViewerWidgetContainer =
        SNew(SOverlay)
        + SOverlay::Slot()
        .HAlign(HAlign_Left)
        .VAlign(VAlign_Fill)
        .Padding(FMargin(10, 10, 0, 10))
        [
            ViewerWidget.ToSharedRef()
        ];

    GEngine->GameViewport->AddViewportWidgetContent(ViewerWidgetContainer.ToSharedRef(), 10);

    UE_LOG(LogModelViewer, Log, TEXT("Model Viewer UI created"));
}

void AWowModelViewerGameMode::RespawnCharacter()
{
    if (!WorldMgr || !WorldMgr->GetMpqManager() || !WorldMgr->GetAssetCache())
    {
        if (ViewerWidget.IsValid())
            ViewerWidget->SetStatusText(TEXT("Waiting for MPQ data..."));
        return;
    }

    uint32 CaptureSpell=0;
    if(FParse::Value(FCommandLine::Get(),TEXT("capturespell="),CaptureSpell) && CaptureSpell && !FDbcStore::Get().IsDeferredLoaded())
    {
        FTimerHandle Retry; GetWorldTimerManager().SetTimer(Retry,this,&AWowModelViewerGameMode::RespawnCharacter,.1f,false); return;
    }

    DestroyCurrentModel();

    FMpqManager* Mpq = WorldMgr->GetMpqManager();
    FWowAssetCache* Cache = WorldMgr->GetAssetCache();

    FWowCharacterBuilder::FCharacterParams Params;
    Params.Race = ViewerWidget->GetSelectedRace();
    Params.Gender = ViewerWidget->GetSelectedGender();
    Params.Customization.RaceId = static_cast<uint32>(Params.Race);
    Params.Customization.Gender = static_cast<uint32>(Params.Gender);
    Params.Customization.SkinColor = ViewerWidget->GetSkinColor();
    Params.Customization.FaceVariation = ViewerWidget->GetFaceVariation();
    Params.Customization.HairStyle = ViewerWidget->GetHairStyle();
    Params.Customization.HairColor = ViewerWidget->GetHairColor();
    Params.Customization.FacialHairStyle = ViewerWidget->GetFacialHairStyle();

    // Equipment — manual weapon ID
    bool bDrawn = ViewerWidget->GetWeaponsDrawn();
    if(FParse::Param(FCommandLine::Get(),TEXT("captureweapondrawn"))) bDrawn=true;
    uint32 WeaponId = ViewerWidget->GetWeaponDisplayId();
    FParse::Value(FCommandLine::Get(),TEXT("captureweapon="),WeaponId);
    if (WeaponId > 0)
    {
        FWowCharacterBuilder::FEquipmentSlot Slot;
        Slot.ItemDisplayId = WeaponId;
        Slot.AttachPoint = bDrawn ? FWowEquipmentManager::EAttachmentPoint::RightHand
                                  : FWowEquipmentManager::EAttachmentPoint::Back;
        Params.Equipment.Add(Slot);
    }

    // Starter gear: use CharStartOutfit.dbc for race/class/gender
    if (ViewerWidget->GetShowStarterGear())
    {
        // Default to Warrior class for testing
        uint32 ClassId = 1;
        uint32 RaceId = static_cast<uint32>(Params.Race);
        uint32 GenderId = static_cast<uint32>(Params.Gender);

        const FCharStartOutfitDbcEntry* OutfitEntry = FDbcStore::Get().CharStartOutfit().GetByRaceClassGender(RaceId, ClassId, GenderId);
        if (OutfitEntry)
        {
            Params.BodyEquipment.RaceId = RaceId;
            Params.BodyEquipment.Gender = GenderId;

            auto AddEquipment = [&Params, bDrawn](uint32 DisplayId, FWowEquipmentManager::EAttachmentPoint AttachPoint)
            {
                if (DisplayId > 0)
                {
                    FWowCharacterBuilder::FEquipmentSlot Slot;
                    Slot.ItemDisplayId = DisplayId;
                    Slot.AttachPoint = AttachPoint;
                    Params.Equipment.Add(Slot);
                }
            };

            // Process each item in the outfit
            for (int32 i = 0; i < 24; ++i)
            {
                int32 DisplayId = OutfitEntry->ItemDisplayIds[i];
                int32 InventorySlot = OutfitEntry->ItemInventorySlots[i];

                if (DisplayId <= 0) continue; // Skip empty slots

                // Map inventory slot to attachment point or body equipment
                switch (InventorySlot)
                {
                    case 1: // HEAD
                        AddEquipment(DisplayId, FWowEquipmentManager::EAttachmentPoint::Helmet);
                        break;
                    case 3: // SHOULDER
                        AddEquipment(DisplayId, FWowEquipmentManager::EAttachmentPoint::LeftShoulder);
                        AddEquipment(DisplayId, FWowEquipmentManager::EAttachmentPoint::RightShoulder);
                        break;
                    case 4: // BODY (shirt)
                        Params.BodyEquipment.ShirtDisplayId = DisplayId;
                        break;
                    case 5: // CHEST
                        Params.BodyEquipment.ChestDisplayId = DisplayId;
                        break;
                    case 6: // WAIST (belt)
                        Params.BodyEquipment.BeltDisplayId = DisplayId;
                        break;
                    case 7: // LEGS (pants)
                        Params.BodyEquipment.PantsDisplayId = DisplayId;
                        break;
                    case 8: // FEET (boots)
                        Params.BodyEquipment.BootsDisplayId = DisplayId;
                        break;
                    case 9: // WRISTS (bracers)
                        Params.BodyEquipment.BracersDisplayId = DisplayId;
                        break;
                    case 10: // HANDS (gloves)
                        Params.BodyEquipment.GlovesDisplayId = DisplayId;
                        break;
                    case 15: // RANGED
                    case 16: // BACK (cape)
                        AddEquipment(DisplayId, FWowEquipmentManager::EAttachmentPoint::Back);
                        break;
                    case 17: // TWOHANDED
                    case 21: // MAINHAND
                        if (bDrawn)
                            AddEquipment(DisplayId, FWowEquipmentManager::EAttachmentPoint::RightHand);
                        else
                            AddEquipment(DisplayId, FWowEquipmentManager::EAttachmentPoint::Back);
                        break;
                    case 22: // OFFHAND
                    case 23: // HOLDABLE
                        if (bDrawn)
                            AddEquipment(DisplayId, FWowEquipmentManager::EAttachmentPoint::LeftHand);
                        else
                            AddEquipment(DisplayId, FWowEquipmentManager::EAttachmentPoint::Shield);
                        break;
                    case 24: // THROWN/AMMO
                        // Usually thrown weapons or ammo pouches - can be ranged
                        AddEquipment(DisplayId, FWowEquipmentManager::EAttachmentPoint::Back);
                        break;
                    case 26: // RANGED (right)
                        AddEquipment(DisplayId, FWowEquipmentManager::EAttachmentPoint::Back);
                        break;
                    default:
                        UE_LOG(LogModelViewer, Verbose, TEXT("Unhandled inventory slot %d for display ID %d"), InventorySlot, DisplayId);
                        break;
                }
            }

            UE_LOG(LogModelViewer, Log, TEXT("CharStartOutfit loaded: Race=%d Class=%d Gender=%d, Equipment=%d slots"),
                RaceId, ClassId, GenderId, Params.Equipment.Num());
        }
        else
        {
            UE_LOG(LogModelViewer, Warning, TEXT("CharStartOutfit not found for Race=%d Class=%d Gender=%d"), RaceId, ClassId, GenderId);
        }
    }

    const FRotator FacingCamera(0.0f, -90.0f, 0.0f);
    CurrentModelActor = FWowCharacterBuilder::SpawnCharacterWithEquipment(
        GetWorld(), Mpq, Cache, Params, FVector::ZeroVector, FacingCamera);

    if (CurrentModelActor)
    {
        FString RaceName = FString::Printf(TEXT("%s %s"),
            *FWowCharacterBuilder::GetCharacterModelPath(Params.Race, Params.Gender).Left(30),
            Params.Gender == FWowCharacterBuilder::EGender::Male ? TEXT("Male") : TEXT("Female"));
        ViewerWidget->SetStatusText(FString::Printf(TEXT("Spawned: Race %d %s"),
            static_cast<int32>(Params.Race),
            Params.Gender == FWowCharacterBuilder::EGender::Male ? TEXT("Male") : TEXT("Female")));

        // Offline, opt-in visual regression: this game mode never creates a connection.
        uint32 Spell=0; FString CapturePath;
        if(FParse::Value(FCommandLine::Get(),TEXT("capturespell="),Spell) && Spell
            && FParse::Value(FCommandLine::Get(),TEXT("capturespellshot="),CapturePath))
        {
            const bool Channel=FParse::Param(FCommandLine::Get(),TEXT("capturespellchannel"));
            if(auto* Animation=FWowCharacterBuilder::GetAnimationController(CurrentModelActor))
            {
                if(FParse::Param(FCommandLine::Get(),TEXT("capturespellmove")))
                {
                    Animation->PlayAnimationById(EWowAnimId::Run,true);
                    if(auto* Runtime=Animation->GetRuntimeInstance()) Runtime->SetM2MovementSpeed(7,1);
                }
                Animation->PlaySpellAnimationPhase(Spell,Channel?EWowSpellPosePhase::Channel:EWowSpellPosePhase::Precast);
            }
            const TWeakObjectPtr<AActor> Model=CurrentModelActor;
            const bool Release=FParse::Param(FCommandLine::Get(),TEXT("capturespellrelease"));
            const bool Cancel=FParse::Param(FCommandLine::Get(),TEXT("capturespellcancel"));
            float Delay=2.f,After=.35f;
            FParse::Value(FCommandLine::Get(),TEXT("capturespelldelay="),Delay);
            FParse::Value(FCommandLine::Get(),TEXT("capturespellafter="),After);
            Delay=FMath::Clamp(Delay,.01f,8.f); After=FMath::Clamp(After,.01f,4.f);
            FTimerHandle PhaseTimer;
            GetWorldTimerManager().SetTimer(PhaseTimer,[Model,Spell,Release,Cancel,CapturePath,After]()
            {
                if(!Model.IsValid()) return;
                auto* Animation=FWowCharacterBuilder::GetAnimationController(Model.Get());
                if(!Animation || (Release && !Animation->PlaySpellAnimation(Spell,true))) return;
                if(Cancel) Animation->StopSpellAnimation();
                FTimerHandle ShotTimer;
                Model->GetWorld()->GetTimerManager().SetTimer(ShotTimer,[Model,Spell,Release,CapturePath]()
                {
                    if(!Model.IsValid()) return;
                    auto* Animation=FWowCharacterBuilder::GetAnimationController(Model.Get());
                    auto* Runtime=Animation?Animation->GetRuntimeInstance():nullptr;
                    if(!Runtime) return;
                    UE_LOG(LogModelViewer,Display,TEXT("SpellPoseCapture spell=%u release=%d anim=%d time=%.3f oneShot=%d base=%d baseTime=%.3f intro=%d loop=%d torsoBones=%d active=%d baseLock=%d"),
                        Spell,Release,Runtime->GetM2SpellAnimationId(),Runtime->GetM2SpellTime(),Runtime->HasM2SpellAnimation() && !Runtime->IsM2SpellLooping() && !Runtime->IsM2SpellIntro(),
                        Runtime->GetM2AnimationId(),Runtime->GetM2Time(),Runtime->IsM2SpellIntro(),Runtime->IsM2SpellLooping(),Runtime->GetSpellTorsoBoneCount(),Runtime->HasM2SpellAnimation(),Animation->IsPlayingOneShot());
                    FScreenshotRequest::RequestScreenshot(CapturePath,false,false);
                },After,false);
            },Delay,false);
        }
    }
    else
    {
        ViewerWidget->SetStatusText(TEXT("Failed to spawn character"));
    }
}

void AWowModelViewerGameMode::SpawnCreature(uint32 DisplayId)
{
    if (DisplayId == 0)
    {
        if (ViewerWidget.IsValid())
            ViewerWidget->SetStatusText(TEXT("Enter a display ID"));
        return;
    }

    if (!WorldMgr || !WorldMgr->GetMpqManager() || !WorldMgr->GetAssetCache())
    {
        if (ViewerWidget.IsValid())
            ViewerWidget->SetStatusText(TEXT("Waiting for MPQ data..."));
        return;
    }

    DestroyCurrentModel();

    const FRotator FacingCamera(0.0f, -90.0f, 0.0f);
    CurrentModelActor = FWowCharacterBuilder::SpawnCreatureByDisplayId(
        GetWorld(), WorldMgr->GetMpqManager(), WorldMgr->GetAssetCache(),
        DisplayId, FVector::ZeroVector, FacingCamera);

    if (!ViewerWidget.IsValid()) return;

    if (CurrentModelActor)
    {
        ViewerWidget->SetStatusText(FString::Printf(TEXT("Creature DisplayId=%d"), DisplayId));
    }
    else
    {
        ViewerWidget->SetStatusText(FString::Printf(TEXT("Failed: DisplayId=%d not found"), DisplayId));
    }
}

void AWowModelViewerGameMode::CaptureCreaturePose(TArray<uint32> Displays, FString Output, int32 DisplayIndex, int32 PoseIndex)
{
    const TCHAR* Poses[] = {TEXT("stand"), TEXT("run"), TEXT("wound"), TEXT("attack"), TEXT("corpse")};
    if (DisplayIndex == Displays.Num())
    {
        FPlatformMisc::RequestExitWithStatus(false, Displays.IsEmpty() ? 3 : 0);
        return;
    }

    const uint32 Display = Displays[DisplayIndex];
    if (PoseIndex == 0)
    {
        SpawnCreature(Display);
        auto* PC = GetWorld()->GetFirstPlayerController();
        auto* Camera = PC ? Cast<AWowOrbitCamera>(PC->GetPawn()) : nullptr;
        if (Camera && CurrentModelActor)
        {
            const FBox Bounds = CurrentModelActor->GetComponentsBoundingBox(true);
            const FVector Extent = Bounds.GetExtent();
            Camera->OrbitYaw = 225.f;
            Camera->OrbitDistance = FMath::Max(135.f, 3.0f * float(Extent.GetMax()));
            Camera->SetFocalPoint(Bounds.GetCenter() + FVector(0, 0, 0.25 * Extent.Z));
        }
    }

    auto* Animation = FWowCharacterBuilder::GetAnimationController(CurrentModelActor);
    auto* Runtime = Animation ? Animation->GetRuntimeInstance() : nullptr;
    if (!Runtime && CurrentModelActor && CurrentModelActor->FindComponentByClass<UWowM2EmitterComponent>())
    {
        // Wait for emission before framing a unit without skeletal bounds.
        FTimerHandle FrameTimer;
        GetWorldTimerManager().SetTimer(FrameTimer, [this, Displays = MoveTemp(Displays), Output, DisplayIndex, Display]()
        {
            auto* Effects = IsValid(CurrentModelActor) ? CurrentModelActor->FindComponentByClass<UWowM2EmitterComponent>() : nullptr;
            auto* PC = GetWorld()->GetFirstPlayerController();
            auto* Camera = PC ? Cast<AWowOrbitCamera>(PC->GetPawn()) : nullptr;
            if (!Camera || !Effects || Effects->GetParticleCount() == 0)
            {
                UE_LOG(LogModelViewer, Error, TEXT("CreatureEmitterCapture display=%u missing active particles"), Display);
                FPlatformMisc::RequestExitWithStatus(false, 3);
                return;
            }
            const FBox Bounds = CurrentModelActor->GetComponentsBoundingBox(true);
            Camera->OrbitDistance = FMath::Max(135.f, 3.2f * float(Bounds.GetExtent().GetMax()));
            Camera->SetFocalPoint(Bounds.GetCenter());
            UE_LOG(LogModelViewer, Display, TEXT("CreatureEmitterCapture display=%u emitters=%d particles=%d"),
                Display, Effects->GetEmitterCount(), Effects->GetParticleCount());
            FTimerHandle ShotTimer;
            GetWorldTimerManager().SetTimer(ShotTimer, [this, Displays, Output, DisplayIndex, Display]()
            {
                FScreenshotRequest::RequestScreenshot(Output / FString::Printf(TEXT("%u-emitters.png"), Display), false, false);
                FTimerHandle NextTimer;
                GetWorldTimerManager().SetTimer(NextTimer,
                    [this, Displays, Output, DisplayIndex]() { CaptureCreaturePose(Displays, Output, DisplayIndex + 1, 0); },
                    0.35f, false);
            }, 0.25f, false);
        }, 2.f, false);
        return;
    }
    if (!Runtime)
    {
        UE_LOG(LogModelViewer, Error, TEXT("CreaturePoseCapture display=%u missing runtime animation"), Display);
        FPlatformMisc::RequestExitWithStatus(false, 3);
        return;
    }

    bool Started = true;
    switch (PoseIndex)
    {
    case 0: Started = Animation->PlayAnimationById(EWowAnimId::Stand); break;
    case 1: Started = Animation->PlayAnimationById(EWowAnimId::Run); break;
    case 2: Started = Animation->PlayWoundAnimation(); break;
    case 3: Started = Animation->PlayAttackAnimation(); break;
    case 4: Animation->UpdateDeathPose(); break;
    }
    const float Duration = Runtime->GetM2Duration();
    const float Delay = PoseIndex == 4 ? Duration + 0.05f : FMath::Clamp(Duration * 0.35f, 0.03f, 0.6f);
    const FString Pose = Poses[PoseIndex];
    const int32 NextPose = (PoseIndex + 1) % UE_ARRAY_COUNT(Poses);
    const int32 NextDisplay = DisplayIndex + (NextPose == 0 ? 1 : 0);
    FTimerHandle ShotTimer;
    GetWorldTimerManager().SetTimer(ShotTimer,
        [this, Displays = MoveTemp(Displays), Output = MoveTemp(Output), Display, Pose, PoseIndex, Started, NextDisplay, NextPose]()
        {
            auto* CurrentAnimation = FWowCharacterBuilder::GetAnimationController(CurrentModelActor);
            auto* CurrentRuntime = CurrentAnimation ? CurrentAnimation->GetRuntimeInstance() : nullptr;
            if (!CurrentRuntime)
            {
                FPlatformMisc::RequestExitWithStatus(false, 3);
                return;
            }
            if (PoseIndex == 4) CurrentAnimation->UpdateDeathPose();
            UE_LOG(LogModelViewer, Display, TEXT("CreaturePoseCapture display=%u pose=%s started=%d anim=%d variation=%d time=%.3f duration=%.3f"),
                Display, *Pose, Started, CurrentRuntime->GetM2AnimationId(), CurrentRuntime->GetM2VariationId(),
                CurrentRuntime->GetM2Time(), CurrentRuntime->GetM2Duration());
            FScreenshotRequest::RequestScreenshot(Output / FString::Printf(TEXT("%u-%s.png"), Display, *Pose), false, false);
            FTimerHandle NextTimer;
            GetWorldTimerManager().SetTimer(NextTimer,
                [this, Displays, Output, NextDisplay, NextPose]() { CaptureCreaturePose(Displays, Output, NextDisplay, NextPose); },
                0.35f, false);
        }, Delay, false);
}

void AWowModelViewerGameMode::DestroyCurrentModel()
{
    if (CurrentModelActor && CurrentModelActor->IsValidLowLevel())
    {
        CurrentModelActor->Destroy();
        CurrentModelActor = nullptr;
    }
}
