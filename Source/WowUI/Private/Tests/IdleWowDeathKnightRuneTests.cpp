#include "Misc/AutomationTest.h"
#include "UObject/StrongObjectPtr.h"
#include "WowConnectionManager.h"
#include "WowLuaVM.h"
#include "../LuaApi/LuaApiRegistry.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowDeathKnightRuneUi, "WowUnreal.Hud.DeathKnightRunes",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowDeathKnightRuneUi::RunTest(const FString&)
{
    FWowLuaVM Lua;
    Lua.Initialize();
    FWowLuaContext Context;
    const TStrongObjectPtr<UWowConnectionManager> Net(NewObject<UWowConnectionManager>());
    auto& Handler=Net->PacketHandler;
    Context.ConnectionManager=Net.Get();
    Context.EntityManager=&Handler.EntityManager;
    WowLuaApi::SetContext(Lua.GetState(),&Context);
    Handler.EntityManager.LocalPlayerGuid=1;
    auto& Player=Handler.EntityManager.PromoteToTyped(1,WowTypeMask::OBJECT|WowTypeMask::UNIT|WowTypeMask::PLAYER);
    const float Rate=.125f;
    uint32 RawRate;
    FMemory::Memcpy(&RawRate,&Rate,sizeof(Rate));
    for (uint8 Type=0;Type<4;++Type) Player.SetField(PlayerField::RUNE_REGEN_1+Type,RawRate);
    TestTrue(TEXT("The six stock slots expose their original layout and ready boolean"),
        Lua.ExecuteString(TEXT("for i=1,6 do local s,d,r=GetRuneCooldown(i); assert(s==0 and d==8 and r==true and GetRuneCount(i)==1 and GetRuneType(i)==math.ceil(i/2)) end")));
    Handler.HandlePacket(WowOpcode::SMSG_RESYNC_RUNES,{2,0,0,0,3,0,0,255});
    TestTrue(TEXT("UI reads converted type, a real start time, rate-derived duration and depletion"),
        Lua.ExecuteString(TEXT("local s,d,r=GetRuneCooldown(1); assert(s>0 and s<=GetTime() and d==8 and r==false and GetRuneCount(1)==0 and GetRuneType(1)==4 and GetRuneType(3)==nil)")));
    Handler.UpdateRuneTimers(FPlatformTime::Seconds()+9);
    TestTrue(TEXT("At completion stock Lua sees ready and zero start time"),
        Lua.ExecuteString(TEXT("local s,d,r=GetRuneCooldown(1); assert(s==0 and d==8 and r==true and GetRuneCount(1)==1)")));
    WowLuaApi::ClearContext(Lua.GetState());
    return true;
}
#endif
