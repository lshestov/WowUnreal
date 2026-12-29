#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
#include "../LuaApi/LuaApiRegistry.h"
#include "Components/CanvasPanel.h"
#include "Formats/Dbc/DbcStore.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/ScopeExit.h"
#include "Mpq/MpqManager.h"
#include "UObject/StrongObjectPtr.h"
#include "WowConnectionManager.h"
#include "WowEventSystem.h"
#include "WowFrameManager.h"
#include "WowLuaVM.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowPetSpellbookCooldownTest, "WowUnreal.Hud.PetSpellbookCooldown",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowPetSpellbookCooldownTest::RunTest(const FString&)
{
    auto& Dbc = FDbcStore::Get();
    if (!Dbc.IsLoaded() || !Dbc.IsDeferredLoaded())
    {
        FString DataPath;
        FMpqManager Mpq;
        if (!TestTrue(TEXT("Load the original spellbook definitions"),
            FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath) && Mpq.Initialize(DataPath))) return false;
        if (!Dbc.IsLoaded()) Dbc.LoadAll(Mpq);
        if (!Dbc.IsDeferredLoaded()) Dbc.LoadDeferred(Mpq);
    }
    TStrongObjectPtr<UWowConnectionManager> Connection{NewObject<UWowConnectionManager>()};
    TStrongObjectPtr<UCanvasPanel> Canvas{NewObject<UCanvasPanel>()};
    FWowFrameManager Frames;
    FWowEventSystem Events;
    FWowLuaContext Context;
    FWowLuaVM Lua;
    if (!TestTrue(TEXT("Initialize Lua"), Lua.Initialize(false))) return false;
    WowLuaApi::RegisterAll(Lua.GetState());
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT { WowLuaApi::ClearContext(Lua.GetState()); };

    auto& Handler = Connection->PacketHandler;
    auto& Entities = Handler.EntityManager;
    Context.ConnectionManager = Connection.Get();
    Context.EntityManager = &Entities;
    Context.EventSystem = &Events;
    Context.FrameManager = &Frames;
    Events.SetLuaVM(&Lua);
    Events.SetFrameManager(&Frames);
    Frames.SetEventSystem(&Events);
    Frames.Initialize(Canvas.Get());
    Events.CreateFrameObject(Frames.FindFrame(TEXT("UIParent")), TEXT("UIParent"));

    constexpr uint32 Growl = 14916;
    constexpr uint32 Bite = 17253;
    constexpr uint64 OwnerGuid = 1;
    constexpr uint64 BoarGuid = 0xF140000000000002ULL;
    Entities.LocalPlayerGuid = OwnerGuid;
    auto& Owner = Entities.PromoteToTyped(OwnerGuid, WowTypeMask::UNIT | WowTypeMask::PLAYER);
    Owner.SetField(UnitField::BYTES_0, 1 | (3u << 8));
    Owner.SetField(UnitField::SUMMON, uint32(BoarGuid & 0xFFFFFFFFULL));
    Owner.SetField(UnitField::SUMMON + 1, uint32(BoarGuid >> 32));
    Entities.PromoteToTyped(BoarGuid, WowTypeMask::UNIT);
    const auto Append = [](TArray<uint8>& Data, auto Value) {
        Data.Append(reinterpret_cast<const uint8*>(&Value), sizeof(Value));
    };

    // The learned list and the action bar are separate fields in SMSG_PET_SPELLS.
    const uint32 GrowlAction = Growl | (uint32(WowPetActionType::DISABLED) << 24);
    const uint32 BiteAction = Bite | (uint32(WowPetActionType::DISABLED) << 24);
    TArray<uint8> Book;
    Append(Book, BoarGuid);
    Append(Book, uint16(5));
    Append(Book, uint32(0));
    Book.Append({0, 0, 0, 0});
    for (int32 Slot = 1; Slot <= WOW_PET_ACTION_SLOT_COUNT; ++Slot) Append(Book, Slot == 4 ? GrowlAction : 0u);
    Book.Add(3);
    Append(Book, GrowlAction);
    Append(Book, uint32(18728 | (uint32(WowPetActionType::PASSIVE) << 24)));
    Append(Book, BiteAction);
    Book.Add(0);
    Handler.HandlePacket(WowOpcode::SMSG_PET_SPELLS, Book);

    int32 PlayerUpdates = 0;
    const FDelegateHandle PetEvent = Handler.OnPetCooldownEvent.AddLambda([&]() { Events.FirePetCooldownUpdate(); });
    const FDelegateHandle PlayerEvent = Handler.OnSpellCooldown.AddLambda([&](uint32, float) { ++PlayerUpdates; });
    ON_SCOPE_EXIT {
        Handler.OnPetCooldownEvent.Remove(PetEvent);
        Handler.OnSpellCooldown.Remove(PlayerEvent);
    };
    TestTrue(TEXT("Hunter Growl is learned in pet book slot two and slotted on bar button four"),
        Lua.ExecuteString(TEXT(R"LUA(
            assert(HasPetSpells() == 2 and FindSpellBookSlotByID(14916, true) == 2)
            assert(FindSpellBookSlotByID(17253, true) == 1 and not FindSpellBookSlotByID(18728,true))
            local f = CreateFrame('Frame', nil, UIParent)
            events, recent = {}, {}
            for _, name in ipairs({'PET_BAR_UPDATE_COOLDOWN', 'SPELL_UPDATE_COOLDOWN', 'ACTIONBAR_UPDATE_COOLDOWN'}) do
                f:RegisterEvent(name)
            end
            f:SetScript('OnEvent', function(_, event)
                events[event] = (events[event] or 0) + 1
                recent[event] = {GetSpellCooldown(2, 'pet')}
            end)
        )LUA")));

    const auto Start = [&](uint64 Guid, uint32 Duration) {
        TArray<uint8> Data;
        Append(Data, Guid);
        Data.Add(0);
        Append(Data, Growl);
        Append(Data, Duration);
        Handler.HandlePacket(WowOpcode::SMSG_SPELL_COOLDOWN, Data);
    };
    Start(BoarGuid, 5000);
    TestTrue(TEXT("Book and pet bar share the real Growl timer and notification"),
        Lua.ExecuteString(TEXT(R"LUA(
            local start,duration,enabled = GetSpellCooldown(2,'pet')
            local barStart,barDuration,barEnabled = GetPetActionCooldown(4)
            assert(start > 0 and duration == 5 and enabled == 1)
            assert(start == barStart and duration == barDuration and enabled == barEnabled)
            local tip = CreateFrame('GameTooltip', 'PetBookTestTip', UIParent)
            tip:SetOwner(UIParent, 'ANCHOR_NONE')
            assert(tip:SetSpell(2,'pet'))
            assert(select(3,tip:GetSpell())==14916)
            assert(not tip:SetSpell(3,'pet') and not tip:IsShown())
            assert(GetSpellCooldown(14916) == start and GetSpellCooldown(2,'PET') == start)
            assert(events.SPELL_UPDATE_COOLDOWN == 1 and events.PET_BAR_UPDATE_COOLDOWN == 1)
            assert(recent.SPELL_UPDATE_COOLDOWN[1] == start and events.ACTIONBAR_UPDATE_COOLDOWN == 1)
            originalGrowlStart = start
        )LUA")));

    Handler.KnownSpells.Add(Growl);
    Start(OwnerGuid, 80000);
    TArray<uint8> Adjust;
    Append(Adjust, Growl);
    Append(Adjust, BoarGuid);
    Append(Adjust, int32(-2000));
    Handler.HandlePacket(WowOpcode::SMSG_MODIFY_COOLDOWN, Adjust);
    TestTrue(TEXT("0491 moves the duration origin and dispatches book refresh after committing the change"),
        Lua.ExecuteString(TEXT(R"LUA(
            local start,duration,enabled = GetSpellCooldown(2,'pet')
            assert(start == originalGrowlStart - 2 and duration == 5 and enabled == 1)
            assert(recent.SPELL_UPDATE_COOLDOWN[1] == start and recent.PET_BAR_UPDATE_COOLDOWN[1] == start)
            assert(events.SPELL_UPDATE_COOLDOWN == 2 and events.PET_BAR_UPDATE_COOLDOWN == 2)
            assert(select(2,GetSpellCooldown(14916)) == 80)
            assert(select(2,GetSpellCooldown(1,'pet')) == 0)
        )LUA")));

    TArray<uint8> Clear;
    Append(Clear, Growl);
    Append(Clear, BoarGuid);
    Handler.HandlePacket(WowOpcode::SMSG_CLEAR_COOLDOWN, Clear);
    TestTrue(TEXT("Clearing the hunter spell shows ready in both places without touching the player's timer"),
        Lua.ExecuteString(TEXT(R"LUA(
            local start,duration,enabled = GetSpellCooldown(2,'pet')
            assert(start == 0 and duration == 0 and enabled == 1 and GetPetActionCooldown(4) == 0)
            assert(events.SPELL_UPDATE_COOLDOWN == 3 and events.PET_BAR_UPDATE_COOLDOWN == 3)
            assert(select(2,GetSpellCooldown(14916)) == 80)
        )LUA")));
    TestEqual(TEXT("Pet packets never fired the player cooldown delegate"), PlayerUpdates, 1);
    Owner.SetField(UnitField::SUMMON, 0);
    Owner.SetField(UnitField::SUMMON + 1, 0);
    TestTrue(TEXT("A cached spell list from a dismissed pet cannot keep the book available"),
        Lua.ExecuteString(TEXT("assert(HasPetSpells()==nil and GetSpellCooldown(2,'pet')==0)")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowPlayerSharedSpellbookCooldownTest, "WowUnreal.Hud.PlayerSharedSpellbookCooldown",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowPlayerSharedSpellbookCooldownTest::RunTest(const FString&)
{
    auto& Dbc = FDbcStore::Get();
    FMpqManager Mpq;
    if (!Dbc.IsLoaded() || !Dbc.IsDeferredLoaded())
    {
        FString DataPath;
        if (!FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath) || !Mpq.Initialize(DataPath))
        {
            AddError(TEXT("This test requires the original Spell.dbc from -wowdata."));
            return false;
        }
        if (!Dbc.IsLoaded()) Dbc.LoadAll(Mpq);
        if (!Dbc.IsDeferredLoaded()) Dbc.LoadDeferred(Mpq);
    }

    constexpr uint32 Mastery = 16166;
    constexpr uint32 Swiftness = 16188;
    const auto* Spell = Dbc.Spells().GetById(Mastery);
    if (!TestTrue(TEXT("Elemental Mastery has category recovery only"),
        Spell && Spell->Category == 1202 && Spell->RecoveryTime == 0 && Spell->CategoryRecoveryTime == 180000))
        return false;

    TStrongObjectPtr<UWowConnectionManager> Connection{NewObject<UWowConnectionManager>()};
    FWowLuaContext Context;
    FWowLuaVM Lua;
    if (!TestTrue(TEXT("Initialize Lua"), Lua.Initialize(false))) return false;
    auto& Handler = Connection->PacketHandler;
    Handler.EntityManager.LocalPlayerGuid = 1;
    auto& Player = Handler.EntityManager.PromoteToTyped(1, WowTypeMask::UNIT | WowTypeMask::PLAYER);
    Player.SetField(UnitField::BYTES_0, 2 | (7u << 8)); // Orc shaman.
    Handler.KnownSpells.Append({Mastery, Swiftness});
    Handler.ActionButtons = {Mastery};
    Context.ConnectionManager = Connection.Get();
    Context.EntityManager = &Handler.EntityManager;
    WowLuaApi::RegisterAll(Lua.GetState());
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT { WowLuaApi::ClearContext(Lua.GetState()); };

    Handler.TrackLocalSpellCooldownRequest(7, Mastery);
    // Packed object and caster GUIDs, counter, spell, flags, time, no hits or targets.
    Handler.HandlePacket(WowOpcode::SMSG_SPELL_GO, {1, 1, 1, 1, 7,
        uint8(Mastery & 0xFFu), uint8((Mastery >> 8) & 0xFFu), 0, 0, 0, 1, 0, 0,
        0x10, 0x20, 0x30, 0x40, 0, 0, 0, 0, 0, 0});
    TestTrue(TEXT("Before 0135 the player spellbook and action see the held shared timer"),
        Lua.ExecuteString(TEXT(R"LUA(
            local a, ad, ae = GetActionCooldown(1)
            assert(a > 0 and ad == 180 and ae == 0)
            local s, d, e = GetSpellCooldown(16166)
            assert(s >= a and d == ad and e == ae, ('spell (%f, %f, %d)'):format(s, d, e))
            local slot = assert(FindSpellBookSlotByID(16166))
            local _, bd, be = GetSpellCooldown(slot, 'spell')
            assert(bd == ad and be == ae)
            local _, nd, ne = GetSpellCooldown(16188)
            assert(nd == ad and ne == ae)
        )LUA")));

    // SMSG_COOLDOWN_EVENT carries spell ID and the full local GUID.
    Handler.HandlePacket(WowOpcode::SMSG_COOLDOWN_EVENT,
        {uint8(Mastery & 0xFFu), uint8((Mastery >> 8) & 0xFFu), 0, 0, 1, 0, 0, 0, 0, 0, 0, 0});
    TestTrue(TEXT("After 0135 both queries share the same running interval"),
        Lua.ExecuteString(TEXT(R"LUA(
            local a, ad, ae = GetActionCooldown(1)
            local s, d, e = GetSpellCooldown(16166)
            local n, nd, ne = GetSpellCooldown(16188)
            assert(a > 0 and ad == 180 and ae == 1)
            assert(s == a and d == ad and e == ae)
            assert(n == a and nd == ad and ne == ae)
        )LUA")));
    return true;
}
#endif
