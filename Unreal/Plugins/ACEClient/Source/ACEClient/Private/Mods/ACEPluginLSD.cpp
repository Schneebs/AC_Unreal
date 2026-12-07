#include "ACEPluginLSD.h"
#include "HttpModule.h"
#include "Interfaces/IHttpRequest.h"
#include "Interfaces/IHttpResponse.h"
#include "Serialization/JsonSerializer.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "HAL/FileManager.h"
namespace ACEPluginLSD
{
#if WITH_DEV_AUTOMATION_TESTS
FTransport TestTransport;
#endif
namespace
{
using Obj=TSharedPtr<FJsonObject>;
using Arr=TArray<TSharedPtr<FJsonValue>>;
struct FEntry { Obj Data; FDateTime Stamp; FString Source,Status; double RetryAt=0; bool Busy=false; };
TMap<FString,FEntry> Entries;
TMap<FString,uint64> Generations;
FString Folder(const FString& Dir){return Dir/TEXT("lsd");}
FString Path(const FString& Dir,uint32 Block){return Folder(Dir)/FString::Printf(TEXT("%08X.json"),Block&0xffff0000);}
double Num(const Obj& O,const TCHAR* Key,double Default=-1){double Out;return O&&O->TryGetNumberField(Key,Out)?Out:Default;}
FString Str(const Obj& O,const TCHAR* Key){FString Out;if(O)O->TryGetStringField(Key,Out);return Out;}
Obj Child(const Obj& O,const TCHAR* Key){const Obj* P=nullptr;return O&&O->TryGetObjectField(Key,P)?*P:nullptr;}
bool Whole(double V,double Max=MAX_uint32){return FMath::IsFinite(V)&&V>=0&&V<=Max&&FMath::FloorToDouble(V)==V;}
bool Shape(const Obj& O,uint32 Block)
{
    const Arr *Spawns=nullptr,*Links=nullptr;const auto V=Child(O,TEXT("value"));
    if(!V||!V->TryGetArrayField(TEXT("weenies"),Spawns)||!V->TryGetArrayField(TEXT("links"),Links)||Spawns->Num()>16384||Links->Num()>32768)return false;
    TSet<uint32> Seen;
    for(const auto& S:*Spawns)
    {
        const auto Row=S->Type==EJson::Object?S->AsObject():nullptr;
        const auto Pos=Child(Row,TEXT("pos")),Frame=Child(Pos,TEXT("frame")),Origin=Child(Frame,TEXT("origin")),Angles=Child(Frame,TEXT("angles"));
        const double Id=Num(Row,TEXT("id")),Wcid=Num(Row,TEXT("wcid")),Cell=Num(Pos,TEXT("objcell_id"));
        if(!Whole(Id)||!Whole(Wcid)||Wcid<1||!Whole(Cell)||(uint32(Cell)&0xffff0000)!=Block||Seen.Contains(uint32(Id))||!Origin||!Angles)return false;
        Seen.Add(uint32(Id));
        for(const auto* Key:{TEXT("x"),TEXT("y"),TEXT("z"),TEXT("w")})
        {
            double N;
            if(!Angles->TryGetNumberField(Key,N)||!FMath::IsFinite(N))return false;
            if(*Key!='w'&&(!Origin->TryGetNumberField(Key,N)||!FMath::IsFinite(N)))return false;
        }
    }
    for(const auto& L:*Links)
    {
        const auto Row=L->Type==EJson::Object?L->AsObject():nullptr;
        if(!Whole(Num(Row,TEXT("source")))||!Whole(Num(Row,TEXT("target"))))return false;
    }
    return true;
}
Obj Load(const FString& File)
{
    FString Text;Obj O;
    if(IFileManager::Get().FileSize(*File)>8*1024*1024||!FFileHelper::LoadFileToString(Text,*File))return nullptr;
    return FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text),O)?O:nullptr;
}
bool Save(const FString& File,const Obj& O)
{
    FString Body;auto Writer=TJsonWriterFactory<>::Create(&Body);
    if(!FJsonSerializer::Serialize(O.ToSharedRef(),Writer))return false;
    IFileManager::Get().MakeDirectory(*FPaths::GetPath(File),true);
    const FString Tmp=File+TEXT(".")+FGuid::NewGuid().ToString()+TEXT(".tmp");
    if(FFileHelper::SaveStringToFile(Body,*Tmp,FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM)&&IFileManager::Get().Move(*File,*Tmp,true))return true;
    IFileManager::Get().Delete(*Tmp);return false;
}
void Fetch(const FString& Url,const FString& Form,FComplete Done)
{
#if WITH_DEV_AUTOMATION_TESTS
    if(TestTransport){TestTransport(Url,Form,MoveTemp(Done));return;}
#endif
    auto R=FHttpModule::Get().CreateRequest();R->SetVerb(Form.IsEmpty()?TEXT("GET"):TEXT("POST"));R->SetURL(Url);R->SetTimeout(15);
    if(!Form.IsEmpty()){R->SetHeader(TEXT("Content-Type"),TEXT("application/x-www-form-urlencoded"));R->SetContentAsString(Form);}
    R->OnProcessRequestComplete().BindLambda([Done](FHttpRequestPtr,FHttpResponsePtr Resp,bool Ok)
    {
        const bool Good=Ok&&Resp&&EHttpResponseCodes::IsOk(Resp->GetResponseCode())&&Resp->GetContent().Num()<=8*1024*1024;
        Done(Good,Good?Resp->GetContentAsString():FString());
    });
    if(!R->ProcessRequest())Done(false,FString());
}
}
TSharedPtr<FJsonObject> Read(const FString& Dir,uint32 Block)
{
    Block&=0xffff0000;
    const FString File=Path(Dir,Block);auto& Entry=Entries.FindOrAdd(File);
    const FDateTime Stamp=IFileManager::Get().GetTimeStamp(*File);
    if(Stamp!=Entry.Stamp)
    {
        auto Saved=Load(File);Entry.Data=Shape(Saved,Block)?Saved:nullptr;Entry.Stamp=Stamp;
    }
    return Entry.Data;
}
FString Ensure(const FString& Dir,uint32 Block,const FString& InRoot,int64 TTL)
{
    Block&=0xffff0000;FString Root=InRoot.TrimStartAndEnd();
    if(!Root.StartsWith(TEXT("https://"),ESearchCase::IgnoreCase)||Root.Len()>2048||Root.Contains(TEXT("?"))||Root.Contains(TEXT("#"))||Root.Contains(TEXT("@")))return TEXT("Invalid HTTPS Lifestoned root");
    if(!Root.EndsWith(TEXT("/")))Root+=TEXT("/");
    const FString File=Path(Dir,Block);
    auto Previous=Read(Dir,Block);auto& E=Entries.FindChecked(File);
    if(E.Busy)return TEXT("Loading");
    const double Now=FDateTime::UtcNow().ToUnixTimestamp();
    if(E.Source==Root&&E.RetryAt>Now)return E.Status;
    const bool SameSource=Previous&&(Str(Previous,TEXT("source")).IsEmpty()||Str(Previous,TEXT("source"))==Root);
    const bool Fresh=SameSource&&Now-Num(Previous,TEXT("checked_at"))<=TTL;
    if(Fresh&&Previous->HasField(TEXT("templates_complete"))&&Previous->GetBoolField(TEXT("templates_complete")))return TEXT("Ready");
    E.Source=Root;E.Busy=true;E.Status=TEXT("Loading");const uint64 Epoch=Generations.FindOrAdd(Dir);
    auto Finish=[=](const FString& Status,const Obj& Data)
    {
        if(Generations.FindRef(Dir)!=Epoch)return;
        auto& Entry=Entries.FindChecked(File);Entry.Busy=false;Entry.Status=Status;
        Entry.RetryAt=FDateTime::UtcNow().ToUnixTimestamp()+(Status==TEXT("Ready")?0:30);
        if(Data)
        {
            if(Save(File,Data)){Entry.Data=Data;Entry.Stamp=IFileManager::Get().GetTimeStamp(*File);}
            else {Entry.Status=TEXT("Unable to save spawn cache");Entry.RetryAt=FDateTime::UtcNow().ToUnixTimestamp()+30;}
        }
    };
    auto Resolve=[=](const Obj& Data)
    {
        if(Generations.FindRef(Dir)!=Epoch)return;
        auto Templates=MakeShared<FJsonObject>();TSet<uint32> Missing;
        const auto Old=SameSource?Child(Previous,TEXT("templates")):nullptr;
        for(const auto& Spawn:Child(Data,TEXT("value"))->GetArrayField(TEXT("weenies")))
        {
            const uint32 Id=uint32(Num(Spawn->AsObject(),TEXT("wcid")));const FString Key=LexToString(Id);
            auto Prior=Old?Child(Old,*Key):nullptr;
            if(Prior)Templates->SetObjectField(Key,Prior);
            if(!Prior||Now-Num(Prior,TEXT("checked_at"))>TTL)Missing.Add(Id);
        }
        Data->SetObjectField(TEXT("templates"),Templates);Data->SetBoolField(TEXT("templates_complete"),Missing.IsEmpty());
        if(Missing.IsEmpty()){Finish(TEXT("Ready"),Data);return;}
        FString Form=TEXT("props=wcid&props=weenieType&props=intStats&props=stringStats&props=didStats&props=floatStats&props=boolStats");
        for(uint32 Id:Missing)Form+=TEXT("&ids=")+LexToString(Id);
        Fetch(Root+TEXT("Weenie/DownloadCustom/"),Form,[=](bool Ok,const FString& Body) mutable
        {
            Arr Rows;
            if(Ok&&FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Body),Rows))
            {
                for(const auto& V:Rows)
                {
                    const auto Row=V->Type==EJson::Object?V->AsObject():nullptr;
                    const double Id=Num(Row,TEXT("wcid"));
                    if(!Whole(Id)||!Missing.Contains(uint32(Id))||!Whole(Num(Row,TEXT("weenieType"))))continue;
                    Row->SetNumberField(TEXT("checked_at"),Now);Templates->SetObjectField(LexToString(uint32(Id)),Row);Missing.Remove(uint32(Id));
                }
            }
            Data->SetBoolField(TEXT("templates_complete"),Missing.IsEmpty());Finish(Missing.IsEmpty()?TEXT("Ready"):TEXT("Spawn data ready; templates incomplete"),Data);
        });
    };
    if(Fresh)Resolve(MakeShared<FJsonObject>(*Previous));
    else Fetch(Root+TEXT("Spawn/Download/")+LexToString(Block),FString(),[=](bool Ok,const FString& Body)
    {
        Obj O;
        if(!Ok||!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Body),O)||!Shape(O,Block))
        {Finish(TEXT("Spawn refresh failed"),nullptr);return;}
        O->SetNumberField(TEXT("checked_at"),Now);O->SetStringField(TEXT("source"),Root);Resolve(O);
    });
    return Entries.FindChecked(File).Status;
}
bool Request(const FString& Dir,const Obj& R,const Obj& Reply,FString& Error)
{
    const FString Op=Str(R,TEXT("operation"));
    if(Op==TEXT("clear"))
    {
        ++Generations.FindOrAdd(Dir);int32 Count=0;TArray<FString> Files;
        IFileManager::Get().FindFiles(Files,*(Folder(Dir)/TEXT("*.json")),true,false);
        for(const FString& File:Files)
            if(File.Len()==13&&File.Left(8).GetCharArray().FindByPredicate([](TCHAR C){return C!=0&&!FChar::IsHexDigit(C);})==nullptr)
            {if(IFileManager::Get().Delete(*(Folder(Dir)/File)))++Count;else Error=TEXT("Some spawn cache files could not be cleared");}
        for(auto It=Entries.CreateIterator();It;++It)if(FPaths::GetPath(It.Key())==Folder(Dir))It.RemoveCurrent();
        Reply->SetStringField(TEXT("message"),FString::Printf(TEXT("Cleared %d cached landblocks and their templates"),Count));return Error.IsEmpty();
    }
    double Block=Num(R,TEXT("landblock")),TTL=Num(R,TEXT("ttl"),15552000);
    if(Op!=TEXT("ensure")||!Whole(Block)||!Whole(TTL)){Error=TEXT("Invalid landblock cache request");return false;}
    FString Status=Ensure(Dir,uint32(Block),Str(R,TEXT("root")),int64(TTL));
    Reply->SetStringField(TEXT("message"),FString::Printf(TEXT("%08X: %s"),uint32(Block)&0xffff0000,*Status));return true;
}
}
