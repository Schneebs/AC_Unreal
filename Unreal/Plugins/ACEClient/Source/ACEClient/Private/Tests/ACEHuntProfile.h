#pragma once
#if WITH_DEV_AUTOMATION_TESTS && PLATFORM_WINDOWS
#include "CoreMinimal.h"

// Game thread only. Time spent inside the Unreal bridge excludes the
// external plugin process and Slate's own paint pass.
struct FACEHuntHostTiming
{
    struct FHost { FString Name; uint64 Cycles=0; };
    TMap<uint32,FHost> Hosts;
    TMap<FName,uint64> Detail;
    UWorld* World=nullptr;
    double TankAt=-1.;
    bool Moving=false;
    static FACEHuntHostTiming* Active;
};

struct FACEHuntScope
{
    const TCHAR* Label;
    uint64 Start;
    explicit FACEHuntScope(const TCHAR* InLabel)
        : Label(InLabel), Start(FACEHuntHostTiming::Active ? FPlatformTime::Cycles64() : 0) {}
    ~FACEHuntScope()
    {
        if(Start && FACEHuntHostTiming::Active)
        {
            const uint64 Elapsed=FPlatformTime::Cycles64()-Start;
            FACEHuntHostTiming::Active->Detail.FindOrAdd(FName(Label))+=Elapsed;
        }
    }
};
#define ACE_HUNT_SCOPE(Label) FACEHuntScope UE_JOIN(HuntScope_,__LINE__)(TEXT(#Label))

// No packet payload or character data. Nested events are inclusive, so the
// callback and its outer packet can be correlated by frame without a trace.
struct FACEHuntDispatch
{
    const TCHAR* Label;
    uint32 Code;
    double Start;
    FACEHuntDispatch(const TCHAR* Name, uint32 Id)
        : Label(Name), Code(Id), Start(FACEHuntHostTiming::Active ? FPlatformTime::Seconds() : 0.) {}
    ~FACEHuntDispatch()
    {
        if (!Start) return;
        const double Ms=(FPlatformTime::Seconds()-Start)*1000.;
        if (Ms>=2.)
            UE_LOG(LogTemp,Display,TEXT("HuntProfile slow dispatch frame=%llu scope=%s code=%08X ms=%.3f"),
                GFrameCounter,Label,Code,Ms);
    }
};
#define ACE_HUNT_DISPATCH(Label, Code) FACEHuntDispatch UE_JOIN(HuntDispatch_,__LINE__)(TEXT(#Label),Code)
#else
#define ACE_HUNT_SCOPE(Label)
#define ACE_HUNT_DISPATCH(Label, Code)
#endif
