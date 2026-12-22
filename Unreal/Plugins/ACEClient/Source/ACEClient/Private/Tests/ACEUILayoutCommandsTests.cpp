#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "ACETestDatDirectory.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/Paths.h"
#include "Misc/FileHelper.h"
#include "Misc/ScopeExit.h"
#include "HAL/FileManager.h"
#include "Engine/GameInstance.h"
#include "ACEDatSubsystem.h"
#include "ACERuntimeOptions.h"
#include "ACEClientSubsystem.h"
#include "ACESession.h"
#include "UI/ACERetailUILayout.h"
#include "UI/ACEUIElementManager.h"
#include "UI/ACEUILayoutResolver.h"
#include "UI/ACEUIGameplayBinder.h"
#include "UI/ACEVideoSettingsWidget.h"
#include "Blueprint/WidgetTree.h"
#include "Components/CheckBox.h"
#include "Components/Slider.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEUILayoutCommandsTest, "ACE.RetailParity.UILayoutCommands",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FACEUILayoutCommandsTest::RunTest(const FString&)
{
    using namespace ACERetailUILayout;
    TGuardValue<FString> SettingsPath(GGameUserSettingsIni, FPaths::ProjectSavedDir()/TEXT("Automation/UILayoutPreferencesFixture.ini"));
    FConfigFile Preferences; Preferences.NoSave = true; GConfig->SetFile(GGameUserSettingsIni, &Preferences);
    {
        auto* Video=NewObject<UACEVideoSettingsWidget>();Video->Initialize();auto Slate=Video->TakeWidget();
        for (const auto& Option:ACERuntimeOptions::Values)
        {
            if (FCString::Strcmp(Option.Key,TEXT("ScreenBrightness")) && FCString::Strcmp(Option.Key,TEXT("Contrast"))
                && FCString::Strcmp(Option.Key,TEXT("EffectLightLimit"))) continue;
            auto* Slider=Cast<USlider>(Video->WidgetTree->FindWidget(Option.Key));
            if (TestNotNull(*FString::Printf(TEXT("Options retains %s control"),Option.Key),Slider))
            {TestEqual(TEXT("Correct option minimum"),Slider->GetMinValue(),Option.Min);TestEqual(TEXT("Correct option maximum"),Slider->GetMaxValue(),Option.Max);}
        }
        auto* Bounds=Cast<UCheckBox>(Video->WidgetTree->FindWidget(TEXT("ConstrainUIWindows")));
        if(TestNotNull(TEXT("Options exposes shared game/plugin window bounds"),Bounds))
        {
            TestTrue(TEXT("Window bounds defaults to enabled"),Bounds->IsChecked());
            Bounds->SetIsChecked(false);Video->ApplyInterfaceOptions();
            TestEqual(TEXT("Apply saves allowing offscreen windows"),ACERuntimeOptions::Get(TEXT("ConstrainUIWindows")),0.f);
            auto* Reopened=NewObject<UACEVideoSettingsWidget>();Reopened->Initialize();auto ReopenedSlate=Reopened->TakeWidget();
            auto* Restored=Cast<UCheckBox>(Reopened->WidgetTree->FindWidget(TEXT("ConstrainUIWindows")));
            TestTrue(TEXT("Reopened options restores saved bounds preference"),Restored&&!Restored->IsChecked());
            Bounds->SetIsChecked(true);Video->ResetVideo();TestFalse(TEXT("Reset discards unsaved bounds change"),Bounds->IsChecked());
            Video->DefaultsVideo();TestTrue(TEXT("Defaults restore bounds protection"),Bounds->IsChecked());Video->ApplyInterfaceOptions();
        }
    }
    FString Name, Error;
    TestTrue(TEXT("No argument means retail default file"), NamedFile(TEXT(""), Name, Error));
    TestEqual(TEXT("Default file"), Name, FString(TEXT("UI-Default.txt")));
    TestTrue(TEXT("Quoted retail filename"), NamedFile(TEXT("\"my layout\""), Name, Error));
    TestEqual(TEXT("Quoted filename"), Name, FString(TEXT("my layout.txt")));
    for (const FString Bad : {TEXT("../layout"), TEXT("C:\\layout"), TEXT("one two"), TEXT("NUL"), TEXT("12345678901234567"), TEXT("\"unterminated")})
        TestFalse(TEXT("Invalid filename rejected"), NamedFile(Bad, Name, Error));
    TestNotEqual(TEXT("Automatic identity escaping avoids collisions"), AutoFile(TEXT("Server"), TEXT("A/B"), {1920,1080}),
        AutoFile(TEXT("Server"), TEXT("A%002FB"), {1920,1080}));

    auto* GI = NewObject<UGameInstance>();
    auto* Dat = NewObject<UACEDatSubsystem>(GI);
    if (!Dat->LoadDatDirectory(ACETestDatDirectory())) return false;
    auto* Manager = NewObject<UACEUIElementManager>(); Manager->Initialize();
    auto* Layout = NewObject<UACEUILayoutResolver>(); Layout->Initialize(Dat, Manager);
    if (!Layout->LoadLayout(ACEUI::LayoutId::ClassicGameplay)) return false;
    Manager->ApplyEdgeAnchoredLayout(1920, 1080);
    const auto Chat = Manager->FindElementByName(TEXT("RootGameplay_FloatyMainChat_Field"));
    const auto Toolbar = Manager->FindElementByName(TEXT("RootGameplay_FloatyToolbar_Field"));
    const auto Hidden = Manager->FindElementByName(TEXT("RootGameplay_FloatyChat1_Field"));
    const auto Vitals = Manager->FindElementByName(TEXT("RootGameplay_FloatyVitals_Field"));
    const auto Radar = Manager->FindElementByName(TEXT("RootGameplay_Radar_Field"));
    if (!Chat || !Toolbar || !Hidden || !Vitals || !Radar) return false;
    // The jump meter is a retail floaty despite its different embedded root name.
    const auto Jump=Manager->FindElementByName(TEXT("RootGameplay_PowerBar_Field"));
    const auto Grip=Manager->FindElementUnder(TEXT("RootGameplay_PowerBar_Field"),TEXT("PowerbarTopBorder"));
    TestTrue(TEXT("Jump meter has an authored drag strip"),Jump && Grip);
    if (Jump && Grip)
    {
        Manager->SetUiLocked(false);Jump->bVisible=true;
        const FVector2D View(1920,1080);
        const FVector2D Start=FVector2D(Grip->GetScreenOrigin())+FVector2D(10,2);
        TestEqual(TEXT("Jump strip shows the move cursor"),Manager->GetWindowCursor(Start,View),EMouseCursor::CardinalCross);
        const FIntPoint Old(Jump->UserDragX,Jump->UserDragY);
        Manager->NotifyMouseDown(Start,View,EKeys::LeftMouseButton);
        Manager->NotifyMouseMove(Start+FVector2D(45,-70),View);
        Manager->NotifyMouseUp(Start+FVector2D(45,-70),View,EKeys::LeftMouseButton);
        TestEqual(TEXT("Dragging jump meter moves the entire window"),FIntPoint(Jump->UserDragX,Jump->UserDragY),Old+FIntPoint(45,-70));
        const FVector2D Body = FVector2D(Jump->GetScreenOrigin())+FVector2D(Jump->Width*.5,12);
        TestEqual(TEXT("Jump fill is also an easy drag target"),Manager->GetWindowCursor(Body,View),EMouseCursor::CardinalCross);
        Manager->NotifyMouseDown(Body,View,EKeys::LeftMouseButton);
        Manager->NotifyMouseMove(Body+FVector2D(20,30),View);
        Manager->NotifyMouseUp(Body+FVector2D(20,30),View,EKeys::LeftMouseButton);
        TestEqual(TEXT("Dragging the jump fill moves the complete window"),FIntPoint(Jump->UserDragX,Jump->UserDragY),Old+FIntPoint(65,-40));
        const auto Right = Manager->FindElementUnder(Jump->ElementName, TEXT("PowerbarRightBorder"));
        const auto Meter = Manager->FindElementUnder(Jump->ElementName, TEXT("Powerbar"));
        if (TestTrue(TEXT("Jump meter has a right grip and track"), Right && Meter))
        {
            const FVector2D StartEdge = FVector2D(Right->GetScreenOrigin()) + FVector2D(2, 2);
            const int32 OldWidth = Jump->Width, OldTrack = Meter->Width;
            TestEqual(TEXT("Jump right edge offers horizontal resizing"), Manager->GetWindowCursor(StartEdge, View), EMouseCursor::ResizeLeftRight);
            Manager->NotifyMouseDown(StartEdge, View, EKeys::LeftMouseButton);
            Manager->NotifyMouseMove(StartEdge - FVector2D(80, 0), View);
            Manager->NotifyMouseUp(StartEdge - FVector2D(80, 0), View, EKeys::LeftMouseButton);
            TestEqual(TEXT("Jump meter frame follows the right grip"), Jump->Width, OldWidth - 80);
            TestEqual(TEXT("Jump meter fill track follows the frame"), Meter->Width, OldTrack - 80);
        }
        const FString SavedJump=Manager->ExportScreenLayout();
        Jump->UserDragX=Jump->UserDragY=0;Jump->RecomputeLayoutOffset();
        Manager->ImportScreenLayout(SavedJump,Error);
        TestEqual(TEXT("Jump position round-trips through retail saveui/loadui"),Manager->ExportScreenLayout(),SavedJump);
        Manager->SetUiLocked(true);
        const FVector2D LockedStart=FVector2D(Grip->GetScreenOrigin())+FVector2D(10,2);
        TestEqual(TEXT("Locked jump meter has no drag cursor"),Manager->GetWindowCursor(LockedStart,View),EMouseCursor::Default);
        Jump->bVisible=false;
    }
    Manager->SetUiLocked(true); Hidden->bVisible = false;
    Manager->SetDesktopWorldViewEnabled(true);
    const FString Retail = TEXT("<CHAT> X:35 Y: 640 W: 520 H: 240\n<TBAR> X:1500 Y: 920 W: 310 H: 132\n")
        TEXT("<FCH1> X:5000 Y: -40 W: 450 H: 180\n<VITS> X:90 Y: 35 W: 160 H: 500\n<RADA> X:1600 Y: 25 W: 120 H: 140\n")
        TEXT("<SBOX> X:300 Y: 50 W: 700 H: 500\n<UNKNOWN> X:0 Y:0 W:1 H:1\n");
    TestTrue(TEXT("Retail layout imports"), Manager->ImportScreenLayout(Retail, Error));
    TestEqual(TEXT("Chat placement"), FIntPoint(Chat->GetDrawX(), Chat->GetDrawY()), FIntPoint(35,640));
    TestEqual(TEXT("Chat resize"), FIntPoint(Chat->Width, Chat->Height), FIntPoint(520,240));
    TestEqual(TEXT("Two shortcut rows restored"), Toolbar->Height, 132);
    TestEqual(TEXT("Fixed-height vitals cannot be stretched vertically"), Vitals->Height, 58);
    TestEqual(TEXT("Hidden window clamped horizontally"), Hidden->GetDrawX(), 1470);
    TestEqual(TEXT("Hidden window clamped vertically"), Hidden->GetDrawY(), 0);
    TestFalse(TEXT("Layout load does not open hidden chat"), bool(Hidden->bVisible));
    TestTrue(TEXT("Loading does not change lock preference"), Manager->IsUiLocked());
    const FIntPoint Display(1920,1080);
    const FIntRect ImportedView(300,50,1000,550);
    TestEqual(TEXT("Desktop uses the imported world rectangle"), Manager->GetWorldViewRect(Display), ImportedView);
    TestTrue(TEXT("Empty margin blocks world clicks"), Manager->IsCanvasOverUI(1200,400));
    TestFalse(TEXT("World interior passes clicks through to targeting"), Manager->IsCanvasOverUI(600,400));
    const auto TopLeft = Manager->FindElementUnder(TEXT("RootGameplay_SmartBox_Field"), TEXT("SmartBoxTopLeftCorner"));
    if (!TestTrue(TEXT("Locked world window hides its grip"), TopLeft && !TopLeft->bVisible)) return false;
    Manager->SetUiLocked(false);
    const FVector2D P = FVector2D(ImportedView.Min) + FVector2D(1,1);
    TestEqual(TEXT("World corner advertises two-axis resizing"), Manager->GetWindowCursor(P,FVector2D(Display)), EMouseCursor::ResizeSouthEast);
    Manager->NotifyMouseDown(P,FVector2D(Display),EKeys::LeftMouseButton);
    Manager->NotifyMouseMove(P+FVector2D(60,40),FVector2D(Display));
    Manager->NotifyMouseUp(P+FVector2D(60,40),FVector2D(Display),EKeys::LeftMouseButton);
    TestEqual(TEXT("Moving the near edges preserves the opposite corner"), Manager->GetWorldViewRect(Display), FIntRect(360,90,1000,550));
    Manager->SetUiLocked(true);
    Manager->ImportScreenLayout(Retail,Error);
    Manager->SetDesktopWorldViewEnabled(false);
    TestEqual(TEXT("VR retains the complete view"), Manager->GetWorldViewRect(Display), FIntRect(FIntPoint::ZeroValue, Display));
    TestFalse(TEXT("VR hides world-window handles"), bool(TopLeft->bVisible));
    Manager->SetDesktopWorldViewEnabled(true);
    const FString Snapshot = Manager->ExportScreenLayout();
    TArray<FRect> Rects;
    TestTrue(TEXT("Export uses readable retail format"), Parse(Snapshot, Rects, Error));
    TestEqual(TEXT("All retail window tags exported"), Rects.Num(), 16);
    TestFalse(TEXT("Malformed later line prevents partial application"), Manager->ImportScreenLayout(TEXT("<CHAT> X:0 Y:0 W:500 H:200\n<TBAR> X:1 Y:2 W:no H:132\n"), Error));
    TestEqual(TEXT("Invalid load leaves all windows untouched"), Manager->ExportScreenLayout(), Snapshot);
    TestFalse(TEXT("Overflow rejected before mutation"), Manager->ImportScreenLayout(TEXT("<CHAT> X:9999999999999999999 Y:0 W:500 H:200"), Error));
    Manager->ImportScreenLayout(TEXT("<TBAR> X:1500 Y:920 W:310 H:100"), Error);
    TestEqual(TEXT("One shortcut row restored"), Toolbar->Height, 100);
    TestTrue(TEXT("Named snapshot round trip"), Manager->ImportScreenLayout(Snapshot, Error));
    TestEqual(TEXT("Round trip preserves geometry"), Manager->ExportScreenLayout(), Snapshot);
    Manager->ApplyEdgeAnchoredLayout(1920,1080);
    TestEqual(TEXT("Next layout tick preserves loaded geometry"), Manager->ExportScreenLayout(), Snapshot);
    Radar->UserDragX = 0; Radar->RecomputeLayoutOffset();
    Manager->LoadFloatyLayout();
    TestEqual(TEXT("Radar position persists in ordinary layout cache"), Radar->GetDrawX(), 1600);
    const auto RadarGrip=Manager->FindElementUnder(TEXT("RootGameplay_Radar_Field"),TEXT("RadarDrag"));
    TestTrue(TEXT("Radar retains its native circular grip"),RadarGrip.IsValid());
    if (RadarGrip)
    {
        Manager->SetUiLocked(false);
        TestTrue(TEXT("Unlocked radar exposes its drag grip"),bool(RadarGrip->bVisible));
        const FVector2D View(1920,1080);
        const FVector2D Start=FVector2D(RadarGrip->GetScreenOrigin())+FVector2D(RadarGrip->Width,RadarGrip->Height)*.5;
        const FIntPoint Before(Radar->GetDrawX(),Radar->GetDrawY());
        TestEqual(TEXT("Radar advertises dragging before mouse down"),Manager->GetWindowCursor(Start,View),EMouseCursor::CardinalCross);
        Manager->NotifyMouseDown(Start,View,EKeys::LeftMouseButton);
        Manager->NotifyMouseMove(Start+FVector2D(-120,75),View);
        Manager->NotifyMouseUp(Start+FVector2D(-120,75),View,EKeys::LeftMouseButton);
        TestEqual(TEXT("Radar grip moves the whole radar"),FIntPoint(Radar->GetDrawX(),Radar->GetDrawY()),Before+FIntPoint(-120,75));
        Radar->UserDragX=Radar->UserDragY=0;Radar->RecomputeLayoutOffset();Manager->LoadFloatyLayout();
        TestEqual(TEXT("Dragged radar position survives a layout reload"),FIntPoint(Radar->GetDrawX(),Radar->GetDrawY()),Before+FIntPoint(-120,75));
        Manager->SetUiLocked(true);
        TestFalse(TEXT("Retail hides the radar grip when locked"),bool(RadarGrip->bVisible));
    }
    auto* FreshManager = NewObject<UACEUIElementManager>(); FreshManager->Initialize();
    auto* FreshLayout = NewObject<UACEUILayoutResolver>(); FreshLayout->Initialize(Dat, FreshManager);
    TestTrue(TEXT("Fresh gameplay layout loads"), FreshLayout->LoadLayout(ACEUI::LayoutId::ClassicGameplay));
    FreshManager->SetDesktopWorldViewEnabled(true);
    FreshManager->ApplyEdgeAnchoredLayout(1920,1080);
    TestEqual(TEXT("World view restores after initial 800x600 layout"), FreshManager->GetWorldViewRect(Display), ImportedView);
    FreshManager->ApplyEdgeAnchoredLayout(800,600);
    TestTrue(TEXT("World view fits the smaller desktop"), FIntRect(0,0,800,600).Contains(FreshManager->GetWorldViewRect({800,600}).Max - FIntPoint(1,1)));
    FreshManager->ApplyEdgeAnchoredLayout(640,480);
    const auto SmallView = FreshManager->FindElementByName(TEXT("RootGameplay_SmartBox_Field"));
    TestEqual(TEXT("Small desktop keeps world grips on the drawable canvas"), SmallView->GetScreenOrigin() + FIntPoint(SmallView->Width, SmallView->Height),
        FreshManager->GetWorldViewRect(FIntPoint(640,480)).Max);
    FreshManager->ApplyEdgeAnchoredLayout(1920,1080);
    TestEqual(TEXT("Resolution round trip recovers the world layout"), FreshManager->GetWorldViewRect(Display), ImportedView);
    FreshManager->SetUiLocked(false);
    for (const auto& Root : FreshManager->GetSyntheticRoot()->Children)
    for (const auto& Window : Root->Children)
    for (const auto& GripNode : Window->Children)
    {
        if (GripNode->Type == ACEUI::ElementType::Resizebar && !GripNode->ElementName.EndsWith(TEXT("_Locked"))
            && (GripNode->bResizeLeft || GripNode->bResizeRight || GripNode->bResizeTop || GripNode->bResizeBottom))
            TestTrue(*FString::Printf(TEXT("%s accepts its authored %s handle"), *Window->ElementName, *GripNode->ElementName),
                UACEUIElementManager::IsFloatyResizeHandle(GripNode));
    }
    FreshManager->SetUiLocked(true);
    const auto FreshChat = FreshManager->FindElementByName(TEXT("RootGameplay_FloatyMainChat_Field"));
    TestEqual(TEXT("Fresh session keeps saved chat size"), FIntPoint(FreshChat->Width,FreshChat->Height), FIntPoint(520,240));
    TestEqual(TEXT("Fresh session keeps saved chat position"), FIntPoint(FreshChat->GetDrawX(),FreshChat->GetDrawY()), FIntPoint(35,640));
    TestEqual(TEXT("Fresh session keeps two-row hotbar"), FreshManager->FindElementByName(TEXT("RootGameplay_FloatyToolbar_Field"))->Height,132);
    const auto FreshRadar=FreshManager->FindElementByName(TEXT("RootGameplay_Radar_Field"));
    TestEqual(TEXT("Fresh session keeps dragged radar position"),FIntPoint(FreshRadar->GetDrawX(),FreshRadar->GetDrawY()),FIntPoint(1480,100));
    FreshManager->Shutdown();

    auto* Client = NewObject<UACEClientSubsystem>(GI); Client->Session = MakeShared<FACESession>();
    auto& Session = *Client->Session; Session.State = EACESessionState::InWorld; Session.PlayerGuid = 0x50001000;
    Session.ServerName = TEXT("UILayoutRegression") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
    FACEWorldObject Player; Player.Guid = Session.PlayerGuid; Player.Name = TEXT("TestCharacter");
    Session.WorldObjects.Add(Session.PlayerGuid, Player);
    auto* Binder = NewObject<UACEUIGameplayBinder>(); Binder->Client = Client; Binder->Manager = Manager;
    const FString Stem = TEXT("uitest") + FGuid::NewGuid().ToString(EGuidFormats::Digits).Left(8);
    const FString NamedPath = FPaths::ProjectSavedDir()/TEXT("UILayouts")/(Stem + TEXT(".txt"));
    FString AutoPath; TestTrue(TEXT("Automatic path available"), Binder->GetAutoUILayoutPath(AutoPath));
    ON_SCOPE_EXIT { IFileManager::Get().Delete(*NamedPath); IFileManager::Get().Delete(*AutoPath); Manager->Shutdown(); Dat->Deinitialize(); };
    const FString BeforePeek = Manager->ExportScreenLayout();
    Binder->ToggleMainChatExpanded();
    TestTrue(TEXT("Bottom chat peek grows upward"), Chat->Height > 240 && Chat->GetDrawY() < 640);
    TestEqual(TEXT("Export excludes peek size and displacement"), Manager->ExportScreenLayout(), BeforePeek);
    TestTrue(TEXT("Slash save consumed locally"), Binder->TryDispatchChatCommand(TEXT("/saveui ") + Stem));
    TestTrue(TEXT("Named snapshot saved"), IFileManager::Get().FileExists(*NamedPath));
    TestTrue(TEXT("Saving does not collapse the visible peek"), Chat->ChatPeekRestore.IsSet() && Chat->Height > 240);
    Chat->UserDragX += 55; Chat->RecomputeLayoutOffset();
    TestTrue(TEXT("At-sign load consumed locally"), Binder->TryDispatchChatCommand(TEXT("@loadui ") + Stem));
    TestEqual(TEXT("Named command restored chat"), Chat->GetDrawX(), 35);
    TestEqual(TEXT("Named save while peeking preserves normal height"), Chat->Height, 240);
    TestEqual(TEXT("Named save while peeking preserves normal position"), Chat->GetDrawY(), 640);
    TestFalse(TEXT("Loading a layout cancels stale peek state"), Chat->ChatPeekRestore.IsSet());
    Binder->ToggleMainChatExpanded();
    Binder->TryDispatchChatCommand(TEXT("/saveautoui"));
    TestTrue(TEXT("Automatic snapshot saved"), IFileManager::Get().FileExists(*AutoPath));
    FString Before; Load(AutoPath, Before, Error);
    Chat->UserDragX += 99; Chat->RecomputeLayoutOffset(); Manager->SaveFloatyLayout();
    FString After; Load(AutoPath, After, Error);
    TestEqual(TEXT("Dragging does not overwrite explicit auto snapshot"), After, Before);
    Binder->UpdateAutoUILayout();
    TestEqual(TEXT("First character context automatically restores snapshot"), Chat->GetDrawX(), 35);
    TestEqual(TEXT("Automatic snapshot also excludes peek height"), Chat->Height, 240);
    TestFalse(TEXT("Automatic restore clears peek state"), Chat->ChatPeekRestore.IsSet());
    Chat->UserDragX += 20; Chat->RecomputeLayoutOffset(); Binder->UpdateAutoUILayout();
    TestEqual(TEXT("Ordinary HUD ticks do not keep reloading"), Chat->GetDrawX(), 55);
    Binder->TryDispatchChatCommand(TEXT("/loadautoui"));
    TestEqual(TEXT("Manual auto reload"), Chat->GetDrawX(), 35);
    Manager->ApplyEdgeAnchoredLayout(1280,720); Binder->UpdateAutoUILayout();
    FString SmallPath; Binder->GetAutoUILayoutPath(SmallPath);
    TestNotEqual(TEXT("Effective UI resolution isolates auto snapshot"), SmallPath, AutoPath);
    Manager->ApplyEdgeAnchoredLayout(1920,1080); Binder->UpdateAutoUILayout();
    TestEqual(TEXT("Returning to saved resolution restores chat"), Chat->GetDrawX(), 35);
    Session.WorldObjects[Session.PlayerGuid].Name = TEXT("OtherCharacter");
    FString OtherPath; Binder->GetAutoUILayoutPath(OtherPath);
    TestNotEqual(TEXT("Different character uses a different file"), OtherPath, AutoPath);
    Session.ServerName += TEXT("Other"); Binder->GetAutoUILayoutPath(SmallPath);
    TestNotEqual(TEXT("Different server uses a different file"), SmallPath, OtherPath);
    TestEqual(TEXT("UI commands create no server packets"), Session.CachedC2SPackets.Num(), 0);
    TestTrue(TEXT("Missing layout command is handled locally"), Binder->TryDispatchChatCommand(TEXT("/loadui no_such_layout")));
    Binder->TryDispatchChatCommand(TEXT("/lockui")); TestFalse(TEXT("Retail lock command toggles"), Manager->IsUiLocked());
    if(RadarGrip)
    {
        // Pointer capture remains live outside the viewport on Windows/Linux.
        const FVector2D View(1920,1080);
        const auto Drag=[&](FVector2D Delta)
        {
            Manager->BringFloatyToFront(Radar);
            const FVector2D Start=FVector2D(RadarGrip->GetScreenOrigin())+FVector2D(RadarGrip->Width,RadarGrip->Height)*.5;
            Manager->NotifyMouseDown(Start,View,EKeys::LeftMouseButton);
            Manager->NotifyMouseMove(Start+Delta,View);
            Manager->NotifyMouseUp(Start+Delta,View,EKeys::LeftMouseButton);
        };
        Drag(FVector2D(-5000,-5000));
        TestEqual(TEXT("Constrained retail drag stops at top/left edges"),FIntPoint(Radar->GetDrawX(),Radar->GetDrawY()),FIntPoint::ZeroValue);
        Drag(FVector2D(5000,5000));
        TestEqual(TEXT("Constrained retail drag includes the whole window"),FIntPoint(Radar->GetDrawX()+Radar->Width,Radar->GetDrawY()+Radar->Height),FIntPoint(1920,1080));
        ACERuntimeOptions::Set(TEXT("ConstrainUIWindows"),0);
        Drag(FVector2D(-2500,-1500));const FIntPoint Offscreen(Radar->GetDrawX(),Radar->GetDrawY());
        TestTrue(TEXT("Disabled bounds allow offscreen retail placement"),Offscreen.X<0&&Offscreen.Y<0);
        Manager->ApplyEdgeAnchoredLayout(1920,1080);
        TestEqual(TEXT("Reflow respects allowed offscreen placement"),FIntPoint(Radar->GetDrawX(),Radar->GetDrawY()),Offscreen);
        const FString FreeLayout=Manager->ExportScreenLayout();
        Manager->ImportScreenLayout(FreeLayout,Error);
        TestEqual(TEXT("Allowed offscreen placement survives layout import"),FIntPoint(Radar->GetDrawX(),Radar->GetDrawY()),Offscreen);
        ACERuntimeOptions::Set(TEXT("ConstrainUIWindows"),1);
        Manager->ApplyEdgeAnchoredLayout(1920,1080);
        TestEqual(TEXT("Enabling bounds recovers retail windows"),FIntPoint(Radar->GetDrawX(),Radar->GetDrawY()),FIntPoint::ZeroValue);
    }
    // The square is a temporary reading aid, even when a separate action saves
    // every window, or the HUD is destroyed by logout while it is still open.
    Manager->ImportScreenLayout(TEXT("<CHAT> X:35 Y:640 W:520 H:240"), Error);
    Binder->ToggleMainChatExpanded();
    Chat->UserResizeW += 80; UACEUIElementManager::ApplyFloatyResizeLayout(Chat);
    Manager->SetUiLocked(!Manager->IsUiLocked());
    Manager->LoadFloatyLayout();
    TestEqual(TEXT("Normal layout save retains intentional width changes during peek"), Chat->Width, 600);
    TestEqual(TEXT("Normal layout reload excludes peek height"), Chat->Height, 240);
    TestEqual(TEXT("Normal layout reload excludes peek position"), Chat->GetDrawY(), 640);
    TestFalse(TEXT("Normal layout reload clears peek state"), Chat->ChatPeekRestore.IsSet());
    Binder->ToggleMainChatExpanded(); Binder->ToggleMainChatExpanded();
    TestEqual(TEXT("Next expand/collapse restores loaded geometry"), FIntPoint(Chat->GetDrawY(), Chat->Height), FIntPoint(640,240));
    Manager->ImportScreenLayout(TEXT("<CHAT> X:35 Y:40 W:600 H:240"), Error);
    const FString TopLayout = Manager->ExportScreenLayout();
    Binder->ToggleMainChatExpanded();
    TestTrue(TEXT("Top chat peek grows downward"), Chat->Height > 240 && Chat->GetDrawY() == 40);
    TestEqual(TEXT("Top chat export excludes peek too"), Manager->ExportScreenLayout(), TopLayout);
    Manager->ImportScreenLayout(TEXT("<CHAT> X:35 Y:640 W:600 H:240"), Error);
    Binder->ToggleMainChatExpanded();
    Manager->ApplyEdgeAnchoredLayout(1280,720);
    Manager->ApplyEdgeAnchoredLayout(1920,1080);
    Manager->SaveFloatyLayout();
    Manager->Shutdown();
    auto* LoginManager = NewObject<UACEUIElementManager>(); LoginManager->Initialize();
    auto* LoginLayout = NewObject<UACEUILayoutResolver>(); LoginLayout->Initialize(Dat, LoginManager);
    TestTrue(TEXT("Gameplay reloads after logout while peeking"), LoginLayout->LoadLayout(ACEUI::LayoutId::ClassicGameplay));
    LoginManager->ApplyEdgeAnchoredLayout(1920,1080);
    const auto LoginChat = LoginManager->FindElementByName(TEXT("RootGameplay_FloatyMainChat_Field"));
    if (TestTrue(TEXT("Fresh login has main chat"), LoginChat.IsValid()))
    {
        TestEqual(TEXT("Logout during peek keeps normal size"), FIntPoint(LoginChat->Width,LoginChat->Height), FIntPoint(600,240));
        TestEqual(TEXT("Logout during peek keeps normal position"), FIntPoint(LoginChat->GetDrawX(),LoginChat->GetDrawY()), FIntPoint(35,640));
        TestFalse(TEXT("Fresh login starts without a peek"), LoginChat->ChatPeekRestore.IsSet());
    }
    LoginManager->Shutdown();
    return true;
}
#endif
