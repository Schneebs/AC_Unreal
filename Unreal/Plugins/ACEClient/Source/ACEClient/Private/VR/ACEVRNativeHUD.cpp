#include "ACEVRNativeHUD.h"
#include "ACEClientSubsystem.h"
#include "ACESession.h"
#include "ACEPlayerController.h"
#include "UI/ACEUIGameplayBinder.h"
#include "UI/ACERadarVisuals.h"
#include "Components/WidgetComponent.h"
#include "Camera/CameraComponent.h"

void UACEVRComponent::UpdateNativeHUD(bool Available, float Dt)
{
	const bool JumpVisible=Available && PC->bJumpCharging;
	const bool JumpNewlyVisible=JumpVisible && !JumpPanel->IsVisible();
	JumpPanel->SetVisibility(JumpVisible);
	JumpPanel->SetComponentTickEnabled(JumpVisible);
	JumpPanel->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	JumpPanel->SetRelativeLocationAndRotation(FVector(80,0,-22),FRotator(0,180,0));
	JumpPanel->SetWorldScale3D(FVector(.075f));
	// Charge updates at the UI cadence even when ambient meters are throttled.
	if(JumpVisible && NativeJump && (NativeJump->Refresh(PC->JumpChargeExtent) || JumpNewlyVisible))JumpPanel->RequestRedraw();
	const auto Show=[](UWidgetComponent* Panel,bool Visible){Panel->SetVisibility(Visible);Panel->SetCollisionEnabled(Visible?ECollisionEnabled::QueryOnly:ECollisionEnabled::NoCollision);};
 const bool VitalsVisible=Available && Settings->bPinVitalsToView;
 const bool CompassVisible=Available && Settings->bShowCompass;
 const bool FellowEnabled=Available && Settings->bShowFellowship;
 Client->SetVRFellowshipUpdates(FellowEnabled);
 const auto& Fellow=Client->GetFellowship();
 const int32 SelfGuid=Client->GetPlayerGuid();
 const bool FellowVisible=FellowEnabled && ((Fellow.bValid && Fellow.Members.ContainsByPredicate([SelfGuid](const FACEFellowshipMember& M){return M.Guid!=SelfGuid;})) || ShouldShowPanelControls("Fellowship"));
 const bool NewlyVisible=(VitalsVisible && !VitalsPanel->IsVisible()) || (CompassVisible && !CompassPanel->IsVisible()) || (FellowVisible && !FellowshipPanel->IsVisible());
 Show(FellowshipPanel,FellowVisible);FellowshipPanel->SetComponentTickEnabled(FellowVisible);
 Show(VitalsPanel,VitalsVisible);Show(CompassPanel,CompassVisible);
 VitalsPanel->SetComponentTickEnabled(VitalsVisible);CompassPanel->SetComponentTickEnabled(CompassVisible);
 // Heading follows the render cadence; only object scanning is throttled to 10Hz.
 if(CompassVisible && NativeCompass && NativeCompass->UpdateHeading(Head->GetComponentRotation().Yaw,Dt,NewlyVisible))CompassPanel->RequestRedraw();
 const double Now=FPlatformTime::Seconds();
 if((!VitalsVisible && !CompassVisible && !FellowVisible) || (!NewlyVisible && Now<NextNativeHUDUpdate))return;
 NextNativeHUDUpdate=Now+.1;
 if(FellowVisible && NativeFellowship && (NativeFellowship->Refresh(Fellow,Client->GetSelectedObject().Guid,SelfGuid) || NewlyVisible))
 {
  FellowshipPanel->SetDrawSize(NativeFellowship->ComputeDesiredSize(1));
  FellowshipPanel->RequestRedraw();
 }
 if(VitalsVisible && NativeVitals && (NativeVitals->Refresh(Client->GetPlayerVitals()) || NewlyVisible))VitalsPanel->RequestRedraw();
 if(!CompassVisible || !NativeCompass || !Client->GetSession())return;
 // Read the live object map without allocating/copying every world object.
 // A fixed marker cap and 10Hz sampling bound radar work in dense areas.
 const auto Session=Client->GetSession();
 FACEPosition Self=Session->GetPlayerPosition();
 PC->TryGetLocallyPredictedPosition(Self);
 const float Range=ACERadarVisuals::RangeAc(Self.CellId);
 const FVector Feet=Self.ToUnrealLocation(PC->WorldScale);
 // Indoor cells retain their landblock-relative position. Changing cell at a
 // doorway must not replace geographic coordinates with a debug cell address.
 NativeCompass->Coordinates=UACEUIGameplayBinder::FormatMapCoords(Self,true);
 NativeCompass->Markers.Reset();
 struct FCandidate {const FACEWorldObject* Object;FVector Delta;double Distance;};
 TArray<FCandidate,TInlineAllocator<64>> Nearby;
 const int32 Selected=Client->GetSelectedObject().Guid;
 const auto& Fellowship=Session->GetFellowship();
 for(const auto& Pair:Session->GetWorldObjects())
 {
  const auto& O=Pair.Value;
  if(!UACEUIGameplayBinder::ShouldShowOnRadar(O,Client->GetPlayerGuid()))continue;
  const FVector Delta=(O.Position.ToUnrealLocation(PC->WorldScale)-Feet)/PC->WorldScale;
  const double D=Delta.SizeSquared2D();if(!ACERadarVisuals::InsideBlipRange(D,Range))continue;
  const double Priority=O.Guid==Selected?-1:D;
  int32 Index=0;while(Index<Nearby.Num() && Nearby[Index].Distance<Priority)++Index;
  if(Index>=64)continue;
  if(Nearby.Num()==64)Nearby.RemoveAt(63);
  Nearby.Insert({&O,Delta,Priority},Index);
 }
 for(const auto& C:Nearby)
 {
  const FVector Local=C.Delta; // Store world bearing; heading rotates cached blips during painting/picking.
  const float PixelsPerMeter=156.f/Range;
  FACEVRRadarMarker M;M.Point={200+float(Local.Y)*PixelsPerMeter,200-float(Local.X)*PixelsPerMeter};M.Guid=C.Object->Guid;
  M.Color=UACEUIGameplayBinder::ColorFromRadarBlip(UACEUIGameplayBinder::ResolveRadarColor(*C.Object,&Fellowship));
  M.Selected=M.Guid==Selected;M.Height=C.Delta.Z>3?1:C.Delta.Z<-3?-1:0;
  NativeCompass->Markers.Add(M);
 }
 NativeCompass->Invalidate(EInvalidateWidgetReason::Paint);CompassPanel->RequestRedraw();
}
