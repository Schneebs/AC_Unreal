#include "ACEDatSubsystem.h"
#include "ACEEnvCellActor.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Distance/DistPoint3Triangle3.h"
#include "DynamicMesh/DynamicMesh3.h"
#include "DynamicMesh/DynamicMeshAttributeSet.h"
#include "Engine/GameInstance.h"
#include "Engine/StaticMesh.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "MeshDescription.h"
#include "Operations/MeshBevel.h"
#include "StaticMeshAttributes.h"
#include "StaticMeshResources.h"

using namespace UE::Geometry;

namespace
{
	bool IsTableware(uint32 SetupId)
	{
		return SetupId == 0x020001F2u || SetupId == 0x020000E6u || SetupId == 0x020000E8u;
	}

	bool UsesFurniturePaint(UACEDatSubsystem& Dat, UMaterialInterface* Material, uint32 Surface)
	{
		UTexture* Paint = nullptr;
		if (!Material || !Material->GetTextureParameterValue(TEXT("ACETexture"), Paint) || !Paint) return false;
		for (const bool bWrap : {false, true})
		{
			auto* Original = Dat.GetOrCreateStaticMeshMaterial(Surface, bWrap);
			UTexture* OriginalPaint = nullptr;
			if (Original && Original->GetTextureParameterValue(TEXT("ACETexture"), OriginalPaint) && OriginalPaint == Paint)
				return true;
		}
		return false;
	}

	bool ReadFurnitureMesh(const UStaticMesh& Stock, FDynamicMesh3& Mesh)
	{
		const FStaticMeshRenderData* Render = Stock.GetRenderData();
		if (!Stock.bAllowCPUAccess || !Render || Render->LODResources.IsEmpty()) return false;
		const FStaticMeshLODResources& LOD = Render->LODResources[0];
		const auto Indices = LOD.IndexBuffer.GetArrayView();
		// This is a synchronous bevel for small furniture. Large or incomplete meshes use the stock draw.
		constexpr int32 MaxFurnitureIndices = 4096 * 3;
		const uint32 VertexCount = FMath::Min(LOD.VertexBuffers.PositionVertexBuffer.GetNumVertices(),
			LOD.VertexBuffers.StaticMeshVertexBuffer.GetNumVertices());
		if (Indices.Num() == 0 || Indices.Num() > MaxFurnitureIndices || VertexCount == 0 ||
			LOD.VertexBuffers.StaticMeshVertexBuffer.GetNumTexCoords() < 1) return false;
		Mesh.EnableAttributes();
		Mesh.Attributes()->EnableMaterialID();
		auto* UVs = Mesh.Attributes()->PrimaryUV();
		auto* Normals = Mesh.Attributes()->PrimaryNormals();
		TMap<FVector3f, int32> Welded;
		for (const auto& Section : LOD.Sections)
		{
			const uint64 EndIndex = uint64(Section.FirstIndex) + 3ull * Section.NumTriangles;
			if (EndIndex > uint64(Indices.Num())) return false;
			const auto* Material = Stock.GetMaterial(Section.MaterialIndex);
			const bool bCanWeld = Material && Material->GetBlendMode() == BLEND_Opaque;
			for (uint32 Triangle = 0; Triangle < Section.NumTriangles; ++Triangle)
			{
				FIndex3i Vertices, TriangleUVs, TriangleNormals;
				for (int32 Corner = 0; Corner < 3; ++Corner)
				{
					const uint32 Index = Indices[Section.FirstIndex + 3 * Triangle + Corner];
					if (Index >= VertexCount) return false;
					const FVector3f P = LOD.VertexBuffers.PositionVertexBuffer.VertexPosition(Index);
					if (P.ContainsNaN()) return false;
					if (bCanWeld)
					{
						const int32* Vertex = Welded.Find(P);
						Vertices[Corner] = Vertex ? *Vertex : Welded.Add(P, Mesh.AppendVertex(FVector3d(P)));
					}
					else Vertices[Corner] = Mesh.AppendVertex(FVector3d(P));
					TriangleUVs[Corner] = UVs->AppendElement(LOD.VertexBuffers.StaticMeshVertexBuffer.GetVertexUV(Index, 0));
					TriangleNormals[Corner] = Normals->AppendElement(FVector3f(LOD.VertexBuffers.StaticMeshVertexBuffer.VertexTangentZ(Index)));
				}
				if (Vertices.A == Vertices.B || Vertices.B == Vertices.C || Vertices.C == Vertices.A) continue;
				bool bConsistent = true;
				for (int32 Corner = 0; Corner < 3; ++Corner)
				{
					const int32 A = Vertices[Corner], B = Vertices[(Corner + 1) % 3];
					const int32 Edge = Mesh.FindEdge(A, B);
					if (Edge >= 0 && (!Mesh.IsBoundaryEdge(Edge) || Mesh.GetOrientedBoundaryEdgeV(Edge).A == A))
					{
						bConsistent = false;
						break;
					}
				}
				int32 Added = bConsistent ? Mesh.AppendTriangle(Vertices) : -1;
				if (Added < 0)
				{
					// Preserve decorative, overlapping and explicit back faces as
					// isolated triangles so they can't invalidate or expand a bevel.
					for (int32 Corner = 0; Corner < 3; ++Corner) Vertices[Corner] = Mesh.AppendVertex(Mesh.GetVertex(Vertices[Corner]));
					Added = Mesh.AppendTriangle(Vertices);
					if (Added < 0) return false;
				}
				UVs->SetTriangle(Added, TriangleUVs);
				Normals->SetTriangle(Added, TriangleNormals);
				Mesh.Attributes()->GetMaterialID()->SetValue(Added, Section.MaterialIndex);
			}
		}
		return Mesh.CheckValidity(FDynamicMesh3::FValidityOptions(true, false), EValidityCheckFailMode::ReturnOnly);
	}

	void ProjectBevelArtwork(FDynamicMesh3& Mesh, const FDynamicMesh3& Stock, const TArray<int32>& BevelFaces, double Width)
	{
		auto* UVs = Mesh.Attributes()->PrimaryUV();
		const auto* OriginalUVs = Stock.Attributes()->PrimaryUV();
		for (int32 Triangle : BevelFaces)
		{
			const FVector3d Center = Mesh.GetTriCentroid(Triangle);
			const FVector3d Normal = Mesh.GetTriNormal(Triangle);
			int32 Source = INDEX_NONE;
			double BestCost = TNumericLimits<double>::Max();
			FTriangle3d SourcePlane;
			int32 MaterialSlot;
			Mesh.Attributes()->GetMaterialID()->GetValue(Triangle, &MaterialSlot);
			for (int32 Original : Stock.TriangleIndicesItr())
			{
				int32 OriginalSlot;
				Stock.Attributes()->GetMaterialID()->GetValue(Original, &OriginalSlot);
				if (OriginalSlot != MaterialSlot) continue;
				const double Alignment = FVector3d::DotProduct(Stock.GetTriNormal(Original), Normal);
				if (Alignment < .15) continue;
				FTriangle3d Plane;
				Stock.GetTriVertices(Original, Plane.V[0], Plane.V[1], Plane.V[2]);
				const double Cost = FDistPoint3Triangle3d(Center, Plane).GetSquared() + FMath::Square(Width) * (1. - Alignment);
				if (Cost < BestCost)
				{
					BestCost = Cost;
					Source = Original;
					SourcePlane = Plane;
				}
			}
			if (Source == INDEX_NONE) continue;
			const FIndex3i Face = Mesh.GetTriangle(Triangle);
			const FIndex3i SourceUVs = OriginalUVs->GetTriangle(Source);
			FIndex3i NewUVs;
			for (int32 Corner = 0; Corner < 3; ++Corner)
			{
				const FVector3d Bary = SourcePlane.GetBarycentricCoords(Mesh.GetVertex(Face[Corner]));
				const FVector2f UV = OriginalUVs->GetElement(SourceUVs.A) * float(Bary.X)
					+ OriginalUVs->GetElement(SourceUVs.B) * float(Bary.Y) + OriginalUVs->GetElement(SourceUVs.C) * float(Bary.Z);
				NewUVs[Corner] = UVs->AppendElement(UV);
			}
			UVs->SetTriangle(Triangle, NewUVs);
		}
	}

	bool BevelFurniture(FDynamicMesh3& Mesh, double Width, bool bKeepMaterialBorders,
		const FDynamicMesh3* ArtworkSource, double MinEdgeToWidth, double MaxNormalAlignment)
	{
		TArray<int32> Edges;
		const auto* Materials = Mesh.Attributes()->GetMaterialID();
		double ShortEdge = Width * 12.;
		for (int32 Edge : Mesh.EdgeIndicesItr())
		{
			const FIndex2i Faces = Mesh.GetEdgeT(Edge);
			if (Faces.B < 0 || FVector3d::DotProduct(Mesh.GetTriNormal(Faces.A), Mesh.GetTriNormal(Faces.B)) > MaxNormalAlignment) continue;
			if (bKeepMaterialBorders)
			{
				int32 FirstMaterial, SecondMaterial;
				Materials->GetValue(Faces.A, &FirstMaterial);
				Materials->GetValue(Faces.B, &SecondMaterial);
				if (FirstMaterial != SecondMaterial) continue;
			}
			const FIndex2i Ends = Mesh.GetEdgeV(Edge);
			if (Mesh.IsBowtieVertex(Ends.A) || Mesh.IsBowtieVertex(Ends.B)) continue;
			const double Length = FVector3d::Distance(Mesh.GetVertex(Ends.A), Mesh.GetVertex(Ends.B));
			if (Length <= Width * MinEdgeToWidth) continue;
			Edges.Add(Edge);
			ShortEdge = FMath::Min(ShortEdge, Length);
		}
		if (Edges.IsEmpty()) return false;
		FMeshBevel Bevel;
		Bevel.InsetDistance = FMath::Min(Width, ShortEdge * .12);
		Bevel.NumSubdivisions = 3;
		Bevel.MaterialIDMode = FMeshBevel::EMaterialIDMode::InferMaterialID;
		Bevel.InitializeFromTriangleEdges(Mesh, Edges);
		if (!Bevel.Apply(Mesh, nullptr) || Bevel.NewTriangles.IsEmpty()) return false;
		if (ArtworkSource) ProjectBevelArtwork(Mesh, *ArtworkSource, Bevel.NewTriangles, Bevel.InsetDistance);
		return Mesh.CheckValidity(FDynamicMesh3::FValidityOptions(true, false), EValidityCheckFailMode::ReturnOnly);
	}

	enum class EFurnitureRelief : uint8 { None, Shelves, Lock, BrassPanel, Shell };

	double FeatheredBand(double Value, double Low, double High, double Round)
	{
		return FMath::SmoothStep(Low, Low + Round, Value) * (1. - FMath::SmoothStep(High - Round, High, Value));
	}

	double FurnitureReliefDepth(EFurnitureRelief Relief, FVector2f UV)
	{
		const double X = UV.X, Y = UV.Y;
		if (Relief == EFurnitureRelief::Shelves)
		{
			const double Width = FeatheredBand(X, .115, .877, .025);
			const double Openings = FeatheredBand(Y, .061, .321, .026) + FeatheredBand(Y, .357, .627, .026)
				+ FeatheredBand(Y, .656, .934, .026);
			const double Fronts = FeatheredBand(Y, .314, .357, .014) + FeatheredBand(Y, .615, .660, .014)
				+ FeatheredBand(Y, .925, .968, .014);
			return Width * (1.55 * Fronts - 2.35 * Openings);
		}
		if (Relief == EFurnitureRelief::Lock)
		{
			const double Plate = FeatheredBand(X, .05, .95, .13) * FeatheredBand(Y, .06, .94, .13);
			const double Escutcheon = FeatheredBand(X, .23, .76, .16) * FeatheredBand(Y, .28, .72, .19);
			return 1.45 * Plate + .95 * Escutcheon;
		}
		if (Relief == EFurnitureRelief::BrassPanel)
		{
			const double RivetedRail = FeatheredBand(Y, .06, .29, .08);
			return .95 * FeatheredBand(X, .035, .965, .045) * RivetedRail;
		}
		return 0.;
	}

	// This edit runs on the duplicate visual mesh. The stock triangles still own collision.
	TArray<EFurnitureRelief> ClassifyFurnitureSurfaces(UACEDatSubsystem& Dat, const UStaticMesh& Stock, uint32 SetupId)
	{
		TArray<EFurnitureRelief> Surfaces;
		Surfaces.Init(EFurnitureRelief::None, Stock.GetStaticMaterials().Num());
		for (int32 Slot = 0; Slot < Surfaces.Num(); ++Slot)
		{
			auto* Paint = Stock.GetMaterial(Slot);
			if (SetupId == 0x02000183u && UsesFurniturePaint(Dat, Paint, 0x080001F1u)) Surfaces[Slot] = EFurnitureRelief::Shelves;
			if (SetupId == 0x02001149u)
			{
				if (UsesFurniturePaint(Dat, Paint, 0x0800027Fu)) Surfaces[Slot] = EFurnitureRelief::Lock;
				else if (UsesFurniturePaint(Dat, Paint, 0x08000281u) || UsesFurniturePaint(Dat, Paint, 0x08000282u))
					Surfaces[Slot] = EFurnitureRelief::BrassPanel;
			}
			if (SetupId == 0x02000F45u && (UsesFurniturePaint(Dat, Paint, 0x080005EDu)
				|| UsesFurniturePaint(Dat, Paint, 0x080005EEu) || UsesFurniturePaint(Dat, Paint, 0x080005EFu)
				|| UsesFurniturePaint(Dat, Paint, 0x080005F2u))) Surfaces[Slot] = EFurnitureRelief::Shell;
		}
		return Surfaces;
	}

	struct FFurniturePatch
	{
		FVector3d Positions[3];
		FVector2f UVs[3];
		FVector3d Normal;
		FVector3d EdgeLift[3]{};
		bool Continuous[3]{};
		// Each edge entry is opposite the corner with the corresponding barycentric weight.
		EFurnitureRelief Relief;
		double Scale;

		FVector2f UVAt(FVector3d W) const
		{
			return UVs[0] * float(W.X) + UVs[1] * float(W.Y) + UVs[2] * float(W.Z);
		}

		FVector3d PointAt(FVector3d W) const
		{
			const FVector3d Flat = Positions[0] * W.X + Positions[1] * W.Y + Positions[2] * W.Z;
			if (Relief == EFurnitureRelief::Shell)
			{
				return Flat + 4. * (EdgeLift[0] * W.Y * W.Z + EdgeLift[1] * W.Z * W.X + EdgeLift[2] * W.X * W.Y)
					+ Normal * (27. * W.X * W.Y * W.Z * Scale * .9);
			}
			double EdgeFade = 1.;
			for (int32 Corner = 0; Corner < 3; ++Corner)
				if (!Continuous[Corner]) EdgeFade *= FMath::SmoothStep(0., .025, W[Corner]);
			return Flat + Normal * (Scale * EdgeFade * FurnitureReliefDepth(Relief, UVAt(W)));
		}
	};

	void AddTablewareRim(FMeshDescription& Desc, FStaticMeshAttributes& Attr, FPolygonGroupID Group,
		const UStaticMesh& Stock, uint32 SetupId, double Scale)
	{
		const auto& Render = *Stock.GetRenderData();
		const auto& Vertices = Render.LODResources[0].VertexBuffers.PositionVertexBuffer;
		const FBox Bounds = Render.Bounds.GetBox();
		TArray<FVector3d> Corners;
		for (uint32 Index = 0; Index < Vertices.GetNumVertices(); ++Index)
		{
			const FVector3d Point(Vertices.VertexPosition(Index));
			if (Point.Z < Bounds.Max.Z - .48 * Scale) continue;
			if (!Corners.ContainsByPredicate([&Point, Scale](FVector3d Other){ return Point.Equals(Other, .04 * Scale); }))
				Corners.Add(Point);
		}
		if (Corners.Num() < 3 || Corners.Num() > 12) return;

		FVector3d Center = FVector3d::ZeroVector;
		for (const FVector3d Corner : Corners) Center += Corner;
		Center /= Corners.Num();
		Corners.Sort([Center](FVector3d A, FVector3d B)
		{
			return FMath::Atan2(A.Y - Center.Y, A.X - Center.X) < FMath::Atan2(B.Y - Center.Y, B.X - Center.X);
		});

		const bool bPlatter = SetupId == 0x020001F2u;
		const bool bCup = SetupId == 0x020000E6u;
		const double Radius = Scale * (bPlatter ? .86 : bCup ? .63 : .60);
		TArray<FVector3d> Path;
		for (int32 Index = 0; Index < Corners.Num(); ++Index)
		{
			const FVector3d Corner = Corners[Index];
			const FVector3d Back = Corners[(Index + Corners.Num() - 1) % Corners.Num()] - Corner;
			const FVector3d Ahead = Corners[(Index + 1) % Corners.Num()] - Corner;
			const double Round = FMath::Min(1.8 * Radius, .25 * FMath::Min(Back.Size(), Ahead.Size()));
			const FVector3d Start = Corner + Back.GetSafeNormal() * Round;
			const FVector3d End = Corner + Ahead.GetSafeNormal() * Round;
			for (int32 Step = 0; Step <= 4; ++Step)
			{
				const double T = Step / 4.;
				Path.Add(FMath::Lerp(FMath::Lerp(Start, Corner, T), FMath::Lerp(Corner, End, T), T));
			}
		}

		constexpr int32 RingSides = 10;
		const double TextureSpan = 2. * Bounds.GetExtent().GetMax();
		auto Positions = Attr.GetVertexPositions();
		auto Normals = Attr.GetVertexInstanceNormals();
		auto UVs = Attr.GetVertexInstanceUVs();
		TArray<FVertexInstanceID> Strip;
		for (int32 Along = 0; Along < Path.Num(); ++Along)
		{
			const FVector3d Tangent = (Path[(Along + 1) % Path.Num()] - Path[(Along + Path.Num() - 1) % Path.Num()]).GetSafeNormal2D();
			const FVector3d Outward = FVector3d::CrossProduct(Tangent, FVector3d::UpVector);
			for (int32 Across = 0; Across < RingSides; ++Across)
			{
				const double Angle = Across * UE_DOUBLE_TWO_PI / RingSides;
				const FVector3d Normal = FMath::Cos(Angle) * Outward + FMath::Sin(Angle) * FVector3d::UpVector;
				const FVector3d Position = Path[Along] + Radius * (Normal + .20 * FVector3d::UpVector);
				const auto Vertex = Desc.CreateVertex();
				Positions[Vertex] = FVector3f(Position);
				const auto Instance = Desc.CreateVertexInstance(Vertex);
				Normals[Instance] = FVector3f(Normal);
				const FVector3d Offset = (Position - Bounds.GetCenter()) / TextureSpan;
				const double AlongWave = FMath::Cos(Along * UE_DOUBLE_TWO_PI / Path.Num());
				const FVector2f UV = bPlatter ? FVector2f(.5 + Offset.X, .5 + Offset.Y)
					: bCup ? FVector2f(.43 + .075 * AlongWave, .059 + .018 * FMath::Sin(Angle))
					: FVector2f(.22 + .046 * AlongWave, .29 + .036 * FMath::Sin(Angle));
				UVs.Set(Instance, 0, UV);
				Strip.Add(Instance);
			}
		}
		for (int32 Along = 0; Along < Path.Num(); ++Along)
		{
			const int32 NextRow = ((Along + 1) % Path.Num()) * RingSides;
			for (int32 Across = 0; Across < RingSides; ++Across)
			{
				const int32 Next = (Across + 1) % RingSides;
				const FVertexInstanceID Face[] = {Strip[Along * RingSides + Across], Strip[Along * RingSides + Next],
					Strip[NextRow + Next], Strip[NextRow + Across]};
				Desc.CreatePolygon(Group, Face);
			}
		}
	}

	struct FTankardHandleSection
	{
		FVector3d Center;
		double HalfWidth;
		double PaintV;
	};

	bool IsTankardHandlePoint(FVector3d Position, FVector3d Center, double Scale)
	{
		return FMath::Abs(Position.X - Center.X) < 3.1 * Scale && Position.Y > Center.Y + 2.8 * Scale;
	}

	TArray<FTankardHandleSection> ReadTankardHandle(const UStaticMesh& Stock, FVector3d Center, double Scale)
	{
		const auto& Positions = Stock.GetRenderData()->LODResources[0].VertexBuffers.PositionVertexBuffer;
		TArray<FVector3d> Corners;
		for (uint32 Index = 0; Index < Positions.GetNumVertices(); ++Index)
		{
			const FVector3d Point(Positions.VertexPosition(Index));
			if (IsTankardHandlePoint(Point, Center, Scale) &&
				!Corners.ContainsByPredicate([Point, Scale](FVector3d Other){ return Point.Equals(Other, .04 * Scale); }))
				Corners.Add(Point);
		}
		if (Corners.Num() != 8) return {};
		Corners.Sort([](FVector3d A, FVector3d B){ return A.Z > B.Z; });

		const double PaintV[] = {1., .16, .55, 1.};
		TArray<FTankardHandleSection> Sections;
		for (int32 Index = 0; Index < 8; Index += 2)
		{
			const FVector3d A = Corners[Index], B = Corners[Index + 1];
			const double HalfWidth = .5 * FMath::Abs(A.X - B.X);
			if (FMath::Abs(A.Z - B.Z) > .04 * Scale || FMath::Abs(A.Y - B.Y) > .04 * Scale || HalfWidth < Scale)
				return {};
			Sections.Add({.5 * (A + B), HalfWidth, PaintV[Index / 2]});
		}
		return Sections;
	}

	void AddRoundedTankardHandle(FMeshDescription& Desc, FStaticMeshAttributes& Attr, FPolygonGroupID Group,
		const TArray<FTankardHandleSection>& Stock, double Scale)
	{
		auto Blend = [](const FTankardHandleSection& A, const FTankardHandleSection& B, double T)
		{
			return FTankardHandleSection{FMath::Lerp(A.Center, B.Center, T), FMath::Lerp(A.HalfWidth, B.HalfWidth, T),
				FMath::Lerp(A.PaintV, B.PaintV, T)};
		};
		TArray<FTankardHandleSection> Path = {Stock[0]};
		for (int32 Index = 1; Index < Stock.Num() - 1; ++Index)
		{
			const auto& Corner = Stock[Index];
			const auto& Previous = Stock[Index - 1];
			const auto& Next = Stock[Index + 1];
			const double Trim = 2.2 * Scale;
			const auto Start = Blend(Corner, Previous, FMath::Min(.4, Trim / FVector3d::Distance(Corner.Center, Previous.Center)));
			const auto End = Blend(Corner, Next, FMath::Min(.4, Trim / FVector3d::Distance(Corner.Center, Next.Center)));
			for (int32 Step = 0; Step <= 5; ++Step)
			{
				const double T = Step / 5.;
				Path.Add(Blend(Blend(Start, Corner, T), Blend(Corner, End, T), T));
			}
		}
		Path.Add(Stock.Last());

		constexpr int32 Sides = 12;
		auto Positions = Attr.GetVertexPositions();
		auto Normals = Attr.GetVertexInstanceNormals();
		auto UVs = Attr.GetVertexInstanceUVs();
		TArray<FVertexInstanceID> Rings;
		for (int32 Row = 0; Row < Path.Num(); ++Row)
		{
			const auto& Section = Path[Row];
			const FVector3d Tangent = (Path[FMath::Min(Row + 1, Path.Num() - 1)].Center -
				Path[FMath::Max(Row - 1, 0)].Center).GetSafeNormal();
			const FVector3d Width = FVector3d::ForwardVector;
			const FVector3d Depth = FVector3d::CrossProduct(Width, Tangent).GetSafeNormal();
			const double HalfDepth = .64 * Scale;
			for (int32 Side = 0; Side < Sides; ++Side)
			{
				const double Angle = Side * UE_DOUBLE_TWO_PI / Sides;
				const double Across = FMath::Cos(Angle), Rise = FMath::Sin(Angle);
				const FVertexID Vertex = Desc.CreateVertex();
				Positions[Vertex] = FVector3f(Section.Center + Section.HalfWidth * Across * Width + HalfDepth * Rise * Depth);
				const FVertexInstanceID Instance = Desc.CreateVertexInstance(Vertex);
				Normals[Instance] = FVector3f((Across / Section.HalfWidth * Width + Rise / HalfDepth * Depth).GetSafeNormal());
				UVs.Set(Instance, 0, FVector2f(.5 - .46 * Across, Section.PaintV));
				Rings.Add(Instance);
			}
		}
		for (int32 Row = 0; Row < Path.Num() - 1; ++Row)
		{
			for (int32 Side = 0; Side < Sides; ++Side)
			{
				const int32 Next = (Side + 1) % Sides;
				const FVertexInstanceID Face[] = {Rings[Row * Sides + Side], Rings[Row * Sides + Next],
					Rings[(Row + 1) * Sides + Next], Rings[(Row + 1) * Sides + Side]};
				Desc.CreatePolygon(Group, Face);
			}
		}
		for (const int32 End : {0, Path.Num() - 1})
		{
			TArray<FVertexInstanceID, TInlineAllocator<Sides>> Cap;
			for (int32 Side = 0; Side < Sides; ++Side)
				Cap.Add(Rings[End * Sides + (End == 0 ? (Sides - Side) % Sides : Side)]);
			Desc.CreatePolygon(Group, Cap);
		}
	}

	UStaticMesh* BuildFurnitureMesh(UACEDatSubsystem& Dat, const UStaticMesh& Stock, const FDynamicMesh3& Mesh,
		uint32 SetupId, double UnitsPerCentimeter)
	{
		FMeshDescription Desc;
		FStaticMeshAttributes Attr(Desc);
		Attr.Register();
		auto Positions = Attr.GetVertexPositions();
		auto UVs = Attr.GetVertexInstanceUVs();
		auto Normals = Attr.GetVertexInstanceNormals();
		auto Names = Attr.GetPolygonGroupMaterialSlotNames();
		UVs.SetNumChannels(1);
		TArray<FPolygonGroupID> Groups;
		for (const auto& Material : Stock.GetStaticMaterials())
		{
			const auto Group = Desc.CreatePolygonGroup();
			Groups.Add(Group);
			Names[Group] = Material.MaterialSlotName;
		}
		TMap<int32, FVertexID> Vertices;
		for (int32 Vertex : Mesh.VertexIndicesItr())
		{
			const auto Out = Desc.CreateVertex();
			Positions[Out] = FVector3f(Mesh.GetVertex(Vertex));
			Vertices.Add(Vertex, Out);
		}
		const auto* UVLayer = Mesh.Attributes()->PrimaryUV();
		const auto* NormalLayer = Mesh.Attributes()->PrimaryNormals();
		const FVector3d StockCenter = Stock.GetRenderData()->Bounds.Origin;
		const auto TankardHandle = SetupId == 0x020000E8u && Groups.Num() == 1
			? ReadTankardHandle(Stock, StockCenter, UnitsPerCentimeter) : TArray<FTankardHandleSection>{};
		const bool bPlatter = SetupId == 0x020001F2u;
		const FBox PlatterBounds = bPlatter ? Stock.GetRenderData()->Bounds.GetBox() : FBox(ForceInit);
		const FVector PlatterCenter = bPlatter ? PlatterBounds.GetCenter() : FVector::ZeroVector;
		const double PlatterSpan = bPlatter ? FMath::Max(1., 2. * PlatterBounds.GetExtent().GetMax()) : 1.;
		const auto SurfaceTypes = ClassifyFurnitureSurfaces(Dat, Stock, SetupId);
		auto MaterialSlot = [&Mesh](int32 Face)
		{
			int32 Slot = INDEX_NONE;
			Mesh.Attributes()->GetMaterialID()->GetValue(Face, &Slot);
			return Slot;
		};
		auto IsBroadPlate = [&Mesh, UnitsPerCentimeter](int32 Face)
		{
			return Mesh.GetTriArea(Face) > FMath::Square(UnitsPerCentimeter) * 42.;
		};
		for (int32 Triangle : Mesh.TriangleIndicesItr())
		{
			const int32 Slot = MaterialSlot(Triangle);
			if (!Groups.IsValidIndex(Slot) || !UVLayer->IsSetTriangle(Triangle)) return nullptr;
			const FIndex3i Face = Mesh.GetTriangle(Triangle);
			if (!TankardHandle.IsEmpty() &&
				IsTankardHandlePoint(Mesh.GetVertex(Face.A), StockCenter, UnitsPerCentimeter) &&
				IsTankardHandlePoint(Mesh.GetVertex(Face.B), StockCenter, UnitsPerCentimeter) &&
				IsTankardHandlePoint(Mesh.GetVertex(Face.C), StockCenter, UnitsPerCentimeter)) continue;
			const FIndex3i FaceUV = UVLayer->GetTriangle(Triangle);
			const bool bHasNormals = NormalLayer->IsSetTriangle(Triangle);
			const FIndex3i FaceNormals = bHasNormals ? NormalLayer->GetTriangle(Triangle) : FIndex3i();
			const EFurnitureRelief Relief = SurfaceTypes[Slot];
			const bool bShell = Relief == EFurnitureRelief::Shell;
			const FVector2f A = UVLayer->GetElement(FaceUV.A);
			const FVector2f B = UVLayer->GetElement(FaceUV.B);
			const FVector2f C = UVLayer->GetElement(FaceUV.C);
			const float UVArea = FMath::Abs((B.X - A.X) * (C.Y - A.Y) - (B.Y - A.Y) * (C.X - A.X));
			if (Relief != EFurnitureRelief::None && UVArea > .007f && (!bShell || IsBroadPlate(Triangle)))
			{
				const FVector3d PlaneNormal = Mesh.GetTriNormal(Triangle);
				const FVector3d AuthoredNormal = bHasNormals ? FVector3d(NormalLayer->GetElement(FaceNormals.A)) : PlaneNormal;
				const double Facing = FVector3d::DotProduct(AuthoredNormal, PlaneNormal) >= 0. ? 1. : -1.;
				FFurniturePatch Patch{{Mesh.GetVertex(Face.A), Mesh.GetVertex(Face.B), Mesh.GetVertex(Face.C)},
					{A, B, C}, Facing * PlaneNormal, {}, {}, Relief, UnitsPerCentimeter};
				for (int32 Corner = 0; Corner < 3; ++Corner)
				{
					const int32 First = (Corner + 1) % 3, Last = (Corner + 2) % 3;
					const int32 Edge = Mesh.FindEdge(Face[First], Face[Last]);
					const FIndex2i Faces = Mesh.GetEdgeT(Edge);
					const int32 Neighbor = Faces.A == Triangle ? Faces.B : Faces.A;
					if (Neighbor < 0 || !UVLayer->IsSetTriangle(Neighbor)) continue;
					const FVector3d NeighborNormal = Mesh.GetTriNormal(Neighbor);
					const int32 NeighborSlot = MaterialSlot(Neighbor);
					const double Alignment = FVector3d::DotProduct(PlaneNormal, NeighborNormal);
					if (bShell)
					{
						if (!SurfaceTypes.IsValidIndex(NeighborSlot) || SurfaceTypes[NeighborSlot] != Relief ||
							!IsBroadPlate(Neighbor) || Alignment < .60) continue;
						const auto OtherUV = UVLayer->GetTriangle(Neighbor);
						const FVector2f X = UVLayer->GetElement(OtherUV.B) - UVLayer->GetElement(OtherUV.A);
						const FVector2f Y = UVLayer->GetElement(OtherUV.C) - UVLayer->GetElement(OtherUV.A);
						if (FMath::Abs(X.X * Y.Y - X.Y * Y.X) <= .007f) continue;
						const double Length = FVector3d::Distance(Patch.Positions[First], Patch.Positions[Last]);
						Patch.EdgeLift[Corner] = Facing * (PlaneNormal + NeighborNormal).GetSafeNormal()
							* FMath::Min(UnitsPerCentimeter * 2.4, Length * (1. - Alignment) * .27);
						continue;
					}
					if (Slot != NeighborSlot || Alignment < .9999) continue;
					const FIndex3i Other = Mesh.GetTriangle(Neighbor);
					const FIndex3i OtherUV = UVLayer->GetTriangle(Neighbor);
					const FVector2f X = UVLayer->GetElement(OtherUV.B) - UVLayer->GetElement(OtherUV.A);
					const FVector2f Y = UVLayer->GetElement(OtherUV.C) - UVLayer->GetElement(OtherUV.A);
					if (FMath::Abs(X.X * Y.Y - X.Y * Y.X) <= .007f) continue;
					Patch.Continuous[Corner] = Patch.UVs[First].Equals(UVLayer->GetElement(OtherUV[Other.IndexOf(Face[First])]), .001f) &&
						Patch.UVs[Last].Equals(UVLayer->GetElement(OtherUV[Other.IndexOf(Face[Last])]), .001f);
				}
				const FVector3d FlatWinding = FVector3d::CrossProduct(Patch.Positions[1] - Patch.Positions[0], Patch.Positions[2] - Patch.Positions[0]);
				const double NormalSign = FVector3d::DotProduct(FlatWinding, Patch.Normal) >= 0. ? 1. : -1.;
				const int32 Steps = bShell ? 5 : Relief == EFurnitureRelief::Shelves ? 64 : 16;
				TArray<TArray<FVertexInstanceID>> Rows;
				Rows.SetNum(Steps + 1);
				constexpr double Epsilon = .0008;
				for (int32 I = 0; I <= Steps; ++I)
				{
					for (int32 J = 0; J <= Steps - I; ++J)
					{
						const FVector3d W(double(Steps - I - J) / Steps, double(I) / Steps, double(J) / Steps);
						const FVector3d Center = Patch.PointAt(W);
						const FVector3d Dx = Patch.PointAt(W + FVector3d(-Epsilon, Epsilon, 0.)) - Center;
						const FVector3d Dy = Patch.PointAt(W + FVector3d(-Epsilon, 0., Epsilon)) - Center;
						const auto Vertex = Desc.CreateVertex();
						Positions[Vertex] = FVector3f(Center);
						const auto Instance = Desc.CreateVertexInstance(Vertex);
						UVs.Set(Instance, 0, Patch.UVAt(W));
						const FVector3d SurfaceNormal = NormalSign * FVector3d::CrossProduct(Dx / Epsilon, Dy / Epsilon).GetSafeNormal();
						FVector3d BaseNormal = Patch.Normal;
						if (bHasNormals)
						{
							BaseNormal = (W.X * FVector3d(NormalLayer->GetElement(FaceNormals.A))
								+ W.Y * FVector3d(NormalLayer->GetElement(FaceNormals.B))
								+ W.Z * FVector3d(NormalLayer->GetElement(FaceNormals.C))).GetSafeNormal();
						}
						Normals[Instance] = FVector3f((BaseNormal + SurfaceNormal - Patch.Normal).GetSafeNormal());
						Rows[I].Add(Instance);
					}
				}
				for (int32 I = 0; I < Steps; ++I)
				{
					for (int32 J = 0; J < Steps - I; ++J)
					{
						const FVertexInstanceID First[] = {Rows[I][J], Rows[I + 1][J], Rows[I][J + 1]};
						Desc.CreatePolygon(Groups[Slot], First);
						if (I + J + 2 <= Steps)
						{
							const FVertexInstanceID Second[] = {Rows[I + 1][J], Rows[I + 1][J + 1], Rows[I][J + 1]};
							Desc.CreatePolygon(Groups[Slot], Second);
						}
					}
				}
				continue;
			}
			TArray<FVertexInstanceID, TInlineAllocator<3>> Corners;
			for (int32 Corner = 0; Corner < 3; ++Corner)
			{
				const auto Instance = Desc.CreateVertexInstance(Vertices.FindChecked(Face[Corner]));
				FVector2f UV = UVLayer->GetElement(FaceUV[Corner]);
				if (bPlatter)
				{
					// The platter's stock image is mottled metal. Planar UVs keep that
					// grain continuous over the pan and rim instead of stretching it.
					const FVector Offset = (Mesh.GetVertex(Face[Corner]) - PlatterCenter) / PlatterSpan;
					UV = FVector2f(.5 + Offset.X, .5 + Offset.Y);
				}
				UVs.Set(Instance, 0, UV);
				Normals[Instance] = bHasNormals ? NormalLayer->GetElement(FaceNormals[Corner]) : FVector3f(Mesh.GetTriNormal(Triangle));
				Corners.Add(Instance);
			}
			Desc.CreatePolygon(Groups[Slot], Corners);
		}
		if (IsTableware(SetupId) && Groups.Num() == 1)
			AddTablewareRim(Desc, Attr, Groups[0], Stock, SetupId, UnitsPerCentimeter);
		if (!TankardHandle.IsEmpty()) AddRoundedTankardHandle(Desc, Attr, Groups[0], TankardHandle, UnitsPerCentimeter);
		auto* Result = NewObject<UStaticMesh>(&Dat, NAME_None, RF_Transient | RF_DuplicateTransient);
		Result->SetStaticMaterials(Stock.GetStaticMaterials());
		UStaticMesh::FBuildMeshDescriptionsParams Params;
		Params.bBuildSimpleCollision = false;
		Params.bFastBuild = true;
		Params.bMarkPackageDirty = false;
		Result->BuildFromMeshDescriptions({&Desc}, Params);
		if (IsTableware(SetupId) && Result->GetRenderData())
		{
			// Keep the stock culling margins on these small instanced props.
			Result->SetPositiveBoundsExtension(Stock.GetPositiveBoundsExtension());
			Result->SetNegativeBoundsExtension(Stock.GetNegativeBoundsExtension());
			Result->CalculateExtendedBounds();
		}
		return Result->GetRenderData() ? Result : nullptr;
	}
}

UStaticMesh* UACEDatSubsystem::GetOrCreateFacilityFurnitureMesh(UStaticMesh& Stock, float WorldScale, uint32 SetupId)
{
	if (const auto* Cached = FacilityFurnitureMeshes.Find(&Stock)) return Cached->Get();
	FDynamicMesh3 Mesh;
	UStaticMesh* Rounded = nullptr;
	if (ReadFurnitureMesh(Stock, Mesh))
	{
		const bool bBench = SetupId == 0x02000120u;
		const bool bShell = SetupId == 0x02000F45u;
		const bool bTableware = IsTableware(SetupId);
		const double Alignment = SetupId == 0x020001F2u ? .975 : .65;
		const double StandardWidth = bTableware ? .008 : bBench ? .038 : bShell ? .021 : .032;
		const double UnitsPerCentimeter = WorldScale / 100.;
		// Keep the chest's overlapping lid and lining, and raise only the selected exterior surfaces.
		if (SetupId == 0x02001149u) Rounded = BuildFurnitureMesh(*this, Stock, Mesh, SetupId, UnitsPerCentimeter);
		// Retry from stock topology if the wider pass fails on a small or crowded joint.
		for (const double Width : {StandardWidth, bTableware ? .004 : .012})
		{
			if (SetupId == 0x02001149u) break;
			FDynamicMesh3 Candidate(Mesh);
			const bool bWideBench = bBench && Width > .032;
			if (BevelFurniture(Candidate, Width * WorldScale, Width < .02,
				bWideBench || bTableware ? &Mesh : nullptr, bWideBench ? 8. : 2., Alignment))
			{
				Rounded = BuildFurnitureMesh(*this, Stock, Candidate, SetupId, UnitsPerCentimeter);
				if (Rounded) break;
			}
		}
		if (!Rounded && bTableware) Rounded = BuildFurnitureMesh(*this, Stock, Mesh, SetupId, UnitsPerCentimeter);
	}
	UStaticMesh* Result = Rounded ? Rounded : &Stock;
	FacilityFurnitureMeshes.Add(&Stock, Result);
	return Result;
}

bool AACEEnvCellActor::IsFacilityFurniture(uint32 Setup)
{
	switch (Setup)
	{
	case 0x02000183u: // Bookcase
	case 0x02000120u: // Bench
	case 0x02000FA1u: // Wooden supply crate
	case 0x02000F45u: case 0x02001149u: // Chests
		return true;
	default:
		return IsTableware(Setup);
	}
}

void AACEEnvCellActor::RefreshFacilityFurniture()
{
	auto* GI = GetGameInstance();
	auto* Dat = GI ? GI->GetSubsystem<UACEDatSubsystem>() : nullptr;
	if (!Dat) return;
	for (const auto& Pair : StaticObjectHisms)
	{
		auto* Stock = Pair.Value.Get();
		if (!IsFacilityFurniture(Pair.Key) || !Stock || !Stock->GetStaticMesh()) continue;
		auto* Visual = FacilityFurnitureVisuals.FindRef(Pair.Key).Get();
		if (bHubEnhanced && !Visual)
		{
			UStaticMesh* StockMesh = Stock->GetStaticMesh();
			auto* Mesh = Dat->GetOrCreateFacilityFurnitureMesh(*StockMesh, WorldScale, Pair.Key);
			Visual = NewObject<UInstancedStaticMeshComponent>(Stock->GetOwner());
			Visual->SetupAttachment(Stock->GetAttachParent());
			Visual->SetMobility(EComponentMobility::Movable);
			Visual->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			Visual->SetCanEverAffectNavigation(false);
			Visual->SetStaticMesh(Mesh);
			Visual->SetVisibility(Stock->IsVisible());
			ConfigureSceneryLighting(Visual, Dat);
			FacilityFurnitureVisuals.Add(Pair.Key, Visual);
			Visual->RegisterComponent();
		}
		if (Visual && bHubEnhanced)
		{
			for (int32 Slot = 0; Slot < Stock->GetNumMaterials(); ++Slot)
			{
				auto* Source = Stock->GetMaterial(Slot);
				EACEHubFinish Finish = EACEHubFinish::MatteJoinery;
				if (Pair.Key == 0x02001149u)
				{
					// This atlas combines the satin lining and the small lid medallion.
					// Keep both authored surfaces and emboss the separate exterior panels.
					if (UsesFurniturePaint(*Dat, Source, 0x0800027Eu))
					{
						Visual->SetMaterial(Slot, Source);
						continue;
					}
					Finish = EACEHubFinish::GildedTrim;
				}
				else if (Pair.Key == 0x02000F45u) Finish = EACEHubFinish::Shell;
				else if (Pair.Key == 0x02000120u) Finish = EACEHubFinish::BenchWood;
				else if (IsTableware(Pair.Key)) Finish = EACEHubFinish::Tableware;
				else if (Pair.Key == 0x02000183u && UsesFurniturePaint(*Dat, Source, 0x080001F1u))
					Finish = EACEHubFinish::BookcaseFace;
				if (auto* Material = Dat->GetFacilityHubMaterial(Source, Finish)) Visual->SetMaterial(Slot, Material);
			}
			for (int32 Instance = Visual->GetInstanceCount(); Instance < Stock->GetInstanceCount(); ++Instance)
			{
				FTransform Placement;
				if (!Stock->GetInstanceTransform(Instance, Placement)) continue;
				// This serving platter's authored resting mesh is just below the tabletop.
				// Lift only the optional draw at this placement to sit on the table.
				if (Pair.Key == 0x020001F2u && uint32(EnvCellId) == 0x8A0202E6u)
					Placement.AddToTranslation(FVector::UpVector * (.05 * WorldScale));
				Visual->AddInstance(Placement);
			}
		}
		const bool bShow = bHubEnhanced && Visual && Visual->GetInstanceCount() == Stock->GetInstanceCount();
		Stock->SetRenderInMainPass(!bShow);
		Stock->SetRenderInDepthPass(!bShow);
		Stock->SetCastShadow(!bShow && !bSeenOutside);
		if (Visual)
		{
			Visual->SetRenderInMainPass(bShow);
			Visual->SetRenderInDepthPass(bShow);
			Visual->SetCastShadow(bShow && !bSeenOutside);
		}
	}
}
