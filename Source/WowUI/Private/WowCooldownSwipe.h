#pragma once

#include "Widgets/SLeafWidget.h"

class SWowCooldownSwipe : public SLeafWidget
{
public:
    SLATE_BEGIN_ARGS(SWowCooldownSwipe) {} SLATE_END_ARGS()
    void Construct(const FArguments&);
    void SetInterval(double InStartTime, double InDuration);

    virtual FVector2D ComputeDesiredSize(float) const override { return FVector2D::ZeroVector; }
    virtual int32 OnPaint(const FPaintArgs& Args, const FGeometry& Geometry, const FSlateRect& CullingRect,
        FSlateWindowElementList& Elements, int32 Layer, const FWidgetStyle& Style, bool bParentEnabled) const override;

private:
    double StartTime = 0.0;
    double Duration = 0.0;
};
