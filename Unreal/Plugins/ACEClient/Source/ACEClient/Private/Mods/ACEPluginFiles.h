#pragma once

#include "Containers/UnrealString.h"
#include "Misc/DateTime.h"

namespace ACEPluginFiles
{
    inline constexpr int32 MaxMainLuaBytes = 512 * 1024;
    bool LoadMainLua(const FString& Directory, FString& Source, FString& Error);

    // Publish a complete file in one rename. A failed replacement preserves the old file.
    bool SaveUtf8(const FString& Path, const FString& Text, bool bWriteThrough = false);

    enum class ECleanupAction { Ask, Delete, Skip };
    struct FLogPolicy
    {
        ECleanupAction Action = ECleanupAction::Ask;
        FDateTime AskAfter = FDateTime::MinValue();
        ECleanupAction Due(FDateTime Now) const { return Now < AskAfter ? ECleanupAction::Skip : Action; }
        static FLogPolicy Answer(bool bYes, bool bRemember, FDateTime Now);
        static FLogPolicy Load(const FString& PluginDir);
        bool Save(const FString& PluginDir) const;
    };

    struct FOldLog
    {
        FString Path;
        FDateTime Created, Modified;
        int64 Bytes;
        bool IsHistory() const;
        bool DeleteIfUnchanged() const;
    };
    struct FLogCleanup
    {
        TArray<FOldLog> Files;
        int64 TotalBytes = 0;
        int32 Removed = 0, Skipped = 0;
        int64 RemovedBytes = 0;
        void Scan(const FString& LogDir, const FString& PluginDir, const FString& ActiveLog, FDateTime Now,
            const FString& VRLogDir = FString(), const FString& UpdateDir = FString());
        bool DeleteHistory();
        FString DeleteArchives();
    private:
        bool Remove(const FOldLog& File);
    };
}
