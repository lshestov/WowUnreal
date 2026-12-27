#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
#include "../LuaApi/LuaApiRegistry.h"
#include "../WowModifiedClicks.h"
#include "InputCoreTypes.h"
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
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowAutoSelfCastTest, "WowUnreal.Hud.AutoSelfCastTargetPreference",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FWowAutoSelfCastTest::RunTest(const FString&)
{
    auto& Dbc = FDbcStore::Get();
    if (!Dbc.IsDeferredLoaded())
    {
        FString Path;
        FMpqManager Mpq;
        if (!TestTrue(TEXT("Load original Wrath DBCs"), FParse::Value(FCommandLine::Get(), TEXT("wowdata="), Path)
            && Mpq.Initialize(Path))) return false;
        if (!Dbc.IsLoaded()) Dbc.LoadAll(Mpq);
        Dbc.LoadDeferred(Mpq);
    }
    constexpr uint32 Renew = 139;
    constexpr uint32 Fireball = 133;
    if (!TestTrue(TEXT("The original Renew and Fireball are available"),
        Dbc.Spells().GetById(Renew) && Dbc.Spells().GetById(Fireball))) return false;

    TStrongObjectPtr<UWowConnectionManager> Client{NewObject<UWowConnectionManager>()};
    Client->State = EWowSessionState::WorldInGame;
    Client->WorldSocket = MakeShared<FWowWorldSocket, ESPMode::ThreadSafe>();
    auto& Socket = *Client->WorldSocket;
    auto& Handler = Client->PacketHandler;
    auto& Entities = Handler.EntityManager;
    Entities.LocalPlayerGuid = 1;
    auto& Player = Entities.PromoteToTyped(1, WowTypeMask::PLAYER | WowTypeMask::UNIT);
    auto& Enemy = Entities.PromoteToTyped(2, WowTypeMask::UNIT);
    auto& Friend = Entities.PromoteToTyped(3, WowTypeMask::PLAYER | WowTypeMask::UNIT);
    Player.SetField(UnitField::FACTIONTEMPLATE, 1);
    Enemy.SetField(UnitField::FACTIONTEMPLATE, 14);
    Friend.SetField(UnitField::FACTIONTEMPLATE, 1);
    Player.SetField(UnitField::HEALTH, 50);
    Enemy.SetField(UnitField::HEALTH, 50);
    Friend.SetField(UnitField::HEALTH, 50);
    Handler.KnownSpells.Add(Renew);
    Handler.KnownSpells.Add(Fireball);
    Handler.ActionButtons.Add(Renew);
    FWowLuaVM Lua;
    if (!TestTrue(TEXT("Initialize FrameXML Lua"), Lua.Initialize())) return false;
    FWowLuaContext Context;
    Context.ConnectionManager = Client.Get();
    Context.EntityManager = &Entities;
    Context.FocusGuid = Enemy.Guid;
    bool bAlt = false;
    bool bControl = false;
    Context.KeyDown = [&](const FKey& Key) { return (bAlt && Key == EKeys::LeftAlt) || (bControl && Key == EKeys::LeftControl); };
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT { WowLuaApi::ClearContext(Lua.GetState()); };
    Client->ResolveFriendlySpellTarget.BindLambda([&](uint32 Spell, uint64 Target, bool bAutoSelf)
    { return WowLuaApi::ResolveFriendlySpellTarget(&Context, Spell, Target, bAutoSelf); });
    Client->OnResolveActionTarget.BindLambda([&](uint64 Selected)
    { return WowModifiedClicks::ActionTarget(Lua.GetState(), Selected); });
    const auto Cast = [&](uint32 ExpectedSpell, uint64 ExpectedTarget)
    {
        FWowWorldSocket::FQueuedPacket Packet;
        if (!Socket.SendQueue.Dequeue(Packet) || Packet.Opcode != WowOpcode::CMSG_CAST_SPELL ||
            Packet.Frame.Num() < 16) return false;
        TArray<uint8> Payload(Packet.Frame.GetData() + 6, Packet.Frame.Num() - 6);
        FPacketReader Reader(Payload);
        Reader.ReadU8();
        const uint32 Spell = Reader.ReadU32();
        Reader.ReadU8();
        const uint32 Mask = Reader.ReadU32();
        const uint64 Target = Mask ? Reader.ReadPackedGuid() : 0;
        return Spell == ExpectedSpell && Mask == (ExpectedTarget ? 2u : 0u) && Target == ExpectedTarget &&
            Reader.Remaining() == 0 && Socket.SendQueue.IsEmpty();
    };
    TestTrue(TEXT("12340 defaults to automatic self cast"),
        Lua.ExecuteString(TEXT("assert(GetCVar('autoSelfCast') == '1' and GetCVarDefault('autoSelfCast') == '1')")));
    TestTrue(TEXT("With no selection the action slot casts on self"),
        Client->UseActionSlot(0) && Cast(Renew, 1) && Client->GetTargetGuid() == 0);
    Client->TargetGuid = Enemy.Guid;
    TestTrue(TEXT("Hostile selection falls back to self without selecting self"),
        Lua.ExecuteString(TEXT("CastSpellByID(139)")) && Cast(Renew, 1) && Client->GetTargetGuid() == int64(Enemy.Guid));
    Client->PendingGroundSpell = 42940;
    TestTrue(TEXT("Off replaces the ground reticle and waits without a server fallback packet"),
        Lua.ExecuteString(TEXT("SetCVar('autoSelfCast', '0'); CastSpellByID(139); assert(SpellIsTargeting())")) &&
        Client->HasPendingFriendlySpell() && !Client->HasPendingGroundSpell() && Socket.SendQueue.IsEmpty());
    TestTrue(TEXT("A manual friendly unit cast preserves the selected enemy"),
        Lua.ExecuteString(TEXT("SpellTargetUnit('player'); assert(not SpellIsTargeting())")) &&
        Cast(Renew, 1) && Client->GetTargetGuid() == int64(Enemy.Guid));
    Client->TargetGuid = 0;
    TestTrue(TEXT("Off without selection also waits for a target and can be canceled"),
        Lua.ExecuteString(TEXT("CastSpellByID(139); assert(SpellIsTargeting()); SpellStopTargeting(); assert(not SpellIsTargeting())")) &&
        Socket.SendQueue.IsEmpty());

    TestTrue(TEXT("A rejected TargetUnit candidate leaves an empty selection empty"), Lua.ExecuteString(TEXT(
        "CastSpellByID(139); TargetUnit('focus'); assert(SpellIsTargeting()); SpellStopTargeting()")) &&
        Client->GetTargetGuid() == 0 && Socket.SendQueue.IsEmpty());
    Client->TargetGuid = Enemy.Guid;
    TestTrue(TEXT("Query an active friendly cursor without sending a packet"), Lua.ExecuteString(TEXT(
        "CastSpellByID(139); assert(SpellIsTargeting()); "
        "assert(SpellCanTargetUnit('player') == 1 and SpellCanTargetUnit('target') == nil)")) && Socket.SendQueue.IsEmpty());
    TestTrue(TEXT("TargetUnit rejects a hostile candidate without changing selection or closing the cursor"),
        Lua.ExecuteString(TEXT("TargetUnit('target'); assert(SpellIsTargeting())")) &&
        Client->GetTargetGuid() == int64(Enemy.Guid) && Socket.SendQueue.IsEmpty());
    TestTrue(TEXT("TargetUnit directs the spell without emitting SET_SELECTION"),
        Lua.ExecuteString(TEXT("TargetUnit('player'); assert(not SpellIsTargeting() and SpellCanTargetUnit('player') == nil)")) &&
        Cast(Renew, 1) && Client->GetTargetGuid() == int64(Enemy.Guid));
    TestTrue(TEXT("UseAction preserves the unit passed by SecureActionButton"),
        Lua.ExecuteString(TEXT("UseAction(1, 'player'); assert(not SpellIsTargeting())")) &&
        Cast(Renew, 1) && Client->GetTargetGuid() == int64(Enemy.Guid));
    TestTrue(TEXT("An absent explicit unit does not fall back to the selection"),
        Lua.ExecuteString(TEXT("UseAction(1, 'party4'); assert(not SpellIsTargeting())")) && Socket.SendQueue.IsEmpty());
    TestTrue(TEXT("CastSpell honors the spellbook self argument"),
        Lua.ExecuteString(TEXT("CastSpell(assert(FindSpellBookSlotByID(139)), 'spell', true); assert(not SpellIsTargeting())")) &&
        Cast(Renew, 1) && Client->GetTargetGuid() == int64(Enemy.Guid));

    TestTrue(TEXT("Enable the CVar again through FrameXML"), Lua.ExecuteString(TEXT("SetCVar('autoSelfCast', '1')")));
    Client->TargetGuid = Friend.Guid;
    TestTrue(TEXT("A usable friendly selection stays the cast target"), Client->UseActionSlot(0) && Cast(Renew, 3));
    TestTrue(TEXT("Explicit macro target is not rewritten"), Lua.ExecuteString(TEXT("CastSpellByID(139, 'focus')")) && Cast(Renew, 2));
    bAlt = true;
    TestTrue(TEXT("SELFCAST overrides a friendly selection"), Client->UseActionSlot(0) && Cast(Renew, 1));
    bAlt = false;
    bControl = true;
    TestTrue(TEXT("FOCUSCAST precedes the automatic fallback"),
        Lua.ExecuteString(TEXT("SetModifiedClick('FOCUSCAST', 'CTRL')")) && Client->UseActionSlot(0) && Cast(Renew, 2));
    bControl = false;
    Client->TargetGuid = Enemy.Guid;
    TestTrue(TEXT("Harmful spells preserve their enemy target"),
        Lua.ExecuteString(TEXT("CastSpellByID(133)")) && Cast(Fireball, 2));
    return true;
}
#endif
