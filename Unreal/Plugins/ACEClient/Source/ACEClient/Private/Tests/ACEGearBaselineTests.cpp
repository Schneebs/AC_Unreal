#if WITH_DEV_AUTOMATION_TESTS
#include "Mods/ACEPluginGearBaseline.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "HAL/FileManager.h"
#include "Serialization/JsonSerializer.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEGearBaselineTest,"ACE.Plugins.GearBaseline",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ClientContext|EAutomationTestFlags::EngineFilter)
bool FACEGearBaselineTest::RunTest(const FString&)
{
    const FString Fixture=FPaths::ProjectSavedDir()/TEXT("Automation/GearBaseline")/FGuid::NewGuid().ToString(EGuidFormats::Digits);
    const FString Root=Fixture/TEXT("State");
    ON_SCOPE_EXIT{IFileManager::Get().DeleteDirectory(*Fixture,false,true);};
    FString Server=TEXT("World"),Name=TEXT("Character"),Error;
    auto Inventory=MakeShared<FJsonObject>();auto Request=MakeShared<FJsonObject>();
    TSharedPtr<FJsonObject> Pending,Reply;
    auto Item=MakeShared<FJsonObject>();Item->SetNumberField(TEXT("id"),100);
    Item->SetNumberField(TEXT("object_class"),4);Item->SetNumberField(TEXT("equipped_slot"),0x40000);
    Item->SetNumberField(TEXT("appraisal_received_at"),20);Item->SetStringField(TEXT("name"),TEXT("Ring"));
    Item->SetBoolField(TEXT("identified"),true);auto Ints=MakeShared<FJsonObject>();Ints->SetNumberField(TEXT("50109"),13);
    Ints->SetNumberField(TEXT("58999"),1);Ints->SetNumberField(TEXT("58028"),17);
    Item->SetObjectField(TEXT("int_properties"),Ints);Inventory->SetArrayField(TEXT("inventory"),{MakeShared<FJsonValueObject>(Item)});
    auto Expected=MakeShared<FJsonObject>();Expected->SetNumberField(TEXT("id"),100);Expected->SetNumberField(TEXT("before"),10);
    Request->SetArrayField(TEXT("pieces"),{MakeShared<FJsonValueObject>(Expected)});
    auto Run=[&](const FString& Op){Reply.Reset();Error.Empty();return ACEPluginGearBaseline::Run(Root,Server,Name,Op,Request,Inventory,Pending,Reply,Error,
        [](uint32,FJsonObject& Row){Row.SetStringField(TEXT("description"),FString::ChrN(3000,TEXT('x')));});};
    const FString File=Root/Server/Name/TEXT("gear-baseline.json");
    if(!TestTrue(TEXT("Preview worn piece"),Run(TEXT("gear_preview"))&&Reply.IsValid()))return false;
    const auto Summary=Reply->GetArrayField(TEXT("pieces"))[0]->AsObject();
    TestTrue(TEXT("Summary contains fresh tier 13 ring"),Summary->GetBoolField(TEXT("fresh"))&&Summary->GetNumberField(TEXT("tier"))==13);
    TestEqual(TEXT("Numeric damage rating from authoritative loot properties"),Summary->GetStringField(TEXT("modifiers")),FString(TEXT("DR 17")));
    TestFalse(TEXT("Preview alone creates no confirmed file"),IFileManager::Get().FileExists(*File));
    const FString Token=Reply->GetStringField(TEXT("token"));
    Request->SetStringField(TEXT("token"),TEXT("other"));TestFalse(TEXT("Rejects mismatched preview"),Run(TEXT("gear_confirm")));
    Request->SetStringField(TEXT("token"),Token);
    if(!TestTrue(TEXT("Explicit confirm writes first revision"),Run(TEXT("gear_confirm")) && Reply->GetNumberField(TEXT("revision"))==1))return false;
    TSharedPtr<FJsonObject> Stored;FString Bytes;FFileHelper::LoadFileToString(Bytes,*File);
    if(!TestTrue(TEXT("Confirmed document readable"),FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Bytes),Stored)&&Stored.IsValid()))return false;
    TestEqual(TEXT("Full appraisal text saved"),Stored->GetArrayField(TEXT("pieces"))[0]->AsObject()->GetStringField(TEXT("description")).Len(),3000);
    const FString Imported=Fixture/TEXT("Library/r_gear/worlds/World/characters/Character/gear-baseline.json");
    IFileManager::Get().MakeDirectory(*FPaths::GetPath(Imported),true);
    auto ImportedDoc=MakeShared<FJsonObject>(*Stored);
    ImportedDoc->SetNumberField(TEXT("revision"),7);
    ImportedDoc->SetStringField(TEXT("source"),TEXT("retail"));
    FString ImportedBytes;
    FJsonSerializer::Serialize(ImportedDoc,TJsonWriterFactory<>::Create(&ImportedBytes));
    FFileHelper::SaveStringToFile(ImportedBytes,*Imported);
    TestTrue(TEXT("Retail refresh cannot shadow confirmed capture"),Run(TEXT("gear_show")) && Reply->GetNumberField(TEXT("revision"))==1);
    IFileManager::Get().Move(*(File+TEXT(".hold")),*File);
    TestTrue(TEXT("Loads matching imported baseline before native capture"),Run(TEXT("gear_show")) && Reply->GetNumberField(TEXT("revision"))==7 && Reply->GetStringField(TEXT("source"))==TEXT("retail"));
    TestFalse(TEXT("Reading imported baseline leaves native store empty"),IFileManager::Get().FileExists(*File));
    IFileManager::Get().Move(*File,*(File+TEXT(".hold")));
#if PLATFORM_WINDOWS
    auto Candidate=MakeShared<FJsonObject>(*Item);Candidate->SetNumberField(TEXT("id"),101);
    Candidate->SetNumberField(TEXT("equipped_slot"),0);
    auto CandidateInts=MakeShared<FJsonObject>(*Ints);CandidateInts->SetNumberField(TEXT("218103822"),0xc0000);
    CandidateInts->SetNumberField(TEXT("58028"),45);Candidate->SetObjectField(TEXT("int_properties"),CandidateInts);
    Inventory->SetArrayField(TEXT("inventory"),{MakeShared<FJsonValueObject>(Item),MakeShared<FJsonValueObject>(Candidate)});
    Request->SetNumberField(TEXT("item"),101);Request->SetStringField(TEXT("preset"),TEXT("damage"));
    if(!TestTrue(TEXT("Launch packaged selected-item scorer"),Run(TEXT("gear_check"))))return false;
    Request->SetStringField(TEXT("token"),Reply->GetStringField(TEXT("token")));
    bool Finished=false;const double Deadline=FPlatformTime::Seconds()+15;
    while(FPlatformTime::Seconds()<Deadline){
        if(!Run(TEXT("gear_check_result"))){AddError(Error);break;}
        if(Reply->HasField(TEXT("lines"))){
            FString All;for(const auto& Line:Reply->GetArrayField(TEXT("lines")))All+=Line->AsString();
            TestTrue(TEXT("Packaged scorer evaluates both finger slots"),All.Contains(TEXT("left ring")) && All.Contains(TEXT("right ring")));
            Finished=true;break;
        }
        FPlatformProcess::Sleep(0.025f);
    }
    TestTrue(TEXT("Packaged scorer completed asynchronously"),Finished);
#endif
    Expected->SetNumberField(TEXT("before"),20);if(!TestTrue(TEXT("Can capture cached data"),Run(TEXT("gear_preview"))))return false;
    TestFalse(TEXT("Stale appraisal remains marked"),Reply->GetArrayField(TEXT("pieces"))[0]->AsObject()->GetBoolField(TEXT("fresh")));
    auto OtherClient=Pending;
    Request->SetStringField(TEXT("token"),Reply->GetStringField(TEXT("token")));
    TestTrue(TEXT("Second revision saved"),Run(TEXT("gear_confirm")) && IFileManager::Get().FileExists(*(File+TEXT(".bak"))));
    Pending=OtherClient;TestFalse(TEXT("Stale client cannot overwrite newer revision"),Run(TEXT("gear_confirm")));
    Item->SetNumberField(TEXT("equipped_slot"),0);TestFalse(TEXT("Outfit change rejects stale capture"),Run(TEXT("gear_preview")));
    TestTrue(TEXT("Unequipping item preserves confirmed set"),Run(TEXT("gear_show"))&&Reply->GetNumberField(TEXT("revision"))==2);
    Server=TEXT("OtherWorld");TestTrue(TEXT("Same name on other server has no baseline"),Run(TEXT("gear_show"))&&Reply->GetNumberField(TEXT("revision"))==0);
    Server=TEXT("World");
    Stored->SetArrayField(TEXT("pieces"),{MakeShared<FJsonValueObject>(MakeShared<FJsonObject>())});
    FString Broken;FJsonSerializer::Serialize(Stored.ToSharedRef(),TJsonWriterFactory<>::Create(&Broken));
    FFileHelper::SaveStringToFile(Broken,*File);
    TestFalse(TEXT("Malformed saved piece does not reach the UI"),Run(TEXT("gear_show")));
    TestFalse(TEXT("Malformed saved file cannot be overwritten with an old token"),Run(TEXT("gear_confirm")));
    Server=TEXT("../World");TestFalse(TEXT("Invalid identity rejected"),Run(TEXT("gear_show")));return true;
}
#endif
