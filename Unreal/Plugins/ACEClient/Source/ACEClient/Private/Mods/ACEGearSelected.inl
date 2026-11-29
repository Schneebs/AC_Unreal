#include "Async/Async.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTime.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Guid.h"
#include "Misc/Paths.h"
#include "Serialization/JsonSerializer.h"
namespace ACEGearSelected {
struct FReply { TArray<FString> Lines; FString Error; };
struct FJob { FString Identity,Token; TFuture<FReply> Work; };
static TOptional<FJob> Job;
static FReply Execute(const FString& Exe,const FString& Dir,const FString& Baseline,const FString& Candidate,const FString& Preset)
{
    FReply Result;
    auto& Files=IFileManager::Get();
    const FString Base=Dir/TEXT("baseline.json"),Item=Dir/TEXT("item.json"),Out=Dir/TEXT("reply.txt");
    ON_SCOPE_EXIT { Files.DeleteDirectory(*Dir,false,true); };
    if(!Files.MakeDirectory(*Dir,true) || !FFileHelper::SaveStringToFile(Baseline,*Base,FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM)
        || !FFileHelper::SaveStringToFile(Candidate,*Item,FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
    {Result.Error=TEXT("Could not create gear comparison snapshot");return Result;}
    const FString Args=FString::Printf(TEXT("\"%s\" \"%s\" %s \"%s\""),*Base,*Item,*Preset,*Out);
    auto Proc=FPlatformProcess::CreateProc(*Exe,*Args,false,true,true,nullptr,0,nullptr,nullptr);
    if(!Proc.IsValid()){ Result.Error=TEXT("Gear comparison component failed to start");return Result; }
    const double Deadline=FPlatformTime::Seconds()+10;
    while(FPlatformProcess::IsProcRunning(Proc) && FPlatformTime::Seconds()<Deadline) FPlatformProcess::Sleep(0.025f);
    if(FPlatformProcess::IsProcRunning(Proc)){FPlatformProcess::TerminateProc(Proc);Result.Error=TEXT("Gear comparison timed out");}
    FPlatformProcess::WaitForProc(Proc);int32 Code=1;FPlatformProcess::GetProcReturnCode(Proc,&Code);FPlatformProcess::CloseProc(Proc);
    if(Result.Error.IsEmpty() && (Code!=0 || Files.FileSize(*Out)>65536 || !FFileHelper::LoadFileToStringArray(Result.Lines,*Out)||Result.Lines.IsEmpty()))
        Result.Error=TEXT("Could not compare these appraisal records");
    return Result;
}
static bool Handle(const FString& Identity,const FString& Op,const TSharedPtr<FJsonObject>& Request,const TSharedPtr<FJsonObject>& Inventory,
    const TSharedPtr<FJsonObject>& Saved,TSharedPtr<FJsonObject>& Reply,FString& Error,TFunctionRef<void(uint32,FJsonObject&)> Fill)
{
    Reply=MakeShared<FJsonObject>();
    if(Op==TEXT("gear_check_result")){
        FString Token;Request->TryGetStringField(TEXT("token"),Token);
        if(!Job.IsSet() || Job->Identity!=Identity || Job->Token!=Token){Error=TEXT("Gear comparison expired");return false;}
        if(!Job->Work.IsReady()){Reply->SetBoolField(TEXT("waiting"),true);return true;}
        const FReply Result=Job->Work.Get();Job.Reset();if(!Result.Error.IsEmpty()){Error=Result.Error;return false;}
        TArray<TSharedPtr<FJsonValue>> Lines;for(const auto& Line:Result.Lines)Lines.Add(MakeShared<FJsonValueString>(Line));
        Reply->SetArrayField(TEXT("lines"),Lines);return true;
    }
    if(Job.IsSet() && !Job->Work.IsReady()){Error=TEXT("A gear comparison is running");return false;}
    if(!Saved){Error=TEXT("Save or import a gear baseline first");return false;}
    FString Preset;Request->TryGetStringField(TEXT("preset"),Preset);
    if(Preset!=TEXT("balanced") && Preset!=TEXT("damage") && Preset!=TEXT("survival")){Error=TEXT("Unknown gear comparison preset");return false;}
    double ID=0;Request->TryGetNumberField(TEXT("item"),ID);
    const TArray<TSharedPtr<FJsonValue>>* Items=nullptr;
    TSharedPtr<FJsonObject> Selected;
    if(ID>=1 && ID<=MAX_uint32 && FMath::FloorToDouble(ID)==ID && Inventory && Inventory->TryGetArrayField(TEXT("inventory"),Items))
        for(const auto& V:*Items){const auto Obj=V->AsObject();double N=0;if(Obj && Obj->TryGetNumberField(TEXT("id"),N)&&N==ID){Selected=MakeShared<FJsonObject>(*Obj);break;}}
    if(!Selected){Error=TEXT("Select an item in your inventory");return false;}
    Fill(uint32(ID),*Selected);
    if(!Selected->HasField(TEXT("int_properties")))Selected->SetObjectField(TEXT("int_properties"),MakeShared<FJsonObject>());
    if(!Selected->HasField(TEXT("identified")))Selected->SetBoolField(TEXT("identified"),false);
    FString Base,Item;
    FJsonSerializer::Serialize(Saved.ToSharedRef(),TJsonWriterFactory<>::Create(&Base));
    FJsonSerializer::Serialize(Selected.ToSharedRef(),TJsonWriterFactory<>::Create(&Item));
    const FString Exe=FPaths::ConvertRelativePathToFull(FString(FPlatformProcess::BaseDir())/TEXT("UtilityBeltGearCheck.exe"));
    if(!IFileManager::Get().FileExists(*Exe)){Error=TEXT("Install the matching client gear comparison component");return false;}
    FJob Next;Next.Token=FGuid::NewGuid().ToString(EGuidFormats::Digits);Next.Identity=Identity;
    const FString Dir=FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir()/TEXT("GearComparisons")/Next.Token);
    Next.Work=Async(EAsyncExecution::ThreadPool,[Exe,Dir,Base=MoveTemp(Base),Item=MoveTemp(Item),Preset]{return Execute(Exe,Dir,Base,Item,Preset);});
    Reply->SetStringField(TEXT("token"),Next.Token);Job.Emplace(MoveTemp(Next));return true;
}
}
