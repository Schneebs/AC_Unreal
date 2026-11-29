#include "Mods/ACEPluginGlobals.h"
#include "HAL/CriticalSection.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/SecureHash.h"
#include "Serialization/JsonSerializer.h"

namespace ACEPluginGlobals
{
namespace
{
    constexpr int32 StoreBytes=192*1024;
    FString Digest(const FString& Value)
    {
        FTCHARToUTF8 Bytes(*Value);
        return FMD5::HashBytes(reinterpret_cast<const uint8*>(Bytes.Get()),Bytes.Length());
    }
    bool ReadObject(const FString& Path,TSharedPtr<FJsonObject>& Out,int64 Limit)
    {
        const int64 Size=IFileManager::Get().FileSize(*Path);
        FString Text;
        return Size>=0 && Size<=Limit && FFileHelper::LoadFileToString(Text,*Path)
            && FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text),Out) && Out.IsValid();
    }
    bool ImportRetail(const FString& Library,const FString& Server,TSharedPtr<FJsonObject>& Retail)
    {
        const FString IndexPath=Library/TEXT("r_index/index.json");
        if(!IFileManager::Get().FileExists(*IndexPath))return true;
        TSharedPtr<FJsonObject> Index;
        const TSharedPtr<FJsonObject>* Meta=nullptr;
        const TArray<TSharedPtr<FJsonValue>>* Worlds=nullptr;
        if(!ReadObject(IndexPath,Index,8*1024*1024) || !Index->TryGetObjectField(TEXT("ub_index"),Meta)
            || !(*Meta)->TryGetArrayField(TEXT("worlds"),Worlds))return false;
        for(const auto& World:*Worlds)
        {
            const TSharedPtr<FJsonObject>* Row=nullptr;
            FString Name,Group;
            if(!World->TryGetObject(Row) || !(*Row)->TryGetStringField(TEXT("name"),Name)
                || !Name.Equals(Server,ESearchCase::IgnoreCase))continue;
            if(!(*Row)->TryGetStringField(TEXT("group"),Group) || Group.IsEmpty() || Group.Len()>64)return false;
            for(TCHAR C:Group)if(!FChar::IsAlnum(C) && C!='_' && C!='-')return false;
            const FString Path=Library/Group/TEXT("_globals.json");
            if(!IFileManager::Get().FileExists(*Path))return true;
            TSharedPtr<FJsonObject> Doc;
            const TSharedPtr<FJsonObject>* Vars=nullptr;
            if(!ReadObject(Path,Doc,StoreBytes) || !Doc->TryGetObjectField(TEXT("ub_gvars"),Vars)
                || !Doc->TryGetStringField(TEXT("ub_world"),Name) || !Name.Equals(Server,ESearchCase::IgnoreCase))return false;
            Retail=*Vars;
            break;
        }
        return true;
    }
}

thread_local FPolicyContext* PolicyContext=nullptr;
bool Request(const FString& UserDir,const FString& PluginId,const FString& Server,
    const TSharedPtr<FJsonObject>& Input,const TSharedPtr<FJsonObject>& Reply,FString& Error,const FString* ReturnKey)
{
    FString Op,Key;
    Input->TryGetStringField(TEXT("operation"),Op);
    if(Server.IsEmpty()){Error=TEXT("Current server unavailable");return false;}
    if(Op!=TEXT("read") && Op!=TEXT("set") && Op!=TEXT("remove") && Op!=TEXT("touch") && Op!=TEXT("clear"))
    {Error=TEXT("Unknown global variable operation");return false;}
    if(Op!=TEXT("read") && Op!=TEXT("clear") && (!Input->TryGetStringField(TEXT("name"),Key) || Key.IsEmpty() || Key.Len()>128))
    {Error=TEXT("Invalid global variable name");return false;}
    const FString Directory=UserDir/TEXT("GlobalVariables")/PluginId/Digest(Server.ToLower());
    const FString MutexName=TEXT("ACEGlobalVars_")+Digest(FPaths::ConvertRelativePathToFull(Directory).ToLower());
    FSystemWideCriticalSection Lock(MutexName,ReturnKey?FTimespan::FromMilliseconds(15):FTimespan::Zero());
    if(!Lock.IsValid()){Error=TEXT("Global variables busy");return false;}
    auto& Files=IFileManager::Get();
    TArray<FString> Versions;
    Files.FindFiles(Versions,*(Directory/TEXT("generation-*.json")),true,false);
    Versions.Sort();
    TSharedPtr<FJsonObject> Data=MakeShared<FJsonObject>(),Retail=MakeShared<FJsonObject>();
    int64 Generation=0;
    if(Versions.Num())
    {
        TSharedPtr<FJsonObject> Doc;
        const TSharedPtr<FJsonObject> *Values=nullptr,*Originals=nullptr;
        if(!ReadObject(Directory/Versions.Last(),Doc,StoreBytes) || !Doc->TryGetObjectField(TEXT("data"),Values)
            || !Doc->TryGetObjectField(TEXT("retail"),Originals))
        {Error=TEXT("Could not read saved global variables");return false;}
        Data=*Values;Retail=*Originals;
        Generation=FCString::Atoi64(*Versions.Last().Mid(11));
    }
    else if(!ImportRetail(UserDir/TEXT("Profiles")/PluginId/TEXT("Library"),Server,Retail))
    {Error=TEXT("Could not read imported global variables");return false;}

    if(ReturnKey)
    {
        auto Current=MakeShared<FJsonObject>();
        if(auto Stored=Data->TryGetField(*ReturnKey))Current->SetField(TEXT("value"),Stored);
        else if(auto Imported=Retail->TryGetField(*ReturnKey))Current->SetField(TEXT("retail"),Imported);
        FString Contents;FJsonSerializer::Serialize(Current,TJsonWriterFactory<TCHAR,TCondensedJsonPrintPolicy<TCHAR>>::Create(&Contents));
        const FString Token=Digest(Contents);
        FString Expected;
        if(Input->TryGetStringField(TEXT("expected_token"),Expected) && Expected!=Token)
        {Error=TEXT("Global collection was changed by another client");return false;}
        Reply->SetStringField(TEXT("token"),Token);
        Reply->SetBoolField(TEXT("existed"),Data->HasField(*ReturnKey)||Retail->HasField(*ReturnKey));
    }
    bool Changed=Versions.IsEmpty() && !Retail->Values.IsEmpty();
    if(Op==TEXT("set"))
    {
        const auto Value=Input->TryGetField(TEXT("value"));
        if(!Value || Value->IsNull()){Error=TEXT("Global variable value required");return false;}
        Data->SetField(Key,Value);Retail->RemoveField(Key);Changed=true;
    }
    else if(Op==TEXT("touch") && !Data->HasField(Key) && !Retail->HasField(Key))
    {Data->SetNumberField(Key,0);Changed=true;}
    else if(Op==TEXT("remove") && (Data->HasField(Key)||Retail->HasField(Key)))
    {Data->RemoveField(Key);Retail->RemoveField(Key);Changed=true;}
    else if(Op==TEXT("clear"))
    {Data=MakeShared<FJsonObject>();Retail=MakeShared<FJsonObject>();Changed=true;}

    if(Changed)
    {
        auto Doc=MakeShared<FJsonObject>();Doc->SetObjectField(TEXT("data"),Data);Doc->SetObjectField(TEXT("retail"),Retail);
        FString Text;
        if(!FJsonSerializer::Serialize(Doc,TJsonWriterFactory<TCHAR,TCondensedJsonPrintPolicy<TCHAR>>::Create(&Text))
            || FTCHARToUTF8(*Text).Length()>StoreBytes){Error=TEXT("Global variable storage limit exceeded");return false;}
        const FString Next=Directory/FString::Printf(TEXT("generation-%020lld.json"),Generation+1);
        const FString Temp=Directory/TEXT("pending.tmp");
        // Rename to a new filename. A crash always leaves the old or the new generation readable.
        if(!Files.MakeDirectory(*Directory,true) || !FFileHelper::SaveStringToFile(Text,*Temp,FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM)
            || !Files.Move(*Next,*Temp,false,false,false,true))
        {Error=TEXT("Could not save global variables");return false;}
        for(const auto& Old:Versions)Files.Delete(*(Directory/Old));
    }
    for(const auto& Pair:Retail->Values)
    {
        if(ReturnKey && !FStringView(Pair.Key).Equals(FStringView(*ReturnKey),ESearchCase::CaseSensitive))continue;
        const TSharedPtr<FJsonObject>* Record=nullptr;FString Raw;
        if(Pair.Value->TryGetObject(Record) && (*Record)->TryGetStringField(TEXT("value"),Raw))
        {
            // The UE JSON reader expects a container at the root, including for scalar retail values.
            TArray<TSharedPtr<FJsonValue>> Values;
            const FString Wrapped=TEXT("[")+Raw+TEXT("]");
            if(FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Wrapped),Values) && Values.Num()==1)
                (*Record)->SetField(TEXT("decoded"),Values[0]);
        }
    }
    if(ReturnKey)
    {
        Reply->SetBoolField(TEXT("exists"),Data->HasField(*ReturnKey)||Retail->HasField(*ReturnKey));
        if(auto Value=Data->TryGetField(*ReturnKey))Reply->SetField(TEXT("value"),Value);
        else if(auto Record=Retail->TryGetField(*ReturnKey))Reply->SetField(TEXT("retail_record"),Record);
    }
    else {Reply->SetObjectField(TEXT("data"),Data);Reply->SetObjectField(TEXT("retail"),Retail);}
    return true;
}
}
