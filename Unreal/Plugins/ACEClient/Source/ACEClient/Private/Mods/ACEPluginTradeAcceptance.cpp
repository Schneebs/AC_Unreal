#include "ACEPluginTradeAcceptance.h"
#include "ACEClientSubsystem.h"
#include "ACESession.h"
#include "ACEVTRegex.h"
#include "Dom/JsonObject.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/SecureHash.h"
#include "HAL/FileManager.h"
#include "HAL/CriticalSection.h"
#include "Serialization/JsonSerializer.h"

namespace ACEPluginTradeAcceptance
{
FString OfferToken(UACEClientSubsystem& Client)
{
    if(!Client.GetTradePartnerGuid() || !Client.GetSession() || !Client.GetSession()->GetTradeStamp())return {};
    // Bind the token to the exact locally observed offer, including stack quantities.
    FString State=FString::Printf(TEXT("%u:%u:%d:%d"),uint32(Client.GetPlayerGuid()),uint32(Client.GetTradePartnerGuid()),
        Client.HasAcceptedTrade(),Client.HasPartnerAcceptedTrade());
    auto Append=[&](const TArray<int32>& Ids)
    {
        if(Ids.Num()>256)return false;
        State+=TEXT("|");
        for(int32 Id:Ids)
        {
            FACEWorldObject Item;
            if(!Client.GetWorldObject(Id,Item))return false;
            State+=FString::Printf(TEXT("%u,%u,%d;"),uint32(Id),uint32(Item.WeenieClassId),FMath::Max(1,Item.StackSize));
        }
        return true;
    };
    if(!Append(Client.GetTradeSelfItems()) || !Append(Client.GetTradePartnerItems()))return {};
    return FMD5::HashAnsiString(*State);
}

bool CanAccept(UACEClientSubsystem& Client,const FString& Expected,double Stamp,int32 Partner,bool PartnerRequired)
{
    return !Expected.IsEmpty() && Partner!=0 && Partner==Client.GetTradePartnerGuid() &&
        Stamp!=0 && Client.GetSession() && Client.GetSession()->GetTradeStamp()==Stamp &&
        !Client.HasAcceptedTrade() && (!PartnerRequired || Client.HasPartnerAcceptedTrade()) &&
        Expected.Equals(OfferToken(Client),ESearchCase::CaseSensitive);
}

static bool ReadList(const FString& Path,TArray<FString>& Patterns,FString& Error)
{
    auto& Files=IFileManager::Get();
    if(!Files.FileExists(*Path))return true;
    FString Source;
    TArray<TSharedPtr<FJsonValue>> Values;
    if(Files.FileSize(*Path)>65536 || !FFileHelper::LoadFileToString(Source,*Path) ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Source),Values) || Values.Num()>128)
    {Error=TEXT("Unreadable AutoTrade acceptance list");return false;}
    for(const auto& Value:Values)
    {
        FString Pattern;
        if(!Value.IsValid() || Value->Type!=EJson::String || !Value->TryGetString(Pattern) ||
            Pattern.IsEmpty() || Pattern.Len()>256)
        {Error=TEXT("Invalid AutoTrade acceptance pattern");return false;}
        Patterns.AddUnique(Pattern);
    }
    return true;
}

bool Lists(const FString& Library,const FString& Server,const FString& Character,const FString& PartnerName,
    const FString& Operation,const FString& Scope,const FString& Pattern,const TSharedPtr<FJsonObject>& Reply,FString& Error)
{
    auto Segment=[](const FString& S)
    {return !S.IsEmpty() && S.Len()<=128 && S!=TEXT(".") && S!=TEXT("..") && FPaths::MakeValidFileName(S)==S;};
    if(!Segment(Server) || !Segment(Character)){Error=TEXT("Missing current character");return false;}
    const bool Edit=Operation==TEXT("add") || Operation==TEXT("remove");
    if((!Edit && Operation!=TEXT("match") && Operation!=TEXT("list")) ||
        (Scope!=TEXT("global") && Scope!=TEXT("server") && Scope!=TEXT("character") && (Scope!=TEXT("all") || Edit)))
    {Error=TEXT("Unknown AutoTrade acceptance operation or scope");return false;}
    if(Edit && (Pattern.IsEmpty() || Pattern.Len()>256 || (Operation==TEXT("add") && !ACEVTRegex::Validate(TEXT("(?i)")+Pattern,Error))))
    {if(Error.IsEmpty())Error=TEXT("Invalid AutoTrade pattern");return false;}
    TArray<FString> All;
    for(const FString& Tier:TArray<FString>{TEXT("global"),TEXT("server"),TEXT("character")})
    {
        if(Scope!=TEXT("all") && Scope!=Tier)continue;
        FString Rel=TEXT("shared");
        if(Tier==TEXT("server"))Rel=FString(TEXT("worlds"))/Server/TEXT("shared");
        else if(Tier==TEXT("character"))Rel=FString(TEXT("worlds"))/Server/TEXT("characters")/Character;
        const FString Saved=Library/TEXT("trade_accept")/Rel/TEXT("autoAcceptList.json");
        const FString Imported=Library/TEXT("r_trade")/Rel/TEXT("autoAcceptList.json");
        auto& Files=IFileManager::Get();
#if PLATFORM_WINDOWS
        TUniquePtr<FSystemWideCriticalSection> Lock;
        if(Edit)
        {
            const FString LockName=TEXT("ACUnrealTradeLists_")+FMD5::HashAnsiString(*FPaths::ConvertRelativePathToFull(Saved).ToLower());
            Lock=MakeUnique<FSystemWideCriticalSection>(LockName);
            if(!Lock->IsValid()){Error=TEXT("Another client is updating this AutoTrade list");return false;}
        }
#endif
        TArray<FString> Rules;
        if(!ReadList(Files.FileExists(*Saved)?Saved:Imported,Rules,Error))return false;
        if(Edit)
        {
            if(Operation==TEXT("remove"))Rules.Remove(Pattern);
            else Rules.AddUnique(Pattern);
            if(Rules.Num()>128){Error=TEXT("Acceptance list is full");return false;}
            TArray<TSharedPtr<FJsonValue>> Rows;
            for(const auto& Value:Rules)Rows.Add(MakeShared<FJsonValueString>(Value));
            FString Text;
            const FString Temp=Saved+TEXT(".tmp");
            if(!FJsonSerializer::Serialize(Rows,TJsonWriterFactory<>::Create(&Text)) ||
                FTCHARToUTF8(*Text).Length()>65536 ||
                !Files.MakeDirectory(*FPaths::GetPath(Saved),true) ||
                !FFileHelper::SaveStringToFile(Text,*Temp,FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM) ||
                !Files.Move(*Saved,*Temp,true,true))
            {Error=TEXT("Could not save AutoTrade acceptance list");return false;}
        }
        for(const auto& Value:Rules)All.AddUnique(Value);
    }
    if(Operation==TEXT("match"))
    {
        bool Match=false;
        for(const auto& Value:All)
        {
            FString Problem;
            if(ACEVTRegex::Test(TEXT("(?i)")+Value,PartnerName,Problem)){Match=true;break;}
        }
        Reply->SetBoolField(TEXT("matched"),Match);
    }
    else if(Operation==TEXT("list"))
    {
        TArray<TSharedPtr<FJsonValue>> Rows;
        for(const auto& Value:All)Rows.Add(MakeShared<FJsonValueString>(Value));
        Reply->SetArrayField(TEXT("patterns"),Rows);
    }
    return true;
}
}

