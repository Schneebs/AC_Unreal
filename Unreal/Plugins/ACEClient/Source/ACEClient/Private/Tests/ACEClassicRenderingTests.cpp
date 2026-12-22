#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "RenderingThread.h"
#include "TextureResource.h"
#include "Engine/GameInstance.h"
#include "Engine/Texture2D.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/World.h"
#include "Engine/Engine.h"
#include "Components/SceneCaptureComponent2D.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Camera/CameraActor.h"
#include "Camera/PlayerCameraManager.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/Character.h"
#include "Components/CapsuleComponent.h"
#include "ImageUtils.h"
#include "Misc/FileHelper.h"
#include "ShaderCompiler.h"
#include "ACEDisplayView.h"
#include "ACEEnvCellActor.h"
#include "ACEEffectLightSubsystem.h"
#include "ACECharacterCreation.h"
#include "ACECharacterAppearanceComponent.h"
#include "ACEWorldEntityActor.h"
#include "ProceduralMeshComponent.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "HAL/IConsoleManager.h"
#include "ACEDatSubsystem.h"
#include "ACERuntimeOptions.h"
#include "ACETestDatDirectory.h"
#include "Dat/ACEDatTextureResolver.h"
#include "Personal/PersonalFarTerrain.h"
#include "Sky/ACELegionsEnvironment.h"
#include "Sky/ACELegionsSky.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEClassicRenderingTest, "ACE.Rendering.ClassicToggle",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FACEClassicRenderingTest::RunTest(const FString&)
{
    const FString PreviousIni = GGameUserSettingsIni;
    GGameUserSettingsIni = FPaths::ProjectSavedDir() / TEXT("Automation/ClassicRenderingPreferences.ini");
    FConfigFile Settings;
    GConfig->SetFile(GGameUserSettingsIni, &Settings);
    ON_SCOPE_EXIT { GGameUserSettingsIni = PreviousIni; ACERuntimeOptions::Apply(); };
    ACERuntimeOptions::Set(TEXT("LandscapeRadius"), 14);
    ACERuntimeOptions::Set(TEXT("ScreenBrightness"), 1.3f);
    ACERuntimeOptions::Set(TEXT("Anisotropy"), 4);
    ACERuntimeOptions::Set(TEXT("DynamicLightingQuality"), 0);
    ACERuntimeOptions::Set(TEXT("PersonalFarTerrain"), 1);
    ACERuntimeOptions::Set(TEXT("LegionsSky"), 1);
    bool HasArtwork = false;
    ACELegionsSky::HasCache(nullptr, &HasArtwork);
    ACERuntimeOptions::Set(TEXT("LegionsGround"), HasArtwork);
    ACERuntimeOptions::Set(TEXT("LegionsGrass"), 0);
    ACERuntimeOptions::Set(TEXT("LegionsTrees"), HasArtwork);
    ACERuntimeOptions::Set(TEXT("LegionsGroundCover"), HasArtwork);
    ACERuntimeOptions::Set(TEXT("ClassicRendering"), 0);
    ACERuntimeOptions::Set(TEXT("DesktopLumenGI"), 1);
    ACERuntimeOptions::Apply();
    const auto* GI = IConsoleManager::Get().FindConsoleVariable(TEXT("r.DynamicGlobalIlluminationMethod"));
    if (!TestNotNull(TEXT("GI method is available"), GI)) return false;
    const int32 EnhancedGI = ACERuntimeOptions::SupportsDesktopLumenGI() ? 1 : 0;
    TestEqual(TEXT("Enhanced mode respects desktop GI capability"), GI->GetInt(), EnhancedGI);
    const auto OriginalArt = ACELegionsSky::ActiveEnvironment();
    if (HasArtwork) TestTrue(TEXT("Fixture starts with imported trees and ground"),
        (OriginalArt->Enabled & ACELegionsSky::Trees) && (OriginalArt->Enabled & ACELegionsSky::Ground));
    auto* Brightness = IConsoleManager::Get().FindConsoleVariable(TEXT("ace.Display.Brightness"));
    if (!TestNotNull(TEXT("Display extension is loaded"), Brightness)) return false;

    TStrongObjectPtr<UGameInstance> Game(NewObject<UGameInstance>());
    TStrongObjectPtr<UACEDatSubsystem> Dat(NewObject<UACEDatSubsystem>(Game.Get()));
    if (!TestTrue(TEXT("Retail portal and highres archives open"), Dat->LoadDatDirectory(ACETestDatDirectory()))) return false;
    auto* Resolver = Dat->GetTextureResolver();
    FACEDatDecodedSurface Original, Retail;
    // Marketplace recall cell 016C01BC uses surface 08000373 -> ImgTex 050026F3.
    constexpr uint32 Id = 0x08000373;
    if (!TestTrue(TEXT("Marketplace surface resolves in both profiles"), Resolver->ResolveSurface(Id, Original) &&
        Resolver->ResolveSurfaceWithAppearance(Id, INDEX_NONE, nullptr, Retail, 0, true))) return false;
    FACEDatTexture Image;
    FACEDatDecodedSurface Expected;
    if (!TestTrue(TEXT("Read the primary DAT image directly"), Resolver->LoadTextureForUi(0x06003C99, Image) &&
        Resolver->DecodeTextureForUi(Image, Expected))) return false;
    TestTrue(TEXT("Classic pixels match the primary image"), Retail.Width == 256 && Retail.Pixels == Expected.Pixels);
    FACEDatTextureResolver PortalOnly(Dat->GetPortalDat(), nullptr);
    FACEDatDecodedSurface Fallback;
    TestTrue(TEXT("Portal-only installations use the authored 128px alternate"),
        PortalOnly.ResolveSurfaceWithAppearance(Id, INDEX_NONE, nullptr, Fallback, 0, true) && Fallback.Width == 128);
    auto* Room = Cast<UMaterialInstanceDynamic>(Dat->GetOrCreateEnvCellMaterial(Id, true, true));
    if (!TestNotNull(TEXT("Marketplace room material exists before toggling"), Room)) return false;
    const auto EnhancedAmbient = Room->K2_GetVectorParameterValue(TEXT("InteriorAmbient"));
    TStrongObjectPtr<UTexture2D> Texture(Resolver->GetOrCreateUTexture(Id, Dat.Get()));
    if (!TestNotNull(TEXT("World texture exists before switching"), Texture.Get())) return false;
    FlushRenderingCommands();
    const int32 OriginalGpuWidth = Texture->GetResource()->GetSizeX();
    const auto OriginalFilter = Texture->Filter;

    ACERuntimeOptions::ToggleClassicRendering();
    FlushRenderingCommands();
    const auto ClassicArt = ACELegionsSky::ActiveEnvironment();
    TestEqual(TEXT("Classic rendering suppresses Lumen"), GI->GetInt(), 0);
    TestTrue(TEXT("Terrain workers see the classic profile"), ClassicArt->bClassicRendering);
    TestEqual(TEXT("Only AC1 artwork is active"), int32(ClassicArt->Enabled), 0);
    TestTrue(TEXT("Classic grass cards are absent"), ClassicArt->GrassCards.Mips.IsEmpty());
    TestNotEqual(TEXT("Original and classic terrain bakes have separate cache keys"),
        OriginalArt->TerrainCacheKey(1), ClassicArt->TerrainCacheKey(1));
    TestFalse(TEXT("Extended scenery is disabled"), PersonalFarTerrain::IsOn());
    TestFalse(TEXT("AC2 sky is disabled"), ACERuntimeOptions::LegionsSky());
    TestEqual(TEXT("Retail terrain radius is eight blocks"), ACERuntimeOptions::LandscapeDrawRadius(), 8);
    TestEqual(TEXT("Classic lighting activates authored lighting without extra fixtures"), ACERuntimeOptions::DynamicLightingQuality(), 1);
    TestEqual(TEXT("Classic brightness is neutral"), Brightness->GetFloat(), 1.f);
    TestEqual(TEXT("Resident world texture uses the primary DAT source"), Texture->GetSizeX(), Retail.Width);
    TestEqual(TEXT("Very High keeps the first mip on the GPU"), int32(Texture->GetResource()->GetSizeX()), Retail.Width);
    TestEqual(TEXT("World sampler uses anisotropic filtering"), Texture->Filter.GetValue(), TF_Default);
    auto* Anisotropy = IConsoleManager::Get().FindConsoleVariable(TEXT("r.MaxAnisotropy"));
    if (!TestNotNull(TEXT("Anisotropy CVar"), Anisotropy)) return false;
    TestEqual(TEXT("Classic anisotropy"), Anisotropy->GetInt(), 16);
    TestEqual(TEXT("Retail enclosed ambient"), Room->K2_GetVectorParameterValue(TEXT("InteriorAmbient")).R, .2f);
    TestEqual(TEXT("DAT environment detail repeats four times"), Room->K2_GetScalarParameterValue(TEXT("RoomDetailTiling")), 4.f);
    auto* Grain = Cast<UTexture2D>(Room->K2_GetTextureParameterValue(TEXT("RoomDetailTexture")));
    TestTrue(TEXT("Region detail texture is a wrapped 256px DAT image"),
        Grain && Grain->GetSizeX() == 256 && Grain->AddressX == TA_Wrap && Grain->AddressY == TA_Wrap);
    TStrongObjectPtr<UTexture2D> NewTexture(Resolver->GetOrCreateUTexture(Id, Dat.Get(), true));
    if (!TestNotNull(TEXT("Texture streamed in while classic is active"), NewTexture.Get())) return false;
    TestEqual(TEXT("New texture starts with the classic DAT source"), NewTexture->GetSizeX(), Retail.Width);
    ACERuntimeOptions::Apply();
    TestEqual(TEXT("Applying options in classic mode retains the saved radius"), ACERuntimeOptions::Get(TEXT("LandscapeRadius")), 14.f);

    ACERuntimeOptions::ToggleClassicRendering();
    FlushRenderingCommands();
    TestTrue(TEXT("Original texture object is still bound"), Resolver->GetOrCreateUTexture(Id, Dat.Get()) == Texture.Get());
    TestEqual(TEXT("Leaving classic restores the enhanced GI preference"), GI->GetInt(), EnhancedGI);
    TestEqual(TEXT("Texture first streamed in classic can restore its enhanced source"), NewTexture->GetSizeX(), Original.Width);
    TestEqual(TEXT("Original texture source restored"), Texture->GetSizeX(), Original.Width);
    TestEqual(TEXT("Original GPU resolution restored"), int32(Texture->GetResource()->GetSizeX()), OriginalGpuWidth);
    TestEqual(TEXT("Original filtering restored"), Texture->Filter.GetValue(), OriginalFilter.GetValue());
    TestEqual(TEXT("Enhanced anisotropy restored"), Anisotropy->GetInt(), 4);
    TestEqual(TEXT("Resident room drops the retail detail pass"), Room->K2_GetScalarParameterValue(TEXT("RoomDetailTiling")), 0.f);
    TestTrue(TEXT("Resident room restores its enhanced ambient"), Room->K2_GetVectorParameterValue(TEXT("InteriorAmbient")).Equals(EnhancedAmbient));
    TestEqual(TEXT("Original terrain cache restored"), ACELegionsSky::ActiveEnvironment()->TerrainCacheKey(1), OriginalArt->TerrainCacheKey(1));
    TestEqual(TEXT("Individual imported artwork choices restored"), ACELegionsSky::ActiveEnvironment()->Enabled, OriginalArt->Enabled);
    TestEqual(TEXT("Grass cards restored"), ACELegionsSky::ActiveEnvironment()->GrassCards.Width, OriginalArt->GrassCards.Width);
    TestTrue(TEXT("Original far scenery preference restored"), PersonalFarTerrain::IsOn());
    TestTrue(TEXT("Original sky preference restored"), ACERuntimeOptions::LegionsSky());
    TestEqual(TEXT("Original radius restored"), ACERuntimeOptions::LandscapeDrawRadius(), 14);
    TestEqual(TEXT("Saved lighting quality restored"), ACERuntimeOptions::DynamicLightingQuality(), 0);
    TestEqual(TEXT("Original brightness restored"), Brightness->GetFloat(), 1.3f);
    AddInfo(FString::Printf(TEXT("DAT surface %08X, GPU widths %d -> %d -> %d"),
        Id, OriginalGpuWidth, Retail.Width, Texture->GetResource()->GetSizeX()));
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEClassicMarketplaceTest, "ACE.Rendering.ClassicMarketplace",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter | EAutomationTestFlags::NonNullRHI)

bool FACEClassicMarketplaceTest::RunTest(const FString&)
{
    if (!TestTrue(TEXT("Marketplace comparison requires a renderer"), FApp::CanEverRender())) return false;
    const auto Init = UWorld::InitializationValues().AllowAudioPlayback(false).CreatePhysicsScene(true).CreateNavigation(false).CreateAISystem(false);
    auto* World = UWorld::CreateWorld(EWorldType::Game, false, NAME_None, nullptr, true, ERHIFeatureLevel::Num, &Init);
    auto& Context = GEngine->CreateNewWorldContext(EWorldType::Game);
    auto* Game = NewObject<UGameInstance>(GEngine);
    World->SetGameInstance(Game);
    Context.OwningGameInstance = Game;
    Context.SetCurrentWorld(World);
    Game->OnWorldChanged(nullptr, World);
    Game->Init();
    ON_SCOPE_EXIT { Game->Shutdown(); GEngine->DestroyWorldContext(World); World->DestroyWorld(false); };
    const auto DisplayView = CreateACEDisplayView(Game, true);
    const FString PreviousIni = GGameUserSettingsIni;
    GGameUserSettingsIni = FPaths::ProjectSavedDir() / TEXT("Automation/MarketplaceRenderPreferences.ini");
    FConfigFile Settings;
    GConfig->SetFile(GGameUserSettingsIni, &Settings);
    ON_SCOPE_EXIT { GGameUserSettingsIni = PreviousIni; ACERuntimeOptions::Apply(); };
    ACERuntimeOptions::Set(TEXT("ClassicRendering"), 1);
    ACERuntimeOptions::Apply();
    auto* Dat = Game->GetSubsystem<UACEDatSubsystem>();
    auto* Room = World->SpawnActor<AACEEnvCellActor>();
    constexpr uint32 Cell = 0x016C01BC;
    if (!TestTrue(TEXT("Load the Marketplace recall room"), Dat->LoadDatDirectory(ACETestDatDirectory()) &&
        Dat->GetOrBuildEnvCellMesh(Cell) && Room->LoadEnvCell(Cell, FVector::ZeroVector))) return false;
    Room->SetEnvCellHiddenInGame(false);

    auto* Camera = NewObject<USceneCaptureComponent2D>(Room);
    Camera->bCaptureEveryFrame = false;
    Camera->bCaptureOnMovement = false;
    Camera->CaptureSource = SCS_FinalColorLDR;
    Camera->FOVAngle = 90.f;
    Camera->PrimitiveRenderMode = ESceneCapturePrimitiveRenderMode::PRM_UseShowOnlyList;
    Camera->ShowOnlyComponent(Room->CellMesh);
    Camera->RegisterComponent();
    Camera->SetWorldLocationAndRotation(FACEPosition::AceVectorToUnreal(FVector(52,-31,1.65),100), FRotator(-7,0,0));
    auto* Target = NewObject<UTextureRenderTarget2D>(Room);
    constexpr int32 W = 960, H = 540;
    Target->InitCustomFormat(W,H,PF_B8G8R8A8,false);
    Target->UpdateResourceImmediate(true);
    Camera->TextureTarget = Target;
    if (GShaderCompilingManager) GShaderCompilingManager->FinishAllCompilation();
    auto Capture = [&](const TCHAR* Name, TArray<FColor>& Pixels)
    {
        World->SendAllEndOfFrameUpdates();
        Camera->CaptureScene();
        FlushRenderingCommands();
        FReadSurfaceDataFlags ReadFlags;
        ReadFlags.SetLinearToGamma(false);
        if (!Target->GameThread_GetRenderTargetResource()->ReadPixels(Pixels,ReadFlags) || Pixels.Num()!=W*H) return false;
        if (Name && FParse::Param(FCommandLine::Get(),TEXT("ACEMarketplaceCapture")))
        {
            const FString Dir = FPaths::ProjectSavedDir() / TEXT("Automation/MarketplaceRender");
            IFileManager::Get().MakeDirectory(*Dir, true);
            TArray64<uint8> Png;
            FImageUtils::PNGCompressImageArray(W,H,Pixels,Png);
            return FFileHelper::SaveArrayToFile(Png, *(Dir / Name));
        }
        return true;
    };
    TArray<FColor> Detailed, BaseOnly;
    if (!TestTrue(TEXT("Render the room with its DAT detail stage"), Capture(TEXT("Classic.png"), Detailed))) return false;
    for (UMaterialInterface* Surface : Room->CellMesh->GetMaterials())
        if (auto* Mid = Cast<UMaterialInstanceDynamic>(Surface)) Mid->SetScalarParameterValue(TEXT("RoomDetailTiling"), 0);
    if (!TestTrue(TEXT("Render the same view with only the base image"), Capture(TEXT("BaseOnly.png"), BaseOnly))) return false;
    int32 Changed = 0;
    for (int32 I = 0; I < Detailed.Num(); ++I)
        if (FMath::Abs(int32(Detailed[I].G) - BaseOnly[I].G) > 2) ++Changed;
    TestTrue(TEXT("Room detail changes visible pixels in the fixed-camera view"), Changed > W*H/20);
    AddInfo(FString::Printf(TEXT("Marketplace detail affected %d of %d pixels by more than two green levels"), Changed, W*H));

    // The benches at x=45.75 and the ceiling and floor fixtures are authored Marketplace stabs.
    Camera->SetWorldLocationAndRotation(FACEPosition::AceVectorToUnreal(FVector(52.75,-31,1.8),100), FRotator(-7,0,0));
    Camera->ShowFlags.SetEyeAdaptation(false);
    Camera->PostProcessSettings.bOverride_AutoExposureMethod = true;
    Camera->PostProcessSettings.AutoExposureMethod = AEM_Manual;
    Camera->PostProcessSettings.bOverride_AutoExposureApplyPhysicalCameraExposure = true;
    Camera->PostProcessSettings.AutoExposureApplyPhysicalCameraExposure = false;
    Camera->PostProcessSettings.bOverride_AutoExposureBias = true;
    Camera->PostProcessSettings.AutoExposureBias = 0.f;
    Target->InitCustomFormat(W,H,PF_B8G8R8A8,true);
    Target->TargetGamma = 2.2f;
    Target->UpdateResourceImmediate(true);
    for (auto* Surface : Room->CellMesh->GetMaterials())
        if (auto* Mid = Cast<UMaterialInstanceDynamic>(Surface)) Dat->ApplyRoomDetail(Mid);
    const TArray<uint16> VisibleCells = Dat->FindEnvCellMesh(Cell,100.f)->VisibleCells;
    for (uint16 Visible : VisibleCells)
    {
        const uint32 Neighbor = (Cell & 0xffff0000u) | Visible;
        if (Visible < 0x100 || Visible == 0xffff || Neighbor == Cell) continue;
        auto* Adjacent = World->SpawnActor<AACEEnvCellActor>();
        Dat->GetOrBuildEnvCellMesh(Neighbor);
        if (!TestTrue(TEXT("Load visible Marketplace fixture cell"), Adjacent->LoadEnvCell(Neighbor,FVector::ZeroVector))) return false;
        Adjacent->SetEnvCellHiddenInGame(false);
        Camera->ShowOnlyComponent(Adjacent->CellMesh);
    }
    for (const auto& Stab : Dat->FindEnvCellMesh(Cell,100.f)->StaticObjects)
        if (Stab.Id == 0x02000122)
        {
            Dat->GetOrBuildSetupMesh(Stab.Id,100.f,UACEDatSubsystem::ACEPlacementResting);
            if (!TestTrue(TEXT("Spawn the authored bench"), Room->TrySpawnOneStaticObject(Dat,Stab))) return false;
        }
    auto* Bench = Room->StaticObjectHisms.FindRef(0x02000122).Get();
    if (!TestNotNull(TEXT("Instanced Marketplace benches"),Bench)) return false;
    TestEqual(TEXT("Three instances share the same bench mesh"),Bench->GetInstanceCount(),3);

    FACECharacterCreation Clothing;
    FString Error;
    if (!TestTrue(TEXT("Load equipped character data"),Clothing.Load(*Dat->GetPortalDat(), Error))) return false;
    FACEObjDesc Probe;
    TArray<uint32> Colors;
    constexpr uint32 Human = 0x02000001;
    Clothing.ApplyClothing(0x10000188, Human, 0, 0, Probe, &Colors);
    TArray<uint32> RobeColors;
    Clothing.ApplyClothing(0x100007E2, Human, 0, 0, Probe, &RobeColors);
    if (!TestFalse(TEXT("Celdon dye table populated"),Colors.IsEmpty())) return false;
    if (!TestFalse(TEXT("Robe dye table populated"),RobeColors.IsEmpty())) return false;
    if (!TestTrue(TEXT("Load the Aluvian character appearance"), Clothing.SelectHeritage(1) && Clothing.SelectSex(1) &&
        Clothing.Sex() && !Clothing.Sex()->Hair.IsEmpty() && !Clothing.Sex()->Eyes.IsEmpty())) return false;
    TArray<UMeshComponent*> Bodies, Equipment;
    auto AddParts = [](AACEWorldEntityActor* Actor, TArray<UMeshComponent*>& Parts)
    {
        TInlineComponentArray<UProceduralMeshComponent*> RenderParts(Actor);
        for (auto* Part : RenderParts)
            if (Part && Part->IsVisible() && Part->GetNumMaterials()) Parts.Add(Part);
    };
    for (int32 I=0; I<8; ++I)
    {
        FACEWorldObject Subject;
        Clothing.Selection.HairStyle = I % Clothing.Sex()->Hair.Num();
        Clothing.Selection.Eyes = I % Clothing.Sex()->Eyes.Num();
        Clothing.Selection.SkinHue = .2 + .08*I;
        if (!TestTrue(TEXT("Build retail face, hair and palette"),Clothing.BuildAppearance(Subject, true))) return false;
        Subject.Guid = 0x50001000 + I;
        Subject.bIsPlayer = true;
        Subject.ItemType = ACEItemType::Creature;
        Subject.MotionTableId = 0x09000001;
        Subject.Position.CellId = Cell;
        for (uint32 Table : {0x10000188u,0x10000187u,0x10000184u,0x10000183u})
            if (!Clothing.ApplyClothing(Table, Subject.SetupId, Colors[I % Colors.Num()], .5f, Subject.Appearance)) return false;
        if (I % 2 == 0 && !Clothing.ApplyClothing(0x100007E2, Subject.SetupId,
            RobeColors[I % RobeColors.Num()], .5f, Subject.Appearance)) return false;
        auto* Body = World->SpawnActor<AACEWorldEntityActor>();
        Body->InitializeFromObject(Subject,100.f,true);
        const FVector Location = FACEPosition::AceVectorToUnreal(FVector(I % 3 == 0 ? 47.7 : 46.75, -35.2 + 1.2*I, 0.02),100);
        Body->SetActorLocationAndRotation(Location, FRotator(0, 90 + (I % 3)*25, 0));
        Body->Appearance->TickComponent(1.f/30, LEVELTICK_All, nullptr);
        AddParts(Body, Bodies);
        if (I % 3 == 0)
        {
            FACEWorldObject Held;
            Held.Guid = 0x70001000 + I;
            Held.SetupId = 0x020003CE;
            Held.ItemType = ACEItemType::MeleeWeapon;
            Held.ParentGuid = Subject.Guid;
            Held.ParentLocation = 1;
            auto* Weapon = World->SpawnActor<AACEWorldEntityActor>();
            Weapon->InitializeFromObject(Held,100.f,true);
            Weapon->AttachToParentActor(Body,Held.ParentLocation);
            Weapon->Appearance->UpdateCellLighting(Cell);
            AddParts(Weapon,Equipment);
        }
    }
    auto* PC = World->SpawnActor<APlayerController>();
    World->AddController(PC);
    auto* Player = World->SpawnActor<ACharacter>();
    const FVector Feet = FACEPosition::AceVectorToUnreal(FVector(50.2,-31,0.02),100);
    Player->SetActorLocation(Feet + FVector::UpVector * Player->GetCapsuleComponent()->GetScaledCapsuleHalfHeight());
    PC->Possess(Player);
    if (!TestTrue(TEXT("Viewer lamp follows the local player's feet"), PC->GetPawn() == Player)) return false;
    if (!PC->PlayerCameraManager)
    {
        PC->PlayerCameraManager = World->SpawnActor<APlayerCameraManager>();
        PC->PlayerCameraManager->InitializeFor(PC);
    }
    auto* View = World->SpawnActor<ACameraActor>();
    View->SetActorTransform(Camera->GetComponentTransform());
    PC->SetViewTarget(View);
    PC->PlayerCameraManager->UpdateCamera(0.f);
    auto* Lights = World->GetSubsystem<UACEEffectLightSubsystem>();
    Lights->RefreshLights(.1f);
    FlushRenderingCommands();
    if (GShaderCompilingManager) GShaderCompilingManager->FinishAllCompilation();
    TArray<UMeshComponent*> Furniture{Bench};
    TArray<UMeshComponent*> All{Room->CellMesh};
    All.Append(Bodies); All.Append(Equipment); All.Append(Furniture);
    for (auto* Part : All) Camera->ShowOnlyComponent(Part);
    auto Compare = [&](const TCHAR* Label, const TArray<UMeshComponent*>& Parts, bool Save)
    {
        TSet<UMaterialInstanceDynamic*> Materials;
        for (auto* Part : Parts)
        {
            for (auto* Material : Part->GetMaterials())
                if (auto* Mid = Cast<UMaterialInstanceDynamic>(Material);
                    Mid && Mid->K2_GetScalarParameterValue(TEXT("ClassicObjectLighting")) > .5f)
                    Materials.Add(Mid);
        }
        TArray<FColor> Before, After;
        for (auto* Mid : Materials) Mid->SetScalarParameterValue(TEXT("ClassicObjectLighting"),0.f);
        const bool ReadBefore = Capture(Save ? TEXT("CrowdPrevious.png") : nullptr, Before);
        for (auto* Mid : Materials) Mid->SetScalarParameterValue(TEXT("ClassicObjectLighting"),1.f);
        if (!ReadBefore || !Capture(Save ? TEXT("CrowdClassic.png") : nullptr, After)) return false;
        if (Save)
        {
            // Exposed center cushion compared with a 32x24 patch of the same stone in the retail reference.
            FVector3f Sum = FVector3f::ZeroVector;
            for (int32 Y=247; Y<272; ++Y)
                for (int32 X=464; X<490; ++X)
                {
                    const FColor C = After[Y*W + X];
                    Sum += FVector3f(C.R,C.G,C.B);
                }
            const FVector3f Mean = Sum / (26.f*25.f);
            AddInfo(FString::Printf(TEXT("Marketplace bench sample RGB %.1f, %.1f, %.1f (retail 65, 56, 43)"), Mean.X,Mean.Y,Mean.Z));
            TestTrue(TEXT("Stone cushion under authored lighting matches the retail reference within 12 display levels"),
                (Mean-FVector3f(65,56,43)).GetAbsMax() <= 12.f);
        }
        int32 Different = 0;
        for (int32 I=0; I<After.Num(); ++I)
            if (FMath::Max3(FMath::Abs(int32(After[I].R) - Before[I].R),
                FMath::Abs(int32(After[I].G) - Before[I].G),
                FMath::Abs(int32(After[I].B) - Before[I].B)) > 4) ++Different;
        AddInfo(FString::Printf(TEXT("%s: %d lit materials, %d pixels changed"), Label,Materials.Num(),Different));
        return TestTrue(Label, !Materials.IsEmpty() && Different > 20);
    };
    Compare(TEXT("Players and worn equipment"), Bodies, false);
    Compare(TEXT("Held equipment"), Equipment, false);
    Compare(TEXT("Marketplace benches"), Furniture, false);
    Compare(TEXT("Crowded Marketplace"), All, true);
    return true;
}
#endif
