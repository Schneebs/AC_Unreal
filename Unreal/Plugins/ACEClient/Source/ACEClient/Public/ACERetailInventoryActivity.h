#pragma once
#include "CoreMinimal.h"

enum class EACERetailInventoryMove : uint8 { Merge=1, Split=2, Pickup=4, Move=5, Drop=6, Equip=7 };
struct FACERetailInventoryActivity
{
    struct FRequest { EACERetailInventoryMove Kind; int32 Item,Target; double Until; int32 ExpectedStack; };
    TArray<FRequest> Pending;
    void Begin(EACERetailInventoryMove Kind,int32 Item,int32 Target,double Now,int32 ExpectedStack=INDEX_NONE)
    {
        Pending.RemoveAll([Now](const FRequest& R){return R.Until<=Now;});
        if(Pending.Num()>=64)Pending.RemoveAt(0);
        Pending.Add(FRequest{Kind,Item,Target,Now+5.,ExpectedStack});
    }
    int32 Current(double Now) const
    {
        for(int32 I=Pending.Num()-1;I>=0;--I)if(Pending[I].Until>Now)return static_cast<int32>(Pending[I].Kind);
        return 0;
    }
    template<class Predicate> void Finish(int32 Item,Predicate Matches)
    {
        const int32 Index=Pending.IndexOfByPredicate([&](const FRequest& R){return R.Item==Item&&Matches(R);});
        if(Index!=INDEX_NONE)Pending.RemoveAt(Index);
    }
    void Stack(int32 Item,int32 Count) { Finish(Item,[Count](const FRequest& R){return (R.Kind==EACERetailInventoryMove::Merge||R.Kind==EACERetailInventoryMove::Split)&&(R.ExpectedStack==INDEX_NONE||R.ExpectedStack==Count);}); }
    void Contain(int32 Item,int32 Target) { Finish(Item,[Target](const FRequest& R){return (R.Kind==EACERetailInventoryMove::Pickup||R.Kind==EACERetailInventoryMove::Move)&&R.Target==Target;}); }
    void Equip(int32 Item,int32 Location) { Finish(Item,[Location](const FRequest& R){return R.Kind==EACERetailInventoryMove::Equip&&R.Target==Location;}); }
    void Drop(int32 Item) { Finish(Item,[](const FRequest& R){return R.Kind==EACERetailInventoryMove::Drop;}); }
    void Remove(int32 Item) { Finish(Item,[](const FRequest& R){return (R.Kind==EACERetailInventoryMove::Merge&&R.ExpectedStack<=0)||R.Kind==EACERetailInventoryMove::Drop;}); }
    void Refuse(int32 Item) { Finish(Item,[](const FRequest&){return true;}); }
};
