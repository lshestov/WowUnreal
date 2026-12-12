#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "Async/Async.h"
#include "HAL/Event.h"
#include "Net/WowWorldSocket.h"
#include "SocketSubsystem.h"
#include "Sockets.h"
#include "UObject/StrongObjectPtr.h"
#include "WowConnectionManager.h"
#include "WowOpcodes.h"

namespace
{
constexpr double PeerCloseDeadlineSeconds = 5.0;
constexpr uint16 AuthChallenge = 0x01ec;
constexpr uint16 AuthResponse = 0x01ee;
constexpr uint16 CharacterList = 0x003b;
constexpr uint16 LogoutComplete = 0x004d;

struct FWorldLoopback
{
    TStrongObjectPtr<UWowConnectionManager> Client{NewObject<UWowConnectionManager>()};
    TSharedPtr<FWowWorldSocket, ESPMode::ThreadSafe> Current;
    FUniqueSocket Peer;
    FWowAuthCrypt PeerCrypt;
    double Deadline = 0.0;
    double InterruptedAt = 0.0;
    TArray<double> Losses;
    int32 Logouts = 0;
    int32 LateDeliveries = 0;
    int32 CancelledDeliveries = 0;
    bool bGameThreadDelivery = true;
    bool bFailed = false;

    bool Send(uint16 Opcode, const TArray<uint8>& Body, bool bEncrypted = true, int32 MissingBodyBytes = 0)
    {
        const uint16 Size = uint16(Body.Num() + 2);
        TArray<uint8> Frame{uint8(Size >> 8), uint8(Size), uint8(Opcode), uint8(Opcode >> 8)};
        // The server encrypts headers with the same stream the client uses to decrypt them.
        if (bEncrypted) PeerCrypt.DecryptRecv(Frame.GetData(), Frame.Num());
        const int32 BodyBytes = Body.Num() - MissingBodyBytes;
        if (BodyBytes) Frame.Append(Body.GetData(), BodyBytes);
        int32 Sent = 0;
        return Peer->Send(Frame.GetData(), Frame.Num(), Sent) && Sent == Frame.Num();
    }

    void SetDeadline() { Deadline = FPlatformTime::Seconds() + PeerCloseDeadlineSeconds; }
    bool HasTime() const { return FPlatformTime::Seconds() < Deadline; }
};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowWorldSocketRecoveryTest, "WowUnreal.Network.WorldSocketRecovery",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowWorldSocketRecoveryTest::RunTest(const FString&)
{
    ISocketSubsystem* Sockets = ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM);
    if (!TestNotNull(TEXT("Platform socket subsystem"), Sockets)) return false;
    const auto Address = Sockets->CreateInternetAddr(FNetworkProtocolTypes::IPv4);
    Address->SetIp(0x7f000001u);
    Address->SetPort(0);
    auto Listener = Sockets->CreateUniqueSocket(NAME_Stream, TEXT("Wow world loopback listener"), FNetworkProtocolTypes::IPv4);
    if (!TestTrue(TEXT("Listen on an ephemeral loopback port"), Listener && Listener->Bind(*Address) && Listener->Listen(1)))
        return false;
    const TSharedPtr<FSocket> SharedListener = MakeShareable(Listener.Release(), FSocketDeleter(Sockets));

    const auto Fixture = MakeShared<FWorldLoopback>();
    const TWeakPtr<FWorldLoopback> Weak = Fixture;
    Fixture->Client->OnWorldConnectionLost.AddLambda([Weak]
    {
        if (const auto Live = Weak.Pin())
        {
            Live->bGameThreadDelivery &= IsInGameThread();
            Live->Losses.Add(FPlatformTime::Seconds());
        }
    });
    Fixture->Client->OnLogoutComplete.AddLambda([Weak]
    {
        if (const auto Live = Weak.Pin()) ++Live->Logouts;
    });

    enum class ECase : uint8 { IdleClose, PartialPacket, WriteFailure, Logout };
    struct FCase { ECase Mode; const TCHAR* Name; int32 ExpectedLosses; };
    const FCase Cases[] = {{ECase::IdleClose, TEXT("idle FIN"), 1}, {ECase::PartialPacket, TEXT("FIN within payload"), 2},
        {ECase::WriteFailure, TEXT("write failure"), 3}, {ECase::Logout, TEXT("normal logout"), 3}};

    for (const FCase Case : Cases)
    {
        ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, Fixture, SharedListener, Sockets, Case]
        {
            if (Fixture->bFailed) return true;
            auto& Client = *Fixture->Client;
            const auto Old = Fixture->Current;
            Fixture->Peer.Reset();
            auto& Realm = Client.CachedRealms.AddDefaulted_GetRef();
            Realm.Name = TEXT("Local socket fixture");
            Realm.Address = TEXT("127.0.0.1");
            Realm.Port = SharedListener->GetPortNo();
            Realm.RealmId = 1;
            Client.CachedAccountName = TEXT("LOOPBACK");
            Client.SessionKey.Init(17, 40);
            Client.SelectRealm(0);
            Fixture->Current = Client.WorldSocket;

            if (!Fixture->Current || !SharedListener->Wait(ESocketWaitConditions::WaitForRead, FTimespan::FromSeconds(1)))
            {
                AddError(TEXT("Client failed to connect to the loopback listener"));
                Fixture->bFailed = true;
                return true;
            }
            Fixture->Peer = FUniqueSocket(SharedListener->Accept(TEXT("Wow world loopback peer")), FSocketDeleter(Sockets));
            TArray<uint8> Challenge;
            Challenge.SetNumZeroed(40);
            Challenge[0] = 1;
            Fixture->PeerCrypt = FWowAuthCrypt();
            Fixture->PeerCrypt.Init(Client.SessionKey);
            Fixture->bFailed = !TestTrue(TEXT("Send realm challenge and encrypted authorization"),
                Fixture->Peer && Fixture->Send(AuthChallenge, Challenge, false) && Fixture->Send(AuthResponse, {0x0c}));
            if (Case.Mode == ECase::PartialPacket && Old)
            {
                // Deliberately deliver a late terminal event after a replacement has started.
                AsyncTask(ENamedThreads::GameThread, [Old, Fixture]
                {
                    ++Fixture->LateDeliveries;
                    Old->OnConnectionLost.ExecuteIfBound(*Old);
                });
            }
            Fixture->SetDeadline();
            return true;
        }));

        ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, Fixture, Case]
        {
            if (Fixture->bFailed) return true;
            auto& Client = *Fixture->Client;
            if (Client.GetState() != EWowSessionState::WorldAuthenticated)
            {
                if (Fixture->HasTime()) return false;
                AddError(TEXT("The current loopback session did not authenticate"));
                Fixture->bFailed = true;
                return true;
            }
            if (Case.Mode == ECase::PartialPacket)
            {
                TestEqual(TEXT("Deliver the stale terminal event"), Fixture->LateDeliveries, 1);
                TestEqual(TEXT("Ignore the prior socket while authenticating the replacement"), Fixture->Losses.Num(), 1);
            }
            Client.EnterWorld(65);
            TArray<uint8> Position;
            Position.SetNumZeroed(20);
            Position[0] = 1;
            Fixture->bFailed = !TestTrue(TEXT("Send encrypted login verification"),
                Fixture->Send(WowOpcode::SMSG_LOGIN_VERIFY_WORLD, Position));
            Fixture->SetDeadline();
            return true;
        }));

        ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, Fixture, Case]
        {
            if (Fixture->bFailed) return true;
            auto& Client = *Fixture->Client;
            if (Client.GetState() != EWowSessionState::WorldInGame)
            {
                if (Fixture->HasTime()) return false;
                AddError(TEXT("The current loopback session did not enter the world"));
                Fixture->bFailed = true;
                return true;
            }
            Client.PacketHandler.PetActionBar.PetGuid = 66;
            Client.PacketHandler.ActionButtons.Add(78);
            Client.TargetGuid = 67;
            Fixture->InterruptedAt = FPlatformTime::Seconds();
            Fixture->SetDeadline();
            switch (Case.Mode)
            {
            case ECase::IdleClose:
                // Keep the peer's read half open so this is a FIN with no unread-data reset.
                Fixture->bFailed = !TestTrue(TEXT("Close the idle peer's send stream"),
                    Fixture->Peer->Shutdown(ESocketShutdownMode::Write));
                break;
            case ECase::PartialPacket:
                Fixture->bFailed = !TestTrue(TEXT("Send a header and some of its payload, then FIN"),
                    Fixture->Send(LogoutComplete, {1, 2, 3, 4}, true, 2) &&
                    Fixture->Peer->Shutdown(ESocketShutdownMode::Write));
                break;
            case ECase::WriteFailure:
                // The peer keeps its send half open, so the client must discover the error on Send.
                Fixture->bFailed = !TestTrue(TEXT("Disable client writes on its own TCP socket"),
                    Fixture->Current->Socket->Shutdown(ESocketShutdownMode::Write));
                Client.SendKeepAlive();
                break;
            case ECase::Logout:
                Client.RequestLogout();
                Fixture->bFailed = !TestTrue(TEXT("Send the server's logout completion"),
                    Fixture->Send(LogoutComplete, {}));
                break;
            }
            return true;
        }));

        ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, Fixture, Case]
        {
            if (Fixture->bFailed) return true;
            auto& Client = *Fixture->Client;
            if (Case.Mode == ECase::Logout)
            {
                if (Fixture->Logouts == 0 && Fixture->HasTime()) return false;
                Fixture->bFailed = !TestTrue(TEXT("Normal logout requests the roster on the same connection"),
                    Fixture->Logouts == 1 && Client.GetState() == EWowSessionState::WorldRequestingCharList &&
                    Client.WorldSocket == Fixture->Current && Fixture->Send(CharacterList, {0}));
                Fixture->SetDeadline();
            }
            else
            {
                if (Fixture->Losses.Num() < Case.ExpectedLosses && Fixture->HasTime()) return false;
                const double Elapsed = Fixture->Losses.IsEmpty() ? 0.0 : Fixture->Losses.Last() - Fixture->InterruptedAt;
                AddInfo(FString::Printf(TEXT("%s: %.3f seconds to the game-thread notification"), Case.Name, Elapsed));
                Fixture->bFailed = !TestTrue(TEXT("Deliver one terminal notification within five seconds"),
                    Fixture->Losses.Num() == Case.ExpectedLosses && Elapsed >= 0.0 && Elapsed <= PeerCloseDeadlineSeconds);
                TestTrue(TEXT("Stop and close the failed worker before notifying the caller"),
                    Client.GetState() == EWowSessionState::Disconnected && !Client.WorldSocket &&
                    !Fixture->Current->Thread && !Fixture->Current->Socket && Fixture->bGameThreadDelivery);
                TestTrue(TEXT("Discard the old character, pet and action state"),
                    Client.PacketHandler.EntityManager.LocalPlayerGuid == 0 && Client.PacketHandler.PetActionBar.PetGuid == 0 &&
                    Client.PacketHandler.ActionButtons.IsEmpty() && Client.GetTargetGuid() == 0);
                TestEqual(TEXT("The incomplete packet never reached logout handling"), Fixture->Logouts, 0);
            }
            return true;
        }));
    }

    ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, Fixture]
    {
        auto& Client = *Fixture->Client;
        if (!Fixture->bFailed && Client.GetState() != EWowSessionState::WorldHaveCharList && Fixture->HasTime()) return false;
        if (!Fixture->bFailed)
        {
            TestTrue(TEXT("The realm can still return a roster after logout"), Client.GetState() == EWowSessionState::WorldHaveCharList);
            TestTrue(TEXT("Leave a packet incomplete on a peer that stays open"), Fixture->Send(LogoutComplete, {1, 2, 3, 4}, true, 2));
            Fixture->InterruptedAt = FPlatformTime::Seconds();
        }
        return true;
    }));

    ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, Fixture]
    {
        if (!Fixture->bFailed)
        {
            if (FPlatformTime::Seconds() - Fixture->InterruptedAt < 0.05) return false;
            Fixture->Current->DispatchToGameThread([Fixture](FWowWorldSocket&) { ++Fixture->CancelledDeliveries; });
        }

        // Bound cleanup even if a future regression leaves Recv blocking on a silent peer.
        FEventRef Disconnected;
        auto Watchdog = Async(EAsyncExecution::Thread, [&Disconnected, Fixture]
        {
            if (Disconnected->Wait(2000)) return true;
            if (Fixture->Peer) Fixture->Peer->Shutdown(ESocketShutdownMode::ReadWrite);
            return false;
        });
        Fixture->Client->Disconnect();
        Disconnected->Trigger();
        TestTrue(TEXT("Explicit disconnect joins a worker with an open peer"), Watchdog.Get());
        Fixture->InterruptedAt = FPlatformTime::Seconds();
        return true;
    }));

    ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, Fixture]
    {
        if (FPlatformTime::Seconds() - Fixture->InterruptedAt < 0.05) return false;
        TestEqual(TEXT("No duplicate or intentional-disconnect notification"), Fixture->Losses.Num(), 3);
        TestEqual(TEXT("Cancel the queued callback while the old socket is still alive"), Fixture->CancelledDeliveries, 0);
        return true;
    }));
    return true;
}
#endif
