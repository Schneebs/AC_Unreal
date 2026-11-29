#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "Mods/ACEPluginEquipmentSelection.h"
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEEquipmentSelectionTest,"ACE.Plugins.MetaHelperEquipmentSelection",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ClientContext|EAutomationTestFlags::EngineFilter)
bool FACEEquipmentSelectionTest::RunTest(const FString&)
{
    int32 Id=0;
    TestTrue(TEXT("Signed inventory GUID"),ACEPluginEquipmentSelection::ParseId(TEXT(" -2147483648 "),Id)&&uint32(Id)==0x80000000u);
    TestTrue(TEXT("Prefixed decimal"),ACEPluginEquipmentSelection::ParseId(TEXT("+00017"),Id)&&Id==17);
    TestFalse(TEXT("Overflow is an item name"),ACEPluginEquipmentSelection::ParseId(TEXT("2147483648"),Id));
    TestFalse(TEXT("A decimal prefix is an item name"),ACEPluginEquipmentSelection::ParseId(TEXT("123 Ring"),Id));
    auto Profile=MakeShared<FJsonObject>();TArray<uint32> Matches={18,17,18};
    TestTrue(TEXT("Both exact-name matches retained"),ACEPluginEquipmentSelection::Append(Profile,Matches));
    TestEqual(TEXT("Both unique object IDs saved"),Profile->GetArrayField(TEXT("weapon_items")).Num(),2);
    TestFalse(TEXT("Repeating the command skips disk write"),ACEPluginEquipmentSelection::Append(Profile,Matches));
    return true;
}
#endif
