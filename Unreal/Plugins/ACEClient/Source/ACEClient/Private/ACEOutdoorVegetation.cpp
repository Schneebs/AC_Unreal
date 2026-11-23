#include "ACEOutdoorVegetation.h"

#include "ACEDatSubsystem.h"
#include "ACELandblockActor.h"
#include "ACEPlayerController.h"
#include "ACEOutdoorRocks.h"
#include "ACEOutdoorStudy.h"
#include "ACEVisualStyle.h"
#include "Engine/World.h"
#include "Engine/Texture2D.h"
#include "GameFramework/PlayerController.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "ProceduralMeshComponent.h"
#include "Sky/ACELegionsSky.h"
#include "UObject/Package.h"

#if WITH_EDITORONLY_DATA
#include "Materials/MaterialExpressionConstant.h"
#include "Materials/MaterialExpressionCustom.h"
#include "Materials/MaterialExpressionMultiply.h"
#include "Materials/MaterialExpressionScalarParameter.h"
#include "Materials/MaterialExpressionTextureCoordinate.h"
#include "Materials/MaterialExpressionTextureObject.h"
#include "Materials/MaterialExpressionTextureObjectParameter.h"
#include "Materials/MaterialExpressionTime.h"
#include "Materials/MaterialExpressionVertexColor.h"
#include "Materials/MaterialExpressionVertexNormalWS.h"
#include "Materials/MaterialExpressionVectorParameter.h"
#include "Materials/MaterialExpressionWorldPosition.h"
#endif

namespace
{
	constexpr int32 TileSize = 64;
	constexpr int32 CellDim = FACELandblockMeshBuilder::CellDim;
	constexpr int32 VertexDim = FACELandblockMeshBuilder::VertexDim;
	constexpr float CellSize = FACELandblockMeshBuilder::CellSize;
	constexpr float BlockSize = FACELandblockMeshBuilder::LandblockSize;
	constexpr double CellLoadDistance = 32.;
	constexpr double CellReleaseDistance = 44.;
	constexpr double GrassLoadDistance = 80.;
	constexpr double GrassReleaseDistance = 92.;
	constexpr double GrassDetailDistance = 14.;
	constexpr double GrassDetailReleaseDistance = 20.;
	constexpr double CloverDetailDistance = 7.;
	constexpr double CloverReleaseDistance = 13.;
	const FName VegetationTag(TEXT("ACEOutdoorGroundVegetation"));
	const FName RocksTag(TEXT("ACEOutdoorGroundRocks"));
	const FName LitterTag(TEXT("ACEOutdoorLeafLitter"));
	const FName SoilScatterTag(TEXT("ACEOutdoorSoilScatter"));
	const FName NestTag(TEXT("ACEOutdoorAntMounds"));
	const FName TreeBranchesTag(TEXT("ACEOutdoorTreeBranches"));
	const FName FootprintBounds(TEXT("MeadowFootprintBounds"));
	const FName FootprintPins[] = { TEXT("MeadowStep0"), TEXT("MeadowStep1"), TEXT("MeadowStep2"),
		TEXT("MeadowStep3"), TEXT("MeadowStep4"), TEXT("MeadowStep5"), TEXT("MeadowStep6"), TEXT("MeadowStep7") };
	uint64 LastCellAttemptFrame = MAX_uint64;
	UMaterialInterface* GetCoverMaterial(bool bMeadow);
	UTexture2D* GetLegionsGrassAtlas();
	UMaterialInterface* GetLegionsGrassMaterial();

	const ACELegionsSky::FGrass* LegionsGrass()
	{
		static const auto Grass = []() -> TOptional<ACELegionsSky::FGrass>
		{
			const FString Directory = ACERuntimeOptions::ActiveLegionsGrassDirectory();
			if (Directory.IsEmpty()) return {};
			ACELegionsSky::FGrass Import;
			if (!ACELegionsSky::ReadGrass(Directory, Import))
			{
				UE_LOG(LogTemp, Warning, TEXT("AC2 grass was unavailable. Using AC1 meadow grass."));
				return {};
			}
			UE_LOG(LogTemp, Display, TEXT("Loaded AC2 grass mesh 06000004 and %dx%d atlas 40000008"),
				Import.Atlas.Width, Import.Atlas.Height);
			return TOptional<ACELegionsSky::FGrass>(MoveTemp(Import));
		}();
		return Grass.IsSet() ? &Grass.GetValue() : nullptr;
	}

	uint16 TerrainCorner(const FACEBuiltLandblockMesh& Land, int32 X, int32 Y)
	{
		return Land.Terrain[X * VertexDim + Y];
	}

	int32 TerrainType(uint16 Corner)
	{
		return (Corner >> 2) & 31;
	}

	template<typename T, typename FDecode>
	T SampleTile(const TArray<FColor>& Pixels, int32 W, int32 H, float U, float V, FDecode Decode)
	{
		const float X = FMath::Clamp((1.f - U) * W - .5f, 0.f, float(W - 1));
		const float Y = FMath::Clamp((1.f - V) * H - .5f, 0.f, float(H - 1));
		const int32 X0 = FMath::FloorToInt(X), Y0 = FMath::FloorToInt(Y);
		const int32 X1 = FMath::Min(X0 + 1, W - 1), Y1 = FMath::Min(Y0 + 1, H - 1);
		return FMath::BiLerp(Decode(Pixels[Y0 * W + X0]), Decode(Pixels[Y0 * W + X1]),
			Decode(Pixels[Y1 * W + X0]), Decode(Pixels[Y1 * W + X1]), X - X0, Y - Y0);
	}

	bool IsGroundCoverMesh(const UProceduralMeshComponent& Mesh)
	{
		return Mesh.ComponentHasTag(VegetationTag) || Mesh.ComponentHasTag(RocksTag) || Mesh.ComponentHasTag(LitterTag) ||
			Mesh.ComponentHasTag(SoilScatterTag) || Mesh.ComponentHasTag(NestTag) || Mesh.ComponentHasTag(TreeBranchesTag);
	}

	struct FCoverProfile
	{
		float Density = 0.f;
		float Height = 0.f;
		float Width = 0.f;
		FLinearColor Tint = FLinearColor::Black;
	};

	bool IsGrass(int32 Type)
	{
		return Type == 0x01 || Type == 0x03 || Type == 0x09;
	}

	FCoverProfile CoverProfile(int32 Type)
	{
		switch (Type)
		{
		case 0x01: return {.97f, .245f, .010f, FLinearColor(.119f, .220f, .048f)}; // Grassland
		case 0x03: return {1.f, .285f, .011f, FLinearColor(.099f, .246f, .051f)}; // LushGrass
		case 0x04: return {.41f, .28f, .013f, FLinearColor(.127f, .144f, .044f)}; // MarshSparseSwamp
		case 0x09: return {.90f, .18f, .009f, FLinearColor(.207f, .223f, .070f)}; // PatchyGrassland
		case 0x15: return {.58f, .22f, .035f, FLinearColor(.173f, .093f, .039f)}; // ForestFloor
		case 0x1C: return {.72f, .095f, .24f, FLinearColor(.137f, .175f, .056f)}; // Moss
		case 0x1D: return {.67f, .075f, .22f, FLinearColor(.077f, .102f, .039f)}; // DarkMoss
		default: return {};
		}
	}

	bool HasCoverCorners(const FACEBuiltLandblockMesh& Land, int32 X, int32 Y)
	{
		return CoverProfile(TerrainType(TerrainCorner(Land, X, Y))).Density > 0.f ||
			CoverProfile(TerrainType(TerrainCorner(Land, X + 1, Y))).Density > 0.f ||
			CoverProfile(TerrainType(TerrainCorner(Land, X + 1, Y + 1))).Density > 0.f ||
			CoverProfile(TerrainType(TerrainCorner(Land, X, Y + 1))).Density > 0.f;
	}

	bool HasGrassCorners(const FACEBuiltLandblockMesh& Land, int32 X, int32 Y)
	{
		return IsGrass(TerrainType(TerrainCorner(Land, X, Y))) ||
			IsGrass(TerrainType(TerrainCorner(Land, X + 1, Y))) ||
			IsGrass(TerrainType(TerrainCorner(Land, X + 1, Y + 1))) ||
			IsGrass(TerrainType(TerrainCorner(Land, X, Y + 1)));
	}

	float GrowthProbability(int32 Type, float Growth)
	{
		switch (Type)
		{
		case 0x09: return FMath::SmoothStep(.26f, .74f, Growth);
		case 0x04: return FMath::SmoothStep(.39f, .91f, Growth);
		case 0x15: return FMath::Lerp(.34f, .94f, Growth);
		case 0x1C:
		case 0x1D: return FMath::SmoothStep(.19f, .76f, Growth);
		case 0x01:
		case 0x03: return FMath::Lerp(.82f, 1.f, Growth);
		default: return FMath::Lerp(.42f, 1.f, Growth);
		}
	}

	struct FCoverMesh
	{
		TArray<FVector> Positions;
		TArray<FVector> Normals;
		TArray<FLinearColor> Colors;
		TArray<FVector2D> UVs;
		TArray<FVector2D> RootOffsets;
		TArray<int32> Indices;

		int32 Add(const FVector& P, const FVector& N, FLinearColor Color, double Wind = 0.,
			FVector2D UV = FVector2D::ZeroVector, FVector2D RootOffset = FVector2D::ZeroVector)
		{
			Normals.Add(N);
			Color.A = FMath::Clamp(Wind, 0., 1.);
			Colors.Add(Color);
			UVs.Add(UV);
			RootOffsets.Add(RootOffset);
			return Positions.Add(P);
		}
	};

	// Alpha stores tip displacement as a fraction of the material's maximum bend.
	double MeadowWindWeight(double Height, double AlongBlade)
	{
		return FMath::Min(Height / 54., 1.) * AlongBlade * AlongBlade;
	}

	void AddBlade(FCoverMesh& Mesh, const FVector& Root, const FVector& Bend, const FVector& GroundNormal,
		double Height, double Width, const FLinearColor& Color, double Arch = .53)
	{
		const FVector Side(-Bend.Y, Bend.X, 0.);
		const FVector Center = Root + Bend * (Height * Arch * (.14 / .53)) + FVector::UpVector * (Height * .61);
		const FVector Tip = Root + Bend * (Height * Arch) + FVector::UpVector * Height;
		const FVector N = (GroundNormal + Bend * .31).GetSafeNormal();
		const int32 I = Mesh.Add(Root - Side * (Width * .70), N, Color * .43f);
		Mesh.Add(Root + Side * (Width * .70), N, Color * .43f);
		Mesh.Add(Center - Side * Width, N, Color * .78f);
		Mesh.Add(Center + Side * Width, N, Color * .91f);
		Mesh.Add(Tip, N, Color * 1.15f);
		Mesh.Indices.Append({I, I + 2, I + 1, I + 1, I + 2, I + 3, I + 2, I + 4, I + 3});
	}

	FVector AddMeadowBlade(FCoverMesh& Mesh, const FVector& Root, const FVector& Bend, const FVector& GroundNormal,
		double Height, double Width, const FLinearColor& Color, double Arch, double TipDrop, int32 Segments = 4)
	{
		const FVector Side(-Bend.Y, Bend.X, 0.);
		const FVector Tip = Root + Height * (Arch * Bend + (1. - TipDrop) * FVector::UpVector);
		for (int32 Slice = 0; Slice < Segments; ++Slice)
		{
			const double T = double(Slice) / Segments;
			const FVector Center = Root + Height * (T * T * Arch * Bend +
				(T - TipDrop * T * T * T) * FVector::UpVector);
			const double HalfWidth = Width * (1. - T) * (.64 + 1.12 * T);
			const FVector Normal = (GroundNormal + Bend * (.14 + T * .20)).GetSafeNormal();
			const float Light = FMath::Lerp(.54f, 1.08f, float(T));
			const double Wind = MeadowWindWeight(Height, T);
			const FVector Left = Center - Side * HalfWidth, Right = Center + Side * HalfWidth;
			const int32 I = Mesh.Add(Left, (Normal - Side * .17).GetSafeNormal(),
				Color * Light, Wind, FVector2D(2., T), FVector2D(Root - Left));
			Mesh.Add(Right, (Normal + Side * .19).GetSafeNormal(),
				Color * (Light * 1.09f), Wind, FVector2D(3., T), FVector2D(Root - Right));
			if (Slice > 0) Mesh.Indices.Append({I - 2, I, I - 1, I - 1, I, I + 1});
		}
		const int32 End = Mesh.Add(Tip, (GroundNormal + Bend * .37).GetSafeNormal(), Color * 1.18f,
			MeadowWindWeight(Height, 1.), FVector2D(2.5, 1.), FVector2D(Root - Tip));
		Mesh.Indices.Append({End - 2, End, End - 1});
		return Tip;
	}

	void AddGrassTurf(FCoverMesh* Mesh, FRandomStream& Random, const FVector& Root, const FVector& GroundNormal,
		const FCoverProfile& Profile, int32 Type, double Scale, double Angle, const FLinearColor& Color,
		float Growth, bool bDetailed)
	{
		// At distance a wider blade preserves the tuft silhouette with one triangle.
		const int32 CurvedLeaves = bDetailed ? 2 : 0;
		const int32 LeafCount = bDetailed ? (Type == 0x09 ? 4 : 6) : 3;
		const double Height = Profile.Height * Scale * FMath::Lerp(.62f, 1.92f, Growth);
		const double BladeWidth = Profile.Width * Scale * (bDetailed ? 1.35 : 2.1);
		for (int32 Leaf = 0; Leaf < LeafCount; ++Leaf)
		{
			const double Heading = Angle + Leaf * 2.399963 + Random.FRandRange(-.32f, .32f);
			const FVector Direction(FMath::Cos(Heading), FMath::Sin(Heading), 0.);
			const FVector Along = FVector::VectorPlaneProject(Direction, GroundNormal).GetSafeNormal();
			const FVector Foot = Root + Along * (Scale * Random.FRandRange(.022f, bDetailed ? .093f : .14f))
				- FVector::UpVector * (.021 * Scale);
			const FLinearColor BladeColor = FMath::Lerp(Color, FLinearColor(.29f, .26f, .105f),
				FMath::Square(Random.FRand()) * .46f) * Random.FRandRange(.82f, 1.19f);
			const double Width = BladeWidth * Random.FRandRange(.52f, 1.18f);
			if (bDetailed)
			{
				const bool bTall = Leaf < CurvedLeaves;
				const double Arch = Random.FRandRange(.29f, .93f);
				const double BladeHeight = Height * Random.FRandRange(bTall ? .92f : .34f, bTall ? 1.68f : .90f);
				if (Mesh)
					AddMeadowBlade(*Mesh, Foot, Direction, GroundNormal, BladeHeight,
						Width * (bTall ? .81 : .59), BladeColor, Arch, .34 * Arch, bTall ? 4 : 2);
				continue;
			}
			const FVector Side = FVector::CrossProduct(GroundNormal, Along);
			const FVector Tip = Foot + Along * (Height * Random.FRandRange(.48f, 1.10f))
				+ FVector::UpVector * (Height * Random.FRandRange(.34f, 1.12f));
			if (Mesh)
			{
				const FVector Normal = (GroundNormal + Along * .21).GetSafeNormal();
				const int32 I = Mesh->Add(Foot - Side * Width, Normal, BladeColor * .64f);
				Mesh->Add(Foot + Side * Width, Normal, BladeColor * .77f);
				Mesh->Add(Tip, Normal, BladeColor * 1.12f, MeadowWindWeight(Height, .84), {}, FVector2D(Foot - Tip));
				Mesh->Indices.Append({I, I + 2, I + 1});
			}
		}
	}

	void AddLegionsTurf(FCoverMesh& Mesh, const ACELegionsSky::FGrass& Grass, const FVector& Root,
		const FVector& Normal, const FVector& Bend, const FCoverProfile& Profile, const FLinearColor& Tint,
		double Scale, double Growth)
	{
		const FVector Along = FVector::VectorPlaneProject(Bend, Normal).GetSafeNormal();
		const FVector Side = FVector::CrossProduct(Normal, Along);
		const double Width = Scale * FMath::Lerp(.10, .15, Growth);
		const double Height = Profile.Height * Scale * FMath::Lerp(.72, 1.52, Growth);
		const FLinearColor Color = FMath::Lerp(FLinearColor::White, Tint * 3.1f, .31f);
		const int32 Start = Mesh.Positions.Num();
		for (int32 Index = 0; Index < Grass.Vertices.Num(); ++Index)
		{
			const FVector& V = Grass.Vertices[Index];
			const FVector Base = Root + Width * (V.X * Along + V.Y * Side);
			const FVector P = Base + Normal * (V.Z * Height) - FVector::UpVector * (.018 * Scale);
			// Channels 2–7 already identify the procedural grass, leaf and earth pigments.
			const FVector2D UV(8. + Grass.UVs[Index].X, Grass.UVs[Index].Y);
			Mesh.Add(P, Normal, Color, MeadowWindWeight(1.22 * Height, FMath::Min(V.Z / 1.33, 1.)),
				UV, FVector2D(Base - P));
		}
		for (int32 Index : Grass.Indices) Mesh.Indices.Add(Start + Index);
	}

	void AddMeadowStem(FCoverMesh& Mesh, FRandomStream& Random, const FVector& Root, const FVector& Bend,
		const FVector& Normal, double Scale, const FLinearColor& Green, bool bFlower, bool bDetailed)
	{
		const double Height = Random.FRandRange(.34f, .60f) * Scale;
		const double Lean = Random.FRandRange(.09f, .24f);
		const FVector Tip = AddMeadowBlade(Mesh, Root, Bend, Normal, Height, Scale * (bDetailed ? .0032 : .0055),
			Green, Lean, 0., bDetailed ? 3 : 2);
		const double TipWind = MeadowWindWeight(Height, 1.);
		const FVector Side(-Bend.Y, Bend.X, 0.);
		auto AddHead = [&](const FVector& P, const FVector& N, const FLinearColor& Color, double Wind)
		{
			return Mesh.Add(P, N, Color, Wind, {}, FVector2D(Root - P));
		};
		if (bFlower)
		{
			const FLinearColor Petal = Random.FRand() < .74f ? FLinearColor(.76f, .73f, .52f)
				: FLinearColor(.51f, .35f, .53f);
			const FVector FlowerNormal = (Normal + Bend * .42).GetSafeNormal();
			const FVector Along = FVector::CrossProduct(Side, FlowerNormal);
			const double Radius = Random.FRandRange(.026f, .036f) * Scale;
			const int32 Center = AddHead(Tip, FlowerNormal, FLinearColor(.57f, .34f, .065f), TipWind);
			for (int32 Petals = 0; Petals < 5; ++Petals)
			{
				const double Angle = Petals * (UE_TWO_PI / 5.);
				const FVector Forward = FMath::Cos(Angle) * Side + FMath::Sin(Angle) * Along;
				const FVector Across = FVector::CrossProduct(FlowerNormal, Forward);
				const FVector Rim = Tip + Radius * (.75 * Forward + .12 * FlowerNormal);
				const int32 Edge = AddHead(Rim - Radius * .29 * Across, FlowerNormal, Petal * .87f, TipWind);
				AddHead(Tip + Radius * (Forward + .17 * FlowerNormal), FlowerNormal, Petal, TipWind);
				AddHead(Rim + Radius * .29 * Across, FlowerNormal, Petal * .91f, TipWind);
				Mesh.Indices.Append({Center, Edge, Edge + 1, Center, Edge + 1, Edge + 2});
			}
			return;
		}
		const int32 Spikelets = bDetailed ? 5 : 3;
		const FLinearColor Seed = FMath::Lerp(FLinearColor(.42f, .34f, .132f),
			FLinearColor(.26f, .30f, .097f), Random.FRand());
		for (int32 Index = 0; Index < Spikelets; ++Index)
		{
			const FVector Node = Tip - FVector::UpVector * (Index * .018 * Scale);
			const FVector Branch = (Index % 2 ? Side : -Side) * (Scale * (.009 + Index * .004));
			const double Wind = MeadowWindWeight(Height, FMath::Clamp(1. - Index * .018 * Scale / Height, 0., 1.));
			const int32 I = AddHead(Node, Normal, Green, Wind);
			AddHead(Node + Branch * .8 + FVector::UpVector * (.010 * Scale), Normal, Seed, Wind);
			AddHead(Node + Branch + FVector::UpVector * (.037 * Scale), Normal, Seed * 1.21f, Wind);
			Mesh.Indices.Append({I, I + 1, I + 2});
		}
	}

	void AddFescue(FCoverMesh& Mesh, FRandomStream& Random, const FVector& Root, const FVector& Normal,
		double Scale, double Angle, const FLinearColor& Color)
	{
		const double Height = Scale * Random.FRandRange(.27f, .41f);
		for (int32 Leaf = 0; Leaf < 5; ++Leaf)
		{
			const double Heading = Angle + Leaf * 2.399963;
			const FVector Direction(FMath::Cos(Heading), FMath::Sin(Heading), 0.);
			AddMeadowBlade(Mesh, Root + FVector::VectorPlaneProject(Direction, Normal) * (.026 * Scale), Direction,
				Normal, Height * Random.FRandRange(.62f, 1.24f), Scale * Random.FRandRange(.0035f, .007f),
				Color * Random.FRandRange(.84f, 1.17f), Random.FRandRange(.57f, .91f), .21, 2);
		}
	}

	void AddRoundedLeaf(FCoverMesh& Mesh, const FVector& Root, const FVector& Along, const FVector& N,
		double Length, double Width, double Lift, const FLinearColor& Color, float Marking)
	{
		const FVector Side = FVector::CrossProduct(N, Along);
		const int32 I = Mesh.Add(Root + Along * (.43 * Length) + N * Lift, N, Color * (1.f + Marking), 0., {4.5, .43});
		// Round the outline around the lifted midrib.
		static const FVector2d Outline[] = {{0.,0.}, {.20,-.62}, {.47,-1.}, {.77,-.78}, {1.,0.},
			{.77,.78}, {.47,1.}, {.20,.62}};
		constexpr int32 EdgeCount = UE_ARRAY_COUNT(Outline);
		for (const FVector2d& Edge : Outline)
		{
			const FVector P = Root + Along * (Edge.X * Length) + Side * (Edge.Y * Width)
				+ N * (Lift * (.12 + .44 * Edge.X));
			Mesh.Add(P, (N + Side * (Edge.Y * .22)).GetSafeNormal(), Color * (.73 + .20 * Edge.X),
				0., {4.5 + .5 * Edge.Y, Edge.X});
		}
		for (int32 Edge = 0; Edge < EdgeCount; ++Edge)
			Mesh.Indices.Append({I, I + 1 + (Edge + 1) % EdgeCount, I + 1 + Edge});
	}

	void AddCloverLeaf(FCoverMesh& Mesh, const FVector& Root, const FVector& Along, const FVector& N,
		double Length, double Width, double Lift, const FLinearColor& Color)
	{
		const FVector Side = FVector::CrossProduct(N, Along);
		const FVector Center = Root + Along * (.43 * Length) + N * Lift;
		const int32 I = Mesh.Add(Center, N, Color * 1.04f, 0., {4.5, .43});
		// The rounded tip has a slight notch, and the margin curls down around the lifted rib.
		static const FVector2d Outline[] = {{0.,0.}, {.16,-.55}, {.34,-.88}, {.56,-1.}, {.79,-.82}, {.95,-.42},
			{.97,0.}, {.95,.42}, {.79,.82}, {.56,1.}, {.34,.88}, {.16,.55}};
		constexpr int32 Count = UE_ARRAY_COUNT(Outline);
		const double Heading = FMath::Atan2(Along.Y, Along.X);
		for (int32 Ring = 0; Ring < 2; ++Ring)
		{
			const double Radius = Ring == 0 ? .60 : 1.;
			for (int32 EdgeIndex = 0; EdgeIndex < Count; ++EdgeIndex)
			{
				const auto& Edge = Outline[EdgeIndex];
				const double X = FMath::Lerp(.43, Edge.X, Radius);
				const double Y = Edge.Y * Radius;
				const double Speckle = FMath::Sin(EdgeIndex * 12.36 + Heading + Ring * 4.3);
				const double Z = FMath::Lerp(1., .18 + .24 * Edge.X + .045 * Speckle, FMath::Square(Radius));
				const FVector P = Root + Along * (X * Length) + Side * (Y * Width) + N * (Z * Lift);
				const FVector Normal = (N + Side * (Y * .39) + Along * ((X - .43) * .25)).GetSafeNormal();
				Mesh.Add(P, Normal, Color * (.96 - .11 * Radius + .055 * Speckle), 0., {4.5 + .5 * Y, X});
			}
		}
		for (int32 Edge = 0; Edge < Count; ++Edge)
		{
			const int32 A = I + 1 + Edge, B = I + 1 + (Edge + 1) % Count;
			Mesh.Indices.Append({I, B, A, A, B, A + Count, B, B + Count, A + Count});
		}
		// Paint the central rib and its branching veins onto the curved leaflet.
		for (const int32 Target : {0, 6, 4, 8})
		{
			const FVector End = FMath::Lerp(Center, Mesh.Positions[I + 1 + Target], .91);
			const FVector Start = FMath::Lerp(Center, End, Target == 0 || Target == 6 ? 0. : .15);
			const FVector Across = FVector::CrossProduct(N, End - Start).GetSafeNormal() *
				(Length * (Target == 0 || Target == 6 ? .012 : .008));
			const FVector Offset = N * (Length * .006);
			const FLinearColor Vein = Color * (Target == 0 || Target == 6 ? 1.23f : 1.14f);
			const int32 J = Mesh.Add(Start - Across + Offset, N, Vein);
			Mesh.Add(Start + Across + Offset, N, Vein);
			Mesh.Add(End - Across * .38 + Offset, N, Color * .99f);
			Mesh.Add(End + Across * .38 + Offset, N, Color * .99f);
			Mesh.Indices.Append({J, J + 2, J + 1, J + 1, J + 2, J + 3});
		}
	}

	void AddLeaf(FCoverMesh& Mesh, const FVector& Root, const FVector& Along, const FVector& N,
		double Length, double Width, double Lift, const FLinearColor& Color)
	{
		const FVector Side = FVector::CrossProduct(N, Along).GetSafeNormal();
		const FVector Rim = Root + Along * (Length * .45) + N * (Lift * .36);
		const FVector Ridge = Root + Along * (Length * .56) + N * Lift;
		const FVector LeftNormal = (N - Side * .47).GetSafeNormal();
		const FVector RightNormal = (N + Side * .47).GetSafeNormal();
		const int32 I = Mesh.Add(Root, N, Color * .51f);
		Mesh.Add(Rim - Side * Width, LeftNormal, Color * .83f);
		Mesh.Add(Ridge, N, Color);
		Mesh.Add(Rim + Side * (Width * .74), RightNormal, Color * .68f);
		Mesh.Add(Root + Along * Length + N * (Lift * .18), N, Color * .75f);
		Mesh.Indices.Append({I, I + 2, I + 1, I, I + 3, I + 2,
			I + 2, I + 4, I + 1, I + 2, I + 3, I + 4});
	}

	bool SampleDebrisGround(const FACEBuiltLandblockMesh& Land, ACEOutdoorVegetation::FGroundSampler& Sampler,
		const FVector2D& Position, float Scale, FVector& Root, FVector& Up, bool bDrySoil = false)
	{
		if (Position.X <= .22 || Position.Y <= .22 || Position.X >= BlockSize - .22 || Position.Y >= BlockSize - .22)
			return false;
		const FVector2D Cell = Position / CellSize;
		const int32 X = int32(Cell.X), Y = int32(Cell.Y);
		const auto* DebrisGround = Sampler.GetTile(X, Y);
		if (!DebrisGround) return false;
		const FVector4f W = DebrisGround->SampleWeights(Cell.X - X, Cell.Y - Y);
		float Suitable = 0.f;
		for (int32 I = 0; I < 4; ++I)
		{
			const int32 Type = DebrisGround->Types[I];
			if (IsGrass(Type) || Type == 0x08 || Type == 0x15 || (!bDrySoil && Type == 0x1C)) Suitable += W[I];
		}
		if (W.X + W.Y + W.Z + W.W < .90f || Suitable < (bDrySoil ? .93f : .86f) ||
			FACELandblockMeshBuilder::GetWaterDepthAc(Land, Position.X, Position.Y) > .02f) return false;
		if (bDrySoil)
		{
			const FLinearColor Paint = DebrisGround->SampleColor(Cell.X - X, Cell.Y - Y);
			if (Paint.G > 1.12f * Paint.R) return false;
		}
		float Elevation = 0.f;
		FVector Normal;
		if (!FACELandblockMeshBuilder::SampleHeightAc(Land, Position.X, Position.Y, Elevation, &Normal) ||
			Normal.Z < (bDrySoil ? .88 : .72)) return false;
		Root = FACEPosition::AceVectorToUnreal(FVector(Position.X, Position.Y, Elevation), Scale);
		Up = FACEPosition::AceVectorToUnreal(Normal).GetSafeNormal();
		return true;
	}

	void RegisterDebris(AACELandblockActor& Block, const FCoverMesh& Mesh, FName Tag)
	{
		if (Mesh.Indices.IsEmpty()) return;
		auto* Component = NewObject<UProceduralMeshComponent>(&Block, NAME_None, RF_Transient);
		Component->ComponentTags.Add(Tag);
		Component->SetupAttachment(Block.GetRootComponent());
		Component->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Component->SetGenerateOverlapEvents(false);
		Component->SetCanEverAffectNavigation(false);
		Component->SetCastShadow(false);
		Component->SetCullDistance(80.f * Block.WorldScale);
		Component->SetMaterial(0, GetCoverMaterial(true));
		Component->CreateMeshSection_LinearColor(0, Mesh.Positions, Mesh.Indices, Mesh.Normals, Mesh.UVs, Mesh.Colors, {}, false, false);
		Component->RegisterComponent();
	}

	void AddSoilPebble(FCoverMesh& Mesh, FRandomStream& Random, const FVector& Root, const FVector& Up,
		const FVector& Direction, double Radius)
	{
		const FVector Side = FVector::CrossProduct(Up, Direction);
		const FLinearColor Stone = FMath::Lerp(FLinearColor(.137f, .113f, .088f),
			FLinearColor(.30f, .291f, .252f), Random.FRand());
		const int32 Center = Mesh.Add(Root + Up * (Radius * Random.FRandRange(.32f, .62f)), Up, Stone);
		constexpr int32 Sides = 6;
		for (int32 Index = 0; Index < Sides; ++Index)
		{
			const double Angle = UE_TWO_PI * Index / Sides;
			const FVector Radial = FMath::Cos(Angle) * Direction + .76 * FMath::Sin(Angle) * Side;
			const FVector Rim = Root + Radial * Radius * Random.FRandRange(.72f, 1.19f);
			Mesh.Add(Rim, (Up + Radial * .65).GetSafeNormal(), Stone * Random.FRandRange(.64f, .93f));
			Mesh.Indices.Append({Center, Center + 1 + (Index + 1) % Sides, Center + 1 + Index});
		}
	}

	void AddTwig(FCoverMesh& Mesh, const FVector& Root, const FVector& Up, const FVector& Along, double Length, double Width)
	{
		const FVector Side = FVector::CrossProduct(Up, Along);
		const FLinearColor Bark(.179f, .098f, .052f);
		const FVector Mid = Root + Along * (.52 * Length) + Up * (Width * .32);
		const int32 I = Mesh.Add(Root - Side * Width, Up, Bark * .73f, 0., {2., 0.});
		Mesh.Add(Root + Side * Width, Up, Bark * 1.09f, 0., {3., 0.});
		Mesh.Add(Mid - Side * Width * .58, Up, Bark, 0., {2., .52});
		Mesh.Add(Mid + Side * Width * .64, Up, Bark * 1.20f, 0., {3., .52});
		Mesh.Add(Root + Along * Length + Side * (.75 * Width), Up, Bark * .77f, 0., {2.5, 1.});
		Mesh.Add(Mid + Along * (Width * .7), Up, Bark * .91f, 0., {2., .52});
		Mesh.Add(Mid + (Along * .25 + Side * .30) * Length, Up, Bark * .94f, 0., {2.5, .82});
		Mesh.Indices.Append({I, I + 2, I + 1, I + 1, I + 2, I + 3, I + 2, I + 4, I + 3, I + 3, I + 6, I + 5});
	}

	void BuildLeafLitter(AACELandblockActor& Block, UACEDatSubsystem& Dat, const FACEBuiltLandblockMesh& Land,
		ACEOutdoorVegetation::FGroundSampler& Sampler)
	{
		TArray<FACEDatRegionSceneryItem> Trees;
		Dat.CollectRegionScenery(Block.LandblockId, Block.WorldScale, Trees);
		if (const auto Info = Dat.GetLandblockInfo(Block.LandblockId))
			for (const auto& Stab : Info->Objects)
				Trees.Add({Stab.Id, FVector(Stab.Origin), FQuat::Identity, 1.f});

		FCoverMesh Mesh, Clusters;
		for (const auto& Tree : Trees)
		{
			// Only confirmed stock canopy assets shed litter.
			const bool bBroadleaf = Tree.SetupId == ACEOutdoorStudy::BroadleafSetup;
			if (!bBroadleaf && Tree.SetupId != ACEOutdoorStudy::TreeSetup && Tree.SetupId != 0x020002D3u &&
				Tree.SetupId != 0x020002D8u && Tree.SetupId != 0x020002D9u) continue;
			if (Mesh.Indices.Num() > 45000) break;
			const FVector SeedPoint = Tree.OriginAc * 100.;
			const uint32 Seed = HashCombineFast(HashCombineFast(Block.LandblockId, Tree.SetupId),
				HashCombineFast(GetTypeHash(FMath::RoundToInt(SeedPoint.X)), GetTypeHash(FMath::RoundToInt(SeedPoint.Y))));
			FRandomStream Random{int32(Seed)};
			const double Spread = FMath::Clamp(double(Tree.Scale), .60, 1.50);
			for (int32 Item = 0; Item < 176; ++Item)
			{
				const double Angle = Random.FRandRange(0.f, float(UE_TWO_PI));
				const double Radius = FMath::Lerp(.75 * Spread + .37, 5.8 * Spread,
					FMath::Square(double(Random.FRand())));
				const double X = Tree.OriginAc.X + FMath::Cos(Angle) * Radius;
				const double Y = Tree.OriginAc.Y + FMath::Sin(Angle) * Radius;
				if (X <= .15 || Y <= .15 || X >= BlockSize - .15 || Y >= BlockSize - .15) continue;
				const int32 CellX = int32(X / CellSize), CellY = int32(Y / CellSize);
				const auto* LitterGround = Sampler.GetTile(CellX, CellY);
				if (!LitterGround) continue;
				const FVector4f Weights = LitterGround->SampleWeights(X / CellSize - CellX, Y / CellSize - CellY);
				float Suitable = 0.f;
				for (int32 I = 0; I < 4; ++I)
					if (IsGrass(LitterGround->Types[I]) || LitterGround->Types[I] == 0x15 || LitterGround->Types[I] == 0x1C)
						Suitable += Weights[I];
				if (Suitable < .86f || FACELandblockMeshBuilder::GetWaterDepthAc(Land, X, Y) > .035f) continue;
				float Height = 0.f;
				FVector Normal;
				if (!FACELandblockMeshBuilder::SampleHeightAc(Land, X, Y, Height, &Normal) || Normal.Z < .68) continue;
				const FVector N = FACEPosition::AceVectorToUnreal(Normal, 1.f).GetSafeNormal();
				const double Yaw = Random.FRandRange(0.f, float(UE_TWO_PI));
				const FVector Along = FVector::VectorPlaneProject(FVector(FMath::Cos(Yaw), FMath::Sin(Yaw), 0.), N).GetSafeNormal();
				const FVector Root = FACEPosition::AceVectorToUnreal(FVector(X, Y, Height), Block.WorldScale)
					+ N * (Block.WorldScale * .021);
				const FLinearColor Dry = FMath::Lerp(FLinearColor(.20f, .074f, .027f),
					FLinearColor(.52f, .265f, .076f), Random.FRand());
				const bool bLeaf = bBroadleaf || Random.FRand() < .28f;
				if (bLeaf)
				{
					const double Size = Random.FRandRange(.070f, .153f) * Block.WorldScale;
					AddRoundedLeaf(Mesh, Root, Along, N, Size, Size * Random.FRandRange(.27f, .40f),
						Size * Random.FRandRange(.08f, .23f), Dry, .15f);
					// Each original leaf patch gets its own bounded scatter so later trees
					// in the stock placement list receive the same treatment.
					{
						FRandomStream Debris{int32(HashCombineFast(Seed, uint32(Item)))};
						const int32 Count = Debris.RandRange(4, 6);
						for (int32 Piece = 0; Piece < Count; ++Piece)
						{
							const double Heading = Debris.FRandRange(0.f, float(UE_TWO_PI));
							const double Offset = Debris.FRandRange(.045f, .34f);
							const FVector2D Where(X + Offset * FMath::Cos(Heading), Y + .69 * Offset * FMath::Sin(Heading));
							FVector Ground, Up;
							if (!SampleDebrisGround(Land, Sampler, Where, Block.WorldScale, Ground, Up)) continue;
							const FVector Turn = FVector::VectorPlaneProject(
								FVector(FMath::Sin(Heading + .41), FMath::Cos(Heading + .41), 0.), Up).GetSafeNormal();
							const double S = Block.WorldScale;
							if (Piece == 0)
								AddTwig(Clusters, Ground + Up * (.018 * S), Up, Turn,
									S * Debris.FRandRange(.13f, .29f), S * Debris.FRandRange(.0028f, .0065f));
							else if (Piece <= 2)
								AddSoilPebble(Clusters, Debris, Ground + Up * (.009 * S), Up, Turn,
									S * Debris.FRandRange(.012f, .034f));
							else
							{
								const double LeafSize = S * Debris.FRandRange(.038f, .126f);
								const FLinearColor Fallen = FMath::Lerp(FLinearColor(.19f, .102f, .047f),
									FLinearColor(.43f, .187f, .069f), Debris.FRand());
								AddRoundedLeaf(Clusters, Ground + Up * (.020 * S), Turn, Up, LeafSize,
									LeafSize * Debris.FRandRange(.23f, .45f), LeafSize * Debris.FRandRange(.11f, .28f), Fallen, .13f);
							}
						}
					}
					continue;
				}
				const FVector Side = FVector::CrossProduct(N, Along);
				for (int32 Needle = 0; Needle < 3; ++Needle)
				{
					const double Scale = Block.WorldScale;
					const FVector Base = Root + Along * (Needle * .011 * Scale);
					const FVector Tip = Base + Scale * (Along * Random.FRandRange(.024f, .067f) +
						Side * Random.FRandRange(-.023f, .023f) + N * .007);
					const int32 I = Mesh.Add(Base - Side * (.0012 * Scale), N, Dry * .76f, 0., {2., 0.});
					Mesh.Add(Base + Side * (.0012 * Scale), N, Dry, 0., {3., 0.});
					Mesh.Add(Tip, N, Dry * 1.18f, 0., {2.5, 1.});
					Mesh.Indices.Append({I, I + 2, I + 1});
				}
			}
		}
		RegisterDebris(Block, Mesh, LitterTag);
		RegisterDebris(Block, Clusters, SoilScatterTag);
	}

	void BuildAntMounds(AACELandblockActor& Block, const FACEBuiltLandblockMesh& Land,
		ACEOutdoorVegetation::FGroundSampler& Sampler)
	{
		FCoverMesh Mounds;
		FRandomStream Nests{int32(HashCombineFast(Block.LandblockId, 0x3a1b92c7u))};
		constexpr int32 Grid = 16;
		const double Scale = Block.WorldScale;
		for (int32 X = 0; X < Grid; ++X)
			for (int32 Y = 0; Y < Grid; ++Y)
			{
				const FVector2D Where = FVector2D(X + Nests.FRandRange(.08f, .92f),
					Y + Nests.FRandRange(.08f, .92f)) * (BlockSize / Grid);
				if (Nests.FRand() > .46f) continue;
				FVector Ground, Up;
				if (!SampleDebrisGround(Land, Sampler, Where, Block.WorldScale, Ground, Up, true)) continue;
				const double Radius = Scale * FMath::Lerp(.055, .184, FMath::Square(double(Nests.FRand())));
				const double Rise = Radius * Nests.FRandRange(.23f, .46f);
				const FLinearColor Earth = FMath::Lerp(FLinearColor(.14f, .073f, .033f),
					FLinearColor(.31f, .187f, .102f), Nests.FRand());
				const FVector East = FVector::CrossProduct(FVector::RightVector, Up).GetSafeNormal();
				const FVector North = FVector::CrossProduct(Up, East);
				const FVector Root = Ground + Up * (.009 * Scale);
				const int32 Pit = Mounds.Add(Root + Up * (Rise * .41), Up, Earth * .11f);
				constexpr int32 Sides = 10;
				for (int32 Side = 0; Side < Sides; ++Side)
				{
					const double Angle = UE_TWO_PI * Side / Sides;
					const FVector Radial = East * FMath::Cos(Angle) + .8 * North * FMath::Sin(Angle);
					const FVector Offset = Radial * Radius * Nests.FRandRange(.73f, 1.22f);
					const float Mottle = Nests.FRandRange(.72f, 1.20f);
					const double Across = double(Side) / Sides;
					Mounds.Add(Root + Offset, (Up + Radial * .32).GetSafeNormal(),
						Earth * (.77f * Mottle), 0., {6.0 + Across, .02});
					Mounds.Add(Root + Offset * .55 + Up * (Rise * .62), (Up + Radial * .46).GetSafeNormal(),
						Earth * Mottle, 0., {6.0 + Across, .51});
					Mounds.Add(Root + Offset * .21 + Up * (Rise * Nests.FRandRange(.84f, 1.13f)),
						(Up - Radial * .46).GetSafeNormal(), Earth * (.98f * Mottle), 0., {6.0 + Across, .84});
					const int32 A = Pit + 1 + Side * 3, B = Pit + 1 + ((Side + 1) % Sides) * 3;
					Mounds.Indices.Append({A, B, A + 1, A + 1, B, B + 1, A + 1, B + 1, A + 2,
						A + 2, B + 1, B + 2, A + 2, B + 2, Pit});
				}
			}
		RegisterDebris(Block, Mounds, NestTag);
	}

	void AddMoss(FCoverMesh& Mesh, FRandomStream& Random, const FVector& Root, const FVector& Axis,
		const FVector& N, double Radius, double Rise, const FLinearColor& Color)
	{
		const FVector Side = FVector::CrossProduct(N, Axis).GetSafeNormal();
		const int32 I = Mesh.Add(Root + N * Rise, N, Color);
		for (int32 Lobe = 0; Lobe < 5; ++Lobe)
		{
			const double Angle = Lobe * (UE_TWO_PI / 5.);
			const FVector Direction = Axis * FMath::Cos(Angle) + Side * (.73 * FMath::Sin(Angle));
			const double Edge = Radius * Random.FRandRange(.63f, 1.16f);
			Mesh.Add(Root + Direction * Edge, (N + Direction * .44).GetSafeNormal(),
				Color * Random.FRandRange(.50f, .82f));
			Mesh.Indices.Append({I, I + 1 + (Lobe + 1) % 5, I + 1 + Lobe});
		}
	}

	UProceduralMeshComponent* BuildCell(AACELandblockActor& Block, const FACEBuiltLandblockMesh& Land,
		const ACEOutdoorVegetation::FGroundTile& GroundTile, int32 CellX, int32 CellY, bool bDetailedGrass, bool bDetailedClover)
	{
		const FCoverProfile Cover[4] = {CoverProfile(GroundTile.Types[0]), CoverProfile(GroundTile.Types[1]),
			CoverProfile(GroundTile.Types[2]), CoverProfile(GroundTile.Types[3])};
		if (Cover[0].Density + Cover[1].Density + Cover[2].Density + Cover[3].Density <= 0.f) return nullptr;

		FCoverMesh Mesh;
		FCoverMesh Meadow[3];
#if WITH_DEV_AUTOMATION_TESTS
		static const bool bCaptureMeadow = FParse::Param(FCommandLine::Get(), TEXT("ACEOutdoorMeadowCloseup"));
#else
		constexpr bool bCaptureMeadow = false;
#endif
		const double Scale = Block.WorldScale;
		const double WorldX = double(Land.LandblockId >> 24) * BlockSize + CellX * CellSize;
		const double WorldY = double((Land.LandblockId >> 16) & 255u) * BlockSize + CellY * CellSize;
		FRandomStream Random(int32(Land.LandblockId ^ uint32((CellX * CellDim + CellY + 1) * 0x1F123BB5u)));
		FRandomStream AccentRandom(Random.GetInitialSeed() ^ 0x26eb78a1);
		// Stratify tuft locations so lush areas fill evenly while the authored blends
		// and world-space variation retain bare patches between pockets of growth.
		const bool bGrassCell = IsGrass(GroundTile.Types[0]) || IsGrass(GroundTile.Types[1]) ||
			IsGrass(GroundTile.Types[2]) || IsGrass(GroundTile.Types[3]);
		const auto* ImportedGrass = bGrassCell && GetLegionsGrassAtlas() ? LegionsGrass() : nullptr;
		const bool bImportedOnly = !WITH_EDITOR || !ACEOutdoorStudy::IsGroundStudy();
		bool bUsedImportedGrass = false;
		const int32 CandidateDim = bGrassCell ? (bDetailedGrass ? 90 : 64) : 56;
		const float CandidateCompensation = FMath::Square(56.f / CandidateDim);
		for (int32 Y = 0; Y < CandidateDim; ++Y)
		{
			for (int32 X = 0; X < CandidateDim; ++X)
			{
				const float U = (X + Random.FRand()) / CandidateDim;
				const float V = (Y + Random.FRand()) / CandidateDim;
				const float OffsetX = U * CellSize, OffsetY = V * CellSize;
				const double Px = WorldX + OffsetX, Py = WorldY + OffsetY;
				const float Growth = float(.52 + .23 * FMath::Sin(Px * .73 + FMath::Sin(Py * .54)) +
					.19 * FMath::Cos(Py * .58 - FMath::Sin(Px * .32)) + .06 * FMath::Sin((Px + Py) * 1.87));
				const FVector4f Coverage = GroundTile.SampleWeights(U, V);
				const FLinearColor Ground = GroundTile.SampleColor(U, V);
				const float Greenness = (Ground.G - Ground.R) / (.03f + Ground.G + Ground.R);
				const float GrassPaint = FMath::SmoothStep(-.08f, .15f, Greenness);
				float Chance = Random.FRand();
				int32 Layer = INDEX_NONE;
				for (int32 Index = 0; Index < 4; ++Index)
				{
					const int32 TerrainTypeId = GroundTile.Types[Index];
					float Probability = GrowthProbability(TerrainTypeId, Growth);
					if (IsGrass(TerrainTypeId))
					{
						const float BareGround = TerrainTypeId == 0x09 ? .14f : .77f;
						Probability *= FMath::Lerp(BareGround, 1.f, GrassPaint);
					}
					else Probability *= CandidateCompensation;
					Chance -= Coverage[Index] * Cover[Index].Density * Probability;
					if (Chance < 0.f)
					{
						Layer = Index;
						break;
					}
				}
				if (Layer == INDEX_NONE) continue;

				const float LocalX = CellX * CellSize + OffsetX, LocalY = CellY * CellSize + OffsetY;
				float Elevation = 0.f;
				FVector GroundNormal;
				if (!FACELandblockMeshBuilder::SampleHeightAc(Land, LocalX, LocalY, Elevation, &GroundNormal) ||
					GroundNormal.Z < .66 || FACELandblockMeshBuilder::GetWaterDepthAc(Land, LocalX, LocalY) > .11f) continue;
				GroundNormal.X *= -1.;
				const FVector Root(-LocalX * Scale, LocalY * Scale, Elevation * Scale);
				const FCoverProfile& Profile = Cover[Layer];
				const int32 Type = GroundTile.Types[Layer];
				const FLinearColor Color = FMath::Lerp(Ground, Profile.Tint, .28f) * Random.FRandRange(.75f, 1.19f);
				const double Angle = Random.FRandRange(0.f, float(UE_TWO_PI));
				const FVector Bend(FMath::Cos(Angle), FMath::Sin(Angle), 0.);
				if (IsGrass(Type))
				{
					const float MeadowGrowth = FMath::Clamp(.5f + FMath::PerlinNoise2D(FVector2D(Px * .15, Py * .15))
						+ .38f * (Growth - .5f), 0.f, 1.f);
					const float Dryness = FMath::SmoothStep(.48f, .80f,
						.5f + FMath::PerlinNoise2D(FVector2D(Px * .086 + 51., Py * .086 - 23.)));
					const FLinearColor Grass = FMath::Lerp(FMath::Lerp(Ground, Profile.Tint, .72f),
						FLinearColor(.31f, .272f, .106f), Dryness * .52f)
						* FMath::Lerp(.85f, 1.28f, MeadowGrowth);
					// Keep the same random stream so the AC1 acceptance grid, including
					// the bare patches and terrain transitions, matches both styles.
					AddGrassTurf(ImportedGrass ? nullptr : &Mesh, Random, Root, GroundNormal, Profile, Type,
						Scale, Angle, Grass, MeadowGrowth, bDetailedGrass);
					if (ImportedGrass)
					{
						AddLegionsTurf(Mesh, *ImportedGrass, Root, GroundNormal, Bend, Profile, Grass, Scale, MeadowGrowth);
						bUsedImportedGrass = true;
					}
					if (bImportedOnly) continue;
					const float Stems = AccentRandom.FRand();
					const float Flowers = FMath::SmoothStep(.43f, .72f,
						.5f + FMath::PerlinNoise2D(FVector2D(Px * .38 - 17., Py * .38 + 29.)));
					const bool bFlower = bDetailedGrass && Stems < Flowers * .078f * (1.f - Dryness);
					if (bFlower || Stems > 1.f - FMath::Lerp(.017f, .105f, Dryness))
						AddMeadowStem(Mesh, AccentRandom, Root, Bend, GroundNormal, Scale, Grass, bFlower, bDetailedGrass);
					if (!bDetailedGrass) continue;
					const float Accent = AccentRandom.FRand();
					const float Patch = float(.5 + .28 * FMath::Sin(Px * .62 + FMath::Sin(Py * .33)) +
						.22 * FMath::Cos(Py * .72 - Px * .19));
					if (Accent < .12f * FMath::SmoothStep(.44f, .85f, Patch))
						AddFescue(bCaptureMeadow ? Meadow[0] : Mesh, AccentRandom, Root, GroundNormal, Scale, Angle,
							FMath::Lerp(Grass, FLinearColor(.117f, .154f, .078f), .40f));
					else if (Accent > 1.f - .12f * FMath::SmoothStep(.12f, .49f, Patch))
					{
						const bool bClover = AccentRandom.FRand() < .77f;
						FCoverMesh& HerbMesh = bCaptureMeadow ? Meadow[bClover ? 1 : 2] : Mesh;
						const FVector Axis = FVector::VectorPlaneProject(Bend, GroundNormal).GetSafeNormal();
						const FVector Side = FVector::CrossProduct(GroundNormal, Axis);
						const FLinearColor LeafColor = FMath::Lerp(Grass, bClover ? FLinearColor(.105f, .176f, .068f)
							: FLinearColor(.105f, .144f, .056f), .54f);
						const double Size = Scale * AccentRandom.FRandRange(.76f, 1.22f);
						const FVector Crown = Root + FVector::UpVector * (bClover ? .10 * Size : .025 * Size);
						const int32 Leaves = bClover ? 3 : 5;
						for (int32 Leaf = 0; Leaf < Leaves; ++Leaf)
						{
							const double Heading = Leaf * (UE_TWO_PI / Leaves) + AccentRandom.FRandRange(-.14f, .14f);
							const FVector Direction = Axis * FMath::Cos(Heading) + Side * FMath::Sin(Heading);
							if (bClover && bDetailedClover)
								AddCloverLeaf(HerbMesh, Crown, Direction, GroundNormal, Size * .082, Size * .034, Size * .023, LeafColor);
							else if (bClover)
								AddRoundedLeaf(HerbMesh, Crown, Direction, GroundNormal, Size * .082, Size * .034, Size * .023, LeafColor, .04f);
							else
								AddRoundedLeaf(HerbMesh, Crown, Direction, GroundNormal, Size * .20, Size * .038, Size * .074, LeafColor, .06f);
						}
						if (bClover)
							AddBlade(HerbMesh, Root, Bend, GroundNormal, .101 * Size, .003 * Size, LeafColor, 0.);
					}
					continue;
				}
				if (bImportedOnly) continue;
				const FVector Axis = FVector::VectorPlaneProject(Bend, GroundNormal).GetSafeNormal();

				if (Type == 0x1C || Type == 0x1D)
				{
					AddMoss(Mesh, Random, Root - GroundNormal * (.013 * Scale), Axis, GroundNormal,
						Profile.Width * Scale * Random.FRandRange(.64f, 1.22f),
						Profile.Height * Scale * Random.FRandRange(.61f, 1.28f), Color * 1.05f);
					continue;
				}

				if (Type == 0x15 && Random.FRand() < .88f)
				{
					AddLeaf(Mesh, Root - GroundNormal * (.007 * Scale), Axis, GroundNormal,
						Scale * Random.FRandRange(.13f, .33f), Scale * Random.FRandRange(.029f, .079f),
						Scale * Random.FRandRange(.026f, .073f), Color);
					continue;
				}

				const int32 BladeCount = Type == 0x04 ? 3 : 2;
				for (int32 Blade = 0; Blade < BladeCount; ++Blade)
				{
					const double Direction = Angle + Blade * 2.23 + Random.FRandRange(-.54f, .54f);
					const FVector Lean(FMath::Cos(Direction), FMath::Sin(Direction), 0.);
					const FVector Offset = Lean * Random.FRandRange(.016f, .064f);
					FACELandblockMeshBuilder::SampleHeightAc(Land, LocalX - Offset.X, LocalY + Offset.Y, Elevation);
					const FVector Foot = FVector(Root.X + Scale * Offset.X, Root.Y + Scale * Offset.Y, (Elevation - .018) * Scale);
					AddBlade(Mesh, Foot, Lean, GroundNormal,
						Profile.Height * Scale * Random.FRandRange(.49f, 1.28f),
						Profile.Width * Scale * Random.FRandRange(.68f, 1.28f), Color * Random.FRandRange(.82f, 1.12f));
				}
			}
		}
		if (Mesh.Indices.IsEmpty()) return nullptr;

		auto* Component = NewObject<UProceduralMeshComponent>(&Block, NAME_None, RF_Transient);
		Component->ComponentTags.Add(VegetationTag);
		if (bUsedImportedGrass) Component->ComponentTags.Add(TEXT("ACEAC2Grass"));
		Component->SetupAttachment(Block.GetRootComponent());
		Component->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Component->SetGenerateOverlapEvents(false);
		Component->SetCanEverAffectNavigation(false);
		Component->SetCastShadow(false);
		Component->SetCullDistance((bGrassCell ? GrassReleaseDistance + CellSize : 58.) * Block.WorldScale);
		auto* Material = bImportedOnly ? GetLegionsGrassMaterial() : GetCoverMaterial(bGrassCell);
		if (bGrassCell)
			if (auto* Footprints = Block.GetWorld()->GetSubsystem<UACEMeadowFootprints>())
				Material = Footprints->GetMaterial(Material);
		Component->SetMaterial(0, Material);
		Component->CreateMeshSection_LinearColor(0, Mesh.Positions, Mesh.Indices, Mesh.Normals, Mesh.UVs, Mesh.RootOffsets,
			{}, {}, Mesh.Colors, {}, false, false);
		if (bCaptureMeadow)
		{
			for (int32 Kind = 0; Kind < 3; ++Kind)
			{
				const FCoverMesh& Plants = Meadow[Kind];
				if (Plants.Indices.IsEmpty()) continue;
				Component->SetMaterial(Kind + 1, Component->GetMaterial(0));
				Component->CreateMeshSection_LinearColor(Kind + 1, Plants.Positions, Plants.Indices, Plants.Normals,
					Plants.UVs, Plants.RootOffsets, {}, {}, Plants.Colors, {}, false, false);
			}
		}
		Component->RegisterComponent();
		return Component;
	}

	double BoundsDistanceSquared(const FVector& View, int32 X, int32 Y, double Size)
	{
		const double DX = View.X - FMath::Clamp(View.X, X * Size, (X + 1) * Size);
		const double DY = View.Y - FMath::Clamp(View.Y, Y * Size, (Y + 1) * Size);
		return DX * DX + DY * DY;
	}
}

FVector4f ACEOutdoorVegetation::FGroundTile::SampleWeights(float U, float V) const
{
	return SampleTile<FVector4f>(Weights, TileSize, TileSize, U, V, [](const FColor& C)
	{
		return FVector4f(C.R, C.G, C.B, C.A) * (1.f / 255.f);
	});
}

FLinearColor ACEOutdoorVegetation::FGroundTile::SampleColor(float U, float V) const
{
	return SampleTile<FLinearColor>(SharedColors ? *SharedColors : OwnedColors, ColorWidth, ColorHeight, U, V, [](const FColor& C)
	{
		return FLinearColor::FromSRGBColor(C);
	});
}

ACEOutdoorVegetation::FGroundSampler::FGroundSampler(UACEDatSubsystem& Dat, const FACEBuiltLandblockMesh& InLand)
	: Builder(Dat.GetPortalDat(), nullptr, Dat.GetTextureResolver()), Land(InLand)
{
	for (const FACEBuiltLandblockSection& Section : Land.Sections)
	{
		if (Section.HasBakedTexture()) Sections.Add(Section.PCode, &Section);
	}
}

const ACEOutdoorVegetation::FGroundTile* ACEOutdoorVegetation::FGroundSampler::GetTile(int32 CellX, int32 CellY)
{
	if (!Land.bHasTerrain || CellX < 0 || CellY < 0 || CellX >= CellDim || CellY >= CellDim) return nullptr;
	const uint16 A = TerrainCorner(Land, CellX, CellY), B = TerrainCorner(Land, CellX + 1, CellY);
	const uint16 C = TerrainCorner(Land, CellX + 1, CellY + 1), D = TerrainCorner(Land, CellX, CellY + 1);
	const uint32 Code = FACELandblockMeshBuilder::GetPalCode(A & 3, B & 3, C & 3, D & 3,
		TerrainType(A), TerrainType(B), TerrainType(C), TerrainType(D));
	if (const FGroundTile* Cached = Tiles.Find(Code)) return Cached->ColorWidth > 0 ? Cached : nullptr;

	FGroundTile& GroundTile = Tiles.Add(Code);
	FLinearColor Types;
	if (!Builder.BakeGroundSurfaceWeights(Code, GroundTile.Weights, Types, TileSize) || GroundTile.Weights.Num() != TileSize * TileSize)
	{
		return nullptr;
	}
	GroundTile.Types[0] = int32(Types.R);
	GroundTile.Types[1] = int32(Types.G);
	GroundTile.Types[2] = int32(Types.B);
	GroundTile.Types[3] = int32(Types.A);
	if (const auto* Section = Sections.Find(Code))
	{
		const FACEBuiltLandblockSection& Paint = **Section;
		GroundTile.ColorWidth = Paint.BakeWidth;
		GroundTile.ColorHeight = Paint.BakeHeight;
		if (!Paint.SharedBake)
		{
			GroundTile.SharedColors = &Paint.BakedPixels;
		}
		else if (!Paint.SharedBake->Pixels.IsEmpty())
		{
			GroundTile.SharedColors = &Paint.SharedBake->Pixels;
		}
		else
		{
			// A packed 128px mip preserves the stock colors around the clump while
			// avoiding a full-resolution unpack for each palette in a rock batch.
			int32 Mip = 0;
			while (FMath::Max(GroundTile.ColorWidth, GroundTile.ColorHeight) > 128 &&
				Paint.SharedBake->UploadMips.IsValidIndex(Mip + 1))
			{
				++Mip;
				GroundTile.ColorWidth = FMath::Max(1, GroundTile.ColorWidth / 2);
				GroundTile.ColorHeight = FMath::Max(1, GroundTile.ColorHeight / 2);
			}
			GroundTile.OwnedColors.SetNumUninitialized(GroundTile.ColorWidth * GroundTile.ColorHeight);
			if (!Paint.SharedBake->CopyMip(Mip, GroundTile.OwnedColors.GetData(), int64(GroundTile.OwnedColors.Num()) * sizeof(FColor)))
			{
				GroundTile.OwnedColors.Reset();
			}
		}
	}
	else
	{
		Builder.BakePCode(Code, GroundTile.OwnedColors, GroundTile.ColorWidth, GroundTile.ColorHeight);
	}
	const int32 ColorCount = GroundTile.SharedColors ? GroundTile.SharedColors->Num() : GroundTile.OwnedColors.Num();
	if (!ColorCount || ColorCount != GroundTile.ColorWidth * GroundTile.ColorHeight)
	{
		GroundTile.ColorWidth = 0;
		GroundTile.OwnedColors.Reset();
		return nullptr;
	}
	return &GroundTile;
}

namespace
{
#if WITH_EDITORONLY_DATA
UTexture2D* MakeMeadowSurfaceTexture()
{
	constexpr int32 Size = 256;
	auto* Texture = UTexture2D::CreateTransient(Size, Size, PF_B8G8R8A8);
	Texture->SRGB = false;
	Texture->NeverStream = true;
	Texture->AddressX = Texture->AddressY = TA_Clamp;
	Texture->Filter = TF_Trilinear;
	TArray<FColor> Pixels;
	Pixels.SetNumUninitialized(Size * Size);
	for (int32 Y = 0; Y < Size; ++Y)
		for (int32 X = 0; X < Size; ++X)
		{
			const double U = double(X) / (Size - 1), V = double(Y) / (Size - 1);
			const double Warp = FMath::PerlinNoise2D({U * 3.8, V * 3.3});
			const double Fiber = FMath::PerlinNoise2D({U * 41. + .21 * Warp, V * 4.5});
			const double Flecks = FMath::PerlinNoise2D({U * 22. + 4., V * 34. - 6.});
			const double Midrib = 1. - FMath::SmoothStep(.010, .065, FMath::Abs(U - .50 - .019 * Warp));
			const double Fork = FMath::Sin((V - .52 * FMath::Abs(U - .5) + .024 * Warp) * 43.);
			const double Veins = FMath::SmoothStep(.66, .97, Fork) * (1. - .66 * FMath::Abs(U - .5));
			const float Blade = FMath::Clamp(.47 + .30 * Fiber + .15 * Flecks + .22 * Midrib + .10 * Warp, 0., 1.);
			const float Leaf = FMath::Clamp(.43 + .24 * Warp + .17 * Flecks + .23 * Midrib + .17 * Veins, 0., 1.);
			const float Wear = FMath::Clamp(.49 + .35 * Flecks + .29 * Warp - .17 * Midrib, 0., 1.);
			Pixels[Y * Size + X] = FLinearColor(Blade, Leaf, Wear, 1.f).ToFColor(false);
		}
	auto* Data = Texture->GetPlatformData();
	for (int32 Width = Size, Level = 0; Width >= 1; Width /= 2, ++Level)
	{
		auto* Mip = Level == 0 ? &Data->Mips[0] : new FTexture2DMipMap();
		if (Level != 0)
		{
			Mip->SizeX = Mip->SizeY = Width;
			Data->Mips.Add(Mip);
		}
		Mip->BulkData.Lock(LOCK_READ_WRITE);
		void* Target = Mip->BulkData.Realloc(int64(Pixels.Num()) * sizeof(FColor));
		FMemory::Memcpy(Target, Pixels.GetData(), int64(Pixels.Num()) * sizeof(FColor));
		Mip->BulkData.Unlock();
		if (Width == 1) break;
		const int32 Next = Width / 2;
		for (int32 Y = 0; Y < Next; ++Y)
			for (int32 X = 0; X < Next; ++X)
			{
				const int32 I = 2 * Y * Width + 2 * X;
				const FLinearColor Average = (Pixels[I].ReinterpretAsLinear() + Pixels[I + 1].ReinterpretAsLinear() +
					Pixels[I + Width].ReinterpretAsLinear() + Pixels[I + Width + 1].ReinterpretAsLinear()) * .25f;
				Pixels[Y * Next + X] = Average.ToFColor(false);
			}
		Pixels.SetNum(Next * Next, EAllowShrinking::No);
	}
	Texture->UpdateResource();
	return Texture;
}
#endif

UTexture2D* GetLegionsGrassAtlas()
{
	static TWeakObjectPtr<UTexture2D> Cached;
	if (auto* Atlas = Cached.Get()) return Atlas;
	const auto* Grass = LegionsGrass();
	if (!Grass) return nullptr;
	const auto& Image = Grass->Atlas;
	auto* Atlas = UTexture2D::CreateTransient(Image.Width, Image.Height, Image.Format);
	if (!Atlas || !Atlas->GetPlatformData() || Atlas->GetPlatformData()->Mips.IsEmpty()) return nullptr;
	Atlas->SRGB = true;
	Atlas->AddressX = TA_Clamp;
	Atlas->AddressY = TA_Clamp;
	Atlas->Filter = TF_Trilinear;
	Atlas->NeverStream = true;
	auto& Mips = Atlas->GetPlatformData()->Mips;
	for (int32 Index = 0; Index < Image.Mips.Num(); ++Index)
	{
		if (Index > 0) Mips.Add(new FTexture2DMipMap());
		auto& Mip = Mips[Index];
		Mip.SizeX = FMath::Max(1, Image.Width >> Index);
		Mip.SizeY = FMath::Max(1, Image.Height >> Index);
		const auto& Pixels = Image.Mips[Index];
		Mip.BulkData.Lock(LOCK_READ_WRITE);
		FMemory::Memcpy(Mip.BulkData.Realloc(Pixels.Num()), Pixels.GetData(), Pixels.Num());
		Mip.BulkData.Unlock();
	}
	Atlas->UpdateResource();
	Cached = Atlas;
	return Atlas;
}

#if WITH_EDITORONLY_DATA
UMaterial* MakeCoverMaterial(bool bMeadow, UTexture2D* GrassAtlas, UPackage* Package = nullptr)
{
	auto* Material = Package ? NewObject<UMaterial>(Package, TEXT("M_ACEVisualStyleGrass_v1"), RF_Public | RF_Standalone) :
		NewObject<UMaterial>(GetTransientPackage(), NAME_None, RF_Transient);
	if (GrassAtlas || Package)
	{
		Material->BlendMode = BLEND_Masked;
		Material->OpacityMaskClipValue = .32f;
	}
	Material->SetShadingModel(bMeadow ? MSM_TwoSidedFoliage : MSM_DefaultLit);
	Material->TwoSided = true;
	Material->bTangentSpaceNormal = false;
	auto* Editor = Material->GetEditorOnlyData();
	auto* Vertex = NewObject<UMaterialExpressionVertexColor>(Material);
	auto* Normal = NewObject<UMaterialExpressionVertexNormalWS>(Material);
	auto* Base = NewObject<UMaterialExpressionMultiply>(Material);
	Base->A.Connect(0, Vertex);
	Base->ConstB = .68f;
	auto* Ambient = NewObject<UMaterialExpressionMultiply>(Material);
	Ambient->A.Connect(0, Vertex);
	// A little diffuse fill keeps thin shaded blades and petals readable under the canopy.
	Ambient->ConstB = bMeadow ? .63f : .34f;
	auto* Roughness = NewObject<UMaterialExpressionConstant>(Material);
	Roughness->R = .94f;
	auto* Specular = NewObject<UMaterialExpressionConstant>(Material);
	Specular->R = .04f;
	for (auto* Expression : TArray<UMaterialExpression*>{Vertex, Normal, Base, Ambient, Roughness, Specular})
	{
		Editor->ExpressionCollection.AddExpression(Expression);
	}
	Editor->BaseColor.Connect(0, Base);
	Editor->Normal.Connect(0, Normal);
	Editor->EmissiveColor.Connect(0, Ambient);
	if (bMeadow)
	{
		Editor->SubsurfaceColor.Connect(0, Base);
		auto* BladeUV = NewObject<UMaterialExpressionTextureCoordinate>(Material);
		auto* Grain = NewObject<UMaterialExpressionTextureObject>(Material);
		Grain->Texture = Package ? LoadObject<UTexture2D>(nullptr, TEXT("/Engine/EngineResources/WhiteSquareTexture.WhiteSquareTexture")) :
			MakeMeadowSurfaceTexture();
		Grain->SamplerType = Package ? SAMPLERTYPE_Color : SAMPLERTYPE_LinearColor;
		auto* DetailAmount = NewObject<UMaterialExpressionScalarParameter>(Material);
		DetailAmount->ParameterName = TEXT("MeadowPigmentDetail");
		DetailAmount->DefaultValue = 1.f;
		auto* Fibers = NewObject<UMaterialExpressionCustom>(Material);
		Fibers->OutputType = CMOT_Float3;
		Fibers->Code = TEXT(R"(
			float IsLeaf = step(4.0, UV.x);
			float IsEarth = step(6.0, UV.x);
			float2 Local = float2(UV.x - (2.0 + 2.0 * IsLeaf + 2.0 * IsEarth), UV.y);
			float3 GrainValue = Texture2DSample(GrainMap, GrainMapSampler, saturate(Local)).rgb;
			float Pigment = lerp(GrainValue.r, GrainValue.g, IsLeaf);
			Pigment = lerp(Pigment, GrainValue.b, IsEarth);
			float Amount = step(2.0, UV.x) * DetailLevel;
			float Weathering = smoothstep(0.42, 0.74, GrainValue.b) *
				lerp(smoothstep(0.56, 0.98, Local.y), 0.35, IsLeaf);
			float3 Color = Paint * lerp(0.43, 1.58, Pigment);
			Color = lerp(Color, Color * float3(1.29, 0.84, 0.67), 0.64 * Weathering);
			return lerp(Paint, Color, Amount);
		)");
		for (const auto& Pair : {TPair<FName, UMaterialExpression*>(TEXT("UV"), BladeUV), {TEXT("Paint"), Vertex},
			{TEXT("GrainMap"), Grain}, {TEXT("DetailLevel"), DetailAmount}})
		{
			auto& Pin = Fibers->Inputs.AddDefaulted_GetRef();
			Pin.InputName = Pair.Key;
			Pin.Input.Connect(0, Pair.Value);
		}
		if (GrassAtlas || Package)
		{
			auto* Atlas = NewObject<UMaterialExpressionTextureObjectParameter>(Material);
			Atlas->ParameterName = TEXT("LegionsGrassAtlas");
			Atlas->Texture = Package ? Grain->Texture : GrassAtlas;
			Atlas->SamplerType = SAMPLERTYPE_Color;
			auto& ColorInput = Fibers->Inputs.AddDefaulted_GetRef();
			ColorInput.InputName = TEXT("Atlas");
			ColorInput.Input.Connect(0, Atlas);
			Fibers->Code = FString(TEXT("if (UV.x >= 8.0) return Paint * Texture2DSample(Atlas, AtlasSampler, UV - float2(8,0)).rgb;\n")) +
				Fibers->Code;

			auto* Opacity = NewObject<UMaterialExpressionCustom>(Material);
			Opacity->OutputType = CMOT_Float1;
			Opacity->Code = TEXT("if (UV.x < 8.0) return 1.0; return Texture2DSample(Atlas, AtlasSampler, UV - float2(8,0)).a;");
			for (const auto& Pair : {TPair<FName, UMaterialExpression*>(TEXT("UV"), BladeUV), {TEXT("Atlas"), Atlas}})
			{
				auto& Pin = Opacity->Inputs.AddDefaulted_GetRef();
				Pin.InputName = Pair.Key;
				Pin.Input.Connect(0, Pair.Value);
			}
			Editor->ExpressionCollection.AddExpression(Atlas);
			Editor->ExpressionCollection.AddExpression(Opacity);
			Editor->OpacityMask.Connect(0, Opacity);
		}
		Editor->ExpressionCollection.AddExpression(BladeUV);
		Editor->ExpressionCollection.AddExpression(Grain);
		Editor->ExpressionCollection.AddExpression(DetailAmount);
		Editor->ExpressionCollection.AddExpression(Fibers);
		Base->A.Connect(0, Fibers);
		Ambient->A.Connect(0, Fibers);
		auto* Clock = NewObject<UMaterialExpressionTime>(Material);
		auto* Preview = NewObject<UMaterialExpressionScalarParameter>(Material);
		Preview->ParameterName = TEXT("OutdoorWindPreviewTime");
		Preview->DefaultValue = -1.f;
		auto* Position = NewObject<UMaterialExpressionWorldPosition>(Material);
		Position->WorldPositionShaderOffset = WPT_ExcludeAllShaderOffsets;
		auto* Anchor = NewObject<UMaterialExpressionTextureCoordinate>(Material);
		Anchor->CoordinateIndex = 1;
		auto* Wind = NewObject<UMaterialExpressionCustom>(Material);
		Wind->OutputType = CMOT_Float3;
		Wind->Code = TEXT(R"(
			float T = Preview >= 0 ? Preview : Clock;
			float2 Root = LWCToFloat(P).xy + Anchor;
			float2 Meters = Root * 0.01;
			float2 Direction = float2(0.82, 0.57);
			float Across = dot(Meters, float2(-0.57, 0.82));
			float Downwind = dot(Meters, Direction);
			float Pulse = smoothstep(-0.5, 0.95, sin(Downwind * 0.60 - T * 1.56
				+ 0.55 * sin(Across * 0.40 + 0.35 * T)));
			float Flutter = sin(Downwind * 3.1 + Across * 2.3 - T * 5.3);
			float Bend = (1.2 + 12.0 * Pulse + 1.0 * Flutter) * Flex;
			float Crosswind = 1.8 * sin(Across * 0.95 - T * 2.0) * Flex;
			float3 Offset = float3(Bend * Direction + Crosswind * float2(-0.57, 0.82), -0.17 * Bend);
			float2 Local = Root - Bounds.xy;
			if (Flex > 0.0 && Bounds.z > 0.0 && dot(Local, Local) < Bounds.z)
			{
				float4 Steps[8] = { Mark0, Mark1, Mark2, Mark3, Mark4, Mark5, Mark6, Mark7 };
				float Pressure = 0.0;
				float2 Scuff = 0.0;
				[unroll] for (int I = 0; I < 8; ++I)
				{
					float2 Delta = Root - Steps[I].xy;
					if (Steps[I].w <= 0.0 || dot(Delta, Delta) > 31.0 * 31.0) continue;
					float S, C;
					sincos(Steps[I].z, S, C);
					float2 Forward = float2(C, S);
					float2 Axis = float2(dot(Delta, Forward) / 30.0, dot(Delta, float2(-S, C)) / 16.0);
					float Weight = Steps[I].w * (1.0 - smoothstep(0.32, 1.0, dot(Axis, Axis)));
					if (Weight <= Pressure) continue;
					Pressure = Weight;
					Scuff = Forward * (7.0 * Weight);
				}
				Offset *= (1.0 - 0.74 * Pressure);
				Offset += float3(Scuff, -35.0 * Pressure) * Flex;
			}
			return Offset;
		)");
		for (const auto& Pair : {TPair<FName, UMaterialExpression*>(TEXT("P"), Position),
			{TEXT("Clock"), Clock}, {TEXT("Preview"), Preview}, {TEXT("Flex"), Vertex}, {TEXT("Anchor"), Anchor}})
		{
			auto& Pin = Wind->Inputs.AddDefaulted_GetRef();
			Pin.InputName = Pair.Key;
			Pin.Input.Connect(Pair.Value == Vertex ? 4 : 0, Pair.Value);
		}
		auto AddPrintPin = [&](FName Input, FName Name)
		{
			auto* Parameter = NewObject<UMaterialExpressionVectorParameter>(Material);
			Parameter->ParameterName = Name;
			Parameter->DefaultValue = FLinearColor::Transparent;
			Editor->ExpressionCollection.AddExpression(Parameter);
			auto& Pin = Wind->Inputs.AddDefaulted_GetRef();
			Pin.InputName = Input;
			Pin.Input.Connect(5, Parameter);
		};
		AddPrintPin(TEXT("Bounds"), FootprintBounds);
		for (int32 Index = 0; Index < UE_ARRAY_COUNT(FootprintPins); ++Index)
			AddPrintPin(FName(*FString::Printf(TEXT("Mark%d"), Index)), FootprintPins[Index]);
		for (auto* Expression : TArray<UMaterialExpression*>{Clock, Preview, Position, Anchor, Wind})
			Editor->ExpressionCollection.AddExpression(Expression);
		Editor->WorldPositionOffset.Connect(0, Wind);
	}
	Editor->Roughness.Connect(0, Roughness);
	Editor->Specular.Connect(0, Specular);
	Material->PostEditChange();
	if (GrassAtlas || Package) Material->ForceRecompileForRendering();
	return Material;
}
#endif

UMaterialInterface* GetCoverMaterial(bool bMeadow)
{
#if WITH_EDITORONLY_DATA
	static TWeakObjectPtr<UMaterial> Materials[2];
	auto& Cached = Materials[bMeadow ? 1 : 0];
	if (UMaterial* Material = Cached.Get()) return Material;
	auto* Material = MakeCoverMaterial(bMeadow, bMeadow ? GetLegionsGrassAtlas() : nullptr);
	Cached = Material;
	return Material;
#else
	return UMaterial::GetDefaultMaterial(MD_Surface);
#endif
}

UMaterialInterface* GetLegionsGrassMaterial()
{
	static TWeakObjectPtr<UMaterialInterface> Cached;
	if (auto* Material = Cached.Get()) return Material;
	auto* Material = LoadObject<UMaterialInterface>(nullptr,
		TEXT("/Game/ACE/RuntimeMaterials/M_ACEVisualStyleGrass_v1.M_ACEVisualStyleGrass_v1"), nullptr, LOAD_NoWarn);
#if WITH_EDITORONLY_DATA
	if (!Material) Material = GetCoverMaterial(true);
#endif
	Cached = Material;
	return Material;
}
}

bool ACEOutdoorVegetation::SupportsImportedGrass()
{
#if WITH_EDITORONLY_DATA
	return true;
#else
	return GetLegionsGrassMaterial() != nullptr;
#endif
}

#if WITH_EDITOR
UMaterialInterface* ACEOutdoorVegetation::BakeLegionsGrassMaterial()
{
	auto* Package = CreatePackage(TEXT("/Game/ACE/RuntimeMaterials/M_ACEVisualStyleGrass_v1"));
	if (auto* Existing = FindObject<UMaterial>(Package, TEXT("M_ACEVisualStyleGrass_v1"))) return Existing;
	return MakeCoverMaterial(true, nullptr, Package);
}
#endif

UMaterialInterface* ACEOutdoorVegetation::GetGroundCoverMaterial()
{
	return GetCoverMaterial(false);
}

UMaterialInterface* UACEMeadowFootprints::GetMaterial(UMaterialInterface* Base)
{
	if (!Material && Base)
	{
		Material = UMaterialInstanceDynamic::Create(Base, this);
		if (auto* Atlas = GetLegionsGrassAtlas()) Material->SetTextureParameterValue(TEXT("LegionsGrassAtlas"), Atlas);
	}
	return Material ? Material.Get() : Base;
}

void UACEMeadowFootprints::Reset()
{
	if (!Previous.IsSet() && !LastWalker.IsValid() && !bHasActiveSteps) return;
	Previous.Reset();
	LastWalker.Reset();
	bLeft = false;
	NextStep = 0;
	NextUpdate = 0.;
	LastStepTime = -1.;
	for (FStep& Step : Steps) Step = {};
	UpdateMaterial(0.);
}

void UACEMeadowFootprints::UpdateMaterial(double Now)
{
	if (!Material) return;
	// Update at most eight boot prints, and let distant grass skip the contact loop.
	FBox2D Bounds(ForceInit);
	for (int32 Index = 0; Index < UE_ARRAY_COUNT(Steps); ++Index)
	{
		const FStep& Step = Steps[Index];
		const double Age = Now - Step.Time;
		const float Strength = Step.Time >= 0. && Age >= 0. ?
			1.f - FMath::SmoothStep(.36f, 3.1f, float(Age)) : 0.f;
		if (Strength > 0.f) Bounds += Step.Position;
		Material->SetVectorParameterValue(FootprintPins[Index],
			FLinearColor(Step.Position.X, Step.Position.Y, Step.Heading, Strength));
	}
	const FVector2D Center = Bounds.bIsValid ? Bounds.GetCenter() : FVector2D::ZeroVector;
	const double RadiusSq = Bounds.bIsValid ? FMath::Square(Bounds.GetExtent().Size() + 34.) : 0.;
	bHasActiveSteps = Bounds.bIsValid;
	Material->SetVectorParameterValue(FootprintBounds, FLinearColor(Center.X, Center.Y, RadiusSq, 0.f));
}

void UACEMeadowFootprints::Sample(const FVector& Feet, bool bGrounded, const AActor* Walker, UACEDatSubsystem& Dat)
{
	if (!Material || !GetWorld()) return;
	const double Now = GetWorld()->GetTimeSeconds();
	if (LastWalker.Get() != Walker) Reset();
	LastWalker = Walker;
	if (bHasActiveSteps && Now >= NextUpdate)
	{
		UpdateMaterial(Now);
		NextUpdate = Now + 1. / 24.;
	}
	if (!bGrounded || !Walker)
	{
		Previous.Reset();
		return;
	}
	if (!Previous.IsSet() || FVector::DistSquared(Feet, Previous.GetValue()) > FMath::Square(220.))
	{
		Previous = LastStep = Feet;
		return;
	}
	Previous = Feet;
	const FVector Travel = Feet - LastStep;
	if (Travel.SizeSquared2D() < FMath::Square(52.) || Now - LastStepTime < .15) return;
	LastStep = Feet;
	const FVector Direction = Travel.GetSafeNormal2D();
	const FVector Side(-Direction.Y, Direction.X, 0.);
	const FVector Foot = Feet + (bLeft ? -10.5 : 10.5) * Side;
	bLeft = !bLeft;
	float GroundZ = 0.f;
	if (!Dat.SampleOutdoorGroundZ(Foot.X, Foot.Y, 100.f, GroundZ) || FMath::Abs(GroundZ - Foot.Z) > 32. ||
		Dat.GetOutdoorWaterDepthCm(Foot.X, Foot.Y, 100.f) > 11.f) return;
	Steps[NextStep] = {FVector2D(Foot), FMath::Atan2(Direction.Y, Direction.X), Now};
	NextStep = (NextStep + 1) % UE_ARRAY_COUNT(Steps);
	LastStepTime = Now;
	UpdateMaterial(Now);
	NextUpdate = Now + 1. / 24.;
}

UACEOutdoorVegetationComponent::UACEOutdoorVegetationComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.bStartWithTickEnabled = true;
	PrimaryComponentTick.TickInterval = .05f;
	PrimaryComponentTick.TickGroup = TG_PostUpdateWork;
}

void UACEOutdoorVegetationComponent::SetDat(UACEDatSubsystem& InDat)
{
	Dat = &InDat;
}

void UACEOutdoorVegetationComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* TickFunction)
{
	Super::TickComponent(DeltaTime, TickType, TickFunction);
	const APlayerController* Controller = GetWorld() ? GetWorld()->GetFirstPlayerController() : nullptr;
	if (!Controller || !Controller->IsLocalController() || !Controller->GetPawn()) return;
	if (const auto* Player = Cast<AACEPlayerController>(Controller); Player && Player->IsWorldTransitionActive()) return;
	FVector Camera;
	FRotator Rotation;
	Controller->GetPlayerViewPoint(Camera, Rotation);
	UpdateForView(Camera, 1);
}

void UACEOutdoorVegetationComponent::UpdateForView(const FVector& ViewerWorld, int32 CellBudget)
{
	auto* Block = Cast<AACELandblockActor>(GetOwner());
	auto* DatSubsystem = Dat.Get();
	if (!Block || !DatSubsystem || Block->WorldScale <= 0.f) return;
	const FVector Local = Block->GetActorTransform().InverseTransformPosition(ViewerWorld) / Block->WorldScale;
	const FVector View(-Local.X, Local.Y, Local.Z);
	const bool bCapture = CellBudget > 1;
	if (!bCapture && LastSettledView.IsSet() && FVector::DistSquared2D(View, LastSettledView.GetValue()) < FMath::Square(.35)) return;
	for (auto It = Cells.CreateIterator(); It; ++It)
	{
		const int32 X = It.Key() / CellDim, Y = It.Key() % CellDim;
		const double ReleaseDistance = It.Value().bGrass ? GrassReleaseDistance : CellReleaseDistance;
		if (BoundsDistanceSquared(View, X, Y, CellSize) <= FMath::Square(ReleaseDistance)) continue;
		if (UProceduralMeshComponent* Mesh = It.Value().Mesh.Get()) Mesh->DestroyComponent();
		It.RemoveCurrent();
	}
	const double BlockDistance = BoundsDistanceSquared(View, 0, 0, BlockSize);
	if (BlockDistance > FMath::Square(GrassLoadDistance)) return;
	if (CellBudget == 1 && LastCellAttemptFrame == GFrameCounter) return;
	const bool bCustomGround = WITH_EDITOR && ACEOutdoorStudy::IsGroundStudy();
	if (!GroundCoverMaterial) GroundCoverMaterial = bCustomGround ? GetCoverMaterial(true) : GetLegionsGrassMaterial();
	const auto* Land = DatSubsystem->FindLandblockMesh(Block->LandblockId);
	if (!Land || !Land->bHasHeights || !Land->bHasTerrain) return;

	const auto WantsDetailedGrass = [](const FStreamedCell* Cell, double Distance)
	{
		return Distance <= FMath::Square(Cell && Cell->bDetailedGrass ? GrassDetailReleaseDistance : GrassDetailDistance);
	};
	const auto WantsDetailedClover = [bCapture](const FStreamedCell* Cell, double Distance)
	{
		return bCapture || Distance <= FMath::Square(Cell && Cell->bDetailedClover ? CloverReleaseDistance : CloverDetailDistance);
	};
	struct FPendingCell
	{
		int32 Key;
		double Distance;
		bool bGrass;
		bool bDetailedGrass;
		bool bDetailedClover;
	};
	TArray<FPendingCell, TInlineAllocator<16>> Pending;
	for (int32 X = 0; X < CellDim; ++X)
	{
		for (int32 Y = 0; Y < CellDim; ++Y)
		{
			const int32 Key = X * CellDim + Y;
			const auto* Cell = Cells.Find(Key);
			const double Distance = BoundsDistanceSquared(View, X, Y, CellSize);
			if (Distance > FMath::Square(GrassLoadDistance)) continue;
			const bool bGrass = Cell ? Cell->bGrass : HasGrassCorners(*Land, X, Y);
			if (!bGrass && (!bCustomGround || Distance > FMath::Square(CellLoadDistance) || !HasCoverCorners(*Land, X, Y)))
				continue;
			const bool bDetailedGrass = bGrass && WantsDetailedGrass(Cell, Distance);
			const bool bDetailedClover = bCustomGround && bDetailedGrass && WantsDetailedClover(Cell, Distance);
			if (!Cell || Cell->bDetailedGrass != bDetailedGrass || Cell->bDetailedClover != bDetailedClover)
				Pending.Add({Key, Distance, bGrass, bDetailedGrass, bDetailedClover});
		}
	}
	if (Pending.Num() <= CellBudget) LastSettledView = View;
	const bool bBuildRocks = bCustomGround && !bBuiltRockBatch &&
		BlockDistance <= FMath::Square(CellLoadDistance);
	if (Pending.IsEmpty() && !bBuildRocks) return;
	if (CellBudget == 1) LastCellAttemptFrame = GFrameCounter;
	ACEOutdoorVegetation::FGroundSampler Sampler(*DatSubsystem, *Land);
	if (bBuildRocks)
	{
		bBuiltRockBatch = true;
#if WITH_EDITOR
		ACEOutdoorRocks::Attach(*Block, *Land, Sampler, Block->WorldScale);
		BuildLeafLitter(*Block, *DatSubsystem, *Land, Sampler);
		BuildAntMounds(*Block, *Land, Sampler);
#endif
	}
	Pending.Sort([](const FPendingCell& A, const FPendingCell& B)
	{
		return A.Distance < B.Distance;
	});
	for (int32 Index = 0; Index < FMath::Min(CellBudget, Pending.Num()); ++Index)
	{
		const FPendingCell& Next = Pending[Index];
		const int32 Key = Next.Key, X = Key / CellDim, Y = Key % CellDim;
		const auto* GroundTile = Sampler.GetTile(X, Y);
		UProceduralMeshComponent* Mesh = GroundTile ?
			BuildCell(*Block, *Land, *GroundTile, X, Y, Next.bDetailedGrass, Next.bDetailedClover) : nullptr;
		if (const auto* Old = Cells.Find(Key); Old && Old->Mesh.IsValid()) Old->Mesh->DestroyComponent();
		Cells.Add(Key, {Mesh, Next.bGrass, Next.bDetailedGrass, Next.bDetailedClover});
	}
}

void ACEOutdoorVegetation::Attach(AACELandblockActor& Block, UACEDatSubsystem& Dat)
{
	const bool bCustomGround = WITH_EDITOR && ACEOutdoorStudy::IsGroundStudy();
	if ((!bCustomGround && (!GetLegionsGrassAtlas() || !GetLegionsGrassMaterial())) ||
		Block.FindComponentByClass<UACEOutdoorVegetationComponent>()) return;
	auto* Detail = NewObject<UACEOutdoorVegetationComponent>(&Block, NAME_None, RF_Transient);
	Detail->SetDat(Dat);
	Detail->RegisterComponent();
}

void ACEOutdoorVegetation::Clear(AACELandblockActor& Block)
{
	if (!ACEOutdoorStudy::IsGroundStudy() && !ACEOutdoorStudy::IsTreeRefinement() &&
		ACERuntimeOptions::ActiveLegionsGrassDirectory().IsEmpty()) return;
	if (auto* Detail = Block.FindComponentByClass<UACEOutdoorVegetationComponent>()) Detail->DestroyComponent();
	TInlineComponentArray<UProceduralMeshComponent*> Components(&Block);
	for (UProceduralMeshComponent* Mesh : Components)
	{
		if (IsGroundCoverMesh(*Mesh)) Mesh->DestroyComponent();
	}
}

void ACEOutdoorVegetation::SetEnabled(AACELandblockActor& Block, bool bEnabled)
{
	if (!ACEOutdoorStudy::IsGroundStudy() && !ACEOutdoorStudy::IsTreeRefinement() &&
		ACERuntimeOptions::ActiveLegionsGrassDirectory().IsEmpty()) return;
	if (auto* Detail = Block.FindComponentByClass<UACEOutdoorVegetationComponent>())
	{
		Detail->SetComponentTickEnabled(bEnabled);
	}
	TInlineComponentArray<UProceduralMeshComponent*> Components(&Block);
	for (UProceduralMeshComponent* Mesh : Components)
	{
		if (!IsGroundCoverMesh(*Mesh)) continue;
		Mesh->SetVisibility(bEnabled);
		Mesh->SetHiddenInGame(!bEnabled);
	}
}

void ACEOutdoorVegetation::AddTreeBranches(AACELandblockActor& Block, uint32 SetupId, const FTransform& Tree)
{
	const auto* Profile = ACEOutdoorStudy::ConiferProfile(SetupId);
	const bool bBroadleaf = SetupId == ACEOutdoorStudy::BroadleafSetup;
	if (!WITH_EDITOR || (!Profile && !bBroadleaf)) return;
	const bool bFullDetail = SetupId == ACEOutdoorStudy::TreeSetup && Block.LandblockId == ACEOutdoorStudy::TreeStudyBlock;
	const bool bTallConifer = Profile && Profile->CrownTop >= 29.;
	const float S = Block.WorldScale;
	const FVector Location = Tree.GetLocation();
	FTransform CrownTransform = Tree;
	if (Profile)
	{
		const double ZScale = (Profile->CrownTop - Profile->CrownBase) / (22.22 - 4.15);
		const double CrownOffset = Profile->CrownBase - 4.15 * ZScale;
		CrownTransform.SetLocation(Tree.TransformPosition(FVector(0., 0., S * CrownOffset)));
		CrownTransform.SetScale3D(Tree.GetScale3D() * FVector(Profile->WidthScale, Profile->WidthScale, ZScale));
	}
	const double NeedleWidth = bFullDetail ? 1. : 2.15;
	const double NeedleLength = bFullDetail ? 1. : 1.55;
	FRandomStream Random{int32(HashCombineFast(Block.LandblockId, GetTypeHash(Location)))};
	FCoverMesh Boughs, Needles, CrownNeedles;
	auto RegisterCanopy = [&]
	{
		auto* Mesh = NewObject<UProceduralMeshComponent>(&Block, NAME_None, RF_Transient);
		Mesh->ComponentTags.Add(TreeBranchesTag);
		if (bBroadleaf) Mesh->ComponentTags.Add(TEXT("ACEOutdoorBroadleaf"));
		Mesh->SetupAttachment(Block.GetRootComponent());
		Mesh->SetRelativeTransform(CrownTransform);
		Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Mesh->SetGenerateOverlapEvents(false);
		Mesh->SetCanEverAffectNavigation(false);
		Mesh->SetCastShadow(false);
		Mesh->SetCullDistance(69.f * S);
		Mesh->SetMaterial(0, GetCoverMaterial(false));
		Mesh->SetMaterial(1, GetCoverMaterial(true));
		Mesh->SetMaterial(2, Mesh->GetMaterial(1));
		Mesh->CreateMeshSection_LinearColor(0, Boughs.Positions, Boughs.Indices, Boughs.Normals, {}, Boughs.Colors, {}, false, false);
		Mesh->CreateMeshSection_LinearColor(1, Needles.Positions, Needles.Indices, Needles.Normals,
			Needles.UVs, Needles.RootOffsets, {}, {}, Needles.Colors, {}, false, false);
		Mesh->CreateMeshSection_LinearColor(2, CrownNeedles.Positions, CrownNeedles.Indices, CrownNeedles.Normals,
			CrownNeedles.UVs, CrownNeedles.RootOffsets, {}, {}, CrownNeedles.Colors, {}, false, false);
		Mesh->RegisterComponent();
	};
	struct FUpperLimb { FVector Root; FVector Tip; FLinearColor Color; double Level; };
	TArray<FUpperLimb, TInlineAllocator<20>> UpperLimbs;
	const FVector Up = FVector::UpVector;
	auto AddBough = [&](const FVector& Root, const FVector& Tip, double Width)
	{
		const FVector Along = (Tip - Root).GetSafeNormal();
		const FVector Side = FVector::CrossProduct(Along, Up).GetSafeNormal();
		const FVector Crown = FVector::CrossProduct(Side, Along);
		const FLinearColor Bark(.123f, .074f, .036f);
		constexpr int32 Sides = 6;
		const int32 Start = Boughs.Positions.Num();
		for (int32 Ring = 0; Ring < 3; ++Ring)
		{
			const double T = Ring * .5;
			const FVector Center = FMath::Lerp(Root, Tip, T) - Up * (Width * .82 * FMath::Sin(PI * T));
			for (int32 Point = 0; Point < Sides; ++Point)
			{
				const double A = Point * UE_TWO_PI / Sides;
				const FVector Out = FMath::Cos(A) * Side + FMath::Sin(A) * Crown;
				Boughs.Add(Center + Out * Width * FMath::Lerp(1., .10, T), Out,
					Bark * float(.80 + .24 * FMath::Sin(A)));
				if (Ring == 0) continue;
				const int32 Left = Start + Ring * Sides + Point;
				const int32 Right = Start + Ring * Sides + (Point + 1) % Sides;
				Boughs.Indices.Append({Left - Sides, Left, Right - Sides, Right - Sides, Left, Right});
			}
		}
	};
	if (bBroadleaf)
	{
		// Rounded crowns grow on staggered forks anchored to the existing trunk.
		const double Twist = Random.FRandRange(0.f, float(UE_TWO_PI));
		for (int32 Limb = 0; Limb < 8; ++Limb)
		{
			const double Heading = Twist + Limb * 2.399963;
			const FVector Radial(FMath::Cos(Heading), FMath::Sin(Heading), 0.);
			const FVector Tangent(-Radial.Y, Radial.X, 0.);
			const double Tier = Limb / 7.;
			const FVector Fork = Up * (S * FMath::Lerp(1.45, 3.03, Tier));
			const FVector Knuckle = Fork + S * (Radial * FMath::Lerp(1.12, .47, Tier) + Up * 1.18);
			AddBough(Fork, Knuckle, S * FMath::Lerp(.12, .075, Tier));
			for (int32 Shoot = 0; Shoot < 6; ++Shoot)
			{
				const double Fan = Shoot / 5.;
				const FVector Bud = Knuckle + S * (Radial * Random.FRandRange(.32f, 1.12f) +
					Tangent * ((Fan - .5) * 1.85) + Up * Random.FRandRange(.36f, 1.40f));
				AddBough(Knuckle, Bud, .035 * S);
				const FLinearColor Green = FMath::Lerp(FLinearColor(.043f, .105f, .028f),
					FLinearColor(.142f, .213f, .071f), Random.FRand());
				FCoverMesh& Leaves = Limb < 4 ? Needles : CrownNeedles;
				for (int32 Leaf = 0; Leaf < 43; ++Leaf)
				{
					const FVector Offset = Random.VRand() * (S * Random.FRandRange(.12f, .89f));
					const FVector LeafRoot = Bud + Offset;
					const FVector Axis = (Random.VRand() + Up * -.17).GetSafeNormal();
					const FVector Normal = FVector::VectorPlaneProject(Up + Random.VRand() * .57, Axis).GetSafeNormal();
					const double Size = S * Random.FRandRange(.18f, .34f);
					const int32 First = Leaves.Positions.Num();
					AddRoundedLeaf(Leaves, LeafRoot, Axis, Normal, Size, .31 * Size, .105 * Size,
						Green * Random.FRandRange(.72f, 1.26f), .16f);
					for (int32 Vertex = First; Vertex < Leaves.Positions.Num(); ++Vertex)
					{
						Leaves.Colors[Vertex].A = FMath::Lerp(.26f, .74f, float(Leaves.UVs[Vertex].Y));
						Leaves.RootOffsets[Vertex] = FVector2D(Tree.TransformVector(Bud - Leaves.Positions[Vertex]));
					}
				}
			}
		}
		RegisterCanopy();
		return;
	}
	// Stock 02000258 tapers from a wide skirt near 5 AC meters to an upright crown.
	// Each needle has a triangular cross-section and a pointed tip. The several
	// levels of side shoots fill the canopy in depth and break up its outline.
	auto AddNeedle = [&](FCoverMesh& Foliage, const FVector& Base, const FVector& Shoot, const FVector& Seat, const FLinearColor& Pigment,
		double Length, double Radius, double Flex)
	{
		const FVector Across = FVector::CrossProduct(Shoot, Up).GetSafeNormal();
		const FVector Above = FVector::CrossProduct(Across, Shoot);
		const FVector Shoulder = Base + Shoot * (.12 * Length);
		const FVector Tip = Base + Shoot * Length - Up * (.13 * Length);
		const int32 I = Foliage.Positions.Num();
		for (int32 Side = 0; Side < 3; ++Side)
		{
			const double Ring = UE_TWO_PI * Side / 3.;
			const FVector Out = FMath::Cos(Ring) * Across + FMath::Sin(Ring) * Above;
			const FVector P = Shoulder + Out * Radius;
			const FVector N = (Up + Out * .44).GetSafeNormal();
			Foliage.Add(P, N, Pigment * float(.85 + .13 * FMath::Sin(Ring)), Flex + .07, {},
				FVector2D(CrownTransform.TransformVector(Seat - P)));
			Foliage.Indices.Append({I + Side, I + (Side + 1) % 3, I + 3});
		}
		Foliage.Indices.Append({I + 2, I + 1, I});
		Foliage.Add(Tip, (Up + Above * .22).GetSafeNormal(), Pigment * 1.12f, Flex + .29, {},
			FVector2D(CrownTransform.TransformVector(Seat - Tip)));
	};
	if (!bFullDetail)
	{
		// The leader starts inside the authored trunk and reaches the new tip.
		AddBough(Up * (S * 17.8), FVector(.035, .026, 22.03) * S, .067 * S);
	}
	// Spread a similar number of limbs over more tiers on the hillside
	// profiles so the tall crowns retain overlapping sprays.
	const int32 Tiers = bFullDetail ? 11 : 15;
	for (int32 Tier = 0; Tier < Tiers; ++Tier)
	{
		const double Crown = double(Tier) / (Tiers - 1);
		const double Height = FMath::Lerp(4.15, 21.55, Crown);
		// Tall stock pines carry a wider skirt and keep more width through
		// the lower-middle tiers than the pilot conifer.
		const double Reach = bTallConifer ? FMath::Lerp(8.5, .39, FMath::Pow(Crown, 1.27)) :
			FMath::Lerp(6.75, .58, FMath::Pow(Crown, .88));
		const int32 Whorl = bFullDetail ? (Tier < 5 ? 6 : Tier < 8 ? 5 : 4) : 4;
		for (int32 Bough = 0; Bough < Whorl; ++Bough)
		{
			const double A = (Bough + .42 * Tier) * UE_TWO_PI / Whorl + Random.FRandRange(-.20f, .18f);
			const FVector Along(FMath::Cos(A), FMath::Sin(A), 0.);
			const FVector Side(-Along.Y, Along.X, 0.);
			const FVector Root = Up * (S * (Height + Random.FRandRange(-.42f, .42f)));
			const FVector Tip = Root + S * (Along * Reach * Random.FRandRange(.81f, 1.12f) +
				Up * Random.FRandRange(-.34f, .66f));
			AddBough(Root, Tip, S * FMath::Lerp(.145, .025, Crown));
			const FLinearColor Green = FMath::Lerp(FLinearColor(.028f, .066f, .025f),
				FLinearColor(.097f, .145f, .048f), Random.FRand()) * Profile->NeedleTint;
			if (Crown >= .7) UpperLimbs.Add({Root, Tip, Green, Crown});
			const int32 Sprays = bFullDetail ? (Tier < 5 ? 12 : Tier < 8 ? 9 : 6) :
				(Crown < .57 ? (bTallConifer ? 9 : 7) : 5);
			for (int32 Spray = 0; Spray < Sprays; ++Spray)
			{
				const double T = FMath::Lerp(.19, .98, double(Spray) / (Sprays - 1));
				const FVector Seat = FMath::Lerp(Root, Tip, T) - Up * (S * .20 * FMath::Sin(PI * T));
				const FVector Angle = (.58 * Along + (Spray % 2 ? -.81 : .81) * Side).GetSafeNormal();
				const FVector End = Seat + S * (Angle * Reach * (1. - .67 * T) * .54 +
					Up * Random.FRandRange(-.49f, .70f));
				if (Spray < 8) AddBough(Seat, End, S * FMath::Lerp(.041, .014, Crown));
				const FVector Fan(-Angle.Y, Angle.X, 0.);
				const int32 Tufts = bFullDetail ? (Tier < 6 ? 4 : 3) : (bTallConifer && Crown < .64 ? 3 : 2);
				for (int32 Tuft = 0; Tuft < Tufts; ++Tuft)
				{
					const double AlongSpray = FMath::Lerp(.18, .98, (Tuft + .19 + Random.FRandRange(0.f, .46f)) / Tufts);
					const FVector OnTwig = FMath::Lerp(Seat, End, AlongSpray);
					const FVector Drift = (Angle * .40 + Fan * (Tuft % 2 ? -.84 : .84) +
						Up * Random.FRandRange(-.57f, .44f)).GetSafeNormal();
					const double TuftSize = Random.FRandRange(.77f, 1.19f) * (1.32 - .38 * AlongSpray) *
						FMath::Lerp(1.24, .53, Crown);
					const int32 Sprigs = bFullDetail ? (Tier < 7 ? 10 : 8) : 6;
					const FLinearColor Pigment = Green * Random.FRandRange(.72f, 1.34f);
					const double Flex = .12 + .22 * T + .13 * AlongSpray;
					for (int32 Blade = 0; Blade < Sprigs; ++Blade)
					{
						const double AlongShoot = double(Blade) / Sprigs;
						const double Ring = Blade * 2.39996 + Random.FRandRange(-.27f, .27f);
						const FVector Spread = Fan * (.81 * FMath::Cos(Ring)) + Up * (.63 * FMath::Sin(Ring));
						const FVector Shoot = (Drift * Random.FRandRange(.61f, 1.07f) + Spread).GetSafeNormal();
						const FVector Base = OnTwig + Drift * (S * TuftSize * AlongShoot * .40);
						const double Length = S * TuftSize * Random.FRandRange(.30f, .73f) * (1.17 - .49 * AlongShoot);
						AddNeedle(Needles, Base, Shoot, OnTwig, Pigment, Length * NeedleLength,
							S * TuftSize * Random.FRandRange(.021f, .046f) * NeedleWidth, Flex + .11 * AlongShoot);
					}
				}
			}
			// Younger foliage grows between the main tiers.
			const int32 Shoots = bFullDetail ? 3 : 2;
			for (int32 ShootIndex = 0; ShootIndex < Shoots; ++ShootIndex)
			{
				const double T = bTallConifer ? .37 + .28 * ShootIndex : .20 + .16 * ShootIndex;
				const FVector Fork = FMath::Lerp(Root, Tip, T);
				const double Angle = (ShootIndex - (Shoots - 1) * .5) * .67;
				const FVector Axis = (Along * FMath::Cos(Angle) + Side * FMath::Sin(Angle) +
					Up * (bTallConifer && ShootIndex == 1 ? .31 : FMath::Lerp(.91, .70, Crown))).GetSafeNormal();
				const double HeightGain = FMath::Lerp(1.78, .88, Crown) * Random.FRandRange(.78f, 1.22f) *
					(bTallConifer ? 1.24 : 1.);
				const FVector End = Fork + Axis * (S * HeightGain);
				AddBough(Fork, End, S * FMath::Lerp(.035, .015, Crown));
				const int32 Clusters = bFullDetail ? 6 : 4;
				for (int32 Cluster = 0; Cluster < Clusters; ++Cluster)
				{
					const double Travel = .18 + .75 * Cluster / (Clusters - 1);
					const FVector OnShoot = FMath::Lerp(Fork, End, Travel);
					const FVector Across = FVector::CrossProduct(Axis, Up).GetSafeNormal();
					const FVector CrownSide = FVector::CrossProduct(Across, Axis).GetSafeNormal();
					const double Twist = Random.FRandRange(0.f, float(UE_TWO_PI));
					const FLinearColor DarkGreen = Green * Random.FRandRange(.74f, 1.03f);
					const int32 Blades = bFullDetail ? 9 : 5;
					for (int32 Blade = 0; Blade < Blades; ++Blade)
					{
						const double Heading = Twist + Blade * 2.39996;
						const FVector Spread = Across * FMath::Cos(Heading) + CrownSide * FMath::Sin(Heading);
						const FVector Sprig = (Axis * .61 + Spread).GetSafeNormal();
						const FVector Base = OnShoot + Spread * (S * Random.FRandRange(.025f, .18f));
						AddNeedle(Needles, Base, Sprig, OnShoot, DarkGreen, S * Random.FRandRange(.26f, .51f) *
							FMath::Lerp(1.14, .81, Crown) * NeedleLength,
							S * Random.FRandRange(.014f, .033f) * NeedleWidth, .13 + .23 * Travel);
					}
				}
			}
		}
	}

	// The crown has shorter, upright shoots that overlap at the center and
	// taper to the leader. A separate stream preserves the existing lower tree.
	FRandomStream CrownRandom{int32(HashCombineFast(GetTypeHash(Location), 0xc7a41d25u))};
	auto AddCrownShoot = [&](const FVector& Fork, const FVector& Direction, double Reach, double Size,
		const FLinearColor& Color)
	{
		const FVector Side = FVector::CrossProduct(Direction, Up).GetSafeNormal();
		const FVector Across = FVector::CrossProduct(Side, Direction).GetSafeNormal();
		AddNeedle(CrownNeedles, Fork, Direction, Fork, FLinearColor(.071f, .046f, .024f), Reach, .013 * S, .07);
		const int32 Whorls = bFullDetail ? 6 : 4;
		const int32 NeedlesPerWhorl = bFullDetail ? 10 : 7;
		for (int32 Whorl = 0; Whorl < Whorls; ++Whorl)
		{
			const double Along = .13 + Whorl * (.735 / (Whorls - 1));
			const FVector Seat = Fork + Direction * (Reach * Along);
			const double StartAngle = CrownRandom.FRandRange(0.f, float(UE_TWO_PI));
			const FLinearColor Pigment = Color * CrownRandom.FRandRange(.77f, 1.30f);
			for (int32 Needle = 0; Needle < NeedlesPerWhorl; ++Needle)
			{
				const double Angle = StartAngle + Needle * 2.39996;
				const FVector Spread = Side * FMath::Cos(Angle) + Across * FMath::Sin(Angle);
				const FVector Axis = (Direction * CrownRandom.FRandRange(.44f, .80f) + Spread).GetSafeNormal();
				const double Length = S * Size * (1.15 - .43 * Along) * CrownRandom.FRandRange(.25f, .48f);
				AddNeedle(CrownNeedles, Seat + Spread * (S * Size * .032), Axis, Seat, Pigment, Length * NeedleLength,
					S * Size * CrownRandom.FRandRange(.011f, .023f) * NeedleWidth, .15 + .27 * Along);
			}
		}
	};
	for (const auto& Limb : UpperLimbs)
	{
		const FVector Along = (Limb.Tip - Limb.Root).GetSafeNormal2D();
		const FVector Side(-Along.Y, Along.X, 0.);
		const double Maturity = FMath::Clamp((Limb.Level - .7) / .3, 0., 1.);
		for (int32 Sprig = 0; Sprig < 5; ++Sprig)
		{
			const double Place = FMath::Lerp(.17, .86, (Sprig + CrownRandom.FRandRange(.04f, .66f)) / 5.);
			const FVector Seat = FMath::Lerp(Limb.Root, Limb.Tip, Place);
			const FVector Direction = (Along * (.70 + .18 * Place) + Side * CrownRandom.FRandRange(-.78f, .78f) +
				Up * CrownRandom.FRandRange(.49f, 1.28f)).GetSafeNormal();
			const double Reach = S * FMath::Lerp(1.22, .45, Maturity) * CrownRandom.FRandRange(.72f, 1.13f);
			AddCrownShoot(Seat, Direction, Reach, FMath::Lerp(1.0, .63, Maturity), Limb.Color);
		}
	}
	const FLinearColor TipGreen = FLinearColor(.060f, .109f, .037f) * Profile->NeedleTint;
	for (int32 Sprig = 0; Sprig < 9; ++Sprig)
	{
		const double T = double(Sprig) / 8.;
		const double Angle = Sprig * 2.39996 + CrownRandom.FRandRange(-.2f, .2f);
		const FVector Direction(.49 * FMath::Cos(Angle), .49 * FMath::Sin(Angle), 1.);
		const FVector Seat = Up * S * FMath::Lerp(20.21, 21.96, T);
		AddCrownShoot(Seat, Direction.GetSafeNormal(), S * FMath::Lerp(.85, .33, T), FMath::Lerp(.83, .53, T), TipGreen);
	}

	RegisterCanopy();
}

void ACEOutdoorVegetation::BuildForView(AACELandblockActor& Block, UACEDatSubsystem& Dat, const FVector& ViewerWorld)
{
	Attach(Block, Dat);
	if (auto* Detail = Block.FindComponentByClass<UACEOutdoorVegetationComponent>())
	{
		Detail->UpdateForView(ViewerWorld, CellDim * CellDim);
	}
}
