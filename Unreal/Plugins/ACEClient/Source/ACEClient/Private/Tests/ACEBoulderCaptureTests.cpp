#include "ACEDatSubsystem.h"
#include "ACELandblockActor.h"
#include "ACEOutdoorVegetation.h"
#include "ACETypes.h"
#include "Async/TaskGraphInterfaces.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/SceneCaptureComponent2D.h"
#include "Components/SkyAtmosphereComponent.h"
#include "Engine/DirectionalLight.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/StaticMesh.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/World.h"
#include "ImageUtils.h"
#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/ScopeExit.h"
#include "RenderingThread.h"
#include "ShaderCompiler.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEBoulderCaptureTest, "ACE.Rendering.BoulderCapture",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * Stock vs refined outdoor boulders under the same light. Runs only with
 * -RetailDatDir=, -ACEOutdoorCaptureDir= and Custom visuals; writes
 * Boulder<N>-Stock.png and Boulder<N>-Refined.png.
 */
bool FACEBoulderCaptureTest::RunTest(const FString&)
{
	FString Directory, Output;
	if (!FParse::Value(FCommandLine::Get(), TEXT("RetailDatDir="), Directory) ||
		!FParse::Value(FCommandLine::Get(), TEXT("ACEOutdoorCaptureDir="), Output) ||
		!FParse::Param(FCommandLine::Get(), TEXT("ACEOutdoorBoulderCapture"))) return true;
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
	Sun->SetActorRotation(FRotator(-32., -150., 0.));
	Cast<UDirectionalLightComponent>(Sun->GetLightComponent())->SetMobility(EComponentMobility::Movable);
	Cast<UDirectionalLightComponent>(Sun->GetLightComponent())->SetIntensity(3.8f);
	Cast<UDirectionalLightComponent>(Sun->GetLightComponent())->SetLightColor(FLinearColor(1.f, .89f, .75f));
	Cast<UDirectionalLightComponent>(Sun->GetLightComponent())->SetAtmosphereSunLight(true);
	Cast<UDirectionalLightComponent>(Sun->GetLightComponent())->SetDynamicShadowDistanceMovableLight(15000.f);
	World->SpawnActor<ASkyAtmosphere>();
	auto* Fill = World->SpawnActor<ADirectionalLight>();
	Fill->SetActorRotation(FRotator(-58., 20., 0.));
	Cast<UDirectionalLightComponent>(Fill->GetLightComponent())->SetMobility(EComponentMobility::Movable);
	Cast<UDirectionalLightComponent>(Fill->GetLightComponent())->SetIntensity(1.65f);
	Cast<UDirectionalLightComponent>(Fill->GetLightComponent())->SetLightColor(FLinearColor(.78f, .87f, 1.f));
	Cast<UDirectionalLightComponent>(Fill->GetLightComponent())->SetCastShadows(false);

	auto* Camera = NewObject<USceneCaptureComponent2D>(World->SpawnActor<AActor>());
	auto* Target = NewObject<UTextureRenderTarget2D>(Camera);
	Target->InitAutoFormat(960, 600);
	Camera->TextureTarget = Target;
	Camera->CaptureSource = SCS_FinalColorLDR;
	Camera->bCaptureEveryFrame = false;
	Camera->bCaptureOnMovement = false;
	Camera->FOVAngle = 55.f;
	Camera->PostProcessSettings.bOverride_AutoExposureMethod = true;
	Camera->PostProcessSettings.AutoExposureMethod = AEM_Manual;
	Camera->PostProcessSettings.bOverride_AutoExposureBias = true;
	Camera->PostProcessSettings.AutoExposureBias = 1.f;
	Camera->PostProcessSettings.bOverride_AutoExposureApplyPhysicalCameraExposure = true;
	Camera->PostProcessSettings.AutoExposureApplyPhysicalCameraExposure = false;
	Camera->RegisterComponentWithWorld(World);
	auto Save = [&](const FString& Name, const FVector& Eye, const FVector& Focus)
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
		return FFileHelper::SaveArrayToFile(PNG, *(Output / (Name + TEXT(".png"))));
	};

	// A2A1 sits beside the A1A3 meadow and holds the most tan boulders nearby.
	constexpr uint32 CenterId = 0xA2A10000u;
	TArray<AACELandblockActor*> Blocks;
	for (int32 X = -1; X <= 1; ++X)
		for (int32 Y = -1; Y <= 1; ++Y)
		{
			const uint32 Id = (uint32(0xA2 + X) << 24) | (uint32(0xA1 + Y) << 16);
			const auto* Land = Dat->GetOrBuildLandblockMesh(Id, 100.f);
			if (!Land || !Land->bHasTerrain) continue;
			auto* Block = World->SpawnActor<AACELandblockActor>();
			if (!Block->LoadLandblock(Id, 100.f, true))
			{
				Block->Destroy();
				continue;
			}
			Block->SceneryPerTick = 64;
			Blocks.Add(Block);
		}
	AACELandblockActor* Center = nullptr;
	for (auto* Block : Blocks) if (Block->LandblockId == CenterId) Center = Block;
	if (!TestNotNull(TEXT("Loads the A2A1 meadow"), Center)) return false;
	for (int32 Frame = 0; Frame < 600; ++Frame)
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

	TInlineComponentArray<UInstancedStaticMeshComponent*> Batches(Center);
	UInstancedStaticMeshComponent* Refined = nullptr;
	for (auto* Batch : Batches)
		if (Batch->GetName().StartsWith(TEXT("RefinedBoulder_")) && Batch->GetInstanceCount() > 0) Refined = Batch;
	if (!TestNotNull(TEXT("Builds a refined boulder batch"), Refined)) return false;
	FTransform First;
	Refined->GetInstanceTransform(0, First, true);
	UInstancedStaticMeshComponent* Stock = nullptr;
	for (auto* Batch : Batches)
	{
		FTransform Candidate;
		if (Batch != Refined && Batch->GetInstanceCount() == Refined->GetInstanceCount() &&
			Batch->GetInstanceTransform(0, Candidate, true) && Candidate.Equals(First, 1.)) Stock = Batch;
	}
	if (!TestNotNull(TEXT("Finds the stock boulder batch"), Stock)) return false;
	AddInfo(FString::Printf(TEXT("Refined boulder: %d instances, %d LOD0 triangles (stock %d)"), Refined->GetInstanceCount(),
		Refined->GetStaticMesh()->GetRenderData()->LODResources[0].GetNumTriangles(),
		Stock->GetStaticMesh()->GetRenderData()->LODResources[0].GetNumTriangles()));

	const FBox Local = Refined->GetStaticMesh()->GetBoundingBox();
	auto Show = [&](bool bRefined)
	{
		Refined->SetRenderInMainPass(bRefined);
		Refined->SetRenderInDepthPass(bRefined);
		Stock->SetRenderInMainPass(!bRefined);
		Stock->SetRenderInDepthPass(!bRefined);
		Refined->MarkRenderStateDirty();
		Stock->MarkRenderStateDirty();
	};
	const int32 Shots = FMath::Min(3, Refined->GetInstanceCount());
	for (int32 Shot = 0; Shot < Shots; ++Shot)
	{
		FTransform Placement;
		Refined->GetInstanceTransform(Shot * Refined->GetInstanceCount() / Shots, Placement, true);
		const FVector Center3 = Placement.TransformPosition(Local.GetCenter());
		const double Radius = Placement.GetMaximumAxisScale() * Local.GetExtent().Size();
		// Look from the sunlit side, a little above standing eye height.
		const FVector Toward = FVector(-.85, .52, 0.).GetSafeNormal();
		const double Distance = Radius * (Shot == 0 ? 1.9 : 2.8);
		const FVector Eye = Center3 + Toward * Distance + FVector(0., 0., Radius * .55 + 60.);
		for (auto* Block : Blocks) ACEOutdoorVegetation::BuildForView(*Block, *Dat, Eye);
		FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread);
		if (GShaderCompilingManager) GShaderCompilingManager->FinishAllCompilation();
		Show(false);
		Save(FString::Printf(TEXT("Boulder%d-Stock"), Shot), Eye, Center3);
		Show(true);
		if (GShaderCompilingManager) GShaderCompilingManager->FinishAllCompilation();
		Save(FString::Printf(TEXT("Boulder%d-Refined"), Shot), Eye, Center3);
	}
	return true;
}

#endif
