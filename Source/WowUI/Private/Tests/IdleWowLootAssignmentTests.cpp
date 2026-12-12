#include "Misc/AutomationTest.h"
#include "Components/CanvasPanel.h"
#include "Misc/ScopeExit.h"
#include "UObject/StrongObjectPtr.h"
#include "WowConnectionManager.h"
#include "WowEventSystem.h"
#include "WowFrameManager.h"
#include "WowLuaVM.h"
#include "../LuaApi/LuaApiRegistry.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowLootAssignments, "WowUnreal.Hud.CorpseLootAssignments",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowLootAssignments::RunTest(const FString&)
{
    FWowLuaVM Lua;
    if (!TestTrue(TEXT("Initialize the Lua VM"), Lua.Initialize())) return false;
    FWowFrameManager Frames;
    FWowEventSystem Events;
    const TStrongObjectPtr<UCanvasPanel> Canvas(NewObject<UCanvasPanel>());
    const TStrongObjectPtr<UWowConnectionManager> Net(NewObject<UWowConnectionManager>());
    FWowLuaContext Context;
    auto& Handler=Net->PacketHandler;
    Context.ConnectionManager=Net.Get();
    Context.EntityManager=&Handler.EntityManager;
    Context.FrameManager=&Frames;
    Context.EventSystem=&Events;
    WowLuaApi::SetContext(Lua.GetState(),&Context);
    ON_SCOPE_EXIT { WowLuaApi::ClearContext(Lua.GetState()); };
    Events.SetLuaVM(&Lua);
    Events.SetFrameManager(&Frames);
    Frames.SetEventSystem(&Events);
    Frames.Initialize(Canvas.Get());
    auto& Corpse = Handler.EntityManager.PromoteToTyped(1, WowTypeMask::OBJECT | WowTypeMask::UNIT);
    Corpse.Entry = 69; // Diseased Timber Wolf from the 12340 creature template.
    Corpse.SetField(UnitField::LEVEL, 2);
    Handler.CreatureNameCache.Add(Corpse.Entry, TEXT("Diseased Timber Wolf"));
    Context.WorldMouseoverGuid=1;
    Handler.PlayerNameCache.Add(3,TEXT("Leader"));
    Handler.PlayerNameCache.Add(5,TEXT("Scout"));
    Handler.HandlePacket(WowOpcode::SMSG_LOOT_LIST,{1,0,0,0,0,0,0,0,1,3,1,5});
    Handler.HandlePacket(WowOpcode::SMSG_LOOT_LIST,{1,0,0,0,0,0,0,0,0,0x81});
    if (!TestTrue(TEXT("A corpse can report a master and an independently assigned looter"), Lua.ExecuteString(TEXT(
        "MASTER_LOOTER='Master Looter'; LOOT='Loot'; Tip=CreateFrame('GameTooltip','OwnerTip',UIParent); "
        "assert(Tip:SetUnit('mouseover') and Tip:IsVisible() and OwnerTipTextLeft1:GetText()=='Diseased Timber Wolf')"),
        TEXT("=CorpseLootAssignmentTooltip")))) return false;
    auto* State=Frames.GetTooltipState(Frames.FindFrame(TEXT("OwnerTip")));
    if (!TestNotNull(TEXT("The normal GameTooltip has state"),State)) return false;
    TestTrue(TEXT("Both localized corpse tooltip lines survive a truncated replacement"),State->Lines.Num()>=2
        && State->Lines[State->Lines.Num()-2].Text==TEXT("Master Looter: Leader") && State->Lines.Last().Text==TEXT("Loot: Scout"));
    Handler.HandlePacket(WowOpcode::SMSG_LOOT_LIST,{1,0,0,0,0,0,0,0,0,0});
    if (!TestTrue(TEXT("Solo loot repaints the same corpse tooltip"), Lua.ExecuteString(TEXT(
        "assert(Tip:SetUnit('mouseover') and Tip:IsVisible() and OwnerTipTextLeft1:GetText()=='Diseased Timber Wolf')"),
        TEXT("=CorpseSoloLootTooltip")))) return false;
    TestFalse(TEXT("Solo loot clears both previous assignments"),State->Lines.ContainsByPredicate([](const auto& Line) {
        return Line.Text.Contains(TEXT("Leader")) || Line.Text.Contains(TEXT("Scout"));
    }));
    auto& Object = Handler.EntityManager.PromoteToTyped(2, WowTypeMask::OBJECT | WowTypeMask::GAMEOBJECT);
    Object.Entry = Corpse.Entry;
    Context.WorldMouseoverGuid = Object.Guid;
    TestTrue(TEXT("A game object sharing a template number cannot inherit the creature name"),
        Lua.ExecuteString(TEXT("assert(UnitName('mouseover') == nil)"), TEXT("=NonUnitMouseover")));
    return true;
}
#endif
