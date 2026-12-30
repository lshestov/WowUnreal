#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "WowLuaVM.h"
#include "WowFrameManager.h"
#include "WowEventSystem.h"
#include "WowConnectionManager.h"
#include "../LuaApi/LuaApiRegistry.h"
#include "Formats/Dbc/DbcStore.h"
#include "Mpq/MpqManager.h"
#include "Components/CanvasPanel.h"
#include "Components/TextBlock.h"
#include "UObject/StrongObjectPtr.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
#include "Misc/ScopeExit.h"
#include "WowTooltipTestFonts.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudTooltipReuse,"WowUnreal.Hud.TooltipReuse",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudTooltipReuse::RunTest(const FString&)
{
    FString Path;
    FMpqManager Mpq;
    if(!TestTrue(TEXT("Open original 12340 archives"),FParse::Value(FCommandLine::Get(),TEXT("wowdata="),Path) && Mpq.Initialize(Path))) return false;
    auto& Dbc=FDbcStore::Get();
    if(!Dbc.IsLoaded()) Dbc.LoadAll(Mpq);
    if(!Dbc.IsDeferredLoaded()) Dbc.LoadDeferred(Mpq);
    const auto& Spells=Dbc.Spells();
    FSpellTextStats Stats;
    TestEqual(TEXT("Hamstring without its glyph omits the entire conditional clause"),
        Spells.Description(1715,20,false,Stats),FString(TEXT("Maims the enemy, reducing movement speed by 50% for 15 sec.")));
    Stats.ActiveSpells.Add(58372);
    const FString Glyphed=Spells.Description(1715,20,false,Stats);
    TestTrue(TEXT("The selected glyph clause resolves its referenced effects"),
        Glyphed.Contains(TEXT("immobilize")) && !Glyphed.Contains(TEXT("$")) && !Glyphed.Contains(TEXT("[")));
    Stats.ActiveSpells.Reset();
    TestTrue(TEXT("Base Cleave selects the original single adjacent target"),Spells.Description(845,20,false,Stats).Contains(TEXT("his nearest ally")));
    Stats.ActiveSpells.Add(58366);
    TestTrue(TEXT("Glyph of Cleaving selects two adjacent targets"),Spells.Description(845,20,false,Stats).Contains(TEXT("his two nearest allies")));
    TSet<uint32> KnownSpells;
    Stats.KnownSpells=&KnownSpells;
    const FString BasicBloodrage=Spells.Description(2687,20,false,Stats);
    KnownSpells.Add(12296);
    const FString ImprovedBloodrage=Spells.Description(2687,20,false,Stats);
    TestTrue(TEXT("Known talent clauses select and evaluate the actual Bloodrage formula"),
        !BasicBloodrage.Contains(TEXT("$")) && !ImprovedBloodrage.Contains(TEXT("$")) && BasicBloodrage!=ImprovedBloodrage);
    TestTrue(TEXT("The real weapon-oil description uses the player's level gate"),
        Spells.Description(37360,67).Contains(TEXT("Cannot be used on items")) &&
        !Spells.Description(37360,68).Contains(TEXT("Cannot be used on items")) && !Spells.Description(37360,68).Contains(TEXT("$")));
    KnownSpells.Reset();
    const FString BaseFrostbolt = Spells.Description(116, 4, false, Stats);
    TestTrue(TEXT("Original rank-one Frostbolt resolves nested talent clauses and formulas"),
        BaseFrostbolt.Contains(TEXT("18 to 20 Frost damage")) && !BaseFrostbolt.Contains(TEXT("$")));
    KnownSpells.Add(31678); // Arctic Winds rank five.
    KnownSpells.Add(12953); // Piercing Ice rank three.
    const FString TalentedFrostbolt = Spells.Description(116, 4, false, Stats);
    TestTrue(TEXT("Nested formulas preserve fractional talent multipliers until the final damage"),
        TalentedFrostbolt.Contains(TEXT("20 to 22 Frost damage")) && !TalentedFrostbolt.Contains(TEXT("$")));

    FWowFontManager Fonts;
    FWowLuaVM Lua;
    FWowFrameManager Frames;
    FWowEventSystem Events;
    FWowLuaContext Context;
    TStrongObjectPtr<UCanvasPanel> Canvas(NewObject<UCanvasPanel>());
    TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    TArray<uint8> GlobalStrings;
    if (!TestTrue(TEXT("Load stock tooltip strings"), Mpq.ReadFile(TEXT("Interface\\FrameXML\\GlobalStrings.lua"), GlobalStrings) &&
        Lua.Initialize() && Lua.ExecuteBuffer(GlobalStrings, TEXT("GlobalStrings.lua")))) return false;
    Context.FrameManager=&Frames; Context.EventSystem=&Events; Context.ConnectionManager=Connection.Get();
    Context.EntityManager=&Connection->PacketHandler.EntityManager;
    WowLuaApi::SetContext(Lua.GetState(),&Context);
    ON_SCOPE_EXIT { WowLuaApi::ClearContext(Lua.GetState()); Lua.Shutdown(); };
    Events.SetLuaVM(&Lua); Events.SetFrameManager(&Frames);
    Frames.SetEventSystem(&Events); Frames.Initialize(Canvas.Get()); Frames.SetSpellSource(Connection.Get());
    Events.CreateFrameObject(Frames.FindFrame(TEXT("UIParent")),TEXT("UIParent"));
    if (!WowTooltipTest::LoadFonts(*this, Lua, Mpq, Frames, Fonts)) return false;
    TestTrue(TEXT("Stock GameTooltip SetText shows a hidden tooltip"), Lua.ExecuteString(TEXT(R"LUA(
        local tip = CreateFrame('GameTooltip', 'GameTooltip', UIParent)
        tip:Hide()
        tip:SetOwner(UIParent, 'ANCHOR_RIGHT')
        assert(not tip:IsVisible(), 'Fixture starts hidden')
        assert(tip:IsOwned(UIParent), 'SetOwner records the UI parent')
        tip:SetText('Occupied vehicle seat')
        assert(tip:IsVisible(), 'SetText shows the tooltip')
        assert(tip:IsOwned(UIParent), 'SetText preserves the owner')
        assert(GameTooltipTextLeft1:GetText() == 'Occupied vehicle seat', 'SetText draws the first line')
    )LUA")));
    TestTrue(TEXT("Hiding an owner branch retires both child and independent tooltips"), Lua.ExecuteString(TEXT(R"LUA(
        local panel = CreateFrame('Frame', 'TipPanel', UIParent)
        local owner = CreateFrame('Button', 'TipButton', panel)
        local child = CreateFrame('GameTooltip', 'PanelTip', panel)
        child:SetOwner(panel, 'ANCHOR_CURSOR_RIGHT')
        child:SetText('0/8')
        GameTooltip:SetOwner(owner, 'ANCHOR_RIGHT')
        GameTooltip:SetText('Reward')
        assert(GameTooltip:GetOwner()==owner and child:GetOwner()==panel)
        panel:Hide()
        panel:Show()
        assert(not GameTooltip:IsShown() and not child:IsShown())
        assert(not GameTooltip:IsOwned(owner) and not child:GetOwner())
        child:SetOwner(panel, 'ANCHOR_CURSOR_RIGHT')
        child:SetText('1/8')
        assert(child:IsVisible() and PanelTipTextLeft1:GetText()=='1/8')
        GameTooltip:SetOwner(UIParent, 'ANCHOR_NONE')
        GameTooltip:SetText('Independent')
        panel:Hide()
        assert(GameTooltip:IsVisible() and GameTooltip:IsOwned(UIParent) and not child:IsShown())
        GameTooltip:Hide()
    )LUA")));
    auto& Entities=*Context.EntityManager;
    Entities.LocalPlayerGuid=1;
    auto& Player=Entities.PromoteToTyped(1,WowTypeMask::PLAYER|WowTypeMask::UNIT);
    Player.SetField(UnitField::LEVEL,4);
    Player.SetField(UnitField::HEALTH,200);
    auto& Packets = Connection->PacketHandler;
    Packets.ActionButtons = {68068, 67442, 78, 781};
    TestTrue(TEXT("Stock action tooltip localizes unlimited range and respects range visibility attributes"), Lua.ExecuteString(TEXT(R"LUA(
        local function hasLine(text)
            for i = 1, GameTooltip:NumLines() do
                local row = _G['GameTooltipTextLeft'..i]
                if row:IsShown() and row:GetText() == text then return true end
            end
            return false
        end
        assert(GameTooltip:SetAction(1) and hasLine(SPELL_RANGE_UNLIMITED), 'Hurl Boulder uses the localized unlimited line')
        assert(GameTooltip:SetAction(2) and hasLine(format(SPELL_RANGE, '7')), 'Ram keeps its exact finite distance')
        assert(GameTooltip:SetAction(3) and not hasLine(MELEE_RANGE) and not hasLine(format(SPELL_RANGE, '5')), 'Heroic Strike hides the basic range line')
        assert(GameTooltip:SetAction(4) and not hasLine(SPELL_RANGE_UNLIMITED), 'Disengage hides the same unlimited DBC range')
        local stockUnlimited = SPELL_RANGE_UNLIMITED
        SPELL_RANGE_UNLIMITED = 'Test localized unlimited range'
        assert(GameTooltip:SetAction(1) and hasLine(SPELL_RANGE_UNLIMITED), 'The active Lua locale overrides the fallback string')
        SPELL_RANGE_UNLIMITED = stockUnlimited
    )LUA")));
    Packets.Trainer.Guid = 42;
    Packets.Trainer.Offers.AddDefaulted_GetRef().Spell = 116;
    ++Packets.TrainerRevision;
    TestTrue(TEXT("The stock trainer detail API uses the shared resolved spell description"), Lua.ExecuteString(TEXT(R"LUA(
        local text=GetTrainerServiceDescription(assert(GetTrainerSelectionIndex()))
        assert(text:find('18 to 20 Frost damage',1,true) and not text:find('$',1,true))
    )LUA")));
    Packets.CloseTrainer();
    Player.SetField(UnitField::LEVEL,20);
    auto& Aura=Player.Auras[0];
    Aura.bActive=true; Aura.SpellId=21084; Aura.Level=20; Aura.CasterGuid=1;
    Aura.Flags=0x39; Aura.DurationMs=Aura.RemainingMs=1800000; Aura.UpdatedAt=FPlatformTime::Seconds();
    TestTrue(TEXT("Tooltip content can change from 36 rows to an aura"),Lua.ExecuteString(TEXT(R"LUA(
        ReuseTip=CreateFrame('GameTooltip','ReuseTip',UIParent)
        ReuseTip:SetOwner(UIParent,'ANCHOR_NONE'); ReuseTip:SetPoint('CENTER')
        for i=1,36 do ReuseTip:AddDoubleLine('Previous item row '..i,'Right '..i) end
        ReuseTip:Show()
        ReuseTip:SetUnitBuff('player',1)
        assert(ReuseTip:IsShown() and ReuseTip:GetSpell()=='Seal of Righteousness')
        for i=ReuseTip:NumLines()+1,36 do
            assert(not _G['ReuseTipTextLeft'..i]:IsShown(),'left row survived reuse')
            assert(not _G['ReuseTipTextRight'..i]:IsShown(),'right row survived reuse')
        end
    )LUA")));
    Aura.bActive=false;
    TestTrue(TEXT("A removed aura clears display, spell context and owner"),Lua.ExecuteString(TEXT(R"LUA(
        ReuseTip:SetUnitBuff('player',1)
        assert(not ReuseTip:IsShown() and ReuseTip:NumLines()==0 and ReuseTip:GetSpell()==nil)
        assert(not ReuseTip:IsOwned(UIParent) and ReuseTip:GetOwner()==nil)
    )LUA")));
    TestTrue(TEXT("First double line can use a larger title font than following single lines"),Lua.ExecuteString(TEXT(R"LUA(
        ReuseTip:SetOwner(UIParent,'ANCHOR_NONE')
        ReuseTip:SetPoint('CENTER')
        ReuseTip:ClearLines()
        ReuseTip:AddDoubleLine('Long weapon title','Speed 2.00')
        ReuseTipTextLeft1:SetFont('Fonts\\FRIZQT__.TTF',24)
        ReuseTipTextRight1:SetFont('Fonts\\FRIZQT__.TTF',24)
        ReuseTip:AddLine('Short')
        ReuseTip:Show()
    )LUA")));
    Frames.RefreshLayout();
    const auto Left=Frames.GetRegionRect(TEXT("ReuseTipTextLeft1"));
    const auto Right=Frames.GetRegionRect(TEXT("ReuseTipTextRight1"));
    const auto Rect=Frames.GetLayoutRect(Frames.FindFrame(TEXT("ReuseTip")));
    TestTrue(TEXT("The reused tooltip has an anchor and a screen rectangle"),Rect.Z>0 && Rect.W>0);
    TestTrue(FString::Printf(TEXT("Mixed rows preserve the column gap and border (left %.2f + %.2f, right %.2f + %.2f, tooltip %.2f + %.2f)"),
        Left.X,Left.Z,Right.X,Right.Z,Rect.X,Rect.Z),
        Left.Z>0 && Right.Z>0 && Left.X+Left.Z+8<=Right.X && Right.X+Right.Z<=Rect.X+Rect.Z-7);
    return true;
}
#endif
