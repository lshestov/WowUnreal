#pragma once

#include "CoreMinimal.h"

DECLARE_DELEGATE_TwoParams(FOnSendWardenResponse, uint32 /*Opcode*/, const TArray<uint8>& /*Data*/);

/** Report unsupported native modules to the realm. Never load a remote binary
 *  or supply fabricated check results. Each realm connection owns its streams. */
class WOWNETWORK_API FWowWardenHandler
{
public:
    void InitializeEncryption(const TArray<uint8>& SessionKey);
    void HandleWardenData(const TArray<uint8>& Data);
    FOnSendWardenResponse OnSendResponse;

private:
    struct FStream
    {
        void Init(const uint8* Key);
        void Process(uint8* Data, int32 Length);

        uint8 State[256] = {};
        uint8 I = 0, J = 0;
    };

    FStream Outgoing;
    FStream Incoming;
    bool bReady = false;
};
