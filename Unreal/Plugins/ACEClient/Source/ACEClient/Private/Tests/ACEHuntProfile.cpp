#if WITH_DEV_AUTOMATION_TESTS && PLATFORM_WINDOWS
#include "Tests/ACEHuntProfile.h"
#include "ACEClientSubsystem.h"
#include "ACEFrameDiagnostics.h"
#include "ACEPlayerController.h"
#include "ACEProfiling.h"
#include "ACESession.h"
#include "Mods/ACEPluginSubsystem.h"
#include "Containers/Ticker.h"
#include "DynamicRHI.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "Misc/App.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/CoreDelegates.h"
#include "Framework/Application/SlateApplication.h"
#include "Tasks/Task.h"
#include "ProceduralMeshComponent.h"
#include "RenderTimer.h"
#include "RHI.h"
#include "UObject/UObjectIterator.h"
#include "UObject/GarbageCollection.h"
#include "Windows/WindowsHWrapper.h"

FACEHuntHostTiming* FACEHuntHostTiming::Active=nullptr;
namespace ACEProfiling { const FFrameCosts* HuntFrameCosts(); }

namespace ACEHuntProfile
{
    // Alternate in one session. Compare only steady frames with the same
    // camera settings and the same Decal DLLs. Never send game commands.
    constexpr int32 Schedule[]={0,1,1,0, 1,0,0,1};
    constexpr int32 Blocks=24;
    constexpr double Seconds=7.;
    static TWeakPtr<struct FRun> Current;

    // Sample CPU counters only at the edges of the measurement window.
    // The Windows kernel counter includes idle time. Process time includes
    // all client threads but excludes the separate Decal host processes.
    struct FCpuSample
    {
        uint64 Total=0, Idle=0, Process=0;

        static FCpuSample Read()
        {
            FILETIME IdleTime, Kernel, User, Created, Exited, AppKernel, AppUser;
            if (!::GetSystemTimes(&IdleTime, &Kernel, &User) ||
                !::GetProcessTimes(::GetCurrentProcess(), &Created, &Exited, &AppKernel, &AppUser))
                return {};
            auto Ticks=[](FILETIME Time)
            {
                return (uint64(Time.dwHighDateTime)<<32) | Time.dwLowDateTime;
            };
            return {Ticks(Kernel)+Ticks(User), Ticks(IdleTime), Ticks(AppKernel)+Ticks(AppUser)};
        }
    };

    struct FPhases
    {
        double Begin=0,WorldStart=0,WorldEnd=0,SlateStart=0,SlateEnd=0;
        uint64 ThreadCycles=0;
    };

    struct FSample
    {
        uint32 Cell;
        float X,Y,Yaw;
        bool Focused,Loot,Moving;
        uint32 GPU,Game,Render,RHI,Draws,Primitives;
        double Wall;
        ACEProfiling::FFrameCosts Costs;
        FPhases Times;
    };
    struct FRun
    {
        TWeakObjectPtr<UWorld> World;
        uint32 Landblock=0;
        int32 Player=0, Block=-1;
        double Since=0, NextStatus=0, Last=0, Ready=0;
        bool Stopped=false, Fixed=false, Lighting=false;
        UE::Tasks::FTask LastWrite;
        FPhases Phase;
        FDelegateHandle Begin,StartWorld,EndWorld,StartSlate,EndSlate;
        void WatchPhases()
        {
            Begin=FCoreDelegates::OnBeginFrame.AddLambda([this](){ Phase.Begin=FPlatformTime::Seconds(); });
            StartWorld=FWorldDelegates::OnWorldTickStart.AddLambda([this](UWorld* W,ELevelTick,float){
                if(W==World.Get()) Phase.WorldStart=FPlatformTime::Seconds();
            });
            EndWorld=FWorldDelegates::OnWorldTickEnd.AddLambda([this](UWorld* W,ELevelTick,float){
                if(W==World.Get()) Phase.WorldEnd=FPlatformTime::Seconds();
            });
            if(FSlateApplication::IsInitialized())
            {
                StartSlate=FSlateApplication::Get().OnPreTick().AddLambda([this](float){ Phase.SlateStart=FPlatformTime::Seconds(); });
                EndSlate=FSlateApplication::Get().OnPostTick().AddLambda([this](float){ Phase.SlateEnd=FPlatformTime::Seconds(); });
            }
        }
        int32 Mode() const { return Fixed ? -1 : Schedule[Block%UE_ARRAY_COUNT(Schedule)]; }
        FString Output;
        TArray<FSample> Frames;
        FCpuSample StartCpu;
        FACEHuntHostTiming Timing;
        IConsoleVariable* Vars[3]={};
        int32 Saved[3]={};

        void Rebuild() const
        {
            if(!World.IsValid()) return;
            for(TObjectIterator<UProceduralMeshComponent> It;It;++It)
                if(It->bShareRigidPartGeometry && It->bPreferCachedDraws && It->GetNumSections()>1
                    && It->IsRegistered() && It->GetWorld()==World.Get()) It->MarkRenderStateDirty();
        }

        ~FRun()
        {
            FCoreDelegates::OnBeginFrame.Remove(Begin);
            FWorldDelegates::OnWorldTickStart.Remove(StartWorld);
            FWorldDelegates::OnWorldTickEnd.Remove(EndWorld);
            if(FSlateApplication::IsInitialized())
            {
                FSlateApplication::Get().OnPreTick().Remove(StartSlate);
                FSlateApplication::Get().OnPostTick().Remove(EndSlate);
            }
            if(FACEHuntHostTiming::Active==&Timing) FACEHuntHostTiming::Active=nullptr;
            if(Block<0) return;
            const bool Refresh=!Fixed && !Lighting && Vars[2]->GetInt()!=Saved[2];
            if(!Fixed) for(int32 I=0;I<(Lighting?1:3);++I) Vars[I]->SetWithCurrentPriority(Saved[I]);
            if(Refresh && !IsEngineExitRequested()) Rebuild();
            UE_LOG(LogTemp,Display,TEXT("HuntProfile finished, settings restored. Complete blocks=%d"),Block);
        }

        static void WriteRows(const TArray<FSample>& Samples, const FString& Path, int32 Index, int32 Setting)
        {
            FString Rows;
            Rows.Reserve(Samples.Num()*340);
            using namespace ACEProfiling;
            static_assert(uint8(EScope::Count)==22,"Update the hunt CSV column names for new CPU scopes");
            for(const FSample& S:Samples)
            {
                Rows.Appendf(TEXT("%d,%d,%08X,%.1f,%.1f,%.1f,%d,%d,%d,%.4f,%.4f,%.4f,%.4f,%.4f,%u,%u"),
                    Index, Setting, S.Cell,S.X,S.Y,S.Yaw,S.Focused,S.Loot,S.Moving,
                    S.Wall,FPlatformTime::ToMilliseconds(S.Game),FPlatformTime::ToMilliseconds(S.Render),
                    FPlatformTime::ToMilliseconds(S.RHI),FPlatformTime::ToMilliseconds(S.GPU),S.Draws,S.Primitives);
                for(uint64 Value:S.Costs.Cycles) Rows.Appendf(TEXT(",%.4f"),FPlatformTime::ToMilliseconds64(Value));
                const auto& T=S.Times;
                Rows.Appendf(TEXT(",%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%llu\n"),
                    T.Begin,T.WorldStart,T.WorldEnd,T.SlateStart,T.SlateEnd,S.Wall-T.SlateEnd,T.ThreadCycles);
            }
            // A live reader may briefly deny write sharing. Retry only the
            // open, never an append that could already have written bytes.
            TUniquePtr<FArchive> Out;
            for (int32 Attempt=0; Attempt<5 && !Out; ++Attempt)
            {
                if (Attempt) FPlatformProcess::SleepNoStats(0.02f);
                Out.Reset(IFileManager::Get().CreateFileWriter(*Path,FILEWRITE_Append|FILEWRITE_AllowRead));
            }
            if (Out)
            {
                FTCHARToUTF8 Encoded(*Rows);
                Out->Serialize((void*)Encoded.Get(),Encoded.Length());
            }
            if (!Out || !Out->Close() || Out->IsError())
            {
                UE_LOG(LogTemp,Error,TEXT("HuntProfile could not write block %d to %s"),Index,*Path);
            }
        }

        bool Save()
        {
            if(Frames.IsEmpty()) return false;
            const FCpuSample EndCpu=FCpuSample::Read();
            double Wall=0, Draws=0, GPU=0;
            int32 GPUFrames=0;
            for(const FSample& S:Frames)
            {
                Wall+=S.Wall; Draws+=S.Draws;
                if(S.GPU){ GPU+=FPlatformTime::ToMilliseconds(S.GPU); ++GPUFrames; }
            }
            if(StartCpu.Total && EndCpu.Total>StartCpu.Total && EndCpu.Idle>=StartCpu.Idle && EndCpu.Process>=StartCpu.Process)
            {
                const double Total=double(EndCpu.Total-StartCpu.Total);
                UE_LOG(LogTemp,Display,TEXT("HuntProfile CPU block=%d systemPct=%.2f clientPct=%.2f"),
                    Block,100.*(1.-(EndCpu.Idle-StartCpu.Idle)/Total),100.*(EndCpu.Process-StartCpu.Process)/Total);
            }
            UE_LOG(LogTemp,Display,TEXT("HuntProfile block=%d optimized=%d frames=%d fps=%.2f gpu=%.3f draws=%.0f cell=%08X"),
                Block,Mode(),Frames.Num(),1000*Frames.Num()/Wall,GPU/FMath::Max(1,GPUFrames),Draws/Frames.Num(),Frames.Last().Cell);
            for(const auto& Pair:Timing.Hosts)
                UE_LOG(LogTemp,Display,TEXT("HuntProfile bridge block=%d plugin=%s us/frame=%.2f"),
                    Block,*Pair.Value.Name,1000*FPlatformTime::ToMilliseconds64(Pair.Value.Cycles)/Frames.Num());
            for(const auto& Pair:Timing.Detail)
                UE_LOG(LogTemp,Display,TEXT("HuntProfile detail block=%d scope=%s us/frame=%.2f"),
                    Block,*Pair.Key.ToString(),1000*FPlatformTime::ToMilliseconds64(Pair.Value)/Frames.Num());
            // Serialize appends without blocking play or capturing the world.
            TArray<UE::Tasks::FTask,TInlineAllocator<1>> Prerequisites;
            if (LastWrite.IsValid()) Prerequisites.Add(LastWrite);
            LastWrite=UE::Tasks::Launch(UE_SOURCE_LOCATION,
                [Samples=MoveTemp(Frames),Path=Output,Index=Block,Setting=Mode()](){
                    WriteRows(Samples,Path,Index,Setting);
                },Prerequisites,UE::Tasks::ETaskPriority::BackgroundNormal);
            return true;
        }

        bool Tick(float)
        {
            UWorld* W=World.Get();
            auto* GI=W?W->GetGameInstance():nullptr;
            auto* Client=GI?GI->GetSubsystem<UACEClientSubsystem>():nullptr;
            if(Stopped || !Client || IsEngineExitRequested()) return false;
            if(Client->GetSessionState()!=EACESessionState::InWorld || Client->IsInPortalSpace())
            {
                Ready=0;
                return Block<0;
            }
            FACEPosition P=Client->GetPlayerPosition();
            if(auto* PC=Cast<AACEPlayerController>(W->GetFirstPlayerController()))
            {
                FACEPosition Predicted;
                if(PC->TryGetLocallyPredictedPosition(Predicted)) P=Predicted;
            }
            const double Now=FPlatformTime::Seconds();
            // Hosts tick at 20 Hz. A fixed frame window would report a missing
            // host between polls on fast clients, and bias samples toward slow frames.
            const bool Tank=Timing.TankAt>=0 && Now-Timing.TankAt<1.;
            const bool Moving=Tank && Timing.Moving;
            const bool Here=(uint32(P.CellId)>>16)==Landblock;
            if(Block<0)
            {
                if(Now>=NextStatus)
                {
                    UE_LOG(LogTemp,Display,TEXT("HuntProfile waiting cell=%08X tank=%d movement=%d hosts=%d"),P.CellId,Tank,Moving,Timing.Hosts.Num());
                    NextStatus=Now+5;
                }
                if(!Here || !Tank){Ready=0;return true;}
                if(!Ready) Ready=Now;
                if(Now-Ready<10 || !Moving) return true;
                Player=Client->GetPlayerGuid();
                const TCHAR* Names[]={TEXT("ace.Animation.ConvertedKeyframes"),TEXT("ace.Animation.RigidPoseUpdates"),TEXT("ace.Render.RigidDepthBatches")};
                if(!Fixed) for(int32 I=0;I<(Lighting?1:3);++I)
                {
                    Vars[I]=IConsoleManager::Get().FindConsoleVariable(Lighting?TEXT("ace.Particles.LegacyFixtureHalos"):Names[I]);
                    if(!Vars[I]) return false;
                    Saved[I]=Vars[I]->GetInt();
                }
                Output=FPaths::ProjectSavedDir()/TEXT("Performance/Hunt")/(FGuid::NewGuid().ToString()+TEXT(".csv"));
                IFileManager::Get().MakeDirectory(*FPaths::GetPath(Output),true);
                if(!FFileHelper::SaveStringToFile(TEXT("block,on,cell,x,y,yaw,focus,loot,moving,ms,game,render,rhi,gpu,draws,primitives,network,world,terrain,visibility,remote,animation,appearance,effects,hud,sky,skyFog,skyLights,player,plugins,snapshot,lua,dat,effectScripts,particles,lights,upload,decal,beginAt,worldStartAt,worldEndAt,slateStartAt,slateEndAt,tail,threadCycles\n"),*Output,FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM)) return false;
                WatchPhases();
                UE_LOG(LogTemp,Display,TEXT("HuntProfile recording %s"),*Output);
                if(auto* Plugins=GI->GetSubsystem<UACEPluginSubsystem>())
                    UE_LOG(LogTemp,Display,TEXT("HuntProfile MagCaps foreground=%d background=%d"),Plugins->GetMagFrameCap(true,true),Plugins->GetMagFrameCap(true,false));
            }
            else if(!Here || !Tank || Player!=Client->GetPlayerGuid()) return false;

            // UE 5.9 updates GetLastGCTime after each reachability iteration.
            // Report the whole sampling interval, even during settling, so a
            // collection cannot disappear simply by crossing a block boundary.
            if(Block>=0 && GetLastGCTime()>Last)
                UE_LOG(LogTemp,Display,TEXT("HuntProfile gc block=%d frame=%llu intervalMs=%.3f pending=%d sampled=%d"),
                    Block,GFrameCounter,(Now-Last)*1000.,int32(IsIncrementalReachabilityAnalysisPending()),
                    int32(Now-Since>=1. && Now-Since<Seconds));
            if(Block<0 || Now-Since>=Seconds)
            {
                if(Block>=0 && !Save()) return false;
                if(++Block>=(Lighting?2*Blocks:Blocks)) return false;
                if(!Fixed) for(int32 I=0;I<(Lighting?1:3);++I)
                {
                    auto* Var=Vars[I];
                    const int32 Setting=Lighting?1-Mode():Mode();
                    Var->SetWithCurrentPriority(Setting);
                    if(Var->GetInt()!=Setting)
                    {
                        UE_LOG(LogTemp,Error,TEXT("HuntProfile could not apply settings for block %d"),Block);
                        return false;
                    }
                }
                // Rebuild for both paths, even when the previous block used the same mode.
                if(!Fixed && !Lighting) Rebuild();
                if(Lighting) UE_LOG(LogTemp,Display,TEXT("HuntProfile lighting block=%d legacyHalos=%d"),Block,Vars[0]->GetInt());
                Frames.Reset(4096);
                for(const auto& Line:ACEFrameDiagnostics::Describe(W,0))
                    UE_LOG(LogTemp,Display,TEXT("HuntProfile setup %d %s"),Block,*Line);
                Since=Last=FPlatformTime::Seconds();
                return true;
            }
            const double Wall=(Now-Last)*1000;
            ULONG64 ThreadCycles=0;
            QueryThreadCycleTime(GetCurrentThread(),&ThreadCycles);
            auto At=[&](double Time){ return Time>=Last && Time<=Now?(Time-Last)*1000.:-1.; };
            FPhases Times{At(Phase.Begin),At(Phase.WorldStart),At(Phase.WorldEnd),At(Phase.SlateStart),
                At(Phase.SlateEnd),ThreadCycles-Phase.ThreadCycles};
            Phase.ThreadCycles=ThreadCycles;
            Last=Now;
            if(Now-Since<1. || Frames.IsEmpty())
            {
                for(auto& Pair:Timing.Hosts) Pair.Value.Cycles=0;
                for(auto& Pair:Timing.Detail) Pair.Value=0;
                if(Now-Since<1.) return true;
                StartCpu=FCpuSample::Read();
            }
            const auto* Costs=ACEProfiling::HuntFrameCosts();
            ACEProfiling::FFrameCosts Measured = Costs ? *Costs : ACEProfiling::FFrameCosts{};
            // A host ticker registered after this capture can still run later
            // in this frame. Include its work since the previous sample once.
            constexpr auto Decal=uint8(ACEProfiling::EScope::Decal);
            if (LastSampleFrame+1==GFrameCounter)
            {
                if (const auto* Previous=ACEProfiling::LastFrameCosts())
                    if (Previous->Cycles[Decal]>LastDecal)
                        Measured.Cycles[Decal]+=Previous->Cycles[Decal]-LastDecal;
            }
            LastDecal=Costs?Costs->Cycles[Decal]:0;
            LastSampleFrame=GFrameCounter;
            const auto Session=Client->GetSession();
            Frames.Add(FSample{uint32(P.CellId),float(P.Location.X),float(P.Location.Y),float(P.GetAceHeadingDegrees()),
                FApp::HasFocus(),Session && Session->GetOpenExternalContainerGuid()!=0,Moving,
                GDynamicRHI?RHIGetGPUFrameCycles():0u,uint32(GGameThreadTime),uint32(GRenderThreadTime),uint32(GRHIThreadTime),
                uint32(GNumDrawCallsRHI[0]),uint32(GNumPrimitivesDrawnRHI[0]),Wall,Measured,Times});
            return true;
        }
        uint64 LastDecal=0, LastSampleFrame=0;
    };

    static FAutoConsoleCommandWithWorldAndArgs Compare(TEXT("ace.CompareHunt"),
        TEXT("ace.CompareHunt <hex landblock> [fixed|lights]. Seven-second blocks: fixed leaves settings alone (24), lights compares legacy (0) with enhanced (1) (48). Use stop to cancel."),
        FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args,UWorld* World)
        {
            if(auto Active=Current.Pin())
            {
                if(Args.Num()==1 && Args[0]==TEXT("stop")) Active->Stopped=true;
                return;
            }
            const bool Fixed=Args.Num()==2 && Args[1]==TEXT("fixed");
            const bool Lighting=Args.Num()==2 && Args[1]==TEXT("lights");
            if(!World || !World->IsGameWorld() || (!Fixed && !Lighting && Args.Num()!=1) || Args[0].Len()!=4) return;
            for(TCHAR C:Args[0]) if(!FChar::IsHexDigit(C)) return;
            auto Run=MakeShared<FRun>();
            Run->Fixed=Fixed;
            Run->Lighting=Lighting;
            Run->Landblock=FParse::HexNumber(*Args[0]);
            Run->World=World;
            Run->Timing.World=World;
            FACEHuntHostTiming::Active=&Run->Timing;
            Current=Run;
            UE_LOG(LogTemp,Display,TEXT("HuntProfile armed landblock=%04X"),Run->Landblock);
            FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([Run](float Dt){ return Run->Tick(Dt); }));
        }));
}
#endif
