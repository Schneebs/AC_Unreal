#include "ACEPluginLandscape.h"
#include "ACEVTObjectClass.h"
#include "ACEVTRegex.h"
#include "UI/ACERetailObjectNames.h"
#include "Mods/ACEPluginSubsystem.h"

namespace ACEPluginLandscape
{
thread_local const FWorld* Reader=nullptr;

static bool FindInWorld(const FWorld& World,const FString& Operation,uint32 Key,TSharedPtr<FJsonObject>& Result,FString& Error,const FString* NamePattern=nullptr,double Deadline=0.)
{
    if(Operation==TEXT("heading")||Operation==TEXT("heading_to"))
    {
        Result=MakeShared<FJsonObject>();Result->SetNumberField(TEXT("value"),0);
        const auto* O=World.Objects->Find(int32(Key));
        if(!O||!O->bHasServerPhysicsDescription||O->bPhysicsDescriptionPending)return true;
        const auto& Origin=World.Position;
        const bool Self=O->Guid==World.Player;
        if(!Origin.IsValid()||(!Self&&(!O->bHasPosition||O->ContainerId||O->WielderId||O->ParentGuid)))return true;
        const auto& Target=Self?Origin:O->Position;
        if(!Target.IsValid())return true;
        const uint32 From=uint32(Origin.CellId),To=uint32(Target.CellId);
        // Outdoor blocks share the world grid. EnvCells are comparable within
        // their block, including a building and its outdoor portal landing.
        if((From>>16)!=(To>>16)&&((From&65535)>=256||(To&65535)>=256))return true;
        if(Operation==TEXT("heading"))
        {
            Result->SetNumberField(TEXT("value"),Target.GetAceHeadingDegrees());
            return true;
        }
        const double East=(int32(To>>24)-int32(From>>24))*192.+Target.Location.X-Origin.Location.X;
        const double North=(int32((To>>16)&255)-int32((From>>16)&255))*192.+Target.Location.Y-Origin.Location.Y;
        // The retail Geometry.CalculateHeading convention also gives 90 for
        // coincident horizontal points, independently of their elevation.
        const double Angle=FMath::Fmod(450.-FMath::RadiansToDegrees(FMath::Atan2(North,East)),360.);
        Result->SetNumberField(TEXT("value"),Angle);return true;
    }
    if(Operation==TEXT("vitals"))
    {
        Result=MakeShared<FJsonObject>();
        if(!World.Objects->Contains(int32(Key)))return true;
        const auto* A=World.Appraisals?World.Appraisals->Find(int32(Key)):nullptr;
        if(A && A->bSuccess && A->bHasCreatureHealth)
        {
            Result->SetNumberField(TEXT("health"),A->Health);
            Result->SetNumberField(TEXT("fraction"),double(A->Health)/FMath::Max(1,A->MaxHealth));
        }
        if(A && A->bSuccess && A->bHasCreatureAttributes)
        {
            Result->SetNumberField(TEXT("stamina"),A->Stamina);
            Result->SetNumberField(TEXT("mana"),A->Mana);
        }
        if(World.LatestHealthFraction)
        {
            const auto Fraction=World.LatestHealthFraction(int32(Key));
            if(Fraction.IsSet())Result->SetNumberField(TEXT("fraction"),Fraction.GetValue());
        }
        return true;
    }
    if(Operation==TEXT("properties"))
    {
        Result=MakeShared<FJsonObject>();
        if(const auto* Item=World.Objects->Find(int32(Key)))
        {
            const auto* Appraisal=World.Appraisals?World.Appraisals->Find(Item->Guid):nullptr;
            UACEPluginSubsystem::AddObjectProperties(*Result,*Item,Appraisal);
        }
        return true;
    }
    if(Operation==TEXT("object_id"))
    {
        Result=MakeShared<FJsonObject>();
        const auto* Item=World.Objects->Find(int32(Key));
        if(!Item || !Item->bHasServerPhysicsDescription || Item->bPhysicsDescriptionPending)return true;
        Result->SetNumberField(TEXT("id"),Key);
        Result->SetStringField(TEXT("name"),Item->Name);
        Result->SetNumberField(TEXT("wcid"),Item->WeenieClassId);
        Result->SetNumberField(TEXT("object_class"),ACEVTObjectClass::Classify(*Item));
        if(Item->bHasPosition && Item->Position.IsValid())
        {
            Result->SetNumberField(TEXT("cell"),uint32(Item->Position.CellId));
            Result->SetNumberField(TEXT("x"),Item->Position.Location.X);
            Result->SetNumberField(TEXT("y"),Item->Position.Location.Y);
            Result->SetNumberField(TEXT("z"),Item->Position.Location.Z);
        }
        return true;
    }
    if(Operation==TEXT("container"))
    {
        TArray<uint32> Ids;
        for(const auto& Pair:*World.Objects)
        {
            const auto& Item=Pair.Value;
            if(uint32(Item.ContainerId)!=Key || !Item.Guid || !Item.bHasServerPhysicsDescription || Item.bPhysicsDescriptionPending)continue;
            if(Ids.Num()>=1024){Error=TEXT("Container query exceeds the 1024-item expression list limit");return false;}
            Ids.Add(uint32(Item.Guid));
        }
        Ids.Sort();
        TArray<TSharedPtr<FJsonValue>> Items;
        for(uint32 Id:Ids)Items.Add(MakeShared<FJsonValueNumber>(Id));
        Result=MakeShared<FJsonObject>();Result->SetArrayField(TEXT("ids"),Items);
        return true;
    }
    if(Operation==TEXT("enchantments"))
    {
        Result=MakeShared<FJsonObject>();
        if(World.Enchantments)Result->SetArrayField(TEXT("rows"),World.Enchantments());
        return true;
    }
    if(Operation==TEXT("appraisal"))
    {
        Result=MakeShared<FJsonObject>();
        const bool Exists=World.Objects->Contains(int32(Key));
        Result->SetBoolField(TEXT("exists"),Exists);
        const auto* A=Exists && World.Appraisals?World.Appraisals->Find(int32(Key)):nullptr;
        Result->SetBoolField(TEXT("identified"),A && A->bSuccess);
        if(A && A->bSuccess && World.AppraisalTimes)
            if(const double* Time=World.AppraisalTimes->Find(int32(Key)))Result->SetNumberField(TEXT("received"),*Time);
        return true;
    }
    if(Operation==TEXT("physics"))
    {
        const FACEWorldObject* Object=World.Objects->Find(int32(Key));
        Result=MakeShared<FJsonObject>();
        Result->SetBoolField(TEXT("valid"),Object&&Object->bHasServerPhysicsDescription&&!Object->bPhysicsDescriptionPending);
        return true;
    }
    const bool ByClass=Operation==TEXT("class"),Nearest=Operation==TEXT("nearest_wcid"),NearestClass=Operation==TEXT("nearest_class"),ById=Operation==TEXT("id"),ByWcid=Operation==TEXT("wcid");
    if(!NamePattern&&!ByClass&&!Nearest&&!NearestClass&&!ById&&!ByWcid){Error=TEXT("Unknown landscape query");return false;}
    const auto& Position=World.Position;
    const auto& Objects=*World.Objects;
    const auto Origin=Position.ToUnrealLocation();
    auto Present=[&](const FACEWorldObject& Item)
    {
        if(!Position.IsValid()||Item.Guid==World.Player||!Item.Guid||!Item.bHasPosition||!Item.Position.IsValid()
            ||Item.ContainerId||Item.WielderId||Item.ParentGuid)return false;
        const uint32 A=uint32(Position.CellId),B=uint32(Item.Position.CellId);
        return (A>>16)==(B>>16)||((A&65535)<256&&(B&65535)<256);
    };
    if(NamePattern)
    {
        if(!ACEVTRegex::Validate(*NamePattern,Error))return false;
        TArray<uint32> Ids;
        for(const auto& Pair:Objects)
        {
            if(FPlatformTime::Seconds()>Deadline){Error=TEXT("Landscape name query exceeded its work limit");return false;}
            const auto& Item=Pair.Value;
            if(!Present(Item)||!Item.bHasServerPhysicsDescription||Item.bPhysicsDescriptionPending)continue;
            FString Name=Item.Name.TrimStartAndEnd();
            if(Item.MaterialType>0&&Item.MaterialType<=77)
            {
                const FString Material=FString(ACERetailObjectNames::GetMaterialTypeName(Item.MaterialType)).TrimStartAndEnd();
                if(!Name.Contains(Material,ESearchCase::CaseSensitive))Name=Material+TEXT(" ")+Name;
            }
            const bool Matches=ACEVTRegex::Test(*NamePattern,Name,Error);
            if(!Error.IsEmpty())return false;
            if(Matches)
            {
                if(Ids.Num()>=1024){Error=TEXT("Landscape name query exceeds 1024 matches");return false;}
                Ids.Add(uint32(Item.Guid));
            }
        }
        Ids.Sort();
        TArray<TSharedPtr<FJsonValue>> Values;
        for(uint32 Id:Ids)Values.Add(MakeShared<FJsonValueNumber>(Id));
        Result=MakeShared<FJsonObject>();Result->SetArrayField(TEXT("ids"),Values);
        return true;
    }
    TArray<const FACEWorldObject*> Matched;
    if(ById)
    {
        const auto* Item=Objects.Find(int32(Key));
        if(Item&&Present(*Item))Matched.Add(Item);
    }
    else
    {
        if(!World.Indexed)
        {
            for(const auto& Pair:Objects)
            {
                const auto& Item=Pair.Value;
                if(!Present(Item))continue;
                World.Classes.FindOrAdd(uint32(ACEVTObjectClass::Classify(Item))).Add(&Item);
                auto& Best=World.Nearest.FindOrAdd(uint32(Item.WeenieClassId));
                if(!Best){Best=&Item;continue;}
                const double D=FVector::DistSquared(Origin,Item.Position.ToUnrealLocation());
                const double Old=FVector::DistSquared(Origin,Best->Position.ToUnrealLocation());
                if(D<Old||(D==Old&&uint32(Item.Guid)<uint32(Best->Guid)))Best=&Item;
            }
            World.Indexed=true;
        }
        if(Nearest){if(auto* Best=World.Nearest.FindRef(Key))Matched.Add(Best);}
        else if(NearestClass)
        {
            const FACEWorldObject* Best=nullptr;double Prev=0;
            if(const auto* Class=World.Classes.Find(Key))for(const auto* Item:*Class)
            {
                const double D=FVector::DistSquared(Origin,Item->Position.ToUnrealLocation());
                if(!Best||D<Prev||(D==Prev&&uint32(Item->Guid)<uint32(Best->Guid))){Best=Item;Prev=D;}
            }
            if(Best)Matched.Add(Best);
        }
        else if(ByWcid)
        {
            // UB wobjectfindallbytemplatetype: every present landscape object with this weenie class.
            for(const auto& Pair:Objects)
            {
                const auto& Item=Pair.Value;
                if(!Present(Item)||uint32(Item.WeenieClassId)!=Key)continue;
                if(Matched.Num()>=1024){Error=TEXT("Landscape query exceeds the 1024-item expression list limit");return false;}
                Matched.Add(&Item);
            }
        }
        else if(const auto* Class=World.Classes.Find(Key))
        {
            if(Class->Num()>1024){Error=TEXT("Landscape query exceeds the 1024-item expression list limit");return false;}
            Matched=*Class;
        }
    }
    Matched.Sort([](const FACEWorldObject& A,const FACEWorldObject& B){return uint32(A.Guid)<uint32(B.Guid);});
    TArray<TSharedPtr<FJsonValue>> Rows;
    for(const auto* Item:Matched)
    {
        auto J=MakeShared<FJsonObject>();
        J->SetNumberField(TEXT("id"),uint32(Item->Guid));J->SetStringField(TEXT("name"),Item->Name.Left(256));
        J->SetNumberField(TEXT("wcid"),Item->WeenieClassId);J->SetNumberField(TEXT("object_class"),ACEVTObjectClass::Classify(*Item));
        J->SetNumberField(TEXT("cell"),uint32(Item->Position.CellId));J->SetNumberField(TEXT("x"),Item->Position.Location.X);
        J->SetNumberField(TEXT("y"),Item->Position.Location.Y);J->SetNumberField(TEXT("z"),Item->Position.Location.Z);
        J->SetNumberField(TEXT("distance"),FVector::Distance(Origin,Item->Position.ToUnrealLocation())/100.);
        Rows.Add(MakeShared<FJsonValueObject>(J));
    }
    Result=MakeShared<FJsonObject>();Result->SetArrayField(TEXT("rows"),Rows);return true;
}
bool Find(const TMap<int32,FACEWorldObject>& Objects,int32 Player,const FACEPosition& Position,
    const FString& Operation,uint32 Key,TSharedPtr<FJsonObject>& Result,FString& Error)
{
    const FWorld World{&Objects,Player,Position};
    return FindInWorld(World,Operation,Key,Result,Error);
}
bool QueryCast(const FString& Operation,const FString& Name,bool Partial,TSharedPtr<FJsonObject>& Result,FString& Error)
{
    if(!Reader||!Reader->Objects||Name.IsEmpty()||Name.Len()>256){Error=TEXT("Invalid cast lookup");return false;}
    Result=MakeShared<FJsonObject>();
    if(Operation==TEXT("cast_spell"))
    {
        const uint32 Id=Reader->FindSpell?Reader->FindSpell(Name,Partial):0;
        if(Id)Result->SetNumberField(TEXT("id"),Id);
        return true;
    }
    const auto& Origin=Reader->Position;
    if(!Origin.IsValid())return true;
    const uint32 From=uint32(Origin.CellId);
    const auto Location=Origin.ToUnrealLocation();
    double Best=MAX_dbl;uint32 Id=0;bool Exact=false;
    for(const auto& Pair:*Reader->Objects)
    {
        const auto& Item=Pair.Value;
        if(Item.Guid==Reader->Player||!Item.bHasServerPhysicsDescription||Item.bPhysicsDescriptionPending)continue;
        if(!Item.Guid||!Item.bHasPosition||!Item.Position.IsValid()||Item.ContainerId||Item.WielderId||Item.ParentGuid)continue;
        const uint32 To=uint32(Item.Position.CellId);
        if((From>>16)!=(To>>16)&&((From&65535)>=256||(To&65535)>=256))continue;
        const bool Match=Item.Name.Equals(Name,ESearchCase::IgnoreCase);
        if(!Match&&(Exact||!Partial||!Item.Name.Contains(Name,ESearchCase::IgnoreCase)))continue;
        const double Distance=FVector::DistSquared(Location,Item.Position.ToUnrealLocation());
        if(!Id||(Match&&!Exact)||Distance<Best||(Distance==Best&&uint32(Item.Guid)<Id))
        {Id=uint32(Item.Guid);Best=Distance;Exact=Match;}
    }
    if(Id)Result->SetNumberField(TEXT("id"),Id);
    return true;
}
bool QueryNames(const FString& Pattern,double Deadline,TSharedPtr<FJsonObject>& Result,FString& Error)
{
    if(!Reader||!Reader->Objects){Error=TEXT("UCM landscape data unavailable");return false;}
    return FindInWorld(*Reader,TEXT("names"),0,Result,Error,&Pattern,Deadline);
}
bool Query(const FString& Operation,uint32 Key,TSharedPtr<FJsonObject>& Result,FString& Error)
{
    if(!Reader||!Reader->Objects){Error=TEXT("UCM landscape data unavailable");return false;}
    return FindInWorld(*Reader,Operation,Key,Result,Error);
}
}
