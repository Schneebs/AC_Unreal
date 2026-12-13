#if PLATFORM_WINDOWS && WITH_DEV_AUTOMATION_TESTS
#include "Mods/ACEDecalSurface.h"
#include "Mods/ACEPluginStyle.h"
#include "Application/ThrottleManager.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "Framework/Application/SlateApplication.h"
#include "Misc/AutomationTest.h"
#include "Misc/Base64.h"
#include "Misc/ScopeExit.h"
#include "Widgets/Input/SComboBox.h"
#if WITH_EDITOR
#include "Editor.h"
#include "Tests/AutomationEditorCommon.h"
#endif

namespace
{
    using FDecalCombo = SComboBox<TSharedPtr<FString>>;
    TSharedPtr<FDecalCombo> FindDropdown(TSharedRef<SWidget> Root)
    {
        TArray<TSharedRef<SWidget>> Pending{Root};
        while (!Pending.IsEmpty())
        {
            auto Widget = Pending.Pop();
            if (Widget->GetTypeAsString().StartsWith(TEXT("SComboBox")))
                return StaticCastSharedRef<FDecalCombo>(Widget);
            auto* Children = Widget->GetChildren();
            for (int32 Index = 0; Index < Children->Num(); ++Index)
                Pending.Add(Children->GetChildAt(Index));
        }
        return nullptr;
    }
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEDecalDropdownTest, "ACE.Plugins.Decal.DropdownDuringGameplay",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::NonNullRHI | EAutomationTestFlags::EngineFilter)

static bool CheckDropdown(FAutomationTestBase& Test, UGameViewportClient* Viewport)
{
    if (!Test.TestTrue(TEXT("Running game viewport"), Viewport && Viewport->GetWorld() && Viewport->GetWindow())) return false;

    auto Model = MakeShared<FACEDecalSurface>();
    const FString Frame = TEXT(R"({"title":"Profiles","w":240,"h":160,"controls":[{"id":7,"kind":"choice","enabled":true,"x":10,"y":10,"w":180,"h":20,"items":["First","Second"],"index":0}]})");
    if (!Test.TestTrue(TEXT("Read Decal profile selector"), Model->Apply(FBase64::Encode(Frame)))) return false;
    auto Events = MakeShared<TArray<FString>>();
    auto Panel = ACEDecalSurface::MakeWidget(Model, [Events](int32 Id, const FString& Event)
    {
        Events->Add(FString::Printf(TEXT("%d:%s"), Id, *Event));
    }, FACEPluginStyle::Current());
    auto Combo = FindDropdown(Panel);
    if (!Test.TestTrue(TEXT("Decal dropdown exists"), Combo.IsValid())) return false;

    Viewport->AddViewportWidgetContent(Panel, 2000);
    auto Draws = MakeShared<int32>(0);
    const auto Handle = Viewport->OnEndDraw().AddLambda([Draws] { ++*Draws; });
    ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([&Test, Viewport, Panel, Combo, Events, Draws, Handle,
        Opened = false, OpenFrame = GFrameCounter, StartTime = 0.]() mutable
    {
        // Allow the viewport to lay out the panel and finish its initial focus changes.
        if (GFrameCounter - OpenFrame < 10) return false;
        if (!Opened)
        {
            auto& Slate = FSlateApplication::Get();
            const auto& Geometry = Combo->GetCachedGeometry();
            const FVector2D At = Geometry.LocalToAbsolute(Geometry.GetLocalSize() * .5f);
            const auto Path = Slate.LocateWindowUnderMouse(At, {Viewport->GetWindow().ToSharedRef()}, false, 0);
            Slate.RoutePointerDownEvent(Path, FPointerEvent(0, At, At, {EKeys::LeftMouseButton}, EKeys::LeftMouseButton, 0, FModifierKeysState()));
            Slate.RoutePointerUpEvent(Path, FPointerEvent(0, At, At, {}, EKeys::LeftMouseButton, 0, FModifierKeysState()));
            Opened = true;
            OpenFrame = GFrameCounter;
            StartTime = Viewport->GetWorld()->GetTimeSeconds();
            *Draws = 0;
            return false;
        }
        ON_SCOPE_EXIT
        {
            Combo->SetIsOpen(false);
            Viewport->OnEndDraw().Remove(Handle);
            Viewport->RemoveViewportWidgetContent(Panel);
        };
        if (!Test.TestTrue(TEXT("Dropdown stays open inside the game window"), Combo->IsOpen() && Combo->GetMenuWindow() == Viewport->GetWindow())) return true;
        Test.TestTrue(TEXT("Open dropdown leaves expensive engine tasks enabled"), FSlateThrottleManager::Get().IsAllowingExpensiveTasks());
        const double Elapsed = Viewport->GetWorld()->GetTimeSeconds() - StartTime;
        Test.TestTrue(TEXT("Game time advances with the menu open"), Elapsed > 0);
        Test.TestTrue(TEXT("Game viewport keeps drawing with the menu open"), *Draws >= 2);
        Test.AddInfo(FString::Printf(TEXT("%d viewport draws and %.3fs of world time in %llu engine frames with the dropdown open"), *Draws, Elapsed, GFrameCounter - OpenFrame));
        Test.TestTrue(TEXT("Opening fires no selection"), Events->IsEmpty());
        auto Press = [](FKey Key)
        {
            FSlateApplication::Get().ProcessKeyDownEvent(FKeyEvent(Key, FModifierKeysState(), 0, false, 0, 0));
            FSlateApplication::Get().ProcessKeyUpEvent(FKeyEvent(Key, FModifierKeysState(), 0, false, 0, 0));
        };
        Press(EKeys::End);
        Press(EKeys::Enter);
        Test.TestFalse(TEXT("Selection dismisses the dropdown"), Combo->IsOpen());
        Test.TestTrue(TEXT("Plugin receives the selected index exactly once"), *Events == TArray<FString>{TEXT("7:choice\t1")});
        Combo->SetIsOpen(true);
        Test.TestTrue(TEXT("Dropdown can reopen"), Combo->IsOpen());
        Press(EKeys::Escape);
        Test.TestFalse(TEXT("Escape dismisses the dropdown"), Combo->IsOpen());
        Test.TestEqual(TEXT("Dismissal leaves the selection unchanged"), Events->Num(), 1);
        return true;
    }));
    return true;
}

bool FACEDecalDropdownTest::RunTest(const FString&)
{
#if WITH_EDITOR
    if (GIsEditor)
    {
        if (!TestFalse(TEXT("Starting a dedicated test preview"), GEditor->IsPlaySessionInProgress())) return false;
        GEditor->RequestPlaySession(FRequestPlaySessionParams{});
        ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, Deadline = FPlatformTime::Seconds() + 30.]
        {
            auto* Context = GEditor->GetPIEWorldContext();
            auto* Viewport = Context ? Context->GameViewport.Get() : nullptr;
            if ((!Viewport || !Viewport->GetWindow()) && FPlatformTime::Seconds() < Deadline) return false;
            CheckDropdown(*this, Viewport);
            ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
            return true;
        }));
        return true;
    }
#endif
    return CheckDropdown(*this, GEngine->GameViewport.Get());
}
#endif
