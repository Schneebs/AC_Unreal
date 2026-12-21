#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "ACETestDatDirectory.h"
#include "ACEWorldEntityActor.h"
#include "ACEDatSubsystem.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "Components/BoxComponent.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACERemoteSupportTest,"ACE.RetailParity.RemoteSupport",
 EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FACERemoteSupportTest::RunTest(const FString&)
{
 const auto Values=UWorld::InitializationValues().AllowAudioPlayback(false).RequiresHitProxies(false)
  .CreatePhysicsScene(true).CreateNavigation(false).CreateAISystem(false);
 auto* World=UWorld::CreateWorld(EWorldType::Game,false,NAME_None,nullptr,true,ERHIFeatureLevel::Num,&Values);
 auto& Context=GEngine->CreateNewWorldContext(EWorldType::Game);
 auto* GI=NewObject<UGameInstance>(GEngine);World->SetGameInstance(GI);
 Context.SetCurrentWorld(World);Context.OwningGameInstance=GI;GI->OnWorldChanged(nullptr,World);GI->Init();
 auto* Dat=GI->GetSubsystem<UACEDatSubsystem>();
 TestTrue(TEXT("Retail player body DAT loads"),Dat->LoadDatDirectory(ACETestDatDirectory()));
 // Two v186 reports gave the same visible feet (88.4791) while the received
 // non-contact Z climbed from 143.652 to 155.679. Replay both entry paths:
 // a descriptor at the observed feet, and an already cached airborne F748.
 {
  FACEWorldObject Player;Player.SetupId=0x02000001;Player.MotionTableId=0x09000001;
  Player.bIsPlayer=true;Player.ItemType=ACEItemType::Creature;Player.PhysicsState=0x00400408;
  Player.bHasPosition=true;Player.Position.CellId=static_cast<int32>(0xA9B40003u);
  Player.Position.Location=FVector(17.6855,53.3008,88.4791);
  const FVector Feet=Player.Position.ToUnrealLocation(100);
  float Terrain=0;
  if(TestTrue(TEXT("Reported cell has outdoor DAT support"),Dat->GetOrBuildLandblockMesh(0xA9B40000u,100)
   && Dat->SampleOutdoorGroundZ(Feet.X,Feet.Y,100,Terrain)))
  {
   for(bool Cached:{false,true})
   {
    Player.Position.bHasContactState=Cached;
    Player.Position.Location.Z=Cached?143.652:88.4791;
    auto* Actor=World->SpawnActor<AACEWorldEntityActor>();Actor->InitializeFromObject(Player,100,false);
    const FVector Start=Actor->GetActorLocation();
    FACEPosition Update=Player.Position;Update.bHasContactState=true;Update.Location.Z=143.652;
    Actor->ApplyACEPosition(Update);
    Actor->Tick(1.f/30);
    TestTrue(TEXT("The first quantum at rest accelerates without translating"),
     Actor->GetActorLocation().Equals(Start,.01)&&FMath::IsNearlyEqual(Actor->AcePhysicsVelocity.Z,-9.8/30,.001));
    for(int Frame=1;Frame<15;++Frame)Actor->Tick(1.f/30);
    TestTrue(TEXT("An unsupported remote falls from rest without chasing the packet height"),
     Actor->GetActorLocation().Equals(Start-FVector(0,0,490*(.25-1./900)),.1));
    Update.Location.Z=155.679;Actor->ApplyACEPosition(Update);
    for(int Frame=0;Frame<300;++Frame)Actor->Tick(1.f/60);
    const FVector End=Actor->GetActorLocation();
    AddInfo(FString::Printf(TEXT("A9B4 replay: start %.4f, terrain %.4f, end %.4f"),Start.Z/100,Terrain/100,End.Z/100));
    TestTrue(TEXT("Caster settles at the local floor without waiting for a grounded packet"),
     End.Equals(FVector(Feet.X,Feet.Y,Terrain+1),1.)&&!Actor->bHavePhysicsVelocity);
    Actor->ApplyACEPosition(Update);
    TestTrue(TEXT("Another airborne sample leaves a resting caster asleep"),
     Actor->GetActorLocation().Equals(End,.01)&&!Actor->IsActorTickEnabled());
    Actor->Destroy();
   }
  }
 }
 FACEPosition P;P.CellId=0x016C0101;P.Location=FVector(50,50,100);P.bIsGrounded=true;
 const FVector Origin=P.ToUnrealLocation(100);
 TArray<AActor*> Geometry;
 auto Box=[&](FVector Center,FVector Extent)
 {
  auto* A=World->SpawnActor<AActor>();auto* C=NewObject<UBoxComponent>(A);A->SetRootComponent(C);
  C->SetBoxExtent(Extent);C->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
  C->SetCollisionObjectType(ECC_WorldStatic);C->SetCollisionResponseToAllChannels(ECR_Block);
  C->RegisterComponent();A->SetActorLocation(Origin+Center);Geometry.Add(A);return A;
 };
 {
  // A room with a deep drop is different from a missing room. The
  // character must fall without a ray hit at the placement elevation.
  auto* Floor=Box(FVector(0,0,-10),FVector(400,400,10));
  auto* Platform=Box(FVector(0,0,290),FVector(400,400,10));
  FACEWorldObject Player;Player.SetupId=0x02000001;Player.bIsPlayer=true;Player.ItemType=ACEItemType::Creature;
  Player.PhysicsState=ACEPhysicsState::Gravity;Player.bHasPosition=true;Player.Position=P;
  Player.Position.bIsGrounded=false;Player.Position.Location.Z+=12;
  Player.Position.bHasTeleportSequence=true;Player.Position.TeleportSequence=7;
  auto* Actor=World->SpawnActor<AACEWorldEntityActor>();Actor->InitializeFromObject(Player,100,false);
  const FVector Start=Actor->GetActorLocation();
  Actor->Tick(.5f);
  TestTrue(TEXT("Long frame splits into .2, .2 and .1 second quanta"),FMath::IsNearlyEqual(Actor->GetActorLocation().Z,Start.Z-102.9,.1));
  Actor->ApplyPhysicsVelocity(FVector::ZeroVector);
  TestTrue(TEXT("Zero velocity above the floor does not imply contact"),Actor->bHavePhysicsVelocity);
  for(int I=0;I<5;++I)Actor->Tick(.5f);
  const FVector Landed=Actor->GetActorLocation();
  TestTrue(TEXT("Remote player lands on a raised platform"),Landed.Equals(Origin+FVector(0,0,301.5),1)&&!Actor->bHavePhysicsVelocity);
  FACEPosition Air=Player.Position;Air.bHasContactState=true;Air.Location.Z+=30;
  Air.CellId++;
  Actor->ApplyACEPosition(Air);Actor->Tick(.25f);
  TestTrue(TEXT("An airborne packet cannot change supported feet or their cell"),
   Actor->GetActorLocation().Equals(Landed,.01)&&Actor->GetLastAceCellId()==P.CellId);
  Air.TeleportSequence++;
  Actor->ApplyACEPosition(Air);
  TestTrue(TEXT("A new teleport places the body and checks contact again"),
   Actor->GetActorLocation().Equals(Air.ToUnrealLocation(100),.01)&&Actor->bHavePhysicsVelocity);
  Actor->Destroy();

  Player.PhysicsState=ACEPhysicsState::Gravity|ACEPhysicsState::Hidden;
  Actor=World->SpawnActor<AACEWorldEntityActor>();Actor->InitializeFromObject(Player,100,false);
  Actor->Tick(.5f);
  TestTrue(TEXT("Hidden players do not advance physics"),Actor->GetActorLocation().Equals(Start,.01)&&Actor->AcePhysicsVelocity.IsZero());
  Actor->ApplyPhysicsState(ACEPhysicsState::Gravity);Actor->Tick(.5f);
  TestTrue(TEXT("Revealing the player resumes gravity"),Actor->GetActorLocation().Z<Start.Z-100);
  Actor->Destroy();

  Player.PhysicsState=0;
  Actor=World->SpawnActor<AACEWorldEntityActor>();Actor->InitializeFromObject(Player,100,false);
  Actor->Tick(.5f);
  TestTrue(TEXT("Remote player without gravity retains authored height"),Actor->GetActorLocation().Equals(Start,.01));
  Actor->Destroy();

  Player.PhysicsState=ACEPhysicsState::Gravity;
  Player.Position.Location.Z=P.Location.Z+3.1;
  Actor=World->SpawnActor<AACEWorldEntityActor>();Actor->InitializeFromObject(Player,100,false);
  TestTrue(TEXT("A support within the DAT step-down distance seats a new player immediately"),
   Actor->GetActorLocation().Equals(Landed,1)&&!Actor->bHavePhysicsVelocity);
  Actor->Destroy();
  Platform->Destroy();Floor->Destroy();Geometry.Reset();
 }
 Box(FVector(0,0,-10),FVector(400,1200,10));
 // Four 20 cm risers, within the actual player's DAT step height. A full
 // width wall/ceiling fixture below ensures step-up never bypasses solids.
 for(int I=0;I<4;++I)Box(FVector(0,200+I*180,10+I*10),FVector(400,90,10+I*10));
 for(int FPS:{30,90,144})for(int Direction:{1,-1})
 {
  FACEWorldObject O;O.SetupId=0x02000001;O.bIsPlayer=true;O.ItemType=ACEItemType::Creature;
  O.PhysicsState=ACEPhysicsState::Gravity;
  O.bHasPosition=true;O.Position=P;O.Position.Location.Y+=(Direction>0?-1.f:8.f);
  O.Position.Location.Z+=Direction>0?0:.8f;
  auto* Walker=World->SpawnActor<AACEWorldEntityActor>();Walker->InitializeFromObject(O,100,false);
  Walker->RemoteMotion.bMoving=true;Walker->RemoteMotion.Forward=Direction;
  Walker->RemoteMotion.ForwardUnitsPerSecond=4*Direction;
  const FVector Start=Walker->GetActorLocation();double MaxPenetration=0;
  for(int I=0;I<FPS*2;++I)
  {
   Walker->Tick(1.f/FPS);
   // Actual lower sphere may extend over a tread while its center is still
   // outside it. Compare against every riser, not merely a center floor ray.
   const FVector Feet=Walker->GetActorLocation()-Origin;
   const double Radius=Walker->MovementSweepRadius;
   const FVector Center=Feet+FVector(0,0,Walker->MovementBodyOffsetZ-Walker->MovementHalfHeight+Radius);
   for(int S=0;S<4;++S)
   {
    const FBox Tread(FVector(-400,110+S*180,0),FVector(400,290+S*180,20+S*20));
    MaxPenetration=FMath::Max(MaxPenetration,Radius-FMath::Sqrt(Tread.ComputeSquaredDistanceToPoint(Center)));
   }
  }
  const double Travel=(Walker->GetActorLocation().Y-Start.Y)*Direction;
  AddInfo(FString::Printf(TEXT("Remote stairs %d FPS direction %d: %.2f cm travel, %.3f cm penetration"),FPS,Direction,Travel,MaxPenetration));
  TestTrue(TEXT("Remote walks the stairs without waiting for a corrective packet"),Travel>700);
  TestTrue(TEXT("Displayed lower sphere stays out of stair risers"),MaxPenetration<1.0);
  Walker->Destroy();
 }
 for(auto* A:Geometry)A->Destroy();Geometry.Reset();
 Box(FVector(0,0,-10),FVector(400,2000,10));
 FACEWorldObject O;O.SetupId=0x02000001;O.bIsPlayer=true;O.ItemType=ACEItemType::Creature;O.bHasPosition=true;O.Position=P;
 O.PhysicsState=ACEPhysicsState::Gravity;
 auto* Walker=World->SpawnActor<AACEWorldEntityActor>();Walker->InitializeFromObject(O,100,false);
 // Warm geometry and compare the same collision path before/after. Isolated
 // CPU timings are informational; correctness has no machine-speed threshold.
 for(int Phase=0;Phase<4;++Phase)
 {
  const double Begin=FPlatformTime::Seconds();FVector Result;
  for(int I=0;I<3000;++I)Result=Walker->ResolvePredictedMovement(Origin+FVector(0,0,1),Origin+FVector(0,4,1));
  AddInfo(FString::Printf(TEXT("Remote supported step phase %d: %.3f us/call, result %s"),Phase,
   (FPlatformTime::Seconds()-Begin)*1.e6/3000,*(Result-Origin).ToString()));
  // Human lower sphere radius .48, center .475: root contact is .5 cm
  // above the plane, plus the 1 cm collision clearance.
  TestTrue(TEXT("Flat supported step preserves velocity"),Result.Equals(Origin+FVector(0,4,1.5),.1));
 }
 Walker->Destroy();
 for(bool LowCeiling:{false,true})
 {
  auto* Obstacle=Box(FVector(0,200,LowCeiling?10:150),FVector(400,90,LowCeiling?10:150));
  AActor* Ceiling=LowCeiling?Box(FVector(0,250,195),FVector(400,300,10)):nullptr;
  // Include the reported 2-5 FPS hitch interval: repeated blocked substeps
  // must still stop at the wall without climbing it or bypassing headroom.
  for(int FPS:{2,5,30,90,144})
  {
   auto* Blocked=World->SpawnActor<AACEWorldEntityActor>();Blocked->InitializeFromObject(O,100,false);
   Blocked->RemoteMotion.bMoving=true;Blocked->RemoteMotion.Forward=1;Blocked->RemoteMotion.ForwardUnitsPerSecond=4;
   for(int I=0;I<FPS;++I)Blocked->Tick(1.f/FPS);
   const FVector Final=Blocked->GetActorLocation()-Origin;
   TestTrue(LowCeiling?TEXT("A valid riser cannot bypass low headroom"):TEXT("Step-up cannot cross a full-height wall"),Final.Y<100 && Final.Z<2);
   Blocked->Destroy();
  }
  Obstacle->Destroy();if(Ceiling)Ceiling->Destroy();
 }
 for(auto* A:Geometry)if(IsValid(A))A->Destroy();
 GI->Shutdown();GEngine->DestroyWorldContext(World);World->DestroyWorld(false);return true;
}
#endif
