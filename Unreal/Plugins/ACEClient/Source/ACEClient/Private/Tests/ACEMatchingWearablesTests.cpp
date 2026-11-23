#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Misc/AutomationTest.h"
#include "ACECharacterAppearanceComponent.h"
#include "ACEDatSubsystem.h"
#include "ACEFacilityShoulder.h"
#include "ACERuntimeOptions.h"
#include "ACETenassaArmor.h"
#include "AssetCompilingManager.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/SceneCaptureComponent2D.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/World.h"
#include "ImageUtils.h"
#include "Materials/MaterialInterface.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "RenderingThread.h"
#include "RenderUtils.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEMatchingWearablesTest, "ACE.Rendering.MatchingWearables",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FACEMatchingWearablesTest::RunTest(const FString&)
{
    FString Directory;
    if (!FParse::Value(FCommandLine::Get(), TEXT("ACEFacilityDat="), Directory))
    {
        AddInfo(TEXT("Supply -ACEFacilityDat with the stock DAT directory."));
        return true;
    }
    const float Previous = ACERuntimeOptions::Get(TEXT("EnhancedMatchingAssets"));
    auto SetEnhanced = [](bool bEnabled)
    {
        ACERuntimeOptions::Set(TEXT("EnhancedMatchingAssets"), bEnabled ? 1.f : 0.f);
        ACERuntimeOptions::Apply();
    };
    ON_SCOPE_EXIT
    {
        ACERuntimeOptions::Set(TEXT("EnhancedMatchingAssets"), Previous);
        ACERuntimeOptions::Apply();
    };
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

    auto* Body = World->SpawnActor<AActor>();
    auto* Root = NewObject<USceneComponent>(Body);
    Body->SetRootComponent(Root);
    Root->RegisterComponent();
    auto* Appearance = NewObject<UACECharacterAppearanceComponent>(Body);
    Appearance->bUseWorldLighting = true;
    Appearance->RegisterComponent();
    FACEWorldObject Object;
    Object.SetupId = 0x0200196E;
    Object.bIsPlayer = true;
    Object.Position.CellId = 0xC88B0027u;
    auto Equip = [&](int32 Index, uint32 Id)
    {
        auto& Part = Object.Appearance.AnimPartChanges.AddDefaulted_GetRef();
        Part.PartIndex = Index;
        Part.PartId = Id;
    };
    Equip(ACETenassaArmor::TorsoPart, ACETenassaArmor::Breastplate);
    for (int32 Index : UACEFacilityMaskPreview::PartIndices) Equip(Index, FFacilityShoulderPreview::MosswartHead);
    if (!TestTrue(TEXT("Build remote avatar outside the Hub"), Appearance->ApplyWorldObject(Object, 100.f))) return false;
    const uint64 OriginalRevision = Appearance->GetAppearanceRevision();

    struct FStock
    {
        UProceduralMeshComponent* Mesh = nullptr;
        int32 Slot = INDEX_NONE;
        int32 Indices = 0;
        UTexture* Paint = nullptr;
        UMaterialInterface* Material = nullptr;
        bool bMayRefine = false;
    };
    TArray<FStock> Stock;
    for (int32 Index = 0; Index < Appearance->GetPartCount(); ++Index)
    {
        auto* Mesh = Cast<UProceduralMeshComponent>(Appearance->GetPartMesh(Index));
        if (!Mesh) continue;
        for (int32 Slot = 0; Slot < Mesh->GetNumSections(); ++Slot)
        {
            const auto* Section = Mesh->GetProcMeshSection(Slot);
            if (!Section) continue;
            const bool bMayRefine = Mesh->IsHighestDetailSection(Slot) && !Section->bEnableCollision &&
                (Index == ACETenassaArmor::TorsoPart || (Section->ProcIndexBuffer.Num() == 75 &&
                    (Index == 16 || Index == 23 || Index == 24)));
            auto* Material = Mesh->GetMaterial(Slot);
            UTexture* Paint = nullptr;
            if (Material) Material->GetTextureParameterValue(TEXT("ACETexture"), Paint);
            Stock.Add({Mesh, Slot, Section->ProcIndexBuffer.Num(), Paint, Material, bMayRefine});
        }
    }
    auto* Torso = Cast<UProceduralMeshComponent>(Appearance->GetPartMesh(ACETenassaArmor::TorsoPart));
    auto* Mask = Cast<UProceduralMeshComponent>(Appearance->GetPartMesh(16));
    FString CaptureDirectory;
    const bool bCapture = FParse::Value(FCommandLine::Get(), TEXT("ACEMatchingWearablesCaptureDir="), CaptureDirectory)
        && FApp::CanEverRender() && !GUsingNullRHI;
    constexpr int32 Width = 1000, Height = 750;
    USceneCaptureComponent2D* Capture = nullptr;
    UTextureRenderTarget2D* Target = nullptr;
    UDirectionalLightComponent* Key = nullptr;
    if (bCapture)
    {
        IFileManager::Get().MakeDirectory(*CaptureDirectory, true);
        Key = NewObject<UDirectionalLightComponent>(Body);
        Key->SetMobility(EComponentMobility::Movable);
        Key->SetIntensity(3.7f);
        Key->SetCastShadows(false);
        Key->RegisterComponentWithWorld(World);
        Capture = NewObject<USceneCaptureComponent2D>(Body);
        Target = NewObject<UTextureRenderTarget2D>(Capture);
        Target->InitAutoFormat(Width, Height);
        Capture->TextureTarget = Target;
        Capture->CaptureSource = SCS_FinalColorLDR;
        Capture->bCaptureEveryFrame = false;
        Capture->bCaptureOnMovement = false;
        Capture->ShowFlags.SetEyeAdaptation(false);
        Capture->ShowFlags.SetFog(false);
        Capture->PrimitiveRenderMode = ESceneCapturePrimitiveRenderMode::PRM_UseShowOnlyList;
        Capture->ShowOnlyActorComponents(Body);
        Capture->RegisterComponentWithWorld(World);
    }
    const FVector Chest = Torso ? Torso->GetHighestDetailBounds().Origin : FVector::ZeroVector;
    const FVector Face = Mask ? Mask->GetHighestDetailBounds().Origin : FVector::ZeroVector;
    const FVector ArmorView = Torso ?
        Torso->GetComponentTransform().TransformVectorNoScale(FVector(-.68, -1., 0.)).GetSafeNormal2D() : FVector::ForwardVector;
    const FVector MaskView = Mask ?
        Mask->GetComponentTransform().TransformVectorNoScale(FVector(-.38, -1., .10)).GetSafeNormal2D() : FVector::ForwardVector;
    auto Save = [&](const TCHAR* Item, const TCHAR* State, const FVector& Center, const FVector& View, double Distance)
    {
        TArray<FColor> Pixels;
        if (!Capture) return Pixels;
        const FVector Eye = Center + View * Distance + FVector::UpVector * 15.;
        const FVector Side = FVector::CrossProduct(View, FVector::UpVector);
        Key->SetWorldRotation((-View + Side * .45 - FVector::UpVector * .6).Rotation());
        Capture->SetWorldLocationAndRotation(Eye, (Center - Eye).Rotation());
        Capture->FOVAngle = 56.f;
        FAssetCompilingManager::Get().FinishAllCompilation();
        World->SendAllEndOfFrameUpdates();
        Capture->CaptureScene();
        FlushRenderingCommands();
        if (!TestTrue(TEXT("Read wearable capture"), Target->GameThread_GetRenderTargetResource()->ReadPixels(Pixels))) return Pixels;
        for (auto& Pixel : Pixels) Pixel.A = 255;
        TArray64<uint8> PNG;
        FImageUtils::PNGCompressImageArray(Width, Height, Pixels, PNG);
        const FString File = CaptureDirectory / FString::Printf(TEXT("%s-%s.png"), Item, State);
        TestTrue(TEXT("Save wearable capture"), FFileHelper::SaveArrayToFile(PNG, *File));
        return Pixels;
    };
    const auto ArmorBefore = Save(TEXT("Breastplate"), TEXT("Before"), Chest, ArmorView, 118.);
    const auto MasksBefore = Save(TEXT("Mosswart"), TEXT("Before"), Face, MaskView, 95.);

    SetEnhanced(true);
    int32 ChangedMasks = 0;
    int32 ChangedArmor = 0;
    for (const auto& Section : Stock)
    {
        const auto* Current = Section.Mesh->GetProcMeshSection(Section.Slot);
        if (!TestNotNull(TEXT("Original render slot still exists"), Current)) return false;
        const bool bChanged = Current->ProcIndexBuffer.Num() != Section.Indices;
        if (bChanged)
        {
            TestTrue(TEXT("Only matched close render sections gain geometry"), Section.bMayRefine && !Current->bEnableCollision);
            auto* Material = Section.Mesh->GetMaterial(Section.Slot);
            UTexture* Paint = nullptr;
            if (Material) Material->GetTextureParameterValue(TEXT("ACETexture"), Paint);
            TestTrue(TEXT("Detail preserves stock DAT paint"), Paint == Section.Paint && Paint);
            if (Section.Mesh == Torso) ++ChangedArmor;
            else
            {
                ++ChangedMasks;
                TestTrue(TEXT("Mosswart sculpt keeps the stock material"), Material == Section.Material);
            }
        }
        else if (!Section.bMayRefine)
        {
            TestTrue(TEXT("Other asset and distance-level materials remain stock"), Section.Mesh->GetMaterial(Section.Slot) == Section.Material);
        }
    }
    TestEqual(TEXT("One exact breastplate face is enhanced"), ChangedArmor, 1);
    TestEqual(TEXT("All three exact Mosswart shells are enhanced"), ChangedMasks, 3);
    const auto ArmorAfter = Save(TEXT("Breastplate"), TEXT("After"), Chest, ArmorView, 118.);
    const auto MasksAfter = Save(TEXT("Mosswart"), TEXT("After"), Face, MaskView, 95.);
    if (bCapture)
    {
        TestTrue(TEXT("Stock and enhanced armor produce different frames"), ArmorBefore.Num() == Width * Height && ArmorBefore != ArmorAfter);
        TestTrue(TEXT("Stock and enhanced masks produce different frames"), MasksBefore.Num() == Width * Height && MasksBefore != MasksAfter);
    }
    SetEnhanced(false);
    for (const auto& Section : Stock)
    {
        TestEqual(TEXT("Disabling restores stock topology"), Section.Mesh->GetProcMeshSection(Section.Slot)->ProcIndexBuffer.Num(), Section.Indices);
        TestTrue(TEXT("Disabling restores stock material"), Section.Mesh->GetMaterial(Section.Slot) == Section.Material);
    }
    TestEqual(TEXT("Changing graphics settings never rebuilds the avatar"), Appearance->GetAppearanceRevision(), OriginalRevision);
    return !HasAnyErrors();
}
#endif
