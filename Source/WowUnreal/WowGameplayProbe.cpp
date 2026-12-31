#include "WowGameplayController.h"
#include "WowWorldCinematic.h"
#include "WowConnectionManager.h"
#include "WowUiTestPeer.h"
#include "WowQaPlayerFixtures.h"
#include "WowGameUI.h"
#include "WowUIManager.h"
#include "WowKeyBindings.h"
#include "WowCombatTextUi.h"
#include "WowInventoryManager.h"
#include "WowLuaVM.h"
#include "WowFrameManager.h"
#include "WowEventSystem.h"
#include "WowWorldCollision.h"
#include "WowWorldManager.h"
#include "WowOutdoorWaterSubsystem.h"
#include "Formats/Dbc/DbcStore.h"
#include "WowSkyManager.h"
#include "WowSkyboxSelection.h"
#include "Mpq/MpqManager.h"
#include "WowSpellMissile.h"
#include "WowPlayerCharacter.h"
#include "WowPlayerMovementComponent.h"
#include "WowLocalMovementTransitions.h"
#include "WowAnimationController.h"
#include "WowCharacterBuilder.h"
#include "WowM2AnimInstance.h"
#include "WowM2EmitterComponent.h"
#include "WowItemMotionTrailComponent.h"
#include "WowGraphicsSnapshot.h"
#include "WowViewDepthSnapshot.h"
#include "WowSpellDepthProbe.h"
#include "WowWmoPortalSnapshot.h"
#include "WowLoginScene.h"
#include "WowLoginController.h"
#include "WowLoginWidget.h"
#include "WowCharacterPreview.h"
#include "WowAudioManager.h"
#include "ProceduralMeshComponent.h"
#include "GameFramework/SpringArmComponent.h"
#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "Camera/PlayerCameraManager.h"
#include "Components/ExponentialHeightFogComponent.h"
#include "EngineUtils.h"
#include "Engine/SkeletalMesh.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "WowOpcodes.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/App.h"
#include "Misc/Crc.h"
#include "RenderTimer.h"
#include "RHIStats.h"
#include "HAL/PlatformMemory.h"
#include "DynamicRHI.h"
#include "CoreGlobals.h"
#include "EnhancedInputComponent.h"
#include "EnhancedInputSubsystems.h"
#include "InputAction.h"
#include "Engine/LocalPlayer.h"
#include "Coord/WowCoordinate.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/BoxComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/TextBlock.h"
#include "Components/ProgressBar.h"
#include "Components/Image.h"
#include "Components/PanelWidget.h"
#include "Engine/Texture2D.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Components/CanvasPanelSlot.h"
#include "Engine/World.h"
#include "Engine/GameViewportClient.h"
#include "Widgets/SViewport.h"
#include "Widgets/Text/STextBlock.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Rendering/DrawElements.h"
#include "Types/PaintArgs.h"
#include "Fonts/CompositeFont.h"
#include "Layout/Children.h"
#include "Layout/WidgetPath.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "HAL/FileManager.h"
#include "UObject/GarbageCollection.h"
#include "UnrealClient.h"
#include "Framework/Application/SlateApplication.h"
#include "Framework/Application/SlateUser.h"
#include "Framework/Application/IInputProcessor.h"
#if PLATFORM_WINDOWS
#include "GenericPlatform/GenericWindow.h"
#include "Windows/WindowsHWrapper.h"
#endif

// Native probe callbacks drive the test. Consume physical input in this test
// process so typing or moving the mouse in other apps cannot steer its player.
class FWowProbeInputGuard final : public IInputProcessor
{
public:
    bool SyntheticText=false;
    bool SyntheticPointer=false;
    void Tick(float,FSlateApplication&,TSharedRef<ICursor>) override {}
    bool HandleKeyDownEvent(FSlateApplication&,const FKeyEvent&) override { return !SyntheticText; }
    bool HandleKeyUpEvent(FSlateApplication&,const FKeyEvent&) override { return !SyntheticText; }
    bool HandleAnalogInputEvent(FSlateApplication&,const FAnalogInputEvent&) override { return true; }
    bool HandleMouseMoveEvent(FSlateApplication&,const FPointerEvent&) override { return !SyntheticPointer; }
    bool HandleMouseButtonDownEvent(FSlateApplication&,const FPointerEvent&) override { return !SyntheticPointer; }
    bool HandleMouseButtonUpEvent(FSlateApplication&,const FPointerEvent&) override { return !SyntheticPointer; }
    bool HandleMouseButtonDoubleClickEvent(FSlateApplication&,const FPointerEvent&) override { return true; }
    bool HandleMouseWheelOrGestureEvent(FSlateApplication&,const FPointerEvent&,const FPointerEvent*) override { return !SyntheticPointer; }
};

namespace
{
TSharedPtr<SWidget> FindVisibleWidget(TSharedRef<SWidget> Root, TFunctionRef<bool(SWidget&)> Match)
{
    if (!Root->GetVisibility().IsVisible()) return nullptr;
    if (Match(Root.Get())) return Root;
    FChildren* Children = Root->GetChildren();
    for (int32 Index = 0; Children && Index < Children->Num(); ++Index)
        if (auto Found = FindVisibleWidget(Children->GetChildAt(Index), Match)) return Found;
    return nullptr;
}
}

#if !UE_BUILD_SHIPPING
// Only the coordinator-owned peer may drive the other side of a live vault
// notification test. There is deliberately no arbitrary payload or target.
static bool SendGuildSyncFixture(UWowConnectionManager& Connection, const FString& Action)
{
    const auto& Packets = Connection.PacketHandler;
    const auto Realms = Connection.GetCachedRealms();
    const auto* Player = Packets.EntityManager.GetLocalPlayer();
    const auto* Guild = Player ? Packets.Guilds.Find(Player->GetField(PlayerField::GUILD_ID)) : nullptr;
    if (Realms.Num() != 1 || Realms[0].Address != TEXT("127.0.0.1") || Realms[0].Port != 8085 ||
        !Connection.GetAccountName().StartsWith(TEXT("QA_UI_")) || Connection.GetCharacterName() != TEXT("Bankkeeper") ||
        !Guild || Guild->Name != TEXT("Vault Packet QA") || Player->GetField(PlayerField::GUILD_RANK) != 0 ||
        Connection.GetState() != EWowSessionState::WorldInGame || !Packets.GuildBankOpen ||
        Packets.GuildBankTabNames.Num() != 2 || !Packets.GuildBankGuid) return false;

    TArray<uint8> Body;
    const auto Write = [&Body](auto Value) { Body.Append(reinterpret_cast<const uint8*>(&Value), sizeof(Value)); };
    const auto WriteText = [&Body](const ANSICHAR* Text) {
        Body.Append(reinterpret_cast<const uint8*>(Text), FCStringAnsi::Strlen(Text) + 1);
    };
    if (Action == TEXT("grant") || Action == TEXT("revoke"))
    {
        Write(uint32(4));
        Write(uint32(0x43));
        WriteText("Quartermaster");
        Write(uint32(0));
        for (int32 Tab = 0; Tab < 6; ++Tab)
        {
            Write(uint32(Tab == 0 || (Tab == 1 && Action == TEXT("grant"))));
            Write(uint32(Tab < 2 ? 3 : 0));
        }
        Connection.SendRawPacket(0x231, Body); // GuildSetRankPermissions
        return true;
    }

    Write(Packets.GuildBankGuid);
    if (Action == TEXT("deposit") || Action == TEXT("withdraw"))
    {
        const bool Deposit = Action == TEXT("deposit");
        if (Packets.GuildBankMoney != (Deposit ? 123456 : 123579)) return false;
        Write(uint32(123));
        Connection.SendRawPacket(Deposit ? 0x3EC : 0x3ED, Body);
    }
    else if (Action == TEXT("rename") || Action == TEXT("restore_tab"))
    {
        const bool Rename = Action == TEXT("rename");
        if (Packets.GuildBankTabNames[0].Name != (Rename ? TEXT("Supplies") : TEXT("Shared"))) return false;
        Write(uint8(0));
        WriteText(Rename ? "Shared" : "Supplies");
        WriteText(Rename ? "Interface\\Icons\\INV_Misc_Coin_01" : "Interface\\Icons\\INV_Misc_Bag_10");
        Connection.SendRawPacket(0x3EB, Body);
    }
    else if (Action == TEXT("replace_equal_stack") || Action == TEXT("swap_then_withdraw_reserve"))
    {
        const bool bWithdrawAfterSwap = Action == TEXT("swap_then_withdraw_reserve");
        if (!Packets.CanViewGuildBankTab(0) || !Packets.CanViewGuildBankTab(1) ||
            !Packets.GuildBankTabLoaded[0] || !Packets.GuildBankTabLoaded[1]) return false;
        const auto* Wool = Packets.GuildBankItems[0].Find(13);
        const auto* Linen = Packets.GuildBankItems[1].Find(13);
        if (!Wool || Wool->ItemId != 2592 || Wool->Count != 7 ||
            !Linen || Linen->ItemId != 2589 || Linen->Count != 7) return false;
        if (bWithdrawAfterSwap && (Packets.IsGuildBankRefreshing() || Connection.HasCursorPayload())) return false;
        Write(uint8(1)); // BankOnly
        Write(uint8(0)); Write(uint8(13)); Write(Wool->ItemId);
        Write(uint8(1)); Write(uint8(13)); Write(Linen->ItemId);
        Write(uint8(0)); Write(uint32(0));
        // The fixture swap leaves the local slot snapshot and pending state intact.
        // The next send uses the ordinary right-click path before either reply is processed.
        Connection.SendRawPacket(WowOpcode::CMSG_GUILD_BANK_SWAP_ITEMS, Body);
        if (bWithdrawAfterSwap)
            return Connection.WithdrawGuildBankItem(1, 13) == FWowPacketHandler::EGuildBankWithdrawal::Sent;
    }
    else if (Action == TEXT("move") || Action == TEXT("restore_item") ||
             Action == TEXT("cross_move") || Action == TEXT("cross_restore") ||
             Action == TEXT("split_move") || Action == TEXT("split_restore") || Action == TEXT("split_reject"))
    {
        const bool Reject = Action == TEXT("split_reject");
        const bool Split = Action == TEXT("split_move") || Reject;
        const bool Merge = Action == TEXT("split_restore");
        const bool Forward = Action == TEXT("move") || Action == TEXT("cross_move") || Split;
        const uint8 From = Forward ? 13 : 12;
        const uint8 To = Forward && !Reject ? 12 : 13;
        const uint8 FromTab = Action == TEXT("cross_restore") || Merge ? 1 : 0;
        const uint8 ToTab = Action == TEXT("cross_move") || Split ? 1 : 0;
        if (!Packets.CanViewGuildBankTab(FromTab) || !Packets.CanViewGuildBankTab(ToTab) ||
            !Packets.GuildBankTabLoaded[FromTab] || !Packets.GuildBankTabLoaded[ToTab]) return false;
        const auto* Stack = Packets.GuildBankItems[FromTab].Find(From);
        if (!Stack || Stack->ItemId != 2592 || Stack->Count != (Merge ? 3 : 7)) return false;
        const auto* Destination = Packets.GuildBankItems[ToTab].Find(To);
        // Only the two seeded stacks may participate, even for the expected rejection.
        if (Reject || Merge)
        {
            if (!Destination || Destination->ItemId != (Reject ? 2589u : 2592u) ||
                Destination->Count != (Reject ? 11 : 4)) return false;
        }
        else if (Destination) return false;
        Write(uint8(1)); // BankOnly
        Write(ToTab); Write(To); Write(uint32(Destination ? Destination->ItemId : 0));
        Write(FromTab); Write(From); Write(Stack->ItemId);
        Write(uint8(0)); Write(int32(Split ? 3 : 0));
        Connection.SendRawPacket(0x3E9, Body);
    }
    else return false;
    return true;
}

static const FWowPlayerEntity* VaultInterruptionFixture(UWowConnectionManager& Connection)
{
    auto& Bank = Connection.PacketHandler;
    const auto* Player = Bank.EntityManager.GetLocalPlayer();
    const auto* Guild = Bank.Guilds.Find(1);
    const auto* Object = Bank.EntityManager.FindGameObject(Bank.GuildBankGuid);
    const auto Realms = Connection.GetCachedRealms();
    if (Realms.Num() != 1 || Realms[0].Address != TEXT("127.0.0.1") || Realms[0].Port != 8085 ||
        !Connection.GetAccountName().StartsWith(TEXT("QA_UI_")) || !Player ||
        Player->GetField(PlayerField::GUILD_ID) != 1 || !Guild || Guild->Name != TEXT("Vault Packet QA") ||
        Connection.GetState() != EWowSessionState::WorldInGame || !Bank.GuildBankOpen || Bank.IsGuildBankRefreshing() ||
        !Object || Object->Entry != 187329 || Object->GetGameObjectType() != WowGameObjectType::GUILD_BANK ||
        Bank.GuildBankTabNames.Num() != 2 || Bank.GuildBankTabNames[0].Name != TEXT("Supplies") ||
        Bank.GuildBankTabNames[1].Name != TEXT("Reserve") || Bank.GuildBankMoney != 123456) return nullptr;

    const uint32 Rank = Player->GetField(PlayerField::GUILD_RANK);
    const FString Character = Connection.GetCharacterName();
    const bool bMember = Character == TEXT("Banktester") && Player->Guid == 1 && Rank == 4;
    const bool bLeader = Character == TEXT("Bankkeeper") && Player->Guid == 2 && Rank == 0;
    return bMember || bLeader ? Player : nullptr;
}

static TSharedPtr<FJsonObject> VaultInterruptionSnapshot(const UWowConnectionManager& Connection, const FWowPlayerEntity& Player)
{
    const auto& Bank = Connection.PacketHandler;
    auto Snapshot = MakeShared<FJsonObject>();
    Snapshot->SetNumberField(TEXT("playerCopper"), Player.GetCoinage());
    Snapshot->SetNumberField(TEXT("vaultCopper"), double(Bank.GuildBankMoney));
    Snapshot->SetBoolField(TEXT("cursorHasPayload"), Connection.HasCursorPayload());
    TArray<TSharedPtr<FJsonValue>> Inventory, Tabs;
    for (const auto* Item : Bank.EntityManager.GetInventoryItems(false, false))
    {
        auto Stack = MakeShared<FJsonObject>();
        Stack->SetStringField(TEXT("guid"), FString::Printf(TEXT("%llu"), Item->Guid));
        Stack->SetNumberField(TEXT("entry"), Item->Entry);
        Stack->SetNumberField(TEXT("count"), Item->GetStackCount());
        Inventory.Add(MakeShared<FJsonValueObject>(Stack));
    }
    for (uint8 Tab = 0; Tab < 2; ++Tab)
    {
        auto TabState = MakeShared<FJsonObject>();
        TabState->SetBoolField(TEXT("viewable"), Bank.CanViewGuildBankTab(Tab));
        TabState->SetBoolField(TEXT("loaded"), Bank.GuildBankTabLoaded[Tab]);
        TabState->SetNumberField(TEXT("remaining"), Bank.GuildBankRemainingWithdraw[Tab]);
        TArray<TSharedPtr<FJsonValue>> Slots;
        for (const auto& Pair : Bank.GuildBankItems[Tab])
        {
            auto Slot = MakeShared<FJsonObject>();
            Slot->SetNumberField(TEXT("slot"), Pair.Key);
            Slot->SetNumberField(TEXT("entry"), Pair.Value.ItemId);
            Slot->SetNumberField(TEXT("count"), Pair.Value.Count);
            Slots.Add(MakeShared<FJsonValueObject>(Slot));
        }
        TabState->SetArrayField(TEXT("slots"), Slots);
        Tabs.Add(MakeShared<FJsonValueObject>(TabState));
    }
    Snapshot->SetArrayField(TEXT("inventory"), Inventory);
    Snapshot->SetArrayField(TEXT("tabs"), Tabs);
    return Snapshot;
}

static void SendVaultRejectionFixture(UWowConnectionManager& Connection, bool bWithdrawMoney)
{
    TArray<uint8> Body;
    const auto Write = [&Body](auto Value) { Body.Append(reinterpret_cast<const uint8*>(&Value), sizeof(Value)); };
    Write(Connection.PacketHandler.GuildBankGuid);
    if (bWithdrawMoney)
    {
        Write(uint32(123457)); // The preserved fixture balance is one copper below this request.
        Connection.SendRawPacket(0x03ED, Body);
    }
    else
    {
        Write(uint8(0)); // BankOnly
        Write(uint8(1)); // Reserve
        Write(uint8(13));
        Write(uint32(2589));
        Write(uint8(1)); // AutoStore
        Write(int32(11));
        Write(uint8(1)); // To character
        Write(int32(0)); // Entire stack
        Connection.SendRawPacket(0x03E9, Body);
    }
}
#endif

// Explicit development probe. It invokes the same controller/UI callbacks as
// ordinary input, waits for server state, captures rendered frames and exits.
// The opt-in QA peer can create/delete its own coordinator-owned character.
// Database setup and restoration are performed by the external coordinator.
struct FWowGameplayProbe
{
    TSharedPtr<FJsonObject> Spec;
    TArray<TSharedPtr<FJsonValue>> Steps, Results;
    FString Output, Failure;
    int32 Index=0;
    double Started=FPlatformTime::Seconds(), StepStarted=0;
    bool bInvoked=false, bFinished=false;
    bool bVerifiedCharacter=false;
    FString FirstAudioOutput, PreviousAudioOutput, PendingAudioOutput;
    uint32 AudioPlaybackId = 0;
    uint64 AudioBytesAtOpen = 0, PreviousAudioBytes = 0;
#if !UE_BUILD_SHIPPING
    FWowWmoRenderMask WmoRenderMask;
    struct FInputFrame
    {
        uint64 EngineFrame = GFrameCounter;
        double Time = FPlatformTime::Seconds();
    };
    bool bMeasureFirstControllable = false;
    FWowSpellAlphaSamples SpellAlphaSamples;
    TOptional<FInputFrame> WorldVerifyFrame, WaitWorldFrame, WaitFloorFrame;

    struct FRemotePlayerPose
    {
        TWeakObjectPtr<AActor> Actor;
        FVector InitialNetwork = FVector::ZeroVector;
        FVector GroundNetwork = FVector::ZeroVector;
        double CreateAt = 0.0;
        double FirstRelayAt = 0.0;
        double RelayAt = 0.0;
        double LandingAt = 0.0;
        double StoppedAt = 0.0;
        double PeakNetworkRiseCm = 0.0;
        double PeakVisualRiseCm = 0.0;
        bool bSawAirborne = false;
    } RemotePlayerPose;

    bool ObserveRemotePlayerPose(AWowGameplayController& C, const FJsonObject& Step, double Now)
    {
        const FString Phase = Step.GetStringField(TEXT("phase"));
        const FString Label = Step.GetStringField(TEXT("label"));
        const uint64 Guid = static_cast<uint64>(Step.GetIntegerField(TEXT("guid")));
        auto& Entities = C.ConnectionManager->PacketHandler.EntityManager;
        const auto* Player = Entities.FindPlayer(Guid);
        AActor* Actor = C.SpawnedEntityActors.FindRef(Guid).Get();
        if (!Player || Guid == Entities.LocalPlayerGuid || Player->GetHealth() <= 0)
            return false;

        const auto& Move = Player->Movement;
        auto& Pose = RemotePlayerPose;
        const FVector Network = FWowCoordinate::WowToUE(Move.Position);
        if (Phase == TEXT("entry"))
        {
            if (!Move.bPositionFromCreate)
            {
                Failure = TEXT("Observer missed the remote player's create before the first position relay");
                return false;
            }
            if (!bInvoked)
            {
                bInvoked = true;
                Pose = {};
                Pose.CreateAt = Now;
                Pose.InitialNetwork = Network;
                const auto Row = MakeShared<FJsonObject>();
                Row->SetStringField(TEXT("guid"), LexToString(Guid));
                Row->SetNumberField(TEXT("frame"), double(GFrameCounter));
                Row->SetNumberField(TEXT("networkZCm"), Network.Z);
                Row->SetBoolField(TEXT("modelReady"), IsValid(Actor));
                Inspections->SetObjectField(Label + TEXT("-create-packet"), Row);
                if (FMath::Abs(Move.Position.Z - Step.GetNumberField(TEXT("initialZ"))) > 0.02)
                {
                    Failure = TEXT("Remote create carried a different Z from the fixture");
                    return false;
                }
            }
        }
        if (!IsValid(Actor)) return false;

        const bool bAirborne = (Move.MoveFlags & (WowMovementFlags::FALLING | WowMovementFlags::FALLING_FAR)) != 0;
        constexpr uint32 Locomotion = WowLocalMovement::VerticalMask |
            WowLocalMovement::VerticalModes | WowMovementFlags::ON_TRANSPORT | WowMovementFlags::DISABLE_GRAVITY |
            WowMovementFlags::HOVER;
        if (Guid == C.ControlledUnitGuid || Player->VehicleId || Move.bHasActiveSpline || Move.TransportGuid ||
            Move.KnockbackReceivedAt > 0.0 || (Move.MoveFlags & Locomotion) ||
            (Phase != TEXT("walk") && (Move.MoveFlags & WowLocalMovement::HorizontalMask)))
        {
            Failure = TEXT("Unexpected movement mode during remote player pose check");
            return false;
        }

        const FVector Actual = Actor->GetActorLocation();
        const double ErrorCm = FVector::Dist(Actual, Network);
        const auto Record = [&](const FString& Suffix, double At)
        {
            const auto Row = MakeShared<FJsonObject>();
            Row->SetStringField(TEXT("guid"), LexToString(Guid));
            Row->SetNumberField(TEXT("frame"), double(GFrameCounter));
            Row->SetNumberField(TEXT("elapsedSeconds"), Now - At);
            Row->SetStringField(TEXT("visualWoW"), FWowCoordinate::UEToWow(Actual).ToString());
            Row->SetStringField(TEXT("networkWoW"), Move.Position.ToString());
            Row->SetNumberField(TEXT("visualZCm"), Actual.Z);
            Row->SetNumberField(TEXT("networkZCm"), Network.Z);
            Row->SetNumberField(TEXT("errorCm"), ErrorCm);
            Row->SetNumberField(TEXT("verticalErrorCm"), Actual.Z - Network.Z);
            Row->SetNumberField(TEXT("peakNetworkRiseCm"), RemotePlayerPose.PeakNetworkRiseCm);
            Row->SetNumberField(TEXT("peakVisualRiseCm"), RemotePlayerPose.PeakVisualRiseCm);
            Row->SetBoolField(TEXT("airborne"), bAirborne);
            Row->SetBoolField(TEXT("positionFromCreate"), Move.bPositionFromCreate);
            Inspections->SetObjectField(Label + Suffix, Row);
            UE_LOG(LogTemp, Log, TEXT("GameplayProbe: remote pose %s guid=%llu visualZCm=%.2f networkZCm=%.2f errorCm=%.2f"),
                *(Label + Suffix), Guid, Actual.Z, Network.Z, ErrorCm);
        };
        constexpr double SettleSeconds = 0.7;
        constexpr double MaxPositionErrorCm = 5.0;
        if (Phase == TEXT("entry"))
        {
            const double Age = Now - Pose.CreateAt;
            const double FloorZ = Step.GetNumberField(TEXT("floorZ")) * FWowCoordinate::SCALE;
            if (bAirborne || FVector::Dist2D(Actual, Pose.InitialNetwork) > MaxPositionErrorCm ||
                FMath::Abs(Actual.Z - FloorZ) > MaxPositionErrorCm)
            {
                Record(TEXT("-pre-relay"), Pose.CreateAt);
                Failure = TEXT("Remote create did not render on its own floor before the first position relay");
                return false;
            }
            if (Age < Step.GetNumberField(TEXT("minCreateSeconds"))) return false;
            Pose.Actor = Actor;
            Record(TEXT("-pre-relay"), Pose.CreateAt);
            FString CaptureName;
            if (Step.TryGetStringField(TEXT("captureName"), CaptureName) && FrameFromSide(C, *Actor, 400.0))
                FScreenshotRequest::RequestScreenshot(Output / (CaptureName + TEXT(".png")), true, false);
            return true;
        }

        if (Phase == TEXT("spawn") && !bInvoked)
        {
            bInvoked = true;
            Pose = {};
            Pose.Actor = Actor;
            Pose.InitialNetwork = Network;
            Record(TEXT("-created"), Now);
            if (bAirborne || FMath::Abs(Move.Position.Z - Step.GetNumberField(TEXT("initialZ"))) > .02)
                Failure = TEXT("Observer missed the remote player's initial network pose");
            return false;
        }
        if (Pose.Actor.Get() != Actor)
        {
            Failure = TEXT("Remote player actor changed during the pose check");
            return false;
        }

        if (Phase == TEXT("spawn"))
        {
            if (bAirborne || FVector::Dist2D(Pose.InitialNetwork, Network) > 5.0)
            {
                Failure = TEXT("Remote player moved before the stationary spawn check");
                return false;
            }
            if (Pose.RelayAt == 0.0)
            {
                if (Pose.InitialNetwork.Z - Network.Z < 40.0) return false;
                Pose.RelayAt = Now;
                Pose.GroundNetwork = Network;
                Record(TEXT("-relay"), Now);
                return false;
            }
            if (Now - Pose.RelayAt < SettleSeconds) return false;
            Record(TEXT("-settled"), Pose.RelayAt);
            if (FVector::Dist(Pose.GroundNetwork, Network) > MaxPositionErrorCm || ErrorCm > MaxPositionErrorCm)
                Failure = TEXT("Remote player did not visually converge after the first stationary position correction");
            return Failure.IsEmpty();
        }

        if (Phase == TEXT("relay"))
        {
            if (Move.bPositionFromCreate) return false;
            if (Pose.FirstRelayAt == 0.0)
            {
                Pose.FirstRelayAt = Now;
                Record(TEXT("-first-relay"), Pose.CreateAt);
            }
            const double FloorZ = Step.GetNumberField(TEXT("floorZ")) * FWowCoordinate::SCALE;
            if (bAirborne || FVector::Dist2D(Network, Pose.InitialNetwork) > MaxPositionErrorCm)
            {
                Failure = TEXT("Remote player moved before the settled entry measurement");
                return false;
            }
            if (FMath::Abs(Network.Z - FloorZ) > MaxPositionErrorCm) return false;
            if (Pose.RelayAt == 0.0)
            {
                Pose.RelayAt = Now;
                Pose.GroundNetwork = Network;
                Record(TEXT("-relay"), Pose.FirstRelayAt);
                return false;
            }
            if (Now - Pose.RelayAt < SettleSeconds) return false;
            Record(TEXT("-settled"), Pose.RelayAt);
            if (ErrorCm > MaxPositionErrorCm)
                Failure = TEXT("Remote player did not visually converge after its first settled position relay");
            return Failure.IsEmpty();
        }

        if (Phase == TEXT("walk"))
        {
            if (!Pose.bSawAirborne || Pose.LandingAt == 0.0 || bAirborne)
            {
                Failure = TEXT("Remote walk requires a completed jump and a grounded player");
                return false;
            }
            if ((Move.MoveFlags & WowLocalMovement::HorizontalMask) || FVector::Dist2D(Network, Pose.GroundNetwork) < 150.0)
            {
                Pose.StoppedAt = 0.0;
                return false;
            }
            if (Pose.StoppedAt == 0.0) Pose.StoppedAt = Now;
            if (Now - Pose.StoppedAt < SettleSeconds) return false;
            Record(TEXT("-settled"), Pose.StoppedAt);
            if (ErrorCm > MaxPositionErrorCm) Failure = TEXT("Remote player did not reach the network stop position");
            return Failure.IsEmpty();
        }
        if ((Phase != TEXT("jump") && Phase != TEXT("rise")) || Pose.RelayAt == 0.0)
        {
            Failure = TEXT("Remote jump measurement requires a completed spawn measurement");
            return false;
        }
        if (bAirborne)
        {
            if (!Pose.bSawAirborne) Record(TEXT("-airborne"), Now);
            Pose.bSawAirborne = true;
            Pose.PeakNetworkRiseCm = FMath::Max(Pose.PeakNetworkRiseCm, Network.Z - Pose.GroundNetwork.Z);
            Pose.PeakVisualRiseCm = FMath::Max(Pose.PeakVisualRiseCm, Actual.Z - Pose.GroundNetwork.Z);
            if (Phase == TEXT("rise") && Pose.PeakVisualRiseCm >= 130.0)
            {
                Record(TEXT("-visible"), Now);
                return true;
            }
            return false;
        }
        if (!Pose.bSawAirborne) return false;
        if (Phase == TEXT("rise"))
        {
            Failure = TEXT("Remote jump ended before the model rose 130 cm");
            return false;
        }
        if (Pose.LandingAt == 0.0)
        {
            Pose.LandingAt = Now;
            Record(TEXT("-landing"), Now);
            return false;
        }
        if (Now - Pose.LandingAt < SettleSeconds) return false;
        Record(TEXT("-settled"), Pose.LandingAt);
        if (FVector::Dist(Pose.GroundNetwork, Network) > MaxPositionErrorCm || ErrorCm > MaxPositionErrorCm ||
            Pose.PeakNetworkRiseCm < 140.0 || FMath::Abs(Pose.PeakVisualRiseCm - Pose.PeakNetworkRiseCm) > 0.15 * Pose.PeakNetworkRiseCm)
            Failure = TEXT("Remote jump lacked visible lift or did not return to the stationary ground pose");
        return Failure.IsEmpty();
    }
    TOptional<FInputFrame> FirstControllableFrame, FirstGroundedControllableFrame;

    void ObserveInput(AWowGameplayController& C, bool bGamePaused)
    {
        if (!bMeasureFirstControllable || !WorldVerifyFrame || FirstGroundedControllableFrame || bFinished || bGamePaused) return;
        const auto* Character = Cast<AWowPlayerCharacter>(C.GetPawn());
        const auto* Connection = C.ConnectionManager.Get();
        if (!Character || !Character->IsLocallyControlled() || !Connection
            || Connection->GetState() != EWowSessionState::WorldInGame) return;
        const auto& Packets = Connection->PacketHandler;
        const auto* Local = Packets.EntityManager.GetLocalPlayer();
        if (!Local || !Local->Guid || Packets.GetActiveMover() != Local->Guid || C.ControlledUnitMover.IsValid()
            || Local->IsOnTaxi() || Packets.GetRiddenVehicle(Local)) return;
        if (C.bDeferSpawnTeleport || C.bHasDeferredSpawn || !C.bHasServerPosition || C.bAwaitingTransportWorldSpawn
            || !Character->GetActorEnableCollision() || C.IsMoveInputIgnored() || Character->IsMoveInputIgnored()
            || Character->IsAwaitingSpiritRelease() || Character->IsServerSplineMovement()) return;

        const auto* Movement = Character->GetCharacterMovement();
        const auto* Lua = C.UIManager ? C.UIManager->GetLuaVM() : nullptr;
        const auto* Frames = C.UIManager ? C.UIManager->GetFrameManager() : nullptr;
        if (!Movement || Movement->MovementMode == MOVE_None || !C.GameUI || !Lua || !Lua->IsInitialized()
            || !Frames || C.IsGameplayKeyboardConsumedByUi() || Frames->HasKeyDownReceiver()) return;

        // The native route's unmodified forward key must resolve to a built mapping
        // and a triggered movement callback on the possessed pawn.
        const auto* Input = ULocalPlayer::GetSubsystem<UEnhancedInputLocalPlayerSubsystem>(C.GetLocalPlayer());
        const auto* Component = Cast<UEnhancedInputComponent>(Character->InputComponent.Get());
        const auto* Action = Character->MoveAction.Get();
        if (!Input || !Component || !Action
            || FWowKeyBindings::GameplayKey(FWowKeyBindings::Action(Lua->GetState(), TEXT("W"), true)) != EKeys::W
            || !Input->QueryKeysMappedToAction(Action).Contains(EKeys::W)
            || !Component->GetActionEventBindings().ContainsByPredicate([Action](const auto& Binding)
            {
                return Binding->GetAction() == Action && Binding->GetTriggerEvent() == ETriggerEvent::Triggered;
            })) return;

        const FInputFrame Sample;
        if (!FirstControllableFrame) FirstControllableFrame = Sample;
        if (Movement->IsMovingOnGround() && Movement->CurrentFloor.IsWalkableFloor())
            FirstGroundedControllableFrame = Sample;
    }

    void ReportFirstControl(FJsonObject& Report) const
    {
        if (!bMeasureFirstControllable) return;
        const auto Timing = MakeShared<FJsonObject>();
        Timing->SetStringField(TEXT("inputSamplePoint"), TEXT("after ProcessPlayerInput"));
        const auto Add = [&](const TCHAR* Name, const TOptional<FInputFrame>& Frame)
        {
            if (!Frame) return;
            const auto Row = MakeShared<FJsonObject>();
            Row->SetNumberField(TEXT("engineFrame"), double(Frame->EngineFrame));
            Row->SetNumberField(TEXT("sinceProcessStartMs"), (Frame->Time - GStartTime) * 1000.);
            if (WorldVerifyFrame)
                Row->SetNumberField(TEXT("sinceLoginVerifyWorldMs"), (Frame->Time - WorldVerifyFrame->Time) * 1000.);
            Timing->SetObjectField(Name, Row);
        };
        Add(TEXT("loginVerifyWorld"), WorldVerifyFrame);
        Add(TEXT("waitWorld"), WaitWorldFrame);
        Add(TEXT("waitFloor"), WaitFloorFrame);
        Add(TEXT("firstControllable"), FirstControllableFrame);
        Add(TEXT("firstGroundedControllable"), FirstGroundedControllableFrame);
        Report.SetObjectField(TEXT("firstControlTiming"), Timing);
    }

    bool bInterruptedOwnWorld = false;
    bool bVaultRecovery = false;
    uint32 RecoveryProcessId = 0;
    uint64 StagedVaultWithdrawalGuid = 0;
    bool bSentVaultRejection = false;

    bool RunChannelInvitePeerStep(const FJsonObject& Step, UWowConnectionManager& Primary)
    {
        bool bOwnedRoute = false;
        if (!Spec->TryGetBoolField(TEXT("qaChannelInvite"), bOwnedRoute) || !bOwnedRoute || !Peer || !Peer->Ready())
            return false;

        auto& Sender = *Peer->Get();
        const FString Inviter = Sender.GetCharacterName();
        const FString Invitee = Primary.GetCharacterName();
        const uint64 InviteeGuid = Primary.PacketHandler.EntityManager.LocalPlayerGuid;
        if (!WowQaPlayerFixtures::IsQaCharacterName(Inviter) || !WowQaPlayerFixtures::IsQaCharacterName(Invitee) ||
            !InviteeGuid || InviteeGuid == Peer->Guid() || Primary.GetState() != EWowSessionState::WorldInGame)
            return false;

        // The freshly generated peer name scopes the custom channel to this fixture.
        const FString ChannelName = TEXT("QaInvite") + Inviter;
        const FString Action = Step.GetStringField(TEXT("action"));
        const auto* Channel = Sender.PacketHandler.FindChannel(ChannelName);
        if (Action == TEXT("create"))
        {
            if (Channel) return !Channel->Leaving;
            Sender.JoinChannel(ChannelName);
            return false;
        }
        if (Action == TEXT("leave"))
        {
            if (!Channel) return true;
            Sender.LeaveChannel(ChannelName);
            return false;
        }
        if (Action != TEXT("invite") || !Channel || Channel->Leaving || !Sender.PacketHandler.EntityManager.Find(InviteeGuid))
            return false;
        if (!Sender.ChannelCommand(0x00A3, ChannelName, Invitee)) return false;

        UE_LOG(LogTemp, Log, TEXT("QA_CHANNEL_INVITE_SENT %s %llu %s %s"), *ChannelName, Peer->Guid(), *Inviter, *Invitee);
        return true;
    }

    bool RunVaultInterruptionStep(UWowConnectionManager& Connection, const FJsonObject& Step)
    {
        bool bFixture = false;
        const auto* Player = VaultInterruptionFixture(Connection);
        if (!Player || !Spec->TryGetBoolField(TEXT("qaIsolatedGuildWriter"), bFixture) || !bFixture ||
            Connection.GetCharacterName() != Spec->GetStringField(TEXT("character")) || Connection.HasCursorPayload()) return false;

        auto& Bank = Connection.PacketHandler;
        if (!Bank.CanViewGuildBankTab(0) || !Bank.GuildBankTabLoaded[0]) return false;
        const FString Action = Step.GetStringField(TEXT("action"));
        if (Action == TEXT("snapshot"))
        {
            Inspections->SetObjectField(Step.GetStringField(TEXT("label")), VaultInterruptionSnapshot(Connection, *Player));
            return true;
        }
        if (Action == TEXT("reject_money"))
        {
            if (Player->Guid != 2 || Player->GetCoinage() != 10000 || bSentVaultRejection) return false;
            SendVaultRejectionFixture(Connection, true);
            bSentVaultRejection = true;
            return true;
        }
        if (Player->Guid != 1) return false;
        uint16 InterruptOpcode = 0;
        if (Action == TEXT("arm_disconnect_on_withdrawal")) InterruptOpcode = WowOpcode::CMSG_GUILD_BANK_SWAP_ITEMS;
        else if (Action == TEXT("arm_disconnect_on_deposit_money")) InterruptOpcode = WowOpcode::CMSG_GUILD_BANK_DEPOSIT_MONEY;
        else if (Action == TEXT("arm_disconnect_on_withdraw_money")) InterruptOpcode = WowOpcode::CMSG_GUILD_BANK_WITHDRAW_MONEY;
        if (InterruptOpcode)
        {
            if (RecoveryProcessId || !Connection.InterruptLocalWorldForProbe(InterruptOpcode)) return false;
            RecoveryProcessId = FPlatformProcess::GetCurrentProcessId();
            bInterruptedOwnWorld = bVaultRecovery = true;
            return true;
        }
        for (const auto* Item : Bank.EntityManager.GetInventoryItems(false, false))
            if (Item->Entry == 2592 || Item->Entry == 2589) return false;

        if (Action == TEXT("stage_revoked_move"))
        {
            const auto* Linen = Bank.GuildBankItems[1].Find(13);
            if (StagedVaultWithdrawalGuid || !Bank.CanViewGuildBankTab(1) || !Bank.GuildBankTabLoaded[1] ||
                Bank.GuildBankRemainingWithdraw[1] != 3 || Bank.GuildBankItems[1].Num() != 1 ||
                !Linen || Linen->ItemId != 2589 || Linen->Count != 11) return false;
            StagedVaultWithdrawalGuid = Bank.GuildBankGuid;
            return true;
        }
        if (Action == TEXT("send_revoked_move"))
        {
            if (bSentVaultRejection || StagedVaultWithdrawalGuid != Bank.GuildBankGuid || Bank.CanViewGuildBankTab(1) ||
                Bank.GuildBankTabLoaded[1] || !Bank.GuildBankItems[1].IsEmpty()) return false;
            SendVaultRejectionFixture(Connection, false);
            bSentVaultRejection = true;
            return true;
        }
        return false;
    }

    uint64 VehicleVitalsGuid = 0;
    uint32 SavedVehicleVitals[4] = {};
    uint8 VehicleVitalsPowerType = 0;
    TSharedPtr<TArray<TPair<uint32, TArray<uint8>>>> OfflineCalendarRequests;
#endif
    bool bJumpRequested=false,bJumpObserved=false;
    double FailureExitAt=0;
    bool bSentFailureLogout=false;
    uint32 LastEquippedItem=0;
    uint64 LastLivingTargetGuid=0;
    uint64 PendingWorldClick=0;
    uint64 ObservedFishingBobber=0;
    uint64 FishingObservationGuid=0;
    TOptional<FIntVector4> LastFishingObservation;
    bool bWorldClickReleased=false;
    FVector2D SlateClickPoint=FVector2D::ZeroVector;
    TOptional<FVector2D> SavedSlateCursor;
#if PLATFORM_WINDOWS
    HWND DialogHwnd=nullptr, PreviousForeground=nullptr;
    WINDOWPLACEMENT PreviousPlacement{};
    bool RaisedDialog=false, MovedDialog=false;
    TOptional<POINT> PreviousSystemPointer, ExpectedSystemPointer;
    RECT ExpectedButtonRect{};
    FVector2D ExpectedSlatePointer=FVector2D::ZeroVector;
#endif
    FRotator BeforeMouseAxis=FRotator::ZeroRotator;
    float BeforeWheelDistance=0;
    TMap<uint64,TPair<uint32,uint32>> OfflineCorpseFields;
    uint64 OfflineFacingGuid=0, SavedOfflineNpcTarget=0;
    float SavedOfflineNpcOrientation=0, OfflineNpcRawOrientation=0;
    FVector SavedOfflinePlayerPosition=FVector::ZeroVector;
    TOptional<FVector> SavedProbePawnPosition;
    FVector ObstacleWalkStart = FVector::ZeroVector;
    TOptional<FVector> SavedProbeServerPosition;
    struct FTransportProbePose
    {
        uint64 Guid;
        FVector Position;
        FVector Offset;
    };
    TOptional<FTransportProbePose> SavedTransportPose;
    TOptional<double> SavedProbeCameraArmYards;
    uint64 SavedProbeMoverGuid = 0;
    FRotator SavedOfflinePlayerRotation=FRotator::ZeroRotator;
    FVector OfflineSplineStart=FVector::ZeroVector;
    FVector OfflineSplineStop=FVector::ZeroVector;
    double OfflineSplinePitch=0, OfflineSplineZoom=0, OfflineSplineOrbit=0;
    uint32 OfflineSplineId=0;
    TOptional<FVector> LiveLocalMovementSample;
    FVector CreateSplineActorPosition=FVector::ZeroVector;
    FVector CreateSplineRealmPosition=FVector::ZeroVector;
    uint64 CreateSplineActorGuid=0;
    uint32 CreateSplineActorPath=0;
    float CreateSplineInitialElapsed=0;
    TSet<int32> SwingVariations;
    TArray<TSharedPtr<FJsonValue>> SwingSamples;
    int32 SwingCount=0;
    double NextSwingAt=0;
    bool bSampleSwing=false;
    FString SwingCapture;
    TWeakObjectPtr<ACameraActor> SideCamera;
    TWeakObjectPtr<UBoxComponent> SideTarget;
#if !UE_BUILD_SHIPPING
    FString PeerOutfitExpectedAtlas[2];
#endif
    FVector SideCameraOffset = FVector::ZeroVector;
    TWeakObjectPtr<UPrimitiveComponent> Avoiding;
    float AvoidSide=1;
    struct FRunSample
    {
        double Seconds=0, Yards=0, ServerSpeed=0, LocalCap=0;
    };
    FRunSample DazeRunSamples[3];
    int32 DazeWaypoint=0;
    double DazePreviousAt=0, DazeStableSince=0, DazeAppliedAt=0, DazeLastApplicationAt=0, DazeExpiredAt=0;
    int32 DazeRefreshes=0;
    FVector DazePreviousPosition=FVector::ZeroVector;
    bool bDazeCaptured=false;
    TMap<FString,TArray<double>> Profile;
    double PreviousProfileTime=0;
    TSharedPtr<FJsonObject> Inspections=MakeShared<FJsonObject>();
#if !UE_BUILD_SHIPPING
    FDelegateHandle MountPhaseCaptureHandle;
#endif
    TSharedPtr<FWowProbeInputGuard> InputGuard;
#if !UE_BUILD_SHIPPING
    // Viewport focus changes flush gameplay bindings. Like a physical key
    // reported by Slate, a simulated modifier stays held until key-up.
    TSet<FKey> HeldModifiers;
#endif
    TSharedPtr<FSlateVirtualUserHandle> DialogPointerUser;
    TOptional<FVector2D> PendingDialogRelease;
    TWeakPtr<SWidget> PressedDialogButton;
    uint64 DialogPressFrame=0;
    TWeakPtr<SWidget> ExpectedDialogHover;
    TUniquePtr<FWowUiTestPeer> Peers[WowQaPlayerFixtures::MaxPeerCount];
    int32 PeerSlotLimit = WowQaPlayerFixtures::StandardPeerCount;
#if !UE_BUILD_SHIPPING
    TArray<uint64> FounderGuids;
    TArray<FString> FounderFixtures;
    FString FounderName;
    uint64 FounderCharterGuid = 0;
    uint32 FounderArenaSize = 0;
#endif
    FWowUiTestPeer* Peer=nullptr;
    TSharedPtr<FJsonObject> FinalReport;
    int32 PeerExitCode=-1;

    explicit FWowGameplayProbe(const FString& Path)
    {
        if(FSlateApplication::IsInitialized()) { InputGuard=MakeShared<FWowProbeInputGuard>(); FSlateApplication::Get().RegisterInputPreProcessor(InputGuard,0); }
        FString Text;
        if (!FFileHelper::LoadFileToString(Text,*Path) || !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text),Spec) || !Spec.IsValid())
        { Failure=TEXT("Invalid probe specification"); return; }
        const TArray<TSharedPtr<FJsonValue>>* Values=nullptr;
        if (!Spec->TryGetArrayField(TEXT("steps"),Values)) { Failure=TEXT("Missing steps"); return; }
        Steps=*Values; Output=Spec->GetStringField(TEXT("output"));
#if !UE_BUILD_SHIPPING
        Spec->TryGetBoolField(TEXT("qaMeasureFirstControllable"), bMeasureFirstControllable);
        if (!ReadFounderScenario())
        {
            Failure=TEXT("Invalid isolated charter founder QA fixture");
            return;
        }
#endif
        if (Output.IsEmpty() || !IFileManager::Get().MakeDirectory(*Output,true)) Failure=TEXT("Invalid output directory");
    }
#if !UE_BUILD_SHIPPING
    bool ReadFounderScenario()
    {
        using namespace WowQaPlayerFixtures;
        bool bGuildFounders = false, bArenaFounders = false;
        if ((Spec->HasField(TEXT("qaGuildFounders")) && !Spec->TryGetBoolField(TEXT("qaGuildFounders"), bGuildFounders)) ||
            (Spec->HasField(TEXT("qaArenaFounders")) && !Spec->TryGetBoolField(TEXT("qaArenaFounders"), bArenaFounders)))
            return false;
        if (!bGuildFounders && !bArenaFounders) return true;
        if (bGuildFounders && bArenaFounders) return false;
        if (bArenaFounders && !ReadArenaFounderTeamSize(*Spec, FounderArenaSize)) return false;
        const int32 Signers = bArenaFounders ? int32(FounderArenaSize) - 1 : GuildSignerCount;
        bool bGuild = false, bPeer = false, bArena = false;
        Spec->TryGetBoolField(TEXT("qaGuild"), bGuild);
        Spec->TryGetBoolField(TEXT("qaArena"), bArena);
        double ExtraCount = 0;
        const TArray<TSharedPtr<FJsonValue>>* Extra = nullptr;
        FString First;
        if (bGuild != bGuildFounders || bArena != bArenaFounders ||
            !Spec->TryGetBoolField(TEXT("qaPeer"), bPeer) || !bPeer ||
            !Spec->TryGetNumberField(TEXT("qaExtraPeers"), ExtraCount) || ExtraCount != Signers - 1 ||
            !Spec->TryGetStringField(bArenaFounders ? TEXT("qaArenaName") : TEXT("qaGuildName"), FounderName) ||
            (bArenaFounders ? !IsArenaFixtureName(FounderName) : !IsGuildFixtureName(FounderName)) ||
            !ReadPlayerGuids(*Spec, bArenaFounders ? TEXT("qaArenaFounderGuids") : TEXT("qaGuildFounderGuids"),
                Signers, Signers, FounderGuids) || !Spec->TryGetStringField(TEXT("peerFixture"), First) ||
            !Spec->TryGetArrayField(TEXT("extraPeerFixtures"), Extra) || Extra->Num() != Signers - 1)
            return false;
        if (!AddFounderFixture(First)) return false;
        for (const auto& Value : *Extra)
        {
            FString Fixture;
            if (!Value || !Value->TryGetString(Fixture) || !AddFounderFixture(Fixture)) return false;
        }
        PeerSlotLimit = Signers;
        return true;
    }

    bool AddFounderFixture(const FString& Fixture)
    {
        if (FPaths::IsRelative(Fixture) || FPaths::GetCleanFilename(Fixture) != TEXT("wowunreal-ui-peer-fixture.json"))
            return false;
        FString Path = FPaths::ConvertRelativePathToFull(Fixture);
        FPaths::NormalizeFilename(Path);
        if (!FPaths::CollapseRelativeDirectories(Path) ||
            FounderFixtures.ContainsByPredicate([&Path](const FString& Other)
            {
                return Other.Equals(Path, ESearchCase::IgnoreCase);
            })) return false;
        FounderFixtures.Add(MoveTemp(Path));
        return true;
    }

    bool StartFounderPeers(AWowGameplayController& C, UWowConnectionManager& Connection)
    {
        const uint64 MainGuid = Connection.PacketHandler.EntityManager.LocalPlayerGuid;
        if (!MainGuid || FounderGuids.Contains(MainGuid))
        {
            Failure = TEXT("The charter owner must use a separate QA character");
            return false;
        }
        if (!bInvoked)
        {
            bInvoked = true;
            for (int32 I = 0; I < FounderGuids.Num(); ++I)
            {
                if (Peers[I])
                {
                    Failure = TEXT("Charter founder accounts can only be started once per session");
                    return false;
                }
                Peers[I] = MakeUnique<FWowUiTestPeer>();
                if (!Peers[I]->Start(FounderFixtures[I], MainGuid, false, FounderGuids[I], FounderArenaSize))
                {
                    Failure = TEXT("Invalid prepared QA charter founder");
                    return false;
                }
            }
        }
        for (int32 I = 0; I < FounderGuids.Num(); ++I)
            if (!Peers[I]->Ready()) return false;

        FString Lua(TEXT("QAUiPeerGuids={}; QAUiPeerNames={};"));
        for (int32 I = 0; I < FounderGuids.Num(); ++I)
        {
            const auto& Founder = Peers[I];
            Connection.SendNameQuery(int64(Founder->Guid()));
            Lua += FString::Printf(TEXT(" QAUiPeerGuids[%d]=%llu; QAUiPeerNames[%d]='%s';"),
                I + 1, Founder->Guid(), I + 1, *Founder->Get()->GetCharacterName());
        }
        if (!C.UIManager->GetLuaVM()->ExecuteString(Lua))
        {
            Failure = TEXT("Could not publish the QA founder names");
            return false;
        }
        return true;
    }

    bool StopFounderPeers()
    {
        bool Done = true;
        for (int32 I = 0; I < FounderGuids.Num(); ++I)
        {
            const auto& Founder = Peers[I];
            if (!Founder || Founder->Guid() != FounderGuids[I])
            {
                Failure = TEXT("Cannot log out a missing or unexpected QA founder");
                return false;
            }
            Founder->Stop();
            Done &= Founder->Complete();
        }
        return Done;
    }

    bool CheckFounderSignatures(const FWowPacketHandler& Handler, const FJsonObject& Step)
    {
        double Count = 0;
        if (!Step.HasTypedField<EJson::Number>(TEXT("count")) || !Step.TryGetNumberField(TEXT("count"), Count) ||
            Count < 0 || Count > FounderGuids.Num() || FMath::FloorToDouble(Count) != Count)
        {
            Failure = TEXT("Invalid QA signature count");
            return false;
        }
        const auto& Charter = Handler.Petition.Charter;
        if (!Charter.IsReady() || Charter.Signatures.Num() < Count) return false;
        if (Charter.bOffer || Charter.TeamSize != FounderArenaSize ||
            Charter.RequiredSignatures != uint32(FounderGuids.Num()) ||
            Charter.Signatures.Num() != Count || Charter.OwnerGuid != Handler.EntityManager.LocalPlayerGuid ||
            Charter.Name != FounderName || FounderGuids.Contains(Charter.OwnerGuid) ||
            (FounderCharterGuid && FounderCharterGuid != Charter.Guid))
        {
            Failure = TEXT("The charter does not match the owned QA petition");
            return false;
        }
        for (int32 I = 0; I < int32(Count); ++I)
        {
            if (!Charter.Signatures.Contains(FounderGuids[I]))
            {
                Failure = TEXT("The charter contains a different signer set");
                return false;
            }
        }
        FounderCharterGuid = Charter.Guid;
        UE_LOG(LogTemp, Log, TEXT("%s signatures %llu %u %llu %d"),
            FounderArenaSize ? TEXT("QA_ARENA_FOUNDERS") : TEXT("QA_GUILD_FOUNDERS"),
            Charter.Guid, Charter.PetitionId, Charter.OwnerGuid, Charter.Signatures.Num());
        return true;
    }

    bool CheckFounderTurnIn(const FWowPacketHandler& Handler, const FJsonObject& Step)
    {
        double Code = -1;
        if (!FounderCharterGuid || !Step.HasTypedField<EJson::Number>(TEXT("code")) ||
            !Step.TryGetNumberField(TEXT("code"), Code) || (Code != 0 && Code != 4))
        {
            Failure = TEXT("Turn-in requires a checked charter and expected server result");
            return false;
        }
        if (!Handler.Petition.TurnInResultRevision) return false;
        const auto& Result = Handler.Petition.TurnInResult;
        if (Result.Guid != FounderCharterGuid || Result.Code != uint32(Code))
        {
            Failure = TEXT("The server returned a different charter turn-in result");
            return false;
        }
        UE_LOG(LogTemp, Log, TEXT("%s turn_in %llu %u"),
            FounderArenaSize ? TEXT("QA_ARENA_FOUNDERS") : TEXT("QA_GUILD_FOUNDERS"), Result.Guid, Result.Code);
        return true;
    }

    bool CheckGuildFounderRoster(const FWowPacketHandler& Handler)
    {
        const auto* Player = Handler.EntityManager.GetLocalPlayer();
        const uint32 GuildId = Player ? Player->GetField(PlayerField::GUILD_ID) : 0;
        const auto* Guild = Handler.Guilds.Find(GuildId);
        if (!Player || !Guild || Handler.GuildRoster.IsEmpty()) return false;
        if (Guild->Name != FounderName || FounderGuids.Contains(Player->Guid) ||
            Player->GetField(PlayerField::GUILD_RANK) != 0 ||
            Handler.GuildRoster.Num() != WowQaPlayerFixtures::GuildFounderCount)
        {
            Failure = TEXT("Guild registration did not return the exact ten-member roster");
            return false;
        }
        TSet<uint64> Seen;
        for (const auto& Member : Handler.GuildRoster)
        {
            const bool bOwner = Member.Guid == Player->Guid;
            if (Seen.Contains(Member.Guid) || (!bOwner && !FounderGuids.Contains(Member.Guid)) ||
                !WowQaPlayerFixtures::IsQaCharacterName(Member.Name) ||
                (Member.RankId == 0) != bOwner || ((Member.Status & 1u) != 0) != bOwner)
            {
                Failure = TEXT("The guild roster contains a different member, leader or online state");
                return false;
            }
            Seen.Add(Member.Guid);
        }
        UE_LOG(LogTemp, Log, TEXT("QA_GUILD_FOUNDERS roster %u %llu %d"),
            GuildId, Player->Guid, Handler.GuildRoster.Num());
        for (const auto& Member : Handler.GuildRoster)
        {
            UE_LOG(LogTemp, Log, TEXT("QA_GUILD_FOUNDERS roster_member %u %llu %u %d"),
                GuildId, Member.Guid, uint32(Member.RankId), int32((Member.Status & 1u) != 0));
        }
        return true;
    }

    bool CheckArenaFounderRoster(const FWowPacketHandler& Handler)
    {
        using namespace WowQaPlayerFixtures;
        const auto* Player = Handler.EntityManager.GetLocalPlayer();
        if (!Player) return false;
        const int32 Field = UnitField::END + ArenaTeamFieldOffset(ArenaFounderSlot(FounderArenaSize));
        const uint32 ArenaId = Player->GetField(Field);
        if (!ArenaId) return false;
        const auto* Identity = Handler.ArenaIdentities.Find(ArenaId);
        const auto* Team = Handler.Pvp.ArenaTeams.Find(ArenaId);
        if (!Identity || !Team || Team->Members.IsEmpty()) return false;
        if (Identity->Name != FounderName || FounderGuids.Contains(Player->Guid) || Player->GetField(Field + 2) != 0 ||
            Player->GetField(Field + 1) != FounderArenaSize || Identity->Size != FounderArenaSize ||
            Team->Size != FounderArenaSize || Team->Members.Num() != FounderGuids.Num() + 1)
        {
            Failure = TEXT("Arena registration did not return the exact designated team");
            return false;
        }
        TSet<uint64> Seen;
        for (const auto& Member : Team->Members)
        {
            const bool bCaptain = Member.Guid == Player->Guid;
            if (Seen.Contains(Member.Guid) || (!bCaptain && !FounderGuids.Contains(Member.Guid)) ||
                !IsQaCharacterName(Member.Name) || (Member.Rank == 0) != bCaptain || Member.Online != bCaptain)
            {
                Failure = TEXT("The arena roster contains a different member, captain or online state");
                return false;
            }
            Seen.Add(Member.Guid);
        }
        UE_LOG(LogTemp, Log, TEXT("QA_ARENA_FOUNDERS roster %u %llu %d"), ArenaId, Player->Guid, Team->Members.Num());
        for (const auto& Member : Team->Members)
        {
            UE_LOG(LogTemp, Log, TEXT("QA_ARENA_FOUNDERS roster_member %u %llu %u %d"),
                ArenaId, Member.Guid, Member.Rank, int32(Member.Online));
        }
        return true;
    }

    bool HandleFounderStep(const FString& Op, const FJsonObject& Step, AWowGameplayController& C,
        UWowConnectionManager& Connection)
    {
        if (FounderGuids.IsEmpty())
        {
            Failure = TEXT("Founder operations require an isolated charter fixture");
            return false;
        }
        if (Op == TEXT("peer_start_all")) return StartFounderPeers(C, Connection);
        if (Op == TEXT("peer_disconnect_all")) return StopFounderPeers();
        if (FounderArenaSize)
        {
            if (Op == TEXT("peer_arena_founders_signatures")) return CheckFounderSignatures(Connection.PacketHandler, Step);
            if (Op == TEXT("peer_arena_founders_turn_in")) return CheckFounderTurnIn(Connection.PacketHandler, Step);
            if (Op == TEXT("peer_arena_founders_roster")) return CheckArenaFounderRoster(Connection.PacketHandler);
        }
        else
        {
            if (Op == TEXT("peer_guild_founders_signatures")) return CheckFounderSignatures(Connection.PacketHandler, Step);
            if (Op == TEXT("peer_guild_founders_turn_in")) return CheckFounderTurnIn(Connection.PacketHandler, Step);
            if (Op == TEXT("peer_guild_founders_roster")) return CheckGuildFounderRoster(Connection.PacketHandler);
        }
        Failure = TEXT("Unexpected isolated charter founder operation");
        return false;
    }
#endif

    ~FWowGameplayProbe()
    {
#if !UE_BUILD_SHIPPING
        StopMountPhaseCapture();
#endif
        ReleaseNativeDialogButton();
        RestoreSlateCursor();
        if(InputGuard && FSlateApplication::IsInitialized()) FSlateApplication::Get().UnregisterInputPreProcessor(InputGuard);
    }

#if !UE_BUILD_SHIPPING
    void StopMountPhaseCapture()
    {
        if (MountPhaseCaptureHandle.IsValid())
        {
            FScreenshotRequest::OnScreenshotRequestProcessed().Remove(MountPhaseCaptureHandle);
            MountPhaseCaptureHandle.Reset();
        }
    }

    bool BeginMountPhaseCapture(AWowGameplayController& C, uint64 RiderGuid, const FString& Label)
    {
        const auto* Mount = C.MountedActors.Find(RiderGuid);
        if (!Mount || Mount->DisplayId != 17697 || !Mount->MountMesh.IsValid() ||
            FScreenshotRequest::IsScreenshotRequested() || Inspections->HasField(Label))
            return false;

        const uint64 RequestedFrame = GFrameCounter;
        MountPhaseCaptureHandle = FScreenshotRequest::OnScreenshotRequestProcessed().AddLambda(
            [this, Controller = TWeakObjectPtr<AWowGameplayController>(&C), Subject = Mount->MountMesh,
             RiderGuid, Label, RequestedFrame]()
            {
                if (Inspections->HasField(Label)) return;
                const auto Row = MakeShared<FJsonObject>();
                Inspections->SetObjectField(Label, Row);
                Row->SetBoolField(TEXT("valid"), false);
                const auto* Owner = Controller.Get();
                const auto* Mesh = Subject.Get();
                const auto* Current = Owner ? Owner->MountedActors.Find(RiderGuid) : nullptr;
                if (!Mesh || !Current || Current->MountMesh.Get() != Mesh || Current->DisplayId != 17697) return;
                const auto* Runtime = Cast<UWowM2AnimInstance>(Mesh->GetAnimInstance());
                if (!Runtime) return;

                Row->SetNumberField(TEXT("displayId"), Current->DisplayId);
                Row->SetNumberField(TEXT("clip"), Runtime->GetM2AnimationId());
                Row->SetNumberField(TEXT("variation"), Runtime->GetM2VariationId());
                Row->SetNumberField(TEXT("seconds"), Runtime->GetM2Time());
                Row->SetNumberField(TEXT("duration"), Runtime->GetM2Duration());
                Row->SetNumberField(TEXT("playRate"), Runtime->GetM2PlayRate());
                Row->SetBoolField(TEXT("blending"), Runtime->HasM2PoseLayersForAudit());
                Row->SetNumberField(TEXT("requestEngineFrame"), RequestedFrame);
                Row->SetNumberField(TEXT("screenshotEngineFrame"), GFrameCounter);
                Row->SetNumberField(TEXT("screenshotGFrameNumber"), GFrameNumber);
                Row->SetNumberField(TEXT("boneFrame"), Mesh->GetCurrentBoneTransformFrame());
                Row->SetNumberField(TEXT("boneRevision"), Mesh->GetBoneTransformRevisionNumber());

                const auto& Pose = Mesh->GetComponentSpaceTransforms();
                const auto& ToWorld = Mesh->GetComponentTransform();
                TArray<TSharedPtr<FJsonValue>> Bones;
                for (const int32 RawBone : {10, 17, 25, 34, 11, 18, 26, 35})
                {
                    const int32 Index = Mesh->GetBoneIndex(FName(*FString::Printf(TEXT("Bone_%03d"), RawBone)));
                    if (!Pose.IsValidIndex(Index)) return;
                    const FVector Position = Pose[Index].GetTranslation();
                    const auto Bone = MakeShared<FJsonObject>();
                    Bone->SetNumberField(TEXT("m2Bone"), RawBone);
                    Bone->SetArrayField(TEXT("modelUnits"), {
                        MakeShared<FJsonValueNumber>(Position.Y / FWowCoordinate::SCALE),
                        MakeShared<FJsonValueNumber>(Position.X / FWowCoordinate::SCALE),
                        MakeShared<FJsonValueNumber>(Position.Z / FWowCoordinate::SCALE)});
                    FVector2D Pixel;
                    if (Owner->ProjectWorldLocationToScreen(ToWorld.TransformPosition(Position), Pixel))
                        Bone->SetArrayField(TEXT("gameThreadProjectedPixels"), {
                            MakeShared<FJsonValueNumber>(Pixel.X), MakeShared<FJsonValueNumber>(Pixel.Y)});
                    Bones.Add(MakeShared<FJsonValueObject>(Bone));
                }
                Row->SetArrayField(TEXT("bones"), MoveTemp(Bones));
                Row->SetBoolField(TEXT("valid"), true);
            });
        return true;
    }
#endif

    void RestoreSlateCursor()
    {
        if(SavedSlateCursor.IsSet() && FSlateApplication::IsInitialized()) FSlateApplication::Get().SetCursorPos(*SavedSlateCursor);
        SavedSlateCursor.Reset();
#if PLATFORM_WINDOWS
        if (::IsWindow(DialogHwnd))
        {
            if (RaisedDialog) ::SetWindowPos(DialogHwnd,HWND_NOTOPMOST,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE|SWP_NOOWNERZORDER);
            if (MovedDialog) ::SetWindowPlacement(DialogHwnd,&PreviousPlacement);
            if (::GetForegroundWindow()==DialogHwnd && ::IsWindow(PreviousForeground)) ::SetForegroundWindow(PreviousForeground);
        }
        if (PreviousSystemPointer) ::SetCursorPos(PreviousSystemPointer->x,PreviousSystemPointer->y);
        PreviousSystemPointer.Reset();
        ExpectedSystemPointer.Reset();
        DialogHwnd=nullptr;
        RaisedDialog=MovedDialog=false;
#endif
    }

    bool ReleaseNativeDialogButton()
    {
        if (!PendingDialogRelease.IsSet()) return false;
        const FVector2D Screen=PendingDialogRelease.GetValue();
        PendingDialogRelease.Reset();
        PressedDialogButton.Reset();
        if (!InputGuard || !FSlateApplication::IsInitialized()) return false;
        auto& Slate=FSlateApplication::Get();
        const TSet<FKey> NoButtons;
        const FPointerEvent Release(Slate.GetCursorUser()->GetUserIndex(),FSlateApplication::CursorPointerIndex,
            Screen,Screen,NoButtons,EKeys::LeftMouseButton,0,FModifierKeysState());
        TGuardValue<bool> AllowPointer(InputGuard->SyntheticPointer,true);
        return Slate.ProcessMouseButtonUpEvent(Release);
    }

#if !UE_BUILD_SHIPPING
    FString RunOfflinePetPowerStep(FWowPacketHandler& Handler, const FString& Phase)
    {
        constexpr uint64 Imp = 0xF140012345678911ULL;
        constexpr uint64 Wolf = 0xF140012345678922ULL;
        auto& Entities = Handler.EntityManager;
        if (!Entities.GetLocalPlayer()) return TEXT("Pet power fixture requires an offline player");

        TArray<uint8> Packet;
        const auto Write = [&Packet](auto Value) { Packet.Append(reinterpret_cast<const uint8*>(&Value), sizeof(Value)); };
        const auto WritePackedGuid = [&Packet](uint64 Guid)
        {
            const int32 MaskIndex = Packet.Add(0);
            for (int32 Byte = 0; Byte < 8; ++Byte)
            {
                const uint8 Value = uint8(Guid >> (8 * Byte));
                if (!Value) continue;
                Packet[MaskIndex] |= 1u << Byte;
                Packet.Add(Value);
            }
        };
        const auto SendFields = [&](uint64 Guid, TArray<TPair<uint16, uint32>> Fields, bool bCreate = false)
        {
            Fields.Sort([](const auto& A, const auto& B) { return A.Key < B.Key; });
            Packet.Reset();
            Write(1u); // One UpdateObject block.
            Packet.Add(bCreate ? UpdateType::CREATE_OBJECT2 : UpdateType::VALUES);
            WritePackedGuid(Guid);
            if (bCreate)
            {
                Packet.Add(3); // TYPEID_UNIT
                Write(UpdateFlag::NONE);
            }
            TArray<uint32> Mask;
            Mask.AddZeroed(Fields.Last().Key / 32 + 1);
            for (const auto& Field : Fields) Mask[Field.Key / 32] |= 1u << (Field.Key % 32);
            Packet.Add(uint8(Mask.Num()));
            for (uint32 Word : Mask) Write(Word);
            for (const auto& Field : Fields) Write(Field.Value);
            Handler.HandlePacket(WowOpcode::SMSG_UPDATE_OBJECT, Packet);
        };
        const auto SendPower = [&](uint64 Guid, uint8 Power, uint32 Value)
        {
            Packet.Reset();
            WritePackedGuid(Guid);
            Packet.Add(Power);
            Write(Value);
            Handler.HandlePacket(WowOpcode::SMSG_POWER_UPDATE, Packet);
        };
        const auto DestroyPet = [&](uint64 Guid)
        {
            Packet.Reset();
            Write(Guid);
            Packet.Add(0); // OnDeath
            Handler.HandlePacket(WowOpcode::SMSG_DESTROY_OBJECT, Packet);
        };

        if (Phase == TEXT("create_mana") || Phase == TEXT("create_focus"))
        {
            const bool bFocus = Phase == TEXT("create_focus");
            const uint32 Entry = bFocus ? 299 : 416;
            Handler.CreatureNameCache.Add(Entry, bFocus ? TEXT("Diseased Young Wolf") : TEXT("Imp"));
            TArray<TPair<uint16, uint32>> Fields{
                {ObjectField::TYPE, WowTypeMask::OBJECT | WowTypeMask::UNIT}, {ObjectField::ENTRY, Entry},
                {UnitField::DISPLAYID, bFocus ? 31049u : 4449u}, {UnitField::LEVEL, 12},
                {UnitField::HEALTH, 150}, {UnitField::MAXHEALTH, 150},
                {UnitField::BYTES_0, bFocus ? 2u << 24 : 0u}};
            const uint8 Power = bFocus ? 2 : 0;
            const uint32 MaxPower = bFocus ? 100 : 120;
            Fields.Emplace(UnitField::POWER1 + Power, MaxPower);
            Fields.Emplace(UnitField::MAXPOWER1 + Power, MaxPower);
            if (bFocus)
            {
                Fields.Emplace(UnitField::POWER4, 65);
                Fields.Emplace(UnitField::MAXPOWER4, 120);
            }
            SendFields(bFocus ? Wolf : Imp, MoveTemp(Fields), true);
        }
        else if (Phase == TEXT("select_mana") || Phase == TEXT("select_focus") || Phase == TEXT("clear"))
        {
            const uint64 Guid = Phase == TEXT("select_mana") ? Imp : Phase == TEXT("select_focus") ? Wolf : 0;
            SendFields(Entities.LocalPlayerGuid, {{UnitField::SUMMON, uint32(Guid)}, {UnitField::SUMMON + 1, uint32(Guid >> 32)}});
            if (!Guid) DestroyPet(Imp);
        }
        else if (Phase == TEXT("mana_spend")) SendPower(Imp, 0, 72);
        else if (Phase == TEXT("mana_repeat")) SendFields(Imp, {{UnitField::POWER1, 72}});
        else if (Phase == TEXT("mana_regen"))
        {
            SendPower(Imp, 0, 96);
            SendFields(Imp, {{UnitField::POWER1, 96}});
        }
        else if (Phase == TEXT("mana_max")) SendFields(Imp, {{UnitField::MAXPOWER1, 150}});
        else if (Phase == TEXT("old_mana")) SendPower(Imp, 0, 30);
        else if (Phase == TEXT("focus_spend")) SendPower(Wolf, 2, 40);
        else if (Phase == TEXT("focus_regen")) SendFields(Wolf, {{UnitField::POWER3, 65}});
        else if (Phase == TEXT("focus_max")) SendFields(Wolf, {{UnitField::MAXPOWER3, 120}});
        else if (Phase == TEXT("focus_display_energy")) SendFields(Wolf, {{UnitField::BYTES_0, 3u << 24}});
        else if (Phase == TEXT("energy_spend")) SendPower(Wolf, 3, 0);
        else if (Phase == TEXT("destroy_focus")) DestroyPet(Wolf);
        else return TEXT("Unknown offline pet power phase");
        return {};
    }

    FString RunOfflineLoggingStep(AWowGameplayController& C, FWowPacketHandler& Handler, const FJsonObject& Step)
    {
        double Marker = 0;
        if (Handler.EntityManager.LocalPlayerGuid != 1 || !Step.TryGetNumberField(TEXT("marker"), Marker)
            || !FMath::IsFinite(Marker) || Marker < 1 || Marker > 7 || FMath::FloorToDouble(Marker) != Marker)
            return TEXT("Player logging replay expects the local fixture and marker 1–7");
        const int32 Number = static_cast<int32>(Marker);
        auto& Events = *C.UIManager->GetEventSystem();
        const FString Text = FString::Printf(TEXT("QA_API26_%d |cff00cc11sample|r r\u00e9sum\u00e9"), Number);
        if (Number != 3)
            Events.FireChatMessage(1, 7, 2, TEXT("LogFixture"), Text, FString());
        if (Number == 3)
        {
            Events.FireEvent(TEXT("CHAT_MSG_ADDON"), {TEXT("QA_API26_EXCLUDED_ADDON"), TEXT("payload")});
            Events.FireChatMessage(7, MAX_uint32, 2, TEXT("LogFixture"), TEXT("QA_API26_EXCLUDED_LANGUAGE"), FString());
            Events.FireChatMessage(25, 0, 0, FString(), TEXT("QA_API26_EXCLUDED_IGNORED"), FString());
            Events.FireChatMessage(46, 0, 0, FString(), TEXT("QA_API26_EXCLUDED_RESTRICTION"), FString());
            Events.FireChatMessage(254, 0, 0, FString(), TEXT("QA_API26_EXCLUDED_UNKNOWN"), FString());
            const auto ReplayChat = [&](const FString& Body, TOptional<uint8> Extra)
            {
                const FTCHARToUTF8 Message(*Body);
                TArray<uint8> Chat{1, 7,0,0,0, 2,26,0,0,0,0,0,0, 0,0,0,0, 1,0,0,0,0,0,0,0};
                const uint32 Length = Message.Length() + (Extra.IsSet() ? 2 : 1);
                Chat.Append(reinterpret_cast<const uint8*>(&Length), sizeof(Length));
                Chat.Append(reinterpret_cast<const uint8*>(Message.Get()), Message.Length());
                if (Extra.IsSet()) Chat.Add(Extra.GetValue());
                Chat.AddZeroed(2); // Terminator and chat flags.
                Handler.HandlePacket(WowOpcode::SMSG_MESSAGECHAT, Chat);
            };
            Handler.PlayerNameCache.Add(0x1a02, TEXT("LogFixture"));
            ReplayChat(Text, {});
            ReplayChat(TEXT("QA_API26_EXCLUDED_WIRE"), uint8(0)); // Embedded terminator.
            ReplayChat(TEXT("QA_API26_EXCLUDED_WIRE"), uint8(255)); // Invalid UTF-8.
        }

        // Fixed-size build-12340 SMSG_ENVIRONMENTAL_DAMAGE_LOG. It delivers a combat event without changing health.
        TArray<uint8> Packet{1,0,0,0,0,0,0,0,2}; // Local GUID, FALLING.
        const uint32 Damage = 26000 + Number;
        Packet.Append(reinterpret_cast<const uint8*>(&Damage), sizeof(Damage));
        Packet.AddZeroed(8); // No mitigation.
        const uint64 Before = Handler.CombatHistory.End();
        Handler.HandlePacket(WowOpcode::SMSG_ENVIRONMENTAL_DAMAGE_LOG, Packet);
        if (Handler.CombatHistory.End() != Before + 1)
            return TEXT("Player logging replay did not publish the environmental combat entry");
        return {};
    }

    FString RunOfflineCombatFileStep(FWowPacketHandler& Handler)
    {
        constexpr uint8 Slot = 63;
        constexpr uint32 Fortitude = 1243;
        constexpr uint32 Dispel = 527;
        constexpr uint32 SwingAmount = 26131;
        constexpr uint32 LavaAmount = 26132;
        auto* Player = Handler.EntityManager.GetLocalPlayer();
        if (!Player || Player->Guid != 1 || !Player->Auras.IsValidIndex(Slot) || Player->Auras[Slot].bActive)
            return TEXT("Combat log format replay requires the isolated player and a free aura slot");

        const auto Append = [](TArray<uint8>& Packet, auto Value)
        { Packet.Append(reinterpret_cast<const uint8*>(&Value), sizeof(Value)); };
        const auto Replay = [&Handler](uint16 Opcode, const TArray<uint8>& Packet, const TCHAR* Event)
        {
            const uint64 Before = Handler.CombatHistory.End();
            Handler.HandlePacket(Opcode, Packet);
            const auto* Entry = Handler.CombatHistory.Find(Before);
            return Handler.CombatHistory.End() == Before + 1 && Entry && Entry->Event == Event;
        };

        Handler.PlayerNameCache.Add(0x1a04, TEXT("QACombat, \"Source\\Name\""));
        TArray<uint8> Swing;
        Append(Swing, uint32(0x200)); // Critical hit with no mitigation.
        Swing.Append({3,4,26, 1,1}); // Packed attacker and victim GUIDs.
        Append(Swing, SwingAmount);
        Append(Swing, uint32(0)); // Overkill.
        Swing.Add(1); // Sub-damage count.
        Append(Swing, uint32(1)); // Physical school.
        Append(Swing, float(SwingAmount));
        Append(Swing, SwingAmount);
        Swing.Add(1); // Wound feedback.
        Swing.AddZeroed(8); // Reserved fields.
        if (!Replay(WowOpcode::SMSG_ATTACKERSTATEUPDATE, Swing, TEXT("SWING_DAMAGE")))
            return TEXT("Combat log format replay did not publish swing damage");

        TArray<uint8> Aura{1,1,Slot};
        Append(Aura, Fortitude);
        Aura.Append({0x10,80,0, 3,4,26}); // Positive aura, level, charges, packed caster GUID.
        if (!Replay(WowOpcode::SMSG_AURA_UPDATE, Aura, TEXT("SPELL_AURA_APPLIED")))
            return TEXT("Combat log format replay did not publish the applied aura");

        TArray<uint8> DispelPacket{1,1, 3,4,26}; // Packed victim and dispeller GUIDs.
        Append(DispelPacket, Dispel);
        DispelPacket.Add(0);
        Append(DispelPacket, uint32(1));
        Append(DispelPacket, Fortitude);
        DispelPacket.Add(0);
        constexpr uint16 SpellDispelLog = 0x027B;
        if (!Replay(SpellDispelLog, DispelPacket, TEXT("SPELL_DISPEL")))
            return TEXT("Combat log format replay did not publish the dispel");

        TArray<uint8> Lava{1,0,0,0,0,0,0,0,3}; // Local GUID, LAVA.
        Append(Lava, LavaAmount);
        Append(Lava, uint32(19)); // Resisted.
        Append(Lava, uint32(37)); // Absorbed.
        if (!Replay(WowOpcode::SMSG_ENVIRONMENTAL_DAMAGE_LOG, Lava, TEXT("ENVIRONMENTAL_DAMAGE")))
            return TEXT("Combat log format replay did not publish the lava damage");
        return {};
    }

    FString RunOfflineCalendarStep(FWowPacketHandler& Handler, const FJsonObject& Step)
    {
        const FString Action = Step.GetStringField(TEXT("action"));
        if (Action == TEXT("setup"))
        {
            if (OfflineCalendarRequests || Handler.OnSendPacket.IsBound())
                return TEXT("Calendar fixture requires a fresh offline packet handler");
            OfflineCalendarRequests = MakeShared<TArray<TPair<uint32, TArray<uint8>>>>();
            Handler.OnSendPacket.BindLambda([Requests = OfflineCalendarRequests](uint32 Op, const TArray<uint8>& Body)
            {
                // Wrath calendar client opcodes, including RSVP, complaints, notes and sign-up.
                const bool bCalendar = (Op >= 0x0429 && Op <= 0x0435) || Op == 0x0446 ||
                    Op == WowOpcode::CMSG_CALENDAR_GET_NUM_PENDING || Op == 0x045f || Op == 0x04ba;
                if (bCalendar || Op == WowOpcode::CMSG_NAME_QUERY)
                    Requests->Emplace(Op, Body);
            });
            return {};
        }
        if (!OfflineCalendarRequests) return TEXT("Calendar fixture was not initialized");
        if (Action == TEXT("expect_none"))
            return OfflineCalendarRequests->IsEmpty() ? FString() : TEXT("Read-only calendar action sent a request");

        FString Hex;
        if (!Step.TryGetStringField(TEXT("payload"), Hex) || Hex.Len() > 4096)
            return TEXT("Missing or oversized calendar fixture payload");
        Hex.ReplaceInline(TEXT(" "), TEXT(""));
        if (Hex.Len() % 2) return TEXT("Incomplete hex byte in calendar fixture payload");
        for (const TCHAR Digit : Hex)
            if (!FChar::IsHexDigit(Digit)) return TEXT("Invalid hex in calendar fixture payload");
        TArray<uint8> Body;
        Body.Reserve(Hex.Len() / 2);
        for (int32 I = 0; I < Hex.Len(); I += 2)
            Body.Add(uint8(FCString::Strtoi(*Hex.Mid(I, 2), nullptr, 16)));

        if (Action == TEXT("expect_list") || Action == TEXT("expect_event") || Action == TEXT("expect_name"))
        {
            const uint32 Opcode = Action == TEXT("expect_list") ? WowOpcode::CMSG_CALENDAR_GET_CALENDAR :
                Action == TEXT("expect_name") ? WowOpcode::CMSG_NAME_QUERY : WowOpcode::CMSG_CALENDAR_GET_EVENT;
            const auto& Requests = *OfflineCalendarRequests;
            if (Requests.Num() != 1 || Requests[0].Key != Opcode || Requests[0].Value != Body)
                return TEXT("Calendar UI sent an unexpected number, opcode or body of read requests");
            OfflineCalendarRequests->Reset();
            return {};
        }

        uint32 Opcode = 0;
        if (Action == TEXT("clock")) Opcode = WowOpcode::SMSG_LOGIN_SETTIMESPEED;
        else if (Action == TEXT("name")) Opcode = WowOpcode::SMSG_NAME_QUERY_RESPONSE;
        else if (Action == TEXT("pending")) Opcode = WowOpcode::SMSG_CALENDAR_SEND_NUM_PENDING;
        else if (Action == TEXT("list")) Opcode = WowOpcode::SMSG_CALENDAR_SEND_CALENDAR;
        else if (Action == TEXT("detail")) Opcode = WowOpcode::SMSG_CALENDAR_SEND_EVENT;
        else if (Action == TEXT("alert")) Opcode = WowOpcode::SMSG_CALENDAR_EVENT_UPDATED_ALERT;
        else return TEXT("Unknown offline calendar operation");
        Handler.HandlePacket(Opcode, Body);
        return {};
    }
#endif

    void Finish(AWowGameplayController& Controller,bool Passed, bool bObserveNaturalExit = false)
    {
        if (bFinished) return;
        bFinished=true;
#if !UE_BUILD_SHIPPING
        StopMountPhaseCapture();
        WmoRenderMask.Restore();
        if (OfflineCalendarRequests && Controller.ConnectionManager)
            Controller.ConnectionManager->PacketHandler.OnSendPacket.Unbind();
#endif
        ReleaseNativeDialogButton();
        // A terminal native click is reported in the frame that queues mouse-up.
        // Keep the pointer over its button until PlayerInput dispatches the release.
        if (!bObserveNaturalExit) RestoreSlateCursor();
        if (auto* Character=Cast<ACharacter>(Controller.GetPawn())) Character->GetCharacterMovement()->StopMovementImmediately();
        Controller.StopAutoAttack();
        const auto Report=MakeShared<FJsonObject>();
        Report->SetBoolField(TEXT("passed"),Passed); Report->SetStringField(TEXT("failure"),Failure);
        Report->SetNumberField(TEXT("completedSteps"),Index); Report->SetArrayField(TEXT("steps"),Results);
        Report->SetObjectField(TEXT("ui"),Inspections);
#if !UE_BUILD_SHIPPING
        ReportFirstControl(*Report);
#endif
        Report->SetBoolField(TEXT("jumpObserved"),bJumpObserved);
        Report->SetStringField(TEXT("character"),Controller.ConnectionManager?Controller.ConnectionManager->GetCharacterName():TEXT(""));
        if (const auto* Character=Cast<ACharacter>(Controller.GetPawn()))
        {
            const auto Position=FWowCoordinate::UEToWow(Character->GetActorLocation());
            Report->SetNumberField(TEXT("x"),Position.X); Report->SetNumberField(TEXT("y"),Position.Y); Report->SetNumberField(TEXT("z"),Position.Z);
            const auto* Movement=Character->GetCharacterMovement();
            Report->SetNumberField(TEXT("floorNormalZ"),Movement->CurrentFloor.HitResult.ImpactNormal.Z);
            Report->SetBoolField(TEXT("walkableFloor"),Movement->CurrentFloor.IsWalkableFloor());
            FHitResult Hit; FCollisionQueryParams Query(SCENE_QUERY_STAT(ProbeBlocker),false,Character);
            const auto* Capsule=Character->GetCapsuleComponent();
            if (Controller.GetWorld()->SweepSingleByChannel(Hit,Character->GetActorLocation(),Character->GetActorLocation()+Character->GetActorForwardVector()*100,
                FQuat::Identity,ECC_Pawn,FCollisionShape::MakeCapsule(Capsule->GetScaledCapsuleRadius(),Capsule->GetScaledCapsuleHalfHeight()),Query))
            {
                Report->SetStringField(TEXT("blocker"),GetNameSafe(Hit.GetComponent()));
                Report->SetNumberField(TEXT("blockerNormalZ"),Hit.ImpactNormal.Z);
                Report->SetNumberField(TEXT("blockerShapeNormalZ"),Hit.Normal.Z);
                Report->SetBoolField(TEXT("blockerAllowsStepUp"),Hit.GetComponent() && Hit.GetComponent()->CanCharacterStepUp(const_cast<ACharacter*>(Character)));
                Report->SetBoolField(TEXT("startPenetrating"),Hit.bStartPenetrating);
            }
        }
        FString Text; FJsonSerializer::Serialize(Report,TJsonWriterFactory<>::Create(&Text));
        if (!Output.IsEmpty()) FFileHelper::SaveStringToFile(Text,*(Output/TEXT("probe.json")));
        UE_LOG(LogTemp,Log,TEXT("GameplayProbe: %s step=%d reason=%s"),Passed?TEXT("PASS"):TEXT("FAIL"),Index,*Failure);
        bool HasPeers=false; for(const auto& TestPeer:Peers) HasPeers|=bool(TestPeer);
        if(HasPeers)
        {
            FinalReport=Report; PeerExitCode=Passed?0:3;
            for(const auto& TestPeer:Peers) if(TestPeer) TestPeer->Stop();
            if(!Passed && !Output.IsEmpty()) FScreenshotRequest::RequestScreenshot(Output/TEXT("failure.png"),true,false);
            FailureExitAt=FPlatformTime::Seconds()+(Passed?0:2); return;
        }
        // A successful final action is only half of a Quit test. Let the client
        // close itself and let the external runner verify the packets and exit.
        if (Passed && bObserveNaturalExit)
        {
            UE_LOG(LogTemp, Log, TEXT("GameplayProbe: observing natural client exit"));
            return;
        }
        if (Passed) FPlatformMisc::RequestExitWithStatus(false,0);
        else
        {
            if (!Output.IsEmpty()) FScreenshotRequest::RequestScreenshot(Output/TEXT("failure.png"),true,false);
            FailureExitAt=FPlatformTime::Seconds()+2;
        }
    }

    TSet<uint64> PreviousUnitGuids;
    uint32 TrackedUnitEntry = 0;
    uint64 SpawnedUnitGuid = 0;

    uint64 FindEntry(AWowGameplayController& C,uint32 Entry,bool IncludeDead=false)
    {
        double Closest=DBL_MAX; uint64 Guid=0;
        for (const auto& Pair : C.SpawnedEntityActors)
        {
            const auto* Entity=C.ConnectionManager->PacketHandler.EntityManager.Find(Pair.Key);
            if (!Entity || Entity->Entry!=Entry || !Entity->IsUnit() || (!IncludeDead && Entity->GetHealth()<=0) || !IsValid(Pair.Value)) continue;
            const double Distance=FVector::DistSquared(C.GetPawn()->GetActorLocation(),Pair.Value->GetActorLocation());
            if (Distance<Closest) { Closest=Distance; Guid=Pair.Key; }
        }
        return Guid;
    }

    bool RouteViewportClick(AWowGameplayController& C,bool Down,bool RightButton=false)
    {
        auto* Client=C.GetWorld()->GetGameViewport();
        const auto Window=Client?Client->GetWindow():nullptr;
        const auto Viewport=Client?Client->GetGameViewportWidget():nullptr;
        int32 Width=0,Height=0;
        C.GetViewportSize(Width,Height);
        if (!Window || !Viewport || Width<=0 || Height<=0) return false;
        const FVector2D Screen=Viewport->GetCachedGeometry().GetAbsolutePositionAtCoordinates(
            FVector2D(SlateClickPoint.X/Width,SlateClickPoint.Y/Height));
        auto& Slate=FSlateApplication::Get();
        const auto Path=Slate.LocateWindowUnderMouse(Screen,{Window.ToSharedRef()},false,0);
        if (!Path.IsValid()) return false;
        // SceneViewport refreshes its cached position from the desktop cursor
        // when capture ends. Keep both positions together until PlayerInput has
        // dispatched release; restoring earlier would turn this click into a drag.
        if(Down && !SavedSlateCursor.IsSet()) SavedSlateCursor=Slate.GetCursorPos();
        Slate.SetCursorPos(Screen);
        const FKey Key=RightButton?EKeys::RightMouseButton:EKeys::LeftMouseButton;
        const TSet<FKey> Buttons=Down?TSet<FKey>{Key}:TSet<FKey>{};
        FModifierKeysState Modifiers;
#if !UE_BUILD_SHIPPING
        Modifiers = FModifierKeysState(
            HeldModifiers.Contains(EKeys::LeftShift), HeldModifiers.Contains(EKeys::RightShift),
            HeldModifiers.Contains(EKeys::LeftControl), HeldModifiers.Contains(EKeys::RightControl),
            HeldModifiers.Contains(EKeys::LeftAlt), HeldModifiers.Contains(EKeys::RightAlt),
            HeldModifiers.Contains(EKeys::LeftCommand), HeldModifiers.Contains(EKeys::RightCommand), false);
#endif
        const FPointerEvent Event(FSlateApplication::CursorPointerIndex,Screen,Screen,Buttons,Key,0,Modifiers);
        UE_LOG(LogTemp,Log,TEXT("GameplayProbe: Slate viewport click %s path=%s desktop=(%.1f,%.1f)"),Down?TEXT("down"):TEXT("up"),*Path.ToString(),Screen.X,Screen.Y);
        TGuardValue<bool> Synthetic(C.bProbeSyntheticKeyboard,true);
        return (Down?Slate.RoutePointerDownEvent(Path,Event):Slate.RoutePointerUpEvent(Path,Event)).IsEventHandled();
    }

#if !UE_BUILD_SHIPPING
    static constexpr uint32 ColdShirtEntry = 38;
    static constexpr uint32 ColdBreadEntry = 4540;
    uint64 ColdItemGuid = 0;
    uint8 ColdItemBagIndex = 0;
    bool bColdActionButton = false;

    bool PrepareColdBackpackItem(AWowGameplayController& C, UWowConnectionManager& Connection, int32 Slot,
        uint32 Entry, bool bActionButton)
    {
        const auto Realms = Connection.GetCachedRealms();
        if (ColdItemGuid || Realms.Num() != 1 || Realms[0].Address != TEXT("127.0.0.1") || Realms[0].Port != 8085 ||
            !Connection.GetAccountName().StartsWith(TEXT("QA_UI_")) || !Connection.GetCharacterName().StartsWith(TEXT("Uiq")) ||
            Connection.GetState() != EWowSessionState::WorldInGame || Connection.HasCursorPayload() ||
            Connection.HasPendingItemSpell() || Connection.HasPendingWorldItemSpell() || Slot < 1 || Slot > 16)
            return false;
        auto& Handler = Connection.PacketHandler;
        const auto* Player = Handler.EntityManager.GetLocalPlayer();
        if (!Player || Player->GetRaceId() != 1 || Player->GetClassId() != 1 || Player->GetGenderId() != 0 ||
            (Entry == ColdShirtEntry && Player->GetEquipmentItemGuid(PlayerField::EQUIPMENT_SLOT_SHIRT)) ||
            Handler.CurrentTrade.bTradeOpen || Handler.Merchant.Open || Handler.CurrentMailboxGuid ||
            Handler.CurrentBankerGuid || Handler.GuildBankOpen) return false;

        const auto* Item = Handler.EntityManager.FindItem(Player->GetBackpackItemGuid(Slot - 1));
        const auto* Cached = Handler.ItemTemplates.Find(Entry);
        const uint32 InventoryType = Entry == ColdShirtEntry ? 4 : 0;
        const uint32 UseSpell = Entry == ColdBreadEntry ? 433 : 0;
        UE_LOG(LogTemp, Log, TEXT("QA_COLD_QUERY slot=%d entry=%u owned=%d count=%d flags=%u inventory=%u spell=%u binding=%u"),
            Slot, Item ? Item->Entry : 0u, int32(Item && Item->GetOwnerGuid() == Player->Guid),
            Item ? int32(Item->GetStackCount()) : 0, Item ? Item->GetItemFlags() : 0u,
            Cached ? uint32(Cached->InventoryType) : 0u, Cached ? Cached->UseSpellId : 0u, Cached ? uint32(Cached->Bonding) : 0u);
        if (!Item || Item->Entry != Entry || Item->GetOwnerGuid() != Player->Guid || Item->GetStackCount() != 1 ||
            (Item->GetItemFlags() & (1u | 8u)) || !Cached || Cached->InventoryType != InventoryType ||
            Cached->UseSpellId != UseSpell || Cached->Bonding != 0) return false;

        ColdItemGuid = Item->Guid;
        ColdItemBagIndex = Slot - 1;
        bColdActionButton = bActionButton;
        const TCHAR* Audit = bActionButton ? TEXT("QA_COLD_ACTION") : TEXT("QA_COLD_SHIRT");
        // Forget only the template from the completed warm query and its deduplication marker.
        Handler.ItemTemplates.Remove(Entry);
        Handler.RequestedItems.Remove(Entry);
        const auto Proof = MakeShared<FJsonObject>();
        Inspections->SetObjectField(bActionButton ? TEXT("coldAction") : TEXT("coldShirt"), Proof);
        const bool bCached = Handler.ItemTemplates.Contains(Entry);
        const bool bRequested = Handler.RequestedItems.Contains(Entry);
        Proof->SetBoolField(TEXT("cachedBeforeClick"), bCached);
        Proof->SetBoolField(TEXT("requestedBeforeClick"), bRequested);
        Handler.OnOpcodeReceived.AddWeakLambda(&C, [&Handler, Proof, Entry, InventoryType, UseSpell, Audit](uint16 Opcode)
        {
            if (Opcode != WowOpcode::SMSG_ITEM_QUERY_SINGLE_RESPONSE || Proof->HasField(TEXT("receivedAt"))) return;
            const auto* Template = Handler.ItemTemplates.Find(Entry);
            if (!Template || Template->InventoryType != InventoryType || Template->Bonding != 0 ||
                Template->UseSpellId != UseSpell) return;
            Proof->SetNumberField(TEXT("receivedAt"), FPlatformTime::Seconds());
            UE_LOG(LogTemp, Log, TEXT("%s received %u"), Audit, Entry);
        });
        UE_LOG(LogTemp, Log, TEXT("%s armed %u %llu %d %d %d"),
            Audit, Entry, ColdItemGuid, Slot, int32(bCached), int32(bRequested));
        return !bCached && !bRequested;
    }

    bool PrepareColdBackpackClick(AWowGameplayController& C, UWowConnectionManager& Connection, const FString& FrameName,
        uint32 Entry)
    {
        auto* Frames = C.UIManager->GetFrameManager();
        const auto* Events = C.UIManager->GetEventSystem();
        const int64 Button = Frames->FindFrame(FrameName);
        if (!Events || Button < 0 || !Frames->IsFrameDrawn(Button) || !FrameName.StartsWith(TEXT("ContainerFrame")) ||
            Frames->HitTestFrames(SlateClickPoint.X, SlateClickPoint.Y) != Button ||
            !Frames->IsFrameClickRegistered(Button, TEXT("RightButton"), false) ||
            Frames->IsFrameClickRegistered(Button, TEXT("RightButton"), true)) return false;
        const int64 Bag = Frames->GetParentHandle(Button);
        return Bag >= 0 && Events->GetFrameID(Bag) == 0 &&
            PrepareColdBackpackItem(C, Connection, Events->GetFrameID(Button), Entry, Entry == ColdBreadEntry);
    }

    bool PrepareColdActionButton(AWowGameplayController& C, UWowConnectionManager& Connection, const FString& FrameName,
        const FString& Mode)
    {
        const int32 ActionSlot = Connection.GetVisibleActionSlot(11);
        if (ActionSlot != 11 && ActionSlot != 83) return false;
        constexpr uint32 MacroAction = 64;
        constexpr uint32 ItemAction = 128;
        const bool bMacro = Mode == TEXT("macro-equip") || Mode == TEXT("macro-equipslot");
        const bool bConsumable = Mode == TEXT("action-consumable");
        if (FrameName != (ActionSlot == 83 ? TEXT("BonusActionButton12") : TEXT("ActionButton12")) ||
            (!bMacro && !bConsumable && Mode != TEXT("action-equip")))
            return false;
        const uint32 Entry = bConsumable ? ColdBreadEntry : ColdShirtEntry;
        auto* Frames = C.UIManager->GetFrameManager();
        const int64 Button = Frames->FindFrame(FrameName);
        auto& Handler = Connection.PacketHandler;
        UE_LOG(LogTemp, Log, TEXT("QA_COLD_ACTION button=%lld hit=%lld drawn=%d up=%d down=%d packed=%u cursor=%d"),
            Button, Frames->HitTestFrames(SlateClickPoint.X, SlateClickPoint.Y), int32(Frames->IsFrameDrawn(Button)),
            int32(Frames->IsFrameClickRegistered(Button, TEXT("LeftButton"), false)),
            int32(Frames->IsFrameClickRegistered(Button, TEXT("LeftButton"), true)),
            Connection.GetActionSlotData(ActionSlot), int32(Connection.HasCursorPayload()));
        if (Button < 0 || !Frames->IsFrameDrawn(Button) ||
            Frames->HitTestFrames(SlateClickPoint.X, SlateClickPoint.Y) != Button ||
            !Frames->IsFrameClickRegistered(Button, TEXT("LeftButton"), false) ||
            Frames->IsFrameClickRegistered(Button, TEXT("LeftButton"), true) ||
            !Handler.ActionButtons.IsValidIndex(ActionSlot)) return false;

        const uint32 Packed = Handler.ActionButtons[ActionSlot];
        if ((Packed >> 24) != (bMacro ? MacroAction : ItemAction) || (!bMacro && (Packed & 0xFFFFFF) != Entry))
            return false;
        const auto* Player = Handler.EntityManager.GetLocalPlayer();
        if (!Player) return false;
        int32 BagSlot = 0;
        for (int32 BagIndex = 0; BagIndex < 16; ++BagIndex)
        {
            const auto* Item = Handler.EntityManager.FindItem(Player->GetBackpackItemGuid(BagIndex));
            if (!Item || Item->Entry != Entry) continue;
            if (BagSlot) return false;
            BagSlot = BagIndex + 1;
        }
        return PrepareColdBackpackItem(C, Connection, BagSlot, Entry, true);
    }

    bool ObserveColdBackpackItem(const UWowConnectionManager& Connection, double Now)
    {
        const auto& Handler = Connection.PacketHandler;
        const TSharedPtr<FJsonObject>* Proof = nullptr;
        double ReceivedAt = 0;
        if (!ColdItemGuid || !Inspections->TryGetObjectField(bColdActionButton ? TEXT("coldAction") : TEXT("coldShirt"), Proof) ||
            !(*Proof)->TryGetNumberField(TEXT("receivedAt"), ReceivedAt) || Now - ReceivedAt < 1.0) return false;
        const auto* Player = Handler.EntityManager.GetLocalPlayer();
        if (!Player) return false;
        const bool bInBackpack = Player->GetBackpackItemGuid(ColdItemBagIndex) == ColdItemGuid;
        const bool bEquipped = Player->GetEquipmentItemGuid(PlayerField::EQUIPMENT_SLOT_SHIRT) == ColdItemGuid;
        const bool bOwned = Handler.EntityManager.GetInventoryItems().ContainsByPredicate([this](const FWowItemEntity* Item)
        {
            return Item->Guid == ColdItemGuid;
        });
        (*Proof)->SetBoolField(TEXT("inOriginalBackpackSlot"), bInBackpack);
        (*Proof)->SetBoolField(TEXT("equippedSameItem"), bEquipped);
        (*Proof)->SetBoolField(TEXT("stillOwned"), bOwned);
        if (bColdActionButton)
        {
            UE_LOG(LogTemp, Log, TEXT("QA_COLD_ACTION observed %llu %d %d %d"),
                ColdItemGuid, int32(bInBackpack), int32(bEquipped), int32(bOwned));
        }
        else
        {
            UE_LOG(LogTemp, Log, TEXT("QA_COLD_SHIRT observed %llu %d %d"),
                ColdItemGuid, int32(bInBackpack), int32(bEquipped));
        }
        return true;
    }

    bool ClickForeignFishingBobber(AWowGameplayController& C, const FWowUiTestPeer& FishingPeer, const FString& Label)
    {
        auto& Observing = C.ConnectionManager->PacketHandler;
        auto& Owning = FishingPeer.Get()->PacketHandler;
        const auto* Observer = Observing.EntityManager.GetLocalPlayer();
        const auto* Owner = Owning.EntityManager.GetLocalPlayer();
        if (!Observer || !Owner || Owner->Guid != FishingPeer.Guid() || Owner->Guid == Observer->Guid ||
            Owning.CurrentMapId != Observing.CurrentMapId ||
            !Observing.EntityManager.Find(Owner->Guid) || !Owning.EntityManager.Find(Observer->Guid)) return false;
        const uint64 Guid = Owner->GetField64(UnitField::CHANNEL_OBJECT);
        const auto* Owned = Owning.EntityManager.FindGameObject(Guid);
        const auto* Foreign = Observing.EntityManager.FindGameObject(Guid);
        auto* Actor = C.SpawnedEntityActors.FindRef(Guid).Get();
        const auto* Mesh = Actor ? Cast<USkeletalMeshComponent>(Actor->GetRootComponent()) : nullptr;
        const auto* Anchor = Actor ? FindObjectFast<UBoxComponent>(Actor, TEXT("GameObjectSelection")) : nullptr;
        if (!Guid || !Owned || Owned->GetCreatorGuid() != Owner->Guid || !Foreign ||
            Foreign->GetCreatorGuid() != Owner->Guid || Foreign->Entry != 35591 ||
            Foreign->GetGameObjectType() != WowGameObjectType::FISHING_NODE ||
            Foreign->GetGameObjectDisplayId() != 668 || !Actor || Actor->IsHidden() || !Mesh ||
            !Mesh->IsRegistered() || !Mesh->IsVisible() || !Mesh->GetSkeletalMeshAsset() ||
            !Mesh->WasRecentlyRendered(0.5f) || !Anchor || !Anchor->IsRegistered()) return false;
        const double Distance = FVector::Distance(Observer->Movement.Position, Foreign->Movement.Position);
        if (Distance <= 5 || Distance >= 100 || !Owned->FishingAnimationRevision ||
            Owned->GetGameObjectState() != 0) return false;

        if (!PendingWorldClick)
        {
            int32 Width = 0, Height = 0;
            C.GetViewportSize(Width, Height);
            FCollisionQueryParams Query(SCENE_QUERY_STAT(ProbeForeignBobberOcclusion), false, C.GetPawn());
            Query.AddIgnoredActor(Actor);
            // Project the same visual's selection anchor even when its collision
            // is disabled. A picker miss by itself establishes no visibility.
            FVector Origin, Ray;
            const FVector Aim = Anchor->GetComponentLocation();
            if (!C.ProjectWorldLocationToScreen(Aim, SlateClickPoint) ||
                SlateClickPoint.X < 0 || SlateClickPoint.X >= Width ||
                SlateClickPoint.Y < 0 || SlateClickPoint.Y >= Height ||
                C.UIManager->GetFrameManager()->HitTestFrames(SlateClickPoint.X, SlateClickPoint.Y) >= 0 ||
                !C.DeprojectScreenPositionToWorld(SlateClickPoint.X, SlateClickPoint.Y, Origin, Ray) ||
                FVector::DotProduct(Ray, Aim - Origin) <= 0 ||
                C.GetWorld()->LineTraceTestByChannel(Origin, Aim, ECC_Visibility, Query)) return false;
            const uint64 Candidate = C.GetWorldUnitAtScreen(SlateClickPoint.X, SlateClickPoint.Y);
            if (Candidate && Candidate != Guid) return false;
            C.GameplayProbePointer.Reset();
            PendingWorldClick = Guid;
            if (!RouteViewportClick(C, true, true))
                Failure = TEXT("Slate did not route the foreign bobber press");
            return false;
        }

        if (Guid != PendingWorldClick)
        {
            Failure = TEXT("The peer changed its fishing cast during the observer click");
            return false;
        }
        if (!bWorldClickReleased)
        {
            const auto& Press = C.RightWorldPress;
            if (!Press.Active) return false;
            const bool SamePixel = FVector2D::Distance(Press.Position, SlateClickPoint) <= 2;
            const bool WorldInput = SamePixel && !Press.Dragged && C.GetUiFrameUnderCursor() < 0 &&
                !C.IsPointerOverNativeWindow();
            const uint64 Picked = Press.Guid;
            if (!WorldInput || (Picked && Picked != Guid))
                C.RightWorldPress = {};
            if (!RouteViewportClick(C, false, true) || !WorldInput || Picked != 0)
            {
                Failure = FString::Printf(TEXT("Foreign bobber world press failed: input=%d picked=%llu bobber=%llu"),
                    WorldInput, Picked, Guid);
                return false;
            }
            bWorldClickReleased = true;
            return false;
        }
        if (C.RightWorldPress.Active) return false;
        if (C.GetWorldUnitAtScreen(SlateClickPoint.X, SlateClickPoint.Y) != 0 ||
            Anchor->GetCollisionEnabled() != ECollisionEnabled::NoCollision ||
            Observing.PendingLootGuid || Observing.Loot.Guid)
        {
            Failure = TEXT("The observer acquired an interaction or loot for a foreign fishing node");
            return false;
        }
        const auto Sample = MakeShared<FJsonObject>();
        Sample->SetStringField(TEXT("guid"), FString::Printf(TEXT("%llu"), Guid));
        Sample->SetStringField(TEXT("ownerGuid"), FString::Printf(TEXT("%llu"), Owner->Guid));
        Sample->SetStringField(TEXT("observerGuid"), FString::Printf(TEXT("%llu"), Observer->Guid));
        Sample->SetStringField(TEXT("pickerGuid"), TEXT("0"));
        Sample->SetNumberField(TEXT("ownerBiteRevision"), Owned->FishingAnimationRevision);
        Sample->SetNumberField(TEXT("ownerState"), Owned->GetGameObjectState());
        Sample->SetNumberField(TEXT("distanceYards"), Distance);
        Sample->SetNumberField(TEXT("pixelX"), SlateClickPoint.X);
        Sample->SetNumberField(TEXT("pixelY"), SlateClickPoint.Y);
        Sample->SetBoolField(TEXT("visibleMesh"), true);
        Sample->SetBoolField(TEXT("clearViewRay"), true);
        Sample->SetBoolField(TEXT("worldPressAndRelease"), true);
        Inspections->SetObjectField(Label, Sample);
        UE_LOG(LogTemp, Log, TEXT("GameplayProbe: foreign-fishing refusal bobber=%llu owner=%llu observer=%llu"),
            Guid, Owner->Guid, Observer->Guid);
        RestoreSlateCursor();
        PendingWorldClick = 0;
        bWorldClickReleased = false;
        return true;
    }
#endif

    FString DescribeWorldClick(AWowGameplayController& C) const
    {
        float X=0,Y=0;
        const bool HasPointer=C.GetMousePosition(X,Y);
        const auto& Press=C.LeftWorldPress;
        const FVector2D Desktop=FSlateApplication::Get().GetCursorPos();
        return FString::Printf(TEXT("active=%d dragged=%d picked=%llu start=(%.1f,%.1f) pointer=(%d %.1f,%.1f) desktop=(%.1f,%.1f) view=%s startView=%s ui=%lld native=%d keyDown=%d"),
            Press.Active,Press.Dragged,Press.Guid,Press.Position.X,Press.Position.Y,HasPointer,X,Y,Desktop.X,Desktop.Y,
            *C.GetControlRotation().ToString(),*Press.ViewRotation.ToString(),C.GetUiFrameUnderCursor(),C.IsPointerOverNativeWindow(),C.IsInputKeyDown(EKeys::LeftMouseButton));
    }

#if PLATFORM_WINDOWS
    bool PlaceNativeDialogPointer(const TSharedPtr<SWindow>& Window, const FVector2D& Screen, const FVector2D& Relative,const FSlateRect& RelativeButton)
    {
        auto Native=Window->GetNativeWindow();
        const HWND Hwnd=Native?static_cast<HWND>(Native->GetOSWindowHandle()):nullptr;
        if (!Hwnd) return false;
        if (!DialogHwnd)
        {
            DialogHwnd=Hwnd;
            PreviousForeground=::GetForegroundWindow();
            POINT Previous{};
            if (::GetCursorPos(&Previous)) PreviousSystemPointer=Previous;
            PreviousPlacement.length=sizeof(PreviousPlacement);
            const bool HavePlacement=::GetWindowPlacement(Hwnd,&PreviousPlacement)!=0;
            if (HavePlacement && ::IsIconic(Hwnd))
            {
                ::ShowWindow(Hwnd,SW_RESTORE);
                MovedDialog=true;
            }
            MONITORINFO Monitor{};
            Monitor.cbSize=sizeof(Monitor);
            RECT Bounds{};
            if (HavePlacement && ::GetWindowRect(Hwnd,&Bounds) &&
                ::GetMonitorInfoW(::MonitorFromWindow(Hwnd,MONITOR_DEFAULTTONEAREST),&Monitor))
            {
                const RECT Work=Monitor.rcWork;
                const LONG X=FMath::Clamp(Bounds.left,Work.left,FMath::Max(Work.left,Work.right-(Bounds.right-Bounds.left)));
                const LONG Y=FMath::Clamp(Bounds.top,Work.top,FMath::Max(Work.top,Work.bottom-(Bounds.bottom-Bounds.top)));
                if (X!=Bounds.left || Y!=Bounds.top)
                    MovedDialog|=::SetWindowPos(Hwnd,nullptr,X,Y,0,0,SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE)!=0;
            }
            Window->BringToFront(true);
            if (!(::GetWindowLongPtrW(Hwnd,GWL_EXSTYLE)&WS_EX_TOPMOST))
                RaisedDialog=::SetWindowPos(Hwnd,HWND_TOPMOST,0,0,0,0,SWP_NOSIZE|SWP_NOMOVE|SWP_NOOWNERZORDER)!=0;
            ::SetForegroundWindow(Hwnd);
            return false; // Let Slate rearrange after a possible restore or move.
        }
        RECT Client{};
        if (DialogHwnd!=Hwnd || !::GetClientRect(Hwnd,&Client)) return false;
        const LONG Width=Client.right-Client.left, Height=Client.bottom-Client.top;
        POINT Target{FMath::RoundToInt(Relative.X*Width),FMath::RoundToInt(Relative.Y*Height)};
        POINT Origin{};
        if (!::PtInRect(&Client,Target) || !::ClientToScreen(Hwnd,&Origin) || !::ClientToScreen(Hwnd,&Target)) return false;
        ExpectedButtonRect={Origin.x+FMath::FloorToInt(RelativeButton.Left*Width),Origin.y+FMath::FloorToInt(RelativeButton.Top*Height),
            Origin.x+FMath::CeilToInt(RelativeButton.Right*Width),Origin.y+FMath::CeilToInt(RelativeButton.Bottom*Height)};
        ExpectedSlatePointer=Screen;
        ExpectedSystemPointer=Target;
        FSlateApplication::Get().SetCursorPos(Screen);
        return ::SetCursorPos(Target.x,Target.y)!=0;
    }

    static FString DescribeProbeHwnd(HWND Hwnd)
    {
        WCHAR Class[128]{};
        DWORD Pid=0;
        if (Hwnd)
        {
            ::GetClassNameW(Hwnd,Class,UE_ARRAY_COUNT(Class));
            ::GetWindowThreadProcessId(Hwnd,&Pid);
        }
        return FString::Printf(TEXT("%p class=%s pid=%lu"),static_cast<void*>(Hwnd),Class,Pid);
    }
#endif

    bool ProbeHardwareCursor(AWowGameplayController& C, const FString& Label, bool PositionOnly=false,
        bool bRequireForeground=false)
    {
#if PLATFORM_WINDOWS
        auto* Viewport = C.GetWorld()->GetGameViewport();
        auto Window = Viewport ? Viewport->GetWindow() : nullptr;
        auto Native = Window ? Window->GetNativeWindow() : nullptr;
        auto Hwnd = Native ? static_cast<HWND>(Native->GetOSWindowHandle()) : nullptr;
        CURSORINFO Cursor{};
        Cursor.cbSize = sizeof(Cursor);
        if (!Hwnd || !::GetCursorInfo(&Cursor))
        {
            if (!PositionOnly) Failure = TEXT("Could not inspect the Win32 cursor for the game window");
            return false;
        }

        const HWND UnderPointer=::WindowFromPoint(Cursor.ptScreenPos);
        const HWND UnderRoot=::GetAncestor(UnderPointer,GA_ROOT);
        const HWND Foreground=::GetForegroundWindow();
        const bool InsideGame=UnderRoot==Hwnd;
        const bool OnMonitor=::MonitorFromPoint(Cursor.ptScreenPos,MONITOR_DEFAULTTONULL)!=nullptr;
        const bool OnTarget=ExpectedSystemPointer && ::PtInRect(&ExpectedButtonRect,Cursor.ptScreenPos);
        RECT Bounds{},Client{};
        POINT Local=Cursor.ptScreenPos;
        ::GetWindowRect(Hwnd,&Bounds);
        const bool InClient=::ScreenToClient(Hwnd,&Local) && ::GetClientRect(Hwnd,&Client) && ::PtInRect(&Client,Local);
        const bool HardwareDrawn = (Cursor.flags & CURSOR_SHOWING) && Cursor.hCursor != nullptr;
        const auto* Frames = C.UIManager->GetFrameManager();
        const auto* Icon = Frames->GetNamedTexture(TEXT("IdleWowCursorIcon"));
        const bool SoftwareDrawn = Frames->IsFrameDrawn(Frames->FindFrame(TEXT("IdleWowCursor"))) &&
            Icon && Icon->IsVisible() && Icon->GetBrush().GetResourceObject();
        const auto State = MakeShared<FJsonObject>();
        State->SetBoolField(TEXT("insideGameWindow"), InsideGame);
        State->SetBoolField(TEXT("gameInForeground"), Foreground == Hwnd);
        State->SetBoolField(TEXT("gameWindowVisible"), ::IsWindowVisible(Hwnd) != 0);
        State->SetBoolField(TEXT("onTarget"),OnTarget);
        State->SetStringField(TEXT("buttonRect"),FString::Printf(TEXT("%ld,%ld to %ld,%ld"),ExpectedButtonRect.left,ExpectedButtonRect.top,ExpectedButtonRect.right,ExpectedButtonRect.bottom));
        State->SetBoolField(TEXT("onMonitor"),OnMonitor);
        State->SetBoolField(TEXT("inClient"),InClient);
        State->SetNumberField(TEXT("slateDesktopX"),ExpectedSlatePointer.X);
        State->SetNumberField(TEXT("slateDesktopY"),ExpectedSlatePointer.Y);
        if (ExpectedSystemPointer)
        {
            State->SetNumberField(TEXT("expectedWin32X"),ExpectedSystemPointer->x);
            State->SetNumberField(TEXT("expectedWin32Y"),ExpectedSystemPointer->y);
        }
        State->SetNumberField(TEXT("actualWin32X"),Cursor.ptScreenPos.x);
        State->SetNumberField(TEXT("actualWin32Y"),Cursor.ptScreenPos.y);
        State->SetStringField(TEXT("windowRect"),FString::Printf(TEXT("%ld,%ld to %ld,%ld"),Bounds.left,Bounds.top,Bounds.right,Bounds.bottom));
        State->SetStringField(TEXT("gameWindow"),DescribeProbeHwnd(Hwnd));
        State->SetStringField(TEXT("pointerWindow"),DescribeProbeHwnd(UnderPointer));
        State->SetStringField(TEXT("pointerParent"),DescribeProbeHwnd(::GetParent(UnderPointer)));
        State->SetStringField(TEXT("pointerRoot"),DescribeProbeHwnd(UnderRoot));
        State->SetStringField(TEXT("foregroundWindow"),DescribeProbeHwnd(Foreground));
        State->SetBoolField(TEXT("hardwareDrawn"), HardwareDrawn);
        State->SetBoolField(TEXT("softwareDrawn"), SoftwareDrawn);
        State->SetNumberField(TEXT("win32Flags"), Cursor.flags);
        State->SetBoolField(TEXT("hasHardwareShape"), Cursor.hCursor != nullptr);
        Inspections->SetObjectField(Label, State);
        if (bRequireForeground && Foreground != Hwnd)
        {
            // Before the press the tester may still be bringing the window forward.
            // If focus changes during capture, release the button and fail the check.
            if (!PositionOnly) Failure=TEXT("Game window lost foreground during dialog button capture");
            return false;
        }
        const bool PositionValid=InsideGame && InClient && OnMonitor && OnTarget;
        if (PositionOnly) return PositionValid;
        if (!PositionValid)
        {
            if (ExpectedSystemPointer && ::IsWindowVisible(Hwnd)) ::SetCursorPos(ExpectedSystemPointer->x,ExpectedSystemPointer->y);
            return false; // Recheck after the desktop cursor has reached the button.
        }
        if (HardwareDrawn || !SoftwareDrawn)
        {
            Failure = FString::Printf(TEXT("Cursor %s: inside game=%d, Win32 visible=%d, WoW visible=%d"),
                *Label, InsideGame, HardwareDrawn, SoftwareDrawn);
            return false;
        }
        return true;
#else
        Failure = TEXT("Win32 cursor observation requires Windows");
        return false;
#endif
    }

    bool CheckQuestItemLayout(AWowGameplayController& C,const FJsonObject& Step,const TSharedPtr<SWindow>& Window,TSharedRef<SWidget> Dialog)
    {
        const auto State=MakeShared<FJsonObject>();
        Inspections->SetObjectField(Step.GetStringField(TEXT("label")),State);
        auto Tagged=[&](const FString& Tag)
        {
            return FindVisibleWidget(Dialog,[&](SWidget& Widget){ return Widget.GetTag()==FName(*Tag); });
        };
        // Measure in the dialog's FrameXML units, independent of viewport DPI.
        auto Rect=[&](const TSharedPtr<SWidget>& Widget)
        {
            const auto& Geometry=Widget->GetCachedGeometry();
            const auto& Root=Dialog->GetCachedGeometry();
            const auto Start=Root.AbsoluteToLocal(Geometry.GetAbsolutePositionAtCoordinates(FVector2D::ZeroVector));
            const auto End=Root.AbsoluteToLocal(Geometry.GetAbsolutePositionAtCoordinates(FVector2D(1,1)));
            const auto Box=MakeShared<FJsonObject>();
            Box->SetNumberField(TEXT("x"),Start.X); Box->SetNumberField(TEXT("y"),Start.Y);
            Box->SetNumberField(TEXT("width"),End.X-Start.X); Box->SetNumberField(TEXT("height"),End.Y-Start.Y);
            State->SetObjectField(Widget->GetTag().ToString(),Box);
            return FSlateRect(Start,End);
        };
        auto Near=[](float A,float B){ return FMath::IsNearlyEqual(A,B,1.5f); };
        auto UniformScale=[](const FGeometry& Geometry)
        {
            const FVector2D Origin=Geometry.LocalToAbsolute(FVector2D::ZeroVector);
            const double X=FVector2D::Distance(Origin,Geometry.LocalToAbsolute(FVector2D(1,0)));
            const double Y=FVector2D::Distance(Origin,Geometry.LocalToAbsolute(FVector2D(0,1)));
            return X>0 && FMath::IsNearlyEqual(X,Y,.005);
        };
        const bool Required=Step.HasField(TEXT("count"));
        const FString Prefix=Required?TEXT("QuestRequiredItem"):TEXT("QuestChoice");
        const auto& Items=Step.GetArrayField(TEXT("items"));
        int32 Selected=INDEX_NONE;
        Step.TryGetNumberField(TEXT("selected"),Selected);
        TArray<FSlateRect> Cards;
        for (int32 I=0; I<Items.Num(); ++I)
        {
            const FString Suffix=FString::FromInt(I);
            const auto Card=Tagged(Prefix+Suffix);
            const auto Icon=Tagged(Prefix+TEXT("Icon")+Suffix);
            if (!Card || !Icon || Icon->GetType()!=TEXT("SImage")) return false;
            const auto Bounds=Rect(Card), Art=Rect(Icon);
            Cards.Add(Bounds);
            if (!Near(Bounds.GetSize().X,147) || !Near(Bounds.GetSize().Y,41) || !Near(Art.GetSize().X,39) ||
                !Near(Art.GetSize().Y,39) || !Near(Art.Left,Bounds.Left) || !Near(Art.Top,Bounds.Top) ||
                !UniformScale(Icon->GetCachedGeometry())) return false;
            if (I>0 && (!Near(Bounds.Left,Cards[0].Left+(I%2)*(Required?149:148)) ||
                !Near(Bounds.Top,Cards[0].Top+(I/2)*(Required?44:43)))) return false;

            const uint32 ItemId=static_cast<uint32>(Items[I]->AsNumber());
            const auto* Item=C.ConnectionManager->PacketHandler.ItemTemplates.Find(ItemId);
            const auto* Display=Item?FDbcStore::Get().ItemDisplayInfo().GetById(Item->DisplayId):nullptr;
            if (!Display || Display->Icon1.IsEmpty()) return false;
            const auto Name=Tagged(Prefix+TEXT("Name")+Suffix);
            if (!Name || Name->GetType()!=TEXT("STextBlock")) return false;
            const auto NameBounds=Rect(Name);
            const auto& NameGeometry=Name->GetCachedGeometry();
            const auto& NameText=static_cast<const STextBlock&>(*Name);
            const FVector2D Desired=NameText.GetDesiredSize(), Allotted=NameGeometry.GetLocalSize();
            auto NameData=State->GetObjectField(Name->GetTag().ToString());
            NameData->SetStringField(TEXT("text"),NameText.GetText().ToString());
            if (NameText.GetText().ToString()!=Item->Name || !UniformScale(NameGeometry) ||
                Desired.X>Allotted.X+1 || Desired.Y>Allotted.Y+1 ||
                !Near(NameBounds.Left,Bounds.Left+46) || NameBounds.Right>Bounds.Left+137 ||
                NameBounds.Top<Bounds.Top+.5f || NameBounds.Bottom>Bounds.Top+38.5f) return false;
            const FString Path=TEXT("Interface\\Icons\\")+Display->Icon1;
            auto* Texture=C.UIManager->GetFrameManager()->LoadUITexture(Path);
            if (!Texture) return false;
            // Compare the image's actual draw command with the expected MPQ texture.
            const auto& Geometry=Icon->GetCachedGeometry();
            FSlateWindowElementList Draw(Window);
            FPaintArgs Args(&Dialog.Get(),Window->GetHittestGrid(),FVector2D::ZeroVector,FPlatformTime::Seconds(),0);
            static_cast<const SImage&>(*Icon).OnPaint(Args,Geometry,Geometry.GetRenderBoundingRect(),Draw,0,FWidgetStyle(),true);
            const auto& Boxes=Draw.GetUncachedDrawElements().Get<static_cast<uint8>(EElementType::ET_Box)>();
            FSlateBrush Expected;
            Expected.SetResourceObject(Texture);
            const auto& Handle=Expected.GetRenderingResource(Geometry.GetLocalSize(),Geometry.GetAccumulatedLayoutTransform().GetScale());
            const auto* Proxy=Handle.IsValid()?Handle.GetResourceProxy():nullptr;
            const bool Matches=Proxy && Boxes.Num()==1 && Boxes[0].GetResourceProxy()==Proxy;
            auto IconData=State->GetObjectField(Icon->GetTag().ToString());
            IconData->SetStringField(TEXT("itemTexture"),Path);
            IconData->SetBoolField(TEXT("paintedExpectedTexture"),Matches);
            if (!Matches) return false;

            if (Required)
            {
                const auto Count=Tagged(Prefix+TEXT("Count")+Suffix);
                if (!Count || Count->GetType()!=TEXT("STextBlock")) return false;
                const auto Badge=Rect(Count);
                const FString Text=static_cast<const STextBlock&>(*Count).GetText().ToString();
                State->SetStringField(TEXT("badgeText"),Text);
                if (Text!=FString::FromInt(Step.GetIntegerField(TEXT("count"))) ||
                    !Near(Badge.Right,Art.Right-1) || !Near(Badge.Bottom,Art.Bottom-1)) return false;
            }
            else
            {
                const auto Highlight=Tagged(TEXT("QuestChoiceSelected")+Suffix);
                if (Highlight.IsValid()!=(Selected==I)) return false;
                if (Highlight)
                {
                    const auto Glow=Rect(Highlight);
                    if (!Near(Glow.Left,Bounds.Left-8) || !Near(Glow.Top,Bounds.Top-7) ||
                        !Near(Glow.GetSize().X,256) || !Near(Glow.GetSize().Y,64)) return false;
                }
            }
        }
        if (Required) return !Cards.IsEmpty();
        if (Selected != INDEX_NONE)
        {
            auto* Frames = C.UIManager->GetFrameManager();
            const auto* Tip = Frames->GetWidgetForHandle(Frames->FindFrame(TEXT("GameTooltip")));
            const auto* Glove = Frames->GetWidgetForHandle(Frames->FindFrame(TEXT("IdleWowCursor")));
            const bool AboveDialog = Tip && Glove && Tip->GetParent() && Tip->GetParent() == Glove->GetParent();
            State->SetBoolField(TEXT("tooltipInCursorLayer"), AboveDialog);
            if (!AboveDialog) return false;
        }
        const auto XP=Tagged(TEXT("QuestRewardXP"));
        if (!XP || XP->GetType()!=TEXT("STextBlock") || Cards.IsEmpty()) return false;
        const auto XpBounds=Rect(XP);
        const FString Amount=static_cast<const STextBlock&>(*XP).GetText().ToString();
        State->SetStringField(TEXT("xpText"),Amount);
        return FCString::Atoi(*Amount)>0 && XpBounds.Top>Cards.Last().Bottom;
    }

    bool ProbeDialog(AWowGameplayController& C, const FJsonObject& Step, const FString& Op)
    {
        bool bRequireForeground=false;
        Step.TryGetBoolField(TEXT("requireForeground"), bRequireForeground);
        if (PendingDialogRelease.IsSet())
        {
            // Observe the cursor after Windows and Slate have had a frame with
            // the button captured. Release even if the observation fails or
            // the dialog changed while the button was held.
            if (GFrameCounter==DialogPressFrame) return false;
            const FString Inspection=Step.GetStringField(TEXT("label"));
            const bool CursorWhileHeld=ProbeHardwareCursor(C,Inspection+TEXT("-held"),false,bRequireForeground);
            if (!CursorWhileHeld && Failure.IsEmpty()) return false;
            const auto Button=PressedDialogButton.Pin();
            const bool bCaptured=Button && Button->HasMouseCaptureByUser(
                FSlateApplication::Get().GetCursorUser()->GetUserIndex(),FSlateApplication::CursorPointerIndex);
            Inspections->GetObjectField(Inspection)->SetBoolField(TEXT("buttonCapturedWhileHeld"),bCaptured);
            TGuardValue<bool> AllowGameplay(C.bProbeSyntheticKeyboard,true);
            const bool Released=ReleaseNativeDialogButton();
            Inspections->GetObjectField(Inspection)->SetNumberField(TEXT("framesHeld"),GFrameCounter-DialogPressFrame);
            if (bRequireForeground && !bCaptured && Failure.IsEmpty())
            {
                Failure=TEXT("Foreground dialog button did not retain mouse capture");
                return false;
            }
            if (CursorWhileHeld && !Released) Failure=TEXT("Dialog did not handle primary mouse release");
            return Released && CursorWhileHeld;
        }
        auto* Client = C.GetWorld()->GetGameViewport();
        const auto Window = Client ? Client->GetWindow() : nullptr;
        const auto Viewport = Client ? Client->GetGameViewportWidget() : nullptr;
        if (!Window || !Viewport) return false;

        const auto Dialog = FindVisibleWidget(Window.ToSharedRef(), [](SWidget& Widget) {
            return Widget.GetType() == TEXT("SWowQuestDialog");
        });
        if (Op == TEXT("wait_dialog_closed")) return !Dialog;
        if (!Dialog) return false;
        if (Op == TEXT("inspect_quest_dialog_scroll"))
        {
            const auto Scroll = StaticCastSharedPtr<SScrollBox>(FindVisibleWidget(Dialog.ToSharedRef(), [](SWidget& Widget) {
                return Widget.GetType() == TEXT("SScrollBox");
            }));
            if (!Scroll) return false;
            const double Offset = Scroll->GetScrollOffset();
            const double Range = Scroll->GetScrollOffsetOfEnd();
            double MinOffset = 0, MaxOffset = TNumericLimits<double>::Max();
            double MinRange = 0, MaxRange = TNumericLimits<double>::Max();
            Step.TryGetNumberField(TEXT("minOffset"), MinOffset);
            Step.TryGetNumberField(TEXT("maxOffset"), MaxOffset);
            Step.TryGetNumberField(TEXT("minRange"), MinRange);
            Step.TryGetNumberField(TEXT("maxRange"), MaxRange);
            bool AtEnd = false;
            Step.TryGetBoolField(TEXT("atEnd"), AtEnd);
            const auto Row = MakeShared<FJsonObject>();
            Row->SetNumberField(TEXT("offset"), Offset);
            Row->SetNumberField(TEXT("range"), Range);
            const auto CheckArrow = [&](const TCHAR* Tag, const TCHAR* Field) {
                const auto Arrow = FindVisibleWidget(Dialog.ToSharedRef(), [Tag](SWidget& Widget) {
                    return Widget.GetTag() == FName(Tag);
                });
                if (Arrow) Row->SetBoolField(Field, Arrow->IsEnabled());
                bool Expected = false;
                return !Step.TryGetBoolField(Field, Expected) || (Arrow && Arrow->IsEnabled() == Expected);
            };
            const bool UpMatches = CheckArrow(TEXT("QuestScrollUp"), TEXT("upEnabled"));
            const bool DownMatches = CheckArrow(TEXT("QuestScrollDown"), TEXT("downEnabled"));
            Inspections->SetObjectField(Step.GetStringField(TEXT("label")), Row);
            return Offset >= MinOffset && Offset <= MaxOffset && Range >= MinRange && Range <= MaxRange
                && (!AtEnd || FMath::IsNearlyEqual(Offset, Range, .5)) && UpMatches && DownMatches;
        }
        if (Op==TEXT("check_quest_item_layout")) return CheckQuestItemLayout(C,Step,Window,Dialog.ToSharedRef());
        FString Label, Tag;
        Step.TryGetStringField(TEXT("text"), Label);
        Step.TryGetStringField(TEXT("tag"), Tag);
        if (Label.IsEmpty() && Tag.IsEmpty()) return false;
        // Older routes identify a button by tag or visible text alone. Preserve
        // a distinct observation for every step even without an explicit key.
        FString ObservationKey;
        if (!Step.TryGetStringField(TEXT("label"), ObservationKey) || ObservationKey.IsEmpty())
            ObservationKey = FString::Printf(TEXT("dialog-step-%d"), Index);
        const bool InspectText = Op == TEXT("wait_dialog_text");
        const auto MatchesText = [&](SWidget& Widget) {
            if (Widget.GetType() != TEXT("STextBlock")) return false;
            const FString Text = static_cast<STextBlock&>(Widget).GetText().ToString();
            return InspectText ? Text.Contains(Label) : Text == Label;
        };
        if (InspectText)
        {
            const auto Found = FindVisibleWidget(Dialog.ToSharedRef(), [&](SWidget& Widget)
            {
                return (Tag.IsEmpty() || Widget.GetTag() == FName(*Tag)) && MatchesText(Widget);
            });
            if (!Found) return false;
            bool ExpectedEnabled;
            if (Step.TryGetBoolField(TEXT("enabled"), ExpectedEnabled))
            {
                bool Enabled=true;
                bool InButton=false;
                for (auto Widget=Found; Widget.IsValid(); Widget=Widget->GetParentWidget())
                {
                    Enabled &= Widget->IsEnabled();
                    InButton |= Widget->GetType()==TEXT("SButton") || Widget->GetType()==TEXT("SWowQuestLinkButton");
                }
                if (!InButton || Enabled != ExpectedEnabled) return false;
            }
            FString Face;
            if (!Step.TryGetStringField(TEXT("face"), Face)) return true;
            const auto& Text = static_cast<const STextBlock&>(*Found);
            const auto Font = Text.GetFont();
            const auto* Composite = Font.GetCompositeFont();
            const bool Unhinted = Composite && !Composite->DefaultTypeface.Fonts.IsEmpty() &&
                Composite->DefaultTypeface.Fonts[0].Font.GetHinting() == EFontHinting::None;
            const auto Measured = MakeShared<FJsonObject>();
            Measured->SetStringField(TEXT("face"), Font.TypefaceFontName.ToString());
            Measured->SetNumberField(TEXT("points"), Font.Size);
            Measured->SetNumberField(TEXT("letterSpacing"), Font.LetterSpacing);
            Measured->SetBoolField(TEXT("unhinted"), Unhinted);
            Inspections->SetObjectField(ObservationKey, Measured);
            if (Font.TypefaceFontName != FName(*Face) || !Unhinted ||
                !FMath::IsNearlyEqual(Font.Size, float(Step.GetNumberField(TEXT("points")))))
            {
                Failure = FString::Printf(TEXT("Unexpected font for '%s': %s %.2f pt, unhinted=%d"),
                    *Label, *Font.TypefaceFontName.ToString(), Font.Size, Unhinted);
                Finish(C,false);
                return false;
            }
            return true;
        }

        const auto Button = FindVisibleWidget(Dialog.ToSharedRef(), [&](SWidget& Widget) {
            return (Widget.GetType() == TEXT("SButton") || Widget.GetType() == TEXT("SWowQuestLinkButton")) && Widget.IsEnabled() &&
                (Tag.IsEmpty() ? FindVisibleWidget(Widget.AsShared(), MatchesText).IsValid() : Widget.GetTag() == FName(*Tag));
        });
        if (!Button || Button->GetCachedGeometry().GetLocalSize().GetMin() < 1) return false;

        // Hit the actual arranged row. Dispatch through Slate, including its
        // hit-test grid and SButton handlers, exactly as a mouse click would.
        const FVector2D Screen = Button->GetCachedGeometry().GetAbsolutePositionAtCoordinates(FVector2D(.55,.5));
        auto& Slate = FSlateApplication::Get();
        bool NativeMouse=false;
        Step.TryGetBoolField(TEXT("nativeMouse"), NativeMouse);
        bool Click=false;
        Step.TryGetBoolField(TEXT("click"), Click);
        if (bRequireForeground && (!Click || !NativeMouse))
        {
            Failure=TEXT("Foreground dialog checks require a native mouse click");
            return false;
        }
        bool bVirtualBackgroundClick=false;
        Step.TryGetBoolField(TEXT("virtualBackgroundClick"), bVirtualBackgroundClick);
        if (bVirtualBackgroundClick && (!Click || NativeMouse))
        {
            Failure=TEXT("A virtual background click requires a button click without the native mouse");
            return false;
        }
#if PLATFORM_WINDOWS
        if (bRequireForeground)
        {
            // Never reposition the desktop cursor for this check while another app has focus.
            const auto Native=Window->GetNativeWindow();
            if (!Native || !Native->GetOSWindowHandle() || Native->GetOSWindowHandle()!=::GetForegroundWindow())
                return false;
        }
        const HWND ForegroundBefore=bVirtualBackgroundClick ? ::GetForegroundWindow() : nullptr;
        POINT HardwareBefore{};
        if (bVirtualBackgroundClick)
        {
            const auto Native=Window->GetNativeWindow();
            const auto TargetWindow=Native ? static_cast<HWND>(Native->GetOSWindowHandle()) : nullptr;
            if (!TargetWindow || !ForegroundBefore || TargetWindow==ForegroundBefore || !::GetCursorPos(&HardwareBefore))
                return false;
        }
#else
        if (bVirtualBackgroundClick || bRequireForeground)
        {
            Failure=TEXT("The dialog focus probe requires Windows focus and cursor diagnostics");
            return false;
        }
#endif
        const uint32 PointerIndex=bVirtualBackgroundClick ? 0 : FSlateApplication::CursorPointerIndex;
        uint32 User=Slate.GetCursorUser()->GetUserIndex();
        const FVector2D PreviousScreen=Slate.GetCursorPos();
        const auto& Geometry = Viewport->GetCachedGeometry();
        const FVector2D LocalSize = Geometry.GetLocalSize();
        if (LocalSize.GetMin()<1) return false;
        const FVector2D Relative=Geometry.AbsoluteToLocal(Screen)/LocalSize;
        if (NativeMouse)
        {
            if (!SavedSlateCursor.IsSet()) SavedSlateCursor=PreviousScreen;
#if PLATFORM_WINDOWS
            const auto& Hit=Button->GetCachedGeometry();
            const FSlateRect ButtonBounds(Geometry.AbsoluteToLocal(Hit.GetAbsolutePositionAtCoordinates(FVector2D::ZeroVector))/LocalSize,
                Geometry.AbsoluteToLocal(Hit.GetAbsolutePositionAtCoordinates(FVector2D(1,1)))/LocalSize);
            const bool Placed=PlaceNativeDialogPointer(Window,Screen,Relative,ButtonBounds);
            const bool Ready=ProbeHardwareCursor(C,ObservationKey+TEXT("-position"),true,bRequireForeground);
            if (!Placed || !Ready) return false;
#else
            Slate.SetCursorPos(Screen);
#endif
        }
        else
        {
            // Route this pointer through the target window without moving the desktop cursor.
            if (!DialogPointerUser) DialogPointerUser = Slate.FindOrCreateVirtualUser(0);
            User=DialogPointerUser->GetUserIndex();
        }
        const auto Path = Slate.LocateWindowUnderMouse(Screen, {Window.ToSharedRef()}, false, User);
        if (!Path.IsValid() || !Path.ContainsWidget(Button.Get())) return false;
        int32 Width, Height;
        C.GetViewportSize(Width, Height);
        if (Width < 1 || Height < 1) return false;
        const FVector2D Pixel=Relative*FVector2D(Width,Height);
        if (NativeMouse) C.GameplayProbePointer.Reset();
        else C.GameplayProbePointer = Pixel;
        const TSet<FKey> NoButtons;
        const auto VirtualUser=bVirtualBackgroundClick ? Slate.GetUser(User) : nullptr;
        const FVector2D PointerPrevious=VirtualUser ? FVector2D(VirtualUser->GetPointerPosition(PointerIndex))
            : (NativeMouse ? PreviousScreen : Screen);
        const FPointerEvent Move(User, PointerIndex, Screen, PointerPrevious, NoButtons,
            EKeys::Invalid, 0, FModifierKeysState());
        if (NativeMouse)
        {
            TGuardValue<bool> AllowPointer(InputGuard->SyntheticPointer,true);
            TGuardValue<bool> AllowGameplay(C.bProbeSyntheticKeyboard,true);
            Slate.ProcessMouseMoveEvent(Move);
        }
        else Slate.RoutePointerMoveEvent(Path, Move, false);
        if (!Button->IsHovered()) return false;
        const auto Row = MakeShared<FJsonObject>();
        Row->SetNumberField(TEXT("x"), Pixel.X);
        Row->SetNumberField(TEXT("y"), Pixel.Y);
        Row->SetBoolField(TEXT("click"), Click);
        Row->SetBoolField(TEXT("primaryMouse"), NativeMouse);
        Inspections->SetObjectField(ObservationKey, Row);
        if (Click)
        {
            const TSet<FKey> PressedButtons{EKeys::LeftMouseButton};
            const FPointerEvent Down(User, PointerIndex, Screen, Screen,
                PressedButtons, EKeys::LeftMouseButton, 0, FModifierKeysState());
            const FPointerEvent Up(User, PointerIndex, Screen, Screen,
                NoButtons, EKeys::LeftMouseButton, 0, FModifierKeysState());
            ExpectedDialogHover.Reset();
            if (NativeMouse)
            {
#if PLATFORM_WINDOWS
                if (!ProbeHardwareCursor(C,ObservationKey+TEXT("-position"),true,bRequireForeground)) return false;
#endif
                DialogPressFrame=GFrameCounter;
                PendingDialogRelease=Screen;
                PressedDialogButton=Button;
                TGuardValue<bool> AllowPointer(InputGuard->SyntheticPointer,true);
                TGuardValue<bool> AllowGameplay(C.bProbeSyntheticKeyboard,true);
                if (!Slate.ProcessMouseButtonDownEvent(Window->GetNativeWindow(),Down))
                {
                    Failure=TEXT("Dialog did not handle primary mouse press");
                    ReleaseNativeDialogButton();
                }
                return false;
            }
            // A virtual user on a regular SWindow still needs Slate to honor the
            // SButton capture reply while this process is in the background.
            const bool bCapturePolicy=Slate.GetHandleDeviceInputWhenApplicationNotActive();
            if (bVirtualBackgroundClick) Slate.SetHandleDeviceInputWhenApplicationNotActive(true);
            const bool Pressed=Slate.RoutePointerDownEvent(Path,Down).IsEventHandled();
            const bool bCaptured=Button->HasMouseCaptureByUser(User, int32(PointerIndex));
            const bool Released=Slate.RoutePointerUpEvent(Path,Up).IsEventHandled();
            if (bVirtualBackgroundClick) Slate.SetHandleDeviceInputWhenApplicationNotActive(bCapturePolicy);
#if PLATFORM_WINDOWS
            if (bVirtualBackgroundClick)
            {
                const bool bCaptureCleared=!VirtualUser->GetPointerCaptor(PointerIndex).IsValid();
                if (!bCaptureCleared) VirtualUser->ReleaseCapture(PointerIndex);
                POINT HardwareAfter{};
                const bool bHardwareUnchanged=::GetCursorPos(&HardwareAfter)
                    && HardwareAfter.x==HardwareBefore.x && HardwareAfter.y==HardwareBefore.y;
                const bool bForegroundUnchanged=::GetForegroundWindow()==ForegroundBefore;
                Row->SetBoolField(TEXT("virtualBackgroundClick"),true);
                Row->SetBoolField(TEXT("virtualCaptureTaken"),bCaptured);
                Row->SetBoolField(TEXT("virtualCaptureReleased"),bCaptureCleared);
                Row->SetBoolField(TEXT("desktopCursorUnchanged"),bHardwareUnchanged);
                Row->SetBoolField(TEXT("foregroundUnchanged"),bForegroundUnchanged);
                if (!bCaptured || !bCaptureCleared || !bHardwareUnchanged || !bForegroundUnchanged)
                {
                    Failure=TEXT("Virtual dialog click did not preserve the foreground and desktop cursor or complete capture");
                    return false;
                }
            }
#endif
            if (!Pressed || !Released)
            {
                Failure = FString::Printf(TEXT("Dialog button did not handle click: %s"), Tag.IsEmpty() ? *Label : *Tag);
                return false;
            }
        }
        else ExpectedDialogHover = Button;
        return true;
    }

    bool Walk(AWowGameplayController& C,const FVector& Point,float Range,bool AvoidObstacles=true)
    {
        APawn* Pawn=C.GetPawn();
        FVector Delta=Point-Pawn->GetActorLocation(); Delta.Z=0;
        if (!Delta.IsNearlyZero()) { const FRotator Facing=Delta.Rotation(); Pawn->SetActorRotation(Facing); C.SetControlRotation(Facing); }
        if (Delta.Size()<=Range*100)
        {
            if (auto* Character=Cast<ACharacter>(Pawn)) Character->GetCharacterMovement()->StopMovementImmediately();
            return true;
        }
        FVector Direction=Delta.GetSafeNormal();
        if (auto* Character=Cast<ACharacter>(Pawn); Character && AvoidObstacles)
        {
            // Drive normal movement around nearby trunks/walls instead of
            // treating a straight test route as a path through solid objects.
            const auto* Capsule=Character->GetCapsuleComponent();
            FCollisionQueryParams Query(SCENE_QUERY_STAT(GameplayProbeWalk),false,Character);
            if (const auto* TargetActor=C.SpawnedEntityActors.Find(C.TargetGuid); TargetActor && IsValid(*TargetActor)) Query.AddIgnoredActor(TargetActor->Get());
            FHitResult Hit;
            const float Radius=Capsule->GetScaledCapsuleRadius()+5;
            const float Step=Character->GetCharacterMovement()->MaxStepHeight;
            const float HalfHeight=FMath::Max(Radius,(Capsule->GetScaledCapsuleHalfHeight()*2-Step-4)*.5f);
            const FVector Start=Pawn->GetActorLocation()+FVector(0,0,Step*.5f);
            const auto Shape=FCollisionShape::MakeCapsule(Radius,HalfHeight);
            if (C.GetWorld()->SweepSingleByChannel(Hit,Start,Start+Direction*180,FQuat::Identity,ECC_Pawn,Shape,Query)
                && Hit.ImpactNormal.Z<.5f)
            {
                FVector Tangent=FVector::CrossProduct(FVector::UpVector,Hit.ImpactNormal).GetSafeNormal2D();
                if (Avoiding.Get()!=Hit.GetComponent()) { Avoiding=Hit.GetComponent(); AvoidSide=FVector::DotProduct(Tangent,Direction)>=0?1.f:-1.f; }
                Direction=(Tangent*AvoidSide+Direction*.15f).GetSafeNormal2D();
            }
            else Avoiding.Reset();
        }
        Pawn->AddMovementInput(Direction,1); return false;
    }

    bool ObserveDazeRun(AWowGameplayController& C,const FJsonObject& Step,double Now)
    {
        const auto* Entity=C.ConnectionManager->PacketHandler.EntityManager.GetLocalPlayer();
        auto* LocalCharacter=Cast<ACharacter>(C.GetPawn());
        const TArray<TSharedPtr<FJsonValue>>* Route=nullptr;
        if (!LocalCharacter || !Entity || !Entity->GetHealth() || !Step.TryGetArrayField(TEXT("route"),Route) || Route->Num()<2)
        {
            Failure=TEXT("Daze measurement requires a living player and two road waypoints");
            return false;
        }
        const auto& Position=LocalCharacter->GetActorLocation();
        auto* Movement=LocalCharacter->GetCharacterMovement();
        const auto* DazeAura=Entity->Auras.FindByPredicate([](const FAuraInfo& Aura) { return Aura.bActive && Aura.SpellId==1604; });
        const bool bDazed=DazeAura!=nullptr;
        if (bDazed && DazeAppliedAt==0 && DazeRunSamples[0].Seconds>=.7)
        {
            DazeAppliedAt=Now;
            DazeLastApplicationAt=DazeAura->UpdatedAt;
            DazeStableSince=Now;
        }
        if (bDazed && DazeAppliedAt!=0 && DazeExpiredAt==0 && DazeAura->UpdatedAt>DazeLastApplicationAt)
        {
            DazeLastApplicationAt=DazeAura->UpdatedAt;
            ++DazeRefreshes;
        }
        if (!bDazed && DazeAppliedAt!=0 && DazeExpiredAt==0)
        {
            DazeExpiredAt=Now;
            DazeStableSince=Now;
        }
        if (DazeStableSince==0) DazeStableSince=Now;
        const int32 Phase=DazeExpiredAt!=0 ? 2 : (DazeAppliedAt!=0 ? 1 : 0);
        auto& Sample=DazeRunSamples[Phase];
        const double Delta=Now-DazePreviousAt;
        const double Distance=FVector::Dist2D(Position,DazePreviousPosition)/100.;
        const bool bExpectedAura=Phase==1;
        if (bDazed==bExpectedAura && Now-DazeStableSince>=.30 && Delta>0 && Delta<=.25 &&
            Movement->IsMovingOnGround() && Distance/Delta>1.5 && Sample.Seconds<1.1)
        {
            Sample.Seconds+=Delta;
            Sample.Yards+=Distance;
            Sample.ServerSpeed+=Entity->Movement.RunSpeed*Delta;
            Sample.LocalCap+=Movement->MaxWalkSpeed/100.*Delta;
        }
        DazePreviousAt=Now;
        DazePreviousPosition=Position;

        const FString CapturePath=Output/TEXT("02-live-daze.png");
        if (bDazed && Phase==1 && Sample.Seconds>=.45 && !bDazeCaptured)
        {
            FScreenshotRequest::RequestScreenshot(CapturePath,true,false);
            bDazeCaptured=true;
        }
        if (Phase==2 && Sample.Seconds>=.7)
        {
            const TCHAR* Names[]={TEXT("before"),TEXT("dazed"),TEXT("after")};
            const double Expected[]={7.,3.5,7.};
            auto Report=MakeShared<FJsonObject>();
            const double Duration=DazeExpiredAt-DazeLastApplicationAt;
            Report->SetNumberField(TEXT("auraSeconds"),DazeExpiredAt-DazeAppliedAt);
            Report->SetNumberField(TEXT("secondsAfterLastApplication"),Duration);
            Report->SetNumberField(TEXT("refreshes"),DazeRefreshes);
            bool bValid=Duration>=3.4 && Duration<=4.6;
            for (int32 I=0; I<3; ++I)
            {
                const auto& Run=DazeRunSamples[I];
                const double Time=FMath::Max(Run.Seconds,UE_DOUBLE_SMALL_NUMBER);
                auto Row=MakeShared<FJsonObject>();
                Row->SetNumberField(TEXT("sampleSeconds"),Run.Seconds);
                Row->SetNumberField(TEXT("yardsPerSecond"),Run.Yards/Time);
                Row->SetNumberField(TEXT("serverSpeed"),Run.ServerSpeed/Time);
                Row->SetNumberField(TEXT("localCap"),Run.LocalCap/Time);
                Report->SetObjectField(Names[I],Row);
                bValid&=Run.Seconds>=.7 && FMath::IsNearlyEqual(Run.Yards/Time,Expected[I],.85) &&
                    FMath::IsNearlyEqual(Run.ServerSpeed/Time,Expected[I],.15) &&
                    FMath::IsNearlyEqual(Run.LocalCap/Time,Expected[I],.15);
            }
            Inspections->SetObjectField(TEXT("dazeRun"),Report);
            if (!bValid || !bDazeCaptured || IFileManager::Get().FileSize(*CapturePath)<=0)
                Failure=TEXT("Live Daze must slow real ground movement for four seconds, then restore speed");
            Movement->StopMovementImmediately();
            return bValid && Failure.IsEmpty();
        }
        const auto& Point=(*Route)[DazeWaypoint]->AsArray();
        if (Point.Num()!=3)
        {
            Failure=TEXT("A Daze road waypoint must have three coordinates");
            return false;
        }
        if (Walk(C,FWowCoordinate::WowToUE(Point[0]->AsNumber(),Point[1]->AsNumber(),Point[2]->AsNumber()),1.5f))
        {
            DazeWaypoint=(DazeWaypoint+1)%Route->Num();
            DazeStableSince=Now;
        }
        return false;
    }

    FVector SideViewFocus(const APawn& Pawn, const UBoxComponent& Target) const
    {
        FVector Focus = (Pawn.GetActorLocation() + Target.Bounds.Origin) * .5;
        // Leave space for a quest marker and overhead name above humanoids.
        Focus.Z = FMath::Max(Pawn.GetActorLocation().Z, Target.Bounds.Origin.Z) + 25;
        return Focus;
    }

    bool FrameFromSide(AWowGameplayController& C, AActor& Target, double Distance)
    {
        APawn* Pawn = C.GetPawn();
        SideTarget = FindObjectFast<UBoxComponent>(&Target, TEXT("UnitSelection"));
        if (!Pawn || !SideTarget.IsValid()) return false;
        if (!SideCamera.IsValid()) SideCamera = C.GetWorld()->SpawnActor<ACameraActor>();
        if (!SideCamera.IsValid()) return false;
        const FVector Forward = (Target.GetActorLocation() - Pawn->GetActorLocation()).GetSafeNormal2D();
        const FVector Right = Forward.IsNearlyZero() ? Pawn->GetActorRightVector() : FVector::CrossProduct(FVector::UpVector, Forward);
        const FVector Lift(0, 0, Distance * .20);
        const FVector Focus = SideViewFocus(*Pawn, *SideTarget.Get());
        FCollisionQueryParams Query(SCENE_QUERY_STAT(ProbeSideCamera), true, Pawn);
        Query.AddIgnoredActor(&Target);
        SideCameraOffset = Right * Distance + Lift;
        if (C.GetWorld()->LineTraceTestByChannel(Focus, Focus + SideCameraOffset, ECC_Visibility, Query))
            SideCameraOffset = -Right * Distance + Lift;
        SideCamera->GetCameraComponent()->SetConstraintAspectRatio(false);
        SideCamera->GetCameraComponent()->SetFieldOfView(66);
        SideCamera->SetActorLocationAndRotation(Focus + SideCameraOffset, (-SideCameraOffset).Rotation());
        C.SetViewTarget(SideCamera.Get());
        return true;
    }

#if !UE_BUILD_SHIPPING
    static TSharedRef<FJsonObject> PeerOutfitFields(const FWowEntity& Player)
    {
        const auto Row = MakeShared<FJsonObject>();
        Row->SetStringField(TEXT("guid"), FString::Printf(TEXT("%llu"), Player.Guid));
        Row->SetNumberField(TEXT("skin"), Player.GetFieldByte(PlayerField::BYTES, 0));
        Row->SetNumberField(TEXT("face"), Player.GetFieldByte(PlayerField::BYTES, 1));
        Row->SetNumberField(TEXT("hairStyle"), Player.GetFieldByte(PlayerField::BYTES, 2));
        Row->SetNumberField(TEXT("hairColor"), Player.GetFieldByte(PlayerField::BYTES, 3));
        Row->SetNumberField(TEXT("facialStyle"), Player.GetFieldByte(PlayerField::BYTES_2, 0));
        constexpr uint8 Slots[] = {PlayerField::EQUIPMENT_SLOT_SHIRT, PlayerField::EQUIPMENT_SLOT_LEGS,
            PlayerField::EQUIPMENT_SLOT_FEET, PlayerField::EQUIPMENT_SLOT_MAINHAND};
        for (const uint8 Slot : Slots)
        {
            Row->SetNumberField(FString::FromInt(Slot), Player.GetField(PlayerField::VISIBLE_ITEM_BASE + 2 * Slot));
        }
        return Row;
    }

    static UTexture2D* FindPeerOutfitAtlas(const USkeletalMeshComponent& Mesh)
    {
        UTexture2D* Atlas = nullptr;
        for (const auto* Material : Mesh.GetMaterials())
        {
            UTexture* Texture = nullptr;
            if (!Material || !Material->GetTextureParameterValue(FMaterialParameterInfo(TEXT("BaseTexture")), Texture))
                continue;
            auto* Candidate = Cast<UTexture2D>(Texture);
            if (Candidate && Candidate->GetSizeX() == Candidate->GetSizeY() && Candidate->GetSizeX() >= 256 &&
                (!Atlas || Candidate->GetSizeX() > Atlas->GetSizeX()))
                Atlas = Candidate;
        }
        return Atlas;
    }

    static TArray<uint8> ReadPeerOutfitAtlas(UTexture2D* Atlas)
    {
        auto* PlatformData = Atlas ? Atlas->GetPlatformData() : nullptr;
        if (!PlatformData || PlatformData->Mips.IsEmpty()) return {};
        auto& Bulk = PlatformData->Mips[0].BulkData;
        const int64 Size = Bulk.GetBulkDataSize();
        if (!Bulk.IsBulkDataLoaded() || Size <= 0 || Size > MAX_int32) return {};
        TArray<uint8> Pixels;
        if (const auto* Data = static_cast<const uint8*>(Bulk.LockReadOnly()))
            Pixels.Append(Data, int32(Size));
        Bulk.Unlock();
        return Pixels;
    }

    static FString PeerOutfitAtlasCrc(const TArray<uint8>& Pixels)
    {
        return Pixels.IsEmpty() ? FString() : FString::Printf(TEXT("%08X"), FCrc::MemCrc32(Pixels.GetData(), Pixels.Num()));
    }

    static FString ExpectedPeerOutfitAtlasCrc(AWowGameplayController& C, bool bShirtEquipped)
    {
        // The runner verifies these customization values and item display IDs
        // against the server's saved character and the original 12340 DBCs.
        FWowCharacterTexture::FCustomization Look;
        Look.RaceId = 1;
        Look.SkinColor = 4;
        Look.FaceVariation = 1;
        Look.HairStyle = 1;
        Look.HairColor = 4;
        auto* Base = FWowCharacterTexture::BuildCompositeTexture(C.CachedMpq, C.CachedAssetCache, Look);
        auto Pixels = ReadPeerOutfitAtlas(Base);
        if (!Base || Base->GetPixelFormat() != PF_R8G8B8A8 ||
            Pixels.Num() != int64(Base->GetSizeX()) * Base->GetSizeY() * 4) return {};

        FWowCharacterTexture::FBodyEquipment Items;
        Items.RaceId = 1;
        Items.ShirtDisplayId = bShirtEquipped ? 9891 : 0;
        Items.PantsDisplayId = 9892;
        Items.BootsDisplayId = 10141;
        FWowCharacterTexture::ApplyEquipmentOverlays(Pixels, Base->GetSizeX(), Base->GetSizeY(),
            Items, C.CachedMpq, C.CachedAssetCache);
        return PeerOutfitAtlasCrc(Pixels);
    }

    // Sample the deformed body vertices used by the remote model. A root or an
    // ankle bone alone cannot tell whether the visible boot is below the terrain.
    bool SamplePeerFeet(AWowGameplayController& C, const FJsonObject& Step, double Now)
    {
        const uint64 Guid = uint64(Spec->GetNumberField(TEXT("qaOutfitPeerGuid")));
        if (!Guid || !Peer || !Peer->Ready() || Peer->Guid() != Guid ||
            Peer->Get()->PacketHandler.CurrentMapId != 0) return false;
        auto* Owner = Peer->Get()->PacketHandler.EntityManager.GetLocalPlayer();
        const auto* Remote = C.ConnectionManager->PacketHandler.EntityManager.FindPlayer(Guid);
        AActor* Actor = C.SpawnedEntityActors.FindRef(Guid).Get();
        if (!Owner || Owner->Guid != Guid || !Remote || !IsValid(Actor)) return false;
        const FString Phase = Step.GetStringField(TEXT("phase"));
        const auto& Move = Remote->Movement;
        const bool bMoving = (Move.MoveFlags & WowLocalMovement::HorizontalMask) != 0;
        const FVector Root = Actor->GetActorLocation();
        const FVector Network = FWowCoordinate::WowToUE(Move.Position);
        if (Phase == TEXT("walk"))
        {
            // Short, bounded walk by the owned peer, with ground support from
            // the loaded level instead of copying the starting Z along a slope.
            if (!bInvoked)
            {
                if (!Move.bPositionFromCreate || bMoving || !Inspections->HasField(TEXT("entry"))) return false;
                bInvoked = true;
                FootOrigin = Owner->Movement.Position;
                FootSentAt = Now;
                Owner->Movement.Orientation = 0;
                Peer->Get()->SendMovement(WowOpcode::MSG_MOVE_START_FORWARD, FootOrigin, 0, 1);
                return false;
            }
            if (!Move.bPositionFromCreate && bMoving && !Inspections->HasField(TEXT("start")))
            {
                if (!MeasurePeerFeet(*Actor, Network, Move, TEXT("start"))) return false;
            }
            if (!Inspections->HasField(TEXT("start"))) return false;
            if (bMoving && Move.Position.X > FootOrigin.X + .5 && !Inspections->HasField(TEXT("stride")))
            {
                if (!MeasurePeerFeet(*Actor, Network, Move, TEXT("stride"))) return false;
            }
            if (Now - FootSentAt < .1) return false;
            const double X = FMath::Min(3., Owner->Movement.Position.X - FootOrigin.X + FMath::Min(.8, (Now - FootSentAt) * 5.));
            const bool bStop = X >= 3.;
            FVector Next = FootOrigin + FVector(X, 0, 0);
            FHitResult Hit;
            if (!FWowWorldCollision::FindFloor(C.GetWorld(), FWowCoordinate::WowToUE(Next), Actor, Hit, 50, 50))
                return false;
            Next.Z = (Hit.ImpactPoint.Z + 2.) / FWowCoordinate::SCALE;
            Owner->Movement.Position = Next;
            FootSentAt = Now;
            Peer->Get()->SendMovement(bStop ? WowOpcode::MSG_MOVE_STOP : WowOpcode::MSG_MOVE_HEARTBEAT, Next, 0, bStop ? 0 : 1);
            return bStop;
        }
        if (bMoving || Now - StepStarted < .8 || (Phase == TEXT("entry")) != Move.bPositionFromCreate) return false;
        if (Phase == TEXT("stop") && (!Move.Position.Equals(Owner->Movement.Position, .02) ||
            !Root.Equals(Network, 1.0))) return false;
        return MeasurePeerFeet(*Actor, Network, Move, Phase);
    }

    FVector FootOrigin = FVector::ZeroVector;
    double FootSentAt = 0;

    bool MeasurePeerFeet(AActor& Actor, const FVector& Network, const FWowMovementInfo& Move, const FString& Phase)
    {
        auto* Mesh = FindObjectFast<USkeletalMeshComponent>(&Actor, TEXT("CharacterMesh"));
        const auto* Data = Mesh && Mesh->GetSkeletalMeshAsset() ? Mesh->GetSkeletalMeshAsset()->GetResourceForRendering() : nullptr;
        if (!Data || Data->LODRenderData.IsEmpty() || !Mesh->IsVisible()) return false;
        const auto& Lod = Data->LODRenderData[0];
        const auto& Rest = Lod.StaticVertexBuffers.PositionVertexBuffer;
        const auto* Weights = Mesh->GetSkinWeightBuffer(0);
        if (!Weights || !Weights->GetNeedsCPUAccess() || !Rest.GetVertexData()) return false;
        TArray<FMatrix44f> Matrices;
        TArray<FVector3f> Points;
        Mesh->GetCurrentRefToLocalMatrices(Matrices, 0);
        if (Matrices.IsEmpty()) return false;
        USkinnedMeshComponent::ComputeSkinnedPositions(Mesh, Points, Matrices, Lod, *Weights);
        if (uint32(Points.Num()) != Rest.GetNumVertices()) return false;
        // The human bind pose faces local +Y. Classify before animation so a
        // foot crossing the midline during a stride stays on the correct side.
        // Trace under each sole vertex. On sloping ground the lowest point
        // in world space need not have the least clearance.
        const FVector Root = Actor.GetActorLocation();
        const auto Row = MakeShared<FJsonObject>();
        double Gaps[2] = { 1e9, 1e9 };
        int32 Samples[2] = {};
        const auto Sample = [&](const FVector& P, int32 Side)
        {
            FHitResult Hit;
            if (FMath::Abs(P.Z - Root.Z) > 140. ||
                !FWowWorldCollision::FindFloor(Actor.GetWorld(), P, &Actor, Hit, 60, 160)) return false;
            const double Gap = P.Z - Hit.ImpactPoint.Z;
            if (Side != 2)
            {
                ++Samples[Side];
                if (Gap >= Gaps[Side]) return true;
                Gaps[Side] = Gap;
            }
            const FString Key = Side == 2 ? TEXT("root") : Side ? TEXT("left") : TEXT("right");
            Row->SetNumberField(Key + TEXT("ZCm"), P.Z);
            Row->SetNumberField(Key + TEXT("FloorCm"), Hit.ImpactPoint.Z);
            Row->SetNumberField(Key + TEXT("GapCm"), Gap);
            return true;
        };
        for (const auto& Section : Lod.RenderSections)
        {
            if (!Section.IsValid() || !Mesh->IsMaterialSectionShown(Section.MaterialIndex, 0)) continue;
            const uint32 End = Section.BaseVertexIndex + Section.NumVertices;
            if (End > Rest.GetNumVertices()) return false;
            for (uint32 I = Section.BaseVertexIndex; I < End; ++I)
            {
                const auto Bind = Rest.VertexPosition(I);
                if (Bind.Z > 18.f || FMath::Abs(Bind.X) < 1.f) continue;
                const FVector P = Mesh->GetComponentTransform().TransformPosition(FVector(Points[I]));
                if (!Sample(P, Bind.X > 0 ? 1 : 0)) return false;
            }
        }
        if (!Samples[0] || !Samples[1] || !Sample(Root, 2)) return false;
        Row->SetNumberField(TEXT("rightSamples"), Samples[0]);
        Row->SetNumberField(TEXT("leftSamples"), Samples[1]);
        Row->SetBoolField(TEXT("create"), Move.bPositionFromCreate);
        Row->SetNumberField(TEXT("flags"), Move.MoveFlags);
        Row->SetNumberField(TEXT("x"), Move.Position.X);
        Row->SetNumberField(TEXT("y"), Move.Position.Y);
        Row->SetNumberField(TEXT("networkZCm"), Network.Z);
        Row->SetNumberField(TEXT("vertices"), Points.Num());
        Inspections->SetObjectField(Phase, Row);
        return true;
    }

    bool SamplePeerOutfit(AWowGameplayController& C, FWowEntityManager& Entities, const FJsonObject& Step)
    {
        const uint64 Guid = uint64(Spec->GetNumberField(TEXT("qaOutfitPeerGuid")));
        const FString Label = Step.GetStringField(TEXT("label"));
        if (!Guid || Guid == Entities.LocalPlayerGuid || !Peer || Peer->Guid() != Guid)
        {
            Failure = TEXT("Outfit observations require the exact owned QA peer");
            return false;
        }
        const auto* ObserverPeer = Entities.FindPlayer(Guid);
        auto* Actor = C.SpawnedEntityActors.FindRef(Guid).Get();
        const auto* Hand = C.WorldHandEquipment.Find(Guid);
        if (Label == TEXT("peerAbsent"))
        {
            if (!Peer->Complete() || ObserverPeer || IsValid(Actor) || Hand) return false;
            const auto Row = MakeShared<FJsonObject>();
            Row->SetStringField(TEXT("guid"), FString::Printf(TEXT("%llu"), Guid));
            Row->SetBoolField(TEXT("entityGone"), true);
            Row->SetBoolField(TEXT("actorGone"), true);
            Row->SetBoolField(TEXT("attachmentGone"), true);
            Inspections->SetObjectField(Label, Row);
            return true;
        }
        const FWowEntityManager* OwnerEntities = Peer->Ready() ? &Peer->Get()->PacketHandler.EntityManager : nullptr;
        const auto* Owner = OwnerEntities ? OwnerEntities->GetLocalPlayer() : nullptr;
        if (!Owner || Owner->Guid != Guid || !ObserverPeer || !IsValid(Actor)) return false;

        const bool bShirtEquipped = Step.GetBoolField(TEXT("shirtEquipped"));
        constexpr uint16 ShirtField = PlayerField::VISIBLE_ITEM_BASE + 2 * PlayerField::EQUIPMENT_SLOT_SHIRT;
        const uint64 Equipped = Owner->GetEquipmentItemGuid(PlayerField::EQUIPMENT_SLOT_SHIRT);
        if ((Equipped != 0) != bShirtEquipped || ObserverPeer->GetField(ShirtField) != (bShirtEquipped ? 38u : 0u))
            return false;

        const auto* Mesh = FindObjectFast<USkeletalMeshComponent>(Actor, TEXT("CharacterMesh"));
        auto* Atlas = Mesh ? FindPeerOutfitAtlas(*Mesh) : nullptr;
        const FString BodyAtlas = PeerOutfitAtlasCrc(ReadPeerOutfitAtlas(Atlas));
        if (BodyAtlas.IsEmpty()) return false;
        bool bBaseline = false;
        Spec->TryGetBoolField(TEXT("qaOutfitExpectBaseline"), bBaseline);
        if (!bBaseline)
        {
            FString& Expected = PeerOutfitExpectedAtlas[bShirtEquipped ? 1 : 0];
            if (Expected.IsEmpty()) Expected = ExpectedPeerOutfitAtlasCrc(C, bShirtEquipped);
            if (Expected.IsEmpty() || BodyAtlas != Expected) return false;
        }

        const auto Row = PeerOutfitFields(*ObserverPeer);
        uint64 ShirtGuid = Equipped;
        if (!ShirtGuid)
        {
            for (uint8 BagSlot = 0; BagSlot < 16; ++BagSlot)
            {
                const auto* Item = OwnerEntities->FindItem(Owner->GetBackpackItemGuid(BagSlot));
                if (Item && Item->Entry == 38) { ShirtGuid = Item->Guid; break; }
            }
        }
        Row->SetNumberField(TEXT("shirtGuidLow"), uint32(ShirtGuid));
        Row->SetBoolField(TEXT("shirtEquippedByOwner"), Equipped != 0);
        Row->SetStringField(TEXT("bodyAtlasCrc"), BodyAtlas);
        Row->SetBoolField(TEXT("bodyAtlasMatchesRealmLook"), !bBaseline);
        const auto* Hair = FindObjectFast<USkeletalMeshComponent>(Actor, TEXT("HairMesh"));
        Row->SetBoolField(TEXT("hairVisible"), Hair && Hair->IsVisible() && Hair->GetSkeletalMeshAsset());
        const auto* Sword = Hand ? Cast<UPrimitiveComponent>(Hand->Slots[0].Component.Get()) : nullptr;
        Row->SetNumberField(TEXT("weaponDisplay"), Hand ? Hand->Slots[0].DisplayId : 0);
        Row->SetBoolField(TEXT("weaponVisible"), Sword && Sword->IsVisible() && Sword->IsRegistered());
        const FVector Position = FWowCoordinate::UEToWow(Actor->GetActorLocation());
        Row->SetNumberField(TEXT("x"), Position.X);
        Row->SetNumberField(TEXT("y"), Position.Y);
        Row->SetNumberField(TEXT("z"), Position.Z);
        Inspections->SetObjectField(Label, Row);
        return ShirtGuid != 0;
    }
#endif

#if !UE_BUILD_SHIPPING
    struct FCrowdPeerQueries
    {
        static constexpr uint32 Entries[] = {3889, 1769, 2575, 1770, 3376, 201, 202, 3377, 1767, 1766, 11364};
        static constexpr uint32 DirectEntry = 11364;
        uint64 Guid = 0;
        double CreatedAt = 0;
        TMap<uint32, double> Requested;
        TMap<uint32, double> Received;
        int32 FirstBatch = 0;
        int32 BackgroundBeforeDirect = 0;
        bool bDirectImmediate = false;
        bool bVisibleOutfit = false;
        bool bComplete = false;
    };
    TSharedPtr<FCrowdPeerQueries> CrowdQueries;

    static bool IsCrowdOutfit(const FWowEntity& Entity)
    {
        for (int32 EntryIndex = 0; EntryIndex < UE_ARRAY_COUNT(FCrowdPeerQueries::Entries); ++EntryIndex)
        {
            const uint8 Slot = WowBodyItemVisual::Slots[EntryIndex];
            if (Entity.GetField(PlayerField::VISIBLE_ITEM_BASE + 2 * Slot) != FCrowdPeerQueries::Entries[EntryIndex])
                return false;
        }
        // The displayed costume includes the helm and cloak.
        return (Entity.GetField(PlayerField::FLAGS) & 0xC00) == 0;
    }

    bool ArmCrowdPeerQueries(AWowGameplayController& C)
    {
        const uint64 Guid = uint64(Spec->GetNumberField(TEXT("qaCrowdPeerGuid")));
        auto& Packets = C.ConnectionManager->PacketHandler;
        if (!Guid || Guid == Packets.EntityManager.LocalPlayerGuid || CrowdQueries ||
            Packets.EntityManager.Find(Guid)) return false;
        for (const uint32 Entry : FCrowdPeerQueries::Entries)
            if (Packets.RequestedItems.Contains(Entry) || Packets.ItemTemplates.Contains(Entry)) return false;

        CrowdQueries = MakeShared<FCrowdPeerQueries>();
        CrowdQueries->Guid = Guid;
        Packets.EntityManager.OnEntityCreated.AddWeakLambda(&C, [Audit = CrowdQueries](const FWowEntity& Entity)
        {
            if (Entity.Guid != Audit->Guid || !Entity.IsPlayer() || Audit->CreatedAt) return;
            Audit->CreatedAt = FPlatformTime::Seconds();
            Audit->bVisibleOutfit = IsCrowdOutfit(Entity);
            UE_LOG(LogTemp, Log, TEXT("QA_CROWD_BEGIN guid=%llu"), Audit->Guid);
        });
        Packets.OnItemTemplateReceived.AddWeakLambda(&C, [Audit = CrowdQueries, &Packets](uint32 Entry)
        {
            if (!Audit->CreatedAt || Audit->bComplete || !Packets.ItemTemplates.Contains(Entry) ||
                Audit->Received.Contains(Entry)) return;
            for (const uint32 Expected : FCrowdPeerQueries::Entries)
            {
                if (Expected != Entry) continue;
                Audit->Received.Add(Entry, (FPlatformTime::Seconds() - Audit->CreatedAt) * 1000.0);
                break;
            }
        });
        return true;
    }

    void TickCrowdPeerQueries(AWowGameplayController& C)
    {
        if (!CrowdQueries || !CrowdQueries->CreatedAt || CrowdQueries->bComplete || !C.ConnectionManager) return;
        auto& Audit = *CrowdQueries;
        auto& Packets = C.ConnectionManager->PacketHandler;
        const double Elapsed = (FPlatformTime::Seconds() - Audit.CreatedAt) * 1000.0;
        for (const uint32 Entry : FCrowdPeerQueries::Entries)
            if (Packets.RequestedItems.Contains(Entry) && !Audit.Requested.Contains(Entry))
                Audit.Requested.Add(Entry, Elapsed);
        if (!Audit.FirstBatch && !Audit.Requested.IsEmpty()) Audit.FirstBatch = Audit.Requested.Num();

        // The native probe ticks ahead of the appearance pump. Join the queue
        // through the same direct API used by a foreground tooltip request.
        if (Audit.FirstBatch && !Audit.bDirectImmediate && Audit.Requested.Num() < UE_ARRAY_COUNT(FCrowdPeerQueries::Entries) &&
            !Packets.RequestedItems.Contains(FCrowdPeerQueries::DirectEntry))
        {
            Audit.BackgroundBeforeDirect = Audit.Requested.Num();
            C.ConnectionManager->RequestItemTemplate(FCrowdPeerQueries::DirectEntry);
            Audit.bDirectImmediate = Packets.RequestedItems.Contains(FCrowdPeerQueries::DirectEntry) &&
                !Packets.AppearanceOnlyItemQueries.Contains(FCrowdPeerQueries::DirectEntry);
            if (Audit.bDirectImmediate) Audit.Requested.Add(FCrowdPeerQueries::DirectEntry, Elapsed);
        }
    }

    bool FinishCrowdPeerQueries(AWowGameplayController& C)
    {
        if (!CrowdQueries || !CrowdQueries->bVisibleOutfit || !Peer || !Peer->Ready() ||
            Peer->Guid() != CrowdQueries->Guid || !C.SpawnedEntityActors.FindRef(CrowdQueries->Guid) ||
            CrowdQueries->Received.Num() != UE_ARRAY_COUNT(FCrowdPeerQueries::Entries) ||
            CrowdQueries->Requested.Num() != UE_ARRAY_COUNT(FCrowdPeerQueries::Entries)) return false;

        auto& Audit = *CrowdQueries;
        const auto Row = MakeShared<FJsonObject>();
        Row->SetStringField(TEXT("guid"), LexToString(Audit.Guid));
        Row->SetBoolField(TEXT("coldCreateOutfit"), Audit.bVisibleOutfit);
        Row->SetNumberField(TEXT("firstBatch"), Audit.FirstBatch);
        Row->SetNumberField(TEXT("directEntry"), FCrowdPeerQueries::DirectEntry);
        Row->SetNumberField(TEXT("backgroundBeforeDirect"), Audit.BackgroundBeforeDirect);
        Row->SetBoolField(TEXT("directImmediate"), Audit.bDirectImmediate);
        TArray<TSharedPtr<FJsonValue>> Items;
        for (const uint32 Entry : FCrowdPeerQueries::Entries)
        {
            const auto Item = MakeShared<FJsonObject>();
            Item->SetNumberField(TEXT("entry"), Entry);
            Item->SetNumberField(TEXT("requestedByMs"), Audit.Requested.FindChecked(Entry));
            Item->SetNumberField(TEXT("receivedMs"), Audit.Received.FindChecked(Entry));
            Items.Add(MakeShared<FJsonValueObject>(Item));
        }
        Row->SetArrayField(TEXT("items"), Items);
        Inspections->SetObjectField(TEXT("crowdQueries"), Row);
        Audit.bComplete = true;
        UE_LOG(LogTemp, Log, TEXT("QA_CROWD_END guid=%llu"), Audit.Guid);
        return true;
    }
#endif

    bool InspectPetControl(AWowGameplayController& C, const FJsonObject& Step)
    {
        auto& Handler = C.ConnectionManager->PacketHandler;
        const auto* Player = Handler.EntityManager.GetLocalPlayer();
        const auto* Hunter = Cast<AWowPlayerCharacter>(C.GetPawn());
        const uint64 PetGuid = Player ? Player->GetField64(UnitField::SUMMON) : 0;
        const auto* Pet = Handler.EntityManager.FindUnit(PetGuid);
        const auto* PetActor = C.SpawnedEntityActors.FindRef(PetGuid).Get();
        if (!Player || !Hunter || !Hunter->CameraBoom || !Pet || !IsValid(PetActor)) return false;
        const auto* Controlled = C.ControlledUnitMover.Get();
        const auto* Movement = Controlled ? Controlled->GetCharacterMovement() : nullptr;
        const bool bPossessed = Step.GetBoolField(TEXT("possessed"));
        const uint64 Farsight = Player->GetField64(PlayerField::FARSIGHT);
        const uint64 RequestedMover = bPossessed ? PetGuid : Player->Guid;
        const FVector Pivot = Hunter->CameraBoom->GetComponentLocation() + Hunter->CameraBoom->TargetOffset;
        FVector ExpectedPivot = bPossessed && Controlled ? Controlled->GetActorLocation() : Hunter->GetActorLocation();
        if (!bPossessed)
        {
            // On foot the hunter's camera is measured from the feet.
            // Reconstruct the standing eye position from the original M2 and collision data.
            const auto* Walking = Cast<UWowPlayerMovementComponent>(Hunter->GetCharacterMovement());
            const auto Model = Hunter->AnimationController ? Hunter->AnimationController->GetRuntimeModel() : nullptr;
            const auto* Eye = Model ? Model->Attachments.FindByPredicate([](const FM2Attachment& A) { return A.Id == 17; }) : nullptr;
            if (!Walking || !Eye || !Hunter->GetMesh() || !FMath::IsFinite(Eye->Position.Z)) return false;
            const double Height = Player->Movement.CollisionHeight > 0.f ? Player->Movement.CollisionHeight :
                Walking->GetNativeCollisionHeight(FDbcStore::Get()) / FWowCoordinate::SCALE;
            const double EyeHeight = (Eye->Position.Z + 0.097222224) * Hunter->GetMesh()->GetComponentScale().Z;
            ExpectedPivot.Z -= Hunter->GetCapsuleComponent()->GetScaledCapsuleHalfHeight();
            ExpectedPivot.Z += FMath::Clamp(EyeHeight, 5.0 / 6.0, FMath::Max(5.0 / 6.0, Height - 1.0 / 6.0)) * FWowCoordinate::SCALE;
        }
        const double PivotError = FVector::Distance(Pivot, ExpectedPivot) / FWowCoordinate::SCALE;
        const double PetDistance = FVector::Dist2D(PetActor->GetActorLocation(), Hunter->GetActorLocation()) / FWowCoordinate::SCALE;
        double MinimumDistance = 0;
        Step.TryGetNumberField(TEXT("minPetDistance"), MinimumDistance);
        const bool bReady = Handler.GetActiveMover() == RequestedMover && Farsight == (bPossessed ? PetGuid : 0) &&
            (bPossessed ? Movement && Movement->MovementMode != MOVE_None && C.ControlledUnitGuid == PetGuid
                : !Controlled && !C.ControlledUnitGuid) &&
            PivotError < .25 && PetDistance >= MinimumDistance;
        const auto Row = MakeShared<FJsonObject>();
        Row->SetStringField(TEXT("hunterGuid"), FString::Printf(TEXT("%llu"), Player->Guid));
        Row->SetStringField(TEXT("petGuid"), FString::Printf(TEXT("%llu"), PetGuid));
        Row->SetStringField(TEXT("moverGuid"), FString::Printf(TEXT("%llu"), Handler.GetActiveMover()));
        Row->SetStringField(TEXT("farsightGuid"), FString::Printf(TEXT("%llu"), Farsight));
        Row->SetNumberField(TEXT("cameraPivotErrorYards"), PivotError);
        Row->SetNumberField(TEXT("cameraZFromHunterYards"), (Pivot.Z - Hunter->GetActorLocation().Z) / FWowCoordinate::SCALE);
        Row->SetNumberField(TEXT("expectedZFromHunterYards"), (ExpectedPivot.Z - Hunter->GetActorLocation().Z) / FWowCoordinate::SCALE);
        Row->SetNumberField(TEXT("hunterToPetYards"), PetDistance);
        Row->SetNumberField(TEXT("petRealmMoveFlags"), Pet->Movement.MoveFlags);
        Row->SetBoolField(TEXT("petRealmSpline"), Pet->Movement.bHasActiveSpline);
        Row->SetBoolField(TEXT("localMoverExists"), Controlled != nullptr);
        Row->SetBoolField(TEXT("localMoveInputIgnored"), Controlled && Controlled->IsMoveInputIgnored());
        Row->SetNumberField(TEXT("localMovementMode"), Movement ? int32(Movement->MovementMode.GetValue()) : -1);
        Inspections->SetObjectField(Step.GetStringField(TEXT("label")), Row);
        return bReady;
    }

#if !UE_BUILD_SHIPPING
    bool InspectSpellVisual(AWowGameplayController& C, const TSharedPtr<FJsonObject>& Step, const FString& Op, double Now)
    {
        auto& Handler = C.ConnectionManager->PacketHandler;
        bool Done = false;
        const uint32 Spell = Step->GetIntegerField(TEXT("spell"));
        const FString WhichUnit = Step->GetStringField(TEXT("unit"));
        const uint64 Guid = WhichUnit == TEXT("player") ? Handler.EntityManager.LocalPlayerGuid : C.TargetGuid;
        const auto* Unit = Handler.EntityManager.FindUnit(Guid);
        AActor* Actor = C.SpellActor(Guid);
        if (!Actor || !Unit) return false;
        double Entry = 0;
        if (Step->TryGetNumberField(TEXT("entry"), Entry) && Unit->Entry != uint32(Entry))
        {
            Failure = TEXT("Selected unit is not the expected spell depth fixture");
            Finish(C, false);
            return false;
        }
        const TArray<TSharedPtr<FJsonValue>>* ExpectedPosition = nullptr;
        if (Step->TryGetArrayField(TEXT("targetPosition"), ExpectedPosition) && ExpectedPosition->Num() == 3)
        {
            const FVector Position((*ExpectedPosition)[0]->AsNumber(), (*ExpectedPosition)[1]->AsNumber(), (*ExpectedPosition)[2]->AsNumber());
            if (FVector::DistSquared(Unit->Movement.Position, Position) > FMath::Square(2.0))
            {
                Failure = TEXT("Selected unit is away from the expected spell depth fixture");
                Finish(C, false);
                return false;
            }
        }
        const bool bAura = Unit->Auras.ContainsByPredicate([Spell](const FAuraInfo& Aura)
        {
            return Aura.bActive && Aura.SpellId == Spell;
        });
        const auto* Effect = bAura ? FWowSpellDepthProbe::Find(*Actor, Spell, Step->GetStringField(TEXT("model"))) : nullptr;
        if (!Effect)
        {
            if (Op == TEXT("sample_spell_alpha") && bInvoked)
            {
                Failure = TEXT("Spell aura or its visual disappeared during alpha sampling");
                Finish(C, false);
            }
            return false;
        }
        const FString Label = Step->GetStringField(TEXT("label"));
        if (Op == TEXT("inspect_spell_depth"))
        {
            const auto Report = FWowSpellDepthProbe::Capture(C, *Effect);
            if (!Report)
            {
                Failure = TEXT("Could not read the spell depth render targets");
                Finish(C, false);
                return false;
            }
            Report->SetBoolField(TEXT("serverAuraActive"), bAura);
            Inspections->SetObjectField(Label, Report);
            const bool bDepth = Report->GetNumberField(TEXT("visibleInFrontPixels")) >= Step->GetNumberField(TEXT("minVisibleDepthPixels"));
            if (!bDepth || Effect->GetGeometryCount() != Step->GetIntegerField(TEXT("geometryPasses")))
            {
                Failure = TEXT("The spell effect did not write the expected scene depth in front of the world");
                Finish(C, false);
                return false;
            }
            Done = true;
        }
        else
        {
            if (!bInvoked)
            {
                SpellAlphaSamples = FWowSpellAlphaSamples{};
                bInvoked = true;
            }
            if (!SpellAlphaSamples.Add(*Effect, Now))
            {
                Failure = TEXT("Spell effect was replaced during alpha sampling");
                Finish(C, false);
                return false;
            }
            if (Now - SpellAlphaSamples.GetFirstSampleTime() >= Step->GetNumberField(TEXT("sampleSeconds")))
            {
                const auto Report = SpellAlphaSamples.Report(Now);
                Report->SetBoolField(TEXT("serverAuraActive"), bAura);
                Report->SetNumberField(TEXT("geometryPasses"), Effect->GetGeometryCount());
                Inspections->SetObjectField(Label, Report);
                if (SpellAlphaSamples.GetSampleCount() < 3
                    || SpellAlphaSamples.GetAdditiveSections() != Step->GetIntegerField(TEXT("additiveSections"))
                    || SpellAlphaSamples.GetMaxAlpha() < Step->GetIntegerField(TEXT("minPeakAlpha"))
                    || SpellAlphaSamples.GetMaxAlphaSpan() < Step->GetIntegerField(TEXT("minAlphaSpan")))
                {
                    Failure = TEXT("The spell lost its additive geometry or temporal vertex alpha");
                    Finish(C, false);
                    return false;
                }
                Done = true;
            }
        }
        return Done;
    }
#endif

    bool FrameCameraTarget(AWowGameplayController& C, const TSharedPtr<FJsonObject>& Step)
    {
        auto& Handler = C.ConnectionManager->PacketHandler;
        bool Done = false;
        auto* Pawn = Cast<AWowPlayerCharacter>(C.GetPawn());
        double Entry = 0;
        uint64 Guid = C.TargetGuid;
        if (Pawn && Step->TryGetNumberField(TEXT("gameObjectEntry"), Entry))
        {
            Guid = 0;
            double Closest = DBL_MAX;
            for (const auto& Pair : C.SpawnedEntityActors)
            {
                const auto* Object = Handler.EntityManager.FindGameObject(Pair.Key);
                if (!Object || Object->Entry != uint32(Entry) || !IsValid(Pair.Value)) continue;
                const double Distance = FVector::DistSquared(Pawn->GetActorLocation(), Pair.Value->GetActorLocation());
                if (Distance >= Closest) continue;
                Guid = Pair.Key;
                Closest = Distance;
            }
        }
        const auto* Actor = C.SpawnedEntityActors.Find(Guid);
        if (Entry && !Actor) return false;
        if(!Pawn || !Pawn->CameraBoom || !Actor || !IsValid(*Actor)) {Failure=TEXT("Camera framing requires a rendered target and player"); Finish(C,false); return false;}
        const auto Direction=(*Actor)->GetActorLocation()-Pawn->GetActorLocation();
        if (Entry)
        {
            const FVector Feet = Pawn->GetActorLocation() - FVector(0, 0, Pawn->GetCapsuleComponent()->GetScaledCapsuleHalfHeight());
            const double Yards = FVector::Dist(Feet, (*Actor)->GetActorLocation()) / FWowCoordinate::SCALE;
            double MinYards = 0, MaxYards = DBL_MAX;
            Step->TryGetNumberField(TEXT("minYards"), MinYards);
            Step->TryGetNumberField(TEXT("maxYards"), MaxYards);
            if (Yards < MinYards || Yards > MaxYards)
            {
                Failure = FString::Printf(TEXT("Camera target is %.2f yd from player, outside %.2f–%.2f yd"), Yards, MinYards, MaxYards);
                Finish(C, false);
                return false;
            }
            FString Label;
            if (Step->TryGetStringField(TEXT("label"), Label)) Inspections->SetNumberField(Label, Yards);
            const FVector Origin = FWowCoordinate::UEToWow((*Actor)->GetActorLocation());
            UE_LOG(LogTemp, Log, TEXT("GameplayProbe: frame_camera_target entry=%u guid=%llu yards=%.3f origin=(%.3f,%.3f,%.3f)"),
                uint32(Entry), Guid, Yards, Origin.X, Origin.Y, Origin.Z);
        }
        double Distance=1000; Step->TryGetNumberField(TEXT("distance"),Distance);
        Distance = FMath::Clamp(Distance,200.,2000.);
        bool SideView=false; Step->TryGetBoolField(TEXT("sideView"),SideView);
        if (SideView) Done = FrameFromSide(C, *Actor->Get(), Distance);
        else
        {
            if (SideCamera.IsValid() && C.GetViewTarget() == SideCamera.Get()) C.SetViewTarget(Pawn);
            C.SetControlRotation(FRotator(-15,Direction.Rotation().Yaw,0)); Pawn->CameraBoom->TargetArmLength=Distance; Done=true;
        }
        return Done;
    }

#if !UE_BUILD_SHIPPING
    bool InspectWorldCinematic(AWowGameplayController& C, const FJsonObject& Step)
    {
        bool Done = false;
        // Read the previous rendered camera cache before advancing the track this tick.
        if (!C.PlayerCameraManager || !C.GetPawn() || !C.UIManager) return false;
        const auto* Scene = C.WorldCinematic.Get();
        const auto* Audio = Cast<AWowAudioManager>(UGameplayStatics::GetActorOfClass(&C, AWowAudioManager::StaticClass()));
        const auto* Manager = Cast<AWowWorldManager>(UGameplayStatics::GetActorOfClass(&C, AWowWorldManager::StaticClass()));
        if (!Manager || !Audio) return false;
        const auto& View = C.PlayerCameraManager->GetCameraCacheView();
        auto Row = MakeShared<FJsonObject>();
        const auto Bytes = Audio->GetCinematicGeneratedBytes();
        if (Step.GetBoolField(TEXT("active")))
        {
            if (!Scene || !Scene->StartTime || !C.UIManager->IsWorldCinematicActive() || C.bShowMouseCursor ||
                C.GetViewTarget() != Scene->Camera.Get() || !Scene->Camera.IsValid() ||
                Scene->Elapsed < Step.GetNumberField(TEXT("seconds"))) return false;
            const auto& Track = Scene->Tracks[Scene->Segment];
            const auto* Camera = Scene->Camera.Get();
            if (!View.Location.Equals(Camera->GetActorLocation(), 1.) ||
                !View.Rotation.Equals(Camera->GetActorRotation(), .1) ||
                !FMath::IsNearlyEqual(View.FOV, Camera->GetCameraComponent()->FieldOfView, .05f) ||
                !Manager->GetStreamingFocus().Equals(View.Location, 1.)) return false;
            Row->SetNumberField(TEXT("sequence"), Scene->Sequence);
            Row->SetNumberField(TEXT("camera"), Track.Id);
            Row->SetNumberField(TEXT("segment"), Scene->Segment);
            Row->SetNumberField(TEXT("sound"), Track.SoundId);
            Row->SetNumberField(TEXT("elapsed"), Scene->Elapsed);
            Row->SetNumberField(TEXT("duration"), Track.Duration);
        }
        else if (Scene || C.ConnectionManager->PacketHandler.GetCinematicSequence() || C.UIManager->IsWorldCinematicActive() ||
            !C.bShowMouseCursor || Bytes || C.GetViewTarget() != C.GetPawn() ||
            !Manager->GetStreamingFocus().Equals(C.GetPawn()->GetActorLocation(), 1.)) return false;
        Row->SetNumberField(TEXT("audioBytes"), double(Bytes));
        Row->SetNumberField(TEXT("fov"), View.FOV);
        Row->SetStringField(TEXT("eye"), FWowCoordinate::UEToWow(View.Location).ToString());
        Row->SetStringField(TEXT("rotation"), View.Rotation.ToString());
        Row->SetStringField(TEXT("pawn"), FWowCoordinate::UEToWow(C.GetPawn()->GetActorLocation()).ToString());
        Inspections->SetObjectField(Step.GetStringField(TEXT("label")), Row);
        Done = true;
        return Done;
    }

    bool InspectSkyLayers(AWowGameplayController& C, const FJsonObject& Step)
    {
        bool Done = false;
        const auto* Sky = Cast<AWowSkyManager>(
            UGameplayStatics::GetActorOfClass(C.GetWorld(), AWowSkyManager::StaticClass()));
        const auto* World = Cast<AWowWorldManager>(
            UGameplayStatics::GetActorOfClass(C.GetWorld(), AWowWorldManager::StaticClass()));
        const auto* Mpq = World ? World->GetMpqManager() : nullptr;
        if (!Sky || !Mpq) return false;

        const FWowSkyboxSelection Selection = Sky->InspectSkyboxSelection();
        const bool bAboveWater = Sky->GetFogState().CameraLiquidType == 0;
        const auto Projected = Selection.BuildDrawPlan(bAboveWater, [](const FWowSkyboxLayer&) { return true; });
        const auto WriteLayer = [Mpq](const FWowSkyboxLayer& Layer)
        {
            auto Row = MakeShared<FJsonObject>();
            Row->SetNumberField(TEXT("id"), Layer.Skybox.ID);
            Row->SetStringField(TEXT("model"), Layer.Skybox.ModelPath);
            Row->SetNumberField(TEXT("flags"), Layer.Skybox.Flags);
            Row->SetNumberField(TEXT("weight"), Layer.Weight);
            Row->SetBoolField(TEXT("archiveModelPresent"), Layer.HasModel() && Mpq->FileExists(Layer.Skybox.ModelPath));
            return Row;
        };
        const TArray<TSharedPtr<FJsonValue>>* Expected = nullptr;
        const TArray<TSharedPtr<FJsonValue>>* Weights = nullptr;
        FString Label;
        if (!Step.TryGetArrayField(TEXT("areaIds"), Expected) ||
            !Step.TryGetStringField(TEXT("label"), Label) || Label.IsEmpty())
        {
            Failure = TEXT("Sky layer verification requires expected areaIds and label");
            Finish(C, false);
            return false;
        }
        Done = Selection.AreaLayers.Num() == Expected->Num();
        if (Step.TryGetArrayField(TEXT("weights"), Weights) && Weights->Num() != Expected->Num())
        {
            Failure = TEXT("Sky layer verification requires a weight for each expected area ID");
            Finish(C, false);
            return false;
        }
        bool bRequireArchive = false;
        Step.TryGetBoolField(TEXT("requireArchive"), bRequireArchive);
        auto Row = MakeShared<FJsonObject>();
        Row->SetNumberField(TEXT("map"), Sky->CurrentMapId);
        Row->SetNumberField(TEXT("realmMinutes"), Sky->GetTimeOfDay());
        Row->SetBoolField(TEXT("aboveWater"), bAboveWater);
        Row->SetBoolField(TEXT("drawBaseIfDrawable"), Projected.bDrawBase);
        TArray<TSharedPtr<FJsonValue>> Area;
        for (int32 LayerIndex = 0; LayerIndex < Selection.AreaLayers.Num(); ++LayerIndex)
        {
            const FWowSkyboxLayer& Layer = Selection.AreaLayers[LayerIndex];
            const auto Info = WriteLayer(Layer);
            if (!Expected->IsValidIndex(LayerIndex) || (*Expected)[LayerIndex]->AsNumber() != Layer.Skybox.ID)
                Done = false;
            if (Weights && Weights->IsValidIndex(LayerIndex))
                Done = Done && FMath::IsNearlyEqual(double(Layer.Weight), (*Weights)[LayerIndex]->AsNumber(), .004);
            if (bRequireArchive)
                Done = Done && Info->GetBoolField(TEXT("archiveModelPresent"));
            Area.Add(MakeShared<FJsonValueObject>(Info));
        }
        Row->SetArrayField(TEXT("area"), Area);
        if (Selection.Override.IsSet())
            Row->SetObjectField(TEXT("override"), WriteLayer(*Selection.Override));

        bool bExpectedBase = false;
        if (Step.TryGetBoolField(TEXT("drawBaseIfDrawable"), bExpectedBase))
            Done = Done && Projected.bDrawBase == bExpectedBase;

        Inspections->SetObjectField(Label, Row);
        return Done;
    }
#endif

    void Tick(AWowGameplayController& C)
    {
#if !UE_BUILD_SHIPPING
        TickCrowdPeerQueries(C);
#endif
        if (SideCamera.IsValid() && C.GetViewTarget() == SideCamera.Get() && SideTarget.IsValid() && C.GetPawn())
            SideCamera->SetActorLocation(SideViewFocus(*C.GetPawn(), *SideTarget.Get()) + SideCameraOffset);
        for(const auto& TestPeer:Peers) if(TestPeer) TestPeer->Tick();
        if (bFinished)
        {
            if (SavedSlateCursor.IsSet()) RestoreSlateCursor();
            // A failed owned probe skips its normal Logout() step. Keep the original
            // failure and screenshot, then allow the realm to start a normal logout.
            if (FailureExitAt > 0 && FPlatformTime::Seconds() >= FailureExitAt &&
                !bSentFailureLogout && bVerifiedCharacter && C.ConnectionManager &&
                C.ConnectionManager->GetState() == EWowSessionState::WorldInGame)
            {
                bool LogoutOnFailure = false;
                if (Spec.IsValid() && Spec->TryGetBoolField(TEXT("qaLogoutOnFailure"), LogoutOnFailure) && LogoutOnFailure)
                {
                    bSentFailureLogout = true;
                    C.ConnectionManager->RequestLogout();
                    FailureExitAt = FPlatformTime::Seconds() + 0.5;
                    return;
                }
            }
            if(PeerExitCode>=0)
            {
                if(FPlatformTime::Seconds()<FailureExitAt) return;
                FString PeerFailure;
                for(const auto& TestPeer:Peers) if(TestPeer)
                {
                    if(!TestPeer->Complete()) return;
                    if(!TestPeer->Error().IsEmpty()) PeerFailure=TestPeer->Error();
                }
                FinalReport->SetBoolField(TEXT("peerCleanup"),PeerFailure.IsEmpty());
                if(!PeerFailure.IsEmpty()) {FinalReport->SetBoolField(TEXT("passed"),false); FinalReport->SetStringField(TEXT("failure"),PeerFailure); PeerExitCode=3;}
                FString Text; FJsonSerializer::Serialize(FinalReport.ToSharedRef(),TJsonWriterFactory<>::Create(&Text)); FFileHelper::SaveStringToFile(Text,*(Output/TEXT("probe.json")));
                FPlatformMisc::RequestExitWithStatus(false,uint8(PeerExitCode)); return;
            }
            if (FailureExitAt>0 && FPlatformTime::Seconds()>=FailureExitAt) FPlatformMisc::RequestExitWithStatus(false,3);
            return;
        }
        const double Now=FPlatformTime::Seconds();
        for(const auto& TestPeer:Peers) if(TestPeer && !TestPeer->Error().IsEmpty()) Failure=TestPeer->Error();
        if (!Failure.IsEmpty()) { Finish(C,false); return; }
        if (Now-Started>600) { Failure=TEXT("Overall timeout"); Finish(C,false); return; }
        auto* Connection=C.ConnectionManager.Get();
        if (!Connection || !C.GameUI || !C.UIManager || !C.GetPawn()) return;
        if(!bVerifiedCharacter)
        {
            if(!Connection->PacketHandler.EntityManager.GetLocalPlayer()) return;
            if (Connection->GetCharacterName()!=Spec->GetStringField(TEXT("character"))) { Failure=TEXT("Verification character mismatch"); Finish(C,false); return; }
            bVerifiedCharacter=true;
        }
        if (bJumpRequested) if (const auto* Character=Cast<ACharacter>(C.GetPawn()); Character && Character->GetCharacterMovement()->IsFalling()) bJumpObserved=true;
        if (Index>=Steps.Num()) { Finish(C,true); return; }
        const auto Step=Steps[Index]->AsObject();
        double PeerIndex=0; Step->TryGetNumberField(TEXT("peer"),PeerIndex);
        if(PeerIndex<0 || PeerIndex>=PeerSlotLimit || FMath::FloorToDouble(PeerIndex)!=PeerIndex) {Failure=TEXT("Invalid QA peer index"); Finish(C,false); return;}
        Peer=Peers[int32(PeerIndex)].Get();
        const FString Op=Step->GetStringField(TEXT("op"));
        double Timeout=60; Step->TryGetNumberField(TEXT("timeout"),Timeout);
        if (StepStarted==0) { StepStarted=Now; UE_LOG(LogTemp,Log,TEXT("GameplayProbe: step %d %s"),Index,*Op); }
        if (Now-StepStarted>Timeout) { Failure=FString::Printf(TEXT("Step %d timed out: %s"),Index,*Op); Finish(C,false); return; }
        auto& Handler=Connection->PacketHandler;
        if (const auto* Selected=Handler.EntityManager.FindUnit(C.TargetGuid); Selected && Selected->GetHealth()>0)
            LastLivingTargetGuid=C.TargetGuid;
        bool Done=false;
        bool bHandled=true;
        // These fixtures never alter a connected session or server state.
        if(Op.StartsWith(TEXT("offline_")) && (!C.bOfflineUiPreview || Connection->GetState()!=EWowSessionState::Disconnected))
        {Failure=TEXT("Offline fixture operations require the disconnected UI preview"); Finish(C,false); return;}
#if !UE_BUILD_SHIPPING
        if (Op == TEXT("observe_remote_player_pose"))
        {
            Done = ObserveRemotePlayerPose(C, *Step, Now);
            if (!Failure.IsEmpty()) { Finish(C, false); return; }
        }
        else if (Op == TEXT("qa_cold_shirt_observe") || Op == TEXT("qa_cold_action_observe"))
        {
            Done = ObserveColdBackpackItem(*Connection, Now);
        }
        else if (Op == TEXT("qa_guild_sync"))
        {
            bool bFixture = false;
            if (!Spec->TryGetBoolField(TEXT("qaIsolatedGuildWriter"), bFixture) || !bFixture ||
                !SendGuildSyncFixture(*Connection, Step->GetStringField(TEXT("action"))))
            {
                Failure = TEXT("Guild synchronization requires the matching isolated test guild and ledger");
                Finish(C, false);
                return;
            }
            Done = true;
        }
        else if (Op == TEXT("qa_guild_interrupt"))
        {
            if (!RunVaultInterruptionStep(*Connection, *Step))
            {
                Failure = TEXT("Bank interruption requires the designated isolated character and expected vault snapshot");
                Finish(C, false);
                return;
            }
            Done = true;
        }
        else if (Op == TEXT("set_wmo_render_mask") || Op == TEXT("restore_wmo_render_mask"))
        {
            bool bCullDiagnostic = false;
            if (!Spec->TryGetBoolField(TEXT("qaWmoCullDiagnostic"), bCullDiagnostic) || !bCullDiagnostic ||
                Connection->GetState() != EWowSessionState::WorldInGame)
                Failure = TEXT("WMO render mask requires an owned world diagnostic session");
            else if (Op == TEXT("set_wmo_render_mask"))
                Failure = WmoRenderMask.Apply(C, Handler.CurrentMapId, *Step);
            else
                WmoRenderMask.Restore();
            if (!Failure.IsEmpty()) { Finish(C, false); return; }
            Done = true;
        }
        else
#endif
        // Keep peer dispatch separate: a single else-if chain exhausts MSVC's block nesting limit.
        if (Op.StartsWith(TEXT("peer_")))
        {
#if !UE_BUILD_SHIPPING
            if (Op == TEXT("peer_start_all") || Op == TEXT("peer_disconnect_all") ||
                Op.StartsWith(TEXT("peer_guild_founders_")) || Op.StartsWith(TEXT("peer_arena_founders_")))
            {
                Done = HandleFounderStep(Op, *Step, C, *Connection);
                if (!Failure.IsEmpty()) { Finish(C, false); return; }
            }
            else if (Op == TEXT("peer_channel_invite"))
            {
                Done = FounderGuids.IsEmpty() && PeerIndex == 0 && RunChannelInvitePeerStep(*Step, *Connection);
            }
            else if (!FounderGuids.IsEmpty() && Op != TEXT("peer_wait_for_primary") &&
                Op != TEXT("peer_target") && Op != TEXT("peer_command"))
            {
                Failure = TEXT("This peer operation is outside the isolated charter founder fixture");
                Finish(C, false);
                return;
            }
            else
#endif
            if(Op==TEXT("peer_start") || Op==TEXT("peer_cleanup"))
            {
                if(!Peer)
                {
                    FString Fixture;
                    if(PeerIndex==0) Spec->TryGetStringField(TEXT("peerFixture"),Fixture);
                    else {const TArray<TSharedPtr<FJsonValue>>* Extra=nullptr; if(Spec->TryGetArrayField(TEXT("extraPeerFixtures"),Extra) && Extra->IsValidIndex(int32(PeerIndex)-1)) Fixture=(*Extra)[int32(PeerIndex)-1]->AsString();}
                    Peers[int32(PeerIndex)]=MakeUnique<FWowUiTestPeer>(); Peer=Peers[int32(PeerIndex)].Get();
                    if(!Peer->Start(Fixture,Handler.EntityManager.LocalPlayerGuid,Op==TEXT("peer_cleanup"))) {Failure=TEXT("Invalid coordinator-owned QA peer fixture"); Finish(C,false); return;}
                }
                if(Op==TEXT("peer_cleanup")) Peer->Stop();
                Done=Op==TEXT("peer_cleanup")?Peer->Complete():Peer->Ready();
                if(Done && Op==TEXT("peer_start"))
                {
                    Connection->SendNameQuery(int64(Peer->Guid()));
                    C.UIManager->GetLuaVM()->ExecuteString(FString::Printf(TEXT("QAUiPeerGuid=%llu; QAUiPeerName='%s'; QAUiPeerGuids=QAUiPeerGuids or {}; QAUiPeerNames=QAUiPeerNames or {}; QAUiPeerGuids[%d]=QAUiPeerGuid; QAUiPeerNames[%d]=QAUiPeerName"),Peer->Guid(),*Peer->Get()->GetCharacterName(),int32(PeerIndex)+1,int32(PeerIndex)+1));
                }
            }
            else if (Op == TEXT("peer_disconnect"))
            {
                const TArray<TSharedPtr<FJsonValue>>* RelogSteps = nullptr;
                if (!Spec->TryGetArrayField(TEXT("qaRelogSteps"), RelogSteps) || RelogSteps->IsEmpty() ||
                    !Peer || !Peer->LogoutKeepingCharacter())
                {
                    Failure = TEXT("Preserving an owned QA peer requires a relog scenario and an active peer login");
                    Finish(C, false);
                    return;
                }
                Done = Peer->Complete();
            }
            else if (Op == TEXT("peer_wait_for_primary"))
            {
                Done = Peer && Peer->Ready() && Handler.EntityManager.Find(Peer->Guid()) &&
                    Peer->Get()->PacketHandler.EntityManager.Find(Handler.EntityManager.LocalPlayerGuid);
            }
            else if (Op == TEXT("peer_wait_for_primary_run_speed"))
            {
                const auto* Observer = Peer && Peer->Ready() ? Peer->Get() : nullptr;
                const auto* ObservedPlayer = Observer ? Observer->PacketHandler.EntityManager.Find(Handler.EntityManager.LocalPlayerGuid) : nullptr;
                Done = ObservedPlayer && FMath::IsNearlyEqual(double(ObservedPlayer->Movement.RunSpeed), Step->GetNumberField(TEXT("yardsPerSecond")), 0.05);
                if (Done)
                {
                    const auto Sample = MakeShared<FJsonObject>();
                    Sample->SetNumberField(TEXT("observedRunSpeedYardsPerSecond"), ObservedPlayer->Movement.RunSpeed);
                    Inspections->SetObjectField(Step->GetStringField(TEXT("label")), Sample);
                }
            }
            else if (Op == TEXT("peer_wait_for_primary_displacement") || Op == TEXT("peer_wait_for_mover_displacement"))
            {
                const auto* Observer = Peer && Peer->Ready() ? Peer->Get() : nullptr;
                const uint64 ObservedGuid = Op == TEXT("peer_wait_for_mover_displacement") ? SavedProbeMoverGuid : Handler.EntityManager.LocalPlayerGuid;
                const auto* ObservedMover = Observer ? Observer->PacketHandler.EntityManager.Find(ObservedGuid) : nullptr;
                const auto* Pawn = C.GetPawn().Get();
                if (ObservedMover && Pawn && SavedProbePawnPosition.IsSet() && SavedProbeServerPosition.IsSet())
                {
                    const double ObservedDistance = FVector::Dist2D(ObservedMover->Movement.Position, SavedProbeServerPosition.GetValue());
                    const double LocalDistance = FVector::Dist2D(Pawn->GetActorLocation(), SavedProbePawnPosition.GetValue()) / FWowCoordinate::SCALE;
                    const double Minimum = Step->GetNumberField(TEXT("minimumYards"));
                    if (ObservedDistance >= Minimum && LocalDistance >= Minimum)
                    {
                        const auto Row = MakeShared<FJsonObject>();
                        if (Op == TEXT("peer_wait_for_mover_displacement"))
                            Row->SetStringField(TEXT("moverGuid"), FString::Printf(TEXT("%llu"), ObservedGuid));
                        Row->SetNumberField(TEXT("observerDisplacementYards"), ObservedDistance);
                        Row->SetNumberField(TEXT("localDisplacementYards"), LocalDistance);
                        Inspections->SetObjectField(Step->GetStringField(TEXT("label")), Row);
                        Done = true;
                    }
                }
            }
#if !UE_BUILD_SHIPPING
            else if (Op == TEXT("peer_crowd_check_outfit"))
            {
                const auto* Owner = Peer && Peer->Ready() ? Peer->Get()->PacketHandler.EntityManager.GetLocalPlayer() : nullptr;
                Done = Owner && Owner->Guid == uint64(Spec->GetNumberField(TEXT("qaCrowdPeerGuid"))) && IsCrowdOutfit(*Owner);
            }
            else if (Op == TEXT("peer_crowd_arm"))
            {
                if (!ArmCrowdPeerQueries(C))
                {
                    Failure = TEXT("The owned peer and all eleven outfit templates must be cold");
                    Finish(C, false);
                    return;
                }
                Done = true;
            }
            else if (Op == TEXT("peer_crowd_finish"))
            {
                Done = FinishCrowdPeerQueries(C);
            }
            else if (Op == TEXT("peer_outfit_watch_create"))
            {
                const uint64 Guid = uint64(Spec->GetNumberField(TEXT("qaOutfitPeerGuid")));
                auto& Entities = Handler.EntityManager;
                if (!Guid || Guid == Entities.LocalPlayerGuid || Entities.Find(Guid))
                {
                    Failure = TEXT("Must observe the owned peer before its create update");
                    Finish(C, false);
                    return;
                }
                Entities.OnEntityCreated.AddWeakLambda(&C, [Guid, &C, Report = Inspections](const FWowEntity& Entity)
                {
                    if (Entity.Guid != Guid || !Entity.IsPlayer() || Report->HasField(TEXT("peerCreate"))) return;
                    const auto Row = PeerOutfitFields(Entity);
                    int32 ColdBodyTemplates = 0;
                    for (const uint32 Entry : {38u, 39u, 40u})
                        if (!C.ConnectionManager->PacketHandler.ItemTemplates.Contains(Entry)) ++ColdBodyTemplates;
                    Row->SetNumberField(TEXT("coldBodyTemplates"), ColdBodyTemplates);
                    Report->SetObjectField(TEXT("peerCreate"), Row);
                });
                Done = true;
            }
            else if (Op == TEXT("peer_ground_sample"))
            {
                Done = SamplePeerFeet(C, *Step, Now);
            }
            else if (Op == TEXT("peer_outfit_sample"))
            {
                Done = SamplePeerOutfit(C, Handler.EntityManager, *Step);
                if (!Failure.IsEmpty()) { Finish(C, false); return; }
            }
            else if (Op == TEXT("peer_click_foreign_fishing_bobber"))
            {
                const FString Label = Step->GetStringField(TEXT("label"));
                if (!Peer || Label.IsEmpty())
                {
                    Failure = TEXT("Foreign fishing observation requires a started owned peer and a report label");
                    Finish(C, false);
                    return;
                }
                Done = Peer->Ready() && ClickForeignFishingBobber(C, *Peer, Label);
            }
#endif
            else if(Op==TEXT("peer_target")) {if(Peer && Peer->Ready() && Handler.EntityManager.Find(Peer->Guid())) {C.SetTarget(Peer->Guid()); Done=true;}}
#if !UE_BUILD_SHIPPING
            else if (Op == TEXT("peer_test_language_say"))
            {
                bool bLanguagePair = false;
                double Language = 0;
                const auto* Listener = Handler.EntityManager.GetLocalPlayer();
                const auto* Speaker = Peer && Peer->Ready() ? Peer->Get()->PacketHandler.EntityManager.GetLocalPlayer() : nullptr;
                if (!Spec->TryGetBoolField(TEXT("qaLanguagePair"), bLanguagePair) || !bLanguagePair ||
                    PeerIndex != 0 || !FounderGuids.IsEmpty() || !Listener || !Speaker ||
                    Listener->GetRaceId() != 1 || Speaker->GetRaceId() != 3 || Speaker->GetClassId() != 3 ||
                    (Listener->GetField(PlayerField::FLAGS) & 0x8) || (Speaker->GetField(PlayerField::FLAGS) & 0x8) ||
                    !Handler.EntityManager.FindPlayer(Speaker->Guid) ||
                    !Peer->Get()->PacketHandler.EntityManager.FindPlayer(Listener->Guid) ||
                    Peer->Get()->PacketHandler.CurrentMapId != Handler.CurrentMapId ||
                    !Step->TryGetNumberField(TEXT("language"), Language) || (Language != 6 && Language != 7))
                {
                    Failure = TEXT("Language SAY requires the owned non-GM human listener and dwarf hunter peer");
                    Finish(C, false);
                    return;
                }
                const FString Label = Language == 6 ? TEXT("dwarvishWire") : TEXT("commonWire");
                const FString Line = TEXT("Trade |cffffffff|Hitem:2589:0:0:0:0:0:0:0:10|h[Linen Cloth]|h|r 42!");
                Handler.OnChatMessage.AddWeakLambda(&C, [Guid = Speaker->Guid, Label, Line, Report = Inspections]
                    (uint8 Type, uint32 WireLanguage, uint64 Sender, const FString&, const FString& Body,
                        const FString&, uint32, uint32)
                {
                    if (Type != 1 || Sender != Guid || Report->HasField(Label)) return;
                    const auto Row = MakeShared<FJsonObject>();
                    Row->SetStringField(TEXT("senderGuid"), FString::Printf(TEXT("%llu"), Sender));
                    Row->SetNumberField(TEXT("language"), WireLanguage);
                    Row->SetBoolField(TEXT("unchangedTestLine"), Body == Line);
                    Report->SetObjectField(Label, Row);
                });
                Peer->Get()->SendChatMessage(Line, 1 /* SAY */, {}, int32(Language));
                Done = true;
            }
#endif
            else if (Op == TEXT("peer_whisper"))
            {
                if (Peer && Peer->Ready())
                {
                    FString Text, Global;
                    if (Step->TryGetStringField(TEXT("textFromGlobal"), Global))
                    {
                        Text = C.UIManager->GetLuaVM()->GetGlobalString(Global);
                        if (Text.IsEmpty()) return;
                    }
                    else Text = Step->GetStringField(TEXT("text"));
                    Peer->Get()->SendChatMessage(Text, 7 /* WHISPER */, Connection->GetCharacterName());
                    Done = true;
                }
            }
            else if(Op==TEXT("peer_trade") || Op==TEXT("peer_command"))
            {
                if(Peer) {double Slot=0,Value=0; Step->TryGetNumberField(TEXT("slot"),Slot); Step->TryGetNumberField(TEXT("value"),Value); Done=Peer->Command(Step->GetStringField(TEXT("action")),int32(Slot),uint32(Value));}
            }
            else if (Op == TEXT("peer_trade_wait_primary_idle"))
            {
                const auto& Trade = Handler.CurrentTrade;
                Done = Peer && Peer->Ready() && !Trade.TraderGuid && !Trade.bTradeOpen;
            }
            else if(Op==TEXT("peer_assert"))
            {
                if(!Peer || !Peer->Ready()) {Failure=TEXT("QA peer is not ready"); Finish(C,false); return;}
                const auto* N=Peer->Get(); const FString Field=Step->GetStringField(TEXT("field")); int64 Value=-1;
                if(Field==TEXT("money")) {if(const auto* P=N->PacketHandler.EntityManager.GetLocalPlayer()) Value=P->GetCoinage();}
                else if(Field==TEXT("trade_open")) Value=N->PacketHandler.CurrentTrade.bTradeOpen?1:0;
                else if(Field==TEXT("accepted")) Value=N->PacketHandler.CurrentTrade.bLocalAccepted?1:0;
                else if(Field==TEXT("item_count")) {Value=0; const uint32 Entry=Step->GetIntegerField(TEXT("entry")); for(const auto* Item:N->PacketHandler.EntityManager.GetInventoryItems()) if(Item->Entry==Entry) Value+=Item->GetStackCount();}
                if(Value!=int64(Step->GetNumberField(TEXT("value")))) {Failure=TEXT("QA peer assertion differs from server state"); Finish(C,false); return;} Done=true;
            }
            else if (Op == TEXT("peer_wait_quest"))
            {
                const uint32 QuestId = Step->GetIntegerField(TEXT("quest"));
                if (Peer && Peer->Ready() && QuestId)
                {
                    const auto& QuestLog = Peer->Get()->PacketHandler.QuestLog;
                    Done = QuestLog.ContainsByPredicate([QuestId](const FWowQuestLogEntry& Quest) { return Quest.QuestId == QuestId; });
                }
            }
            else { Failure=TEXT("Unknown probe operation: ")+Op; Finish(C,false); return; }
        }
        else if(Op==TEXT("lfg_boot_owned") || Op==TEXT("lfg_finish_owned"))
        {
            TSet<uint64> Owned{Handler.EntityManager.LocalPlayerGuid};
            for(const auto& Candidate:Peers) if(Candidate && Candidate->Ready()) Owned.Add(Candidate->Guid());
            const auto& G=Handler.GroupInfo; const auto* Dungeon=FDbcStore::Get().LfgUi().Dungeon(G.LfgDungeon);
            bool Valid=Owned.Num()==5 && Handler.CurrentMapId==34 && G.IsLfgGroup() && Dungeon && Dungeon->Id==12 && G.MemberCount>=4 && G.MemberCount<=5;
            for(const auto& Member:G.Members) Valid&=Owned.Contains(Member.Guid);
            if(!Valid) {Failure=TEXT("LFG fixture action requires an owned Stockades group"); Finish(C,false); return;}
            if(Op==TEXT("lfg_boot_owned"))
            {
                if(G.MemberCount!=5 || !Peers[0] || !Peers[3] || !Peers[0]->Ready() || !Peers[3]->Ready() || Peers[0]->Get()->PacketHandler.GroupInfo.GroupGuid!=G.GroupGuid || Peers[3]->Get()->PacketHandler.GroupInfo.GroupGuid!=G.GroupGuid || Peers[3]->Guid()>MAX_uint32) {Failure=TEXT("LFG vote fixture membership changed"); Finish(C,false); return;}
                Done=Peers[0]->Command(TEXT("lfg_boot"),0,uint32(Peers[3]->Guid()));
            }
            else
            {
                const auto* Target=Handler.EntityManager.Find(C.TargetGuid); const auto* Player=Handler.EntityManager.GetLocalPlayer();
                if(!Target || !Player || !Target->IsUnit() || Target->IsPlayer() || Target->Entry!=1716 || FVector::DistSquared(Target->Movement.Position,Player->Movement.Position)>900) {Failure=TEXT("LFG completion target is not the owned instance boss"); Finish(C,false); return;}
                // Deal damage through the normal reward path: .die can leave the
                // creature's required player damage unmet and skip encounter credit.
                Connection->SendChatMessage(TEXT(".damage 100000")); Done=true;
            }
        }
        else if (Op == TEXT("arena_leave_owned") || Op == TEXT("arena_finish_owned") || Op == TEXT("arena_damage_owned"))
        {
            const auto ActiveMatch = [](const FWowPacketHandler& Packets) -> const FWowPvpState::FQueue*
            {
                for (const auto& Queue : Packets.Pvp.Queues) if (Queue.Status == 3 && Queue.Arena == 2) return &Queue;
                return nullptr;
            };
            const auto* CurrentMatch = ActiveMatch(Handler);
            if (CurrentMatch)
            {
                TSet<uint64> Participants{Handler.EntityManager.LocalPlayerGuid};
                TArray<FWowUiTestPeer*> Allies, Opponents;
                for (const auto& FixturePeer : Peers)
                {
                    if (!FixturePeer || !FixturePeer->Ready()) continue;
                    const auto& PeerPackets = FixturePeer->Get()->PacketHandler;
                    const auto* PeerMatch = ActiveMatch(PeerPackets);
                    // Arenas deliberately advertise client instance ID zero.
                    // Reciprocal live player objects prove the same arena instance.
                    if (!PeerMatch || PeerPackets.CurrentMapId != Handler.CurrentMapId ||
                        !Handler.EntityManager.Find(FixturePeer->Guid()) ||
                        !PeerPackets.EntityManager.Find(Handler.EntityManager.LocalPlayerGuid)) continue;
                    Participants.Add(FixturePeer->Guid());
                    (PeerMatch->Team == CurrentMatch->Team ? Allies : Opponents).Add(FixturePeer.Get());
                }
                if (Participants.Num() == 4 && Allies.Num() == 1 && Opponents.Num() == 2)
                {
                    if (Op == TEXT("arena_leave_owned"))
                    {
                        const bool OpponentAsked = Opponents[0]->Command(TEXT("arena_leave"), 0, 0);
                        const bool AllyAsked = Allies[0]->Command(TEXT("arena_leave"), 0, 0);
                        Done = OpponentAsked && AllyAsked;
                    }
                    else if (Op == TEXT("arena_damage_owned"))
                    {
                        if (!Opponents.ContainsByPredicate([&](const auto* Opponent)
                            { return Opponent->Guid() == C.TargetGuid && Opponent->Guid() == uint64(Connection->GetTargetGuid()); }))
                        {
                            Failure = TEXT("Damage target is not an owned arena opponent");
                            Finish(C, false);
                            return;
                        }
                        Connection->SendChatMessage(TEXT(".damage 20"));
                        Done = true;
                    }
                    else
                    {
                        for (const auto* Opponent : Opponents)
                        {
                            C.SetTarget(Opponent->Guid());
                            if (uint64(Connection->GetTargetGuid()) != Opponent->Guid())
                            {
                                Failure = TEXT("Could not select the owned arena opponent");
                                Finish(C, false);
                                return;
                            }
                            Connection->SendChatMessage(TEXT(".die"));
                        }
                        Done = true;
                    }
                }
            }
        }
#if !UE_BUILD_SHIPPING
        else if (Op == TEXT("interrupt_own_world") || Op == TEXT("wait_disconnect_notice") ||
                 Op == TEXT("reenter_own_world") || Op == TEXT("check_reentry"))
        {
            auto* Login = Cast<AWowLoginController>(UGameplayStatics::GetActorOfClass(&C, AWowLoginController::StaticClass()));
            if (!Login || Login->ConnectionManager != Connection || !Login->AutoLoginOptions.bEnabled ||
                !(Login->AutoLoginOptions.CharacterName.StartsWith(TEXT("Uiq")) ||
                  (bVaultRecovery && Login->AutoLoginOptions.CharacterName == TEXT("Banktester"))) ||
                Login->AutoLoginOptions.CharacterName != Spec->GetStringField(TEXT("character")))
            {
                Failure = TEXT("Recovery requires a disposable autologin character");
                Finish(C, false); return;
            }
            if (Op == TEXT("interrupt_own_world"))
            {
                if (!Login->bWorldEntryComplete || RecoveryProcessId || !Connection->InterruptLocalWorldForProbe())
                {
                    Failure = TEXT("Cannot interrupt the owned loopback world socket");
                    Finish(C, false); return;
                }
                RecoveryProcessId = FPlatformProcess::GetCurrentProcessId();
                bInterruptedOwnWorld = true;
                Done = true;
            }
            else if (Op == TEXT("check_reentry"))
            {
                Done = RecoveryProcessId == FPlatformProcess::GetCurrentProcessId() && !bInterruptedOwnWorld &&
                    Login->bWorldEntryComplete && !Login->LoginWidget && !Login->LoginScene &&
                    Connection->GetState()==EWowSessionState::WorldInGame && Connection->GetCharacterName()==Login->AutoLoginOptions.CharacterName &&
                    !C.GetPawn()->IsHidden() && C.GetPawn()->GetActorEnableCollision() && Handler.EntityManager.GetLocalPlayer();
                if (Done) Inspections->SetNumberField(TEXT("reentryPid"), RecoveryProcessId);
            }
            else if (bInterruptedOwnWorld && Connection->GetState()==EWowSessionState::Disconnected &&
                     Login->LoginWidget && Login->LoginWidget->HasDisconnectNotice() && !Login->bWorldEntryComplete &&
                     C.GetPawn()->IsHidden() && !C.GetPawn()->GetActorEnableCollision() &&
                     !Handler.EntityManager.GetLocalPlayer() && C.SpawnedEntityActors.IsEmpty())
            {
                if (Op == TEXT("wait_disconnect_notice"))
                {
                    if (bVaultRecovery && (Handler.GuildBankOpen || Handler.GuildBankGuid || Handler.GuildBankMoney ||
                        !Handler.GuildBankTabNames.IsEmpty() || !Handler.GuildBankItems[0].IsEmpty() || !Handler.GuildBankItems[1].IsEmpty() ||
                        !Handler.GuildBankTransactions[0].IsEmpty() || Connection->HasCursorPayload()))
                    {
                        Failure = TEXT("A disconnected vault session retained inventory or bank state");
                        Finish(C, false);
                        return;
                    }
                    Inspections->SetNumberField(TEXT("interruptedPid"), RecoveryProcessId);
                    Done = true;
                }
                else if (Login->LoginWidget->PressStockControl(TEXT("DisconnectOkay")) && !Login->LoginWidget->HasDisconnectNotice())
                {
                    // Retry through the login form only for this owned probe. Real players
                    // remain at the login screen until they choose to sign in again.
                    bInterruptedOwnWorld = false;
                    Login->bAutoLoginActive = true;
                    Login->AutoLoginStartedAt = Now;
                    Login->ShowLoginScreen();
                    Done = true;
                }
            }
        }
#endif
        else if (Op==TEXT("wait")) Done=Now-StepStarted>=Step->GetNumberField(TEXT("seconds"));
        else if(Op==TEXT("collect_garbage")) {CollectGarbage(RF_NoFlags); Done=true;}
        else if(Op==TEXT("move_pointer"))
        {
            int32 Width=0,Height=0; C.GetViewportSize(Width,Height);
            const FVector2D Point(FMath::Clamp(Step->GetNumberField(TEXT("x")),0.,1.)*Width,FMath::Clamp(Step->GetNumberField(TEXT("y")),0.,1.)*Height);
            C.GameplayProbePointer=Point; C.UIManager->GetFrameManager()->UpdateMouseHover(Point.X,Point.Y); Done=true;
        }
        else if(Op==TEXT("mouse_axis"))
        {
            if(!bInvoked)
            {
                BeforeMouseAxis=C.GetControlRotation(); bInvoked=true;
                TGuardValue<bool> Synthetic(C.bProbeSyntheticKeyboard,true);
                C.InputKey(FInputKeyEventArgs::CreateSimulated(EKeys::MouseX,IE_Axis,Step->GetNumberField(TEXT("dx")),1));
                C.InputKey(FInputKeyEventArgs::CreateSimulated(EKeys::MouseY,IE_Axis,Step->GetNumberField(TEXT("dy")),1));
            }
            else if(!C.GetControlRotation().Equals(BeforeMouseAxis,.01f))
            {
                const auto Row=MakeShared<FJsonObject>();
                Row->SetNumberField(TEXT("yawBefore"),BeforeMouseAxis.Yaw); Row->SetNumberField(TEXT("yawAfter"),C.GetControlRotation().Yaw);
                Row->SetNumberField(TEXT("pitchBefore"),BeforeMouseAxis.Pitch); Row->SetNumberField(TEXT("pitchAfter"),C.GetControlRotation().Pitch);
                const float PitchDelta=FMath::FindDeltaAngleDegrees(BeforeMouseAxis.Pitch,C.GetControlRotation().Pitch);
                double PitchSign=0; Step->TryGetNumberField(TEXT("expectedPitchSign"),PitchSign);
                if(PitchSign!=0 && PitchDelta*PitchSign<=.01f)
                {Failure=TEXT("Native vertical mouse input rotated the camera in the wrong direction"); Finish(C,false); return;}
                Row->SetNumberField(TEXT("pitchDelta"),PitchDelta);
                Inspections->SetObjectField(FString::Printf(TEXT("mouseAxis:%d"),Index),Row);
                Inspections->SetObjectField(TEXT("mouseAxis"),Row); Done=true;
            }
        }
        else if(Op==TEXT("mouse_wheel"))
        {
            auto* Player=Cast<AWowPlayerCharacter>(C.GetPawn());
            const float Delta=Step->GetNumberField(TEXT("delta"));
            if(!Player || !Player->CameraBoom || (Delta!=1 && Delta!=-1))
            {Failure=TEXT("Mouse wheel probe requires a player camera and one signed wheel tick"); Finish(C,false); return;}
            if(!bInvoked)
            {
                BeforeWheelDistance=Player->CameraBoom->TargetArmLength; bInvoked=true;
                TGuardValue<bool> Synthetic(C.bProbeSyntheticKeyboard,true);
                bool NativeSlate = false;
                Step->TryGetBoolField(TEXT("nativeSlate"), NativeSlate);
                if (NativeSlate)
                {
                    auto* Client = C.GetWorld()->GetGameViewport();
                    const auto Viewport = Client ? Client->GetGameViewportWidget() : nullptr;
                    if (!Viewport || !C.GameplayProbePointer.IsSet())
                    {
                        Failure = TEXT("Slate mouse wheel requires a viewport and a probe pointer position");
                        Finish(C, false);
                        return;
                    }
                    int32 Width = 0, Height = 0;
                    C.GetViewportSize(Width, Height);
                    if (Width < 1 || Height < 1)
                    {
                        Failure = TEXT("Slate mouse wheel requires a visible viewport");
                        Finish(C, false);
                        return;
                    }
                    auto& Slate = FSlateApplication::Get();
                    const auto& Geometry = Viewport->GetCachedGeometry();
                    const FVector2D Relative = C.GameplayProbePointer.GetValue() / FVector2D(Width, Height);
                    const FVector2D Screen = Geometry.LocalToAbsolute(Relative * Geometry.GetLocalSize());
                    const auto User = Slate.GetCursorUser()->GetUserIndex();
                    const TSet<FKey> Buttons;
                    const FPointerEvent Wheel(User, FSlateApplication::CursorPointerIndex, Screen, Screen,
                        Buttons, EKeys::Invalid, Delta, FModifierKeysState());
                    TGuardValue<bool> AllowPointer(InputGuard->SyntheticPointer, true);
                    if (!Slate.ProcessMouseWheelOrGestureEvent(Wheel, nullptr))
                    {
                        Failure = TEXT("Native Slate did not handle the mouse wheel");
                        Finish(C, false);
                        return;
                    }
                }
                else
                {
                    const FKey Key=Delta>0?EKeys::MouseScrollUp:EKeys::MouseScrollDown;
                    C.InputKey(FInputKeyEventArgs::CreateSimulated(Key,IE_Pressed,1.f));
                    C.InputKey(FInputKeyEventArgs::CreateSimulated(EKeys::MouseWheelAxis,IE_Axis,Delta,1));
                    C.InputKey(FInputKeyEventArgs::CreateSimulated(Key,IE_Released,0.f));
                }
            }
            else if(Now-StepStarted>.15)
            {
                const float After=Player->CameraBoom->TargetArmLength;
                bool ExpectedZoom=false;
                if(Step->TryGetBoolField(TEXT("expectedZoom"),ExpectedZoom))
                {
                    const bool Zoomed=!FMath::IsNearlyEqual(BeforeWheelDistance,After,.01f);
                    if(Zoomed!=ExpectedZoom || (Zoomed && (BeforeWheelDistance-After)*Delta<=0))
                    {Failure=TEXT("Native mouse wheel camera zoom did not match UI ownership"); Finish(C,false); return;}
                }
                const auto Row=MakeShared<FJsonObject>();
                Row->SetNumberField(TEXT("distanceBefore"),BeforeWheelDistance); Row->SetNumberField(TEXT("distanceAfter"),After);
                Inspections->SetObjectField(FString::Printf(TEXT("mouseWheel:%d"),Index),Row); Done=true;
            }
        }
#if !UE_BUILD_SHIPPING
        else if (Op == TEXT("vehicle_vitals_fixture"))
        {
            const auto* Player = Handler.EntityManager.GetLocalPlayer();
            const auto* Base = Handler.GetRiddenVehicle(Player);
            const auto* Vehicle = Base ? Handler.EntityManager.FindUnit(Base->Guid) : nullptr;
            if (!Player || !Vehicle || Vehicle->Entry != 35415 || Player->GetField64(UnitField::CHARM) != Vehicle->Guid ||
                !Connection->GetCharacterName().StartsWith(TEXT("Uiq")) || Connection->GetCharacterName() != Spec->GetStringField(TEXT("character")))
            { Failure = TEXT("Vehicle tooltip replay requires the driver's disposable Demolisher"); Finish(C, false); return; }
            const FString Phase = Step->GetStringField(TEXT("phase"));
            const uint8 PowerType = Vehicle->GetPowerTypeId();
            const bool Open = Phase == TEXT("open"), Restore = Phase == TEXT("restore");
            if (PowerType >= 7 || (Open ? VehicleVitalsGuid != 0 :
                VehicleVitalsGuid != Vehicle->Guid || VehicleVitalsPowerType != PowerType))
            { Failure = TEXT("Unexpected vehicle tooltip replay identity or power type"); Finish(C, false); return; }

            uint8 GuidMask = 0;
            for (int32 Byte = 0; Byte < 8; ++Byte)
                if (uint8(Vehicle->Guid >> (Byte * 8))) GuidMask |= 1u << Byte;
            TArray<uint8> PackedGuid{GuidMask};
            for (int32 Byte = 0; Byte < 8; ++Byte)
                if (GuidMask & (1u << Byte)) PackedGuid.Add(uint8(Vehicle->Guid >> (Byte * 8)));
            TArray<uint8> Packet;
            const auto Append = [&Packet](uint32 Value) { Packet.Append(reinterpret_cast<const uint8*>(&Value), sizeof(Value)); };
            const uint32 DisplayScale = (PowerType == 1 || PowerType == 6) ? 10 : 1;
            const uint16 Fields[] = {UnitField::HEALTH, uint16(UnitField::POWER1 + PowerType),
                UnitField::MAXHEALTH, uint16(UnitField::MAXPOWER1 + PowerType)};

            if (Phase == TEXT("power"))
            {
                Packet.Append(PackedGuid);
                Packet.Add(PowerType);
                Append(30 * DisplayScale);
                Handler.HandlePacket(WowOpcode::SMSG_POWER_UPDATE, Packet);
            }
            else if (Open || Restore || Phase == TEXT("health"))
            {
                uint32 Values[] = {75, 75 * DisplayScale, 100, 100 * DisplayScale};
                if (Open)
                {
                    VehicleVitalsGuid = Vehicle->Guid;
                    VehicleVitalsPowerType = PowerType;
                    for (int32 I = 0; I < UE_ARRAY_COUNT(Fields); ++I) SavedVehicleVitals[I] = Vehicle->GetField(Fields[I]);
                }
                else if (Restore)
                {
                    for (int32 I = 0; I < UE_ARRAY_COUNT(Fields); ++I) Values[I] = SavedVehicleVitals[I];
                    VehicleVitalsGuid = 0;
                }
                else Values[0] = 40;

                const int32 Count = (Open || Restore) ? UE_ARRAY_COUNT(Fields) : 1;
                const int32 MaskWords = Fields[Count - 1] / 32 + 1;
                TArray<uint32> Mask;
                Mask.AddZeroed(MaskWords);
                for (int32 I = 0; I < Count; ++I) Mask[Fields[I] / 32] |= 1u << (Fields[I] % 32);
                Append(1); // One UPDATETYPE_VALUES block.
                Packet.Add(0);
                Packet.Append(PackedGuid);
                Packet.Add(uint8(MaskWords));
                for (uint32 Word : Mask) Append(Word);
                for (int32 I = 0; I < Count; ++I) Append(Values[I]);
                Handler.HandlePacket(WowOpcode::SMSG_UPDATE_OBJECT, Packet);
            }
            else { Failure = TEXT("Unknown vehicle tooltip replay phase"); Finish(C, false); return; }
            Done = true;
        }
#endif
#if !UE_BUILD_SHIPPING
        else if (Op == TEXT("offline_achievement_criteria"))
        {
            double Count = 0;
            if (Handler.EntityManager.LocalPlayerGuid != 1 || !Step->TryGetNumberField(TEXT("count"), Count)
                || !FMath::IsFinite(Count) || Count < 0 || Count > 50 || FMath::FloorToDouble(Count) != Count)
            { Failure=TEXT("Offline achievement replay expects the local fixture and 0–50 completed quests"); Finish(C,false); return; }

            // The stock achievement panel requires an earned achievement. Seed the
            // fresh offline fixture just as a world login supplies prior completions.
            const auto& Own = Handler.Achievements.Own;
            if (!Own.Ready && Own.Completed.IsEmpty() && Own.Progress.IsEmpty())
            {
                const TArray<uint8> Snapshot{
                    6, 0, 0, 0, 0, 0, 0, 0, // Level 10, packed 2000-01-01 date.
                    255, 255, 255, 255,       // End of completed achievements.
                    255, 255, 255, 255};     // End of criteria progress.
                Handler.HandlePacket(0x047D, Snapshot);
                if (!Own.Ready || !Own.Completed.Contains(6))
                { Failure=TEXT("The offline achievement list did not load the Level 10 completion"); Finish(C,false); return; }
            }

            // Realm-shaped SMSG_CRITERIA_UPDATE for 50 Quests Completed, criterion 230.
            TArray<uint8> Payload{230,0,0,0};
            Payload.Add(Count == 0 ? 0 : 1);
            if (Count > 0) Payload.Add(static_cast<uint8>(Count));
            Payload.Add(1); Payload.Add(1); // Packed local player GUID.
            Payload.AddZeroed(16); // Flags, packed 2000-01-01 date, elapsed, creation elapsed.
            const uint32 Revision=Handler.Achievements.Revision;
            Handler.HandlePacket(0x046A, Payload);
            const auto* Progress=Handler.Achievements.Own.Progress.Find(230);
            if (!Progress || Progress->Counter != static_cast<uint64>(Count) || Handler.Achievements.Revision == Revision)
            { Failure=TEXT("The criteria decoder did not advance the offline achievement"); Finish(C,false); return; }
            Done=true;
        }
        else if (Op == TEXT("offline_player_logging") || Op == TEXT("offline_combat_log_formats"))
        {
            Failure = Op == TEXT("offline_player_logging")
                ? RunOfflineLoggingStep(C, Handler, *Step) : RunOfflineCombatFileStep(Handler);
            if (!Failure.IsEmpty()) { Finish(C, false); return; }
            Done = true;
        }
        else if (Op == TEXT("offline_player_rest"))
        {
            const auto* Player = Handler.EntityManager.GetLocalPlayer();
            constexpr uint32 FlagMask = WowPlayerFlags::AFK | WowPlayerFlags::DND | WowPlayerFlags::RESTING | WowPlayerFlags::NO_XP_GAIN;
            int32 Flags = 0;
            int32 CurrentXp = 90;
            if (!Player || Player->Guid != 1 || !Step->TryGetNumberField(TEXT("flags"), Flags) ||
                (Step->HasField(TEXT("xp")) && (!Step->TryGetNumberField(TEXT("xp"), CurrentXp) || CurrentXp < 0 || CurrentXp >= 400)) ||
                Flags < 0 || (uint32(Flags) & ~FlagMask))
            { Failure = TEXT("Rest fixture requires the offline player, 0 to 399 XP and only rest, XP, AFK or DND flags"); Finish(C, false); return; }

            const uint16 Fields[] = {PlayerField::FLAGS, PlayerField::BYTES_2, PlayerField::XP,
                PlayerField::NEXT_LEVEL_XP, PlayerField::REST_STATE_EXPERIENCE};
            const uint32 Values[] = {(Player->GetPlayerFlags() & ~FlagMask) | uint32(Flags),
                (Player->GetPlayerBytes2() & 0x00FFFFFFu) | (1u << 24), uint32(CurrentXp), 400, 45};
            TArray<uint32> Mask;
            Mask.AddZeroed(PlayerField::REST_STATE_EXPERIENCE / 32 + 1);
            for (const uint16 Field : Fields) Mask[Field / 32] |= 1u << (Field % 32);
            TArray<uint8> Payload;
            const auto Write = [&Payload](uint32 Value) { Payload.Append(reinterpret_cast<const uint8*>(&Value), sizeof(Value)); };
            Write(1); // One UPDATETYPE_VALUES block for packed local player GUID 1.
            Payload.Append({0, 1, 1, uint8(Mask.Num())});
            for (const uint32 Word : Mask) Write(Word);
            for (const uint32 Value : Values) Write(Value);
            Handler.HandlePacket(WowOpcode::SMSG_UPDATE_OBJECT, Payload);
            if (Player->GetPlayerFlags() != Values[0] || Player->GetField(PlayerField::REST_STATE_EXPERIENCE) != Values[4])
            { Failure = TEXT("Rest fixture fields were not applied"); Finish(C, false); return; }
            Done = true;
        }
        else if (Op == TEXT("offline_calendar"))
        {
            Failure = RunOfflineCalendarStep(Handler, *Step);
            if (!Failure.IsEmpty()) { Finish(C, false); return; }
            Done = true;
        }
        else if (Op == TEXT("offline_pet_power_fixture"))
        {
            Failure = RunOfflinePetPowerStep(Handler, Step->GetStringField(TEXT("phase")));
            if (!Failure.IsEmpty()) { Finish(C, false); return; }
            Done = true;
        }
#endif
        else if (Op == TEXT("offline_pet_tooltip_fixture"))
        {
            auto* Player = Handler.EntityManager.GetLocalPlayer();
            if (!Player) return;
            const FString Phase = Step->GetStringField(TEXT("phase"));
            const bool Clear = Phase == TEXT("clear");
            const bool Cooldown = Phase == TEXT("cooldown");
            const bool Combat = Phase == TEXT("combat");
            const bool Idle = Phase == TEXT("idle");
            const bool RemoveUnit = Phase == TEXT("remove");
            const bool ClearBar = Phase == TEXT("bar_clear");
            const bool Destroy = Phase == TEXT("destroy");
            constexpr uint64 PetGuid = 0xF1400123456789ABULL;
            constexpr uint32 Firebolt = 3110;
            constexpr uint32 ImpDisplay = 4449;
            constexpr uint32 InCombat = 0x00080000u; // UNIT_FLAG_IN_COMBAT in build 12340
            if (Combat || Idle || RemoveUnit || ClearBar || Destroy)
            {
                auto* Pet = Handler.EntityManager.FindUnit(PetGuid);
                if (!Pet || Player->GetField64(UnitField::SUMMON) != PetGuid)
                { Failure = TEXT("Pet unit transition requires the open pet fixture"); Finish(C, false); return; }
                if (ClearBar)
                {
                    Handler.HandlePacket(WowOpcode::SMSG_PET_SPELLS, {0,0,0,0,0,0,0,0});
                }
                else if (Destroy)
                {
                    if (Handler.PetActionBar.HasActionBar())
                    { Failure = TEXT("Pet destroy phase requires the preceding bar clear"); Finish(C, false); return; }
                    TArray<uint8> Bytes;
                    Bytes.Append(reinterpret_cast<const uint8*>(&PetGuid), sizeof(PetGuid));
                    Bytes.Add(0); // OnDeath
                    Handler.HandlePacket(WowOpcode::SMSG_DESTROY_OBJECT, Bytes);
                    if (Player->GetField64(UnitField::SUMMON) != PetGuid)
                    { Failure = TEXT("Pet destroy fixture lost its pending owner field"); Finish(C, false); return; }
                }
                // Combat and unit removal in the macro scenario are independent of a pet-bar packet.
                else if (RemoveUnit) Handler.EntityManager.Remove(PetGuid);
                else
                {
                    const uint32 Flags = Pet->GetUnitFlags();
                    Pet->SetField(UnitField::FLAGS, Combat ? Flags | InCombat : Flags & ~InCombat);
                }
            }
            else
            {
                if ((!Clear && !Cooldown && Phase != TEXT("open")) || !FDbcStore::Get().Spells().GetById(Firebolt))
                { Failure = TEXT("Invalid pet tooltip fixture or missing Firebolt"); Finish(C, false); return; }
                const uint64 Summon = Clear ? 0 : PetGuid;
                Player->SetField(UnitField::SUMMON, uint32(Summon));
                Player->SetField(UnitField::SUMMON + 1, uint32(Summon >> 32));
                TArray<uint8> Bytes;
                const auto Append = [&Bytes](auto Value) { Bytes.Append(reinterpret_cast<const uint8*>(&Value), sizeof(Value)); };
                Append(Summon);
                if (!Clear)
                {
                    auto& Pet = Handler.EntityManager.PromoteToTyped(PetGuid, WowTypeMask::OBJECT | WowTypeMask::UNIT);
                    Pet.Entry = 416;
                    Handler.CreatureNameCache.Add(Pet.Entry, TEXT("Imp"));
                    Pet.SetField(UnitField::LEVEL, 12);
                    Pet.SetField(UnitField::MAXHEALTH, 150);
                    Pet.SetField(UnitField::HEALTH, 150);
                    Pet.SetField(UnitField::MAXPOWER1, 200);
                    Pet.SetField(UnitField::POWER1, 200);
                    Pet.SetField(UnitField::FLAGS, 0);
                    Pet.SetField(UnitField::DISPLAYID, ImpDisplay);
                    // Wrath SMSG_PET_SPELLS. Use the same command, spell and reaction slots as the stock bar.
                    Bytes.Append({0,0, 0,0,0,0, 1,1, 0,0});
                    Append(0x07000002u);
                    Append(0xC1000000u | Firebolt);
                    Append(0x06000001u);
                    for (int32 Slot = 3; Slot < WOW_PET_ACTION_SLOT_COUNT; ++Slot) Append(0x01000000u);
                    Bytes.Add(1);
                    Append(0xC1000000u | Firebolt);
                    Bytes.Add(Cooldown ? 1 : 0);
                    if (Cooldown) { Append(Firebolt); Append(uint16(0)); Append(30000u); Append(0u); }
                }
                Handler.HandlePacket(WowOpcode::SMSG_PET_SPELLS, Bytes);
                if (Clear && Handler.EntityManager.FindUnit(PetGuid)) Handler.EntityManager.Remove(PetGuid);
            }
            Done = true;
        }
        else if (Op == TEXT("offline_framexml_quest_colors"))
        {
            auto* Player = Handler.EntityManager.GetLocalPlayer();
            if (!Player) return;
            if (!Handler.QuestLog.IsEmpty())
            {Failure=TEXT("Quest difficulty fixture needs an empty offline log");Finish(C,false);return;}

            Player->SetField(UnitField::LEVEL, 50);
            // Original 12340 AzerothCore quest_template IDs, levels and titles.
            auto& Low = Handler.QuestTemplates.FindOrAdd(587);
            Low.Id = 587;
            Low.Level = 41;
            Low.Title = TEXT("Up to Snuff");
            Handler.QuestLog.AddDefaulted_GetRef().QuestId = Low.Id;
            auto& Adjacent = Handler.QuestTemplates.FindOrAdd(209);
            Adjacent.Id = 209;
            Adjacent.Level = 42;
            Adjacent.Title = TEXT("Skullsplitter Tusks");
            Handler.QuestLog.AddDefaulted_GetRef().QuestId = Adjacent.Id;
            Done = true;
        }
        else if (Op == TEXT("offline_framexml_wintergrasp"))
        {
            constexpr uint32 BattleId = 1, ZoneId = 4197;
            const FString Phase = Step->GetStringField(TEXT("phase"));
            TArray<uint8> Data;
            const auto Add = [&Data](uint32 Value) {
                Data.Append(reinterpret_cast<const uint8*>(&Value), sizeof(Value));
            };
            uint32 Opcode = 0;
            if (Phase == TEXT("queued"))
            {
                Opcode = 0x04E4; // SMSG_BATTLEFIELD_MGR_QUEUE_REQUEST_RESPONSE
                Add(BattleId);
                Add(ZoneId);
                Data.Append({1,1,1}); // Accepted, logging in, warmup
            }
            else if (Phase == TEXT("invite"))
            {
                const uint32 ServerTime = uint32(FDateTime::UtcNow().ToUnixTimestamp() + 120);
                Add(ServerTime);
                Data.Add(1);
                Add(0);
                Handler.HandlePacket(WowOpcode::SMSG_ACCOUNT_DATA_TIMES, Data);
                Data.Reset();
                Opcode = 0x04DE; // SMSG_BATTLEFIELD_MGR_ENTRY_INVITE
                Add(BattleId);
                Add(ZoneId);
                Add(ServerTime + 25);
            }
            else if (Phase == TEXT("entered"))
            {
                Opcode = 0x04E0; // SMSG_BATTLEFIELD_MGR_ENTERED
                Add(BattleId);
                Data.Append({1,1,0}); // Original flags, no AFK change
            }
            else {Failure=TEXT("Unknown Wintergrasp fixture phase");Finish(C,false);return;}
            Handler.HandlePacket(Opcode, Data);

            const auto* Queue = Handler.Pvp.WorldQueues.Find(BattleId);
            const auto ServerTime = Handler.AccountDataTimes.ServerTime;
            if (Phase == TEXT("invite") && (!Queue || !ServerTime || Queue->Expires != ServerTime + 25 ||
                Queue->Zone != ZoneId || Queue->Status != 2 || Handler.Pvp.WorldEvents.IsEmpty() ||
                Handler.Pvp.WorldEvents.Last().Kind != 0 || Handler.Pvp.WorldEvents.Last().Id != BattleId))
            {Failure=TEXT("Wintergrasp parser did not publish the server deadline");Finish(C,false);return;}

            const auto Row = MakeShared<FJsonObject>();
            Row->SetStringField(TEXT("opcode"), FString::Printf(TEXT("0x%04X"), Opcode));
            Row->SetNumberField(TEXT("serverTime"), ServerTime);
            Row->SetNumberField(TEXT("expires"), Queue ? Queue->Expires : 0);
            Row->SetNumberField(TEXT("zoneId"), Queue ? Queue->Zone : 0);
            Row->SetNumberField(TEXT("queueId"), Queue ? Queue->Id : 0);
            Row->SetNumberField(TEXT("status"), Queue ? Queue->Status : 0);
            Inspections->SetObjectField(TEXT("wintergrasp:") + Phase, Row);
            Done = true;
        }
        else if (Op == TEXT("offline_pvp_sort_fixture"))
        {
            // Fixed wire snapshots for the real FrameXML controls in the disconnected HUD.
            auto* Player = Handler.EntityManager.GetLocalPlayer();
            if (!Player) return;
            const FString Phase = Step->GetStringField(TEXT("phase"));
            const bool bRefresh = Phase.EndsWith(TEXT("_refresh"));
            struct FRow { uint64 Guid; const ANSICHAR* Name; uint8 Race; uint32 Damage; uint32 Rating; };
            const FRow Rows[] = {
                {0x7F00001901ULL, "Qazulu", 1, 100, 1300},
                {0x7F00001902ULL, "Qaalpha", 1, 300, 1300},
                {0x7F00001903ULL, "Qamike", 1, 100, 1700},
                {0x7F00001904ULL, "Qahorde", 2, 900, 0}
            };
            TArray<uint8> Data;
            const auto Add = [&Data](auto Value) { Data.Append(reinterpret_cast<const uint8*>(&Value), sizeof(Value)); };
            const auto AddText = [&Data](const ANSICHAR* Value)
            { Data.Append(reinterpret_cast<const uint8*>(Value), FCStringAnsi::Strlen(Value) + 1); };
            const auto Deliver = [&](uint16 Opcode) { Handler.HandlePacket(Opcode, Data); Data.Reset(); };
            if (Phase == TEXT("bg") || Phase == TEXT("bg_refresh"))
            {
                if (!bRefresh)
                {
                    Add(uint32(0)); // Queue slot
                    Add(uint64(0x1F90000000020000ULL)); // BG type 2, no arena bracket
                    Add(uint8(40)); Add(uint8(49)); Add(uint32(1)); Add(uint8(0)); Add(uint32(3));
                    Add(uint32(489)); Add(uint64(0)); Add(uint32(0)); Add(uint32(1000)); Add(uint8(1));
                    Deliver(0x02D4);
                    for (const FRow& Row : Rows)
                    {
                        Handler.PlayerNameCache.Add(Row.Guid, UTF8_TO_TCHAR(Row.Name));
                        Handler.PlayerIdentities.Add(Row.Guid, {Row.Race, 0, 1, FString()});
                    }
                }
                Add(uint8(0)); Add(uint8(0)); Add(uint32(UE_ARRAY_COUNT(Rows))); // Active, non-arena score
                for (int32 RowIndex = 0; RowIndex < UE_ARRAY_COUNT(Rows); ++RowIndex)
                {
                    const auto& Row = Rows[bRefresh ? UE_ARRAY_COUNT(Rows) - 1 - RowIndex : RowIndex];
                    Add(Row.Guid); Add(uint32(0)); Add(uint32(0)); Add(uint32(0)); Add(uint32(0));
                    Add(Row.Damage); Add(uint32(0)); Add(uint32(0));
                }
                Deliver(0x02E0);
                Done = Handler.Pvp.Queues[0].Status == 3 && !Handler.Pvp.ScoreArena &&
                    Handler.Pvp.Scores.Num() == UE_ARRAY_COUNT(Rows);
            }
            else if (Phase.StartsWith(TEXT("bg_late_")))
            {
                constexpr uint8 OldGuid = 201, NewGuid = 202, ColdGuid = 203;
                const auto Score = [&](uint64 Guid, uint32 Damage)
                {
                    Add(Guid); Add(uint32(0)); Add(uint32(0)); Add(uint32(0)); Add(uint32(0));
                    Add(Damage); Add(uint32(0)); Add(uint32(0));
                };
                const auto SendScores = [&](uint64 Guid, bool bEnded)
                {
                    Add(uint8(0)); Add(uint8(bEnded));
                    if (bEnded) Add(uint8(0)); // Winner 0 is a non-nil winner.
                    Add(uint32(Guid ? 2 : 0));
                    if (Guid)
                    {
                        Score(Rows[1].Guid, 333);
                        Score(Guid, 555);
                    }
                    const uint32 PriorRevision = Handler.Pvp.ScoreRevision;
                    Deliver(0x02E0);
                    return Handler.Pvp.ScoreRevision == PriorRevision + 1;
                };
                const auto SendIdentity = [&](uint8 Guid, const ANSICHAR* Name, uint8 Class)
                {
                    Add(uint8(1)); Add(Guid); Add(uint8(0)); // Packed GUID and a successful lookup.
                    AddText(Name); AddText(""); Add(uint8(1)); Add(uint8(0)); Add(Class); Add(uint8(0));
                    Deliver(0x0051);
                    const auto* Identity = Handler.PlayerIdentities.Find(Guid);
                    return Handler.PlayerNameCache.Contains(Guid) && Identity && Identity->Class == Class;
                };
                if (Phase == TEXT("bg_late_old")) Done = SendScores(OldGuid, false);
                else if (Phase == TEXT("bg_late_new")) Done = SendScores(NewGuid, true);
                else if (Phase == TEXT("bg_late_old_reply")) Done = SendIdentity(OldGuid, "Qaobsolete", 1);
                else if (Phase == TEXT("bg_late_new_name")) Done = SendIdentity(NewGuid, "Qalate", 0);
                else if (Phase == TEXT("bg_late_new_class")) Done = SendIdentity(NewGuid, "Qalate", 8);
                else if (Phase == TEXT("bg_late_empty")) Done = SendScores(0, false);
                else if (Phase == TEXT("bg_late_cold")) Done = SendScores(ColdGuid, false);
                else if (Phase == TEXT("bg_late_cold_reply")) Done = SendIdentity(ColdGuid, "Qacold", 2);
            }
            else if (Phase == TEXT("roster") || Phase == TEXT("roster_refresh"))
            {
                constexpr uint32 TeamId = 1901;
                constexpr int32 Members = 3;
                if (!bRefresh)
                {
                    Player->SetField(UnitField::LEVEL, 80);
                    Player->SetField(UnitField::END + 0x454, TeamId);
                    // The stock PvP panel hides team controls outside an active season.
                    Add(uint32(3901)); Add(uint32(8)); Deliver(0x02C3);
                    Add(uint32(3191)); Add(uint32(1)); Deliver(0x02C3);
                    Add(TeamId); AddText("QA Sort Roster"); Add(uint32(2)); Add(uint32(0xFF202040));
                    Add(uint32(1)); Add(uint32(0xFFFFFFFF)); Add(uint32(1)); Add(uint32(0xFFFFFFFF));
                    Deliver(0x034C);
                    Add(TeamId); Add(uint32(1500)); Add(uint32(6)); Add(uint32(3));
                    Add(uint32(12)); Add(uint32(6)); Add(uint32(1));
                    Deliver(0x035B);
                }
                Add(TeamId); Add(uint8(0)); Add(uint32(Members)); Add(uint32(2));
                for (int32 RowIndex = 0; RowIndex < Members; ++RowIndex)
                {
                    const FRow& Row = Rows[bRefresh ? Members - 1 - RowIndex : RowIndex];
                    Add(Row.Guid); Add(uint8(1)); AddText(Row.Name); Add(uint32(1)); Add(uint8(80));
                    Add(uint8(1)); Add(uint32(3)); Add(uint32(1)); Add(uint32(6)); Add(uint32(2)); Add(Row.Rating);
                }
                Deliver(0x034E);
                const auto* Team = Handler.Pvp.ArenaTeams.Find(TeamId);
                Done = Handler.ArenaIdentities.Contains(TeamId) && Team && Team->Members.Num() == Members;
            }
            if (!Done) { Failure = TEXT("Offline PvP sort fixture rejected its snapshot"); Finish(C, false); return; }
        }
        else if (Op == TEXT("offline_quest_tracker_item"))
        {
            auto* Player = Handler.EntityManager.GetLocalPlayer();
            if (!Player) return;
            const FString Phase = Step->GetStringField(TEXT("phase"));
            constexpr uint32 QuestId = 11865, ItemId = 35127, SpellId = 46085;
            constexpr uint64 ItemGuid = 0x4000000000008937ULL;
            if (Phase == TEXT("open"))
            {
                const auto& Dbc = FDbcStore::Get();
                const auto* Model = Dbc.ItemUi().ItemModel(ItemId);
                if (!Model || !Dbc.Spells().GetById(SpellId) || Player->GetBackpackItemGuid(0) || !Handler.QuestLog.IsEmpty())
                { Failure = TEXT("Tracker fixture requires client records, an empty log and a free backpack slot"); Finish(C, false); return; }
                auto& Quest = Handler.QuestTemplates.FindOrAdd(QuestId);
                Quest.Id = QuestId;
                Quest.Title = TEXT("Unfit for Death");
                Quest.SourceItemId = ItemId;
                Handler.QuestLog.AddDefaulted_GetRef().QuestId = QuestId;
                auto& Data = Handler.ItemTemplates.FindOrAdd(ItemId);
                Data.Id = ItemId;
                Data.Name = TEXT("Pile of Fake Furs");
                Data.Class = Model->Class;
                Data.DisplayId = Model->DisplayId;
                Data.Quality = 1;
                Data.MaxStack = 1;
                Data.UseSpellId = SpellId;
                Data.Spells[0].Id = SpellId;
                auto& Item = Handler.EntityManager.PromoteToTyped(ItemGuid, WowTypeMask::OBJECT | WowTypeMask::ITEM);
                Item.Entry = ItemId;
                Item.SetField(ItemField::OWNER, uint32(Player->Guid));
                Item.SetField(ItemField::OWNER + 1, uint32(Player->Guid >> 32));
                Item.SetField(ItemField::FLAGS, 1);
                Item.SetField(ItemField::STACK_COUNT, 1);
                Player->SetField(PlayerField::PACK_SLOT_START, uint32(ItemGuid & 0xffffffffu));
                Player->SetField(PlayerField::PACK_SLOT_START + 1, uint32(ItemGuid >> 32));
            }
            else if (Phase == TEXT("remove") && Player->GetBackpackItemGuid(0) == ItemGuid)
            {
                // Retain the cached entity to catch lookup by template instead of inventory location.
                Player->SetField(PlayerField::PACK_SLOT_START, 0);
                Player->SetField(PlayerField::PACK_SLOT_START + 1, 0);
            }
            else { Failure = TEXT("Unexpected tracker fixture phase"); Finish(C, false); return; }
            Done = true;
        }
        else if (Op == TEXT("offline_macro_item"))
        {
            auto* Player = Handler.EntityManager.GetLocalPlayer();
            if (!Player) return;
            constexpr uint32 ItemId = 6948, SpellId = 8690;
            constexpr uint64 ItemGuid = 0x4000000000006948ULL;
            const auto& Dbc = FDbcStore::Get();
            const auto* Model = Dbc.ItemUi().ItemModel(ItemId);
            const auto* Hearthstone = Dbc.Spells().GetById(SpellId);
            if (!Model || !Model->DisplayId || !Hearthstone || Player->GetBackpackItemGuid(0))
            { Failure = TEXT("The offline Hearthstone fixture needs original data and an empty first backpack slot"); Finish(C, false); return; }
            auto& Template = Handler.ItemTemplates.FindOrAdd(ItemId);
            Template.Id = ItemId;
            Template.Name = Hearthstone->SpellName;
            Template.DisplayId = Model->DisplayId;
            Template.Class = Model->Class;
            Template.Subclass = Model->Subclass;
            Template.Quality = 1;
            Template.MaxStack = 1;
            Template.UseSpellId = SpellId;
            auto& Item = Handler.EntityManager.PromoteToTyped(ItemGuid, WowTypeMask::OBJECT | WowTypeMask::ITEM);
            Item.Entry = ItemId;
            Item.SetField(ItemField::OWNER, uint32(Player->Guid));
            Item.SetField(ItemField::OWNER + 1, uint32(Player->Guid >> 32));
            Item.SetField(ItemField::STACK_COUNT, 1);
            Player->SetField(PlayerField::PACK_SLOT_START, uint32(ItemGuid & 0xffffffffu));
            Player->SetField(PlayerField::PACK_SLOT_START + 1, uint32(ItemGuid >> 32));
            // The local fixture's home is Goldshire (AreaTable 87), independent of the test map.
            Handler.HandlePacket(WowOpcode::SMSG_BINDPOINTUPDATE, {0,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,0, 87,0,0,0});
            Done = true;
        }
        else if (Op == TEXT("offline_compare_item_instances"))
        {
            auto* Player = Handler.EntityManager.GetLocalPlayer();
            if (!Player) return;
            constexpr uint32 Entry = 25; // Worn Shortsword, item_template and Item.dbc.
            constexpr uint8 Slot = PlayerField::EQUIPMENT_SLOT_MAINHAND;
            const auto* Model = FDbcStore::Get().ItemUi().ItemModel(Entry);
            if (!C.bOfflineUiPreview || !Model || Player->GetBackpackItemGuid(0) || Player->GetEquipmentItemGuid(Slot))
            {
                Failure = TEXT("Comparison fixture needs an offline client and empty equipment and backpack slots");
                Finish(C, false);
                return;
            }
            auto& Template = Handler.ItemTemplates.FindOrAdd(Entry);
            Template.Id = Entry;
            Template.Name = TEXT("Worn Shortsword");
            Template.InventoryType = 21;
            Template.Class = Model->Class;
            Template.DisplayId = Model->DisplayId;
            Template.Quality = 1;
            Template.DamageMin = 1;
            Template.DamageMax = 3;
            Template.Delay = 1900;
            const auto Put = [&](uint64 Guid, uint16 Field)
            {
                auto& Item = Handler.EntityManager.PromoteToTyped(Guid, WowTypeMask::OBJECT | WowTypeMask::ITEM);
                Item.Entry = Entry;
                Item.SetField(ItemField::OWNER, uint32(Player->Guid));
                Item.SetField(ItemField::OWNER + 1, uint32(Player->Guid >> 32));
                Item.SetField(ItemField::STACK_COUNT, 1);
                Player->SetField(Field, uint32(Guid));
                Player->SetField(Field + 1, uint32(Guid >> 32));
            };
            Put(0x4000000000009101ULL, PlayerField::INV_SLOT_HEAD + Slot * 2);
            Put(0x4000000000009102ULL, PlayerField::PACK_SLOT_START);
            Done = true;
        }
        else if (Op == TEXT("offline_item_trail_equipment"))
        {
            auto* Player = Handler.EntityManager.GetLocalPlayer();
            if (!Player) return;
            const uint32 Main = Step->GetIntegerField(TEXT("main"));
            const uint32 Off = Step->GetIntegerField(TEXT("off"));
            const auto& Items = FDbcStore::Get().ItemUi();
            if (!Items.ItemModel(Main) || !Items.ItemModel(Off))
            { Failure = TEXT("Item trail fixture requires two entries from Item.dbc"); Finish(C, false); return; }
            const bool Drawn = Step->GetBoolField(TEXT("drawn"));
            Player->SetField(PlayerField::VISIBLE_ITEM_BASE + 2 * PlayerField::EQUIPMENT_SLOT_MAINHAND, Main);
            Player->SetField(PlayerField::VISIBLE_ITEM_BASE + 2 * PlayerField::EQUIPMENT_SLOT_OFFHAND, Off);
            Player->SetField(UnitField::BYTES_2, (Player->GetField(UnitField::BYTES_2) & ~0xffu) | uint32(Drawn));
            C.UpdateWorldHandEquipment(*Player, C.GetPawn(), true);
            const auto* Equipment = C.WorldHandEquipment.Find(Player->Guid);
            if (!Equipment || !Equipment->Slots[0].Component.IsValid() || !Equipment->Slots[1].Component.IsValid()) return;
            using Attachment = FWowEquipmentManager::EAttachmentPoint;
            const bool BothDrawn = Equipment->Slots[0].Attachment == Attachment::RightHand &&
                Equipment->Slots[1].Attachment == Attachment::LeftHand;
            Done = BothDrawn == Drawn;
        }
        else if (Op == TEXT("offline_observe_item_trails"))
        {
            const auto* Equipment = C.WorldHandEquipment.Find(Handler.EntityManager.LocalPlayerGuid);
            if (!Equipment) return;
            int32 Active = 0, Visible = 0;
            for (const auto& Ref : Equipment->Trails)
            {
                auto* Trail = Ref.Get();
                if (!Trail) continue;
                ++Active;
                const auto* Section = Trail->GetProcMeshSection(0);
                if (Section && Section->bSectionVisible && Section->ProcVertexBuffer.ContainsByPredicate(
                    [](const FProcMeshVertex& Vertex) { return Vertex.Color.A > 0; })) ++Visible;
            }
            const int32 Expected = Step->GetIntegerField(TEXT("hands"));
            Done = Expected == 0 ? Active == 0 : Visible == Expected;
            if (Done && Expected > 0)
            {
                const FString Path = Output / (Step->GetStringField(TEXT("capture")) + TEXT(".png"));
                FScreenshotRequest::RequestScreenshot(Path, true, false);
            }
            if (Done)
            {
                const auto Row = MakeShared<FJsonObject>();
                Row->SetNumberField(TEXT("active"), Active);
                Row->SetNumberField(TEXT("visible"), Visible);
                Inspections->SetObjectField(Step->GetStringField(TEXT("label")), Row);
            }
        }
        else if(Op==TEXT("offline_heroic_packet"))
        {
            // Visual acknowledgement/error replay only. This never fabricates
            // successful client dispatch; native cast packets have separate tests.
            const FString Phase=Step->GetStringField(TEXT("phase"));
            int32 Counter=0; Step->TryGetNumberField(TEXT("counter"),Counter);
            if(Counter<0 || Counter>255 || !Handler.EntityManager.GetLocalPlayer())
            {Failure=TEXT("Invalid offline Heroic Strike replay identity"); Finish(C,false); return;}
            TArray<uint8> Bytes;
            const auto U32=[&](uint32 Value){Bytes.Append(reinterpret_cast<const uint8*>(&Value),4);};
            const auto Packed=[&](uint64 Guid)
            {
                uint8 Mask=0;
                for(int32 Byte=0;Byte<8;++Byte) if(uint8(Guid>>(Byte*8))) Mask|=1u<<Byte;
                Bytes.Add(Mask);
                for(int32 Byte=0;Byte<8;++Byte) if(Mask&(1u<<Byte)) Bytes.Add(uint8(Guid>>(Byte*8)));
            };
            if(Phase==TEXT("rage"))
            {
                const int32 Rage=Step->GetIntegerField(TEXT("rawRage"));
                if(Rage<0 || Rage>1000) {Failure=TEXT("Invalid offline rage value"); Finish(C,false); return;}
                U32(1); Bytes.Add(0); Packed(Handler.EntityManager.LocalPlayerGuid);
                Bytes.Add(1); U32(1u<<UnitField::POWER2); U32(uint32(Rage));
                Handler.HandlePacket(WowOpcode::SMSG_UPDATE_OBJECT,Bytes);
            }
            else if(Phase==TEXT("start") || Phase==TEXT("go"))
            {
                Packed(Handler.EntityManager.LocalPlayerGuid); Packed(Handler.EntityManager.LocalPlayerGuid);
                Bytes.Add(uint8(Counter)); U32(78); U32(0); U32(0);
                if(Phase==TEXT("go")) {Bytes.Add(0); Bytes.Add(0);}
                U32(0);
                Handler.HandlePacket(Phase==TEXT("start")?WowOpcode::SMSG_SPELL_START:WowOpcode::SMSG_SPELL_GO,Bytes);
            }
            else if(Phase==TEXT("no_power"))
            {
                Bytes.Add(uint8(Counter)); U32(78); Bytes.Add(85);
                Handler.HandlePacket(0x0130,Bytes); // SMSG_CAST_FAILED in build 12340.
            }
            else {Failure=TEXT("Unknown offline Heroic Strike packet phase"); Finish(C,false); return;}
            const auto Row=MakeShared<FJsonObject>();
            Row->SetStringField(TEXT("source"),TEXT("server-packet-replay"));
            Row->SetNumberField(TEXT("queuedSpell"),Handler.LocalQueuedMeleeSpell);
            Row->SetNumberField(TEXT("queuedCounter"),Handler.LocalQueuedMeleeCounter);
            Inspections->SetObjectField(FString::Printf(TEXT("heroicPacket:%s:%d"),*Phase,Counter),Row);
            Done=true;
        }
        else if(Op==TEXT("offline_local_spline"))
        {
            auto* Player=Cast<AWowPlayerCharacter>(C.GetPawn());
            const auto* Entity=Handler.EntityManager.GetLocalPlayer();
            if(!Player || !Entity || !Player->CameraBoom)
            {
                Failure=TEXT("Local spline replay requires a loaded offline player pawn and camera");
                Finish(C,false); return;
            }
            const FString Phase=Step->GetStringField(TEXT("phase"));
            const FVector Feet=Player->GetActorLocation()-FVector(0,0,Player->GetCapsuleComponent()->GetScaledCapsuleHalfHeight());
            const auto SendPacket=[&](const FVector& Position, bool bStop)
            {
                TArray<uint8> Bytes;
                const auto Write=[&](auto Value){Bytes.Append(reinterpret_cast<const uint8*>(&Value),sizeof(Value));};
                const auto WritePoint=[&](const FVector& Point){Write(float(Point.X)); Write(float(Point.Y)); Write(float(Point.Z));};
                uint8 Mask=0;
                for(int32 Byte=0;Byte<8;++Byte) if(uint8(Entity->Guid>>(Byte*8))) Mask|=1u<<Byte;
                Bytes.Add(Mask);
                for(int32 Byte=0;Byte<8;++Byte) if(Mask&(1u<<Byte)) Bytes.Add(uint8(Entity->Guid>>(Byte*8)));
                Bytes.Add(0);
                WritePoint(Position);
                Write(++OfflineSplineId);
                Bytes.Add(bStop ? 1 : 0);
                if(!bStop)
                {
                    Write(uint32(0)); // Linear ground path, compressed intermediate point.
                    Write(uint32(5000));
                    Write(uint32(2));
                    WritePoint(Position+FVector(10,10,0));
                    // midpoint minus elbow (5,5,0)-(10,0,0) in quarter yards.
                    Write((uint32(-20)&0x7ff)|(20u<<11));
                }
                Handler.HandlePacket(WowOpcode::SMSG_MONSTER_MOVE,Bytes);
            };
            if(Phase==TEXT("start"))
            {
                OfflineSplineStart=FWowCoordinate::UEToWow(Feet);
                // The disconnected viewer owns a grounded pawn but has no login spawn packet.
                C.bHasServerPosition=true;
                C.LastServerPosition=Feet;
                OfflineSplinePitch=C.GetControlRotation().Pitch;
                OfflineSplineZoom=Player->CameraBoom->TargetArmLength;
                OfflineSplineOrbit=FMath::FindDeltaAngleDegrees(Player->GetActorRotation().Yaw,C.GetControlRotation().Yaw);
                SendPacket(OfflineSplineStart,false);
                Done=Entity->Movement.bHasActiveSpline && Entity->Movement.SplineWaypoints.Num()==2;
            }
            else if(Phase==TEXT("stop"))
            {
                // The stop packet carries its own feet coordinate, just ahead of the most recent sample.
                OfflineSplineStop=Entity->Movement.Position+FVector(0,0.4,0);
                SendPacket(OfflineSplineStop,true);
                Done=!Entity->Movement.bHasActiveSpline;
            }
            else
            {
                const auto& Move=Entity->Movement;
                const FVector Offset=Move.Position-OfflineSplineStart;
                const bool bStraight=Phase==TEXT("straight"), bTurn=Phase==TEXT("turn");
                const bool bComplete=Phase==TEXT("complete"), bStopped=Phase==TEXT("stopped");
                const bool bMoving=bStraight || bTurn;
                if(!bMoving && !bComplete && !bStopped)
                {
                    Failure=TEXT("Unknown local spline replay phase");
                    Finish(C,false); return;
                }
                const bool bReady=(bStraight && Move.bHasActiveSpline && Offset.X>=3 && Offset.X<9.5) ||
                    (bTurn && Move.bHasActiveSpline && Offset.Y>=2) || (!bMoving && !Move.bHasActiveSpline);
                if(bReady)
                {
                    const double FeetError=FVector::Dist(Feet,FWowCoordinate::WowToUE(Move.Position));
                    const double ExpectedYaw=bStraight ? 0.0 : -90.0;
                    const double YawError=FMath::Abs(FMath::FindDeltaAngleDegrees(Player->GetActorRotation().Yaw,ExpectedYaw));
                    const double PitchError=FMath::Abs(FMath::FindDeltaAngleDegrees(C.GetControlRotation().Pitch,OfflineSplinePitch));
                    const double ZoomError=FMath::Abs(Player->CameraBoom->TargetArmLength-OfflineSplineZoom);
                    const double Orbit=FMath::FindDeltaAngleDegrees(Player->GetActorRotation().Yaw,C.GetControlRotation().Yaw);
                    const double OrbitError=FMath::Abs(FMath::FindDeltaAngleDegrees(Orbit,OfflineSplineOrbit));
                    const double SentError=FVector::Dist(C.LastSentPosition,Player->GetActorLocation());
                    const auto Row=MakeShared<FJsonObject>();
                    Row->SetNumberField(TEXT("xYards"),Offset.X);
                    Row->SetNumberField(TEXT("yYards"),Offset.Y);
                    Row->SetNumberField(TEXT("feetErrorCm"),FeetError);
                    Row->SetNumberField(TEXT("yawErrorDeg"),YawError);
                    Row->SetNumberField(TEXT("pitchErrorDeg"),PitchError);
                    Row->SetNumberField(TEXT("zoomErrorCm"),ZoomError);
                    Row->SetNumberField(TEXT("orbitErrorDeg"),OrbitError);
                    Row->SetNumberField(TEXT("sentBaselineErrorCm"),SentError);
                    Inspections->SetObjectField(FString::Printf(TEXT("localSpline:%d:%s"),Index,*Phase),Row);
                    const bool bExpectedPoint=bMoving ? (bStraight ? FMath::Abs(Offset.Y)<.05 : FMath::Abs(Offset.X-10)<.05) :
                        Move.Position.Equals(bComplete ? OfflineSplineStart+FVector(10,10,0) : OfflineSplineStop,.02);
                    if(!bExpectedPoint || FeetError>5 || YawError>1 || PitchError>1 || ZoomError>1 || OrbitError>1 || (!bMoving && SentError>5))
                    {
                        Failure=FString::Printf(TEXT("Local spline %s: path=%d feet=%.2f yaw=%.2f pitch=%.2f zoom=%.2f orbit=%.2f sent=%.2f"),
                            *Phase,bExpectedPoint,FeetError,YawError,PitchError,ZoomError,OrbitError,SentError);
                        Finish(C,false); return;
                    }
                    Done=true;
                }
            }
        }
        else if(Op==TEXT("observe_local_movement"))
        {
            const auto* Player=Cast<AWowPlayerCharacter>(C.GetPawn());
            const auto* Entity=Handler.EntityManager.GetLocalPlayer();
            if(!Player || !Entity || Connection->GetState()!=EWowSessionState::WorldInGame ||
                !Connection->GetCharacterName().StartsWith(TEXT("Uiq")))
            {
                Failure=TEXT("Live movement observation requires an in-world disposable QA character");
                Finish(C,false); return;
            }
            const bool bAutomatic=Step->GetBoolField(TEXT("automatic"));
            const FVector Center=Player->GetActorLocation();
            const FVector Feet=Center-FVector(0,0,Player->GetCapsuleComponent()->GetScaledCapsuleHalfHeight());
            if(!bInvoked && !LiveLocalMovementSample.IsSet()) LiveLocalMovementSample=Feet;
            bInvoked=true;
            const double Distance=FVector::Dist2D(Feet,LiveLocalMovementSample.GetValue());
            const double FeetError=FVector::Dist(Feet,FWowCoordinate::WowToUE(Entity->Movement.Position));
            const double SentError=FVector::Dist(C.LastSentPosition,Center);
            if(Player->IsServerSplineMovement()==bAutomatic && Distance>=Step->GetNumberField(TEXT("minimumCm")) &&
                FeetError<=(bAutomatic?5:65) && (bAutomatic || SentError<=65))
            {
                const auto Row=MakeShared<FJsonObject>();
                Row->SetNumberField(TEXT("distanceCm"),Distance);
                Row->SetNumberField(TEXT("feetErrorCm"),FeetError);
                Row->SetNumberField(TEXT("lastManualPacketPositionErrorCm"),SentError);
                Row->SetNumberField(TEXT("yaw"),Player->GetActorRotation().Yaw);
                Row->SetNumberField(TEXT("serverSplineId"),Entity->Movement.SplineId);
                Row->SetBoolField(TEXT("automatic"),bAutomatic);
                Inspections->SetObjectField(FString::Printf(TEXT("liveMovement:%d"),Index),Row);
                LiveLocalMovementSample=Feet;
                Done=true;
            }
        }
        else if(Op==TEXT("observe_create_spline"))
        {
            if (!C.GetPawn() || !Connection->GetCharacterName().StartsWith(TEXT("Uiq")))
            {
                Failure=TEXT("Live creature spline observation requires an in-world disposable QA character");
                Finish(C,false); return;
            }
            const uint32 Entry=Step->GetIntegerField(TEXT("entry"));
            const bool bFollowup=Step->GetBoolField(TEXT("followup"));
            const FWowEntity* Candidate=nullptr;
            const AActor* CandidateActor=nullptr;
            double BestDistance=FMath::Square(5000.0);
            for (const auto& Pair : C.SpawnedEntityActors)
            {
                const auto* Entity=Handler.EntityManager.FindUnit(Pair.Key);
                const auto* Actor=Pair.Value.Get();
                if (!Entity || Entity->IsPlayer() || (Entry && Entity->Entry!=Entry) || !IsValid(Actor)) continue;
                const auto& Move=Entity->Movement;
                if (!Move.bHasActiveSpline || !Move.CreateSpline.IsSet() || Move.SplineElapsed<=0) continue;
                if (bFollowup ? (Entity->Guid!=CreateSplineActorGuid || Move.SplineId!=CreateSplineActorPath ||
                    Move.SplineElapsed<=CreateSplineInitialElapsed) : Move.SplineDuration-Move.SplineElapsed<950) continue;
                const double Distance=FVector::DistSquared2D(Actor->GetActorLocation(),C.GetPawn()->GetActorLocation());
                if (Distance>=BestDistance) continue;
                BestDistance=Distance; Candidate=Entity; CandidateActor=Actor;
            }
            if (Candidate && CandidateActor)
            {
                const auto& Move=Candidate->Movement;
                const FVector Position=CandidateActor->GetActorLocation();
                const double ActorDistance=bFollowup?FVector::Dist2D(CreateSplineActorPosition,Position)*.01:0;
                const double RealmDistance=bFollowup?FVector::Dist2D(CreateSplineRealmPosition,Move.Position):0;
                if (!bFollowup || (ActorDistance>=.25 && RealmDistance>=.25))
                {
                    const auto Row=MakeShared<FJsonObject>();
                    Row->SetNumberField(TEXT("entry"),Candidate->Entry);
                    Row->SetNumberField(TEXT("elapsedMs"),Move.SplineElapsed);
                    Row->SetNumberField(TEXT("durationMs"),Move.SplineDuration);
                    Row->SetNumberField(TEXT("actorYardsMoved"),ActorDistance);
                    Row->SetNumberField(TEXT("realmYardsMoved"),RealmDistance);
                    Inspections->SetObjectField(Step->GetStringField(TEXT("label")),Row);
                    if (!bFollowup)
                    {
                        CreateSplineActorGuid=Candidate->Guid; CreateSplineActorPath=Move.SplineId;
                        CreateSplineActorPosition=Position; CreateSplineRealmPosition=Move.Position;
                        CreateSplineInitialElapsed=Move.SplineElapsed;
                        C.SetTarget(Candidate->Guid);
                    }
                    Done=true;
                }
            }
        }
        else if(Op==TEXT("offline_npc_facing"))
        {
            const FString Phase=Step->GetStringField(TEXT("phase"));
            const uint64 Guid=FindEntry(C,Step->GetIntegerField(TEXT("entry")));
            auto* Entity=Handler.EntityManager.Find(Guid);
            auto* Actor=C.SpawnedEntityActors.FindRef(Guid).Get();
            APawn* Pawn=C.GetPawn();
            if(!Entity || !IsValid(Actor) || !Pawn || Entity->IsPlayer())
            {Failure=TEXT("NPC facing replay requires the disconnected living creature fixture"); Finish(C,false); return;}
            const auto SendTarget=[&](uint64 Target)
            {
                // Original VALUES update: packed object GUID and target low/high.
                TArray<uint8> Bytes;
                const auto U32=[&](uint32 Value){Bytes.Append(reinterpret_cast<const uint8*>(&Value),4);};
                U32(1); Bytes.Add(0);
                uint8 Mask=0;
                for(int32 Byte=0;Byte<8;++Byte) if(uint8(Guid>>(Byte*8))) Mask|=1u<<Byte;
                Bytes.Add(Mask);
                for(int32 Byte=0;Byte<8;++Byte) if(Mask&(1u<<Byte)) Bytes.Add(uint8(Guid>>(Byte*8)));
                Bytes.Add(1); U32((1u<<UnitField::TARGET)|(1u<<(UnitField::TARGET+1)));
                U32(uint32(Target)); U32(uint32(Target>>32));
                Handler.HandlePacket(WowOpcode::SMSG_UPDATE_OBJECT,Bytes);
            };
            if(Phase==TEXT("target"))
            {
                if(auto* Character=Cast<ACharacter>(Pawn)) Character->GetCharacterMovement()->StopMovementImmediately();
                OfflineFacingGuid=Guid; SavedOfflineNpcTarget=Entity->GetField64(UnitField::TARGET);
                SavedOfflineNpcOrientation=Entity->Movement.Orientation;
                SavedOfflinePlayerPosition=Pawn->GetActorLocation(); SavedOfflinePlayerRotation=Pawn->GetActorRotation();
                const FVector TowardPlayer=(Pawn->GetActorLocation()-Actor->GetActorLocation()).GetSafeNormal2D();
                if(TowardPlayer.IsNearlyZero()) {Failure=TEXT("NPC facing fixture overlaps the player"); Finish(C,false); return;}
                OfflineNpcRawOrientation=-FMath::DegreesToRadians(TowardPlayer.Rotation().Yaw+180.f);
                Entity->Movement.Orientation=OfflineNpcRawOrientation;
                SendTarget(Handler.EntityManager.LocalPlayerGuid);
            }
            else
            {
                if(OfflineFacingGuid!=Guid) {Failure=TEXT("NPC facing replay has no saved fixture"); Finish(C,false); return;}
                if(Phase==TEXT("track"))
                {
                    // Move around the creature without another movement
                    // or target packet; the ordinary render tick must follow us.
                    const FVector Offset=SavedOfflinePlayerPosition-Actor->GetActorLocation();
                    FVector Position=Actor->GetActorLocation()+FVector(-Offset.Y,Offset.X,Offset.Z);
                    Position.Z=SavedOfflinePlayerPosition.Z;
                    Pawn->SetActorLocation(Position,false,nullptr,ETeleportType::TeleportPhysics);
                    Pawn->SetActorRotation(FRotator(0,(Actor->GetActorLocation()-Position).Rotation().Yaw,0));
                }
                else if(Phase==TEXT("clear")) SendTarget(0);
                else if(Phase==TEXT("restore"))
                {
                    Entity->Movement.Orientation=SavedOfflineNpcOrientation;
                    Pawn->SetActorLocation(SavedOfflinePlayerPosition,false,nullptr,ETeleportType::TeleportPhysics);
                    Pawn->SetActorRotation(SavedOfflinePlayerRotation);
                    SendTarget(SavedOfflineNpcTarget); OfflineFacingGuid=0;
                }
                else {Failure=TEXT("Unknown NPC facing replay phase"); Finish(C,false); return;}
            }
            C.UpdateEntitySplineMovement(.016f);
            if(Phase==TEXT("restore")) Done=true;
            else
            {
                const FVector Expected=Phase==TEXT("clear")
                    ? FRotator(0,-FMath::RadiansToDegrees(OfflineNpcRawOrientation),0).Vector()
                    : (Pawn->GetActorLocation()-Actor->GetActorLocation()).GetSafeNormal2D();
                const double Dot=FVector::DotProduct(Actor->GetActorForwardVector().GetSafeNormal2D(),Expected);
                const bool TargetValid=Entity->GetField64(UnitField::TARGET)==(Phase==TEXT("clear")?0:Handler.EntityManager.LocalPlayerGuid);
                const bool RawUnchanged=FMath::IsNearlyEqual(Entity->Movement.Orientation,OfflineNpcRawOrientation,.0001f);
                const auto Row=MakeShared<FJsonObject>();
                Row->SetNumberField(TEXT("forwardDot"),Dot); Row->SetNumberField(TEXT("rawOrientation"),Entity->Movement.Orientation);
                Row->SetBoolField(TEXT("rawUnchanged"),RawUnchanged); Row->SetBoolField(TEXT("targetValid"),TargetValid);
                Inspections->SetObjectField(TEXT("npcFacing:")+Phase,Row);
                if(Dot<.999 || !TargetValid || !RawUnchanged)
                {Failure=FString::Printf(TEXT("NPC facing %s failed: dot=%.5f target=%d rawUnchanged=%d"),*Phase,Dot,TargetValid,RawUnchanged); Finish(C,false); return;}
                Done=true;
            }
        }
        else if(Op==TEXT("offline_corpse"))
        {
            const uint64 Guid=FindEntry(C,Step->GetIntegerField(TEXT("entry")),true);
            auto* Entity=Handler.EntityManager.Find(Guid);
            if(!Entity) {Failure=TEXT("Offline corpse fixture was not found"); Finish(C,false); return;}
            if(Step->GetBoolField(TEXT("dead")))
            {
                if(!OfflineCorpseFields.Contains(Guid)) OfflineCorpseFields.Add(Guid,{Entity->GetField(UnitField::HEALTH),Entity->GetField(UnitField::DYNAMIC_FLAGS)});
                Entity->SetField(UnitField::HEALTH,0);
                Entity->SetField(UnitField::DYNAMIC_FLAGS,Entity->GetField(UnitField::DYNAMIC_FLAGS)|WowDynFlags::LOOTABLE);
            }
            else
            {
                const auto* Saved=OfflineCorpseFields.Find(Guid);
                if(!Saved) {Failure=TEXT("No saved offline corpse fixture to restore"); Finish(C,false); return;}
                Entity->SetField(UnitField::HEALTH,Saved->Key); Entity->SetField(UnitField::DYNAMIC_FLAGS,Saved->Value);
                OfflineCorpseFields.Remove(Guid);
            }
            Handler.EntityManager.OnEntityUpdated.Broadcast(*Entity); Done=true;
        }
        else if(Op==TEXT("check_hardware_cursor"))
            Done=ProbeHardwareCursor(C, Step->GetStringField(TEXT("label")));
        else if(Op==TEXT("assert_cursor"))
        {
            const FString Path=TEXT("Interface\\Cursor\\")+Step->GetStringField(TEXT("texture"));
            auto* Frames=C.UIManager->GetFrameManager();
            const auto* Image=Frames->GetNamedTexture(TEXT("IdleWowCursorIcon"));
            auto* Expected=Frames->LoadUITexture(Path);
            Done=Expected && Image && Image->IsVisible() && Image->GetBrush().GetResourceObject()==Expected;
            if(Done) Inspections->SetStringField(FString::Printf(TEXT("cursor:%d"),Index),Path);
        }
        else if(Op==TEXT("wait_character_select")) Done=Connection->GetState()==EWowSessionState::WorldHaveCharList;
        else if (Op == TEXT("audio_output_snapshot") || Op == TEXT("audio_output_changed"))
        {
            const auto* Audio = Cast<AWowAudioManager>(UGameplayStatics::GetActorOfClass(&C, AWowAudioManager::StaticClass()));
            if (!Audio || !Audio->IsSelectedOutputDeviceActive()) return;
            const FString OutputId = Audio->GetCurrentOutputDeviceId();
            const bool bChanged = Op == TEXT("audio_output_changed");
            bool bReturn = false, bEndpointOnly = false;
            Step->TryGetBoolField(TEXT("returnToFirst"), bReturn);
            Step->TryGetBoolField(TEXT("endpointOnly"), bEndpointOnly);
            if (OutputId.IsEmpty() || (bChanged && (PreviousAudioOutput.IsEmpty() || OutputId == PreviousAudioOutput)) ||
                (bReturn && OutputId != FirstAudioOutput)) return;
            const uint32 Wave = Audio->GetWorldPlaybackId();
            const uint64 Bytes = Audio->GetWorldGeneratedBytes();
            if (!bEndpointOnly)
            {
                if (!Wave || !Bytes) return;
                if (bChanged && Wave != AudioPlaybackId)
                {
                    Failure = TEXT("World audio source was replaced during device switch");
                    Finish(C, false);
                    return;
                }
                // Require progress *after* observing the new mixer endpoint.
                if (PendingAudioOutput != OutputId)
                {
                    PendingAudioOutput = OutputId;
                    AudioBytesAtOpen = Bytes;
                    AudioPlaybackId = Wave;
                    return;
                }
                if (Bytes <= AudioBytesAtOpen || (bChanged && Bytes <= PreviousAudioBytes)) return;
            }
            if (!bChanged) FirstAudioOutput = OutputId;
            auto Row = MakeShared<FJsonObject>();
            Row->SetBoolField(TEXT("selectedActive"), true);
            Row->SetBoolField(TEXT("initialEndpoint"), OutputId == FirstAudioOutput);
            Row->SetBoolField(TEXT("changed"), bChanged);
            Row->SetNumberField(TEXT("availableDrivers"), Audio->GetNumOutputDrivers());
            if (!bEndpointOnly)
            {
                Row->SetNumberField(TEXT("wave"), Wave);
                Row->SetNumberField(TEXT("bytesAtOpen"), double(AudioBytesAtOpen));
                Row->SetNumberField(TEXT("bytes"), double(Bytes));
            }
            Inspections->SetObjectField(TEXT("audio:") + Step->GetStringField(TEXT("label")), Row);
            PreviousAudioOutput = OutputId;
            PreviousAudioBytes = Bytes;
            PendingAudioOutput.Reset();
            Done = true;
        }
        else if(Op==TEXT("assert_lobby_lifecycle"))
        {
            int32 LoginScenes=0,Previews=0,AudioOwners=0;AWowAudioManager* Audio=nullptr;
            for(TActorIterator<AWowLoginScene> It(C.GetWorld());It;++It) ++LoginScenes;
            for(TActorIterator<AWowCharacterPreview> It(C.GetWorld());It;++It) ++Previews;
            for(TActorIterator<AWowAudioManager> It(C.GetWorld());It;++It){++AudioOwners;Audio=*It;}
            Done=LoginScenes==Step->GetIntegerField(TEXT("loginScenes")) && Previews==Step->GetIntegerField(TEXT("previews")) && AudioOwners==1 &&
                Audio && Audio->IsGlueMusicPlaying()==Step->GetBoolField(TEXT("glueMusic")) && Audio->GetGlueEffectCount()==0;
        }
        else if(Op==TEXT("enter_character"))
        {
            for(const auto& Character:Connection->GetCachedCharacters()) if(Character.Name==Spec->GetStringField(TEXT("character"))) { Connection->EnterWorld(Character.Guid); Done=true; break; }
        }
#if !UE_BUILD_SHIPPING
        else if (Op == TEXT("wait_cinematic"))
            Done = InspectWorldCinematic(C, *Step);
#endif
        else if(Op==TEXT("wait_world"))
        {
            const auto* Manager=Cast<AWowWorldManager>(UGameplayStatics::GetActorOfClass(&C,AWowWorldManager::StaticClass()));
            double ExpectedMap = Handler.CurrentMapId;
            Step->TryGetNumberField(TEXT("map"), ExpectedMap);
            Done=Connection->GetState()==EWowSessionState::WorldInGame && Handler.EntityManager.GetLocalPlayer()
                && Handler.CurrentMapId == ExpectedMap && Manager && Manager->IsInitialLoadComplete()
                && !C.bDeferSpawnTeleport && !C.bHasDeferredSpawn;
        }
        else if (Op==TEXT("time"))
        {
            if (auto* Sky=Cast<AWowSkyManager>(UGameplayStatics::GetActorOfClass(C.GetWorld(),AWowSkyManager::StaticClass())))
            { Sky->FreezeTime(Step->GetNumberField(TEXT("minutes"))); Done=true; }
        }
        else if (Op == TEXT("inspect_sky_time"))
        {
            const auto* Sky = Cast<AWowSkyManager>(UGameplayStatics::GetActorOfClass(C.GetWorld(), AWowSkyManager::StaticClass()));
            if (!Sky) return;
            const double Effective = Sky->GetTimeOfDay();
            Done = FMath::IsNearlyEqual(Effective, Step->GetNumberField(TEXT("minutes")), .01);
            if (Done) Inspections->SetNumberField(Step->GetStringField(TEXT("label")), Effective);
        }
#if !UE_BUILD_SHIPPING
        else if (Op == TEXT("inspect_sky_layers"))
            Done = InspectSkyLayers(C, *Step);
#endif
        else if (Op==TEXT("water_phase"))
        {
            auto* Water = C.GetWorld()->GetSubsystem<UWowOutdoorWaterSubsystem>();
            const int32 LiquidType = Step->GetIntegerField(TEXT("liquidType"));
            const FString Label = Step->GetStringField(TEXT("label"));
            if (!Water || LiquidType < 1 || LiquidType > MAX_uint16 || Label.IsEmpty())
            {
                Failure = TEXT("Water phase requires a loaded world, liquid type and evidence label");
                Finish(C,false);
                return;
            }
            double ElapsedSeconds = 0;
            const bool bControlClock = Step->TryGetNumberField(TEXT("seconds"), ElapsedSeconds);
            if (bControlClock && (!FMath::IsFinite(ElapsedSeconds) || ElapsedSeconds < -1 || ElapsedSeconds > 60))
            {
                Failure = TEXT("Water phase time is outside the verification range");
                Finish(C,false);
                return;
            }
            if (!bInvoked && bControlClock) Water->SetVerificationElapsed(ElapsedSeconds);
            bInvoked = true;
            const int32 Frame = Water->GetFrameNumber(uint16(LiquidType));
            int32 ExpectedFrame = INDEX_NONE;
            if (Step->TryGetNumberField(TEXT("expectedFrame"), ExpectedFrame) && Frame != ExpectedFrame) return;
            FString CompareLabel;
            if (Step->TryGetStringField(TEXT("differentFrom"), CompareLabel))
            {
                const TSharedPtr<FJsonObject>* Previous = nullptr;
                if (!Inspections->TryGetObjectField(CompareLabel, Previous) || !Previous || !Previous->IsValid())
                {
                    Failure = TEXT("Water phase requires a previous sample to compare");
                    Finish(C,false);
                    return;
                }
                if (Frame == (*Previous)->GetIntegerField(TEXT("frame"))) return;
            }
            if (Frame > 0)
            {
                auto Row = MakeShared<FJsonObject>();
                Row->SetNumberField(TEXT("liquidType"), LiquidType);
                Row->SetNumberField(TEXT("frame"), Frame);
                if (bControlClock) Row->SetNumberField(TEXT("elapsedSeconds"), ElapsedSeconds);
                Inspections->SetObjectField(Label, Row);
                UE_LOG(LogTemp, Display, TEXT("GameplayProbe: water phase %s type=%d frame=%d"), *Label, LiquidType, Frame);
                Done = true;
            }
        }
        else if (Op==TEXT("profile"))
        {
            // UE's frame/thread counters describe the preceding frame. The
            // first observation predates this interval (often UI bootstrap).
            if(!bInvoked) {bInvoked=true; PreviousProfileTime=Now; return;}
            Profile.FindOrAdd(TEXT("frameMs")).Add((Now-PreviousProfileTime)*1000); PreviousProfileTime=Now;
            Profile.FindOrAdd(TEXT("drawCalls")).Add(GNumDrawCallsRHI[0]);
            Profile.FindOrAdd(TEXT("presentMs")).Add(FPlatformTime::ToMilliseconds(GSwapBufferTime));
            Profile.FindOrAdd(TEXT("gameThreadMs")).Add(FPlatformTime::ToMilliseconds(GGameThreadTime));
            Profile.FindOrAdd(TEXT("renderThreadMs")).Add(FPlatformTime::ToMilliseconds(GRenderThreadTime));
            Profile.FindOrAdd(TEXT("gpuMs")).Add(FPlatformTime::ToMilliseconds(RHIGetGPUFrameCycles()));
            Profile.FindOrAdd(TEXT("uiMs")).Add(C.LastUiMilliseconds);
            Profile.FindOrAdd(TEXT("uiOnUpdateMs")).Add(C.LastOnUpdateMilliseconds);
            Profile.FindOrAdd(TEXT("uiHoverMs")).Add(C.LastHoverMilliseconds);
            Profile.FindOrAdd(TEXT("uiLayoutMs")).Add(C.LastLayoutMilliseconds);
            Profile.FindOrAdd(TEXT("uiWidgetsMs")).Add(C.LastWidgetMilliseconds);
            if (auto* Lua=C.UIManager->GetLuaVM()) Profile.FindOrAdd(TEXT("luaMiB")).Add(Lua->GetMemoryUsage()/(1024.0*1024));
            Done=Now-StepStarted>=FMath::Clamp(Step->GetNumberField(TEXT("seconds")),1.0,60.0);
            const TArray<TSharedPtr<FJsonValue>>* Destination=nullptr;
            if(Step->TryGetArrayField(TEXT("position"),Destination) && Destination->Num()==3)
            {
                bool Direct=false; Step->TryGetBoolField(TEXT("direct"),Direct);
                Done=Walk(C,FWowCoordinate::WowToUE((*Destination)[0]->AsNumber(),(*Destination)[1]->AsNumber(),(*Destination)[2]->AsNumber()),1.5f,!Direct);
            }
        }
        else bHandled=false;

        // Split the dispatch chain at MSVC's nesting limit. A pending operation
        // is already handled even when it needs another tick to set Done.
        if (bHandled) { /* continue to the shared completion check below */ }
        else if (Op==TEXT("remember_units"))
        {
            TrackedUnitEntry = Step->GetIntegerField(TEXT("entry"));
            PreviousUnitGuids.Reset();
            SpawnedUnitGuid = 0;
            for (const auto& Pair : Handler.EntityManager.GetAll())
                if (Pair.Value->IsUnit() && Pair.Value->Entry == TrackedUnitEntry) PreviousUnitGuids.Add(Pair.Key);
            Done = true;
        }
        else if (Op==TEXT("select_new_unit"))
        {
            if (!TrackedUnitEntry || TrackedUnitEntry != uint32(Step->GetIntegerField(TEXT("entry"))))
            { Failure=TEXT("Missing unit baseline"); Finish(C,false); return; }
            if (!SpawnedUnitGuid)
            {
                for (const auto& Pair : Handler.EntityManager.GetAll())
                {
                    if (!Pair.Value->IsUnit() || Pair.Value->Entry != TrackedUnitEntry ||
                        PreviousUnitGuids.Contains(Pair.Key) || !Pair.Value->GetHealth()) continue;
                    if (SpawnedUnitGuid)
                    { Failure=TEXT("Ambiguous unit added after baseline"); Finish(C,false); return; }
                    SpawnedUnitGuid = Pair.Key;
                }
                if (SpawnedUnitGuid)
                {
                    UE_LOG(LogTemp, Log, TEXT("GameplayProbe: new unit entry=%u guid=%llu previous=%d"),
                        TrackedUnitEntry, SpawnedUnitGuid, PreviousUnitGuids.Num());
                }
            }
            if (SpawnedUnitGuid && IsValid(C.SpawnedEntityActors.FindRef(SpawnedUnitGuid).Get()))
            {
                C.SetTarget(SpawnedUnitGuid);
                Done = true;
            }
        }
        else if (Op==TEXT("wait_new_unit_removed"))
        {
            Done = SpawnedUnitGuid && !Handler.EntityManager.Find(SpawnedUnitGuid) &&
                !C.SpawnedEntityActors.Contains(SpawnedUnitGuid);
        }
        else if (Op==TEXT("select_entry"))
        {
            bool IncludeDead=false; Step->TryGetBoolField(TEXT("includeDead"),IncludeDead);
            const uint64 Guid=FindEntry(C,Step->GetIntegerField(TEXT("entry")),IncludeDead);
            if (Guid)
            {
                double MaxYards = 0;
                const auto* TargetActor = C.SpawnedEntityActors.FindRef(Guid).Get();
                if (!Step->TryGetNumberField(TEXT("maxYards"), MaxYards) ||
                    FVector::Dist(C.GetPawn()->GetActorLocation(), TargetActor->GetActorLocation()) <= MaxYards * FWowCoordinate::SCALE)
                {
                    C.SetTarget(Guid);
                    Done=true;
                }
            }
        }
        else if (Op==TEXT("select_last_corpse"))
        {
            const auto* Corpse=Handler.EntityManager.FindUnit(LastLivingTargetGuid);
            if (Corpse && !Corpse->IsPlayer() && Corpse->GetHealth()==0 && C.SpawnedEntityActors.Contains(Corpse->Guid))
            { C.SetTarget(Corpse->Guid); Done=true; }
        }
        else if (Op==TEXT("click_world_unit") || Op==TEXT("click_world_unit_slate") || Op==TEXT("hover_world_unit") ||
            Op==TEXT("click_world_mailbox") || Op==TEXT("hover_world_mailbox") || Op==TEXT("click_world_readable") ||
            Op==TEXT("click_world_object") || Op==TEXT("hover_world_object"))
        {
            const bool Mailbox=Op==TEXT("click_world_mailbox") || Op==TEXT("hover_world_mailbox");
            const bool Readable = Op == TEXT("click_world_readable");
            const bool WorldObject = Op == TEXT("click_world_object") || Op == TEXT("hover_world_object");
            bool bLeftClick = false;
            if (WorldObject) Step->TryGetBoolField(TEXT("left"), bLeftClick);
            const bool RightButton = Mailbox || Readable || (WorldObject && !bLeftClick);
            const bool ThroughSlate = WorldObject || RightButton || Op==TEXT("click_world_unit_slate");
            bool bGroundSpell = false;
            if (Op == TEXT("click_world_unit_slate")) Step->TryGetBoolField(TEXT("groundSpell"), bGroundSpell);
            if (PendingWorldClick)
            {
                if (!bWorldClickReleased)
                {
                    if (ThroughSlate)
                    {
                        float X=0,Y=0;
                        const bool SamePixel=C.GetMousePosition(X,Y) && FVector2D::Distance(FVector2D(X,Y),SlateClickPoint)<=2;
                        const bool Released=RouteViewportClick(C,false,RightButton);
                        if (!SamePixel || !Released)
                        {
                            Failure=FString::Printf(TEXT("Slate click did not reach the expected viewport pixel (wanted %.0f,%.0f actual %.0f,%.0f released=%d)"),
                                SlateClickPoint.X,SlateClickPoint.Y,X,Y,Released); Finish(C,false); return;
                        }
                    }
                    else
                    {
                        TGuardValue<bool> Synthetic(C.bProbeSyntheticKeyboard,true);
                        C.InputKey(FInputKeyEventArgs::CreateSimulated(EKeys::LeftMouseButton,IE_Released,0.f));
                    }
                    // PlayerInput dispatches the queued release on the next tick.
                    // Selection now deliberately happens on release, not press.
                    bWorldClickReleased=true;
                    return;
                }
                Done = bGroundSpell ? !Connection->HasPendingGroundSpell() :
                    WorldObject || (Mailbox ? Handler.CurrentMailboxGuid==PendingWorldClick : Readable ? Handler.ItemText.Guid==PendingWorldClick :
                    C.TargetGuid==PendingWorldClick && uint64(Connection->GetTargetGuid())==PendingWorldClick);
                if (bGroundSpell && !Done)
                {
                    Failure = TEXT("Viewport click did not place the pending ground spell");
                    Finish(C,false);
                    return;
                }
                if (!Done && Readable) return;
                if (!Done)
                {
                    Failure=Mailbox ? FString::Printf(TEXT("Released right mouse input did not open the world mailbox (expected=%llu actual=%llu)"),
                        PendingWorldClick,Handler.CurrentMailboxGuid) :
                        FString::Printf(TEXT("Released left mouse input did not select the visible world unit (expected=%llu controller=%llu connection=%llu %s)"),
                            PendingWorldClick,C.TargetGuid,uint64(Connection->GetTargetGuid()),*DescribeWorldClick(C));
                    Finish(C,false); return;
                }
                RestoreSlateCursor();
                PendingWorldClick=0;
                bWorldClickReleased=false;
            }
            else
            {
                if (bGroundSpell && !Connection->HasPendingGroundSpell())
                {
                    Failure = TEXT("A ground spell must be pending before the viewport click");
                    Finish(C,false);
                    return;
                }
                const uint32 Entry=Step->GetIntegerField(TEXT("entry"));
                bool IncludeDead=false; Step->TryGetBoolField(TEXT("includeDead"),IncludeDead);
                int32 Width=0,Height=0;
                C.GetViewportSize(Width,Height);
                double Nearest=DBL_MAX;
                uint64 Guid=0;
                FVector2D Pointer;
                for (const auto& Unit:C.SpawnedEntityActors)
                {
                    const auto* Entity=Handler.EntityManager.Find(Unit.Key);
                    if (!Entity || Entity->Entry!=Entry || !IsValid(Unit.Value)) continue;
                    if (Mailbox && (!Entity->IsGameObject() || Entity->GetFieldByte(GameObjectField::BYTES_1,1)!=WowGameObjectType::MAILBOX)) continue;
                    if ((Readable || WorldObject) && !Entity->IsGameObject()) continue;
                    const bool bGameObject = Mailbox || Readable || WorldObject;
                    if (!bGameObject && !IncludeDead && Entity->GetHealth()<=0) continue;
                    if (bGroundSpell)
                    {
                        if (Unit.Key != C.TargetGuid) continue;
                        const FVector Center = Unit.Value->GetActorLocation();
                        FHitResult Ground;
                        const FCollisionQueryParams Params(SCENE_QUERY_STAT(ProbeGroundClick), false, C.GetPawn());
                        const FVector Vertical = FVector::UpVector * 300.0;
                        if (!C.GetWorld()->LineTraceSingleByChannel(Ground, Center + Vertical, Center - Vertical, ECC_WorldStatic, Params)) continue;
                        FVector2D Pixel;
                        if (!C.ProjectWorldLocationToScreen(Ground.ImpactPoint, Pixel) ||
                            Pixel.X < 0 || Pixel.X >= Width || Pixel.Y < 0 || Pixel.Y >= Height ||
                            C.UIManager->GetFrameManager()->HitTestFrames(Pixel.X, Pixel.Y) >= 0) continue;
                        // Resolve a mouse pixel only. Normal viewport input performs the actual ground trace and cast.
                        Guid = Unit.Key;
                        Pointer = Pixel;
                        break;
                    }
                    const auto* Body=FindObjectFast<UBoxComponent>(Unit.Value.Get(),bGameObject?TEXT("GameObjectSelection"):TEXT("UnitSelection"));
                    const bool bWmo = WorldObject && Unit.Value->ActorHasTag(TEXT("WowGameObjectWmo"));
                    if (!Body && !bWmo) continue;
                    const FVector Position = Body ? Body->GetComponentLocation() : Unit.Value->GetActorLocation();
                    const double Distance=FVector::DistSquared(Position,C.GetPawn()->GetActorLocation());
                    if (Distance>=Nearest) continue;
                    // A plaque or lever may be partly covered by its surroundings.
                    // Every candidate must still pass the player's real viewport hit test.
                    const auto TryPickBounds = [&](const FVector& Center, const FVector& Extent, const FTransform& Pose)
                    {
                        const FVector Size = Extent * 0.65;
                        const FVector Samples[]={FVector::ZeroVector, FVector(0,0,Size.Z), FVector(0,0,-Size.Z),
                            FVector(Size.X,0,0), FVector(-Size.X,0,0), FVector(0,Size.Y,0), FVector(0,-Size.Y,0)};
                        const int32 Count=bGameObject ? UE_ARRAY_COUNT(Samples) : 1;
                        for (int32 Sample=0; Sample<Count; ++Sample)
                        {
                            FVector2D Point;
                            if (!C.ProjectWorldLocationToScreen(Pose.TransformPosition(Center + Samples[Sample]),Point)
                                || Point.X<0 || Point.X>=Width || Point.Y<0 || Point.Y>=Height) continue;
                            if (C.UIManager->GetFrameManager()->HitTestFrames(Point.X,Point.Y)>=0 || C.GetWorldUnitAtScreen(Point.X,Point.Y)!=Unit.Key) continue;
                            Guid=Unit.Key; Pointer=Point; Nearest=Distance;
                            return true;
                        }
                        return false;
                    };
                    if (Body)
                    {
                        const bool Picked = TryPickBounds(FVector::ZeroVector, Body->GetUnscaledBoxExtent(), Body->GetComponentTransform());
                        if (!Picked && WorldObject && !bInvoked && Now - StepStarted > 1.)
                        {
                            bInvoked = true;
                            FVector2D Pixel(-1., -1.);
                            FVector Origin, Ray;
                            FHitResult Hit;
                            if (C.ProjectWorldLocationToScreen(Position, Pixel) &&
                                C.DeprojectScreenPositionToWorld(Pixel.X, Pixel.Y, Origin, Ray))
                                C.GetWorld()->LineTraceSingleByChannel(Hit, Origin, Origin + Ray * 1000000., ECC_Visibility,
                                    FCollisionQueryParams(SCENE_QUERY_STAT(ProbeInteractionOcclusion), false, C.GetPawn()));
                            const auto* Blocker = C.SpawnedEntityActors.FindKey(Hit.GetActor());
                            UE_LOG(LogTemp, Log, TEXT("GameplayProbe: obscured entry=%u flags=%x collision=%d center=%s pixel=%s ui=%lld hit=%s/%s guid=%llu"),
                                Entry, Entity->GetField(GameObjectField::FLAGS), int32(Body->GetCollisionEnabled()),
                                *FWowCoordinate::UEToWow(Position).ToString(), *Pixel.ToString(),
                                int64(C.UIManager->GetFrameManager()->HitTestFrames(Pixel.X, Pixel.Y)),
                                *GetNameSafe(Hit.GetActor()), *GetNameSafe(Hit.GetComponent()), Blocker ? *Blocker : uint64(0));
                        }
                    }
                    else
                    {
                        // A tall building may cover the viewport with all seven
                        // bounds samples off screen. Test visible geometry at
                        // the crosshair first, using the normal occlusion ray.
                        const FVector2D Aim(Width * .5, Height * .5);
                        if (C.UIManager->GetFrameManager()->HitTestFrames(Aim.X, Aim.Y) < 0 &&
                            C.GetWorldUnitAtScreen(Aim.X, Aim.Y) == Unit.Key)
                        {
                            Guid = Unit.Key;
                            Pointer = Aim;
                            Nearest = Distance;
                            continue;
                        }
                        const TInlineComponentArray<UPrimitiveComponent*> Components(Unit.Value.Get());
                        for (const auto* Component : Components)
                            if (Component->ComponentHasTag(TEXT("WowGameObjectWmoSelection")) &&
                                TryPickBounds(Component->Bounds.Origin, Component->Bounds.BoxExtent, FTransform::Identity)) break;
                    }
                }
                if (Guid)
                {
                    C.GameplayProbePointer=Pointer;
                    C.UIManager->GetFrameManager()->UpdateMouseHover(Pointer.X,Pointer.Y);
                    if (Op==TEXT("hover_world_unit") || Op==TEXT("hover_world_mailbox") || Op==TEXT("hover_world_object")) Done=true;
                    else
                    {
                        if (!bGroundSpell && !WorldObject && (Mailbox ? Handler.CurrentMailboxGuid!=0 : Readable ? Handler.ItemText.Guid != 0 : C.TargetGuid==Guid))
                        {
                            Failure=Mailbox?TEXT("Close the inbox before verifying a world mailbox click"):Readable?TEXT("Close the current page before clicking the world object"):
                                TEXT("Clear or change the target before verifying a world click");
                            Finish(C,false); return;
                        }
                        if (ThroughSlate)
                        {
                            // Let the real viewport derive the pointer from the
                            // Slate event. The target setter must read that pixel.
                            C.GameplayProbePointer.Reset();
                            SlateClickPoint=Pointer;
                            if (!RouteViewportClick(C,true,RightButton)) { Failure=TEXT("Slate could not route the click to the game window"); Finish(C,false); return; }
                        }
                        else
                        {
                            TGuardValue<bool> Synthetic(C.bProbeSyntheticKeyboard,true);
                            C.InputKey(FInputKeyEventArgs::CreateSimulated(EKeys::LeftMouseButton,IE_Pressed,1.f));
                        }
                        PendingWorldClick=Guid;
                        bWorldClickReleased=false;
                    }
                    UE_LOG(LogTemp,Log,TEXT("GameplayProbe: %s entry=%u guid=%llu viewport=(%.0f,%.0f)"),*Op,Entry,Guid,Pointer.X,Pointer.Y);
                }
            }
        }
        else if (Op == TEXT("observe_fishing_bobber"))
        {
            bool bRemoved = false;
            Step->TryGetBoolField(TEXT("removed"), bRemoved);
            if (bRemoved)
            {
                Done = ObservedFishingBobber && !Handler.EntityManager.Find(ObservedFishingBobber) &&
                    !C.SpawnedEntityActors.Contains(ObservedFishingBobber);
            }
            else if (const auto* Player = Handler.EntityManager.GetLocalPlayer())
            {
                const uint64 Guid = Player->GetField64(UnitField::CHANNEL_OBJECT);
                const auto* Object = Handler.EntityManager.FindGameObject(Guid);
                auto* Actor = C.SpawnedEntityActors.FindRef(Guid).Get();
                auto* Mesh = Actor ? Cast<USkeletalMeshComponent>(Actor->GetRootComponent()) : nullptr;
                const auto* Runtime = Mesh ? Cast<UWowM2AnimInstance>(Mesh->GetAnimInstance()) : nullptr;
                if (!Object || Object->Entry != 35591 || Object->GetGameObjectDisplayId() != 668 ||
                    Object->GetCreatorGuid() != Player->Guid || !Actor || Actor->IsHidden() || !Runtime) return;
                const auto* Selection = FindObjectFast<UBoxComponent>(Actor, TEXT("GameObjectSelection"));
                const bool bSelectable = Selection && Selection->GetCollisionEnabled() == ECollisionEnabled::QueryOnly;
                const double Distance = FVector::Distance(Player->Movement.Position, Object->Movement.Position);
                const int32 Animation = Runtime->GetM2AnimationId();
                int32 Emitters = 0, Particles = 0;
                for (const auto* Emitter : TInlineComponentArray<UWowM2EmitterComponent*>(Actor))
                {
                    Emitters += Emitter->GetEmitterCount();
                    Particles += Emitter->GetParticleCount();
                }
                const uint8 State = Object->GetGameObjectState();
                const FIntVector4 Observation(State, Animation, int32(Object->FishingAnimationRevision),
                    int32(Particles > 0) | (int32(bSelectable) << 1));
                if (FishingObservationGuid != Guid || !LastFishingObservation.IsSet() || LastFishingObservation.GetValue() != Observation)
                {
                    FishingObservationGuid = Guid;
                    LastFishingObservation = Observation;
                    UE_LOG(LogTemp, Log, TEXT("GameplayProbe: fishing-bobber guid=%llu state=%u revision=%u animation=%d selectable=%d emitters=%d particles=%d distance=%.2f"),
                        Guid, uint32(State), Object->FishingAnimationRevision, Animation, bSelectable, Emitters, Particles, Distance);
                }
                double MinParticles = 0;
                Step->TryGetNumberField(TEXT("minParticles"), MinParticles);
                Done = bSelectable && State == Step->GetIntegerField(TEXT("state")) &&
                    Animation == Step->GetIntegerField(TEXT("animation")) && Particles >= MinParticles && Distance > 5 && Distance < 100;
                if (Done)
                {
                    ObservedFishingBobber = Guid;
                    const auto Row = MakeShared<FJsonObject>();
                    Row->SetStringField(TEXT("guid"), FString::Printf(TEXT("%llu"), Guid));
                    Row->SetNumberField(TEXT("distanceYards"), Distance);
                    Row->SetNumberField(TEXT("animation"), Animation);
                    Row->SetNumberField(TEXT("particles"), Particles);
                    Inspections->SetObjectField(Step->GetStringField(TEXT("label")), Row);
                }
            }
        }
        else if (Op==TEXT("wait_world_object_state"))
        {
            const uint32 Entry=Step->GetIntegerField(TEXT("entry"));
            const uint8 State=Step->GetIntegerField(TEXT("state"));
            double ExpectedDisplay = 0;
            const bool bCheckDisplay = Step->TryGetNumberField(TEXT("display"), ExpectedDisplay);
            double DynamicFlags=0;
            const bool bCheckActivation=Step->TryGetNumberField(TEXT("activation"), DynamicFlags);
            for (const auto& Pair : Handler.EntityManager.GetAll())
            {
                if (!Pair.Value->IsGameObject() || Pair.Value->Entry != Entry) continue;
                const auto& Object=static_cast<const FWowGameObjectEntity&>(*Pair.Value);
                if (!C.SpawnedEntityActors.Contains(Object.Guid) || Object.GetGameObjectState() != State) continue;
                if (bCheckDisplay)
                {
                    if (Object.GetGameObjectDisplayId() != uint32(ExpectedDisplay)) continue;
                    const auto* Actor = C.SpawnedEntityActors.FindRef(Object.Guid).Get();
                    const FName DisplayTag(*FString::Printf(TEXT("WowGameObjectDisplay_%u_%u"),
                        uint32(Object.GetGameObjectType()), uint32(ExpectedDisplay)));
                    if (!Actor || Actor->IsHidden() || !Actor->ActorHasTag(DisplayTag)) continue;
                    const TInlineComponentArray<UPrimitiveComponent*> Components(Actor);
                    if (!Components.ContainsByPredicate([](const UPrimitiveComponent* Component)
                        { return Component->IsRegistered() && Component->ComponentHasTag(TEXT("WowGameObjectWmoMesh")); })) continue;
                    double Height = 0;
                    if (Step->TryGetNumberField(TEXT("rayHeight"), Height))
                    {
                        // WMO X maps to local UE Y. Trace in the actual scene so
                        // a stale static copy or the outgoing display also blocks.
                        const auto RayPoint = [&](double X)
                        {
                            return Actor->GetActorTransform().TransformPosition(FVector(0, X, Height) * FWowCoordinate::SCALE);
                        };
                        FHitResult Hit;
                        const bool bBlocked = C.GetWorld()->LineTraceSingleByChannel(Hit, RayPoint(-15.), RayPoint(15.), ECC_Camera);
                        if (Step->GetBoolField(TEXT("rayBlocked")) ? Hit.GetActor() != Actor : bBlocked) continue;
                        UE_LOG(LogTemp, Log, TEXT("GameplayProbe: WMO ray entry=%u height=%.1f blocked=%d hit=%s"),
                            Entry, Height, bBlocked, *GetNameSafe(Hit.GetComponent()));
                    }
                    UE_LOG(LogTemp, Log, TEXT("GameplayProbe: entry=%u WMO display=%u"), Entry, Object.GetGameObjectDisplayId());
                }
                if (bCheckActivation && (Object.GetField(GameObjectField::DYNAMIC) & 1) != uint32(DynamicFlags)) continue;
                bool bExpectedSelectable = false;
                if (Step->TryGetBoolField(TEXT("selectable"), bExpectedSelectable))
                {
                    auto* Actor = C.SpawnedEntityActors.FindRef(Object.Guid).Get();
                    if (!IsValid(Actor) || Actor->IsHidden()) continue;
                    const auto* Selection = FindObjectFast<UBoxComponent>(Actor, TEXT("GameObjectSelection"));
                    if (!Selection || (Selection->GetCollisionEnabled() == ECollisionEnabled::QueryOnly) != bExpectedSelectable) continue;
                }
                bool bExpectedHighlight = false;
                if (Step->TryGetBoolField(TEXT("highlighted"), bExpectedHighlight))
                {
                    const auto* Actor = C.SpawnedEntityActors.FindRef(Object.Guid).Get();
                    const bool bHighlighted = Actor && C.HoveredGameObject.Get() == Actor && !C.HighlightedObjectMeshes.IsEmpty();
                    if (bHighlighted != bExpectedHighlight) continue;
                }
                double ExpectedLift = 0;
                if (Step->TryGetNumberField(TEXT("rootLift"), ExpectedLift))
                {
                    auto* Actor = C.SpawnedEntityActors.FindRef(Object.Guid).Get();
                    auto* Mesh = Actor ? Actor->FindComponentByClass<USkeletalMeshComponent>() : nullptr;
                    auto* Runtime = Mesh ? Cast<UWowM2AnimInstance>(Mesh->GetAnimInstance()) : nullptr;
                    const auto* Animation = Actor ? FWowCharacterBuilder::GetAnimationController(Actor) : nullptr;
                    if (!Mesh || !Mesh->GetSkeletalMeshAsset() || Mesh->GetComponentSpaceTransforms().IsEmpty()) continue;
                    const FVector Root = Mesh->GetComponentSpaceTransforms()[0].GetTranslation();
                    const FVector Rest = Mesh->GetSkeletalMeshAsset()->GetRefSkeleton().GetRefBonePose()[0].GetTranslation();
                    const double Lift = (Root.Z - Rest.Z) / FWowCoordinate::SCALE;
                    const int32 Clip = Runtime ? Runtime->GetM2AnimationId() : INDEX_NONE;
                    const bool bLive = Runtime && Animation && Animation->GetRuntimeInstance() == Runtime;
                    const double PlacementError = FVector::Distance(Mesh->GetComponentLocation(),
                        FWowCoordinate::WowToUE(Object.Movement.Position)) / FWowCoordinate::SCALE;
                    const bool bPose = bLive && FMath::Abs(Lift - ExpectedLift) < 0.05 && PlacementError < 0.03;
                    if (!bInvoked || bPose)
                        UE_LOG(LogTemp, Log, TEXT("GameplayProbe: door=%u pose=%d live=%d lift=%.4f position=%s"),
                            Entry, Clip, bLive, Lift, *FWowCoordinate::UEToWow(Mesh->GetComponentLocation()).ToString());
                    bInvoked = true;
                    const auto Row = MakeShared<FJsonObject>();
                    Row->SetNumberField(TEXT("entry"), Entry);
                    Row->SetNumberField(TEXT("clip"), Clip);
                    Row->SetNumberField(TEXT("placementErrorYards"), PlacementError);
                    Row->SetNumberField(TEXT("yards"), Lift);
                    Inspections->SetObjectField(Step->GetStringField(TEXT("label")), Row);
                    if (!bPose) continue;
                }
                bool bExpectedEscape = false;
                if (Step->TryGetBoolField(TEXT("escaping"), bExpectedEscape))
                {
                    auto* Pawn = Cast<AWowPlayerCharacter>(C.GetPawn());
                    const auto* Actor = C.SpawnedEntityActors.FindRef(Object.Guid).Get();
                    if (!Pawn || !Actor) continue;
                    const bool bEscaping = Pawn->GetCapsuleComponent()->GetMoveIgnoreComponents().ContainsByPredicate(
                        [Actor](const UPrimitiveComponent* Body) { return IsValid(Body) && Body->GetOwner() == Actor; });
                    if (bEscaping != bExpectedEscape) continue;
                    UE_LOG(LogTemp, Log, TEXT("GameplayProbe: entry=%u escaping=%d"), Entry, bEscaping);
                }
                UE_LOG(LogTemp, Log, TEXT("GameplayProbe: entry=%u guid=%llu state=%u dynamic=0x%x"), Entry, Object.Guid, State, Object.GetField(GameObjectField::DYNAMIC));
                Done=true;
                break;
            }
        }
        else if (Op==TEXT("pick_target"))
        {
            const uint64 Guid=FindEntry(C,Step->GetIntegerField(TEXT("entry")));
            const auto* Actor=C.SpawnedEntityActors.Find(Guid);
            if (Actor && IsValid(*Actor)) for (float Height : {50.f,100.f,150.f})
            {
                FVector2D Point;
                if (C.ProjectWorldLocationToScreen((*Actor)->GetActorLocation()+FVector(0,0,Height),Point))
                {
                    C.TryTargetAtScreen(Point.X,Point.Y);
                    if (C.TargetGuid==Guid) { Done=true; break; }
                }
            }
        }
        else if (Op==TEXT("approach"))
        {
            bool bWhileInCombat = false;
            Step->TryGetBoolField(TEXT("whileInCombat"), bWhileInCombat);
            const auto* Player = Handler.EntityManager.GetLocalPlayer();
            constexpr uint32 InCombat = 0x00080000u; // UNIT_FLAG_IN_COMBAT in build 12340
            if (bWhileInCombat && Player && !(Player->GetUnitFlags() & InCombat))
            {
                if (auto* Character = Cast<ACharacter>(C.GetPawn()))
                    Character->GetCharacterMovement()->StopMovementImmediately();
                Done = true;
            }
            else
            {
                const auto* Actor=C.SpawnedEntityActors.Find(C.TargetGuid);
                double Range=3; Step->TryGetNumberField(TEXT("range"),Range);
                if (Actor && IsValid(*Actor)) Done=Walk(C,(*Actor)->GetActorLocation(),Range);
            }
        }
        else if (Op==TEXT("remember_position") || Op==TEXT("assert_position_unchanged") || Op==TEXT("wait_position_changed"))
        {
            const auto* Pawn = C.GetPawn().Get();
            if (Op==TEXT("remember_position"))
            {
                double Entry = 0;
                Step->TryGetNumberField(TEXT("entry"), Entry);
                const uint64 Guid = Entry > 0 ? FindEntry(C, uint32(Entry)) : Handler.EntityManager.LocalPlayerGuid;
                const auto* Mover = Handler.EntityManager.Find(Guid);
                if (Pawn && Mover)
                {
                    SavedProbeMoverGuid = Guid;
                    SavedProbePawnPosition = Pawn->GetActorLocation();
                    SavedProbeServerPosition = Mover->Movement.Position;
                    Done = true;
                }
            }
            else if (Op==TEXT("wait_position_changed"))
            {
                const auto* Mover = Handler.EntityManager.Find(SavedProbeMoverGuid);
                if (Pawn && Mover && SavedProbePawnPosition.IsSet() && SavedProbeServerPosition.IsSet())
                {
                    const double LocalDistance = FVector::Dist2D(Pawn->GetActorLocation(), SavedProbePawnPosition.GetValue()) / FWowCoordinate::SCALE;
                    const double WorldDistance = FVector::Dist2D(Mover->Movement.Position, SavedProbeServerPosition.GetValue());
                    const double Minimum = Step->GetNumberField(TEXT("minimumYards"));
                    if (LocalDistance >= Minimum && WorldDistance >= Minimum)
                    {
                        const auto Row = MakeShared<FJsonObject>();
                        Row->SetNumberField(TEXT("localDisplacementYards"), LocalDistance);
                        Row->SetNumberField(TEXT("worldDisplacementYards"), WorldDistance);
                        Inspections->SetObjectField(Step->GetStringField(TEXT("label")), Row);
                        Done = true;
                    }
                }
            }
            else
            {
                const auto* Player = Handler.EntityManager.GetLocalPlayer();
                if (!Pawn || !Player || !SavedProbePawnPosition.IsSet() || !SavedProbeServerPosition.IsSet() ||
                    !Pawn->GetActorLocation().Equals(SavedProbePawnPosition.GetValue(), 5.0) ||
                    !Player->Movement.Position.Equals(SavedProbeServerPosition.GetValue(), 0.05))
                {
                    Failure=TEXT("Player position changed after attempted movement"); Finish(C,false); return;
                }
                Done = true;
            }
        }
        else if (Op == TEXT("wait_transport_dock"))
        {
            const auto Position = Step->GetArrayField(TEXT("position"));
            const uint32 Entry = Step->GetIntegerField(TEXT("entry"));
            if (Position.Num() == 3)
            {
                const FVector Expected(Position[0]->AsNumber(), Position[1]->AsNumber(), Position[2]->AsNumber());
                double Tolerance = .4;
                Step->TryGetNumberField(TEXT("tolerance"), Tolerance);
                double LatestPhase = MAX_uint32;
                Step->TryGetNumberField(TEXT("latestPhase"), LatestPhase);
                for (const auto& Pair : C.TransportSurfaceGuids)
                {
                    const auto* Actor = Pair.Key.Get();
                    const auto* Surface = Handler.EntityManager.FindGameObject(Pair.Value);
                    if (Actor && Surface && Surface->Entry == Entry && Surface->Movement.TransportTime <= LatestPhase
                        && FWowCoordinate::UEToWow(Actor->GetActorLocation()).Equals(Expected, Tolerance))
                    {
                        Done = true;
                        break;
                    }
                }
            }
        }
        else if (Op == TEXT("transport_pose"))
        {
            const auto* Player = Handler.EntityManager.GetLocalPlayer();
            const auto* Character = Cast<ACharacter>(C.GetPawn());
            const auto* Base = Character ? Character->GetMovementBase() : nullptr;
            if (!Player || !Character) return;
            const auto& Movement = Player->Movement;
            const uint32 Entry = Step->GetIntegerField(TEXT("entry"));
            const auto* Object = Handler.EntityManager.FindGameObject(Movement.TransportGuid);
            const bool bAttached = Object && Object->Entry == Entry && Object->IsTransportSurface()
                && Base && C.SpawnedEntityActors.FindRef(Object->Guid).Get() == Base->GetOwner()
                && Movement.TransportSeat == -1 && (Movement.MoveFlags & WowMovementFlags::ON_TRANSPORT);
            const bool bAboard = Step->GetBoolField(TEXT("aboard"));
            Done = bAboard ? bAttached : !Movement.TransportGuid && !(Movement.MoveFlags & WowMovementFlags::ON_TRANSPORT)
                && Character->GetCharacterMovement()->IsMovingOnGround();
            bool bAirborne = false;
            if (Step->TryGetBoolField(TEXT("airborne"), bAirborne))
                Done = Done && Character->GetCharacterMovement()->IsFalling() == bAirborne;
            if (Done && bAboard)
            {
                double MinimumTravel = 0, MinimumWalk = 0, MaximumDrift = -1;
                Step->TryGetNumberField(TEXT("minimumTravel"), MinimumTravel);
                Step->TryGetNumberField(TEXT("minimumWalk"), MinimumWalk);
                Step->TryGetNumberField(TEXT("maximumDrift"), MaximumDrift);
                const bool bHasSample = SavedTransportPose.IsSet() && SavedTransportPose->Guid == Movement.TransportGuid;
                const double Travel = bHasSample ? FVector::Dist(Movement.Position, SavedTransportPose->Position) : 0;
                const double Walked = bHasSample ? FVector::Dist(Movement.TransportOffset, SavedTransportPose->Offset) : 0;
                double Earliest = 0, Latest = MAX_uint32;
                Step->TryGetNumberField(TEXT("earliestPhase"), Earliest);
                Step->TryGetNumberField(TEXT("latestPhase"), Latest);
                Done = Travel >= MinimumTravel && Walked >= MinimumWalk &&
                    Object->Movement.TransportTime >= Earliest && Object->Movement.TransportTime <= Latest &&
                    (MaximumDrift < 0 || (bHasSample && Walked <= MaximumDrift));
                if (Done)
                {
                    bool bRemember = false;
                    Step->TryGetBoolField(TEXT("remember"), bRemember);
                    if (bRemember)
                        SavedTransportPose = FTransportProbePose{Movement.TransportGuid, Movement.Position, Movement.TransportOffset};
                    const auto State = MakeShared<FJsonObject>();
                    State->SetStringField(TEXT("guid"), FString::Printf(TEXT("%016llX"), Movement.TransportGuid));
                    State->SetNumberField(TEXT("entry"), Entry);
                    State->SetNumberField(TEXT("travel"), Travel);
                    State->SetNumberField(TEXT("walked"), Walked);
                    State->SetNumberField(TEXT("time"), Movement.TransportTime);
                    State->SetNumberField(TEXT("posePhase"), Object->Movement.TransportTime);
                    State->SetNumberField(TEXT("heading"), Object->Movement.Orientation);
                    double ButtonEntry = 0;
                    if (Step->TryGetNumberField(TEXT("buttonEntry"), ButtonEntry))
                    {
                        for (const auto& Pair : Handler.EntityManager.GetAll())
                        {
                            const auto* Child = Pair.Value.Get();
                            if (!Child || Child->Entry != uint32(ButtonEntry) || !Child->IsGameObject() ||
                                Child->Movement.TransportGuid != Object->Guid)
                                continue;
                            const AActor* Button = C.SpawnedEntityActors.FindRef(Child->Guid).Get();
                            if (!IsValid(Button)) continue;
                            const FVector Offset = (FWowCoordinate::UEToWow(Button->GetActorLocation()) - Object->Movement.Position)
                                .RotateAngleAxis(-FMath::RadiansToDegrees(Object->Movement.Orientation), FVector::UpVector);
                            State->SetStringField(TEXT("buttonGuid"), FString::Printf(TEXT("%016llX"), Child->Guid));
                            State->SetNumberField(TEXT("buttonEntry"), Child->Entry);
                            State->SetNumberField(TEXT("buttonFlags"), Child->GetField(GameObjectField::FLAGS));
                            State->SetNumberField(TEXT("buttonX"), Offset.X);
                            State->SetNumberField(TEXT("buttonY"), Offset.Y);
                            State->SetNumberField(TEXT("buttonZ"), Offset.Z);
                            break;
                        }
                        if (!State->HasField(TEXT("buttonGuid"))) return;
                    }
                    State->SetNumberField(TEXT("playerX"), Movement.Position.X);
                    State->SetNumberField(TEXT("playerY"), Movement.Position.Y);
                    State->SetNumberField(TEXT("localX"), Movement.TransportOffset.X);
                    State->SetNumberField(TEXT("localY"), Movement.TransportOffset.Y);
                    State->SetNumberField(TEXT("playerZ"), Movement.Position.Z);
                    State->SetNumberField(TEXT("localZ"), Movement.TransportOffset.Z);
                    Inspections->SetObjectField(Step->GetStringField(TEXT("label")), State);
                }
            }
        }
        else if (Op==TEXT("check_camera_obstacle") || Op==TEXT("walk_against_object"))
        {
            auto* Pawn = Cast<AWowPlayerCharacter>(C.GetPawn());
            if (!Pawn || !Pawn->CameraBoom || !Pawn->FollowCamera)
            {
                Failure=TEXT("Object collision needs the live player and camera"); Finish(C,false); return;
            }
            const auto* Capsule = Pawn->GetCapsuleComponent();
            const auto* Arm = Pawn->CameraBoom.Get();
            const bool Camera = Op == TEXT("check_camera_obstacle");
            const uint32 Expected = Step->GetIntegerField(TEXT("entry"));
            const double Scale = FWowCoordinate::SCALE;
            const FVector Center = Pawn->GetActorLocation();
            const FVector Feet = FWowCoordinate::UEToWow(Center - FVector::UpVector * Capsule->GetScaledCapsuleHalfHeight());
            FCollisionQueryParams Query(SCENE_QUERY_STAT(ProbeGameObjectContact),false,Pawn);
            FHitResult Hit;
            if (!bInvoked)
            {
                ObstacleWalkStart = Center;
                if (Camera)
                {
                    C.SetControlRotation(FRotator(Step->GetNumberField(TEXT("pitch")), -Step->GetNumberField(TEXT("yaw")), 0));
                    Pawn->CameraBoom->TargetArmLength = Scale * Step->GetNumberField(TEXT("arm"));
                    double Fov = 0;
                    if (Step->TryGetNumberField(TEXT("horizontalFov"), Fov) && Fov >= 5 && Fov <= 160)
                        Pawn->FollowCamera->SetFieldOfView(Fov);
                }
                bInvoked = true;
            }
            double Measured = 0;
            if (Camera)
            {
                if (Now - StepStarted < .18) return;
                const FVector Pivot = Arm->GetComponentLocation() + Arm->TargetOffset;
                const FVector Desired = Arm->GetUnfixedCameraPosition();
                const FVector Actual = Pawn->FollowCamera->GetComponentLocation();
                C.GetWorld()->SweepSingleByChannel(Hit, Pivot, Desired, FQuat::Identity, Arm->ProbeChannel,
                    FCollisionShape::MakeSphere(Arm->ProbeSize), Query);
                Measured = FVector::Distance(Pivot, Actual) / Scale;
                Done = Arm->IsCollisionFixApplied() == (Expected != 0) && !Hit.bStartPenetrating &&
                    FVector::Distance(Actual, Expected ? Hit.Location : Desired) < 3.0 &&
                    Measured >= Step->GetNumberField(TEXT("minimum")) && Measured <= Step->GetNumberField(TEXT("maximum"));
            }
            else
            {
                const auto Values = Step->GetArrayField(TEXT("position"));
                if (Values.Num() != 3) { Failure=TEXT("Expected a walk destination"); Finish(C,false); return; }
                const FVector Goal = FWowCoordinate::WowToUE(Values[0]->AsNumber(),Values[1]->AsNumber(),Values[2]->AsNumber());
                if (Now - StepStarted < Step->GetNumberField(TEXT("seconds")))
                {
                    if (Walk(C,Goal,.2f,false)) { Failure=TEXT("Crossed the expected obstacle"); Finish(C,false); }
                    return;
                }
                const FVector Direction = (Goal - Center).GetSafeNormal2D();
                const float Radius = Capsule->GetScaledCapsuleRadius();
                const float Height = Capsule->GetScaledCapsuleHalfHeight();
                C.GetWorld()->SweepSingleByChannel(Hit, Center, Center + Direction * 25, FQuat::Identity,
                    ECC_Pawn, FCollisionShape::MakeCapsule(Radius, Height - 3), Query);
                Measured = FVector::Dist2D(Center,ObstacleWalkStart) / Scale;
                Done = Hit.bBlockingHit && !Hit.bStartPenetrating &&
                    Measured >= Step->GetNumberField(TEXT("minimum")) && Measured <= Step->GetNumberField(TEXT("maximum"));
            }
            uint32 ActualEntry = 0;
            if (Hit.GetActor())
                for (const auto& Pair : C.SpawnedEntityActors)
                    if (Pair.Value.Get() == Hit.GetActor())
                    {
                        if (const auto* Object = Handler.EntityManager.FindGameObject(Pair.Key)) ActualEntry = Object->Entry;
                        break;
                    }
            Done &= Expected ? (ActualEntry == Expected) : !Hit.bBlockingHit;
            const auto Row = MakeShared<FJsonObject>();
            Row->SetStringField(TEXT("feet"), Feet.ToString());
            Row->SetStringField(TEXT("component"), GetNameSafe(Hit.GetComponent()));
            Row->SetNumberField(TEXT("entry"), ActualEntry);
            Row->SetNumberField(TEXT("yards"), Measured);
            Row->SetNumberField(TEXT("armYards"), Arm->TargetArmLength / Scale);
            Row->SetBoolField(TEXT("penetrating"), Hit.bStartPenetrating);
            Inspections->SetObjectField(Step->GetStringField(TEXT("label")), Row);
            if (Done || !Camera)
                UE_LOG(LogTemp,Log,TEXT("GameplayProbe: contact %s entry=%u travel=%.3f feet=%s hit=%s"),
                    *Step->GetStringField(TEXT("label")),ActualEntry,Measured,*Feet.ToString(),*GetNameSafe(Hit.GetComponent()));
            if (!Camera && !Done) { Failure=TEXT("Player did not stop against the expected object"); Finish(C,false); return; }
        }
        else if (Op == TEXT("inspect_pet_identity"))
        {
            const auto* Player = Handler.EntityManager.GetLocalPlayer();
            const uint64 PetGuid = Player ? Player->GetField64(UnitField::SUMMON) : 0;
            const auto* Pet = Handler.EntityManager.FindUnit(PetGuid);
            if (!Player || !Pet || !PetGuid) return;
            const uint32 PetNumber = Pet->GetField(UnitField::PETNUMBER);
            Done = Pet->Entry == uint32(Step->GetIntegerField(TEXT("entry"))) &&
                (PetNumber != 0) == Step->GetBoolField(TEXT("hasPetNumber"));
            const auto Row = MakeShared<FJsonObject>();
            Row->SetStringField(TEXT("petGuid"), FString::Printf(TEXT("%llu"), PetGuid));
            Row->SetNumberField(TEXT("petNumber"), PetNumber);
            Row->SetNumberField(TEXT("entry"), Pet->Entry);
            Inspections->SetObjectField(Step->GetStringField(TEXT("label")), Row);
        }
        else if (Op == TEXT("inspect_pet_control")) Done = InspectPetControl(C, *Step);
        else if (Op==TEXT("set_camera_pitch"))
        {
            auto View = C.GetControlRotation();
            View.Pitch = Step->GetNumberField(TEXT("pitch"));
            C.SetControlRotation(View);
            Done = true;
        }
        else if (Op==TEXT("wait_camera_distance"))
        {
            const auto* Pawn = Cast<AWowPlayerCharacter>(C.GetPawn());
            if (Pawn && Pawn->FollowCamera && Pawn->CameraBoom)
            {
                // Use the same origin as the actual boom sweep and check_camera_obstacle.
                const FVector Pivot = Pawn->CameraBoom->GetComponentLocation() + Pawn->CameraBoom->TargetOffset;
                const double Distance = FVector::Dist(Pivot, Pawn->FollowCamera->GetComponentLocation())
                    / FWowCoordinate::SCALE;
                const double Arm = Pawn->CameraBoom->TargetArmLength / FWowCoordinate::SCALE;
                bool bRestore = false;
                bool bRemember = false;
                Step->TryGetBoolField(TEXT("checkSavedArm"), bRestore);
                Step->TryGetBoolField(TEXT("rememberArm"), bRemember);
                Done = Distance >= Step->GetNumberField(TEXT("minimumYards"))
                    && Distance <= Step->GetNumberField(TEXT("maximumYards"))
                    && Arm >= Step->GetNumberField(TEXT("minimumArmYards"))
                    && Arm <= Step->GetNumberField(TEXT("maximumArmYards"))
                    && (!bRestore || (SavedProbeCameraArmYards.IsSet() && FMath::IsNearlyEqual(Arm, SavedProbeCameraArmYards.GetValue(), 0.01)));
                const double FeetZ = Pawn->GetActorLocation().Z - Pawn->GetCapsuleComponent()->GetScaledCapsuleHalfHeight();
                const double Height = (Pivot.Z - FeetZ) / FWowCoordinate::SCALE;
                const double Pitch = Pawn->FollowCamera->GetComponentRotation().Pitch;
                double Expected = 0;
                if (Step->TryGetNumberField(TEXT("minimumPivotYards"), Expected)) Done &= Height >= Expected;
                if (Step->TryGetNumberField(TEXT("maximumPivotYards"), Expected)) Done &= Height <= Expected;
                if (Step->TryGetNumberField(TEXT("expectedPitch"), Expected)) Done &= FMath::Abs(Pitch - Expected) < .1;
                const double CameraZ = Pawn->FollowCamera->GetComponentLocation().Z / FWowCoordinate::SCALE;
                if (Step->TryGetNumberField(TEXT("minCameraZ"), Expected)) Done &= CameraZ >= Expected;
                if (Step->TryGetNumberField(TEXT("maxCameraZ"), Expected)) Done &= CameraZ <= Expected;
                if (Step->TryGetNumberField(TEXT("expectedFov"), Expected)) Done &= FMath::Abs(Pawn->FollowCamera->FieldOfView - Expected) < .05;
                if (Done && bRemember) SavedProbeCameraArmYards = Arm;
                if (Done || !bInvoked)
                {
                    bInvoked = true;
                    const auto Row = MakeShared<FJsonObject>();
                    Row->SetNumberField(TEXT("distanceYards"), Distance);
                    Row->SetNumberField(TEXT("armYards"), Arm);
                    Row->SetNumberField(TEXT("feetZ"), FeetZ / FWowCoordinate::SCALE);
                    Row->SetNumberField(TEXT("cameraZ"), CameraZ);
                    Row->SetNumberField(TEXT("pivotHeightYards"), Height);
                    Row->SetNumberField(TEXT("socketOffsetZ"), Pawn->CameraBoom->SocketOffset.Z / FWowCoordinate::SCALE);
                    Row->SetNumberField(TEXT("pitch"), Pitch);
                    Row->SetNumberField(TEXT("horizontalFov"), Pawn->FollowCamera->FieldOfView);
                    if (SavedProbeCameraArmYards.IsSet())
                        Row->SetNumberField(TEXT("savedFootArmYards"), SavedProbeCameraArmYards.GetValue());
                    Inspections->SetObjectField(Step->GetStringField(TEXT("label")), Row);
                }
            }
        }
        else if (Op==TEXT("assert_position"))
        {
            const auto Values=Step->GetArrayField(TEXT("position"));
            if(Values.Num()!=3 || !C.GetPawn()) {Failure=TEXT("Invalid position assertion"); Finish(C,false); return;}
            const FVector Expected(Values[0]->AsNumber(),Values[1]->AsNumber(),Values[2]->AsNumber());
            FVector Feet=C.GetPawn()->GetActorLocation(); if(const auto* Character=Cast<ACharacter>(C.GetPawn())) Feet.Z-=Character->GetCapsuleComponent()->GetScaledCapsuleHalfHeight();
            double Tolerance=1.5; Step->TryGetNumberField(TEXT("tolerance"),Tolerance); Tolerance=FMath::Clamp(Tolerance,.01,10.);
            const auto* Player=C.ConnectionManager->PacketHandler.EntityManager.GetLocalPlayer();
            Done=Player && FVector::Distance(FWowCoordinate::UEToWow(Feet),Expected)<=Tolerance && FVector::Distance(Player->Movement.Position,Expected)<=Tolerance;
        }
        else if (Op==TEXT("inspect_hip_daggers"))
        {
            using Attachment=FWowEquipmentManager::EAttachmentPoint;
            const auto* Character=Cast<AWowPlayerCharacter>(C.GetPawn());
            const auto* Animation=Character?Character->AnimationController.Get():nullptr;
            const auto* Runtime=Animation?Animation->GetRuntimeInstance():nullptr;
            const auto Model=Animation?Animation->GetRuntimeModel():nullptr;
            const auto* Equipment=C.WorldHandEquipment.Find(Handler.EntityManager.LocalPlayerGuid);
            const auto* Self=Handler.EntityManager.GetLocalPlayer();
            const int32 ExpectedAnimation=Step->GetIntegerField(TEXT("animation"));
            if(!Runtime || !Model || !Equipment || !Self || Runtime->GetM2AnimationId()!=ExpectedAnimation) return;
            const auto* Mesh=Equipment->Mesh.Get();
            const auto* Stand=Model->AnimationTracks.FindByPredicate([](const FM2AnimationData& Clip)
            {
                return Clip.AnimationId==0 && Clip.SubAnimationId==0;
            });
            if(!Mesh || !Stand) return;
            auto State=MakeShared<FJsonObject>();
            State->SetNumberField(TEXT("animation"),Runtime->GetM2AnimationId());
            State->SetNumberField(TEXT("sheathState"),Self->GetSheathState());
            bool Valid=Self->GetSheathState()==0;
            for(int32 SlotIndex=0;SlotIndex<2;++SlotIndex)
            {
                const auto Expected=SlotIndex==0?Attachment::MainHandHip:Attachment::OffHandHip;
                const auto& Slot=Equipment->Slots[SlotIndex];
                const auto* Component=Slot.Component.Get();
                const auto* Socket=Model->Attachments.FindByPredicate([Expected](const FM2Attachment& A)
                {
                    return A.Id==static_cast<uint32>(Expected);
                });
                if(!Component || !Socket || !Stand->BoneTracks.IsValidIndex(Socket->Bone)) return;
                const auto& Keys=Stand->BoneTracks[Socket->Bone].RotValues;
                if(Keys.IsEmpty()) return;
                const FName BoneName=FWowEquipmentManager::GetAttachmentBoneName(*Model,Expected);
                const auto Actual=Mesh->GetSocketTransform(BoneName,RTS_ParentBoneSpace).GetRotation();
                const auto Authored=FWowCoordinate::ModelRotationToUE(Keys[0]);
                const double Error=FMath::RadiansToDegrees(Actual.AngularDistance(Authored));
                auto Report=MakeShared<FJsonObject>();
                Report->SetNumberField(TEXT("display"),Slot.DisplayId);
                Report->SetNumberField(TEXT("attachment"),static_cast<uint32>(Slot.Attachment));
                Report->SetStringField(TEXT("bone"),Component->GetAttachSocketName().ToString());
                Report->SetNumberField(TEXT("componentId"),Component->GetUniqueID());
                Report->SetNumberField(TEXT("socketRotationErrorDegrees"),Error);
                State->SetObjectField(SlotIndex==0?TEXT("mainHand"):TEXT("offHand"),Report);
                Valid=Valid && Slot.Attachment==Expected && Component->GetAttachSocketName()==BoneName &&
                    Component->GetRelativeLocation().Equals(FWowEquipmentManager::GetAttachmentOffset(*Model,Expected),.01) &&
                    Error<10;
            }
            Inspections->SetObjectField(Step->GetStringField(TEXT("label")),State);
            if(!Valid)
            {
                Failure=TEXT("The sheathed dagger pair did not retain its authored hip attachment poses");
                Finish(C,false); return;
            }
            Done=true;
        }
        else if (Op == TEXT("wait_player_appearance"))
        {
            // Compare replicated customization with the most recent successful local mesh build.
            const auto* Player = Handler.EntityManager.GetLocalPlayer();
            const bool bPreview = Step->GetBoolField(TEXT("preview"));
            const auto& Model = bPreview ? C.BarberPreviewAppearance : C.LocalPlayerAppearance;
            const auto& Body = Step->GetArrayField(TEXT("body"));
            const auto& Rendered = Step->GetArrayField(TEXT("rendered"));
            if (!Player || Model.Num() < 8 || Body.Num() != 5 || Rendered.Num() != 5 ||
                C.IsBarberPreviewFor(*Player) != bPreview || C.BarberPreviewAppearance.IsEmpty() == bPreview) return;
            Done = true;
            for (int32 Part = 0; Part < 5; ++Part)
            {
                const uint8 Value = Part == 4 ? Player->GetFieldByte(PlayerField::BYTES_2, 0)
                    : Player->GetFieldByte(PlayerField::BYTES, Part);
                if (Value != Body[Part]->AsNumber() || Model[Part + 3] != Rendered[Part]->AsNumber())
                    Done = false;
            }
        }
        else if (Op == TEXT("wait_sheath_mode"))
        {
            const auto* Player = Handler.EntityManager.GetLocalPlayer();
            Done = Player && Player->GetSheathState() == Step->GetIntegerField(TEXT("mode"));
        }
        else if (Op == TEXT("observe_weapon_enchant"))
        {
            const auto* Player = Handler.EntityManager.GetLocalPlayer();
            APawn* Pawn = C.GetPawn();
            const auto* Equipment = Player ? C.WorldHandEquipment.Find(Player->Guid) : nullptr;
            if (!Pawn || !Equipment || Player->GetSheathState() != 1) return;
            const auto& Slot = Equipment->Slots[0];
            const auto& Visual = Equipment->Visuals[0];
            const auto* Weapon = Slot.Component.Get();
            if (!Weapon || !Weapon->IsVisible() || Slot.Attachment != FWowEquipmentManager::EAttachmentPoint::RightHand) return;

            const uint32 ExpectedVisual = Step->GetIntegerField(TEXT("visual"));
            const FName ModelPath(*Step->GetStringField(TEXT("model")));
            int32 Attached = 0;
            int32 Particles = 0;
            int32 Geometry = 0;
            for (const USceneComponent* Child : Weapon->GetAttachChildren())
            {
                const auto* Effect = Cast<UWowM2EmitterComponent>(Child);
                if (!Effect || !Effect->ComponentHasTag(ModelPath)) continue;
                ++Attached;
                Particles += Effect->GetParticleCount();
                Geometry += Effect->GetGeometryCount();
            }
            if (Visual.Id != ExpectedVisual) return;
            if (ExpectedVisual)
            {
                if (Visual.Weapon.Get() != Weapon || Visual.Effects.Num() != Attached || !Attached || Particles + Geometry == 0) return;
            }
            else if (!Visual.Effects.IsEmpty() || Attached)
                return;

            bool bFrame = false;
            Step->TryGetBoolField(TEXT("frame"), bFrame);
            if (bFrame)
            {
                if (!SideCamera.IsValid()) SideCamera = C.GetWorld()->SpawnActor<ACameraActor>();
                if (!SideCamera.IsValid()) return;
                SideTarget.Reset();
                const FVector Focus = Weapon->Bounds.Origin + FVector(0, 0, 28);
                const FVector Offset = Pawn->GetActorRightVector() * 180
                    + Pawn->GetActorForwardVector() * 85 + FVector(0, 0, 36);
                SideCamera->GetCameraComponent()->SetConstraintAspectRatio(false);
                SideCamera->GetCameraComponent()->SetFieldOfView(66);
                SideCamera->SetActorLocationAndRotation(Focus + Offset, (-Offset).Rotation());
                C.SetViewTarget(SideCamera.Get());
            }
            if (!SideCamera.IsValid() || C.GetViewTarget() != SideCamera.Get()) return;
            FString PreviousLabel;
            if (Step->TryGetStringField(TEXT("sameWeaponAndCameraAs"), PreviousLabel))
            {
                const auto Previous = Inspections->GetObjectField(PreviousLabel);
                if (!Previous || Previous->GetNumberField(TEXT("weaponComponent")) != Weapon->GetUniqueID()
                    || Previous->GetStringField(TEXT("cameraPosition")) != SideCamera->GetActorLocation().ToString()
                    || Previous->GetStringField(TEXT("cameraRotation")) != SideCamera->GetActorRotation().ToString())
                {
                    Failure = TEXT("The weapon or camera changed between enchant captures");
                    Finish(C, false);
                    return;
                }
            }
            const auto State = MakeShared<FJsonObject>();
            State->SetNumberField(TEXT("weaponComponent"), Weapon->GetUniqueID());
            State->SetNumberField(TEXT("attachment"), static_cast<uint32>(Slot.Attachment));
            State->SetNumberField(TEXT("visual"), Visual.Id);
            State->SetNumberField(TEXT("attached"), Attached);
            State->SetNumberField(TEXT("particles"), Particles);
            State->SetNumberField(TEXT("geometry"), Geometry);
            State->SetStringField(TEXT("cameraPosition"), SideCamera->GetActorLocation().ToString());
            State->SetStringField(TEXT("cameraRotation"), SideCamera->GetActorRotation().ToString());
            Inspections->SetObjectField(Step->GetStringField(TEXT("label")), State);
            Done = true;
        }
        else if (Op==TEXT("walk"))
        {
            const auto Values=Step->GetArrayField(TEXT("position"));
            bool Direct=false; Step->TryGetBoolField(TEXT("direct"),Direct);
            double Range=1.5;
            Step->TryGetNumberField(TEXT("range"),Range);
            // A portal can transfer the player before the approach point is reached.
            // Stop driving toward coordinates on the old map as soon as the server transfers us.
            uint32 Destination = 0;
            const bool bEnterMap = Step->TryGetNumberField(TEXT("enterMap"), Destination);
            if (bEnterMap && Handler.CurrentMapId == Destination)
            {
                if (auto* Player = Cast<ACharacter>(C.GetPawn()))
                    Player->GetCharacterMovement()->StopMovementImmediately();
                Done = true;
            }
            else Done=Walk(C,FWowCoordinate::WowToUE(Values[0]->AsNumber(),Values[1]->AsNumber(),Values[2]->AsNumber()),
                FMath::Clamp(static_cast<float>(Range),.2f,5.f),!Direct) && !bEnterMap;
        }
        else if (Op==TEXT("survey"))
        {
            const auto Min=Step->GetArrayField(TEXT("min")), Max=Step->GetArrayField(TEXT("max"));
            const double Spacing=Step->GetNumberField(TEXT("spacing"));
            if (Spacing<.25 || Min.Num()!=3 || Max.Num()!=3 || Max[0]->AsNumber()-Min[0]->AsNumber()>100 || Max[1]->AsNumber()-Min[1]->AsNumber()>100)
            { Failure=TEXT("Invalid bounded floor survey"); Finish(C,false); return; }
            const double Width=Max[0]->AsNumber()-Min[0]->AsNumber(), Height=Max[1]->AsNumber()-Min[1]->AsNumber();
            if (Width<0 || Height<0 || (Width/Spacing+1)*(Height/Spacing+1)>4096)
            { Failure=TEXT("Floor survey exceeds the sample budget"); Finish(C,false); return; }
            TArray<TSharedPtr<FJsonValue>> Points;
            for (double X=Min[0]->AsNumber(); X<=Max[0]->AsNumber(); X+=Spacing)
                for (double Y=Min[1]->AsNumber(); Y<=Max[1]->AsNumber(); Y+=Spacing)
                {
                    FHitResult Hit;
                    const FVector Feet=FWowCoordinate::WowToUE(X,Y,Min[2]->AsNumber());
                    if (!FWowWorldCollision::FindFloor(C.GetWorld(),Feet,C.GetPawn(),Hit,(Max[2]->AsNumber()-Min[2]->AsNumber())*100,500,35,88)) continue;
                    const auto Point=MakeShared<FJsonObject>();
                    Point->SetNumberField(TEXT("x"),X); Point->SetNumberField(TEXT("y"),Y); Point->SetNumberField(TEXT("z"),Hit.ImpactPoint.Z/100);
                    Point->SetStringField(TEXT("surface"),GetNameSafe(Hit.GetComponent()));
                    Point->SetNumberField(TEXT("normalZ"),Hit.ImpactNormal.Z);
                    FCollisionQueryParams Query(SCENE_QUERY_STAT(ProbeSurvey),false,C.GetPawn());
                    const FVector Center = FWowWorldCollision::CapsuleCenterOnFloor(Hit, 35, 88);
                    const bool Blocked=C.GetWorld()->OverlapBlockingTestByChannel(Center,FQuat::Identity,ECC_Pawn,FCollisionShape::MakeCapsule(35,88),Query);
                    Point->SetBoolField(TEXT("blocked"),Blocked);
                    Points.Add(MakeShared<FJsonValueObject>(Point));
                }
            const auto Report=MakeShared<FJsonObject>(); Report->SetArrayField(TEXT("points"),Points);
            FString Text; FJsonSerializer::Serialize(Report,TJsonWriterFactory<>::Create(&Text));
            Done=FFileHelper::SaveStringToFile(Text,*(Output/(Step->GetStringField(TEXT("name"))+TEXT(".json"))));
        }
        else if (Op==TEXT("interact")) { C.InteractWithTarget(); Done=true; }
        else if (Op == TEXT("inspect_unit_overhead"))
        {
            const uint32 Entry = Step->GetIntegerField(TEXT("entry"));
            const uint64 Guid = FindEntry(C, Entry);
            const auto* Info = C.UnitOverheads.Find(Guid);
            const auto* Marker = Info ? Info->Marker.Get() : nullptr;
            const bool Visible = Marker && Marker->IsVisible() && Marker->GetStaticMesh();
            const FString Model = Visible ? Info->MarkerModel.ToString() : FString();
            const FString Expected = Step->GetStringField(TEXT("marker"));
            const bool Show = Step->GetBoolField(TEXT("showName"));
            const bool Painted = Info && Info->LastNamePaint && GFrameCounter - Info->LastNamePaint <= 2;
            Done = Info && Info->ShowName == Show && Painted == Show && Model == Expected;
            FString Subtitle;
            if (Done && Step->TryGetStringField(TEXT("subtitle"), Subtitle))
                Done = Info->Subtitle.ToString() == Subtitle;
            if (Done)
            {
                auto State = MakeShared<FJsonObject>();
                State->SetStringField(TEXT("name"), Info->Name.ToString());
                State->SetStringField(TEXT("subtitle"), Info->Subtitle.ToString());
                State->SetBoolField(TEXT("nameVisible"), Info->ShowName);
                State->SetBoolField(TEXT("painted"), Painted);
                if (Painted)
                {
                    const auto& Rect = Info->NamePixelRect;
                    State->SetArrayField(TEXT("namePixelRect"), {MakeShared<FJsonValueNumber>(Rect.X), MakeShared<FJsonValueNumber>(Rect.Y),
                        MakeShared<FJsonValueNumber>(Rect.Z), MakeShared<FJsonValueNumber>(Rect.W)});
                }
                State->SetNumberField(TEXT("status"), Handler.QuestGiverStatuses.FindRef(Guid));
                State->SetStringField(TEXT("model"), Model);
                State->SetNumberField(TEXT("markerPeriod"), Info->MarkerPeriod);
                const auto* Entity = Handler.EntityManager.Find(Guid);
                const auto* Actor = C.SpawnedEntityActors.FindRef(Guid).Get();
                const auto* Body = Actor ? Actor->FindComponentByClass<USkeletalMeshComponent>() : nullptr;
                if (Entity && Body && Info->Selection.IsValid())
                {
                    State->SetNumberField(TEXT("display"), Entity->GetDisplayId());
                    State->SetNumberField(TEXT("level"), Entity->GetLevel());
                    State->SetNumberField(TEXT("family"), Handler.CreatureFamilies.FindRef(Entity->Entry));
                    State->SetNumberField(TEXT("serverScale"), Entity->Scale);
                    State->SetNumberField(TEXT("renderedScale"), Body->GetComponentScale().Z);
                    State->SetNumberField(TEXT("heightYards"), Info->Selection->GetScaledBoxExtent().Z * 2 / FWowCoordinate::SCALE);
                    double ExpectedScale=0;
                    if(Step->TryGetNumberField(TEXT("expectedRenderedScale"),ExpectedScale) &&
                        !FMath::IsNearlyEqual(Body->GetComponentScale().Z,ExpectedScale,0.0001))
                    {
                        Failure=FString::Printf(TEXT("Creature %u scale %.6f differs from expected %.6f"),Entry,Body->GetComponentScale().Z,ExpectedScale);
                        Finish(C,false); return;
                    }
                }
                Inspections->SetObjectField(Step->GetStringField(TEXT("label")), State);
            }
        }
        else if(Op==TEXT("inspect_target_model"))
        {
            const auto* Unit=Handler.EntityManager.FindUnit(C.TargetGuid);
            uint32 Display=Unit ? Unit->GetDisplayId() : 0;
            Step->TryGetNumberField(TEXT("display"),Display);
            Done=Unit && Display && C.ConfigureNpcCapture(Display,C.TargetGuid);
            const TArray<TSharedPtr<FJsonValue>>* MeshReferences=nullptr;
            if (Done && Step->TryGetArrayField(TEXT("referenceMeshes"),MeshReferences))
            {
                const auto* Controller = FWowCharacterBuilder::GetAnimationController(C.SpawnedEntityActors.FindRef(C.TargetGuid));
                const auto Model = Controller ? Controller->GetRuntimeModel() : nullptr;
                const auto* Mesh = Controller ? Controller->GetModelMesh() : nullptr;
                Done = Model && Mesh && Mesh->GetSkeletalMeshAsset() && Mesh->IsVisible() &&
                    MeshReferences->ContainsByPredicate([&](const TSharedPtr<FJsonValue>& Ref) {
                        const auto& Fields = Ref->AsObject();
                        return Fields && Fields->GetIntegerField(TEXT("display")) == Display &&
                            Fields->GetIntegerField(TEXT("bones")) == Model->Bones.Num() &&
                            Fields->GetIntegerField(TEXT("vertices")) == Model->Vertices.Num();
                    });
                if (Done)
                {
                    auto State = MakeShared<FJsonObject>();
                    State->SetNumberField(TEXT("display"),Display);
                    State->SetNumberField(TEXT("m2Bones"),Model->Bones.Num());
                    State->SetNumberField(TEXT("m2Vertices"),Model->Vertices.Num());
                    State->SetStringField(TEXT("guid"),LexToString(C.TargetGuid));
                    Inspections->SetObjectField(Step->GetStringField(TEXT("label")),State);
                }
            }
            if(Done) C.LogNpcCapture();
        }
        else if (Op == TEXT("view_depth_snapshot"))
        {
            int32 Width = 0, Height = 0;
            C.GetViewportSize(Width, Height);
            const FVector2D Center(Width * .5, Height * .5);
            bool bCenter = false;
            Step->TryGetBoolField(TEXT("center"), bCenter);
            FVector2D Pointer = bCenter ? Center : C.GameplayProbePointer.Get(Center);
            double X, Y;
            if (Step->TryGetNumberField(TEXT("x"), X) && Step->TryGetNumberField(TEXT("y"), Y))
                Pointer = FVector2D(FMath::Clamp(X, 0., 1.) * Width, FMath::Clamp(Y, 0., 1.) * Height);
            bool bCompareLighting = false;
            Step->TryGetBoolField(TEXT("compareLighting"), bCompareLighting);
            bool bApplyCameraOcclusion = false;
            Step->TryGetBoolField(TEXT("applyCameraOcclusion"), bApplyCameraOcclusion);
            TMap<const AActor*, FString> Entities;
            for (const auto& Pair : C.SpawnedEntityActors)
                if (const auto* Entity = Handler.EntityManager.Find(Pair.Key); Entity && IsValid(Pair.Value))
                    Entities.Add(Pair.Value.Get(), FString::Printf(TEXT("guid=%llu entry=%u"), Pair.Key, Entity->Entry));
            if (const auto Report = FWowViewDepthSnapshot::Capture(C, Pointer, Entities, bCompareLighting, bApplyCameraOcclusion))
            {
                const uint64 PickedGuid = C.GetWorldUnitAtScreen(Pointer.X, Pointer.Y);
                const auto* Picked = Handler.EntityManager.Find(PickedGuid);
                const uint32 PickedEntry = Picked ? Picked->Entry : 0;
                Report->SetStringField(TEXT("pickedGuid"), LexToString(PickedGuid));
                Report->SetNumberField(TEXT("pickedEntry"), PickedEntry);
                FString Text;
                FJsonSerializer::Serialize(Report.ToSharedRef(), TJsonWriterFactory<>::Create(&Text));
                Done = FFileHelper::SaveStringToFile(Text, *(Output / (Step->GetStringField(TEXT("name")) + TEXT(".json"))));
                const bool bObservedOccluder = !Report->GetArrayField(TEXT("cameraHiddenParts")).IsEmpty();
                bool bExpectedOccluder = false;
                double MinimumDepth = 0., ExpectedEntry = 0.;
                if ((Step->TryGetBoolField(TEXT("expectCameraOccluder"), bExpectedOccluder) &&
                        bExpectedOccluder != bObservedOccluder)
                    || (Step->TryGetNumberField(TEXT("minimumDepthCm"), MinimumDepth) &&
                        Report->GetNumberField(TEXT("sceneDepthCm")) < MinimumDepth)
                    || (Step->TryGetNumberField(TEXT("expectPickEntry"), ExpectedEntry) && PickedEntry != ExpectedEntry))
                {
                    Failure = FString::Printf(TEXT("Camera visibility or world pick differs from %s"), *Step->GetStringField(TEXT("name")));
                    Finish(C, false);
                    return;
                }
            }
        }
#if !UE_BUILD_SHIPPING
        else if (Op == TEXT("inspect_spell_depth") || Op == TEXT("sample_spell_alpha"))
            Done = InspectSpellVisual(C, Step, Op, Now);
#endif
        else if (Op == TEXT("frame_camera_target"))
            Done = FrameCameraTarget(C, Step);
        else if(Op==TEXT("wait_spell_missile"))
        {
            const uint32 Spell=Step->GetIntegerField(TEXT("spell")),Entry=Step->GetIntegerField(TEXT("targetEntry"));
            for(TActorIterator<AWowSpellMissile> It(C.GetWorld());It;++It)
            {
                auto* Missile=*It; const auto* Target=Handler.EntityManager.Find(Missile->GetTargetGuid());
                bool Reflected=false; Step->TryGetBoolField(TEXT("reflected"),Reflected);
                const bool Owner=Reflected?Missile->GetTargetGuid()==Handler.EntityManager.LocalPlayerGuid && Missile->GetCasterGuid()!=Handler.EntityManager.LocalPlayerGuid:Missile->GetCasterGuid()==Handler.EntityManager.LocalPlayerGuid;
                if(!Missile->IsFlying() || Missile->GetSpellId()!=Spell || !Owner || !Target || Target->Entry!=Entry) continue;
                if(!Reflected && C.TargetGuid==Missile->GetTargetGuid()) {Failure=TEXT("Projectile probe requires selection to have changed"); Finish(C,false); return;}
                const auto State=MakeShared<FJsonObject>(); State->SetStringField(TEXT("targetGuid"),FString::Printf(TEXT("%llu"),Missile->GetTargetGuid()));
                State->SetStringField(TEXT("selectedGuid"),FString::Printf(TEXT("%llu"),C.TargetGuid)); State->SetNumberField(TEXT("spell"),Spell);
                State->SetNumberField(TEXT("travelSeconds"),Missile->GetTravelTime()); Inspections->SetObjectField(Reflected?TEXT("spellReturn"):TEXT("spellMissile"),State); Done=true; break;
            }
        }
        else if(Op==TEXT("place_ground_spell"))
        {
            FVector Position=FVector::ZeroVector; if(auto* Actor=C.SpellActor(C.TargetGuid)) Position=FWowCoordinate::UEToWow(C.SpellAttachment(Actor,19)); else if(const auto* Player=Handler.EntityManager.GetLocalPlayer()) Position=Player->Movement.Position;
            Done=Connection->PlaceGroundSpell(Position);
        }
        else if(Op==TEXT("wait_spell_effect") || Op==TEXT("wait_no_spell_effect"))
        {
            const uint32 Spell=Step->GetIntegerField(TEXT("spell")); const FString Phase=Step->GetStringField(TEXT("phase"));
            const FName SpellTag(*FString::Printf(TEXT("spell:%u"),Spell)),PhaseTag(*FString::Printf(TEXT("phase:%s"),*Phase));
            uint32 Entry = 0;
            Step->TryGetNumberField(TEXT("entry"), Entry);
            const uint64 Guid = Entry ? FindEntry(C, Entry) : 0;
            const auto* Unit = Guid ? Handler.EntityManager.FindUnit(Guid) : nullptr;
            const auto* TargetActor = Guid ? C.SpellActor(Guid) : nullptr;
            bool RequireAura = false;
            Step->TryGetBoolField(TEXT("requireAura"), RequireAura);
            const bool HasAura = Unit && Unit->Auras.ContainsByPredicate([Spell](const FAuraInfo& Aura) {
                return Aura.bActive && Aura.SpellId == Spell;
            });
            int32 Components=0,Particles=0,Geometry=0; TArray<TSharedPtr<FJsonValue>> Models,Ids;
            for(TActorIterator<AActor> It(C.GetWorld());It;++It)
            {
                if (Entry && *It != TargetActor && *It != C.SpellImpactOwner.Get()) continue;
                TInlineComponentArray<UWowM2EmitterComponent*> Effects(*It);
                for(auto* Effect:Effects) if(Effect->ComponentHasTag(SpellTag) && Effect->ComponentHasTag(PhaseTag))
                {
                    if (Entry && *It != TargetActor &&
                        !C.SpellImpactEffects.ContainsByPredicate([Effect,TargetActor](const auto& Impact)
                        {
                            return TargetActor && Impact.Component.Get() == Effect && Impact.Target.Get() == TargetActor &&
                                (Impact.bWorldSpace || (Effect->GetAttachParent() && Effect->GetAttachParent()->GetOwner() == TargetActor));
                        }))
                        continue;
                    if(Effect->GetParticleCount()==0 && (!Effect->IsEmitting() || Effect->GetGeometryCount()==0)) continue;
                    ++Components; Particles+=Effect->GetParticleCount(); Geometry+=Effect->GetGeometryCount(); Ids.Add(MakeShared<FJsonValueNumber>(Effect->GetUniqueID()));
                    if(Effect->ComponentTags.Num()) Models.Add(MakeShared<FJsonValueString>(Effect->ComponentTags[0].ToString()));
                }
            }
            double Minimum=1; Step->TryGetNumberField(TEXT("minComponents"),Minimum);
            double MinParticles=0,MinGeometry=0; Step->TryGetNumberField(TEXT("minParticles"),MinParticles); Step->TryGetNumberField(TEXT("minGeometry"),MinGeometry);
            const bool ExpectedEffect = Op==TEXT("wait_no_spell_effect") ? Components==0 : Components>=Minimum && Particles>=MinParticles && Geometry>=MinGeometry;
            Done = ExpectedEffect && (!Entry || TargetActor) && (!RequireAura || HasAura);
            if (Done)
            {
                const auto Row = MakeShared<FJsonObject>();
                Row->SetNumberField(TEXT("components"), Components);
                Row->SetNumberField(TEXT("particles"), Particles);
                Row->SetNumberField(TEXT("geometryPasses"), Geometry);
                Row->SetArrayField(TEXT("models"), Models);
                Row->SetArrayField(TEXT("ids"), Ids);
                if (Unit)
                {
                    Row->SetBoolField(TEXT("serverAuraActive"), HasAura);
                    if (const auto* Viewer = Handler.EntityManager.GetLocalPlayer())
                        Row->SetNumberField(TEXT("viewerAuraVision"), Viewer->GetFieldByte(PlayerField::FIELD_BYTES2, 3));
                }
                FString Label;
                Step->TryGetStringField(TEXT("label"),Label);
                Inspections->SetObjectField(FString::Printf(TEXT("effect:%u:%s:%s"),Spell,*Phase,*Label),Row);
            }
        }
        else if(Op==TEXT("wait_cast_particles"))
        {
            const auto* State=C.AuthoredCastEffects.Find(Handler.EntityManager.LocalPlayerGuid);
            if(State && State->Spell==uint32(Step->GetIntegerField(TEXT("spell"))))
            {
                int32 Count=0,Particles=0; TArray<TSharedPtr<FJsonValue>> Rows;
                double MinimumTextures=0; Step->TryGetNumberField(TEXT("minTextures"),MinimumTextures); bool TexturesValid=true;
                for(const auto& Weak:State->Components) if(auto* Effect=Weak.Get())
                {
                    ++Count; Particles+=Effect->GetParticleCount(); const auto Row=MakeShared<FJsonObject>(); Row->SetStringField(TEXT("bone"),Effect->GetAttachSocketName().ToString());
                    Row->SetNumberField(TEXT("emitters"),Effect->GetEmitterCount()); Row->SetNumberField(TEXT("particles"),Effect->GetParticleCount());
                    Row->SetNumberField(TEXT("renderCpuMs"),Effect->GetRenderMilliseconds());
                    Row->SetStringField(TEXT("location"),Effect->GetComponentLocation().ToString());
                    TArray<USceneComponent*> Children; Effect->GetChildrenComponents(false,Children);
                    for(auto* Child:Children) if(auto* Mesh=Cast<UProceduralMeshComponent>(Child))
                    {
                        TSet<UTexture*> UniqueTextures;
                        for(int32 I=0;I<Mesh->GetNumMaterials();++I) if(auto* Material=Mesh->GetMaterial(I))
                        {
                            UTexture* Texture=nullptr; if(Material->GetTextureParameterValue(FMaterialParameterInfo(TEXT("ParticleTexture")),Texture) && Texture) UniqueTextures.Add(Texture);
                        }
                        Row->SetNumberField(TEXT("distinctTextures"),UniqueTextures.Num()); TexturesValid&=UniqueTextures.Num()>=MinimumTextures;
                        Row->SetBoolField(TEXT("visible"),Mesh->IsVisible() && !Mesh->bHiddenInGame);
                        Row->SetBoolField(TEXT("rendered"),Mesh->WasRecentlyRendered(.5f));
                        Row->SetStringField(TEXT("bounds"),Mesh->Bounds.ToString());
                        if(auto* Material=Mesh->GetMaterial(0))
                        {
                            Row->SetStringField(TEXT("material"),Material->GetPathName()); UTexture* Texture=nullptr;
                            if(Material->GetTextureParameterValue(FMaterialParameterInfo(TEXT("ParticleTexture")),Texture) && Texture) Row->SetStringField(TEXT("texture"),Texture->GetPathName());
                        }
                        if(const auto* Section=Mesh->GetProcMeshSection(0); Section && Section->ProcVertexBuffer.Num())
                        {
                            const auto& Vertex=Section->ProcVertexBuffer[0];
                            Row->SetStringField(TEXT("vertex"),Mesh->GetComponentTransform().TransformPosition(FVector(Vertex.Position)).ToString());
                            Row->SetStringField(TEXT("color"),Vertex.Color.ToString());
                            Row->SetStringField(TEXT("uv"),Vertex.UV0.ToString());
                        }
                    }
                    if(Effect->ComponentTags.Num()) Row->SetStringField(TEXT("model"),Effect->ComponentTags[0].ToString()); Rows.Add(MakeShared<FJsonValueObject>(Row));
                }
                double Minimum=12; Step->TryGetNumberField(TEXT("minParticles"),Minimum);
                if(Count>=2 && Particles>=Minimum && TexturesValid) {Inspections->SetArrayField(TEXT("castParticles"),Rows); Done=true;}
            }
        }
        else if(Op==TEXT("particle_debug_material"))
        {
            FString Mode; Step->TryGetStringField(TEXT("mode"),Mode);
            if(const auto* State=C.AuthoredCastEffects.Find(Handler.EntityManager.LocalPlayerGuid))
                for(const auto& Weak:State->Components) if(auto* Effect=Weak.Get())
                {
                    TArray<USceneComponent*> Children; Effect->GetChildrenComponents(false,Children);
                    for(auto* Child:Children) if(auto* Mesh=Cast<UProceduralMeshComponent>(Child))
                        for(int32 I=0;I<Mesh->GetNumMaterials();++I)
                        {
                            if(Mode==TEXT("white"))
                            {
                                if(auto* Material=Cast<UMaterialInstanceDynamic>(Mesh->GetMaterial(I)))
                                {Material->SetTextureParameterValue(TEXT("ParticleTexture"),LoadObject<UTexture>(nullptr,TEXT("/Engine/EngineResources/WhiteSquareTexture"))); Material->SetScalarParameterValue(TEXT("IgnoreAlpha"),1);}
                            }
                            else Mesh->SetMaterial(I,LoadObject<UMaterialInterface>(nullptr,TEXT("/Engine/BasicShapes/BasicShapeMaterial")));
                        }
                }
            Done=true;
        }
        else if(Op==TEXT("wait_no_cast_particles"))
        {
            if(APawn* Pawn=C.GetPawn())
            {
                TArray<UWowM2EmitterComponent*> Components; Pawn->GetComponents(Components);
                Done=!C.AuthoredCastEffects.Contains(Handler.EntityManager.LocalPlayerGuid) && !Components.ContainsByPredicate([](const auto* Effect){return IsValid(Effect);});
            }
        }
        else if (Op==TEXT("start_melee")) { C.StartAutoAttack(); Done=C.bIsAutoAttacking; }
        else if(Op==TEXT("offline_melee_variations"))
        {
            auto* Player=Cast<AWowPlayerCharacter>(C.GetPawn());
            auto* Runtime=Player && Player->AnimationController?Player->AnimationController->GetRuntimeInstance():nullptr;
            const auto* Self=Handler.EntityManager.GetLocalPlayer();
            const auto* Victim=Handler.EntityManager.Find(C.TargetGuid);
            if(!Runtime || !Self || !Victim || Victim->GetHealth()<=0)
            {Failure=TEXT("Offline swing replay requires a rendered player and living target"); Finish(C,false); return;}
            const uint32 Weapon=Self->GetField(PlayerField::VISIBLE_ITEM_BASE+PlayerField::EQUIPMENT_SLOT_MAINHAND*2);
            const int32 Expected=FDbcStore::Get().ItemUi().MeleeSequences(Weapon).Attack;
            if(Expected!=17 && Expected!=18 && Expected!=19)
            {Failure=TEXT("Offline swing replay requires a real equipped melee weapon"); Finish(C,false); return;}
            if(!bInvoked)
            {
                Runtime->SetM2VariationSeed(1234); SwingCount=0; NextSwingAt=0; bSampleSwing=false;
                SwingVariations.Reset(); SwingSamples.Reset(); SwingCapture.Empty(); bInvoked=true;
            }
            if(!SwingCapture.IsEmpty())
            {
                if(IFileManager::Get().FileSize(*SwingCapture)<=0) return;
                SwingCapture.Empty();
            }
            if(bSampleSwing && Runtime->GetM2AnimationId()==Expected && Runtime->GetM2Time()>=Runtime->GetM2Duration()*.35f)
            {
                const int32 Variation=Runtime->GetM2VariationId();
                const auto Row=MakeShared<FJsonObject>(); Row->SetNumberField(TEXT("swing"),SwingCount);
                Row->SetNumberField(TEXT("weapon"),Weapon); Row->SetNumberField(TEXT("clip"),Expected);
                Row->SetNumberField(TEXT("variation"),Variation); Row->SetNumberField(TEXT("seconds"),Runtime->GetM2Time());
                Row->SetNumberField(TEXT("duration"),Runtime->GetM2Duration());
                SwingSamples.Add(MakeShared<FJsonValueObject>(Row));
                if(!SwingVariations.Contains(Variation))
                {
                    SwingCapture=Output/FString::Printf(TEXT("07-attack-variation-%d.png"),Variation);
                    FScreenshotRequest::RequestScreenshot(SwingCapture,true,false);
                    SwingVariations.Add(Variation);
                }
                bSampleSwing=false;
            }
            if(!bSampleSwing && Now>=NextSwingAt && SwingCapture.IsEmpty())
            {
                const int32 Limit=FMath::Clamp(Step->GetIntegerField(TEXT("swings")),2,32);
                if(SwingCount>=Limit)
                {
                    Inspections->SetArrayField(TEXT("meleeSwings"),SwingSamples);
                    Inspections->SetNumberField(TEXT("meleeVariationCount"),SwingVariations.Num());
                    if(SwingVariations.Num()<2) {Failure=TEXT("Repeated offline swings never chose a second original M2 variation"); Finish(C,false); return;}
                    Done=true;
                }
                else
                {
                    Handler.OnAttackerStateUpdate.Broadcast(Self->Guid,C.TargetGuid,0,1);
                    if(Runtime->GetM2AnimationId()!=Expected) {Failure=TEXT("Combat handler chose a different equipped-weapon animation"); Finish(C,false); return;}
                    ++SwingCount; bSampleSwing=true; NextSwingAt=Now+Runtime->GetM2Duration()+.15;
                }
            }
        }
#if !UE_BUILD_SHIPPING
        else if (Op == TEXT("seed_mount_hover"))
        {
            const auto* Rider = Cast<AWowPlayerCharacter>(C.GetPawn());
            const auto* Mount = C.MountedActors.Find(Handler.EntityManager.LocalPlayerGuid);
            auto* Animation = Mount ? FWowCharacterBuilder::GetAnimationController(Mount->Actor.Get()) : nullptr;
            auto* Runtime = Animation ? Animation->GetRuntimeInstance() : nullptr;
            double Seed = 0;
            if (!Step->TryGetNumberField(TEXT("seed"), Seed) || !FMath::IsFinite(Seed) ||
                Seed < 0 || Seed > MAX_int32 || Seed != FMath::FloorToDouble(Seed))
            {
                Failure = TEXT("seed_mount_hover requires a nonnegative integer seed");
                Finish(C, false);
                return;
            }
            if (Runtime && Rider && Rider->IsLocallyControlled() && !Rider->IsPlayerFlying())
            {
                Runtime->SetM2MountHoverSeed(int32(Seed));
                Done = true;
            }
        }
#endif
        else if (Op==TEXT("wait_unit_animation"))
        {
            const FString Unit=Step->GetStringField(TEXT("unit"));
            const bool bMount = Unit == TEXT("mount");
            const uint64 Guid=Unit==TEXT("player") || bMount ? Handler.EntityManager.LocalPlayerGuid : C.TargetGuid;
            const auto* Mount = bMount ? C.MountedActors.Find(Guid) : nullptr;
            AActor* Actor=bMount ? (Mount ? Mount->Actor.Get() : nullptr) : C.SpellActor(Guid);
            if (!Actor) return;
            const auto* Player=Cast<AWowPlayerCharacter>(Actor);
            auto* Animation=Player ? Player->AnimationController.Get() : FWowCharacterBuilder::GetAnimationController(Actor);
            const auto* Runtime=Animation ? Animation->GetRuntimeInstance() : nullptr;
            double Progress=0; Step->TryGetNumberField(TEXT("progress"),Progress);
            const auto* Entity=Handler.EntityManager.Find(Guid);
            Done=Entity && Runtime && Runtime->GetM2AnimationId()==Step->GetIntegerField(TEXT("id")) &&
                Runtime->GetM2Time()>=Runtime->GetM2Duration()*Progress;
            double ExpectedVariation = 0;
            if (Done && Step->TryGetNumberField(TEXT("variation"), ExpectedVariation))
                Done = Runtime->GetM2VariationId() == ExpectedVariation;
            double MaxProgress;
            if (Done && Step->TryGetNumberField(TEXT("maxProgress"), MaxProgress))
                Done = Runtime->GetM2Time() <= Runtime->GetM2Duration() * MaxProgress;
            if (Done)
            {
                const auto Row=MakeShared<FJsonObject>();
                Row->SetStringField(TEXT("unit"),Unit); Row->SetNumberField(TEXT("health"),Entity->GetHealth());
                Row->SetNumberField(TEXT("clip"),Runtime->GetM2AnimationId());
                Row->SetNumberField(TEXT("variation"),Runtime->GetM2VariationId());
                Row->SetNumberField(TEXT("seconds"),Runtime->GetM2Time()); Row->SetNumberField(TEXT("duration"),Runtime->GetM2Duration());
                if (Mount)
                {
                    if (const auto* Rider = Cast<ACharacter>(C.GetPawn()))
                        Row->SetNumberField(TEXT("feetZ"), Rider->GetCharacterMovement()->GetActorFeetLocation().Z / FWowCoordinate::SCALE);
                    Row->SetNumberField(TEXT("mountZ"), Actor->GetActorLocation().Z / FWowCoordinate::SCALE);
                }
                if (Player) Row->SetBoolField(TEXT("grounded"),Player->GetCharacterMovement()->IsMovingOnGround());
                Inspections->SetObjectField(FString::Printf(TEXT("animation:%d"),Index),Row);
            }
        }
        else if (Op==TEXT("jump")) { if (auto* Character=Cast<ACharacter>(C.GetPawn())) { bJumpRequested=true; bJumpObserved=false; Character->Jump(); Done=true; } }
        else if (Op==TEXT("release_jump")) { if (auto* Character=Cast<ACharacter>(C.GetPawn())) { Character->StopJumping(); Done=true; } }
        else if (Op==TEXT("wait_landed")) { const auto* Character=Cast<ACharacter>(C.GetPawn()); Done=bJumpObserved && Character && Character->GetCharacterMovement()->IsMovingOnGround() && Now-StepStarted>.5; if(Done)bJumpRequested=false; }
        else if(Op==TEXT("inspect_waterline"))
        {
            const auto* Player = Cast<AWowPlayerCharacter>(C.GetPawn());
            const auto* Manager = Cast<AWowWorldManager>(UGameplayStatics::GetActorOfClass(&C, AWowWorldManager::StaticClass()));
            if (!Player || !Manager) return;
            const auto* Movement = Player->GetCharacterMovement();
            const FVector Feet = Movement->GetActorFeetLocation();
            const FVector WowFeet = FWowCoordinate::UEToWow(Feet);
            const TOptional<double> Surface = Manager->GetLiquidSurfaceZ(Feet);
            const bool ExpectSwim = Step->GetBoolField(TEXT("swimming"));
            const bool SentSwim = (C.LastSentMovementFlags & 0x00200000) != 0;
            Done = (ExpectSwim ? Movement->IsSwimming() : Movement->IsMovingOnGround()) && SentSwim == ExpectSwim &&
                WowFeet.Z >= Step->GetNumberField(TEXT("minFeetZ")) && WowFeet.Z <= Step->GetNumberField(TEXT("maxFeetZ"));
            double Expected = 0;
            if (Step->TryGetNumberField(TEXT("surfaceZ"), Expected))
                Done = Done && Surface && FMath::IsNearlyEqual(*Surface / FWowCoordinate::SCALE, Expected, .03);
            if (Done)
            {
                auto Row = MakeShared<FJsonObject>();
                Row->SetNumberField(TEXT("feetWowZ"), WowFeet.Z);
                Row->SetBoolField(TEXT("swimming"), Movement->IsSwimming());
                Row->SetNumberField(TEXT("lastSentFlags"), C.LastSentMovementFlags);
                Row->SetNumberField(TEXT("maxSpeedYardsPerSecond"), Movement->GetMaxSpeed() / FWowCoordinate::SCALE);
                if (Surface) Row->SetNumberField(TEXT("surfaceWowZ"), *Surface / FWowCoordinate::SCALE);
                Inspections->SetObjectField(Step->GetStringField(TEXT("label")), Row);
            }
        }
        else if (Op == TEXT("inspect_liquid") || Op == TEXT("inspect_fog"))
        {
            const auto* Pawn = Cast<ACharacter>(C.GetPawn());
            const auto* Manager = Cast<AWowWorldManager>(UGameplayStatics::GetActorOfClass(&C, AWowWorldManager::StaticClass()));
            const auto* Sky = Cast<AWowSkyManager>(UGameplayStatics::GetActorOfClass(&C, AWowSkyManager::StaticClass()));
            if (!Pawn || !Manager || !Sky) return;
            const FVector Feet = Pawn->GetCharacterMovement()->GetActorFeetLocation();
            FVector At = Feet;
            const TArray<TSharedPtr<FJsonValue>>* Coordinates = nullptr;
            if (Step->TryGetArrayField(TEXT("position"), Coordinates) && Coordinates->Num() == 3)
                At = FWowCoordinate::WowToUE((*Coordinates)[0]->AsNumber(), (*Coordinates)[1]->AsNumber(), (*Coordinates)[2]->AsNumber());

            const auto Liquid = Manager->FindLiquidSurface(At);
            const auto& Fog = Sky->GetFogState();
            const auto* Breath = Handler.GetMirrorTimer(1);
            Done = Op == TEXT("inspect_fog") || (Liquid ? Liquid->Type : 0) == uint32(Step->GetIntegerField(TEXT("type")));
            bool bExpected = false;
            if (Step->TryGetBoolField(TEXT("wmo"), bExpected)) Done = Done && Liquid && Liquid->bWmo == bExpected;
            if (Step->TryGetBoolField(TEXT("indoorDepthFog"), bExpected)) Done = Done && Fog.bIndoorDepthFog == bExpected;
            if (Step->TryGetBoolField(TEXT("breathDraining"), bExpected)) Done = Done && (Breath && Breath->Scale < 0) == bExpected;
            double Value = 0;
            if (Step->TryGetNumberField(TEXT("surfaceZ"), Value))
                Done = Done && Liquid && FMath::Abs(Liquid->Z / FWowCoordinate::SCALE - Value) <= .04;
            if (Step->TryGetNumberField(TEXT("cameraType"), Value)) Done = Done && Fog.CameraLiquidType == uint32(Value);
            const auto& Effect = Sky->GetScreenEffect();
            const auto* ZoneAudio = Cast<AWowAudioManager>(UGameplayStatics::GetActorOfClass(&C, AWowAudioManager::StaticClass()));
            if (Step->TryGetNumberField(TEXT("screenEffect"), Value)) Done &= Effect.ID == Value;
            if (Step->TryGetNumberField(TEXT("filter"), Value)) Done &= Effect.Filter == Value;
            if (Step->TryGetNumberField(TEXT("minimumEffectAge"), Value)) Done &= Effect.Age >= Value;
            if (Step->TryGetNumberField(TEXT("maximumEffectAge"), Value)) Done &= Effect.Age <= Value;
            if (Step->TryGetNumberField(TEXT("minimumNetherMotionSeconds"), Value)) Done &= Effect.MotionSeconds >= Value;
            if (Step->TryGetNumberField(TEXT("maximumNetherMotionSeconds"), Value)) Done &= Effect.MotionSeconds <= Value;
            const FColor FogRgb = Fog.Color.ToFColorSRGB();
            const TArray<TSharedPtr<FJsonValue>>* ExpectedFogRgb = nullptr;
            if (Step->TryGetArrayField(TEXT("fogRgb"), ExpectedFogRgb))
            {
                Done &= ExpectedFogRgb->Num() == 3 && FogRgb.R == (*ExpectedFogRgb)[0]->AsNumber() &&
                    FogRgb.G == (*ExpectedFogRgb)[1]->AsNumber() && FogRgb.B == (*ExpectedFogRgb)[2]->AsNumber();
            }
            if (Step->TryGetNumberField(TEXT("lightParam"), Value)) Done &= Effect.LightParam == Value;
            if (Step->TryGetBoolField(TEXT("heightFog"), bExpected)) Done &= Effect.bHeightFog == bExpected;
            if (Step->TryGetBoolField(TEXT("hdr"), bExpected)) Done &= Effect.bHDR == bExpected;
            if (Step->TryGetNumberField(TEXT("soundAmbience"), Value)) Done &= ZoneAudio && ZoneAudio->GetActiveAmbienceId() == Value;
            if (Step->TryGetNumberField(TEXT("zoneMusic"), Value)) Done &= ZoneAudio && ZoneAudio->GetActiveZoneMusicId() == Value;
            const auto* Self = Handler.EntityManager.GetLocalPlayer();
            if (Step->TryGetNumberField(TEXT("blurByte"), Value)) Done &= Effect.Blur == Value;
            if (Step->TryGetNumberField(TEXT("inebriation"), Value)) Done &= Self && Self->GetInebriation() == Value;
            if (Step->TryGetBoolField(TEXT("wave"), bExpected)) Done &= Effect.bWave == bExpected;
            if (Step->TryGetNumberField(TEXT("maxFogEnd"), Value)) Done = Done && Fog.EndYards <= Value;
            if (Step->TryGetNumberField(TEXT("fogStart"), Value)) Done = Done && FMath::Abs(Fog.StartYards - Value) <= .05;
            if (Step->TryGetNumberField(TEXT("fogEnd"), Value)) Done = Done && FMath::Abs(Fog.EndYards - Value) <= .05;
            if (Step->TryGetNumberField(TEXT("density"), Value)) Done = Done && FMath::Abs(Fog.Density - Value) <= .0001;
            const float Fov = C.PlayerCameraManager ? C.PlayerCameraManager->GetFOVAngle() : 0.f;
            if (Step->TryGetNumberField(TEXT("horizontalFov"), Value)) Done = Done && FMath::Abs(Fov - Value) <= .02;

            const auto Row = MakeShared<FJsonObject>();
            Row->SetNumberField(TEXT("horizontalFov"), Fov);
            Row->SetStringField(TEXT("wowPosition"), FWowCoordinate::UEToWow(At).ToString());
            Row->SetBoolField(TEXT("wmo"), Liquid && Liquid->bWmo);
            Row->SetNumberField(TEXT("type"), Liquid ? Liquid->Type : 0);
            if (Liquid) Row->SetNumberField(TEXT("surfaceWowZ"), Liquid->Z / FWowCoordinate::SCALE);
            Row->SetNumberField(TEXT("cameraType"), Fog.CameraLiquidType);
            Row->SetNumberField(TEXT("glow"), Effect.Glow);
            Row->SetNumberField(TEXT("screenEffect"), Effect.ID);
            Row->SetNumberField(TEXT("filter"), Effect.Filter);
            Row->SetNumberField(TEXT("effectAge"), Effect.Age);
            Row->SetNumberField(TEXT("netherMotionSeconds"), Effect.MotionSeconds);
            Row->SetArrayField(TEXT("fogRgb"), {MakeShared<FJsonValueNumber>(FogRgb.R),
                MakeShared<FJsonValueNumber>(FogRgb.G), MakeShared<FJsonValueNumber>(FogRgb.B)});
            Row->SetNumberField(TEXT("lightParam"), Effect.LightParam);
            Row->SetBoolField(TEXT("heightFog"), Effect.bHeightFog);
            Row->SetBoolField(TEXT("hdr"), Effect.bHDR);
            if (ZoneAudio)
            {
                Row->SetNumberField(TEXT("soundAmbience"), ZoneAudio->GetActiveAmbienceId());
                Row->SetNumberField(TEXT("zoneMusic"), ZoneAudio->GetActiveZoneMusicId());
            }
            Row->SetNumberField(TEXT("blurByte"), Effect.Blur);
            Row->SetBoolField(TEXT("wave"), Effect.bWave);
            if (Self) Row->SetNumberField(TEXT("inebriation"), Self->GetInebriation());
            Row->SetNumberField(TEXT("fogStartYards"), Fog.StartYards);
            Row->SetNumberField(TEXT("fogEndYards"), Fog.EndYards);
            Row->SetNumberField(TEXT("fogDensity"), Fog.Density);
            const auto* Layer = Sky->FindComponentByClass<UExponentialHeightFogComponent>();
            const auto* Eye = C.PlayerCameraManager.Get();
            if (Step->TryGetNumberField(TEXT("fogLayerZ"), Value))
                Done &= Layer && FMath::Abs(Layer->GetComponentLocation().Z / FWowCoordinate::SCALE - Value) <= .1;
            if (Step->TryGetNumberField(TEXT("maxFogLayerDelta"), Value))
                Done &= Layer && Eye && FMath::Abs(Eye->GetCameraLocation().Z - Layer->GetComponentLocation().Z) <= Value * FWowCoordinate::SCALE;
            if (Layer)
            {
                const double LayerZ = Layer->GetComponentLocation().Z;
                Row->SetNumberField(TEXT("fogLayerZ"), LayerZ / FWowCoordinate::SCALE);
                Row->SetNumberField(TEXT("fogHeightFalloff"), Layer->FogHeightFalloff);
                if (Eye)
                {
                    const double EyeZ = Eye->GetCameraLocation().Z;
                    Row->SetNumberField(TEXT("fogEyeZ"), EyeZ / FWowCoordinate::SCALE);
                    Row->SetNumberField(TEXT("fogObserverClampYards"), FMath::Max(0., EyeZ - LayerZ - 65536.) / FWowCoordinate::SCALE);
                }
            }
            Row->SetBoolField(TEXT("indoorDepthFog"), Fog.bIndoorDepthFog);
            Row->SetNumberField(TEXT("fogRate"), Fog.Rate);
            Row->SetStringField(TEXT("fogColor"), Fog.Color.ToString());
            Row->SetNumberField(TEXT("breathScale"), Breath ? Breath->Scale : 0);
            Inspections->SetObjectField(Step->GetStringField(TEXT("label")), Row);
        }
        else if (Op == TEXT("liquid_camera"))
        {
            bool bReset = false;
            if (Step->TryGetBoolField(TEXT("reset"), bReset) && bReset)
            {
                C.SetViewTarget(C.GetPawn());
                Done = true;
            }
            else
            {
                const auto Location = Step->GetArrayField(TEXT("position"));
                if (Location.Num() != 3) { Failure = TEXT("Liquid camera requires a WoW position"); Finish(C, false); return; }
                if (!SideCamera.IsValid()) SideCamera = C.GetWorld()->SpawnActor<ACameraActor>();
                if (!SideCamera.IsValid()) return;
                if (!bInvoked)
                {
                    SideTarget.Reset();
                    SideCamera->GetCameraComponent()->SetConstraintAspectRatio(false);
                    SideCamera->GetCameraComponent()->SetFieldOfView(66);
                    SideCamera->SetActorLocationAndRotation(FWowCoordinate::WowToUE(Location[0]->AsNumber(), Location[1]->AsNumber(), Location[2]->AsNumber()),
                        FRotator(Step->GetNumberField(TEXT("pitch")), -Step->GetNumberField(TEXT("yaw")), 0));
                    C.SetViewTarget(SideCamera.Get());
                    bInvoked = true;
                }
                Done = C.GetViewTarget() == SideCamera.Get() && Now - StepStarted > .25;
            }
        }
        else if (Op == TEXT("inspect_vertical_motion"))
        {
            const auto* Character = Cast<ACharacter>(C.GetPawn());
            if (!Character || !SavedProbePawnPosition.IsSet()) return;
            const auto* Movement = Character->GetCharacterMovement();
            const double VerticalSpeed = Movement->Velocity.Z / FWowCoordinate::SCALE;
            const double VerticalDisplacement = (Character->GetActorLocation().Z - SavedProbePawnPosition.GetValue().Z) / FWowCoordinate::SCALE;
            Done = Movement->IsFalling() == Step->GetBoolField(TEXT("falling")) &&
                VerticalSpeed >= Step->GetNumberField(TEXT("minSpeed")) && VerticalSpeed <= Step->GetNumberField(TEXT("maxSpeed")) &&
                VerticalDisplacement >= Step->GetNumberField(TEXT("minDisplacement")) && VerticalDisplacement <= Step->GetNumberField(TEXT("maxDisplacement"));
            if (Done)
            {
                const auto Sample = MakeShared<FJsonObject>();
                Sample->SetNumberField(TEXT("verticalSpeedYardsPerSecond"), VerticalSpeed);
                Sample->SetNumberField(TEXT("verticalDisplacementYards"), VerticalDisplacement);
                Sample->SetBoolField(TEXT("falling"), Movement->IsFalling());
                Inspections->SetObjectField(Step->GetStringField(TEXT("label")), Sample);
            }
        }
        else if(Op==TEXT("wait_floor")) { const auto* Character=Cast<ACharacter>(C.GetPawn()); Done=Character && Character->GetCharacterMovement()->IsMovingOnGround() && Character->GetCharacterMovement()->CurrentFloor.IsWalkableFloor(); }
        else if(Op==TEXT("assert_map")) {const auto* Manager=Cast<AWowWorldManager>(UGameplayStatics::GetActorOfClass(&C,AWowWorldManager::StaticClass())); const uint32 Id=Step->GetIntegerField(TEXT("id")); const auto* Map=FDbcStore::Get().Maps().GetById(Id); if(!Manager || !Map || Handler.CurrentMapId!=Id || Manager->GetMapName()!=Map->InternalName || !Manager->IsInitialLoadComplete()) {Failure=TEXT("Rendered terrain does not match the server map"); Finish(C,false); return;} Done=true;}
        else if (Op==TEXT("wait_menu")) Done=(Handler.GossipMenu.Guid==C.TargetGuid && (Handler.GossipMenu.Quests.Num() || Handler.GossipMenu.Options.Num())) || (Handler.QuestDetails.QuestGiverGuid==C.TargetGuid && C.GameUI->GetShownQuestId()!=0);
        else if(Op==TEXT("gossip_option"))
        {
            const FString Text=Step->GetStringField(TEXT("textContains"));
            if(Handler.GossipMenu.Guid==C.TargetGuid) for(const auto& Option:Handler.GossipMenu.Options) if(!Text.IsEmpty() && Option.Text.Contains(Text,ESearchCase::IgnoreCase))
            {C.GameUI->SelectGossipOption(Option.Id); Done=true; break;}
        }
        else if (Op==TEXT("quest"))
        {
            const uint32 Id = Step->GetIntegerField(TEXT("id"));
            Done = C.GameUI->GetShownQuestId() == Id;
            if (!Done && Handler.GossipMenu.Guid == C.TargetGuid &&
                Handler.GossipMenu.Quests.ContainsByPredicate([Id](const FWowGossipQuest& Quest){ return Quest.Id == Id; }))
            {
                C.GameUI->SelectGossipQuest(Id);
                Done = true;
            }
        }
        else if (Op==TEXT("wait_dialog")) Done=C.GameUI->GetShownQuestId()==uint32(Step->GetIntegerField(TEXT("id")));
        else if (Op==TEXT("dialog_button") || Op==TEXT("wait_dialog_text") || Op==TEXT("wait_dialog_closed") || Op==TEXT("check_quest_item_layout") || Op==TEXT("inspect_quest_dialog_scroll")) Done=ProbeDialog(C,*Step,Op);
        else if (Op==TEXT("accept")) { C.GameUI->AcceptQuest(); Done=true; }
        else if (Op==TEXT("abandon_quest")) { Connection->SendQuestAbandon(Step->GetIntegerField(TEXT("id"))); Done=true; }
        else if (Op==TEXT("complete")) { C.GameUI->CompleteQuest(); Done=true; }
        else if (Op==TEXT("wait_quest")) Done=Handler.QuestLog.ContainsByPredicate([Id=Step->GetIntegerField(TEXT("id"))](const auto& Quest){return Quest.QuestId==uint32(Id);});
        else if (Op==TEXT("wait_quest_removed")) Done=!Handler.QuestLog.ContainsByPredicate([Id=Step->GetIntegerField(TEXT("id"))](const auto& Quest){return Quest.QuestId==uint32(Id);});
        else if (Op==TEXT("attack")) { C.CastSpellFromSlot(0); Done=true; }
        else if (Op==TEXT("click_action"))
        {
            const FString Name=FString::Printf(TEXT("%s%d"),Connection->GetBonusActionOffset()>0?TEXT("BonusActionButton"):TEXT("ActionButton"),Step->GetIntegerField(TEXT("index")));
            auto* Frames=C.UIManager->GetFrameManager(); const auto Handle=Frames->FindFrame(Name);
            if (Handle>=0 && Frames->IsFrameDrawn(Handle))
            {
                const auto Rect=Frames->GetLayoutRect(Handle); const float Scale=Frames->GetScreenScale();
                if (Frames->HitTestFrames((Rect.X+Rect.Z/2)*Scale,(Rect.Y+Rect.W/2)*Scale)!=Handle)
                { Failure=TEXT("Visible action button does not match its click rectangle"); Finish(C,false); return; }
                Frames->DispatchMouseDown(Handle,TEXT("LeftButton"));
                if (Frames->IsFrameClickRegistered(Handle,TEXT("LeftButton"),true)) Frames->DispatchClick(Handle,TEXT("LeftButton"),true);
                Frames->DispatchMouseUp(Handle,TEXT("LeftButton"));
                if (Frames->IsFrameClickRegistered(Handle,TEXT("LeftButton"),false)) Frames->DispatchClick(Handle,TEXT("LeftButton"),false);
                Done=true;
            }
        }
        else if (Op==TEXT("wait_dead"))
        {
            // A death now clears the gameplay target. Observe the last living
            // selection without silently selecting its corpse again.
            const uint64 Guid=C.TargetGuid ? C.TargetGuid : LastLivingTargetGuid;
            const auto* Target=Handler.EntityManager.Find(Guid); Done=Target && Target->GetHealth()==0;
            if (!Done) if (const auto* Actor=C.SpawnedEntityActors.Find(Guid); Actor && IsValid(*Actor)) Walk(C,(*Actor)->GetActorLocation(),2.5f);
        }
        else if (Op==TEXT("wait_loot")) Done=Handler.Loot.Guid==C.TargetGuid;
        else if (Op==TEXT("loot_all")) { C.GameUI->LootAll(); Done=true; }
        else if (Op==TEXT("wait_loot_empty")) Done=Handler.Loot.Guid && !Handler.Loot.Gold && !Handler.Loot.Items.ContainsByPredicate([](const auto& I){return !I.bLooted;});
        else if (Op==TEXT("close_loot")) { C.GameUI->CloseLoot(); Done=true; }
        else if (Op==TEXT("close_dialog")) { C.GameUI->HideQuestDialog(); Done=true; }
        else if (Op==TEXT("equip"))
        {
            const auto Inventory=C.UIManager->GetInventoryManager();
            if (Inventory.IsValid()) for (const auto& Item : Inventory->GetBackpackItems())
                if (Item.ItemEntry==uint32(Step->GetIntegerField(TEXT("id")))) { LastEquippedItem=Item.ItemEntry; Inventory->AutoEquipItem(Item.Bag,Item.Slot); Done=true; break; }
        }
        else if (Op==TEXT("wait_equipped"))
        {
            const auto Inventory=C.UIManager->GetInventoryManager();
            Done=Inventory.IsValid() && Inventory->GetEquippedItems().ContainsByPredicate([Id=Step->GetIntegerField(TEXT("id"))](const auto& Item){return Item.ItemEntry==uint32(Id);});
        }
        else if (Op==TEXT("unequip"))
        {
            const auto Inventory=C.UIManager->GetInventoryManager();
            const int32 Slot=Step->GetIntegerField(TEXT("slot"));
            if (Inventory.IsValid() && Slot>=0 && Slot<19)
            {
                Inventory->AutoStoreItem(255,Slot,255); Done=true;
            }
        }
        else if (Op==TEXT("wait_unequipped"))
        {
            const auto Inventory=C.UIManager->GetInventoryManager();
            const int32 Slot=Step->GetIntegerField(TEXT("slot"));
            Done=Inventory.IsValid() && Slot>=0 && Slot<19 && Inventory->GetEquippedItem(Slot)->IsEmpty();
        }
        else if(Op==TEXT("talent_state"))
        {
            const auto& Info=Connection->PacketHandler; const auto* TalentPlayer=Info.EntityManager.GetLocalPlayer();
            bool Valid=TalentPlayer && Info.HasTalentInfo && Info.TalentGroups.Num()>0 && Info.TalentGroups.IsValidIndex(Info.ActiveTalentGroup);
            if(Valid)
            {
                Valid=Info.FreeTalentPoints==TalentPlayer->GetField(PlayerField::CHARACTER_POINTS1);
                for(uint32 I=0;I<6;++I) Valid&=Info.TalentGroups[Info.ActiveTalentGroup].Glyphs[I]==TalentPlayer->GetField(PlayerField::GLYPHS_1+I);
            }
            if(!Valid) { Failure=TEXT("Talent packet state disagrees with player update fields"); Finish(C,false); return; }
            auto Row=MakeShared<FJsonObject>(); Row->SetNumberField(TEXT("groups"),Info.TalentGroups.Num()); Row->SetNumberField(TEXT("active"),Info.ActiveTalentGroup+1);
            Row->SetNumberField(TEXT("freePoints"),Info.FreeTalentPoints); Row->SetNumberField(TEXT("talents"),Info.Talents.Num()); Row->SetNumberField(TEXT("glyphsEnabled"),TalentPlayer->GetField(PlayerField::GLYPHS_ENABLED));
            Inspections->SetObjectField(TEXT("talent-state"),Row); Done=true;
        }
        else if (Op==TEXT("bags")) { C.UIManager->ToggleBagWindow(); C.UIManager->ToggleCharacterPanel(); Done=true; }
        else if (Op == TEXT("inspect_wmo_portals"))
        {
            if (const auto Sample = WowWmoPortalSnapshot(C, Handler.CurrentMapId, *Step))
            {
                Inspections->SetObjectField(TEXT("wmo:") + Step->GetStringField(TEXT("label")), Sample);
                Done = true;
            }
        }
#if !UE_BUILD_SHIPPING
        else if (Op == TEXT("inspect_unit_lighting"))
        {
            auto* World = C.GetWorld();
            const APawn* Pawn = C.GetPawn();
            const auto* Sky = Cast<AWowSkyManager>(UGameplayStatics::GetActorOfClass(&C, AWowSkyManager::StaticClass()));
            const auto* Manager = Cast<AWowWorldManager>(UGameplayStatics::GetActorOfClass(&C, AWowWorldManager::StaticClass()));
            if (!World || !Pawn || !Sky || !Manager || !Manager->IsStreamingWorkIdle()) return;

            const auto Coordinates = [](const FVector& Position)
            {
                return TArray<TSharedPtr<FJsonValue>>{
                    MakeShared<FJsonValueNumber>(Position.X), MakeShared<FJsonValueNumber>(Position.Y),
                    MakeShared<FJsonValueNumber>(Position.Z)};
            };
            TMap<const AActor*, uint64> Guids;
            for (const auto& Pair : C.SpawnedEntityActors)
                if (const auto* Actor = Pair.Value.Get()) Guids.Add(Actor, Pair.Key);
            const FVector Focus = Pawn->GetActorLocation();
            TArray<TSharedPtr<FJsonValue>> Subjects;
            for (TActorIterator<AActor> It(World); It; ++It)
            {
                auto* Actor = *It;
                const auto* Skeletal = Actor->FindComponentByClass<USkeletalMeshComponent>();
                if (!Skeletal || !Skeletal->LightingChannels.bChannel1) continue;
                const double Distance = FVector::Dist(Actor->GetActorLocation(), Focus) / FWowCoordinate::SCALE;
                const bool bLocal = Actor == Pawn;
                const bool bTracked = bLocal ? Sky->HasProbeLightingPlayer() : Sky->IsProbeLightingNpc(Actor);
                if (Distance > 100. && !bTracked) continue;
                const uint64 Guid = Guids.FindRef(Actor);
                const auto* Unit = bLocal ? Handler.EntityManager.GetLocalPlayer() : Handler.EntityManager.FindUnit(Guid);
                const auto Row = MakeShared<FJsonObject>();
                Row->SetBoolField(TEXT("localPlayer"), bLocal);
                Row->SetBoolField(TEXT("tracked"), bTracked);
                Row->SetNumberField(TEXT("instance"), Actor->GetUniqueID());
                Row->SetBoolField(TEXT("recentlyRendered"), Skeletal->WasRecentlyRendered(.3f));
                Row->SetNumberField(TEXT("distance"), Distance);
                Row->SetArrayField(TEXT("visualPosition"), Coordinates(FWowCoordinate::UEToWow(Actor->GetActorLocation())));
                if (Unit)
                {
                    Row->SetStringField(TEXT("guid"), LexToString(Unit->Guid));
                    Row->SetNumberField(TEXT("entry"), Unit->Entry);
                    Row->SetBoolField(TEXT("npc"), !Unit->IsPlayer());
                    Row->SetArrayField(TEXT("serverPosition"), Coordinates(Unit->Movement.Position));
                }
                int32 WeightSlots = 0, FillSlots = 0;
                TArray<TSharedPtr<FJsonValue>> PlayerMaterials;
                float RoomWeightMin = 1.f, RoomWeightMax = 0.f, AreaFillMax = 0.f;
                TInlineComponentArray<UMeshComponent*> Meshes(Actor);
                for (const auto* Mesh : Meshes)
                {
                    for (int32 Slot = 0; Slot < Mesh->GetNumMaterials(); ++Slot)
                    {
                        const auto* Material = Cast<UMaterialInstanceDynamic>(Mesh->GetMaterial(Slot));
                        if (!Material) continue;
                        if (bLocal)
                        {
                            const auto MaterialRow = MakeShared<FJsonObject>();
                            MaterialRow->SetStringField(TEXT("mesh"), Mesh->GetName());
                            MaterialRow->SetNumberField(TEXT("slot"), Slot);
                            UTexture* BaseTexture = nullptr;
                            if (Material->GetTextureParameterValue(FMaterialParameterInfo(TEXT("BaseTexture")), BaseTexture) && BaseTexture)
                                MaterialRow->SetStringField(TEXT("baseTexture"), BaseTexture->GetName());
                            for (const TCHAR* Name : {TEXT("WowRoomAmbient"), TEXT("WowRoomDiffuse"), TEXT("WowRoomDirection")})
                            {
                                FLinearColor Value;
                                if (Material->GetVectorParameterValue(FMaterialParameterInfo(Name), Value))
                                    MaterialRow->SetArrayField(Name, Coordinates(FVector(Value.R, Value.G, Value.B)));
                            }
                            PlayerMaterials.Add(MakeShared<FJsonValueObject>(MaterialRow));
                        }
                        float Weight = 0.f;
                        if (Material->GetScalarParameterValue(FMaterialParameterInfo(TEXT("WowRoomWeight")), Weight))
                        {
                            ++WeightSlots;
                            RoomWeightMin = FMath::Min(RoomWeightMin, Weight);
                            RoomWeightMax = FMath::Max(RoomWeightMax, Weight);
                        }
                        FLinearColor Fill;
                        if (Material->GetVectorParameterValue(FMaterialParameterInfo(TEXT("WowInteriorAmbient")), Fill))
                        {
                            ++FillSlots;
                            AreaFillMax = FMath::Max(AreaFillMax,
                                FMath::Max3(FMath::Abs(Fill.R), FMath::Abs(Fill.G), FMath::Abs(Fill.B)));
                        }
                    }
                }
                if (bLocal) Row->SetArrayField(TEXT("materials"), PlayerMaterials);
                Row->SetNumberField(TEXT("weightSlots"), WeightSlots);
                Row->SetNumberField(TEXT("fillSlots"), FillSlots);
                if (WeightSlots)
                {
                    Row->SetNumberField(TEXT("roomWeightMin"), RoomWeightMin);
                    Row->SetNumberField(TEXT("roomWeightMax"), RoomWeightMax);
                }
                if (FillSlots) Row->SetNumberField(TEXT("areaFillMax"), AreaFillMax);
                Subjects.Add(MakeShared<FJsonValueObject>(Row));
            }
            const auto Snapshot = MakeShared<FJsonObject>();
            Snapshot->SetNumberField(TEXT("mapId"), Handler.CurrentMapId);
            Snapshot->SetNumberField(TEXT("worldSeconds"), World->GetTimeSeconds());
            Snapshot->SetNumberField(TEXT("trackedNpcCount"), Sky->GetProbeLightingNpcCount());
            Snapshot->SetBoolField(TEXT("playerTracked"), Sky->HasProbeLightingPlayer());
            Snapshot->SetArrayField(TEXT("observer"), Coordinates(FWowCoordinate::UEToWow(Focus)));
            Snapshot->SetArrayField(TEXT("actors"), Subjects);
            Inspections->SetObjectField(TEXT("unit-lighting:") + Step->GetStringField(TEXT("label")), Snapshot);
            Done = true;
        }
#endif
        else if (Op==TEXT("inspect_render_settings"))
        {
            bool RequireStreamingIdle = false;
            Step->TryGetBoolField(TEXT("requireStreamingIdle"), RequireStreamingIdle);
            if (RequireStreamingIdle)
            {
                const auto* Manager = Cast<AWowWorldManager>(UGameplayStatics::GetActorOfClass(&C, AWowWorldManager::StaticClass()));
                if (!Manager || !Manager->IsStreamingWorkIdle()) return;
            }
            const auto Snapshot = WowGraphicsSnapshot(C.GetWorld(), &C);
            Inspections->SetObjectField(TEXT("graphics:") + Step->GetStringField(TEXT("label")), Snapshot);
            double Expected = 0, Actual = 0;
            Done = !Step->TryGetNumberField(TEXT("effectiveFarClipYards"), Expected) ||
                (Snapshot->TryGetNumberField(TEXT("effectiveFarClipYards"), Actual) && FMath::Abs(Expected - Actual) < .05);
        }
        else if (Op==TEXT("lua")) { Done=C.UIManager->GetLuaVM()->ExecuteString(Step->GetStringField(TEXT("code")),TEXT("=GameplayProbe")); if (!Done) { Failure=TEXT("Lua assertion failed"); Finish(C,false); return; } }
        else if(Op==TEXT("lua_wait"))
        {
            auto* VM=C.UIManager->GetLuaVM();
            if(!VM->ExecuteString(TEXT("QAProbeCondition=tostring(not not (")+Step->GetStringField(TEXT("condition"))+TEXT("))"),TEXT("=GameplayProbeCondition"))) {Failure=TEXT("Lua wait condition failed"); Finish(C,false); return;}
            Done=VM->GetGlobalString(TEXT("QAProbeCondition"))==TEXT("true");
        }
        else if (Op == TEXT("inspect_chat_history"))
        {
            const FString Name = Step->GetStringField(TEXT("name"));
            const auto* Frames = C.UIManager->GetFrameManager();
            const auto* History = Frames->MessageFrames.Find(Frames->FindFrame(Name));
            const TArray<TSharedPtr<FJsonValue>>* Expected = nullptr;
            if (!Step->TryGetArrayField(TEXT("expectedMessages"), Expected) || Expected->IsEmpty())
            {
                Failure = TEXT("Chat history inspection requires expectedMessages");
                Finish(C, false);
                return;
            }

            const auto Row = MakeShared<FJsonObject>();
            Row->SetStringField(TEXT("frame"), Name);
            Row->SetNumberField(TEXT("historySize"), History ? History->Lines.Num() : 0);
            TArray<TSharedPtr<FJsonValue>> Matches;
            int32 PreviousIndex = INDEX_NONE;
            Done = History != nullptr;
            for (const auto& Value : *Expected)
            {
                const FString Message = Value->AsString();
                int32 Count = 0;
                int32 FirstIndex = INDEX_NONE;
                if (History)
                {
                    for (int32 LineIndex = 0; LineIndex < History->Lines.Num(); ++LineIndex)
                    {
                        if (!History->Lines[LineIndex].Text.Equals(Message, ESearchCase::CaseSensitive))
                            continue;
                        if (++Count == 1)
                            FirstIndex = LineIndex;
                    }
                }

                const auto Match = MakeShared<FJsonObject>();
                Match->SetStringField(TEXT("text"), Message);
                Match->SetNumberField(TEXT("count"), Count);
                if (Count > 0)
                    Match->SetNumberField(TEXT("position"), FirstIndex + 1);
                Matches.Add(MakeShared<FJsonValueObject>(Match));
                Done &= Count == 1 && FirstIndex > PreviousIndex;
                PreviousIndex = FirstIndex;
            }
            Row->SetArrayField(TEXT("matches"), Matches);
            Inspections->SetObjectField(TEXT("chat:") + Step->GetStringField(TEXT("label")), Row);
            if (!Done)
            {
                Failure = FString::Printf(TEXT("Expected unique ordered messages in '%s'"), *Name);
                Finish(C, false);
                return;
            }
        }
        else if(Op==TEXT("drop_action_cursor")) { Done=Connection->DropActionCursor(); if(!Done) { Failure=TEXT("No action is held by the cursor"); Finish(C,false); return; } }
        else if(Op==TEXT("request_delete_cursor")) { Done=C.RequestCursorItemDeletion(); if(!Done) { Failure=TEXT("No valid item is held by the cursor"); Finish(C,false); return; } }
        else if(Op==TEXT("click_link") || Op==TEXT("hover_link"))
        {
            auto* Frames = C.UIManager->GetFrameManager();
            const int64 Handle = Frames->FindFrame(Step->GetStringField(TEXT("name")));
            FString Data, Global;
            if (Step->TryGetStringField(TEXT("dataFromGlobal"), Global))
                Data = C.UIManager->GetLuaVM()->GetGlobalString(Global);
            else
                Data = Step->GetStringField(TEXT("data"));
            FVector2D Point;
            if (!Data.IsEmpty() && Frames->MessageHyperlinkPoint(Handle, Data, Point))
            {
                Frames->UpdateMouseHover(Point.X,Point.Y); C.GameplayProbePointer=Point;
                if(Op==TEXT("click_link")) {FString Button=TEXT("LeftButton"); Step->TryGetStringField(TEXT("button"),Button); Frames->DispatchMouseDown(Handle,Button); Frames->DispatchMouseUp(Handle,Button);}
                Done=true;
            }
        }
        else if (Op == TEXT("click_frame") && Step->HasTypedField<EJson::Boolean>(TEXT("nativeMouse")) && Step->GetBoolField(TEXT("nativeMouse")))
        {
            FString Name, Global;
            if (Step->TryGetStringField(TEXT("nameFromGlobal"), Global))
                Name = C.UIManager->GetLuaVM()->GetGlobalString(Global);
            else
                Name = Step->GetStringField(TEXT("name"));
            FString Button = TEXT("LeftButton");
            Step->TryGetStringField(TEXT("button"), Button);
            if (Button != TEXT("LeftButton") && Button != TEXT("RightButton"))
            {
                Failure = FString::Printf(TEXT("Unsupported mouse button '%s'"), *Button);
                Finish(C, false);
                return;
            }
            const bool bRightClick = Button == TEXT("RightButton");
            if (!bInvoked)
            {
                auto* Frames = C.UIManager->GetFrameManager();
                const int64 Handle = Frames->FindFrame(Name);
                if (Handle < 0 || !Frames->IsFrameDrawn(Handle))
                {
                    Failure = FString::Printf(TEXT("Native mouse target '%s' is not visible"), *Name);
                    Finish(C, false);
                    return;
                }
                Frames->RefreshLayout();
                const FVector4 Rect = Frames->GetLayoutRect(Handle);
                double XFraction = 0.5;
                double YFraction = 0.5;
                Step->TryGetNumberField(TEXT("xFraction"), XFraction);
                Step->TryGetNumberField(TEXT("yFraction"), YFraction);
                SlateClickPoint = FVector2D(
                    Rect.X + Rect.Z * FMath::Clamp(XFraction, 0.0, 1.0),
                    Rect.Y + Rect.W * FMath::Clamp(YFraction, 0.0, 1.0)) * Frames->GetScreenScale();
                C.GameplayProbePointer.Reset();
                if (!RouteViewportClick(C, true, bRightClick))
                {
                    Failure = FString::Printf(TEXT("Slate did not handle a mouse press at '%s'"), *Name);
                    Finish(C, false);
                    return;
                }
                DialogPressFrame = GFrameCounter;
                bInvoked = true;
                return;
            }
            if (GFrameCounter == DialogPressFrame) return;
#if !UE_BUILD_SHIPPING
            bool bColdStarterShirt = false, bColdBackpackBread = false;
            Step->TryGetBoolField(TEXT("coldStarterShirt"), bColdStarterShirt);
            Step->TryGetBoolField(TEXT("coldBackpackBread"), bColdBackpackBread);
            if ((bColdStarterShirt || bColdBackpackBread) &&
                (!bRightClick || bColdStarterShirt == bColdBackpackBread ||
                    !PrepareColdBackpackClick(C, *Connection, Name, bColdBackpackBread ? ColdBreadEntry : ColdShirtEntry)))
            {
                Failure = TEXT("Cold backpack fixture requires the owned item in the exact right-clicked slot");
                Finish(C, false);
                return;
            }
            FString ColdActionMode;
            if (Step->TryGetStringField(TEXT("coldAction"), ColdActionMode) &&
                (bRightClick || !PrepareColdActionButton(C, *Connection, Name, ColdActionMode)))
            {
                Failure = TEXT("Cold action fixture requires the exact owned backpack item and action button");
                Finish(C, false);
                return;
            }
#endif
            if (!RouteViewportClick(C, false, bRightClick))
            {
                Failure = FString::Printf(TEXT("Slate did not handle a mouse release at '%s'"), *Name);
                Finish(C, false);
                return;
            }
            const auto Row = MakeShared<FJsonObject>();
            Row->SetStringField(TEXT("frame"), Name);
            Row->SetStringField(TEXT("button"), Button);
            Row->SetNumberField(TEXT("x"), SlateClickPoint.X);
            Row->SetNumberField(TEXT("y"), SlateClickPoint.Y);
            Inspections->SetObjectField(Step->GetStringField(TEXT("label")), Row);
            Done = true;
        }
        else if (Op==TEXT("click_frame") || Op==TEXT("drag_frame") || Op==TEXT("hover_frame") || Op==TEXT("wheel_frame"))
        {
            auto* Frames=C.UIManager->GetFrameManager();
            FString Name,Global;
            if(Step->TryGetStringField(TEXT("nameFromGlobal"),Global)) Name=C.UIManager->GetLuaVM()->GetGlobalString(Global);
            else Name=Step->GetStringField(TEXT("name"));
            const int64 Handle=Frames->FindFrame(Name);
            if(Handle<0 || !Frames->IsFrameDrawn(Handle)) { Failure=FString::Printf(TEXT("UI frame '%s' is not visible"),*Name); Finish(C,false); return; }
            // Resolve any OnUpdate changes before deriving a synthetic pointer.
            // The real controller already receives viewport pixels, whereas a
            // probe must not calculate them from a stale cached frame rectangle.
            const auto BeforeRect=Frames->GetLayoutRect(Handle);
            Frames->RefreshLayout();
            const auto Rect=Frames->GetLayoutRect(Handle); const float Scale=Frames->GetScreenScale();
            double XFraction = 0.5, YFraction = 0.5;
            Step->TryGetNumberField(TEXT("xFraction"), XFraction);
            Step->TryGetNumberField(TEXT("yFraction"), YFraction);
            const float X = (Rect.X + Rect.Z * static_cast<float>(FMath::Clamp(XFraction, 0.0, 1.0))) * Scale;
            const float Y = (Rect.Y + Rect.W * static_cast<float>(FMath::Clamp(YFraction, 0.0, 1.0))) * Scale;
            bool ForWheel=Op==TEXT("wheel_frame"); Step->TryGetBoolField(TEXT("forWheel"),ForWheel);
            const int64 Hit=Frames->HitTestFrames(X,Y,ForWheel); bool Allowed=Hit==Handle;
            if(ForWheel) for(int64 Parent=Hit,Depth=0;Parent>=0 && Depth<64;++Depth,Parent=Frames->GetParentHandle(Parent)) Allowed|=Parent==Handle;
            if(!Allowed)
            {
                const auto* HitDef=Frames->GetFrameDef(Hit);
                const auto AfterRect=Frames->GetLayoutRect(Handle);
                auto Row=MakeShared<FJsonObject>(); Row->SetStringField(TEXT("name"),Name);
                Row->SetNumberField(TEXT("handle"),Handle); Row->SetBoolField(TEXT("forWheel"),ForWheel);
                Row->SetBoolField(TEXT("wheelEnabled"),Frames->IsFrameMouseWheelEnabled(Handle));
                Row->SetBoolField(TEXT("mouseEnabled"),Frames->IsFrameMouseEnabled(Handle));
                Row->SetStringField(TEXT("rectBeforeRefresh"),BeforeRect.ToString());
                Row->SetStringField(TEXT("rect"),Rect.ToString()); Row->SetStringField(TEXT("rectAfterHit"),AfterRect.ToString());
                Row->SetNumberField(TEXT("screenScale"),Scale); Row->SetNumberField(TEXT("uiScale"),Frames->GetUIScale());
                if(const auto* TargetDef=Frames->GetFrameDef(Handle))
                {
                    Row->SetNumberField(TEXT("type"),int32(TargetDef->Type)); Row->SetNumberField(TEXT("strata"),int32(TargetDef->Strata));
                    Row->SetNumberField(TEXT("level"),TargetDef->FrameLevel); Row->SetBoolField(TEXT("hidden"),TargetDef->bHidden);
                    Row->SetStringField(TEXT("hitInsets"),TargetDef->HitInsets.ToString());
                }
                Row->SetNumberField(TEXT("pointerX"),X); Row->SetNumberField(TEXT("pointerY"),Y);
                Row->SetNumberField(TEXT("hitHandle"),Hit); Row->SetStringField(TEXT("hitName"),Frames->GetFrameName(Hit));
                Row->SetNumberField(TEXT("hitType"),HitDef?int32(HitDef->Type):-1);
                Row->SetBoolField(TEXT("hitWheelEnabled"),Frames->IsFrameMouseWheelEnabled(Hit));
                Inspections->SetObjectField(TEXT("failedFrameHit"),Row);
                Failure=FString::Printf(TEXT("UI frame %s (wheel=%d, rect=%s) missed hit %lld '%s' at %.1f,%.1f"),
                    *Name,Frames->IsFrameMouseWheelEnabled(Handle),*Rect.ToString(),Hit,*Frames->GetFrameName(Hit),X,Y);
                Finish(C,false); return;
            }
            Frames->UpdateMouseHover(X,Y);
            C.GameplayProbePointer=FVector2D(X,Y);
            if(Op==TEXT("hover_frame") || Op==TEXT("wheel_frame"))
            {
                if(Op==TEXT("wheel_frame")) Frames->DispatchMouseWheel(Hit,Step->GetNumberField(TEXT("delta")));
                Done=true;
            }
            else
            {
            FString Button=TEXT("LeftButton"); Step->TryGetStringField(TEXT("button"),Button);
            Frames->DispatchMouseDown(Handle,Button);
            if(Op==TEXT("drag_frame"))
            {
                if(!Frames->GetSliderWidget(Handle) && !Frames->DispatchDragStart(Handle,Button)) { Failure=TEXT("UI drag could not start"); Finish(C,false); return; }
                FString Target; const bool HasDestination=Step->TryGetStringField(TEXT("destination"),Target);
                const int64 Destination=HasDestination?Frames->FindFrame(Target):-1;
                float DX=X,DY=Y;
                if(HasDestination)
                {
                    if(Destination<0 || !Frames->IsFrameDrawn(Destination)) { Failure=TEXT("UI drop destination is not visible"); Finish(C,false); return; }
                    const auto DestRect=Frames->GetLayoutRect(Destination); DX=(DestRect.X+DestRect.Z*.5f)*Scale; DY=(DestRect.Y+DestRect.W*.5f)*Scale;
                    if(Frames->HitTestFrames(DX,DY)!=Destination) { Failure=TEXT("UI drop destination is obscured"); Finish(C,false); return; }
                }
                else { DX+=Step->GetNumberField(TEXT("dx")); DY+=Step->GetNumberField(TEXT("dy")); }
                for(int32 Sample=1;Sample<=4;++Sample) Frames->UpdateMouseHover(FMath::Lerp(X,DX,Sample/4.f),FMath::Lerp(Y,DY,Sample/4.f));
                if(HasDestination) Frames->DispatchReceiveDrag(Destination);
                Frames->DispatchDragStop(Handle,Button);
                Frames->DispatchMouseUp(Handle,Button);
                C.GameplayProbePointer=FVector2D(DX,DY);
            }
            else
            {
                if(Frames->IsFrameClickRegistered(Handle,Button,true)) Frames->DispatchClick(Handle,Button,true);
                Frames->DispatchMouseUp(Handle,Button);
                if(Frames->IsFrameClickRegistered(Handle,Button,false)) Frames->DispatchClick(Handle,Button,false);
            }
            Done=true;
            }
        }
        else if(Op==TEXT("inspect_vendor"))
        {
            const auto& Merchant=Handler.Merchant;
            if(Merchant.Open && Merchant.Guid==C.TargetGuid)
            {
                const int32 Expected=Step->GetIntegerField(TEXT("items"));
                if(Merchant.Items.Num()!=Expected) { Failure=TEXT("Vendor item count differs from server fixture"); Finish(C,false); return; }
                auto Row=MakeShared<FJsonObject>(); Row->SetStringField(TEXT("guid"),FString::Printf(TEXT("%llu"),Merchant.Guid));
                TArray<TSharedPtr<FJsonValue>> Items;
                for(const auto& Item:Merchant.Items)
                {
                    auto Value=MakeShared<FJsonObject>(); Value->SetNumberField(TEXT("slot"),Item.Slot); Value->SetNumberField(TEXT("id"),Item.ItemId); Value->SetNumberField(TEXT("price"),Item.Price); Value->SetNumberField(TEXT("bundle"),Item.BuyCount); Value->SetNumberField(TEXT("stock"),int32(Item.MaxCount));
                    Items.Add(MakeShared<FJsonValueObject>(Value));
                }
                Row->SetArrayField(TEXT("items"),Items); Inspections->SetObjectField(TEXT("merchant"),Row); Done=true;
            }
        }
        else if(Op==TEXT("inspect_frame"))
        {
            const FString Name=Step->GetStringField(TEXT("name")); auto* Frames=C.UIManager->GetFrameManager(); const int64 Handle=Frames->FindFrame(Name);
            const auto Rect=Handle>=0?Frames->GetLayoutRect(Handle):Frames->GetRegionRect(Name);
            const float Scale = Frames->GetScreenScale();
            int32 ViewWidth = 0, ViewHeight = 0;
            C.GetViewportSize(ViewWidth, ViewHeight);
            const bool bInViewport = Rect.Z > 0 && Rect.W > 0 && Rect.X * Scale >= 0 && Rect.Y * Scale >= 0
                && (Rect.X + Rect.Z) * Scale <= ViewWidth && (Rect.Y + Rect.W) * Scale <= ViewHeight;
            const FString Hit = Frames->GetFrameName(Frames->HitTestFrames((Rect.X+Rect.Z*.5f)*Scale,(Rect.Y+Rect.W*.5f)*Scale));
            auto Row=MakeShared<FJsonObject>(); Row->SetNumberField(TEXT("x"),Rect.X); Row->SetNumberField(TEXT("y"),Rect.Y); Row->SetNumberField(TEXT("width"),Rect.Z); Row->SetNumberField(TEXT("height"),Rect.W);
            Row->SetStringField(TEXT("hit"),Hit); Row->SetBoolField(TEXT("inViewport"),bInViewport);
            Row->SetBoolField(TEXT("wheelEnabled"),Frames->IsFrameMouseWheelEnabled(Handle));
            Row->SetBoolField(TEXT("mouseEnabled"),Frames->IsFrameMouseEnabled(Handle));
            Row->SetStringField(TEXT("wheelHit"),Frames->GetFrameName(Frames->HitTestFrames((Rect.X+Rect.Z*.5f)*Frames->GetScreenScale(),(Rect.Y+Rect.W*.5f)*Frames->GetScreenScale(),true)));
            if(const auto* Def=Frames->GetFrameDef(Handle)) { Row->SetNumberField(TEXT("level"),Def->FrameLevel); Row->SetNumberField(TEXT("strata"),int32(Def->Strata)); Row->SetBoolField(TEXT("hidden"),Def->bHidden); Row->SetBoolField(TEXT("hiddenSpecified"),Def->bHiddenSpecified); Row->SetBoolField(TEXT("drawn"),Frames->IsFrameDrawn(Handle)); }
            auto* Text=Handle>=0?Frames->GetPrimaryTextWidget(Handle):Frames->GetNamedFontString(Name);
            if(Text)
            {
                Row->SetStringField(TEXT("text"),Text->GetText().ToString()); Row->SetNumberField(TEXT("fontSize"),Text->GetFont().Size);
                Row->SetNumberField(TEXT("opacity"),Text->GetRenderOpacity()); Row->SetNumberField(TEXT("visibility"),int32(Text->GetVisibility()));
                Row->SetStringField(TEXT("desired"),Text->GetDesiredSize().ToString()); Row->SetStringField(TEXT("color"),Text->GetColorAndOpacity().GetSpecifiedColor().ToString());
                if(const auto* Slot=Cast<UCanvasPanelSlot>(Text->Slot)) { Row->SetStringField(TEXT("slotSize"),Slot->GetSize().ToString()); Row->SetStringField(TEXT("slotPosition"),Slot->GetPosition().ToString()); }
            }
            FString ExpectedText;
            if (Step->TryGetStringField(TEXT("expectedText"), ExpectedText) && (!Text || !Text->IsVisible() ||
                !Frames->IsFrameDrawn(Handle) || Text->GetDesiredSize().X <= 0 || Text->GetDesiredSize().Y <= 0 ||
                !Text->GetText().ToString().Contains(ExpectedText, ESearchCase::CaseSensitive)))
            {
                Failure = FString::Printf(TEXT("Expected painted text '%s' in '%s'"), *ExpectedText, *Name);
                Finish(C, false);
                return;
            }
            bool bPaintedTexture = false;
            if(const auto* Image=Frames->GetNamedTexture(Name))
            {
                const auto& Brush=Image->GetBrush(); auto* Resource=Brush.GetResourceObject();
                Row->SetStringField(TEXT("resource"),GetNameSafe(Resource)); Row->SetStringField(TEXT("resourceClass"),Resource?Resource->GetClass()->GetName():TEXT(""));
                Row->SetNumberField(TEXT("opacity"),Image->GetRenderOpacity()); Row->SetNumberField(TEXT("visibility"),int32(Image->GetVisibility()));
                Row->SetNumberField(TEXT("drawAs"),int32(Brush.DrawAs)); Row->SetStringField(TEXT("color"),Image->GetColorAndOpacity().ToString());
                Row->SetStringField(TEXT("geometry"),Image->GetCachedGeometry().GetLocalSize().ToString());
                if(const FBox2D UV=Brush.GetUVRegion(); UV.bIsValid) { Row->SetStringField(TEXT("uvMin"),UV.Min.ToString()); Row->SetStringField(TEXT("uvMax"),UV.Max.ToString()); }
                if(auto* Material=Cast<UMaterialInstanceDynamic>(Resource))
                {
                    Row->SetStringField(TEXT("material"),GetNameSafe(Material->Parent));
                    Resource=Material->K2_GetTextureParameterValue(TEXT("Image")); Row->SetStringField(TEXT("imageTexture"),GetNameSafe(Resource));
                    for(const auto Parameter:{TEXT("Desaturation"),TEXT("OpaqueImage"),TEXT("Circle")}) { float Value=0; Material->GetScalarParameterValue(FMaterialParameterInfo(Parameter),Value); Row->SetNumberField(Parameter,Value); }
                }
                if(const auto* Texture=Cast<UTexture2D>(Resource))
                {
                    Row->SetNumberField(TEXT("textureWidth"),Texture->GetSizeX()); Row->SetNumberField(TEXT("textureHeight"),Texture->GetSizeY()); Row->SetBoolField(TEXT("textureResource"),Texture->GetResource()!=nullptr);
                    const FVector2D Geometry = Image->GetCachedGeometry().GetLocalSize();
                    bPaintedTexture = bInViewport && Texture->GetResource() && Geometry.X > 0 && Geometry.Y > 0
                        && Brush.DrawAs != ESlateBrushDrawType::NoDrawType && Image->GetColorAndOpacity().A > 0.05f;
                    for (const UWidget* Parent = Image; bPaintedTexture && Parent; Parent = Parent->GetParent())
                        bPaintedTexture = Parent->IsVisible() && Parent->GetRenderOpacity() > 0.05f;
                }
            }
            bool bRequirePaintedTexture = false;
            FString ExpectedHit;
            Step->TryGetBoolField(TEXT("requirePaintedTexture"), bRequirePaintedTexture);
            Row->SetBoolField(TEXT("paintedTexture"), bPaintedTexture);
            const bool bExpectedHit = Step->TryGetStringField(TEXT("expectedHit"), ExpectedHit);
            if ((bRequirePaintedTexture && !bPaintedTexture) ||
                (bExpectedHit && (!bInViewport || !Frames->IsFrameDrawn(Handle) || Hit != ExpectedHit)))
            {
                Inspections->SetObjectField(Name, Row);
                Failure = FString::Printf(TEXT("Expected an on-screen painted texture or clickable frame '%s'"), *Name);
                Finish(C, false);
                return;
            }
            if (const auto* Bar = Frames->GetStatusBarWidget(Handle))
                Row->SetNumberField(TEXT("percent"), Bar->GetPercent());
            if (Name == TEXT("MainMenuExpBar"))
            {
                if (const auto* Player = Handler.EntityManager.GetLocalPlayer())
                {
                    Row->SetNumberField(TEXT("xp"), Player->GetField(PlayerField::XP));
                    Row->SetNumberField(TEXT("xpMax"), Player->GetField(PlayerField::NEXT_LEVEL_XP));
                    Row->SetNumberField(TEXT("playerLevel"), Player->GetLevel());
                }
            }
            FString Label = Name;
            Step->TryGetStringField(TEXT("label"), Label);
            if (Handle<0)
            {
                const UWidget* Region=Text;
                if (!Region) Region=Frames->GetNamedTexture(Name);
                const bool Drawn=Region && Region->IsVisible() && Frames->IsRegionOwnerDrawn(Name) && Frames->IsRegionAnchored(Name);
                Row->SetBoolField(TEXT("drawn"),Drawn);
                bool Expected=false;
                if (Step->TryGetBoolField(TEXT("expectedDrawn"),Expected) && Drawn!=Expected)
                {
                    Failure=FString::Printf(TEXT("Unexpected rendered state for %s"),*Name);
                    Finish(C,false);
                    return;
                }
            }
            Inspections->SetObjectField(Label,Row); Done=true;
        }
        else if(Op==TEXT("assert_key_state"))
        {
            const FKey Key(*Step->GetStringField(TEXT("name")));
            if(C.IsInputKeyDown(Key)!=Step->GetBoolField(TEXT("down"))) { Failure=TEXT("Unexpected routed key state"); Finish(C,false); return; } Done=true;
        }
        else if(Op==TEXT("input_text"))
        {
            const auto Focused=FSlateApplication::IsInitialized()?FSlateApplication::Get().GetKeyboardFocusedWidget():nullptr;
            const bool FrameCapture=C.UIManager->GetFrameManager()->GetCharacterCaptureFrame()>=0;
            if(!FrameCapture && (!Focused || !Focused->GetType().ToString().Contains(TEXT("EditableText")))) { Failure=TEXT("Text input requires a focused editor or keyboard-enabled frame"); Finish(C,false); return; }
            TGuardValue<bool> Synthetic(C.bProbeSyntheticKeyboard,true);
            TGuardValue<bool> AllowText(InputGuard->SyntheticText,true);
            auto& Slate=FSlateApplication::Get();
            for(const TCHAR Ch:Step->GetStringField(TEXT("text")))
                if(Ch=='\n')
                {
                    const FKeyEvent Enter(EKeys::Enter,FModifierKeysState(),0,false,0,0);
                    Slate.ProcessKeyDownEvent(Enter); Slate.ProcessKeyUpEvent(Enter);
                }
                else Slate.ProcessKeyCharEvent(FCharacterEvent(Ch,FModifierKeysState(),uint32(0),false));
            Done=true;
        }
        else if(Op==TEXT("input_key"))
        {
            const FKey Key(*Step->GetStringField(TEXT("name"))); if(!Key.IsValid()) { Failure=TEXT("Invalid native input key"); Finish(C,false); return; }
            TGuardValue<bool> Synthetic(C.bProbeSyntheticKeyboard,true);
            bool Slate=false; Step->TryGetBoolField(TEXT("slate"),Slate);
            const bool Release=Step->GetStringField(TEXT("event"))==TEXT("release");
            if(Slate)
            {
                const auto Focused=FSlateApplication::IsInitialized()?FSlateApplication::Get().GetKeyboardFocusedWidget():nullptr;
                if(!Focused || !Focused->GetType().ToString().Contains(TEXT("EditableText"))) {Failure=TEXT("Slate input requires a focused editor"); Finish(C,false); return;}
                TGuardValue<bool> AllowText(InputGuard->SyntheticText,true);
                const FKeyEvent Event(Key,FModifierKeysState(),0,false,0,0);
                if(Release) FSlateApplication::Get().ProcessKeyUpEvent(Event); else FSlateApplication::Get().ProcessKeyDownEvent(Event);
            }
            else
            {
#if !UE_BUILD_SHIPPING
                if (Key.IsModifierKey())
                {
                    if (Release) HeldModifiers.Remove(Key);
                    else HeldModifiers.Add(Key);
                }
#endif
                C.InputKey(FInputKeyEventArgs::CreateSimulated(Key,Release?IE_Released:IE_Pressed,1.f));
            }
            Done=true;
        }
        else if(Op==TEXT("key"))
        {
            const FString Key=Step->GetStringField(TEXT("name"));
            if(Key==TEXT("Escape")) C.OnEscapeKey();
            else if(Key==TEXT("B")) C.OnBagKey();
            else if(Key==TEXT("C")) C.OnCharacterKey();
            else if(Key==TEXT("P")) C.OnSpellbookKey();
            else if(Key==TEXT("N")) C.OnTalentKey();
            else if(Key==TEXT("L")) C.OnQuestLogKey();
            else if(Key==TEXT("M")) C.OnToggleMap();
            else if(Key==TEXT("Enter")) C.OnEnterKey();
            else { Failure=TEXT("Unsupported UI probe key"); Finish(C,false); return; }
            Done=true;
        }
        else if(Op==TEXT("combat_text"))
        {
            int32 Active=0; uint64 Incoming=0,Outgoing=0;
            FWowCombatTextUi::GetCounts(C.UIManager->GetLuaVM()->GetState(),Active,Incoming,Outgoing);
            double MinIncoming=0,MinOutgoing=0,MinActive=0;
            Step->TryGetNumberField(TEXT("minimumIncoming"),MinIncoming);
            Step->TryGetNumberField(TEXT("minimumOutgoing"),MinOutgoing);
            Step->TryGetNumberField(TEXT("minimumActive"),MinActive);
            if(bInvoked || (Incoming>=MinIncoming && Outgoing>=MinOutgoing && Active>=MinActive))
            {
                FString Capture; Step->TryGetStringField(TEXT("capture"),Capture);
                const FString Path=Output/(Capture+TEXT(".png"));
                if(!bInvoked)
                {
                    const auto Row=MakeShared<FJsonObject>();
                    Row->SetNumberField(TEXT("incoming"),Incoming); Row->SetNumberField(TEXT("outgoing"),Outgoing); Row->SetNumberField(TEXT("active"),Active);
                    Inspections->SetObjectField(FString::Printf(TEXT("combatText:%d"),Index),Row);
                    if(!Capture.IsEmpty()) FScreenshotRequest::RequestScreenshot(Path,true,false);
                    bInvoked=true;
                }
                Done=Capture.IsEmpty() || IFileManager::Get().FileSize(*Path)>0;
            }
        }
        else if (Op==TEXT("observe_daze_run"))
        {
            Done=ObserveDazeRun(C,*Step,Now);
            if (!Failure.IsEmpty()) { Finish(C,false); return; }
        }
        else if (Op==TEXT("capture"))
        {
            bool RequireDialogHover = false;
            Step->TryGetBoolField(TEXT("requireDialogHover"), RequireDialogHover);
            const auto Hovered = ExpectedDialogHover.Pin();
            if (RequireDialogHover && (!Hovered || !Hovered->IsHovered()))
            {
                Failure = TEXT("Dialog control lost hover before its screenshot");
                Finish(C,false);
                return;
            }
            const FString Name = Step->GetStringField(TEXT("name"));
            const FString Path = Output / (Name + TEXT(".png"));
#if !UE_BUILD_SHIPPING
            bool bAuditMount = false;
            Step->TryGetBoolField(TEXT("mountPhase"), bAuditMount);
            const FString AuditLabel = bAuditMount ? TEXT("mount-phase:") + Name : FString();
#endif
            if (!bInvoked)
            {
#if !UE_BUILD_SHIPPING
                if (bAuditMount && (IFileManager::Get().FileExists(*Path) ||
                    !BeginMountPhaseCapture(C, Handler.EntityManager.LocalPlayerGuid, AuditLabel)))
                {
                    Failure = TEXT("Mount phase capture requires a fresh screenshot and the local Golden Gryphon");
                    Finish(C, false);
                    return;
                }
#endif
                FScreenshotRequest::RequestScreenshot(Path, true, false);
                bInvoked = true;
            }
            else
            {
                Done = IFileManager::Get().FileSize(*Path) > 0;
#if !UE_BUILD_SHIPPING
                if (bAuditMount)
                {
                    const TSharedPtr<FJsonObject>* Row = nullptr;
                    Done = Done && Inspections->TryGetObjectField(AuditLabel, Row);
                    if (Done)
                    {
                        StopMountPhaseCapture();
                        if (!(*Row)->GetBoolField(TEXT("valid")))
                        {
                            Failure = TEXT("Golden Gryphon pose was unavailable when the screenshot was processed");
                            Finish(C, false);
                            return;
                        }
                    }
                }
#endif
            }
        }
        else { Failure=TEXT("Unknown probe operation: ")+Op; Finish(C,false); return; }
        if (Done)
        {
#if !UE_BUILD_SHIPPING
            if (bMeasureFirstControllable)
            {
                if (Op == TEXT("wait_world") && !WaitWorldFrame) WaitWorldFrame.Emplace();
                if (Op == TEXT("wait_floor") && !WaitFloorFrame) WaitFloorFrame.Emplace();
            }
#endif
            const auto Result=MakeShared<FJsonObject>(); Result->SetStringField(TEXT("op"),Op);
            if (Op==TEXT("profile"))
            {
                FString ProfileLabel;
                if (Step->TryGetStringField(TEXT("label"), ProfileLabel)) Result->SetStringField(TEXT("label"), ProfileLabel);
                const auto Metrics=MakeShared<FJsonObject>();
                for (auto& Column:Profile)
                {
                    auto& Values=Column.Value; Values.Sort(); double Sum=0; for (double Value:Values) Sum+=Value;
                    const auto Metric=MakeShared<FJsonObject>();
                    Metric->SetNumberField(TEXT("samples"),Values.Num()); Metric->SetNumberField(TEXT("mean"),Sum/Values.Num());
                    Metric->SetNumberField(TEXT("median"),Values[Values.Num()/2]); Metric->SetNumberField(TEXT("p95"),Values[FMath::FloorToInt((Values.Num()-1)*.95)]);
                    Metric->SetNumberField(TEXT("max"),Values.Last());
                    Metric->SetNumberField(TEXT("p99"),Values[FMath::Clamp(FMath::CeilToInt(Values.Num()*.99)-1,0,Values.Num()-1)]);
                    Metric->SetNumberField(TEXT("above50"),Values.FilterByPredicate([](double Value){return Value>50;}).Num());
                    Metrics->SetObjectField(Column.Key,Metric);
                }
                Result->SetObjectField(TEXT("profile"),Metrics); Profile.Reset();
                const auto Memory=FPlatformMemory::GetStats();
                Result->SetNumberField(TEXT("privateMiB"),Memory.UsedVirtual/1048576.);
                Result->SetNumberField(TEXT("workingSetMiB"),Memory.UsedPhysical/1048576.);
            }
            Result->SetNumberField(TEXT("seconds"),Now-StepStarted); Result->SetStringField(TEXT("target"),FString::Printf(TEXT("%llu"),C.TargetGuid));
            Result->SetNumberField(TEXT("quests"),Handler.QuestLog.Num());
            if (LastEquippedItem) Result->SetNumberField(TEXT("equippedItem"),LastEquippedItem);
            if (const auto* Target=Handler.EntityManager.Find(C.TargetGuid)) Result->SetNumberField(TEXT("targetHealth"),Target->GetHealth());
            Results.Add(MakeShared<FJsonValueObject>(Result)); ++Index; StepStarted=0; bInvoked=false;
#if !UE_BUILD_SHIPPING
            // Exit Now can request shutdown during the mouse release. Save the
            // result in this frame, before the next Tick can be skipped.
            if (Index == Steps.Num() && Spec->HasTypedField<EJson::Object>(TEXT("qaExpectedNaturalExit")))
                Finish(C, true, true);
#endif
        }
    }
};

void AWowGameplayController::InitializeGameplayProbe()
{
    if (!bGameplayProbeChecked)
    {
        bGameplayProbeChecked=true; FString Path;
        if (FParse::Value(FCommandLine::Get(),TEXT("gameplayprobe="),Path)) GameplayProbe=MakeShared<FWowGameplayProbe>(Path);
    }
}

#if !UE_BUILD_SHIPPING
bool AWowGameplayController::IsProbeModifierDown(const FKey& Key) const
{
    return GameplayProbe && !GameplayProbe->bFinished && GameplayProbe->HeldModifiers.Contains(Key);
}

void AWowGameplayController::MarkGameplayProbeWorldVerify()
{
    static const bool bStreamProfile = FParse::Param(FCommandLine::Get(), TEXT("wowstreamprofile"));
    if (!GameplayProbe && !bStreamProfile) return;
    InitializeGameplayProbe();
    if (GameplayProbe && GameplayProbe->bMeasureFirstControllable && !GameplayProbe->WorldVerifyFrame)
        GameplayProbe->WorldVerifyFrame.Emplace();
}

void AWowGameplayController::ObserveGameplayProbeInput(bool bGamePaused)
{
    GameplayProbe->ObserveInput(*this, bGamePaused);
}
#endif

void AWowGameplayController::TickGameplayProbe()
{
    InitializeGameplayProbe();
    if (GameplayProbe.IsValid()) GameplayProbe->Tick(*this);
}
