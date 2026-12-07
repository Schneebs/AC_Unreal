#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "HAL/FileManager.h"
#include "Misc/ScopeExit.h"
#include "Mods/ACEPluginLSD.h"
#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEPluginLSDTest,"ACE.Plugins.LifestonedSpawnCache",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ClientContext|EAutomationTestFlags::EngineFilter)
bool FACEPluginLSDTest::RunTest(const FString&)
{
    const FString Dir=FPaths::ProjectSavedDir()/TEXT("Automation/LSD")/FGuid::NewGuid().ToString();
    ON_SCOPE_EXIT{ACEPluginLSD::TestTransport={};IFileManager::Get().DeleteDirectory(*Dir,false,true);};
    const FString Root=TEXT("https://fixture.invalid/");int32 Calls=0;
    const FString Spawn=TEXT(R"({"value":{"links":[],"weenies":[{"id":1879076864,"wcid":42830,"pos":{"objcell_id":459018,"frame":{"origin":{"x":3.99279,"y":-60,"z":-0.063},"angles":{"w":0.707107,"x":0,"y":0,"z":0.707107}}}}]}})");
    const FString Template=TEXT(R"([{"wcid":42830,"weenieType":7,"stringStats":[{"key":1,"value":"Al-Jalima Portal"}]}])");
    ACEPluginLSD::TestTransport=[&](const FString& URL,const FString& Form,ACEPluginLSD::FComplete Done)
    {
        ++Calls;
        if(!Form.IsEmpty()){TestTrue(TEXT("Template lookup uses the missing WCID"),Form.Contains(TEXT("&ids=42830")));Done(true,Template);}
        else if(URL.EndsWith(TEXT("/458752")))Done(true,Spawn);
        else if(URL.EndsWith(TEXT("/65536")))Done(true,TEXT(R"({"value":{"links":[],"weenies":[]}})"));
        else Done(false,FString());
    };
    TestEqual(TEXT("Town Network spawn and portal template"),ACEPluginLSD::Ensure(Dir,0x70041,Root,60),FString(TEXT("Ready")));
    auto Data=ACEPluginLSD::Read(Dir,0x70000);
    if(!TestTrue(TEXT("Successful cache contains templates"),Data&&Data->HasField(TEXT("templates"))))return false;
    TestTrue(TEXT("Real portal WCID is resolved"),Data->GetObjectField(TEXT("templates"))->HasField(TEXT("42830")));
    ACEPluginLSD::Ensure(Dir,0x70000,Root,60);
    TestEqual(TEXT("Fresh block skips both HTTP requests"),Calls,2);
    ACEPluginLSD::Ensure(Dir,0x70000,Root,-1);
    TestEqual(TEXT("Expired data refreshes both records"),Calls,4);
    TestEqual(TEXT("A valid empty block is ready"),ACEPluginLSD::Ensure(Dir,0x10000,Root,60),FString(TEXT("Ready")));
    TestEqual(TEXT("Transport failure is reported"),ACEPluginLSD::Ensure(Dir,0x20000,Root,60),FString(TEXT("Spawn refresh failed")));
    TestFalse(TEXT("Failed block has no map data"),ACEPluginLSD::Read(Dir,0x20000).IsValid());
    const FString Other=Dir/TEXT("lsd/keep.json");FFileHelper::SaveStringToFile(TEXT("{}"),*Other);
    auto Clear=MakeShared<FJsonObject>();Clear->SetStringField(TEXT("operation"),TEXT("clear"));FString Error;
    TestTrue(TEXT("Scoped clear succeeds"),ACEPluginLSD::Request(Dir,Clear,MakeShared<FJsonObject>(),Error));
    TestTrue(TEXT("Unrelated file survives"),IFileManager::Get().FileExists(*Other));
    TestFalse(TEXT("Map cache was cleared"),ACEPluginLSD::Read(Dir,0x70000).IsValid());return true;
}
#endif
