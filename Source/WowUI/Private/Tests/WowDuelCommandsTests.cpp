#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
#include "../LuaApi/LuaApiRegistry.h"
#include "Misc/ScopeExit.h"
#include "Net/WowWorldSocket.h"
#include "UObject/StrongObjectPtr.h"
#include "WowConnectionManager.h"
#include "WowLuaVM.h"
#include "WowOpcodes.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowDuelCommandsTest, "WowUnreal.Hud.DuelCommands",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowDuelCommandsTest::RunTest(const FString&)
{
    const TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    Connection->State = EWowSessionState::WorldInGame;
    Connection->WorldSocket = MakeShared<FWowWorldSocket, ESPMode::ThreadSafe>();
    auto& Socket = *Connection->WorldSocket;
    auto& Packets = Connection->PacketHandler;
    auto& Entities = Packets.EntityManager;
    constexpr uint64 LocalGuid = 1, NamedGuid = 2, NearGuid = 3, CreatureGuid = 4;
    constexpr uint64 ArbiterGuid = 0xF110000000001267ULL;
    constexpr uint32 DuelSpell = 7266;
    constexpr uint32 PlayerMask = WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER;
    Entities.LocalPlayerGuid = LocalGuid;
    auto& Local = Entities.PromoteToTyped(LocalGuid, PlayerMask);
    auto& Named = Entities.PromoteToTyped(NamedGuid, PlayerMask);
    auto& Near = Entities.PromoteToTyped(NearGuid, PlayerMask);
    auto& Creature = Entities.PromoteToTyped(CreatureGuid, WowTypeMask::OBJECT | WowTypeMask::UNIT);
    for (auto* Unit : {&Local, &Named, &Near, &Creature}) Unit->SetField(UnitField::HEALTH, 100);
    Named.Movement.Position = FVector(8, 0, 0);
    Near.Movement.Position = FVector(3, 0, 0);
    Packets.PlayerNameCache.Add(NamedGuid, TEXT("Banktester"));
    Packets.PlayerNameCache.Add(NearGuid, TEXT("Banktestera"));
    Packets.KnownSpells.Add(DuelSpell);
    Connection->TargetGuid = NamedGuid;

    FWowLuaVM Lua;
    if (!TestTrue(TEXT("Initialize the production Lua bindings"), Lua.Initialize())) return false;
    FWowLuaContext Context;
    Context.ConnectionManager = Connection.Get();
    Context.EntityManager = &Entities;
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT { WowLuaApi::ClearContext(Lua.GetState()); };

    const auto Cast = [&](const TCHAR* Code, uint64 Target) {
        if (!TestTrue(TEXT("Send exactly one challenge through the regular cast path"), Lua.ExecuteString(Code))) return;
        FWowWorldSocket::FQueuedPacket Wire;
        if (!TestTrue(TEXT("Challenge uses CMSG_CAST_SPELL"), Socket.SendQueue.Dequeue(Wire)
            && Wire.Opcode == WowOpcode::CMSG_CAST_SPELL && Wire.Frame.Num() >= 18)) return;
        FPacketReader Reader(Wire.Frame.GetData() + 6, Wire.Frame.Num() - 6);
        Reader.ReadU8();
        TestEqual(TEXT("Original normal-duel spell"), Reader.ReadU32(), DuelSpell);
        Reader.ReadU8();
        TestEqual(TEXT("Explicit unit target"), Reader.ReadU32(), 2u);
        TestEqual(TEXT("Chosen player GUID"), Reader.ReadPackedGuid(), Target);
        TestTrue(TEXT("No extra request"), Socket.SendQueue.IsEmpty());
    };
    Cast(TEXT("StartDuel()"), NamedGuid);
    Cast(TEXT("StartDuel('target', 1)"), NamedGuid);
    Cast(TEXT("StartDuel('banktest')"), NearGuid);
    Cast(TEXT("StartDuel('BANKTESTER', 1)"), NamedGuid);
    TestTrue(TEXT("Self, nonexistent exact name and no current duel are no-ops"),
        Lua.ExecuteString(TEXT("StartDuel('player'); StartDuel('Banktest',1); AcceptDuel(); CancelDuel()")) && Socket.SendQueue.IsEmpty());
    Connection->TargetGuid = CreatureGuid;
    TestTrue(TEXT("A creature cannot be challenged"), Lua.ExecuteString(TEXT("StartDuel()")) && Socket.SendQueue.IsEmpty());
    Connection->TargetGuid = 0;
    TestTrue(TEXT("Blank command does not select a random player"), Lua.ExecuteString(TEXT("StartDuel('')")) && Socket.SendQueue.IsEmpty());

    const auto Reply = [&](uint32 ExpectedOpcode) {
        FWowWorldSocket::FQueuedPacket Wire;
        if (!TestTrue(TEXT("Reply contains exactly the arbiter GUID"), Socket.SendQueue.Dequeue(Wire)
            && Wire.Opcode == ExpectedOpcode && Wire.Frame.Num() == 14 && Socket.SendQueue.IsEmpty())) return;
        FPacketReader Reader(Wire.Frame.GetData() + 6, 8);
        TestEqual(TEXT("Full little-endian arbiter GUID"), Reader.ReadU64(), ArbiterGuid);
    };
    auto& Duel = Packets.CurrentDuel;
    Duel.BeginRequest(ArbiterGuid, NamedGuid);
    Connection->SendCancelDuel(int64(ArbiterGuid + 1));
    TestTrue(TEXT("Stale Slate buttons cannot reply to a different request"), Socket.SendQueue.IsEmpty());
    TestTrue(TEXT("Accept once"), Lua.ExecuteString(TEXT("AcceptDuel(); AcceptDuel()")));
    Reply(WowOpcode::CMSG_DUEL_ACCEPTED);
    TestTrue(TEXT("Cancel while the invite is awaiting countdown"), Lua.ExecuteString(TEXT("CancelDuel(); CancelDuel()")));
    Reply(WowOpcode::CMSG_DUEL_CANCELLED);
    TestTrue(TEXT("The server still owns the outcome and the popup cannot reopen"),
        Duel.IsRequestPending() && !Duel.CanAnswerInvite() && !Duel.bInterrupted);
    Packets.HandlePacket(WowOpcode::SMSG_DUEL_COUNTDOWN, {0xB8, 0x0B, 0, 0});
    TestTrue(TEXT("An in-flight countdown keeps the previous cancel reply"), Duel.IsCountdownActive() &&
        Lua.ExecuteString(TEXT("CancelDuel()")) && Socket.SendQueue.IsEmpty());
    Packets.HandlePacket(WowOpcode::SMSG_DUEL_COMPLETE, {0});
    Packets.HandlePacket(WowOpcode::SMSG_DUEL_INBOUNDS, {});
    Packets.HandlePacket(WowOpcode::SMSG_DUEL_COUNTDOWN, {0xB8, 0x0B, 0, 0});
    TestTrue(TEXT("Cancelled phase cannot be revived by stale movement/countdown"), Duel.IsComplete() && Duel.bInterrupted);

    Duel.BeginRequest(ArbiterGuid, LocalGuid);
    TestTrue(TEXT("Challenger cannot accept their own request"), Lua.ExecuteString(TEXT("AcceptDuel()")) && Socket.SendQueue.IsEmpty());
    Duel.MarkActive();
    Packets.HandlePacket(WowOpcode::SMSG_DUEL_WINNER, {0, 'A', 0, 'B', 0});
    TestTrue(TEXT("Another player's duel result does not finish this duel"), Duel.IsInProgress() && !Duel.bHasWinner);
    TestTrue(TEXT("Forfeit during active duel"), Lua.ExecuteString(TEXT("CancelDuel(); CancelDuel()")));
    Reply(WowOpcode::CMSG_DUEL_CANCELLED);
    Packets.HandlePacket(WowOpcode::SMSG_DUEL_COMPLETE, {1});
    Packets.HandlePacket(WowOpcode::SMSG_DUEL_WINNER, {0, 'B', 0, 'A', 0});
    TestTrue(TEXT("Completed duel uses server result and cannot be cancelled again"), Duel.IsComplete() && Duel.bHasWinner
        && Lua.ExecuteString(TEXT("CancelDuel()")) && Socket.SendQueue.IsEmpty());
    return true;
}
#endif
