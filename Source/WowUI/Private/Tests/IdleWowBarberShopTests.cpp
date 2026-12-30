#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
#include "../LuaApi/LuaApiRegistry.h"
#include "Components/CanvasPanel.h"
#include "Formats/Dbc/DbcStore.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/ScopeExit.h"
#include "Mpq/MpqManager.h"
#include "UObject/StrongObjectPtr.h"
#include "WowAddonLoader.h"
#include "WowAssetCache.h"
#include "WowConnectionManager.h"
#include "WowEventSystem.h"
#include "WowFrameManager.h"
#include "WowFrameXmlParser.h"
#include "WowLuaVM.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowBarberShopFrameTest, "WowUnreal.Hud.BarberShopFrames",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowBarberShopFrameTest::RunTest(const FString&)
{
    FString Path;
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Open the local 12340 UI data"),
        FParse::Value(FCommandLine::Get(), TEXT("wowdata="), Path) && Mpq.Initialize(Path))) return false;
    auto& Dbc = FDbcStore::Get();
    if (!Dbc.IsLoaded()) Dbc.LoadAll(Mpq);
    if (!Dbc.IsDeferredLoaded()) Dbc.LoadDeferred(Mpq);

    FWowLuaVM Lua;
    if (!Lua.Initialize()) return false;
    FWowAssetCache Cache;
    FWowFrameManager Frames;
    FWowEventSystem Events;
    FWowLuaContext Context;
    const TStrongObjectPtr<UCanvasPanel> Canvas(NewObject<UCanvasPanel>());
    const TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    auto& Handler = Connection->PacketHandler;
    auto& Entities = Handler.EntityManager;
    Context.ConnectionManager = Connection.Get();
    Context.EntityManager = &Entities;
    Context.EventSystem = &Events;
    Context.FrameManager = &Frames;
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT { WowLuaApi::ClearContext(Lua.GetState()); Lua.Shutdown(); };
    Events.SetLuaVM(&Lua);
    Events.SetFrameManager(&Frames);
    Frames.SetEventSystem(&Events);
    Frames.SetMpqManager(&Mpq);
    Frames.SetAssetCache(&Cache);
    Frames.Initialize(Canvas.Get());
    Events.CreateFrameObject(Frames.FindFrame(TEXT("UIParent")), TEXT("UIParent"));
    WowLuaApi::SetAddonLoaderContext(&Mpq, Lua);

    for (const TCHAR* Name : {TEXT("GlobalStrings.lua"), TEXT("Constants.lua"), TEXT("UIParent.lua"), TEXT("MoneyFrame.lua")})
    {
        const FString File = FString(TEXT("Interface\\FrameXML\\")) + Name;
        TArray<uint8> Bytes;
        if (!TestTrue(Name, Mpq.ReadFile(File, Bytes) && Lua.ExecuteBuffer(Bytes, Name))) return false;
    }

    const TSet<FString> Templates{TEXT("UIPanelButtonTemplate"), TEXT("SmallMoneyFrameTemplate")};
    TSet<FString> LoadedTemplates;
    for (const TCHAR* Name : {TEXT("UIPanelTemplates.xml"), TEXT("MoneyFrame.xml")})
    {
        const FString File = FString(TEXT("Interface\\FrameXML\\")) + Name;
        TArray<uint8> Bytes;
        if (!TestTrue(Name, Mpq.ReadFile(File, Bytes))) return false;
        for (const auto& Definition : FWowFrameXmlParser::ParseXml(Bytes, File))
        {
            if (Definition.Type == FWowXmlDirective::EType::Texture)
                Frames.LoadTextureDefinition(Definition.TextureDef, Definition.TextureParent);
            if (Definition.Type == FWowXmlDirective::EType::Frame && Definition.FrameDef.bVirtual &&
                Templates.Contains(Definition.FrameDef.Name))
            {
                Frames.CreateFrame(Definition.FrameDef);
                LoadedTemplates.Add(Definition.FrameDef.Name);
            }
        }
    }
    if (!TestEqual(TEXT("Stock Barber Shop control templates"), LoadedTemplates.Num(), Templates.Num())) return false;

    constexpr uint64 Local = 1;
    Entities.LocalPlayerGuid = Local;
    auto& Player = Entities.PromoteToTyped(Local, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    Player.SetField(UnitField::BYTES_0, 1u | (1u << 8));
    Player.SetField(UnitField::BYTES_1, WowStandState::SIT_LOW);
    Player.SetField(UnitField::LEVEL, 80);
    Player.SetField(UnitField::HEALTH, 100);
    Player.SetField(PlayerField::COINAGE, 0);

    if (!TestTrue(TEXT("The nine APIs are callable while the stock addon is still unloaded"), Lua.ExecuteString(TEXT(R"LUA(
        for _, name in ipairs({'CanAlterSkin','GetBarberShopStyleInfo','GetBarberShopTotalCost','CancelBarberShop',
            'ApplyBarberShopStyle','BarberShopReset','SetNextBarberShopStyle','GetHairCustomization','GetFacialHairCustomization'}) do
            assert(type(_G[name])=='function', name)
        end
        assert(not BarberShopFrame and select('#',GetBarberShopStyleInfo(1))==0 and GetBarberShopTotalCost()==0)
        CONTAINER_OFFSET_X = 0
        function CloseAllBags() end
        WatchFrame = CreateFrame('Frame','WatchFrame',UIParent)
        UIErrorsFrame = CreateFrame('Frame','UIErrorsFrame',UIParent)
        UIParent:RegisterEvent('BARBER_SHOP_OPEN')
        UIParent:RegisterEvent('BARBER_SHOP_CLOSE')
        UIParent:SetScript('OnEvent', UIParent_OnEvent)
        QABarberEvents, QABarberErrors, QABarberSounds = {}, {}, {}
        local observer = CreateFrame('Frame')
        for _, event in ipairs({'BARBER_SHOP_OPEN','BARBER_SHOP_CLOSE','BARBER_SHOP_SUCCESS',
            'BARBER_SHOP_APPEARANCE_APPLIED','UNIT_PORTRAIT_UPDATE','UNIT_MODEL_CHANGED','UI_ERROR_MESSAGE'}) do
            observer:RegisterEvent(event)
        end
        observer:SetScript('OnEvent',function(_,event,arg)
            if event=='UI_ERROR_MESSAGE' then table.insert(QABarberErrors,arg)
            else table.insert(QABarberEvents,event) end
        end)
        local play = PlaySound
        function PlaySound(name) table.insert(QABarberSounds,name); return play(name) end
    )LUA")))) return false;

    const auto UpdateUi = [&] { WowLuaApi::UpdateBarberShopUi(Lua.GetState()); };
    if (!TestTrue(TEXT("Initialize paid Human Barber Shop styles from DBC"),
        Handler.Barber.Selection.Initialize(1, 0, 1, 80, {}))) return false;
    Handler.Barber.PlayerGuid = Local;
    Handler.Barber.Open = true;
    Handler.Barber.Events.Add(EWowBarberEvent::Open);
    UpdateUi();
    if (!TestTrue(TEXT("UIParent loads stock XML and opens the three-slot Barber Shop"), Lua.ExecuteString(TEXT(R"LUA(
        assert(IsAddOnLoaded('Blizzard_BarberShopUI') and BarberShopFrame:IsShown() and BarberShopBannerFrame:IsShown())
        assert(not WatchFrame:IsShown() and not BarberShopFrameSelector4:IsShown() and not CanAlterSkin())
        assert(QABarberEvents[1]=='BARBER_SHOP_OPEN' and #QABarberEvents==1)
        assert(BarberShopFrameOkayButton:IsEnabled()==0 and BarberShopFrameResetButton:IsEnabled()==0)
        local name, description, cost, current = GetBarberShopStyleInfo(2)
        assert(select('#',GetBarberShopStyleInfo(2))==4 and name==nil and description==nil and cost>0 and current==1)
        assert(select('#',GetBarberShopStyleInfo(0))==0 and select('#',GetBarberShopStyleInfo(4))==0)
        assert(select('#',GetBarberShopStyleInfo(5))==0 and not pcall(GetBarberShopStyleInfo, {}))
    )LUA")))) return false;

    if (!TestTrue(TEXT("Stock previous and next select opposite directions and Reset restores the paid preview"), Lua.ExecuteString(TEXT(R"LUA(
        local original = GetBarberShopStyleInfo(1)
        BarberShopFrameSelector1Prev:Click()
        assert(not select(4,GetBarberShopStyleInfo(1)) and GetBarberShopStyleInfo(1)~=original)
        BarberShopFrameSelector1Next:Click()
        assert(select(4,GetBarberShopStyleInfo(1))==1 and GetBarberShopStyleInfo(1)==original)
        BarberShopFrameSelector1Next:Click()
        assert(GetBarberShopTotalCost()>0 and BarberShopFrameMoneyFrame.staticMoney==GetBarberShopTotalCost())
        assert(BarberShopFrameOkayButton:IsEnabled()==1 and BarberShopFrameResetButton:IsEnabled()==1)
        BarberShopFrameResetButton:Click()
        assert(BarberShopFrame:IsShown() and GetBarberShopTotalCost()==0 and GetBarberShopStyleInfo(1)==original)
        assert(BarberShopFrameOkayButton:IsEnabled()==0 and BarberShopFrameResetButton:IsEnabled()==0)
    )LUA")))) return false;

    TArray<uint32> SentOpcodes;
    Handler.OnSendPacket.BindLambda([&](uint32 Op, const TArray<uint8>&) { SentOpcodes.Add(Op); });
    if (!TestTrue(TEXT("Real Okay button attempts a paid change"), Lua.ExecuteString(TEXT(R"LUA(
        BarberShopFrameSelector1Next:Click()
        BarberShopFrameOkayButton:Click()
    )LUA")))) return false;
    UpdateUi();
    if (!TestTrue(TEXT("Insufficient funds report localized text while keeping the preview"),
        !SentOpcodes.Contains(0x0426) && Lua.ExecuteString(TEXT(R"LUA(
            assert(#QABarberErrors==1 and QABarberErrors[1]==ERR_NOT_ENOUGH_MONEY)
            assert(BarberShopFrame:IsShown() and not select(4,GetBarberShopStyleInfo(1)))
        )LUA")))) return false;
    if (!TestTrue(TEXT("Real Cancel button closes the session"), Lua.ExecuteString(TEXT("BarberShopFrameCancelButton:Click()")))) return false;
    UpdateUi();
    if (!TestTrue(TEXT("Cancel restores the world UI and does not report success"), Lua.ExecuteString(TEXT(R"LUA(
        assert(not BarberShopFrame:IsShown() and not BarberShopBannerFrame:IsShown() and WatchFrame:IsShown())
        assert(table.concat(QABarberEvents,',')=='BARBER_SHOP_OPEN,BARBER_SHOP_CLOSE')
    )LUA")))) return false;

    Handler.Barber.PlayerGuid = Local;
    Handler.Barber.Open = true;
    Handler.Barber.Events.Add(EWowBarberEvent::Open);
    UpdateUi();
    Handler.Barber.Open = false;
    Handler.Barber.Events.Append({EWowBarberEvent::Success, EWowBarberEvent::Close, EWowBarberEvent::Applied});
    UpdateUi();
    UpdateUi();
    if (!TestTrue(TEXT("One UI tick delivers success, close and applied in order even when selection is already closed"), Lua.ExecuteString(TEXT(R"LUA(
        assert(not BarberShopFrame:IsShown() and not BarberShopBannerFrame:IsShown() and GetBarberShopTotalCost()==0)
        assert(table.concat(QABarberEvents,',',3)=='BARBER_SHOP_OPEN,BARBER_SHOP_SUCCESS,BARBER_SHOP_CLOSE,BARBER_SHOP_APPEARANCE_APPLIED,UNIT_PORTRAIT_UPDATE,UNIT_MODEL_CHANGED')
        local count = 0
        for _, sound in ipairs(QABarberSounds) do if sound=='Barbershop_Haircut' then count=count+1 end end
        assert(count==1)
    )LUA")))) return false;

    Handler.Barber.Events.Add(EWowBarberEvent::NotSeated);
    UpdateUi();
    if (!TestTrue(TEXT("A server seating rejection is localized"),
        Lua.ExecuteString(TEXT("assert(#QABarberErrors==2 and QABarberErrors[2]==ERR_NOT_BARBER_SITTING)")))) return false;

    Player.SetField(UnitField::BYTES_0, 6u | (1u << 8));
    if (!TestTrue(TEXT("Initialize the 12340 Tauren skin choices"),
        Handler.Barber.Selection.Initialize(6, 0, 1, 80, {}))) return false;
    Handler.Barber.Open = true;
    Handler.Barber.Events.Add(EWowBarberEvent::Open);
    UpdateUi();
    return TestTrue(TEXT("A loaded addon expands to four slots and the real skin button updates the price"),
        Lua.ExecuteString(TEXT(R"LUA(
            assert(CanAlterSkin() and BarberShopFrameSelector4:IsShown() and select(4,GetBarberShopStyleInfo(4))==1)
            local _, anchor = BarberShopFrameMoneyFrame:GetPoint(1)
            assert(anchor==BarberShopFrameSelector4)
            BarberShopFrameSelector4Next:Click()
            local _, _, skinCost, current = GetBarberShopStyleInfo(4)
            assert(skinCost==55586 and current==nil and GetBarberShopTotalCost()==83379)
            assert(BarberShopFrameMoneyFrame.staticMoney==83379)
        )LUA"))) && TestEqual(TEXT("The stock skin button selects the next DBC style"),
            Handler.Barber.Selection.StyleId(4), 1121u);
}
#endif
