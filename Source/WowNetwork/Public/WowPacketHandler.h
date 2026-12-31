#pragma once
#include "CoreMinimal.h"
#include "Misc/DateTime.h"
#include "WowOpcodes.h"
#include "WowEntityManager.h"
#include "WowWardenHandler.h"
#include "WowCombatLog.h"
#include "WowPvpState.h"
#include "WowPetitionState.h"
#include "WowLfgState.h"
#include "WowAchievementState.h"
#include "WowSpellLaunch.h"
#include "WowEquipmentSet.h"
#include "WowInventoryFailure.h"
#include "WowRealmAddonRules.h"
#include "WowAuctionHouse.h"
#include "WowCalendar.h"
#include "WowBarberSession.h"
#include "WowTicketState.h"

struct FSpellDbcEntry;

DECLARE_DELEGATE_OneParam(FOnWowCombatLog,const FWowCombatEntry&);
DECLARE_DELEGATE_RetVal_OneParam(uint32,FOnWowCombatFlags,uint64);
DECLARE_DELEGATE_FiveParams(FOnWowCastResult,uint64,uint32,uint8,bool,uint8);
DECLARE_DELEGATE_FourParams(FOnWowCastState,uint64,uint32,uint8,uint8);
DECLARE_DELEGATE(FOnWowActionStateChanged);

DECLARE_MULTICAST_DELEGATE_FiveParams(FOnLoginVerifyWorld, uint32 /*MapId*/, float /*X*/, float /*Y*/, float /*Z*/, float /*Orientation*/);
DECLARE_MULTICAST_DELEGATE_OneParam(FOnWowLoginRejected, uint8 /*Reason*/);
DECLARE_MULTICAST_DELEGATE_TwoParams(FOnWowInstanceError, uint32 /*MapId*/, const FString& /*TextKey*/);
DECLARE_MULTICAST_DELEGATE_OneParam(FOnWowAreaMessage, const FString& /*Message*/);
DECLARE_MULTICAST_DELEGATE_OneParam(FOnWowBootTimer, bool /*Active*/);
DECLARE_MULTICAST_DELEGATE(FOnRealmClockChanged);

enum class EWowMirrorTimerEvent : uint8
{
    Start,
    Pause,
    Stop
};

struct FWowMirrorTimer
{
    static constexpr uint32 SlotCount = 3;
    double ValueMilliseconds = 0.0;
    int32 MaximumMilliseconds = 0;
    int32 Scale = 0;
    bool bPaused = false;
    uint32 SpellId = 0;
    double UpdatedAt = 0.0;

    double ProgressAt(double Now) const
    {
        if (bPaused) return ValueMilliseconds;
        return ValueMilliseconds + FMath::FloorToDouble(FMath::Max(0.0, Now - UpdatedAt) * 1000.0) * Scale;
    }
};

DECLARE_MULTICAST_DELEGATE_TwoParams(FOnMirrorTimer, EWowMirrorTimerEvent, uint32 /*Slot*/);

struct FWowRealmClock
{
    int32 MinuteOfDay;
    float MinutesPerSecond;
    double ReceivedAt;
    TOptional<FDateTime> CalendarDate;

    double MinutesAt(double RealSeconds) const
    {
        return FMath::Fmod(MinuteOfDay + FMath::Max(0., RealSeconds - ReceivedAt) * MinutesPerSecond, 1440.);
    }

    WOWNETWORK_API int32 DayAt(double RealSeconds) const;
};
DECLARE_MULTICAST_DELEGATE_EightParams(FOnChatMessage, uint8 /*Type*/, uint32 /*Language*/, uint64 /*SenderGuid*/, const FString& /*SenderName*/, const FString& /*Message*/, const FString& /*Channel*/, uint32 /*Achievement*/, uint32 /*SenderContext*/);
DECLARE_MULTICAST_DELEGATE_FourParams(FOnSpellStart, uint64 /*CasterGuid*/, uint32 /*SpellId*/, uint32 /*CastFlags*/, int32 /*CastTime*/);
DECLARE_MULTICAST_DELEGATE_ThreeParams(FOnSpellGo, uint64 /*CasterGuid*/, uint32 /*SpellId*/, uint32 /*CastFlags*/);
DECLARE_MULTICAST_DELEGATE_OneParam(FOnSpellLaunch,const FWowSpellLaunch&);
DECLARE_MULTICAST_DELEGATE_ThreeParams(FOnSpellFailure, uint64 /*CasterGuid*/, uint32 /*SpellId*/, uint8 /*FailureReason*/);
DECLARE_MULTICAST_DELEGATE_TwoParams(FOnSpellCooldown, uint32 /*SpellId*/, float /*Duration*/);
DECLARE_MULTICAST_DELEGATE_FourParams(FOnAttackerStateUpdate, uint64 /*AttackerGuid*/, uint64 /*TargetGuid*/, uint32 /*HitInfo*/, uint32 /*Damage*/);
DECLARE_MULTICAST_DELEGATE_TwoParams(FOnAttackStart, uint64 /*AttackerGuid*/, uint64 /*VictimGuid*/);
DECLARE_MULTICAST_DELEGATE_TwoParams(FOnAttackStop, uint64 /*AttackerGuid*/, uint64 /*VictimGuid*/);
DECLARE_MULTICAST_DELEGATE_FourParams(FOnLootOpened, uint64 /*LootGuid*/, uint8 /*LootType*/, uint32 /*Gold*/, const TArray<FWowLootItem>& /*Items*/);
DECLARE_MULTICAST_DELEGATE(FOnLootClosed);
DECLARE_MULTICAST_DELEGATE_OneParam(FOnInventoryFailure, const FWowInventoryFailure&);
DECLARE_MULTICAST_DELEGATE_OneParam(FOnLootSourceReleased, uint64 /*LootGuid*/);
DECLARE_MULTICAST_DELEGATE_TwoParams(FOnVendorOpened, uint64 /*VendorGuid*/, const TArray<FWowVendorItem>& /*Items*/);
DECLARE_MULTICAST_DELEGATE(FOnVendorUpdated);
DECLARE_MULTICAST_DELEGATE_TwoParams(FOnVendorError,uint8 /*Code*/,bool /*Sale*/);
DECLARE_MULTICAST_DELEGATE_OneParam(FOnMailListReceived, const TArray<FWowMailMessage>& /*Mail*/);
DECLARE_MULTICAST_DELEGATE_OneParam(FOnMailResult,const FWowMailResult&);
DECLARE_MULTICAST_DELEGATE(FOnMailStateChanged);
DECLARE_MULTICAST_DELEGATE_TwoParams(FOnMailLockItems,int32,uint64);
DECLARE_MULTICAST_DELEGATE_OneParam(FOnMailClientError,const FString&);
DECLARE_MULTICAST_DELEGATE_OneParam(FOnTradeClientError,const FString&);
DECLARE_MULTICAST_DELEGATE_OneParam(FOnMailboxShown, uint64 /*MailboxGuid*/);
DECLARE_MULTICAST_DELEGATE_OneParam(FOnTradeUpdated, const FWowTradeState& /*TradeState*/);
DECLARE_MULTICAST_DELEGATE_OneParam(FOnDuelUpdated, const FWowDuelState& /*DuelState*/);
DECLARE_MULTICAST_DELEGATE_OneParam(FOnPetBarUpdated, const FWowPetActionBarState& /*PetActionBar*/);
DECLARE_MULTICAST_DELEGATE_TwoParams(FOnPetSpellNotice, uint32 /*Spell*/, bool /*Learned*/);
DECLARE_MULTICAST_DELEGATE_OneParam(FOnBankOpened, uint64 /*BankerGuid*/);
DECLARE_MULTICAST_DELEGATE_OneParam(FOnQuestDialog, const FWowQuestDetails& /*QuestDetails*/);
DECLARE_MULTICAST_DELEGATE_OneParam(FOnQuestRewardDialog, const FWowQuestDetails& /*QuestDetails*/);
DECLARE_DELEGATE_TwoParams(FOnSendPacket, uint32 /*Opcode*/, const TArray<uint8>& /*Data*/);
DECLARE_MULTICAST_DELEGATE_OneParam(FOnOpcodeReceived, uint16 /*Opcode*/);
DECLARE_MULTICAST_DELEGATE_OneParam(FOnQuestAccepted, uint32 /*QuestId*/);
DECLARE_MULTICAST_DELEGATE_OneParam(FOnQuestComplete, uint32 /*QuestId*/);
DECLARE_MULTICAST_DELEGATE_TwoParams(FOnQuestRewarded, uint32 /*QuestId*/, uint32 /*Experience*/);
DECLARE_MULTICAST_DELEGATE(FOnTalentsUpdated);
DECLARE_MULTICAST_DELEGATE(FOnFriendListUpdated);
DECLARE_MULTICAST_DELEGATE(FOnGuildRosterUpdated);
DECLARE_MULTICAST_DELEGATE(FOnGroupUpdated);
DECLARE_MULTICAST_DELEGATE_OneParam(FOnRaidTargetsUpdated, const FWowRaidTargetState& /*RaidTargets*/);
DECLARE_MULTICAST_DELEGATE_OneParam(FOnReadyCheckUpdated, const FWowReadyCheckState& /*ReadyCheck*/);
DECLARE_MULTICAST_DELEGATE_OneParam(FOnGroupInviteReceived, const FString& /*InviterName*/);
DECLARE_MULTICAST_DELEGATE_ThreeParams(FOnPartyCommandResult, uint8 /*Command*/, const FString& /*PlayerName*/, uint8 /*Result*/);
DECLARE_MULTICAST_DELEGATE_TwoParams(FOnTaxiNodesShown, uint64 /*NpcGuid*/, uint32 /*CurrentNodeId*/);
DECLARE_MULTICAST_DELEGATE_OneParam(FOnTaxiActivateReply, uint8 /*Result*/);
DECLARE_MULTICAST_DELEGATE_FiveParams(FOnTeleportRequest, uint64 /*Guid*/, uint32 /*OrderCounter*/, uint32 /*Time*/, FVector /*Position*/, float /*Orientation*/);
DECLARE_MULTICAST_DELEGATE_OneParam(FOnLocalMonsterMove, const FWowMovementInfo&);
DECLARE_MULTICAST_DELEGATE_TwoParams(FOnLocalFlightPermissionChanged, bool /*bCanFly*/, FWowMovementInfo& /*Movement*/);
DECLARE_MULTICAST_DELEGATE_TwoParams(FOnLocalRootChanged, bool /*bRooted*/, FWowMovementInfo& /*Movement*/);
DECLARE_MULTICAST_DELEGATE_TwoParams(FOnLocalCollisionHeightChanged, float /*Height*/, FWowMovementInfo& /*Movement*/);
DECLARE_MULTICAST_DELEGATE_TwoParams(FOnLocalSurfaceEffectsChanged, uint32 /*Flags*/, FWowMovementInfo& /*Movement*/);
DECLARE_MULTICAST_DELEGATE_SixParams(FOnMapTransfer, uint32 /*MapId*/, float /*X*/, float /*Y*/, float /*Z*/, float /*Orientation*/, uint32 /*TransportEntry*/);
DECLARE_MULTICAST_DELEGATE(FOnPlayerDeath);
DECLARE_MULTICAST_DELEGATE_OneParam(FOnEntityDeath, uint64 /*Guid*/);
DECLARE_MULTICAST_DELEGATE_OneParam(FOnArenaUnitDestroyed, uint64 /*Guid*/);
DECLARE_MULTICAST_DELEGATE_OneParam(FOnCorpseReclaimDelay, float /*DelayInSeconds*/);
DECLARE_MULTICAST_DELEGATE_OneParam(FOnResurrectRequest, const FString& /*RequesterName*/);
DECLARE_MULTICAST_DELEGATE_FourParams(FOnPlayerTeleport, uint32 /*MapId*/, float /*X*/, float /*Y*/, float /*Z*/);
DECLARE_MULTICAST_DELEGATE_TwoParams(FOnPlayerNameReceived, uint64 /*Guid*/, const FString& /*Name*/);
DECLARE_MULTICAST_DELEGATE_ThreeParams(FOnCreatureNameReceived, uint32 /*Entry*/, const FString& /*Name*/, const FString& /*Title*/);
DECLARE_MULTICAST_DELEGATE(FOnPlayerInventoryUpdate);
DECLARE_MULTICAST_DELEGATE_OneParam(FOnUnitHealthUpdate, uint64 /*EntityGuid*/);
DECLARE_MULTICAST_DELEGATE_OneParam(FOnUnitPowerUpdate, uint64 /*EntityGuid*/);
DECLARE_MULTICAST_DELEGATE_TwoParams(FOnEmote, uint64 /*EntityGuid*/, uint32 /*EmoteId*/);
DECLARE_MULTICAST_DELEGATE_OneParam(FOnLevelUp, uint32 /*NewLevel*/);
DECLARE_MULTICAST_DELEGATE_TwoParams(FOnXPGain, uint32 /*Amount*/, uint8 /*Type*/);
struct FWowExperienceGain
{
    uint64 Victim=0;
    uint32 Amount=0, Base=0;
    uint8 Kind=0;
    float GroupRate=1;
    bool Recruit=false;
};
DECLARE_MULTICAST_DELEGATE_OneParam(FOnExperienceGain, const FWowExperienceGain&);
DECLARE_MULTICAST_DELEGATE_TwoParams(FOnExplorationExperience, uint32 /*AreaId*/, uint32 /*Experience*/);
DECLARE_MULTICAST_DELEGATE_FiveParams(FOnBindPointUpdate, float /*X*/, float /*Y*/, float /*Z*/, uint32 /*MapId*/, uint32 /*AreaId*/);
DECLARE_MULTICAST_DELEGATE_TwoParams(FOnPlayerBound, uint64 /*Binder*/, uint32 /*Area*/);
DECLARE_MULTICAST_DELEGATE_OneParam(FOnDirectSound, uint32 /*SoundKit*/);
DECLARE_MULTICAST_DELEGATE_ThreeParams(FOnWeatherUpdate, uint32 /*WeatherType*/, float /*Grade*/, uint8 /*Sound*/);
DECLARE_MULTICAST_DELEGATE_ThreeParams(FOnWorldStatesInit, uint32 /*MapId*/, uint32 /*AreaId*/, uint32 /*SubAreaId*/);
DECLARE_MULTICAST_DELEGATE_TwoParams(FOnWorldStateUpdate, uint32 /*Field*/, uint32 /*Value*/);
DECLARE_MULTICAST_DELEGATE_TwoParams(FOnProficiencySet, uint8 /*ItemClass*/, uint32 /*ItemSubclassMask*/);
DECLARE_MULTICAST_DELEGATE_ThreeParams(FOnGossipMessage, uint64 /*NpcGuid*/, uint32 /*TextId*/, uint32 /*MenuId*/);
DECLARE_MULTICAST_DELEGATE_OneParam(FOnGossipMenu, const FWowGossipMenu&);
DECLARE_MULTICAST_DELEGATE(FOnQuestLogChanged);
DECLARE_MULTICAST_DELEGATE_TwoParams(FOnPlayedTime, uint32 /*Total*/, uint32 /*ThisLevel*/);
DECLARE_MULTICAST_DELEGATE_OneParam(FOnInitialSpells, const TArray<uint32>& /*SpellIds*/);
DECLARE_MULTICAST_DELEGATE_OneParam(FOnKnownSpellRemoved, uint32 /*SpellId*/);
DECLARE_MULTICAST_DELEGATE(FOnActionButtonsUpdated);
DECLARE_DELEGATE_TwoParams(FOnWowAttackModeChanged, bool /* Ranged */, bool /* Active */);

struct FWowGuildBankItem
{
    uint32 ItemId = 0;
    uint32 Count = 0;
    uint32 Flags = 0;
    int32 RandomPropertyId = 0;
    uint32 RandomPropertySeed = 0;
    uint32 Enchantment = 0;
    uint32 SocketEnchants[3] = {};
    uint8 Charges = 0;

    bool operator==(const FWowGuildBankItem& Other) const
    {
        return ItemId == Other.ItemId && Count == Other.Count && Flags == Other.Flags &&
            RandomPropertyId == Other.RandomPropertyId && RandomPropertySeed == Other.RandomPropertySeed &&
            Enchantment == Other.Enchantment && Charges == Other.Charges &&
            SocketEnchants[0] == Other.SocketEnchants[0] && SocketEnchants[1] == Other.SocketEnchants[1] &&
            SocketEnchants[2] == Other.SocketEnchants[2];
    }
};

// Simple byte-stream reader for packet payloads
struct FPacketReader
{
    const uint8* Data;
    int32 Size;
    int32 Pos = 0;

    FPacketReader(const TArray<uint8>& InData) : Data(InData.GetData()), Size(InData.Num()) {}
    FPacketReader(const uint8* InData, int32 InSize) : Data(InData), Size(InSize) {}

    bool CanRead(int32 Bytes) const { return Pos + Bytes <= Size; }
    int32 Remaining() const { return Size - Pos; }

    uint8 ReadU8() { return CanRead(1) ? Data[Pos++] : 0; }
    uint16 ReadU16()
    {
        if (!CanRead(2)) return 0;
        uint16 V = Data[Pos] | (uint16(Data[Pos + 1]) << 8);
        Pos += 2;
        return V;
    }
    uint32 ReadU32()
    {
        if (!CanRead(4)) return 0;
        uint32 V;
        FMemory::Memcpy(&V, Data + Pos, 4);
        Pos += 4;
        return V;
    }
    uint64 ReadU64()
    {
        if (!CanRead(8)) return 0;
        uint64 V;
        FMemory::Memcpy(&V, Data + Pos, 8);
        Pos += 8;
        return V;
    }
    float ReadFloat()
    {
        if (!CanRead(4)) return 0.0f;
        float V;
        FMemory::Memcpy(&V, Data + Pos, 4);
        Pos += 4;
        return V;
    }
    FString ReadCString()
    {
        const int32 Start=Pos;
        while (Pos < Size && Data[Pos] != 0) ++Pos;
        const FUTF8ToTCHAR Text(reinterpret_cast<const ANSICHAR*>(Data+Start),Pos-Start);
        if (Pos < Size) Pos++; // skip null
        return FString(Text.Length(),Text.Get());
    }
    void Skip(int32 Bytes) { Pos = FMath::Min(Pos + Bytes, Size); }

    // Read packed GUID (variable-length encoding)
    uint64 ReadPackedGuid()
    {
        uint8 Mask = ReadU8();
        uint64 Guid = 0;
        for (int32 i = 0; i < 8; ++i)
        {
            if (Mask & (1 << i))
            {
                Guid |= static_cast<uint64>(ReadU8()) << (i * 8);
            }
        }
        return Guid;
    }
};

class WOWNETWORK_API FWowPacketHandler
{
public:
    FWowPacketHandler();
    FWowRealmAddonRules RealmAddonRules;

    /** Handle an incoming server packet (called from game thread) */
    void HandlePacket(uint16 Opcode, const TArray<uint8>& Data);

    /** Entity manager — tracks all objects in the world */
    FWowEntityManager EntityManager;
    FWowCombatHistory CombatHistory;
    struct FThreatSituation
    {
        bool bTanking = false;
        uint8 Status = 0;
        uint8 RawPercent = 0;
        float ScaledPercent = 0;
        int32 Threat = 0;
    };
    struct FThreatEvents { TSet<uint64> Lists, Situations; };
    TOptional<FThreatSituation> FindThreatSituation(uint64 ParticipantGuid, uint64 MobGuid) const;
    TOptional<uint8> FindThreatStatus(uint64 ParticipantGuid) const;
    FThreatEvents TakeThreatEvents();
    void ResetThreatState();
    FOnWowCombatLog OnCombatLog;
    FOnWowCombatLog OnDirectCastFailureMessage;
    FOnWowCombatFlags OnResolveCombatFlags;
    FOnWowCastResult OnCastResult;
    FOnWowCastState OnCastState;
    uint8 GetComboPoints(uint64 TargetGuid) const
    {
        return TargetGuid != 0 && TargetGuid == ComboTargetGuid ? ComboPoints : 0;
    }
    FSimpleMulticastDelegate OnComboPointsUpdated;
    FSimpleMulticastDelegate OnPetComboPointsUpdated;
    struct FCast {uint32 Spell=0; uint8 Counter=0; double Started=0,Ends=0; bool Channel=false;};
    TMap<uint64,FWowSpellLaunch> RecentSpellLaunches;
    TMap<uint64,FCast> Casts;
    // Wrath reports a local rejection privately and then broadcasts the same cast.
    enum class ECastFailurePacket : uint8 { Private=1, Failure=2, FailedOther=4 };
    struct FCastFailure
    {
        uint32 Spell = 0;
        uint8 Counter = 0;
        uint8 Received = 0;
        bool bCorrelated = false;
        bool bReported = false;
        bool bPrivateSuppressesMessage = false;
        bool bDirectMessageReported = false;
        bool bHiddenRequest = false;
    };
    TMap<uint64,FCastFailure> CastFailures;
    TMap<uint8,uint32> LocalCastRequests;
    uint8 PendingAttackCounter=0;
    bool HasPendingAttackCast=false;
    bool LocalMeleeAttacking=false;
    uint16 LocalSwingError = 0;
    double NextSwingErrorAt = 0;
    const char* PollMeleeSwingError(double Now);
    struct FRuneSlot
    {
        uint8 Type = 0;
        double Started = 0;
        double Deadline = 0;
        double Duration = 0;
    };
    static constexpr int32 MaxRunes = 6;
    FRuneSlot Runes[MaxRunes] = {{0}, {0}, {1}, {1}, {2}, {2}};
    uint8 RuneCount = MaxRunes;
    DECLARE_MULTICAST_DELEGATE_TwoParams(FRunePowerChanged, int32, bool);
    DECLARE_MULTICAST_DELEGATE_OneParam(FRuneTypeChanged, int32);
    FRunePowerChanged OnRunePowerChanged;
    FRuneTypeChanged OnRuneTypeChanged;
    void ResetLocalCombatResources();
    double GetRuneDuration(int32 Slot) const;
    void UpdateRuneTimers(double Now);
    bool HasSpellPower(const FWowUnitEntity& Caster, uint32 SpellId) const;
    uint32 LocalAutoRepeatSpell=0;
    uint32 LocalQueuedMeleeSpell=0;
    uint8 LocalQueuedMeleeCounter=0;
    FOnWowActionStateChanged OnActionStateChanged;
    void SetLocalQueuedMeleeSpell(uint32 Spell,uint8 Counter=0);
    bool IsLocalCurrentSpell(uint32 Spell) const;
    FOnWowAttackModeChanged OnAttackModeChanged;
    void RecordCombat(FWowCombatEntry Entry);

    /** Known spell IDs (populated from SMSG_INITIAL_SPELLS) */
    TSet<uint32> KnownSpells;
    // The first totem on each flyout depends on the order supplied by the server.
    TArray<uint32> SpellLearnOrder;
    uint32 SpellBookRevision = 0;

    /** Quest log entries */
    TArray<FWowQuestLogEntry> QuestLog;

    struct FItemTextDocument
    {
        uint64 Guid = 0;
        uint64 Creator = 0;
        uint32 Material = 0;
        FString Name;
        TArray<uint32> Pages;
        int32 Page = 0;
        bool bLetter = false;
    };
    FItemTextDocument ItemText;
    void ReadInventoryItem(uint8 Bag, uint8 Slot, uint64 ItemGuid);
    void ReadWorldItemText(uint64 Guid);
    void RefreshLetterRead(uint64 Guid);
    const FString* GetItemTextBody() const;
    bool HasNextItemTextPage() const;
    void MoveItemTextPage(int32 Delta);
    void CloseItemText();
    void ResetItemText();
    TSet<uint32> CompletedQuests;
    void QueryCompletedQuests();
    void StartQuestResetTimer(double Now);
    void RefreshQuestResetTimer(double Now);
    int32 QuestResetSeconds(double Now) const;
    void ResetQuestResetTimer();

    struct FTotemSlot
    {
        uint64 Guid = 0;
        uint32 SpellId = 0;
        uint32 DurationMs = 0;
        double Started = 0.;
        double TimeLeft(double Now) const { return FMath::Max(Started + DurationMs / 1000. - Now, 0.); }
    };
    static constexpr int32 TotemSlotCount = 4;
    const FTotemSlot* GetActiveTotem(uint8 Slot) const;
    void DestroyTotem(uint8 Slot);
    void ResetTotems();
    FWowGossipMenu GossipMenu;
    uint64 PendingBinderGuid=0;
    uint32 BindAreaId=0;
    bool bShowBinderConfirmation=false;
    void ResetGossipState();
    EWowGossipSelectionResult SubmitGossipOption(uint64 Revision, uint32 OptionId, bool bConfirmed);
    struct FQuestAcceptConfirmation
    {
        uint32 QuestId = 0;
        FString Title;
        uint64 PlayerGuid = 0;
        uint32 Revision = 0;
    } QuestAcceptConfirmation;
    bool ConfirmAcceptQuest();
    void DeclineQuestConfirmation();

    struct FStablePet
    {
        uint32 Number = 0;
        uint32 Entry = 0;
        uint32 Level = 0;
        FString Name;
    };
    struct FStableSnapshot
    {
        uint64 Guid = 0;
        uint8 Slots = 0;
        uint32 SelectedNumber = 0;
        bool bActionPending = false;
        TOptional<FStablePet> Active;
        TArray<FStablePet> Stored;

        const FStablePet* GetPet(int32 Index) const
        {
            if (Index == 0) return Active.IsSet() ? &Active.GetValue() : nullptr;
            return Index > 0 && Stored.IsValidIndex(Index - 1) ? &Stored[Index - 1] : nullptr;
        }
        int32 FindPetIndex(uint32 Number) const
        {
            if (!Number) return INDEX_NONE;
            if (Active.IsSet() && Active->Number == Number) return 0;
            const int32 Index = Stored.IndexOfByPredicate([Number](const FStablePet& Pet) { return Pet.Number == Number; });
            return Index == INDEX_NONE ? INDEX_NONE : Index + 1;
        }
        int32 GetSelectedIndex() const { return FindPetIndex(SelectedNumber); }
        bool HasEntry(uint32 Entry) const
        {
            return (Active.IsSet() && Active->Entry == Entry) || Stored.ContainsByPredicate([Entry](const FStablePet& Pet) { return Pet.Entry == Entry; });
        }
    };
    FStableSnapshot Stable;
    DECLARE_MULTICAST_DELEGATE_OneParam(FOnStableList, bool);
    DECLARE_MULTICAST_DELEGATE_OneParam(FOnStableResult, uint8);
    FOnStableList OnStableList;
    FOnStableResult OnStableResult;
    FSimpleMulticastDelegate OnStableClosed;
    void SetAmmo(uint32 ItemId);
    void RequestStableList(uint64 Guid);
    void RequestStableAction(uint16 Opcode, uint32 PetNumber = 0);
    void CloseStable();
    const FString* FindLocalPetName(uint64 Guid) const;
    DECLARE_MULTICAST_DELEGATE_OneParam(FOnLocalPetName, uint64);
    FOnLocalPetName OnLocalPetName;
    DECLARE_MULTICAST_DELEGATE_OneParam(FOnPetRenameRejected, uint32);
    FOnPetRenameRejected OnPetRenameRejected;
    bool CanRenameHunterPet() const;
    bool CanAbandonHunterPet() const;
    void RenameHunterPet(const FString& Name);
    void AbandonHunterPet();

    uint64 TalentWipeTrainerGuid = 0;
    DECLARE_MULTICAST_DELEGATE_OneParam(FOnTalentWipeOffer, uint32);
    FOnTalentWipeOffer OnTalentWipeOffer;
    FSimpleMulticastDelegate OnTalentWipeRejected;
    void ConfirmTalentWipe();

    struct FSummonOffer
    {
        uint64 Guid = 0;
        uint32 Area = 0;
        double ExpiresAt = 0;
    } SummonOffer;
    FSimpleMulticastDelegate OnSummonOffer;
    FSimpleMulticastDelegate OnSummonCancelled;
    double SummonTimeLeft() const;
    bool CanAcceptSummon() const;
    void RespondToSummon(bool bAccept);
    void ClearSummonOffer();
    void ResetHunterServices();
    void RequestTaxiNodeStatus(uint64 Guid);
    bool IsUndiscoveredTaxiNode(uint64 Guid) const;
    FWowQuestDetails QuestDetails;
    FWowLootState Loot;
    uint32 LootOpenSerial=0;
    TMap<uint32,FWowLootRoll> LootRolls;
    TArray<FWowLootRollEvent> LootRollEvents;
    TArray<FWowLootNotification> LootNotifications;
    uint32 NextLootNotification=1;
    void RecordLootNotification(FWowLootNotification Notice);
    uint32 NextLootRollEvent=1;
    TArray<uint64> MasterLootCandidates;
    uint64 PendingLootGuid=0,MasterLootGuid=0,LastLootErrorGuid=0;
    uint32 LootRollRevision=0,NextLootRollId=1,MasterLootRevision=0,LootErrorRevision=0;
    uint8 LastLootError=0;
    FWowLootRoll* FindLootRoll(uint64 Guid,uint32 Slot);
    void ResetLootState();
    void RecordLootRollEvent(FWowLootRollEvent Event);
    void ResetWorldQueryCaches();
    TOptional<uint32> ClientCacheVersion;
    uint64 LearnedDanceMoves = 0;
    TSet<uint32> RequestedItems;
    TSet<uint32> MissingItemTemplates;
    TSet<uint32> AppearanceOnlyItemQueries;
    DECLARE_MULTICAST_DELEGATE_OneParam(FOnItemTemplateReceived, uint32);
    FOnItemTemplateReceived OnItemTemplateReceived;
    TMap<uint32,FWowItemTemplate> ItemTemplates;
    FWowMerchantState Merchant;
    uint64 CurrentBankerGuid=0;
    TMap<uint64,FWowItemRefundInfo> ItemRefunds;
    TSet<uint64> RequestedItemRefunds;
    uint32 TotalPlayedTime=0;
    double PlayedTimeReceived=0;
    bool PlayedTimeRequested=false;
    int32 ItemRefundSeconds(uint64 Guid) const;
    uint32 WeaponProficiency=0,ArmorProficiency=0;
    bool HasWeaponProficiency=false,HasArmorProficiency=false;
    TMap<uint32,FWowQuestTemplate> QuestTemplates;
    uint32 QuestTemplateRevision = 0;
    TSet<uint32> RequestedQuestTemplates;
    void RefreshQuestLog();

    /** Known talents */
    TArray<FWowTalentInfo> Talents;
    TArray<FWowTalentGroup> TalentGroups;
    TArray<FWowTalentInfo> PetTalents;
    uint32 FreeTalentPoints=0,PetFreeTalentPoints=0;
    uint8 ActiveTalentGroup=0,PreviousTalentGroup=0;
    bool HasTalentInfo=false,HasPetTalentInfo=false;
    bool LastTalentPacketValid=false,LastTalentUpdateIsPet=false,LastTalentGroupChanged=false;
    uint64 TalentRevision=0;
    uint64 PlayerTalentRevision=0,PetTalentRevision=0;
    struct FInspectState
    {
        uint64 Guid=0;
        uint32 Revision=0,HonorRevision=0,FreePoints=0,TodayKills=0,YesterdayKills=0,TodayHonor=0,YesterdayHonor=0,LifetimeKills=0;
        uint8 Active=0;
        bool Ready=false,HonorReady=false;
        TArray<FWowTalentGroup> Groups;
        TMap<int32,FWowItemEntity> Items;
        struct FArena {uint32 Id=0,Rating=0,Games=0,Wins=0,Played=0,Personal=0;};
        FArena Arena[3];
    } Inspect;
    struct FArenaIdentity {uint32 Id=0,Size=0,Background=0,Emblem=0,EmblemColor=0,Border=0,BorderColor=0; FString Name;};
    TMap<uint32,FArenaIdentity> ArenaIdentities;
    FWowPvpState Pvp;
    FWowPetitionState Petition;
    bool RequestPetitionRegistrar(uint64 NpcGuid);
    void ClosePetitionRegistrar();
    bool BuyPetition(uint32 VendorIndex, const FString& Name);
    bool OpenPetitionItem(uint64 ItemGuid);
    bool OfferPetition(uint64 TargetGuid);
    bool SignPetition(uint8 Choice = 1);
    bool DeclinePetition();
    void ClosePetition();
    bool RenamePetition(uint64 ItemGuid, const FString& Name);
    bool TurnInPetition(uint64 ItemGuid, const FWowPetitionBanner* Banner = nullptr);
    void ResetPetitionState();
    FWowLfgState Lfg;
    void ResetLfgState();
    FWowAchievementState Achievements;
    struct FLevelUp
    {
        uint32 Level=0, Health=0;
        uint32 Power[7]{}, Stats[5]{};
    } LastLevelUp;
    DECLARE_MULTICAST_DELEGATE_TwoParams(FOnAchievementEffect,uint64,uint32);
    FOnAchievementEffect OnAchievementEffect;
    void ResetAchievementState();
    void ResetPvpState();
    void ResetInspectState(uint64 Guid=0);
    TArray<FWowGlyphChange> LastGlyphChanges;
    void ResetTalentState();

    /** Warden anti-cheat handler */
    FWowWardenHandler WardenHandler;

    /** Action bar data (144 slots, first 12 are main action bar) */
    TArray<uint32> ActionButtons;
    bool bActionButtonsPending = false; // A specialization change awaits the server's full bar.
    bool bHasActionButtonSnapshot = false;
    bool bHasInitialSpellSnapshot = false;
    uint32 PlayerInventoryRevision = 0;

    /** Player name cache */
    TMap<uint64, FString> PlayerNameCache;

    /** Creature name cache */
    TMap<uint32, FString> CreatureNameCache;
    TMap<uint32,uint32> CreatureTypes;
    TMap<uint32,uint32> CreatureFamilies;
    TMap<uint32, FString> CreatureTitleCache;
    struct FCreatureQueryDetails
    {
        FString AlternateNames[3], IconName;
        uint32 TypeFlags=0, Rank=0, KillCredit[2]{}, DisplayIds[4]{}, QuestItems[6]{}, MovementId=0;
        float HealthModifier=1.f, ManaModifier=1.f;
        bool RacialLeader=false;
    };
    TMap<uint32,FCreatureQueryDetails> CreatureQueryDetails;
    const ANSICHAR* GetCreatureClassification(const FWowEntity* Unit) const;
    const FString* GetCreatureTitle(const FWowEntity& Unit) const
    {
        if (!Unit.IsUnit() || Unit.IsPlayer() || Unit.GetField(UnitField::PETNUMBER)) return nullptr;
        const FString* Title = CreatureTitleCache.Find(Unit.Entry);
        return Title && !Title->IsEmpty() ? Title : nullptr;
    }

    /** World states (field -> value) */
    TMap<uint32, uint32> WorldStates;
    uint32 CurrentMapId=0;
    uint32 ServerAreaMapId=MAX_uint32,ServerZoneId=0,ServerAreaId=0;
    uint32 WorldStateRevision=0,QuestPoiRevision=0,MapPoiRevision=0;
    TMap<uint64,uint8> QuestGiverStatuses;
    uint32 QuestGiverStatusRevision=0;
    struct FGameObjectTemplate
    {
        uint32 Entry=0,Type=0,Display=0,Data[24]={}; FString Name; float Scale=1;
        uint32 PageText() const
        {
            return Type == WowGameObjectType::TEXT_OBJECT ? Data[0] : Type == WowGameObjectType::GOOBER ? Data[7] : 0u;
        }
        uint32 PageMaterial() const
        {
            return Type == WowGameObjectType::TEXT_OBJECT ? Data[2] : Type == WowGameObjectType::GOOBER ? Data[9] : 0u;
        }
    };
    TMap<uint32,FGameObjectTemplate> GameObjectTemplates;
    void RequestGameObjectTemplate(uint32 Entry, uint64 Guid);
    TMap<uint32,double> GameObjectQueries;
    TSet<uint32> MissingGameObjects;
    struct FMinimapPing {uint64 Guid=0; uint32 Map=0; FVector Position=FVector::ZeroVector; double At=0;} MinimapPing;
    uint32 MinimapPingRevision=0;
    struct FQuestPoi {uint32 Id=0,MapId=0,AreaId=0,Floor=0,Priority=0,Flags=0; int32 Objective=-1; TArray<FIntPoint> Points;};
    TMap<uint32,TArray<FQuestPoi>> QuestPois;
    TMap<uint32,double> QuestPoiRequests;
    struct FGossipPoi {uint32 MapId=0,Flags=0,Icon=0; FVector Position=FVector::ZeroVector; FString Name; bool Present=false;} GossipPoi;
    struct FDeathMarker {uint32 MapId=0,CorpseMap=0; FVector Position=FVector::ZeroVector; bool Present=false;} CorpseMarker,ReleaseMarker;
    double CorpseReclaimReadyAt = 0;
    struct FResurrectionOffer
    {
        uint64 Guid=0;
        FString Name;
        bool Sickness=false, UseTimer=false, Announced=false;
    } ResurrectionOffer;
    void AnnounceResurrectionOffer();
    uint64 SpiritHealerGuid = 0;
    uint32 SpiritHealerRevision = 0;
    void OfferSpiritHealer(uint64 Guid);
    void AcceptSpiritHealer();
    struct FWowAreaSpiritHealerState
    {
        uint64 Guid = 0;
        uint32 Revision = 0;
        double Deadline = 0.;
        bool bInRange = false;
    } AreaSpiritHealer;
    int32 GetAreaSpiritHealerTime() const;
    bool RequestAreaSpiritHealer(uint64 Guid);
    bool AcceptAreaSpiritHeal();
    bool CancelAreaSpiritHeal();
    void UpdateAreaSpiritHealer();
    void ResetAreaSpiritHealer();
    void CloseGossip();
    bool ReopenQuestGiver();
    DECLARE_DELEGATE_OneParam(FOnReopenQuestObject, const FWowEntity&);
    FOnReopenQuestObject OnReopenQuestObject;
    void ExpectInitialGossipMenu(uint64 Guid, bool bSelected = true);
    void CancelExpectedGossipMenu();
    TOptional<bool> GetForceGossip(uint64 Guid) const;
    TOptional<uint32> GetAutomaticGossipOption(uint64 Revision, uint64 SelectedGuid, double NowSeconds) const;
    const FWowGossipQuest* ClaimGossipQuestSelection(uint64 Revision, uint32 QuestId, double NowSeconds);

    void RequestLetterText(uint64 Guid);
    const FString* FindLetterText(uint64 Guid) const { return LetterTexts.Find(Guid); }
    bool HasLetterTextFailed(uint64 Guid) const { return FailedLetterGuid == Guid && Guid != 0; }
    void ResetLetterTexts();
    void RespondToResurrection(bool Accept);
    bool CorpseKnown=false,CorpseRequested=false;
    double CorpseDeadline=0;
    void ResetMapState();
    uint32 GetCinematicSequence() const { return CinematicSequence; }
    uint64 GetCinematicRevision() const { return CinematicRevision; }
    bool NotifyCinematicCamera(uint64 Revision, int32 SegmentIndex);
    bool FinishCinematic(uint64 Revision);
    void ResetCinematic();
    struct FInstanceLockWarning
    {
        double Deadline = 0.0;
        uint32 CompletedEncountersMask = 0;
        bool Extending = false;
        uint32 Revision = 0;
    } InstanceLockWarning;
    bool RespondInstanceLock(bool bAccept);
    void ClearInstanceLockWarning();
    int32 InstanceBootSeconds(double Now) const;
    uint32 DungeonDifficulty=0,RaidDifficulty=0;
    uint32 InstanceDifficulty=0, DynamicDifficulty=0;
    struct FAccountDataTimes
    {
        uint32 ServerTime=0;
        uint32 KnownMask=0;
        uint32 Timestamps[8]{};
        double ReceivedAt=0.0;

        int64 UnixTimeAt(double Now) const
        {
            return int64(ServerTime) + FMath::Max<int64>(0, FMath::FloorToInt64(Now - ReceivedAt));
        }
    } AccountDataTimes;
    void ClearCharacterAccountTimes();
    DECLARE_MULTICAST_DELEGATE_TwoParams(FOnObjectSound,uint32,uint64);
    FOnObjectSound OnObjectSound;
    FOnObjectSound OnCreatureReactionSound;
    DECLARE_MULTICAST_DELEGATE_ThreeParams(FOnDirectSpellVisual, uint64, uint32, bool);
    FOnDirectSpellVisual OnDirectSpellVisual;
    struct FSavedInstance { uint32 Map=0,Difficulty=0,Reset=0; uint64 Id=0; bool Locked=false,Extended=false; };
    TArray<FSavedInstance> SavedInstances;
    FSimpleMulticastDelegate OnSavedInstancesChanged;
    DECLARE_MULTICAST_DELEGATE_ThreeParams(FOnRaidLockExtended, uint32, uint32, bool);
    FOnRaidLockExtended OnRaidLockExtended;
    void QuerySavedInstances();
    bool SetSavedInstanceExtend(int32 Index, bool bExtend, const class FMapDbc& Maps);
    bool CanShowResetInstances() const;
    void SendResetInstances();
    struct FInstanceResetNotice { uint32 Map; int32 Reason; };
    TArray<FInstanceResetNotice> InstanceResetNotices;
    struct FReputation { int32 Standing=0; uint8 Flags=0; };
    TArray<FReputation> Reputations;
    TMap<uint32,uint8> ForcedReactions; // Faction.dbc ID -> Lua reaction rank (1..8).

    const TArray<FWowEquipmentSet>& GetEquipmentSets() const { return EquipmentSets; }
    const FWowEquipmentSet* FindEquipmentSet(uint32 Index) const;
    const FWowEquipmentSet* FindEquipmentSet(const FString& Name) const;
    TOptional<FWowEquipmentSetItemLocation> FindEquipmentSetItem(uint64 Guid) const;
    bool RequestSocketGems(uint64 ItemGuid, const uint64 (&Gems)[3]);
    bool CancelTempEnchantment(uint32 EquipmentSlot);
    bool RequestToggleSheath();
    void ResetLocalSheathRequest();
    bool IsSocketRequestPending(uint64 ItemGuid) const;
    void ResetSocketGems();
    uint32 GetSocketResultRevision() const { return SocketResultRevision; }
    uint64 GetSocketResultItem() const { return SocketResultItem; }
    uint32 GetEquipmentSetRevision() const { return EquipmentSetRevision; }
    uint32 GetEquipmentSetSession() const { return EquipmentSetSession; }
    uint32 GetEquipmentSetSwapRevision() const { return EquipmentSetSwapRevision; }
    const FWowEquipmentSetSwap& GetEquipmentSetSwap() const { return EquipmentSetSwap; }
    bool HasPendingEquipmentSetSwap() const { return !PendingEquipmentSetName.IsEmpty(); }
    bool HasEquipmentSetList() const { return bEquipmentSetListLoaded; }
    void ResetEquipmentSets();
    uint8 GetLocalStandState() const;
    bool RequestLocalStandState(uint8 State);
    FWowBarberSession Barber;
    void BeginBarberInteraction(uint64 ChairGuid);
    void CloseBarberShop();
    bool CancelBarberShop();
    bool ApplyBarberStyle();
    bool ResetBarberShop();
    bool NextBarberStyle(int32 Slot, bool bBackward);
    void UpdateBarberShop();
    bool RequestDismount();
    void ResetLocalStandState() { PendingLocalStandState.Reset(); }
    bool SaveEquipmentSet(const FString& Name, const FString& Icon, uint32 IgnoredSlots,
        const FWowEquipmentSet* Existing = nullptr);
    bool DeleteEquipmentSet(uint32 Index);
    bool UseEquipmentSet(uint32 Index, FWowEquipmentSetWarnings& Warnings);

    /** ── Social System ──────────────────────────────────────────────────── */
    /** Friends list */
    TArray<FWowFriendInfo> FriendsList;
    TArray<FWowFriendInfo> IgnoreList;
    struct FContactNotice { uint8 Result; uint64 NameGuid; };
    TArray<FContactNotice> ContactNotices;
    struct FRandomRollResult
    {
        uint32 Minimum, Maximum, Result;
        uint64 Roller;
    };
    TArray<FRandomRollResult> PendingRandomRolls;
    bool bPassOnGroupLoot = false;
    void RequestRandomRoll(uint32 Minimum, uint32 Maximum);
    void SetPassOnGroupLoot(bool bPass);
    TSet<uint64> PendingContactNames, MissingContactNames;
    void RequestPlayerName(uint64 Guid);
    uint32 LootAssignmentRevision = 0;
    TSet<uint64> PendingLootOwnerNames;
    uint32 FriendRevision = 0;
    struct FWhoRow
    {
        FString Name, Guild;
        uint32 Level=0, Class=0, Race=0, Zone=0;
        uint8 Gender=0;
    };
    struct FWhoQuery
    {
        uint32 MinLevel=0, MaxLevel=100, RaceMask=MAX_uint32, ClassMask=MAX_uint32;
        FString Name, Guild;
        TArray<uint32> Zones;
        TArray<FString> Words;
    };
    TArray<FWhoRow> WhoResults;
    uint32 WhoTotal=0, WhoRevision=0;
    void SendWhoQuery(const FWhoQuery& Query);
    uint32 IgnoreRevision = 0;
    void ResetContacts();
    void UpdateContactName(uint64 Guid, const FString& Name);
    void RefreshContacts(uint32 Mask);
    TArray<FWowChannel> Channels;
    TMap<FString,FWowChannelJoin> ChannelJoins;
    TArray<FWowChannelNotice> ChannelNotices;
    uint32 ChannelRevision=1;
    FWowChannel* FindChannel(const FString& Name);
    const FWowChannel* FindChannel(const FString& Name) const;
    bool IsChannelInviteIgnored(uint64 Inviter) const;
    void DeclineChannelInvite(const FString& Channel);
    void ResetChannels();

    FWowTicketState Tickets;
    bool RequestTicketStatus();
    bool RequestTicket();
    bool CreateTicket(const FString& Text, bool bNeedResponse, uint32 ExpectedRevision);
    bool UpdateTicket(const FString& Text, uint32 ExpectedRevision);
    bool DeleteTicket(uint32 ExpectedRevision);
    bool RequestMoreTicketHelp(const FString& Text, uint32 ExpectedRevision);
    bool ResolveTicket(uint32 ExpectedRevision);
    bool CanUseTicketSurvey(uint32 OfferRevision) const;
    bool SetTicketSurveyAnswer(uint32 OfferRevision, int32 Question, int32 Rank, const FString& Comment);
    bool SetTicketSurveyComment(uint32 OfferRevision, const FString& Comment);
    bool SubmitTicketSurvey(uint32 OfferRevision);
    void DismissTicketSurvey(uint32 OfferRevision);
    void UpdateTickets();
    void ResetTickets();

    /** Guild roster */
    TArray<FWowGuildMember> GuildRoster;

    /** Guild information */
    FString GuildName;
    FString GuildMotd;
    FString GuildInfoText;
    struct FGuildInfoReply
    {
        FString Name;
        FDateTime Created;
        int32 Members = 0;
        int32 Accounts = 0;
    };
    TArray<FGuildInfoReply> GuildInfoReplies;
    void RequestGuildInfo();
    TArray<FWowGuildRankAccess> GuildRankAccess;
    bool GuildCanRepair=false,GuildRepairRequested=false;
    uint32 GuildRepairId=0;
    int64 GuildWithdrawMoney=0;
    struct FGuildMetadata {uint32 Id=0; FString Name; TArray<FString> Ranks; uint32 Emblem[5]={0,0,0,0,0};};
    struct FGuildEvent {uint32 Sequence=0; uint8 Type=0; TArray<FString> Text; uint64 Guid=0;};
    struct FGuildLog {uint8 Type=0,Rank=0; uint64 First=0,Second=0; uint32 Seconds=0;};
    TMap<uint32,FGuildMetadata> Guilds;
    TMap<uint32,double> GuildQueries;
    TArray<FGuildEvent> GuildEvents;
    TArray<FGuildLog> GuildLogs;
    uint32 GuildRevision=1,GuildLogRevision=1,GuildInviteRevision=1,GuildResultRevision=1,NextGuildEvent=1;
    uint32 GuildResultCommand=0,GuildResultCode=0;
    FString GuildResultName,GuildInviter,GuildInvitation;
    uint8 GuildBankTabs=0;
    struct FGuildBankTabName {FString Name,Icon;};
    TArray<FGuildBankTabName> GuildBankTabNames;
    FWowGuildRankAccess GuildBankMemberAccess;
    static constexpr uint8 GuildBankMaxTabs = 6;
    static constexpr uint8 GuildBankMaxSlots = 98;
    static constexpr uint8 GuildBankMoneyLog = GuildBankMaxTabs;

    struct FGuildBankTransaction
    {
        uint64 Player = 0;
        uint32 ItemOrMoney = 0;
        uint32 Count = 0;
        uint32 Seconds = 0;
        uint8 Type = 0;
        uint8 Destination = 0;
    };
    TArray<FGuildBankTransaction> GuildBankTransactions[GuildBankMaxTabs + 1];
    uint32 GuildBankLogRevision = 0;
    uint32 GuildBankLogRefreshRevision[GuildBankMaxTabs + 1] = {};
    TOptional<uint32> GuildBankLogRequestedAt[GuildBankMaxTabs + 1];
    bool CanReadGuildBankLog(uint8 Tab) const;
    bool RequestGuildBankLog(uint8 Tab);
    uint64 GuildBankGuid = 0;
    uint64 GuildBankMoney = 0;
    bool GuildBankOpen = false;
    uint32 GuildBankRevision = 0;
    uint32 GuildBankTabRevision[GuildBankMaxTabs] = {};
    uint32 GuildBankSlotRevision[GuildBankMaxTabs][GuildBankMaxSlots] = {};
    uint32 GuildBankRemainingWithdraw[GuildBankMaxTabs] = {};
    bool GuildBankTabLoaded[GuildBankMaxTabs] = {};
    TMap<uint8, FWowGuildBankItem> GuildBankItems[GuildBankMaxTabs];
    bool ActivateGuildBank(uint64 ObjectGuid);
    bool QueryGuildBankTab(uint8 Tab);
    void CloseGuildBank();
    bool CanViewGuildBankTab(uint8 Tab) const;
    uint32 GetGuildBankTabCost() const;
    bool CanBuyGuildBankTab() const;
    bool BuyGuildBankTab();
    bool CanEditGuildBankTabInfo(uint8 Tab) const;
    bool SetGuildBankTabInfo(uint8 Tab, const FString& Name, const FString& Icon);
    bool CanEditGuildBankText(uint8 Tab) const;
    const FString* GetGuildBankText(uint8 Tab) const;
    bool QueryGuildBankText(uint8 Tab);
    bool SetGuildBankText(uint8 Tab, const FString& Text);
    uint32 GuildBankTextRevision[GuildBankMaxTabs] = {};
    bool IsGuildBankRefreshing() const { return GuildBankAwaitingPermissions || GuildBankAwaitingActivation; }
    enum class EGuildBankWithdrawal { Ignored, Denied, LimitReached, Sent, InvalidDestination };
    EGuildBankWithdrawal WithdrawGuildBankItem(uint8 Tab, uint8 Slot, double Now);
    EGuildBankWithdrawal WithdrawGuildBankItemToBag(uint8 Tab, uint8 Slot, uint8 Bag, uint8 BagSlot, uint32 Count, double Now);
    EGuildBankWithdrawal DepositGuildBankItemFromBag(uint8 Tab, uint8 Slot, uint8 Bag, uint8 BagSlot, uint32 Count, double Now);
    EGuildBankWithdrawal AutoDepositGuildBankItem(uint8 Tab, uint8 Bag, uint8 BagSlot, double Now);
    EGuildBankWithdrawal MoveGuildBankItem(uint8 FromTab, uint8 FromSlot, uint8 ToTab, uint8 ToSlot, uint32 Count, double Now);
    bool IsGuildBankItemLocked(uint8 Tab, uint8 Slot) const;
    bool IsGuildBankBagSlotLocked(uint8 Bag, uint8 BagSlot) const;
    enum class EGuildBankWithdrawalFailure { None, Unconfirmed, InventoryFull };
    EGuildBankWithdrawalFailure PollGuildBankWithdrawalFailure(double Now);
    enum class EGuildBankDeposit { Ignored, InsufficientFunds, Sent };
    const TCHAR* GuildBankDepositItemError(const FWowItemEntity& Item) const;
    EGuildBankDeposit DepositGuildBankMoney(uint32 Amount, double Now);
    bool PollGuildBankDepositUnconfirmed(double Now);
    enum class EGuildBankMoneyWithdrawal { Ignored, Denied, LimitReached, InsufficientFunds, WalletFull, Sent };
    bool CanWithdrawGuildBankMoney() const;
    int64 GetGuildBankWithdrawMoney() const;
    uint32 GuildBankMoneyAllowanceRevision = 0;
    EGuildBankMoneyWithdrawal WithdrawGuildBankMoney(uint32 Amount, double Now);
    bool PollGuildBankMoneyWithdrawalUnconfirmed(double Now);
    void RequestGuildPermissions();
    struct FTabardState {uint64 Vendor=0; bool Open=false,Pending=false,HasResult=false; uint32 Revision=0,ResultRevision=0,Error=0; double SentAt=0;} Tabard;
    void ResetGuildState();

    /** Group/Party information */
    FWowGroupInfo GroupInfo;
    TMap<uint64,FWowRemoteGroupMember> RemoteGroupMembers;
    struct FPlayerIdentity {uint8 Race=0,Gender=0,Class=0; FString Realm; TArray<FString> DeclinedNames={};};
    TMap<uint64,FPlayerIdentity> PlayerIdentities;
    uint32 GroupRevision=0,RemoteGroupRevision=0;
    FString PendingGroupInviter;
    uint32 LastPartyCommandValue=0;
    FWowEntity* FindUiUnit(uint64 Guid);
    uint64 GetGroupPetGuid(uint64 OwnerGuid) const;
    bool IsGroupMemberOrPet(uint64 Guid) const;
    void CacheGroupUnit(uint64 Guid);
    void ResetGroupState();

    /** Active raid target icon state */
    FWowRaidTargetState RaidTargets;

    /** Active ready check state */
    FWowReadyCheckState ReadyCheck;

    /** Taxi system data */
    FWowTaxiData TaxiData;

    /** Current mailbox contents */
    uint64 CurrentMailboxGuid = 0;
    uint32 MailInboxTotalCount = 0;
    TArray<FWowMailMessage> MailInbox;
    FWowMailComposer MailComposer;
    TArray<FWowRecentMailSender> RecentMailSenders;
    uint32 AutoLootMailId=0,PendingMailId=0,PendingMailItem=0;
    int32 PendingMailAction=-1;
    double PendingMailDeadline=0;
    uint32 MailboxRevision=0;
    uint32 MailRecoveryRevision=0;
    bool bMailRecoveryListReceived=false;
    bool MailListPending=false,HasUnreadMail=false;
    double NextMailQuery=0;
    bool MailStatusPending=false;
    double NextMailStatusQuery=0;
    TSet<uint64> RequestedMailNames;
    TSet<uint32> RequestedMailCreatures;

    /** Current trade window state */
    FWowTradeState CurrentTrade;

    /** Current duel state */
    FWowDuelState CurrentDuel;

    /** Current pet action bar state */
    FWowPetActionBarState PetActionBar;
    bool HasOrdinaryPetActionBar() const;
    bool HasControlledVehicleActionBar() const;
    const FWowPetActionSlot* GetControlledVehicleActionSlot(int32 Index) const;
    bool RequestControlledVehicleCast(int32 Slot, uint8 Counter, uint64 TargetGuid, const FVector* Ground = nullptr,
        const struct FWowVehicleSpellTrajectory* Trajectory = nullptr);
    bool CanTargetPetGroundSpell(uint64 Caster, uint32 Spell) const;
    bool RequestPetGroundCast(uint64 Caster, uint32 Spell, uint8 Counter, uint64 Target, const FVector& Position);
    bool IsControlledVehicleCastPending(uint8 Counter, uint32 Spell) const;

    // Events
    FOnLoginVerifyWorld OnLoginVerifyWorld;
    FOnRealmClockChanged OnRealmClockChanged;
    FWowCalendar Calendar;
    FSimpleMulticastDelegate OnCalendarList, OnCalendarPending, OnCalendarEvent, OnCalendarEventUpdated;
    FSimpleMulticastDelegate OnCalendarActionPending, OnCalendarEventCreated, OnCalendarInvitesChanged, OnCalendarEventClosed;
    DECLARE_MULTICAST_DELEGATE_TwoParams(FOnCalendarCommandError, uint8, const FString&);
    FOnCalendarCommandError OnCalendarCommandError;
    void QueryCalendarPending();
    void QueryCalendar();
    bool QueryCalendarEvent(uint64 Event);
    FDateTime CalendarToday() const;
    bool CanCreateCalendarEvent() const;
    bool CanManageCalendarEvent(uint64 EventId = 0) const;
    bool CanRsvpCalendarEvent(uint64 EventId = 0) const;
    bool CreateCalendarEvent(const FString& Title, const FString& Description, FDateTime Start, uint8 Type);
    bool UpdateCalendarEvent(uint64 EventId, uint64 DetailRevision, const FString& Title,
        const FString& Description, FDateTime Start, uint8 Type, bool bLocked);
    bool InviteToCalendarEvent(const FString& Name);
    bool RsvpCalendarEvent(uint8 Status, uint64 EventId = 0);
    bool RemoveCalendarInvite(uint64 GuestGuid);
    bool RemoveCalendarEvent(uint64 EventId = 0);
    void TickCalendarAction();
    TOptional<FWowRealmClock> RealmClock;
    void ResetRealmClock();
    FOnChatMessage OnChatMessage;
    FSimpleMulticastDelegate OnChatComplaintAcknowledged;
    uint8 ChatComplaintMode = 0; // Disabled, enabled, or enabled with automatic ignore.
    bool HasComplainedAboutChatSender(uint64 SenderGuid) const { return ComplainedChatSenders.Contains(SenderGuid); }
    bool IsChatComplaintIgnored(uint64 SenderGuid) const { return ChatComplaintMode == 2 && HasComplainedAboutChatSender(SenderGuid); }
    void ResetChatComplaintState();
    FSimpleMulticastDelegate OnServerMotdReceived;
    // Realm-authenticated account state. Character changes retain the flags.
    FSimpleMulticastDelegate OnTutorialFlagsChanged;
    bool HasTutorialFlags() const { return bHasTutorialFlags; }
    bool HasAnyTutorialFlag() const;
    bool IsTutorialFlagged(int32 ZeroBasedId) const;
    const TOptional<FString>& GetServerMotd() const { return ServerMotd; }
    TOptional<TArray<FString>> TakePendingServerMotd();
    void ResetServerMotd();
    FOnMirrorTimer OnMirrorTimer;
    const FWowMirrorTimer* GetMirrorTimer(uint32 Slot) const;
    void ResetMirrorTimers();
    FOnSpellStart OnSpellStart;
    FOnSpellGo OnSpellGo;
    FOnSpellLaunch OnSpellLaunch;
    FOnSpellFailure OnSpellFailure;
    static const TCHAR* SpellFailureKey(uint8 Reason);
    FOnSpellCooldown OnSpellCooldown;
    FOnAttackerStateUpdate OnAttackerStateUpdate;
    FOnAttackStart OnAttackStart;
    FOnAttackStop OnAttackStop;
    FOnLootOpened OnLootOpened;
    FOnLootClosed OnLootClosed;
    FOnInventoryFailure OnInventoryFailure;
    FOnLootSourceReleased OnLootSourceReleased;
    FOnVendorOpened OnVendorOpened;
    struct FTrainerOffer
    {
        uint32 Spell=0, Cost=0, TalentCost=0, ProfessionCost=0, Skill=0, Rank=0;
        uint32 RequiredSpells[3]{};
        uint8 State=0, Level=0;
    };
    struct FTrainer
    {
        uint64 Guid=0;
        uint32 Type=0, Selected=0, PendingPurchase=0;
        FString Greeting;
        TArray<FTrainerOffer> Offers;
    } Trainer;
    uint32 TrainerRevision=0;
    TSet<uint32> UnlearnedTrainerSpells;
    DECLARE_MULTICAST_DELEGATE(FOnTrainer);
    DECLARE_MULTICAST_DELEGATE_OneParam(FOnTrainerFailure,uint32);
    FOnTrainer OnTrainerShow, OnTrainerUpdate, OnTrainerClosed;
    FOnTrainerFailure OnTrainerFailure;
    void RequestTrainerList(uint64 Guid);
    void BuyTrainerSpell(uint32 Spell);
    void CloseTrainer();

    FWowAuctionHouse Auction;
    DECLARE_MULTICAST_DELEGATE_OneParam(FOnAuctionEvent, const TCHAR*);
    DECLARE_MULTICAST_DELEGATE_OneParam(FOnAuctionList, EWowAuctionList);
    DECLARE_MULTICAST_DELEGATE_TwoParams(FOnAuctionResult, EWowAuctionAction, uint32);
    DECLARE_MULTICAST_DELEGATE_TwoParams(FOnAuctionMultisell, uint32, uint32);
    FOnAuctionEvent OnAuctionEvent;
    FOnAuctionList OnAuctionListChanged;
    FOnAuctionResult OnAuctionResult;
    FOnAuctionMultisell OnAuctionMultisell;
    void RequestAuctionHouse(uint64 Guid);
    void CloseAuctionHouse();
    bool CanQueryAuctions(EWowAuctionList List, bool bGetAll = false) const;
    void QueryAuctions(EWowAuctionList List, const FWowAuctionQuery& Query);
    void NotifyAuctionList(EWowAuctionList List);
    void RefreshAuctionLists(uint32 ItemId, uint64 NameGuid = 0);
    void TickAuctionHouse();
    void SetAuctionSellItem(uint64 Guid);
    void StartAuctionSale(FWowAuctionSale Sale);
    void BidOnAuction(EWowAuctionList List, uint32 Id, uint32 Amount);
    void CancelAuction(uint32 Id);
    FOnVendorUpdated OnVendorUpdated;
    FOnVendorError OnVendorError;
    DECLARE_MULTICAST_DELEGATE_OneParam(FRefundResult,uint32);
    FRefundResult OnRefundResult;
    FOnMailListReceived OnMailListReceived;
    FOnMailResult OnMailResult;
    FOnMailStateChanged OnMailSendInfoChanged,OnPendingMailChanged;
    FOnMailLockItems OnMailLockItems;
    FOnMailStateChanged OnMailUnlockItems;
    FOnMailClientError OnMailClientError;
    FOnMailboxShown OnMailboxShown;
    FOnTradeUpdated OnTradeUpdated;
    FOnTradeClientError OnTradeClientError;
    FOnDuelUpdated OnDuelUpdated;
    FOnPetBarUpdated OnPetBarUpdated;
    FOnPetSpellNotice OnPetSpellNotice;
    DECLARE_DELEGATE_OneParam(FOnPetTameFailure, uint8);
    FOnPetTameFailure OnPetTameFailure;
    FOnBankOpened OnBankOpened;
    DECLARE_MULTICAST_DELEGATE_OneParam(FBankSlotResult,uint32);
    FBankSlotResult OnBankSlotResult;
    FOnQuestDialog OnQuestDialog;
    DECLARE_MULTICAST_DELEGATE_TwoParams(FOnQuestShareResult, uint8, const FString&);
    FOnQuestShareResult OnQuestShareResult;
    FOnQuestRewardDialog OnQuestRewardDialog;
    FOnQuestAccepted OnQuestAccepted;
    FOnQuestComplete OnQuestComplete;
    FOnQuestRewarded OnQuestRewarded;
    FSimpleMulticastDelegate OnQuestQueryComplete;
    FSimpleMulticastDelegate OnItemTextBegin, OnItemTextReady, OnItemTextClosed;
    DECLARE_MULTICAST_DELEGATE_OneParam(FOnGameObjectTemplate, uint32);
    FOnGameObjectTemplate OnGameObjectTemplate;
    DECLARE_MULTICAST_DELEGATE_OneParam(FOnTotemUpdated, uint8);
    FOnTotemUpdated OnTotemUpdated;
    FSimpleMulticastDelegate OnQuestLogFull;
    DECLARE_MULTICAST_DELEGATE_OneParam(FOnQuestInvalid, uint32);
    DECLARE_MULTICAST_DELEGATE_TwoParams(FOnQuestFailed, uint32, uint32);
    DECLARE_MULTICAST_DELEGATE_OneParam(FOnQuestTimerFailed, uint32);
    FOnQuestInvalid OnQuestInvalid;
    FOnQuestFailed OnQuestFailed;
    FOnQuestTimerFailed OnQuestTimerFailed;
    struct FQuestRewardReceipt
    {
        uint32 QuestId=0, Experience=0;
        int32 Money=0;
        uint32 HonorTenths=0, Talents=0, ArenaPoints=0;
    } LastQuestReward;
    FOnTalentsUpdated OnTalentsUpdated;
    FOnFriendListUpdated OnFriendListUpdated;
    FOnGuildRosterUpdated OnGuildRosterUpdated;
    FOnGroupUpdated OnGroupUpdated;
    FOnRaidTargetsUpdated OnRaidTargetsUpdated;
    FOnReadyCheckUpdated OnReadyCheckUpdated;
    FOnGroupInviteReceived OnGroupInviteReceived;
    DECLARE_MULTICAST_DELEGATE_OneParam(FOnGroupInviteDeclined, const FString&);
    FOnGroupInviteDeclined OnGroupInviteDeclined;
    FSimpleMulticastDelegate OnGroupUninvited;
    FOnArenaUnitDestroyed OnArenaUnitDestroyed;
    FOnPartyCommandResult OnPartyCommandResult;
    FOnTaxiNodesShown OnTaxiNodesShown;
    FOnTaxiActivateReply OnTaxiActivateReply;
    FOnTeleportRequest OnTeleportRequest;
    FOnLocalMonsterMove OnLocalMonsterMove;
    TMulticastDelegate<void(uint64)> OnBreakTarget;
    FOnLocalFlightPermissionChanged OnLocalFlightPermissionChanged;
    FOnLocalRootChanged OnLocalRootChanged;
    DECLARE_MULTICAST_DELEGATE_OneParam(FKnockBack, FWowMovementInfo&);
    FKnockBack OnLocalKnockBack;
    DECLARE_MULTICAST_DELEGATE_OneParam(FMovementControl, bool);
    FMovementControl OnLocalMovementControl;
    TMap<uint64, bool> ClientControlOrders;
    TOptional<uint64> ActiveMoverOverride;
    uint64 GetActiveMover() const { return ActiveMoverOverride.IsSet() ? ActiveMoverOverride.GetValue() : EntityManager.LocalPlayerGuid; }
    void ReconcileClientControl();
    const FWowEntity* GetRiddenVehicle(const FWowEntity* Rider) const;
    bool RequestSpellClick(uint64 Guid);
    void AcknowledgeLocalSplineDone(const FWowMovementInfo& Movement, uint32 Time);
    bool RequestVehicleExit();
    bool RequestVehicleSeatStep(bool bNext);
    bool RequestVehicleSeatSwitch(int32 VirtualSeat);
    // VirtualSeat is zero-based, matching ResolveVehicleVirtualSeat.
    uint64 GetEjectableVehiclePassenger(int32 VirtualSeat) const;
    bool RequestVehiclePassengerEject(int32 VirtualSeat, uint64 ExpectedPassengerGuid);
    void ResetVehiclePassengerEjections();
    void ExpireVehicleSeatChange(double Now);
    const FWowEntity* FindVehicleSeatOccupant(uint64 VehicleGuid, int8 Seat) const;
    const FWowEntity* ResolveVehicleVirtualSeat(const FWowEntity* Unit, int32 VirtualSeat, int8& OutSeat,
        const FWowEntity** OutRoot = nullptr) const;
    FOnEntityDeath OnClearMissilesForTarget;
    FSimpleMulticastDelegate OnDurabilityDeath;
    FOnLocalCollisionHeightChanged OnLocalCollisionHeightChanged;
    FOnLocalSurfaceEffectsChanged OnLocalSurfaceEffectsChanged;
    void RememberLocalMovement(uint64 Guid, const FWowMovementInfo& Movement);
    static bool ParseMovementPayload(FPacketReader& R, FWowMovementInfo& Out, uint32& Time, bool bRequireEnd = true);
    FOnMapTransfer OnMapTransfer;
    FOnWowLoginRejected OnLoginRejected;
    FOnWowInstanceError OnInstanceError;
    DECLARE_MULTICAST_DELEGATE_OneParam(FOnFishingNotice, bool /*bEscaped*/);
    FOnFishingNotice OnFishingNotice;
    FOnWowAreaMessage OnAreaMessage;
    FOnWowBootTimer OnInstanceBoot;
    FOnPlayerDeath OnPlayerDeath;
    FOnEntityDeath OnEntityDeath;
    FOnCorpseReclaimDelay OnCorpseReclaimDelay;
    FOnResurrectRequest OnResurrectRequest;
    FOnPlayerTeleport OnPlayerTeleport;
    FOnPlayerNameReceived OnPlayerNameReceived;
    FOnCreatureNameReceived OnCreatureNameReceived;
    FOnPlayerInventoryUpdate OnPlayerInventoryUpdate;
    FOnUnitHealthUpdate OnUnitHealthUpdate;
    FOnUnitHealthUpdate OnUnitAuraUpdate;
    FOnUnitPowerUpdate OnUnitPowerUpdate;
    FOnEmote OnEmote;
    FOnLevelUp OnLevelUp;
    FOnXPGain OnXPGain;
    FOnExperienceGain OnExperienceGain;
    FOnExplorationExperience OnExplorationExperience;
    FOnBindPointUpdate OnBindPointUpdate;
    FOnPlayerBound OnPlayerBound;
    FOnDirectSound OnDirectSound;
    FOnWeatherUpdate OnWeatherUpdate;
    FOnWorldStatesInit OnWorldStatesInit;
    FOnWorldStateUpdate OnWorldStateUpdate;
    FOnProficiencySet OnProficiencySet;
    FOnGossipMessage OnGossipMessage;
    FOnGossipMenu OnGossipMenu;
    FOnGossipMenu OnGossipGreetingUpdated;
    FSimpleMulticastDelegate OnGossipClosed;
    FOnQuestLogChanged OnQuestLogChanged;
    FOnPlayedTime OnPlayedTime;
    FOnInitialSpells OnInitialSpells;
    FOnKnownSpellRemoved OnKnownSpellRemoved;
    FOnActionButtonsUpdated OnActionButtonsUpdated;

    /** Bind this to send packets back to the server (e.g. TIME_SYNC_RESP) */
    FOnSendPacket OnSendPacket;

    /** Initialize Warden encryption with session key */
    void InitializeWarden(const TArray<uint8>& SessionKey);

    /** Check if spell is on cooldown */
    bool IsSpellOnCooldown(uint32 SpellId) const;

    /** Get remaining cooldown time in seconds */
    float GetSpellCooldownRemaining(uint32 SpellId) const;

    struct FCooldownInfo
    {
        double Start = 0.0;
        double Duration = 0.0;
        bool bServerAuthoritative = false;
        bool bOnHold = false;
        double End() const { return bOnHold ? TNumericLimits<double>::Max() : Start + Duration; }
    };

    /** The active spell timer in the same clock as Lua GetTime(). */
    const FCooldownInfo* GetActiveSpellCooldown(uint32 SpellId, bool bIncludeShared = true) const;
    const FCooldownInfo* GetActiveItemCooldown(uint32 ItemId) const;
    const FCooldownInfo* GetActiveItemEquipCooldown(uint32 ItemId, uint32 SpellId) const;
    void ResetSpellCooldowns();
    enum class ESpellModifierOp : uint8 { Duration = 1, Range = 5, Radius = 6, CastTime = 10, Cooldown = 11, Cost = 14 };
    double ApplySpellModifier(const FSpellDbcEntry& Spell, ESpellModifierOp Operation, double Value, bool bApplyFlat = true) const;
    void ResetSpellModifiers();
    void TrackLocalSpellCooldownRequest(uint8 Counter, uint32 SpellId, uint64 ItemGuid = 0, uint32 ItemId = 0);
    FSimpleMulticastDelegate OnPetCooldownEvent;
    FSimpleMulticastDelegate OnItemCooldownChanged;
    FSimpleMulticastDelegate OnItemUseNotReady;

    /** Fired for every processed SMSG opcode — wire to EventSystem for UI events */
    FOnOpcodeReceived OnOpcodeReceived;

private:
    uint64 GossipMenuRevision = 0;
    uint64 InitialGossipGuid = 0;
    struct FPendingGossipHello
    {
        int32 Count = 0;
        double Deadline = 0.0;
    };
    TMap<uint64, FPendingGossipHello> PendingGossipHellos;
    double ConsumeGossipHello(uint64 Guid);
    uint32 CinematicSequence = 0;
    uint64 CinematicRevision = 0;
    int32 NextCinematicSegment = 0;
    TOptional<uint8> PendingSheathMode;
    double PendingSheathUntil = 0.0;
    struct FLocalSpellCooldownRequest
    {
        uint32 SpellId;
        double SentAt;
        uint64 ItemGuid = 0;
        uint32 ItemId = 0;
    };
    struct FGlobalSpellCooldown
    {
        FCooldownInfo Timer;
        uint32 SpellId = 0;
        TOptional<uint8> RequestCounter;
    };
    static constexpr uint32 PlayerGlobalCooldownCategory = 133;
    TMap<uint8, FLocalSpellCooldownRequest> PendingLocalSpellCooldowns;
    TMap<uint32, FCooldownInfo> SpellCooldowns;
    TMap<uint32, TMap<uint32, FCooldownInfo>> CategoryCooldowns;
    TMap<uint32, TMap<uint32, FCooldownInfo>> ItemEquipCooldowns;
    TOptional<FGlobalSpellCooldown> GlobalSpellCooldown;
    TMap<uint16, int32> FlatSpellModifiers;
    TMap<uint16, int32> PercentSpellModifiers;
    void HandleFlatSpellModifier(FPacketReader& R);
    void HandlePercentSpellModifier(FPacketReader& R);
    void ReadSpellModifier(FPacketReader& R, TMap<uint16, int32>& Values);
    void HandlePetComboPoints(FPacketReader& R);
    void HandleCooldownEvent(FPacketReader& R);
    void HandleModifyCooldown(FPacketReader& R);
    void HandleItemCooldown(FPacketReader& R);
    bool StoreEventCooldown(uint32 SpellId, uint32 ItemId, double Start, bool bHold, bool bAuthoritative);
    bool StartGlobalSpellCooldown(const FSpellDbcEntry& Spell, double Start, TOptional<uint8> RequestCounter);
    void NotifySpellCooldownChanged(uint32 SpellId);
    void StartLocalCastCooldown(const FWowSpellLaunch& Launch, const FSpellDbcEntry* Spell);
    TOptional<FString> ServerMotd;
    TOptional<TArray<FString>> PendingServerMotd;
    TOptional<FWowMirrorTimer> MirrorTimers[FWowMirrorTimer::SlotCount];
    void HandleStartMirrorTimer(FPacketReader& R);
    void HandlePauseMirrorTimer(FPacketReader& R);
    void HandleStopMirrorTimer(FPacketReader& R);
    void RegisterLfgHandlers();
    void HandleLfgPlayerInfo(FPacketReader& R);
    void HandleLfgPartyInfo(FPacketReader& R);
    void HandleLfgPlayerUpdate(FPacketReader& R);
    void HandleLfgPartyUpdate(FPacketReader& R);
    void ParseLfgUpdate(FPacketReader& R,bool Party);
    void HandleLfgJoinResult(FPacketReader& R);
    void HandleLfgQueue(FPacketReader& R);
    void HandleLfgDisabled(FPacketReader& R);
    void HandleLfgRoles(FPacketReader& R);
    void HandleLfgRoleChosen(FPacketReader& R);
    void HandleLfgProposal(FPacketReader& R);
    void HandleLfgBoot(FPacketReader& R);
    void HandleLfgContinue(FPacketReader& R);
    void HandleLfgTeleport(FPacketReader& R);
    void HandleLfgReward(FPacketReader& R);
    void HandleLfrList(FPacketReader& R);
    void HandleLfrSearchActive(FPacketReader& R);
    void RegisterAchievementHandlers();
    struct FThreatEntry
    {
        int32 Threat = 0;
        uint8 RawPercent = 255;
        uint8 Status = 0;
    };
    struct FThreatList
    {
        uint64 TankGuid = 0;
        TMap<uint64, FThreatEntry> Entries;
    };
    TMap<uint64, FThreatList> ThreatLists;
    FThreatEvents PendingThreatEvents;
    void RegisterThreatHandlers();
    void HandleHighestThreatUpdate(FPacketReader& R);
    void HandleThreatUpdate(FPacketReader& R);
    void ReadThreatUpdate(FPacketReader& R, bool bHasTank);
    void HandleThreatRemove(FPacketReader& R);
    void HandleThreatClear(FPacketReader& R);
    void ClearThreatList(uint64 MobGuid);
    void UpdateThreatTankStatus(FThreatList& List);
    void HandleAllAchievements(FPacketReader& R);
    void HandleInspectAchievements(FPacketReader& R);
    void HandleAchievementEarned(FPacketReader& R);
    void HandleAchievementCriteria(FPacketReader& R);
    void HandleAchievementDeleted(FPacketReader& R);
    void HandleCriteriaDeleted(FPacketReader& R);
    void RegisterPvpHandlers();
    void RegisterPetitionHandlers();
    void ExpectPetitionRegistrarFromGossip(uint64 Guid);
    void HandlePetitionRegistrar(FPacketReader& R);
    void HandlePetitionSignatures(FPacketReader& R);
    void HandlePetitionDetails(FPacketReader& R);
    void HandlePetitionSignResult(FPacketReader& R);
    void HandlePetitionDecline(FPacketReader& R);
    void HandlePetitionOfferError(FPacketReader& R);
    void HandlePetitionTurnInResult(FPacketReader& R);
    void HandlePetitionRename(FPacketReader& R);
    void HandlePetitionCommandError(bool bArena, uint32 Action, uint32 Code);
    void ClearPetition();
    bool RequestPetitionSignatures();
    void RequestPetitionDetails();
    void RequestPetitionNames();

    uint64 ExpectedPetitionRegistrarGuid = 0;
    uint64 PendingPetitionRenameGuid = 0;
    FString PendingPetitionRenameName;
    uint64 PendingPetitionTurnInGuid = 0;
    uint32 PendingPetitionTurnInRegistrarRevision = 0;
    bool bPendingPetitionArenaTurnIn = false;
    bool bPendingPetitionSignatures = false;
    bool bPendingPetitionDetails = false;
    TSet<uint64> PetitionOfferTargets;
    void RegisterInstanceResetHandlers();
    void HandleSavedInstances(FPacketReader& R);
    void HandleCalendarLockoutUpdated(FPacketReader& R);
    struct FPendingRaidExtension { uint32 Map, Difficulty; uint64 Id; bool bExtend; double Deadline; };
    TOptional<FPendingRaidExtension> PendingRaidExtension;
    void RememberResettableInstance(uint32 FromMap, uint32 ToMap);
    void HandleInstanceOwnership(FPacketReader& R);
    void HandleLastInstance(FPacketReader& R);
    void HandleInstanceReset(FPacketReader& R);
    void HandleInstanceResetFailed(FPacketReader& R);
    bool bOwnsInstance = false;
    uint32 LastResettableMap = MAX_uint32;
    double LastResettableInstanceAt = 0.0;
    void HandleBattlefieldStatus(FPacketReader& R);
    void HandleBattlegroundPlayerJoined(FPacketReader& R);
    void HandleBattlegroundPlayerLeft(FPacketReader& R);
    void HandleBattlegroundNotice(FPacketReader& R, bool bJoined);
    void HandleArenaUnitDestroyed(FPacketReader& R);
    void HandleBattlefieldList(FPacketReader& R);
    void HandlePvpScores(FPacketReader& R);
    void HandlePvpPositions(FPacketReader& R);
    void HandlePvpResult(FPacketReader& R);
    void HandleArenaRoster(FPacketReader& R);
    void HandleArenaStats(FPacketReader& R);
    void HandleArenaInvite(FPacketReader& R);
    void HandleArenaResult(FPacketReader& R);
    void HandleArenaEvent(FPacketReader& R);
    void HandleWorldPvpEntry(FPacketReader& R);
    void HandleWorldPvpQueueInvite(FPacketReader& R);
    void HandleWorldPvpQueued(FPacketReader& R);
    void HandleWorldPvpEntered(FPacketReader& R);
    void HandleWorldPvpLeft(FPacketReader& R);
    void AddWorldPvpEvent(uint32 Id,uint32 Kind,uint32 A=0,uint32 B=0,uint32 C=0,uint32 D=0);
    void HandleItemQueryResponse(FPacketReader& R);
    void HandleBuyItemResult(FPacketReader& R);
    void HandleBuyItemFailure(FPacketReader& R);
    void HandleSellItemResult(FPacketReader& R);
    void HandleQuestgiverQuestList(FPacketReader& R);
    void HandleLootRemoved(FPacketReader& R);
    void HandleLootClearMoney(FPacketReader& R);
    void HandleLootStartRoll(FPacketReader& R);
    void HandleRandomRoll(FPacketReader& Reader);
    void HandleLootRoll(FPacketReader& R);
    void HandleLootRollWon(FPacketReader& R);
    void HandleLootAllPassed(FPacketReader& R);
    void HandleMasterLootList(FPacketReader& R);
    // Handler function pointer type
    using HandlerFunc = void (FWowPacketHandler::*)(FPacketReader&);

    // Dispatch table
    TMap<uint16, HandlerFunc> Handlers;

    // Individual handlers
    void HandleLoginVerifyWorld(FPacketReader& R);
    void HandleTriggerCinematic(FPacketReader& R);
    void HandleLoginSetTimeSpeed(FPacketReader& R);
    void HandleUpdateObject(FPacketReader& R);
    void HandleCompressedUpdateObject(FPacketReader& R);
    void HandleDestroyObject(FPacketReader& R);
    void HandleGameObjectDespawnAnimation(FPacketReader& R);
    void HandleGameObjectCustomAnimation(FPacketReader& R);
    void HandleFishNotHooked(FPacketReader& R);
    void HandleFishEscaped(FPacketReader& R);
    void HandleMovement(FPacketReader& R);
    void HandleLocalKnockBack(FPacketReader& R);
    void HandleObserverKnockBack(FPacketReader& R);
    void HandleClientControl(FPacketReader& R);
    void HandlePreResurrect(FPacketReader& R);
    void HandleDurabilityDeath(FPacketReader& R);
    void HandleMultipleMoves(FPacketReader& R);
    bool HandleMovementOrder(uint16 Opcode, const TArray<uint8>& Data);
    bool HandleMovementEffect(uint16 Opcode, const TArray<uint8>& Data);
    void SendMovementOrderAck(uint16 Opcode, uint64 Guid, uint32 Counter,
        const FWowMovementInfo& Movement, TOptional<float> Value = {});
    bool HandleForcedSpeed(uint16 Opcode, const TArray<uint8>& Data);
    void HandleLocalFlightPermission(bool bCanFly, const TArray<uint8>& Data);
    uint64 LastLocalMovementGuid = 0;
    FWowMovementInfo LastLocalMovement;
    struct FSeatRootOrder
    {
        uint16 AckOpcode;
        uint32 Counter;
    };
    struct FVehicleSeatChange
    {
        uint64 Rider = 0;
        double Deadline = 0;
        TArray<FSeatRootOrder> RootOrders;
    };
    FVehicleSeatChange PendingSeatChange;
    struct FPendingVehiclePassengerEjections
    {
        uint64 OwnerGuid = 0;
        uint32 VehicleId = 0;
        TSet<uint64> Passengers;
    } PendingVehiclePassengerEjections;
    void ObserveVehiclePassengerEjection(const FWowEntity& Entity);
    uint64 PendingRideGuid = 0;
    double PendingRideDeadline = 0.0;
    void HandleCancelExpectedRide(FPacketReader& R);
    void HandleBreakTarget(FPacketReader& R);
    void BeginVehicleSeatChange(uint64 Rider);
    void FinishVehicleSeatChange();
    friend class FWowVehicleSeatRootAckTest;
    void HandleMessageChat(FPacketReader& R);
    void HandleTutorialFlags(FPacketReader& R);
    void ResetTutorialFlags();
    bool SetTutorialFlag(int32 ZeroBasedId);
    bool SetAllTutorialFlags(bool bFlagged);
    static constexpr int32 TutorialWordCount = 8;
    uint32 TutorialFlags[TutorialWordCount] = {};
    bool bHasTutorialFlags = false;
    friend class FWowTutorialPacketsTest;
    void HandleFeatureSystemStatus(FPacketReader& R);
    void HandleChatComplaintResult(FPacketReader& R);
    friend class UWowConnectionManager;
    friend class FWowChatComplaintPacketsTest;
    TArray<uint64> ComplainedChatSenders;
    void RememberChatComplaint(uint64 SenderGuid);
    void HandleServerMotd(FPacketReader& R);
    // Remains monotonic when the character's calendar is reset.
    uint64 CalendarHolidaySerial = 0;
    void HandleCalendarPending(FPacketReader& R);
    void HandleCalendarList(FPacketReader& R);
    void HandleCalendarEvent(FPacketReader& R);
    void HandleCalendarEventUpdated(FPacketReader& R);
    void HandleCalendarInvite(FPacketReader& R);
    void HandleCalendarInviteRemoved(FPacketReader& R);
    void HandleCalendarStatus(FPacketReader& R);
    void HandleCalendarCommandResult(FPacketReader& R);
    void HandleCalendarInviteAlert(FPacketReader& R);
    void HandleCalendarInviteRemovedAlert(FPacketReader& R);
    void HandleCalendarRemovedAlert(FPacketReader& R);
    void HandleCalendarClearPending(FPacketReader& R);
    void QueryCalendarName(uint64 Guid, bool bNeedsClass);
    void RequestCalendarDetails(uint64 Event, bool bRefresh);
    const FWowCalendarEvent* CalendarActionEvent(uint64 EventId) const;
    bool SendCalendarAction(uint32 Opcode, FWowCalendarAction Action, const TArray<uint8>& Data);
    bool IsCalendarAction(EWowCalendarAction Kind, uint64 Event = 0) const;
    void CompleteCalendarAction();
    void RemoveCalendarFromSnapshot(uint64 EventId, bool bCompleteAction = false);
    void HandleGmMessageChat(FPacketReader& R);
    void ParseMessageChat(FPacketReader& R,bool Gm);
    void HandleInitialSpells(FPacketReader& R);
    void HandleActionButtons(FPacketReader& R);
    void HandleTimeSyncReq(FPacketReader& R);
    void HandleSpellStart(FPacketReader& R);
    void HandleSpellGo(FPacketReader& R);
    void ApplyCastResources(const FWowSpellLaunch& Cast, const FSpellDbcEntry* Definition, bool bLaunched);
    void ApplyRuneProgress(int32 Slot, uint8 Progress, double Now);
    void HandleConvertRune(FPacketReader& R);
    void HandleResyncRunes(FPacketReader& R);
    void HandleAddRunePower(FPacketReader& R);
    void HandleMeleeRangeError(FPacketReader& R);
    void HandleMeleeFacingError(FPacketReader& R);
    void HandleSpellFailure(FPacketReader& R);
    void HandleSpellFailedOther(FPacketReader& R);
    void ReadSpellFailure(FPacketReader& R, ECastFailurePacket Source);
    void HandleSpellCooldown(FPacketReader& R);
    void HandleClearSpellCooldown(FPacketReader& R);
    void HandleAttackerStateUpdate(FPacketReader& R);
    void HandleSpellDamageLog(FPacketReader& R);
    void HandleSpellHealLog(FPacketReader& R);
    void HandleCombatPacket(uint32 Opcode,FPacketReader& R);
    void RecordSpellCombat(FWowCombatEntry Entry);
    void RecordCastFailure(uint64 Caster,uint32 Spell,uint8 Reason,const FWowCastFailureArgs& Args);
    void HandleCastFailure(uint64 Caster,uint32 Spell,uint8 Counter,uint8 Reason,ECastFailurePacket Source,
        const FWowCastFailureArgs& Args = {}, bool bOrdinaryPet = false, bool bControlledRequest = false);
    void RecordUnitDeath(uint64 Guid);
    void RecordAuraChanges(uint64 Guid,const TArray<FAuraInfo>& Previous,bool Initial);
    void HandleAttackStart(FPacketReader& R);
    void SetLocalAutoRepeatSpell(uint32 Spell);
    void HandleCancelAutoRepeat(FPacketReader& R);
    void HandleAttackStop(FPacketReader& R);
    void HandleAuraUpdate(FPacketReader& R);
    void HandleComboPointsUpdate(FPacketReader& R);
    uint64 ComboTargetGuid = 0;
    uint8 ComboPoints = 0;
    void HandleAuraUpdateAll(FPacketReader& R);
    void HandleAuraRecords(FPacketReader& R,uint64 TargetGuid,bool All=false);
    void HandlePowerUpdate(FPacketReader& R);
    void HandleMonsterMove(FPacketReader& R);
    void HandleMonsterMoveTransport(FPacketReader& R);
    void ReadMonsterMove(FPacketReader& R, bool bTransport);
    void HandlePlayerVehicleData(FPacketReader& R);
    void HandleInventoryChangeFailure(FPacketReader& R);
    void HandleItemTimeUpdate(FPacketReader& R);
    void HandleItemEnchantTimeUpdate(FPacketReader& R);
    void HandleAddonInfo(FPacketReader& R);
    void HandleEquipmentSetList(FPacketReader& R);
    void HandleEquipmentSetSaved(FPacketReader& R);
    void HandleEquipmentSetUseResult(FPacketReader& R);
    TArray<FWowEquipmentSet> EquipmentSets;
    FString PendingEquipmentSetName;
    FWowEquipmentSetSwap EquipmentSetSwap;
    uint32 EquipmentSetRevision = 0;
    uint32 EquipmentSetSession = 0;
    uint32 EquipmentSetSwapRevision = 0;
    bool bEquipmentSetListLoaded = false;
    void HandleLootResponse(FPacketReader& R);
    void HandleLootList(FPacketReader& R);
    void HandleLootReleaseResponse(FPacketReader& R);
    void ReleaseActiveLootSource();
    TMap<uint64, uint32> PendingLocalLootReleases;
    void HandleItemPushResult(FPacketReader& R);
    void HandleLootMoneyNotify(FPacketReader& R);
    void HandleListInventory(FPacketReader& R);

    // Quest handlers
    void HandleQuestgiverStatus(FPacketReader& R);
    void HandleQuestgiverStatuses(FPacketReader& R);
    void HandleGameObjectQueryResponse(FPacketReader& R);
    void HandleMinimapPing(FPacketReader& R);
    void HandleQuestQueryResponse(FPacketReader& R);
    void HandleQuestgiverQuestDetails(FPacketReader& R);
    void HandleQuestShareResult(FPacketReader& R);
    void HandleQuestConfirmAccept(FPacketReader& R);
    void HandleInstanceLockWarning(FPacketReader& R);
    void HandleQuestgiverRequestItems(FPacketReader& R);
    void HandleQuestgiverOfferReward(FPacketReader& R);
    void HandleQuestgiverQuestComplete(FPacketReader& R);
    void RegisterQuestProgressHandlers();
    void HandleQueryTimeResponse(FPacketReader& R);
    TOptional<double> QuestResetAt;
    TOptional<double> NextQuestResetQueryAt;
    void RegisterItemTextHandlers();
    void RegisterTicketHandlers();
    bool BeginTicketSession();
    bool IsTicketSession() const;
    bool CanChangeTicket(uint32 ExpectedRevision, EWowTicketEvent RequiredKind, bool bRequireEnabled);
    bool SendTicketQuery();
    bool SendTicketAction(FWowTicketState::EAction Action, uint16 Opcode, const TArray<uint8>& Body = {});
    bool SendNewTicket(const FString& Text, bool bNeedResponse, bool bFollowUp);
    void PublishTicket(FWowTicketEvent Event, bool bReplay = false);
    void QueueTicketEvent(FWowTicketEvent Event);
    void TicketError(const TCHAR* Key);
    void QueueTicketSurvey();
    void HandleTicketStatus(FPacketReader& Reader);
    void HandleTicketSnapshot(FPacketReader& Reader);
    void HandleTicketCreated(FPacketReader& Reader);
    void HandleTicketUpdated(FPacketReader& Reader);
    void HandleTicketDeleted(FPacketReader& Reader);
    void HandleTicketStatusUpdate(FPacketReader& Reader);
    void HandleTicketResponse(FPacketReader& Reader);
    void HandleTicketResponseStatus(FPacketReader& Reader);
    void HandleTicketResponseError(FPacketReader& Reader);
    void HandleTicketSave(FPacketReader& Reader, bool bCreate);
    void HandleSocketGemsResult(FPacketReader& R);
    uint64 PendingSocketItem = 0;
    double PendingSocketUntil = 0.;
    uint32 SocketResultRevision = 0;
    uint64 SocketResultItem = 0;
    void HandleReadItemOK(FPacketReader& R);
    void HandleReadItemFailed(FPacketReader& R);
    void HandleGameObjectPageText(FPacketReader& R);
    void HandlePageText(FPacketReader& R);
    void OnReadingGameObjectTemplate(uint32 Entry);
    void OnItemTextCreatorName(uint64 Guid, const FString& Name);
    void OpenItemText(FItemTextDocument Document);
    void OpenInventoryItemText(const FWowItemEntity& Item, const FWowItemTemplate& Template, bool bLetter);
    void DeliverItemTextPage();
    struct FItemTextPage { FString Text; uint32 Next = 0; };
    TMap<uint32, FItemTextPage> ItemTextPages;
    TMap<uint32, double> ExpectedItemTextPages;
    TSet<uint64> ApprovedItemTextGuids;
    uint64 PendingItemReadGuid = 0;
    uint64 PendingWorldItemText = 0;
    double PendingItemReadUntil = 0;
    void RegisterTotemHandlers();
    void HandleTotemCreated(FPacketReader& R);
    void ForgetRemovedTotem(uint64 Guid);
    void OnTotemUnitCreated(const FWowEntity& Entity);
    void OnTotemUnitName(uint32 Entry, const FString& Name, const FString& Title);
    void ClearTotemSlot(uint8 Slot);
    FTotemSlot Totems[TotemSlotCount];
    void HandleCompletedQuests(FPacketReader& R);
    void HandleQuestInvalid(FPacketReader& R);
    void HandleQuestFailed(FPacketReader& R);
    void HandleQuestLogFull(FPacketReader& R);
    void HandleQuestTimerFailed(FPacketReader& R);
    void HandleQuestUpdateAddKill(FPacketReader& R);
    void HandleQuestUpdateComplete(FPacketReader& R);

    // Talent handlers
    void HandleTalentsInfo(FPacketReader& R);
    void HandleInspectTalents(FPacketReader& R);
    void HandleInspectHonor(FPacketReader& R);
    void HandleInspectArena(FPacketReader& R);
    void HandleArenaIdentity(FPacketReader& R);
    void HandleLearnedSpell(FPacketReader& R);
    void HandleSupersededSpell(FPacketReader& R);
    void ReplaceSpellActions(uint32 OldId,uint32 NewId);
    void HandleRemovedSpell(FPacketReader& R);

    // ── Social / Guild / Friends handlers ──────────────────────────────────
    void HandleFriendList(FPacketReader& R);
    void HandleFriendStatus(FPacketReader& R);
    void HandleGuildInfo(FPacketReader& R);
    void HandleGuildRoster(FPacketReader& R);
    void HandleGuildQuery(FPacketReader& R);
    void HandleGuildInvite(FPacketReader& R);
    void HandleGuildResult(FPacketReader& R);
    void HandleGuildLog(FPacketReader& R);
    void HandleGuildPermissions(FPacketReader& R);
    void HandleGuildBankList(FPacketReader& R);
    void HandleGuildBankMoneyAllowance(FPacketReader& R);
    void HandleGuildBankLog(FPacketReader& R);
    void HandleGuildBankText(FPacketReader& R);
    void ClearGuildBankText(uint8 Tab);
    void ClearGuildBankLogs();
    void CheckGuildBankMembership();
    void PrepareGuildBankRefresh();
    void SendGuildBankPermissions();
    uint64 CountCarriedGuildBankItem(uint32 ItemId) const;
    void ReconcileGuildBankWithdrawal();
    void FinishGuildBankWithdrawal(EGuildBankWithdrawalFailure Failure = EGuildBankWithdrawalFailure::None);
    TOptional<EGuildBankWithdrawal> CheckGuildBankItemMove(uint8 Tab);
    EGuildBankWithdrawal MoveGuildBankItemWithBag(uint8 Tab, uint8 Slot, uint8 Bag, uint8 BagSlot, uint32 Count,
        bool bDeposit, double Now);
    struct FPendingGuildBankWithdrawal
    {
        uint8 Tab = 0;
        uint8 Slot = 0;
        uint32 ItemId = 0;
        uint32 Count = 0;
        uint32 Remaining = 0;
        uint64 CarriedBefore = 0;
        double SentAt = 0.0;
        bool bLackedBagSpace = false;
        bool bVaultConfirmed = false;
        bool bRequestedReadback = false;
        // A zero BagSlot denotes the existing auto-store path.
        uint8 Bag = 0;
        uint8 BagSlot = 0;
        uint32 ExpectedVaultCount = 0;
        uint32 ExpectedBagCount = 0;
        uint64 BagItemGuid = 0;
        bool bDeposit = false;
        uint64 VaultTotalBefore = 0;
    };
    TOptional<FPendingGuildBankWithdrawal> PendingGuildBankWithdrawal;
    struct FPendingGuildBankSlotMove
    {
        struct FEndpoint
        {
            uint8 Tab;
            uint8 Slot;
            uint32 ExpectedItem;
            uint32 ExpectedCount;
            uint32 ExpectedRemaining;
            bool bConfirmed = false;
            bool bReadBack = false;
            bool IsSlot(uint8 InTab, uint8 InSlot) const { return Tab == InTab && Slot == InSlot; }
        };
        FEndpoint Source;
        FEndpoint Destination;
        double SentAt;
    };
    TOptional<FPendingGuildBankSlotMove> PendingGuildBankSlotMove;
    void ReconcileGuildBankSlotMove(uint8 Tab, bool bFull, const TMap<uint8, FWowGuildBankItem>& Changes);
    void PollGuildBankSlotMove(double Now);
    struct FPendingGuildBankDeposit
    {
        uint64 Banker;
        uint64 Player;
        uint32 ExpectedWallet;
        double SentAt;
        uint32 Amount;
        uint32 Guild;
        bool bSawDebit = false;
        bool bSawBankCredit = false;
        TOptional<uint32> RequestedLogRevision = {};
    };
    TOptional<FPendingGuildBankDeposit> PendingGuildBankDeposit;
    struct FPendingGuildBankMoneyWithdrawal
    {
        uint64 Banker;
        uint64 Player;
        uint32 ExpectedWallet;
        double SentAt;
        uint32 Amount;
        int64 ExpectedAllowance;
        bool bSawCredit = false;
        bool bSawBalanceEvent = false;
        bool bReceivedReadback = false;
    };
    TOptional<FPendingGuildBankMoneyWithdrawal> PendingGuildBankMoneyWithdrawal;
    void ReconcileGuildBankMoney();
    bool bGuildBankMoneyAllowanceKnown = false;
    EGuildBankWithdrawalFailure GuildBankWithdrawalFailure = EGuildBankWithdrawalFailure::None;
    uint32 GuildPermissionGuildId = 0;
    uint32 GuildPermissionRepliesPending = 0;
    uint32 GuildBankPlayerRank = 0;
    uint32 GuildBankPermissionRank = 0;
    bool GuildBankAwaitingPermissions = false;
    bool GuildBankAwaitingActivation = false;
    bool GuildBankTabPending[GuildBankMaxTabs] = {};
    bool GuildBankTabsToReload[GuildBankMaxTabs] = {};
    TOptional<FString> GuildBankTabText[GuildBankMaxTabs];
    bool GuildBankTextRequested[GuildBankMaxTabs] = {};
    bool GuildBankLogsPending[GuildBankMaxTabs + 1] = {};
    void HandleTabardOpen(FPacketReader& R);
    void HandleTabardResult(FPacketReader& R);
    void HandleItemRefundInfo(FPacketReader& R);
    void HandleItemRefundResult(FPacketReader& R);
    void HandleGuildEvent(FPacketReader& R);
    void HandleChannelNotify(FPacketReader& R);
    void HandleChannelList(FPacketReader& R);
    void HandleChannelUserList(FPacketReader& R,bool Remove);
    void HandleGroupList(FPacketReader& R);
    void HandleRaidTargetUpdate(FPacketReader& R);
    void HandleRaidReadyCheck(FPacketReader& R);
    void HandleRaidReadyCheckConfirm(FPacketReader& R);
    void HandleRaidReadyCheckFinished(FPacketReader& R);
    void HandlePartyCommandResult(FPacketReader& R);
    void HandleGroupInvite(FPacketReader& R);
    void HandleGroupInviteDeclined(FPacketReader& R);
    void HandleWho(FPacketReader& R);

    // ── Taxi / Flight Path handlers ─────────────────────────────────────────
    void HandleShowTaxiNodes(FPacketReader& R);
    void HandleActivateTaxiReply(FPacketReader& R);
    void HandleNewTaxiPath(FPacketReader& R);
    void HandleTaxiNodeStatus(FPacketReader& R);
    TMap<uint64, bool> TaxiNodeKnown;
    TSet<uint64> PendingTaxiNodeStatus;
    void HandleNameQueryResponse(FPacketReader& R);
    void HandleCreatureQueryResponse(FPacketReader& R);

    // ── Emote handlers ──────────────────────────────────────────────────────
    void HandleEmote(FPacketReader& R);
    void HandleTextEmote(FPacketReader& R);

    // ── Warden / Teleport handlers ──────────────────────────────────────────
    void HandleWardenData(FPacketReader& R);
    void HandleMoveTeleport(FPacketReader& R);
    void HandleQuestPois(FPacketReader& R);
    void HandleCorpseQuery(FPacketReader& R);
    void HandleDeathRelease(FPacketReader& R);
    void HandleGossipPoi(FPacketReader& R);
    void HandleTransferPending(FPacketReader& R);
    void HandleTransferAborted(FPacketReader& R);
    void HandleCharacterLoginFailed(FPacketReader& R);
    void HandleAreaTriggerMessage(FPacketReader& R);
    void HandleRaidGroupOnly(FPacketReader& R);
    void ClearInstanceBoot();
    double InstanceBootDeadline = 0.0;
    void HandleNewWorld(FPacketReader& R);

    // ── Death / Corpse / Resurrection handlers ──────────────────────────────
    void HandleCorpseReclaimDelay(FPacketReader& R);
    void HandleResurrectRequest(FPacketReader& R);
    void HandleSpiritHealerConfirm(FPacketReader& R);
    void HandleAreaSpiritHealerTime(FPacketReader& R);
    void CloseAreaSpiritHealer();
    double AreaSpiritGuideDistanceSquared(const FWowPlayerEntity& Player, const FWowEntity* Guide) const;
    uint64 AreaSpiritHealerPlayer = 0;
    bool bAreaSpiritHealerQuery = false;
    bool bAreaSpiritHealerQueueSent = false;
    bool bAreaSpiritHealerAuraSeen = false;
    bool bAreaSpiritHealerCancelSent = false;
    void HandleLetterText(FPacketReader& R);
    void SendNextLetterQuery();
    TMap<uint64, FString> LetterTexts;
    TArray<uint64> PendingLetterTexts;
    uint64 FailedLetterGuid = 0;

    // ── Player progression handlers ─────────────────────────────────────────
    void HandleLevelUpInfo(FPacketReader& R);
    void HandleLogXPGain(FPacketReader& R);
    void HandleExplorationExperience(FPacketReader& R);
    void HandleEnvironmentalDamageLog(FPacketReader& R);
    void HandleBindPointUpdate(FPacketReader& R);
    void HandlePlayerBound(FPacketReader& R);
    void HandlePlaySound(FPacketReader& R);
    void HandleBinderConfirm(FPacketReader& R);
    void HandlePlayedTime(FPacketReader& R);

    // ── World state handlers ────────────────────────────────────────────────
    void HandleWeather(FPacketReader& R);
    void HandleInitWorldStates(FPacketReader& R);
    void HandleUpdateWorldState(FPacketReader& R);

    // ── Proficiency handlers ────────────────────────────────────────────────
    void HandleSetProficiency(FPacketReader& R);
    void HandleDismount(FPacketReader& R);
    TMap<uint64,uint32> DeferredDismounts;
    void FinishDeferredDismounts();
    void HandleClientCacheVersion(FPacketReader& R);
    void HandleLearnedDanceMoves(FPacketReader& R);
    void HandleAiReaction(FPacketReader& R);
    void HandleAccountDataTimes(FPacketReader& R);
    void HandleStandStateUpdate(FPacketReader& R);
    void HandleEnableBarberShop(FPacketReader& R);
    void HandleBarberShopResult(FPacketReader& R);
    bool CanEditBarberStyle();
    struct FPetNameTarget
    {
        uint64 Guid = 0;
        uint32 Number = 0;
        uint32 Timestamp = 0;
        bool operator==(const FPetNameTarget& Other) const
        {
            return Guid == Other.Guid && Number == Other.Number && Timestamp == Other.Timestamp;
        }
    };
    FPetNameTarget NamedLocalPet;
    FString LocalPetName;
    TMap<uint32, FPetNameTarget> PendingPetNames;
    struct FPendingPetRename
    {
        FPetNameTarget Pet;
        FString Name;
        double SentAt = 0.0;
    };
    FPendingPetRename PendingPetRename;
    struct FPendingPetAbandon
    {
        FPetNameTarget Pet;
        double SentAt = 0.0;
    };
    FPendingPetAbandon PendingPetAbandon;
    const FWowEntity* OwnedHunterPet() const;
    FPetNameTarget LocalPetNameTarget() const;
    void RefreshLocalPetName();
    void ReconcileHunterPetManagement();
    void HandlePetNameResponse(FPacketReader& Reader);
    void HandlePetNameInvalid(FPacketReader& Reader);

    void RegisterHunterServiceHandlers();
    void HandleStableList(FPacketReader& Reader);
    void HandleStableResult(FPacketReader& Reader);
    void HandleTalentWipeOffer(FPacketReader& Reader);
    void HandleSummonOffer(FPacketReader& Reader);
    uint64 PendingStableListGuid = 0;
    uint64 ClosedStableListGuid = 0;
    void HandleTrainerList(FPacketReader& R);
    void HandleTrainerBuySucceeded(FPacketReader& R);
    void HandleTrainerBuyFailed(FPacketReader& R);
    void HandleUnlearnedTrainerSpells(FPacketReader& R);
    void HandleAuctionHello(FPacketReader& R);
    void HandleAuctionBrowseList(FPacketReader& R);
    void HandleAuctionOwnerList(FPacketReader& R);
    void HandleAuctionBidderList(FPacketReader& R);
    void HandleAuctionPendingSales(FPacketReader& R);
    void HandleAuctionResult(FPacketReader& R);
    void HandleAuctionBidderNotification(FPacketReader& R);
    void HandleAuctionOwnerNotification(FPacketReader& R);
    void HandleAuctionRemovedNotification(FPacketReader& R);
    void ReadAuctionList(FPacketReader& R, EWowAuctionList List);
    void SortAuctionList(EWowAuctionList List);
    void SendNextAuctionStack();
    TOptional<uint8> PendingLocalStandState;
    void HandleCancelCombat(FPacketReader& R);
    void HandleInstanceDifficulty(FPacketReader& R);
    void HandlePlayObjectSound(FPacketReader& R);
    void HandlePlaySpellVisual(FPacketReader& R);
    void HandlePlaySpellImpact(FPacketReader& R);
    void ReadDirectSpellVisual(FPacketReader& R, bool bImpact);
    void HandlePartyMemberStats(FPacketReader& R);
    void HandlePartyMemberStatsFull(FPacketReader& R);
    void ParsePartyMemberStats(FPacketReader& R,bool Full);
    void HandleGroupDestroyed(FPacketReader& R);
    void HandleGroupUninvite(FPacketReader& R);
    void HandleGroupLeader(FPacketReader& R);
    void HandleForcedReactions(FPacketReader& R);

    // ── NPC interaction handlers ────────────────────────────────────────────
    void HandleGossipMessage(FPacketReader& R);
    struct FNpcTextOption
    {
        float Weight = 0;
        FString Male;
        FString Female;
        uint32 Language=0;
        TArray<FWowDialogEmote> Emotes;
    };
    TMap<uint32, TArray<FNpcTextOption>> NpcTextCache;
    void SelectGossipGreeting(const TArray<FNpcTextOption>& Options);
    void HandleNpcTextUpdate(FPacketReader& R);
    void HandleGossipComplete(FPacketReader& R);

    // ── Mail system handlers ────────────────────────────────────────────────
    void HandleShowMailbox(FPacketReader& R);
    void HandleMailListResult(FPacketReader& R);
    void HandleMailResult(FPacketReader& R);
    void HandleNextMailTime(FPacketReader& R);
    void HandleReceivedMail(FPacketReader& R);

    // ── Pet system handlers ─────────────────────────────────────────────────
    void HandlePetSpells(FPacketReader& R);
    struct FControlledCastRequest { uint64 Caster = 0; uint32 Spell = 0; double Expires = 0.; };
    TMap<uint8, FControlledCastRequest> ControlledCastRequests;
    bool SendControlledSpellCast(const FSpellDbcEntry& Spell, uint8 Counter, uint64 SelectedGuid,
        const FVector* Ground, const FWowVehicleSpellTrajectory* Trajectory);
    bool IsControlledSpellCastPending(uint8 Counter, uint32 Spell) const;
    void HandlePetLearnedSpell(FPacketReader& R);
    void HandlePetUnlearnedSpell(FPacketReader& R);
    void HandlePetSpellNotice(FPacketReader& R, bool bLearned);
    void HandlePetTameFailure(FPacketReader& R);

    // ── Duel system handlers ────────────────────────────────────────────────
    void HandleDuelRequested(FPacketReader& R);
    void HandleDuelOutOfBounds(FPacketReader& R);
    void HandleDuelInBounds(FPacketReader& R);
    void HandleDuelComplete(FPacketReader& R);
    void HandleDuelWinner(FPacketReader& R);
    void HandleDuelCountdown(FPacketReader& R);

    // ── Trade system handlers ───────────────────────────────────────────────
    void HandleTradeStatus(FPacketReader& R);
    void HandleTradeStatusExtended(FPacketReader& R);

    // ── Bank system handlers ────────────────────────────────────────────────
    void HandleShowBank(FPacketReader& R);

    // Internal parsing
    struct FObjectUpdate
    {
        uint8 Type = 0;
        uint8 ObjectType = 0;
        uint16 MovementFlags = 0;
        uint64 Guid = 0;
        uint32 VehicleId = 0;
        TOptional<uint32> TransportProgress;
        TOptional<FQuat> WorldRotation;
        FWowMovementInfo Movement;
        TArray<TPair<uint16, uint32>> Fields;
        TArray<uint64> Removed;
    };
    bool ApplyObjectUpdatePacket(FPacketReader& R, uint32& BlockCount);
    static bool ReadUpdateBlock(FPacketReader& R, FObjectUpdate& Update);
    static bool ReadUpdateMovement(FPacketReader& R, FObjectUpdate& Update);
    static bool ReadMovementInfo(FPacketReader& R, FWowMovementInfo& Out);
    static bool ReadUpdateFields(FPacketReader& R, TArray<TPair<uint16, uint32>>& Fields);
    void ApplyUpdateBlock(const FObjectUpdate& Update);
    void ApplyUpdateFields(const TArray<TPair<uint16, uint32>>& Fields, FWowEntity& Entity);

    TOptional<TPair<uint32, uint32>> PendingTransportMapTransfer;

    // Internal Warden response sender (bound to WardenHandler)
    void SendWardenResponse(uint32 Opcode, const TArray<uint8>& Data);

    // Stats
    int32 EntitiesCreated = 0;
    int32 EntitiesUpdated = 0;
    int32 EntitiesDestroyed = 0;
};
