#pragma once
#include "CoreMinimal.h"
#include "ACETypes.h"
#include "Dom/JsonObject.h"
#include "Misc/Paths.h"
#include "Misc/SecureHash.h"

struct FACEQuestScript
{
    bool Enabled=false,Handled=false,Attempted=false;
    double Since=0,QuitAt=0;
    EACESessionState Phase=EACESessionState::Disconnected;
    FString Account,Server;
    int32 Player=0;
    void Set(bool Start){if(Enabled!=Start){*this=FACEQuestScript{};Enabled=Start;}}
    static bool Ignore(const FString& A)
    {
        if(A==TEXT("schneerares0201")||A==TEXT("schneerares0202"))return false;
        return A.Contains(TEXT("schnee"),ESearchCase::CaseSensitive)||A.Contains(TEXT("keegan"),ESearchCase::CaseSensitive);
    }
    static bool Selects(const FString& A)
    {
        return !Ignore(A)&&(A.Contains(TEXT("pingpingkeys"),ESearchCase::CaseSensitive)
            ||A.Contains(TEXT("schneerares0201"),ESearchCase::CaseSensitive)||A.Contains(TEXT("schneerares0202"),ESearchCase::CaseSensitive));
    }
    static FString Path(const FString& Root,const FString& World,const FString& Acct,int32 Id)
    {
        return Root/TEXT("State/QuestTracker")/FMD5::HashAnsiString(*World)/FMD5::HashAnsiString(*Acct)/FString::Printf(TEXT("%08X.json"),uint32(Id));
    }
    static FString ImportedPath(const FString& Root,const FString& World,const FString& Acct,const FString& Character)
    {
        auto Key=[](const FString& S){FTCHARToUTF8 Bytes(*S);return FMD5::HashBytes(reinterpret_cast<const uint8*>(Bytes.Get()),Bytes.Length());};
        return Root/TEXT("State/QuestTrackerImports")/Key(World)/Key(Acct)/(Key(Character)+TEXT(".json"));
    }
    static bool Ready(const TSharedPtr<FJsonObject>& Rows,double UnixNow)
    {
        static const TCHAR* Keys[]={TEXT("killtaskspectralarcherscompleted0812"),TEXT("killtaskspectralbloodmagescompleted0812"),
            TEXT("killtaskspectralbushicompleted0812"),TEXT("killtaskspectralclawsbladescompleted0812"),TEXT("killtaskspectralminionscompleted0812"),
            TEXT("killtaskspectralsamuraicompleted0812"),TEXT("killtaskgolemsamuraicompleted0812")};
        // Retail HasCompletedKts retains its found flag after the first key.
        if(!Rows||!Rows->HasField(Keys[0]))return true;
        for(const auto* Key:Keys)
        {
            const TSharedPtr<FJsonObject>* Flag=nullptr;
            if(!Rows->TryGetObjectField(Key,Flag))continue;
            double Maximum=0,Time=0;
            if((*Flag)->TryGetNumberField(TEXT("script_ready_at"),Time)){if(Time<UnixNow)return true;continue;}
            // Imported maxSolves may have lost its sign. A missing timer in a retail
            // snapshot is always ready; normalized native rows carry ready_at instead.
            if(!(*Flag)->HasField(TEXT("ready_at")))return true;
            if(!(*Flag)->TryGetNumberField(TEXT("max"),Maximum)||Maximum>=0
                ||!(*Flag)->TryGetNumberField(TEXT("ready_at"),Time)||Time<UnixNow)return true;
        }
        return false;
    }
    enum class EIntent { None,Refresh,Select,Quit };
    template<typename FRead>
    EIntent Tick(EACESessionState State,const FString& Acct,const FString& World,int32 Id,double Now,double UnixNow,
        const TArray<FACECharacterInfo>& Roster,FRead Read,int32& Chosen)
    {
        if(!Enabled)return EIntent::None;
        if(State!=Phase||Account!=Acct||Server!=World||(State==EACESessionState::InWorld&&Id!=Player))
        {Phase=State;Account=Acct;Server=World;Player=Id;Since=Now;Handled=false;Attempted=false;QuitAt=0;}
        if(Acct.IsEmpty()||World.IsEmpty()||Ignore(Acct))return EIntent::None;
        if(State==EACESessionState::InWorld && Id && !Handled && Now>=Since+5)
        {Handled=true;return EIntent::Refresh;}
        if(State!=EACESessionState::CharacterSelect)return EIntent::None;
        if(!Attempted&&Now>=Since+10)
        {
            if(Selects(Acct)&&Roster.IsEmpty())return EIntent::None;
            Attempted=true;QuitAt=Now+300;
            if(Selects(Acct))
            {
                for(const auto& C:Roster)if(C.CharacterId && !C.DeleteSeconds && Ready(Read(C.CharacterId),UnixNow))
                {Chosen=C.CharacterId;return EIntent::Select;}
                QuitAt=Now+5;
            }
        }
        if(QuitAt && Now>=QuitAt){QuitAt=0;return EIntent::Quit;}
        return EIntent::None;
    }
};
