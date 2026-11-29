#include "WowPacketHandler.h"
#include "WowOpcodes.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS
namespace
{
void TextWord(TArray<uint8>& Body, uint32 Value)
{
    for (int32 Shift = 0; Shift < 32; Shift += 8) Body.Add(uint8(Value >> Shift));
}

TArray<uint8> PageTextBody(uint32 Id, const ANSICHAR* Text, uint32 Next)
{
    TArray<uint8> Body;
    TextWord(Body, Id);
    Body.Append(reinterpret_cast<const uint8*>(Text), FCStringAnsi::Strlen(Text) + 1);
    TextWord(Body, Next);
    return Body;
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowItemTextPacketsTest, "WowUnreal.Network.ItemTextPackets",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowItemTextPacketsTest::RunTest(const FString&)
{
    constexpr uint64 Readable = 0x3132333481828384ull;
    constexpr uint64 Other = 0x3132333481828385ull;
    constexpr uint64 Shrine = 0xf11000000000a111ull;
    FWowPacketHandler Handler;
    Handler.EntityManager.PromoteToTyped(Readable, WowTypeMask::ITEM).Entry = 938;
    Handler.EntityManager.PromoteToTyped(Other, WowTypeMask::ITEM).Entry = 11732;
    auto& Book = Handler.ItemTemplates.FindOrAdd(938);
    Book.PageText = 22;
    Book.Name = TEXT("Journal");
    auto& Libram = Handler.ItemTemplates.FindOrAdd(11732);
    Libram.PageText = 1611;
    Libram.Name = TEXT("Libram");
    auto& Statue = Handler.EntityManager.PromoteToTyped(Shrine, WowTypeMask::GAMEOBJECT);
    Statue.Entry = 202443;
    Statue.SetField(GameObjectField::BYTES_1, uint32(WowGameObjectType::GOOBER) << 8);
    auto& Monument = Handler.GameObjectTemplates.FindOrAdd(Statue.Entry);
    Monument.Type = WowGameObjectType::GOOBER;
    Monument.Data[7] = 3605;
    Monument.Data[9] = 2;

    TArray<uint32> Requests;
    TArray<uint8> LastBody;
    Handler.OnSendPacket.BindLambda([&](uint32 Opcode, const TArray<uint8>& Body)
    {
        Requests.Add(Opcode);
        LastBody = Body;
    });
    int32 Begins = 0, Readies = 0, Closes = 0;
    Handler.OnItemTextBegin.AddLambda([&] { ++Begins; });
    Handler.OnItemTextReady.AddLambda([&] { ++Readies; });
    Handler.OnItemTextClosed.AddLambda([&] { ++Closes; });

    Handler.ReadInventoryItem(255, 23, Readable);
    Handler.ReadInventoryItem(255, 23, Readable);
    TestEqual(TEXT("Read packet is sent once while the realm decides"), Requests.Num(), 1);
    TestTrue(TEXT("READ_ITEM body is exactly the bag and slot"), Requests == TArray<uint32>{0x00adu}
        && LastBody == TArray<uint8>{255, 23});
    Handler.ReadInventoryItem(255, 24, Other);
    Handler.HandlePacket(0x00ae, {0x84,0x83,0x82,0x81,0x34,0x33,0x32,0x31});
    TestEqual(TEXT("An acknowledgement of the old item cannot open it"), Begins, 0);
    Handler.HandlePacket(0x00af, {0x85,0x83,0x82,0x81,0x34,0x33,0x32,0x31});
    Handler.HandlePacket(0x00ae, {0x85,0x83,0x82,0x81,0x34,0x33,0x32,0x31});
    TestEqual(TEXT("A denial clears only its pending operation"), Begins, 0);

    Handler.ReadInventoryItem(255, 23, Readable);
    Handler.HandlePacket(0x00ae, {0x84,0x83,0x82,0x81,0x34,0x33,0x32});
    TestEqual(TEXT("Truncated read acknowledgement leaves the operation pending"), Begins, 0);
    Handler.HandlePacket(0x00ae, {0x84,0x83,0x82,0x81,0x34,0x33,0x32,0x31});
    FPacketReader Query(LastBody);
    TestTrue(TEXT("One query carries a 32-bit page followed by the full GUID"), Requests.Last() == 0x005au
        && Query.ReadU32() == 22 && Query.ReadU64() == Readable && !Query.Remaining());
    auto Broken = PageTextBody(22, "uncommitted", 23);
    Broken.Pop();
    Handler.HandlePacket(0x005b, Broken);
    TestNull(TEXT("Truncated page leaves the document untouched"), Handler.GetItemTextBody());
    Handler.HandlePacket(0x005b, PageTextBody(22, "One", 23));
    Handler.HandlePacket(0x005b, PageTextBody(23, "Two", 22));
    TestTrue(TEXT("A preloaded second page does not cause a second UI refresh"), Readies == 1 && Handler.HasNextItemTextPage());
    Handler.MoveItemTextPage(1);
    TestTrue(TEXT("Navigating a preloaded page gives its text"), Handler.GetItemTextBody() && *Handler.GetItemTextBody() == TEXT("Two"));
    TestFalse(TEXT("A cycle cannot create new visible pages"), Handler.HasNextItemTextPage());
    Handler.MoveItemTextPage(-1);
    TestTrue(TEXT("Back navigation reuses the first page"), Handler.GetItemTextBody() && *Handler.GetItemTextBody() == TEXT("One"));
    TestEqual(TEXT("No duplicate network fetch during navigation"), Requests.Num(), 4);
    Handler.CloseItemText();
    Handler.ReadInventoryItem(255, 23, Readable);
    TestTrue(TEXT("A previously accepted item reopens cached content without another packet"), Requests.Num() == 4
        && Handler.ItemText.Page == 0 && Handler.GetItemTextBody() && *Handler.GetItemTextBody() == TEXT("One"));
    Handler.CloseItemText();

    Handler.HandlePacket(0x01df, {0x11,0xa1,0,0,0,0,0x10,0xf1});
    TestEqual(TEXT("Object page gets the actual material from the template"), Handler.ItemText.Material, 2u);
    FPacketReader ObjectQuery(LastBody);
    TestTrue(TEXT("Object page query carries the world object GUID"), ObjectQuery.ReadU32() == 3605 && ObjectQuery.ReadU64() == Shrine);
    Handler.CloseItemText();
    Handler.HandlePacket(0x005b, PageTextBody(3605, "Late", 0));
    TestTrue(TEXT("A late page does not reopen a closed document"), Handler.ItemText.Guid == 0 && Begins == 3 && Closes == 3);
    return true;
}
#endif
