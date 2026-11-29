#include "Mods/ACEPluginGearBaseline.h"
#include "HAL/CriticalSection.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "ACEGearSelected.inl"
#include "Misc/SecureHash.h"
#include "Serialization/JsonSerializer.h"

#include "ACEGearHistory.inl"

namespace ACEPluginGearBaseline
{
namespace
{
    FString Text(const TSharedPtr<FJsonObject>& Row,const TCHAR* Key)
    { FString Value;if(Row)Row->TryGetStringField(Key,Value);return Value; }
    double Number(const TSharedPtr<FJsonObject>& Row,const TCHAR* Key,double Default=0)
    { double Value;if(Row&&Row->TryGetNumberField(Key,Value)&&FMath::IsFinite(Value))return Value;return Default; }
    bool Safe(const FString& V)
    { return !V.IsEmpty() && V.Len()<=128 && V!=TEXT(".") && V!=TEXT("..") && !V.EndsWith(TEXT(".")) && !V.EndsWith(TEXT(" ")) && FPaths::MakeValidFileName(V)==V; }
    bool Read(const FString& Path,TSharedPtr<FJsonObject>& Value)
    {
        FString Text;
        return IFileManager::Get().FileSize(*Path)<=8*1024*1024 && FFileHelper::LoadFileToString(Text,*Path)
            && FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text),Value) && Value.IsValid();
    }
    // Numeric LootProps win over older appraisal text. Total armor level includes
    // wearer buffs, so only the actual rolled armor modifier belongs here.
    FString ModifierSummary(const TSharedPtr<FJsonObject>& Piece,const TSharedPtr<FJsonObject>& Ints)
    {
        struct FLine{int32 Key,Rating;const TCHAR* Label;};
        static constexpr FLine Catalog[]={
            {19,379,TEXT("HP")},
            {25,0,TEXT("AL")},
            {28,370,TEXT("DR")},
            {29,374,TEXT("CDR")},
            {31,376,TEXT("Heal")},
            {32,0,TEXT("Dur")},
            {33,372,TEXT("Crit")},
            {41,0,TEXT("FortV")},
            {42,0,TEXT("Mend")},
            {43,0,TEXT("Attr")},
            {44,0,TEXT("%HP")},
            {45,0,TEXT("Cheat")},
            {46,0,TEXT("Regen")},
            {47,0,TEXT("HP%")},
            {48,0,TEXT("LoH")},
            {49,0,TEXT("Reinf")},
            {50,371,TEXT("DRes")},
            {51,375,TEXT("CDRes")},
            {52,373,TEXT("CRes")},
            {53,377,TEXT("NRes")},
            {54,0,TEXT("CoS")},
        };
        TArray<FString> Values;
        bool HasNumeric=false;
        if(Number(Ints,TEXT("58999"))>=1)
            for(const auto& Line:Catalog)if(Ints->HasField(FString::FromInt(58000+Line.Key))){HasNumeric=true;break;}
        if(!HasNumeric)
        {
            for(const TCHAR* Key:{TEXT("use"),TEXT("description")})
            {
                TArray<FString> Lines;Text(Piece,Key).ParseIntoArrayLines(Lines,false);
                bool Section=false;
                for(FString Line:Lines)
                {
                    Line.TrimStartAndEndInline();
                    if(!Section){Section=Line==TEXT("Modifiers:");continue;}
                    if(!Line.RemoveFromStart(TEXT("- ")))break;
                    Values.Add(Line.Left(120));if(Values.Num()>=24)break;
                }
                if(!Values.IsEmpty())return FString::Join(Values,TEXT(", ")).Left(800);
            }
            if(Number(Ints,TEXT("58999"))>=1)return TEXT("Tier 11+ marker without numeric or text modifiers");
        }
        for(const auto& Line:Catalog)
        {
            if(!HasNumeric && !Line.Rating)continue;
            const FString Key=FString::FromInt(HasNumeric?58000+Line.Key:Line.Rating);
            const int32 V=int32(Number(Ints,*Key));if(V==0)continue;
            Values.Add(FString(Line.Label)+TEXT(" ")+(V>0?FString::FromInt(V):FString(TEXT("?"))));
        }
        return FString::Join(Values,TEXT(", "));
    }
    bool ValidPieces(const TArray<TSharedPtr<FJsonValue>>& Pieces)
    {
        if(Pieces.IsEmpty()||Pieces.Num()>64)return false;
        TSet<uint32> Seen;
        for(const auto& V:Pieces)
        {
            if(!V.IsValid()||V->Type!=EJson::Object)return false;
            const auto Piece=V->AsObject();
            const double Id=Number(Piece,TEXT("id")),Class=Number(Piece,TEXT("object_class"));
            if(Id<1||Id>MAX_uint32||FMath::FloorToDouble(Id)!=Id||Seen.Contains(uint32(Id))||
                Class<2||Class>4||Number(Piece,TEXT("equipped_slot"))<=0||!Piece->HasTypedField<EJson::String>(TEXT("name")))return false;
            Seen.Add(uint32(Id));
        }
        return true;
    }
    TSharedPtr<FJsonObject> Summary(const TSharedPtr<FJsonObject>& Document)
    {
        auto Result=MakeShared<FJsonObject>();TArray<TSharedPtr<FJsonValue>> Rows;
        for(const TCHAR* Field:{TEXT("revision"),TEXT("saved_at"),TEXT("source"),TEXT("capture_notes"),TEXT("policy_version"),TEXT("token"),TEXT("server"),TEXT("character")})
            if(auto Value=Document->TryGetField(Field))Result->SetField(Field,Value);
        for(const auto& Value:Document->GetArrayField(TEXT("pieces")))
        {
            const auto Piece=Value->AsObject();auto Row=MakeShared<FJsonObject>();
            for(const TCHAR* Field:{TEXT("id"),TEXT("name"),TEXT("object_class"),TEXT("equipped_slot"),TEXT("fresh"),TEXT("identified")})
                if(auto V=Piece->TryGetField(Field))Row->SetField(Field,V);
            const TSharedPtr<FJsonObject>* Ints=nullptr;
            if(Piece->HasField(TEXT("retail")))Row->SetBoolField(TEXT("imported"),true);
            if(Piece->TryGetObjectField(TEXT("int_properties"),Ints))
            {
                Row->SetStringField(TEXT("modifiers"),ModifierSummary(Piece,*Ints));
                Row->SetNumberField(TEXT("tier"),Number(*Ints,TEXT("50109")));
                Row->SetNumberField(TEXT("coverage"),Number(*Ints,TEXT("218103821")));
            }
            const TArray<TSharedPtr<FJsonValue>>* Spells=nullptr;
            if(Piece->TryGetArrayField(TEXT("spell_ids"),Spells))Row->SetNumberField(TEXT("spell_count"),Spells->Num());
            Rows.Add(MakeShared<FJsonValueObject>(Row));
        }
        Result->SetArrayField(TEXT("pieces"),Rows);return Result;
    }
}
bool Run(const FString& Root,const FString& World,const FString& Character,const FString& Operation,
    const TSharedPtr<FJsonObject>& Request,const TSharedPtr<FJsonObject>& Inventory,
    TSharedPtr<FJsonObject>& Preview,TSharedPtr<FJsonObject>& Result,FString& Error,TFunctionRef<void(uint32,FJsonObject&)> FillAppraisal)
{
    if(!Safe(World)||!Safe(Character)){Error=TEXT("Gear baseline requires an active character and server");return false;}
    const FString Dir=Root/World/Character,Path=Dir/TEXT("gear-baseline.json");
    auto& Files=IFileManager::Get();
    FSystemWideCriticalSection Lock(TEXT("ACEGearBaseline-")+FMD5::HashAnsiString(*Path.ToLower()),FTimespan::FromMilliseconds(15));
    if(!Lock.IsValid()){Error=TEXT("Gear baseline busy");return false;}
    if(Operation==TEXT("gear_history_append") || Operation==TEXT("gear_history_read")) return ACEGearHistory::Run(Dir,Operation,Request,Result,Error);
    if(Operation==TEXT("gear_cancel")){Preview.Reset();return true;}
    TSharedPtr<FJsonObject> Saved;
    const bool NativeSaved=Files.FileExists(*Path);
    const FString Imported=FPaths::GetPath(Root)/TEXT("Library/r_gear/worlds")/World/TEXT("characters")/Character/TEXT("gear-baseline.json");
    const FString Source=NativeSaved?Path:Imported;
    if(NativeSaved || Files.FileExists(*Imported))
    {
        const TArray<TSharedPtr<FJsonValue>>* Pieces=nullptr;
        if(!Read(Source,Saved)||Text(Saved,TEXT("server"))!=World||Text(Saved,TEXT("character"))!=Character||
            Number(Saved,TEXT("schema"))!=1||!Saved->TryGetArrayField(TEXT("pieces"),Pieces)||!ValidPieces(*Pieces)||Number(Saved,TEXT("revision"))<1)
        {Error=TEXT("Existing baseline is unreadable or belongs to another character");return false;}
    }
    if(Operation==TEXT("gear_check") || Operation==TEXT("gear_check_result")) return ACEGearSelected::Handle(Path,Operation,Request,Inventory,Saved,Result,Error,FillAppraisal);
    const double Revision=Number(Saved,TEXT("revision"));
    if(Operation==TEXT("gear_show"))
    {
        Result=Saved?Summary(Saved):MakeShared<FJsonObject>();
        if(!Saved)Result->SetNumberField(TEXT("revision"),0);
        return true;
    }
    if(Operation==TEXT("gear_preview"))
    {
        const TArray<TSharedPtr<FJsonValue>> *Items=nullptr,*Expected=nullptr;
        if(!Inventory||!Inventory->TryGetArrayField(TEXT("inventory"),Items)||!Request->TryGetArrayField(TEXT("pieces"),Expected)||Expected->IsEmpty()||Expected->Num()>64)
        {Error=TEXT("Invalid worn gear capture");return false;}
        TMap<uint32,double> Before;
        for(const auto& V:*Expected)
        {
            if(!V||V->Type!=EJson::Object){Error=TEXT("Invalid worn gear identity");return false;}
            const auto Row=V->AsObject();const double Id=Number(Row,TEXT("id"));
            if(Id<1||Id>MAX_uint32||FMath::FloorToDouble(Id)!=Id||Before.Contains(uint32(Id))){Error=TEXT("Invalid worn gear identity");return false;}
            Before.Add(uint32(Id),Number(Row,TEXT("before")));
        }
        TArray<TSharedPtr<FJsonValue>> Pieces;
        for(const auto& V:*Items)
        {
            const auto Item=V->AsObject();const int32 Class=int32(Number(Item,TEXT("object_class")));
            if(Class<2||Class>4||!Number(Item,TEXT("equipped_slot")))continue;
            double Stamp=0;
            if(!Before.RemoveAndCopyValue(uint32(Number(Item,TEXT("id"))),Stamp)){Error=TEXT("Worn gear changed during capture");return false;}
            auto Piece=MakeShared<FJsonObject>();
            for(const TCHAR* Field:{TEXT("id"),TEXT("wcid"),TEXT("name"),TEXT("object_class"),TEXT("equipped_slot"),TEXT("identified"),
                TEXT("appraisal_received_at"),TEXT("int_properties"),TEXT("spell_ids"),TEXT("inherent_spell_ids"),TEXT("active_spell_ids")})
                if(auto Value=Item->TryGetField(Field))Piece->SetField(Field,Value);
            FillAppraisal(uint32(Number(Item,TEXT("id"))),*Piece);
            Piece->SetBoolField(TEXT("fresh"),Number(Item,TEXT("appraisal_received_at"))>Stamp);
            Pieces.Add(MakeShared<FJsonValueObject>(Piece));
        }
        if(!Before.IsEmpty()){Error=TEXT("Worn gear changed during capture");return false;}
        Preview=MakeShared<FJsonObject>();
        Preview->SetArrayField(TEXT("pieces"),Pieces);Preview->SetNumberField(TEXT("schema"),1);
        Preview->SetNumberField(TEXT("revision"),Revision);Preview->SetStringField(TEXT("server"),World);
        Preview->SetStringField(TEXT("character"),Character);Preview->SetStringField(TEXT("token"),FGuid::NewGuid().ToString(EGuidFormats::Digits));
        Result=Summary(Preview);return true;
    }
    if(Operation!=TEXT("gear_confirm")||!Preview||Text(Preview,TEXT("token"))!=Text(Request,TEXT("token"))||
        Text(Preview,TEXT("server"))!=World||Text(Preview,TEXT("character"))!=Character||Number(Preview,TEXT("revision"))!=Revision)
    {Error=TEXT("Preview expired or baseline changed; capture again");return false;}
    auto Next=MakeShared<FJsonObject>(*Preview);Next->SetNumberField(TEXT("revision"),Revision+1);
    Next->SetStringField(TEXT("source"),TEXT("native"));Next->SetStringField(TEXT("saved_at"),FDateTime::UtcNow().ToIso8601());Next->RemoveField(TEXT("token"));
    FString JSON;FJsonSerializer::Serialize(Next,TJsonWriterFactory<>::Create(&JSON));
    if(FTCHARToUTF8(*JSON).Length()>8*1024*1024){Error=TEXT("Gear baseline exceeds 8 MiB");return false;}
    Files.MakeDirectory(*Dir,true);const FString Tmp=Path+TEXT(".tmp");
    if(!FFileHelper::SaveStringToFile(JSON,*Tmp,FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM) ||
        (NativeSaved && Files.Copy(*(Path+TEXT(".bak")),*Path,true,true)!=COPY_OK) || !Files.Move(*Path,*Tmp,true,true))
    {Error=TEXT("Could not save gear baseline");return false;}
    Result=Summary(Next);Preview.Reset();return true;
}
}





