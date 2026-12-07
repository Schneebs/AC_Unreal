#pragma once
#include "ACEClassicLootIndex.h"
#include "Misc/Paths.h"

namespace ACEClassicLootSelection
{
inline bool Resolve(const FString& Folder,const FString& Opened,FString& File,FString& Error)
{
    const FString Full=FPaths::ConvertRelativePathToFull(Opened);
    File=FPaths::GetCleanFilename(Full);
    if(Folder.IsEmpty() || Opened.IsEmpty() || File.Contains(TEXT(":")) || !FPaths::GetExtension(File).Equals(TEXT("utl"),ESearchCase::IgnoreCase)
        || !FPaths::IsSamePath(Full,FPaths::ConvertRelativePathToFull(Folder/File)))
    {Error=TEXT("Open a .utl file in the configured UCM profile folder to use it.");return false;}
    return true;
}
inline bool Validate(const FString& Folder,const TSharedPtr<FJsonObject>& Profile,FString& Error)
{
    if(!Profile || !Profile->HasField(TEXT("loot_classic_filename")))return true;
    FString File,Checked;
    if(!Profile->TryGetStringField(TEXT("loot_classic_filename"),File)||File!=FPaths::GetCleanFilename(File)
        || !Resolve(Folder,Folder/File,Checked,Error)){Error=TEXT("Invalid managed Classic loot filename.");return false;}
    auto Index=ACEClassicLootStream::FRuntimeIndex::Load(Folder/File,Error);
    if(!Index || !Index->ValidateForRuntime(Error))return false;
    FJsonObject Transient;TArray<FString> Issues;
    if(!Index->ApplySalvagePolicy(Transient,Issues)){Error=FString::Join(Issues,TEXT("; "));return false;}
    return true;
}
}
