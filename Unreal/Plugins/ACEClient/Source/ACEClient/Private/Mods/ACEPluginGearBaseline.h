#pragma once
#include "Dom/JsonObject.h"

// A preview belongs to one running companion. Only confirm publishes a revision.
namespace ACEPluginGearBaseline
{
    bool Run(const FString& Root,const FString& World,const FString& Character,const FString& Operation,
        const TSharedPtr<FJsonObject>& Request,const TSharedPtr<FJsonObject>& Inventory,
        TSharedPtr<FJsonObject>& Preview,TSharedPtr<FJsonObject>& Result,FString& Error,TFunctionRef<void(uint32,FJsonObject&)> FillAppraisal);
}

