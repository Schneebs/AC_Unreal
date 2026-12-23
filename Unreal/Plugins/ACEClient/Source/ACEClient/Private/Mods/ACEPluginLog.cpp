#include "Mods/ACEPluginSubsystem.h"
#include "Mods/ACEPluginFiles.h"
#include "ACEClientSubsystem.h"
#include "Async/Async.h"
#include "Engine/GameInstance.h"
#include "Engine/GameViewportClient.h"
#include "HAL/PlatformOutputDevices.h"
#include "HAL/FileManager.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Styling/CoreStyle.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SCheckBox.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"

namespace
{
    FString Field(const TSharedPtr<FJsonObject>& O,const TCHAR* Key)
    {FString V;if(O)O->TryGetStringField(Key,V);return V;}
}
void UACEPluginSubsystem::SetUCMLoggingReduced(bool bReduced)
{
    if (bReduceUCMLogging == bReduced) return;
    bReduceUCMLogging = bReduced;
    NextUCMLogSave = 0;
    UCMLogSaveError.Reset();
    Settings->SetBoolField(TEXT("ucm.reduce_logging"), bReduced);
    SaveSettings();
}
void UACEPluginSubsystem::FinishUCMLogSave()
{
    const bool bSaved = UCMLogSave.Get();
    UCMLogSave.Reset();
    // A repeat count change or a clear while saving is a newer revision too.
    if (bSaved && UCMLog.Revision == SavingLogRevision) UCMLog.Dirty = false;
    if (!bSaved) NextUCMLogSave = FPlatformTime::Seconds() + 60.;
    UCMLogSaveError = bSaved ? FString() : TEXT("Could not save UCM log. History is still available in this session.");
}

void UACEPluginSubsystem::TickUCMLogSave()
{
    if (UCMLogSave.IsValid())
    {
        if (!UCMLogSave.IsReady()) return;
        FinishUCMLogSave();
    }
    if (!UCMLog.Dirty || bReduceUCMLogging) return;
    const double Now = FPlatformTime::Seconds();
    if (Now < NextUCMLogSave) return;
    if (!FPlatformProcess::SupportsMultithreading())
    {
        FlushUCMLog();
        return;
    }

    // At most one snapshot in flight. The worker owns its data and never
    // touches the subsystem, the game world, or the live log.
    SavingLogRevision = UCMLog.Revision;
    NextUCMLogSave = Now + 10.;
    UCMLogSave = Async(EAsyncExecution::ThreadPool,
        [Snapshot=UCMLog.SnapshotForSave(), Path=UserDirectory() / TEXT("ucm-log.json")]() mutable
        {
            return Snapshot.Save(Path);
        });
}

void UACEPluginSubsystem::FlushUCMLog(bool bExplicitClear)
{
    // Stop, shutdown and explicit clear must be ordered after the last autosave.
    if (UCMLogSave.IsValid()) FinishUCMLogSave();
    if (!UCMLog.Dirty) return;
    if (bExplicitClear && bReduceUCMLogging && !IFileManager::Get().FileExists(*(UserDirectory() / TEXT("ucm-log.json"))))
    {
        UCMLog.Dirty = false;
        return;
    }
    const double Now = FPlatformTime::Seconds();
    if (!bExplicitClear && (bReduceUCMLogging || (!UCMLogSaveError.IsEmpty() && Now < NextUCMLogSave))) return;
    const bool bSaved = UCMLog.Save(UserDirectory() / TEXT("ucm-log.json"));
    NextUCMLogSave = Now + (bSaved ? 10.0 : 60.0);
    UCMLogSaveError = bSaved ? FString() : TEXT("Could not save UCM log. History is still available in this session.");
}
void UACEPluginSubsystem::ClearUCMLog() { UCMLog.Clear();FlushUCMLog(true); }
void UACEPluginSubsystem::CleanLogFiles() { ReviewLogs(true); }

void UACEPluginSubsystem::ResetLogCleanupChoice()
{
    LogCleanupStatus = ACEPluginFiles::FLogPolicy().Save(UserDirectory())
        ? TEXT("Cleanup will ask again when old logs are found.") : TEXT("Could not reset the cleanup choice.");
}

void UACEPluginSubsystem::ReviewLogs(bool bManual)
{
    if (bCleaningLogFiles) return;
    NextLogReview = FPlatformTime::Seconds() + 3600.;
    bCleaningLogFiles = true;
    if (bManual) LogCleanupStatus = TEXT("Checking for old logs…");
    const FString ActiveLog = FParse::Param(FCommandLine::Get(), TEXT("NoDefaultLog"))
        ? FString() : FPlatformOutputDevices::GetAbsoluteLogFilename();
    TWeakObjectPtr<UACEPluginSubsystem> Weak(this);
    Async(EAsyncExecution::ThreadPool, [Weak, bManual, LogDir=FPaths::ProjectLogDir(), PluginDir=UserDirectory(), ActiveLog]()
    {
        const FDateTime Now = FDateTime::UtcNow();
        const auto Plan = MakeShared<ACEPluginFiles::FLogCleanup>();
        if (bManual || ACEPluginFiles::FLogPolicy::Load(PluginDir).Due(Now) != ACEPluginFiles::ECleanupAction::Skip)
        {
#if PLATFORM_WINDOWS
            // Older VR launchers wrote to LocalAppData even for portable installs.
            const FString VRLogs = FString(FPlatformProcess::UserSettingsDir()) / TEXT("ACUnreal/Saved/Logs");
            Plan->Scan(LogDir, PluginDir, ActiveLog, Now, VRLogs, FPaths::ProjectSavedDir() / TEXT("Updates"));
#else
            Plan->Scan(LogDir, PluginDir, ActiveLog, Now);
#endif
        }
        AsyncTask(ENamedThreads::GameThread, [Weak, Plan, bManual]()
        {
            if (auto* Host = Weak.Get(); Host && Host->bCleaningLogFiles)
                Host->OnLogScanReady(Plan, bManual);
        });
    });
}

void UACEPluginSubsystem::DismissLogPrompt()
{
    if (!LogPrompt) return;
    if (auto* Viewport = GetGameInstance()->GetGameViewportClient())
        Viewport->RemoveViewportWidgetContent(LogPrompt.ToSharedRef());
    LogPrompt.Reset();
}

void UACEPluginSubsystem::OnLogScanReady(TSharedRef<ACEPluginFiles::FLogCleanup> Plan, bool bManual)
{
    using namespace ACEPluginFiles;
    if (Plan->Files.IsEmpty())
    {
        bCleaningLogFiles = false;
        if (bManual) LogCleanupStatus = TEXT("No log files older than two days.");
        return;
    }

    // Re-read consent after the scan. A second client might have changed it.
    if (!bManual)
    {
        const auto Action = FLogPolicy::Load(UserDirectory()).Due(FDateTime::UtcNow());
        if (Action == ECleanupAction::Skip) { bCleaningLogFiles = false; return; }
        if (Action == ECleanupAction::Delete) { DeleteReviewedLogs(Plan); return; }
    }
    auto* Viewport = GetGameInstance()->GetGameViewportClient();
    if (!Viewport) { bCleaningLogFiles = false; return; }
    const auto Remember = SNew(SCheckBox)
        [SNew(STextBlock).Text(FText::FromString(TEXT("Don't show this again")))];
    auto Answer = [Weak=TWeakObjectPtr<UACEPluginSubsystem>(this), Plan, Remember](bool bYes)
    {
        auto* Host = Weak.Get();
        if (!Host || !Host->LogPrompt) return FReply::Handled();
        const bool bRemember = Remember->IsChecked();
        Host->DismissLogPrompt();
        const auto Choice = FLogPolicy::Answer(bYes, bRemember, FDateTime::UtcNow());
        if (!Choice.Save(Host->UserDirectory()))
        {
            Host->LogCleanupStatus = TEXT("Could not save your choice. No logs were deleted.");
            Host->bCleaningLogFiles = false;
        }
        else if (bYes) Host->DeleteReviewedLogs(Plan);
        else
        {
            Host->LogCleanupStatus = bRemember ? TEXT("Automatic cleanup is off.") : TEXT("Keeping logs. Ask again in two days.");
            Host->bCleaningLogFiles = false;
        }
        return FReply::Handled();
    };
    const FString Summary = FString::Printf(TEXT("Delete %d old log %s (%s)?"), Plan->Files.Num(),
        Plan->Files.Num() == 1 ? TEXT("file") : TEXT("files"), *FText::AsMemory(Plan->TotalBytes).ToString());
    LogPrompt = SNew(SBox).HAlign(HAlign_Center).VAlign(VAlign_Center).Visibility(EVisibility::SelfHitTestInvisible)
        [SNew(SBox).WidthOverride(410)
        [SNew(SBorder).Padding(20).BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
         .BorderBackgroundColor(FLinearColor(.026f, .022f, .018f, .99f))
        [SNew(SVerticalBox)
        +SVerticalBox::Slot().AutoHeight()
        [SNew(STextBlock).Text(FText::FromString(Summary)).Font(FCoreStyle::GetDefaultFontStyle("Bold", 15))]
        +SVerticalBox::Slot().AutoHeight().Padding(0,12)
        [SNew(STextBlock).AutoWrapText(true).Text(FText::FromString(TEXT("Only AC:Unreal, VR, UCM and installer logs at least two days old are eligible. Your chat transcripts, settings and profiles are kept.")))]
        +SVerticalBox::Slot().AutoHeight()[Remember]
        +SVerticalBox::Slot().AutoHeight().Padding(0,6,0,16)
        [SNew(STextBlock).AutoWrapText(true).Text_Lambda([Remember]()
        {
            return FText::FromString(Remember->IsChecked()
                ? TEXT("Yes will clean old logs automatically. No will turn off cleanup.")
                : TEXT("Choose Yes to clean these logs once or No to wait two days."));
        })]
        +SVerticalBox::Slot().AutoHeight()
        [SNew(SHorizontalBox)
        +SHorizontalBox::Slot().FillWidth(1).Padding(0,0,6,0)
        [SNew(SButton).HAlign(HAlign_Center).ContentPadding(8).Text(FText::FromString(TEXT("No, keep logs")))
            .OnClicked_Lambda([Answer]{ return Answer(false); })]
        +SHorizontalBox::Slot().FillWidth(1).Padding(6,0,0,0)
        [SNew(SButton).HAlign(HAlign_Center).ContentPadding(8).Text(FText::FromString(TEXT("Yes, delete logs")))
            .OnClicked_Lambda([Answer]{ return Answer(true); })]]]]];
    Viewport->AddViewportWidgetContent(LogPrompt.ToSharedRef(), 1900);
}

void UACEPluginSubsystem::DeleteReviewedLogs(TSharedRef<ACEPluginFiles::FLogCleanup> Plan)
{
    // Serialize the one history file with the game-thread autosave scheduler.
    // A new save replaces the file and invalidates the scan's timestamp.
    if (UCMLogSave.IsValid() && Plan->Files.ContainsByPredicate([](const auto& File){ return File.IsHistory(); }))
        ++Plan->Skipped;
    else if (Plan->DeleteHistory()) UCMLog.ForgetLoadedHistory();
    LogCleanupStatus = TEXT("Cleaning old log files…");
    Async(EAsyncExecution::ThreadPool, [Weak=TWeakObjectPtr<UACEPluginSubsystem>(this), Plan]()
    {
        FString Result = Plan->DeleteArchives();
        AsyncTask(ENamedThreads::GameThread, [Weak, Result=MoveTemp(Result)]() mutable
        {
            if (auto* Host = Weak.Get())
            {
                Host->LogCleanupStatus = MoveTemp(Result);
                Host->bCleaningLogFiles = false;
            }
        });
    });
}
void UACEPluginSubsystem::LogUCMEvent(const FACEClientPlugin& P,const FString& Message,EACEUCMLogLevel Level,const TSharedPtr<FJsonObject>& Intent)
{
    if(P.Api>=2)if(auto Current=Find(P.Id))
    {
        auto E=MakeShared<FJsonObject>();E->SetNumberField(TEXT("time"),FDateTime::UtcNow().ToUnixTimestamp());E->SetStringField(TEXT("text"),Message.Left(1024));E->SetNumberField(TEXT("level"),int32(Level));
        if(Current->LogEntries.Num()>=200)Current->LogEntries.RemoveAt(0);Current->LogEntries.Add(MakeShared<FJsonValueObject>(E));
    }
    if(P.Id!=TEXT("ucm")&&!P.UsesCompactControls())return;
    if (bReduceUCMLogging && Level == EACEUCMLogLevel::Info) return;
    FString Context=TEXT("Character: ")+Field(P.ProfileLinks,TEXT("Character")).Left(128);
    FString Route=Field(P.ProfileLinks,TEXT("Routes"));if(Route.IsEmpty())Route=Field(P.Profile,TEXT("nav_source"));
    if(!Route.IsEmpty())Context+=TEXT(" | Route: ")+FPaths::GetCleanFilename(Route).Left(128);
    Context+=FString::Printf(TEXT(" | Waypoint %d"),RoutePoint);
    if(!P.MetaState.IsEmpty())Context+=TEXT(" | Meta: ")+P.MetaState.Left(128);
    if(auto* GI=GetGameInstance())if(auto* Client=GI->GetSubsystem<UACEClientSubsystem>())
    {
        FACEWorldObject Player;if(Client->GetWorldObject(Client->GetPlayerGuid(),Player))Context+=TEXT(" | ")+Player.Name.Left(128);
        Context+=TEXT(" | ")+Client->GetServerName().Left(128);
        const auto Pos=Client->GetPlayerPosition();
        if(Pos.IsValid())Context+=FString::Printf(TEXT(" | 0x%08X [%.3f %.3f %.3f]"),uint32(Pos.CellId),Pos.Location.X,Pos.Location.Y,Pos.Location.Z);
    }
    if(Intent)
    {
        const FString Action=Field(Intent,TEXT("action"));if(!Action.IsEmpty())Context+=TEXT(" | Action: ")+Action.Left(48);
        double Item=0;if(Intent->TryGetNumberField(TEXT("item"),Item)&&Item>0&&Item<=MAX_uint32)Context+=FString::Printf(TEXT(" | Item: 0x%08X"),uint32(Item));
    }
    const auto RouteData=RuntimeRoute?RuntimeRoute:P.Profile;
    const TArray<TSharedPtr<FJsonValue>>* Points=nullptr;
    if(RouteData&&RouteData->TryGetArrayField(TEXT("route"),Points)&&Points->IsValidIndex(RoutePoint-1))
    {
        const auto& Value=(*Points)[RoutePoint-1];
        if(Value->Type==EJson::Object)
        {
            double Cell=0,X=0,Y=0,Z=0;const auto O=Value->AsObject();
            if(O->TryGetNumberField(TEXT("cell"),Cell)&&Cell>0&&Cell<=MAX_uint32
                &&O->TryGetNumberField(TEXT("x"),X)&&O->TryGetNumberField(TEXT("y"),Y)&&O->TryGetNumberField(TEXT("z"),Z))
                Context+=FString::Printf(TEXT(" | Destination: 0x%08X [%.3f %.3f %.3f]"),uint32(Cell),X,Y,Z);
        }
    }
    UCMLog.Add(Message,Context,Level);
}
void UACEPluginSubsystem::LogUCMIntent(FACEClientPlugin& P,const TSharedPtr<FJsonObject>& I)
{
    if(!P.IsPolicy())return;
    const FString Action=Field(I,TEXT("action")),Status=Field(I,TEXT("status")),Activity=Field(I,TEXT("activity"));
    // Errors/stops are recorded by their host handlers, with the final reason.
    if(Action==TEXT("activity_failed")||Action==TEXT("pause_navigation")||Action==TEXT("stop"))return;
    const FString State=Field(I,TEXT("meta_state"));
    if(!State.IsEmpty()&&State!=P.MetaState)LogUCMEvent(P,TEXT("Meta state: ")+State,EACEUCMLogLevel::Info,I);
    const bool ChangedActivity=!Activity.IsEmpty()&&Activity!=P.LoggedActivity;
    if(!Activity.IsEmpty())P.LoggedActivity=Activity;
    const bool Route=Activity==TEXT("navigation")||Action==TEXT("use_world")||Action==TEXT("jump")||Action==TEXT("recall");
    const bool RouteChanged=Route&&!Status.IsEmpty()&&Status!=P.LoggedRouteStatus;
    if(Route)P.LoggedRouteStatus=Status;
    const bool Milestone=Action==TEXT("profile_load")||Action==TEXT("force_buff_done")
        ||Action==TEXT("buff_request_start")||Action==TEXT("buff_request_done")||Action==TEXT("notice");
    // Record decisions, not every polling tick, spell, item appraisal, or attack.
    if((ChangedActivity||RouteChanged||Milestone)&&!Status.IsEmpty())LogUCMEvent(P,Status,EACEUCMLogLevel::Info,I);
}
