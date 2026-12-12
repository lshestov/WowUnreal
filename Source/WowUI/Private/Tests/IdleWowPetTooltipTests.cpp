#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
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
#include "../LuaApi/LuaApiRegistry.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowPetTooltipsTest, "WowUnreal.Hud.PetTooltips",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowPetTooltipsTest::RunTest(const FString&)
{
    FString Path;
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Open the original 12340 MPQs"),
        FParse::Value(FCommandLine::Get(), TEXT("wowdata="), Path) && Mpq.Initialize(Path))) return false;
    auto& Dbc = FDbcStore::Get();
    if (!Dbc.IsLoaded()) Dbc.LoadAll(Mpq);
    if (!Dbc.IsDeferredLoaded()) Dbc.LoadDeferred(Mpq);

    FWowLuaVM Lua;
    if (!TestTrue(TEXT("Initialize the Lua VM"), Lua.Initialize())) return false;

    TStrongObjectPtr<UCanvasPanel> Canvas(NewObject<UCanvasPanel>());
    TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    FWowFrameManager Frames;
    FWowEventSystem Events;
    FWowLuaContext Context;
    auto& Packets = Connection->PacketHandler;
    Context.ConnectionManager = Connection.Get();
    Context.EntityManager = &Packets.EntityManager;
    Context.FrameManager = &Frames;
    Context.EventSystem = &Events;
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT { WowLuaApi::ClearContext(Lua.GetState()); };
    Events.SetLuaVM(&Lua);
    Events.SetFrameManager(&Frames);
    Frames.SetEventSystem(&Events);
    Frames.Initialize(Canvas.Get());
    Frames.SetMpqManager(&Mpq);
    Events.CreateFrameObject(Frames.FindFrame(TEXT("UIParent")), TEXT("UIParent"));
    // UIParent.lua creates its animation frames as it loads and provides GetBindingText to the pet bar.
    for (const TCHAR* Name : {TEXT("GlobalStrings.lua"), TEXT("UIParent.lua"), TEXT("GameTooltip.lua"),
        TEXT("PetActionBarFrame.lua"), TEXT("BonusActionBarFrame.lua")})
    {
        TArray<uint8> Source;
        if (!TestTrue(Name, Mpq.ReadFile(FString(TEXT("Interface\\FrameXML\\")) + Name, Source) && Lua.ExecuteBuffer(Source, Name))) return false;
    }

    constexpr uint64 PetGuid = 0xF1400123456789ABULL;
    Packets.EntityManager.LocalPlayerGuid = 1;
    auto& Player = Packets.EntityManager.PromoteToTyped(1, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    auto& Pet = Packets.EntityManager.PromoteToTyped(PetGuid, WowTypeMask::OBJECT | WowTypeMask::UNIT);
    Player.SetField(UnitField::LEVEL, 30);
    Pet.SetField(UnitField::LEVEL, 12);
    Packets.HandlePacket(WowOpcode::SMSG_PET_SPELLS, {
        0xAB, 0x89, 0x67, 0x45, 0x23, 0x01, 0x40, 0xF1, 0, 0, 0, 0, 0, 0, 1, 1, 0, 0,
        2, 0, 0, 7, 0x26, 0x0C, 0, 0xC1, 1, 0, 0, 6, 0, 0, 0, 1, 0, 0, 0, 1,
        0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1,
        1, 0x26, 0x0C, 0, 0xC1, 0});

    TestTrue(TEXT("Pet commands and reactions expose stock tokens and the wotlk spell exposes its DBC rank"), Lua.ExecuteString(TEXT(R"lua(
        local name, sub, texture, token, active, allowed, enabled = GetPetActionInfo(1)
        assert(name=='PET_ACTION_ATTACK' and sub==nil and texture=='PET_ATTACK_TEXTURE' and token==1 and not active and not allowed and not enabled)
        name, sub, texture, token, active = GetPetActionInfo(3)
        assert(name=='PET_MODE_DEFENSIVE' and texture=='PET_DEFENSIVE_TEXTURE' and token==1 and active==1)
        name, sub, texture, token, active, allowed, enabled = GetPetActionInfo(2)
        assert(name=='Firebolt' and sub=='Rank 1' and texture==GetSpellTexture(3110) and token==nil and active==nil and allowed==1 and enabled==1)
        assert(GetPetActionTexture(1)==PET_ATTACK_TEXTURE and select('#',GetPetActionInfo(4))==7 and GetPetActionInfo(4)==nil)
        assert(GetPetActionInfo(0)==nil and GetPetActionInfo(11)==nil)
    )lua")));

    if (!TestTrue(TEXT("The original pet OnEnter renders Firebolt with its rank and description"), Lua.ExecuteString(TEXT(R"lua(
        CONTAINER_OFFSET_X,CONTAINER_OFFSET_Y=0,70
        GameTooltip=CreateFrame('GameTooltip','GameTooltip',UIParent)
        FireboltButton=CreateFrame('Button','QAFirebolt',UIParent); FireboltButton:SetID(2); FireboltButton.tooltipName='Firebolt'
        AttackButton=CreateFrame('Button','QAAttack',UIParent); AttackButton:SetID(1)
        AttackButton.tooltipName=PET_ACTION_ATTACK; AttackButton.isToken=1
        PossessButton=CreateFrame('Button','QAPossess',UIParent); PossessButton:SetID(1)
        CancelButton=CreateFrame('Button','QACancel',UIParent); CancelButton:SetID(2)
        SetCVar('UberTooltips','1')
        function HasPetTooltipLine(fragment)
            for i=1,GameTooltip:NumLines() do
                local value=_G['GameTooltipTextLeft'..i]:GetText()
                if value and value:find(fragment,1,true) then return true end
            end
        end
        PetActionButton_OnEnter(FireboltButton)
        assert(GameTooltip:IsVisible() and GameTooltip:IsOwned(FireboltButton) and select(3,GameTooltip:GetSpell())==3110)
        assert(GameTooltipTextLeft1:GetText()=='Firebolt' and GameTooltipTextRight1:GetText()=='Rank 1' and HasPetTooltipLine('Fire damage'))
        assert(GameTooltip:SetPetAction(2)==nil and not HasPetTooltipLine('Cooldown remaining:'))
        assert(GameTooltip:SetPetAction(0)==nil and GameTooltip:SetPetAction(4)==nil and GameTooltip:SetPetAction(11)==nil)
        assert(select(3,GameTooltip:GetSpell())==3110 and not pcall(GameTooltip.SetPetAction,GameTooltip,'invalid'))
    )lua")))) return false;

    Packets.PetActionBar.SpellCooldownExpirySeconds.Add(3110, FPlatformTime::Seconds() + 30.0);
    TestTrue(TEXT("A remaining pet cooldown adds the localized countdown and returns 1"), Lua.ExecuteString(TEXT(R"lua(
        assert(GameTooltip:SetPetAction(2)==1 and HasPetTooltipLine('Cooldown remaining:'))
    )lua"), TEXT("=PetTooltipCooldown")));
    TestTrue(TEXT("The original hover shows the localized command title without a spell"), Lua.ExecuteString(TEXT(R"lua(
        PetActionButton_OnEnter(AttackButton)
        assert(GameTooltip:IsOwned(AttackButton) and GameTooltipTextLeft1:GetText():find(PET_ACTION_ATTACK,1,true)==1 and not GameTooltip:GetSpell())
    )lua"), TEXT("=PetTooltipCommand")));
    TestTrue(TEXT("The compact Firebolt hover shows the title without a spell"), Lua.ExecuteString(TEXT(R"lua(
        SetCVar('UberTooltips','0'); PetActionButton_OnEnter(FireboltButton)
        assert(GameTooltip:IsOwned(FireboltButton) and GameTooltipTextLeft1:GetText():find('Firebolt',1,true)==1 and not GameTooltip:GetSpell())
    )lua"), TEXT("=PetTooltipCompact")));
    if (!TestTrue(TEXT("Register a possession event listener before applying the aura"), Lua.ExecuteString(TEXT(R"lua(
        PossessionEvents=0
        local monitor=CreateFrame('Frame',nil,UIParent); monitor:RegisterEvent('UPDATE_BONUS_ACTIONBAR')
        monitor:SetScript('OnEvent',function() PossessionEvents=PossessionEvents+1 end)
    )lua"), TEXT("=PossessionMonitor")))) return false;
    TestTrue(TEXT("A player with no possession aura has no possession bar or tooltip spell"), Lua.ExecuteString(TEXT(R"lua(
        assert(not IsPossessBarVisible() and GetPossessInfo(1)==nil and GameTooltip:SetPossession(1)==nil)
    )lua"), TEXT("=PossessionAbsent")));

    Player.SetField(UnitField::CHARM, uint32(PetGuid & 0xFFFFFFFFu));
    Player.SetField(UnitField::CHARM + 1, uint32(PetGuid >> 32));
    FAuraInfo& PossessAura = Player.Auras[0];
    PossessAura.SpellId = 1002; // Eyes of the Beast, SPELL_AURA_MOD_POSSESS_PET.
    PossessAura.bActive = true;
    WowLuaApi::UpdatePossessionState(Lua.GetState());
    WowLuaApi::UpdatePossessionState(Lua.GetState());
    TestTrue(TEXT("Applying the aura emits one bonus bar update and exposes both possession slots"), Lua.ExecuteString(TEXT(R"lua(
        assert(PossessionEvents==1, 'Expected one bonus bar update, got '..tostring(PossessionEvents))
        assert(IsPossessBarVisible(), 'The possession bar should be visible with Eyes of the Beast active')
        local icon, spell, enabled=GetPossessInfo(1)
        local cancelIcon, cancelSpell, canCancel=GetPossessInfo(2)
        assert(spell=='Eyes of the Beast' and icon and enabled, 'The first slot should name the aura spell')
        assert(cancelIcon and cancelIcon~=icon and cancelSpell==spell and canCancel, 'The second slot should cancel the same spell with its own icon')
    )lua"), TEXT("=PossessionBarState")));
    TestTrue(TEXT("The original possession hover uses the aura spell in compact mode"), Lua.ExecuteString(TEXT(R"lua(
        SetCVar('UberTooltips','0')
        PossessButton_OnEnter(PossessButton)
        assert(GameTooltip:IsVisible() and GameTooltip:IsOwned(PossessButton), 'The aura slot should own the visible tooltip')
        assert(select(3,GameTooltip:GetSpell())==1002 and GameTooltip:NumLines()==1, 'Expected one line for Eyes of the Beast')
    )lua"), TEXT("=PossessionTooltipCompact")));
    TestTrue(TEXT("Detailed possession hover and the cancel button retain their own content"), Lua.ExecuteString(TEXT(R"lua(
        SetCVar('UberTooltips','1'); PossessButton_OnEnter(PossessButton)
        assert(select(3,GameTooltip:GetSpell())==1002 and GameTooltip:NumLines()>1, 'Expected the full Eyes of the Beast tooltip')
        assert(GameTooltip:SetPossession(2)==nil, 'The cancel slot must not be interpreted as a spell slot')
        PossessButton_OnEnter(CancelButton)
        assert(GameTooltip:IsOwned(CancelButton) and GameTooltipTextLeft1:GetText()==CANCEL and not GameTooltip:GetSpell(), 'Expected the localized cancel label')
    )lua"), TEXT("=PossessionTooltipDetailed")));

    PossessAura.bActive = false;
    WowLuaApi::UpdatePossessionState(Lua.GetState());
    TestTrue(TEXT("Removing possession publishes one bar update and leaves no tooltip spell"), Lua.ExecuteString(TEXT(R"lua(
        GameTooltip:Hide()
        assert(PossessionEvents==2, 'Expected one additional bonus bar update, got '..tostring(PossessionEvents))
        assert(not IsPossessBarVisible() and GetPossessInfo(2)==nil, 'Both possession slots should now be absent')
        assert(GameTooltip:SetPossession(1)==nil and not GameTooltip:IsVisible(), 'An ended possession should not open a tooltip')
    )lua"), TEXT("=PossessionRemoved")));

    Player.SetField(UnitField::CHARM, 0);
    Player.SetField(UnitField::CHARM + 1, 0);
    PossessAura.SpellId = 6495; // Sentry Totem, SummonProperties 83 (control 1).
    PossessAura.bActive = true;
    PossessAura.Flags = 0x10;
    WowLuaApi::UpdatePossessionState(Lua.GetState());
    TestTrue(TEXT("Sentry Totem does not enable the possession bar"), Lua.ExecuteString(TEXT(R"lua(
        assert(PossessionEvents==2 and not IsPossessBarVisible() and GetPossessInfo(1)==nil)
        assert(GameTooltip:SetPossession(1)==nil and not GameTooltip:IsVisible())
    )lua"), TEXT("=PossessionOrdinarySummon")));

    Player.SetField(UnitField::CHARM, uint32(PetGuid & 0xFFFFFFFFu));
    Player.SetField(UnitField::CHARM + 1, uint32(PetGuid >> 32));
    PossessAura.SpellId = 126; // Eye of Kilrogg, SummonProperties 65 (control 3).
    WowLuaApi::UpdatePossessionState(Lua.GetState());
    TestTrue(TEXT("Eye of Kilrogg enables the possession bar and shows its spell tooltip"), Lua.ExecuteString(TEXT(R"lua(
        assert(PossessionEvents==3 and IsPossessBarVisible())
        local icon, spell, enabled=GetPossessInfo(1)
        assert(icon and spell=='Eye of Kilrogg' and enabled)
        PossessButton_OnEnter(PossessButton)
        assert(GameTooltip:IsVisible() and GameTooltip:IsOwned(PossessButton) and select(3,GameTooltip:GetSpell())==126)
    )lua"), TEXT("=PossessionPuppetSummon")));
    return true;
}
#endif
