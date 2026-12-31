#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
#include "Components/CanvasPanel.h"
#include "Engine/GameInstance.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/ScopeExit.h"
#include "Mpq/MpqManager.h"
#include "UObject/StrongObjectPtr.h"
#include "WowFrameXmlParser.h"
#include "WowUIManager.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowWorldCinematicUiTest, "WowUnreal.Hud.WorldCinematic",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowWorldCinematicUiTest::RunTest(const FString&)
{
    const TStrongObjectPtr<UGameInstance> Instance(NewObject<UGameInstance>());
    const TStrongObjectPtr<UWowUIManager> Ui(NewObject<UWowUIManager>(Instance.Get()));
    Ui->InitializeCore();
    ON_SCOPE_EXIT { Ui->bUILoaded = false; Ui->Deinitialize(); };
    auto* Lua = Ui->GetLuaVM();
    auto* Frames = Ui->GetFrameManager();
    if (!TestTrue(TEXT("Initialize the cinematic Lua API"), Lua && Lua->IsInitialized() && Frames)) return false;
    Ui->RootCanvas = NewObject<UCanvasPanel>(Ui.Get());
    Frames->Initialize(Ui->RootCanvas);
    TestTrue(TEXT("Inactive StopCinematic has zero returns and no request"),
        Lua->ExecuteString(TEXT("assert(InCinematic()==nil and select('#', StopCinematic())==0)")) &&
        !Ui->ConsumeWorldCinematicStop() && !Ui->DispatchWorldCinematicKey(TEXT("ESCAPE")));

    Ui->BeginWorldCinematic();
    TestTrue(TEXT("Escape can skip before FrameXML is loaded"),
        Ui->DispatchWorldCinematicKey(TEXT("ESCAPE")) && Ui->ConsumeWorldCinematicStop());
    Ui->EndWorldCinematic();

    FString Path;
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Open build 12340 FrameXML"),
        FParse::Value(FCommandLine::Get(), TEXT("wowdata="), Path) && Mpq.Initialize(Path))) return false;

    FWowFrameDef Hud;
    Hud.Name = TEXT("UIParent");
    Hud.bSetAllPoints = true;
    const int64 HudId = Frames->CreateFrame(Hud);
    FWowFrameDef IndependentHud;
    IndependentHud.Name = TEXT("QACinematicIndependentHud");
    IndependentHud.bSetAllPoints = true;
    const int64 IndependentHudId = Frames->CreateFrame(IndependentHud);
    FWowFrameDef Hidden = IndependentHud;
    Hidden.Name = TEXT("QACinematicHiddenHud");
    Hidden.bHidden = true;
    const int64 HiddenId = Frames->CreateFrame(Hidden);
    if (!TestTrue(TEXT("Install the fixture's panel operations and request observer"), Lua->ExecuteString(TEXT(R"LUA(
        QAStarts, QAStops = 0, 0
        function ShowUIPanel(frame, force)
            assert(frame==CinematicFrame and force==1 and InCinematic()==1)
            UIParent:Hide()
            frame:Show()
            QAStarts=QAStarts+1
        end
        function HideUIPanel(frame)
            assert(frame==CinematicFrame and InCinematic()==nil)
            frame:Hide()
            UIParent:Show()
            QAStops=QAStops+1
        end
        assert(SetBinding("F8","SCREENSHOT"))
    )LUA")))) return false;

    TArray<uint8> Xml;
    TArray<uint8> Script;
    if (!TestTrue(TEXT("Read installed CinematicFrame.lua and CinematicFrame.xml"),
        Mpq.ReadFile(TEXT("Interface\\FrameXML\\CinematicFrame.xml"), Xml) &&
        Mpq.ReadFile(TEXT("Interface\\FrameXML\\CinematicFrame.lua"), Script) &&
        Lua->ExecuteBuffer(Script, TEXT("CinematicFrame.lua")))) return false;
    for (const auto& Definition : FWowFrameXmlParser::ParseXml(Xml, TEXT("CinematicFrame.xml")))
        if (Definition.Type == FWowXmlDirective::EType::Frame) Frames->CreateFrame(Definition.FrameDef);
    const int64 CinematicId = Frames->FindFrame(TEXT("CinematicFrame"));
    if (!TestTrue(TEXT("Load the parentless stock frame and both textures"),
        CinematicId >= 0 && Frames->GetParentHandle(CinematicId) < 0 &&
        Frames->GetNamedTexture(TEXT("UpperBlackBar")) && Frames->GetNamedTexture(TEXT("LowerBlackBar")))) return false;

    int32 Screenshots = 0;
    Ui->SetBindingCommandDispatcher([&Screenshots](const FString& Command, bool bDown)
    {
        if (Command == TEXT("SCREENSHOT") && bDown) ++Screenshots;
    }, {});
    Ui->bUILoaded = true;
    Ui->BeginWorldCinematic();
    Ui->BeginWorldCinematic();
    TestTrue(TEXT("Only the cinematic frame draws while its HUD is suspended"),
        Frames->IsFrameDrawn(CinematicId) && !Frames->IsFrameDrawn(HudId) &&
        !Frames->IsFrameDrawn(IndependentHudId) && Frames->IsFrameVisible(IndependentHudId) &&
        Lua->ExecuteString(TEXT("assert(QAStarts==1 and QAStops==0 and InCinematic()==1)")));
    const FVector4 Rect = Frames->GetLayoutRect(CinematicId);
    const double ExpectedBar = Rect.Z * 3. > Rect.W * 4. ? FMath::Max(0., (Rect.W - Rect.Z * .5) * .5) : Rect.W / 6.;
    const FVector4 LowerBar = Frames->GetRegionRect(TEXT("LowerBlackBar"));
    TestTrue(TEXT("The stock lower bar spans the viewport at the cinematic height"),
        FMath::IsNearlyEqual(LowerBar.Z, Rect.Z, 1.) && FMath::IsNearlyEqual(LowerBar.W, ExpectedBar, 1.) &&
        FMath::IsNearlyEqual(LowerBar.Y + LowerBar.W, Rect.Y + Rect.W, 1.));
    TestTrue(TEXT("Normal bindings are consumed and stock screenshot is still dispatched"),
        Ui->DispatchWorldCinematicKey(TEXT("W")) && Ui->DispatchWorldCinematicKey(TEXT("F8")) &&
        Screenshots == 1 && !Ui->ConsumeWorldCinematicStop());
    TestTrue(TEXT("The stock menu binding queues exactly one stop and keeps the HUD suspended"),
        Ui->DispatchWorldCinematicKey(TEXT("ESCAPE")) && Ui->ConsumeWorldCinematicStop() &&
        Ui->DispatchWorldCinematicKey(TEXT("ESCAPE")) && !Ui->ConsumeWorldCinematicStop() &&
        Ui->IsWorldCinematicActive() && Frames->IsFrameDrawn(CinematicId));
    Ui->EndWorldCinematic();
    Ui->EndWorldCinematic();
    TestTrue(TEXT("Stopping once restores the original HUD without showing hidden frames"),
        !Frames->IsFrameDrawn(CinematicId) && Frames->IsFrameDrawn(HudId) &&
        Frames->IsFrameDrawn(IndependentHudId) && !Frames->IsFrameDrawn(HiddenId) &&
        Lua->ExecuteString(TEXT("assert(QAStarts==1 and QAStops==1 and InCinematic()==nil)")));

    Frames->SetFrameVisible(HudId, false);
    Ui->BeginWorldCinematic();
    TestTrue(TEXT("Lua can queue a stop directly on a new cinematic"),
        Lua->ExecuteString(TEXT("assert(select('#',StopCinematic())==0); StopCinematic()")) &&
        Ui->ConsumeWorldCinematicStop() && !Ui->ConsumeWorldCinematicStop());
    Ui->SetWorldUiVisible(false);
    TestTrue(TEXT("Leaving the world ends the cinematic and preserves a hidden HUD"),
        !Ui->IsWorldCinematicActive() && !Ui->ConsumeWorldCinematicStop() && !Frames->IsFrameVisible(HudId) &&
        Ui->RootCanvas->GetVisibility() == ESlateVisibility::Collapsed &&
        Lua->ExecuteString(TEXT("assert(QAStarts==2 and QAStops==2)")));
    return true;
}
#endif
