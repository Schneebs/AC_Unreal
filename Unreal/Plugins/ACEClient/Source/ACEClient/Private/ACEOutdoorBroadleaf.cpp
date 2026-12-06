#include "ACEOutdoorBroadleaf.h"

#include "ACEDatSubsystem.h"
#include "ACEOutdoorStudy.h"
#include "ACEOutdoorTuning.h"
#include "ACERuntimeOptions.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/MeshComponent.h"
#include "GameFramework/Actor.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "UObject/Package.h"
#if WITH_EDITORONLY_DATA
#include "Materials/MaterialExpressionCustom.h"
#include "Materials/MaterialExpressionLocalPosition.h"
#include "Materials/MaterialExpressionPerInstanceRandom.h"
#include "Materials/MaterialExpressionPixelDepth.h"
#include "Materials/MaterialExpressionScalarParameter.h"
#include "Materials/MaterialExpressionTextureCoordinate.h"
#include "Materials/MaterialExpressionTextureObjectParameter.h"
#include "Materials/MaterialExpressionVectorParameter.h"
#include "Materials/MaterialExpressionVertexColor.h"
#include "Materials/MaterialExpressionVertexNormalWS.h"
#include "Materials/MaterialExpressionWorldPosition.h"
#endif
#include "MeshDescription.h"
#include "StaticMeshAttributes.h"
#include "StaticMeshResources.h"
#include "UObject/ObjectKey.h"

namespace
{
	// Grassland broadleaves whose stock crowns are a few crossed leaf sheets,
	// and the surfaces those sheets use.
	struct FBroadleafKind
	{
		uint32 Setup;
		uint32 Surfaces[2];
		/** Multiplies the stock leaf painting; the small tree's lime paint is pulled toward olive. */
		FLinearColor Tint;
	};
	const FBroadleafKind Kinds[] = {
		{0x02000246u, {0x08000001u, 0x08000001u}, {.50f, .62f, .40f, 1.f}},
		{0x02000240u, {0x08000001u, 0x08000001u}, {.50f, .62f, .40f, 1.f}},
		// The large spreading broadleaf of the southern grasslands.
		{0x020003EAu, {0x0800001Cu, 0x0800001Du}, {.86f, .92f, .80f, 1.f}},
		// The tall weeping broadleaf with bright lime paint.
		{0x020004BEu, {0x08000020u, 0x08000020u}, {.34f, .42f, .28f, 1.f}},
		// The small round-crowned trees dotted over the hills.
		{0x0200062Bu, {0x08000018u, 0x08000018u}, {.92f, .96f, .86f, 1.f}},
		{0x0200062Cu, {0x0800001Bu, 0x0800001Bu}, {.92f, .96f, .86f, 1.f}},
	};
	const FName LeafTextureParameter(TEXT("LeafTexture"));
	const FName LeafTintParameter(TEXT("LeafTint"));
	// 1 where the mesh carries baked crown depth in its vertex colour (shared canopies), 0 for live trees.
	const FName LeafDepthParameter(TEXT("LeafUsesDepth"));

#if WITH_EDITORONLY_DATA
	/** Two-sided foliage leaves: stock painting x tint x baked crown depth, lit through from behind. */
	UMaterial* MakeLeafMaterial()
	{
		auto* Material = NewObject<UMaterial>(GetTransientPackage(), TEXT("M_ACEOutdoorBroadleaf_v4"), RF_Transient);
		Material->SetShadingModel(MSM_TwoSidedFoliage);
		Material->BlendMode = BLEND_Masked;
		Material->TwoSided = true;
		Material->OpacityMaskClipValue = .4f;
		Material->SetUsageByFlag(MATUSAGE_InstancedStaticMeshes, true);
		auto* Editor = Material->GetEditorOnlyData();
		auto* Texture = NewObject<UMaterialExpressionTextureObjectParameter>(Material);
		Texture->ParameterName = LeafTextureParameter;
		Texture->Texture = LoadObject<UTexture>(nullptr, TEXT("/Engine/EngineResources/WhiteSquareTexture.WhiteSquareTexture"));
		Texture->SamplerType = SAMPLERTYPE_Color;
		auto* Tint = NewObject<UMaterialExpressionVectorParameter>(Material);
		Tint->ParameterName = LeafTintParameter;
		Tint->DefaultValue = FLinearColor::White;
		auto* Tune = NewObject<UMaterialExpressionVectorParameter>(Material);
		Tune->ParameterName = ACEOutdoorTuning::LeafParameter;
		Tune->DefaultValue = ACEOutdoorTuning::Leaves();
		auto* UsesDepth = NewObject<UMaterialExpressionScalarParameter>(Material);
		UsesDepth->ParameterName = LeafDepthParameter;
		UsesDepth->DefaultValue = 1.f;
		auto* UV = NewObject<UMaterialExpressionTextureCoordinate>(Material);
		auto* Vertex = NewObject<UMaterialExpressionVertexColor>(Material);
		auto* PerTree = NewObject<UMaterialExpressionPerInstanceRandom>(Material);
		auto* Distance = NewObject<UMaterialExpressionPixelDepth>(Material);
		auto* Leaf = NewObject<UMaterialExpressionCustom>(Material);
		Leaf->OutputType = CMOT_Float3;
		Leaf->AdditionalOutputs.Add({TEXT("Opacity"), CMOT_Float1});
		Leaf->AdditionalOutputs.Add({TEXT("Ambient"), CMOT_Float3});
		Leaf->AdditionalOutputs.Add({TEXT("Through"), CMOT_Float3});
		Leaf->Code = TEXT(R"(
			float4 Paint = Texture2DSample(Tex, TexSampler, saturate(UV));
			Opacity = Paint.a;
			// Baked crown depth (about .43 deep inside to 1.08 on top), softened so far crowns are not black blobs.
			// Far crowns (25 m to 125 m) lose their dark core and get more sky fill: at range a crown read as a black blob.
			float Far = saturate((Dist - 2500.0) / 10000.0);
			float Shade = lerp(lerp(0.64, 0.96, Far), 1.04, saturate((Depth.r - 0.40) / 0.68));
			float3 Color = Paint.rgb * Tint.rgb * lerp(1.0, Shade, UsesDepth);
			// Each tree a little different: brightness, and a drift toward yellow-olive or blue-green.
			float R1 = frac(Rand * 7.13), R2 = frac(Rand * 13.7 + 0.31);
			Color *= lerp(0.86, 1.12, R1);
			Color *= lerp(float3(0.94, 1.0, 1.08), float3(1.10, 1.02, 0.80), R2);
			// Live tuning (ace.Trees.*): saturation then brightness.
			Color = lerp(dot(Color, float3(0.3, 0.59, 0.11)).xxx, Color, Tune.y) * Tune.x;
			// Sky fill so shaded crowns keep some colour.
			Ambient = Color * lerp(0.30, 1.60, Far);
			Through = Color * float3(0.55, 0.62, 0.30);
			return Color;
		)");
		for (const auto& Pair : {TPair<FName, UMaterialExpression*>(TEXT("Tex"), Texture), {TEXT("Tint"), Tint},
			{TEXT("UV"), UV}, {TEXT("Depth"), Vertex}, {TEXT("Tune"), Tune}, {TEXT("Rand"), PerTree}, {TEXT("Dist"), Distance},
			{TEXT("UsesDepth"), UsesDepth}})
		{
			auto& Pin = Leaf->Inputs.AddDefaulted_GetRef();
			Pin.InputName = Pair.Key;
			Pin.Input.Connect(Pair.Value == Tune || Pair.Value == Tint ? 5 : 0, Pair.Value);
		}
		Leaf->RebuildOutputs();
		for (auto* Expression : TArray<UMaterialExpression*>{Texture, Tint, Tune, UsesDepth, UV, Vertex, PerTree, Distance, Leaf})
			Editor->ExpressionCollection.AddExpression(Expression);
		Editor->BaseColor.Connect(0, Leaf);
		Editor->OpacityMask.Connect(1, Leaf);
		Editor->EmissiveColor.Connect(2, Leaf);
		Editor->SubsurfaceColor.Connect(3, Leaf);
		Material->PostEditChange();
		return Material;
	}
#endif

	UMaterialInterface* GetLeafMaterial(UMaterialInterface* StockLeaf, const FLinearColor& Tint, bool bVertexDepth = true)
	{
		UTexture* Painting = nullptr;
		if (!StockLeaf || !StockLeaf->GetTextureParameterValue(FMaterialParameterInfo(TEXT("ACETexture")), Painting) || !Painting)
			return nullptr;
		UMaterialInterface* Base = ACEOutdoorBroadleaf::LeafMaterialParent();
		if (!Base) return nullptr;
		static TMap<TPair<TObjectKey<UTexture>, uint32>, TWeakObjectPtr<UMaterialInstanceDynamic>> Instances;
		const TPair<TObjectKey<UTexture>, uint32> Key(Painting, HashCombine(GetTypeHash(Tint.ToFColor(false)), uint32(bVertexDepth)));
		if (auto* Existing = Instances.FindRef(Key).Get()) return Existing;
		auto* Instance = UMaterialInstanceDynamic::Create(Base, GetTransientPackage());
		Instances.Add(Key, Instance);
		Instance->SetTextureParameterValue(LeafTextureParameter, Painting);
		Instance->SetVectorParameterValue(LeafTintParameter, Tint);
		Instance->SetScalarParameterValue(LeafDepthParameter, bVertexDepth ? 1.f : 0.f);
		ACEOutdoorTuning::Apply(Instance);
		return Instance;
	}
	const FName BarkTextureParameter(TEXT("BarkTexture"));
	// 1 where the refined mesh carries the grain direction in its vertex colour, 0 for live trees (grain runs up).
	const FName BarkGrainParameter(TEXT("BarkUsesGrain"));
	/** 1 keeps more of the painting's own colour (the rust pines' red bark). */
	const FName BarkKeepPaintParameter(TEXT("BarkKeepPaint"));

#if WITH_EDITORONLY_DATA
	/**
	 * Bark: the stock painting broken into plates by deep vertical fissures (procedural, in the
	 * tree's own space so the pattern stays on the trunk), with matching bump and crevice shade.
	 */
	UMaterial* MakeBarkMaterial()
	{
		auto* Material = NewObject<UMaterial>(GetTransientPackage(), TEXT("M_ACEOutdoorBark_v1"), RF_Transient);
		Material->SetShadingModel(MSM_DefaultLit);
		Material->bTangentSpaceNormal = false;
		Material->SetUsageByFlag(MATUSAGE_InstancedStaticMeshes, true);
		auto* Editor = Material->GetEditorOnlyData();
		auto* Texture = NewObject<UMaterialExpressionTextureObjectParameter>(Material);
		Texture->ParameterName = BarkTextureParameter;
		Texture->Texture = LoadObject<UTexture>(nullptr, TEXT("/Engine/EngineResources/WhiteSquareTexture.WhiteSquareTexture"));
		Texture->SamplerType = SAMPLERTYPE_Color;
		auto* UV = NewObject<UMaterialExpressionTextureCoordinate>(Material);
		auto* Grain = NewObject<UMaterialExpressionVertexColor>(Material);
		auto* UsesGrain = NewObject<UMaterialExpressionScalarParameter>(Material);
		UsesGrain->ParameterName = BarkGrainParameter;
		UsesGrain->DefaultValue = 0.f;
		auto* KeepPaint = NewObject<UMaterialExpressionScalarParameter>(Material);
		KeepPaint->ParameterName = BarkKeepPaintParameter;
		KeepPaint->DefaultValue = 0.f;
		auto* Local = NewObject<UMaterialExpressionLocalPosition>(Material);
		auto* World = NewObject<UMaterialExpressionWorldPosition>(Material);
		World->WorldPositionShaderOffset = WPT_CameraRelative;
		auto* Normal = NewObject<UMaterialExpressionVertexNormalWS>(Material);
		auto* PerTree = NewObject<UMaterialExpressionPerInstanceRandom>(Material);
		auto* Distance = NewObject<UMaterialExpressionPixelDepth>(Material);
		auto* Bark = NewObject<UMaterialExpressionCustom>(Material);
		Bark->OutputType = CMOT_Float3;
		Bark->AdditionalOutputs.Add({TEXT("Normal"), CMOT_Float3});
		Bark->AdditionalOutputs.Add({TEXT("Ambient"), CMOT_Float3});
		Bark->AdditionalOutputs.Add({TEXT("Rough"), CMOT_Float1});
		Bark->AdditionalOutputs.Add({TEXT("Spec"), CMOT_Float1});
		Bark->Code = TEXT(R"(
			struct FBarkNoise
			{
				float Hash(float3 P) { P = frac(P * 0.3183099 + 0.1); P *= 17.0; return frac(P.x * P.y * P.z * (P.x + P.y + P.z)); }
				float Noise(float3 X)
				{
					float3 I = floor(X), F = frac(X);
					F = F * F * (3.0 - 2.0 * F);
					return lerp(lerp(lerp(Hash(I), Hash(I + float3(1, 0, 0)), F.x), lerp(Hash(I + float3(0, 1, 0)), Hash(I + float3(1, 1, 0)), F.x), F.y),
						lerp(lerp(Hash(I + float3(0, 0, 1)), Hash(I + float3(1, 0, 1)), F.x), lerp(Hash(I + float3(0, 1, 1)), Hash(I + float3(1, 1, 1)), F.x), F.y), F.z);
				}
			};
			FBarkNoise B;
			float3 P = Local * 0.01 + frac(Rand * 7.31) * 40.0;
			// Plates stretched along the grain (up the trunk, out along a root): the fissures follow it.
			float3 A = normalize(lerp(float3(0, 0, 1), Grain.rgb * 2.0 - 1.0, UsesGrain) + float3(0, 0, 1e-4));
			float Along = dot(P, A);
			float3 Q = P * 7.5 - A * (Along * 6.2);
			Q += (B.Noise(P * 1.7) - 0.5) * 1.4;
			float Plate = abs(B.Noise(Q) * 2.0 - 1.0);
			float Fine = abs(B.Noise(Q * 2.5 + 17.0) * 2.0 - 1.0);
			float Cross = B.Noise(P * 3.0 + A * (Along * 13.0) + 5.0);
			float H = smoothstep(0.02, 0.32, Plate) * 0.72 + smoothstep(0.0, 0.5, Fine) * 0.2 + Cross * 0.08;
			// Fine relief fades with range so far trunks do not shimmer.
			float Near = saturate(1.0 - (Dist - 1200.0) / 5000.0);
			float4 Paint = Texture2DSample(Tex, TexSampler, UV);
			// Roots wear the painting's local average colour (16 samples around the trunk-foot patch;
			// runtime textures may lack the small mips that would give it directly).
			if (UsesGrain * (1.0 - GrainRoot) > 0.5)
			{
				float4 Sum = 0;
				for (int SY = 0; SY < 4; ++SY)
					for (int SX = 0; SX < 4; ++SX)
						Sum += Tex.SampleLevel(TexSampler, UV + ((float2(SX, SY) + 0.5) / 4.0 - 0.5) * 0.25, 0.0);
				Paint = Sum / 16.0 * 0.95;
			}
			float Variant = lerp(0.86, 1.1, frac(Rand * 5.37));
			float3 Color = Paint.rgb * Variant * lerp(lerp(lerp(0.66, 0.42, Near), 0.88, KeepPaint), 1.08, H);
			// Painted-colour barks (rust pine) keep their hue instead of turning brown in the cracks.
			float Luma = dot(Color, float3(0.3, 0.59, 0.11));
			Color = max(Luma + (Color - Luma) * (1.0 + 0.35 * KeepPaint), 0.0);
			// A little moss in the deepest cracks near the ground.
			float Moss = saturate(1.0 - Local.z / 140.0) * smoothstep(0.55, 0.8, B.Noise(P * 5.0)) * (1.0 - H) * 0.6;
			Color = lerp(Color, float3(0.10, 0.13, 0.05) * Variant, Moss);
			// Bump from the relief (screen-space surface gradient, ~2 cm deep).
			float3 N = normalize(VertexNormal);
			float3 Dx = ddx(WorldPos), Dy = ddy(WorldPos);
			float Hx = ddx(H), Hy = ddy(H);
			float3 R1 = cross(Dy, N), R2 = cross(N, Dx);
			float Det = dot(Dx, R1);
			float3 Grad = sign(Det) * (Hx * R1 + Hy * R2);
			Normal = normalize(abs(Det) * N - Grad * 2.2 * Near);
			Ambient = Color * 0.08;
			// Dry bark: almost no sheen, or the sky-facing tops of the roots glare pale.
			Rough = lerp(1.0, 0.85, H);
			Spec = 0.12 * H;
			return Color;
		)");
		for (const auto& Pair : {TPair<FName, UMaterialExpression*>(TEXT("Tex"), Texture), {TEXT("UV"), UV}, {TEXT("Grain"), Grain}, {TEXT("UsesGrain"), UsesGrain}, {TEXT("KeepPaint"), KeepPaint}, {TEXT("Local"), Local},
			{TEXT("WorldPos"), World}, {TEXT("VertexNormal"), Normal}, {TEXT("Rand"), PerTree}, {TEXT("Dist"), Distance}})
		{
			auto& Pin = Bark->Inputs.AddDefaulted_GetRef();
			Pin.InputName = Pair.Key;
			Pin.Input.Connect(0, Pair.Value);
		}
		// The vertex colour's alpha (output 4): 0 on roots.
		auto& RootPin = Bark->Inputs.AddDefaulted_GetRef();
		RootPin.InputName = TEXT("GrainRoot");
		RootPin.Input.Connect(4, Grain);
		Bark->RebuildOutputs();
		for (auto* Expression : TArray<UMaterialExpression*>{Texture, UV, Grain, UsesGrain, KeepPaint, Local, World, Normal, PerTree, Distance, Bark})
			Editor->ExpressionCollection.AddExpression(Expression);
		Editor->BaseColor.Connect(0, Bark);
		Editor->Normal.Connect(1, Bark);
		Editor->EmissiveColor.Connect(2, Bark);
		Editor->Roughness.Connect(3, Bark);
		Editor->Specular.Connect(4, Bark);
		Material->PostEditChange();
		return Material;
	}
#endif

	/** The bark material wearing a stock trunk material's painting, or null when it has none. */
	UMaterialInterface* GetBarkMaterial(UMaterialInterface* StockBark, bool bGrain, bool bKeepPaint = false)
	{
		UTexture* Painting = nullptr;
		if (!StockBark || !StockBark->GetTextureParameterValue(FMaterialParameterInfo(TEXT("ACETexture")), Painting) || !Painting)
			return nullptr;
		UMaterialInterface* Base = ACEOutdoorBroadleaf::BarkMaterialParent();
		if (!Base) return nullptr;
		static TMap<TPair<TObjectKey<UTexture>, int32>, TWeakObjectPtr<UMaterialInstanceDynamic>> Instances;
		const TPair<TObjectKey<UTexture>, int32> Key(Painting, int32(bGrain) | int32(bKeepPaint) << 1);
		if (auto* Existing = Instances.FindRef(Key).Get()) return Existing;
		auto* Instance = UMaterialInstanceDynamic::Create(Base, GetTransientPackage());
		Instances.Add(Key, Instance);
		Instance->SetTextureParameterValue(BarkTextureParameter, Painting);
		Instance->SetScalarParameterValue(BarkGrainParameter, bGrain ? 1.f : 0.f);
		Instance->SetScalarParameterValue(BarkKeepPaintParameter, bKeepPaint ? 1.f : 0.f);
		return Instance;
	}
	const FBroadleafKind* FindKind(uint32 Setup)
	{
		for (const FBroadleafKind& Kind : Kinds)
			if (Kind.Setup == Setup) return &Kind;
		return nullptr;
	}
	constexpr int32 CardsPerClump = 56;

	struct FTreeMesh
	{
		struct FVertex
		{
			FVector3f Position;
			FVector3f Normal;
			FVector2f UV;
			FVector4f Color;
		};
		// One list of triangles per material slot.
		TMap<int32, TArray<FVertex>> Triangles;
	};

	struct FStockLeaves
	{
		TArray<FVector> Centers;
		TArray<double> Areas;
		/** The texture area each stock leaf triangle used, so cards reuse the painted leaves. */
		TArray<FBox2f> UVs;
		/** The stock leaf triangles themselves, kept where a clump survives. */
		TArray<FTreeMesh::FVertex> Triangles;
		int32 Slot = INDEX_NONE;
	};

	/** Copies the trunk as authored and collects where the stock leaf sheets were. */
	bool ReadStock(const UStaticMesh& Mesh, const TFunctionRef<bool(int32)>& IsLeafSlot, FTreeMesh& Out, FStockLeaves& Leaves)
	{
		const FStaticMeshRenderData* Render = Mesh.GetRenderData();
		if (!Mesh.bAllowCPUAccess || !Render || Render->LODResources.IsEmpty()) return false;
		const FStaticMeshLODResources& LOD = Render->LODResources[0];
		const auto Indices = LOD.IndexBuffer.GetArrayView();
		const uint32 VertexCount = LOD.VertexBuffers.PositionVertexBuffer.GetNumVertices();
		if (VertexCount == 0 || LOD.VertexBuffers.StaticMeshVertexBuffer.GetNumVertices() != VertexCount) return false;
		const bool bUVs = LOD.VertexBuffers.StaticMeshVertexBuffer.GetNumTexCoords() > 0;
		for (const FStaticMeshSection& Section : LOD.Sections)
		{
			const bool bLeaf = IsLeafSlot(Section.MaterialIndex);
			for (uint32 Triangle = 0; Triangle < Section.NumTriangles; ++Triangle)
			{
				FTreeMesh::FVertex Corners[3];
				for (int32 Corner = 0; Corner < 3; ++Corner)
				{
					const int32 Index = int32(Section.FirstIndex + Triangle * 3 + Corner);
					if (Index >= Indices.Num() || Indices[Index] >= VertexCount) return false;
					const uint32 Source = Indices[Index];
					Corners[Corner].Position = LOD.VertexBuffers.PositionVertexBuffer.VertexPosition(Source);
					Corners[Corner].Normal = FVector3f(LOD.VertexBuffers.StaticMeshVertexBuffer.VertexTangentZ(Source));
					Corners[Corner].UV = bUVs ? LOD.VertexBuffers.StaticMeshVertexBuffer.GetVertexUV(Source, 0) : FVector2f::ZeroVector;
					Corners[Corner].Color = FVector4f(1.f, 1.f, 1.f, 1.f);
				}
				if (!bLeaf)
				{
					Out.Triangles.FindOrAdd(Section.MaterialIndex).Append(Corners, 3);
					continue;
				}
				Leaves.Slot = Section.MaterialIndex;
				const FVector A(Corners[0].Position), B(Corners[1].Position), C(Corners[2].Position);
				const double Area = .5 * FVector::CrossProduct(B - A, C - A).Size();
				if (Area <= KINDA_SMALL_NUMBER) continue;
				Leaves.Centers.Add((A + B + C) / 3.);
				Leaves.Areas.Add(Area);
				Leaves.Triangles.Append(Corners, 3);
				FBox2f UV(ForceInit);
				for (const auto& Corner : Corners) UV += Corner.UV;
				Leaves.UVs.Add(UV);
			}
		}
		return Leaves.Slot != INDEX_NONE && Leaves.Centers.Num() > 0;
	}

	struct FClump
	{
		FVector Center = FVector::ZeroVector;
		double Radius = 0.;
		double Weight = 0.;
	};

	/** Area-weighted k-means over the stock leaf triangles, seeded far apart. */
	TArray<FClump> FindClumps(const FStockLeaves& Leaves, double Meters)
	{
		TArray<FClump> Clumps;
		// About one clump per 2.5 m of crown width, 10 to 28 clumps.
		const FBox Crown(Leaves.Centers);
		const double Width = FMath::Max(Crown.GetSize().X, Crown.GetSize().Y) / Meters;
		const int32 Wanted = FMath::Clamp(FMath::RoundToInt(FMath::Square(Width / 2.5) * .9), 10, 28);
		const int32 Count = FMath::Min(Wanted, Leaves.Centers.Num());
		Clumps.AddDefaulted(Count);
		Clumps[0].Center = Leaves.Centers[0];
		for (int32 Clump = 1; Clump < Count; ++Clump)
		{
			int32 Far = 0;
			double FarDistance = -1.;
			for (int32 Leaf = 0; Leaf < Leaves.Centers.Num(); ++Leaf)
			{
				double Nearest = TNumericLimits<double>::Max();
				for (int32 Existing = 0; Existing < Clump; ++Existing)
					Nearest = FMath::Min(Nearest, FVector::DistSquared(Leaves.Centers[Leaf], Clumps[Existing].Center));
				if (Nearest > FarDistance) { FarDistance = Nearest; Far = Leaf; }
			}
			Clumps[Clump].Center = Leaves.Centers[Far];
		}
		TArray<int32> Owner;
		Owner.Init(0, Leaves.Centers.Num());
		for (int32 Pass = 0; Pass < 8; ++Pass)
		{
			for (int32 Leaf = 0; Leaf < Leaves.Centers.Num(); ++Leaf)
			{
				double Best = TNumericLimits<double>::Max();
				for (int32 Clump = 0; Clump < Count; ++Clump)
				{
					const double Distance = FVector::DistSquared(Leaves.Centers[Leaf], Clumps[Clump].Center);
					if (Distance < Best) { Best = Distance; Owner[Leaf] = Clump; }
				}
			}
			TArray<FVector> Sum;
			TArray<double> Weight;
			Sum.Init(FVector::ZeroVector, Count);
			Weight.Init(0., Count);
			for (int32 Leaf = 0; Leaf < Leaves.Centers.Num(); ++Leaf)
			{
				Sum[Owner[Leaf]] += Leaves.Centers[Leaf] * Leaves.Areas[Leaf];
				Weight[Owner[Leaf]] += Leaves.Areas[Leaf];
			}
			for (int32 Clump = 0; Clump < Count; ++Clump)
				if (Weight[Clump] > 0.)
				{
					Clumps[Clump].Center = Sum[Clump] / Weight[Clump];
					Clumps[Clump].Weight = Weight[Clump];
				}
		}
		TArray<double> Spread;
		Spread.Init(0., Count);
		for (int32 Leaf = 0; Leaf < Leaves.Centers.Num(); ++Leaf)
			Spread[Owner[Leaf]] += Leaves.Areas[Leaf] * FVector::DistSquared(Leaves.Centers[Leaf], Clumps[Owner[Leaf]].Center);
		for (int32 Clump = 0; Clump < Count; ++Clump)
		{
			const double Rms = Clumps[Clump].Weight > 0. ? FMath::Sqrt(Spread[Clump] / Clumps[Clump].Weight) : 0.;
			Clumps[Clump].Radius = FMath::Clamp(Rms * 1.15, .9 * Meters, 3. * Meters);
		}
		// Tiny clumps come from stray sheet corners and read as floating tufts.
		double Total = 0.;
		for (const FClump& Clump : Clumps) Total += Clump.Weight;
		Clumps.RemoveAll([Total](const FClump& Clump) { return Clump.Weight <= .025 * Total; });
		// A clump that touches no other clump hangs in the air beside the crown.
		if (Clumps.Num() > 2)
		{
			TArray<FClump> Joined;
			for (int32 Index = 0; Index < Clumps.Num(); ++Index)
			{
				bool bTouches = false;
				for (int32 Other = 0; Other < Clumps.Num() && !bTouches; ++Other)
					bTouches = Other != Index && FVector::Dist(Clumps[Index].Center, Clumps[Other].Center) <=
						1.6 * (Clumps[Index].Radius + Clumps[Other].Radius);
				if (bTouches) Joined.Add(Clumps[Index]);
			}
			if (Joined.Num() >= 2) Clumps = MoveTemp(Joined);
		}
		return Clumps;
	}

	/** Covers each clump with leaf cards lying on its surface, lit as one rounded mass. */
	void AddCanopy(const FStockLeaves& Leaves, const TArray<FClump>& Clumps, double Meters, bool bBackFaces,
		uint32 SetupId, FTreeMesh& Out)
	{
		FVector Crown = FVector::ZeroVector;
		double Total = 0.;
		for (const FClump& Clump : Clumps)
		{
			Crown += Clump.Center * Clump.Weight;
			Total += Clump.Weight;
		}
		Crown /= FMath::Max(Total, KINDA_SMALL_NUMBER);
		double Top = -TNumericLimits<double>::Max(), Bottom = TNumericLimits<double>::Max();
		for (const FClump& Clump : Clumps)
		{
			Top = FMath::Max(Top, Clump.Center.Z + Clump.Radius);
			Bottom = FMath::Min(Bottom, Clump.Center.Z - Clump.Radius);
		}
		TArray<FTreeMesh::FVertex>& Cards = Out.Triangles.FindOrAdd(Leaves.Slot);
		FRandomStream Random(int32(SetupId * 2654435761u));
		for (const FClump& Clump : Clumps)
		{
			const FVector Outward = (Clump.Center - Crown).GetSafeNormal();
			// Bigger clumps get more and larger cards so every crown is equally full.
			const double Size = Clump.Radius / (1.5 * Meters);
			const int32 Count = FMath::Clamp(FMath::RoundToInt(CardsPerClump * Size * Size), 36, 170);
			for (int32 Card = 0; Card < Count; ++Card)
			{
				// Favour the outside of the crown, where leaves catch the light.
				FVector Direction = Random.GetUnitVector();
				if (FVector::DotProduct(Direction, Outward) < -.3) Direction = Random.GetUnitVector();
				const FVector Center = Clump.Center + Direction * (Clump.Radius * Random.FRandRange(.55f, 1.f));
				// Cards lie roughly tangent to the clump with some tilt.
				const FVector Facing = (Direction + Random.GetUnitVector() * .45).GetSafeNormal();
				FVector Side = FVector::CrossProduct(Facing, FVector::UpVector);
				if (Side.SizeSquared() < 1.e-4) Side = FVector::CrossProduct(Facing, FVector::ForwardVector);
				Side.Normalize();
				const FVector Lift = FVector::CrossProduct(Side, Facing);
				const double Spin = Random.FRandRange(0.f, float(UE_TWO_PI));
				const FVector U = Side * FMath::Cos(Spin) + Lift * FMath::Sin(Spin);
				const FVector V = FVector::CrossProduct(Facing, U);
				const double Half = .5 * Meters * Random.FRandRange(.48f, .74f) * FMath::Clamp(Size, 1., 1.6);
				// A card shows a leafy part of the stock painting, at most one texture repeat.
				const FBox2f Source = Leaves.UVs[Random.RandHelper(Leaves.UVs.Num())];
				FVector2f UVMin = Source.Min, UVSize = FVector2f::Min(Source.GetSize(), FVector2f(1.f, 1.f));
				UVMin += UVSize * .15f;
				UVSize *= .7f;
				const bool bFlip = Random.FRand() < .5f;
				const FVector Corners[4] = {Center - U * Half - V * Half, Center + U * Half - V * Half,
					Center + U * Half + V * Half, Center - U * Half + V * Half};
				const FVector2f Texture[4] = {{0.f, 1.f}, {1.f, 1.f}, {1.f, 0.f}, {0.f, 0.f}};
				FTreeMesh::FVertex Quad[4];
				for (int32 Corner = 0; Corner < 4; ++Corner)
				{
					const FVector P = Corners[Corner];
					// Puffy normals: mostly the clump's own roundness, partly the whole crown's.
					const FVector Normal = (.6 * (P - Clump.Center).GetSafeNormal() + .4 * (P - Crown).GetSafeNormal()
						+ FVector(0., 0., .15)).GetSafeNormal();
					FVector2f UV = Texture[Corner];
					if (bFlip) UV.X = 1.f - UV.X;
					// Darker deep inside the crown and underneath, lighter on top.
					const double Depth = FMath::Clamp((P - Clump.Center).Size() / Clump.Radius, 0., 1.);
					const double Height = FMath::Clamp((P.Z - Bottom) / FMath::Max(Top - Bottom, 1.), 0., 1.);
					const float Shade = float(FMath::Lerp(.55, 1., Depth) * FMath::Lerp(.78, 1.08, Height));
					Quad[Corner] = {FVector3f(P), FVector3f(Normal), UVMin + UV * UVSize, FVector4f(Shade, Shade, Shade, 1.f)};
				}
				Cards.Append({Quad[0], Quad[1], Quad[2], Quad[0], Quad[2], Quad[3]});
				if (bBackFaces) Cards.Append({Quad[0], Quad[2], Quad[1], Quad[0], Quad[3], Quad[2]});
			}
		}
	}

	/**
	 * The grain direction for the bark material, in the vertex colour (local space, 0..1 per axis).
	 * The mesh build stores colours as sRGB, so the value is pre-linearised to arrive unchanged.
	 */
	FVector4f EncodeGrain(const FVector3f& Axis, bool bRoot = false)
	{
		const FVector3f D = Axis.GetSafeNormal() * .5f + FVector3f(.5f);
		const FLinearColor Linear(FColor(uint8(D.X * 255.f + .5f), uint8(D.Y * 255.f + .5f), uint8(D.Z * 255.f + .5f)));
		// Alpha 0 marks a root: it wears the painting's average colour, matching the trunk wherever its UVs land.
		return FVector4f(Linear.R, Linear.G, Linear.B, bRoot ? 0.f : 1.f);
	}

	/** +1 or -1: how the stock mesh winds its front faces, measured against its own normals. */
	float FrontWinding(const TArray<FTreeMesh::FVertex>& Triangles)
	{
		double Sum = 0.;
		for (int32 Index = 0; Index + 2 < Triangles.Num(); Index += 3)
		{
			const FVector3f& A = Triangles[Index].Position;
			const FVector3f Cross = FVector3f::CrossProduct(Triangles[Index + 2].Position - A, Triangles[Index + 1].Position - A);
			Sum += FVector3f::DotProduct(Cross, Triangles[Index].Normal + Triangles[Index + 1].Normal + Triangles[Index + 2].Normal);
		}
		return Sum >= 0. ? 1.f : -1.f;
	}

	/**
	 * Rounds the stock trunk and limbs: welds the corners, smooths the normals and splits
	 * each triangle onto a curved (PN) patch, so a four- or six-sided prism reads as a round bole.
	 */
	void RoundBark(TArray<FTreeMesh::FVertex>& Triangles, int32 Levels)
	{
		struct FCorner { int32 Id; FVector3f Normal; FVector2f UV; };
		TArray<FVector3f> Positions;
		TMap<FIntVector, int32> Welded;
		TArray<FCorner> Corners;
		Corners.Reserve(Triangles.Num());
		for (const FTreeMesh::FVertex& Vertex : Triangles)
		{
			const FIntVector Key(FMath::RoundToInt(Vertex.Position.X * 2.f), FMath::RoundToInt(Vertex.Position.Y * 2.f),
				FMath::RoundToInt(Vertex.Position.Z * 2.f));
			const int32* Found = Welded.Find(Key);
			const int32 Id = Found ? *Found : Welded.Add(Key, Positions.Add(Vertex.Position));
			Corners.Add({Id, FVector3f::ZeroVector, Vertex.UV});
		}
		// Corner-angle weighted average of the faces meeting at each point; a face far from
		// that average (a cut end) keeps its own normal.
		const int32 Faces = Corners.Num() / 3;
		TArray<FVector3f> FaceNormals;
		FaceNormals.SetNumZeroed(Faces);
		TArray<FVector3f> Sums;
		Sums.SetNumZeroed(Positions.Num());
		for (int32 Face = 0; Face < Faces; ++Face)
		{
			const FVector3f P[3] = {Positions[Corners[Face * 3].Id], Positions[Corners[Face * 3 + 1].Id], Positions[Corners[Face * 3 + 2].Id]};
			FaceNormals[Face] = FVector3f::CrossProduct(P[2] - P[0], P[1] - P[0]).GetSafeNormal();
			// Keep the side the stock normals face.
			if (FVector3f::DotProduct(FaceNormals[Face], Triangles[Face * 3].Normal + Triangles[Face * 3 + 1].Normal + Triangles[Face * 3 + 2].Normal) < 0.f)
				FaceNormals[Face] = -FaceNormals[Face];
			for (int32 Corner = 0; Corner < 3; ++Corner)
			{
				const FVector3f A = (P[(Corner + 1) % 3] - P[Corner]).GetSafeNormal(), B = (P[(Corner + 2) % 3] - P[Corner]).GetSafeNormal();
				Sums[Corners[Face * 3 + Corner].Id] += FaceNormals[Face] * FMath::Acos(FMath::Clamp(FVector3f::DotProduct(A, B), -1.f, 1.f));
			}
		}
		for (int32 Index = 0; Index < Corners.Num(); ++Index)
		{
			const FVector3f Smooth = Sums[Corners[Index].Id].GetSafeNormal();
			const FVector3f& Flat = FaceNormals[Index / 3];
			Corners[Index].Normal = FVector3f::DotProduct(Smooth, Flat) > .26f ? Smooth : Flat;
		}
		const auto EdgeKey = [](int32 A, int32 B) { return (uint64(FMath::Min(A, B)) << 32) | uint32(FMath::Max(A, B)); };
		for (int32 Level = 0; Level < Levels; ++Level)
		{
			// Point on the cubic edge curve both faces share; an edge whose faces disagree (a hard edge) stays straight.
			const auto Bulge = [&](const FCorner& A, const FCorner& B)
			{
				const FVector3f PA = Positions[A.Id], PB = Positions[B.Id], D = PB - PA;
				return (PA + PB) * .5f - (A.Normal * FVector3f::DotProduct(D, A.Normal) - B.Normal * FVector3f::DotProduct(D, B.Normal)) * .125f;
			};
			struct FEdge { FVector3f Point; bool bHard = false; int32 Id = INDEX_NONE; };
			TMap<uint64, FEdge> Edges;
			Edges.Reserve(Corners.Num());
			for (int32 Index = 0; Index < Corners.Num(); ++Index)
			{
				const FCorner& A = Corners[Index];
				const FCorner& B = Corners[Index / 3 * 3 + (Index + 1) % 3];
				const FVector3f Point = Bulge(A, B);
				if (FEdge* Edge = Edges.Find(EdgeKey(A.Id, B.Id)))
					Edge->bHard |= FVector3f::DistSquared(Edge->Point, Point) > .01f;
				else
					Edges.Add(EdgeKey(A.Id, B.Id), {Point});
			}
			TArray<FCorner> Next;
			Next.Reserve(Corners.Num() * 4);
			for (int32 Face = 0; Face * 3 < Corners.Num(); ++Face)
			{
				FCorner Mid[3];
				for (int32 Corner = 0; Corner < 3; ++Corner)
				{
					const FCorner& A = Corners[Face * 3 + Corner];
					const FCorner& B = Corners[Face * 3 + (Corner + 1) % 3];
					FEdge& Edge = Edges[EdgeKey(A.Id, B.Id)];
					if (Edge.Id == INDEX_NONE)
						Edge.Id = Positions.Add(Edge.bHard ? (Positions[A.Id] + Positions[B.Id]) * .5f : Edge.Point);
					// Quadratic normal along the edge, so the bulge shades round as well.
					const FVector3f D = Positions[B.Id] - Positions[A.Id];
					const float V = 2.f * FVector3f::DotProduct(D, A.Normal + B.Normal) / FMath::Max(D.SizeSquared(), 1.e-6f);
					FVector3f Normal = (A.Normal + B.Normal - D * V).GetSafeNormal();
					if (Normal.IsNearlyZero() || Edge.bHard) Normal = (A.Normal + B.Normal).GetSafeNormal();
					Mid[Corner] = {Edge.Id, Normal, (A.UV + B.UV) * .5f};
				}
				const FCorner A = Corners[Face * 3], B = Corners[Face * 3 + 1], C = Corners[Face * 3 + 2];
				Next.Append({A, Mid[0], Mid[2], Mid[0], B, Mid[1], Mid[2], Mid[1], C, Mid[0], Mid[1], Mid[2]});
			}
			Corners = MoveTemp(Next);
		}
		Triangles.Reset(Corners.Num());
		for (const FCorner& Corner : Corners)
			Triangles.Add({Positions[Corner.Id], Corner.Normal, Corner.UV, EncodeGrain(FVector3f(0.f, 0.f, 1.f))});
	}

	/**
	 * Surface roots flaring out of the trunk foot and diving into the ground, built in the
	 * trunk's own slot so they wear the same bark. Returns how many were added.
	 */
	int32 AddRoots(TArray<FTreeMesh::FVertex>& Bark, double Meters, uint32 SetupId)
	{
		// The trunk foot: bark points a hand above the ground.
		TArray<FVector2D> Foot;
		FVector2D Center = FVector2D::ZeroVector;
		for (const FTreeMesh::FVertex& Vertex : Bark)
			if (Vertex.Position.Z > .05 * Meters && Vertex.Position.Z < .6 * Meters)
			{
				Foot.Add(FVector2D(Vertex.Position.X, Vertex.Position.Y));
				Center += Foot.Last();
			}
		if (Foot.Num() < 3) return 0;
		Center /= Foot.Num();
		TArray<double> Reach;
		for (const FVector2D& Point : Foot) Reach.Add(FVector2D::Distance(Point, Center));
		Reach.Sort();
		const double Radius = FMath::Clamp(Reach[Reach.Num() / 2], .12 * Meters, 1.1 * Meters);
		// Bark texture density, so the roots' painting matches the trunk's scale.
		double UVLength = 0., Length = 0.;
		FVector2f BaseUV = Bark[0].UV;
		double BaseDistance = TNumericLimits<double>::Max();
		for (int32 Index = 0; Index + 2 < Bark.Num(); Index += 3)
			for (int32 Corner = 0; Corner < 3; ++Corner)
			{
				const auto& A = Bark[Index + Corner];
				const auto& B = Bark[Index + (Corner + 1) % 3];
				UVLength += FVector2f::Distance(A.UV, B.UV);
				Length += FVector3f::Distance(A.Position, B.Position);
				const double Distance = FMath::Abs(A.Position.Z - .3 * Meters);
				if (Distance < BaseDistance) { BaseDistance = Distance; BaseUV = A.UV; }
			}
		const float UVPerUnit = Length > 0. ? float(UVLength / Length) : 0.f;
		const float Winding = FrontWinding(Bark);
		FRandomStream Random(int32(SetupId * 2654435761u));
		const int32 Count = 5 + Random.RandRange(0, 2);
		constexpr int32 Rings = 10, Sides = 8;
		const FVector3f Up(0.f, 0.f, 1.f);
		const double Start = Random.FRandRange(0., 2. * PI);
		for (int32 Root = 0; Root < Count; ++Root)
		{
			const double Angle = Start + 2. * PI * (Root + Random.FRandRange(-.25, .25)) / Count;
			const FVector3f Out(float(FMath::Cos(Angle)), float(FMath::Sin(Angle)), 0.f);
			const FVector3f Side = FVector3f::CrossProduct(Up, Out);
			const float R = float(Radius), Scale = Random.FRandRange(.75f, 1.15f), Bend = Random.FRandRange(-.35f, .35f);
			const FVector3f Base(float(Center.X), float(Center.Y), 0.f);
			// A buttress leaving the trunk high and broad, flattening as it runs out and under the turf.
			const FVector3f Points[4] = {
				Base + Out * (.45f * R) + Up * (.95f * R * Scale),
				Base + Out * (1.f * R) + Up * (.5f * R * Scale),
				Base + Out * (1.6f * R * Scale) + Side * (Bend * R) + Up * (.26f * R),
				Base + Out * (2.3f * R * Scale) + Side * (Bend * 1.6f * R) - Up * (.2f * R)};
			const auto Curve = [&](float T)
			{
				const float S = 1.f - T;
				return Points[0] * (S * S * S) + Points[1] * (3.f * S * S * T) + Points[2] * (3.f * S * T * T) + Points[3] * (T * T * T);
			};
			TArray<FTreeMesh::FVertex> Ring[Rings + 1];
			float Along = 0.f;
			FVector3f Last = Curve(0.f);
			for (int32 Step = 0; Step <= Rings; ++Step)
			{
				const float T = float(Step) / Rings;
				const FVector3f At = Curve(T);
				Along += FVector3f::Distance(At, Last);
				Last = At;
				const FVector3f Tangent = (Curve(FMath::Min(T + .02f, 1.f)) - Curve(FMath::Max(T - .02f, 0.f))).GetSafeNormal();
				const FVector3f Across = FVector3f::CrossProduct(Up, Tangent).GetSafeNormal();
				const FVector3f Over = FVector3f::CrossProduct(Tangent, Across);
				// Thick and tall where it leaves the trunk (a buttress), thin and round at the tip.
				const float Thick = R * Scale * (.09f + .36f * FMath::Pow(1.f - T, 1.1f));
				const float Tall = FMath::Lerp(1.3f, .9f, T);
				for (int32 Around = 0; Around <= Sides; ++Around)
				{
					const float Theta = 2.f * PI * Around / Sides;
					const float C = FMath::Cos(Theta), S = FMath::Sin(Theta);
					const FVector3f Offset = Across * (C * Thick) + Over * (S * Thick * Tall);
					const FVector3f Normal = (Across * C + Over * (S / Tall)).GetSafeNormal();
					// Stay near the trunk foot's patch of the painting so the root wears the trunk's colour;
					// the bark material's fissures give it the grain.
					const FVector2f UV = BaseUV + FVector2f(float(Around) / Sides * 2.f * PI * Thick, Along) * (UVPerUnit * .2f);
					Ring[Step].Add({At + Offset, Normal, UV, EncodeGrain(Tangent, true)});
				}
			}
			for (int32 Step = 0; Step < Rings; ++Step)
				for (int32 Around = 0; Around < Sides; ++Around)
				{
					const FTreeMesh::FVertex Quad[4] = {Ring[Step][Around], Ring[Step][Around + 1], Ring[Step + 1][Around + 1], Ring[Step + 1][Around]};
					// Wind like the stock faces so the single-sided bark shows from outside.
					const FVector3f Cross = FVector3f::CrossProduct(Quad[2].Position - Quad[0].Position, Quad[1].Position - Quad[0].Position);
					if (FVector3f::DotProduct(Cross, Quad[0].Normal + Quad[1].Normal + Quad[2].Normal) * Winding >= 0.f)
						Bark.Append({Quad[0], Quad[1], Quad[2], Quad[0], Quad[2], Quad[3]});
					else
						Bark.Append({Quad[0], Quad[2], Quad[1], Quad[0], Quad[3], Quad[2]});
				}
		}
		UE_LOG(LogTemp, Display, TEXT("ACE broadleaf %08X: %d roots, trunk foot radius %.0f cm at (%.0f, %.0f)"),
			SetupId, Count, Radius, Center.X, Center.Y);
		return Count;
	}

	/** Builds the static mesh from per-slot triangles (one section per slot). */
	UStaticMesh* FinishTreeMesh(UACEDatSubsystem& Dat, const FTreeMesh& Tree, const TArray<FStaticMaterial>& Materials,
		uint32 SetupId, int32 LeafSlot)
	{
		FMeshDescription Desc;
		FStaticMeshAttributes Attr(Desc);
		Attr.Register();
		auto Positions = Attr.GetVertexPositions();
		auto Normals = Attr.GetVertexInstanceNormals();
		auto Colors = Attr.GetVertexInstanceColors();
		auto UVs = Attr.GetVertexInstanceUVs();
		UVs.SetNumChannels(1);
		TArray<int32> GroupSlots;
		for (const auto& Pair : Tree.Triangles)
		{
			if (!Materials.IsValidIndex(Pair.Key) || Pair.Value.Num() < 3) continue;
			const FPolygonGroupID Group = Desc.CreatePolygonGroup();
			GroupSlots.Add(Pair.Key);
			Attr.GetPolygonGroupMaterialSlotNames()[Group] = Materials[Pair.Key].MaterialSlotName;
			for (int32 Index = 0; Index + 2 < Pair.Value.Num(); Index += 3)
			{
				FVertexInstanceID Face[3];
				for (int32 Corner = 0; Corner < 3; ++Corner)
				{
					const FTreeMesh::FVertex& Vertex = Pair.Value[Index + Corner];
					const FVertexID Id = Desc.CreateVertex();
					Positions[Id] = Vertex.Position;
					Face[Corner] = Desc.CreateVertexInstance(Id);
					Normals[Face[Corner]] = Vertex.Normal;
					Colors[Face[Corner]] = Vertex.Color;
					UVs.Set(Face[Corner], 0, Vertex.UV);
				}
				Desc.CreatePolygon(Group, Face);
			}
		}
		auto* Result = NewObject<UStaticMesh>(&Dat, NAME_None, RF_Transient | RF_DuplicateTransient);
		Result->SetStaticMaterials(Materials);
		UStaticMesh::FBuildMeshDescriptionsParams Params;
		Params.bBuildSimpleCollision = false;
		Params.bFastBuild = true;
		Params.bMarkPackageDirty = false;
		Result->BuildFromMeshDescriptions({&Desc}, Params);
		FStaticMeshRenderData* Render = Result->GetRenderData();
		if (!Render || Render->LODResources.IsEmpty()) return nullptr;
		// Name matching put the leaves on the first stock slot. Bind each built
		// section to its polygon group's slot directly (one section per group).
		auto& Sections = Render->LODResources[0].Sections;
		if (Sections.Num() == GroupSlots.Num())
		{
			for (int32 Section = 0; Section < Sections.Num(); ++Section)
			{
				Sections[Section].MaterialIndex = GroupSlots[Section];
#if WITH_EDITORONLY_DATA
				Result->GetSectionInfoMap().Set(0, Section, FMeshSectionInfo(GroupSlots[Section]));
#endif
			}
		}
		else UE_LOG(LogTemp, Warning, TEXT("ACE broadleaf %08X: %d sections for %d slot groups"), SetupId, Sections.Num(), GroupSlots.Num());
		FString Bound;
		for (const FStaticMeshSection& Section : Sections) Bound += FString::Printf(TEXT(" %d"), Section.MaterialIndex);
		UE_LOG(LogTemp, Display, TEXT("ACE broadleaf %08X: section slots%s (leaves on %d)"), SetupId, *Bound, LeafSlot);
		return Result;
	}

	UStaticMesh* BuildTreeMesh(UACEDatSubsystem& Dat, const UStaticMesh& Source, const UStaticMesh& Stock,
		const TFunctionRef<bool(int32)>& IsLeafSlot, bool bBackFaces, float WorldScale, uint32 SetupId)
	{
		FTreeMesh Tree;
		FStockLeaves Leaves;
		if (!ReadStock(Source, IsLeafSlot, Tree, Leaves)) return nullptr;
		const double Meters = FMath::Max(WorldScale, 1.e-3f);
		// Everything read so far is bark: round it, and grow roots from the main trunk slot.
		int32 TrunkSlot = INDEX_NONE, BarkBefore = 0, BarkAfter = 0;
		for (auto& Pair : Tree.Triangles)
		{
			if (TrunkSlot == INDEX_NONE || Pair.Value.Num() > Tree.Triangles[TrunkSlot].Num()) TrunkSlot = Pair.Key;
			BarkBefore += Pair.Value.Num() / 3;
			RoundBark(Pair.Value, Pair.Value.Num() / 3 <= 160 ? 3 : 2);
			BarkAfter += Pair.Value.Num() / 3;
		}
		if (TrunkSlot != INDEX_NONE) AddRoots(Tree.Triangles[TrunkSlot], Meters, SetupId);
		UE_LOG(LogTemp, Display, TEXT("ACE broadleaf %08X: bark %d -> %d triangles (rounded)"), SetupId, BarkBefore, BarkAfter);
		// Every leaf (stock sheets and new cards) moves to an added slot drawn
		// with the tinted foliage material.
		TArray<FStaticMaterial> Materials = Stock.GetStaticMaterials();
		Leaves.Slot = Materials.Add(FStaticMaterial(nullptr, TEXT("RefinedLeaves")));
		// Fast runtime builds skip the editor's UV-density pass; cooked builds ensure without this.
		Materials.Last().UVChannelData.bInitialized = true;
		// Sections bind to slots by name, and runtime stock meshes leave their slot
		// names blank; give every slot its own name so leaves land on the leaf slot.
		for (int32 Slot = 0; Slot < Materials.Num(); ++Slot)
			Materials[Slot].MaterialSlotName = Materials[Slot].ImportedMaterialSlotName = FName(TEXT("BroadleafSlot"), Slot + 1);
		const TArray<FClump> Clumps = FindClumps(Leaves, Meters);
		if (Clumps.IsEmpty()) return nullptr;
		// The stock sheets stay as the crown's core and keep it joined to the
		// limbs, except stray pieces away from every clump, which would float.
		TArray<FTreeMesh::FVertex>& Sheets = Tree.Triangles.FindOrAdd(Leaves.Slot);
		for (int32 Leaf = 0; Leaf < Leaves.Centers.Num(); ++Leaf)
		{
			bool bInside = false;
			for (const FClump& Clump : Clumps)
				bInside |= FVector::DistSquared(Leaves.Centers[Leaf], Clump.Center) <= FMath::Square(1.05 * Clump.Radius);
			if (!bInside) continue;
			for (int32 Corner = 0; Corner < 3; ++Corner)
			{
				FTreeMesh::FVertex Vertex = Leaves.Triangles[Leaf * 3 + Corner];
				Vertex.Color = FVector4f(.8f, .8f, .8f, 1.f);
				// Big stock sheets poked flat points out of the round crown: a corner outside every clump is
				// tucked back near the closest one. Corners inside some clump stay, so the sheets still join the clumps.
				const FVector Corner3 = FVector(Vertex.Position);
				const FClump* Closest = nullptr;
				double Outside = TNumericLimits<double>::Max();
				for (const FClump& Clump : Clumps)
				{
					const double Reach = FVector::Dist(Corner3, Clump.Center) / FMath::Max(Clump.Radius, 1.e-3);
					if (Reach < Outside) { Outside = Reach; Closest = &Clump; }
				}
				constexpr double Tuck = 1.15;
				if (Closest && Outside > Tuck)
					Vertex.Position = FVector3f(Closest->Center + (Corner3 - Closest->Center).GetSafeNormal() * (Tuck * Closest->Radius));
				Sheets.Add(Vertex);
			}
		}
		AddCanopy(Leaves, Clumps, Meters, bBackFaces, SetupId, Tree);

		return FinishTreeMesh(Dat, Tree, Materials, SetupId, Leaves.Slot);
	}
	/** Conifers: the stock tree with its trunk rounded and rooted; needles stay as authored. */
	UStaticMesh* BuildBarkMesh(UACEDatSubsystem& Dat, const UStaticMesh& Source, const UStaticMesh& Stock,
		const TFunctionRef<bool(int32)>& IsFoliageSlot, float WorldScale, uint32 SetupId)
	{
		FTreeMesh Tree;
		FStockLeaves Needles;
		if (!ReadStock(Source, IsFoliageSlot, Tree, Needles)) return nullptr;
		const double Meters = FMath::Max(WorldScale, 1.e-3f);
		int32 TrunkSlot = INDEX_NONE, BarkBefore = 0, BarkAfter = 0;
		for (auto& Pair : Tree.Triangles)
		{
			if (IsFoliageSlot(Pair.Key)) continue;
			if (TrunkSlot == INDEX_NONE || Pair.Value.Num() > Tree.Triangles[TrunkSlot].Num()) TrunkSlot = Pair.Key;
			BarkBefore += Pair.Value.Num() / 3;
			RoundBark(Pair.Value, Pair.Value.Num() / 3 <= 160 ? 3 : 2);
			BarkAfter += Pair.Value.Num() / 3;
		}
		if (TrunkSlot == INDEX_NONE) return nullptr;
		AddRoots(Tree.Triangles[TrunkSlot], Meters, SetupId);
		// The needles go back exactly as authored (every needle slot shares one material).
		Tree.Triangles.FindOrAdd(Needles.Slot).Append(Needles.Triangles);
		UE_LOG(LogTemp, Display, TEXT("ACE conifer %08X: bark %d -> %d triangles (rounded)"), SetupId, BarkBefore, BarkAfter);
		TArray<FStaticMaterial> Materials = Stock.GetStaticMaterials();
		for (int32 Slot = 0; Slot < Materials.Num(); ++Slot)
			Materials[Slot].MaterialSlotName = Materials[Slot].ImportedMaterialSlotName = FName(TEXT("BroadleafSlot"), Slot + 1);
		return FinishTreeMesh(Dat, Tree, Materials, SetupId, INDEX_NONE);
	}

	bool IsBarkTree(uint32 Setup) { return ACEOutdoorStudy::ConiferProfile(Setup) != nullptr; }
	bool IsFoliageMaterial(const UMaterialInterface* Material) { return !Material || Material->GetBlendMode() != BLEND_Opaque; }
}

#if !WITH_EDITORONLY_DATA
namespace
{
	UMaterialInterface* CookedOutdoorParent(const TCHAR* Name)
	{
		const FString Path = FString::Printf(TEXT("/Game/ACE/RuntimeMaterials/%s.%s"), Name, Name);
		UMaterialInterface* Material = LoadObject<UMaterialInterface>(nullptr, *Path);
		if (!Material) UE_LOG(LogTemp, Error, TEXT("ACE: missing cooked material %s; run ACEPrepareRuntimeMaterials and recook"), *Path);
		return Material;
	}
}
#endif

UMaterialInterface* ACEOutdoorBroadleaf::LeafMaterialParent()
{
	static TWeakObjectPtr<UMaterialInterface> Base;
	if (!Base.IsValid())
#if WITH_EDITORONLY_DATA
		Base = MakeLeafMaterial();
#else
		Base = CookedOutdoorParent(TEXT("M_ACEOutdoorBroadleaf_v4"));
#endif
	return Base.Get();
}

UMaterialInterface* ACEOutdoorBroadleaf::BarkMaterialParent()
{
	static TWeakObjectPtr<UMaterialInterface> Base;
	if (!Base.IsValid())
#if WITH_EDITORONLY_DATA
		Base = MakeBarkMaterial();
#else
		Base = CookedOutdoorParent(TEXT("M_ACEOutdoorBark_v1"));
#endif
	return Base.Get();
}

bool ACEOutdoorBroadleaf::IsEnabled()
{
	return ACERuntimeOptions::CustomVisualsActive() &&
		(ACERuntimeOptions::EnhancedMatchingAssets() || ACEOutdoorStudy::IsTreeRefinement());
}

bool ACEOutdoorBroadleaf::IsBroadleaf(uint32 SetupId)
{
	return FindKind(SetupId) != nullptr || IsBarkTree(SetupId);
}

void ACEOutdoorBroadleaf::RefineLiveTree(UACEDatSubsystem& Dat, AActor& Tree, uint32 SetupId)
{
	const FBroadleafKind* Kind = FindKind(SetupId);
	if (!IsEnabled()) return;
	if (!Kind)
	{
		// Pines: opaque trunk materials take the bark; needles stay stock.
		if (!IsBarkTree(SetupId)) return;
		TInlineComponentArray<UMeshComponent*> Parts(&Tree);
		for (UMeshComponent* Part : Parts)
			for (int32 Slot = 0; Slot < Part->GetNumMaterials(); ++Slot)
				if (UMaterialInterface* Stock = Part->GetMaterial(Slot); Stock && !IsFoliageMaterial(Stock))
					if (UMaterialInterface* Bark = GetBarkMaterial(Stock, false, true)) Part->SetMaterial(Slot, Bark);
		return;
	}
	// Live parts get their own material instances, so match leaves by their painting.
	TArray<UTexture*, TInlineAllocator<4>> LeafPaintings;
	for (uint32 SurfaceId : Kind->Surfaces)
		for (bool bWrap : {false, true})
		{
			UTexture* Painting = nullptr;
			if (UMaterialInterface* Stock = Dat.GetOrCreateOutdoorLitMaterial(SurfaceId, bWrap))
				if (Stock->GetTextureParameterValue(FMaterialParameterInfo(TEXT("ACETexture")), Painting) && Painting)
					LeafPaintings.AddUnique(Painting);
		}
	int32 Parts = 0, Replaced = 0;
	TInlineComponentArray<UMeshComponent*> Meshes(&Tree);
	for (UMeshComponent* Part : Meshes)
	{
		++Parts;
		for (int32 Slot = 0; Slot < Part->GetNumMaterials(); ++Slot)
		{
			UMaterialInterface* Stock = Part->GetMaterial(Slot);
			UTexture* Painting = nullptr;
			if (!Stock || !Stock->GetTextureParameterValue(FMaterialParameterInfo(TEXT("ACETexture")), Painting) || !Painting) continue;
			if (!LeafPaintings.Contains(Painting))
			{
				if (UMaterialInterface* Bark = GetBarkMaterial(Stock, false)) Part->SetMaterial(Slot, Bark);
				continue;
			}
			if (UMaterialInterface* Leaves = GetLeafMaterial(Stock, Kind->Tint, false))
			{
				Part->SetMaterial(Slot, Leaves);
				++Replaced;
			}
		}
	}
	static TSet<uint32> Reported;
	if (!Reported.Contains(SetupId))
	{
		Reported.Add(SetupId);
		UE_LOG(LogTemp, Display, TEXT("ACE broadleaf %08X: live tree, %d mesh parts, %d leaf slots refined"), SetupId, Parts, Replaced);
	}
}

UInstancedStaticMeshComponent* ACEOutdoorBroadleaf::CreateVisual(UACEDatSubsystem& Dat,
	UInstancedStaticMeshComponent& Stock, float WorldScale, uint32 SetupId, int32 PlacementId)
{
	UStaticMesh* StockMesh = Stock.GetStaticMesh();
	const FBroadleafKind* Kind = FindKind(SetupId);
	if (StockMesh && !Kind && IsBarkTree(SetupId))
	{
		const auto IsFoliageSlot = [&](int32 Slot) { return IsFoliageMaterial(Stock.GetMaterial(Slot)); };
		static TMap<TObjectKey<UStaticMesh>, TWeakObjectPtr<UStaticMesh>> BarkMeshes;
		UStaticMesh* Mesh = BarkMeshes.FindRef(StockMesh).Get();
		if (!Mesh)
		{
			auto* Source = StockMesh->bAllowCPUAccess ? StockMesh : Dat.GetOrCreateSetupStaticMesh(SetupId, WorldScale, true, PlacementId);
			Mesh = Source ? BuildBarkMesh(Dat, *Source, *StockMesh, IsFoliageSlot, WorldScale, SetupId) : nullptr;
			if (!Mesh)
			{
				FString Slots;
				for (int32 Slot = 0; Slot < Stock.GetNumMaterials(); ++Slot)
					if (const UMaterialInterface* M = Stock.GetMaterial(Slot)) Slots += FString::Printf(TEXT(" %s/%d"), *M->GetName(), int32(M->GetBlendMode()));
				UE_LOG(LogTemp, Display, TEXT("ACE conifer %08X: bark build failed (source %d, slots:%s)"), SetupId, Source != nullptr, *Slots);
				return nullptr;
			}
			BarkMeshes.Add(StockMesh, Mesh);
		}
		auto* Visual = NewObject<UInstancedStaticMeshComponent>(Stock.GetOwner(), MakeUniqueObjectName(Stock.GetOwner(),
			UInstancedStaticMeshComponent::StaticClass(), *FString::Printf(TEXT("RefinedConifer_%08X"), SetupId)));
		Visual->SetupAttachment(Stock.GetAttachParent());
		Visual->SetRelativeTransform(Stock.GetRelativeTransform());
		Visual->SetMobility(Stock.Mobility);
		Visual->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Visual->SetCanEverAffectNavigation(false);
		Visual->SetStaticMesh(Mesh);
		for (int32 Slot = 0; Slot < Stock.GetNumMaterials(); ++Slot)
		{
			UMaterialInterface* Material = Stock.GetMaterial(Slot);
			UMaterialInterface* Bark = IsFoliageSlot(Slot) ? nullptr : GetBarkMaterial(Material, true, true);
			Visual->SetMaterial(Slot, Bark ? Bark : Material);
		}
		Visual->SetVisibility(Stock.IsVisible());
		Visual->bUseAsOccluder = Stock.bUseAsOccluder;
		return Visual;
	}
	if (!StockMesh || !Kind) return nullptr;
	TArray<const UMaterialInterface*, TInlineAllocator<4>> LeafMaterials;
	for (uint32 SurfaceId : Kind->Surfaces)
		for (bool bWrap : {false, true})
			LeafMaterials.AddUnique(Dat.GetOrCreateOutdoorLitMaterial(SurfaceId, bWrap));
	const auto IsLeafSlot = [&](int32 Slot)
	{
		const UMaterialInterface* Material = Stock.GetMaterial(Slot);
		return Material && LeafMaterials.Contains(Material);
	};
	int32 LeafSlot = INDEX_NONE;
	for (int32 Slot = 0; Slot < Stock.GetNumMaterials() && LeafSlot == INDEX_NONE; ++Slot)
		if (IsLeafSlot(Slot)) LeafSlot = Slot;
	static TSet<uint32> Reported;
	const auto Report = [&](const TCHAR* What)
	{
		if (Reported.Contains(SetupId)) return;
		Reported.Add(SetupId);
		FString Slots;
		for (int32 Slot = 0; Slot < Stock.GetNumMaterials(); ++Slot)
			Slots += FString::Printf(TEXT(" %s"), Stock.GetMaterial(Slot) ? *Stock.GetMaterial(Slot)->GetName() : TEXT("none"));
		UE_LOG(LogTemp, Display, TEXT("ACE broadleaf %08X: %s (slots:%s)"), SetupId, What, *Slots);
	};
	if (LeafSlot == INDEX_NONE)
	{
		Report(TEXT("no stock leaf slot"));
		return nullptr;
	}
	static TMap<TObjectKey<UStaticMesh>, TWeakObjectPtr<UStaticMesh>> Meshes;
	UStaticMesh* Mesh = Meshes.FindRef(StockMesh).Get();
	if (!Mesh)
	{
		auto* Source = StockMesh->bAllowCPUAccess ? StockMesh : Dat.GetOrCreateSetupStaticMesh(SetupId, WorldScale, true, PlacementId);
		// The foliage material is two-sided.
		constexpr bool bBackFaces = false;
		Mesh = Source ? BuildTreeMesh(Dat, *Source, *StockMesh, IsLeafSlot, bBackFaces, WorldScale, SetupId) : nullptr;
		if (!Mesh)
		{
			Report(TEXT("canopy build failed"));
			return nullptr;
		}
		Meshes.Add(StockMesh, Mesh);
	}
	UMaterialInterface* StockLeaf = Stock.GetMaterial(LeafSlot);
	UMaterialInterface* Leaves = GetLeafMaterial(StockLeaf, Kind->Tint);
	Report(Leaves ? TEXT("refined canopy") : TEXT("refined canopy, stock leaf material (no ACETexture)"));
	const FName Name = MakeUniqueObjectName(Stock.GetOwner(), UInstancedStaticMeshComponent::StaticClass(),
		*FString::Printf(TEXT("RefinedBroadleaf_%08X"), SetupId));
	auto* Visual = NewObject<UInstancedStaticMeshComponent>(Stock.GetOwner(), Name);
	Visual->SetupAttachment(Stock.GetAttachParent());
	Visual->SetRelativeTransform(Stock.GetRelativeTransform());
	Visual->SetMobility(Stock.Mobility);
	Visual->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Visual->SetCanEverAffectNavigation(false);
	Visual->SetStaticMesh(Mesh);
	// Bark slots wear the fissured bark material over their stock painting.
	for (int32 Slot = 0; Slot < Stock.GetNumMaterials(); ++Slot)
	{
		UMaterialInterface* Material = Stock.GetMaterial(Slot);
		UMaterialInterface* Bark = IsLeafSlot(Slot) ? nullptr : GetBarkMaterial(Material, true);
		Visual->SetMaterial(Slot, Bark ? Bark : Material);
	}
	Visual->SetMaterial(Stock.GetNumMaterials(), Leaves ? Leaves : StockLeaf);
	UE_LOG(LogTemp, Display, TEXT("ACE broadleaf %08X visual: mesh slots %d, component slots %d, leaf slot %d = %s"), SetupId,
		Mesh->GetStaticMaterials().Num(), Visual->GetNumMaterials(), Stock.GetNumMaterials(),
		Visual->GetMaterial(Stock.GetNumMaterials()) ? *Visual->GetMaterial(Stock.GetNumMaterials())->GetName() : TEXT("none"));
	Visual->SetVisibility(Stock.IsVisible());
	Visual->bUseAsOccluder = Stock.bUseAsOccluder;
	return Visual;
}
