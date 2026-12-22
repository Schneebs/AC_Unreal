#pragma once

#include "HAL/FileManager.h"
#include "HAL/PlatformFileManager.h"
#include "Misc/Paths.h"
#if PLATFORM_WINDOWS
#include "Windows/WindowsHWrapper.h"
#endif

namespace ACEAtomicFile
{
#if PLATFORM_WINDOWS
    inline FString WindowsFilePath(const FString& Path)
    {
        FString Full = IFileManager::Get().ConvertToAbsolutePathForExternalAppForWrite(*Path);
        FPaths::MakePlatformFilename(Full);
        if (Full.StartsWith(TEXT("\\\\?\\"))) return Full;
        return Full.StartsWith(TEXT("\\\\")) ? TEXT("\\\\?\\UNC\\") + Full.Mid(2) : TEXT("\\\\?\\") + Full;
    }
#endif

    // Temp is closed and in the destination directory. FileManager::Move
    // deletes the old file before renaming, leaving a gap for other readers.
    inline bool Replace(const FString& Path, const FString& Temp, bool bWriteThrough = false)
    {
#if PLATFORM_WINDOWS
        const DWORD Flags = MOVEFILE_REPLACE_EXISTING | (bWriteThrough ? MOVEFILE_WRITE_THROUGH : 0);
        return !!::MoveFileExW(*WindowsFilePath(Temp), *WindowsFilePath(Path), Flags);
#else
        return FPlatformFileManager::Get().GetPlatformFile().MoveFile(*Path, *Temp);
#endif
    }
}
