#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "ACEDatSubsystem.h"
#include "ACEEffectLightSubsystem.h"
#include "ACEEnvCellActor.h"
#include "ACECharacterAppearanceComponent.h"
#include "ACEWorldEntityActor.h"
#include "ACEFacilityTorch.h"
#include "ACERegionSceneryActor.h"
#include "ACERuntimeOptions.h"
#include "ACEScriptComponent.h"
#include "Dat/ACEEnvCellMeshBuilder.h"
#include "AssetCompilingManager.h"
#include "Components/SceneCaptureComponent2D.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/PointLightComponent.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "HAL/PlatformTime.h"
#include "ImageUtils.h"
#include "Materials/MaterialInterface.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "ProceduralMeshComponent.h"
#include "RenderingThread.h"
#include "RenderUtils.h"
#include "RHICommandList.h"
#include "StaticMeshResources.h"
#include "UObject/UObjectIterator.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEFacilityHubRolloutTest, "ACE.Rendering.FacilityHubRollout",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FACEFacilityHubRolloutTest::RunTest(const FString&)
{
    FString Directory;
    if (!FParse::Value(FCommandLine::Get(), TEXT("ACEFacilityDat="), Directory))
    {
        AddInfo(TEXT("Supply -ACEFacilityDat to exercise Facility Hub with a selected DAT directory."));
        return true;
    }
    FString CaptureFolder;
    const bool bCapture = FParse::Value(FCommandLine::Get(), TEXT("ACEFacilityCaptureDir="), CaptureFolder)
        && FApp::CanEverRender() && !GUsingNullRHI;
    if (bCapture) IFileManager::Get().MakeDirectory(*CaptureFolder, true);
    const bool bMaterialComparison = FParse::Param(FCommandLine::Get(), TEXT("ACEFacilityMaterialComparison"));
    if (bMaterialComparison && !TestTrue(TEXT("Material comparison needs a D3D12 capture target"),
        bCapture && RHIGetInterfaceType() == ERHIInterfaceType::D3D12)) return false;
    FString MaterialTimings = TEXT("view,state,sample,gpu_ms,completed_ms\n");

    const float Previous = ACERuntimeOptions::Get(TEXT("EnhancedFacilityHub"));
    const float PreviousUniform = ACERuntimeOptions::Get(TEXT("UniformDungeonLighting"));
    const float PreviousLighting = ACERuntimeOptions::Get(TEXT("DynamicLightingQuality"));
    ON_SCOPE_EXIT
    {
        ACERuntimeOptions::Set(TEXT("EnhancedFacilityHub"), Previous);
        ACERuntimeOptions::Set(TEXT("UniformDungeonLighting"), PreviousUniform);
        ACERuntimeOptions::Set(TEXT("DynamicLightingQuality"), PreviousLighting);
        ACERuntimeOptions::Apply();
    };
    auto SetEnhanced = [](bool Enabled)
    {
        ACERuntimeOptions::Set(TEXT("EnhancedFacilityHub"), Enabled ? 1.f : 0.f);
        ACERuntimeOptions::Apply();
    };
    ACERuntimeOptions::Set(TEXT("UniformDungeonLighting"), 0.f);
    ACERuntimeOptions::Set(TEXT("DynamicLightingQuality"), 2.f);
    SetEnhanced(false);

    const auto Values = UWorld::InitializationValues().AllowAudioPlayback(false).CreatePhysicsScene(true)
        .CreateNavigation(false).CreateAISystem(false);
    auto* World = UWorld::CreateWorld(EWorldType::Game, false, NAME_None, nullptr, true, ERHIFeatureLevel::Num, &Values);
    auto& Context = GEngine->CreateNewWorldContext(EWorldType::Game);
    auto* GI = NewObject<UGameInstance>(GEngine);
    World->SetGameInstance(GI);
    Context.OwningGameInstance = GI;
    Context.SetCurrentWorld(World);
    GI->Init();
    ON_SCOPE_EXIT { GI->Shutdown(); GEngine->DestroyWorldContext(World); World->DestroyWorld(false); };
    auto* Dat = GI->GetSubsystem<UACEDatSubsystem>();
    if (!TestTrue(TEXT("Load stock DAT directory"), Dat->LoadDatDirectory(Directory))) return false;

    auto LoadRoom = [&](uint32 CellId) -> AACEEnvCellActor*
    {
        const auto* Built = Dat->GetOrBuildEnvCellMesh(CellId, 100.f);
        if (!TestNotNull(TEXT("Build Facility Hub cell"), Built)) return nullptr;
        const auto Placements = Built->StaticObjects;
        for (const auto& Stab : Placements)
            Dat->GetOrBuildSetupMesh(Stab.Id, 100.f, UACEDatSubsystem::ACEPlacementResting);
        auto* Room = World->SpawnActor<AACEEnvCellActor>();
        if (!TestTrue(TEXT("Load Facility Hub cell"), Room->LoadEnvCell(CellId, FVector::ZeroVector))) return nullptr;
        Room->SetEnvCellHiddenInGame(false);
        Room->StaticObjectsPerTick = 16;
        Room->StaticObjectTimeBudgetMs = 32.f;
        Room->EnsureStaticObjectsQueued();
        for (int32 Iteration = 0; Iteration < 200 && Room->HasPendingStaticObjects(); ++Iteration)
        {
            ++GFrameCounter;
            Room->Tick(1.f / 60.f);
        }
        TestFalse(TEXT("Scenery finishes streaming"), Room->HasPendingStaticObjects());
        // Script ticks submit the authored flames to the light pool in this isolated world.
        for (TActorIterator<AACERegionSceneryActor> It(World); It; ++It)
        {
            if (It->GetOwner() != Room || !It->ScriptComponent) continue;
            for (int32 Frame = 0; Frame < 60; ++Frame)
                It->ScriptComponent->TickComponent(1.f / 60.f, LEVELTICK_All, nullptr);
        }
        return Room;
    };
    // The arrival room, a corridor immediately beyond it, and a four-sconce brick room.
    auto* Arrival = LoadRoom(0x8A020212u);
    auto* Corridor = LoadRoom(0x8A0201C8u);
    auto* CorridorLink = LoadRoom(0x8A0201C4u);
    auto* CorridorTorchRoom = LoadRoom(0x8A0201C2u);
    auto* OutsideHub = LoadRoom(0x00070127u);
    if (!Arrival || !Corridor || !CorridorLink || !CorridorTorchRoom || !OutsideHub) return false;
    TArray<AACEEnvCellActor*> Rooms = { Arrival, Corridor, CorridorLink, CorridorTorchRoom, OutsideHub };
    AACEEnvCellActor* TorchRoom = nullptr;
    AACEWorldEntityActor* HubPortal = nullptr;
    TArray<AACEEnvCellActor*> PortalNeighbors;
    bool bPortalRoster = false;
    UProceduralMeshComponent* PortalBaseView = nullptr;
    FBox FurnitureView(ForceInit);
    bool bTabletopView = false;
    FVector TabletopFacing = FVector::ZeroVector;
    TArray<AACEEnvCellActor*> TorchNeighbors;
    OutsideHub->SetEnvCellHiddenInGame(true);
    FAssetCompilingManager::Get().FinishAllCompilation();

    auto Materials = [](AACEEnvCellActor* Room)
    {
        TArray<UMaterialInterface*> Result;
        for (int32 I = 0; I < Room->CellMesh->GetNumMaterials(); ++I)
            Result.Add(Room->CellMesh->GetMaterial(I));
        return Result;
    };
    const auto ArrivalOriginal = Materials(Arrival);
    const auto CorridorOriginal = Materials(Corridor);
    const auto OutsideOriginal = Materials(OutsideHub);
    UInstancedStaticMeshComponent* Table = nullptr;
    UInstancedStaticMeshComponent* Barrel = nullptr;
    UInstancedStaticMeshComponent* StockChairs = nullptr;
    for (TActorIterator<AActor> It(World); It; ++It)
    {
        if (It->GetOwner() != Arrival) continue;
        TArray<UInstancedStaticMeshComponent*> Components;
        It->GetComponents(Components);
        for (auto* Component : Components)
        {
            if (Component->GetName().Contains(TEXT("0200011F"))) Table = Component;
            if (Component->GetName().Contains(TEXT("020000A5"))) Barrel = Component;
            if (Component->GetName().Contains(TEXT("02000121"))) StockChairs = Component;
        }
    }
    if (!TestNotNull(TEXT("Stock table is streamed into arrival room"), Table)) return false;
    TestEqual(TEXT("Both table placements are streamed"), Table->GetInstanceCount(), 2);
    TArray<UMaterialInterface*> TableOriginal;
    for (int32 Slot = 0; Slot < Table->GetNumMaterials(); ++Slot) TableOriginal.Add(Table->GetMaterial(Slot));
    if (!TestNotNull(TEXT("Stock barrels are streamed into arrival room"), Barrel)) return false;
    TestEqual(TEXT("Arrival barrel placements"), Barrel->GetInstanceCount(), 6);
    const auto BarrelOriginal = Barrel->GetMaterials();
    if (!TestEqual(TEXT("All six barrels have rounded visual meshes"), Arrival->FacilityBarrelVisuals.Num(), 6)) return false;
    auto* RoundedBarrel = Arrival->FacilityBarrelVisuals[1].Get();
    TestEqual(TEXT("Rounded barrels are render-only"), RoundedBarrel->GetCollisionEnabled(), ECollisionEnabled::NoCollision);
    const auto BarrelCollision = Barrel->GetCollisionEnabled();
    if (!TestNotNull(TEXT("Stock chair instances exist"), StockChairs)) return false;
    if (!TestEqual(TEXT("Both chairs have rounded render meshes"), Arrival->FacilityChairVisuals.Num(), 2)) return false;
    auto* Chair = Arrival->FacilityChairVisuals[0].Get();
    const auto ChairCollision = StockChairs->GetCollisionEnabled();
    TestEqual(TEXT("Rounded chair has no collision"), Chair->GetCollisionEnabled(), ECollisionEnabled::NoCollision);
    TArray<UProceduralMeshComponent*> LanternBowls;
    for (TActorIterator<AACERegionSceneryActor> It(World); It; ++It)
    {
        if (It->GetOwner() != Corridor || !It->Appearance ||
            It->Appearance->GetSetupId() != int32(ACEFacilityLantern::BowlSetup)) continue;
        if (auto* Part = Cast<UProceduralMeshComponent>(It->Appearance->GetPartMesh(0))) LanternBowls.Add(Part);
    }
    if (!TestEqual(TEXT("Two scripted corridor lanterns are loaded"), LanternBowls.Num(), 2)) return false;
    auto* Lantern = LanternBowls[0];
    const auto LanternOriginal = Lantern->GetMaterials();
    TArray<int32> LanternOriginalIndices;
    for (int32 Slot = 0; Slot < Lantern->GetNumSections(); ++Slot)
        LanternOriginalIndices.Add(Lantern->GetProcMeshSection(Slot)->ProcIndexBuffer.Num());
    // The arrival passage's interactive door is a server placement, not a DAT static object.
    FACEWorldObject DoorObject;
    DoorObject.Guid = 0x78A020C7;
    DoorObject.WeenieClassId = 15451;
    DoorObject.Name = TEXT("Door");
    DoorObject.SetupId = 0x02000C9D;
    DoorObject.MotionTableId = 0x09000022;
    DoorObject.ObjectDescriptionFlags = ACEObjectDescFlag::Door;
    DoorObject.bHasPosition = true;
    DoorObject.Position.CellId = 0x8A020214;
    DoorObject.Position.Location = FVector(60., -85.245, 6.);
    DoorObject.Position.RotationW = 0.f;
    DoorObject.Position.RotationXYZ = FVector(0., 0., -1.);
    Dat->GetOrBuildEnvCellMesh(DoorObject.Position.CellId, 100.f);
    auto* Door = World->SpawnActor<AACEWorldEntityActor>();
    Door->InitializeFromObject(DoorObject, 100.f, false);
    if (!TestTrue(TEXT("Interactive arrival door loads"), Door->ApplyDatAppearanceFromObject(DoorObject))) return false;
    Door->SetActorLocationAndRotation(FACEPosition::AceVectorToUnreal(DoorObject.Position.Location, 100.f), DoorObject.Position.ToUnrealQuat());
    auto* DoorLeaf = Cast<UProceduralMeshComponent>(Door->Appearance->GetPartMesh(0));
    if (!TestNotNull(TEXT("Arrival door has a renderable leaf"), DoorLeaf)) return false;
    const auto DoorOriginal = DoorLeaf->GetMaterials();

    auto* Capture = NewObject<USceneCaptureComponent2D>(Arrival);
    auto* Target = NewObject<UTextureRenderTarget2D>(Capture);
    if (bCapture)
    {
        Target->InitAutoFormat(1000, 700);
        Capture->TextureTarget = Target;
        Capture->CaptureSource = SCS_FinalColorLDR;
        Capture->bCaptureEveryFrame = false;
        Capture->bCaptureOnMovement = false;
        Capture->PrimitiveRenderMode = ESceneCapturePrimitiveRenderMode::PRM_RenderScenePrimitives;
        Capture->ShowFlags.SetEyeAdaptation(false);
        Capture->ShowFlags.SetFog(false);
        Capture->ShowFlags.SetAtmosphere(false);
        Capture->ShowFlags.SetAntiAliasing(false);
        Capture->FOVAngle = 64.f;
        Capture->RegisterComponent();
    }
    // Both lighting states must draw the exact materials authored for this DAT.
    auto* FlameMaterial = Dat->GetOrCreateParticleMaterial(0x08000143u);
    auto* GlowMaterial = Dat->GetOrCreateParticleMaterial(0x080001D2u);
    UTexture* FlameOriginal = nullptr;
    UTexture* GlowOriginal = nullptr;
    float FlameEmission = 0.f, GlowEmission = 0.f;
    if (!TestTrue(TEXT("Resolve authored flame and glow"), FlameMaterial && GlowMaterial &&
        FlameMaterial->GetTextureParameterValue(TEXT("ACETexture"), FlameOriginal) && FlameOriginal &&
        GlowMaterial->GetTextureParameterValue(TEXT("ACETexture"), GlowOriginal) && GlowOriginal &&
        FlameMaterial->GetScalarParameterValue(TEXT("EmissiveStrength"), FlameEmission) &&
        GlowMaterial->GetScalarParameterValue(TEXT("EmissiveStrength"), GlowEmission))) return false;
    auto HideParticleSurface = [&](AACEEnvCellActor* Room, UTexture* Surface)
    {
        TArray<UMeshComponent*> Hidden;
        for (TActorIterator<AACERegionSceneryActor> It(World); It; ++It)
        {
            if (It->GetOwner() != Room || !It->ActorHasTag(ACEFacilityTorch::MountTag)) continue;
            TInlineComponentArray<UMeshComponent*> Parts(*It);
            for (auto* Part : Parts)
            {
                if (!Part->IsVisible()) continue;
                for (auto* Material : Part->GetMaterials())
                {
                    UTexture* Image = nullptr;
                    if (!Material || !Material->GetTextureParameterValue(TEXT("ACETexture"), Image) || Image != Surface) continue;
                    Hidden.Add(Part);
                    Part->SetVisibility(false);
                    break;
                }
            }
        }
        return Hidden;
    };
    TMap<FString, int32> RevisedFlamePixels;
    auto CaptureRoom = [&](AACEEnvCellActor* Room, const TCHAR* Name, const TCHAR* State, double TorchDistance = 0.,
        TArray<FColor>* OutPixels = nullptr, double AimBelowFlame = 0., bool bBarrelView = false, bool bDoorView = false,
        bool bFloorView = false, bool bParallaxView = false, bool bLanternView = false, bool bUpperRimView = false,
        bool bChairView = false, bool bPortalView = false)
    {
        if (!bCapture) return;
        Door->SetActorHiddenInGame(!bDoorView);
        for (auto* Other : Rooms)
        {
            const bool bCorridorNeighbor = Room == Corridor && (Other == CorridorLink || Other == CorridorTorchRoom);
            const bool bTorchNeighbor = Room == TorchRoom && TorchNeighbors.Contains(Other);
            const bool bPortalNeighbor = bPortalView && PortalNeighbors.Contains(Other);
            Other->SetEnvCellHiddenInGame(Other != Room && !bCorridorNeighbor && !bTorchNeighbor && !bPortalNeighbor);
        }
        World->GetSubsystem<UACEEffectLightSubsystem>()->RefreshLights(1.f);
        const auto Transform = Room->CellMesh->GetComponentTransform();
        FVector TargetPoint = FVector::ZeroVector;
        double BestArea = 0.;
        for (int32 Section = 0; Section < Room->CellMesh->GetNumSections(); ++Section)
        {
            const auto* Mesh = Room->CellMesh->GetProcMeshSection(Section);
            if (!Mesh) continue;
            for (int32 I = 0; I + 2 < Mesh->ProcIndexBuffer.Num(); I += 3)
            {
                const FVector A = Transform.TransformPosition(Mesh->ProcVertexBuffer[Mesh->ProcIndexBuffer[I]].Position);
                const FVector B = Transform.TransformPosition(Mesh->ProcVertexBuffer[Mesh->ProcIndexBuffer[I + 1]].Position);
                const FVector C = Transform.TransformPosition(Mesh->ProcVertexBuffer[Mesh->ProcIndexBuffer[I + 2]].Position);
                const FVector Normal = FVector::CrossProduct(B - A, C - A);
                const double Area = Normal.Size();
                if (Area <= BestArea || Area <= 1. || FMath::Abs(Normal.Z / Area) > .25) continue;
                BestArea = Area;
                TargetPoint = (A + B + C) / 3.;
            }
        }
        if (!bPortalView && !TestTrue(TEXT("Find a vertical wall for the room camera"), BestArea > 0.)) return;
        FVector Eye = Room->CellMesh->Bounds.Origin;
        Eye.Z = TargetPoint.Z + 30.;
        Capture->FOVAngle = Room == Arrival ? 64.f : 90.f;
        auto* Focus = bBarrelView ? Barrel : Table;
        if (Room == Arrival && Focus->GetStaticMesh())
        {
            FTransform Placement;
            if (Focus->GetInstanceTransform(bBarrelView ? 1 : 0, Placement, true))
            {
                const FVector Center = Focus->GetStaticMesh()->GetBoundingBox().TransformBy(Placement).GetCenter();
                const FVector Inward = (Room->CellMesh->Bounds.Origin - Center).GetSafeNormal2D();
                Eye = Center + Inward * (bBarrelView ? 200. : 245.) + FVector::UpVector * (bBarrelView ? 68. : 120.);
                TargetPoint = Center + FVector::UpVector * (bBarrelView ? 0. : 55.);
                if (bBarrelView && bParallaxView)
                {
                    TargetPoint.Z -= 17.;
                    Eye = Center + Inward * 191. + FVector::CrossProduct(Inward, FVector::UpVector) * 28.
                        - FVector::UpVector * 17.;
                }
            }
        }
        if (bDoorView)
        {
            TargetPoint = Door->GetActorLocation() + FVector(0., 0., 154.);
            const FVector Inward = (Arrival->CellMesh->Bounds.Origin - TargetPoint).GetSafeNormal2D();
            Eye = TargetPoint + Inward * 335. + FVector(65., 0., 22.);
            Capture->FOVAngle = 72.f;
            if (bParallaxView)
            {
                Eye = TargetPoint + Inward * 230. + FVector(159., 0., -10.);
                Capture->FOVAngle = 67.f;
            }
        }
        if (bLanternView)
        {
            TargetPoint = Lantern->Bounds.Origin + FVector(0., 0., 12.);
            const FVector Inward = (Room->CellMesh->Bounds.Origin - TargetPoint).GetSafeNormal2D();
            Eye = TargetPoint + Inward * 224. + FVector::UpVector * (bUpperRimView ? 105. : 41.);
            Capture->FOVAngle = 60.f;
            if (bParallaxView)
            {
                TargetPoint.Z -= 13.;
                Eye = TargetPoint + Inward * 177. - FVector::UpVector * 22.;
            }
        }
        if (bChairView)
        {
            const auto ChairTransform = Chair->GetComponentTransform();
            TargetPoint = ChairTransform.TransformPosition(FVector(0., 0., 58.));
            Eye = TargetPoint + ChairTransform.TransformVectorNoScale(FVector(150., -123., 61.));
            Capture->FOVAngle = 64.f;
        }
        if (FurnitureView.IsValid)
        {
            const FVector Center = FurnitureView.GetCenter();
            FVector Inward = (Room->CellMesh->Bounds.Origin - Center).GetSafeNormal2D();
            if (Inward.IsNearlyZero()) Inward = FVector::RightVector;
            if (!TabletopFacing.IsNearlyZero()) Inward = TabletopFacing;
            const double Distance = FMath::Clamp(FurnitureView.GetExtent().GetMax() * 2.65, bTabletopView ? 29. : 35., 400.);
            TargetPoint = Center;
            Eye = Center + Inward * Distance + FVector::CrossProduct(Inward, FVector::UpVector) * (.35 * Distance)
                + FVector::UpVector * ((!TabletopFacing.IsNearlyZero() ? .63 : bTabletopView ? .90 : .41) * Distance);
            Capture->FOVAngle = 56.f;
        }
        if (bPortalView)
        {
            const FVector PortalOrigin = HubPortal->GetActorLocation();
            TargetPoint = PortalOrigin + FVector(0., 0., 94.);
            Eye = PortalOrigin + FVector(105., -400., 173.);
            if (bPortalRoster)
            {
                const FVector TowardRoom = (Room->CellMesh->Bounds.Origin - PortalOrigin).GetSafeNormal2D();
                FVector Facing = HubPortal->GetActorTransform().TransformVectorNoScale(FVector::RightVector).GetSafeNormal2D();
                if (FVector::DotProduct(Facing, TowardRoom) < 0.) Facing *= -1.;
                const double RoomBias = HubPortal->SetupId == 0x02001A7C ? .38 : 1.45;
                const FVector Direction = (Facing + RoomBias * TowardRoom).GetSafeNormal2D();
                Eye = PortalOrigin + (Direction + .17 * FVector::CrossProduct(Direction, FVector::UpVector)) * 405.
                    + FVector::UpVector * 171.;
            }
            Capture->FOVAngle = 74.f;
            if (PortalBaseView)
            {
                const FVector Base = PortalBaseView->GetComponentLocation();
                const FVector Side = (Eye - PortalOrigin).GetSafeNormal2D();
                TargetPoint = Base + FVector::UpVector * 52.;
                Eye = Base + Side * 430. + FVector::UpVector * 174.;
                Capture->FOVAngle = 70.f;
            }
        }
        if (TorchDistance > 0.)
        {
            const auto* Cell = Dat->FindEnvCellMesh(Room->EnvCellId, 100.f);
            if (!Cell) return;
            const auto Mounts = ACEFacilityTorch::GetFlamePositions(*Dat, *Cell, 100.f);
            if (!TestFalse(TEXT("Torch portrait has a flame anchor"), Mounts.IsEmpty())) return;
            const FVector Look = (TargetPoint - Eye).GetSafeNormal();
            double BestDot = -2.;
            for (const FVector& Mount : Mounts)
            {
                const FVector Position = Room->GetActorTransform().TransformPosition(Mount);
                const double Dot = FVector::DotProduct((Position - Eye).GetSafeNormal(), Look);
                if (Dot > BestDot) { BestDot = Dot; TargetPoint = Position; }
            }
            const FVector Inward = (Room->CellMesh->Bounds.Origin - TargetPoint).GetSafeNormal2D();
            Capture->FOVAngle = 60.f;
            Eye = TargetPoint + Inward * TorchDistance - FVector::UpVector * (TorchDistance * .09);
            if (AimBelowFlame > 0.)
            {
                Eye += FVector::CrossProduct(Inward, FVector::UpVector) * AimBelowFlame;
                TargetPoint.Z -= AimBelowFlame;
                Capture->FOVAngle = 72.f;
            }
            if (bFloorView)
            {
                // Look along the floor toward the actual torch so the grazing
                // light shows the edge of the nearest flagstones.
                TargetPoint += Inward * 105.;
                TargetPoint.Z = Room->CellMesh->Bounds.GetBox().Min.Z + 3.;
                Capture->FOVAngle = 63.f;
                if (bParallaxView) Eye.Z = TargetPoint.Z + 88.;
            }
        }
        Capture->SetWorldLocationAndRotation(Eye, (TargetPoint - Eye).Rotation());
        if (bMaterialComparison)
        {
            // Match the view and lighting and warm the capture renderer before measuring.
            // GPU timestamps bracket the graphics command stream. The completion time
            // includes CPU submission and the wait, with image readback outside the samples.
            FAssetCompilingManager::Get().FinishAllCompilation();
            constexpr int32 Warmup = 12, Count = 60;
            for (int32 Frame = -Warmup; Frame < Count; ++Frame)
            {
                FRenderQueryRHIRef Begin = RHICreateRenderQuery(RQT_AbsoluteTime);
                FRenderQueryRHIRef End = RHICreateRenderQuery(RQT_AbsoluteTime);
                if (!TestTrue(TEXT("D3D12 supports capture timestamps"), Begin.IsValid() && End.IsValid())) return;
                uint64 BeginUs = 0, EndUs = 0;
                const double Start = FPlatformTime::Seconds();
                ENQUEUE_RENDER_COMMAND(FacilityMaterialCaptureBegin)([Begin](FRHICommandListImmediate& RHICmdList)
                {
                    RHICmdList.EndRenderQuery(Begin);
                });
                Capture->CaptureScene();
                ENQUEUE_RENDER_COMMAND(FacilityMaterialCaptureEnd)([&](FRHICommandListImmediate& RHICmdList)
                {
                    RHICmdList.EndRenderQuery(End);
                    RHICmdList.SubmitAndBlockUntilGPUIdle();
                    if (!RHIGetRenderQueryResult(Begin, BeginUs, false) || !RHIGetRenderQueryResult(End, EndUs, false))
                        EndUs = 0;
                });
                FlushRenderingCommands();
                const double Complete = (FPlatformTime::Seconds() - Start) * 1000.;
                if (!TestTrue(TEXT("Capture timestamps advance"), EndUs > BeginUs)) return;
                if (Frame >= 0)
                    MaterialTimings += FString::Printf(TEXT("%s,%s,%d,%.3f,%.3f\n"), Name, State, Frame,
                        (EndUs - BeginUs) / 1000., Complete);
            }
        }
        TArray<FColor> Pixels;
        TArray<double> Samples;
        // The synchronous readback includes render-thread/GPU completion. It is a
        // reproducible isolated capture cost, not a measurement of gameplay FPS.
        for (int32 Frame = 0; Frame < (bMaterialComparison ? 1 : 8); ++Frame)
        {
            World->SendAllEndOfFrameUpdates();
            const double Start = FPlatformTime::Seconds();
            Capture->CaptureScene();
            FlushRenderingCommands();
            Target->GameThread_GetRenderTargetResource()->ReadPixels(Pixels);
            if (Frame > 0) Samples.Add((FPlatformTime::Seconds() - Start) * 1000.);
        }
        if (!Samples.IsEmpty())
        {
            Samples.Sort();
            AddInfo(FString::Printf(TEXT("%s %s capture/readback median %.2f ms, range %.2f-%.2f ms, 7 samples after warmup (not gameplay FPS)"),
                Name, State, Samples[3], Samples[0], Samples[6]));
        }
        if (!TestEqual(TEXT("Capture contains every pixel"), Pixels.Num(), 1000 * 700)) return;
        if (TorchDistance > 0. && AimBelowFlame == 0. && ACERuntimeOptions::EnhancedFacilityHub())
        {
            // Hide only the fire for the control frame. Measure its visible contribution
            // including the pale yellow center of the sprite.
            const auto FlameMeshes = HideParticleSurface(Room, FlameOriginal);
            World->SendAllEndOfFrameUpdates();
            Capture->CaptureScene();
            FlushRenderingCommands();
            TArray<FColor> Background;
            Target->GameThread_GetRenderTargetResource()->ReadPixels(Background);
            for (auto* Part : FlameMeshes) Part->SetVisibility(true);
            if (!TestEqual(TEXT("Flame control readback"), Background.Num(), Pixels.Num())) return;
            int32 VisibleFire = 0;
            for (int32 Y = 175; Y < 525; ++Y) for (int32 X = 325; X < 675; ++X)
            {
                const int32 I = Y * 1000 + X;
                const auto& C = Pixels[I];
                const auto& B = Background[I];
                if (FMath::Max3(FMath::Abs(int32(C.R) - B.R), FMath::Abs(int32(C.G) - B.G),
                    FMath::Abs(int32(C.B) - B.B)) >= 16) ++VisibleFire;
            }
            AddInfo(FString::Printf(TEXT("%s %s: %d visible pixels attributable to the stock flame"), Name, State, VisibleFire));
            TestTrue(TEXT("Stock flame is visible through the glow at this distance"), VisibleFire >= 24);
            if (FCString::Strcmp(State, TEXT("After")) == 0) RevisedFlamePixels.Add(Name, VisibleFire);
            else if (FCString::Strcmp(State, TEXT("StockLight")) == 0)
                TestTrue(TEXT("Revised light preserves the visible flame area"), RevisedFlamePixels.FindRef(Name) >= .9f * VisibleFire);
        }
        if (OutPixels) *OutPixels = Pixels;
        for (auto& Pixel : Pixels) Pixel.A = 255;
        TArray64<uint8> PNG;
        FImageUtils::PNGCompressImageArray(1000, 700, Pixels, PNG);
        const FString File = CaptureFolder / FString::Printf(TEXT("%s-%s.png"), Name, State);
        TestTrue(TEXT("Save offscreen comparison"), FFileHelper::SaveArrayToFile(PNG, *File));
    };
    auto CaptureParallax = [&](AACEEnvCellActor* Room, const TCHAR* View, const TArray<UMaterialInterface*>& MaterialsToCompare, bool bFloor)
    {
        TMap<UMaterialInstanceDynamic*, float> Depths;
        for (auto* Source : MaterialsToCompare)
        {
            auto* Material = Cast<UMaterialInstanceDynamic>(Source);
            if (!Material || Depths.Contains(Material)) continue;
            const float Depth = Material->K2_GetScalarParameterValue(TEXT("FacilityParallaxCm"));
            if (Depth > 0.f) Depths.Add(Material, Depth);
        }
        if (!TestFalse(TEXT("Parallax is active on the subject"), Depths.IsEmpty())) return;
        TArray<FColor> Relief, Parallax;
        for (const auto& Entry : Depths) Entry.Key->SetScalarParameterValue(TEXT("FacilityParallaxCm"), 0.f);
        CaptureRoom(Room, View, TEXT("Current"), bFloor ? 420. : 0., &Relief, bFloor ? 95. : 0., false, !bFloor, bFloor, true);
        for (const auto& Entry : Depths) Entry.Key->SetScalarParameterValue(TEXT("FacilityParallaxCm"), Entry.Value);
        CaptureRoom(Room, View, TEXT("Parallax"), bFloor ? 420. : 0., &Parallax, bFloor ? 95. : 0., false, !bFloor, bFloor, true);
        TestTrue(TEXT("Parallax changes the matched render"), Relief.Num() > 0 && Relief.Num() == Parallax.Num() && Relief != Parallax);
    };
    auto RefreshLights = [&]()
    {
        auto* Lights = World->GetSubsystem<UACEEffectLightSubsystem>();
        Lights->RefreshLights(1.f);
    };
    if (bMaterialComparison)
    {
        // Keep the authored sconces in the exact same enhanced lighting state
        // for all three finishes. Restore only the subjects for the stock shot.
        SetEnhanced(true);
        RefreshLights();
        const bool bPilot = FParse::Param(FCommandLine::Get(), TEXT("ACEFacilityMaterialPilot"));
        const bool bStock = FParse::Param(FCommandLine::Get(), TEXT("ACEFacilityMaterialStock"));
        auto HasProfile = [](const TArray<UMaterialInterface*>& Materials, int32 Expected)
        {
            return Materials.ContainsByPredicate([Expected](UMaterialInterface* Mat)
            {
                float Profile = 0.f;
                return Mat && Mat->GetScalarParameterValue(TEXT("FacilityMaterialPilotProfile"), Profile)
                    && FMath::IsNearlyEqual(Profile, float(Expected));
            });
        };
        if (bStock)
        {
            // The table finish can use a rounded draw alongside its stock ISM.
            Arrival->SetFacilityPropFinish(0x0200011Fu, false);
            for (int32 Slot = 0; Slot < ArrivalOriginal.Num(); ++Slot)
                Arrival->CellMesh->SetMaterial(Slot, ArrivalOriginal[Slot]);
            for (int32 Slot = 0; Slot < TableOriginal.Num(); ++Slot)
                Table->SetMaterial(Slot, TableOriginal[Slot]);
            Door->Appearance->RefreshFacilityDoorFinish(false);
        }
        bool bPilotOak = false;
        for (TActorIterator<AActor> It(World); It; ++It)
        {
            if (It->GetOwner() != Arrival && *It != Arrival) continue;
            for (const auto* Mesh : TInlineComponentArray<UMeshComponent*>(*It))
                bPilotOak |= Mesh->bRenderInMainPass && HasProfile(Mesh->GetMaterials(), 2);
        }
        const bool bExpectPilot = bPilot && !bStock;
        TestEqual(TEXT("Only the new pass uses the pilot wall"), HasProfile(Materials(Arrival), 1), bExpectPilot);
        TestEqual(TEXT("Only the new pass uses the pilot oak"), bPilotOak, bExpectPilot);
        TestEqual(TEXT("Only the new pass uses the pilot hardware"), HasProfile(DoorLeaf->GetMaterials(), 3), bExpectPilot);
        TestTrue(TEXT("Material profiles use the same torch spill"), Arrival->UsesFacilityTorchSpill());
        const TCHAR* State = bStock ? TEXT("Stock") : bPilot ? TEXT("Pilot") : TEXT("Custom");
        CaptureRoom(Arrival, TEXT("WallAndTable"), State);
        CaptureRoom(Arrival, TEXT("Door"), State, 0., nullptr, 0., false, true);
        return TestTrue(TEXT("Save isolated frame timings"), FFileHelper::SaveStringToFile(MaterialTimings,
            *(CaptureFolder / FString::Printf(TEXT("Timing-%s.csv"), State))));
    }
    RefreshLights();
    CaptureRoom(Arrival, TEXT("Arrival"), TEXT("Before"));
    CaptureRoom(Corridor, TEXT("Corridor"), TEXT("Before"));

    SetEnhanced(true);
    RefreshLights();
    TestTrue(TEXT("Arrival materials change immediately"), Materials(Arrival) != ArrivalOriginal);
    TestTrue(TEXT("Corridor materials change immediately"), Materials(Corridor) != CorridorOriginal);
    TestTrue(TEXT("An unrelated dungeon stays unchanged"), Materials(OutsideHub) == OutsideOriginal);
    int32 TableChanged = 0;
    for (int32 Slot = 0; Slot < TableOriginal.Num(); ++Slot)
        if (Table->GetMaterial(Slot) != TableOriginal[Slot]) ++TableChanged;
    TestTrue(TEXT("Streamed table materials change"), TableChanged > 0);
    const auto BarrelEnhanced = Barrel->GetMaterials();
    TestTrue(TEXT("Streamed barrels receive the optional finish"), BarrelEnhanced != BarrelOriginal);
    TestTrue(TEXT("Rounded barrels replace the stock draw"), RoundedBarrel->bRenderInMainPass && !Barrel->bRenderInMainPass);
    TestEqual(TEXT("Barrel collision is preserved"), Barrel->GetCollisionEnabled(), BarrelCollision);
    TestTrue(TEXT("The rounded chair replaces the stock draw"), Chair->bRenderInMainPass && !StockChairs->bRenderInMainPass);
    TestEqual(TEXT("Stock chair collision is preserved"), StockChairs->GetCollisionEnabled(), ChairCollision);
    TestTrue(TEXT("Interactive door receives the optional finish"), DoorLeaf->GetMaterials() != DoorOriginal);
    auto CheckArtwork = [&](AACEEnvCellActor* Room, const TArray<UMaterialInterface*>& Original)
    {
        const auto Enhanced = Materials(Room);
        for (int32 Slot = 0; Slot < FMath::Min(Original.Num(), Enhanced.Num()); ++Slot)
        {
            if (Original[Slot] == Enhanced[Slot]) continue;
            UTexture *Before = nullptr, *After = nullptr;
            TestTrue(TEXT("Enhanced material retains its stock DAT image"),
                Original[Slot] && Enhanced[Slot] &&
                Original[Slot]->GetTextureParameterValue(TEXT("ACETexture"), Before) &&
                Enhanced[Slot]->GetTextureParameterValue(TEXT("ACETexture"), After) &&
                Before && Before == After);
        }
    };
    CheckArtwork(Arrival, ArrivalOriginal);
    CheckArtwork(Corridor, CorridorOriginal);
    TorchRoom = LoadRoom(0x8A0201D4u);
    if (!TorchRoom) return false;
    Rooms.Add(TorchRoom);
    for (uint32 CellId : {0x8A0201D5u, 0x8A0201D9u, 0x8A0201D7u, 0x8A0201D6u, 0x8A0201D8u})
    {
        auto* Neighbor = LoadRoom(CellId);
        if (!Neighbor) return false;
        Rooms.Add(Neighbor);
        TorchNeighbors.Add(Neighbor);
    }
    FAssetCompilingManager::Get().FinishAllCompilation();
    RefreshLights();
    const auto TorchEnhanced = Materials(TorchRoom);
    for (auto* Other : Rooms) Other->SetEnvCellHiddenInGame(Other != TorchRoom);
    RefreshLights();
    TestTrue(TEXT("Multi-torch room has active authored fixture lights"),
        World->GetSubsystem<UACEEffectLightSubsystem>()->GetVisibleLightCount(TorchRoom->GetRootComponent()) > 0);
    TArray<AACERegionSceneryActor*> Mounts;
    for (TActorIterator<AACERegionSceneryActor> It(World); It; ++It)
        if (It->GetOwner() == TorchRoom && It->ActorHasTag(ACEFacilityTorch::MountTag)) Mounts.Add(*It);
    TestEqual(TEXT("Inspected all four mounted torches"), Mounts.Num(), 4);
    auto SetRoomGlow = [&](bool bSoftGlow)
    {
        for (auto* Mount : Mounts) ACEFacilityTorch::SetSoftGlow(*Dat, *Mount, bSoftGlow);
    };
    auto CheckParticles = [&](bool bSoftGlow)
    {
        for (auto* Mount : Mounts)
        {
            bool bFlame = false, bGlow = false;
            TInlineComponentArray<UMeshComponent*> Meshes(Mount);
            for (auto* Mesh : Meshes) for (auto* Material : Mesh->GetMaterials())
            {
                UTexture* Image = nullptr;
                float Emission = 0.f;
                if (!Material || !Material->GetTextureParameterValue(TEXT("ACETexture"), Image) ||
                    !Material->GetScalarParameterValue(TEXT("EmissiveStrength"), Emission)) continue;
                bFlame |= Image == FlameOriginal && FMath::IsNearlyEqual(Emission, FlameEmission);
                bGlow |= (bSoftGlow ? Image && Image->GetOuter() == GlowOriginal : Image == GlowOriginal) &&
                    FMath::IsNearlyEqual(Emission, GlowEmission);
            }
            TestTrue(TEXT("Mounted torch retains its original flame, expected halo, and authored emission"), bFlame && bGlow);
        }
    };
    CheckParticles(true);
    const auto* TorchCell = Dat->GetOrBuildEnvCellMesh(0x8A0201D4u, 100.f);
    if (!TestNotNull(TEXT("Four-sconce room DAT mesh"), TorchCell)) return false;
    const auto FlamePositions = ACEFacilityTorch::GetFlamePositions(*Dat, *TorchCell, 100.f);
    int32 PhysicalFlames = 0, ShadowFlames = 0;
    for (TObjectIterator<UPointLightComponent> It; It; ++It)
    {
        if (It->GetWorld() != World || !It->IsVisible() ||
            !FlamePositions.ContainsByPredicate([&](const FVector& Position)
            { return Position.Equals(It->GetComponentLocation(), .1); })) continue;
        ++PhysicalFlames;
        ShadowFlames += It->CastShadows ? 1 : 0;
        TestTrue(TEXT("Mounted light has bounded falloff and a warm reflection"), !It->bUseInverseSquaredFalloff &&
            It->LightFalloffExponent > 0.f && It->GetLightColor().R > It->GetLightColor().B);
    }
    AddInfo(FString::Printf(TEXT("Visible physical sconces: %d; casting shadows: %d"), PhysicalFlames, ShadowFlames));
    TestTrue(TEXT("Active physical flame lights exist"), PhysicalFlames > 0);
    TestTrue(TEXT("At least one sconce casts a shadow"), ShadowFlames > 0);
    TestTrue(TEXT("Hub sconce shadow cap is four"), ShadowFlames <= 4);
    CaptureRoom(Arrival, TEXT("Arrival"), TEXT("After"));
    if (bCapture)
    {
        Arrival->SetFacilityPropFinish(AACEEnvCellActor::FacilityChairSetup, false);
        CaptureRoom(Arrival, TEXT("Chair"), TEXT("Before"), 0., nullptr, 0., false, false, false, false, false, false, true);
        Arrival->SetFacilityPropFinish(AACEEnvCellActor::FacilityChairSetup, true);
        CaptureRoom(Arrival, TEXT("Chair"), TEXT("After"), 0., nullptr, 0., false, false, false, false, false, false, true);
    }
    if (bCapture)
    {
        Door->Appearance->RefreshFacilityDoorFinish(false);
        CaptureRoom(Arrival, TEXT("Door"), TEXT("Before"), 0., nullptr, 0., false, true);
        Door->Appearance->RefreshFacilityDoorFinish(true);
        CaptureRoom(Arrival, TEXT("Door"), TEXT("After"), 0., nullptr, 0., false, true);
        TArray<UMaterialInterface*> DoorMaterials = DoorLeaf->GetMaterials();
        if (auto* Second = Cast<UProceduralMeshComponent>(Door->Appearance->GetPartMesh(1))) DoorMaterials.Append(Second->GetMaterials());
        CaptureParallax(Arrival, TEXT("DoorDepth"), DoorMaterials, false);
    }
    if (bCapture)
    {
        Arrival->SetFacilityPropFinish(AACEEnvCellActor::FacilityBarrelSetup, false);
        CaptureRoom(Arrival, TEXT("Barrel"), TEXT("Before"), 0., nullptr, 0., true);
        CaptureRoom(Arrival, TEXT("BarrelLow"), TEXT("Before"), 0., nullptr, 0., true, false, false, true);
        Arrival->SetFacilityPropFinish(AACEEnvCellActor::FacilityBarrelSetup, true);
        CaptureRoom(Arrival, TEXT("Barrel"), TEXT("After"), 0., nullptr, 0., true);
        CaptureRoom(Arrival, TEXT("BarrelLow"), TEXT("After"), 0., nullptr, 0., true, false, false, true);
    }
    CaptureRoom(Corridor, TEXT("Corridor"), TEXT("After"));
    if (bCapture)
    {
        const auto CorridorEnhanced = Materials(Corridor);
        const auto LanternEnhanced = Lantern->GetMaterials();
        TestTrue(TEXT("Lantern bowl finish updates on the existing actor"), LanternEnhanced != LanternOriginal);
        for (int32 Slot = 0; Slot < LanternOriginal.Num(); ++Slot)
        {
            if (LanternEnhanced[Slot] == LanternOriginal[Slot]) continue;
            UTexture *Stock = nullptr, *Enhanced = nullptr;
            TestTrue(TEXT("Bowl keeps its authored texture"),
                LanternOriginal[Slot]->GetTextureParameterValue(TEXT("ACETexture"), Stock) &&
                LanternEnhanced[Slot]->GetTextureParameterValue(TEXT("ACETexture"), Enhanced) &&
                Stock && Stock == Enhanced);
        }
        Corridor->RefreshFacilityHub(false);
        TestTrue(TEXT("Lantern bowl restores its stock finish"), Lantern->GetMaterials() == LanternOriginal);
        for (int32 Slot = 0; Slot < CorridorEnhanced.Num(); ++Slot) Corridor->CellMesh->SetMaterial(Slot, CorridorEnhanced[Slot]);
        CaptureRoom(Corridor, TEXT("Lantern"), TEXT("Before"), 0., nullptr, 0., false, false, false, false, true);
        Corridor->RefreshFacilityHub(true);
        CaptureRoom(Corridor, TEXT("Lantern"), TEXT("After"), 0., nullptr, 0., false, false, false, false, true);
        int32 RoundedSections = 0;
        for (int32 Slot = 0; Slot < LanternOriginalIndices.Num(); ++Slot)
        {
            const auto* Section = Lantern->GetProcMeshSection(Slot);
            if (Section->ProcIndexBuffer.Num() <= LanternOriginalIndices[Slot]) continue;
            ++RoundedSections;
            TestFalse(TEXT("Rounded underside has no collision"), Section->bEnableCollision);
        }
        TestEqual(TEXT("Only the rim and underside sections are tessellated"), RoundedSections, 2);
        Corridor->SetFacilityLanternRounding(false);
        for (int32 Slot = 0; Slot < LanternOriginalIndices.Num(); ++Slot)
            TestEqual(TEXT("Original bowl topology is restored"), Lantern->GetProcMeshSection(Slot)->ProcIndexBuffer.Num(), LanternOriginalIndices[Slot]);
        CaptureRoom(Corridor, TEXT("Bowl"), TEXT("Before"), 0., nullptr, 0., false, false, false, true, true);
        Corridor->SetFacilityLanternRounding(true);
        CaptureRoom(Corridor, TEXT("Bowl"), TEXT("After"), 0., nullptr, 0., false, false, false, true, true);
        Corridor->SetFacilityLanternRounding(true, false);
        CaptureRoom(Corridor, TEXT("Rim"), TEXT("Before"), 0., nullptr, 0., false, false, false, false, true, true);
        Corridor->SetFacilityLanternRounding(true);
        CaptureRoom(Corridor, TEXT("Rim"), TEXT("After"), 0., nullptr, 0., false, false, false, false, true, true);
    }
    CaptureRoom(TorchRoom, TEXT("TorchRoom"), TEXT("After"));
    TArray<FColor> WithHolder;
    CaptureRoom(TorchRoom, TEXT("TorchAndFloor"), TEXT("After"), 340., &WithHolder, 92.);
    if (bCapture)
    {
        TorchRoom->RefreshFacilityHub(false);
        const auto Stock = Materials(TorchRoom);
        TorchRoom->RefreshFacilityHub(true);
        TArray<int32> FloorSlots;
        for (int32 Slot = 0; Slot < TorchEnhanced.Num(); ++Slot)
        {
            auto* Material = Cast<UMaterialInstanceDynamic>(TorchEnhanced[Slot]);
            if (Material && Material->K2_GetScalarParameterValue(TEXT("FacilityPavingJoints")) > 0.f)
                FloorSlots.Add(Slot);
        }
        TestFalse(TEXT("The torch room uses the enhanced flagstone material"), FloorSlots.IsEmpty());
        for (int32 Slot : FloorSlots) TorchRoom->CellMesh->SetMaterial(Slot, Stock[Slot]);
        CaptureRoom(TorchRoom, TEXT("Paving"), TEXT("Before"), 420., nullptr, 95., false, false, true);
        for (int32 Slot : FloorSlots) TorchRoom->CellMesh->SetMaterial(Slot, TorchEnhanced[Slot]);
        CaptureRoom(TorchRoom, TEXT("Paving"), TEXT("After"), 420., nullptr, 95., false, false, true);
        CaptureParallax(TorchRoom, TEXT("FloorDepth"), TorchEnhanced, true);
    }
    if (bCapture && World->GetFeatureLevel() >= ERHIFeatureLevel::SM5 &&
        !IsForwardShadingEnabled(GetFeatureLevelShaderPlatform(World->GetFeatureLevel())))
    {
        // The fixed oblique camera sees the foot of the corner in this rectangle.
        // Remove only the holder's angular mask; other lights, casters and exposure stay fixed.
        TArray<FColor> WithoutHolder;
        Capture->ShowFlags.SetTexturedLightProfiles(false);
        CaptureRoom(TorchRoom, TEXT("TorchAndFloor"), TEXT("Unshielded"), 340., &WithoutHolder, 92.);
        Capture->ShowFlags.SetTexturedLightProfiles(true);
        if (!TestEqual(TEXT("Holder control frame size"), WithoutHolder.Num(), 1000 * 700) ||
            !TestEqual(TEXT("Holder frame size"), WithHolder.Num(), WithoutHolder.Num())) return false;
        int32 Penumbra = 0, DarkerCenter = 0;
        for (int32 Y = 530; Y < 604; ++Y) for (int32 X = 413; X < 577; ++X)
        {
            const int32 I = Y * 1000 + X;
            const float Full = FLinearColor(WithoutHolder[I]).R;
            if (Full < .05f) continue;
            const float Ratio = FLinearColor(WithHolder[I]).R / Full;
            Penumbra += Ratio > .40f && Ratio < .83f;
            DarkerCenter += Ratio <= .40f;
        }
        AddInfo(FString::Printf(TEXT("Floor below holder: %d partially shadowed pixels, %d in the darker center"), Penumbra, DarkerCenter));
        TestTrue(TEXT("Holder retains a shadow with a broad transition"), Penumbra > 900 && DarkerCenter > 30);
    }
    if (bCapture)
    {
        for (const double Distance : {95., 320.})
        {
            const TCHAR* View = Distance < 100. ? TEXT("FlameClose") : TEXT("FlameGameplay");
            TArray<FColor> Soft, Stock, NoGlow;
            CaptureRoom(TorchRoom, View, TEXT("After"), Distance, &Soft);
            SetRoomGlow(false);
            CaptureRoom(TorchRoom, View, TEXT("StockGlow"), Distance, &Stock);
            // Same light, fire, exposure and camera. Removing only the halo exposes its footprint.
            const auto Hidden = HideParticleSurface(TorchRoom, GlowOriginal);
            CaptureRoom(TorchRoom, View, TEXT("NoGlow"), Distance, &NoGlow);
            for (auto* Mesh : Hidden) Mesh->SetVisibility(true);
            SetRoomGlow(true);
            if (Soft.Num() != 700000 || Stock.Num() != Soft.Num() || NoGlow.Num() != Soft.Num()) return false;
            auto Contribution = [&](const TArray<FColor>& Image, int32 I)
            {
                return FMath::Max3(int32(Image[I].R) - NoGlow[I].R,
                    int32(Image[I].G) - NoGlow[I].G, int32(Image[I].B) - NoGlow[I].B);
            };
            int32 StockEdges = 0, RetainedEdges = 0, HaloPixels = 0;
            for (int32 I = 1001; I < Soft.Num(); ++I)
            {
                HaloPixels += Contribution(Soft, I) >= 8;
                if (I % 1000 == 0) continue;
                for (const int32 Adjacent : { I - 1, I - 1000 })
                {
                    const int32 A = Contribution(Stock, I), B = Contribution(Stock, Adjacent);
                    if (FMath::Min(A, B) > 2 || FMath::Max(A, B) < 20) continue;
                    ++StockEdges;
                    RetainedEdges += FMath::Abs(Contribution(Soft, I) - Contribution(Soft, Adjacent)) >= 12;
                }
            }
            AddInfo(FString::Printf(TEXT("%s: %d sharp halo transitions in stock, %d retained, %d visible soft-glow pixels"),
                View, StockEdges, RetainedEdges, HaloPixels));
            TestTrue(TEXT("Halo has a visible soft center"), HaloPixels >= 24);
            TestTrue(TEXT("Feathering removes the stock halo boundary"), RetainedEdges <= .1f * StockEdges);
        }
    }

    // Isolate the cast light while the room materials, camera and particle frame stay fixed.
    TArray<AACEEnvCellActor*> LitRooms;
    for (auto* Room : Rooms)
    {
        if (!Room->UsesFacilityTorchSpill()) continue;
        LitRooms.Add(Room);
        Room->AdjustFacilityLight(EACEFacilityLightAction::ToggleTorchSpill, FVector::ZeroVector, FVector::RightVector);
    }
    TestFalse(TEXT("Torch room uses original cast light for comparison"), TorchRoom->UsesFacilityTorchSpill());
    TestTrue(TEXT("Torch comparison preserves room materials"), Materials(TorchRoom) == TorchEnhanced);
    CheckParticles(true);
    CaptureRoom(Arrival, TEXT("Arrival"), TEXT("StockLight"));
    CaptureRoom(TorchRoom, TEXT("FlameClose"), TEXT("StockLight"), 95.);
    CaptureRoom(TorchRoom, TEXT("FlameGameplay"), TEXT("StockLight"), 320.);
    if (bCapture)
    {
        SetRoomGlow(false);
        CaptureRoom(TorchRoom, TEXT("TorchAndFloor"), TEXT("OriginalTorch"), 340., nullptr, 92.);
        SetRoomGlow(true);
    }
    for (auto* Room : LitRooms)
        Room->AdjustFacilityLight(EACEFacilityLightAction::ToggleTorchSpill, FVector::ZeroVector, FVector::RightVector);

    SetEnhanced(false);
    RefreshLights();
    TestTrue(TEXT("Disabling restores arrival materials"), Materials(Arrival) == ArrivalOriginal);
    TestTrue(TEXT("Disabling restores corridor materials"), Materials(Corridor) == CorridorOriginal);
    TestTrue(TEXT("Disabling restores the streamed barrels"), Barrel->GetMaterials() == BarrelOriginal);
    TestTrue(TEXT("Disabling restores stock barrel geometry"), Barrel->bRenderInMainPass && !RoundedBarrel->bRenderInMainPass);
    TestTrue(TEXT("Disabling restores the stock chairs"), StockChairs->bRenderInMainPass && !Chair->bRenderInMainPass);
    TestTrue(TEXT("Disabling restores the interactive door"), DoorLeaf->GetMaterials() == DoorOriginal);
    TestTrue(TEXT("Unrelated dungeon remains unchanged"), Materials(OutsideHub) == OutsideOriginal);
    for (int32 Slot = 0; Slot < TableOriginal.Num(); ++Slot)
        TestTrue(TEXT("Disabling restores the streamed table"), Table->GetMaterial(Slot) == TableOriginal[Slot]);
    TestTrue(TEXT("A newly streamed room also restores its materials"), Materials(TorchRoom) != TorchEnhanced);
    const auto TorchOriginal = Materials(TorchRoom);
    CheckParticles(false);
    CaptureRoom(TorchRoom, TEXT("TorchRoom"), TEXT("Before"));
    CaptureRoom(TorchRoom, TEXT("FlameClose"), TEXT("Before"), 95.);
    CaptureRoom(TorchRoom, TEXT("FlameGameplay"), TEXT("Before"), 320.);

    SetEnhanced(true);
    TestTrue(TEXT("Re-enabling updates an already streamed room"), Materials(TorchRoom) != TorchOriginal);
    CheckParticles(true);
    const bool bTabletopSamples = FParse::Param(FCommandLine::Get(), TEXT("ACEFacilityTabletopSample"));
    if (bCapture && (bTabletopSamples || FParse::Param(FCommandLine::Get(), TEXT("ACEFacilityFurnitureSample"))))
    {
        struct FSample { uint32 Cell; uint32 Setup; const TCHAR* Name; };
        const FSample Samples[] = {
            {0x8A020278u, 0x02000183u, TEXT("Bookcase")}, {0x8A0202C3u, 0x02000120u, TEXT("Bench")},
            {0x8A0202C3u, 0x02000FA1u, TEXT("Crate")}, {0x8A0202C2u, 0x02001149u, TEXT("Chest")},
            {0x8A0202C2u, 0x02000F45u, TEXT("OlthoiChest")}
        };
        const FSample TabletopSamples[] = {
            {0x8A0202E6u, 0x020001F2u, TEXT("Platter")}, {0x8A0202E6u, 0x020000E6u, TEXT("Cup")},
            {0x8A0202E6u, 0x020000E8u, TEXT("Tankard")}
        };
        bTabletopView = bTabletopSamples;
        for (const auto& Sample : bTabletopSamples ? MakeArrayView(TabletopSamples) : MakeArrayView(Samples))
        {
            auto** Existing = Rooms.FindByPredicate([&](const auto* Room){ return uint32(Room->EnvCellId) == Sample.Cell; });
            auto* Room = Existing ? *Existing : LoadRoom(Sample.Cell);
            if (!Room) return false;
            Rooms.AddUnique(Room);
            UInstancedStaticMeshComponent* BenchStock = nullptr;
            UInstancedStaticMeshComponent* BenchVisual = nullptr;
            if (Sample.Setup == 0x02000FA1u)
            {
                // No authored instance of this wooden supply crate is present in the hub.
                // Use the bench's floor position for a matching in-engine comparison.
                BenchStock = Room->StaticObjectHisms.FindRef(0x02000120u).Get();
                BenchVisual = Room->FacilityFurnitureVisuals.FindRef(0x02000120u).Get();
                FTransform Anchor;
                if (!BenchStock || !BenchVisual || !BenchStock->GetInstanceTransform(0, Anchor, true)) return false;
                Dat->GetOrBuildSetupMesh(Sample.Setup, 100.f, UACEDatSubsystem::ACEPlacementResting);
                auto* Crate = Room->GetOrCreateStaticHism(Dat, Sample.Setup);
                if (!TestNotNull(TEXT("Stock wooden crate meshes in the preview room"), Crate)) return false;
                const double BenchBase = BenchStock->GetStaticMesh()->GetBoundingBox().Min.Z;
                const double CrateBase = Crate->GetStaticMesh()->GetBoundingBox().Min.Z;
                Anchor.AddToTranslation(FVector::UpVector * (BenchBase - CrateBase));
                Crate->AddInstance(Anchor, true);
                Room->RefreshFacilityFurniture();
                BenchStock->SetCastHiddenShadow(false);
                BenchVisual->SetCastHiddenShadow(false);
                BenchStock->SetVisibility(false);
                BenchVisual->SetVisibility(false);
            }
            auto* Stock = Room->StaticObjectHisms.FindRef(Sample.Setup).Get();
            auto* Visual = Room->FacilityFurnitureVisuals.FindRef(Sample.Setup).Get();
            if (!TestNotNull(TEXT("Furniture retains its original instance"), Stock) ||
                !TestNotNull(TEXT("Furniture has a shared enhanced instance batch"), Visual)) return false;
            TestEqual(TEXT("Furniture draw copies every placement"), Visual->GetInstanceCount(), Stock->GetInstanceCount());
            TestEqual(TEXT("Enhanced batch has no collision"), Visual->GetCollisionEnabled(), ECollisionEnabled::NoCollision);
            const int32 StockTriangles = Stock->GetStaticMesh()->GetNumTriangles(0);
            const int32 VisualTriangles = Visual->GetStaticMesh()->GetNumTriangles(0);
            if (Sample.Setup == 0x02000183u || Sample.Setup == 0x02001149u || Sample.Setup == 0x02000F45u)
                TestTrue(TEXT("Selected furniture surfaces gain physical relief geometry"), VisualTriangles > StockTriangles + 100);
            if (bTabletopView)
            {
                float Roughness = 0.f;
                const auto* Finish = Visual->GetMaterial(0);
                TestTrue(TEXT("Tabletop prop uses the shared metal finish"), Finish &&
                    Finish->GetScalarParameterValue(TEXT("FacilityRoughness"), Roughness) && FMath::IsNearlyEqual(Roughness, .53f));
                TestTrue(TEXT("Tabletop prop gains its rounded rim geometry"), VisualTriangles > StockTriangles + 390);
                if (Sample.Setup == 0x020000E8u)
                    TestTrue(TEXT("Tankard gains a rounded handle"), VisualTriangles > StockTriangles + 900);
            }
            if (Sample.Setup == 0x02000183u)
            {
                int32 BookcaseFaces = 0;
                for (auto* Slot : Visual->GetMaterials())
                {
                    float Profile = 0.f;
                    if (Slot && Slot->GetScalarParameterValue(TEXT("FacilityFurnitureProfile"), Profile) && Profile == 1.f)
                        ++BookcaseFaces;
                }
                TestEqual(TEXT("Shelf depth applies only to the painted bookcase face"), BookcaseFaces, 1);
            }
            const auto Collision = Stock->GetCollisionEnabled();
            FTransform Placement;
            if (!TestTrue(TEXT("Furniture capture finds its stock placement"), Stock->GetInstanceTransform(0, Placement, true))) return false;
            const FTransform AuthoredPlacement = Placement;
            const bool bPlatter = bTabletopView && Sample.Setup == 0x020001F2u;
            if (bPlatter)
            {
                // Show both platter meshes at the same tabletop height for the geometry comparison.
                if (!TestTrue(TEXT("Platter preview finds its raised visual placement"), Visual->GetInstanceTransform(0, Placement, true))) return false;
                TestTrue(TEXT("Platter render-only lift clears the tabletop"),
                    FMath::IsNearlyEqual(Placement.GetLocation().Z - AuthoredPlacement.GetLocation().Z, 5., .01));
                Stock->UpdateInstanceTransform(0, Placement, true, true, true);
            }
            // Frame the rendered tabletop props without the engine's small-mesh culling margins.
            const UStaticMesh* StockMesh = Stock->GetStaticMesh();
            FurnitureView = (bTabletopView && StockMesh->GetRenderData()
                ? StockMesh->GetRenderData()->Bounds.GetBox() : StockMesh->GetBoundingBox()).TransformBy(Placement);
            const FVector Center = FurnitureView.GetCenter();
            const FVector Inward = (Room->CellMesh->Bounds.Origin - Center).GetSafeNormal2D();
            TArray<UInstancedStaticMeshComponent*> HiddenTabletopProps;
            if (bTabletopView && Sample.Setup != 0x020000E6u)
            {
                if (Sample.Setup == 0x020000E8u)
                {
                    const FVector HandleSide = Placement.TransformVectorNoScale(FVector::RightVector).GetSafeNormal2D();
                    const FVector Side = FVector::CrossProduct(HandleSide, FVector::UpVector);
                    TabletopFacing = (.75 * HandleSide + (FVector::DotProduct(Side, Inward) >= 0. ? .8 : -.8) * Side).GetSafeNormal();
                }
                const FBox ReviewSpace = FurnitureView.ExpandBy(FVector(12., 12., 30.));
                for (const auto& Other : Room->StaticObjectHisms)
                {
                    if (Other.Key == Sample.Setup || !Other.Value || !Other.Value->IsVisible()) continue;
                    const UStaticMesh* OtherMesh = Other.Value->GetStaticMesh();
                    if (!OtherMesh || !OtherMesh->GetRenderData()) continue;
                    const FBox Local = OtherMesh->GetRenderData()->Bounds.GetBox();
                    if (Local.GetExtent().GetMax() > 55.) continue;
                    for (int32 Index = 0; Index < Other.Value->GetInstanceCount(); ++Index)
                    {
                        FTransform WorldPlacement;
                        if (!Other.Value->GetInstanceTransform(Index, WorldPlacement, true) ||
                            !ReviewSpace.Intersect(Local.TransformBy(WorldPlacement))) continue;
                        HiddenTabletopProps.Add(Other.Value.Get());
                        if (auto* Enhanced = Room->FacilityFurnitureVisuals.FindRef(Other.Key).Get(); Enhanced && Enhanced->IsVisible())
                            HiddenTabletopProps.Add(Enhanced);
                        break;
                    }
                }
                for (auto* Hidden : HiddenTabletopProps) Hidden->SetVisibility(false);
            }
            auto* Inspection = NewObject<UPointLightComponent>(Room);
            Inspection->SetMobility(EComponentMobility::Movable);
            Inspection->SetUseInverseSquaredFalloff(false);
            Inspection->SetLightingChannels(false, true, false);
            Inspection->SetCastShadows(false);
            Inspection->SetAttenuationRadius(630.f);
            Inspection->SetLightColor(FLinearColor(1.f, .88f, .72f));
            Inspection->SetIntensity(5.7f);
            Inspection->SetWorldLocation(Center + 140. * Inward - 72. * FVector::CrossProduct(Inward, FVector::UpVector)
                + FVector::UpVector * 110.);
            Inspection->RegisterComponentWithWorld(World);
            Room->bHubEnhanced = false;
            Room->RefreshFacilityFurniture();
            TestTrue(TEXT("Stock batch restored"), Stock->bRenderInMainPass && !Visual->bRenderInMainPass);
            CaptureRoom(Room, Sample.Name, TEXT("Before"));
            Room->bHubEnhanced = true;
            Room->RefreshFacilityFurniture();
            TestEqual(TEXT("Stock furniture collision is preserved"), Stock->GetCollisionEnabled(), Collision);
            TestTrue(TEXT("Enhanced batch replaces the stock draw"), Visual->bRenderInMainPass && !Stock->bRenderInMainPass);
            if (Visual->GetStaticMesh() != Stock->GetStaticMesh())
                TestTrue(TEXT("Rounded furniture mesh is reused from the DAT subsystem cache"),
                    Dat->GetOrCreateFacilityFurnitureMesh(*Stock->GetStaticMesh(), 100.f, Sample.Setup) == Visual->GetStaticMesh());
            CaptureRoom(Room, Sample.Name, TEXT("After"));
            AddInfo(FString::Printf(TEXT("Shared furniture %s mesh=%s instances=%d bounds=%s slots=%d triangles=%d->%d"), Sample.Name,
                Stock->GetStaticMesh() == Visual->GetStaticMesh() ? TEXT("fallback") : TEXT("mesh"), Visual->GetInstanceCount(),
                *FurnitureView.GetSize().ToCompactString(), Stock->GetNumMaterials(), StockTriangles, VisualTriangles));
            if (BenchStock)
            {
                BenchStock->SetVisibility(true);
                BenchVisual->SetVisibility(true);
                BenchStock->SetCastHiddenShadow(true);
                BenchVisual->SetCastHiddenShadow(true);
            }
            Inspection->DestroyComponent();
            if (bPlatter) Stock->UpdateInstanceTransform(0, AuthoredPlacement, true, true, true);
            for (auto* Hidden : HiddenTabletopProps) Hidden->SetVisibility(true);
            TabletopFacing = FVector::ZeroVector;
            FurnitureView.Init();
        }
        bTabletopView = false;
    }
    if (bCapture)
    {
        FString PortalPlacementsPath;
        bPortalRoster = FParse::Value(FCommandLine::Get(), TEXT("ACEFacilityPortalPlacements="), PortalPlacementsPath);
        TArray<FString> Placements;
        if (bPortalRoster)
        {
            if (!TestTrue(TEXT("Load the portal placement roster"), FFileHelper::LoadFileToStringArray(Placements, *PortalPlacementsPath)))
                return false;
        }
        else Placements.Add(TEXT("78A020BC\t8A0201F4\t020001B3\t42815\tEastham Portal\t109.997\t-37.5519\t-.063\t1\t0\t0\t0"));

        auto GetRoom = [&](uint32 CellId) -> AACEEnvCellActor*
        {
            if (auto** Existing = Rooms.FindByPredicate([CellId](const auto* Room){ return uint32(Room->EnvCellId) == CellId; }))
                return *Existing;
            auto* Loaded = LoadRoom(CellId);
            if (Loaded) Rooms.Add(Loaded);
            return Loaded;
        };
        auto* Lights = World->GetSubsystem<UACEEffectLightSubsystem>();
        for (const FString& Entry : Placements)
        {
            TArray<FString> Field;
            Entry.ParseIntoArray(Field, TEXT("\t"), false);
            if (!TestEqual(TEXT("Portal roster column count"), Field.Num(), 12)) return false;
            auto ReadHex = [&](int32 Index){ return uint32(FCString::Strtoui64(*Field[Index], nullptr, 16)); };

            FACEWorldObject PortalObject;
            PortalObject.Guid = ReadHex(0);
            PortalObject.WeenieClassId = FCString::Atoi(*Field[3]);
            PortalObject.Name = Field[4];
            PortalObject.SetupId = ReadHex(2);
            PortalObject.ItemType = ACEItemType::Portal;
            PortalObject.ObjectDescriptionFlags = ACEObjectDescFlag::Portal;
            PortalObject.PhysicsState = ACEPhysicsState::Ethereal;
            PortalObject.bHasPosition = true;
            const uint32 CellId = ReadHex(1);
            PortalObject.Position.CellId = CellId;
            PortalObject.Position.Location = FVector(FCString::Atod(*Field[5]), FCString::Atod(*Field[6]), FCString::Atod(*Field[7]));
            PortalObject.Position.RotationW = FCString::Atof(*Field[8]);
            PortalObject.Position.RotationXYZ = FVector(FCString::Atod(*Field[9]), FCString::Atod(*Field[10]), FCString::Atod(*Field[11]));
            if (!TestTrue(TEXT("Portal roster contains a Facility Hub interior cell"), AACEEnvCellActor::IsFacilityHub(CellId))) return false;
            auto* PortalRoom = GetRoom(CellId);
            if (!PortalRoom) return false;
            PortalNeighbors.Reset();
            if (const auto* Built = Dat->FindEnvCellMesh(CellId, 100.f))
            {
                TArray<uint32> AdjacentCells;
                for (const auto& Link : Built->CellPortals)
                {
                    const uint32 Adjacent = (CellId & 0xFFFF0000u) | Link.OtherCellId;
                    if (Adjacent != CellId && AACEEnvCellActor::IsFacilityHub(Adjacent)) AdjacentCells.AddUnique(Adjacent);
                }
                AdjacentCells.Sort();
                for (uint32 Adjacent : AdjacentCells)
                    if (auto* Neighbor = GetRoom(Adjacent)) PortalNeighbors.Add(Neighbor);
            }
            HubPortal = World->SpawnActor<AACEWorldEntityActor>();
            HubPortal->InitializeFromObject(PortalObject, 100.f, false);
            HubPortal->SetActorLocationAndRotation(FACEPosition::AceVectorToUnreal(PortalObject.Position.Location, 100.f),
                PortalObject.Position.ToUnrealQuat());
            if (!TestTrue(*FString::Printf(TEXT("%s renders from its stock setup"), *PortalObject.Name),
                HubPortal->ApplyDatAppearanceFromObject(PortalObject))) return false;
            HubPortal->SetActorHiddenInGame(false);
            SetEnhanced(false);
            PortalRoom->RefreshFacilityHub(true);
            for (auto* Neighbor : PortalNeighbors) Neighbor->RefreshFacilityHub(true);
            for (int32 Frame = 0; Frame < 180; ++Frame)
                HubPortal->ScriptComponent->TickComponent(1.f / 60.f, LEVELTICK_All, nullptr);
            TestEqual(TEXT("Portal light uses its authored Facility Hub cell"), uint32(HubPortal->GetLastAceCellId()), CellId);
            const FString Key = bPortalRoster ? TEXT("Portal-") + Field[0] : TEXT("Portal");
            CaptureRoom(PortalRoom, *Key, TEXT("Before"), 0., nullptr, 0., false, false, false, false, false, false, false, true);
            SetEnhanced(true);
            // Re-evaluate light submission while holding the original swirl on the same frame.
            HubPortal->ScriptComponent->SetCosmeticParticlesHidden(PortalRoom, true);
            HubPortal->ScriptComponent->SetCosmeticParticlesHidden(PortalRoom, false);
            CaptureRoom(PortalRoom, *Key, TEXT("After"), 0., nullptr, 0., false, false, false, false, false, false, false, true);
            const int32 Count = Lights->GetVisibleLightCount(HubPortal->ScriptComponent);
            TestEqual(*FString::Printf(TEXT("%s receives one pooled light"), *PortalObject.Name), Count, 1);
            if (bPortalRoster && !PortalRoom->FacilityPortalBaseVisuals.IsEmpty())
            {
                const uint32 BaseSetup = AACEEnvCellActor::FacilityPortalBaseSetup;
                auto* Stock = PortalRoom->StaticObjectHisms.FindRef(BaseSetup).Get();
                PortalBaseView = PortalRoom->FacilityPortalBaseVisuals[0].Get();
                TestNotNull(TEXT("The original portal base instance is present"), Stock);
                TestEqual(TEXT("Enhanced portal base is render-only"), PortalBaseView->GetCollisionEnabled(), ECollisionEnabled::NoCollision);
                const auto Collision = Stock ? Stock->GetCollisionEnabled() : ECollisionEnabled::NoCollision;
                const FString BaseKey = TEXT("Base-") + Field[0];
                TArray<FColor> Before, After;
                PortalRoom->SetFacilityPropFinish(BaseSetup, false);
                TestTrue(TEXT("The stock portal base is visible before enhancement"), Stock && Stock->bRenderInMainPass && !PortalBaseView->bRenderInMainPass);
                CaptureRoom(PortalRoom, *BaseKey, TEXT("Before"), 0., &Before, 0., false, false, false, false, false, false, false, true);
                PortalRoom->SetFacilityPropFinish(BaseSetup, true);
                TestTrue(TEXT("The enhanced portal base replaces the stock draw"), Stock && !Stock->bRenderInMainPass && PortalBaseView->bRenderInMainPass);
                if (Stock) TestEqual(TEXT("The original portal base retains collision"), Stock->GetCollisionEnabled(), Collision);
                CaptureRoom(PortalRoom, *BaseKey, TEXT("After"), 0., &After, 0., false, false, false, false, false, false, false, true);
                TestTrue(TEXT("The same portal glow shows a visible base difference"), Before.Num() > 0 && Before.Num() == After.Num() && Before != After);
                PortalBaseView = nullptr;
            }
            AddInfo(FString::Printf(TEXT("Portal roster %s %s setup=%08X lights=%d"), *Field[0], *PortalObject.Name, PortalObject.SetupId, Count));
            Lights->RemoveParticles(HubPortal->ScriptComponent);
            HubPortal->Destroy();
            HubPortal = nullptr;
        }
    }
    return !HasAnyErrors();
}
#endif
