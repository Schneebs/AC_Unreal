#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "HAL/FileManager.h"
#include "Mods/ACETranslateRoute.h"
#include "Mods/ACEVTProfile.h"
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACETranslateRouteTest,"ACE.Plugins.UtilityBeltTranslateRoute",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ClientContext|EAutomationTestFlags::EngineFilter)
bool FACETranslateRouteTest::RunTest(const FString&)
{
    const FString Root=FPaths::ProjectSavedDir()/TEXT("Automation")/FGuid::NewGuid().ToString();
    auto& Files=IFileManager::Get();Files.MakeDirectory(*Root,true);
    ON_SCOPE_EXIT{Files.DeleteDirectory(*Root,false,true);};
    // Three actual points from AA-gotoTemplePlate.nav, plus a chat record whose payload must stay intact.
    const FString Input=TEXT("uTank2 NAV 1.2\n4\n4\n0\n-67.8987197240194\n-51.4589135885239\n0.0472366611162821\n0\n0\n-67.8828990936279\n-51.4481957515081\n0.0552958289782206\n0\n0\n-67.8733229955037\n-51.4333554347356\n0.0525208314259847\n0\n4\n1\n2\n3\n0\n/say test\n");
    const FString In=TEXT("AA-gotoTemplePlate.nav"),Out=TEXT("Translated route.nav");
    FString Error,Text;int32 Count=0;
    if(!FFileHelper::SaveStringToFile(Input,*(Root/In)))return false;
    auto Save=[&](const FString& Target,bool Force){return ACETranslateRoute::Save(Root,In,Target,0x31320001,0x333100ab,Force,Count,Error);};
    if(!TestTrue(TEXT("Translate retail records"),Save(Out,false)))return false;
    TestEqual(TEXT("All four records persisted"),Count,4);
    if(!FFileHelper::LoadFileToString(Text,*(Root/Out)))return false;
    auto Doc=ACEVTProfile::Read(Text,TEXT("nav"),Error);
    if(!Doc)return false;
    const auto& Rows=Doc->GetArrayField(TEXT("points"));
    TestTrue(TEXT("EW moves two blocks"),FMath::IsNearlyEqual(Rows[0]->AsObject()->GetNumberField(TEXT("ew")),-67.8987197240194+1.6,1.e-10));
    TestTrue(TEXT("NS moves one block south"),FMath::IsNearlyEqual(Rows[0]->AsObject()->GetNumberField(TEXT("ns")),-51.4589135885239-.8,1.e-10));
    TestTrue(TEXT("Action coordinates translated"),FMath::IsNearlyEqual(Rows[3]->AsObject()->GetNumberField(TEXT("ew")),2.6,1.e-10));
    TestTrue(TEXT("Action payload preserved"),Text.Contains(TEXT("/say test")));
    TestFalse(TEXT("Refuse existing destination"),Save(Out,false));
    TestFalse(TEXT("Refuse in-place without force"),Save(In,false));
    if(!FFileHelper::LoadFileToString(Text,*(Root/In)))return false;
    TestEqual(TEXT("Original intact"),Text,Input);
    TestTrue(TEXT("Force permits in-place translation"),Save(In,true));
    TestFalse(TEXT("Path traversal refused"),Save(TEXT("../other.nav"),true));
    FFileHelper::SaveStringToFile(TEXT("uTank2 NAV 1.2\n4\n1\n3\n0\n0\n0\n0\n25000\n"),*(Root/In));
    TestFalse(TEXT("No Point records leaves earlier output intact"),Save(Out,true));
    return true;
}
#endif
