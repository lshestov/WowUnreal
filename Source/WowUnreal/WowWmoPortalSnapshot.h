#pragma once

#include "CoreMinimal.h"

class APlayerController;
class FJsonObject;

TSharedPtr<FJsonObject> WowWmoPortalSnapshot(APlayerController& Controller, uint32 MapId, const FJsonObject& Step);
