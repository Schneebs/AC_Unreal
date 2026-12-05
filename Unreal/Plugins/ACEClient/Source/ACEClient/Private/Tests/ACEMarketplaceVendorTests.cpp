#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Misc/AutomationTest.h"
#include "ACECharacterAppearanceComponent.h"
#include "ACEDatSubsystem.h"
#include "ACEEnvCellActor.h"
#include "ACERuntimeOptions.h"
#include "ACETenassaArmor.h"
#include "ACEWorldEntityActor.h"
#include "AssetCompilingManager.h"
#include "Components/PointLightComponent.h"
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

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEMarketplaceVendorTest, "ACE.Rendering.MarketplaceVendors",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FACEMarketplaceVendorTest::RunTest(const FString&)
{
    FString Directory;
    if (!FParse::Value(FCommandLine::Get(), TEXT("ACEFacilityDat="), Directory)) return true;
    FString CaptureDirectory;
    const bool bCapture = FParse::Value(FCommandLine::Get(), TEXT("ACEMarketplaceVendorCaptureDir="), CaptureDirectory)
        && FApp::CanEverRender() && !GUsingNullRHI;
    if (bCapture) IFileManager::Get().MakeDirectory(*CaptureDirectory, true);
    const float Previous = ACERuntimeOptions::Get(TEXT("EnhancedMatchingAssets"));
    const auto SetEnhanced = [](float Enabled)
    {
        ACERuntimeOptions::Set(TEXT("EnhancedMatchingAssets"), Enabled);
        ACERuntimeOptions::Apply();
    };
    ON_SCOPE_EXIT { SetEnhanced(Previous); };
    SetEnhanced(0.f);
    if (!TestFalse(TEXT("The stock view can be selected"), ACERuntimeOptions::EnhancedMatchingAssets())) return false;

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
    if (!TestTrue(TEXT("Load original DATs"), Dat && Dat->LoadDatDirectory(Directory))) return false;

    struct FVendorSample
    {
        struct FPart { uint8 Slot; int32 Model; };
        struct FTexture { uint8 Slot; int32 Original; int32 Replacement; };
        struct FPalette { int32 Palette; int32 Start; int32 Count; };
        const TCHAR* Label;
        int32 ClassId;
        uint32 Cell;
        FVector Location;
        float RotationW;
        float RotationZ;
        TArray<FPart> Parts;
        TArray<FTexture> Textures;
        TArray<FPalette> Palettes;
    };
    // Authored spawns and equipment from the local world snapshot. The part,
    // texture and palette overrides are resolved through the stock clothing tables.
    const FVendorSample Samples[] = {
        {TEXT("Janier-al-Evv"), 35730, 0x016C0228u, {97.7445, -1.40403, .005}, -.012719f, .999919f,
            {{0, 0x01001A16}, {1, 0x01001A28}, {2, 0x01001A2E}, {5, 0x01001A2C}, {6, 0x01001A30},
             {9, 0x0100120D}, {10, 0x010019F7}, {11, 0x010019ED}, {13, 0x010019FF}, {14, 0x010019EF}, {16, 0x01002172}},
            {{0, 0x05001879, 0x05001881}, {0, 0x05001878, 0x05001881}, {9, 0x050003D5, 0x05001885},
             {9, 0x050003D4, 0x05001884}, {10, 0x0500187B, 0x05001883}, {11, 0x0500187A, 0x05001882},
             {13, 0x0500187B, 0x05001883}, {14, 0x0500187A, 0x05001882}},
            {{0x04001FD9, 192, 64}, {0x040002B4, 0, 192}, {0x040004AF, 256, 64}, {0x040005DD, 2000, 48},
             {0x04000EF9, 320, 320}, {0x040005F3, 640, 96}, {0x040005F3, 928, 96}, {0x0400068B, 768, 96}}},
        {TEXT("Ianto"), 42428, 0x016C0254u, {108.624, -22.3573, .005}, -.704797f, -.709409f,
            {{0, 0x0100004E}, {1, 0x01001218}, {2, 0x010011FF}, {3, 0x0100004C}, {4, 0x0100004B},
             {5, 0x01001217}, {6, 0x01001200}, {7, 0x01000050}, {8, 0x01000052}, {9, 0x01000054},
             {10, 0x0100122B}, {11, 0x010011FE}, {13, 0x0100122C}, {14, 0x010011FD}},
            {{0, 0x05000BB0, 0x0500224A}, {0, 0x05000CBE, 0x0500224F}, {2, 0x050003DA, 0x05002249},
             {6, 0x050003DA, 0x05002249}, {3, 0x05000CC0, 0x05002249}, {7, 0x05000CC0, 0x05002249},
             {4, 0x050003DC, 0x05002249}, {8, 0x050003DC, 0x05002249}, {5, 0x050003D8, 0x05002249},
             {1, 0x050003D8, 0x05002249}, {9, 0x050003D5, 0x0500224B}, {9, 0x050003D4, 0x0500224C},
             {10, 0x050002CC, 0x0500224D}, {11, 0x050002C4, 0x0500224E}, {13, 0x050002CC, 0x0500224D},
             {14, 0x050002C4, 0x0500224E}},
            {{0x04002014, 192, 64}, {0x040002B8, 0, 192}, {0x040002BC, 256, 64}, {0x040016B8, 1392, 528}}},
        {TEXT("Marid"), 46425, 0x016C0230u, {97.6563, -28.6207, .005}, -.999906f, -.013724f,
            {{0, 0x0100004E}, {1, 0x01002F61}, {2, 0x01003088}, {3, 0x01001211}, {4, 0x0100120E},
             {5, 0x01002F67}, {6, 0x01001CF4}, {7, 0x01001210}, {8, 0x0100120F}, {9, 0x01000054},
             {10, 0x01002E00}, {11, 0x010011F4}, {13, 0x01002E03}, {14, 0x0100309B}, {16, 0x01004802}},
            {{9, 0x050003D5, 0x05002233}, {9, 0x050003D4, 0x05002234}, {0, 0x05000BB0, 0x0500222D},
             {0, 0x05000CBE, 0x05002231}, {10, 0x050003DD, 0x050002BE}, {13, 0x050003DD, 0x050002BE},
             {11, 0x050003DB, 0x0500140D}, {14, 0x050003DB, 0x0500140D}, {5, 0x05002183, 0x05002237},
             {1, 0x05002183, 0x05002237}, {6, 0x0500197A, 0x05002229}, {6, 0x05001979, 0x05002227},
             {2, 0x05002230, 0x05002229}, {2, 0x05002235, 0x05002227}, {13, 0x050020F1, 0x0500222F},
             {13, 0x050020F2, 0x05002236}, {13, 0x050020EE, 0x0500222F}, {10, 0x050020F1, 0x0500222F},
             {10, 0x050020F2, 0x05002236}, {10, 0x050020EE, 0x0500222F}, {11, 0x050002C4, 0x05002232},
             {3, 0x05000CC0, 0x05002228}, {7, 0x05000CC0, 0x05002228}, {4, 0x050003DC, 0x05002228},
             {8, 0x050003DC, 0x05002228}},
            {{0x04002018, 192, 64}, {0x040002AE, 0, 192}, {0x040004AE, 256, 64}, {0x04001075, 320, 192},
             {0x04000693, 736, 32}, {0x04001671, 1088, 192}, {0x04001671, 640, 192}, {0x04001671, 1392, 528},
             {0x04001671, 768, 320}, {0x04001696, 1280, 64}}},
    };

    for (const auto& Sample : Samples)
    {
        if (!TestNotNull(TEXT("Build the vendor's Marketplace cell"), Dat->GetOrBuildEnvCellMesh(Sample.Cell, 100.f))) continue;
        auto* Room = World->SpawnActor<AACEEnvCellActor>();
        auto* Actor = World->SpawnActor<AACEWorldEntityActor>();
        ON_SCOPE_EXIT { SetEnhanced(0.f); Actor->Destroy(); Room->Destroy(); };
        if (!TestTrue(TEXT("Load the vendor's Marketplace cell"), Room->LoadEnvCell(Sample.Cell, FVector::ZeroVector))) continue;
        Room->SetEnvCellHiddenInGame(false);
        const auto RoomMaterials = Room->CellMesh->GetMaterials();
        FACEWorldObject Object;
        Object.Guid = 0x70000000 | Sample.ClassId;
        Object.WeenieClassId = Sample.ClassId;
        Object.Name = Sample.Label;
        Object.ItemType = ACEItemType::Creature;
        Object.ObjectDescriptionFlags = ACEObjectDescFlag::Vendor;
        Object.SetupId = 0x02000001;
        Object.MotionTableId = 0x09000001;
        Object.bHasPosition = true;
        Object.Position.CellId = Sample.Cell;
        Object.Position.Location = Sample.Location;
        Object.Position.RotationW = Sample.RotationW;
        Object.Position.RotationXYZ = FVector(0., 0., Sample.RotationZ);
        Object.Appearance.PaletteBaseId = 0x0400007E;
        for (const auto& Part : Sample.Parts)
        {
            auto& Change = Object.Appearance.AnimPartChanges.AddDefaulted_GetRef();
            Change.PartIndex = Part.Slot;
            Change.PartId = Part.Model;
        }
        for (const auto& Texture : Sample.Textures)
        {
            auto& Change = Object.Appearance.TextureChanges.AddDefaulted_GetRef();
            Change.PartIndex = Texture.Slot;
            Change.OldTexture = Texture.Original;
            Change.NewTexture = Texture.Replacement;
        }
        for (const auto& Palette : Sample.Palettes)
        {
            auto& Change = Object.Appearance.SubPalettes.AddDefaulted_GetRef();
            Change.SubPaletteId = Palette.Palette;
            Change.Offset = Palette.Start;
            Change.NumColors = Palette.Count;
        }
        Actor->InitializeFromObject(Object);
        Actor->SetActorLocationAndRotation(FACEPosition::AceVectorToUnreal(Sample.Location, 100.f), Object.Position.ToUnrealQuat());
        auto* Appearance = Actor->FindComponentByClass<UACECharacterAppearanceComponent>();
        if (!TestTrue(TEXT("The live world-entity path built the vendor"), Appearance && Appearance->GetPartCount() > 16)) continue;
        Appearance->SetComponentTickEnabled(false);
        const auto InitialTransform = Actor->GetActorTransform();
        const uint64 InitialRevision = Appearance->GetAppearanceRevision();
        const bool bMarid = Sample.ClassId == 46425;
        using EHeadDetail = ACETenassaArmor::EMaridHeadDetail;

        struct FDraw
        {
            UProceduralMeshComponent* Mesh;
            int32 Part;
            int32 Slot;
            UMaterialInterface* Material;
            UTexture* Paint;
            int32 Indices;
            bool bCollision;
            EHeadDetail HeadDetail;
        };
        TArray<FDraw> Draws;
        for (int32 Part = 0; Part < Appearance->GetPartCount(); ++Part)
        {
            auto* Mesh = Cast<UProceduralMeshComponent>(Appearance->GetPartMesh(Part));
            if (!Mesh) continue;
            for (int32 Slot = 0; Slot < Mesh->GetNumSections(); ++Slot)
            {
                const auto* Section = Mesh->GetProcMeshSection(Slot);
                if (!Section) continue;
                auto* Material = Mesh->GetMaterial(Slot);
                UTexture* Paint = nullptr;
                if (Material) Material->GetTextureParameterValue(TEXT("ACETexture"), Paint);
                const auto HeadDetail = bMarid && Part == 16 && Mesh->IsHighestDetailSection(Slot) ?
                    ACETenassaArmor::ClassifyMaridHeadSection(*Section, 100.f) : EHeadDetail::None;
                Draws.Add({Mesh, Part, Slot, Material, Paint, Section->ProcIndexBuffer.Num(), Section->bEnableCollision, HeadDetail});
            }
        }

        constexpr int32 Width = 850, Height = 680;
        USceneCaptureComponent2D* Camera = nullptr;
        UTextureRenderTarget2D* Target = nullptr;
        UPointLightComponent* PortraitFill = nullptr;
        const FVector Facing = Object.Position.GetAceForwardVector().GetSafeNormal2D();
        const FVector Side = FVector::CrossProduct(Facing, FVector::UpVector);
        const FVector Front = (Facing * .94 + Side * .34).GetSafeNormal();
        const auto* Head = Cast<UProceduralMeshComponent>(Appearance->GetPartMesh(16));
        const FVector HeadCenter = Head ? Head->GetHighestDetailBounds().Origin : Actor->GetActorLocation() + FVector::UpVector * 160.;
        if (bCapture)
        {
            const FVector Base = Actor->GetActorLocation();
            auto* Lamp = NewObject<UPointLightComponent>(Actor);
            Lamp->SetMobility(EComponentMobility::Movable);
            Lamp->SetLightingChannels(true, true, true);
            Lamp->SetLightColor(FLinearColor(1.f, .87f, .72f));
            Lamp->SetUseInverseSquaredFalloff(false);
            Lamp->SetIntensity(5.f);
            Lamp->SetAttenuationRadius(650.f);
            Lamp->SetCastShadows(false);
            Lamp->SetWorldLocation(Base + Front * 150. - Side * 90. + FVector::UpVector * 230.);
            Lamp->RegisterComponentWithWorld(World);
            if (bMarid)
            {
                PortraitFill = NewObject<UPointLightComponent>(Actor);
                PortraitFill->SetMobility(EComponentMobility::Movable);
                PortraitFill->SetLightingChannels(true, true, true);
                PortraitFill->SetLightColor(FLinearColor(1.f, .93f, .86f));
                PortraitFill->SetUseInverseSquaredFalloff(false);
                PortraitFill->SetIntensity(2.9f);
                PortraitFill->SetAttenuationRadius(260.f);
                PortraitFill->SetCastShadows(false);
                PortraitFill->SetWorldLocation(HeadCenter + Facing * 93. - Side * 52. + FVector::UpVector * 28.);
                PortraitFill->SetVisibility(false);
                PortraitFill->RegisterComponentWithWorld(World);
            }
            Camera = NewObject<USceneCaptureComponent2D>(Actor);
            Target = NewObject<UTextureRenderTarget2D>(Camera);
            Target->InitAutoFormat(Width, Height);
            Camera->TextureTarget = Target;
            Camera->CaptureSource = SCS_FinalColorLDR;
            Camera->bCaptureEveryFrame = Camera->bCaptureOnMovement = false;
            Camera->ShowFlags.SetEyeAdaptation(false);
            Camera->ShowFlags.SetFog(false);
            Camera->FOVAngle = 55.f;
            Camera->RegisterComponentWithWorld(World);
        }
        const auto Save = [&](const TCHAR* Phase, bool bClose, const TCHAR* Portrait = nullptr, bool bProfile = false)
        {
            TArray<FColor> Pixels;
            if (!Camera) return Pixels;
            const FVector Focus = Portrait ? HeadCenter : Actor->GetActorLocation() + FVector::UpVector * (bClose ? 135. : 96.);
            const FVector View = Portrait ? (bProfile ? (.42 * Facing - .90 * Side).GetSafeNormal() : Facing) : Front;
            const FVector Eye = Focus + View * (Portrait ? 55. : bClose ? 120. : 255.) + FVector::UpVector * 4.;
            if (PortraitFill) PortraitFill->SetVisibility(Portrait != nullptr);
            Camera->FOVAngle = Portrait ? 48.f : 55.f;
            Camera->SetWorldLocationAndRotation(Eye, (Focus - Eye).Rotation());
            ++GFrameCounter;
            FAssetCompilingManager::Get().FinishAllCompilation();
            World->SendAllEndOfFrameUpdates();
            Camera->CaptureScene();
            FlushRenderingCommands();
            if (!TestTrue(TEXT("Read the Marketplace vendor capture"), Target->GameThread_GetRenderTargetResource()->ReadPixels(Pixels)))
                return Pixels;
            for (auto& Pixel : Pixels) Pixel.A = 255;
            TArray64<uint8> PNG;
            FImageUtils::PNGCompressImageArray(Width, Height, Pixels, PNG);
            const FString File = CaptureDirectory / FString::Printf(TEXT("%s-%s-%s.png"), Sample.Label,
                Portrait ? Portrait : bClose ? TEXT("Close") : TEXT("Gameplay"), Phase);
            TestTrue(TEXT("Save the Marketplace vendor capture"), FFileHelper::SaveArrayToFile(PNG, *File));
            return Pixels;
        };
        const auto CloseBefore = Save(TEXT("Before"), true);
        const auto GameplayBefore = Save(TEXT("Before"), false);
        if (bMarid)
        {
            Save(TEXT("Before"), true, TEXT("Portrait"));
            Save(TEXT("Before"), true, TEXT("Profile"), true);
        }
        SetEnhanced(1.f);
        // Keep the hall's stock finish in both captures so only the vendor
        // material changes in the matched comparisons.
        for (int32 Slot = 0; Slot < RoomMaterials.Num(); ++Slot)
            Room->CellMesh->SetMaterial(Slot, RoomMaterials[Slot]);
        int32 RefinedFace = 0, RefinedClothing = 0, RoundedHead = 0, RoundedOutfit = 0, ShapedHair = 0, ShapedEyes = 0;
        for (const auto& Draw : Draws)
        {
            const auto* Section = Draw.Mesh->GetProcMeshSection(Draw.Slot);
            if (!TestNotNull(TEXT("The original vendor draw slot exists"), Section)) continue;
            TestEqual(TEXT("The vendor keeps its stock collision"), bool(Section->bEnableCollision), Draw.bCollision);
            const int32 Indices = Section->ProcIndexBuffer.Num();
            if (Indices != Draw.Indices)
            {
                const bool bRefinablePart = Draw.Part == 16 || Draw.Part == 9 || Draw.Part == 10 || Draw.Part == 13;
                const int32 Factor = Draw.HeadDetail == EHeadDetail::Hair ? 16 : Draw.HeadDetail == EHeadDetail::Eyes ? 64 : 9;
                TestTrue(TEXT("Only eligible close draw meshes receive bounded refinement"),
                    bMarid && bRefinablePart && Draw.Mesh->IsHighestDetailSection(Draw.Slot) &&
                    !Draw.bCollision && Indices == Factor * Draw.Indices);
                if (Draw.HeadDetail == EHeadDetail::Hair) ++ShapedHair;
                if (Draw.HeadDetail == EHeadDetail::Eyes) ++ShapedEyes;
                if (Draw.Part == 16) ++RoundedHead;
                else ++RoundedOutfit;
            }
            auto* Material = Draw.Mesh->GetMaterial(Draw.Slot);
            if (Material == Draw.Material) continue;
            UTexture* Paint = nullptr;
            TestTrue(TEXT("The vendor finish keeps the server-resolved DAT paint"),
                Material && Material->GetTextureParameterValue(TEXT("ACETexture"), Paint) && Draw.Paint && Paint == Draw.Paint);
            if (Draw.Part == 16) ++RefinedFace;
            else ++RefinedClothing;
        }
        if (bMarid)
        {
            TestTrue(TEXT("Marid has visible rounded head geometry"), RoundedHead > 0);
            TestTrue(TEXT("Marid has visible rounded outfit geometry"), RoundedOutfit > 0);
            TestTrue(TEXT("The authored hair shell receives its lock geometry"), ShapedHair > 0);
            TestTrue(TEXT("The authored eye strip receives its lid geometry"), ShapedEyes > 0);
        }
        TestTrue(FString::Printf(TEXT("%s can enhance the head and clothing"), Sample.Label), RefinedFace > 0 && RefinedClothing > 0);
        TestEqual(TEXT("The finish does not rebuild appearance or animation"), Appearance->GetAppearanceRevision(), InitialRevision);
        TestTrue(TEXT("The vendor stays at its authored position"), InitialTransform.Equals(Actor->GetActorTransform()));
        const auto CloseAfter = Save(TEXT("After"), true);
        const auto GameplayAfter = Save(TEXT("After"), false);
        if (bMarid)
        {
            Save(TEXT("After"), true, TEXT("Portrait"));
            Save(TEXT("After"), true, TEXT("Profile"), true);
        }
        if (bCapture)
        {
            TestTrue(TEXT("Close view visibly changes"), !CloseBefore.IsEmpty() && CloseBefore.Num() == CloseAfter.Num() && CloseBefore != CloseAfter);
            TestTrue(TEXT("Gameplay view visibly changes"), !GameplayBefore.IsEmpty() && GameplayBefore.Num() == GameplayAfter.Num() && GameplayBefore != GameplayAfter);
        }
        SetEnhanced(0.f);
        for (const auto& Draw : Draws)
        {
            TestTrue(TEXT("Switching off restores the original slot material"), Draw.Mesh->GetMaterial(Draw.Slot) == Draw.Material);
            const auto* Section = Draw.Mesh->GetProcMeshSection(Draw.Slot);
            TestTrue(TEXT("Switching off restores the original geometry"), Section && Section->ProcIndexBuffer.Num() == Draw.Indices);
        }
    }
    return !HasAnyErrors();
}
#endif
