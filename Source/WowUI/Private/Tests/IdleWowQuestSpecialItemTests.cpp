#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
#include "Components/CanvasPanel.h"
#include "Formats/Dbc/DbcStore.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/ScopeExit.h"
#include "Mpq/MpqManager.h"
#include "UObject/StrongObjectPtr.h"
#include "WowConnectionManager.h"
#include "WowEventSystem.h"
#include "WowFrameManager.h"
#include "WowLuaVM.h"
#include "WowTooltipTestFonts.h"
#include "../LuaApi/LuaApiRegistry.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowQuestSpecialItemTest, "WowUnreal.Hud.QuestSpecialItemTooltip",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowQuestSpecialItemTest::RunTest(const FString&)
{
    FString Path;
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Open the original archives"),
        FParse::Value(FCommandLine::Get(), TEXT("wowdata="), Path) && Mpq.Initialize(Path))) return false;
    auto& Dbc = FDbcStore::Get();
    if (!Dbc.IsLoaded()) Dbc.LoadAll(Mpq);
    if (!Dbc.IsDeferredLoaded()) Dbc.LoadDeferred(Mpq);
    constexpr uint32 QuestId = 11865, SourceId = 35127, UseSpellId = 46085;
    constexpr uint32 SoulGemQuestId = 592, SoulGemId = 3912, SoulGemSpellId = 3607;
    constexpr uint32 RodQuestId = 553, RodId = 3710, RodSpellId = 1538;
    for (const uint32 SpellId : {UseSpellId, SoulGemSpellId, RodSpellId})
    {
        const auto* Spell = Dbc.Spells().GetById(SpellId);
        if (!TestTrue(FString::Printf(TEXT("Load spell %u and its range from the original DBCs"), SpellId),
            Spell && Dbc.Spells().GetRange(Spell->RangeIndex))) return false;
    }

    FWowFontManager Fonts;
    FWowLuaVM Lua;
    if (!TestTrue(TEXT("Initialize the Lua VM"), Lua.Initialize())) return false;
    for (const TCHAR* Name : {TEXT("GlobalStrings.lua"), TEXT("WatchFrame.lua")})
    {
        TArray<uint8> Source;
        if (!TestTrue(Name, Mpq.ReadFile(FString(TEXT("Interface\\FrameXML\\")) + Name, Source) && Lua.ExecuteBuffer(Source, Name))) return false;
    }

    TStrongObjectPtr<UCanvasPanel> Canvas(NewObject<UCanvasPanel>());
    TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    FWowFrameManager Frames;
    FWowEventSystem Events;
    FWowLuaContext Context;
    auto& Packets = Connection->PacketHandler;
    Context.ConnectionManager = Connection.Get();
    Context.EntityManager = &Packets.EntityManager;
    Context.FrameManager = &Frames;
    Context.EventSystem = &Events;
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT { WowLuaApi::ClearContext(Lua.GetState()); };
    Events.SetLuaVM(&Lua);
    Events.SetFrameManager(&Frames);
    Frames.SetEventSystem(&Events);
    Frames.Initialize(Canvas.Get());
    Events.CreateFrameObject(Frames.FindFrame(TEXT("UIParent")), TEXT("UIParent"));
    if (!WowTooltipTest::LoadFonts(*this, Lua, Mpq, Frames, Fonts)) return false;

    constexpr uint64 SourceGuid = 0x4000000000001234ULL, OtherGuid = 0x4000000000009876ULL;
    Packets.EntityManager.LocalPlayerGuid = 1;
    auto& Player = Packets.EntityManager.PromoteToTyped(1, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    Player.SetField(UnitField::LEVEL, 72);
    Player.SetField(UnitField::HEALTH, 100);
    Player.SetField(UnitField::FACTIONTEMPLATE, 1);
    auto& Source = Packets.EntityManager.PromoteToTyped(SourceGuid, WowTypeMask::OBJECT | WowTypeMask::ITEM);
    Source.Entry = SourceId;
    Source.SetField(ItemField::OWNER, 1);
    Source.SetField(ItemField::FLAGS, 1); // The instance is soulbound independently of the template.
    Source.SetField(ItemField::STACK_COUNT, 1);
    Source.SetField(ItemField::SPELL_CHARGES + 1, 3);
    auto& Other = Packets.EntityManager.PromoteToTyped(OtherGuid, WowTypeMask::OBJECT | WowTypeMask::ITEM);
    Other.Entry = 6948;
    Other.SetField(ItemField::OWNER, 1);
    Player.SetField(PlayerField::PACK_SLOT_START, uint32(SourceGuid & 0xffffffffu));
    Player.SetField(PlayerField::PACK_SLOT_START + 1, uint32(SourceGuid >> 32));
    Player.SetField(PlayerField::PACK_SLOT_START + 2, uint32(OtherGuid & 0xffffffffu));
    Player.SetField(PlayerField::PACK_SLOT_START + 3, uint32(OtherGuid >> 32));

    auto& SourceTemplate = Packets.ItemTemplates.Add(SourceId);
    SourceTemplate.Id = SourceId;
    SourceTemplate.Name = TEXT("Pile of Fake Furs");
    SourceTemplate.DisplayId = 38747;
    SourceTemplate.Quality = 1;
    SourceTemplate.Bonding = 2;
    SourceTemplate.UseSpellId = UseSpellId;
    SourceTemplate.Spells[1].Id = UseSpellId;
    SourceTemplate.DurationSeconds = 120;
    Packets.EntityManager.UpdateItemLifetime(SourceGuid, 60);
    auto& OtherTemplate = Packets.ItemTemplates.Add(6948);
    OtherTemplate.Id = 6948;
    OtherTemplate.Name = TEXT("Hearthstone");
    OtherTemplate.UseSpellId = 8690;

    Packets.QuestLog.AddDefaulted_GetRef().QuestId = 783;
    Packets.QuestTemplates.Add(783).SourceItemId = 6948;
    Packets.QuestLog.AddDefaulted_GetRef().QuestId = QuestId;
    auto& Quest = Packets.QuestTemplates.Add(QuestId);
    Quest.SourceItemId = SourceId;
    Quest.ObjectiveSourceItemId[0] = 6948;
    Packets.HandlePacket(WowOpcode::SMSG_ITEM_COOLDOWN, {0x34, 0x12, 0, 0, 0, 0, 0, 0x40, 0x05, 0xB4, 0, 0});

    if (!TestTrue(TEXT("The original tracker hover resolves the explicit quest log row and the carried item"), Lua.ExecuteString(TEXT(R"lua(
        GameTooltip=CreateFrame('GameTooltip','GameTooltip',UIParent)
        QuestItemButton=CreateFrame('Button','QAQuestItemButton',UIParent); QuestItemButton:SetID(2)
        SelectQuestLogEntry(1)
        assert(select('#',GetQuestLogSpecialItemInfo(0))==0 and select('#',GetQuestLogSpecialItemInfo(11865))==0)
        assert(select('#',GetQuestLogSpecialItemCooldown(11865))==0)
        local link, texture, charges=GetQuestLogSpecialItemInfo(2)
        assert(link and link:find('item:35127:',1,true) and texture and texture~='' and charges==3)
        local start,duration,enabled=GetQuestLogSpecialItemCooldown(2)
        assert(start>0 and duration==30 and enabled==1)
        WatchFrameItem_OnEnter(QuestItemButton)
        local name,tipLink=GameTooltip:GetItem()
        assert(GameTooltip:IsVisible() and GameTooltip:IsOwned(QuestItemButton) and name=='Pile of Fake Furs' and tipLink==link)
        assert(GameTooltipTextLeft1:GetText()==name and GameTooltipTextLeft2:GetText()==ITEM_SOULBOUND)
    )lua")))) return false;
    const int64 Tip = Frames.FindFrame(TEXT("GameTooltip"));
    TestEqual(TEXT("The tooltip duration tracks the exact carried GUID"), Frames.GetTooltipState(Tip)->TimedItemGuid, SourceGuid);
    TestTrue(TEXT("Fake Furs search for a nearby object and have no range result for the selected unit"), Lua.ExecuteString(TEXT(R"lua(
        assert(IsQuestLogSpecialItemInRange(11865)==nil)
        assert(IsQuestLogSpecialItemInRange(2,'player')==nil and IsQuestLogSpecialItemInRange(2,'missing')==nil)
    )lua")));

    Player.SetField(PlayerField::PACK_SLOT_START, 0);
    Player.SetField(PlayerField::PACK_SLOT_START + 1, 0);
    TestTrue(TEXT("An item left in the entity cache cannot satisfy the tracker after leaving the bag"), Lua.ExecuteString(TEXT(R"lua(
        assert(select('#',GetQuestLogSpecialItemInfo(2))==0 and select('#',GetQuestLogSpecialItemCooldown(2))==0)
        GameTooltip:Hide(); WatchFrameItem_OnEnter(QuestItemButton)
        assert(not GameTooltip:IsVisible() and not GameTooltip:GetItem() and GameTooltip:NumLines()==0)
    )lua")));

    Quest.Flags = FWowQuestTemplate::DisplayItemInTrackerFlag;
    TestTrue(TEXT("Only the tracker flag permits a carried objective source item to replace a missing source"), Lua.ExecuteString(TEXT(R"lua(
        local link,_,charges=GetQuestLogSpecialItemInfo(2)
        assert(link and link:find('item:6948:',1,true) and charges==0)
        WatchFrameItem_OnEnter(QuestItemButton)
        assert(GameTooltip:IsVisible() and GameTooltip:GetItem()=='Hearthstone')
    )lua")));
    Packets.QuestLog.Pop();
    TestTrue(TEXT("Removing the log row invalidates the tooltip, range and item queries while the fallback item remains carried"), Lua.ExecuteString(TEXT(R"lua(
        GameTooltip:Hide(); WatchFrameItem_OnEnter(QuestItemButton)
        assert(not GameTooltip:IsVisible() and not GameTooltip:GetItem())
        assert(select('#',GetQuestLogSpecialItemInfo(2))==0 and select('#',GetQuestLogSpecialItemCooldown(2))==0)
        assert(IsQuestLogSpecialItemInRange(2,'player')==nil)
    )lua")));

    const auto AddCarriedQuestItem = [&](uint32 ItemQuestId, uint32 ItemId, uint32 SpellId, uint64 Guid, uint16 Slot)
    {
        auto& Item = Packets.EntityManager.PromoteToTyped(Guid, WowTypeMask::OBJECT | WowTypeMask::ITEM);
        Item.Entry = ItemId;
        Item.SetField(ItemField::OWNER, 1);
        Player.SetField(PlayerField::PACK_SLOT_START + Slot * 2, uint32(Guid));
        Player.SetField(PlayerField::PACK_SLOT_START + Slot * 2 + 1, uint32(Guid >> 32));
        auto& ItemTemplate = Packets.ItemTemplates.Add(ItemId);
        ItemTemplate.Id = ItemId;
        ItemTemplate.UseSpellId = SpellId;
        Packets.QuestLog.AddDefaulted_GetRef().QuestId = ItemQuestId;
        Packets.QuestTemplates.Add(ItemQuestId).SourceItemId = ItemId;
    };
    AddCarriedQuestItem(SoulGemQuestId, SoulGemId, SoulGemSpellId, 0x4000000000002222ULL, 2);
    AddCarriedQuestItem(RodQuestId, RodId, RodSpellId, 0x4000000000003333ULL, 3);

    constexpr uint64 EnemyGuid = 2, ObjectGuid = 0xF110000000000003ULL;
    auto& Enemy = Packets.EntityManager.PromoteToTyped(EnemyGuid, WowTypeMask::OBJECT | WowTypeMask::UNIT);
    Enemy.SetField(UnitField::HEALTH, 100);
    Enemy.SetField(UnitField::FACTIONTEMPLATE, 14);
    Enemy.Movement.Position = FVector(3, 0, 0);
    auto& Object = Packets.EntityManager.PromoteToTyped(ObjectGuid, WowTypeMask::OBJECT | WowTypeMask::GAMEOBJECT);
    Object.Movement.Position = FVector(10, 0, 0);
    Connection->SendSetSelection(EnemyGuid);
    TestTrue(TEXT("Soul Gem reports range for the selected enemy, regardless of how its token is supplied"), Lua.ExecuteString(TEXT(R"lua(
        assert(IsQuestLogSpecialItemInRange(2)==1 and IsQuestLogSpecialItemInRange(2,'')==1)
        assert(IsQuestLogSpecialItemInRange(2,'target')==1 and IsQuestLogSpecialItemInRange(2,'player')==nil)
        assert(IsQuestLogSpecialItemInRange(3)==nil)
    )lua")));
    Enemy.Movement.Position = FVector(30, 0, 0);
    TestTrue(TEXT("Soul Gem returns numeric zero when the applicable enemy is beyond melee range"),
        Lua.ExecuteString(TEXT("assert(IsQuestLogSpecialItemInRange(2)==0)")));
    Connection->SendSetSelection(ObjectGuid);
    TestTrue(TEXT("Rod of Helcular reports range for a selected object and Soul Gem rejects it"), Lua.ExecuteString(TEXT(R"lua(
        assert(IsQuestLogSpecialItemInRange(3,'target')==1 and IsQuestLogSpecialItemInRange(2)==nil)
    )lua")));
    Object.Movement.Position = FVector(30, 0, 0);
    TestTrue(TEXT("Rod of Helcular returns numeric zero for a selected object beyond its DBC range"),
        Lua.ExecuteString(TEXT("assert(IsQuestLogSpecialItemInRange(3)==0)")));
    return true;
}
#endif
