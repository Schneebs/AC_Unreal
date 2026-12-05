#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Misc/AutomationTest.h"
#include "ACEDatSubsystem.h"
#include "ACEEnvCellActor.h"
#include "ACERuntimeOptions.h"
#include "AssetCompilingManager.h"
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
#include "StaticMeshResources.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEMatchingFurnitureTest, "ACE.Rendering.MatchingFurniture",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FACEMatchingFurnitureTest::RunTest(const FString&)
{
    FString Directory;
    if (!FParse::Value(FCommandLine::Get(), TEXT("ACEFacilityDat="), Directory))
    {
        AddInfo(TEXT("Supply -ACEFacilityDat with the stock DAT directory."));
        return true;
    }
    FString CaptureDirectory;
    const bool bCapture = FParse::Value(FCommandLine::Get(), TEXT("ACEMatchingFurnitureCaptureDir="), CaptureDirectory)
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
    const auto SetEnhanced = [](bool bEnabled)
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
    auto* Dat = GI->GetSubsystem<UACEDatSubsystem>();
    if (!TestTrue(TEXT("Load stock DATs"), Dat && Dat->LoadDatDirectory(Directory))) return false;

    struct FSample
    {
        const TCHAR* Name;
        uint32 Cell;
        uint32 Setup;
        bool bTabletop = false;
    };
    const FSample Samples[] = {
        {TEXT("Long-Oak-Table"), 0x00070104u, 0x020002FBu},
        {TEXT("Trestle-Oak-Table"), 0x0019019Du, 0x02000272u},
        {TEXT("Round-Oak-Table"), 0x00070255u, 0x020002FCu},
        {TEXT("Small-Oak-Table"), 0x01E1024Du, 0x010007B3u},
        {TEXT("Bookcase"), 0x00070119u, 0x02000183u},
        {TEXT("Bench"), 0x000701CDu, 0x02000120u},
        {TEXT("Chair"), 0x00020155u, 0x02000121u},
        {TEXT("Barrel"), 0x00020152u, 0x020000A5u},
        {TEXT("Sideways-Barrel"), 0x002E018Du, 0x02000ED6u},
        {TEXT("Rotated-Barrel"), 0x585E010Eu, 0x02001888u},
        {TEXT("Supply-Crate"), 0x27EC0113u, 0x02000FA1u},
        {TEXT("Olthoi-Chest"), 0x0044014Bu, 0x02000F45u},
        {TEXT("Olthoi-Chest-Variant-02000A4D"), 0x6048020Du, 0x02000A4Du},
        {TEXT("Olthoi-Chest-Variant-02000AAA"), 0x01F50158u, 0x02000AAAu},
        {TEXT("Olthoi-Chest-Variant-02000F37"), 0x00440202u, 0x02000F37u},
        {TEXT("Gilded-Chest"), 0x00110156u, 0x02001149u},
        {TEXT("Platter"), 0x002A02DBu, 0x020001F2u, true},
        {TEXT("Cup"), 0x005F0164u, 0x020000E6u, true},
        {TEXT("Small-Cup"), 0x005F0164u, 0x02000EE3u, true},
        {TEXT("Tankard"), 0x00070114u, 0x020000E8u, true},
        {TEXT("Marketplace-Counter"), 0x016C01BCu, 0x02000122u},
        {TEXT("Marketplace-Divider"), 0x016C0169u, 0x020001C0u},
        {TEXT("Marketplace-Forge-Sign"), 0x016C01BCu, 0x01002D28u},
        {TEXT("Marketplace-Gear-Sign"), 0x016C01BDu, 0x01002D27u},
        {TEXT("Marketplace-Spiral-Sign"), 0x016C01C2u, 0x01002D29u},
    };
    for (const auto& Sample : Samples)
    {
        const FString Label = FString::Printf(TEXT("%s-%08X"), Sample.Name, Sample.Cell);
        AddInfo(Label);
        SetEnhanced(false);
        const auto* Built = Dat->GetOrBuildEnvCellMesh(Sample.Cell, 100.f);
        if (!TestNotNull(Label + TEXT(" builds from stock DAT"), Built)) continue;
        const auto Placements = Built->StaticObjects;
        const auto* Stab = Placements.FindByPredicate([&](const FACEDatStab& Prop) { return Prop.Id == Sample.Setup; });
        if (!TestNotNull(Label + TEXT(" exists at an authored placement"), Stab)) continue;
        for (const auto& Placement : Placements)
            Dat->GetOrBuildSetupMesh(Placement.Id, 100.f, UACEDatSubsystem::ACEPlacementResting);

        auto* Room = World->SpawnActor<AACEEnvCellActor>();
        ON_SCOPE_EXIT { Room->SetEnvCellHiddenInGame(true); Room->Destroy(); };
        if (!TestTrue(Label + TEXT(" room streams"), Room->LoadEnvCell(Sample.Cell, FVector::ZeroVector))) continue;
        Room->SetEnvCellHiddenInGame(false);
        Room->StaticObjectsPerTick = 16;
        Room->StaticObjectTimeBudgetMs = 32.f;
        Room->EnsureStaticObjectsQueued();
        for (int32 Iteration = 0; Iteration < 200 && Room->HasPendingStaticObjects(); ++Iteration)
        {
            ++GFrameCounter;
            Room->Tick(1.f / 60.f);
        }
        auto* Stock = Room->StaticObjectHisms.FindRef(Sample.Setup).Get();
        if (!TestNotNull(Label + TEXT(" streams its stock instance"), Stock)) continue;
        UStaticMesh* StockMesh = Stock->GetStaticMesh();
        if (!TestNotNull(Label + TEXT(" streams its stock mesh"), StockMesh)) continue;
        const bool bMarketplaceCounter = Sample.Setup == 0x02000122u;
        const bool bMarketplaceDivider = Sample.Setup == 0x020001C0u;
        const bool bMarketplaceSign = Sample.Setup >= 0x01002D27u && Sample.Setup <= 0x01002D29u;
        FTransform Placement;
        if (!TestTrue(Label + TEXT(" has a world instance transform"), Stock->GetInstanceTransform(0, Placement, true))) continue;
        FTransform LocalPlacement;
        Stock->GetInstanceTransform(0, LocalPlacement);
        TestTrue(Label + TEXT(" keeps the DAT origin"), LocalPlacement.GetLocation().Equals(
            FACEPosition::AceVectorToUnreal(FVector(Stab->Origin), 100.f), .02));
        const auto StockCollision = Stock->GetCollisionEnabled();
        const auto StockMaterials = Stock->GetMaterials();
        TestTrue(Label + TEXT(" shows the stock draw when disabled"), Stock->bRenderInMainPass && Stock->bRenderInDepthPass);

        USceneCaptureComponent2D* Capture = nullptr;
        UTextureRenderTarget2D* Target = nullptr;
        constexpr int32 Width = 1000, Height = 730;
        if (bCapture)
        {
            const auto& Render = *StockMesh->GetRenderData();
            const FBox LocalBox = Render.Bounds.GetBox();
            FVector ShelfFace = FVector::ZeroVector;
            if (Sample.Setup == 0x02000183u)
            {
                TArray<UTexture*, TInlineAllocator<2>> ShelfPaints;
                for (const bool bWrap : {false, true})
                {
                    UTexture* Texture = nullptr;
                    const auto* Paint = Dat->GetOrCreateStaticMeshMaterial(0x080001F1u, bWrap);
                    if (Paint && Paint->GetTextureParameterValue(TEXT("ACETexture"), Texture) && Texture)
                        ShelfPaints.AddUnique(Texture);
                }
                if (!ShelfPaints.IsEmpty())
                {
                    const auto& Lod = Render.LODResources[0];
                    const auto Indices = Lod.IndexBuffer.GetArrayView();
                    for (const auto& Section : Lod.Sections)
                    {
                        UTexture* SectionPaint = nullptr;
                        const auto* Material = Stock->GetMaterial(Section.MaterialIndex);
                        if (!Material || !Material->GetTextureParameterValue(TEXT("ACETexture"), SectionPaint) ||
                            !ShelfPaints.Contains(SectionPaint)) continue;
                        for (uint32 Corner = 0; Corner < 3 * Section.NumTriangles; ++Corner)
                        {
                            const uint32 Vertex = Indices[Section.FirstIndex + Corner];
                            ShelfFace += FVector(Lod.VertexBuffers.PositionVertexBuffer.VertexPosition(Vertex)) - LocalBox.GetCenter();
                        }
                    }
                    ShelfFace = ShelfFace.GetSafeNormal2D();
                }
                // Choose the authored shelf face with the best approach from inside this room.
                double BestApproach = -2.;
                for (int32 Index = 0; !ShelfFace.IsNearlyZero() && Index < Stock->GetInstanceCount(); ++Index)
                {
                    FTransform Candidate;
                    if (!Stock->GetInstanceTransform(Index, Candidate, true)) continue;
                    const FVector Direction = (Room->CellMesh->Bounds.Origin -
                        Candidate.TransformPosition(LocalBox.GetCenter())).GetSafeNormal2D();
                    const double Approach = FVector::DotProduct(Direction, Candidate.TransformVectorNoScale(ShelfFace));
                    if (Approach <= BestApproach) continue;
                    Placement = Candidate;
                    BestApproach = Approach;
                }
            }
            const FBox Box = LocalBox.TransformBy(Placement);
            const FVector Center = Box.GetCenter();
            const FVector Inward = (Room->CellMesh->Bounds.Origin - Center).GetSafeNormal2D();
            FVector View = Inward;
            double Distance = 1.06;
            double SideOffset = .32;
            double HeightOffset = Sample.bTabletop ? .86 : .37;
            double LiftAim = 0.;
            float Intensity = 5.7f;
            const bool bShellChest = Sample.Setup == 0x02000F45u || Sample.Setup == 0x02000A4Du ||
                Sample.Setup == 0x02000AAAu || Sample.Setup == 0x02000F37u;
            if (!ShelfFace.IsNearlyZero())
            {
                View = Placement.TransformVectorNoScale(ShelfFace).GetSafeNormal2D();
                Distance = 1.32;
                SideOffset = .24;
                HeightOffset = .13;
                Intensity = 7.4f;
            }
            else if (Sample.Setup == 0x020000E8u)
            {
                FVector BodySide = Placement.TransformVectorNoScale(FVector::ForwardVector).GetSafeNormal2D();
                if (FVector::DotProduct(Inward, BodySide) < 0.) BodySide = -BodySide;
                const FVector HandleSide = Placement.TransformVectorNoScale(FVector::RightVector).GetSafeNormal2D();
                View = (.82 * BodySide + .58 * HandleSide).GetSafeNormal();
                Distance = 1.40;
                SideOffset = 0.;
                HeightOffset = .62;
                Intensity = 7.0f;
            }
            else if (bShellChest)
            {
                Distance = .90;
                SideOffset = .30;
                HeightOffset = .28;
                Intensity = 14.f;
            }
            else if (bMarketplaceCounter || bMarketplaceDivider)
            {
                View = Placement.TransformVectorNoScale(-FVector::RightVector).GetSafeNormal2D();
                if (bMarketplaceDivider && FVector::DotProduct(View, Inward) < 0.) View = -View;
                Distance = 1.12;
                SideOffset = .27;
                HeightOffset = bMarketplaceCounter ? .29 : .14;
                Intensity = 8.2f;
            }
            else if (Sample.Setup == 0x02000120u || Sample.Setup == 0x020002FBu || Sample.Setup == 0x010007B3u)
            {
                const bool bSmall = Sample.Setup == 0x010007B3u;
                Distance = bSmall ? 1.52 : 1.09;
                SideOffset = bSmall ? .22 : .36;
                HeightOffset = bSmall ? .83 : .60;
                LiftAim = bSmall ? .21 : .19;
                Intensity = 8.5f;
            }
            const FVector Side = FVector::CrossProduct(View, FVector::UpVector);
            const double Span = FMath::Max(10., Box.GetSize().GetMax());
            const FVector Aim = Center + LiftAim * Box.GetSize().Z * FVector::UpVector;
            const FVector Eye = Aim + Span * (Distance * View + SideOffset * Side + HeightOffset * FVector::UpVector);
            const auto PlaceLight = [&](const FVector& Location, float Strength)
            {
                auto* Light = NewObject<UPointLightComponent>(Room);
                Light->SetMobility(EComponentMobility::Movable);
                Light->SetUseInverseSquaredFalloff(false);
                Light->SetLightingChannels(Room->bSeenOutside, !Room->bSeenOutside, false);
                Light->SetAttenuationRadius(630.f);
                Light->SetIntensity(Strength);
                Light->SetCastShadows(false);
                Light->SetWorldLocation(Location);
                Light->RegisterComponentWithWorld(World);
            };
            PlaceLight(Center + 148. * View - 53. * Side + 125. * FVector::UpVector, Intensity);
            if (bShellChest)
                PlaceLight(Center + 95. * View + 115. * Side + 32. * FVector::UpVector, 9.f);

            Capture = NewObject<USceneCaptureComponent2D>(Room);
            Target = NewObject<UTextureRenderTarget2D>(Capture);
            Target->InitAutoFormat(Width, Height);
            Capture->TextureTarget = Target;
            Capture->CaptureSource = SCS_FinalColorLDR;
            Capture->bCaptureEveryFrame = false;
            Capture->bCaptureOnMovement = false;
            Capture->ShowFlags.SetEyeAdaptation(false);
            Capture->ShowFlags.SetFog(false);
            Capture->FOVAngle = 57.f;
            Capture->SetWorldLocationAndRotation(Eye, (Aim - Eye).Rotation());
            Capture->RegisterComponentWithWorld(World);
        }
        const auto Save = [&](const TCHAR* State, bool bArrivalView = false)
        {
            TArray<FColor> Pixels;
            if (!Capture) return Pixels;
            const FVector PreviousEye = Capture->GetComponentLocation();
            const FRotator PreviousRotation = Capture->GetComponentRotation();
            const float PreviousFov = Capture->FOVAngle;
            if (bArrivalView)
            {
                const FVector Eye = FACEPosition::AceVectorToUnreal(FVector(49.206, -31.935, 1.62), 100.f);
                const FVector Aim = FACEPosition::AceVectorToUnreal(FVector(46.2, -28.35, 1.15), 100.f);
                Capture->FOVAngle = 67.f;
                Capture->SetWorldLocationAndRotation(Eye, (Aim - Eye).Rotation());
            }
            ON_SCOPE_EXIT
            {
                if (bArrivalView)
                {
                    Capture->FOVAngle = PreviousFov;
                    Capture->SetWorldLocationAndRotation(PreviousEye, PreviousRotation);
                }
            };
            FAssetCompilingManager::Get().FinishAllCompilation();
            World->SendAllEndOfFrameUpdates();
            Capture->CaptureScene();
            FlushRenderingCommands();
            if (!TestTrue(Label + TEXT(" reads capture pixels"), Target->GameThread_GetRenderTargetResource()->ReadPixels(Pixels)))
                return Pixels;
            for (auto& Pixel : Pixels) Pixel.A = 255;
            TArray64<uint8> PNG;
            FImageUtils::PNGCompressImageArray(Width, Height, Pixels, PNG);
            const FString File = CaptureDirectory / FString::Printf(TEXT("%s-%s.png"),
                bArrivalView ? TEXT("Marketplace-Arrival-016C01BC") : *Label, State);
            TestTrue(Label + TEXT(" saves capture"), FFileHelper::SaveArrayToFile(PNG, *File));
            return Pixels;
        };
        const auto Before = Save(TEXT("Before"));
        const auto ArrivalBefore = bMarketplaceCounter ? Save(TEXT("Before"), true) : TArray<FColor>();

        SetEnhanced(true);
        auto* Visual = Room->FacilityFurnitureVisuals.FindRef(Sample.Setup).Get();
        if (!TestNotNull(Label + TEXT(" has an enhanced draw"), Visual)) continue;
        TestTrue(Label + TEXT(" replaces both stock render passes"),
            Visual->bRenderInMainPass && Visual->bRenderInDepthPass && !Stock->bRenderInMainPass && !Stock->bRenderInDepthPass);
        TestTrue(Label + TEXT(" retains the original collision mesh and mode"),
            Stock->GetStaticMesh() == StockMesh && Stock->GetCollisionEnabled() == StockCollision);
        TestTrue(Label + TEXT(" retains stock material bindings"), Stock->GetMaterials() == StockMaterials);
        TestEqual(Label + TEXT(" enhanced draw is collision free"), Visual->GetCollisionEnabled(), ECollisionEnabled::NoCollision);
        TestEqual(Label + TEXT(" copies every placement"), Visual->GetInstanceCount(), Stock->GetInstanceCount());
        for (int32 Index = 0; Index < Stock->GetInstanceCount(); ++Index)
        {
            FTransform Original, Enhanced;
            TestTrue(Label + TEXT(" keeps the authored transform"),
                Stock->GetInstanceTransform(Index, Original) && Visual->GetInstanceTransform(Index, Enhanced) && Original.Equals(Enhanced));
        }
        bool bHasFinish = false;
        for (int32 Slot = 0; Slot < Stock->GetNumMaterials(); ++Slot)
        {
            UTexture* OriginalPaint = nullptr;
            UTexture* EnhancedPaint = nullptr;
            auto* Original = Stock->GetMaterial(Slot);
            auto* Enhanced = Visual->GetMaterial(Slot);
            if (Original && Enhanced && Original->GetTextureParameterValue(TEXT("ACETexture"), OriginalPaint) && OriginalPaint)
            {
                TestTrue(Label + TEXT(" retains stock DAT paint"),
                    Enhanced->GetTextureParameterValue(TEXT("ACETexture"), EnhancedPaint) && EnhancedPaint == OriginalPaint);
                bHasFinish |= Original != Enhanced;
            }
        }
        TestTrue(Label + TEXT(" binds an enhanced finish to DAT paint"), bHasFinish);
        const int32 StockFaces = StockMesh->GetNumTriangles(0);
        const UStaticMesh* VisualMesh = Visual->GetStaticMesh();
        const int32 VisualFaces = VisualMesh->GetNumTriangles(0);
        AddInfo(FString::Printf(TEXT("%s geometry %d -> %d triangles"), *Label, StockFaces, VisualFaces));
        if (bMarketplaceCounter || bMarketplaceDivider)
        {
            TestTrue(Label + TEXT(" keeps the detail mesh within the instance triangle budget"), VisualFaces <= 5 * StockFaces);
            TestEqual(Label + TEXT(" preserves all DAT material slots"),
                VisualMesh->GetStaticMaterials().Num(), StockMesh->GetStaticMaterials().Num());
        }
        if (bMarketplaceSign)
        {
            TestTrue(Label + TEXT(" bounds the raised sign face geometry"), VisualFaces <= 1100);
            TestEqual(Label + TEXT(" preserves all sign material slots"),
                VisualMesh->GetStaticMaterials().Num(), StockMesh->GetStaticMaterials().Num());
        }
        if (bMarketplaceDivider && VisualMesh == StockMesh)
            TestEqual(Label + TEXT(" keeps the stock topology when the divider cannot be beveled"), VisualFaces, StockFaces);
        else
            TestTrue(Label + TEXT(" gains physical detail triangles"), VisualFaces > StockFaces);
        const auto After = Save(TEXT("After"));
        if (bCapture)
        {
            TestTrue(Label + TEXT(" has a visible difference"), !Before.IsEmpty() && Before.Num() == After.Num() && Before != After);
            if (bMarketplaceCounter)
            {
                const auto ArrivalAfter = Save(TEXT("After"), true);
                TestTrue(TEXT("Marketplace arrival view shows the upgrade"),
                    !ArrivalBefore.IsEmpty() && ArrivalBefore.Num() == ArrivalAfter.Num() && ArrivalBefore != ArrivalAfter);
            }
        }
        SetEnhanced(false);
        TestTrue(Label + TEXT(" restores stock draw and collision"),
            Stock->bRenderInMainPass && Stock->bRenderInDepthPass && !Visual->bRenderInMainPass &&
            !Visual->bRenderInDepthPass && Stock->GetCollisionEnabled() == StockCollision);
    }
    return !HasAnyErrors();
}
#endif
