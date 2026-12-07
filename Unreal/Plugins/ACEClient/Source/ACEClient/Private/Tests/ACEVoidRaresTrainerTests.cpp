#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "Mods/ACEVoidRaresTrainer.h"
#include "Mods/ACEVTProfile.h"
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEVoidRaresTrainerTest,"ACE.Plugins.VoidRaresTrainSkills",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ClientContext|EAutomationTestFlags::EngineFilter)
bool FACEVoidRaresTrainerTest::RunTest(const FString&)
{
    TArray<FString> Issues;
    auto Start=ACEVTProfile::CompileCommand(TEXT("/ubs script start VoidRaresTrainSkills"),Issues);
    if(!TestTrue(TEXT("Actual profile command imports"),Start&&Issues.IsEmpty()&&Start->GetBoolField(TEXT("enabled"))))return false;
    auto Stop=ACEVTProfile::CompileCommand(TEXT("/UBS SCRIPT STOP VoidRaresTrainSkills"),Issues);
    if(!TestTrue(TEXT("Mixed-case stop imports and disables training"),Stop&&Issues.IsEmpty()&&
        Stop->GetStringField(TEXT("op"))==TEXT("void_rares_trainer")&&!Stop->GetBoolField(TEXT("enabled"))))return false;
    TArray<FString> OtherIssues;
    auto Other=ACEVTProfile::CompileCommand(TEXT("/ubs script start VoidRaresTrainSkillsBackup"),OtherIssues);
    if(!TestTrue(TEXT("Similarly named scripts cannot activate training"),Other&&OtherIssues.Num()>0&&
        Other->GetStringField(TEXT("op"))!=TEXT("void_rares_trainer")))return false;
    FACEVoidRaresTrainer Trainer;FACEPlayerVitals V;V.bValid=true;V.Level=42;V.AvailableSkillCredits=8;V.StatQualityInts.Add(24,8);
    for(int32 Id:{16,35,31,6}){FACESkillInfo S;S.SkillId=Id;S.AdvancementClass=1;V.Skills.Add(S);}
    TArray<int32> Requests;int32 Cost=4;
    auto Tick=[&](double Time){Trainer.Tick(1,V,Time,[&](int32){return Cost;},[&](int32 Id,int32){Requests.Add(Id);});};
    Tick(0);TestTrue(TEXT("Default off"),Requests.IsEmpty());Trainer.Set(true);Tick(1);Trainer.Set(true);Tick(2);
    if(!TestTrue(TEXT("One pending request on repeated start"),Requests==TArray<int32>{16}))return false;
    Tick(21);TestEqual(TEXT("Retry waits twenty seconds"),Requests.Num(),2);
    V.Skills[0].AdvancementClass=2;V.AvailableSkillCredits=4;Tick(22);
    TestEqual(TEXT("Next affordable skill is leadership"),Requests.Last(),35);
    V.Skills[1].AdvancementClass=2;V.AvailableSkillCredits=0;Tick(23);
    V.AvailableSkillCredits=8;Tick(24);TestEqual(TEXT("No fresh training pass without a level change"),Requests.Num(),3);
    ++V.Level;Tick(25);TestEqual(TEXT("Level change checks creature enchantment"),Requests.Last(),31);
    V.Skills[2].AdvancementClass=2;Tick(26);V.AvailableSkillCredits=10;Cost=12;++V.Level;Tick(27);
    TestEqual(TEXT("Actual DAT price must be affordable"),Requests.Num(),4);
    Trainer.Leave();Cost=10;Tick(28);TestEqual(TEXT("New login runs current eligibility"),Requests.Last(),6);
    Trainer.Set(false);Tick(100);TestEqual(TEXT("Stop cancels pending request"),Requests.Num(),5);
    FACEVoidRaresTrainer Delayed;Delayed.Set(true);FACEPlayerVitals Login;Login.bValid=true;Login.Level=42;
    TArray<int32> Later;
    auto Arrive=[&](double Time){Delayed.Tick(55,Login,Time,[](int32){return 4;},[&](int32 Id,int32){Later.Add(Id);});};
    Arrive(0);
    FACESkillInfo Leader;Leader.SkillId=35;Leader.AdvancementClass=1;Login.Skills.Add(Leader);
    Arrive(1);TestTrue(TEXT("Valid vitals do not imply a known credit balance"),Later.IsEmpty());
    Login.StatQualityInts.Add(24,8);Login.AvailableSkillCredits=8;
    Arrive(2);TestTrue(TEXT("Earlier eligible skill waits for its authoritative row"),Later.IsEmpty());
    FACESkillInfo Mana;Mana.SkillId=16;Mana.AdvancementClass=1;Login.Skills.Add(Mana);
    Arrive(3);Arrive(4);TestTrue(TEXT("Same level starts first skill once on delayed data"),Later==TArray<int32>{16});
    Login.Skills[1].AdvancementClass=2;Login.AvailableSkillCredits=4;Arrive(5);
    TestTrue(TEXT("No level increment needed for second skill"),Later==TArray<int32>({16,35}));
    Delayed.Leave();Login.StatQualityInts.Reset();Login.AvailableSkillCredits=0;Arrive(6);
    Login.StatQualityInts.Add(24,0);Arrive(7);TestEqual(TEXT("Authoritative zero spends no credits"),Later.Num(),2);
    return true;
}
#endif
