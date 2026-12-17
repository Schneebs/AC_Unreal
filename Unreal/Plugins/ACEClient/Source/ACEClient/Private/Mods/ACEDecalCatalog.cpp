#include "Mods/ACEDecalInstallation.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Serialization/JsonSerializer.h"
#if PLATFORM_WINDOWS
#include "Windows/WindowsHWrapper.h"
#endif

namespace ACEDecalInstallation
{
namespace
{
using FRegistry = TMap<FString,FRegistration>;

FString CanonicalId(const FString& Text)
{
    FGuid Guid;
    return FGuid::Parse(Text,Guid) ? Guid.ToString(EGuidFormats::DigitsWithHyphensInBraces) : FString();
}

bool IsAssemblyFile(const FString& Name)
{
    return Name.Len() <= 255 && Name.EndsWith(TEXT(".dll")) && !Name.Contains(TEXT("/")) &&
        !Name.Contains(TEXT("\\")) && FPaths::ValidatePath(Name) && !Name.Contains(TEXT(":"));
}

#if PLATFORM_WINDOWS
FString ReadString(HKEY Key,const TCHAR* Field)
{
    TCHAR Buffer[4096];
    DWORD Bytes=sizeof(Buffer);
    if(RegGetValueW(Key,nullptr,Field,RRF_RT_REG_SZ|RRF_RT_REG_EXPAND_SZ,nullptr,Buffer,&Bytes)!=ERROR_SUCCESS)return {};
    return FString(Buffer).TrimStartAndEnd().TrimQuotes();
}

void ReadHive(FRegistry& Out,HKEY Hive,REGSAM View,const TCHAR* PathName)
{
    HKEY Root;
    if(RegOpenKeyExW(Hive,PathName,0,KEY_READ|View,&Root)!=ERROR_SUCCESS)return;
    for(DWORD Index=0;;++Index)
    {
        TCHAR KeyName[256];
        DWORD Length=UE_ARRAY_COUNT(KeyName);
        if(RegEnumKeyExW(Root,Index,KeyName,&Length,nullptr,nullptr,nullptr,nullptr)!=ERROR_SUCCESS)break;
        const FString Id=CanonicalId(KeyName);
        HKEY Key;
        if(Id.IsEmpty()||RegOpenKeyExW(Root,KeyName,0,KEY_READ|View,&Key)!=ERROR_SUCCESS)continue;
        FRegistration P;
        P.Id=Id;
        P.Name=ReadString(Key,nullptr);
        if(P.Name.IsEmpty())P.Name=Id;
        P.Object=ReadString(Key,TEXT("Object"));
        FString Path=ReadString(Key,TEXT("Path")),Assembly=ReadString(Key,TEXT("Assembly"));
        FPaths::NormalizeFilename(Path);
        FPaths::NormalizeFilename(Assembly);
        P.Assembly=FPaths::GetCleanFilename(Assembly);
        if(IsAssemblyFile(P.Assembly))
        {
            FString File=Assembly;
            if(IsAssemblyFile(Assembly))File=Path.EndsWith(TEXT(".dll"))?Path:Path/Assembly;
            if(File.Len()>3 && FChar::IsAlpha(File[0]) && File.Mid(1,2)==TEXT(":/") && FPaths::FileExists(File))P.DllPath=File;
        }
        DWORD Enabled=1,Size=sizeof(Enabled);
        if(RegGetValueW(Key,nullptr,TEXT("Enabled"),RRF_RT_REG_DWORD,nullptr,&Enabled,&Size)==ERROR_SUCCESS)
            P.Enabled=Enabled!=0;
        RegCloseKey(Key);
        // A per-user key can carry just Enabled while the installer owns the
        // class and DLL path in HKLM. Preserve the higher-priority settings.
        if(auto* Preferred=Out.Find(Id))
        {
            if(Preferred->Name==Id)Preferred->Name=P.Name;
            const bool SameClass=Preferred->Object.IsEmpty()||P.Object.IsEmpty()||Preferred->Object.Equals(P.Object,ESearchCase::IgnoreCase);
            const bool SameDll=Preferred->Assembly.IsEmpty()||Preferred->Assembly.Equals(P.Assembly,ESearchCase::IgnoreCase);
            if(SameClass&&SameDll)
            {
                if(Preferred->Object.IsEmpty())Preferred->Object=P.Object;
                if(Preferred->Assembly.IsEmpty())Preferred->Assembly=P.Assembly;
                if(Preferred->DllPath.IsEmpty())Preferred->DllPath=P.DllPath;
            }
        }
        else Out.Add(Id,MoveTemp(P));
    }
    RegCloseKey(Root);
}
#endif

bool ParsePortable(const FString& Text,const FString& Directory,FRegistry& Out)
{
    TSharedPtr<FJsonObject> Document;
    const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
    int32 Version=0;
    if(Text.Len()>1024*1024 ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text),Document) || !Document ||
        !Document->TryGetNumberField(TEXT("version"),Version) || Version!=1 ||
        !Document->TryGetArrayField(TEXT("plugins"),Rows) || Rows->Num()>4096)return false;
    FRegistry Imported;
    for(const auto& Row:*Rows)
    {
        const TSharedPtr<FJsonObject>* O=nullptr;
        FRegistration P;
        if(!Row || !Row->TryGetObject(O) || !(*O)->TryGetStringField(TEXT("id"),P.Id) ||
            !(*O)->TryGetStringField(TEXT("name"),P.Name) || P.Name.IsEmpty() || P.Name.Len()>256)return false;
        P.Id=CanonicalId(P.Id);
        (*O)->TryGetStringField(TEXT("object"),P.Object);
        (*O)->TryGetStringField(TEXT("assembly"),P.Assembly);
        (*O)->TryGetBoolField(TEXT("enabled"),P.Enabled);
        if(P.Id.IsEmpty() || Imported.Contains(P.Id) || P.Object.Len()>512 ||
            (!P.Assembly.IsEmpty() && !IsAssemblyFile(P.Assembly)))return false;
        if(!P.Assembly.IsEmpty())
        {
            const FString File=Directory/TEXT("Decal")/P.Id/P.Assembly;
            if(FPaths::FileExists(File))P.DllPath=FPaths::ConvertRelativePathToFull(File);
        }
        const FString Key=P.Id;
        Imported.Add(Key,MoveTemp(P));
    }
    for(auto& Pair:Imported)if(!Out.Contains(Pair.Key))Out.Add(Pair.Key,MoveTemp(Pair.Value));
    return true;
}

bool ReadPortable(const FString& Directory,FRegistry& Out)
{
    const FString Path=Directory/TEXT("decal-plugins.json");
    const int64 Size=IFileManager::Get().FileSize(*Path);
    FString Text;
    return Size<0 || (Size<=1024*1024 && FFileHelper::LoadFileToString(Text,*Path) && ParsePortable(Text,Directory,Out));
}
}

TArray<FRegistration> Catalog(const FString& Directory,FString& Error)
{
    FRegistry Plugins;
#if PLATFORM_WINDOWS
    FRegistry Filters;
    // An explicit per-user registration overrides a machine-wide one.
    for(HKEY Hive:{HKEY_CURRENT_USER,HKEY_LOCAL_MACHINE})
        for(REGSAM View:{KEY_WOW64_32KEY,KEY_WOW64_64KEY})
        {
            ReadHive(Plugins,Hive,View,TEXT("SOFTWARE\\Decal\\Plugins"));
            ReadHive(Filters,Hive,View,TEXT("SOFTWARE\\Decal\\NetworkFilters"));
            ReadHive(Filters,Hive,View,TEXT("SOFTWARE\\Decal\\Services"));
        }
    // Decal supplies FileService internally. The Virindi updater entry launches the
    // retail installer. Neither is a user-selectable gameplay filter.
    for(auto& Pair:Filters)
        if(IsAssemblyFile(Pair.Value.Assembly) && !Pair.Value.Object.IsEmpty() &&
            Pair.Key!=TEXT("{5E9B2FC3-C251-4589-8CE3-2BCA542B98B6}") &&
            Pair.Key!=TEXT("{108ED493-48AD-42A6-AADC-EF773E4F185A}") && !Plugins.Contains(Pair.Key))
            Plugins.Add(Pair.Key,MoveTemp(Pair.Value));
#endif
    Error.Reset();
    if(!ReadPortable(Directory,Plugins))Error=TEXT("Unable to read decal-plugins.json. Check the catalog version and plugin entries.");
    TArray<FRegistration> Result;
    Plugins.GenerateValueArray(Result);
    Result.Sort([](const FRegistration& A,const FRegistration& B)
    {
        const int32 Order=A.Name.Compare(B.Name,ESearchCase::IgnoreCase);
        return Order==0?A.Id<B.Id:Order<0;
    });
    return Result;
}

bool ExportCatalog(const TArray<FRegistration>& Plugins,const FString& Destination)
{
    TArray<TSharedPtr<FJsonValue>> Rows;
    for(const auto& P:Plugins)
    {
        auto O=MakeShared<FJsonObject>();
        O->SetStringField(TEXT("id"),P.Id);
        O->SetStringField(TEXT("name"),P.Name);
        O->SetStringField(TEXT("object"),P.Object);
        O->SetStringField(TEXT("assembly"),IsAssemblyFile(P.Assembly)?P.Assembly:FString());
        O->SetBoolField(TEXT("enabled"),P.Enabled);
        Rows.Add(MakeShared<FJsonValueObject>(O));
    }
    auto Document=MakeShared<FJsonObject>();
    Document->SetNumberField(TEXT("version"),1);
    Document->SetArrayField(TEXT("plugins"),Rows);
    FString Json;
    if(!FJsonSerializer::Serialize(Document,TJsonWriterFactory<>::Create(&Json)))return false;
    IFileManager::Get().MakeDirectory(*FPaths::GetPath(Destination),true);
    const FString Temp=Destination+TEXT(".")+FGuid::NewGuid().ToString()+TEXT(".tmp");
    const bool Saved=FTCHARToUTF8(*Json).Length()<=1024*1024 && FFileHelper::SaveStringToFile(Json,*Temp,FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM)
        && IFileManager::Get().Move(*Destination,*Temp,true);
    if(!Saved)IFileManager::Get().Delete(*Temp);
    return Saved;
}

bool ImportCatalog(const FString& Text,const FString& Directory)
{
    FRegistry Imported;
    if(!ParsePortable(Text,Directory,Imported))return false;
    TArray<FRegistration> Rows;
    Imported.GenerateValueArray(Rows);
    return ExportCatalog(Rows,Directory/TEXT("decal-plugins.json"));
}
}
