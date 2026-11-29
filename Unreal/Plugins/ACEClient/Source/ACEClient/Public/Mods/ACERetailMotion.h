#pragma once
#include "CoreMinimal.h"
#include "Dom/JsonObject.h"

// Each plugin releases only the inputs it claimed. Manual takeover releases both.
struct FACERetailMotion
{
    uint8 UCM=0, Belt=0, Active=0;
    static constexpr uint8 Walk=64;
    uint8 Wanted() const { return UCM|Belt; }
    void Clear(const FString& Owner) { if(Owner==TEXT("ucm")) UCM=0; else if(Owner==TEXT("utilitybelt")) Belt=0; }
    void Reset() { UCM=Belt=Active=0; }
    bool Apply(const FString& Owner,double Mask)
    {
        if(!FMath::IsFinite(Mask)||Mask<0||Mask>127||int32(Mask)!=Mask)return false;
        if(Owner==TEXT("ucm")) UCM=uint8(Mask);
        else if(Owner==TEXT("utilitybelt")) Belt=uint8(Mask);
        else return false;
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
        auto Row=MakeShared<FJsonObject>();Row->SetNumberField(TEXT("wanted"),Owner==TEXT("ucm")?UCM:Belt);
        Row->SetNumberField(TEXT("active"),Active);Out->SetObjectField(TEXT("retail_motion"),Row);
    }
};
