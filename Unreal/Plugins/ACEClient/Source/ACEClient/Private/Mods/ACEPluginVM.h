#pragma once
#include "CoreMinimal.h"
#include "Dom/JsonObject.h"
struct lua_State;
class UACEDatSubsystem;

/** One VM per running plugin; text scripts, bounded heap and work per callback. */
class FACEPluginVM
{
public:
    // Includes host-marshalled inventory, spellbook and custom loot rules as
    // well as script state. The former 8 MiB limit could not hold those together.
    static constexpr SIZE_T MemoryLimit = 32 * 1024 * 1024;
    explicit FACEPluginVM(UACEDatSubsystem* InDat = nullptr);
    ~FACEPluginVM();
    static constexpr int32 StandardSourceLimit = 256 * 1024;
    static constexpr int32 CompanionSourceLimit = 512 * 1024;
    bool Load(const FString& Source, FString& Error, const FString& Policy = FString(), int32 SourceLimit = StandardSourceLimit);
    bool Step(const TSharedPtr<FJsonObject>& Snapshot, const TSharedPtr<FJsonObject>& Profile,
        TSharedPtr<FJsonObject>& Intent, FString& Error);
    SIZE_T GetMemoryUsage() const { return Bytes; }
    SIZE_T GetPeakMemoryUsage() const { return PeakBytes; }
private:
    TWeakObjectPtr<UACEDatSubsystem> Dat;
    lua_State* State = nullptr;
    SIZE_T Bytes = 0;
    SIZE_T PeakBytes = 0;
    int Function = 0;
    FString RuntimeError(const TCHAR* Phase, int Result, const FJsonObject* Snapshot, const FJsonObject* Profile) const;
};
