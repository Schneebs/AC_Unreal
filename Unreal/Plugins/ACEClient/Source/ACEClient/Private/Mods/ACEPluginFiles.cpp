#include "Mods/ACEPluginFiles.h"
#include "ACEAtomicFile.h"
#include "Mods/ACEPluginCatalog.h"
#include "Algo/AllOf.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformFileManager.h"
#include "Misc/App.h"
#include "Misc/FileHelper.h"
#include "Misc/Guid.h"
#include "Misc/OutputDeviceFile.h"
#include "Misc/Paths.h"
#include "Serialization/Archive.h"

#if PLATFORM_WINDOWS
#include "HAL/PlatformProcess.h"
#include <filesystem>
#endif

bool ACEPluginFiles::LoadMainLua(const FString& Directory, FString& Source, FString& Error)
{
    const FString Path = Directory / TEXT("main.lua");
    TUniquePtr<FArchive> Reader(IFileManager::Get().CreateFileReader(*Path));
    if (Reader && Reader->TotalSize() > MaxMainLuaBytes)
    {
        Error = FString::Printf(TEXT("main.lua exceeds %d KiB"), MaxMainLuaBytes / 1024);
        return false;
    }
    if (Reader && FFileHelper::LoadFileToString(Source, *Reader)) return true;
    Error = TEXT("Cannot read main.lua");
    return false;
}

bool ACEPluginFiles::SaveUtf8(const FString& Path, const FString& Text, bool bWriteThrough)
{
    IFileManager& Files = IFileManager::Get();
    if (Files.IsReadOnly(*Path)) return false;
    const FString Directory = FPaths::GetPath(Path);
    if (!Files.MakeDirectory(*Directory, true))
    {
#if PLATFORM_WINDOWS
        // CreateDirectoryW can require the extended prefix for a parent at 248–259
        // characters, before Unreal starts prefixing paths at MAX_PATH.
        std::error_code Error;
        std::filesystem::create_directories(*ACEAtomicFile::WindowsFilePath(Directory), Error);
        if (Error) return false;
#else
        return false;
#endif
    }

    const FString Temp = Path + TEXT(".") + FGuid::NewGuid().ToString(EGuidFormats::Digits) + TEXT(".tmp");
    if (FFileHelper::SaveStringToFile(Text, *Temp, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
    {
        if (ACEAtomicFile::Replace(Path, Temp, bWriteThrough)) return true;
    }
    FPlatformFileManager::Get().GetPlatformFile().DeleteFile(*Temp);
    return false;
}

namespace
{
    const TCHAR* const LogPolicyName = TEXT("log-cleanup.txt");

    bool IsClientLog(const FString& Name, bool bVROnly)
    {
        if (!Name.EndsWith(TEXT(".log"))) return false;
        FString Owner = FPaths::GetBaseFilename(Name), Base, Stamp;
        if (Owner.RemoveFromStart(TEXT("VR-launch-")))
        {
            // Launch-VR used yyyyMMdd-HHmmss-fff. Do not match arbitrary user files.
            if (Owner.Len() != 19 || Owner[8] != '-' || Owner[15] != '-') return false;
            for (int32 I = 0; I < Owner.Len(); ++I)
                if (I != 8 && I != 15 && !FChar::IsDigit(Owner[I])) return false;
            return true;
        }
        if (bVROnly) return false;
        if (Owner.Split(BACKUP_LOG_FILENAME_POSTFIX, &Base, &Stamp))
        {
            FDateTime Time;
            if (!FDateTime::Parse(Stamp, Time) || Time.ToString() != Stamp) return false;
            Owner = Base;
        }
        // Unreal adds _2, _3, etc. for simultaneous clients.
        return Owner == FApp::GetProjectName() ||
            (Owner.RemoveFromStart(FString(FApp::GetProjectName()) + TEXT("_")) && !Owner.IsEmpty()
             && Algo::AllOf(Owner, [](TCHAR C){ return FChar::IsDigit(C); }));
    }

    bool IsUCMLog(FString Name)
    {
        if (Name == TEXT("ucm-log.json") || Name == TEXT("ucm-log.json.tmp")) return true;
        FGuid Id;
        return Name.RemoveFromStart(TEXT("ucm-log.json.")) && Name.RemoveFromEnd(TEXT(".tmp"))
            && FGuid::ParseExact(Name, EGuidFormats::Digits, Id);
    }

    bool LinkedDirectory(const FString& Directory)
    {
        FString Absolute = FPaths::ConvertRelativePathToFull(Directory);
        FPaths::NormalizeDirectoryName(Absolute);
        return ACEPluginCatalog::IsLinked(Absolute) || ACEPluginCatalog::IsLinked(FPaths::GetPath(Absolute));
    }
}

namespace ACEPluginFiles
{
    FLogPolicy FLogPolicy::Answer(bool bYes, bool bRemember, FDateTime Now)
    {
        FLogPolicy Choice;
        if (bRemember) Choice.Action = bYes ? ECleanupAction::Delete : ECleanupAction::Skip;
        else if (!bYes) Choice.AskAfter = Now + FTimespan::FromDays(2);
        return Choice;
    }

    // Keep consent independent of plugin settings. A second client saving a
    // stale settings.json must not restore a previously revoked permission.
    FLogPolicy FLogPolicy::Load(const FString& PluginDir)
    {
        const FString Path = PluginDir / LogPolicyName;
        FString Value;
        FLogPolicy Choice;
        if (LinkedDirectory(PluginDir) || ACEPluginCatalog::IsLinked(Path)
            || IFileManager::Get().FileSize(*Path) > 128 || !FFileHelper::LoadFileToString(Value, *Path)) return Choice;
        if (Value == TEXT("always")) Choice.Action = ECleanupAction::Delete;
        else if (Value == TEXT("never")) Choice.Action = ECleanupAction::Skip;
        else if (Value.StartsWith(TEXT("ask-after ")))
        {
            FDateTime Time;
            if (FDateTime::ParseIso8601(*Value.Mid(10), Time)) Choice.AskAfter = Time;
        }
        return Choice;
    }

    bool FLogPolicy::Save(const FString& PluginDir) const
    {
        const FString Path = PluginDir / LogPolicyName;
        FString Value = TEXT("ask");
        if (Action == ECleanupAction::Delete) Value = TEXT("always");
        else if (Action == ECleanupAction::Skip) Value = TEXT("never");
        else if (AskAfter != FDateTime::MinValue()) Value = TEXT("ask-after ") + AskAfter.ToIso8601();
        // A short-lived Windows reader can deny replacement of the previous
        // decision. Retry only explicit preference changes, never frame saves.
        constexpr int MaxAttempts = PLATFORM_WINDOWS ? 4 : 1;
        for (int Attempt = 0; Attempt < MaxAttempts; ++Attempt)
        {
#if PLATFORM_WINDOWS
            if (Attempt) FPlatformProcess::SleepNoStats(.001f * (1 << (Attempt - 1)));
#endif
            if (LinkedDirectory(PluginDir) || ACEPluginCatalog::IsLinked(Path)) return false;
            if (SaveUtf8(Path, Value, true)) return true;
        }
        return false;
    }

    void FLogCleanup::Scan(const FString& LogDir, const FString& PluginDir, const FString& ActiveLog, FDateTime Now,
        const FString& VRLogDir, const FString& UpdateDir)
    {
        const FDateTime Cutoff = Now - FTimespan::FromDays(2);
        IFileManager& Manager = IFileManager::Get();
        auto Consider = [&](const FString& Path)
        {
            if ((!ActiveLog.IsEmpty() && FPaths::IsSamePath(Path, ActiveLog)) || ACEPluginCatalog::IsLinked(Path)) return;
            const auto Stat = Manager.GetStatData(*Path);
            // A reused filename can retain an old creation time on Windows.
            // Never remove fresh data, even if the file itself is older.
            if (!Stat.bIsValid || Stat.bIsDirectory || Stat.bIsReadOnly || Stat.ModificationTime == FDateTime::MinValue()
                || Stat.ModificationTime > Cutoff || Stat.CreationTime > Cutoff) return;
            Files.Add(FOldLog{Path, Stat.CreationTime, Stat.ModificationTime, Stat.FileSize});
            TotalBytes += Stat.FileSize;
        };
        auto Collect = [&](const FString& Dir, bool bPlugins, bool bVROnly)
        {
            if (Dir.IsEmpty() || LinkedDirectory(Dir)) return;
            TArray<FString> Names;
            Manager.FindFiles(Names, *(Dir / (bPlugins ? TEXT("ucm-log.json*") : TEXT("*.log"))), true, false);
            for (const FString& Name : Names)
            {
                if (Name != FPaths::GetCleanFilename(Name) || !(bPlugins ? IsUCMLog(Name) : IsClientLog(Name, bVROnly))) continue;
                Consider(Dir / Name);
            }
        };
        Collect(LogDir, false, false);
        Collect(PluginDir, true, false);
        if (!VRLogDir.IsEmpty() && !FPaths::IsSamePath(LogDir, VRLogDir)) Collect(VRLogDir, false, true);
        if (!UpdateDir.IsEmpty() && !LinkedDirectory(UpdateDir)) Consider(UpdateDir / TEXT("installer.log"));
    }

    bool FOldLog::IsHistory() const { return FPaths::GetCleanFilename(Path) == TEXT("ucm-log.json"); }

    bool FOldLog::DeleteIfUnchanged() const
    {
        if (LinkedDirectory(FPaths::GetPath(Path)) || ACEPluginCatalog::IsLinked(Path)) return false;
        const auto Stat = IFileManager::Get().GetStatData(*Path);
        return Stat.bIsValid && !Stat.bIsDirectory && !Stat.bIsReadOnly && Created == Stat.CreationTime
            && Modified == Stat.ModificationTime && Bytes == Stat.FileSize
            && FPlatformFileManager::Get().GetPlatformFile().DeleteFile(*Path);
    }

    bool FLogCleanup::Remove(const FOldLog& File)
    {
        if (!File.DeleteIfUnchanged()) { ++Skipped; return false; }
        ++Removed;
        RemovedBytes += File.Bytes;
        return true;
    }

    bool FLogCleanup::DeleteHistory()
    {
        const auto* History = Files.FindByPredicate([](const FOldLog& File){ return File.IsHistory(); });
        return History && Remove(*History);
    }

    FString FLogCleanup::DeleteArchives()
    {
        for (const auto& File : Files)
            if (!File.IsHistory()) Remove(File);
        if (!Removed && !Skipped) return TEXT("No old log files to clean.");
        FString Result = FString::Printf(TEXT("Removed %d old log %s (%s)."), Removed, Removed == 1 ? TEXT("file") : TEXT("files"),
            *FText::AsMemory(RemovedBytes).ToString());
        if (Skipped) Result += FString::Printf(TEXT(" Skipped %d."), Skipped);
        return Result;
    }
}
