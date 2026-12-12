#include "WowLoginTestGameMode.h"
#include "WowLoginController.h"
#include "WowLoginWidget.h"
#include "WowLoginPreferences.h"
#include "WowLoginScene.h"
#include "WowFrontendCursor.h"
#include "WowCharacterSelectWidget.h"
#include "SWowLoadingScreen.h"
#include "Framework/Application/SlateApplication.h"
#include "Widgets/SViewport.h"
#include "Widgets/SNullWidget.h"
#include "WowCharacterPreview.h"
#include "WowAudioManager.h"
#include "WowM2EmitterComponent.h"
#include "WowConnectionManager.h"
#include "Formats/Dbc/DbcStore.h"
#include "Formats/M2Types.h"
#include "AudioMixerBlueprintLibrary.h"
#include "AudioDevice.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "EngineUtils.h"
#include "Misc/FileHelper.h"
#include "Serialization/JsonSerializer.h"
#include "UnrealClient.h"
#include "GameFramework/HUD.h"
#include "Misc/App.h"

AWowLoginTestGameMode::AWowLoginTestGameMode(){PrimaryActorTick.bCanEverTick=true;HUDClass=AHUD::StaticClass();}
void AWowLoginTestGameMode::SetupTestScene(UWorld* World,AWowWorldManager* Manager)
{
    Started=Changed=FPlatformTime::Seconds();FString Spec,Text;TSharedPtr<FJsonObject> Root;const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
    // Hidden replay windows are unfocused. Record the real hardware mix with
    // focus attenuation disabled for this opt-in QA game mode only.
    FApp::SetUnfocusedVolumeMultiplier(1);FApp::SetVolumeMultiplier(1);
    FParse::Value(FCommandLine::Get(),TEXT("loginsteps="),Spec);FParse::Value(FCommandLine::Get(),TEXT("loginoutput="),Output);
    if(Output.IsEmpty() || !FFileHelper::LoadFileToString(Text,*Spec) || !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text),Root) || !Root->TryGetArrayField(TEXT("steps"),Rows))
    {Finish(false,TEXT("Missing login specification"));return;}Steps=*Rows;
    if (FParse::Param(FCommandLine::Get(), TEXT("autologin")))
    {Finish(false,TEXT("Login replay requires an offline frontend"));return;}
    Controller=World->SpawnActorDeferred<AWowLoginController>(AWowLoginController::StaticClass(),FTransform::Identity);Controller->WorldManager=Manager;
    Controller->FinishSpawning(FTransform::Identity);
    for(const auto* Name:{TEXT("sound_enableall"),TEXT("sound_enablemusic"),TEXT("sound_enableambience"),TEXT("sound_enablesfx")}) Controller->MenuAudio->SetUiOption(Name,TEXT("1"));
    Controller->MenuAudio->SetUiOption(TEXT("sound_mastervolume"),TEXT("1"));Controller->MenuAudio->SetUiOption(TEXT("sound_musicvolume"),TEXT(".5"));
    Controller->LoginWidget->SetCredentials(TEXT("127.0.0.1:3724"),TEXT(""),TEXT(""));
    Controller->LoginWidget->OnLoginSubmit.BindLambda([this](const FString&,int32,const FString&,const FString&){++Submits;});
    if(!Controller->LoginScene){Finish(false,TEXT("Original scene not created"));return;}
    UAudioMixerBlueprintLibrary::StartRecordingOutput(this,180);Recording=true;
}
void AWowLoginTestGameMode::Tick(float Delta)
{
    Super::Tick(Delta);if(Finished || !Controller) return;const double Now=FPlatformTime::Seconds();
    if(Now-Started>240){Finish(false,TEXT("Login replay timeout"));return;}
    if(!FDbcStore::Get().IsDeferredLoaded()) return;
    if(Phase==2){if(Now-Changed>2) Finish(true);return;}
    if(Phase==3)
    {
        if(Now-Changed>1.5)
        {
            const auto Step=Steps[Index]->AsObject();
            if(Step->HasField(TEXT("cursor")))
            {
                auto Cursor=Controller->FrontendCursor;
                if(!Cursor || !Cursor->IsActive() || !Cursor->IsReady())
                {Finish(false,TEXT("Frontend cursor is not ready in the viewport"));return;}
                for(auto Type:{EMouseCursor::Default,EMouseCursor::TextEditBeam,EMouseCursor::Hand})
                {
                    const auto Mapping = GEngine->GameViewport->GetSoftwareCursorWidget(Type);
                    if(!Mapping || Mapping == SNullWidget::NullWidget || !Mapping->GetDesiredSize().IsNearlyZero())
                    {Finish(false,TEXT("Native cursor was not suppressed over a frontend control"));return;}
                }
                // Reassert the real Slate cursor immediately before the UE
                // capture; a person may have moved it during the settle wait.
                const auto& Pointer=Step->GetArrayField(TEXT("cursor"));
                const auto& Geometry=GEngine->GameViewport->GetGameViewportWidget()->GetCachedGeometry();
                FSlateApplication::Get().SetCursorPos(Geometry.GetAbsolutePositionAtCoordinates(
                    FVector2D(Pointer[0]->AsNumber(),Pointer[1]->AsNumber())));
            }
            FScreenshotRequest::RequestScreenshot(Output/(PendingCapture+TEXT(".png")),true,false);Phase=1;
        }
        return;
    }
    if(Phase==1)
    {
        if(!FScreenshotRequest::IsScreenshotRequested())
        {
            if(Steps[Index]->AsObject()->HasField(TEXT("cursor")))
            {
                const auto Cursor=Controller->FrontendCursor;
                // Hidden verification windows paint their Slate tree as part
                // of the screenshot request. Inspect that paint, not a frame
                // before the first requested screenshot.
                if(!Cursor || !Cursor->IsDrawn())
                {Finish(false,TEXT("Frontend cursor was not drawn during the capture: ")+(Cursor?Cursor->DescribeDrawState():TEXT("widget absent")));return;}
                Results.Last()->AsObject()->SetBoolField(TEXT("cursorDrawn"),true);
            }
            ++Index;Phase=0;
        }
        return;
    }
    if(Index>=Steps.Num())
    {
        if(Recording){UAudioMixerBlueprintLibrary::StopRecordingOutput(this,EAudioRecordingExportType::WavFile,TEXT("mixer"),Output);Recording=false;}
        Changed=Now;Phase=2;return;
    }
    const auto S=Steps[Index]->AsObject();if(Now-Started<S->GetNumberField(TEXT("at"))) return;
    const FString Action=S->GetStringField(TEXT("action"));auto* Audio=Controller->MenuAudio.Get();
    FString ReplayMessage;
    uint32 ReplayOpcode = 0;
#if WITH_DEV_AUTOMATION_TESTS
    double SceneAgeMs = 0;
    if (S->TryGetNumberField(TEXT("sceneAgeMs"), SceneAgeMs))
    {
        const auto* Scene = Controller->LoginScene.Get();
        if (!Scene) {Finish(false, TEXT("Scene age step requires the login scene"));return;}
        if (Scene->GetAgeMs() < SceneAgeMs) return;
    }

    constexpr int64 ReplayGuid = 65;
    const auto BeginReplayEntry = [&]()
    {
        auto* Client = Controller->ConnectionManager.Get();
        const auto Selection = Controller->CharSelectWidget;
        if (!Client || Client->AuthSocket.IsValid() || Client->WorldSocket.IsValid() || !Selection ||
            Client->GetState() != EWowSessionState::WorldHaveCharList) return false;
        int64 ChosenGuid = 0;
        // Spy on the real button's submission at the boundary where a disconnected test cannot send.
        const auto Original = Selection->OnCharacterSelected;
        Selection->OnCharacterSelected.BindLambda([&](int64 Guid) { ChosenGuid = Guid; });
        const bool bPressed = Selection->PressStockControl(TEXT("EnterWorld"));
        Selection->OnCharacterSelected = Original;
        if (!bPressed || ChosenGuid != ReplayGuid) return false;
        Controller->ShowLoadingScreen(0);
        Client->PacketHandler.EntityManager.LocalPlayerGuid = ChosenGuid;
        Client->AwaitWorldEntry();
        return Controller->LoadingScreenWidget.IsValid() && Client->GetState() == EWowSessionState::WorldEnteringWorld;
    };
#endif
    if(Action==TEXT("capture")){}
#if WITH_DEV_AUTOMATION_TESTS
    else if (Action == TEXT("pauseScene") || Action == TEXT("resumeScene") || Action == TEXT("inspectScene"))
    {
        const auto* Client = Controller->ConnectionManager.Get();
        auto* Scene = Controller->LoginScene.Get();
        auto* Renderer = Scene ? Scene->GetRenderer() : nullptr;
        if (!Client || Client->GetState() != EWowSessionState::Disconnected ||
            Client->AuthSocket.IsValid() || Client->WorldSocket.IsValid() || Submits ||
            !Controller->LoginWidget || !Renderer)
        {Finish(false, TEXT("Scene timing replay requires an offline login form"));return;}

        UE_LOG(LogTemp, Log, TEXT("LOGIN_REPLAY_SCENE: %s ageMs=%.1f"), *Action, Scene->GetAgeMs());
        if (Action == TEXT("pauseScene"))
        {
            if (SuspendedScene.IsValid() || !Scene->IsActorTickEnabled() || !Renderer->IsComponentTickEnabled())
            {Finish(false, TEXT("The login scene was not ticking before the replay pause"));return;}
            SuspendedScene = Scene;
            // Exercise the first real model update after a wall-clock gap while
            // keeping Slate, the controller and the actual audio mixer running.
            Scene->SetActorTickEnabled(false);
            Renderer->SetComponentTickEnabled(false);
        }
        else if (Action == TEXT("resumeScene"))
        {
            if (SuspendedScene.Get() != Scene || Scene->IsActorTickEnabled() || Renderer->IsComponentTickEnabled())
            {Finish(false, TEXT("The suspended login scene was replaced or kept ticking"));return;}
            Renderer->SetComponentTickEnabled(true);
            Scene->SetActorTickEnabled(true);
        }
        else if (SuspendedScene.Get() != Scene)
        {
            Finish(false, TEXT("The login scene was replaced during the timing replay"));
            return;
        }
    }
    else if (Action == TEXT("beginCharacterLoginReplay"))
    {
        auto* Client = Controller->ConnectionManager.Get();
        if (!Client || Client->GetState() != EWowSessionState::Disconnected || Client->AuthSocket.IsValid() || Client->WorldSocket.IsValid())
        {Finish(false,TEXT("Entry replay requires a disconnected frontend"));return;}
        FWowCharacterInfo Character;
        Character.Guid = ReplayGuid;
        Character.Name = TEXT("Replay");
        Character.Race = 1;
        Character.Class = 1;
        Character.Level = 10;
        Character.ZoneId = 12;
        Client->OnWorldCharacterList({Character});
        if (!BeginReplayEntry()) {Finish(false,TEXT("The first Enter World did not submit the replay character"));return;}
    }
    else if (Action == TEXT("characterLoginRefusal"))
    {
        auto* Client = Controller->ConnectionManager.Get();
        if (!Client || Client->AuthSocket.IsValid() || Client->WorldSocket.IsValid() || Client->GetState() != EWowSessionState::WorldEnteringWorld)
        {Finish(false,TEXT("Refusal requires an outstanding offline world entry"));return;}
        ReplayOpcode = WowOpcode::SMSG_CHARACTER_LOGIN_FAILED;
        Client->PacketHandler.HandlePacket(ReplayOpcode, {});
        if (!Controller->LoadingScreenWidget || Client->GetState() != EWowSessionState::WorldEnteringWorld)
        {Finish(false,TEXT("A truncated refusal changed the loading screen"));return;}
        Client->PacketHandler.HandlePacket(ReplayOpcode, {1}); // AzerothCore LoginFailureReason::NoWorld.
        const auto Selection = Controller->CharSelectWidget;
        if (!Selection || Controller->LoadingScreenWidget || Controller->LoadingWidget ||
            Client->GetState() != EWowSessionState::WorldHaveCharList || Client->GetCachedCharacters().Num() != 1 ||
            Client->PacketHandler.EntityManager.LocalPlayerGuid || Selection->GetSelectedGuid() != ReplayGuid ||
            Selection->IsSubmitting() || Selection->GetStatusText() != TEXT("The world server is unavailable."))
        {Finish(false,TEXT("The refusal did not restore the roster and show the reason"));return;}
        ReplayMessage = Selection->GetStatusText();
    }
    else if (Action == TEXT("retryCharacterLoginReplay"))
    {
        const auto Selection = Controller->CharSelectWidget;
        if (!Selection || !Selection->PressStockControl(TEXT("Dismiss")) || !Selection->GetStatusText().IsEmpty() || !BeginReplayEntry())
        {Finish(false,TEXT("Dismissing the refusal did not re-enable Enter World for the same character"));return;}
    }
    else if (Action == TEXT("completeCharacterLoginReplay"))
    {
        auto* Client = Controller->ConnectionManager.Get();
        if (!Client || Client->AuthSocket.IsValid() || Client->WorldSocket.IsValid() || Client->GetState() != EWowSessionState::WorldEnteringWorld)
        {Finish(false,TEXT("Success replay requires a disconnected retry"));return;}
        ReplayOpcode = WowOpcode::SMSG_LOGIN_VERIFY_WORLD;
        const auto SavedManager = Controller->WorldManager;
        Controller->WorldManager = nullptr;
        Client->PacketHandler.HandlePacket(ReplayOpcode, {0,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,0});
        Controller->WorldManager = SavedManager;
        Client->PacketHandler.HandlePacket(WowOpcode::SMSG_CHARACTER_LOGIN_FAILED, {1});
        if (Client->GetState() != EWowSessionState::WorldInGame || Client->GetLoginRejection().IsSet() ||
            Client->PacketHandler.EntityManager.LocalPlayerGuid != ReplayGuid || Controller->CharSelectWidget)
        {Finish(false,TEXT("The retry did not accept world verification or fell back on a later stale refusal"));return;}
    }
#endif
    else if(Action==TEXT("remember"))
    {
        auto Widget=Controller->LoginWidget;
        if(!Widget){Finish(false,TEXT("Remember-account step requires the login form"));return;}
        Widget->SetCredentials(TEXT("localhost:3730"),TEXT("SampleAccount"),TEXT("sample"));
        const bool Expected=S->GetBoolField(TEXT("expectedRemember"));
        FWowLoginPreferences Before;
        Before.Load();
        const int32 Previous=Submits;
        // Exercise a real change even when a previous replay left the desired
        // checkbox state. This also saves the newly entered sample fields.
        const int32 Clicks=Before.bRememberAccount==Expected?2:1;
        for(int32 I=0;I<Clicks;++I)
            if(!Widget->PressStockControl(TEXT("RememberAccount")))
            {Finish(false,TEXT("Remember-account checkbox input failed"));return;}
        FWowLoginPreferences After;
        if(!After.Load() || After.bRememberAccount!=Expected || After.Server!=TEXT("localhost:3730") ||
            After.AccountName!=(Expected?FString(TEXT("SampleAccount")):FString()) || Submits!=Previous)
        {Finish(false,TEXT("Remember-account preference did not persist independently of login"));return;}
    }
    else if(Action==TEXT("control"))
    {
        const FString Name=S->GetStringField(TEXT("name"));
        const int32 Previous=Submits;
        if(!Controller->LoginWidget || !Controller->LoginWidget->PressStockControl(FName(*Name)))
        {Finish(false,FString::Printf(TEXT("Login control input failed: %s"),*Name));return;}
        FString Option;
        if(S->TryGetStringField(TEXT("option"),Option))
        {
            FString Value;
            if(!Audio->GetUiOption(Option,Value) || Value!=S->GetStringField(TEXT("expectedValue")))
            {Finish(false,FString::Printf(TEXT("Login option did not change: %s"),*Option));return;}
        }
        if(Submits!=Previous){Finish(false,TEXT("Presentation control unexpectedly submitted login"));return;}
    }
    else if(Action==TEXT("expansion"))
    {
        const int32 Version=S->GetIntegerField(TEXT("version"));
        auto Widget=Controller->LoginWidget;
        if (!Widget || Version<0 || Version>=int32(EWowExpansion::Count))
        {Finish(false,TEXT("Invalid expansion step"));return;}
        if (S->HasField(TEXT("server")))
            Widget->SetCredentials(S->GetStringField(TEXT("server")),TEXT("offline"),TEXT("draft"));
        const bool Switching = Version != int32(Widget->GetCurrentExpansion());
        if (Switching) Retired.Add(Controller->LoginScene);
#if WITH_DEV_AUTOMATION_TESTS
        if (S->HasField(TEXT("cancelPendingLogin")))
        {
            auto* Client = Controller->ConnectionManager.Get();
            if (!Client || Client->GetState() != EWowSessionState::Disconnected || Client->AuthSocket || Client->WorldSocket)
            {Finish(false,TEXT("Cancellation replay requires a disconnected frontend"));return;}
            Client->SetState(EWowSessionState::AuthChallengeSent);
            Controller->SetStatusText(TEXT("Connecting..."));
        }
#endif
        if (!Widget->PressStockControl(FName(*FString::Printf(TEXT("Expansion_%d"),Version))) ||
            int32(Widget->GetCurrentExpansion())!=Version)
        {Finish(false,TEXT("Footer did not select the requested expansion"));return;}
        const bool Wrath=Version==int32(EWowExpansion::WrathOfTheLichKing);
        if (!IsValid(Controller->LoginScene) || (Switching && Audio->IsGlueMusicPlaying()))
        {Finish(false,TEXT("Expansion scene or audio lifetime mismatch"));return;}
        if (!Wrath)
        {
            if (Controller->ConnectionManager->GetState() != EWowSessionState::Disconnected ||
                (S->HasField(TEXT("cancelPendingLogin")) && !Widget->GetStatusText().IsEmpty()))
            {Finish(false,TEXT("Preview retained pending login state"));return;}
            const int32 Previous=Submits;
            Widget->AutoSubmit();
            if(Widget->PressStockControl(TEXT("Login")) || Submits!=Previous)
            {Finish(false,TEXT("Preview exposed or dispatched login"));return;}
        }
        else if(S->HasField(TEXT("expectedPort")))
        {
            bool Matched=false;
            Widget->OnLoginSubmit.BindLambda([&](const FString& Host,int32 Port,const FString& User,const FString& Password)
            {Matched=Host==TEXT("localhost") && Port==S->GetIntegerField(TEXT("expectedPort")) && User==TEXT("offline") && Password==TEXT("draft");});
            Widget->PressStockControl(TEXT("Login"));
            Widget->OnLoginSubmit.BindLambda([this](const FString&,int32,const FString&,const FString&){++Submits;});
            if(!Matched){Finish(false,TEXT("Login draft changed across expansion tabs"));return;}
            Widget->SetStatusText(FString());
        }
    }
    else if(Action==TEXT("musicOff")){Audio->SetUiOption(TEXT("sound_enablesfx"),TEXT("0"));Audio->SetUiOption(TEXT("sound_enableambience"),TEXT("0"));Audio->SetUiOption(TEXT("sound_enablemusic"),TEXT("0"));}
    else if(Action==TEXT("musicOn")) Audio->SetUiOption(TEXT("sound_enablemusic"),TEXT("1"));
    else if(Action==TEXT("masterOff")) Audio->SetUiOption(TEXT("sound_mastervolume"),TEXT("0"));
    else if(Action==TEXT("masterOn")) Audio->SetUiOption(TEXT("sound_mastervolume"),TEXT("1"));
    else if(Action==TEXT("quiet")) Audio->SetUiOption(TEXT("sound_musicvolume"),TEXT(".1"));
    else if(Action==TEXT("normal")) Audio->SetUiOption(TEXT("sound_musicvolume"),TEXT(".5"));
    else if(Action==TEXT("options")){if(!Controller->LoginWidget || !Controller->LoginWidget->PressStockControl(TEXT("Options"))){Finish(false,TEXT("Options input failed"));return;}}
    else if(Action==TEXT("invalid")){Controller->LoginWidget->PressStockControl(TEXT("Login"));if(Submits){Finish(false,TEXT("Empty credentials dispatched"));return;}}
    else if(Action==TEXT("error")) Controller->SetStatusText(TEXT("Unable to connect. Please try again later."));
    else if(Action==TEXT("realm"))
    {
        Retired.Add(Controller->LoginScene);TArray<FWowRealmInfo> Realms;FWowRealmInfo R;R.Name=TEXT("Offline QA");Realms.Add(R);Controller->ShowRealmSelectScreen(Realms);++Cycles;
    }
    else if(Action==TEXT("select"))
    {
        Retired.Add(Controller->LoginScene);Retired.Add(Controller->CharacterPreview);
        TArray<FWowCharacterInfo> Characters;
        if(S->HasField(TEXT("sampleCharacter")))
        {
            FWowCharacterInfo Character;Character.Guid=1;Character.Name=TEXT("Preview");Character.Race=1;Character.Class=8;
            Character.Level=1;Character.ZoneId=12;Character.HairStyle=1;Characters.Add(Character);
        }
        Controller->ShowCharacterSelectScreen(Characters);++Cycles;
    }
    else if(Action==TEXT("create")){Retired.Add(Controller->CharacterPreview);Controller->ShowCharacterCreateScreen();++Cycles;}
    else if(Action==TEXT("loading")){Retired.Add(Controller->CharacterPreview);Controller->ClearCurrentScreen();Audio->SetGlueMode(false);++Cycles;}
    else if(Action==TEXT("loadingBar"))
    {
        Retired.Add(Controller->CharacterPreview);Retired.Add(Controller->LoginScene);
        Controller->ShowLoadingScreen(0);Controller->bWaitingForInitialLoad=false;Audio->SetGlueMode(false);++Cycles;
        if(!Controller->LoadingScreenWidget->HasProgressArtwork()) {Finish(false,TEXT("Original loading bar artwork missing"));return;}
        Controller->LoadingScreenWidget->SetProgress(S->GetNumberField(TEXT("progress")),TEXT("Loading terrain..."));
    }
    else if(Action==TEXT("progress"))
    {
        if(!Controller->LoadingScreenWidget) {Finish(false,TEXT("Progress step requires a loading screen"));return;}
        Controller->LoadingScreenWidget->SetProgress(S->GetNumberField(TEXT("progress")),TEXT("Loading terrain..."));
    }
    else if(Action==TEXT("loadingError") || Action==TEXT("loadingAutologinError"))
    {
        if(!Controller->LoadingScreenWidget) {Finish(false,TEXT("Loading error step requires a loading screen"));return;}
        const FString Message=TEXT("Unable to enter the world. Please reconnect.");
        const bool Auto=Action==TEXT("loadingAutologinError");
        if(Auto) Controller->StopAutoLogin(Message); else Controller->OnError(Message);
        const FString Expected=(Auto?FString(TEXT("Autologin stopped: ")):FString(TEXT("Error: ")))+Message;
        if(!Controller->LoginWidget || Controller->LoginWidget->GetStatusText()!=Expected || Controller->LoadingScreenWidget || Controller->LoadingWidget ||
            Controller->bWaitingForInitialLoad || Controller->bAutoLoginActive || Controller->bPendingGroundSnap ||
            Controller->ConnectionManager->GetState()!=EWowSessionState::Disconnected)
        {Finish(false,TEXT("Failed world entry did not return to the login form with a visible error"));return;}
        Controller->LoginWidget->OnLoginSubmit.BindLambda([this](const FString&,int32,const FString&,const FString&){++Submits;});++Cycles;
    }
    else if(Action==TEXT("login"))
    {
        Retired.Add(Controller->CharacterPreview);Retired.Add(Controller->LoginScene);Controller->ShowLoginScreen();Controller->LoginWidget->SetCredentials(TEXT("127.0.0.1:3724"),TEXT(""),TEXT(""));
        Controller->LoginWidget->OnLoginSubmit.BindLambda([this](const FString&,int32,const FString&,const FString&){++Submits;});++Cycles;
    }
    else if(Action==TEXT("gc"))
    {
        CollectGarbage(RF_NoFlags,true);for(const auto& A:Retired) if(A.IsValid()){Finish(false,TEXT("Retired menu actor survived cleanup"));return;}Retired.Reset();
    }
    else {Finish(false,TEXT("Unknown login replay action"));return;}
    auto Row=MakeShared<FJsonObject>();Row->SetStringField(TEXT("action"),Action);Row->SetNumberField(TEXT("elapsed"),Now-Started);
    const TArray<TSharedPtr<FJsonValue>>* Pointer=nullptr;
    if(S->TryGetArrayField(TEXT("cursor"),Pointer) && Pointer->Num()==2 && FSlateApplication::IsInitialized())
    {
        auto& Slate=FSlateApplication::Get();if(!OriginalCursor.IsSet()) OriginalCursor=Slate.GetCursorPos();
        const auto Viewport=GEngine->GameViewport->GetGameViewportWidget();const auto& Geometry=Viewport->GetCachedGeometry();
        const FVector2D Position(Pointer->operator[](0)->AsNumber(),Pointer->operator[](1)->AsNumber());
        Slate.SetCursorPos(Geometry.LocalToAbsolute(Geometry.GetLocalSize()*Position));
    }
    if(Controller->LoadingScreenWidget)
    {
        Row->SetNumberField(TEXT("progress"),Controller->LoadingScreenWidget->GetProgress());
        Row->SetBoolField(TEXT("originalLoadingArtwork"),Controller->LoadingScreenWidget->HasProgressArtwork());
    }
    if(Action==TEXT("remember")) Row->SetBoolField(TEXT("rememberAccount"),S->GetBoolField(TEXT("expectedRemember")));
    if(Action==TEXT("control")) Row->SetStringField(TEXT("control"),S->GetStringField(TEXT("name")));
    if (Action.Contains(TEXT("CharacterLoginReplay")) || ReplayOpcode)
    {
        Row->SetStringField(TEXT("source"), TEXT("offline-packet-replay"));
        Row->SetNumberField(TEXT("sessionState"), int32(Controller->ConnectionManager->GetState()));
        Row->SetNumberField(TEXT("replayCharacter"), ReplayGuid);
        if (ReplayOpcode) Row->SetStringField(TEXT("opcode"), FString::Printf(TEXT("%04X"), ReplayOpcode));
        if (!ReplayMessage.IsEmpty()) Row->SetStringField(TEXT("message"), ReplayMessage);
    }
    Row->SetBoolField(TEXT("playing"),Audio->IsGlueMusicPlaying());Row->SetNumberField(TEXT("pcmBytes"),Audio->GetGlueGeneratedBytes());Row->SetNumberField(TEXT("gain"),Audio->GetMusicGain());Row->SetNumberField(TEXT("effects"),Audio->GetGlueEffectCount());
    FString ExpectedTrack;
    if (S->TryGetStringField(TEXT("expectedTrack"), ExpectedTrack))
    {
        const FString Track = FPaths::GetCleanFilename(Audio->GetGlueMusicPath());
        Row->SetStringField(TEXT("track"), Track);
        if (!Controller->LoginScene || !Audio->IsGlueMusicPlaying() || !Audio->GetGlueGeneratedBytes() || Track != ExpectedTrack)
        {Finish(false, TEXT("Wrong or silent login theme: ") + Track);return;}
    }
    int32 Scenes=0,Previews=0,Audios=0;for(TActorIterator<AWowLoginScene> It(GetWorld());It;++It) ++Scenes;for(TActorIterator<AWowCharacterPreview> It(GetWorld());It;++It) ++Previews;for(TActorIterator<AWowAudioManager> It(GetWorld());It;++It) ++Audios;
    Row->SetNumberField(TEXT("scenes"),Scenes);Row->SetNumberField(TEXT("previews"),Previews);
    if(Scenes>1 || Previews>1 || Audios!=1 || (Scenes && Previews)){Finish(false,TEXT("Duplicate menu resource owner"));return;}
    if(Controller->LoginScene)
    {
        auto* Scene=Controller->LoginScene.Get();const auto* Renderer=Scene->GetRenderer();Row->SetNumberField(TEXT("ageMs"),Scene->GetAgeMs());Row->SetNumberField(TEXT("particles"),Renderer->GetParticleCount());
#if WITH_DEV_AUTOMATION_TESTS
        if (S->HasField(TEXT("sceneAgeMs")))
        {
            Row->SetBoolField(TEXT("sceneTicking"), Scene->IsActorTickEnabled());
            Row->SetBoolField(TEXT("rendererTicking"), Renderer->IsComponentTickEnabled());
        }
#endif
        Row->SetStringField(TEXT("camera"),Scene->GetCameraPosition().ToString());
        const auto& Model = *Scene->GetModel();
        const auto& Positions = Model.Cameras[0].PositionTrack.Sequences;
        const int32 Keys = Positions.IsEmpty() ? 0 : Positions[0].Keys.Num();
        const bool Wrath = Controller->LoginWidget->GetCurrentExpansion() == EWowExpansion::WrathOfTheLichKing;
        Row->SetNumberField(TEXT("cameraKeys"), Keys);
        Row->SetNumberField(TEXT("emitters"), Renderer->GetEmitterCount());
        if (Keys < (Wrath ? 2 : 1)) {Finish(false,TEXT("Login camera keys missing"));return;}
        if (S->HasField(TEXT("sequenceMs")) && (Model.Animations.IsEmpty() ||
            Model.Animations[0].Length != uint32(S->GetIntegerField(TEXT("sequenceMs"))) || !Renderer->GetGeometryCount()))
        {Finish(false,TEXT("Login model sequence or geometry mismatch"));return;}
        if (S->HasField(TEXT("sequenceMs")) && Renderer->GetEmitterCount() != Model.ParticleEmitters.Num())
        {Finish(false,TEXT("Incomplete login particle emitter set"));return;}
    }
    Results.Add(MakeShared<FJsonValueObject>(Row));FString CaptureName;
    if(S->TryGetStringField(TEXT("capture"),CaptureName))
    {
        if(S->HasField(TEXT("cursor")) || Action==TEXT("loadingBar") || Action==TEXT("progress") || Action==TEXT("realm") || Action==TEXT("select") || Action==TEXT("create") || Action==TEXT("login") || Action==TEXT("expansion") || Action.Contains(TEXT("CharacterLoginReplay")) || ReplayOpcode){PendingCapture=CaptureName;Changed=Now;Phase=3;}
        else {FScreenshotRequest::RequestScreenshot(Output/(CaptureName+TEXT(".png")),true,false);Phase=1;}
    }
    else ++Index;
}
void AWowLoginTestGameMode::Finish(bool Passed,const FString& Failure)
{
    if(Finished) return;Finished=true;
    if(OriginalCursor.IsSet() && FSlateApplication::IsInitialized()) {FSlateApplication::Get().SetCursorPos(*OriginalCursor);OriginalCursor.Reset();}
    if(Recording){UAudioMixerBlueprintLibrary::StopRecordingOutput(this,EAudioRecordingExportType::WavFile,TEXT("mixer"),Output);Recording=false;}
    auto Root=MakeShared<FJsonObject>();Root->SetBoolField(TEXT("passed"),Passed);Root->SetStringField(TEXT("failure"),Failure);Root->SetNumberField(TEXT("cycles"),Cycles);
    Root->SetBoolField(TEXT("networkLogin"),false);Root->SetBoolField(TEXT("actionsAreSpies"),true);Root->SetArrayField(TEXT("steps"),Results);
    FString Text;FJsonSerializer::Serialize(Root,TJsonWriterFactory<>::Create(&Text));FFileHelper::SaveStringToFile(Text,*(Output/TEXT("runtime.json")));
    // Tick tasks for the later tick groups may already be queued. Let the
    // engine reclaim destroyed actors after the frame, never GC them here.
    if(Controller){Controller->ClearCurrentScreen();Controller->Destroy();Controller=nullptr;}
    UE_LOG(LogTemp,Log,TEXT("LOGIN_REPLAY_%s: %s"),Passed?TEXT("PASS"):TEXT("FAIL"),*Failure);FPlatformMisc::RequestExitWithStatus(false,Passed?0:3);
}
void AWowLoginTestGameMode::EndPlay(const EEndPlayReason::Type Reason)
{
    if(OriginalCursor.IsSet() && FSlateApplication::IsInitialized()) {FSlateApplication::Get().SetCursorPos(*OriginalCursor);OriginalCursor.Reset();}
    if(Controller){Controller->Destroy();Controller=nullptr;}Super::EndPlay(Reason);
}
