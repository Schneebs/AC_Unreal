#include "ACEOutdoorBoulders.h"

#include "ACEDatSubsystem.h"
#include "ACEOutdoorStudy.h"
#include "ACERuntimeOptions.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "MeshDescription.h"
#include "StaticMeshAttributes.h"
#include "StaticMeshResources.h"
#include "UObject/ObjectKey.h"
#include "UObject/Package.h"

#if WITH_EDITORONLY_DATA
#include "Materials/MaterialExpressionConstant.h"
#include "Materials/MaterialExpressionCustom.h"
#include "Materials/MaterialExpressionScalarParameter.h"
#include "Materials/MaterialExpressionTextureObjectParameter.h"
#include "Materials/MaterialExpressionVertexColor.h"
#include "Materials/MaterialExpressionVertexNormalWS.h"
#include "Materials/MaterialExpressionWorldPosition.h"
#endif

namespace
{
	// The rounded tan boulder (and its taller twin) that dot most grassland.
	constexpr uint32 TanBoulderSetup = 0x020005C9u;
	constexpr uint32 TallTanBoulderSetup = 0x020005D0u;
	constexpr int32 SubdivisionLevels = 3;
	const FName RockTextureParameter(TEXT("RockTexture"));
	const FName RockScaleParameter(TEXT("RockUnitsPerMeter"));

	struct FRockMesh
	{
		TArray<FVector> Positions;
		TArray<int32> Indices;
		TArray<FVector> Normals;
		TArray<FLinearColor> Colors;
	};

	bool ReadStock(const UStaticMesh& Stock, FRockMesh& Out)
	{
		const FStaticMeshRenderData* Render = Stock.GetRenderData();
		if (!Stock.bAllowCPUAccess || !Render || Render->LODResources.IsEmpty()) return false;
		const FStaticMeshLODResources& LOD = Render->LODResources[0];
		const auto Indices = LOD.IndexBuffer.GetArrayView();
		const uint32 VertexCount = LOD.VertexBuffers.PositionVertexBuffer.GetNumVertices();
		if (Indices.Num() < 3 || Indices.Num() > 3 * 2048 || VertexCount == 0) return false;
		// Weld the faceted stock corners so subdivision produces one closed surface.
		TMap<FIntVector, int32> Welded;
		for (int32 Index = 0; Index + 2 < Indices.Num(); Index += 3)
		{
			int32 Face[3];
			for (int32 Corner = 0; Corner < 3; ++Corner)
			{
				const uint32 Source = Indices[Index + Corner];
				if (Source >= VertexCount) return false;
				const FVector P(LOD.VertexBuffers.PositionVertexBuffer.VertexPosition(Source));
				const FIntVector Cell(FMath::RoundToInt(P.X * 64.), FMath::RoundToInt(P.Y * 64.), FMath::RoundToInt(P.Z * 64.));
				if (const int32* Existing = Welded.Find(Cell)) Face[Corner] = *Existing;
				else Face[Corner] = Welded.Add(Cell, Out.Positions.Add(P));
			}
			if (Face[0] == Face[1] || Face[1] == Face[2] || Face[0] == Face[2]) continue;
			Out.Indices.Append(Face, 3);
		}
		return Out.Indices.Num() >= 3;
	}

	void Subdivide(FRockMesh& Mesh)
	{
		TMap<uint64, int32> Midpoints;
		auto Midpoint = [&](int32 A, int32 B)
		{
			const uint64 Key = (uint64(FMath::Min(A, B)) << 32) | uint32(FMath::Max(A, B));
			if (const int32* Existing = Midpoints.Find(Key)) return *Existing;
			return Midpoints.Add(Key, Mesh.Positions.Add((Mesh.Positions[A] + Mesh.Positions[B]) * .5));
		};
		TArray<int32> Next;
		Next.Reserve(Mesh.Indices.Num() * 4);
		for (int32 Index = 0; Index + 2 < Mesh.Indices.Num(); Index += 3)
		{
			const int32 A = Mesh.Indices[Index], B = Mesh.Indices[Index + 1], C = Mesh.Indices[Index + 2];
			const int32 AB = Midpoint(A, B), BC = Midpoint(B, C), CA = Midpoint(C, A);
			Next.Append({A, AB, CA, AB, B, BC, CA, BC, C, AB, BC, CA});
		}
		Mesh.Indices = MoveTemp(Next);
	}

	TArray<FVector> ComputeNormals(const FRockMesh& Mesh)
	{
		TArray<FVector> Normals;
		Normals.Init(FVector::ZeroVector, Mesh.Positions.Num());
		for (int32 Index = 0; Index + 2 < Mesh.Indices.Num(); Index += 3)
		{
			const int32 A = Mesh.Indices[Index], B = Mesh.Indices[Index + 1], C = Mesh.Indices[Index + 2];
			// Area-weighted; the sign is settled below from the rock's shape.
			const FVector Face = FVector::CrossProduct(Mesh.Positions[C] - Mesh.Positions[A], Mesh.Positions[B] - Mesh.Positions[A]);
			Normals[A] += Face;
			Normals[B] += Face;
			Normals[C] += Face;
		}
		FVector Center = FVector::ZeroVector;
		for (const FVector& P : Mesh.Positions) Center += P;
		Center /= FMath::Max(1, Mesh.Positions.Num());
		double Outward = 0.;
		for (int32 Vertex = 0; Vertex < Normals.Num(); ++Vertex)
			Outward += FVector::DotProduct(Normals[Vertex], Mesh.Positions[Vertex] - Center);
		const double Sign = Outward < 0. ? -1. : 1.;
		for (FVector& Normal : Normals) Normal = (Normal * Sign).GetSafeNormal(UE_SMALL_NUMBER, FVector::UpVector);
		return Normals;
	}

	/** Taubin smoothing rounds the stock facets without shrinking the rock. */
	void Smooth(FRockMesh& Mesh, int32 Passes)
	{
		TArray<TSet<int32>> Neighbors;
		Neighbors.SetNum(Mesh.Positions.Num());
		for (int32 Index = 0; Index + 2 < Mesh.Indices.Num(); Index += 3)
			for (int32 Corner = 0; Corner < 3; ++Corner)
			{
				const int32 A = Mesh.Indices[Index + Corner], B = Mesh.Indices[Index + (Corner + 1) % 3];
				Neighbors[A].Add(B);
				Neighbors[B].Add(A);
			}
		TArray<FVector> Moved;
		for (int32 Pass = 0; Pass < Passes * 2; ++Pass)
		{
			const double Weight = Pass % 2 == 0 ? .5 : -.53;
			Moved = Mesh.Positions;
			for (int32 Vertex = 0; Vertex < Mesh.Positions.Num(); ++Vertex)
			{
				if (Neighbors[Vertex].IsEmpty()) continue;
				FVector Average = FVector::ZeroVector;
				for (int32 Other : Neighbors[Vertex]) Average += Mesh.Positions[Other];
				Average /= Neighbors[Vertex].Num();
				Moved[Vertex] += (Average - Mesh.Positions[Vertex]) * Weight;
			}
			Mesh.Positions = Moved;
		}
	}

	double Fbm(const FVector& P, int32 Octaves)
	{
		double Sum = 0., Amplitude = .5, Frequency = 1., Norm = 0.;
		for (int32 Octave = 0; Octave < Octaves; ++Octave)
		{
			Sum += Amplitude * FMath::PerlinNoise3D(P * Frequency + FVector(17.3 * Octave, 5.1 * Octave, 11.7 * Octave));
			Norm += Amplitude;
			Amplitude *= .5;
			Frequency *= 2.03;
		}
		return Sum / Norm;
	}

	/**
	 * Builds the refined rock in the stock mesh's own frame, so every stock
	 * placement transform applies unchanged. Vertex color carries exposure
	 * (R), moss (G) and base soil (B) for the material.
	 */
	bool BuildRock(const UStaticMesh& Stock, float WorldScale, uint32 SetupId, FRockMesh& Rock)
	{
		if (!ReadStock(Stock, Rock)) return false;
		for (int32 Level = 0; Level < SubdivisionLevels; ++Level) Subdivide(Rock);
		Smooth(Rock, 3);
		const TArray<FVector> BaseNormals = ComputeNormals(Rock);
		FBox Bounds(Rock.Positions);
		const double Meters = FMath::Max(WorldScale, 1.e-3f);
		const double Height = FMath::Max(Bounds.GetSize().Z / Meters, .1);
		const double Size = FMath::Max(Bounds.GetSize().GetMax() / Meters, .1);
		const FVector Seed(SetupId % 97, (SetupId >> 8) % 89, 3.7);
		TArray<double> Crack;
		Crack.SetNumZeroed(Rock.Positions.Num());
		for (int32 Vertex = 0; Vertex < Rock.Positions.Num(); ++Vertex)
		{
			const FVector P = Rock.Positions[Vertex] / Meters + Seed;
			const double Rise = (Rock.Positions[Vertex].Z - Bounds.Min.Z) / Meters / Height;
			// Large lumps, fine grain, shallow bedding planes and narrow cracks.
			const double Lumps = .055 * Size * Fbm(P * .55, 3);
			const double Grain = .018 * Fbm(P * 3.4, 3);
			const double Bedding = .010 * FMath::Sin(P.Z * 7.5 + 2.2 * FMath::PerlinNoise3D(P * .6));
			const double Ridge = 1. - FMath::Abs(FMath::PerlinNoise3D(P * 1.45 + FVector(41.)));
			Crack[Vertex] = FMath::Square(FMath::Clamp((Ridge - .90) / .10, 0., 1.));
			// The buried foot stays where the stock collision expects ground.
			const double Embed = FMath::SmoothStep(0., .12, Rise);
			const double Offset = (Lumps + Grain + Bedding - .045 * Crack[Vertex]) * Embed;
			Rock.Positions[Vertex] += BaseNormals[Vertex] * (Offset * Meters);
		}
		Rock.Normals = ComputeNormals(Rock);
		Rock.Colors.SetNum(Rock.Positions.Num());
		for (int32 Vertex = 0; Vertex < Rock.Positions.Num(); ++Vertex)
		{
			const FVector P = Rock.Positions[Vertex] / Meters + Seed;
			const double Rise = (Rock.Positions[Vertex].Z - Bounds.Min.Z) / Meters / Height;
			const double Hollow = FMath::Max(0., -Fbm(P * 3.4, 2));
			const double Exposure = FMath::Clamp(1. - 1.1 * Crack[Vertex] - 1.6 * Hollow, 0., 1.);
			const double Upward = FMath::SmoothStep(.45, .92, Rock.Normals[Vertex].Z);
			const double Patches = FMath::SmoothStep(-.15, .45, Fbm(P * .9 + FVector(23.), 3));
			const double Moss = FMath::Clamp(Upward * Patches * .9 + .25 * Crack[Vertex] * Upward, 0., 1.);
			const double Soil = 1. - FMath::SmoothStep(.03, .24, Rise + .05 * FMath::PerlinNoise3D(P * 2.));
			Rock.Colors[Vertex] = FLinearColor(Exposure, Moss, Soil, 1.f);
		}
		return true;
	}

	UStaticMesh* BuildRockMesh(UACEDatSubsystem& Dat, const UStaticMesh& Stock, float WorldScale, uint32 SetupId)
	{
		FRockMesh Rock;
		if (!BuildRock(Stock, WorldScale, SetupId, Rock)) return nullptr;
		FMeshDescription Desc;
		FStaticMeshAttributes Attr(Desc);
		Attr.Register();
		auto Positions = Attr.GetVertexPositions();
		auto Normals = Attr.GetVertexInstanceNormals();
		auto Colors = Attr.GetVertexInstanceColors();
		auto UVs = Attr.GetVertexInstanceUVs();
		UVs.SetNumChannels(1);
		const FPolygonGroupID Group = Desc.CreatePolygonGroup();
		Attr.GetPolygonGroupMaterialSlotNames()[Group] = Stock.GetStaticMaterials()[0].MaterialSlotName;
		TArray<FVertexInstanceID> Instances;
		Instances.Reserve(Rock.Positions.Num());
		for (int32 Vertex = 0; Vertex < Rock.Positions.Num(); ++Vertex)
		{
			const FVertexID Id = Desc.CreateVertex();
			Positions[Id] = FVector3f(Rock.Positions[Vertex]);
			const FVertexInstanceID Instance = Desc.CreateVertexInstance(Id);
			Normals[Instance] = FVector3f(Rock.Normals[Vertex]);
			Colors[Instance] = FVector4f(Rock.Colors[Vertex]);
			UVs.Set(Instance, 0, FVector2f::ZeroVector);
			Instances.Add(Instance);
		}
		for (int32 Index = 0; Index + 2 < Rock.Indices.Num(); Index += 3)
		{
			const FVertexInstanceID Face[] = {Instances[Rock.Indices[Index]], Instances[Rock.Indices[Index + 1]],
				Instances[Rock.Indices[Index + 2]]};
			Desc.CreatePolygon(Group, Face);
		}
		auto* Result = NewObject<UStaticMesh>(&Dat, NAME_None, RF_Transient | RF_DuplicateTransient);
		Result->SetStaticMaterials(Stock.GetStaticMaterials());
		UStaticMesh::FBuildMeshDescriptionsParams Params;
		Params.bBuildSimpleCollision = false;
		Params.bFastBuild = true;
		Params.bMarkPackageDirty = false;
		Result->BuildFromMeshDescriptions({&Desc}, Params);
		return Result->GetRenderData() ? Result : nullptr;
	}

#if WITH_EDITORONLY_DATA
	UMaterial* MakeRockMaterial()
	{
		auto* Material = NewObject<UMaterial>(GetTransientPackage(), TEXT("M_ACEOutdoorBoulder_v1"), RF_Transient);
		Material->SetShadingModel(MSM_DefaultLit);
		Material->bTangentSpaceNormal = false;
		Material->SetUsageByFlag(MATUSAGE_InstancedStaticMeshes, true);
		auto* Editor = Material->GetEditorOnlyData();
		auto* Texture = NewObject<UMaterialExpressionTextureObjectParameter>(Material);
		Texture->ParameterName = RockTextureParameter;
		Texture->Texture = LoadObject<UTexture>(nullptr, TEXT("/Engine/EngineResources/WhiteSquareTexture.WhiteSquareTexture"));
		Texture->SamplerType = SAMPLERTYPE_Color;
		auto* Position = NewObject<UMaterialExpressionWorldPosition>(Material);
		auto* Normal = NewObject<UMaterialExpressionVertexNormalWS>(Material);
		auto* Vertex = NewObject<UMaterialExpressionVertexColor>(Material);
		auto* Scale = NewObject<UMaterialExpressionScalarParameter>(Material);
		Scale->ParameterName = RockScaleParameter;
		Scale->DefaultValue = 100.f;
		auto* Stone = NewObject<UMaterialExpressionCustom>(Material);
		Stone->OutputType = CMOT_Float3;
		Stone->AdditionalOutputs.Add({TEXT("ShadedNormal"), CMOT_Float3});
		Stone->AdditionalOutputs.Add({TEXT("Ambient"), CMOT_Float3});
		Stone->Code = TEXT(R"(
			// World-projected stone, so the stock image no longer stretches across the boulder.
			float3 W = LWCToFloat(P) / UnitsPerMeter;
			float3 n = normalize(N);
			float3 Blend = pow(abs(n), 4.0);
			Blend /= Blend.x + Blend.y + Blend.z;
			// DAT textures clamp, so wrap here and keep the unwrapped gradients for mips.
			#define ROCK_SAMPLE(UV) Texture2DSampleGrad(Tex, TexSampler, frac(UV), ddx(UV), ddy(UV)).rgb
			float3 Broad =
				ROCK_SAMPLE(W.yz * 0.38) * Blend.x +
				ROCK_SAMPLE(W.xz * 0.38) * Blend.y +
				ROCK_SAMPLE(W.xy * 0.38) * Blend.z;
			float3 Fine =
				ROCK_SAMPLE(W.yz * 1.45 + 0.31) * Blend.x +
				ROCK_SAMPLE(W.xz * 1.45 + 0.57) * Blend.y +
				ROCK_SAMPLE(W.xy * 1.45 + 0.13) * Blend.z;
			#undef ROCK_SAMPLE
			float Luma = dot(Fine, float3(0.30, 0.59, 0.11));
			float BroadLuma = dot(Broad, float3(0.30, 0.59, 0.11));
			float3 Stone = Broad * lerp(0.72, 1.28, saturate(Luma / max(BroadLuma, 0.05) * 0.5));

			// Surface-gradient bump from the fine stone pattern (heights in meters).
			// Kept shallow: screen-space derivatives turn a deep bump into pixel grain up close.
			float Height = 0.009 * BroadLuma + 0.004 * Luma;
			float3 dPdx = ddx(W), dPdy = ddy(W);
			float3 R1 = cross(dPdy, n), R2 = cross(n, dPdx);
			float Det = dot(dPdx, R1);
			float3 Gradient = sign(Det) * (ddx(Height) * R1 + ddy(Height) * R2);
			// Guard grazing pixels where the screen-space frame collapses.
			float3 Tilt = Gradient / max(abs(Det), 1e-14);
			Tilt *= min(1.0, 0.8 / max(length(Tilt), 1e-6));
			ShadedNormal = abs(Det) > 1e-14 ? normalize(n - Tilt) : n;

			float Exposure = Paint.r, Moss = Paint.g, Soil = Paint.b;
			float3 Color = Stone * lerp(0.42, 1.04, Exposure);
			float3 Lichen = float3(0.15, 0.19, 0.07) * (0.62 + 0.9 * Luma);
			Color = lerp(Color, Lichen, Moss * 0.85);
			float3 Earth = float3(0.19, 0.145, 0.095) * (0.75 + 0.5 * Luma);
			Color = lerp(Color, Earth, Soil * 0.8);
			Ambient = Color * 0.30 * lerp(0.55, 1.0, Exposure);
			return Color * 0.82;
		)");
		for (const auto& Pair : {TPair<FName, UMaterialExpression*>(TEXT("Tex"), Texture), {TEXT("P"), Position},
			{TEXT("N"), Normal}, {TEXT("Paint"), Vertex}, {TEXT("UnitsPerMeter"), Scale}})
		{
			auto& Pin = Stone->Inputs.AddDefaulted_GetRef();
			Pin.InputName = Pair.Key;
			Pin.Input.Connect(0, Pair.Value);
		}
		Stone->RebuildOutputs();
		auto* Roughness = NewObject<UMaterialExpressionConstant>(Material);
		Roughness->R = .86f;
		auto* Specular = NewObject<UMaterialExpressionConstant>(Material);
		Specular->R = .28f;
		for (auto* Expression : TArray<UMaterialExpression*>{Texture, Position, Normal, Vertex, Scale, Stone, Roughness, Specular})
			Editor->ExpressionCollection.AddExpression(Expression);
		Editor->BaseColor.Connect(0, Stone);
		Editor->Normal.Connect(1, Stone);
		Editor->EmissiveColor.Connect(2, Stone);
		Editor->Roughness.Connect(0, Roughness);
		Editor->Specular.Connect(0, Specular);
		Material->PostEditChange();
		return Material;
	}
#endif

	UMaterialInterface* GetRockMaterial(UMaterialInterface* StockMaterial, float WorldScale)
	{
		UTexture* StockTexture = nullptr;
		if (!StockMaterial || !StockMaterial->GetTextureParameterValue(FMaterialParameterInfo(TEXT("ACETexture")), StockTexture) ||
			!StockTexture) return nullptr;
		UMaterialInterface* Base = ACEOutdoorBoulders::RockMaterialParent();
		if (!Base) return nullptr;
		static TMap<TObjectKey<UTexture>, TWeakObjectPtr<UMaterialInstanceDynamic>> Instances;
		if (auto* Existing = Instances.FindRef(StockTexture).Get()) return Existing;
		auto* Instance = UMaterialInstanceDynamic::Create(Base, GetTransientPackage());
		Instance->SetTextureParameterValue(RockTextureParameter, StockTexture);
		Instance->SetScalarParameterValue(RockScaleParameter, WorldScale);
		Instances.Add(StockTexture, Instance);
		return Instance;
	}
}

UMaterialInterface* ACEOutdoorBoulders::RockMaterialParent()
{
	static TWeakObjectPtr<UMaterialInterface> Base;
	if (!Base.IsValid())
	{
#if WITH_EDITORONLY_DATA
		Base = MakeRockMaterial();
#else
		static const TCHAR* Path = TEXT("/Game/ACE/RuntimeMaterials/M_ACEOutdoorBoulder_v1.M_ACEOutdoorBoulder_v1");
		Base = LoadObject<UMaterialInterface>(nullptr, Path);
		if (!Base.IsValid()) UE_LOG(LogTemp, Error, TEXT("ACE: missing cooked material %s; run ACEPrepareRuntimeMaterials and recook"), Path);
#endif
	}
	return Base.Get();
}

bool ACEOutdoorBoulders::IsEnabled()
{
	return ACERuntimeOptions::CustomVisualsActive() &&
		(ACERuntimeOptions::EnhancedMatchingAssets() || ACEOutdoorStudy::IsGroundStudy());
}

bool ACEOutdoorBoulders::IsBoulder(uint32 SetupId)
{
	return SetupId == TanBoulderSetup || SetupId == TallTanBoulderSetup;
}

UInstancedStaticMeshComponent* ACEOutdoorBoulders::CreateVisual(UACEDatSubsystem& Dat,
	UInstancedStaticMeshComponent& Stock, float WorldScale, uint32 SetupId, int32 PlacementId)
{
	UStaticMesh* StockMesh = Stock.GetStaticMesh();
	if (!StockMesh || !IsBoulder(SetupId) || StockMesh->GetStaticMaterials().Num() != 1) return nullptr;
	UMaterialInterface* Material = GetRockMaterial(Stock.GetMaterial(0), WorldScale);
	if (!Material) return nullptr;
	static TMap<TObjectKey<UStaticMesh>, TWeakObjectPtr<UStaticMesh>> Meshes;
	UStaticMesh* Mesh = Meshes.FindRef(StockMesh).Get();
	if (!Mesh)
	{
		auto* Source = StockMesh->bAllowCPUAccess ? StockMesh : Dat.GetOrCreateSetupStaticMesh(SetupId, WorldScale, true, PlacementId);
		Mesh = Source ? BuildRockMesh(Dat, *Source, WorldScale, SetupId) : nullptr;
		if (!Mesh) return nullptr;
		Meshes.Add(StockMesh, Mesh);
	}
	const FName Name = MakeUniqueObjectName(Stock.GetOwner(), UInstancedStaticMeshComponent::StaticClass(),
		*FString::Printf(TEXT("RefinedBoulder_%08X"), SetupId));
	auto* Visual = NewObject<UInstancedStaticMeshComponent>(Stock.GetOwner(), Name);
	Visual->SetupAttachment(Stock.GetAttachParent());
	Visual->SetRelativeTransform(Stock.GetRelativeTransform());
	Visual->SetMobility(Stock.Mobility);
	Visual->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Visual->SetCanEverAffectNavigation(false);
	Visual->SetStaticMesh(Mesh);
	Visual->SetMaterial(0, Material);
	Visual->SetVisibility(Stock.IsVisible());
	Visual->bUseAsOccluder = Stock.bUseAsOccluder;
	return Visual;
}
