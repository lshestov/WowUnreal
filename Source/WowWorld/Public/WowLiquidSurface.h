#pragma once

#include "Formats/WmoTypes.h"

struct FWowLiquidSurface
{
    double Z = 0.0;
    uint32 Type = 0;
    bool bWmo = false;
    TOptional<FWmoFog> WmoFog;
    float WmoFogWeight = 0.0f;
};
