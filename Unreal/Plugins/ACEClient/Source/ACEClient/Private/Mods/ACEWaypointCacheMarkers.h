#pragma once
#include "ACETypes.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"

namespace ACEWaypointCacheMarkers
{
enum class EGroup { Skip, Portal, Npc, Door, Container, Corpse, Other };
struct FMarker { uint32 Id; FString Name; FACEPosition Position; EGroup Group; };

inline EGroup LiveGroup(int32 Class)
{
    switch(Class)
    {
        case 14:return EGroup::Portal;
        case 37:case 25:return EGroup::Npc;
        case 26:return EGroup::Door;
        case 10:return EGroup::Container;
        case 27:return EGroup::Corpse;
        case 5:case 24:case 43:return EGroup::Skip;
        default:return EGroup::Other;
    }
}

inline EGroup TemplateGroup(int32 Type,const FJsonObject& Template)
{
    switch(Type)
    {
        case 7:case 59:return EGroup::Portal;
        case 12:return EGroup::Npc;
        case 19:return EGroup::Door;
        case 20:case 21:return EGroup::Container;
        case 14:return EGroup::Corpse;
        case 10:
        {
            const TArray<TSharedPtr<FJsonValue>>* Stats=nullptr;
            if(Template.TryGetArrayField(TEXT("intStats"),Stats))for(const auto& V:*Stats)
            {
                if(!V.IsValid() || V->Type!=EJson::Object)continue;
                int32 Key=0,Value=0;const auto S=V->AsObject();
                if(S->TryGetNumberField(TEXT("key"),Key) && Key==95 && S->TryGetNumberField(TEXT("value"),Value) && Value==8)return EGroup::Npc;
            }
            return EGroup::Skip;
        }
        case 11:case 15:case 41:case 69:case 71:return EGroup::Skip;
        default:return EGroup::Other;
    }
}

inline void Append(const TSharedPtr<FJsonObject>& Cache,uint32 Block,TSet<uint32>& Seen,TArray<FMarker>& Out)
{
    const TSharedPtr<FJsonObject> *Value=nullptr,*Templates=nullptr;
    const TArray<TSharedPtr<FJsonValue>>* Spawns=nullptr;
    if(!Cache || !Cache->TryGetObjectField(TEXT("value"),Value) || !Cache->TryGetObjectField(TEXT("templates"),Templates) ||
        !(*Value)->TryGetArrayField(TEXT("weenies"),Spawns))return;
    for(const auto& V:*Spawns)
    {
        if(!V.IsValid() || V->Type!=EJson::Object)continue;
        const auto Spawn=V->AsObject();
        uint32 Id=0,Wcid=0,Cell=0;int32 Type=0;double X=0,Y=0,Z=0;
        const TSharedPtr<FJsonObject> *T=nullptr,*Pos=nullptr,*Frame=nullptr,*Origin=nullptr;
        const TArray<TSharedPtr<FJsonValue>>* Strings=nullptr;
        if(!Spawn->TryGetNumberField(TEXT("id"),Id) || !Id || Seen.Contains(Id) || !Spawn->TryGetNumberField(TEXT("wcid"),Wcid) ||
            !(*Templates)->TryGetObjectField(FString::Printf(TEXT("%u"),Wcid),T) || !(*T)->TryGetNumberField(TEXT("weenieType"),Type) ||
            !Spawn->TryGetObjectField(TEXT("pos"),Pos) || !(*Pos)->TryGetNumberField(TEXT("objcell_id"),Cell) ||
            (Cell&0xffff0000u)!=Block || (Cell&65535)<256 || !(*Pos)->TryGetObjectField(TEXT("frame"),Frame) ||
            !(*Frame)->TryGetObjectField(TEXT("origin"),Origin) || !(*Origin)->TryGetNumberField(TEXT("x"),X) ||
            !(*Origin)->TryGetNumberField(TEXT("y"),Y) || !(*Origin)->TryGetNumberField(TEXT("z"),Z) ||
            !FMath::IsFinite(X) || !FMath::IsFinite(Y) || !FMath::IsFinite(Z) || !(*T)->TryGetArrayField(TEXT("stringStats"),Strings))continue;
        const EGroup Group=TemplateGroup(Type,**T);if(Group==EGroup::Skip)continue;
        for(const auto& Field:*Strings)
        {
            if(!Field.IsValid() || Field->Type!=EJson::Object)continue;
            int32 Key=0;FString Name;const auto Stat=Field->AsObject();
            if(!Stat->TryGetNumberField(TEXT("key"),Key) || Key!=1 || !Stat->TryGetStringField(TEXT("value"),Name) || Name.IsEmpty())continue;
            FACEPosition P;P.CellId=int32(Cell);P.Location=FVector(X,Y,Z);
            Seen.Add(Id);Out.Add({Id,Name.Left(256),P,Group});break;
        }
    }
}
}
