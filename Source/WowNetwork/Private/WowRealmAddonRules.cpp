#include "WowRealmAddonRules.h"
#include "WowPacketHandler.h"
#include "Misc/SecureHash.h"

namespace
{
void HashAddonLabel(const FString& Text, uint8 (&Digest)[16])
{
    const FTCHARToUTF8 Bytes(*Text);
    FMD5 Md5;
    Md5.Update(reinterpret_cast<const uint8*>(Bytes.Get()), uint64(Bytes.Length()));
    Md5.Final(Digest);
}
}

void FWowRealmAddonRules::StartRealm()
{
    Reset();
    bAwaitingReply = true;
}

void FWowRealmAddonRules::Reset()
{
    Rules.Reset();
    MessageCount = 0;
    bAwaitingReply = false;
}

bool FWowRealmAddonRules::IsBanned(const FString& Name, const FString& Version) const
{
    if (Rules.IsEmpty()) return false;

    uint8 NameHash[16], VersionHash[16], AnyVersion[16];
    HashAddonLabel(Name, NameHash);
    HashAddonLabel(Version, VersionHash);
    HashAddonLabel(FString(), AnyVersion);
    for (const auto& Pair : Rules)
    {
        const FRule& Rule = Pair.Value;
        if ((Rule.Flags & 1) && !FMemory::Memcmp(Rule.NameHash, NameHash, sizeof(NameHash))
            && (!FMemory::Memcmp(Rule.VersionHash, AnyVersion, sizeof(AnyVersion))
                || !FMemory::Memcmp(Rule.VersionHash, VersionHash, sizeof(VersionHash)))) return true;
    }
    return false;
}

bool FWowRealmAddonRules::Apply(FPacketReader& Reader)
{
    constexpr int32 RuleSize = 44;
    if (!Reader.CanRead(4)) return false;
    const uint32 Count = Reader.ReadU32();
    // With no addons declared there are no per-addon responses. The count and
    // fixed-size records are the entire body, so validate it before changing policy.
    if (Reader.Remaining() % RuleSize || uint32(Reader.Remaining() / RuleSize) != Count) return false;

    for (uint32 Index = 0; Index < Count; ++Index)
    {
        const uint32 Id = Reader.ReadU32();
        FRule Incoming;
        FMemory::Memcpy(Incoming.NameHash, Reader.Data + Reader.Pos, sizeof(Incoming.NameHash));
        Reader.Skip(sizeof(Incoming.NameHash));
        FMemory::Memcpy(Incoming.VersionHash, Reader.Data + Reader.Pos, sizeof(Incoming.VersionHash));
        Reader.Skip(sizeof(Incoming.VersionHash));
        Incoming.ModifiedAt = Reader.ReadU32();
        Incoming.Flags = Reader.ReadU32();
        if (!Id) continue;
        const FRule* Prior = Rules.Find(Id);
        if (!Prior || Prior->ModifiedAt <= Incoming.ModifiedAt) Rules.Add(Id, Incoming);
    }
    bAwaitingReply = false;
    ++MessageCount;
    return true;
}

