#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/ScopeExit.h"
#include "Components/CanvasPanel.h"
#include "UObject/StrongObjectPtr.h"
#include "WowConnectionManager.h"
#include "WowOpcodes.h"
#include "WowEventSystem.h"
#include "WowFrameManager.h"
#include "WowLuaVM.h"
#include "Formats/Dbc/DbcStore.h"
#include "Mpq/MpqManager.h"
#include "../LuaApi/LuaApiRegistry.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowItemMetadataTooltipTest, "WowUnreal.Hud.ItemTemplateTooltip",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowItemMetadataTooltipTest::RunTest(const FString&)
{
    FString Path;
    FMpqManager Mpq;
    TArray<uint8> Globals;
    if (!TestTrue(TEXT("Open the original localized tooltip and set data"),
        FParse::Value(FCommandLine::Get(), TEXT("wowdata="), Path) && Mpq.Initialize(Path)
        && Mpq.ReadFile(TEXT("Interface\\FrameXML\\GlobalStrings.lua"), Globals))) return false;
    auto& Dbc = FDbcStore::Get();
    if (!Dbc.IsLoaded()) Dbc.LoadAll(Mpq);
    if (!Dbc.IsDeferredLoaded()) Dbc.LoadDeferred(Mpq);

    FWowLuaVM Lua;
    if (!Lua.Initialize() || !Lua.ExecuteBuffer(Globals, TEXT("GlobalStrings.lua"))) return false;
    FWowFrameManager Frames;
    FWowEventSystem Events;
    FWowLuaContext Context;
    const TStrongObjectPtr<UCanvasPanel> Canvas(NewObject<UCanvasPanel>());
    const TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    auto& Packets = Connection->PacketHandler;
    auto& Entities = Packets.EntityManager;
    Context.ConnectionManager = Connection.Get();
    Context.EntityManager = &Entities;
    Context.FrameManager = &Frames;
    Context.EventSystem = &Events;
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT { WowLuaApi::ClearContext(Lua.GetState()); };
    Events.SetLuaVM(&Lua);
    Events.SetFrameManager(&Frames);
    Frames.SetEventSystem(&Events);
    Frames.Initialize(Canvas.Get());
    Frames.SetSpellSource(Connection.Get());
    Events.CreateFrameObject(Frames.FindFrame(TEXT("UIParent")), TEXT("UIParent"));

    Entities.LocalPlayerGuid = 1;
    auto& Player = Entities.PromoteToTyped(1, WowTypeMask::PLAYER | WowTypeMask::UNIT);
    Player.SetField(UnitField::LEVEL, 70);
    const auto AddBagItem = [&](uint32 Guid, uint32 Entry, int32 Slot)
    {
        auto& Item = Entities.PromoteToTyped(Guid, WowTypeMask::OBJECT | WowTypeMask::ITEM);
        Item.Entry = Entry;
        Item.SetField(ItemField::STACK_COUNT, 1);
        Player.SetField(PlayerField::PACK_SLOT_START + Slot * 2, Guid);
    };
    AddBagItem(11, 15138, 0);
    AddBagItem(12, 29012, 1);
    AddBagItem(13, 29011, 2);

    auto& Cloak = Packets.ItemTemplates.FindOrAdd(15138);
    Cloak.Id = 15138;
    Cloak.Name = TEXT("Onyxia Scale Cloak");
    Cloak.Armor = 43;
    Cloak.Resistances[1] = 16;
    Cloak.Spells[0].Id = 22683;
    Cloak.Spells[0].Trigger = 1;

    const auto SetMember = [&](uint32 Id, const TCHAR* Name, uint32 Slot)
    {
        auto& Member = Packets.ItemTemplates.FindOrAdd(Id);
        Member.Id = Id;
        Member.Name = Name;
        Member.InventoryType = Slot;
        Member.ItemSet = 654;
    };
    SetMember(29011, TEXT("Warbringer Greathelm"), 1);
    SetMember(29012, TEXT("Warbringer Chestguard"), 5);
    SetMember(29015, TEXT("Warbringer Legguards"), 7);
    SetMember(29016, TEXT("Warbringer Shoulderguards"), 3);
    SetMember(29017, TEXT("Warbringer Handguards"), 10);
    auto& Chest = Packets.ItemTemplates.FindChecked(29012);
    Chest.Sockets[0].Color = Chest.Sockets[1].Color = 4;
    Chest.Sockets[2].Color = 2;
    Chest.SocketBonus = 2871;

    TestTrue(TEXT("The normal bag tooltip and item stats show the cloak's fire resistance and equip effect"),
        Lua.ExecuteString(TEXT(R"LUA(
            ItemDataTip=CreateFrame('GameTooltip','ItemDataTip',UIParent)
            ItemDataTip:SetOwner(UIParent,'ANCHOR_NONE')
            ItemDataTip:SetBagItem(0,1)
            function ItemText(needle)
                local found=0
                for i=1,ItemDataTip:NumLines() do
                    local row=_G['ItemDataTipTextLeft'..i]
                    if row and row:GetText() and row:GetText():find(needle,1,true) then found=found+1 end
                end
                return found
            end
            assert(ItemText('43 Armor')==1 and ItemText('+16 Fire Resistance')==1)
            assert(ItemText('Equip: Protects the wearer from being fully engulfed by Shadow Flame.')==1)
            assert(GetItemStats('item:15138').RESISTANCE2_NAME==16)
        )LUA")));
    AddBagItem(14, 6948, 3);
    auto& Stone = Packets.ItemTemplates.FindOrAdd(6948);
    Stone.Id = 6948;
    Stone.Name = TEXT("Hearthstone");
    Stone.UseSpellId = 8690;
    TestTrue(TEXT("Unbound recall uses the client's localized inn name"), Lua.ExecuteString(TEXT(
        "ItemDataTip:SetBagItem(0,4); assert(ItemText(HOME_INN)==1 and ItemText('$z')==0)")));
    Packets.HandlePacket(WowOpcode::SMSG_BINDPOINTUPDATE, {0,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,0, 87,0,0,0});
    TestTrue(TEXT("The item uses the server bind area on the next hover"), Lua.ExecuteString(TEXT(
        "ItemDataTip:SetBagItem(0,4); assert(GetBindLocation()=='Goldshire' and ItemText('Goldshire')==1 and ItemText('$z')==0)")));
    TestTrue(TEXT("Astral Recall uses the same home as the item"), Frames.DescribeSpell(556,70).Contains(TEXT("Goldshire")));

    TestTrue(TEXT("The socket art and set rows are distinct, with the correct values from the original DBC"),
        Lua.ExecuteString(TEXT(R"LUA(
            ItemDataTip:SetBagItem(0,2)
            assert(ItemText('Yellow Socket')==2 and ItemText('Red Socket')==1)
            assert(ItemText('Socket Bonus: +4 Dodge Rating')==1)
            assert(ItemText('Warbringer Armor (0/5)')==1 and ItemText('Warbringer Greathelm')==1)
            assert(ItemText('(2) Set: You have a chance')==1 and ItemText('(4) Set: Your Revenge ability')==1 and ItemText('$')==0)
        )LUA")));
    const int64 TooltipHandle = Frames.FindFrame(TEXT("ItemDataTip"));
    const auto* EmptySockets = Frames.GetTooltipState(TooltipHandle);
    int32 YellowArt = 0, RedArt = 0;
    if (EmptySockets)
    {
        for (const auto& Line : EmptySockets->Lines)
        {
            if (Line.Text.Contains(TEXT("UI-EmptySocket-Yellow.blp"))) ++YellowArt;
            if (Line.Text.Contains(TEXT("UI-EmptySocket-Red.blp"))) ++RedArt;
        }
    }
    TestEqual(TEXT("Two empty yellow sockets use the stock yellow art"), YellowArt, 2);
    TestEqual(TEXT("The empty red socket uses the stock red art"), RedArt, 1);

    Player.SetField(PlayerField::INV_SLOT_HEAD, 13);
    Player.SetField(PlayerField::INV_SLOT_HEAD + 4 * 2, 12);
    Player.SetField(PlayerField::PACK_SLOT_START + 2, 0);
    Player.SetField(PlayerField::PACK_SLOT_START + 4, 0);
    auto* ChestItem = Entities.FindItem(12);
    if (!TestNotNull(TEXT("Owned chestguard"), ChestItem)) return false;
    ChestItem->SetField(ItemField::ENCHANTMENT_1_1 + 2 * 3, 2734); // Yellow, +8 Intellect.
    ChestItem->SetField(ItemField::ENCHANTMENT_1_1 + 3 * 3, 2764); // Yellow, +8 Hit Rating.
    ChestItem->SetField(ItemField::ENCHANTMENT_1_1 + 4 * 3, 2725); // Red, +8 Strength.
    ChestItem->SetField(ItemField::ENCHANTMENT_1_1 + 5 * 3, 2871); // Authoritative bonus enchant field.
    TestTrue(TEXT("The equipped view shows actual socket and set state"),
        Lua.ExecuteString(TEXT(R"LUA(
            ItemDataTip:SetInventoryItem('player',5)
            assert(ItemText('Warbringer Armor (2/5)')==1 and ItemText('+8 Strength')==1 and ItemText('+8 Intellect')==1 and ItemText('+8 Hit Rating')==1)
            assert(ItemText('Red Socket')==0 and ItemText('Yellow Socket')==0)
            assert(ItemText('(2) Set: You have a chance')==0 and ItemText('Set: You have a chance')==1 and ItemText('(4) Set: Your Revenge ability')==1)
        )LUA")));
    const auto* Tooltip = Frames.GetTooltipState(TooltipHandle);
    const auto* BonusLine = Tooltip ? Tooltip->Lines.FindByPredicate([](const FTooltipLine& Line)
    {
        return Line.Text == TEXT("Socket Bonus: +4 Dodge Rating");
    }) : nullptr;
    TestTrue(TEXT("The applied socket bonus is green"), BonusLine && BonusLine->Color == FLinearColor::Green);
    return true;
}
#endif
