#pragma once

#include "CoreMinimal.h"

class FWowPacketHandler;
class UWowConnectionManager;

namespace WowPetDismiss
{
WOWNETWORK_API uint64 GetDismissiblePetGuid(const FWowPacketHandler& Packets);
WOWNETWORK_API void DismissPet(UWowConnectionManager& Connection);
}
