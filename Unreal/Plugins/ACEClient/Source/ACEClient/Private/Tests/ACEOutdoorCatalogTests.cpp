#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "ACEOutdoorBushStudy.h"
#include "ACEOutdoorStudy.h"
#include "ACEVisualStyle.h"
#include "ACEOutdoorVegetation.h"
#include "ACECharacterAppearanceComponent.h"
#include "ACERuntimeOptions.h"
#include "Sky/ACELegionsSkyRenderer.h"
#include "UI/ACEVideoSettingsWidget.h"
#include "ACEDatSubsystem.h"
#include "ACELandblockActor.h"
#include "AssetCompilingManager.h"
#include "Async/TaskGraphInterfaces.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/ComboBoxString.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/SceneCaptureComponent2D.h"
#include "Components/SkyAtmosphereComponent.h"
#include "Dat/ACELandblockMeshBuilder.h"
#include "Engine/DirectionalLight.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/World.h"
#include "ImageUtils.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/ScopeExit.h"
#include "ProceduralMeshComponent.h"
#include "RenderingThread.h"
#include "ShaderCompiler.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEBakeVisualStyleGrass, "ACE.Graphics.BakeVisualStyleGrass",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FACEBakeVisualStyleGrass::RunTest(const FString&)
{
	FString Output;
	if (!FParse::Value(FCommandLine::Get(), TEXT("ACEVisualStyleMaterialOut="), Output)) return true;
	auto* Material = ACEOutdoorVegetation::BakeLegionsGrassMaterial();
	if (!TestNotNull(TEXT("Builds the cookable grass master"), Material)) return false;
	if (GShaderCompilingManager) GShaderCompilingManager->FinishAllCompilation();
	FSavePackageArgs Args;
	Args.TopLevelFlags = RF_Public | RF_Standalone;
	return TestTrue(TEXT("Saves the visual-style grass master"),
		UPackage::SavePackage(Material->GetPackage(), Material, *Output, Args));
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEOutdoorCatalogTest, "ACE.Rendering.OutdoorCatalog",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FACEOutdoorCatalogTest::RunTest(const FString&)
{
	FString Directory, Output;
	if (!FParse::Value(FCommandLine::Get(), TEXT("RetailDatDir="), Directory) ||
		!FParse::Value(FCommandLine::Get(), TEXT("ACEOutdoorCaptureDir="), Output)) return true;
	IFileManager::Get().MakeDirectory(*Output, true);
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
	if (!TestTrue(TEXT("Loads stock outdoor DATs"), Dat->LoadDatDirectory(Directory))) return false;

	auto* Sun = World->SpawnActor<ADirectionalLight>();
	Sun->SetActorRotation(FRotator(-38., -150., 0.));
	Sun->GetComponent()->SetMobility(EComponentMobility::Movable);
	Sun->GetComponent()->SetIntensity(3.8f);
	Sun->GetComponent()->SetAtmosphereSunLight(true);
	World->SpawnActor<ASkyAtmosphere>();
	auto* Fill = World->SpawnActor<ADirectionalLight>();
	Fill->SetActorRotation(FRotator(-58., 20., 0.));
	Fill->GetComponent()->SetMobility(EComponentMobility::Movable);
	Fill->GetComponent()->SetIntensity(1.65f);
	Fill->GetComponent()->SetCastShadows(false);

	auto* Camera = NewObject<USceneCaptureComponent2D>(World->SpawnActor<AActor>());
	auto* Target = NewObject<UTextureRenderTarget2D>(Camera);
	const bool bGraphicsComparison = FParse::Param(FCommandLine::Get(), TEXT("ACEOutdoorGraphicsComparison"));
	const bool bGrassWalk = FParse::Param(FCommandLine::Get(), TEXT("ACEOutdoorGrassWalkCapture"));
	const bool bGrassTuning = bGrassWalk && FParse::Param(FCommandLine::Get(), TEXT("ACEOutdoorGrassTuningCapture"));
	const bool bGrassTrail = bGrassWalk && FParse::Param(FCommandLine::Get(), TEXT("ACEOutdoorGrassTrailCapture"));
	const bool bGrassTrailClip = bGrassTrail && FParse::Param(FCommandLine::Get(), TEXT("ACEOutdoorGrassTrailClip"));
	const bool bGrassWear = bGrassTrailClip && FParse::Param(FCommandLine::Get(), TEXT("ACEOutdoorGrassWearCapture"));
	int32 ExpectedStyle = INDEX_NONE;
	const bool bStyleCapture = FParse::Value(FCommandLine::Get(), TEXT("ACEExpectedVisualStyle="), ExpectedStyle);
	Target->InitAutoFormat(bGraphicsComparison ? 1280 : bGrassWalk ? 960 : 820,
		bGraphicsComparison ? 800 : bGrassWalk ? 600 : 536);
	Camera->TextureTarget = Target;
	Camera->CaptureSource = SCS_FinalColorLDR;
	Camera->bCaptureEveryFrame = false;
	Camera->bCaptureOnMovement = false;
	Camera->FOVAngle = 52.f;
	Camera->PostProcessSettings.bOverride_AutoExposureMethod = true;
	Camera->PostProcessSettings.AutoExposureMethod = AEM_Manual;
	Camera->PostProcessSettings.bOverride_AutoExposureBias = true;
	Camera->PostProcessSettings.AutoExposureBias = 1.f;
	Camera->PostProcessSettings.bOverride_AutoExposureApplyPhysicalCameraExposure = true;
	Camera->PostProcessSettings.AutoExposureApplyPhysicalCameraExposure = false;
	Camera->RegisterComponentWithWorld(World);
	auto Save = [&](const FString& Name, const FVector& Eye, const FVector& Focus, TArray<FColor>* Captured = nullptr)
	{
		++GFrameCounter;
		Camera->SetWorldLocationAndRotation(Eye, (Focus - Eye).Rotation());
		World->SendAllEndOfFrameUpdates();
		Camera->CaptureScene();
		FlushRenderingCommands();
		TArray<FColor> Pixels;
		if (!Target->GameThread_GetRenderTargetResource()->ReadPixels(Pixels)) return false;
		for (auto& Pixel : Pixels) Pixel.A = 255;
		TArray64<uint8> PNG;
		FImageUtils::PNGCompressImageArray(Target->SizeX, Target->SizeY, Pixels, PNG);
		if (Captured) *Captured = MoveTemp(Pixels);
		return FFileHelper::SaveArrayToFile(PNG, *(Output / (Name + TEXT(".png"))));
	};
	auto ToWorld = [](const AACELandblockActor& Block, const FVector& Location)
	{
		return Block.GetActorLocation() + FACEPosition::AceVectorToUnreal(Location, 100.f);
	};

	const bool bMeadowSubstrate = FParse::Param(FCommandLine::Get(), TEXT("ACEOutdoorMeadowSubstrate"));
	const bool bMeadowSoil = bMeadowSubstrate || FParse::Param(FCommandLine::Get(), TEXT("ACEOutdoorMeadowSoil"));
	const bool bLeafLitter = bMeadowSoil || FParse::Param(FCommandLine::Get(), TEXT("ACEOutdoorLeafLitter"));
	const bool bTreeCapture = FParse::Param(FCommandLine::Get(), TEXT("ACEOutdoorTreeCapture"));
	if (bGraphicsComparison || bGrassWalk || bTreeCapture || bLeafLitter ||
		FParse::Param(FCommandLine::Get(), TEXT("ACEOutdoorMeadowVista")))
	{
		constexpr uint32 MeadowId = ACEOutdoorStudy::TreeStudyBlock;
		TArray<AACELandblockActor*> Blocks;
		auto LoadBlock = [&](uint32 Id)
		{
			const auto* Land = Dat->GetOrBuildLandblockMesh(Id, 100.f);
			if (!Land || !Land->bHasTerrain) return static_cast<AACELandblockActor*>(nullptr);
			auto* Block = World->SpawnActor<AACELandblockActor>();
			if (!Block->LoadLandblock(Id, 100.f, true))
			{
				Block->Destroy();
				return static_cast<AACELandblockActor*>(nullptr);
			}
			Block->SceneryPerTick = 64;
			Blocks.Add(Block);
			return Block;
		};
		auto* Meadow = LoadBlock(MeadowId);
		if (!TestNotNull(TEXT("Loads the stock A1A3 meadow"), Meadow)) return false;
		for (int32 X = -1; X <= 1; ++X)
			for (int32 Y = bGraphicsComparison ? -1 : 0; Y <= 1; ++Y)
				if (X || Y)
					TestNotNull(TEXT("Loads the adjacent stock terrain and scenery"),
						LoadBlock((uint32(0xA1 + X) << 24) | (uint32(0xA3 + Y) << 16)));

		const FVector VistaEye = ToWorld(*Meadow, bGraphicsComparison ? FVector(69., 84., 107.) : FVector(55.43, 100.11, 95.4));
		const FVector VistaFocus = ToWorld(*Meadow, bGraphicsComparison ? FVector(34., 91., 106.) : FVector(78., 153., 92.6));
		const FVector DownhillEye = ToWorld(*Meadow, FVector(55.43, 100.11, 94.8));
		const FVector DownhillFocus = ToWorld(*Meadow, FVector(76., 133., 88.));
		FVector LitterEye = FVector::ZeroVector, LitterFocus = FVector::ZeroVector;
		if (bLeafLitter)
		{
			const auto* Land = Dat->FindLandblockMesh(MeadowId);
			float EyeFloor = 0.f, FocusFloor = 0.f;
			if (!TestTrue(TEXT("Samples the ground below the authored A1A3 conifer"), Land &&
				FACELandblockMeshBuilder::SampleHeightAc(*Land, 61.3f, 109.8f, EyeFloor) &&
				FACELandblockMeshBuilder::SampleHeightAc(*Land, 63.1f, 111.45f, FocusFloor))) return false;
			LitterEye = ToWorld(*Meadow, FVector(61.3, 109.8, EyeFloor + 1.07));
			LitterFocus = ToWorld(*Meadow, FVector(63.1, 111.45, FocusFloor + .08));
			Camera->PostProcessSettings.AutoExposureBias = 1.35f;
			Fill->GetComponent()->SetIntensity(3.0f);
		}
		Sun->SetActorRotation(FRotator(-32., -150., 0.));
		Sun->GetComponent()->SetLightColor(FLinearColor(1.f, .89f, .75f));
		Sun->GetComponent()->SetDynamicShadowDistanceMovableLight(15000.f);
		Fill->GetComponent()->SetLightColor(FLinearColor(.78f, .87f, 1.f));
		Camera->FOVAngle = 65.f;
		Camera->SetWorldLocationAndRotation(VistaEye, (VistaFocus - VistaEye).Rotation());
		for (int32 Frame = 0; Frame < 550; ++Frame)
		{
			bool bComplete = true;
			++GFrameCounter;
			Dat->Tick(1.f / 60.f);
			for (auto* Block : Blocks)
			{
				Block->Tick(1.f / 60.f);
				bComplete &= Block->IsSceneryComplete();
			}
			FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread);
			if (bComplete) break;
			FPlatformProcess::SleepNoStats(.005f);
		}
		int32 CoverTriangles = 0;
		TArray<UProceduralMeshComponent*> Litter;
		TArray<UProceduralMeshComponent*> SoilScatter, AntMounds;
		for (auto* Block : Blocks)
		{
			TestTrue(TEXT("Finishes the stock scenery queue"), Block->IsSceneryComplete());
			ACEOutdoorVegetation::BuildForView(*Block, *Dat, bLeafLitter ? LitterEye : VistaEye);
			for (auto* Mesh : TInlineComponentArray<UProceduralMeshComponent*>(Block))
			{
				if (Mesh->ComponentHasTag(TEXT("ACEOutdoorLeafLitter")))
				{
					TestTrue(TEXT("Fallen leaves have no collision"), Mesh->GetCollisionEnabled() == ECollisionEnabled::NoCollision);
					if (Block == Meadow) Litter.Add(Mesh);
				}
				if (bMeadowSoil && (Mesh->ComponentHasTag(TEXT("ACEOutdoorSoilScatter")) ||
					Mesh->ComponentHasTag(TEXT("ACEOutdoorAntMounds"))))
				{
					TestTrue(TEXT("Soil scatter has no collision"), Mesh->GetCollisionEnabled() == ECollisionEnabled::NoCollision);
					(Mesh->ComponentHasTag(TEXT("ACEOutdoorAntMounds")) ? AntMounds : SoilScatter).Add(Mesh);
				}
				if (!Mesh->ComponentHasTag(TEXT("ACEOutdoorGroundVegetation"))) continue;
				TestTrue(TEXT("Rendered meadow is collision-free"), Mesh->GetCollisionEnabled() == ECollisionEnabled::NoCollision);
				for (int32 Index = 0; Index < Mesh->GetNumSections(); ++Index)
					if (const auto* Section = Mesh->GetProcMeshSection(Index))
						CoverTriangles += Section->ProcIndexBuffer.Num() / 3;
			}
		}
		AddInfo(FString::Printf(TEXT("A1A3 vista renders %d ground-cover triangles"), CoverTriangles));
		if ((!bGraphicsComparison && !bGrassWalk) || ACEOutdoorStudy::IsGroundStudy())
			TestTrue(TEXT("A1A3 has actual grass geometry"), CoverTriangles > 0);
		FAssetCompilingManager::Get().FinishAllCompilation();
		if (GShaderCompilingManager) GShaderCompilingManager->FinishAllCompilation();
		World->Tick(LEVELTICK_All, 1.f / 60.f);
		if (bGrassWalk)
		{
			const FString AtlasDirectory = ACERuntimeOptions::ActiveLegionsGrassDirectory();
			const bool bExpectAC2 = !AtlasDirectory.IsEmpty() && !FParse::Param(FCommandLine::Get(), TEXT("ACEExpectGrassFallback"));
			int32 ImportedCells = 0;
			for (auto* Block : Blocks)
				for (auto* Mesh : TInlineComponentArray<UProceduralMeshComponent*>(Block))
					ImportedCells += Mesh->ComponentHasTag(TEXT("ACEAC2Grass")) ? 1 : 0;
			if (!TestEqual(TEXT("Only the requested AC2 run uses imported grass"), ImportedCells > 0, bExpectAC2))
				return false;
			AddInfo(FString::Printf(TEXT("A1A3 walk uses AC2 grass in %d cells"), ImportedCells));
			auto Ground = [&](double X, double Y, FVector& Point)
			{
				Point = ToWorld(*Meadow, FVector(X, Y, 0.));
				float Z = 0.f;
				if (!Dat->SampleOutdoorGroundZ(Point.X, Point.Y, 100.f, Z)) return false;
				Point.Z = Z;
				return true;
			};
			FVector Eye, Focus;
			if (!Ground(57.0, 101.8, Eye) || !Ground(53.5, 107., Focus)) return false;
			Eye.Z += 157.;
			Focus.Z += 45.;
			FACELegionsSkyRenderer StyleSky;
			if (bStyleCapture)
			{
				using namespace ACERuntimeOptions;
				const auto Original = SavedVisualStyle();
				TestEqual(TEXT("Launch applies the saved visual style"), int32(ActiveVisualStyle()), ExpectedStyle);
				auto* Video = CreateWidget<UACEVideoSettingsWidget>(World);
				if (!TestNotNull(TEXT("Opens the desktop graphics settings"), Video)) return false;
				const auto Menu = Video->TakeWidget();
				auto* Selector = Cast<UComboBoxString>(Video->GetWidgetFromName(TEXT("VisualStyle")));
				if (!TestNotNull(TEXT("The visual style selector exists"), Selector)) return false;
				TestEqual(TEXT("Graphics settings show the saved style"), Selector->GetSelectedIndex(), ExpectedStyle);
				const float Furniture = Get(TEXT("EnhancedMatchingAssets")), Hub = Get(TEXT("EnhancedFacilityHub"));
				for (auto Next : {EVisualStyle::AC1, EVisualStyle::AC2, EVisualStyle::Custom})
				{
					Selector->SetSelectedIndex(int32(Next));
					TestEqual(TEXT("The next-launch style is saved"), int32(SavedVisualStyle()), int32(Next));
					TestEqual(TEXT("The running style remains stable until restart"), int32(ActiveVisualStyle()), ExpectedStyle);
				}
				Selector->SetSelectedIndex(int32(Original));
				TestEqual(TEXT("The preset round-trip preserves Custom furniture"), Get(TEXT("EnhancedMatchingAssets")), Furniture);
				TestEqual(TEXT("The preset round-trip preserves Custom Facility Hub"), Get(TEXT("EnhancedFacilityHub")), Hub);
				TestEqual(TEXT("The preset enables the appropriate sky source"), LegionsSky(), ExpectedStyle == int32(EVisualStyle::AC2));
				if (LegionsSky())
				{
					ACELegionsSky::FBackdrop Backdrop;
					FString Error;
					FString ImportSource;
					if (FParse::Value(FCommandLine::Get(), TEXT("ACEVisualStyleImportSky="), ImportSource) &&
						!TestTrue(TEXT("Imports the AC2 sky into the isolated cache"),
							ACELegionsSky::Import(ImportSource, ACELegionsSky::CachePath(), Error)))
					{
						AddError(Error);
						return false;
					}
					if (!TestTrue(TEXT("Loads the imported AC2 sky"), ACELegionsSky::Load(ACELegionsSky::CachePath(), Backdrop, Error)))
					{
						AddError(Error);
						return false;
					}
					auto* Sky = World->SpawnActor<AActor>();
					auto* SkyRoot = NewObject<USceneComponent>(Sky);
					Sky->SetRootComponent(SkyRoot);
					SkyRoot->RegisterComponent();
					Sky->SetActorLocation(Eye);
					if (!TestTrue(TEXT("Draws the imported sky over AC1 terrain"), StyleSky.Build(*Sky, MoveTemp(Backdrop))))
						return false;
					FACELegionsSkyFrame Frame;
					Frame.bClearForecast = true;
					Frame.CloudOpacity = .7f;
					Frame.LightDirection = FVector(.32, .16, -.93).GetSafeNormal();
					StyleSky.SetVisible(true);
					StyleSky.Update(.47f, Frame);
				}
			}
			Sun->SetActorRotation(FRotator(-34., -58., 0.));
			Fill->SetActorRotation(FRotator(-49., 15., 0.));
			Fill->GetComponent()->SetIntensity(2.5f);
			Camera->FOVAngle = 64.f;
			Camera->ShowFlags.SetTemporalAA(false);
			Camera->PostProcessSettings.AutoExposureBias = 1.35f;

			auto* Walker = World->SpawnActor<AActor>();
			auto* BodyRoot = NewObject<USceneComponent>(Walker);
			Walker->SetRootComponent(BodyRoot);
			BodyRoot->RegisterComponent();
			auto* Appearance = NewObject<UACECharacterAppearanceComponent>(Walker);
			Appearance->RegisterComponent();
			Appearance->bUseWorldLighting = true;
			FACEWorldObject Player;
			Player.SetupId = 0x02000001;
			Player.MotionTableId = 0x09000001;
			Player.Position.CellId = MeadowId | 0x15;
			Player.bIsPlayer = Player.bIsSelf = true;
			if (!TestTrue(TEXT("Loads the same stock avatar in all modes"), Appearance->ApplyWorldObject(Player, 100.f, false)))
				return false;
			Appearance->SetPreviewCapture(true);
			Appearance->SetPartsCastShadow(true);
			Appearance->SetComponentTickEnabled(false);
			FACEPosition Heading;
			Heading.SetAceFacingFromUnrealDir2D(FVector::RightVector);
			auto* Trail = World->GetSubsystem<UACEMeadowFootprints>();
			auto* Wind = Cast<UMaterialInstanceDynamic>(Trail->GetMaterial(nullptr));
			TestEqual(TEXT("Only enhanced grass has a footprint material"), Wind != nullptr,
				ACEOutdoorStudy::IsGroundStudy() || bExpectAC2);
			if (bGrassTrail && !bGrassWear &&
				!TestNotNull(TEXT("Trail capture uses the interactive grass material"), Wind)) return false;
			if (Wind) Wind->GetMaterial()->ForceRecompileForRendering();
			FAssetCompilingManager::Get().FinishAllCompilation();
			FVector TrailEye, TrailFocus;
			TArray<FColor> BeforeTrail, AfterTrail, LingeringTrail, RecoveredTrail;
			if (bGrassTrail)
			{
				if (!Ground(56., 105.65, TrailEye) || !Ground(53.5, 106.75, TrailFocus)) return false;
				TrailEye.Z += 182.;
				TrailFocus.Z += 16.;
				Walker->SetActorHiddenInGame(true);
				Camera->ShowFlags.SetTemporalAA(false);
				if (Wind) Wind->SetScalarParameterValue(TEXT("OutdoorWindPreviewTime"), .65f);
			}
			Camera->SetWorldLocationAndRotation(Eye, (Focus - Eye).Rotation());
			World->SendAllEndOfFrameUpdates();
			Camera->CaptureScene();
			FlushRenderingCommands();
			if (GShaderCompilingManager) GShaderCompilingManager->FinishAllCompilation();
			FlushRenderingCommands();

			bool bBent = false, bMovedLimbs = false;
			FTransform FirstLeg;
			constexpr float Interval = 1.f / 12.f;
			constexpr int32 WalkFrames = 20;
			const int32 AfterFrame = bGrassWear ? 62 : 22;
			const int32 LingeringFrame = AfterFrame + 66;
			const int32 FrameCount = bGrassWear ? 338 : bGrassTrail ? 80 : (bStyleCapture || bGrassTuning ? 16 : 48);
			for (int32 Frame = 0; Frame < FrameCount; ++Frame)
			{
				const int32 WalkFrame = FMath::Clamp(Frame - 2, 0, 3 * WalkFrames);
				double Travel = FMath::Clamp((Frame - 2) * .187, 0., 3.6);
				bool bWalking = Frame >= 2 && Travel < 3.6;
				bool bReverse = false;
				if (bGrassWear)
				{
					bReverse = WalkFrame >= WalkFrames && WalkFrame < WalkFrames * 2;
					const double Distance = (WalkFrame % WalkFrames) * (3.6 / WalkFrames);
					Travel = WalkFrame == 3 * WalkFrames ? 3.6 : bReverse ? 3.6 - Distance : Distance;
					bWalking = Frame >= 2 && WalkFrame < 3 * WalkFrames;
					Heading.SetAceFacingFromUnrealDir2D(bReverse ? -FVector::RightVector : FVector::RightVector);
				}
				FVector Feet;
				if (!Ground(53.5, 104.95 + Travel, Feet)) return false;
				Walker->SetActorLocationAndRotation(Feet, Heading.ToUnrealQuat());
				Appearance->SetLocomotionInput(bWalking ? 1.f : 0.f, 0.f, false);
				++GFrameCounter;
				World->Tick(LEVELTICK_All, Interval);
				Appearance->TickComponent(Interval, LEVELTICK_All, nullptr);
				Trail->Sample(Feet, true, Walker, *Dat);
				if (Wind)
				{
					if (!bGrassTrail)
						Wind->SetScalarParameterValue(TEXT("OutdoorWindPreviewTime"), Frame * Interval);
					FLinearColor Step;
					if (Wind->GetVectorParameterValue(TEXT("MeadowStep0"), Step)) bBent |= Step.A > .5f;
				}
				FTransform Leg;
				if (Appearance->GetPartCurrentTransform(11, Leg))
				{
					if (Frame == 0) FirstLeg = Leg;
					else bMovedLimbs |= !FirstLeg.Equals(Leg, .01);
				}
				if (bGrassTrail)
				{
					if (bGrassTrailClip && (!bGrassWear || Frame <= AfterFrame ||
						(Frame <= LingeringFrame ? Frame % 3 == 0 || Frame == LingeringFrame :
							Frame % 12 == 0 || Frame == FrameCount - 1)))
					{
						Walker->SetActorHiddenInGame(false);
						if (!Save(FString::Printf(TEXT("Trail-Motion-%03d"), Frame), TrailEye, TrailFocus)) return false;
						Walker->SetActorHiddenInGame(true);
					}
					if (Frame == 0 && !Save(TEXT("Trail-Before"), TrailEye, TrailFocus, &BeforeTrail)) return false;
					if (Frame == AfterFrame && !Save(TEXT("Trail-After"), TrailEye, TrailFocus, &AfterTrail)) return false;
					if (bGrassWear && Frame == LingeringFrame &&
						!Save(TEXT("Trail-Lingering"), TrailEye, TrailFocus, &LingeringTrail)) return false;
					if (Frame == FrameCount - 1 &&
						!Save(TEXT("Trail-Recovered"), TrailEye, TrailFocus, &RecoveredTrail)) return false;
					continue;
				}
				if (!Save(FString::Printf(TEXT("Walk-%02d"), Frame), Eye, Focus)) return false;
				if (bGrassTuning && Frame == 13)
				{
					FVector CloseEye, CloseFocus;
					if (!Ground(55.2, 104.6, CloseEye) || !Ground(53.5, 107., CloseFocus)) return false;
					CloseEye.Z += 52.;
					CloseFocus.Z += 23.;
					if (!Save(TEXT("GroundLevel"), CloseEye, CloseFocus)) return false;
				}
			}
			TestTrue(TEXT("The walker played the stock locomotion animation"), bMovedLimbs);
			TestEqual(TEXT("A grounded walker affects only enhanced grass"), bBent, Wind != nullptr);
			if (bGrassTrail && Wind)
			{
				int32 Flattened = 0, Lingering = 0, Residual = 0;
				for (int32 Index = 0; Index < FMath::Min3(BeforeTrail.Num(), AfterTrail.Num(), RecoveredTrail.Num()); ++Index)
				{
					if (FMath::Abs(int32(BeforeTrail[Index].G) - AfterTrail[Index].G) > 9) ++Flattened;
					if (LingeringTrail.IsValidIndex(Index) &&
						FMath::Abs(int32(BeforeTrail[Index].G) - LingeringTrail[Index].G) > 9) ++Lingering;
					if (FMath::Abs(int32(BeforeTrail[Index].G) - RecoveredTrail[Index].G) > 9) ++Residual;
				}
				AddInfo(FString::Printf(TEXT("A1A3 flattened trail: %d changed pixels, %d after recovery"), Flattened, Residual));
				TestTrue(TEXT("A1A3 trail is visible and recovers"), Flattened > 1000 && Residual < Flattened / 3);
				if (bGrassWear)
				{
					AddInfo(FString::Printf(TEXT("A1A3 repeated trail: %d changed pixels 5.5 seconds after walking"), Lingering));
					TestTrue(TEXT("Repeated passes outlast a single pass"), Lingering > 1000);
				}
			}
			return !HasAnyErrors();
		}
		if (bGraphicsComparison)
		{
			const bool bEnhanced = ACEOutdoorStudy::IsTreeRefinement();
			if (!TestTrue(TEXT("Captures either the full outdoor pass or the stock scene"),
				bEnhanced == ACEOutdoorStudy::IsGroundStudy() && bEnhanced == ACEOutdoorStudy::IsWaterDepthStudy())) return false;

			int32 ExpectedConifers = 0, RefinedConifers = 0;
			int32 ExpectedBroadleaf = 0, RefinedBroadleaf = 0;
			UMaterialInstanceDynamic* Wind = nullptr;
			TSet<uint32> LoadedConiferTypes;
			TSet<UTexture*> BroadleafPaint;
			if (bEnhanced)
			{
				for (bool bWrap : {false, true})
				{
					UTexture* Paint = nullptr;
					const auto* Stock = Dat->GetOrCreateOutdoorLitMaterial(0x08000001u, bWrap);
					if (Stock && Stock->GetTextureParameterValue(TEXT("ACETexture"), Paint) && Paint)
						BroadleafPaint.Add(Paint);
				}
			}
			for (auto* Block : Blocks)
			{
				for (auto* Instances : TInlineComponentArray<UInstancedStaticMeshComponent*>(Block))
				{
					const FString Name = Instances->GetName();
					if (!Name.StartsWith(TEXT("SceneryISM_"))) continue;
					const uint32 Setup = FCString::Strtoui64(*Name.Mid(11, 8), nullptr, 16);
					if (Setup == ACEOutdoorStudy::BroadleafSetup)
					{
						ExpectedBroadleaf += Instances->GetInstanceCount();
					}
					else
					{
						if (!ACEOutdoorStudy::ConiferProfile(Setup)) continue;
						LoadedConiferTypes.Add(Setup);
						ExpectedConifers += Instances->GetInstanceCount();
					}
					if (bEnhanced)
					{
						bool bFadesCards = false;
						for (int32 Slot = 0; Slot < Instances->GetNumMaterials(); ++Slot)
						{
							float Study = 0.f;
							const auto* Material = Instances->GetMaterial(Slot);
							if (!Material || !Material->GetScalarParameterValue(TEXT("OutdoorStudy"), Study) || Study != 3.f)
								continue;
							bFadesCards = true;
							if (Setup == ACEOutdoorStudy::BroadleafSetup)
							{
								UTexture* Paint = nullptr;
								TestTrue(TEXT("The broadleaf fade is scoped to its authored leaf texture"),
									Material->GetTextureParameterValue(TEXT("ACETexture"), Paint) && BroadleafPaint.Contains(Paint));
							}
						}
						TestTrue(TEXT("The tree fades the stock foliage cards at close distance"), bFadesCards);
					}
				}
				for (auto* Mesh : TInlineComponentArray<UProceduralMeshComponent*>(Block))
				{
					if (!Mesh->ComponentHasTag(TEXT("ACEOutdoorTreeBranches"))) continue;
					if (Mesh->ComponentHasTag(TEXT("ACEOutdoorBroadleaf"))) ++RefinedBroadleaf;
					else ++RefinedConifers;
					const auto* Branch = Mesh->GetProcMeshSection(0);
					const auto* Foliage = Mesh->GetProcMeshSection(1);
					const auto* Crown = Mesh->GetProcMeshSection(2);
					TestTrue(TEXT("Each tree adds branches and a full, flexible crown without collision"),
						Mesh->GetCollisionEnabled() == ECollisionEnabled::NoCollision &&
						Branch && !Branch->ProcIndexBuffer.IsEmpty() && Foliage && !Foliage->ProcIndexBuffer.IsEmpty() &&
						Crown && Crown->ProcVertexBuffer.ContainsByPredicate([](const auto& V) { return V.Color.A >= 128; }));
					if (!Wind && Mesh->GetMaterial(1))
					{
						Wind = UMaterialInstanceDynamic::Create(Mesh->GetMaterial(1), Camera);
						Wind->SetScalarParameterValue(TEXT("OutdoorWindPreviewTime"), .75f);
					}
					if (Wind)
					{
						Mesh->SetMaterial(1, Wind);
						Mesh->SetMaterial(2, Wind);
					}
				}
			}
			AddInfo(FString::Printf(TEXT("A1A3 hillside: %d stock conifers across %d models; %d enhanced crowns"),
				ExpectedConifers, LoadedConiferTypes.Num(), RefinedConifers));
			AddInfo(FString::Printf(TEXT("A1A3 hillside: %d stock broadleaf placements; %d enhanced leaf crowns"),
				ExpectedBroadleaf, RefinedBroadleaf));
			TestTrue(TEXT("The region covers several authored conifer models"), LoadedConiferTypes.Num() >= 5);
			TestEqual(TEXT("A complete display-only canopy for each eligible conifer with the pass enabled"),
				RefinedConifers, bEnhanced ? ExpectedConifers : 0);
			TestTrue(TEXT("The region has authored broadleaf trees"), ExpectedBroadleaf > 0);
			TestEqual(TEXT("Each eligible broadleaf retains its placement and gains a display-only crown when enabled"),
				RefinedBroadleaf, bEnhanced ? ExpectedBroadleaf : 0);
			TestTrue(TEXT("The baseline has no procedural grass or branches"), bEnhanced || CoverTriangles == 0);
			if (auto* Footprints = World->GetSubsystem<UACEMeadowFootprints>())
				if (auto* Grass = Cast<UMaterialInstanceDynamic>(Footprints->GetMaterial(nullptr)))
					Grass->SetScalarParameterValue(TEXT("OutdoorWindPreviewTime"), .75f);
			auto CaptureView = [&](const TCHAR* Name, const FVector& Eye, const FVector& Focus, float Fov)
			{
				Camera->FOVAngle = Fov;
				Camera->SetWorldLocationAndRotation(Eye, (Focus - Eye).Rotation());
				World->SendAllEndOfFrameUpdates();
				Camera->CaptureScene();
				FlushRenderingCommands();
				if (GShaderCompilingManager) GShaderCompilingManager->FinishAllCompilation();
				TestTrue(FString::Printf(TEXT("Captures the fixed %s view"), Name), Save(Name, Eye, Focus));
			};
			Camera->ShowFlags.SetTemporalAA(false);
			Camera->PostProcessSettings.AutoExposureBias = 1.65f;
			const double ViewHeading = (VistaFocus - VistaEye).Rotation().Yaw;
			Sun->SetActorRotation(FRotator(-34., ViewHeading - 34., 0.));
			Sun->GetComponent()->SetIntensity(4.25f);
			Fill->SetActorRotation(FRotator(-46., ViewHeading + 22., 0.));
			Fill->GetComponent()->SetIntensity(2.45f);
			CaptureView(TEXT("Hillside"), VistaEye, VistaFocus, 76.f);
			if (FParse::Param(FCommandLine::Get(), TEXT("ACEOutdoorTreeLandscapeCapture")))
			{
				const FVector LeafEye = ToWorld(*Meadow, FVector(46.5, 113.5, 103.8));
				const FVector LeafFocus = ToWorld(*Meadow, FVector(37.2, 110.4, 102.1));
				CaptureView(TEXT("Broadleaf"), LeafEye, LeafFocus, 66.f);
				if (Wind)
				{
					TArray<FColor> Calm, Gust;
					constexpr int32 FrameCount = 16;
					for (int32 Frame = 0; Frame < FrameCount; ++Frame)
					{
						Wind->SetScalarParameterValue(TEXT("OutdoorWindPreviewTime"), Frame / 8.f);
						TestTrue(TEXT("Captures the tree wind from the fixed camera"), Save(
							FString::Printf(TEXT("Broadleaf-Wind-%02d"), Frame), LeafEye, LeafFocus,
							Frame == 0 ? &Calm : Frame == FrameCount / 2 ? &Gust : nullptr));
					}
					int32 Changed = 0;
					for (int32 Pixel = 0; Pixel < FMath::Min(Calm.Num(), Gust.Num()); ++Pixel)
						if (FMath::Abs(int32(Calm[Pixel].G) - Gust[Pixel].G) > 7) ++Changed;
					TestTrue(TEXT("The fixed view shows moving foliage"), Changed > 300);
				}
				return !HasAnyErrors();
			}

			FVector GrassEye = ToWorld(*Meadow, FVector(55.43, 100.11, 95.0));
			FVector GrassFocus = ToWorld(*Meadow, FVector(54., 108., 92.));
			float GrassEyeZ = 0.f, GrassFocusZ = 0.f;
			if (!TestTrue(TEXT("Samples the same stock meadow ground for both grass views"),
				Dat->SampleOutdoorGroundZ(GrassEye.X, GrassEye.Y, 100.f, GrassEyeZ) &&
				Dat->SampleOutdoorGroundZ(GrassFocus.X, GrassFocus.Y, 100.f, GrassFocusZ))) return false;
			GrassEye.Z = GrassEyeZ + 97.;
			GrassFocus.Z = GrassFocusZ + 25.;
			for (auto* Block : Blocks) ACEOutdoorVegetation::BuildForView(*Block, *Dat, GrassEye);
			CaptureView(TEXT("Grass"), GrassEye, GrassFocus, 66.f);

			for (auto* Block : Blocks) Block->Destroy();
			Blocks.Reset();
			constexpr uint32 CoastId = ACEOutdoorStudy::WaterDepthBlock;
			auto* Coast = LoadBlock(CoastId);
			if (!TestNotNull(TEXT("Loads the same authored shoreline in both modes"), Coast)) return false;
			for (int32 X = -1; X <= 1; ++X)
				for (int32 Y = -1; Y <= 1; ++Y)
					if (X || Y) LoadBlock((uint32(0x10 + X) << 24) | (uint32(0x34 + Y) << 16));
			Sun->SetActorRotation(FRotator(-43., 34., 0.));
			Sun->GetComponent()->SetLightColor(FLinearColor::White);
			Sun->GetComponent()->SetIntensity(4.1f);
			Fill->SetActorRotation(FRotator(-52., -135., 0.));
			Fill->GetComponent()->SetLightColor(FLinearColor::White);
			Fill->GetComponent()->SetIntensity(2.1f);
			Camera->PostProcessSettings.AutoExposureBias = 1.f;
			bool bHasWaterMaterial = false;
			for (auto* Block : Blocks)
				for (int32 Slot = 0; Slot < Block->TerrainMesh->GetNumMaterials(); ++Slot)
				{
					auto* MID = Cast<UMaterialInstanceDynamic>(Block->TerrainMesh->GetMaterial(Slot));
					float Phase = 0.f;
					if (MID && MID->GetScalarParameterValue(TEXT("OutdoorWaterPhase"), Phase))
					{
						MID->SetScalarParameterValue(TEXT("OutdoorWaterPhase"), .4f);
						bHasWaterMaterial = true;
					}
				}
			TestEqual(TEXT("Only the enhanced shoreline has the water study material"), bHasWaterMaterial, bEnhanced);
			FAssetCompilingManager::Get().FinishAllCompilation();
			CaptureView(TEXT("Shoreline"), ToWorld(*Coast, FVector(79., 175., 11.5)),
				ToWorld(*Coast, FVector(52., 180., 0.)), 68.f);
			return !HasAnyErrors();
		}
		if (bTreeCapture)
		{
			const bool bCrownCapture = FParse::Param(FCommandLine::Get(), TEXT("ACEOutdoorTreeCrownCapture"));
			TArray<FACEDatRegionSceneryItem> Placements;
			Dat->CollectRegionScenery(MeadowId, 100.f, Placements);
			const auto* Selected = Placements.FindByPredicate([](const auto& Item)
			{
				return Item.SetupId == ACEOutdoorStudy::TreeSetup &&
					Item.OriginAc.Equals(FVector(38.04987, 104.26832, 98.0788), .045);
			});
			if (!TestNotNull(TEXT("Finds the same authored A1A3 conifer"), Selected)) return false;
			const FVector Trunk = ToWorld(*Meadow, Selected->OriginAc);
			const FVector Direction(-.918, -.397, 0.);
			struct FTreeShot
			{
				const TCHAR* Name;
				FVector Eye;
				FVector Focus;
				float FOV;
			};
			const double TreeHeight = 2220. * Selected->Scale;
			const FTreeShot Shots[] = {
				{TEXT("Whole"), Trunk + Direction * 2050. + FVector(0., 0., 460.),
					Trunk + FVector(0., 0., TreeHeight * .48), 57.f},
				{TEXT("Canopy"), Trunk + Direction * 980. + FVector(0., 0., 530.),
					Trunk + FVector(0., 0., TreeHeight * .47), 62.f},
				{TEXT("Bark"), Trunk + Direction * 275. + FVector(0., 0., 147.),
					Trunk + FVector(0., 0., 176.), 53.f},
			};
			FTreeShot CrownShots[] = {
				{TEXT("Crown"), Trunk + Direction * 1180. + FVector(0., 0., TreeHeight * .78),
					Trunk + FVector(0., 0., TreeHeight * .855), 42.f},
				Shots[0],
			};
			CrownShots[1].FOV = 62.f;
			TArray<UMaterialInstanceDynamic*> Materials;
			TArray<UProceduralMeshComponent*> Branches;
			UMaterialInstanceDynamic* CanopyWind = nullptr;
			TMap<UInstancedStaticMeshComponent*, int32> StockDraws;
			for (auto* Instance : TInlineComponentArray<UInstancedStaticMeshComponent*>(Meadow))
			{
				if (!Instance->GetName().StartsWith(TEXT("SceneryISM_02000258_"))) continue;
				StockDraws.Add(Instance, Instance->GetInstanceCount());
				for (int32 Slot = 0; Slot < Instance->GetNumMaterials(); ++Slot)
				{
					auto* MID = Cast<UMaterialInstanceDynamic>(Instance->GetMaterial(Slot));
					float Value = 0.f;
					if (MID && MID->GetScalarParameterValue(TEXT("OutdoorStudy"), Value) && Value == 3.f)
						Materials.AddUnique(MID);
				}
			}
			bool bHasSelectedBranches = false;
			bool bHasFlexibleNeedles = false;
			bool bHasFlexibleCrown = false;
			for (auto* Mesh : TInlineComponentArray<UProceduralMeshComponent*>(Meadow))
			{
				if (!Mesh->ComponentHasTag(TEXT("ACEOutdoorTreeBranches")) ||
					Mesh->ComponentHasTag(TEXT("ACEOutdoorBroadleaf"))) continue;
				Branches.Add(Mesh);
				const bool bSelectedTree = FVector::Dist(Mesh->GetComponentLocation(), Trunk) < 7.;
				bHasSelectedBranches |= bSelectedTree;
				TestTrue(TEXT("The new branches and needles are render-only"),
					Mesh->GetCollisionEnabled() == ECollisionEnabled::NoCollision);
				if (const auto* Needles = Mesh->GetProcMeshSection(1))
					for (const auto& Vertex : Needles->ProcVertexBuffer)
						bHasFlexibleNeedles |= Vertex.Color.A >= 128;
				if (!CanopyWind && Mesh->GetMaterial(1))
					CanopyWind = UMaterialInstanceDynamic::Create(Mesh->GetMaterial(1), Camera);
				if (CanopyWind) Mesh->SetMaterial(1, CanopyWind);
				if (const auto* Crown = Mesh->GetProcMeshSection(2))
				{
					if (CanopyWind) Mesh->SetMaterial(2, CanopyWind);
					if (bSelectedTree)
						bHasFlexibleCrown = Crown->ProcVertexBuffer.ContainsByPredicate(
							[](const auto& Vertex) { return Vertex.Color.A >= 128; });
				}
			}
			if (!TestTrue(TEXT("The stock A1A3 tree has both refined materials and extra boughs"),
				Materials.Num() >= 2 && bHasSelectedBranches)) return false;
			if (!TestTrue(TEXT("The needle clusters can bend in the wind"), CanopyWind && bHasFlexibleNeedles)) return false;
			if (bCrownCapture && !TestTrue(TEXT("The selected tree has flexible crown needles"), bHasFlexibleCrown))
				return false;
			CanopyWind->SetScalarParameterValue(TEXT("OutdoorWindPreviewTime"), .75f);

			Sun->SetActorRotation(FRotator(-34., (-Direction + FVector(0., .87, 0.)).Rotation().Yaw, 0.));
			Sun->GetComponent()->SetIntensity(4.3f);
			Fill->SetActorRotation(FRotator(-40., (-Direction).Rotation().Yaw, 0.));
			Fill->GetComponent()->SetIntensity(2.55f);
			Camera->PostProcessSettings.AutoExposureBias = 1.45f;
			Camera->ShowFlags.SetTemporalAA(false);
			Camera->SetWorldLocationAndRotation(Shots[0].Eye, (Shots[0].Focus - Shots[0].Eye).Rotation());
			World->SendAllEndOfFrameUpdates();
			Camera->CaptureScene();
			FlushRenderingCommands();
			if (GShaderCompilingManager) GShaderCompilingManager->FinishAllCompilation();
			const TConstArrayView<FTreeShot> ComparisonShots = bCrownCapture ?
				MakeArrayView(static_cast<const FTreeShot*>(CrownShots), UE_ARRAY_COUNT(CrownShots)) : MakeArrayView(Shots);
			for (const auto& Shot : ComparisonShots)
			{
				Camera->FOVAngle = Shot.FOV;
				TArray<FColor> Frames[2];
				for (int32 Mode = 0; Mode < 2; ++Mode)
				{
					if (bCrownCapture)
					{
						for (auto* Mesh : Branches)
							if (Mesh->GetProcMeshSection(2)) Mesh->SetMeshSectionVisible(2, Mode != 0);
					}
					else
					{
						for (auto* MID : Materials) MID->SetScalarParameterValue(TEXT("OutdoorStudy"), Mode ? 3.f : 0.f);
						for (auto* Mesh : Branches) Mesh->SetVisibility(Mode != 0);
					}
					TestTrue(TEXT("Captures the same tree from a fixed camera"), Save(
						FString::Printf(TEXT("%s-%s-%s"), bCrownCapture ? TEXT("Crown") : TEXT("Tree"),
							Shot.Name, Mode ? TEXT("After") : TEXT("Before")),
						Shot.Eye, Shot.Focus, &Frames[Mode]));
				}
				int32 Changed = 0;
				for (int32 Index = 0; Index < FMath::Min(Frames[0].Num(), Frames[1].Num()); ++Index)
					if (FMath::Abs(int32(Frames[0][Index].G) - Frames[1][Index].G) > 9) ++Changed;
				AddInfo(FString::Printf(TEXT("A1A3 tree %s changed %d pixels"), Shot.Name, Changed));
				TestTrue(TEXT("The matched tree view has visible changes"), Changed > (bCrownCapture ? 500 : 1400));
			}
			for (const auto& Draw : StockDraws)
				TestEqual(TEXT("The stock instanced tree stays in place"), Draw.Key->GetInstanceCount(), Draw.Value);
			if (FParse::Param(FCommandLine::Get(), TEXT("ACEOutdoorTreeWindCapture")))
			{
				const auto& WindShot = bCrownCapture ? CrownShots[0] : Shots[1];
				Camera->FOVAngle = WindShot.FOV;
				TArray<FColor> Start, Gust;
				constexpr int32 Frames = 24;
				for (int32 Frame = 0; Frame < Frames; ++Frame)
				{
					CanopyWind->SetScalarParameterValue(TEXT("OutdoorWindPreviewTime"), Frame / 12.f);
					TestTrue(TEXT("Captures the same canopy in motion"), Save(
						FString::Printf(TEXT("%s-Wind-%02d"), bCrownCapture ? TEXT("Crown") : TEXT("Tree"), Frame),
						WindShot.Eye, WindShot.Focus, Frame == 0 ? &Start : Frame == Frames / 2 ? &Gust : nullptr));
				}
				int32 Moved = 0;
				for (int32 Index = 0; Index < FMath::Min(Start.Num(), Gust.Num()); ++Index)
					if (FMath::Abs(int32(Start[Index].G) - Gust[Index].G) > 7) ++Moved;
				AddInfo(FString::Printf(TEXT("A1A3 needle wind changed %d pixels"), Moved));
				TestTrue(TEXT("Needle motion is visible from a fixed camera"), Moved > 150);
			}
			return !HasAnyErrors();
		}
		if (bLeafLitter)
		{
			if (!TestTrue(TEXT("Stock tree placements generate leaf litter"), !Litter.IsEmpty())) return false;
			const FVector TreeCenter = ToWorld(*Meadow, FVector(63.98, 112.66, 89.23));
			const FVector TargetPatch = LitterFocus;
			double BestLeaf = TNumericLimits<double>::Max();
			for (auto* Mesh : Litter)
				if (const auto* Section = Mesh->GetProcMeshSection(0))
					for (const auto& Vertex : Section->ProcVertexBuffer)
					{
						if (!FMath::IsNearlyEqual(Vertex.UV0.X, 4.5, .01) || !FMath::IsNearlyEqual(Vertex.UV0.Y, .43, .01)) continue;
						const FVector Center = Mesh->GetComponentTransform().TransformPosition(Vertex.Position);
						const double Score = FVector::DistSquared2D(Center, TargetPatch);
						if (Score >= BestLeaf) continue;
						BestLeaf = Score;
						LitterFocus = Center + FVector(0., 0., 4.);
					}
			if (!TestTrue(TEXT("Finds a fallen leaf placed from the stock tree data"),
				BestLeaf < TNumericLimits<double>::Max())) return false;
			const FVector Away = (LitterFocus - TreeCenter).GetSafeNormal2D();
			LitterEye = LitterFocus + Away * 122. + FVector(0., 0., 62.);
			float LocalFloor = 0.f;
			if (Dat->SampleOutdoorGroundZ(LitterEye.X, LitterEye.Y, 100.f, LocalFloor))
				LitterEye.Z = LocalFloor + 67.;
			ACEOutdoorVegetation::BuildForView(*Meadow, *Dat, LitterEye);
			FAssetCompilingManager::Get().FinishAllCompilation();
			auto* Footprints = World->GetSubsystem<UACEMeadowFootprints>();
			auto* Grass = Footprints ? Cast<UMaterialInstanceDynamic>(Footprints->GetMaterial(nullptr)) : nullptr;
			float Detail = 0.f;
			if (!TestTrue(TEXT("Grass draws use the new surface map"),
				Grass && Grass->GetScalarParameterValue(TEXT("MeadowPigmentDetail"), Detail) && Detail > 0.f)) return false;
			Grass->SetScalarParameterValue(TEXT("OutdoorWindPreviewTime"), .65f);
			Camera->FOVAngle = 59.f;
			Camera->ShowFlags.SetTemporalAA(false);
			Camera->SetWorldLocationAndRotation(LitterEye, (LitterFocus - LitterEye).Rotation());
			World->SendAllEndOfFrameUpdates();
			Camera->CaptureScene();
			FlushRenderingCommands();
			if (GShaderCompilingManager) GShaderCompilingManager->FinishAllCompilation();
			if (bMeadowSoil)
			{
				TArray<UMaterialInstanceDynamic*> Ground;
				for (const auto* Block : Blocks)
					for (int32 Slot = 0; Slot < Block->TerrainMesh->GetNumMaterials(); ++Slot)
					{
						auto* MID = Cast<UMaterialInstanceDynamic>(Block->TerrainMesh->GetMaterial(Slot));
						float Soil = 0.f;
						if (MID && MID->GetScalarParameterValue(TEXT("OutdoorMeadowSoil"), Soil) && Soil > 0.f)
							Ground.AddUnique(MID);
					}
				if (!TestTrue(TEXT("Stock terrain has soil detail controls and decorative scatter"),
					!Ground.IsEmpty() && !SoilScatter.IsEmpty() && !AntMounds.IsEmpty())) return false;
				if (bMeadowSubstrate)
				{
					for (auto* MID : Ground)
					{
						float Enabled = 0.f;
						if (!TestTrue(TEXT("Meadow materials expose the near-field dirt control"),
							MID->GetScalarParameterValue(TEXT("OutdoorMeadowSubstrate"), Enabled) && Enabled > 0.f))
							return false;
						MID->SetScalarParameterValue(TEXT("OutdoorMeadowSubstrate"), 0.f);
					}
					TArray<FColor> Before, After;
					TestTrue(TEXT("Captures the prior soil with existing debris"),
						Save(TEXT("Substrate-Before"), LitterEye, LitterFocus, &Before));
					for (auto* MID : Ground) MID->SetScalarParameterValue(TEXT("OutdoorMeadowSubstrate"), 1.f);
					TestTrue(TEXT("Captures the new dirt with the same debris"),
						Save(TEXT("Substrate-After"), LitterEye, LitterFocus, &After));
					int32 Changed = 0;
					for (int32 Index = 0; Index < FMath::Min(Before.Num(), After.Num()); ++Index)
						if (FMath::Abs(int32(Before[Index].G) - After[Index].G) > 8) ++Changed;
					AddInfo(FString::Printf(TEXT("A1A3 near-field dirt changed %d pixels"), Changed));
					TestTrue(TEXT("The same A1A3 view visibly changes between blades"), Changed > 12000);
					return !HasAnyErrors();
				}
				TArray<FColor> Before, SoilOnly, After;
				for (auto* Mesh : SoilScatter) Mesh->SetVisibility(false);
				for (auto* Mesh : AntMounds) Mesh->SetVisibility(false);
				for (auto* MID : Ground) MID->SetScalarParameterValue(TEXT("OutdoorMeadowSoil"), 0.f);
				TestTrue(TEXT("Captures the previous soil at the exact A1A3 patch"),
					Save(TEXT("Soil-Before"), LitterEye, LitterFocus, &Before));
				for (auto* MID : Ground) MID->SetScalarParameterValue(TEXT("OutdoorMeadowSoil"), 1.f);
				TestTrue(TEXT("Captures the bare soil material change"), Save(TEXT("Soil-MaterialOnly"), LitterEye, LitterFocus, &SoilOnly));
				for (auto* Mesh : SoilScatter) Mesh->SetVisibility(true);
				for (auto* Mesh : AntMounds) Mesh->SetVisibility(true);
				TestTrue(TEXT("Captures the soil with nearby litter and pebbles"),
					Save(TEXT("Soil-After"), LitterEye, LitterFocus, &After));
				int32 SoilPixels = 0, DebrisPixels = 0;
				for (int32 Index = 0; Index < FMath::Min3(Before.Num(), SoilOnly.Num(), After.Num()); ++Index)
				{
					if (FMath::Abs(int32(Before[Index].G) - SoilOnly[Index].G) > 8) ++SoilPixels;
					if (FMath::Abs(int32(SoilOnly[Index].R) - After[Index].R) > 8) ++DebrisPixels;
				}
				AddInfo(FString::Printf(TEXT("A1A3 soil changed %d pixels, ground scatter changed %d"), SoilPixels, DebrisPixels));
				TestTrue(TEXT("The soil and ground scatter separately change the same view"), SoilPixels > 5000 && DebrisPixels > 180);
				FVector NestCenter = FVector::ZeroVector;
				double NestDistance = TNumericLimits<double>::Max();
				for (auto* Mesh : AntMounds)
					if (const auto* Section = Mesh->GetProcMeshSection(0))
						for (int32 Index = 0; Index < Section->ProcVertexBuffer.Num(); Index += 31)
						{
							const FVector P = Mesh->GetComponentTransform().TransformPosition(Section->ProcVertexBuffer[Index].Position);
							const double Distance = FVector::DistSquared2D(P, LitterFocus);
							if (Distance < NestDistance) { NestCenter = P; NestDistance = Distance; }
						}
				if (NestDistance < TNumericLimits<double>::Max())
				{
					FVector NestEye = NestCenter + FVector(35., -34., 76.);
					float NestFloor = 0.f;
					if (Dat->SampleOutdoorGroundZ(NestEye.X, NestEye.Y, 100.f, NestFloor)) NestEye.Z = NestFloor + 75.;
					Camera->FOVAngle = 48.f;
					TestTrue(TEXT("Captures an A1A3 ant mound"), Save(TEXT("Soil-AntMound"), NestEye, NestCenter));
				}
				return !HasAnyErrors();
			}
			TArray<FColor> Before, TextureOnly, After;
			for (auto* Mesh : Litter) Mesh->SetVisibility(false);
			Grass->SetScalarParameterValue(TEXT("MeadowPigmentDetail"), 0.f);
			TestTrue(TEXT("Captures the flat grass surface"), Save(TEXT("LeafLitter-Before"), LitterEye, LitterFocus, &Before));
			Grass->SetScalarParameterValue(TEXT("MeadowPigmentDetail"), 1.f);
			TestTrue(TEXT("Captures textured vegetation alone"), Save(TEXT("LeafLitter-TextureOnly"), LitterEye, LitterFocus, &TextureOnly));
			for (auto* Mesh : Litter) Mesh->SetVisibility(true);
			TestTrue(TEXT("Captures blade texture and fallen foliage"), Save(TEXT("LeafLitter-After"), LitterEye, LitterFocus, &After));
			int32 TextureChanges = 0, FallenChanges = 0;
			for (int32 Index = 0; Index < FMath::Min3(Before.Num(), TextureOnly.Num(), After.Num()); ++Index)
			{
				if (FMath::Abs(int32(Before[Index].G) - TextureOnly[Index].G) > 8) ++TextureChanges;
				if (FMath::Abs(int32(TextureOnly[Index].R) - After[Index].R) > 8) ++FallenChanges;
			}
			AddInfo(FString::Printf(TEXT("Meadow texture changed %d pixels, fallen foliage changed %d"), TextureChanges, FallenChanges));
			TestTrue(TEXT("Surface texture and fallen foliage separately change the render"), TextureChanges > 500 && FallenChanges > 120);
			return !HasAnyErrors();
		}
		TestTrue(TEXT("Captures A1A3 looking across the meadow"), Save(TEXT("A1A3-Vista"), VistaEye, VistaFocus));
		TestTrue(TEXT("Captures A1A3 at gameplay height"), Save(TEXT("A1A3-Downhill"), DownhillEye, DownhillFocus));
		return !HasAnyErrors();
	}

	if (ACEOutdoorStudy::IsGroundStudy())
	{
		const bool bMeadowCloseup = FParse::Param(FCommandLine::Get(), TEXT("ACEOutdoorMeadowCloseup"));
		const bool bGrassBudgetCheck = FParse::Param(FCommandLine::Get(), TEXT("ACEOutdoorGrassBudgetCheck"));
		// One stock landblock with authored samples of each DAT type or road overlay.
		const struct { uint8 Type; uint16 Block; uint8 Primary = 0xff; uint8 Secondary = 0xff; } Sites[] = {
			{0x00,0xF85D}, {0x01,0xEA45}, {0x02,0xB7C3}, {0x03,0xF3DA},
			{0x04,0x0E07}, {0x05,0x2CC3}, {0x06,0xCAEC}, {0x07,0x3E20},
			{0x08,0xD864}, {0x09,0xEA30}, {0x0A,0xF9DB}, {0x0B,0xCCE0},
			{0x0C,0xAC6E}, {0x0D,0xB074}, {0x0E,0xDB2D}, {0x0F,0xC0CE},
			{0x10,0xB2AD}, {0x11,0x9FBF}, {0x12,0xC8EA}, {0x13,0xC692}, {0x14,0xFEFE},
			{0x15,0xF981}, {0x16,0x0D07}, {0x17,0xCDE2}, {0x18,0x2AEF}, {0x19,0x0908},
			{0x1A,0xBBC7}, {0x1B,0x4AF2}, {0x1C,0xD4DF}, {0x1D,0x19BF},
			{0x1E,0x23B8}, {0x1F,0xF930}, {0x20,0x33D9},
			{0x21,0x4BE3,0x03,0x09}, // Lush grass to patchy grass.
			{0x22,0xF3DA,0x03,0x20}, // Authored road through lush grass.
			{0x23,0x1034,0x12,0x0A}, // Sand to shallow sea.
			{0x24,0xA1A3,0x01},     // Grassland reported as too sparse.
			{0x25,0x0F33,0x12}      // Shallow sea at the Ayan study's western edge.
		};
		bool bFoundGroundCover = false, bFoundRocks = false;
		for (const auto& Site : Sites)
		{
			if ((bMeadowCloseup || bGrassBudgetCheck) && Site.Type != 0x24) continue;
			const uint32 Id = uint32(Site.Block) << 16;
			const auto* Land = Dat->GetOrBuildLandblockMesh(Id, 100.f);
			if (!TestTrue(FString::Printf(TEXT("Loads stock terrain sample %02X"), Site.Type), Land && Land->bHasTerrain))
				continue;
			int32 Best = -1, CellX = 0, CellY = 0;
			const uint8 Primary = Site.Primary == 0xff ? Site.Type : Site.Primary;
			auto Matches = [](uint16 Sample, uint8 Type)
			{
				return Type == 0x20 ? (Sample & 3) != 0 : ((Sample >> 2) & 31) == Type;
			};
			for (int32 X = 0; X < 8; ++X)
				for (int32 Y = 0; Y < 8; ++Y)
				{
					int32 Matched = 0, Secondary = 0;
					for (int32 DX = 0; DX <= 1; ++DX)
						for (int32 DY = 0; DY <= 1; ++DY)
						{
							const uint16 Sample = Land->Terrain[(X + DX) * 9 + Y + DY];
							Matched += Matches(Sample, Primary);
							Secondary += Matches(Sample, Site.Secondary);
						}
					const int32 Mixed = Site.Secondary == 0x20 ? FMath::Min(Secondary, 4 - Secondary) : Secondary;
					const int32 Count = Site.Secondary == 0xff ? Matched : FMath::Min(Matched, Mixed);
					const int32 Score = Count * 32 - FMath::Abs(X * 2 - 7) - FMath::Abs(Y * 2 - 7);
					if (Count && Score > Best) { Best = Score; CellX = X; CellY = Y; }
				}
			if (!TestTrue(FString::Printf(TEXT("Finds the authored ground type %02X"), Site.Type), Best > 0))
				continue;
			auto* Block = World->SpawnActor<AACELandblockActor>();
			if (Block->LoadLandblock(Id, 100.f, false))
			{
				TArray<AACELandblockActor*> VisibleBlocks{ Block };
				if (Site.Type == 0x23 || Site.Type == 0x25)
				{
					for (int32 Y = -1; Y <= 1; ++Y)
						for (int32 X = -1; X <= 1; ++X)
						{
							if (!X && !Y) continue;
							const uint32 NeighborId = (uint32(int32(Id >> 24) + X) << 24) |
								(uint32(int32((Id >> 16) & 255) + Y) << 16);
							const auto* NeighborLand = Dat->GetOrBuildLandblockMesh(NeighborId, 100.f);
							if (!NeighborLand || !NeighborLand->bHasTerrain) continue;
							auto* Neighbor = World->SpawnActor<AACELandblockActor>();
							if (Neighbor->LoadLandblock(NeighborId, 100.f, false)) VisibleBlocks.Add(Neighbor);
							else Neighbor->Destroy();
						}
				}
				TArray<UMaterialInstanceDynamic*> Materials;
				for (const auto* Visible : VisibleBlocks)
				{
					for (int32 Slot = 0; Slot < Visible->TerrainMesh->GetNumMaterials(); ++Slot)
					{
						auto* MID = Cast<UMaterialInstanceDynamic>(Visible->TerrainMesh->GetMaterial(Slot));
						float Enabled = 0.f;
						if (MID && MID->GetScalarParameterValue(TEXT("OutdoorGroundStudy"), Enabled) && Enabled > 0.f)
							Materials.AddUnique(MID);
					}
				}
				if (TestTrue(FString::Printf(TEXT("Loads terrain weights for %02X"), Site.Type), !Materials.IsEmpty()))
				{
					FVector Focus(CellX * 24. + 12., CellY * 24. + 12., 0.);
					FVector Eye(Focus.X + (CellX >= 4 ? 9. : -9.), Focus.Y - 8., 0.);
					if (Site.Type == 0x21) Eye = FMath::Lerp(Focus, Eye, .66);
					float Floor = 0.f, EyeFloor = 0.f;
					FACELandblockMeshBuilder::SampleHeightAc(*Land, Focus.X, Focus.Y, Floor);
					FACELandblockMeshBuilder::SampleHeightAc(*Land, Eye.X, Eye.Y, EyeFloor);
					Focus.Z = Floor;
					Eye.Z = FMath::Max(Floor, EyeFloor) + (Site.Type == 0x21 ? 2.35 : 3.5);
					if (Site.Type == 0x23)
					{
						Eye = FVector(75., 174., 7.5);
						Focus = FVector(56., 178., 0.);
					}
					else if (Site.Type == 0x24)
					{
						Eye = FVector(55.43, 100.11, 95.5);
						Focus = FVector(60., 107., 91.8);
					}
					else if (Site.Type == 0x25)
					{
						Eye = FVector(6.22, 139.51, 4.2);
						Focus = FVector(0., 147., 0.);
					}
					const FVector EyeWorld = ToWorld(*Block, Eye), FocusWorld = ToWorld(*Block, Focus);
					ACEOutdoorVegetation::BuildForView(*Block, *Dat, EyeWorld);
					TArray<UProceduralMeshComponent*> Decoration;
					int32 CoverTriangles = 0, RockTriangles = 0;
					for (auto* Mesh : TInlineComponentArray<UProceduralMeshComponent*>(Block))
					{
						const bool bGroundCover = Mesh->ComponentHasTag(TEXT("ACEOutdoorGroundVegetation"));
						const bool bRocks = Mesh->ComponentHasTag(TEXT("ACEOutdoorGroundRocks"));
						if (!bGroundCover && !bRocks) continue;
						TestTrue(TEXT("Decorative relief is outside the collision path"),
							Mesh->GetCollisionEnabled() == ECollisionEnabled::NoCollision);
						bFoundGroundCover |= bGroundCover;
						bFoundRocks |= bRocks;
						for (int32 Section = 0; Section < Mesh->GetNumSections(); ++Section)
							if (const auto* Geometry = Mesh->GetProcMeshSection(Section))
								(bRocks ? RockTriangles : CoverTriangles) += Geometry->ProcIndexBuffer.Num() / 3;
						Decoration.Add(Mesh);
					}
					AddInfo(FString::Printf(TEXT("Outdoor relief %02X: %d ground cover triangles, %d stone triangles"),
						Site.Type, CoverTriangles, RockTriangles));
					FAssetCompilingManager::Get().FinishAllCompilation();
					if (bGrassBudgetCheck)
					{
						if (GShaderCompilingManager) GShaderCompilingManager->FinishAllCompilation();
						Camera->SetWorldLocationAndRotation(EyeWorld, (FocusWorld - EyeWorld).Rotation());
						World->SendAllEndOfFrameUpdates();
						Camera->CaptureScene();
						FlushRenderingCommands();
						if (GShaderCompilingManager) GShaderCompilingManager->FinishAllCompilation();
						auto* GameplayBlock = World->SpawnActor<AACELandblockActor>();
						if (!TestTrue(TEXT("Loads a fresh landblock for gameplay streaming"), GameplayBlock->LoadLandblock(Id, 100.f, false)))
							return false;
						ACEOutdoorVegetation::Attach(*GameplayBlock, *Dat);
						auto* Vegetation = GameplayBlock->FindComponentByClass<UACEOutdoorVegetationComponent>();
						if (!TestNotNull(TEXT("Attaches gameplay vegetation streaming"), Vegetation)) return false;
						for (int32 Frame = 0; Frame < 64; ++Frame)
						{
							++GFrameCounter;
							World->Tick(LEVELTICK_All, 1.f / 60.f);
							Vegetation->UpdateForView(EyeWorld, 1);
						}
						int32 StreamedTriangles = 0;
						for (auto* Mesh : TInlineComponentArray<UProceduralMeshComponent*>(GameplayBlock))
							if (Mesh->ComponentHasTag(TEXT("ACEOutdoorGroundVegetation")))
								if (const auto* Section = Mesh->GetProcMeshSection(0))
									StreamedTriangles += Section->ProcIndexBuffer.Num() / 3;
						AddInfo(FString::Printf(TEXT("A1A3 grass budget: %d streamed triangles / %d with full detail"),
							StreamedTriangles, CoverTriangles));
						TestTrue(TEXT("Runtime grass remains visible and sheds distant clover detail"),
							StreamedTriangles > 0 && StreamedTriangles < CoverTriangles);
						return !HasAnyErrors();
					}
					if (bMeadowCloseup)
					{
						if (GShaderCompilingManager) GShaderCompilingManager->FinishAllCompilation();
						TArray<FVector> Fescue, Clover, Plantain;
						for (auto* Mesh : Decoration)
						{
							const auto Collect = [&](int32 Section, int32 VerticesPerPlant, TArray<FVector>& Plants)
							{
								if (const auto* Data = Mesh->GetProcMeshSection(Section))
									for (int32 I = 0; I < Data->ProcVertexBuffer.Num(); I += VerticesPerPlant)
									{
										const FVector P = Mesh->GetComponentTransform().TransformPosition(Data->ProcVertexBuffer[I].Position);
										if (FVector::DistSquared2D(P, EyeWorld) < FMath::Square(700.)) Plants.Add(P);
									}
							};
							Collect(1, 25, Fescue);
							Collect(2, 128, Clover);
							Collect(3, 45, Plantain);
						}
						double BestScore = TNumericLimits<double>::Max();
						FVector ChosenClover, ChosenFescue, ChosenPlantain;
						for (const FVector& C : Clover)
							for (const FVector& F : Fescue)
							{
								const double Distance = FVector::Dist2D(C, F);
								if (Distance < 30. || Distance > 98.) continue;
								for (const FVector& W : Plantain)
								{
									const double WeedDistance = FVector::Dist2D(C, W);
									if (WeedDistance < 30. || WeedDistance > 112.) continue;
									const double Score = FMath::Abs(Distance - 54.) + .6 * FMath::Abs(WeedDistance - 73.) +
										.06 * FVector::Dist2D(C, EyeWorld);
									if (Score >= BestScore) continue;
									BestScore = Score;
									ChosenClover = C;
									ChosenFescue = F;
									ChosenPlantain = W;
								}
							}
						if (!TestTrue(TEXT("Finds a nearby patch with fescue, clover and plantain"), BestScore < TNumericLimits<double>::Max()))
							return false;
						const FVector Center = (ChosenClover + ChosenFescue + ChosenPlantain) / 3.;
						const FVector Between = (ChosenFescue - ChosenClover).GetSafeNormal2D();
						const FVector Across(-Between.Y, Between.X, 0.);
						const double Side = FVector::DotProduct(ChosenPlantain - Center, Across) < 0. ? 1. : -1.;
						const FVector CloseEye = Center + Side * Across * 145. + FVector(0., 0., 98.);
						const FVector CloseFocus = Center + FVector(0., 0., 11.);
						Camera->FOVAngle = 53.f;
						World->Tick(LEVELTICK_All, 1.f / 60.f);
						Camera->SetWorldLocationAndRotation(CloseEye, (CloseFocus - CloseEye).Rotation());
						World->SendAllEndOfFrameUpdates();
						Camera->CaptureScene();
						FlushRenderingCommands();
						if (GShaderCompilingManager) GShaderCompilingManager->FinishAllCompilation();
						if (FParse::Param(FCommandLine::Get(), TEXT("ACEOutdoorMeadowFootprints")))
						{
							auto* Trail = World->GetSubsystem<UACEMeadowFootprints>();
							auto* Material = Trail ? Cast<UMaterialInstanceDynamic>(Trail->GetMaterial(nullptr)) : nullptr;
							if (!TestNotNull(TEXT("Meadow shares its local footprint material"), Material)) return false;
							Material->SetScalarParameterValue(TEXT("OutdoorWindPreviewTime"), .65f);
							Camera->ShowFlags.SetTemporalAA(false);
							auto* Walker = World->SpawnActor<AActor>();
							auto Walk = [&](double Along, bool bGrounded)
							{
								FVector Feet = Center + Between * Along;
								float Floor = 0.f;
								if (!Dat->SampleOutdoorGroundZ(Feet.X, Feet.Y, 100.f, Floor)) return false;
								Feet.Z = Floor;
								World->Tick(LEVELTICK_All, .18f);
								Trail->Sample(Feet, bGrounded, Walker, *Dat);
								return true;
							};
							TArray<FColor> Before, After, Recovered;
							TestTrue(TEXT("Captures untracked grass"), Save(TEXT("Footprints-Before"), CloseEye, CloseFocus, &Before));
							Walk(-112., false);
							Walk(-52., false);
							FLinearColor Contact = FLinearColor::Transparent;
							Material->GetVectorParameterValue(TEXT("MeadowStep0"), Contact);
							TestEqual(TEXT("An airborne player leaves no meadow print"), Contact.A, 0.f);
							for (int32 Step = 0; Step < 5; ++Step)
								TestTrue(TEXT("Samples trail contacts on stock ground"), Walk(-136. + Step * 56., true));
							Material->GetVectorParameterValue(TEXT("MeadowStep0"), Contact);
							TestTrue(TEXT("Grounded steps leave a short-lived contact"), Contact.A > .5f);
							TestTrue(TEXT("Captures flattened grass"), Save(TEXT("Footprints-After"), CloseEye, CloseFocus, &After));
							for (int32 Frame = 0; Frame < 26; ++Frame) Walk(88., true);
							Material->GetVectorParameterValue(TEXT("MeadowStep0"), Contact);
							TestEqual(TEXT("Grass contact expires after recovery"), Contact.A, 0.f);
							TestTrue(TEXT("Captures recovered grass"), Save(TEXT("Footprints-Recovered"), CloseEye, CloseFocus, &Recovered));
							int32 Flattened = 0, Residual = 0;
							for (int32 Index = 0; Index < FMath::Min3(Before.Num(), After.Num(), Recovered.Num()); ++Index)
							{
								if (FMath::Abs(int32(Before[Index].G) - After[Index].G) > 9) ++Flattened;
								if (FMath::Abs(int32(Before[Index].G) - Recovered[Index].G) > 9) ++Residual;
							}
							AddInfo(FString::Printf(TEXT("Meadow footprints: %d changed pixels, %d after recovery"), Flattened, Residual));
							TestTrue(TEXT("Flattening is visible and fades during recovery"), Flattened > 300 && Residual < Flattened / 3);
							return !HasAnyErrors();
						}
						if (FParse::Param(FCommandLine::Get(), TEXT("ACEOutdoorMeadowWind")))
						{
							UMaterialInstanceDynamic* Wind = nullptr;
							float PreviewTime = 0.f;
							bool bHasAnchors = false, bHasFlexibleTips = false;
							for (auto* Mesh : Decoration)
							{
								if (!Mesh->ComponentHasTag(TEXT("ACEOutdoorGroundVegetation"))) continue;
								auto* Base = Mesh->GetMaterial(0);
								if (!Base || !Base->GetScalarParameterValue(TEXT("OutdoorWindPreviewTime"), PreviewTime)) continue;
								if (!Wind)
								{
									Wind = Cast<UMaterialInstanceDynamic>(Base);
									if (!Wind) Wind = UMaterialInstanceDynamic::Create(Base, Camera);
								}
								for (int32 Slot = 0; Slot < Mesh->GetNumSections(); ++Slot)
								{
									if (const auto* Section = Mesh->GetProcMeshSection(Slot))
										for (const auto& Vertex : Section->ProcVertexBuffer)
										{
											bHasAnchors |= Vertex.Color.A == 0;
											bHasFlexibleTips |= Vertex.Color.A >= 96;
										}
									Mesh->SetMaterial(Slot, Wind);
								}
							}
							if (!TestNotNull(TEXT("Meadow has an animated wind material"), Wind)) return false;
							TestTrue(TEXT("Meadow meshes have anchored roots and flexible tips"), bHasAnchors && bHasFlexibleTips);
							Camera->ShowFlags.SetTemporalAA(false);
							TArray<FColor> First, Later;
							constexpr int32 Frames = 36;
							for (int32 Frame = 0; Frame < Frames; ++Frame)
							{
								// Set the material clock so capture speed does not affect gust motion.
								Wind->SetScalarParameterValue(TEXT("OutdoorWindPreviewTime"), Frame / 12.f);
								if (!TestTrue(TEXT("Captures a grass wind frame"),
									Save(FString::Printf(TEXT("Meadow-wind-%02d"), Frame), CloseEye, CloseFocus,
										Frame == 0 ? &First : Frame == Frames / 2 ? &Later : nullptr)))
									return false;
							}
							int32 MovedPixels = 0;
							for (int32 Index = 0; Index < FMath::Min(First.Num(), Later.Num()); ++Index)
							{
								const FColor A = First[Index], B = Later[Index];
								if (FMath::Abs(int32(A.G) - B.G) > 12) ++MovedPixels;
							}
							AddInfo(FString::Printf(TEXT("Meadow wind changed %d visible pixels"), MovedPixels));
							TestTrue(TEXT("Meadow wind moves visible foliage in the render"), MovedPixels > 600);
						}
						for (int32 Pass = 0; Pass < 2; ++Pass)
						{
							for (auto* Mesh : Decoration)
								for (int32 Section = 1; Section < Mesh->GetNumSections(); ++Section)
									Mesh->SetMeshSectionVisible(Section, Pass != 0);
							TestTrue(TEXT("Captures the same A1A3 patch with meadow plants toggled"),
								Save(FString::Printf(TEXT("Meadow-close-%d"), Pass), CloseEye, CloseFocus));
							TestTrue(TEXT("Captures a tighter view of the same clover and fescue"),
								Save(FString::Printf(TEXT("Meadow-detail-%d"), Pass),
									ChosenClover + Side * Across * 76. + FVector(0., 0., 64.),
									FMath::Lerp(ChosenClover, ChosenFescue, .32) + FVector(0., 0., 12.)));
						}
						return !HasAnyErrors();
					}
					auto SetEnabled = [&](bool bEnabled)
					{
						for (auto* MID : Materials) MID->SetScalarParameterValue(TEXT("OutdoorGroundStudy"), bEnabled ? 1.f : 0.f);
						if (Site.Type == 0x25 && ACEOutdoorStudy::IsWaterDepthStudy())
							for (auto* MID : Materials) MID->SetScalarParameterValue(TEXT("OutdoorStudy"), bEnabled ? 1.f : 0.f);
						for (auto* Mesh : Decoration) Mesh->SetVisibility(bEnabled);
					};
					for (int32 Pass = 0; Pass < 2; ++Pass)
					{
						SetEnabled(Pass != 0);
						TestTrue(TEXT("Captures ground comparison"), Save(
							FString::Printf(TEXT("Ground-%02X-%d"), Site.Type, Pass), EyeWorld, FocusWorld));
					}
					if ((Site.Type == 0x21 || Site.Type == 0x23) &&
						FParse::Param(FCommandLine::Get(), TEXT("ACEOutdoorReliefClips")))
					{
						for (int32 Frame = 0; Frame < 24; ++Frame)
						{
							World->Tick(LEVELTICK_All, 1.f / 15.f);
							const FVector Move(0., (Frame - 12) * 17., 0.);
							for (int32 Pass = 0; Pass < 2; ++Pass)
							{
								SetEnabled(Pass != 0);
								TestTrue(TEXT("Captures the matched outdoor motion"),
									Save(FString::Printf(TEXT("Motion-%02X-%d-%02d"), Site.Type, Pass, Frame),
										EyeWorld + Move, FocusWorld + Move));
							}
						}
					}
				}
				for (auto* Visible : VisibleBlocks)
					if (Visible != Block) Visible->Destroy();
			}
			else AddError(FString::Printf(TEXT("Could not load terrain actor for %04X"), Site.Block));
			Block->Destroy();
		}
		TestTrue(TEXT("Stock vegetated terrain generated visible ground cover"), bFoundGroundCover);
		TestTrue(TEXT("Stock rocky terrain generated embedded stones"), bFoundRocks);
	}

	if (ACEOutdoorBushStudy::IsEnabled())
	{
		Sun->SetActorRotation(FRotator(-32., 110., 0.));
		Fill->SetActorRotation(FRotator(-42., -45., 0.));
		Fill->GetComponent()->SetIntensity(3.3f);
		Camera->FOVAngle = 48.f;
		struct FBushShot { const TCHAR* Name; FVector Eye; FVector Focus; };
		const FBushShot Hoshino[] = {
			{TEXT("Purple"), FVector(110.6, 111.95, 79.40), FVector(112.29, 114.60, 77.45)},
			{TEXT("Yellow"), FVector(79.5, 120.65, 80.0), FVector(80.76, 122.70, 78.72)},
			{TEXT("Pink"), FVector(51.6, 64.05, 85.25), FVector(52.71, 66.36, 84.0)}
		};
		const FBushShot Woody[] = {
			{TEXT("Woody"), FVector(124.05, 101.65, 19.38), FVector(125.44, 104.16, 18.0)}
		};
		auto CaptureBushes = [&](uint32 Id, TConstArrayView<FBushShot> Shots)
		{
			if (!Dat->GetOrBuildLandblockMesh(Id, 100.f)) return false;
			auto* Block = World->SpawnActor<AACELandblockActor>();
			ON_SCOPE_EXIT { Block->Destroy(); };
			if (!TestTrue(TEXT("Loads the stock shrub site"), Block->LoadLandblock(Id, 100.f, true))) return false;
			Block->SceneryPerTick = 64;
			for (int32 Frame = 0; Frame < 550 && !Block->IsSceneryComplete(); ++Frame)
			{
				++GFrameCounter;
				Dat->Tick(1.f / 60.f);
				Block->Tick(1.f / 60.f);
				FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread);
				FPlatformProcess::SleepNoStats(.005f);
			}
			FAssetCompilingManager::Get().FinishAllCompilation();
			TInlineComponentArray<UInstancedStaticMeshComponent*> Instances(Block);
			TMap<UMaterialInstanceDynamic*, float> Bushes;
			for (auto* Instance : Instances)
				for (int32 Slot = 0; Slot < Instance->GetNumMaterials(); ++Slot)
				{
					auto* MID = Cast<UMaterialInstanceDynamic>(Instance->GetMaterial(Slot));
					float Species = 0.f;
					if (MID && MID->GetScalarParameterValue(ACEOutdoorBushStudy::SpeciesParameter, Species) && Species > 0.f)
						Bushes.Add(MID, Species);
				}
			if (!TestTrue(TEXT("Stock bush instances received species shading"), !Bushes.IsEmpty())) return false;
			for (int32 Pass = 0; Pass < 2; ++Pass)
			{
				for (const auto& Pair : Bushes)
					Pair.Key->SetScalarParameterValue(ACEOutdoorBushStudy::SpeciesParameter, Pass ? Pair.Value : 0.f);
				for (const auto& Shot : Shots)
					TestTrue(TEXT("Captures the matched bush comparison"), Save(
						FString::Printf(TEXT("Bush-%s-%d"), Shot.Name, Pass),
						ToWorld(*Block, Shot.Eye), ToWorld(*Block, Shot.Focus)));
			}
			return true;
		};
		if (!CaptureBushes(ACEOutdoorStudy::DefaultBlock, Hoshino) || !CaptureBushes(0x0E340000u, Woody)) return false;
	}
	return true;
}
#endif
