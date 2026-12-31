#pragma once
#include "CoreMinimal.h"
#include "WowUpdateFields.h"

// Spline movement waypoint for SMSG_MONSTER_MOVE
struct FWowSplineWaypoint
{
    FVector Position = FVector::ZeroVector;

    FWowSplineWaypoint() = default;
    FWowSplineWaypoint(const FVector& InPosition) : Position(InPosition) {}
};

namespace WowSplineFlags
{
    inline constexpr uint32 Done = 0x00000100;
    inline constexpr uint32 Falling = 0x00000200;
    inline constexpr uint32 NoSpline = 0x00000400;
    inline constexpr uint32 Parabolic = 0x00000800;
    inline constexpr uint32 Flying = 0x00002000;
    inline constexpr uint32 FixedOrientation = 0x00004000;
    inline constexpr uint32 FinalPoint = 0x00008000;
    inline constexpr uint32 FinalTarget = 0x00010000;
    inline constexpr uint32 FinalAngle = 0x00020000;
    inline constexpr uint32 Cyclic = 0x00080000;
    inline constexpr uint32 Animation = 0x00200000;
    inline constexpr uint32 Frozen = 0x00400000;
    inline constexpr uint32 TransportEnter = 0x00800000;
    inline constexpr uint32 TransportExit = 0x01000000;
    inline constexpr uint32 Backward = 0x08000000;
}

struct FWowCreateSpline
{
    FVector LeadingControl = FVector::ZeroVector;
    FVector TrailingControl = FVector::ZeroVector;
    FVector Endpoint = FVector::ZeroVector;
    TArray<double> SegmentLengths;
    float DurationModifier = 1.f;
    float NextDurationModifier = 1.f;
    float VerticalAcceleration = 0.f;
    uint32 EffectStart = 0;
    bool bCatmullRom = false;
    bool bTransportRelative = false;
};

namespace WowMovementFlags
{
    inline constexpr uint32 ON_TRANSPORT = 0x00000200;
    inline constexpr uint32 DISABLE_GRAVITY = 0x00000400;
    inline constexpr uint32 PITCH_UP = 0x00000040;
    inline constexpr uint32 PITCH_DOWN = 0x00000080;
    inline constexpr uint32 ROOT = 0x00000800;
    inline constexpr uint32 FALLING = 0x00001000;
    inline constexpr uint32 FALLING_FAR = 0x00002000;
    inline constexpr uint32 PENDING_STOP = 0x00004000;
    inline constexpr uint32 PENDING_STRAFE_STOP = 0x00008000;
    inline constexpr uint32 PENDING_FORWARD = 0x00010000;
    inline constexpr uint32 PENDING_BACKWARD = 0x00020000;
    inline constexpr uint32 PENDING_STRAFE_LEFT = 0x00040000;
    inline constexpr uint32 PENDING_STRAFE_RIGHT = 0x00080000;
    inline constexpr uint32 PENDING_ROOT = 0x00100000;
    inline constexpr uint32 SWIMMING = 0x00200000;
    inline constexpr uint32 ASCENDING = 0x00400000;
    inline constexpr uint32 DESCENDING = 0x00800000;
    inline constexpr uint32 CAN_FLY = 0x01000000;
    inline constexpr uint32 FLYING = 0x02000000;
    inline constexpr uint32 SPLINE_ELEVATION = 0x04000000;
    inline constexpr uint32 WATER_WALK = 0x10000000;
    inline constexpr uint32 SAFE_FALL = 0x20000000;
    inline constexpr uint32 HOVER = 0x40000000;
    inline constexpr uint32 SurfaceEffects = WATER_WALK | SAFE_FALL | HOVER;
}

namespace WowMovementFlag2
{
    inline constexpr uint16 NoStrafe = 0x0001;
    inline constexpr uint16 DisableGravity = 0x0004;
    inline constexpr uint16 AlwaysAllowPitching = 0x0020;
    inline constexpr uint16 InterpolatedMovement = 0x0400;
}

// Movement info for a living entity
struct WOWNETWORK_API FWowMovementInfo
{
    FVector Position = FVector::ZeroVector;
    bool bPositionFromCreate = false;
    float Orientation = 0.0f;
    uint32 MoveFlags = 0;
    uint16 MoveFlags2 = 0;
    uint32 FallTime = 0;
    float Pitch = 0;
    float JumpZSpeed = 0;
    float JumpSinAngle = 0;
    float JumpCosAngle = 1;
    float JumpXYSpeed = 0;
    float RunSpeed = 7.0f;
    float RunBackSpeed = 4.5f;
    float SwimSpeed = 4.722f;
    float SwimBackSpeed = 2.5f;
    float FlightSpeed = 7.0f;
    float FlightBackSpeed = 4.5f;
    float TurnRate = 3.1415f;
    float PitchRate = 0.0f;
    float WalkSpeed = 2.5f;
    float CollisionHeight = 0.0f;
    uint64 TransportGuid = 0;
    FVector TransportOffset = FVector::ZeroVector;
    float TransportOrientation = 0.0f;
    uint32 TransportTime = 0;
    uint32 TransportTime2 = 0;
    int8 TransportSeat = -1;
    void FollowTransport(const FWowMovementInfo& Base)
    {
        bPositionFromCreate = false;
        Position = Base.Position + TransportOffset.RotateAngleAxis(FMath::RadiansToDegrees(Base.Orientation), FVector::UpVector);
        Orientation = Base.Orientation + TransportOrientation;
    }
    float SplineElevation = 0;
    double KnockbackReceivedAt = 0;
    double SplineFlightFallStartedAt = 0;
    double GetSplineFlightFallDistance(double Now) const;

    // Spline movement data from SMSG_MONSTER_MOVE
    bool bHasActiveSpline = false;
    bool bTaxiSpline = false;
    uint32 SplineId = 0;
    uint32 SplineFlags = 0;
    uint32 SplineDuration = 0;  // Movement duration in milliseconds
    float SplineElapsed = 0.0f; // Time elapsed since spline started
    TArray<FWowSplineWaypoint> SplineWaypoints;
    FVector SplineStartPosition = FVector::ZeroVector;
    uint8 SplineMoveType = 0; // 0=normal, 1=stop, 2=facing point, 3=facing target, 4=facing angle
    FVector SplineFacingPoint = FVector::ZeroVector;
    uint64 SplineFacingTarget = 0;
    float SplineFacingAngle = 0;
    TOptional<FWowCreateSpline> CreateSpline;
    void CacheCreateSplineLengths();
    float GetSplineSpeed() const;
    void AdvanceSpline(float DeltaSeconds, const FVector* FacingTargetPosition = nullptr,
        const FWowMovementInfo* Transport = nullptr);
};

// Aura information for a single aura slot
struct FAuraInfo
{
    uint32 SpellId = 0;
    uint8 Flags = 0;
    uint8 Level = 0;
    uint8 Charges = 0;
    uint64 CasterGuid = 0;
    uint32 DurationMs = 0;
    uint32 RemainingMs = 0;
    double UpdatedAt = 0;
    bool bActive = false;
};

// WoW item information
struct FWowItem
{
    uint64 Guid = 0;
    uint32 Entry = 0;   // Item template ID
    uint32 Count = 0;
    uint8 Bag = 0;       // 255 = backpack
    uint8 Slot = 0;
    uint8 Quality = 0;   // 0=grey, 1=white, 2=green, 3=blue, 4=purple, 5=orange
};

// Loot item information
struct FWowLootItem
{
    FString Name;
    uint32 ItemId = 0;
    uint32 Count = 0;
    uint32 DisplayId = 0;
    uint32 RandomSuffix = 0;
    uint32 RandomProperty = 0;
    uint8 Quality = 0;
    uint8 Index = 0;
    uint8 SlotType = 0;
    bool bLooted = false;
    bool CanLoot() const { return !bLooted && (SlotType==0 || SlotType==4); }
};

// Vendor item information
struct FWowVendorItem
{
    uint32 Slot = 0;
    uint32 ItemId = 0;
    uint32 DisplayId = 0;
    uint32 MaxCount = 0;
    uint32 Price = 0;
    uint32 MaxDurability = 0;
    uint32 BuyCount = 0;
    uint32 ExtendedCost = 0;
};

struct FWowMerchantState
{
    uint64 Guid=0,Revision=0;
    TArray<FWowVendorItem> Items;
    bool Open=false;
    void Clear() { Guid=0; Items.Empty(); Open=false; ++Revision; }
};

struct FWowItemRefundInfo
{
    uint32 Money=0,Honor=0,Arena=0,Items[5]={},Counts[5]={},PurchasePlayedTime=0;
};

// Mail attachment entry
struct FWowMailAttachment
{
    uint8 AttachmentIndex = 0;
    uint32 ItemGuidLow = 0;
    uint32 ItemEntry = 0;
    struct FEnchantment { uint32 Id=0, Duration=0, Charges=0; };
    FEnchantment Enchantments[7]{};
    int32 RandomPropertyId = 0;
    uint32 SuffixFactor = 0;
    uint32 Count = 0;
    uint32 Charges = 0;
    uint32 MaxDurability = 0;
    uint32 Durability = 0;
    uint8 Reserved = 0;
};

// Mail header/body plus attachment data
struct FWowMailMessage
{
    uint32 MessageId = 0;
    uint8 MessageType = 0;
    uint64 SenderGuid = 0;
    uint32 SenderEntry = 0;
    uint32 COD = 0;
    uint32 Package = 0;
    uint32 Stationery = 0;
    uint32 Money = 0;
    uint32 Checked = 0;
    float DaysLeft = 0.0f;
    uint32 MailTemplateId = 0;
    FString Subject;
    FString Body;
    TArray<FWowMailAttachment> Attachments;
    double ReceivedAt=0;
};

struct FWowMailComposer
{
    uint64 Items[12]={};
    uint32 Money=0,COD=0,Stationery=41,Package=0;
    bool Showing=false,Sending=false;
    int32 LockIndex=-1;
    bool LockNotified=false;
    struct FPendingAttachment
    {
        int32 Index=-1;
        uint8 Bag=255,Slot=0;
        uint64 Guid=0,SourceGuid=0,PreviousGuid=0;
        uint32 Entry=0,Count=0,SourceCount=0;
        double Deadline=0;
    } Pending;
};

struct FWowMailResult
{
    uint32 Id=0,Action=0,Error=0,EquipError=0,ItemGuid=0,Count=0;
    int32 Index=0;
};

struct FWowRecentMailSender
{
    uint64 Guid=0;
    uint32 Entry=0,Type=0,Stationery=0;
    float TimeLeft=0;
};

// Trade slot summary from SMSG_TRADE_STATUS_EXTENDED
struct FWowTradeItem
{
    uint8 Slot = 0;
    uint32 ItemId = 0;
    uint32 DisplayId = 0;
    uint32 Count = 0;
    bool bWrapped = false;
    uint64 GiftCreatorGuid = 0;
    uint32 PermanentEnchantId = 0;
    uint32 GemEnchantId1 = 0;
    uint32 GemEnchantId2 = 0;
    uint32 GemEnchantId3 = 0;
    uint64 CreatorGuid = 0;
    uint32 Charges = 0;
    uint32 SuffixFactor = 0;
    int32 RandomPropertyId = 0;
    uint32 LockId = 0;
    uint32 MaxDurability = 0;
    uint32 Durability = 0;

    bool HasItem() const { return ItemId != 0; }
};

enum class EWowTradeProposalReply : uint8
{
    None,
    Begin,
    BusyCrossed,
    BusyBlocked,
    Ignored,
    BusyUnavailable,
};

// Trade window state
struct FWowTradeState
{
    uint64 TraderGuid = 0;
    uint32 TradeId=0,StateIndex[2]={1,1},SnapshotRevision[2]={0,0};
    uint64 LocalGuids[7]={};
    int32 PendingKind=0,PendingSlot=-1; // 4 physical split, 5 item template.
    uint64 PendingGuid=0;
    uint64 ReturnCursorGuid=0;
    bool BindWarningShown=false;
    uint64 CursorItemOnOpen=0;
    uint32 CursorCountOnOpen=0;
    bool bLocallyInitiated = false;
    EWowTradeProposalReply ProposalReply = EWowTradeProposalReply::None;
    double IgnoreReplyDeadline = 0;
    struct FSplit
    {
        int32 Index=-1;
        uint64 SourceGuid=0;
        uint32 Entry=0,Count=0,SourceCount=0;
        uint8 Bag=255,Slot=0;
    } Split;
    double PendingDeadline=0;
    uint32 Result=0,LimitedItem=0;
    bool TargetResult=false;
    uint8 ErrorSlot=255;
    uint32 Status = 0;
    bool bTradeOpen = false;
    bool bLocalAccepted = false;
    bool bTargetAccepted = false;
    uint32 PlayerMoney = 0;
    uint32 TargetMoney = 0;
    uint32 PlayerSpell = 0;
    uint32 TargetSpell = 0;
    TArray<FWowTradeItem> PlayerItems;
    TArray<FWowTradeItem> TargetItems;

    bool HasBusyIncomingReply() const
    {
        return ProposalReply == EWowTradeProposalReply::BusyBlocked || ProposalReply == EWowTradeProposalReply::BusyUnavailable;
    }

    void FinishIgnoredProposal()
    {
        *this = FWowTradeState{};
        // A new proposal or outbound request replaces this marker. An old open result cannot.
        ProposalReply = EWowTradeProposalReply::Ignored;
    }

    void ExpireIgnoreReply(double Now)
    {
        if (ProposalReply == EWowTradeProposalReply::Ignored && TraderGuid && Now >= IgnoreReplyDeadline)
            FinishIgnoredProposal();
    }
};

// Quest reward item
struct FWowQuestRewardItem
{
    uint32 ItemId = 0;
    uint32 Count = 0;
    uint32 DisplayId = 0;
};

struct FWowQuestItemRequest
{
    TArray<FWowQuestRewardItem> Items;
    uint32 Money = 0;
    bool bCanComplete = false;
};

// Quest details for dialog
struct FWowDialogEmote
{
    uint32 DelayMs=0, Id=0;
};
struct FWowQuestDetails
{
    uint64 QuestGiverGuid = 0;
    uint32 QuestId = 0;
    bool bAutoAccepted = false;
    FString Title;
    FString Details;
    FString Objectives;
    TOptional<FWowQuestItemRequest> RequestedItems;
    TArray<FWowQuestRewardItem> RewardItems;
    TArray<FWowQuestRewardItem> ChoiceRewards;
    uint32 RewardMoney = 0;
    uint32 RequiredMoney = 0;
    uint32 RewardXP = 0;
    uint64 DividerGuid=0;
    uint32 Flags=0, SuggestedPlayers=0, HonorTenths=0, DisplaySpell=0, TitleId=0, Talents=0, ArenaPoints=0, FactionMask=0;
    int32 CastSpell=0;
    float HonorMultiplier=0.f;
    uint32 RewardFactions[5]{};
    int32 RewardFactionValues[5]{}, RewardFactionOverrides[5]{};
    uint8 Activate=0, Finished=0;
    TArray<FWowDialogEmote> Emotes;

    // AzerothCore uses the recipient as the quest giver and sends the sharer separately.
    bool bShareResponseSent = false;
    uint64 GetSharingPlayer(uint64 Recipient) const
    {
        return QuestId && Recipient && QuestGiverGuid == Recipient ? DividerGuid : 0;
    }
};

struct FWowGossipOption
{
    uint32 Id = 0;
    uint8 Icon = 0;
    bool bCoded = false;
    uint32 Money = 0;
    FString Text, Confirmation;

    bool RequiresConfirmation() const { return Money || !Confirmation.IsEmpty(); }
};

struct FWowGossipQuest
{
    uint32 Id = 0, Icon = 0, Flags = 0;
    int32 Level = 0;
    bool bRepeatable = false;
    FString Title;

    bool IsActive() const { return Icon == 3 || IsComplete(); }
    bool IsComplete() const { return Icon == 4; }
};

struct FWowGossipMenu
{
    uint64 Guid = 0;
    uint64 Revision = 0;
    uint32 MenuId = 0, TextId = 0;
    bool bQuestList = false;
    bool bSelectionSubmitted = false;
    uint32 PendingQuestId = 0;
    double QuestSelectionDeadline = 0.0;
    FString Greeting;
    uint32 Language=0;
    TArray<FWowDialogEmote> Emotes;
    TArray<FWowGossipOption> Options;
    TArray<FWowGossipQuest> Quests;
    double AutoSelectDeadline = 0.0;

    bool CanSelectRow(uint64 ExpectedRevision, double NowSeconds) const
    {
        return Guid && Revision && Revision == ExpectedRevision && !bSelectionSubmitted && NowSeconds >= QuestSelectionDeadline;
    }

    void ClearQuestSelection()
    {
        PendingQuestId = 0;
        QuestSelectionDeadline = 0.0;
    }
};

enum class EWowGossipSelectionResult : uint8
{
    Rejected,
    NotEnoughMoney,
    Sent
};

struct FWowLootState
{
    uint64 Guid = 0;
    uint8 Type = 0;
    uint32 Gold = 0;
    TArray<FWowLootItem> Items;
    uint32 Revision=0,OpenSerial=0;
    bool Open=false,HasMoneySlot=false;
};

struct FWowLootRoll
{
    uint32 Id=0,Map=0,Slot=0,ItemId=0,Count=0,RandomSuffix=0;
    int32 RandomProperty=0;
    uint64 Guid=0,Winner=0,SourceLootGuid=0;
    uint8 VoteMask=0,WinnerRoll=0,WinnerChoice=0;
    int32 Choice=-1,PendingChoice=-1;
    double EndsAt=0;
    bool Finished=false;
    TMap<uint64,uint8> Votes;
    float MillisecondsLeft() const {return Finished?0:float(FMath::Max(0.,(EndsAt-FPlatformTime::Seconds())*1000.));}
};

struct FWowLootRollEvent
{
    uint32 Sequence=0,RollId=0;
    uint64 Player=0;
    uint8 Kind=0,Number=0,Choice=0,Auto=0; // vote, winner, all passed
};

struct FWowLootNotification
{
    uint32 Sequence=0,Item=0,Count=0,RandomSuffix=0;
    int32 RandomProperty=0;
    uint64 Player=0;
    int32 ItemPushBag=0;
    bool bShowInChat=true;
    bool Money=false,Received=false,Created=false,Sole=false;
};

struct FWowItemTemplate
{
    static constexpr uint32 HasLootFlag = 0x00000004u;
    static constexpr uint32 NoUserDestroyFlag = 0x00000020u;

    struct FSpell
    {
        uint32 Id = 0, Trigger = 0;
        int32 Charges = 0, Cooldown = -1;
        uint32 Category = 0;
        int32 CategoryCooldown = -1;
    };
    struct FSocket { uint32 Color = 0, Content = 0; };
    uint32 Id=0, Class=0, Subclass=0, DisplayId=0, Quality=0, InventoryType=0, RequiredLevel=0;
    uint32 Flags=0, SellPrice=0, ItemLevel=0, MaxStack=1, ContainerSlots=0, Armor=0, Delay=0, MaxDurability=0, BagFamily=0;
    uint32 RestrictedArea = 0, RestrictedMap = 0;
    uint32 TotemCategory = 0;
    uint32 DurationSeconds = 0;
    uint32 PageText = 0, PageLanguage = 0, PageMaterial = 0;
    uint32 Flags2=0,BuyPrice=0,AllowableClass=MAX_uint32,AllowableRace=MAX_uint32;
    uint32 RequiredSkill=0,RequiredSkillRank=0,RequiredSpell=0,RequiredReputationFaction=0,RequiredReputationRank=0,Bonding=0;
    float DamageMin=0, DamageMax=0;
    TArray<TPair<uint32,int32>> Stats;
    uint32 UseSpellId=0,RequiredDisenchantSkill=0;
    int32 Resistances[6] = {};
    FSpell Spells[5];
    uint32 StartQuest = 0, ItemSet = 0, SocketBonus = 0, GemProperties = 0;
    FSocket Sockets[3];
    FString Name, Description;
};

// WoW 3.3.5a NPC flags — determine what interactions are available
namespace WowNpcFlags
{
    inline constexpr uint32 NONE            = 0x00000000;
    inline constexpr uint32 GOSSIP          = 0x00000001;
    inline constexpr uint32 QUESTGIVER      = 0x00000002;
    inline constexpr uint32 VENDOR          = 0x00000080; // Generic vendor (sells items)
    inline constexpr uint32 VENDOR_AMMO     = 0x00000100;
    inline constexpr uint32 VENDOR_FOOD     = 0x00000200;
    inline constexpr uint32 VENDOR_POISON   = 0x00000400;
    inline constexpr uint32 VENDOR_REAGENT  = 0x00000800;
    inline constexpr uint32 REPAIR          = 0x00001000;
    inline constexpr uint32 FLIGHTMASTER    = 0x00002000;
    inline constexpr uint32 TRAINER         = 0x00000010;
    inline constexpr uint32 TRAINER_CLASS   = 0x00000020;
    inline constexpr uint32 TRAINER_PROF    = 0x00000040;
    inline constexpr uint32 INNKEEPER       = 0x00010000;
    inline constexpr uint32 BANKER          = 0x00020000;
    inline constexpr uint32 SPIRIT_HEALER   = 0x00004000;
    inline constexpr uint32 SPIRIT_GUIDE    = 0x00008000;
    inline constexpr uint32 PETITIONER      = 0x00040000;
    inline constexpr uint32 AUCTIONEER      = 0x00200000;
    inline constexpr uint32 STABLEMASTER    = 0x00400000;
    inline constexpr uint32 SPELLCLICK      = 0x01000000;
    inline constexpr uint32 PLAYER_VEHICLE  = 0x02000000;
    inline constexpr uint32 MAILBOX         = 0x04000000;

    // Combined mask: any flag that means "talk to me" instead of "attack me"
    inline constexpr uint32 INTERACTABLE = GOSSIP | QUESTGIVER | VENDOR | REPAIR
        | FLIGHTMASTER | TRAINER | TRAINER_CLASS | TRAINER_PROF
        | INNKEEPER | BANKER | PETITIONER | AUCTIONEER | STABLEMASTER | SPIRIT_GUIDE | SPELLCLICK | PLAYER_VEHICLE;
}

namespace WowGameObjectType
{
    inline constexpr uint8 DOOR = 0;
    inline constexpr uint8 BUTTON = 1;
    inline constexpr uint8 QUESTGIVER = 2;
    inline constexpr uint8 CHEST = 3;
    inline constexpr uint8 GENERIC = 5;
    inline constexpr uint8 TEXT_OBJECT = 9;
    inline constexpr uint8 GOOBER = 10;
    inline constexpr uint8 TRANSPORT = 11;
    inline constexpr uint8 MO_TRANSPORT = 15;
    inline constexpr uint8 FISHING_NODE = 17;
    inline constexpr uint8 MAILBOX = 19;
    inline constexpr uint8 BARBER_CHAIR = 32;
    inline constexpr uint8 GUILD_BANK = 34;
}

namespace WowMailMessageType
{
    inline constexpr uint8 NORMAL     = 0;
    inline constexpr uint8 AUCTION    = 2;
    inline constexpr uint8 CREATURE   = 3;
    inline constexpr uint8 GAMEOBJECT = 4;
    inline constexpr uint8 CALENDAR   = 5;
}

namespace WowMailCheckMask
{
    inline constexpr uint32 READ        = 0x01;
    inline constexpr uint32 RETURNED    = 0x02;
    inline constexpr uint32 COPIED      = 0x04;
    inline constexpr uint32 COD_PAYMENT = 0x08;
    inline constexpr uint32 HAS_BODY    = 0x10;
}

namespace WowTradeStatus
{
    inline constexpr uint32 BUSY           = 0;
    inline constexpr uint32 BEGIN_TRADE    = 1;
    inline constexpr uint32 OPEN_WINDOW    = 2;
    inline constexpr uint32 TRADE_CANCELED = 3;
    inline constexpr uint32 TRADE_ACCEPT   = 4;
    inline constexpr uint32 BUSY_2         = 5;
    inline constexpr uint32 NO_TARGET      = 6;
    inline constexpr uint32 BACK_TO_TRADE  = 7;
    inline constexpr uint32 TRADE_COMPLETE = 8;
    inline constexpr uint32 UNACCEPTED     = 9;
    inline constexpr uint32 TARGET_TO_FAR  = 10;
    inline constexpr uint32 WRONG_FACTION  = 11;
    inline constexpr uint32 CLOSE_WINDOW   = 12;
    inline constexpr uint32 IGNORE_YOU     = 14;
    inline constexpr uint32 YOU_STUNNED    = 15;
    inline constexpr uint32 TARGET_STUNNED = 16;
    inline constexpr uint32 YOU_DEAD       = 17;
    inline constexpr uint32 TARGET_DEAD    = 18;
    inline constexpr uint32 YOU_LOGOUT     = 19;
    inline constexpr uint32 TARGET_LOGOUT  = 20;
    inline constexpr uint32 TRIAL_ACCOUNT  = 21;
    inline constexpr uint32 ONLY_CONJURED  = 22;
    inline constexpr uint32 NOT_ELIGIBLE   = 23;
}

namespace WowDuelResultReason
{
    inline constexpr uint8 WON  = 0;
    inline constexpr uint8 FLED = 1;
}

namespace WowPetActionType
{
    inline constexpr uint8 PASSIVE  = 0x01;
    inline constexpr uint8 DISABLED = 0x81;
    inline constexpr uint8 ENABLED  = 0xC1;
    inline constexpr uint8 COMMAND  = 0x07;
    inline constexpr uint8 REACTION = 0x06;
}

namespace WowPetCommand
{
    inline constexpr uint32 STAY    = 0;
    inline constexpr uint32 FOLLOW  = 1;
    inline constexpr uint32 ATTACK  = 2;
    inline constexpr uint32 ABANDON = 3;
}

namespace WowPetReactState
{
    inline constexpr uint32 PASSIVE    = 0;
    inline constexpr uint32 DEFENSIVE  = 1;
    inline constexpr uint32 AGGRESSIVE = 2;
}

inline constexpr int32 WOW_PET_ACTION_SLOT_COUNT = 10;

enum class EWowDuelPhase : uint8
{
    None,
    Requested,
    Countdown,
    InProgress,
    Completed
};

enum class EWowDuelInviteReply : uint8
{
    None,
    Accepted,
    Cancelled
};

struct FWowDuelState
{
    EWowDuelPhase Phase = EWowDuelPhase::None;
    EWowDuelInviteReply LocalReply = EWowDuelInviteReply::None;
    uint64 ArbiterGuid = 0;
    uint64 InitiatorGuid = 0;
    bool bInBounds = true;
    bool bInterrupted = false;
    bool bHasWinner = false;
    uint8 ResultReason = WowDuelResultReason::WON;
    FString WinnerName;
    FString LoserName;
    double CountdownEndTimeSeconds = 0.0;
    double StatusEndTimeSeconds = 0.0;

    void Clear()
    {
        Phase = EWowDuelPhase::None;
        LocalReply = EWowDuelInviteReply::None;
        ArbiterGuid = 0;
        InitiatorGuid = 0;
        bInBounds = true;
        bInterrupted = false;
        bHasWinner = false;
        ResultReason = WowDuelResultReason::WON;
        WinnerName.Reset();
        LoserName.Reset();
        CountdownEndTimeSeconds = 0.0;
        StatusEndTimeSeconds = 0.0;
    }

    void BeginRequest(uint64 InArbiterGuid, uint64 InInitiatorGuid)
    {
        Clear();
        Phase = EWowDuelPhase::Requested;
        ArbiterGuid = InArbiterGuid;
        InitiatorGuid = InInitiatorGuid;
    }

    void BeginCountdown(double DurationSeconds)
    {
        Phase = EWowDuelPhase::Countdown;
        bInterrupted = false;
        bHasWinner = false;
        bInBounds = true;
        WinnerName.Reset();
        LoserName.Reset();
        CountdownEndTimeSeconds = FPlatformTime::Seconds() + FMath::Max(0.0, DurationSeconds);
        StatusEndTimeSeconds = 0.0;
    }

    void MarkActive()
    {
        Phase = EWowDuelPhase::InProgress;
        CountdownEndTimeSeconds = 0.0;
    }

    void SetInBounds(bool bIsInBounds)
    {
        if (!IsActive() || IsRequestPending())
        {
            return;
        }

        bInBounds = bIsInBounds;
        if (GetCountdownRemainingSeconds() <= KINDA_SMALL_NUMBER)
        {
            MarkActive();
        }
    }

    void MarkCompleted()
    {
        Phase = EWowDuelPhase::Completed;
        CountdownEndTimeSeconds = 0.0;
        StatusEndTimeSeconds = FPlatformTime::Seconds() + 6.0;
    }

    void MarkInterrupted()
    {
        MarkCompleted();
        bInterrupted = true;
        bHasWinner = false;
        WinnerName.Reset();
        LoserName.Reset();
    }

    void SetWinner(uint8 InResultReason, const FString& InWinnerName, const FString& InLoserName)
    {
        MarkCompleted();
        bInterrupted = false;
        bHasWinner = true;
        ResultReason = InResultReason;
        WinnerName = InWinnerName;
        LoserName = InLoserName;
    }

    float GetCountdownRemainingSeconds() const
    {
        if (Phase != EWowDuelPhase::Countdown)
        {
            return 0.0f;
        }

        return static_cast<float>(FMath::Max(0.0, CountdownEndTimeSeconds - FPlatformTime::Seconds()));
    }

    bool IsActive() const
    {
        return ArbiterGuid && Phase != EWowDuelPhase::None && Phase != EWowDuelPhase::Completed;
    }

    bool CanAnswerInvite() const
    {
        return ArbiterGuid && IsRequestPending() && LocalReply == EWowDuelInviteReply::None;
    }

    bool IsRequestPending() const
    {
        return Phase == EWowDuelPhase::Requested;
    }

    bool IsCountdownActive() const
    {
        return Phase == EWowDuelPhase::Countdown && GetCountdownRemainingSeconds() > KINDA_SMALL_NUMBER;
    }

    bool IsInProgress() const
    {
        return Phase == EWowDuelPhase::InProgress
            || (Phase == EWowDuelPhase::Countdown && GetCountdownRemainingSeconds() <= KINDA_SMALL_NUMBER);
    }

    bool IsComplete() const
    {
        return Phase == EWowDuelPhase::Completed;
    }

    bool ShouldShowCompletionText() const
    {
        return IsComplete() && FPlatformTime::Seconds() < StatusEndTimeSeconds;
    }
};

struct FWowPetActionSlot
{
    uint32 PackedData = 0;
    uint32 ActionId = 0;
    uint8 ActionType = WowPetActionType::PASSIVE;

    void SetPackedData(uint32 InPackedData)
    {
        PackedData = InPackedData;
        ActionId = PackedData & 0x00FFFFFF;
        ActionType = static_cast<uint8>((PackedData >> 24) & 0xFF);
    }

    bool IsSpell() const
    {
        return ActionType == WowPetActionType::PASSIVE
            || ActionType == WowPetActionType::DISABLED
            || ActionType == WowPetActionType::ENABLED;
    }

    bool IsCommand() const
    {
        return ActionType == WowPetActionType::COMMAND;
    }

    bool IsReaction() const
    {
        return ActionType == WowPetActionType::REACTION;
    }

    bool IsAutocastCapable() const
    {
        return ActionType == WowPetActionType::DISABLED || ActionType == WowPetActionType::ENABLED;
    }

    bool IsAutocastEnabled() const
    {
        return ActionType == WowPetActionType::ENABLED;
    }

    bool IsEmpty() const
    {
        return IsSpell() && ActionId == 0;
    }

    bool IsUsable() const
    {
        return IsCommand() || IsReaction() || (IsSpell() && ActionId != 0);
    }

    FString GetDisplayName() const
    {
        if (IsCommand())
        {
            switch (ActionId)
            {
            case WowPetCommand::ATTACK: return TEXT("Attack");
            case WowPetCommand::FOLLOW: return TEXT("Follow");
            case WowPetCommand::STAY: return TEXT("Stay");
            case WowPetCommand::ABANDON: return TEXT("Dismiss");
            default: return TEXT("Command");
            }
        }

        if (IsReaction())
        {
            switch (ActionId)
            {
            case WowPetReactState::AGGRESSIVE: return TEXT("Aggressive");
            case WowPetReactState::DEFENSIVE: return TEXT("Defensive");
            case WowPetReactState::PASSIVE: return TEXT("Passive");
            default: return TEXT("Reaction");
            }
        }

        return ActionId != 0
            ? FString::Printf(TEXT("Spell %u"), ActionId)
            : TEXT("");
    }
};

struct FWowPetSpellCooldown
{
    double Start = 0.0;
    double Duration = 0.0;

    double Remaining(double Now) const
    {
        return FMath::Max(0.0, Start + Duration - Now);
    }
};

struct FWowPetActionBarState
{
    uint64 PetGuid = 0;
    uint64 ComboTarget = 0;
    uint8 ComboPoints = 0;
    uint16 Family = 0;
    uint32 DurationMs = 0;
    uint8 ReactState = 0;
    uint8 CommandState = 0;
    uint16 Flags = 0;
    TArray<FWowPetActionSlot> ActionSlots;
    TArray<uint32> KnownSpells;
    TMap<uint32, FWowPetActionSlot> KnownSpellActions;
    TMap<uint32, FWowPetSpellCooldown> SpellCooldowns;
    TSet<uint32> HeldSpellCooldowns;

    FWowPetActionBarState()
    {
        Clear();
    }

    void Clear()
    {
        PetGuid = 0;
        ComboTarget = 0;
        ComboPoints = 0;
        Family = 0;
        DurationMs = 0;
        ReactState = 0;
        CommandState = 0;
        Flags = 0;
        ActionSlots.Init(FWowPetActionSlot{}, WOW_PET_ACTION_SLOT_COUNT);
        KnownSpells.Empty();
        KnownSpellActions.Empty();
        SpellCooldowns.Empty();
        HeldSpellCooldowns.Empty();
    }

    bool HasPet() const
    {
        return PetGuid != 0;
    }

    bool HasActionBar() const
    {
        return HasPet() && ActionSlots.Num() == WOW_PET_ACTION_SLOT_COUNT;
    }

    const FWowPetActionSlot* GetSlot(int32 SlotIndex) const
    {
        return ActionSlots.IsValidIndex(SlotIndex) ? &ActionSlots[SlotIndex] : nullptr;
    }

    FWowPetActionSlot* GetMutableSlot(int32 SlotIndex)
    {
        return ActionSlots.IsValidIndex(SlotIndex) ? &ActionSlots[SlotIndex] : nullptr;
    }

    float GetCooldownRemaining(int32 SlotIndex) const
    {
        const FWowPetActionSlot* Slot = GetSlot(SlotIndex);
        if (!Slot || !Slot->IsSpell() || Slot->ActionId == 0)
        {
            return 0.0f;
        }

        if (const auto* Cooldown = SpellCooldowns.Find(Slot->ActionId))
        {
            return static_cast<float>(Cooldown->Remaining(FPlatformTime::Seconds()));
        }

        return 0.0f;
    }
};

// WoW 3.3.5a unit stand states (UNIT_FIELD_BYTES_1 byte 0)
namespace WowStandState
{
    inline constexpr uint8 STAND     = 0;
    inline constexpr uint8 SIT       = 1;
    inline constexpr uint8 SIT_CHAIR = 2;
    inline constexpr uint8 SLEEP     = 3;
    inline constexpr uint8 SIT_LOW   = 4;
    inline constexpr uint8 SIT_MED   = 5;
    inline constexpr uint8 SIT_HIGH  = 6;
    inline constexpr uint8 DEAD      = 7;
    inline constexpr uint8 KNEEL     = 8;
    inline constexpr uint8 SUBMERGED = 9;
}

// WoW 3.3.5a unit dynamic flags
namespace WowDynFlags
{
    inline constexpr uint32 NONE         = 0x0000;
    inline constexpr uint32 LOOTABLE     = 0x0001;
    inline constexpr uint32 TRACK_UNIT   = 0x0002;
    inline constexpr uint32 TAPPED       = 0x0004;
    inline constexpr uint32 TAPPED_BY_PLAYER = 0x0008;
    inline constexpr uint32 DEAD         = 0x0020;
}

enum class EWowEntityKind : uint8
{
    Object,
    Item,
    Container,
    Unit,
    Player,
    GameObject,
    DynamicObject,
    Corpse
};

enum class EWowTargetSearch : uint8
{
    Any,
    Enemy,
    EnemyPlayer,
    Friend,
    FriendPlayer,
    Party,
    Raid,
};

namespace WowGroupType
{
    inline constexpr uint8 NORMAL         = 0x00;
    inline constexpr uint8 BG             = 0x01;
    inline constexpr uint8 RAID           = 0x02;
    inline constexpr uint8 LFG_RESTRICTED = 0x04;
    inline constexpr uint8 LFG            = 0x08;
}

namespace WowGroupMemberFlags
{
    inline constexpr uint8 ASSISTANT  = 0x01;
    inline constexpr uint8 MAINTANK   = 0x02;
    inline constexpr uint8 MAINASSIST = 0x04;
}

namespace WowGroupMemberStatus
{
    inline constexpr uint8 ONLINE  = 0x01;
    inline constexpr uint8 PVP     = 0x02;
    inline constexpr uint8 DEAD    = 0x04;
    inline constexpr uint8 GHOST   = 0x08;
    inline constexpr uint8 AFK     = 0x40;
    inline constexpr uint8 DND     = 0x80;
}

namespace WowReadyCheckResponse
{
    inline constexpr uint8 NOT_READY = 0;
    inline constexpr uint8 READY     = 1;
}

// Base entity — represents any WoW object tracked by the client
struct WOWNETWORK_API FWowEntity
{
    uint64 Guid = 0;
    uint8 ObjectTypeId = 0; // Server object type id from CREATE_OBJECT
    uint32 TypeMask = 0;  // WowTypeMask bitmask
    uint32 Entry = 0;
    float Scale = 1.0f;
    uint32 VehicleId=0;

    FWowMovementInfo Movement;

    // Game object movement trailers are separate from the passenger MovementInfo clocks.
    TOptional<uint32> GameObjectTransportProgress;
    double GameObjectTransportReceivedAt = 0;
    double GameObjectTransportDynamicReceivedAt = 0;

    // Aura slots (max 64 aura slots in 3.3.5a)
    TArray<FAuraInfo> Auras;

    // Raw update field values (indexed by field offset)
    TMap<uint16, uint32> Fields;

    FWowEntity()
    {
        // Initialize 64 aura slots
        Auras.SetNum(64);
    }

    FWowEntity(const FWowEntity&) = default;
    FWowEntity(FWowEntity&&) = default;
    FWowEntity& operator=(const FWowEntity&) = default;
    FWowEntity& operator=(FWowEntity&&) = default;
    virtual ~FWowEntity() = default;

    virtual EWowEntityKind GetEntityKind() const { return EWowEntityKind::Object; }
    virtual const TCHAR* GetEntityKindName() const { return TEXT("Object"); }

    // Convenience accessors
    bool IsPlayer() const { return GetEntityKind() == EWowEntityKind::Player || (TypeMask & WowTypeMask::PLAYER) != 0; }
    bool IsUnit() const
    {
        const EWowEntityKind Kind = GetEntityKind();
        return Kind == EWowEntityKind::Unit || Kind == EWowEntityKind::Player
            || (TypeMask & (WowTypeMask::UNIT | WowTypeMask::PLAYER)) != 0;
    }
    bool IsGameObject() const { return GetEntityKind() == EWowEntityKind::GameObject || (TypeMask & WowTypeMask::GAMEOBJECT) != 0; }
    bool IsItem() const
    {
        const EWowEntityKind Kind = GetEntityKind();
        return Kind == EWowEntityKind::Item || Kind == EWowEntityKind::Container
            || (TypeMask & (WowTypeMask::ITEM | WowTypeMask::CONTAINER)) != 0;
    }
    bool IsContainer() const { return GetEntityKind() == EWowEntityKind::Container || (TypeMask & WowTypeMask::CONTAINER) != 0; }
    bool IsDynamicObject() const { return GetEntityKind() == EWowEntityKind::DynamicObject || (TypeMask & WowTypeMask::DYNAMICOBJECT) != 0; }
    bool IsCorpse() const { return GetEntityKind() == EWowEntityKind::Corpse || (TypeMask & WowTypeMask::CORPSE) != 0; }

    uint32 GetField(uint16 Index) const
    {
        const uint32* Val = Fields.Find(Index);
        return Val ? *Val : 0;
    }

    uint64 GetField64(uint16 Index) const
    {
        return static_cast<uint64>(GetField(Index)) | (static_cast<uint64>(GetField(Index + 1)) << 32);
    }

    float GetFieldFloat(uint16 Index) const
    {
        uint32 Raw = GetField(Index);
        float Value = 0.0f;
        FMemory::Memcpy(&Value, &Raw, sizeof(float));
        return Value;
    }

    uint8 GetFieldByte(uint16 Index, uint8 ByteOffset) const
    {
        return static_cast<uint8>((GetField(Index) >> (ByteOffset * 8)) & 0xFF);
    }

    void SetField(uint16 Index, uint32 Value)
    {
        Fields.Add(Index, Value);
    }

    // Common field shortcuts
    int32 GetHealth() const { return static_cast<int32>(GetField(UnitField::HEALTH)); }
    int32 GetMaxHealth() const { return static_cast<int32>(GetField(UnitField::MAXHEALTH)); }
    int32 GetLevel() const { return static_cast<int32>(GetField(UnitField::LEVEL)); }
    uint32 GetDisplayId() const { return GetField(UnitField::DISPLAYID); }
    uint32 GetNativeDisplayId() const { return GetField(UnitField::NATIVEDISPLAYID); }
};

struct WOWNETWORK_API FWowItemEntity : public FWowEntity
{
    FWowItemEntity() = default;
    explicit FWowItemEntity(const FWowEntity& Other) : FWowEntity(Other) {}

    EWowEntityKind GetEntityKind() const override { return EWowEntityKind::Item; }
    const TCHAR* GetEntityKindName() const override { return TEXT("Item"); }

    uint64 GetOwnerGuid() const { return GetField64(ItemField::OWNER); }
    uint64 GetContainedGuid() const { return GetField64(ItemField::CONTAINED); }
    uint64 GetCreatorGuid() const { return GetField64(ItemField::CREATOR); }
    int32 GetStackCount() const { return static_cast<int32>(GetField(ItemField::STACK_COUNT)); }
    int32 GetDuration() const { return static_cast<int32>(GetField(ItemField::DURATION)); }
    uint32 GetItemFlags() const { return GetField(ItemField::FLAGS); }
    bool IsWrapped() const { return (GetItemFlags() & 0x00000008u) != 0; }
    bool HasLetterText() const { return (GetItemFlags() & 0x200u) != 0; }
    int32 GetDurability() const { return static_cast<int32>(GetField(ItemField::DURABILITY)); }
    int32 GetMaxDurability() const { return static_cast<int32>(GetField(ItemField::MAX_DURABILITY)); }

    uint32 GetSpellCharges(int32 Slot) const
    {
        return (Slot >= 0 && Slot < 5) ? GetField(ItemField::SPELL_CHARGES + Slot) : 0;
    }

    uint32 GetEnchantmentId(int32 Slot) const
    {
        return (Slot >= 0 && Slot < 12) ? GetField(ItemField::ENCHANTMENT_1_1 + Slot * 3) : 0;
    }

    uint32 GetEnchantmentDuration(int32 Slot) const
    {
        return (Slot >= 0 && Slot < 12) ? GetField(ItemField::ENCHANTMENT_1_1 + Slot * 3 + 1) : 0;
    }

    uint32 GetEnchantmentCharges(int32 Slot) const
    {
        return (Slot >= 0 && Slot < 12) ? GetField(ItemField::ENCHANTMENT_1_1 + Slot * 3 + 2) : 0;
    }
};

struct WOWNETWORK_API FWowContainerEntity : public FWowItemEntity
{
    FWowContainerEntity() = default;
    explicit FWowContainerEntity(const FWowEntity& Other) : FWowItemEntity(Other) {}

    EWowEntityKind GetEntityKind() const override { return EWowEntityKind::Container; }
    const TCHAR* GetEntityKindName() const override { return TEXT("Container"); }

    int32 GetNumSlots() const { return static_cast<int32>(GetField(ContainerField::NUM_SLOTS)); }

    uint64 GetItemGuidAtSlot(int32 SlotIndex) const
    {
        return (SlotIndex >= 0 && SlotIndex < 36) ? GetField64(ContainerField::SLOT_1 + SlotIndex * 2) : 0;
    }
};

struct WOWNETWORK_API FWowUnitEntity : public FWowEntity
{
    uint64 MasterLooterGuid = 0;
    uint64 LooterGuid = 0;
    FWowUnitEntity() = default;
    explicit FWowUnitEntity(const FWowEntity& Other) : FWowEntity(Other) {}

    EWowEntityKind GetEntityKind() const override { return EWowEntityKind::Unit; }
    const TCHAR* GetEntityKindName() const override { return TEXT("Unit"); }

    int32 GetPower(uint8 PowerType) const
    {
        return (PowerType < 7) ? static_cast<int32>(GetField(UnitField::POWER1 + PowerType)) : 0;
    }

    int32 GetMaxPower(uint8 PowerType) const
    {
        return (PowerType < 7) ? static_cast<int32>(GetField(UnitField::MAXPOWER1 + PowerType)) : 0;
    }

    uint32 GetFactionTemplate() const { return GetField(UnitField::FACTIONTEMPLATE); }
    uint32 GetUnitFlags() const { return GetField(UnitField::FLAGS); }
    bool IsOnTaxi() const { return (GetUnitFlags() & 0x00100000u) != 0; }
    uint32 GetUnitFlags2() const { return GetField(UnitField::FLAGS_2); }
    uint32 GetNpcFlags() const { return GetField(UnitField::NPC_FLAGS); }
    uint32 GetMountDisplayId() const { return GetField(UnitField::MOUNTDISPLAYID); }

    /** Check if this NPC has any interactable flags (gossip, questgiver, vendor, etc.) */
    bool IsInteractable() const { return (GetNpcFlags() & WowNpcFlags::INTERACTABLE) != 0; }
    bool IsQuestGiver() const { return (GetNpcFlags() & WowNpcFlags::QUESTGIVER) != 0; }
    bool IsVendor() const { return (GetNpcFlags() & WowNpcFlags::VENDOR) != 0; }
    bool IsFlightMaster() const { return (GetNpcFlags() & WowNpcFlags::FLIGHTMASTER) != 0; }

    // Stand state (from BYTES_1, byte 0) — controls idle pose: stand, sit, sleep, kneel, dead
    uint8 GetStandState() const { return GetFieldByte(UnitField::BYTES_1, 0); }
    bool IsDead() const { return GetStandState() == WowStandState::DEAD || GetHealth() <= 0; }
    bool IsSitting() const { return GetStandState() >= WowStandState::SIT && GetStandState() <= WowStandState::SIT_HIGH; }
    bool IsSleeping() const { return GetStandState() == WowStandState::SLEEP; }
    bool IsKneeling() const { return GetStandState() == WowStandState::KNEEL; }

    // Dynamic flags — lootable, tapped, etc.
    uint32 GetDynamicFlags() const { return GetField(UnitField::DYNAMIC_FLAGS); }
    bool IsLootable() const { return (GetDynamicFlags() & WowDynFlags::LOOTABLE) != 0; }
    bool IsTapped() const { return (GetDynamicFlags() & WowDynFlags::TAPPED) != 0; }

    // NPC emote state (looping emote animation)
    uint32 GetEmoteState() const { return GetField(UnitField::NPC_EMOTESTATE); }

    // Stats (Strength, Agility, Stamina, Intellect, Spirit)
    int32 GetStrength() const { return static_cast<int32>(GetField(UnitField::STAT0)); }
    int32 GetAgility() const { return static_cast<int32>(GetField(UnitField::STAT1)); }
    int32 GetStamina() const { return static_cast<int32>(GetField(UnitField::STAT2)); }
    int32 GetIntellect() const { return static_cast<int32>(GetField(UnitField::STAT3)); }
    int32 GetSpirit() const { return static_cast<int32>(GetField(UnitField::STAT4)); }

    // Resistances (Physical=armor at index 0, then Holy, Fire, Nature, Frost, Shadow, Arcane)
    int32 GetArmor() const { return static_cast<int32>(GetField(UnitField::RESISTANCES)); }
    int32 GetResistance(int32 School) const
    {
        return (School >= 0 && School < 7) ? static_cast<int32>(GetField(UnitField::RESISTANCES + School)) : 0;
    }

    // Attack Power
    int32 GetAttackPower() const { return static_cast<int32>(GetField(UnitField::ATTACK_POWER)); }
    int32 GetRangedAttackPower() const { return static_cast<int32>(GetField(UnitField::RANGED_ATTACK_POWER)); }

    // Sheath state (from BYTES_2, byte 0) — weapon visibility
    uint8 GetSheathState() const { return GetFieldByte(UnitField::BYTES_2, 0); }
    uint8 GetRaceId() const { return GetFieldByte(UnitField::BYTES_0, 0); }
    uint8 GetClassId() const { return GetFieldByte(UnitField::BYTES_0, 1); }
    uint8 GetGenderId() const { return GetFieldByte(UnitField::BYTES_0, 2); }
    uint8 GetPowerTypeId() const { return GetFieldByte(UnitField::BYTES_0, 3); }
};

struct WOWNETWORK_API FWowPlayerEntity : public FWowUnitEntity
{
    FWowPlayerEntity() = default;
    explicit FWowPlayerEntity(const FWowEntity& Other) : FWowUnitEntity(Other) {}

    EWowEntityKind GetEntityKind() const override { return EWowEntityKind::Player; }
    const TCHAR* GetEntityKindName() const override { return TEXT("Player"); }

    uint32 GetPlayerFlags() const { return GetField(PlayerField::FLAGS); }
    uint32 GetPlayerBytes() const { return GetField(PlayerField::BYTES); }
    uint32 GetPlayerBytes2() const { return GetField(PlayerField::BYTES_2); }
    uint8 GetInebriation() const
    {
        const int32 Drink = GetFieldByte(PlayerField::BYTES_3, 1);
        const int32 Aura = static_cast<int32>(GetField(PlayerField::FAKE_INEBRIATION));
        return static_cast<uint8>(FMath::Min(100, FMath::Max(Drink, Aura)));
    }
    uint32 GetXp() const { return GetField(PlayerField::XP); }
    uint32 GetNextLevelXp() const { return GetField(PlayerField::NEXT_LEVEL_XP); }
    uint32 GetCoinage() const { return GetField(PlayerField::COINAGE); }
    uint8 GetBankBagSlotCount() const { return GetFieldByte(PlayerField::BYTES_2, 2); }

    // Equipment and inventory accessors
    uint64 GetEquipmentItemGuid(uint8 SlotIndex) const
    {
        return (SlotIndex < 19) ? GetField64(PlayerField::INV_SLOT_HEAD + SlotIndex * 2) : 0;
    }

    uint64 GetBackpackItemGuid(uint8 SlotIndex) const
    {
        return (SlotIndex < 16) ? GetField64(PlayerField::PACK_SLOT_START + SlotIndex * 2) : 0;
    }

    uint64 GetBagGuid(uint8 BagIndex) const
    {
        if (BagIndex >= 1 && BagIndex <= 4)
            return GetField64(PlayerField::INV_SLOT_BAG_1 + (BagIndex - 1) * 2);
        return 0;
    }

    uint64 GetKeyringItemGuid(uint8 SlotIndex) const
    {
        return SlotIndex < PlayerField::KEYRING_SLOT_COUNT ? GetField64(PlayerField::KEYRING_SLOT_START + SlotIndex * 2) : 0;
    }

    uint64 GetBankItemGuid(uint8 SlotIndex) const
    {
        return (SlotIndex < 28) ? GetField64(PlayerField::BANK_SLOT_START + SlotIndex * 2) : 0;
    }

    uint64 GetBankBagGuid(uint8 BagIndex) const
    {
        if (BagIndex < 7)
            return GetField64(PlayerField::BANKBAG_SLOT_1 + BagIndex * 2);
        return 0;
    }

    // Combat ratings (for players only)
    int32 GetCombatRating(int32 RatingType) const
    {
        return (RatingType >= 0 && RatingType < 25) ? static_cast<int32>(GetField(PlayerField::COMBAT_RATING_1 + RatingType)) : 0;
    }
};

struct WOWNETWORK_API FWowGameObjectEntity : public FWowEntity
{
    uint32 DespawnAnimationRevision = 0;
    uint32 FishingAnimationRevision = 0;
    uint8 FishingAnimation = 0;
    // UPDATEFLAG_ROTATION, in WoW world axes. PARENT_ROTATION is a separate field.
    TOptional<FQuat> WorldRotation;

    FWowGameObjectEntity() = default;
    explicit FWowGameObjectEntity(const FWowEntity& Other) : FWowEntity(Other) {}

    EWowEntityKind GetEntityKind() const override { return EWowEntityKind::GameObject; }
    const TCHAR* GetEntityKindName() const override { return TEXT("GameObject"); }

    uint64 GetCreatorGuid() const { return GetField64(GameObjectField::CREATED_BY); }
    uint32 GetGameObjectDisplayId() const { return GetField(GameObjectField::DISPLAY_ID); }
    uint32 GetGameObjectFlags() const { return GetField(GameObjectField::FLAGS); }
    uint32 GetFaction() const { return GetField(GameObjectField::FACTION); }
    int32 GetGameObjectLevel() const { return static_cast<int32>(GetField(GameObjectField::LEVEL)); }
    uint8 GetGameObjectType() const { return GetFieldByte(GameObjectField::BYTES_1, 1); }
    uint8 GetGameObjectState() const { return GetFieldByte(GameObjectField::BYTES_1, 0); }
    bool IsTransportSurface() const
    {
        return GetGameObjectType() == WowGameObjectType::TRANSPORT || GetGameObjectType() == WowGameObjectType::MO_TRANSPORT;
    }
    float GetParentRotationComponent(int32 ComponentIndex) const
    {
        return (ComponentIndex >= 0 && ComponentIndex < 4) ? GetFieldFloat(GameObjectField::PARENT_ROTATION + ComponentIndex) : 0.0f;
    }
};

struct WOWNETWORK_API FWowDynamicObjectEntity : public FWowEntity
{
    FWowDynamicObjectEntity() = default;
    explicit FWowDynamicObjectEntity(const FWowEntity& Other) : FWowEntity(Other) {}

    EWowEntityKind GetEntityKind() const override { return EWowEntityKind::DynamicObject; }
    const TCHAR* GetEntityKindName() const override { return TEXT("DynamicObject"); }

    uint64 GetCasterGuid() const { return GetField64(DynamicObjectField::CASTER); }
    uint32 GetSpellId() const { return GetField(DynamicObjectField::SPELL_ID); }
    float GetRadius() const { return GetFieldFloat(DynamicObjectField::RADIUS); }
    uint32 GetCastTime() const { return GetField(DynamicObjectField::CAST_TIME); }
};

struct WOWNETWORK_API FWowCorpseEntity : public FWowEntity
{
    FWowCorpseEntity() = default;
    explicit FWowCorpseEntity(const FWowEntity& Other) : FWowEntity(Other) {}

    EWowEntityKind GetEntityKind() const override { return EWowEntityKind::Corpse; }
    const TCHAR* GetEntityKindName() const override { return TEXT("Corpse"); }

    uint64 GetOwnerGuid() const { return GetField64(CorpseField::OWNER); }
};

// Quest objective tracking
struct FWowQuestObjective
{
    uint32 CreatureOrGOId = 0;
    uint32 Count = 0;
    uint32 Required = 0;
};

// Quest log entry
struct FWowQuestLogEntry
{
    uint32 QuestId = 0;
    uint32 State = 0; // 0=not complete, 1=complete, 2=failed
    TArray<FWowQuestObjective> Objectives;
    bool bTimerExpired = false;
    uint64 ObjectiveCounts = 0; // Four uint16 objective counts from the player's quest slot.
};

struct FWowQuestTemplate
{
    static constexpr uint32 ShareableFlag = 0x8;
    static constexpr uint32 DisplayItemInTrackerFlag = 0x20000;
    uint32 Id=0,MinLevel=0,Type=0,Group=0,Flags=0,SourceItemId=0;
    int32 Level=0,Zone=0,Money=0;
    uint32 XPDifficulty=0,MaxLevelMoney=0,RewardSpell=0,RewardSpellCast=0,Honor=0,TitleId=0,Talents=0,ArenaPoints=0;
    float HonorMultiplier=0;
    TArray<FWowQuestRewardItem> Rewards,Choices;
    uint32 RewardFactionId[5]={};
    int32 RewardFactionValue[5]={},RewardFactionOverride[5]={};
    FString Title,Objectives,Details,AreaDescription,CompletedText;
    uint32 CreatureId[4]={},CreatureCount[4]={},ItemId[6]={},ItemCount[6]={};
    uint32 ObjectiveSourceItemId[4] = {}, ObjectiveSourceItemCount[4] = {};
    FString ObjectiveText[4];
    uint32 ObjectiveFactionId[2] = {};
    uint32 RequiredPlayerKills = 0;
};

// Talent information
struct FWowTalentInfo
{
    uint32 TalentId = 0;
    uint8 Rank = 0; // Wire rank, zero-based (0-4).
};
struct FWowTalentGroup
{
    TArray<FWowTalentInfo> Talents;
    uint16 Glyphs[6]={};
};
struct FWowGlyphChange
{
    uint8 Slot=0;
    uint16 Before=0,After=0;
};

struct FWowChannelMember { uint64 Guid=0; uint8 Flags=0; };
struct FWowChannelChatRoster
{
    TArray<FWowChannelMember> Members;
    double NameDeadline = 0;
    bool bQueriedNames = false;
};
struct FWowChannel
{
    FString Name;
    int32 Number=0;
    uint32 Id=0,Count=0;
    uint8 Flags=0;
    TArray<FWowChannelMember> Members;
    bool RosterKnown=false,RosterPending=false,Leaving=false;
    double RequestAt=0;
    bool bRosterForChat = false;
    bool bChatRosterQueued = false;
    TOptional<FWowChannelChatRoster> ChatRoster;
};
struct FWowChannelJoin { int32 Number=0,Window=1; uint32 Id=0; double Deadline=0; };
struct FWowChannelNotice
{
    static constexpr uint8 Invite = 0x18;
    FString Channel,Player;
    uint64 Actor=0,Target=0;
    uint32 Id=0;
    int32 Number=0,Window=1;
    uint8 Type=0,Flags=0,OldFlags=0;
    double ReceivedAt=0;
};

// Friend information for the social system
struct FWowFriendInfo
{
    uint64 Guid = 0;
    FString Name;
    uint8 Status = 0;    // Wrath friend status flags: online, AFK, DND and recruit-a-friend.
    bool bConnected = false;
    uint32 AreaId = 0;
    uint32 Level = 0;
    uint32 Class = 0;
    FString Note;
};

// Guild member information
struct FWowGuildMember
{
    uint64 Guid = 0;
    FString Name;
    uint8 Status = 0;
    uint8 Level = 0;
    uint8 Class = 0;
    uint32 ZoneId = 0;
    uint8 RankId = 0;
    uint8 Gender=0;
    float DaysOffline=0;
    FString RankName;
    FString PublicNote;
    FString OfficerNote;
};

struct FWowGuildRankAccess
{
    uint32 Rights=0,GoldPerDay=0,TabRights[6]={},TabSlots[6]={};
};

// Group/Party member information
struct FWowRemoteGroupMember
{
    // UI snapshots stay separate from streamed world objects and never spawn actors.
    FWowPlayerEntity Player;
    FWowUnitEntity Pet;
    FString PetName;
    uint16 Status=0,Zone=0;
    uint32 Map=MAX_uint32,VehicleSeat=0,Revision=0;
    bool HasPosition=false;
};

struct FWowGroupMember
{
    uint64 Guid = 0;
    FString Name;
    uint8 Group = 0;        // Subgroup index (0-7)
    uint8 Flags = 0;        // Member flags
    uint8 Roles = 0;        // Tank/Healer/DPS roles
    uint8 Status = 0;       // Online status
    uint8 Level = 0;        // Member level
    uint8 Class = 0;        // Member class
};

// Raid target icon state for the current group
struct FWowRaidTargetState
{
    TArray<uint64> IconTargets;
    TMap<uint64, uint8> GuidToIcon;

    FWowRaidTargetState()
    {
        Clear();
    }

    void Clear()
    {
        IconTargets.Init(0, 8);
        GuidToIcon.Empty();
    }

    bool HasAnyIcons() const
    {
        for (const uint64 Guid : IconTargets)
        {
            if (Guid != 0)
            {
                return true;
            }
        }

        return false;
    }

    void SetTarget(uint8 IconIndex, uint64 TargetGuid)
    {
        if (!IconTargets.IsValidIndex(IconIndex))
        {
            return;
        }

        const uint64 PreviousTarget = IconTargets[IconIndex];
        if (PreviousTarget != 0)
        {
            GuidToIcon.Remove(PreviousTarget);
        }

        if (TargetGuid != 0)
        {
            for (int32 ExistingIndex = 0; ExistingIndex < IconTargets.Num(); ++ExistingIndex)
            {
                if (ExistingIndex != IconIndex && IconTargets[ExistingIndex] == TargetGuid)
                {
                    IconTargets[ExistingIndex] = 0;
                }
            }
        }

        IconTargets[IconIndex] = TargetGuid;
        if (TargetGuid != 0)
        {
            GuidToIcon.Add(TargetGuid, IconIndex);
        }
    }

    int32 GetIconIndex(uint64 Guid) const
    {
        const uint8* FoundIcon = GuidToIcon.Find(Guid);
        return FoundIcon ? static_cast<int32>(*FoundIcon) : INDEX_NONE;
    }
};

// Active ready-check state for the current group
struct FWowReadyCheckState
{
    bool bActive = false;
    uint64 InitiatorGuid = 0;
    double EndTimeSeconds = 0.0;
    TMap<uint64, uint8> Responses;

    void Begin(uint64 InInitiatorGuid, double DurationSeconds = 30.0)
    {
        bActive = true;
        InitiatorGuid = InInitiatorGuid;
        EndTimeSeconds = FPlatformTime::Seconds() + DurationSeconds;
        Responses.Empty();
    }

    void Clear()
    {
        bActive = false;
        InitiatorGuid = 0;
        EndTimeSeconds = 0.0;
        Responses.Empty();
    }

    void SetResponse(uint64 Guid, uint8 ResponseState)
    {
        Responses.Add(Guid, ResponseState);
    }

    float GetTimeLeftSeconds() const
    {
        if (!bActive)
        {
            return 0.0f;
        }

        return static_cast<float>(FMath::Max(0.0, EndTimeSeconds - FPlatformTime::Seconds()));
    }

    const uint8* FindResponse(uint64 Guid) const
    {
        return Responses.Find(Guid);
    }
};

// Group/Party information
struct FWowGroupInfo
{
    uint8 MemberCount = 0;  // Total count including the local player
    uint8 GroupType = 0;    // 0=party, 1=raid
    uint8 RawGroupType = 0;
    uint64 GroupGuid = 0;
    uint64 LeaderGuid = 0;
    uint8 SelfSubgroup = 0;
    uint8 SelfFlags = 0;
    uint8 SelfRoles = 0;
    uint8 LootMethod=0,LootThreshold=2,DungeonDifficulty=0,RaidDifficulty=0,RaidHeroic=0;
    uint64 MasterLooter=0;
    uint32 LfgDungeon=0;
    uint8 LfgState=0;
    TArray<FWowGroupMember> Members;

    void Clear()
    {
        MemberCount = 0;
        GroupType = 0;
        RawGroupType = 0;
        GroupGuid = 0;
        LeaderGuid = 0;
        SelfSubgroup = 0;
        SelfFlags = 0;
        SelfRoles = 0;
        LootMethod=0; LootThreshold=2; DungeonDifficulty=0; RaidDifficulty=0; RaidHeroic=0; MasterLooter=0; LfgDungeon=0; LfgState=0;
        Members.Empty();
    }

    bool IsEmpty() const
    {
        return MemberCount == 0;
    }

    bool IsRaidGroup() const
    {
        return GroupType == 1;
    }

    bool IsPartyGroup() const
    {
        return !IsEmpty() && GroupType == 0;
    }

    const FWowGroupMember* PartyMember(int32 Index) const
    {
        if(Index<0 || Index>=4) return nullptr;
        for(const auto& Member:Members) if(Member.Group==SelfSubgroup && Index--==0) return &Member;
        return nullptr;
    }
    int32 PartyCount() const {int32 Count=0; for(const auto& Member:Members) if(Member.Group==SelfSubgroup && Count<4) ++Count; return Count;}

    bool IsLfgGroup() const
    {
        return (RawGroupType & WowGroupType::LFG) != 0;
    }

    bool LocalPlayerIsLeader(uint64 LocalPlayerGuid) const
    {
        return LocalPlayerGuid != 0 && LocalPlayerGuid == LeaderGuid;
    }

    bool LocalPlayerIsAssistant() const
    {
        return (SelfFlags & WowGroupMemberFlags::ASSISTANT) != 0;
    }

    const FWowGroupMember* FindMember(uint64 Guid) const
    {
        return Members.FindByPredicate([Guid](const FWowGroupMember& Member)
        {
            return Member.Guid == Guid;
        });
    }
};

// Taxi node information
struct FWowTaxiNode
{
    uint32 Id = 0;
    uint32 MapId = 0;
    float X = 0.0f;
    float Y = 0.0f;
    float Z = 0.0f;
    FString Name;

    FWowTaxiNode() = default;
    FWowTaxiNode(uint32 InId, uint32 InMapId, float InX, float InY, float InZ, const FString& InName)
        : Id(InId), MapId(InMapId), X(InX), Y(InY), Z(InZ), Name(InName) {}
};

// Taxi system information
struct FWowTaxiData
{
    uint64 NpcGuid = 0;
    uint32 CurrentNodeId = 0;
    uint32 DisplayMapId = 0;
    TArray<uint32> VisibleNodes;
    TArray<bool> KnownNodes;        // Known taxi nodes (bitmask converted to array)
    TArray<FWowTaxiNode> AllNodes;  // All taxi nodes from DBC
    struct FRoute { TArray<uint32> Nodes; uint32 Cost=0; };
    TMap<uint32, FRoute> Routes;
    bool bTaxiWindowOpen = false;

    void Clear()
    {
        NpcGuid = 0;
        CurrentNodeId = 0;
        DisplayMapId = 0;
        VisibleNodes.Reset();
        KnownNodes.Empty();
        Routes.Reset();
        bTaxiWindowOpen = false;
    }

    bool IsNodeKnown(uint32 NodeId) const
    {
        return NodeId < static_cast<uint32>(KnownNodes.Num()) && KnownNodes[NodeId];
    }

    const FWowTaxiNode* FindNode(uint32 NodeId) const
    {
        return AllNodes.FindByPredicate([NodeId](const FWowTaxiNode& Node)
        {
            return Node.Id == NodeId;
        });
    }
};
