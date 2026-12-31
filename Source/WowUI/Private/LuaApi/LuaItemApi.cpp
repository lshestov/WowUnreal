#include "LuaApiRegistry.h"
#include "WowConnectionManager.h"
#include "WowEntityManager.h"
#include "WowEventSystem.h"
#include "WowFrameManager.h"
#include "WowMacros.h"
#include "Formats/Dbc/DbcStore.h"
#include "Components/Image.h"
#include "Engine/Texture2D.h"

#if __has_include("lua.h")
extern "C" {
#include "lua.h"
#include "lauxlib.h"
}
namespace
{
constexpr int32 KeyringContainer = -2;

void RegisterItem(lua_State* L,const char* Name,lua_CFunction Function) { lua_pushcfunction(L,Function); lua_setglobal(L,Name); }
uint32 ItemId(lua_State* L,int32 Index)
{
    if(lua_isnumber(L,Index)) return uint32(FMath::Max(lua_tonumber(L,Index),0.0));
    FString Text=UTF8_TO_TCHAR(luaL_optstring(L,Index,""));
    int32 Start=Text.Find(TEXT("item:"));
    if(Start>=0) return FCString::Strtoui64(*Text.Mid(Start+5),nullptr,10);
    if(Text.IsNumeric()) return FCString::Strtoui64(*Text,nullptr,10);
    auto* C=WowLuaApi::GetContext(L); if(C && C->ConnectionManager) for(const auto& Pair:C->ConnectionManager->PacketHandler.ItemTemplates) if(Pair.Value.Name.Equals(Text,ESearchCase::IgnoreCase)) return Pair.Key;
    return 0;
}
const FWowItemTemplate* Template(FWowLuaContext* C,uint32 Id)
{
    if(!C || !C->ConnectionManager || !Id) return nullptr;
    C->ConnectionManager->RequestItemTemplate(Id);
    return C->ConnectionManager->PacketHandler.ItemTemplates.Find(Id);
}
int PushItemCooldown(lua_State* L, FWowLuaContext* Context, uint32 Id)
{
    const auto* Item = Template(Context, Id);
    const auto* Timer = Item ? Context->ConnectionManager->PacketHandler.GetActiveItemCooldown(Id) : nullptr;
    lua_pushnumber(L, Timer ? (Timer->bOnHold ? FPlatformTime::Seconds() : Timer->Start) : 0);
    lua_pushnumber(L, Timer ? Timer->Duration : 0);
    lua_pushinteger(L, !Item || (Timer && Timer->bOnHold) ? 0 : 1);
    return 3;
}
FString Icon(const FWowItemTemplate* T)
{
    if(T) if(const auto* Display=FDbcStore::Get().ItemDisplayInfo().GetById(T->DisplayId); Display && !Display->Icon1.IsEmpty())
        return TEXT("Interface\\Icons\\")+Display->Icon1;
    return TEXT("Interface\\Icons\\INV_Misc_QuestionMark");
}
constexpr uint16 CurrencySlotStart = PlayerField::BASE + 0x019C;
constexpr uint16 CurrencySlotCount = 32;

struct FCurrencyDisplayRow
{
    const FDbcStore::FCurrencyCategory* Header = nullptr;
    uint32 ItemId = 0;
    bool bExpanded = false;
    bool bUnused = false;
    bool bWatched = false;
};

uint64 KnownCurrencyMask(const FWowLuaContext* Context)
{
    const auto* Player = Context && Context->EntityManager ? Context->EntityManager->GetLocalPlayer() : nullptr;
    return Player ? Player->GetField64(PlayerField::BASE + 0x01E4) : 0;
}

FString CurrencyPreferenceKey(uint32 ItemId, bool bBackpack)
{
    return bBackpack ? FString::Printf(TEXT("currencyWatch%u"), ItemId)
        : FString::Printf(TEXT("currencyUnused%u"), ItemId);
}

using FCurrencyDisplayRows = TArray<FCurrencyDisplayRow, TInlineAllocator<40>>;

FCurrencyDisplayRows CurrencyDisplayRows(lua_State* L, bool bPrefetch = false)
{
    FCurrencyDisplayRows Rows;
    auto* Context = WowLuaApi::GetContext(L);
    const auto* Player = Context && Context->EntityManager ? Context->EntityManager->GetLocalPlayer() : nullptr;
    if (!Player) return Rows;
    const uint64 Known = Player->GetField64(PlayerField::BASE + 0x01E4);

    struct FKnownCurrency
    {
        const FDbcStore::FCurrency* Currency;
        const FWowItemTemplate* Item;
        bool bUnused;
        bool bWatched;
    };
    TArray<FKnownCurrency, TInlineAllocator<32>> KnownRows;
    const auto& Store = FDbcStore::Get();
    bool bAnyUnused = false;
    for (const auto& Currency : Store.Currencies())
    {
        const bool bKnown = (Known & (1ULL << (Currency.Bit - 1))) != 0;
        if (!bKnown && bAnyUnused) continue;
        const bool bUnused = WowLuaApi::GetUiPreference(L, CurrencyPreferenceKey(Currency.Item, false)) != 0;
        bAnyUnused |= bUnused;
        if (!bKnown) continue;
        const bool bWatched = WowLuaApi::GetUiPreference(L, CurrencyPreferenceKey(Currency.Item, true)) != 0;
        const auto* Item = Context->ConnectionManager
            ? Context->ConnectionManager->PacketHandler.ItemTemplates.Find(Currency.Item) : nullptr;
        if (bPrefetch && !Item) Item = Template(Context, Currency.Item);
        KnownRows.Add({&Currency, Item, bUnused, bWatched});
    }

    KnownRows.StableSort([](const FKnownCurrency& Left, const FKnownCurrency& Right)
    {
        const bool bLeftNamed = Left.Item && !Left.Item->Name.IsEmpty();
        const bool bRightNamed = Right.Item && !Right.Item->Name.IsEmpty();
        if (bLeftNamed != bRightNamed) return bLeftNamed;
        return bLeftNamed && Left.Item->Name.Compare(Right.Item->Name, ESearchCase::IgnoreCase) < 0;
    });

    const auto& Categories = Store.CurrencyCategories();
    for (int32 Index = 0; Index < Categories.Num(); ++Index)
    {
        const auto& Category = Categories[Index];
        // 12340 treats the last sorted category as the destination for unused currencies.
        const bool bUnusedCategory = Index == Categories.Num() - 1;
        const bool bHasNativeCurrency = KnownRows.ContainsByPredicate([&Category](const FKnownCurrency& Row)
        {
            return Row.Currency->Category == Category.Id;
        });
        if (!bHasNativeCurrency && !(bUnusedCategory && bAnyUnused)) continue;

        const bool bExpanded = !Context->CollapsedCurrencyCategories.Contains(Category.Id);
        Rows.Add({&Category, 0, bExpanded, bUnusedCategory, false});
        if (!bExpanded) continue;

        for (const auto& Row : KnownRows)
        {
            if (bUnusedCategory ? Row.bUnused : !Row.bUnused && Row.Currency->Category == Category.Id)
                Rows.Add({nullptr, Row.Currency->Item, false, Row.bUnused, Row.bWatched});
        }
    }
    return Rows;
}

uint32 BackpackCurrencyAt(lua_State* L, int32 Index)
{
    if (Index < 1) return 0;
    const uint64 Known = KnownCurrencyMask(WowLuaApi::GetContext(L));
    // The backpack follows CurrencyTypes.dbc record order, independently of the visible list.
    for (const auto& Currency : FDbcStore::Get().Currencies())
    {
        if ((Known & (1ULL << (Currency.Bit - 1))) &&
            WowLuaApi::GetUiPreference(L, CurrencyPreferenceKey(Currency.Item, true)) && --Index == 0)
            return Currency.Item;
    }
    return 0;
}

uint32 CurrencyAt(lua_State* L, int32 Index, bool bBackpack)
{
    if (Index < 1) return 0;
    if (bBackpack) return BackpackCurrencyAt(L, Index);
    const auto Rows = CurrencyDisplayRows(L);
    return Rows.IsValidIndex(Index - 1) ? Rows[Index - 1].ItemId : 0;
}

const FWowItemEntity* FindCurrencyInstance(const FWowLuaContext& Context, uint32 Id);

int32 CurrencyCount(FWowLuaContext* Context, uint32 Id)
{
    const auto* Player = Context && Context->EntityManager ? Context->EntityManager->GetLocalPlayer() : nullptr;
    if (!Player) return 0;
    if (Id == 43307 || Id == 43308)
        return Player->GetField(PlayerField::BASE + (Id == 43307 ? 0x046A : 0x0469));
    const auto* Item = FindCurrencyInstance(*Context, Id);
    return Item ? Item->GetStackCount() : 0;
}

int PushAbsentCurrency(lua_State* L, int Count)
{
    for (int Index = 0; Index < Count; ++Index) lua_pushnil(L);
    return Count;
}

int PushCurrencyInfo(lua_State* L, const FCurrencyDisplayRow& Row, bool bBackpack)
{
    auto* Context = WowLuaApi::GetContext(L);
    const auto* Item = Template(Context, Row.ItemId);
    if (bBackpack && !Item) return PushAbsentCurrency(L, 5);

    if (Row.Header)
        lua_pushstring(L, TCHAR_TO_UTF8(*Row.Header->Name));
    else if (Item && !Item->Name.IsEmpty())
        lua_pushstring(L, TCHAR_TO_UTF8(*Item->Name));
    else
        lua_pushnil(L);

    if (!bBackpack)
    {
        lua_pushboolean(L, Row.Header != nullptr);
        lua_pushboolean(L, Row.bExpanded);
        lua_pushboolean(L, Row.bUnused);
        lua_pushboolean(L, Row.bWatched);
    }
    lua_pushinteger(L, Row.ItemId ? CurrencyCount(Context, Row.ItemId) : 0);
    lua_pushinteger(L, Row.ItemId == 43307 ? 1 : Row.ItemId == 43308 ? 2 : 0);
    if (Item)
        lua_pushstring(L, TCHAR_TO_UTF8(*Icon(Item)));
    else
        lua_pushnil(L);
    lua_pushinteger(L, Row.ItemId);
    return bBackpack ? 5 : 9;
}

FColor QualityBytes(uint32 Value)
{
    // These bytes are part of the hyperlink protocol: approximating the RGB
    // floats makes strict server validation reject even a genuine item link.
    static const uint32 Colors[]={0xff9d9d9d,0xffffffff,0xff1eff00,0xff0070dd,0xffa335ee,0xffff8000,0xffe6cc80,0xffe6cc80};
    const uint32 C=Colors[FMath::Min<uint32>(Value,UE_ARRAY_COUNT(Colors)-1)];
    return FColor((C>>16)&255,(C>>8)&255,C&255,255);
}
FLinearColor Quality(uint32 Value)
{
    const FColor C=QualityBytes(Value);
    return FLinearColor(C.R/255.f,C.G/255.f,C.B/255.f,1.f);
}
FString ItemName(const FWowItemTemplate& Item, int32 RandomPropertyId)
{
    const auto* Property = FDbcStore::Get().ItemUi().RandomItemProperty(RandomPropertyId);
    return Property && !Property->Name.IsEmpty() ? Item.Name + TEXT(" ") + Property->Name : Item.Name;
}

FString Link(const FWowItemTemplate* T,uint32 Id, const FString& Attributes = TEXT("0:0:0:0:0:0:0:0"), int32 RandomPropertyId = 0)
{
    const FColor Color=QualityBytes(T?T->Quality:1);
    const FString Name = T ? ItemName(*T, RandomPropertyId) : FString::Printf(TEXT("Item %u"), Id);
    return FString::Printf(TEXT("|cff%02x%02x%02x|Hitem:%u:%s|h[%s]|h|r"),Color.R,Color.G,Color.B,Id,*Attributes,*Name);
}
const TCHAR* EquipType(uint32 Id)
{
    static const TCHAR* Names[]={TEXT(""),TEXT("INVTYPE_HEAD"),TEXT("INVTYPE_NECK"),TEXT("INVTYPE_SHOULDER"),TEXT("INVTYPE_BODY"),TEXT("INVTYPE_CHEST"),TEXT("INVTYPE_WAIST"),TEXT("INVTYPE_LEGS"),TEXT("INVTYPE_FEET"),TEXT("INVTYPE_WRIST"),TEXT("INVTYPE_HAND"),TEXT("INVTYPE_FINGER"),TEXT("INVTYPE_TRINKET"),TEXT("INVTYPE_WEAPON"),TEXT("INVTYPE_SHIELD"),TEXT("INVTYPE_RANGED"),TEXT("INVTYPE_CLOAK"),TEXT("INVTYPE_2HWEAPON"),TEXT("INVTYPE_BAG"),TEXT("INVTYPE_TABARD"),TEXT("INVTYPE_ROBE"),TEXT("INVTYPE_WEAPONMAINHAND"),TEXT("INVTYPE_WEAPONOFFHAND"),TEXT("INVTYPE_HOLDABLE"),TEXT("INVTYPE_AMMO"),TEXT("INVTYPE_THROWN"),TEXT("INVTYPE_RANGEDRIGHT"),TEXT("INVTYPE_QUIVER"),TEXT("INVTYPE_RELIC")};
    return Id<UE_ARRAY_COUNT(Names)?Names[Id]:TEXT("");
}
struct FItemInstanceLinkFields
{
    uint32 Enchant = 0;
    uint32 Gems[3] = {};
    int32 Property = 0;
    uint32 Seed = 0;
};

FItemInstanceLinkFields GetItemInstanceLinkFields(const FWowItemEntity& Item, const FWowItemTemplate* Info)
{
    if (Item.IsWrapped()) return {};

    FItemInstanceLinkFields Fields;
    constexpr uint32 PetitionFlag = 0x00002000u;
    if (!Info || !(Info->Flags & PetitionFlag))
    {
        Fields.Enchant = Item.GetEnchantmentId(0);
        for (int32 Socket = 0; Socket < UE_ARRAY_COUNT(Fields.Gems); ++Socket)
            Fields.Gems[Socket] = Item.GetEnchantmentId(2 + Socket);
    }
    Fields.Property = int32(Item.GetField(ItemField::RANDOM_PROPERTIES_ID));
    Fields.Seed = Item.GetField(ItemField::PROPERTY_SEED);
    return Fields;
}

FString DetailedItemLink(const FWowLuaContext* Context, const FWowItemTemplate* Info, uint32 Entry,
    const FItemInstanceLinkFields& Fields)
{
    const auto* Player = Context && Context->EntityManager ? Context->EntityManager->GetLocalPlayer() : nullptr;
    const int32 Level = Player ? Player->GetLevel() : 0;
    return Link(Info, Entry, FString::Printf(TEXT("%u:%u:%u:%u:0:%d:%u:%d"),
        Fields.Enchant, Fields.Gems[0], Fields.Gems[1], Fields.Gems[2], Fields.Property, Fields.Seed, Level), Fields.Property);
}

FString InstanceItemLink(const FWowLuaContext* Context, const FWowItemEntity& Item, const FWowItemTemplate* Info)
{
    return DetailedItemLink(Context, Info, Item.Entry, GetItemInstanceLinkFields(Item, Info));
}

uint64 InventoryGuid(FWowLuaContext* C,int32 Slot)
{
    auto* P=C && C->EntityManager?C->EntityManager->GetLocalPlayer():nullptr;
    if(!P) return 0;
    return Slot>=1 && Slot<=150?P->GetField64(PlayerField::INV_SLOT_HEAD+(Slot-1)*2):0;
}
int32 Slots(FWowLuaContext* C,int32 Bag)
{
    if(Bag==0) return 16;
    if(Bag==-1) return 28;
    auto* P=C && C->EntityManager?C->EntityManager->GetLocalPlayer():nullptr;
    if(!P) return 0;
    if (Bag == KeyringContainer) return PlayerField::KEYRING_SLOT_COUNT;
    uint64 Guid=Bag>=1 && Bag<=4?P->GetBagGuid(Bag):Bag>=5 && Bag<=11?P->GetBankBagGuid(Bag-5):0;
    const auto* Container=C->EntityManager->FindContainer(Guid);
    return Container?FMath::Clamp(Container->GetNumSlots(),0,36):0;
}
FWowItemEntity* BagItem(FWowLuaContext* C,int32 Bag,int32 Slot)
{
    auto* P=C && C->EntityManager?C->EntityManager->GetLocalPlayer():nullptr;
    if(!P || Slot<1 || Slot>Slots(C,Bag)) return nullptr;
    uint64 Guid=0;
    if(Bag==0) Guid=P->GetBackpackItemGuid(Slot-1);
    else if(Bag==-1) Guid=P->GetBankItemGuid(Slot-1);
    else if (Bag == KeyringContainer) Guid = P->GetKeyringItemGuid(uint8(Slot - 1));
    else
    {
        uint64 BagGuid=Bag<=4?P->GetBagGuid(Bag):P->GetBankBagGuid(Bag-5);
        if(const auto* Container=C->EntityManager->FindContainer(BagGuid)) Guid=Container->GetItemGuidAtSlot(Slot-1);
    }
    return C->EntityManager->FindItem(Guid);
}
FWowItemEntity* Equipped(FWowLuaContext* C,int32 Slot);

bool Position(FWowLuaContext* C,int32 Bag,int32 Slot,uint8& WireBag,uint8& WireSlot);

struct FQuestSpecialItem
{
    const FWowItemEntity* Instance = nullptr;
    const FWowItemTemplate* Data = nullptr;
    uint8 Bag = 255;
    uint8 Slot = 0;
};

FQuestSpecialItem FindQuestSpecialItem(FWowLuaContext* Context, double QuestIndex)
{
    if (!Context || !Context->ConnectionManager || !Context->EntityManager) return {};
    const auto* Player = Context->EntityManager->GetLocalPlayer();
    const auto& Packets = Context->ConnectionManager->PacketHandler;
    if (!Player || !(QuestIndex >= 1 && QuestIndex < 51.0)) return {};

    const uint32 QuestId = WowLuaApi::QuestJournalId(Context, static_cast<int32>(QuestIndex));
    if (!QuestId) return {};
    Context->ConnectionManager->RequestQuestTemplate(QuestId);
    const auto* Quest = Packets.QuestTemplates.Find(QuestId);
    if (!Quest) return {};

    const auto FindCarriedItem = [&](uint32 ItemId) -> FQuestSpecialItem
    {
        if (!ItemId) return {};
        const auto Matches = [Player, ItemId](const FWowItemEntity* Item)
        {
            return Item && Item->Entry == ItemId && Item->GetOwnerGuid() == Player->Guid &&
                (!Item->GetMaxDurability() || Item->GetDurability());
        };
        const auto Resolve = [Context, ItemId](const FWowItemEntity* Item, int32 Bag, int32 Slot) -> FQuestSpecialItem
        {
            const auto* Data = Template(Context, ItemId);
            if (!Data || !Data->UseSpellId) return {};
            FQuestSpecialItem Result{Item, Data, 255, uint8(Slot - 1)};
            if (Bag != 255 && !Position(Context, Bag, Slot, Result.Bag, Result.Slot)) return {};
            return Result;
        };
        for (int32 Bag = 0; Bag <= 4; ++Bag)
        {
            const int32 Count = Slots(Context, Bag);
            for (int32 Slot = 1; Slot <= Count; ++Slot)
                if (const auto* Item = BagItem(Context, Bag, Slot); Matches(Item)) return Resolve(Item, Bag, Slot);
        }
        for (int32 Slot = 1; Slot <= 19; ++Slot)
            if (const auto* Item = Equipped(Context, Slot); Matches(Item)) return Resolve(Item, 255, Slot);
        return {};
    };

    if (const auto Item = FindCarriedItem(Quest->SourceItemId); Item.Instance) return Item;
    if (Quest->Flags & FWowQuestTemplate::DisplayItemInTrackerFlag)
        for (const uint32 ItemId : Quest->ObjectiveSourceItemId)
            if (const auto Item = FindCarriedItem(ItemId); Item.Instance) return Item;
    return {};
}

int QuestSpecialItemInfo(lua_State* L)
{
    auto* Context = WowLuaApi::GetContext(L);
    const auto Item = FindQuestSpecialItem(Context, luaL_checknumber(L, 1));
    if (!Item.Instance) return 0;
    lua_pushstring(L, TCHAR_TO_UTF8(*InstanceItemLink(Context, *Item.Instance, Item.Data)));
    lua_pushstring(L, TCHAR_TO_UTF8(*Icon(Item.Data)));
    int32 Charges = 0;
    for (int32 Slot = 0; Slot < UE_ARRAY_COUNT(Item.Data->Spells); ++Slot)
    {
        const auto& Spell = Item.Data->Spells[Slot];
        if (Spell.Id && Spell.Trigger == 0)
        {
            Charges = static_cast<int32>(Item.Instance->GetSpellCharges(Slot));
            break;
        }
    }
    lua_pushinteger(L, Charges);
    return 3;
}

int QuestSpecialItemCooldown(lua_State* L)
{
    auto* Context = WowLuaApi::GetContext(L);
    const auto Item = FindQuestSpecialItem(Context, luaL_checknumber(L, 1));
    return Item.Instance ? PushItemCooldown(L, Context, Item.Instance->Entry) : 0;
}

int QuestSpecialItemRange(lua_State* L)
{
    const auto Item = FindQuestSpecialItem(WowLuaApi::GetContext(L), luaL_checknumber(L, 1));
    if (!Item.Instance) { lua_pushnil(L); return 1; }
    return WowLuaApi::PushItemUseRange(L, Item.Data->UseSpellId, 2);
}

int UseQuestSpecialItem(lua_State* L)
{
    auto* Context = WowLuaApi::GetContext(L);
    const auto Item = FindQuestSpecialItem(Context, luaL_checknumber(L, 1));
    // A tracker click uses the carried instance directly, even with a merchant open.
    if (Item.Instance) Context->ConnectionManager->SendUseItem(Item.Bag, Item.Slot, Item.Instance->Guid, Item.Data->UseSpellId);
    return 0;
}

FWowItemEntity* PurchaseItem(lua_State* L,FWowLuaContext* C,int32 EquippedArgument)
{
    const int32 Bag=luaL_checkinteger(L,1),Slot=luaL_checkinteger(L,2);
    return lua_toboolean(L,EquippedArgument)?Equipped(C,Slot):BagItem(C,Bag,Slot);
}
const FWowItemRefundInfo* RefundInfo(FWowLuaContext* C,FWowItemEntity* Item)
{
    if(!Item || !C || !C->ConnectionManager || !(Item->GetField(ItemField::FLAGS)&0x1000)) return nullptr;
    C->ConnectionManager->RequestItemRefundInfo(Item->Guid);
    for(int32 I:{0,2,3,6}) if(Item->GetField(ItemField::ENCHANTMENT_1_1+I*3)) return nullptr;
    const auto& H=C->ConnectionManager->PacketHandler;
    return H.ItemRefundSeconds(Item->Guid)>0?H.ItemRefunds.Find(Item->Guid):nullptr;
}
uint32 EquippedAmmoId(const FWowLuaContext* Context)
{
    const auto* Player = Context && Context->EntityManager ? Context->EntityManager->GetLocalPlayer() : nullptr;
    return Player ? Player->GetField(PlayerField::AMMO_ID) : 0;
}

FWowItemEntity* Equipped(FWowLuaContext* C,int32 Slot)
{
    if (Slot == 0)
    {
        if (const uint32 Ammo = EquippedAmmoId(C))
            for (const auto* Item : C->EntityManager->GetInventoryItems(false, false))
                if (Item->Entry == Ammo && Item->GetStackCount() > 0) return C->EntityManager->FindItem(Item->Guid);
        return nullptr;
    }
    return C && C->EntityManager ? C->EntityManager->FindItem(InventoryGuid(C, Slot)) : nullptr;
}

int GetWeaponEnchantInfo(lua_State* L)
{
    auto* Context = WowLuaApi::GetContext(L);
    constexpr int32 EnchantSlot = ItemField::TEMP_ENCHANTMENT_SLOT;
    for (const uint8 WeaponSlot : {PlayerField::EQUIPMENT_SLOT_MAINHAND, PlayerField::EQUIPMENT_SLOT_OFFHAND})
    {
        const auto* Item = Equipped(Context, WeaponSlot + 1);
        if (!Item || !Item->GetEnchantmentId(EnchantSlot))
        {
            lua_pushnil(L);
            lua_pushnil(L);
            lua_pushnil(L);
            continue;
        }

        lua_pushnumber(L, 1);
        if (Item->GetEnchantmentDuration(EnchantSlot))
            lua_pushnumber(L, Context->EntityManager->GetItemEnchantMillisecondsLeft(Item->Guid, EnchantSlot));
        else
            lua_pushnil(L);
        lua_pushnumber(L, Item->GetEnchantmentCharges(EnchantSlot));
    }
    return 6;
}

int CancelItemTempEnchantment(lua_State* L)
{
    auto* Context = WowLuaApi::GetContext(L);
    if (!Context || !Context->EntityManager || !Context->EntityManager->GetLocalPlayer()) return 0;
    const double Hand = lua_tonumber(L, 1);
    if (!(Hand >= 1 && Hand < 3)) return luaL_error(L, "Usage: CancelItemTempEnchantment(slot)");
    const uint32 WeaponSlot = static_cast<uint32>(Hand) - 1 + PlayerField::EQUIPMENT_SLOT_MAINHAND;
    if (Context->ConnectionManager) Context->ConnectionManager->PacketHandler.CancelTempEnchantment(WeaponSlot);
    return 0;
}

FWowItemEntity* UnitEquipped(lua_State* L,int32 UnitIndex,int32 Slot)
{
    auto* C=WowLuaApi::GetContext(L); if(!C || !C->EntityManager) return nullptr;
    if(lua_isnumber(L,UnitIndex)) return Equipped(C,Slot); // Historical one-argument local query.
    const auto* U=WowLuaApi::ResolveUnitToken(L,UnitIndex); if(!U || !U->IsPlayer()) return nullptr;
    if(U->Guid==C->EntityManager->LocalPlayerGuid) return Equipped(C,Slot);
    auto* H=C->ConnectionManager?&C->ConnectionManager->PacketHandler:nullptr;
    return Slot != 0 && H && H->Inspect.Guid==U->Guid && H->Inspect.Ready?H->Inspect.Items.Find(Slot):nullptr;
}

int BagInfo(lua_State* L)
{
    auto* C=WowLuaApi::GetContext(L); auto* Item=BagItem(C,luaL_checkinteger(L,1),luaL_checkinteger(L,2));
    if(!Item) { lua_pushnil(L); return 1; }
    const auto* T=Template(C,Item->Entry);
    const auto* Held=C->ConnectionManager?C->ConnectionManager->GetCursorItem():nullptr;
    lua_pushstring(L,TCHAR_TO_UTF8(*Icon(T))); lua_pushinteger(L,FMath::Max(Item->GetStackCount(),1)); lua_pushboolean(L,(Held && Held->Guid==Item->Guid) || WowLuaApi::IsSocketingItemLocked(C, Item->Guid) || (C->ConnectionManager && (C->ConnectionManager->IsItemInOutgoingMail(Item->Guid) || C->ConnectionManager->IsItemInTrade(Item->Guid))));
    if(T) lua_pushinteger(L,T->Quality); else lua_pushnil(L);
    lua_pushboolean(L,!Item->IsWrapped() && (Item->HasLetterText() || (T && T->PageText)));
    lua_pushboolean(L,T && (T->Flags & FWowItemTemplate::HasLootFlag)); lua_pushstring(L,TCHAR_TO_UTF8(*InstanceItemLink(C,*Item,T))); return 7;
}
int BagLink(lua_State* L)
{
    auto* C=WowLuaApi::GetContext(L); auto* Item=BagItem(C,luaL_checkinteger(L,1),luaL_checkinteger(L,2));
    if(Item) lua_pushstring(L,TCHAR_TO_UTF8(*InstanceItemLink(C,*Item,Template(C,Item->Entry)))); else lua_pushnil(L); return 1;
}
int InventoryTexture(lua_State* L)
{
    auto* C=WowLuaApi::GetContext(L); const int32 Slot=luaL_checkinteger(L,lua_gettop(L)>=2?2:1);
    auto* Item=UnitEquipped(L,1,Slot);
    if(Item) lua_pushstring(L,TCHAR_TO_UTF8(*Icon(Template(C,Item->Entry)))); else lua_pushnil(L); return 1;
}
bool CanPlaceEquipmentInSlot(FWowLuaContext* Context, const FWowItemTemplate* Item, int32 Slot)
{
    static constexpr uint32 Masks[] = {0,1,2,4,8,16,32,64,128,256,512,3072,12288,98304,65536,131072,16384,
        98304,7864320,262144,16,32768,65536,65536,0,131072,131072,7864320,131072};
    return Item && Slot >= 0 && Slot < 23 && Item->InventoryType < UE_ARRAY_COUNT(Masks)
        && (Masks[Item->InventoryType] & (1u << Slot)) && WowLuaApi::CanUseItem(Context, *Item);
}
int InventoryItemsForSlot(lua_State* L)
{
    int32 Slot;
    if (lua_isnumber(L, 1)) Slot = lua_tointeger(L, 1) - 1;
    else
    {
        luaL_checktype(L, 1, LUA_TSTRING);
        lua_getglobal(L, "GetInventorySlotInfo");
        lua_pushvalue(L, 1);
        lua_call(L, 1, 1);
        Slot = lua_tointeger(L, -1) - 1;
        lua_pop(L, 1);
    }
    auto* Context = WowLuaApi::GetContext(L);
    if (Slot < -1 || Slot >= FWowEquipmentSet::SlotCount || !Context || !Context->ConnectionManager || !Context->EntityManager) return 0;
    if (lua_istable(L, 2)) lua_pushvalue(L, 2);
    else lua_newtable(L);
    const auto& Packets = Context->ConnectionManager->PacketHandler;
    for (const auto* Item : Context->EntityManager->GetInventoryItems(Packets.CurrentBankerGuid != 0))
    {
        const auto* T = Template(Context, Item->Entry);
        if (Slot == -1 ? (!T || T->Class != 6 || !WowLuaApi::CanUseItem(Context, *T)) : !CanPlaceEquipmentInSlot(Context, T, Slot)) continue;
        if (const auto Location = Packets.FindEquipmentSetItem(Item->Guid))
        {
            lua_pushinteger(L, Location->ToLuaLocation(true));
            lua_pushinteger(L, Item->Entry);
            lua_rawset(L, -3);
        }
    }
    return 1;
}
int PushItemGems(lua_State* L, const FWowItemEntity* Item)
{
    if (!Item) return 0;
    for (int32 Socket = 0; Socket < 3; ++Socket)
    {
        const auto* Enchant = FDbcStore::Get().ItemUi().Enchant(Item->GetField(ItemField::ENCHANTMENT_1_1 + (Socket + 2) * 3));
        if (Enchant && Enchant->Gem) lua_pushinteger(L, Enchant->Gem);
        else lua_pushnil(L);
    }
    return 3;
}
int PushItemDurability(lua_State* L, const FWowItemEntity* Item)
{
    if (!Item || !Item->GetField(ItemField::MAX_DURABILITY)) { lua_pushnil(L); return 1; }
    lua_pushinteger(L, Item->GetField(ItemField::DURABILITY));
    lua_pushinteger(L, Item->GetField(ItemField::MAX_DURABILITY));
    return 2;
}
int InventoryLink(lua_State* L)
{
    auto* C=WowLuaApi::GetContext(L); auto* Item=UnitEquipped(L,1,luaL_checkinteger(L,lua_gettop(L)>=2?2:1));
    if(Item) lua_pushstring(L,TCHAR_TO_UTF8(*InstanceItemLink(C,*Item,Template(C,Item->Entry)))); else lua_pushnil(L); return 1;
}
void Texture(lua_State* L,int32 Index,const FString& Path)
{
    auto* C=WowLuaApi::GetContext(L); if(!C || !C->FrameManager) return;
    FString Name;
    if(lua_istable(L,Index)) { lua_getfield(L,Index,"__name"); Name=UTF8_TO_TCHAR(lua_tostring(L,-1)?lua_tostring(L,-1):""); lua_pop(L,1); }
    else Name=UTF8_TO_TCHAR(luaL_optstring(L,Index,""));
    auto* Image=C->FrameManager->GetNamedTexture(Name); auto* Loaded=C->FrameManager->LoadUITexture(Path);
    if(Image && Loaded) { Image->SetBrushFromTexture(Loaded,false); Image->SetRenderOpacity(1); }
    if(lua_istable(L,Index)) { lua_pushstring(L,TCHAR_TO_UTF8(*Path)); lua_setfield(L,Index,"__texture"); }
}
int BagPortrait(lua_State* L)
{
    auto* C=WowLuaApi::GetContext(L); const int32 Bag=luaL_checkinteger(L,2);
    FString Path=TEXT("Interface\\Buttons\\Button-Backpack-Up");
    if(Bag>=1 && Bag<=4) if(auto* Item=Equipped(C,Bag+19)) Path=Icon(Template(C,Item->Entry));
    Texture(L,1,Path); return 0;
}
bool VisitFreeSlots(FWowLuaContext* Context, int32 Bag, TFunctionRef<void(int32)> Visit, uint32* Family = nullptr)
{
    const auto* Entities = Context ? Context->EntityManager : nullptr;
    const auto* Player = Entities ? Entities->GetLocalPlayer() : nullptr;
    const bool bBankOpen = Context && Context->ConnectionManager && Context->ConnectionManager->PacketHandler.CurrentBankerGuid;
    if (Player && (Bag == 0 || (Bag == -1 && bBankOpen)))
    {
        for (int32 Slot = 0; Slot < Slots(Context, Bag); ++Slot)
            if (!(Bag == 0 ? Player->GetBackpackItemGuid(Slot) : Player->GetBankItemGuid(Slot)))
                Visit(Slot + 1);
        if (Family) *Family = 0;
        return true;
    }
    if (Player && Bag >= 1 && (Bag <= 4 || (bBankOpen && Bag <= 11)))
    {
        const uint64 BagGuid = Bag <= 4 ? Player->GetBagGuid(Bag) : Player->GetBankBagGuid(Bag - 5);
        if (const auto* Container = Entities->FindContainer(BagGuid))
        {
            const int32 Count = FMath::Clamp(Container->GetNumSlots(), 0, 36);
            for (int32 Slot = 0; Slot < Count; ++Slot)
                if (!Container->GetItemGuidAtSlot(Slot))
                    Visit(Slot + 1);
            if (Family)
            {
                const auto* Info = Template(Context, Container->Entry);
                *Family = Info ? Info->BagFamily : 0;
            }
            return true;
        }
    }
    return false;
}
int CountFreeSlots(lua_State* L)
{
    const int32 Bag = luaL_checkinteger(L, 1);
    int32 Count = 0;
    uint32 Family = 0;
    const bool bValidBag = VisitFreeSlots(WowLuaApi::GetContext(L), Bag, [&](int32) { ++Count; }, &Family);
    lua_pushinteger(L, Count);
    if (!bValidBag) return 1;
    lua_pushinteger(L, Family);
    return 2;
}
int ListFreeSlots(lua_State* L)
{
    const int32 Bag = luaL_checkinteger(L, 1);
    if (lua_istable(L, 2)) lua_pushvalue(L, 2);
    else lua_newtable(L);

    int32 Index = 1;
    if (!VisitFreeSlots(WowLuaApi::GetContext(L), Bag, [&](int32 Slot) {
        lua_pushinteger(L, Index++);
        lua_pushinteger(L, Slot);
        lua_settable(L, -3);
    })) return 0;
    return 1;
}
bool Position(FWowLuaContext* C,int32 Bag,int32 Slot,uint8& WireBag,uint8& WireSlot)
{
    if(Slot<1 || Slot>Slots(C,Bag)) return false;
    if (Bag == KeyringContainer)
    {
        WireBag = 255;
        WireSlot = PlayerField::KEYRING_FIRST_SLOT + uint8(Slot - 1);
        return true;
    }
    WireBag=Bag==0 || Bag==-1?255:Bag<=4?Bag+18:Bag+62;
    WireSlot=Slot-1+(Bag==0?23:Bag==-1?39:0); return true;
}
bool IsGuildBankBagSlotLocked(const FWowLuaContext& Context, int32 Bag, int32 Slot)
{
    return Bag >= 0 && Bag <= 4 && Context.ConnectionManager->PacketHandler.IsGuildBankBagSlotLocked(uint8(Bag), uint8(Slot));
}
bool ItemTarget(lua_State* L,int32 Index,uint64& Target)
{
    Target=0; if(!lua_isstring(L,Index)) return true;
    const auto* Unit=WowLuaApi::ResolveUnitToken(L,Index); if(!Unit) return false; Target=Unit->Guid; return true;
}
void UseLocalItemSpell(FWowLuaContext& Context, const FWowItemEntity& Item)
{
    auto& Connection = *Context.ConnectionManager;
    using EConfirmation = UWowConnectionManager::EItemSpellConfirmation;
    const auto* Spell = FDbcStore::Get().Spells().GetById(Connection.GetPendingItemSpellId());
    if (!Spell || !Context.EntityManager || Item.GetOwnerGuid() != Context.EntityManager->LocalPlayerGuid || Item.GetStackCount() <= 0
        || Connection.IsItemInTrade(Item.Guid) || Connection.IsItemInOutgoingMail(Item.Guid)
        || WowLuaApi::IsSocketingItemLocked(&Context, Item.Guid)) return;
    Connection.SetItemSpellConfirmation(0, EConfirmation::None);
    {
        const auto& Enchants = FDbcStore::Get().ItemUi();
        const auto Prompt = [&](EConfirmation Kind, const TCHAR* Event, const TArray<FString>& Args)
        {
            if (Context.EventSystem)
            {
                Connection.SetItemSpellConfirmation(Item.Guid, Kind);
                Context.EventSystem->FireEvent(Event, Args);
            }
        };
        for (int32 Index = 0; Index < UE_ARRAY_COUNT(Spell->Effect); ++Index)
        {
            const uint32 Effect = Spell->Effect[Index];
            if (Effect != 53 && Effect != 54 && Effect != 156) continue; // Permanent, temporary and prismatic enchants.
            const auto* Enchant = Enchants.Enchant(Spell->EffectMiscValue[Index]);
            const auto* Info = Template(&Context, Item.Entry);
            if (!Info || Item.IsWrapped()) return;
            const uint32 Flags = Item.GetItemFlags();
            bool bBound = (Flags & 1u) != 0;
            for (int32 Slot = 0; Slot < 12 && !bBound; ++Slot)
                if (const auto* Applied = Enchants.Enchant(Item.GetEnchantmentId(Slot)); Applied && (Applied->Flags & 1u))
                    bBound = true;
            if (Enchant && (Enchant->Flags & 1u) && !bBound && Info->InventoryType)
                return Prompt(EConfirmation::Bind, TEXT("BIND_ENCHANT"), {});
            if ((Flags & 0x1000u) && Effect != 54)
                return Prompt(EConfirmation::Refund, TEXT("END_REFUND"), {TEXT("1")});
            if (bBound && (Flags & 0x0100u) && (Effect != 54 || (Enchant && (Enchant->Flags & 1u))))
                return Prompt(EConfirmation::Tradeability, TEXT("END_BOUND_TRADEABLE"), {TEXT("itemenchant")});
            const auto* Existing = Enchants.Enchant(Item.GetEnchantmentId(Effect == 53 ? 0 : 1));
            if (Existing && Enchant)
                return Prompt(EConfirmation::Replace, TEXT("REPLACE_ENCHANT"), {Existing->Name, Enchant->Name});
        }
    }
    Connection.TargetItemSpell(Item.Guid);
}

int Pickup(lua_State* L)
{
    auto* C=WowLuaApi::GetContext(L); if(!C || !C->ConnectionManager) return 0;
    const int32 Bag=luaL_checkinteger(L,1),Slot=luaL_checkinteger(L,2); uint8 B,S;
    if(!Position(C,Bag,Slot,B,S) || IsGuildBankBagSlotLocked(*C, Bag, Slot)) return 0;
    auto* Connection=C->ConnectionManager;
    if (Connection->HasPendingWorldItemSpell()) return 0;
    if (const auto* Item=BagItem(C,Bag,Slot); Item && WowLuaApi::IsSocketingItemLocked(C,Item->Guid)) return 0;
    if (WowLuaApi::PlaceGuildBankCursorInBag(C, Bag, Slot)) return 0;
    if(Connection->HasPendingItemSpell()) {if(const auto* Item=BagItem(C,Bag,Slot)) UseLocalItemSpell(*C, *Item); return 0;}
    if(Connection->IsRepairMode()) { if(auto* Item=BagItem(C,Bag,Slot)) Connection->SendRepairItems(Item->Guid); return 0; }
    if(Connection->GetCursorAmmo()) Connection->ClearCursorPayload();
    else if(Connection->HasCursorItemPayload() || Connection->HasCursorMerchantPayload()) Connection->PlaceCursorIntoContainerSlot(B,S);
    else if(auto* Item=BagItem(C,Bag,Slot)) Connection->PickupBagItemCursor(B,S,Item->Entry,InstanceItemLink(C,*Item,Template(C,Item->Entry)));
    return 0;
}
int PickupEquipment(lua_State* L)
{
    auto* C=WowLuaApi::GetContext(L); const int32 Slot=luaL_checkinteger(L,1);
    if(!C || !C->ConnectionManager || Slot<0 || Slot>23) return 0;
    uint32 BankCount = 0;
    if (WowLuaApi::GetGuildBankItemCursor(C, BankCount)) return 0;
    auto* Connection=C->ConnectionManager;
    if (Connection->HasPendingWorldItemSpell()) return 0;
    if (Slot == 0)
    {
        if (Connection->HasPendingItemSpell() || Connection->IsRepairMode()) return 0;
        if (const uint32 Held = Connection->GetCursorAmmo())
        {
            Connection->PacketHandler.SetAmmo(Held);
            Connection->ClearCursorPayload();
        }
        else if (const auto* HeldItem = Connection->GetCursorItem())
        {
            if (const auto* T = Template(C, HeldItem->Entry); T && T->Class == 6)
            {
                Connection->PacketHandler.SetAmmo(HeldItem->Entry);
                Connection->ClearCursorPayload();
            }
            else Connection->AutoEquipCursorItem();
        }
        else if (!Connection->HasCursorPayload())
        {
            if (const auto* Ammo = Equipped(C, 0))
            {
                Connection->PickupAmmoCursor(Ammo->Entry, InstanceItemLink(C, *Ammo, Template(C, Ammo->Entry)));
                Connection->PacketHandler.SetAmmo(0);
            }
        }
        return 0;
    }
    if (const auto* Item=Equipped(C,Slot); Item && WowLuaApi::IsSocketingItemLocked(C,Item->Guid)) return 0;
    if(Connection->HasPendingItemSpell()) {if(const auto* Item=Equipped(C,Slot)) UseLocalItemSpell(*C, *Item); return 0;}
    if(Connection->IsRepairMode()) { if(auto* Item=Equipped(C,Slot)) Connection->SendRepairItems(Item->Guid); return 0; }
    if(Connection->HasCursorItemPayload() || Connection->HasCursorMerchantPayload()) Connection->PlaceCursorIntoContainerSlot(255,Slot-1);
    else if(auto* Item=Equipped(C,Slot)) Connection->PickupInventoryItemCursor(Slot-1,Item->Entry,InstanceItemLink(C,*Item,Template(C,Item->Entry)));
    return 0;
}
int Use(lua_State* L)
{
    auto* C=WowLuaApi::GetContext(L); if(!C || !C->ConnectionManager) return 0;
    uint32 BankCount = 0;
    if (WowLuaApi::GetGuildBankItemCursor(C, BankCount)) return 0;
    if (C->ConnectionManager->HasPendingWorldItemSpell()) return 0;
    const int32 Bag=luaL_checkinteger(L,1),Slot=luaL_checkinteger(L,2); uint8 B,S;
    if(!Position(C,Bag,Slot,B,S) || IsGuildBankBagSlotLocked(*C, Bag, Slot)) return 0;
    auto* Item=BagItem(C,Bag,Slot); const auto* T=Item?Template(C,Item->Entry):nullptr;
    if((Bag==-1 || (Bag>=5 && Bag<=11)) && !C->ConnectionManager->PacketHandler.CurrentBankerGuid) return 0;
    if(Item && (WowLuaApi::IsSocketingItemLocked(C, Item->Guid) || C->ConnectionManager->IsItemInOutgoingMail(Item->Guid) || C->ConnectionManager->IsItemInTrade(Item->Guid))) return 0;
    if (Item && C->ConnectionManager->HasPendingItemSpell())
    {
        UseLocalItemSpell(*C, *Item);
        return 0;
    }
    if(Item && C->ConnectionManager->PacketHandler.CurrentTrade.bTradeOpen)
    {
        const auto& Trade=C->ConnectionManager->PacketHandler.CurrentTrade; if(Trade.PendingKind) return 0;
        int32 Index=0; while(Index<6 && Trade.LocalGuids[Index]) ++Index;
        if(Index<6) { C->ConnectionManager->PickupBagItemCursor(B,S,Item->Entry,InstanceItemLink(C,*Item,T)); C->ConnectionManager->ClickTradeItem(Index); }
        return 0;
    }
    if(Item && C->ConnectionManager->PacketHandler.CurrentMailboxGuid && C->ConnectionManager->PacketHandler.MailComposer.Showing)
    {
        const auto& Mail=C->ConnectionManager->PacketHandler.MailComposer; if(Mail.Sending || Mail.Pending.Index>=0 || Mail.LockIndex>=0) return 0;
        C->ConnectionManager->PickupBagItemCursor(B,S,Item->Entry,InstanceItemLink(C,*Item,T)); C->ConnectionManager->ClickOutgoingMailAttachment(-1); return 0;
    }
    if(Item && C->ConnectionManager->IsRepairMode()) { C->ConnectionManager->SendRepairItems(Item->Guid); return 0; }
    if(Item && C->ConnectionManager->PacketHandler.CurrentBankerGuid) { C->ConnectionManager->SendBankItem(B,S,Bag>=0 && Bag<=4); return 0; }
    if(Item && C->ConnectionManager->PacketHandler.Merchant.Open)
    {
        auto& H=C->ConnectionManager->PacketHandler;
        if(Item->GetField(ItemField::FLAGS)&0x1000) { C->ConnectionManager->RequestItemRefundInfo(Item->Guid); if(!H.ItemRefunds.Contains(Item->Guid) || H.PlayedTimeReceived<=0) return 0; }
        C->ConnectionManager->SendSellItem(H.Merchant.Guid,Item->Guid,0); return 0;
    }
    if (Item && C->ConnectionManager->PacketHandler.GuildBankOpen)
    {
        WowLuaApi::AutoDepositGuildBankBagItem(*C, *Item, Bag, Slot);
        return 0;
    }
    const bool bGift = Item && Item->IsWrapped();
    if (!bGift && Item && WowLuaApi::UsePetitionItem(C, Item->Guid, Item->Entry, T)) return 0;
    if (!bGift && Item && !T)
    {
        uint64 Target = 0;
        if (ItemTarget(L, 3, Target)) C->ConnectionManager->AwaitBagItemTemplate(B, S, Item->Guid, Target);
        return 0;
    }
    if (!bGift && T && T->StartQuest) C->ConnectionManager->SendItemQuestQuery(Item->Guid, T->StartQuest);
    else if (!bGift && T && (T->PageText || Item->HasLetterText())) C->ConnectionManager->SendReadItem(B, S, Item->Guid);
    else if (!bGift && T && T->Class == 6) C->ConnectionManager->PacketHandler.SetAmmo(Item->Entry);
    else if (!bGift && T && T->InventoryType) C->ConnectionManager->SendAutoEquipItem(B, S);
    else if (bGift || (T && (T->Flags & FWowItemTemplate::HasLootFlag)))
    {
        uint64 Target;
        if (!ItemTarget(L, 3, Target)) return 0;
        if (!bGift && !WowLuaApi::CanUseItem(C, *T))
        {
            if (auto* Events = C->EventSystem)
                Events->FireEvent(TEXT("UI_ERROR_MESSAGE"), {Events->ResolveText(TEXT("ERR_CANT_USE_ITEM"))});
            return 0;
        }
        C->ConnectionManager->SendOpenItem(B, S, Item->Guid);
    }
    else if(T && T->UseSpellId) {uint64 Target; if(ItemTarget(L,3,Target)) C->ConnectionManager->SendUseItem(B,S,Item->Guid,T->UseSpellId,Target);}
    return 0;
}
int Split(lua_State* L)
{
    auto* C=WowLuaApi::GetContext(L); if(!C || !C->ConnectionManager) return 0;
    uint32 BankCount = 0;
    if (WowLuaApi::GetGuildBankItemCursor(C, BankCount)) return 0;
    const int32 Bag=luaL_checkinteger(L,1),Slot=luaL_checkinteger(L,2),Count=luaL_checkinteger(L,3); uint8 B,S;
    auto* Item=BagItem(C,Bag,Slot);
    if(!Position(C,Bag,Slot,B,S) || IsGuildBankBagSlotLocked(*C, Bag, Slot) || !Item || Count<1 || Count>Item->GetStackCount()) return 0;
    C->ConnectionManager->PickupBagItemCursor(B,S,Item->Entry,InstanceItemLink(C,*Item,Template(C,Item->Entry)),Count==Item->GetStackCount()?0:Count); return 0;
}
int64 Handle(lua_State* L)
{
    lua_getfield(L,1,"__handle"); const int64 Value=lua_tointeger(L,-1); lua_pop(L,1); return Value;
}
const TCHAR* StatToken(uint32 Id)
{
    static const TCHAR* Names[]={TEXT("MANA"),TEXT("HEALTH"),TEXT(""),TEXT("AGILITY"),TEXT("STRENGTH"),TEXT("INTELLECT"),TEXT("SPIRIT"),TEXT("STAMINA"),TEXT(""),TEXT(""),TEXT(""),TEXT(""),
        TEXT("DEFENSE_SKILL_RATING"),TEXT("DODGE_RATING"),TEXT("PARRY_RATING"),TEXT("BLOCK_RATING"),TEXT("HIT_MELEE_RATING"),TEXT("HIT_RANGED_RATING"),TEXT("HIT_SPELL_RATING"),
        TEXT("CRIT_MELEE_RATING"),TEXT("CRIT_RANGED_RATING"),TEXT("CRIT_SPELL_RATING"),TEXT("HIT_TAKEN_MELEE_RATING"),TEXT("HIT_TAKEN_RANGED_RATING"),TEXT("HIT_TAKEN_SPELL_RATING"),
        TEXT("CRIT_TAKEN_MELEE_RATING"),TEXT("CRIT_TAKEN_RANGED_RATING"),TEXT("CRIT_TAKEN_SPELL_RATING"),TEXT("HASTE_MELEE_RATING"),TEXT("HASTE_RANGED_RATING"),TEXT("HASTE_SPELL_RATING"),
        TEXT("HIT_RATING"),TEXT("CRIT_RATING"),TEXT("HIT_TAKEN_RATING"),TEXT("CRIT_TAKEN_RATING"),TEXT("RESILIENCE_RATING"),TEXT("HASTE_RATING"),TEXT("EXPERTISE_RATING"),
        TEXT("ATTACK_POWER"),TEXT("RANGED_ATTACK_POWER"),TEXT("FERAL_ATTACK_POWER"),TEXT("SPELL_HEALING_DONE"),TEXT("SPELL_DAMAGE_DONE"),TEXT("MANA_REGENERATION"),
        TEXT("ARMOR_PENETRATION_RATING"),TEXT("SPELL_POWER"),TEXT("HEALTH_REGEN"),TEXT("SPELL_PENETRATION"),TEXT("BLOCK_VALUE")};
    return Id<UE_ARRAY_COUNT(Names)?Names[Id]:TEXT("");
}
FString StatKey(uint32 Id) { const TCHAR* Token=StatToken(Id); return *Token?FString::Printf(TEXT("ITEM_MOD_%s_SHORT"),Token):FString(); }
FString Localized(lua_State* L,const FString& Key,const FString& Fallback)
{
    lua_getglobal(L,TCHAR_TO_UTF8(*Key)); const FString Text=lua_isstring(L,-1)?UTF8_TO_TCHAR(lua_tostring(L,-1)):Fallback; lua_pop(L,1); return Text;
}
FString StatLabel(lua_State* L,const FString& Key)
{
    if(Key==TEXT("RESISTANCE0_NAME")) return Localized(L,Key,TEXT("Armor"));
    FString Fallback=Key; Fallback.RemoveFromStart(TEXT("ITEM_MOD_")); Fallback.RemoveFromEnd(TEXT("_SHORT"));
    return Localized(L,Key,Fallback.Replace(TEXT("_"),TEXT(" ")).ToLower());
}
TMap<FString,float> ItemStats(const FWowItemTemplate* T)
{
    TMap<FString,float> Values; if(!T) return Values;
    if(T->Armor) Values.Add(TEXT("RESISTANCE0_NAME"),T->Armor);
    for (int32 School = 0; School < UE_ARRAY_COUNT(T->Resistances); ++School)
        if (T->Resistances[School])
            Values.Add(FString::Printf(TEXT("RESISTANCE%d_NAME"), School + 1), T->Resistances[School]);
    if(T->DamageMax>0 && T->Delay) Values.Add(TEXT("ITEM_MOD_DAMAGE_PER_SECOND_SHORT"),(T->DamageMin+T->DamageMax)*500.f/T->Delay);
    for(const auto& Stat:T->Stats) { const auto Key=StatKey(Stat.Key); if(!Key.IsEmpty()) Values.FindOrAdd(Key)+=Stat.Value; }
    return Values;
}
TMap<FString,float> ItemDelta(const FWowItemTemplate* Incoming,const FWowItemTemplate* EquippedItem)
{
    auto Values=ItemStats(Incoming); for(const auto& Stat:ItemStats(EquippedItem)) Values.FindOrAdd(Stat.Key)-=Stat.Value; return Values;
}
int PushStats(lua_State* L,const TMap<FString,float>& Values,int32 OptionalTable)
{
    if(lua_istable(L,OptionalTable)) lua_pushvalue(L,OptionalTable); else lua_newtable(L);
    for(const auto& Stat:Values) if(!FMath::IsNearlyZero(Stat.Value)) { lua_pushnumber(L,Stat.Value); lua_setfield(L,-2,TCHAR_TO_UTF8(*Stat.Key)); }
    return 1;
}
enum class EItemTooltipView { Standard, Comparison, QuestPreview, SocketPreview, ProfessionPreview, Hyperlink };

FString ItemBinding(lua_State* L, const FWowItemTemplate& Data, const FWowItemEntity* Instance)
{
    const bool bBound = Instance && (Instance->GetItemFlags() & 1u);
    if (Data.Bonding == 4 || Data.Bonding == 5) return Localized(L,TEXT("ITEM_BIND_QUEST"),TEXT("Quest Item"));
    if (Data.Class == 10) return {}; // Currency items do not display binding.
    if ((Data.Flags & 0x08000000u) && (bBound || Data.Bonding))
        return bBound ? Localized(L,TEXT("ITEM_ACCOUNTBOUND"),TEXT("Account Bound")) : Localized(L,TEXT("ITEM_BIND_TO_ACCOUNT"),TEXT("Binds to account"));
    if (bBound) return Localized(L,TEXT("ITEM_SOULBOUND"),TEXT("Soulbound"));
    switch (Data.Bonding)
    {
    case 1: return Localized(L,TEXT("ITEM_BIND_ON_PICKUP"),TEXT("Binds when picked up"));
    case 2: return Localized(L,TEXT("ITEM_BIND_ON_EQUIP"),TEXT("Binds when equipped"));
    case 3: return Localized(L,TEXT("ITEM_BIND_ON_USE"),TEXT("Binds when used"));
    default: return {};
    }
}

FString ItemTooltipNumbers(lua_State* L, const TCHAR* Key, const TCHAR* Fallback, std::initializer_list<uint32> Values)
{
    FString Pattern = Localized(L,Key,Fallback);
    int32 Index = 1;
    for (uint32 Value : Values)
    {
        const FString Digits = FString::Printf(TEXT("%u"),Value);
        const FString Positional = FString::Printf(TEXT("%%%d$d"),Index++);
        if (Pattern.ReplaceInline(*Positional,*Digits) == 0)
        {
            const int32 Offset = Pattern.Find(TEXT("%d"));
            if (Offset != INDEX_NONE) Pattern = Pattern.Left(Offset) + Digits + Pattern.Mid(Offset + 2);
        }
    }
    return Pattern;
}

FString ItemTooltipText(lua_State* L, const TCHAR* Key, const TCHAR* Fallback, std::initializer_list<FString> Values)
{
    const FString Pattern = Localized(L, Key, Fallback);
    lua_getglobal(L, "format");
    if (!lua_isfunction(L, -1))
    {
        lua_pop(L, 1);
        return {};
    }
    lua_pushstring(L, TCHAR_TO_UTF8(*Pattern));
    for (const FString& Value : Values) lua_pushstring(L, TCHAR_TO_UTF8(*Value));
    const int32 Result = lua_pcall(L, 1 + int32(Values.size()), 1, 0);
    const FString Text = Result == 0 && lua_isstring(L, -1) ? UTF8_TO_TCHAR(lua_tostring(L, -1)) : TEXT("");
    lua_pop(L, 1);
    return Text;
}

}

FString WowLuaApi::FormatTooltipDuration(lua_State* L, const TCHAR* Stem, uint32 Seconds, const FString& Prefix)
{
    constexpr uint32 Minute = 60;
    constexpr uint32 Hour = 60 * Minute;
    constexpr uint32 Day = 24 * Hour;
    struct FDurationUnit
    {
        uint32 SecondsPerUnit;
        uint32 MinimumSeconds;
        const TCHAR* Suffix;
        const TCHAR* ItemFormat;
        const TCHAR* EnchantFormat;
        const TCHAR* CooldownFormat;
    };
    static constexpr FDurationUnit Units[] = {
        {Day, Day - Hour + 1, TEXT("_DAYS"), TEXT("Duration: %d |4day:days;"), TEXT("%s (%d |4day:days;)"), TEXT("Cooldown remaining: %d |4day:days;")},
        {Hour, Hour - Minute + 1, TEXT("_HOURS"), TEXT("Duration: %d |4hour:hrs;"), TEXT("%s (%d |4hour:hours;)"), TEXT("Cooldown remaining: %d |4hour:hours;")},
        {Minute, Minute, TEXT("_MIN"), TEXT("Duration: %d min"), TEXT("%s (%d min)"), TEXT("Cooldown remaining: %d min")},
        {1, 0, TEXT("_SEC"), TEXT("Duration: %d sec"), TEXT("%s (%d sec)"), TEXT("Cooldown remaining: %d sec")},
    };
    for (const auto& Unit : Units)
    {
        if (Seconds < Unit.MinimumSeconds) continue;
        const auto Count = LexToString(Seconds / Unit.SecondsPerUnit + (Seconds % Unit.SecondsPerUnit != 0));
        const FString Key = FString(Stem) + Unit.Suffix;
        const TCHAR* Format = FCString::Strcmp(Stem, TEXT("ITEM_COOLDOWN_TIME")) == 0 ? Unit.CooldownFormat : Unit.ItemFormat;
        return Prefix.IsEmpty() ? ItemTooltipText(L, *Key, Format, {Count})
            : ItemTooltipText(L, *Key, Unit.EnchantFormat, {Prefix, Count});
    }
    return {};
}

namespace
{
void AddItemResistances(lua_State* L, FWowFrameManager& Frames, int64 Handle, const FWowItemTemplate& Data)
{
    bool bEqual = true;
    for (const int32 Value : Data.Resistances) bEqual &= Value == Data.Resistances[0];
    if (bEqual)
    {
        const int32 Value = Data.Resistances[0];
        if (Value)
            Frames.TooltipAddLine(Handle, ItemTooltipText(L, TEXT("ITEM_RESIST_ALL"), TEXT("%c%d to All Resistances"),
                {LexToString(int32(Value > 0 ? '+' : '-')), LexToString(FMath::Abs(int64(Value)))}), 1, 1, 1, false);
        return;
    }
    static const TCHAR* Schools[] = {TEXT("Holy"), TEXT("Fire"), TEXT("Nature"), TEXT("Frost"), TEXT("Shadow"), TEXT("Arcane")};
    for (int32 School = 0; School < UE_ARRAY_COUNT(Schools); ++School)
    {
        const int32 Value = Data.Resistances[School];
        if (!Value) continue;
        const FString SchoolName = Localized(L, FString::Printf(TEXT("SPELL_SCHOOL%d_CAP"), School + 1), Schools[School]);
        Frames.TooltipAddLine(Handle, ItemTooltipText(L, TEXT("ITEM_RESIST_SINGLE"), TEXT("%c%d %s Resistance"),
            {LexToString(int32(Value > 0 ? '+' : '-')), LexToString(FMath::Abs(int64(Value))), SchoolName}), 1, 1, 1, false);
    }
}

void AddItemSpellEffects(lua_State* L, FWowLuaContext& Context, int64 Handle, const FWowItemTemplate& Data,
    const int32* RecipeCharges, bool bProfessionPreview)
{
    auto& Frames = *Context.FrameManager;
    const auto* Player = Context.EntityManager ? Context.EntityManager->GetLocalPlayer() : nullptr;
    const auto AddEffect = [&](uint32 SpellId, const TCHAR* Token, const TCHAR* Fallback)
    {
        FString Description = Frames.DescribeSpell(SpellId, Player ? Player->GetLevel() : 1);
        if (Description.IsEmpty())
            if (const auto* Spell = FDbcStore::Get().Spells().GetById(SpellId))
                Description = Spell->SpellName;
        if (!Description.IsEmpty())
            Frames.TooltipAddLine(Handle, Localized(L, Token, Fallback) + TEXT(" ") + Description, 0, 1, 0, true);
    };
    bool bHasUseRecord = false;
    for (const auto& Spell : Data.Spells)
    {
        if (!Spell.Id) continue;
        switch (Spell.Trigger)
        {
        case 0:
        case 5:
            bHasUseRecord = true;
            AddEffect(Spell.Id, TEXT("ITEM_SPELL_TRIGGER_ONUSE"), TEXT("Use:"));
            break;
        case 1:
            AddEffect(Spell.Id, TEXT("ITEM_SPELL_TRIGGER_ONEQUIP"), TEXT("Equip:"));
            break;
        case 2:
            AddEffect(Spell.Id, TEXT("ITEM_SPELL_TRIGGER_ONPROC"), TEXT("Chance on hit:"));
            break;
        }
        if ((RecipeCharges || bProfessionPreview) && Spell.Charges && Spell.Charges != -1)
        {
            const int32 Count = RecipeCharges ? *RecipeCharges : Spell.Charges;
            const FString Text = Count
                ? ItemTooltipNumbers(L, TEXT("ITEM_SPELL_CHARGES"), TEXT("%d |4Charge:Charges;"), {uint32(FMath::Abs(int64(Count)))})
                : Localized(L, TEXT("ITEM_SPELL_CHARGES_NONE"), TEXT("No charges"));
            Frames.TooltipAddLine(Handle, Text, 1, 1, 1, false);
        }
    }
    if (!bHasUseRecord && Data.UseSpellId) AddEffect(Data.UseSpellId, TEXT("ITEM_SPELL_TRIGGER_ONUSE"), TEXT("Use:"));
}

void AddItemSockets(lua_State* L, FWowLuaContext& Context, int64 Handle, const FWowItemTemplate& Data,
    const FWowItemEntity* Item, bool bShowEmpty)
{
    auto& Frames = *Context.FrameManager;
    const auto& ItemDbc = FDbcStore::Get().ItemUi();
    const auto GetEnchant = [Item](int32 Slot)
    {
        return Item ? Item->GetEnchantmentId(Slot) : 0u;
    };
    bool bPrismatic = GetEnchant(6) != 0;
    static const TCHAR* Colors[] = {TEXT("Meta"), TEXT("Red"), TEXT("Yellow"), TEXT("Blue")};
    for (int32 Index = 0; Index < UE_ARRAY_COUNT(Data.Sockets); ++Index)
    {
        const uint32 Color = Data.Sockets[Index].Color;
        const bool bUsePrismatic = !Color && bPrismatic;
        if (bUsePrismatic) bPrismatic = false;
        const uint32 EnchantId = GetEnchant(Index + 2);
        if (!Color && !bUsePrismatic && !EnchantId) continue;
        if (const auto* Enchant = ItemDbc.Enchant(EnchantId); Enchant && !Enchant->Name.IsEmpty())
        {
            const auto* GemModel = ItemDbc.ItemModel(Enchant->Gem);
            const FString IconPath = Enchant->Gem ?
                WowLuaApi::ItemIconForUi(&Context, Enchant->Gem, GemModel ? GemModel->DisplayId : 0) : FString();
            const FString Text = IconPath.IsEmpty() ? Enchant->Name :
                FString::Printf(TEXT("|T%s:13:13|t %s"), *IconPath, *Enchant->Name);
            Frames.TooltipAddLine(Handle, Text, 1, 1, 1, false);
            continue;
        }
        if (!Color && !bUsePrismatic) continue;
        if (!bShowEmpty) continue;
        const bool bAnyColor = bUsePrismatic || !(Color & 15u) || (Color & 15u) == 14u;
        const TCHAR* Name = bAnyColor ? TEXT("No_Color") : Colors[FMath::CountTrailingZeros(Color & 15u)];
        const FString ColorName(Name);
        const FString Key = TEXT("EMPTY_SOCKET_") + ColorName.ToUpper();
        const FString Fallback = bAnyColor ? FString(TEXT("Prismatic Socket")) : ColorName + TEXT(" Socket");
        const FString Text = Localized(L, Key, Fallback);
        const FString SocketArt = bAnyColor ? TEXT("UI-EmptySocket.blp") : FString::Printf(TEXT("UI-EmptySocket-%s.blp"), Name);
        Frames.TooltipAddLine(Handle, FString::Printf(TEXT("|TInterface\\ItemSocketingFrame\\%s:13:13|t %s"), *SocketArt, *Text),
            .5f, .5f, .5f, false);
    }
    if (const auto* Bonus = Data.SocketBonus ? ItemDbc.Enchant(Data.SocketBonus) : nullptr; Bonus && !Bonus->Name.IsEmpty())
    {
        const bool bActive = GetEnchant(5) == Data.SocketBonus;
        const FString Text = ItemTooltipText(L, TEXT("ITEM_SOCKET_BONUS"), TEXT("Socket Bonus: %s"), {Bonus->Name});
        Frames.TooltipAddLine(Handle, Text, bActive ? 0.f : .5f, bActive ? 1.f : .5f, bActive ? 0.f : .5f, false);
    }
}

uint32 ItemSetInventoryGroup(uint32 InventoryType)
{
    return InventoryType == 20 ? 5 : InventoryType; // Robes and chest armor occupy the same set position.
}

void AddItemSet(lua_State* L, FWowLuaContext& Context, int64 Handle, const FWowItemTemplate& Data)
{
    const auto& ItemDbc = FDbcStore::Get().ItemUi();
    const auto* Set = ItemDbc.ItemSet(Data.ItemSet);
    if (!Set || Set->Name.IsEmpty()) return;
    const auto* Player = Context.EntityManager ? Context.EntityManager->GetLocalPlayer() : nullptr;
    auto& Frames = *Context.FrameManager;
    TArray<uint32> ListedEquipped;
    ListedEquipped.SetNumZeroed(Set->Items.Num());
    TArray<const FWowItemTemplate*> Alternatives;
    int32 EquippedCount = 0;
    for (int32 Slot = 1; Player && Slot <= 19; ++Slot)
    {
        const auto* Instance = Equipped(&Context, Slot);
        if (!Instance) continue;
        const auto* EquippedItem = Template(&Context, Instance->Entry);
        if (!EquippedItem || EquippedItem->ItemSet != Data.ItemSet) continue;
        ++EquippedCount;
        const int32 Index = Set->Items.Find(EquippedItem->Id);
        if (ListedEquipped.IsValidIndex(Index) && !ListedEquipped[Index]) ListedEquipped[Index] = EquippedItem->Id;
        else Alternatives.Add(EquippedItem);
    }
    for (const auto* Alternative : Alternatives)
    {
        for (int32 Index = 0; Index < Set->Items.Num(); ++Index)
        {
            const auto* Member = ItemDbc.ItemModel(Set->Items[Index]);
            if (ListedEquipped[Index] || !Member
                || ItemSetInventoryGroup(Member->InventoryType) != ItemSetInventoryGroup(Alternative->InventoryType)) continue;
            ListedEquipped[Index] = Alternative->Id;
            break;
        }
    }
    int32 Total = 0;
    TSet<uint32> Groups;
    for (const uint32 Entry : Set->Items)
    {
        const auto* Member = ItemDbc.ItemModel(Entry);
        const uint32 Group = Member ? ItemSetInventoryGroup(Member->InventoryType) : 0;
        if (!Group || Group == 11 || Group == 12 || Group == 13 || !Groups.Contains(Group)) ++Total;
        if (Group) Groups.Add(Group);
    }
    Frames.TooltipAddLine(Handle, TEXT(" "), 1, 1, 1, false);
    Frames.TooltipAddLine(Handle, ItemTooltipText(L, TEXT("ITEM_SET_NAME"), TEXT("%s (%d/%d)"),
        {Set->Name, LexToString(EquippedCount), LexToString(Total)}), 1, .82f, 0, false);

    bool bMeetsSkill = !Set->Skill;
    if (Set->Skill)
    {
        for (int32 Index = 0; Player && Index < 128; ++Index)
        {
            const uint16 Field = PlayerField::SKILL_INFO + Index * 3;
            if ((Player->GetField(Field) & 0xffffu) != Set->Skill) continue;
            bMeetsSkill = (Player->GetField(Field + 1) & 0xffffu) >= Set->SkillRank;
            break;
        }
        const auto* Skill = FDbcStore::Get().SpellBook().Skill(Set->Skill);
        const FString Name = Skill ? Skill->Name : Localized(L, TEXT("UNKNOWN"), TEXT("Unknown"));
        const FString Text = Set->SkillRank
            ? ItemTooltipText(L, TEXT("ITEM_MIN_SKILL"), TEXT("Requires %s (%d)"), {Name, LexToString(Set->SkillRank)})
            : ItemTooltipText(L, TEXT("ITEM_REQ_SKILL"), TEXT("Requires %s"), {Name});
        Frames.TooltipAddLine(Handle, Text, 1, bMeetsSkill ? 1.f : .1f, bMeetsSkill ? 1.f : .1f, false);
    }
    for (int32 Index = 0; Index < Set->Items.Num(); ++Index)
    {
        const bool bEquipped = ListedEquipped[Index] != 0;
        const uint32 Entry = bEquipped ? ListedEquipped[Index] : Set->Items[Index];
        if (!Entry) continue;
        const auto* Member = Template(&Context, Entry);
        if (!Member)
        {
            // The chat tooltip stays open without a new OnEnter when the replies arrive.
            auto* State = Frames.GetTooltipState(Handle);
            State->PendingSetMembers.Emplace(State->Lines.Num(), Entry);
        }
        const FString Name = Member ? Member->Name :
            Localized(L, TEXT("RETRIEVING_ITEM_INFO"), TEXT("Retrieving item information..."));
        Frames.TooltipAddLine(Handle, TEXT("  ") + Name, bEquipped ? 1.f : .5f, bEquipped ? .82f : .5f,
            bEquipped ? 0.f : .5f, false);
    }
    if (Set->Bonuses.IsEmpty()) return;
    Frames.TooltipAddLine(Handle, TEXT(" "), 1, 1, 1, false);
    for (const auto& Bonus : Set->Bonuses)
    {
        const FString Description = Frames.DescribeSpell(Bonus.Spell, Player ? Player->GetLevel() : 1);
        if (Description.IsEmpty()) continue;
        const bool bActive = bMeetsSkill && uint32(EquippedCount) >= Bonus.Threshold;
        const FString Text = bActive
            ? ItemTooltipText(L, TEXT("ITEM_SET_BONUS"), TEXT("Set: %s"), {Description})
            : ItemTooltipText(L, TEXT("ITEM_SET_BONUS_GRAY"), TEXT("(%d) Set: %s"), {LexToString(Bonus.Threshold), Description});
        Frames.TooltipAddLine(Handle, Text, bActive ? 0.f : .5f, bActive ? 1.f : .5f, bActive ? 0.f : .5f, true);
    }
}

void AddRandomItemBonuses(FWowFrameManager& Frames, int64 Handle, int32 PropertyId, uint32 Seed)
{
    const auto& ItemDbc = FDbcStore::Get().ItemUi();
    const auto* Property = ItemDbc.RandomItemProperty(PropertyId);
    if (!Property) return;
    for (int32 Index = 0; Index < UE_ARRAY_COUNT(Property->Enchantments); ++Index)
    {
        const auto* Enchant = ItemDbc.Enchant(Property->Enchantments[Index]);
        if (!Enchant || Enchant->Name.IsEmpty()) continue;
        FString Text = Enchant->Name;
        if (PropertyId < 0 && Text.Contains(TEXT("$i")))
        {
            if (!Seed) continue;
            const uint64 Amount = uint64(Property->Allocation[Index]) * Seed / 10000;
            Text.ReplaceInline(TEXT("$i"), *LexToString(Amount));
        }
        Frames.TooltipAddLine(Handle, Text, 1, 1, 1, false);
    }
}

void ItemTooltip(lua_State* L,FWowLuaContext* C,int64 H,const FWowItemTemplate* T,uint32 Id,const FWowItemEntity* Item=nullptr,
    EItemTooltipView View=EItemTooltipView::Standard, const FWowGuildBankItem* BankItem=nullptr,
    const FString* HyperlinkAttributes=nullptr, const int32* RecipeCharges=nullptr)
{
    auto* F=C->FrameManager; F->TooltipClearLines(H);
    auto* State=F->GetTooltipState(H);
    const int32 RandomPropertyId = BankItem ? BankItem->RandomPropertyId :
        Item ? GetItemInstanceLinkFields(*Item, T).Property : 0;
    if (BankItem) State->ItemLink = WowLuaApi::ItemLinkForUi(C, *BankItem);
    else if (HyperlinkAttributes) State->ItemLink = Link(T, Id, *HyperlinkAttributes, RandomPropertyId);
    else if (Item) State->ItemLink = InstanceItemLink(C, *Item, T);
    else if (View == EItemTooltipView::QuestPreview) State->ItemLink = DetailedItemLink(C, T, Id, {});
    else State->ItemLink = Link(T, Id);
    State->ItemId = Id;
    if (Item && Item->Guid && C->EntityManager && C->EntityManager->FindItem(Item->Guid) == Item)
        State->ItemGuid = Item->Guid;
    if (!T && View == EItemTooltipView::Hyperlink)
        State->PendingHyperlinkAttributes = HyperlinkAttributes ? *HyperlinkAttributes : FString();
    State->bPendingQuestItem = !T && View == EItemTooltipView::QuestPreview;
    State->ItemName = T ? ItemName(*T, RandomPropertyId) :
        Localized(L, TEXT("RETRIEVING_ITEM_INFO"), TEXT("Retrieving item information..."));
    if(View==EItemTooltipView::Comparison) F->TooltipAddLine(H,Localized(L,TEXT("CURRENTLY_EQUIPPED"),TEXT("Currently Equipped")),1,.82f,0,false);
    const FLinearColor Color=Quality(T?T->Quality:1);
    F->TooltipAddLine(H,State->ItemName,Color.R,Color.G,Color.B,false);
    if(T)
    {
        const bool bPreview = View == EItemTooltipView::QuestPreview || View == EItemTooltipView::ProfessionPreview;
        if ((Item && !HyperlinkAttributes) || bPreview)
        {
            const FString Binding = ItemBinding(L,*T,Item);
            if (!Binding.IsEmpty()) F->TooltipAddLine(H,Binding,1,1,1,false);
        }
        if (bPreview && T->InventoryType)
        {
            const FString Slot = Localized(L,EquipType(T->InventoryType),FString());
            const auto* Subclass = FDbcStore::Get().ItemUi().SubclassName(T->Class,T->Subclass);
            if (!Slot.IsEmpty())
            {
                if (T->InventoryType != 16 && (T->Class == 2 || (T->Class == 4 && T->Subclass)) && Subclass && !Subclass->IsEmpty())
                    F->TooltipAddDoubleLine(H,Slot,*Subclass,1,1,1,1,1,1);
                else F->TooltipAddLine(H,Slot,1,1,1,false);
            }
        }
        if(T->DamageMax>0)
        {
            F->TooltipAddDoubleLine(H,FString::Printf(TEXT("%.0f - %.0f Damage"),T->DamageMin,T->DamageMax),FString::Printf(TEXT("Speed %.2f"),T->Delay/1000.f),1,1,1,1,1,1);
            if(T->Delay) F->TooltipAddLine(H,FString::Printf(TEXT("(%.1f damage per second)"),(T->DamageMin+T->DamageMax)*500.f/T->Delay),1,1,1,false);
        }
        if(T->Armor) F->TooltipAddLine(H,ItemTooltipNumbers(L,TEXT("ARMOR_TEMPLATE"),TEXT("%d Armor"),{T->Armor}),1,1,1,false);
        for(const auto& Stat:T->Stats) if(const auto Key=StatKey(Stat.Key); !Key.IsEmpty()) F->TooltipAddLine(H,FString::Printf(TEXT("%+d %s"),Stat.Value,*StatLabel(L,Key)),1,1,1,false);
        if (RandomPropertyId)
        {
            const uint32 Seed = BankItem ? BankItem->RandomPropertySeed : Item->GetField(ItemField::PROPERTY_SEED);
            AddRandomItemBonuses(*F, H, RandomPropertyId, Seed);
        }
        AddItemResistances(L, *F, H, *T);
        if (Item)
        {
            const uint32 EnchantId = Item->GetField(ItemField::ENCHANTMENT_1_1);
            const auto* Enchant = FDbcStore::Get().ItemUi().Enchant(EnchantId);
            if (Enchant && !Enchant->Name.IsEmpty()) F->TooltipAddLine(H,Enchant->Name,0,1,0,false);
            constexpr int32 TempSlot = ItemField::TEMP_ENCHANTMENT_SLOT;
            if (const auto* Temporary = FDbcStore::Get().ItemUi().Enchant(Item->GetEnchantmentId(TempSlot));
                Temporary && !Temporary->Name.IsEmpty())
            {
                const int64 Remaining = C->EntityManager ? C->EntityManager->GetItemEnchantMillisecondsLeft(Item->Guid, TempSlot) : 0;
                const uint32 Seconds = static_cast<uint32>((Remaining + (Remaining >= 60000 ? 999 : 0)) / 1000);
                const FString Line = Remaining ? WowLuaApi::FormatTooltipDuration(L, TEXT("ITEM_ENCHANT_TIME_LEFT"), Seconds, Temporary->Name)
                    : Temporary->Name;
                F->TooltipAddLine(H, Line, 0, 1, 0, false);
            }
        }
        if(T->RequiredLevel>1) F->TooltipAddLine(H,FString::Printf(TEXT("Requires Level %u"),T->RequiredLevel),1,1,1,false);
        if(T->StartQuest) F->TooltipAddLine(H,Localized(L,TEXT("ITEM_STARTS_QUEST"),TEXT("This Item Begins a Quest")),1,.82f,0,false);
        if(!T->Description.IsEmpty()) F->TooltipAddLine(H,T->Description,1,.82f,0,true);
        AddItemSockets(L, *C, H, *T, Item, View != EItemTooltipView::SocketPreview);
        AddItemSpellEffects(L, *C, H, *T, RecipeCharges, View == EItemTooltipView::ProfessionPreview);
        if (BankItem)
        {
            if (BankItem->Charges)
                F->TooltipAddLine(H, ItemTooltipNumbers(L, TEXT("ITEM_SPELL_CHARGES"), TEXT("%d |4Charge:Charges;"),
                    {BankItem->Charges}), 1, 1, 1, false);
            else if (T->Spells[0].Charges && T->Spells[0].Id)
                F->TooltipAddLine(H, Localized(L, TEXT("ITEM_SPELL_CHARGES_NONE"), TEXT("No charges")), 1, 1, 1, false);
        }
        if (T->ItemSet) AddItemSet(L, *C, H, *T);
        const uint32 Maximum = Item ? Item->GetField(ItemField::MAX_DURABILITY) : View == EItemTooltipView::QuestPreview ? T->MaxDurability : 0;
        if (Maximum && !HyperlinkAttributes)
        {
            const uint32 Current = Item ? Item->GetField(ItemField::DURABILITY) : Maximum;
            F->TooltipAddLine(H,ItemTooltipNumbers(L,TEXT("DURABILITY_TEMPLATE"),TEXT("Durability %d / %d"),{Current,Maximum}),1,1,1,false);
        }
        if (T->DurationSeconds && View != EItemTooltipView::SocketPreview)
        {
            uint32 Seconds = T->DurationSeconds;
            if (Item && Item->Guid && C->EntityManager && C->EntityManager->FindItem(Item->Guid) == Item)
            {
                Seconds = C->EntityManager->GetItemLifetimeSecondsLeft(Item->Guid);
                State->TimedItemGuid = Item->Guid;
                State->ItemDurationLine = State->Lines.Num();
                State->ItemDurationDisplaySeconds = Seconds;
            }
            F->TooltipAddLine(H, WowLuaApi::FormatTooltipDuration(L, TEXT("ITEM_DURATION"), Seconds), 1, 1, 1, false);
        }
    }
    F->SetFrameVisible(H,true);
}
}
const FWowItemTemplate* WowLuaApi::QueryItemTemplate(FWowLuaContext* C,uint32 Id) { return Template(C,Id); }
void WowLuaApi::ShowQuestItemTooltip(lua_State* L, int64 H, uint32 Id)
{
    auto* C = GetContext(L);
    if (C && C->FrameManager && Id && C->FrameManager->GetTooltipState(H))
        ItemTooltip(L,C,H,Template(C,Id),Id,nullptr,EItemTooltipView::QuestPreview);
}
void WowLuaApi::ShowProfessionItemTooltip(lua_State* L, int64 H, uint32 Id, int32 MinimumCount, int32 MaximumCount, bool bBaseCharges)
{
    auto* C = GetContext(L);
    if (!C || !C->FrameManager || !Id) return;

    const auto* Item = Template(C, Id);
    const bool bRecipe = MinimumCount != INDEX_NONE;
    int32 Charges = INDEX_NONE;
    if (Item && bBaseCharges)
    {
        Charges = 0;
        for (const auto& Spell : Item->Spells)
        {
            if (!Spell.Id || Spell.Trigger != 0) continue;
            Charges = Spell.Charges;
            break;
        }
    }
    ItemTooltip(L, C, H, Item, Id, nullptr, EItemTooltipView::ProfessionPreview, nullptr, nullptr,
        bRecipe ? &Charges : nullptr);
    if (!Item)
        C->FrameManager->GetTooltipState(H)->PendingProfessionItem = FProfessionItemTooltipPreview{MinimumCount, MaximumCount, bBaseCharges};

    // In 12340 only the recipe and reagent branches use the stack bounds
    // when dispatching the tooltip's sell-price handler. Trainer previews
    // of craft results explicitly skip the sell price.
    if (bRecipe && Item && Item->SellPrice && C->EventSystem && C->EventSystem->HasFrameScript(H, TEXT("OnTooltipAddMoney")))
    {
        TArray<FString> Prices{LexToString(uint64(Item->SellPrice) * uint32(MinimumCount))};
        if (MaximumCount > MinimumCount) Prices.Add(LexToString(uint64(Item->SellPrice) * uint32(MaximumCount)));
        C->EventSystem->RunFrameScript(H, TEXT("OnTooltipAddMoney"), Prices);
    }
}
void WowLuaApi::ShowSocketingTooltip(lua_State* L, uint32 Id, const FWowItemEntity* Item, bool bDestroyed)
{
    auto* C = GetContext(L);
    const int64 H = Handle(L);
    if (!C || !C->FrameManager || !C->FrameManager->GetTooltipState(H)) return;
    if (!Id)
    {
        C->FrameManager->TooltipClearLines(H);
        C->FrameManager->SetFrameVisible(H, false);
        return;
    }
    ItemTooltip(L, C, H, Template(C, Id), Id, Item, Item ? EItemTooltipView::SocketPreview : EItemTooltipView::Standard);
    if (bDestroyed)
        C->FrameManager->TooltipAddLine(H, Localized(L, TEXT("DESTROY_GEM"),
            TEXT("Gem to be destroyed")), 1, .2f, .2f, true);
}
FString WowLuaApi::ItemLinkForUi(FWowLuaContext* C,uint32 Id) { return Link(Template(C,Id),Id); }
FString WowLuaApi::ItemLinkForUi(FWowLuaContext* C, const FWowItemEntity& Item)
{
    return InstanceItemLink(C, Item, Template(C, Item.Entry));
}
FString WowLuaApi::ItemLinkForUi(FWowLuaContext* C, uint32 Id, int32 RandomProperty, uint32 Seed)
{
    return DetailedItemLink(C, Template(C, Id), Id, {0, {}, RandomProperty, Seed});
}
FString WowLuaApi::ItemLinkForUi(FWowLuaContext* C, const FWowTradeItem& Item)
{
    return DetailedItemLink(C, Template(C, Item.ItemId), Item.ItemId, {Item.PermanentEnchantId,
        {Item.GemEnchantId1, Item.GemEnchantId2, Item.GemEnchantId3}, Item.RandomPropertyId, Item.SuffixFactor});
}
FString WowLuaApi::ItemLinkForUi(FWowLuaContext* C,const FWowMailAttachment& A)
{
    return DetailedItemLink(C, Template(C, A.ItemEntry), A.ItemEntry, {A.Enchantments[0].Id,
        {A.Enchantments[2].Id, A.Enchantments[3].Id, A.Enchantments[4].Id}, A.RandomPropertyId, A.SuffixFactor});
}
FString WowLuaApi::ItemLinkForUi(FWowLuaContext* C,const FWowGuildBankItem& Item)
{
    return DetailedItemLink(C, Template(C, Item.ItemId), Item.ItemId, {Item.Enchantment,
        {Item.SocketEnchants[0], Item.SocketEnchants[1], Item.SocketEnchants[2]}, Item.RandomPropertyId, Item.RandomPropertySeed});
}
void WowLuaApi::ShowGuildBankItemTooltip(lua_State* L,const FWowGuildBankItem* Row)
{
    auto* C = GetContext(L);
    const int64 H = Handle(L);
    if (!C || !C->FrameManager || !C->FrameManager->GetTooltipState(H)) return;
    if (!Row)
    {
        C->FrameManager->TooltipClearLines(H);
        C->FrameManager->SetFrameVisible(H, false);
        return;
    }

    FWowItemEntity Item;
    Item.Entry = Row->ItemId;
    Item.SetField(ItemField::STACK_COUNT, Row->Count);
    Item.SetField(ItemField::FLAGS, Row->Flags);
    Item.SetField(ItemField::SPELL_CHARGES, Row->Charges);
    Item.SetField(ItemField::PROPERTY_SEED, Row->RandomPropertySeed);
    Item.SetField(ItemField::RANDOM_PROPERTIES_ID, uint32(Row->RandomPropertyId));
    Item.SetField(ItemField::ENCHANTMENT_1_1, Row->Enchantment);
    for (int32 Socket = 0; Socket < UE_ARRAY_COUNT(Row->SocketEnchants); ++Socket)
        Item.SetField(ItemField::ENCHANTMENT_3_1 + Socket * 3, Row->SocketEnchants[Socket]);
    ItemTooltip(L, C, H, Template(C, Item.Entry), Item.Entry, &Item, EItemTooltipView::Standard, Row);
}
FString WowLuaApi::ItemIconForUi(FWowLuaContext* C,uint32 Id,uint32 Display)
{
    if(const auto* D=FDbcStore::Get().ItemDisplayInfo().GetById(Display); D && !D->Icon1.IsEmpty()) return TEXT("Interface\\Icons\\")+D->Icon1;
    return Icon(Template(C,Id));
}
static int AttachmentTooltip(lua_State* L, FWowLuaContext* C, const FWowMailAttachment* A)
{
    if(!A) { C->FrameManager->TooltipClearLines(Handle(L)); C->FrameManager->SetFrameVisible(Handle(L),false); return 0; }
    FWowItemEntity Item; Item.Entry=A->ItemEntry; Item.SetField(ItemField::MAX_DURABILITY,A->MaxDurability); Item.SetField(ItemField::DURABILITY,A->Durability);
    Item.SetField(ItemField::STACK_COUNT,A->Count); Item.SetField(ItemField::SPELL_CHARGES,A->Charges);
    Item.SetField(ItemField::RANDOM_PROPERTIES_ID,uint32(A->RandomPropertyId)); Item.SetField(ItemField::PROPERTY_SEED,A->SuffixFactor);
    for (int32 SlotIndex=0; SlotIndex<UE_ARRAY_COUNT(A->Enchantments); ++SlotIndex)
    {
        const uint16 Field = ItemField::ENCHANTMENT_1_1 + 3*SlotIndex;
        Item.SetField(Field,A->Enchantments[SlotIndex].Id);
        Item.SetField(Field+1,A->Enchantments[SlotIndex].Duration);
        Item.SetField(Field+2,A->Enchantments[SlotIndex].Charges);
    }
    ItemTooltip(L,C,Handle(L),Template(C,A->ItemEntry),A->ItemEntry,&Item);
    C->FrameManager->GetTooltipState(Handle(L))->ItemLink = WowLuaApi::ItemLinkForUi(C,*A);
    return 0;
}
int WowLuaApi::SetInboxItemTooltip(lua_State* L)
{
    auto* C=GetContext(L); if(!C || !C->ConnectionManager || !C->FrameManager) return 0;
    const int32 Index=luaL_checkinteger(L,2)-1,Slot=luaL_optinteger(L,3,1)-1; const auto& Rows=C->ConnectionManager->PacketHandler.MailInbox;
    const auto* A=Rows.IsValidIndex(Index)?Rows[Index].Attachments.FindByPredicate([Slot](const auto& R){return int32(R.AttachmentIndex)==Slot;}):nullptr;
    return AttachmentTooltip(L, C, A);
}
int WowLuaApi::SetAuctionItemTooltip(lua_State* L)
{
    auto* C=GetContext(L); if(!C || !C->ConnectionManager || !C->FrameManager) return 0;
    const auto* Lot = AuctionRowForUi(L, 2, 3);
    return AttachmentTooltip(L, C, Lot ? &Lot->Item : nullptr);
}
int WowLuaApi::SetAuctionSellItemTooltip(lua_State* L)
{
    auto* C=GetContext(L); if(!C || !C->ConnectionManager || !C->FrameManager) return 0;
    const auto* Item = AuctionSellItemForUi(L);
    if (!Item) return AttachmentTooltip(L, C, nullptr);
    ItemTooltip(L, C, Handle(L), Template(C, Item->Entry), Item->Entry, Item);
    return 0;
}
int WowLuaApi::SetSendMailItemTooltip(lua_State* L)
{
    auto* C=GetContext(L); if(!C || !C->ConnectionManager || !C->FrameManager) return 0;
    const auto* Item=C->ConnectionManager->GetOutgoingMailItem(luaL_optinteger(L,2,1)-1);
    if(Item) ItemTooltip(L,C,Handle(L),Template(C,Item->Entry),Item->Entry,Item);
    else { C->FrameManager->TooltipClearLines(Handle(L)); C->FrameManager->SetFrameVisible(Handle(L),false); } return 0;
}
int WowLuaApi::SetTradePlayerItemTooltip(lua_State* L)
{
    auto* C=GetContext(L); if(!C || !C->ConnectionManager || !C->FrameManager) return 0;
    const auto* Item=C->ConnectionManager->GetLocalTradeItem(luaL_checkinteger(L,2)-1);
    if(Item) ItemTooltip(L,C,Handle(L),Template(C,Item->Entry),Item->Entry,Item);
    else { C->FrameManager->TooltipClearLines(Handle(L)); C->FrameManager->SetFrameVisible(Handle(L),false); } return 0;
}
int WowLuaApi::SetTradeTargetItemTooltip(lua_State* L)
{
    auto* C=GetContext(L); if(!C || !C->ConnectionManager || !C->FrameManager) return 0;
    const int32 Index=luaL_checkinteger(L,2)-1; const auto& T=C->ConnectionManager->PacketHandler.CurrentTrade;
    if(!T.bTradeOpen || !T.TargetItems.IsValidIndex(Index) || !T.TargetItems[Index].ItemId) {C->FrameManager->TooltipClearLines(Handle(L)); C->FrameManager->SetFrameVisible(Handle(L),false); return 0;}
    const auto& Row = T.TargetItems[Index];
    FWowItemEntity Item;
    Item.Entry = Row.ItemId;
    Item.SetField(ItemField::STACK_COUNT, Row.Count);
    Item.SetField(ItemField::MAX_DURABILITY, Row.MaxDurability);
    Item.SetField(ItemField::DURABILITY, Row.Durability);
    Item.SetField(ItemField::ENCHANTMENT_1_1, Row.PermanentEnchantId);
    Item.SetField(ItemField::ENCHANTMENT_3_1, Row.GemEnchantId1);
    Item.SetField(ItemField::ENCHANTMENT_4_1, Row.GemEnchantId2);
    Item.SetField(ItemField::ENCHANTMENT_5_1, Row.GemEnchantId3);
    Item.SetField(ItemField::RANDOM_PROPERTIES_ID, uint32(Row.RandomPropertyId));
    Item.SetField(ItemField::PROPERTY_SEED, Row.SuffixFactor);
    ItemTooltip(L, C, Handle(L), Template(C, Row.ItemId), Row.ItemId, &Item);
    return 0;
}
int WowLuaApi::SetMerchantItemTooltip(lua_State* L)
{
    auto* C=GetContext(L); const int32 Index=luaL_checkinteger(L,2)-1;
    if(!C || !C->FrameManager || !C->ConnectionManager) return 0;
    const auto& M=C->ConnectionManager->PacketHandler.Merchant;
    if(M.Open && M.Items.IsValidIndex(Index)) { const auto Id=M.Items[Index].ItemId; ItemTooltip(L,C,Handle(L),Template(C,Id),Id); }
    else { C->FrameManager->TooltipClearLines(Handle(L)); C->FrameManager->SetFrameVisible(Handle(L),false); }
    return 0;
}
namespace
{
int32 TooltipIndex(double Value)
{
    return FMath::IsFinite(Value) && Value >= 1 && Value <= MAX_int32 ? static_cast<int32>(Value) : 0;
}

int32 ReadOwnerIndex(lua_State* L, const char* Key)
{
    lua_pushstring(L, Key);
    lua_rawget(L, -2);
    const int32 Index = TooltipIndex(lua_tonumber(L, -1));
    lua_pop(L, 1);
    return Index;
}

void ReadTooltipOwnerIndices(lua_State* L, FWowLuaContext& Context, int64 Owner, FIndexedItemTooltip& Source)
{
    if (Owner < 0 || !Context.EventSystem || !Context.EventSystem->PushFrameObject(Owner, L)) return;
    if (lua_istable(L, -1))
    {
        Source.Index = ReadOwnerIndex(L, "index");
        if (Source.Kind == EIndexedItemTooltip::MerchantCost) Source.CostIndex = ReadOwnerIndex(L, "item");
    }
    lua_pop(L, 1);
}

const FWowItemEntity* FindCurrencyInstance(const FWowLuaContext& Context, uint32 Id)
{
    const auto* Player = Context.EntityManager ? Context.EntityManager->GetLocalPlayer() : nullptr;
    if (!Player) return nullptr;
    for (uint16 Slot = 0; Slot < CurrencySlotCount; ++Slot)
    {
        const auto* Item = Context.EntityManager->FindItem(Player->GetField64(CurrencySlotStart + Slot * 2));
        if (Item && Item->Entry == Id) return Item;
    }
    return nullptr;
}

void UpdateIndexedItemTooltip(lua_State* L, FWowLuaContext& Context, int64 H, FIndexedItemTooltip Source, bool bNew)
{
    auto& Frames = *Context.FrameManager;
    const auto* State = Frames.GetTooltipState(H);
    if (!State) return;

    const bool bOwnerShown = State->OwnerHandle < 0 || Frames.IsFrameHierarchyShown(State->OwnerHandle);
    uint32 Id = 0;
    const FWowItemEntity* Item = nullptr;
    if (bOwnerShown)
    {
        if (!bNew) ReadTooltipOwnerIndices(L, Context, Source.IndexOwner, Source);
        if (Source.Kind == EIndexedItemTooltip::MerchantCost)
        {
            if (Context.ConnectionManager && Context.ConnectionManager->PacketHandler.Merchant.Guid == Source.MerchantGuid)
                Id = WowLuaApi::MerchantCostItemForUi(&Context, Source.Index, Source.CostIndex).ItemId;
        }
        else
        {
            Id = CurrencyAt(L, Source.Index, Source.Kind == EIndexedItemTooltip::BackpackCurrency);
            if (Id) Item = FindCurrencyInstance(Context, Id);
        }
    }
    if (!Id)
    {
        Frames.TooltipClearLines(H);
        Frames.SetFrameVisible(H, false);
        return;
    }

    const auto* Definition = Template(&Context, Id);
    const uint64 ItemGuid = Item ? Item->Guid : 0;
    if (!bNew && State->ItemId == Id && State->ItemGuid == ItemGuid && Source.bHasTemplate == (Definition != nullptr)) return;
    ItemTooltip(L, &Context, H, Definition, Id, Item);
    Source.bHasTemplate = Definition != nullptr;
    Frames.GetTooltipState(H)->IndexedItem = Source;
}

int SetIndexedItemTooltip(lua_State* L, EIndexedItemTooltip Kind, int32 Index, int32 CostIndex = 0)
{
    auto* Context = WowLuaApi::GetContext(L);
    if (!Context || !Context->FrameManager) return 0;
    const int64 H = Handle(L);
    const auto* State = Context->FrameManager->GetTooltipState(H);
    if (!State) return 0;

    FIndexedItemTooltip Source{Kind, Index, CostIndex};
    if (Kind == EIndexedItemTooltip::MerchantCost && Context->ConnectionManager)
        Source.MerchantGuid = Context->ConnectionManager->PacketHandler.Merchant.Guid;

    // Stock buttons are recycled as pages and the currency list scroll. Follow
    // their fields if they describe the requested row. Explicit calls on other
    // tooltip owners continue to use their passed indices.
    if (State->OwnerHandle >= 0 && Kind != EIndexedItemTooltip::BackpackCurrency)
    {
        const int64 Owner = Kind == EIndexedItemTooltip::CurrencyList ?
            Context->FrameManager->GetParentHandle(State->OwnerHandle) : State->OwnerHandle;
        auto OwnerSource = Source;
        OwnerSource.Index = OwnerSource.CostIndex = 0;
        ReadTooltipOwnerIndices(L, *Context, Owner, OwnerSource);
        if (Index > 0 && OwnerSource.Index == Index && OwnerSource.CostIndex == CostIndex) Source.IndexOwner = Owner;
    }
    UpdateIndexedItemTooltip(L, *Context, H, Source, true);
    return 0;
}
}

int WowLuaApi::SetMerchantCostItemTooltip(lua_State* L)
{
    const int32 MerchantIndex = TooltipIndex(luaL_checknumber(L, 2));
    const int32 CostIndex = TooltipIndex(luaL_checknumber(L, 3));
    return SetIndexedItemTooltip(L, EIndexedItemTooltip::MerchantCost, MerchantIndex, CostIndex);
}

int WowLuaApi::SetCurrencyTokenTooltip(lua_State* L)
{
    return SetIndexedItemTooltip(L, EIndexedItemTooltip::CurrencyList, TooltipIndex(luaL_checknumber(L, 2)));
}

int WowLuaApi::SetBackpackTokenTooltip(lua_State* L)
{
    return SetIndexedItemTooltip(L, EIndexedItemTooltip::BackpackCurrency, TooltipIndex(luaL_checknumber(L, 2)));
}

int WowLuaApi::SetBuybackItemTooltip(lua_State* L)
{
    auto* C=GetContext(L); if(!C || !C->FrameManager) return 0;
    if(auto* Item=BuybackItemForUi(C,luaL_checkinteger(L,2))) ItemTooltip(L,C,Handle(L),Template(C,Item->Entry),Item->Entry,Item);
    else { C->FrameManager->TooltipClearLines(Handle(L)); C->FrameManager->SetFrameVisible(Handle(L),false); }
    return 0;
}
int WowLuaApi::SetBagItemTooltip(lua_State* L)
{
    auto* C=GetContext(L); if(!C || !C->FrameManager) return 0;
    auto* Item=BagItem(C,luaL_checkinteger(L,2),luaL_checkinteger(L,3)); const int64 H=Handle(L);
    if(Item) ItemTooltip(L,C,H,Template(C,Item->Entry),Item->Entry,Item); else C->FrameManager->SetFrameVisible(H,false);
    lua_pushboolean(L,0); lua_pushinteger(L,Item?ItemRepairCost(C,*Item):0); return 2;
}
int WowLuaApi::SetQuestLogSpecialItemTooltip(lua_State* L)
{
    auto* Context = GetContext(L);
    const auto Item = FindQuestSpecialItem(Context, luaL_checknumber(L, 2));
    if (Item.Instance && Context->FrameManager)
        ItemTooltip(L, Context, Handle(L), Item.Data, Item.Instance->Entry, Item.Instance);
    return 0;
}
int WowLuaApi::SetInventoryItemTooltip(lua_State* L)
{
    auto* C=GetContext(L); if(!C || !C->FrameManager) return 0;
    auto* Item=UnitEquipped(L,2,luaL_checkinteger(L,3)); const int64 H=Handle(L);
    if(Item) ItemTooltip(L,C,H,Template(C,Item->Entry),Item->Entry,Item); else C->FrameManager->SetFrameVisible(H,false);
    lua_pushboolean(L,Item!=nullptr); lua_pushboolean(L,0); lua_pushinteger(L,Item?ItemRepairCost(C,*Item):0); return 3;
}
namespace
{
bool ReadItemLinkNumber(FStringView Digits, uint32& Value)
{
    if (Digits.IsEmpty()) return false;
    uint64 Number = 0;
    for (const TCHAR Digit : Digits)
    {
        if (Digit < '0' || Digit > '9') return false;
        Number = Number * 10 + (Digit - '0');
        if (Number > MAX_uint32) return false;
    }
    Value = uint32(Number);
    return true;
}

bool ParseItemLinkFields(const TArray<FString>& Parts, uint32 ItemId, FWowItemEntity& Item)
{
    if (Parts.Num() != 10) return false;
    uint32 Entry, Enchant, Gems[3], Unused, Property, Seed, RenderLevel;
    const bool bSuffix = Parts[7].StartsWith(TEXT("-"));
    const FStringView PropertyValue = FStringView(Parts[7]).RightChop(bSuffix ? 1 : 0);
    if (!ReadItemLinkNumber(Parts[1], Entry) || Entry != ItemId ||
        !ReadItemLinkNumber(Parts[2], Enchant) ||
        !ReadItemLinkNumber(Parts[3], Gems[0]) || !ReadItemLinkNumber(Parts[4], Gems[1]) ||
        !ReadItemLinkNumber(Parts[5], Gems[2]) || !ReadItemLinkNumber(Parts[6], Unused) || Unused ||
        !ReadItemLinkNumber(PropertyValue, Property) || Property > uint32(MAX_int16) + uint32(bSuffix) ||
        !ReadItemLinkNumber(Parts[8], Seed) || (Seed != 0) != (bSuffix && Property != 0) ||
        !ReadItemLinkNumber(Parts[9], RenderLevel) || RenderLevel > MAX_uint8)
        return false;

    Item.Entry = Entry;
    Item.SetField(ItemField::ENCHANTMENT_1_1, Enchant);
    for (int32 Socket = 0; Socket < UE_ARRAY_COUNT(Gems); ++Socket)
        Item.SetField(ItemField::ENCHANTMENT_3_1 + Socket * 3, Gems[Socket]);
    Item.SetField(ItemField::RANDOM_PROPERTIES_ID, uint32(bSuffix ? -int32(Property) : int32(Property)));
    Item.SetField(ItemField::PROPERTY_SEED, Seed);
    return true;
}
}

namespace
{
int PickupVirtualItem(lua_State* L)
{
    auto* Context = WowLuaApi::GetContext(L);
    if (!Context || !Context->ConnectionManager) return 0;
    if (!lua_isstring(L, 1) ||
        (lua_isnumber(L, 1) && !(lua_tonumber(L, 1) >= 1 && lua_tonumber(L, 1) < 0x01000000u)))
    {
        Context->ConnectionManager->PickupVirtualItemCursor(0, {});
        return 0;
    }
    const uint32 Id = ItemId(L, 1);
    Context->ConnectionManager->PickupVirtualItemCursor(Id, Id ? Link(Template(Context, Id), Id) : FString());
    return 0;
}

enum EItemTargetLinkField : uint8
{
    PermanentEnchant, FirstSocket, SecondSocket, ThirdSocket, LegacySocket, RandomProperty, PropertySeed, TargetFieldCount
};

struct FItemTargetLink
{
    uint32 Entry = 0;
    TOptional<uint32> Fields[TargetFieldCount];
    bool bLegacyLevelZero = false;

    bool Parse(const FString& Text, int32 Start)
    {
        FString Payload = Text.Mid(Start);
        const int32 Tail = Payload.Find(TEXT("|h"));
        if (Tail >= 0) Payload.LeftInline(Tail);
        TArray<FString> Parts;
        Payload.ParseIntoArray(Parts, TEXT(":"), false);
        return ParseFields(Parts);
    }

    FItemInstanceLinkFields Attributes() const
    {
        return {Fields[PermanentEnchant].Get(0), {Fields[FirstSocket].Get(0), Fields[SecondSocket].Get(0),
            Fields[ThirdSocket].Get(0)}, int32(Fields[RandomProperty].Get(0)), Fields[PropertySeed].Get(0)};
    }

private:
    bool ParseFields(const TArray<FString>& Parts)
    {
        if (Parts.Num() < 2 || Parts.Num() > 10 || !ReadItemLinkNumber(Parts[1], Entry) || !Entry) return false;
        bool bHasModifiers = false;
        for (int32 Field = 0; Field < TargetFieldCount && Parts.IsValidIndex(Field + 2); ++Field)
        {
            FStringView Text = Parts[Field + 2];
            if (Text.IsEmpty()) continue;
            const bool bNegative = Field == RandomProperty && Text[0] == TEXT('-');
            uint32 Value = 0;
            if (!ReadItemLinkNumber(Text.RightChop(bNegative ? 1 : 0), Value)
                || (Field == RandomProperty && Value > uint32(MAX_int32) + uint32(bNegative))) return false;
            Fields[Field] = bNegative ? uint32(-int64(Value)) : Value;
            bHasModifiers |= Value != 0;
        }
        if (Parts.Num() == 10)
        {
            uint32 Level = 0;
            if (!ReadItemLinkNumber(Parts[9], Level) || Level > MAX_uint8) return false;
            bLegacyLevelZero = Level == 0;
            // Older template links use level zero and carry no instance properties.
            if (bLegacyLevelZero && !bHasModifiers)
                for (auto& Field : Fields) Field.Reset();
        }
        return true;
    }
};

bool ItemMatchesLink(const FWowItemEntity& Item, const FWowItemTemplate* Info, const FItemTargetLink& LinkQuery)
{
    const auto Actual = GetItemInstanceLinkFields(Item, Info);
    const uint32 Values[TargetFieldCount] = {Actual.Enchant, Actual.Gems[0], Actual.Gems[1], Actual.Gems[2],
        0, uint32(Actual.Property), Actual.Seed};
    for (int32 Field = 0; Field < TargetFieldCount; ++Field)
    {
        const auto& Expected = LinkQuery.Fields[Field];
        if (!Expected || Expected.GetValue() == Values[Field]) continue;
        if (LinkQuery.bLegacyLevelZero && Field >= FirstSocket && Field <= ThirdSocket && Expected.GetValue())
        {
            // Previously generated inventory/trade links stored gem item IDs in these slots.
            const auto* Enchant = FDbcStore::Get().ItemUi().Enchant(Values[Field]);
            if (Enchant && Enchant->Gem == Expected.GetValue()) continue;
        }
        return false;
    }
    return true;
}

const FWowItemEntity* FindCarriedItemByQuery(lua_State* L, FWowLuaContext& Context)
{
    const FString Query = UTF8_TO_TCHAR(lua_tostring(L, 1));
    if (Query.IsEmpty()) return nullptr;
    const int32 LinkStart = Query.Find(TEXT("item:"), ESearchCase::CaseSensitive);
    if (lua_isnumber(L, 1) && !(lua_tonumber(L, 1) >= 1 && lua_tonumber(L, 1) <= MAX_uint32)) return nullptr;
    FItemTargetLink LinkQuery;
    uint32 Id = lua_isnumber(L, 1) ? ItemId(L, 1) : 0;
    if (LinkStart >= 0)
    {
        if (!LinkQuery.Parse(Query, LinkStart)) return nullptr;
        Id = LinkQuery.Entry;
    }
    const auto* Player = Context.EntityManager->GetLocalPlayer();
    if (!Player) return nullptr;
    const auto Match = [&](const FWowItemEntity* Item)
    {
        if (!Item || Item->GetOwnerGuid() != Player->Guid || Item->GetStackCount() <= 0
            || (Item->GetMaxDurability() && !Item->GetDurability() && !Item->IsWrapped())
            || Context.ConnectionManager->IsItemInTrade(Item->Guid)
            || Context.ConnectionManager->IsItemInOutgoingMail(Item->Guid) || WowLuaApi::IsSocketingItemLocked(&Context, Item->Guid))
            return false;
        if (Id) return Item->Entry == Id && (LinkStart < 0 || ItemMatchesLink(*Item,
            Context.ConnectionManager->PacketHandler.ItemTemplates.Find(Item->Entry), LinkQuery));
        const auto* Info = Template(&Context, Item->Entry);
        return Info && ItemName(*Info, int32(Item->GetField(ItemField::RANDOM_PROPERTIES_ID))).StartsWith(Query, ESearchCase::IgnoreCase);
    };
    for (int32 Bag = 0; Bag <= 4; ++Bag)
    {
        if (Bag > 0)
            if (const auto* Container = Context.EntityManager->FindItem(Player->GetBagGuid(Bag)); Match(Container))
                return Container;
        const int32 Size = Slots(&Context, Bag);
        for (int32 Slot = 1; Slot <= Size; ++Slot)
            if (const auto* Item = BagItem(&Context, Bag, Slot); Match(Item)) return Item;
    }
    // The originals search keyring/currency before equipment and never search stored bank items.
    for (int32 Slot = 87; Slot <= 150; ++Slot)
        if (const auto* Item = Equipped(&Context, Slot); Match(Item)) return Item;
    for (int32 Slot = 1; Slot <= 19; ++Slot)
        if (const auto* Item = Equipped(&Context, Slot); Match(Item)) return Item;
    return nullptr;
}

int SpellTargetItem(lua_State* L)
{
    auto* Context = WowLuaApi::GetContext(L);
    if (Context && Context->ConnectionManager && Context->EntityManager && Context->ConnectionManager->HasPendingItemSpell())
    {
        if (!lua_isstring(L, 1)) return luaL_error(L, "Usage: SpellTargetItem(itemID|name|itemlink)");
        if (const auto* Item = FindCarriedItemByQuery(L, *Context)) UseLocalItemSpell(*Context, *Item);
    }
    return 0;
}

// Argument errors in Lua 5.1 can longjmp. Keep the row allocation out of
// the registered validation frames.
FORCENOINLINE int PushCurrencyListItem(lua_State* L, int32 Index)
{
    if (Index < 1) return PushAbsentCurrency(L, 9);
    const auto Rows = CurrencyDisplayRows(L);
    return Rows.IsValidIndex(Index - 1) ? PushCurrencyInfo(L, Rows[Index - 1], false) : PushAbsentCurrency(L, 9);
}

FORCENOINLINE int PushWatchedCurrency(lua_State* L, int32 Index)
{
    if (const uint32 Id = BackpackCurrencyAt(L, Index))
        return PushCurrencyInfo(L, {nullptr, Id}, true);
    return PushAbsentCurrency(L, 5);
}

FORCENOINLINE void SetCurrencyCategoryExpanded(lua_State* L, int32 Index, bool bExpanded)
{
    if (Index < 1) return;
    auto* Context = WowLuaApi::GetContext(L);
    const auto Rows = CurrencyDisplayRows(L);
    if (!Context || !Rows.IsValidIndex(Index - 1) || !Rows[Index - 1].Header) return;
    const uint32 Category = Rows[Index - 1].Header->Id;
    if (bExpanded)
        Context->CollapsedCurrencyCategories.Remove(Category);
    else
        Context->CollapsedCurrencyCategories.Add(Category);
}

FORCENOINLINE void SetCurrencyFlag(lua_State* L, int32 Index, bool bBackpack, bool bEnabled)
{
    const uint32 Item = CurrencyAt(L, Index, false);
    if (!Item) return;
    WowLuaApi::SetUiPreference(L, CurrencyPreferenceKey(Item, bBackpack), bEnabled);
    auto* Context = WowLuaApi::GetContext(L);
    if (Context && Context->EventSystem)
        Context->EventSystem->FireEvent(TEXT("CURRENCY_DISPLAY_UPDATE"));
}

// Lua 5.1 reports argument errors with longjmp. Keep the validation entry
// separate from MSVC frames that unwind FString and conversion temporaries.
FORCENOINLINE int PushItemGem(lua_State* L, int32 Socket)
{
    const FString Query = UTF8_TO_TCHAR(lua_tostring(L, 1));
    const int32 LinkStart = Query.Find(TEXT("item:"), ESearchCase::CaseSensitive);
    auto* Context = WowLuaApi::GetContext(L);
    uint32 EnchantId = 0;
    if (LinkStart >= 0)
    {
        FItemTargetLink Reference;
        if (Reference.Parse(Query, LinkStart)) EnchantId = Reference.Fields[FirstSocket + Socket].Get(0);
    }
    else if (Context && Context->ConnectionManager && Context->EntityManager && !lua_isnumber(L, 1))
    {
        if (const auto* Item = FindCarriedItemByQuery(L, *Context)) EnchantId = Item->GetEnchantmentId(2 + Socket);
    }
    const auto* Enchant = FDbcStore::Get().ItemUi().Enchant(EnchantId);
    const auto* Gem = Enchant ? Template(Context, Enchant->Gem) : nullptr;
    if (!Gem) return 0;
    lua_pushstring(L, TCHAR_TO_UTF8(*Gem->Name));
    lua_pushstring(L, TCHAR_TO_UTF8(*DetailedItemLink(Context, Gem, Enchant->Gem, {})));
    return 2;
}

int GetItemGem(lua_State* L)
{
    if (!lua_isstring(L, 1) || !lua_isnumber(L, 2))
        return luaL_error(L, "Usage: GetItemGem(name|itemlink, index)");
    const double Index = lua_tonumber(L, 2);
    if (!(Index >= 1 && Index < 4)) return 0;
    return PushItemGem(L, int32(Index) - 1);
}

int Info(lua_State* L)
{
    auto* C = WowLuaApi::GetContext(L);
    const FString Query = lua_isstring(L, 1) ? FString(UTF8_TO_TCHAR(lua_tostring(L, 1))) : FString();
    const int32 LinkStart = Query.Find(TEXT("item:"), ESearchCase::CaseSensitive);
    FItemTargetLink Reference;
    const bool bLinkedItem = LinkStart >= 0 && Reference.Parse(Query, LinkStart);
    const uint32 Id = bLinkedItem ? Reference.Entry : ItemId(L, 1);
    const auto* T = Template(C, Id);
    if(!T) { lua_pushnil(L); return 1; }
    static const TCHAR* Classes[]={TEXT("Consumable"),TEXT("Container"),TEXT("Weapon"),TEXT("Gem"),TEXT("Armor"),TEXT("Reagent"),TEXT("Projectile"),TEXT("Trade Goods"),TEXT("Generic"),TEXT("Recipe"),TEXT("Money"),TEXT("Quiver"),TEXT("Quest"),TEXT("Key"),TEXT("Permanent"),TEXT("Miscellaneous"),TEXT("Glyph")};
    const auto Fields = Reference.Attributes();
    const FString Name = bLinkedItem ? ItemName(*T, Fields.Property) : T->Name;
    const FString ItemLink = bLinkedItem ? DetailedItemLink(C, T, Id, Fields) : Link(T, Id);
    lua_pushstring(L, TCHAR_TO_UTF8(*Name)); lua_pushstring(L, TCHAR_TO_UTF8(*ItemLink));
    lua_pushinteger(L,T->Quality); lua_pushinteger(L,T->ItemLevel); lua_pushinteger(L,T->RequiredLevel);
    const auto* Class=FDbcStore::Get().ItemUi().ClassName(T->Class); const auto* Subclass=FDbcStore::Get().ItemUi().SubclassName(T->Class,T->Subclass);
    lua_pushstring(L,Class?TCHAR_TO_UTF8(**Class):TCHAR_TO_UTF8((T->Class<UE_ARRAY_COUNT(Classes)?Classes[T->Class]:TEXT("Miscellaneous"))));
    lua_pushstring(L,Subclass?TCHAR_TO_UTF8(**Subclass):""); lua_pushinteger(L,T->MaxStack); lua_pushstring(L,TCHAR_TO_UTF8(EquipType(T->InventoryType)));
    lua_pushstring(L,TCHAR_TO_UTF8(*Icon(T))); lua_pushinteger(L,T->SellPrice); return 11;
}

template <UWowConnectionManager::EItemSpellConfirmation Kind>
int ConfirmItemSpell(lua_State* L)
{
    if constexpr (Kind == UWowConnectionManager::EItemSpellConfirmation::Refund)
        if (lua_tointeger(L, 1) != 1) return 0;
    if constexpr (Kind == UWowConnectionManager::EItemSpellConfirmation::Tradeability)
        if (!lua_isstring(L, 1) || FCStringAnsi::Strcmp(lua_tostring(L, 1), "itemenchant") != 0) return 0;
    if (const auto* Context = WowLuaApi::GetContext(L); Context && Context->ConnectionManager)
        Context->ConnectionManager->ConfirmItemSpell(Kind);
    return 0;
}
}

namespace
{
void ShowLinkedItem(lua_State* L, FWowLuaContext* Context, int64 Handle, const FWowItemTemplate* Definition,
    uint32 Id, const FString& Link, const TArray<FString>& Parts)
{
    FWowItemEntity LinkedItem;
    if (Parts.Num() > 1 && Parts[0] == TEXT("item") && ParseItemLinkFields(Parts, Id, LinkedItem))
    {
        const FString Attributes = Link.Mid(Parts[1].Len() + 6);
        ItemTooltip(L, Context, Handle, Definition, Id, &LinkedItem, EItemTooltipView::Hyperlink, nullptr, &Attributes);
    }
    else
        ItemTooltip(L, Context, Handle, Definition, Id, nullptr, EItemTooltipView::Hyperlink);
}
}

int WowLuaApi::SetHyperlinkTooltip(lua_State* L)
{
    auto* C=GetContext(L); if(!C || !C->FrameManager) return 0;
    FString Link=UTF8_TO_TCHAR(luaL_checkstring(L,2)); const int32 Header=Link.Find(TEXT("|H")); if(Header>=0) Link=Link.Mid(Header+2);
    const int32 End=Link.Find(TEXT("|h")); if(End>=0) Link.LeftInline(End);
    if (Link.StartsWith(TEXT("trade:"), ESearchCase::CaseSensitive))
    {
        C->FrameManager->TooltipClearLines(Handle(L));
        C->FrameManager->SetFrameVisible(Handle(L), false);
        TryOpenTradeSkillLink(L, Link);
        return 0;
    }
    TArray<FString> Parts; Link.ParseIntoArray(Parts,TEXT(":"),false);
    const uint32 Id = Parts.Num() > 1 ? FCString::Strtoui64(*Parts[1],nullptr,10) : Parts.Num() == 1 && !Parts[0].IsEmpty() ? ItemId(L,2) : 0;
    if (Parts.Num() > 1 && Parts[0] == TEXT("quest") && Id)
    {
        if (ShowQuestHyperlinkTooltip(L, Handle(L), Id)) return 0;
    }
    else if (Parts.Num() > 1 && Parts[0] == TEXT("achievement"))
    {
        if (SetAchievementTooltip(L, Id)) return 0;
    }
    else if(Parts.Num()>1 && (Parts[0]==TEXT("spell") || Parts[0]==TEXT("enchant") || Parts[0]==TEXT("talent")))
    {
        uint32 Spell=Id;
        if(Parts[0]==TEXT("talent")) { const auto* Talent=FDbcStore::Get().Talents().GetById(Id); const int32 Rank=Parts.Num()>2?FMath::Clamp(FCString::Atoi(*Parts[2])+1,1,5):1; Spell=Talent?Talent->RankID[Rank-1]:0; }
        if(const auto* Row=FDbcStore::Get().Spells().GetById(Spell)) { const auto* Player=C->EntityManager?C->EntityManager->GetLocalPlayer():nullptr; C->FrameManager->TooltipSetSpell(Handle(L),Row->ID,Player?Player->GetLevel():1); return 0; }
    }
    else if (Id && (Parts.Num() == 1 || Parts[0] == TEXT("item") || Parts[0] == TEXT("currency")))
    {
        ShowLinkedItem(L, C, Handle(L), Template(C, Id), Id, Link, Parts);
        return 0;
    }
    C->FrameManager->TooltipClearLines(Handle(L)); C->FrameManager->SetFrameVisible(Handle(L),false);
    return 0;
}
namespace
{
bool IsEquippedTooltipInstance(const FWowLuaContext* C, const FTooltipState* State)
{
    if (!State || !State->ItemGuid || !C || !C->EntityManager) return false;
    const auto* Player = C->EntityManager->GetLocalPlayer();
    if (!Player) return false;
    for (uint8 Slot = 0; Slot < 19; ++Slot)
        if (Player->GetEquipmentItemGuid(Slot) == State->ItemGuid) return true;
    return false;
}
}

int WowLuaApi::IsTooltipEquippedItem(lua_State* L)
{
    const auto* C = GetContext(L);
    const FWowFrameManager* Frames = C ? C->FrameManager : nullptr;
    const auto* State = Frames ? Frames->GetTooltipState(Handle(L)) : nullptr;
    if (IsEquippedTooltipInstance(C, State)) lua_pushinteger(L, 1);
    else lua_pushnil(L);
    return 1;
}

void WowLuaApi::UpdateItemComparisons(lua_State* L)
{
    auto* C=GetContext(L); if(!C || !C->FrameManager) return;
    const int32 Top=lua_gettop(L);
    const auto Call=[&](int32 Args,int32 Results)->bool
    {
        if(lua_pcall(L,Args,Results,0)==0) return true;
        UE_LOG(LogWowLuaFrame,Warning,TEXT("Item comparison: %s"),UTF8_TO_TCHAR(lua_tostring(L,-1))); lua_pop(L,1); return false;
    };
    lua_getglobal(L,"GameTooltip"); if(!lua_istable(L,-1)) { lua_settop(L,Top); return; }
    const int32 Tip=lua_gettop(L); lua_getfield(L,Tip,"__handle"); const int64 H=lua_tointeger(L,-1); lua_pop(L,1);
    const auto* State=C->FrameManager->GetTooltipState(H);
    bool Compare=false,Shift=false;
    if(State && State->ItemId && C->FrameManager->IsFrameVisible(H))
    {
        const bool bEquipped = IsEquippedTooltipInstance(C, State);
        lua_getglobal(L,"IsModifiedClick"); lua_pushstring(L,"COMPAREITEMS");
        if(Call(1,1)) { Shift=lua_toboolean(L,-1)!=0; lua_pop(L,1); }
        Compare=Shift;
        if (!Compare && !bEquipped)
        {
            lua_getglobal(L, "GetCVar");
            lua_pushliteral(L, "alwaysCompareItems");
            if (Call(1, 1))
            {
                const char* Value = lua_tostring(L, -1);
                Compare = Value && FCStringAnsi::Atoi(Value) != 0;
                lua_pop(L, 1);
            }
        }
    }
    if(Compare)
    {
        lua_getglobal(L,"GameTooltip_ShowCompareItem");
        if(lua_isfunction(L,-1)) { lua_pushvalue(L,Tip); lua_pushboolean(L,Shift); Call(2,0); }
        else lua_pop(L,1);
    }
    else
    {
        lua_getfield(L,Tip,"shoppingTooltips");
        if(lua_istable(L,-1))
        {
            const int32 Shopping=lua_gettop(L); lua_pushnil(L);
            while(lua_next(L,Shopping))
            {
                if(lua_istable(L,-1))
                {
                    lua_getfield(L,-1,"__handle"); const int64 Other=lua_tointeger(L,-1); lua_pop(L,1);
                    if(C->FrameManager->IsFrameVisible(Other)) C->FrameManager->SetFrameVisible(Other,false);
                }
                lua_pop(L,1);
            }
        }
    }
    lua_pushboolean(L,Compare); lua_setfield(L,Tip,"comparing"); lua_settop(L,Top);
}

void WowLuaApi::UpdateCurrencyState(lua_State* L)
{
    auto* Context = GetContext(L);
    if (!Context || !Context->EventSystem || !Context->ConnectionManager || !Context->EntityManager) return;
    const auto* Player = Context->EntityManager->GetLocalPlayer();
    if (!Player)
    {
        Context->CurrencyPlayer = 0;
        Context->CollapsedCurrencyCategories.Reset();
        return;
    }

    // MainMenuBar reveals the currency tab on discovery. Subsequent stack
    // changes and late template replies must refresh the existing rows too.
    const bool bEntering = Context->CurrencyPlayer != Player->Guid;
    if (bEntering && Context->CurrencyPlayer) Context->CollapsedCurrencyCategories.Reset();
    const uint64 Known = Player->GetField64(PlayerField::BASE + 0x01E4);
    const bool bListChanged = Known != Context->KnownCurrencies;
    bool bBalanceChanged = false;
    uint64 Loaded = 0;
    if (Known)
    {
        const auto& Store = FDbcStore::Get();
        if (!Store.IsDeferredLoaded()) return;
        for (const auto& Row : Store.Currencies())
        {
            const uint64 Mask = 1ULL << (Row.Bit - 1);
            if (!(Known & Mask)) continue;
            if (Context->ConnectionManager->PacketHandler.ItemTemplates.Contains(Row.Item)) Loaded |= Mask;
            int32& Previous = Context->CurrencyBalances[Row.Bit - 1];
            const int32 Count = CurrencyCount(Context, Row.Item);
            bBalanceChanged |= Count != Previous;
            Previous = Count;
        }
    }
    const bool bRefresh = bEntering || bBalanceChanged || Loaded != Context->LoadedCurrencies;
    Context->CurrencyPlayer = Player->Guid;
    Context->KnownCurrencies = Known;
    Context->LoadedCurrencies = Loaded;
    if (bListChanged && !bEntering)
        Context->EventSystem->FireEvent(TEXT("KNOWN_CURRENCY_TYPES_UPDATE"));
    else if (bRefresh)
        Context->EventSystem->FireEvent(TEXT("CURRENCY_DISPLAY_UPDATE"));
}

void WowLuaApi::UpdateDynamicItemTooltips(lua_State* L)
{
    auto* Context = GetContext(L);
    if (!Context || !Context->FrameManager || !Context->EntityManager) return;
    auto& Frames = *Context->FrameManager;
    const auto& Entities = *Context->EntityManager;
    for (const int64 Handle : Frames.GetVisibleDynamicItemTooltips())
    {
        auto* State = Frames.GetTooltipState(Handle);
        if (!State) continue;
        if (State->bPendingQuestItem && Context->ConnectionManager)
        {
            // The server can reply after the cursor has stopped moving. Use the
            // current tooltip's item, independent of the selected journal row.
            const uint32 Id = State->ItemId;
            if (const auto* Item = Context->ConnectionManager->PacketHandler.ItemTemplates.Find(Id))
                ItemTooltip(L, Context, Handle, Item, Id, nullptr, EItemTooltipView::QuestPreview);
            continue;
        }
        if (State->PendingHyperlinkAttributes && Context->ConnectionManager)
        {
            // A click can open ItemRefTooltip before SMSG_ITEM_QUERY_SINGLE_RESPONSE.
            // Rebuild only this still-visible link, without another request or mouse event.
            const uint32 Id = State->ItemId;
            if (const auto* Definition = Context->ConnectionManager->PacketHandler.ItemTemplates.Find(Id))
            {
                FString Link = FString::Printf(TEXT("item:%u"), Id);
                const FString& Attributes = State->PendingHyperlinkAttributes.GetValue();
                if (!Attributes.IsEmpty()) Link += TEXT(":") + Attributes;
                TArray<FString> Parts;
                Link.ParseIntoArray(Parts, TEXT(":"), false);
                ShowLinkedItem(L, Context, Handle, Definition, Id, Link, Parts);
            }
            continue;
        }
        if (State->IndexedItem)
        {
            UpdateIndexedItemTooltip(L, *Context, Handle, State->IndexedItem.GetValue(), false);
            State = Frames.GetTooltipState(Handle);
            if (!State || !Frames.IsFrameVisible(Handle)) continue;
        }
        if (State->PendingProfessionItem && Context->ConnectionManager &&
            Context->ConnectionManager->PacketHandler.ItemTemplates.Contains(State->ItemId))
        {
            const auto Pending = State->PendingProfessionItem.GetValue();
            ShowProfessionItemTooltip(L, Handle, State->ItemId, Pending.MinimumCount, Pending.MaximumCount, Pending.bBaseCharges);
            continue;
        }
        if (Context->ConnectionManager && !State->PendingSetMembers.IsEmpty())
        {
            const auto& Templates = Context->ConnectionManager->PacketHandler.ItemTemplates;
            const int32 Resolved = State->PendingSetMembers.RemoveAllSwap([&](const auto& Row)
            {
                const auto* Item = Templates.Find(Row.Value);
                if (!Item) return false;
                if (State->Lines.IsValidIndex(Row.Key))
                    State->Lines[Row.Key].Text = TEXT("  ") + Item->Name;
                return true;
            }, EAllowShrinking::No);
            if (Resolved)
            {
                Frames.TooltipUpdateDisplay(Handle);
                State = Frames.GetTooltipState(Handle);
            }
        }
        if (!State->TimedItemGuid || !State->Lines.IsValidIndex(State->ItemDurationLine)) continue;
        if (!Entities.FindItem(State->TimedItemGuid))
        {
            Frames.TooltipClearLines(Handle);
            Frames.SetFrameVisible(Handle, false);
            continue;
        }

        const uint32 Seconds = Entities.GetItemLifetimeSecondsLeft(State->TimedItemGuid);
        if (Seconds == State->ItemDurationDisplaySeconds) continue;
        State->ItemDurationDisplaySeconds = Seconds;
        FString Text = FormatTooltipDuration(L, TEXT("ITEM_DURATION"), Seconds);
        auto& Line = State->Lines[State->ItemDurationLine];
        if (Line.Text == Text) continue;
        Line.Text = MoveTemp(Text);
        Frames.TooltipUpdateDisplay(Handle);
    }
}
int WowLuaApi::SetHyperlinkCompareItem(lua_State* L)
{
    auto* C=GetContext(L); const uint32 Id=ItemId(L,2); const int32 Index=luaL_optinteger(L,3,1)-1;
    const int64 H=Handle(L);
    const auto Fail=[&] { if(C && C->FrameManager) { C->FrameManager->TooltipClearLines(H); C->FrameManager->SetFrameVisible(H,false); } lua_pushnil(L); return 1; };
    const auto* Incoming=Template(C,Id);
    if(!C || !C->FrameManager || !Incoming || Index<0 || Index>1) return Fail();
    // 3.3.5 equipment masks. Containers are outside the 19 equipped-item slots.
    static const uint32 Masks[]={0,1,2,4,8,16,32,64,128,256,512,3072,12288,98304,65536,131072,16384,98304,7864320,262144,16,98304,98304,65536,0,131072,131072,0,131072};
    const uint32 Mask=Incoming->InventoryType<UE_ARRAY_COUNT(Masks)?Masks[Incoming->InventoryType]:0;
    TArray<FWowItemEntity*> Candidates;
    auto* Main=Equipped(C,16); auto* Off=Equipped(C,17);
    if(Mask&0x18000)
    {
        if((Mask&0x18000)==0x18000 || Incoming->InventoryType==17)
        {
            if(Main && Off && Main!=Off) { Candidates.Add(Off); Candidates.Add(Main); }
            else if(Main || Off) Candidates.Add(Main?Main:Off);
        }
        else if(Mask&0x8000) { if(Main) Candidates.Add(Main); }
        else if(Off) Candidates.Add(Off);
        else if(Main) { const auto* T=Template(C,Main->Entry); if(T && T->InventoryType==17) Candidates.Add(Main); }
    }
    else for(int32 Slot=0;Slot<19;++Slot) if(Mask&(1u<<Slot)) if(auto* Item=Equipped(C,Slot+1)) Candidates.Add(Item);
    if(!Candidates.IsValidIndex(Index)) return Fail();
    auto* Item=Candidates[Index]; const auto* Current=Template(C,Item->Entry); if(!Current) return Fail();
    ItemTooltip(L,C,H,Current,Item->Entry,Item,EItemTooltipView::Comparison);
    if(lua_istable(L,5))
    {
        lua_getfield(L,5,"__handle"); const auto* Source=C->FrameManager->GetTooltipState(lua_tointeger(L,-1)); lua_pop(L,1);
        if(Source && Source->ItemId==Id)
        {
            const auto Delta=ItemDelta(Incoming,Current); TArray<FString> Keys; Delta.GetKeys(Keys); Keys.Sort();
            bool Header=false;
            for(const auto& Key:Keys) if(const float Value=Delta[Key]; !FMath::IsNearlyZero(Value))
            {
                if(!Header)
                {
                    C->FrameManager->TooltipAddLine(H,TEXT(" "),1,1,1,false);
                    C->FrameManager->TooltipAddLine(H,Localized(L,TEXT("ITEM_DELTA_DESCRIPTION"),TEXT("If you replace this item, the following stat changes will occur:")),1,.82f,0,true); Header=true;
                }
                const bool Positive=Value>0;
                const FString Amount=Key==TEXT("ITEM_MOD_DAMAGE_PER_SECOND_SHORT")?FString::Printf(TEXT("%+.1f"),Value):FString::Printf(TEXT("%+d"),FMath::RoundToInt(Value));
                C->FrameManager->TooltipAddLine(H,Amount+TEXT(" ")+StatLabel(L,Key),Positive?0:1,Positive?1:.1f,0,false);
            }
        }
    }
    lua_pushboolean(L,1); return 1;
}
int WowLuaApi::TryOnItem(lua_State* L)
{
    auto* C=GetContext(L); const uint32 Id=ItemId(L,2); const auto* T=Template(C,Id);
    if(C && C->FrameManager && C->FrameManager->OnModelTryOn && T && T->InventoryType) C->FrameManager->OnModelTryOn(Handle(L),Id,T->InventoryType);
    return 0;
}
int WowLuaApi::SetActionTooltip(lua_State* L)
{
    auto* C=GetContext(L); const int32 Slot=luaL_checkinteger(L,2)-1; if(!C || !C->ConnectionManager || !C->FrameManager || Slot < 0 || Slot >= 144) return 0;
    auto& Handler = C->ConnectionManager->PacketHandler;
    const uint32 Packed=C->ConnectionManager->GetActionSlotData(Slot),Id=Packed&0xffffff;
    if ((Packed >> 24) == FWowEquipmentSet::ActionType)
    {
        const auto* Set = C->ConnectionManager->PacketHandler.FindEquipmentSet(Id);
        if (!Set) return 0;
        lua_pushstring(L, TCHAR_TO_UTF8(*Set->Name));
        lua_replace(L, 2);
        WowLuaApi::SetEquipmentSetTooltip(L);
        lua_pushboolean(L, 1);
        return 1;
    }
    if((Packed>>24)==64) { lua_pushboolean(L,FWowMacros::SetActionTooltip(L,Handle(L),Id)); return 1; }
    if((Packed>>24)==128) ItemTooltip(L,C,Handle(L),Template(C,Id),Id);
    else
    {
        const bool bVehicle = Slot >= UWowConnectionManager::VehicleActionStart &&
            Handler.HasControlledVehicleActionBar() && Slot < UWowConnectionManager::VehicleActionStart + UWowConnectionManager::VehicleActionCount;
        const auto* Unit = bVehicle ? Handler.EntityManager.FindUnit(Handler.PetActionBar.PetGuid)
            : Handler.EntityManager.GetLocalPlayer();
        C->FrameManager->TooltipSetSpell(Handle(L), Id, Unit ? Unit->GetLevel() : 1);
    }
    lua_pushboolean(L,Id!=0); return 1;
}
void WowLuaApi::UpdateInventoryAlerts(lua_State* L)
{
    auto* C = GetContext(L);
    const auto* Player = C && C->EntityManager ? C->EntityManager->GetLocalPlayer() : nullptr;
    if (!Player) return;

    // PaperDollInfoFrame uses a compact list, skipping neck, shirt, rings, trinkets and back.
    constexpr int32 Slots[] = {1, 3, 5, 6, 7, 8, 9, 10, 16, 17, 18};
    static_assert(UE_ARRAY_COUNT(Slots) + 1 == UE_ARRAY_COUNT(C->InventoryAlerts));
    bool Changed = false, Low = false, Broken = false;
    for (int32 Index = 0; Index < int32(UE_ARRAY_COUNT(Slots)); ++Index)
    {
        uint8 Status = 0;
        if (const auto* Item = Equipped(C, Slots[Index]))
        {
            const uint32 Flags = Item->GetField(ItemField::FLAGS);
            if (Flags & 0x10) Status = 2;
            else if (!(Flags & 0x08) && Item->GetField(ItemField::MAX_DURABILITY))
            {
                const uint32 Remaining = Item->GetField(ItemField::DURABILITY);
                Status = Remaining == 0 ? 2 : Remaining <= 5 ? 1 : 0;
                Low |= Status == 1;
                Broken |= Status == 2;
            }
        }
        Changed |= C->InventoryAlerts[Index] != Status;
        C->InventoryAlerts[Index] = Status;
    }

    const uint32 Ammo = Player->GetField(PlayerField::AMMO_ID);
    uint64 Count = 0;
    if (Ammo)
        for (const auto* Item : C->EntityManager->GetInventoryItems(false))
            if (Item->Entry == Ammo) Count += Item->GetField(ItemField::STACK_COUNT);
    const uint8 AmmoStatus = Ammo && Count <= 20 ? 1 : 0;
    Changed |= C->InventoryAlerts[11] != AmmoStatus;
    C->InventoryAlerts[11] = AmmoStatus;
    // The stock C++ tutorial indices 35/36 are exposed to FrameXML as 36/37.
    if (Low) TriggerTutorial(L, 36);
    if (Broken) TriggerTutorial(L, 37);
    if (C->EventSystem)
    {
        if (Changed) C->EventSystem->FireEvent(TEXT("UPDATE_INVENTORY_ALERTS"));
        C->EventSystem->FireEvent(TEXT("UPDATE_INVENTORY_DURABILITY"));
    }
}

void WowLuaApi::RegisterItemApi(lua_State* L)
{
    RegisterItem(L, "GetInventoryAlertStatus", [](lua_State* S) -> int {
        const auto* C = GetContext(S);
        const int32 Index = luaL_checkinteger(S, 1);
        lua_pushinteger(S, C && Index >= 1 && Index <= int32(UE_ARRAY_COUNT(C->InventoryAlerts)) ? C->InventoryAlerts[Index - 1] : 0);
        return 1;
    });
    RegisterItem(L, "GetWeaponEnchantInfo", GetWeaponEnchantInfo);
    RegisterItem(L, "PickupItem", PickupVirtualItem);
    RegisterItem(L, "SpellTargetItem", SpellTargetItem);
    using EItemConfirmation = UWowConnectionManager::EItemSpellConfirmation;
    RegisterItem(L, "ReplaceEnchant", ConfirmItemSpell<EItemConfirmation::Replace>);
    RegisterItem(L, "BindEnchant", ConfirmItemSpell<EItemConfirmation::Bind>);
    RegisterItem(L, "EndRefund", ConfirmItemSpell<EItemConfirmation::Refund>);
    RegisterItem(L, "EndBoundTradeable", ConfirmItemSpell<EItemConfirmation::Tradeability>);
    RegisterItem(L, "ContainerIDToInventoryID", [](lua_State* S) -> int
    {
        const double Container = luaL_checknumber(S, 1);
        if (!(Container >= 1 && Container < 12)) return luaL_error(S, "ContainerIDToInventoryID(): invalid container ID");
        const int32 Id = int32(Container);
        lua_pushinteger(S, Id <= 4 ? Id + 19 : Id + 63);
        return 1;
    });
    RegisterItem(L, "CancelItemTempEnchantment", CancelItemTempEnchantment);
    RegisterItem(L,"SocketContainerItem",[](lua_State* S)->int {
        const int32 Bag=luaL_checkinteger(S,1), Slot=luaL_checkinteger(S,2);
        if (const auto* Item=BagItem(GetContext(S),Bag,Slot)) OpenSocketItem(S,Item->Guid);
        return 0;
    });
    RegisterItem(L,"SocketInventoryItem",[](lua_State* S)->int {
        if (const auto* Item=Equipped(GetContext(S),luaL_checkinteger(S,1))) OpenSocketItem(S,Item->Guid);
        return 0;
    });
    RegisterItem(L,"PickupBagFromSlot",[](lua_State* S)->int {
        auto* C=GetContext(S); const int32 Slot=luaL_checkinteger(S,1);
        if(C && C->ConnectionManager && ((Slot>=20 && Slot<=23) || (Slot>=68 && Slot<=74))) if(auto* Item=Equipped(C,Slot)) C->ConnectionManager->PickupBagItemCursor(255,uint8(Slot-1),Item->Entry,ItemLinkForUi(C,Item->Entry)); return 0;
    });
    RegisterItem(L,"PutItemInBag",[](lua_State* S)->int {
        auto* C=GetContext(S); const int32 Slot=luaL_checkinteger(S,1); auto* N=C?C->ConnectionManager:nullptr;
        const bool Valid=(Slot>=20 && Slot<=23) || (Slot>=68 && Slot<=74 && N && N->PacketHandler.CurrentBankerGuid);
        const bool Held=N && N->HasCursorItemPayload();
        if(Valid && Held) { if(Equipped(C,Slot)) N->PlaceCursorIntoFirstFreeContainerSlot(uint8(Slot-1)); else N->PlaceCursorIntoContainerSlot(255,uint8(Slot-1)); }
        lua_pushboolean(S,Held); return 1;
    });
    RegisterItem(L,"GetContainerItemPurchaseInfo",[](lua_State* S)->int {
        auto* C=GetContext(S); auto* Item=PurchaseItem(S,C,3); const auto* Info=RefundInfo(C,Item); if(!Info) return 0;
        int32 Count=0; for(uint32 Id:Info->Items) Count+=Id!=0;
        lua_pushinteger(S,Info->Money); lua_pushinteger(S,Info->Honor); lua_pushinteger(S,Info->Arena); lua_pushinteger(S,Count); lua_pushinteger(S,C->ConnectionManager->PacketHandler.ItemRefundSeconds(Item->Guid)); return 5;
    });
    RegisterItem(L,"GetContainerItemPurchaseItem",[](lua_State* S)->int {
        auto* C=GetContext(S); const auto* Info=RefundInfo(C,PurchaseItem(S,C,4)); int32 Wanted=luaL_checkinteger(S,3);
        if(Info) for(int32 I=0;I<5;++I) if(Info->Items[I] && --Wanted==0) { lua_pushstring(S,TCHAR_TO_UTF8(*ItemIconForUi(C,Info->Items[I]))); lua_pushinteger(S,Info->Counts[I]); lua_pushstring(S,TCHAR_TO_UTF8(*ItemLinkForUi(C,Info->Items[I]))); return 3; } return 0;
    });
    RegisterItem(L,"ContainerRefundItemPurchase",[](lua_State* S)->int { auto* C=GetContext(S); auto* Item=PurchaseItem(S,C,3); if(RefundInfo(C,Item)) C->ConnectionManager->SendItemRefund(Item->Guid); return 0; });
    RegisterItem(L,"CursorCanGoInSlot",[](lua_State* S)->int {
        auto* C = GetContext(S);
        const int32 Slot = luaL_checkinteger(S, 1) - 1;
        const auto* Connection = C ? C->ConnectionManager : nullptr;
        const auto* Item = Connection ? Connection->GetCursorItem() : nullptr;
        if (Slot == -1)
        {
            const auto* T = Item ? Template(C, Item->Entry) : nullptr;
            lua_pushboolean(S, (Connection && Connection->GetCursorAmmo()) || (T && T->Class == 6));
            return 1;
        }
        const uint32 Id = Item ? Item->Entry : Connection ? Connection->GetCursorMerchantItemId() : 0;
        lua_pushboolean(S, CanPlaceEquipmentInSlot(C, Template(C, Id), Slot));
        return 1;
    });
    RegisterItem(L, "HasWandEquipped", [](lua_State* S)->int
    {
        constexpr int32 RangedSlot = 18;
        constexpr uint32 WandSubclass = 19;
        auto* Context = GetContext(S);
        const auto* Item = Equipped(Context, RangedSlot);
        const auto* Definition = Item ? Template(Context, Item->Entry) : nullptr;
        if (Definition && Definition->Subclass == WandSubclass) lua_pushinteger(S, 1);
        else lua_pushnil(S);
        return 1;
    });
    RegisterItem(L,"GetInventoryItemsForSlot",InventoryItemsForSlot);
    RegisterItem(L,"GetItemCount",[](lua_State* S)->int { auto* C=GetContext(S); const uint32 Id=ItemId(S,1); uint64 Count=0; if(C && C->EntityManager && Id) for(const auto* Item:C->EntityManager->GetInventoryItems(lua_toboolean(S,2)!=0)) if(Item->Entry==Id) Count+=FMath::Max(1,Item->GetStackCount()); lua_pushnumber(S,double(Count)); return 1; });
    RegisterItem(L,"IsDressableItem",[](lua_State* S)->int { const auto* T=Template(GetContext(S),ItemId(S,1)); if(T && T->InventoryType) lua_pushboolean(S,1); else lua_pushnil(S); return 1; });
    RegisterItem(L,"GetItemStats",[](lua_State* S)->int { const auto* T=Template(GetContext(S),ItemId(S,1)); return T?PushStats(S,ItemStats(T),2):0; });
    RegisterItem(L,"GetItemStatDelta",[](lua_State* S)->int { auto* C=GetContext(S); const auto* A=Template(C,ItemId(S,1)); const auto* B=Template(C,ItemId(S,2)); return A && B?PushStats(S,ItemDelta(A,B),3):0; });
    RegisterItem(L,"IsItemAction",[](lua_State* S)->int { auto* C=GetContext(S); const int32 I=luaL_checkinteger(S,1)-1; lua_pushboolean(S,C && C->ConnectionManager && (C->ConnectionManager->GetActionSlotData(I)>>24)==128); return 1; });
    RegisterItem(L,"GetActionCount",[](lua_State* S)->int {
        auto* C=GetContext(S); const int32 I=luaL_checkinteger(S,1)-1; int32 Count=0;
        if(C && C->ConnectionManager && C->EntityManager)
        { const uint32 Action=C->ConnectionManager->GetActionSlotData(I); if((Action>>24)==128) for(const auto* Item:C->EntityManager->GetInventoryItems()) if(Item->Entry==(Action&0xffffff)) Count+=FMath::Max(Item->GetStackCount(),1); }
        lua_pushinteger(S,Count); return 1;
    });
    RegisterItem(L,"UseInventoryItem",[](lua_State* S)->int {
        auto* C=GetContext(S);
        if (C && C->ConnectionManager && C->ConnectionManager->HasPendingWorldItemSpell()) return 0;
        const int32 Slot=luaL_checkinteger(S,1); const auto* Item=Equipped(C,Slot);
        const auto* T=Item?Template(C,Item->Entry):nullptr; uint64 Target;
        if(C && C->ConnectionManager && T && ItemTarget(S,2,Target)) {
            if(T->StartQuest) C->ConnectionManager->SendItemQuestQuery(Item->Guid,T->StartQuest);
            else if (T->PageText || Item->HasLetterText()) C->ConnectionManager->SendReadItem(255, Slot-1, Item->Guid);
            else if(T->UseSpellId) C->ConnectionManager->SendUseItem(255,Slot-1,Item->Guid,T->UseSpellId,Target);
        }
        return 0;
    });
    RegisterItem(L,"GetItemSpell",[](lua_State* S)->int {auto* C=GetContext(S); const auto* T=Template(C,ItemId(S,1)); const auto* Spell=T?FDbcStore::Get().Spells().GetById(T->UseSpellId):nullptr; if(!Spell) return 0; lua_pushstring(S,TCHAR_TO_UTF8(*Spell->SpellName)); lua_pushinteger(S,T->UseSpellId); return 2;});
    RegisterItem(L,"IsEquippableItem",[](lua_State* S)->int {const auto* T=Template(GetContext(S),ItemId(S,1)); lua_pushboolean(S,T && T->InventoryType!=0); return 1;});
    RegisterItem(L,"IsEquippedItem",[](lua_State* S)->int {auto* C=GetContext(S); const uint32 Id=ItemId(S,1); const auto* P=C && C->EntityManager?C->EntityManager->GetLocalPlayer():nullptr; bool Found=false; if(P) for(uint8 I=0;I<19;++I) if(const auto* Item=C->EntityManager->FindItem(P->GetEquipmentItemGuid(I))) Found|=Item->Entry==Id; lua_pushboolean(S,Found); return 1;});
    RegisterItem(L,"GetItemInfo",Info); RegisterItem(L,"GetContainerItemInfo",BagInfo); RegisterItem(L,"GetContainerItemLink",BagLink);
    RegisterItem(L, "GetItemGem", GetItemGem);
    RegisterItem(L, "GetQuestLogSpecialItemInfo", QuestSpecialItemInfo);
    RegisterItem(L, "GetQuestLogSpecialItemCooldown", QuestSpecialItemCooldown);
    RegisterItem(L, "IsQuestLogSpecialItemInRange", QuestSpecialItemRange);
    RegisterItem(L, "UseQuestLogSpecialItem", UseQuestSpecialItem);
    RegisterItem(L,"GetInventoryItemTexture",InventoryTexture); RegisterItem(L,"GetInventoryItemLink",InventoryLink);
    RegisterItem(L,"GetContainerNumFreeSlots",CountFreeSlots);
    RegisterItem(L,"GetContainerFreeSlots",ListFreeSlots);
    RegisterItem(L,"SetBagPortraitTexture",BagPortrait);
    RegisterItem(L,"GetItemCooldown",[](lua_State* S)->int { return PushItemCooldown(S, GetContext(S), ItemId(S, 1)); });
    RegisterItem(L,"GetInventoryItemCooldown",[](lua_State* S)->int { auto* C=GetContext(S); const auto* Item=Equipped(C,luaL_checkinteger(S,2)); return PushItemCooldown(S,C,Item?Item->Entry:0); });
    RegisterItem(L,"GetActionTexture",[](lua_State* S)->int {
        auto* C=GetContext(S); const int32 Slot=luaL_checkinteger(S,1)-1;
        if(!C || !C->ConnectionManager) { lua_pushnil(S); return 1; }
        const uint32 Packed=C->ConnectionManager->GetActionSlotData(Slot),Id=Packed&0xffffff;
        if ((Packed >> 24) == FWowEquipmentSet::ActionType)
        {
            const auto* Set = C->ConnectionManager->PacketHandler.FindEquipmentSet(Id);
            if (Set) lua_pushstring(S, TCHAR_TO_UTF8(*Set->GetIconPath()));
            else lua_pushnil(S);
            return 1;
        }
        if(!Id) { lua_pushnil(S); return 1; }
        if((Packed>>24)==128) { lua_pushstring(S,TCHAR_TO_UTF8(*Icon(Template(C,Id)))); return 1; }
        const auto* Spell=FDbcStore::Get().Spells().GetById(Id); const auto* Image=Spell?FDbcStore::Get().SpellIcons().GetById(Spell->SpellIconID):nullptr;
        if(Image) lua_pushstring(S,TCHAR_TO_UTF8(*Image->TexturePath)); else lua_pushnil(S); return 1;
    });
    RegisterItem(L,"GetActionCooldown",[](lua_State* S)->int {
        auto* C=GetContext(S); const int32 Slot=luaL_checkinteger(S,1)-1;
        uint32 Id=0;
        bool bSpellAction = false;
        if(C && C->ConnectionManager)
        {
            const auto& Handler = C->ConnectionManager->PacketHandler;
            if (Slot >= UWowConnectionManager::VehicleActionStart &&
                Slot < UWowConnectionManager::VehicleActionStart + UWowConnectionManager::VehicleActionCount &&
                Handler.HasControlledVehicleActionBar())
            {
                const int32 BarIndex = Slot - UWowConnectionManager::VehicleActionStart;
                const auto* Action = Handler.GetControlledVehicleActionSlot(BarIndex);
                const auto* Spell = Action ? FDbcStore::Get().Spells().GetById(Action->ActionId) : nullptr;
                const bool bHeld = Action && Handler.PetActionBar.HeldSpellCooldowns.Contains(Action->ActionId);
                const double Duration = Spell ? FMath::Max(Spell->RecoveryTime, Spell->CategoryRecoveryTime) / 1000. : 0.;
                const double Now = FPlatformTime::Seconds();
                const auto* Cooldown = Action ? Handler.PetActionBar.SpellCooldowns.Find(Action->ActionId) : nullptr;
                const double Remaining = Cooldown ? Cooldown->Remaining(Now) : 0.;
                const double DisplayDuration = Remaining > 0. ? FMath::Max(Duration, Remaining) : 0.;
                lua_pushnumber(S, bHeld ? Now : DisplayDuration > 0. ? Now + Remaining - DisplayDuration : 0.);
                lua_pushnumber(S, bHeld ? Duration : DisplayDuration);
                lua_pushinteger(S, bHeld ? 0 : 1);
                return 3;
            }
            const uint32 Packed=C->ConnectionManager->GetActionSlotData(Slot); Id=Packed&0xffffff;
            bSpellAction = (Packed >> 24) == 0;
            if ((Packed >> 24) == FWowEquipmentSet::ActionType) Id = 0;
            if((Packed>>24)==128) return PushItemCooldown(S,C,Id);
        }
        return PushSpellCooldown(S, Id, bSpellAction);
    });
    RegisterItem(L,"GetContainerItemCooldown",[](lua_State* S)->int { auto* C=GetContext(S); const auto* Item=BagItem(C,luaL_checkinteger(S,1),luaL_checkinteger(S,2)); return PushItemCooldown(S,C,Item?Item->Entry:0); });
    RegisterItem(L, "GetCurrencyListSize", [](lua_State* S) -> int
    {
        lua_pushinteger(S, CurrencyDisplayRows(S, true).Num());
        return 1;
    });
    RegisterItem(L, "GetCurrencyListInfo", [](lua_State* S) -> int
    {
        const int32 Index = TooltipIndex(luaL_checknumber(S, 1));
        return PushCurrencyListItem(S, Index);
    });
    RegisterItem(L, "GetBackpackCurrencyInfo", [](lua_State* S) -> int
    {
        const int32 Index = TooltipIndex(luaL_checknumber(S, 1));
        return PushWatchedCurrency(S, Index);
    });
    RegisterItem(L, "ExpandCurrencyList", [](lua_State* S) -> int
    {
        const int32 Index = TooltipIndex(luaL_checknumber(S, 1));
        const double Expand = luaL_checknumber(S, 2);
        if (FMath::IsFinite(Expand) && Expand >= MIN_int32 && Expand <= MAX_int32)
            SetCurrencyCategoryExpanded(S, Index, static_cast<int32>(Expand) != 0);
        return 0;
    });
    RegisterItem(L, "SetCurrencyBackpack", [](lua_State* S) -> int
    {
        const int32 Index = TooltipIndex(luaL_checknumber(S, 1));
        const bool bWatch = lua_isboolean(S, 2) ? lua_toboolean(S, 2) != 0 : luaL_checknumber(S, 2) != 0;
        SetCurrencyFlag(S, Index, true, bWatch);
        return 0;
    });
    RegisterItem(L, "SetCurrencyUnused", [](lua_State* S) -> int
    {
        const int32 Index = TooltipIndex(luaL_checknumber(S, 1));
        const bool bUnused = lua_isboolean(S, 2) ? lua_toboolean(S, 2) != 0 : luaL_checknumber(S, 2) != 0;
        SetCurrencyFlag(S, Index, false, bUnused);
        return 0;
    });
    RegisterItem(L,"PickupContainerItem",Pickup); RegisterItem(L,"PickupInventoryItem",PickupEquipment); RegisterItem(L,"UseContainerItem",Use); RegisterItem(L,"SplitContainerItem",Split);
    RegisterItem(L,"IsInventoryItemLocked",[](lua_State* S)->int { auto* C=GetContext(S); const auto* Item=Equipped(C,luaL_checkinteger(S,1)); const auto* Held=C && C->ConnectionManager?C->ConnectionManager->GetCursorItem():nullptr; lua_pushboolean(S,Item && ((Held && Item->Guid==Held->Guid) || IsSocketingItemLocked(C, Item->Guid) || (C->ConnectionManager && (C->ConnectionManager->IsItemInOutgoingMail(Item->Guid) || C->ConnectionManager->IsItemInTrade(Item->Guid))))); return 1; });
    RegisterItem(L,"PutItemInBackpack",[](lua_State* S)->int { auto* C=GetContext(S); lua_pushboolean(S,C && C->ConnectionManager && C->ConnectionManager->PlaceCursorIntoFirstFreeContainerSlot(255)); return 1; });
    RegisterItem(L,"PutItemInBag",[](lua_State* S)->int { auto* C=GetContext(S); const int32 Slot=luaL_checkinteger(S,1); lua_pushboolean(S,C && C->ConnectionManager && Slot>=20 && Slot<=23 && C->ConnectionManager->PlaceCursorIntoFirstFreeContainerSlot(Slot-1)); return 1; });
    RegisterItem(L,"GetContainerItemID",[](lua_State* S)->int { auto* Item=BagItem(GetContext(S),luaL_checkinteger(S,1),luaL_checkinteger(S,2)); if(Item) lua_pushinteger(S,Item->Entry); else lua_pushnil(S); return 1; });
    RegisterItem(L,"GetInventoryItemID",[](lua_State* S)->int { auto* Item=UnitEquipped(S,1,luaL_checkinteger(S,2)); if(Item) lua_pushinteger(S,Item->Entry); else lua_pushnil(S); return 1; });
    RegisterItem(L,"GetBagName",[](lua_State* S)->int { auto* C=GetContext(S); const int32 Bag=luaL_checkinteger(S,1); if(Bag==0) lua_pushstring(S,"Backpack"); else { auto* Item=Equipped(C,Bag+19); const auto* T=Item?Template(C,Item->Entry):nullptr; if(T) lua_pushstring(S,TCHAR_TO_UTF8(*T->Name)); else lua_pushnil(S); } return 1; });
    RegisterItem(L, "KeyRingButtonIDToInvSlotID", [](lua_State* S) -> int
    {
        const double Button = luaL_checknumber(S, 1);
        if (!FMath::IsFinite(Button) || Button < MIN_int32 || Button > MAX_int32)
            return luaL_error(S, "Invalid keyring button ID");
        // The script API uses one-based inventory IDs. The packet slot is zero-based.
        lua_pushnumber(S, double(int32(Button)) + PlayerField::KEYRING_FIRST_SLOT);
        return 1;
    });
    RegisterItem(L,"GetContainerNumSlots",[](lua_State* S)->int { lua_pushinteger(S,Slots(GetContext(S),luaL_checkinteger(S,1))); return 1; });
    RegisterItem(L,"GetContainerItemQuestInfo",[](lua_State* S)->int {
        auto* C=GetContext(S); auto* Item=BagItem(C,luaL_checkinteger(S,1),luaL_checkinteger(S,2)); const auto* T=Item?Template(C,Item->Entry):nullptr;
        lua_pushboolean(S,T && T->Class==12); lua_pushnil(S); lua_pushboolean(S,0); return 3;
    });
    RegisterItem(L,"GetInventoryItemDurability",[](lua_State* S)->int {
        return PushItemDurability(S, Equipped(GetContext(S), luaL_checkinteger(S, 1)));
    });
    RegisterItem(L,"GetContainerItemDurability",[](lua_State* S) {
        return PushItemDurability(S, BagItem(GetContext(S), luaL_checkinteger(S, 1), luaL_checkinteger(S, 2)));
    });
    RegisterItem(L,"GetInventoryItemGems",[](lua_State* S) {
        return PushItemGems(S, Equipped(GetContext(S), luaL_checkinteger(S, 1)));
    });
    RegisterItem(L,"GetContainerItemGems",[](lua_State* S) {
        return PushItemGems(S, BagItem(GetContext(S), luaL_checkinteger(S, 1), luaL_checkinteger(S, 2)));
    });
    RegisterItem(L,"GetInventoryItemCount",[](lua_State* S)->int {
        const int32 Slot = luaL_checkinteger(S, 2);
        const auto* Item = UnitEquipped(S, 1, Slot);
        int32 Count = Item ? FMath::Max(Item->GetStackCount(), 1) : 0;
        if (Item && Slot == 0)
        {
            Count = 0;
            for (const auto* Stack : GetContext(S)->EntityManager->GetInventoryItems(false, false))
                if (Stack->Entry == Item->Entry) Count += Stack->GetStackCount();
        }
        lua_pushinteger(S, Count);
        return 1;
    });
    RegisterItem(L,"GetInventoryItemQuality",[](lua_State* S)->int { auto* C=GetContext(S); auto* Item=UnitEquipped(S,1,luaL_checkinteger(S,2)); const auto* T=Item?Template(C,Item->Entry):nullptr; if(T) lua_pushinteger(S,T->Quality); else lua_pushnil(S); return 1; });
    RegisterItem(L,"GetInventoryItemBroken",[](lua_State* S)->int { auto* Item=UnitEquipped(S,1,luaL_checkinteger(S,2)); lua_pushboolean(S,Item && Item->GetField(ItemField::MAX_DURABILITY)>0 && Item->GetField(ItemField::DURABILITY)==0); return 1; });
    RegisterItem(L,"GetItemIcon",[](lua_State* S)->int { lua_pushstring(S,TCHAR_TO_UTF8(*Icon(Template(GetContext(S),ItemId(S,1))))); return 1; });
    RegisterItem(L,"GetItemQualityColor",[](lua_State* S)->int { const uint32 Q=luaL_checkinteger(S,1); const auto C=Quality(Q); const FColor Byte=QualityBytes(Q); lua_pushnumber(S,C.R); lua_pushnumber(S,C.G); lua_pushnumber(S,C.B); lua_pushstring(S,TCHAR_TO_UTF8(*FString::Printf(TEXT("ff%02x%02x%02x"),Byte.R,Byte.G,Byte.B))); return 4; });
}
#else
void WowLuaApi::RegisterItemApi(lua_State*) {}
int WowLuaApi::SetBagItemTooltip(lua_State*) { return 0; }
int WowLuaApi::SetInventoryItemTooltip(lua_State*) { return 0; }
int WowLuaApi::SetQuestLogSpecialItemTooltip(lua_State*) { return 0; }
int WowLuaApi::SetHyperlinkTooltip(lua_State*) { return 0; }
void WowLuaApi::ShowQuestItemTooltip(lua_State*,int64,uint32) {}
void WowLuaApi::ShowProfessionItemTooltip(lua_State*, int64, uint32, int32, int32, bool) {}
void WowLuaApi::ShowSocketingTooltip(lua_State*,uint32,const FWowItemEntity*,bool) {}
int WowLuaApi::SetHyperlinkCompareItem(lua_State*) { return 0; }
int WowLuaApi::IsTooltipEquippedItem(lua_State*) { return 0; }
void WowLuaApi::UpdateItemComparisons(lua_State*) {}
void WowLuaApi::UpdateInventoryAlerts(lua_State*) {}
void WowLuaApi::UpdateDynamicItemTooltips(lua_State*) {}
void WowLuaApi::UpdateCurrencyState(lua_State*) {}
FString WowLuaApi::FormatTooltipDuration(lua_State*, const TCHAR*, uint32, const FString&) { return {}; }
int WowLuaApi::TryOnItem(lua_State*) { return 0; }
const FWowItemTemplate* WowLuaApi::QueryItemTemplate(FWowLuaContext*,uint32) { return nullptr; }
FString WowLuaApi::ItemLinkForUi(FWowLuaContext*,uint32) { return {}; }
FString WowLuaApi::ItemLinkForUi(FWowLuaContext*, const FWowItemEntity&) { return {}; }
FString WowLuaApi::ItemLinkForUi(FWowLuaContext*, const FWowTradeItem&) { return {}; }
FString WowLuaApi::ItemLinkForUi(FWowLuaContext*, uint32, int32, uint32) { return {}; }
FString WowLuaApi::ItemLinkForUi(FWowLuaContext*,const FWowGuildBankItem&) { return {}; }
void WowLuaApi::ShowGuildBankItemTooltip(lua_State*,const FWowGuildBankItem*) {}
FString WowLuaApi::ItemIconForUi(FWowLuaContext*,uint32,uint32) { return {}; }
int WowLuaApi::SetMerchantItemTooltip(lua_State*) { return 0; }
int WowLuaApi::SetMerchantCostItemTooltip(lua_State*) { return 0; }
int WowLuaApi::SetCurrencyTokenTooltip(lua_State*) { return 0; }
int WowLuaApi::SetBackpackTokenTooltip(lua_State*) { return 0; }
int WowLuaApi::SetInboxItemTooltip(lua_State*) { return 0; }
int WowLuaApi::SetAuctionItemTooltip(lua_State*) { return 0; }
int WowLuaApi::SetAuctionSellItemTooltip(lua_State*) { return 0; }
int WowLuaApi::SetSendMailItemTooltip(lua_State*) { return 0; }
int WowLuaApi::SetTradePlayerItemTooltip(lua_State*) { return 0; }
int WowLuaApi::SetTradeTargetItemTooltip(lua_State*) { return 0; }
int WowLuaApi::SetBuybackItemTooltip(lua_State*) { return 0; }
int WowLuaApi::SetActionTooltip(lua_State*) { return 0; }
#endif
