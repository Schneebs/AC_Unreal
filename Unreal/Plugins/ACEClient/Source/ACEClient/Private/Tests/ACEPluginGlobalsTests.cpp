#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "HAL/FileManager.h"
#include "Mods/ACEPluginGlobals.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEPluginGlobalsTest,"ACE.Plugins.GlobalVariables",
    EAutomationTestFlags::ClientContext|EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FACEPluginGlobalsTest::RunTest(const FString&)
{
    const FString Dir=FPaths::ProjectSavedDir()/TEXT("Automation/Globals")/FGuid::NewGuid().ToString();
    auto& Files=IFileManager::Get();
    ON_SCOPE_EXIT {Files.DeleteDirectory(*Dir,false,true);};
    const FString Library=Dir/TEXT("Profiles/utilitybelt/Library");
    Files.MakeDirectory(*(Library/TEXT("r_index")),true);
    Files.MakeDirectory(*(Library/TEXT("r_world")),true);
    FFileHelper::SaveStringToFile(TEXT(R"({"ub_index":{"worlds":[{"name":"World","group":"r_world"}]}})"),*(Library/TEXT("r_index/index.json")));
    FFileHelper::SaveStringToFile(TEXT(R"({"ub_world":"World","ub_gvars":{"shared":{"type":"System.Double","value":"42"},"label":{"type":"System.String","value":"\"a\\nb\""}}})"),*(Library/TEXT("r_world/_globals.json")));
    TSharedPtr<FJsonObject> Reply;
    auto Call=[&](const TCHAR* Server,const TCHAR* Operation,const TCHAR* Name=TEXT(""),int Value=0)
    {
        auto Input=MakeShared<FJsonObject>();Reply=MakeShared<FJsonObject>();
        Input->SetStringField(TEXT("operation"),Operation);Input->SetStringField(TEXT("name"),Name);Input->SetNumberField(TEXT("value"),Value);
        FString Error;
        const bool Ok=ACEPluginGlobals::Request(Dir,TEXT("utilitybelt"),Server,Input,Reply,Error);
        if(!Ok)AddError(Error);
        return Ok;
    };
    if(!Call(TEXT("World"),TEXT("read")))return false;
    TestEqual(TEXT("Manager number decoded"),Reply->GetObjectField(TEXT("retail"))->GetObjectField(TEXT("shared"))->GetNumberField(TEXT("decoded")),42.);
    TestEqual(TEXT("Retail JSON string unescaped"),Reply->GetObjectField(TEXT("retail"))->GetObjectField(TEXT("label"))->GetStringField(TEXT("decoded")),FString(TEXT("a\nb")));
    if(!Call(TEXT("world"),TEXT("touch"),TEXT("shared")))return false;
    TestFalse(TEXT("Touch preserves imported record"),Reply->GetObjectField(TEXT("data"))->HasField(TEXT("shared")));
    if(!Call(TEXT("World"),TEXT("set"),TEXT("shared"),9) || !Call(TEXT("World"),TEXT("set"),TEXT("other"),11))return false;
    TestEqual(TEXT("Second independent write retains first"),Reply->GetObjectField(TEXT("data"))->GetNumberField(TEXT("shared")),9.);
    if(!Call(TEXT("World"),TEXT("remove"),TEXT("shared")) || !Call(TEXT("World"),TEXT("read")))return false;
    TestFalse(TEXT("Deleted import stays deleted"),Reply->GetObjectField(TEXT("retail"))->HasField(TEXT("shared")));
    TestEqual(TEXT("Unrelated variable retained"),Reply->GetObjectField(TEXT("data"))->GetNumberField(TEXT("other")),11.);
    if(!Call(TEXT("Another"),TEXT("read")))return false;
    TestTrue(TEXT("Different server isolated"),Reply->GetObjectField(TEXT("data"))->Values.IsEmpty());
    if(!Call(TEXT("World"),TEXT("clear")) || !Call(TEXT("World"),TEXT("read")))return false;
    TestTrue(TEXT("Clear survives reopen"),Reply->GetObjectField(TEXT("data"))->Values.IsEmpty() && Reply->GetObjectField(TEXT("retail"))->Values.IsEmpty());
    return true;
}
#endif
