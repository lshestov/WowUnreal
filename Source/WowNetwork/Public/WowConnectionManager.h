#pragma once
#include "CoreMinimal.h"
#include "WowSessionState.h"
#include "WowPacketHandler.h"
#include "WowVehicleSpell.h"
#include "WowConnectionManager.generated.h"

class FWowAuthSocket;
class FWowWorldSocket;
struct FSpellDbcEntry;

DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FOnSessionStateChanged, EWowSessionState, NewState);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FOnRealmList, const TArray<FWowRealmInfo>&, Realms);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FOnCharacterList, const TArray<FWowCharacterInfo>&, Characters);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FOnWowError, const FString&, Msg);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FOnCharCreateResult, uint8, ResultCode);
enum class EWowLogoutMode : uint8 { CharacterList, ExitGame };

DECLARE_MULTICAST_DELEGATE_ThreeParams(FOnLogoutResponse, EWowLogoutMode, uint32, bool);
DECLARE_MULTICAST_DELEGATE(FOnLogoutComplete);
DECLARE_MULTICAST_DELEGATE(FOnLogoutCancelAcknowledged);
DECLARE_MULTICAST_DELEGATE_OneParam(FOnExitGame, bool /* bWorldLogoutCompleted */);
DECLARE_MULTICAST_DELEGATE(FOnWorldConnectionLost);
DECLARE_MULTICAST_DELEGATE(FOnWowCursorChanged);
DECLARE_DELEGATE_RetVal_OneParam(bool,FOnWowMacroUse,uint32);
DECLARE_DELEGATE_RetVal_OneParam(bool,FOnWowEquipmentSetAction,const FString&);
DECLARE_DELEGATE_RetVal_OneParam(bool, FOnWowOpenTradeSkill, uint32);
DECLARE_DELEGATE_OneParam(FOnWowStanceInput,bool);
DECLARE_DELEGATE_TwoParams(FOnWowLocalCastSent,uint32,uint8);
DECLARE_DELEGATE_RetVal_OneParam(uint64,FOnWowActionTarget,uint64);

enum class EWowItemBindPrompt : uint8 { Use, AutoEquip, Equip };
DECLARE_DELEGATE_RetVal_TwoParams(bool, FOnWowItemBindPrompt, EWowItemBindPrompt, uint32);

enum class EWowActionInvocationKind : uint8
{
    None,
    SpellCast,
    AutoAttack,
    ItemUse,
    Macro,
    EquipmentSet,
};

struct FWowActionInvocation
{
    EWowActionInvocationKind Kind = EWowActionInvocationKind::None;
    uint32 ActionId = 0;
    int64 TargetGuid = 0;

    bool IsValid() const
    {
        return Kind == EWowActionInvocationKind::EquipmentSet || (Kind != EWowActionInvocationKind::None && ActionId != 0);
    }
};

UCLASS(BlueprintType)
class WOWNETWORK_API UWowConnectionManager : public UObject
{
    GENERATED_BODY()
public:
    UWowConnectionManager();

    enum class ESelectionRelation : uint8
    {
        None,
        Enemy,
        Friend,
    };

    struct FSelectionHistory
    {
        uint64 Previous = 0;
        uint64 LastEnemy = 0;
        uint64 LastFriend = 0;
    };

    uint32 GetCharacterCreateSendCount() const { return CharacterCreateSendCount; }
    UFUNCTION(BlueprintCallable) void Login(const FString& User, const FString& Pass, const FString& Server, int32 Port = 3724);
    UFUNCTION(BlueprintCallable) void SelectRealm(int32 Index);
    UFUNCTION(BlueprintCallable) void RequestCharacterList();
    UFUNCTION(BlueprintCallable) void EnterWorld(int64 Guid);
    UFUNCTION(BlueprintCallable) void CreateCharacter(const FString& Name, uint8 Race, uint8 Class, uint8 Gender, uint8 Skin = 0, uint8 Face = 0, uint8 HairStyle = 0, uint8 HairColor = 0, uint8 FacialHair = 0);
    UFUNCTION(BlueprintCallable) void DeleteCharacter(int64 Guid);
    UFUNCTION(BlueprintCallable) void Disconnect();
    bool RequestLogout(EWowLogoutMode Mode = EWowLogoutMode::CharacterList);
    void CancelLogout();
    void ForceQuit();
    FOnLogoutResponse OnLogoutResponse;
    FOnLogoutComplete OnLogoutComplete;
    FOnLogoutCancelAcknowledged OnLogoutCancelAcknowledged;
    FOnExitGame OnExitGame;
    // Fires on the game thread after an unexpected loss has cleared the session.
    FOnWorldConnectionLost OnWorldConnectionLost;
#if !UE_BUILD_SHIPPING
    bool InterruptLocalWorldForProbe(uint16 VaultOpcode = 0);
#endif
    static constexpr int32 ChatTypeAFK = 0x17;
    static constexpr int32 ChatTypeDND = 0x18;
    static TArray<uint8> BuildChatPacket(const FString& Message,int32 Type,const FString& Target,int32 Language);
    static TArray<uint8> BuildChatComplaintPacket(uint64 SenderGuid, uint32 SenderContext, uint32 Type,
        uint32 ChannelId, uint32 AgeSeconds, const FString& Description);
    UFUNCTION(BlueprintCallable) EWowSessionState GetState() const { return State; }
    const TOptional<uint8>& GetLoginRejection() const { return LoginRejection; }

    /** Send a movement packet to the server */
    UFUNCTION(BlueprintCallable) void SendMovement(int32 Opcode, const FVector& Position, float Orientation, int32 MoveFlags);
    void SendMovementInfo(int32 Opcode,const FWowMovementInfo& Movement,uint64 ControlledGuid=0);
    static TArray<uint8> BuildTransportChangeMovementPacket(uint64 Guid, const FWowMovementInfo& Movement,
        uint32 TimeMilliseconds, uint32 PreviousTransportTime);
    static TArray<uint8> BuildMovementPacket(uint64 Guid,const FWowMovementInfo& Movement,uint32 TimeMilliseconds,
        TOptional<uint32> OrderCounter = {});
    void SendTeleportAck(uint64 Guid,uint32 OrderCounter,uint32 TimeMilliseconds);
    static TArray<uint8> BuildTeleportAckPacket(uint64 Guid,uint32 OrderCounter,uint32 TimeMilliseconds);
    void RequestQuestPois();
    void UpdateCorpseMarkers();
    void RequestGameObjectTemplate(uint32 Entry,uint64 Guid=0);

    /** Send a chat message */
    UFUNCTION(BlueprintCallable) void SendChatMessage(const FString& Message, int32 Type = 1 /*SAY*/, const FString& Target = TEXT(""), int32 Language = 7 /*Common*/);
    bool SendTutorialFlag(int32 ZeroBasedId);
    bool SendTutorialClear();
    bool SendTutorialReset();
    bool SendChatComplaint(uint64 SenderGuid, uint32 SenderContext, uint32 Type, uint32 ChannelId,
        uint32 AgeSeconds, const FString& Description);

    /** Send keep-alive heartbeat */
    UFUNCTION(BlueprintCallable) void SendKeepAlive();

    /** Set target selection */
    UFUNCTION(BlueprintCallable) void SendSetSelection(int64 TargetGuid);
    /** Return true when this selection already sent a swing at the new target. */
    bool SetSelectionAndUpdateMelee(int64 InTargetGuid);
    bool bStopAutoAttackOnTargetChange = false;
    DECLARE_DELEGATE_RetVal_OneParam(bool, FCanContinueMeleeOnTarget, uint64);
    FCanContinueMeleeOnTarget CanContinueMeleeOnTarget;
    DECLARE_DELEGATE_RetVal_OneParam(ESelectionRelation, FClassifySelection, uint64);
    FClassifySelection ClassifySelection;
    const FSelectionHistory& GetSelectionHistory() const { return SelectionHistory; }
    void ForgetSelectionHistory(uint64 Guid);

    /** Cast a spell on the current target (or self if no target) */
    UFUNCTION(BlueprintCallable) void SendCastSpell(int32 SpellId, int64 TargetGuid = 0);
    bool HasSpellToStop() const;
    bool StopCasting();
    bool CancelAutoRepeat();
    void RequestUnstuck();
    bool bAutoSelfCast = true;
    DECLARE_DELEGATE_RetVal_ThreeParams(TOptional<uint64>, FResolveFriendlySpellTarget, uint32, uint64, bool);
    FResolveFriendlySpellTarget ResolveFriendlySpellTarget;
    DECLARE_DELEGATE_TwoParams(FSelectNearestTarget, EWowTargetSearch, bool);
    FSelectNearestTarget SelectNearestTarget;

    DECLARE_DELEGATE_OneParam(FFollowUnit, uint64);
    FFollowUnit FollowUnit;
    bool HasPendingFriendlySpell() const { return PendingFriendlySpell != 0; }
    bool CanTargetFriendlySpell(uint64 Guid) const;
    bool TargetFriendlySpell(uint64 Guid);
    void CancelFriendlySpell();
    TOptional<uint8> SendTradeSkillCast(uint32 SpellId);
    bool HasPendingGroundSpell() const {return PendingGroundSpell!=0;}
    uint64 GetPendingGroundSpellCasterGuid() const;
    void CancelGroundSpell();
    bool PlaceGroundSpell(const FVector& WowPosition);
    uint32 PendingGroundSpell=0;
    int32 PendingVehicleGroundSlot = INDEX_NONE;
    uint64 PendingVehicleGroundCaster = 0;
    bool JoinChannel(const FString& Name,const FString& Password=FString(),uint32 Id=0,int32 Number=0,int32 Window=1);
    bool LeaveChannel(const FString& Name);
    bool RequestChannelRoster(const FString& Name,bool Refresh=false);
    void RequestChannelChatRoster(const FString& Name);
    bool ChannelCommand(uint32 Opcode,const FString& Name,const FString& Argument=FString());

    /** Assign or clear an action bar slot */
    void SendSetActionButton(int32 SlotIndex, uint32 ActionId, uint8 ActionType = 0);
    void SendClearActionButton(int32 SlotIndex);

    static constexpr int32 FirstMultiCastSlot = 132;
    static constexpr int32 MultiCastSlotCount = 12;
    static uint32 MultiCastTotemCategory(int32 SlotIndex);
    static bool IsMultiCastTotemForSlot(int32 SlotIndex, const FSpellDbcEntry* Spell);
    bool SetMultiCastAction(int32 SlotIndex, uint32 SpellId);
    bool FillEmptyMultiCastActions(int32 Element, uint32 SpellId);

    /** Cursor payload helpers for spell/action pickup flows */
    void PickupSpellCursor(int32 SpellId, const FString& BookType = TEXT("spell"));
    void PickupMacroCursor(uint32 Id);
    void PickupEquipmentSetCursor(uint32 Index);
    void RemoveEquipmentSetActions(uint32 Index);
    FOnWowMacroUse OnMacroUse;
    FOnWowEquipmentSetAction OnEquipmentSetAction;
    FOnWowOpenTradeSkill OnOpenTradeSkill;
    FOnWowStanceInput OnStanceInput;
    FOnWowLocalCastSent OnLocalCastSent;
    FOnWowActionTarget OnResolveActionTarget;
    void PickupActionCursor(int32 SlotIndex);
    void PickupVirtualItemCursor(uint32 ItemId, const FString& ItemLink);
    void PickupBagItemCursor(uint8 SourceBag, uint8 SourceSlot, int32 ItemId, const FString& ItemLink = TEXT(""), uint32 SplitCount = 0);
    void PickupInventoryItemCursor(uint8 InventorySlot, int32 ItemId, const FString& ItemLink = TEXT(""));
    void PickupAmmoCursor(uint32 ItemId, const FString& Link);
    uint32 GetCursorAmmo() const;
    void PickupStablePetCursor(uint32 PetNumber, const FString& Icon);
    uint32 GetCursorStablePet() const;
    void ClearCursorPayload();
    FOnWowCursorChanged OnCursorChanged;
    bool HasCursorPayload() const;
    bool HasCursorSpellPayload() const;
    bool HasCursorItemPayload() const;
    bool HasCursorMerchantPayload() const;
    uint32 GetCursorMerchantItemId() const;
    void PickupMerchantCursor(int32 Index);
    bool SellCursorToMerchant();
    void CloseMerchant();
    void SetRepairMode(bool Active);
    bool IsRepairMode() const { return RepairCursor && PacketHandler.Merchant.Open; }
    const FWowItemEntity* GetCursorItem() const;
    uint32 GetCursorItemCount() const;
    bool IsCursorItemDestroyProtected() const;
    void RequestPlayedTime(bool bNotifyLua);
    void RequestItemRefundInfo(uint64 Guid);
    bool SendBankItem(uint8 Bag,uint8 Slot,bool Deposit);
    bool SendBuyBankSlot();
    void CloseBank();
    void OpenMail(uint64 Guid);
    void CloseMail();
    void ClearOutgoingMail(bool Force=false);
    bool ClickOutgoingMailAttachment(int32 Index,bool Remove=false);
    bool IsItemInOutgoingMail(uint64 Guid) const;
    const FWowItemEntity* GetOutgoingMailItem(int32 Index) const;
    bool SendMail(const FString& Receiver,const FString& Subject,const FString& Body);
    bool SendMailAction(uint32 Id,uint32 Action,uint32 Attachment=0);
    bool MarkMailRead(uint32 Id);
    void TickMailState();
    void StartMailAutoLoot(uint32 Id);
    void QueryNextMailTime();
    void ResetMailState();
    bool FindCarriedItemPosition(uint64 Guid,uint8& Bag,uint8& Slot) const;
    void CheckOutgoingMailRefund(int32 Index);
    void RespondOutgoingMailLock(int32 Index,bool Keep);
    bool RejectOutgoingMailItem(const TCHAR* Key);
    bool SendItemRefund(uint64 Guid);
    void RefreshItemCursor();
    bool DropActionCursor();
    bool GetCursorInfo(FString& OutType, int32& OutId, FString& OutDetail) const;
    bool PlaceCursorIntoActionSlot(int32 SlotIndex);
    bool PlaceCursorIntoContainerSlot(uint8 DestinationBag, uint8 DestinationSlot);
    bool PlaceCursorIntoFirstFreeContainerSlot(uint8 DestinationBag);
    bool AutoEquipCursorItem();
    bool AutoStoreCursorItem(uint8 DestinationBag = 255);
    bool DeleteCursorItem();

    /** Resolve the action assigned to a slot into a concrete gameplay invocation. */
    static FWowActionInvocation ResolveActionInvocation(uint32 PackedAction, int64 TargetGuid);

    /** Use the action assigned to a slot, matching Blizzard action-button behavior. */
    bool UseActionSlot(int32 SlotIndex, uint64 ExplicitTarget = 0);

    /** Start melee attack on target */
    UFUNCTION(BlueprintCallable) void SendAttackSwing(int64 TargetGuid);

    /** Stop melee attack */
    UFUNCTION(BlueprintCallable) void SendAttackStop();

    /** Send loot request (right-click corpse to open loot window) */
    UFUNCTION(BlueprintCallable) void SendLoot(int64 CorpseGuid);

    /** Send loot release (close loot window) */
    UFUNCTION(BlueprintCallable) void SendLootRelease(int64 CorpseGuid);

    /** Send loot item command */
    UFUNCTION(BlueprintCallable) void SendLootItem(int32 LootSlot);

    /** Send buy item from vendor command */
    UFUNCTION(BlueprintCallable) void SendBuyItem(int64 VendorGuid, int32 ItemId, int32 Count = 1);
    void RequestVendorInventory(uint64 VendorGuid);
    /** Counts are vendor bundles, not individual items in a bundle. */
    bool SendBuyVendorSlot(uint32 VendorSlot,uint32 Count);
    bool SendBuyVendorSlotIntoBag(uint32 VendorSlot,uint32 Count,uint8 Bag,uint8 Slot);
    bool SendBuybackItem(uint32 InventorySlot);
    bool SendRepairItems(uint64 ItemGuid=0,bool GuildFunds=false);

    /** Send sell item to vendor command */
    UFUNCTION(BlueprintCallable) void SendSellItem(int64 VendorGuid, int64 ItemGuid, int32 Count = 1);

    /** Auto-equip an inventory item from the specified bag/slot. */
    bool SendAutoEquipItem(uint8 SourceBag, uint8 SourceSlot);
    void AwaitBagItemTemplate(uint8 SourceBag, uint8 SourceSlot, uint64 ItemGuid, uint64 TargetGuid);
    void AwaitNamedItemTemplate(uint8 SourceBag, uint8 SourceSlot, uint64 ItemGuid, uint64 TargetGuid);
    void InvalidateDeferredMacroItem();
    void EquipFromCommand(uint8 SourceBag, uint8 SourceSlot, uint64 ItemGuid, uint8 DestinationSlot = 255);
    bool CancelDeferredItemAction();
    bool SendSwapItem(uint8 SourceBag, uint8 SourceSlot, uint8 DestinationBag, uint8 DestinationSlot);
    void SendAutoEquipItemToSlot(uint8 SourceBag, uint8 SourceSlot, uint64 ItemGuid, uint8 DestinationSlot);
    FOnWowItemBindPrompt OnItemBindPrompt;
    bool FinishItemEquipBinding(uint32 Index, bool bAccept);
    void FinishItemUseBinding(bool bAccept, uint32 Index = 0);
    void ClearPendingItemBinding();
    uint64 ResolveInventorySlotGuid(uint8 Bag, uint8 Slot) const;
    void SendUseItem(uint8 Bag,uint8 Slot,uint64 ItemGuid,uint32 SpellId,uint64 ExplicitTargetGuid=0,int32 GlyphSocket=-1);
    void SendOpenItem(uint8 Bag, uint8 Slot, uint64 ItemGuid);
    bool SubmitSocketGems(uint64 ItemGuid, const uint64 (&Gems)[3]);
    struct FPendingGlyph { uint64 ItemGuid=0; uint32 Spell=0,Property=0; uint8 Bag=255,Slot=0,Group=0; };
    FPendingGlyph PendingGlyph;
    FOnWowCursorChanged OnGlyphTargetingChanged;
    bool BeginGlyphUse(uint8 Bag,uint8 Slot,uint64 ItemGuid,uint32 SpellId);
    bool HasPendingGlyph() const;
    bool GlyphMatchesSocket(uint32 Socket) const;
    bool PlaceGlyph(uint32 Socket);
    void CancelGlyphUse();
    bool BeginItemSpell(uint32 Spell,uint64 Source=0,uint8 Bag=255,uint8 Slot=0);
    bool HasPendingItemSpell() const;
    uint32 GetPendingItemSpellId() const { return HasPendingItemSpell() ? PendingItemSpell.Spell : 0; }
    bool HasPendingWorldItemSpell() const;
    bool GetPendingWorldItemSpell(uint32& Spell, uint32& ItemEntry) const;
    void CancelItemSpell();
    void CancelItemSpellForSource(uint64 ItemGuid);
    bool TargetItemSpell(uint64 ItemGuid,bool Trade=false);
    enum class EItemSpellConfirmation : uint8 { None, Replace, Bind, Refund, Tradeability };
    void SetItemSpellConfirmation(uint64 ItemGuid, EItemSpellConfirmation Kind);
    bool ConfirmItemSpell(EItemSpellConfirmation Kind);
    bool FeedCursorItemToPet(uint64 Guid);
    bool TargetWorldItemSpell(uint64 ObjectGuid);
    void SendRemoveGlyph(uint32 Socket);
    static TArray<uint8> BuildUseItemPacket(uint8 Bag,uint8 Slot,uint64 ItemGuid,uint32 SpellId,uint64 ExplicitTargetGuid=0,uint32 GlyphSocket=0,uint8 CastCount=0);
    void SendSetTitle(int32 TitleIndex);

    /** Auto-store an equipped or bag item into the requested destination bag. */
    void SendAutoStoreBagItem(uint8 SourceBag, uint8 SourceSlot, uint8 DestinationBag = 255);

    /** Split an item stack into a specific destination slot. */
    void SendSplitItem(uint8 SourceBag, uint8 SourceSlot, uint8 DestinationBag, uint8 DestinationSlot, uint32 Count);

    /** Destroy an item or reduce a stack count. */
    void SendDestroyItem(uint8 Bag, uint8 Slot, uint8 Count = 0);

    /** Start a player trade with the target player */
    UFUNCTION(BlueprintCallable) void SendInitiateTrade(int64 TargetGuid);

    /** Accept an incoming trade request and open the trade window */
    bool AddCursorItemToTrade();
    UFUNCTION(BlueprintCallable) void SendBeginTrade();
    EWowTradeProposalReply RespondToTradeProposal(bool bBlockIncomingTrades);

    /** Accept the current trade contents */
    UFUNCTION(BlueprintCallable) void SendAcceptTrade();

    /** Revoke local trade acceptance */
    UFUNCTION(BlueprintCallable) void SendUnacceptTrade();

    /** Cancel the current trade */
    UFUNCTION(BlueprintCallable) void SendCancelTrade();

    /** Set the amount of gold offered in the current trade */
    UFUNCTION(BlueprintCallable) void SendSetTradeGold(int32 CopperAmount);
    bool ClickTradeItem(int32 Index,bool Remove=false);
    bool IsItemInTrade(uint64 Guid) const;
    const FWowItemEntity* GetLocalTradeItem(int32 Index) const;
    void TickTradeState();
    void ResetTradeState();
    uint32 GetCursorMoney() const;
    bool HasGuildBankMoneyCursor() const;
    uint32 GetGuildBankCursorMoney() const;
    bool PickupGuildBankMoney(uint32 Amount);
    void PickupCursorMoney(int32 Amount,bool FromTrade=false);
    void AddCursorTradeMoney();

    /** Challenge a visible player to a normal duel */
    void SendStartDuel(uint64 OpponentGuid);

    /** Accept the currently pending duel request */
    void SendAcceptDuel(int64 ArbiterGuid);

    /** Decline a pending duel request or forfeit an active duel */
    void SendCancelDuel(int64 ArbiterGuid);

    /** Request the current pet action bar state from the server */
    void SendRequestPetInfo();

    /** Trigger the pet action currently assigned to a pet action bar slot */
    void SendPetActionBarSlot(int32 SlotIndex, int64 TargetGuid = 0);
    void SendPetCommand(uint8 ActionType, uint32 ActionId, uint64 Target = 0);
    bool CanUsePetActions() const;
    bool CanUsePetActionBarSlot(int32 SlotIndex) const;
    bool SendVehicleActionBarSlot(int32 SlotIndex, int64 TargetGuid = 0);
    DECLARE_DELEGATE_RetVal_TwoParams(TOptional<FWowVehicleSpellTrajectory>, FOnBuildVehicleSpellTrajectory,
        const FWowEntity&, const struct FSpellDbcEntry&);
    FOnBuildVehicleSpellTrajectory OnBuildVehicleSpellTrajectory;
    float VehicleAimPower = 0.f;

    void PickupPetActionCursor(int32 SlotIndex);
    void PickupPetSpellCursor(uint32 SpellId);
    void CastPetBookSpell(uint32 SpellId, uint64 Target);
    void PlacePetActionCursor(int32 SlotIndex);
    TOptional<FWowPetActionSlot> GetCursorPetAction() const;
    void RefreshPetActionCursor();
    bool HasCursorPetActionPayload() const;
    void SetPetActionAutocast(int32 SlotIndex);
    void SetPetSpellAutocast(uint32 SpellId, TOptional<bool> Enabled = {});

    /** Request the current raid target icon assignments */
    void SendRequestRaidTargetIcons();

    /** Assign a raid target icon to the specified guid (or clear by passing 0) */
    void SendSetRaidTargetIcon(int32 IconIndex, int64 InTargetGuid);

    /** Start a ready check if the local player can issue one */
    void SendStartReadyCheck();

    /** Send a ready-check response */
    void SendReadyCheckConfirm(bool bReady);

    /** Finish the active ready check */
    void SendFinishReadyCheck();

    /** Send gossip/questgiver hello to initiate NPC interaction */
    UFUNCTION(BlueprintCallable) void SendGossipHello(int64 NpcGuid);
    void SendQuestQuery(uint64 NpcGuid, uint32 QuestId);
    static TArray<uint8> BuildQuestQueryPacket(uint64 GiverGuid, uint32 QuestId);
    void SendItemQuestQuery(uint64 ItemGuid, uint32 QuestId);
    void SendQuestComplete(uint64 NpcGuid, uint32 QuestId);
    void SendQuestRequestReward(uint64 NpcGuid, uint32 QuestId);
    void SendQuestAbandon(uint32 QuestId);
    void SendLootMoney();
    void RequestItemTemplate(uint32 ItemId, bool bAppearanceOnly = false);
    void RequestQuestTemplate(uint32 QuestId);
    int32 GetBonusActionOffset() const;
    static constexpr int32 ActionBarPageCount = 6;
    int32 GetActionBarPage() const;
    bool ChangeActionBarPage(int32 Page);
    static constexpr int32 VehicleActionStart = 120;
    static constexpr int32 VehicleActionCount = 12;
    uint32 GetActionSlotData(int32 SlotIndex) const;
    int32 GetVisibleActionSlot(int32 ButtonIndex) const;

    /** Use an interactable gameobject such as a mailbox */
    UFUNCTION(BlueprintCallable) void SendGameObjectUse(int64 GameObjectGuid);
    void SendGameObjectOpenLock(uint32 SpellId, uint64 GameObjectGuid);
    void ReportGameObjectUse(uint64 GameObjectGuid);
    void SendReadItem(uint8 Bag, uint8 Slot, uint64 ItemGuid);

    /** Send banker activate to open the bank window */
    UFUNCTION(BlueprintCallable) void SendBankerActivate(int64 BankerGuid);
    bool ActivateGuildBank(uint64 ObjectGuid);
    bool QueryGuildBankTab(uint8 Tab);
    bool BuyGuildBankTab();
    bool SetGuildBankTabInfo(uint8 Tab, const FString& Name, const FString& Icon);
    bool QueryGuildBankText(uint8 Tab);
    bool SetGuildBankText(uint8 Tab, const FString& Text);
    FWowPacketHandler::EGuildBankWithdrawal WithdrawGuildBankItem(uint8 Tab, uint8 Slot);
    FWowPacketHandler::EGuildBankWithdrawal WithdrawGuildBankItemToBag(uint8 Tab, uint8 Slot, uint8 Bag, uint8 BagSlot, uint32 Count);
    FWowPacketHandler::EGuildBankWithdrawal DepositGuildBankItemFromBag(uint8 Tab, uint8 Slot, uint8 Bag, uint8 BagSlot, uint32 Count);
    FWowPacketHandler::EGuildBankWithdrawal AutoDepositGuildBankItem(uint8 Tab, uint8 Bag, uint8 BagSlot);
    FWowPacketHandler::EGuildBankWithdrawal MoveGuildBankItem(uint8 FromTab, uint8 FromSlot, uint8 ToTab, uint8 ToSlot, uint32 Count);
    FWowPacketHandler::EGuildBankDeposit DepositGuildBankMoney(uint32 Amount);
    FWowPacketHandler::EGuildBankMoneyWithdrawal WithdrawGuildBankMoney(uint32 Amount);
    void CloseGuildBank();

    /** Request mailbox contents from a mailbox gameobject or mailbox NPC */
    UFUNCTION(BlueprintCallable) void SendGetMailList(int64 MailboxGuid);

    /** Send quest accept command */
    UFUNCTION(BlueprintCallable) void SendQuestAccept(int64 QuestGiverGuid, int32 QuestId);
    bool ConfirmAcceptQuest();
    void DeclineQuestConfirmation();
    bool RespondInstanceLock(bool bAccept);
    static TArray<uint8> BuildQuestAcceptPacket(uint64 Guid,uint32 QuestId,const FWowQuestDetails* Offer=nullptr);
    bool SendQuestShare(uint32 QuestId);
    bool SendSharedQuestDecline(uint32 QuestId);

    /** Send quest complete/choose reward command */
    UFUNCTION(BlueprintCallable) void SendQuestChooseReward(int64 QuestGiverGuid, int32 QuestId, int32 RewardChoice = 0);

    /** Get current target GUID */
    UFUNCTION(BlueprintCallable) int64 GetTargetGuid() const { return TargetGuid; }

    /** Get the character name of the local player (from cached character list) */
    UFUNCTION(BlueprintCallable) FString GetCharacterName() const
    {
        uint64 Guid = PacketHandler.EntityManager.LocalPlayerGuid;
        for (const FWowCharacterInfo& C : CachedCharacters)
        {
            if (static_cast<uint64>(C.Guid) == Guid) return C.Name;
        }
        return TEXT("");
    }
    FString GetAccountName() const { return CachedAccountName; }
    FString GetRealmName() const { return CurrentRealmName; }

    /** Send a raw packet (for advanced use) */
    void SendRawPacket(uint32 Opcode, const TArray<uint8>& Data = {});
    bool SendLagReport(uint32 ReportType, const FVector& Position);

    /** Send name query for a player */
    UFUNCTION(BlueprintCallable) void SendNameQuery(int64 Guid);

    /** Send creature query for an NPC */
    UFUNCTION(BlueprintCallable) void SendCreatureQuery(int32 Entry, int64 Guid);

    /** Send text emote command */
    UFUNCTION(BlueprintCallable) void SendTextEmote(int32 EmoteTextId, int64 TargetGuid = 0);

    /** Send learn talent command */
    UFUNCTION(BlueprintCallable) void SendLearnTalent(int32 TalentId, int32 RequestedRank);
    static TArray<uint8> BuildLearnTalentPacket(uint32 TalentId,uint32 Rank,uint64 PetGuid=0);
    static TArray<uint8> BuildPreviewTalentsPacket(const TArray<FWowTalentInfo>& Talents,uint64 PetGuid=0);
    void SendLearnPetTalent(uint32 TalentId,uint32 Rank);
    void SendLearnPreviewTalents(const TArray<FWowTalentInfo>& Talents,bool Pet=false);

    /** Get the cached character list (valid after WorldHaveCharList state) */
    UFUNCTION(BlueprintCallable) TArray<FWowCharacterInfo> GetCachedCharacters() const { return CachedCharacters; }

    /** Get the cached realm list (valid after AuthHaveRealmList state) */
    UFUNCTION(BlueprintCallable) TArray<FWowRealmInfo> GetCachedRealms() const { return CachedRealms; }

    /** Packet handler — dispatches SMSG opcodes and tracks entities */
    FWowPacketHandler PacketHandler;

    UPROPERTY(BlueprintAssignable) FOnSessionStateChanged OnStateChanged;
    UPROPERTY(BlueprintAssignable) FOnRealmList OnRealmList;
    UPROPERTY(BlueprintAssignable) FOnCharacterList OnCharacterList;
    UPROPERTY(BlueprintAssignable) FOnWowError OnError;
    UPROPERTY(BlueprintAssignable) FOnCharCreateResult OnCharCreateResult;
private:
    uint8 SendSpellCastWithTarget(uint32 SpellId, uint32 TargetMask, uint64 Guid);
#if WITH_DEV_AUTOMATION_TESTS
    friend class FIdleWowCorpseLootInteractionTest;
    friend class FIdleWowTargetLifecycleTest;
    friend class FIdleWowNativeBindingsTest;
    friend class FIdleWowPartyInvitePacketTest;
    friend class FWowPetActionBarEditingTest;
    friend class FWowStockMovementCommandsTest;
    friend class FWowVehiclePassengerUiTest;
    friend class FWowBagItemOpeningTest;
    friend class FIdleWowGuildBankLogRefreshTest;
    friend class FIdleWowGuildBankAdministrationTest;
    friend class FWowQuestWorldItemTargetTest;
    friend class FHudQuestDialogConditions;
    friend class FWowDuelCommandsTest;
    friend class FWowAutoUnstuckTest;
    friend class FWowHelpLagReportTest;
    friend class FWowLogoutLifecycleTest;
    friend class FWowMailConfirmationUiTest;
    friend class FWowAreaSpiritHealerUiTest;
    friend class FWowAutoSelfCastTest;
    friend class FWowPlayerActionPickupTest;
    friend class FWowCompanionActionPickupTest;
    friend class FWowItemBindingTest;
    friend class FDeferredItemActionsTest;
    friend class FWowIndexedItemTooltipTest;
    friend class FWowMultiCastActionSlotTest;
    friend class FWowActionButtonTransitionTest;
    friend class FWowItemAppearanceQueriesTest;
    friend class FIdleWowLocalOutfitTest;
    friend class FWowWorldEntryRecoveryTest;
    friend class FWowWorldSocketRecoveryTest;
    friend class AWowLoginTestGameMode;
#endif
    bool bCharacterCreatePending=false;
    uint32 CharacterCreateSendCount=0;
    uint8 NextSpellCastCount=0;
    FString WorldQueryCacheRealm;
    enum class ECursorPayloadType : uint8
    {
        None,
        Money,
        GuildBankMoney,
        Spell,
        Action,
        Item,
        Merchant,
        PetAction,
        Ammo,
        StablePet,
    };

    struct FCursorPayloadState
    {
        ECursorPayloadType Type = ECursorPayloadType::None;
        int32 PrimaryId = 0;
        FString Detail;
        uint8 ActionType = 0;
        int32 MerchantIndex = -1;
        uint8 SourceBag = 255;
        uint8 SourceSlot = 0;
        uint8 SourceInventorySlot = 0;
        bool bFromInventorySlot = false;
        uint32 SplitCount = 0;
        uint64 SourceItemGuid=0;
        uint64 SourceVendorGuid=0;
        uint64 SourceGuildBankGuid = 0;
        uint32 SourceVendorSlot=0;
        uint64 SourcePetGuid = 0;
    };

    friend class FWowServerMotdTest;
    EWowSessionState State = EWowSessionState::Disconnected;
    void SetState(EWowSessionState S);
    enum class ELogoutPhase : uint8
    {
        Idle,
        PreparingRequest,
        AwaitingResponse,
        Countdown,
        Cancelling,
        AwaitingComplete,
        Completing
    };
    void ResetLogout();
    void RequestExitGame(bool bWorldLogoutCompleted);
    bool HandleLogoutPacket(uint16 Opcode, const TArray<uint8>& Data);
    ELogoutPhase LogoutPhase = ELogoutPhase::Idle;
    EWowLogoutMode LogoutMode = EWowLogoutMode::CharacterList;
    bool bExitGameRequested = false;
    void BroadcastActionButtonsChanged();
    void EnsureActionButtonCapacity(int32 SlotIndex);
    void SetActionSlotData(int32 SlotIndex, uint32 PackedAction);
    void HoldActionCursor(uint32 PackedAction);
    void ClearPendingCursorTradeOffer();
    struct FPendingPetGroundSpell
    {
        uint64 Caster = 0;
        uint64 Target = 0;
    };
    TOptional<FPendingPetGroundSpell> PendingPetGroundSpell;
    bool CanEditPetActionBar() const;
    bool CanCommandPet() const;
    bool CanUsePetAction(const FWowPetActionSlot& Action) const;
    void SendPetAction(const FWowPetActionSlot& Action, uint64 Target, int32 SlotIndex);
    void HoldPetAction(const FWowPetActionSlot& Action);
    void SetPetActionSlots(int32 SlotIndex, uint32 PackedAction, int32 SwapSlot = INDEX_NONE, uint32 SwapAction = 0);

    void OnAuthResultReceived(bool bSuccess);
    void OnRealmListReceived(const TArray<FWowRealmInfo>& Realms);
    void OnWorldAuthResult(bool bSuccess);
    void OnWorldCharacterList(const TArray<FWowCharacterInfo>& Characters);
    void HandleWorldConnectionLost(FWowWorldSocket& Source);
    void ResetCharacterState();

    TSharedPtr<FWowAuthSocket> AuthSocket;
    TSharedPtr<FWowWorldSocket, ESPMode::ThreadSafe> WorldSocket;
    FString CachedAccountName;
    FString CurrentRealmName;
    TArray<uint8> SessionKey;
    TArray<FWowRealmInfo> CachedRealms;
    TArray<FWowCharacterInfo> CachedCharacters;
    int64 TargetGuid = 0;
    FSelectionHistory SelectionHistory;
    int32 ActionBarPage = 1;
    struct FPendingItemSpell
    {
        uint32 Spell = 0;
        uint64 Source = 0;
        uint8 Bag = 255, Slot = 0;
        bool bWorldObject = false;
        uint64 ConfirmationTarget = 0;
        uint32 ConfirmationFlags = 0, ConfirmationPermanent = 0, ConfirmationTemporary = 0;
        EItemSpellConfirmation ConfirmationKind = EItemSpellConfirmation::None;
    };
    FPendingItemSpell PendingItemSpell;
    enum class EItemBindingOperation : uint8 { Use, AutoEquip, Swap, EquipSlot };
    enum class EItemTemplateAction : uint8 { Equipment, EquipCommand, BagClick, NamedUse, ActionBar };
    struct FItemActionButton
    {
        int32 Slot = INDEX_NONE;
        uint32 Packed = 0;
        int32 VisibleBase = INDEX_NONE;
    };
    FItemActionButton ItemActionMacroButton;
    struct FPendingItemBinding
    {
        EItemBindingOperation Operation = EItemBindingOperation::Use;
        uint64 PlayerGuid = 0, SourceGuid = 0, DestinationGuid = 0, TargetGuid = 0;
        uint32 Index = 0, SpellId = 0, TargetMask = 0, GlyphSocket = 0;
        uint8 SourceBag = 255, SourceSlot = 0, DestinationBag = 255, DestinationSlot = 0;
        uint64 EquipmentSourceContainer = 0, EquipmentDestinationContainer = 0, EquipmentBanker = 0;
        bool bDeferredItemAction = false;
        EItemTemplateAction TemplateAction = EItemTemplateAction::Equipment;
        FItemActionButton ActionButton;
        uint64 SelectedTarget = 0;
        int32 SourceCount = 0;
        bool bInCombat = false;
        bool IsSameItemAction(const FPendingItemBinding& Other) const
        {
            return Operation == Other.Operation && SourceGuid == Other.SourceGuid && DestinationGuid == Other.DestinationGuid &&
                SourceBag == Other.SourceBag && SourceSlot == Other.SourceSlot &&
                DestinationBag == Other.DestinationBag && DestinationSlot == Other.DestinationSlot;
        }
    };
    struct FItemTemplateWait
    {
        FPendingItemBinding Request;
        uint64 BindingGuid = 0;
        uint32 Entry = 0;
        double Deadline = 0;
        bool bHadCursor = false;
    };
    TOptional<FItemTemplateWait> DeferredItemAction;
    TOptional<FPendingItemBinding> LastResumedItemAction;
    double LastResumedItemActionUntil = 0;
    bool bFinishingDeferredItemAction = false;
    TOptional<FPendingItemBinding> PendingItemBinding;
    uint32 NextItemBindingIndex = 0x80000000u;
    bool AwaitItemBinding(FPendingItemBinding Request, uint64 BindingGuid, uint32 Bonding);
    void FinishItemBinding(FPendingItemBinding Request, bool bAccept);
    uint64 EquipmentSlotContainer(uint8 Bag, uint8 Slot) const;
    bool ItemSlotsMatch(const FPendingItemBinding& Request) const;
    bool CanResumeItemAction(const FItemTemplateWait& Wait) const;
    bool ItemActionContextMatches(const FPendingItemBinding& Request) const;
    void InvalidateDeferredItemContext();
    void AwaitItemTemplate(uint8 SourceBag, uint8 SourceSlot, uint64 ItemGuid, uint64 TargetGuid, EItemTemplateAction Action);
    bool UseActionItem(uint32 ItemId, uint64 Target, FItemActionButton ActionButton);
    void ResumeItemActionAfterInventoryUpdate();
    bool TryItemAction(FPendingItemBinding Request, uint64 BindingGuid);
    bool TryResolvedItemUse(FPendingItemBinding Request);
    bool IsRepeatedDeferredItemAction(const FPendingItemBinding& Request) const;
    void RememberResumedItemAction(const FPendingItemBinding& Request);
    void WriteEquipmentAction(const FPendingItemBinding& Request);
    void SendResolvedItemUse(uint8 Bag, uint8 Slot, uint64 ItemGuid, uint32 SpellId,
        uint64 TargetGuid, uint32 TargetMask, uint32 GlyphSocket);
    void WriteItemUse(uint8 Bag, uint8 Slot, uint64 ItemGuid, uint32 SpellId,
        uint64 TargetGuid, uint32 TargetMask, uint32 GlyphSocket);
    uint32 PendingFriendlySpell = 0;
    void InvalidateUnknownItemSpell();
    const FWowItemEntity* ResolvePendingItemSpellSource() const;
    FCursorPayloadState CursorPayload;
    bool RepairCursor=false;
    const FWowItemEntity* ResolveCursorSource(uint8 Bag,uint8 Slot) const;
    FDelegateHandle EnterWorldHandle;
    FDelegateHandle LoginRejectedHandle;
    TOptional<uint8> LoginRejection;
    void AwaitWorldEntry();
};
