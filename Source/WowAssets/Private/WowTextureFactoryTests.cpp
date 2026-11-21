#include "WowTextureFactory.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Engine/Texture2D.h"
#include "Misc/AutomationTest.h"
#include "RenderingThread.h"
#include "TextureResource.h"
#include "UObject/StrongObjectPtr.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowTextureFactoryDistinctResources, "WowUnreal.Assets.BlpDistinctResources",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowTextureFactoryDistinctResources::RunTest(const FString& Parameters)
{
    FBlpTexture Blp;
    Blp.bIsValid = true;
    Blp.PixelFormat = EBlpPixelFormat::RGBA8;
    Blp.Width = Blp.Height = 4;
    Blp.MipLevels.Add(FBlpMipLevel{TArray<uint8>(), 4, 4});
    Blp.MipLevels.Add(FBlpMipLevel{TArray<uint8>(), 2, 2});
    Blp.MipLevels[0].Data.Init(21, 4 * 4 * 4);
    Blp.MipLevels[1].Data.Init(42, 2 * 2 * 4);

    const FString SourceName = TEXT("BlpDistinctResources");
    TStrongObjectPtr<UTexture2D> First(FWowTextureFactory::CreateTexture(Blp, SourceName, true));
    Blp.MipLevels[0].Data.Init(63, 4 * 4 * 4);
    TStrongObjectPtr<UTexture2D> Second(FWowTextureFactory::CreateTexture(Blp, SourceName));
    if (!TestNotNull(TEXT("First texture"), First.Get()) || !TestNotNull(TEXT("Second texture"), Second.Get()))
    {
        return false;
    }

    FlushRenderingCommands();
    TestTrue(TEXT("Repeated source names create distinct UObjects"), First->GetFName() != Second->GetFName());
    TestTrue(TEXT("Both textures retain the source name for diagnostics"),
        First->GetName().StartsWith(SourceName) && Second->GetName().StartsWith(SourceName));
    TestNotNull(TEXT("First render resource is retained"), First->GetResource());
    TestNotNull(TEXT("Second render resource is retained"), Second->GetResource());

    const auto CheckMip = [this](UTexture2D& Texture, int32 MipIndex, int32 Dimension, uint8 Expected)
    {
        auto& Mips = Texture.GetPlatformData()->Mips;
        if (!TestTrue(TEXT("Requested mip exists"), MipIndex < Mips.Num()))
        {
            return;
        }
        auto& Mip = Mips[MipIndex];
        TestEqual(TEXT("Mip width"), int32(Mip.SizeX), Dimension);
        TestEqual(TEXT("Mip height"), int32(Mip.SizeY), Dimension);
        const auto* Pixels = static_cast<const uint8*>(Mip.BulkData.LockReadOnly());
        if (TestNotNull(TEXT("Mip has pixels"), Pixels))
        {
            TestEqual(TEXT("Mip retains its own pixels"), Pixels[0], Expected);
        }
        Mip.BulkData.Unlock();
    };

    TestEqual(TEXT("Authored mip count"), First->GetPlatformData()->Mips.Num(), 2);
    TestEqual(TEXT("Base-only mip count"), Second->GetPlatformData()->Mips.Num(), 1);
    CheckMip(*First.Get(), 0, 4, 21);
    CheckMip(*First.Get(), 1, 2, 42);
    CheckMip(*Second.Get(), 0, 4, 63);
    return true;
}

#endif
