#pragma once

#include "CoreMinimal.h"

struct FWowPetitionBanner
{
    uint32 Background = 0;
    uint32 Icon = 0;
    uint32 IconColor = 0;
    uint32 Border = 0;
    uint32 BorderColor = 0;
};

struct FWowPetitionState
{
    struct FVendorOffer
    {
        uint32 Index = 0;
        uint32 ItemEntry = 0;
        uint32 DisplayId = 0;
        uint32 Cost = 0;
        uint32 TeamSize = 0;
        uint32 RequiredSignatures = 0;
    };

    struct FRegistrar
    {
        uint64 Guid = 0;
        bool bArena = false;
        TArray<FVendorOffer> Offers;
    } Registrar;

    struct FCharter
    {
        uint64 Guid = 0;
        uint64 SenderGuid = 0;
        uint64 OwnerGuid = 0;
        uint32 PetitionId = 0;
        FString Name;
        FString Body;
        uint32 TeamSize = 0;
        uint32 RequiredSignatures = 0;
        uint32 MaxSignatures = 0;
        TArray<uint64> Signatures;
        bool bOffer = false;
        bool bHasSignatures = false;
        bool bHasDetails = false;
        bool bSignPending = false;

        bool IsReady() const { return Guid && bHasDetails && bHasSignatures; }
    } Charter;

    struct FSignResult
    {
        uint64 Guid = 0;
        uint64 SignerGuid = 0;
        uint32 Code = 0;
        bool bLocalSigner = false;
    } SignResult;

    struct FTurnInResult
    {
        uint64 Guid = 0;
        uint32 Code = 0;
    } TurnInResult;

    uint64 DeclinerGuid = 0;
    uint64 OfferErrorGuid = 0;
    uint32 RegistrarRevision = 0;
    uint32 CharterRevision = 0;
    uint32 SignResultRevision = 0;
    uint32 DeclineRevision = 0;
    uint32 OfferErrorRevision = 0;
    uint32 TurnInResultRevision = 0;
};
