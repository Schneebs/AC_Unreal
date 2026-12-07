#pragma once
#include "CoreMinimal.h"

class UACEClientSubsystem;
class FJsonObject;
namespace ACEPluginTradeAcceptance
{
    FString OfferToken(UACEClientSubsystem& Client);
    bool CanAccept(UACEClientSubsystem& Client,const FString& Expected,double Stamp,int32 Partner,bool PartnerRequired);
    bool Lists(const FString& Library,const FString& Server,const FString& Character,const FString& PartnerName,
        const FString& Operation,const FString& Scope,const FString& Pattern,const TSharedPtr<FJsonObject>& Reply,FString& Error);
}
