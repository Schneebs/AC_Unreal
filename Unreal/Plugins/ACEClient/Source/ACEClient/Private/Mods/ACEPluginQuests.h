#pragma once
#include "CoreMinimal.h"
#include "Dom/JsonObject.h"

namespace ACEPluginQuests
{
    // Set only during the bundled UCM policy callback, on the game thread.
    extern thread_local const UObject* Reader;
    void Reset(const UObject* Host);
    bool Apply(const UObject* Host,const TSharedPtr<FJsonObject>& Patch,FString& Error);
    TSharedPtr<FJsonObject> Snapshot(const UObject* Host);
    bool Query(const FString& Operation,const FString& Key,double Now,double& Value);
}
