#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "Misc/FileHelper.h"
#include "Misc/ScopeExit.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformFileManager.h"
#include "Serialization/JsonSerializer.h"
#include "Mods/ACEUCMLog.h"
#include "Mods/ACEPluginSubsystem.h"
#include "Mods/ACEPluginFiles.h"
#include "Mods/ACEPluginDesktop.h"
#include "ACEClientSubsystem.h"
#include "ACESession.h"
#include "Engine/GameInstance.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "Slate/SceneViewport.h"
#include "Widgets/SViewport.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SCheckBox.h"
#include "Slate/WidgetRenderer.h"
#include "Engine/TextureRenderTarget2D.h"
#include "ImageUtils.h"
#include "RenderingThread.h"
#include "Widgets/Views/STableViewBase.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEUCMLogCleanupTest,"ACE.Plugins.UCMLogCleanup",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::ClientContext|EAutomationTestFlags::EngineFilter)
bool FACEUCMLogCleanupTest::RunTest(const FString&)
{
    const FString Root = FPaths::AutomationTransientDir() / FGuid::NewGuid().ToString(EGuidFormats::Digits);
    const FString Logs = Root / TEXT("Logs"), Plugins = Root / TEXT("ClientPlugins");
    IFileManager& Files = IFileManager::Get();
    ON_SCOPE_EXIT { Files.DeleteDirectory(*Root, false, true); };
    auto Write = [&](const FString& Dir, const TCHAR* Name)
    {
        const FString Path = Dir / Name;
        TestTrue(*FString::Printf(TEXT("Create fixture %s"), Name), ACEPluginFiles::SaveUtf8(Path, TEXT("12345")));
        return Path;
    };
    using namespace ACEPluginFiles;
    const FString Archive = Write(Logs, TEXT("ACUnreal-backup-2026.12.04-01.02.03.log"));
    const FString OtherArchive = Write(Logs, TEXT("ACUnreal_2-backup-2026.12.04-01.02.03.log"));
    const FString Active = Write(Logs, TEXT("ACUnreal.log"));
    const FString Closed = Write(Logs, TEXT("ACUnreal_3.log"));
    const FString Locked = Write(Logs, TEXT("ACUnreal-backup-2026.12.04-03.02.03.log"));
    const FString VR = Write(Logs, TEXT("VR-launch-20261204-010203-345.log"));
    const FString VRDir = Root / TEXT("LegacyVR"), Updates = Root / TEXT("Updates");
    const FString ExtraVR = Write(VRDir, TEXT("VR-launch-20261204-010204-345.log"));
    const FString Installer = Write(Updates, TEXT("installer.log"));
    const FString LegacyTemp = Write(Plugins, TEXT("ucm-log.json.tmp"));
    const FString Orphan = Write(Plugins, TEXT("ucm-log.json.0123456789abcdef0123456789abcdef.tmp"));
    const FString History = Write(Plugins, TEXT("ucm-log.json"));
    const FString Changed = Write(Logs, TEXT("ACUnreal_4.log"));
    const FString Fresh = Write(Logs, TEXT("ACUnreal_5.log"));
    const TArray<FString> Keep = {
        Active, Locked, Changed, Fresh,
        Write(VRDir, TEXT("ACUnreal.log")), Write(Updates, TEXT("update-result.txt")), Write(Updates, TEXT("other.log")),
        Write(Logs, TEXT("ACUnreal-backup-my-notes.log")), Write(Logs, TEXT("Chat-backup-2026.12.04-01.02.03.log")),
        Write(Logs, TEXT("VR-launch-personal.log")), Write(Logs, TEXT("ACUnreal_5.txt")),
        Write(Logs / TEXT("Nested"), TEXT("ACUnreal-backup-2026.12.04-01.02.03.log")),
        Write(Plugins, TEXT("settings.json")), Write(Plugins, TEXT("ucm-log.json.notes.tmp"))
    };
    const FDateTime Now = FDateTime::UtcNow();
    Files.SetTimeStamp(*LegacyTemp, Now - FTimespan::FromDays(3));
    FLogCleanup Young;
    Young.Scan(Logs, Plugins, Active, Now + FTimespan::FromHours(47));
    TestTrue(TEXT("Even a copied file with an old modification time needs 48 hours"), Young.Files.IsEmpty());

    const FDateTime Later = Now + FTimespan::FromHours(49);
    Files.SetTimeStamp(*Fresh, Later - FTimespan::FromHours(1));
    IPlatformFile& Platform = FPlatformFileManager::Get().GetPlatformFile();
    FLogCleanup Plan;
    Plan.Scan(Logs, Plugins, Active, Later, VRDir, Updates);
    TestEqual(TEXT("Only app-owned inactive logs are proposed"), Plan.Files.Num(), 11);
    TestTrue(TEXT("Scan does not delete"), Files.FileExists(*History) && Files.FileExists(*Archive));
    TestTrue(TEXT("Mark old archive read-only"), Platform.SetReadOnly(*Locked, true));
    TestTrue(TEXT("Replace a log while the prompt is open"), ACEPluginFiles::SaveUtf8(Changed, TEXT("new data")));
    TestTrue(TEXT("Approved old UCM history removed"), Plan.DeleteHistory());
    const FString Result = Plan.DeleteArchives();
    TestTrue(TEXT("Counts include history and skip a changed and read-only file"), Result.Contains(TEXT("Removed 9 old log files")) &&
        Result.Contains(FText::AsMemory(45).ToString()) && Result.Contains(TEXT("Skipped 2")));
    for (const FString& Path : {Archive, OtherArchive, LegacyTemp, Orphan, History, Closed, VR, ExtraVR, Installer})
        TestFalse(*FString::Printf(TEXT("Removed %s"), *Path), Files.FileExists(*Path));
    for (const FString& Path : Keep)
        TestTrue(*FString::Printf(TEXT("Preserved %s"), *Path), Files.FileExists(*Path));
    TestTrue(TEXT("Protected file kept its read-only flag"), Platform.IsReadOnly(*Locked));
    Platform.SetReadOnly(*Locked, false);

    FACEUCMLog Session;
    Session.Add(TEXT("Prior session"), TEXT(""), EACEUCMLogLevel::Error);
    TestTrue(TEXT("Load saved log"), Session.Save(History) && Session.Load(History));
    Session.Add(TEXT("New event"), TEXT(""), EACEUCMLogLevel::Info);
    Session.ForgetLoadedHistory();
    TestTrue(TEXT("Cleanup preserves current session and cannot re-save old events"),
        !Session.GetLastProblem() && Session.GetEntries().Num()==1 && Session.GetEntries()[0]->Message==TEXT("New event"));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACELogConsentTest,"ACE.Plugins.UCMLogConsent",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::ClientContext|EAutomationTestFlags::EngineFilter)
bool FACELogConsentTest::RunTest(const FString&)
{
    using namespace ACEPluginFiles;
    const FString Root = FPaths::AutomationTransientDir() / FGuid::NewGuid().ToString(EGuidFormats::Digits);
    ON_SCOPE_EXIT { IFileManager::Get().DeleteDirectory(*Root, false, true); };
    const FDateTime Now(2026,12,22,23,56,0);
    const FDateTime Due = Now + FTimespan::FromDays(2);
    const auto Policy = [&]{ return FLogPolicy::Load(Root); };
    TestTrue(TEXT("Default asks"), Policy().Due(Now) == ECleanupAction::Ask);
    TestTrue(TEXT("Decline once saved"), FLogPolicy::Answer(false,false,Now).Save(Root));
    TestTrue(TEXT("No prompt before 48 hours even across restarts"), Policy().Due(Due-FTimespan::FromSeconds(1))==ECleanupAction::Skip);
    TestTrue(TEXT("Prompt returns at 48 hours"), Policy().Due(Due)==ECleanupAction::Ask);
    TestTrue(TEXT("Yes once cannot authorize later deletions"), FLogPolicy::Answer(true,false,Now).Save(Root) && Policy().Due(Now)==ECleanupAction::Ask);
    TestTrue(TEXT("Save remembered yes"), FLogPolicy::Answer(true,true,Now).Save(Root));
    TestTrue(TEXT("Remember yes"), Policy().Due(Due)==ECleanupAction::Delete);
    TestTrue(TEXT("Save remembered no"), FLogPolicy::Answer(false,true,Now).Save(Root));
    TestTrue(TEXT("Remember no supersedes yes"), Policy().Due(Due+FTimespan::FromDays(365))==ECleanupAction::Skip);
    TestTrue(TEXT("Save reset"), FLogPolicy().Save(Root));
    TestTrue(TEXT("Reset asks again"), Policy().Due(Now)==ECleanupAction::Ask);
    const FString Invalid = Root / TEXT("invalid");
    TestTrue(TEXT("Create malformed preference"), SaveUtf8(Invalid/TEXT("log-cleanup.txt"),TEXT("always?")));
    TestTrue(TEXT("Invalid preferences never authorize deletion"), FLogPolicy::Load(Invalid).Due(Now)==ECleanupAction::Ask);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACELogPromptTest,"ACE.Plugins.UCMLogPrompt",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::ClientContext|EAutomationTestFlags::EngineFilter)
bool FACELogPromptTest::RunTest(const FString&)
{
    using namespace ACEPluginFiles;
    const FString Root = FPaths::AutomationTransientDir() / FGuid::NewGuid().ToString(EGuidFormats::Digits);
    const FString History = Root / TEXT("ucm-log.json");
    auto* GI = NewObject<UGameInstance>(GEngine);
    GI->InitializeStandalone();
    auto* World = GI->GetWorld();
    auto* Viewport = NewObject<UGameViewportClient>(GEngine);
    GI->GetWorldContext()->GameViewport = Viewport;
    const auto Widget = SNew(SViewport);
    TSharedPtr<FSceneViewport> Scene = Viewport->CreateViewport(Widget);
    ON_SCOPE_EXIT
    {
        GI->Shutdown();
        Scene.Reset();
        GEngine->DestroyWorldContext(World);
        World->DestroyWorld(false);
        IFileManager::Get().DeleteDirectory(*Root,false,true);
    };
    auto* Host = GI->GetSubsystem<UACEPluginSubsystem>();
    Host->StorageRoot = Root;
    Host->SetUCMLoggingReduced(true);
    Host->ClearUCMLog();
    TestFalse(TEXT("Clearing in-memory warnings creates no log"), IFileManager::Get().FileExists(*History));
    TestTrue(TEXT("Create old log fixture"), SaveUtf8(History, TEXT("test")));
    const auto Plan = MakeShared<FLogCleanup>();
    Plan->Scan(FString(), Root, FString(), FDateTime::UtcNow() + FTimespan::FromDays(3));
    auto Click = [&](bool bYes, bool bRemember)
    {
        if (!TestTrue(TEXT("Confirmation visible before deletion"), Host->LogPrompt.IsValid() && IFileManager::Get().FileExists(*History))) return false;
        TArray<TSharedRef<SButton>> Buttons;
        TSharedPtr<SCheckBox> Remember;
        TFunction<void(TSharedRef<SWidget>)> Visit = [&](TSharedRef<SWidget> W)
        {
            if (W->GetType() == FName(TEXT("SCheckBox"))) Remember = StaticCastSharedRef<SCheckBox>(W);
            else if (W->GetType() == FName(TEXT("SButton"))) Buttons.Add(StaticCastSharedRef<SButton>(W));
            else if (auto* Children = W->GetChildren())
                for (int32 I = 0; I < Children->Num(); ++I) Visit(Children->GetChildAt(I));
        };
        Visit(Host->LogPrompt.ToSharedRef());
        if (!TestTrue(TEXT("Two buttons and unchecked remember option"), Buttons.Num() == 2 && Remember && !Remember->IsChecked())) return false;
        if (bRemember) Remember->SetIsChecked(ECheckBoxState::Checked);
        Buttons[bYes ? 1 : 0]->SimulateClick();
        return TestFalse(TEXT("Choice closes prompt"), Host->LogPrompt.IsValid());
    };
    Host->OnLogScanReady(Plan, false);
    if (!Click(false, false)) return false;
    Host->OnLogScanReady(Plan, false);
    TestTrue(TEXT("Snoozed scan keeps the file without a prompt"), !Host->LogPrompt && IFileManager::Get().FileExists(*History));
    Host->OnLogScanReady(Plan, true);
    if (!Click(false, true)) return false;
    TestTrue(TEXT("Remembered refusal persists"), FLogPolicy::Load(Root).Action == ECleanupAction::Skip);
    Host->ResetLogCleanupChoice();
    Host->OnLogScanReady(Plan, false);
    if (!Click(true, true)) return false;
    TestTrue(TEXT("Remembered approval removes only the reviewed log"), !IFileManager::Get().FileExists(*History)
        && FLogPolicy::Load(Root).Action == ECleanupAction::Delete);
    TestTrue(TEXT("Create another old history file"), SaveUtf8(History, TEXT("later")));
    const auto Next = MakeShared<FLogCleanup>();
    Next->Scan(FString(), Root, FString(), FDateTime::UtcNow() + FTimespan::FromDays(3));
    Host->OnLogScanReady(Next, false);
    TestTrue(TEXT("Next cleanup honors saved yes without another prompt"), !Host->LogPrompt && !IFileManager::Get().FileExists(*History));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEUCMLogAutosaveTest,"ACE.Plugins.UCMLogAutosave",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::ClientContext|EAutomationTestFlags::EngineFilter)
bool FACEUCMLogAutosaveTest::RunTest(const FString&)
{
    if (!FPlatformProcess::SupportsMultithreading()) return true;
    const FString Root = FPaths::AutomationTransientDir() / FGuid::NewGuid().ToString(EGuidFormats::Digits);
    auto* GI = NewObject<UGameInstance>();
    GI->Init();
    ON_SCOPE_EXIT { GI->Shutdown(); IFileManager::Get().DeleteDirectory(*Root, false, true); };
    auto* H = GI->GetSubsystem<UACEPluginSubsystem>();
    H->StorageRoot = Root;
    H->UCMLog.Clear();
    H->bReduceUCMLogging = false;
    H->NextUCMLogSave = 0.;
    const FString File = Root / TEXT("ucm-log.json");
    const FString Context = TEXT("Character | Route | Waypoint 12 | Action: loot");
    for (int32 I=0; I<FACEUCMLog::Capacity; ++I)
        H->UCMLog.Add(FString::Printf(TEXT("Event %d"), I), Context, EACEUCMLogLevel::Info);

    auto Reference = H->UCMLog.SnapshotForSave();
    const double Start = FPlatformTime::Seconds();
    const bool bSaved = Reference.Save(Root / TEXT("reference.json"));
    const double Dispatch = FPlatformTime::Seconds();
    H->TickUCMLogSave();
    const double Queued = FPlatformTime::Seconds();
    AddInfo(FString::Printf(TEXT("Full log synchronous save %.3f ms, snapshot and enqueue %.3f ms (excludes worker)"),
        (Dispatch-Start)*1000., (Queued-Dispatch)*1000.));
    TestTrue(TEXT("Synchronous reference written"), bSaved);
    if (!TestTrue(TEXT("Autosave dispatched"), H->UCMLogSave.IsValid())) return false;
    H->UCMLog.Add(Reference.GetEntries().Last()->Message, Context, EACEUCMLogLevel::Info);
    H->UCMLogSave.Wait();
    H->TickUCMLogSave();
    FACEUCMLog Read;
    TestTrue(TEXT("Worker saved the original revision"), Read.Load(File) &&
        Read.GetEntries().Num()==FACEUCMLog::Capacity && Read.GetEntries().Last()->Repeats==1);
    TestTrue(TEXT("New repeat still pending"), H->UCMLog.Dirty && H->UCMLog.GetEntries().Last()->Repeats==2);
    H->NextUCMLogSave = 0.;
    H->TickUCMLogSave();
    H->ClearUCMLog();
    TestTrue(TEXT("Clear wins over queued autosave"), !H->UCMLogSave.IsValid() && !H->UCMLog.Dirty &&
        Read.Load(File) && Read.GetEntries().IsEmpty());

    H->UCMLog.Add(TEXT("Retry"), Context, EACEUCMLogLevel::Warning);
    IPlatformFile& Platform = FPlatformFileManager::Get().GetPlatformFile();
    TestTrue(TEXT("Protect log"), Platform.SetReadOnly(*File, true));
    H->NextUCMLogSave = 0.;
    H->TickUCMLogSave();
    if (H->UCMLogSave.IsValid()) H->UCMLogSave.Wait();
    H->TickUCMLogSave();
    TestTrue(TEXT("Failure backs off without discarding the change"), H->UCMLog.Dirty &&
        !H->UCMLogSave.IsValid() && !H->UCMLogSaveError.IsEmpty() && H->NextUCMLogSave > FPlatformTime::Seconds());
    TestTrue(TEXT("Unprotect log"), Platform.SetReadOnly(*File, false));
    H->NextUCMLogSave = 0.;
    H->TickUCMLogSave();
    H->FlushUCMLog();
    TestTrue(TEXT("Successful retry clears error and persists warning"), !H->UCMLog.Dirty &&
        H->UCMLogSaveError.IsEmpty() && Read.Load(File) && Read.GetLastProblem().IsValid());
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEUCMLogTest,"ACE.Plugins.UCMLog",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::ClientContext|EAutomationTestFlags::EngineFilter)
bool FACEUCMLogTest::RunTest(const FString&)
{
    FACEUCMLog Log;
    Log.Add(TEXT("Navigation paused: door remains closed"),TEXT("RedRatCave.nav | Waypoint 4"),EACEUCMLogLevel::Warning);
    for(int32 I=0;I<FACEUCMLog::Capacity+10;++I)Log.Add(FString::Printf(TEXT("Event %d"),I),TEXT(""),EACEUCMLogLevel::Info);
    TestEqual(TEXT("Overnight history is strictly bounded"),Log.GetEntries().Num(),FACEUCMLog::Capacity);
    TestEqual(TEXT("Oldest messages are replaced in chronological order"),Log.GetEntries()[0]->Message,FString(TEXT("Event 10")));
    TestTrue(TEXT("Last problem survives a full cycle of new normal activity"),Log.GetLastProblem()&&Log.GetLastProblem()->Message.Contains(TEXT("door remains closed")));
    Log.Add(TEXT("Repeated failure"),TEXT("Same context"),EACEUCMLogLevel::Error);
    for(int32 I=0;I<100;++I)Log.Add(TEXT("Repeated failure"),TEXT("Same context"),EACEUCMLogLevel::Error);
    TestEqual(TEXT("Repeated problems are coalesced"),Log.GetEntries().Last()->Repeats,101);
    TestEqual(TEXT("Repeats do not increase history size"),Log.GetEntries().Num(),FACEUCMLog::Capacity);
    Log.Add(FString::ChrN(10000,TCHAR('x')),FString::ChrN(10000,TCHAR('y')),EACEUCMLogLevel::Info);
    TestEqual(TEXT("Message size is bounded too"),Log.GetEntries().Last()->Message.Len(),FACEUCMLog::TextLimit);
    TestEqual(TEXT("Context size is bounded too"),Log.GetEntries().Last()->Context.Len(),FACEUCMLog::TextLimit);
    const FString Root=FPaths::ProjectSavedDir()/TEXT("Automation")/(TEXT("UCMLog-")+FGuid::NewGuid().ToString(EGuidFormats::Digits));
    const FString File=Root/TEXT("ucm-log.json");
    TestTrue(TEXT("Bounded log saves"),Log.Save(File));
    FACEUCMLog Restored;TestTrue(TEXT("Log survives client restart"),Restored.Load(File));
    TestEqual(TEXT("All retained events restore"),Restored.GetEntries().Num(),FACEUCMLog::Capacity);
    TestEqual(TEXT("Last problem restores independently"),Restored.GetLastProblem()->Message,FString(TEXT("Repeated failure")));
    TestTrue(TEXT("Log file stays under its size bound"),IFileManager::Get().FileSize(*File)<FACEUCMLog::FileLimit);
    Restored.Clear();TestTrue(TEXT("Clear overwrites existing file"),Restored.Save(File));
    FACEUCMLog Cleared;Cleared.Load(File);TestEqual(TEXT("Cleared log cannot reappear after restart"),Cleared.GetEntries().Num(),0);
    TestFalse(TEXT("Clear removes latest problem"),Cleared.GetLastProblem().IsValid());

    auto* GI=NewObject<UGameInstance>();GI->Init();
    auto* H=GI->GetSubsystem<UACEPluginSubsystem>();H->StorageRoot=Root;H->UCMLog.Clear();
    H->SetUCMLoggingReduced(false);
    auto* Client=GI->GetSubsystem<UACEClientSubsystem>();
    const auto Session=Client->GetSession();
    FACEPosition Pos;Pos.CellId=0x01D9010B;Pos.Location=FVector(34.8,-34.5,0);Session->SetLocalPosition(Pos);
    auto P=H->Find(TEXT("ucm"));if(!TestTrue(TEXT("UCM is available"),P.IsValid())){GI->Shutdown();return false;}
    H->LogUCMEvent(*P,TEXT("Saved before reducing logging"));
    H->FlushUCMLog();
    FString Before;FFileHelper::LoadFileToString(Before,*File);
    H->SetUCMLoggingReduced(true);
    FString Preferences;
    TSharedPtr<FJsonObject> SavedSettings;
    bool bReduced=false;
    TestTrue(TEXT("Reduce logging preference is saved"),FFileHelper::LoadFileToString(Preferences,*(Root/TEXT("settings.json")))
        && FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Preferences),SavedSettings)
        && SavedSettings && SavedSettings->TryGetBoolField(TEXT("ucm.reduce_logging"),bReduced) && bReduced);
    const int32 BeforeReduced=H->UCMLog.GetEntries().Num();
    H->LogUCMEvent(*P,TEXT("Routine activity"));
    H->LogUCMEvent(*P,TEXT("Session warning"),EACEUCMLogLevel::Warning);
    H->LogUCMEvent(*P,TEXT("Session error"),EACEUCMLogLevel::Error);
    TestEqual(TEXT("Only problems enter reduced history"),H->UCMLog.GetEntries().Num(),BeforeReduced+2);
    TestTrue(TEXT("Reduced history retains the latest error"),H->UCMLog.GetLastProblem()&&H->UCMLog.GetLastProblem()->Message==TEXT("Session error"));
    H->FlushUCMLog();
    FString After;FFileHelper::LoadFileToString(After,*File);
    TestEqual(TEXT("Reduced logging leaves saved history untouched"),After,Before);
    H->ClearUCMLog();
    TestTrue(TEXT("Explicit clear reaches disk even in reduced mode"),Cleared.Load(File)&&Cleared.GetEntries().IsEmpty());
    H->SetUCMLoggingReduced(false);
    H->LogUCMEvent(*P,TEXT("Full logging resumed"));

    IPlatformFile& Files=FPlatformFileManager::Get().GetPlatformFile();
    TestTrue(TEXT("Make the fixture log read-only"),Files.SetReadOnly(*File,true));
    const double ReadOnlyStart=FPlatformTime::Seconds();
    H->FlushUCMLog();
    AddInfo(FString::Printf(TEXT("Read-only UCM log save returned in %.3f ms"),(FPlatformTime::Seconds()-ReadOnlyStart)*1000.0));
    TestTrue(TEXT("Read-only log retains pending entries"),H->UCMLog.Dirty&&!H->UCMLogSaveError.IsEmpty());
    TestTrue(TEXT("Failed save preserves saved history and read-only flag"),Files.IsReadOnly(*File)&&Cleared.Load(File)&&Cleared.GetEntries().IsEmpty());
    TestTrue(TEXT("Unlock the fixture log"),Files.SetReadOnly(*File,false));
    H->FlushUCMLog();
    TestTrue(TEXT("Stop and shutdown flushes respect the failure cooldown"),H->UCMLog.Dirty);
    H->NextUCMLogSave=0;
    H->FlushUCMLog();
    TestTrue(TEXT("Full history catches up after unlock"),!H->UCMLog.Dirty&&H->UCMLogSaveError.IsEmpty()&&Cleared.Load(File)
        &&Cleared.GetEntries().Num()==1&&Cleared.GetEntries()[0]->Message==TEXT("Full logging resumed"));
#if PLATFORM_WINDOWS
    {
        TUniquePtr<IFileHandle> Reader(Files.OpenRead(*File));
        TestTrue(TEXT("Open fixture log without delete sharing"),Reader.IsValid());
        H->LogUCMEvent(*P,TEXT("Pending during sharing violation"));
        const double LockedStart=FPlatformTime::Seconds();
        H->FlushUCMLog();
        AddInfo(FString::Printf(TEXT("Locked UCM log save returned in %.3f ms"),(FPlatformTime::Seconds()-LockedStart)*1000.0));
        TestTrue(TEXT("A sharing violation preserves the last complete history"),H->UCMLog.Dirty
            &&Cleared.Load(File)&&Cleared.GetEntries().Num()==1);
        TArray<FString> Temps;
        IFileManager::Get().FindFiles(Temps,*(Root/TEXT("*.tmp")),true,false);
        TestTrue(TEXT("Failed replacement cleans up its temporary file"),Temps.IsEmpty());
    }
#endif
    H->ClearUCMLog();
    P->Enabled=true;P->Running=true;P->Profile=MakeShared<FJsonObject>();P->ProfileName=TEXT("RedRatCave");
    P->ProfileLinks=MakeShared<FJsonObject>();P->ProfileLinks->SetStringField(TEXT("Character"),TEXT("RatHunter"));P->ProfileLinks->SetStringField(TEXT("Routes"),TEXT("RedRatCave"));
    P->Profile->SetStringField(TEXT("nav_source"),TEXT("RedRatCave.nav"));H->RoutePoint=4;
    H->LogUCMEvent(*P,TEXT("UCM started"));
    auto Intent=MakeShared<FJsonObject>();Intent->SetStringField(TEXT("activity"),TEXT("navigation"));
    Intent->SetStringField(TEXT("action"),TEXT("move"));Intent->SetStringField(TEXT("status"),TEXT("Waypoint 4 / 12"));
    H->LogUCMIntent(*P,Intent);const int32 BeforePolls=H->UCMLog.GetEntries().Num();
    for(int32 I=0;I<5000;++I)H->LogUCMIntent(*P,Intent);
    TestEqual(TEXT("Unchanged route polls never flood the log"),H->UCMLog.GetEntries().Num(),BeforePolls);
    H->LogUCMEvent(*P,TEXT("No movement progress for 5 seconds; requesting route recovery"),EACEUCMLogLevel::Warning);
    Intent->SetStringField(TEXT("action"),TEXT("pause_navigation"));Intent->SetStringField(TEXT("status"),TEXT("Navigation paused: door remains closed after three attempts. UCM remains active; enable Follow route to retry"));
    H->Execute(*P,Intent);
    TestTrue(TEXT("Navigation pause is logged without stopping UCM"),P->Running&&H->UCMLog.GetLastProblem()->Message.Contains(TEXT("door remains closed")));
    TestTrue(TEXT("Failure identifies selected profiles and waypoint"),H->UCMLog.GetLastProblem()->Context.Contains(TEXT("Character: RatHunter"))&&H->UCMLog.GetLastProblem()->Context.Contains(TEXT("Route: RedRatCave"))&&H->UCMLog.GetLastProblem()->Context.Contains(TEXT("Waypoint 4")));
    TestTrue(TEXT("Failure identifies actual cell and location"),H->UCMLog.GetLastProblem()->Context.Contains(TEXT("01D9010B")));
    H->ReportActivityFailure(*P,Intent,TEXT("Route action timed out"));
    TestTrue(TEXT("Native action failures are recorded"),H->UCMLog.GetLastProblem()->Message.Contains(TEXT("Route action timed out")));
    auto Dock=SNew(SACEPluginDesktop).Host(H);Dock->Toggle(TEXT("ucm.log"));
    TestTrue(TEXT("Log opens in its own window"),Dock->IsOpen(TEXT("ucm.log"))&&!Dock->IsOpen(TEXT("ucm")));
    Dock->Tick(FGeometry::MakeRoot(FVector2D(1400,900),FSlateLayoutTransform()),1,.016f);
    Dock->Move(TEXT("ucm.log"),FVector2D(80,40),true);Dock->Resize(TEXT("ucm.log"),FVector2D(-80,60),true);
    const auto SavedPosition=Dock->Windows[TEXT("ucm.log")].Position,SavedSize=Dock->Windows[TEXT("ucm.log")].Size;
    Dock->Toggle(TEXT("ucm.log"));H->LogUCMEvent(*P,TEXT("Vital recovery continues while the log is hidden"));
    TestTrue(TEXT("Closing log leaves UCM running"),P->Running);
    auto NewDock=SNew(SACEPluginDesktop).Host(H);NewDock->Toggle(TEXT("ucm.log"));
    TestEqual(TEXT("Log position restores"),NewDock->Windows[TEXT("ucm.log")].Position,SavedPosition);
    TestEqual(TEXT("Log size restores"),NewDock->Windows[TEXT("ucm.log")].Size,SavedSize);
    if(FApp::CanEverRender())
    {
        FWidgetRenderer Renderer(false,true);auto Panel=H->MakeUCMLogPanel();const FVector2D Size(720,480);
        auto* Target=FWidgetRenderer::CreateTargetFor(Size,TF_Bilinear,true);
        for(int32 Pass=0;Pass<6;++Pass){++GFrameCounter;Renderer.DrawWidget(Target,Panel,Size,0);FlushRenderingCommands();}
        TSharedPtr<STableViewBase> LogList;
        TFunction<void(TSharedRef<SWidget>)> FindList=[&](TSharedRef<SWidget> W)
        {
            if(W->GetTypeAsString().StartsWith(TEXT("SListView")))LogList=StaticCastSharedRef<STableViewBase>(W);
            else if(auto* Children=W->GetChildren())for(int32 I=0;I<Children->Num();++I)FindList(Children->GetChildAt(I));
        };
        FindList(Panel);TestTrue(TEXT("Log uses a virtualized event list"),LogList.IsValid());
        if(LogList)
        {
            TestTrue(TEXT("Opening the log follows the latest event"),LogList->GetScrollDistanceRemaining().Y<.001);
            LogList->ScrollToTop();
            for(int32 Pass=0;Pass<3;++Pass){++GFrameCounter;Renderer.DrawWidget(Target,Panel,Size,0);FlushRenderingCommands();}
            H->LogUCMEvent(*P,TEXT("A new event should not pull the reader away from older messages"));
            for(int32 Pass=0;Pass<3;++Pass){++GFrameCounter;Renderer.DrawWidget(Target,Panel,Size,0);FlushRenderingCommands();}
            TestTrue(TEXT("Reading earlier messages pauses auto-follow"),LogList->GetScrollDistanceRemaining().Y>.001);
        }
        TArray<FColor> Pixels;FReadSurfaceDataFlags Flags;Flags.SetLinearToGamma(false);Target->GameThread_GetRenderTargetResource()->ReadPixels(Pixels,Flags);
        TArray64<uint8> PNG;FImageUtils::PNGCompressImageArray(720,480,Pixels,PNG);
        FFileHelper::SaveArrayToFile(PNG,*(FPaths::ProjectSavedDir()/TEXT("UCMLogReview/LogPanel.png")));Target->ReleaseResource();
    }
    H->Stop(TEXT("ucm"),TEXT("Script error: plugin instruction budget exceeded"));
    TestTrue(TEXT("Script failures preserve their cause after stopping"),H->UCMLog.GetLastProblem()->Level==EACEUCMLogLevel::Error);
    GI->Shutdown();
    // Delete only the known files created by this fixture.
    IFileManager::Get().Delete(*File);IFileManager::Get().Delete(*(Root/TEXT("settings.json")));
    return true;
}
#endif
