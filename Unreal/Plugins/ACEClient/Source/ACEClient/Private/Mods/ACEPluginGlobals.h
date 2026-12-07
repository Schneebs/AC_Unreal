#pragma once
#include "CoreMinimal.h"
#include "Dom/JsonObject.h"

namespace ACEPluginGlobals
{
    struct FPolicyContext { FString Directory,Server;int32 Calls=0;FString Provider; }; // Provider: the "global_variables" plugin id
    extern thread_local FPolicyContext* PolicyContext;
    bool Request(const FString& UserDir,const FString& PluginId,const FString& Server,
        const TSharedPtr<FJsonObject>& Input,const TSharedPtr<FJsonObject>& Reply,FString& Error,const FString* ReturnKey=nullptr);
}
