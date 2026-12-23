#pragma once
#include "CoreMinimal.h"

class UWorld;

/** Limits gameplay hitch reporting; never schedules captures or GPU readbacks. */
struct FACEFrameReportGate
{
 double ReadyAt=0,NextReportAt=0;
 int32 Reports=0;
 bool bReady=false;
 // A large stall can arrive just after an ordinary slow frame, or when a
 // second client has focus. Give these short records an independent limit.
 double StallReadyAt=0, NextStallAt=0;
 int32 Stalls=0;
 bool bTrackingStalls=false;
 bool RecordStall(double Now,double FrameMs,bool bGameplay)
 {
  if(!bGameplay){bTrackingStalls=false;return false;}
  if(!bTrackingStalls){bTrackingStalls=true;StallReadyAt=Now+1;return false;}
  if(!FMath::IsFinite(FrameMs) || FrameMs<250 || Now<StallReadyAt || Now<NextStallAt || Stalls>=20)return false;
  ++Stalls;NextStallAt=Now+0.5;return true;
 }
 bool Update(double Now,double FrameMs,bool bGameplay)
 {
  if(!bGameplay){bReady=false;return false;}
  // Portal/loading frames are excluded by bGameplay. Keep only a short settle
  // period: first-room streaming hitches can happen seconds after arrival.
  if(!bReady){bReady=true;ReadyAt=Now+1;return false;}
  if(!FMath::IsFinite(FrameMs) || FrameMs<50 || Now<ReadyAt || Now<NextReportAt || Reports>=20)return false;
  ++Reports;NextReportAt=Now+10;return true;
 }
};

namespace ACEFrameDiagnostics
{
 void LogStall(double Now,double FrameMs,bool bFocused);
 /** Most recent asynchronous engine timings plus a cheap inventory of effect hosts. */
 ACECLIENT_API TArray<FString> Describe(UWorld* World,double FrameMs);
}
