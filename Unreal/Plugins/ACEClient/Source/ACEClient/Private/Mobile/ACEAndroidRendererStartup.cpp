#if PLATFORM_ANDROID
#include "Android/AndroidApplication.h"
#include "Android/AndroidJNI.h"
#include "Android/AndroidPlatformMisc.h"
#include "Misc/App.h"
#include "Misc/CoreDelegates.h"
#include "Misc/DelayedAutoRegister.h"
#include "Templates/Function.h"

namespace
{
// The phone UPL supplies this method. Quest uses its own rendering lifecycle.
jmethodID GraphicsPhase = nullptr;
int32 StartupBackend = 0;
FDelegateHandle FirstFrame;

void ReportGraphicsPhase(int32 Phase)
{
    if (JNIEnv* Env = FAndroidApplication::GetJavaEnv())
        FJavaWrapper::CallVoidMethod(Env, FJavaWrapper::GameActivityThis, GraphicsPhase, jint(Phase));
}

FDelayedAutoRegisterHelper StartGraphics(EDelayedRegisterRunPhase::PreRHIInit, []
{
    JNIEnv* Env = FAndroidApplication::GetJavaEnv();
    if (!Env || !FJavaWrapper::GameActivityThis) return;
    GraphicsPhase = FJavaWrapper::FindMethod(Env, FJavaWrapper::GameActivityClassID,
        "AndroidThunkJava_ACEGraphicsPhase", "(I)V", true);
    if (!GraphicsPhase) return;
    StartupBackend = FAndroidMisc::ShouldUseVulkan() ? 1 : 2;
    ReportGraphicsPhase(StartupBackend);
});

FDelayedAutoRegisterHelper SelectedGraphics(EDelayedRegisterRunPhase::ShaderTypesReady, []
{
    if (!GraphicsPhase) return;
    // UE can reject Vulkan during initialization and create an OpenGL RHI.
    const int32 ActualBackend = FApp::GetGraphicsRHI() == TEXT("Vulkan") ? 1 : 2;
    if (ActualBackend != StartupBackend) ReportGraphicsPhase(ActualBackend);
});

FDelayedAutoRegisterHelper FinishGraphics(EDelayedRegisterRunPhase::EndOfEngineInit, []
{
    if (!GraphicsPhase) return;
    FirstFrame = FCoreDelegates::OnEndFrame.AddLambda([]
    {
        FCoreDelegates::OnEndFrame.Remove(FirstFrame);
        ReportGraphicsPhase(0);
    });
});
}
#endif
