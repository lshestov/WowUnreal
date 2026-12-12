#include "WowWardenHandler.h"
#include "WowOpcodes.h"
#include "Crypto/OpenSSLIncludes.h"

DEFINE_LOG_CATEGORY_STATIC(LogWowWarden, Log, All);

void FWowWardenHandler::InitializeEncryption(const TArray<uint8>& SessionKey)
{
    bReady = false;
    if (SessionKey.Num() != 40)
    {
        UE_LOG(LogWowWarden, Warning, TEXT("Invalid realm session key length"));
        return;
    }

    // WardenWin::Init consumes two consecutive 16-byte segments from
    // SessionKeyGenerator<SHA1>. A block straddles the two directions.
    constexpr int32 Half = SHA_DIGEST_LENGTH;
    uint8 Input[3 * Half] = {};
    uint8 Blocks[2 * Half];
    SHA1(SessionKey.GetData(), Half, Input);
    SHA1(SessionKey.GetData() + Half, Half, Input + 2 * Half);
    SHA1(Input, sizeof(Input), Blocks);
    FMemory::Memcpy(Input + Half, Blocks, Half);
    SHA1(Input, sizeof(Input), Blocks + Half);
    Outgoing.Init(Blocks);
    Incoming.Init(Blocks + 16);
    OPENSSL_cleanse(Input, sizeof(Input));
    OPENSSL_cleanse(Blocks, sizeof(Blocks));
    bReady = true;
}

void FWowWardenHandler::HandleWardenData(const TArray<uint8>& Data)
{
    if (!bReady || Data.IsEmpty())
    {
        UE_LOG(LogWowWarden, Warning, TEXT("Warden requires an initialized stream and a nonempty message"));
        return;
    }

    TArray<uint8> Message = Data;
    Incoming.Process(Message.GetData(), Message.Num());

    // WardenModuleUse is a packed command, two 16-byte fields and a uint32 length.
    // Other commands require a loaded module. Never echo an unrecognized byte.
    constexpr uint8 ModuleUse = 0;
    constexpr int32 OfferLength = 1 + 16 + 16 + 4;
    if (Message[0] != ModuleUse)
    {
        UE_LOG(LogWowWarden, Warning, TEXT("Unexpected Warden command 0x%02X without an active module"), Message[0]);
        return;
    }
    if (Message.Num() != OfferLength ||
        !(Message[33] | Message[34] | Message[35] | Message[36]))
    {
        UE_LOG(LogWowWarden, Warning, TEXT("Malformed Warden module offer"));
        return;
    }
    if (!OnSendResponse.IsBound())
    {
        UE_LOG(LogWowWarden, Error, TEXT("Missing realm transport for Warden module failure"));
        return;
    }

    // This runtime cannot load the original Windows module. Report the failure
    // explicitly so the realm can apply its policy.
    constexpr uint8 ModuleFailed = 5;
    TArray<uint8> Response{ModuleFailed};
    Outgoing.Process(Response.GetData(), Response.Num());
    OnSendResponse.Execute(WowOpcode::CMSG_WARDEN_DATA, Response);
    UE_LOG(LogWowWarden, Display, TEXT("Native Warden module unsupported, reported MODULE_FAILED to realm"));
}

void FWowWardenHandler::FStream::Init(const uint8* Key)
{
    I = J = 0;
    for (int32 Index = 0; Index < 256; ++Index)
        State[Index] = static_cast<uint8>(Index);
    uint8 Offset = 0;
    for (int32 Index = 0; Index < 256; ++Index)
    {
        Offset = static_cast<uint8>(Offset + State[Index] + Key[Index % 16]);
        Swap(State[Index], State[Offset]);
    }
}

void FWowWardenHandler::FStream::Process(uint8* Data, int32 Length)
{
    for (int32 Index = 0; Index < Length; ++Index)
    {
        ++I;
        J = static_cast<uint8>(J + State[I]);
        Swap(State[I], State[J]);
        Data[Index] ^= State[static_cast<uint8>(State[I] + State[J])];
    }
}
