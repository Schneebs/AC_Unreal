#if WITH_DEV_AUTOMATION_TESTS
#include "Mods/ACEPluginSubsystem.h"
#include "Mods/ACEDecalInstallation.h"
#include "Engine/GameInstance.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/ScopeExit.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "HAL/FileManager.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEDecalCatalogTest,"ACE.Plugins.Decal.PortableCatalog",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FACEDecalCatalogTest::RunTest(const FString&)
{
    using namespace ACEDecalInstallation;
    const FString Dir=FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir()/TEXT("Automation/Decal")/FGuid::NewGuid().ToString());
    ON_SCOPE_EXIT{IFileManager::Get().DeleteDirectory(*Dir,false,true);};
    FRegistration Plugin;
    Plugin.Id=FGuid::NewGuid().ToString(EGuidFormats::DigitsWithHyphensInBraces);
    Plugin.Name=TEXT("Fixture É");
    Plugin.Object=TEXT("Fixture.Entry");
    Plugin.Assembly=TEXT("Sample.dll");
    Plugin.DllPath=TEXT("C:/private/example/Sample.dll");
    Plugin.Enabled=false;
    const FString File=Dir/TEXT("decal-plugins.json");
    TestTrue(TEXT("Export catalog"),ExportCatalog({Plugin},File));
    FString Json,Error;
    FFileHelper::LoadFileToString(Json,*File);
    TestFalse(TEXT("Export omits PC-specific paths"),Json.Contains(TEXT("private")));
    const FString Local=Dir/TEXT("Decal")/Plugin.Id/Plugin.Assembly;
    IFileManager::Get().MakeDirectory(*FPaths::GetPath(Local),true);
    FFileHelper::SaveStringToFile(TEXT("Metadata-only fixture"),*Local);
    auto Rows=Catalog(Dir,Error);
    const auto* Loaded=Rows.FindByPredicate([&](const FRegistration& P){return P.Id==Plugin.Id;});
    if(!TestTrue(TEXT("Resolve record by GUID"),Loaded!=nullptr && Error.IsEmpty()))return false;
    TestTrue(TEXT("Preserve name, registered class, enabled flag and resolve the local copy"),
        Loaded->Name==Plugin.Name && Loaded->Object==Plugin.Object && !Loaded->Enabled && Loaded->DllPath==Local);
    int32 Expected=0;
    if(FParse::Value(FCommandLine::Get(),TEXT("DecalExpectedRegistrations="),Expected))
        TestEqual(TEXT("Registry enumeration plus one portable fixture"),Rows.Num(),Expected+1);
    Json.ReplaceInline(TEXT("Sample.dll"),TEXT("../outside.dll"));
    TestFalse(TEXT("Pasting a malformed catalog is rejected"),ImportCatalog(Json,Dir));
    FString Previous;
    FFileHelper::LoadFileToString(Previous,*File);
    TestTrue(TEXT("A failed paste keeps the existing catalog"),Previous.Contains(TEXT("Sample.dll")));
    TestTrue(TEXT("A valid pasted catalog replaces the saved copy"),ImportCatalog(Previous,Dir));
    FFileHelper::SaveStringToFile(Json,*File);
    Rows=Catalog(Dir,Error);
    TestTrue(TEXT("Invalid portable data cannot add a launch path"),!Error.IsEmpty() && !Rows.ContainsByPredicate([&](const FRegistration& P){return P.Id==Plugin.Id;}));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEDecalCompatibilityTest,"ACE.Plugins.Decal.Compatibility",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FACEDecalCompatibilityTest::RunTest(const FString&)
{
    auto* GI=NewObject<UGameInstance>();
    GI->Init();
    auto* Host=GI->GetSubsystem<UACEPluginSubsystem>();
    const FString Root=FPaths::ProjectSavedDir()/TEXT("Automation/Decal")/FGuid::NewGuid().ToString(EGuidFormats::Digits);
    ON_SCOPE_EXIT{GI->Shutdown();IFileManager::Get().DeleteDirectory(*Root,false,true);};
    Host->StorageRoot=Root;
    Host->Settings=MakeShared<FJsonObject>();
    Host->Discover();
    auto Tank=Host->Find(TEXT("ucm"));
    auto Waypoint=Host->Find(TEXT("waypoint"));
    if(!TestTrue(TEXT("Test manifests available"),Tank&&Waypoint))return false;
    auto Panel=Host->MakeDecalPanel();
#if PLATFORM_WINDOWS
    FString CatalogError;
    const auto Registrations=ACEDecalInstallation::Catalog(Host->UserDirectory(),CatalogError);
    TMap<FName,int32> ActivationToggles;
    TArray<TSharedRef<SWidget>> Pending={Panel};
    while(!Pending.IsEmpty())
    {
        auto Widget=Pending.Pop();
        if(Widget->GetType()==FName(TEXT("SCheckBox")))
        {
            const FName Tag=Widget->GetTag();
            TestTrue(TEXT("Each activation checkbox belongs to a Decal plugin"),Tag.ToString().StartsWith(TEXT("DecalStart.")));
            ++ActivationToggles.FindOrAdd(Tag);
        }
        auto* Children=Widget->GetChildren();
        for(int32 I=0;I<Children->Num();++I)Pending.Add(Children->GetChildAt(I));
    }
    for(const auto& P:Registrations)if(!P.Assembly.IsEmpty())
        TestEqual(TEXT("One activation toggle for registered DLL ")+P.Name,ActivationToggles.FindRef(FName(*(TEXT("DecalStart.")+P.Id))),1);
    TestFalse(TEXT("Opening settings never starts a DLL"),Host->HasDecalHost());
#endif
    TestFalse(TEXT("No default command capture"),Host->DispatchLegacyCommand(TEXT("vt"),TEXT("start")));
    TestFalse(TEXT("No default atlas capture"),Host->DispatchLegacyCommand(TEXT("goarrow"),TEXT("map")));
    Tank->Enabled=false;
    Host->SetLegacyCommandsEnabled(true,true);
    TestTrue(TEXT("Disabled UCM reports locally"),Host->DispatchLegacyCommand(TEXT("vt"),TEXT("start"))&&Host->Notice.Contains(TEXT("enable UCM")));
    TestFalse(TEXT("Never implicitly starts UCM"),Tank->Running||Tank->Enabled);
    TestFalse(TEXT("Independent opt-in"),Host->LegacyCommandsEnabled(false));
    TestFalse(TEXT("Prefixes are exact"),Host->DispatchLegacyCommand(TEXT("vtother"),TEXT("start")));
    Host->SetEnabled(TEXT("ucm"),true);
    Host->DispatchLegacyCommand(TEXT("vt"),TEXT("echo Testing /vt Words"));
    TestEqual(TEXT("Command arguments retain case and slashes"),Host->Notice,FString(TEXT("Testing /vt Words")));
    Host->DispatchLegacyCommand(TEXT("vt"),TEXT("nav load ../escape"));
    TestTrue(TEXT("Cannot load outside the chosen folder"),Host->Notice.Contains(TEXT("filename")));
    const FString Inbox=Root/TEXT("vTank Profiles");
    IFileManager::Get().MakeDirectory(*Inbox,true);
    const FString Route=Inbox/TEXT("Walking.NAV");
    FString External;
    if(FParse::Value(FCommandLine::Get(),TEXT("DecalRoute="),External))
    {
        if(IFileManager::Get().Copy(*Route,*External)!=COPY_OK){AddError(TEXT("Unable to copy test route"));return false;}
    }
    else FFileHelper::SaveStringToFile(TEXT("uTank2 NAV 1.2\n2\n1\n0\n0\n0\n0.05\n0\n"),*Route);
    TestTrue(TEXT("Use folder with spaces"),Host->SetProfileFolder(Inbox));
    Host->DispatchLegacyCommand(TEXT("vt"),TEXT("nav load walking"));
    TestTrue(TEXT("Route available without starting a hunt"),Tank->Profile->HasField(TEXT("nav_source"))&&!Tank->Running);
    Host->SetLegacyCommandsEnabled(false,true);
    Host->SetEnabled(TEXT("waypoint"),true);
    const FString Atlas=Root/TEXT("locations.xml");
    FFileHelper::SaveStringToFile(TEXT(R"(<locations><loc name="Test Town" type="Town" NS="4" EW="2"/><loc name="Test Town East" type="Town" NS="4" EW="3"/></locations>)"),*Atlas);
    if(!TestTrue(TEXT("Import GoArrow XML"),Host->ImportWaypointLocations(Atlas)))return false;
    Host->DispatchLegacyCommand(TEXT("goarrow"),TEXT("to 1.0S, 2.0W"));
    FVector2D Target;uint32 Block=0;
    TestTrue(TEXT("Coordinate command"),Host->GetWaypoint(Target,Block)&&Target.Equals(FVector2D(-2,-1),.001));
    Host->DispatchLegacyCommand(TEXT("goarrow"),TEXT("find Test"));
    TestTrue(TEXT("Search lists candidates without moving arrow"),Host->Notice.Contains(TEXT("East"))&&Host->GetWaypoint(Target,Block)&&Target.X==-2);
    Host->DispatchLegacyCommand(TEXT("goarrow"),TEXT("to Test"));
    TestTrue(TEXT("Ambiguity preserves current target"),Host->GetWaypoint(Target,Block)&&Target.X==-2);
    Host->DispatchLegacyCommand(TEXT("goarrow"),TEXT("to Test Town"));
    TestTrue(TEXT("Exact name wins"),Host->GetWaypoint(Target,Block)&&Target.Equals(FVector2D(2,4),.001));
    Host->DispatchLegacyCommand(TEXT("goarrow"),TEXT("off"));
    TestFalse(TEXT("Hide arrow"),Host->WaypointOption(TEXT("arrow")));
    Host->SetLegacyCommandsEnabled(true,false);
    TestFalse(TEXT("Releases /vt"),Host->DispatchLegacyCommand(TEXT("vt"),TEXT("help")));
    TestTrue(TEXT("Leaves Waypoint enabled"),Host->LegacyCommandsEnabled(false)&&Waypoint->Enabled);
    if(FParse::Value(FCommandLine::Get(),TEXT("DecalAtlas="),External))
    {
        TestTrue(TEXT("Read external GoArrow atlas"),Host->ImportWaypointLocations(External));
        AddInfo(FString::Printf(TEXT("External atlas entries: %d"),Host->GetWaypointLocations().Num()));
    }
    return true;
}
#endif
