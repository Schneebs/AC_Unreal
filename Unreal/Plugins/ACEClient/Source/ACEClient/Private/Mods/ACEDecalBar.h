#pragma once

#include "CoreMinimal.h"
class SStackBox;

namespace ACEDecalBar
{
    struct FEntry;
    bool Apply(const FString& Line,TMap<int32,TSharedPtr<FEntry>>& Entries);
    void Append(SStackBox& Buttons,const FString& PluginId,const TMap<int32,TSharedPtr<FEntry>>& Entries,TFunction<void(int32)> Open);
}
