#include "ACETranslateRoute.h"
#include "ACEVTProfile.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "HAL/FileManager.h"
#include "ACEPluginFilePublish.h"
namespace ACETranslateRoute
{
static bool ValidName(const FString& Name)
{
    return Name.Len()>4 && Name.Len()<=240 && Name.EndsWith(TEXT(".nav"),ESearchCase::IgnoreCase)
        && Name==FPaths::GetCleanFilename(Name) && FPaths::ValidatePath(Name)
        && !Name.Contains(TEXT(":")) && !Name.Contains(TEXT("\\")) && !Name.Contains(TEXT("/"));
}
bool Save(const FString& Folder,const FString& Source,const FString& Output,uint32 From,uint32 To,bool Force,int32& Count,FString& Error)
{
    Count=0;Error.Reset();
    if(!ValidName(Source)||!ValidName(Output)){Error=TEXT("Expected local .nav filenames");return false;}
    const auto Input=FPaths::ConvertRelativePathToFull(Folder/Source),Dest=FPaths::ConvertRelativePathToFull(Folder/Output);
    auto& Files=IFileManager::Get();
    if(!Force&&Files.FileExists(*Dest)){Error=TEXT("Output exists; add force to replace it");return false;}
    const int64 Size=Files.FileSize(*Input);
    FString Text;
    if(Size<0||Size>8*1024*1024||!FFileHelper::LoadFileToString(Text,*Input)){Error=TEXT("Could not read NAV file (maximum 8 MiB)");return false;}
    auto Doc=ACEVTProfile::Read(Text,TEXT("nav"),Error);
    if(!Doc)return false;
    const auto& Points=Doc->GetArrayField(TEXT("points"));
    if(!Points.ContainsByPredicate([](const auto& P){return P->AsObject()->GetNumberField(TEXT("type"))==0;}))
    {Error=TEXT("Unable to translate route, no nav points found");return false;}
    const double EW=(int32(To>>24)-int32(From>>24))*192./240.;
    const double NS=(int32((To>>16)&255)-int32((From>>16)&255))*192./240.;
    // Preserve payload, Z, reserved fields, and empty command lines exactly.
    const bool CrLf=Text.Contains(TEXT("\r\n"));Text.ReplaceInline(TEXT("\r\n"),TEXT("\n"));
    TArray<FString> Lines;Text.ParseIntoArray(Lines,TEXT("\n"),false);
    int32 At=3;
    for(const auto& Entry:Points)
    {
        const auto& Point=Entry->AsObject();
        if(!Lines.IsValidIndex(At+4)){Error=TEXT("Incomplete NAV record");return false;}
        Lines[At+1]=FString::Printf(TEXT("%.17g"),Point->GetNumberField(TEXT("ew"))+EW);
        Lines[At+2]=FString::Printf(TEXT("%.17g"),Point->GetNumberField(TEXT("ns"))+NS);
        At+=5+Point->GetArrayField(TEXT("args")).Num();
    }
    FString Translated=FString::Join(Lines,CrLf?TEXT("\r\n"):TEXT("\n"));
    auto Check=ACEVTProfile::Read(Translated,TEXT("nav"),Error);
    if(!Check)return false;
    const FString Temp=Dest+TEXT(".")+FGuid::NewGuid().ToString(EGuidFormats::Digits)+TEXT(".tmp");
    ON_SCOPE_EXIT { Files.Delete(*Temp,false,true); };
    if(!FFileHelper::SaveStringToFile(Translated,*Temp,FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM)){Error=TEXT("Could not write translated route");return false;}
    const bool Moved=ACEPluginFilePublish::Publish(Temp,Dest,Force);
    if(!Moved){Error=TEXT("Could not publish translated route; check the destination and force flag");return false;}
    Count=Points.Num();return true;
}
}
