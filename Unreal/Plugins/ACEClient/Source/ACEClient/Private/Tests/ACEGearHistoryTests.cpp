#if WITH_DEV_AUTOMATION_TESTS
#include "Mods/ACEPluginGearBaseline.h"
#include "HAL/FileManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEGearHistoryTest,"ACE.Plugins.GearHistoryStore",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ClientContext|EAutomationTestFlags::EngineFilter)
bool FACEGearHistoryTest::RunTest(const FString&)
{
    const FString Root=FPaths::ProjectSavedDir()/TEXT("Automation/GearHistory")/FGuid::NewGuid().ToString();
    ON_SCOPE_EXIT {IFileManager::Get().DeleteDirectory(*Root,false,true);};
    TSharedPtr<FJsonObject> Preview,Reply;FString Error,Character=TEXT("A");
    auto Run=[&](const TCHAR* Op,const TSharedPtr<FJsonObject>& R){return ACEPluginGearBaseline::Run(Root,TEXT("World"),Character,Op,R,nullptr,Preview,Reply,Error,[](uint32,FJsonObject&){});};
    auto Append=[&](int32 N){
        auto Req=MakeShared<FJsonObject>(),Row=MakeShared<FJsonObject>();const FString Token=FString::FromInt(N);
        Req->SetStringField(TEXT("token"),Token);Row->SetNumberField(TEXT("id"),N);
        TArray<TSharedPtr<FJsonValue>> Lines;
        for(int32 I=0;I<4;++I)Lines.Add(MakeShared<FJsonValueArray>(TArray<TSharedPtr<FJsonValue>>{MakeShared<FJsonValueString>(FString::ChrN(240,TEXT('X')))}));
        Row->SetArrayField(TEXT("lines"),Lines);Req->SetObjectField(TEXT("row"),Row);
        return Run(TEXT("gear_history_append"),Req)&&Reply->GetStringField(TEXT("ack"))==Token;
    };
    for(int32 N=1;N<=103;++N)if(!Append(N)){AddError(Error);return false;}
    if(!TestTrue(TEXT("Replay even an evicted token remains idempotent"),Append(2)&&Append(103)))return false;
    auto Read=MakeShared<FJsonObject>();int32 Offset=0;double Rev=0;
    do {
        Read->SetNumberField(TEXT("offset"),Offset);Read->SetNumberField(TEXT("revision"),Rev);
        if(!Run(TEXT("gear_history_read"),Read)){AddError(Error);return false;}
        TestEqual(TEXT("Newest one hundred rows retained"),Reply->GetNumberField(TEXT("total")),100.);
        const auto& Rows=Reply->GetArrayField(TEXT("rows"));
        if(!TestTrue(TEXT("Page stays bounded"),Rows.Num()>0&&Rows.Num()<=8))return false;
        for(const auto& V:Rows){
            const auto Row=V->AsObject();TestEqual(TEXT("Newest records remain ordered"),Row->GetNumberField(TEXT("id")),double(Offset+4));
            TestEqual(TEXT("Complete report detail retained"),Row->GetArrayField(TEXT("lines"))[3]->AsArray()[0]->AsString().Len(),240);++Offset;
        }
        Rev=Reply->GetNumberField(TEXT("revision"));
    }while(Offset<100);
    TestEqual(TEXT("Dropped acknowledgment caused no extra revision"),Rev,103.);
    Append(104);Read->SetNumberField(TEXT("offset"),4);Read->SetNumberField(TEXT("revision"),Rev);
    TestTrue(TEXT("Concurrent write restarts pinned pagination"),Run(TEXT("gear_history_read"),Read)&&Reply->GetBoolField(TEXT("restart")));
    Character=TEXT("B");Read->SetNumberField(TEXT("offset"),0);
    TestTrue(TEXT("Another character has independent history"),Run(TEXT("gear_history_read"),Read)&&Reply->GetNumberField(TEXT("total"))==0);
    return true;
}
#endif
