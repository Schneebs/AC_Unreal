#include "ACUnreal.h"
#include "Modules/ModuleManager.h"
#include "Misc/CoreDelegates.h"
#include "Misc/CommandLine.h"
#include "Misc/DelayedAutoRegister.h"
#include "Misc/Parse.h"

#if (UE_GAME && !UE_SERVER && !WITH_EDITOR) || WITH_DEV_AUTOMATION_TESTS
static bool ShouldSuppressClientLog(const TCHAR* Args)
{
    FString ExplicitFile;
    return !FParse::Param(Args, TEXT("NoDefaultLog")) && !FParse::Param(Args, TEXT("log"))
        && !FParse::Value(Args, TEXT("abslog="), ExplicitFile)
        && !FParse::Value(Args, TEXT("log="), ExplicitFile)
        && !FParse::Value(Args, TEXT("LogFileName="), ExplicitFile);
}
#endif

#if UE_GAME && !UE_SERVER && !WITH_EDITOR
// Distributed packages also use Development builds. The game's StartupModule
// runs after Unreal has already opened (and rotated) its default log.
static FDelayedAutoRegisterHelper GConfigureClientLogs(EDelayedRegisterRunPhase::StartOfEnginePreInit, []
{
    FCoreDelegates::OnOutputDevicesInit.AddLambda([]
    {
        if (ShouldSuppressClientLog(FCommandLine::Get()))
            FCommandLine::Append(TEXT(" -NoDefaultLog"));
    });
});
#endif

#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "Misc/ConfigCacheIni.h"
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEClientLogDefaultsTest,"ACE.Plugins.UCMLogDefaults",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::ClientContext|EAutomationTestFlags::EngineFilter)
bool FACEClientLogDefaultsTest::RunTest(const FString&)
{
    for (const TCHAR* Args : {TEXT(""), TEXT("-nohmd"), TEXT("-vr -ACEVRLaunchId=abc"), TEXT("-vulkan")})
        TestTrue(TEXT("Normal package launches suppress the engine file"), ShouldSuppressClientLog(Args));
    for (const TCHAR* Args : {TEXT("-log"), TEXT("-log=report.log"), TEXT("-abslog=\"C:/test folder/run.log\""),
        TEXT("-LogFileName=report.log"), TEXT("-NoDefaultLog")})
        TestFalse(TEXT("Preserve explicit logging switches"), ShouldSuppressClientLog(Args));
    for (const TCHAR* Option : {TEXT("MaxLogFilesOnDisk"), TEXT("PurgeLogsDays")})
    {
        int32 Value = 0;
        TestTrue(TEXT("Unreal cannot purge logs without consent"), GConfig->GetInt(TEXT("LogFiles"), Option, Value, GEngineIni) && Value == -1);
    }
    return true;
}
#endif

#if PLATFORM_LINUX && UE_GAME && !UE_SERVER
void ACESelectLinuxVulkanRenderer();
static FDelayedAutoRegisterHelper GSelectLinuxRenderer(
    EDelayedRegisterRunPhase::PreRHIInit, &ACESelectLinuxVulkanRenderer);
#endif

#if (PLATFORM_WINDOWS || PLATFORM_LINUX) && !WITH_EDITOR
#if PLATFORM_WINDOWS
#include "Windows/WindowsHWrapper.h"
#include "ACEWindowsExitGuard.h"
#else
#include "ACELinuxExitGuard.h"
#endif
#include <atomic>
namespace
{
    std::atomic<bool> ExitStarted{false};
    void MarkExit() { ExitStarted.store(true, std::memory_order_relaxed); }
    bool IsStopping() { return ExitStarted.load(std::memory_order_relaxed); }
}
#endif

void FACUnrealModule::StartupModule()
{
#if (PLATFORM_WINDOWS || PLATFORM_LINUX) && !WITH_EDITOR
    // Independent of frame ticks and window focus. Covers Quit/update teardown
    // and fatal-error handling, without killing slow or minimized gameplay.
    // Windows broadcasts this as soon as Quit/window-close/update requests
    // exit, before the main loop and render teardown can hang. PreExit alone
    // is too late for a stall before engine cleanup begins.
    FCoreDelegates::GetApplicationWillTerminateDelegate().AddStatic(MarkExit);
    FCoreDelegates::OnEnginePreExit.AddStatic(MarkExit);
    FCoreDelegates::OnPreExit.AddStatic(MarkExit);
    FCoreDelegates::OnHandleSystemError.AddStatic(MarkExit);
    FCoreDelegates::OnShutdownAfterError.AddStatic(MarkExit);
#if PLATFORM_WINDOWS
    const bool Started = ACEWindowsExitGuard::Start(IsStopping);
#else
    const bool Started = ACELinuxExitGuard::Start(IsStopping);
#endif
    if (!Started)
        UE_LOG(LogTemp, Warning, TEXT("AC:Unreal could not start the shutdown guard"));
#endif
}

IMPLEMENT_PRIMARY_GAME_MODULE(FACUnrealModule, ACUnreal, "ACUnreal");
