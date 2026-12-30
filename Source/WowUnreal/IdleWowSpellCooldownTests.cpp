#include "Misc/AutomationTest.h"
#include "Components/CanvasPanel.h"
#include "Components/NativeWidgetHost.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "Formats/Dbc/DbcStore.h"
#include "HAL/PlatformProcess.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/ScopeExit.h"
#include "Mpq/MpqManager.h"
#include "Subsystems/SubsystemCollection.h"
#include "UObject/StrongObjectPtr.h"
#include "WowConnectionManager.h"
#include "WowGameplayController.h"
#include "WowUIManager.h"

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowModifyCooldownTest, "WowUnreal.Network.ModifyCooldown",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowModifyCooldownTest::RunTest(const FString&)
{
    FWowPacketHandler Handler;
    Handler.EntityManager.LocalPlayerGuid = 1;
    int32 Updates = 0;
    Handler.OnSpellCooldown.AddLambda([&](uint32, float) { ++Updates; });
    const uint32 Spirit = 47788;
    const TArray<uint8> Timers{1,0,0,0,0,0,0,0,0, 0xAC,0xBA,0,0, 0x20,0xBF,2,0, 133,0,0,0, 0x30,0x75,0,0};
    Handler.HandlePacket(0x0134, Timers);
    auto Read = [&](uint32 Id){ return Handler.GetActiveSpellCooldown(Id, false); };
    if (!TestTrue(TEXT("Two active individual recoveries"), Read(Spirit) && Read(133))) return false;
    const double Original = Read(Spirit)->Start, Neighbor = Read(133)->Start;
    const TArray<uint8> Reduce{0xAC,0xBA,0,0, 1,0,0,0,0,0,0,0, 0x50,0x52,0xFE,0xFF};
    TArray<uint8> Bad = Reduce;
    Bad[11] = 1;
    Handler.HandlePacket(0x0491, Bad);
    Bad = Reduce;
    Bad.Add(0);
    Handler.HandlePacket(0x0491, Bad);
    Bad.SetNum(15);
    Handler.HandlePacket(0x0491, Bad);
    TestEqual(TEXT("Malformed and foreign deltas have no events"), Updates, 2);
    Handler.HandlePacket(0x0491, Reduce);
    if (!TestNotNull(TEXT("Guardian Spirit remains active"), Read(Spirit))) return false;
    TestEqual(TEXT("Glyph expiry shifts the start by minus 110 seconds"), Read(Spirit)->Start, Original - 110.0);
    TestEqual(TEXT("Duration is unchanged"), Read(Spirit)->Duration, 180.0);
    TestEqual(TEXT("Neighbor was not moved"), Read(133)->Start, Neighbor);
    Handler.HandlePacket(0x0491, {0xAC,0xBA,0,0, 1,0,0,0,0,0,0,0, 0xE8,3,0,0});
    TestTrue(TEXT("Positive millisecond delta extends the same timer"),
        Read(Spirit) && Read(Spirit)->Start == Original - 109.0 && Updates == 4);
    Handler.HandlePacket(0x0491, Reduce);
    TestTrue(TEXT("Negative overshoot leaves no active timer"), !Read(Spirit) && Updates == 5);
    Handler.HandlePacket(0x0491, {0xAC,0xBA,0,0, 1,0,0,0,0,0,0,0, 0x20,0xBF,2,0});
    TestTrue(TEXT("A delayed packet cannot resurrect an elapsed timer"), !Read(Spirit) && Updates == 5);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowServerSpellCooldownTest, "WowUnreal.Hud.ServerSpellCooldown",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FWowServerSpellCooldownTest::RunTest(const FString&)
{
    auto* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!TestNotNull(TEXT("Cooldown test world"), World)) return false;
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    ON_SCOPE_EXIT
    {
        World->DestroyWorld(false);
        GEngine->DestroyWorldContext(World);
    };
    auto* Controller = World->SpawnActor<AWowGameplayController>();
    if (!TestNotNull(TEXT("Spawned the gameplay controller"), Controller)) return false;
    TStrongObjectPtr<UGameInstance> Instance(NewObject<UGameInstance>());
    Controller->UIManager = NewObject<UWowUIManager>(Instance.Get());
    Controller->ConnectionManager = NewObject<UWowConnectionManager>(Controller);
    FSubsystemCollection<UGameInstanceSubsystem> Subsystems;
    UWowUIManager& UI = *Controller->UIManager;
    UI.Initialize(Subsystems);
    ON_SCOPE_EXIT { UI.Deinitialize(); };

    TStrongObjectPtr<UCanvasPanel> Canvas(NewObject<UCanvasPanel>());
    auto& Frames = *UI.GetFrameManager();
    Frames.Initialize(Canvas.Get());
    UI.GetEventSystem()->CreateFrameObject(Frames.FindFrame(TEXT("UIParent")), TEXT("UIParent"));
    Controller->BindEntityEvents();
    auto& Handler = Controller->ConnectionManager->PacketHandler;
    Handler.EntityManager.LocalPlayerGuid = 0x1234;
    Handler.ActionButtons = {133};
    int32 RejectedCasts = 0;
    Handler.OnCastResult.BindLambda([&](uint64 Caster, uint32 Spell, uint8 Counter, bool bSuccess, uint8 Reason)
    {
        if (Caster == 0x1234 && Spell == 133 && Counter == 7 && !bSuccess && Reason == 51)
            ++RejectedCasts;
    });

    const auto CheckLua = [&](const TCHAR* Label, const TCHAR* Script)
    {
        return TestTrue(Label, UI.GetLuaVM()->ExecuteString(Script, TEXT("=ServerSpellCooldown")));
    };
    if (!CheckLua(TEXT("Spellbook and action bar listeners drive their cooldown frames"), TEXT(R"lua(
        bookEvents, actionEvents, bagEvents = 0, 0, 0
        local frame = CreateFrame('Frame', nil, UIParent)
        local book = CreateFrame('Cooldown', 'ServerBookCooldown', UIParent)
        local action = CreateFrame('Cooldown', 'ServerActionCooldown', UIParent)
        for _, name in ipairs({'SPELL_UPDATE_COOLDOWN', 'ACTIONBAR_UPDATE_COOLDOWN', 'BAG_UPDATE'}) do
            frame:RegisterEvent(name)
        end
        frame:SetScript('OnEvent', function(_, event)
            if event == 'SPELL_UPDATE_COOLDOWN' then
                bookEvents = bookEvents + 1
                book:SetCooldown(GetSpellCooldown(133))
            elseif event == 'ACTIONBAR_UPDATE_COOLDOWN' then
                actionEvents = actionEvents + 1
                action:SetCooldown(GetActionCooldown(1))
            elseif event == 'BAG_UPDATE' then
                bagEvents = bagEvents + 1
            end
        end)
    )lua"))) return false;

    // AzerothCore format: full little-endian caster GUID, flags, then spell/duration pairs.
    const TArray<uint8> Fireball = {0x34, 0x12, 0, 0, 0, 0, 0, 0, 0, 133, 0, 0, 0, 0xdc, 0x05, 0, 0};
    Handler.HandlePacket(0x0134, Fireball);
    CheckLua(TEXT("Both APIs and overlays receive the same 1.5-second interval on GetTime's clock"), TEXT(R"lua(
        local s, d, e = GetSpellCooldown(133)
        local a, t, v = GetActionCooldown(1)
        assert(s > 0 and s <= GetTime() and GetTime() < s + d, 'spell start is on the wrong clock')
        assert(d == 1.5 and e == 1, string.format('spell duration %.17g, enabled %s', d, tostring(e)))
        assert(a == s and t == d and v == 1,
            string.format('action start %.17g vs %.17g, duration %.17g vs %.17g, enabled %s', a, s, t, d, tostring(v)))
        assert(ServerBookCooldown.__cooldownStart == s and ServerBookCooldown.__cooldownDuration == d,
            string.format('spell overlay %.17g/%s', ServerBookCooldown.__cooldownStart or 0, tostring(ServerBookCooldown.__cooldownDuration)))
        assert(ServerActionCooldown.__cooldownStart == s and ServerActionCooldown.__cooldownDuration == d,
            string.format('action overlay %.17g/%s', ServerActionCooldown.__cooldownStart or 0, tostring(ServerActionCooldown.__cooldownDuration)))
        assert(bookEvents == 1 and actionEvents == 1 and bagEvents == 0)
        fireballStart = s
    )lua"));

    const auto OverlayVisible = [&](const TCHAR* Name)
    {
        const auto* Panel = Cast<UCanvasPanel>(Frames.GetWidgetForHandle(Frames.FindFrame(Name)));
        if (!Panel || Panel->GetChildrenCount() == 0) return false;
        const auto* Overlay = Cast<UNativeWidgetHost>(Panel->GetChildAt(Panel->GetChildrenCount() - 1));
        return Overlay && Overlay->GetVisibility() == ESlateVisibility::HitTestInvisible;
    };
    TestTrue(TEXT("Both renderer overlays are visible"), OverlayVisible(TEXT("ServerBookCooldown")) && OverlayVisible(TEXT("ServerActionCooldown")));

    TArray<uint8> Other = Fireball;
    Other[7] = 1; // Same low bytes, different full GUID.
    Handler.HandlePacket(0x0134, Other);
    Other = Fireball;
    Other.Add(0); // Incomplete second pair must not update the first pair.
    Handler.HandlePacket(0x0134, Other);
    Other = Fireball;
    Other[13] = Other[14] = 0; // Fireball has no authored individual/category recovery.
    Handler.HandlePacket(0x0134, Other);
    TestEqual(TEXT("Moving is a named gameplay rejection"), FString(Handler.SpellFailureKey(51)), FString(TEXT("SPELL_FAILED_MOVING")));
    TestEqual(TEXT("Reagents have a localized failure key"), FString(Handler.SpellFailureKey(100)), FString(TEXT("SPELL_FAILED_REAGENTS")));
    Handler.HandlePacket(0x0130, {7, 133, 0, 0, 0, 51}); // counter, spell ID, SPELL_FAILED_MOVING
    CheckLua(TEXT("Foreign packets, incomplete lists and cast rejections leave both timers alone"), TEXT(R"lua(
        assert(GetSpellCooldown(133) == fireballStart and GetActionCooldown(1) == fireballStart)
        assert(bookEvents == 1 and actionEvents == 1 and bagEvents == 0)
    )lua"));
    TestEqual(TEXT("Private cast rejection still reaches the cast result callback"), RejectedCasts, 1);
    AddExpectedMessagePlain(TEXT("Spell 133 failed with reason 255"), ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Exact, 1);
    Handler.HandlePacket(0x0130, {8, 133, 0, 0, 0, 255});

    Other = Fireball;
    Other.Append({116, 0, 0, 0, 0xe8, 0x03, 0, 0}); // Frostbolt, 1000 ms.
    Handler.HandlePacket(0x0134, Other);
    CheckLua(TEXT("The full list applies both spell durations"), TEXT("assert(select(2, GetSpellCooldown(133)) == 1.5 and select(2, GetSpellCooldown(116)) == 1)"));

    Handler.HandlePacket(0x01de, {133, 0, 0, 0, 0x34, 0x12, 0, 0, 0, 0, 0, 0});
    CheckLua(TEXT("Explicit clear updates both frames and leaves the second spell active"), TEXT(R"lua(
        assert(GetSpellCooldown(133) == 0 and GetActionCooldown(1) == 0)
        assert(ServerBookCooldown.__cooldownDuration == 0 and ServerActionCooldown.__cooldownDuration == 0)
        assert(select(2, GetSpellCooldown(116)) == 1)
    )lua"));
    TestFalse(TEXT("Clear hides both renderer overlays immediately"), OverlayVisible(TEXT("ServerBookCooldown")) || OverlayVisible(TEXT("ServerActionCooldown")));

    Other = Fireball;
    Other[13] = 20;
    Other[14] = 0;
    Handler.HandlePacket(0x0134, Other);
    FPlatformProcess::Sleep(0.05f);
    Frames.TickCooldowns();
    CheckLua(TEXT("Elapsed cooldowns read as ready on both APIs"), TEXT("assert(GetSpellCooldown(133) == 0 and GetActionCooldown(1) == 0)"));
    TestFalse(TEXT("Elapsed cooldowns hide both renderer overlays"), OverlayVisible(TEXT("ServerBookCooldown")) || OverlayVisible(TEXT("ServerActionCooldown")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowLocalCastSpellCooldownTest, "WowUnreal.Hud.LocalCastSpellCooldown",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FWowLocalCastSpellCooldownTest::RunTest(const FString&)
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
    if (!TestNotNull(TEXT("Frost Nova is present in the Wrath data"), Dbc.Spells().GetById(122))) return false;

    FWowPacketHandler Handler;
    Handler.EntityManager.LocalPlayerGuid = 1;
    int32 Changes = 0;
    Handler.OnSpellCooldown.AddLambda([&](uint32, float) { ++Changes; });
    const auto Duration = [&](uint32 SpellId)
    {
        const auto* Timer = Handler.GetActiveSpellCooldown(SpellId);
        return Timer ? Timer->Duration : 0.0;
    };
    const auto Launch = [&](uint8 Counter, uint32 SpellId, uint8 CastObject = 1, uint8 Caster = 1, uint8 Flags = 0)
    {
        // Packed object/caster GUIDs, counter, spell, cast flags, timestamp, no hits/misses or target.
        Handler.HandlePacket(0x0132, {1, CastObject, 1, Caster, Counter,
            uint8(SpellId), uint8(SpellId >> 8), 0, 0, Flags, 1, 0, 0,
            0x10, 0x20, 0x30, 0x40, 0, 0, 0, 0, 0, 0});
    };
    const TArray<uint8> ClearNova = {122, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0};
    const TArray<uint8> ClearColdSnap = {0xb6, 0x2e, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0};
    const TArray<uint8> OverrideColdSnap = {1, 0, 0, 0, 0, 0, 0, 0, 0, 0xb6, 0x2e, 0, 0, 0xdc, 0x05, 0, 0};

    Launch(7, 122);
    TestEqual(TEXT("An unsolicited local launch starts no timer"), Changes, 0);
    Handler.TrackLocalSpellCooldownRequest(7, 122);
    const int32 BeforeLaunch = Changes;
    Launch(7, 122, 2, 2); // Other caster.
    Launch(7, 122, 2, 1); // Item or other cast object.
    Launch(7, 122, 1, 1, 1); // CAST_FLAG_PENDING.
    TestEqual(TEXT("Foreign, item and triggered launches leave the local request pending"), Changes, BeforeLaunch);
    Launch(7, 122);
    TestEqual(TEXT("A successful Frost Nova uses its 25-second category recovery"), Duration(122), 25.0);
    Launch(7, 122);
    TestEqual(TEXT("A retransmitted launch cannot restart cooldown"), Changes, BeforeLaunch + 1);

    const auto* NovaCategory = Handler.GetActiveSpellCooldown(122);
    if (!TestNotNull(TEXT("Nova category timer"), NovaCategory)) return false;
    const double NovaStart = NovaCategory->Start;
    Handler.HandlePacket(0x0491, {122,0,0,0, 1,0,0,0,0,0,0,0, 0x30,0xF8,0xFF,0xFF});
    NovaCategory = Handler.GetActiveSpellCooldown(122);
    TestTrue(TEXT("The spell's category start follows the signed delta"),
        NovaCategory && NovaCategory->Duration == 25.0 && NovaCategory->Start == NovaStart - 2.0);

    Handler.HandlePacket(0x01de, ClearNova);
    Handler.TrackLocalSpellCooldownRequest(8, 122);
    Handler.HandlePacket(0x0130, {8, 122, 0, 0, 0, 51});
    const int32 AfterRejection = Changes;
    Launch(8, 122);
    TestEqual(TEXT("A rejected cast does not start even if a launch arrives later"), Duration(122), 0.0);
    TestEqual(TEXT("A late launch publishes no timer after rejection"), Changes, AfterRejection);

    Handler.TrackLocalSpellCooldownRequest(9, 133);
    const int32 FireballSent = Changes;
    Launch(9, 133);
    TestEqual(TEXT("Fireball with zero recovery publishes no separate timer"),Changes,FireballSent);
    Handler.TrackLocalSpellCooldownRequest(10, 5384);
    Launch(10, 5384); // Feign Death recovery begins on an event.
    const auto* HeldFeign=Handler.GetActiveSpellCooldown(5384);
    TestTrue(TEXT("Feign Death shows its held recovery before the aura ends"),
        HeldFeign && HeldFeign->bOnHold && HeldFeign->Duration>0);
    TestEqual(TEXT("The held recovery notifies the action bar once"),Changes,FireballSent+1);
    Handler.HandlePacket(WowOpcode::SMSG_COOLDOWN_EVENT,{0x08,0x15,0,0,1,0,0,0,0,0,0,0});
    const auto* ReleasedFeign=Handler.GetActiveSpellCooldown(5384);
    TestTrue(TEXT("The matching 0135 starts the authored recovery"),
        ReleasedFeign && !ReleasedFeign->bOnHold && ReleasedFeign->End()>FPlatformTime::Seconds());
    Handler.TrackLocalSpellCooldownRequest(11, 11958);
    Launch(11, 11958);
    TestEqual(TEXT("Cold Snap uses its own 480-second recovery"), Duration(11958), 480.0);

    Handler.TrackLocalSpellCooldownRequest(12, 11958);
    Handler.HandlePacket(0x0134, OverrideColdSnap);
    const int32 AfterOverride = Changes;
    Launch(12, 11958);
    TestEqual(TEXT("A server cooldown before launch is preserved"), Duration(11958), 1.5);
    TestEqual(TEXT("The predicted timer did not publish over the override"), Changes, AfterOverride);

    Handler.HandlePacket(0x01de, ClearColdSnap);
    Handler.TrackLocalSpellCooldownRequest(13, 11958);
    Launch(13, 11958);
    TestEqual(TEXT("An earlier reset does not suppress a new cast's timer"), Duration(11958), 480.0);
    Handler.HandlePacket(0x0134, OverrideColdSnap);
    TestEqual(TEXT("A server cooldown after launch replaces the authored interval"), Duration(11958), 1.5);

    Handler.TrackLocalSpellCooldownRequest(14, 11958);
    Handler.HandlePacket(0x01de, ClearColdSnap);
    Launch(14, 11958);
    TestEqual(TEXT("A server clear during casting cannot be undone by a late launch"), Duration(11958), 0.0);

    Handler.ResetSpellCooldowns();
    const TArray<uint8> ClearEarthShock = {0x6a, 0x1f, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0};
    const TArray<uint8> ClearFlameShock = {0x72, 0x1f, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0};
    Handler.TrackLocalSpellCooldownRequest(20, 8042); // Earth Shock (category 19, GCD 133).
    TestEqual(TEXT("A sent cast starts the global timer on Lightning Bolt"), Duration(548), 1.5);
    TestNull(TEXT("An individual-only query does not inherit the player GCD"), Handler.GetActiveSpellCooldown(548, false));
    TestEqual(TEXT("Wind Shear is outside the shared GCD"), Duration(57994), 0.0);
    const auto* BoltGlobal = Handler.GetActiveSpellCooldown(548);
    const double GlobalStart = BoltGlobal ? BoltGlobal->Start : 0.0;
    Handler.HandlePacket(0x0131, {1, 1, 1, 1, 20, 0x6a, 0x1f, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0});
    Handler.TrackLocalSpellCooldownRequest(21, 8050);
    Handler.HandlePacket(0x0130, {21, 0x72, 0x1f, 0, 0, 67});
    Launch(20, 8042);
    TestEqual(TEXT("Earth, Flame and Frost Shock share the six-second category timer"), Duration(8042), 6.0);
    TestEqual(TEXT("Flame Shock sees the Earth's longer timer"), Duration(8050), 6.0);
    TestEqual(TEXT("Frost Shock sees the Earth's longer timer"), Duration(8056), 6.0);
    const auto* AfterLaunch = Handler.GetActiveSpellCooldown(548);
    TestTrue(TEXT("Confirmed start/launch and another rejected request leave the original GCD deadline"),
        AfterLaunch && AfterLaunch->Start == GlobalStart && AfterLaunch->Duration == 1.5);

    Handler.HandlePacket(0x0134, {1, 0, 0, 0, 0, 0, 0, 0, 0, 0x72, 0x1f, 0, 0, 0x28, 0x23, 0, 0});
    TestEqual(TEXT("Flame Shock's longer individual override wins over the category"), Duration(8050), 9.0);
    Handler.HandlePacket(0x01de, ClearFlameShock);
    TestEqual(TEXT("Clearing Flame Shock preserves the category from Earth Shock"), Duration(8050), 6.0);
    Handler.HandlePacket(0x01de, ClearEarthShock);
    TestEqual(TEXT("Clearing the source removes the category and its own GCD"), Duration(8056), 0.0);

    Handler.HandlePacket(0x012a, {0, 0, 0, 1, 0, 0x6a, 0x1f, 0, 0, 0, 0, 19, 0,
        0, 0, 0, 0, 0x88, 0x13, 0, 0}); // One initial category entry, 5000 ms.
    TestEqual(TEXT("An initial category field shares its remaining time after login"), Duration(8056), 5.0);
    TestEqual(TEXT("An initial category update does not create a global timer"), Duration(548), 0.0);
    Handler.TrackLocalSpellCooldownRequest(23, 8050);
    TestEqual(TEXT("Attempting a spell on the shared category does not start another GCD"), Duration(548), 0.0);
    Handler.HandlePacket(0x0130, {23, 0x72, 0x1f, 0, 0, 67});
    TestEqual(TEXT("The rejected attempt leaves the unrelated Lightning Bolt ready"), Duration(548), 0.0);
    TestEqual(TEXT("The rejection preserves the existing category timer"), Duration(8056), 5.0);

    Handler.HandlePacket(0x0134, {1, 0, 0, 0, 0, 0, 0, 0, 1, 133, 0, 0, 0, 0, 0, 0, 0});
    TestEqual(TEXT("The server include-GCD flag starts a global timer even without personal recovery"), Duration(548), 1.5);
    TestEqual(TEXT("The global event preserves a longer category timer"), Duration(8056), 5.0);

    Handler.ResetSpellCooldowns();
    auto& Player = Handler.EntityManager.PromoteToTyped(1, WowTypeMask::PLAYER | WowTypeMask::UNIT);
    const float CastSpeed = 0.8f;
    uint32 Bits = 0;
    FMemory::Memcpy(&Bits, &CastSpeed, sizeof(Bits));
    Player.SetField(UnitField::MOD_CAST_SPEED, Bits);
    Handler.TrackLocalSpellCooldownRequest(22, 8042);
    TestEqual(TEXT("Caster haste changes 1500 ms to 1200 ms"), Duration(548), 1.2);
    Handler.HandlePacket(0x0130, {22, 0x6a, 0x1f, 0, 0, 51});
    TestEqual(TEXT("Rejecting the owning request rolls its GCD back"), Duration(548), 0.0);
    return true;
}
#endif
