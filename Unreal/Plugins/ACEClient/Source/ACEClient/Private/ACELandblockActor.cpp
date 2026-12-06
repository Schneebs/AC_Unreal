#include "ACELandblockActor.h"
#include "Sky/ACELegionsEnvironment.h"
#include "ACEOutdoorStudy.h"
#include "ACEOutdoorVegetation.h"
#include "ACEDatSubsystem.h"
#include "ACEOutdoorBoulders.h"
#include "ACEOutdoorBroadleaf.h"
#include "ACEFacilityFurniture.h"
#include "ACERuntimeOptions.h"
#include "ACEClientSubsystem.h"
#include "ACERegionSceneryActor.h"
#include "ACEScriptComponent.h"
#include "ACECharacterAppearanceComponent.h"
#include "ACETypes.h"
#include "Dat/ACEDatFileTypes.h"
#include "ProceduralMeshComponent.h"
#include "Components/BoxComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Components/MeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "HAL/PlatformTime.h"
#include "Misc/App.h"
#include "Misc/CommandLine.h"
#if WITH_EDITOR
#include "Dat/ACELandblockMeshBuilder.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpressionConstant.h"
#include "Materials/MaterialExpressionMultiply.h"
#include "Materials/MaterialExpressionVertexColor.h"
#endif

namespace
{
	/** Shared across all landblock actors — 11×11 × 14ms scenery cooks was the FPS cliff. */
	uint64 GSceneryBudgetFrame = MAX_uint64;
	double GSceneryBudgetUsedSec = 0.0;
	constexpr double GSceneryGlobalBudgetSec = 0.004; // 4ms total per frame

#if WITH_EDITOR
	enum class EStudyGrass { Original, Fuller, Layered };

	void AddOutdoorStudyGrass(AACELandblockActor& Block, UACEDatSubsystem& Dat, EStudyGrass Style)
	{
		if (uint32(Block.LandblockId) != ACEOutdoorStudy::DefaultBlock ||
			!FParse::Param(FCommandLine::Get(), TEXT("ACEOutdoorStudy"))) return;
		const auto* Land = Dat.GetOrBuildLandblockMesh(Block.LandblockId, Block.WorldScale);
		if (!Land) return;
		const bool bLayered = Style == EStudyGrass::Layered;
		const bool bFuller = Style != EStudyGrass::Original;
		const FName Tag(bLayered ? TEXT("ACEOutdoorStudyLayeredGrass") :
			(bFuller ? TEXT("ACEOutdoorStudyFullGrass") : TEXT("ACEOutdoorStudyGrass")));
		TInlineComponentArray<UProceduralMeshComponent*> Components(&Block);
		for (const auto* Component : Components)
			if (Component->ComponentHasTag(Tag)) return;

		const float Scale = Block.WorldScale;
		const FVector Center(-138.184 * Scale, 88.552 * Scale, 0.);
		const double Radius = 36. * Scale;
		FRandomStream Random(0x4BE3A);
		TArray<FVector> Positions, Normals;
		TArray<int32> Indices;
		TArray<FLinearColor> Colors;
		constexpr int32 MaskSize = 32;
		FACELandblockMeshBuilder MaskBuilder(Dat.GetPortalDat(), nullptr, Dat.GetTextureResolver());
		for (const auto& Tile : Land->Sections)
		{
			FBox Bounds(ForceInit);
			for (const FVector& V : Tile.Vertices) Bounds += V;
			if (!Bounds.IsValid || Bounds.Min.X > Center.X + Radius || Bounds.Max.X < Center.X - Radius ||
				Bounds.Min.Y > Center.Y + Radius || Bounds.Max.Y < Center.Y - Radius || !Tile.HasBakedTexture() ||
				Tile.UVs.Num() != Tile.Vertices.Num()) continue;
			const auto Pixels = Tile.GetBakedPixels();
			if (Pixels.Num() != Tile.BakeWidth * Tile.BakeHeight) continue;
			TArray<FColor> CoverageMask;
			if (bLayered && !MaskBuilder.BakeGrassCoverage(Tile.PCode, CoverageMask, MaskSize)) continue;
			for (int32 I = 0; I + 2 < Tile.Triangles.Num(); I += 3)
			{
				const int32 A = Tile.Triangles[I], B = Tile.Triangles[I + 1], C = Tile.Triangles[I + 2];
				const FVector X = Tile.Vertices[B] - Tile.Vertices[A], Y = Tile.Vertices[C] - Tile.Vertices[A];
				const FVector Cross = FVector::CrossProduct(X, Y);
				if (FMath::Abs(Cross.GetSafeNormal().Z) < .69) continue;
				const double Density = bLayered ? 7.4 : (bFuller ? 1.85 : 1.);
				const int32 Samples = FMath::Clamp(FMath::RoundToInt(FMath::Abs(Cross.Z) / (Scale * Scale) * Density),
					1, bLayered ? 4600 : 1500);
				for (int32 Sample = 0; Sample < Samples; ++Sample)
				{
					float U = Random.FRand(), V = Random.FRand();
					if (U + V > 1.f) { U = 1.f - U; V = 1.f - V; }
					const FVector P = Tile.Vertices[A] + U * X + V * Y;
					const float Distance = FVector::Dist2D(P, Center);
					if (Distance < 1.25 * Scale || Distance >= Radius ||
						Random.FRand() < FMath::SmoothStep(.72 * Radius, Radius, double(Distance))) continue;
					const FVector Patch = (P - Center) / Scale;
					const float UpperSlope = bLayered ? float(FMath::SmoothStep(1.3, 7.5, Patch.Z - 64.969)) : 0.f;
					const double Growth = .52 + .22 * FMath::Sin(Patch.X * .52 + FMath::Sin(Patch.Y * .61)) +
						.20 * FMath::Cos(Patch.Y * .68 - FMath::Sin(Patch.X * .35));
					if (Style == EStudyGrass::Fuller && Random.FRand() > FMath::SmoothStep(.20, .74, Growth)) continue;
					const FVector2D UV = Tile.UVs[A] + U * (Tile.UVs[B] - Tile.UVs[A]) + V * (Tile.UVs[C] - Tile.UVs[A]);
					const int32 TX = FMath::Clamp(FMath::FloorToInt(UV.X * Tile.BakeWidth), 0, Tile.BakeWidth - 1);
					const int32 TY = FMath::Clamp(FMath::FloorToInt(UV.Y * Tile.BakeHeight), 0, Tile.BakeHeight - 1);
					const FColor Color = Pixels[TY * Tile.BakeWidth + TX];
					if (!bLayered && (Color.G < 27 || Color.G < Color.R * .93f || Color.G < Color.B * 1.13f)) continue;
					float Suitability = 1.f;
					if (bLayered)
					{
						const double XMask = FMath::Clamp(UV.X * MaskSize - .5, 0., MaskSize - 1.);
						const double YMask = FMath::Clamp(UV.Y * MaskSize - .5, 0., MaskSize - 1.);
						const int32 X0 = FMath::FloorToInt(XMask), Y0 = FMath::FloorToInt(YMask);
						const int32 X1 = FMath::Min(X0 + 1, MaskSize - 1), Y1 = FMath::Min(Y0 + 1, MaskSize - 1);
						auto Row = [&](int32 Y)
						{
							return FMath::Lerp(double(CoverageMask[Y * MaskSize + X0].R),
								double(CoverageMask[Y * MaskSize + X1].R), XMask - X0);
						};
						Suitability = float(FMath::Lerp(Row(Y0), Row(Y1), YMask - Y0) / 255.);
						const float CrestPockets = float(FMath::SmoothStep(.10, .72, Growth +
							.20 * FMath::Sin(Patch.X * .33 - Patch.Y * .25)));
						const float Coverage = Suitability * FMath::Lerp(.43f, .85f, float(Growth))
							* FMath::Lerp(1.f, .18f + .53f * CrestPockets, UpperSlope);
						if (Random.FRand() > Coverage) continue;
					}
					const auto Local = FLinearColor::FromSRGBColor(Color);
					const auto Grass = bLayered
						? FMath::Lerp(FMath::Lerp(Local, FLinearColor(.127f, .142f, .034f), .58f),
							FLinearColor(.119f, .112f, .041f), .75f * UpperSlope)
						: bFuller
						? FMath::Lerp(Local, FLinearColor(.094f, .158f, .029f), .86f)
						: FMath::Lerp(Local, FLinearColor(.092f, .17f, .032f), .69f);
					const float Lean = Random.FRandRange(0.f, UE_TWO_PI);
					const int32 BladeCount = bFuller && Growth > .64 ? (bLayered ? 4 : 5) : 3;
					for (int32 Blade = 0; Blade < BladeCount; ++Blade)
					{
						const double Angle = Lean + Random.FRandRange(-1.25f, 1.25f);
						const FVector Bend(FMath::Cos(Angle), FMath::Sin(Angle), 0.);
						const FVector Side(-Bend.Y, Bend.X, 0.);
						FVector Foot = bFuller ? (Bend * Random.FRandRange(.012f, bLayered ? .115f : .068f)) * Scale : FVector::ZeroVector;
						Foot.Z = -(Cross.X * Foot.X + Cross.Y * Foot.Y) / Cross.Z;
						const FVector Root = P + Foot - FVector(0, 0, .013 * Scale);
						const double Height = Scale * (bLayered ? Random.FRandRange(.13f, .30f) *
							(1.f - .48f * UpperSlope) * FMath::Lerp(.66f, 1.10f, Suitability) :
							(bFuller ? Random.FRandRange(.14f, .26f) : Random.FRandRange(.095f, .20f)));
						const double Width = Scale * (bLayered ? Random.FRandRange(.007f, .016f) :
							(bFuller ? Random.FRandRange(.015f, .028f) : Random.FRandRange(.011f, .023f)));
						const FVector Mid = Root + Bend * Height * .14 + FVector(0, 0, Height * .58);
						const FVector Tip = Root + Bend * Height * .51 + FVector(0, 0, Height);
						const int32 Start = Positions.Num();
						if (bLayered)
						{
							const FVector Upper = Root + Bend * Height * .31 + FVector(0, 0, Height * .83);
							Positions.Append({Root - Side * Width, Root + Side * Width,
								Mid - Side * Width * .74, Mid + Side * Width * .74,
								Upper - Side * Width * .35, Upper + Side * Width * .35, Tip});
							Indices.Append({Start, Start + 2, Start + 1, Start + 1, Start + 2, Start + 3,
								Start + 2, Start + 4, Start + 3, Start + 3, Start + 4, Start + 5, Start + 4, Start + 6, Start + 5});
							const FVector N = (FVector::UpVector + Bend * .25).GetSafeNormal();
							for (int32 Vertex = 0; Vertex < 7; ++Vertex) Normals.Add(N);
							const auto M = Grass * Random.FRandRange(.73f, 1.30f);
							const auto TipColor = FMath::Lerp(M * 1.12f, FLinearColor(.18f, .177f, .053f), .32f * UpperSlope);
							Colors.Append({M * .34f, M * .34f, M * .67f, M * .73f, M * .91f, M * .96f, TipColor});
							continue;
						}
						Positions.Append({Root - Side * Width, Root + Side * Width,
							Mid - Side * Width * .60, Mid + Side * Width * .60, Tip});
						Indices.Append({Start, Start + 2, Start + 1, Start + 1, Start + 2, Start + 3, Start + 2, Start + 4, Start + 3});
						const FVector LightNormal = (FVector::UpVector + Bend * .27).GetSafeNormal();
						for (int32 Vertex = 0; Vertex < 5; ++Vertex) Normals.Add(LightNormal);
						const auto M = Grass * Random.FRandRange(.68f, 1.30f);
						if (bFuller) Colors.Append({M * .35f, M * .35f, M * .82f, M * .86f, M});
						else Colors.Append({M * .30f, M * .30f, M * .78f, M * .80f, M});
					}
				}
			}
		}
		if (Indices.IsEmpty()) return;

		UMaterialInterface* Material = Dat.GetVertexColorMaterial();
		if (!bFuller)
		{
			// Keep the previous preview material for the matched comparison.
			auto* Previous = NewObject<UMaterial>(GetTransientPackage());
			Previous->SetShadingModel(MSM_DefaultLit);
			Previous->TwoSided = true;
			auto* Editor = Previous->GetEditorOnlyData();
			auto* Color = NewObject<UMaterialExpressionVertexColor>(Previous);
			auto* Rough = NewObject<UMaterialExpressionConstant>(Previous);
			Rough->R = .93f;
			auto* Fill = NewObject<UMaterialExpressionMultiply>(Previous);
			Fill->A.Expression = Color;
			Fill->ConstB = .32f;
			Editor->ExpressionCollection.AddExpression(Color);
			Editor->ExpressionCollection.AddExpression(Rough);
			Editor->ExpressionCollection.AddExpression(Fill);
			Editor->BaseColor.Connect(0, Color);
			Editor->Roughness.Connect(0, Rough);
			Editor->EmissiveColor.Connect(0, Fill);
			Previous->PostEditChange();
			Material = Previous;
		}

		auto* GrassMesh = NewObject<UProceduralMeshComponent>(&Block, Tag);
		GrassMesh->ComponentTags.Add(Tag);
		GrassMesh->SetupAttachment(Block.GetRootComponent());
		GrassMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		GrassMesh->SetGenerateOverlapEvents(false);
		GrassMesh->SetCanEverAffectNavigation(false);
		GrassMesh->SetCastShadow(false);
		GrassMesh->SetCullDistance(6500.f);
		GrassMesh->SetMaterial(0, Material);
		GrassMesh->CreateMeshSection_LinearColor(0, Positions, Indices, Normals, {}, Colors, {}, false);
		GrassMesh->RegisterComponent();
	}

	void AddOutdoorStudyGroundCover(AACELandblockActor& Block, UACEDatSubsystem& Dat)
	{
		if (ACEOutdoorStudy::IsGroundStudy()) return;
		AddOutdoorStudyGrass(Block, Dat, EStudyGrass::Layered);
		FString Capture;
		if (FParse::Value(FCommandLine::Get(), TEXT("ACEOutdoorCaptureDir="), Capture))
		{
			AddOutdoorStudyGrass(Block, Dat, EStudyGrass::Fuller);
			AddOutdoorStudyGrass(Block, Dat, EStudyGrass::Original);
		}
	}
#endif
}

bool AACELandblockActor::RefineBuildingSelectionHit(const UPrimitiveComponent* HitComponent,
	const FVector& Start, const FVector& End, double& ClosestDistance) const
{
	for (const FBuildingShell& Shell : BuildingShells)
	{
		if (HitComponent != Shell.Mesh && HitComponent != Shell.CollisionMesh) continue;
		const auto* GI = GetGameInstance();
		const auto* Dat = GI ? GI->GetSubsystem<UACEDatSubsystem>() : nullptr;
		const auto* Built = Dat ? Dat->FindSetupMesh(Shell.ModelId, WorldScale, Shell.PlacementId) : nullptr;
		if (!Built || !Shell.Mesh) return false; // Retain collision fallback while geometry loads.
		if (IsHidden() || !Shell.Mesh->IsVisible() || Shell.Mesh->bHiddenInGame) return true;
		if (!FMath::LineBoxIntersection(Shell.Mesh->Bounds.GetBox(), Start, End, End-Start)) return true;
		for (const auto& Part : Built->Parts)
		{
			const FTransform Transform = Part.BindTransform * Shell.Mesh->GetComponentTransform();
			const FVector A = Transform.InverseTransformPosition(Start), B = Transform.InverseTransformPosition(End);
			for (const auto& Section : Part.Sections)
			{
				if (Section.bCollisionOnly || Section.bFullyTransparent) continue;
				for (int32 T = 0; T + 2 < Section.Triangles.Num(); T += 3)
				{
					const auto& I = Section.Triangles;
					FVector Point, Normal;
					if (FMath::SegmentTriangleIntersection(A, B, Section.Vertices[I[T]],
						Section.Vertices[I[T+1]], Section.Vertices[I[T+2]], Point, Normal))
						ClosestDistance = FMath::Min(ClosestDistance, FVector::Distance(Start, Transform.TransformPosition(Point)));
				}
			}
		}
		return true;
	}
	return false;
}

AACELandblockActor::AACELandblockActor()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bStartWithTickEnabled = false;
	TerrainMesh = CreateDefaultSubobject<UProceduralMeshComponent>(TEXT("TerrainMesh"));
	TerrainMesh->bPreferCachedDraws = true;
	SetRootComponent(TerrainMesh);
	TerrainMesh->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
	TerrainMesh->SetCollisionObjectType(ECC_WorldStatic);
	TerrainMesh->SetCollisionResponseToAllChannels(ECR_Block);
	TerrainMesh->SetCollisionResponseToChannel(ECC_Pawn, ECR_Block);
	// Mouse pick uses ECC_Visibility on world-object capsules only — terrain must not
	// stop LineTraceMulti (it returns only until the first blocking Visibility hit).
	TerrainMesh->SetCollisionResponseToChannel(ECC_Visibility, ECR_Ignore);
	TerrainMesh->bUseAsyncCooking = true;
	TerrainMesh->bUseComplexAsSimpleCollision = true;
	// Movable: streamer SetActorLocation + attached scenery. Do not cast — a
	// heightfield caster starves CSM of resolution for characters/buildings.
	TerrainMesh->SetMobility(EComponentMobility::Movable);
	TerrainMesh->SetCastShadow(false);
	TerrainMesh->bCastDynamicShadow = false;
	TerrainMesh->bCastFarShadow = false;
	TerrainMesh->bCastInsetShadow = false;
	TerrainMesh->bReceivesDecals = true;
	// Ground-snap ignores this tag while the protocol position is inside an EnvCell.
	TerrainMesh->ComponentTags.Add(FName(TEXT("ACEOutdoorTerrain")));
}

void AACELandblockActor::SetOutdoorTerrainCollisionEnabled(bool bEnabled)
{
	bWantTerrainCollision = bEnabled;
	ApplyDesiredOutdoorTerrainState();
}

void AACELandblockActor::SetOutdoorTerrainHiddenInGame(bool bHideTerrain)
{
	bWantTerrainHidden = bHideTerrain;
	// PView follows the camera, collision follows the player's occupied cell.
	// Looking into a doorway must not remove the ground under outdoor feet.
	ApplyDesiredOutdoorTerrainState();
}

void AACELandblockActor::ApplyDesiredOutdoorTerrainState()
{
	if (!TerrainMesh)
	{
		return;
	}
	const bool bHide = bWantTerrainHidden;
	if (TerrainMesh->bHiddenInGame != bHide || TerrainMesh->IsVisible() == bHide)
	{
		// Only terrain changes visibility. The default DirtyOnly propagation also
		// rebuilds every attached building/scenery proxy at an indoor boundary.
		TerrainMesh->SetMeshDrawVisible(!bHide);
	}
	if (TerrainMesh->CastShadow)
	{
		TerrainMesh->SetCastShadow(false);
	}
	// Indoor: never let the heightfield support the pawn. Async cook / mesh re-apply
	// used to flip QueryAndPhysics back on while the mesh stayed hidden.
	// Keep the cooked heightfield resident across doorways. NoCollision toggles
	// destroy/recreate Chaos bodies. PhysicsOnly with every response ignored keeps
	// the body allocated, excludes channel AND object queries, and produces no
	// physical contacts. Restore the outdoor filters when land is in transit again.
	FCollisionResponseContainer Responses(bWantTerrainCollision ? ECR_Block : ECR_Ignore);
	Responses.SetResponse(ECC_Visibility, ECR_Ignore);
	TerrainMesh->SetCollisionResponseToChannels(Responses);
	TerrainMesh->SetCollisionEnabled(bWantTerrainCollision
		? ECollisionEnabled::QueryAndPhysics : ECollisionEnabled::PhysicsOnly);
}

void AACELandblockActor::SetLandPortalLookOut(bool bLookOut)
{
	if (!TerrainMesh || TerrainMesh->GetNumSections() <= 0)
	{
		return;
	}
	UWorld* World = GetWorld();
	UGameInstance* GI = World ? World->GetGameInstance() : nullptr;
	UACEDatSubsystem* Dat = GI ? GI->GetSubsystem<UACEDatSubsystem>() : nullptr;
	if (!Dat)
	{
		return;
	}
	const int32 Num = TerrainMesh->GetNumSections();
	for (int32 i = 0; i < Num; ++i)
	{
		UMaterialInterface* Cur = TerrainMesh->GetMaterial(i);
		if (UMaterialInterface* Remapped = Dat->RemapLandMaterialForPortalLookOut(Cur, bLookOut))
		{
			TerrainMesh->SetMaterial(i, Remapped);
		}
	}
	TerrainMesh->MarkRenderStateDirty();
}

void AACELandblockActor::SetLandEnvCellFloorPriority(bool bEnable, UACEDatSubsystem* Dat, bool bIndoorLookOut)
{
	if (!TerrainMesh || TerrainMesh->GetNumSections() <= 0)
	{
		return;
	}
	// Resolve coplanar floors by millimetres, not tens of centimetres. The old
	// 22/48 cm depth offset detached contact shadows from correctly grounded feet.
	// Indoor look-out uses the same physical depth as the exterior view.
	(void)bIndoorLookOut;
	// Room geometry already recedes by .0025 AC units behind coplanar
	// furniture. Terrain must sit behind BOTH layers; giving it that same
	// offset caused mansion floors authored at terrain height to fight again.
	const float Bias = bEnable ? WorldScale * 0.005f : 0.f;
	const int32 Num = TerrainMesh->GetNumSections();
	if (AppliedLandDepthBias == Bias && AppliedLandDepthBiasSections == Num)
	{
		return;
	}
	AppliedLandDepthBias = Bias;
	AppliedLandDepthBiasSections = Num;
	for (int32 i = 0; i < Num; ++i)
	{
		UMaterialInterface* Cur = TerrainMesh->GetMaterial(i);
		if (UMaterialInstanceDynamic* Mid = Cast<UMaterialInstanceDynamic>(Cur))
		{
			Mid->SetScalarParameterValue(TEXT("LandDepthBias"), Bias);
		}
		else if (Dat && Cur)
		{
			if (UMaterialInterface* Remapped = Dat->RemapLandMaterialWithDepthBias(Cur, Bias))
			{
				TerrainMesh->SetMaterial(i, Remapped);
			}
		}
	}
	// MID scalar updates enqueue their own uniform-buffer update. Rebuilding the
	// scene proxy reuploads every terrain buffer across the ring at a doorway.
	// The fallback SetMaterial above handles actual material replacement itself.
}

void AACELandblockActor::SetIndoorScenerySuppressed(bool bSuppress, const TArray<int32>& HideBuildingInfoIndices)
{
	if (bIndoorSceneryStateApplied && bIndoorScenerySuppressed == bSuppress
		&& IndoorHideBuildingInfoIndices == HideBuildingInfoIndices
		&& AppliedIndoorSceneryMeshCount == SceneryMeshes.Num()
		&& AppliedIndoorBuildingShellCount == BuildingShells.Num()) return;
	bIndoorSceneryStateApplied = true;
	bIndoorScenerySuppressed = bSuppress;
	ACEOutdoorVegetation::SetEnabled(*this, (bFullResDetail || bGrassRing) && !bSuppress);
	IndoorHideBuildingInfoIndices = HideBuildingInfoIndices;
	AppliedIndoorSceneryMeshCount = SceneryMeshes.Num();
	AppliedIndoorBuildingShellCount = BuildingShells.Num();
	// Camera occupancy does not unload the outdoor setup. Retain detail resources
	// in the landblock keep ring; hide them only when its detail level changes.
	auto SetDetail = [this](UPrimitiveComponent* Mesh, bool bCollisionOnly = false)
	{
		if (!Mesh) return;
		Mesh->SetHiddenInGame(!bFullResDetail || bCollisionOnly);
		Mesh->SetVisibility(bFullResDetail && !bCollisionOnly);
		if (!bFullResDetail)
		{
			if (!SuspendedSceneryCollision.Contains(Mesh))
				SuspendedSceneryCollision.Add(Mesh, Mesh->GetCollisionEnabled());
			Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		}
		else if (const auto* Previous = SuspendedSceneryCollision.Find(Mesh))
		{
			Mesh->SetCollisionEnabled(*Previous);
			SuspendedSceneryCollision.Remove(Mesh);
		}
	};
	for (UProceduralMeshComponent* Mesh : SceneryMeshes) SetDetail(Mesh);
	for (const FBuildingShell& Shell : BuildingShells)
	{
		SetDetail(Shell.Mesh);
		SetDetail(Shell.CollisionMesh, true);
	}
	for (const auto& Pair : SceneryHisms) SetDetail(Pair.Value);
	for (const auto& Pair : MatchingSceneryVisuals)
	{
		Pair.Value->SetHiddenInGame(!bFullResDetail);
		Pair.Value->SetVisibility(bFullResDetail);
	}
	for (AACERegionSceneryActor* Scenery : AnimatedScenery)
	{
		if (!Scenery) continue;
		Scenery->SetActorHiddenInGame(!bFullResDetail);
		Scenery->SetActorEnableCollision(bFullResDetail);
		if (Scenery->Appearance) Scenery->Appearance->SetComponentTickEnabled(bFullResDetail);
		if (Scenery->ScriptComponent) Scenery->ScriptComponent->SetComponentTickEnabled(bFullResDetail);
	}
}

void AACELandblockActor::SetBuildingShellsBlockPawn(bool bBlockPawn)
{
	SetBuildingShellsBlockPawn(bBlockPawn, TArray<int32>());
}

void AACELandblockActor::SetBuildingShellsBlockPawn(bool bBlockPawn, const TArray<int32>& IgnoreBuildingIndices)
{
	const int32 ShellCount = BuildingMeshIndices.Num() + BuildingShells.Num() + SceneryMeshes.Num();
	uint32 IgnoreHash = GetTypeHash(IgnoreBuildingIndices.Num());
	for (int32 Idx : IgnoreBuildingIndices)
	{
		IgnoreHash = HashCombine(IgnoreHash, GetTypeHash(Idx));
	}
	if (bBuildingShellPawnApplied
		&& bLastBuildingShellBlockPawn == bBlockPawn
		&& AppliedBuildingShellCount == ShellCount
		&& AppliedBuildingShellIgnoreHash == IgnoreHash)
	{
		return;
	}
	bBuildingShellPawnApplied = true;
	bLastBuildingShellBlockPawn = bBlockPawn;
	AppliedBuildingShellCount = ShellCount;
	AppliedBuildingShellIgnoreHash = IgnoreHash;

	TSet<int32> IgnoreSet;
	IgnoreSet.Reserve(IgnoreBuildingIndices.Num());
	for (int32 Idx : IgnoreBuildingIndices)
	{
		IgnoreSet.Add(Idx);
	}

	auto ApplyPawnResponse = [&](UPrimitiveComponent* Mesh, int32 InfoIndex)
	{
		if (!Mesh)
		{
			return;
		}
		const bool bIgnore = !bBlockPawn
			|| (InfoIndex != INDEX_NONE && IgnoreSet.Contains(InfoIndex));
		Mesh->SetCollisionResponseToChannel(ECC_Pawn, bIgnore ? ECR_Ignore : ECR_Block);
		// SetCollisionResponseToChannel updates the live physics filter itself.
		// Recreating all scenery bodies here made every doorway crossing a hitch,
		// including bodies whose response had not changed at all.
	};

	for (int32 i = 0; i < SceneryMeshes.Num(); ++i)
	{
		UProceduralMeshComponent* Mesh = SceneryMeshes[i];
		if (!Mesh)
		{
			continue;
		}
		int32 InfoIndex = INDEX_NONE;
		const int32 BldgSlot = BuildingMeshIndices.IndexOfByKey(i);
		if (BldgSlot != INDEX_NONE && BuildingInfoIndices.IsValidIndex(BldgSlot))
		{
			InfoIndex = BuildingInfoIndices[BldgSlot];
		}
		// Indoor: EnvCell PhysicsBSP owns the room. Stab stairs + neighbor shells both
		// blocking pawn crushed the capsule through the floor / out of the building.
		ApplyPawnResponse(Mesh, InfoIndex);
	}
	for (const FBuildingShell& Shell : BuildingShells)
	{
		ApplyPawnResponse(Shell.Mesh, Shell.InfoIndex);
		ApplyPawnResponse(Shell.CollisionMesh, Shell.InfoIndex);
	}
}

bool AACELandblockActor::IsOutdoorTerrainMeshReady() const
{
	const bool bSceneryOnly = TerrainMesh && TerrainMesh->bHiddenInGame;
	if (bSceneryOnly)
	{
		return true;
	}
	return TerrainMesh && TerrainMesh->GetNumSections() > 0;
}

bool AACELandblockActor::IsLandblockReady() const
{
	// Scenery-only children (chunk mode): terrain lives on the parent chunk.
	const bool bSceneryOnly = TerrainMesh && TerrainMesh->bHiddenInGame;
	if (!bSceneryOnly)
	{
		if (!TerrainMesh || TerrainMesh->GetNumSections() <= 0)
		{
			return false;
		}
		if (!TerrainMesh->IsCollisionEnabled() && bWantTerrainCollision)
		{
			return false;
		}
	}
	// Buildings/stabs must finish; RegionDesc flora may still stream after reveal.
	for (const FPendingScenery& Item : PendingScenery)
	{
		if (Item.bBuilding)
		{
			return false;
		}
	}
	return true;
}

bool AACELandblockActor::IsPlacementCollisionReady() const
{
	if (!IsLandblockReady() || PendingScenery.ContainsByPredicate(
		[](const FPendingScenery& Item) { return !Item.bRegionDesc; })) return false;
	TInlineComponentArray<UProceduralMeshComponent*> Meshes(this);
	for (const auto* Mesh : Meshes)
		if (Mesh->IsCollisionEnabled() && Mesh->IsCollisionCookPending()) return false;
	return true;
}

void AACELandblockActor::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (PendingScenery.Num() == 0 && !bRegionDescCollectPending)
	{
		SetActorTickEnabled(false);
		return;
	}

	UGameInstance* GI = GetGameInstance();
	if (!GI)
	{
		if (UWorld* World = GetWorld())
		{
			GI = World->GetGameInstance();
		}
	}
	UACEDatSubsystem* Dat = GI ? GI->GetSubsystem<UACEDatSubsystem>() : nullptr;
	if (!Dat)
	{
		PendingScenery.Reset();
		bRegionDescCollectPending = false;
		SetActorTickEnabled(false);
		return;
	}

	if (bRegionDescCollectPending)
	{
		TryQueueRegionDesc(Dat);
	}

	if (PendingScenery.Num() == 0)
	{
		if (!bRegionDescCollectPending)
		{
			SetActorTickEnabled(false);
		}
		return;
	}

	FVector PlayerUe = GetActorLocation();
	bool bPlayerLb = false;
	if (GI)
	{
		if (UACEClientSubsystem* Client = GI->GetSubsystem<UACEClientSubsystem>())
		{
			const FACEPosition Pos = Client->GetPlayerPosition();
			if (Pos.IsValid())
			{
				PlayerUe = Pos.ToUnrealLocation(WorldScale);
				bPlayerLb = (static_cast<uint32>(Pos.CellId) & 0xFFFF0000u)
					== static_cast<uint32>(LandblockId);
			}
		}
	}
	if (PendingScenery.Num() > 1)
	{
		PendingScenery.Sort([&](const FPendingScenery& A, const FPendingScenery& B)
		{
			if (A.bBuilding != B.bBuilding)
			{
				return A.bBuilding;
			}
			auto DistSq = [&](const FPendingScenery& Item) -> float
			{
				const FVector World = GetActorLocation() + FACEPosition::AceVectorToUnreal(
					FVector(Item.Origin.X, Item.Origin.Y, Item.Origin.Z), WorldScale);
				return static_cast<float>(FVector::DistSquared(PlayerUe, World));
			};
			return DistSq(A) < DistSq(B);
		});
	}

	if (GSceneryBudgetFrame != GFrameCounter)
	{
		GSceneryBudgetFrame = GFrameCounter;
		GSceneryBudgetUsedSec = 0.0;
	}
	const bool bLightweight = Dat->IsLightweightStreaming();
	const bool bPortalDrain = Dat->IsInPortalSpace() && !bLightweight;
	const double FrameBudget = GSceneryGlobalBudgetSec;
	const double GlobalRemaining = FrameBudget - GSceneryBudgetUsedSec;
	if (GlobalRemaining <= 0.0)
	{
		return;
	}

	const int32 CountBudget = FMath::Max(1, bPlayerLb ? 12 : SceneryPerTick);
	const double OwnBudgetSec = bPlayerLb
		? (bPortalDrain ? 0.002 : 0.008)
		: FMath::Max(0.5f, SceneryTimeBudgetMs) * 0.001;
	const double BudgetSec = FMath::Min(OwnBudgetSec, GlobalRemaining);
	const double StartSec = FPlatformTime::Seconds();
	int32 Spawned = 0;
	int32 StalledPending = 0;
	int32 RotatedFlora = 0;
	while (PendingScenery.Num() > 0 && Spawned < CountBudget)
	{
		if (FPlatformTime::Seconds() - StartSec >= BudgetSec) break;
		const FPendingScenery Item = PendingScenery[0];
		PendingScenery.RemoveAt(0, 1, EAllowShrinking::No);
		if (bSkipNonBuildingScenery && !Item.bBuilding)
		{
			continue;
		}
		if (bLightweight && !Item.bBuilding)
		{
			PendingScenery.Add(Item);
			++RotatedFlora;
			if (RotatedFlora >= PendingScenery.Num())
			{
				break;
			}
			continue;
		}
		if (!TrySpawnOneScenery(Dat, Item))
		{
			// Setup still baking — re-queue and try other Models so one DID can't block the ring.
			PendingScenery.Add(Item);
			++StalledPending;
			if (StalledPending >= PendingScenery.Num())
			{
				break;
			}
			continue;
		}
		++Spawned;
		StalledPending = 0;
		if (Spawned > 0 && (FPlatformTime::Seconds() - StartSec) >= BudgetSec)
		{
			break;
		}
	}
	GSceneryBudgetUsedSec += FPlatformTime::Seconds() - StartSec;

	if (PendingScenery.Num() == 0)
	{
		if (bRegionDescCollectPending)
		{
			return;
		}
		int32 HismInstances = 0;
		for (const auto& Pair : SceneryHisms)
		{
			if (Pair.Value)
			{
				HismInstances += Pair.Value->GetInstanceCount();
			}
		}
		UE_LOG(LogTemp, Log, TEXT("ACE: Landblock 0x%08X scenery finished — %d HISM instances (%d pools), %d bldg, %d proc, %d animated"),
			LandblockId, HismInstances, SceneryHisms.Num(), BuildingShells.Num(), SceneryMeshes.Num(), AnimatedScenery.Num());
		SetActorTickEnabled(false);
	}
}

	// Actor ownership/attachment does not destroy separately spawned actors in UE.
// Retail releases these objects with their owning cell/landblock.
void AACELandblockActor::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
    ClearScenery();
    Super::EndPlay(EndPlayReason);
}

void AACELandblockActor::Destroyed()
{
    ClearScenery();
    Super::Destroyed();
}

void AACELandblockActor::ClearScenery(bool bKeepGrass)
{
	ACEOutdoorVegetation::Clear(*this, bKeepGrass);
	SuspendedSceneryCollision.Reset();
	bSceneryQueued = false;
	bIndoorSceneryStateApplied = false;
	bBuildingShellPawnApplied = false;
	PendingScenery.Reset();
	BuildingMeshIndices.Reset();
	BuildingInfoIndices.Reset();
	bIndoorScenerySuppressed = false;
	IndoorHideBuildingInfoIndices.Reset();
	bRegionDescCollectPending = false;
	for (UProceduralMeshComponent* Mesh : SceneryMeshes)
	{
		if (Mesh)
		{
			Mesh->DestroyComponent();
		}
	}
	SceneryMeshes.Reset();
	for (FBuildingShell& Shell : BuildingShells)
	{
		if (Shell.Mesh) Shell.Mesh->DestroyComponent();
		if (Shell.CollisionMesh) Shell.CollisionMesh->DestroyComponent();
	}
	BuildingShells.Reset();
	LastDoorwayClipFingerprint = 0;
	for (auto& Pair : SceneryHisms)
	{
		if (Pair.Value)
		{
			Pair.Value->ClearInstances();
			Pair.Value->DestroyComponent();
		}
	}
	SceneryHisms.Reset();
	for (auto& Pair : MatchingSceneryVisuals)
	{
		if (Pair.Value) Pair.Value->DestroyComponent();
	}
	MatchingSceneryVisuals.Reset();
	for (AACERegionSceneryActor* Actor : AnimatedScenery)
	{
		if (IsValid(Actor))
		{
			Actor->Destroy();
		}
	}
	AnimatedScenery.Reset();
	ClaimedLiveSceneryModels.Reset();
	LiveRegionAnimCount = 0;
	SetActorTickEnabled(false);
}

void AACELandblockActor::SetGrassRing(bool bInRing)
{
	if (bGrassRing == bInRing) return;
	bGrassRing = bInRing;
	if (bInRing)
	{
		UGameInstance* GI = GetGameInstance();
		if (!GI && GetWorld()) GI = GetWorld()->GetGameInstance();
		if (UACEDatSubsystem* Dat = GI ? GI->GetSubsystem<UACEDatSubsystem>() : nullptr) ACEOutdoorVegetation::Attach(*this, *Dat);
	}
	bIndoorSceneryStateApplied = false;
	SetIndoorScenerySuppressed(bIndoorScenerySuppressed, IndoorHideBuildingInfoIndices);
}

void AACELandblockActor::SetFullResDetail(bool bFull)
{
	if (bFullResDetail == bFull) return;
	bFullResDetail = bFull;
	bIndoorSceneryStateApplied = false;
	bBuildingShellPawnApplied = false;
	SetIndoorScenerySuppressed(bIndoorScenerySuppressed, IndoorHideBuildingInfoIndices);
	if (!bFull)
	{
		SetActorTickEnabled(false);
		return;
	}
	if (bSceneryQueued)
	{
		SetActorTickEnabled(!IsSceneryComplete());
		return;
	}
	UGameInstance* GI = GetGameInstance();
	if (!GI && GetWorld()) GI = GetWorld()->GetGameInstance();
	if (UACEDatSubsystem* Dat = GI ? GI->GetSubsystem<UACEDatSubsystem>() : nullptr) QueueScenery(Dat);
}

void AACELandblockActor::SetTerrainLod(int32 PolySize, int32 TransDir)
{
	const int32 UsePoly = (PolySize == 2 || PolySize == 4 || PolySize == 8) ? PolySize : 1;
	const int32 UseDir = (UsePoly > 1) ? TransDir : 0;
	if (TerrainMesh && TerrainMesh->GetNumSections() > 0)
	{
		// Runtime terrain keeps the complete heightfield and uses texture mipmaps.
		// Moving between distance rings must not rebuild/cook an unchanged mesh.
		AppliedPolySize = UsePoly;
		AppliedTransDir = UseDir;
		return;
	}
	if (TerrainMesh && TerrainMesh->bHiddenInGame && TerrainMesh->GetNumSections() == 0)
	{
		return;
	}
	UGameInstance* GI = GetGameInstance();
	if (!GI)
	{
		if (UWorld* World = GetWorld())
		{
			GI = World->GetGameInstance();
		}
	}
	UACEDatSubsystem* Dat = GI ? GI->GetSubsystem<UACEDatSubsystem>() : nullptr;
	if (!Dat || !TerrainMesh)
	{
		return;
	}
	if (Dat->ApplyLandblockToProceduralMesh(TerrainMesh, LandblockId, WorldScale, UsePoly, UseDir))
	{
		AppliedPolySize = UsePoly;
		AppliedTransDir = UseDir;
		ApplyDesiredOutdoorTerrainState();
	}
}

void AACELandblockActor::CollectSceneryShadowCandidates(const FVector& CameraWorld, float MaxDistCm, TArray<FACESceneryShadowCand>& Out) const
{
	constexpr float MinFloraRadiusCm = 350.f;
	constexpr float MinPropRadiusCm = 25.f;
	TSet<int32> BuildingSet;
	BuildingSet.Reserve(BuildingMeshIndices.Num());
	for (const int32 Idx : BuildingMeshIndices)
	{
		BuildingSet.Add(Idx);
	}
	for (int32 i = 0; i < SceneryMeshes.Num(); ++i)
	{
		UProceduralMeshComponent* Proc = SceneryMeshes[i];
		if (!Proc || Proc->bHiddenInGame)
		{
			continue;
		}
		const bool bBuilding = BuildingSet.Contains(i);
		const float MinRadius = bBuilding ? 0.f : MinPropRadiusCm;
		const FBoxSphereBounds B = Proc->CalcBounds(Proc->GetComponentTransform());
		if (!bBuilding && B.SphereRadius < MinRadius)
		{
			continue;
		}
		const float Dist = FMath::Max(0.f,
			static_cast<float>(FVector::Dist(B.Origin, CameraWorld) - B.SphereRadius));
		const float DistLimit = (Proc->CastShadow && Proc->bCastDynamicShadow)
			? MaxDistCm * 1.2f
			: MaxDistCm;
		if (Dist > DistLimit)
		{
			continue;
		}
		FACESceneryShadowCand C;
		C.Proc = Proc;
		C.DistCm = Dist;
		C.SphereRadius = B.SphereRadius;
		C.Kind = bBuilding ? 0 : 1;
		Out.Add(C);
	}
	for (AACERegionSceneryActor* Actor : AnimatedScenery)
	{
		if (!IsValid(Actor) || !Actor->Appearance || Actor->IsHidden())
		{
			continue;
		}
		FBox Box;
		float Dist = static_cast<float>(FVector::Dist(Actor->GetActorLocation(), CameraWorld));
		float Radius = 0.f;
		if (Actor->Appearance->GetVisualWorldBounds(Box) && Box.IsValid)
		{
			Radius = static_cast<float>(Box.GetExtent().GetMax());
			Dist = FMath::Max(0.f, static_cast<float>(FVector::Dist(Box.GetCenter(), CameraWorld) - Radius));
		}
		const bool bCasting = Actor->Appearance && Actor->Appearance->GetPartsCastShadow();
		const float DistLimit = bCasting ? MaxDistCm * 1.2f : MaxDistCm;
		if (Radius < MinPropRadiusCm || Dist > DistLimit)
		{
			continue;
		}
		FACESceneryShadowCand C;
		C.Animated = Actor;
		C.DistCm = Dist;
		C.SphereRadius = Radius;
		C.Kind = 2;
		Out.Add(C);
	}
}

void AACELandblockActor::ForceDisableShadowCasting()
{
	for (UProceduralMeshComponent* Proc : SceneryMeshes)
	{
		if (!Proc)
		{
			continue;
		}
		if (Proc->CastShadow || Proc->bCastDynamicShadow)
		{
			Proc->SetCastShadow(false);
			Proc->bCastDynamicShadow = false;
			Proc->bCastInsetShadow = false;
			Proc->bCastContactShadow = false;
		}
	}
	for (const FBuildingShell& Shell : BuildingShells)
	{
		if (UStaticMeshComponent* Mesh = Shell.Mesh)
		{
			Mesh->SetCastShadow(false);
			Mesh->bCastDynamicShadow = false;
			Mesh->bCastInsetShadow = false;
			Mesh->bCastContactShadow = false;
		}
	}
	for (const auto& Pair : SceneryHisms)
	{
		if (UInstancedStaticMeshComponent* Hism = Pair.Value)
		{
			Hism->SetCastShadow(false);
			Hism->bCastDynamicShadow = false;
		}
	}
	for (AACERegionSceneryActor* Actor : AnimatedScenery)
	{
		if (IsValid(Actor) && Actor->Appearance)
		{
			Actor->Appearance->SetPartsCastShadow(false, /*bInset*/ false);
		}
	}
}

void AACELandblockActor::ApplyDegradeCull(float EndCullCm)
{
	AppliedDegradeEndCullCm = FMath::Max(0.f, EndCullCm);
	const float StartCull = AppliedDegradeEndCullCm > 1.f ? AppliedDegradeEndCullCm * 0.85f : 0.f;
	const float EndCull = AppliedDegradeEndCullCm > 1.f ? AppliedDegradeEndCullCm : 0.f;
	auto ApplyCull = [StartCull, EndCull](UInstancedStaticMeshComponent* Mesh)
	{
		if (Mesh)
		{
			Mesh->bNeverDistanceCull = EndCull <= 1.f;
			Mesh->SetCullDistances(StartCull, EndCull);
		}
	};
	for (const auto& Pair : SceneryHisms) ApplyCull(Pair.Value);
	for (const auto& Pair : MatchingSceneryVisuals) ApplyCull(Pair.Value);
}

void AACELandblockActor::ApplyOutdoorDoorwayClips(const TArray<FACEBuildingDoorwayClip>& Clips)
{
    // Door openings are authored transparent polygons in the DAT model. A
    // world-space rectangular slab erased adjacent walls, jambs and shadows.
    auto ClearLegacyClip = [](UMeshComponent* Mesh)
    {
        if (!Mesh) return;
        for (int32 I=0; I<Mesh->GetNumMaterials(); ++I)
            if (auto* Mid = Cast<UMaterialInstanceDynamic>(Mesh->GetMaterial(I)); Mid && Mid->GetOuter()==Mesh)
            {
                Mid->SetVectorParameterValue(TEXT("Door0Extent"),FLinearColor::Transparent);
                Mid->SetVectorParameterValue(TEXT("Door1Extent"),FLinearColor::Transparent);
            }
    };
    for (const auto& Shell : BuildingShells) ClearLegacyClip(Shell.Mesh);
    for (int32 I : BuildingMeshIndices) if (SceneryMeshes.IsValidIndex(I)) ClearLegacyClip(SceneryMeshes[I]);

}

void AACELandblockActor::ApplyWorldDistanceFog(UACEDatSubsystem* Dat)
{
	if (!Dat)
	{
		return;
	}
	auto ApplyMesh = [Dat](UMeshComponent* Mesh)
	{
		if (!Mesh)
		{
			return;
		}
		const int32 NumMats = Mesh->GetNumMaterials();
		for (int32 Si = 0; Si < NumMats; ++Si)
		{
			if (UMaterialInstanceDynamic* Mid = Cast<UMaterialInstanceDynamic>(Mesh->GetMaterial(Si)))
			{
				Dat->ApplyDistanceFogToMaterial(Mid);
			}
		}
	};
	ApplyMesh(TerrainMesh);
	for (const FBuildingShell& Shell : BuildingShells)
	{
		ApplyMesh(Shell.Mesh);
	}
	for (UProceduralMeshComponent* Mesh : SceneryMeshes)
	{
		ApplyMesh(Mesh);
	}
	for (const auto& Pair : SceneryHisms)
	{
		ApplyMesh(Pair.Value);
	}
	for (const auto& Pair : MatchingSceneryVisuals) ApplyMesh(Pair.Value);
}

void AACELandblockActor::RefreshMatchingScenery()
{
	auto* GI = GetGameInstance();
	auto* Dat = GI ? GI->GetSubsystem<UACEDatSubsystem>() : nullptr;
	if (!Dat) return;
	for (const auto& Pair : SceneryHisms)
	{
		const uint32 Setup = uint32(Pair.Key >> 32);
		if (Pair.Value && (ACEFurniture::IsEligible(Setup) || ACEOutdoorBoulders::IsBoulder(Setup) ||
			ACEOutdoorBroadleaf::IsBroadleaf(Setup)))
			RefreshMatchingSceneryBatch(*Dat, Pair.Key, *Pair.Value);
	}
}

void AACELandblockActor::RefreshMatchingSceneryBatch(
	UACEDatSubsystem& Dat, uint64 MeshKey, UInstancedStaticMeshComponent& Stock)
{
	const uint32 Setup = uint32(MeshKey >> 32);
	const bool bBoulder = ACEOutdoorBoulders::IsBoulder(Setup);
	const bool bBroadleaf = ACEOutdoorBroadleaf::IsBroadleaf(Setup);
	const bool bEnabled = bBoulder ? ACEOutdoorBoulders::IsEnabled() :
		bBroadleaf ? ACEOutdoorBroadleaf::IsEnabled() : ACERuntimeOptions::EnhancedMatchingAssets();
	auto* Visual = MatchingSceneryVisuals.FindRef(MeshKey).Get();
	if (bEnabled && !Visual)
	{
		const int32 PlacementId = int32(MeshKey & 0x7FFFFFFFu);
		Visual = bBoulder ? ACEOutdoorBoulders::CreateVisual(Dat, Stock, WorldScale, Setup, PlacementId) :
			bBroadleaf ? ACEOutdoorBroadleaf::CreateVisual(Dat, Stock, WorldScale, Setup, PlacementId) :
			ACEFurniture::CreateVisual(Dat, Stock, WorldScale, Setup, PlacementId);
		if (Visual)
		{
			// Keep the outdoor shadow budget and collision on the authored batch.
			Visual->SetCastShadow(false);
			Visual->SetHiddenInGame(Stock.bHiddenInGame);
			Visual->bNeverDistanceCull = Stock.bNeverDistanceCull;
			Visual->SetCullDistances(Stock.InstanceStartCullDistance, Stock.InstanceEndCullDistance);
			if (!bBoulder && !bBroadleaf) ACEFurniture::ApplyFinish(Dat, Stock, *Visual, Setup);
			Visual->RegisterComponent();
			MatchingSceneryVisuals.Add(MeshKey, Visual);
		}
	}
	if (!Visual) return;

	if (bEnabled)
	{
		for (int32 Index = Visual->GetInstanceCount(); Index < Stock.GetInstanceCount(); ++Index)
		{
			FTransform Placement;
			if (Stock.GetInstanceTransform(Index, Placement)) Visual->AddInstance(Placement);
		}
	}
	const bool bShow = bEnabled && Visual->GetInstanceCount() == Stock.GetInstanceCount();
	if (bBroadleaf)
		UE_LOG(LogTemp, Verbose, TEXT("ACE broadleaf %08X batch: visual %d / stock %d instances, showing %s"), Setup,
			Visual->GetInstanceCount(), Stock.GetInstanceCount(), bShow ? TEXT("refined") : TEXT("stock"));
	Stock.SetRenderInMainPass(!bShow);
	Stock.SetRenderInDepthPass(!bShow);
	Visual->SetRenderInMainPass(bShow);
	Visual->SetRenderInDepthPass(bShow);
}

void AACELandblockActor::ApplySceneryShadowWinners(
	const TArray<UProceduralMeshComponent*>& WinningProcs,
	const TArray<AACERegionSceneryActor*>& WinningAnimated,
	const FVector& CameraWorld,
	float MaxDistCm,
	float StickyDistCm)
{
	auto IsWinningProc = [&WinningProcs](const UProceduralMeshComponent* Proc) -> bool
	{
		return WinningProcs.Contains(Proc);
	};
	auto IsWinningAnim = [&WinningAnimated](const AACERegionSceneryActor* Actor) -> bool
	{
		return WinningAnimated.Contains(Actor);
	};
	TSet<int32> BuildingSet;
	for (const int32 Idx : BuildingMeshIndices)
	{
		BuildingSet.Add(Idx);
	}
	for (int32 i = 0; i < SceneryMeshes.Num(); ++i)
	{
		UProceduralMeshComponent* Proc = SceneryMeshes[i];
		if (!Proc)
		{
			continue;
		}
		const FBoxSphereBounds B = Proc->CalcBounds(Proc->GetComponentTransform());
		const float Dist = FMath::Max(0.f,
			static_cast<float>(FVector::Dist(B.Origin, CameraWorld) - B.SphereRadius));
		const bool bSticky = Proc->CastShadow && Proc->bCastDynamicShadow && Dist <= StickyDistCm;
		const bool bBuildingMesh = BuildingSet.Contains(i);
		const bool bCast = (bBuildingMesh && Dist <= MaxDistCm) || IsWinningProc(Proc) || bSticky;
		if (static_cast<bool>(Proc->CastShadow) != bCast || Proc->bCastDynamicShadow != bCast)
		{
			Proc->SetCastShadow(bCast);
			Proc->bCastDynamicShadow = bCast;
			if (BuildingSet.Contains(i))
			{
				Proc->bCastShadowAsTwoSided = true;
			}
			Proc->MarkRenderStateDirty();
		}
	}
	for (AACERegionSceneryActor* Actor : AnimatedScenery)
	{
		if (!IsValid(Actor) || !Actor->Appearance)
		{
			continue;
		}
		const bool bCast = IsWinningAnim(Actor);
		if (Actor->Appearance->GetPartsCastShadow() != bCast)
		{
			Actor->Appearance->SetPartsCastShadow(bCast, /*bInset*/ false);
		}
	}
	constexpr float BuildingShadowDistCm = 80000.f;
	for (const FBuildingShell& Shell : BuildingShells)
	{
		UStaticMeshComponent* Mesh = Shell.Mesh;
		if (!Mesh || Mesh->bHiddenInGame)
		{
			continue;
		}
		const FBoxSphereBounds B = Mesh->CalcBounds(Mesh->GetComponentTransform());
		const float Dist = FMath::Max(0.f,
			static_cast<float>(FVector::Dist(B.Origin, CameraWorld) - B.SphereRadius));
		const bool bCast = Dist <= BuildingShadowDistCm;
		if (static_cast<bool>(Mesh->CastShadow) != bCast || Mesh->bCastDynamicShadow != bCast || !Mesh->bCastShadowAsTwoSided)
		{
			Mesh->SetCastShadow(bCast);
			Mesh->bCastDynamicShadow = bCast;
			Mesh->bCastShadowAsTwoSided = true;
			Mesh->bCastInsetShadow = false;
			Mesh->bCastContactShadow = false;
			Mesh->MarkRenderStateDirty();
		}
	}
	constexpr float HismShadowDistCm = 20000.f;
	for (const auto& Pair : SceneryHisms)
	{
		UInstancedStaticMeshComponent* Hism = Pair.Value;
		if (!Hism)
		{
			continue;
		}
		const FBoxSphereBounds B = Hism->CalcBounds(Hism->GetComponentTransform());
		const float Dist = FMath::Max(0.f,
			static_cast<float>(FVector::Dist(B.Origin, CameraWorld) - B.SphereRadius));
		const bool bCast = Dist <= HismShadowDistCm;
		if (static_cast<bool>(Hism->CastShadow) != bCast || Hism->bCastDynamicShadow != bCast)
		{
			Hism->SetCastShadow(bCast);
			Hism->bCastDynamicShadow = bCast;
			Hism->bCastShadowAsTwoSided = bCast;
			Hism->MarkRenderStateDirty();
		}
	}
}

UInstancedStaticMeshComponent* AACELandblockActor::GetOrCreateSceneryHism(
	UACEDatSubsystem* Dat, uint32 SetupId, bool bEnableCollision, int32 PlacementId)
{
	const uint64 MeshKey = SceneryMeshKey(SetupId, PlacementId, bEnableCollision);
	if (TObjectPtr<UInstancedStaticMeshComponent>* Existing = SceneryHisms.Find(MeshKey))
	{
		return Existing->Get();
	}

	UStaticMesh* StaticMesh = Dat->GetOrCreateSetupStaticMesh(
		SetupId, WorldScale, bEnableCollision, PlacementId, /*bParticleGfx*/ false, /*bStencilHoleClip*/ false, /*bOutdoorLit*/ true);
	if (!StaticMesh)
	{
		return nullptr;
	}

	const FName CompName = *FString::Printf(TEXT("SceneryISM_%08X_%d_%d"), SetupId, PlacementId, bEnableCollision);
	UInstancedStaticMeshComponent* Hism = NewObject<UInstancedStaticMeshComponent>(this, CompName);
	if (!Hism)
	{
		return nullptr;
	}
	Hism->SetupAttachment(GetRootComponent());
	Hism->SetStaticMesh(StaticMesh);
	Hism->SetMobility(EComponentMobility::Movable);
	Dat->BindSetupStaticMeshMaterials(
		Hism, SetupId, WorldScale, bEnableCollision, PlacementId, /*bParticleGfx*/ false, /*bStencilHoleClip*/ false, /*bOutdoorLit*/ true);
	const bool bRefinedTree = ACEOutdoorStudy::RefinesTree(SetupId, LandblockId);
	bool bStudyTree = false;
#if WITH_EDITOR
	const uint32 StudyBlock = ACEOutdoorStudy::Block();
	const int32 BlockX = (LandblockId >> 24) & 0xFF, BlockY = (LandblockId >> 16) & 0xFF;
	FString CaptureDirectory;
	const bool bInStudyRegion = FMath::Abs(BlockX - int32(StudyBlock >> 24)) <= 1
		&& FMath::Abs(BlockY - int32((StudyBlock >> 16) & 0xFF)) <= 1;
	bStudyTree = (SetupId == ACEOutdoorStudy::TreeSetup && FParse::Param(FCommandLine::Get(), TEXT("ACEOutdoorStudy"))
		&& (bInStudyRegion || FParse::Value(FCommandLine::Get(), TEXT("ACEOutdoorCaptureDir="), CaptureDirectory)));
#endif
	if (bRefinedTree || bStudyTree)
	{
		// Override the display materials of these instances only. Their static mesh
		// and its authored body setup remain shared with the stock path.
		const bool bBroadleaf = SetupId == ACEOutdoorStudy::BroadleafSetup;
		// The broadleaf trunk also uses a clip map. Fade only the separate
		// leaf-card surface so the new forks stay attached to the stock trunk.
		constexpr uint32 BroadleafCanopySurface = 0x08000001u;
		const auto* LeafClamp = bBroadleaf ? Dat->GetOrCreateOutdoorLitMaterial(BroadleafCanopySurface, false) : nullptr;
		const auto* LeafWrap = bBroadleaf ? Dat->GetOrCreateOutdoorLitMaterial(BroadleafCanopySurface, true) : nullptr;
		for (int32 Slot = 0; Slot < Hism->GetNumMaterials(); ++Slot)
		{
			auto* Source = Hism->GetMaterial(Slot);
			float Enabled = 0.f;
			if (!Source || !Source->GetScalarParameterValue(TEXT("OutdoorStudy"), Enabled)) continue;
			if (bBroadleaf && Source != LeafClamp && Source != LeafWrap) continue;
			auto* Study = UMaterialInstanceDynamic::Create(Source->GetMaterial(), Hism);
			Study->CopyMaterialUniformParameters(Source);
			if (bBroadleaf)
			{
				// Keep the authored alpha texture for shadows and distant views.
				UTexture* FoliagePaint = nullptr;
				if (!Source->GetTextureParameterValue(TEXT("ACETexture"), FoliagePaint) || !FoliagePaint)
					continue;
				Study->SetTextureParameterValue(TEXT("ACETexture"), FoliagePaint);
			}
			Study->SetScalarParameterValue(TEXT("OutdoorStudy"), bRefinedTree ? 3.f : 2.f);
			Hism->SetMaterial(Slot, Study);
		}
	}
	// HISM cluster culling hid every copy except the one live animated actor. ISM +
	// never-distance-cull keeps trees/cacti visible at town range.
	Hism->bNeverDistanceCull = AppliedDegradeEndCullCm <= 1.f;
	Hism->SetCullDistances(0.f, 0.f);
	Hism->LDMaxDrawDistance = 0.f;
	Hism->SetCachedMaxDrawDistance(0.f);
	Hism->InstanceStartCullDistance = 0.f;
	Hism->InstanceEndCullDistance = 0.f;
	Hism->bUseAsOccluder = false;
	if (AppliedDegradeEndCullCm > 1.f)
	{
		Hism->bNeverDistanceCull = false;
		Hism->SetCullDistances(AppliedDegradeEndCullCm * 0.85f, AppliedDegradeEndCullCm);
	}
	Hism->bUseDefaultCollision = false;
	Hism->SetCastShadow(true);
	Hism->bCastDynamicShadow = true;
	Hism->bCastShadowAsTwoSided = true;
	Hism->bCastContactShadow = false;
	Hism->bCastFarShadow = false;
	Hism->bCastInsetShadow = false;
	if (bEnableCollision && StaticMesh->GetBodySetup())
	{
		Hism->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
		Hism->SetCollisionObjectType(ECC_WorldStatic);
		Hism->SetCollisionResponseToAllChannels(ECR_Block);
		Hism->SetCollisionResponseToChannel(ECC_Visibility, ECR_Ignore);
	}
	else
	{
		Hism->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	}
	Hism->RegisterComponent();
	SceneryHisms.Add(MeshKey, Hism);
	return Hism;
}

bool AACELandblockActor::TrySpawnOneScenery(UACEDatSubsystem* Dat, const FPendingScenery& Item)
{
	if (!Dat || Item.ModelId == 0)
	{
		return true; // drop
	}

	// Retail PhysicsObj.InitObjectEnd uses Placement.Resting (101) for static Stab scenery.
	const int32 PlacementId = (!Item.bBuilding && !Item.bRegionDesc)
		? UACEDatSubsystem::ACEPlacementResting
		: 0;

	float IgnoredStep = 0.f, IgnoredH = 0.f, IgnoredR = 0.f;
	uint32 DefaultAnim = 0;
	Dat->TryGetSetupPhysics(Item.ModelId, IgnoredStep, IgnoredH, IgnoredR, DefaultAnim);
	uint32 DefaultScript = 0, ScriptTableId = 0, SoundTableId = 0;
	Dat->TryGetSetupRuntimeMetadata(Item.ModelId, DefaultScript, ScriptTableId, SoundTableId);
	const bool bPhysicsScript = DefaultScript != 0 && (DefaultScript & 0xFF000000u) == 0x33000000u;

	const FQuat WorldQuat = FACEPosition::AceQuatToUnreal(
		Item.Orientation.W, FVector(Item.Orientation.X, Item.Orientation.Y, Item.Orientation.Z));
	const FVector RelLoc = FACEPosition::AceVectorToUnreal(
		FVector(Item.Origin.X, Item.Origin.Y, Item.Origin.Z), WorldScale);
	const float Scale = Item.Scale > KINDA_SMALL_NUMBER ? Item.Scale : 1.f;
	const FTransform RelXform(WorldQuat, RelLoc, FVector(Scale));

	// Live actor: DefaultAnimation (birds) plus PhysicsScript props (torches). ISM cannot
	// play scripts — instancing extra torches left them unlit. Spawn every PhysicsScript
	// stab; RegionDesc birds stay capped.
	constexpr int32 MaxLiveRegionAnim = 3;
	if (Item.bRegionDesc && DefaultAnim != 0 && LiveRegionAnimCount >= MaxLiveRegionAnim)
	{
		return true;
	}
	const bool bNeedsLiveActor = !Item.bBuilding && (
		DefaultAnim != 0
		|| bPhysicsScript);
	if (bNeedsLiveActor)
	{
		const UACEDatSubsystem::EACESetupMeshStatus Status = Dat->RequestSetupMesh(
			Item.ModelId, WorldScale, PlacementId);
		if (Status == UACEDatSubsystem::EACESetupMeshStatus::Pending
			|| Status == UACEDatSubsystem::EACESetupMeshStatus::NotReady)
		{
			return false;
		}
		UWorld* World = GetWorld();
		if (!World)
		{
			return true;
		}
		FActorSpawnParameters Params;
		Params.Owner = this;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		AACERegionSceneryActor* Scenery = World->SpawnActor<AACERegionSceneryActor>(
			AACERegionSceneryActor::StaticClass(), RelXform * GetActorTransform(), Params);
		if (!Scenery)
		{
			return true;
		}
		// Default scripts can emit immediately. Install the authored placement
		// before starting them, so distance degradation and world-space births
		// use the scenery's position rather than the landblock origin.
		Scenery->AttachToActor(this, FAttachmentTransformRules::KeepWorldTransform);
		if (!Scenery->InitializeFromSetup(static_cast<int32>(Item.ModelId), Scale, WorldScale, /*bEnableCollision*/ true, Item.bRegionDesc))
		{
			Scenery->Destroy();
			return false;
		}
		Scenery->SetActorRelativeTransform(RelXform);
		if (ACEOutdoorBroadleaf::IsBroadleaf(Item.ModelId)) ACEOutdoorBroadleaf::RefineLiveTree(*Dat, *Scenery, Item.ModelId);
		if (UACECharacterAppearanceComponent* App = Scenery->Appearance)
		{
			App->SetPartsCastShadow(false, /*bInset*/ false);
			App->SetComponentTickEnabled(true);
		}
		if (UACEScriptComponent* Scripts = Scenery->ScriptComponent)
		{
			Scripts->SetComponentTickEnabled(true);
		}
		ClaimedLiveSceneryModels.Add(Item.ModelId);
		AnimatedScenery.Add(Scenery);
		if (Item.bRegionDesc && DefaultAnim != 0)
		{
			++LiveRegionAnimCount;
		}
		if (bIndoorScenerySuppressed)
		{
			Scenery->SetActorHiddenInGame(true);
			Scenery->SetActorEnableCollision(false);
			if (UACECharacterAppearanceComponent* App = Scenery->Appearance)
			{
				App->SetComponentTickEnabled(false);
			}
			if (UACEScriptComponent* Scripts = Scenery->ScriptComponent)
			{
				Scripts->SetComponentTickEnabled(false);
				Scripts->StopAllSounds();
				Scripts->StopAllEffects();
			}
		}
		return true;
	}

	// Buildings/stabs/RegionDesc flora: async Request gate — sync Apply after portal
	// was baking hundreds of trees on the game thread.
	{
		const UACEDatSubsystem::EACESetupMeshStatus Status = Dat->RequestSetupMesh(Item.ModelId, WorldScale, PlacementId);
		if (Status == UACEDatSubsystem::EACESetupMeshStatus::Pending
			|| Status == UACEDatSubsystem::EACESetupMeshStatus::NotReady)
		{
			return false;
		}
		if (Status == UACEDatSubsystem::EACESetupMeshStatus::Failed)
		{
			Dat->AllowSetupMeshRetry(Item.ModelId, WorldScale, PlacementId);
		}
	}

	// CLandBlock::generate_objects creates RegionDesc scenery with the same
	// CPhysicsObj::makeObject path as stabs. Use its authored PhysicsBSP: blanket
	// ethereal treatment removed tree trunks and rocks along with empty foliage.
	const bool bCollide = true;
	if (Item.bBuilding)
	{
		UStaticMesh* StaticMesh = Dat->GetOrCreateSetupStaticMesh(
			Item.ModelId, WorldScale, bCollide, PlacementId, /*bParticleGfx*/ false, /*bStencilHoleClip*/ true);
		if (StaticMesh)
		{
			const FName CompName = *FString::Printf(TEXT("BldgSM_%08X_%d"), Item.ModelId, BuildingShells.Num());
			UStaticMeshComponent* Comp = NewObject<UStaticMeshComponent>(this, CompName);
			if (!Comp)
			{
				return true;
			}
			Comp->SetupAttachment(GetRootComponent());
			Comp->SetStaticMesh(StaticMesh);
			Dat->BindSetupStaticMeshMaterials(
				Comp, Item.ModelId, WorldScale, bCollide, PlacementId, /*bParticleGfx*/ false, /*bStencilHoleClip*/ true);
			Comp->SetMobility(EComponentMobility::Movable);
			Comp->SetCastShadow(true);
			Comp->bCastDynamicShadow = true;
			Comp->bCastContactShadow = false;
			Comp->bCastFarShadow = false;
			Comp->bCastInsetShadow = false;
			// Retail shells contain thin roof/wall faces. Shadow depth must cover
			// both sides without making their main-pass drawing two-sided.
			Comp->bCastShadowAsTwoSided = true;
			Comp->SetRelativeTransform(RelXform);
			Comp->LDMaxDrawDistance = 0.f;
			Comp->SetCachedMaxDrawDistance(0.f);
			Comp->bNeverDistanceCull = true;
			// Shader doorway clips discard pixels; HZB still uses the solid Setup bounds
			// and hid every EnvCell inside the shop.
			Comp->bUseAsOccluder = false;
			if (bCollide)
			{
				Comp->SetCollisionEnabled(ECollisionEnabled::NoCollision);
				Comp->SetCollisionObjectType(ECC_WorldStatic);
				Comp->SetCollisionResponseToAllChannels(ECR_Block);
				Comp->SetCollisionResponseToChannel(ECC_Visibility, ECR_Ignore);
				Comp->SetCollisionResponseToChannel(ECC_Pawn, ECR_Block);
				Comp->SetCollisionResponseToChannel(ECC_Camera, ECR_Block);
				Comp->CanCharacterStepUpOn = ECB_Yes;
				Comp->ComponentTags.AddUnique(FName(TEXT("ACEBuildingShell")));
			}
			else
			{
				Comp->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			}
			Comp->RegisterComponent();
			FBuildingShell Shell;
			Shell.InfoIndex = Item.LandblockBuildingIndex;
			Shell.ModelId = Item.ModelId;
			Shell.PlacementId = PlacementId;
			Shell.Mesh = Comp;
			if (bCollide)
			{
				UStaticMesh* PhysMesh = Dat->GetOrCreateSetupStaticMesh(
					Item.ModelId, WorldScale, true, PlacementId, /*bParticleGfx*/ false,
					/*bStencilHoleClip*/ false, /*bOutdoorLit*/ false, /*bPhysicsCollisionOnly*/ true);
				if (PhysMesh)
				{
					const FName PhysName = *FString::Printf(TEXT("BldgPhys_%08X_%d"), Item.ModelId, BuildingShells.Num());
					UStaticMeshComponent* Phys = NewObject<UStaticMeshComponent>(this, PhysName);
					if (Phys)
					{
						Phys->SetupAttachment(GetRootComponent());
						Phys->SetStaticMesh(PhysMesh);
						Dat->BindSetupStaticMeshMaterials(
							Phys, Item.ModelId, WorldScale, true, PlacementId, false, false, false, true);
						Phys->SetMobility(EComponentMobility::Movable);
						Phys->SetCastShadow(false);
						Phys->bCastDynamicShadow = false;
						Phys->SetHiddenInGame(true);
						Phys->SetVisibility(false);
						Phys->bUseAsOccluder = false;
						Phys->SetRelativeTransform(RelXform);
						Phys->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
						Phys->SetCollisionObjectType(ECC_WorldStatic);
						Phys->SetCollisionResponseToAllChannels(ECR_Block);
						Phys->SetCollisionResponseToChannel(ECC_Visibility, ECR_Ignore);
						Phys->SetCollisionResponseToChannel(ECC_Pawn, ECR_Block);
						Phys->SetCollisionResponseToChannel(ECC_Camera, ECR_Block);
						Phys->CanCharacterStepUpOn = ECB_Yes;
						Phys->ComponentTags.AddUnique(FName(TEXT("ACEBuildingShell")));
						Phys->RegisterComponent();
						Shell.CollisionMesh = Phys;
					}
				}
			}
			BuildingShells.Add(Shell);
			if (IndoorHideBuildingInfoIndices.Contains(Item.LandblockBuildingIndex))
			{
				Comp->SetHiddenInGame(true);
				Comp->SetVisibility(false);
				Comp->SetCollisionResponseToChannel(ECC_Pawn, ECR_Ignore);
				if (Shell.CollisionMesh)
				{
					Shell.CollisionMesh->SetCollisionResponseToChannel(ECC_Pawn, ECR_Ignore);
				}
			}
			return true;
		}
	}

	// Shared ID3DXMesh analogue: one UStaticMesh per Setup, instanced for flora/stabs.
	if (!Item.bBuilding)
	{
		if (UInstancedStaticMeshComponent* Hism = GetOrCreateSceneryHism(Dat, Item.ModelId, bCollide, PlacementId))
		{
			// Some authored stab lists repeat exactly the same placement. Drawing
			// and colliding it twice adds work and can create coplanar flicker.
			for (int32 I = 0; I < Hism->GetInstanceCount(); ++I)
			{
				FTransform Existing;
				if (Hism->GetInstanceTransform(I, Existing, false) && Existing.Equals(RelXform, 1.e-6)) return true;
			}
			Hism->AddInstance(RelXform, /*bWorldSpace*/ false);
			Hism->MarkRenderStateDirty();
			if (ACEOutdoorStudy::RefinesTree(Item.ModelId, LandblockId))
				ACEOutdoorVegetation::AddTreeBranches(*this, Item.ModelId, RelXform);
			if ((ACERuntimeOptions::EnhancedMatchingAssets() && ACEFurniture::IsEligible(Item.ModelId)) ||
				(ACEOutdoorBoulders::IsEnabled() && ACEOutdoorBoulders::IsBoulder(Item.ModelId)) ||
				(ACEOutdoorBroadleaf::IsEnabled() && ACEOutdoorBroadleaf::IsBroadleaf(Item.ModelId)))
				RefreshMatchingSceneryBatch(*Dat, SceneryMeshKey(Item.ModelId, PlacementId, bCollide), *Hism);
			return true;
		}
	}

	// PMC fallback when StaticMesh cook fails (unknown Setup / empty mesh).
	const TCHAR* Kind = Item.bBuilding ? TEXT("Bldg") : (Item.bRegionDesc ? TEXT("Region") : TEXT("Stab"));
	const FName CompName = *FString::Printf(TEXT("Scenery_%s_%08X_%d"), Kind, Item.ModelId, SceneryMeshes.Num());
	UProceduralMeshComponent* Proc = NewObject<UProceduralMeshComponent>(this, CompName);
	if (!Proc)
	{
		return true;
	}
	Proc->SetupAttachment(GetRootComponent());
	Proc->RegisterComponent();
	// Buildings stay sync so pawn collision exists the same frame they spawn.
	// Outdoor stabs and flora async-cook — Yaraq's ~90 colliding stabs per LB were a hitch.
	Proc->bUseAsyncCooking = !Item.bBuilding;
	Proc->bUseComplexAsSimpleCollision = true;
	// LOD enables nearby casters. Spawning every unique PMC with CastShadow on is the
	// Ayan pop + hitch (whole-scene cache recast of the new ring).
	Proc->SetCastShadow(false);
	Proc->bCastDynamicShadow = false;
	Proc->bCastContactShadow = false;
	Proc->bCastFarShadow = false;
	Proc->bCastInsetShadow = false;
	// Thin building shells block light from either side.
	Proc->bCastShadowAsTwoSided = Item.bBuilding;

	// Buildings + landblock Stabs: PhysicsBSP + walkable draw faces. Outdoor wooden stairs /
	// stoops are often Stab scenery (not Building shells) with soft-alpha + empty PhysicsBSP —
	// forceDraw=0 left ZERO collision (log spam 0x020002F3–F5). Region flora uses authored physics only.
	const bool bForceDrawCollision = Item.bBuilding || (!Item.bRegionDesc && bCollide);
	const bool bIndoorStairCollision = Item.bBuilding;
	if (!Dat->ApplySetupToProceduralMesh(Proc, static_cast<int32>(Item.ModelId), WorldScale, bCollide, PlacementId,
		bForceDrawCollision, bIndoorStairCollision, /*bOutdoorLit*/ true, /*bReverseFaces*/ Item.bBuilding))
	{
		UE_LOG(LogTemp, Verbose, TEXT("ACE: scenery Setup 0x%08X failed to build (%s)"), Item.ModelId, Kind);
		Proc->DestroyComponent();
		return true;
	}

	if (bCollide)
	{
		Proc->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
		Proc->SetCollisionObjectType(ECC_WorldStatic);
		Proc->SetCollisionResponseToAllChannels(ECR_Block);
		Proc->SetCollisionResponseToChannel(ECC_Visibility, ECR_Ignore);
		Proc->SetCollisionResponseToChannel(ECC_Pawn, ECR_Block);
		Proc->SetCollisionResponseToChannel(ECC_Camera, ECR_Block);
		// Buildings + outdoor Stab stairs: allow step onto ledges. Region flora stays off.
		Proc->CanCharacterStepUpOn = bForceDrawCollision ? ECB_Yes : ECB_No;
		Proc->RecreatePhysicsState();
	}
	else
	{
		Proc->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Proc->CanCharacterStepUpOn = ECB_No;
	}
	Proc->SetRelativeTransform(RelXform);
	if (Item.bBuilding)
	{

	}
	Proc->UpdateBounds();
	if (bCollide && !Item.bBuilding && !Item.bRegionDesc)
	{
		// Deck/dock tops are thin walkable tris — the capsule walks through the edge.
		// A hidden slab at the mesh top blocks side entry without filling the volume
		// under the dock (pilings stay in the XY extent, Z stays at the deck).
		const FBoxSphereBounds LocalB = Proc->GetLocalBounds();
		if (LocalB.BoxExtent.X > 40.f && LocalB.BoxExtent.Y > 40.f)
		{
			UBoxComponent* Slab = NewObject<UBoxComponent>(this);
			if (Slab)
			{
				Slab->SetupAttachment(Proc);
				Slab->SetRelativeLocation(LocalB.Origin + FVector(0.f, 0.f, LocalB.BoxExtent.Z - 18.f));
				Slab->SetBoxExtent(FVector(LocalB.BoxExtent.X, LocalB.BoxExtent.Y, 18.f));
				Slab->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
				Slab->SetCollisionObjectType(ECC_WorldStatic);
				Slab->SetCollisionResponseToAllChannels(ECR_Block);
				Slab->SetCollisionResponseToChannel(ECC_Visibility, ECR_Ignore);
				Slab->SetCollisionResponseToChannel(ECC_Pawn, ECR_Block);
				Slab->SetCollisionResponseToChannel(ECC_Camera, ECR_Ignore);
				Slab->CanCharacterStepUpOn = ECB_No;
				Slab->SetHiddenInGame(true);
				Slab->SetCastShadow(false);
				Slab->RegisterComponent();
			}
		}
	}
	if (Item.bBuilding)
	{
		Proc->SetCastShadow(true);
		Proc->bCastDynamicShadow = true;
		Proc->bCastShadowAsTwoSided = true;
	}
	Proc->MarkRenderStateDirty();
	const int32 MeshIndex = SceneryMeshes.Add(Proc);
	if (Item.bBuilding)
	{
		BuildingMeshIndices.Add(MeshIndex);
		BuildingInfoIndices.Add(Item.LandblockBuildingIndex);
		Proc->ComponentTags.AddUnique(FName(TEXT("ACEBuildingShell")));
		Proc->CanCharacterStepUpOn = ECB_No;
		const bool bHideThisShell = IndoorHideBuildingInfoIndices.Contains(Item.LandblockBuildingIndex);
		if (bHideThisShell)
		{
			Proc->SetHiddenInGame(true);
			Proc->SetVisibility(false);
			Proc->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
			Proc->SetCollisionObjectType(ECC_WorldStatic);
			Proc->SetCollisionResponseToAllChannels(ECR_Ignore);
			Proc->SetCollisionResponseToChannel(ECC_Camera, ECR_Block);
			Proc->RecreatePhysicsState();
		}
	}
	else if (bIndoorScenerySuppressed)
	{
		Proc->SetHiddenInGame(true);
		Proc->SetVisibility(false);
		Proc->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	}
	return true;
}

void AACELandblockActor::QueueScenery(UACEDatSubsystem* Dat)
{
	// Keep far grass built while this block was in the grass-only ring.
	ClearScenery(true);
	if (!Dat)
	{
		return;
	}

	bSceneryQueued = true;
	ACEOutdoorVegetation::Attach(*this, *Dat);
	if (const auto Snapshot = Dat->GetLandblockInfo(static_cast<uint32>(LandblockId)))
	{
		const auto& Info = *Snapshot;
		PendingScenery.Reserve(Info.Objects.Num() + Info.Buildings.Num());
		for (int32 Bi = 0; Bi < Info.Buildings.Num(); ++Bi)
		{
			const FACEDatLandblockBuilding& Building = Info.Buildings[Bi];
			if (Building.ModelId == 0)
			{
				continue;
			}
			FPendingScenery Item;
			Item.ModelId = Building.ModelId;
			Item.Origin = Building.Origin;
			Item.Orientation = Building.Orientation;
			Item.bBuilding = true;
			Item.LandblockBuildingIndex = Bi;
			PendingScenery.Add(Item);
			Dat->RequestSetupMesh(Building.ModelId, WorldScale);
		}
		for (const FACEDatLandblockStab& Stab : Info.Objects)
		{
			if (Stab.Id == 0)
			{
				continue;
			}
			FPendingScenery Item;
			Item.ModelId = Stab.Id;
			Item.Origin = Stab.Origin;
			Item.Orientation = Stab.Orientation;
			Item.bBuilding = false;
			PendingScenery.Add(Item);
			Dat->RequestSetupMesh(Stab.Id, WorldScale, UACEDatSubsystem::ACEPlacementResting);
		}

		UE_LOG(LogTemp, Log, TEXT("ACE: Landblock 0x%08X scenery queued — %d buildings, %d stabs"),
			LandblockId, Info.Buildings.Num(), Info.Objects.Num());
	}
	else
	{
		UE_LOG(LogTemp, Verbose, TEXT("ACE: Landblock 0x%08X has no LandblockInfo — RegionDesc only"), LandblockId);
	}

	TryQueueRegionDesc(Dat);

	if (PendingScenery.Num() > 0 || bRegionDescCollectPending)
	{
		SetActorTickEnabled(true);
	}
}

bool AACELandblockActor::TryQueueRegionDesc(UACEDatSubsystem* Dat)
{
	if (!Dat)
	{
		bRegionDescCollectPending = false;
		return false;
	}

	TArray<FACEDatRegionSceneryItem> RegionItems;
	if (!Dat->CollectRegionScenery(static_cast<uint32>(LandblockId), WorldScale, RegionItems))
	{
		bRegionDescCollectPending = true;
		SetActorTickEnabled(true);
		return false;
	}

	bRegionDescCollectPending = false;
	for (const FACEDatRegionSceneryItem& Region : RegionItems)
	{
		FPendingScenery Item;
		Item.ModelId = Region.SetupId;
		Item.Origin = FVector3f(Region.OriginAc);
		Item.Orientation = FQuat4f(
			Region.Orientation.X, Region.Orientation.Y, Region.Orientation.Z, Region.Orientation.W);
		Item.Scale = Region.Scale;
		Item.bBuilding = false;
		Item.bRegionDesc = true;
		PendingScenery.Add(Item);
		Dat->RequestSetupMesh(Region.SetupId, WorldScale);
	}
	UE_LOG(LogTemp, Log, TEXT("ACE: Landblock 0x%08X RegionDesc scenery +%d"),
		LandblockId, RegionItems.Num());
	return true;
}

bool AACELandblockActor::LoadLandblockSceneryOnly(int32 InLandblockId, float InWorldScale, bool bInFullResDetail)
{
	if (!bInFullResDetail || LandblockId != (InLandblockId & 0xFFFF0000) || WorldScale != InWorldScale)
	{
		ACEOutdoorVegetation::Clear(*this);
	}
	LandblockId = InLandblockId & 0xFFFF0000;
	WorldScale = InWorldScale;

	UGameInstance* GI = GetGameInstance();
	if (!GI)
	{
		if (UWorld* World = GetWorld())
		{
			GI = World->GetGameInstance();
		}
	}
	UACEDatSubsystem* Dat = GI ? GI->GetSubsystem<UACEDatSubsystem>() : nullptr;
	if (!Dat)
	{
		return false;
	}

	// Empty collision on child — chunk owns walkable terrain.
	if (TerrainMesh)
	{
		TerrainMesh->ClearAllMeshSections();
		TerrainMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		TerrainMesh->SetVisibility(false);
		TerrainMesh->SetHiddenInGame(true);
	}

	const uint32 Cell = static_cast<uint32>(LandblockId);
	const uint32 Lbx = (Cell >> 24) & 0xFF;
	const uint32 Lby = (Cell >> 16) & 0xFF;
	const FVector Origin = FACEPosition::AceVectorToUnreal(FVector(Lbx * 192.f, Lby * 192.f, 0.f), WorldScale);
	SetActorLocation(Origin);

#if WITH_EDITOR
	AddOutdoorStudyGroundCover(*this, *Dat);
#endif
	bFullResDetail = bInFullResDetail;
	if (bFullResDetail)
	{
		QueueScenery(Dat);
	}
	return true;
}

bool AACELandblockActor::LoadLandblock(int32 InLandblockId, float InWorldScale, bool bInFullResDetail, int32 PolySize, int32 TransDir)
{
	if (!bInFullResDetail || LandblockId != (InLandblockId & 0xFFFF0000) || WorldScale != InWorldScale)
	{
		ACEOutdoorVegetation::Clear(*this);
	}
	LandblockId = InLandblockId & 0xFFFF0000;
	WorldScale = InWorldScale;

	UGameInstance* GI = GetGameInstance();
	if (!GI)
	{
		if (UWorld* World = GetWorld())
		{
			GI = World->GetGameInstance();
		}
	}
	if (!GI)
	{
		UE_LOG(LogTemp, Error, TEXT("ACE: LoadLandblock 0x%08X — no GameInstance"), LandblockId);
		return false;
	}

	UACEDatSubsystem* Dat = GI->GetSubsystem<UACEDatSubsystem>();
	const int32 UsePoly = (PolySize == 2 || PolySize == 4 || PolySize == 8) ? PolySize : 1;
	const int32 UseDir = (UsePoly > 1) ? TransDir : 0;
	if (!Dat || !Dat->ApplyLandblockToProceduralMesh(TerrainMesh, LandblockId, WorldScale, UsePoly, UseDir))
	{
		UE_LOG(LogTemp, Warning, TEXT("ACE: LoadLandblock 0x%08X — failed (DatReady=%d); will retry on next sync"),
			LandblockId, (Dat && Dat->IsDatReady()) ? 1 : 0);
		return false;
	}
	AppliedPolySize = UsePoly;
	AppliedTransDir = UseDir;
	ApplyDesiredOutdoorTerrainState();

	const uint32 Cell = static_cast<uint32>(LandblockId);
	const uint32 Lbx = (Cell >> 24) & 0xFF;
	const uint32 Lby = (Cell >> 16) & 0xFF;
	const FVector Origin = FACEPosition::AceVectorToUnreal(FVector(Lbx * 192.f, Lby * 192.f, 0.f), WorldScale);
	SetActorLocation(Origin);

#if WITH_EDITOR
	AddOutdoorStudyGroundCover(*this, *Dat);
#endif
	bFullResDetail = bInFullResDetail;
	if (bFullResDetail)
	{
		QueueScenery(Dat);
	}
	return true;
}

void AACELandblockActor::RefreshImportedScenery(UACEDatSubsystem& Dat)
{
	for (const auto& Pair : SceneryHisms)
	{
		const uint32 Id = uint32(Pair.Key >> 32);
		if (!Pair.Value || !ACELegionsSky::IsMappedScenery(Id)) continue;
		const int32 Placement = int32(Pair.Key & 0x7fffffffu);
		const bool Collision = (Pair.Key & 0x80000000u) != 0;
		Dat.GetOrBuildSetupMeshShared(Id,WorldScale,Placement);
		if (auto* Mesh = Dat.GetOrCreateSetupStaticMesh(Id,WorldScale,Collision,Placement,false,false,true))
		{
			Pair.Value->EmptyOverrideMaterials();
			Pair.Value->SetStaticMesh(Mesh);
			Dat.BindSetupStaticMeshMaterials(Pair.Value,Id,WorldScale,Collision,Placement,false,false,true);
		}
	}
}

bool AACELandblockActor::ReapplyOutdoorTerrain()
{
	if (!TerrainMesh || LandblockId == 0)
	{
		return false;
	}
	// Scenery-only children under chunks keep an empty hidden TerrainMesh.
	if (!TerrainMesh->IsVisible() && TerrainMesh->GetNumSections() == 0
		&& TerrainMesh->GetCollisionEnabled() == ECollisionEnabled::NoCollision)
	{
		return false;
	}

	UGameInstance* GI = GetGameInstance();
	if (!GI)
	{
		if (UWorld* World = GetWorld())
		{
			GI = World->GetGameInstance();
		}
	}
	UACEDatSubsystem* Dat = GI ? GI->GetSubsystem<UACEDatSubsystem>() : nullptr;
	if (!Dat)
	{
		return false;
	}
	Dat->InvalidateBuildingInteriorFootprints(static_cast<uint32>(LandblockId));
	const bool bOk = Dat->ApplyLandblockToProceduralMesh(TerrainMesh, LandblockId, WorldScale, AppliedPolySize, AppliedTransDir);
	ApplyDesiredOutdoorTerrainState();
	return bOk;
}
