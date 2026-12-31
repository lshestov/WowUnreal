#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
#include "Components/CanvasPanel.h"
#include "Formats/Dbc/DbcStore.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/ScopeExit.h"
#include "UObject/StrongObjectPtr.h"
#include "WowConnectionManager.h"
#include "WowUpdateFields.h"
#include "WowTooltipTestFonts.h"
#include "../LuaApi/LuaApiRegistry.h"

namespace
{
FString StockScript(FMpqManager& Mpq, const TCHAR* File, const TCHAR* Name, const TCHAR* Event = TEXT("OnEnter"))
{
    const FString Path = FString(TEXT("Interface\\FrameXML\\")) + File;
    TArray<uint8> Bytes;
    if (!Mpq.ReadFile(Path, Bytes)) return {};
    for (const auto& Definition : FWowFrameXmlParser::ParseXml(Bytes, Path))
        if (Definition.Type == FWowXmlDirective::EType::Frame && Definition.FrameDef.Name == Name)
            for (const auto& Script : Definition.FrameDef.Scripts)
                if (Script.Event == Event) return Script.Code;
    return {};
}

FString StockFunction(FMpqManager& Mpq, const TCHAR* File, const TCHAR* Function)
{
    const FString Path = FString(TEXT("Interface\\FrameXML\\")) + File;
    TArray<uint8> Bytes;
    if (!Mpq.ReadFile(Path, Bytes)) return {};
    Bytes.Add(0);
    const FString Source = UTF8_TO_TCHAR(reinterpret_cast<const char*>(Bytes.GetData()));
    const FString Prefix = FString(TEXT("function ")) + Function + TEXT("(");
    const int32 Start = Source.Find(Prefix, ESearchCase::CaseSensitive);
    if (Start == INDEX_NONE) return {};
    const int32 End = Source.Find(TEXT("\nfunction "), ESearchCase::CaseSensitive, ESearchDir::FromStart, Start + Prefix.Len());
    return End == INDEX_NONE ? Source.Mid(Start) : Source.Mid(Start, End - Start);
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowQuestRewardTooltipTest, "WowUnreal.Hud.QuestRewardTooltip",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowQuestRewardTooltipTest::RunTest(const FString&)
{
    FString Path;
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Open the 12340 UI and spell records"),
        FParse::Value(FCommandLine::Get(), TEXT("wowdata="), Path) && Mpq.Initialize(Path))) return false;
    auto& Dbc = FDbcStore::Get();
    if (!Dbc.IsLoaded()) Dbc.LoadAll(Mpq);
    if (!Dbc.IsDeferredLoaded()) Dbc.LoadDeferred(Mpq);
    if (!TestTrue(TEXT("Redemption and Summon Imp have real display records"),
        Dbc.Spells().GetById(7328) && Dbc.Spells().GetById(688))) return false;

    const FString QuestInfoEnter = StockScript(Mpq, TEXT("QuestInfo.xml"), TEXT("QuestInfoRewardItemTemplate"));
    const FString QuestItemEnter = StockScript(Mpq, TEXT("QuestFrameTemplates.xml"), TEXT("QuestItemTemplate"));
    const FString QuestLogEnter = StockScript(Mpq, TEXT("QuestLogFrame.xml"), TEXT("QuestLogRewardItemTemplate"));
    const FString QuestInfoClick = StockScript(Mpq, TEXT("QuestInfo.xml"), TEXT("QuestInfoRewardItemTemplate"), TEXT("OnClick"));
    const FString QuestItemClick = StockScript(Mpq, TEXT("QuestFrameTemplates.xml"), TEXT("QuestItemTemplate"), TEXT("OnClick"));
    if (!TestTrue(TEXT("Find the three original hover handlers"),
        !QuestInfoEnter.IsEmpty() && !QuestItemEnter.IsEmpty() && !QuestLogEnter.IsEmpty())) return false;

    FWowFontManager Fonts;
    FWowLuaVM Lua;
    if (!TestTrue(TEXT("Initialize the Lua VM"), Lua.Initialize())) return false;
    const TStrongObjectPtr<UCanvasPanel> Canvas(NewObject<UCanvasPanel>());
    const TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    FWowFrameManager Frames;
    FWowEventSystem Events;
    FWowLuaContext Context;
    auto& Packets = Connection->PacketHandler;
    Packets.EntityManager.LocalPlayerGuid = 1;
    auto& Player = Packets.EntityManager.PromoteToTyped(1, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    Player.SetField(UnitField::LEVEL, 10);
    bool bShift = false;
    bool bControl = false;
    Context.KeyDown = [&bShift, &bControl](const FKey& Key)
    {
        return (bShift && Key == EKeys::LeftShift) || (bControl && Key == EKeys::LeftControl);
    };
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
    Events.CreateFrameObject(Frames.FindFrame(TEXT("UIParent")), TEXT("UIParent"));
    if (!WowTooltipTest::LoadFonts(*this, Lua, Mpq, Frames, Fonts)) return false;

    // Cache rows from quest_template and item_template in the bundled AzerothCore world.
    const auto CacheItem = [&](uint32 ItemId, uint32 DisplayId, const TCHAR* Name)
    {
        auto& Item = Packets.ItemTemplates.Add(ItemId);
        Item.Id = ItemId;
        Item.DisplayId = DisplayId;
        Item.Name = Name;
        Item.Quality = 1;
    };
    CacheItem(80, 16854, TEXT("Soft Fur-lined Shoes"));
    CacheItem(6070, 17173, TEXT("Wolfskin Bracers"));
    CacheItem(6078, 18664, TEXT("Pikeman Shield"));
    CacheItem(50432, 8952, TEXT("Diseased Wolf Pelt"));
    const FWowQuestRewardItem WolfChoices[] = {{80, 1, 16854}, {6070, 1, 17173}};
    const FWowQuestRewardItem Shield{6078, 1, 18664};
    Packets.QuestLog.AddDefaulted_GetRef().QuestId = 54;
    auto& ShieldQuest = Packets.QuestTemplates.Add(54);
    ShieldQuest.Id = 54;
    ShieldQuest.Title = TEXT("Report to Goldshire");
    ShieldQuest.Objectives = TEXT("Speak to Marshal Dughan.");
    ShieldQuest.Rewards.Add(Shield);
    Packets.QuestLog.AddDefaulted_GetRef().QuestId = 33;
    Packets.QuestTemplates.Add(33).Choices.Append(WolfChoices, UE_ARRAY_COUNT(WolfChoices));
    Packets.QuestLog.AddDefaulted_GetRef().QuestId = 8344;
    auto& ImpQuest = Packets.QuestTemplates.Add(8344);
    ImpQuest.RewardSpell = 688;
    ImpQuest.RewardSpellCast = 7763;

    auto& Dialog = Packets.QuestDetails;
    Context.bQuestDialogActive = true;
    Dialog.QuestId = 33;
    Dialog.ChoiceRewards.Append(WolfChoices, UE_ARRAY_COUNT(WolfChoices));
    if (!TestTrue(TEXT("Create tooltip owners for the stock scripts"), Lua.ExecuteString(TEXT(R"lua(
        GameTooltip = CreateFrame('GameTooltip', 'GameTooltip', UIParent)
        RewardTip = CreateFrame('GameTooltip', 'RewardTip', UIParent)
        QuestInfoFrame = {tooltip='RewardTip', questLog=false}
        RewardRow = CreateFrame('Button', 'RewardRow', UIParent)
        RewardRow.rewardType = 'item'; RewardRow.type = 'choice'; RewardRow:SetID(2)
        function CursorUpdate() end
        function GameTooltip_ShowCompareItem(tip) ComparedItem = select(2, tip:GetItem()) end
        SelectQuestLogEntry(1)
    )lua")))) return false;
    const int64 RowHandle = Frames.FindFrame(TEXT("RewardRow"));
    const auto Hover = [&](const FString& Script, const TCHAR* Assertion)
    {
        Events.SetFrameScript(RowHandle, TEXT("OnEnter"), Script);
        return Events.RunFrameScript(RowHandle, TEXT("OnEnter")) && Lua.ExecuteString(Assertion);
    };
    TestTrue(TEXT("QuestInfo opens the dialog's second choice and sends its link to comparisons"), Hover(QuestInfoEnter, TEXT(R"lua(
        assert(RewardTip:IsShown() and RewardTip:IsOwned(RewardRow) and RewardTip:NumLines()>0)
        local name, link = RewardTip:GetItem()
        assert(name=='Wolfskin Bracers' and link:find('item:6070:',1,true) and ComparedItem==link and not RewardTip:GetSpell())
    )lua")));
    TestTrue(TEXT("The same button opens a fixed reward from the selected log row"),
        Lua.ExecuteString(TEXT("QuestInfoFrame.questLog=true; RewardRow.type='reward'; RewardRow:SetID(1)")) &&
        Hover(QuestInfoEnter, TEXT("local name,link=RewardTip:GetItem(); assert(name=='Pikeman Shield' and link:find('item:6078:',1,true))")));
    TestTrue(TEXT("The quest log hover updates when selection changes"),
        Lua.ExecuteString(TEXT("SelectQuestLogEntry(2); RewardRow.type='CHOICE'")) &&
        Hover(QuestLogEnter, TEXT("local name,link=GameTooltip:GetItem(); assert(name=='Soft Fur-lined Shoes' and ComparedItem==link)")));

    TestTrue(TEXT("Journal links read fixed and choice rewards and expose quest tooltips"),
        Lua.ExecuteString(TEXT(R"lua(
            assert(GetQuestLogItemLink('choice',2):find('item:6070:',1,true))
            assert(GetQuestLogItemLink('reward',1)==nil and GetQuestLogItemLink('choice',0)==nil)
            SelectQuestLogEntry(1)
            assert(GetQuestLogItemLink('REWARD',1):find('item:6078:',1,true))
            assert(GetQuestLogItemLink('required',1)==nil and GetQuestLogSpellLink()==nil)
            GameTooltip:SetOwner(RewardRow)
            GameTooltip:SetHyperlink(GetQuestLink(1))
            assert(GameTooltip:IsShown() and GameTooltip:NumLines()>=3 and not GameTooltip:GetItem())
            SelectQuestLogEntry(3)
            assert(GetQuestLogSpellLink():find('|Hspell:688|h[Summon Imp]',1,true))
        )lua")));

    const FString InsertLink = StockFunction(Mpq, TEXT("ChatFrame.lua"), TEXT("ChatEdit_InsertLink"));
    const FString ModifiedItem = StockFunction(Mpq, TEXT("ItemButtonTemplate.lua"), TEXT("HandleModifiedItemClick"));
    if (!TestTrue(TEXT("Install original quest and chat-link handlers"),
        !QuestInfoClick.IsEmpty() && !QuestItemClick.IsEmpty() && !InsertLink.IsEmpty() && !ModifiedItem.IsEmpty() &&
        Lua.ExecuteString(InsertLink) && Lua.ExecuteString(ModifiedItem) && Lua.ExecuteString(TEXT(R"lua(
            RewardChat = CreateFrame('EditBox','RewardChat',UIParent)
            function ChatEdit_GetActiveWindow() return RewardChat end
            function DressUpItemLink(link) DressedReward = link end
            function QuestInfoItem_OnClick() RewardChoices = (RewardChoices or 0) + 1 end
            SetModifiedClick('CHATLINK', 'SHIFT-BUTTON1')
            SetModifiedClick('DRESSUP', 'CTRL-BUTTON1')
            QuestInfoFrame.questLog = false; QuestInfoFrame.chooseItems = true
            RewardRow.rewardType = 'item'; RewardRow.type = 'choice'; RewardRow:SetID(2)
            WolfLink = '|cffffffff|Hitem:6070:0:0:0:0:0:0:0:10|h[Wolfskin Bracers]|h|r'
            assert(GetQuestItemLink('CHOICE','2')==WolfLink and GetQuestItemLink('required',2)==nil)
            assert(select('#',GetQuestItemLink('reward',1))==1 and not GetQuestItemLink('invalid',1))
            assert(not GetQuestItemLink('choice',0) and not GetQuestItemLink('choice',1e100))
            assert(not pcall(GetQuestItemLink, false, 1) and not pcall(GetQuestItemLink,'choice'))
        )lua")))) return false;

    Events.SetFrameScript(RowHandle, TEXT("OnClick"), QuestInfoClick);
    bShift = true;
    TestTrue(TEXT("Stock modified choice click links precisely the displayed item without selecting a reward"),
        Events.RunFrameClickScript(RowHandle, TEXT("OnClick"), TEXT("LeftButton"), false) &&
        Lua.ExecuteString(TEXT("assert(RewardChat:GetText()==' '..WolfLink and not RewardChoices); RewardChat:SetText('')")));
    TestTrue(TEXT("The native modified click uses the same item hyperlink and rejects a stale hovered card"),
        WowLuaApi::HandleQuestDialogModifiedClick(Lua.GetState(), "choice", 2, 80) &&
        Lua.ExecuteString(TEXT("assert(RewardChat:GetText()=='')")) &&
        WowLuaApi::HandleQuestDialogModifiedClick(Lua.GetState(), "choice", 2, 6070) &&
        Lua.ExecuteString(TEXT("assert(RewardChat:GetText()==' '..WolfLink); RewardChat:SetText('')")));
    Packets.ItemTemplates.Remove(6070);
    TestTrue(TEXT("A cold item link returns nil and does not send a placeholder to chat"),
        WowLuaApi::HandleQuestDialogModifiedClick(Lua.GetState(), "choice", 2, 6070) &&
        Lua.ExecuteString(TEXT("assert(GetQuestItemLink('choice',2)==nil and RewardChat:GetText()=='')")));
    CacheItem(6070, 17173, TEXT("Wolfskin Bracers"));
    bShift = false;
    bControl = true;
    TestTrue(TEXT("Native Control-click hands a real item link to the original dressing-room handler"),
        WowLuaApi::HandleQuestDialogModifiedClick(Lua.GetState(), "choice", 2, 6070) &&
        Lua.ExecuteString(TEXT("assert(DressedReward==WolfLink and RewardChat:GetText()=='')")));
    bControl = false;
    TestTrue(TEXT("A plain native click remains available for the quest's regular reward selection"),
        !WowLuaApi::HandleQuestDialogModifiedClick(Lua.GetState(), "choice", 2, 6070));

    Dialog = {};
    Dialog.QuestId = 54;
    Dialog.RewardItems.Add(Shield);
    const int64 Tip = Frames.FindFrame(TEXT("GameTooltip"));
    Packets.ItemTemplates.Remove(6078);
    if (!TestTrue(TEXT("A fixed reward can be hovered before its template arrives"),
        Lua.ExecuteString(TEXT("RewardRow.type='reward'; RewardRow:SetID(1)")) &&
        Hover(QuestItemEnter, TEXT("assert(GameTooltip:IsShown() and GetQuestItemLink('reward',1)==nil)")) &&
        Frames.GetVisibleDynamicItemTooltips().Contains(Tip))) return false;
    CacheItem(6078, 18664, TEXT("Pikeman Shield"));
    WowLuaApi::UpdateDynamicItemTooltips(Lua.GetState());
    TestTrue(TEXT("The visible preview resolves once without moving the mouse and keeps the detailed link"),
        !Frames.GetVisibleDynamicItemTooltips().Contains(Tip) && Lua.ExecuteString(TEXT(
            "local name,link=GameTooltip:GetItem(); assert(name=='Pikeman Shield' and link==GetQuestItemLink('reward',1))")));
    Packets.ItemTemplates.Remove(6078);
    WowLuaApi::ShowQuestItemTooltip(Lua.GetState(), Tip, 6078);
    WowLuaApi::ShowQuestItemTooltip(Lua.GetState(), Tip, 6070);
    CacheItem(6078, 18664, TEXT("Pikeman Shield"));
    WowLuaApi::UpdateDynamicItemTooltips(Lua.GetState());
    TestTrue(TEXT("A late response cannot replace the next card"),
        Lua.ExecuteString(TEXT("assert(GameTooltip:GetItem()=='Wolfskin Bracers')")));
    TestTrue(TEXT("The quest dialog has its own fixed reward table"),
        Lua.ExecuteString(TEXT("RewardRow.type='reward'; RewardRow:SetID(1)")) &&
        Hover(QuestItemEnter, TEXT("assert(GameTooltip:GetItem()=='Pikeman Shield' and select(2,GameTooltip:GetItem())==GetQuestItemLink('reward',1))")));
    Dialog = {};
    Dialog.QuestId = 33;
    Dialog.RequestedItems.Emplace().Items.Add(FWowQuestRewardItem{50432, 8, 8952});
    TestTrue(TEXT("The request-items phase displays the server's objective item"),
        Lua.ExecuteString(TEXT("RewardRow.type='required'; RewardRow:SetID(1)")) &&
        Hover(QuestItemEnter, TEXT("assert(GameTooltip:GetItem()=='Diseased Wolf Pelt')")));
    Events.SetFrameScript(RowHandle, TEXT("OnClick"), QuestItemClick);
    bShift = true;
    TestTrue(TEXT("The original request-item template links the required item, without using the selected journal quest"),
        Events.RunFrameClickScript(RowHandle, TEXT("OnClick"), TEXT("LeftButton"), false) && Lua.ExecuteString(TEXT(R"lua(
            local expected = '|cffffffff|Hitem:50432:0:0:0:0:0:0:0:10|h[Diseased Wolf Pelt]|h|r'
            assert(RewardChat:GetText()==' '..expected and GetQuestItemLink('required',1)==expected)
            assert(GetQuestItemLink('reward',1)==nil and GetQuestSpellLink()==nil)
            RewardChat:SetText('')
        )lua")));
    bShift = false;
    TestTrue(TEXT("The item methods reject nonexistent rows and unsupported types"), Lua.ExecuteString(TEXT(R"lua(
        local ok, err=pcall(GameTooltip.SetQuestItem, GameTooltip, 'required', 0)
        assert(not ok and err:find('Invalid quest item in SetQuestItem',1,true))
        ok, err=pcall(GameTooltip.SetQuestLogItem, GameTooltip, 'required', 1)
        assert(not ok and err:find('Invalid quest item in SetQuestLogItem',1,true))
    )lua")));

    Dialog = {};
    Dialog.QuestId = 1788;
    Dialog.DisplaySpell = 7328;
    Dialog.CastSpell = 7329;
    TestTrue(TEXT("The dialog displays the reward spell and clears the previous item context"),
        Lua.ExecuteString(TEXT("SelectQuestLogEntry(3); QuestInfoFrame.questLog=false; RewardRow.rewardType='spell'")) &&
        Hover(QuestInfoEnter, TEXT(R"lua(
            local name,_,id=RewardTip:GetSpell()
            assert(name=='Redemption' and id==7328 and RewardTip:IsShown() and RewardTip:NumLines()>1 and not RewardTip:GetItem())
        )lua")));
    bShift = true;
    Events.SetFrameScript(RowHandle, TEXT("OnClick"), QuestInfoClick);
    TestTrue(TEXT("Stock and native spell cards link Redemption, never its hidden teaching cast or the selected journal spell"),
        Events.RunFrameClickScript(RowHandle, TEXT("OnClick"), TEXT("LeftButton"), false) && Lua.ExecuteString(TEXT(R"lua(
            RedemptionLink = '|cff71d5ff|Hspell:7328|h[Redemption]|h|r'
            assert(GetQuestSpellLink()==RedemptionLink and RewardChat:GetText()==' '..RedemptionLink)
            RewardChat:SetText('')
        )lua")) && WowLuaApi::HandleQuestDialogModifiedClick(Lua.GetState(), nullptr, 0, 7328) &&
        Lua.ExecuteString(TEXT("assert(RewardChat:GetText()==' '..RedemptionLink); RewardChat:SetText('')")));
    bShift = false;
    TestTrue(TEXT("The selected quest log spell uses its own display record"),
        Lua.ExecuteString(TEXT("QuestInfoFrame.questLog=true")) &&
        Hover(QuestInfoEnter, TEXT("local _,_,id=RewardTip:GetSpell(); assert(id==688 and RewardTip:NumLines()>1)")));

    Context.bQuestDialogActive = false;
    TestTrue(TEXT("Closed dialogs and quests without a spell leave a clean tooltip empty"), Lua.ExecuteString(TEXT(R"lua(
        GameTooltip:Hide(); GameTooltip:SetOwner(RewardRow,'ANCHOR_RIGHT')
        assert(select('#',GameTooltip:SetQuestRewardSpell())==0 and not GameTooltip:GetSpell() and GameTooltip:NumLines()==0)
        SelectQuestLogEntry(1)
        assert(select('#',GameTooltip:SetQuestLogRewardSpell())==0 and not GameTooltip:GetSpell() and GameTooltip:NumLines()==0)
        assert(not pcall(GameTooltip.SetQuestItem, GameTooltip, 'reward', 1))
        assert(select('#',GetQuestSpellLink())==1 and not GetQuestSpellLink())
        assert(select('#',GetQuestItemLink('reward',1))==1 and not GetQuestItemLink('reward',1))
    )lua")));
    return true;
}
#endif
