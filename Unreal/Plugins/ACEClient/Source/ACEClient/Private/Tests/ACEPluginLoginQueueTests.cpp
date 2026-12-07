#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "Mods/ACEPluginLoginQueue.h"
#include "Mods/ACEVTProfile.h"
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEPluginLoginQueueTest,"ACE.Plugins.MagFilterLoginCompleteQueue",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ClientContext|EAutomationTestFlags::EngineFilter)
bool FACEPluginLoginQueueTest::RunTest(const FString&)
{
    FACEPluginLoginQueue Queue;
    for(const TCHAR* Line:{TEXT("/mf lmq add /vt meta load altC"),TEXT("/mf lcmq add /vt start"),TEXT("/mf lcmq add /vt opt set enablemeta true")})
    {
        TArray<FString> Issues;auto Parsed=ACEVTProfile::CompileCommand(Line,Issues);
        if(!TestTrue(TEXT("Retail command compiles"),Parsed&&Issues.IsEmpty()&&Parsed->GetStringField(TEXT("op"))==TEXT("login_queue")))return false;
        TestTrue(TEXT("Stored normalized UCM arguments"),Queue.Add(Parsed->GetStringField(TEXT("line"))));
    }
    Queue.Materialize();TestTrue(TEXT("Ordinary portal does not release waiters"),Queue.Pop().IsEmpty());
    Queue.Enter();Queue.Logoff();Queue.Materialize();TestTrue(TEXT("Aborted entry never releases commands"),Queue.Pop().IsEmpty());
    Queue.Enter();Queue.Materialize();Queue.Add(TEXT("echo next"));
    TestTrue(TEXT("Meta selection before automation start"),Queue.Pop().StartsWith(TEXT("meta load ")));
    TestEqual(TEXT("Start dispatched second"),Queue.Pop(),FString(TEXT("start")));
    TestTrue(TEXT("Options dispatched third"),Queue.Pop().StartsWith(TEXT("opt set ")));
    Queue.Materialize();TestTrue(TEXT("Further portal cannot dispatch a future login command"),Queue.Pop().IsEmpty());
    Queue.Enter();Queue.Materialize();TestEqual(TEXT("Next actual login dispatches new entry once"),Queue.Pop(),FString(TEXT("echo next")));
    Queue.Add(TEXT("start"));Queue.Enter();Queue.Materialize();Queue.Clear();
    TestTrue(TEXT("Clear also cancels undelivered released items"),Queue.Pop().IsEmpty());
    for(const TCHAR* Line:{TEXT("/mf lmq clear"),TEXT("/mf lcmq clear")})
    {
        TArray<FString> Issues;auto Parsed=ACEVTProfile::CompileCommand(Line,Issues);
        TestTrue(TEXT("Both clear aliases recognized"),Parsed&&Issues.IsEmpty()&&Parsed->GetStringField(TEXT("edit"))==TEXT("clear"));
    }
    TArray<FString> Issues;ACEVTProfile::CompileCommand(TEXT("/mf lmq add /unsupported thing"),Issues);
    TestTrue(TEXT("Unsupported nested command reported"),!Issues.IsEmpty());
    return true;
}
#endif
