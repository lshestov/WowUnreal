#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
#include "../LuaApi/LuaApiRegistry.h"
#include "Components/CanvasPanel.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/ScopeExit.h"
#include "Mpq/MpqManager.h"
#include "UObject/StrongObjectPtr.h"
#include "WowConnectionManager.h"
#include "WowEventSystem.h"
#include "WowFrameManager.h"
#include "WowLuaVM.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowGuildFriendMenu, "WowUnreal.Hud.GuildFriendMenu",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowGuildFriendMenu::RunTest(const FString&)
{
    FString DataPath;
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Open the original friend menu scripts"),
        FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath) && Mpq.Initialize(DataPath))) return false;
    const auto ReadScript = [&Mpq](const TCHAR* Path)
    {
        TArray<uint8> Bytes;
        if (!Mpq.ReadFile(Path, Bytes)) return FString();
        Bytes.Add(0);
        return FString(UTF8_TO_TCHAR(reinterpret_cast<const char*>(Bytes.GetData())));
    };

    FWowLuaVM Lua;
    if (!TestTrue(TEXT("Initialize a gameplay Lua VM"), Lua.Initialize())) return false;
    FWowLuaContext Context;
    FWowEventSystem Events;
    FWowFrameManager Frames;
    TStrongObjectPtr<UCanvasPanel> Canvas(NewObject<UCanvasPanel>());
    TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    auto& Handler = Connection->PacketHandler;
    Context.ConnectionManager = Connection.Get();
    Context.EntityManager = &Handler.EntityManager;
    Context.EventSystem = &Events;
    Context.FrameManager = &Frames;
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT { WowLuaApi::ClearContext(Lua.GetState()); Lua.Shutdown(); };
    Events.SetLuaVM(&Lua);
    Events.SetFrameManager(&Frames);
    Frames.SetEventSystem(&Events);
    Frames.Initialize(Canvas.Get());
    Events.CreateFrameObject(Frames.FindFrame(TEXT("UIParent")), TEXT("UIParent"));

    constexpr uint32 Guild = 73;
    constexpr uint64 Leader = 1, VisibleMember = 2, CachedMember = 3, Outsider = 4;
    auto& Entities = Handler.EntityManager;
    Entities.LocalPlayerGuid = Leader;
    auto& Player = Entities.PromoteToTyped(Leader, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    Player.SetField(PlayerField::GUILD_ID, Guild);
    Player.SetField(PlayerField::GUILD_RANK, 0);
    auto& Nearby = Entities.PromoteToTyped(VisibleMember, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    Nearby.SetField(PlayerField::GUILD_ID, Guild);
    auto& Other = Entities.PromoteToTyped(Outsider, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    Other.SetField(PlayerField::GUILD_ID, Guild + 1);
    Handler.PlayerNameCache.Add(Leader, TEXT("Captain"));
    Handler.PlayerNameCache.Add(VisibleMember, TEXT("Bramble"));
    Handler.PlayerNameCache.Add(Outsider, TEXT("Foreign"));
    Connection->SendSetSelection(VisibleMember);
    WowLuaApi::UpdateGuildState(Lua.GetState());

    // Measure against server coordinates. At each boundary the original uses a strict comparison.
    const auto CheckRange = [&](const FVector& Position, const TCHAR* Code)
    {
        Nearby.Movement.Position = Position;
        TestTrue(Code, Lua.ExecuteString(Code));
    };
    CheckRange(FVector(0, 0, 9.99), TEXT("assert(CheckInteractDistance('target',3)==1 and CheckInteractDistance('Bramble',2)==1)"));
    CheckRange(FVector(6, 8, 0), TEXT("assert(CheckInteractDistance('target',3)==nil and CheckInteractDistance('target',2)==1)"));
    CheckRange(FVector(11.1, 0, 0), TEXT("assert(CheckInteractDistance('target',2)==1)"));
    CheckRange(FVector(11.2, 0, 0), TEXT("assert(CheckInteractDistance('target',2)==nil and CheckInteractDistance('target',4)==1)"));
    CheckRange(FVector(0, 0, 29.99), TEXT("assert(CheckInteractDistance('target',1)==1 and CheckInteractDistance('target',4)==1)"));
    CheckRange(FVector(0, 0, 30), TEXT("assert(CheckInteractDistance('target',1)==nil and CheckInteractDistance('target',4)==nil)"));
    CheckRange(FVector(4, 0, 0), TEXT("assert(not CheckInteractDistance('target',0) and not CheckInteractDistance('target',5) and not CheckInteractDistance('absent',1) and not pcall(CheckInteractDistance,'target'))"));
    TestTrue(TEXT("A missing name cache does not invent a foreign realm"),
        Lua.ExecuteString(TEXT("assert(UnitIsSameServer('player','target')==1 and not pcall(UnitIsSameServer,'player'))")));
    Handler.PlayerIdentities.FindOrAdd(VisibleMember).Realm = TEXT("Other");
    TestTrue(TEXT("One remote name retains its realm"), Lua.ExecuteString(TEXT("assert(UnitIsSameServer('player','target')==nil and UnitIsSameServer('target','Bramble')==1)")));
    Handler.PlayerIdentities.FindOrAdd(Leader).Realm = TEXT("Home");
    TestTrue(TEXT("Different realms stay distinct"), Lua.ExecuteString(TEXT("assert(UnitIsSameServer('player','target')==nil)")));
    Handler.PlayerIdentities.FindOrAdd(VisibleMember).Realm = TEXT("Home");
    TestTrue(TEXT("Matching realms share the local menu"), Lua.ExecuteString(TEXT("assert(UnitIsSameServer('player','target')==1)")));
    Handler.PlayerIdentities.Reset();
    Handler.PlayerNameCache.Add(CachedMember, TEXT("Silverwood"));
    TestTrue(TEXT("A cached name selects the GUID without advertising missing target fields"),
        Lua.ExecuteString(TEXT("TargetUnit('Silverwood'); assert(UnitGUID('target') and not UnitExists('target'))")) &&
        uint64(Connection->GetTargetGuid()) == CachedMember);
    Connection->SendSetSelection(VisibleMember);

    const auto Append = [](TArray<uint8>& Data, auto Value)
    {
        Data.Append(reinterpret_cast<const uint8*>(&Value), sizeof(Value));
    };
    const auto DeliverRoster = [&](bool bIncludeVisible, bool bIncludeCached)
    {
        TArray<uint8> Data;
        Append(Data, 1u + uint32(bIncludeVisible) + uint32(bIncludeCached));
        Data.AddZeroed(2); // Empty guild message and information strings.
        Append(Data, 1u);
        Data.AddZeroed(56); // One rank and six guild bank permission pairs.
        const auto Member = [&](uint64 Guid, const TCHAR* Name, uint8 Online)
        {
            Append(Data, Guid);
            Append(Data, Online);
            const FTCHARToUTF8 Text(Name);
            Data.Append(reinterpret_cast<const uint8*>(Text.Get()), Text.Length() + 1);
            Append(Data, 0u); // Rank.
            Data.Append({80, 1, 0}); // Level, class and gender.
            Append(Data, 12u); // Zone.
            if (!Online) Append(Data, 2.f); // Days offline.
            Data.AddZeroed(2); // Empty notes.
        };
        Member(Leader, TEXT("Captain"), 1);
        if (bIncludeVisible) Member(VisibleMember, TEXT("Bramble"), 1);
        if (bIncludeCached) Member(CachedMember, TEXT("Silverwood"), 0);
        Handler.HandlePacket(WowOpcode::SMSG_GUILD_ROSTER, Data);
    };
    DeliverRoster(true, true);

    const FString UnitPopup = ReadScript(TEXT("Interface\\FrameXML\\UnitPopup.lua"));
    const FString Friends = ReadScript(TEXT("Interface\\FrameXML\\FriendsFrame.lua"));
    const int32 Init = Friends.Find(TEXT("function FriendsFrameDropDown_Initialize("));
    const int32 Next = Friends.Find(TEXT("function FriendsFrameOfflineDropDown_Initialize("));
    if (!TestTrue(TEXT("Run the original UnitPopup and Friends dropdown initializer"),
        Init != INDEX_NONE && Next > Init && !UnitPopup.IsEmpty() &&
        Lua.ExecuteString(TEXT(R"LUA(
            ITEM_QUALITY_COLORS = {}
            for i=0,7 do ITEM_QUALITY_COLORS[i]={r=1,g=1,b=1,hex='ffffffff'} end
            OPT_OUT_LOOT_TITLE='%s'; YES='Yes'; NO='No'
            GuildFrame=CreateFrame('Frame','GuildFrame',UIParent)
            FriendsDropDown=CreateFrame('Frame','FriendsDropDown',UIParent)
            UIDROPDOWNMENU_MENU_LEVEL=1
            UIDROPDOWNMENU_OPEN_MENU=FriendsDropDown
            UIDROPDOWNMENU_INIT_MENU=FriendsDropDown
            OPEN_DROPDOWNMENUS={}
            function UIDropDownMenu_CreateInfo() return {} end
            function UIDropDownMenu_AddButton(info)
                if info.value then QAButtons[info.value]=true end
            end
        )LUA")) && Lua.ExecuteString(UnitPopup) && Lua.ExecuteString(Friends.Mid(Init, Next - Init)))) return false;

    if (!TestTrue(TEXT("A guild leader can open the real FRIEND menu for member and nonmember"),
        Lua.ExecuteString(TEXT(R"LUA(
            function QAMenu(name, showGuild, canPromote)
                if showGuild then GuildFrame:Show() else GuildFrame:Hide() end
                FriendsDropDown.name=name
                FriendsDropDown.friendsList=1
                QAButtons={}
                FriendsFrameDropDown_Initialize()
                assert(QAButtons.WHISPER and QAButtons.REMOVE_FRIEND and QAButtons.CANCEL)
                assert((QAButtons.GUILD_PROMOTE and true or false)==canPromote)
            end
            assert(IsGuildLeader() and UnitIsInMyGuild('player')==1 and UnitIsInMyGuild('target')==1)
            assert(UnitIsInMyGuild('bRaMbLe')==1 and UnitIsInMyGuild('SILVERWOOD')==1)
            assert(not UnitIsInMyGuild('Silver') and not UnitIsInMyGuild('Foreign') and not UnitIsInMyGuild(''))
            assert(not pcall(UnitIsInMyGuild))
            QAMenu('Silverwood',false,false)
            QAMenu('Silverwood',true,true)
            QAMenu('Foreign',true,false)
            QAMenu('Captain',true,false)
        )LUA")))) return false;

    Nearby.SetField(PlayerField::GUILD_ID, 0);
    TestTrue(TEXT("A known guild field takes precedence over a stale roster entry"),
        Lua.ExecuteString(TEXT("assert(not UnitIsInMyGuild('target') and not UnitIsInMyGuild('Bramble')); QAMenu('Bramble',true,false)")));
    DeliverRoster(true, false);
    TestTrue(TEXT("A refreshed roster removes an unstreamed member even when their name is cached"),
        Lua.ExecuteString(TEXT("assert(not UnitIsInMyGuild('Silverwood')); QAMenu('Silverwood',true,false)")));

    DeliverRoster(false, true);
    Player.SetField(PlayerField::GUILD_RANK, 1);
    TestTrue(TEXT("An ordinary member gets the normal actions without Promote"),
        Lua.ExecuteString(TEXT("assert(UnitIsInMyGuild('Silverwood')==1 and not IsGuildLeader()); QAMenu('Silverwood',true,false)")));
    Player.SetField(PlayerField::GUILD_ID, 0);
    TestTrue(TEXT("Leaving a guild immediately prevents a cached match"),
        Lua.ExecuteString(TEXT("assert(not UnitIsInMyGuild('player') and not UnitIsInMyGuild('Silverwood')); QAMenu('Silverwood',true,false)")));
    Player.SetField(PlayerField::GUILD_ID, Guild + 1);
    TestTrue(TEXT("Joining a different guild cannot read the old roster before update"),
        Lua.ExecuteString(TEXT("assert(not UnitIsInMyGuild('Silverwood') and UnitIsInMyGuild('Foreign')==1)")));
    WowLuaApi::UpdateGuildState(Lua.GetState());
    return TestTrue(TEXT("The guild change discards the old roster cache"),
        Lua.ExecuteString(TEXT("assert(GetNumGuildMembers(true)==0 and not UnitIsInMyGuild('Silverwood'))")));
}
#endif
