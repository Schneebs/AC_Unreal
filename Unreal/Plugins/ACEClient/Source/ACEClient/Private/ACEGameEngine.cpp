#include "ACEGameEngine.h"
#include "ACEClientBuild.h"
#include "ACEClientSubsystem.h"
#include "ACEPlayerController.h"
#include "Mods/ACEPluginSubsystem.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "Misc/App.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "HAL/IConsoleManager.h"
#include "UObject/GarbageCollectionGlobals.h"
#include "Widgets/SWindow.h"

bool ACEBackgroundActivity::HasClientWorld(const UEngine& Engine)
{
    for(const FWorldContext& Context:Engine.GetWorldContexts())
    {
        if(Context.WorldType!=EWorldType::Game&&Context.WorldType!=EWorldType::PIE)continue;
        const auto* World=Context.World();
        const auto* GI=World?World->GetGameInstance():nullptr;
        if(GI&&GI->GetSubsystem<UACEClientSubsystem>())return true;
    }
    return false;
}

bool ACEBackgroundActivity::IsWorldViewHidden(const UWorld* World)
{
    const auto* GI=World?World->GetGameInstance():nullptr;
    const auto* Plugins=GI&&GI->GetWorld()==World?GI->GetSubsystem<UACEPluginSubsystem>():nullptr;
    return Plugins&&Plugins->IsWorldViewHidden();
}

float ACEFrontendFrameRate::GetLimit(const UEngine& Engine,float GameplayLimit,bool Editor)
{
    // A stereo headset already has compositor pacing. Never force its tracking
    // and presentation loop down to the desktop menu rate.
    if(IsRunningDedicatedServer()||IsRunningCommandlet()||!FApp::CanEverRender()||Engine.IsStereoscopic3D())return GameplayLimit;
    bool HasPlayWorld=false;
    float MenuCap=0.f;
    float GameCap=0.f;
    for(const FWorldContext& Context:Engine.GetWorldContexts())
    {
        if(Context.WorldType!=EWorldType::Game&&Context.WorldType!=EWorldType::PIE)continue;
        HasPlayWorld=true;
        const auto* World=Context.World();
        const auto* PC=World?Cast<AACEPlayerController>(World->GetFirstPlayerController()):nullptr;
        const auto* GI=World?World->GetGameInstance():nullptr;
        const auto* Client=GI?GI->GetSubsystem<UACEClientSubsystem>():nullptr;
        // In multi-PIE, a live game must not inherit another window's menu cap.
        if(PC&&PC->IsVRActive())return GameplayLimit;
        const bool InGame=PC&&Client&&Client->GetSessionState()==EACESessionState::InWorld&&!PC->IsWorldTransitionActive();
        const auto* Plugins=GI?GI->GetSubsystem<UACEPluginSubsystem>():nullptr;
        float WorldCap=InGame&&Plugins&&Plugins->IsWorldViewHidden()?20.f:0.f;
#if PLATFORM_WINDOWS
        if(Client&&Plugins&&(InGame||Client->GetSessionState()==EACESessionState::CharacterSelect))
        {
            if(const int32 Limit=Plugins->GetMagFrameCap(InGame,FApp::HasFocus());Limit>0)
            {
                if(InGame)WorldCap=WorldCap>0?FMath::Min(WorldCap,float(Limit)):float(Limit);
                else MenuCap=MenuCap>0?FMath::Min(MenuCap,float(Limit)):float(Limit);
            }
        }
#endif
        if(InGame)
        {
            if(WorldCap<=0)return GameplayLimit;
            GameCap=FMath::Max(GameCap,WorldCap);
        }
    }
    if(Editor&&!HasPlayWorld)return GameplayLimit;
    // Covers startup before a world/controller exists, connection/error screens,
    // character creation/selection, loading, and the return to login after logout.
    if(GameCap>0)MenuCap=GameCap;
    else if(MenuCap<=0)MenuCap=30.f;
    return GameplayLimit>0?FMath::Min(GameplayLimit,MenuCap):MenuCap;
}

void UACEGameEngine::Init(IEngineLoop* InEngineLoop)
{
    Super::Init(InEngineLoop);
#if WITH_EDITOR
    // UnrealEditor -game loads the uncooked editor scripting plugin. Its
    // pre-GC hook runs a full Python collection outside UE's time slice.
    // Set only the default before OnPostEngineInit. The plugin still honors
    // explicit user preferences and -EnablePython. Leave authoring and
    // Python-driven preview jobs alone.
    if (IsRunningGame() && !GIsEditor && !IsRunningCommandlet() && !IsRunningDedicatedServer())
    {
        const TCHAR* Args = FCommandLine::Get();
        FString Commands;
        FParse::Value(Args, TEXT("ExecCmds="), Commands, false);
        auto* Python = IConsoleManager::Get().FindConsoleVariable(TEXT("Engine.Python.IsEnabledByDefault"));
        if (Python && (Python->GetFlags() & ECVF_SetByMask) == ECVF_SetByConstructor
            && !FParse::Param(Args, TEXT("EnablePython")) && !FParse::Param(Args, TEXT("ForceEnablePython"))
            && !FCString::Stristr(Args, TEXT("-ExecutePythonScript="))
            && !Commands.Contains(TEXT("py ")) && !Commands.Contains(TEXT("python ")))
        {
            Python->Set(0, ECVF_SetByGameSetting);
        }
    }
#endif
#if PLATFORM_WINDOWS && UE_BUILD_DEVELOPMENT && !WITH_EDITOR
    // We distribute a Development game. UE normally walks the permanent
    // startup objects again for diagnostics on every collection in this
    // configuration. Use the Test build cadence (verify on full purges)
    // without changing reachability, cluster membership or purge frequency.
    if (IsRunningGame() && !IsRunningCommandlet() && !IsRunningDedicatedServer()
        && !FPlatformMisc::IsDebuggerPresent() && !GIsAutomationTesting)
    {
        auto& Console = IConsoleManager::Get();
        auto* Verify = Console.FindConsoleVariable(TEXT("gc.VerifyAssumptions"));
        auto* FullPurge = Console.FindConsoleVariable(TEXT("gc.VerifyAssumptionsOnFullPurge"));
        const TCHAR* Args = FCommandLine::Get();
        if (Verify && FullPurge && FullPurge->GetBool()
            && (Verify->GetFlags() & ECVF_SetByMask) == ECVF_SetByConstructor
            && !FParse::Param(Args, TEXT("VerifyGC")) && !FCString::Stristr(Args, TEXT("Automation Run")))
        {
            Verify->Set(0, ECVF_SetByGameSetting);
        }
        if (Verify && FullPurge)
            UE_LOG(LogTemp, Display, TEXT("ACE: GC verification every collection=%d full purge=%d"),
                Verify->GetInt(), FullPurge->GetInt());
    }
#endif
#if PLATFORM_WINDOWS && UE_WITH_GC_BARRIER
    // Request time slicing during normal desktop collections. Keep
    // the engine's collection frequency and full purges during teardown.
    // Only supply defaults when the platform and user haven't set a policy.
    if (IsRunningGame() && !IsRunningCommandlet() && !IsRunningDedicatedServer())
    {
        auto& Console = IConsoleManager::Get();
        auto* Enabled = Console.FindConsoleVariable(TEXT("gc.AllowIncrementalReachability"));
        auto* Budget = Console.FindConsoleVariable(TEXT("gc.IncrementalReachabilityTimeLimit"));
        if (Enabled && Budget && (Enabled->GetFlags() & ECVF_SetByMask) == ECVF_SetByConstructor)
        {
            if ((Budget->GetFlags() & ECVF_SetByMask) == ECVF_SetByConstructor)
                Budget->Set(0.0015f, ECVF_SetByGameSetting);
            Enabled->Set(1, ECVF_SetByGameSetting);
        }
        if (Enabled && Budget)
            UE_LOG(LogTemp, Display, TEXT("ACE: incremental reachability=%d budget=%.2f ms"),
                Enabled->GetInt(), 1000.f * Budget->GetFloat());
#if WITH_EDITOR
        // Uncooked -game has no permanent pool. Its initial batch contains
        // ~52k roots, processed before the first time check. In this preview
        // the single-threaded collector finishes that batch sooner. Cooked
        // dungeons have only a few dozen roots and benefit from parallel GC.
        auto* Parallel = Console.FindConsoleVariable(TEXT("gc.AllowParallelGC"));
        if (!GIsEditor && Enabled && Enabled->GetBool() && Parallel && Parallel->GetBool()
            && !IsIncrementalReachabilityAnalysisPending())
        {
            const auto Source = Parallel->GetFlags() & ECVF_SetByMask;
            if (Source == ECVF_SetByConstructor || Source == ECVF_SetByProjectSetting)
                Parallel->Set(0, ECVF_SetByProjectSetting);
        }
#endif
    }
#endif
    // The remote server never pauses when this desktop window loses focus.
    bPauseOnLossOfFocus=false;
    // Strip Unreal's development/RHI suffix before the login world starts.
    if(const auto Window=GameViewportWindow.Pin())
        Window->SetTitle(FText::FromString(ACEClientBuild::ProductName()));
}

float UACEGameEngine::GetMaxTickRate(float DeltaTime,bool bAllowFrameRateSmoothing) const
{
    return ACEFrontendFrameRate::GetLimit(*this,Super::GetMaxTickRate(DeltaTime,bAllowFrameRateSmoothing),false);
}
