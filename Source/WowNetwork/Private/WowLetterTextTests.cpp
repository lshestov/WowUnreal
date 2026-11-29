#include "WowPacketHandler.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowSavedLetterText, "WowUnreal.Network.SavedLetterText",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowSavedLetterText::RunTest(const FString&)
{
    FWowPacketHandler H;
    constexpr uint64 First = 0x4000000000000102ull, Second = 0x4000000000000201ull;
    TArray<uint64> Queries;
    H.OnSendPacket.BindLambda([&](uint32 Code, const TArray<uint8>& Body) {
        TestTrue(TEXT("Request is exactly one full item GUID"), Code == 0x0243 && Body.Num() == 8);
        Queries.Add(FPacketReader(Body).ReadU64());
    });
    H.RequestLetterText(First);
    H.RequestLetterText(First);
    H.RequestLetterText(Second);
    TestTrue(TEXT("Only the first unique request is in flight"), Queries == TArray<uint64>{First});
    const TArray<uint8> Text{0,2,1,0,0,0,0,0,0x40,'A',0xc3,0xa9,0};
    TArray<uint8> Partial = Text;
    Partial.Pop();
    H.HandlePacket(WowOpcode::SMSG_ITEM_TEXT_QUERY_RESPONSE, Partial);
    TArray<uint8> Unrelated = Text;
    Unrelated[1] = 0;
    H.HandlePacket(WowOpcode::SMSG_ITEM_TEXT_QUERY_RESPONSE, Unrelated);
    H.HandlePacket(WowOpcode::SMSG_ITEM_TEXT_QUERY_RESPONSE, {1,0});
    TestTrue(TEXT("Incomplete, unrelated and trailing responses leave the request pending"),
        !H.FindLetterText(First) && !H.HasLetterTextFailed(First) && Queries.Num() == 1);
    H.HandlePacket(WowOpcode::SMSG_ITEM_TEXT_QUERY_RESPONSE, Text);
    TestTrue(TEXT("The authored text is UTF-8 and the second instance is queried separately"),
        H.FindLetterText(First) && *H.FindLetterText(First) == TEXT("A\u00e9") &&
        Queries.Num() == 2 && Queries.Last() == Second);
    H.HandlePacket(WowOpcode::SMSG_ITEM_TEXT_QUERY_RESPONSE, {1});
    H.RequestLetterText(First);
    TestTrue(TEXT("Anonymous failure affects the second item and reopening the first uses its cache"),
        H.HasLetterTextFailed(Second) && !H.FindLetterText(Second) && Queries.Num() == 2);
    H.RequestLetterText(Second);
    H.HandlePacket(WowOpcode::SMSG_ITEM_TEXT_QUERY_RESPONSE, {0,1,2,0,0,0,0,0,0x40,0});
    TestTrue(TEXT("A failed query can be retried and an empty, valid letter remains readable"),
        Queries.Num() == 3 && !H.HasLetterTextFailed(Second) && H.FindLetterText(Second) && H.FindLetterText(Second)->IsEmpty());
    H.ResetLetterTexts();
    TestNull(TEXT("A subsequent character cannot reuse a letter from the previous session"), H.FindLetterText(First));
    return true;
}
#endif
