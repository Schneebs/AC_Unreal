#pragma once
#include "ACEClassicLootStream.h"
#include "ACEVTProfile.h"
#include "Dom/JsonValue.h"

namespace ACEClassicLootStream
{
struct FIndexedRule
{
    FString Label, Expression;
    int32 Priority=0, Action=0, FirstCondition=0, ConditionCount=0;
    TOptional<int32> KeepCount;
    bool Disabled=false;
};

struct FRuntimeIndex
{
    bool HasEnabledSalvage = false;
    TArray<FIndexedRule> Rules;
    TArray<FRequirement> Conditions;
    TArray<int32> References;

    TArray<TPair<FString,FString>> Trailer;

    // Compile the file-level policy once, independently of the requested rule page.
    bool ApplySalvagePolicy(FJsonObject& Profile,TArray<FString>& Issues) const
    {
        TArray<TSharedPtr<FJsonValue>> Extras;
        for(const auto& Section:Trailer)
        {
            auto Entry=MakeShared<FJsonObject>();
            Entry->SetStringField(TEXT("name"),Section.Key);
            Entry->SetStringField(TEXT("body"),Section.Value);
            Extras.Add(MakeShared<FJsonValueObject>(Entry));
        }
        auto Doc=MakeShared<FJsonObject>();
        Doc->SetStringField(TEXT("format"),TEXT("utl"));
        Doc->SetArrayField(TEXT("rules"),{});
        Doc->SetArrayField(TEXT("extras"),MoveTemp(Extras));
        const int32 Before=Issues.Num();
        auto Converted=ACEVTProfile::Convert(Doc,Issues);
        if(!Converted || Issues.Num()!=Before) return false;
        const TSharedPtr<FJsonObject>* Policy=nullptr;
        if(Converted->TryGetObjectField(TEXT("salvage_policy"),Policy))
            Profile.SetObjectField(TEXT("salvage_policy"),*Policy);
        else
            Profile.RemoveField(TEXT("salvage_policy"));
        return true;
    }

    TSharedPtr<FJsonObject> ConvertRule(int32 Ordinal,TArray<FString>& Issues) const
    {
        if(!Rules.IsValidIndex(Ordinal))
        {
            Issues.Add(TEXT("Loot rule ordinal is outside the profile."));
            return nullptr;
        }
        const auto& Row=Rules[Ordinal];
        auto Rule=MakeShared<FJsonObject>();
        Rule->SetStringField(TEXT("label"),Row.Label);
        Rule->SetStringField(TEXT("expression"),Row.Expression);
        Rule->SetNumberField(TEXT("priority"),Row.Priority);
        Rule->SetNumberField(TEXT("action_id"),Row.Action);
        if(Row.KeepCount.IsSet()) Rule->SetNumberField(TEXT("amount"),Row.KeepCount.GetValue());
        TArray<TSharedPtr<FJsonValue>> Requirements;
        // A disabled rule never evaluates predicates. Preserve the converted action and quota.
        if (Row.Disabled)
        {
            auto Marker=MakeShared<FJsonObject>();
            Marker->SetNumberField(TEXT("type"),9999);
            Marker->SetStringField(TEXT("body"),TEXT("True"));
            Requirements.Add(MakeShared<FJsonValueObject>(Marker));
        }
        for(int32 Offset=0;!Row.Disabled && Offset<Row.ConditionCount;++Offset)
        {
            const auto& Condition=Conditions[References[Row.FirstCondition+Offset]];
            auto Entry=MakeShared<FJsonObject>();
            Entry->SetNumberField(TEXT("type"),Condition.Type);
            Entry->SetStringField(TEXT("body"),Condition.Body);
            Requirements.Add(MakeShared<FJsonValueObject>(Entry));
        }
        Rule->SetArrayField(TEXT("requirements"),MoveTemp(Requirements));
        auto Doc=MakeShared<FJsonObject>();
        Doc->SetStringField(TEXT("format"),TEXT("utl"));
        Doc->SetArrayField(TEXT("extras"),{});
        Doc->SetArrayField(TEXT("rules"),{MakeShared<FJsonValueObject>(Rule)});
        const int32 Before=Issues.Num();
        auto Converted=ACEVTProfile::Convert(Doc,Issues);
        if(!Converted || Issues.Num()!=Before) return nullptr;
        return Converted->GetArrayField(TEXT("loot_rules"))[0]->AsObject();
    }

    bool ValidateForRuntime(FString& Error) const
    {
        // Conversion is independent per condition. Check each distinct condition
        // once, even when a large profile repeats it in thousands of rules.
        TSet<int32> Checked;
        FRuntimeIndex Probe;
        auto& Sample=Probe.Rules.AddDefaulted_GetRef();
        Sample.Action=1;
        Sample.ConditionCount=1;
        Probe.References.Add(0);
        Probe.Conditions.AddDefaulted();
        for(int32 Ordinal=0;Ordinal<Rules.Num();++Ordinal)
        {
            const auto& Rule=Rules[Ordinal];
            auto Fail=[&](const FString& Detail)
            {
                Error=FString::Printf(TEXT("Rule %d (%s): %s"),Ordinal+1,*Rule.Label,*Detail);
                return false;
            };
            if(!Rule.Disabled && (Rule.Action<0 || (Rule.Action>4 && Rule.Action!=10)))
                return Fail(TEXT("Custom loot action requires its original plugin."));
            int32 Count=0;
            for(int32 I=0;I<Rule.ConditionCount;++I)
            {
                const int32 Id=References[Rule.FirstCondition+I];
                if(Conditions[Id].Type==9999) continue;
                ++Count;
                if(Rule.Disabled || Checked.Contains(Id)) continue;
                Probe.Conditions[0]=Conditions[Id];
                TArray<FString> Issues;
                if(!Probe.ConvertRule(0,Issues)) return Fail(FString::Join(Issues,TEXT("; ")));
                Checked.Add(Id);
            }
            if(!Rule.Disabled && Count>ACEVTProfile::MaxLootConditions)
                return Fail(TEXT("Too many conditions for the runtime matcher."));
        }
        return true;
    }

    static TUniquePtr<FRuntimeIndex> Load(const FString& Path,FString& Error)
    {
        auto Reader=FReader::Open(Path,Error);
        if(!Reader) return nullptr;
        auto Index=MakeUnique<FRuntimeIndex>();
        TMap<int32,TMap<FString,int32>> ByType;
        Index->Rules.Reserve(Reader->GetRuleCount());
        for(int32 Ordinal=0;Ordinal<Reader->GetRuleCount();++Ordinal)
        {
            FRule Source;
            if(!Reader->ReadRule(Source,Error)) return nullptr;
            auto& Rule=Index->Rules.AddDefaulted_GetRef();
            Rule.Label=MoveTemp(Source.Label);
            Rule.Expression=MoveTemp(Source.Expression);
            Rule.Priority=Source.Priority;
            Rule.Action=Source.Action;
            Rule.KeepCount=Source.KeepCount;
            Rule.Disabled=Source.Disabled;
            if (!Rule.Disabled && Rule.Action == 2) Index->HasEnabledSalvage = true;
            Rule.FirstCondition=Index->References.Num();
            Rule.ConditionCount=Source.Requirements.Num();
            for(auto& Condition:Source.Requirements)
            {
                auto& Bodies=ByType.FindOrAdd(Condition.Type);
                if(const int32* Existing=Bodies.Find(Condition.Body))
                    Index->References.Add(*Existing);
                else
                {
                    const int32 Id=Index->Conditions.Num();
                    Bodies.Add(Condition.Body,Id);
                    Index->Conditions.Add(MoveTemp(Condition));
                    Index->References.Add(Id);
                }
            }
        }
        if(!Reader->ReadTrailer(Index->Trailer,Error)) return nullptr;
        return Index;
    }
};
}
