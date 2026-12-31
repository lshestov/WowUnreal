#include "LuaApiRegistry.h"
#include "Algo/Find.h"
#include "WowConnectionManager.h"
#include "WowPetDismiss.h"
#include "WowEntityManager.h"
#include "WowFrameManager.h"
#include "WowEventSystem.h"
#include "WowLuaVM.h"
#include "WowSavedVariables.h"
#include "WowUiText.h"
#include "WowMapUi.h"
#include "WowQuestDialogActions.h"
#include "WowQuestDialogText.h"
#include "WowQuestMenuUi.h"
#include "WowQuestMenuReadiness.h"
#include "WowQuestRewardUi.h"
#include "Widgets/SWowQuestDialog.h"
#include "Formats/Dbc/DbcStore.h"
#include "GameFramework/GameUserSettings.h"
#include "UnrealClient.h"

struct FWowSkillPanel
{
    TSet<uint32> Collapsed;
    uint32 SelectedId = 0;
    uint64 PlayerGuid = 0;
    TArray<uint32, TInlineAllocator<385>> Fields;
};

#if __has_include("lua.h")
extern "C" {
#include "lua.h"
#include "lauxlib.h"
}
namespace
{
void RegisterPanel(lua_State* L,const char* Name,lua_CFunction Fn) { lua_pushcfunction(L,Fn); lua_setglobal(L,Name); }
struct FSkillRow
{
    const FWowSkillLine* Skill = nullptr;
    const FSpellBookDbc::FSkillCategory* Category = nullptr;
    uint32 CategoryId = 0;
    int32 Rank = 0, Maximum = 0, Modifier = 0;
    uint32 MinLevel = 0, CostIndex = 0;
    bool bUntrained = false, bAbandonable = false, bExpanded = false;
};

const FWowPlayerEntity* SkillPlayer(const FWowLuaContext* Context)
{
    return Context && Context->EntityManager ? Context->EntityManager->GetLocalPlayer() : nullptr;
}

TArray<FSkillRow> SkillRows(const FWowLuaContext* Context)
{
    TArray<FSkillRow> Rows;
    const auto* Player = SkillPlayer(Context);
    if (!Player) return Rows;
    const auto& Data = FDbcStore::Get().SpellBook();
    TMap<uint32, TArray<FSkillRow>> Groups;
    for (int32 Slot = 0; Slot < 128; ++Slot)
    {
        const uint16 Field = PlayerField::SKILL_INFO + Slot * 3;
        const uint32 SkillAndStep = Player->GetField(Field);
        const uint32 Id = SkillAndStep & 0xFFFF;
        const auto* Skill = Data.Skill(Id);
        if (!Skill || !Data.SkillCategory(Skill->Category)) continue;
        const auto* Info = Data.SkillInfo(Id, Player->GetRaceId(), Player->GetClassId());
        if (!Info || (Info->Flags & 2)) continue;
        const uint32 Ranks = Player->GetField(Field + 1);
        const int32 RawRank = Ranks & 0xFFFF;
        if (!RawRank && !(Info->Flags & 1) && (!(Info->Flags & 4) || Player->GetLevel() < int32(Info->MinLevel))) continue;
        const uint32 Bonuses = Player->GetField(Field + 2);
        const int32 Permanent = int16(Bonuses >> 16);
        FSkillRow Row;
        Row.Skill = Skill;
        Row.Modifier = int16(Bonuses & 0xFFFF);
        Row.Rank = RawRank ? FMath::Max(0, RawRank + Permanent) : 0;
        Row.Maximum = (Ranks >> 16) ? FMath::Max(0, int32(Ranks >> 16) + Permanent) : 0;
        if (Info->Flags & 0x400)
        {
            Row.Rank = FMath::Min(Row.Rank, 1);
            Row.Maximum = 1;
        }
        Row.MinLevel = Info->MinLevel;
        Row.CostIndex = Info->CostIndex + 1;
        Row.bUntrained = RawRank == 0;
        Row.bAbandonable = (SkillAndStep >> 16) && (Info->Flags & 0x20);
        Groups.FindOrAdd(Skill->Category).Add(Row);
    }

    TArray<uint32> Categories;
    Groups.GetKeys(Categories);
    Categories.Sort([&](uint32 A, uint32 B)
    {
        const int32 SortA = Data.SkillCategory(A)->SortIndex, SortB = Data.SkillCategory(B)->SortIndex;
        return SortA == SortB ? A < B : SortA < SortB;
    });
    for (uint32 Id : Categories)
    {
        FSkillRow Header;
        Header.Category = Data.SkillCategory(Id);
        Header.CategoryId = Id;
        Header.bExpanded = !Context->SkillPanel || !Context->SkillPanel->Collapsed.Contains(Id);
        Rows.Add(Header);
        if (!Header.bExpanded) continue;
        auto& Group = Groups.FindChecked(Id);
        Group.Sort([](const FSkillRow& A, const FSkillRow& B)
        {
            if (A.bUntrained != B.bUntrained) return !A.bUntrained;
            const int32 Compare = A.Skill->Name.Compare(B.Skill->Name, ESearchCase::IgnoreCase);
            return Compare == 0 ? A.Skill->Id < B.Skill->Id : Compare < 0;
        });
        Rows.Append(Group);
    }
    return Rows;
}

FWowSkillPanel& SkillPanel(FWowLuaContext& Context)
{
    if (!Context.SkillPanel) Context.SkillPanel = MakeShared<FWowSkillPanel>();
    return *Context.SkillPanel;
}

int SetSkillHeader(lua_State* State, bool bCollapse)
{
    const int32 Index = luaL_checkinteger(State, 1);
    auto* Context = WowLuaApi::GetContext(State);
    if (!Context) return 0;
    const auto Rows = SkillRows(Context);
    auto& Panel = SkillPanel(*Context);
    if (Index <= 0)
    {
        Panel.Collapsed.Reset();
        if (bCollapse)
            for (const auto& Row : Rows) if (Row.Category) Panel.Collapsed.Add(Row.CategoryId);
    }
    else
    {
        if (!Rows.IsValidIndex(Index - 1) || !Rows[Index - 1].Category) return 0;
        const uint32 Category = Rows[Index - 1].CategoryId;
        if (bCollapse) Panel.Collapsed.Add(Category);
        else Panel.Collapsed.Remove(Category);
    }
    if (Context->EventSystem) Context->EventSystem->FireEvent(TEXT("SKILL_LINES_CHANGED"));
    return 0;
}

int32 Selection(lua_State* L,const TCHAR* Name,bool Set)
{
    auto* C=WowLuaApi::GetContext(L); if(!C) return 0;
    auto& Value=C->SelectedRows.FindOrAdd(FName(Name)); if(Set) { Value=FMath::Max(int32(luaL_optinteger(L,1,0)),0); return 0; }
    lua_pushinteger(L,Value); return 1;
}
const FWowQuestLogEntry* QuestById(const FWowLuaContext* C, uint32 QuestId)
{
    if (!C || !C->ConnectionManager || !QuestId) return nullptr;
    return C->ConnectionManager->PacketHandler.QuestLog.FindByPredicate([QuestId](const auto& Entry)
    {
        return Entry.QuestId == QuestId;
    });
}

const FString* QuestJournalGroupName(int32 Group)
{
    if (Group > 0)
    {
        const auto* Area = FDbcStore::Get().AreaTable().GetById(uint32(Group));
        return Area ? &Area->Name : nullptr;
    }
    return Group < 0 ? FDbcStore::Get().MapUi().QuestSortName(uint32(-int64(Group))) : nullptr;
}

void RefreshQuestJournal(FWowLuaContext* C)
{
    const auto& Packets = C->ConnectionManager->PacketHandler;
    TArray<uint32, TInlineAllocator<25>> Ids;
    for (const auto& Quest : Packets.QuestLog) Ids.Add(Quest.QuestId);
    const auto* Player = C->EntityManager ? C->EntityManager->GetLocalPlayer() : nullptr;
    const int32 PlayerLevel = Player ? Player->GetLevel() : 0;
    if (Ids == C->JournalSourceIds && Packets.QuestTemplates.Num() == C->JournalTemplateCount
        && Packets.QuestTemplateRevision == C->JournalTemplateRevision
        && PlayerLevel == C->JournalPlayerLevel) return;

    C->JournalSourceIds = MoveTemp(Ids);
    C->JournalTemplateCount = Packets.QuestTemplates.Num();
    C->JournalTemplateRevision = Packets.QuestTemplateRevision;
    C->JournalPlayerLevel = PlayerLevel;
    auto& Rows = C->JournalRows;
    Rows.Reset();
    struct FGroup
    {
        int32 Id;
        const FString* Name;
        TArray<const FWowQuestTemplate*, TInlineAllocator<8>> Quests;
    };
    TArray<FGroup, TInlineAllocator<25>> Groups;
    for (const uint32 Id : C->JournalSourceIds)
    {
        const auto* Quest = Packets.QuestTemplates.Find(Id);
        const auto* Name = Quest ? QuestJournalGroupName(Quest->Zone) : nullptr;
        if (!Name || Name->IsEmpty())
        {
            // Keep newly received quests visible while their template is still in flight.
            Rows.Add({Id, 0, {}});
            continue;
        }
        auto* Existing = Groups.FindByPredicate([Quest](const FGroup& Group) { return Group.Id == Quest->Zone; });
        auto& Group = Existing ? *Existing : Groups.Add_GetRef({Quest->Zone, Name, {}});
        Group.Quests.Add(Quest);
    }
    Groups.Sort([](const FGroup& A, const FGroup& B)
    {
        const int32 Compare = A.Name->Compare(*B.Name, ESearchCase::IgnoreCase);
        return Compare == 0 ? A.Id < B.Id : Compare < 0;
    });
    TArray<FWowLuaContext::FQuestJournalRow, TInlineAllocator<25>> Hidden;
    const auto Level = [PlayerLevel](const FWowQuestTemplate& Quest)
    {
        return Quest.Level == -1 ? PlayerLevel : Quest.Level;
    };
    for (auto& Group : Groups)
    {
        Rows.Add({0, Group.Id, *Group.Name});
        Group.Quests.StableSort([&](const FWowQuestTemplate& A, const FWowQuestTemplate& B)
        {
            const int32 LevelA = Level(A), LevelB = Level(B);
            return LevelA == LevelB ? A.Title.Compare(B.Title, ESearchCase::IgnoreCase) < 0 : LevelA < LevelB;
        });
        for (const auto* Quest : Group.Quests)
        {
            if (C->CollapsedQuestGroups.Contains(Group.Id)) Hidden.Add({Quest->Id, Group.Id, {}});
            else Rows.Add({Quest->Id, Group.Id, {}});
        }
    }
    C->JournalVisibleCount = Rows.Num();
    Rows.Append(Hidden.GetData(), Hidden.Num());
}

const FWowLuaContext::FQuestJournalRow* QuestJournalRow(FWowLuaContext* C, int32 Index)
{
    if (!C || !C->ConnectionManager || Index < 1) return nullptr;
    RefreshQuestJournal(C);
    return C->JournalRows.IsValidIndex(Index - 1) ? &C->JournalRows[Index - 1] : nullptr;
}

int32 QuestLogIndex(FWowLuaContext* C, uint32 QuestId)
{
    if (!C || !C->ConnectionManager || !QuestId) return 0;
    RefreshQuestJournal(C);
    return C->JournalRows.IndexOfByPredicate([QuestId](const auto& Row) { return Row.QuestId == QuestId; }) + 1;
}

int SetQuestHeaders(lua_State* L, bool bCollapse)
{
    const int32 Index = luaL_checkinteger(L, 1);
    auto* C = WowLuaApi::GetContext(L);
    if (!C || !C->ConnectionManager) return 0;
    const auto* Row = QuestJournalRow(C, Index);
    if (Row && !Row->QuestId)
    {
        if (bCollapse) C->CollapsedQuestGroups.Add(Row->Group);
        else C->CollapsedQuestGroups.Remove(Row->Group);
    }
    else if (bCollapse)
    {
        RefreshQuestJournal(C);
        for (const auto& Entry : C->JournalRows)
            if (!Entry.QuestId) C->CollapsedQuestGroups.Add(Entry.Group);
    }
    else C->CollapsedQuestGroups.Reset();

    C->JournalTemplateCount = INDEX_NONE;
    if (C->EventSystem) C->EventSystem->FireEvent(TEXT("QUEST_LOG_UPDATE"));
    return 0;
}

const FWowQuestLogEntry* SelectedQuest(FWowLuaContext* C,int32 Index=0)
{
    if (!C || !C->ConnectionManager) return nullptr;
    const auto* Quest = QuestById(C, Index == 0 ? C->SelectedQuestId : WowLuaApi::QuestJournalId(C, Index));
    if (Quest) C->ConnectionManager->RequestQuestTemplate(Quest->QuestId);
    return Quest;
}
const FWowQuestTemplate* QuestData(FWowLuaContext* C,const FWowQuestLogEntry* Quest)
{
    return C && C->ConnectionManager && Quest?C->ConnectionManager->PacketHandler.QuestTemplates.Find(Quest->QuestId):nullptr;
}
const FWowQuestDetails* QuestDialog(const FWowLuaContext* C)
{
    return C && C->bQuestDialogActive && C->ConnectionManager ? &C->ConnectionManager->PacketHandler.QuestDetails : nullptr;
}
const FWowQuestDetails* DialogReward(const FWowLuaContext* C)
{
    const auto* Quest = QuestDialog(C);
    return Quest && !Quest->RequestedItems.IsSet() ? Quest : nullptr;
}
const TArray<FWowQuestRewardItem>* QuestTooltipItems(FWowLuaContext* C, const char* Type, bool bQuestLog)
{
    const bool bChoice = FCStringAnsi::Stricmp(Type, "choice") == 0;
    const bool bReward = FCStringAnsi::Stricmp(Type, "reward") == 0;
    if (bQuestLog)
    {
        if (!bChoice && !bReward) return nullptr;
        const auto* Quest = QuestData(C, SelectedQuest(C));
        return Quest ? (bChoice ? &Quest->Choices : &Quest->Rewards) : nullptr;
    }
    const auto* Quest = QuestDialog(C);
    if (!Quest) return nullptr;
    if (Quest->RequestedItems.IsSet())
        return FCStringAnsi::Stricmp(Type, "required") == 0 ? &Quest->RequestedItems->Items : nullptr;
    if (bChoice) return &Quest->ChoiceRewards;
    return bReward ? &Quest->RewardItems : nullptr;
}
uint32 QuestItemId(FWowLuaContext* C, const char* Type, double Row, bool bQuestLog)
{
    if (!Type || !FMath::IsFinite(Row) || Row < 1 || Row >= 8) return 0;
    const auto* Items = QuestTooltipItems(C, Type, bQuestLog);
    const int32 Index = int32(Row) - 1;
    return Items && Items->IsValidIndex(Index) ? (*Items)[Index].ItemId : 0;
}

constexpr int32 QuestDialogItemSlots = 6;

int PushQuestDialogItemCount(lua_State* L, const char* Type, bool bRequired = false)
{
    const auto* Rows = QuestTooltipItems(WowLuaApi::GetContext(L), Type, false);
    int32 Count = 0;
    if (Rows)
    {
        const int32 Limit = FMath::Min(Rows->Num(), QuestDialogItemSlots);
        while (Count < Limit && (bRequired ? (*Rows)[Count].DisplayId : (*Rows)[Count].ItemId)) ++Count;
    }
    lua_pushinteger(L, Count);
    return 1;
}

int PushQuestDialogItemInfo(lua_State* L)
{
    const char* Type = lua_tostring(L, 1);
    const double Row = lua_tonumber(L, 2);
    if (!Type || !lua_isnumber(L, 2) || !FMath::IsFinite(Row) || Row < 1 || Row >= QuestDialogItemSlots + 1 ||
        (FCStringAnsi::Stricmp(Type, "required") && FCStringAnsi::Stricmp(Type, "reward") && FCStringAnsi::Stricmp(Type, "choice")))
        return luaL_error(L, "Invalid quest item in GetQuestItemInfo(\"type\", index)");

    auto* Context = WowLuaApi::GetContext(L);
    const auto* Rows = QuestTooltipItems(Context, Type, false);
    const int32 Index = int32(Row) - 1;
    const auto* Entry = Rows && Rows->IsValidIndex(Index) ? &(*Rows)[Index] : nullptr;
    const auto* Item = Entry ? WowLuaApi::QueryItemTemplate(Context, Entry->ItemId) : nullptr;
    const auto* Player = Context && Context->EntityManager ? Context->EntityManager->GetLocalPlayer() : nullptr;
    const FString Icon = WowLuaApi::ItemIconForUi(Context, 0, Entry ? Entry->DisplayId : 0);
    const int32 Quality = Item ? (Item->InventoryType ? int32(Item->Quality) : -1) : 0;
    lua_pushstring(L, Item ? TCHAR_TO_UTF8(*Item->Name) : "");
    lua_pushstring(L, TCHAR_TO_UTF8(*Icon));
    lua_pushinteger(L, Entry ? Entry->Count : (Rows ? 1 : 0));
    lua_pushinteger(L, Quality);
    if (!Player || !Item || WowLuaApi::CanUseItem(Context, *Item)) lua_pushinteger(L, 1);
    else lua_pushnil(L);
    return 5;
}

uint32 QuestRewardSpellId(FWowLuaContext* C, bool bQuestLog)
{
    if (bQuestLog)
    {
        const auto* Quest = QuestData(C, SelectedQuest(C));
        return Quest ? Quest->RewardSpell : 0;
    }
    const auto* Quest = DialogReward(C);
    return Quest ? Quest->DisplaySpell : 0;
}

FString QuestItemLink(FWowLuaContext* C, uint32 Id)
{
    // The link must use the actual item name and quality from the item cache.
    return WowLuaApi::QueryItemTemplate(C, Id) ? WowLuaApi::ItemLinkForUi(C, Id, 0, 0) : FString();
}

FString QuestSpellLink(uint32 Id)
{
    if (const auto* Spell = Id ? FDbcStore::Get().Spells().GetById(Id) : nullptr)
        return FString::Printf(TEXT("|cff71d5ff|Hspell:%u|h[%s]|h|r"), Id, *Spell->SpellName);
    return {};
}

int PushQuestRewardSpell(lua_State* L, uint32 Display, int32 Cast)
{
    const auto Spell = WowQuestRewardUi::Spell(Display, Cast);
    if (Spell.Icon.IsEmpty()) lua_pushnil(L); else lua_pushstring(L, TCHAR_TO_UTF8(*Spell.Icon));
    if (Spell.Name.IsEmpty()) lua_pushnil(L); else lua_pushstring(L, TCHAR_TO_UTF8(*Spell.Name));
    if (Spell.bTradeskill) lua_pushinteger(L, 1); else lua_pushnil(L);
    if (Spell.bLearned) lua_pushinteger(L, 1); else lua_pushnil(L);
    return 4;
}
int PushQuestRewardTitle(lua_State* L, const FWowLuaContext* C, uint32 Id)
{
    const auto* Player = C && C->EntityManager ? C->EntityManager->GetLocalPlayer() : nullptr;
    const FString Title = WowQuestRewardUi::Title(Id, Player && Player->GetGenderId() == 1,
        C && C->ConnectionManager ? C->ConnectionManager->GetCharacterName() : FString());
    if (Title.IsEmpty()) lua_pushnil(L); else lua_pushstring(L, TCHAR_TO_UTF8(*Title));
    return 1;
}
FString QuestText(FWowLuaContext* C,const FString& Text)
{
    const auto* P=C && C->EntityManager?C->EntityManager->GetLocalPlayer():nullptr; const auto* Race=P?FDbcStore::Get().ChrRaces().GetById(P->GetRaceId()):nullptr;
    return WowQuestText(Text,C && C->ConnectionManager?C->ConnectionManager->GetCharacterName():FString(),P?P->GetClassId():0,Race?Race->Name:FString(),P && P->GetGenderId()==1);
}

enum class EQuestTextField { Title, Description, Objectives, Progress, Reward };

int PushQuestDialogText(lua_State* L, EQuestTextField Field)
{
    auto* Context = WowLuaApi::GetContext(L);
    const auto* Quest = QuestDialog(Context);
    const FString* Text = nullptr;
    if (Quest)
    {
        const bool bProgress = Quest->RequestedItems.IsSet();
        const bool bOffer = !bProgress && !Context->bQuestRewardPage;
        switch (Field)
        {
            case EQuestTextField::Title: Text = &Quest->Title; break;
            case EQuestTextField::Description: if (bOffer) Text = &Quest->Details; break;
            case EQuestTextField::Objectives: if (bOffer) Text = &Quest->Objectives; break;
            case EQuestTextField::Progress: if (bProgress) Text = &Quest->Details; break;
            case EQuestTextField::Reward: if (Context->bQuestRewardPage) Text = &Quest->Details; break;
        }
    }
    const FString Result = Text ? QuestText(Context, *Text) : FString();
    lua_pushstring(L, TCHAR_TO_UTF8(*Result));
    return 1;
}
uint16 QuestField(const FWowEntity* Player, uint32 Id)
{
    if (!Player || !Id) return 0;
    for (int32 Slot = 0; Slot < 25; ++Slot)
    {
        const uint16 Field = PlayerField::BASE + 0x000A + Slot * 5;
        if (Player->GetField(Field) == Id) return Field;
    }
    return 0;
}
TOptional<int64> QuestTimeLeft(FWowLuaContext* C, const FWowQuestLogEntry* Quest, int64 Now, bool bIncludeExpired = true)
{
    if (!Quest || (Quest->State & 2) || Quest->bTimerExpired) return {};
    const auto* Player = C && C->EntityManager ? C->EntityManager->GetLocalPlayer() : nullptr;
    const uint16 Field = QuestField(Player, Quest->QuestId);
    const uint32 Expiry = Field ? Player->GetField(Field + 4) : 0;
    if (!Expiry) return {};
    const int64 Remaining = int64(Expiry) - Now - 1;
    if (Remaining < 0 && !bIncludeExpired) return {};
    return FMath::Max(Remaining, int64(0));
}

struct FQuestTimerRow { int32 LogIndex; int64 Remaining; };
TArray<FQuestTimerRow> QuestTimers(FWowLuaContext* C)
{
    TArray<FQuestTimerRow> Rows;
    if (!C || !C->ConnectionManager) return Rows;
    RefreshQuestJournal(C);
    const int64 Now = FDateTime::UtcNow().ToUnixTimestamp();
    for (int32 Index = 0; Index < C->JournalRows.Num(); ++Index)
        if (const auto Remaining = QuestTimeLeft(C, QuestById(C, C->JournalRows[Index].QuestId), Now, false); Remaining.IsSet())
            Rows.Add({Index + 1, Remaining.GetValue()});
    return Rows;
}

int32 QuestMenuPlayerLevel(const FWowLuaContext* Context)
{
    const auto* Player = Context && Context->EntityManager ? Context->EntityManager->GetLocalPlayer() : nullptr;
    return Player ? Player->GetLevel() : 0;
}

const FWowGossipMenu* ShownQuestMenu(const FWowLuaContext* Context, bool bQuestList)
{
    if (!Context || !Context->ShownQuestMenuRevision || !Context->ConnectionManager) return nullptr;
    const auto& Menu = Context->ConnectionManager->PacketHandler.GossipMenu;
    return Menu.Guid && Menu.Revision == Context->ShownQuestMenuRevision && Menu.bQuestList == bQuestList ? &Menu : nullptr;
}

TSharedPtr<SWowQuestDialog> QuestActionWidget(lua_State* L, bool bAllowGreeting = false)
{
    const auto* Context = WowLuaApi::GetContext(L);
    if (QuestDialog(Context)) return Context->ShownQuestDialogWidget.Pin();
    if (bAllowGreeting && ShownQuestMenu(Context, true)) return Context->ShownQuestMenuWidget.Pin();
    return nullptr;
}

int RequestQuestReward(lua_State* L)
{
    const double Row = lua_isnumber(L, 1) ? lua_tonumber(L, 1) : 0.0;
    const int32 Choice = FMath::IsFinite(Row) && Row >= 0.0 && Row < double(MAX_int32) ? int32(Row) - 1 : MAX_int32;
    bool bValidChoice = true;
    if (const auto Dialog = QuestActionWidget(L)) bValidChoice = Dialog->RequestQuestReward(Choice);
    return bValidChoice ? 0 : luaL_error(L, "Invalid reward choice in GetQuestReward([choice])");
}

const FWowGossipQuest* FindQuestMenuRow(lua_State* L, bool bActive, bool bQuestList = true)
{
    auto Index = luaL_checkinteger(L, 1);
    const auto* Menu = ShownQuestMenu(WowLuaApi::GetContext(L), bQuestList);
    if (Index > 0 && Menu)
        for (const auto& Row : Menu->Quests)
            if (Row.IsActive() == bActive && --Index == 0) return &Row;
    return nullptr;
}

int PushQuestMenuCount(lua_State* L, bool bQuestList, bool bActive)
{
    int32 Count = 0;
    if (const auto* Menu = ShownQuestMenu(WowLuaApi::GetContext(L), bQuestList))
        for (const auto& Row : Menu->Quests)
            if (Row.IsActive() == bActive) ++Count;
    lua_pushinteger(L, Count);
    return 1;
}

void PushQuestMenuFlag(lua_State* L, bool bEnabled)
{
    if (bEnabled) lua_pushinteger(L, 1);
    else lua_pushnil(L);
}

void PushQuestMenuAvailableFlags(lua_State* L, const FWowGossipQuest* Row, int32 PlayerLevel)
{
    PushQuestMenuFlag(L, Row && WowQuestMenuUi::IsTrivial(Row->Level, PlayerLevel));
    PushQuestMenuFlag(L, Row && WowQuestMenuUi::IsDaily(*Row));
    PushQuestMenuFlag(L, Row && Row->bRepeatable);
}

int PushGossipQuests(lua_State* L, bool bActive)
{
    const auto* Context = WowLuaApi::GetContext(L);
    const auto* Menu = ShownQuestMenu(Context, false);
    if (!Menu) return 0;
    const int32 ValuesPerRow = bActive ? 4 : 5;
    luaL_checkstack(L, ValuesPerRow * Menu->Quests.Num(), "quest menu rows");
    const int32 PlayerLevel = QuestMenuPlayerLevel(Context);
    int32 Count = 0;
    for (const auto& Row : Menu->Quests)
    {
        if (Row.IsActive() != bActive) continue;
        lua_pushstring(L, TCHAR_TO_UTF8(*Row.Title));
        lua_pushinteger(L, Row.Level);
        if (bActive)
        {
            PushQuestMenuFlag(L, WowQuestMenuUi::IsTrivial(Row.Level, PlayerLevel));
            PushQuestMenuFlag(L, WowQuestMenuUi::IsComplete(Context->ConnectionManager->PacketHandler, Row.Id));
        }
        else PushQuestMenuAvailableFlags(L, &Row, PlayerLevel);
        Count += ValuesPerRow;
    }
    return Count;
}

int PushGossipText(lua_State* L, bool bQuestList)
{
    auto* Context = WowLuaApi::GetContext(L);
    const auto* Menu = ShownQuestMenu(Context, bQuestList);
    const FString Greeting = Menu ? QuestText(Context, Menu->Greeting) : FString();
    lua_pushstring(L, TCHAR_TO_UTF8(*Greeting));
    return 1;
}

int PushGossipOptions(lua_State* L)
{
    static constexpr const char* Types[] = {
        "gossip", "vendor", "taxi", "trainer", "healer", "binder", "banker", "petition", "tabard", "battlemaster",
        "auctioneer", "gossip", "gossip", "gossip", nullptr, nullptr, "gossip", "gossip", "gossip", "gossip", "gossip", nullptr
    };
    const auto* Menu = ShownQuestMenu(WowLuaApi::GetContext(L), false);
    if (!Menu) return 0;
    luaL_checkstack(L, 2 * Menu->Options.Num(), "gossip options");
    for (const auto& Row : Menu->Options)
    {
        lua_pushstring(L, TCHAR_TO_UTF8(*Row.Text));
        lua_pushstring(L, Row.Icon < UE_ARRAY_COUNT(Types) ? Types[Row.Icon] : nullptr);
    }
    return 2 * Menu->Options.Num();
}

int SelectQuestMenuRow(lua_State* L, bool bQuestList, bool bActive)
{
    const auto* Row = FindQuestMenuRow(L, bActive, bQuestList);
    if (Row)
    {
        const auto* Context = WowLuaApi::GetContext(L);
        if (const auto Dialog = Context->ShownQuestMenuWidget.Pin())
            Dialog->SelectDisplayedQuest(Row->Id, Context->ShownQuestMenuRevision);
    }
    return 0;
}

int SelectGossipMenuOption(lua_State* L)
{
    const auto Index = luaL_checkinteger(L, 1);
    const auto* Context = WowLuaApi::GetContext(L);
    const auto* Menu = ShownQuestMenu(Context, false);
    if (Menu && Index > 0 && Index <= Menu->Options.Num())
    {
        const auto& Option = Menu->Options[int32(Index) - 1];
        if (const auto Dialog = Context->ShownQuestMenuWidget.Pin())
            Dialog->SelectDisplayedOption(Option.Id, Menu->Revision);
    }
    return 0;
}

int PushOptionalLink(lua_State* L, const FString& Link)
{
    if (Link.IsEmpty()) lua_pushnil(L);
    else lua_pushstring(L, TCHAR_TO_UTF8(*Link));
    return 1;
}

int PushQuestItemLink(lua_State* L, bool bQuestLog)
{
    auto* C = WowLuaApi::GetContext(L);
    const char* Type = luaL_checkstring(L, 1);
    const double Row = luaL_checknumber(L, 2);
    return PushOptionalLink(L, QuestItemLink(C, QuestItemId(C, Type, Row, bQuestLog)));
}

FString AbandonItems(FWowLuaContext* C)
{
    const auto* Quest = C ? QuestById(C, C->AbandonQuestId) : nullptr;
    const auto* Data = QuestData(C, Quest);
    if (!Data || !C->EntityManager) return {};

    TSet<uint32> Owned;
    for (const auto* Item : C->EntityManager->GetInventoryItems(false)) Owned.Add(Item->Entry);
    const auto& Templates = C->ConnectionManager->PacketHandler.ItemTemplates;
    TArray<uint32> Added;
    TArray<FString> Names;
    const auto Add = [&](uint32 ItemId, bool bSource)
    {
        if (!ItemId || Added.Contains(ItemId)) return;
        const bool bCarried = Owned.Contains(ItemId);
        if (!bCarried)
        {
            if (!bSource) return;
            const auto AllOwned = C->EntityManager->GetInventoryItems(true);
            if (!AllOwned.ContainsByPredicate([ItemId](const FWowItemEntity* Item) { return Item->Entry == ItemId; })) return;
        }
        const auto* Item = Templates.Find(ItemId);
        if (!Item)
        {
            C->ConnectionManager->RequestItemTemplate(ItemId);
            return;
        }
        // AzerothCore can remove any source item and removes quest-bound objective drops.
        if (bSource ? (Item->StartQuest == Quest->QuestId && Algo::Find(Data->ItemId, ItemId)) : Item->Bonding != 4) return;
        Added.Add(ItemId);
        Names.Add(Item->Name);
    };
    for (int32 N = 0; N < UE_ARRAY_COUNT(Data->ItemId); ++N)
        if (Data->ItemCount[N]) Add(Data->ItemId[N], false);
    Add(Data->SourceItemId, true);
    // 12340 receives the drop ID. AzerothCore does not send its server-side count.
    for (const uint32 ItemId : Data->ObjectiveSourceItemId) Add(ItemId, false);
    return FString::Join(Names, TEXT(", "));
}

int32 CountItem(FWowLuaContext* C,uint32 Id)
{
    int32 Count=0; if(!C || !C->EntityManager) return Count;
    for(const auto& Pair:C->EntityManager->GetAll()) if(Pair.Value->IsItem() && Pair.Value->Entry==Id)
    { const auto* Item=static_cast<const FWowItemEntity*>(Pair.Value.Get()); if(Item->GetOwnerGuid()==C->EntityManager->LocalPlayerGuid) Count+=FMath::Max(Item->GetStackCount(),1); }
    return Count;
}
int32 TrackerSortMode(lua_State* L)
{
    lua_getglobal(L, "GetCVar");
    if (!lua_isfunction(L, -1))
    {
        lua_pop(L, 1);
        return 0;
    }
    lua_pushliteral(L, "trackerSorting");
    lua_call(L, 1, 1);
    const int32 Mode = lua_tointeger(L, -1);
    lua_pop(L, 1);
    return Mode;
}

bool SortWatchedQuests(FWowLuaContext* C, int32 Mode)
{
    auto& Order = C->QuestWatchOrder;
    if (!Mode || Order.Num() < 2) return false;
    if (Mode == 1)
    {
        C->ConnectionManager->RequestQuestPois();
        TMap<uint32, double> Distance;
        for (const uint32 Id : Order)
            if (const auto* Quest = QuestById(C, Id)) Distance.Add(Id, WowMapUi::QuestWatchDistance(C, *Quest));
        const auto Previous = Order;
        Order.StableSort([&](uint32 A, uint32 B) { return Distance.FindChecked(A) < Distance.FindChecked(B); });
        return Order != Previous;
    }

    const auto* Player = C->EntityManager ? C->EntityManager->GetLocalPlayer() : nullptr;
    const auto Level = [C, Player](uint32 Id)
    {
        const auto* Quest = C->ConnectionManager->PacketHandler.QuestTemplates.Find(Id);
        if (!Quest) return 0;
        return Quest->Level == -1 && Player ? Player->GetLevel() : Quest->Level;
    };
    Order.Sort([&](uint32 A, uint32 B)
    {
        if (Mode != 2 && Mode != 3) return A < B;
        const int32 LevelA = Level(A), LevelB = Level(B);
        if (LevelA == LevelB) return A < B;
        return Mode == 2 ? LevelA > LevelB : LevelA < LevelB;
    });
    return true;
}

bool SyncWatchedQuests(lua_State* L, FWowLuaContext* C)
{
    TArray<uint32, TInlineAllocator<25>> Watched;
    for (const auto& Quest : C->ConnectionManager->PacketHandler.QuestLog)
        if (WowLuaApi::GetUiPreference(L, FString::Printf(TEXT("questWatch%u"), Quest.QuestId), 1))
            Watched.Add(Quest.QuestId);
    auto& Order = C->QuestWatchOrder;
    Order.RemoveAll([&](uint32 Id) { return !Watched.Contains(Id); });
    bool bNewWatch = false;
    for (const uint32 Id : Watched)
        if (!Order.Contains(Id))
        {
            Order.Add(Id);
            bNewWatch = true;
        }
    return bNewWatch;
}

TArray<int32> QuestWatches(lua_State* L)
{
    TArray<int32> Rows;
    auto* C = WowLuaApi::GetContext(L);
    if (!C || !C->ConnectionManager) return Rows;
    if (SyncWatchedQuests(L, C)) SortWatchedQuests(C, TrackerSortMode(L));
    Rows.Reserve(C->QuestWatchOrder.Num());
    for (const uint32 Id : C->QuestWatchOrder) Rows.Add(QuestLogIndex(C, Id));
    return Rows;
}
int QuestRewardInfo(lua_State* L,bool bChoice)
{
    auto* C=WowLuaApi::GetContext(L); const auto* Q=QuestData(C,SelectedQuest(C)); const int32 Index=luaL_checkinteger(L,1)-1;
    const auto* Items=Q?(bChoice?&Q->Choices:&Q->Rewards):nullptr;
    if(!Items || !Items->IsValidIndex(Index)) { lua_pushnil(L); return 1; }
    const auto& Reward=(*Items)[Index]; C->ConnectionManager->RequestItemTemplate(Reward.ItemId);
    const auto* Item=C->ConnectionManager->PacketHandler.ItemTemplates.Find(Reward.ItemId);
    const auto* Display=Item?FDbcStore::Get().ItemDisplayInfo().GetById(Item->DisplayId):nullptr;
    const auto* P=C->EntityManager?C->EntityManager->GetLocalPlayer():nullptr;
    lua_pushstring(L,Item?TCHAR_TO_UTF8(*Item->Name):"Retrieving item information...");
    lua_pushstring(L,Display?TCHAR_TO_UTF8(*(TEXT("Interface\\Icons\\")+Display->Icon1)):"Interface\\Icons\\INV_Misc_QuestionMark");
    lua_pushinteger(L,Reward.Count); lua_pushinteger(L,Item?Item->Quality:1); lua_pushboolean(L,Item && P && uint32(P->GetLevel())>=Item->RequiredLevel); return 5;
}
}
uint32 WowLuaApi::QuestJournalId(FWowLuaContext* C, int32 LogIndex)
{
    const auto* Row = QuestJournalRow(C, LogIndex);
    return Row ? Row->QuestId : 0;
}

int32 WowLuaApi::QuestJournalIndex(FWowLuaContext* C, uint32 QuestId)
{
    return QuestLogIndex(C, QuestId);
}

int32 WowLuaApi::GetUiPreference(lua_State* L,const FString& Key,int32 Default)
{
    lua_getglobal(L,"IdleWowUIState");
    if(!lua_istable(L,-1)) { lua_pop(L,1); return Default; }
    lua_getfield(L,-1,TCHAR_TO_UTF8(*Key)); const int32 Value=lua_isnumber(L,-1)?int32(lua_tointeger(L,-1)):Default; lua_pop(L,2); return Value;
}
void WowLuaApi::SetUiPreference(lua_State* L,const FString& Key,int32 Value)
{
    lua_getglobal(L,"IdleWowUIState");
    if(!lua_istable(L,-1)) { lua_pop(L,1); lua_newtable(L); lua_pushvalue(L,-1); lua_setglobal(L,"IdleWowUIState"); }
    lua_pushinteger(L,Value); lua_setfield(L,-2,TCHAR_TO_UTF8(*Key)); lua_pop(L,1);
}
int WowLuaApi::SetQuestItemTooltip(lua_State* L, int64 Handle, bool bQuestLog)
{
    const uint32 Item = QuestItemId(GetContext(L), lua_tostring(L, 2), lua_tonumber(L, 3), bQuestLog);
    if (!Item)
        return luaL_error(L, "Invalid quest item in %s(\"type\", index)", bQuestLog ? "SetQuestLogItem" : "SetQuestItem");

    ShowQuestItemTooltip(L, Handle, Item);
    return 0;
}

bool WowLuaApi::HandleQuestDialogModifiedClick(lua_State* L, const char* ItemType, int32 Index, uint32 ExpectedId)
{
    auto* C = L ? GetContext(L) : nullptr;
    if (!C || !C->FrameManager) return false;

    if (auto* VM = FWowLuaVM::FromState(L)) VM->BeginCallback();
    // A native quest card is an SButton activated by the left mouse button.
    TGuardValue<FString> MouseButton(C->FrameManager->CurrentMouseButton, TEXT("LeftButton"));
    const auto Call = [L](const char* Name, const char* Argument, int32 Results) -> bool
    {
        const int32 Top = lua_gettop(L);
        lua_getglobal(L, Name);
        bool bValue = false;
        if (lua_isfunction(L, -1))
        {
            if (Argument) lua_pushstring(L, Argument);
            if (FWowLuaVM::CallWithAddonMemory(L, Argument ? 1 : 0, Results) == 0)
                bValue = Results && lua_toboolean(L, -1);
            else if (const char* Error = lua_tostring(L, -1))
                UE_LOG(LogTemp, Warning, TEXT("Quest reward click failed: %s"), UTF8_TO_TCHAR(Error));
        }
        lua_settop(L, Top);
        return bValue;
    };
    if (!Call("IsModifiedClick", nullptr, 1)) return false;

    if (ItemType)
    {
        const uint32 Item = QuestItemId(C, ItemType, Index, false);
        if (Item && Item == ExpectedId)
        {
            const FString Link = QuestItemLink(C, Item);
            if (!Link.IsEmpty()) Call("HandleModifiedItemClick", TCHAR_TO_UTF8(*Link), 0);
        }
    }
    else if (Call("IsModifiedClick", "CHATLINK", 1))
    {
        const uint32 Spell = QuestRewardSpellId(C, false);
        const FString Link = Spell == ExpectedId ? QuestSpellLink(Spell) : FString();
        if (!Link.IsEmpty()) Call("ChatEdit_InsertLink", TCHAR_TO_UTF8(*Link), 0);
    }
    return true; // Modified clicks do not select a reward, even with no active chat or cached link.
}

bool WowLuaApi::ShowQuestHyperlinkTooltip(lua_State* L, int64 Handle, uint32 QuestId)
{
    auto* C = GetContext(L);
    if (!C || !C->FrameManager || !C->ConnectionManager) return false;
    const auto* Quest = C->ConnectionManager->PacketHandler.QuestTemplates.Find(QuestId);
    if (!Quest)
    {
        C->ConnectionManager->RequestQuestTemplate(QuestId);
        return false;
    }

    auto& Frames = *C->FrameManager;

    Frames.TooltipSetText(Handle, Quest->Title);
    if (QuestById(C, QuestId))
    {
        lua_getglobal(L, "QUEST_TOOLTIP_ACTIVE");
        const char* Label = lua_isstring(L, -1) ? lua_tostring(L, -1) : "You are on this quest";
        Frames.TooltipAddLine(Handle, UTF8_TO_TCHAR(Label), 0.25f, 0.75f, 0.25f, false);
        lua_pop(L, 1);
    }
    if (!Quest->Objectives.IsEmpty())
    {
        Frames.TooltipAddLine(Handle, TEXT(" "), 1.f, 1.f, 1.f, false);
        Frames.TooltipAddLine(Handle, QuestText(C, Quest->Objectives), 1.f, 1.f, 1.f, true);
    }
    TArray<FString, TInlineAllocator<11>> Requirements;
    if (!Quest->AreaDescription.IsEmpty()) Requirements.Add(QuestText(C, Quest->AreaDescription));
    for (int32 I = 0; I < UE_ARRAY_COUNT(Quest->CreatureId); ++I)
    {
        if (!Quest->CreatureId[I] || !Quest->CreatureCount[I]) continue;
        FString Name = Quest->ObjectiveText[I];
        if (Name.IsEmpty())
            if (const auto* Cached = WowMapUi::QuestObjectiveName(C, Quest->CreatureId[I])) Name = *Cached;
        if (!Name.IsEmpty()) Requirements.Add(FString::Printf(TEXT("%s x%u"), *Name, Quest->CreatureCount[I]));
    }
    for (int32 I = 0; I < UE_ARRAY_COUNT(Quest->ItemId); ++I)
    {
        if (!Quest->ItemId[I] || !Quest->ItemCount[I]) continue;
        if (const auto* Item = C->ConnectionManager->PacketHandler.ItemTemplates.Find(Quest->ItemId[I]))
            Requirements.Add(FString::Printf(TEXT("%s x%u"), *Item->Name, Quest->ItemCount[I]));
        else C->ConnectionManager->RequestItemTemplate(Quest->ItemId[I]);
    }
    if (!Requirements.IsEmpty())
    {
        Frames.TooltipAddLine(Handle, TEXT(" "), 1.f, 1.f, 1.f, false);
        lua_getglobal(L, "QUEST_TOOLTIP_REQUIREMENTS");
        const char* Label = lua_isstring(L, -1) ? lua_tostring(L, -1) : "Requirements";
        Frames.TooltipAddLine(Handle, UTF8_TO_TCHAR(Label), 1.f, 1.f, 1.f, false);
        lua_pop(L, 1);
        for (const auto& Line : Requirements)
            Frames.TooltipAddLine(Handle, TEXT(" - ") + Line, 1.f, 1.f, 1.f, true);
    }
    Frames.SetFrameVisible(Handle, true);
    return true;
}

int WowLuaApi::SetQuestRewardSpellTooltip(lua_State* L, int64 Handle, bool bQuestLog)
{
    auto* C = GetContext(L);
    if (!C || !C->FrameManager) return 0;
    const uint32 SpellId = QuestRewardSpellId(C, bQuestLog);

    if (SpellId && FDbcStore::Get().Spells().GetById(SpellId))
        C->FrameManager->TooltipSetSpell(Handle, int32(SpellId));
    return 0;
}

static int ForceQuitFromLua(lua_State* L)
{
    const auto* Context = WowLuaApi::GetContext(L);
    if (Context && Context->ConnectionManager && Context->ConnectionManager->OnExitGame.IsBound())
        Context->ConnectionManager->ForceQuit();
    else
    {
        FWowSavedVariables::SaveAll(L);
        FPlatformMisc::RequestExit(false);
    }
    return 0;
}

void WowLuaApi::RegisterPanelApi(lua_State* L)
{
    RegisterPanel(L, "CloseGossip", [](lua_State* S) {
        if (auto* Context = GetContext(S); Context && Context->ConnectionManager)
            Context->ConnectionManager->PacketHandler.CloseGossip();
        return 0;
    });
    RegisterPanel(L,"GetAutoCompleteResults",[](lua_State* S)->int {
        auto* C=GetContext(S); const FString Prefix=UTF8_TO_TCHAR(luaL_optstring(S,1,"")); const int32 Max=FMath::Clamp(int32(luaL_optinteger(S,4,10)),1,100); TArray<FString> Names;
        if(C && C->ConnectionManager)
        {
            Names.AddUnique(C->ConnectionManager->GetCharacterName());
            for(const auto& F:C->ConnectionManager->PacketHandler.FriendsList) Names.AddUnique(F.Name);
            for(const auto& G:C->ConnectionManager->PacketHandler.GuildRoster) Names.AddUnique(G.Name);
            for(const auto& G:C->ConnectionManager->PacketHandler.GroupInfo.Members) Names.AddUnique(G.Name);
            for(const auto& Pair:C->ConnectionManager->PacketHandler.PlayerNameCache) Names.AddUnique(Pair.Value);
        }
        Names.Sort(); int32 Count=0; for(const auto& Name:Names) if(!Name.IsEmpty() && Name.StartsWith(Prefix,ESearchCase::IgnoreCase)) { lua_pushstring(S,TCHAR_TO_UTF8(*Name)); if(++Count>=Max) break; }
        return Count;
    });
    // The private realm has no Battle.net presence service. A character whisper
    // must follow the normal realm path instead of being treated as a BN whisper.
    RegisterPanel(L,"GetAutoCompletePresenceID",[](lua_State* S)->int { lua_pushnil(S); return 1; });
    RegisterPanel(L,"UnitPVPRank",[](lua_State* S)->int { const auto* P=ResolveUnitToken(S); lua_pushinteger(S,P && P->IsPlayer()?P->GetFieldByte(PlayerField::BASE+0x0007,2):0); return 1; });
    RegisterPanel(L,"GetDungeonDifficulty",[](lua_State* S)->int { auto* C=GetContext(S); lua_pushinteger(S,C && C->ConnectionManager?C->ConnectionManager->PacketHandler.DungeonDifficulty+1:1); return 1; });
    RegisterPanel(L,"GetRaidDifficulty",[](lua_State* S)->int { auto* C=GetContext(S); lua_pushinteger(S,C && C->ConnectionManager?C->ConnectionManager->PacketHandler.RaidDifficulty+1:1); return 1; });
    RegisterPanel(L,"SetDungeonDifficulty",[](lua_State* S)->int { auto* C=GetContext(S); const uint32 Mode=luaL_checkinteger(S,1)-1; if(C && C->ConnectionManager && Mode<2) { TArray<uint8> Data; Data.Append(reinterpret_cast<const uint8*>(&Mode),4); C->ConnectionManager->SendRawPacket(0x329,Data); } return 0; });
    RegisterPanel(L,"SetRaidDifficulty",[](lua_State* S)->int { auto* C=GetContext(S); const uint32 Mode=luaL_checkinteger(S,1)-1; if(C && C->ConnectionManager && Mode<4) { TArray<uint8> Data; Data.Append(reinterpret_cast<const uint8*>(&Mode),4); C->ConnectionManager->SendRawPacket(0x4EB,Data); } return 0; });
    RegisterPanel(L, "RequestRaidInfo", [](lua_State* S) -> int {
        const auto* Context = GetContext(S);
        if (Context && Context->ConnectionManager && Context->ConnectionManager->GetState() == EWowSessionState::WorldInGame)
            Context->ConnectionManager->PacketHandler.QuerySavedInstances();
        return 0;
    });
    RegisterPanel(L, "SetSavedInstanceExtend", [](lua_State* S) -> int {
        const lua_Integer Index = luaL_checkinteger(S, 1);
        luaL_checktype(S, 2, LUA_TBOOLEAN);
        const auto* Context = GetContext(S);
        if (Index > 0 && Index <= MAX_int32 && Context && Context->ConnectionManager &&
            Context->ConnectionManager->GetState() == EWowSessionState::WorldInGame)
        {
            Context->ConnectionManager->PacketHandler.SetSavedInstanceExtend(int32(Index - 1),
                lua_toboolean(S, 2) != 0, FDbcStore::Get().Maps());
        }
        return 0;
    });
    RegisterPanel(L, "CanShowResetInstances", [](lua_State* S)->int {
        const auto* C = GetContext(S);
        if (C && C->ConnectionManager && C->ConnectionManager->PacketHandler.CanShowResetInstances()) lua_pushinteger(S, 1);
        else lua_pushnil(S);
        return 1;
    });
    RegisterPanel(L, "ResetInstances", [](lua_State* S)->int {
        auto* C = GetContext(S);
        if (C && C->ConnectionManager && C->ConnectionManager->GetState() == EWowSessionState::WorldInGame)
            C->ConnectionManager->PacketHandler.SendResetInstances();
        return 0;
    });
    RegisterPanel(L,"GetInstanceBootTimeRemaining",[](lua_State* S)->int {
        const auto* C = GetContext(S);
        lua_pushinteger(S, C && C->ConnectionManager
            ? C->ConnectionManager->PacketHandler.InstanceBootSeconds(FPlatformTime::Seconds()) : 0);
        return 1;
    });
    RegisterPanel(L,"GetNumSavedInstances",[](lua_State* S)->int { auto* C=GetContext(S); lua_pushinteger(S,C && C->ConnectionManager?C->ConnectionManager->PacketHandler.SavedInstances.Num():0); return 1; });
    RegisterPanel(L,"GetSavedInstanceInfo",[](lua_State* S)->int {
        const auto* Context = GetContext(S);
        const lua_Integer Index = luaL_checkinteger(S, 1);
        if (!Context || !Context->ConnectionManager || Index < 1 ||
            Index > Context->ConnectionManager->PacketHandler.SavedInstances.Num())
        {
            lua_pushnil(S);
            return 1;
        }
        const auto& Save = Context->ConnectionManager->PacketHandler.SavedInstances[int32(Index - 1)];
        const auto& Maps = FDbcStore::Get().Maps();
        const auto* Map = Maps.GetById(Save.Map);
        const auto* Mode = Maps.GetDifficulty(Save.Map, Save.Difficulty);
        lua_pushstring(S, Map ? TCHAR_TO_UTF8(*Map->Name) : "");
        lua_pushinteger(S, uint32(Save.Id));
        lua_pushinteger(S, Save.Reset);
        lua_pushinteger(S, Save.Difficulty + 1);
        lua_pushboolean(S, Save.Locked);
        lua_pushboolean(S, Save.Extended);
        lua_pushinteger(S, uint32(Save.Id >> 32));
        lua_pushboolean(S, Map && Map->MapType == 2);
        lua_pushinteger(S, Mode && Mode->MaxPlayers ? Mode->MaxPlayers : Map ? Map->MaxPlayers : 0);
        const FString DifficultyName = Mode && Context->EventSystem ? Context->EventSystem->ResolveText(Mode->Label) : FString();
        lua_pushstring(S, TCHAR_TO_UTF8(*DifficultyName));
        return 10;
    });
    RegisterPanel(L,"GetCurrentArenaSeason",[](lua_State* S)->int { auto* C=GetContext(S); lua_pushinteger(S,C && C->ConnectionManager?C->ConnectionManager->PacketHandler.WorldStates.FindRef(3901):0); return 1; });
    RegisterPanel(L, "PetCanBeDismissed", [](lua_State* S) -> int {
        const auto* Context = GetContext(S);
        lua_pushboolean(S, Context && Context->ConnectionManager &&
            WowPetDismiss::GetDismissiblePetGuid(Context->ConnectionManager->PacketHandler));
        return 1;
    });
    RegisterPanel(L, "PetDismiss", [](lua_State* S) -> int {
        if (const auto* Context = GetContext(S); Context && Context->ConnectionManager)
            WowPetDismiss::DismissPet(*Context->ConnectionManager);
        return 0;
    });
    RegisterPanel(L,"GetPVPRankInfo",[](lua_State* S)->int {
        const int32 Rank=luaL_checkinteger(S,1); auto* C=GetContext(S); const auto* P=C && C->EntityManager?C->EntityManager->GetLocalPlayer():nullptr; const auto* Race=P?FDbcStore::Get().ChrRaces().GetById(P->GetRaceId()):nullptr;
        if(Rank<=0) lua_pushnil(S); else { const FString Name=FString::Printf(TEXT("PVP_RANK_%d_%d%s"),Rank,Race && Race->FactionGroup==1?1:0,P && P->GetGenderId()==1?TEXT("_FEMALE"):TEXT("")); lua_getglobal(S,TCHAR_TO_UTF8(*Name)); } lua_pushinteger(S,Rank>=5?Rank-4:0); return 2;
    });
    RegisterPanel(L,"ReloadUI",[](lua_State* S)->int { auto* C=GetContext(S); if(C && C->ReloadUI) C->ReloadUI(); return 0; });
    RegisterPanel(L, "Logout", [](lua_State* S) -> int
    {
        const auto* Context = GetContext(S);
        if (Context && Context->ConnectionManager && Context->ConnectionManager->RequestLogout())
            FWowSavedVariables::SaveAll(S);
        return 0;
    });
    RegisterPanel(L,"CancelLogout",[](lua_State* S)->int { auto* C=GetContext(S); if(C && C->ConnectionManager) C->ConnectionManager->CancelLogout(); return 0; });
    RegisterPanel(L,"GetGuildRosterMOTD",[](lua_State* S)->int { auto* C=GetContext(S); lua_pushstring(S,C && C->ConnectionManager?TCHAR_TO_UTF8(*C->ConnectionManager->PacketHandler.GuildMotd):""); return 1; });
    RegisterPanel(L, "KBSystem_GetMOTD", [](lua_State* S) -> int
    {
        const auto* Context = GetContext(S);
        const auto* Motd = Context && Context->ConnectionManager ? &Context->ConnectionManager->PacketHandler.GetServerMotd() : nullptr;
        if (Motd && Motd->IsSet()) lua_pushstring(S, TCHAR_TO_UTF8(*Motd->GetValue()));
        else lua_pushnil(S);
        return 1;
    });
    RegisterPanel(L,"UnitSex",[](lua_State* S)->int { const auto* E=ResolveUnitToken(S); lua_pushinteger(S,E?E->GetFieldByte(UnitField::BYTES_0,2)+2:0); return 1; });
    RegisterPanel(L,"GetDailyQuestsCompleted",[](lua_State* S)->int { auto* C=GetContext(S); const auto* P=C && C->EntityManager?C->EntityManager->GetLocalPlayer():nullptr; int32 Count=0; if(P) for(int32 I=0;I<25;++I) Count+=P->GetField(PlayerField::BASE+0x046C+I)!=0; lua_pushinteger(S,Count); return 1; });
    RegisterPanel(L,"GetMaxDailyQuests",[](lua_State* S)->int { lua_pushinteger(S,25); return 1; });
    RegisterPanel(L,"GetQuestResetTime",[](lua_State* S)->int {
        const auto* C = GetContext(S);
        lua_pushinteger(S, C && C->ConnectionManager
            ? C->ConnectionManager->PacketHandler.QuestResetSeconds(FPlatformTime::Seconds()) : 0);
        return 1;
    });
    RegisterPanel(L,"GetAbandonQuestName",[](lua_State* S)->int {
        auto* C = GetContext(S);
        const auto* T = QuestData(C, C ? QuestById(C, C->AbandonQuestId) : nullptr);
        if (T) lua_pushstring(S, TCHAR_TO_UTF8(*T->Title)); else lua_pushnil(S);
        return 1;
    });
    RegisterPanel(L,"GetAbandonQuestItems",[](lua_State* S)->int {
        const FString Items = AbandonItems(GetContext(S));
        if (Items.IsEmpty()) return 0;
        lua_pushstring(S, TCHAR_TO_UTF8(*Items));
        return 1;
    });
    RegisterPanel(L, "GetQuestLogPushable", [](lua_State* S)->int
    {
        auto* C = GetContext(S);
        const auto* Quest = QuestData(C, SelectedQuest(C, int32(lua_tointeger(S, 1))));
        if (!Quest || !(Quest->Flags & FWowQuestTemplate::ShareableFlag)) return 0;
        lua_pushinteger(S, 1);
        return 1;
    });
    RegisterPanel(L, "QuestLogPushQuest", [](lua_State* S)->int
    {
        auto* C = GetContext(S);
        const auto* Quest = SelectedQuest(C, int32(lua_tointeger(S, 1)));
        if (Quest) C->ConnectionManager->SendQuestShare(Quest->QuestId);
        return 0;
    });
    RegisterPanel(L, "IsUnitOnQuest", [](lua_State* S)->int
    {
        const int32 Index = int32(luaL_checkinteger(S, 1));
        luaL_checkstring(S, 2);
        auto* C = GetContext(S);
        const auto* Quest = Index > 0 ? SelectedQuest(C, Index) : nullptr;
        const auto* Unit = Quest ? ResolveUnitToken(S, 2) : nullptr;
        const auto* Player = Unit && C->EntityManager ? C->EntityManager->Find(Unit->Guid) : nullptr;
        if (Player && Player->IsPlayer())
        {
            const auto& Group = C->ConnectionManager->PacketHandler.GroupInfo;
            const auto* Member = Group.FindMember(Player->Guid);
            const bool bPartyMember = Player->Guid == C->EntityManager->LocalPlayerGuid
                || (Member && (!Group.IsRaidGroup() || Member->Group == Group.SelfSubgroup));
            if (bPartyMember && QuestField(Player, Quest->QuestId))
            {
                lua_pushinteger(S, 1);
                return 1;
            }
        }
        lua_pushnil(S);
        return 1;
    });
    RegisterPanel(L,"GetTrackedAchievements",[](lua_State* S)->int {
        TArray<int32> Tracked; lua_getglobal(S,"IdleWowUIState");
        if(lua_istable(S,-1)) { lua_pushnil(S); while(lua_next(S,-2)) { if(lua_type(S,-2)==LUA_TSTRING && lua_tonumber(S,-1)!=0) { const FString Key=UTF8_TO_TCHAR(lua_tostring(S,-2)); if(Key.StartsWith(TEXT("achievementWatch"))) { const int32 Id=FCString::Atoi(*Key.Mid(16)); if(Id>0) Tracked.AddUnique(Id); } } lua_pop(S,1); } } lua_pop(S,1);
        Tracked.Sort(); for(int32 Id:Tracked) lua_pushinteger(S,Id); return Tracked.Num();
    });
    RegisterPanel(L,"AddTrackedAchievement",[](lua_State* S)->int { const int32 Id=luaL_checkinteger(S,1); if(Id>0) SetUiPreference(S,FString::Printf(TEXT("achievementWatch%d"),Id),1); if(auto* C=GetContext(S); C && C->EventSystem) C->EventSystem->FireEvent(TEXT("TRACKED_ACHIEVEMENT_UPDATE")); return 0; });
    RegisterPanel(L,"RemoveTrackedAchievement",[](lua_State* S)->int { SetUiPreference(S,FString::Printf(TEXT("achievementWatch%d"),int32(luaL_checkinteger(S,1))),0); if(auto* C=GetContext(S); C && C->EventSystem) C->EventSystem->FireEvent(TEXT("TRACKED_ACHIEVEMENT_UPDATE")); return 0; });
    RegisterPanel(L,"IsTrackedAchievement",[](lua_State* S)->int { lua_pushboolean(S,GetUiPreference(S,FString::Printf(TEXT("achievementWatch%d"),int32(luaL_checkinteger(S,1))))!=0); return 1; });
    RegisterPanel(L,"GetQuestLogIsAutoComplete",[](lua_State* S)->int { auto* C=GetContext(S); const auto* T=QuestData(C,SelectedQuest(C,luaL_optinteger(S,1,0))); lua_pushboolean(S,T && (T->Flags&0x10000)); return 1; });
    RegisterPanel(L, "ShiftQuestWatches", [](lua_State* S) -> int
    {
        const int32 From = luaL_checkinteger(S, 1), To = luaL_checkinteger(S, 2);
        auto* C = GetContext(S);
        if (!C || !C->ConnectionManager || From < 1 || To < 1) return 0;
        SyncWatchedQuests(S, C);
        auto& Order = C->QuestWatchOrder;
        if (Order.IsValidIndex(From - 1) && Order.IsValidIndex(To - 1) && From != To)
        {
            const uint32 Quest = Order[From - 1];
            Order.RemoveAt(From - 1, 1, EAllowShrinking::No);
            Order.Insert(Quest, To - 1);
        }
        return 0;
    });
    RegisterPanel(L, "SortQuestWatches", [](lua_State* S) -> int
    {
        auto* C = GetContext(S);
        bool bSorted = false;
        if (C && C->ConnectionManager)
        {
            SyncWatchedQuests(S, C);
            bSorted = SortWatchedQuests(C, TrackerSortMode(S));
        }
        lua_pushboolean(S, bSorted);
        return 1;
    });
    RegisterPanel(L,"GetNumQuestWatches",[](lua_State* S)->int { lua_pushinteger(S,QuestWatches(S).Num()); return 1; });
    RegisterPanel(L,"GetQuestIndexForWatch",[](lua_State* S)->int { const auto Rows=QuestWatches(S); const int32 I=luaL_checkinteger(S,1)-1; if(Rows.IsValidIndex(I)) lua_pushinteger(S,Rows[I]); else lua_pushnil(S); return 1; });
    RegisterPanel(L,"GetQuestWatchIndex",[](lua_State* S)->int { const int32 I=QuestWatches(S).Find(luaL_checkinteger(S,1)); if(I>=0) lua_pushinteger(S,I+1); else lua_pushnil(S); return 1; });
    RegisterPanel(L,"IsQuestWatched",[](lua_State* S)->int { lua_pushboolean(S,QuestWatches(S).Contains(luaL_checkinteger(S,1))); return 1; });
    RegisterPanel(L,"AddQuestWatch",[](lua_State* S)->int { auto* C=GetContext(S); const auto* Q=SelectedQuest(C,luaL_checkinteger(S,1)); if(Q) { SetUiPreference(S,FString::Printf(TEXT("questWatch%u"),Q->QuestId),1); if(C->EventSystem) C->EventSystem->FireEvent(TEXT("QUEST_WATCH_UPDATE")); } return 0; });
    RegisterPanel(L,"RemoveQuestWatch",[](lua_State* S)->int { auto* C=GetContext(S); const auto* Q=SelectedQuest(C,luaL_checkinteger(S,1)); if(Q) { SetUiPreference(S,FString::Printf(TEXT("questWatch%u"),Q->QuestId),0); C->QuestWatchOrder.Remove(Q->QuestId); if(C->EventSystem) C->EventSystem->FireEvent(TEXT("QUEST_WATCH_UPDATE")); } return 0; });
    RegisterPanel(L, "CollapseQuestHeader", [](lua_State* S) -> int { return SetQuestHeaders(S, true); });
    RegisterPanel(L, "ExpandQuestHeader", [](lua_State* S) -> int { return SetQuestHeaders(S, false); });
    RegisterPanel(L, "GetQuestSortIndex", [](lua_State* S) -> int
    {
        auto* C = GetContext(S);
        const auto* Row = QuestJournalRow(C, luaL_checkinteger(S, 1));
        const int32 Group = Row ? Row->Group : 0;
        // The stock watch link passes this result directly to ExpandQuestHeader.
        const int32 Header = Group ? C->JournalRows.IndexOfByPredicate([Group](const auto& Entry)
        {
            return !Entry.QuestId && Entry.Group == Group;
        }) + 1 : 0;
        lua_pushinteger(S, Header);
        return 1;
    });
    RegisterPanel(L, "GetNumQuestLogEntries", [](lua_State* S) -> int
    {
        auto* C = GetContext(S);
        if (C && C->ConnectionManager) RefreshQuestJournal(C);
        lua_pushinteger(S, C && C->ConnectionManager ? C->JournalVisibleCount : 0);
        lua_pushinteger(S, C && C->ConnectionManager ? C->JournalSourceIds.Num() : 0);
        return 2;
    });
    RegisterPanel(L,"SelectQuestLogEntry",[](lua_State* S)->int {
        auto* C = GetContext(S);
        const int32 Index = luaL_checkinteger(S, 1);
        const auto* Quest = Index > 0 ? SelectedQuest(C, Index) : nullptr;
        if (C) C->SelectedQuestId = Quest ? Quest->QuestId : 0;
        return 0;
    });
    RegisterPanel(L,"GetQuestLogSelection",[](lua_State* S)->int {
        auto* C = GetContext(S);
        lua_pushinteger(S, C ? QuestLogIndex(C, C->SelectedQuestId) : 0);
        return 1;
    });
    RegisterPanel(L,"ToggleQuestLog",[](lua_State* S)->int { lua_getglobal(S,"ToggleFrame"); lua_getglobal(S,"QuestLogFrame"); lua_call(S,1,0); return 0; });
    RegisterPanel(L,"IsCurrentQuestFailed",[](lua_State* S)->int { const auto* Q=SelectedQuest(GetContext(S)); lua_pushboolean(S,Q && (Q->State&2)); return 1; });
    RegisterPanel(L,"GetSuggestedGroupNum",[](lua_State* S)->int {
        const auto* Quest = QuestDialog(GetContext(S));
        lua_pushinteger(S, Quest ? Quest->SuggestedPlayers : 0);
        return 1;
    });
    RegisterPanel(L,"GetTitleText",[](lua_State* S)->int { return PushQuestDialogText(S, EQuestTextField::Title); });
    RegisterPanel(L,"GetQuestText",[](lua_State* S)->int { return PushQuestDialogText(S, EQuestTextField::Description); });
    RegisterPanel(L,"GetObjectiveText",[](lua_State* S)->int { return PushQuestDialogText(S, EQuestTextField::Objectives); });
    RegisterPanel(L,"GetProgressText",[](lua_State* S)->int { return PushQuestDialogText(S, EQuestTextField::Progress); });
    RegisterPanel(L,"GetRewardText",[](lua_State* S)->int { return PushQuestDialogText(S, EQuestTextField::Reward); });
    RegisterPanel(L,"GetQuestBackgroundMaterial",[](lua_State* S)->int {
        const auto* Context = GetContext(S);
        const auto* Quest = QuestDialog(Context);
        const auto* Menu = Quest ? nullptr : ShownQuestMenu(Context, true);
        const auto* Material = Quest || Menu ? WowQuestDialogText::BackgroundMaterial(Context->ConnectionManager->PacketHandler,
            Quest ? Quest->QuestGiverGuid : Menu->Guid) : nullptr;
        if (Material) lua_pushstring(S, TCHAR_TO_UTF8(**Material)); else lua_pushnil(S);
        return 1;
    });
    RegisterPanel(L,"QuestFlagsPVP",[](lua_State* S)->int {
        const auto* Context = GetContext(S);
        const auto* Quest = QuestDialog(Context);
        PushQuestMenuFlag(S, Quest && WowQuestDialogActions::FlagsPvP(*Quest,
            WowQuestDialogActions::IsPvPRealm(Context->ConnectionManager)));
        return 1;
    });
    RegisterPanel(L,"QuestGetAutoAccept",[](lua_State* S)->int {
        const auto* Quest = QuestDialog(GetContext(S));
        PushQuestMenuFlag(S, Quest && WowQuestDialogActions::AutoAccepts(*Quest));
        return 1;
    });
    RegisterPanel(L,"AcceptQuest",[](lua_State* S)->int {
        if (const auto Dialog = QuestActionWidget(S)) Dialog->AcceptCurrentQuest();
        return 0;
    });
    RegisterPanel(L,"CompleteQuest",[](lua_State* S)->int {
        if (const auto Dialog = QuestActionWidget(S)) Dialog->ContinueCurrentQuest();
        return 0;
    });
    const auto DismissQuest = [](lua_State* S)->int {
        if (const auto Dialog = QuestActionWidget(S, true)) Dialog->DismissCurrentQuest();
        return 0;
    };
    RegisterPanel(L,"CloseQuest",DismissQuest);
    RegisterPanel(L,"DeclineQuest",[](lua_State* S)->int {
        if (const auto Dialog = QuestActionWidget(S, true)) Dialog->DeclineCurrentQuest();
        return 0;
    });
    RegisterPanel(L,"GetQuestReward",RequestQuestReward);
    RegisterPanel(L,"QuestChooseRewardError",[](lua_State* S)->int {
        const auto* Context = GetContext(S);
        if (QuestDialog(Context) && Context->bQuestRewardPage)
            WowQuestDialogActions::ReportError(Context->EventSystem, TEXT("ERR_QUEST_MUST_CHOOSE"));
        return 0;
    });
    RegisterPanel(L,"GetNumQuestChoices",[](lua_State* S)->int { return PushQuestDialogItemCount(S, "choice"); });
    RegisterPanel(L,"GetNumQuestItems",[](lua_State* S)->int { return PushQuestDialogItemCount(S, "required", true); });
    RegisterPanel(L,"GetNumQuestRewards",[](lua_State* S)->int { return PushQuestDialogItemCount(S, "reward"); });
    RegisterPanel(L,"GetQuestItemInfo",PushQuestDialogItemInfo);
    RegisterPanel(L,"GetNumAvailableQuests",[](lua_State* S)->int { return PushQuestMenuCount(S, true, false); });
    RegisterPanel(L,"GetNumActiveQuests",[](lua_State* S)->int { return PushQuestMenuCount(S, true, true); });
    RegisterPanel(L,"GetGreetingText",[](lua_State* S)->int { return PushGossipText(S, true); });
    RegisterPanel(L,"GetActiveTitle",[](lua_State* S)->int {
        const auto* Row = FindQuestMenuRow(S, true);
        if (Row) lua_pushstring(S, TCHAR_TO_UTF8(*Row->Title));
        else lua_pushnil(S);
        lua_pushboolean(S, Row && WowQuestMenuUi::IsComplete(GetContext(S)->ConnectionManager->PacketHandler, Row->Id));
        return 2;
    });
    RegisterPanel(L,"GetAvailableTitle",[](lua_State* S)->int {
        if (const auto* Row = FindQuestMenuRow(S, false)) lua_pushstring(S, TCHAR_TO_UTF8(*Row->Title));
        else lua_pushnil(S);
        return 1;
    });
    RegisterPanel(L,"GetAvailableQuestInfo",[](lua_State* S)->int {
        const auto* Row = FindQuestMenuRow(S, false);
        PushQuestMenuAvailableFlags(S, Row, QuestMenuPlayerLevel(GetContext(S)));
        return 3;
    });
    RegisterPanel(L,"IsActiveQuestTrivial",[](lua_State* S)->int {
        const auto* Row = FindQuestMenuRow(S, true);
        PushQuestMenuFlag(S, Row && WowQuestMenuUi::IsTrivial(Row->Level, QuestMenuPlayerLevel(GetContext(S))));
        return 1;
    });
    RegisterPanel(L,"GetNumGossipAvailableQuests",[](lua_State* S)->int { return PushQuestMenuCount(S, false, false); });
    RegisterPanel(L,"GetNumGossipActiveQuests",[](lua_State* S)->int { return PushQuestMenuCount(S, false, true); });
    RegisterPanel(L,"GetGossipAvailableQuests",[](lua_State* S)->int { return PushGossipQuests(S, false); });
    RegisterPanel(L,"GetGossipActiveQuests",[](lua_State* S)->int { return PushGossipQuests(S, true); });
    RegisterPanel(L,"GetGossipText",[](lua_State* S)->int { return PushGossipText(S, false); });
    RegisterPanel(L,"GetGossipOptions",PushGossipOptions);
    RegisterPanel(L,"GetNumGossipOptions",[](lua_State* S)->int {
        const auto* Menu = ShownQuestMenu(GetContext(S), false);
        lua_pushinteger(S, Menu ? Menu->Options.Num() : 0);
        return 1;
    });
    RegisterPanel(L,"SelectAvailableQuest",[](lua_State* S)->int { return SelectQuestMenuRow(S, true, false); });
    RegisterPanel(L,"SelectActiveQuest",[](lua_State* S)->int { return SelectQuestMenuRow(S, true, true); });
    RegisterPanel(L,"SelectGossipAvailableQuest",[](lua_State* S)->int { return SelectQuestMenuRow(S, false, false); });
    RegisterPanel(L,"SelectGossipActiveQuest",[](lua_State* S)->int { return SelectQuestMenuRow(S, false, true); });
    RegisterPanel(L,"SelectGossipOption",SelectGossipMenuOption);
    RegisterPanel(L,"GetQuestLogGroupNum",[](lua_State* S)->int { auto* C=GetContext(S); const auto* Q=QuestData(C,SelectedQuest(C)); lua_pushinteger(S,Q?Q->Group:0); return 1; });
    RegisterPanel(L,"GetQuestGreenRange",[](lua_State* S)->int {
        lua_pushinteger(S, WowQuestMenuUi::GreenRange(QuestMenuPlayerLevel(GetContext(S))));
        return 1;
    });
    RegisterPanel(L,"GetQuestLink",[](lua_State* S)->int {
        auto* C = GetContext(S);
        const int32 Index = luaL_checkinteger(S, 1);
        const auto* Quest = Index > 0 ? SelectedQuest(C, Index) : nullptr;
        const auto* T = QuestData(C, Quest);
        if (!T || T->Title.IsEmpty()) return PushOptionalLink(S, {});
        const auto* P = C->EntityManager ? C->EntityManager->GetLocalPlayer() : nullptr;
        const int32 Level = T->Level == -1 && P ? P->GetLevel() : T->Level;
        const int32 Delta = P ? Level - P->GetLevel() : 0;
        const TCHAR* Color = Delta >= 5 ? TEXT("ffff2020") : Delta >= 3 ? TEXT("ffff8040") :
            Delta >= -2 ? TEXT("ffffff00") : -Delta <= WowQuestMenuUi::GreenRange(P ? P->GetLevel() : 0) ? TEXT("ff40c040") : TEXT("ff808080");
        return PushOptionalLink(S, FString::Printf(TEXT("|c%s|Hquest:%u:%d|h[%s]|h|r"), Color, Quest->QuestId, T->Level, *T->Title));
    });
    RegisterPanel(L,"GetQuestItemLink",[](lua_State* S)->int { return PushQuestItemLink(S, false); });
    RegisterPanel(L,"GetQuestLogItemLink",[](lua_State* S)->int { return PushQuestItemLink(S, true); });
    RegisterPanel(L,"GetQuestSpellLink",[](lua_State* S)->int {
        return PushOptionalLink(S, QuestSpellLink(QuestRewardSpellId(GetContext(S), false)));
    });
    RegisterPanel(L,"GetQuestLogSpellLink",[](lua_State* S)->int {
        return PushOptionalLink(S, QuestSpellLink(QuestRewardSpellId(GetContext(S), true)));
    });
    RegisterPanel(L,"GetQuestLogTitle",[](lua_State* S)->int {
        auto* C = GetContext(S);
        const int32 Index = luaL_checkinteger(S, 1);
        const auto* Row = QuestJournalRow(C, Index);
        if (Row && !Row->QuestId)
        {
            lua_pushstring(S, TCHAR_TO_UTF8(*Row->Header));
            lua_pushinteger(S, 0);
            lua_pushnil(S);
            lua_pushinteger(S, 0);
            lua_pushinteger(S, 1);
            if (C->CollapsedQuestGroups.Contains(Row->Group)) lua_pushinteger(S, 1);
            else lua_pushnil(S);
            lua_pushnil(S);
            lua_pushnil(S);
            lua_pushinteger(S, 0);
            return 9;
        }
        const auto* Q = Row ? SelectedQuest(C, Index) : nullptr;
        const auto* T = QuestData(C, Q);
        if (!Q) { lua_pushnil(S); return 1; }
        lua_pushstring(S,TCHAR_TO_UTF8(*(T?T->Title:TEXT("Retrieving quest information...")))); const auto* P=C->EntityManager?C->EntityManager->GetLocalPlayer():nullptr;
        lua_pushinteger(S,T && T->Level>0?T->Level:P?P->GetLevel():0); lua_pushnil(S); lua_pushinteger(S,T?T->Group:0); lua_pushnil(S); lua_pushnil(S);
        if(Q->State&2) lua_pushinteger(S,-1); else if(Q->State&1) lua_pushinteger(S,1); else lua_pushnil(S);
        lua_pushboolean(S,T && (T->Flags&0x1000)!=0); lua_pushinteger(S,Q->QuestId); return 9;
    });
    RegisterPanel(L,"GetQuestLogQuestText",[](lua_State* S)->int { auto* C=GetContext(S); const auto* T=QuestData(C,SelectedQuest(C)); lua_pushstring(S,TCHAR_TO_UTF8(*QuestText(C,T?T->Details:FString()))); lua_pushstring(S,TCHAR_TO_UTF8(*QuestText(C,T?T->Objectives:FString()))); return 2; });
    RegisterPanel(L,"GetQuestLogRewardMoney",[](lua_State* S)->int { auto* C=GetContext(S); const auto* T=QuestData(C,SelectedQuest(C)); lua_pushinteger(S,T?FMath::Max(T->Money,0):0); return 1; });
    RegisterPanel(L,"GetNumQuestLogRewards",[](lua_State* S)->int { auto* C=GetContext(S); const auto* Q=QuestData(C,SelectedQuest(C)); lua_pushinteger(S,Q?Q->Rewards.Num():0); return 1; });
    RegisterPanel(L,"GetNumQuestLogChoices",[](lua_State* S)->int { auto* C=GetContext(S); const auto* Q=QuestData(C,SelectedQuest(C)); lua_pushinteger(S,Q?Q->Choices.Num():0); return 1; });
    RegisterPanel(L,"GetQuestLogRewardInfo",[](lua_State* S)->int { return QuestRewardInfo(S,false); });
    RegisterPanel(L,"GetQuestLogChoiceInfo",[](lua_State* S)->int { return QuestRewardInfo(S,true); });
    RegisterPanel(L,"GetRewardXP",[](lua_State* S)->int {
        const auto* C = GetContext(S);
        const auto* Q = DialogReward(C);
        lua_pushinteger(S, Q ? C->ConnectionManager->PacketHandler.EntityManager.GetQuestDialogRewardXP(*Q) : 0);
        return 1;
    });
    RegisterPanel(L,"GetRewardMoney",[](lua_State* S)->int {
        const auto* Q = DialogReward(GetContext(S));
        lua_pushinteger(S, Q ? Q->RewardMoney : 0);
        return 1;
    });
    RegisterPanel(L,"GetQuestMoneyToGet",[](lua_State* S)->int {
        const auto* Q = QuestDialog(GetContext(S));
        const uint32 Money = Q ? (Q->RequestedItems.IsSet() ? Q->RequestedItems->Money : Q->RequiredMoney) : 0;
        lua_pushinteger(S, Money);
        return 1;
    });
    RegisterPanel(L,"IsQuestCompletable",[](lua_State* S)->int {
        const auto* C = GetContext(S);
        const auto* Q = QuestDialog(C);
        if (Q && C->ConnectionManager->PacketHandler.EntityManager.CanCompleteQuestRequest(*Q))
            lua_pushinteger(S, 1);
        else lua_pushnil(S);
        return 1;
    });
    RegisterPanel(L,"GetRewardHonor",[](lua_State* S)->int { const auto* Q = DialogReward(GetContext(S)); lua_pushinteger(S, Q ? Q->HonorTenths / 10 : 0); return 1; });
    RegisterPanel(L,"GetRewardTalents",[](lua_State* S)->int { const auto* Q = DialogReward(GetContext(S)); lua_pushinteger(S, Q ? Q->Talents : 0); return 1; });
    RegisterPanel(L,"GetRewardArenaPoints",[](lua_State* S)->int { const auto* Q = DialogReward(GetContext(S)); lua_pushinteger(S, Q ? Q->ArenaPoints : 0); return 1; });
    RegisterPanel(L,"GetRewardTitle",[](lua_State* S)->int {
        const auto* C = GetContext(S); const auto* Q = DialogReward(C); return PushQuestRewardTitle(S, C, Q ? Q->TitleId : 0);
    });
    RegisterPanel(L,"GetRewardSpell",[](lua_State* S)->int {
        const auto* Q = DialogReward(GetContext(S)); return PushQuestRewardSpell(S, Q ? Q->DisplaySpell : 0, Q ? Q->CastSpell : 0);
    });
    RegisterPanel(L,"GetQuestLogRewardHonor",[](lua_State* S)->int { auto* C=GetContext(S); const auto* Q=QuestData(C,SelectedQuest(C)); lua_pushinteger(S,Q?Q->Honor:0); return 1; });
    RegisterPanel(L,"GetQuestLogRewardTalents",[](lua_State* S)->int { auto* C=GetContext(S); const auto* Q=QuestData(C,SelectedQuest(C)); lua_pushinteger(S,Q?Q->Talents:0); return 1; });
    RegisterPanel(L,"GetQuestLogRewardArenaPoints",[](lua_State* S)->int { auto* C=GetContext(S); const auto* Q=QuestData(C,SelectedQuest(C)); lua_pushinteger(S,Q?Q->ArenaPoints:0); return 1; });
    RegisterPanel(L,"GetQuestLogRewardTitle",[](lua_State* S)->int {
        auto* C=GetContext(S); const auto* Q=QuestData(C,SelectedQuest(C)); return PushQuestRewardTitle(S, C, Q ? Q->TitleId : 0);
    });
    RegisterPanel(L,"GetQuestLogRewardSpell",[](lua_State* S)->int {
        auto* C=GetContext(S); const auto* Q=QuestData(C,SelectedQuest(C));
        return PushQuestRewardSpell(S, Q ? Q->RewardSpell : 0, Q ? int32(Q->RewardSpellCast) : 0);
    });
    RegisterPanel(L,"GetQuestLogRewardXP",[](lua_State* S)->int {
        auto* C=GetContext(S); const auto* Q=QuestData(C,SelectedQuest(C)); const auto* P=C && C->EntityManager?C->EntityManager->GetLocalPlayer():nullptr; uint32 XP=0;
        if(Q && P && P->GetLevel()<80) { const int32 Level=Q->Level<0?P->GetLevel():Q->Level; XP=FMath::Clamp(2*(Level-int32(P->GetLevel()))+20,1,10)*FDbcStore::Get().QuestXP(Level,Q->XPDifficulty)/10; const uint32 Step=XP<=100?5:XP<=500?10:XP<=1000?25:50; XP=((XP+Step/2)/Step)*Step; } lua_pushinteger(S,XP); return 1;
    });
    RegisterPanel(L,"ProcessQuestLogRewardFactions",[](lua_State* S)->int { SelectedQuest(GetContext(S)); return 0; });
    RegisterPanel(L,"GetNumQuestLogRewardFactions",[](lua_State* S)->int { auto* C=GetContext(S); const auto* Q=QuestData(C,SelectedQuest(C)); int32 Count=0; if(Q) for(uint32 Id:Q->RewardFactionId) Count+=Id!=0; lua_pushinteger(S,Count); return 1; });
    RegisterPanel(L,"GetQuestLogRewardFactionInfo",[](lua_State* S)->int { auto* C=GetContext(S); const auto* Q=QuestData(C,SelectedQuest(C)); const int32 Wanted=luaL_checkinteger(S,1); int32 Row=0; if(Q) for(int32 I=0;I<5;++I) if(Q->RewardFactionId[I] && ++Row==Wanted) { lua_pushinteger(S,Q->RewardFactionId[I]); lua_pushinteger(S,Q->RewardFactionOverride[I]?Q->RewardFactionOverride[I]:100*FDbcStore::Get().QuestReputation(Q->RewardFactionValue[I])); return 2; } lua_pushnil(S); return 1; });
    RegisterPanel(L,"GetQuestLogRequiredMoney",[](lua_State* S)->int { auto* C=GetContext(S); const auto* T=QuestData(C,SelectedQuest(C,luaL_optinteger(S,1,0))); lua_pushinteger(S,T?FMath::Max(-T->Money,0):0); return 1; });
    RegisterPanel(L,"GetQuestLogCompletionText",[](lua_State* S)->int { auto* C=GetContext(S); const auto* T=QuestData(C,SelectedQuest(C,luaL_optinteger(S,1,0))); lua_pushstring(S,TCHAR_TO_UTF8(*QuestText(C,T?((T->Flags&0x40000) || T->CompletedText.IsEmpty()?T->Objectives:T->CompletedText):FString()))); return 1; });
    RegisterPanel(L,"GetNumQuestLeaderBoards",[](lua_State* S)->int {
        auto* C=GetContext(S);
        const auto* T=QuestData(C,SelectedQuest(C,luaL_optinteger(S,1,0)));
        int32 Count=0;
        if(T)
        {
            Count+=!T->AreaDescription.IsEmpty();
            for(uint32 Id:T->CreatureId) Count+=Id!=0;
            for(uint32 Id:T->ItemId) Count+=Id!=0;
        }
        lua_pushinteger(S,Count);
        return 1;
    });
    RegisterPanel(L,"GetQuestLogLeaderBoard",[](lua_State* S)->int {
        auto* C=GetContext(S); const int32 Wanted=luaL_checkinteger(S,1); const auto* Q=SelectedQuest(C,luaL_optinteger(S,2,0)); const auto* T=QuestData(C,Q); if(!Q || !T) { lua_pushnil(S); return 1; }
        int32 Row=0;
        if(!T->AreaDescription.IsEmpty() && ++Row==Wanted)
        {
            lua_pushstring(S,TCHAR_TO_UTF8(*T->AreaDescription));
            lua_pushliteral(S,"event");
            if(Q->State&1) lua_pushnumber(S,1);
            else lua_pushnil(S);
            return 3;
        }
        FString Text,Type; uint32 Current=0,Required=0;
        const auto* P=C->EntityManager?C->EntityManager->GetLocalPlayer():nullptr; const uint16 Field=QuestField(P,Q->QuestId); const uint64 Counters=Field?P->GetField64(Field+2):0;
        for(int32 I=0; I<4; ++I) if(T->CreatureId[I] && ++Row==Wanted)
        {
            Current=(Counters>>(I*16))&0xffff; Required=T->CreatureCount[I]; Type=(T->CreatureId[I]&0x80000000)?TEXT("object"):TEXT("monster"); Text=T->ObjectiveText[I];
            if(Text.IsEmpty())
            {
                if(const auto* Name=WowMapUi::QuestObjectiveName(C,T->CreatureId[I])) Text=*Name;
            }
        }
        for(int32 I=0; I<6; ++I) if(T->ItemId[I] && ++Row==Wanted)
        {
            Current=CountItem(C,T->ItemId[I]); Required=T->ItemCount[I]; Type=TEXT("item"); C->ConnectionManager->RequestItemTemplate(T->ItemId[I]); const auto* Item=C->ConnectionManager->PacketHandler.ItemTemplates.Find(T->ItemId[I]); Text=Item?Item->Name:TEXT("Retrieving item information...");
        }
        if(!Required) { lua_pushnil(S); return 1; }
        if (Text.IsEmpty()) Text=TEXT("…");
        else Text+=FString::Printf(TEXT(": %u/%u"),Current,Required);
        lua_pushstring(S,TCHAR_TO_UTF8(*Text)); lua_pushstring(S,TCHAR_TO_UTF8(*Type)); lua_pushboolean(S,Current>=Required); return 3;
    });
    RegisterPanel(L, "GetQuestLogTimeLeft", [](lua_State* S) -> int {
        auto* Context = GetContext(S);
        const auto* Quest = SelectedQuest(Context, luaL_optinteger(S, 1, 0));
        const auto Remaining = QuestTimeLeft(Context, Quest, FDateTime::UtcNow().ToUnixTimestamp());
        if (Remaining.IsSet()) lua_pushnumber(S, double(Remaining.GetValue()));
        else lua_pushnil(S);
        return 1;
    });
    RegisterPanel(L, "GetQuestTimers", [](lua_State* S) -> int {
        auto* Context = GetContext(S);
        if (!Context || !Context->ConnectionManager) return 0;
        const auto Timers = QuestTimers(Context);
        if (!lua_checkstack(S, Timers.Num())) return 0;
        for (const auto& Timer : Timers) lua_pushnumber(S, double(Timer.Remaining));
        return Timers.Num();
    });
    RegisterPanel(L,"GetQuestIndexForTimer",[](lua_State* S)->int {
        const int32 Index = luaL_checkinteger(S, 1);
        const auto Timers = QuestTimers(GetContext(S));
        if (Index > 0 && Timers.IsValidIndex(Index - 1)) lua_pushinteger(S, Timers[Index - 1].LogIndex);
        else lua_pushnil(S);
        return 1;
    });
    RegisterPanel(L, "GetNumSkillLines", [](lua_State* State) -> int {
        lua_pushinteger(State, SkillRows(GetContext(State)).Num());
        return 1;
    });
    RegisterPanel(L, "GetSkillLineInfo", [](lua_State* State) -> int {
        const int32 Index = luaL_checkinteger(State, 1);
        const auto Rows = SkillRows(GetContext(State));
        const FSkillRow* Row = Index > 0 && Rows.IsValidIndex(Index - 1) ? &Rows[Index - 1] : nullptr;
        if (Row) lua_pushstring(State, TCHAR_TO_UTF8(*(Row->Category ? Row->Category->Name : Row->Skill->Name)));
        else lua_pushnil(State);
        if (Row && Row->Category) lua_pushinteger(State, 1); else lua_pushnil(State);
        if (Row && Row->bExpanded) lua_pushinteger(State, 1); else lua_pushnil(State);
        lua_pushinteger(State, Row ? Row->Rank : 0);
        lua_pushinteger(State, 0);
        lua_pushinteger(State, Row ? Row->Modifier : 0);
        lua_pushinteger(State, Row ? Row->Maximum : 0);
        if (Row && Row->bAbandonable) lua_pushinteger(State, 1); else lua_pushnil(State);
        lua_pushnil(State);
        lua_pushnil(State);
        lua_pushinteger(State, Row ? Row->MinLevel : 0);
        lua_pushinteger(State, Row ? Row->CostIndex : 0);
        if (Row && Row->Category) return 12;
        if (Row && Row->Skill) lua_pushstring(State, TCHAR_TO_UTF8(*Row->Skill->Description)); else lua_pushnil(State);
        return 13;
    });
    RegisterPanel(L, "GetSkillLineDescription", [](lua_State* State) -> int {
        const int32 Index = luaL_checkinteger(State, 1);
        const auto Rows = SkillRows(GetContext(State));
        if (Index > 0 && Rows.IsValidIndex(Index - 1) && Rows[Index - 1].Skill)
            lua_pushstring(State, TCHAR_TO_UTF8(*Rows[Index - 1].Skill->Description));
        else lua_pushliteral(State, "");
        return 1;
    });
    RegisterPanel(L, "CollapseSkillHeader", [](lua_State* State) -> int { return SetSkillHeader(State, true); });
    RegisterPanel(L, "ExpandSkillHeader", [](lua_State* State) -> int { return SetSkillHeader(State, false); });
    RegisterPanel(L, "SetSelectedSkill", [](lua_State* State) -> int {
        const int32 Index = luaL_checkinteger(State, 1);
        auto* Context = GetContext(State);
        if (!Context) return 0;
        const auto Rows = SkillRows(Context);
        const auto* Skill = Index > 0 && Rows.IsValidIndex(Index - 1) ? Rows[Index - 1].Skill : nullptr;
        SkillPanel(*Context).SelectedId = Skill ? Skill->Id : 0;
        return 0;
    });
    RegisterPanel(L, "GetSelectedSkill", [](lua_State* State) -> int {
        const auto* Context = GetContext(State);
        const uint32 Id = Context && Context->SkillPanel ? Context->SkillPanel->SelectedId : 0;
        const auto Rows = SkillRows(Context);
        const int32 Index = Rows.IndexOfByPredicate([&](const auto& Row) { return Row.Skill && Row.Skill->Id == Id; });
        lua_pushinteger(State, Index + 1);
        return 1;
    });
    RegisterPanel(L, "CancelSkillUps", [](lua_State* State) -> int {
        // This panel reads committed ranks only. Even with zero pending points,
        // build 12340 refreshes listeners on both the Close click and OnHide.
        const auto* Context = GetContext(State);
        if (Context && Context->EventSystem) Context->EventSystem->FireEvent(TEXT("SKILL_LINES_CHANGED"));
        return 0;
    });
    RegisterPanel(L, "GetAdjustedSkillPoints", [](lua_State* State) -> int {
        const auto* Player = SkillPlayer(GetContext(State));
        lua_pushinteger(State, Player ? Player->GetField(PlayerField::CHARACTER_POINTS2) : 0);
        return 1;
    });
    RegisterPanel(L, "AbandonSkill", [](lua_State* State) -> int {
        const int32 Index = luaL_checkinteger(State, 1);
        auto* Context = GetContext(State);
        if (!Context || !Context->ConnectionManager || Context->ConnectionManager->GetState() != EWowSessionState::WorldInGame) return 0;
        const auto Rows = SkillRows(Context);
        if (Index <= 0 || !Rows.IsValidIndex(Index - 1) || !Rows[Index - 1].bAbandonable) return 0;
        const uint32 Id = Rows[Index - 1].Skill->Id;
        TArray<uint8> Packet;
        Packet.Append(reinterpret_cast<const uint8*>(&Id), sizeof(Id));
        Context->ConnectionManager->SendRawPacket(0x0202, Packet);
        return 0;
    });
    RegisterPanel(L,"SetGuildRosterSelection",[](lua_State* S)->int { return Selection(S,TEXT("guild"),true); });
    RegisterPanel(L,"GetGuildRosterSelection",[](lua_State* S)->int { return Selection(S,TEXT("guild"),false); });
    RegisterPanel(L,"GetAccountExpansionLevel",[](lua_State* S)->int { lua_pushinteger(S,2); return 1; });
    RegisterPanel(L,"HasKey",[](lua_State* S)->int { auto* C=GetContext(S); const auto* P=C && C->EntityManager?C->EntityManager->GetLocalPlayer():nullptr; bool Found=false; if(P) for(uint8 I=0; I<PlayerField::KEYRING_SLOT_COUNT; ++I) Found|=P->GetKeyringItemGuid(I)!=0; lua_pushboolean(S,Found); return 1; });
    RegisterPanel(L,"SetAbandonQuest",[](lua_State* S)->int {
        auto* C = GetContext(S);
        const auto* Quest = SelectedQuest(C);
        if (C) C->AbandonQuestId = Quest ? Quest->QuestId : 0;
        return 0;
    });
    RegisterPanel(L,"AbandonQuest",[](lua_State* S)->int {
        auto* C = GetContext(S);
        if (C)
        {
            const uint32 Id = C->AbandonQuestId;
            C->AbandonQuestId = 0;
            if (QuestById(C, Id)) C->ConnectionManager->SendQuestAbandon(Id);
        }
        return 0;
    });
    RegisterPanel(L,"SetActionBarToggles",[](lua_State* S)->int { for(int32 I=1;I<=4;++I) SetUiPreference(S,FString::Printf(TEXT("actionbar%d"),I),!lua_isnil(S,I) && lua_toboolean(S,I) && (!lua_isnumber(S,I) || lua_tonumber(S,I)!=0)); return 0; });
    RegisterPanel(L,"GetActionBarToggles",[](lua_State* S)->int { for(int32 I=1;I<=4;++I) { if(GetUiPreference(S,FString::Printf(TEXT("actionbar%d"),I))) lua_pushinteger(S,1); else lua_pushnil(S); } return 4; });
    RegisterPanel(L, "ForceQuit", &ForceQuitFromLua);
    RegisterPanel(L, "Quit", [](lua_State* S) -> int
    {
        const auto* Context = GetContext(S);
        if (Context && Context->ConnectionManager && Context->ConnectionManager->GetState() == EWowSessionState::WorldInGame)
        {
            if (Context->ConnectionManager->RequestLogout(EWowLogoutMode::ExitGame))
                FWowSavedVariables::SaveAll(S);
        }
        else
            ForceQuitFromLua(S);
        return 0;
    });
    RegisterPanel(L,"Screenshot",[](lua_State* S)->int { FScreenshotRequest::RequestScreenshot(false); return 0; });
    RegisterPanel(L,"IsPlayerResolutionAvailable",[](lua_State* S)->int { const auto* Settings=UGameUserSettings::GetGameUserSettings(); lua_pushboolean(S,Settings && Settings->GetScreenResolution().X>=640); return 1; });
}
void WowLuaApi::UpdateSkillPanel(lua_State* L)
{
    auto* Context = GetContext(L);
    const auto* Player = SkillPlayer(Context);
    if (!Player || !Context->EventSystem) return;
    auto& Panel = SkillPanel(*Context);
    TArray<uint32, TInlineAllocator<385>> Fields;
    Fields.Reserve(385);
    for (uint16 Offset = 0; Offset < 128 * 3; ++Offset)
        Fields.Add(Player->GetField(PlayerField::SKILL_INFO + Offset));
    Fields.Add(Player->GetLevel());
    if (Panel.PlayerGuid == Player->Guid && Panel.Fields == Fields) return;
    if (Panel.PlayerGuid != Player->Guid) Panel.SelectedId = 0;
    Panel.PlayerGuid = Player->Guid;
    Panel.Fields = MoveTemp(Fields);
    Panel.Collapsed.Reset();
    Context->EventSystem->FireEvent(TEXT("SKILL_LINES_CHANGED"));
}
#else
void WowLuaApi::UpdateSkillPanel(lua_State*) {}
uint32 WowLuaApi::QuestJournalId(FWowLuaContext*, int32) { return 0; }
int32 WowLuaApi::QuestJournalIndex(FWowLuaContext*, uint32) { return 0; }
int WowLuaApi::SetQuestItemTooltip(lua_State*, int64, bool) { return 0; }
bool WowLuaApi::ShowQuestHyperlinkTooltip(lua_State*, int64, uint32) { return false; }
int WowLuaApi::SetQuestRewardSpellTooltip(lua_State*, int64, bool) { return 0; }
bool WowLuaApi::HandleQuestDialogModifiedClick(lua_State*, const char*, int32, uint32) { return false; }
void WowLuaApi::RegisterPanelApi(lua_State*) {}
int32 WowLuaApi::GetUiPreference(lua_State*,const FString&,int32 Default) { return Default; }
void WowLuaApi::SetUiPreference(lua_State*,const FString&,int32) {}
#endif
