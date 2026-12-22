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
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SComboBox.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/SOverlay.h"
#include "Widgets/Text/STextBlock.h"
#if WITH_EDITOR
#include "Editor.h"
#include "Settings/LevelEditorPlaySettings.h"
#include "Tests/AutomationEditorCommon.h"
#endif

namespace
{
    using FDecalCombo = SComboBox<TSharedPtr<FString>>;
    TSharedPtr<SWidget> FindOption(TSharedRef<SWidget> Root, const FString& Text)
    {
        if (Root->GetType() == TEXT("STextBlock") && StaticCastSharedRef<STextBlock>(Root)->GetText().ToString() == Text)
            return Root;
        auto* Children = Root->GetChildren();
        for (int32 Index = 0; Index < Children->Num(); ++Index)
            if (auto Found = FindOption(Children->GetChildAt(Index), Text)) return Found;
        return nullptr;
    }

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

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEDecalViewFlagsTest, "ACE.Plugins.Decal.ViewFlags",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)

bool FACEDecalViewFlagsTest::RunTest(const FString&)
{
    FACEDecalSurface Model;
    const FString Frame=TEXT(R"({"title":"HUD","w":210,"h":100,"canAlpha":true,"canMinimize":false,"canGhost":false,"priority":-8,"alpha":180,"controls":[]})");
    if(!TestTrue(TEXT("Read view options"),Model.Apply(FBase64::Encode(Frame))))return false;
    TestTrue(TEXT("Respect user controls"),Model.CanAlpha&&!Model.CanMinimize&&!Model.CanGhost);
    TestEqual(TEXT("Preserve signed order"),Model.Priority,-8);
    const uint32 Chrome=Model.SkinRevision;
    if(!TestTrue(TEXT("Apply opacity change"),Model.Apply(FBase64::Encode(Frame.Replace(TEXT("180"),TEXT("155"))))))return false;
    TestEqual(TEXT("Update opacity"),Model.Opacity,155.f/255.f);
    TestEqual(TEXT("Keep the current controls on opacity change"),Model.SkinRevision,Chrome);
    if(!TestTrue(TEXT("Read legacy frame"),Model.Apply(FBase64::Encode(FString(TEXT(R"({"title":"HUD","w":210,"h":100,"controls":[]})"))))))return false;
    TestTrue(TEXT("Restore defaults"),!Model.CanAlpha&&Model.CanMinimize&&Model.CanGhost&&Model.Priority==0);
    TestTrue(TEXT("Rebuild title buttons"),Model.SkinRevision!=Chrome);
    return true;
}

IMPLEMENT_COMPLEX_AUTOMATION_TEST(FACEDecalDropdownTest, "ACE.Plugins.Decal.DropdownDuringGameplay",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::NonNullRHI | EAutomationTestFlags::EngineFilter)

void FACEDecalDropdownTest::GetTests(TArray<FString>& Names, TArray<FString>& Commands) const
{
    Names.Add(TEXT("BelowFrame")); Commands.Add(TEXT("BelowFrame"));
    Names.Add(TEXT("AboveFrame")); Commands.Add(TEXT("AboveFrame"));
    Names.Add(TEXT("ClassicRefresh")); Commands.Add(TEXT("ClassicRefresh"));
}

static bool CheckDropdown(FAutomationTestBase& Test, UGameViewportClient* Viewport, bool AtBottom, bool Classic)
{
    if (!Test.TestTrue(TEXT("Running game viewport"), Viewport && Viewport->GetWorld() && Viewport->GetWindow())) return false;

    auto Model = MakeShared<FACEDecalSurface>();
    const FString Frame = TEXT(R"({"title":"Profiles","w":240,"h":70,"controls":[{"id":7,"kind":"choice","enabled":true,"x":10,"y":45,"w":180,"h":20,"items":["First","Second","Third","Fourth","Fifth","Sixth","Seventh","Eighth","Ninth","Tenth"],"index":0}]})");
    const FString Initial=Classic?Frame.Replace(TEXT("\"enabled\":true"),TEXT("\"classic\":true,\"enabled\":true")):Frame;
    if (!Test.TestTrue(TEXT("Read Decal profile selector"), Model->Apply(FBase64::Encode(Initial)))) return false;
    auto Events = MakeShared<TArray<FString>>();
    auto Panel = ACEDecalSurface::MakeWidget(Model, [Events](int32 Id, const FString& Event)
    {
        Events->Add(FString::Printf(TEXT("%d:%s"), Id, *Event));
    }, FACEPluginStyle::Current());
    auto Combo = FindDropdown(Panel);
    if (!Test.TestTrue(TEXT("Decal dropdown exists"), Combo.IsValid())) return false;

    auto PluginFrame = ACEDecalSurface::FrameForTest(*Model, Panel);
    auto ClicksBehind = MakeShared<int32>(0);
    auto Desktop = SNew(SOverlay).Visibility(EVisibility::SelfHitTestInvisible)
        + SOverlay::Slot()[SNew(SButton).OnClicked_Lambda([ClicksBehind]{ ++*ClicksBehind; return FReply::Handled(); })]
        + SOverlay::Slot().HAlign(HAlign_Left).VAlign(AtBottom ? VAlign_Bottom : VAlign_Top).Padding(30, 30, 0, 0)
        [SNew(SBox).WidthOverride(250).HeightOverride(95)[PluginFrame]];
    Viewport->AddViewportWidgetContent(Desktop, 2000);
    auto Draws = MakeShared<int32>(0);
    const auto Handle = Viewport->OnEndDraw().AddLambda([Draws] { ++*Draws; });
    enum class EStep { OpenForMouse, SelectWithMouse, OpenForKeyboard, SelectWithKeyboard };
    ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([&Test, Viewport, Desktop, PluginFrame, Combo, Events, Draws, Handle, AtBottom, ClicksBehind, Classic, Initial, Model,
        Step = EStep::OpenForMouse, OpenFrame = GFrameCounter, StartTime = 0.]() mutable
    {
        // Allow the viewport to lay out the panel and finish its initial focus changes.
        if (GFrameCounter - OpenFrame < 10) return false;
        auto Click = [Viewport](FVector2D Point)
        {
            auto& Slate = FSlateApplication::Get();
            auto Path = [&]{ return Slate.LocateWindowUnderMouse(Point, {Viewport->GetWindow().ToSharedRef()}, false, 0); };
            Slate.RoutePointerDownEvent(Path(), FPointerEvent(0, Point, Point, {EKeys::LeftMouseButton}, EKeys::LeftMouseButton, 0, FModifierKeysState()));
            Slate.RoutePointerUpEvent(Path(), FPointerEvent(0, Point, Point, {}, EKeys::LeftMouseButton, 0, FModifierKeysState()));
        };
        if (Step == EStep::OpenForMouse || Step == EStep::OpenForKeyboard)
        {
            const auto& Geometry = Combo->GetCachedGeometry();
            Click(Geometry.LocalToAbsolute(Geometry.GetLocalSize() * .5f));
            if(Classic)
            {
                Test.TestTrue(TEXT("Classic DropDown before any selection"),!Events->IsEmpty() && Events->Last()==TEXT("7:dropdown"));
                if(!Events->IsEmpty())Events->Pop();
                if(Step==EStep::OpenForMouse)
                    Model->Apply(FBase64::Encode(Initial.Replace(TEXT("Fourth"),TEXT("Added by plugin"))));
            }
            Step = Step == EStep::OpenForMouse ? EStep::SelectWithMouse : EStep::SelectWithKeyboard;
            OpenFrame = GFrameCounter;
            StartTime = Viewport->GetWorld()->GetTimeSeconds();
            *Draws = 0;
            return false;
        }
        bool Finished = true;
        ON_SCOPE_EXIT
        {
            if (Finished)
            {
                Combo->SetIsOpen(false);
                Viewport->OnEndDraw().Remove(Handle);
                Viewport->RemoveViewportWidgetContent(Desktop);
            }
        };
        auto Press = [](FKey Key)
        {
            FSlateApplication::Get().ProcessKeyDownEvent(FKeyEvent(Key, FModifierKeysState(), 0, false, 0, 0));
            FSlateApplication::Get().ProcessKeyUpEvent(FKeyEvent(Key, FModifierKeysState(), 0, false, 0, 0));
        };
        if (!Test.TestTrue(TEXT("Dropdown stays open inside the game window"), Combo->IsOpen() && Combo->GetMenuWindow() == Viewport->GetWindow())) return true;
        if (Step == EStep::SelectWithKeyboard)
        {
            Press(EKeys::End);
            Press(EKeys::Enter);
            Test.TestFalse(TEXT("Keyboard selection dismisses the dropdown"), Combo->IsOpen());
            Test.TestEqual(TEXT("Keyboard selection reaches the plugin once"), Events->Num(), 2);
            if (!Events->IsEmpty()) Test.TestEqual(TEXT("Keyboard selected the last row"), Events->Last(), FString(TEXT("7:choice\t9")));
            Combo->SetIsOpen(true);
            Press(EKeys::Escape);
            Test.TestFalse(TEXT("Escape dismisses the dropdown"), Combo->IsOpen());
            Test.TestEqual(TEXT("Dismissal leaves the selection unchanged"), Events->Num(), 2);
            return true;
        }
        Test.TestTrue(TEXT("Open dropdown leaves expensive engine tasks enabled"), FSlateThrottleManager::Get().IsAllowingExpensiveTasks());
        const double Elapsed = Viewport->GetWorld()->GetTimeSeconds() - StartTime;
        Test.TestTrue(TEXT("Game time advances with the menu open"), Elapsed > 0);
        Test.TestTrue(TEXT("Game viewport keeps drawing with the menu open"), *Draws >= 2);
        Test.AddInfo(FString::Printf(TEXT("%d viewport draws and %.3fs of world time in %llu engine frames with the dropdown open"), *Draws, Elapsed, GFrameCounter - OpenFrame));
        Test.TestTrue(TEXT("Opening fires no selection"), Events->IsEmpty());
        auto Option = FindOption(Combo.ToSharedRef(), Classic ? TEXT("Added by plugin") : AtBottom ? TEXT("Second") : TEXT("Fourth"));
        if (!Test.TestTrue(TEXT("Requested option is painted"), Option.IsValid())) return true;
        const auto& RowGeometry = Option->GetCachedGeometry();
        const FVector2D Point = RowGeometry.LocalToAbsolute(RowGeometry.GetLocalSize() * .5f);
        const auto& FrameGeometry = PluginFrame->GetCachedGeometry();
        const auto LocalPoint = FrameGeometry.AbsoluteToLocal(Point);
        Test.TestTrue(TEXT("Row is on the expected side of the frame"), AtBottom ? LocalPoint.Y < 0 : LocalPoint.Y > FrameGeometry.GetLocalSize().Y);
        Click(Point);
        Test.TestFalse(TEXT("Selection dismisses the dropdown"), Combo->IsOpen());
        Test.TestTrue(TEXT("Plugin receives the clicked outside row exactly once"), *Events == TArray<FString>{AtBottom ? TEXT("7:choice\t1") : TEXT("7:choice\t3")});
        Test.TestEqual(TEXT("The control behind the popup receives no click"), *ClicksBehind, 0);
        Step = EStep::OpenForKeyboard;
        OpenFrame = GFrameCounter;
        Finished = false;
        return false;
    }));
    return true;
}

bool FACEDecalDropdownTest::RunTest(const FString& Direction)
{
    const bool AtBottom = Direction == TEXT("AboveFrame");
    const bool Classic = Direction == TEXT("ClassicRefresh");
#if WITH_EDITOR
    if (GIsEditor)
    {
        if (!TestFalse(TEXT("Starting a dedicated test preview"), GEditor->IsPlaySessionInProgress())) return false;
        // Offscreen PIE can remember a smaller client area on each teardown.
        // Give each dropdown case room for the frame and both popup directions.
        FRequestPlaySessionParams Request;
        Request.EditorPlaySettings = DuplicateObject(GetDefault<ULevelEditorPlaySettings>(), GetTransientPackage());
        Request.EditorPlaySettings->NewWindowWidth = 1280;
        Request.EditorPlaySettings->NewWindowHeight = 720;
        Request.EditorPlaySettings->CenterNewWindow = true;
        GEditor->RequestPlaySession(Request);
        ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, AtBottom, Classic, Deadline = FPlatformTime::Seconds() + 30.]
        {
            auto* Context = GEditor->GetPIEWorldContext();
            auto* Viewport = Context ? Context->GameViewport.Get() : nullptr;
            if ((!Viewport || !Viewport->GetWindow()) && FPlatformTime::Seconds() < Deadline) return false;
            CheckDropdown(*this, Viewport, AtBottom, Classic);
            ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
            return true;
        }));
        return true;
    }
#endif
    return CheckDropdown(*this, GEngine->GameViewport.Get(), AtBottom, Classic);
}
#endif
