#pragma once

#include "CoreMinimal.h"

class FACESession;
class UACEPluginSubsystem;
struct FACEClientPlugin;
class FJsonObject;

namespace ACEPluginCharacterEvents
{
    enum class EPhase : uint8 { Enter, Description, InWorld, Logoff, Victim, DeathItems, Materialize };
    void Emit(FACESession& Source,EPhase Phase,const FString& Text=FString(),int32 Id=0);
    void ObserveSystemLine(FACESession& Source,const FString& Text);
    using FDeliver=TFunction<void(FACEClientPlugin&,const TSharedPtr<FJsonObject>&)>;
    void Bind(UACEPluginSubsystem& Host,FDeliver Deliver);
    void Unbind(UACEPluginSubsystem& Host);
}
