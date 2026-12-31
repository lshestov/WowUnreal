#include "WowConnectionManager.h"
#include "Net/WowAuthSocket.h"
#include "Net/WowWorldSocket.h"
#include "WowOpcodes.h"
#include "Formats/Dbc/DbcStore.h"
#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#endif

DEFINE_LOG_CATEGORY_STATIC(LogWowNet, Log, All);

namespace
{
    constexpr uint8 ACTION_BUTTON_TYPE_SPELL = 0x00;
    constexpr uint8 ACTION_BUTTON_TYPE_ITEM = 0x80;
    constexpr uint32 AUTO_ATTACK_SPELL_ID = 6603;
    constexpr uint32 MultiCastTotemCategories[] = {4, 2, 5, 3}; // Fire, Earth, Water, Air
    constexpr uint32 MultiCastTotemAttribute = 0x20; // Spell attributes Ex7
    constexpr uint32 PassiveSpellAttribute = 0x40;

    bool IsEditablePlayerActionSlot(int32 Slot)
    {
        return Slot >= 0 && Slot < 144
            && (Slot < UWowConnectionManager::VehicleActionStart
                || Slot >= UWowConnectionManager::VehicleActionStart + UWowConnectionManager::VehicleActionCount);
    }
}

void UWowConnectionManager::SetState(EWowSessionState S)
{
    if (S != EWowSessionState::WorldInGame)
    {
        CancelDeferredItemAction();
        LastResumedItemAction.Reset();
    }
    State = S;
    if (State != EWowSessionState::WorldInGame)
        ResetLogout();
    OnStateChanged.Broadcast(S);
}

void UWowConnectionManager::Login(const FString& U, const FString& P, const FString& S, int32 Port)
{
    UE_LOG(LogWowNet, Log, TEXT("Login: %s@%s:%d"), *U, *S, Port);

    // Disconnect any existing session
    Disconnect();

    CachedAccountName = U;
    SetState(EWowSessionState::AuthConnecting);

    AuthSocket = MakeShared<FWowAuthSocket>();
    AuthSocket->OnAuthResult.BindUObject(this, &UWowConnectionManager::OnAuthResultReceived);
    AuthSocket->OnRealmList.BindUObject(this, &UWowConnectionManager::OnRealmListReceived);

    if (!AuthSocket->Connect(S, Port, U, P))
    {
        UE_LOG(LogWowNet, Error, TEXT("Failed to connect to auth server"));
        SetState(EWowSessionState::Error);
        OnError.Broadcast(TEXT("Failed to connect to auth server"));
        AuthSocket.Reset();
        return;
    }

    SetState(EWowSessionState::AuthChallengeSent);
}

void UWowConnectionManager::OnAuthResultReceived(bool bSuccess)
{
    if (bSuccess)
    {
        UE_LOG(LogWowNet, Log, TEXT("Authentication successful"));
        SessionKey = AuthSocket->GetSessionKey();
        SetState(EWowSessionState::AuthProofSent);

        // Automatically request realm list
        SetState(EWowSessionState::AuthRequestingRealmList);
        AuthSocket->RequestRealmList();
    }
    else
    {
        UE_LOG(LogWowNet, Error, TEXT("Authentication failed"));
        SetState(EWowSessionState::Error);
        OnError.Broadcast(TEXT("Authentication failed"));
        AuthSocket.Reset();
    }
}

void UWowConnectionManager::OnRealmListReceived(const TArray<FWowRealmInfo>& Realms)
{
    UE_LOG(LogWowNet, Log, TEXT("Received %d realms"), Realms.Num());
    CachedRealms = Realms;
    SetState(EWowSessionState::AuthHaveRealmList);
    OnRealmList.Broadcast(Realms);
}

void UWowConnectionManager::SelectRealm(int32 I)
{
    UE_LOG(LogWowNet, Log, TEXT("Realm: %d"), I);

    if (!CachedRealms.IsValidIndex(I))
    {
        UE_LOG(LogWowNet, Error, TEXT("Invalid realm index: %d"), I);
        OnError.Broadcast(TEXT("Invalid realm index"));
        return;
    }

    const FWowRealmInfo Realm = CachedRealms[I];
    CurrentRealmName=Realm.Name;
    UE_LOG(LogWowNet, Log, TEXT("Selected realm: %s id=%u (%s:%d)"), *Realm.Name, Realm.RealmId, *Realm.Address, Realm.Port);

    if (SessionKey.Num() == 0)
    {
        UE_LOG(LogWowNet, Error, TEXT("Cannot connect to world server: no session key (auth not completed)"));
        OnError.Broadcast(TEXT("No session key — authenticate first"));
        return;
    }

    PacketHandler.ResetTutorialFlags();
    PacketHandler.AccountDataTimes = {};
    PacketHandler.RealmAddonRules.StartRealm();
    SetState(EWowSessionState::WorldConnecting);

    // Disconnect auth socket -- no longer needed
    if (AuthSocket.IsValid())
    {
        AuthSocket->Disconnect();
        AuthSocket.Reset();
    }

    const FString CacheRealm = FString::Printf(TEXT("%s:%d/%u"), *Realm.Address, Realm.Port, uint32(Realm.RealmId));
    if (WorldQueryCacheRealm != CacheRealm)
    {
        PacketHandler.ResetWorldQueryCaches();
        PacketHandler.ClientCacheVersion.Reset();
        WorldQueryCacheRealm = CacheRealm;
    }
    // Create and connect world socket
    if (WorldSocket) WorldSocket->Disconnect();
    WorldSocket = MakeShared<FWowWorldSocket, ESPMode::ThreadSafe>();
    WorldSocket->OnAuthResult.BindUObject(this, &UWowConnectionManager::OnWorldAuthResult);
    WorldSocket->OnCharacterList.BindUObject(this, &UWowConnectionManager::OnWorldCharacterList);
    WorldSocket->OnConnectionLost.BindUObject(this, &UWowConnectionManager::HandleWorldConnectionLost);

    // Route unhandled server packets through the packet handler (fires on game thread)
    WorldSocket->OnPacket.BindWeakLambda(this, [this, Source = WorldSocket.Get()](uint16 Opcode, const TArray<uint8>& Data)
    {
        if (WorldSocket.Get() != Source) return;
        if (Opcode == WowOpcode::SMSG_TRANSFER_PENDING && (Data.Num() == 4 || Data.Num() == 12))
        {
            LastResumedItemAction.Reset();
            ClearPendingItemBinding();
            if (WorldSocket.Get() != Source) return;
        }
        if (HandleLogoutPacket(Opcode, Data)) return;

        // Intercept char create/delete results
        if (Opcode == WowOpcode::SMSG_CHAR_CREATE || Opcode == WowOpcode::SMSG_CHAR_DELETE)
        {
            uint8 Result = Data.Num() > 0 ? Data[0] : 0xFF;
            if (Opcode==WowOpcode::SMSG_CHAR_CREATE) bCharacterCreatePending=false;
            OnCharCreateResult.Broadcast(Result);
            // Result values differ from the SMSG opcodes (12340 SharedDefines).
            if ((Opcode == WowOpcode::SMSG_CHAR_CREATE && Result == 0x2F) ||
                (Opcode == WowOpcode::SMSG_CHAR_DELETE && Result == 0x47))
            {
                RequestCharacterList();
            }
            return;
        }
        if (Opcode == WowOpcode::SMSG_CLIENTCACHE_VERSION)
        {
            const auto PreviousVersion = PacketHandler.ClientCacheVersion;
            PacketHandler.HandlePacket(Opcode, Data);
            if (WorldSocket.Get() == Source && PreviousVersion.IsSet() && PreviousVersion != PacketHandler.ClientCacheVersion)
                WorldSocket->ResetCreatureQueries();
            return;
        }

        PacketHandler.HandlePacket(Opcode, Data);
        if (Opcode == WowOpcode::SMSG_CREATURE_QUERY_RESPONSE && WorldSocket.Get() == Source)
            WorldSocket->ObserveCreatureQueryResponse(Data, PacketHandler);
    });

    // Allow packet handler to send responses back to the server (e.g. TIME_SYNC_RESP)
    PacketHandler.OnSendPacket.BindLambda([this](uint32 Opcode, const TArray<uint8>& Data)
    {
        if (WorldSocket.IsValid())
        {
            WorldSocket->SendPacket(Opcode, Data);
        }
    });

    // The realm may offer a module before SMSG_AUTH_RESPONSE. Prepare the
    // authenticated session's streams before this socket can dispatch packets.
    PacketHandler.InitializeWarden(SessionKey);
    if (!WorldSocket->Connect(Realm.Address, Realm.Port, CachedAccountName, SessionKey, Realm.RealmId))
    {
        UE_LOG(LogWowNet, Error, TEXT("Failed to connect to world server %s:%d"), *Realm.Address, Realm.Port);
        WorldSocket.Reset();
        SetState(EWowSessionState::Error);
        OnError.Broadcast(TEXT("Failed to connect to world server"));
        return;
    }

    UE_LOG(LogWowNet, Log, TEXT("Connecting to world server %s:%d ..."), *Realm.Address, Realm.Port);
}

void UWowConnectionManager::OnWorldAuthResult(bool bSuccess)
{
    if (bSuccess)
    {
        UE_LOG(LogWowNet, Log, TEXT("World server authenticated"));
        WorldSocket->SendPacket(WowOpcode::CMSG_READY_FOR_ACCOUNT_DATA_TIMES, {});
        SetState(EWowSessionState::WorldAuthenticated);
    }
    else
    {
        UE_LOG(LogWowNet, Error, TEXT("World server authentication failed"));
        WorldSocket->Disconnect();
        WorldSocket.Reset();
        SetState(EWowSessionState::Error);
        OnError.Broadcast(TEXT("World server authentication failed"));
    }
}

void UWowConnectionManager::HandleWorldConnectionLost(FWowWorldSocket& Source)
{
    check(IsInGameThread());
    if (WorldSocket.Get() != &Source) return;

    Disconnect();
    if (State == EWowSessionState::Disconnected && !WorldSocket && !AuthSocket)
        OnWorldConnectionLost.Broadcast();
}

#if !UE_BUILD_SHIPPING
bool UWowConnectionManager::InterruptLocalWorldForProbe(uint16 VaultOpcode)
{
    if (!WorldSocket || State != EWowSessionState::WorldInGame ||
        !CachedAccountName.StartsWith(TEXT("QA_UI_"), ESearchCase::IgnoreCase)) return false;

    const uint64 Guid = PacketHandler.EntityManager.LocalPlayerGuid;
    const FWowCharacterInfo* Character = CachedCharacters.FindByPredicate([Guid](const FWowCharacterInfo& Entry)
    {
        return Entry.Guid == Guid;
    });
    if (!Character) return false;
    if (!VaultOpcode)
        return Character->Name.StartsWith(TEXT("Uiq"), ESearchCase::IgnoreCase) && WorldSocket->InterruptLocalWorldForProbe();

    auto& Bank = PacketHandler;
    const auto* Player = Bank.EntityManager.GetLocalPlayer();
    const auto* Guild = Bank.Guilds.Find(1);
    if (Guid != 1 || Character->Name != TEXT("Banktester") || !Player || Player->GetField(PlayerField::GUILD_ID) != 1 ||
        Player->GetField(PlayerField::GUILD_RANK) != 4 || !Guild || Guild->Name != TEXT("Vault Packet QA") ||
        CachedRealms.Num() != 1 || CachedRealms[0].Address != TEXT("127.0.0.1") || CachedRealms[0].Port != 8085 ||
        !Bank.CanViewGuildBankTab(0) || Bank.CanViewGuildBankTab(1) || !Bank.GuildBankTabLoaded[0] ||
        Bank.GuildBankTabNames.Num() != 2 || Bank.GuildBankTabNames[0].Name != TEXT("Supplies") ||
        Bank.GuildBankTabNames[1].Name != TEXT("Reserve") || Bank.GuildBankMoney != 123456 ||
        Bank.GuildBankRemainingWithdraw[0] != 3 || Bank.GuildBankItems[0].Num() != 1) return false;

    const auto* Object = Bank.EntityManager.FindGameObject(Bank.GuildBankGuid);
    const auto* Wool = Bank.GuildBankItems[0].Find(13);
    if (!Object || Object->Entry != 187329 || Object->GetGameObjectType() != WowGameObjectType::GUILD_BANK ||
        !Wool || Wool->ItemId != 2592 || Wool->Count != 7) return false;
    for (const auto* Item : Bank.EntityManager.GetInventoryItems(false, false))
        if (Item->Entry == 2592 || Item->Entry == 2589) return false;

    // Match the exact fixture request from the player's slot click before dropping the reply.
    TArray<uint8> Move;
    const auto Write = [&Move](auto Value) { Move.Append(reinterpret_cast<const uint8*>(&Value), sizeof(Value)); };
    Write(Bank.GuildBankGuid);
    if (VaultOpcode == WowOpcode::CMSG_GUILD_BANK_DEPOSIT_MONEY || VaultOpcode == WowOpcode::CMSG_GUILD_BANK_WITHDRAW_MONEY)
    {
        if (Player->GetCoinage() != 10000 || !Bank.CanWithdrawGuildBankMoney() || Bank.GetGuildBankWithdrawMoney() != 140)
            return false;
        Write(uint32(123));
        return WorldSocket->InterruptLocalWorldForProbe(&Move, VaultOpcode);
    }
    if (VaultOpcode != WowOpcode::CMSG_GUILD_BANK_SWAP_ITEMS) return false;
    Write(uint8(0)); // BankOnly
    Write(uint8(0)); // Supplies
    Write(uint8(13));
    Write(uint32(2592));
    Write(uint8(1)); // AutoStore
    Write(int32(7));
    Write(uint8(1)); // To character
    Write(int32(0)); // Entire stack
    return WorldSocket->InterruptLocalWorldForProbe(&Move, VaultOpcode);
}
#endif

void UWowConnectionManager::OnWorldCharacterList(const TArray<FWowCharacterInfo>& Characters)
{
    UE_LOG(LogWowNet, Log, TEXT("Received %d characters from world server"), Characters.Num());
    CachedCharacters = Characters;
    LoginRejection.Reset();
    SetState(EWowSessionState::WorldHaveCharList);
    OnCharacterList.Broadcast(Characters);
}

void UWowConnectionManager::RequestCharacterList()
{
    UE_LOG(LogWowNet, Log, TEXT("Requesting character list"));

    const auto Socket = WorldSocket;
    if (!Socket)
    {
        UE_LOG(LogWowNet, Error, TEXT("No world socket connection"));
        OnError.Broadcast(TEXT("Not connected to world server"));
        return;
    }

    SetState(EWowSessionState::WorldRequestingCharList);
    if (WorldSocket == Socket && State == EWowSessionState::WorldRequestingCharList)
        Socket->SendCharEnum();
}

void UWowConnectionManager::EnterWorld(int64 G)
{
    UE_LOG(LogWowNet, Log, TEXT("Enter world: GUID %llu"), G);

    if (!WorldSocket.IsValid())
    {
        UE_LOG(LogWowNet, Error, TEXT("No world socket connection"));
        OnError.Broadcast(TEXT("Not connected to world server"));
        return;
    }

    PacketHandler.ResetCinematic();
    PacketHandler.EntityManager.LocalPlayerGuid = static_cast<uint64>(G);
    PacketHandler.ResetLocalSheathRequest();
    PacketHandler.ResetLocalStandState();
    PacketHandler.Barber = {};
    PacketHandler.CompletedQuests.Reset();
    PacketHandler.QuestLog.Reset();
    PacketHandler.ResetTotems();
    PacketHandler.ResetItemText();
    PacketHandler.ResetSocketGems();
    PacketHandler.ResetChatComplaintState();
    PacketHandler.ResetRealmClock();
    PacketHandler.ResetServerMotd();
    PacketHandler.ResetMirrorTimers();
    PacketHandler.ResetThreatState();
    PacketHandler.ResetSpellModifiers();
    for(const auto& Character:CachedCharacters) if(Character.Guid==G) PacketHandler.PlayerNameCache.Add(uint64(G),Character.Name);

    AwaitWorldEntry();
    WorldSocket->SendPlayerLogin(G);
}

void UWowConnectionManager::AwaitWorldEntry()
{
    PacketHandler.ResetQuestResetTimer();
    LoginRejection.Reset();
    if (LoginRejectedHandle.IsValid()) PacketHandler.OnLoginRejected.Remove(LoginRejectedHandle);
    LoginRejectedHandle = PacketHandler.OnLoginRejected.AddWeakLambda(this, [this](uint8 Reason)
    {
        if (State != EWowSessionState::WorldEnteringWorld) return;
        // A character rejection leaves the authenticated world socket and roster valid.
        LoginRejection = Reason;
        PacketHandler.ResetCinematic();
        PacketHandler.EntityManager.LocalPlayerGuid = 0;
        PacketHandler.OnLoginVerifyWorld.Remove(EnterWorldHandle);
        EnterWorldHandle.Reset();
        SetState(EWowSessionState::WorldHaveCharList);
    });
    if(EnterWorldHandle.IsValid()) PacketHandler.OnLoginVerifyWorld.Remove(EnterWorldHandle);
    EnterWorldHandle=PacketHandler.OnLoginVerifyWorld.AddWeakLambda(this, [this](uint32 MapId, float X, float Y, float Z, float Orientation)
    {
        if (State != EWowSessionState::WorldEnteringWorld) return;
        PacketHandler.OnLoginRejected.Remove(LoginRejectedHandle);
        LoginRejectedHandle.Reset();
        UE_LOG(LogWowNet, Log, TEXT("Entered world: map=%d pos=(%.1f, %.1f, %.1f) orient=%.2f"), MapId, X, Y, Z, Orientation);
        SetState(EWowSessionState::WorldInGame);
        if (State == EWowSessionState::WorldInGame)
        {
            PacketHandler.StartQuestResetTimer(FPlatformTime::Seconds());
            PacketHandler.QueryCalendarPending();
        }
    });

    SetState(EWowSessionState::WorldEnteringWorld);
}

void UWowConnectionManager::CreateCharacter(const FString& Name, uint8 Race, uint8 Class, uint8 Gender,
    uint8 Skin, uint8 Face, uint8 HairStyle, uint8 HairColor, uint8 FacialHair)
{
    if (bCharacterCreatePending) return;
    if (!WorldSocket.IsValid() || State!=EWowSessionState::WorldHaveCharList)
    {
        OnError.Broadcast(TEXT("Not connected to world server"));
        return;
    }

    bCharacterCreatePending=true; ++CharacterCreateSendCount;
    WorldSocket->SendCharCreate(Name, Race, Class, Gender, Skin, Face, HairStyle, HairColor, FacialHair);
}

void UWowConnectionManager::DeleteCharacter(int64 Guid)
{
    if (!WorldSocket.IsValid())
    {
        OnError.Broadcast(TEXT("Not connected to world server"));
        return;
    }

    WorldSocket->SendCharDelete(static_cast<uint64>(Guid));
}

void UWowConnectionManager::SendMovement(int32 Opcode, const FVector& Position, float Orientation, int32 MoveFlags)
{
    FWowMovementInfo Move;
    Move.Position=Position; Move.Orientation=Orientation; Move.MoveFlags=uint32(MoveFlags);
    SendMovementInfo(Opcode,Move);
}

bool UWowConnectionManager::RequestLogout(EWowLogoutMode Mode)
{
    const auto Socket = WorldSocket;
    if (!Socket || !Socket->bRunning.Load() || State != EWowSessionState::WorldInGame
        || LogoutPhase != ELogoutPhase::Idle || bExitGameRequested)
        return false;

    // Clearing an item binding can run Lua before the request is queued.
    LogoutMode = Mode;
    LogoutPhase = ELogoutPhase::PreparingRequest;
    ClearPendingItemBinding();
    if (WorldSocket != Socket || State != EWowSessionState::WorldInGame || LogoutPhase != ELogoutPhase::PreparingRequest)
        return false;
    if (!Socket->bRunning.Load())
    {
        ResetLogout();
        return false;
    }
    LogoutPhase = ELogoutPhase::AwaitingResponse;
    Socket->SendPacket(WowOpcode::CMSG_LOGOUT_REQUEST, {});
    return true;
}

void UWowConnectionManager::CancelLogout()
{
    if (!WorldSocket || !WorldSocket->bRunning.Load() || State != EWowSessionState::WorldInGame)
        return;
    if (LogoutPhase != ELogoutPhase::AwaitingResponse && LogoutPhase != ELogoutPhase::Countdown)
        return;

    LogoutPhase = ELogoutPhase::Cancelling;
    WorldSocket->SendPacket(WowOpcode::CMSG_LOGOUT_CANCEL, {});
}

void UWowConnectionManager::ForceQuit()
{
    if (LogoutPhase != ELogoutPhase::Completing)
        RequestExitGame(false);
}

void UWowConnectionManager::RequestExitGame(bool bWorldLogoutCompleted)
{
    if (bExitGameRequested)
        return;
    bExitGameRequested = true;
    LogoutPhase = ELogoutPhase::Completing;
    OnExitGame.Broadcast(bWorldLogoutCompleted);
}

void UWowConnectionManager::ResetLogout()
{
    LogoutPhase = ELogoutPhase::Idle;
    LogoutMode = EWowLogoutMode::CharacterList;
}

bool UWowConnectionManager::HandleLogoutPacket(uint16 Opcode, const TArray<uint8>& Data)
{
    if (Opcode != WowOpcode::SMSG_LOGOUT_RESPONSE && Opcode != WowOpcode::SMSG_LOGOUT_CANCEL_ACK
        && Opcode != WowOpcode::SMSG_LOGOUT_COMPLETE)
        return false;

    const auto Socket = WorldSocket;
    if (!Socket || State != EWowSessionState::WorldInGame)
        return true;

    if (Opcode == WowOpcode::SMSG_LOGOUT_RESPONSE)
    {
        if (LogoutPhase != ELogoutPhase::AwaitingResponse || Data.Num() != 5 || Data[4] > 1)
            return true;
        FPacketReader Reader(Data);
        const uint32 Reason = Reader.ReadU32();
        const bool bInstant = Reader.ReadU8() != 0;
        const EWowLogoutMode Mode = LogoutMode;
        if (Reason != 0)
            ResetLogout();
        else
            LogoutPhase = bInstant ? ELogoutPhase::AwaitingComplete : ELogoutPhase::Countdown;
        UE_LOG(LogWowNet, Log, TEXT("Logout response: reason=%u instant=%u"), Reason, uint32(bInstant));
        OnLogoutResponse.Broadcast(Mode, Reason, bInstant);
        return true;
    }

    if (Opcode == WowOpcode::SMSG_LOGOUT_CANCEL_ACK)
    {
        if (LogoutPhase != ELogoutPhase::Cancelling || !Data.IsEmpty())
            return true;
        // The stock popup can call CancelLogout again when LOGOUT_CANCEL hides it.
        OnLogoutCancelAcknowledged.Broadcast();
        if (WorldSocket == Socket && State == EWowSessionState::WorldInGame && LogoutPhase == ELogoutPhase::Cancelling)
            ResetLogout();
        return true;
    }

    if (!Data.IsEmpty() || LogoutPhase == ELogoutPhase::Completing)
        return true;
    // The server can finish before the pending cancel reaches it.
    const EWowLogoutMode Mode = LogoutMode;
    LogoutPhase = ELogoutPhase::Completing;
    const auto IsCurrent = [&]
    {
        return WorldSocket == Socket && State == EWowSessionState::WorldInGame && LogoutPhase == ELogoutPhase::Completing;
    };
    PacketHandler.ClearCharacterAccountTimes();
    PacketHandler.ResetCinematic();
    PacketHandler.LearnedDanceMoves = 0;
    PacketHandler.ResetChatComplaintState();
    PacketHandler.ResetRealmClock();
    if (!IsCurrent())
        return true;
    PacketHandler.ResetMirrorTimers();
    if (!IsCurrent())
        return true;
    OnLogoutComplete.Broadcast();
    if (!IsCurrent())
        return true;
    if (Mode == EWowLogoutMode::ExitGame)
    {
        RequestExitGame(true);
        return true;
    }

    TArray<uint64> Guids;
    PacketHandler.EntityManager.GetAll().GetKeys(Guids);
    for (uint64 Guid : Guids)
    {
        if (!IsCurrent())
            return true;
        PacketHandler.EntityManager.Remove(Guid);
    }
    if (IsCurrent())
    {
        ResetCharacterState();
        if (IsCurrent())
            RequestCharacterList();
    }
    return true;
}

TArray<uint8> UWowConnectionManager::BuildChatPacket(const FString& Message,int32 Type,const FString& Target,int32 Language)
{
    TArray<uint8> Data;
    const uint32 ChatType=Type,Lang=Language;
    Data.Append(reinterpret_cast<const uint8*>(&ChatType),4); Data.Append(reinterpret_cast<const uint8*>(&Lang),4);
    const auto AppendString=[&Data](const FString& Text,int32 Limit)
    {
        FTCHARToUTF8 Utf8(*Text); int32 Length=FMath::Min(Utf8.Length(),Limit);
        // Do not split a UTF-8 code point at the protocol byte limit.
        while(Length<Utf8.Length() && Length>0 && (uint8(Utf8.Get()[Length])&0xc0)==0x80) --Length;
        Data.Append(reinterpret_cast<const uint8*>(Utf8.Get()),Length); Data.Add(0);
    };
    if(Type==7 || Type==17) AppendString(Target,255);
    AppendString(Message,255); return Data;
}

void UWowConnectionManager::SendChatMessage(const FString& Message,int32 Type,const FString& Target,int32 Language)
{
    const bool bPresence = Type == ChatTypeAFK || Type == ChatTypeDND;
    if (!WorldSocket || State != EWowSessionState::WorldInGame ||
        (Message.IsEmpty() && !bPresence) || ((Type == 7 || Type == 17) && Target.IsEmpty())) return;
    if (Type == ChatTypeAFK) Language = 0; // 12340 uses LANG_UNIVERSAL for AFK.
    FString Recipient=Target;
    if(Type==17)
    {
        const auto* Channel=PacketHandler.FindChannel(Target);
        if(!Channel && Target.IsNumeric()) Channel=PacketHandler.Channels.FindByPredicate([&](const FWowChannel& Row){return Row.Number==FCString::Atoi(*Target);});
        if(!Channel || Channel->Leaving) return;
        Recipient=Channel->Name;
    }
    WorldSocket->SendPacket(WowOpcode::CMSG_MESSAGECHAT,BuildChatPacket(Message,Type,Recipient,Language));
    if (bPresence)
    {
        UE_LOG(LogWowNet, Log, TEXT("Sent chat status (type=%d language=%d)"), Type, Language);
    }
    else
    {
        UE_LOG(LogWowNet, Log, TEXT("Sent chat (type=%d language=%d target=%s): %s"), Type,Language,*Recipient,*Message);
    }
}

void UWowConnectionManager::SendSetSelection(int64 InTargetGuid)
{
    SetSelectionAndUpdateMelee(InTargetGuid);
}

void UWowConnectionManager::ForgetSelectionHistory(uint64 Guid)
{
    if (SelectionHistory.Previous == Guid) SelectionHistory.Previous = 0;
    if (SelectionHistory.LastEnemy == Guid) SelectionHistory.LastEnemy = 0;
    if (SelectionHistory.LastFriend == Guid) SelectionHistory.LastFriend = 0;
}

bool UWowConnectionManager::SetSelectionAndUpdateMelee(int64 InTargetGuid)
{
    const bool bTargetChanged = TargetGuid != InTargetGuid;
    if (bTargetChanged)
    {
        SelectionHistory.Previous = uint64(TargetGuid);
        if (InTargetGuid && ClassifySelection.IsBound())
        {
            switch (ClassifySelection.Execute(uint64(InTargetGuid)))
            {
            case ESelectionRelation::Enemy: SelectionHistory.LastEnemy = uint64(InTargetGuid); break;
            case ESelectionRelation::Friend: SelectionHistory.LastFriend = uint64(InTargetGuid); break;
            case ESelectionRelation::None: break;
            }
        }
    }
    TargetGuid = InTargetGuid;
    if (bTargetChanged)
    {
        PacketHandler.CancelExpectedGossipMenu();
        InvalidateDeferredItemContext();
    }
    if (!WorldSocket.IsValid()) return false;

    const bool bUpdateAttack = bTargetChanged && State == EWowSessionState::WorldInGame;
    const bool bWasInMelee = bUpdateAttack && (PacketHandler.LocalMeleeAttacking || PacketHandler.HasPendingAttackCast);
    if (bWasInMelee)
    {
        SendAttackStop();
    }

    TArray<uint8> Data;
    Data.SetNumUninitialized(8);
    uint64 G = static_cast<uint64>(InTargetGuid);
    FMemory::Memcpy(Data.GetData(), &G, 8);

    WorldSocket->SendPacket(WowOpcode::CMSG_SET_SELECTION, Data);
    if (bUpdateAttack && (!G || bStopAutoAttackOnTargetChange))
        CancelAutoRepeat();
    const bool bRestarted = bWasInMelee && G && !bStopAutoAttackOnTargetChange &&
        CanContinueMeleeOnTarget.IsBound() && CanContinueMeleeOnTarget.Execute(G);
    if (bRestarted)
    {
        // The server acknowledges the previous stop before starting this swing.
        // A selection change does not create an explicit cast request for a macro.
        WorldSocket->SendPacket(WowOpcode::CMSG_ATTACKSWING, Data);
    }
    UE_LOG(LogWowNet, Log, TEXT("Set target: GUID %lld"), InTargetGuid);
    return bRestarted;
}

namespace
{
const FWowPacketHandler::FCast* ActiveSpellForStop(const FWowPacketHandler& H)
{
    const auto* Cast = H.Casts.Find(H.EntityManager.LocalPlayerGuid);
    if (!Cast || !Cast->Spell || Cast->Ends <= FPlatformTime::Seconds()) return nullptr;
    // Auto Shot and Shoot wind-ups use the repeat request, even if a
    // SPELL_START is still present when the player presses Escape again.
    if (Cast->Spell == H.LocalAutoRepeatSpell || Cast->Spell == 75 || Cast->Spell == 5019) return nullptr;
    const auto* Spell = FDbcStore::Get().Spells().GetById(Cast->Spell);
    return Spell && (Spell->AttributesEx2 & 0x20) ? nullptr : Cast;
}
}

bool UWowConnectionManager::HasSpellToStop() const
{
    const auto& H = PacketHandler;
    if (!WorldSocket.IsValid() || State != EWowSessionState::WorldInGame || !H.EntityManager.LocalPlayerGuid)
        return false;
    const auto* Player = H.EntityManager.GetLocalPlayer();
    if (Player && Player->GetField64(UnitField::CHARMEDBY)) return false;
    return H.LocalAutoRepeatSpell || ActiveSpellForStop(H);
}

bool UWowConnectionManager::StopCasting()
{
    if (!HasSpellToStop()) return false;
    auto& H = PacketHandler;
    if (const auto* Cast = ActiveSpellForStop(H))
    {
        TArray<uint8> Data;
        if (!Cast->Channel) Data.Add(Cast->Counter);
        Data.Append(reinterpret_cast<const uint8*>(&Cast->Spell), sizeof(Cast->Spell));
        // AzerothCore directs CANCEL_CHANNELLING to the current mover.
        // Remove the owner's aura instead while controlling a pet.
        const uint64 Mover = H.GetActiveMover();
        const bool bOtherMover = Mover && Mover != H.EntityManager.LocalPlayerGuid;
        const uint16 Opcode = !Cast->Channel ? WowOpcode::CMSG_CANCEL_CAST :
            (bOtherMover ? WowOpcode::CMSG_CANCEL_AURA : WowOpcode::CMSG_CANCEL_CHANNELLING);
        WorldSocket->SendPacket(Opcode, Data);
        return true;
    }
    return CancelAutoRepeat();
}

bool UWowConnectionManager::CancelAutoRepeat()
{
    if (!WorldSocket.IsValid() || State != EWowSessionState::WorldInGame || !PacketHandler.LocalAutoRepeatSpell) return false;
    WorldSocket->SendPacket(WowOpcode::CMSG_CANCEL_AUTO_REPEAT_SPELL);
    PacketHandler.SetLocalAutoRepeatSpell(0);
    return true;
}

void UWowConnectionManager::RequestUnstuck()
{
    if (!WorldSocket.IsValid() || State != EWowSessionState::WorldInGame ||
        !PacketHandler.EntityManager.GetLocalPlayer()) return;

    constexpr uint32 UnstuckEffect = 84;
    const auto& Spells = FDbcStore::Get().Spells();
    // The Wrath spellbook remembers the last learned spell with this first effect.
    for (int32 Index = PacketHandler.SpellLearnOrder.Num() - 1; Index >= 0; --Index)
    {
        const uint32 SpellId = PacketHandler.SpellLearnOrder[Index];
        const auto* Spell = Spells.GetById(SpellId);
        if (!Spell || Spell->Effect[0] != UnstuckEffect || !PacketHandler.KnownSpells.Contains(SpellId))
            continue;

        // Zero in SendCastSpell would resolve the current selection.
        SendSpellCastWithTarget(SpellId, 0, 0);
        return;
    }
}

void UWowConnectionManager::SendCastSpell(int32 SpellId, int64 InTargetGuid)
{
    if (!WorldSocket.IsValid() || State != EWowSessionState::WorldInGame) return;

    if (OnOpenTradeSkill.IsBound() && OnOpenTradeSkill.Execute(uint32(SpellId))) return;

    if (PendingPetGroundSpell) CancelGroundSpell();
    CancelFriendlySpell();
    // Most UI callers pass 0 to mean "use the current selection".
    if(const auto* Spell=FDbcStore::Get().Spells().GetById(SpellId); Spell && (Spell->Targets&0x40))
    {PendingGroundSpell=SpellId; PendingVehicleGroundSlot=INDEX_NONE; PendingVehicleGroundCaster=0; OnCursorChanged.Broadcast(); return;}
    if(BeginItemSpell(uint32(SpellId))) return;
    uint64 ResolvedTargetGuid = InTargetGuid ? uint64(InTargetGuid) : uint64(TargetGuid);

    // Auto Attack (spell 6603) is not cast via CMSG_CAST_SPELL in 3.3.5.
    // Route it through the melee swing opcode so Blizzard action buttons can start combat.
    if (SpellId == 6603)
    {
        if (ResolvedTargetGuid == 0)
        {
            UE_LOG(LogWowNet, Warning, TEXT("SendCastSpell: ignoring auto-attack without a valid target"));
            return;
        }

        SendAttackSwing(static_cast<int64>(ResolvedTargetGuid));
        UE_LOG(LogWowNet, Log, TEXT("SendCastSpell: routed auto-attack spell %d to AttackSwing on target %llu"),
            SpellId, ResolvedTargetGuid);
        return;
    }

    if (!InTargetGuid && ResolveFriendlySpellTarget.IsBound())
    {
        const auto FriendlyTarget = ResolveFriendlySpellTarget.Execute(uint32(SpellId), ResolvedTargetGuid, bAutoSelfCast);
        if (FriendlyTarget.IsSet())
        {
            ResolvedTargetGuid = FriendlyTarget.GetValue();
            if (!ResolvedTargetGuid)
            {
                // A spell targets one kind of object at a time. In particular,
                // the world click handler checks a ground reticle before units.
                CancelGroundSpell();
                CancelGlyphUse();
                CancelItemSpell();
                PendingFriendlySpell = uint32(SpellId);
                OnCursorChanged.Broadcast();
                return;
            }
        }
    }

    SendSpellCastWithTarget(static_cast<uint32>(SpellId), ResolvedTargetGuid ? 0x0002 : 0, ResolvedTargetGuid);
}

bool UWowConnectionManager::CanTargetFriendlySpell(uint64 Guid) const
{
    if (!PendingFriendlySpell || !Guid || !ResolveFriendlySpellTarget.IsBound()) return false;
    const auto Resolved = ResolveFriendlySpellTarget.Execute(PendingFriendlySpell, Guid, false);
    return Resolved.IsSet() && Resolved.GetValue() == Guid;
}

bool UWowConnectionManager::TargetFriendlySpell(uint64 Guid)
{
    if (!WorldSocket.IsValid() || State != EWowSessionState::WorldInGame || !CanTargetFriendlySpell(Guid)) return false;
    const uint32 Spell = PendingFriendlySpell;
    CancelFriendlySpell();
    SendSpellCastWithTarget(Spell, 0x0002, Guid);
    return true;
}

void UWowConnectionManager::CancelFriendlySpell()
{
    if (!PendingFriendlySpell) return;
    PendingFriendlySpell = 0;
    OnCursorChanged.Broadcast();
}

void UWowConnectionManager::SendGameObjectOpenLock(uint32 SpellId, uint64 GameObjectGuid)
{
    if (!WorldSocket.IsValid() || State != EWowSessionState::WorldInGame || !SpellId || !GameObjectGuid) return;
    constexpr uint32 GameObjectTarget = 0x0800;
    SendSpellCastWithTarget(SpellId, GameObjectTarget, GameObjectGuid);
}

TOptional<uint8> UWowConnectionManager::SendTradeSkillCast(uint32 SpellId)
{
    if (!WorldSocket.IsValid() || State != EWowSessionState::WorldInGame
        || !PacketHandler.KnownSpells.Contains(SpellId)) return {};
    return SendSpellCastWithTarget(SpellId, 0, 0);
}

uint8 UWowConnectionManager::SendSpellCastWithTarget(uint32 Spell, uint32 TargetMask, uint64 TGuid)
{
    TArray<uint8> Data;
    Data.Reserve(32);

    // castCount (uint8) — increments per cast, wraps at 255
    const uint8 CastCounter=NextSpellCastCount++;
    Data.Add(CastCounter);

    // spellId (uint32)
    Data.Append(reinterpret_cast<const uint8*>(&Spell), 4);

    // castFlags (uint8) — 0 for normal cast
    uint8 CastFlags = 0;
    Data.Add(CastFlags);

    Data.Append(reinterpret_cast<const uint8*>(&TargetMask), 4);

    // Both unit and game object spell targets use a packed GUID.
    if (TGuid != 0)
    {
        uint8 GuidMask = 0;
        uint8 GuidBytes[8];
        int32 GuidByteCount = 0;
        for (int32 i = 0; i < 8; ++i)
        {
            uint8 Byte = static_cast<uint8>((TGuid >> (i * 8)) & 0xFF);
            if (Byte != 0)
            {
                GuidMask |= (1 << i);
                GuidBytes[GuidByteCount++] = Byte;
            }
        }
        Data.Add(GuidMask);
        Data.Append(GuidBytes, GuidByteCount);
    }

    PacketHandler.CastFailures.Remove(PacketHandler.EntityManager.LocalPlayerGuid); PacketHandler.LocalCastRequests.Add(CastCounter,Spell); OnLocalCastSent.ExecuteIfBound(Spell,CastCounter);
    WorldSocket->SendPacket(WowOpcode::CMSG_CAST_SPELL, Data);
    PacketHandler.TrackLocalSpellCooldownRequest(CastCounter, Spell);
    UE_LOG(LogWowNet, Log, TEXT("Cast spell %u on target %llu mask=0x%04x castCount=%u"), Spell, TGuid, TargetMask, CastCounter);
    return CastCounter;
}

uint64 UWowConnectionManager::GetPendingGroundSpellCasterGuid() const
{
    if (!PendingGroundSpell || State != EWowSessionState::WorldInGame) return 0;
    if (PendingPetGroundSpell)
    {
        const uint64 Caster = PendingPetGroundSpell->Caster;
        return PacketHandler.CanTargetPetGroundSpell(Caster, PendingGroundSpell) ? Caster : 0;
    }
    if (PendingVehicleGroundSlot != INDEX_NONE)
    {
        const auto* Action = PacketHandler.GetControlledVehicleActionSlot(PendingVehicleGroundSlot);
        return Action && Action->ActionId == PendingGroundSpell && PendingVehicleGroundCaster == PacketHandler.PetActionBar.PetGuid
            ? PendingVehicleGroundCaster : 0;
    }
    const auto* Player = PacketHandler.EntityManager.GetLocalPlayer();
    return Player && !Player->IsDead() ? Player->Guid : 0;
}

void UWowConnectionManager::CancelGroundSpell()
{
    if (!PendingGroundSpell) return;
    PendingGroundSpell = 0;
    PendingVehicleGroundSlot = INDEX_NONE;
    PendingVehicleGroundCaster = 0;
    PendingPetGroundSpell.Reset();
    OnCursorChanged.Broadcast();
}

bool UWowConnectionManager::PlaceGroundSpell(const FVector& Position)
{
    if (!PendingGroundSpell || State != EWowSessionState::WorldInGame || Position.ContainsNaN() || Position.GetAbsMax() > 32000) return false;
    if (PendingPetGroundSpell)
    {
        const auto Pending = PendingPetGroundSpell.GetValue();
        if (!PacketHandler.CanTargetPetGroundSpell(Pending.Caster, PendingGroundSpell))
        {
            CancelGroundSpell();
            return false;
        }
        const bool bSent = PacketHandler.RequestPetGroundCast(Pending.Caster, PendingGroundSpell,
            NextSpellCastCount++, Pending.Target, Position);
        if (bSent) CancelGroundSpell();
        return bSent;
    }
    if (!WorldSocket.IsValid()) return false;
    if (PendingVehicleGroundSlot != INDEX_NONE)
    {
        const int32 Index = PendingVehicleGroundSlot;
        const auto* Action = PacketHandler.GetControlledVehicleActionSlot(Index);
        if (!Action || Action->ActionId != PendingGroundSpell || PendingVehicleGroundCaster != PacketHandler.PetActionBar.PetGuid)
        {
            CancelGroundSpell();
            return false;
        }
        const bool bSent = PacketHandler.RequestControlledVehicleCast(Index, NextSpellCastCount++, uint64(GetTargetGuid()), &Position);
        if (bSent) CancelGroundSpell();
        return bSent;
    }
    const auto* Player=PacketHandler.EntityManager.GetLocalPlayer(); if(!Player || FVector::DistSquared(Player->Movement.Position,Position)>10000) return false;
    const uint32 Spell=PendingGroundSpell; const uint8 Counter=NextSpellCastCount++; TArray<uint8> Data; Data.Add(Counter);
    const auto Append=[&](auto V){Data.Append(reinterpret_cast<const uint8*>(&V),sizeof(V));};
    Append(Spell); Data.Add(0); Append(uint32(0x40)); Data.Add(0); Append(float(Position.X)); Append(float(Position.Y)); Append(float(Position.Z));
    CancelGroundSpell(); PacketHandler.CastFailures.Remove(Player->Guid); PacketHandler.LocalCastRequests.Add(Counter,Spell); OnLocalCastSent.ExecuteIfBound(Spell,Counter);
    WorldSocket->SendPacket(WowOpcode::CMSG_CAST_SPELL,Data);
    PacketHandler.TrackLocalSpellCooldownRequest(Counter, Spell);
    return true;
}

void UWowConnectionManager::SendSetActionButton(int32 SlotIndex, uint32 ActionId, uint8 ActionType)
{
    if (!WorldSocket.IsValid() || State != EWowSessionState::WorldInGame || PacketHandler.bActionButtonsPending) return;
    if (SlotIndex < 0 || SlotIndex >= 144) return;

    TArray<uint8> Data;
    Data.Reserve(5);

    const uint8 Button = static_cast<uint8>(SlotIndex);
    const uint32 PackedAction = (ActionId & 0x00FFFFFFu) | (uint32(ActionType) << 24);

    Data.Add(Button);
    Data.Append(reinterpret_cast<const uint8*>(&PackedAction), sizeof(PackedAction));

    WorldSocket->SendPacket(WowOpcode::CMSG_SET_ACTION_BUTTON, Data);
    UE_LOG(LogWowNet, Log, TEXT("Set action button %d -> action=%u type=%u"), SlotIndex, ActionId, ActionType);
}

void UWowConnectionManager::SendClearActionButton(int32 SlotIndex)
{
    if (!WorldSocket.IsValid() || State != EWowSessionState::WorldInGame || PacketHandler.bActionButtonsPending) return;
    if (SlotIndex < 0 || SlotIndex >= 144) return;

    TArray<uint8> Data;
    Data.Reserve(5);

    const uint8 Button = static_cast<uint8>(SlotIndex);
    const uint32 PackedAction = 0;

    Data.Add(Button);
    Data.Append(reinterpret_cast<const uint8*>(&PackedAction), sizeof(PackedAction));

    WorldSocket->SendPacket(WowOpcode::CMSG_SET_ACTION_BUTTON, Data);
    UE_LOG(LogWowNet, Log, TEXT("Cleared action button %d"), SlotIndex);
}

void UWowConnectionManager::PickupSpellCursor(int32 SpellId, const FString& BookType)
{
    RepairCursor=false; CursorPayload=FCursorPayloadState();
    CursorPayload.Type = ECursorPayloadType::Spell;
    CursorPayload.PrimaryId = SpellId;
    CursorPayload.Detail = BookType;
    CursorPayload.ActionType = ACTION_BUTTON_TYPE_SPELL;
    OnCursorChanged.Broadcast();
}

void UWowConnectionManager::PickupMacroCursor(uint32 Id)
{
    if(!Id || Id>=0x1000000u) return;
    RepairCursor=false;
    CursorPayload=FCursorPayloadState(); CursorPayload.Type=ECursorPayloadType::Action;
    CursorPayload.PrimaryId=Id; CursorPayload.ActionType=0x40;
    OnCursorChanged.Broadcast();
}

void UWowConnectionManager::PickupEquipmentSetCursor(uint32 Index)
{
    const auto* Set = PacketHandler.FindEquipmentSet(Index);
    if (!Set || !Set->Guid) return;
    RepairCursor = false;
    CursorPayload = FCursorPayloadState();
    CursorPayload.Type = ECursorPayloadType::Action;
    CursorPayload.PrimaryId = Index;
    CursorPayload.ActionType = FWowEquipmentSet::ActionType;
    OnCursorChanged.Broadcast();
}

void UWowConnectionManager::RemoveEquipmentSetActions(uint32 Index)
{
    const uint32 Action = (uint32(FWowEquipmentSet::ActionType) << 24) | Index;
    bool bChanged = false;
    for (int32 Slot = 0; Slot < PacketHandler.ActionButtons.Num(); ++Slot)
    {
        if (PacketHandler.ActionButtons[Slot] != Action) continue;
        SetActionSlotData(Slot, 0);
        bChanged = true;
    }
    if (CursorPayload.Type == ECursorPayloadType::Action && CursorPayload.ActionType == FWowEquipmentSet::ActionType
        && uint32(CursorPayload.PrimaryId) == Index) ClearCursorPayload();
    if (bChanged) BroadcastActionButtonsChanged();
}

void UWowConnectionManager::HoldActionCursor(uint32 PackedAction)
{
    RepairCursor = false;
    CursorPayload = FCursorPayloadState();
    if (!PackedAction) return;

    CursorPayload.PrimaryId = static_cast<int32>(PackedAction & 0x00FFFFFFu);
    CursorPayload.ActionType = static_cast<uint8>(PackedAction >> 24);
    if (CursorPayload.ActionType == ACTION_BUTTON_TYPE_SPELL)
    {
        CursorPayload.Type = ECursorPayloadType::Spell;
        CursorPayload.Detail = TEXT("spell");
    }
    else
    {
        CursorPayload.Type = ECursorPayloadType::Action;
    }
}

void UWowConnectionManager::PickupActionCursor(int32 SlotIndex)
{
    if (PacketHandler.bActionButtonsPending || !IsEditablePlayerActionSlot(SlotIndex)) return;
    if (CursorPayload.Type == ECursorPayloadType::Spell || CursorPayload.Type == ECursorPayloadType::Action || HasCursorItemPayload())
    {
        PlaceCursorIntoActionSlot(SlotIndex);
        return;
    }

    if (!PacketHandler.ActionButtons.IsValidIndex(SlotIndex)) return;
    const uint32 PackedAction = PacketHandler.ActionButtons[SlotIndex];
    if (!PackedAction) return;

    HoldActionCursor(PackedAction);
    SetActionSlotData(SlotIndex, 0);
    OnCursorChanged.Broadcast();
    BroadcastActionButtonsChanged();
}

void UWowConnectionManager::PickupVirtualItemCursor(uint32 ItemId, const FString& ItemLink)
{
    CancelGlyphUse();
    CancelItemSpell();
    CancelGroundSpell();
    CancelFriendlySpell();
    HoldActionCursor(ItemId && ItemId <= 0x00FFFFFFu ? ItemId | (uint32(ACTION_BUTTON_TYPE_ITEM) << 24) : 0);
    CursorPayload.Detail = ItemLink;
    OnCursorChanged.Broadcast();
}

void UWowConnectionManager::PickupBagItemCursor(uint8 SourceBag, uint8 SourceSlot, int32 ItemId, const FString& ItemLink, uint32 SplitCount)
{
    const auto* Item=ResolveCursorSource(SourceBag,SourceSlot);
    if(!Item || IsItemInOutgoingMail(Item->Guid) || IsItemInTrade(Item->Guid) || Item->Entry!=uint32(ItemId) || Item->GetStackCount()<=0 || SplitCount>=uint32(Item->GetStackCount())) return;
    ClearPendingCursorTradeOffer();
    CancelGlyphUse(); CancelItemSpell(); CursorPayload=FCursorPayloadState(); CursorPayload.SourceItemGuid=Item->Guid;
    CursorPayload.Type = ECursorPayloadType::Item;
    CursorPayload.PrimaryId = ItemId;
    CursorPayload.Detail = ItemLink;
    CursorPayload.SourceBag = SourceBag;
    CursorPayload.SourceSlot = SourceSlot;
    CursorPayload.SourceInventorySlot = 0;
    CursorPayload.bFromInventorySlot = false;
    CursorPayload.ActionType = 0;
    CursorPayload.SplitCount = SplitCount;
    OnCursorChanged.Broadcast();
}

void UWowConnectionManager::PickupInventoryItemCursor(uint8 InventorySlot, int32 ItemId, const FString& ItemLink)
{
    const auto* Item=InventorySlot<23?ResolveCursorSource(255,InventorySlot):nullptr;
    if(!Item || IsItemInOutgoingMail(Item->Guid) || IsItemInTrade(Item->Guid) || Item->Entry!=uint32(ItemId) || Item->GetStackCount()<=0) return;
    ClearPendingCursorTradeOffer();
    CancelGlyphUse(); CancelItemSpell(); CursorPayload=FCursorPayloadState(); CursorPayload.SourceItemGuid=Item->Guid;
    CursorPayload.Type = ECursorPayloadType::Item;
    CursorPayload.PrimaryId = ItemId;
    CursorPayload.Detail = ItemLink;
    CursorPayload.SourceBag = 255;
    CursorPayload.SourceSlot = InventorySlot;
    CursorPayload.SourceInventorySlot = InventorySlot;
    CursorPayload.bFromInventorySlot = true;
    CursorPayload.ActionType = 0;
    CursorPayload.SplitCount = 0;
    OnCursorChanged.Broadcast();
}

void UWowConnectionManager::ClearPendingCursorTradeOffer()
{
    PacketHandler.CurrentTrade.CursorItemOnOpen = 0;
    PacketHandler.CurrentTrade.CursorCountOnOpen = 0;
}

void UWowConnectionManager::ClearCursorPayload()
{
    ClearPendingCursorTradeOffer();
    CursorPayload = FCursorPayloadState();
    OnCursorChanged.Broadcast();
}

bool UWowConnectionManager::DropActionCursor()
{
    if (!HasCursorPetActionPayload() && CursorPayload.Type != ECursorPayloadType::Action &&
        CursorPayload.Type != ECursorPayloadType::Spell) return false;

    ClearCursorPayload();
    return true;
}

bool UWowConnectionManager::HasCursorPayload() const
{
    if (HasGuildBankMoneyCursor()) return GetGuildBankCursorMoney() != 0;
    if (CursorPayload.Type == ECursorPayloadType::PetAction) return HasCursorPetActionPayload();
    return CursorPayload.Type==ECursorPayloadType::Item?HasCursorItemPayload():CursorPayload.Type==ECursorPayloadType::Merchant?HasCursorMerchantPayload():CursorPayload.Type!=ECursorPayloadType::None;
}

bool UWowConnectionManager::HasCursorSpellPayload() const
{
    return CursorPayload.Type == ECursorPayloadType::Spell;
}

bool UWowConnectionManager::HasCursorItemPayload() const
{
    return GetCursorItem()!=nullptr;
}

bool UWowConnectionManager::GetCursorInfo(FString& OutType, int32& OutId, FString& OutDetail) const
{
    if (GetCursorAmmo() || GetCursorStablePet())
    {
        OutType = GetCursorAmmo() ? TEXT("item") : TEXT("pet");
        OutId = CursorPayload.PrimaryId;
        OutDetail = CursorPayload.Detail;
        return true;
    }
    if(CursorPayload.Type==ECursorPayloadType::Money) { OutType=TEXT("money"); OutId=CursorPayload.PrimaryId; OutDetail.Empty(); return OutId>0; }
    if (HasGuildBankMoneyCursor())
    {
        OutType = TEXT("guildbankmoney");
        OutId = int32(GetGuildBankCursorMoney());
        OutDetail.Empty();
        return OutId > 0;
    }
    if(HasCursorMerchantPayload()) { OutType=TEXT("merchant"); OutId=CursorPayload.MerchantIndex+1; OutDetail.Empty(); return true; }
    if (CursorPayload.Type == ECursorPayloadType::Spell)
    {
        OutType = TEXT("spell");
        OutId = CursorPayload.PrimaryId;
        OutDetail = CursorPayload.Detail;
        return true;
    }

    if (CursorPayload.Type == ECursorPayloadType::Action)
    {
        if (CursorPayload.ActionType == FWowEquipmentSet::ActionType)
        {
            const auto* Set = PacketHandler.FindEquipmentSet(uint32(CursorPayload.PrimaryId));
            if (!Set) return false;
            OutType = TEXT("equipmentset");
            OutId = CursorPayload.PrimaryId;
            OutDetail = Set->Name;
            return true;
        }
        OutType = CursorPayload.ActionType == ACTION_BUTTON_TYPE_ITEM ? TEXT("item") : TEXT("macro");
        OutId = CursorPayload.PrimaryId;
        OutDetail = CursorPayload.Detail;
        return true;
    }

    if (CursorPayload.Type == ECursorPayloadType::Item && HasCursorItemPayload())
    {
        OutType = TEXT("item");
        OutId = CursorPayload.PrimaryId;
        OutDetail = CursorPayload.Detail;
        return true;
    }

    OutType.Empty();
    OutId = 0;
    OutDetail.Empty();
    return false;
}

uint32 UWowConnectionManager::MultiCastTotemCategory(int32 SlotIndex)
{
    if (SlotIndex < FirstMultiCastSlot || SlotIndex >= FirstMultiCastSlot + MultiCastSlotCount) return 0;
    return MultiCastTotemCategories[(SlotIndex - FirstMultiCastSlot) % UE_ARRAY_COUNT(MultiCastTotemCategories)];
}

bool UWowConnectionManager::IsMultiCastTotemForSlot(int32 SlotIndex, const FSpellDbcEntry* Spell)
{
    const uint32 Category = MultiCastTotemCategory(SlotIndex);
    return Category && Spell && !(Spell->Attributes & PassiveSpellAttribute) &&
        (Spell->AttributesEx7 & MultiCastTotemAttribute) &&
        (Spell->RequiredTotemCategories[0] == Category || Spell->RequiredTotemCategories[1] == Category);
}

bool UWowConnectionManager::SetMultiCastAction(int32 SlotIndex, uint32 SpellId)
{
    const auto* Player = PacketHandler.EntityManager.GetLocalPlayer();
    if (!Player || Player->GetClassId() != 7 || !WorldSocket.IsValid() || State != EWowSessionState::WorldInGame ||
        PacketHandler.bActionButtonsPending || !PacketHandler.bHasActionButtonSnapshot ||
        !MultiCastTotemCategory(SlotIndex) || !PacketHandler.ActionButtons.IsValidIndex(SlotIndex)) return false;
    if (SpellId && (!PacketHandler.KnownSpells.Contains(SpellId) ||
        !IsMultiCastTotemForSlot(SlotIndex, FDbcStore::Get().Spells().GetById(SpellId)))) return false;
    if (PacketHandler.ActionButtons[SlotIndex] != SpellId)
    {
        SetActionSlotData(SlotIndex, SpellId);
        BroadcastActionButtonsChanged();
    }
    return true;
}

bool UWowConnectionManager::FillEmptyMultiCastActions(int32 Element, uint32 SpellId)
{
    const int32 ElementCount = UE_ARRAY_COUNT(MultiCastTotemCategories);
    const auto* Player = PacketHandler.EntityManager.GetLocalPlayer();
    if (!Player || Player->GetClassId() != 7 || !WorldSocket.IsValid() || State != EWowSessionState::WorldInGame ||
        PacketHandler.bActionButtonsPending || !PacketHandler.bHasActionButtonSnapshot ||
        Element < 0 || Element >= ElementCount || !PacketHandler.KnownSpells.Contains(SpellId) ||
        PacketHandler.ActionButtons.Num() < FirstMultiCastSlot + MultiCastSlotCount) return false;
    const int32 First = FirstMultiCastSlot + Element;
    if (!IsMultiCastTotemForSlot(First, FDbcStore::Get().Spells().GetById(SpellId))) return false;

    bool bChanged = false;
    for (int32 Slot = First; Slot < FirstMultiCastSlot + MultiCastSlotCount; Slot += ElementCount)
    {
        if (PacketHandler.ActionButtons[Slot]) continue;
        SetActionSlotData(Slot, SpellId);
        bChanged = true;
    }
    if (bChanged) BroadcastActionButtonsChanged();
    return true;
}

bool UWowConnectionManager::PlaceCursorIntoActionSlot(int32 SlotIndex)
{
    if (PacketHandler.bActionButtonsPending || !IsEditablePlayerActionSlot(SlotIndex)) return false;

    uint8 ActionType;
    switch (CursorPayload.Type)
    {
        case ECursorPayloadType::Spell:
            ActionType = ACTION_BUTTON_TYPE_SPELL;
            break;
        case ECursorPayloadType::Action:
            ActionType = CursorPayload.ActionType;
            break;
        case ECursorPayloadType::Item:
            if (!HasCursorItemPayload())
            {
                RefreshItemCursor();
                return false;
            }
            ActionType = ACTION_BUTTON_TYPE_ITEM;
            break;
        default:
            return false;
    }

    const uint32 ActionId = static_cast<uint32>(CursorPayload.PrimaryId) & 0x00FFFFFFu;
    const auto* Spell = ActionType == ACTION_BUTTON_TYPE_SPELL ? FDbcStore::Get().Spells().GetById(ActionId) : nullptr;
    if (Spell && (Spell->Attributes & PassiveSpellAttribute)) return false;
    if (SlotIndex >= FirstMultiCastSlot && !IsMultiCastTotemForSlot(SlotIndex, Spell)) return false;

    const uint32 PackedAction = ActionId | (uint32(ActionType) << 24);
    if (!PackedAction) return false;
    const uint32 ReplacedAction = PacketHandler.ActionButtons.IsValidIndex(SlotIndex)
        ? PacketHandler.ActionButtons[SlotIndex] : 0;
    if (PackedAction == ReplacedAction)
    {
        ClearCursorPayload();
        return true;
    }

    SetActionSlotData(SlotIndex, PackedAction);
    HoldActionCursor(ReplacedAction);
    OnCursorChanged.Broadcast();
    BroadcastActionButtonsChanged();
    return true;
}

bool UWowConnectionManager::PlaceCursorIntoContainerSlot(uint8 DestinationBag, uint8 DestinationSlot)
{
    if(((DestinationBag==255 && DestinationSlot>=39 && DestinationSlot<74) || (DestinationBag>=67 && DestinationBag<=73)) && !PacketHandler.CurrentBankerGuid) return false;
    if(HasCursorMerchantPayload())
    {
        if(!SendBuyVendorSlotIntoBag(CursorPayload.SourceVendorSlot,1,DestinationBag,DestinationSlot)) return false;
        ClearCursorPayload(); return true;
    }
    if (!HasCursorItemPayload() && !HasCursorMerchantPayload())
    {
        RefreshItemCursor();
        return false;
    }

    if (CursorPayload.SplitCount > 0 && !CursorPayload.bFromInventorySlot)
    {
        SendSplitItem(CursorPayload.SourceBag, CursorPayload.SourceSlot, DestinationBag, DestinationSlot, CursorPayload.SplitCount);
        ClearCursorPayload();
        return true;
    }

    if (!SendSwapItem(CursorPayload.SourceBag, CursorPayload.SourceSlot, DestinationBag, DestinationSlot)) return false;
    ClearCursorPayload();
    return true;
}

bool UWowConnectionManager::PlaceCursorIntoFirstFreeContainerSlot(uint8 DestinationBag)
{
    if (!HasCursorItemPayload() && !HasCursorMerchantPayload())
    {
        RefreshItemCursor();
        return false;
    }

    const FWowPlayerEntity* Player = PacketHandler.EntityManager.GetLocalPlayer();
    if (!Player)
    {
        return false;
    }

    if (DestinationBag == 255)
    {
        for (uint8 SlotIndex = 0; SlotIndex < 16; ++SlotIndex)
        {
            if (Player->GetBackpackItemGuid(SlotIndex) == 0)
            {
                return PlaceCursorIntoContainerSlot(255, SlotIndex+23);
            }
        }
        return false;
    }

    const uint64 BagGuid = DestinationBag>=19 && DestinationBag<=22?Player->GetBagGuid(DestinationBag-18):DestinationBag>=67 && DestinationBag<=73 && PacketHandler.CurrentBankerGuid?Player->GetBankBagGuid(DestinationBag-67):0;
    if (BagGuid == 0)
    {
        return false;
    }

    const FWowContainerEntity* Container = PacketHandler.EntityManager.FindContainer(BagGuid);
    if (!Container)
    {
        return false;
    }

    for (int32 SlotIndex = 0; SlotIndex < Container->GetNumSlots(); ++SlotIndex)
    {
        if (Container->GetItemGuidAtSlot(SlotIndex) == 0)
        {
            return PlaceCursorIntoContainerSlot(DestinationBag, static_cast<uint8>(SlotIndex));
        }
    }

    return false;
}

bool UWowConnectionManager::AutoEquipCursorItem()
{
    if(HasCursorMerchantPayload())
    {
        const auto* Item=PacketHandler.ItemTemplates.Find(GetCursorMerchantItemId());
        if(!Item) return false;
        static const int32 Slots[]={-1,0,1,2,3,4,5,6,7,8,9,10,12,15,16,17,14,15,19,18,4,15,16,16,18,17,17,19,17};
        int32 Slot=Item->InventoryType<UE_ARRAY_COUNT(Slots)?Slots[Item->InventoryType]:-1; if(Slot<0) return false;
        if(const auto* P=PacketHandler.EntityManager.GetLocalPlayer())
        {
            const int32 Last=Item->InventoryType==11?11:Item->InventoryType==12?13:Item->InventoryType==18 || Item->InventoryType==27?22:Slot;
            for(int32 I=Slot;I<=Last;++I) if(!P->GetField64(PlayerField::INV_SLOT_HEAD+I*2)) {Slot=I; break;}
        }
        return PlaceCursorIntoContainerSlot(255,uint8(Slot));
    }
    if (!HasCursorItemPayload() || CursorPayload.bFromInventorySlot || CursorPayload.SplitCount)
    {
        RefreshItemCursor();
        return false;
    }

    if (!SendAutoEquipItem(CursorPayload.SourceBag, CursorPayload.SourceSlot)) return false;
    ClearCursorPayload();
    return true;
}

bool UWowConnectionManager::AutoStoreCursorItem(uint8 DestinationBag)
{
    if(HasCursorMerchantPayload()) return PlaceCursorIntoFirstFreeContainerSlot(DestinationBag);
    if (!HasCursorItemPayload())
    {
        RefreshItemCursor();
        return false;
    }
    if(CursorPayload.SplitCount) return PlaceCursorIntoFirstFreeContainerSlot(DestinationBag);

    if (CursorPayload.bFromInventorySlot)
    {
        SendAutoStoreBagItem(255, CursorPayload.SourceInventorySlot, DestinationBag);
        ClearCursorPayload();
        return true;
    }

    SendAutoStoreBagItem(CursorPayload.SourceBag, CursorPayload.SourceSlot, DestinationBag);
    ClearCursorPayload();
    return true;
}

bool UWowConnectionManager::DeleteCursorItem()
{
    if (!HasCursorItemPayload())
    {
        RefreshItemCursor();
        return false;
    }

    if (IsCursorItemDestroyProtected())
    {
        return false;
    }

    const uint8 SourceBag = CursorPayload.bFromInventorySlot ? 255 : CursorPayload.SourceBag;
    const uint8 SourceSlot = CursorPayload.bFromInventorySlot ? CursorPayload.SourceInventorySlot : CursorPayload.SourceSlot;
    // DestroyItem has a byte-sized count. Split stacks can be larger on a
    // server; keep the selected quantity exact without truncating or deleting
    // the full physical stack. Every request leaves its unselected remainder.
    uint32 Remaining=CursorPayload.SplitCount;
    if(!Remaining) SendDestroyItem(SourceBag,SourceSlot,0);
    while(Remaining)
    {
        const uint8 Count=uint8(FMath::Min(Remaining,255u));
        SendDestroyItem(SourceBag,SourceSlot,Count); Remaining-=Count;
    }
    ClearCursorPayload();
    return true;
}

FWowActionInvocation UWowConnectionManager::ResolveActionInvocation(uint32 PackedAction, int64 InTargetGuid)
{
    FWowActionInvocation Invocation;
    Invocation.ActionId = PackedAction & 0x00FFFFFFu;
    Invocation.TargetGuid = InTargetGuid;

    const uint8 ActionType = static_cast<uint8>((PackedAction >> 24) & 0xFF);
    if (Invocation.ActionId == 0 && ActionType != FWowEquipmentSet::ActionType)
    {
        return Invocation;
    }

    switch (ActionType)
    {
    case ACTION_BUTTON_TYPE_SPELL:
        Invocation.Kind = (Invocation.ActionId == AUTO_ATTACK_SPELL_ID)
            ? EWowActionInvocationKind::AutoAttack
            : EWowActionInvocationKind::SpellCast;
        break;
    case 64:
        Invocation.Kind = EWowActionInvocationKind::Macro;
        break;
    case FWowEquipmentSet::ActionType:
        Invocation.Kind = EWowActionInvocationKind::EquipmentSet;
        break;
    case 128:
        Invocation.Kind = EWowActionInvocationKind::ItemUse;
        break;
    default:
        Invocation.Kind = EWowActionInvocationKind::None;
        break;
    }

    return Invocation;
}

bool UWowConnectionManager::UseActionSlot(int32 SlotIndex, uint64 ExplicitTarget)
{
    const bool bVehicleSlot = SlotIndex >= VehicleActionStart && SlotIndex < VehicleActionStart + VehicleActionCount &&
        PacketHandler.HasControlledVehicleActionBar();
    if (!bVehicleSlot && (SlotIndex < 0 || SlotIndex >= 144 || !PacketHandler.ActionButtons.IsValidIndex(SlotIndex)))
    {
        return false;
    }

    if (!ExplicitTarget && OnResolveActionTarget.IsBound())
    {
        ExplicitTarget = OnResolveActionTarget.Execute(0);
    }
    const int64 EffectiveTarget = ExplicitTarget ? static_cast<int64>(ExplicitTarget) : GetTargetGuid();
    if (bVehicleSlot)
    {
        CancelDeferredItemAction();
        return SendVehicleActionBarSlot(SlotIndex - VehicleActionStart, EffectiveTarget);
    }

    const FWowActionInvocation Invocation = ResolveActionInvocation(PacketHandler.ActionButtons[SlotIndex], EffectiveTarget);
    if (!Invocation.IsValid())
    {
        return false;
    }

    const FItemActionButton Source{SlotIndex, PacketHandler.ActionButtons[SlotIndex], GetVisibleActionSlot(0)};
    if ((DeferredItemAction && DeferredItemAction->Request.ActionButton.Slot != SlotIndex) ||
        (Invocation.Kind != EWowActionInvocationKind::ItemUse && Invocation.Kind != EWowActionInvocationKind::Macro))
        CancelDeferredItemAction();

    switch (Invocation.Kind)
    {
    case EWowActionInvocationKind::SpellCast:
        SendCastSpell(static_cast<int32>(Invocation.ActionId), static_cast<int64>(ExplicitTarget));
        return true;

    case EWowActionInvocationKind::AutoAttack:
        if (Invocation.TargetGuid == 0)
        {
            UE_LOG(LogWowNet, Log, TEXT("UseActionSlot: slot %d auto-attack ignored with no target"), SlotIndex);
            return false;
        }

        SendAttackSwing(Invocation.TargetGuid);
        return true;

    case EWowActionInvocationKind::ItemUse:
        return UseActionItem(Invocation.ActionId, Invocation.TargetGuid, Source);

    case EWowActionInvocationKind::Macro:
    {
        const TGuardValue<FItemActionButton> MacroButton(ItemActionMacroButton, Source);
        return OnMacroUse.IsBound() && OnMacroUse.Execute(Invocation.ActionId);
    }

    case EWowActionInvocationKind::EquipmentSet:
        if (const auto* Set = PacketHandler.FindEquipmentSet(Invocation.ActionId); Set && OnEquipmentSetAction.IsBound())
        {
            const FString Name = Set->Name;
            return OnEquipmentSetAction.Execute(Name);
        }
        return false;

    case EWowActionInvocationKind::None:
    default:
        return false;
    }
}

void UWowConnectionManager::BroadcastActionButtonsChanged()
{
    PacketHandler.OnActionButtonsUpdated.Broadcast();
}

void UWowConnectionManager::SetActionSlotData(int32 SlotIndex, uint32 PackedAction)
{
    if (PacketHandler.bActionButtonsPending || !IsEditablePlayerActionSlot(SlotIndex)) return;
    EnsureActionButtonCapacity(SlotIndex);
    PacketHandler.ActionButtons[SlotIndex] = PackedAction;
    if (PackedAction)
    {
        SendSetActionButton(SlotIndex, PackedAction & 0x00FFFFFFu, static_cast<uint8>(PackedAction >> 24));
    }
    else
    {
        SendClearActionButton(SlotIndex);
    }
}

void UWowConnectionManager::EnsureActionButtonCapacity(int32 SlotIndex)
{
    if (SlotIndex < 0)
    {
        return;
    }

    if (PacketHandler.ActionButtons.Num() <= SlotIndex)
    {
        PacketHandler.ActionButtons.SetNumZeroed(SlotIndex + 1);
    }
}

void UWowConnectionManager::SendAttackSwing(int64 InTargetGuid)
{
    if (!WorldSocket.IsValid() || State != EWowSessionState::WorldInGame || !InTargetGuid) return;

    TArray<uint8> Data;
    Data.SetNumUninitialized(8);
    uint64 G = static_cast<uint64>(InTargetGuid);
    FMemory::Memcpy(Data.GetData(), &G, 8);

    PacketHandler.PendingAttackCounter=NextSpellCastCount++; PacketHandler.HasPendingAttackCast=true; PacketHandler.CastFailures.Remove(PacketHandler.EntityManager.LocalPlayerGuid); PacketHandler.LocalCastRequests.Add(PacketHandler.PendingAttackCounter,6603); OnLocalCastSent.ExecuteIfBound(6603,PacketHandler.PendingAttackCounter);
    WorldSocket->SendPacket(WowOpcode::CMSG_ATTACKSWING, Data);
    UE_LOG(LogWowNet, Log, TEXT("Attack swing on target %lld"), InTargetGuid);
}

void UWowConnectionManager::SendAttackStop()
{
    if (!WorldSocket.IsValid() || State != EWowSessionState::WorldInGame) return;

    WorldSocket->SendPacket(WowOpcode::CMSG_ATTACKSTOP);
    UE_LOG(LogWowNet, Log, TEXT("Attack stop"));
}

void UWowConnectionManager::SendKeepAlive()
{
    if (!WorldSocket.IsValid()) return;
    WorldSocket->SendPacket(WowOpcode::CMSG_KEEP_ALIVE);
}

void UWowConnectionManager::SendLoot(int64 CorpseGuid)
{
    if (!WorldSocket.IsValid() || State != EWowSessionState::WorldInGame) return;

    TArray<uint8> Data;
    Data.SetNumUninitialized(8);
    uint64 Guid = static_cast<uint64>(CorpseGuid);
    PacketHandler.PendingLootGuid=Guid; PacketHandler.MasterLootGuid=0;
    PacketHandler.MasterLootCandidates.Reset(); ++PacketHandler.MasterLootRevision;
    FMemory::Memcpy(Data.GetData(), &Guid, 8);

    WorldSocket->SendPacket(WowOpcode::CMSG_LOOT, Data);
    UE_LOG(LogWowNet, Log, TEXT("Sent CMSG_LOOT for corpse %llu"), Guid);
    const auto* Player=PacketHandler.EntityManager.GetLocalPlayer(); const auto* Corpse=PacketHandler.EntityManager.Find(Guid);
    if(Player && Corpse) UE_LOG(LogWowNet,Verbose,TEXT("Loot request: player=(%.2f,%.2f,%.2f) corpse=(%.2f,%.2f,%.2f) distance=%.2f"),Player->Movement.Position.X,Player->Movement.Position.Y,Player->Movement.Position.Z,Corpse->Movement.Position.X,Corpse->Movement.Position.Y,Corpse->Movement.Position.Z,FVector::Distance(Player->Movement.Position,Corpse->Movement.Position));
}

void UWowConnectionManager::SendLootRelease(int64 CorpseGuid)
{
    if (!WorldSocket.IsValid() || State != EWowSessionState::WorldInGame || !CorpseGuid) return;

    const uint64 Guid = static_cast<uint64>(CorpseGuid);
    const bool bActive = PacketHandler.Loot.Open && PacketHandler.Loot.Guid == Guid;
    if (!bActive && PacketHandler.PendingLootGuid != Guid) return;

    TArray<uint8> Data;
    Data.SetNumUninitialized(sizeof(Guid));
    FMemory::Memcpy(Data.GetData(), &Guid, sizeof(Guid));
    WorldSocket->SendPacket(WowOpcode::CMSG_LOOT_RELEASE, Data);
    UE_LOG(LogWowNet, Log, TEXT("Sent CMSG_LOOT_RELEASE for source %llu"), Guid);
    if (bActive)
    {
        ++PacketHandler.PendingLocalLootReleases.FindOrAdd(Guid);
        PacketHandler.ReleaseActiveLootSource();
    }
}

void UWowConnectionManager::SendLootItem(int32 LootSlot)
{
    if (!WorldSocket.IsValid() || State != EWowSessionState::WorldInGame) return;

    TArray<uint8> Data;
    Data.Add(static_cast<uint8>(LootSlot));

    WorldSocket->SendPacket(WowOpcode::CMSG_AUTOSTORE_LOOT_ITEM, Data);
    UE_LOG(LogWowNet, Log, TEXT("Loot item slot %d"), LootSlot);
}

void UWowConnectionManager::SendBuyItem(int64 VendorGuid, int32 ItemId, int32 Count)
{
    if(uint64(VendorGuid)!=PacketHandler.Merchant.Guid || Count<1) return;
    for(const auto& Item:PacketHandler.Merchant.Items) if(Item.ItemId==uint32(ItemId)) { SendBuyVendorSlot(Item.Slot,Count); return; }
}

void UWowConnectionManager::SendSellItem(int64 VendorGuid, int64 ItemGuid, int32 Count)
{
    if (!WorldSocket.IsValid() || State != EWowSessionState::WorldInGame || Count<0) return;

    TArray<uint8> Data;
    Data.Reserve(20);

    // 12340: uint64 vendor, uint64 item, uint32 count (zero sells the stack).
    uint64 VGuid = static_cast<uint64>(VendorGuid);
    Data.SetNumUninitialized(8);
    FMemory::Memcpy(Data.GetData(), &VGuid, 8);

    uint64 IGuid = static_cast<uint64>(ItemGuid);
    Data.SetNumUninitialized(Data.Num() + 8);
    FMemory::Memcpy(Data.GetData() + 8, &IGuid, 8);

    const uint32 WireCount=uint32(Count); Data.Append(reinterpret_cast<const uint8*>(&WireCount),sizeof(WireCount));

    WorldSocket->SendPacket(WowOpcode::CMSG_SELL_ITEM, Data);
    UE_LOG(LogWowNet, Log, TEXT("Sell item %lld (count=%d) to vendor %lld"), ItemGuid, Count, VendorGuid);
}

namespace
{
constexpr uint32 ItemUseGameObjectTarget = 0x0800;

uint32 ItemUseTargetMask(uint64 Guid, const FWowEntity* Entity)
{
    if (!Guid) return 0;
    return Entity && Entity->IsGameObject() ? ItemUseGameObjectTarget : 2;
}

TArray<uint8> BuildTargetedUseItemPacket(uint8 Bag, uint8 Slot, uint64 ItemGuid, uint32 SpellId,
    uint64 ExplicitTargetGuid, uint32 TargetMask, uint32 GlyphSocket, uint8 CastCount)
{
    if(GlyphSocket>=6) return {};
    TArray<uint8> Data={Bag,Slot,CastCount};
    Data.Append(reinterpret_cast<const uint8*>(&SpellId),4);
    Data.Append(reinterpret_cast<const uint8*>(&ItemGuid),8);
    const uint32 Glyph=GlyphSocket;
    Data.Append(reinterpret_cast<const uint8*>(&Glyph),4); Data.Add(0);
    Data.Append(reinterpret_cast<const uint8*>(&TargetMask),4);
    if(ExplicitTargetGuid)
    {
        uint8 Mask=0; TArray<uint8> Bytes;
        for(int32 I=0;I<8;++I) { const uint8 Byte=ExplicitTargetGuid>>(I*8); if(Byte) { Mask|=1<<I; Bytes.Add(Byte); } }
        Data.Add(Mask); Data.Append(Bytes);
    }
    return Data;
}
}

TArray<uint8> UWowConnectionManager::BuildUseItemPacket(uint8 Bag,uint8 Slot,uint64 ItemGuid,uint32 SpellId,uint64 ExplicitTargetGuid,uint32 GlyphSocket,uint8 CastCount)
{
    // Consumables without an explicit target should not infer a hostile unit.
    return BuildTargetedUseItemPacket(Bag, Slot, ItemGuid, SpellId, ExplicitTargetGuid,
        ItemUseTargetMask(ExplicitTargetGuid, nullptr), GlyphSocket, CastCount);
}

void UWowConnectionManager::SendUseItem(uint8 Bag,uint8 Slot,uint64 ItemGuid,uint32 SpellId,uint64 ExplicitTargetGuid,int32 GlyphSocket)
{
    if(!WorldSocket.IsValid() || State!=EWowSessionState::WorldInGame || !ItemGuid || !SpellId || IsItemInOutgoingMail(ItemGuid) || IsItemInTrade(ItemGuid)) return;
    if (const auto* Item = PacketHandler.EntityManager.FindItem(ItemGuid); Item && PacketHandler.GetActiveItemEquipCooldown(Item->Entry, SpellId))
    {
        PacketHandler.OnItemUseNotReady.Broadcast();
        return;
    }
    const auto* Target = ExplicitTargetGuid ? PacketHandler.EntityManager.Find(ExplicitTargetGuid) : nullptr;
    const uint32 TargetMask = ItemUseTargetMask(ExplicitTargetGuid, Target);
    if(TargetMask != ItemUseGameObjectTarget && GlyphSocket<0 && BeginItemSpell(SpellId,ItemGuid,Bag,Slot)) return;
    if(GlyphSocket<0) if(const auto* Spell=FDbcStore::Get().Spells().GetById(SpellId)) for(const uint32 Effect:Spell->Effect) if(Effect==74) { BeginGlyphUse(Bag,Slot,ItemGuid,SpellId); return; }
    if(GlyphSocket>=6) return;
    SendResolvedItemUse(Bag, Slot, ItemGuid, SpellId, ExplicitTargetGuid, TargetMask, GlyphSocket < 0 ? 0 : GlyphSocket);
}

void UWowConnectionManager::WriteItemUse(uint8 Bag, uint8 Slot, uint64 ItemGuid, uint32 SpellId,
    uint64 ExplicitTargetGuid, uint32 TargetMask, uint32 GlyphSocket)
{
    const uint8 Count = NextSpellCastCount++;
    PacketHandler.CastFailures.Remove(PacketHandler.EntityManager.LocalPlayerGuid);
    PacketHandler.LocalCastRequests.Add(Count, SpellId);
    OnLocalCastSent.ExecuteIfBound(SpellId, Count);
    if (const auto* Item = PacketHandler.EntityManager.FindItem(ItemGuid))
        PacketHandler.TrackLocalSpellCooldownRequest(Count, SpellId, ItemGuid, Item->Entry);
    WorldSocket->SendPacket(WowOpcode::CMSG_USE_ITEM,
        BuildTargetedUseItemPacket(Bag, Slot, ItemGuid, SpellId, ExplicitTargetGuid, TargetMask, GlyphSocket, Count));
    UE_LOG(LogWowNet, Log, TEXT("Use item spell %u: source=%llu target=%llu mask=0x%04x castCount=%u"),
        SpellId, ItemGuid, ExplicitTargetGuid, TargetMask, Count);
}

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowGameObjectKeyUsePacket, "WowUnreal.Network.GameObjectKeyUsePacket",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowGameObjectKeyUsePacket::RunTest(const FString&)
{
    const FWowGameObjectEntity Door;
    constexpr uint64 DoorGuid = 0xF110000000001202ull, KeyGuid = 0x4000000000002301ull;
    const auto Wire = BuildTargetedUseItemPacket(255, 86, KeyGuid, 6249, DoorGuid, ItemUseTargetMask(DoorGuid, &Door), 0, 7);
    FPacketReader Reader(Wire);
    TestEqual(TEXT("Backpack bag index"), uint32(Reader.ReadU8()), 255u);
    TestEqual(TEXT("Absolute keyring slot"), uint32(Reader.ReadU8()), 86u);
    TestEqual(TEXT("Cast counter"), uint32(Reader.ReadU8()), 7u);
    TestEqual(TEXT("Key's Opening spell"), Reader.ReadU32(), 6249u);
    TestEqual(TEXT("Source item GUID"), Reader.ReadU64(), KeyGuid);
    TestEqual(TEXT("No glyph slot"), Reader.ReadU32(), 0u);
    TestEqual(TEXT("No cast flags"), uint32(Reader.ReadU8()), 0u);
    TestEqual(TEXT("GameObject target mask"), Reader.ReadU32(), 0x0800u);
    TestEqual(TEXT("Packed GUID of the clicked door"), Reader.ReadPackedGuid(), DoorGuid);
    TestEqual(TEXT("No trailing bytes"), Reader.Remaining(), 0);
    TestEqual(TEXT("Unit targets still use the unit mask"), ItemUseTargetMask(42, nullptr), 2u);
    return true;
}
#endif

void UWowConnectionManager::SendSetTitle(int32 TitleIndex)
{
    if(!WorldSocket.IsValid() || State!=EWowSessionState::WorldInGame) return;
    TArray<uint8> Data; Data.Append(reinterpret_cast<const uint8*>(&TitleIndex),4);
    WorldSocket->SendPacket(WowOpcode::CMSG_SET_TITLE,Data);
}

void UWowConnectionManager::SendAutoStoreBagItem(uint8 SourceBag, uint8 SourceSlot, uint8 DestinationBag)
{
    if (!WorldSocket.IsValid() || State != EWowSessionState::WorldInGame)
    {
        return;
    }

    TArray<uint8> Data;
    Data.Reserve(3);
    Data.Add(SourceBag);
    Data.Add(SourceSlot);
    Data.Add(DestinationBag);

    WorldSocket->SendPacket(WowOpcode::CMSG_AUTOSTORE_BAG_ITEM, Data);
    UE_LOG(LogWowNet, Log, TEXT("Auto store item from bag=%u slot=%u into bag=%u"),
        SourceBag, SourceSlot, DestinationBag);
}

void UWowConnectionManager::SendSplitItem(uint8 SourceBag, uint8 SourceSlot, uint8 DestinationBag, uint8 DestinationSlot, uint32 Count)
{
    if (!WorldSocket.IsValid() || State != EWowSessionState::WorldInGame)
    {
        return;
    }

    TArray<uint8> Data;
    Data.Reserve(8);
    Data.Add(SourceBag);
    Data.Add(SourceSlot);
    Data.Add(DestinationBag);
    Data.Add(DestinationSlot);
    Data.Append(reinterpret_cast<const uint8*>(&Count), sizeof(Count));

    WorldSocket->SendPacket(WowOpcode::CMSG_SPLIT_ITEM, Data);
    UE_LOG(LogWowNet, Log, TEXT("Split item from bag=%u slot=%u into bag=%u slot=%u count=%u"),
        SourceBag, SourceSlot, DestinationBag, DestinationSlot, Count);
}

void UWowConnectionManager::SendDestroyItem(uint8 Bag, uint8 Slot, uint8 Count)
{
    if (!WorldSocket.IsValid() || State != EWowSessionState::WorldInGame)
    {
        return;
    }

    TArray<uint8> Data;
    Data.Reserve(6);
    Data.Add(Bag);
    Data.Add(Slot);
    Data.Add(Count);
    Data.Add(0);
    Data.Add(0);
    Data.Add(0);

    WorldSocket->SendPacket(WowOpcode::CMSG_DESTROYITEM, Data);
    UE_LOG(LogWowNet, Log, TEXT("Destroy item bag=%u slot=%u count=%u"), Bag, Slot, Count);
}

void UWowConnectionManager::SendInitiateTrade(int64 TargetGuidToTrade)
{
    if (!WorldSocket.IsValid() || State != EWowSessionState::WorldInGame || !TargetGuidToTrade) return;
    PacketHandler.CurrentTrade.ExpireIgnoreReply(FPlatformTime::Seconds());
    if (PacketHandler.CurrentTrade.TraderGuid || PacketHandler.CurrentTrade.bTradeOpen) return;

    TArray<uint8> Data;
    Data.SetNumUninitialized(8);
    const uint64 Guid = static_cast<uint64>(TargetGuidToTrade);
    FMemory::Memcpy(Data.GetData(), &Guid, 8);

    WorldSocket->SendPacket(WowOpcode::CMSG_INITIATE_TRADE, Data);
    PacketHandler.CurrentTrade = FWowTradeState{};
    PacketHandler.CurrentTrade.TraderGuid = Guid;
    PacketHandler.CurrentTrade.bLocallyInitiated = true;
    if (const auto* Item = GetCursorItem())
    {
        PacketHandler.CurrentTrade.CursorItemOnOpen = Item->Guid;
        PacketHandler.CurrentTrade.CursorCountOnOpen = GetCursorItemCount();
    }
    UE_LOG(LogWowNet, Log, TEXT("Sent CMSG_INITIATE_TRADE for player %llu"), Guid);
}

void UWowConnectionManager::SendBeginTrade()
{
    RespondToTradeProposal(false);
}

EWowTradeProposalReply UWowConnectionManager::RespondToTradeProposal(bool bBlockIncomingTrades)
{
    auto& Trade = PacketHandler.CurrentTrade;
    if (!WorldSocket.IsValid() || State != EWowSessionState::WorldInGame ||
        Trade.Status != WowTradeStatus::BEGIN_TRADE || !Trade.TraderGuid || Trade.bTradeOpen ||
        Trade.ProposalReply != EWowTradeProposalReply::None)
        return EWowTradeProposalReply::None;

    if (Trade.bLocallyInitiated)
        Trade.ProposalReply = EWowTradeProposalReply::BusyCrossed;
    else if (const uint64 Proposer = Trade.TraderGuid; PacketHandler.IsChatComplaintIgnored(Proposer) ||
        PacketHandler.IgnoreList.ContainsByPredicate([Proposer](const FWowFriendInfo& Entry) { return Entry.Guid == Proposer; }))
    {
        // Wrath checks the sender's ignore status before the general blockTrades option.
        constexpr double IgnoreReplyTimeoutSeconds = 10.0;
        Trade.ProposalReply = EWowTradeProposalReply::Ignored;
        Trade.IgnoreReplyDeadline = FPlatformTime::Seconds() + IgnoreReplyTimeoutSeconds;
        WorldSocket->SendPacket(WowOpcode::CMSG_IGNORE_TRADE, {});
        UE_LOG(LogWowNet, Log, TEXT("Sent CMSG_IGNORE_TRADE"));
        return Trade.ProposalReply;
    }
    else
    {
        const auto* Player = PacketHandler.EntityManager.FindPlayer(Proposer);
        constexpr uint32 PlayerGhostFlag = 0x10;
        const bool bProposerDeadOrGhost = Player &&
            ((Player->GetMaxHealth() > 0 && Player->GetHealth() <= 0) || (Player->GetPlayerFlags() & PlayerGhostFlag));
        const bool bControlLost = PacketHandler.ActiveMoverOverride.IsSet() && !PacketHandler.GetActiveMover();
        // The outstanding camera request spans loading, playback and skip fade.
        // Silent busy checks follow ignore and take priority over the blockTrades error.
        if (PacketHandler.GetCinematicSequence() || PacketHandler.Auction.Guid || bControlLost || bProposerDeadOrGhost)
            Trade.ProposalReply = EWowTradeProposalReply::BusyUnavailable;
        else
            Trade.ProposalReply = bBlockIncomingTrades ? EWowTradeProposalReply::BusyBlocked : EWowTradeProposalReply::Begin;
    }

    const bool bBegin = Trade.ProposalReply == EWowTradeProposalReply::Begin;
    WorldSocket->SendPacket(bBegin ? WowOpcode::CMSG_BEGIN_TRADE : WowOpcode::CMSG_BUSY_TRADE, {});
    UE_LOG(LogWowNet, Log, TEXT("Sent %s"), bBegin ? TEXT("CMSG_BEGIN_TRADE") : TEXT("CMSG_BUSY_TRADE"));
    return Trade.ProposalReply;
}

void UWowConnectionManager::SendAcceptTrade()
{
    if (!WorldSocket.IsValid() || State != EWowSessionState::WorldInGame) return;
    const auto& Trade=PacketHandler.CurrentTrade;
    if(!Trade.bTradeOpen || Trade.PendingKind || Trade.bLocalAccepted) return;
    TArray<uint8> Data; const uint32 Revision=Trade.StateIndex[1]; Data.Append(reinterpret_cast<const uint8*>(&Revision),4);
    WorldSocket->SendPacket(WowOpcode::CMSG_ACCEPT_TRADE,Data);
    PacketHandler.CurrentTrade.bLocalAccepted = true;
    PacketHandler.OnTradeUpdated.Broadcast(PacketHandler.CurrentTrade);
    UE_LOG(LogWowNet, Log, TEXT("Sent CMSG_ACCEPT_TRADE"));
}

void UWowConnectionManager::SendUnacceptTrade()
{
    if (!WorldSocket.IsValid() || State != EWowSessionState::WorldInGame) return;
    if(!PacketHandler.CurrentTrade.bTradeOpen || !PacketHandler.CurrentTrade.bLocalAccepted) return;

    WorldSocket->SendPacket(WowOpcode::CMSG_UNACCEPT_TRADE, {});
    PacketHandler.CurrentTrade.bLocalAccepted = false;
    PacketHandler.OnTradeUpdated.Broadcast(PacketHandler.CurrentTrade);
    UE_LOG(LogWowNet, Log, TEXT("Sent CMSG_UNACCEPT_TRADE"));
}

void UWowConnectionManager::SendCancelTrade()
{
    if (!WorldSocket.IsValid() || State != EWowSessionState::WorldInGame) return;
    if(!PacketHandler.CurrentTrade.bTradeOpen && !PacketHandler.CurrentTrade.TraderGuid) return;

    WorldSocket->SendPacket(WowOpcode::CMSG_CANCEL_TRADE, {});
    // The cancellation result is reported by the server; do not print it twice.
    ResetTradeState(); PacketHandler.CurrentTrade.Status=MAX_uint32;
    PacketHandler.OnTradeUpdated.Broadcast(PacketHandler.CurrentTrade);
    UE_LOG(LogWowNet, Log, TEXT("Sent CMSG_CANCEL_TRADE"));
}

void UWowConnectionManager::SendSetTradeGold(int32 CopperAmount)
{
    if (!WorldSocket.IsValid() || State != EWowSessionState::WorldInGame) return;
    auto& Trade=PacketHandler.CurrentTrade; const auto* Player=PacketHandler.EntityManager.GetLocalPlayer();
    if(!Trade.bTradeOpen || CopperAmount<0 || !Player || uint32(CopperAmount)>Player->GetCoinage()) return;
    if(Trade.PendingKind || uint32(CopperAmount)==Trade.PlayerMoney) return;

    TArray<uint8> Data;
    Data.SetNumUninitialized(4);
    const uint32 Gold = static_cast<uint32>(FMath::Max(0, CopperAmount));
    FMemory::Memcpy(Data.GetData(), &Gold, 4);

    WorldSocket->SendPacket(WowOpcode::CMSG_SET_TRADE_GOLD, Data);
    Trade.PlayerMoney=Gold; ++Trade.StateIndex[0];
    PacketHandler.CurrentTrade.bLocalAccepted = false;
    PacketHandler.CurrentTrade.bTargetAccepted = false;
    PacketHandler.OnTradeUpdated.Broadcast(PacketHandler.CurrentTrade);
    UE_LOG(LogWowNet, Log, TEXT("Sent CMSG_SET_TRADE_GOLD amount=%u"), Gold);
}

void UWowConnectionManager::SendStartDuel(uint64 OpponentGuid)
{
    constexpr uint32 DuelSpell = 7266;
    if (!WorldSocket.IsValid() || State != EWowSessionState::WorldInGame || PacketHandler.CurrentDuel.IsActive()
        || !PacketHandler.KnownSpells.Contains(DuelSpell)) return;

    auto& Entities = PacketHandler.EntityManager;
    const auto* Player = Entities.GetLocalPlayer();
    const auto* Opponent = Entities.FindPlayer(OpponentGuid);
    if (!Player || !Opponent || Player == Opponent || !Player->GetHealth() || !Opponent->GetHealth()) return;

    SendCastSpell(DuelSpell, int64(OpponentGuid));
}

void UWowConnectionManager::SendAcceptDuel(int64 ArbiterGuid)
{
    auto& Duel = PacketHandler.CurrentDuel;
    const uint64 Guid = static_cast<uint64>(ArbiterGuid);
    const uint64 LocalGuid = PacketHandler.EntityManager.LocalPlayerGuid;
    if (!WorldSocket.IsValid() || State != EWowSessionState::WorldInGame || !LocalGuid
        || !Duel.CanAnswerInvite() || Duel.ArbiterGuid != Guid || Duel.InitiatorGuid == LocalGuid) return;

    TArray<uint8> Data;
    Data.Append(reinterpret_cast<const uint8*>(&Guid), sizeof(Guid));
    Duel.LocalReply = EWowDuelInviteReply::Accepted;
    WorldSocket->SendPacket(WowOpcode::CMSG_DUEL_ACCEPTED, Data);
    UE_LOG(LogWowNet, Log, TEXT("Sent CMSG_DUEL_ACCEPTED arbiter=%llu"), Guid);
}

void UWowConnectionManager::SendCancelDuel(int64 ArbiterGuid)
{
    auto& Duel = PacketHandler.CurrentDuel;
    const uint64 Guid = static_cast<uint64>(ArbiterGuid);
    if (!WorldSocket.IsValid() || State != EWowSessionState::WorldInGame || !Duel.IsActive()
        || Duel.ArbiterGuid != Guid || Duel.LocalReply == EWowDuelInviteReply::Cancelled) return;

    TArray<uint8> Data;
    Data.Append(reinterpret_cast<const uint8*>(&Guid), sizeof(Guid));
    // Keep the arbiter and phase until SMSG_DUEL_COMPLETE decides the outcome.
    Duel.LocalReply = EWowDuelInviteReply::Cancelled;
    WorldSocket->SendPacket(WowOpcode::CMSG_DUEL_CANCELLED, Data);
    UE_LOG(LogWowNet, Log, TEXT("Sent CMSG_DUEL_CANCELLED arbiter=%llu"), Guid);
}

void UWowConnectionManager::SendRequestPetInfo()
{
    if (!WorldSocket.IsValid() || State != EWowSessionState::WorldInGame) return;

    WorldSocket->SendPacket(WowOpcode::CMSG_REQUEST_PET_INFO, {});
    UE_LOG(LogWowNet, Verbose, TEXT("Sent CMSG_REQUEST_PET_INFO"));
}

void UWowConnectionManager::SendRequestRaidTargetIcons()
{
    if (!WorldSocket.IsValid() || State != EWowSessionState::WorldInGame) return;

    TArray<uint8> Data;
    Data.Add(0xFF);
    WorldSocket->SendPacket(WowOpcode::MSG_RAID_TARGET_UPDATE, Data);
    UE_LOG(LogWowNet, Verbose, TEXT("Requested current raid target icon list"));
}

void UWowConnectionManager::SendSetRaidTargetIcon(int32 IconIndex, int64 InTargetGuid)
{
    if (!WorldSocket.IsValid() || State != EWowSessionState::WorldInGame) return;
    if (IconIndex < 0 || IconIndex > 7) return;

    TArray<uint8> Data;
    Data.Reserve(9);

    const uint8 Icon = static_cast<uint8>(IconIndex);
    const uint64 Guid = static_cast<uint64>(InTargetGuid);
    Data.Add(Icon);
    Data.Append(reinterpret_cast<const uint8*>(&Guid), sizeof(Guid));

    WorldSocket->SendPacket(WowOpcode::MSG_RAID_TARGET_UPDATE, Data);
    UE_LOG(LogWowNet, Log, TEXT("Sent MSG_RAID_TARGET_UPDATE icon=%d guid=%llu"), IconIndex, Guid);
}

void UWowConnectionManager::SendStartReadyCheck()
{
    if (!WorldSocket.IsValid() || State != EWowSessionState::WorldInGame) return;

    WorldSocket->SendPacket(WowOpcode::MSG_RAID_READY_CHECK, {});
    UE_LOG(LogWowNet, Log, TEXT("Sent MSG_RAID_READY_CHECK request"));
}

void UWowConnectionManager::SendReadyCheckConfirm(bool bReady)
{
    if (!WorldSocket.IsValid() || State != EWowSessionState::WorldInGame) return;

    TArray<uint8> Data;
    Data.Add(bReady ? WowReadyCheckResponse::READY : WowReadyCheckResponse::NOT_READY);

    WorldSocket->SendPacket(WowOpcode::MSG_RAID_READY_CHECK, Data);

    const uint64 LocalPlayerGuid = PacketHandler.EntityManager.LocalPlayerGuid;
    if (PacketHandler.ReadyCheck.bActive && LocalPlayerGuid != 0)
    {
        PacketHandler.ReadyCheck.SetResponse(LocalPlayerGuid, Data[0]);
        PacketHandler.OnReadyCheckUpdated.Broadcast(PacketHandler.ReadyCheck);
    }

    UE_LOG(LogWowNet, Log, TEXT("Sent MSG_RAID_READY_CHECK response ready=%d"), bReady ? 1 : 0);
}

void UWowConnectionManager::SendFinishReadyCheck()
{
    if (!WorldSocket.IsValid() || State != EWowSessionState::WorldInGame) return;

    WorldSocket->SendPacket(WowOpcode::MSG_RAID_READY_CHECK_FINISHED, {});
    PacketHandler.ReadyCheck.Clear();
    PacketHandler.OnReadyCheckUpdated.Broadcast(PacketHandler.ReadyCheck);
    UE_LOG(LogWowNet, Log, TEXT("Sent MSG_RAID_READY_CHECK_FINISHED"));
}

void UWowConnectionManager::SendGossipHello(int64 NpcGuid)
{
    if (!WorldSocket.IsValid() || State != EWowSessionState::WorldInGame) return;

    const uint64 Guid = static_cast<uint64>(NpcGuid);
    const auto* Npc = PacketHandler.EntityManager.Find(Guid);
    if (Npc && (Npc->GetField(UnitField::NPC_FLAGS) & WowNpcFlags::SPIRIT_GUIDE))
    {
        PacketHandler.RequestAreaSpiritHealer(Guid);
        return;
    }

    TArray<uint8> Data;
    Data.Append(reinterpret_cast<const uint8*>(&Guid), sizeof(Guid));

    // Use CMSG_GOSSIP_HELLO — the server routes to questgiver/vendor/trainer
    // based on the NPC's flags automatically
    PacketHandler.ExpectInitialGossipMenu(Guid, Guid == uint64(GetTargetGuid()));
    WorldSocket->SendPacket(WowOpcode::CMSG_GOSSIP_HELLO, Data);
    UE_LOG(LogWowNet, Log, TEXT("Sent CMSG_GOSSIP_HELLO for NPC %llu"), Guid);
}

void UWowConnectionManager::SendGameObjectUse(int64 GameObjectGuid)
{
    if (!WorldSocket.IsValid() || State != EWowSessionState::WorldInGame) return;

    TArray<uint8> Data;
    Data.SetNumUninitialized(8);
    const uint64 Guid = static_cast<uint64>(GameObjectGuid);
    FMemory::Memcpy(Data.GetData(), &Guid, 8);

    WorldSocket->SendPacket(WowOpcode::CMSG_GAMEOBJ_USE, Data);
    UE_LOG(LogWowNet, Log, TEXT("Sent CMSG_GAMEOBJ_USE for gameobject %llu"), Guid);
}

void UWowConnectionManager::ReportGameObjectUse(uint64 GameObjectGuid)
{
    if (!WorldSocket.IsValid() || State != EWowSessionState::WorldInGame || !GameObjectGuid) return;
    TArray<uint8> Data;
    Data.Append(reinterpret_cast<const uint8*>(&GameObjectGuid), sizeof(GameObjectGuid));
    WorldSocket->SendPacket(WowOpcode::CMSG_GAMEOBJ_REPORT_USE, Data);
}

void UWowConnectionManager::SendBankerActivate(int64 BankerGuid)
{
    if (!WorldSocket.IsValid() || State != EWowSessionState::WorldInGame) return;

    TArray<uint8> Data;
    Data.SetNumUninitialized(8);
    uint64 Guid = static_cast<uint64>(BankerGuid);
    FMemory::Memcpy(Data.GetData(), &Guid, 8);

    WorldSocket->SendPacket(WowOpcode::CMSG_BANKER_ACTIVATE, Data);
    UE_LOG(LogWowNet, Log, TEXT("Sent CMSG_BANKER_ACTIVATE for NPC %llu"), Guid);
}

void UWowConnectionManager::SendGetMailList(int64 MailboxGuid)
{
    if (!WorldSocket.IsValid() || State != EWowSessionState::WorldInGame) return;
    if(!MailboxGuid || PacketHandler.MailListPending || PacketHandler.PendingMailAction>=0 || PacketHandler.MailRecoveryRevision) return;
    PacketHandler.MailListPending=true; PacketHandler.NextMailQuery=FPlatformTime::Seconds()+60;

    TArray<uint8> Data;
    Data.SetNumUninitialized(8);
    const uint64 Guid = static_cast<uint64>(MailboxGuid);
    FMemory::Memcpy(Data.GetData(), &Guid, 8);

    WorldSocket->SendPacket(WowOpcode::CMSG_GET_MAIL_LIST, Data);
    UE_LOG(LogWowNet, Log, TEXT("Sent CMSG_GET_MAIL_LIST for mailbox %llu"), Guid);
}

void UWowConnectionManager::SendQuestAccept(int64 QuestGiverGuid, int32 QuestId)
{
    if (!WorldSocket.IsValid() || State != EWowSessionState::WorldInGame) return;

    auto& Offer = PacketHandler.QuestDetails;
    const bool bShared = Offer.GetSharingPlayer(PacketHandler.EntityManager.LocalPlayerGuid) &&
        Offer.QuestGiverGuid == uint64(QuestGiverGuid) && Offer.QuestId == uint32(QuestId);
    if (bShared && Offer.bShareResponseSent) return;
    const auto Data = BuildQuestAcceptPacket(uint64(QuestGiverGuid), uint32(QuestId), &Offer);
    if (bShared) Offer.bShareResponseSent = true;

    WorldSocket->SendPacket(WowOpcode::CMSG_QUESTGIVER_ACCEPT_QUEST, Data);
    UE_LOG(LogWowNet, Log, TEXT("Accept quest %d from questgiver %lld"), QuestId, QuestGiverGuid);
}

void UWowConnectionManager::SendQuestChooseReward(int64 QuestGiverGuid, int32 QuestId, int32 RewardChoice)
{
    if (!WorldSocket.IsValid() || State != EWowSessionState::WorldInGame) return;

    TArray<uint8> Data;
    Data.Reserve(16);

    // uint64 questgiver_guid, uint32 quest_id, uint32 reward_choice
    uint64 QGuid = static_cast<uint64>(QuestGiverGuid);
    Data.SetNumUninitialized(8);
    FMemory::Memcpy(Data.GetData(), &QGuid, 8);

    uint32 QId = static_cast<uint32>(QuestId);
    Data.SetNumUninitialized(Data.Num() + 4);
    FMemory::Memcpy(Data.GetData() + 8, &QId, 4);

    uint32 RChoice = static_cast<uint32>(RewardChoice);
    Data.SetNumUninitialized(Data.Num() + 4);
    FMemory::Memcpy(Data.GetData() + 12, &RChoice, 4);

    WorldSocket->SendPacket(WowOpcode::CMSG_QUESTGIVER_CHOOSE_REWARD, Data);
    UE_LOG(LogWowNet, Log, TEXT("Choose quest reward %d for quest %d from questgiver %lld"), RewardChoice, QuestId, QuestGiverGuid);
}

void UWowConnectionManager::SendRawPacket(uint32 Opcode, const TArray<uint8>& Data)
{
    if (!WorldSocket.IsValid()) return;
    if (Opcode == WowOpcode::MSG_GUILD_PERMISSIONS && Data.IsEmpty())
    {
        PacketHandler.RequestGuildPermissions();
        return;
    }
    WorldSocket->SendPacket(Opcode, Data);
}

bool UWowConnectionManager::SendLagReport(uint32 ReportType, const FVector& Position)
{
    if (ReportType >= 6 || State != EWowSessionState::WorldInGame ||
        !WorldSocket.IsValid() || !WorldSocket->bRunning.Load() || !PacketHandler.EntityManager.GetLocalPlayer() ||
        PacketHandler.CurrentMapId == MAX_uint32 || Position.ContainsNaN() ||
        Position.GetAbsMax() > TNumericLimits<float>::Max())
        return false;

    TArray<uint8> Data;
    Data.Reserve(20);
    const auto Append = [&Data](const auto& Value)
    {
        Data.Append(reinterpret_cast<const uint8*>(&Value), sizeof(Value));
    };
    Append(ReportType);
    Append(PacketHandler.CurrentMapId);
    Append(float(Position.X));
    Append(float(Position.Y));
    Append(float(Position.Z));
    WorldSocket->SendPacket(WowOpcode::CMSG_GM_REPORT_LAG, Data);
    return true;
}

void UWowConnectionManager::SendNameQuery(int64 Guid)
{
    if (!WorldSocket.IsValid() || State != EWowSessionState::WorldInGame) return;

    TArray<uint8> Data;
    Data.SetNumUninitialized(8);
    uint64 G = static_cast<uint64>(Guid);
    FMemory::Memcpy(Data.GetData(), &G, 8);

    WorldSocket->SendPacket(WowOpcode::CMSG_NAME_QUERY, Data);
    UE_LOG(LogWowNet, Verbose, TEXT("Sent name query for GUID %lld"), Guid);
}

void UWowConnectionManager::SendCreatureQuery(int32 Entry, int64 Guid)
{
    if (!WorldSocket.IsValid() || State != EWowSessionState::WorldInGame) return;
    const uint32 CreatureEntry = static_cast<uint32>(Entry);
    if (PacketHandler.CreatureQueryDetails.Contains(CreatureEntry) ||
        !WorldSocket->BeginCreatureQuery(CreatureEntry, FPlatformTime::Seconds())) return;

    TArray<uint8> Data;
    Data.Reserve(12);

    // Entry (uint32)
    Data.Append(reinterpret_cast<const uint8*>(&CreatureEntry), 4);

    // GUID (uint64)
    uint64 G = static_cast<uint64>(Guid);
    Data.Append(reinterpret_cast<const uint8*>(&G), 8);

    WorldSocket->SendPacket(WowOpcode::CMSG_CREATURE_QUERY, Data);
    UE_LOG(LogWowNet, Verbose, TEXT("Sent creature query for Entry %d, GUID %lld"), Entry, Guid);
}

void UWowConnectionManager::SendTextEmote(int32 EmoteTextId, int64 InTargetGuid)
{
    if (!WorldSocket.IsValid() || State != EWowSessionState::WorldInGame) return;

    TArray<uint8> Data;
    Data.Reserve(16);

    // EmoteTextId (uint32) — from EmotesText.dbc
    uint32 TextEmoteId = static_cast<uint32>(EmoteTextId);
    Data.Append(reinterpret_cast<const uint8*>(&TextEmoteId), 4);

    // EmoteNum (uint32) — always 0 for client-sent emotes
    uint32 EmoteNum = 0;
    Data.Append(reinterpret_cast<const uint8*>(&EmoteNum), 4);

    // TargetGuid (uint64) — 0 for untargeted emotes
    uint64 EmoteTargetGuid = static_cast<uint64>(InTargetGuid);
    Data.Append(reinterpret_cast<const uint8*>(&EmoteTargetGuid), 8);

    WorldSocket->SendPacket(WowOpcode::CMSG_TEXT_EMOTE, Data);
    UE_LOG(LogWowNet, Log, TEXT("Sent text emote: EmoteTextId=%d, Target=%lld"), EmoteTextId, InTargetGuid);
}

TArray<uint8> UWowConnectionManager::BuildLearnTalentPacket(uint32 TalentId,uint32 Rank,uint64 PetGuid)
{
    TArray<uint8> Data; if(!TalentId || Rank>4) return Data;
    if(PetGuid) Data.Append(reinterpret_cast<const uint8*>(&PetGuid),8);
    Data.Append(reinterpret_cast<const uint8*>(&TalentId),4); Data.Append(reinterpret_cast<const uint8*>(&Rank),4); return Data;
}
TArray<uint8> UWowConnectionManager::BuildPreviewTalentsPacket(const TArray<FWowTalentInfo>& Talents,uint64 PetGuid)
{
    TArray<uint8> Data; if(Talents.IsEmpty() || Talents.Num()>128) return Data;
    for(const auto& Talent:Talents) if(!Talent.TalentId || Talent.Rank>4) return Data;
    if(PetGuid) Data.Append(reinterpret_cast<const uint8*>(&PetGuid),8);
    const uint32 Count=Talents.Num(); Data.Append(reinterpret_cast<const uint8*>(&Count),4);
    for(const auto& Talent:Talents) { const uint32 Rank=Talent.Rank; Data.Append(reinterpret_cast<const uint8*>(&Talent.TalentId),4); Data.Append(reinterpret_cast<const uint8*>(&Rank),4); }
    return Data;
}
void UWowConnectionManager::SendLearnTalent(int32 TalentId,int32 RequestedRank)
{
    const auto Data=BuildLearnTalentPacket(TalentId,RequestedRank); if(Data.IsEmpty()) return;
    SendRawPacket(WowOpcode::CMSG_LEARN_TALENT,Data);
}
void UWowConnectionManager::SendLearnPetTalent(uint32 TalentId,uint32 Rank)
{
    const uint64 Guid=PacketHandler.PetActionBar.PetGuid; if(!Guid) return;
    const auto Data=BuildLearnTalentPacket(TalentId,Rank,Guid); if(!Data.IsEmpty()) SendRawPacket(0x47A,Data);
}
void UWowConnectionManager::SendLearnPreviewTalents(const TArray<FWowTalentInfo>& Talents,bool Pet)
{
    const uint64 Guid=Pet?PacketHandler.PetActionBar.PetGuid:0; if(Pet && !Guid) return;
    const auto Data=BuildPreviewTalentsPacket(Talents,Guid); if(!Data.IsEmpty()) SendRawPacket(Pet?0x4C2:0x4C1,Data);
}

void UWowConnectionManager::ResetCharacterState()
{
    PendingItemBinding.Reset();
    CancelDeferredItemAction();
    LastResumedItemAction.Reset();
    PacketHandler.CurrentDuel.Clear();
    PacketHandler.ResetCinematic();
    PacketHandler.Calendar = {};
    PacketHandler.ResetLocalSheathRequest();
    PacketHandler.PetActionBar = FWowPetActionBarState();
    PacketHandler.ResetVehiclePassengerEjections();
    PacketHandler.EntityManager.Clear();
    PacketHandler.EntityManager.LocalPlayerGuid = 0;
    TargetGuid = 0;
    SelectionHistory = {};
    ActionBarPage = 1;
    CursorPayload = FCursorPayloadState();
    PacketHandler.LocalAutoRepeatSpell = 0;
    PacketHandler.LocalMeleeAttacking = false;
    PacketHandler.ResetLocalCombatResources();
    PacketHandler.SetLocalQueuedMeleeSpell(0);
    PacketHandler.KnownSpells.Reset();
    PacketHandler.SpellLearnOrder.Reset();
    ++PacketHandler.SpellBookRevision;
    PacketHandler.ActionButtons.Reset();
    PacketHandler.bActionButtonsPending = false;
    PacketHandler.bHasActionButtonSnapshot = false;
    PacketHandler.bHasInitialSpellSnapshot = false;
    PacketHandler.QuestLog.Reset();
    PacketHandler.ResetTalentState();
    PacketHandler.Reputations.Reset();
    PacketHandler.ForcedReactions.Reset();
    PacketHandler.ResetSpellCooldowns();
    PacketHandler.CombatHistory.Reset();
    PacketHandler.Casts.Reset();
    PacketHandler.RecentSpellLaunches.Reset();
    PendingGroundSpell = 0;
    PendingFriendlySpell = 0;
    PendingVehicleGroundSlot = INDEX_NONE;
    PendingVehicleGroundCaster = 0;
    PendingPetGroundSpell.Reset();
    PacketHandler.CastFailures.Reset();
    PacketHandler.LocalCastRequests.Reset();
    PacketHandler.HasPendingAttackCast = false;
    PacketHandler.ResetSpellModifiers();
    PacketHandler.ResetServerMotd();
    CancelGlyphUse();
    CancelItemSpell();
    PacketHandler.ResetGroupState();
    PacketHandler.ResetChannels();
    PacketHandler.ResetAreaSpiritHealer();
    PacketHandler.ResetTickets();
    PacketHandler.ResetMapState();
    PacketHandler.ClearInstanceLockWarning();
    PacketHandler.ResetGossipState();
    PacketHandler.ResetPetitionState();
    PacketHandler.Merchant.Clear();
    PacketHandler.CurrentBankerGuid = 0;
    ResetMailState();
    ResetTradeState();
    PacketHandler.CloseAuctionHouse();
    PacketHandler.ResetLootState();
    PacketHandler.ResetContacts();
    PacketHandler.ResetEquipmentSets();
    PacketHandler.CompletedQuests.Reset();
    PacketHandler.ResetQuestResetTimer();
    PacketHandler.ResetTotems();
    PacketHandler.ResetItemText();
    PacketHandler.ResetSocketGems();
    PacketHandler.ResetThreatState();
    PacketHandler.ResetLocalStandState();
    PacketHandler.Barber = {};
    RepairCursor = false;
    PacketHandler.GuildCanRepair = false;
    PacketHandler.GuildRepairRequested = false;
    PacketHandler.GuildRepairId = 0;
    PacketHandler.GuildWithdrawMoney = 0;
    PacketHandler.ResetGuildState();
    PacketHandler.ResetInspectState();
    PacketHandler.ArenaIdentities.Reset();
    PacketHandler.ResetPvpState();
    PacketHandler.ResetLfgState();
    PacketHandler.ResetAchievementState();
    PacketHandler.ItemRefunds.Empty();
    PacketHandler.RequestedItemRefunds.Empty();
    PacketHandler.TotalPlayedTime = 0;
    PacketHandler.PlayedTimeReceived = 0;
    PacketHandler.PlayedTimeRequested = false;
    PacketHandler.WeaponProficiency = PacketHandler.ArmorProficiency = 0;
    PacketHandler.HasWeaponProficiency = PacketHandler.HasArmorProficiency = false;
}

void UWowConnectionManager::Disconnect()
{
    if (const auto ClosingWorld = MoveTemp(WorldSocket)) ClosingWorld->Disconnect();
    if (const auto ClosingAuth = MoveTemp(AuthSocket)) ClosingAuth->Disconnect();
    PacketHandler.OnSendPacket.Unbind();

    PacketHandler.AccountDataTimes = {};
    PacketHandler.RealmAddonRules.Reset();
    PacketHandler.ResetTutorialFlags();
    PacketHandler.ResetChatComplaintState();
    PacketHandler.ResetMirrorTimers();
    bCharacterCreatePending = false;
    PacketHandler.ResetRealmClock();
    PacketHandler.LearnedDanceMoves = 0;
    ResetCharacterState();
    // The gameplay controller stays bound across realm connections. Remove
    // only the two listeners installed by this manager for the pending login.
    if (EnterWorldHandle.IsValid()) PacketHandler.OnLoginVerifyWorld.Remove(EnterWorldHandle);
    if (LoginRejectedHandle.IsValid()) PacketHandler.OnLoginRejected.Remove(LoginRejectedHandle);
    EnterWorldHandle.Reset();
    LoginRejectedHandle.Reset();
    LoginRejection.Reset();
    SessionKey.Empty();
    CachedRealms.Empty();
    CachedCharacters.Empty();
    CachedAccountName.Empty();
    CurrentRealmName.Empty();

    SetState(EWowSessionState::Disconnected);
}
