#include "WowConnectionManager.h"
#include "Formats/Dbc/DbcStore.h"
#include "HAL/PlatformTime.h"

namespace
{
constexpr uint8 GuildBankAutoDepositSlot = 255;
constexpr uint32 GuildBankPutItemRight = 0x02;

bool Text(FPacketReader& R,FString& Out,int32 Max)
{
    const int32 Start=R.Pos; Out=R.ReadCString();
    return R.Pos>Start && R.Data[R.Pos-1]==0 && R.Pos-Start<=Max+1;
}

TArray<uint8> GuildBankTabAddress(uint64 Guid, uint8 Tab)
{
    TArray<uint8> Data;
    Data.Append(reinterpret_cast<const uint8*>(&Guid), sizeof(Guid));
    Data.Add(Tab);
    return Data;
}

bool AppendGuildBankString(TArray<uint8>& Data, const FString& Value, int32 MaxBytes)
{
    const FTCHARToUTF8 Utf8(*Value, Value.Len());
    const TArrayView<const uint8> Bytes(reinterpret_cast<const uint8*>(Utf8.Get()), Utf8.Length());
    if (Bytes.Num() > MaxBytes || Bytes.Contains(0)) return false;
    Data.Append(Bytes.GetData(), Bytes.Num());
    Data.Add(0);
    return true;
}

TArray<uint8> GuildBankRequest(uint64 Guid, TOptional<uint8> Tab = {})
{
    TArray<uint8> Data;
    Data.Append(reinterpret_cast<const uint8*>(&Guid), sizeof(Guid));
    if (Tab.IsSet()) Data.Add(Tab.GetValue());
    Data.Add(1); // Full update.
    return Data;
}

TArray<uint8> GuildBankMoneyTransferRequest(uint64 Guid, uint32 Amount)
{
    TArray<uint8> Data;
    Data.Append(reinterpret_cast<const uint8*>(&Guid), sizeof(Guid));
    Data.Append(reinterpret_cast<const uint8*>(&Amount), sizeof(Amount));
    return Data;
}

TArray<uint8> GuildBankAutoStore(uint64 Guid, uint8 Tab, uint8 Slot, const FWowGuildBankItem& Item)
{
    TArray<uint8> Data;
    const auto Write = [&Data](auto Value) { Data.Append(reinterpret_cast<const uint8*>(&Value), sizeof(Value)); };
    Write(Guid);
    Data.Append({0, Tab, Slot}); // Bank-to-inventory, followed by the source address.
    Write(Item.ItemId);
    Data.Add(1); // Auto-store.
    Write(Item.Count);
    Data.Add(1); // To character.
    Write(uint32(0)); // Entire stack.
    return Data;
}

struct FGuildBankBagSlot
{
    uint8 Container;
    uint8 Slot;
    uint64 ItemGuid;
    const FWowItemTemplate* BagTemplate = nullptr;
};

TOptional<FGuildBankBagSlot> ResolveGuildBankBagSlot(const FWowPacketHandler& Handler, uint8 Bag, uint8 BagSlot)
{
    const auto& Entities = Handler.EntityManager;
    const auto* Player = Entities.GetLocalPlayer();
    if (!Player || Bag > 4 || BagSlot == 0) return {};
    if (Bag == 0)
    {
        if (BagSlot > 16) return {};
        return FGuildBankBagSlot{255, uint8(22 + BagSlot), Player->GetBackpackItemGuid(BagSlot - 1)};
    }

    const auto* Container = Entities.FindContainer(Player->GetBagGuid(Bag));
    if (!Container || BagSlot > 36 || BagSlot > Container->GetNumSlots()) return {};
    return FGuildBankBagSlot{uint8(18 + Bag), uint8(BagSlot - 1), Container->GetItemGuidAtSlot(BagSlot - 1),
        Handler.ItemTemplates.Find(Container->Entry)};
}

TArray<uint8> GuildBankMoveWithBag(uint64 Guid, uint8 Tab, uint8 Slot, uint32 BankItemId,
    const FGuildBankBagSlot& BagSlot, bool bDeposit, uint32 Count)
{
    TArray<uint8> Data;
    const auto Write = [&Data](auto Value) { Data.Append(reinterpret_cast<const uint8*>(&Value), sizeof(Value)); };
    Write(Guid);
    Data.Append({0, Tab, Slot}); // Inventory transfer, followed by the bank address.
    Write(BankItemId);
    Data.Append({0, BagSlot.Container, BagSlot.Slot, uint8(bDeposit ? 0 : 1)});
    Write(Count);
    return Data;
}

TArray<uint8> GuildBankMoveBetweenSlots(uint64 Guid, uint8 FromTab, uint8 FromSlot, uint32 FromItem,
    uint8 ToTab, uint8 ToSlot, uint32 ToItem, uint32 Count)
{
    TArray<uint8> Data;
    const auto Write = [&Data](auto Value) { Data.Append(reinterpret_cast<const uint8*>(&Value), sizeof(Value)); };
    Write(Guid);
    Data.Append({1, ToTab, ToSlot}); // The destination is first in the vault-only form.
    Write(ToItem);
    Data.Append({FromTab, FromSlot});
    Write(FromItem);
    Data.Add(0); // No auto-store.
    Write(Count);
    return Data;
}

bool GuildBankStackFits(const FWowItemTemplate* Item, uint32 ItemId, uint32 Count, uint32 ExistingId, uint32 ExistingCount)
{
    const uint32 Limit = Item ? FMath::Min(Item->MaxStack, uint32(MAX_int32)) : uint32(MAX_int32);
    return Count <= Limit && (!ExistingId || (ExistingId == ItemId && Item && ExistingCount <= Limit - Count));
}

uint64 CountGuildBankTabItem(const TMap<uint8, FWowGuildBankItem>& Items, uint32 ItemId)
{
    uint64 Count = 0;
    for (const auto& Entry : Items)
        if (Entry.Value.ItemId == ItemId) Count += Entry.Value.Count;
    return Count;
}

bool GuildBankTabHasSpace(const TMap<uint8, FWowGuildBankItem>& Items, const FWowItemEntity& Source,
    const FWowItemTemplate& Template)
{
    const uint32 Count = Source.GetStackCount();
    const uint32 Limit = FMath::Max(Template.MaxStack, Count);
    uint64 Space = uint64(FWowPacketHandler::GuildBankMaxSlots - Items.Num()) * Limit;
    for (const auto& Entry : Items)
        if (Entry.Value.ItemId == Source.Entry && Entry.Value.Count < Limit) Space += Limit - Entry.Value.Count;
    return Space >= Count;
}

constexpr uint32 ContainerItemClass = 1;
constexpr uint32 QuiverItemClass = 11;
constexpr uint32 KeysBagFamily = 0x100;
constexpr uint32 CurrencyBagFamily = 0x2000;

bool GuildBankItemMayFitBag(const FWowItemTemplate& Item, const FWowItemTemplate* Bag)
{
    // Indexed by 3.3.5a container subclass: general, soul, herb, enchanting,
    // engineering, gem, mining, leatherworking, inscription.
    constexpr uint32 ContainerFamilies[] = {0, 0x04, 0x20, 0x40, 0x80, 0x200, 0x400, 0x08, 0x10};
    if (Bag && Bag->Class == ContainerItemClass && Bag->Subclass < UE_ARRAY_COUNT(ContainerFamilies))
    {
        return Bag->Subclass == 0 ||
            (Item.Class != ContainerItemClass && (Item.BagFamily & ContainerFamilies[Bag->Subclass]) != 0);
    }
    if (Bag && Bag->Class == QuiverItemClass && (Bag->Subclass == 2 || Bag->Subclass == 3))
    {
        const uint32 AmmoFamily = Bag->Subclass == 2 ? 0x01 : 0x02;
        return Item.Class != QuiverItemClass && (Item.BagFamily & AmmoFamily) != 0;
    }
    // Count potential space in bags whose templates are missing or unfamiliar.
    return true;
}

bool GuildBankItemExceedsBagSpace(const FWowPacketHandler& Handler, const FWowGuildBankItem& Stack)
{
    const auto& Entities = Handler.EntityManager;
    const auto* Player = Entities.GetLocalPlayer();
    const auto* Template = Handler.ItemTemplates.Find(Stack.ItemId);
    if (!Player || !Template) return false;

    // Item-template parsing maps unlimited stacks and ordinary size-one stacks
    // to 1. Overestimate the capacity of an eligible slot in that case.
    const uint32 StackLimit = Template->MaxStack > 1 ? Template->MaxStack : uint32(MAX_int32);
    uint64 Capacity = 0;
    const auto AddSlot = [&](uint64 Guid, bool bAllowEmpty)
    {
        if (!Guid)
        {
            if (bAllowEmpty) Capacity += StackLimit;
            return;
        }

        const auto* Existing = Entities.FindItem(Guid);
        if (!Existing || !Existing->Entry || Existing->GetStackCount() <= 0)
        {
            Capacity += StackLimit;
            return;
        }
        // The realm merges by entry. Counting all such headroom also allows
        // for item state the client cannot determine, including generated loot.
        if (Existing->Entry == Stack.ItemId && uint32(Existing->GetStackCount()) < StackLimit)
            Capacity += StackLimit - uint32(Existing->GetStackCount());
    };

    for (uint8 Slot = 0; Slot < 16; ++Slot) AddSlot(Player->GetBackpackItemGuid(Slot), true);
    for (uint8 BagIndex = 1; BagIndex <= 4; ++BagIndex)
    {
        const uint64 Guid = Player->GetBagGuid(BagIndex);
        if (!Guid) continue;
        const auto* Bag = Entities.FindContainer(Guid);
        if (!Bag || Bag->GetNumSlots() < 1 || Bag->GetNumSlots() > 36) return false;
        if (!GuildBankItemMayFitBag(*Template, Handler.ItemTemplates.Find(Bag->Entry))) continue;
        for (int32 Slot = 0; Slot < Bag->GetNumSlots(); ++Slot)
            AddSlot(Bag->GetItemGuidAtSlot(Slot), true);
    }

    // Auto-store can merge existing keyring and currency stacks even when it
    // would not choose an empty slot there. Only keys and currency use vacant slots.
    constexpr int32 KeyringStart = 86;
    constexpr int32 CurrencyStart = 118;
    constexpr int32 CurrencyEnd = 150;
    for (int32 Slot = KeyringStart; Slot < CurrencyEnd; ++Slot)
    {
        const uint32 Family = Slot < CurrencyStart ? KeysBagFamily : CurrencyBagFamily;
        AddSlot(Player->GetField64(PlayerField::INV_SLOT_HEAD + Slot * 2), (Template->BagFamily & Family) != 0);
    }
    return Capacity < Stack.Count;
}

bool ParseGuildBankMoney(const FString& Value, uint64& Money)
{
    // AzerothCore broadcasts the entire balance as 16 hexadecimal digits, most significant first.
    if (Value.Len() != 16) return false;
    Money = 0;
    for (TCHAR Digit : Value)
    {
        if (!FChar::IsHexDigit(Digit)) return false;
        const TCHAR Upper = FChar::ToUpper(Digit);
        Money = (Money << 4) + (Upper >= 'A' ? Upper - 'A' + 10 : Upper - '0');
    }
    return true;
}

int32 GuildEventIndex(const FString& Value)
{
    return Value.Len() == 1 && Value[0] >= '0' && Value[0] <= '9' ? Value[0] - '0' : INDEX_NONE;
}
}
void FWowPacketHandler::ResetGuildState()
{
    GuildRoster.Reset(); GuildRankAccess.Reset(); Guilds.Reset(); GuildQueries.Reset(); GuildEvents.Reset(); GuildLogs.Reset();
    GuildName.Empty(); GuildMotd.Empty(); GuildInfoText.Empty(); GuildInviter.Empty(); GuildInvitation.Empty();
    GuildInfoReplies.Reset();
    GuildCanRepair=GuildRepairRequested=false; GuildRepairId=0; GuildWithdrawMoney=0;
    PendingGuildBankDeposit.Reset();
    PendingGuildBankMoneyWithdrawal.Reset();
    CloseGuildBank();
    GuildPermissionGuildId = GuildPermissionRepliesPending = 0;
    GuildBankPlayerRank = GuildBankPermissionRank = 0;
    GuildBankTabs = 0;
    GuildBankMemberAccess = {};
    ++GuildRevision; ++GuildLogRevision; ++GuildInviteRevision; ++GuildResultRevision;
    const uint32 Revision=Tabard.Revision+1,Result=Tabard.ResultRevision+1; Tabard=FTabardState(); Tabard.Revision=Revision; Tabard.ResultRevision=Result;
}
void FWowPacketHandler::HandleGuildQuery(FPacketReader& R)
{
    if(!R.CanRead(4)) return;
    FGuildMetadata G; G.Id=R.ReadU32(); if(!G.Id || !Text(R,G.Name,127) || G.Name.IsEmpty()) return;
    for(int32 I=0;I<10;++I) {FString Name; if(!Text(R,Name,127)) return; G.Ranks.Add(Name);}
    if(R.Remaining()!=24) return;
    for(uint32& Value:G.Emblem) Value=R.ReadU32();
    const uint32 Count=R.ReadU32(); if(Count<1 || Count>10) return; G.Ranks.SetNum(Count);
    const uint32 Id=G.Id; Guilds.Add(Id,MoveTemp(G)); GuildQueries.Remove(Id); ++GuildRevision;
    const auto* P=EntityManager.GetLocalPlayer(); if(P && P->GetField(PlayerField::GUILD_ID)==Id) GuildName=Guilds[Id].Name;
}
void FWowPacketHandler::RequestGuildInfo()
{
    // 12340 sends the same empty query when the character has no guild.
    if (EntityManager.GetLocalPlayer()) OnSendPacket.ExecuteIfBound(WowOpcode::CMSG_GUILD_INFO, {});
}

void FWowPacketHandler::HandleGuildInfo(FPacketReader& R)
{
    // 12340 reads the guild name into a 96-byte buffer, followed by three uint32 words.
    constexpr int32 MaxNameBytes = 95;
    constexpr int32 FixedBytes = 3 * sizeof(uint32);
    if (R.Remaining() < FixedBytes + 2 || R.Remaining() > FixedBytes + MaxNameBytes + 1) return;
    const int32 NameStart = R.Pos;
    FGuildInfoReply Reply;
    if (!Text(R, Reply.Name, MaxNameBytes) || Reply.Name.IsEmpty() || R.Remaining() != FixedBytes) return;

    const FTCHARToUTF8 Name(*Reply.Name);
    const int32 WireNameBytes = R.Pos - NameStart - 1;
    if (Name.Length() != WireNameBytes || FMemory::Memcmp(Name.Get(), R.Data + NameStart, WireNameBytes) != 0) return;
    for (const TCHAR Ch : Reply.Name)
        if (Ch < 32 || Ch == 127 || Ch == '|') return;

    const uint32 Date = R.ReadU32();
    const int32 Year = (Date >> 24) & 31;
    const int32 Month = 1 + ((Date >> 20) & 15);
    const int32 Day = 1 + ((Date >> 14) & 63);
    const int32 Weekday = (Date >> 11) & 7;
    const int32 Hour = (Date >> 6) & 31;
    const int32 Minute = Date & 63;
    if (Year == 31 || Weekday == 7 || !FDateTime::Validate(2000 + Year, Month, Day, Hour, Minute, 0, 0)) return;

    const uint32 Members = R.ReadU32();
    const uint32 Accounts = R.ReadU32();
    if (Members > MAX_int32 || Accounts > Members) return;
    Reply.Created = FDateTime(2000 + Year, Month, Day, Hour, Minute);
    Reply.Members = int32(Members);
    Reply.Accounts = int32(Accounts);
    GuildInfoReplies.Add(MoveTemp(Reply));
}

void FWowPacketHandler::HandleGuildRoster(FPacketReader& R)
{
    if(!R.CanRead(4)) return;
    const uint32 Count=R.ReadU32(); if(Count>5000) return;
    FString Motd,Info; if(!Text(R,Motd,2047) || !Text(R,Info,8191) || !R.CanRead(4)) return;
    const uint32 RankCount=R.ReadU32(); if(RankCount<1 || RankCount>10 || !R.CanRead(RankCount*56)) return;
    TArray<FWowGuildRankAccess> Ranks;
    for(uint32 I=0;I<RankCount;++I)
    {
        FWowGuildRankAccess Rank; Rank.Rights=R.ReadU32(); Rank.GoldPerDay=R.ReadU32();
        for(int32 T=0;T<6;++T) {Rank.TabRights[T]=R.ReadU32(); Rank.TabSlots[T]=R.ReadU32();} Ranks.Add(Rank);
    }
    TArray<FWowGuildMember> Rows; TSet<uint64> Seen;
    for(uint32 I=0;I<Count;++I)
    {
        if(!R.CanRead(9)) return;
        FWowGuildMember M; M.Guid=R.ReadU64(); M.Status=R.ReadU8();
        if(!M.Guid || Seen.Contains(M.Guid) || (M.Status&~7) || !Text(R,M.Name,48) || M.Name.IsEmpty() || !R.CanRead(11)) return;
        Seen.Add(M.Guid); const uint32 Rank=R.ReadU32(); if(Rank>=RankCount) return;
        M.RankId=uint8(Rank); M.Level=R.ReadU8(); M.Class=R.ReadU8(); M.Gender=R.ReadU8(); M.ZoneId=R.ReadU32();
        if(!M.Status) {if(!R.CanRead(4)) return; M.DaysOffline=R.ReadFloat(); if(!FMath::IsFinite(M.DaysOffline) || M.DaysOffline<0) return;}
        if(!Text(R,M.PublicNote,1023) || !Text(R,M.OfficerNote,1023)) return;
        Rows.Add(MoveTemp(M));
    }
    if(R.Remaining()) return;
    GuildRoster=MoveTemp(Rows); GuildRankAccess=MoveTemp(Ranks); GuildMotd=MoveTemp(Motd); GuildInfoText=MoveTemp(Info);
    GuildCanRepair=false;
    for(const auto& M:GuildRoster)
    {
        PlayerNameCache.Add(M.Guid,M.Name);
        if(M.Guid==EntityManager.LocalPlayerGuid) GuildCanRepair=M.RankId==0 || (GuildRankAccess[M.RankId].Rights&0x40000)!=0;
    }
    ++GuildRevision; OnGuildRosterUpdated.Broadcast(); if(Merchant.Open) OnVendorUpdated.Broadcast();
}
void FWowPacketHandler::HandleGuildEvent(FPacketReader& R)
{
    if(!R.CanRead(2)) return;
    FGuildEvent E; E.Type=R.ReadU8(); const uint8 Count=R.ReadU8(); if(E.Type>19 || Count>3) return;
    for(int32 I=0;I<Count;++I) {FString Value; if(!Text(R,Value,2047)) return; E.Text.Add(Value);}
    if(E.Type==3 || E.Type==4 || E.Type==12 || E.Type==13) {if(!R.CanRead(8)) return; E.Guid=R.ReadU64();}
    if(R.Remaining()) return;
    if(E.Type==2 && E.Text.Num()==1) GuildMotd=E.Text[0];
    if(E.Type==9 || E.Type==10 || E.Type==11) GuildQueries.Reset();
    CheckGuildBankMembership();
    if (E.Type == 8)
    {
        CloseGuildBank();
        PendingGuildBankMoneyWithdrawal.Reset();
        GuildBankMemberAccess = {};
        GuildPermissionGuildId = GuildPermissionRepliesPending = 0;
        GuildBankTabs = 0;
    }
    if (GuildBankGuid)
    {
        const FString LocalName = PlayerNameCache.FindRef(EntityManager.LocalPlayerGuid);
        const bool bOurRankChanged = (E.Type == 0 || E.Type == 1) && E.Text.Num() == 3
            && !LocalName.IsEmpty() && E.Text[1].Equals(LocalName, ESearchCase::IgnoreCase);
        const bool bOurRankEdited = E.Type == 10 && E.Text.Num() == 3
            && GuildEventIndex(E.Text[0]) == int32(GuildBankPlayerRank);
        const bool bOurRankDeleted = E.Type == 11 && E.Text.Num() == 1
            && GuildEventIndex(E.Text[0]) > 0 && GuildEventIndex(E.Text[0]) <= int32(GuildBankPlayerRank);
        const bool bOurLeaderChanged = E.Type == 7 && E.Text.Num() == 2 && !LocalName.IsEmpty()
            && (E.Text[0].Equals(LocalName, ESearchCase::IgnoreCase)
                || E.Text[1].Equals(LocalName, ESearchCase::IgnoreCase));
        if (bOurRankChanged || bOurRankEdited || bOurRankDeleted || bOurLeaderChanged
            || ((E.Type == 15 || E.Type == 18) && E.Text.IsEmpty()))
            SendGuildBankPermissions();

        if (GuildBankOpen && E.Type == 16 && E.Text.Num() == 3)
        {
            const int32 Index = GuildEventIndex(E.Text[0]);
            if (GuildBankTabNames.IsValidIndex(Index) && !E.Text[1].IsEmpty() && !E.Text[2].IsEmpty()
                && FTCHARToUTF8(*E.Text[1]).Length() <= 127 && FTCHARToUTF8(*E.Text[2]).Length() <= 255)
            {
                GuildBankTabNames[Index] = {E.Text[1], E.Text[2]};
                ++GuildBankRevision;
            }
        }
        if (E.Type == 19 && E.Text.Num() == 1)
        {
            const int32 Index = GuildEventIndex(E.Text[0]);
            if (Index != INDEX_NONE) QueryGuildBankText(uint8(Index));
        }
    }
    uint64 Money = 0;
    if (E.Type == 17 && E.Text.Num() == 1 && ParseGuildBankMoney(E.Text[0], Money))
    {
        if (PendingGuildBankMoneyWithdrawal && GuildBankGuid == PendingGuildBankMoneyWithdrawal->Banker &&
            (PendingGuildBankMoneyWithdrawal->ExpectedAllowance >= 0 ||
             (GuildBankMoney >= Money && GuildBankMoney - Money == PendingGuildBankMoneyWithdrawal->Amount)))
            PendingGuildBankMoneyWithdrawal->bSawBalanceEvent = true;
        if (PendingGuildBankDeposit && GuildBankGuid == PendingGuildBankDeposit->Banker &&
            Money >= GuildBankMoney && Money - GuildBankMoney == PendingGuildBankDeposit->Amount)
            PendingGuildBankDeposit->bSawBankCredit = true;
        if (GuildBankOpen)
        {
            if (GuildBankMoney != Money) ++GuildBankLogRefreshRevision[GuildBankMoneyLog];
            GuildBankMoney = Money;
            ++GuildBankRevision;
        }
    }
    if (E.Type >= 14) return; // Bank events do not change the guild roster.
    E.Sequence=NextGuildEvent++; if(GuildEvents.Num()>=256) GuildEvents.RemoveAt(0); GuildEvents.Add(MoveTemp(E)); ++GuildRevision;
}
void FWowPacketHandler::HandleGuildInvite(FPacketReader& R)
{
    FString Inviter,Guild; if(!Text(R,Inviter,48) || !Text(R,Guild,127) || R.Remaining() || Inviter.IsEmpty() || Guild.IsEmpty()) return;
    GuildInviter=Inviter; GuildInvitation=Guild; ++GuildInviteRevision;
}
void FWowPacketHandler::HandleGuildResult(FPacketReader& R)
{
    if(!R.CanRead(4)) return;
    const uint32 Command=R.ReadU32(); FString Name;
    if(!Text(R,Name,127) || R.Remaining()!=4) return;
    const uint32 Code=R.ReadU32(); if(Command>25 || Code>50) return;
    if (Command == 21 && Code != 0) CloseGuildBank();
    // HandleMemberDepositMoney rejects a full bank with MOVE_ITEM / ERR_GUILD_BANK_FULL.
    if (Command == 22 && Code == 28) PendingGuildBankDeposit.Reset();
    HandlePetitionCommandError(false, Command, Code);
    GuildResultCommand=Command; GuildResultName=Name; GuildResultCode=Code; ++GuildResultRevision;
}
void FWowPacketHandler::HandleGuildLog(FPacketReader& R)
{
    if(!R.CanRead(1)) return;
    const uint8 Count=R.ReadU8(); TArray<FGuildLog> Logs;
    for(int32 I=0;I<Count;++I)
    {
        if(!R.CanRead(9)) return;
        FGuildLog E; E.Type=R.ReadU8(); E.First=R.ReadU64(); if(E.Type<1 || E.Type>6 || !E.First) return;
        if(E.Type!=2 && E.Type!=6) {if(!R.CanRead(8)) return; E.Second=R.ReadU64();}
        if(E.Type==3 || E.Type==4) {if(!R.CanRead(1)) return; E.Rank=R.ReadU8(); if(E.Rank>=10) return;}
        if(!R.CanRead(4)) return; E.Seconds=R.ReadU32(); Logs.Add(E);
    }
    if(R.Remaining()) return; GuildLogs=MoveTemp(Logs); ++GuildLogRevision;
}
bool UWowConnectionManager::ActivateGuildBank(uint64 ObjectGuid)
{
    return WorldSocket.IsValid() && State == EWowSessionState::WorldInGame
        && PacketHandler.ActivateGuildBank(ObjectGuid);
}

bool UWowConnectionManager::QueryGuildBankTab(uint8 Tab)
{
    return WorldSocket.IsValid() && State == EWowSessionState::WorldInGame
        && PacketHandler.QueryGuildBankTab(Tab);
}

bool UWowConnectionManager::BuyGuildBankTab()
{
    return WorldSocket.IsValid() && State == EWowSessionState::WorldInGame
        && PacketHandler.BuyGuildBankTab();
}

bool UWowConnectionManager::SetGuildBankTabInfo(uint8 Tab, const FString& Name, const FString& Icon)
{
    return WorldSocket.IsValid() && State == EWowSessionState::WorldInGame
        && PacketHandler.SetGuildBankTabInfo(Tab, Name, Icon);
}

bool UWowConnectionManager::QueryGuildBankText(uint8 Tab)
{
    return WorldSocket.IsValid() && State == EWowSessionState::WorldInGame
        && PacketHandler.QueryGuildBankText(Tab);
}

bool UWowConnectionManager::SetGuildBankText(uint8 Tab, const FString& Text)
{
    return WorldSocket.IsValid() && State == EWowSessionState::WorldInGame
        && PacketHandler.SetGuildBankText(Tab, Text);
}

FWowPacketHandler::EGuildBankWithdrawal UWowConnectionManager::MoveGuildBankItem(
    uint8 FromTab, uint8 FromSlot, uint8 ToTab, uint8 ToSlot, uint32 Count)
{
    if (!WorldSocket.IsValid() || State != EWowSessionState::WorldInGame || HasCursorPayload())
        return FWowPacketHandler::EGuildBankWithdrawal::Ignored;
    return PacketHandler.MoveGuildBankItem(FromTab, FromSlot, ToTab, ToSlot, Count, FPlatformTime::Seconds());
}

FWowPacketHandler::EGuildBankWithdrawal UWowConnectionManager::WithdrawGuildBankItem(uint8 Tab, uint8 Slot)
{
    if (!WorldSocket.IsValid() || State != EWowSessionState::WorldInGame || HasCursorPayload())
        return FWowPacketHandler::EGuildBankWithdrawal::Ignored;
    return PacketHandler.WithdrawGuildBankItem(Tab, Slot, FPlatformTime::Seconds());
}

FWowPacketHandler::EGuildBankWithdrawal UWowConnectionManager::WithdrawGuildBankItemToBag(
    uint8 Tab, uint8 Slot, uint8 Bag, uint8 BagSlot, uint32 Count)
{
    using EResult = FWowPacketHandler::EGuildBankWithdrawal;
    if (!WorldSocket.IsValid() || State != EWowSessionState::WorldInGame || HasCursorPayload()) return EResult::Ignored;
    const auto Address = ResolveGuildBankBagSlot(PacketHandler, Bag, BagSlot);
    if (!Address || (Address->ItemGuid && (IsItemInOutgoingMail(Address->ItemGuid) || IsItemInTrade(Address->ItemGuid))))
        return EResult::InvalidDestination;
    return PacketHandler.WithdrawGuildBankItemToBag(Tab, Slot, Bag, BagSlot, Count, FPlatformTime::Seconds());
}

FWowPacketHandler::EGuildBankWithdrawal UWowConnectionManager::DepositGuildBankItemFromBag(
    uint8 Tab, uint8 Slot, uint8 Bag, uint8 BagSlot, uint32 Count)
{
    using EResult = FWowPacketHandler::EGuildBankWithdrawal;
    if (!WorldSocket.IsValid() || State != EWowSessionState::WorldInGame) return EResult::Ignored;
    const auto Address = ResolveGuildBankBagSlot(PacketHandler, Bag, BagSlot);
    if (!Address || !Address->ItemGuid || IsItemInOutgoingMail(Address->ItemGuid) || IsItemInTrade(Address->ItemGuid))
        return EResult::Ignored;
    if (HasCursorPayload() && (!GetCursorItem() || CursorPayload.SourceBag != Address->Container ||
        CursorPayload.SourceSlot != Address->Slot || (CursorPayload.SplitCount && CursorPayload.SplitCount != Count)))
        return EResult::Ignored;
    return PacketHandler.DepositGuildBankItemFromBag(Tab, Slot, Bag, BagSlot, Count, FPlatformTime::Seconds());
}

FWowPacketHandler::EGuildBankWithdrawal UWowConnectionManager::AutoDepositGuildBankItem(uint8 Tab, uint8 Bag, uint8 BagSlot)
{
    using EResult = FWowPacketHandler::EGuildBankWithdrawal;
    if (!WorldSocket.IsValid() || State != EWowSessionState::WorldInGame || HasCursorPayload()) return EResult::Ignored;
    const auto Address = ResolveGuildBankBagSlot(PacketHandler, Bag, BagSlot);
    if (!Address || !Address->ItemGuid || IsItemInOutgoingMail(Address->ItemGuid) || IsItemInTrade(Address->ItemGuid))
        return EResult::Ignored;
    return PacketHandler.AutoDepositGuildBankItem(Tab, Bag, BagSlot, FPlatformTime::Seconds());
}

FWowPacketHandler::EGuildBankDeposit UWowConnectionManager::DepositGuildBankMoney(uint32 Amount)
{
    if (!WorldSocket.IsValid() || State != EWowSessionState::WorldInGame)
        return FWowPacketHandler::EGuildBankDeposit::Ignored;
    return PacketHandler.DepositGuildBankMoney(Amount, FPlatformTime::Seconds());
}

FWowPacketHandler::EGuildBankMoneyWithdrawal UWowConnectionManager::WithdrawGuildBankMoney(uint32 Amount)
{
    if (!WorldSocket.IsValid() || State != EWowSessionState::WorldInGame)
        return FWowPacketHandler::EGuildBankMoneyWithdrawal::Ignored;
    return PacketHandler.WithdrawGuildBankMoney(Amount, FPlatformTime::Seconds());
}

void UWowConnectionManager::CloseGuildBank()
{
    PacketHandler.CloseGuildBank();
}

void FWowPacketHandler::CheckGuildBankMembership()
{
    const auto* Player = EntityManager.GetLocalPlayer();
    const uint32 GuildId = Player ? Player->GetField(PlayerField::GUILD_ID) : 0;
    const uint32 Rank = Player ? Player->GetField(PlayerField::GUILD_RANK) : 0;
    if (GuildId == GuildPermissionGuildId && Rank == GuildBankPlayerRank) return;

    GuildBankPlayerRank = Rank;
    if (GuildId != GuildPermissionGuildId)
    {
        CloseGuildBank();
        PendingGuildBankMoneyWithdrawal.Reset();
        GuildBankTabs = 0;
        GuildPermissionGuildId = GuildId;
        GuildPermissionRepliesPending = 0;
    }
    else if (GuildBankGuid)
        SendGuildBankPermissions();

    GuildBankMemberAccess = {};
    ++GuildBankRevision;
}

void FWowPacketHandler::RequestGuildPermissions()
{
    CheckGuildBankMembership();
    SendGuildBankPermissions();
}

void FWowPacketHandler::PrepareGuildBankRefresh()
{
    if (!GuildBankGuid) return;
    bGuildBankMoneyAllowanceKnown = false;
    GuildBankAwaitingPermissions = true;
    GuildBankAwaitingActivation = false;
    ClearGuildBankLogs();
    for (uint8 Tab = 0; Tab < GuildBankMaxTabs; ++Tab)
    {
        GuildBankTabsToReload[Tab] |= GuildBankTabLoaded[Tab] || GuildBankTabPending[Tab];
        ClearGuildBankText(Tab);
        GuildBankItems[Tab].Reset();
        for (auto& Revision : GuildBankSlotRevision[Tab]) ++Revision;
        GuildBankTabLoaded[Tab] = GuildBankTabPending[Tab] = false;
        GuildBankRemainingWithdraw[Tab] = 0;
        ++GuildBankTabRevision[Tab];
    }
    ++GuildBankRevision;
}

void FWowPacketHandler::SendGuildBankPermissions()
{
    if (!GuildPermissionGuildId || !OnSendPacket.IsBound()) return;

    // AzerothCore unsubscribes this member from slot deltas when answering permissions.
    // Discard cached rows and wait for the permissions reply before subscribing again.
    PrepareGuildBankRefresh();
    ++GuildPermissionRepliesPending;
    OnSendPacket.Execute(WowOpcode::MSG_GUILD_PERMISSIONS, {});
}

bool FWowPacketHandler::ActivateGuildBank(uint64 ObjectGuid)
{
    CheckGuildBankMembership();
    if (!ObjectGuid || !GuildPermissionGuildId || !OnSendPacket.IsBound()) return false;
    if (ObjectGuid == GuildBankGuid && (IsGuildBankRefreshing() || GuildBankOpen)) return true;

    CloseGuildBank();
    GuildBankGuid = ObjectGuid;
    SendGuildBankPermissions();
    return true;
}

bool FWowPacketHandler::CanViewGuildBankTab(uint8 Tab) const
{
    return GuildBankOpen && !IsGuildBankRefreshing() && Tab < GuildBankTabs && GuildBankTabNames.IsValidIndex(Tab)
        && (GuildBankPermissionRank == 0 || (GuildBankMemberAccess.TabRights[Tab] & 1) != 0);
}

bool FWowPacketHandler::QueryGuildBankTab(uint8 Tab)
{
    CheckGuildBankMembership();
    if (!CanViewGuildBankTab(Tab) || GuildBankAwaitingActivation || GuildBankTabPending[Tab] || !OnSendPacket.IsBound()) return false;

    GuildBankTabPending[Tab] = true;
    OnSendPacket.Execute(WowOpcode::CMSG_GUILD_BANK_QUERY_TAB, GuildBankRequest(GuildBankGuid, Tab));
    return true;
}

uint32 FWowPacketHandler::GetGuildBankTabCost() const
{
    constexpr uint32 Costs[GuildBankMaxTabs] = {1000000, 2500000, 5000000, 10000000, 25000000, 50000000};
    return GuildBankOpen && !IsGuildBankRefreshing() && GuildBankTabs < GuildBankMaxTabs
        ? Costs[GuildBankTabs] : 0;
}

bool FWowPacketHandler::CanBuyGuildBankTab() const
{
    const auto* Player = EntityManager.GetLocalPlayer();
    const uint32 Cost = GetGuildBankTabCost();
    return Cost && Player && GuildBankGuid && GuildPermissionGuildId && GuildBankPermissionRank == 0
        && Player->GetField(PlayerField::GUILD_ID) == GuildPermissionGuildId
        && Player->GetField(PlayerField::GUILD_RANK) == 0 && GetActiveMover() == Player->Guid
        && Player->GetCoinage() >= Cost;
}

bool FWowPacketHandler::BuyGuildBankTab()
{
    CheckGuildBankMembership();
    if (!CanBuyGuildBankTab() || !OnSendPacket.IsBound()) return false;

    const auto Request = GuildBankTabAddress(GuildBankGuid, GuildBankTabs);
    OnSendPacket.Execute(WowOpcode::CMSG_GUILD_BANK_BUY_TAB, Request);
    // Read back the purchase through the realm's queue. A concurrent purchase or
    // a wallet change can reject our request without a command result.
    SendGuildBankPermissions();
    return true;
}

bool FWowPacketHandler::CanEditGuildBankTabInfo(uint8 Tab) const
{
    return CanViewGuildBankTab(Tab) && GuildBankPermissionRank == 0;
}

bool FWowPacketHandler::SetGuildBankTabInfo(uint8 Tab, const FString& Name, const FString& Icon)
{
    CheckGuildBankMembership();
    if (!CanEditGuildBankTabInfo(Tab) || Name.IsEmpty() || Icon.IsEmpty() || Name.Contains(TEXT("|"))
        || !OnSendPacket.IsBound()) return false;

    auto Data = GuildBankTabAddress(GuildBankGuid, Tab);
    if (!AppendGuildBankString(Data, Name, 16) || !AppendGuildBankString(Data, Icon, 100)) return false;
    OnSendPacket.Execute(WowOpcode::CMSG_GUILD_BANK_UPDATE_TAB, Data);
    return true;
}

bool FWowPacketHandler::CanEditGuildBankText(uint8 Tab) const
{
    constexpr uint32 UpdateTextRight = 0x04;
    return CanViewGuildBankTab(Tab)
        && (GuildBankPermissionRank == 0 || (GuildBankMemberAccess.TabRights[Tab] & UpdateTextRight) != 0);
}

const FString* FWowPacketHandler::GetGuildBankText(uint8 Tab) const
{
    return CanViewGuildBankTab(Tab) ? GuildBankTabText[Tab].GetPtrOrNull() : nullptr;
}

bool FWowPacketHandler::QueryGuildBankText(uint8 Tab)
{
    CheckGuildBankMembership();
    if (!CanViewGuildBankTab(Tab) || !OnSendPacket.IsBound()) return false;

    GuildBankTextRequested[Tab] = true;
    OnSendPacket.Execute(WowOpcode::MSG_QUERY_GUILD_BANK_TEXT, {Tab});
    return true;
}

bool FWowPacketHandler::SetGuildBankText(uint8 Tab, const FString& Text)
{
    CheckGuildBankMembership();
    if (!CanEditGuildBankText(Tab) || Text.Contains(TEXT("|")) || !OnSendPacket.IsBound()) return false;

    TArray<uint8> Data{Tab};
    if (!AppendGuildBankString(Data, Text, 500)) return false;
    OnSendPacket.Execute(WowOpcode::CMSG_SET_GUILD_BANK_TEXT, Data);
    return true;
}

TOptional<FWowPacketHandler::EGuildBankWithdrawal> FWowPacketHandler::CheckGuildBankItemMove(uint8 Tab)
{
    CheckGuildBankMembership();
    if (!GuildBankOpen || !GuildBankGuid || IsGuildBankRefreshing() || PendingGuildBankWithdrawal || PendingGuildBankSlotMove
        || !OnSendPacket.IsBound() || Tab >= GuildBankMaxTabs) return EGuildBankWithdrawal::Ignored;
    if (!CanViewGuildBankTab(Tab)) return EGuildBankWithdrawal::Denied;
    if (!GuildBankTabLoaded[Tab] || GuildBankTabPending[Tab]) return EGuildBankWithdrawal::Ignored;
    return {};
}

FWowPacketHandler::EGuildBankWithdrawal FWowPacketHandler::MoveGuildBankItem(
    uint8 FromTab, uint8 FromSlot, uint8 ToTab, uint8 ToSlot, uint32 Count, double Now)
{
    using EResult = EGuildBankWithdrawal;
    if (FromSlot >= GuildBankMaxSlots || ToSlot >= GuildBankMaxSlots || (FromTab == ToTab && FromSlot == ToSlot))
        return EResult::Ignored;
    if (const auto Failure = CheckGuildBankItemMove(FromTab)) return *Failure;
    if (const auto Failure = CheckGuildBankItemMove(ToTab)) return *Failure;
    if (GetActiveMover() != EntityManager.LocalPlayerGuid) return EResult::Ignored;

    const auto* Source = GuildBankItems[FromTab].Find(FromSlot);
    const auto* Destination = GuildBankItems[ToTab].Find(ToSlot);
    if (!Source || !Source->Count || Count > Source->Count) return EResult::Ignored;
    const bool bAcrossTabs = FromTab != ToTab;
    const bool bSwap = Destination && Destination->ItemId != Source->ItemId;
    if (GuildBankPermissionRank != 0 && (!(GuildBankMemberAccess.TabRights[ToTab] & GuildBankPutItemRight) ||
        (bAcrossTabs && bSwap && !(GuildBankMemberAccess.TabRights[FromTab] & GuildBankPutItemRight))))
        return EResult::Denied;

    const uint32 SourceRemaining = GuildBankRemainingWithdraw[FromTab];
    const uint32 DestinationRemaining = GuildBankRemainingWithdraw[ToTab];
    if (bAcrossTabs && (!SourceRemaining || (Destination && !DestinationRemaining)))
        return EResult::LimitReached;

    uint32 Moved = Count ? Count : Source->Count;
    if (bSwap && Moved != Source->Count) return EResult::InvalidDestination;
    if (Destination && !bSwap)
    {
        const auto* Item = ItemTemplates.Find(Source->ItemId);
        if (!Item) return EResult::Ignored;
        if (Destination->Count >= Item->MaxStack) return EResult::InvalidDestination;
        Moved = FMath::Min(Moved, Item->MaxStack - Destination->Count);
    }

    const uint32 SourceCount = bSwap ? Destination->Count : Source->Count - Moved;
    const uint32 DestinationCount = Moved + (Destination && !bSwap ? Destination->Count : 0u);
    const uint32 SourceItem = bSwap ? Destination->ItemId : (SourceCount ? Source->ItemId : 0u);
    const auto RemainingAfter = [bAcrossTabs](uint32 Before, bool bWithdraw)
    {
        return bAcrossTabs && bWithdraw && Before != MAX_uint32 ? Before - 1 : Before;
    };
    PendingGuildBankSlotMove.Emplace(FPendingGuildBankSlotMove{
        {FromTab, FromSlot, SourceItem, SourceCount, RemainingAfter(SourceRemaining, true)},
        {ToTab, ToSlot, Source->ItemId, DestinationCount, RemainingAfter(DestinationRemaining, bSwap)}, Now});
    ++GuildBankRevision;
    // The realm treats an explicit count equal to the current source as a full move.
    // Sending that count also bounds the transfer if the stack grows before the realm processes it.
    OnSendPacket.Execute(WowOpcode::CMSG_GUILD_BANK_SWAP_ITEMS, GuildBankMoveBetweenSlots(GuildBankGuid,
        FromTab, FromSlot, Source->ItemId, ToTab, ToSlot, Destination ? Destination->ItemId : 0, Moved));
    return EResult::Sent;
}

FWowPacketHandler::EGuildBankWithdrawal FWowPacketHandler::WithdrawGuildBankItem(uint8 Tab, uint8 Slot, double Now)
{
    if (Slot >= GuildBankMaxSlots) return EGuildBankWithdrawal::Ignored;
    if (const auto Failure = CheckGuildBankItemMove(Tab)) return *Failure;
    const auto* Item = GuildBankItems[Tab].Find(Slot);
    if (!Item || !Item->ItemId || !Item->Count) return EGuildBankWithdrawal::Ignored;
    const uint32 Remaining = GuildBankRemainingWithdraw[Tab];
    if (!Remaining) return EGuildBankWithdrawal::LimitReached;

    PendingGuildBankWithdrawal.Emplace(FPendingGuildBankWithdrawal{
        Tab, Slot, Item->ItemId, Item->Count, Remaining, CountCarriedGuildBankItem(Item->ItemId), Now,
        GuildBankItemExceedsBagSpace(*this, *Item)});
    ++GuildBankRevision;
    OnSendPacket.Execute(WowOpcode::CMSG_GUILD_BANK_SWAP_ITEMS, GuildBankAutoStore(GuildBankGuid, Tab, Slot, *Item));
    return EGuildBankWithdrawal::Sent;
}

FWowPacketHandler::EGuildBankWithdrawal FWowPacketHandler::WithdrawGuildBankItemToBag(
    uint8 Tab, uint8 Slot, uint8 Bag, uint8 BagSlot, uint32 Count, double Now)
{
    return MoveGuildBankItemWithBag(Tab, Slot, Bag, BagSlot, Count, false, Now);
}

const TCHAR* FWowPacketHandler::GuildBankDepositItemError(const FWowItemEntity& Item) const
{
    const auto* Template = ItemTemplates.Find(Item.Entry);
    bool bBound = (Item.GetItemFlags() & 1u) != 0;
    for (int32 Slot = 0; !bBound && Slot < 12; ++Slot)
    {
        const uint32 Id = Item.GetEnchantmentId(Slot);
        const auto* Enchant = Id ? FDbcStore::Get().ItemUi().Enchant(Id) : nullptr;
        bBound = Enchant && (Enchant->Flags & 1u);
    }
    if (bBound)
        return Template && Template->Bonding == 4 ? TEXT("ERR_GUILD_BANK_QUEST_ITEM") : TEXT("ERR_GUILD_BANK_BOUND_ITEM");
    // The stock UI uses the conjured-item message for time and location restrictions too.
    if (Item.GetDuration() || (Template && (Template->RestrictedArea || Template->RestrictedMap || (Template->Flags & 2u) ||
        ((Template->Flags & 0x10000u) && int32(Template->DurationSeconds) > 0))))
        return TEXT("ERR_GUILD_BANK_CONJURED_ITEM");
    if (Item.GetItemFlags() & 8u) return TEXT("ERR_GUILD_BANK_WRAPPED_ITEM");
    return nullptr;
}

FWowPacketHandler::EGuildBankWithdrawal FWowPacketHandler::DepositGuildBankItemFromBag(
    uint8 Tab, uint8 Slot, uint8 Bag, uint8 BagSlot, uint32 Count, double Now)
{
    return MoveGuildBankItemWithBag(Tab, Slot, Bag, BagSlot, Count, true, Now);
}

FWowPacketHandler::EGuildBankWithdrawal FWowPacketHandler::AutoDepositGuildBankItem(uint8 Tab, uint8 Bag, uint8 BagSlot, double Now)
{
    using EResult = EGuildBankWithdrawal;
    if (const auto Failure = CheckGuildBankItemMove(Tab)) return *Failure;
    if (GetActiveMover() != EntityManager.LocalPlayerGuid) return EResult::Ignored;
    if (GuildBankPermissionRank != 0 && !(GuildBankMemberAccess.TabRights[Tab] & GuildBankPutItemRight))
        return EResult::Denied;

    const auto Address = ResolveGuildBankBagSlot(*this, Bag, BagSlot);
    const auto* Item = Address ? EntityManager.FindItem(Address->ItemGuid) : nullptr;
    if (!Item || !Item->Entry || Item->GetStackCount() <= 0 || GuildBankDepositItemError(*Item)) return EResult::Ignored;
    const auto* Template = ItemTemplates.Find(Item->Entry);
    if (!Template) return EResult::Ignored;
    if (!GuildBankTabHasSpace(GuildBankItems[Tab], *Item, *Template)) return EResult::InvalidDestination;

    auto& Move = PendingGuildBankWithdrawal.Emplace();
    Move.Tab = Tab;
    Move.Slot = GuildBankAutoDepositSlot;
    Move.ItemId = Item->Entry;
    Move.Count = Item->GetStackCount();
    Move.SentAt = Now;
    Move.Bag = Bag;
    Move.BagSlot = BagSlot;
    Move.BagItemGuid = Item->Guid;
    Move.bDeposit = true;
    Move.VaultTotalBefore = CountGuildBankTabItem(GuildBankItems[Tab], Item->Entry);
    ++GuildBankRevision;
    OnSendPacket.Execute(WowOpcode::CMSG_GUILD_BANK_SWAP_ITEMS,
        GuildBankMoveWithBag(GuildBankGuid, Tab, GuildBankAutoDepositSlot, 0, *Address, true, 0));
    return EResult::Sent;
}

FWowPacketHandler::EGuildBankWithdrawal FWowPacketHandler::MoveGuildBankItemWithBag(
    uint8 Tab, uint8 Slot, uint8 Bag, uint8 BagSlot, uint32 Count, bool bDeposit, double Now)
{
    using EResult = EGuildBankWithdrawal;
    if (Slot >= GuildBankMaxSlots) return EResult::Ignored;
    if (const auto Failure = CheckGuildBankItemMove(Tab)) return *Failure;
    if (GetActiveMover() != EntityManager.LocalPlayerGuid) return EResult::Ignored;
    if (bDeposit && GuildBankPermissionRank != 0 && !(GuildBankMemberAccess.TabRights[Tab] & GuildBankPutItemRight))
        return EResult::Denied;
    const uint32 Remaining = GuildBankRemainingWithdraw[Tab];
    if (!bDeposit && !Remaining) return EResult::LimitReached;

    const auto Address = ResolveGuildBankBagSlot(*this, Bag, BagSlot);
    if (!Address) return EResult::InvalidDestination;
    const auto* BagItem = EntityManager.FindItem(Address->ItemGuid);
    if (Address->ItemGuid && (!BagItem || !BagItem->Entry || BagItem->GetStackCount() <= 0))
        return EResult::InvalidDestination;
    const auto* VaultItem = GuildBankItems[Tab].Find(Slot);
    const uint32 BagCount = BagItem ? uint32(BagItem->GetStackCount()) : 0;
    const uint32 VaultCount = VaultItem ? VaultItem->Count : 0;
    const uint32 SourceCount = bDeposit ? BagCount : VaultCount;
    if (!SourceCount || Count > SourceCount) return EResult::Ignored;
    if (!Count) Count = SourceCount;
    if (bDeposit && BagItem && GuildBankDepositItemError(*BagItem)) return EResult::Ignored;

    const uint32 BagId = BagItem ? BagItem->Entry : 0;
    const uint32 VaultId = VaultItem ? VaultItem->ItemId : 0;
    const uint32 ItemId = bDeposit ? BagId : VaultId;
    const auto* ItemTemplate = ItemTemplates.Find(ItemId);
    if (bDeposit && !ItemTemplate) return EResult::Ignored;
    if (bDeposit && VaultId && VaultId == BagId)
    {
        const uint32 StackLimit = FMath::Min(ItemTemplate->MaxStack, uint32(MAX_int32));
        if (VaultCount >= StackLimit) return EResult::InvalidDestination;
        Count = FMath::Min(Count, StackLimit - VaultCount);
    }
    if (!GuildBankStackFits(ItemTemplate, ItemId, Count, bDeposit ? VaultId : BagId, bDeposit ? VaultCount : BagCount) ||
        (!bDeposit && ItemTemplate && !GuildBankItemMayFitBag(*ItemTemplate, Address->BagTemplate)))
        return EResult::InvalidDestination;

    auto& Move = PendingGuildBankWithdrawal.Emplace();
    Move.Tab = Tab;
    Move.Slot = Slot;
    Move.ItemId = ItemId;
    Move.Count = Count;
    Move.Remaining = Remaining;
    Move.SentAt = Now;
    Move.Bag = Bag;
    Move.BagSlot = BagSlot;
    Move.ExpectedVaultCount = bDeposit ? VaultCount + Count : VaultCount - Count;
    Move.ExpectedBagCount = bDeposit ? BagCount - Count : BagCount + Count;
    Move.BagItemGuid = Address->ItemGuid;
    Move.bDeposit = bDeposit;
    ++GuildBankRevision;
    // Send the requested quantity even for the full cached stack. The server
    // interprets an equal count as a full move and a smaller count as a split.
    OnSendPacket.Execute(WowOpcode::CMSG_GUILD_BANK_SWAP_ITEMS,
        GuildBankMoveWithBag(GuildBankGuid, Tab, Slot, VaultId, *Address, bDeposit, Count));
    return EResult::Sent;
}

bool FWowPacketHandler::IsGuildBankItemLocked(uint8 Tab, uint8 Slot) const
{
    return (PendingGuildBankWithdrawal && PendingGuildBankWithdrawal->Tab == Tab && PendingGuildBankWithdrawal->Slot == Slot) ||
        (PendingGuildBankSlotMove && (PendingGuildBankSlotMove->Source.IsSlot(Tab, Slot) ||
            PendingGuildBankSlotMove->Destination.IsSlot(Tab, Slot)));
}

bool FWowPacketHandler::IsGuildBankBagSlotLocked(uint8 Bag, uint8 BagSlot) const
{
    return BagSlot && PendingGuildBankWithdrawal && PendingGuildBankWithdrawal->Bag == Bag &&
        PendingGuildBankWithdrawal->BagSlot == BagSlot;
}

uint64 FWowPacketHandler::CountCarriedGuildBankItem(uint32 ItemId) const
{
    uint64 Count = 0;
    for (const auto* Item : EntityManager.GetInventoryItems())
        if (Item->Entry == ItemId && Item->GetStackCount() > 0) Count += Item->GetStackCount();
    return Count;
}

void FWowPacketHandler::ReconcileGuildBankWithdrawal()
{
    if (PendingGuildBankWithdrawal && PendingGuildBankWithdrawal->bVaultConfirmed)
    {
        const auto& Move = *PendingGuildBankWithdrawal;
        if (!Move.BagSlot)
        {
            if (CountCarriedGuildBankItem(Move.ItemId) >= Move.CarriedBefore + Move.Count)
                FinishGuildBankWithdrawal();
            return;
        }

        const auto Address = ResolveGuildBankBagSlot(*this, Move.Bag, Move.BagSlot);
        if (!Address) return;
        const auto* Item = EntityManager.FindItem(Address->ItemGuid);
        const bool bBagConfirmed = Move.ExpectedBagCount == 0 ? !Address->ItemGuid :
            Item && Item->Entry == Move.ItemId && Item->GetStackCount() > 0 && uint32(Item->GetStackCount()) == Move.ExpectedBagCount &&
            (!Move.BagItemGuid || Item->Guid == Move.BagItemGuid);
        if (bBagConfirmed)
            FinishGuildBankWithdrawal();
    }
}

void FWowPacketHandler::FinishGuildBankWithdrawal(EGuildBankWithdrawalFailure Failure)
{
    PendingGuildBankWithdrawal.Reset();
    if (Failure != EGuildBankWithdrawalFailure::None) GuildBankWithdrawalFailure = Failure;
    ++GuildBankRevision;
}

FWowPacketHandler::EGuildBankWithdrawalFailure FWowPacketHandler::PollGuildBankWithdrawalFailure(double Now)
{
    PollGuildBankSlotMove(Now);
    if (PendingGuildBankWithdrawal)
    {
        const uint8 Tab = PendingGuildBankWithdrawal->Tab;
        const double Elapsed = Now - PendingGuildBankWithdrawal->SentAt;
        if (!IsGuildBankRefreshing() && !CanViewGuildBankTab(Tab))
        {
            FinishGuildBankWithdrawal();
        }
        else if (Elapsed >= 10.0)
        {
            // A fresh activation is required before another write can use these slots.
            CloseGuildBank();
            return EGuildBankWithdrawalFailure::Unconfirmed;
        }
        else if (Elapsed >= 2.0 && !PendingGuildBankWithdrawal->bRequestedReadback)
        {
            // A transfer refusal may be silent. Read the affected tab once.
            if (QueryGuildBankTab(Tab) && PendingGuildBankWithdrawal)
                PendingGuildBankWithdrawal->bRequestedReadback = true;
        }
    }
    const auto Failure = GuildBankWithdrawalFailure;
    GuildBankWithdrawalFailure = EGuildBankWithdrawalFailure::None;
    return Failure;
}

void FWowPacketHandler::PollGuildBankSlotMove(double Now)
{
    if (!PendingGuildBankSlotMove) return;
    const auto Move = *PendingGuildBankSlotMove;
    const double Elapsed = Now - Move.SentAt;
    if (Elapsed >= 10.0)
    {
        CloseGuildBank();
        GuildBankWithdrawalFailure = EGuildBankWithdrawalFailure::Unconfirmed;
    }
    else if (!IsGuildBankRefreshing() && (!CanViewGuildBankTab(Move.Source.Tab) || !CanViewGuildBankTab(Move.Destination.Tab)))
    {
        PendingGuildBankSlotMove.Reset();
        GuildBankWithdrawalFailure = EGuildBankWithdrawalFailure::Unconfirmed;
        ++GuildBankRevision;
    }
    else if (Elapsed >= 2.0)
    {
        // A refusal can be silent. Query each unresolved tab on the same connection
        // without repeating the write. QueryGuildBankTab coalesces in-flight requests.
        const bool bReadSource = !Move.Source.bConfirmed && !Move.Source.bReadBack;
        if (bReadSource) QueryGuildBankTab(Move.Source.Tab);
        if (!Move.Destination.bConfirmed && !Move.Destination.bReadBack && (!bReadSource || Move.Destination.Tab != Move.Source.Tab))
            QueryGuildBankTab(Move.Destination.Tab);
    }
}

void FWowPacketHandler::ReconcileGuildBankSlotMove(uint8 Tab, bool bFull, const TMap<uint8, FWowGuildBankItem>& Changes)
{
    if (!PendingGuildBankSlotMove) return;
    auto& Move = *PendingGuildBankSlotMove;
    const auto Reconcile = [&](FPendingGuildBankSlotMove::FEndpoint& Endpoint)
    {
        if (Endpoint.Tab != Tab || (!bFull && !Changes.Contains(Endpoint.Slot))) return;
        const auto* Item = GuildBankItems[Tab].Find(Endpoint.Slot);
        const bool bMatches = Item ? Item->ItemId == Endpoint.ExpectedItem && Item->Count == Endpoint.ExpectedCount
            : Endpoint.ExpectedItem == 0;
        const bool bConfirmed = bMatches && GuildBankRemainingWithdraw[Tab] == Endpoint.ExpectedRemaining;
        if (bConfirmed && bFull && !Endpoint.bConfirmed) ++GuildBankLogRefreshRevision[Tab];
        Endpoint.bConfirmed = bConfirmed;
        Endpoint.bReadBack |= bFull;
    };
    Reconcile(Move.Source);
    Reconcile(Move.Destination);
    if ((Move.Source.bConfirmed || Move.Source.bReadBack) && (Move.Destination.bConfirmed || Move.Destination.bReadBack))
    {
        if (!Move.Source.bConfirmed || !Move.Destination.bConfirmed)
            GuildBankWithdrawalFailure = EGuildBankWithdrawalFailure::Unconfirmed;
        PendingGuildBankSlotMove.Reset();
    }
}

// Lua can submit the next transaction as soon as the server values are visible,
// before the periodic HUD update. Only complete confirmations can free the slot
// here. Error reporting and timeouts still belong to the HUD poll.
void FWowPacketHandler::ReconcileGuildBankMoney()
{
    if (!PendingGuildBankDeposit && !PendingGuildBankMoneyWithdrawal) return;
    const auto* Player = EntityManager.GetLocalPlayer();
    if (PendingGuildBankDeposit)
    {
        const auto& Deposit = *PendingGuildBankDeposit;
        if (!Player || Player->Guid != Deposit.Player ||
            (Deposit.bSawBankCredit && (Deposit.bSawDebit || Player->GetCoinage() == Deposit.ExpectedWallet)))
            PendingGuildBankDeposit.Reset();
    }
    if (!PendingGuildBankMoneyWithdrawal) return;
    const auto& Withdrawal = *PendingGuildBankMoneyWithdrawal;
    if (!Player || Player->Guid != Withdrawal.Player)
    {
        PendingGuildBankMoneyWithdrawal.Reset();
        return;
    }

    if (!Withdrawal.bReceivedReadback || GuildWithdrawMoney != Withdrawal.ExpectedAllowance ||
        !Withdrawal.bSawBalanceEvent) return;
    const uint32 Wallet = Player->GetCoinage();
    // A finite debit on the member's allowance also identifies a coalesced wallet credit.
    const bool bLimitedCredit = Withdrawal.ExpectedAllowance >= 0 &&
        Wallet != Withdrawal.ExpectedWallet - Withdrawal.Amount;
    if (Withdrawal.bSawCredit || Wallet == Withdrawal.ExpectedWallet || bLimitedCredit)
        PendingGuildBankMoneyWithdrawal.Reset();
}

FWowPacketHandler::EGuildBankDeposit FWowPacketHandler::DepositGuildBankMoney(uint32 Amount, double Now)
{
    CheckGuildBankMembership();
    ReconcileGuildBankMoney();
    const auto* Player = EntityManager.GetLocalPlayer();
    if (!Player || !GuildBankGuid || !GuildBankOpen || IsGuildBankRefreshing()
        || !Amount || PendingGuildBankDeposit || PendingGuildBankMoneyWithdrawal || !OnSendPacket.IsBound())
        return EGuildBankDeposit::Ignored;
    const uint32 Wallet = Player->GetCoinage();
    if (Amount > Wallet) return EGuildBankDeposit::InsufficientFunds;

    PendingGuildBankDeposit.Emplace(FPendingGuildBankDeposit{GuildBankGuid, Player->Guid, Wallet - Amount,
        Now, Amount, Player->GetField(PlayerField::GUILD_ID)});
    OnSendPacket.Execute(WowOpcode::CMSG_GUILD_BANK_DEPOSIT_MONEY, GuildBankMoneyTransferRequest(GuildBankGuid, Amount));
    return EGuildBankDeposit::Sent;
}

bool FWowPacketHandler::PollGuildBankDepositUnconfirmed(double Now)
{
    ReconcileGuildBankMoney();
    if (!PendingGuildBankDeposit) return false;
    const auto* Player = EntityManager.GetLocalPlayer();
    auto& Deposit = *PendingGuildBankDeposit;
    if (Now - Deposit.SentAt < 10.0)
    {
        // A purchase and this deposit can share one COINAGE update. In that case
        // confirm the player and amount in a new money log, never resend the deposit.
        if (Deposit.bSawBankCredit && Player->GetCoinage() < Deposit.ExpectedWallet &&
            GuildBankGuid == Deposit.Banker && GuildPermissionGuildId == Deposit.Guild &&
            !Deposit.RequestedLogRevision &&
            !GuildBankLogsPending[GuildBankMoneyLog] && CanReadGuildBankLog(GuildBankMoneyLog))
        {
            RequestGuildBankLog(GuildBankMoneyLog);
        }
        return false;
    }

    // A wallet debit can come from another action, and a bank credit from another guild member.
    // Wait for both observations or require a fresh vault view after a timeout.
    const bool bSameBanker = GuildBankGuid == Deposit.Banker;
    PendingGuildBankDeposit.Reset();
    if (bSameBanker) CloseGuildBank();
    return true;
}

bool FWowPacketHandler::CanWithdrawGuildBankMoney() const
{
    const auto* Player = EntityManager.GetLocalPlayer();
    return Player && GuildPermissionGuildId && Player->GetField(PlayerField::GUILD_ID) == GuildPermissionGuildId
        && Player->GetField(PlayerField::GUILD_RANK) == GuildBankPermissionRank
        && GuildBankOpen && !IsGuildBankRefreshing()
        && (GuildBankPermissionRank == 0
            || (GuildBankMemberAccess.GoldPerDay && (GuildBankMemberAccess.Rights & 0x80000) != 0));
}

int64 FWowPacketHandler::GetGuildBankWithdrawMoney() const
{
    return GuildBankGuid && !bGuildBankMoneyAllowanceKnown ? 0 : GuildWithdrawMoney;
}

FWowPacketHandler::EGuildBankMoneyWithdrawal FWowPacketHandler::WithdrawGuildBankMoney(uint32 Amount, double Now)
{
    CheckGuildBankMembership();
    ReconcileGuildBankMoney();
    const auto* Player = EntityManager.GetLocalPlayer();
    if (!Player || !GuildBankGuid || !GuildBankOpen || IsGuildBankRefreshing() || !Amount
        || PendingGuildBankDeposit || PendingGuildBankMoneyWithdrawal || !OnSendPacket.IsBound())
        return EGuildBankMoneyWithdrawal::Ignored;
    if (!CanWithdrawGuildBankMoney()) return EGuildBankMoneyWithdrawal::Denied;
    if (!bGuildBankMoneyAllowanceKnown) return EGuildBankMoneyWithdrawal::Ignored;
    if (GuildWithdrawMoney >= 0 && uint64(Amount) > uint64(GuildWithdrawMoney))
        return EGuildBankMoneyWithdrawal::LimitReached;
    if (Amount > GuildBankMoney) return EGuildBankMoneyWithdrawal::InsufficientFunds;

    constexpr uint32 MaxWallet = 0x7FFFFFFD; // Player::ModifyMoney requires a total below MAX_MONEY_AMOUNT.
    const uint32 Wallet = Player->GetCoinage();
    if (Wallet >= MaxWallet || Amount > MaxWallet - Wallet) return EGuildBankMoneyWithdrawal::WalletFull;

    PendingGuildBankMoneyWithdrawal.Emplace(FPendingGuildBankMoneyWithdrawal{GuildBankGuid, Player->Guid,
        Wallet + Amount, Now, Amount, GuildWithdrawMoney < 0 ? -1 : GuildWithdrawMoney - Amount});
    OnSendPacket.Execute(WowOpcode::CMSG_GUILD_BANK_WITHDRAW_MONEY, GuildBankMoneyTransferRequest(GuildBankGuid, Amount));
    // The realm processes this query after the withdrawal, which has no direct result opcode.
    OnSendPacket.ExecuteIfBound(WowOpcode::MSG_GUILD_BANK_MONEY_WITHDRAWN, {});
    return EGuildBankMoneyWithdrawal::Sent;
}

bool FWowPacketHandler::PollGuildBankMoneyWithdrawalUnconfirmed(double Now)
{
    ReconcileGuildBankMoney();
    if (!PendingGuildBankMoneyWithdrawal) return false;
    const auto& Withdrawal = *PendingGuildBankMoneyWithdrawal;
    const bool bLimited = Withdrawal.ExpectedAllowance >= 0;
    const bool bAllowanceMatches = GuildWithdrawMoney == Withdrawal.ExpectedAllowance;
    const bool bWalletMatches = Withdrawal.bSawCredit || EntityManager.GetLocalPlayer()->GetCoinage() == Withdrawal.ExpectedWallet;
    const double Elapsed = Now - Withdrawal.SentAt;
    if (Withdrawal.bReceivedReadback && !Withdrawal.bSawBalanceEvent && Elapsed >= 2.0 &&
        (bLimited ? !bAllowanceMatches : !bWalletMatches))
    {
        // A silent refusal still answers the ordered allowance query. Allow pending
        // balance and wallet updates to arrive before releasing the write slot.
        PendingGuildBankMoneyWithdrawal.Reset();
        return true;
    }
    if (Elapsed < 10.0) return false;

    const bool bSameBanker = GuildBankGuid == Withdrawal.Banker;
    PendingGuildBankMoneyWithdrawal.Reset();
    if (bSameBanker) CloseGuildBank();
    return true;
}

void FWowPacketHandler::HandleGuildBankMoneyAllowance(FPacketReader& R)
{
    if (R.Remaining() != 4) return;
    const uint32 Money = R.ReadU32();
    if (Money > MAX_int32 && Money != MAX_uint32) return;
    GuildWithdrawMoney = Money == MAX_uint32 ? -1 : int64(Money);
    if (PendingGuildBankMoneyWithdrawal) PendingGuildBankMoneyWithdrawal->bReceivedReadback = true;
    if (GuildBankOpen && !IsGuildBankRefreshing())
    {
        bGuildBankMoneyAllowanceKnown = true;
        ++GuildBankMoneyAllowanceRevision;
    }
    OnVendorUpdated.Broadcast();
}

void FWowPacketHandler::CloseGuildBank()
{
    bGuildBankMoneyAllowanceKnown = false;
    PendingGuildBankWithdrawal.Reset();
    PendingGuildBankSlotMove.Reset();
    GuildBankWithdrawalFailure = EGuildBankWithdrawalFailure::None;
    if (!GuildBankGuid) return;

    GuildBankGuid = 0;
    GuildBankOpen = GuildBankAwaitingPermissions = GuildBankAwaitingActivation = false;
    GuildBankMoney = 0;
    GuildBankTabNames.Reset();
    ClearGuildBankLogs();
    for (uint8 Tab = 0; Tab < GuildBankMaxTabs; ++Tab)
    {
        ClearGuildBankText(Tab);
        GuildBankTextRequested[Tab] = false;
        GuildBankItems[Tab].Reset();
        for (auto& Revision : GuildBankSlotRevision[Tab]) ++Revision;
        GuildBankTabLoaded[Tab] = GuildBankTabPending[Tab] = GuildBankTabsToReload[Tab] = false;
        GuildBankRemainingWithdraw[Tab] = 0;
        ++GuildBankTabRevision[Tab];
    }
    ++GuildBankRevision;
}

void FWowPacketHandler::ClearGuildBankText(uint8 Tab)
{
    if (!GuildBankTabText[Tab].IsSet()) return;
    GuildBankTabText[Tab].Reset();
    ++GuildBankTextRevision[Tab];
}

void FWowPacketHandler::HandleGuildBankText(FPacketReader& R)
{
    CheckGuildBankMembership();
    if (!R.CanRead(1)) return;
    const uint8 Tab = R.ReadU8();
    if (!CanViewGuildBankTab(Tab)) return;

    // Older stored notes can contain up to 500 UTF-8 code points.
    FString TabText;
    if (!Text(R, TabText, 500 * 4) || R.Remaining()) return;
    GuildBankTabText[Tab] = MoveTemp(TabText);
    ++GuildBankTextRevision[Tab];
}

bool FWowPacketHandler::CanReadGuildBankLog(uint8 Tab) const
{
    return GuildBankOpen && !IsGuildBankRefreshing()
        && (Tab == GuildBankMoneyLog || (Tab < GuildBankMaxTabs && CanViewGuildBankTab(Tab)));
}

bool FWowPacketHandler::RequestGuildBankLog(uint8 Tab)
{
    CheckGuildBankMembership();
    if (!CanReadGuildBankLog(Tab) || GuildBankLogsPending[Tab] || !OnSendPacket.IsBound()) return false;
    GuildBankLogsPending[Tab] = true;
    GuildBankLogRequestedAt[Tab] = GuildBankLogRefreshRevision[Tab];
    if (Tab == GuildBankMoneyLog && PendingGuildBankDeposit && !PendingGuildBankDeposit->RequestedLogRevision &&
        PendingGuildBankDeposit->bSawBankCredit && GuildBankGuid == PendingGuildBankDeposit->Banker &&
        GuildPermissionGuildId == PendingGuildBankDeposit->Guild)
    {
        const auto* Player = EntityManager.GetLocalPlayer();
        if (Player && Player->Guid == PendingGuildBankDeposit->Player &&
            Player->GetCoinage() < PendingGuildBankDeposit->ExpectedWallet)
            PendingGuildBankDeposit->RequestedLogRevision = GuildBankLogRefreshRevision[Tab];
    }
    OnSendPacket.Execute(WowOpcode::MSG_GUILD_BANK_LOG_QUERY, {Tab});
    return true;
}

void FWowPacketHandler::ClearGuildBankLogs()
{
    for (uint8 Tab = 0; Tab <= GuildBankMoneyLog; ++Tab)
    {
        GuildBankTransactions[Tab].Reset();
        GuildBankLogsPending[Tab] = false;
        GuildBankLogRequestedAt[Tab].Reset();
        ++GuildBankLogRefreshRevision[Tab];
    }
    ++GuildBankLogRevision;
}

void FWowPacketHandler::HandleGuildBankLog(FPacketReader& R)
{
    CheckGuildBankMembership();
    if (!R.CanRead(1)) return;
    const uint8 Tab = R.ReadU8();
    if (!CanReadGuildBankLog(Tab) || !GuildBankLogsPending[Tab]) return;
    GuildBankLogsPending[Tab] = false;
    if (!R.CanRead(1)) return;
    const uint8 Count = R.ReadU8();

    TArray<FGuildBankTransaction> Rows;
    Rows.Reserve(Count);
    int32 LatestAge = -1;
    for (uint8 Index = 0; Index < Count; ++Index)
    {
        if (!R.CanRead(13)) return;
        FGuildBankTransaction Row;
        Row.Type = R.ReadU8();
        Row.Player = R.ReadU64();
        Row.ItemOrMoney = R.ReadU32();
        if (!Row.Player || Row.Type < 1 || Row.Type > 9) return;

        const bool bItem = Row.Type == 1 || Row.Type == 2 || Row.Type == 3 || Row.Type == 7;
        if (bItem)
        {
            if (Tab == GuildBankMoneyLog || !Row.ItemOrMoney || !R.CanRead(4)) return;
            Row.Count = R.ReadU32();
            if (!Row.Count || Row.Count > MAX_uint16) return;
            if (Row.Type == 3 || Row.Type == 7)
            {
                if (!R.CanRead(1)) return;
                Row.Destination = R.ReadU8();
                if (Row.Destination >= GuildBankTabs) return;
            }
        }
        else if (Row.Type <= 6 && Tab != GuildBankMoneyLog) return;

        if (!R.CanRead(4)) return;
        LatestAge = int32(R.ReadU32());
        Row.Seconds = uint32(FMath::Max(0, LatestAge));
        if (Row.Type <= 7 || Tab == GuildBankMoneyLog) Rows.Add(Row);
    }
    if (R.Remaining()) return;
    if (Tab == GuildBankMoneyLog && PendingGuildBankDeposit && !Rows.IsEmpty())
    {
        const auto& Deposit = *PendingGuildBankDeposit;
        // AzerothCore appends entries in commit order. Only consider the newest
        // entry and allow one second for truncation of the server timestamp.
        const auto& Latest = Rows.Last();
        if (Deposit.RequestedLogRevision && *Deposit.RequestedLogRevision == GuildBankLogRefreshRevision[Tab] &&
            GuildBankGuid == Deposit.Banker && GuildPermissionGuildId == Deposit.Guild && LatestAge >= 0 &&
            Latest.Type == 4 && Latest.Player == Deposit.Player && Latest.ItemOrMoney == Deposit.Amount &&
            Latest.Seconds <= FPlatformTime::Seconds() - Deposit.SentAt + 1.0)
            PendingGuildBankDeposit.Reset();
    }
    GuildBankTransactions[Tab] = MoveTemp(Rows);
    ++GuildBankLogRevision;
    for (const auto& Row : GuildBankTransactions[Tab]) RequestPlayerName(Row.Player);
}

void FWowPacketHandler::HandleGuildPermissions(FPacketReader& R)
{
    if (R.Remaining() != 61) return;
    const uint32 Rank = R.ReadU32();
    FWowGuildRankAccess Access;
    Access.Rights = R.ReadU32();
    Access.GoldPerDay = R.ReadU32();
    const uint8 Tabs = R.ReadU8();
    if (Rank >= 10 || Tabs > GuildBankMaxTabs) return;
    for (uint8 Tab = 0; Tab < GuildBankMaxTabs; ++Tab)
    {
        Access.TabRights[Tab] = R.ReadU32();
        Access.TabSlots[Tab] = R.ReadU32();
    }

    CheckGuildBankMembership();
    if (GuildPermissionRepliesPending) --GuildPermissionRepliesPending;
    if (!GuildPermissionGuildId || Rank != GuildBankPlayerRank || GuildPermissionRepliesPending) return;

    // Purchasing a tab also sends an unsolicited permissions packet to the purchaser.
    if (GuildBankGuid && !GuildBankAwaitingPermissions) PrepareGuildBankRefresh();

    GuildBankPermissionRank = Rank;
    GuildBankTabs = Tabs;
    GuildBankMemberAccess = Access;
    GuildCanRepair = Rank == 0 || (Access.Rights & 0x40000) != 0;
    ++GuildRevision;
    ++GuildBankRevision;
    if (GuildBankAwaitingPermissions)
    {
        GuildBankAwaitingPermissions = false;
        GuildBankAwaitingActivation = true;
        OnSendPacket.ExecuteIfBound(WowOpcode::CMSG_GUILD_BANKER_ACTIVATE, GuildBankRequest(GuildBankGuid));
    }
}

void FWowPacketHandler::HandleGuildBankList(FPacketReader& R)
{
    CheckGuildBankMembership();
    if (!GuildBankGuid || GuildBankAwaitingPermissions || !R.CanRead(14)) return;
    const uint64 Money = R.ReadU64();
    const uint8 Tab = R.ReadU8();
    const uint32 WithdrawalsRemaining = R.ReadU32();
    const uint8 Full = R.ReadU8();
    if (Tab >= GuildBankMaxTabs || Full > 1) return;
    const bool bActivation = GuildBankAwaitingActivation && Tab == 0 && Full;
    if (!bActivation && (!GuildBankOpen || GuildBankAwaitingActivation
        || !CanViewGuildBankTab(Tab) || (Full && !GuildBankTabPending[Tab]))) return;

    TArray<FGuildBankTabName> Names;
    if (Tab == 0 && Full)
    {
        if (!R.CanRead(1)) return;
        const uint8 NumTabs = R.ReadU8();
        if (NumTabs > GuildBankMaxTabs) return;
        for (uint8 Index = 0; Index < NumTabs; ++Index)
        {
            FGuildBankTabName Name;
            if (!Text(R, Name.Name, 127) || !Text(R, Name.Icon, 255)) return;
            Names.Add(MoveTemp(Name));
        }
    }
    if (!R.CanRead(1)) return;
    const uint8 NumItems = R.ReadU8();
    if (NumItems > GuildBankMaxSlots) return;
    TMap<uint8, FWowGuildBankItem> Changes;
    for (uint8 Index = 0; Index < NumItems; ++Index)
    {
        if (!R.CanRead(5)) return;
        const uint8 Slot = R.ReadU8();
        if (Slot >= GuildBankMaxSlots || Changes.Contains(Slot)) return;
        FWowGuildBankItem Item;
        Item.ItemId = R.ReadU32();
        if (Item.ItemId)
        {
            if (!R.CanRead(8)) return;
            Item.Flags = R.ReadU32();
            Item.RandomPropertyId = int32(R.ReadU32());
            if (Item.RandomPropertyId)
            {
                if (!R.CanRead(4)) return;
                Item.RandomPropertySeed = R.ReadU32();
            }
            if (!R.CanRead(10)) return;
            Item.Count = R.ReadU32();
            if (Item.Count == 0 || Item.Count > MAX_int32) return;
            Item.Enchantment = R.ReadU32();
            Item.Charges = R.ReadU8();
            const uint8 NumSockets = R.ReadU8();
            if (NumSockets > UE_ARRAY_COUNT(Item.SocketEnchants) || !R.CanRead(NumSockets * 5)) return;
            uint8 SeenSockets = 0;
            for (uint8 Socket = 0; Socket < NumSockets; ++Socket)
            {
                const uint8 SocketIndex = R.ReadU8();
                if (SocketIndex >= UE_ARRAY_COUNT(Item.SocketEnchants) || (SeenSockets & (1u << SocketIndex))) return;
                SeenSockets |= uint8(1u << SocketIndex);
                Item.SocketEnchants[SocketIndex] = R.ReadU32();
            }
        }
        Changes.Add(Slot, Item);
    }
    if (R.Remaining()) return;

    const bool bWasOpen = GuildBankOpen;
    const int32 PreviousTabCount = GuildBankTabNames.Num();
    // The full tab reply and the journal reply can arrive in the same UI tick.
    // Only actual bank changes invalidate an already requested journal.
    if (GuildBankMoney != Money) ++GuildBankLogRefreshRevision[GuildBankMoneyLog];
    if (!Full && !Changes.IsEmpty()) ++GuildBankLogRefreshRevision[Tab];
    GuildBankMoney = Money;
    if (Tab == 0 && Full)
    {
        GuildBankTabNames = MoveTemp(Names);
        GuildBankTabs = uint8(GuildBankTabNames.Num());
        ++GuildRevision;
    }
    if (bActivation)
    {
        GuildBankAwaitingActivation = false;
        GuildBankOpen = true;
    }

    // Activation can include tab zero's items even for members without view rights.
    if (CanViewGuildBankTab(Tab) && (Full || GuildBankTabLoaded[Tab]))
    {
        if (Full)
            for (const auto& Old : GuildBankItems[Tab])
                if (!Changes.Contains(Old.Key)) ++GuildBankSlotRevision[Tab][Old.Key];
        for (const auto& Change : Changes)
        {
            const auto* Old = GuildBankItems[Tab].Find(Change.Key);
            const bool bSame = Old ? *Old == Change.Value : Change.Value.ItemId == 0;
            if (!bSame) ++GuildBankSlotRevision[Tab][Change.Key];
        }
        if (Full) GuildBankItems[Tab].Reset();
        for (const auto& Change : Changes)
        {
            if (Change.Value.ItemId) GuildBankItems[Tab].Add(Change.Key, Change.Value);
            else GuildBankItems[Tab].Remove(Change.Key);
        }
        GuildBankTabLoaded[Tab] = true;
        GuildBankRemainingWithdraw[Tab] = WithdrawalsRemaining;
        GuildBankMemberAccess.TabSlots[Tab] = WithdrawalsRemaining;
        ++GuildBankTabRevision[Tab];
        ReconcileGuildBankSlotMove(Tab, Full != 0, Changes);

        if (PendingGuildBankWithdrawal && PendingGuildBankWithdrawal->Tab == Tab)
        {
            auto& Move = *PendingGuildBankWithdrawal;
            const bool bAutoDeposit = Move.Slot == GuildBankAutoDepositSlot;
            const auto* BankItem = bAutoDeposit ? nullptr : GuildBankItems[Tab].Find(Move.Slot);
            const bool bSourceChanged = !BankItem || BankItem->ItemId != Move.ItemId || BankItem->Count != Move.Count;
            const bool bAllowanceSpent = Move.Remaining == MAX_uint32
                ? WithdrawalsRemaining == MAX_uint32 : WithdrawalsRemaining < Move.Remaining;
            const bool bExactBankCount = BankItem && BankItem->ItemId == Move.ItemId && BankItem->Count == Move.ExpectedVaultCount;
            // Auto-store takes the entire source. A different stack in the same slot can
            // be another player's swap, even when our rank has unlimited withdrawals.
            const bool bBankSlotConfirmed = Move.BagSlot
                ? bExactBankCount || (!BankItem && Move.ExpectedVaultCount == 0)
                : !BankItem;
            const bool bRelevantBankUpdate = Full || (bAutoDeposit ? !Changes.IsEmpty() : Changes.Contains(Move.Slot));
            const bool bBankConfirmed = bAutoDeposit
                ? CountGuildBankTabItem(GuildBankItems[Tab], Move.ItemId) == Move.VaultTotalBefore + Move.Count
                : bBankSlotConfirmed;
            if (bRelevantBankUpdate && bBankConfirmed && (Move.bDeposit || bAllowanceSpent))
            {
                if (Full && !Move.bVaultConfirmed) ++GuildBankLogRefreshRevision[Tab];
                Move.bVaultConfirmed = true;
            }
            // Queries sent after the move run on the same realm queue. A full snapshot
            // can settle a silent refusal even when no inventory failure packet arrived.
            if (Full && !Move.bVaultConfirmed)
            {
                const bool bInventoryFull = Move.bLackedBagSpace && BankItem && !bSourceChanged &&
                    WithdrawalsRemaining == Move.Remaining && CountCarriedGuildBankItem(Move.ItemId) == Move.CarriedBefore &&
                    GuildBankItemExceedsBagSpace(*this, *BankItem);
                if (!Move.bDeposit && BankItem && BankItem->ItemId != Move.ItemId)
                {
                    // A fresh tab identifies the missing source. Use the same localized
                    // feedback as an inventory action on an item that is no longer there.
                    FinishGuildBankWithdrawal();
                    constexpr uint8 ItemNotFound = 23; // EQUIP_ERR_ITEM_NOT_FOUND
                    OnInventoryFailure.Broadcast(FWowInventoryFailure{ItemNotFound});
                }
                else
                {
                    FinishGuildBankWithdrawal(bInventoryFull ? EGuildBankWithdrawalFailure::InventoryFull
                        : EGuildBankWithdrawalFailure::Unconfirmed);
                }
            }
            else ReconcileGuildBankWithdrawal();
        }
    }
    if (Full) GuildBankTabPending[Tab] = false;
    ++GuildBankRevision;

    if (bWasOpen && Tab == 0 && Full)
    {
        // The purchase tab can already be selected before the catalog grows.
        // The catalog snapshot contains items for tab zero only.
        for (int32 Index = FMath::Max(1, PreviousTabCount); Index < GuildBankTabs; ++Index)
            QueryGuildBankTab(uint8(Index));
    }

    if (bActivation)
    {
        for (uint8 Index = 0; Index < GuildBankMaxTabs; ++Index)
        {
            const bool bReload = GuildBankTabsToReload[Index];
            GuildBankTabsToReload[Index] = false;
            if (Index != 0 && bReload) QueryGuildBankTab(Index);
            if (GuildBankTextRequested[Index])
                GuildBankTextRequested[Index] = QueryGuildBankText(Index);
        }
        OnSendPacket.ExecuteIfBound(WowOpcode::MSG_GUILD_BANK_MONEY_WITHDRAWN, {});
    }
}
void FWowPacketHandler::HandleTabardOpen(FPacketReader& R)
{if(R.Remaining()!=8) return; const uint64 Guid=R.ReadU64(); if(!Guid) return; Tabard.Vendor=Guid; Tabard.Open=true; ++Tabard.Revision;}
void FWowPacketHandler::HandleTabardResult(FPacketReader& R)
{if(R.Remaining()!=4 || !Tabard.Pending) return; const uint32 Code=R.ReadU32(); if(Code>6) return; Tabard.Error=Code; Tabard.Pending=false; Tabard.HasResult=true; ++Tabard.ResultRevision; ++Tabard.Revision;}
