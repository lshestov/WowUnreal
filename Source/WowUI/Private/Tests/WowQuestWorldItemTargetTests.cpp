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

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowQuestWorldItemTargetTest, "WowUnreal.Hud.QuestWorldItemTarget",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowQuestWorldItemTargetTest::RunTest(const FString&)
{
    auto& Dbc = FDbcStore::Get();
    if (!Dbc.IsLoaded())
    {
        FString DataPath;
        FMpqManager Mpq;
        if (!TestTrue(TEXT("Load the client spell records"), FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath) &&
            Mpq.Initialize(DataPath) && Dbc.LoadAll(Mpq))) return false;
    }
    constexpr uint32 Quest = 553, ItemEntry = 3710, SpellId = 1538;
    constexpr uint64 RodGuid = 0x4000000000002301ull, FlameGuid = 0xF11006E80000512Bull;
    const auto* Spell = Dbc.Spells().GetById(SpellId);
    if (!TestTrue(TEXT("The actual Lock spell requires an explicit game object"),
        Spell && Spell->Effect[0] == 33 && Spell->EffectImplicitTargetA[0] == 23)) return false;

    const TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    Connection->State = EWowSessionState::WorldInGame;
    Connection->WorldSocket = MakeShared<FWowWorldSocket, ESPMode::ThreadSafe>();
    auto& Socket = *Connection->WorldSocket;
    auto& Packets = Connection->PacketHandler;
    auto& Entities = Packets.EntityManager;
    Entities.LocalPlayerGuid = 1;
    auto& Player = Entities.PromoteToTyped(1, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    Player.SetField(PlayerField::PACK_SLOT_START, uint32(RodGuid & 0xFFFFFFFFull));
    Player.SetField(PlayerField::PACK_SLOT_START + 1, uint32(RodGuid >> 32));
    auto& Rod = Entities.PromoteToTyped(RodGuid, WowTypeMask::OBJECT | WowTypeMask::ITEM);
    Rod.Entry = ItemEntry;
    Rod.SetField(ItemField::OWNER, 1);
    Rod.SetField(ItemField::STACK_COUNT, 1);
    Entities.PromoteToTyped(FlameGuid, WowTypeMask::OBJECT | WowTypeMask::GAMEOBJECT).Entry = 1768;
    Packets.ItemTemplates.Add(ItemEntry).UseSpellId = SpellId;
    Packets.QuestLog.AddDefaulted_GetRef().QuestId = Quest;
    Packets.QuestTemplates.Add(Quest).SourceItemId = ItemEntry;

    FWowLuaVM Lua;
    if (!TestTrue(TEXT("Initialize the production quest item binding"), Lua.Initialize())) return false;
    FWowLuaContext Context;
    Context.ConnectionManager = Connection.Get();
    Context.EntityManager = &Entities;
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT { WowLuaApi::ClearContext(Lua.GetState()); };

    TestTrue(TEXT("WatchFrame use arms world targeting without spending a cast"),
        Lua.ExecuteString(TEXT("UseQuestLogSpecialItem(1); assert(SpellIsTargeting())")) &&
        Connection->HasPendingWorldItemSpell() && !Connection->HasPendingItemSpell() && Socket.SendQueue.IsEmpty());
    TestTrue(TEXT("A unit, terrain and a bag item leave the selection active"),
        !Connection->TargetWorldItemSpell(1) && !Connection->TargetWorldItemSpell(0) &&
        !Connection->TargetItemSpell(RodGuid) && Lua.ExecuteString(TEXT(
            "PickupContainerItem(0,1); UseContainerItem(0,1); assert(SpellIsTargeting() and GetCursorInfo()==nil)")) &&
        Connection->HasPendingWorldItemSpell() && Socket.SendQueue.IsEmpty());
    TestTrue(TEXT("SpellStopTargeting cancels without a use packet"),
        Lua.ExecuteString(TEXT("SpellStopTargeting(); assert(not SpellIsTargeting())")) &&
        !Connection->TargetWorldItemSpell(FlameGuid) && Socket.SendQueue.IsEmpty());

    TestTrue(TEXT("Rearm the cursor and click a world object once"),
        Lua.ExecuteString(TEXT("UseQuestLogSpecialItem(1)")) && Connection->TargetWorldItemSpell(FlameGuid) &&
        !Connection->TargetWorldItemSpell(FlameGuid) && Lua.ExecuteString(TEXT("assert(not SpellIsTargeting())")));
    FWowWorldSocket::FQueuedPacket Use;
    if (TestTrue(TEXT("Queue a single CMSG_USE_ITEM"), Socket.SendQueue.Dequeue(Use) &&
        Use.Opcode == WowOpcode::CMSG_USE_ITEM && Use.Frame.Num() >= 30 && Socket.SendQueue.IsEmpty()))
    {
        FPacketReader Reader(Use.Frame.GetData() + 6, Use.Frame.Num() - 6);
        TestEqual(TEXT("Backpack wire bag"), uint32(Reader.ReadU8()), 255u);
        TestEqual(TEXT("Original carried slot"), uint32(Reader.ReadU8()), 23u);
        TestEqual(TEXT("Failed or cancelled clicks consumed no cast counters"), uint32(Reader.ReadU8()), 0u);
        TestEqual(TEXT("Rod's actual use spell"), Reader.ReadU32(), SpellId);
        TestEqual(TEXT("Original rod instance"), Reader.ReadU64(), RodGuid);
        Reader.Skip(5);
        TestEqual(TEXT("Explicit game object mask"), Reader.ReadU32(), 0x0800u);
        TestEqual(TEXT("Clicked flame's packed GUID"), Reader.ReadPackedGuid(), FlameGuid);
        TestEqual(TEXT("No unrelated target fields"), Reader.Remaining(), 0);
    }

    TestTrue(TEXT("A moved rod cannot dispatch through a cached cursor"),
        Lua.ExecuteString(TEXT("UseQuestLogSpecialItem(1); assert(SpellIsTargeting())")));
    Player.SetField(PlayerField::PACK_SLOT_START, 0);
    Player.SetField(PlayerField::PACK_SLOT_START + 1, 0);
    Connection->RefreshItemCursor();
    TestTrue(TEXT("Remove targeting on inventory change before any send"),
        Lua.ExecuteString(TEXT("assert(not SpellIsTargeting())")) && !Connection->TargetWorldItemSpell(FlameGuid) &&
        Socket.SendQueue.IsEmpty());
    return true;
}
#endif
