#include "ACEClassicLootStream.h"
#include "HAL/FileManager.h"
#include "Containers/StringConv.h"

namespace ACEClassicLootStream
{
namespace
{
bool Integer(const FString& Text,int32& Result)
{
    if(Text.IsEmpty())return false;
    int32 At=Text[0]=='-'?1:0;
    if(At==Text.Len())return false;
    int64 N=0;
    for(;At<Text.Len();++At)
    {
        if(Text[At]<'0'||Text[At]>'9')return false;
        N=N*10+Text[At]-'0';
        if(N>int64(MAX_int32)+(Text[0]=='-'?1:0))return false;
    }
    Result=int32(Text[0]=='-'?-N:N);return true;
}
FString Decode(const TArray<uint8>& Data)
{
    if(Data.IsEmpty())return {};
    const FUTF8ToTCHAR Text(reinterpret_cast<const ANSICHAR*>(Data.GetData()),Data.Num());
    return FString(Text.Length(),Text.Get());
}
}
bool FReader::Byte(uint8& Value)
{
    if(Pos>=Size)return false;
    if(Window<0||Pos<Window||Pos>=Window+Buffer.Num())
    {
        Window=Pos;Buffer.SetNumUninitialized(int32(FMath::Min<int64>(64*1024,Size-Pos)));
        if(File->Tell()!=Pos)File->Seek(Pos);
        File->Serialize(Buffer.GetData(),Buffer.Num());
        if(File->IsError())return false;
    }
    Value=Buffer[int32(Pos++-Window)];return true;
}
bool FReader::Line(FString& Value)
{
    TArray<uint8> Data;uint8 Ch;
    while(Byte(Ch))
    {
        if(Ch=='\n'){Value=Decode(Data);return true;}
        if(Ch=='\r')
        {
            if(Byte(Ch)&&Ch!='\n')--Pos;
            Value=Decode(Data);return true;
        }
        if(Data.Num()>=65536)return false;
        Data.Add(Ch);
    }
    if(Data.IsEmpty()||File->IsError())return false;
    Value=Decode(Data);return true;
}
bool FReader::Block(FString& Value)
{
    FString Length;int32 Units=0;
    if(!Line(Length)||!Integer(Length,Units)||Units<0||Units>4*1024*1024||Units>Size-Pos)return false;
    TArray<uint8> Data;Data.Reserve(Units);
    while(Units>0)
    {
        uint8 C;if(!Byte(C))return false;
        const int32 Width=C<128?1:C>=0xC2&&C<=0xDF?2:C>=0xE0&&C<=0xEF?3:C>=0xF0&&C<=0xF4?4:0;
        if(!Width)return false;
        Units-=Width==4?2:1;if(Units<0)return false;
        Data.Add(C);
        for(int32 I=1;I<Width;++I)
        {
            uint8 NextByte;if(!Byte(NextByte)||(NextByte&0xC0)!=0x80)return false;
            if(I==1&&((C==0xE0&&NextByte<0xA0)||(C==0xED&&NextByte>=0xA0)||(C==0xF0&&NextByte<0x90)||(C==0xF4&&NextByte>=0x90)))return false;
            Data.Add(NextByte);
        }
    }
    Value=Decode(Data);return true;
}
TUniquePtr<FReader> FReader::Open(const FString& Path,FString& Error)
{
    Error.Reset();auto Reader=MakeUnique<FReader>();Reader->File.Reset(IFileManager::Get().CreateFileReader(*Path));
    if(!Reader->File){Error=TEXT("Could not open the loot profile.");return nullptr;}
    Reader->Size=Reader->File->TotalSize();
    FString Magic,Version,Rules;
    if(!Reader->Line(Magic)||!Reader->Line(Version)||!Reader->Line(Rules))
    {Error=TEXT("Incomplete UTL header.");return nullptr;}
    Magic.RemoveFromStart(TEXT("\uFEFF"));
    if(Magic!=TEXT("UTL")||Version!=TEXT("1")||!Integer(Rules,Reader->Count)||Reader->Count<0)
    {Error=TEXT("Paged browsing requires a version 1 Classic UTL file and a valid rule count.");return nullptr;}
    if(Reader->Count>(Reader->Size-Reader->Pos)/6){Error=TEXT("Declared rule count cannot fit in the file.");return nullptr;}
    Reader->Offsets.Add(Reader->Pos);return Reader;
}
bool FReader::ReadRule(FRule& Out,FString& Error)
{
    Error.Reset();const int64 Start=Pos;
    if(Next>=Count){Error=TEXT("End of declared rules.");return false;}
    FRule Rule;Rule.Ordinal=Next;
    auto Fail=[&]()
    {
        Error=FString::Printf(TEXT("Malformed UTL rule %d at byte %lld"),Next+1,Pos);
        Pos=Start;return false;
    };
    FString Header;
    if(!Line(Rule.Label)||!Line(Rule.Expression)||!Line(Header))return Fail();
    TArray<FString> Parts;Header.ParseIntoArray(Parts,TEXT(";"),false);
    if(Parts.Num()<2||!Integer(Parts[0],Rule.Priority)||!Integer(Parts[1],Rule.Action))return Fail();
    if(Rule.Action==10)
    {
        FString Text;int32 N;if(!Line(Text)||!Integer(Text,N))return Fail();Rule.KeepCount=N;
    }
    int64 Total=0;
    for(int32 I=2;I<Parts.Num();++I)
    {
        FRequirement Req;
        if(!Integer(Parts[I],Req.Type)||!Block(Req.Body))return Fail();
        Total+=Req.Body.Len();if(Total>4*1024*1024)return Fail();
        if(Req.Type==9999&&Req.Body.TrimStartAndEnd().Equals(TEXT("true"),ESearchCase::IgnoreCase))Rule.Disabled=true;
        Rule.Requirements.Add(MoveTemp(Req));
    }
    ++Next;
    if(Next%PageSize==0&&Next/PageSize==Offsets.Num())Offsets.Add(Pos);
    Out=MoveTemp(Rule);return true;
}
bool FReader::SeekPage(int32 Page,FString& Error)
{
    if(!Offsets.IsValidIndex(Page)){Error=TEXT("This page has not been indexed.");return false;}
    Error.Reset();Next=Page*PageSize;Pos=Offsets[Page];return true;
}
bool FReader::ReadTrailer(TArray<TPair<FString,FString>>& Sections,FString& Error)
{
    if(Next!=Count){Error=TEXT("Read all declared rules before the trailer.");return false;}
    Error.Reset();const int64 Start=Pos;TArray<TPair<FString,FString>> Result;int64 Total=0;
    while(Pos<Size)
    {
        FString Name,Body;
        if(!Line(Name)){Error=TEXT("Incomplete UTL trailer name.");Pos=Start;return false;}
        if(Name.IsEmpty()&&Pos==Size)break;
        if(!Block(Body)||Result.Num()>=1024||(Total+=Body.Len())>4*1024*1024)
        {Error=FString::Printf(TEXT("Malformed UTL trailer at byte %lld"),Pos);Pos=Start;return false;}
        Result.Emplace(MoveTemp(Name),MoveTemp(Body));
    }
    Sections=MoveTemp(Result);return true;
}
}
