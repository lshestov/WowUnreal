#include "WowConnectionManager.h"

namespace
{
bool Text(FPacketReader& R,FString& Out,int32 Max)
{
    const int32 Start=R.Pos; Out=R.ReadCString();
    return R.Pos>Start && R.Data[R.Pos-1]==0 && R.Pos-Start<=Max+1;
}

TArray<uint8> GuildBankRequest(uint64 Guid, TOptional<uint8> Tab = {})
{
    TArray<uint8> Data;
    Data.Append(reinterpret_cast<const uint8*>(&Guid), sizeof(Guid));
    if (Tab.IsSet()) Data.Add(Tab.GetValue());
    Data.Add(1); // Full update.
    return Data;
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
    GuildCanRepair=GuildRepairRequested=false; GuildRepairId=0; GuildWithdrawMoney=0;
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
        uint64 Money = 0;
        if (GuildBankOpen && E.Type == 17 && E.Text.Num() == 1 && ParseGuildBankMoney(E.Text[0], Money))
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
    GuildBankAwaitingPermissions = true;
    GuildBankAwaitingActivation = false;
    ClearGuildBankLogs();
    for (uint8 Tab = 0; Tab < GuildBankMaxTabs; ++Tab)
    {
        GuildBankTabsToReload[Tab] |= GuildBankTabLoaded[Tab] || GuildBankTabPending[Tab];
        GuildBankItems[Tab].Reset();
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
    if (ObjectGuid == GuildBankGuid && (GuildBankAwaitingPermissions || GuildBankOpen)) return true;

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

void FWowPacketHandler::CloseGuildBank()
{
    if (!GuildBankGuid) return;

    GuildBankGuid = 0;
    GuildBankOpen = GuildBankAwaitingPermissions = GuildBankAwaitingActivation = false;
    GuildBankMoney = 0;
    GuildBankTabNames.Reset();
    ClearGuildBankLogs();
    for (uint8 Tab = 0; Tab < GuildBankMaxTabs; ++Tab)
    {
        GuildBankItems[Tab].Reset();
        GuildBankTabLoaded[Tab] = GuildBankTabPending[Tab] = GuildBankTabsToReload[Tab] = false;
        GuildBankRemainingWithdraw[Tab] = 0;
        ++GuildBankTabRevision[Tab];
    }
    ++GuildBankRevision;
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
    OnSendPacket.Execute(WowOpcode::MSG_GUILD_BANK_LOG_QUERY, {Tab});
    return true;
}

void FWowPacketHandler::ClearGuildBankLogs()
{
    for (uint8 Tab = 0; Tab <= GuildBankMoneyLog; ++Tab)
    {
        GuildBankTransactions[Tab].Reset();
        GuildBankLogsPending[Tab] = false;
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
        Row.Seconds = uint32(FMath::Max(0, int32(R.ReadU32())));
        if (Row.Type <= 7 || Tab == GuildBankMoneyLog) Rows.Add(Row);
    }
    if (R.Remaining()) return;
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
    }
    if (Full) GuildBankTabPending[Tab] = false;
    ++GuildBankRevision;

    if (bActivation)
    {
        for (uint8 Index = 0; Index < GuildBankMaxTabs; ++Index)
        {
            const bool bReload = GuildBankTabsToReload[Index];
            GuildBankTabsToReload[Index] = false;
            if (Index != 0 && bReload) QueryGuildBankTab(Index);
        }
        OnSendPacket.ExecuteIfBound(WowOpcode::MSG_GUILD_BANK_MONEY_WITHDRAWN, {});
    }
}
void FWowPacketHandler::HandleTabardOpen(FPacketReader& R)
{if(R.Remaining()!=8) return; const uint64 Guid=R.ReadU64(); if(!Guid) return; Tabard.Vendor=Guid; Tabard.Open=true; ++Tabard.Revision;}
void FWowPacketHandler::HandleTabardResult(FPacketReader& R)
{if(R.Remaining()!=4 || !Tabard.Pending) return; const uint32 Code=R.ReadU32(); if(Code>6) return; Tabard.Error=Code; Tabard.Pending=false; Tabard.HasResult=true; ++Tabard.ResultRevision; ++Tabard.Revision;}
