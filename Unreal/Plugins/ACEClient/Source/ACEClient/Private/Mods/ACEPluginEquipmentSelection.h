#pragma once
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"

namespace ACEPluginEquipmentSelection
{
inline bool ParseId(const FString& Selector,int32& Result)
{
    const FString Value=Selector.TrimStartAndEnd();
    if(Value.IsEmpty())return false;
    const int32 First=(Value[0]==TEXT('+')||Value[0]==TEXT('-'))?1:0;
    if(First==Value.Len())return false;
    const uint64 Limit=Value[0]==TEXT('-')?2147483648ULL:2147483647ULL;
    uint64 Number=0;
    for(int32 Index=First;Index<Value.Len();++Index)
    {
        const TCHAR Digit=Value[Index];
        if(Digit<TEXT('0')||Digit>TEXT('9'))return false;
        Number=Number*10+uint64(Digit-TEXT('0'));
        if(Number>Limit)return false;
    }
    Result=int32(Value[0]==TEXT('-')?-int64(Number):int64(Number));
    return true;
}
inline bool Append(const TSharedPtr<FJsonObject>& Profile,TArray<uint32>& Matches)
{
    const TArray<TSharedPtr<FJsonValue>>* Existing=nullptr;
    TArray<TSharedPtr<FJsonValue>> Rows;
    if(Profile->TryGetArrayField(TEXT("weapon_items"),Existing))Rows=*Existing;
    TSet<uint32> Seen;
    for(const auto& Value:Rows)if(Value.IsValid()&&Value->Type==EJson::Number)Seen.Add(uint32(Value->AsNumber()));
    const int32 Before=Rows.Num();
    Matches.Sort();
    for(uint32 Id:Matches)if(Id&&!Seen.Contains(Id))
    {
        Seen.Add(Id);Rows.Add(MakeShared<FJsonValueNumber>(double(Id)));
    }
    if(Rows.Num()==Before)return false;
    Profile->SetArrayField(TEXT("weapon_items"),Rows);return true;
}
}
