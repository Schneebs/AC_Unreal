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
#include "Materials/MaterialExpressionScalarParameter.h"
#include "Materials/MaterialExpressionTextureCoordinate.h"
#include "Materials/MaterialExpressionTextureObjectParameter.h"
#include "Materials/MaterialExpressionVectorParameter.h"
#include "Materials/MaterialExpressionVertexColor.h"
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
		auto* Material = NewObject<UMaterial>(GetTransientPackage(), TEXT("M_ACEOutdoorBroadleaf_v1"), RF_Transient);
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
		auto* Leaf = NewObject<UMaterialExpressionCustom>(Material);
		Leaf->OutputType = CMOT_Float3;
		Leaf->AdditionalOutputs.Add({TEXT("Opacity"), CMOT_Float1});
		Leaf->AdditionalOutputs.Add({TEXT("Ambient"), CMOT_Float3});
		Leaf->AdditionalOutputs.Add({TEXT("Through"), CMOT_Float3});
		Leaf->Code = TEXT(R"(
			float4 Paint = Texture2DSample(Tex, TexSampler, saturate(UV));
			Opacity = Paint.a;
			float3 Color = Paint.rgb * Tint.rgb * lerp(1.0, Depth.r, UsesDepth);
			// Live tuning (ace.Trees.*): saturation then brightness.
			Color = lerp(dot(Color, float3(0.3, 0.59, 0.11)).xxx, Color, Tune.y) * Tune.x;
			Ambient = Color * 0.20;
			Through = Color * float3(0.55, 0.62, 0.30);
			return Color;
		)");
		for (const auto& Pair : {TPair<FName, UMaterialExpression*>(TEXT("Tex"), Texture), {TEXT("Tint"), Tint},
			{TEXT("UV"), UV}, {TEXT("Depth"), Vertex}, {TEXT("Tune"), Tune},
			{TEXT("UsesDepth"), UsesDepth}})
		{
			auto& Pin = Leaf->Inputs.AddDefaulted_GetRef();
			Pin.InputName = Pair.Key;
			Pin.Input.Connect(Pair.Value == Tune || Pair.Value == Tint ? 5 : 0, Pair.Value);
		}
		Leaf->RebuildOutputs();
		for (auto* Expression : TArray<UMaterialExpression*>{Texture, Tint, Tune, UsesDepth, UV, Vertex, Leaf})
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
#if WITH_EDITORONLY_DATA
		UTexture* Painting = nullptr;
		if (!StockLeaf || !StockLeaf->GetTextureParameterValue(FMaterialParameterInfo(TEXT("ACETexture")), Painting) || !Painting)
			return nullptr;
		static TWeakObjectPtr<UMaterial> Base;
		if (!Base.IsValid()) Base = MakeLeafMaterial();
		static TMap<TPair<TObjectKey<UTexture>, uint32>, TWeakObjectPtr<UMaterialInstanceDynamic>> Instances;
		const TPair<TObjectKey<UTexture>, uint32> Key(Painting, HashCombine(GetTypeHash(Tint.ToFColor(false)), uint32(bVertexDepth)));
		if (auto* Existing = Instances.FindRef(Key).Get()) return Existing;
		auto* Instance = UMaterialInstanceDynamic::Create(Base.Get(), GetTransientPackage());
		Instances.Add(Key, Instance);
		Instance->SetTextureParameterValue(LeafTextureParameter, Painting);
		Instance->SetVectorParameterValue(LeafTintParameter, Tint);
		Instance->SetScalarParameterValue(LeafDepthParameter, bVertexDepth ? 1.f : 0.f);
		ACEOutdoorTuning::Apply(Instance);
		return Instance;
#else
		return nullptr;
#endif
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

	UStaticMesh* BuildTreeMesh(UACEDatSubsystem& Dat, const UStaticMesh& Source, const UStaticMesh& Stock,
		const TFunctionRef<bool(int32)>& IsLeafSlot, bool bBackFaces, float WorldScale, uint32 SetupId)
	{
		FTreeMesh Tree;
		FStockLeaves Leaves;
		if (!ReadStock(Source, IsLeafSlot, Tree, Leaves)) return nullptr;
		const double Meters = FMath::Max(WorldScale, 1.e-3f);
		// Every leaf (stock sheets and new cards) moves to an added slot drawn
		// with the tinted foliage material.
		TArray<FStaticMaterial> Materials = Stock.GetStaticMaterials();
		Leaves.Slot = Materials.Add(FStaticMaterial(nullptr, TEXT("RefinedLeaves")));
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
				Sheets.Add(Vertex);
			}
		}
		AddCanopy(Leaves, Clumps, Meters, bBackFaces, SetupId, Tree);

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
		UE_LOG(LogTemp, Display, TEXT("ACE broadleaf %08X: section slots%s (leaves on %d)"), SetupId, *Bound, Leaves.Slot);
		return Result;
	}
}

bool ACEOutdoorBroadleaf::IsEnabled()
{
	return WITH_EDITOR && ACERuntimeOptions::CustomVisualsActive() &&
		(ACERuntimeOptions::EnhancedMatchingAssets() || ACEOutdoorStudy::IsTreeRefinement());
}

bool ACEOutdoorBroadleaf::IsBroadleaf(uint32 SetupId)
{
	return FindKind(SetupId) != nullptr;
}

void ACEOutdoorBroadleaf::RefineLiveTree(UACEDatSubsystem& Dat, AActor& Tree, uint32 SetupId)
{
	const FBroadleafKind* Kind = FindKind(SetupId);
	if (!Kind || !IsEnabled()) return;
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
			if (!Stock || !Stock->GetTextureParameterValue(FMaterialParameterInfo(TEXT("ACETexture")), Painting) ||
				!LeafPaintings.Contains(Painting)) continue;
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
	for (int32 Slot = 0; Slot < Stock.GetNumMaterials(); ++Slot) Visual->SetMaterial(Slot, Stock.GetMaterial(Slot));
	Visual->SetMaterial(Stock.GetNumMaterials(), Leaves ? Leaves : StockLeaf);
	UE_LOG(LogTemp, Display, TEXT("ACE broadleaf %08X visual: mesh slots %d, component slots %d, leaf slot %d = %s"), SetupId,
		Mesh->GetStaticMaterials().Num(), Visual->GetNumMaterials(), Stock.GetNumMaterials(),
		Visual->GetMaterial(Stock.GetNumMaterials()) ? *Visual->GetMaterial(Stock.GetNumMaterials())->GetName() : TEXT("none"));
	Visual->SetVisibility(Stock.IsVisible());
	Visual->bUseAsOccluder = Stock.bUseAsOccluder;
	return Visual;
}
