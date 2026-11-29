#pragma once
#include "CoreMinimal.h"
#include "ACETypes.h"

struct FACEVoidRaresTrainer
{
    bool Enabled=false;
    int32 Player=0,Level=0,Next=4,Pending=0,Attempts=0;
    double Sent=0;
    void Set(bool Start)
    {
        if(Enabled==Start)return;
        *this=FACEVoidRaresTrainer{};Enabled=Start;
    }
    void Leave(){Player=0;Level=0;Next=4;Pending=0;Attempts=0;}
    template<typename FCost,typename FSend>
    void Tick(int32 CurrentPlayer,const FACEPlayerVitals& V,double Now,FCost Cost,FSend Send)
    {
        if(!Enabled||!CurrentPlayer||!V.bValid||V.Level<=0)return;
        if(Player!=CurrentPlayer){Leave();Player=CurrentPlayer;}
        if(Level!=V.Level){Level=V.Level;Next=0;}
        // A valid health/vitals update can precede the description's skill vector
        // and credit property. A received zero is different from an absent balance.
        if(!V.StatQualityInts.Contains(24))return;
        const auto Skill=[&](int32 Id)->const FACESkillInfo*
        {return V.Skills.FindByPredicate([&](const auto& S){return S.SkillId==Id;});};
        static constexpr int32 Ids[]={16,35,31,6},Minimum[]={8,4,8,10};
        if(Pending)
        {
            const auto* Row=Skill(Pending);
            if(Row&&Row->AdvancementClass>=2){Pending=0;Attempts=0;}
            else if(Now-Sent<20.)return;
            else
            {
                const int32 Index=Pending==16?0:Pending==35?1:Pending==31?2:3;
                const int32 Price=Cost(Pending);
                if(Row&&Row->AdvancementClass<2&&Attempts<21&&Price>0&&V.AvailableSkillCredits>=FMath::Max(Price,Minimum[Index]))
                {++Attempts;Sent=Now;Send(Pending,Price);return;}
                Pending=0;Attempts=0;
            }
        }
        while(Next<4)
        {
            const int32 Index=Next,Id=Ids[Index];
            if(V.AvailableSkillCredits<Minimum[Index]){++Next;continue;}
            const auto* Row=Skill(Id);
            if(!Row)return; // Revisit this candidate when its authoritative row arrives.
            ++Next;
            if(Row->AdvancementClass>=2)continue;
            const int32 Price=Cost(Id);
            if(Price<=0||V.AvailableSkillCredits<Price)continue;
            Pending=Id;Attempts=1;Sent=Now;Send(Id,Price);return;
        }
    }
};
