#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Misc/AutomationTest.h"
#include "ACECharacterAppearanceComponent.h"
#include "ACEDatSubsystem.h"
#include "ACEEffectLightSubsystem.h"
#include "ACEEnvCellActor.h"
#include "ACEFacilityTorch.h"
#include "ACERegionSceneryActor.h"
#include "ACERuntimeOptions.h"
#include "ACEScriptComponent.h"
#include "ACEWorldEntityActor.h"
#include "AssetCompilingManager.h"
#include "Components/PointLightComponent.h"
#include "Components/SceneCaptureComponent2D.h"
#include "Dat/ACEEnvCellMeshBuilder.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "ImageUtils.h"
#include "Materials/MaterialInterface.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/ScopeExit.h"
#include "ProceduralMeshComponent.h"
#include "RenderingThread.h"
#include "RenderUtils.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEMatchingLightsTest, "ACE.Rendering.MatchingLights",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FACEMatchingLightsTest::RunTest(const FString&)
{
    FString Directory;
    if (!FParse::Value(FCommandLine::Get(), TEXT("ACEFacilityDat="), Directory))
    {
        AddInfo(TEXT("Supply -ACEFacilityDat to load the stock DAT placements."));
        return true;
    }
    FString CaptureFolder;
    const bool bCapture = FParse::Value(FCommandLine::Get(), TEXT("ACEFacilityCaptureDir="), CaptureFolder)
        && FApp::CanEverRender() && !GUsingNullRHI;
    if (bCapture) IFileManager::Get().MakeDirectory(*CaptureFolder, true);

    const float PreviousMatching = ACERuntimeOptions::Get(TEXT("EnhancedMatchingAssets"));
    const float PreviousHub = ACERuntimeOptions::Get(TEXT("EnhancedFacilityHub"));
    const float PreviousUniform = ACERuntimeOptions::Get(TEXT("UniformDungeonLighting"));
    const float PreviousLighting = ACERuntimeOptions::Get(TEXT("DynamicLightingQuality"));
    ON_SCOPE_EXIT
    {
        ACERuntimeOptions::Set(TEXT("EnhancedMatchingAssets"), PreviousMatching);
        ACERuntimeOptions::Set(TEXT("EnhancedFacilityHub"), PreviousHub);
        ACERuntimeOptions::Set(TEXT("UniformDungeonLighting"), PreviousUniform);
        ACERuntimeOptions::Set(TEXT("DynamicLightingQuality"), PreviousLighting);
        ACERuntimeOptions::Apply();
    };
    auto SetMatching = [](bool bEnabled)
    {
        ACERuntimeOptions::Set(TEXT("EnhancedMatchingAssets"), bEnabled ? 1.f : 0.f);
        ACERuntimeOptions::Apply();
    };
    ACERuntimeOptions::Set(TEXT("EnhancedFacilityHub"), 0.f);
    ACERuntimeOptions::Set(TEXT("UniformDungeonLighting"), 0.f);
    ACERuntimeOptions::Set(TEXT("DynamicLightingQuality"), 2.f);
    SetMatching(false);
    if (!TestFalse(TEXT("Matching assets starts disabled for comparison"), ACERuntimeOptions::EnhancedMatchingAssets())) return false;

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
    auto* Lights = World->GetSubsystem<UACEEffectLightSubsystem>();
    if (!TestTrue(TEXT("Load stock DAT directory"), Dat->LoadDatDirectory(Directory))) return false;

    auto TickEmitter = [](UACEScriptComponent* Script)
    {
        if (!Script) return;
        for (int32 Frame = 0; Frame < 120; ++Frame) Script->TickComponent(1.f / 60.f, LEVELTICK_All, nullptr);
    };
    auto LoadRoom = [&](uint32 CellId) -> AACEEnvCellActor*
    {
        if (!TestFalse(TEXT("Placement is outside the Facility Hub"), AACEEnvCellActor::IsFacilityHub(CellId))) return nullptr;
        const auto* Built = Dat->GetOrBuildEnvCellMesh(CellId, 100.f);
        if (!TestNotNull(TEXT("Build placed object's stock room"), Built)) return nullptr;
        for (const auto& Stab : Built->StaticObjects)
            Dat->GetOrBuildSetupMesh(Stab.Id, 100.f, UACEDatSubsystem::ACEPlacementResting);
        auto* Room = World->SpawnActor<AACEEnvCellActor>();
        if (!TestTrue(TEXT("Load placed object's stock room"), Room->LoadEnvCell(CellId, FVector::ZeroVector))) return nullptr;
        Room->SetEnvCellHiddenInGame(false);
        Room->StaticObjectsPerTick = 16;
        Room->StaticObjectTimeBudgetMs = 32.f;
        Room->EnsureStaticObjectsQueued();
        for (int32 Iteration = 0; Iteration < 200 && Room->HasPendingStaticObjects(); ++Iteration)
        {
            ++GFrameCounter;
            Room->Tick(1.f / 60.f);
        }
        TestFalse(TEXT("Room stabs finish streaming"), Room->HasPendingStaticObjects());
        for (TActorIterator<AACERegionSceneryActor> It(World); It; ++It)
            if (It->GetOwner() == Room) TickEmitter(It->ScriptComponent);
        return Room;
    };
    auto SpawnObject = [&](const FACEWorldObject& Object) -> AACEWorldEntityActor*
    {
        auto* Actor = World->SpawnActor<AACEWorldEntityActor>();
        Actor->InitializeFromObject(Object, 100.f, false);
        Actor->SetActorLocationAndRotation(FACEPosition::AceVectorToUnreal(Object.Position.Location, 100.f), Object.Position.ToUnrealQuat());
        if (!TestTrue(TEXT("Placed object's stock Setup renders"), Actor->ApplyDatAppearanceFromObject(Object))) return nullptr;
        Actor->SetActorHiddenInGame(false);
        TickEmitter(Actor->ScriptComponent);
        return Actor;
    };

    constexpr int32 Width = 1000, Height = 700;
    auto* Capture = NewObject<USceneCaptureComponent2D>(World->SpawnActor<AActor>());
    auto* Target = NewObject<UTextureRenderTarget2D>(Capture);
    if (bCapture)
    {
        Target->InitAutoFormat(Width, Height);
        Capture->TextureTarget = Target;
        Capture->CaptureSource = SCS_FinalColorLDR;
        Capture->bCaptureEveryFrame = false;
        Capture->bCaptureOnMovement = false;
        Capture->ShowFlags.SetEyeAdaptation(false);
        Capture->ShowFlags.SetFog(false);
        Capture->ShowFlags.SetAtmosphere(false);
        Capture->ShowFlags.SetAntiAliasing(false);
        Capture->FOVAngle = 70.f;
        Capture->RegisterComponent();
    }
    auto Compare = [&](const TCHAR* Name, const FVector& Aim, const FVector& Eye,
        TFunctionRef<void(bool)> Update, TFunctionRef<void()> Restore)
    {
        TArray<FColor> Before, After;
        for (bool bEnhanced : {false, true})
        {
            SetMatching(bEnhanced);
            Update(bEnhanced);
            Lights->RefreshLights(1.f);
            if (!bCapture) continue;
            FAssetCompilingManager::Get().FinishAllCompilation();
            Capture->SetWorldLocationAndRotation(Eye, (Aim - Eye).Rotation());
            World->SendAllEndOfFrameUpdates();
            Capture->CaptureScene();
            FlushRenderingCommands();
            auto& Pixels = bEnhanced ? After : Before;
            if (!TestTrue(TEXT("Read comparison pixels"), Target->GameThread_GetRenderTargetResource()->ReadPixels(Pixels))) continue;
            for (auto& Pixel : Pixels) Pixel.A = 255;
            TArray64<uint8> PNG;
            FImageUtils::PNGCompressImageArray(Width, Height, Pixels, PNG);
            const FString File = CaptureFolder / FString::Printf(TEXT("%s-%s.png"), Name, bEnhanced ? TEXT("After") : TEXT("Before"));
            TestTrue(TEXT("Save comparison PNG"), FFileHelper::SaveArrayToFile(PNG, *File));
        }
        if (bCapture)
            TestTrue(*FString::Printf(TEXT("%s changes the captured image"), Name), Before.Num() == Width * Height && After.Num() == Before.Num() && Before != After);
        SetMatching(false);
        Restore();
    };
    auto InwardFrom = [](AACEEnvCellActor* Room, const FVector& Point)
    {
        return (Room->CellMesh->Bounds.Origin - Point).GetSafeNormal2D();
    };

    {
        // Stock server placement for the same two-leaf setup used in the Hub.
        FACEWorldObject Object;
        Object.Guid = 0x7536000Du;
        Object.WeenieClassId = 15451;
        Object.Name = TEXT("Door");
        Object.SetupId = 0x02000C9Du;
        Object.MotionTableId = 0x09000022u;
        Object.ObjectDescriptionFlags = ACEObjectDescFlag::Door;
        Object.bHasPosition = true;
        Object.Position.CellId = 0x53600107u;
        Object.Position.Location = FVector(0., -35.245, 0.);
        Object.Position.RotationW = 1.f;
        auto* Room = LoadRoom(Object.Position.CellId);
        auto* Door = Room ? SpawnObject(Object) : nullptr;
        if (!Door) return false;
        auto* Leaf = Cast<UProceduralMeshComponent>(Door->Appearance->GetPartMesh(0));
        auto* Lintel = Cast<UProceduralMeshComponent>(Door->Appearance->GetPartMesh(2));
        if (!TestNotNull(TEXT("Door leaf"), Leaf) || !TestNotNull(TEXT("Door lintel"), Lintel)) return false;
        const auto Original = Leaf->GetMaterials();
        const auto Trim = Lintel->GetMaterials();
        const FVector Aim = Door->GetActorLocation() + FVector::UpVector * 154.;
        const FVector Inward = InwardFrom(Room, Aim);
        auto* Fill = NewObject<UPointLightComponent>(Door);
        Fill->SetMobility(EComponentMobility::Movable);
        Fill->SetUseInverseSquaredFalloff(false);
        Fill->SetCastShadows(false);
        Fill->SetLightingChannels(true, true, false);
        Fill->SetLightColor(FLinearColor(1.f, .86f, .73f));
        Fill->SetAttenuationRadius(720.f);
        Fill->SetIntensity(3.25f);
        Fill->SetWorldLocation(Aim + Inward * 166. - FVector::CrossProduct(Inward, FVector::UpVector) * 70. +
            FVector::UpVector * 81.);
        Fill->RegisterComponentWithWorld(World);
        Compare(TEXT("Door"), Aim, Aim + Inward * 325. + FVector::CrossProduct(Inward, FVector::UpVector) * 62.,
            [&](bool bEnhanced)
            {
                TestEqual(TEXT("The moving door leaf toggles its finish"), Leaf->GetMaterials() != Original, bEnhanced);
                TestTrue(TEXT("The lintel retains its original materials"), Lintel->GetMaterials() == Trim);
            }, [&] { TestTrue(TEXT("Stock door leaf is restored"), Leaf->GetMaterials() == Original); });
        Door->Destroy();
        Room->Destroy();
    }

    {
        constexpr uint32 CellId = 0x00070202u;
        auto* Room = LoadRoom(CellId);
        if (!Room) return false;
        const auto* Built = Dat->FindEnvCellMesh(CellId, 100.f);
        const auto Anchors = ACEFacilityTorch::GetFlamePositions(*Dat, *Built, 100.f);
        if (!TestFalse(TEXT("Town Network room has stock sconce lights"), Anchors.IsEmpty())) return false;
        AACERegionSceneryActor* Mount = nullptr;
        for (TActorIterator<AACERegionSceneryActor> It(World); It; ++It)
            if (It->GetOwner() == Room && It->ActorHasTag(ACEFacilityTorch::MountTag)) { Mount = *It; break; }
        if (!TestNotNull(TEXT("Town Network room has a live stock sconce"), Mount)) return false;
        const FVector Flame = Room->GetActorTransform().TransformPosition(Anchors[0]);
        const FVector Inward = InwardFrom(Room, Flame);
        Compare(TEXT("Sconce"), Flame - FVector::UpVector * 52., Flame + Inward * 285. - FVector::UpVector * 28.,
            [&](bool bEnhanced)
            {
                TestEqual(TEXT("Stock sconce halo toggles"), Mount->ActorHasTag(ACEFacilityTorch::SoftGlowTag), bEnhanced);
            }, [&] { TestFalse(TEXT("Stock sconce halo is restored"), Mount->ActorHasTag(ACEFacilityTorch::SoftGlowTag)); });
        Room->Destroy();
    }

    {
        constexpr uint32 CellId = 0x00D70122u;
        auto* Room = LoadRoom(CellId);
        if (!Room) return false;
        const auto* Built = Dat->FindEnvCellMesh(CellId, 100.f);
        const auto Anchors = ACEFacilityLantern::GetLightPositions(*Dat, *Built, 100.f);
        if (!TestFalse(TEXT("Non-Hub lantern has its stock light setup"), Anchors.IsEmpty())) return false;
        const FVector Flame = Room->GetActorTransform().TransformPosition(Anchors[0]);
        const FVector Inward = InwardFrom(Room, Flame);
        Compare(TEXT("LanternLight"), Flame - FVector::UpVector * 25., Flame + Inward * 300. + FVector::UpVector * 92.,
            [](bool) {}, [] {});

        TArray<UProceduralMeshComponent*> Bowls;
        for (TActorIterator<AACERegionSceneryActor> It(World); It; ++It)
        {
            if (It->GetOwner() != Room || !It->Appearance ||
                It->Appearance->GetSetupId() != int32(ACEFacilityLantern::BowlSetup)) continue;
            if (auto* Part = Cast<UProceduralMeshComponent>(It->Appearance->GetPartMesh(0))) Bowls.Add(Part);
        }
        if (!TestEqual(TEXT("The room has both authored lantern bowls"), Bowls.Num(), 2)) return false;
        auto* Bowl = Bowls[0];
        const auto StockMaterials = Bowl->GetMaterials();
        const auto Collision = Bowl->GetCollisionEnabled();
        TArray<int32> StockIndices;
        TArray<bool> StockCollisionSections;
        for (int32 Slot = 0; Slot < Bowl->GetNumSections(); ++Slot)
        {
            const auto* Section = Bowl->GetProcMeshSection(Slot);
            StockIndices.Add(Section->ProcIndexBuffer.Num());
            StockCollisionSections.Add(Section->bEnableCollision);
        }
        const FVector BowlCenter = Bowl->Bounds.Origin;
        const FVector BowlInward = InwardFrom(Room, BowlCenter);
        Compare(TEXT("LanternBowl"), BowlCenter,
            BowlCenter + BowlInward * 121. + FVector::CrossProduct(BowlInward, FVector::UpVector) * 30. + FVector::UpVector * 15.,
            [&](bool bEnhanced)
            {
                int32 RoundedSections = 0;
                const auto Materials = Bowl->GetMaterials();
                TestEqual(TEXT("Lantern bowl switches its finish"), Materials != StockMaterials, bEnhanced);
                TestEqual(TEXT("Lantern keeps the stock collision mode"), Bowl->GetCollisionEnabled(), Collision);
                for (int32 Slot = 0; Slot < StockIndices.Num(); ++Slot)
                {
                    const auto* Section = Bowl->GetProcMeshSection(Slot);
                    const bool bRounded = Section->ProcIndexBuffer.Num() > StockIndices[Slot];
                    RoundedSections += bRounded ? 1 : 0;
                    TestEqual(TEXT("Lantern section collision is preserved"), bool(Section->bEnableCollision), bool(StockCollisionSections[Slot]));
                    if (bRounded) TestFalse(TEXT("Rounded lantern geometry is render-only"), Section->bEnableCollision);
                }
                TestEqual(TEXT("Only the rim and underside receive added geometry"), RoundedSections, bEnhanced ? 2 : 0);
                for (int32 Slot = 0; Slot < StockMaterials.Num(); ++Slot)
                {
                    if (!StockMaterials[Slot]) continue;
                    float Emission = 0.f;
                    if (StockMaterials[Slot]->GetScalarParameterValue(TEXT("AuthoredLuminosity"), Emission) && Emission >= .75f)
                        TestTrue(TEXT("Lantern ember keeps the stock material"), Materials[Slot] == StockMaterials[Slot]);
                    if (Materials[Slot] == StockMaterials[Slot]) continue;
                    UTexture *StockPaint = nullptr, *EnhancedPaint = nullptr;
                    TestTrue(TEXT("Lantern retains its stock DAT paint"),
                        StockMaterials[Slot]->GetTextureParameterValue(TEXT("ACETexture"), StockPaint) && StockPaint &&
                        Materials[Slot]->GetTextureParameterValue(TEXT("ACETexture"), EnhancedPaint) && StockPaint == EnhancedPaint);
                }
            }, [&]
            {
                TestTrue(TEXT("Lantern restores stock finishes"), Bowl->GetMaterials() == StockMaterials);
                for (int32 Slot = 0; Slot < StockIndices.Num(); ++Slot)
                    TestEqual(TEXT("Lantern restores its original topology"), Bowl->GetProcMeshSection(Slot)->ProcIndexBuffer.Num(), StockIndices[Slot]);
            });
        Room->Destroy();
    }

    {
        FACEWorldObject Object;
        Object.Guid = 0x70007002u;
        Object.WeenieClassId = 42831;
        Object.Name = TEXT("Town Network portal");
        Object.SetupId = 0x020005D3u;
        Object.ItemType = ACEItemType::Portal;
        Object.ObjectDescriptionFlags = ACEObjectDescFlag::Portal;
        Object.PhysicsState = ACEPhysicsState::Ethereal;
        Object.bHasPosition = true;
        Object.Position.CellId = 0x0007010Du;
        Object.Position.Location = FVector(9.939, -53.813, -.063);
        Object.Position.RotationW = 1.f;
        auto* Room = LoadRoom(Object.Position.CellId);
        auto* Portal = Room ? SpawnObject(Object) : nullptr;
        if (!Portal || !TestNotNull(TEXT("Portal script"), Portal->ScriptComponent.Get())) return false;
        const FVector Origin = Portal->GetActorLocation();
        const FVector Inward = InwardFrom(Room, Origin);
        FVector Facing = Portal->GetActorRightVector();
        if (FVector::DotProduct(Facing, Inward) < 0.) Facing *= -1.;
        const FVector Approach = (Facing + 1.45 * Inward).GetSafeNormal2D();
        Compare(TEXT("GreenPortal"), Origin + FVector::UpVector * 94., Origin + Approach * 365. + FVector::UpVector * 171.,
            [&](bool bEnhanced)
            {
                TestEqual(TEXT("Stock green portal spill toggles outside the Hub"),
                    UACEEffectLightSubsystem::UsesEnhancedPortalSpill(Object.SetupId, Object.Position.CellId), bEnhanced);
                TestFalse(TEXT("Destroyed portal setup keeps stock spill"),
                    UACEEffectLightSubsystem::UsesEnhancedPortalSpill(0x020019E4u, Object.Position.CellId));
                Portal->ScriptComponent->SetCosmeticParticlesHidden(Room, true);
                Portal->ScriptComponent->SetCosmeticParticlesHidden(Room, false);
            }, [] {});
        Portal->Destroy();
        Room->Destroy();
    }
    return !HasAnyErrors();
}
#endif
