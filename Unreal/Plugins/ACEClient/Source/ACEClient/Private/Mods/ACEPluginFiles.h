#pragma once

#include "Containers/UnrealString.h"

namespace ACEPluginFiles
{
    inline constexpr int32 MaxMainLuaBytes = 512 * 1024;
    bool LoadMainLua(const FString& Directory, FString& Source, FString& Error, int32 MaxBytes = MaxMainLuaBytes);

    // Publish a complete file in one rename. A failed replacement preserves the old file.
    bool SaveUtf8(const FString& Path, const FString& Text, bool bWriteThrough = false);
    FString CleanOldLogFiles(const FString& LogDir, const FString& PluginDir, const FString& ActiveLog);
}
