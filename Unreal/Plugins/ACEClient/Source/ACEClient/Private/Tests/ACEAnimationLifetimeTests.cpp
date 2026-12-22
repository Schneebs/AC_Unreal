#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "Dat/ACEDatMotionPlayer.h"
#include "HAL/PlatformTime.h"
#include "HAL/IConsoleManager.h"
#include "Misc/ScopeExit.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEAnimationLifetimeTest, "ACE.RetailParity.AnimationLifetime",
 EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)

bool FACEAnimationLifetimeTest::RunTest(const FString&)
{
 // Distinct frames and hooks make a wrong wrap, interpolation or repeated event
 // observable without depending on a particular installed DAT revision.
 FACEDatMotionPlayer Player(nullptr);
 FACEDatAnimation Animation; Animation.Id=0x0300ffff; Animation.NumFrames=8; Animation.NumParts=1;
 for(int32 I=0; I<8; ++I)
 {
  auto& Frame=Animation.PartFrames.AddDefaulted_GetRef();
  Frame.PartFrames.Add(FTransform3f(FQuat4f(FVector3f::UpVector,I*.2f),FVector3f(I*.1f,0,0)));
  auto& Hook=Frame.Hooks.AddDefaulted_GetRef(); Hook.Id=I; Hook.Direction=EACEAnimationHookDirection::Both;
 }
 Player.AnimCache.Add(Animation.Id,MoveTemp(Animation));
 FACEDatAnimData Clip; Clip.AnimId=0x0300ffff; Clip.LowFrame=2; Clip.HighFrame=5;
 TArray<FTransform> Initial,Later; TArray<FACEDatAnimationHook> InitialHooks,LaterHooks; int32 Count=0;
 {
  auto* Reuse=IConsoleManager::Get().FindConsoleVariable(TEXT("ace.Animation.ConvertedKeyframes"));
  if(!TestNotNull(TEXT("Keyframe reuse switch"),Reuse))return false;
  const int32 Saved=Reuse->GetInt();
  ON_SCOPE_EXIT { Reuse->SetWithCurrentPriority(Saved); };
  Clip.Framerate=4.f;
  for(float Scale : {100.f,50.f,100.f})
  {
   const float Prior=0.f;
   Reuse->SetWithCurrentPriority(0);
   if(!TestTrue(TEXT("Reference pose"),Player.EvaluateAnimData(Clip,.375f,1,Initial,Scale,Count,true,nullptr,&Prior,&InitialHooks)))return false;
   Reuse->SetWithCurrentPriority(1);
   for(int32 Actor=0;Actor<2;++Actor)
   {
    Later.Init(FTransform(FVector(1,2,3)),3);
    const float From=Actor?.374f:0.f;
    if(!TestTrue(TEXT("Shared frames evaluate"),Player.EvaluateAnimData(Clip,.375f,3,Later,Scale,Count,true,nullptr,&From,&LaterHooks)))return false;
    TestEqual(TEXT("Single authored part"),Count,1);
    TestTrue(TEXT("Scale and interpolation match uncached pose"),Later[0].Equals(Initial[0],1.e-7));
    TestTrue(TEXT("Unused slots return to identity"),Later[1].Equals(FTransform::Identity) && Later[2].Equals(FTransform::Identity));
    TestEqual(TEXT("Shared poses keep separate hook histories"),LaterHooks.Num(),Actor?0:InitialHooks.Num());
   }
  }
 }
 for(float Rate : {4.f,-4.f})
 {
  Clip.Framerate=Rate;
  for(float Phase : {0.f,.125f,.375f,.75f,.875f})
  {
   const float Previous=Phase-.25f;
   TestTrue(TEXT("Short looping pose evaluates"),Player.EvaluateAnimData(Clip,Phase,1,Initial,100,Count,true,nullptr,&Previous,&InitialHooks));
   for(float Age : {3600.f,28800.f,86400.f})
   {
    const float Time=Age+Phase, Before=Time-.25f;
    TestTrue(TEXT("Long-lived looping pose evaluates"),Player.EvaluateAnimData(Clip,Time,1,Later,100,Count,true,nullptr,&Before,&LaterHooks));
    TestTrue(TEXT("One, eight and 24 hours preserve forward/reverse pose phase"),Later[0].Equals(Initial[0],.00001));
    TestEqual(TEXT("Aged motion emits only newly crossed hooks"),LaterHooks.Num(),InitialHooks.Num());
    for(int32 I=0; I<FMath::Min(LaterHooks.Num(),InitialHooks.Num()); ++I)
     TestEqual(TEXT("Hook identity and order survive cycle wrap"),LaterHooks[I].Id,InitialHooks[I].Id);
   }
  }
  const float Previous=0;
  Player.EvaluateAnimData(Clip,86400.375f,1,Later,100,Count,true,nullptr,&Previous,&LaterHooks);
  TestEqual(TEXT("A long hitch visits at most the most recent cycle of hook edges"),LaterHooks.Num(),4);
  TSet<uint32> Seen; for(const auto& Hook:LaterHooks)Seen.Add(Hook.Id);
  TestEqual(TEXT("A long hitch does not replay duplicate hooks"),Seen.Num(),4);
  bool Finished=false;
  Player.EvaluateAnimData(Clip,1.f,1,Initial,100,Count,false,&Finished);
  Player.EvaluateAnimData(Clip,86400.f,1,Later,100,Count,false,&Finished);
  TestTrue(TEXT("One-shot links still finish and hold their forward/reverse endpoint"),Finished && Later[0].Equals(Initial[0],.00001));
 }
 Clip.Framerate=0;
 Player.EvaluateAnimData(Clip,0,1,Initial,100,Count,true,nullptr,nullptr,&InitialHooks);
 TestTrue(TEXT("Zero-rate pose does not replay its first frame's effect hooks"),InitialHooks.IsEmpty());
 Player.EvaluateAnimData(Clip,86400,1,Later,100,Count);
 TestTrue(TEXT("Zero-rate held pose is unchanged"),Later[0].Equals(Initial[0],.00001));
 // Sequence boundaries switch authored frames, not crossfade unrelated part
 // poses. Keep the final frame until the exact boundary (no early .999 wrap).
 Clip.Framerate=4;
 Player.EvaluateAnimData(Clip,.9999f,1,Initial,100,Count);
 Player.EvaluateAnimData(Clip,.75f,1,Later,100,Count);
 TestTrue(TEXT("Last fractional frame retains the final authored pose"),Initial[0].Equals(Later[0],.00001));
 Player.EvaluateAnimData(Clip,1.f,1,Initial,100,Count);
 Player.EvaluateAnimData(Clip,0.f,1,Later,100,Count);
 TestTrue(TEXT("Exact cycle boundary switches to the first authored pose"),Initial[0].Equals(Later[0],.00001));

 // Item state links run once, then continue in a separately authored cycle.
 // Hook IDs distinguish transition sounds/effects from repeating cycle hooks.
 Player.bReady=true;
 Player.MotionTable->DefaultStyle=0x8000003d;
 FACEDatMotionData Link,Cycle;
 Clip.LowFrame=0; Clip.HighFrame=3; Clip.Framerate=4; Link.Anims.Add(Clip);
 Clip.LowFrame=4; Clip.HighFrame=7; Cycle.Anims.Add(Clip);
 Player.MotionTable->Links.FindOrAdd(0x003d000c).Add(0x4000000b,Link);
 Player.MotionTable->Cycles.Add(0x003d000b,Cycle);
 bool TransitionFinished=false;
 float Before=.5f;
 Player.EvaluateStateMotion(0x4000000c,0x4000000b,1.125f,false,1,Later,100,Count,TransitionFinished,&Before,&LaterHooks);
 TestTrue(TEXT("State enters its cycle after one link duration"),TransitionFinished);
 TestEqual(TEXT("A boundary tick includes remaining link and first cycle hooks"),LaterHooks.Num(),2);
 if(LaterHooks.Num()==2)
 {
  TestEqual(TEXT("Final link hook retains ordering"),LaterHooks[0].Id,3u);
  TestEqual(TEXT("Cycle starts with its own hook"),LaterHooks[1].Id,4u);
 }
 Before=1.125f;
 Player.EvaluateStateMotion(0x4000000c,0x4000000b,1.5f,false,1,Later,100,Count,TransitionFinished,&Before,&LaterHooks);
 TestEqual(TEXT("Subsequent tick only dispatches cycle hooks"),LaterHooks.Num(),2);
 for(const auto& Hook:LaterHooks) TestTrue(TEXT("Activation effects are not replayed"),Hook.Id>=4);
 Before=1.75f;
 Player.EvaluateStateMotion(0x4000000c,0x4000000b,2.f,false,1,Later,100,Count,TransitionFinished,&Before,&LaterHooks);
 TestTrue(TEXT("Cycle hooks repeat at the authored boundary"),LaterHooks.Num()==1 && LaterHooks[0].Id==4);
 Before=0;
 Player.EvaluateStateMotion(0x4000000c,0x4000000b,.25f,true,1,Later,100,Count,TransitionFinished,&Before,&LaterHooks);
 TestTrue(TEXT("Already active item skips historical transition hooks"),LaterHooks.Num()==1 && LaterHooks[0].Id==5);
 Player.MotionTable->Cycles.Reset();
 Player.EvaluateStateMotion(0x4000000c,0x4000000b,.25f,true,1,Later,100,Count,TransitionFinished,&Before,&LaterHooks);
 TestTrue(TEXT("Missing cycle holds link endpoint without replaying hooks"),LaterHooks.IsEmpty());

 // Isolate only the old/new frame reduction. These are CPU microbenchmarks,
 // not total frame time or a native-headset FPS measurement; no timing asserts.
 volatile float Checksum=0;
 constexpr int32 Samples=2048;
 for(float Age : {60.f,3600.f,28800.f})
 {
  double Ms[2]{};
  for(int32 Variant=0; Variant<2; ++Variant)
  {
   const double Start=FPlatformTime::Seconds();
   for(int32 I=0; I<Samples; ++I)
   {
    float Frame=2+(Age+float(I%8)*.125f)*4;
    if(Variant==0) { while(Frame>5.999f) Frame-=4; }
    else Frame=2+FMath::Fmod(Frame-2,4.f);
    Checksum=Checksum+Frame;
   }
   Ms[Variant]=(FPlatformTime::Seconds()-Start)*1000;
  }
  AddInfo(FString::Printf(TEXT("Frame reduction: age=%.0fs, %d samples, old=%.3fms, bounded=%.3fms"),Age,Samples,Ms[0],Ms[1]));
 }
 TestTrue(TEXT("Timing work produced finite frames"),FMath::IsFinite(float(Checksum)));
 return true;
}
#endif
