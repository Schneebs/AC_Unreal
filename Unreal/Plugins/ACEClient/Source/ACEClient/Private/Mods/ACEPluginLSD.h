#pragma once
#include "CoreMinimal.h"
#include "Dom/JsonObject.h"

namespace ACEPluginLSD
{
    using FComplete=TFunction<void(bool,const FString&)>;
    using FTransport=TFunction<void(const FString&,const FString&,FComplete)>;
    TSharedPtr<FJsonObject> Read(const FString& UserDirectory,uint32 Landblock);
    FString Ensure(const FString& UserDirectory,uint32 Landblock,const FString& Root,int64 TTL);
    bool Request(const FString& Dir,const TSharedPtr<FJsonObject>& R,const TSharedPtr<FJsonObject>& Reply,FString& Error);
#if WITH_DEV_AUTOMATION_TESTS
    extern FTransport TestTransport;
#endif
}
