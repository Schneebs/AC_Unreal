#pragma once
#include "CoreMinimal.h"

// Waiting survives a character logout, while a released batch belongs to that login.
struct FACEPluginLoginQueue
{
    TArray<FString> Waiting,Ready;
    bool Fresh=false;
    bool Add(const FString& Line)
    {
        if(Waiting.Num()+Ready.Num()>=64)return false;
        Waiting.Add(Line);return true;
    }
    void Clear(){Waiting.Reset();Ready.Reset();}
    void Enter(){Ready.Reset();Fresh=true;}
    void Logoff(){Ready.Reset();Fresh=false;}
    void Materialize()
    {
        if(!Fresh)return;
        Fresh=false;Ready=MoveTemp(Waiting);Waiting.Reset();
    }
    FString Pop()
    {
        if(Ready.IsEmpty())return {};
        FString Line=MoveTemp(Ready[0]);Ready.RemoveAt(0);return Line;
    }
};
