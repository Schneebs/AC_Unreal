#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "Mods/ACEQuestScript.h"
#include "Mods/ACEVTProfile.h"
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEQuestScriptTest,"ACE.Plugins.RetailQuestTrackerScript",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ClientContext|EAutomationTestFlags::EngineFilter)
bool FACEQuestScriptTest::RunTest(const FString&)
{
    using I=FACEQuestScript::EIntent;
    const TCHAR* Archer=TEXT("killtaskspectralarcherscompleted0812");
    const TCHAR* Mage=TEXT("killtaskspectralbloodmagescompleted0812");
    auto Rows=MakeShared<FJsonObject>();auto Flag=MakeShared<FJsonObject>();
    Flag->SetNumberField(TEXT("max"),-1);Flag->SetNumberField(TEXT("ready_at"),100);
    Rows->SetObjectField(Mage,Flag);
    const FString Paths=FACEQuestScript::ImportedPath(TEXT("root"),TEXT("World A"),TEXT("synthetic-account"),TEXT("Ready"));
    TestTrue(TEXT("Manager and client share UTF-8 world keys"),Paths.Contains(TEXT("b9ae78313146c3ab501b371a72bf804f")));
    auto Historical=MakeShared<FJsonObject>();auto HistoricFlag=MakeShared<FJsonObject>();
    HistoricFlag->SetNumberField(TEXT("max"),1);HistoricFlag->SetNumberField(TEXT("script_ready_at"),73000);
    Historical->SetObjectField(Archer,HistoricFlag);
    TestFalse(TEXT("Historical signed capture lost sign but explicit timer retained"),FACEQuestScript::Ready(Historical,73000));
    HistoricFlag->RemoveField(TEXT("script_ready_at"));
    TestTrue(TEXT("Missing retail timer remains immediately eligible"),FACEQuestScript::Ready(Historical,1));
    TestTrue(TEXT("Second-only is ready"),FACEQuestScript::Ready(Rows,100));
    Rows->RemoveField(Mage);Rows->SetObjectField(Archer,Flag);
    TestFalse(TEXT("First-only timer equal to current time is unavailable"),FACEQuestScript::Ready(Rows,100));
    TestTrue(TEXT("Strictly expired timer is ready"),FACEQuestScript::Ready(Rows,101));
    auto Other=MakeShared<FJsonObject>();Other->SetNumberField(TEXT("max"),1);Other->SetNumberField(TEXT("ready_at"),999999);
    Rows->SetObjectField(Mage,Other);TestTrue(TEXT("Nonnegative max lacks retail timer"),FACEQuestScript::Ready(Rows,1));Rows->RemoveField(Mage);
    TestTrue(TEXT("Ignored substring accounts"),FACEQuestScript::Ignore(TEXT("demo-keegan")));
    TestTrue(TEXT("Exact exception is selectable"),FACEQuestScript::Selects(TEXT("schneerares0202")));
    TestFalse(TEXT("Nonexact exception remains ignored"),FACEQuestScript::Selects(TEXT("schneerares0202x")));
    FACEQuestScript S;S.Set(true);TArray<FACECharacterInfo> Chars;
    FACECharacterInfo First,Second;First.CharacterId=10;Second.CharacterId=20;Chars.Add(First);Chars.Add(Second);
    int32 Selected=0;bool Both=false;
    auto Step=[&](EACESessionState Phase,double T){return S.Tick(Phase,TEXT("test-pingpingkeys"),TEXT("test-world"),
        Phase==EACESessionState::InWorld?20:0,T,100,Chars,[&](int32 Id)->TSharedPtr<FJsonObject>{return (Id==10||Both)?Rows:TSharedPtr<FJsonObject>();},Selected);};
    TestTrue(TEXT("Waits before selecting"),Step(EACESessionState::CharacterSelect,0)==I::None);
    TestTrue(TEXT("First eligible roster ID is selected"),Step(EACESessionState::CharacterSelect,10)==I::Select&&Selected==20);
    TestTrue(TEXT("Does not repeat selection"),Step(EACESessionState::CharacterSelect,11)==I::None);
    Step(EACESessionState::InWorld,12);TestTrue(TEXT("Login refreshes quests"),Step(EACESessionState::InWorld,17)==I::Refresh);
    Both=true;Step(EACESessionState::CharacterSelect,20);Step(EACESessionState::CharacterSelect,30);
    TestTrue(TEXT("No eligible character emits one deferred quit intent"),Step(EACESessionState::CharacterSelect,35)==I::Quit&&Step(EACESessionState::CharacterSelect,36)==I::None);
    for(const TCHAR* Cmd:{TEXT("/ubs script start QuestTracker"),TEXT("/mt quit"),TEXT("/mt exit")})
    {TArray<FString> Issues;auto O=ACEVTProfile::CompileCommand(Cmd,Issues);TestTrue(TEXT("Retail command imports"),O&&Issues.IsEmpty());}
    return true;
}
#endif
