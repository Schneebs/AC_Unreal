#pragma once
#include "CoreMinimal.h"
#include "Dom/JsonValue.h"
struct FACEClientPlugin;
struct FACEPluginChatAlias;

namespace ACEPluginChatAliases
{
    bool Allowed(const FACEClientPlugin& Plugin);
    bool Parse(const TArray<TSharedPtr<FJsonValue>>& Rows,TArray<FACEPluginChatAlias>& Out,FString& Error);
    bool QueueMatches(FACEClientPlugin& Plugin,const FString& Text,uint32& Serial);
}
