#include "WowPacketHandler.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowTotemPacketsTest, "WowUnreal.Network.TotemPackets",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowTotemPacketsTest::RunTest(const FString&)
{
    constexpr uint8 Earth = 1;
    FWowPacketHandler Handler;
    TArray<uint8> Updates;
    Handler.OnTotemUpdated.AddLambda([&](uint8 Slot) { Updates.Add(Slot); });

    TArray<uint8> First = {Earth, 0x32,0x41,0x50,0x67,0x89,0xab,0xcd,0xef, 0xd0,0x07,0,0, 0x87,0x1f,0,0};
    TArray<uint8> Other = {0, 0x52,0x61,0x70,0x77,0x89,0xab,0xcd,0xef, 0xd0,0x07,0,0, 0x87,0x1f,0,0};
    Handler.HandlePacket(0x0413, First);
    const auto* Totem = Handler.GetActiveTotem(Earth);
    if (!TestNotNull(TEXT("Earth received into protocol slot one"), Totem)) return false;
    TestEqual(TEXT("Totem owns the entire GUID"), Totem->Guid, 0xefcdab8967504132ull);
    TestEqual(TEXT("Totem cast spell ID"), Totem->SpellId, 8071u);
    TestEqual(TEXT("Packet carries server duration in milliseconds"), Totem->DurationMs, 2000u);
    TestEqual(TEXT("Remaining time uses the same seconds as the UI start time"), Totem->TimeLeft(Totem->Started + 1.25), 0.75);
    TestEqual(TEXT("Expired timer clamps to zero"), Totem->TimeLeft(Totem->Started + 2.5), 0.);
    TestEqual(TEXT("Lua event receives original one-based slot"), Updates[0], uint8(2));

    Handler.HandlePacket(0x0413, First);
    First.Pop();
    Handler.HandlePacket(0x0413, First);
    TArray<uint8> Invalid = Other;
    Invalid[0] = 4;
    Handler.HandlePacket(0x0413, Invalid);
    TestEqual(TEXT("Repeated, truncated and out-of-range messages are ignored"), Updates.Num(), 1);

    Handler.HandlePacket(0x0413, Other);
    auto Replacement = Other;
    Replacement[0] = Earth;
    Replacement[1] = 0x65;
    Handler.HandlePacket(0x0413, Replacement);
    Handler.EntityManager.Remove(0xefcdab8967504132ull);
    TestTrue(TEXT("The outgoing entity cannot clear its replacement"), Handler.GetActiveTotem(Earth)
        && Handler.GetActiveTotem(Earth)->Guid == 0xefcdab8977706165ull);

    int32 Sends = 0;
    Handler.OnSendPacket.BindLambda([&](uint32 Opcode, const TArray<uint8>& Body)
    {
        ++Sends;
        TestEqual(TEXT("Dismiss serializes opcode 0x0414"), Opcode, 0x0414u);
        TestTrue(TEXT("Dismiss serializes the single zero-based slot byte"), Body.Num() == 1 && Body[0] == Earth);
    });
    Handler.DestroyTotem(Earth);
    Handler.DestroyTotem(Earth);
    Handler.DestroyTotem(4);
    TestEqual(TEXT("Only the occupied slot sends dismissal"), Sends, 1);
    TestTrue(TEXT("After local dismissal only the other slot remains"), !Handler.GetActiveTotem(Earth) && Handler.GetActiveTotem(0));
    Handler.EntityManager.Remove(0xefcdab8977706152ull);
    TestNull(TEXT("Server removal clears the matching slot"), Handler.GetActiveTotem(0));
    TestEqual(TEXT("There is one event per accepted summon, dismissal or despawn"), Updates.Num(), 5);
    return true;
}
#endif
