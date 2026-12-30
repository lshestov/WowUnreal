#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/ScopeExit.h"
#include "Mpq/MpqManager.h"
#include "UObject/StrongObjectPtr.h"
#include "WowConnectionManager.h"
#include "WowLuaVM.h"
#include "../LuaApi/LuaApiRegistry.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowQuestMapDropTest, "WowUnreal.Hud.QuestMapDrops",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowQuestMapDropTest::RunTest(const FString&)
{
    FString DataPath;
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Open the original archives"),
        FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath) && Mpq.Initialize(DataPath))) return false;

    FWowLuaVM Lua;
    if (!TestTrue(TEXT("Initialize Lua"), Lua.Initialize())) return false;
    for (const TCHAR* Name : {TEXT("GlobalStrings.lua"), TEXT("WorldMapFrame.lua")})
    {
        TArray<uint8> Source;
        if (!TestTrue(Name, Mpq.ReadFile(FString(TEXT("Interface\\FrameXML\\")) + Name, Source)
            && Lua.ExecuteBuffer(Source, Name))) return false;
    }

    FWowLuaContext Context;
    const TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    auto& Packets = Connection->PacketHandler;
    Context.ConnectionManager = Connection.Get();
    Context.EntityManager = &Packets.EntityManager;
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT { WowLuaApi::ClearContext(Lua.GetState()); };
    Packets.EntityManager.LocalPlayerGuid = 1;
    auto& Player = Packets.EntityManager.PromoteToTyped(1, WowTypeMask::PLAYER);

    constexpr uint32 PlainQuest = 200, DropQuest = 201, DropItem = 8001;
    Packets.QuestLog.AddDefaulted_GetRef().QuestId = PlainQuest;
    Packets.QuestLog.AddDefaulted_GetRef().QuestId = DropQuest;
    auto& Plain = Packets.QuestTemplates.Add(PlainQuest);
    Plain.Id = PlainQuest;
    Plain.Title = TEXT("Ordinary objectives");
    Plain.CreatureId[0] = 100;
    Plain.CreatureCount[0] = 4;
    Plain.ObjectiveText[0] = TEXT("Other target");
    Plain.CreatureId[1] = 101;
    Plain.CreatureCount[1] = 5;
    Plain.ObjectiveText[1] = TEXT("Map target");
    auto& Item = Packets.ItemTemplates.Add(DropItem);
    Item.Id = DropItem;
    Item.Name = TEXT("Dropped token");

    const auto ReadQuest = [&](uint32 Quantity)
    {
        TArray<uint8> Packet;
        const auto U32 = [&Packet](uint32 Value)
        {
            for (int32 Byte = 0; Byte < 4; ++Byte) Packet.Add(uint8(Value >> (8 * Byte)));
        };
        const auto CString = [&Packet](const ANSICHAR* Text)
        {
            Packet.Append(reinterpret_cast<const uint8*>(Text), FCStringAnsi::Strlen(Text) + 1);
        };
        // SMSG_QUEST_QUERY_RESPONSE layout from AzerothCore Quest::InitializeQueryData.
        U32(DropQuest);
        Packet.AddZeroed((25 + 20 + 15 + 4) * 4); // Header, rewards, reputation, and POI location.
        CString("Intermediate item");
        Packet.AddZeroed(4); // Objectives, Details, AreaDescription, CompletedText.
        U32(102); U32(3); U32(0); U32(0);
        U32(0); U32(0); U32(DropItem); U32(Quantity);
        Packet.AddZeroed((2 * 4 + 6 * 2) * 4); // Remaining targets and six collection slots.
        CString("Fallback target");
        Packet.AddZeroed(3); // Remaining objective strings.
        Packets.HandlePacket(WowOpcode::SMSG_QUEST_QUERY_RESPONSE, Packet);
    };
    ReadQuest(2);

    if (!TestTrue(TEXT("Stock map hover calls the POI leaderboard when the drop count is zero"),
        Lua.ExecuteString(TEXT(R"LUA(
            local function Row(questID)
                for i = 1, GetNumQuestLogEntries() do
                    if select(9, GetQuestLogTitle(i)) == questID then return i end
                end
            end
            PlainRow = assert(Row(200))
            DropRow = assert(Row(201))
            WorldMapFrame = {}
            WorldMapPOIFrame = {allowBlobTooltip = true}
            WorldMapDetailFrame = {IsMouseOver = function() return true end}
            WorldMapTooltip = {
                SetOwner = function() end,
                SetText = function(self, title) self.title, self.lines = title, {} end,
                AddLine = function(self, line) table.insert(self.lines, line) end,
                Show = function(self) self.shown = true end,
            }
            WorldMapBlobFrame = {
                xRatio = 1, yRatio = 1, xOffset = 0, yOffset = 0,
                UpdateMouseOverTooltip = function(self) return self.row, 1 end,
                GetNumTooltips = function() return 1 end,
                GetTooltipIndex = function(self) return self.objective end,
            }
            function Hover(row, objective)
                WorldMapTooltip.shown = false
                WorldMapBlobFrame.row, WorldMapBlobFrame.objective = row, objective
                WorldMapBlobFrame_OnUpdate(WorldMapBlobFrame)
                assert(WorldMapTooltip.shown)
                return WorldMapTooltip.title, WorldMapTooltip.lines
            end
            SelectQuestLogEntry(DropRow)
            assert(GetNumQuestItemDrops(PlainRow) == 0)
            local title, lines = Hover(PlainRow, 1)
            assert(title == 'Ordinary objectives' and #lines == 1 and lines[1] == '- 0/5 Map target')
        )LUA")))) return false;

    TestTrue(TEXT("A sparse intermediate slot supplies a stock map line with its wire quantity"),
        Lua.ExecuteString(TEXT(R"LUA(
            SelectQuestLogEntry(PlainRow)
            assert(GetNumQuestItemDrops() == 0 and GetNumQuestItemDrops(DropRow) == 1)
            local text, kind, done = GetQuestLogItemDrop(1, DropRow)
            assert(text == format(QUEST_ITEMS_NEEDED, 'Dropped token', 0, 2) and kind == 'item' and done == nil)
            assert(select('#', GetQuestLogItemDrop(2, DropRow)) == 3 and GetQuestLogItemDrop(2, DropRow) == nil)
            SelectQuestLogEntry(DropRow)
            assert(GetNumQuestItemDrops() == 1 and GetNumQuestItemDrops(0) == 0)
            assert(GetQuestLogItemDrop(1) == text)
            local title, lines = Hover(DropRow, 0)
            assert(title == 'Intermediate item' and #lines == 1 and lines[1] == '- 0/2 Dropped token')
        )LUA")));

    constexpr uint64 ItemGuid = 0x4000000000000010ULL;
    auto& Stack = Packets.EntityManager.PromoteToTyped(ItemGuid, WowTypeMask::OBJECT | WowTypeMask::ITEM);
    Stack.Entry = DropItem;
    Stack.SetField(ItemField::OWNER, 1);
    Stack.SetField(ItemField::STACK_COUNT, 1);
    Player.SetField(PlayerField::BANK_SLOT_START, uint32(ItemGuid & 0xFFFFFFFFull));
    Player.SetField(PlayerField::BANK_SLOT_START + 1, uint32(ItemGuid >> 32));
    TestTrue(TEXT("One known bank item routes to POI even while the drop row remains incomplete"),
        Lua.ExecuteString(TEXT(R"LUA(
            assert(GetNumQuestItemDrops(DropRow) == 0)
            local text, _, done = GetQuestLogItemDrop(1, DropRow)
            assert(text == format(QUEST_ITEMS_NEEDED, 'Dropped token', 1, 2) and done == nil)
            local _, lines = Hover(DropRow, 0)
            assert(#lines == 1 and lines[1] == '- 0/3 Fallback target')
        )LUA")));

    Player.SetField(PlayerField::BANK_SLOT_START, 0);
    Player.SetField(PlayerField::BANK_SLOT_START + 1, 0);
    ReadQuest(0); // AzerothCore sends zero even if its database has a drop quantity.
    TestTrue(TEXT("Zero wire quantity is complete and stock FrameXML leaves only the title"),
        Lua.ExecuteString(TEXT(R"LUA(
            assert(GetNumQuestItemDrops(DropRow) == 1)
            local text, kind, done = GetQuestLogItemDrop(1, DropRow)
            assert(text == format(QUEST_ITEMS_NEEDED, 'Dropped token', 0, 0) and kind == 'item' and done == 1)
            local title, lines = Hover(DropRow, 0)
            assert(title == 'Intermediate item' and #lines == 0)
        )LUA")));
    auto& Template = Packets.QuestTemplates.FindChecked(DropQuest);
    Template.SourceItemId = DropItem;
    TestTrue(TEXT("The starting item with no extra copies is excluded only from the count"),
        Lua.ExecuteString(TEXT(R"LUA(
            assert(GetNumQuestItemDrops(DropRow) == 0 and select(3, GetQuestLogItemDrop(1, DropRow)) == 1)
        )LUA")));
    return true;
}
#endif
