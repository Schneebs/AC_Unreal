#pragma once
#include "CoreMinimal.h"

// Hitch log for companion plugin steps (UtilityBelt runs one every second).
//
// While a step is traced, ACE_PLUGIN_MARK closes the current section and opens a new one, so each piece of the
// snapshot, the Lua call and the output handling gets its own wall time. Sections with the same label add up.
// A step slower than ace.PluginStepHitchMs logs its breakdown at once; a frame slower than ace.PluginFrameHitchMs
// logs the plugin work of the frames before it (Slate layout of a rebuilt panel, or UObject GC, shows up there).
//
// ace.PluginHitchLog: 0 off, 1 log slow steps and frames (default), 2 log every companion step.
namespace ACEPluginHitch
{
    struct FTrace
    {
        bool bActive = false;
        double StepStart = 0, SegmentStart = 0;
        const TCHAR* Segment = nullptr;
        TArray<TPair<const TCHAR*, double>, TInlineAllocator<96>> Segments;
        void Begin(const TCHAR* First);
        void Mark(const TCHAR* Label);
        double End();
        FString Describe(double MinMs, int32 MaxEntries) const;
    };
    FTrace& Current();
    int32 Level();
    double StepThresholdMs();
    // Counts UObject garbage collections, so a step or frame can say whether one ran.
    uint32 GCCount();
    // Called at the start of the plugin subsystem's tick with the previous frame's length.
    void FrameBegin(float DeltaSeconds);
    // Adds a line to this frame's plugin work record.
    void FrameNote(const FString& Line);

    // Restores the caller's section when an instrumented callee returns, so the caller's later work is not billed
    // to the callee's last section.
    struct FScope
    {
        const TCHAR* Saved = nullptr;
        bool bTraced = false;
        explicit FScope(const TCHAR* Label);
        ~FScope();
    };
}

#define ACE_PLUGIN_MARK(Label) do { auto& AcePluginTrace_ = ACEPluginHitch::Current(); if (AcePluginTrace_.bActive) AcePluginTrace_.Mark(TEXT(Label)); } while (0)
#define ACE_PLUGIN_SCOPE(Label) ACEPluginHitch::FScope AcePluginScope_(TEXT(Label))
