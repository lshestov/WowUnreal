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
#include "WowFrameManager.h"
#include "WowEventSystem.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowCompanionActionPickupTest, "WowUnreal.Hud.CompanionActionPickup",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowCompanionActionPickupTest::RunTest(const FString&)
{
    auto& Dbc = FDbcStore::Get();
    if (!Dbc.IsLoaded() || !Dbc.IsDeferredLoaded())
    {
        FString DataPath;
        FMpqManager Mpq;
        if (!FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath) || !Mpq.Initialize(DataPath))
        {
            AddError(TEXT("This test requires the original spell and skill DBCs from -wowdata."));
            return false;
        }
        if (!Dbc.IsLoaded()) Dbc.LoadAll(Mpq);
        if (!Dbc.IsDeferredLoaded()) Dbc.LoadDeferred(Mpq);
    }

    constexpr uint32 BombayCat = 10673;
    constexpr uint32 OrangeTabbyCat = 10676;
    constexpr uint32 BlackStallion = 470;
    constexpr uint32 BrownHorse = 458;
    constexpr uint32 Renew = 139;
    TStrongObjectPtr<UWowConnectionManager> Client{NewObject<UWowConnectionManager>()};
    Client->State = EWowSessionState::WorldInGame;
    Client->WorldSocket = MakeShared<FWowWorldSocket, ESPMode::ThreadSafe>();
    auto& Queue = Client->WorldSocket->SendQueue;
    auto& Handler = Client->PacketHandler;
    Handler.KnownSpells = {OrangeTabbyCat, BrownHorse, BombayCat, BlackStallion, Renew};
    Handler.ActionButtons.SetNumZeroed(144);
    Handler.ActionButtons[0] = Renew;

    FWowLuaContext Context;
    Context.ConnectionManager = Client.Get();
    Context.EntityManager = &Handler.EntityManager;
    FWowLuaVM Lua;
    if (!TestTrue(TEXT("Initialize Lua"), Lua.Initialize(false))) return false;
    WowLuaApi::RegisterAll(Lua.GetState());
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT { WowLuaApi::ClearContext(Lua.GetState()); };

    const auto PacketEquals = [&](uint8 Slot, uint32 PackedAction)
    {
        FWowWorldSocket::FQueuedPacket Packet;
        if (!Queue.Dequeue(Packet) || Packet.Opcode != WowOpcode::CMSG_SET_ACTION_BUTTON || Packet.Frame.Num() != 11)
            return false;
        const TArray<uint8> Payload(Packet.Frame.GetData() + 6, 5);
        FPacketReader Reader(Payload);
        return Reader.ReadU8() == Slot && Reader.ReadU32() == PackedAction;
    };

    TestTrue(TEXT("Companion slots match the spellbook, and malformed or out-of-range arguments preserve the held spell"),
        Lua.ExecuteString(TEXT(R"LUA(
            assert(GetNumCompanions('critter') == 2 and GetNumCompanions('MOUNT') == 2)
            assert(select(3, GetCompanionInfo('CRITTER', 1)) == 10673)
            assert(select(3, GetCompanionInfo('MOUNT', 2)) == 458)
            assert(select(5, GetCompanionInfo('mount', 2)) == nil)
            assert(select('#', GetCompanionInfo('critter', 3)) == 0)
            assert(select('#', GetCompanionCooldown('mount', 3)) == 0)
            assert(not pcall(DismissCompanion, 'OTHER'))
            DismissCompanion('mount')
            DismissCompanion('critter')
            PickupCompanion('critter', 1)
            assert(CursorHasSpell())
            for _, api in ipairs({PickupCompanion, GetCompanionInfo, GetCompanionCooldown, CallCompanion}) do
                assert(not pcall(api, 'OTHER', 1))
                assert(not pcall(api, 'CRITTER', {}))
                assert(not pcall(api, 'CRITTER', 0))
                assert(not pcall(api, 'CRITTER'))
            end
            for _, index in ipairs({-1, 3, 10673, 1e100, math.huge, 0/0}) do
                PickupCompanion('CRITTER', index)
                local kind, slot, book = GetCursorInfo()
                assert(kind == 'companion' and slot == 1 and book == 'CRITTER')
            end
            PickupCompanion('CRITTER', 1)
            assert(not GetCursorInfo() and not CursorHasSpell())
            PickupCompanion('CRITTER', 1)
            PickupCompanion('MOUNT', 2)
            assert(not GetCursorInfo() and not CursorHasSpell())
        )LUA")) && Queue.IsEmpty());

    TestTrue(TEXT("Cat and horse persist as spell actions and expose the companion tuple"),
        Lua.ExecuteString(TEXT(R"LUA(
            PickupCompanion('CRITTER', 1); PlaceAction(11)
            local kind, slot, book, id = GetActionInfo(11)
            assert(kind == 'companion' and slot == 1 and book == 'CRITTER' and id == 10673)
            PickupCompanion('mount', '2')
            kind, slot, book = GetCursorInfo()
            assert(kind == 'companion' and slot == 2 and book == 'MOUNT' and CursorHasSpell())
            PlaceAction(12)
            kind, slot, book, id = GetActionInfo(12)
            assert(kind == 'companion' and slot == 2 and book == 'MOUNT' and id == 458)
            assert(not GetCursorInfo())
        )LUA")) && PacketEquals(10, BombayCat) && PacketEquals(11, BrownHorse) && Queue.IsEmpty());

    Handler.KnownSpells.Remove(BlackStallion);
    TestTrue(TEXT("Action and cursor report the current mount slot after an earlier mount is removed"),
        Lua.ExecuteString(TEXT(R"LUA(
            local kind, slot, book, id = GetActionInfo(12)
            assert(kind == 'companion' and slot == 1 and book == 'MOUNT' and id == 458)
            PickupAction(12)
            kind, slot, book = GetCursorInfo()
            assert(kind == 'companion' and slot == 1 and book == 'MOUNT' and not HasAction(12))
            ClearCursor()
            assert(not GetCursorInfo())
        )LUA")) && PacketEquals(11, 0) && Queue.IsEmpty());

    TestTrue(TEXT("Regular spell action info stays compatible and companion pickup clears a held spell"),
        Lua.ExecuteString(TEXT(R"LUA(
            local kind, id = GetActionInfo(1)
            assert(kind == 'spell' and id == 139 and select('#', GetActionInfo(1)) == 2)
            PickupAction(1)
            assert(GetCursorInfo() == 'spell' and CursorHasSpell())
            PickupCompanion('CRITTER', 1)
            assert(not GetCursorInfo() and not CursorHasSpell() and not HasAction(1))
        )LUA")) && PacketEquals(0, 0) && Queue.IsEmpty());
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowCompanionCreaturePreviewTest, "WowUnreal.Hud.CompanionCreaturePreview",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowCompanionCreaturePreviewTest::RunTest(const FString&)
{
    FWowLuaContext Context;
    FWowFrameManager Frames;
    Context.FrameManager = &Frames;
    FWowLuaVM Lua;
    if (!TestTrue(TEXT("Initialize Lua"), Lua.Initialize(false))) return false;
    FWowEventSystem Events;
    Events.SetLuaVM(&Lua);
    Context.EventSystem = &Events;
    WowLuaApi::RegisterAll(Lua.GetState());
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT { WowLuaApi::ClearContext(Lua.GetState()); };
    Events.CreateFrameObject(1, TEXT("CompanionPreviewTest"));

    TArray<uint32> Entries;
    int64 FrameHandle = -1;
    Frames.OnCreatureModelEntry = [&](int64 Handle, uint32 Entry) {
        FrameHandle = Handle;
        Entries.Add(Entry);
    };
    const TArray<uint32> Expected{7385, 308, 0};
    return TestTrue(TEXT("SetCreature sends template entries through the model callback and rejects invalid input"),
        Lua.ExecuteString(TEXT(R"LUA(
            local model = CompanionPreviewTest
            model:SetCreature(7385)
            assert(not pcall(model.SetCreature, model, 1e100))
            assert(not pcall(model.SetCreature, model, {}))
            model:SetCreature(308)
            model:SetCreature(0)
        )LUA")) && FrameHandle == 1 && Entries == Expected);
}
#endif
