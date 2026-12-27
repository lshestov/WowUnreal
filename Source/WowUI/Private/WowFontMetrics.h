#pragma once

#include "CoreMinimal.h"

struct FSlateFontInfo;

// All sizes are in the local coordinate system of the owning FrameXML frame.
// Width measures the unwrapped display string, Height counts the wrapped lines.
struct FWowStringLayout
{
    FVector2D Size = FVector2D::ZeroVector;
    FString DisplayText;
    float PaintWidth = 0;
    float PaintScaleY = 1;
    int32 Lines = 0;
};

class FWowFontMetrics
{
public:
    FWowFontMetrics();
    ~FWowFontMetrics();

    bool RegisterFace(const FString& File, TArray<uint8> Bytes);

    TOptional<FWowStringLayout> Measure(const FSlateFontInfo& Font, const FString& Text, float Height,
        float PixelsPerUnit, float ShadowX, float Outline, float Spacing, FVector2D PixelBounds, bool bWrap, bool bNonSpaceWrap);

private:
    struct FCache;
    TUniquePtr<FCache> Cache;
};
