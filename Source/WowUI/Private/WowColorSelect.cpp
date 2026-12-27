#include "WowFrameManager.h"
#include "WowEventSystem.h"
#include "Components/Image.h"
#include "Engine/Texture2D.h"
#include "TextureResource.h"

namespace
{
constexpr int32 WheelSize = 128;
constexpr float WheelRadius = WheelSize * .5f;

FLinearColor WheelHsv(float X, float Y, float Value)
{
    return FLinearColor(FMath::RadiansToDegrees(FMath::Atan2(Y, X)) + 180.f,
        FMath::Min(1.f, FMath::Sqrt(X * X + Y * Y)), Value);
}

UTexture2D* CreatePickerTexture(int32 Width, int32 Height, const TArray<FColor>& Pixels)
{
    // Fill the mip and finalize the sampler before publishing the resource.
    auto* Texture = UTexture2D::CreateTransient(Width, Height, PF_B8G8R8A8);
    if (Texture)
    {
        Texture->SRGB = true;
        Texture->NeverStream = true;
        Texture->Filter = TF_Bilinear;

        auto& Bulk = Texture->GetPlatformData()->Mips[0].BulkData;
        void* Destination = Bulk.Lock(LOCK_READ_WRITE);
        FMemory::Memcpy(Destination, Pixels.GetData(), SIZE_T(Pixels.Num()) * sizeof(FColor));
        Bulk.Unlock();

        Texture->UpdateResource();
    }
    return Texture;
}

UTexture2D* MakeColorWheel()
{
    TArray<FColor> Pixels;
    Pixels.Reserve(WheelSize * WheelSize);
    for (int32 Row = 0; Row < WheelSize; ++Row)
    {
        const float Y = (WheelRadius - 1.f - Row) / WheelRadius;
        for (int32 Column = 0; Column < WheelSize; ++Column)
        {
            const float X = (Column - WheelRadius) / WheelRadius;
            Pixels.Add(X * X + Y * Y <= 1.f ? WheelHsv(X, Y, 1.f).HSVToLinearRGB().ToFColor(false)
                : FColor(0, 0, 0, 0));
        }
    }
    return CreatePickerTexture(WheelSize, WheelSize, Pixels);
}

UTexture2D* MakeValueRamp()
{
    TArray<FColor> Pixels;
    Pixels.Reserve(256);
    for (int32 Value = 255; Value >= 0; --Value)
        Pixels.Add(FColor(Value, Value, Value, 255));
    return CreatePickerTexture(1, Pixels.Num(), Pixels);
}
}

void FWowFrameManager::RegisterColorSelectRegion(int64 Handle, EWowColorSelectPart Part, const FString& Name, UImage& Image, float Opacity)
{
    auto& Regions = ColorSelectors.FindOrAdd(Handle).Regions;
    if (const auto* PreviousName = Regions.Find(Part))
        if (auto* Previous = GetNamedTexture(*PreviousName); Previous && Previous != &Image)
            Previous->SetVisibility(ESlateVisibility::Collapsed);
    Regions.Add(Part, Name);

    UTexture2D* Art = nullptr;
    if (Part == EWowColorSelectPart::Wheel)
    {
        if (!ColorWheelArt.IsValid()) ColorWheelArt = MakeColorWheel();
        Art = ColorWheelArt.Get();
    }
    else if (Part == EWowColorSelectPart::Value)
    {
        if (!ColorValueArt.IsValid()) ColorValueArt = MakeValueRamp();
        Art = ColorValueArt.Get();
    }
    if (Art)
    {
        FSlateBrush Brush;
        Brush.SetResourceObject(Art);
        Brush.DrawAs = ESlateBrushDrawType::Image;
        Brush.ImageSize = FVector2D(Art->GetSizeX(), Art->GetSizeY());
        Image.SetBrush(Brush);
        Image.SetRenderOpacity(Opacity);
    }
}

FColor FWowFrameManager::GetColorSelectRgb(int64 Handle) const
{
    const auto* Picker = ColorSelectors.Find(Handle);
    return Picker ? Picker->Hsv.HSVToLinearRGB().ToFColor(false) : FColor::White;
}

void FWowFrameManager::SetColorSelectRgb(int64 Handle, FColor Rgb)
{
    ColorSelectors.FindOrAdd(Handle).Hsv = Rgb.ReinterpretAsLinear().LinearRGBToHSV();
    RefreshColorSelect(Handle, true);
}

void FWowFrameManager::RefreshColorSelect(int64 Handle, bool bNotify)
{
    const auto* Picker = ColorSelectors.Find(Handle);
    if (!Picker) return;

    const FString Wheel = Picker->Regions.FindRef(EWowColorSelectPart::Wheel);
    const FString WheelThumb = Picker->Regions.FindRef(EWowColorSelectPart::WheelThumb);
    const FString Value = Picker->Regions.FindRef(EWowColorSelectPart::Value);
    const FString ValueThumb = Picker->Regions.FindRef(EWowColorSelectPart::ValueThumb);
    const auto& Hsv = Picker->Hsv;
    if (!Wheel.IsEmpty() && !WheelThumb.IsEmpty())
    {
        const auto Size = GetRegionSize(Wheel);
        const float Radius = float(Size.X) * .5f * Hsv.G;
        const float Angle = FMath::DegreesToRadians(Hsv.R);
        SetRegionPoint(WheelThumb, {EWowAnchorPoint::CENTER, Wheel, EWowAnchorPoint::CENTER,
            -FMath::Cos(Angle) * Radius, -FMath::Sin(Angle) * Radius});
    }
    if (auto* Ramp = GetNamedTexture(Value))
    {
        Ramp->SetColorAndOpacity(FLinearColor::FromSRGBColor(FLinearColor(Hsv.R, Hsv.G, 1.f).HSVToLinearRGB().ToFColor(false)));
        if (!ValueThumb.IsEmpty())
        {
            const float Height = float(GetRegionSize(Value).Y);
            SetRegionPoint(ValueThumb, {EWowAnchorPoint::CENTER, Value, EWowAnchorPoint::BOTTOM, 0.f, Height * Hsv.B});
        }
    }
    if (bNotify && EventSystem)
    {
        const FColor Rgb = GetColorSelectRgb(Handle);
        const auto Number = [](uint8 Channel) { return FString::Printf(TEXT("%.17g"), Channel / 255.0); };
        EventSystem->RunFrameScript(Handle, TEXT("OnColorSelect"), {Number(Rgb.R), Number(Rgb.G), Number(Rgb.B)});
    }
}

void FWowFrameManager::BeginColorSelectDrag(int64 Handle, const FString& Button)
{
    const auto* Picker = ColorSelectors.Find(Handle);
    if (!Picker) return;
    const auto Point = LastPointerPosition / RawViewportScale;
    for (const auto Part : {EWowColorSelectPart::Wheel, EWowColorSelectPart::Value})
    {
        const auto* Name = Picker->Regions.Find(Part);
        if (!Name) continue;
        const auto Rect = GetRegionRect(*Name);
        if (Rect.Z > 0 && Rect.W > 0 && Point.X >= Rect.X && Point.X <= Rect.X + Rect.Z
            && Point.Y >= Rect.Y && Point.Y <= Rect.Y + Rect.W)
        {
            DraggingColorSelect = Handle;
            ColorSelectDragPart = Part;
            ColorSelectDragButton = Button;
            UpdateColorSelectPointer();
            return;
        }
    }
}

void FWowFrameManager::UpdateColorSelectPointer()
{
    const int64 Handle = DraggingColorSelect;
    if (Handle < 0) return;
    auto* Picker = ColorSelectors.Find(Handle);
    if (!Picker || !IsFrameDrawn(Handle) || !IsFrameMouseEnabled(Handle))
    {
        DraggingColorSelect = -1;
        return;
    }

    const auto Rect = GetRegionRect(Picker->Regions.FindRef(ColorSelectDragPart));
    if (Rect.Z <= 0 || Rect.W <= 0) return;
    const auto Point = LastPointerPosition / RawViewportScale;
    FLinearColor Hsv = Picker->Hsv;
    if (ColorSelectDragPart == EWowColorSelectPart::Wheel)
    {
        const float X = float((Point.X - Rect.X) * 2.0 / Rect.Z - 1.0);
        const float Y = float(1.0 - (Point.Y - Rect.Y) * 2.0 / Rect.W);
        Hsv = WheelHsv(X, Y, Hsv.B);
    }
    else Hsv.B = float(FMath::Clamp(1.0 - (Point.Y - Rect.Y) / Rect.W, 0.0, 1.0));

    if (Hsv.Equals(Picker->Hsv, UE_SMALL_NUMBER)) return;
    Picker->Hsv = Hsv;
    RefreshColorSelect(Handle, true);
}
