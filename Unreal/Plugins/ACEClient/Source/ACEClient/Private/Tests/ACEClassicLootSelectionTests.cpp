#if WITH_DEV_AUTOMATION_TESTS
#include "Mods/ACEClassicLootSelection.h"
#include "Mods/ACEUCMProfiles.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/ScopeExit.h"
#include "HAL/FileManager.h"
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEClassicLootSelectionTest,"ACE.Plugins.ClassicLootSelection",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ClientContext|EAutomationTestFlags::EngineFilter)
bool FACEClassicLootSelectionTest::RunTest(const FString&)
{
    using namespace ACEUCMProfiles;
    const FString Root=FPaths::ProjectSavedDir()/TEXT("Automation/ClassicSelection")/FGuid::NewGuid().ToString(EGuidFormats::Digits);
    ON_SCOPE_EXIT {IFileManager::Get().DeleteDirectory(*Root,false,true);};
    const FString Folder=Root/TEXT("Source"),Name=TEXT("Original.utl");
    IFileManager::Get().MakeDirectory(*Folder,true);
    FString Error,Checked;auto Active=MakeShared<FJsonObject>();Active->SetArrayField(TEXT("loot_rules"),{MakeShared<FJsonValueObject>(MakeShared<FJsonObject>())});
    TSharedPtr<FJsonObject> O=Active,Links=MakeShared<FJsonObject>();
    if(!EnsureDefaults(Root,O,Error)){AddError(Error);return false;}
    for(const auto& S:Sections())if(!Select(Root,S,TEXT("Default"),O,Links,Error)){AddError(Error);return false;}
    auto Classic=MakeShared<FJsonObject>();Classic->SetStringField(TEXT("loot_classic_filename"),Name);
    FString Source=TEXT("UTL\r\n1\r\n1\r\nNamed rule\r\n\r\n1;1\r\n");
    FFileHelper::SaveStringToFile(Source,*(Folder/Name),FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
    TestTrue(TEXT("Opened file in configured folder"),ACEClassicLootSelection::Resolve(Folder,Folder/Name,Checked,Error)&&Checked==Name);
    TestFalse(TEXT("Same name from an outside folder rejected"),ACEClassicLootSelection::Resolve(Folder,Root/Name,Checked,Error));
    if(!ACEClassicLootSelection::Validate(Folder,Classic,Error)){AddError(Error);return false;}
    if(!SaveSectionAs(Root,TEXT("Loot"),TEXT("Indexed"),Classic,Error)||!Select(Root,TEXT("Loot"),TEXT("Indexed"),O,Links,Error)||!SaveSelection(Root,O,Links,Error)){AddError(Error);return false;}
    TSharedPtr<FJsonObject> Loaded,Refs;
    if(!Load(Root,ActiveName(),Loaded,Refs,Error)){AddError(Error);return false;}
    TestTrue(TEXT("Only filename persists; no flattened runtime rows or transient ID"),Loaded->GetStringField(TEXT("loot_classic_filename"))==Name&&!Loaded->HasField(TEXT("loot_rules"))&&!Loaded->HasField(TEXT("classic_profile_id"))&&!Loaded->HasField(TEXT("classic_rule_count")));
    FFileHelper::SaveStringToFile(Source.Replace(TEXT("UTL\r\n1\r\n1"),TEXT("UTL\r\n1\r\n2"))+TEXT("Late unsupported rule\r\n\r\n1;90\r\n"),*(Folder/TEXT("Broken.utl")),FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
    auto Bad=MakeShared<FJsonObject>();Bad->SetStringField(TEXT("loot_classic_filename"),TEXT("Broken.utl"));
    TestFalse(TEXT("Unsupported enabled rule rejects candidate"),ACEClassicLootSelection::Validate(Folder,Bad,Error));
    TestTrue(TEXT("Previously selected source retained after rejected validation"),Loaded->GetStringField(TEXT("loot_classic_filename"))==Name);
    TestTrue(TEXT("Ordinary selection restores saved rules"),Select(Root,TEXT("Loot"),TEXT("Default"),Loaded,Refs,Error)&&!Loaded->HasField(TEXT("loot_classic_filename"))&&Loaded->GetArrayField(TEXT("loot_rules")).Num()==1);
    return true;
}
#endif
