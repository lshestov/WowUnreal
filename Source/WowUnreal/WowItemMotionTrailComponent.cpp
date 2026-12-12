#include "WowItemMotionTrailComponent.h"

#include "Components/SkeletalMeshComponent.h"
#include "Coord/WowCoordinate.h"
#include "Formats/Dbc/SpellVisualKitDbc.h"
#include "Formats/M2Types.h"

TOptional<FWowItemTrailStyle> FWowItemTrailStyle::FromKit(const FSpellVisualKitDbcEntry& Kit)
{
    TOptional<FWowItemTrailStyle> Result;
    for (int32 Index = 0; Index < UE_ARRAY_COUNT(Kit.CharProc); ++Index)
    {
        if (Kit.CharProc[Index] != 8) continue;
        const float Rgb = Kit.CharParams[0][Index];
        const float DurationMs = Kit.CharParams[2][Index];
        const float Alpha = Kit.CharParams[3][Index];
        if (!FMath::IsFinite(Rgb) || Rgb < 0.f || Rgb > 0xffffff ||
            !FMath::IsFinite(DurationMs) || DurationMs <= 0.f ||
            !FMath::IsFinite(Alpha) || Alpha <= 0.f)
        {
            Result.Reset();
            continue;
        }
        const uint32 Packed = static_cast<uint32>(Rgb);
        const uint8 Opacity = static_cast<uint8>(FMath::Min(Alpha, 255.f));
        if (Opacity == 0) { Result.Reset(); continue; }
        Result = FWowItemTrailStyle{FLinearColor(FColor(uint8(Packed >> 16), uint8(Packed >> 8), uint8(Packed), Opacity)),
            FMath::Min(DurationMs / 1000.f, 30.f)};
    }
    return Result;
}

bool UWowItemMotionTrailComponent::FindEndpoints(const FM2Data& Model, FVector& Top, FVector& Bottom)
{
    const auto* TopEvent = Model.Events.FindByPredicate([](const FM2Data::FEvent& Event) { return Event.Token == TEXT("$WTT"); });
    const auto* BottomEvent = Model.Events.FindByPredicate([](const FM2Data::FEvent& Event) { return Event.Token == TEXT("$WTB"); });
    if (!TopEvent || !BottomEvent || TopEvent->Position.ContainsNaN() || BottomEvent->Position.ContainsNaN() ||
        TopEvent->Position.Equals(BottomEvent->Position, UE_SMALL_NUMBER)) return false;

    // World hand items are static M2 meshes in their bind pose. The grip socket animates the whole item.
    Top = FWowCoordinate::ModelToUE(TopEvent->Position);
    Bottom = FWowCoordinate::ModelToUE(BottomEvent->Position);
    return true;
}

float UWowItemMotionTrailComponent::SampleOpacity(float Age, float Opacity)
{
    return Opacity * FMath::Clamp(1.f - Age / FadeSeconds, 0.f, 1.f);
}

UWowItemMotionTrailComponent::UWowItemMotionTrailComponent(const FObjectInitializer& ObjectInitializer)
    : Super(ObjectInitializer)
{
    PrimaryComponentTick.bCanEverTick = true;
    PrimaryComponentTick.TickGroup = TG_PostUpdateWork;
    SetCollisionEnabled(ECollisionEnabled::NoCollision);
    SetCastShadow(false);
}

void UWowItemMotionTrailComponent::Start(USceneComponent& Item, USkeletalMeshComponent& Pose,
    const FWowItemTrailStyle& InStyle, const FVector& Top, const FVector& Bottom)
{
    Source = &Item;
    SourcePose = &Pose;
    SourceSocket = Item.GetAttachSocketName();
    Style = InStyle;
    ModelTop = Top;
    ModelBottom = Bottom;
    Edges.Reserve(MaxEdges);
    // Keep previous edge positions fixed in the world as the grip moves.
    SetWorldLocation(Item.GetComponentLocation());
    AddTickPrerequisiteComponent(&Pose);
}

void UWowItemMotionTrailComponent::TickComponent(float DeltaTime, ELevelTick TickType,
    FActorComponentTickFunction* TickFunction)
{
    Super::TickComponent(DeltaTime, TickType, TickFunction);
    const auto* Item = Source.Get();
    if (!Item || !SourcePose.IsValid() || Item->GetAttachParent() != SourcePose.Get() ||
        Item->GetAttachSocketName() != SourceSocket || !Item->IsVisible() || Item->bHiddenInGame)
    {
        DestroyComponent();
        return;
    }
    if (const auto* SourcePrimitive = Cast<UPrimitiveComponent>(Item);
        SourcePrimitive && bOwnerNoSee != SourcePrimitive->bOwnerNoSee)
        SetOwnerNoSee(SourcePrimitive->bOwnerNoSee);

    Elapsed += DeltaTime;
    Edges.RemoveAll([&](const FEdge& Edge) { return Elapsed - Edge.Time >= FadeSeconds; });
    if (Elapsed < Style.Seconds)
    {
        const auto& Transform = Item->GetComponentTransform();
        const FVector Top = Transform.TransformPosition(ModelTop);
        const FVector Bottom = Transform.TransformPosition(ModelBottom);
        if (Edges.IsEmpty() || !Edges.Last().Top.Equals(Top, .05) || !Edges.Last().Bottom.Equals(Bottom, .05))
        {
            if (Edges.Num() == MaxEdges) Edges.RemoveAt(0, 1, EAllowShrinking::No);
            Edges.Add({Top, Bottom, Elapsed});
        }
    }
    else if (Edges.Num() < 2)
    {
        DestroyComponent();
        return;
    }
    RenderTrail();
}

void UWowItemMotionTrailComponent::RenderTrail()
{
    if (Edges.Num() < 2)
    {
        SetMeshSectionVisible(0, false);
        return;
    }

    const auto& Transform = GetComponentTransform();
    const FVector Last = Transform.InverseTransformPosition(Edges.Last().Top);
    TArray<FVector> Positions;
    Positions.Init(Last, MaxEdges * 2);
    TArray<FLinearColor> Colors;
    Colors.Init(FLinearColor::Transparent, MaxEdges * 2);
    for (int32 Index = 0; Index < Edges.Num(); ++Index)
    {
        const FEdge& Edge = Edges[Index];
        Positions[Index * 2] = Transform.InverseTransformPosition(Edge.Top);
        Positions[Index * 2 + 1] = Transform.InverseTransformPosition(Edge.Bottom);
        FLinearColor Color = Style.Color;
        Color.A = SampleOpacity(Elapsed - Edge.Time, Color.A);
        Colors[Index * 2] = Colors[Index * 2 + 1] = Color;
    }
    // Collapse unused pairs to the last complete edge so the fixed buffer has no extra triangles.
    for (int32 Index = Edges.Num(); Index < MaxEdges; ++Index)
        Positions[Index * 2 + 1] = Positions[Edges.Num() * 2 - 1];

    if (GetProcMeshSection(0))
    {
        UpdateMeshSection_LinearColor(0, Positions, {}, {}, Colors, {}, false);
        SetMeshSectionVisible(0, true);
        return;
    }
    TArray<int32> Indices;
    Indices.Reserve((MaxEdges - 1) * 6);
    for (int32 Index = 0; Index < MaxEdges - 1; ++Index)
    {
        const int32 V = Index * 2;
        Indices.Append({V, V + 1, V + 2, V + 2, V + 1, V + 3});
    }
    CreateMeshSection_LinearColor(0, Positions, Indices, {}, {}, Colors, {}, false, false);
}
