#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "ACEDatSubsystem.h"
#include "ACECharacterCreation.h"
#include "ACECharacterAppearanceComponent.h"
#include "ACEEffectLightSubsystem.h"
#include "ACEEnvCellActor.h"
#include "ACEFacilityTorch.h"
#include "ACERegionSceneryActor.h"
#include "ACERuntimeOptions.h"
#include "ACEScriptComponent.h"
#include "ACETenassaArmor.h"
#include "Dat/ACEDatCursor.h"
#include "AssetCompilingManager.h"
#include "Components/SceneCaptureComponent2D.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "ImageUtils.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "ProceduralMeshComponent.h"
#include "RenderingThread.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACETenassaArmorTest, "ACE.Rendering.TenassaArmor",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FACETenassaArmorTest::RunTest(const FString&)
{
	FString Directory, Folder;
	if (!FParse::Value(FCommandLine::Get(), TEXT("ACEFacilityDat="), Directory) ||
		!FParse::Value(FCommandLine::Get(), TEXT("ACETenassaCaptureDir="), Folder)) return true;
	IFileManager::Get().MakeDirectory(*Folder, true);
	const float PreviousHub = ACERuntimeOptions::Get(TEXT("EnhancedFacilityHub"));
	const float PreviousLights = ACERuntimeOptions::Get(TEXT("DynamicLightingQuality"));
	const float PreviousUniform = ACERuntimeOptions::Get(TEXT("UniformDungeonLighting"));
	ON_SCOPE_EXIT
	{
		ACERuntimeOptions::Set(TEXT("EnhancedFacilityHub"), PreviousHub);
		ACERuntimeOptions::Set(TEXT("DynamicLightingQuality"), PreviousLights);
		ACERuntimeOptions::Set(TEXT("UniformDungeonLighting"), PreviousUniform);
		ACERuntimeOptions::Apply();
	};
	ACERuntimeOptions::Set(TEXT("EnhancedFacilityHub"), 1.f);
	ACERuntimeOptions::Set(TEXT("DynamicLightingQuality"), 2.f);
	ACERuntimeOptions::Set(TEXT("UniformDungeonLighting"), 0.f);
	ACERuntimeOptions::Apply();

	const auto Init = UWorld::InitializationValues().AllowAudioPlayback(false).CreatePhysicsScene(true).CreateNavigation(false).CreateAISystem(false);
	auto* World = UWorld::CreateWorld(EWorldType::Game, false, NAME_None, nullptr, true, ERHIFeatureLevel::Num, &Init);
	auto& Context = GEngine->CreateNewWorldContext(EWorldType::Game);
	auto* GI = NewObject<UGameInstance>(GEngine);
	World->SetGameInstance(GI);
	Context.OwningGameInstance = GI;
	Context.SetCurrentWorld(World);
	GI->Init();
	ON_SCOPE_EXIT { GI->Shutdown(); GEngine->DestroyWorldContext(World); World->DestroyWorld(false); };
	auto* Dat = GI->GetSubsystem<UACEDatSubsystem>();
	if (!TestTrue(TEXT("Opens stock DATs"), Dat->LoadDatDirectory(Directory))) return false;
	const uint32 CellId = AACEEnvCellActor::FacilityLightCell;
	const auto* Cell = Dat->GetOrBuildEnvCellMesh(CellId, 100.f);
	auto* Room = World->SpawnActor<AACEEnvCellActor>();
	if (!Cell || !Room->LoadEnvCell(CellId, FVector::ZeroVector)) return false;
	Room->SetEnvCellHiddenInGame(false);
	Room->StaticObjectsPerTick = 16;
	Room->EnsureStaticObjectsQueued();
	for (int32 Frame = 0; Frame < 120 && Room->HasPendingStaticObjects(); ++Frame)
	{
		++GFrameCounter;
		Room->Tick(1.f / 60.f);
	}
	for (TActorIterator<AACERegionSceneryActor> It(World); It; ++It)
	{
		if (It->GetOwner() != Room || !It->ScriptComponent || !It->ActorHasTag(ACEFacilityTorch::MountTag)) continue;
		for (int32 Frame = 0; Frame < 60; ++Frame)
			It->ScriptComponent->TickComponent(1.f / 60.f, LEVELTICK_All, nullptr);
	}
	const auto Mounts = ACEFacilityTorch::GetFlamePositions(*Dat, *Cell, 100.f);
	auto* Lights = World->GetSubsystem<UACEEffectLightSubsystem>();
	Lights->RefreshLights(.1f);
	if (!TestTrue(TEXT("Facility Hub sconce is lighting the test"), !Mounts.IsEmpty() && Lights->GetVisibleLightCount() > 0)) return false;

	auto* Actor = World->SpawnActor<AActor>();
	auto* Root = NewObject<USceneComponent>(Actor);
	Actor->SetRootComponent(Root);
	Root->RegisterComponent();
	auto* Appearance = NewObject<UACECharacterAppearanceComponent>(Actor);
	Appearance->RegisterComponent();
	Appearance->bUseWorldLighting = true;
	FACEWorldObject Object;
	Object.SetupId = 0x0200196E;
	Object.bIsPlayer = Object.bIsSelf = true;
	Object.Position.CellId = CellId;
	// Reconstruct visible gear from the stock clothing effects for the logged rig.
	struct FPreviewPart { uint8 Slot; uint32 Mesh; uint32 OldTexture; uint32 Texture; };
	const FPreviewPart Outfit[] = {
		{ACETenassaArmor::TorsoPart, ACETenassaArmor::Breastplate, 0, 0},
		{0, 0x0100120B, 0x05000BB0, 0x050002C8},
		{10, 0x01001222, 0, 0}, {13, 0x01001220, 0, 0},
		{11, 0x010011FE, 0x050002C4, 0x050002D1}, {14, 0x010011FD, 0x050002C4, 0x050002D1},
		{12, 0x01002F54, 0x05002184, 0x05002DD0}, {15, 0x01002F55, 0x05002184, 0x05002DD0},
		{1, 0x01001218, 0x050003D8, 0x050002C1}, {5, 0x01001217, 0x050003D8, 0x050002C1},
		{2, 0x0100122A, 0x050003DA, 0x0500181E}, {6, 0x01001228, 0x050003DA, 0x0500181E},
		{3, 0x01001211, 0x05000CC0, 0x050003CE}, {7, 0x01001210, 0x05000CC0, 0x050003CE},
		{4, 0x0100120E, 0x050003DC, 0x050003CE}, {8, 0x0100120F, 0x050003DC, 0x050003CE}
	};
	for (const auto& Piece : Outfit)
	{
		auto& Part = Object.Appearance.AnimPartChanges.AddDefaulted_GetRef();
		Part.PartIndex = Piece.Slot;
		Part.PartId = Piece.Mesh;
		if (!Piece.Texture) continue;
		auto& Texture = Object.Appearance.TextureChanges.AddDefaulted_GetRef();
		Texture.PartIndex = Piece.Slot;
		Texture.OldTexture = Piece.OldTexture;
		Texture.NewTexture = Piece.Texture;
	}
	auto& GirthSide = Object.Appearance.TextureChanges.AddDefaulted_GetRef();
	GirthSide.PartIndex = 0;
	GirthSide.OldTexture = 0x05000CBE;
	GirthSide.NewTexture = 0x050002C8;
	FString EquippedAppearance;
	const bool bChainmail = FParse::Param(FCommandLine::Get(), TEXT("ACEChainmailCapture"));
	const bool bYoroi = FParse::Param(FCommandLine::Get(), TEXT("ACEYoroiCapture"));
	const TCHAR* OutfitName = bYoroi ? TEXT("Yoroi") : (bChainmail ? TEXT("Chainmail") : TEXT("Tenassa"));
	uint32 VisibleTorso = ACETenassaArmor::Breastplate;
	TSet<int32> ArmorParts;
	TArray<FACEObjDescTextureChange> ArmorTextures;
	if (bChainmail || bYoroi)
	{
		Object.SetupId = 0x02000001; // Stock human male setup, with the original chainmail clothing effects.
		Object.Appearance = FACEObjDesc();
		FACECharacterCreation Clothing;
		FString Error;
		if (!Clothing.Load(*Dat->GetPortalDat(), Error)) { AddError(Error); return false; }
		// Stock world weenie clothing bases in equip order, with the silver palette.
		const uint32 Mail[] = {0x10000015, 0x10000006, 0x10000014, 0x10000034};
		const uint32 Yoroi[] = {0x100000F1, 0x1000004C, 0x100000A3, 0x10000033, 0x10000053, 0x10000054, 0x10000022};
		for (const uint32 Table : bYoroi ? MakeArrayView(Yoroi) : MakeArrayView(Mail))
		{
			if (!TestTrue(TEXT("Builds stock silver armor from the clothing table"),
				Clothing.ApplyClothing(Table, Object.SetupId, 20, .5, Object.Appearance)))
				return false;
		}
		for (const auto& Part : Object.Appearance.AnimPartChanges) ArmorParts.Add(Part.PartIndex);
		for (const auto& Part : Object.Appearance.TextureChanges) ArmorParts.Add(Part.PartIndex);
		if (!TestTrue(TEXT("Stock clothing resolves on the human rig"), ArmorParts.Num() >= 9)) return false;
		ArmorTextures = Object.Appearance.TextureChanges;
		if (!bYoroi && !TestTrue(TEXT("Builds the stock brown leather boots"),
			Clothing.ApplyClothing(0x10000007, Object.SetupId, 4, .5, Object.Appearance))) return false;
	}
	else if (FParse::Value(FCommandLine::Get(), TEXT("ACETenassaAppearance="), EquippedAppearance))
	{
		if (!TestTrue(TEXT("Loads the captured equipped appearance"), ACETenassaArmor::LoadAppearance(Object, EquippedAppearance))) return false;
		const auto& Parts = Object.Appearance.AnimPartChanges;
		const int32 TorsoPart = Parts.FindLastByPredicate([](const auto& Piece)
		{
			return Piece.PartIndex == ACETenassaArmor::TorsoPart;
		});
		VisibleTorso = Parts.IsValidIndex(TorsoPart) ? uint32(Parts[TorsoPart].PartId) : 0u;
		if (VisibleTorso != ACETenassaArmor::Breastplate && VisibleTorso != ACETenassaArmor::ReawakenerTorso)
		{
			AddError(FString::Printf(TEXT("The captured outfit displays torso 0x%08X. Resolve that visible mesh before applying Tenassa relief."),
				VisibleTorso));
			return false;
		}
	}
	else
	{
		// Exercise both sides of the appearance snapshot without replacing a captured outfit.
		const FString RoundTrip = Folder / TEXT("AppearanceRoundTrip.json");
		ON_SCOPE_EXIT { IFileManager::Get().Delete(*RoundTrip); };
		const uint64 ExpectedLook = Object.Appearance.GetContentHash();
		if (!TestTrue(TEXT("Saves the resolved outfit"), ACETenassaArmor::SaveAppearance(Object, RoundTrip)) ||
			!TestTrue(TEXT("Reloads the resolved outfit"), ACETenassaArmor::LoadAppearance(Object, RoundTrip))) return false;
		TestEqual(TEXT("Captured part and palette data survives round trip"), Object.Appearance.GetContentHash(), ExpectedLook);
	}
	if (!TestTrue(TEXT("Builds the selected outfit on the character rig"), Appearance->ApplyWorldObject(Object, 100.f))) return false;
	auto* Torso = Cast<UProceduralMeshComponent>(Appearance->GetPartMesh(ACETenassaArmor::TorsoPart));
	if (!Torso || !Torso->GetProcMeshSection(0)) return false;
	TArray<UTexture*> StockPaint;
	TArray<int32> StockIndexCounts;
	for (int32 Slot = 0; Slot < Torso->GetNumSections(); ++Slot)
	{
		UTexture* Paint = nullptr;
		if (const auto* Material = Torso->GetMaterial(Slot)) Material->GetTextureParameterValue(TEXT("ACETexture"), Paint);
		StockPaint.Add(Paint);
		StockIndexCounts.Add(Torso->GetProcMeshSection(Slot)->ProcIndexBuffer.Num());
	}
	const FBox RoomBounds = Room->CellMesh->Bounds.GetBox();
	const FVector Inward = (RoomBounds.GetCenter() - Mounts[0]).GetSafeNormal2D();
	const FVector AlongWall = FVector::CrossProduct(FVector::UpVector, Inward);
	FVector Feet = Mounts[0] + 345. * Inward + 112. * AlongWall;
	Feet.Z = RoomBounds.Min.Z;
	Actor->SetActorLocation(Feet);
	const FVector CameraSide = (Mounts[0] - Feet).GetSafeNormal2D().RotateAngleAxis(31., FVector::UpVector);
	const FVector LocalView(-.68, -1., 0.);
	const FVector InitialView = Torso->GetComponentTransform().TransformVectorNoScale(LocalView).GetSafeNormal();
	Actor->SetActorRotation(FRotator(0., CameraSide.Rotation().Yaw - InitialView.Rotation().Yaw, 0.));
	const FVector Front = Torso->GetComponentTransform().TransformVectorNoScale(LocalView).GetSafeNormal();
	const FVector Chest = Torso->GetComponentTransform().TransformPosition(FVector(0., -7., 13.));

	auto* Capture = NewObject<USceneCaptureComponent2D>(Actor);
	auto* Target = NewObject<UTextureRenderTarget2D>(Capture);
	Target->InitAutoFormat(1100, 760);
	Capture->TextureTarget = Target;
	Capture->CaptureSource = SCS_FinalColorLDR;
	Capture->bCaptureEveryFrame = false;
	Capture->bCaptureOnMovement = false;
	Capture->ShowFlags.SetEyeAdaptation(false);
	Capture->ShowFlags.SetFog(false);
	Capture->PrimitiveRenderMode = ESceneCapturePrimitiveRenderMode::PRM_UseShowOnlyList;
	Capture->ShowOnlyActorComponents(Actor);
	Capture->ShowOnlyActorComponents(Room);
	Capture->RegisterComponentWithWorld(World);
	auto SaveFrame = [&](const FVector& Eye, const FVector& Focus, float Fov, const FString& File)
	{
		Capture->FOVAngle = Fov;
		Capture->SetWorldLocationAndRotation(Eye, (Focus - Eye).Rotation());
		World->SendAllEndOfFrameUpdates();
		Capture->CaptureScene();
		FlushRenderingCommands();
		TArray<FColor> Pixels;
		if (!Target->GameThread_GetRenderTargetResource()->ReadPixels(Pixels)) return false;
		for (auto& Pixel : Pixels) Pixel.A = 255;
		TArray64<uint8> PNG;
		FImageUtils::PNGCompressImageArray(1100, 760, Pixels, PNG);
		return FFileHelper::SaveArrayToFile(PNG, *(Folder / File));
	};
	auto SaveViews = [&](const TCHAR* State)
	{
		for (int32 View = 0; View < 3; ++View)
		{
			const bool bGameplay = View > 0;
			const FVector Direction = View == 2 ? Front.RotateAngleAxis(156., FVector::UpVector) : Front;
			const FVector Eye = Chest + Direction * (bGameplay ? 202. : 99.) + FVector::UpVector * (bGameplay ? 28. : 10.);
			const FVector Focus = bGameplay ? Chest - FVector::UpVector * 23. : Chest;
			const TCHAR* ViewName = View == 2 ? TEXT("Back") : bGameplay ? TEXT("Gameplay") : TEXT("Close");
			const FString File = FString::Printf(TEXT("%s-%s-%s.png"), OutfitName, ViewName, State);
			if (!SaveFrame(Eye, Focus, bGameplay ? 69.f : 53.f, File)) return false;
		}
		if (bYoroi)
		{
			const FVector Face = Chest + FVector::UpVector * 39.;
			const FVector Direction = Front.RotateAngleAxis(18., FVector::UpVector);
			if (!SaveFrame(Face + Direction * 112., Face, 39.f,
				FString::Printf(TEXT("Yoroi-Face-%s.png"), State))) return false;
		}
		return true;
	};
	FAssetCompilingManager::Get().FinishAllCompilation();
	if (!TestTrue(TEXT("Saves stock armor captures"), SaveViews(TEXT("Before")))) return false;
	if (bChainmail || bYoroi)
	{
		auto SaveTurn = [&](const TCHAR* State)
		{
			const FRotator Pose = Actor->GetActorRotation();
			ON_SCOPE_EXIT { Actor->SetActorRotation(Pose); };
			const FVector Eye = Chest + Front * 202. + FVector::UpVector * 28.;
			const FVector Focus = Chest - FVector::UpVector * 23.;
			constexpr int32 Frames = 15;
			for (int32 Frame = 0; Frame < Frames; ++Frame)
			{
				const double Angle = FMath::Lerp(-24., 42., double(Frame) / (Frames - 1));
				Actor->SetActorRotation(Pose + FRotator(0., Angle, 0.));
				if (!SaveFrame(Eye, Focus, 69.f, FString::Printf(TEXT("%s-Turn-%s-%02d.png"), OutfitName, State, Frame)))
					return false;
			}
			return true;
		};
		if (bYoroi && !TestTrue(TEXT("Saves stock Yoroi turn"), SaveTurn(TEXT("Before")))) return false;
		FACEBuiltSetupMesh Built;
		if (!Dat->BuildSetupAppearance(Object.SetupId, Object.Appearance, 100.f, Built)) return false;
		struct FChainmailPart
		{
			int32 Index;
			UProceduralMeshComponent* Mesh;
			TArray<int32> Sections;
		};
		TArray<FChainmailPart> MailParts;
		int32 EnhancedCount = 0;
		for (const int32 Part : ArmorParts)
		{
			auto* Mesh = Cast<UProceduralMeshComponent>(Appearance->GetPartMesh(Part));
			if (!Mesh || !Built.Parts.IsValidIndex(Part)) continue;
			auto& MailPart = MailParts.Add_GetRef({Part, Mesh, {}});
			TSet<UTexture*> Artwork;
			for (const auto& Surface : Built.Parts[Part].Sections)
			{
				TArray<uint8> Bytes;
				if (!Dat->GetPortalDat()->ReadFile(Surface.SurfaceId, Bytes)) continue;
				FACEDatSurface Source;
				FACEDatCursor Cursor(Bytes);
				if (!ACEDatUnpack::UnpackSurface(Cursor, Source)) continue;
				if (!ArmorTextures.ContainsByPredicate([&](const auto& Swap)
				{
					return Swap.PartIndex == Part &&
						(Swap.OldTexture == Source.OrigTextureId || Swap.NewTexture == Source.OrigTextureId);
				})) continue;
				uint8 Wrap = 0;
				for (const FVector2D& UV : Surface.UVs)
				{
					if (UV.X < -KINDA_SMALL_NUMBER || UV.X > 1.0 + KINDA_SMALL_NUMBER) Wrap |= 1;
					if (UV.Y < -KINDA_SMALL_NUMBER || UV.Y > 1.0 + KINDA_SMALL_NUMBER) Wrap |= 2;
				}
				const auto* Material = Dat->GetOrCreateResolvedMaterial(Surface.SurfaceId, Part, Object.Appearance,
					0.f, Wrap, Built.Parts[Part].OriginalPaletteId);
				UTexture* Texture = nullptr;
				if (Material && Material->GetTextureParameterValue(TEXT("ACETexture"), Texture) && Texture)
					Artwork.Add(Texture);
			}
			for (int32 Section = 0; Section < Mesh->GetNumSections(); ++Section)
			{
				auto* Stock = Mesh->GetMaterial(Section);
				UTexture* Texture = nullptr;
				if (!Stock || !Stock->GetTextureParameterValue(TEXT("ACETexture"), Texture) || !Artwork.Contains(Texture))
					continue;
				auto* Finish = Dat->CreateFacilityLightMaterial(Stock, UACEDatSubsystem::EFacilitySurface::Armor, Mesh);
				if (!Finish) continue;
				Finish->SetScalarParameterValue(TEXT("FacilityMaskFinish"), 0.f);
				Finish->SetScalarParameterValue(TEXT("FacilityArmorFinishProfile"), bYoroi ? 3.f : 1.f);
				Finish->SetScalarParameterValue(TEXT("FacilityReliefCm"), bYoroi ? .63f : .48f);
				Dat->UpdateWorldObjectLighting(Finish, true, true);
				Mesh->SetMaterial(Section, Finish);
				MailPart.Sections.Add(Section);
				++EnhancedCount;
			}
		}
		if (!TestTrue(TEXT("Enhances material across the outfit"), EnhancedCount >= 6)) return false;
		AddInfo(FString::Printf(TEXT("Enhanced %d stock %s sections"), EnhancedCount, OutfitName));
		FAssetCompilingManager::Get().FinishAllCompilation();
		if (bYoroi)
		{
			if (!TestTrue(TEXT("Saves prior Yoroi finish"), SaveViews(TEXT("Previous")))) return false;
			int32 ChestSections = 0, OverlapSections = 0;
			for (const auto& Part : MailParts)
			{
				const bool bChest = Part.Index == ACETenassaArmor::TorsoPart;
				// Waist, tassets and upper arms carry the stacked plates.
				const bool bOverlap = Part.Index == 0 || Part.Index == 1 || Part.Index == 5 || Part.Index == 10 || Part.Index == 13;
				if (!bChest && !bOverlap) continue;
				for (int32 Section : Part.Sections)
				{
					auto* Finish = CastChecked<UMaterialInstanceDynamic>(Part.Mesh->GetMaterial(Section));
					Finish->SetScalarParameterValue(TEXT("FacilityArmorFinishProfile"), bChest ? 4.f : 5.f);
					Finish->SetScalarParameterValue(TEXT("FacilityReliefCm"), bChest ? .32f : .85f);
				}
				(bChest ? ChestSections : OverlapSections) += Part.Sections.Num();
			}
			AddInfo(FString::Printf(TEXT("Smoothed %d chest sections and deepened %d overlapping plate sections"),
				ChestSections, OverlapSections));
			if (!TestTrue(TEXT("Refines both cuirass and overlapping plates"), ChestSections > 0 && OverlapSections > 0)) return false;
			if (!TestTrue(TEXT("Captures the previous Yoroi before contour refinement"), SaveViews(TEXT("ContoursBefore"))))
				return false;

			int32 RoundedArmor = 0, RoundedFace = 0;
			for (const auto& Part : MailParts)
			{
				const bool bCuirass = Part.Index == ACETenassaArmor::TorsoPart;
				const bool bArm = Part.Index == 10 || Part.Index == 11 || Part.Index == 13 || Part.Index == 14;
				if (bCuirass || bArm)
					for (int32 Section : Part.Sections)
						RoundedArmor += ACETenassaArmor::RefineYoroiContour(*Part.Mesh, Section, bCuirass ? .75 : 1.35);
				if (Part.Index != 16) continue;
				TArray<int32> SkinSections;
				for (int32 Section = 0; Section < Part.Mesh->GetNumSections(); ++Section)
				{
					// All authored Kabuton sections are in the armor list.
					if (Part.Sections.Contains(Section) || !Part.Mesh->IsHighestDetailSection(Section)) continue;
					auto* Skin = Dat->CreateFacilityLightMaterial(Part.Mesh->GetMaterial(Section),
						UACEDatSubsystem::EFacilitySurface::Armor, Part.Mesh);
					if (!Skin || !Part.Mesh->GetProcMeshSection(Section)) continue;
					Skin->SetScalarParameterValue(TEXT("FacilityMaskFinish"), 0.f);
					Skin->SetScalarParameterValue(TEXT("FacilityArmorFinishProfile"), 6.f);
					Skin->SetScalarParameterValue(TEXT("FacilityReliefCm"), 0.f);
					Dat->UpdateWorldObjectLighting(Skin, true, true);
					Part.Mesh->SetMaterial(Section, Skin);
					SkinSections.Add(Section);
				}
				RoundedFace += ACETenassaArmor::RefineYoroiFace(*Part.Mesh, SkinSections);
			}
			AddInfo(FString::Printf(TEXT("Rounded %d selected armor surfaces and %d exposed face sections"), RoundedArmor, RoundedFace));
			if (!TestTrue(TEXT("Refines armor and exposed facial contours"), RoundedArmor > 0 && RoundedFace > 0)) return false;
			FAssetCompilingManager::Get().FinishAllCompilation();
			return TestTrue(TEXT("Saves refined Yoroi under the same torch"), SaveViews(TEXT("After")) && SaveTurn(TEXT("After")));
		}
		if (!TestTrue(TEXT("Saves the prior chainmail finish"), SaveViews(TEXT("Previous")) && SaveTurn(TEXT("Previous")))) return false;
		int32 Refined = 0, CoifSections = 0;
		for (const auto& Part : MailParts)
		{
			Refined += ACETenassaArmor::RefineChainmailDrape(*Part.Mesh, Part.Sections, Part.Index, 100.f);
			if (Part.Index != 16) continue;
			for (int32 Section : Part.Sections)
			{
				auto* Finish = CastChecked<UMaterialInstanceDynamic>(Part.Mesh->GetMaterial(Section));
				Finish->SetScalarParameterValue(TEXT("FacilityArmorFinishProfile"), 2.f);
				++CoifSections;
			}
		}
		AddInfo(FString::Printf(TEXT("Refined folds on %d sections and softened sheen on %d coif sections"), Refined, CoifSections));
		if (!TestTrue(TEXT("Applies folds and softened coif to the original suit"), Refined > 0 && CoifSections > 0)) return false;
		return TestTrue(TEXT("Saves refined chainmail under the same torch"), SaveViews(TEXT("After")) && SaveTurn(TEXT("After")));
	}
	auto* Finish = ACETenassaArmor::Apply(*Torso, *Dat, VisibleTorso, 100.f, true, true, false);
	if (!TestNotNull(TEXT("Applies the Tenassa preview"), Finish)) return false;
	const int32 ChangedSlot = Torso->GetMaterials().IndexOfByKey(Finish);
	if (!TestTrue(TEXT("Refined plate is assigned to a torso section"), StockPaint.IsValidIndex(ChangedSlot))) return false;
	const auto* Refined = Torso->GetProcMeshSection(ChangedSlot);
	UTexture* PreservedPaint = nullptr;
	Finish->GetTextureParameterValue(TEXT("ACETexture"), PreservedPaint);
	TestTrue(TEXT("Equipped paint and palette are retained"), StockPaint[ChangedSlot] && StockPaint[ChangedSlot] == PreservedPaint);
	TestTrue(TEXT("Chest gains render-only geometry"), Refined->ProcIndexBuffer.Num() > StockIndexCounts[ChangedSlot] && !Refined->bEnableCollision);
	if (VisibleTorso == ACETenassaArmor::ReawakenerTorso)
	{
		TSet<int32> RefinedParts;
		TMap<UProceduralMeshComponent*, uint32> OutfitMeshes;
		for (const auto& Piece : Object.Appearance.AnimPartChanges)
		{
			if (RefinedParts.Contains(Piece.PartIndex)) continue;
			auto* Mesh = Cast<UProceduralMeshComponent>(Appearance->GetPartMesh(Piece.PartIndex));
			if (!Mesh || Mesh == Torso) continue;
			const auto Materials = Mesh->GetMaterials();
			if (ACETenassaArmor::RefineOutfitPart(*Mesh, Piece.PartId, 100.f) > 0)
			{
				RefinedParts.Add(Piece.PartIndex);
				OutfitMeshes.Add(Mesh, Piece.PartId);
				TestTrue(TEXT("Rounded outfit piece retains all material slots"), Materials == Mesh->GetMaterials());
			}
		}
		TestTrue(TEXT("The outfit shares one rounding pass across several equipped parts"), RefinedParts.Num() > 6);
		Finish->SetScalarParameterValue(TEXT("FacilityArmorWear"), ACETenassaArmor::ChestWear);
		TArray<UMaterialInstanceDynamic*> ArmFinishes;
		for (const auto& Piece : OutfitMeshes)
			ArmFinishes.Append(ACETenassaArmor::ApplyOutfitWear(*Piece.Key, *Dat, Piece.Value, true, true));
		TestTrue(TEXT("Applies worn-metal texture to equipped arm plates"), ArmFinishes.Num() >= 4);
		TArray<UMaterialInstanceDynamic*> PlateFinishes = ArmFinishes;
		PlateFinishes.Add(Finish);
		for (auto* Plate : PlateFinishes) Plate->SetScalarParameterValue(TEXT("FacilityPlateSheen"), 0.f);
		FAssetCompilingManager::Get().FinishAllCompilation();
		if (!TestTrue(TEXT("Saves the previous finish under the same torch"), SaveViews(TEXT("Previous")))) return false;
		for (auto* Plate : PlateFinishes) Plate->SetScalarParameterValue(TEXT("FacilityPlateSheen"), 1.f);
		AddInfo(FString::Printf(TEXT("Applied green plate sheen to the chest and %d arm sections"), ArmFinishes.Num()));
	}
	FAssetCompilingManager::Get().FinishAllCompilation();
	return TestTrue(TEXT("Saves enhanced breastplate captures"), SaveViews(TEXT("After")));
}
#endif
