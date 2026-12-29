#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
#include "Formats/Dbc/DbcStore.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/ScopeExit.h"
#include "Mpq/MpqManager.h"
#include "UObject/StrongObjectPtr.h"
#include "WowConnectionManager.h"
#include "WowLuaVM.h"
#include "../LuaApi/LuaApiRegistry.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowPetActionBarEditingTest, "WowUnreal.Hud.PetActionBarEditing",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowPetActionBarEditingTest::RunTest(const FString&)
{
    FString DataPath;
    FMpqManager Mpq;
    TArray<uint8> PetBarLua, BookLua;
    if (!TestTrue(TEXT("Read the original pet bar and spellbook handlers"),
        FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath) && Mpq.Initialize(DataPath) &&
        Mpq.ReadFile(TEXT("Interface\\FrameXML\\PetActionBarFrame.lua"), PetBarLua) &&
        Mpq.ReadFile(TEXT("Interface\\FrameXML\\SpellBookFrame.lua"), BookLua))) return false;
    auto& Dbc = FDbcStore::Get();
    if (!Dbc.IsLoaded()) Dbc.LoadAll(Mpq);
    if (!Dbc.IsDeferredLoaded()) Dbc.LoadDeferred(Mpq);

    FWowLuaVM Lua;
    if (!Lua.Initialize() || !Lua.ExecuteBuffer(PetBarLua, TEXT("PetActionBarFrame.lua")) ||
        !Lua.ExecuteBuffer(BookLua, TEXT("SpellBookFrame.lua"))) return false;

    const TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    Connection->State = EWowSessionState::WorldInGame;
    auto& Packets = Connection->PacketHandler;
    FWowLuaContext Context;
    Context.ConnectionManager = Connection.Get();
    Context.EntityManager = &Packets.EntityManager;
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT { WowLuaApi::ClearContext(Lua.GetState()); };

    TArray<TPair<uint32, TArray<uint8>>> Sent;
    Packets.OnSendPacket.BindLambda([&Sent](uint32 Opcode, const TArray<uint8>& Payload) { Sent.Emplace(Opcode, Payload); });
    Packets.OnPetBarUpdated.AddLambda([&Connection](const FWowPetActionBarState&) { Connection->RefreshPetActionCursor(); });
    const TArray<uint8> Guid = {0xAB, 0x89, 0x67, 0x45, 0x23, 0x01, 0x40, 0xF1};
    constexpr uint64 PetGuid = 0xF1400123456789ABULL;
    constexpr uint32 PlayerGuid = 7;
    auto& Entities = Packets.EntityManager;
    Entities.LocalPlayerGuid = PlayerGuid;
    auto& Player = Entities.PromoteToTyped(PlayerGuid, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    Player.SetField(UnitField::HEALTH, 100);
    Player.SetField(UnitField::FACTIONTEMPLATE, 1);
    Player.SetField(UnitField::SUMMON, uint32(PetGuid & MAX_uint32));
    Player.SetField(UnitField::SUMMON + 1, uint32(PetGuid >> 32));
    auto& Pet = Entities.PromoteToTyped(PetGuid, WowTypeMask::OBJECT | WowTypeMask::UNIT);
    Pet.SetField(UnitField::HEALTH, 100);
    Pet.SetField(UnitField::SUMMONEDBY, PlayerGuid);
    TArray<uint8> PetSpells = Guid;
    PetSpells.Append({1,0, 0,0,0,0, 1,1, 0,0,
        2,0,0,7, 1,0,0,7, 0x65,0x43,0,0xC1, 0,0,0,1, 1,0,0,6,
        0,0,0,1, 0,0,0,1, 0,0,0,1, 0,0,0,1, 0,0,0,1,
        5, 0x59,0x0A,0,0x81, 0x28,0x49,0,0x01, 0x65,0x43,0,0xC1,
        0x3E,0x09,0,0x81, 0xA4,0x21,0,0x01, 0});
    Packets.HandlePacket(WowOpcode::SMSG_PET_SPELLS, PetSpells);
    if (!TestTrue(TEXT("The paired server's bar and spellbook data are available to Lua"), Lua.ExecuteString(TEXT(R"LUA(
        assert(PetHasActionBar() and select(7, GetPetActionInfo(3)))
        assert(select(1, GetSpellAutocast(2, BOOKTYPE_PET)))
        assert(HasPetSpells()==3 and FindSpellBookSlotByID(17253,true)==1 and FindSpellBookSlotByID(2649,true)==2)
        assert(not FindSpellBookSlotByID(18728,true) and not FindSpellBookSlotByID(2366,true))
        assert(FindSpellBookSlotByID(8612,true)==3 and IsPassiveSpell(3,BOOKTYPE_PET))
        assert(GetSpellName(1,BOOKTYPE_PET)=='Bite' and GetSpellName(2,BOOKTYPE_PET)=='Growl')
        assert(select(2,GetSpellBookItemInfo(3,BOOKTYPE_PET))==8612)
        assert(GetSpellLink(2,BOOKTYPE_PET):find('|Hspell:2649|h',1,true) and not GetSpellLink(4,BOOKTYPE_PET))
        -- Only widget painting is replaced. Original handlers below process each action.
        PetActionBar_Update = function() end
        function TestButton(id)
            return {GetID=function() return id end, SetChecked=function() end, GetName=function() return 'TestSpell' end}
        end
        SpellBookFrame = {bookType=BOOKTYPE_PET}
        SPELLBOOK_PAGENUMBERS[BOOKTYPE_PET] = 1
        TestSpellIconTexture = {IsShown=function() return true end}
    )LUA")))) return false;

    const auto Expect = [this, &Sent, &Guid](const TCHAR* Name, const TCHAR* Script, FWowLuaVM& Vm,
        uint32 Opcode = 0, std::initializer_list<uint8> Body = {})
    {
        Sent.Reset();
        TestTrue(Name, Vm.ExecuteString(Script));
        if (!TestEqual(TEXT("Number of outgoing requests"), Sent.Num(), Opcode ? 1 : 0) || !Opcode) return;
        TArray<uint8> Expected = Guid;
        Expected.Append(Body);
        TestEqual(TEXT("Outgoing opcode"), Sent[0].Key, Opcode);
        TestEqual(TEXT("Full GUID and exact little-endian payload"), Sent[0].Value, Expected);
    };

    Connection->TargetGuid = PlayerGuid;
    Expect(TEXT("A manual book click sends Growl with the pet GUID and manual-cast action type"),
        TEXT("SpellButton_OnClick(TestButton(2), 'LeftButton')"), Lua, WowOpcode::CMSG_PET_ACTION,
        {0x59,0x0A,0,1, 7,0,0,0,0,0,0,0});
    Expect(TEXT("A visible passive cannot be cast or picked up from the pet book"),
        TEXT("SpellButton_OnClick(TestButton(3), 'LeftButton'); SpellButton_OnDrag(TestButton(3))"), Lua);
    TestFalse(TEXT("Picking up a pet passive leaves the cursor empty"), Connection->HasCursorPayload());

    Expect(TEXT("Pickup immediately clears only the spell ID in its old slot"), TEXT(R"LUA(
        PetActionButton_OnDragStart(TestButton(3))
        assert(not GetPetActionInfo(3) and not GetCursorInfo() and not CursorHasSpell())
        PlaceAction(1)
    )LUA"), Lua, 0x174, {2,0,0,0, 0,0,0,0xC1});
    TestTrue(TEXT("The pet cursor retains the original spell and autocast state"),
        Connection->GetCursorPetAction().IsSet() && Connection->GetCursorPetAction()->PackedData == 0xC1004365u);
    TestTrue(TEXT("The player's action bar cannot consume a pet action"), Packets.ActionButtons.IsEmpty());

    Expect(TEXT("The real drop handler moves the spell to the fourth slot"), TEXT(R"LUA(
        PetActionButton_OnReceiveDrag(TestButton(4))
        assert(not GetPetActionInfo(3) and select(7, GetPetActionInfo(4)))
    )LUA"), Lua, 0x174, {3,0,0,0, 0x65,0x43,0,0xC1});
    TestFalse(TEXT("Dropping into an empty slot consumes the cursor"), Connection->HasCursorPayload());

    Expect(TEXT("Picking up a command leaves it in place"), TEXT("PetActionButton_OnDragStart(TestButton(1)); assert(IsPetAttackAction(1))"), Lua);
    Expect(TEXT("Moving a command onto a reaction sends one two-slot swap"), TEXT(R"LUA(
        PetActionButton_OnReceiveDrag(TestButton(5))
        assert(not IsPetAttackAction(1) and IsPetAttackAction(5))
    )LUA"), Lua, 0x174, {0,0,0,0, 1,0,0,6, 4,0,0,0, 2,0,0,7});
    Expect(TEXT("Dropping a command onto its original slot is a no-op"), TEXT(R"LUA(
        PetActionButton_OnDragStart(TestButton(5)); PetActionButton_OnReceiveDrag(TestButton(5))
        assert(IsPetAttackAction(5))
    )LUA"), Lua);

    Expect(TEXT("Right-click on the bar disables autocast with CMSG_PET_SET_ACTION"), TEXT(R"LUA(
        PetActionButton_OnClick(TestButton(4), 'RightButton')
        local _,_,_,_,_,allowed,enabled = GetPetActionInfo(4)
        assert(allowed and not enabled and not select(2, GetSpellAutocast(1, BOOKTYPE_PET)))
    )LUA"), Lua, 0x174, {3,0,0,0, 0x65,0x43,0,0x81});

    Expect(TEXT("The original book toggle keeps its spell-ID wire format"),
        TEXT("SpellButton_OnClick(TestButton(2), 'RightButton'); assert(select(2, GetSpellAutocast(2, BOOKTYPE_PET)))"),
        Lua, 0x2F3, {0x59,0x0A,0,0, 1});
    Expect(TEXT("Picking up an unassigned pet spell from the book prepares its saved autocast state"),
        TEXT("SpellButton_OnDrag(TestButton(2)); assert(not CursorHasSpell())"), Lua);
    Expect(TEXT("Left click places the book spell and relocates the displaced Follow command"), TEXT(R"LUA(
        PetActionButton_OnClick(TestButton(2), 'LeftButton')
        assert(GetPetActionInfo(3) == 'PET_ACTION_FOLLOW' and select(7, GetPetActionInfo(2)))
    )LUA"), Lua, 0x174, {2,0,0,0, 1,0,0,7, 1,0,0,0, 0x59,0x0A,0,0xC1});

    Expect(TEXT("The original lock prevents accidental dragging"), TEXT(R"LUA(
        LOCK_ACTIONBAR='1'; PetActionButton_OnDragStart(TestButton(2)); LOCK_ACTIONBAR=nil
        assert(GetPetActionInfo(2))
    )LUA"), Lua);
    Pet.SetField(UnitField::FLAGS, 0x01000000u);
    Expect(TEXT("A directly controlled unit's action bar cannot be edited"),
        TEXT("PetActionButton_OnDragStart(TestButton(2)); assert(GetPetActionInfo(2))"), Lua);
    Pet.SetField(UnitField::FLAGS, 0);
    Expect(TEXT("A pending command drag is cleared when its bar disappears"), TEXT("PetActionButton_OnDragStart(TestButton(5))"), Lua);
    TestTrue(TEXT("A command is held before despawn"), Connection->HasCursorPetActionPayload());
    Packets.HandlePacket(WowOpcode::SMSG_PET_SPELLS, {0,0,0,0,0,0,0,0});
    TestFalse(TEXT("The dismissed unit leaves no cursor payload"), Connection->HasCursorPayload());
    Packets.HandlePacket(WowOpcode::SMSG_PET_SPELLS, PetSpells);
    TestFalse(TEXT("Resummoning the same pet cannot revive the old drag"), Connection->HasCursorPayload());

    Player.SetField(UnitField::BYTES_0, 9u << 8);
    Pet.SetField(UnitField::SUMMONEDBY, 0);
    Player.SetField(UnitField::SUMMON, 0);
    Player.SetField(UnitField::SUMMON + 1, 0);
    Player.SetField(UnitField::CHARM, uint32(PetGuid & MAX_uint32));
    Player.SetField(UnitField::CHARM + 1, uint32(PetGuid >> 32));
    Pet.SetField(UnitField::CHARMEDBY, PlayerGuid);
    Expect(TEXT("Dismiss on the pet menu sends command 3 to the current external charm"),
        TEXT("assert(PetCanBeDismissed()); PetDismiss()"), Lua, WowOpcode::CMSG_PET_ACTION,
        {3, 0, 0, 7, 0, 0, 0, 0, 0, 0, 0, 0});
    Packets.PetActionBar.PetGuid = PlayerGuid;
    Expect(TEXT("Dismiss is unavailable when the bar still belongs to another unit"),
        TEXT("assert(not PetCanBeDismissed()); PetDismiss()"), Lua);
    Packets.PetActionBar.PetGuid = PetGuid;
    Pet.SetField(UnitField::CHARMEDBY, PlayerGuid + 1);
    Expect(TEXT("Dismiss is unavailable when the charm no longer belongs to the player"),
        TEXT("assert(not PetCanBeDismissed()); PetDismiss()"), Lua);

    Player.SetField(UnitField::BYTES_0, 3u << 8);
    Player.SetField(UnitField::SUMMON, uint32(PetGuid & MAX_uint32));
    Player.SetField(UnitField::SUMMON + 1, uint32(PetGuid >> 32));
    Pet.SetField(UnitField::SUMMONEDBY, PlayerGuid);
    Pet.SetField(UnitField::CHARMEDBY, PlayerGuid);
    Expect(TEXT("Dismiss cannot abandon the Hunter pet while it is possessed"),
        TEXT("assert(not PetCanBeDismissed()); PetDismiss()"), Lua);
    Player.SetField(UnitField::CHARM, 0);
    Player.SetField(UnitField::CHARM + 1, 0);
    Pet.SetField(UnitField::CHARMEDBY, 0);
    Expect(TEXT("Dismiss cannot abandon the Hunter pet after control is released"),
        TEXT("assert(not PetCanBeDismissed()); PetDismiss()"), Lua);
    // Give the slash globals two eligible targets and no dependence on button order.
    auto& NearSpider = Entities.PromoteToTyped(20, WowTypeMask::OBJECT | WowTypeMask::UNIT);
    auto& FarSpider = Entities.PromoteToTyped(21, WowTypeMask::OBJECT | WowTypeMask::UNIT);
    for (auto* Spider : {&NearSpider, &FarSpider})
    {
        Spider->Entry = 30;
        Spider->SetField(UnitField::HEALTH, 100);
        Spider->SetField(UnitField::FACTIONTEMPLATE, 14);
    }
    NearSpider.Movement.Position = FVector(5, 0, 0);
    FarSpider.Movement.Position = FVector(9, 0, 0);
    Packets.CreatureNameCache.Add(30, TEXT("Forest Spider"));
    Connection->TargetGuid = FarSpider.Guid;
    Context.FocusGuid = NearSpider.Guid;

    Expect(TEXT("Default attack uses the owner's selected target"), TEXT("PetAttack()"), Lua,
        WowOpcode::CMSG_PET_ACTION, {2,0,0,7, 21,0,0,0,0,0,0,0});
    Expect(TEXT("Explicit unit token changes the pet's target only"), TEXT("PetAttack('focus')"), Lua,
        WowOpcode::CMSG_PET_ACTION, {2,0,0,7, 20,0,0,0,0,0,0,0});
    Expect(TEXT("A local name prefix resolves to the closest attackable unit"), TEXT("PetAttack('Forest')"), Lua,
        WowOpcode::CMSG_PET_ACTION, {2,0,0,7, 20,0,0,0,0,0,0,0});
    Expect(TEXT("Invalid names, exact prefix mismatch and friendly target never fall back to selection"),
        TEXT("PetAttack('Missing'); PetAttack('Forest',true); PetAttack('player')"), Lua);
    TestTrue(TEXT("The owner's selected target is unchanged"), Connection->TargetGuid == FarSpider.Guid);

    Expect(TEXT("Stay updates the pet panel and is untargeted"),
        TEXT("PetWait()"), Lua,
        WowOpcode::CMSG_PET_ACTION, {0,0,0,7, 0,0,0,0,0,0,0,0});
    TestEqual(TEXT("Stay updates cached command state"), Packets.PetActionBar.CommandState, uint8(WowPetCommand::STAY));
    Expect(TEXT("Follow is untargeted"), TEXT("PetFollow()"), Lua,
        WowOpcode::CMSG_PET_ACTION, {1,0,0,7, 0,0,0,0,0,0,0,0});
    TestEqual(TEXT("Follow updates cached command state"), Packets.PetActionBar.CommandState, uint8(WowPetCommand::FOLLOW));
    Expect(TEXT("The existing Follow button uses the same packet path"),
        TEXT("assert(GetPetActionInfo(2)=='PET_ACTION_FOLLOW'); PetActionButton_OnClick(TestButton(2),'LeftButton')"), Lua,
        WowOpcode::CMSG_PET_ACTION, {1,0,0,7, 0,0,0,0,0,0,0,0});
    Expect(TEXT("Aggressive uses reaction 2"), TEXT("PetAggressiveMode()"), Lua,
        WowOpcode::CMSG_PET_ACTION, {2,0,0,6, 0,0,0,0,0,0,0,0});
    TestEqual(TEXT("Aggressive updates cached reaction"), Packets.PetActionBar.ReactState, uint8(WowPetReactState::AGGRESSIVE));
    Expect(TEXT("Defensive uses reaction 1"), TEXT("PetDefensiveMode()"), Lua,
        WowOpcode::CMSG_PET_ACTION, {1,0,0,6, 0,0,0,0,0,0,0,0});
    TestTrue(TEXT("The existing defensive button lights up"), Lua.ExecuteString(TEXT("assert(select(5,GetPetActionInfo(5)))")));
    Expect(TEXT("Passive uses reaction 0"), TEXT("PetPassiveMode()"), Lua,
        WowOpcode::CMSG_PET_ACTION, {0,0,0,6, 0,0,0,0,0,0,0,0});
    TestEqual(TEXT("Passive updates cached reaction"), Packets.PetActionBar.ReactState, uint8(WowPetReactState::PASSIVE));

    auto& Bar = Packets.PetActionBar;
    constexpr uint32 GrowlRank2 = 14916;
    Bar.KnownSpells.Add(GrowlRank2);
    Bar.KnownSpellActions.FindOrAdd(GrowlRank2).SetPackedData(0x81000000u | GrowlRank2);
    Bar.ActionSlots[3].SetPackedData(0x81000000u | GrowlRank2);
    Expect(TEXT("Named autocast enables the highest owned rank"),
        TEXT("EnableSpellAutocast('Growl'); assert(select(2,GetSpellAutocast('Growl')) and select(7,GetPetActionInfo(4)))"), Lua,
        WowOpcode::CMSG_PET_SPELL_AUTOCAST, {0x44,0x3A,0,0,1});
    Expect(TEXT("A repeated explicit enable resends true and never toggles off"),
        TEXT("EnableSpellAutocast(3, BOOKTYPE_PET); assert(select(7,GetPetActionInfo(4)))"), Lua,
        WowOpcode::CMSG_PET_SPELL_AUTOCAST, {0x44,0x3A,0,0,1});
    Expect(TEXT("Explicit rank text addresses the unassigned lower rank"),
        TEXT("DisableSpellAutocast('Growl(Rank 1)'); assert(select(7,GetPetActionInfo(4)))"), Lua,
        WowOpcode::CMSG_PET_SPELL_AUTOCAST, {0x59,0x0A,0,0,0});
    Expect(TEXT("Named toggle sends false on the enabled rank"),
        TEXT("ToggleSpellAutocast('Growl'); assert(not select(2,GetSpellAutocast(3, BOOKTYPE_PET)) and not select(7,GetPetActionInfo(4)))"), Lua,
        WowOpcode::CMSG_PET_SPELL_AUTOCAST, {0x44,0x3A,0,0,0});
    Expect(TEXT("Unknown spell names and invalid book slots are ignored"),
        TEXT("EnableSpellAutocast('Missing'); EnableSpellAutocast(3,'spell'); DisableSpellAutocast(99,'pet')"), Lua);

    constexpr uint32 Bullheaded = 53490;
    Bar.ActionSlots[5].SetPackedData(0x01000000u | Bullheaded);
    for (const uint32 ControlLoss : {0x00040000u, 0x00400000u, 0x00800000u})
    {
        Pet.SetField(UnitField::FLAGS, ControlLoss);
        const FString Case = FString::Printf(TEXT("Pet control-loss state %08x"), ControlLoss);
        Expect(*Case, TEXT(R"LUA(
            assert(not GetPetActionsUsable() and not GetPetActionSlotUsable(2))
            PetWait(); PetFollow(); PetAttack('focus'); PetAggressiveMode()
            CastPetAction(2); PetActionButton_OnClick(TestButton(1),'LeftButton')
            PetActionButton_OnClick(TestButton(4),'RightButton'); EnableSpellAutocast('Growl')
            assert(not select(2,GetSpellAutocast('Growl')) and not select(7,GetPetActionInfo(4)))
            assert(not GetPetActionSlotUsable(4)); CastPetAction(4)
        )LUA"), Lua);
        TestEqual(TEXT("Suppressed commands leave Follow selected"), Bar.CommandState, uint8(WowPetCommand::FOLLOW));
        TestEqual(TEXT("Suppressed reactions leave Passive selected"), Bar.ReactState, uint8(WowPetReactState::PASSIVE));
        Expect(TEXT("Bullheaded remains castable under the DBC exemptions"),
            TEXT("assert(GetPetActionSlotUsable(6)); PetActionButton_OnClick(TestButton(6),'LeftButton')"),
            Lua, WowOpcode::CMSG_PET_ACTION, {0xF2,0xD0,0,1, 21,0,0,0,0,0,0,0});
    }
    Bar.ActionSlots[5].SetPackedData(0);
    Pet.SetField(UnitField::FLAGS, 0);
    Expect(TEXT("The bonus-action path can command the pet once control returns"),
        TEXT("assert(GetPetActionsUsable() and GetPetActionSlotUsable(2)); CastPetAction(2)"),
        Lua, WowOpcode::CMSG_PET_ACTION, {1,0,0,7, 0,0,0,0,0,0,0,0});
    Expect(TEXT("The bar can toggle autocast again once control returns"),
        TEXT("PetActionButton_OnClick(TestButton(4),'RightButton'); assert(select(7,GetPetActionInfo(4)))"),
        Lua, WowOpcode::CMSG_PET_SET_ACTION, {3,0,0,0, 0x44,0x3A,0,0xC1});
    Expect(TEXT("The book can disable autocast again once control returns"),
        TEXT("DisableSpellAutocast('Growl'); assert(not select(7,GetPetActionInfo(4)))"),
        Lua, WowOpcode::CMSG_PET_SPELL_AUTOCAST, {0x44,0x3A,0,0,0});

    Pet.SetField(UnitField::SUMMONEDBY, PlayerGuid + 1);
    Expect(TEXT("A stale pet roster cannot command or configure a unit owned by another player"),
        TEXT("PetFollow(); PetAttack('focus'); CastPetAction(2); TogglePetAutocast(4); EnableSpellAutocast('Growl')"), Lua);
    Pet.SetField(UnitField::SUMMONEDBY, PlayerGuid);
    Bar.Flags = 0x0800;
    Expect(TEXT("A vehicle bar cannot consume ordinary pet globals"),
        TEXT("PetWait(); PetAggressiveMode(); EnableSpellAutocast('Growl')"), Lua);
    Bar.Flags = 0;
    Pet.SetField(UnitField::HEALTH, 0);
    Expect(TEXT("A dead pet cannot receive movement, attack or stance commands"),
        TEXT("PetWait(); PetAttack('focus'); PetDefensiveMode()"), Lua);
    Pet.SetField(UnitField::HEALTH, 100);
    constexpr uint32 Freeze = 33395;
    Bar.KnownSpells.Add(Freeze);
    Bar.KnownSpellActions.FindOrAdd(Freeze).SetPackedData(0x01000000u | Freeze);
    Bar.ActionSlots[5].SetPackedData(0x01000000u | Freeze);
    Expect(TEXT("The spellbook click opens ground targeting without sending a pet or player cast"), TEXT(R"LUA(
        local slot = assert(FindSpellBookSlotByID(33395,true))
        SpellButton_OnClick(TestButton(slot),'LeftButton')
        assert(SpellIsTargeting())
        SpellStopTargeting()
        assert(not SpellIsTargeting())
    )LUA"), Lua);
    TestFalse(TEXT("Canceling ground targeting prevents a later terrain click from casting"),
        Connection->PlaceGroundSpell(FVector(128.0, -64.0, 8.0)));

    Expect(TEXT("The action bar opens the same targeting state"), TEXT(R"LUA(
        PetActionButton_OnClick(TestButton(6),'LeftButton')
        assert(SpellIsTargeting())
    )LUA"), Lua);
    Sent.Reset();
    const uint8 FreezeCounter = Connection->NextSpellCastCount;
    TestTrue(TEXT("Placing Freeze sends one pet cast with destination coordinates"),
        Connection->PlaceGroundSpell(FVector(128.0, -64.0, 8.0)));
    if (TestEqual(TEXT("Only one placement packet"), Sent.Num(), 1))
    {
        TArray<uint8> Expected = Guid;
        Expected.Append({FreezeCounter, 0x73,0x82,0,0, 0, 0x40,0,0,0, 0,
            0,0,0,0x43, 0,0,0x80,0xC2, 0,0,0,0x41});
        TestEqual(TEXT("Freeze uses 01F0"), Sent[0].Key, uint32(WowOpcode::CMSG_PET_CAST_SPELL));
        TestEqual(TEXT("Pet GUID, sequence, spell, destination mask and world coordinates are serialized exactly"),
            Sent[0].Value, Expected);
    }
    TestFalse(TEXT("A successful placement consumes the reticle"), Connection->HasPendingGroundSpell());

    Expect(TEXT("A new Freeze reticle is invalidated as soon as the pet bar is removed"),
        TEXT("PetActionButton_OnClick(TestButton(6),'LeftButton'); assert(SpellIsTargeting())"), Lua);
    Packets.HandlePacket(WowOpcode::SMSG_PET_SPELLS, {0,0,0,0,0,0,0,0});
    TestFalse(TEXT("A lost pet clears targeting"), Connection->HasPendingGroundSpell());
    TestFalse(TEXT("A stale reticle cannot cast from either the player or a replacement pet"),
        Connection->PlaceGroundSpell(FVector(128.0, -64.0, 8.0)));
    TestTrue(TEXT("Reticle loss sends no cast"), Sent.IsEmpty());


    Expect(TEXT("Without a bar none of the slash globals send packets"),
        TEXT("PetWait(); PetFollow(); PetAttack(); PetPassiveMode(); DisableSpellAutocast('Growl')"), Lua);
    return true;
}
#endif
