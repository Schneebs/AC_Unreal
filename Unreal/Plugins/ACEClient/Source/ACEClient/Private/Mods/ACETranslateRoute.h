#pragma once
#include "CoreMinimal.h"
namespace ACETranslateRoute
{
bool Save(const FString& Folder,const FString& Source,const FString& Output,uint32 From,uint32 To,bool Force,int32& Count,FString& Error);
}
