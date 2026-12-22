#if WITH_DEV_AUTOMATION_TESTS
#include "ACEClientSubsystem.h"
#include "ACECharacterCreation.h"
#include "ACEDatSubsystem.h"
#include "ACEPlayerController.h"
#include "ACESession.h"
#include "ACEPlaySessionRedirect.h"
#include "ACERenderAudit.h"
#include "ProceduralMeshComponent.h"
#include "ACEFrameDiagnostics.h"
#include "ACEProfiling.h"
#include "ACERuntimeOptions.h"
#include "Sky/ACELegionsEnvironment.h"
#include "Mods/ACEPluginSubsystem.h"
#include "ACETerrainPresenterComponent.h"
#include "Dat/ACEEnvCellMeshBuilder.h"
#include "ACELandblockActor.h"
#include "ACEWorldEntityActor.h"
#include "ACEScriptComponent.h"
#include "ACECreatureFixtures.h"
#include "ACEWaspLagLink.h"
#include "ACEInputBindings.h"
#include "UI/ACEUIGameplayBinder.h"
#include "GameFramework/PlayerInput.h"
#include "Camera/CameraActor.h"
#include "ACECameraRetail.h"
#include "Camera/CameraComponent.h"
#include "Containers/Ticker.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformFileManager.h"
#include "Misc/CommandLine.h"
#include "Misc/CoreDelegates.h"
#include "Misc/App.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "ProfilingDebugging/TraceAuxiliary.h"
#include "UnrealClient.h"
#include "Dat/ACEWorldTextureMipProvider.h"
#include "UObject/UObjectIterator.h"
#include "HAL/PlatformMemory.h"
#include "RHI.h"
#include "DynamicRHI.h"
#include "RenderTimer.h"
#include "Scalability.h"

// Retail ACE weenie 43592; the model/effect inputs are shared by the rendered
// Frozen Valley benchmark and the lifecycle regression below.
static void ACEPerfApplySnowTusker(FACEWorldObject& Object)
{
 Object.Name=TEXT("Snow Tusker");Object.SetupId=0x02001A33;Object.MotionTableId=0x0900000C;
 Object.SoundTableId=0x20000011;Object.PhysicsEffectTableId=0x34000027;
 Object.ItemType=ACEItemType::Creature;Object.Scale=1.5f;
 Object.PhysicsState=ACEPhysicsState::Gravity | ACEPhysicsState::ReportCollisions;
}

// Deliberately offline: exercise the normal presenters/HUD without credentials,
// database writes, or benchmark entities leaking onto a connected server.
class FACEPerformanceScene : public TSharedFromThis<FACEPerformanceScene>
{
public:
 ~FACEPerformanceScene()
 {
  RestorePoseOptions();
  FCoreDelegates::OnEndFrame.Remove(ColdFrameHandle);
  if(LagSession){LagSession->OnPositionUpdate.Remove(LagPositionHandle);LagSession->OnMotionUpdate.Remove(LagMotionHandle);}
 }
 static void Start(const TArray<FString>& Args,UWorld* World)
 {
  if(!World || !World->GetGameInstance())return;
  auto* Client=World->GetGameInstance()->GetSubsystem<UACEClientSubsystem>();
  auto* Dat=World->GetGameInstance()->GetSubsystem<UACEDatSubsystem>();
  auto* PC=Cast<AACEPlayerController>(World->GetFirstPlayerController());
  auto Session=Client?Client->GetSession():nullptr;
  if(!PC || !Dat || !Session || Session->GetState()!=EACESessionState::Disconnected)
  { UE_LOG(LogTemp,Error,TEXT("ACE PerfScene requires a disconnected standalone client."));return; }
  if(!Dat->EnsureLoaded())
  {
   const TWeakObjectPtr<UWorld> PendingWorld=World;
   const double Deadline=FPlatformTime::Seconds()+30;
   FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([PendingWorld,Args,Deadline](float)
   {
    if(!PendingWorld.IsValid() || FPlatformTime::Seconds()>Deadline)return false;
    auto* ReadyDat=PendingWorld->GetGameInstance()->GetSubsystem<UACEDatSubsystem>();
    if(!ReadyDat || !ReadyDat->EnsureLoaded())return true;
    Start(Args,PendingWorld.Get());return false;
   }));
   return;
  }
  const FString Scene=Args.Num()?Args[0]:TEXT("outdoor");
  const bool bCaulTower=Scene==TEXT("caul-tower");
  const bool bSawatoGrove = Scene == TEXT("sawato-grove");
  const bool bMarketplace = Scene == TEXT("marketplace-doorway");
  if(!bMarketplace && !bSawatoGrove && Scene!=TEXT("outdoor") && Scene!=TEXT("indoor") && Scene!=TEXT("effects") && Scene!=TEXT("caul") && !bCaulTower && Scene!=TEXT("swarm") && Scene!=TEXT("wasps") && Scene!=TEXT("frozen") && Scene!=TEXT("frozen-tuskers") && Scene!=TEXT("glenden") && Scene!=TEXT("facility"))return;
  UE_LOG(LogTemp,Display,TEXT("ACE PerfScene preparing %s"),*Scene);
  // The login path intentionally defers cell DAT indexing. This offline setup
  // phase is outside the timed sample and needs both databases immediately.
  if(!Dat->LoadDatDirectory(Dat->GetDatDirectory()))return;
  TArray<FACEObjDesc> Outfits;
  if (Scene == TEXT("outdoor") && FParse::Param(FCommandLine::Get(), TEXT("ACEPerfOutdoorEquipment")))
  {
   FACECharacterCreation Clothing;
   FString Error;
   if (!Dat->GetPortalDat() || !Clothing.Load(*Dat->GetPortalDat(), Error))
   { UE_LOG(LogTemp,Error,TEXT("Yaraq equipment fixture cannot load clothing: %s"),*Error); return; }
   TArray<uint32> Colors;
   FACEObjDesc Probe;
   Clothing.ApplyClothing(0x10000188,0x02000001,0,0,Probe,&Colors);
   if (Colors.IsEmpty()) { UE_LOG(LogTemp,Error,TEXT("Celdon dye choices missing")); return; }
   for (int32 I=0; I<32; ++I)
   {
    auto& Outfit=Outfits.AddDefaulted_GetRef();
    Outfit.PaletteBaseId=0x0400007E;
    const uint32 Setup=(I%2) ? 0x0200004E : 0x02000001;
    for (uint32 Table : {0x10000188u,0x10000187u,0x10000184u,0x10000183u})
     if (!Clothing.ApplyClothing(Table,Setup,Colors[I%Colors.Num()],(I+.5)/32.,Outfit))
     { UE_LOG(LogTemp,Error,TEXT("Celdon table %08X failed for setup %08X"),Table,Setup); return; }
    if (I%4>=2 && !Clothing.ApplyClothing(0x100007E2,Setup,61,1.,Outfit))
    { UE_LOG(LogTemp,Error,TEXT("Yaraq over-robe failed for setup %08X"),Setup); return; }
   }
  }
  auto Run=MakeShared<FACEPerformanceScene>();Run->World=World;Run->Scene=Scene;
  FParse::Value(FCommandLine::Get(),TEXT("ACEPerfWorldView="),Run->WorldViewMode);
  const bool bColdAppearances = Outfits.Num() == 32 && FParse::Param(FCommandLine::Get(),TEXT("ACEPerfColdAppearances"));
  if (bColdAppearances)
   Run->ColdFrameHandle = FCoreDelegates::OnEndFrame.AddSP(Run, &FACEPerformanceScene::RecordColdFrame);
  Run->bCompareTreeArt = Scene == TEXT("outdoor") && FParse::Param(FCommandLine::Get(), TEXT("ACEPerfCompareTrees"));
  Run->bCompareRender = Scene == TEXT("outdoor") && !Run->bCompareTreeArt && FParse::Param(FCommandLine::Get(), TEXT("ACEPerfCompareRender"));
  Run->bOriginalTrees = (ACELegionsSky::ActiveEnvironment()->Enabled & ACELegionsSky::Trees) != 0;
  Run->bControlResolution=FParse::Value(FCommandLine::Get(),TEXT("ACEPerfResolution="),Run->PerfResolution)
   || FParse::Param(FCommandLine::Get(),TEXT("ACEPerfCleanView"));
  FACEPosition Spawn;Spawn.CellId=0x7D640001;Spawn.Location=FVector(100,100,0);
  FVector DoorwayFacing=FVector::ZeroVector;
  const bool bYaraqBind = Scene == TEXT("outdoor") && FParse::Param(FCommandLine::Get(),TEXT("ACEPerfYaraqBind"));
  if (bYaraqBind)
  {
   Spawn.CellId=0x7D64000C; Spawn.Location=FVector(31.632507,89.995195,12.006);
   Spawn.RotationW=.988919f; Spawn.RotationXYZ=FVector(0,0,-.148453);
  }
  // Look through the authored grove from the Sawato outdoor artwork survey.
  if (bSawatoGrove)
  {
   Spawn.CellId = 0xC95B0001;
   Spawn.Location = FVector(65, 56, 0);
  }
  // Dense authored ambient particles at the landblock captured on Quest.
  if(Scene==TEXT("caul"))Spawn.CellId=0x09050001;
  if(bCaulTower)
  {
   Spawn.CellId=0x0909000B;Spawn.Location=FVector(40.174632,71.359301,14.006000);
   Spawn.RotationW=.829232f;Spawn.RotationXYZ=FVector(0,0,.558905);
  }
  if(Scene==TEXT("frozen") || Scene==TEXT("frozen-tuskers"))
  {
   // 83.7N, 4.5W: use the reported location, with authored region scenery.
   const FVector Global((101.95-4.5)*240.,(101.95+83.7)*240.,0);
   const int32 X=FMath::FloorToInt(Global.X/192.),Y=FMath::FloorToInt(Global.Y/192.);
   Spawn.CellId=(uint32(X)<<24)|(uint32(Y)<<16)|1;
   Spawn.Location=Global-FVector(X*192,Y*192,0);
  }
  if(Scene==TEXT("swarm") || Scene==TEXT("wasps"))
  {
   Spawn.CellId=0x01430171;Spawn.Location=FVector(49.011993,-74.999023,0);
   Spawn.RotationW=.932723f;Spawn.RotationXYZ=FVector(0,0,-.360594);
   if(Scene==TEXT("wasps"))
   {
    Spawn.CellId=0x0143015F;Spawn.Location=FVector(43.304642,-68.413086,-.002981);
    Spawn.RotationW=.898748f;Spawn.RotationXYZ=FVector(0,0,-.438466);
   }
   if(!Dat->GetOrBuildEnvCellMesh(Spawn.CellId,100))return;
  }
  else if(Scene==TEXT("glenden"))
  {
   // Authored Glenden Wood Dungeon drop, from ACViewer Locations.txt.
   Spawn.CellId=0x01E3033D;Spawn.Location=FVector(161,-150,0);
   if(FParse::Param(FCommandLine::Get(),TEXT("ACEPerfGlendenHall"))
    || FParse::Param(FCommandLine::Get(),TEXT("ACEPerfGlendenFlash")))
   {
    // Corridor in the reported video (approximately 79.40N, 100.73W).
    // Resolve its real DAT volume rather than retaining the entrance cell.
    const auto Info=Dat->GetLandblockInfo(0x01E30000);
    if(!Info.IsValid())return;
    for(uint32 I=0;I<Info->NumCells;++I)Dat->GetOrBuildEnvCellMesh(0x01E30100+I,100);
    Spawn.Location=FVector(100,-60,.005);
    // v122 flashing.mp4: stationary camera orbit at 79.60N, 100.74W.
    if(FParse::Param(FCommandLine::Get(),TEXT("ACEPerfGlendenFlash")))Spawn.Location=FVector(98.4,-12,.005);
    uint32 Cell=0;
    for(uint32 I=0;I<Info->NumCells && !Cell;++I)
     if(Dat->IsPointInsideEnvCell(0x01E30100+I,Spawn.ToUnrealLocation(100)+FVector(0,0,100),100))Cell=0x01E30100+I;
    if(!Cell)
    {UE_LOG(LogTemp,Error,TEXT("Glenden hallway fixture is outside a DAT cell"));return;}
    Spawn.CellId=Cell;
   }
   if(!Dat->GetOrBuildEnvCellMesh(Spawn.CellId,100))return;
  }
  else if(Scene==TEXT("facility"))
  {
   // Facility Hub entrance, then the staircase/tiled room in the reported clip.
   Spawn.CellId=0x8A020212;Spawn.Location=FVector(60,-90,6.005);
   if(!Dat->GetOrBuildEnvCellMesh(Spawn.CellId,100))return;
  }
  else if(bMarketplace)
  {
   Spawn.CellId=0x016C01BC;
   const auto* Room=Dat->GetOrBuildEnvCellMesh(Spawn.CellId,100);
   if (!Room) return;
   const FTransform Frame=Room->GetCellLocalToLandblock(100);
   FACEPosition Origin; Origin.CellId=Spawn.CellId;
   const FVector WorldOrigin=Origin.ToUnrealLocation(100);
   for (int32 I=0; I<Room->CellPortals.Num(); ++I)
   {
    if (Room->CellPortals[I].IsOutsidePortal() || !Room->PortalApertureLocalVerts.IsValidIndex(I)) continue;
    const auto& Verts=Room->PortalApertureLocalVerts[I];
    if (Verts.Num()<3) continue;
    FBox Bounds(ForceInit);
    for (const FVector& V : Verts) Bounds+=Frame.TransformPosition(V);
    const FVector Normal=Frame.TransformVectorNoScale(FVector::CrossProduct(Verts[1]-Verts[0],Verts[2]-Verts[0]).GetSafeNormal());
    if (FMath::Abs(Normal.Z)>.15 || Bounds.GetSize().Z<150) continue;
    FVector Foot=Bounds.GetCenter(); Foot.Z=Bounds.Min.Z+1;
    for (float Side : {-1.f, 1.f})
    {
     const FVector Inward=Side*Normal.GetSafeNormal2D();
     FVector Offset=Inward*350+FVector::CrossProduct(FVector::UpVector,Inward)*85;
     if (!Dat->IsPointInsideEnvCell(Spawn.CellId,WorldOrigin+Foot+Offset+FVector(0,0,100),100,0)) Offset=Inward*180;
     if (!Dat->IsPointInsideEnvCell(Spawn.CellId,WorldOrigin+Foot+Offset+FVector(0,0,100),100,0)) continue;
     Spawn.Location=FACEPosition::AceVectorToUnreal(Foot+Offset,.01f);
     DoorwayFacing=-Offset.GetSafeNormal();
     UE_LOG(LogTemp,Display,TEXT("Marketplace doorway %08X -> %08X at %s, eye faces %s"),Spawn.CellId,
      (Spawn.CellId&0xffff0000)|Room->CellPortals[I].OtherCellId,*Spawn.Location.ToString(),*DoorwayFacing.ToString());
     break;
    }
    if (!DoorwayFacing.IsZero()) break;
   }
   if (DoorwayFacing.IsZero()) { UE_LOG(LogTemp,Error,TEXT("No usable Marketplace doorway")); return; }
  }
  else if(Scene==TEXT("indoor"))
  {
   Spawn.CellId=0xC88C0143;
   const auto* Built=Dat->GetOrBuildEnvCellMesh(Spawn.CellId,100);
   if(!Built)return;
   const FTransform Frame=Built->GetCellLocalToLandblock(100);
   bool Found=false;
   for(const auto& Section:Built->CollisionSections)
   {
    for(int32 I=0;I+2<Section.Triangles.Num();I+=3)
    {
     const FVector A=Frame.TransformPosition(Section.Vertices[Section.Triangles[I]]);
     const FVector B=Frame.TransformPosition(Section.Vertices[Section.Triangles[I+1]]);
     const FVector C=Frame.TransformPosition(Section.Vertices[Section.Triangles[I+2]]);
     if(FMath::Abs(FVector::CrossProduct(B-A,C-A).GetSafeNormal().Z)>.99 && FMath::Abs(A.Z-2200)<1)
     { Spawn.Location=FACEPosition::AceVectorToUnreal((A+B+C)/3,.01f);Found=true;break; }
    }
    if(Found)break;
   }
   if(!Found)return;
  }
  else
  {
   Dat->GetOrBuildLandblockMesh(Spawn.CellId & 0xFFFF0000,100);
   const FVector P=Spawn.ToUnrealLocation(100);float Z=0;
   if(!Dat->SampleOutdoorGroundZ(P.X,P.Y,100,Z))return;
   if(!bCaulTower)Spawn.Location.Z=Z/100;
   Spawn.NormalizeOutdoorLandblock();
  }
  Session->PlayerGuid=0x7100F000;Session->PlayerPosition=Spawn;
  FACEWorldObject Self;Self.Guid=Session->PlayerGuid;Self.Name=TEXT("Offline performance fixture");
  Self.SetupId=0x02000001;Self.MotionTableId=0x09000001;Self.ItemType=ACEItemType::Creature;
  Self.bIsPlayer=true;Self.bIsSelf=true;Self.bHasPosition=true;Self.Position=Spawn;
  if ((bYaraqBind || bColdAppearances) && Outfits.IsValidIndex(2)) Self.Appearance=Outfits[2];
  if (bColdAppearances) Self.Name=TEXT("Thwargle (fixture)");
  Session->WorldObjects.Add(Self.Guid,Self);
  // The Yaraq reference was taken at 15:37 EST on 2026-12-06. Use ACE's
  // standard server epoch for its forecast as well as its time-of-day keys.
  int32 SkyDay = bYaraqBind ? 40775 : 39755;
  FParse::Value(FCommandLine::Get(), TEXT("ACEPerfSkyDay="), SkyDay);
  float DayFraction = bYaraqBind ? .724f : .5f;
  FParse::Value(FCommandLine::Get(), TEXT("ACEPerfDayFraction="), DayFraction);
  Session->ApplyServerTime(SkyDay*7620.0-3600.0 + 7620.0*FMath::Clamp(DayFraction,0.f,1.f),FPlatformTime::Seconds(),TEXT("offline performance fixture"));
  Session->SetState(EACESessionState::InWorld);
  ACEPlaySessionRedirect::GPendingWcTravelMapAfterLogin.Empty();
  PC->bUseEnterWorldLoadScreen=false;
  Client->OnEnteredWorld.Broadcast(Self.Guid,Spawn);
  if (bYaraqBind && !Outfits.IsEmpty())
  {
   FACEWorldObject Staff; Staff.Guid=0x7101FFFE; Staff.Name=TEXT("Acid Staff");
   Staff.SetupId=0x020003CE; Staff.ItemType=ACEItemType::Caster;
   Staff.ParentGuid=Staff.WielderId=Self.Guid; Staff.ParentLocation=1; Staff.PlacementId=1;
   Session->WorldObjects.Add(Staff.Guid,Staff); Client->OnObjectCreated.Broadcast(Staff);
  }
  // A static camera benchmark has no walking input. Keep the reported cell
  // while the asynchronous dungeon loads instead of predicting a fall in it.
  if(bMarketplace || Scene==TEXT("wasps") || Scene==TEXT("glenden") || Scene==TEXT("facility"))PC->bSyncPossessedPawn=false;
  int32 Count=(bSawatoGrove || Scene==TEXT("frozen") || Scene==TEXT("facility") || bCaulTower)?0:Scene==TEXT("frozen-tuskers")?12:Scene==TEXT("swarm")?64:(Scene==TEXT("indoor") || Scene==TEXT("glenden"))?8:32;
  FString CaulPolicy;
  if (bMarketplace) Count=0;
  if(bCaulTower)FParse::Value(FCommandLine::Get(),TEXT("ACEPerfCaulUCM="),CaulPolicy);
  if (Scene == TEXT("outdoor") && FParse::Value(FCommandLine::Get(), TEXT("ACEPerfOutdoorCrowd="), Count))
   Count = FMath::Clamp(Count, 0, 32);
  if(bCaulTower && (!CaulPolicy.IsEmpty() || FParse::Param(FCommandLine::Get(),TEXT("ACEPerfCaulCrowd"))))Count=112;
  Run->bCrowdMotion=FParse::Param(FCommandLine::Get(),TEXT("ACEPerfCrowdMotion"));
  if(Scene==TEXT("wasps") || (Scene==TEXT("glenden") && Run->bCrowdMotion))
  {
   FParse::Value(FCommandLine::Get(),TEXT("ACEPerfWaspCount="),Count);Count=FMath::Clamp(Count,1,128);
   FParse::Value(FCommandLine::Get(),TEXT("ACEPerfVolleyInterval="),Run->VolleyInterval);
   Run->VolleyInterval=FMath::Clamp(Run->VolleyInterval,.5f,3.f);
   Run->bPlayerMotion=FParse::Param(FCommandLine::Get(),TEXT("ACEPerfPlayerMotion"));
   Run->bCombatChat=FParse::Param(FCommandLine::Get(),TEXT("ACEPerfCombatChat"));
   Run->bConfigPanel=FParse::Param(FCommandLine::Get(),TEXT("ACEPerfConfigPanel"));
   FParse::Value(FCommandLine::Get(),TEXT("ACEPerfCastingSeconds="),Run->CastingSeconds);
   Run->CastingSeconds=FMath::Clamp(Run->CastingSeconds,0.f,1800.f);
   FParse::Value(FCommandLine::Get(),TEXT("ACEPerfVolleyWasps="),Run->VolleyWasps);
   Run->VolleyWasps=FMath::Clamp(Run->VolleyWasps,1,Count);
   Run->PlayerOrigin=Spawn.ToUnrealLocation(100);
  }
  for(int32 I=0;I<Count;++I)
  {
   FACEWorldObject NPC=Self;NPC.Guid+=I+1;NPC.bIsSelf=false;NPC.bIsPlayer=false;
   if (bColdAppearances) NPC.Name=TEXT("Offline performance fixture");
   if (Outfits.IsValidIndex(I))
   {
    NPC.bIsPlayer=true;
    NPC.SetupId=(I%2) ? 0x0200004E : 0x02000001;
    NPC.Appearance=Outfits[I];
   }
   if (bColdAppearances && I==0)
   {
    NPC.Name=TEXT("Town Crier (fixture)"); NPC.WeenieClassId=5775; NPC.bIsPlayer=false;
   }
   NPC.Position.Location+=FVector(3+(I%8)*1.4,(I/8-1.5)*1.4,0);
   if(bCaulTower)
   {
    // Size and setups from the 0909000B slow-frame log. Placement is synthetic.
    const bool bWretched=(I%2)==0;
    NPC.Name=bWretched?TEXT("Wretched"):TEXT("Void Knight");
    NPC.SetupId=bWretched?0x0200071B:0x02000001;
    NPC.MotionTableId=bWretched?0x09000093:0x09000001;
    NPC.PhysicsState=ACEPhysicsState::Gravity;
    NPC.ObjectDescriptionFlags=ACEObjectDescFlag::Attackable;
    NPC.Position.Location=Spawn.Location+FVector((I%14-6.5)*5.,(I/14-3.5)*7.,0);
    if(I>=80)
    {
     NPC.Name=TEXT("Corpse of ")+NPC.Name;
     NPC.ItemType=ACEItemType::Container;
     NPC.ObjectDescriptionFlags=ACEObjectDescFlag::Corpse|ACEObjectDescFlag::Openable;
     NPC.InitialMotionCommand=ACEMotion::Dead;
    }
   }
   if(Scene==TEXT("frozen-tuskers"))ACEPerfApplySnowTusker(NPC);
   if(Scene==TEXT("swarm"))
   {
    ACECreatureFixtures::Apply(NPC,I);
    NPC.Position.Location=Spawn.Location+FVector((I%8-3.5)*.45,(I/8-3.5)*.45,0);
   }
   if(Scene==TEXT("wasps") || (Scene==TEXT("glenden") && Run->bCrowdMotion))
   {
    ACECreatureFixtures::Apply(NPC,2);NPC.SoundTableId=0x2000000E;NPC.PhysicsEffectTableId=0x34000022;
    // WCID 7105: clothing 10000564, White (61), shade .5.
    NPC.Appearance.PaletteBaseId=0x040018FE;
    FACEObjDescSubPalette White;White.SubPaletteId=0x04001906;White.NumColors=2048;
    NPC.Appearance.SubPalettes.Add(White);
    NPC.Position.Location=Spawn.Location+FVector(-2-(I%8)*.5,-1.5+(I/8-1.5)*.5,0);
    Run->Wasps.Add(NPC);
   }
   if(Scene!=TEXT("indoor") && Scene!=TEXT("glenden") && Scene!=TEXT("swarm") && Scene!=TEXT("wasps"))
   {
    const FVector P=NPC.Position.ToUnrealLocation(100);float Z=0;
    if(Dat->SampleOutdoorGroundZ(P.X,P.Y,100,Z))NPC.Position.Location.Z=Z/100;
    NPC.Position.NormalizeOutdoorLandblock();
   }
   Session->WorldObjects.Add(NPC.Guid,NPC);Client->OnObjectCreated.Broadcast(NPC);
   if (Outfits.IsValidIndex(I) && I%2==0)
   {
    FACEWorldObject Staff; Staff.Guid=0x71010000+I; Staff.Name=TEXT("Acid Staff");
    Staff.SetupId=0x020003CE; Staff.ItemType=ACEItemType::Caster;
    Staff.ParentGuid=Staff.WielderId=NPC.Guid; Staff.ParentLocation=1; Staff.PlacementId=1;
    Session->WorldObjects.Add(Staff.Guid,Staff); Client->OnObjectCreated.Broadcast(Staff);
   }
   if(Scene==TEXT("frozen-tuskers"))Run->SnowCreatures.Add(NPC);
  }
  if(!CaulPolicy.IsEmpty())
  {
   auto* Host=World->GetGameInstance()->GetSubsystem<UACEPluginSubsystem>();
   const auto* Stock=Host->Plugins.FindByPredicate([](const auto& Entry){return Entry->bBundledUCM;});
   if(!Stock || (CaulPolicy!=TEXT("baseline") && CaulPolicy!=TEXT("optimized")))
   {UE_LOG(LogTemp,Error,TEXT("Caul policy benchmark requires bundled UCM and baseline or optimized."));return;}
   auto& V=Session->PlayerVitals;V.bValid=true;V.Level=275;
   V.Health=V.MaxHealth=V.Stamina=V.MaxStamina=V.Mana=V.MaxMana=500;
   for(int32 Id=1;Id<7000 && Session->KnownSpells.Num()<2048;++Id)
   {FString Name;uint32 Icon=0;if(Dat->TryGetSpellInfo(Id,Name,Icon))Session->KnownSpells.Add(Id);}
   for(int32 I=0;I<512;++I)
   {
    FACEWorldObject Item;Item.Guid=0x71001000+I;Item.ContainerId=Self.Guid;
    Item.Name=TEXT("Fixture armor");Item.ItemType=ACEItemType::Armor;Item.WeenieClassId=100+I;
    Session->WorldObjects.Add(Item.Guid,Item);
   }
   // Exercise real stationary policy decisions with an in-memory idle profile.
   auto P=*Stock;P->ProfileLinks.Reset();P->Profile=MakeShared<FJsonObject>();P->Enabled=true;
   P->Profile->SetStringField(TEXT("combat"),TEXT("off"));
   for(const TCHAR* Key:{TEXT("buffing"),TEXT("recovery"),TEXT("looting"),TEXT("navigation"),TEXT("idle_peace"),TEXT("item_mana")})
    P->Profile->SetBoolField(Key,false);
   P->bBundledUCM=CaulPolicy==TEXT("optimized");
   if(!Host->Start(P->Id)){UE_LOG(LogTemp,Error,TEXT("Caul policy fixture failed: %s"),*Host->Notice);return;}
   Run->BenchmarkPolicy=P;
   UE_LOG(LogTemp,Display,TEXT("Caul policy fixture: %s, %d spells, 512 items"),*CaulPolicy,Session->KnownSpells.Num());
  }
  if(!Run->Wasps.IsEmpty() && FParse::Param(FCommandLine::Get(),TEXT("ACEPerfNetworkLag")))
  {
   Run->LagSession=Session;Run->LagLink=MakeUnique<FACEWaspLagLink>(*Session);
   if(!Run->LagLink->Open()){UE_LOG(LogTemp,Error,TEXT("Wasp lag loopback transport failed"));return;}
   FParse::Value(FCommandLine::Get(),TEXT("ACEPerfLagRttMs="),Run->LagLink->RttMs);
   FParse::Value(FCommandLine::Get(),TEXT("ACEPerfLagJitterMs="),Run->LagLink->JitterMs);
   FParse::Value(FCommandLine::Get(),TEXT("ACEPerfLagRecoveryMs="),Run->LagLink->RecoveryMs);
   Run->LagLink->RttMs=FMath::Clamp(Run->LagLink->RttMs,0.,30000.);
   Run->LagLink->JitterMs=FMath::Clamp(Run->LagLink->JitterMs,0.,2000.);
   Run->LagLink->RecoveryMs=FMath::Clamp(Run->LagLink->RecoveryMs,0.,10000.);
   Run->LagLink->RecoveryEvery=Run->LagLink->RecoveryMs>0?97:0;
   Run->bPlayerMotion=true;if(Run->CastingSeconds<=0)Run->CastingSeconds=60;
   const TWeakPtr<FACEPerformanceScene> WeakRun=Run;
   Run->LagPositionHandle=Session->OnPositionUpdate.AddLambda([WeakRun](int32 Guid,const FACEPosition& P)
   {
    auto R=WeakRun.Pin();if(!R || Guid!=R->LagSession->PlayerGuid)return;
    auto* Controller=Cast<AACEPlayerController>(R->World->GetFirstPlayerController());
    if(!Controller || !Controller->GetPawn())return;
    ++R->LagCorrections;
    // Multicast observers may run before the controller. Inspect the applied
    // server anchor on the next ticker pass, after world/input processing.
    R->LagPendingPosition=P;R->LagPendingForce=R->LagSession->GetForcePositionSeq();
    R->LagBeforeCorrection=Controller->GetPawn()->GetActorLocation();R->bLagCorrectionPending=true;
   });
   Run->LagMotionHandle=Session->OnMotionUpdate.AddLambda([WeakRun](int32 Guid,const FACEObjectMotionState&)
   {if(auto R=WeakRun.Pin();R && Guid>0x7100F000 && Guid<=0x7100F080)++R->LagCasts;});
  }
  Run->Camera=World->SpawnActor<ACameraActor>();
  const FVector Center=Spawn.ToUnrealLocation(100);
  const FVector Forward=bCaulTower?Spawn.GetAceForwardVector():FACEPosition::AceVectorToUnreal(FVector(Scene==TEXT("wasps")?-1:1,0,0),1);
  // The standalone fixture has a full desktop avatar. An eye at its head clips
  // through the model and hides much of the measured scene. Keep outdoor runs
  // behind/above it, looking over the synthetic crowd. The indoor eye sits
  // just in front of the avatar, still inside the same authored room.
  const bool Interior=bMarketplace || Scene==TEXT("indoor") || Scene==TEXT("glenden") || Scene==TEXT("swarm") || Scene==TEXT("wasps") || Scene==TEXT("facility");
  FVector Eye=Interior ? Center+Forward*100+FVector(0,0,170)
   : Center-Forward*900+FVector(0,0,600);
  FVector LookAt=Center+Forward*800+FVector(0,0,100);
  if(!Interior)
  {
   // Caul is steep enough that a fixed backward offset can put the camera
   // inside a hillside. Clear the sampled ground along the viewing segment.
   for(int32 I=0;I<=8;++I)
   {
    const FVector P=FMath::Lerp(Eye,LookAt,I/8.f); float GroundZ=0;
    if(Dat->SampleOutdoorGroundZ(P.X,P.Y,100,GroundZ)) Eye.Z=FMath::Max(Eye.Z,GroundZ+600.f);
   }
  }
  if (bSawatoGrove)
  {
   Eye = Center + FVector(0, 0, 1900);
   LookAt = Center + FACEPosition::AceVectorToUnreal(FVector(42, -4, 31 - Spawn.Location.Z), 100);
  }
  if (bYaraqBind)
  {
   const FVector Facing = Spawn.GetAceForwardVector();
   Eye = Center - Facing*205 + FVector(0,0,191);
   LookAt = Eye + Facing*1000 - FVector(0,0,296);
  }
  Run->Camera->SetActorLocation(Eye);
  Run->CameraOrigin=Eye;
  Run->Camera->SetActorRotation(Interior ? Forward.Rotation()
   : (LookAt-Eye).Rotation());
  if (bMarketplace)
  {
   Run->CameraOrigin=Center+FVector(0,0,160)+DoorwayFacing*40;
   Run->Camera->SetActorLocationAndRotation(Run->CameraOrigin,DoorwayFacing.Rotation());
   Run->DoorwayRotation=DoorwayFacing.Rotation();
   Run->bCheckDoorwayClassic=FParse::Param(FCommandLine::Get(),TEXT("ACEPerfDoorwayClassic"));
  }
  Run->Camera->GetCameraComponent()->SetFieldOfView(bYaraqBind ? ACECameraRetail::HorizontalFovDegrees(16.f/9.f) : 90.f);
  Run->Camera->GetCameraComponent()->bConstrainAspectRatio=false;
  PC->SetViewTarget(Run->Camera.Get());
  Run->StartTime=FPlatformTime::Seconds();
  FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([Run](float){return Run->Tick();}));
  UE_LOG(LogTemp,Display,TEXT("ACE PerfScene %s: %d synthetic NPCs, 45-second warmup, %.0f-second sample."),*Scene,Count,
   Run->SampleDuration());
 }
private:
 FDelegateHandle ColdFrameHandle;
 double PreviousFrameEnd=0;
 TArray<TPair<uint64,double>> ColdFrames;
 void RecordColdFrame()
 {
  const double Now=FPlatformTime::Seconds();
  if (PreviousFrameEnd>0) ColdFrames.Emplace(GFrameCounter,(Now-PreviousFrameEnd)*1000.);
  PreviousFrameEnd=Now;
 }
 void LogResources(const TCHAR* Phase) const
 {
  int32 Providers=0;int64 RetainedBytes=0,AllocatedBytes=0;
  for(TObjectIterator<UACEWorldTextureMipProvider> It;It;++It)
  {
   if(!IsValid(*It))continue;
   ++Providers;RetainedBytes+=It->GetRetainedBytes();AllocatedBytes+=It->GetRetainedAllocatedBytes();
  }
  const auto Memory=FPlatformMemory::GetStats();
  const auto Quality=Scalability::GetQualityLevels();
  UE_LOG(LogTemp,Display,TEXT("ACE PerfScene resources %s: mip_providers=%d payload=%.2f MiB allocated=%.2f MiB process_physical=%.2f MiB process_virtual=%.2f MiB system_available=%.2f MiB RHI_textures=%.2f MiB texture_quality=%d shadow_quality=%d effects_quality=%d"),
   Phase,Providers,RetainedBytes/1048576.,AllocatedBytes/1048576.,Memory.UsedPhysical/1048576.,Memory.UsedVirtual/1048576.,Memory.AvailablePhysical/1048576.,
   (GRHIGlobals.StreamingTextureMemorySizeInKB+GRHIGlobals.NonStreamingTextureMemorySizeInKB)/1024.,Quality.TextureQuality,Quality.ShadowQuality,Quality.EffectsQuality);
  for(const auto& Line:ACEFrameDiagnostics::Describe(World.Get(),0))UE_LOG(LogTemp,Display,TEXT("ACE PerfScene diagnostics %s: %s"),Phase,*Line);
 }
 TWeakObjectPtr<UWorld> World;
 FString WorldViewMode;
 TWeakPtr<FACEClientPlugin> BenchmarkPolicy;
 double LastDecisionDeadline=-1;
 int32 PolicyUpdates=0,HiddenInterfaceFrames=0;
 bool bWorldViewApplied=false;
 bool bOriginalWorldDisabled=false;
 TWeakObjectPtr<ACameraActor> Camera;
 FVector CameraOrigin=FVector::ZeroVector;
 FRotator DoorwayRotation=FRotator::ZeroRotator;
 bool bCapturedDoorwaySide=false;
 bool bCheckDoorwayClassic=false;
 int32 DoorwayClassicPhase=0;
 double NextDoorwayCheck=0;
 FString Scene,Directory;
 FString PerfResolution=TEXT("1920x1080");
 bool bControlResolution=false;
 double StartTime=0;
 double LastEffectTime=0;
 bool bSampling=false, bWarmupCapture=false, bControlledView=false;
 double LastFlashCapture=0;
 int32 FlashCapture=0;
 double SampleStartTime=0;
 uint64 PreviousFrame=uint64(-1);
 TArray<double> Frames;
 double SamplePrimitives = 0, SampleDraws = 0;
 double SampleGameMs = 0, SampleRenderMs = 0, SampleRHIMs = 0, SampleGPUMs = 0;
 int32 GPUTimedFrames = 0;
 // Each combination occupies each position in a four-block group once.
 static constexpr int32 RenderModes[]={0,1,3,2, 1,2,0,3, 2,3,1,0, 3,0,2,1};
 static constexpr int32 RenderBlockCount=UE_ARRAY_COUNT(RenderModes);
 static constexpr double RenderBlockSeconds=3.75;
 struct FPoseSample
 {
  int32 Count=0, GPUCount=0;
  double Wall=0, Animation=0, Visibility=0, Game=0, Render=0, GPU=0, Draws=0;
 } PoseSamples[RenderBlockCount];
 bool bCompareRender=false;
 double SampleDuration() const
 {
  if(bCompareRender) return RenderBlockCount*RenderBlockSeconds;
  return CastingSeconds>0?CastingSeconds:Wasps.IsEmpty()?(bCompareTreeArt?15:30):60;
 }
 int32 PoseBlock=INDEX_NONE;
 IConsoleVariable* PoseSwitches[3]={};
 int32 PoseSaved[3]={};
 void SetBatchMode(int32 Value)
 {
  PoseSwitches[2]->SetWithCurrentPriority(Value);
  if(!World.IsValid()) return;
  for(TObjectIterator<UProceduralMeshComponent> It;It;++It)
   if(It->bShareRigidPartGeometry && It->bPreferCachedDraws && It->GetNumSections()>1
      && It->IsRegistered() && It->GetWorld()==World.Get()) It->MarkRenderStateDirty();
 }
 void RestorePoseOptions()
 {
  if(PoseSwitches[2])
  {
   if(PoseSwitches[2]->GetInt()!=PoseSaved[2]) SetBatchMode(PoseSaved[2]);
   PoseSwitches[2]=nullptr;
  }
  for(int32 I=0;I<2;++I) if(PoseSwitches[I])
  {
   PoseSwitches[I]->SetWithCurrentPriority(PoseSaved[I]);
   PoseSwitches[I]=nullptr;
  }
 }
 bool bCompareTreeArt = false, bOriginalTrees = false;
 int32 TreePass = 0;
 double ResumeSampleTime = 0;
 TArray<FACEWorldObject> SnowCreatures;
 int32 SnowPhase=0;
 TArray<FACEWorldObject> Wasps;
 TArray<TWeakObjectPtr<AACEWorldEntityActor>> FrostBolts;
 TArray<double> WaspFrames[4];
 int32 WaspPhase=-1;
 double LastVolley=0;
 bool bVolleyImpacted=false;
 bool bWaspCorpses=false;
 bool bWaspFlightReported=false;
 float VolleyInterval=3;
 float CastingSeconds=0;
 int32 VolleyWasps=128,VolleyOffset=0;
 bool bCombatChat=false,bConfigPanel=false,bPanelOpened=false;
 double LastChat=0;
 bool bPlayerMotion=false,bMotionStarted=false,bWasAirborne=false;
 bool bCrowdMotion=false;
 double LastCrowdMotion=0;
 FVector PlayerOrigin=FVector::ZeroVector,PreviousPlayerPosition=FVector::ZeroVector;
 TSet<FKey> HeldKeys;
 int32 JumpCount=0,AirborneFrames=0,MovementFrames=0,MotionTarget=0,VolleyCount=0;
 double TravelCm=0,MaxHeightCm=0;
 FString MovementCSV=TEXT("elapsed_s,wall_ms,phase,airborne,x_cm,y_cm,z_cm\n");
 TSharedPtr<FACESession> LagSession;
 TUniquePtr<FACEWaspLagLink> LagLink;
 FDelegateHandle LagPositionHandle,LagMotionHandle;
 uint16 LagPositionStamp=0,LagCastStamp=0,LagForceStamp=0;
 double LastLagPositions=0,LastLagCorrection=0,LagLargestCorrection=0;
 int32 LagCorrections=0,LagCorrectionErrors=0,LagCasts=0,LagPeakBuffered=0;
 FACEPosition LagPendingPosition;
 FVector LagBeforeCorrection=FVector::ZeroVector;
 uint16 LagPendingForce=0;
 bool bLagCorrectionPending=false;
 void TickLagTraffic(double Now,double Elapsed)
 {
  if(!LagLink || Elapsed<15)return;
  if(bLagCorrectionPending)
  {
   auto* PC=Cast<AACEPlayerController>(World->GetFirstPlayerController());
   if(PC && PC->GetPawn())
   {
    LagCorrectionErrors+=PC->LastAppliedForcePositionSeq!=LagPendingForce
     || !PC->LastServerPose.ToUnrealLocation(100).Equals(LagPendingPosition.ToUnrealLocation(100),.01);
    LagLargestCorrection=FMath::Max(LagLargestCorrection,FVector::Dist(LagBeforeCorrection,PC->GetPawn()->GetActorLocation()));
   }
   else ++LagCorrectionErrors;
   bLagCorrectionPending=false;
  }
  if(Now-LastLagPositions>=1)
  {
   LastLagPositions=Now;++LagPositionStamp;
   for(const auto& Wasp:Wasps)LagLink->Queue(FACEWaspLagLink::Position(Wasp.Guid,Wasp.Position,LagPositionStamp),Now);
  }
  if(Now-LastLagCorrection>=4)
  {
   LastLagCorrection=Now;++LagForceStamp;
   // The server rejects a predicted move and returns the position it knew
   // when this reply was generated. Delivery uses the configured link delay.
   LagLink->Queue(FACEWaspLagLink::Position(LagSession->PlayerGuid,LagSession->PlayerPosition,LagForceStamp,LagForceStamp),Now);
  }
  LagLink->Advance(Now);
  LagPeakBuffered=FMath::Max(LagPeakBuffered,LagLink->BufferedGameplay());
 }
 void SetMovementKeys(AACEPlayerController* PC,const TArray<FKey>& Actions)
 {
  TSet<FKey> Desired;
  for(const auto& Action:Actions)
  {
   const auto Chord=ACEInputBindings::Get(Action,0);
   if(Chord.Key.IsValid())Desired.Add(Chord.Key);
   if(Chord.bShift)Desired.Add(EKeys::LeftShift);
   if(Chord.bCtrl)Desired.Add(EKeys::LeftControl);
   if(Chord.bAlt)Desired.Add(EKeys::LeftAlt);
   if(Chord.bCmd)Desired.Add(EKeys::LeftCommand);
  }
  for(const auto& Key:HeldKeys)if(!Desired.Contains(Key))
   PC->InputKey(FInputKeyEventArgs::CreateSimulated(Key,IE_Released,0.f));
  for(const auto& Key:Desired)if(!HeldKeys.Contains(Key))
   PC->InputKey(FInputKeyEventArgs::CreateSimulated(Key,IE_Pressed,1.f));
  HeldKeys=MoveTemp(Desired);
 }
 void TickPlayerMotion(double Elapsed,double Ms)
 {
  if(!bPlayerMotion || Elapsed<15)return;
  auto* PC=Cast<AACEPlayerController>(World->GetFirstPlayerController());
  APawn* Pawn=PC?PC->GetPawn():nullptr;if(!Pawn)return;
  // Wait for the room to load, then use the real keyboard/controller path.
  // Never teleport the pawn along a curve: collision, jumping and landing are
  // part of the workload. The small circuit stays in the reported wasp room.
  PC->bSyncPossessedPawn=true;
  const FVector At=Pawn->GetActorLocation();
  if(!bMotionStarted){bMotionStarted=true;PreviousPlayerPosition=At;}
  static const FVector Offsets[]={FVector(0,-110,0),FVector(130,-110,0),FVector(130,110,0),FVector(0,110,0)};
  FVector To=PlayerOrigin+Offsets[MotionTarget]-At;To.Z=0;
  if(To.Size()<45){MotionTarget=(MotionTarget+1)%UE_ARRAY_COUNT(Offsets);To=PlayerOrigin+Offsets[MotionTarget]-At;To.Z=0;}
  // AC faces local +Y, unlike Unreal's conventional actor +X forward.
  const FVector Facing=Pawn->GetActorQuat().RotateVector(FVector::YAxisVector);
  const double Angle=FMath::FindDeltaAngleDegrees(Facing.Rotation().Yaw,To.Rotation().Yaw);
  TArray<FKey> Keys;
  if(Angle>8)Keys.Add(EKeys::D);else if(Angle<-8)Keys.Add(EKeys::A);
  if(FMath::Abs(Angle)<65)Keys.Add(EKeys::W);
  else if(FMath::Abs(Angle)<110)Keys.Add(Angle>0?EKeys::E:EKeys::Q);
  // Alternate short and fully charged jumps; keep turning/strafe inputs held
  // in the air, just as a player circling through a packed room would.
  const double Cycle=FMath::Fmod(Elapsed-15,2.4);
  const double Charge=(int32((Elapsed-15)/2.4)%2)?1.0:.35;
  if(Cycle<Charge)Keys.Add(EKeys::SpaceBar);
  SetMovementKeys(PC,Keys);
  const bool Airborne=PC->IsJumpAirborne();
  if(bSampling)
  {
   ++MovementFrames;AirborneFrames+=Airborne?1:0;if(Airborne && !bWasAirborne)++JumpCount;
   TravelCm+=FVector::Dist2D(At,PreviousPlayerPosition);
   MaxHeightCm=FMath::Max(MaxHeightCm,At.Z-PlayerOrigin.Z-90.75);
   const FVector Local=At-PlayerOrigin;
   MovementCSV+=FString::Printf(TEXT("%.6f,%.6f,%d,%d,%.3f,%.3f,%.3f\n"),Elapsed,Ms,WaspPhase,Airborne,Local.X,Local.Y,Local.Z);
  }
  PreviousPlayerPosition=At;bWasAirborne=Airborne;
 }
 void TickWasps(double Now,double Elapsed)
 {
  if(Wasps.IsEmpty())return;
  if(bCrowdMotion && Elapsed>15 && Now-LastCrowdMotion>=1)
  {
   LastCrowdMotion=Now;
   FACEObjectMotionState Approach;
   Approach.CurrentStyle=ACEMotion::StanceNonCombat;Approach.MovementType=6;
   Approach.MoveToTargetGuid=0x7100F000;Approach.MoveToSpeed=1;
   Approach.MoveToRunRate=1;Approach.MoveToFlags=0x65;
   for(TActorIterator<AACEWorldEntityActor> It(World.Get());It;++It)
    if(It->ACEGuid>0x7100F000 && It->ACEGuid<=0x7100F000+Wasps.Num())It->ApplyMotionState(Approach);
  }
  // Warm shaders/meshes first, then compare idle, casts, stopped casts and death
  // in the same process. Movement is opt-in; no network traffic is sent.
  const int32 Phase=CastingSeconds>0 ? (Elapsed>20?1:0)
   : bSampling?FMath::Clamp(int32((Now-SampleStartTime)/15),0,3):(Elapsed>20 && Elapsed<35?1:0);
  if(Phase!=WaspPhase)
  {
   WaspPhase=Phase;UE_LOG(LogTemp,Display,TEXT("ACE PerfScene wasps phase=%d"),Phase);
   if(Phase==3)
   {
    FACEObjectMotionState Death;Death.ForwardCommand=ACEMotion::Dead;Death.CurrentStyle=ACEMotion::StanceNonCombat;
    for(TActorIterator<AACEWorldEntityActor> It(World.Get());It;++It)
     if(It->ACEGuid>0x7100F000 && It->ACEGuid<=0x7100F000+Wasps.Num())It->ApplyMotionState(Death);
   }
  }
  if(!FrostBolts.IsEmpty() && !bVolleyImpacted && Now-LastVolley>.45)
  {
   bVolleyImpacted=true;
   for(auto& Bolt:FrostBolts)if(Bolt.IsValid())
   {
    Bolt->ApplyPhysicsVelocity(FVector::ZeroVector);
    Bolt->ApplyPhysicsState(Bolt->PhysicsState|ACEPhysicsState::NoDraw|ACEPhysicsState::Cloaked);
    Bolt->ScriptComponent->PlayEffect(5,1);
   }
  }
  if(bSampling && Phase==1 && !bWaspFlightReported && Now-LastVolley>.2 && !bVolleyImpacted)
  {
   bWaspFlightReported=true;
   for(const auto& Line:ACEFrameDiagnostics::Describe(World.Get(),0))
    UE_LOG(LogTemp,Display,TEXT("ACE PerfScene wasp flight: %s"),*Line);
  }
  if(!FrostBolts.IsEmpty() && Now-LastVolley>2.5)
  {
   for(auto& Bolt:FrostBolts)if(Bolt.IsValid())Bolt->Destroy();
   FrostBolts.Reset();
  }
  if(Phase==3 && !bWaspCorpses && Now-SampleStartTime>47)
  {
   bWaspCorpses=true;
   auto* Client=World->GetGameInstance()->GetSubsystem<UACEClientSubsystem>();
   auto Session=Client->GetSession();
   for(const auto& Wasp:Wasps)
   {
    Session->WorldObjects.Remove(Wasp.Guid);Client->OnObjectDeleted.Broadcast(Wasp.Guid);
    FACEWorldObject Corpse=Wasp;Corpse.Guid+=0x100;Corpse.Name=TEXT("Corpse of White Phyntos Wasp");
    Corpse.ItemType=ACEItemType::Container;Corpse.ObjectDescriptionFlags=ACEObjectDescFlag::Corpse|ACEObjectDescFlag::Openable;
    Corpse.PhysicsState=ACEPhysicsState::Ethereal;
    Session->WorldObjects.Add(Corpse.Guid,Corpse);Client->OnObjectCreated.Broadcast(Corpse);
   }
  }
  if(Phase!=1 || Now-LastVolley<VolleyInterval)return;
  for(auto& Bolt:FrostBolts)if(Bolt.IsValid())Bolt->Destroy();
  FrostBolts.Reset();LastVolley=Now;bVolleyImpacted=false;if(bSampling)++VolleyCount;
  ++LagCastStamp;
  for(TActorIterator<AACEWorldEntityActor> It(World.Get());It;++It)
   if(It->ACEGuid>0x7100F000 && It->ACEGuid<=0x7100F000+Wasps.Num()
    && (It->ACEGuid-0x7100F001+Wasps.Num()-VolleyOffset)%Wasps.Num()<VolleyWasps)
   {
    if(LagLink)LagLink->Queue(FACEWaspLagLink::Cast(It->ACEGuid,LagCastStamp),Now);
    else
    {
     FACEObjectMotionState Cast;Cast.CurrentStyle=ACEMotion::StanceNonCombat;
     Cast.ActionCommand=0x400000D3;Cast.bNewAction=true;It->ApplyMotionState(Cast);
    }
   }
  for(int32 I=0;I<VolleyWasps*3;++I)
  {
   // ACE weenie 1503, used by both Frost Bolt IV and Frost Volley IV.
   FACEWorldObject Bolt;Bolt.Guid=0x71010000+I;Bolt.Name=TEXT("Frost Bolt");
   Bolt.SetupId=0x020003F4;Bolt.SoundTableId=0x20000036;Bolt.PhysicsEffectTableId=0x34000006;
   Bolt.Scale=.4f;Bolt.PhysicsState=166728;Bolt.Position=Wasps[(VolleyOffset+I/3)%Wasps.Num()].Position;
   Bolt.Position.Location+=FVector(0,(I%3-1)*.25,1.2);Bolt.bHasPosition=true;
   Bolt.Velocity=FVector(8,0,0);Bolt.bHasVelocity=true;
   auto* Actor=World->SpawnActor<AACEWorldEntityActor>();Actor->InitializeFromObject(Bolt,100,true);
   Actor->ScriptComponent->PlayEffect(4,1);FrostBolts.Add(Actor);
  }
  VolleyOffset=(VolleyOffset+VolleyWasps)%Wasps.Num();
 }
 // Alternate inside one process to reduce startup/GPU-clock/background noise.
 // This mode is opt-in and applies only to the disconnected swarm fixture.
 int32 CrowdMode=-1;
 TArray<double> CrowdFrames[6];
 double LastFacilityReport=0;
 TArray<double> FacilityFirstPassFrames;
 bool bFacilityFirstPassReported=false;
 void TickFacility(double Elapsed,double Ms)
 {
  if(Scene!=TEXT("facility"))return;
  auto* GI=World->GetGameInstance();auto* Dat=GI->GetSubsystem<UACEDatSubsystem>();
  auto* Client=GI->GetSubsystem<UACEClientSubsystem>();auto Session=Client->GetSession();
  // Start walking immediately after entry instead of warming every room first.
  const double Phase=FMath::Fmod(FMath::Max(0.,Elapsed-1),18.);
  if(Elapsed>=1 && Elapsed<19)FacilityFirstPassFrames.Add(Ms);
  if(Elapsed>=19 && !bFacilityFirstPassReported && !FacilityFirstPassFrames.IsEmpty())
  {
   bFacilityFirstPassReported=true;FacilityFirstPassFrames.Sort();double Total=0;int32 Slow=0;
   for(double Frame:FacilityFirstPassFrames){Total+=Frame;Slow+=Frame>=50;}
   const int32 N=FacilityFirstPassFrames.Num();
   UE_LOG(LogTemp,Display,TEXT("Facility first pass: frames=%d mean=%.3f ms p99=%.3f ms max=%.3f ms frames_over_50ms=%d"),
    N,Total/N,FacilityFirstPassFrames[FMath::Clamp(FMath::CeilToInt(N*.99)-1,0,N-1)],FacilityFirstPassFrames.Last(),Slow);
  }
  // Isolate room streaming/rendering with a deterministic eye/occupancy replay;
  // this fixture does not claim to test keyboard movement or collision.
  const double Travel=Phase<6?Phase/6:Phase<10?1:Phase<16?(16-Phase)/6:0;
  FACEPosition Position=Session->PlayerPosition;Position.Location=FVector(60,-90+32*Travel,6.005);
  Position.Location.Z=.005+6*FMath::Clamp((-65-Position.Location.Y)/10.,0.,1.);
  const FVector Probe=Position.ToUnrealLocation(100)+FVector(0,0,100);
  if(!Dat->IsPointInsideEnvCell(Position.CellId,Probe,100))
  {
   const auto Info=Dat->GetLandblockInfo(0x8A020000);
   if(Info)for(uint32 I=0;I<Info->NumCells;++I)
   {
    const uint32 Id=0x8A020100+I;
    if(Dat->FindEnvCellMesh(Id,100)&&Dat->IsPointInsideEnvCell(Id,Probe,100)){Position.CellId=Id;break;}
   }
  }
  Session->PlayerPosition=Position;Client->OnPositionUpdate.Broadcast(Session->PlayerGuid,Position);
  const double Yaw=Phase>=6&&Phase<10?(Phase-6)*90:Phase>=10&&Phase<16?180:0;
  const FVector Forward=FACEPosition::AceVectorToUnreal(FRotator(0,Yaw,0).RotateVector(FVector(0,1,0)),1);
  Camera->SetActorLocation(Position.ToUnrealLocation(100)-Forward*250+FVector(0,0,190));
  Camera->SetActorRotation(Forward.Rotation());
  if(Elapsed>=1 && Ms>35 && Elapsed-LastFacilityReport>.25)
  {
   LastFacilityReport=Elapsed;
   UE_LOG(LogTemp,Display,TEXT("Facility replay slow frame t=%.2f phase=%.2f pos=%s"),Elapsed,Phase,*Position.Location.ToString());
   for(const auto& Line:ACEFrameDiagnostics::Describe(World.Get(),Ms))UE_LOG(LogTemp,Display,TEXT("Facility replay: %s"),*Line);
  }
 }
 bool Tick()
 {
  if (!World.IsValid() || !Camera.IsValid())
  {
   if (bCompareTreeArt && TreePass == 1) ACELegionsSky::RefreshEnvironment();
   return false;
  }
  // Slate/loading pumps may tick the core ticker more than once per frame.
  if(PreviousFrame==GFrameCounter)return true;
  PreviousFrame=GFrameCounter;
  const double Now=FPlatformTime::Seconds(),Elapsed=Now-StartTime;
  if(!bWorldViewApplied && !WorldViewMode.IsEmpty() && Elapsed>=15)
  {
   // Warm with the world visible first. Compare the former viewport-only switch
   // and the player-facing toggle against the same policy and resident scene.
   auto* GI=World->GetGameInstance();
   bOriginalWorldDisabled=GI->GetGameViewportClient()->bDisableWorldRendering;
   if(WorldViewMode==TEXT("draw-only"))GI->GetGameViewportClient()->bDisableWorldRendering=true;
   else if(WorldViewMode==TEXT("hidden"))GI->GetSubsystem<UACEPluginSubsystem>()->ToggleWorldView();
   bWorldViewApplied=true;
   UE_LOG(LogTemp,Display,TEXT("ACE PerfScene world view %s: viewport disabled=%d"),*WorldViewMode,GI->GetGameViewportClient()->bDisableWorldRendering);
  }
  // The fixture runs in the core ticker after world ticking. Measuring from
  // one callback to the next combines last frame's volley creation with this
  // frame's component ticks. Use engine frame boundaries instead, so a burst
  // spanning two rendered frames is not reported as one larger stall.
  const double Ms=FApp::GetDeltaTime()*1000;
  TickWasps(Now,Elapsed);
  TickPlayerMotion(Elapsed,Ms);
  TickLagTraffic(Now,Elapsed);
  TickFacility(Elapsed,Ms);
  if (Scene==TEXT("marketplace-doorway") && Elapsed>=27 && Elapsed<35)
  {
   // Let temporal GI settle with the doorway out of frame, keeping the eye
   // and room lights fixed. The original view is restored before profiling.
   Camera->SetActorRotation(DoorwayRotation+FRotator(0,105,0));
   if (Elapsed>=32 && !bCapturedDoorwaySide && !FParse::Param(FCommandLine::Get(),TEXT("ACEPerfNoCapture")))
   {
    bCapturedDoorwaySide=true;
    FScreenshotRequest::RequestScreenshot(Directory/TEXT("side.png"),false,false);
   }
  }
  else if (Scene==TEXT("marketplace-doorway") && Elapsed>=35 && !Camera->GetActorRotation().Equals(DoorwayRotation))
   Camera->SetActorRotation(DoorwayRotation);
  // Exercise the same option handler as Alt+V with the room and camera resident.
  // Leave several rendered frames between each switch and its screenshot.
  if (bCheckDoorwayClassic && Elapsed>=36 && Now>=NextDoorwayCheck && DoorwayClassicPhase<4)
  {
   if (DoorwayClassicPhase==0 || DoorwayClassicPhase==2)
    ACERuntimeOptions::ToggleClassicRendering();
   else
   {
    const auto* Method=IConsoleManager::Get().FindConsoleVariable(TEXT("r.DynamicGlobalIlluminationMethod"));
    const auto* Diffuse=IConsoleManager::Get().FindConsoleVariable(TEXT("r.Lumen.DiffuseIndirect.Allow"));
    const TCHAR* Phase=DoorwayClassicPhase==1?TEXT("classic"):TEXT("restored");
    UE_LOG(LogTemp,Display,TEXT("ACE PerfScene doorway %s: classic=%d preference=%.0f method=%d diffuse=%d"),Phase,
     int32(ACERuntimeOptions::ClassicRendering()),ACERuntimeOptions::Get(TEXT("DesktopLumenGI")),
     Method?Method->GetInt():-1,Diffuse?Diffuse->GetInt():-1);
    if (!FParse::Param(FCommandLine::Get(),TEXT("ACEPerfNoCapture")))
     FScreenshotRequest::RequestScreenshot(Directory/(FString(Phase)+TEXT(".png")),false,false);
   }
   ++DoorwayClassicPhase;
   NextDoorwayCheck=Now+4;
  }
  if(FParse::Param(FCommandLine::Get(),TEXT("ACEPerfCameraMotion")))
   Camera->SetActorLocation(CameraOrigin+FVector(8*FMath::Sin(Elapsed),8*FMath::Cos(Elapsed),2*FMath::Sin(2*Elapsed)));
  if(Scene==TEXT("glenden"))
  {
   Camera->SetActorLocation(CameraOrigin+FVector(80*FMath::Sin(Elapsed*.4),80*FMath::Cos(Elapsed*.4),20*FMath::Sin(Elapsed)));
   Camera->SetActorRotation(FRotator(15*FMath::Sin(Elapsed*.5),Elapsed*30,0));
   if(FParse::Param(FCommandLine::Get(),TEXT("ACEPerfGlendenFlash")))
   {
    // Use a fixed eye to isolate changing portal admission from player collision.
    Camera->SetActorLocation(CameraOrigin);
    Camera->SetActorRotation(FRotator(-10,Elapsed*30,0));
    if(Elapsed>20 && Elapsed<32 && Now-LastFlashCapture>.1
     && !FParse::Param(FCommandLine::Get(),TEXT("ACEPerfNoCapture")))
    {
     LastFlashCapture=Now;
     const FString CapturePath=FPaths::ProjectSavedDir()/TEXT("Performance/glenden/flash");
     IFileManager::Get().MakeDirectory(*CapturePath,true);
     FScreenshotRequest::RequestScreenshot(CapturePath/FString::Printf(TEXT("%04d.png"),FlashCapture++),false,false);
    }
   }
  }
  auto* PC=World->GetFirstPlayerController();
  if(auto* Controller=Cast<AACEPlayerController>(PC);Elapsed>15 && Controller && Controller->DatGameplayBinder)
  {
   auto* Binder=Controller->DatGameplayBinder.Get();
   if(bConfigPanel && !bPanelOpened)
   {Binder->ToggleGameplayPanel(TEXT("OptionsPanel_Field"),TEXT("ConfigPage"));bPanelOpened=true;}
   if(bCombatChat && Now-LastChat>.1)
   {
    LastChat=Now;
    for(int32 I=0;I<8;++I)Binder->HandleChatMessage(I%2?TEXT("You evade White Phyntos Wasp!"):TEXT("You resist the spell cast by White Phyntos Wasp"),TEXT(""),0);
   }
  }
  PC->SetViewTarget(bPlayerMotion && bMotionStarted ? Cast<AActor>(PC->GetPawn()) : Camera.Get());
  if(!bControlledView && Elapsed>=5 && bControlResolution)
  {
   // Apply after login preferences have restored the user's ordinary window.
   // This changes only the offline run, not the saved preferences.
   bControlledView=true;
   GEngine->Exec(World.Get(),*FString::Printf(TEXT("r.SetRes %sw"),*PerfResolution));
   if(FParse::Param(FCommandLine::Get(),TEXT("ACEPerfCleanView")))
    if(auto* Controller=Cast<AACEPlayerController>(PC))Controller->SetDesktopInterfaceHidden(true);
  }
  if(Scene==TEXT("effects") && Elapsed>20 && Now-LastEffectTime>2)
  {
   int32 Played=0;
   for(TActorIterator<AACEWorldEntityActor> It(World.Get());It && Played<4;++It)
    if(It->ScriptComponent && It->ACEGuid>=0x7100F001 && It->ACEGuid<=0x7100F020)
    { It->ScriptComponent->PlayScriptId(0x330000D5,1);++Played; }
   LastEffectTime=Now;
  }
  if(!SnowCreatures.IsEmpty() && Elapsed>20 && Now-LastEffectTime>3)
  {
   auto* Client=World->GetGameInstance()->GetSubsystem<UACEClientSubsystem>();
   auto Session=Client ? Client->GetSession() : nullptr;
   if(!Session || Session->PlayerGuid!=0x7100F000 || Session->GetState()!=EACESessionState::InWorld)return false;
   if(SnowPhase==0)
   {
    FACEObjectMotionState Death;Death.ForwardCommand=ACEMotion::Dead;Death.CurrentStyle=ACEMotion::StanceNonCombat;
    for(TActorIterator<AACEWorldEntityActor> It(World.Get());It;++It)
     if(SnowCreatures.ContainsByPredicate([&](const FACEWorldObject& O){return O.Guid==It->ACEGuid;}))It->ApplyMotionState(Death);
   }
   else for(const auto& Creature:SnowCreatures)
   {
    const uint32 Removed=Creature.Guid+(SnowPhase==2?0x100:0);
    Session->WorldObjects.Remove(Removed);Client->OnObjectDeleted.Broadcast(Removed);
    FACEWorldObject Replacement=Creature;
    if(SnowPhase==1)
    {
     Replacement.Guid+=0x100;Replacement.Name=TEXT("Corpse of Snow Tusker");Replacement.ItemType=ACEItemType::Container;
     Replacement.ObjectDescriptionFlags=ACEObjectDescFlag::Corpse|ACEObjectDescFlag::Openable;
     Replacement.PhysicsState=ACEPhysicsState::Ethereal;
    }
    Session->WorldObjects.Add(Replacement.Guid,Replacement);Client->OnObjectCreated.Broadcast(Replacement);
   }
   UE_LOG(LogTemp,Display,TEXT("ACE PerfScene Snow Tusker lifecycle phase=%d"),SnowPhase);
   SnowPhase=(SnowPhase+1)%3;LastEffectTime=Now;
  }
  if(!bWarmupCapture && Elapsed>=(Wasps.IsEmpty()?20:26))
  {
   bWarmupCapture=true;Directory=FPaths::ProjectSavedDir()/TEXT("Performance")/Scene;
   IFileManager::Get().MakeDirectory(*Directory,true);
   if (ColdFrameHandle.IsValid())
   {
    FCoreDelegates::OnEndFrame.Remove(ColdFrameHandle);
    ColdFrameHandle.Reset();
    FString Rows=TEXT("frame,wall_ms\n");
    for (const auto& Frame:ColdFrames) Rows+=FString::Printf(TEXT("%llu,%.3f\n"),Frame.Key,Frame.Value);
    FFileHelper::SaveStringToFile(Rows,*(Directory/TEXT("cold-frames.csv")));
    ColdFrames.Empty();
   }
   // Screenshot readback/encoding is diagnostic work, not gameplay. It can
   // stall for seconds on a first ES3.1 capture, so finish it before sampling.
   if(!FParse::Param(FCommandLine::Get(),TEXT("ACEPerfNoCapture")))
   {
    FACERenderAudit::Collect(World.Get()).Log();
    FScreenshotRequest::RequestScreenshot(Directory/TEXT("scene.png"),true,false);
   }
   return true;
  }
  if(!bSampling && Elapsed>=45 && Now >= ResumeSampleTime && (!bCheckDoorwayClassic || DoorwayClassicPhase==4))
  {
   for (const TCHAR* Name : {TEXT("r.DynamicGlobalIlluminationMethod"),TEXT("r.Lumen.DiffuseIndirect.Allow"),TEXT("r.GenerateMeshDistanceFields"),TEXT("ace.Render.BatchScenerySections")})
    if (auto* C=IConsoleManager::Get().FindConsoleVariable(Name)) UE_LOG(LogTemp,Display,TEXT("ACE PerfScene setting %s=%d"),Name,C->GetInt());
   bSampling=true;SampleStartTime=Now;
   if(!FTraceAuxiliary::IsConnected() && !FParse::Param(FCommandLine::Get(),TEXT("ACEPerfNoTrace")))
   {
    const FString TracePath=Directory/FString::Printf(TEXT("scene-%s.utrace"),*FDateTime::UtcNow().ToString(TEXT("%Y%m%d-%H%M%S")));
    GEngine->Exec(World.Get(),*FString::Printf(TEXT("Trace.File \"%s\" cpu,gpu,frame,bookmark"),*TracePath));
   }
   UE_LOG(LogTemp,Display,TEXT("ACE PerfScene sampling %s"),*Scene);
   if(bCompareRender || (Scene==TEXT("outdoor") && !bCompareTreeArt && FParse::Param(FCommandLine::Get(),TEXT("ACEPerfComparePoses"))))
   {
    PoseSwitches[0]=IConsoleManager::Get().FindConsoleVariable(TEXT("ace.Animation.ConvertedKeyframes"));
    PoseSwitches[1]=IConsoleManager::Get().FindConsoleVariable(TEXT("ace.Animation.RigidPoseUpdates"));
    if(bCompareRender)
    {
     PoseSwitches[2]=IConsoleManager::Get().FindConsoleVariable(TEXT("ace.Render.RigidDepthBatches"));
     PoseSaved[2]=PoseSwitches[2]->GetInt();
    }
    for(int32 I=0;I<2;++I) PoseSaved[I]=PoseSwitches[I]->GetInt();
   }
   LogResources(TEXT("sample_start"));
   return true;
  }
  if(bSampling)
  {
   if(PoseSwitches[0])
   {
    // Alternate all four combinations in balanced forward/reverse order.
    constexpr int32 Variants[]={0,1,3,2,2,3,1,0,1,0,2,3};
    const double Age=Now-SampleStartTime;
    const int32 Block=bCompareRender ? FMath::Clamp(int32(Age/RenderBlockSeconds),0,RenderBlockCount-1) : FMath::Clamp(int32(Age/2.5),0,11);
    const int32 Bits=bCompareRender ? RenderModes[Block] : Variants[Block];
    if(Block!=PoseBlock)
    {
     PoseBlock=Block;
     PoseSwitches[0]->SetWithCurrentPriority(Bits&1);
     PoseSwitches[1]->SetWithCurrentPriority(bCompareRender ? Bits&1 : Bits>>1);
     if(bCompareRender) SetBatchMode(Bits>>1);
     return true;
    }
    // Each variant rebuilds the same proxies. Exclude the transition and GPU queue drain.
    if(bCompareRender && Age-Block*RenderBlockSeconds<.75) return true;
    if(const auto* Costs=ACEProfiling::LastFrameCosts())
    {
     auto& S=PoseSamples[bCompareRender?Block:Bits];
     ++S.Count; S.Wall+=Ms; S.Game+=FPlatformTime::ToMilliseconds(GGameThreadTime);
     S.Render+=FPlatformTime::ToMilliseconds(GRenderThreadTime);
     S.Draws+=GNumDrawCallsRHI[0];
     if(const uint32 Cycles=GDynamicRHI?RHIGetGPUFrameCycles():0)
     {
      ++S.GPUCount; S.GPU+=FPlatformTime::ToMilliseconds(Cycles);
     }
     S.Animation+=FPlatformTime::ToMilliseconds64(Costs->Cycles[uint8(ACEProfiling::EScope::Animation)]);
     S.Visibility+=FPlatformTime::ToMilliseconds64(Costs->Cycles[uint8(ACEProfiling::EScope::Visibility)]);
    }
   }
   if(auto Policy=BenchmarkPolicy.Pin();Policy&&Policy->Running&&Policy->NextDecision!=LastDecisionDeadline)
   {
    LastDecisionDeadline=Policy->NextDecision;
    ++PolicyUpdates;
   }
   if(bWorldViewApplied)
    if(auto* Controller=Cast<AACEPlayerController>(PC);Controller&&Controller->IsDesktopInterfaceHidden())++HiddenInterfaceFrames;
   if(Scene==TEXT("swarm") && FParse::Param(FCommandLine::Get(),TEXT("ACEPerfCompareCrowd")))
   {
    const int32 Block=FMath::Clamp(int32((Now-SampleStartTime)/5),0,5);
    if(CrowdMode!=Block)
    {
     CrowdMode=Block;
     IConsoleManager::Get().FindConsoleVariable(TEXT("ace.Collision.BatchCrowdQueries"))->Set(Block%2,ECVF_SetByCode);
     UE_LOG(LogTemp,Display,TEXT("ACE PerfScene crowd comparison block=%d batch=%d"),Block,Block%2);
     return true; // discard the frame spanning the change
    }
    CrowdFrames[Block].Add(Ms);
   }
   Frames.Add(Ms);
   SamplePrimitives += GNumPrimitivesDrawnRHI[0];
   SampleDraws += GNumDrawCallsRHI[0];
   SampleGameMs += FPlatformTime::ToMilliseconds(GGameThreadTime);
   SampleRenderMs += FPlatformTime::ToMilliseconds(GRenderThreadTime);
   SampleRHIMs += FPlatformTime::ToMilliseconds(GRHIThreadTime);
   if (const uint32 Cycles = GDynamicRHI ? RHIGetGPUFrameCycles() : 0)
   {
    SampleGPUMs += FPlatformTime::ToMilliseconds(Cycles);
    ++GPUTimedFrames;
   }
   if(!Wasps.IsEmpty())WaspFrames[WaspPhase].Add(Ms);
  }
  if(!bSampling || Now-SampleStartTime<SampleDuration())return true;
  if(bPlayerMotion)
  {
   SetMovementKeys(Cast<AACEPlayerController>(PC),{});
   FFileHelper::SaveStringToFile(MovementCSV,*(Directory/TEXT("movement.csv")));
   const FString Motion=FString::Printf(TEXT("{\"wasps\":%d,\"volleys\":%d,\"projectiles\":%d,\"jumps\":%d,\"airborne_frames\":%d,\"frames\":%d,\"travel_m\":%.3f,\"max_jump_height_cm\":%.3f}"),
    Wasps.Num(),VolleyCount,VolleyCount*VolleyWasps*3,JumpCount,AirborneFrames,MovementFrames,TravelCm/100,MaxHeightCm);
   FFileHelper::SaveStringToFile(Motion,*(Directory/TEXT("movement-summary.json")));
   UE_LOG(LogTemp,Display,TEXT("ACE PerfScene movement %s"),*Motion);
  }
  GEngine->Exec(World.Get(),TEXT("Trace.Stop"));
  RestorePoseOptions();
  for(int32 I=0;I<RenderBlockCount;++I)
  {
   const auto& S=PoseSamples[I];
   if(!S.Count) continue;
   if(bCompareRender)
   {
    UE_LOG(LogTemp,Display,TEXT("ACE PerfScene render block=%d poses=%d batches=%d samples=%d animation=%.4f game=%.4f render=%.4f gpu=%.4f wall=%.4f draws=%.1f"),
     I,RenderModes[I]&1,RenderModes[I]>>1,S.Count,S.Animation/S.Count,S.Game/S.Count,S.Render/S.Count,
     S.GPU/FMath::Max(1,S.GPUCount),S.Wall/S.Count,S.Draws/S.Count);
    continue;
   }
   UE_LOG(LogTemp,Display,TEXT("ACE PerfScene poses converted=%d rigid=%d samples=%d animation=%.4f visibility=%.4f game=%.4f wall=%.4f ms"),
    I&1,I>>1,S.Count,S.Animation/S.Count,S.Visibility/S.Count,S.Game/S.Count,S.Wall/S.Count);
  }
  LogResources(TEXT("sample_end"));
  FString CSV=TEXT("frame,wall_ms\n");double Total=0;
  for(int32 I=0;I<Frames.Num();++I){Total+=Frames[I];CSV+=FString::Printf(TEXT("%d,%.6f\n"),I,Frames[I]);}
  FFileHelper::SaveStringToFile(CSV,*(Directory/TEXT("frames.csv")));
  Frames.Sort();
  auto Percentile=[&](double Q){return Frames[FMath::Clamp(FMath::CeilToInt(Frames.Num()*Q)-1,0,Frames.Num()-1)];};
  FVector2D Size;GEngine->GameViewport->GetViewportSize(Size);
  const FString Summary=FString::Printf(TEXT("{\"scene\":\"%s\",\"synthetic\":true,\"width\":%.0f,\"height\":%.0f,\"frames\":%d,\"mean_ms\":%.3f,\"p50_ms\":%.3f,\"p95_ms\":%.3f,\"p99_ms\":%.3f,\"mean_fps\":%.2f}"),
   *Scene,Size.X,Size.Y,Frames.Num(),Total/Frames.Num(),Percentile(.5),Percentile(.95),Percentile(.99),1000*Frames.Num()/Total);
  UE_LOG(LogTemp, Display, TEXT("ACE PerfScene mean RHI work: %.0f primitives, %.0f draws per frame"),
   SamplePrimitives / Frames.Num(), SampleDraws / Frames.Num());
  UE_LOG(LogTemp, Display, TEXT("ACE PerfScene mean thread times: game %.2f ms, render %.2f ms, RHI %.2f ms, GPU %.2f ms (%d GPU samples)"),
   SampleGameMs / Frames.Num(), SampleRenderMs / Frames.Num(), SampleRHIMs / Frames.Num(),
   SampleGPUMs / FMath::Max(1, GPUTimedFrames), GPUTimedFrames);
  FFileHelper::SaveStringToFile(Summary,*(Directory/TEXT("summary.json")));
  if(LagLink)
  {
   const FString Lag=FString::Printf(TEXT("{\"rtt_ms\":%.0f,\"jitter_ms\":%.0f,\"recovery_ms\":%.0f,\"queued\":%u,\"sent\":%u,\"recovered\":%u,\"duplicates\":%u,\"send_errors\":%d,\"peak_buffered\":%d,\"casts_received\":%d,\"corrections_received\":%d,\"correction_errors\":%d,\"largest_correction_cm\":%.3f,\"max_frame_ms\":%.3f}"),
    LagLink->RttMs,LagLink->JitterMs,LagLink->RecoveryMs,LagLink->Queued,LagLink->Sent,LagLink->Recovered,LagLink->Duplicates,
    LagLink->SendErrors,LagPeakBuffered,LagCasts,LagCorrections,LagCorrectionErrors,LagLargestCorrection,Frames.Last());
   FFileHelper::SaveStringToFile(Lag,*(Directory/TEXT("network-lag.json")));
   UE_LOG(LogTemp,Display,TEXT("ACE PerfScene network lag %s"),*Lag);
  }
  if(!Wasps.IsEmpty())
  {
   FString Phases=TEXT("[");
   for(int32 I=0;I<4;++I)
   {
    double Sum=0;for(double Frame:WaspFrames[I])Sum+=Frame;
    WaspFrames[I].Sort();const int32 N=WaspFrames[I].Num();
    const TCHAR* Names[]={TEXT("idle"),TEXT("casting"),TEXT("stopped_casting"),TEXT("death_and_corpses")};
    Phases+=FString::Printf(TEXT("%s{\"phase\":\"%s\",\"frames\":%d,\"mean_ms\":%.3f,\"p99_ms\":%.3f,\"max_ms\":%.3f}"),
     I?TEXT(","):TEXT(""),Names[I],N,Sum/FMath::Max(1,N),N?WaspFrames[I][FMath::Clamp(FMath::CeilToInt(N*.99)-1,0,N-1)]:0,N?WaspFrames[I].Last():0);
   }
   Phases+=TEXT("]");FFileHelper::SaveStringToFile(Phases,*(Directory/TEXT("wasp-phases.json")));
  }
  if(CrowdMode>=0)
  {
   FString Comparison=TEXT("[");
   for(int32 Block=0;Block<6;++Block)
   {
    const auto& Samples=CrowdFrames[Block];double Sum=0;for(double Sample:Samples)Sum+=Sample;
    Comparison+=FString::Printf(TEXT("%s{\"block\":%d,\"batch\":%d,\"frames\":%d,\"mean_ms\":%.6f}"),
     Block?TEXT(","):TEXT(""),Block,Block%2,Samples.Num(),Samples.IsEmpty()?0:Sum/Samples.Num());
   }
   Comparison+=TEXT("]");FFileHelper::SaveStringToFile(Comparison,*(Directory/TEXT("crowd-comparison.json")));
  }
  UE_LOG(LogTemp,Display,TEXT("ACE PerfScene result %s"),*Summary);
  if(bWorldViewApplied)
  {
   if(auto Policy=BenchmarkPolicy.Pin())
   {
    UE_LOG(LogTemp,Display,TEXT("ACE PerfScene hidden policy: running=%d decisions=%d collapsed_frames=%d/%d"),
     Policy->Running,PolicyUpdates,HiddenInterfaceFrames,Frames.Num());
    if(!Policy->Running||PolicyUpdates<2)UE_LOG(LogTemp,Error,TEXT("UCM did not keep advancing during the world view benchmark"));
   }
   auto* GI=World->GetGameInstance();
   if(WorldViewMode==TEXT("draw-only"))GI->GetGameViewportClient()->bDisableWorldRendering=bOriginalWorldDisabled;
   else if(auto* Host=GI->GetSubsystem<UACEPluginSubsystem>();WorldViewMode==TEXT("hidden")&&Host->IsWorldViewHidden())Host->ToggleWorldView();
   bWorldViewApplied=false;
   WorldViewMode.Reset();
   if(FParse::Param(FCommandLine::Get(),TEXT("ACEPerfQuit")))
   {
    FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([RestoredWorld=World,RestoredAt=FPlatformTime::Seconds()](float)
    {
     if(auto* W=RestoredWorld.Get())
     {
      auto* Viewport=W->GetGameInstance()->GetGameViewportClient();
      auto* Controller=Cast<AACEPlayerController>(W->GetFirstPlayerController());
      UE_LOG(LogTemp,Display,TEXT("ACE PerfScene restored view: viewport disabled=%d, primitives=%u, interface_hidden=%d, elapsed=%.3f"),
       Viewport->bDisableWorldRendering,uint32(GNumPrimitivesDrawnRHI[0]),int32(Controller&&Controller->IsDesktopInterfaceHidden()),FPlatformTime::Seconds()-RestoredAt);
      GEngine->Exec(W,TEXT("Quit"));
     }
     return false;
    }),2.f);
    return false;
   }
  }
  if (bCompareTreeArt)
  {
   const bool bShowingTrees = (ACELegionsSky::ActiveEnvironment()->Enabled & ACELegionsSky::Trees) != 0;
   const FString Label = FString::Printf(TEXT("trees-%d-%s"), TreePass + 1, bShowingTrees ? TEXT("ac2") : TEXT("ac1"));
   FFileHelper::SaveStringToFile(Summary, *(Directory / (Label + TEXT(".json"))));
   UE_LOG(LogTemp, Display, TEXT("ACE PerfScene %s %s"), *Label, *Summary);
   if (++TreePass < 3)
   {
    // Swap the artwork in the same loaded town and keep the player's saved choice.
    const float Saved = ACERuntimeOptions::Get(TEXT("LegionsTrees"));
    ACERuntimeOptions::Set(TEXT("LegionsTrees"), (TreePass == 1 ? !bOriginalTrees : bOriginalTrees) ? 1.f : 0.f);
    ACELegionsSky::RefreshEnvironment();
    ACERuntimeOptions::Set(TEXT("LegionsTrees"), Saved);
    Frames.Reset();
    SamplePrimitives = SampleDraws = SampleGameMs = SampleRenderMs = SampleRHIMs = SampleGPUMs = 0;
    GPUTimedFrames = 0;
    bSampling = false;
    ResumeSampleTime = FPlatformTime::Seconds() + 20;
    return true;
   }
  }
  // ProfileGPU enables draw events and can disable threaded rendering and
  // dynamic instancing. Capture only after every timed comparison is complete.
  const bool Quit=FParse::Param(FCommandLine::Get(),TEXT("ACEPerfQuit"));
  if(FParse::Param(FCommandLine::Get(),TEXT("ACEPerfProfileGPU")))
  {
   GEngine->Exec(World.Get(),TEXT("ProfileGPU"));
   if(Quit)
    FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([PendingWorld=World](float)
    {
     if(auto* W=PendingWorld.Get()) GEngine->Exec(W,TEXT("Quit"));
     return false;
    }),2.f);
  }
  else if(Quit)GEngine->Exec(World.Get(),TEXT("Quit"));
  return false;
 }
};
static FAutoConsoleCommandWithWorldAndArgs GACEPerfScene(TEXT("ace.PerfScene"),
 TEXT("Disconnected development benchmark: outdoor, sawato-grove (authored trees), indoor, marketplace-doorway (recall room and adjacent passage), glenden (dungeon camera sweep), facility (Hub stairs/room replay), effects, caul, caul-tower (stationary at 0909000B; -ACEPerfCaulCrowd adds 80 creatures and 32 corpses; -ACEPerfCaulUCM=baseline or optimized includes the crowd and stationary UCM workload), swarm, wasps (idle/cast/stop/death), frozen or frozen-tuskers (spawn/death/corpse cycles). Writes Saved/Performance after 75 seconds (wasps: 105). -ACEPerfOutdoorCrowd=0..32 controls the Yaraq crowd; -ACEPerfOutdoorEquipment adds dyed Celdon, over-robes and held staves; -ACEPerfCompareTrees measures both tree sets and the original again in the same town; -ACEPerfComparePoses alternates keyframe reuse and rigid transforms in the outdoor scene. -ACEPerfCompareRender compares poses and shadow batching over 60 seconds. -ACEPerfProfileGPU captures the warmed render passes after timing ends. -ACEPerfCleanView hides HUD; -ACEPerfResolution=WxH overrides 1920x1080. Wasps: -ACEPerfPlayerMotion exercises keyboard movement/jumps, -ACEPerfWaspCount=32 (1-128), -ACEPerfVolleyInterval=3 (.5-3 seconds), -ACEPerfVolleyWasps limits each staggered volley, -ACEPerfCastingSeconds runs sustained casts instead of phases. -ACEPerfCombatChat floods combat messages; -ACEPerfConfigPanel opens Options."),
 FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&FACEPerformanceScene::Start));
#endif

#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "ACEDatSubsystem.h"
#include "ACEWorldEntityActor.h"
#include "ACECharacterAppearanceComponent.h"
#include "ACEScriptComponent.h"
#include "ProceduralMeshComponent.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACESnowTuskerPerformanceTest, "ACE.Rendering.SnowTuskerLifecycle",
 EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FACESnowTuskerPerformanceTest::RunTest(const FString&)
{
 const auto Values=UWorld::InitializationValues().AllowAudioPlayback(false).RequiresHitProxies(false)
  .CreatePhysicsScene(true).CreateNavigation(false).CreateAISystem(false);
 auto* World=UWorld::CreateWorld(EWorldType::Game,false,NAME_None,nullptr,true,ERHIFeatureLevel::Num,&Values);
 auto& Context=GEngine->CreateNewWorldContext(EWorldType::Game); Context.SetCurrentWorld(World);
 auto* GI=NewObject<UGameInstance>(GEngine); World->SetGameInstance(GI); Context.OwningGameInstance=GI;
 GI->OnWorldChanged(nullptr,World); GI->Init();
 ON_SCOPE_EXIT { GI->Shutdown(); GEngine->DestroyWorldContext(World); World->DestroyWorld(false); };
 auto* Dat=GI->GetSubsystem<UACEDatSubsystem>();
 if(!TestTrue(TEXT("Retail DAT loads"),Dat && Dat->LoadDatDirectory(TEXT("C:/Turbine/Asheron's Call"))))return false;
 // ACE retail Snow Tusker (43592), also used throughout Frozen Valley.
 FACEWorldObject Object; Object.Guid=0x7100A000;ACEPerfApplySnowTusker(Object);
 for(int32 Pass=0;Pass<4;++Pass)
 {
  const uint64 Resolves=Dat->GetTextureResolver()->GetSurfaceResolveCount();
  const double Start=FPlatformTime::Seconds();
  auto* Actor=World->SpawnActor<AACEWorldEntityActor>();Actor->InitializeFromObject(Object,100,true);
  const double Spawned=FPlatformTime::Seconds();
  if(!TestTrue(TEXT("Snow Tusker appearance builds"),Actor->Appearance->HasAppearance()))return false;
  int32 Vertices=0,Sections=0;
  for(int32 P=0;P<Actor->Appearance->GetPartCount();++P)
   if(auto* Part=Cast<UProceduralMeshComponent>(Actor->Appearance->GetPartMesh(P)))
    for(int32 S=0;S<Part->GetNumSections();++S){++Sections;Vertices+=Part->GetProcMeshSection(S)->ProcVertexBuffer.Num();}
  FACEObjectMotionState Death;Death.ForwardCommand=ACEMotion::Dead;Death.CurrentStyle=ACEMotion::StanceNonCombat;
  Actor->ApplyMotionState(Death);
  for(int32 Frame=0;Frame<180;++Frame)
  {Actor->Appearance->TickComponent(1.f/60,LEVELTICK_All,nullptr);Actor->ScriptComponent->TickComponent(1.f/60,LEVELTICK_All,nullptr);}
  const double Died=FPlatformTime::Seconds();
  FACEWorldObject Corpse=Object;Corpse.Guid+=100;Corpse.Name=TEXT("Corpse of Snow Tusker");Corpse.ItemType=ACEItemType::Container;
  Corpse.ObjectDescriptionFlags=ACEObjectDescFlag::Corpse|ACEObjectDescFlag::Openable;Corpse.PhysicsState=ACEPhysicsState::Ethereal;
  auto* Body=World->SpawnActor<AACEWorldEntityActor>();Body->InitializeFromObject(Corpse,100,true);
  const double BodyBuilt=FPlatformTime::Seconds();
  TestTrue(TEXT("Corpse retains the Snow Tusker model"),Body->Appearance->HasAppearance());
  for(int32 Frame=0;Frame<180;++Frame)Body->Appearance->TickComponent(1.f/60,LEVELTICK_All,nullptr);
  const double Finished=FPlatformTime::Seconds();
  TestEqual(TEXT("Tusker retains its authored multipart setup"),Actor->Appearance->GetPartCount(),25);
  TestEqual(TEXT("Optimization preserves the complete drawing geometry"),Vertices,7753);
  TestTrue(TEXT("Corpse remains an openable object"),Body->IsCorpse() && Body->IsOpenable());
  if(Pass>0)TestEqual(TEXT("Warm creature and corpse spawns do not re-resolve decoded pixels"),Dat->GetTextureResolver()->GetSurfaceResolveCount(),Resolves);
  AddInfo(FString::Printf(TEXT("SnowTusker pass=%d parts=%d sections=%d vertices=%d spawn=%.3fms death180=%.3fms corpse=%.3fms corpse180=%.3fms surfaceResolves=%llu emitters=%d"),
   Pass,Actor->Appearance->GetPartCount(),Sections,Vertices,(Spawned-Start)*1000,(Died-Spawned)*1000,
   (BodyBuilt-Died)*1000,(Finished-BodyBuilt)*1000,Dat->GetTextureResolver()->GetSurfaceResolveCount()-Resolves,Actor->ScriptComponent->ActiveEmitters.Num()));
  Actor->Destroy();Body->Destroy();++Object.Guid;
 }
 return !HasAnyErrors();
}
#endif
