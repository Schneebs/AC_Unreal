#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "ACEDatSubsystem.h"
#include "ACETestDatDirectory.h"
#include "ACEClientSubsystem.h"
#include "ACEWorldPresenterComponent.h"
#include "ACETerrainPresenterComponent.h"
#include "ACEWorldEntityActor.h"
#include "ACELandblockActor.h"
#include "ACEEnvCellActor.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Components/BoxComponent.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACESpawnSupportTest, "ACE.RetailParity.SpawnSupport",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FACESpawnSupportTest::RunTest(const FString&)
{
    const auto Values=UWorld::InitializationValues().AllowAudioPlayback(false).CreatePhysicsScene(true)
        .CreateNavigation(false).CreateAISystem(false);
    auto* World=UWorld::CreateWorld(EWorldType::Game,false,NAME_None,nullptr,true,ERHIFeatureLevel::Num,&Values);
    auto& Context=GEngine->CreateNewWorldContext(EWorldType::Game); Context.SetCurrentWorld(World);
    auto* GI=NewObject<UGameInstance>(GEngine); World->SetGameInstance(GI); Context.OwningGameInstance=GI;
    GI->OnWorldChanged(nullptr,World); GI->Init();
    ON_SCOPE_EXIT { GI->Shutdown(); GEngine->DestroyWorldContext(World); World->DestroyWorld(false); };
    auto* Dat=GI->GetSubsystem<UACEDatSubsystem>();
    auto* Owner=World->SpawnActor<AActor>();
    auto* Terrain=NewObject<UACETerrainPresenterComponent>(Owner);
    Owner->AddInstanceComponent(Terrain); Terrain->RegisterComponent();
    Terrain->bHasKnownCell=true; Terrain->LastKnownCellId=0x7D640014;
    auto* Presenter=NewObject<UACEWorldPresenterComponent>(Owner);
    Owner->AddInstanceComponent(Presenter); Presenter->RegisterComponent();
    Presenter->Client=GI->GetSubsystem<UACEClientSubsystem>();
    FACEWorldObject Statue; Statue.Guid=0x77D64033; Statue.SetupId=0x020007DD;
    Statue.ItemType=0x2000; Statue.PhysicsState=0x418;
    Statue.ObjectDescriptionFlags=0x14; Statue.bHasPosition=true;
    Statue.Position.CellId=0x7D640014; Statue.Position.Location=FVector(60,84,50);
    Presenter->HandleObjectCreated(Statue); Presenter->DrainPendingSpawns();
    TestNull(TEXT("Cold spawn waits for DAT physics metadata"),Presenter->FindEntityActor(Statue.Guid));
    TestEqual(TEXT("Cold spawn is retained"),Presenter->PendingSpawns.Num(),1);
    if(!TestTrue(TEXT("Retail DAT opens"),Dat->LoadDatDirectory(ACETestDatDirectory()))) return false;
    Dat->SetLightweightStreaming(false);
    Dat->GetOrBuildLandblockMesh(0x7D640000,100);
    float GroundZ=0;
    const FVector XY=Statue.Position.ToUnrealLocation(100);
    if(!TestTrue(TEXT("Yaraq terrain samples before scenery is resident"),Dat->SampleOutdoorGroundZ(XY.X,XY.Y,100,GroundZ))) return false;
    Statue.Position.Location.Z=(GroundZ+500)/100;
    Presenter->HandleObjectCreated(Statue); Presenter->DrainPendingSpawns();
    auto* Entity=Presenter->FindEntityActor(Statue.Guid);
    if(!TestNotNull(TEXT("Archive completion creates queued statue"),Entity)) return false;
    TestTrue(TEXT("Statue has authored movement spheres"),!Entity->MovementSpheresAc.IsEmpty());
    TestTrue(TEXT("Statue starts gravity even with zero initial velocity"),Entity->bHavePhysicsVelocity);
    TestTrue(TEXT("Presenter supplies collision residency source"),Entity->PlacementTerrain.Get()==Terrain);
    const FVector Start=Entity->GetActorLocation();
    for(int I=0;I<120;++I) Entity->Tick(.1f);
    TestTrue(TEXT("Delayed outdoor scenery never lets statue sink to terrain"),Entity->GetActorLocation().Equals(Start,.01));
    TestTrue(TEXT("Waiting does not accumulate fall velocity"),Entity->AcePhysicsVelocity.IsNearlyZero());

    Dat->GetOrBuildLandblockMesh(0x7D640000,100);
    auto* Land=World->SpawnActor<AACELandblockActor>();
    if(!TestTrue(TEXT("Yaraq loads"),Land->LoadLandblock(0x7D640000,100))) return false;
    Terrain->Spawned.Add(int32(0x7D640000),Land);
    const double Deadline=FPlatformTime::Seconds()+30;
    while(!Land->IsPlacementCollisionReady() && FPlatformTime::Seconds()<Deadline)
    { ++GFrameCounter; Land->Tick(.016f); FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread); FPlatformProcess::Sleep(.001f); }
    if(!TestTrue(TEXT("Authored scenery and collision finish loading"),Terrain->IsObjectCellCollisionReady(Statue.Position.CellId))) return false;

    // Hold a late authored table/pedestal separately from the already resident
    // heightfield. RegionDesc flora must not hold up object physics.
    AACELandblockActor::FPendingScenery Pending; Pending.ModelId=0x02000162;
    Land->PendingScenery.Add(Pending);
    TestFalse(TEXT("Resident terrain alone is insufficient for prop placement"),Terrain->IsObjectCellCollisionReady(Statue.Position.CellId));
    // Both independent fixtures use the platform center. The statue is a
    // blocking body at exactly the player origin until its own fall begins.
    Entity->SetActorEnableCollision(false);
    FACEWorldObject Player;
    Player.Guid=0x50000005; Player.bIsPlayer=true; Player.ItemType=ACEItemType::Creature;
    Player.SetupId=0x02000001; Player.PhysicsState=ACEPhysicsState::Gravity;
    Player.bHasPosition=true; Player.Position=Statue.Position;
    Player.bHasPhysicsTimestamps=true;
    Player.PhysicsTimestamps[ACEPhysicsTimeStamp::Teleport]=65535;
    FACEPosition Air=Player.Position; Air.bHasContactState=true; Air.bHasTeleportSequence=true;
    Air.TeleportSequence=65535; Air.Location.Z+=10;
    Presenter->HandleObjectCreated(Player);
    Presenter->HandlePositionUpdate(Player.Guid,Air);
    Presenter->DrainPendingSpawns();
    auto* Remote=Presenter->FindEntityActor(Player.Guid);
    if(!TestNotNull(TEXT("Player descriptor reaches the presenter"),Remote)) return false;
    TestTrue(TEXT("With no resident cell even a non-contact update replaces the stored frame"),
        Remote->GetActorLocation().Equals(Air.ToUnrealLocation(100),.01));
    Air.Location.Z-=10;
    Presenter->HandlePositionUpdate(Player.Guid,Air);
    for(int I=0;I<60;++I) Remote->Tick(.1f);
    TestTrue(TEXT("Player placement waits for cell collision without timing out"),
        Remote->bPendingGroundClamp && Remote->GetActorLocation().Equals(Start,.01)
        && Remote->IsHidden() && !Remote->GetActorEnableCollision());
    for(int I=0;I<60;++I) Entity->Tick(.1f);
    TestTrue(TEXT("Late authored support keeps original server position"),Entity->GetActorLocation().Equals(Start,.01));
    Land->PendingScenery.Last().bRegionDesc=true;
    TestTrue(TEXT("Decorative flora does not block settling"),Terrain->IsObjectCellCollisionReady(Statue.Position.CellId));
    Land->PendingScenery.Pop();
    auto* Support=World->SpawnActor<AActor>(); auto* Box=NewObject<UBoxComponent>(Support);
    Support->SetRootComponent(Box); Box->SetBoxExtent(FVector(200,200,10));
    Box->SetCollisionEnabled(ECollisionEnabled::QueryOnly); Box->SetCollisionObjectType(ECC_WorldStatic);
    Box->SetCollisionResponseToAllChannels(ECR_Block); Box->RegisterComponent();
    const float SurfaceZ=GroundZ+300;
    Support->SetActorLocation(FVector(Start.X,Start.Y,SurfaceZ-10));
    // The Yaraq building shell initially overlaps the upper player sphere
    // by 3 cm. Neither that ceiling nor the unobstructed center ray is a
    // valid landing. The lower sphere must reach the late platform.
    for(int I=0;I<60;++I) Remote->Tick(.1f);
    AddInfo(FString::Printf(TEXT("Streamed player height over platform %.3f cm, waiting=%d falling=%d"),
        Remote->GetActorLocation().Z-SurfaceZ,Remote->bPendingGroundClamp,Remote->bHavePhysicsVelocity));
    TestTrue(TEXT("Resident cell releases player onto late platform without a position packet"),
        !Remote->bPendingGroundClamp && !Remote->bHavePhysicsVelocity && !Remote->IsHidden()
        && Remote->GetActorEnableCollision()
        && FMath::IsNearlyEqual(Remote->GetActorLocation().Z,double(SurfaceZ)+1.5,1.));
    Presenter->HandleObjectDeleted(Player.Guid);
    Air.Location.Z+=10;
    Presenter->HandleObjectCreated(Player);
    Presenter->HandlePositionUpdate(Player.Guid,Air);
    Presenter->DrainPendingSpawns();
    Remote=Presenter->FindEntityActor(Player.Guid);
    if(!TestNotNull(TEXT("Player loads in resident cell"),Remote)) return false;
    TestTrue(TEXT("Resident queued player starts at the descriptor, ignoring a later airborne sample"),
        Remote->GetActorLocation().Equals(Start,.01));
    Presenter->HandleObjectDeleted(Player.Guid);
    Presenter->HandleObjectCreated(Player);
    Air.TeleportSequence=0;
    Presenter->HandlePositionUpdate(Player.Guid,Air);
    Air.Location.Z+=10;
    Presenter->HandlePositionUpdate(Player.Guid,Air);
    Presenter->DrainPendingSpawns();
    Remote=Presenter->FindEntityActor(Player.Guid);
    if(!TestNotNull(TEXT("Teleported player loads"),Remote)) return false;
    TestTrue(TEXT("Queued teleport wraps once and ignores the next airborne position"),
        Remote->GetActorLocation().Equals(Start+FVector(0,0,1000),.01));
    Presenter->HandleObjectDeleted(Player.Guid);
    Entity->SetActorEnableCollision(true);
    float Bottom=MAX_flt; for(const auto& S:Entity->MovementSpheresAc) Bottom=FMath::Min(Bottom,S.Z-S.W);
    const float ExpectedZ=SurfaceZ-Bottom*100+1;
    for(int FPS:{5,30,144})
    {
        Entity->InitializeFromObject(Statue,100,false);
        for(int I=0;I<FPS*3;++I) Entity->Tick(1.f/FPS);
        TestTrue(TEXT("Statue lands on support at all frame rates"),FMath::IsNearlyEqual(Entity->GetActorLocation().Z,double(ExpectedZ),.1));
        TestFalse(TEXT("Contact retires gravity rather than falling through support"),Entity->bHavePhysicsVelocity);
    }
    Entity->Destroy();

    // Stream the actual landblock and scenery from the caster report, with
    // the player descriptor arriving before landscape collision.
    constexpr uint32 Block=0xA9B40000u;
    Player.Position.CellId=static_cast<int32>(Block|3);
    Player.Position.Location=FVector(17.6855,53.3008,88.4791);
    Player.PhysicsState=0x00400408;
    Terrain->LastKnownCellId=Player.Position.CellId;
    Presenter->HandleObjectCreated(Player);
    Presenter->DrainPendingSpawns();
    Remote=Presenter->FindEntityActor(Player.Guid);
    if(!TestNotNull(TEXT("Caster is queued before the landscape loads"),Remote)) return false;
    TestTrue(TEXT("Caster waits for the landscape"),Remote->bPendingGroundClamp && Remote->IsHidden());
    auto* Temple=World->SpawnActor<AACELandblockActor>();
    Dat->GetOrBuildLandblockMesh(Block,100);
    if(!TestTrue(TEXT("Reported landscape loads"),Temple->LoadLandblock(Block,100))) return false;
    Terrain->Spawned.Add(static_cast<int32>(Block),Temple);
    const double TempleDeadline=FPlatformTime::Seconds()+30;
    while(!Temple->IsPlacementCollisionReady() && FPlatformTime::Seconds()<TempleDeadline)
    { ++GFrameCounter; Temple->Tick(.016f); FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread); FPlatformProcess::Sleep(.001f); }
    if(!TestTrue(TEXT("Caster landscape is resident"),Terrain->IsObjectCellCollisionReady(Player.Position.CellId))) return false;
    Air=Player.Position; Air.bHasContactState=true;
    for(double Z:{143.652,155.679})
    {
        Remote->Tick(1.f/60);
        Air.Location.Z=Z;
        Presenter->HandlePositionUpdate(Player.Guid,Air);
        for(int I=0;I<180;++I) Remote->Tick(1.f/60);
        AddInfo(FString::Printf(TEXT("A9B4 streamed caster after %.4f: %.4f"),Z,Remote->GetActorLocation().Z/100));
        TestTrue(TEXT("Caster lands on the road in the streamed landscape"),
            !Remote->IsHidden() && !Remote->bHavePhysicsVelocity && FMath::IsNearlyEqual(Remote->GetActorLocation().Z,7801.,1.));
    }
    Presenter->HandleObjectDeleted(Player.Guid);
    Terrain->LastKnownCellId=Statue.Position.CellId;

    FACEWorldObject Loose=Statue; Loose.Guid+=1; Loose.SetupId=0x0200017C;
    Loose.ItemType=ACEItemType::Caster; Loose.ObjectDescriptionFlags=0; Loose.PhysicsState=ACEPhysicsState::Gravity;
    auto* Dropped=World->SpawnActor<AACEWorldEntityActor>(); Dropped->PlacementTerrain=Terrain;
    Dropped->InitializeFromObject(Loose,100,false);
    const double AirZ=Dropped->GetActorLocation().Z;
    TestTrue(TEXT("A loose item receives its physics metadata on the first spawn"),!Dropped->MovementSpheresAc.IsEmpty());
    for(int I=0;I<180;++I) Dropped->Tick(1.f/60);
    TestTrue(TEXT("Zero-velocity loose item falls instead of remaining suspended"),Dropped->GetActorLocation().Z<AirZ-50);
    TestTrue(TEXT("Loose item rests above its support"),Dropped->GetActorLocation().Z>=SurfaceZ-1);
    Dropped->Destroy();

    // Exercise actual Academy room/furniture residency as well as outdoors.
    constexpr uint32 Cell=0x8C04023C;
    TestFalse(TEXT("An absent indoor cell cannot support props"),Terrain->IsObjectCellCollisionReady(Cell));
    FACEPosition Indoor; Indoor.CellId=Cell;
    Dat->GetOrBuildEnvCellMesh(Cell,100);
    auto* Room=World->SpawnActor<AACEEnvCellActor>();
    if(!TestTrue(TEXT("Academy room loads"),Room->LoadEnvCell(Cell,Indoor.ToUnrealLocation(100),100))) return false;
    Terrain->SpawnedEnvCells.Add(int32(Cell),Room); Room->EnsureStaticObjectsQueued(); Room->SetEnvCellCollisionActive(true);
    TestTrue(TEXT("Academy has pending furniture"),Room->HasPendingStaticObjects());
    TestFalse(TEXT("Room floor is not enough while its table is queued"),Terrain->IsObjectCellCollisionReady(Cell));
    const double RoomDeadline=FPlatformTime::Seconds()+20;
    while(!Terrain->IsObjectCellCollisionReady(Cell) && FPlatformTime::Seconds()<RoomDeadline)
    { ++GFrameCounter; Room->Tick(.016f); FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread); FPlatformProcess::Sleep(.001f); }
    TestTrue(TEXT("Room props can settle once furniture collision is ready"),Terrain->IsObjectCellCollisionReady(Cell));

    auto LoadRoom=[&](int32 RoomId) -> AACEEnvCellActor*
    {
        FACEPosition Origin; Origin.CellId=RoomId;
        Terrain->LastKnownCellId=RoomId;
        Dat->GetOrBuildEnvCellMesh(RoomId,100);
        auto* Hall=World->SpawnActor<AACEEnvCellActor>();
        if(!Hall || !Hall->LoadEnvCell(RoomId,Origin.ToUnrealLocation(100),100)) return nullptr;
        Terrain->SpawnedEnvCells.Add(RoomId,Hall);
        Hall->EnsureStaticObjectsQueued(); Hall->SetEnvCellCollisionActive(true,false,false);
        const double HallDeadline=FPlatformTime::Seconds()+10;
        while(!Terrain->IsObjectCellCollisionReady(RoomId) && FPlatformTime::Seconds()<HallDeadline)
        { ++GFrameCounter; Hall->Tick(.016f); FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread); FPlatformProcess::Sleep(.001f); }
        return Terrain->IsObjectCellCollisionReady(RoomId) ? Hall : nullptr;
    };

    // Presk's Bunker: generator 72151 in landblock 5951 creates creature
    // 51895 at a +13.965 m offset, with no initial velocity or contact bit.
    FACEWorldObject Stone;
    Stone.Guid=0x71005189; Stone.WeenieClassId=51895; Stone.SetupId=0x02000597;
    Stone.MotionTableId=0x090001C4; Stone.ItemType=ACEItemType::Creature;
    Stone.ObjectDescriptionFlags=ACEObjectDescFlag::Stuck; Stone.PhysicsState=6292504;
    Stone.Scale=2.5f; Stone.bHasServerPhysicsDescription=true; Stone.bHasPosition=true; Stone.Position.CellId=0x59510157;
    Stone.Position.Location=FVector(240.005,-188.101,14.02);
    auto* Hall=LoadRoom(Stone.Position.CellId);
    if(!TestNotNull(TEXT("Presk's Bunker collision is resident"),Hall)) return false;
    const FVector Spawn=Stone.Position.ToUnrealLocation(100);
    FHitResult Hit;
    if(!TestTrue(TEXT("Bunker has a floor below the stone"),World->LineTraceSingleByChannel(
        Hit,Spawn,Spawn-FVector(0,0,1800),ECC_Pawn,FCollisionQueryParams(SCENE_QUERY_STAT(BunkerFloor),false)))) return false;
    const FVector Landing=Hit.ImpactPoint+FVector(0,0,1);
    for(int FPS:{5,30,144})
    {
        ++Stone.Guid;
        Presenter->HandleObjectCreated(Stone); Presenter->DrainPendingSpawns();
        auto* Rock=Presenter->FindEntityActor(Stone.Guid);
        if(!TestNotNull(TEXT("Rynthid Stone spawns"),Rock)) return false;
        TestTrue(TEXT("Stone starts at its server position"),Rock->GetActorLocation().Equals(Spawn,.01));
        TestTrue(TEXT("Gravity wakes the stationary stone"),Rock->IsActorTickEnabled() && Rock->bHavePhysicsVelocity);
        if(FPS==5)
        {
            Terrain->SpawnedEnvCells.Remove(Stone.Position.CellId);
            Rock->Tick(.2f);
            TestTrue(TEXT("No fall accumulates before the room is ready"),
                Rock->GetActorLocation().Equals(Spawn,.01) && Rock->AcePhysicsVelocity.IsNearlyZero());
            Terrain->SpawnedEnvCells.Add(Stone.Position.CellId,Hall);
        }
        auto AdvanceSecond=[&]()
        {
            for(int I=0;I<FPS;++I) if(Rock->IsActorTickEnabled()) Rock->Tick(1.f/FPS);
            return Rock->GetActorLocation();
        };
        const FVector Midair=AdvanceSecond();
        const FVector Landed=AdvanceSecond();
        AddInfo(FString::Printf(TEXT("Rynthid Stone at %d FPS: Z %.2f -> %.2f -> %.2f cm"),FPS,Spawn.Z,Midair.Z,Landed.Z));
        TestTrue(TEXT("Stone falls 4.9 m during the first second"),Midair.Equals(Spawn-FVector(0,0,490),1));
        TestTrue(TEXT("Stone reaches the bunker floor before removal"),Landed.Equals(Landing,1));
        TestFalse(TEXT("Stone stops falling at contact"),Rock->bHavePhysicsVelocity);
        TestTrue(TEXT("Stone stays on the floor until removed"),AdvanceSecond().Equals(Landed,.1));
        Presenter->HandleObjectDeleted(Stone.Guid);
    }
    for(int32 State:{Stone.PhysicsState | ACEPhysicsState::Static, Stone.PhysicsState | ACEPhysicsState::Ethereal,
        Stone.PhysicsState & ~ACEPhysicsState::Gravity, Stone.PhysicsState & ~ACEPhysicsState::ReportCollisionsAsEnvironment})
    {
        FACEWorldObject Fixed=Stone;
        Fixed.PhysicsState=State;
        auto* Actor=World->SpawnActor<AACEWorldEntityActor>();
        Actor->InitializeFromObject(Fixed,100,false);
        TestFalse(TEXT("Stationary scenery and ordinary NPCs do not start falling"),Actor->bHavePhysicsVelocity);
        Actor->Destroy();
    }

    // The Cave-In generator (11732) and Eggsploder (80151) drop ethereal
    // items from six metres up. Only the rocks have the Stuck flag.
    auto CheckDrop=[&](const TCHAR* Label, int32 Id, int32 Setup, float Scale, int32 Flags, int32 CellId,
        FVector Location, int32 Type=ACEItemType::Misc)
    {
        FACEWorldObject Item;
        Item.Guid=static_cast<int32>(0x80000000u+Id); Item.WeenieClassId=Id; Item.SetupId=Setup; Item.Scale=Scale;
        Item.ItemType=Type; Item.ObjectDescriptionFlags=Flags;
        Item.PhysicsState=ACEPhysicsState::Gravity | ACEPhysicsState::Ethereal | ACEPhysicsState::IgnoreCollisions;
        Item.bHasServerPhysicsDescription=true; Item.bHasPosition=true;
        Item.Position.CellId=CellId; Item.Position.Location=Location;
        const FVector Initial=Item.Position.ToUnrealLocation(100);
        FHitResult Floor;
        if(!TestTrue(TEXT("Generated item has support below it"),World->LineTraceSingleByChannel(
            Floor,Initial,Initial-FVector(0,0,4500),ECC_Pawn,FCollisionQueryParams(SCENE_QUERY_STAT(DropFloor),false)))) return;
        Presenter->HandleObjectCreated(Item); Presenter->DrainPendingSpawns();
        auto* Actor=Presenter->FindEntityActor(Item.Guid);
        if(!TestNotNull(Label,Actor)) return;
        if(!TestEqual(TEXT("Item has one movement sphere"),Actor->MovementSpheresAc.Num(),1)) return;
        const auto& Sphere=Actor->MovementSpheresAc[0];
        const double ContactZ=Floor.ImpactPoint.Z+(Sphere.W-Sphere.Z)*100*Scale+1;
        TestFalse(TEXT("Falling item does not block players"),World->LineTraceTestByChannel(
            Initial+FVector(0,0,50),Initial-FVector(0,0,50),ECC_Pawn));
        TestTrue(TEXT("Item starts at its generator offset"),Actor->GetActorLocation().Equals(Initial,.01));
        for(int I=0;I<30;++I) if(Actor->IsActorTickEnabled()) Actor->Tick(1.f/60);
        const FVector Falling=Actor->GetActorLocation();
        for(int I=0;I<15 && Actor->IsActorTickEnabled();++I) Actor->Tick(.2f);
        AddInfo(FString::Printf(TEXT("%s Z %.2f -> %.2f -> %.2f cm (support %.2f)"),Label,Initial.Z,Falling.Z,Actor->GetActorLocation().Z,ContactZ));
        TestTrue(FString::Printf(TEXT("%s falls from rest"),Label),Falling.Equals(Initial-FVector(0,0,122.5),1));
        TestTrue(FString::Printf(TEXT("%s settles on support"),Label),FMath::IsNearlyEqual(Actor->GetActorLocation().Z,ContactZ,1.) && !Actor->bHavePhysicsVelocity);
        if(Id==11733)
        {
            Actor->ApplyACEPosition(Item.Position);
            Actor->ApplyPhysicsVelocity(FVector(0,0,-12),FVector::ZeroVector);
            TestEqual(TEXT("Ethereal drop accepts a server velocity"),Actor->AcePhysicsVelocity.Z,-12.);
            for(int I=0;I<4;++I) Actor->Tick(.2f);
            TestTrue(TEXT("Descending vector lands even when one frame crosses the floor"),
                FMath::IsNearlyEqual(Actor->GetActorLocation().Z,ContactZ,1.) && !Actor->bHavePhysicsVelocity);
            FACEPosition Contact=Item.Position; Contact.bHasContactState=true; Contact.bIsGrounded=true;
            Actor->ApplyACEPosition(Contact);
            TestFalse(TEXT("Server contact suppresses local free fall"),Actor->bHavePhysicsVelocity);
            Item.Guid=0x7027F001;
            auto* Placed=World->SpawnActor<AACEWorldEntityActor>();
            Placed->InitializeFromObject(Item,100,false);
            TestFalse(TEXT("Same ethereal setup as landblock scenery stays placed"),Placed->bHavePhysicsVelocity);
            Placed->Destroy();
        }
        Presenter->HandleObjectDeleted(Actor->GetACEGuid());
    };
    if(!TestNotNull(TEXT("Cave-In room loads"),LoadRoom(0x027F0111))) return false;
    CheckDrop(TEXT("Big Cave-In Rock"),11733,0x02000597,.75f,ACEObjectDescFlag::Stuck,0x027F0111,FVector(70,-10,-48));
    CheckDrop(TEXT("Cave-In Rock"),11734,0x02000597,.5f,ACEObjectDescFlag::Stuck,0x027F0111,FVector(68,-11,-48));
    if(!TestNotNull(TEXT("Eggsploder room loads"),LoadRoom(0x00AF0165))) return false;
    CheckDrop(TEXT("Colored Egg"),80098,0x020016E2,1.f,0,0x00AF0165,FVector(291.567,-39.8038,6.16));
    CheckDrop(TEXT("Rotten Egg"),80099,0x020016E2,1.f,0,0x00AF0165,FVector(291.567,-39.8038,6.16));

    // Event generators have no fixed room. Exercise their offsets over the
    // loaded outdoor platform, including a fall longer than the step probe.
    Terrain->LastKnownCellId=Statue.Position.CellId;
    auto AbovePlatform=[&](double Height)
    {
        return FVector(Statue.Position.Location.X,Statue.Position.Location.Y,SurfaceZ/100.+Height);
    };
    CheckDrop(TEXT("Black Rock"),3686,0x020000ED,.9f,0,Statue.Position.CellId,AbovePlatform(40));
    CheckDrop(TEXT("Black Stone"),3692,0x02000179,.7f,0,Statue.Position.CellId,AbovePlatform(40));
    CheckDrop(TEXT("Cabbage"),260,0x020000ED,1.f,0,Statue.Position.CellId,AbovePlatform(15),ACEItemType::Food);
    CheckDrop(TEXT("Energy Scintilla"),72842,0x0200191F,1.f,0,Statue.Position.CellId,AbovePlatform(2));
    return true;
}
#endif
