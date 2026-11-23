#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "ACEDatSubsystem.h"
#include "ACEEnvCellActor.h"
#include "ACERuntimeOptions.h"
#include "Components/PointLightComponent.h"
#include "Components/SceneCaptureComponent2D.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/PointLight.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/World.h"
#include "ImageUtils.h"
#include "Materials/MaterialInterface.h"
#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/ScopeExit.h"
#include "ProceduralMeshComponent.h"
#include "RenderingThread.h"
#include "ShaderCompiler.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEMatchingRoomSurfaceTest, "ACE.Rendering.MatchingRoomSurfaces",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FACEMatchingRoomSurfaceTest::RunTest(const FString&)
{
	FString Directory, CaptureFolder;
	if (!FParse::Value(FCommandLine::Get(), TEXT("ACEFacilityDat="), Directory)) return true;
	const bool bCapture = FParse::Value(FCommandLine::Get(), TEXT("ACEMatchingRoomCaptureDir="), CaptureFolder);
	if (bCapture) IFileManager::Get().MakeDirectory(*CaptureFolder, true);
	const float Previous = ACERuntimeOptions::Get(TEXT("EnhancedMatchingAssets"));
	const auto SetEnhanced = [](bool bEnabled)
	{
		ACERuntimeOptions::Set(TEXT("EnhancedMatchingAssets"), bEnabled ? 1.f : 0.f);
		ACERuntimeOptions::Apply();
	};
	SetEnhanced(false);
	ON_SCOPE_EXIT { SetEnhanced(Previous > .5f); };
	if (!TestFalse(TEXT("Room comparison can turn matching assets off"), ACERuntimeOptions::EnhancedMatchingAssets()))
		return false;

	const auto Values = UWorld::InitializationValues().AllowAudioPlayback(false).CreatePhysicsScene(true)
		.CreateNavigation(false).CreateAISystem(false);
	auto* World = UWorld::CreateWorld(EWorldType::Game, false, NAME_None, nullptr, true,
		ERHIFeatureLevel::Num, &Values);
	auto& Context = GEngine->CreateNewWorldContext(EWorldType::Game);
	auto* GI = NewObject<UGameInstance>(GEngine);
	World->SetGameInstance(GI);
	Context.OwningGameInstance = GI;
	Context.SetCurrentWorld(World);
	GI->Init();
	ON_SCOPE_EXIT { GI->Shutdown(); GEngine->DestroyWorldContext(World); World->DestroyWorld(false); };
	auto* Dat = GI->GetSubsystem<UACEDatSubsystem>();
	if (!TestTrue(TEXT("Loads the stock DAT directory"), Dat && Dat->LoadDatDirectory(Directory))) return false;

	auto* Holder = World->SpawnActor<AActor>();
	auto* Camera = NewObject<USceneCaptureComponent2D>(Holder);
	auto* Target = NewObject<UTextureRenderTarget2D>(Camera);
	Target->InitAutoFormat(820, 536);
	Camera->TextureTarget = Target;
	Camera->CaptureSource = SCS_FinalColorLDR;
	Camera->bCaptureEveryFrame = Camera->bCaptureOnMovement = false;
	Camera->FOVAngle = 55.f;
	Camera->PostProcessSettings.bOverride_AutoExposureMethod = true;
	Camera->PostProcessSettings.AutoExposureMethod = AEM_Manual;
	Camera->PostProcessSettings.bOverride_AutoExposureApplyPhysicalCameraExposure = true;
	Camera->PostProcessSettings.AutoExposureApplyPhysicalCameraExposure = false;
	Camera->RegisterComponentWithWorld(World);
	auto* Lamp = World->SpawnActor<APointLight>();
	auto* Light = CastChecked<UPointLightComponent>(Lamp->GetLightComponent());
	Light->SetMobility(EComponentMobility::Movable);
	Light->SetLightingChannels(true, true, true);
	Light->SetIntensity(2300.f);
	Light->SetAttenuationRadius(760.f);
	Light->SetLightColor(FLinearColor(1.f, .86f, .70f));

	const struct { const TCHAR* Name; uint32 Cell; uint32 Surface; } Sites[] = {
		{TEXT("Arrival Stone"), 0x001E019Fu, 0x0800037Du},
		{TEXT("Masonry"), 0x00210183u, 0x08000375u},
		{TEXT("Paving"), 0x00210148u, 0x08000377u},
		{TEXT("Plaster"), 0x011901CCu, 0x0800037Cu},
		{TEXT("Decorated Stone"), 0x8D0001ECu, 0x08000424u},
		{TEXT("Timber"), 0x001E02B5u, 0x0800037Fu},
		{TEXT("Marketplace Flagstone"), 0x016C01BCu, 0x08000373u},
		{TEXT("Marketplace Plaster and Trim"), 0x016C01BCu, 0x08000374u},
		{TEXT("Marketplace Connector Masonry"), 0x016C01BAu, 0x08000370u},
		{TEXT("Marketplace Balcony Timber"), 0x016C0192u, 0x08000539u},
	};
	for (const auto& Site : Sites)
	{
		SetEnhanced(false);
		const auto* Built = Dat->GetOrBuildEnvCellMesh(Site.Cell, 100.f);
		if (!TestNotNull(TEXT("The test uses the real room mesh"), Built)) continue;
		const bool bEnclosed = !Built->CanSeeOutside();
		auto* Room = World->SpawnActor<AACEEnvCellActor>();
		ON_SCOPE_EXIT { Room->Destroy(); };
		if (!TestTrue(FString::Printf(TEXT("%s loads outside the Hub at %08X"), Site.Name, Site.Cell),
			!AACEEnvCellActor::IsFacilityHub(Site.Cell) && Room->LoadEnvCell(Site.Cell, FVector::ZeroVector))) continue;
		Room->SetEnvCellHiddenInGame(false);
		TSet<UTexture*> Paint;
		for (const bool bWrap : {false, true})
		{
			auto* Material = Dat->GetOrCreateEnvCellMaterial(Site.Surface, bWrap, bEnclosed);
			UTexture* Texture = nullptr;
			if (Material && Material->GetTextureParameterValue(TEXT("ACETexture"), Texture) && Texture) Paint.Add(Texture);
		}
		auto* Mesh = Room->CellMesh.Get();
		int32 Chosen = INDEX_NONE;
		double Area = 0.;
		FVector LocalFocus = FVector::ZeroVector, LocalNormal = FVector::UpVector;
		for (int32 Slot = 0; Slot < Mesh->GetNumSections(); ++Slot)
		{
			UTexture* Texture = nullptr;
			auto* Stock = Mesh->GetMaterial(Slot);
			const auto* Section = Mesh->GetProcMeshSection(Slot);
			if (!Stock || !Section || !Stock->GetTextureParameterValue(TEXT("ACETexture"), Texture) || !Paint.Contains(Texture))
				continue;
			for (int32 Corner = 0; Corner + 2 < Section->ProcIndexBuffer.Num(); Corner += 3)
			{
				const auto& A = Section->ProcVertexBuffer[Section->ProcIndexBuffer[Corner]];
				const auto& B = Section->ProcVertexBuffer[Section->ProcIndexBuffer[Corner + 1]];
				const auto& C = Section->ProcVertexBuffer[Section->ProcIndexBuffer[Corner + 2]];
				const double Candidate = FVector::CrossProduct(B.Position - A.Position, C.Position - A.Position).Size();
				if (Candidate <= Area) continue;
				Area = Candidate;
				Chosen = Slot;
				LocalFocus = (A.Position + B.Position + C.Position) / 3.;
				LocalNormal = (A.Normal + B.Normal + C.Normal).GetSafeNormal();
			}
		}
		if (!TestTrue(FString::Printf(TEXT("%s uses its DAT artwork on a visible room section"), Site.Name), Chosen != INDEX_NONE))
			continue;
		auto* Stock = Mesh->GetMaterial(Chosen);
		UTexture* OriginalPaint = nullptr;
		Stock->GetTextureParameterValue(TEXT("ACETexture"), OriginalPaint);
		const auto Transform = Mesh->GetComponentTransform();
		const bool bMarketplaceConnector = Site.Cell == 0x016C01BAu;
		if (bMarketplaceConnector)
			LocalFocus = FACEPosition::AceVectorToUnreal(FVector(-2.5, -1.67, 1.5), 100.f);
		const FVector Focus = Transform.TransformPosition(LocalFocus);
		const FVector Fan = Transform.TransformVectorNoScale(LocalNormal).GetSafeNormal();
		const FVector Side = FVector::CrossProduct(Fan, FVector::UpVector).GetSafeNormal(UE_SMALL_NUMBER, FVector::RightVector);
		const bool bMarketplace = (Site.Cell >> 16) == 0x016C;
		const bool bMarketplaceFloor = bMarketplace && Fan.Z > .9;
		const FVector Eye = bMarketplaceFloor ? Focus + Fan * 145. + Side * 220. :
			Focus + Fan * FMath::Clamp(FMath::Sqrt(Area) * .65, 75., 265.) + Side * (bMarketplace ? 65. : 17.);
		Lamp->SetActorLocation(Focus + Fan * 115. + Side * (bMarketplace ? 170. : 125.));
		const auto Save = [&](const TCHAR* State)
		{
			if (!bCapture) return true;
			++GFrameCounter;
			Camera->SetWorldLocationAndRotation(Eye, (Focus - Eye).Rotation());
			World->SendAllEndOfFrameUpdates();
			Camera->CaptureScene();
			FlushRenderingCommands();
			if (GShaderCompilingManager) GShaderCompilingManager->FinishAllCompilation();
			Camera->CaptureScene();
			FlushRenderingCommands();
			TArray<FColor> Pixels;
			if (!Target->GameThread_GetRenderTargetResource()->ReadPixels(Pixels)) return false;
			for (auto& Pixel : Pixels) Pixel.A = 255;
			TArray64<uint8> PNG;
			FImageUtils::PNGCompressImageArray(820, 536, Pixels, PNG);
			return FFileHelper::SaveArrayToFile(PNG, *(CaptureFolder / FString::Printf(TEXT("%s-%s.png"), Site.Name, State)));
		};
		TestTrue(TEXT("Captures stock material"), Save(TEXT("Before")));
		SetEnhanced(true);
		auto* Enhanced = Mesh->GetMaterial(Chosen);
		UTexture* EnhancedPaint = nullptr;
		if (Enhanced) Enhanced->GetTextureParameterValue(TEXT("ACETexture"), EnhancedPaint);
		TestTrue(FString::Printf(TEXT("%s toggles its finish and keeps the DAT paint"), Site.Name),
			Enhanced && Enhanced != Stock && EnhancedPaint == OriginalPaint);
		if (bMarketplace)
		{
			float ParallaxDepth = 0.f;
			if (Enhanced) Enhanced->GetScalarParameterValue(TEXT("FacilityParallaxCm"), ParallaxDepth);
			TestEqual(TEXT("Marketplace surfaces keep their own painted joints"), ParallaxDepth, 0.f);
		}
		TestTrue(TEXT("Captures the same camera with the finish enabled"), Save(TEXT("After")));
		SetEnhanced(false);
		TestEqual(TEXT("Turning the option off restores the original material"), Mesh->GetMaterial(Chosen), Stock);
	}
	return !HasAnyErrors();
}
#endif
