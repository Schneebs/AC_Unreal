#include "Mods/ACEPluginSubsystem.h"
#include "Mods/ACEPluginStyle.h"
#include "Mods/ACEDecalInstallation.h"
#include "HAL/PlatformApplicationMisc.h"
#include "Widgets/Input/SCheckBox.h"

namespace
{
    TSharedRef<SWidget> DecalLabel(const FString& Text,int32 Size=15)
    {
        return SNew(SACEPluginText).AutoWrapText(true).Font(FACEPluginStyle::NativeFont("Regular",Size)).Text(FText::FromString(Text));
    }
}

TSharedRef<SWidget> UACEPluginSubsystem::MakeDecalPanel()
{
    const TWeakObjectPtr<UACEPluginSubsystem> Host(this);
    auto Body=SNew(SVerticalBox);
    auto Add=[&](TSharedRef<SWidget> Row){Body->AddSlot().AutoHeight().Padding(0,4)[Row];};
    Add(DecalLabel(TEXT("Decal plugins"),21));
    FString Error;
    auto PluginsFound=ACEDecalInstallation::Catalog(UserDirectory(),Error);
    if(!Error.IsEmpty())Add(DecalLabel(Error));
#if PLATFORM_WINDOWS
    const auto Locations=ACEDecalInstallation::Detect();
    auto AddFallback=[&](const TCHAR* Id,const TCHAR* Name,const TCHAR* File,const FString& Path)
    {
        auto* Plugin=PluginsFound.FindByPredicate([&](const auto& P){return P.Id==Id;});
        if(!Plugin)
        {
            Plugin=&PluginsFound.AddDefaulted_GetRef();
            Plugin->Id=Id;
            Plugin->Name=Name;
            Plugin->Assembly=File;
        }
        if(Plugin->DllPath.IsEmpty())Plugin->DllPath=Path;
    };
    AddFallback(TEXT("{642F1F48-16BE-48BF-B1D4-286652C4533E}"),TEXT("Virindi Tank"),TEXT("utank2-i.dll"),Locations.TankDll);
    AddFallback(TEXT("{5E8D5E3D-C04D-4976-98B6-9A8DCBC4212D}"),TEXT("GoArrow"),TEXT("GoArrow.dll"),Locations.ArrowDll);
    Add(DecalLabel(TEXT("Enabled plugins reopen automatically. Select a plugin’s icon on the game bar to show or hide its window.")));
#else
    Add(DecalLabel(TEXT("Original Decal DLLs run on Windows. UCM and Waypoint can import your vTank profiles and GoArrow atlas on this platform.")));
#endif
    for(const auto& P:PluginsFound)
    {
#if PLATFORM_WINDOWS
        const bool Supported=!P.Assembly.IsEmpty()||HasDecalHost(P.Id);
        Add(SNew(SCheckBox).Tag(FName(*(TEXT("DecalStart.")+P.Id))).Style(&FACEPluginStyle::Current()->Check).Padding(4)
            .IsEnabled(Supported)
            .IsChecked_Lambda([Host,Id=P.Id]{return Host.IsValid()&&Host->HasDecalHost(Id)?ECheckBoxState::Checked:ECheckBoxState::Unchecked;})
            .OnCheckStateChanged_Lambda([Host,P](ECheckBoxState State)
            {
                if(Host.IsValid() && Host->HasDecalHost(P.Id)!=(State==ECheckBoxState::Checked))
                    Host->ToggleDecalHost(P.Id,P.DllPath.IsEmpty()?P.Assembly:P.DllPath,P.DllPath.IsEmpty(),P.Object);
            })[DecalLabel(Supported?P.Name:P.Name+TEXT(" (native COM plugin unavailable)"))]);
#else
        Add(DecalLabel(P.Name));
#endif
    }
    Add(SNew(SACEPluginText).AutoWrapText(true).Text_Lambda([Host]{return Host.IsValid()?FText::FromString(Host->Notice):FText::GetEmpty();}));
    return Body;
}

TSharedRef<SWidget> UACEPluginSubsystem::MakeDecalCatalogPanel()
{
    const TWeakObjectPtr<UACEPluginSubsystem> Host(this);
    auto Body=SNew(SVerticalBox);
    auto Add=[&](TSharedRef<SWidget> Row){Body->AddSlot().AutoHeight().Padding(0,4)[Row];};
    Add(DecalLabel(TEXT("Portable Decal catalog"),21));
    Add(SNew(SACEPluginButton).ButtonStyle(&FACEPluginStyle::Current()->Button).OnClicked_Lambda([Host]
    {
        if(Host.IsValid())
        {
            FString Text;
            FPlatformApplicationMisc::ClipboardPaste(Text);
            Host->Notice=ACEDecalInstallation::ImportCatalog(Text,Host->UserDirectory())?TEXT("Imported the portable Decal catalog."):
                TEXT("Copy the contents of an exported decal-plugins.json file and try again.");
        }
        return FReply::Handled();
    })[DecalLabel(TEXT("Paste portable catalog"))]);
#if PLATFORM_WINDOWS
    Add(SNew(SACEPluginButton).ButtonStyle(&FACEPluginStyle::Current()->Button).OnClicked_Lambda([Host]
    {
        if(Host.IsValid())
        {
            FString Error;
            const auto Records=ACEDecalInstallation::Catalog(Host->UserDirectory(),Error);
            const FString File=FPaths::ConvertRelativePathToFull(Host->UserDirectory()/TEXT("Exports/decal-plugins.json"));
            Host->Notice=!Error.IsEmpty()?Error:Records.IsEmpty()?TEXT("No Decal plugins found."):
                ACEDecalInstallation::ExportCatalog(Records,File)?TEXT("Exported plugin catalog to ")+File:TEXT("Could not write ")+File;
        }
        return FReply::Handled();
    })[DecalLabel(TEXT("Export portable plugin catalog"))]);
#endif
    Add(SNew(SACEPluginText).AutoWrapText(true).Text_Lambda([Host]{return Host.IsValid()?FText::FromString(Host->Notice):FText::GetEmpty();}));
    return Body;
}

TSharedRef<SWidget> UACEPluginSubsystem::MakeLegacyCommandControl(bool Tank)
{
    const TWeakObjectPtr<UACEPluginSubsystem> Host(this);
    return SNew(SCheckBox).Style(&FACEPluginStyle::Current()->Check).Padding(4)
        .IsChecked_Lambda([Host,Tank]{return Host.IsValid()&&Host->LegacyCommandsEnabled(Tank)?ECheckBoxState::Checked:ECheckBoxState::Unchecked;})
        .OnCheckStateChanged_Lambda([Host,Tank](ECheckBoxState State){if(Host.IsValid())Host->SetLegacyCommandsEnabled(Tank,State==ECheckBoxState::Checked);})
        [DecalLabel(Tank?TEXT("Handle /vt locally with UCM"):TEXT("Handle /goarrow locally with Waypoint"))];
}
