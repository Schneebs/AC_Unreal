#pragma once
#include "CoreMinimal.h"
#include "Misc/Paths.h"
#if PLATFORM_WINDOWS
#include "Windows/WindowsHWrapper.h"
#else
#include <unistd.h>
#include <cstdio>
#endif

namespace ACEPluginFilePublish
{
// Both files must reside on the same filesystem. Replacement preserves the old file if publication fails.
inline bool Publish(const FString& Temp,const FString& Dest,bool Force)
{
#if PLATFORM_WINDOWS
    auto Native=[](FString Path)
    {
        Path=FPaths::ConvertRelativePathToFull(Path);
        FPaths::MakePlatformFilename(Path);
        if(Path.StartsWith(TEXT("\\\\?\\")))return Path;
        return Path.StartsWith(TEXT("\\\\"))?TEXT("\\\\?\\UNC\\")+Path.RightChop(2):TEXT("\\\\?\\")+Path;
    };
    return !!::MoveFileExW(*Native(Temp),*Native(Dest),MOVEFILE_WRITE_THROUGH|(Force?MOVEFILE_REPLACE_EXISTING:0));
#else
    return Force ? ::rename(TCHAR_TO_UTF8(*Temp),TCHAR_TO_UTF8(*Dest))==0 : ::link(TCHAR_TO_UTF8(*Temp),TCHAR_TO_UTF8(*Dest))==0;
#endif
}
}
