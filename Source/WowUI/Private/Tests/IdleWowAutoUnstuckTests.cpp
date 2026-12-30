#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
#include "../LuaApi/LuaApiRegistry.h"
#include "Formats/Dbc/DbcStore.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/ScopeExit.h"
#include "Mpq/MpqManager.h"
#include "Net/WowWorldSocket.h"
#include "UObject/StrongObjectPtr.h"
#include "WowConnectionManager.h"
#include "WowLuaVM.h"
#include "WowOpcodes.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowAutoUnstuckTest, "WowUnreal.Hud.AutoUnstuck",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowAutoUnstuckTest::RunTest(const FString&)
{
    auto& Dbc = FDbcStore::Get();
    if (!Dbc.IsLoaded())
    {
        FString DataPath;
        FMpqManager Mpq;
        if (!TestTrue(TEXT("Load the original 12340 spell data"),
            FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath) &&
            Mpq.Initialize(DataPath) && Dbc.LoadAll(Mpq))) return false;
    }

    constexpr uint32 Unstuck = 7355;
    const auto* Spell = Dbc.Spells().GetById(Unstuck);
    if (!TestTrue(TEXT("The learned Wrath Stuck spell has effect 84 and no explicit targets"),
        Spell && Spell->Effect[0] == 84 && Spell->Targets == 0)) return false;

    const TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    Connection->State = EWowSessionState::WorldInGame;
    Connection->WorldSocket = MakeShared<FWowWorldSocket, ESPMode::ThreadSafe>();
    auto& Socket = *Connection->WorldSocket;
    auto& Handler = Connection->PacketHandler;
    auto& Entities = Handler.EntityManager;
    constexpr uint64 PlayerGuid = 1;
    constexpr uint64 SelectedGuid = 0xF130000015001234ull;
    Entities.LocalPlayerGuid = PlayerGuid;
    Entities.PromoteToTyped(PlayerGuid, WowTypeMask::PLAYER | WowTypeMask::UNIT).SetField(UnitField::HEALTH, 100);
    Entities.PromoteToTyped(SelectedGuid, WowTypeMask::UNIT).SetField(UnitField::HEALTH, 100);
    Connection->TargetGuid = SelectedGuid;

    FWowLuaVM Lua;
    if (!TestTrue(TEXT("Initialize the production Lua bindings"), Lua.Initialize())) return false;
    FWowLuaContext Context;
    Context.ConnectionManager = Connection.Get();
    Context.EntityManager = &Entities;
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT { WowLuaApi::ClearContext(Lua.GetState()); };

    int32 TargetResolutionCalls = 0;
    Connection->ResolveFriendlySpellTarget.BindLambda([&](uint32, uint64, bool) -> TOptional<uint64>
    {
        ++TargetResolutionCalls;
        return PlayerGuid;
    });

    Handler.HandlePacket(WowOpcode::SMSG_INITIAL_SPELLS, {0, 1, 0, 0x74, 0, 0, 0, 0, 0, 0, 0});
    TestTrue(TEXT("An unrelated known spell cannot stand in for Stuck"),
        Lua.ExecuteString(TEXT("assert(select('#', Stuck()) == 0)")) && Socket.SendQueue.IsEmpty());

    const auto CheckCast = [&](uint32 ExpectedCounter)
    {
        if (!TestTrue(TEXT("Invoke the bound Stuck function"), Lua.ExecuteString(TEXT("Stuck()")))) return;
        FWowWorldSocket::FQueuedPacket Wire;
        if (!TestTrue(TEXT("Exactly one CMSG_CAST_SPELL with the ten-byte body"),
            Socket.SendQueue.Dequeue(Wire) && Wire.Opcode == WowOpcode::CMSG_CAST_SPELL &&
            Wire.Frame.Num() == 16 && Socket.SendQueue.IsEmpty())) return;

        FPacketReader Reader(Wire.Frame.GetData() + 6, 10);
        TestEqual(TEXT("Normal player cast counter"), uint32(Reader.ReadU8()), ExpectedCounter);
        TestEqual(TEXT("Known Stuck spell ID"), Reader.ReadU32(), Unstuck);
        TestEqual(TEXT("Normal cast flags"), uint32(Reader.ReadU8()), 0u);
        TestEqual(TEXT("No unit, self, ground, or item target is attached"), Reader.ReadU32(), 0u);
        TestEqual(TEXT("No target GUID bytes"), Reader.Remaining(), 0);
        TestEqual(TEXT("Cast remains associated with ordinary server results"),
            Handler.LocalCastRequests.FindRef(uint8(ExpectedCounter)), Unstuck);
        TestEqual(TEXT("Selection remains unchanged"), uint64(Connection->GetTargetGuid()), SelectedGuid);
    };

    Handler.HandlePacket(WowOpcode::SMSG_INITIAL_SPELLS, {
        0, 2, 0, 0xBB, 0x1C, 0, 0, 0, 0, 0x74, 0, 0, 0, 0, 0, 0, 0});
    CheckCast(0);
    Handler.HandlePacket(WowOpcode::SMSG_REMOVED_SPELL, {0xBB, 0x1C, 0, 0});
    TestTrue(TEXT("Removing Stuck immediately disables the command"),
        Lua.ExecuteString(TEXT("Stuck()")) && Socket.SendQueue.IsEmpty());

    Handler.HandlePacket(WowOpcode::SMSG_LEARNED_SPELL, {0xBB, 0x1C, 0, 0, 0, 0});
    Connection->State = EWowSessionState::WorldHaveCharList;
    TestTrue(TEXT("A known spell cannot send outside the world"),
        Lua.ExecuteString(TEXT("Stuck()")) && Socket.SendQueue.IsEmpty());
    Connection->State = EWowSessionState::WorldInGame;
    CheckCast(1);
    int32 DirectErrors = 0;
    Handler.OnDirectCastFailureMessage.BindLambda([&](const FWowCombatEntry& Failure)
    {
        ++DirectErrors;
        TestTrue(TEXT("Private failure carries the requested spell and cooldown reason"),
            Failure.Spell == Unstuck && Failure.Source == PlayerGuid && Failure.Values.Num() == 1 &&
            Failure.Values[0].String == TEXT("SPELL_FAILED_NOT_READY"));
    });
    const auto BeforeFailure = Handler.CombatHistory.End();
    Handler.HandlePacket(WowOpcode::SMSG_CAST_FAILED, {3, 0xBB, 0x1C, 0, 0, 67});
    Handler.HandlePacket(WowOpcode::SMSG_CAST_FAILED, {0, 0xBB, 0x1C, 0, 0, 27});
    TestEqual(TEXT("An unrelated counter and DONT_REPORT give no error"), DirectErrors, 0);
    Handler.HandlePacket(WowOpcode::SMSG_CAST_FAILED, {1, 0xBB, 0x1C, 0, 0, 67});
    TestEqual(TEXT("A hidden cast gives a private cooldown message"), DirectErrors, 1);
    TestTrue(TEXT("The hidden cast stays out of the combat log"), Handler.CombatHistory.End() == BeforeFailure);
    Handler.OnDirectCastFailureMessage.Unbind();
    TestEqual(TEXT("Ordinary selection and self-cast resolution are never consulted"), TargetResolutionCalls, 0);
    return true;
}
#endif
