#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Components/CanvasPanel.h"
#include "UObject/StrongObjectPtr.h"
#include "WowConnectionManager.h"
#include "WowEventSystem.h"
#include "WowFrameManager.h"
#include "WowFrameXmlParser.h"
#include "WowLuaVM.h"
#include "Formats/Dbc/DbcStore.h"
#include "Mpq/MpqManager.h"
#include "../LuaApi/LuaApiRegistry.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowInventoryFailureTest, "WowUnreal.Hud.InventoryFailureFeedback",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowInventoryFailureTest::RunTest(const FString&)
{
    FString Path;
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Open the original game data"), FParse::Value(FCommandLine::Get(), TEXT("wowdata="), Path) && Mpq.Initialize(Path)))
        return false;
    auto& Dbc = FDbcStore::Get();
    if (!Dbc.IsLoaded()) Dbc.LoadAll(Mpq);
    if (!Dbc.IsDeferredLoaded()) Dbc.LoadDeferred(Mpq);

    FWowLuaVM Lua;
    Lua.Initialize();
    FWowFrameManager Frames;
    FWowEventSystem Events;
    FWowLuaContext Context;
    const TStrongObjectPtr<UCanvasPanel> Canvas(NewObject<UCanvasPanel>());
    const TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    auto& Packets = Connection->PacketHandler;
    Context.ConnectionManager = Connection.Get();
    Context.EntityManager = &Packets.EntityManager;
    Context.EventSystem = &Events;
    Context.FrameManager = &Frames;
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    Events.SetLuaVM(&Lua);
    Events.SetFrameManager(&Frames);
    Frames.SetEventSystem(&Events);
    Frames.Initialize(Canvas.Get());

    TArray<uint8> Globals, Script, Layout;
    if (!TestTrue(TEXT("Load the stock strings and error frame"), Mpq.ReadFile(TEXT("Interface\\FrameXML\\GlobalStrings.lua"), Globals)
        && Mpq.ReadFile(TEXT("Interface\\FrameXML\\UIErrorsFrame.lua"), Script)
        && Mpq.ReadFile(TEXT("Interface\\FrameXML\\UIErrorsFrame.xml"), Layout)
        && Lua.ExecuteBuffer(Globals, TEXT("GlobalStrings.lua")) && Lua.ExecuteBuffer(Script, TEXT("UIErrorsFrame.lua"))))
        return false;
    for (const auto& Dir : FWowFrameXmlParser::ParseXml(Layout, TEXT("UIErrorsFrame.xml")))
        if (Dir.Type == FWowXmlDirective::EType::Frame) Frames.CreateFrame(Dir.FrameDef);

    if (!Lua.ExecuteString(TEXT(R"LUA(
        InventoryErrors, InventoryUnlocks, InventoryPrompts = {}, {}, {}
        -- This fixture loads the error frame only. Model UIParent's assignment of the popup token.
        function StaticPopup_FindVisible(which)
            if which == 'AUTOEQUIP_BIND' and not BlockInventoryPopup then return {data=InventoryPrompts[#InventoryPrompts]} end
        end
        local probe=CreateFrame('Frame')
        probe:RegisterEvent('UI_ERROR_MESSAGE')
        probe:RegisterEvent('ITEM_UNLOCKED')
        probe:RegisterEvent('AUTOEQUIP_BIND_CONFIRM')
        probe:SetScript('OnEvent',function(_,event,...)
            if event=='ITEM_UNLOCKED' then table.insert(InventoryUnlocks,{...})
            elseif event=='AUTOEQUIP_BIND_CONFIRM' then table.insert(InventoryPrompts,...)
            else table.insert(InventoryErrors,...) end
        end)
    )LUA"))) return false;

    Packets.EntityManager.LocalPlayerGuid = 1;
    auto& Player = Packets.EntityManager.PromoteToTyped(1, WowTypeMask::PLAYER);
    Player.SetField(PlayerField::PACK_SLOT_START, 12);
    Player.SetField(PlayerField::INV_SLOT_HEAD + 2 * 4, 13);
    Player.SetField(PlayerField::INV_SLOT_BAG_1, 14);
    auto& OwnedItem = Packets.EntityManager.PromoteToTyped(12, WowTypeMask::OBJECT | WowTypeMask::ITEM);
    OwnedItem.Entry = 2572;
    OwnedItem.SetField(ItemField::STACK_COUNT, 1);
    auto& Bag = Packets.EntityManager.PromoteToTyped(14, WowTypeMask::OBJECT | WowTypeMask::ITEM | WowTypeMask::CONTAINER);
    Bag.Entry = 22250;
    Packets.ItemTemplates.FindOrAdd(Bag.Entry).BagFamily = 32;
    Packets.OnInventoryFailure.AddLambda([&](const FWowInventoryFailure& Failure)
    {
        WowLuaApi::DispatchInventoryFailure(Lua.GetState(), Failure);
    });

    const auto Send = [&](uint8 Result, uint8 BagSlot = 0, TArray<uint8> Extra = {})
    {
        TArray<uint8> Body{Result, 12, 0, 0, 0, 0, 0, 0, 0, 13, 0, 0, 0, 0, 0, 0, 0, BagSlot};
        Body.Append(Extra);
        Packets.HandlePacket(WowOpcode::SMSG_INVENTORY_CHANGE_FAILURE, Body);
    };
    Send(FWowInventoryFailure::RequiredLevel, 0, {5, 0, 0, 0});
    TestTrue(TEXT("The stock ErrorFrame displays one level restriction and both items repaint at correct Lua slots"),
        Lua.ExecuteString(TEXT(R"LUA(
            assert(#InventoryErrors==1 and InventoryErrors[1]=='You must reach level 5 to use that item.')
            assert(UIErrorsFrame:GetNumMessages()==1 and UIErrorsFrame:GetMessageInfo(1)==InventoryErrors[1])
            assert(#InventoryUnlocks==2 and #InventoryUnlocks[1]==2 and InventoryUnlocks[1][1]==0 and InventoryUnlocks[1][2]==1)
            assert(#InventoryUnlocks[2]==1 and InventoryUnlocks[2][1]==5)
            assert(GetContainerItemID(0,1)==2572)
        )LUA")));

    Send(3);
    Send(FWowInventoryFailure::BagSubclass, 19);
    Send(FWowInventoryFailure::BagSubclass, 255);
    Send(FWowInventoryFailure::LimitCarried, 0, {2, 0, 0, 0});
    Send(FWowInventoryFailure::LimitEquipped, 0, {3, 0, 0, 0});
    Send(FWowInventoryFailure::LimitCarried, 0, {0, 0, 0, 0});
    Send(FWowInventoryFailure::Silent);
    TestTrue(TEXT("Ordinary, bag-specific and category-specific replies use stock localized strings"),
        Lua.ExecuteString(TEXT(R"LUA(
            assert(#InventoryErrors==7)
            assert(InventoryErrors[2]==ERR_WRONG_SLOT and InventoryErrors[3]=='Only Herbs can be placed in that.'
                and InventoryErrors[4]==ERR_WRONG_BAG_TYPE)
            assert(InventoryErrors[5]=="You can only carry 3 Jeweler's Gems")
            assert(InventoryErrors[6]=='You can only equip 1 |4item:items; in the Healthstone category')
            assert(InventoryErrors[7]==ERR_ITEM_MAX_COUNT)
        )LUA")));

    Send(FWowInventoryFailure::BindConfirm, 0, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0});
    Send(FWowInventoryFailure::BindConfirm, 0, {1, 0, 0, 0, 0, 0, 0, 0, 23, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0});
    TestTrue(TEXT("Only a coherent bind request presents a prompt and its cancellation preserves the source item"),
        Lua.ExecuteString(TEXT(R"LUA(
            assert(#InventoryPrompts==1 and #InventoryErrors==7 and CursorHasItem())
            CancelPendingEquip(InventoryPrompts[1]+1); assert(CursorHasItem())
            CancelPendingEquip(InventoryPrompts[1]); assert(not CursorHasItem() and GetContainerItemID(0,1)==2572)
        )LUA")));

    Lua.ExecuteString(TEXT("BlockInventoryPopup=true"));
    Send(FWowInventoryFailure::BindConfirm, 0, {1, 0, 0, 0, 0, 0, 0, 0, 23, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0});
    TestTrue(TEXT("An unavailable popup releases the cursor"), Lua.ExecuteString(TEXT("assert(#InventoryPrompts==2 and not CursorHasItem())")));
    TestTrue(TEXT("The dead-panel error uses the stock localized one-string event and UIErrorsFrame"),
        Lua.ExecuteString(TEXT(R"LUA(
            local events = {}
            local probe = CreateFrame('Frame')
            probe:RegisterEvent('UI_ERROR_MESSAGE')
            probe:SetScript('OnEvent',function(_,event,...) events[#events+1]={n=select('#',...),...} end)
            assert(select('#',NotWhileDeadError())==0)
            assert(#events==1 and events[1].n==1 and events[1][1]==ERR_PLAYER_DEAD)
            assert(UIErrorsFrame:GetMessageInfo(UIErrorsFrame:GetNumMessages())==ERR_PLAYER_DEAD)
        )LUA")));
    WowLuaApi::ClearContext(Lua.GetState());
    return true;
}
#endif
