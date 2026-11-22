#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/ScopeExit.h"
#include "Formats/Dbc/DbcStore.h"
#include "Layout/Children.h"
#include "Mpq/MpqManager.h"
#include "UObject/StrongObjectPtr.h"
#include "Widgets/SWowQuestDialog.h"
#include "Widgets/Text/STextBlock.h"
#include "WowConnectionManager.h"
#include "WowLuaVM.h"
#include "../LuaApi/LuaApiRegistry.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
namespace
{
void QuestRewardText(const TSharedRef<SWidget>& Widget, TSet<FString>& Text)
{
    if (Widget->GetType() == TEXT("STextBlock")) Text.Add(StaticCastSharedRef<STextBlock>(Widget)->GetText().ToString());
    FChildren* Children = Widget->GetChildren();
    for (int32 Index = 0; Children && Index < Children->Num(); ++Index)
        QuestRewardText(Children->GetChildAt(Index), Text);
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudQuestRewardPresentation, "WowUnreal.Hud.QuestRewardPresentation",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FHudQuestRewardPresentation::RunTest(const FString&)
{
    auto& Dbc = FDbcStore::Get();
    if (!Dbc.IsLoaded() || !Dbc.IsDeferredLoaded())
    {
        FString DataPath;
        FMpqManager Mpq;
        if (!TestTrue(TEXT("Open the stock spell and character title records"),
            FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath) && Mpq.Initialize(DataPath))) return false;
        if (!Dbc.IsLoaded()) Dbc.LoadAll(Mpq);
        if (!Dbc.IsDeferredLoaded()) Dbc.LoadDeferred(Mpq);
    }
    const TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    auto& Details = Connection->PacketHandler.QuestDetails;
    Details.QuestId = 1788;
    Details.Title = TEXT("The Tome of Divinity");
    Details.DisplaySpell = 7328;
    Details.CastSpell = 7329;
    Details.HonorTenths = 357;
    Details.ArenaPoints = 19;
    Details.Talents = 2;
    Details.TitleId = 1;

    const auto Dialog = SNew(SWowQuestDialog);
    Dialog->ShowQuestReward(Details);
    TSet<FString> Rows;
    QuestRewardText(Dialog, Rows);
    TestTrue(TEXT("The spell and each reward with nonzero data have visible native rows"),
        Rows.Contains(TEXT("Rewards")) && Rows.Contains(TEXT("You will learn:")) && Rows.Contains(TEXT("Redemption")) &&
        Rows.Contains(TEXT("Bonus honor:")) && Rows.Contains(TEXT("35")) && Rows.Contains(TEXT("Bonus arena points:")) &&
        Rows.Contains(TEXT("19")) && Rows.Contains(TEXT("Bonus talents:")) && Rows.Contains(TEXT("2")) &&
        Rows.Contains(TEXT("You shall be granted the title:")));

    FWowLuaVM Lua;
    if (!TestTrue(TEXT("Open a Lua environment for the original reward getters"), Lua.Initialize())) return false;
    FWowLuaContext Context;
    Context.ConnectionManager = Connection.Get();
    Context.EntityManager = &Connection->PacketHandler.EntityManager;
    Context.bQuestRewardDialogActive = true;
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT { WowLuaApi::ClearContext(Lua.GetState()); };
    TestTrue(TEXT("The getters use the original spell flags and honor units"), Lua.ExecuteString(TEXT(R"LUA(
        local icon,name,trade,learn=GetRewardSpell()
        assert(type(icon)=='string' and #icon>0 and name=='Redemption' and trade==nil and learn==1)
        assert(GetRewardHonor()==35 and GetRewardArenaPoints()==19 and GetRewardTalents()==2)
        assert(type(GetRewardTitle())=='string' and #GetRewardTitle()>0)
    )LUA")));
    Details.CastSpell = -1;
    TestTrue(TEXT("The signed placeholder cannot mark a spell as learned"), Lua.ExecuteString(TEXT(
        "local icon,name,trade,learn=GetRewardSpell(); assert(icon and name=='Redemption' and not trade and not learn)")));
    Dialog->ShowQuestDetails(Details);
    Rows.Reset();
    QuestRewardText(Dialog, Rows);
    TestTrue(TEXT("An active spell reward uses the cast wording"), Rows.Contains(TEXT("The following spell will be cast on you:")));
    Context.bQuestRewardDialogActive = false;
    TestTrue(TEXT("A closed offer exposes no stale values and returns the four nil spell values"), Lua.ExecuteString(TEXT(
        "assert(select('#',GetRewardSpell())==4 and not GetRewardSpell() and not GetRewardTitle() and GetRewardHonor()==0 "
        "and GetRewardArenaPoints()==0 and GetRewardTalents()==0)")));
    return true;
}
#endif
