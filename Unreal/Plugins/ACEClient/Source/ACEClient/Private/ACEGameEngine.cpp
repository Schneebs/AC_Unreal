#include "ACEGameEngine.h"
#include "ACEClientBuild.h"
#include "ACEClientSubsystem.h"
#include "ACEPlayerController.h"
#if PLATFORM_WINDOWS
#include "Mods/ACEPluginSubsystem.h"
#endif
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "Misc/App.h"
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

float ACEFrontendFrameRate::GetLimit(const UEngine& Engine,float GameplayLimit,bool Editor)
{
    // A stereo headset already has compositor pacing. Never force its tracking
    // and presentation loop down to the desktop menu rate.
    if(IsRunningDedicatedServer()||IsRunningCommandlet()||!FApp::CanEverRender()||Engine.IsStereoscopic3D())return GameplayLimit;
    bool HasPlayWorld=false;
    float MenuCap=0.f;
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
#if PLATFORM_WINDOWS
        if(Client&&(InGame||Client->GetSessionState()==EACESessionState::CharacterSelect))
            if(const auto* Plugins=GI->GetSubsystem<UACEPluginSubsystem>())
                if(const int32 Limit=Plugins->GetMagFrameCap(InGame,FApp::HasFocus());Limit>0)
                {
                    if(InGame)return GameplayLimit>0?FMath::Min(GameplayLimit,float(Limit)):float(Limit);
                    MenuCap=MenuCap>0?FMath::Min(MenuCap,float(Limit)):float(Limit);
                }
#endif
        if(InGame)return GameplayLimit;
    }
    if(Editor&&!HasPlayWorld)return GameplayLimit;
    // Covers startup before a world/controller exists, connection/error screens,
    // character creation/selection, loading, and the return to login after logout.
    if(MenuCap<=0)MenuCap=30.f;
    return GameplayLimit>0?FMath::Min(GameplayLimit,MenuCap):MenuCap;
}

void UACEGameEngine::Init(IEngineLoop* InEngineLoop)
{
    Super::Init(InEngineLoop);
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
