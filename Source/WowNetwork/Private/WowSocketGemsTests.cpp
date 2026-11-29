#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Formats/Dbc/DbcStore.h"
#include "Mpq/MpqManager.h"
#include "WowPacketHandler.h"
#include "WowSocketGems.h"

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowSocketGemsTest, "WowUnreal.Network.SocketGems",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FWowSocketGemsTest::RunTest(const FString&)
{
    auto& Dbc = FDbcStore::Get();
    if (!Dbc.ItemUi().Gem(22))
    {
        FString Path;
        FMpqManager Mpq;
        if (!TestTrue(TEXT("Load original GemProperties fixture"),
            FParse::Value(FCommandLine::Get(), TEXT("wowdata="), Path) && Mpq.Initialize(Path))) return false;
        if (!Dbc.IsLoaded()) Dbc.LoadAll(Mpq);
        if (!Dbc.IsDeferredLoaded()) Dbc.LoadDeferred(Mpq);
    }
    const auto* Garnet = Dbc.ItemUi().Gem(22);
    const auto* Diamond = Dbc.ItemUi().Gem(165);
    if (!TestTrue(TEXT("Authoritative records identify red enchant 2691 and meta enchant 2831"),
        Garnet && Garnet->Enchant == 2691 && Garnet->Color == 2 && Diamond && Diamond->Enchant == 2831 && Diamond->Color == 1)) return false;

    constexpr uint64 Target = 0x4000000000000123ull;
    constexpr uint64 Red = 0x4000000000000456ull;
    constexpr uint64 Meta = 0x4000000000000789ull;
    constexpr uint64 NotOwned = 0x4000000000000abcull;
    FWowPacketHandler Handler;
    auto& Entities = Handler.EntityManager;
    Entities.LocalPlayerGuid = 1;
    auto& Player = Entities.PromoteToTyped(1, WowTypeMask::PLAYER);
    const auto AddItem = [&](uint64 Guid, uint32 Entry, int32 BackpackSlot) -> FWowItemEntity&
    {
        auto& Item = Entities.PromoteToTyped(Guid, WowTypeMask::OBJECT | WowTypeMask::ITEM);
        Item.Entry = Entry;
        Item.SetField(ItemField::STACK_COUNT, 1);
        if (BackpackSlot >= 0)
        {
            Player.SetField(PlayerField::PACK_SLOT_START + BackpackSlot * 2, uint32(Guid));
            Player.SetField(PlayerField::PACK_SLOT_START + BackpackSlot * 2 + 1, uint32(Guid >> 32));
        }
        return *Entities.FindItem(Guid);
    };
    auto& Item = AddItem(Target, 11, 0);
    AddItem(Red, 22, 1);
    AddItem(Meta, 33, 2);
    AddItem(NotOwned, 22, -1);
    Handler.ItemTemplates.FindOrAdd(22).GemProperties = 22;
    Handler.ItemTemplates.FindOrAdd(33).GemProperties = 165;
    auto& Armor = Handler.ItemTemplates.FindOrAdd(11);
    Armor.Sockets[0].Color = 4;
    Armor.Sockets[1].Color = 1;
    Armor.SocketBonus = 2871;
    constexpr auto GemSlot = ItemField::ENCHANTMENT_1_1 + 3 * WowSockets::FirstGemEnchant;
    constexpr auto PrismSlot = ItemField::ENCHANTMENT_1_1 + 3 * WowSockets::PrismaticEnchant;
    Item.SetField(GemSlot + 3, 2831);

    uint32 Opcode = 0;
    TArray<uint8> Body;
    int32 Requests = 0;
    Handler.OnSendPacket.BindLambda([&](uint32 Code, const TArray<uint8>& Payload) { Opcode = Code; Body = Payload; ++Requests; });
    TestFalse(TEXT("No submission for empty selection"), Handler.RequestSocketGems(Target, {0, 0, 0}));
    TestFalse(TEXT("Reject meta gem in a normal socket"), Handler.RequestSocketGems(Target, {Meta, 0, 0}));
    TestFalse(TEXT("Reject normal gem in a meta socket"), Handler.RequestSocketGems(Target, {0, Red, 0}));
    TestFalse(TEXT("An unowned visible item cannot supply a gem"), Handler.RequestSocketGems(Target, {NotOwned, 0, 0}));
    TestFalse(TEXT("An absent socket cannot receive a gem"), Handler.RequestSocketGems(Target, {0, 0, Red}));
    Item.SetField(PrismSlot, 3729);
    TestTrue(TEXT("An added prismatic socket matches an ordinary gem"), WowSockets::Matches(WowSockets::Color(Armor, Item, 2), Garnet->Color));
    TestFalse(TEXT("One physical gem cannot supply two sockets"), Handler.RequestSocketGems(Target, {Red, 0, Red}));
    TestEqual(TEXT("Invalid edits stay on the client"), Requests, 0);

    TestFalse(TEXT("Red is a legal mismatch in this yellow socket"), WowSockets::Matches(Armor.Sockets[0].Color, Garnet->Color));
    TestTrue(TEXT("Accept a partial edit, leaving existing meta intact"), Handler.RequestSocketGems(Target, {Red, 0, 0}));
    TestEqual(TEXT("Send one uncompressed socketing request"), Opcode, uint32(0x0347));
    FPacketReader Request(Body);
    TestTrue(TEXT("Four fixed GUID positions include zero for unchanged sockets"),
        Body.Num() == 32 && Request.ReadU64() == Target && Request.ReadU64() == Red && !Request.ReadU64() && !Request.ReadU64());
    TestFalse(TEXT("Block double submit until the server responds"), Handler.RequestSocketGems(Target, {Red, 0, 0}));
    TestEqual(TEXT("Sending does not mutate item fields"), Item.GetEnchantmentId(2), 0u);

    const TArray<uint8> Result{
        0x23, 0x01, 0, 0, 0, 0, 0, 0x40,
        0x83, 0x0a, 0, 0, 0x0f, 0x0b, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0
    };
    const uint32 Revision = Handler.GetSocketResultRevision();
    for (int32 Cut = 0; Cut < Result.Num(); ++Cut)
        Handler.HandlePacket(0x050B, TArray<uint8>(Result.GetData(), Cut));
    auto Trailing = Result;
    Trailing.Add(0);
    Handler.HandlePacket(0x050B, Trailing);
    auto Other = Result;
    Other[0] = 0xbc;
    Other[1] = 0x0a;
    Handler.HandlePacket(0x050B, Other);
    TestTrue(TEXT("Bad lengths and a foreign GUID leave the outstanding request and all fields untouched"),
        Handler.GetSocketResultRevision() == Revision && Handler.IsSocketRequestPending(Target) && !Item.GetEnchantmentId(2));

    Handler.HandlePacket(0x050B, Result);
    TestTrue(TEXT("Authoritative fields apply all three gems and the inactive bonus without changing prismatic enchant"),
        Handler.GetSocketResultRevision() == Revision + 1 && Handler.GetSocketResultItem() == Target && !Handler.IsSocketRequestPending(Target)
        && Item.GetEnchantmentId(2) == 2691 && Item.GetEnchantmentId(3) == 2831 && !Item.GetEnchantmentId(4)
        && !Item.GetEnchantmentId(5) && Item.GetEnchantmentId(6) == 3729);

    TestTrue(TEXT("A new edit can be sent after the reply"), Handler.RequestSocketGems(Target, {0, 0, Red}));
    Handler.HandlePacket(WowOpcode::SMSG_INVENTORY_CHANGE_FAILURE, {76, 0x23, 0x01, 0, 0, 0, 0, 0, 0x40, 0, 0, 0, 0, 0, 0, 0, 0, 0});
    TestTrue(TEXT("Socket-specific inventory refusal releases the request and preserves the earlier committed item"),
        !Handler.IsSocketRequestPending(Target) && Item.GetEnchantmentId(2) == 2691 && !Item.GetEnchantmentId(4));
    return true;
}
#endif
