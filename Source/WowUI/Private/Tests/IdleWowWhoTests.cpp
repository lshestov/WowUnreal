#include "Misc/AutomationTest.h"
#include "Components/CanvasPanel.h"
#include "UObject/StrongObjectPtr.h"
#include "WowConnectionManager.h"
#include "WowEventSystem.h"
#include "WowFrameManager.h"
#include "WowLuaVM.h"
#include "../LuaApi/LuaApiRegistry.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowWhoTest, "WowUnreal.Hud.WhoFilter",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowWhoTest::RunTest(const FString&)
{
    FWowLuaVM Lua;
    Lua.Initialize();
    FWowFrameManager Frames;
    FWowEventSystem Events;
    FWowLuaContext Context;
    const TStrongObjectPtr<UCanvasPanel> Canvas(NewObject<UCanvasPanel>());
    const TStrongObjectPtr<UWowConnectionManager> Net(NewObject<UWowConnectionManager>());
    auto& Handler = Net->PacketHandler;
    Context.ConnectionManager = Net.Get();
    Context.EntityManager = &Handler.EntityManager;
    Context.FrameManager = &Frames;
    Context.EventSystem = &Events;
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    Events.SetLuaVM(&Lua);
    Events.SetFrameManager(&Frames);
    Frames.SetEventSystem(&Events);
    Frames.Initialize(Canvas.Get());
    Handler.EntityManager.LocalPlayerGuid = 1;
    Handler.EntityManager.PromoteToTyped(1, WowTypeMask::PLAYER);
    TArray<uint8> Wire;
    Handler.OnSendPacket.BindLambda([&](uint32 Opcode, const TArray<uint8>& Body)
    {
        if (Opcode == WowOpcode::CMSG_WHO) Wire = Body;
    });

    TestTrue(TEXT("Quoted values and translated tags reach the normal SendWho path"), Lua.ExecuteString(TEXT(R"LUA(
        WHO_TAG_NAME='p-'; WHO_TAG_GUILD='q-'; WHO_TAG_ZONE='u-'; WHO_TAG_RACE='v-'; WHO_TAG_CLASS='w-'
        SendWho('P-"Peer Name" q-"Dawn Riders" u-"Missing zone" v-"Missing race" w-"Missing class" 10-40 one "two words" three four ignored')
    )LUA")));
    FPacketReader Query(Wire);
    TestTrue(TEXT("The level range and quoted localized name and guild occupy dedicated wire fields"),
        Query.ReadU32() == 10 && Query.ReadU32() == 40 && Query.ReadCString() == TEXT("Peer Name") && Query.ReadCString() == TEXT("Dawn Riders"));
    TestTrue(TEXT("Unknown tagged races, classes and zones select no matches rather than unrestricted results"),
        Query.ReadU32() == 0 && Query.ReadU32() == 0 && Query.ReadU32() == 1 && Query.ReadU32() == 0);
    TestTrue(TEXT("There are four plain terms, with spaces preserved inside a quoted term"),
        Query.ReadU32() == 4 && Query.ReadCString() == TEXT("one") && Query.ReadCString() == TEXT("two words")
        && Query.ReadCString() == TEXT("three") && Query.ReadCString() == TEXT("four") && !Query.Remaining());
    TestTrue(TEXT("Exact and open-ended level requests use the normal API"), Lua.ExecuteString(TEXT("SendWho('27')")));
    FPacketReader Exact(Wire);
    TestTrue(TEXT("A single level sets both bounds"), Exact.ReadU32() == 27 && Exact.ReadU32() == 27);
    Lua.ExecuteString(TEXT("SendWho('-19')"));
    FPacketReader Upper(Wire);
    TestTrue(TEXT("An upper bound keeps level zero as the lower bound"), Upper.ReadU32() == 0 && Upper.ReadU32() == 19);
    Lua.ExecuteString(TEXT("SendWho('70-')"));
    FPacketReader Lower(Wire);
    TestTrue(TEXT("An open upper bound uses the Wrath default"), Lower.ReadU32() == 70 && Lower.ReadU32() == 100);

    TestTrue(TEXT("Observe native editor Lua event routing"), Lua.ExecuteString(TEXT(R"LUA(
        WhoEvents=0; WhoChat={}
        local probe=CreateFrame('Frame')
        probe:RegisterEvent('WHO_LIST_UPDATE'); probe:RegisterEvent('CHAT_MSG_SYSTEM')
        probe:SetScript('OnEvent',function(_,event,body)
            if event=='WHO_LIST_UPDATE' then WhoEvents=WhoEvents+1 else table.insert(WhoChat,body) end
        end)
        SetWhoToUI(0)
    )LUA")));
    Handler.WhoResults = {{TEXT("Tester"), TEXT("Dawn Riders"), 25, 8, 1, 12, 0}};
    Handler.WhoTotal = 1;
    ++Handler.WhoRevision;
    WowLuaApi::UpdateWhoState(Lua.GetState());
    TestTrue(TEXT("A small result uses stock clickable chat and singular total"), Lua.ExecuteString(TEXT(R"LUA(
        assert(WhoEvents==0 and #WhoChat==2, tostring(WhoEvents)..'/'..tostring(#WhoChat))
        assert(WhoChat[1]:find('|Hplayer:Tester|h',1,true) and WhoChat[1]:find('Dawn Riders',1,true))
        assert(WhoChat[2]=='1 player total')
    )LUA")));
    Lua.ExecuteString(TEXT("SetWhoToUI(1)"));
    Handler.WhoResults.Add({TEXT("Neighbor"), FString(), 17, 1, 1, 12, 1});
    Handler.WhoTotal = 2;
    ++Handler.WhoRevision;
    WowLuaApi::UpdateWhoState(Lua.GetState());
    TestTrue(TEXT("Forced UI routing, seven return positions and local sort reversal"), Lua.ExecuteString(TEXT(R"LUA(
        assert(WhoEvents==1 and #WhoChat==2)
        local count,total=GetNumWhoResults(); assert(count==2 and total==2)
        assert(select('#',GetWhoInfo(1))==7 and select('#',GetWhoInfo(3))==7)
        assert(select(3,GetWhoInfo(3))==0 and not GetWhoInfo(3))
        SortWho('level'); assert(GetWhoInfo(1)=='Neighbor' and select(2,GetWhoInfo(1))=='')
        SortWho('level'); assert(GetWhoInfo(1)=='Tester' and select(3,GetWhoInfo(1))==25)
        assert(WhoEvents==3)
    )LUA")));
    WowLuaApi::ClearContext(Lua.GetState());
    return true;
}
#endif
