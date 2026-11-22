#include "WowPacketHandler.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowDeathKnightRunes, "WowUnreal.Network.DeathKnightRunes",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowDeathKnightRunes::RunTest(const FString&)
{
    FWowPacketHandler Handler;
    Handler.EntityManager.LocalPlayerGuid=0x41;
    auto& Player=Handler.EntityManager.PromoteToTyped(0x41, WowTypeMask::OBJECT|WowTypeMask::UNIT|WowTypeMask::PLAYER);
    Handler.EntityManager.PromoteToTyped(0x42, WowTypeMask::OBJECT|WowTypeMask::UNIT);
    const float Rate=.1f;
    uint32 RawRate;
    FMemory::Memcpy(&RawRate,&Rate,sizeof(Rate));
    for (int32 Type=0;Type<4;++Type) Player.SetField(PlayerField::RUNE_REGEN_1+Type,RawRate);
    TArray<int32> Powers,Types;
    Handler.OnRunePowerChanged.AddLambda([&](int32 Slot,bool Ready){ Powers.Add(Ready ? Slot : -Slot); });
    Handler.OnRuneTypeChanged.AddLambda([&](int32 Slot){ Types.Add(Slot); });

    // Packed object/caster, counter, Icy Touch (45477), power+rune+trajectory flags,
    // timestamp, hit/miss counts, target mask, remaining power, masks and elapsed fraction.
    TArray<uint8> Cast={1,0x41,1,0x41,1,0xA5,0xB1,0,0,0,8,0x22,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0x3F,0x2F,51};
    const TArray<uint8> Arc={0,0,0,0x3F,0xB0,4,0,0};
    Cast.Append(Arc);
    TArray<uint8> Remote=Cast;
    Remote[1]=Remote[3]=0x42;
    Handler.HandlePacket(WowOpcode::SMSG_SPELL_GO,Remote);
    Handler.HandlePacket(WowOpcode::SMSG_SPELL_GO,TArray<uint8>(Cast.GetData(), Cast.Num()-1));
    TestEqual(TEXT("Remote and incomplete casts cannot spend a local rune"),Powers.Num(),0);
    Player.SetField(UnitField::FLAGS_2,0x100);
    Handler.HandlePacket(WowOpcode::SMSG_SPELL_GO,Cast);
    Handler.HandlePacket(WowOpcode::SMSG_SPELL_GO,Cast);
    TestTrue(TEXT("One stock event for a spent frost rune, even after a repeated result"),
        Powers.Num()==1 && Powers[0]==-5 && Handler.Runes[4].Type==2);
    TestTrue(TEXT("Reported recharge progress survives the cast trailer"), FMath::IsNearlyEqual(Handler.Runes[4].Deadline-FPlatformTime::Seconds(),8.,.1));
    const auto* Launch=Handler.RecentSpellLaunches.Find(0x41);
    TestTrue(TEXT("Flagged missile carries the realm's delay and elevation"), Launch && Launch->TrajectoryDelayMs.IsSet()
        && Launch->TrajectoryDelayMs.GetValue()==1200 && Launch->TrajectoryElevation==.5f);
    Handler.HandlePacket(WowOpcode::SMSG_CONVERT_RUNE,{4,3});
    TestTrue(TEXT("Conversion addresses the server's zero-based slot"), Handler.Runes[4].Type==3 && Types.Num()==1 && Types[0]==5);
    Handler.HandlePacket(WowOpcode::SMSG_RESYNC_RUNES,{2,0,0,0,0,255,7,255});
    TestEqual(TEXT("Invalid final rune cannot mutate a preceding slot"),Handler.RuneCount,uint8(6));
    Handler.HandlePacket(WowOpcode::SMSG_ADD_RUNE_POWER,{16,0,0,0});
    TestTrue(TEXT("Refresh makes only the selected frost slot ready"), !Handler.Runes[4].Started && Powers.Last()==5);
    Handler.HandlePacket(WowOpcode::SMSG_RESYNC_RUNES,{2,0,0,0,3,0,0,255});
    TestTrue(TEXT("Resync replaces slot count/types and applies individual progress"),
        Handler.RuneCount==2 && Handler.Runes[0].Type==3 && Handler.Runes[0].Started && !Handler.Runes[1].Started);
    Handler.UpdateRuneTimers(FPlatformTime::Seconds()+11);
    const int32 Completed=Powers.Num();
    Handler.UpdateRuneTimers(FPlatformTime::Seconds()+12);
    TestTrue(TEXT("Recharge produces exactly one ready event"),!Handler.Runes[0].Started && Powers.Num()==Completed && Powers.Last()==1);
    Handler.ResetLocalCombatResources();
    TestTrue(TEXT("Changing character restores six base runes"),Handler.RuneCount==6 && Handler.Runes[4].Type==2);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowMeleeSwingErrors, "WowUnreal.Network.MeleeSwingErrors",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowMeleeSwingErrors::RunTest(const FString&)
{
    FWowPacketHandler Handler;
    Handler.EntityManager.LocalPlayerGuid=1;
    Handler.LocalMeleeAttacking=true;
    Handler.HandlePacket(WowOpcode::SMSG_ATTACKSWING_NOTINRANGE,{0});
    TestNull(TEXT("The empty opcode cannot have trailing data"),Handler.PollMeleeSwingError(10));
    Handler.HandlePacket(WowOpcode::SMSG_ATTACKSWING_NOTINRANGE,{});
    const char* Error=Handler.PollMeleeSwingError(10);
    TestTrue(TEXT("Out of reach keeps autoattack and uses the stock error"),Handler.LocalMeleeAttacking && Error && FCStringAnsi::Strcmp(Error,"ERR_BADATTACKPOS")==0);
    TestNull(TEXT("No red text every frame"),Handler.PollMeleeSwingError(13.9));
    TestNotNull(TEXT("Stock repeat interval is four seconds"),Handler.PollMeleeSwingError(14));
    Handler.HandlePacket(WowOpcode::SMSG_ATTACKSWING_BADFACING,{});
    Error=Handler.PollMeleeSwingError(14.1);
    TestTrue(TEXT("Bad facing replaces a distance error"),Error && FCStringAnsi::Strcmp(Error,"ERR_BADATTACKFACING")==0);
    Handler.HandlePacket(WowOpcode::SMSG_ATTACKSWING_DEADTARGET,{});
    TestFalse(TEXT("Dead target ends melee"), Handler.LocalMeleeAttacking);
    TestNull(TEXT("Stopping combat dismisses repeated swing errors"),Handler.PollMeleeSwingError(20));
    return true;
}
#endif
