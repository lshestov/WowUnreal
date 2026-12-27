#include "Misc/AutomationTest.h"
#include "UObject/StrongObjectPtr.h"
#include "WowConnectionManager.h"
#include "WowLuaVM.h"
#include "../LuaApi/LuaApiRegistry.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowQuestProgressTest, "WowUnreal.Hud.QuestProgress",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowQuestProgressTest::RunTest(const FString&)
{
    FWowLuaVM Lua;
    Lua.Initialize();
    FWowLuaContext Context;
    const TStrongObjectPtr<UWowConnectionManager> Net(NewObject<UWowConnectionManager>());
    auto& Packets = Net->PacketHandler;
    Context.ConnectionManager = Net.Get();
    Context.EntityManager = &Packets.EntityManager;
    WowLuaApi::SetContext(Lua.GetState(), &Context);

    TestTrue(TEXT("No completed quests before the first response"), Lua.ExecuteString(TEXT(R"LUA(
        assert(next(GetQuestsCompleted()) == nil)
        assert(select('#', QueryQuestsCompleted()) == 0)
    )LUA")));
    Packets.HandlePacket(0x0501, {2,0,0,0, 62,0,0,0, 0xfc,0x30,0,0});
    TestTrue(TEXT("Quest IDs are numeric keys and existing fields are retained"), Lua.ExecuteString(TEXT(R"LUA(
        local owned = {marker = 'retained', [62] = false}
        assert(GetQuestsCompleted(owned) == owned and owned.marker == 'retained')
        assert(owned[62] == true and owned[12540] == true and owned['62'] == nil)
        assert(GetQuestsCompleted(false)[62] == true)
    )LUA")));
    Packets.HandlePacket(0x0501, {0,0,0,0});
    TestTrue(TEXT("Server can clear a previously populated quest history"),
        Lua.ExecuteString(TEXT("assert(next(GetQuestsCompleted()) == nil)")));

    Packets.EntityManager.LocalPlayerGuid = 1;
    auto& Player = Packets.EntityManager.PromoteToTyped(1, WowTypeMask::PLAYER);
    constexpr uint16 FirstQuest = PlayerField::BASE + 0x000A;
    Player.SetField(FirstQuest, 62);
    Player.SetField(FirstQuest + 4, uint32(FDateTime::UtcNow().ToUnixTimestamp() + 120));
    Packets.RefreshQuestLog();
    TestTrue(TEXT("A running timer returns remaining seconds and a live quest state"), Lua.ExecuteString(TEXT(R"LUA(
        SelectQuestLogEntry(1)
        local left = GetQuestLogTimeLeft()
        assert(left > 100 and left < 120)
        assert(select('#', GetQuestTimers()) == 1 and math.abs(GetQuestTimers() - left) <= 1)
        assert(not IsCurrentQuestFailed() and GetQuestIndexForTimer(1) == 1)
        assert(GetQuestIndexForTimer(0) == nil and GetQuestIndexForTimer(2) == nil)
    )LUA")));
    Packets.HandlePacket(0x0197, {62,0,0,0});
    Packets.RefreshQuestLog();
    TestTrue(TEXT("An expired timer is removed while the quest remains failed"), Lua.ExecuteString(TEXT(R"LUA(
        assert(IsCurrentQuestFailed() and select(7, GetQuestLogTitle(1)) == -1)
        assert(GetQuestLogTimeLeft() == nil and select('#', GetQuestTimers()) == 0 and not GetQuestIndexForTimer(1))
    )LUA")));

    Player.SetField(UnitField::LEVEL, 20);
    Player.SetField(FirstQuest + 5, 151);
    Player.SetField(FirstQuest + 10, 11731);
    Player.SetField(FirstQuest + 14, uint32(FDateTime::UtcNow().ToUnixTimestamp() + 90));
    Packets.RefreshQuestLog();
    auto& OatsQuest = Packets.QuestTemplates.Add(151);
    OatsQuest.Id = 151;
    OatsQuest.Title = TEXT("Poor Old Blanchy");
    OatsQuest.Level = 14;
    OatsQuest.ItemId[0] = 1528;
    OatsQuest.ItemCount[0] = 8;
    OatsQuest.ItemId[1] = 6948;
    OatsQuest.ItemCount[1] = 1;
    OatsQuest.ObjectiveSourceItemId[0] = 1528;
    OatsQuest.ObjectiveSourceItemId[1] = 54215;
    auto& TimedQuest = Packets.QuestTemplates.Add(11731);
    TimedQuest.Id = 11731;
    TimedQuest.Title = TEXT("Torch Tossing");
    TimedQuest.Level = -1;
    const auto CarryItem = [&](uint32 ItemId, uint32 Bonding, const TCHAR* Name, uint16 Slot)
    {
        const uint64 Guid = 0x4000000000000000ULL | ItemId;
        auto& Item = Packets.EntityManager.PromoteToTyped(Guid, WowTypeMask::OBJECT | WowTypeMask::ITEM);
        Item.Entry = ItemId;
        Item.SetField(ItemField::OWNER, 1);
        Item.SetField(ItemField::STACK_COUNT, 1);
        Player.SetField(Slot, uint32(Guid));
        Player.SetField(Slot + 1, uint32(Guid >> 32));
        auto& Template = Packets.ItemTemplates.Add(ItemId);
        Template.Id = ItemId;
        Template.Bonding = Bonding;
        Template.Name = Name;
    };
    CarryItem(1528, 4, TEXT("Handful of Oats"), PlayerField::PACK_SLOT_START);
    CarryItem(6948, 1, TEXT("Hearthstone"), PlayerField::PACK_SLOT_START + 2);
    CarryItem(54215, 4, TEXT("Vol'jin's War Drums"), PlayerField::PACK_SLOT_START + 4);
    TestTrue(TEXT("Timer lookup skips both failed and untimed rows and uses the original quest link"),
        Lua.ExecuteString(TEXT(R"LUA(
            assert(select('#', GetQuestTimers()) == 1 and GetQuestIndexForTimer(1) == 3)
            assert(GetQuestLink(3) == '|cffffff00|Hquest:11731:-1|h[Torch Tossing]|h|r')
            assert(GetQuestLink(2) == '|cff40c040|Hquest:151:14|h[Poor Old Blanchy]|h|r')
            assert(GetQuestLink(0) == nil and GetQuestLink(4) == nil)
        )LUA")));
    TestTrue(TEXT("The abandon prompt follows the staged quest across selection changes"),
        Lua.ExecuteString(TEXT(R"LUA(
            assert(select('#', GetAbandonQuestItems()) == 0)
            SelectQuestLogEntry(2)
            SetAbandonQuest()
            SelectQuestLogEntry(3)
            assert(GetAbandonQuestName() == 'Poor Old Blanchy')
            assert(GetAbandonQuestItems() == "Handful of Oats, Vol'jin's War Drums")
        )LUA")));
    Player.SetField(FirstQuest, 0);
    Packets.RefreshQuestLog();
    TestTrue(TEXT("Selection survives slot compaction and abandon consumes the staged confirmation"),
        Lua.ExecuteString(TEXT(R"LUA(
            assert(GetQuestLogSelection() == 2 and GetQuestLogTitle(2) == 'Torch Tossing')
            assert(GetAbandonQuestName() == 'Poor Old Blanchy')
            AbandonQuest()
            assert(GetAbandonQuestName() == nil and select('#', GetAbandonQuestItems()) == 0)
        )LUA")));

    WowLuaApi::ClearContext(Lua.GetState());
    return true;
}
#endif
