#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/ConfigContext.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "HAL/FileManager.h"
#include "Mobile/ACEMobileSettings.h"
#include "Mobile/ACEMobileWidget.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEMobilePersistenceTest,"ACE.Mobile.ControlLayoutPersistence",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FACEMobilePersistenceTest::RunTest(const FString&)
{
    // Use the actual Android default hierarchy and normal SaveConfig path.
    // Saving directly to an arbitrary .ini bypasses SectionsToSave filtering.
    const FString Root=FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir()/TEXT("Automation/MobilePersistence")/FGuid::NewGuid().ToString(EGuidFormats::Digits));
    IFileManager::Get().MakeDirectory(*(Root/TEXT("Config")),true);
    const FString Source=FPaths::ConvertRelativePathToFull(FPaths::ProjectDir()/TEXT("../Mobile/Project/Config/DefaultACEMobile.ini"));
    ON_SCOPE_EXIT {IFileManager::Get().DeleteDirectory(*Root,false,true);};
    if(!TestEqual(TEXT("Copy shipped phone configuration"),IFileManager::Get().Copy(*(Root/TEXT("Config/DefaultACEMobile.ini")),*Source),uint32(COPY_OK)))return false;
    auto* Defaults=GetMutableDefault<UACEMobileSettings>();
    TGuardValue<EACELowDataMode> RestoreDataMode(Defaults->LowDataMode, EACELowDataMode::Off);
    const auto OriginalControls=Defaults->Controls;const auto OriginalHUD=Defaults->HUDPositions;
    const bool Left=Defaults->bLeftHanded,Pinned=Defaults->bPinnedChat;
    const float Sensitivity=Defaults->LookSensitivity,Opacity=Defaults->ControlOpacity;
    const auto Hidden=Defaults->HiddenHUDPlugins,Extra=Defaults->ExtraHUDPlugins;
    ON_SCOPE_EXIT {Defaults->Controls=OriginalControls;Defaults->HUDPositions=OriginalHUD;Defaults->bLeftHanded=Left;Defaults->bPinnedChat=Pinned;
        Defaults->LookSensitivity=Sensitivity;Defaults->ControlOpacity=Opacity;Defaults->HiddenHUDPlugins=Hidden;Defaults->ExtraHUDPlugins=Extra;};
    auto Load=[&](FConfigCacheIni& Cache,FString& File)
    {
        auto Context=FConfigContext::ReadIntoConfigSystem(&Cache,TEXT("Android"));
        Context.ProjectConfigDir=Root/TEXT("Config/");Context.GeneratedConfigDir=Root/TEXT("Saved/Config/");
        return Context.Load(TEXT("ACEMobile"),File);
    };
    auto EqualControls=[&](const TCHAR* Message,const TArray<FACETouchControl>& Actual,const TArray<FACETouchControl>& Expected)
    {
        bool Same=Actual.Num()==Expected.Num();
        for(int32 I=0;Same&&I<Actual.Num();++I)
            Same=Actual[I].Id==Expected[I].Id&&Actual[I].Action==Expected[I].Action&&Actual[I].Position.Equals(Expected[I].Position,1.e-6)
                &&Actual[I].Size==Expected[I].Size&&Actual[I].bVisible==Expected[I].bVisible;
        TestTrue(Message,Same);
    };
    const FVector2D Cover=ACEMobile::LogicalSize({2520,1080}),Unfolded=ACEMobile::LogicalSize({2184,1968});
    TArray<FACETouchControl> Saved;FString File;
    const FVector2D MenuDest(390,210);
    const bool ProjectUsesTouch = GetDefault<UACEMobilePlatformSettings>()->bEnabled;
    const bool PreviewRequested = FParse::Param(FCommandLine::Get(), TEXT("ACEMobile"));
    {
        FConfigCacheIni Cache(EConfigCacheType::DiskBacked);TGuardValue<FConfigCacheIni*> ConfigScope(GConfig,&Cache);
        if(!TestTrue(TEXT("Android config hierarchy loads"),Load(Cache,File)))return false;
        TestTrue(TEXT("Generated config is isolated from player settings"),File.StartsWith(Root));
        auto* Settings=NewObject<UACEMobileSettings>();Settings->ResetLayout();
        TestEqual(TEXT("New installations default to normal data use"),Settings->LowDataMode,EACELowDataMode::Off);
        Settings->CycleLowDataMode();
        auto* Touch=NewObject<UACEMobileWidget>();Touch->Settings=Settings;Touch->SurfaceResized(Cover);
        Touch->bEditing=true;
        const FVector2D Start=Touch->Layout[2].Position*Cover,End(630,180);

        Touch->TouchBegin(1,Start,Start);Touch->TouchMove(1,End);Touch->TouchEnd(1,End,End);Touch->Action("Done");
        TestTrue(TEXT("Completed drag saves preferred position immediately"),Settings->Controls[2].Position.Equals(End/Cover));
        Touch->SelectedControl=2;Touch->Rebind("Shortcut 14");
        Touch->Layout[2].Size=80;Touch->SaveLayout();
        Touch->Layout[3].bVisible=false;Touch->SaveLayout();
        FACETouchControl Added;Added.Id="Extra13";Added.Action="Spell 3";Added.Position={.5,.4};
        Touch->Layout.Add(Added);Touch->SaveLayout();
        Saved=Settings->Controls;
        Touch->SurfaceResized(Unfolded);Touch->bEditing=true;Touch->Action("Done");Touch->SurfaceResized(Cover);
        EqualControls(TEXT("Folding and Done without edits retain preferred placement and visibility"),Settings->Controls,Saved);
        Touch->SelectedControl=2;Touch->Rebind("Shortcut 15");Saved[2].Action="Shortcut 15";
        Touch->bEditing=true;const FVector2D Next(730,180),Current=Touch->Layout[2].Position*Cover;
        Touch->TouchBegin(2,Current,Current);Touch->TouchMove(2,Next);Touch->CancelTouches();
        Saved[2].Position=Next/Cover;
        EqualControls(TEXT("Backgrounding during a valid drag retains the last position"),Settings->Controls,Saved);
        const FVector2D MenuStart=Touch->ReadoutRect("Menu").GetCenter();
        const FVector2D Offset(21,-8);
        Touch->TouchBegin(7,MenuStart+Offset,MenuStart+Offset);
        Touch->TouchMove(7,MenuDest+Offset);Touch->TouchEnd(7,MenuDest+Offset,MenuDest+Offset);
        Touch->Action("Done");
        TestTrue(TEXT("Dragging a HUD button preserves the grab point"),Settings->HUDPositions.FindRef("Menu").Equals(MenuDest/Cover));
        TestEqual(TEXT("Moved menu hit target follows the artwork"),Touch->HeaderAt(MenuDest),FName("Menu"));
        TestTrue(TEXT("Old menu location is released"),Touch->HeaderAt(MenuStart).IsNone());

        // Use the normal drop and gameplay paths, then recover the covered button via the picker.
        Touch->bEditing=true;
        const FVector2D Top=Touch->Layout[2].Position*Cover,Under=Touch->Layout[6].Position*Cover;
        Touch->TouchBegin(1,Top+Offset,Top+Offset);Touch->TouchMove(1,Under+Offset);
        Touch->TouchEnd(1,Under+Offset,Under+Offset);Touch->Action("Done");
        Touch->TouchBegin(3,Under,Under);
        TestEqual(TEXT("Last dropped overlapping button receives the next gameplay touch"),Touch->Fingers.FindRef(3).Action,FName("Shortcut 15"));
        Touch->CancelTouches();
        Touch->bEditing=true;Touch->SelectedControl=Touch->Layout.IndexOfByPredicate([](const auto& C){return C.Id=="Self";});
        Touch->SelectedHUD=NAME_None;Touch->bPlaceSelected=true;
        const FVector2D Free(80,280);
        Touch->TouchBegin(4,Free,Free);Touch->TouchEnd(4,Free,Free);Touch->Action("Done");
        TestTrue(TEXT("Covered button can be placed without touching it"),Touch->Layout[Touch->SelectedControl].Position.Equals(Free/Cover));
        Saved=Settings->Controls;
        Settings->bPinnedChat=true;Settings->LookSensitivity=.31f;Settings->ControlOpacity=.62f;
        Settings->HiddenHUDPlugins={TEXT("huntledger")};Settings->ExtraHUDPlugins={TEXT("supplyledger")};Settings->SaveConfig();
        FString Disk;TestTrue(TEXT("Normal SaveConfig creates a persistent file"),FFileHelper::LoadFileToString(Disk,*File));
        TestTrue(TEXT("Normal Android save writes control bindings"),Disk.Contains(TEXT("Shortcut 15"))&&Disk.Contains(TEXT("Extra13")));
        TestFalse(TEXT("Saving touch preferences does not write the client mode"),Disk.Contains(TEXT("bEnabled=")));
        Touch->bEditing=false;
    }
    {
        // A fresh cache plus deliberately cleared fields prevents the CDO or
        // the old in-memory config from making an unwritten layout look saved.
        FConfigCacheIni Cache(EConfigCacheType::DiskBacked);TGuardValue<FConfigCacheIni*> ConfigScope(GConfig,&Cache);FString ReloadFile;
        if(!TestTrue(TEXT("New session reads the generated config"),Load(Cache,ReloadFile)))return false;
        // Older builds could save a phone-preview flag alongside the player's controls.
        Cache.SetBool(TEXT("/Script/ACEClient.ACEMobileSettings"), TEXT("bEnabled"), !ProjectUsesTouch, ReloadFile);
        Defaults->LoadConfig(nullptr, *ReloadFile);
        TestEqual(TEXT("Legacy touch settings cannot change the launch mode"), UACEMobileSettings::IsEnabled(), ProjectUsesTouch || PreviewRequested);
        TestEqual(TEXT("Touch preferences still load from the legacy file"), Defaults->ControlOpacity, .62f);
        auto* Restored=NewObject<UACEMobileSettings>();Restored->Controls.Reset();Restored->HUDPositions.Reset();Restored->bPinnedChat=false;
        Restored->LowDataMode=EACELowDataMode::Off;
        Restored->LookSensitivity=0;Restored->ControlOpacity=0;Restored->HiddenHUDPlugins.Reset();Restored->ExtraHUDPlugins.Reset();Restored->LoadConfig();
        EqualControls(TEXT("Cold reload retains positions, bindings, sizes, hidden and added buttons"),Restored->Controls,Saved);
        TestTrue(TEXT("Menu position survives cold reload"),Restored->HUDPositions.FindRef("Menu").Equals(MenuDest/Cover));
        TestTrue(TEXT("Pinned chat survives cold reload"),Restored->bPinnedChat);
        TestEqual(TEXT("Cellular data preference survives cold reload"),Restored->LowDataMode,EACELowDataMode::Cellular);
        TestEqual(TEXT("Sensitivity survives cold reload"),Restored->LookSensitivity,.31f);
        TestEqual(TEXT("Opacity survives cold reload"),Restored->ControlOpacity,.62f);
        TestTrue(TEXT("Plugin visibility survives cold reload"),Restored->HiddenHUDPlugins.Contains(TEXT("huntledger"))&&Restored->ExtraHUDPlugins.Contains(TEXT("supplyledger")));
        auto* Touch=NewObject<UACEMobileWidget>();Touch->Settings=Restored;Touch->SurfaceResized(Cover);
        if(TestTrue(TEXT("Restored controls populate the touch surface"),Touch->Layout.Num()>2))
            TestTrue(TEXT("Restored control renders at its saved position"),Touch->Layout[2].Position.Equals(Saved[2].Position));
    }
    return true;
}
#endif
