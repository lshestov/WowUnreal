#include "Net/WowWorldSocket.h"
#include "Net/WowPacketAudit.h"
#include "WowSocketAddress.h"
#include "WowSessionState.h"
#include "WowPacketHandler.h"
#include "Sockets.h"
#include "SocketSubsystem.h"
#include "HAL/RunnableThread.h"
#include "Async/Async.h"
#if !UE_BUILD_SHIPPING
#include "HAL/PlatformProcess.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#endif

#include "Crypto/OpenSSLIncludes.h"

DEFINE_LOG_CATEGORY_STATIC(LogWowWorld, Log, All);

// ── Opcodes ────────────────────────────────────────────────────────────────────
// Client -> Server
static constexpr uint16 CMSG_AUTH_SESSION   = 0x01ED;
static constexpr uint16 CMSG_CHAR_CREATE   = 0x0036;
static constexpr uint16 CMSG_CHAR_ENUM     = 0x0037;
static constexpr uint16 CMSG_CHAR_DELETE   = 0x0038;
static constexpr uint16 CMSG_PLAYER_LOGIN  = 0x003D;
static constexpr uint16 CMSG_PING          = 0x01DC;
static constexpr uint16 SMSG_PONG          = 0x01DD;

// Server -> Client
static constexpr uint16 SMSG_AUTH_CHALLENGE      = 0x01EC;
static constexpr uint16 SMSG_AUTH_RESPONSE       = 0x01EE;
static constexpr uint16 SMSG_CHAR_CREATE         = 0x003A;
static constexpr uint16 SMSG_CHAR_ENUM           = 0x003B;
static constexpr uint16 SMSG_CHAR_DELETE         = 0x003C;
static constexpr uint16 SMSG_WARDEN_DATA         = 0x02E6;

// Auth result codes
static constexpr uint8 AUTH_OK = 0x0C;
static constexpr uint32 CreatureQueryMissingMask = 0x80000000u;
static const FTimespan SocketPollInterval = FTimespan::FromMilliseconds(10);
static constexpr double SocketProgressTimeout = 30.0;
static constexpr double SocketIdleTimeout = 30.0;

// ── Construction / Destruction ─────────────────────────────────────────────────

FWowWorldSocket::FWowWorldSocket()
{
}

FWowWorldSocket::~FWowWorldSocket()
{
    Disconnect();
}

void FWowWorldSocket::DispatchToGameThread(TFunction<void(FWowWorldSocket&)> Callback)
{
    const TWeakPtr<FWowWorldSocket, ESPMode::ThreadSafe> WeakSocket = CallbackOwner;
    const uint64 Generation = CallbackGeneration.Load();
    AsyncTask(ENamedThreads::GameThread, [WeakSocket, Generation, Callback = MoveTemp(Callback)]()
    {
        // Renderer shutdown can pump queued tasks after the connection is gone.
        // A queued packet must never dereference a destroyed socket or manager.
        const auto PinnedSocket = WeakSocket.Pin();
        if (PinnedSocket && PinnedSocket->CallbackGeneration.Load() == Generation)
            Callback(*PinnedSocket);
    });
}

// ── Connect / Disconnect ───────────────────────────────────────────────────────

bool FWowWorldSocket::Connect(const FString& Host, int32 Port, const FString& InAccountName, const TArray<uint8>& InSessionKey, uint32 InRealmId)
{
    Disconnect();
    // Cache before starting the worker: obtaining AsShared during destruction
    // could itself fail while a final received packet is being queued.
    CallbackOwner = AsShared();
    AccountName = InAccountName.ToUpper();
    SessionKey  = InSessionKey;
    RealmId = InRealmId;

    ISocketSubsystem* SocketSub = ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM);
    if (!SocketSub)
    {
        UE_LOG(LogWowWorld, Error, TEXT("Failed to get socket subsystem"));
        return false;
    }

    Socket = SocketSub->CreateSocket(NAME_Stream, TEXT("WowWorld"), false);
    if (!Socket)
    {
        UE_LOG(LogWowWorld, Error, TEXT("Failed to create socket"));
        return false;
    }

    const TSharedPtr<FInternetAddr> Addr = WowSocketAddress::Resolve(*SocketSub, Host, Port);
    if (!Addr)
    {
        UE_LOG(LogWowWorld, Error, TEXT("Failed to resolve host: %s"), *Host);
        SocketSub->DestroySocket(Socket);
        Socket = nullptr;
        return false;
    }

    if (!Socket->Connect(*Addr) || !Socket->SetNonBlocking(true))
    {
        UE_LOG(LogWowWorld, Error, TEXT("Failed to connect to %s:%d"), *Host, Port);
        SocketSub->DestroySocket(Socket);
        Socket = nullptr;
        return false;
    }

    Crypt = FWowAuthCrypt();
    bRunning   = true;
    bEncrypted = false;
    Thread = FRunnableThread::Create(this, TEXT("WowWorldSocket"), 0, TPri_Normal);
    if (!Thread)
    {
        Disconnect();
        return false;
    }

    UE_LOG(LogWowWorld, Log, TEXT("Connected to world server %s:%d"), *Host, Port);
    return true;
}

void FWowWorldSocket::Disconnect()
{
    Stop();
    // The worker is the sole reader/writer. Nonblocking I/O and bounded waits
    // let it observe Stop before the game thread frees the underlying socket.
    if (Thread)
    {
        Thread->WaitForCompletion();
        delete Thread;
        Thread = nullptr;
    }
    ++CallbackGeneration;
    if (Socket)
    {
        Socket->Close();
        ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM)->DestroySocket(Socket);
        Socket = nullptr;
    }
    SendQueue.Empty();
#if !UE_BUILD_SHIPPING
    ExpectedVaultMoveForInterruption.Reset();
#endif
    ResetCreatureQueries();
}

#if !UE_BUILD_SHIPPING
bool FWowWorldSocket::InterruptLocalWorldForProbe(const TArray<uint8>* ExpectedVaultMove, uint16 VaultOpcode)
{
    if (!Socket || !bRunning) return false;
    const auto Peer = ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM)->CreateInternetAddr();
    if (!Socket->GetPeerAddress(*Peer)) return false;
    uint32 Ip = 0;
    Peer->GetIp(Ip);
    if (Ip != 0x7f000001u || Peer->GetPort() != 8085) return false;
    if (!ExpectedVaultMove) return Socket->Shutdown(ESocketShutdownMode::Write);
    if (!IsInGameThread() || ExpectedVaultMove->IsEmpty() || !ExpectedVaultMoveForInterruption.IsEmpty()) return false;
    ExpectedVaultMoveForInterruption = *ExpectedVaultMove;
    ExpectedVaultOpcodeForInterruption = VaultOpcode;
    return true;
}
#endif

// ── FRunnable ──────────────────────────────────────────────────────────────────

bool FWowWorldSocket::Init()
{
    return true;
}

uint32 FWowWorldSocket::Run()
{
    double NextIdleAction = 0.0;
    bool bAwaitingTraffic = false;
    uint32 PingSequence = 0;

    while (bRunning)
    {
        // ── Flush outgoing send queue ──────────────────────────────────────
        {
            FQueuedPacket Queued;
            while (bRunning && SendQueue.Dequeue(Queued))
            {
#if !UE_BUILD_SHIPPING
                // This flag is only armed for a matched operation in the loopback guild fixture.
                if (Queued.bInterruptAfterSend && FParse::Param(FCommandLine::Get(), TEXT("WowQaDropVaultBeforeSend")))
                    return FailTransport(TEXT("guild bank probe interrupted before send"));
#endif
                if (!SendFrame(Queued))
                    return FailTransport(TEXT("send failed"));
#if !UE_BUILD_SHIPPING
                if (Queued.bInterruptAfterSend)
                {
                    // Give the isolated realm time to commit while this worker consumes no reply.
                    // Only the loopback vault fixture can enqueue a packet with this flag.
                    if (FParse::Param(FCommandLine::Get(), TEXT("WowQaHoldVaultRead")))
                        FPlatformProcess::Sleep(0.35f);
                    // Finish the write on the network worker before giving up the receive side.
                    if (!Socket->Shutdown(ESocketShutdownMode::Write))
                        return FailTransport(TEXT("could not interrupt the guild bank probe socket"));
                    return FailTransport(TEXT("guild bank probe interrupted after send"));
                }
#endif
            }
        }

        // A TCP FIN is readable even when the receive buffer is empty.
        if (!bRunning) break;
        if (!Socket->Wait(ESocketWaitConditions::WaitForRead, SocketPollInterval))
        {
            if (NextIdleAction == 0.0 || IdleClock() < NextIdleAction) continue;
            if (bAwaitingTraffic) return FailTransport(TEXT("no incoming traffic after CMSG_PING"));

            // Sequence followed by latency in milliseconds, which this client does not measure.
            const uint32 Body[] = {++PingSequence, 0};
            FQueuedPacket Probe = BuildPacket(CMSG_PING, reinterpret_cast<const uint8*>(Body), sizeof(Body));
            // Send from the worker without adding a producer to the game thread's send queue.
            if (!SendFrame(Probe)) return FailTransport(TEXT("could not send CMSG_PING"));
            bAwaitingTraffic = true;
            NextIdleAction = IdleClock() + SocketIdleTimeout;
            continue;
        }

        // ── Read packet header ─────────────────────────────────────────────
        if (!bEncrypted)
        {
            // Before encryption is initialised the ONLY packet we expect is
            // SMSG_AUTH_CHALLENGE which has an *unencrypted* server header:
            //   2 bytes size (big-endian) + 2 bytes opcode (little-endian)
            uint8 Header[4];
            if (!RecvExact(Header, 4))
                return FailTransport(TEXT("could not read unencrypted header"));

            uint16 Size   = (uint16(Header[0]) << 8) | Header[1];
            uint16 Opcode = Header[2] | (uint16(Header[3]) << 8);

            // Size includes the 2-byte opcode but not the size field itself
            int32 PayloadLen = Size - 2;
            TArray<uint8> Payload;
            if (PayloadLen > 0)
            {
                Payload.SetNumUninitialized(PayloadLen);
                if (!RecvExact(Payload.GetData(), PayloadLen))
                    return FailTransport(TEXT("could not read unencrypted payload"));
            }

            WowPacketAudit::World(WowPacketAudit::EDirection::Rx, Opcode, Payload.Num());
            UE_LOG(LogWowWorld, Log, TEXT("Recv unencrypted opcode=0x%04X size=%d"), Opcode, Size);

            if (Opcode == SMSG_AUTH_CHALLENGE)
            {
                HandleAuthChallenge(Payload);
            }
            else
            {
                UE_LOG(LogWowWorld, Warning, TEXT("Unexpected unencrypted opcode: 0x%04X"), Opcode);
            }
        }
        else
        {
            // ── Encrypted server header ────────────────────────────────────
            // Normal: 4 bytes (2 size + 2 opcode)
            // Large:  5 bytes (3 size + 2 opcode) if high bit of first byte set
            uint8 Header[5];
            if (!RecvExact(Header, 4))
                return FailTransport(TEXT("could not read encrypted header"));

            Crypt.DecryptRecv(Header, 4);

            uint32 Size;
            uint16 Opcode;

            if (Header[0] & 0x80)
            {
                // Large packet -- need one more header byte
                if (!RecvExact(Header + 4, 1))
                    return FailTransport(TEXT("could not read large header byte"));
                Crypt.DecryptRecv(Header + 4, 1);

                // 3-byte big-endian size (mask out high bit)
                Size = (uint32(Header[0] & 0x7F) << 16) | (uint32(Header[1]) << 8) | uint32(Header[2]);
                Opcode = Header[3] | (uint16(Header[4]) << 8);
            }
            else
            {
                Size   = (uint16(Header[0]) << 8) | Header[1];
                Opcode = Header[2] | (uint16(Header[3]) << 8);
            }

            int32 PayloadLen = Size - 2; // size includes opcode (2 bytes) but not size field
            TArray<uint8> Payload;
            if (PayloadLen > 0)
            {
                Payload.SetNumUninitialized(PayloadLen);
                if (!RecvExact(Payload.GetData(), PayloadLen))
                    return FailTransport(TEXT("could not read encrypted payload"));
            }

            WowPacketAudit::World(WowPacketAudit::EDirection::Rx, Opcode, Payload.Num(), Payload.GetData());
            // RecvExact bounds a stalled partial frame separately. Consume the
            // realm's echoed sequence here so it never reaches gameplay dispatch.
            const double ReceivedAt = IdleClock();
            if (Opcode == SMSG_PONG)
            {
                uint32 Echo = 0;
                if (!bAwaitingTraffic || Payload.Num() != sizeof(Echo)) continue;
                FMemory::Memcpy(&Echo, Payload.GetData(), sizeof(Echo));
                if (Echo != PingSequence) continue;
            }
            if (NextIdleAction != 0.0)
            {
                bAwaitingTraffic = false;
                NextIdleAction = ReceivedAt + SocketIdleTimeout;
            }

            switch (Opcode)
            {
            case SMSG_PONG:
                break;
            case SMSG_AUTH_RESPONSE:
                if (HandleAuthResponse(Payload)) NextIdleAction = ReceivedAt + SocketIdleTimeout;
                break;
            case SMSG_CHAR_ENUM:
                HandleCharEnum(Payload);
                break;
            case SMSG_CHAR_CREATE:
            case SMSG_CHAR_DELETE:
            {
                // Result code is single byte: 0x2F = CHAR_CREATE_SUCCESS, etc.
                uint8 Result = Payload.Num() > 0 ? Payload[0] : 0xFF;
                UE_LOG(LogWowWorld, Log, TEXT("Received %s result: 0x%02X"),
                    Opcode == SMSG_CHAR_CREATE ? TEXT("SMSG_CHAR_CREATE") : TEXT("SMSG_CHAR_DELETE"), Result);
                // Forward to game thread for UI handling
                DispatchToGameThread([Opcode, Payload](FWowWorldSocket& Self)
                {
                    Self.OnPacket.ExecuteIfBound(Opcode, Payload);
                });
                break;
            }
            default:
                UE_LOG(LogWowWorld, Verbose, TEXT("Recv opcode=0x%04X size=%d"), Opcode, Size);
                DispatchToGameThread([Opcode, Payload](FWowWorldSocket& Self)
                {
                    Self.OnPacket.ExecuteIfBound(Opcode, Payload);
                });
                break;
            }
        }
    }

    return 0;
}

void FWowWorldSocket::Stop()
{
    bRunning = false;
}

double FWowWorldSocket::IdleClock() const
{
    const double Now = FPlatformTime::Seconds();
#if WITH_DEV_AUTOMATION_TESTS
    return Now + IdleClockOffsetSeconds.Load();
#else
    return Now;
#endif
}

uint32 FWowWorldSocket::FailTransport(const TCHAR* Reason)
{
    if (!bRunning.Exchange(false)) return 0;
    UE_LOG(LogWowWorld, Log, TEXT("World connection lost: %s"), Reason);
    DispatchToGameThread([](FWowWorldSocket& Self) { Self.OnConnectionLost.ExecuteIfBound(Self); });
    return 1;
}

// ── Auth Challenge Handler ─────────────────────────────────────────────────────
// Server sends: uint32(1) + uint8[4] serverSeed + uint8[16] seed1 + uint8[16] seed2

void FWowWorldSocket::HandleAuthChallenge(const TArray<uint8>& Data)
{
    if (Data.Num() < 4 + 4 + 16 + 16)
    {
        UE_LOG(LogWowWorld, Error, TEXT("AUTH_CHALLENGE too short: %d bytes"), Data.Num());
        DispatchToGameThread([](FWowWorldSocket& Self) { Self.OnAuthResult.ExecuteIfBound(false); });
        bRunning = false;
        return;
    }

    // Skip uint32 "one" at offset 0
    // Server seed is 4 bytes at offset 4
    uint8 ServerSeed[4];
    FMemory::Memcpy(ServerSeed, Data.GetData() + 4, 4);

    // Generate client seed (random 4 bytes)
    uint8 ClientSeed[4];
    for (int32 i = 0; i < 4; ++i)
    {
        ClientSeed[i] = static_cast<uint8>(FMath::Rand() & 0xFF);
    }

    // ── Compute digest ─────────────────────────────────────────────────────
    // SHA1(accountName + {0,0,0,0} + clientSeed_LE + serverSeed_LE + sessionKey)
    FTCHARToUTF8 AccountUtf8(*AccountName);
    const uint8* AccountBytes = reinterpret_cast<const uint8*>(AccountUtf8.Get());
    int32 AccountLen = AccountUtf8.Length();

    uint8 ZeroBytes[4] = {0, 0, 0, 0};

    SHA_CTX Sha;
    SHA1_Init(&Sha);
    SHA1_Update(&Sha, AccountBytes, AccountLen);
    SHA1_Update(&Sha, ZeroBytes, 4);
    SHA1_Update(&Sha, ClientSeed, 4);
    SHA1_Update(&Sha, ServerSeed, 4);
    SHA1_Update(&Sha, SessionKey.GetData(), SessionKey.Num());

    uint8 Digest[20];
    SHA1_Final(Digest, &Sha);

    // ── Build CMSG_AUTH_SESSION payload ─────────────────────────────────────
    TArray<uint8> Payload;
    Payload.Reserve(256);

    // uint32 build = 12340
    uint32 Build = 12340;
    Payload.Append(reinterpret_cast<const uint8*>(&Build), 4);

    // uint32 loginServerId = 0
    uint32 LoginServerId = 0;
    Payload.Append(reinterpret_cast<const uint8*>(&LoginServerId), 4);

    // string accountName (null-terminated)
    Payload.Append(AccountBytes, AccountLen);
    Payload.Add(0);

    // uint32 loginServerType = 0
    uint32 LoginServerType = 0;
    Payload.Append(reinterpret_cast<const uint8*>(&LoginServerType), 4);

    // uint32 clientSeed
    Payload.Append(ClientSeed, 4);

    // uint32 regionId = 0
    uint32 RegionId = 0;
    Payload.Append(reinterpret_cast<const uint8*>(&RegionId), 4);

    // uint32 battleGroupId = 0
    uint32 BattleGroupId = 0;
    Payload.Append(reinterpret_cast<const uint8*>(&BattleGroupId), 4);

    // uint32 realmId
    Payload.Append(reinterpret_cast<const uint8*>(&RealmId), 4);

    // uint64 dosResponse = 0
    uint64 DosResponse = 0;
    Payload.Append(reinterpret_cast<const uint8*>(&DosResponse), 8);

    // uint8 digest[20]
    Payload.Append(Digest, 20);

    // Addon info: a minimal zlib-compressed addon block.
    // The server reads a uint32 decompressed size, then compressed data.
    // Simplest valid addon data: decompressed size = 4, data = uint32(0) meaning 0 addons.
    // Compress {0x00,0x00,0x00,0x00} with zlib:
    // We'll just send decompressed_size=0 to indicate no addon data.
    uint32 AddonDecompressedSize = 0;
    Payload.Append(reinterpret_cast<const uint8*>(&AddonDecompressedSize), 4);

    // ── Send as unencrypted client packet ──────────────────────────────────
    // Client packet header: 2 bytes size (big-endian) + 4 bytes opcode (little-endian)
    // Size = payload length + 4 (opcode size)
    uint16 PacketSize = static_cast<uint16>(Payload.Num() + 4);

    TArray<uint8> Packet;
    Packet.Reserve(2 + 4 + Payload.Num());

    // Size (big-endian)
    Packet.Add(static_cast<uint8>((PacketSize >> 8) & 0xFF));
    Packet.Add(static_cast<uint8>(PacketSize & 0xFF));

    // Opcode (little-endian, 4 bytes)
    uint32 OpcodeLE = CMSG_AUTH_SESSION;
    Packet.Append(reinterpret_cast<const uint8*>(&OpcodeLE), 4);

    // Payload
    Packet.Append(Payload);

    if (!SendRawBytes(Packet.GetData(), Packet.Num()))
    {
        FailTransport(TEXT("could not send CMSG_AUTH_SESSION"));
        return;
    }

    WowPacketAudit::World(WowPacketAudit::EDirection::Tx, CMSG_AUTH_SESSION, Payload.Num());
    UE_LOG(LogWowWorld, Log, TEXT("Sent CMSG_AUTH_SESSION for account: %s realm=%u (payload %d bytes)"), *AccountName, RealmId, Payload.Num());

    // Initialise encryption AFTER sending AUTH_SESSION (the response will be encrypted)
    Crypt.Init(SessionKey);
    bEncrypted = true;

    UE_LOG(LogWowWorld, Log, TEXT("Encryption initialised"));
}

// ── Auth Response Handler ──────────────────────────────────────────────────────

bool FWowWorldSocket::HandleAuthResponse(const TArray<uint8>& Data)
{
    if (Data.Num() < 1)
    {
        UE_LOG(LogWowWorld, Error, TEXT("AUTH_RESPONSE too short"));
        DispatchToGameThread([](FWowWorldSocket& Self) { Self.OnAuthResult.ExecuteIfBound(false); });
        bRunning = false;
        return false;
    }

    uint8 Result = Data[0];

    if (Result == AUTH_OK)
    {
        UE_LOG(LogWowWorld, Log, TEXT("World authentication successful (AUTH_OK)"));
        DispatchToGameThread([](FWowWorldSocket& Self) { Self.OnAuthResult.ExecuteIfBound(true); });
        return true;
    }

    UE_LOG(LogWowWorld, Error, TEXT("World authentication failed: result=0x%02X"), Result);
    bRunning = false;
    DispatchToGameThread([](FWowWorldSocket& Self) { Self.OnAuthResult.ExecuteIfBound(false); });
    return false;
}

// ── Character Enum Handler ─────────────────────────────────────────────────────

bool FWowWorldSocket::DecodeCharacterList(const TArray<uint8>& Body, TArray<FWowCharacterInfo>& Characters)
{
    FPacketReader Reader(Body);
    if (!Reader.CanRead(1)) return false;
    const uint8 Count=Reader.ReadU8();
    TArray<FWowCharacterInfo> Roster;
    Roster.Reserve(Count);
    for (int32 Row=0; Row<Count; ++Row)
    {
        if (!Reader.CanRead(9)) return false;
        auto& C=Roster.AddDefaulted_GetRef();
        C.Guid=Reader.ReadU64();
        C.Name=Reader.ReadCString();
        if (!C.Guid || C.Name.IsEmpty() || !Reader.CanRead(261)) return false;
        C.Race=Reader.ReadU8(); C.Class=Reader.ReadU8(); C.Gender=Reader.ReadU8();
        C.Skin=Reader.ReadU8(); C.Face=Reader.ReadU8(); C.HairStyle=Reader.ReadU8();
        C.HairColor=Reader.ReadU8(); C.FacialHair=Reader.ReadU8(); C.Level=Reader.ReadU8();
        C.ZoneId=Reader.ReadU32(); C.MapId=Reader.ReadU32();
        C.Position={Reader.ReadFloat(),Reader.ReadFloat(),Reader.ReadFloat()};
        if (C.Position.ContainsNaN()) return false;
        C.GuildId=Reader.ReadU32(); C.CharacterFlags=Reader.ReadU32(); C.CustomizationFlags=Reader.ReadU32();
        C.FirstLogin=Reader.ReadU8()!=0;
        C.PetDisplayId=Reader.ReadU32(); C.PetLevel=Reader.ReadU32(); C.PetFamily=Reader.ReadU32();
        C.Equipment.Reserve(23);
        for (int32 Slot=0; Slot<23; ++Slot)
        {
            auto& Item=C.Equipment.AddDefaulted_GetRef();
            Item.Slot=Slot;
            Item.DisplayId=Reader.ReadU32();
            Item.InventoryType=Reader.ReadU8();
            Item.EnchantAuraId=Reader.ReadU32();
        }
    }
    if (Reader.Remaining()) return false;
    Characters=MoveTemp(Roster);
    return true;
}

void FWowWorldSocket::HandleCharEnum(const TArray<uint8>& Data)
{
    TArray<FWowCharacterInfo> Characters;
    if (!DecodeCharacterList(Data,Characters)) return;
    UE_LOG(LogWowWorld, Log, TEXT("Received %d characters"), Characters.Num());
    DispatchToGameThread([Characters=MoveTemp(Characters)](FWowWorldSocket& Self)
    {
        Self.OnCharacterList.ExecuteIfBound(Characters);
    });
}

// ── Send Helpers ───────────────────────────────────────────────────────────────

void FWowWorldSocket::SendCharEnum()
{
    UE_LOG(LogWowWorld, Log, TEXT("Sending CMSG_CHAR_ENUM"));
    SendPacket(CMSG_CHAR_ENUM);
}

void FWowWorldSocket::SendCharCreate(const FString& Name, uint8 Race, uint8 Class, uint8 Gender,
    uint8 Skin, uint8 Face, uint8 HairStyle, uint8 HairColor, uint8 FacialHair)
{
    // CMSG_CHAR_CREATE: name (null-terminated) + 9 bytes appearance
    FTCHARToUTF8 Utf8Name(*Name);
    int32 NameLen = Utf8Name.Length() + 1; // include null terminator

    TArray<uint8> Data;
    Data.SetNumZeroed(NameLen + 9);
    FMemory::Memcpy(Data.GetData(), Utf8Name.Get(), NameLen);
    Data[NameLen + 0] = Race;
    Data[NameLen + 1] = Class;
    Data[NameLen + 2] = Gender;
    Data[NameLen + 3] = Skin;
    Data[NameLen + 4] = Face;
    Data[NameLen + 5] = HairStyle;
    Data[NameLen + 6] = HairColor;
    Data[NameLen + 7] = FacialHair;
    Data[NameLen + 8] = 0; // OutfitId

    UE_LOG(LogWowWorld, Log, TEXT("Sending CMSG_CHAR_CREATE: %s (Race=%d Class=%d Gender=%d)"), *Name, Race, Class, Gender);
    SendPacket(CMSG_CHAR_CREATE, Data);
}

void FWowWorldSocket::SendCharDelete(uint64 Guid)
{
    TArray<uint8> Data;
    Data.SetNumUninitialized(8);
    FMemory::Memcpy(Data.GetData(), &Guid, 8);

    UE_LOG(LogWowWorld, Log, TEXT("Sending CMSG_CHAR_DELETE for GUID %llu"), Guid);
    SendPacket(CMSG_CHAR_DELETE, Data);
}

void FWowWorldSocket::SendPlayerLogin(uint64 Guid)
{
    TArray<uint8> Data;
    Data.SetNumUninitialized(8);
    FMemory::Memcpy(Data.GetData(), &Guid, 8);

    UE_LOG(LogWowWorld, Log, TEXT("Sending CMSG_PLAYER_LOGIN for GUID %llu"), Guid);
    SendPacket(CMSG_PLAYER_LOGIN, Data);
}

bool FWowWorldSocket::BeginCreatureQuery(uint32 Entry, double Now)
{
    if (!Entry || (Entry & CreatureQueryMissingMask) || MissingCreatureTemplates.Contains(Entry)) return false;
    if (const double* Deadline = PendingCreatureQueries.Find(Entry))
    {
        if (Now < *Deadline) return false;
        UE_LOG(LogWowWorld, Warning, TEXT("Creature query timed out for Entry=%u. Retrying."), Entry);
    }
    PendingCreatureQueries.Add(Entry, Now + 15.0);
    return true;
}

void FWowWorldSocket::ObserveCreatureQueryResponse(const TArray<uint8>& Data, const FWowPacketHandler& Handler)
{
    FPacketReader Reader(Data);
    if (!Reader.CanRead(4)) return;
    const uint32 WireEntry = Reader.ReadU32();
    if (WireEntry & CreatureQueryMissingMask)
    {
        const uint32 Entry = WireEntry & ~CreatureQueryMissingMask;
        if (!Reader.Remaining() && PendingCreatureQueries.Remove(Entry))
        {
            MissingCreatureTemplates.Add(Entry);
            UE_LOG(LogWowWorld, Warning, TEXT("CREATURE_QUERY_RESPONSE: Entry=%u not found"), Entry);
        }
    }
    else if (Handler.CreatureQueryDetails.Contains(WireEntry))
    {
        PendingCreatureQueries.Remove(WireEntry);
        MissingCreatureTemplates.Remove(WireEntry);
    }
}

void FWowWorldSocket::ResetCreatureQueries()
{
    PendingCreatureQueries.Reset();
    MissingCreatureTemplates.Reset();
}

void FWowWorldSocket::SendPacket(uint32 Opcode, const TArray<uint8>& Data)
{
    FQueuedPacket Packet = BuildPacket(Opcode, Data.GetData(), Data.Num());
#if !UE_BUILD_SHIPPING
    if (IsInGameThread() && !ExpectedVaultMoveForInterruption.IsEmpty() && Opcode == ExpectedVaultOpcodeForInterruption)
    {
        Packet.bInterruptAfterSend = Data == ExpectedVaultMoveForInterruption;
        ExpectedVaultMoveForInterruption.Reset();
    }
#endif
    SendQueue.Enqueue(MoveTemp(Packet));
}

FWowWorldSocket::FQueuedPacket FWowWorldSocket::BuildPacket(uint32 Opcode, const uint8* Data, int32 DataSize)
{
    // Client packet header: 2 bytes size (big-endian) + 4 bytes opcode (little-endian)
    // Size = payload + 4 (opcode)
    uint16 PacketSize = static_cast<uint16>(DataSize + 4);

    TArray<uint8> Packet;
    Packet.SetNumUninitialized(2 + 4 + DataSize);

    // Size (big-endian)
    Packet[0] = static_cast<uint8>((PacketSize >> 8) & 0xFF);
    Packet[1] = static_cast<uint8>(PacketSize & 0xFF);

    // Opcode (little-endian, 4 bytes)
    FMemory::Memcpy(Packet.GetData() + 2, &Opcode, 4);

    // Payload
    if (DataSize > 0)
    {
        FMemory::Memcpy(Packet.GetData() + 6, Data, DataSize);
    }

    return {Opcode, MoveTemp(Packet)};
}

bool FWowWorldSocket::SendFrame(FQueuedPacket& Packet)
{
    if (bEncrypted) Crypt.EncryptSend(Packet.Frame.GetData(), 6);
    if (!SendRawBytes(Packet.Frame.GetData(), Packet.Frame.Num())) return false;
    WowPacketAudit::World(WowPacketAudit::EDirection::Tx, Packet.Opcode, Packet.Frame.Num() - 6, Packet.Frame.GetData() + 6);
    return true;
}

// ── Raw I/O ────────────────────────────────────────────────────────────────────

bool FWowWorldSocket::SendRawBytes(const uint8* Data, int32 Len)
{
    int32 TotalSent = 0;
    double LastProgress = FPlatformTime::Seconds();
    ISocketSubsystem* Sockets = ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM);
    while (TotalSent < Len && bRunning)
    {
        int32 Sent = 0;
        if (!Socket->Send(Data + TotalSent, Len - TotalSent, Sent))
        {
            if (Sockets->GetLastErrorCode() != SE_EWOULDBLOCK ||
                FPlatformTime::Seconds() - LastProgress >= SocketProgressTimeout) return false;
            Socket->Wait(ESocketWaitConditions::WaitForWrite, SocketPollInterval);
            continue;
        }
        if (Sent <= 0) return false;
        TotalSent += Sent;
        LastProgress = FPlatformTime::Seconds();
    }
    return TotalSent == Len;
}

bool FWowWorldSocket::RecvExact(uint8* Buffer, int32 Len)
{
    int32 TotalRead = 0;
    double LastProgress = FPlatformTime::Seconds();

    while (TotalRead < Len && bRunning)
    {
        if (!Socket->Wait(ESocketWaitConditions::WaitForRead, SocketPollInterval))
        {
            if (FPlatformTime::Seconds() - LastProgress >= SocketProgressTimeout) return false;
            continue;
        }
        int32 BytesRead = 0;
        if (!Socket->Recv(Buffer + TotalRead, Len - TotalRead, BytesRead) || BytesRead <= 0) return false;
        TotalRead += BytesRead;
        LastProgress = FPlatformTime::Seconds();
    }
    return TotalRead == Len;
}
