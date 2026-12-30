#include "Misc/AutomationTest.h"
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

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowHudSkillGroups, "WowUnreal.Hud.SkillGroups",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowHudSkillGroups::RunTest(const FString&)
{
    FString DataPath;
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Open the original skill category, skill and race/class tables"),
        FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath) && Mpq.Initialize(DataPath))) return false;
    auto& Dbc = FDbcStore::Get();
    if (!Dbc.IsLoaded()) Dbc.LoadAll(Mpq);
    if (!Dbc.IsDeferredLoaded()) Dbc.LoadDeferred(Mpq);
    const auto* Defense = Dbc.SpellBook().Skill(95);
    const auto* FirstAid = Dbc.SpellBook().Skill(129);
    if (!TestNotNull(TEXT("Find Defense"), Defense) || !TestNotNull(TEXT("Find First Aid"), FirstAid)) return false;
    const auto* DefenseCategory = Dbc.SpellBook().SkillCategory(Defense->Category);
    const auto* FirstAidCategory = Dbc.SpellBook().SkillCategory(FirstAid->Category);
    if (!TestNotNull(TEXT("Find the Defense category"), DefenseCategory) ||
        !TestNotNull(TEXT("Find the First Aid category"), FirstAidCategory)) return false;

    FWowLuaVM Lua;
    if (!TestTrue(TEXT("Initialize the isolated Lua VM"), Lua.Initialize(false))) return false;
    WowLuaApi::RegisterAll(Lua.GetState());
    FWowFrameManager Frames;
    FWowEventSystem Events;
    FWowLuaContext Context;
    TStrongObjectPtr<UCanvasPanel> Root(NewObject<UCanvasPanel>());
    TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    Context.FrameManager = &Frames;
    Context.EventSystem = &Events;
    Context.ConnectionManager = Connection.Get();
    Context.EntityManager = &Connection->PacketHandler.EntityManager;
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT { WowLuaApi::ClearContext(Lua.GetState()); Lua.Shutdown(); };
    Events.SetLuaVM(&Lua);
    Events.SetFrameManager(&Frames);
    Frames.SetEventSystem(&Events);
    Frames.Initialize(Root.Get());
    Events.CreateFrameObject(Frames.FindFrame(TEXT("UIParent")), TEXT("UIParent"));

    auto& Entities = *Context.EntityManager;
    Entities.LocalPlayerGuid = 1;
    auto& Player = Entities.PromoteToTyped(1, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    Player.SetField(UnitField::BYTES_0, (1u << 24) | (1u << 8) | 1u);
    Player.SetField(UnitField::LEVEL, 20);
    Player.SetField(PlayerField::CHARACTER_POINTS2, 4);
    // Put the second category first on the wire and check the DBC order.
    Player.SetField(PlayerField::SKILL_INFO, (1u << 16) | 129);
    Player.SetField(PlayerField::SKILL_INFO + 1, (75u << 16) | 20);
    Player.SetField(PlayerField::SKILL_INFO + 3, 95);
    Player.SetField(PlayerField::SKILL_INFO + 4, (100u << 16) | 80);
    Player.SetField(PlayerField::SKILL_INFO + 5, (2u << 16) | 3u);
    const int32 DefenseIndex = DefenseCategory->SortIndex < FirstAidCategory->SortIndex ? 2 : 4;
    if (!Lua.ExecuteString(FString::Printf(TEXT("QAExpectedDefense=%d"), DefenseIndex))) return false;
    WowLuaApi::UpdateSkillPanel(Lua.GetState());
    if (!TestTrue(TEXT("Grouped rows retain rank, bonus, category order and selection by ID"), Lua.ExecuteString(TEXT(R"lua(
        assert(GetNumSkillLines()==4 and select(2,GetSkillLineInfo(1))==1 and select(2,GetSkillLineInfo(3))==1)
        local defense=QAExpectedDefense
        local name,header,_,rank,pending,bonus,maximum=GetSkillLineInfo(defense)
        assert(name=='Defense' and not header and rank==82 and pending==0 and bonus==3 and maximum==102)
        assert(GetAdjustedSkillPoints()==4 and GetSkillLineInfo(0)==nil)
        local observer=CreateFrame('Frame',nil,UIParent)
        QAChanges=0
        observer:RegisterEvent('SKILL_LINES_CHANGED')
        observer:SetScript('OnEvent',function() QAChanges=QAChanges+1 end)
        SetSelectedSkill(defense)
        assert(GetSelectedSkill()==defense)
        CollapseSkillHeader(defense)
        assert(GetNumSkillLines()==4 and QAChanges==0)
        CollapseSkillHeader(defense-1)
        assert(GetNumSkillLines()==3 and GetSelectedSkill()==0 and not select(3,GetSkillLineInfo(defense-1)))
        ExpandSkillHeader(defense-1)
        assert(GetNumSkillLines()==4 and GetSelectedSkill()==defense)
        CollapseSkillHeader(0)
        assert(GetNumSkillLines()==2 and GetSelectedSkill()==0 and QAChanges==3)
        ExpandSkillHeader(0)
        assert(GetNumSkillLines()==4 and GetSelectedSkill()==defense and QAChanges==4)
        local changes=QAChanges
        assert(select('#',CancelSkillUps())==0 and QAChanges==changes+1)
        local _,_,_,after,queued,modifier,cap=GetSkillLineInfo(defense)
        assert(after==rank and queued==0 and modifier==bonus and cap==maximum)
        assert(GetAdjustedSkillPoints()==4 and GetSelectedSkill()==defense)
        assert(select('#',CancelSkillUps(observer))==0 and QAChanges==changes+2)
        CollapseSkillHeader(0)
    )lua")))) return false;
    WowLuaApi::UpdateSkillPanel(Lua.GetState());
    TestTrue(TEXT("An unchanged snapshot preserves the collapsed headers"),
        Lua.ExecuteString(TEXT("assert(GetNumSkillLines()==2 and QAChanges==7)")));
    Player.SetField(PlayerField::SKILL_INFO + 4, (100u << 16) | 81);
    WowLuaApi::UpdateSkillPanel(Lua.GetState());
    return TestTrue(TEXT("The real skill-field change expands categories and restores the selected skill"),
        Lua.ExecuteString(TEXT("assert(QAChanges==8 and GetNumSkillLines()==4 and GetSelectedSkill()==QAExpectedDefense and select(4,GetSkillLineInfo(QAExpectedDefense))==83)")));
}
#endif
