#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/ScopeExit.h"
#include "Mpq/MpqManager.h"
#include "UObject/StrongObjectPtr.h"
#include "WowConnectionManager.h"
#include "WowLuaVM.h"
#include "WowQuestDialogText.h"
#include "WowUpdateFields.h"
#include "../LuaApi/LuaApiRegistry.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowQuestDialogTextTest, "WowUnreal.Hud.QuestDialogText",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowQuestDialogTextTest::RunTest(const FString&)
{
    FString Path;
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Open the 12340 UI data"),
        FParse::Value(FCommandLine::Get(), TEXT("wowdata="), Path) && Mpq.Initialize(Path))) return false;
    auto& Dbc = FDbcStore::Get();
    if (!Dbc.IsLoaded()) Dbc.LoadAll(Mpq);
    if (!Dbc.IsDeferredLoaded()) Dbc.LoadDeferred(Mpq);
    const auto* Bronze = Dbc.ItemUi().PageMaterialName(5);
    if (!TestTrue(TEXT("The stock PageTextMaterial row maps 5 to Bronze"), Bronze && *Bronze == TEXT("Bronze"))) return false;
    for (const TCHAR* Tile : {TEXT("TopLeft"), TEXT("TopRight"), TEXT("BotLeft"), TEXT("BotRight")})
    {
        TArray<uint8> Art;
        TestTrue(FString::Printf(TEXT("The stock Bronze %s texture is present"), Tile),
            Mpq.ReadFile(FString::Printf(TEXT("Interface\\ItemTextFrame\\ItemText-Bronze-%s.blp"), Tile), Art) && !Art.IsEmpty());
    }

    const TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    auto& Handler = Connection->PacketHandler;
    constexpr uint64 SignGuid = 2;
    auto& Sign = Handler.EntityManager.PromoteToTyped(SignGuid, WowTypeMask::OBJECT | WowTypeMask::GAMEOBJECT);
    Sign.Entry = 174682;
    auto& SignTemplate = Handler.GameObjectTemplates.Add(Sign.Entry);
    SignTemplate.Type = WowGameObjectType::QUESTGIVER;
    SignTemplate.Name = TEXT("Beware of Pterrordax");
    Handler.CreatureNameCache.Add(Sign.Entry, TEXT("An unrelated creature"));
    SignTemplate.Data[2] = 5;

    constexpr uint64 LetterGuid = 3;
    auto& Letter = Handler.EntityManager.PromoteToTyped(LetterGuid, WowTypeMask::OBJECT | WowTypeMask::ITEM);
    Letter.Entry = 1972;
    auto& LetterTemplate = Handler.ItemTemplates.Add(Letter.Entry);
    LetterTemplate.PageMaterial = 1;
    LetterTemplate.Name = TEXT("Westfall Deed");

    Handler.EntityManager.LocalPlayerGuid = 1;
    Handler.PlayerNameCache.Add(1, TEXT("Adventurer"));
    auto& Player = Handler.EntityManager.PromoteToTyped(1, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    Player.SetField(UnitField::BYTES_0, 1u | (1u << 8));

    FWowLuaVM Lua;
    if (!TestTrue(TEXT("Initialize Lua"), Lua.Initialize())) return false;
    FWowLuaContext Context;
    Context.ConnectionManager = Connection.Get();
    Context.EntityManager = &Handler.EntityManager;
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT { WowLuaApi::ClearContext(Lua.GetState()); };

    const auto LoadStock = [&](const TCHAR* Name)
    {
        TArray<uint8> Bytes;
        if (!Mpq.ReadFile(FString(TEXT("Interface\\FrameXML\\")) + Name, Bytes)) return false;
        Bytes.Add(0);
        return Lua.ExecuteString(UTF8_TO_TCHAR(reinterpret_cast<const char*>(Bytes.GetData())), Name);
    };
    if (!TestTrue(TEXT("Load the unmodified stock quest consumers"),
        LoadStock(TEXT("QuestInfo.lua")) && LoadStock(TEXT("QuestFrame.lua")))) return false;
    if (!TestTrue(TEXT("Create a surface for the stock text and material consumers"), Lua.ExecuteString(TEXT(R"LUA(
        function EmptyQuestText()
            return GetTitleText()=='' and GetQuestText()=='' and GetObjectiveText()=='' and
                GetProgressText()=='' and GetRewardText()=='' and select('#',GetQuestText())==1
        end
        function QuestTextNode(name)
            return {
                text='', visible=true,
                GetName=function() return name end,
                SetText=function(self,text) self.text=text end,
                SetTexture=function(self,texture) self.texture=texture end,
                Show=function(self) self.visible=true end,
                Hide=function(self) self.visible=false end,
                SetAlphaGradient=function() end,
                SetTextColor=function() end,
                Enable=function(self) self.enabled=true end,
                Disable=function(self) self.enabled=false end,
            }
        end
        QuestInfoFrame={}
        QuestInfoTitleHeader=QuestTextNode()
        QuestInfoDescriptionText=QuestTextNode()
        QuestInfoObjectivesText=QuestTextNode()
        QuestInfoRewardText=QuestTextNode()
        QuestFrameProgressPanel=QuestTextNode('QAProgress')
        QuestProgressTitleText=QuestTextNode()
        QuestProgressText=QuestTextNode()
        QuestFrameCompleteButton=QuestTextNode()
        QuestFrameRewardPanel=QuestTextNode()
        QuestFrameDetailPanel=QuestTextNode()
        QuestFrameGreetingPanel=QuestTextNode()
        QuestFrameNpcNameText=QuestTextNode()
        QuestFramePortrait=QuestTextNode()
        function SetPortraitTexture(_, unit) PortraitUnit=unit end
        function CheckQuestSource(name, guid)
            QuestFrame_SetPortrait()
            assert(QuestFrameNpcNameText.text==name and UnitGUID('QUESTNPC')==guid)
            assert(not UnitExists('questnpc') and not PortraitUnit)
            assert(QuestFramePortrait.texture==[[Interface\QuestFrame\UI-QuestLog-BookIcon]])
        end
        for _, suffix in ipairs({'TopLeft','TopRight','BotLeft','BotRight'}) do
            _G['QAProgressMaterial'..suffix]=QuestTextNode()
        end
        GetMaterialTextColors=function() return {1,1,1},{0,0,0} end
        QuestFrameProgressItems_Update=function() end
        QUEST_FADING_DISABLE='1'
        assert(EmptyQuestText() and GetQuestBackgroundMaterial()==nil)
    )LUA")))) return false;

    auto& Details = Handler.QuestDetails;
    Details.QuestId = 4501;
    Details.QuestGiverGuid = SignGuid;
    Details.DividerGuid = 4; // An unrelated share must not replace the board's name.
    Details.Title = TEXT("Beware of Pterrordax");
    Details.Details = TEXT("A $c is wanted.$BBring proof.");
    Details.Objectives = TEXT("Find the pterrordax.");
    Context.bQuestDialogActive = true;
    TestTrue(TEXT("The original offer labels see formatted text and the real Bronze material"), Lua.ExecuteString(TEXT(R"LUA(
        CheckQuestSource('Beware of Pterrordax', '0x0000000000000002')
        QuestInfo_ShowTitle(); QuestInfo_ShowDescriptionText(); QuestInfo_ShowObjectivesText()
        assert(QuestInfoTitleHeader.text=='Beware of Pterrordax')
        assert(QuestInfoDescriptionText.text=='A warrior is wanted.\nBring proof.')
        assert(QuestInfoObjectivesText.text=='Find the pterrordax.')
        assert(GetProgressText()=='' and GetRewardText()=='' and QuestFrame_GetMaterial()=='Bronze')
        QuestFrame_SetMaterial(QuestFrameProgressPanel,QuestFrame_GetMaterial())
        assert(QAProgressMaterialTopLeft.visible and QAProgressMaterialTopLeft.texture:find('ItemText-Bronze-TopLeft',1,true))
    )LUA")));
    TestTrue(TEXT("The native material uses the stock gold title and parchment-colored body ink"),
        WowQuestDialogText::InkColor(*Bronze, true).ToFColorSRGB() == FColor(237,209,0) &&
        WowQuestDialogText::InkColor(*Bronze, false).ToFColorSRGB() == FColor(46,31,15));

    Details.DividerGuid = 0;
    Details.QuestGiverGuid = LetterGuid;
    Details.Details = TEXT("Well, $c, is it done?");
    Details.RequestedItems.Emplace();
    TestTrue(TEXT("The progress frame receives only progress text and discards the previous overlay"), Lua.ExecuteString(TEXT(R"LUA(
        CheckQuestSource('Westfall Deed', '0x0000000000000003')
        QuestFrameProgressPanel_OnShow()
        assert(QuestProgressTitleText.text=='Beware of Pterrordax' and QuestProgressText.text=='Well, warrior, is it done?')
        assert(GetQuestText()=='' and GetObjectiveText()=='' and GetRewardText()=='' and not QuestFrameCompleteButton.enabled)
        assert(GetQuestBackgroundMaterial()=='Parchment' and not QAProgressMaterialTopLeft.visible)
    )LUA")));
    Details.RequestedItems.Reset();
    Details.QuestGiverGuid = 1;
    Details.DividerGuid = 4;
    Handler.PlayerNameCache.Add(4, TEXT("Companion"));
    TestTrue(TEXT("A real shared offer uses the same sharer as the native caption"), Lua.ExecuteString(TEXT(
        "assert(UnitGUID('questnpc')=='0x0000000000000004' and UnitName('questnpc')=='Companion')")));
    Details.DividerGuid = 0;
    Details.Details = TEXT("Thank you, $c.");
    Context.bQuestRewardPage = true;
    TestTrue(TEXT("The original reward consumer sees only the reward body for a unit giver"), Lua.ExecuteString(TEXT(R"LUA(
        QuestFrame_SetPortrait()
        assert(UnitExists('questnpc')==1 and PortraitUnit=='questnpc')
        QuestInfo_ShowRewardText()
        assert(QuestInfoRewardText.text=='Thank you, warrior.' and GetProgressText()=='' and GetQuestText()=='')
        assert(GetObjectiveText()=='' and GetQuestBackgroundMaterial()==nil and QuestFrame_GetMaterial()=='Parchment')
    )LUA")));
    Context.bQuestDialogActive = false;
    TestTrue(TEXT("Closing leaves neither the previous text nor its identity accessible"),
        Lua.ExecuteString(TEXT("assert(EmptyQuestText() and GetQuestBackgroundMaterial()==nil and "
            "UnitName('questnpc')==nil and UnitGUID('questnpc')==nil and not UnitExists('questnpc'))")));
    Handler.GossipMenu.Guid = SignGuid;
    Handler.GossipMenu.Revision = 42;
    Handler.GossipMenu.bQuestList = true;
    Context.ShownQuestMenuRevision = 42;
    TestTrue(TEXT("An open quest greeting exposes the same board as questnpc"), Lua.ExecuteString(TEXT(
        "PortraitUnit=nil; CheckQuestSource('Beware of Pterrordax', '0x0000000000000002')")));
    Handler.GossipMenu.bQuestList = false;
    TestTrue(TEXT("An ordinary gossip greeting exposes the board as npc without an open quest page"),
        Lua.ExecuteString(TEXT("assert(UnitName('npc')=='Beware of Pterrordax' and not UnitExists('npc') and "
            "UnitGUID('questnpc')==nil and UnitName('questnpc')==nil)")));
    Handler.GossipMenu.bQuestList = true;
    Context.ShownQuestMenuRevision = 41;
    TestTrue(TEXT("A stale greeting revision does not expose a quest source"),
        Lua.ExecuteString(TEXT("assert(UnitGUID('questnpc')==nil and UnitName('questnpc')==nil)")));
    return true;
}
#endif
