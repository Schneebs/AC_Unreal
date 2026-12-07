#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "ACERetailInventoryActivity.h"
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACERetailInventoryBusyTest,"ACE.Network.RetailInventoryBusyState",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::ClientContext|EAutomationTestFlags::EngineFilter)
bool FACERetailInventoryBusyTest::RunTest(const FString&)
{
    using Move=EACERetailInventoryMove;FACERetailInventoryActivity T;
    TestEqual(TEXT("Idle before a request"),T.Current(0),0);
    T.Begin(Move::Merge,10,11,1.,3);T.Stack(11,15);T.Stack(10,8);
    TestEqual(TEXT("Wrong stack or resulting count cannot complete merge"),T.Current(2),1);
    T.Stack(10,3);TestEqual(TEXT("Matching partial merge completes"),T.Current(2),0);
    T.Begin(Move::Merge,20,11,2.,0);T.Remove(20);TestEqual(TEXT("Whole merge consumes source"),T.Current(2),0);
    T.Begin(Move::Split,21,100,3.,4);TestEqual(TEXT("Split code"),T.Current(3),2);
    T.Stack(21,4);TestEqual(TEXT("Split confirms source remainder"),T.Current(3),0);
    T.Begin(Move::Pickup,31,100,4.);T.Contain(31,200);TestEqual(TEXT("Wrong destination ignored"),T.Current(4),4);
    T.Contain(31,100);TestEqual(TEXT("Ground pickup completes"),T.Current(4),0);
    T.Begin(Move::Move,40,100,5.);T.Begin(Move::Drop,42,0,5.1);T.Drop(41);
    TestEqual(TEXT("Drop remains latest outstanding request"),T.Current(5.2),6);
    T.Refuse(42);TestEqual(TEXT("Refusal clears only matching item"),T.Current(5.3),5);
    T.Contain(40,100);TestEqual(TEXT("Unrelated pending move survives refusal"),T.Current(5.4),0);
    T.Begin(Move::Equip,45,16,6.);T.Equip(45,32);TestEqual(TEXT("Wrong equipment slot ignored"),T.Current(6),7);
    T.Equip(45,16);TestEqual(TEXT("Exact wield acknowledgment"),T.Current(6),0);
    T.Begin(Move::Drop,42,0,7.);T.Drop(42);TestEqual(TEXT("Ground receipt completes drop"),T.Current(7),0);
    T.Begin(Move::Equip,45,16,8.);TestEqual(TEXT("No acknowledgment cannot hold busy indefinitely"),T.Current(13),0);
    return true;
}
#endif
