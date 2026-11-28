#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/ScopeExit.h"
#include "ACECharacterAppearanceComponent.h"
#include "ACEDatSubsystem.h"
#include "ACELandblockActor.h"
#include "ACEOutdoorStudy.h"
#include "Async/TaskGraphInterfaces.h"
#include "Dat/ACELandblockMeshBuilder.h"
#include "AssetCompilingManager.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/SceneCaptureComponent2D.h"
#include "Components/SkyAtmosphereComponent.h"
#include "Engine/DirectionalLight.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/World.h"
#include "ImageUtils.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "ProceduralMeshComponent.h"
#include "RenderingThread.h"
#include "ShaderCompiler.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEOutdoorStudyTest, "ACE.Rendering.OutdoorStudy",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FACEOutdoorStudyTest::RunTest(const FString&)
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
	if (!TestTrue(TEXT("Loads stock DATs"), Dat->LoadDatDirectory(Directory))) return false;
	if (FParse::Param(FCommandLine::Get(), TEXT("ACEWorldWaterTests")))
	{
		if (!TestTrue(TEXT("Worldwide contacts require the depth-water option"), ACEOutdoorStudy::IsWaterDepthStudy()))
			return false;
		for (const bool bDeep : {false, true})
		{
			const FString Label = bDeep ? TEXT("Deep wake") : TEXT("Shallow ripple");
			bool bEmitted = false;
			// These landblocks sit outside the 1034 study mask.
			for (const uint32 Id : {0x0F330000u, 0x12330000u, 0x11320000u, 0x12340000u, 0x0E330000u, 0x0F320000u})
			{
				const auto* Land = Dat->GetOrBuildLandblockMesh(Id, 100.f);
				if (!Land || !Land->bHasTerrain) continue;
				TOptional<FVector2D> Start;
				auto Matches = [Land, bDeep](float X, float Y)
				{
					const float Depth = FACELandblockMeshBuilder::GetWaterDepthAc(*Land, X, Y);
					return bDeep ? Depth >= .40f : Depth > 0.f && Depth < .40f;
				};
				for (float Y = 1.f; Y < 192.f && !Start; Y += 2.f)
					for (float X = 1.f; X < 190.f; X += 2.f)
						if (Matches(X, Y) && Matches(X + 1.f, Y))
						{
							Start = FVector2D(X, Y);
							break;
						}
				if (!Start) continue;
				auto* Remote = World->SpawnActor<AACELandblockActor>();
				if (!Remote->LoadLandblock(Id, 100.f, true))
				{
					Remote->Destroy();
					continue;
				}
				auto* Walker = World->SpawnActor<AActor>();
				const double Now = World->GetTimeSeconds();
				for (const double Distance : {0., 1.})
				{
					FVector Feet = Remote->GetActorLocation() +
						FACEPosition::AceVectorToUnreal(FVector(Start->X + Distance, Start->Y, 0.), 100.f);
					float Ground = 0.f;
					if (!Dat->SampleOutdoorGroundZ(Feet.X, Feet.Y, 100.f, Ground)) continue;
					Feet.Z = Ground;
					FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread);
					World->Tick(LEVELTICK_All, .25f);
					Dat->SampleFauxWaterFootsteps(Feet, true, Walker);
				}
				for (int32 Slot = 0; Slot < Remote->TerrainMesh->GetNumMaterials(); ++Slot)
				{
					const auto* Material = Cast<UMaterialInstanceDynamic>(Remote->TerrainMesh->GetMaterial(Slot));
					if (!Material) continue;
					for (const TCHAR* Name : ACEOutdoorStudy::FootstepParameters)
					{
						FLinearColor Stamp;
						if (Material->GetVectorParameterValue(FMaterialParameterInfo(FName(Name)), Stamp) &&
							Stamp.B > Now + 1. && (Stamp.A >= 1.f) == bDeep)
							bEmitted = true;
					}
				}
				Walker->Destroy();
				if (bEmitted)
				{
					AddInfo(FString::Printf(TEXT("%s from stock landblock %04X"), *Label, Id >> 16));
					break;
				}
				Remote->Destroy();
			}
			TestTrue(*FString::Printf(TEXT("%s reaches a water material outside 1034"), *Label), bEmitted);
		}
		return !HasAnyErrors();
	}
	if (ACEOutdoorStudy::IsWaterStudy())
	{
		const bool bDepthStudy = ACEOutdoorStudy::IsWaterDepthStudy();
		const uint32 Cell = ACEOutdoorStudy::WaterBlock();
		const auto* Land = Dat->GetOrBuildLandblockMesh(Cell, 100.f);
		if (!TestTrue(TEXT("Loads the stock water study site"), Land && Land->bHasTerrain)) return false;
		if (bDepthStudy)
		{
			const auto Depth = [Land](float X) { return FACELandblockMeshBuilder::GetWaterDepthAc(*Land, X, 180.f); };
			if (!TestTrue(TEXT("The site has dry ground, shallow water, and a fully flooded cell"),
				Depth(84.f) == 0.f && FMath::IsNearlyEqual(Depth(65.f), .1f) &&
				FMath::IsNearlyEqual(Depth(53.f), .45f) && FMath::IsNearlyEqual(Depth(35.f), .9f)))
				return false;
		}
		TArray<AACELandblockActor*> Blocks;
		AACELandblockActor* Basin = nullptr;
		for (int32 Y = -1; Y <= 1; ++Y)
			for (int32 X = -1; X <= 1; ++X)
			{
				const uint32 Id = (uint32(int32(Cell >> 24) + X) << 24) |
					(uint32(int32((Cell >> 16) & 0xff) + Y) << 16);
				const auto* Neighbor = Dat->GetOrBuildLandblockMesh(Id, 100.f);
				if (!Neighbor || !Neighbor->bHasTerrain || Neighbor->Sections.IsEmpty()) continue;
				auto* Block = World->SpawnActor<AACELandblockActor>();
				if (Block->LoadLandblock(Id, 100.f, Id == Cell))
				{
					Blocks.Add(Block);
					if (Id == Cell) Basin = Block;
				}
				else Block->Destroy();
			}
		if (!TestTrue(TEXT("Builds the basin through the stock terrain path"), Basin != nullptr && Blocks.Num() > 1)) return false;
		for (int32 Tick = 0; Tick < 300 && !Basin->IsSceneryComplete(); ++Tick)
		{
			++GFrameCounter;
			Dat->Tick(1.f / 60.f);
			Basin->Tick(1.f / 60.f);
			FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread);
			FPlatformProcess::SleepNoStats(.004f);
		}
		TArray<UMaterialInstanceDynamic*> Materials;
		for (auto* Block : Blocks)
			for (int32 Slot = 0; Slot < Block->TerrainMesh->GetNumMaterials(); ++Slot)
			{
				auto* MID = Cast<UMaterialInstanceDynamic>(Block->TerrainMesh->GetMaterial(Slot));
				float Phase = 0.f;
				if (MID && MID->GetScalarParameterValue(TEXT("OutdoorWaterPhase"), Phase)) Materials.AddUnique(MID);
			}
		if (!TestTrue(TEXT("Loads opt-in water shading with the DAT bank mask"), !Materials.IsEmpty())) return false;

		const auto ToWorld = [Basin](double X, double Y, double Z)
		{
			return Basin->GetActorLocation() + FACEPosition::AceVectorToUnreal(FVector(X,Y,Z), 100.f);
		};
		auto Probe = [&](double X, double Y)
		{
			FHitResult Hit;
			FCollisionQueryParams Query;
			TInlineComponentArray<UPrimitiveComponent*> Components(Basin);
			for (auto* Component : Components)
				if (Component != Basin->TerrainMesh) Query.AddIgnoredComponent(Component);
			World->LineTraceSingleByChannel(Hit, ToWorld(X,Y,70), ToWorld(X,Y,-20), ECC_Pawn, Query);
			return Hit;
		};
		const FVector2D Floor = bDepthStudy ? FVector2D(35, 180) : FVector2D(98, 114);
		const FVector2D Bank = bDepthStudy ? FVector2D(84, 180) : FVector2D(162, 138);
		auto FloorBefore = Probe(Floor.X, Floor.Y), BankBefore = Probe(Bank.X, Bank.Y);
		for (int32 Tick = 0; Tick < 180 && (!FloorBefore.bBlockingHit || !BankBefore.bBlockingHit); ++Tick)
		{
			FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread);
			World->Tick(LEVELTICK_All, 1.f / 60.f);
			FloorBefore = Probe(Floor.X, Floor.Y);
			BankBefore = Probe(Bank.X, Bank.Y);
			FPlatformProcess::SleepNoStats(.004f);
		}
		const bool bHasCollision = TestTrue(TEXT("Records the stock water and bank hit surfaces"),
			FloorBefore.GetComponent() == Basin->TerrainMesh && BankBefore.GetComponent() == Basin->TerrainMesh);

		auto* Sun = World->SpawnActor<ADirectionalLight>();
		Sun->SetActorRotation(FRotator(-43., 34., 0.));
		Sun->GetComponent()->SetMobility(EComponentMobility::Movable);
		Sun->GetComponent()->SetIntensity(4.1f);
		Sun->GetComponent()->SetAtmosphereSunLight(true);
		auto* Fill = World->SpawnActor<ADirectionalLight>();
		Fill->SetActorRotation(FRotator(-52., -135., 0.));
		Fill->GetComponent()->SetMobility(EComponentMobility::Movable);
		Fill->GetComponent()->SetIntensity(2.1f);
		Fill->GetComponent()->SetCastShadows(false);
		World->SpawnActor<ASkyAtmosphere>();

		auto* Holder = World->SpawnActor<AActor>();
		auto* Capture = NewObject<USceneCaptureComponent2D>(Holder);
		auto* Target = NewObject<UTextureRenderTarget2D>(Capture);
		Target->InitAutoFormat(1100, 720);
		Capture->TextureTarget = Target;
		Capture->CaptureSource = SCS_FinalColorLDR;
		Capture->bCaptureEveryFrame = false;
		Capture->bCaptureOnMovement = false;
		Capture->FOVAngle = 68.f;
		Capture->PostProcessSettings.bOverride_AutoExposureMethod = true;
		Capture->PostProcessSettings.AutoExposureMethod = AEM_Manual;
		Capture->PostProcessSettings.bOverride_AutoExposureBias = true;
		Capture->PostProcessSettings.AutoExposureBias = 1.f;
		Capture->PostProcessSettings.bOverride_AutoExposureApplyPhysicalCameraExposure = true;
		Capture->PostProcessSettings.AutoExposureApplyPhysicalCameraExposure = false;
		Capture->RegisterComponentWithWorld(World);
		FAssetCompilingManager::Get().FinishAllCompilation();
		if (GShaderCompilingManager) GShaderCompilingManager->FinishAllCompilation();
		auto Save = [&](const TCHAR* Name, const FVector& Eye, const FVector& TargetPos)
		{
			Capture->SetWorldLocationAndRotation(Eye, (TargetPos - Eye).Rotation());
			World->SendAllEndOfFrameUpdates();
			Capture->CaptureScene();
			FlushRenderingCommands();
			TArray<FColor> Pixels;
			if (!Target->GameThread_GetRenderTargetResource()->ReadPixels(Pixels)) return false;
			for (auto& P : Pixels) P.A = 255;
			TArray64<uint8> PNG;
			FImageUtils::PNGCompressImageArray(1100, 720, Pixels, PNG);
			return FFileHelper::SaveArrayToFile(PNG, *(Output / Name));
		};
		auto Set = [&](float Enabled, float Phase)
		{
			for (auto* MID : Materials)
			{
				MID->SetScalarParameterValue(TEXT("OutdoorStudy"), Enabled);
				MID->SetScalarParameterValue(TEXT("OutdoorWaterPhase"), Phase);
			}
		};
		const FVector Eye = bDepthStudy ? ToWorld(79, 175, 11.5) : ToWorld(105, 38, 12.3);
		const FVector Focus = bDepthStudy ? ToWorld(52, 180, 0) : ToWorld(90, 116, 2.4);
		Set(0.f, .4f);
		if (!TestTrue(TEXT("Captures the stock water"), Save(TEXT("FauxWater-Before.png"), Eye, Focus))) return false;
		Set(1.f, .4f);
		if (!TestTrue(TEXT("Captures the opt-in water"), Save(TEXT("FauxWater-After.png"), Eye, Focus))) return false;
		const auto FloorAfter = Probe(Floor.X, Floor.Y), BankAfter = Probe(Bank.X, Bank.Y);
		auto Same = [](const FHitResult& A, const FHitResult& B)
		{
			return A.bBlockingHit == B.bBlockingHit && A.GetComponent() == B.GetComponent() &&
				A.ImpactPoint.Equals(B.ImpactPoint, .1);
		};
		TestTrue(TEXT("The waterbed and bank still hit the same points"),
			bHasCollision && Same(FloorBefore, FloorAfter) && Same(BankBefore, BankAfter));
		if (bDepthStudy)
		{
			if (FParse::Param(FCommandLine::Get(), TEXT("ACEWaterRunCapture")))
			{
				auto* Runner = World->SpawnActor<AActor>();
				auto* Root = NewObject<USceneComponent>(Runner);
				Runner->SetRootComponent(Root);
				Root->RegisterComponent();
				auto* Appearance = NewObject<UACECharacterAppearanceComponent>(Runner);
				Appearance->RegisterComponent();
				Appearance->bUseWorldLighting = true;
				FACEWorldObject Player;
				Player.SetupId = 0x02000001;
				Player.MotionTableId = 0x09000001;
				Player.Position.CellId = Cell | 0x20;
				Player.bIsPlayer = Player.bIsSelf = true;
				if (!TestTrue(TEXT("Loads the stock running avatar"), Appearance->ApplyWorldObject(Player, 100.f, false)))
					return false;
				Appearance->SetPreviewCapture(true);
				Appearance->SetPartsCastShadow(true);
				Appearance->SetComponentTickEnabled(false);
				Appearance->SetLocomotionInput(1.f, 0.f, true);
				FAssetCompilingManager::Get().FinishAllCompilation();
				if (GShaderCompilingManager) GShaderCompilingManager->FinishAllCompilation();

				FACEPosition Heading;
				Heading.SetAceFacingFromUnrealDir2D(FVector::ForwardVector);
				Capture->FOVAngle = 56.f;
				bool bSawRings = false, bSawStream = false, bMovedLimbs = false;
				FTransform InitialLeg;
				constexpr float Step = 1.f / 20.f;
				for (int32 Frame = 0; Frame < 144; ++Frame)
				{
					const double X = 84. - Frame * Step * 7.;
					const double Y = 180.;
					FVector Feet = ToWorld(X, Y, 0.);
					float Support = 0.f;
					if (!Dat->SampleOutdoorGroundZ(Feet.X, Feet.Y, 100.f, Support)) return false;
					Feet.Z = Support;
					Runner->SetActorLocationAndRotation(Feet, Heading.ToUnrealQuat());

					++GFrameCounter;
					World->Tick(LEVELTICK_All, Step);
					Appearance->TickComponent(Step, LEVELTICK_All, nullptr);
					Dat->SampleFauxWaterFootsteps(Feet, true, Runner);
					FTransform Leg;
					if (Appearance->GetPartCurrentTransform(11, Leg))
					{
						if (Frame == 0) InitialLeg = Leg;
						else bMovedLimbs |= !Leg.Equals(InitialLeg, .01);
					}
					if (!bSawRings || !bSawStream)
						for (const TCHAR* Pin : ACEOutdoorStudy::FootstepParameters)
						{
							FLinearColor Value;
							if (Materials[0]->GetVectorParameterValue(FMaterialParameterInfo(FName(Pin)), Value) && Value.B > 0.f)
							{
								bSawRings |= Value.A < 1.f;
								bSawStream |= Value.A >= 1.f;
							}
						}
					if (Frame < 34 && !TestFalse(TEXT("Running on dry sand produces no wake"), bSawRings || bSawStream))
						return false;

					const FVector RunEye = ToWorld(X + 5.7, Y - 4.1, 3.5);
					const FVector RunFocus = ToWorld(X - 1., Y, .55);
					for (int32 Pass = 0; Pass < 2; ++Pass)
					{
						Set(float(Pass), World->GetTimeSeconds());
						const auto Name = FString::Printf(TEXT("Run-%s-%03d.png"), Pass ? TEXT("After") : TEXT("Before"), Frame);
						if (!Save(*Name, RunEye, RunFocus)) return false;
					}
				}
				TestTrue(TEXT("The stock run cycle moved the avatar's legs"), bMovedLimbs);
				TestTrue(TEXT("The shallow run produces separate footstep rings"), bSawRings);
				return TestTrue(TEXT("The deeper run produces a directional wake"), bSawStream);
			}
			const FVector DetailEye = ToWorld(66, 178, 4.2), DetailFocus = ToWorld(59, 180, 0);
			Set(0.f, .4f);
			if (!TestTrue(TEXT("Captures the stock shore up close"), Save(TEXT("Detail-Before.png"), DetailEye, DetailFocus))) return false;
			Set(1.f, .4f);
			if (!TestTrue(TEXT("Captures the underwater rock bed"), Save(TEXT("Detail-After.png"), DetailEye, DetailFocus))) return false;
			for (int32 Frame = 0; Frame < 28; ++Frame)
			{
				Set(1.f, .4f + Frame / 14.f);
				if (!Save(*FString::Printf(TEXT("Depth-Motion-%02d.png"), Frame), DetailEye, DetailFocus)) return false;
			}
			return true;
		}
		const FVector FootCamera = ToWorld(98, 99, 2.9), FootFocus = ToWorld(98, 110, .1);
		auto LastImpact = [&]()
		{
			float Latest = 0.f;
			for (const TCHAR* Name : ACEOutdoorStudy::FootstepParameters)
			{
				FLinearColor Value;
				if (Materials[0]->GetVectorParameterValue(FMaterialParameterInfo(FName(Name)), Value))
					Latest = FMath::Max(Latest, Value.B);
			}
			return Latest;
		};
		const FVector Feet = FloorBefore.ImpactPoint;
		Dat->SampleFauxWaterFootsteps(Feet, true);
		Dat->SampleFauxWaterFootsteps(Feet, true);
		Dat->SampleFauxWaterFootsteps(Feet + FVector(-90., 0., 0.), false);
		Dat->SampleFauxWaterFootsteps(BankBefore.ImpactPoint, true);
		if (!TestEqual(TEXT("Standing still, airborne movement and dry bank produce no wake"), LastImpact(), 0.f))
			return false;
		for (int32 Frame = 0; Frame < 32; ++Frame)
		{
			++GFrameCounter;
			World->Tick(LEVELTICK_All, .12f);
			// Walk across the near side, then hold position while the wake decays.
			Dat->SampleFauxWaterFootsteps(Feet + FVector(320. - FMath::Min(Frame, 18) * 41., -300., 0.), true);
			Set(1.f, World->GetTimeSeconds());
			if (!Save(*FString::Printf(TEXT("FauxWater-Motion-%02d.png"), Frame), FootCamera, FootFocus)) return false;
		}
		TestTrue(TEXT("A grounded step in the DAT water mask publishes a real material wake"), LastImpact() > 0.f);
		TestTrue(TEXT("The last wake expired while standing still"), World->GetTimeSeconds() + 1. - LastImpact() > 1.55);
		return true;
	}
	FACELandblockMeshBuilder Coverage(Dat->GetPortalDat(), nullptr, Dat->GetTextureResolver());
	auto CheckCover = [&](const TCHAR* Label, uint32 Code, uint8 Minimum, uint8 Maximum, bool bRequireTransition)
	{
		TArray<FColor> Mask;
		if (!TestTrue(Label, Coverage.BakeGrassCoverage(Code, Mask, 32) && Mask.Num() == 1024)) return;
		uint8 Low = 255, High = 0;
		bool bIntermediate = false;
		for (const auto& Pixel : Mask)
		{
			Low = FMath::Min(Low, Pixel.R);
			High = FMath::Max(High, Pixel.R);
			bIntermediate |= Pixel.R > 16 && Pixel.R < 200;
		}
		TestTrue(Label, Low == Minimum && High == Maximum && (!bRequireTransition || bIntermediate));
	};
	CheckCover(TEXT("Lush grass gets full coverage"), FACELandblockMeshBuilder::GetPalCode(0,0,0,0,3,3,3,3), 255, 255, false);
	CheckCover(TEXT("Packed dirt stays bare"), FACELandblockMeshBuilder::GetPalCode(0,0,0,0,7,7,7,7), 0, 0, false);
	CheckCover(TEXT("A fully paved cell stays bare"), FACELandblockMeshBuilder::GetPalCode(1,1,1,1,3,3,3,3), 0, 0, false);
	CheckCover(TEXT("The DAT transition fades from lush grass to packed dirt"),
		FACELandblockMeshBuilder::GetPalCode(0,0,0,0,3,7,7,3), 0, 255, true);

	constexpr uint32 TreeId = ACEOutdoorStudy::TreeSetup;
	constexpr uint32 BlockId = ACEOutdoorStudy::DefaultBlock;
	const FVector FixtureTree(138.184, 88.552, 64.969);
	TArray<FACEDatRegionSceneryItem> Trees;
	Dat->CollectRegionScenery(BlockId, 100.f, Trees);
	const auto* Tree = Trees.FindByPredicate([&](const auto& Item)
	{
		return Item.SetupId == TreeId && Item.OriginAc.Equals(FixtureTree, .05);
	});
	if (!TestTrue(TEXT("Finds the authored Hoshino study tree"), Tree != nullptr)) return false;
	if (!TestTrue(TEXT("Builds the stock tree setup"), !!Dat->GetOrBuildSetupMeshShared(TreeId, 100.f, 0))) return false;

	TArray<AACELandblockActor*> Blocks;
	AACELandblockActor* TargetBlock = nullptr;
	for (int32 Y = -1; Y <= 1; ++Y)
		for (int32 X = -1; X <= 1; ++X)
		{
			const uint32 Id = (uint32(int32(BlockId >> 24) + X) << 24) |
				(uint32(int32((BlockId >> 16) & 0xFF) + Y) << 16);
			const auto* Land = Dat->GetOrBuildLandblockMesh(Id, 100.f);
			if (Id != BlockId && (!Land || !Land->bHasTerrain || Land->Sections.IsEmpty())) continue;
			auto* Block = World->SpawnActor<AACELandblockActor>();
			if (!Block->LoadLandblock(Id, 100.f, Id == BlockId))
			{
				Block->Destroy();
				if (Id == BlockId) { AddError(TEXT("Could not load the study terrain")); return false; }
				continue;
			}
			Blocks.Add(Block);
			if (Id == BlockId) TargetBlock = Block;
		}
	if (!TestTrue(TEXT("Loads the target terrain and a neighboring landblock"), TargetBlock && Blocks.Num() > 1)) return false;
	TargetBlock->SceneryPerTick = 64;
	for (int32 Tick = 0; Tick < 500 && !TargetBlock->IsSceneryComplete(); ++Tick)
	{
		++GFrameCounter;
		Dat->Tick(1.f / 60.f);
		TargetBlock->Tick(1.f / 60.f);
		FPlatformProcess::SleepNoStats(.006f);
	}
	FAssetCompilingManager::Get().FinishAllCompilation();
	if (GShaderCompilingManager) GShaderCompilingManager->FinishAllCompilation();
	TInlineComponentArray<UInstancedStaticMeshComponent*> Instances(TargetBlock);
	TArray<UMaterialInstanceDynamic*> TreeMats, LandMats;
	TArray<UInstancedStaticMeshComponent*> TreeComponents;
	for (auto* Instance : Instances)
	{
		if (!Instance->GetName().StartsWith(TEXT("SceneryISM_02000258_"))) continue;
		TreeComponents.Add(Instance);
		for (int32 Slot = 0; Slot < Instance->GetNumMaterials(); ++Slot)
		{
			auto* Mid = Cast<UMaterialInstanceDynamic>(Instance->GetMaterial(Slot));
			float Amount = 0.f;
			if (Mid && Mid->GetScalarParameterValue(TEXT("OutdoorStudy"), Amount)) TreeMats.AddUnique(Mid);
		}
	}
	for (auto* Block : Blocks)
		for (int32 Slot = 0; Slot < Block->TerrainMesh->GetNumMaterials(); ++Slot)
		{
			auto* Mid = Cast<UMaterialInstanceDynamic>(Block->TerrainMesh->GetMaterial(Slot));
			float Amount = 0.f;
			if (Mid && Mid->GetScalarParameterValue(TEXT("OutdoorStudy"), Amount)) LandMats.AddUnique(Mid);
		}
	AddInfo(FString::Printf(TEXT("Prepared %d tree components, %d tree and %d terrain materials (%08X)"),
		TreeComponents.Num(), TreeMats.Num(), LandMats.Num(), BlockId));
	if (!TestTrue(TEXT("Tree and terrain both use opt-in study materials"), !TreeMats.IsEmpty() && !LandMats.IsEmpty()))
		return false;
	UProceduralMeshComponent* GroundCover = nullptr;
	UProceduralMeshComponent* FullGrass = nullptr;
	UProceduralMeshComponent* LayeredGrass = nullptr;
	TInlineComponentArray<UProceduralMeshComponent*> StudyMeshes(TargetBlock);
	for (auto* Mesh : StudyMeshes)
	{
		if (Mesh->ComponentHasTag(TEXT("ACEOutdoorStudyGrass"))) GroundCover = Mesh;
		if (Mesh->ComponentHasTag(TEXT("ACEOutdoorStudyFullGrass"))) FullGrass = Mesh;
		if (Mesh->ComponentHasTag(TEXT("ACEOutdoorStudyLayeredGrass"))) LayeredGrass = Mesh;
	}
	if (!TestTrue(TEXT("Short grass exists as a non-colliding render component"),
		GroundCover && FullGrass && GroundCover->GetCollisionEnabled() == ECollisionEnabled::NoCollision &&
		FullGrass->GetCollisionEnabled() == ECollisionEnabled::NoCollision &&
		LayeredGrass && LayeredGrass->GetCollisionEnabled() == ECollisionEnabled::NoCollision))
		return false;

	const FVector Trunk = TargetBlock->GetActorLocation() + FACEPosition::AceVectorToUnreal(Tree->OriginAc, 100.f);
	for (auto* Material : LandMats) Material->SetVectorParameterValue(TEXT("OutdoorStudyRegion"), ACEOutdoorStudy::Region(BlockId));
	FCollisionQueryParams TerrainTrace;
	TInlineComponentArray<UPrimitiveComponent*> Scenery(TargetBlock);
	for (auto* Component : Scenery)
		if (Component != TargetBlock->TerrainMesh) TerrainTrace.AddIgnoredComponent(Component);
	auto Ground = [&](FVector P)
	{
		FHitResult Hit;
		World->LineTraceSingleByChannel(Hit, P + FVector(0, 0, 30000), P - FVector(0, 0, 30000), ECC_Pawn, TerrainTrace);
		return Hit.bBlockingHit ? Hit.ImpactPoint.Z : P.Z;
	};
	FVector Along = FVector::ForwardVector;
	double GreatestRise = -1.;
	double CrestDistance = 2500.;
	for (int32 Angle = 0; Angle < 16; ++Angle)
	{
		const FVector Dir = FVector::ForwardVector.RotateAngleAxis(Angle * 22.5, FVector::UpVector);
		const double Far = Ground(Trunk + Dir * 5100.);
		for (double Distance : {1700., 2500., 3400., 4200.})
		{
			const double Height = Ground(Trunk + Dir * Distance);
			const double Rise = Height - FMath::Lerp(Trunk.Z, Far, Distance / 5100.);
			if (Rise <= GreatestRise) continue;
			GreatestRise = Rise;
			Along = Dir;
			CrestDistance = Distance;
		}
	}
	FVector Crest = Trunk + Along * CrestDistance;
	Crest.Z = Ground(Crest);
	const FVector Side = FVector::CrossProduct(Along, FVector::UpVector);
	AddInfo(FString::Printf(TEXT("Hoshino block %08X, tree AC local %s, ridge rise %.1f cm, direction %.2f/%.2f, crest %.0f cm away"),
		BlockId, *Tree->OriginAc.ToString(), GreatestRise, Along.X, Along.Y, CrestDistance));

	struct FProbe { const TCHAR* Name; FVector Start; FVector End; bool bTerrainOnly; };
	const FVector TrunkProbe = Trunk + FVector(0, 0, 125.);
	FVector Beside = Trunk + Along * 420.;
	Beside.Z = FMath::Max3(Ground(Beside), Ground(Beside - Side * 350.), Ground(Beside + Side * 350.)) + 155.;
	const FVector Near = Trunk + FVector(0, 0, 160.);
	FVector Far = Trunk + Along * 5100.;
	Far.Z = Ground(Far) + 160.;
	const double Lift = FMath::Max(180., GreatestRise + 320.);
	const FProbe Probes[] = {
		{TEXT("Trunk"), TrunkProbe - Side * 360., TrunkProbe + Side * 360., false},
		{TEXT("Beside trunk"), Beside - Side * 350., Beside + Side * 350., false},
		{TEXT("Into ridge"), Near, Far, true},
		{TEXT("Over ridge"), Near + FVector(0, 0, Lift), Far + FVector(0, 0, Lift), true},
		{TEXT("Down to slope"), Crest + FVector(0, 0, 620.), Crest - FVector(0, 0, 120.), true}
	};
	TArray<FHitResult> Stock;
	TArray<FHitResult> StockWalkSweeps;
	auto Trace = [&](const FProbe& Probe)
	{
		FHitResult Hit;
		World->LineTraceSingleByChannel(Hit, Probe.Start, Probe.End, ECC_Pawn,
			Probe.bTerrainOnly ? TerrainTrace : FCollisionQueryParams::DefaultQueryParam);
		return Hit;
	};
	auto* Sun = World->SpawnActor<ADirectionalLight>();
	Sun->SetActorRotation(FRotator(-38., (-Along + Side * .62).Rotation().Yaw, 0.));
	Sun->GetComponent()->SetMobility(EComponentMobility::Movable);
	Sun->GetComponent()->SetIntensity(3.6f);
	Sun->GetComponent()->SetLightColor(FColor(255, 244, 219));
	Sun->GetComponent()->SetAtmosphereSunLight(true);
	auto* Fill = World->SpawnActor<ADirectionalLight>();
	Fill->SetActorRotation(FRotator(-51., (Along - Side * .55).Rotation().Yaw, 0.));
	Fill->GetComponent()->SetMobility(EComponentMobility::Movable);
	Fill->GetComponent()->SetIntensity(2.8f);
	Fill->GetComponent()->SetCastShadows(false);
	World->SpawnActor<ASkyAtmosphere>();

	auto* Holder = World->SpawnActor<AActor>();
	auto* Capture = NewObject<USceneCaptureComponent2D>(Holder);
	auto* Target = NewObject<UTextureRenderTarget2D>(Capture);
	Target->InitAutoFormat(1100, 720);
	Capture->TextureTarget = Target;
	Capture->CaptureSource = SCS_FinalColorLDR;
	Capture->bCaptureEveryFrame = false;
	Capture->bCaptureOnMovement = false;
	Capture->FOVAngle = 68.f;
	Capture->PostProcessSettings.bOverride_AutoExposureMethod = true;
	Capture->PostProcessSettings.AutoExposureMethod = AEM_Manual;
	Capture->PostProcessSettings.bOverride_AutoExposureBias = true;
	Capture->PostProcessSettings.AutoExposureBias = 1.10f;
	Capture->PostProcessSettings.bOverride_AutoExposureApplyPhysicalCameraExposure = true;
	Capture->PostProcessSettings.AutoExposureApplyPhysicalCameraExposure = false;
	Capture->RegisterComponentWithWorld(World);
	FVector View = Trunk - Along * 1320. + Side * 610.;
	View.Z = Ground(View) + 320.;
	const FVector Focus = Trunk + Along * 445. + FVector(0, 0, 290.);
	FVector HillView = Trunk - Along * 250. - Side * 440.;
	HillView.Z = Ground(HillView) + 122.;
	const FVector HillFocus = Crest + FVector(0, 0, 90.);
	FVector BarkView = Trunk - Along * 435. + Side * 330.;
	BarkView.Z = Ground(BarkView) + 240.;
	const FVector BarkFocus = Trunk + FVector(0, 0, 225.);
	auto Save = [&](const TCHAR* File, FVector Eye, FVector Look, bool bMeasure)
	{
		Capture->SetWorldLocationAndRotation(Eye, (Look - Eye).Rotation());
		TArray<FColor> Pixels;
		TArray<double> Times;
		const int32 Frames = bMeasure ? 5 : 1;
		for (int32 Frame = 0; Frame < Frames; ++Frame)
		{
			World->SendAllEndOfFrameUpdates();
			const double Start = FPlatformTime::Seconds();
			Capture->CaptureScene();
			FlushRenderingCommands();
			if (!Target->GameThread_GetRenderTargetResource()->ReadPixels(Pixels)) return false;
			if (Frame > 0) Times.Add((FPlatformTime::Seconds() - Start) * 1000.);
		}
		if (!Times.IsEmpty())
		{
			Times.Sort();
			AddInfo(FString::Printf(TEXT("%s offscreen draw plus readback %.2f ms (upper median of four warmed draws)"),
				File, Times[Times.Num() / 2]));
		}
		for (auto& Pixel : Pixels) Pixel.A = 255;
		TArray64<uint8> PNG;
		FImageUtils::PNGCompressImageArray(1100, 720, Pixels, PNG);
		return FFileHelper::SaveArrayToFile(PNG, *(Output / File));
	};
	for (int32 Mode = 0; Mode <= 7; ++Mode)
	{
		GroundCover->SetVisibility(Mode == 4);
		FullGrass->SetVisibility(Mode == 5);
		LayeredGrass->SetVisibility(Mode == 7);
		for (auto* Mat : TreeMats) Mat->SetScalarParameterValue(TEXT("OutdoorStudy"), Mode >= 4 ? 2.f : ((Mode & 1) ? 1.f : 0.f));
		for (auto* Mat : LandMats) Mat->SetScalarParameterValue(TEXT("OutdoorStudy"),
			Mode >= 4 ? float(FMath::Min(4, Mode - 2)) : ((Mode & 2) ? 1.f : 0.f));
		for (int32 Index = 0; Index < UE_ARRAY_COUNT(Probes); ++Index)
		{
			const auto Hit = Trace(Probes[Index]);
			if (Mode == 0)
			{
				Stock.Add(Hit);
				AddInfo(FString::Printf(TEXT("Stock probe %s: %s%s"), Probes[Index].Name,
					Hit.bBlockingHit ? TEXT("hit ") : TEXT("clear"), Hit.bBlockingHit ? *Hit.GetComponent()->GetName() : TEXT("")));
			}
			else
			{
				const auto& Baseline = Stock[Index];
				TestTrue(Probes[Index].Name, Hit.bBlockingHit == Baseline.bBlockingHit &&
					Hit.GetComponent() == Baseline.GetComponent() &&
					(!Hit.bBlockingHit || Hit.ImpactPoint.Equals(Baseline.ImpactPoint, .1)));
			}
		}
		for (int32 Index = 0; Index < 2; ++Index)
		{
			const auto& Probe = Probes[Index];
			FHitResult Hit;
			World->SweepSingleByChannel(Hit, Probe.Start, Probe.End, FQuat::Identity, ECC_Pawn,
				FCollisionShape::MakeCapsule(28.f, 86.f));
			if (Mode == 0) StockWalkSweeps.Add(Hit);
			else
			{
				const auto& Baseline = StockWalkSweeps[Index];
				TestTrue(TEXT("Pawn capsule sweep is identical across material modes"),
					Hit.bBlockingHit == Baseline.bBlockingHit && Hit.GetComponent() == Baseline.GetComponent() &&
					(!Hit.bBlockingHit || Hit.ImpactPoint.Equals(Baseline.ImpactPoint, .1)));
			}
		}
		const FString Main = FString::Printf(TEXT("Outdoor-%d.png"), Mode);
		if (!TestTrue(TEXT("Saves the matched outdoor view"), Save(*Main, View, Focus, Mode >= 4))) return false;
		if (Mode == 0 || Mode >= 3)
		{
			const FString Hill = FString::Printf(TEXT("Ridge-%d.png"), Mode);
			if (!TestTrue(TEXT("Saves matched low ridge view"), Save(*Hill, HillView, HillFocus, false))) return false;
			const FString Bark = FString::Printf(TEXT("Bark-%d.png"), Mode);
			if (!TestTrue(TEXT("Saves matched bark detail"), Save(*Bark, BarkView, BarkFocus, false))) return false;
		}
	}
	TestTrue(TEXT("Stock low ridge ray is occluded and its lifted control is clear"), Stock[2].bBlockingHit && !Stock[3].bBlockingHit);
	TestTrue(TEXT("Stock trunk blocks while the beside-trunk control is clear"),
		Stock[0].bBlockingHit && TreeComponents.Contains(Cast<UInstancedStaticMeshComponent>(Stock[0].GetComponent())) && !Stock[1].bBlockingHit);
	return true;
}
#endif
