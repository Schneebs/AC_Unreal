#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "Misc/Paths.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/FileHelper.h"
#include "Async/TaskGraphInterfaces.h"
#include "HAL/FileManager.h"
#include "ACEClientSubsystem.h"
#include "ACEPlayerController.h"
#include "ACESession.h"
#include "Mobile/ACEMobileSettings.h"
#include "Mods/ACEPluginSubsystem.h"
#include "Mods/ACEPluginDesktop.h"
#include "Mods/ACEPluginVM.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/GameViewportClient.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "Framework/Application/SlateApplication.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Widgets/Text/STextBlock.h"
#include "Widgets/Views/SListView.h"
#include "Widgets/SOverlay.h"
#include "Widgets/SVirtualWindow.h"

namespace
{
    TSharedPtr<SWidget> FindPluginControl(const TSharedRef<SWidget>& Widget,FName Tag)
    {
        if(Widget->GetTag()==Tag)return Widget;
        auto* Children=Widget->GetChildren();
        for(int32 Index=0;Index<Children->Num();++Index)
            if(auto Found=FindPluginControl(Children->GetChildAt(Index),Tag))return Found;
        return nullptr;
    }
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEPluginWindowTest,"ACE.Plugins.WindowLaunchAndLifecycle",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::ClientContext|EAutomationTestFlags::EngineFilter)
bool FACEPluginWindowTest::RunTest(const FString&)
{
    if(!FSlateApplication::IsInitialized())
    {
        AddError(TEXT("Plugin window regression requires Slate."));return false;
    }
    if(FParse::Param(FCommandLine::Get(),TEXT("ACEMobile")))
    {
        AddWarning(TEXT("Desktop plugin window regression skipped in forced mobile mode."));return true;
    }
    auto* MobileDefaults=GetMutableDefault<UACEMobilePlatformSettings>();
    TGuardValue<bool> MobileModeGuard(MobileDefaults->bEnabled, false);

    const auto Values=UWorld::InitializationValues().AllowAudioPlayback(false).CreatePhysicsScene(false).CreateNavigation(false).CreateAISystem(false);
    auto* World=UWorld::CreateWorld(EWorldType::Game,false,NAME_None,nullptr,true,ERHIFeatureLevel::Num,&Values);
    auto* GI=NewObject<UGameInstance>(GEngine);GI->InitializeStandalone();auto* Dummy=GI->GetWorld();
    auto& Context=*GI->GetWorldContext();Context.SetCurrentWorld(World);World->SetGameInstance(GI);Dummy->DestroyWorld(false);
    auto* PC=World->SpawnActor<AACEPlayerController>();auto* LP=NewObject<ULocalPlayer>(GEngine);
    LP->PlayerController=PC;GI->AddLocalPlayer(LP,FPlatformUserId::CreateFromInternalId(0));PC->SetPlayer(LP);World->AddController(PC);
    auto* Client=GI->GetSubsystem<UACEClientSubsystem>();auto& Session=*Client->GetSession();
    auto* Host=GI->GetSubsystem<UACEPluginSubsystem>();
    const FString Root=FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir()/TEXT("Automation")/(TEXT("PluginWindows-")+FGuid::NewGuid().ToString(EGuidFormats::Digits)));
    Host->StorageRoot=Root;Host->Settings=MakeShared<FJsonObject>();Host->Discover();
    for(const auto& Plugin:Host->Plugins)Plugin->Enabled=Plugin->Id==TEXT("waypoint");
    Host->SetWaypointOption(TEXT("arrow"),false);Host->SetWaypointOption(TEXT("dungeon_overlay"),false);
    auto Generic=MakeShared<FACEClientPlugin>();Generic->Id=TEXT("windowtest");Generic->Name=TEXT("Window test");Generic->Enabled=true;
    Generic->Manifest=MakeShared<FJsonObject>();Generic->Profile=MakeShared<FJsonObject>();Host->Plugins.Add(Generic);

    // Exercise the actual manager callback with a local controller and viewport;
    // a bare GameInstance instead takes the login manager's embedded-panel path.
    auto Window=SNew(SVirtualWindow).Size(FVector2D(1280,900));auto Content=SNew(SOverlay);Window->SetContent(Content);
    auto* Viewport=NewObject<UGameViewportClient>(GEngine);Viewport->Init(Context,GI,false);
    Context.GameViewport=Viewport;LP->ViewportClient=Viewport;
    PRAGMA_DISABLE_DEPRECATION_WARNINGS
    Viewport->SetViewportOverlayWidget(Window,Content);
    PRAGMA_ENABLE_DEPRECATION_WARNINGS
    ON_SCOPE_EXIT
    {
        MobileDefaults->bEnabled=false;Session.State=EACESessionState::Disconnected;
        Host->CloseDesktopPluginManager(false);Host->RemoveDesktopDock();Viewport->RemoveAllViewportWidgets();
        LP->ViewportClient=nullptr;Context.GameViewport=nullptr;
        GI->Shutdown();World->DestroyWorld(false);IFileManager::Get().DeleteDirectory(*Root,false,true);
    };
    Session.State=EACESessionState::InWorld;
    TestTrue(TEXT("Fixture uses the real desktop launch path"),GI->GetFirstLocalPlayerController()==PC&&GI->GetGameViewportClient()==Viewport&&!PC->IsMobileActive()&&!PC->IsVRActive());

    auto Click=[&](const TSharedRef<SWidget>& Manager,const TCHAR* Id)
    {
        const auto Control=FindPluginControl(Manager,FName(*(TEXT("PluginOpen.")+FString(Id))));
        if(!TestTrue(*FString::Printf(TEXT("Manager contains Open for %s"),Id),Control.IsValid()))return false;
        if(!TestTrue(*FString::Printf(TEXT("Open for %s is enabled"),Id),Control->IsEnabled()))return false;
        StaticCastSharedPtr<SButton>(Control)->SimulateClick();return true;
    };
    auto OpenManager=[&]() -> TSharedPtr<SACEPluginDesktop>
    {
        if(!Host->DesktopPanel)Host->TogglePanel();
        TestTrue(TEXT("Plugin Manager opens in the fixture viewport"),Host->DesktopPanel.IsValid());
        return Host->DesktopPanel;
    };

    if(!TestTrue(TEXT("Map entry opens its first desktop frame"),Host->OpenPluginWindow(TEXT("waypoint.map"))))return false;
    const auto Dock=Host->DesktopDock;const auto MapWidget=Dock->Windows.FindChecked(TEXT("waypoint.map")).Widget;
    {
        auto UCM=Host->Find(TEXT("ucm"));
        if(!TestTrue(TEXT("UCM available for meta view fixture"),UCM.IsValid()))return false;
        UCM->Enabled=true;UCM->Running=true;
        auto Control=MakeShared<FJsonObject>();
        Control->SetStringField(TEXT("type"),TEXT("button"));
        Control->SetStringField(TEXT("name"),TEXT("start"));
        Control->SetStringField(TEXT("text"),TEXT("Start crafting"));
        auto View=MakeShared<FJsonObject>();
        View->SetStringField(TEXT("name"),TEXT("Craft"));
        auto Second=MakeShared<FJsonObject>(*Control);Second->SetStringField(TEXT("text"),TEXT("Second action"));
        View->SetArrayField(TEXT("controls"),{MakeShared<FJsonValueObject>(Control),MakeShared<FJsonValueObject>(Second)});
        UCM->MetaViews={MakeShared<FJsonValueObject>(View)};
        ++UCM->MetaViewRevision;Dock->SyncMetaViews();
        const FString Id=TEXT("__ucm_view.Craft");
        if(!TestTrue(TEXT("Named meta view opened on desktop"),Dock->IsOpen(Id)))return false;
        const auto Original=Dock->Windows.FindChecked(Id).Widget;
        auto Button=StaticCastSharedPtr<SButton>(FindPluginControl(Original.ToSharedRef(),TEXT("MetaControl.1")));
        if(!TestTrue(TEXT("Meta window renders its named button"),Button.IsValid()))return false;
        const int32 Before=UCM->PluginEvents.Num();
        Button->SimulateClick();
        if(!TestTrue(TEXT("Click reaches UCM"),UCM->PluginEvents.Num()==Before+1))return false;
        auto Event=UCM->PluginEvents.Last()->AsObject();
        TestTrue(TEXT("Click identifies view and control"),Event->GetStringField(TEXT("type"))==TEXT("meta_view_click") &&
            Event->GetStringField(TEXT("view"))==TEXT("Craft") && Event->GetStringField(TEXT("control"))==TEXT("start"));
        TestEqual(TEXT("First button carries first ordinal"),Event->GetNumberField(TEXT("control_index")),1.);
        auto Twin=StaticCastSharedPtr<SButton>(FindPluginControl(Original.ToSharedRef(),TEXT("MetaControl.2")));
        if(!TestTrue(TEXT("Duplicate name renders a second independently clickable button"),Twin.IsValid()))return false;
        Twin->SimulateClick();
        TestEqual(TEXT("Second duplicate retains its own ordinal"),UCM->PluginEvents.Last()->AsObject()->GetNumberField(TEXT("control_index")),2.);
        Host->SendMetaViewEvent(TEXT("meta_view_click"),TEXT("Craft"),TEXT("start"),3);
        TestEqual(TEXT("Nonexistent control index is ignored"),UCM->PluginEvents.Num(),Before+2);
        {
            auto Mini=MakeShared<FACEClientPlugin>();
            Mini->Id=TEXT("utilitybelt");Mini->Provides.Add(TEXT("mini_window"));Mini->Api=2;Mini->Companion=true;Mini->Enabled=true;Mini->Running=true;
            Mini->Permissions.Add(TEXT("ui"));Mini->Profile=MakeShared<FJsonObject>();Mini->Manifest=MakeShared<FJsonObject>();
            Host->Plugins.Insert(Mini,0);
            ON_SCOPE_EXIT {Host->Plugins.RemoveSingle(Mini);Dock->SyncMetaViews();};
            auto Def=MakeShared<FJsonObject>(*View);Def->SetStringField(TEXT("name"),TEXT("MiniRemoteV"));
            auto Output=MakeShared<FJsonObject>();Output->SetArrayField(TEXT("meta_views"),{MakeShared<FJsonValueObject>(Def)});
            FString Error;
            if(!TestTrue(TEXT("Companion publishes its independent MiniRemote"),Host->ApplyPublicOutput(*Mini,Output,Error)))return false;
            Mini->Permissions.Remove(TEXT("ui"));
            TestFalse(TEXT("MiniRemote requires UI permission"),Host->ApplyPublicOutput(*Mini,Output,Error));
            Mini->Permissions.Add(TEXT("ui"));
            auto Foreign=MakeShared<FJsonObject>(*Def);Foreign->SetStringField(TEXT("name"),TEXT("Craft"));
            auto Bad=MakeShared<FJsonObject>();Bad->SetArrayField(TEXT("meta_views"),{MakeShared<FJsonValueObject>(Foreign)});
            TestFalse(TEXT("UtilityBelt may publish only MiniRemote windows"),Host->ApplyPublicOutput(*Mini,Bad,Error));
            Dock->SyncMetaViews();
            const FString MiniId=TEXT("__mini_view.MiniRemoteV");
            if(!TestTrue(TEXT("MiniRemote opens beside UCM"),Dock->IsOpen(MiniId)&&Dock->IsOpen(Id)))return false;
            auto MiniButton=StaticCastSharedPtr<SButton>(FindPluginControl(Dock->Windows.FindChecked(MiniId).Widget.ToSharedRef(),TEXT("MetaControl.1")));
            if(!TestTrue(TEXT("MiniRemote button rendered"),MiniButton.IsValid()))return false;
            MiniButton->SimulateClick();
            TestTrue(TEXT("MiniRemote click delivered only to UB"),Mini->PluginEvents.Num()==1 && UCM->PluginEvents.Num()==Before+2);
            Mini->Running=false;Dock->SyncMetaViews();
            TestTrue(TEXT("Stopping UB leaves UCM window open"),!Dock->IsOpen(MiniId)&&Dock->IsOpen(Id));
        }
        auto Other=MakeShared<FJsonObject>(*View);
        Other->SetStringField(TEXT("name"),TEXT("Second"));
        UCM->MetaViews.Add(MakeShared<FJsonValueObject>(Other));
        ++UCM->MetaViewRevision;Dock->SyncMetaViews();
        TestTrue(TEXT("Opening second view preserves first frame"),Dock->IsOpen(TEXT("__ucm_view.Second")) &&
            Dock->Windows.FindChecked(Id).Widget==Original);
        UCM->MetaViews.RemoveAt(0);
        ++UCM->MetaViewRevision;Dock->SyncMetaViews();
        Button->SimulateClick();
        TestTrue(TEXT("Removed view discards stale clicks"),UCM->PluginEvents.Num()==Before+2);
        UCM->Running=false;Dock->SyncMetaViews();
        TestFalse(TEXT("Stopping policy removes its meta frames"),Dock->Windows.Contains(Id)||Dock->Windows.Contains(TEXT("__ucm_view.Second")));
        UCM->MetaViews.Reset();UCM->PluginEvents.Reset();
        TestEqual(TEXT("Fixture uses bundled UCM policy API"),int32(UCM->Api),1);
        const auto OriginalProfile=UCM->Profile;
        UCM->Profile=MakeShared<FJsonObject>(*OriginalProfile);
        UCM->Profile->SetArrayField(TEXT("vt_meta"),{});
        UCM->Player=Client->GetPlayerGuid();UCM->Server=Client->GetServerName();
        UCM->VM=MakeShared<FACEPluginVM>();
        FString Error;
        if(!UCM->VM->Load(TEXT(R"(local first=true
          return function(s)
            if first then first=false;return {meta_views={{name='RoundTrip',controls={{name='Ok',type='button',text='OK'}}}}} end
            for _,e in ipairs(s.events or {}) do
              if e.type=='meta_view_click' and e.view=='RoundTrip' and e.control=='Ok' and e.control_index==1 then
                return {meta_views={}}
              end
            end
          end)"),Error)){AddError(Error);return false;}
        UCM->NextAction=0;UCM->NextDecision=0;UCM->Running=true;
        Host->NextMaintenanceAt=FPlatformTime::Seconds()+60;
        Host->Tick(.016f);Dock->SyncMetaViews();
        const FString RoundTrip=TEXT("__ucm_view.RoundTrip");
        if(!TestTrue(TEXT("API 1 UCM tick publishes window"),Dock->IsOpen(RoundTrip)))return false;
        auto Ok=StaticCastSharedPtr<SButton>(FindPluginControl(Dock->Windows.FindChecked(RoundTrip).Widget.ToSharedRef(),TEXT("MetaControl.1")));
        if(!TestTrue(TEXT("Policy-created button exists"),Ok.IsValid()))return false;
        Ok->SimulateClick();
        Host->Tick(.016f);Dock->SyncMetaViews();
        TestTrue(TEXT("API 1 UCM consumed click and closed its last window"),UCM->Running && UCM->MetaViews.IsEmpty() &&
            UCM->PluginEvents.IsEmpty() && !Dock->IsOpen(RoundTrip));
        UCM->VM.Reset();UCM->Profile=OriginalProfile;UCM->Running=false;UCM->Enabled=false;
        Host->NextMaintenanceAt=0;
    }
    TestTrue(TEXT("Generic plugin opens in another frame"),Host->OpenPluginWindow(Generic->Id));
    const auto GenericWidget=Dock->Windows.FindChecked(Generic->Id).Widget;
    const auto Position=Dock->Windows.FindChecked(TEXT("waypoint.map")).Position;
    const auto Size=Dock->Windows.FindChecked(TEXT("waypoint.map")).Size;
    Host->SetPluginWindowPinned(TEXT("waypoint.map"),true);
    int32 ExpectedWindows=Dock->Windows.Num();
    {
        const auto Manager=OpenManager();if(!Manager)return false;
        const auto PreviousOrder=Dock->Windows.FindChecked(TEXT("waypoint.map")).Slot->GetZOrder();
        if(!Click(Manager.ToSharedRef(),TEXT("waypoint")))return false;
        TestTrue(TEXT("Manager Open raises the existing map frame"),Dock->Windows.FindChecked(TEXT("waypoint.map")).Slot->GetZOrder()>PreviousOrder);
        TestTrue(TEXT("Manager Open reuses the current map widget"),Dock->Windows.FindChecked(TEXT("waypoint.map")).Widget==MapWidget);
        TestFalse(TEXT("Manager Open does not create a second NAV frame"),Dock->Windows.Contains(TEXT("waypoint")));
        TestEqual(TEXT("Manager Open does not add a duplicate frame"),Dock->Windows.Num(),ExpectedWindows);
        TestTrue(TEXT("Manager Open keeps both aliases open"),Host->IsPluginWindowOpen(TEXT("waypoint"))&&Host->IsPluginWindowOpen(TEXT("waypoint.map")));
        TestEqual(TEXT("Manager Open preserves window position"),Dock->Windows.FindChecked(TEXT("waypoint.map")).Position,Position);
        TestEqual(TEXT("Manager Open preserves window size"),Dock->Windows.FindChecked(TEXT("waypoint.map")).Size,Size);
        TestTrue(TEXT("Manager Open preserves pin state"),Host->IsPluginWindowPinned(TEXT("waypoint.map")));
        TestFalse(TEXT("Manager launch closes the manager"),Host->DesktopPanel.IsValid());
        TestFalse(TEXT("Manager launch records the manager as closed"),Host->WasPluginWindowOpen(TEXT("__manager")));
    }
    // A retained/embedded manager has no desktop manager to close. Repeated
    // Open must never interpret closing it as a toggle that creates one.
    const auto StandaloneManager=Host->MakePanel();
    for(int32 Attempt=0;Attempt<3;++Attempt)
    {
        const auto PreviousOrder=Dock->Windows.FindChecked(TEXT("waypoint.map")).Slot->GetZOrder();
        if(!Click(StandaloneManager,TEXT("waypoint")))return false;
        TestFalse(TEXT("Standalone manager Open never creates a desktop manager"),Host->DesktopPanel.IsValid());
        TestTrue(TEXT("Repeated Open keeps the existing map visible and raises it"),Dock->IsOpen(TEXT("waypoint.map"))&&Dock->Windows.FindChecked(TEXT("waypoint.map")).Slot->GetZOrder()>PreviousOrder);
        TestTrue(TEXT("Repeated Open preserves widget identity"),Dock->Windows.FindChecked(TEXT("waypoint.map")).Widget==MapWidget);
        TestEqual(TEXT("Repeated Open keeps the same frame count"),Dock->Windows.Num(),ExpectedWindows);
    }
    Host->TogglePluginWindow(TEXT("waypoint"));
    TestFalse(TEXT("Alias toggle still hides the existing map"),Host->IsPluginWindowOpen(TEXT("waypoint.map")));
    if(!Click(StandaloneManager,TEXT("waypoint")))return false;
    TestTrue(TEXT("Manager reopens a hidden frame instead of rebuilding it"),Dock->IsOpen(TEXT("waypoint.map"))&&Dock->Windows.FindChecked(TEXT("waypoint.map")).Widget==MapWidget);
    TestEqual(TEXT("Reopening the hidden frame keeps its size"),Dock->Windows.FindChecked(TEXT("waypoint.map")).Size,Size);
    {
        const auto Manager=OpenManager();if(!Manager)return false;
        const auto PreviousOrder=Dock->Windows.FindChecked(Generic->Id).Slot->GetZOrder();
        if(!Click(Manager.ToSharedRef(),*Generic->Id))return false;
        TestTrue(TEXT("Manager raises an already-open ordinary plugin"),Dock->Windows.FindChecked(Generic->Id).Slot->GetZOrder()>PreviousOrder);
        TestTrue(TEXT("Ordinary plugin Open preserves the original widget"),Dock->Windows.FindChecked(Generic->Id).Widget==GenericWidget);
        TestFalse(TEXT("Ordinary plugin launch closes the manager"),Host->DesktopPanel.IsValid());
    }
    Host->TogglePluginWindow(Generic->Id);
    if(!Click(StandaloneManager,*Generic->Id))return false;
    TestTrue(TEXT("Ordinary plugin reopens with the same widget"),Dock->IsOpen(Generic->Id)&&Dock->Windows.FindChecked(Generic->Id).Widget==GenericWidget);
    {
        auto& Map=Dock->Windows.FindChecked(TEXT("waypoint.map"));
        auto& Tool=Dock->Windows.FindChecked(Generic->Id);
        Tool.Priority=2;
        Dock->SortWindowLayers();
        Dock->Raise(TEXT("waypoint.map"));
        TestTrue(TEXT("A forced VVS layer stays above a raised normal window"),Tool.Slot->GetZOrder()>Map.Slot->GetZOrder());
        Tool.Priority=-8;
        Dock->Raise(Generic->Id);
        TestTrue(TEXT("A ghosted VVS layer stays below a normal window"),Tool.Slot->GetZOrder()<Map.Slot->GetZOrder());
        Tool.Priority=0;
        Dock->SortWindowLayers();
        TestTrue(TEXT("Removing forced priority restores activation order"),Tool.Slot->GetZOrder()>Map.Slot->GetZOrder());
    }

    // Find route opens a distinct dock-owned window. Closing NAV/Map must not
    // destroy its buttons or their ability to navigate, and replanning reuses it.
    {
        const FString Atlas=Root/TEXT("route.xml");
        TestTrue(TEXT("Route window XML fixture is saved"),FFileHelper::SaveStringToFile(TEXT("<locations><loc name=\"Test portal\" type=\"Portal\" NS=\"0\" EW=\"1\" exitNS=\"0\" exitEW=\"55\"/><loc name=\"Test village\" type=\"Town\" NS=\"0\" EW=\"56\"/></locations>"),*Atlas));
        if(!TestTrue(TEXT("Route window imports atlas"),Host->ImportWaypointLocations(Atlas)))return false;
        FACEPosition Origin;Origin.CellId=0x7f7f0001;Origin.Location=FVector(84,84,0);Session.SetLocalPosition(Origin);
        auto SearchButton=StaticCastSharedPtr<SButton>(FindPluginControl(MapWidget.ToSharedRef(),TEXT("Waypoint.SearchLocations")));
        if(!TestTrue(TEXT("Main map exposes atlas search"),SearchButton.IsValid()))return false;
        SearchButton->SimulateClick();
        auto Search=StaticCastSharedPtr<SEditableTextBox>(FindPluginControl(MapWidget.ToSharedRef(),TEXT("Waypoint.AtlasSearch")));
        auto Results=StaticCastSharedPtr<SListView<TSharedPtr<FACEWaypointLandmark>>>(FindPluginControl(MapWidget.ToSharedRef(),TEXT("Waypoint.AtlasResults")));
        auto Plan=StaticCastSharedPtr<SButton>(FindPluginControl(MapWidget.ToSharedRef(),TEXT("Waypoint.FindRoute")));
        if(!TestTrue(TEXT("Route planning controls exist in main window"),Search&&Results&&Plan))return false;
        TestFalse(TEXT("Search presents a single route action"),FindPluginControl(MapWidget.ToSharedRef(),TEXT("Waypoint.ShowRoute")).IsValid());
        Search->SetText(FText::FromString(TEXT("Test village")));
        if(!TestEqual(TEXT("Route destination is selectable"),Results->GetItems().Num(),1))return false;
        Results->SetSelection(Results->GetItems()[0]);Plan->SimulateClick();
        const double Timeout=FPlatformTime::Seconds()+5;
        while(Host->WaypointItinerary.IsEmpty()&&FPlatformTime::Seconds()<Timeout)
        {FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread);FPlatformProcess::Sleep(.001f);}
        if(!TestTrue(TEXT("Successful Find route automatically opens independent route window"),Host->WaypointItinerary.Num()==2&&Dock->IsOpen(TEXT("waypoint.route"))))return false;
        const auto RouteFrame=Dock->Windows.FindChecked(TEXT("waypoint.route")).Widget;
        auto RoutePanel=FindPluginControl(RouteFrame.ToSharedRef(),TEXT("Waypoint.RoutePanel"));
        auto Step0=StaticCastSharedPtr<SButton>(FindPluginControl(RouteFrame.ToSharedRef(),TEXT("Waypoint.RouteStep.0")));
        auto Step1=StaticCastSharedPtr<SButton>(FindPluginControl(RouteFrame.ToSharedRef(),TEXT("Waypoint.RouteStep.1")));
        if(!TestTrue(TEXT("Detached route contains both navigation buttons"),RoutePanel&&Step0&&Step1))return false;
        Host->TogglePluginWindow(TEXT("waypoint"));Host->CloseDesktopPluginManager();
        TestTrue(TEXT("Closing primary Waypoint and manager leaves route usable"),!Dock->IsOpen(TEXT("waypoint"))&&Dock->IsOpen(TEXT("waypoint.route")));
        FVector2D Destination;uint32 Dungeon=0;
        Step0->SimulateClick();TestTrue(TEXT("Detached portal button points to entrance"),Host->GetWaypoint(Destination,Dungeon)&&Destination==FVector2D(1,0));
        Step1->SimulateClick();TestTrue(TEXT("Detached destination button works with main window closed"),Host->GetWaypoint(Destination,Dungeon)&&Destination==FVector2D(56,0));
        const auto RouteSize=Dock->Windows.FindChecked(TEXT("waypoint.route")).Size;
        const auto RoutePosition=Dock->Windows.FindChecked(TEXT("waypoint.route")).Position;
        const int32 WindowCount=Dock->Windows.Num();
        const auto Order=Dock->Windows.FindChecked(TEXT("waypoint.route")).Slot->GetZOrder();
        Host->SetWaypointItinerary({{FVector2D(23,9),TEXT("Replacement destination"),TEXT("Town"),{}}});
        TestTrue(TEXT("Replanning raises the existing route window"),Dock->Windows.FindChecked(TEXT("waypoint.route")).Slot->GetZOrder()>Order);
        TestTrue(TEXT("Replanning preserves route window identity, layout and main closed state"),Dock->Windows.Num()==WindowCount
            &&Dock->Windows.FindChecked(TEXT("waypoint.route")).Widget==RouteFrame&&!Dock->IsOpen(TEXT("waypoint"))
            &&Dock->Windows.FindChecked(TEXT("waypoint.route")).Size==RouteSize&&Dock->Windows.FindChecked(TEXT("waypoint.route")).Position==RoutePosition);
        Host->ClearWaypoint();Step1->SimulateClick();
        TestFalse(TEXT("An old button cannot navigate after the route was replaced"),Host->GetWaypoint(Destination,Dungeon));
        RoutePanel->Tick(FGeometry(),0,0);
        auto NewStep=StaticCastSharedPtr<SButton>(FindPluginControl(RouteFrame.ToSharedRef(),TEXT("Waypoint.RouteStep.0")));
        if(!TestTrue(TEXT("New route replaces buttons in place"),NewStep&&!FindPluginControl(RouteFrame.ToSharedRef(),TEXT("Waypoint.RouteStep.1"))))return false;
        NewStep->SimulateClick();TestTrue(TEXT("Updated route button uses new destination"),Host->GetWaypoint(Destination,Dungeon)&&Destination==FVector2D(23,9));
        Host->TogglePluginWindow(TEXT("waypoint.route"));Host->OpenPluginWindow(TEXT("waypoint"));
        TestFalse(TEXT("Reopening NAV does not reopen a deliberately closed route"),Dock->IsOpen(TEXT("waypoint.route")));
        const auto Revision=Host->WaypointItineraryRevision;
        auto Back=StaticCastSharedPtr<SButton>(FindPluginControl(MapWidget.ToSharedRef(),TEXT("Waypoint.AtlasBack")));
        if(!TestTrue(TEXT("Reopening Waypoint retains the atlas and its Back button"),Back.IsValid()))return false;
        Back->SimulateClick();
        auto ShowRoute=StaticCastSharedPtr<SButton>(FindPluginControl(MapWidget.ToSharedRef(),TEXT("Waypoint.ShowRoute")));
        if(!TestTrue(TEXT("Main window can reopen current route"),ShowRoute.IsValid()))return false;
        ShowRoute->SimulateClick();
        TestTrue(TEXT("Current directions reuses window without recalculating"),Dock->IsOpen(TEXT("waypoint.route"))
            &&Dock->Windows.FindChecked(TEXT("waypoint.route")).Widget==RouteFrame&&Host->WaypointItineraryRevision==Revision);
        Host->SetWaypointItinerary({});Host->ClearWaypoint();NewStep->SimulateClick();RoutePanel->Tick(FGeometry(),0,0);
        TestFalse(TEXT("Clearing a route invalidates old navigation callbacks"),Host->GetWaypoint(Destination,Dungeon));
        TestFalse(TEXT("Cleared route removes its old step controls"),FindPluginControl(RouteFrame.ToSharedRef(),TEXT("Waypoint.RouteStep.0")).IsValid());
        Host->TogglePluginWindow(TEXT("waypoint.route"));
        TestFalse(TEXT("An empty route cannot reopen stale directions"),Host->OpenPluginWindow(TEXT("waypoint.route")));
    }

    // Temporary presentation changes suspend the desktop surfaces rather than
    // marking the user's manager/window preferences as explicitly closed.
    for(bool MobileMode:{true,false})
    {
        if(!OpenManager())return false;
        TestTrue(TEXT("Open manager records its visibility before transition"),Host->WasPluginWindowOpen(TEXT("__manager")));
        if(MobileMode)MobileDefaults->bEnabled=true;else Session.State=EACESessionState::CharacterSelect;
        Host->UpdateDesktopDock();
        TestFalse(TEXT("Leaving desktop gameplay removes its plugin dock"),Host->DesktopDock.IsValid());
        TestFalse(TEXT("Leaving desktop gameplay removes its manager surface"),Host->DesktopPanel.IsValid());
        TestTrue(TEXT("Suspending the manager preserves its reopen preference"),Host->WasPluginWindowOpen(TEXT("__manager")));
        TestTrue(TEXT("Suspending preserves the primary map visibility preference"),Host->WasPluginWindowOpen(TEXT("waypoint.map")));
        MobileDefaults->bEnabled=false;Session.State=EACESessionState::InWorld;Host->UpdateDesktopDock();
        if(!TestTrue(TEXT("Returning to desktop restores dock and manager"),Host->DesktopDock.IsValid()&&Host->DesktopPanel.IsValid()))return false;
        TestTrue(TEXT("Returning restores one shared Waypoint interface"),Host->DesktopDock->IsOpen(TEXT("waypoint"))&&Host->DesktopDock->IsOpen(TEXT("waypoint.map"))&&!Host->DesktopDock->Windows.Contains(TEXT("waypoint")));
        TestTrue(TEXT("Returning preserves the map's pin state"),Host->IsPluginWindowPinned(TEXT("waypoint.map")));
        const auto RestoredManager=Host->DesktopPanel;Host->UpdateDesktopDock();
        TestTrue(TEXT("Repeated desktop refresh reuses the restored manager"),Host->DesktopPanel==RestoredManager);
    }
    Host->CloseDesktopPluginManager();Host->UpdateDesktopDock();
    TestFalse(TEXT("Explicitly closing the manager prevents automatic reopening"),Host->DesktopPanel.IsValid()||Host->WasPluginWindowOpen(TEXT("__manager")));
    return true;
}
#endif
