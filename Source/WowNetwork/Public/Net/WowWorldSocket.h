#pragma once
#include "CoreMinimal.h"
#include "HAL/Runnable.h"
#include "Crypto/WowAuthCrypt.h"

struct FWowCharacterInfo;
class FWowPacketHandler;
class FWowWorldSocket;

DECLARE_DELEGATE_OneParam(FOnWorldAuthResult, bool);
DECLARE_DELEGATE_OneParam(FOnCharacterListReceived, const TArray<FWowCharacterInfo>&);
DECLARE_DELEGATE_TwoParams(FOnWorldPacket, uint16 /*Opcode*/, const TArray<uint8>& /*Data*/);
DECLARE_DELEGATE_OneParam(FOnWorldSocketLost, FWowWorldSocket&);

class WOWNETWORK_API FWowWorldSocket : public FRunnable, public TSharedFromThis<FWowWorldSocket, ESPMode::ThreadSafe>
{
public:
    FWowWorldSocket();
    virtual ~FWowWorldSocket();

    bool Connect(const FString& Host, int32 Port, const FString& AccountName, const TArray<uint8>& SessionKey, uint32 RealmId);
    void Disconnect();

    /** Send CMSG_CHAR_ENUM to request character list */
    void SendCharEnum();
    static bool DecodeCharacterList(const TArray<uint8>& Body, TArray<FWowCharacterInfo>& Characters);

    /** Send CMSG_CHAR_CREATE to create a new character */
    void SendCharCreate(const FString& Name, uint8 Race, uint8 Class, uint8 Gender,
        uint8 Skin, uint8 Face, uint8 HairStyle, uint8 HairColor, uint8 FacialHair);

    /** Send CMSG_CHAR_DELETE to delete a character */
    void SendCharDelete(uint64 Guid);

    /** Send CMSG_PLAYER_LOGIN with character GUID */
    void SendPlayerLogin(uint64 Guid);

    /** Send a raw packet */
    void SendPacket(uint32 Opcode, const TArray<uint8>& Data = {});

    // Creature template requests are tracked on the game thread for this realm connection.
    bool BeginCreatureQuery(uint32 Entry, double Now);
    void ObserveCreatureQueryResponse(const TArray<uint8>& Data, const FWowPacketHandler& Handler);
    void ResetCreatureQueries();

    // FRunnable
    virtual bool Init() override;
    virtual uint32 Run() override;
    virtual void Stop() override;

    FOnWorldAuthResult OnAuthResult;
    FOnCharacterListReceived OnCharacterList;
    FOnWorldPacket OnPacket;
    FOnWorldSocketLost OnConnectionLost;

private:
    friend class UWowConnectionManager;
#if WITH_DEV_AUTOMATION_TESTS
    friend class FWowWorldSocketRecoveryTest;
    friend class FWowWorldSocketIdleProbeTest;
    friend class FIdleWowWorldSocketLifetimeTest;
    friend class FIdleWowCorpseLootInteractionTest;
    friend class FIdleWowTargetLifecycleTest;
    friend class FIdleWowNativeBindingsTest;
    friend class FIdleWowPartyInvitePacketTest;
    friend class FWowBagItemOpeningTest;
    friend class FWowQuestWorldItemTargetTest;
    friend class FWowDuelCommandsTest;
    friend class FWowAutoUnstuckTest;
    friend class FWowHelpLagReportTest;
    friend class FWowLogoutLifecycleTest;
    friend class FWowMailConfirmationUiTest;
    friend class FWowAutoSelfCastTest;
    friend class FWowPlayerActionPickupTest;
    friend class FWowCompanionActionPickupTest;
    friend class FWowItemBindingTest;
    friend class FDeferredItemActionsTest;
    friend class FWowMultiCastActionSlotTest;
    friend class FWowActionButtonTransitionTest;
#endif
    void DispatchToGameThread(TFunction<void(FWowWorldSocket&)> Callback);
    TWeakPtr<FWowWorldSocket, ESPMode::ThreadSafe> CallbackOwner;
    TAtomic<uint64> CallbackGeneration{0};
    uint32 FailTransport(const TCHAR* Reason);
    void HandleAuthChallenge(const TArray<uint8>& Data);
    bool HandleAuthResponse(const TArray<uint8>& Data);
    void HandleCharEnum(const TArray<uint8>& Data);

    double IdleClock() const;
    bool SendRawBytes(const uint8* Data, int32 Len);
    bool RecvExact(uint8* Buffer, int32 Len);
#if !UE_BUILD_SHIPPING
    bool InterruptLocalWorldForProbe(const TArray<uint8>* ExpectedVaultMove = nullptr, uint16 VaultOpcode = 0);
    // Game thread only. The probe must still perform the actual UI action.
    TArray<uint8> ExpectedVaultMoveForInterruption;
    uint16 ExpectedVaultOpcodeForInterruption = 0;
#endif

    class FSocket* Socket = nullptr;
    FRunnableThread* Thread = nullptr;

    FWowAuthCrypt Crypt;
    FString AccountName;
    TArray<uint8> SessionKey;
    uint32 RealmId = 1;

    TAtomic<bool> bRunning{false};
    bool bEncrypted = false;
#if WITH_DEV_AUTOMATION_TESTS
    TAtomic<int32> IdleClockOffsetSeconds{0};
#endif

    // Thread-safe send queue
    struct FQueuedPacket
    {
        uint32 Opcode;
        TArray<uint8> Frame;
#if !UE_BUILD_SHIPPING
        bool bInterruptAfterSend = false;
#endif
    };
    static FQueuedPacket BuildPacket(uint32 Opcode, const uint8* Data, int32 DataSize);
    bool SendFrame(FQueuedPacket& Packet);
    TQueue<FQueuedPacket> SendQueue;

    TMap<uint32, double> PendingCreatureQueries;
    TSet<uint32> MissingCreatureTemplates;
};
