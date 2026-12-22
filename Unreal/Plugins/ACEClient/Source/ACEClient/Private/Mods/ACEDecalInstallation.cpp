#include "Mods/ACEDecalInstallation.h"

#if PLATFORM_WINDOWS
#include "Windows/WindowsHWrapper.h"
#if WITH_DEV_AUTOMATION_TESTS
#include "HAL/FileManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Guid.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/ScopeExit.h"
#endif

namespace ACEDecalInstallation
{
    namespace
    {
        constexpr const TCHAR* TankKey=TEXT("SOFTWARE\\Decal\\Plugins\\{642F1F48-16BE-48BF-B1D4-286652C4533E}");
        constexpr const TCHAR* ArrowKey=TEXT("SOFTWARE\\Decal\\Plugins\\{5E8D5E3D-C04D-4976-98B6-9A8DCBC4212D}");
        constexpr const TCHAR* TankFile=TEXT("utank2-i.dll");
        constexpr const TCHAR* ArrowFile=TEXT("GoArrow.dll");

        FString LocalPath(FString Value)
        {
            Value=Value.TrimStartAndEnd().TrimQuotes();
            FPaths::NormalizeFilename(Value);
            // Ignore URLs, UNC and relative registry values before any filesystem access.
            return Value.Len()>=3 && FChar::IsAlpha(Value[0]) && Value[1]==':' && Value[2]=='/' ? Value : FString();
        }

        FString FirstFile(const TArray<FString>& Candidates)
        {
            for(const FString& Candidate:Candidates)
            {
                FString Path=LocalPath(Candidate);
                if(!Path.IsEmpty() && FPaths::FileExists(Path))return Path;
            }
            return {};
        }

        struct FCandidates
        {
            TArray<FString> Decal,Tank,Arrow,Profiles,Atlas;

            void Plugin(bool IsTank,FString Path,const FString& Assembly=FString())
            {
                const FString Expected=IsTank?TankFile:ArrowFile;
                FString Folder=LocalPath(Path);
                if(Folder.IsEmpty())return;
                // Some registrations store a DLL path. Others split Path and Assembly.
                if(FPaths::GetExtension(Folder).Equals(TEXT("dll"),ESearchCase::IgnoreCase))
                    Folder=FPaths::GetPath(Folder);
                auto& Binaries=IsTank?Tank:Arrow;
                const FString FullAssembly=LocalPath(Assembly);
                if(!FullAssembly.IsEmpty() && FPaths::GetCleanFilename(FullAssembly).Equals(Expected,ESearchCase::IgnoreCase))
                    Binaries.AddUnique(FullAssembly);
                Binaries.AddUnique(Folder/Expected);
                if(!IsTank)Atlas.AddUnique(Folder/TEXT("locations.xml"));
            }

            void Bundle(const FString& Root)
            {
                const FString Local=LocalPath(Root);
                if(Local.IsEmpty())return;
                Plugin(true,Local/TEXT("VirindiTank"));
                Plugin(false,Local/TEXT("GoArrowVVSEdition"));
            }

            FLocations Resolve() const
            {
                FLocations R;
                R.DecalDirectory=FPaths::GetPath(FirstFile(Decal));
                R.TankDll=FirstFile(Tank);
                R.ArrowDll=FirstFile(Arrow);
                R.ArrowAtlas=FirstFile(Atlas);
                for(const FString& Entry:Profiles)
                {
                    const FString Path=LocalPath(Entry);
                    if(!Path.IsEmpty()&&FPaths::DirectoryExists(Path)){R.TankProfiles=Path;break;}
                }
                if(R.TankProfiles.IsEmpty())R.TankProfiles=FPaths::GetPath(R.TankDll);
                return R;
            }
        };
    }

    FLocations Detect()
    {
        FCandidates Candidates;
        // QueryRegKey checks 32-bit Decal registrations from the 64-bit client.
        for(HKEY Hive:{HKEY_CURRENT_USER,HKEY_LOCAL_MACHINE})
        {
            auto Read=[Hive](const TCHAR* Key,const TCHAR* Field)
            {
                FString Value;
                FWindowsPlatformMisc::QueryRegKey(Hive,Key,Field,Value);
                return Value.TrimStartAndEnd().TrimQuotes();
            };
            const FString Agent=LocalPath(Read(TEXT("SOFTWARE\\Decal\\Agent"),TEXT("AgentPath")));
            if(!Agent.IsEmpty())Candidates.Decal.AddUnique(Agent/TEXT("Decal.dll"));
            Candidates.Profiles.Add(Read(TankKey,TEXT("ProfilePath")));
            for(bool IsTank:{true,false})
            {
                const TCHAR* Key=IsTank?TankKey:ArrowKey;
                const FString Assembly=Read(Key,TEXT("Assembly"));
                const FString Path=Read(Key,TEXT("Path"));
                Candidates.Plugin(IsTank,Path.IsEmpty()?FPaths::GetPath(Assembly):Path,Assembly);
            }
        }
        TArray<FString> Roots;
        Roots.Add(FPlatformMisc::GetEnvironmentVariable(TEXT("SystemDrive"))+TEXT("/Games"));
        Roots.Add(FPlatformMisc::GetEnvironmentVariable(TEXT("ProgramFiles(x86)")));
        Roots.Add(FPlatformMisc::GetEnvironmentVariable(TEXT("ProgramFiles")));
        const FString LocalApp=LocalPath(FPlatformMisc::GetEnvironmentVariable(TEXT("LOCALAPPDATA")));
        if(!LocalApp.IsEmpty())Roots.Add(LocalApp/TEXT("Programs"));
        for(const FString& Root:Roots)
        {
            if(LocalPath(Root).IsEmpty())continue;
            Candidates.Bundle(Root/TEXT("VirindiPlugins"));
            Candidates.Bundle(Root/TEXT("Decal Plugins"));
            Candidates.Decal.AddUnique(Root/TEXT("Decal 3.0/Decal.dll"));
        }
        return Candidates.Resolve();
    }

#if WITH_DEV_AUTOMATION_TESTS
    IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEDecalDiscoveryTest,"ACE.Plugins.Decal.InstallationDiscovery",
        EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
    bool FACEDecalDiscoveryTest::RunTest(const FString&)
    {
        const FString Base=FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir()/TEXT("Automation/DecalDiscovery"));
        const FString Root=Base/FGuid::NewGuid().ToString();
        ON_SCOPE_EXIT{if(FPaths::IsUnderDirectory(Root,Base))IFileManager::Get().DeleteDirectory(*Root,false,true);};
        auto Touch=[&](const FString& Path)
        {
            IFileManager::Get().MakeDirectory(*FPaths::GetPath(Path),true);
            return FFileHelper::SaveStringToFile(TEXT("Discovery fixture only"),*Path);
        };
        const FString Registered=Root/TEXT("Registered path"), Bundle=Root/TEXT("VirindiPlugins");
        const FString Profiles=Root/TEXT("Separate profiles"), Decal=Root/TEXT("Decal 3.0");
        FCandidates C;
        C.Plugin(true,Root/TEXT("removed"));
        C.Plugin(true,Registered);
        C.Plugin(false,Registered,TEXT("Decal.Adapter.dll"));
        C.Profiles.Add(Profiles);
        C.Bundle(Bundle);
        C.Decal.Add(Decal/TEXT("Decal.dll"));
        Touch(Decal/TEXT("Decal.dll")); Touch(Registered/TEXT("Decal.Adapter.dll"));
        TestTrue(TEXT("Runtime alone supplies neither plugin"),C.Resolve().TankDll.IsEmpty()&&C.Resolve().ArrowDll.IsEmpty());
        TestEqual(TEXT("Decal runtime is detected separately"),C.Resolve().DecalDirectory,Decal);
        const FString Tank=Bundle/TEXT("VirindiTank/utank2-i.dll");
        const FString Arrow=Bundle/TEXT("GoArrowVVSEdition/GoArrow.dll");
        Touch(Tank);Touch(Arrow);Touch(Profiles/TEXT("fixture.nav"));
        TestEqual(TEXT("Default bundle supplies vTank after stale registration"),C.Resolve().TankDll,Tank);
        TestEqual(TEXT("Default bundle supplies GoArrow"),C.Resolve().ArrowDll,Arrow);
        TestTrue(TEXT("Missing atlas stays blank"),C.Resolve().ArrowAtlas.IsEmpty());
        const FString Atlas=FPaths::GetPath(Arrow)/TEXT("locations.xml");
        Touch(Atlas);Touch(Registered/TankFile);
        TestEqual(TEXT("Existing registration takes priority"),C.Resolve().TankDll,Registered/TankFile);
        TestEqual(TEXT("Profile directory stays separate from DLL"),C.Resolve().TankProfiles,Profiles);
        TestEqual(TEXT("Existing atlas is auto-filled"),C.Resolve().ArrowAtlas,Atlas);
        TestTrue(TEXT("Ignore network registry paths"),LocalPath(TEXT("\\\\server\\share\\plugin.dll")).IsEmpty());
        // Optional comparisons with a developer's own installation. Never load
        // these DLLs or write registrations as part of an editor test.
        const FLocations Installed=Detect();
        FString Expected;
        if(FParse::Value(FCommandLine::Get(),TEXT("DecalExpectedTank="),Expected))
            TestEqual(TEXT("Installed vTank auto-fill"),Installed.TankDll,LocalPath(Expected));
        if(FParse::Value(FCommandLine::Get(),TEXT("DecalExpectedArrow="),Expected))
            TestEqual(TEXT("Installed GoArrow auto-fill"),Installed.ArrowDll,LocalPath(Expected));
        if(FParse::Value(FCommandLine::Get(),TEXT("DecalExpectedRuntime="),Expected))
            TestEqual(TEXT("Installed Decal runtime"),Installed.DecalDirectory,LocalPath(Expected));
        return true;
    }
#endif
}
#else
ACEDecalInstallation::FLocations ACEDecalInstallation::Detect() { return {}; }
#endif
