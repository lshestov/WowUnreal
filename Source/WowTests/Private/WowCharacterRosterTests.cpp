#include "Misc/AutomationTest.h"
#include "Net/WowWorldSocket.h"
#include "WowSessionState.h"

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowCharacterRosterTest, "WowUnreal.Network.CharacterRoster",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FWowCharacterRosterTest::RunTest(const FString& Parameters)
{
    TArray<uint8> Body{2};
    auto Append=[&Body](const auto& Value)
    {
        Body.Append(reinterpret_cast<const uint8*>(&Value),sizeof(Value));
    };
    auto Character=[&](uint64 Guid,const FString& Name)
    {
        Append(Guid);
        FTCHARToUTF8 Utf8(*Name);
        Body.Append(reinterpret_cast<const uint8*>(Utf8.Get()),Utf8.Length());
        Body.Add(0);
        Body.Append({1,9,1,2,3,4,5,6,18});
        Append(uint32(12)); Append(uint32(0));
        Append(1.f); Append(-2.f); Append(3.f);
        Append(uint32(24)); Append(uint32(0xC00)); Append(uint32(8)); Body.Add(1);
        Append(uint32(444)); Append(uint32(18)); Append(uint32(23));
        for (uint32 Slot=0; Slot<23; ++Slot)
        {
            Append(1000u+Slot); Body.Add(uint8(Slot)); Append(2000u+Slot);
        }
    };
    const FString FirstName=TEXT("Élan"), SecondName=TEXT("Лиса");
    Character(1,FirstName); Character(2,SecondName);
    TArray<FWowCharacterInfo> Roster;
    if (!TestTrue(TEXT("Both complete server records decode"),FWowWorldSocket::DecodeCharacterList(Body,Roster))
        || !TestEqual(TEXT("Both rows published"),Roster.Num(),2)) return false;
    TestEqual(TEXT("Latin UTF-8"),Roster[0].Name,FirstName);
    const auto& Row=Roster[1];
    TestEqual(TEXT("Cyrillic UTF-8"),Row.Name,SecondName);
    TestEqual(TEXT("Guild"),Row.GuildId,24);
    TestEqual(TEXT("Selection visibility flags"),Row.CharacterFlags,0xC00);
    TestEqual(TEXT("Customization flags"),Row.CustomizationFlags,8);
    TestTrue(TEXT("First login"),Row.FirstLogin);
    TestEqual(TEXT("Pet display"),Row.PetDisplayId,444);
    TestEqual(TEXT("Pet level"),Row.PetLevel,18);
    TestEqual(TEXT("Pet family"),Row.PetFamily,23);
    TestEqual(TEXT("World position"),Row.Position,FVector(1,-2,3));
    if (!TestEqual(TEXT("All visible and bag slots"),Row.Equipment.Num(),23)) return false;
    TestEqual(TEXT("Final equipment visual"),Row.Equipment.Last().EnchantAuraId,2022);

    Body.Pop();
    Roster[0].Guid=99;
    TestFalse(TEXT("Incomplete final item rejected"),FWowWorldSocket::DecodeCharacterList(Body,Roster));
    TestEqual(TEXT("Incomplete list preserves published characters"),Roster[0].Guid,int64(99));
    TestTrue(TEXT("Empty account list decodes"),FWowWorldSocket::DecodeCharacterList({0},Roster));
    TestTrue(TEXT("Empty account clears previous rows"),Roster.IsEmpty());
    return true;
}
#endif
