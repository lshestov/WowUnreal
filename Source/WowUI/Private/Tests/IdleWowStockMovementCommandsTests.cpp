#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
#include "../LuaApi/LuaApiRegistry.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/ScopeExit.h"
#include "Mpq/MpqManager.h"
#include "UObject/StrongObjectPtr.h"
#include "WowConnectionManager.h"
#include "WowLuaVM.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowStockMovementCommandsTest, "WowUnreal.Hud.StockMovementCommands",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowStockMovementCommandsTest::RunTest(const FString&)
{
    FMpqManager Mpq;
    FString Path;
    TArray<uint8> Bytes;
    if (!TestTrue(TEXT("Read stock 12340 ChatFrame.lua from local archives"),
        FParse::Value(FCommandLine::Get(), TEXT("wowdata="), Path) && Mpq.Initialize(Path)
        && Mpq.ReadFile(TEXT("Interface\\FrameXML\\ChatFrame.lua"), Bytes))) return false;
    Bytes.Add(0);
    const FString Source = UTF8_TO_TCHAR(reinterpret_cast<const char*>(Bytes.GetData()));
    FWowLuaVM Lua;
    if (!Lua.Initialize() || !Lua.ExecuteString(TEXT("SlashCmdList={}"))) return false;
    for (const TCHAR* Name : {TEXT("FOLLOW"), TEXT("DISMOUNT")})
    {
        const int32 Begin = Source.Find(FString::Printf(TEXT("SlashCmdList[\"%s\"] = function"), Name));
        if (!TestTrue(TEXT("Find stock slash handler"), Begin != INDEX_NONE)) return false;
        const int32 End = Source.Find(TEXT("\nend"), ESearchCase::CaseSensitive, ESearchDir::FromStart, Begin);
        if (!TestTrue(TEXT("Load unmodified slash handler"),
            End > Begin && Lua.ExecuteString(Source.Mid(Begin, End - Begin + 4)))) return false;
    }

    const TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    auto& Packets = Connection->PacketHandler;
    FWowLuaContext Context;
    Context.ConnectionManager = Connection.Get();
    Context.EntityManager = &Packets.EntityManager;
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT { WowLuaApi::ClearContext(Lua.GetState()); };
    TArray<uint64> Follow;
    TArray<TPair<uint32, TArray<uint8>>> Sent;
    Connection->FollowUnit.BindLambda([&](uint64 Guid) { Follow.Add(Guid); });
    Packets.OnSendPacket.BindLambda([&](uint32 Op, const TArray<uint8>& Body) { Sent.Emplace(Op, Body); });
    constexpr uint64 LocalGuid = 1, LeaderGuid = 2, CreatureGuid = 3;
    constexpr uint32 PlayerMask = WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER;
    constexpr uint32 OrdinaryMount = 2320, TaxiFlag = 0x00100000u;
    auto& Entities = Packets.EntityManager;
    Entities.LocalPlayerGuid = LocalGuid;
    auto& Player = Entities.PromoteToTyped(LocalGuid, PlayerMask);
    Player.SetField(UnitField::HEALTH, 100);
    Player.SetField(UnitField::MOUNTDISPLAYID, OrdinaryMount);
    auto& Leader = Entities.PromoteToTyped(LeaderGuid, PlayerMask);
    Leader.SetField(UnitField::HEALTH, 100);
    Packets.PlayerNameCache.Add(LeaderGuid, TEXT("Trailguide"));
    auto& Creature = Entities.PromoteToTyped(CreatureGuid, WowTypeMask::OBJECT | WowTypeMask::UNIT);
    Creature.Entry = 321;
    Creature.SetField(UnitField::HEALTH, 100);
    Packets.CreatureNameCache.Add(Creature.Entry, TEXT("Barncat"));

    TestTrue(TEXT("Disconnected commands are harmless"),
        Lua.ExecuteString(TEXT("SlashCmdList.FOLLOW('Trail'); SlashCmdList.DISMOUNT('')"))
        && Follow.IsEmpty() && Sent.IsEmpty());
    Connection->State = EWowSessionState::WorldInGame;
    Connection->SendSetSelection(LeaderGuid);
    TestTrue(TEXT("Stock /follow resolves current target and typed prefix"),
        Lua.ExecuteString(TEXT("SlashCmdList.FOLLOW(''); SlashCmdList.FOLLOW('Trail')"))
        && Follow == TArray<uint64>{LeaderGuid, LeaderGuid});
    Follow.Reset();
    TestTrue(TEXT("Unit popup's exact-name call and rejected missing/NPC targets"),
        Lua.ExecuteString(TEXT("FollowUnit('Trailguide',1); FollowUnit('Trail',1); SlashCmdList.FOLLOW('Barncat')"))
        && Follow == TArray<uint64>{LeaderGuid});
    TestTrue(TEXT("Follow leaves the shared selection intact and requires no target opcode"),
        uint64(Connection->GetTargetGuid()) == LeaderGuid && Sent.IsEmpty());

    TestTrue(TEXT("Stock /dismount sends the one empty 0x0375 request"),
        Lua.ExecuteString(TEXT("SlashCmdList.DISMOUNT(''); assert(IsMounted())"))
        && Sent.Num() == 1 && Sent[0].Key == 0x0375 && Sent[0].Value.IsEmpty());
    Packets.HandlePacket(WowOpcode::SMSG_DISMOUNT, {1, uint8(LocalGuid)});
    TestTrue(TEXT("The realm reply updates the Lua mount query"), Lua.ExecuteString(TEXT("assert(not IsMounted())")));

    Sent.Reset();
    Player.SetField(UnitField::MOUNTDISPLAYID, OrdinaryMount);
    Player.Movement.MoveFlags = WowMovementFlags::FLYING;
    TestTrue(TEXT("Explicit flying dismount is allowed and waits for the realm"),
        Lua.ExecuteString(TEXT("SlashCmdList.DISMOUNT('[flying]'); assert(IsMounted())"))
        && Sent.Num() == 1 && Sent[0].Key == 0x0375 && Sent[0].Value.IsEmpty());
    Sent.Reset();
    Player.SetField(UnitField::FLAGS, TaxiFlag);
    TestTrue(TEXT("A real taxi flag suppresses the request and preserves the ride"),
        Lua.ExecuteString(TEXT("SlashCmdList.DISMOUNT(''); assert(IsMounted())")) && Sent.IsEmpty());
    Player.SetField(UnitField::FLAGS, 0);
    Player.SetField(UnitField::HEALTH, 0);
    TestTrue(TEXT("The dead player does not send a request"), Lua.ExecuteString(TEXT("Dismount()")) && Sent.IsEmpty());
    Player.SetField(UnitField::HEALTH, 100);
    Player.SetField(UnitField::MOUNTDISPLAYID, 0);
    TestTrue(TEXT("The stock unmounted outcome has no visible realm error"),
        Lua.ExecuteString(TEXT("Dismount(); assert(not IsMounted())")) && Sent.IsEmpty());
    return true;
}
#endif
