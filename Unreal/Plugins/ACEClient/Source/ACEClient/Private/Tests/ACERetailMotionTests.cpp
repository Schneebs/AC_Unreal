#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "Mods/ACERetailMotion.h"
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACERetailMotionTest,"ACE.Plugins.RetailMotionOwnership",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::ClientContext|EAutomationTestFlags::EngineFilter)
bool FACERetailMotionTest::RunTest(const FString&)
{
    FACERetailMotion Motion;float F=0,R=0,T=0;
    TestTrue(TEXT("UCM requests forward and walk"),Motion.Apply(TEXT("ucm"),65));
    TestTrue(TEXT("Belt requests strafe left"),Motion.Apply(TEXT("utilitybelt"),32));
    Motion.Drive(F,R,T);
    TestTrue(TEXT("Directional axes combine across owners"),F==1 && R==-1 && T==0);
    Motion.Observe(F,R,T,true);
    auto View=MakeShared<FJsonObject>();Motion.Snapshot(TEXT("ucm"),View);
    const auto Row=View->GetObjectField(TEXT("retail_motion"));
    TestEqual(TEXT("Snapshot reports effective axes and walk"),Row->GetNumberField(TEXT("active")),97.);
    TestEqual(TEXT("Snapshot reports only this owner's claims"),Row->GetNumberField(TEXT("wanted")),65.);
    TestFalse(TEXT("Claims need an owner (callers check the commands permission)"),Motion.Apply(FString(),127));
    TestFalse(TEXT("Invalid bits rejected"),Motion.Apply(TEXT("ucm"),128));
    TestFalse(TEXT("Fractional input rejected"),Motion.Apply(TEXT("ucm"),2.5));
    Motion.Clear(TEXT("utilitybelt"));Motion.Drive(F,R,T);
    TestTrue(TEXT("Stopping Belt preserves UCM forward"),F==1 && R==0);
    Motion.Apply(TEXT("utilitybelt"),2);Motion.Drive(F,R,T);
    TestEqual(TEXT("Opposing axes cancel"),F,0.f);
    TestTrue(TEXT("Any companion can claim"),Motion.Apply(TEXT("other"),4));Motion.Drive(F,R,T);
    TestTrue(TEXT("A third owner adds its turn"),T==1);
    Motion.Reset();Motion.Drive(F,R,T);
    TestTrue(TEXT("Manual takeover and portal reset release all held inputs"),Motion.Wanted()==0 && Motion.Active==0 && F==0 && R==0 && T==0);
    return true;
}
#endif
