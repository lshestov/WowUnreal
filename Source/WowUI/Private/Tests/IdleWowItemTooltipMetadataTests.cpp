#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/ScopeExit.h"
#include "Components/CanvasPanel.h"
#include "UObject/StrongObjectPtr.h"
#include "WowConnectionManager.h"
#include "Net/WowWorldSocket.h"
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

    TestTrue(TEXT("A chat link can open before the item's template arrives"), Lua.ExecuteString(TEXT(
        "QALinenPayload='item:2589:0:0:0:0:0:0:0:10'; ItemDataTip:SetHyperlink(QALinenPayload); "
        "assert(ItemText(RETRIEVING_ITEM_INFO)==1)")));
    WowLuaApi::UpdateDynamicItemTooltips(Lua.GetState());
    auto& Linen = Packets.ItemTemplates.FindOrAdd(2589);
    Linen.Id = 2589;
    Linen.Name = TEXT("Linen Cloth");
    WowLuaApi::UpdateDynamicItemTooltips(Lua.GetState());
    TestTrue(TEXT("The visible link resolves once and preserves the render level without another click"),
        Lua.ExecuteString(TEXT(
            "local name,link=ItemDataTip:GetItem(); assert(name=='Linen Cloth' and link:find('|H'..QALinenPayload..'|h',1,true)) "
            "assert(ItemText('Linen Cloth')==1 and ItemText(RETRIEVING_ITEM_INFO)==0); ItemDataTip:AddLine('Keep this row')")));
    WowLuaApi::UpdateDynamicItemTooltips(Lua.GetState());
    TestTrue(TEXT("Refreshing a resolved link leaves addon rows intact"), Lua.ExecuteString(TEXT(
        "assert(ItemText('Keep this row')==1); ItemDataTip:SetHyperlink('item:2592'); "
        "assert(ItemText(RETRIEVING_ITEM_INFO)==1); ItemDataTip:SetBagItem(0,4)")));
    auto& Wool = Packets.ItemTemplates.FindOrAdd(2592);
    Wool.Id = 2592;
    Wool.Name = TEXT("Wool Cloth");
    WowLuaApi::UpdateDynamicItemTooltips(Lua.GetState());
    TestTrue(TEXT("A late root template cannot replace another tooltip"), Lua.ExecuteString(TEXT(
        "assert(ItemText('Hearthstone')==1 and ItemText('Wool Cloth')==0)")));

    Packets.ItemTemplates.Remove(29016);
    Packets.ItemTemplates.Remove(29017);
    TestTrue(TEXT("A cold item link reserves both missing set rows"), Lua.ExecuteString(TEXT(
        "ItemDataTip:SetHyperlink('item:29012'); assert(ItemText(RETRIEVING_ITEM_INFO)==2)")));
    SetMember(29017, TEXT("Warbringer Handguards"), 10);
    WowLuaApi::UpdateDynamicItemTooltips(Lua.GetState());
    TestTrue(TEXT("An out-of-order template fills its own row without another hover"), Lua.ExecuteString(TEXT(
        "assert(ItemText('Warbringer Handguards')==1 and ItemText(RETRIEVING_ITEM_INFO)==1)")));
    TestTrue(TEXT("Replace the tooltip while a reply is outstanding"), Lua.ExecuteString(TEXT(
        "ItemDataTip:SetBagItem(0,4); assert(ItemText('Hearthstone')==1)")));
    SetMember(29016, TEXT("Warbringer Shoulderguards"), 3);
    WowLuaApi::UpdateDynamicItemTooltips(Lua.GetState());
    TestTrue(TEXT("A late reply cannot overwrite the next item"), Lua.ExecuteString(TEXT(
        "assert(ItemText('Hearthstone')==1 and ItemText('Warbringer Shoulderguards')==0)")));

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

    const auto CacheGem = [&](uint32 Entry, const TCHAR* Name)
    {
        auto& Gem = Packets.ItemTemplates.FindOrAdd(Entry);
        Gem.Id = Entry;
        Gem.Name = Name;
        Gem.Quality = 3;
    };
    CacheGem(24027, TEXT("Bold Living Ruby"));
    CacheGem(24047, TEXT("Brilliant Dawnstone"));
    CacheGem(24051, TEXT("Rigid Dawnstone"));
    ChestItem->SetField(ItemField::OWNER, 1);
    ChestItem->SetField(ItemField::ENCHANTMENT_1_1, 3832);
    TestTrue(TEXT("Gem lookup maps each physical hyperlink socket to the owning gem item"),
        Lua.ExecuteString(TEXT(R"LUA(
            local physical=assert(GetInventoryItemLink('player',5))
            assert(physical:find('item:29012:3832:2734:2764:2725:0:0:0:70',1,true))
            local first,second,third=GetInventoryItemGems(5)
            assert(first==24047 and second==24051 and third==24027)
            local name,gem=GetItemGem(physical,1)
            assert(name=='Brilliant Dawnstone' and gem:find('item:24047:',1,true))
            assert(GetItemGem(assert(physical:match('|H(item:[^|]+)|h')),2)=='Rigid Dawnstone')
            assert(GetItemGem('Warbringer Chestguard',3)=='Bold Living Ruby')
            assert(GetItemGem('item:29012:3832:2734',1)=='Brilliant Dawnstone')
            assert(select('#',GetItemGem('item:29012',1))==0 and select('#',GetItemGem(physical,4))==0)
            assert(not pcall(GetItemGem, physical, 'invalid'))
            local _,normalized=GetItemInfo(physical)
            assert(normalized==physical)
        )LUA")));

    auto& TradeSuffix = Packets.ItemTemplates.FindOrAdd(14948);
    TradeSuffix.Id = 14948;
    TradeSuffix.Name = TEXT("Bloodforged Chestpiece");
    TradeSuffix.InventoryType = 5;
    const auto ShowTrade = [&](uint8 Id)
    {
        Packets.HandlePacket(WowOpcode::SMSG_TRADE_STATUS, {uint8(WowTradeStatus::OPEN_WINDOW),0,0,0, Id,0,0,0});
    };
    const auto ReceiveOffers = [&](uint32 Id, uint32 FirstGem)
    {
        TArray<uint8> Packet;
        const auto Put = [&Packet](auto Value) { Packet.Append(reinterpret_cast<const uint8*>(&Value), sizeof(Value)); };
        Put(uint8(1)); Put(Id); Put(1u); Put(1u); Put(0u); Put(0u);
        Put(uint8(0)); Put(29012u); Put(40484u); Put(1u); Put(0u);
        Put(uint64(0)); Put(3832u); Put(FirstGem); Put(2764u); Put(2725u);
        Put(uint64(0)); Put(0u); Put(0u); Put(0); Put(0u); Put(120u); Put(111u);
        Put(uint8(6)); Put(14948u); Put(26838u); Put(1u); Put(0u);
        Put(uint64(0)); Put(0u); Put(0u); Put(0u); Put(0u);
        Put(uint64(0)); Put(0u); Put(81u); Put(int32(-7)); Put(0u); Put(115u); Put(101u);
        Packets.HandlePacket(WowOpcode::SMSG_TRADE_STATUS_EXTENDED, Packet);
    };
    ShowTrade(7);
    auto& Trade = Packets.CurrentTrade;
    Trade.PlayerItems.SetNum(7);
    Trade.PlayerItems[0].ItemId = 29012;
    Trade.LocalGuids[0] = 12;
    ReceiveOffers(7, 2734);
    TestTrue(TEXT("A local offer reads the real item and a remote offer uses the exact server gem fields"),
        Lua.ExecuteString(TEXT(R"LUA(
            local owned=assert(GetTradePlayerItemLink(1))
            assert(owned==GetInventoryItemLink('player',5))
            QASavedTradeGem=assert(GetTradeTargetItemLink(1))
            assert(QASavedTradeGem:find('item:29012:3832:2734:2764:2725:0:0:0:70',1,true))
            ItemDataTip:SetTradeTargetItem(1)
            assert(select(2,ItemDataTip:GetItem())==QASavedTradeGem and ItemText('Durability 111 / 120')==1)
            assert(ItemText('+10 All Stats')==1 and ItemText('+8 Intellect')==1 and ItemText('+8 Hit Rating')==1 and ItemText('+8 Strength')==1)
            local suffix=assert(GetTradeTargetItemLink(7))
            assert(suffix:find('item:14948:0:0:0:0:0:-7:81:70',1,true) and suffix:find('[Bloodforged Chestpiece of the Bear]',1,true))
            local suffixName,roundTrip=GetItemInfo(suffix)
            assert(suffixName=='Bloodforged Chestpiece of the Bear' and roundTrip==suffix)
            ItemDataTip:SetTradeTargetItem(7)
            assert(select(2,ItemDataTip:GetItem())==suffix and ItemText('+81 Stamina')==1 and ItemText('+53 Strength')==1)
        )LUA")));
    Packets.HandlePacket(WowOpcode::SMSG_TRADE_STATUS, {uint8(WowTradeStatus::TRADE_COMPLETE),0,0,0});
    TestTrue(TEXT("A saved chat link can reopen after the exchange closed and the offer view cleared"),
        Lua.ExecuteString(TEXT(R"LUA(
            assert(not GetTradeTargetItemLink(1) and not GetTradeTargetItemLink(7))
            ItemDataTip:SetHyperlink(assert(QASavedTradeGem:match('|H(item:[^|]+)|h')))
            assert(select(2,ItemDataTip:GetItem())==QASavedTradeGem)
            assert(ItemText('+8 Intellect')==1 and ItemText('+8 Hit Rating')==1 and ItemText('Durability')==0)
        )LUA")));
    ShowTrade(8);
    ReceiveOffers(7, 2734);
    TestTrue(TEXT("Reopening trade does not restore an offer from the previous exchange"),
        Lua.ExecuteString(TEXT("assert(not GetTradeTargetItemLink(1))")));
    ReceiveOffers(8, 0);
    TestTrue(TEXT("The new offer independently encodes an empty first socket"),
        Lua.ExecuteString(TEXT(R"LUA(
            local fresh=assert(GetTradeTargetItemLink(1))
            assert(fresh:find('item:29012:3832:0:2764:2725:0:0:0:70',1,true) and fresh~=QASavedTradeGem)
            assert(select('#',GetItemGem(fresh,1))==0 and GetItemGem(fresh,2)=='Rigid Dawnstone')
        )LUA")));
    Connection->ResetTradeState();
    // The following guild bank hover must resolve icons from the DBC alone.
    for (uint32 Entry : {24027u, 24047u, 24051u}) Packets.ItemTemplates.Remove(Entry);

    FWowLootItem Looted;
    Looted.ItemId = 14948;
    Looted.Count = 1;
    Looted.RandomProperty = uint32(-7);
    Looted.RandomSuffix = 81;
    Packets.Loot.Open = true;
    Packets.Loot.Items = {Looted};
    FWowMailAttachment Attached;
    Attached.ItemEntry = Looted.ItemId;
    Attached.Count = 1;
    Attached.RandomPropertyId = -7;
    Attached.SuffixFactor = 81;
    FWowMailMessage Parcel;
    Parcel.Attachments.Add(Attached);
    Packets.MailInbox.Add(Parcel);
    TestTrue(TEXT("Equivalent mail and loot links preserve the affix text as well as the raw fields"),
        Lua.ExecuteString(TEXT(R"LUA(
            local link = assert(GetLootSlotLink(1))
            assert(link:find('item:14948:0:0:0:0:0:-7:81:70',1,true) and link:find('Bloodforged Chestpiece of the Bear',1,true))
            assert(GetInboxItemLink(1,1)==link)
            ItemDataTip:SetInboxItem(1,1)
            assert(select(2,ItemDataTip:GetItem())==link and ItemText('+81 Stamina')==1)
        )LUA")));


    Player.SetField(PlayerField::GUILD_ID, 42);
    Player.SetField(PlayerField::GUILD_RANK, 3);
    Packets.OnSendPacket.BindLambda([](uint32, const TArray<uint8>&) {});
    Packets.ActivateGuildBank(0xF110000101000011);
    TArray<uint8> BankPermissions;
    BankPermissions.SetNumZeroed(61);
    BankPermissions[0] = 3;  // Rank.
    BankPermissions[12] = 2; // Purchased tabs.
    BankPermissions[13] = 1; // View tab one.
    Packets.HandlePacket(WowOpcode::MSG_GUILD_PERMISSIONS, BankPermissions);
    const TArray<uint8> BankList{
        0,0,0,0,0,0,0,0, 0, 0,0,0,0, 1, 2, 'A',0, 'a',0, 'B',0, 'b',0, 0
    };
    Packets.HandlePacket(WowOpcode::SMSG_GUILD_BANK_LIST, BankList);
    if (!TestTrue(TEXT("The bank opens with one visible and one private tab"),
        Packets.GuildBankTabLoaded[0] && Packets.CanViewGuildBankTab(0) && !Packets.CanViewGuildBankTab(1))) return false;

    auto& BankChest = Packets.GuildBankItems[0].FindOrAdd(0);
    BankChest.ItemId = 29012;
    BankChest.Count = 1;
    BankChest.Enchantment = 3832; // +10 All Stats.
    BankChest.SocketEnchants[0] = 2734;
    BankChest.SocketEnchants[1] = 2764;
    BankChest.SocketEnchants[2] = 2725;
    auto& SuffixItem = Packets.ItemTemplates.FindOrAdd(14948);
    SuffixItem.Id = 14948;
    SuffixItem.Name = TEXT("Bloodforged Chestpiece");
    auto& BankSuffix = Packets.GuildBankItems[0].FindOrAdd(1);
    BankSuffix.ItemId = SuffixItem.Id;
    BankSuffix.Count = 1;
    BankSuffix.RandomPropertyId = -7;
    BankSuffix.RandomPropertySeed = 81;
    auto& Healthstone = Packets.ItemTemplates.FindOrAdd(5512);
    Healthstone.Id = 5512;
    Healthstone.Name = TEXT("Minor Healthstone");
    Healthstone.Spells[0].Id = 6262;
    Healthstone.Spells[0].Charges = -3;
    auto& BankHealthstone = Packets.GuildBankItems[0].FindOrAdd(2);
    BankHealthstone.ItemId = Healthstone.Id;
    BankHealthstone.Count = 1;
    BankHealthstone.Charges = 2;

    TestTrue(TEXT("Guild bank links and hover preserve permanent enchant, socket order and random suffix"),
        Lua.ExecuteString(TEXT(R"LUA(
            local link = assert(GetGuildBankItemLink(1,1))
            assert(link:find('item:29012:3832:2734:2764:2725:0:0:0:70',1,true))
            ItemDataTip:SetGuildBankItem(1,1)
            assert(select(2,ItemDataTip:GetItem())==link)
            assert(ItemText('+10 All Stats')==1 and ItemText('+8 Intellect')==1 and
                ItemText('+8 Hit Rating')==1 and ItemText('+8 Strength')==1)
            local suffix = assert(GetGuildBankItemLink(1,2))
            assert(suffix:find('item:14948:0:0:0:0:0:-7:81:70',1,true))
            assert(suffix:find('[Bloodforged Chestpiece of the Bear]',1,true))
            ItemDataTip:SetGuildBankItem(1,2)
            assert(select(2,ItemDataTip:GetItem())==suffix and ItemText('Bloodforged Chestpiece of the Bear')==1)
            assert(ItemText('+81 Stamina')==1 and ItemText('+53 Strength')==1 and ItemText('$i')==0)
            assert(ItemText('No charges')==0)
        )LUA")));
    TestTrue(TEXT("Guild bank hover shows the current charges on a charge-bearing item"),
        Lua.ExecuteString(TEXT("ItemDataTip:SetGuildBankItem(1,3)")));
    const auto* ChargeTooltip = Frames.GetTooltipState(TooltipHandle);
    const bool bHasChargeLine = ChargeTooltip && ChargeTooltip->Lines.ContainsByPredicate([](const FTooltipLine& Line)
    {
        return Line.Text == TEXT("2 |4Charge:Charges;");
    });
    TestTrue(TEXT("Tooltip charge line uses the bank instance count"), bHasChargeLine);
    BankHealthstone.Charges = 0;
    TestTrue(TEXT("An exhausted charge-bearing item displays No charges"),
        Lua.ExecuteString(TEXT("ItemDataTip:SetGuildBankItem(1,3); assert(ItemText('No charges')==1)")));

    Packets.ItemTemplates.FindChecked(29012).MaxDurability = 120;
    TestTrue(TEXT("Chat and full hyperlinks preserve visible instance properties and the original render level"),
        Lua.ExecuteString(TEXT(R"LUA(
            local full = assert(GetGuildBankItemLink(1,1))
            local payload = assert(full:match("|H(item:[^|]+)|h"))
            ItemDataTip:SetHyperlink(payload)
            assert(select(2,ItemDataTip:GetItem())==full)
            assert(ItemText('+10 All Stats')==1 and ItemText('+8 Intellect')==1 and
                ItemText('+8 Hit Rating')==1 and ItemText('+8 Strength')==1)
            assert(ItemText('Durability')==0 and ItemText('charges')==0)
            local suffix = assert(GetGuildBankItemLink(1,2))
            local olderLevel = suffix:gsub(':81:70|h', ':81:55|h')
            ItemDataTip:SetHyperlink(olderLevel)
            assert(select(2,ItemDataTip:GetItem())==olderLevel and ItemText('Bloodforged Chestpiece of the Bear')==1)
            assert(ItemText('+81 Stamina')==1 and ItemText('+53 Strength')==1 and ItemText('$i')==0)
            ItemDataTip:SetHyperlink(assert(GetGuildBankItemLink(1,3)))
            assert(ItemText('No charges')==0 and ItemText('Charge:Charges;')==0)
        )LUA")));

    const auto* Gem = Dbc.ItemUi().Enchant(2734);
    const auto* GemModel = Gem ? Dbc.ItemUi().ItemModel(Gem->Gem) : nullptr;
    const auto* GemDisplay = GemModel ? Dbc.ItemDisplayInfo().GetById(GemModel->DisplayId) : nullptr;
    TestTrue(TEXT("Gem icon comes from the original client display without a cached item template"),
        Gem && GemDisplay && !GemDisplay->Icon1.IsEmpty() && !Packets.ItemTemplates.Contains(Gem->Gem) &&
        Lua.ExecuteString(TEXT("ItemDataTip:SetHyperlink(assert(GetGuildBankItemLink(1,1)))")) &&
        Frames.GetTooltipState(TooltipHandle)->Lines.ContainsByPredicate([GemDisplay](const FTooltipLine& Line)
        {
            return Line.Text.Contains(GemDisplay->Icon1) && Line.Text.Contains(TEXT("+8 Intellect"));
        }));

    TestTrue(TEXT("Legacy links still show the base item and invalid full links apply no partial properties"),
        Lua.ExecuteString(TEXT(R"LUA(
            local invalidOrLegacy = {
                '29012', 'item:29012', 'item:29012:0', 'item:29012:3832:2734:2764',
                'item:29012:3832:2734:2764:2725:0:garbage:0:70',
                'item:29012:3832:2734:2764:2725:0:0:0:70:0',
                'item:29012:4294971128:2734:2764:2725:0:0:0:70',
                'item:29012:3832:2734:2764:2725:0:-6:0:70',
            }
            for _, link in ipairs(invalidOrLegacy) do
                ItemDataTip:SetHyperlink(link)
                assert(ItemDataTip:IsVisible() and ItemDataTip:GetItem()=='Warbringer Chestguard', link)
                assert(ItemText('+10 All Stats')==0 and ItemText('+8 Intellect')==0 and ItemText('Durability')==0, link)
                assert(ItemText('Yellow Socket')==2 and ItemText('Red Socket')==1, link)
            end
        )LUA")));

    Packets.PlayerNameCache.Add(12, TEXT("Treasurer"));
    Packets.GuildBankTransactions[0].Add({12, 29012, 7, 7200, 3, 1});
    Packets.GuildBankTransactions[1].Add({12, 29012, 7, 7200, 3, 0});
    Packets.GuildBankTransactions[FWowPacketHandler::GuildBankMoneyLog].Add({12, 123, 0, 10, 4, 0});
    TestTrue(TEXT("FrameXML journal APIs expose visible, one-based transactions and protect the private tab"),
        Lua.ExecuteString(TEXT(R"LUA(
            assert(GetNumGuildBankTransactions(1)==1 and GetNumGuildBankTransactions(2)==0)
            assert(GetNumGuildBankMoneyTransactions()==1 and GetGuildBankTransaction(2,1)==nil)
            local kind, name, link, count, source, destination, year, month, day, hour = GetGuildBankTransaction(1,1)
            assert(kind=='move' and name=='Treasurer' and link:find('item:29012:',1,true))
            assert(count==7 and source==1 and destination==2 and year==0 and month==0 and day==0 and hour==2)
            local action, actor, copper = GetGuildBankMoneyTransaction(1)
            assert(action=='deposit' and actor=='Treasurer' and copper==123)
        )LUA")));
    Packets.CloseGuildBank();
    TestTrue(TEXT("Closing the bank clears log and item access"),
        Lua.ExecuteString(TEXT(R"LUA(
            assert(GetNumGuildBankTransactions(1)==0 and GetNumGuildBankMoneyTransactions()==0)
            assert(GetGuildBankItemLink(1,1)==nil)
            ItemDataTip:SetGuildBankItem(1,1)
            assert(not ItemDataTip:IsShown())
        )LUA")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowGuildBankLogRefreshTest, "WowUnreal.Hud.GuildBankLogRefresh",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowGuildBankLogRefreshTest::RunTest(const FString&)
{
    FWowLuaVM Lua;
    if (!Lua.Initialize()) return false;
    FWowFrameManager Frames;
    FWowEventSystem Events;
    FWowLuaContext Context;
    const TStrongObjectPtr<UCanvasPanel> Canvas(NewObject<UCanvasPanel>());
    const TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    Connection->State = EWowSessionState::WorldInGame;
    auto& Packets = Connection->PacketHandler;
    auto& Entities = Packets.EntityManager;
    Context.ConnectionManager = Connection.Get();
    Context.EntityManager = &Entities;
    Context.FrameManager = &Frames;
    Context.EventSystem = &Events;
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT { Packets.OnSendPacket.Unbind(); WowLuaApi::ClearContext(Lua.GetState()); };
    Events.SetLuaVM(&Lua);
    Events.SetFrameManager(&Frames);
    Frames.SetEventSystem(&Events);
    Frames.Initialize(Canvas.Get());
    Events.CreateFrameObject(Frames.FindFrame(TEXT("UIParent")), TEXT("UIParent"));

    // Install the real bank event hooks without loading the bank's visual assets.
    if (!TestTrue(TEXT("Create guild bank event fixture"), Lua.ExecuteString(TEXT(R"LUA(
        GuildBankFrame = CreateFrame('Frame', 'GuildBankFrame', UIParent)
        GuildBankFrame.mode = 'bank'
        GuildBankFrame:SetScript('OnEvent', function() end)
        GuildBankFrame:RegisterEvent('GUILDBANK_UPDATE_TABS')
        GuildBankFrame:RegisterEvent('GUILDBANKLOG_UPDATE')
        UISpecialFrames = {}
        GuildBankFrameDepositButton = { Disable=function() end }
        GuildBankFrameWithdrawButton = { Disable=function() end }
        GuildBankFrameTab4 = { Hide=function() end }
        MAX_GUILDBANK_TABS = 6
        NUM_SLOTS_PER_GUILDBANK_GROUP = 1
        MAX_GUILDBANK_SLOTS_PER_TAB = 1
        GuildBankColumn1Button1 = CreateFrame('Button', 'GuildBankColumn1Button1', GuildBankFrame)
    )LUA")))) return false;
    WowLuaApi::InstallGuildBankPanel(Lua);

    TArray<uint8> Requests;
    Packets.OnSendPacket.BindLambda([&Requests](uint32 Opcode, const TArray<uint8>& Payload)
    {
        if (Opcode == WowOpcode::MSG_GUILD_BANK_LOG_QUERY && Payload.Num() == 1) Requests.Add(Payload[0]);
    });
    Entities.LocalPlayerGuid = 1;
    auto& Player = Entities.PromoteToTyped(1, WowTypeMask::PLAYER | WowTypeMask::UNIT);
    Player.SetField(PlayerField::GUILD_ID, 42);
    Player.SetField(PlayerField::GUILD_RANK, 3);
    Packets.ActivateGuildBank(0xF110000101000011);
    TArray<uint8> Permissions;
    Permissions.SetNumZeroed(61);
    Permissions[0] = 3;
    Permissions[12] = 2;
    Permissions[13] = Permissions[21] = 1;
    Packets.HandlePacket(WowOpcode::MSG_GUILD_PERMISSIONS, Permissions);
    Packets.HandlePacket(WowOpcode::SMSG_GUILD_BANK_LIST,
        {0,0,0,0,0,0,0,0, 0, 0,0,0,0, 1, 2, 'A',0, 'a',0, 'B',0, 'b',0, 0});
    WowLuaApi::UpdateGuildBank(Lua.GetState());

    TestTrue(TEXT("The visible second tab can request its item snapshot"), Packets.QueryGuildBankTab(1));
    TestTrue(TEXT("Switch the item log to the second tab"), Lua.ExecuteString(TEXT(
        "GuildBankFrame.mode='log'; SetCurrentGuildBankTab(2); QueryGuildBankLog(2)")));
    Packets.HandlePacket(WowOpcode::SMSG_GUILD_BANK_LIST, {0,0,0,0,0,0,0,0, 1, 0,0,0,0, 1, 0});
    Packets.HandlePacket(WowOpcode::MSG_GUILD_BANK_LOG_QUERY, {1, 0});
    WowLuaApi::UpdateGuildBank(Lua.GetState());
    TestTrue(TEXT("A full tab reply and a journal reply in one UI tick send one log request"),
        Requests == TArray<uint8>({1}));

    TestTrue(TEXT("An explicit refresh works with a current snapshot"), Lua.ExecuteString(TEXT("QueryGuildBankLog(2)")));
    const TArray<uint8> ItemDelta {
        0,0,0,0,0,0,0,0, 1, 0,0,0,0, 0,1, // Unchanged balance and one changed slot in tab two.
        0, 0x20,0x0A,0,0, 0,0,0,0, 0,0,0,0, 1,0,0,0, 0,0,0,0, 0,0
    };
    Packets.HandlePacket(WowOpcode::SMSG_GUILD_BANK_LIST, ItemDelta);
    WowLuaApi::UpdateGuildBank(Lua.GetState());
    TestTrue(TEXT("A slot delta waits for the in-flight log query"), Requests == TArray<uint8>({1,1}));
    Packets.HandlePacket(WowOpcode::MSG_GUILD_BANK_LOG_QUERY, {1, 0});
    WowLuaApi::UpdateGuildBank(Lua.GetState());
    TestTrue(TEXT("The older reply releases the refresh for the slot delta"), Requests == TArray<uint8>({1,1,1}));
    Packets.HandlePacket(WowOpcode::MSG_GUILD_BANK_LOG_QUERY, {1, 0});
    WowLuaApi::UpdateGuildBank(Lua.GetState());
    TestEqual(TEXT("An unchanged log response does not trigger a fourth request"), Requests.Num(), 3);

    TestTrue(TEXT("Switch to the money log"), Lua.ExecuteString(TEXT("GuildBankFrame.mode='moneylog'; QueryGuildBankLog(7)")));
    Packets.HandlePacket(WowOpcode::SMSG_GUILD_EVENT, {17,1,'6','4',0});
    TestEqual(TEXT("A truncated balance is ignored"), Packets.GuildBankMoney, uint64(0));
    // Guild::HandleMemberDepositMoney broadcasts all eight bytes, high byte first.
    constexpr char HexBalance[] = "0000000000000064";
    TArray<uint8> BalanceEvent{17,1};
    BalanceEvent.Append(reinterpret_cast<const uint8*>(HexBalance), sizeof(HexBalance));
    Packets.HandlePacket(WowOpcode::SMSG_GUILD_EVENT, BalanceEvent);
    TestEqual(TEXT("The valid balance event carries 100 copper"), Packets.GuildBankMoney, uint64(100));
    Packets.HandlePacket(WowOpcode::MSG_GUILD_BANK_LOG_QUERY, {6, 0});
    WowLuaApi::UpdateGuildBank(Lua.GetState());
    TestTrue(TEXT("A balance change and an older reply in one UI tick refresh the money log once"),
        Requests == TArray<uint8>({1,1,1,6,6}));
    Packets.HandlePacket(WowOpcode::MSG_GUILD_BANK_LOG_QUERY, {6, 0});
    WowLuaApi::UpdateGuildBank(Lua.GetState());
    TestEqual(TEXT("The refreshed money log does not query again"), Requests.Num(), 5);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowGuildBankAdministrationTest, "WowUnreal.Hud.GuildBankAdministration",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowGuildBankAdministrationTest::RunTest(const FString&)
{
    FWowLuaVM Lua;
    if (!Lua.Initialize()) return false;
    FWowFrameManager Frames;
    FWowEventSystem Events;
    FWowLuaContext Context;
    const TStrongObjectPtr<UCanvasPanel> Canvas(NewObject<UCanvasPanel>());
    const TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    Connection->State = EWowSessionState::WorldInGame;
    Connection->WorldSocket = MakeShared<FWowWorldSocket, ESPMode::ThreadSafe>();
    auto& Packets = Connection->PacketHandler;
    Context.ConnectionManager = Connection.Get();
    Context.EntityManager = &Packets.EntityManager;
    Context.EventSystem = &Events;
    Context.FrameManager = &Frames;
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT { Packets.OnSendPacket.Unbind(); WowLuaApi::ClearContext(Lua.GetState()); };
    Events.SetLuaVM(&Lua);
    Events.SetFrameManager(&Frames);
    Frames.SetEventSystem(&Events);
    Frames.Initialize(Canvas.Get());
    Events.CreateFrameObject(Frames.FindFrame(TEXT("UIParent")), TEXT("UIParent"));
    if (!TestTrue(TEXT("Register a bank note listener"), Lua.ExecuteString(TEXT(R"LUA(
        BankTextEvents = {}
        BankTextListener = CreateFrame('Frame', 'BankTextListener', UIParent)
        BankTextListener:RegisterEvent('GUILDBANK_UPDATE_TEXT')
        BankTextListener:SetScript('OnEvent', function(self, event, tab) tinsert(BankTextEvents, tab) end)
    )LUA")))) return false;

    TArray<TPair<uint32, TArray<uint8>>> Requests;
    Packets.OnSendPacket.BindLambda([&](uint32 Op, const TArray<uint8>& Data) { Requests.Emplace(Op, Data); });
    Packets.EntityManager.LocalPlayerGuid = 1;
    auto& Player = Packets.EntityManager.PromoteToTyped(1, WowTypeMask::PLAYER | WowTypeMask::UNIT);
    Player.SetField(PlayerField::GUILD_ID, 42);
    constexpr uint64 Vault = 0xF110000101000011;
    TArray<uint8> Permissions;
    Permissions.SetNumZeroed(61);
    Permissions[0] = 3;
    Permissions[12] = 2;
    Permissions[13] = 1; // Read only.
    Permissions[21] = 5; // Read and update text.
    const TArray<uint8> BankList{
        0,0xE1,0xF5,5,0,0,0,0, 0, 0,0,0,0, 1, 2, 'A',0, 'a',0, 'B',0, 'b',0, 0
    };
    Player.SetField(PlayerField::GUILD_RANK, 3);
    Packets.ActivateGuildBank(Vault);
    Packets.HandlePacket(WowOpcode::MSG_GUILD_PERMISSIONS, Permissions);
    Packets.HandlePacket(WowOpcode::SMSG_GUILD_BANK_LIST, BankList);
    WowLuaApi::UpdateGuildBank(Lua.GetState());

    Requests.Reset();
    TestTrue(TEXT("The read-only tab can obtain its note while the second tab can edit"), Lua.ExecuteString(TEXT(R"LUA(
        assert(not CanEditGuildTabInfo(1) and CanEditGuildTabInfo(2) and GetGuildBankText(1)==nil)
        SetCurrentGuildBankTab(3)
        assert(GetCurrentGuildBankTab()==1 and not WowCanBuyGuildBankTab())
        assert(not SetGuildBankText(1, 'Denied') and not SetGuildBankText(2, ('x'):rep(501)))
        assert(not SetGuildBankText(2, 'A\000B'))
        QueryGuildBankText(1)
        assert(SetGuildBankText(2, ''))
    )LUA")) && Requests.Num() == 2 && Requests[0].Key == WowOpcode::MSG_QUERY_GUILD_BANK_TEXT
        && Requests[0].Value == TArray<uint8>({0}) && Requests[1].Key == WowOpcode::CMSG_SET_GUILD_BANK_TEXT
        && Requests[1].Value == TArray<uint8>({1, 0}));
    Packets.HandlePacket(WowOpcode::MSG_QUERY_GUILD_BANK_TEXT, {0, 'A', 0});
    Packets.HandlePacket(WowOpcode::MSG_QUERY_GUILD_BANK_TEXT, {1, 0});
    WowLuaApi::UpdateGuildBank(Lua.GetState());
    TestTrue(TEXT("Replies notify FrameXML with one-based tabs, including a confirmed empty note"), Lua.ExecuteString(TEXT(
        "assert(#BankTextEvents==2 and BankTextEvents[1]==1 and BankTextEvents[2]==2 "
        "and GetGuildBankText(1)=='A' and GetGuildBankText(2)=='')")));

    Packets.CloseGuildBank();
    WowLuaApi::UpdateGuildBank(Lua.GetState());
    Player.SetField(PlayerField::GUILD_RANK, 0);
    Player.SetField(PlayerField::COINAGE, 4999999);
    Permissions[0] = 0;
    Packets.ActivateGuildBank(Vault);
    Packets.HandlePacket(WowOpcode::MSG_GUILD_PERMISSIONS, Permissions);
    Packets.HandlePacket(WowOpcode::SMSG_GUILD_BANK_LIST, BankList);
    WowLuaApi::UpdateGuildBank(Lua.GetState());
    Requests.Reset();
    TestTrue(TEXT("The leader can select the next tab and choose its icon. Buying requires wallet funds"),
        Lua.ExecuteString(TEXT(R"LUA(
            SetCurrentGuildBankTab(3)
            assert(GetCurrentGuildBankTab()==3 and GetGuildBankTabCost()==5000000 and GetGuildBankMoney()>GetGuildBankTabCost())
            assert(not WowCanBuyGuildBankTab() and GetGuildBankText(1)==nil)
            BuyGuildBankTab()
            assert(GetNumMacroItemIcons()>=1 and type(GetMacroItemIconInfo(1))=='string')
            assert(GetMacroItemIconInfo(GetNumMacroItemIcons()+1)==nil)
            assert(not SetGuildBankTabInfo(2, 'Gems', 1.5) and not SetGuildBankTabInfo(2, ('x'):rep(17), 1))
            assert(SetGuildBankTabInfo(2, 'Gems', 1))
        )LUA")) && Requests.Num() == 1 && Requests[0].Key == WowOpcode::CMSG_GUILD_BANK_UPDATE_TAB
            && Requests[0].Value.IsValidIndex(8) && Requests[0].Value[8] == 1);
    Player.SetField(PlayerField::COINAGE, 5000000);
    Requests.Reset();
    TestTrue(TEXT("A valid confirmation sends one purchase and requests readback"),
        Lua.ExecuteString(TEXT("assert(WowCanBuyGuildBankTab()); BuyGuildBankTab(); BuyGuildBankTab()"))
        && Requests.Num() == 2 && Requests[0].Key == WowOpcode::CMSG_GUILD_BANK_BUY_TAB
        && Requests[0].Value.IsValidIndex(8) && Requests[0].Value[8] == 2
        && Requests[1].Key == WowOpcode::MSG_GUILD_PERMISSIONS);
    return true;
}
#endif
