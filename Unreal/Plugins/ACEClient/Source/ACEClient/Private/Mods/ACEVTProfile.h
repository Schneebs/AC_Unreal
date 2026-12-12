#pragma once
#include "CoreMinimal.h"
#include "Dom/JsonObject.h"

// Data-only readers and bounded compilation to UCM instructions. Import itself
// never executes commands, expressions, embedded UI or third-party plugin code.
namespace ACEVTProfile
{
    inline constexpr int32 MaxLootConditions=64;
    // Files in Folder, and a case-insensitive lookup returning the on-disk name
    // (empty when absent). Inside an FFolderListingScope each folder is listed
    // once: a vTank folder can hold thousands of files, and bulk import looks
    // names up several times per file. Scopes are per thread and may nest.
    TArray<FString> ListFolder(const FString& Folder);
    FString FindInFolder(const FString& Folder,const FString& Filename);
    struct FFolderListingScope
    {
        FFolderListingScope();~FFolderListingScope();
        FFolderListingScope(const FFolderListingScope&)=delete;FFolderListingScope& operator=(const FFolderListingScope&)=delete;
    };
    TSharedPtr<FJsonObject> ConvertFile(const FString& Path,TArray<FString>& Issues);
    TSharedPtr<FJsonObject> CompileCommand(const FString& Text,TArray<FString>& Issues);
    // Plain text remains a prefix rule. Operators opt into bounded VT mob expressions.
    bool SetMonsterMatch(const TSharedPtr<FJsonObject>& Rule,const FString& Text,FString& Error);
    FString NativeCommand(const FString& Text);
    // ICU-compatible patterns with explicit text, work and stack limits.
    bool IsSupportedPattern(const FString& Pattern);
    FString WriteLoot(const TSharedPtr<FJsonObject>& Document,FString& Error);
    TSharedPtr<FJsonObject> Read(const FString& Text,const FString& Extension,FString& Error);
    TSharedPtr<FJsonObject> Convert(const TSharedPtr<FJsonObject>& Document,TArray<FString>& Issues);
}
