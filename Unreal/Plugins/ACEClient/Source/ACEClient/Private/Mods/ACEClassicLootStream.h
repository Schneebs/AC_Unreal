#pragma once
#include "CoreMinimal.h"
#include "Serialization/Archive.h"

namespace ACEClassicLootStream
{
struct FRequirement { int32 Type=0; FString Body; };
struct FRule
{
    int32 Ordinal=0,Priority=0,Action=0;
    FString Label,Expression;
    TOptional<int32> KeepCount;
    TArray<FRequirement> Requirements;
    bool Disabled=false;
};
class FReader
{
public:
    static constexpr int32 PageSize=32;
    static TUniquePtr<FReader> Open(const FString& Path,FString& Error);
    int32 GetRuleCount() const {return Count;}
    bool ReadRule(FRule& Out,FString& Error);
    bool SeekPage(int32 Page,FString& Error);
    bool ReadTrailer(TArray<TPair<FString,FString>>& Sections,FString& Error);
private:
    TUniquePtr<FArchive> File;
    TArray<int64> Offsets;
    TArray<uint8> Buffer;
    int64 Window=-1,Size=0,Pos=0;
    int32 Count=0,Next=0;
    bool Byte(uint8& Value);
    bool Line(FString& Value);
    bool Block(FString& Value);
};
}
