#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Misc/AutomationTest.h"
#include "ACEDatSubsystem.h"
#include "ACEEnvCellActor.h"
#include "ACELandblockActor.h"
#include "ACERuntimeOptions.h"
#include "AssetCompilingManager.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/PointLightComponent.h"
#include "Components/SceneCaptureComponent2D.h"
#include "Dat/ACEEnvCellMeshBuilder.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/StaticMesh.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/World.h"
#include "ImageUtils.h"
#include "Materials/MaterialInterface.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "ProceduralMeshComponent.h"
#include "RenderingThread.h"
#include "RenderUtils.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEMatchingOakTest, "ACE.Rendering.MatchingOak",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FACEMatchingOakTest::RunTest(const FString&)
{
    FString Directory;
    if (!FParse::Value(FCommandLine::Get(), TEXT("ACEFacilityDat="), Directory))
    {
        AddInfo(TEXT("Supply -ACEFacilityDat with the stock DAT directory."));
        return true;
    }
    FString CaptureDirectory;
    const bool bCapture = FParse::Value(FCommandLine::Get(), TEXT("ACEMatchingOakCaptureDir="), CaptureDirectory)
        && FApp::CanEverRender() && !GUsingNullRHI;
    if (bCapture) IFileManager::Get().MakeDirectory(*CaptureDirectory, true);

    const float PreviousMatching = ACERuntimeOptions::Get(TEXT("EnhancedMatchingAssets"));
    const float PreviousHub = ACERuntimeOptions::Get(TEXT("EnhancedFacilityHub"));
    const float PreviousUniform = ACERuntimeOptions::Get(TEXT("UniformDungeonLighting"));
    ON_SCOPE_EXIT
    {
        ACERuntimeOptions::Set(TEXT("EnhancedMatchingAssets"), PreviousMatching);
        ACERuntimeOptions::Set(TEXT("EnhancedFacilityHub"), PreviousHub);
        ACERuntimeOptions::Set(TEXT("UniformDungeonLighting"), PreviousUniform);
        ACERuntimeOptions::Apply();
    };
    auto SetEnhanced = [](bool bEnabled)
    {
        ACERuntimeOptions::Set(TEXT("EnhancedMatchingAssets"), bEnabled ? 1.f : 0.f);
        ACERuntimeOptions::Apply();
    };
    ACERuntimeOptions::Set(TEXT("EnhancedFacilityHub"), 0.f);
    ACERuntimeOptions::Set(TEXT("UniformDungeonLighting"), 0.f);
    SetEnhanced(false);
    if (!TestFalse(TEXT("Stock baseline is active"), ACERuntimeOptions::EnhancedMatchingAssets())) return false;

    const auto Init = UWorld::InitializationValues().AllowAudioPlayback(false).CreatePhysicsScene(true)
        .CreateNavigation(false).CreateAISystem(false);
    auto* World = UWorld::CreateWorld(EWorldType::Game, false, NAME_None, nullptr, true, ERHIFeatureLevel::Num, &Init);
    auto& Context = GEngine->CreateNewWorldContext(EWorldType::Game);
    auto* GI = NewObject<UGameInstance>(GEngine);
    World->SetGameInstance(GI);
    Context.OwningGameInstance = GI;
    Context.SetCurrentWorld(World);
    GI->Init();
    ON_SCOPE_EXIT { GI->Shutdown(); GEngine->DestroyWorldContext(World); World->DestroyWorld(false); };

    constexpr uint32 Oak = 0x0200011Fu;
    constexpr uint32 Interior = 0x001A013Au;
    constexpr uint32 Outdoor = 0xC88B0000u;
    constexpr float Scale = 100.f;
    constexpr int32 Resting = UACEDatSubsystem::ACEPlacementResting;
    auto* Dat = GI->GetSubsystem<UACEDatSubsystem>();
    if (!TestTrue(TEXT("Load stock DATs"), Dat && Dat->LoadDatDirectory(Directory))) return false;
    auto* Built = Dat->GetOrBuildEnvCellMesh(Interior, Scale);
    if (!TestNotNull(TEXT("Build non-Hub interior from its DAT"), Built)) return false;
    const auto* RoomStab = Built->StaticObjects.FindByPredicate([](const FACEDatStab& Stab) { return Stab.Id == Oak; });
    if (!TestNotNull(TEXT("Interior DAT contains a placed oak table"), RoomStab)) return false;
    for (const auto& Stab : Built->StaticObjects) Dat->GetOrBuildSetupMesh(Stab.Id, Scale, Resting);
    auto* Room = World->SpawnActor<AACEEnvCellActor>();
    if (!TestTrue(TEXT("Stream non-Hub room"), Room->LoadEnvCell(Interior, FVector::ZeroVector))) return false;
    Room->SetEnvCellHiddenInGame(false);
    Room->EnsureStaticObjectsQueued();
    for (int32 Iteration = 0; Iteration < 100 && Room->HasPendingStaticObjects(); ++Iteration)
    {
        ++GFrameCounter;
        Room->Tick(1.f / 60.f);
    }
    auto* IndoorStock = Room->StaticObjectHisms.FindRef(Oak).Get();
    if (!TestNotNull(TEXT("Indoor scenery path streamed the stock table"), IndoorStock)) return false;

    const auto Info = Dat->GetLandblockInfo(Outdoor);
    if (!TestTrue(TEXT("Load non-Hub landblock stabs"), Info.IsValid())) return false;
    const auto* LandblockStab = Info->Objects.FindByPredicate([](const FACEDatLandblockStab& Stab) { return Stab.Id == Oak; });
    if (!TestNotNull(TEXT("Landblock DAT contains a placed oak table"), LandblockStab)) return false;
    for (const auto& Stab : Info->Objects) Dat->GetOrBuildSetupMesh(Stab.Id, Scale, Resting);
    if (!TestNotNull(TEXT("Bake outdoor DAT terrain"), Dat->GetOrBuildLandblockMesh(Outdoor, Scale))) return false;
    auto* Block = World->SpawnActor<AACELandblockActor>();
    if (!TestTrue(TEXT("Stream outdoor landblock"), Block->LoadLandblock(Outdoor, Scale))) return false;
    const uint64 BatchKey = AACELandblockActor::SceneryMeshKey(Oak, Resting, true);
    for (int32 Iteration = 0; Iteration < 100 && !Block->SceneryHisms.Contains(BatchKey); ++Iteration)
    {
        ++GFrameCounter;
        Block->Tick(1.f / 60.f);
    }
    auto* OutdoorStock = Block->SceneryHisms.FindRef(BatchKey).Get();
    if (!TestNotNull(TEXT("Outdoor scenery path streamed the stock table"), OutdoorStock)) return false;

    auto Compare = [&](AActor* Owner, UInstancedStaticMeshComponent* Stock, auto GetVisual,
        const FVector& AuthoredOrigin, FVector Inward, const TCHAR* Name, bool bIndoor)
    {
        SetEnhanced(false);
        const auto Collision = Stock->GetCollisionEnabled();
        const UStaticMesh* AuthoredMesh = Stock->GetStaticMesh();
        FTransform Placement;
        if (!TestTrue(TEXT("Read stock instance transform"), Stock->GetInstanceTransform(0, Placement))) return;
        TestTrue(TEXT("Keep the authored stock origin"),
            Placement.GetLocation().Equals(FACEPosition::AceVectorToUnreal(AuthoredOrigin, Scale), .02));
        TestTrue(TEXT("Stock draw is active"), Stock->bRenderInMainPass && Stock->bRenderInDepthPass);

        USceneCaptureComponent2D* Capture = nullptr;
        UTextureRenderTarget2D* Target = nullptr;
        ULightComponent* Light = nullptr;
        constexpr int32 Width = 1000, Height = 700;
        if (bCapture)
        {
            FTransform WorldPlacement;
            Stock->GetInstanceTransform(0, WorldPlacement, true);
            const FBox Box = AuthoredMesh->GetBoundingBox().TransformBy(WorldPlacement);
            const FVector Center = Box.GetCenter();
            Inward = Inward.GetSafeNormal2D();
            const FVector Across = FVector::CrossProduct(Inward, FVector::UpVector);
            const FVector Eye = Center + Inward * 205. + Across * 45. + FVector::UpVector * 91.;
            if (bIndoor)
            {
                auto* Point = NewObject<UPointLightComponent>(Owner);
                Point->SetUseInverseSquaredFalloff(false);
                Point->SetLightingChannels(false, true, false);
                Point->SetAttenuationRadius(650.f);
                Point->SetIntensity(5.7f);
                Point->SetWorldLocation(Center + Inward * 152. - Across * 72. + FVector::UpVector * 134.);
                Light = Point;
            }
            else
            {
                auto* Sun = NewObject<UDirectionalLightComponent>(Owner);
                Sun->SetIntensity(3.4f);
                Sun->SetWorldRotation(FRotator(-37., -46., 0.));
                Light = Sun;
            }
            Light->SetMobility(EComponentMobility::Movable);
            Light->SetCastShadows(false);
            Light->RegisterComponentWithWorld(World);

            Capture = NewObject<USceneCaptureComponent2D>(Owner);
            Target = NewObject<UTextureRenderTarget2D>(Capture);
            Target->InitAutoFormat(Width, Height);
            Capture->TextureTarget = Target;
            Capture->CaptureSource = SCS_FinalColorLDR;
            Capture->bCaptureEveryFrame = false;
            Capture->bCaptureOnMovement = false;
            Capture->ShowFlags.SetEyeAdaptation(false);
            Capture->ShowFlags.SetFog(false);
            Capture->FOVAngle = 64.f;
            Capture->SetWorldLocationAndRotation(Eye, (Center - Eye).Rotation());
            Capture->RegisterComponentWithWorld(World);
        }
        ON_SCOPE_EXIT
        {
            if (Capture) Capture->DestroyComponent();
            if (Light) Light->DestroyComponent();
        };
        auto Save = [&](const TCHAR* State)
        {
            TArray<FColor> Pixels;
            if (!Capture) return Pixels;
            FAssetCompilingManager::Get().FinishAllCompilation();
            World->SendAllEndOfFrameUpdates();
            Capture->CaptureScene();
            FlushRenderingCommands();
            if (!TestTrue(TEXT("Read oak capture pixels"), Target->GameThread_GetRenderTargetResource()->ReadPixels(Pixels)))
                return Pixels;
            for (auto& Pixel : Pixels) Pixel.A = 255;
            TArray64<uint8> PNG;
            FImageUtils::PNGCompressImageArray(Width, Height, Pixels, PNG);
            const FString File = CaptureDirectory / FString::Printf(TEXT("%s-%s.png"), Name, State);
            TestTrue(TEXT("Save oak capture"), FFileHelper::SaveArrayToFile(PNG, *File));
            return Pixels;
        };
        const auto Before = Save(TEXT("Before"));
        SetEnhanced(true);
        auto* Visual = GetVisual();
        if (!TestNotNull(TEXT("Matching setting created an enhanced oak draw"), Visual)) return;
        TestTrue(TEXT("Enhanced draw replaces the stock render passes"),
            Visual->bRenderInMainPass && Visual->bRenderInDepthPass && !Stock->bRenderInMainPass && !Stock->bRenderInDepthPass);
        TestEqual(TEXT("Matching setting keeps the stock collision mode"), Stock->GetCollisionEnabled(), Collision);
        const UStaticMesh* ActiveStockMesh = Stock->GetStaticMesh();
        TestTrue(TEXT("Matching setting keeps the stock physics mesh"), ActiveStockMesh == AuthoredMesh);
        TestEqual(TEXT("Enhanced draw has no collision"), Visual->GetCollisionEnabled(), ECollisionEnabled::NoCollision);
        TestEqual(TEXT("Enhanced draw has the same placements"), Visual->GetInstanceCount(), Stock->GetInstanceCount());
        FTransform EnhancedPlacement;
        TestTrue(TEXT("Enhanced draw keeps the authored transform"),
            Visual->GetInstanceTransform(0, EnhancedPlacement) && EnhancedPlacement.Equals(Placement));
        bool bHasFinish = false;
        for (int32 Slot = 0; Slot < Stock->GetNumMaterials(); ++Slot)
        {
            UTexture* OriginalPaint = nullptr;
            UTexture* EnhancedPaint = nullptr;
            auto* Source = Stock->GetMaterial(Slot);
            auto* Material = Visual->GetMaterial(Slot);
            if (Source && Material && Source->GetTextureParameterValue(TEXT("ACETexture"), OriginalPaint) && OriginalPaint)
            {
                TestTrue(TEXT("Enhanced oak retains stock DAT paint"),
                    Material->GetTextureParameterValue(TEXT("ACETexture"), EnhancedPaint) && EnhancedPaint == OriginalPaint);
                bHasFinish |= Material != Source;
            }
        }
        TestTrue(TEXT("Enhanced oak binds a wood finish"), bHasFinish);
        const auto After = Save(TEXT("After"));
        if (bCapture)
            TestTrue(TEXT("The matched frames show a visible difference"), !Before.IsEmpty() && Before.Num() == After.Num() && Before != After);
        SetEnhanced(false);
        TestTrue(TEXT("Disabling enhancement restores stock draw and collision"),
            Stock->bRenderInMainPass && Stock->bRenderInDepthPass && !Visual->bRenderInMainPass &&
            !Visual->bRenderInDepthPass && Stock->GetCollisionEnabled() == Collision);
    };
    const FVector IndoorOrigin(RoomStab->Origin);
    const FVector IndoorTarget = FACEPosition::AceVectorToUnreal(IndoorOrigin, Scale) + Room->GetActorLocation();
    Compare(Room, IndoorStock, [&] { return Room->FacilityFurnitureVisuals.FindRef(Oak).Get(); },
        IndoorOrigin, Room->CellMesh->Bounds.Origin - IndoorTarget, TEXT("Oak-001A013A"), true);
    Compare(Block, OutdoorStock, [&] { return Block->MatchingSceneryVisuals.FindRef(BatchKey).Get(); },
        FVector(LandblockStab->Origin), FVector(.8, .6, 0.), TEXT("Oak-C88B"), false);
    return !HasAnyErrors();
}
#endif
