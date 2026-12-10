#pragma once
#include "CoreMinimal.h"
#include "Dom/JsonObject.h"
struct lua_State;
namespace ACEClassicLootStream { struct FRuntimeIndex; }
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
    // Anti-bloat cap for plugin scripts, not a technical limit.
    static constexpr int32 StandardSourceLimit = 512 * 1024;
    static constexpr int32 CompanionSourceLimit = 1024 * 1024;
    bool Load(const FString& Source, FString& Error, const FString& Policy = FString(), int32 SourceLimit = StandardSourceLimit);
    bool Step(const TSharedPtr<FJsonObject>& Snapshot, const TSharedPtr<FJsonObject>& Profile,
        TSharedPtr<FJsonObject>& Intent, FString& Error, bool bBundledUCMInputs = false);
    bool PrepareClassicLoot(const FString& Folder,FJsonObject& TickProfile,FString& Error);
    bool ActivateClassicLoot(const FString& ManagedFolder,const FString& Filename,FJsonObject& Profile,FString& Error);
    void SetClassicLootIndex(const FString& Id,TSharedPtr<const ACEClassicLootStream::FRuntimeIndex> Index);
    SIZE_T GetMemoryUsage() const { return Bytes; }
    SIZE_T GetPeakMemoryUsage() const { return PeakBytes; }
    // Wall time of the last Step, by phase: host data into Lua, the script's
    // callback, and its result back out. Lua's collector runs inside all three.
    struct FStepCosts { double Inputs = 0, Callback = 0, Output = 0; };
    const FStepCosts& GetLastStepCosts() const { return LastStepCosts; }
    // Snapshot fields built only if the script reads them during the next Step (bundled inputs only). The resolver
    // runs on the game thread inside Step; a table kept past the step no longer resolves them.
    void SetLazyFields(TArray<FString> Fields, TFunction<TSharedPtr<FJsonValue>(const FString&)> Resolver)
    { LazyFields = MoveTemp(Fields); LazyResolver = MoveTemp(Resolver); }
private:
    TArray<FString> LazyFields;
    TFunction<TSharedPtr<FJsonValue>(const FString&)> LazyResolver;
    uint32 LazyGeneration = 0;
    static int ResolveLazyField(lua_State* L);
    // The stock policy reads these host-owned arrays without modifying their Lua tables.
    struct FInputTable
    {
        TWeakPtr<FJsonValue> Source;
        int Ref = -2; // LUA_NOREF
    };
    FInputTable SpellTable, InventoryTable, LootRulesTable, KnownSpellTable;
    TArray<TWeakPtr<FJsonValue>> InventoryRows;
    void PushInventory(lua_State* L,const TArray<TSharedPtr<FJsonValue>>& Rows);
    static int PushUCMArgument(lua_State* L);
    static int PushClassicLootRule(lua_State* L);
    FORCENOINLINE const char* ResolveClassicLootRule(lua_State* L,const char* Id,long long Row);
    FString ClassicProfileId, ClassicFilename, ClassicFolder;
    TSharedPtr<FJsonObject> ClassicActivation;
    TSharedPtr<const ACEClassicLootStream::FRuntimeIndex> ClassicIndex;
    TSharedPtr<FJsonObject> ClassicRule;
    int32 ClassicOrdinal=INDEX_NONE;
    TWeakObjectPtr<UACEDatSubsystem> Dat;
    lua_State* State = nullptr;
    SIZE_T Bytes = 0;
    SIZE_T PeakBytes = 0;
    FStepCosts LastStepCosts;
    int Function = 0;
    FString RuntimeError(const TCHAR* Phase, int Result, const FJsonObject* Snapshot, const FJsonObject* Profile) const;
};
