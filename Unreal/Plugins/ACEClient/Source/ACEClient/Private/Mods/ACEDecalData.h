#pragma once

#include "ACEInputBindings.h"
#include "Protocol/ACEBinaryWriter.h"

namespace ACEDecalData
{
    inline FString Keymap()
    {
        FString Row=TEXT("KEYMAP");
        for(const auto& Action:ACEInputBindings::Actions())
        {
            const FString Name=ACEInputBindings::RetailActionName(Action.Key);
            const auto Key=ACEInputBindings::LiveKeyboardKey(Action.Key);
            if(Name.IsEmpty()||!Key.IsValid())continue;
            const uint32 *Virtual=nullptr,*Character=nullptr;
            FInputKeyManager::Get().GetCodesFromKey(Key,Virtual,Character);
            uint32 Code=Virtual?*Virtual:0;
            if(!Code && Character && *Character<128 && FChar::IsAlnum(TCHAR(*Character)))
                Code=FChar::ToUpper(TCHAR(*Character));
            if(Code)Row+=FString::Printf(TEXT("\t%s\t%u"),*Name,Code);
        }
        return Row+TEXT("\n");
    }

    inline FString Properties(const FACESession& Session)
    {
        const auto& V=Session.GetPlayerVitals();
        FACEBinaryWriter W;
        uint32 Flags=0;
        W.WriteUInt32(0);W.WriteUInt32(V.DescriptionType);
        auto Table=[&](uint32 Flag,const auto& Values,auto Write)
        {
            if(Values.IsEmpty())return;
            Flags|=Flag;
            W.WriteUInt16(Values.Num());W.WriteUInt16(0);
            for(const auto& Pair:Values){W.WriteUInt32(Pair.Key);Write(Pair.Value);}
        };
        Table(1,V.StatQualityInts,[&](int32 I){W.WriteInt32(I);});
        Table(0x80,V.QualityInt64s,[&](int64 I){W.WriteUInt64(I);});
        Table(2,V.QualityBools,[&](bool B){W.WriteUInt32(B?1:0);});
        Table(4,V.QualityDoubles,[&](double D){W.WriteDouble(D);});
        Table(0x10,V.QualityStrings,[&](const FString& S){W.WriteString16L(S);});
        Table(8,V.QualityDataIds,[&](uint32 I){W.WriteUInt32(I);});
        Table(0x40,V.QualityInstanceIds,[&](int32 I){W.WriteInt32(I);});
        Table(0x20,Session.GetPlayerPositionQualities(),[&](const FACEPosition& P)
        {
            W.WriteUInt32(P.CellId);
            W.WriteFloat(P.Location.X);W.WriteFloat(P.Location.Y);W.WriteFloat(P.Location.Z);
            W.WriteFloat(P.RotationW);W.WriteFloat(P.RotationXYZ.X);W.WriteFloat(P.RotationXYZ.Y);W.WriteFloat(P.RotationXYZ.Z);
        });
        W.WriteUInt32At(0,Flags);
        return TEXT("PROPERTIES\t")+FBase64::Encode(W.GetData())+TEXT("\n");
    }

    // Rebuild the parts of PlayerDescription consumed by plugins enabled after login.
    inline FString CharacterVectors(const FACESession& Session)
    {
        const auto& V=Session.GetPlayerVitals();
        FACEBinaryWriter W;
        const uint32 Mask=V.DescriptionAttributeMask&0x1ff;
        W.WriteUInt32(Mask?1:0);
        W.WriteUInt32(V.DescriptionVectorHeader);
        if(Mask)
        {
            W.WriteUInt32(Mask);
            const int32 Starts[]={V.StrengthStart,V.EnduranceStart,V.QuicknessStart,V.CoordinationStart,V.FocusStart,V.SelfStart};
            for(int32 Id=1;Id<=6;++Id)
            {
                if(!(Mask&(1u<<(Id-1))))continue;
                W.WriteInt32(V.GetAttributeRanks(Id));W.WriteInt32(Starts[Id-1]);W.WriteInt32(V.GetAttributeXpSpent(Id));
            }
            auto Vital=[&](uint32 Flag,int32 Ranks,int32 Start,int32 Xp,int32 Current)
            {
                if(!(Mask&Flag))return;
                W.WriteInt32(Ranks);W.WriteInt32(Start);W.WriteInt32(Xp);W.WriteInt32(Current);
            };
            Vital(0x40,V.HealthRanks,V.HealthStart,V.HealthXpSpent,V.Health);
            Vital(0x80,V.StaminaRanks,V.StaminaStart,V.StaminaXpSpent,V.Stamina);
            Vital(0x100,V.ManaRanks,V.ManaStart,V.ManaXpSpent,V.Mana);
        }
        return TEXT("LOGINVECTORS\t")+FBase64::Encode(W.GetData())+TEXT("\n");
    }

    inline FString CharacterOptions(const FACESession& Session)
    {
        FACEBinaryWriter W;
        const auto& Components=Session.GetDesiredComponents();
        TArray<int32> Shortcuts;
        for(int32 Slot=0;Slot<100;++Slot)
            if(Session.GetShortcutObject(Slot))Shortcuts.Add(Slot);
        const uint32 Flags=0x460 | (Shortcuts.IsEmpty()?0:1) | (Components.IsEmpty()?0:8);
        W.WriteUInt32(Flags);W.WriteUInt32(Session.GetCharacterOptions1());
        if(!Shortcuts.IsEmpty())
        {
            W.WriteInt32(Shortcuts.Num());
            for(int32 Slot:Shortcuts){W.WriteInt32(Slot);W.WriteInt32(Session.GetShortcutObject(Slot));W.WriteUInt32(0);}
        }
        for(int32 Bar=0;Bar<8;++Bar)
        {
            const auto& Spells=Session.GetSpellBar(Bar);
            int32 Count=Spells.Num();
            while(Count>0 && Spells[Count-1]==0)--Count;
            W.WriteInt32(Count);
            for(int32 Slot=0;Slot<Count;++Slot)W.WriteInt32(Spells[Slot]);
        }
        if(!Components.IsEmpty())
        {
            constexpr int32 Buckets=256;
            W.WriteUInt16(Components.Num());W.WriteUInt16(Buckets);
            TArray<int32> Keys;
            Components.GetKeys(Keys);
            Keys.StableSort([](int32 A,int32 B){return (A&255)<(B&255);});
            for(int32 Key:Keys){W.WriteInt32(Key);W.WriteInt32(Components.FindChecked(Key));}
        }
        W.WriteUInt32(Session.GetSpellbookFilters());W.WriteUInt32(Session.GetCharacterOptions2());
        return TEXT("LOGINOPTIONS\t")+FBase64::Encode(W.GetData())+TEXT("\n");
    }

    inline FString Fellowship(const FACESession& Session)
    {
        const auto& Group=Session.GetFellowship();
        FString Rows=FString::Printf(TEXT("GROUP\t%d\t%d\t%s\t%d\t%d\t%d\n"),Group.bValid?Group.LeaderGuid:0,
            Session.FellowshipUpdatesRequested()?1:0,*FBase64::Encode(Group.Name),Group.bOpen?1:0,Group.bShareXP?1:0,Group.bEvenShare?1:0);
        if(Group.bValid)
            for(const auto& F:Group.Members)
                Rows+=FString::Printf(TEXT("FELLOW\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%s\t%d\n"),F.Guid,F.Level,
                    F.HealthMax,F.StaminaMax,F.ManaMax,F.HealthCur,F.StaminaCur,F.ManaCur,F.bShareLoot?1:0,
                    *FBase64::Encode(F.Name),FPlatformTime::Seconds()-F.VitalsReceivedAt<10.?1:0);
        return Rows;
    }
}
