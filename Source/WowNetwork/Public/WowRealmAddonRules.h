#pragma once
#include "CoreMinimal.h"

struct FPacketReader;

/** Realm-scoped loading restrictions for the client that reports no external addons. */
class WOWNETWORK_API FWowRealmAddonRules
{
public:
    void StartRealm();
    void Reset();
    uint32 GetMessageCount() const { return MessageCount; }
    bool IsAwaitingReply() const { return bAwaitingReply; }
    bool HasRestrictions() const { return !Rules.IsEmpty(); }
    bool IsBanned(const FString& Name, const FString& Version) const;

private:
    friend class FWowPacketHandler;
    bool Apply(FPacketReader& Reader);

    struct FRule
    {
        uint8 NameHash[16] = {};
        uint8 VersionHash[16] = {};
        uint32 ModifiedAt = 0;
        uint32 Flags = 0;
    };
    TMap<uint32, FRule> Rules;
    uint32 MessageCount = 0;
    bool bAwaitingReply = false;
};
