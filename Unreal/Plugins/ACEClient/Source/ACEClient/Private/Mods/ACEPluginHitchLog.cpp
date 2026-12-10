#include "Mods/ACEPluginHitchLog.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformTime.h"
#include "Misc/CommandLine.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"
#include "Misc/Parse.h"
#include "UObject/UObjectGlobals.h"

DEFINE_LOG_CATEGORY_STATIC(LogACEPluginHitch, Log, All);

namespace ACEPluginHitch
{
namespace
{
    TAutoConsoleVariable<int32> CVarLevel(TEXT("ace.PluginHitchLog"), 1,
        TEXT("Plugin hitch log: 0 off, 1 slow companion steps and slow frames, 2 every companion step."));
    TAutoConsoleVariable<float> CVarStepMs(TEXT("ace.PluginStepHitchMs"), 8.f,
        TEXT("A companion plugin step slower than this (ms) logs its section breakdown."));
    TAutoConsoleVariable<float> CVarFrameMs(TEXT("ace.PluginFrameHitchMs"), 50.f,
        TEXT("A frame slower than this (ms) logs the plugin work of the frames before it."));

    uint32 GCs = 0;
    bool bHooked = false;
    void Hook()
    {
        if (bHooked) return;
        bHooked = true;
        FCoreUObjectDelegates::GetPreGarbageCollectDelegate().AddLambda([]() { ++GCs; });
        int32 FromCommandLine = 0;
        if (FParse::Value(FCommandLine::Get(), TEXT("PluginHitchLog="), FromCommandLine)) CVarLevel->Set(FromCommandLine, ECVF_SetByCommandline);
    }

    struct FFrameRecord { uint64 Frame = 0; double Start = 0; TArray<FString> Lines; };
    FFrameRecord Frames[4];
    int32 FrameIndex = 0;
    uint32 FrameStartGCs = 0;
}

FTrace& Current() { static FTrace Trace; return Trace; }
int32 Level() { Hook(); return CVarLevel.GetValueOnGameThread(); }
double StepThresholdMs() { return CVarStepMs.GetValueOnGameThread(); }
uint32 GCCount() { Hook(); return GCs; }

void FTrace::Begin(const TCHAR* First)
{
    Segments.Reset();
    bActive = true;
    StepStart = SegmentStart = FPlatformTime::Seconds();
    Segment = First;
}

void FTrace::Mark(const TCHAR* Label)
{
    const double Now = FPlatformTime::Seconds();
    const double Ms = (Now - SegmentStart) * 1000.0;
    if (Segment)
    {
        bool bFound = false;
        for (auto& Entry : Segments)
            if (Entry.Key == Segment || FCString::Strcmp(Entry.Key, Segment) == 0) { Entry.Value += Ms; bFound = true; break; }
        if (!bFound) Segments.Emplace(Segment, Ms);
    }
    Segment = Label;
    SegmentStart = Now;
}

double FTrace::End()
{
    if (!bActive) return 0;
    Mark(nullptr);
    bActive = false;
    return (FPlatformTime::Seconds() - StepStart) * 1000.0;
}

FString FTrace::Describe(double MinMs, int32 MaxEntries) const
{
    TArray<TPair<const TCHAR*, double>> Sorted(Segments.GetData(), Segments.Num());
    Sorted.Sort([](const auto& A, const auto& B) { return A.Value > B.Value; });
    FString Out;
    int32 Shown = 0;
    double Rest = 0;
    for (const auto& Entry : Sorted)
    {
        if (Entry.Value >= MinMs && Shown < MaxEntries) { Out += FString::Printf(TEXT("%s%s=%.2f"), Out.IsEmpty() ? TEXT("") : TEXT(" "), Entry.Key, Entry.Value); ++Shown; }
        else Rest += Entry.Value;
    }
    if (Rest > 0) Out += FString::Printf(TEXT(" (other=%.2f)"), Rest);
    return Out;
}

FScope::FScope(const TCHAR* Label)
{
    auto& Trace = Current();
    if (!Trace.bActive) return;
    Saved = Trace.Segment;
    Trace.Mark(Label);
#if CPUPROFILERTRACE_ENABLED
    // Scopes also show as events on Unreal Insights' game-thread timeline (when CPU tracing is on). Only scopes:
    // they nest like the engine's own trace scopes, while flat marks would close whichever event is innermost.
    if (UE_TRACE_CHANNELEXPR_IS_ENABLED(CpuChannel)) { FCpuProfilerTrace::OutputBeginDynamicEvent(Label); bTraced = true; }
#endif
}

FScope::~FScope()
{
#if CPUPROFILERTRACE_ENABLED
    if (bTraced) FCpuProfilerTrace::OutputEndEvent();
#endif
    auto& Trace = Current();
    if (Trace.bActive && Saved) Trace.Mark(Saved);
}

void FrameBegin(float DeltaSeconds)
{
    if (Level() <= 0) return;
    const double Ms = DeltaSeconds * 1000.0;
    const uint32 FrameGCs = GCs - FrameStartGCs;
    if (Ms >= CVarFrameMs.GetValueOnGameThread())
    {
        // The delta measured now covers the frame that just ended, so its record (and the two before it) are the
        // plugin work that could have caused it.
        FString Recent;
        for (int32 Back = 2; Back >= 0; --Back)
        {
            const auto& Record = Frames[(FrameIndex - Back + 4) % 4];
            if (Record.Frame == 0) continue;
            Recent += FString::Printf(TEXT("\n    frame %llu:%s"), Record.Frame, Record.Lines.IsEmpty() ? TEXT(" no plugin step") : TEXT(""));
            for (const auto& Line : Record.Lines) Recent += TEXT("\n      ") + Line;
        }
        UE_LOG(LogACEPluginHitch, Warning, TEXT("Slow frame %.1f ms (UObject GC during it: %s). Plugin work in the frames before:%s"),
            Ms, FrameGCs ? TEXT("yes") : TEXT("no"), *Recent);
    }
    FrameIndex = (FrameIndex + 1) % 4;
    auto& Record = Frames[FrameIndex];
    Record.Frame = GFrameCounter;
    Record.Start = FPlatformTime::Seconds();
    Record.Lines.Reset();
    FrameStartGCs = GCs;
}

void FrameNote(const FString& Line)
{
    auto& Record = Frames[FrameIndex];
    if (Record.Lines.Num() < 8) Record.Lines.Add(Line);
}
}
