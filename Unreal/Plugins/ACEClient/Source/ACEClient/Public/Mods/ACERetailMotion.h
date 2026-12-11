#pragma once
#include "CoreMinimal.h"
#include "Dom/JsonObject.h"

// Each plugin releases only the inputs it claimed. Manual takeover releases both.
struct FACERetailMotion
{
    TMap<FString,uint8> Claims; // plugin id -> inputs it holds
    uint8 Active=0;
    static constexpr uint8 Walk=64;
    uint8 Wanted() const { uint8 Mask=0; for(const auto& Claim:Claims) Mask|=Claim.Value; return Mask; }
    void Clear(const FString& Owner) { Claims.Remove(Owner); }
    void Reset() { Claims.Reset(); Active=0; }
    bool Apply(const FString& Owner,double Mask)
    {
        if(Owner.IsEmpty()||!FMath::IsFinite(Mask)||Mask<0||Mask>127||int32(Mask)!=Mask)return false;
        if(Mask==0) Claims.Remove(Owner); else Claims.Add(Owner,uint8(Mask));
        return true;
    }
    void Observe(float F,float R,float T,bool Walking)
    {
        Active=(F>0?1:0)|(F<0?2:0)|(T>0?4:0)|(T<0?8:0)|(R>0?16:0)|(R<0?32:0)|(Walking?Walk:0);
    }
    void Drive(float& F,float& R,float& T) const
    {
        const uint8 Mask=Wanted();
        F=float(bool(Mask&1))-float(bool(Mask&2)); T=float(bool(Mask&4))-float(bool(Mask&8));
        R=float(bool(Mask&16))-float(bool(Mask&32));
    }
    void Snapshot(const FString& Owner,const TSharedPtr<FJsonObject>& Out) const
    {
        auto Row=MakeShared<FJsonObject>();Row->SetNumberField(TEXT("wanted"),Claims.FindRef(Owner));
        Row->SetNumberField(TEXT("active"),Active);Out->SetObjectField(TEXT("retail_motion"),Row);
    }
};
