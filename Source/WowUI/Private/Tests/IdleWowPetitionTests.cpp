#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
#include "../LuaApi/LuaApiRegistry.h"
#include "Components/CanvasPanel.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/ScopeExit.h"
#include "Mpq/MpqManager.h"
#include "UObject/StrongObjectPtr.h"
#include "WowAssetCache.h"
#include "WowConnectionManager.h"
#include "WowEventSystem.h"
#include "WowFrameManager.h"
#include "WowFrameXmlParser.h"
#include "WowLuaVM.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowPetitionFrameTest, "WowUnreal.Hud.PetitionFrames",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

namespace
{
struct FPetitionFixtureWire
{
    TArray<uint8> Bytes;
    template <typename T> void Add(T Value)
    {
        Bytes.Append(reinterpret_cast<const uint8*>(&Value), sizeof(Value));
    }
    void Text(const char* Value) { Bytes.Append(reinterpret_cast<const uint8*>(Value), FCStringAnsi::Strlen(Value) + 1); }
};

FPetitionFixtureWire PetitionOffers(uint64 Vendor, bool bArena)
{
    FPetitionFixtureWire Wire;
    Wire.Add(Vendor);
    Wire.Add(uint8(bArena ? 3 : 1));
    const uint32 Entry[] = {23560, 23561, 23562};
    const uint32 Size[] = {2, 3, 5};
    for (uint32 Index = 0; Index < (bArena ? 3u : 1u); ++Index)
    {
        Wire.Add(Index + 1);
        Wire.Add(bArena ? Entry[Index] : 5863u);
        Wire.Add(16161u);
        Wire.Add(bArena ? (800000u + Index * 400000u) : 1000u);
        Wire.Add(bArena ? Size[Index] : 0u);
        Wire.Add(bArena ? Size[Index] : 1u);
    }
    return Wire;
}

FPetitionFixtureWire PetitionSignatures(uint64 Charter, uint64 Owner, uint32 Id)
{
    FPetitionFixtureWire Wire;
    Wire.Add(Charter);
    Wire.Add(Owner);
    Wire.Add(Id);
    Wire.Add(uint8(0));
    return Wire;
}

FPetitionFixtureWire PetitionDetails(uint64 Owner, uint32 Id, const char* Name, uint32 TeamSize = 0)
{
    FPetitionFixtureWire Wire;
    Wire.Add(Id);
    Wire.Add(Owner);
    Wire.Text(Name);
    Wire.Text("");
    Wire.Add(TeamSize ? TeamSize - 1 : 1u);
    Wire.Add(TeamSize ? TeamSize - 1 : 1u);
    Wire.Add(TeamSize);
    for (int32 Index = 0; Index < 4; ++Index) Wire.Add(0u);
    Wire.Add(uint16(0));
    for (int32 Index = 0; Index < 3; ++Index) Wire.Add(0u);
    for (int32 Index = 0; Index < 10; ++Index) Wire.Add(uint8(0));
    Wire.Add(0u);
    Wire.Add(uint32(TeamSize != 0));
    return Wire;
}

FPetitionFixtureWire PetitionSignResult(uint64 Charter, uint64 Signer, uint32 Code)
{
    FPetitionFixtureWire Wire;
    Wire.Add(Charter);
    Wire.Add(Signer);
    Wire.Add(Code);
    return Wire;
}
}

bool FWowPetitionFrameTest::RunTest(const FString&)
{
    FString Path;
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Open the local 12340 UI data"),
        FParse::Value(FCommandLine::Get(), TEXT("wowdata="), Path) && Mpq.Initialize(Path))) return false;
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

    for (const TCHAR* Name : {TEXT("GlobalStrings.lua"), TEXT("MoneyFrame.lua"), TEXT("GuildRegistrarFrame.lua"),
        TEXT("ArenaRegistrarFrame.lua"), TEXT("PetitionFrame.lua")})
    {
        const FString File = FString(TEXT("Interface\\FrameXML\\")) + Name;
        TArray<uint8> Bytes;
        if (!TestTrue(Name, Mpq.ReadFile(File, Bytes) && Lua.ExecuteBuffer(Bytes, Name))) return false;
    }
    if (!Lua.ExecuteString(TEXT(R"LUA(
        function ShowUIPanel(frame) if frame then frame:Show() end end
        function HideUIPanel(frame) if frame then frame:Hide() end end
        function HideParentPanel(frame) HideUIPanel(frame:GetParent()) end
        function ChatEdit_FocusActiveWindow() end
        function SetPortraitTexture() end
        function RaiseFrameLevel() end
        function RaiseFrameLevelByTwo() end
        function PlaySound() end
        function StaticPopup_Show(which) QAPetitionDialog=which end
        function StaticPopup_Hide(which) if QAPetitionDialog==which then QAPetitionDialog=nil end end
        local errors=CreateFrame('Frame')
        errors:RegisterEvent('UI_ERROR_MESSAGE')
        errors:RegisterEvent('CHAT_MSG_SYSTEM')
        QASignCount=0
        errors:SetScript('OnEvent',function(_,event,message,...)
            if event=='UI_ERROR_MESSAGE' then QAPetitionError=message
            elseif message==string.format(ERR_PETITION_SIGNED_S,'Signerpeer') then
                -- CHAT_MSG_SYSTEM appends the zero Battle.net presence ID after the ordinary chat fields.
                assert(select('#',...)==12 and select(1,...)=='' and select(3,...)=='')
                assert(type(select(10,...))=='number' and select(12,...)==0)
                QASignCount=QASignCount+1
            end
        end)
    )LUA"))) return false;
    // Load the virtual controls inherited by the three stock dialogs, without opening other panels.
    const TSet<FString> Dependencies = {TEXT("UIPanelCloseButton"), TEXT("UIPanelButtonTemplate"),
        TEXT("GameMenuButtonTemplate"), TEXT("MoneyFrameTemplate"), TEXT("QuestTitleButtonTemplate")};
    TSet<FString> Loaded;
    for (const TCHAR* Name : {TEXT("UIPanelTemplates.xml"), TEXT("MoneyFrame.xml"), TEXT("QuestFrameTemplates.xml")})
    {
        const FString File = FString(TEXT("Interface\\FrameXML\\")) + Name;
        TArray<uint8> Bytes;
        if (!TestTrue(Name, Mpq.ReadFile(File, Bytes))) return false;
        for (const auto& Definition : FWowFrameXmlParser::ParseXml(Bytes, File))
        {
            if (Definition.Type == FWowXmlDirective::EType::Frame && Definition.FrameDef.bVirtual &&
                Dependencies.Contains(Definition.FrameDef.Name))
            {
                Frames.CreateFrame(Definition.FrameDef);
                Loaded.Add(Definition.FrameDef.Name);
            }
        }
    }
    if (!TestEqual(TEXT("Registrar and petition templates available"), Loaded.Num(), Dependencies.Num())) return false;
    for (const TCHAR* Name : {TEXT("GuildRegistrarFrame.xml"), TEXT("ArenaRegistrarFrame.xml"), TEXT("PetitionFrame.xml")})
    {
        const FString File = FString(TEXT("Interface\\FrameXML\\")) + Name;
        TArray<uint8> Bytes;
        if (!TestTrue(Name, Mpq.ReadFile(File, Bytes))) return false;
        for (const auto& Definition : FWowFrameXmlParser::ParseXml(Bytes, File))
            if (Definition.Type == FWowXmlDirective::EType::Frame) Frames.CreateFrame(Definition.FrameDef);
    }

    constexpr uint64 Local = 1, Peer = 2, GuildRegistrar = 10, ArenaRegistrar = 11;
    constexpr uint64 GuildItem = 0x4000000000000011ull, ArenaItem = 0x4000000000000012ull, Offer = 0x4000000000000013ull;
    Entities.LocalPlayerGuid = Local;
    auto& Player = Entities.PromoteToTyped(Local, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    auto& Partner = Entities.PromoteToTyped(Peer, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    for (auto* Member : {&Player, &Partner})
    {
        Member->SetField(UnitField::LEVEL, 80);
        Member->SetField(UnitField::FACTIONTEMPLATE, 1);
        Member->SetField(UnitField::HEALTH, 100);
    }
    Player.SetField(PlayerField::COINAGE, 2000000);
    Handler.PlayerNameCache.Emplace(Local, TEXT("Signerowner"));
    Handler.PlayerNameCache.Emplace(Peer, TEXT("Signerpeer"));
    for (const uint64 Vendor : {GuildRegistrar, ArenaRegistrar})
    {
        auto& Npc = Entities.PromoteToTyped(Vendor, WowTypeMask::OBJECT | WowTypeMask::UNIT);
        Npc.Entry = Vendor + 20;
        Npc.SetField(UnitField::NPC_FLAGS, 0x40000 | (Vendor == GuildRegistrar ? 0x80000 : 0));
        Handler.CreatureNameCache.Emplace(Npc.Entry, Vendor == GuildRegistrar ? TEXT("Guild Registrar") : TEXT("Arena Registrar"));
    }
    struct FTraffic { uint32 Op; TArray<uint8> Data; };
    TArray<FTraffic> Sent;
    Handler.OnSendPacket.BindLambda([&](uint32 Op, const TArray<uint8>& Data) { Sent.Add({Op, Data}); });
    const auto Attach = [&](uint64 Guid, uint32 Entry, uint32 Id, int32 Slot)
    {
        auto& Item = Entities.PromoteToTyped(Guid, WowTypeMask::OBJECT | WowTypeMask::ITEM);
        Item.Entry = Entry;
        Item.SetField(ItemField::OWNER, Local);
        Item.SetField(ItemField::STACK_COUNT, 1);
        Item.SetField(ItemField::ENCHANTMENT_1_1, Id);
        Player.SetField(PlayerField::PACK_SLOT_START + Slot * 2, uint32(Guid));
        Player.SetField(PlayerField::PACK_SLOT_START + Slot * 2 + 1, uint32(Guid >> 32));
    };
    const auto Update = [&] { WowLuaApi::UpdatePetitionState(Lua.GetState()); };
    const auto Receive = [&](uint32 Op, const FPetitionFixtureWire& Packet)
    {
        Handler.HandlePacket(Op, Packet.Bytes);
        Update();
    };
    const auto Click = [&](const TCHAR* Name)
    {
        return TestTrue(Name, Events.RunFrameScript(Frames.FindFrame(Name), TEXT("OnClick")));
    };
    const auto Check = [&](const TCHAR* Label, const TCHAR* Code) { return TestTrue(Label, Lua.ExecuteString(Code)); };
    const auto Traffic = [&](uint32 Opcode, int32 Count, int32 Size = INDEX_NONE)
    {
        const int32 Matches = Sent.FilterByPredicate([&](const FTraffic& Row)
        {
            return Row.Op == Opcode && (Size == INDEX_NONE || Row.Data.Num() == Size);
        }).Num();
        return TestEqual(*FString::Printf(TEXT("Outgoing opcode %04X"), Opcode), Matches, Count);
    };

    TestTrue(TEXT("Begin at the guild registrar"), Handler.RequestPetitionRegistrar(GuildRegistrar));
    auto GuildOffers = PetitionOffers(GuildRegistrar, false);
    auto CutOffer = GuildOffers;
    CutOffer.Bytes.Pop();
    Receive(0x01BC, CutOffer);
    Check(TEXT("Truncated vendor data cannot make a window visible"), TEXT("assert(not GuildRegistrarFrame:IsShown())"));
    Receive(0x01BC, GuildOffers);
    Check(TEXT("The stock guild greeting opens with cost and NPC from the packet"), TEXT(
        "assert(GuildRegistrarFrame:IsShown() and not ArenaRegistrarFrame:IsShown() and "
        "UnitName('npc')=='Guild Registrar' and GetGuildCharterCost()==1000)"));
    Click(TEXT("GuildRegistrarButton1"));
    Check(TEXT("The guild service displays the wire cost"), TEXT(
        "assert(GuildRegistrarPurchaseFrame:IsShown() and GuildRegistrarMoneyFrame.staticMoney==1000); "
        "GuildRegistrarFrameEditBox:SetText('Gold Charter')"));
    Click(TEXT("GuildRegistrarFramePurchaseButton"));
    Traffic(0x01BD, 1);
    Update();
    Check(TEXT("The stock guild purchase closes that vendor"), TEXT("assert(not GuildRegistrarFrame:IsShown())"));

    Attach(GuildItem, 5863, 117, 0);
    Check(TEXT("Right-clicking a real charter enters the petition packet path with a cold template"),
        TEXT("UseContainerItem(0,1)"));
    Traffic(0x01BE, 1, 8);
    Receive(0x01BF, PetitionSignatures(GuildItem, Local, 117));
    Check(TEXT("Signatures without details cannot open the stock petition"), TEXT("assert(not PetitionFrame:IsShown())"));
    Receive(0x01C7, PetitionDetails(Local, 118, "Wrong charter"));
    Check(TEXT("An unrelated petition ID cannot replace the pending view"), TEXT("assert(not PetitionFrame:IsShown())"));
    Receive(0x01C7, PetitionDetails(Local, 117, "Gold Charter"));
    Check(TEXT("A complete guild charter exposes owner, minimum and stock request button"), TEXT(
        "local kind,title,_,cap,owner,origin,min=GetPetitionInfo(); "
        "assert(PetitionFrame:IsShown() and kind=='guild' and title=='Gold Charter' and owner=='Signerowner' "
        "and origin==1 and min==1 and cap==1 and GetNumPetitionNames()==0 and not GetPetitionNameInfo(0) "
        "and PetitionFrameRequestButton:IsShown() and not PetitionFrameSignButton:IsShown())"));
    Connection->SendSetSelection(Peer);
    Click(TEXT("PetitionFrameRequestButton"));
    Traffic(0x01C3, 1, 20);
    Click(TEXT("PetitionFrameRenameButton"));
    Check(TEXT("The stock owner menu opens the appropriate rename dialog"), TEXT(
        "assert(QAPetitionDialog=='RENAME_GUILD'); RenamePetition('Silver Charter')"));
    Traffic(0x02C1, 1);
    FPetitionFixtureWire Rename;
    Rename.Add(GuildItem);
    Rename.Text("Silver Charter");
    Receive(0x02C1, Rename);
    Receive(0x01C1, PetitionSignResult(GuildItem, Peer, 0));
    Receive(0x01C1, PetitionSignResult(GuildItem, Peer, 0));
    Check(TEXT("Rename and repeated signature preserve unique stock rows"), TEXT(
        "local _,title=GetPetitionInfo(); assert(title=='Silver Charter' and PetitionFrameCharterName:GetText()==title "
        "and QASignCount==1 and GetNumPetitionNames()==1 and GetPetitionNameInfo(1)=='Signerpeer' and not GetPetitionNameInfo(2))"));
    Click(TEXT("PetitionFrameCancelButton"));
    Update();
    Check(TEXT("Closing the owner charter also discards its rename dialog"), TEXT(
        "assert(not PetitionFrame:IsShown() and not QAPetitionDialog and select('#',GetPetitionInfo())==7)"));
    Traffic(0x01C2, 0);
    Receive(0x01C7, PetitionDetails(Local, 117, "Late charter"));
    Check(TEXT("An old response cannot reopen the closed charter"), TEXT("assert(not PetitionFrame:IsShown())"));

    Receive(0x01BF, PetitionSignatures(Offer, Peer, 133));
    Receive(0x01C7, PetitionDetails(Peer, 133, "Peer Charter"));
    Check(TEXT("The stock signature button belongs to an incoming offer"), TEXT(
        "assert(PetitionFrame:IsShown() and PetitionFrameSignButton:IsShown() and not PetitionFrameRenameButton:IsShown() "
        "and not PetitionFrameRequestButton:IsShown() and CanSignPetition()==1)"));
    Click(TEXT("PetitionFrameSignButton"));
    Traffic(0x01C0, 1, 9);
    Receive(0x01C1, PetitionSignResult(Offer, Local, 1));
    Check(TEXT("A repeated account signature leaves the unsigned offer window and reports the server result"), TEXT(
        "assert(PetitionFrame:IsShown() and GetNumPetitionNames()==0 and QAPetitionError==ERR_PETITION_ALREADY_SIGNED)"));
    Click(TEXT("PetitionFrameSignButton"));
    Receive(0x01C1, PetitionSignResult(Offer, Local, 0));
    Check(TEXT("A successful signature closes the stock window"), TEXT("assert(not PetitionFrame:IsShown())"));
    Traffic(0x01C2, 0);

    Handler.RequestPetitionRegistrar(GuildRegistrar);
    Receive(0x01BC, GuildOffers);
    Click(TEXT("GuildRegistrarButton2"));
    Traffic(0x01C4, 1, 8);
    FPetitionFixtureWire TurnInFailure;
    TurnInFailure.Add(4u);
    Receive(0x01C5, TurnInFailure);
    Check(TEXT("Registration failure leaves the guild registrar open and shows the stock error"), TEXT(
        "assert(GuildRegistrarFrame:IsShown() and QAPetitionError==ERR_PETITION_NOT_ENOUGH_SIGNATURES)"));
    Click(TEXT("GuildRegistrarButton2"));
    FPetitionFixtureWire TurnInSuccess;
    TurnInSuccess.Add(0u);
    Receive(0x01C5, TurnInSuccess);
    Check(TEXT("Successful registration closes the guild registrar"), TEXT("assert(not GuildRegistrarFrame:IsShown())"));

    Handler.RequestPetitionRegistrar(ArenaRegistrar);
    const auto ArenaOffers = PetitionOffers(ArenaRegistrar, true);
    Receive(0x01BC, ArenaOffers);
    Click(TEXT("ArenaRegistrarButton2"));
    Check(TEXT("Cold arena charter requests the price before showing the purchase panel"), TEXT(
        "assert(ArenaRegistrarFrame:IsShown() and not ArenaRegistrarPurchaseFrame:IsShown() "
        "and ArenaRegistrarPurchaseFrame.waitingForPetitionInfo)"));
    Handler.ItemTemplates.FindOrAdd(23560).Name = TEXT("Doubles Charter");
    Update();
    Check(TEXT("An unrelated item template cannot consume the pending 3v3 price"), TEXT(
        "assert(not ArenaRegistrarPurchaseFrame:IsShown() and ArenaRegistrarPurchaseFrame.waitingForPetitionInfo)"));
    Handler.ItemTemplates.FindOrAdd(23561).Name = TEXT("Triples Charter");
    Update();
    Check(TEXT("3v3 price opens the stock purchase panel only after its template arrives"), TEXT(
        "assert(ArenaRegistrarPurchaseFrame:IsShown() and ArenaRegistrarMoneyFrame.staticMoney==1200000); "
        "ArenaRegistrarFrameEditBox:SetText('Golden Triples')"));
    Click(TEXT("ArenaRegistrarFramePurchaseButton"));
    Traffic(0x01BD, 2);
    Update();
    FPetitionFixtureWire DuplicateArena;
    DuplicateArena.Add(0u);
    DuplicateArena.Text("Golden Triples");
    DuplicateArena.Text("");
    DuplicateArena.Add(7u);
    Handler.HandlePacket(0x0349, DuplicateArena.Bytes);
    WowLuaApi::UpdatePvpState(Lua.GetState());
    Check(TEXT("A duplicate arena team error names the team supplied by the server"), TEXT(
        "assert(QAPetitionError and QAPetitionError:find('Golden Triples',1,true))"));

    Attach(ArenaItem, 23560, 127, 1);
    Handler.RequestPetitionRegistrar(ArenaRegistrar);
    Receive(0x01BC, ArenaOffers);
    Check(TEXT("An owned arena charter exposes the stock registration services"), TEXT(
        "assert(ArenaRegistrarFrame:IsShown() and HasFilledPetition()==1 and ArenaRegistrarButton4:IsShown())"));
    Click(TEXT("ArenaRegistrarButton4"));
    Check(TEXT("Stock banner design has the selected 2v2 size and distinct colors"), TEXT(
        "assert(PVPBannerFrame:IsShown() and PVPBannerFrame.teamSize==2); "
        "PVPBannerFrameStandardBanner:SetVertexColor(.5,0,1); "
        "PVPBannerFrameStandardEmblem.id=7; PVPBannerFrameStandardEmblem:SetVertexColor(1,.5,0); "
        "PVPBannerFrameStandardBorder.id=2; PVPBannerFrameStandardBorder:SetVertexColor(0,1,.5)"));
    Click(TEXT("PVPBannerFrameAcceptButton"));
    Traffic(0x01C4, 1, 28);
    const auto* ArenaTurnIn = Sent.FindByPredicate([](const FTraffic& Row) { return Row.Op == 0x01C4 && Row.Data.Num() == 28; });
    FPetitionFixtureWire ExpectedBanner;
    ExpectedBanner.Add(ArenaItem);
    for (const uint32 Value : {0xff8000ffu, 7u, 0xffff8000u, 2u, 0xff00ff80u}) ExpectedBanner.Add(Value);
    TestTrue(TEXT("Stock banner submits the actual bag GUID and 12340 packed colors"), ArenaTurnIn && ArenaTurnIn->Data == ExpectedBanner.Bytes);
    return true;
}
#endif
