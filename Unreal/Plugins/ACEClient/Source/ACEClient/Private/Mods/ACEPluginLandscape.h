#pragma once
#include "CoreMinimal.h"
#include "ACETypes.h"
#include "Dom/JsonObject.h"

namespace ACEPluginLandscape
{
    // Bound only for the bundled UCM's synchronous game-thread VM call.
    struct FWorld
    {
        const TMap<int32,FACEWorldObject>* Objects;
        int32 Player;
        FACEPosition Position;
        const TMap<int32,FACEAppraisalInfo>* Appraisals=nullptr;
        TFunction<TOptional<double>(int32)> LatestHealthFraction;
        TFunction<TArray<TSharedPtr<FJsonValue>>()> Enchantments;
        const TMap<int32,double>* AppraisalTimes=nullptr;
        TFunction<uint32(const FString&,bool)> FindSpell;
        TFunction<bool(uint32,int32,int32,double,double)> ProjectileClear;
        mutable bool Indexed=false;
        mutable TMap<uint32,TArray<const FACEWorldObject*>> Classes;
        mutable TMap<uint32,const FACEWorldObject*> Nearest;

    };
    extern thread_local const FWorld* Reader;
    bool QueryCast(const FString& Operation,const FString& Name,bool Partial,TSharedPtr<FJsonObject>& Result,FString& Error);
    bool QueryNames(const FString& Pattern,double Deadline,TSharedPtr<FJsonObject>& Result,FString& Error);
    bool Query(const FString& Operation,uint32 Key,TSharedPtr<FJsonObject>& Result,FString& Error);
    bool Find(const TMap<int32,FACEWorldObject>& Objects,int32 Player,const FACEPosition& Position,
        const FString& Operation,uint32 Key,TSharedPtr<FJsonObject>& Result,FString& Error);
}
