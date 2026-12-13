#include "Mods/ACEPluginFiles.h"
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
#include <filesystem>
#include "Windows/WindowsHWrapper.h"

static FString WindowsFilePath(const FString& Path)
{
    FString Full = IFileManager::Get().ConvertToAbsolutePathForExternalAppForWrite(*Path);
    FPaths::MakePlatformFilename(Full);
    if (Full.StartsWith(TEXT("\\\\?\\"))) return Full;
    return Full.StartsWith(TEXT("\\\\")) ? TEXT("\\\\?\\UNC\\") + Full.Mid(2) : TEXT("\\\\?\\") + Full;
}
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
        std::filesystem::create_directories(*WindowsFilePath(Directory), Error);
        if (Error) return false;
#else
        return false;
#endif
    }

    const FString Temp = Path + TEXT(".") + FGuid::NewGuid().ToString(EGuidFormats::Digits) + TEXT(".tmp");
    if (FFileHelper::SaveStringToFile(Text, *Temp, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
    {
        // FileManager::Move deletes the destination first and sleeps on sharing violations.
#if PLATFORM_WINDOWS
        const DWORD Flags = MOVEFILE_REPLACE_EXISTING | (bWriteThrough ? MOVEFILE_WRITE_THROUGH : 0);
        if (::MoveFileExW(*WindowsFilePath(Temp), *WindowsFilePath(Path), Flags)) return true;
#else
        if (FPlatformFileManager::Get().GetPlatformFile().MoveFile(*Path, *Temp)) return true;
#endif
    }
    FPlatformFileManager::Get().GetPlatformFile().DeleteFile(*Temp);
    return false;
}

namespace
{
    bool IsClientLogBackup(const FString& Name)
    {
        // Unreal adds _2, _3, etc. when another client already has the main log open.
        FString Owner, Stamp;
        if (!FPaths::GetBaseFilename(Name).Split(BACKUP_LOG_FILENAME_POSTFIX, &Owner, &Stamp)) return false;
        if (Owner != FApp::GetProjectName())
        {
            if (!Owner.RemoveFromStart(FString(FApp::GetProjectName()) + TEXT("_")) || Owner.IsEmpty()
                || !Algo::AllOf(Owner, [](TCHAR C){ return FChar::IsDigit(C); })) return false;
        }
        FDateTime Time;
        return FDateTime::Parse(Stamp, Time) && Time.ToString() == Stamp;
    }

    bool IsUCMLogTemp(FString Name)
    {
        if (Name == TEXT("ucm-log.json.tmp")) return true; // Older clients used a fixed staging name.
        FGuid Id;
        return Name.RemoveFromStart(TEXT("ucm-log.json.")) && Name.RemoveFromEnd(TEXT(".tmp"))
            && FGuid::ParseExact(Name, EGuidFormats::Digits, Id);
    }
}

FString ACEPluginFiles::CleanOldLogFiles(const FString& LogDir, const FString& PluginDir, const FString& ActiveLog)
{
    IFileManager& Files = IFileManager::Get();
    IPlatformFile& Platform = FPlatformFileManager::Get().GetPlatformFile();
    int32 Removed = 0, Skipped = 0;
    int64 Bytes = 0;
    auto Remove = [&](const FString& Path)
    {
        if (FPaths::IsSamePath(Path, ActiveLog)) return;
        const FFileStatData Stat = Files.GetStatData(*Path);
        if (!Stat.bIsValid || Stat.bIsDirectory) return;
        if (Stat.bIsReadOnly || ACEPluginCatalog::IsLinked(Path) || !Platform.DeleteFile(*Path))
        {
            ++Skipped;
            return;
        }
        ++Removed;
        Bytes += FMath::Max<int64>(0, Stat.FileSize);
    };

    TArray<FString> Names;
    if (!ACEPluginCatalog::IsLinked(LogDir))
    {
        Files.FindFiles(Names, *(LogDir / TEXT("*-backup-*.log")), true, false);
        for (const FString& Name : Names)
            if (IsClientLogBackup(Name)) Remove(LogDir / Name);
    }
    if (!ACEPluginCatalog::IsLinked(PluginDir))
    {
        Names.Reset();
        Files.FindFiles(Names, *(PluginDir / TEXT("ucm-log.json*.tmp")), true, false);
        const FDateTime Cutoff = FDateTime::UtcNow() - FTimespan::FromDays(1);
        for (const FString& Name : Names)
        {
            if (!IsUCMLogTemp(Name)) continue;
            const FString Path = PluginDir / Name;
            const FDateTime Modified = Files.GetTimeStamp(*Path);
            if (Modified != FDateTime::MinValue() && Modified < Cutoff) Remove(Path);
        }
    }
    if (!Removed && !Skipped) return TEXT("No old log files to clean.");
    FString Result = FString::Printf(TEXT("Removed %d old log %s (%s)."), Removed, Removed == 1 ? TEXT("file") : TEXT("files"),
        *FText::AsMemory(Bytes).ToString());
    if (Skipped) Result += FString::Printf(TEXT(" Skipped %d."), Skipped);
    return Result;
}
