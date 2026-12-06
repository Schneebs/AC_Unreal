#include "ACEOutdoorVegetation.h"
#include "HAL/IConsoleManager.h"

#include "ACEDatSubsystem.h"
#include "ACELandblockActor.h"
#include "ACEPlayerController.h"
#include "ACEOutdoorRocks.h"
#include "ACEOutdoorStudy.h"
#include "ACEOutdoorTuning.h"
#include "ACEVisualStyle.h"
#include "Async/Async.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/HierarchicalInstancedStaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "MeshDescription.h"
#include "StaticMeshAttributes.h"
#include "StaticMeshResources.h"
#include "Containers/Ticker.h"
#include "Engine/World.h"
#include "Engine/Texture2D.h"
#include "GameFramework/PlayerController.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "ProceduralMeshComponent.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"
#include "Sky/ACELegionsSky.h"
#include "UObject/Package.h"
#include "DrawDebugHelpers.h"

#if WITH_EDITORONLY_DATA
#include "Materials/MaterialExpressionCameraPositionWS.h"
#include "Materials/MaterialExpressionConstant.h"
#include "Materials/MaterialExpressionCustom.h"
#include "Materials/MaterialExpressionDistance.h"
#include "Materials/MaterialExpressionMultiply.h"
#include "Materials/MaterialExpressionObjectPositionWS.h"
#include "Materials/MaterialExpressionPerInstanceCustomData.h"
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
	// Live: ace.Grass.FarDistance / FarRelease (ACEOutdoorTuning).
	double DistantGrassLoadDistance() { return ACEOutdoorTuning::FarDistance(); }
	double DistantGrassReleaseDistance() { return ACEOutdoorTuning::FarReleaseDistance(); }
	constexpr double GrassDetailDistance = 14.;
	constexpr double GrassDetailReleaseDistance = 20.;
	// Live: ace.Grass.DetailDistance / DetailRelease (ACEOutdoorTuning).
	double StreamedGrassDetailDistance() { return ACEOutdoorTuning::DetailDistance(); }
	double StreamedGrassDetailReleaseDistance() { return ACEOutdoorTuning::DetailReleaseDistance(); }
	constexpr double CloverDetailDistance = 7.;
	constexpr double CloverReleaseDistance = 13.;
	// Cells this close to the viewer skip the coarse pass and build dense grass
	// straight away, even on arrival, so the ground under the camera never shows
	// the sparse far tier.
	constexpr double ImmediateDetailDistance = 10.;
	const FName VegetationTag(TEXT("ACEOutdoorGroundVegetation"));
	const FName RocksTag(TEXT("ACEOutdoorGroundRocks"));
	const FName LitterTag(TEXT("ACEOutdoorLeafLitter"));
	const FName SoilScatterTag(TEXT("ACEOutdoorSoilScatter"));
	const FName NestTag(TEXT("ACEOutdoorAntMounds"));
	const FName TreeBranchesTag(TEXT("ACEOutdoorTreeBranches"));
	const FName MeadowGrainParameter(TEXT("MeadowGrain"));
	const TCHAR* CoverParentName(bool bMeadow) { return bMeadow ? TEXT("M_ACEOutdoorCoverMeadow_v1") : TEXT("M_ACEOutdoorCoverPlain_v1"); }
	const FName FootprintBounds(TEXT("MeadowFootprintBounds"));
	const FName TrampleMapName(TEXT("MeadowTrampleMap"));
	const FName TrampleWindowName(TEXT("MeadowTrampleWindow"));
	const FName FootprintPins[] = { TEXT("MeadowStep0"), TEXT("MeadowStep1"), TEXT("MeadowStep2"),
		TEXT("MeadowStep3"), TEXT("MeadowStep4"), TEXT("MeadowStep5"), TEXT("MeadowStep6"), TEXT("MeadowStep7"),
		TEXT("MeadowStep8"), TEXT("MeadowStep9"), TEXT("MeadowStep10"), TEXT("MeadowStep11"),
		TEXT("MeadowStep12"), TEXT("MeadowStep13"), TEXT("MeadowStep14"), TEXT("MeadowStep15") };
	constexpr int32 InstantFootprintCount = 8;
	// Pressed-grass map: 128 x 128 texels of 25 cm, a 32 m window around the player.
	constexpr int32 TrampleSize = 128;
	constexpr double TrampleTexel = 25.;
	// Pressure falls by this much per second. One pass (1.0) recovers in about
	// 30 s; standing or repeated passes build up to 2.0 and hold for a minute.
	constexpr double TrampleRecoveryPerSecond = 1. / 30.;
	uint64 LastCellAttemptFrame = MAX_uint64;
	// Live Custom grass builds cells on worker threads. Two builds normally run
	// at once; arrival after a teleport or login briefly allows more so the
	// visible foreground fills with coarse cover first.
	constexpr int32 GroundCoverBuildSlots = 2;
	constexpr int32 ArrivalGroundCoverBuildSlots = 5;
	constexpr double ArrivalFillSeconds = 4.;
	constexpr double ArrivalJumpMeters = 30.;
	constexpr double LookAheadSeconds = 1.6;
	constexpr double LookAheadMaxMeters = 40.;
	constexpr double TurnBufferMeters = 12.;
	int32 GroundCoverBuildsInFlight = 0;

	/** Viewer motion shared by every landblock's streamer, in AC meters. */
	struct FGrassViewMotion
	{
		FVector Position = FVector::ZeroVector;
		FVector Velocity = FVector::ZeroVector;
		FVector Forward = FVector::ForwardVector;
		double Time = -1.;
		double ArrivalUntil = 0.;
		uint64 Frame = MAX_uint64;
		bool bWasInTransition = false;

		bool IsArriving(double Now) const { return Now < ArrivalUntil; }
		void Update(const FVector& CameraWorld, const FRotator& Rotation, float WorldScale, bool bInTransition, double Now)
		{
			if (Frame == GFrameCounter || WorldScale <= 0.f) return;
			Frame = GFrameCounter;
			const FVector Meters = CameraWorld / WorldScale;
			Forward = Rotation.Vector().GetSafeNormal2D();
			const double Seconds = Now - Time;
			if (Time < 0. || bInTransition || bWasInTransition || Seconds > 2. ||
				FVector::Dist2D(Meters, Position) > ArrivalJumpMeters)
			{
				// First view, a teleport or the end of a portal transition.
				Velocity = FVector::ZeroVector;
				ArrivalUntil = Now + ArrivalFillSeconds;
			}
			else if (Seconds > 1.e-3)
			{
				const FVector Sample = (Meters - Position) / Seconds;
				Velocity = FMath::Lerp(Velocity, FVector(Sample.X, Sample.Y, 0.), FMath::Min(1., Seconds * 6.));
			}
			Position = Meters;
			Time = Now;
			bWasInTransition = bInTransition;
		}
	} GrassViewMotion;

	/** Each landblock bids its best waiting cell; only the best bid world-wide may start a build. */
	struct FGrassBid
	{
		const void* Owner = nullptr;
		double Score = 0.;
		double Time = 0.;
	};
	TArray<FGrassBid, TInlineAllocator<32>> GrassBids;

	bool PlaceGrassBid(const void* Owner, double Score, double Now)
	{
		bool bBest = true;
		bool bFound = false;
		for (int32 Index = GrassBids.Num() - 1; Index >= 0; --Index)
		{
			FGrassBid& Bid = GrassBids[Index];
			if (Bid.Owner == Owner)
			{
				Bid.Score = Score;
				Bid.Time = Now;
				bFound = true;
				continue;
			}
			// Components tick every 50 ms; an older bid belongs to one that stopped streaming.
			if (Now - Bid.Time > .25)
			{
				GrassBids.RemoveAtSwap(Index);
				continue;
			}
			bBest &= Score <= Bid.Score;
		}
		if (!bFound) GrassBids.Add({Owner, Score, Now});
		return bBest;
	}

	void ClearGrassBid(const void* Owner)
	{
		GrassBids.RemoveAllSwap([Owner](const FGrassBid& Bid) { return Bid.Owner == Owner; });
	}

	/** How often the viewer stood in or beside a grass cell that had nothing drawn yet. */
	struct FGrassStreamStats
	{
		int32 Samples = 0;
		int32 LateSamples = 0;
		int32 Uploads = 0;
		int32 DeferredUpgrades = 0;
		double UploadSeconds = 0.;
		double MaxUploadSeconds = 0.;
		double SectionSeconds = 0.;
		double RegisterSeconds = 0.;
		int64 UploadVertices = 0;
		double NextReport = 0.;
	} GrassStats;
	UMaterialInterface* GetCoverMaterial(bool bMeadow);
	UTexture2D* GetLegionsGrassAtlas();
	UMaterialInterface* GetLegionsGrassMaterial();

	bool UseLegacyLegionsGrassScale()
	{
#if WITH_DEV_AUTOMATION_TESTS
		static const bool bLegacy = FParse::Param(FCommandLine::Get(), TEXT("ACEAC2GrassLegacyScale"));
		return bLegacy;
#else
		return false;
#endif
	}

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

	/** BarrenRock (0x00) is Dereth's grassy-looking hill texture. The instanced pilot gives it sparse dry clumps. */
	constexpr int32 BarrenRockType = 0x00;
	bool HasClumpCorners(const FACEBuiltLandblockMesh& Land, int32 X, int32 Y)
	{
		for (const int32 Type : {TerrainType(TerrainCorner(Land, X, Y)), TerrainType(TerrainCorner(Land, X + 1, Y)),
			TerrainType(TerrainCorner(Land, X + 1, Y + 1)), TerrainType(TerrainCorner(Land, X, Y + 1))})
			if (IsGrass(Type) || Type == BarrenRockType) return true;
		return false;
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
		double Height, double Width, const FLinearColor& Color, double Arch, double TipDrop, int32 Segments = 4,
		bool bDistant = false)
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
			// Far blades are a few pixels tall; give them the near grass's sunlit
			// tips over a darker base so the field reads as turf, not stubble.
			const float Light = bDistant ? FMath::Lerp(.78f, 1.32f, float(T)) : FMath::Lerp(.54f, 1.08f, float(T));
			const double Wind = MeadowWindWeight(Height, T);
			const FVector Left = Center - Side * HalfWidth, Right = Center + Side * HalfWidth;
			const int32 I = Mesh.Add(Left, (Normal - Side * .17).GetSafeNormal(),
				Color * Light, Wind, FVector2D(2., T), FVector2D(Root - Left));
			Mesh.Add(Right, (Normal + Side * .19).GetSafeNormal(),
				Color * (Light * 1.09f), Wind, FVector2D(3., T), FVector2D(Root - Right));
			if (Slice > 0) Mesh.Indices.Append({I - 2, I, I - 1, I - 1, I, I + 1});
		}
		const int32 End = Mesh.Add(Tip, (GroundNormal + Bend * .37).GetSafeNormal(), Color * (bDistant ? 1.42f : 1.18f),
			MeadowWindWeight(Height, 1.), FVector2D(2.5, 1.), FVector2D(Root - Tip));
		Mesh.Indices.Append({End - 2, End, End - 1});
		return Tip;
	}

	void AddMeadowGapBlade(FCoverMesh& Mesh, const FVector& Root, const FVector& GroundNormal,
		double Scale, const FLinearColor& Color, int32 Seed, bool bDense)
	{
		FRandomStream Random(Seed);
		const double Heading = Random.FRandRange(0.f, float(UE_TWO_PI));
		const FVector Along = FVector::VectorPlaneProject(FVector(FMath::Cos(Heading), FMath::Sin(Heading), 0.),
			GroundNormal).GetSafeNormal();
		const FVector Side = FVector::CrossProduct(GroundNormal, Along);
		const double Width = Scale * (bDense ? Random.FRandRange(.012f, .031f) : Random.FRandRange(.032f, .054f));
		const double Rise = Scale * (bDense ? Random.FRandRange(.18f, .43f) : Random.FRandRange(.10f, .17f));
		const double Reach = Scale * (bDense ? Random.FRandRange(.12f, .35f) : Random.FRandRange(.25f, .41f));
		const FVector Spread = bDense ? Scale * (Along * Random.FRandRange(-.12f, .15f) +
			Side * Random.FRandRange(-.15f, .15f)) : FVector::ZeroVector;
		const FVector Foot = Root + Spread - FVector::UpVector * (.014 * Scale);
		const FVector Tip = Foot + Along * Reach + FVector::UpVector * Rise;
		const FVector Normal = (GroundNormal + Along * .25).GetSafeNormal();
		const FVector Left = Foot - Side * Width, Right = Foot + Side * Width;
		const int32 I = Mesh.Add(Left, Normal, Color * .62f, 0., {2., 0.}, FVector2D(Foot - Left));
		Mesh.Add(Right, Normal, Color * .81f, 0., {3., 0.}, FVector2D(Foot - Right));
		Mesh.Add(Tip, Normal, Color * 1.12f, MeadowWindWeight(Rise, 1.), {2.5, 1.}, FVector2D(Foot - Tip));
		Mesh.Indices.Append({I, I + 2, I + 1});
	}

	void AddGrassTurf(FCoverMesh* Mesh, FRandomStream& Random, const FVector& Root, const FVector& GroundNormal,
		const FCoverProfile& Profile, int32 Type, double Scale, double Angle, const FLinearColor& Color,
		float Growth, bool bDetailed, float MeadowFill)
	{
		// At distance a wider blade preserves the tuft silhouette with one triangle.
		const int32 CurvedLeaves = bDetailed ? 2 : 0;
		const int32 LeafCount = bDetailed ? (Type == 0x09 ? 4 : 6) : 3;
		const double Height = Profile.Height * Scale * FMath::Lerp(.62f, 1.92f, Growth);
		const double BladeWidth = Profile.Width * Scale * (bDetailed ? 1.35 : 2.1);
		const bool bLayered = MeadowFill > 0.f;
		const double CrownHeight = bLayered ? FMath::Lerp(1.f,
			FMath::Lerp(.58f, 1.23f, FMath::SmoothStep(.38f, .77f, Growth)), MeadowFill) : 1.;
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
				{
					if (!bTall && bLayered)
					{
						// Existing short blades lean between neighboring tufts without adding geometry.
						const FVector Bend = FMath::Lerp(Direction, Along, MeadowFill);
						AddMeadowBlade(*Mesh, Foot + Along * (Scale * .060 * MeadowFill), Bend, GroundNormal,
							BladeHeight * FMath::Lerp(1.f, .72f, MeadowFill), Width * FMath::Lerp(.59f, 1.13f, MeadowFill),
							BladeColor, Arch * FMath::Lerp(1.f, 2.55f, MeadowFill), .34 * Arch + .20 * MeadowFill, 2);
					}
					else
						AddMeadowBlade(*Mesh, Foot, Direction, GroundNormal, bTall ? BladeHeight * CrownHeight : BladeHeight,
							Width * (bTall ? .81 : .59), BladeColor, Arch, .34 * Arch, bTall ? 3 : 2);
				}
				continue;
			}
			const FVector Side = FVector::CrossProduct(GroundNormal, Along);
			FVector Tip = Foot + Along * (Height * Random.FRandRange(.48f, 1.10f))
				+ FVector::UpVector * (Height * Random.FRandRange(.34f, 1.12f));
			if (Mesh)
			{
				double HalfWidth = Width;
				if (bLayered)
				{
					if (Leaf == 0)
						Tip = Foot + (Tip - Foot) * CrownHeight;
					else
					{
						const double Rise = FVector::DotProduct(Tip - Foot, GroundNormal) / GroundNormal.Z;
						Tip += Along * (Height * .42 * MeadowFill);
						Tip.Z -= Rise * .37 * MeadowFill;
						HalfWidth *= FMath::Lerp(1.f, 1.35f, MeadowFill);
					}
				}
				const FVector Normal = (GroundNormal + Along * .21).GetSafeNormal();
				const int32 I = Mesh->Add(Foot - Side * HalfWidth, Normal, BladeColor * .64f);
				Mesh->Add(Foot + Side * HalfWidth, Normal, BladeColor * .77f);
				Mesh->Add(Tip, Normal, BladeColor * 1.12f, MeadowWindWeight(Height, .84), {}, FVector2D(Foot - Tip));
				Mesh->Indices.Append({I, I + 2, I + 1});
			}
		}
	}

	void AddLegionsTurf(FCoverMesh& Mesh, const ACELegionsSky::FGrass& Grass, const FVector& Root,
		const FVector& Normal, const FVector& Bend, const FCoverProfile& Profile, const FLinearColor& Tint,
		double Scale, double Growth, double FootprintScale = 0.)
	{
		const FVector Along = FVector::VectorPlaneProject(Bend, Normal).GetSafeNormal();
		const FVector Side = FVector::CrossProduct(Normal, Along);
		const bool bNativeScale = FootprintScale > 0.;
		const double Width = Scale * (bNativeScale ? FootprintScale : FMath::Lerp(.10, .15, Growth));
		// Legions frills 020000B6 and 020000F3 use mesh 06000004 at full and half height.
		const double Height = bNativeScale ? Width * FMath::Lerp(.5, 1., Growth)
			: Profile.Height * Scale * FMath::Lerp(.72, 1.52, Growth);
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

	void AddFoxtail(FCoverMesh& Mesh, FRandomStream& Random, const FVector& Root, const FVector& Bend,
		const FVector& Normal, double Scale, const FLinearColor& Green)
	{
		const double Height = Scale * Random.FRandRange(.72f, 1.04f);
		const double Lean = Random.FRandRange(.09f, .21f);
		const FVector Tip = AddMeadowBlade(Mesh, Root, Bend, Normal, Height, Scale * .004,
			Green, Lean, 0., 3);
		const FVector Axis = (FVector::UpVector + Bend * (2. * Lean)).GetSafeNormal();
		const FVector Across = FVector::CrossProduct(Axis, Bend).GetSafeNormal();
		const FVector Side = FVector::CrossProduct(Across, Axis);
		const double Length = Scale * Random.FRandRange(.10f, .19f);
		const double Radius = Scale * Random.FRandRange(.010f, .020f);
		const double Wind = MeadowWindWeight(Height, 1.);
		const FLinearColor Seed = FMath::Lerp(FLinearColor(.27f, .29f, .096f),
			FLinearColor(.51f, .42f, .17f), Random.FRand());
		constexpr int32 Sides = 5;
		const int32 Base = Mesh.Add(Tip, -Axis, Seed * .75f, Wind, {}, FVector2D(Root - Tip));
		for (int32 Ring = 0; Ring < 2; ++Ring)
		{
			for (int32 Index = 0; Index < Sides; ++Index)
			{
				const double Angle = Index * UE_TWO_PI / Sides + Ring * .25;
				const FVector Radial = Side * FMath::Cos(Angle) + Across * FMath::Sin(Angle);
				const FVector Point = Tip + Axis * (Length * (Ring == 0 ? .24 : .72)) +
					Radial * (Radius * (Ring == 0 ? .83 : 1.) * Random.FRandRange(.83f, 1.17f));
				Mesh.Add(Point, Radial, Seed * Random.FRandRange(.84f, 1.11f), Wind, {}, FVector2D(Root - Point));
			}
		}
		const FVector End = Tip + Axis * Length;
		const int32 Top = Mesh.Add(End, Axis, Seed * 1.18f, Wind, {}, FVector2D(Root - End));
		for (int32 Index = 0; Index < Sides; ++Index)
		{
			const int32 A = Base + 1 + Index, B = Base + 1 + (Index + 1) % Sides;
			Mesh.Indices.Append({Base, A, B, A, A + Sides, B, B, A + Sides, B + Sides, A + Sides, Top, B + Sides});
			for (const int32 RingOffset : {0, Sides})
			{
				const int32 Edge = A + RingOffset;
				const FVector BristleRoot = Mesh.Positions[Edge];
				const FVector Outward = FVector::VectorPlaneProject(BristleRoot - Tip, Axis).GetSafeNormal();
				const FVector TipPoint = BristleRoot + Outward * (.47 * Radius) + Axis * (.17 * Length);
				const FVector EdgePoint = BristleRoot + Axis * (.06 * Length);
				const int32 First = Mesh.Add(EdgePoint, Outward, Seed, Wind, {}, FVector2D(Root - EdgePoint));
				Mesh.Add(TipPoint, Outward, Seed * 1.08f, Wind, {}, FVector2D(Root - TipPoint));
				Mesh.Indices.Append({Edge, First, First + 1});
			}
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

	// Large patches of lush (x) and dry (y) meadow, in global AC metres. The
	// terrain shader (ACEOutdoorMeadowPatches in OutdoorGroundSurfaces.ush)
	// uses the same formula so the ground past the blades matches them.
	FVector2f MeadowPatches(double X, double Y)
	{
		const double Broad = .5 + .5 * (.55 * FMath::Sin(X * .041 + 1.7 * FMath::Sin(Y * .029))
			+ .45 * FMath::Cos(Y * .037 - 1.3 * FMath::Sin(X * .023 + .8)));
		const double Local = .5 + .5 * (.6 * FMath::Sin(X * .19 + 1.4 * FMath::Sin(Y * .23 + 2.1))
			+ .4 * FMath::Cos(Y * .17 - 1.1 * FMath::Sin(X * .13)));
		const float Lush = FMath::SmoothStep(.38f, .78f, float(.75 * Broad + .25 * Local));
		const float Dry = FMath::SmoothStep(.58f, .88f, float(.45 * (1. - Broad) + .55 * Local)) * (1.f - Lush);
		return {Lush, Dry};
	}

	/** 0 = thin, short stand, 1 = lush, thick stand. Follows the lush/dry colour
	 *  patches (so the ground colour agrees) plus pockets about 20 m across. */
	float MeadowLushness(double X, double Y)
	{
		const FVector2f Patches = MeadowPatches(X, Y);
		const FVector2D At(X, Y);
		const float Pockets = FMath::PerlinNoise2D(At * .047 + FVector2D(-31.7, 12.9)) +
			.45f * FMath::PerlinNoise2D(At * .13 + FVector2D(5.3, -44.1));
		return FMath::Clamp(.55f + .40f * Patches.X - .50f * Patches.Y + .55f * Pockets, 0.f, 1.f);
	}

	FLinearColor ApplyMeadowPatches(FLinearColor Color, const FVector2f& Patches)
	{
		Color = FMath::Lerp(Color, Color * FLinearColor(.50f, .68f, .55f), Patches.X);
		Color = FMath::Lerp(Color, FLinearColor(Color.R * 1.30f + .008f, Color.G * 1.04f, Color.B * .70f, Color.A), Patches.Y);
		return Color;
	}

	void AddMixedMeadow(FCoverMesh& Mesh, const FVector& Root, const FVector& Normal, double Scale,
		const FVector2D& Location, const FLinearColor& Ground, int32 Seed, bool bDetailed)
	{
		FRandomStream Random(Seed);
		const float Moisture = FMath::SmoothStep(-.36f, .36f, FMath::PerlinNoise2D(Location * .21));
		const float Neighborhood = FMath::PerlinNoise2D(Location * .19 + FVector2D(19., -8.));
		const float EdgeVariation = FMath::PerlinNoise2D(Location * .71);
		const float Stand = FMath::SmoothStep(-.20f, .38f, Neighborhood + .31f * EdgeVariation);
		// Darker than the first pass; the meadow read as too light.
		const FLinearColor Olive(.133f, .171f, .055f), BlueGreen(.058f, .132f, .056f), Young(.097f, .185f, .035f);
		const FVector2f Patches = MeadowPatches(Location.X, Location.Y);
		const int32 BladeCount = bDetailed ? ACEOutdoorTuning::NearBlades() : ACEOutdoorTuning::FarBlades();
		const int32 TallCount = Random.FRand() < Stand * .78f ? (bDetailed ? 5 : 1) : 0;
		const double CrownHeading = Random.FRandRange(0.f, float(UE_TWO_PI));
		const double CrownHeight = Random.FRandRange(.63f, FMath::Lerp(.85f, 1.14f, Stand));
		for (int32 Index = 0; Index < BladeCount; ++Index)
		{
			const bool bTall = Index < TallCount;
			const double Heading = bTall ? CrownHeading + Index * 2.399963 + Random.FRandRange(-.27f, .27f) :
				Random.FRandRange(0.f, float(UE_TWO_PI));
			const FVector Along = FVector::VectorPlaneProject(
				FVector(FMath::Cos(Heading), FMath::Sin(Heading), 0.), Normal).GetSafeNormal();
			const FVector Side = FVector::CrossProduct(Normal, Along);
			const bool bLow = !bTall && Random.FRand() < .77f;
			const float Spread = bTall ? .035f : .20f;
			const FVector Foot = Root + Scale * (Along * Random.FRandRange(-Spread, Spread) +
				Side * Random.FRandRange(-Spread, Spread)) - FVector::UpVector * (.014 * Scale);
			const double Height = bLow ? Random.FRandRange(.12f, .26f) : bTall ?
				CrownHeight * Random.FRandRange(.71f, 1.07f) : Random.FRandRange(.25f, .51f);
			const float Width = bTall ? Random.FRandRange(.005f, .011f) : Random.FRandRange(.010f, .019f);
			const float Lean = bLow ? Random.FRandRange(.74f, 1.57f) : Random.FRandRange(.27f, .68f);
			const FLinearColor Species = bLow ? FMath::Lerp(Olive, Young, Moisture) :
				bTall ? FMath::Lerp(Olive, BlueGreen, .35f * Moisture) : FMath::Lerp(Young, BlueGreen, Moisture);
			const FLinearColor Color = ApplyMeadowPatches(FMath::Lerp(Species, Ground, .24f), Patches) * Random.FRandRange(.74f, 1.08f);
			AddMeadowBlade(Mesh, Foot, Along, Normal, Height * Scale, Width * Scale, Color,
				Lean, bLow ? .22 : .12, bDetailed && bTall ? 2 : 1, !bDetailed);
		}
		if (bDetailed && TallCount > 0 && Random.FRand() < .24f * Stand)
		{
			const double Heading = Random.FRandRange(0.f, float(UE_TWO_PI));
			const FVector Bend(FMath::Cos(Heading), FMath::Sin(Heading), 0.);
			AddFoxtail(Mesh, Random, Root, Bend, Normal, Scale, FMath::Lerp(Olive, Ground, .27f));
		}
		if (!bDetailed || Random.FRand() > FMath::Lerp(.045f, .32f, Moisture)) return;

		// Low rosettes occupy the spaces below the grass canopy.
		const bool bUprightWeed = Stand > .57f && Random.FRand() < .34f;
		const int32 Leaves = bUprightWeed ? 4 : 3;
		const double Heading = Random.FRandRange(0.f, float(UE_TWO_PI));
		const FLinearColor LeafColor = FMath::Lerp(FLinearColor(.082f, .177f, .063f), Ground, .22f);
		for (int32 Index = 0; Index < Leaves; ++Index)
		{
			const double Angle = Heading + Index * 2.399963;
			const FVector Along = FVector::VectorPlaneProject(
				FVector(FMath::Cos(Angle), FMath::Sin(Angle), 0.), Normal).GetSafeNormal();
			AddRoundedLeaf(Mesh, Root + Normal * (.036 * Scale), Along, Normal,
				Scale * Random.FRandRange(.12f, .25f), Scale * Random.FRandRange(.027f, .051f),
				Scale * (bUprightWeed ? Random.FRandRange(.095f, .23f) : Random.FRandRange(.027f, .075f)),
				LeafColor * Random.FRandRange(.85f, 1.17f), .05f);
		}
	}

	void AddDandelion(FCoverMesh& Mesh, FRandomStream& Random, const FVector& Root, const FVector& Normal,
		const FVector& Bend, double Scale, bool bSeedHead)
	{
		const double Height = Scale * Random.FRandRange(.28f, .52f);
		const FVector Tip = AddMeadowBlade(Mesh, Root, Bend, Normal, Height, .0032 * Scale,
			FLinearColor(.13f, .24f, .057f), .16, 0., 2);
		const double Wind = MeadowWindWeight(Height, 1.);
		const FVector Side(-Bend.Y, Bend.X, 0.);
		const FVector Up = FVector::UpVector;
		const double Radius = Scale * (bSeedHead ? Random.FRandRange(.033f, .051f) : Random.FRandRange(.027f, .040f));
		const int32 Center = bSeedHead ? INDEX_NONE :
			Mesh.Add(Tip, Up, FLinearColor(.89f, .36f, .016f), Wind, {}, FVector2D(Root - Tip));
		const int32 Rays = bSeedHead ? 19 : 12;
		for (int32 Ray = 0; Ray < Rays; ++Ray)
		{
			const double Angle = Ray * 2.399963;
			const FVector Horizontal = Bend * FMath::Cos(Angle) + Side * FMath::Sin(Angle);
			const double Z = bSeedHead ? (2. * Ray + 1.) / Rays - 1. : Random.FRandRange(.18f, .47f);
			const FVector Outward = Horizontal * FMath::Sqrt(1. - Z * Z) + Up * Z;
			const FVector Across = FVector::CrossProduct(Up, Horizontal);
			const FVector End = Tip + Outward * (Radius * Random.FRandRange(.81f, 1.12f));
			if (bSeedHead)
			{
				const FLinearColor Fluff = FLinearColor(.88f, .87f, .75f) * Random.FRandRange(.82f, 1.06f);
				const FVector Inner = FMath::Lerp(Tip, End, .60);
				const FVector Cross = FVector::CrossProduct(Outward, Across);
				for (const FVector& Tangent : {Across, Cross})
				{
					const FVector Left = End - Tangent * (.22 * Radius), Right = End + Tangent * (.22 * Radius);
					const FVector Rim = End + Outward * (.055 * Radius);
					const int32 Edge = Mesh.Add(Left, Outward, Fluff, Wind, {}, FVector2D(Root - Left));
					Mesh.Add(Right, Outward, Fluff, Wind, {}, FVector2D(Root - Right));
					Mesh.Add(Inner, Outward, Fluff * .74f, Wind, {}, FVector2D(Root - Inner));
					Mesh.Add(Rim, Outward, Fluff, Wind, {}, FVector2D(Root - Rim));
					Mesh.Indices.Append({Edge, Edge + 2, Edge + 1, Edge, Edge + 1, Edge + 3});
				}
				continue;
			}
			const FLinearColor Color(1.f, .72f, .034f);
			const FVector Left = End - Across * (.18 * Radius), Right = End + Across * (.18 * Radius);
			const FVector Outer = End + Outward * (.04 * Radius);
			const int32 Edge = Mesh.Add(Left, Outward, Color * .89f, Wind, {}, FVector2D(Root - Left));
			Mesh.Add(Right, Outward, Color, Wind, {}, FVector2D(Root - Right));
			Mesh.Add(Outer, Outward, Color, Wind, {}, FVector2D(Root - Outer));
			Mesh.Indices.Append({Center, Edge, Edge + 1, Edge, Edge + 2, Edge + 1});
		}
	}

	void AddMeadowGroundcover(FCoverMesh& Mesh, const FVector& Root, const FVector& Normal,
		const FVector2D& Location, const FLinearColor& Ground, double Scale, float GrassWeight, float GrassPaint, int32 Seed)
	{
		const float Patch = FMath::SmoothStep(-.35f, .32f, FMath::PerlinNoise2D(Location * .38));
		FRandomStream Random(Seed);
		const float Coverage = GrassWeight * FMath::Lerp(1.f, .92f, GrassPaint) * FMath::Lerp(.85f, 1.f, Patch);
		if (Random.FRand() >= Coverage) return;

		const float PlantMix = FMath::PerlinNoise2D(Location * .23 + FVector2D(31., -17.));
		const bool bClover = PlantMix > -.12f;
		const FLinearColor Grass = FMath::Lerp(FLinearColor(.111f, .183f, .062f),
			FLinearColor(.181f, .221f, .074f), Patch);
		const FLinearColor Turf = FMath::Lerp(Grass, Ground, .28f);
		const float FineMix = FMath::SmoothStep(-.31f, .29f, PlantMix);
		const float TallerPatch = FMath::SmoothStep(-.18f, .40f,
			FMath::PerlinNoise2D(Location * .46 + FVector2D(-17., 13.)) + .19f * (Patch - .5f));
		const FLinearColor SilverGreen = FMath::Lerp(FLinearColor(.094f, .205f, .100f), Ground, .18f);
		const FLinearColor DryGreen = FMath::Lerp(FLinearColor(.225f, .235f, .088f), Ground, .23f);
		const float Heading = Random.FRandRange(0.f, float(UE_TWO_PI));
		const double Size = Scale * Random.FRandRange(.72f, 1.24f);
		const int32 FineBlades = FMath::RoundToInt(FMath::Lerp(10.f, FMath::Lerp(35.f, 50.f, Patch), GrassWeight));
		for (int32 Index = 0; Index < FineBlades; ++Index)
		{
			// Opposing sprays start on either side of the crown and meet over the middle.
			const bool bCrossing = Index % 3 == 0;
			const double Angle = bCrossing ? Heading + (Index % 2) * UE_PI + Random.FRandRange(-.88f, .88f) :
				Heading + Index * 2.399963 + Random.FRandRange(-.33f, .33f);
			const FVector Along = FVector::VectorPlaneProject(
				FVector(FMath::Cos(Angle), FMath::Sin(Angle), 0.), Normal).GetSafeNormal();
			const FVector Side = FVector::CrossProduct(Normal, Along);
			const float Spread = bCrossing ? Random.FRandRange(-.21f, -.10f) : Random.FRandRange(.025f, .24f);
			const FVector Foot = Root + Size * (Along * Spread + Side * Random.FRandRange(-.055f, .055f))
				- FVector::UpVector * (.014 * Scale);
			const float Kind = Random.FRand();
			const bool bFineUpright = !bCrossing && Kind < FMath::Lerp(.27f, .55f, TallerPatch);
			const bool bDryBlade = Kind > FMath::Lerp(.78f, .93f, FineMix);
			const float Height = bFineUpright ? Random.FRandRange(.24f, FMath::Lerp(.39f, .59f, TallerPatch)) :
				bCrossing ? Random.FRandRange(.26f, FMath::Lerp(.39f, .51f, TallerPatch)) :
				bDryBlade ? Random.FRandRange(.095f, .19f) : Random.FRandRange(.15f, .30f);
			const float Width = bCrossing ? Random.FRandRange(.017f, .026f) :
				bFineUpright ? Random.FRandRange(.008f, .016f) : Random.FRandRange(.011f, .022f);
			const FLinearColor Blade = bFineUpright ? SilverGreen : bDryBlade ? DryGreen : Turf;
			const float Lean = bCrossing ? Random.FRandRange(.81f, 1.31f) :
				bFineUpright ? Random.FRandRange(.18f, .56f) : Random.FRandRange(.51f, 1.13f);
			const bool bCurved = bCrossing && Index % 6 == 0 && Patch > .48f;
			AddMeadowBlade(Mesh, Foot, Along, Normal, Size * Height, Size * Width,
				Blade * Random.FRandRange(.78f, 1.21f), Lean, bCrossing ? .31 : .14, bCurved ? 2 : 1);
		}
		FRandomStream FlowerRandom(Seed ^ 0x4ab9da5);
		const float FlowerPatch = FMath::SmoothStep(-.12f, .30f,
			FMath::PerlinNoise2D(Location * .43 + FVector2D(7., -29.)));
		if (FlowerRandom.FRand() < GrassWeight * FMath::Lerp(.022f, .13f, FlowerPatch))
		{
			const FVector Bend(FMath::Cos(Heading), FMath::Sin(Heading), 0.);
			AddDandelion(Mesh, FlowerRandom, Root, Normal, Bend, Scale, FlowerRandom.FRand() < .42f);
		}
		// Keep the low leaf clusters within patches of grass, with taller turf above them.
		if (Random.FRand() > (bClover ? .55f * FMath::SmoothStep(-.12f, .25f, PlantMix) : .15f)) return;
		const FLinearColor Color = FMath::Lerp(FLinearColor(.079f, .155f, .051f), Ground, .20f);
		const FVector Crown = Root + FVector::UpVector * (Scale * Random.FRandRange(.041f, .075f));
		const int32 LeafCount = bClover ? 3 : 4;
		for (int32 Index = 0; Index < LeafCount; ++Index)
		{
			const double Angle = Heading + Index * UE_TWO_PI / LeafCount + Random.FRandRange(-.16f, .16f);
			const FVector Along = FVector::VectorPlaneProject(
				FVector(FMath::Cos(Angle), FMath::Sin(Angle), 0.), Normal).GetSafeNormal();
			const double Length = Size * (bClover ? Random.FRandRange(.035f, .081f) : Random.FRandRange(.08f, .15f));
			const double Width = Length * (bClover ? .39 : .23);
			AddRoundedLeaf(Mesh, Crown, Along, Normal, Length, Width, Size * Random.FRandRange(.015f, .033f),
				Color * Random.FRandRange(.88f, 1.11f), bClover ? .10f : .045f);
		}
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

	// Every stock tree that drops branches: the conifers with crown profiles and the grassland broadleaves.
	bool ShedsBranches(uint32 Setup)
	{
		if (ACEOutdoorStudy::ConiferProfile(Setup)) return true;
		switch (Setup)
		{
		case 0x02000246u: case 0x02000240u: case 0x020003EAu: case 0x020004BEu: case 0x0200062Bu: case 0x0200062Cu:
			return true;
		default: return false;
		}
	}

	// Rough crown radius (AC metres) of a branch-shedding tree; the stock scale changes it only a little.
	float CanopyRadius(uint32 Setup, float Scale)
	{
		float Base = 3.5f;
		switch (Setup)
		{
		case 0x020003EAu: Base = 7.f; break; // Large spreading broadleaf.
		case 0x020004BEu: Base = 5.f; break; // Tall weeping broadleaf.
		case 0x02000246u: case 0x02000240u: Base = 4.5f; break;
		case 0x0200062Bu: case 0x0200062Cu: case 0x02000257u: Base = 2.8f; break; // Small round trees, sapling.
		case 0x020002DAu: Base = 5.f; break; // Tall rust pine.
		default: break;
		}
		return Base * FMath::Clamp(FMath::Sqrt(float(Scale)), .8f, 1.25f);
	}

	// A fallen branch lying on the ground: a bent, tapering five-sided tube (Rings x 5 vertices),
	// with up to two side shoots. Weathered wood greys toward the tip.
	void AddFallenBranch(FCoverMesh& Mesh, FRandomStream& Random, const FVector& Root, const FVector& Up,
		const FVector& Along, double Length, double Radius, const FLinearColor& Bark, int32 Shoots)
	{
		constexpr int32 Sides = 5, Rings = 4;
		const FVector Side = FVector::CrossProduct(Up, Along).GetSafeNormal();
		const double Bend = Random.FRandRange(-.22f, .22f);
		const double Lift = Random.FRandRange(.0f, .6f); // Thin ends rest on the grass, not in the soil.
		auto Spine = [&](double T)
		{
			return Root + Along * (T * Length) + Side * (Bend * Length * FMath::Sin(PI * T)) +
				Up * (Radius * (.55 + Lift * T));
		};
		const int32 Start = Mesh.Positions.Num();
		for (int32 Ring = 0; Ring < Rings; ++Ring)
		{
			const double T = Ring / double(Rings - 1);
			const FVector Center = Spine(T);
			const FVector Tangent = (Spine(FMath::Min(T + .05, 1.)) - Spine(FMath::Max(T - .05, 0.))).GetSafeNormal();
			const FVector A = FVector::CrossProduct(Tangent, Up).GetSafeNormal();
			const FVector B = FVector::CrossProduct(A, Tangent);
			const double R = Radius * FMath::Lerp(1., .32, T) * Random.FRandRange(.9f, 1.1f);
			const FLinearColor Wood = FMath::Lerp(Bark, FLinearColor(.16f, .145f, .125f), float(.45 * T));
			for (int32 Point = 0; Point < Sides; ++Point)
			{
				const double Angle = Point * UE_TWO_PI / Sides + Ring * .4;
				const FVector Out = FMath::Cos(Angle) * A + FMath::Sin(Angle) * B;
				const float Shade = .70f + .30f * float(FMath::Max(0., FVector::DotProduct(Out, Up)));
				Mesh.Add(Center + Out * R, Out, Wood * Shade, 0., {2. + Point / double(Sides), T});
				if (Ring == 0) continue;
				const int32 Left = Start + Ring * Sides + Point;
				const int32 Right = Start + Ring * Sides + (Point + 1) % Sides;
				Mesh.Indices.Append({Left - Sides, Left, Right - Sides, Right - Sides, Left, Right}); // As AddBough.
			}
		}
		for (int32 Shoot = 0; Shoot < Shoots; ++Shoot)
		{
			const double T = Random.FRandRange(.3f, .75f);
			const double Turn = (Random.FRand() < .5f ? -1. : 1.) * Random.FRandRange(.45f, .9f);
			const FVector Out = (Along * FMath::Cos(Turn) + Side * FMath::Sin(Turn)).GetSafeNormal();
			AddFallenBranch(Mesh, Random, Spine(T) - Up * (Radius * .55), Up, Out,
				Length * Random.FRandRange(.22f, .4f), Radius * .45, Bark, 0);
		}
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
			if (!ShedsBranches(Tree.SetupId)) continue;
			const bool bBroadleaf = !ACEOutdoorStudy::ConiferProfile(Tree.SetupId);
			// The originally studied trees keep their full litter; the rest get a lighter one (performance).
			const bool bStudied = Tree.SetupId == ACEOutdoorStudy::BroadleafSetup || Tree.SetupId == ACEOutdoorStudy::TreeSetup ||
				Tree.SetupId == 0x020002D3u || Tree.SetupId == 0x020002D8u || Tree.SetupId == 0x020002D9u;
			if (Mesh.Indices.Num() > 45000 || Clusters.Indices.Num() > 150000) break;
			const FVector SeedPoint = Tree.OriginAc * 100.;
			const uint32 Seed = HashCombineFast(HashCombineFast(Block.LandblockId, Tree.SetupId),
				HashCombineFast(GetTypeHash(FMath::RoundToInt(SeedPoint.X)), GetTypeHash(FMath::RoundToInt(SeedPoint.Y))));
			FRandomStream Random{int32(Seed)};
			const double Spread = FMath::Clamp(double(CanopyRadius(Tree.SetupId, Tree.Scale)) / 4.2, .60, 1.70);
			for (int32 Item = 0, Items = bStudied ? 176 : 80; Item < Items; ++Item)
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
		// Fallen branches (0.5-1.2 m) and the odd snapped bough under every stock tree, about 1-2 per tree.
		// Five-sided tubes of four rings: about 30-90 triangles a branch, capped per landblock.
		int32 Branches = 0;
		for (const auto& Tree : Trees)
		{
			if (!ShedsBranches(Tree.SetupId)) continue;
			if (Branches >= 500) break;
			const FVector SeedPoint = Tree.OriginAc * 100.;
			FRandomStream Random{int32(HashCombineFast(HashCombineFast(Block.LandblockId, 0x7b1d0a3fu),
				HashCombineFast(GetTypeHash(FMath::RoundToInt(SeedPoint.X)), GetTypeHash(FMath::RoundToInt(SeedPoint.Y)))))};
			const bool bConifer = ACEOutdoorStudy::ConiferProfile(Tree.SetupId) != nullptr;
			const int32 Count = Random.RandRange(CanopyRadius(Tree.SetupId, Tree.Scale) > 4.f ? 1 : 0, 3);
			for (int32 Item = 0; Item < Count; ++Item)
			{
				const double Angle = Random.FRandRange(0.f, float(UE_TWO_PI));
				const double Radius = FMath::Lerp(.8, 1.15, double(Random.FRand())) * CanopyRadius(Tree.SetupId, Tree.Scale) * FMath::Sqrt(double(Random.FRand()) * .85 + .15);
				const FVector2D Where(Tree.OriginAc.X + FMath::Cos(Angle) * Radius, Tree.OriginAc.Y + FMath::Sin(Angle) * Radius);
				FVector Ground, Up;
				if (!SampleDebrisGround(Land, Sampler, Where, Block.WorldScale, Ground, Up)) continue;
				const double Yaw = Random.FRandRange(0.f, float(UE_TWO_PI));
				const FVector Along = FVector::VectorPlaneProject(FVector(FMath::Cos(Yaw), FMath::Sin(Yaw), 0.), Up).GetSafeNormal();
				const double S = Block.WorldScale;
				const bool bBough = Random.FRand() < .12f; // A rarer snapped limb, 1.6-2.4 m.
				const double Length = S * (bBough ? Random.FRandRange(1.6f, 2.4f) : Random.FRandRange(.5f, 1.2f));
				const double Thickness = S * (bBough ? Random.FRandRange(.045f, .07f) : Random.FRandRange(.014f, .032f));
				const FLinearColor Bark = (bConifer ? FLinearColor(.105f, .068f, .042f) : FLinearColor(.125f, .098f, .072f)) *
					Random.FRandRange(.8f, 1.25f);
				AddFallenBranch(Clusters, Random, Ground - Along * (.5 * Length), Up, Along, Length, Thickness, Bark,
					Random.RandRange(bBough ? 1 : 0, 2));
				++Branches;
			}
		}
		UE_LOG(LogTemp, Verbose, TEXT("ACE fallen branches %08X: %d"), Block.LandblockId, Branches);
		if (UE_LOG_ACTIVE(LogTemp, VeryVerbose))
		{
			TMap<uint32, int32> Seen;
			for (const auto& Tree : Trees) ++Seen.FindOrAdd(Tree.SetupId);
			for (const auto& Pair : Seen)
				UE_LOG(LogTemp, VeryVerbose, TEXT("ACE scenery %08X: setup %08X x%d%s"), Block.LandblockId, Pair.Key, Pair.Value,
					ShedsBranches(Pair.Key) ? TEXT(" (tree)") : TEXT(""));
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

	struct FGeneratedGroundCover
	{
		FCoverMesh Mesh;
		FCoverMesh Meadow[3];
		bool bGrassCell = false;
		bool bUsedImportedGrass = false;
		bool bDistantGrass = false;
	};

	void GenerateCellCover(FGeneratedGroundCover& CoverResult, const FACEBuiltLandblockMesh& Land,
		const ACEOutdoorVegetation::FGroundTile& GroundTile, int32 CellX, int32 CellY, double Scale,
		bool bDetailedGrass, bool bDetailedClover, const ACELegionsSky::FGrass* ImportedGrass, bool bImportedOnly,
		bool bStreamed = false)
	{
		TRACE_CPUPROFILER_EVENT_SCOPE(ACE_GenerateGrassCell);
		const FCoverProfile Cover[4] = {CoverProfile(GroundTile.Types[0]), CoverProfile(GroundTile.Types[1]),
			CoverProfile(GroundTile.Types[2]), CoverProfile(GroundTile.Types[3])};
		if (Cover[0].Density + Cover[1].Density + Cover[2].Density + Cover[3].Density <= 0.f) return;

		FCoverMesh& Mesh = CoverResult.Mesh;
		auto& Meadow = CoverResult.Meadow;
#if WITH_DEV_AUTOMATION_TESTS
		static const bool bCaptureMeadow = FParse::Param(FCommandLine::Get(), TEXT("ACEOutdoorMeadowCloseup"));
#else
		constexpr bool bCaptureMeadow = false;
#endif
		const double WorldX = double(Land.LandblockId >> 24) * BlockSize + CellX * CellSize;
		const double WorldY = double((Land.LandblockId >> 16) & 255u) * BlockSize + CellY * CellSize;
		FRandomStream Random(int32(Land.LandblockId ^ uint32((CellX * CellDim + CellY + 1) * 0x1F123BB5u)));
		FRandomStream AccentRandom(Random.GetInitialSeed() ^ 0x26eb78a1);
		// Stratify tuft locations so lush areas fill evenly while the authored blends
		// and world-space variation retain bare patches between pockets of growth.
		const bool bGrassCell = CoverResult.bGrassCell = IsGrass(GroundTile.Types[0]) || IsGrass(GroundTile.Types[1]) ||
			IsGrass(GroundTile.Types[2]) || IsGrass(GroundTile.Types[3]);
		if (!bGrassCell) ImportedGrass = nullptr;
		CoverResult.bDistantGrass = bStreamed && bGrassCell && !bDetailedGrass;
		static const bool bLegacyCustom = FParse::Param(FCommandLine::Get(), TEXT("ACEGrassLegacyCustom"));
		static const bool bPreviousDensity = FParse::Param(FCommandLine::Get(), TEXT("ACEGrassPreviousDensity"));
		static const bool bPreviousLook = FParse::Param(FCommandLine::Get(), TEXT("ACEGrassPreviousLook"));
		const bool bLayeredMeadow = !bImportedOnly && !ImportedGrass && !bLegacyCustom;
		const bool bDenseMeadow = bLayeredMeadow && !bPreviousDensity;
		const bool bMixedMeadow = bDenseMeadow && !bPreviousLook;
		const bool bInstancedPilot = bStreamed && bLayeredMeadow && ACEOutdoorTuning::InstancedGrass();
		const FVector4f GrassLayers(IsGrass(GroundTile.Types[0]) ? 1.f : 0.f, IsGrass(GroundTile.Types[1]) ? 1.f : 0.f,
			IsGrass(GroundTile.Types[2]) ? 1.f : 0.f, IsGrass(GroundTile.Types[3]) ? 1.f : 0.f);
		const bool bNativeLegionsScale = ImportedGrass && !UseLegacyLegionsGrassScale();
		constexpr int32 LegionsBins = 6; // One clump per 4 m square in a 24 m AC1 cell.
		struct FLegionsCandidate
		{
			FVector2D Target;
			FVector2D UV;
			FVector Root;
			FVector Normal;
			FVector Bend;
			FLinearColor Tint;
			double Score = TNumericLimits<double>::Max();
			float Growth = 0.f;
		};
		FLegionsCandidate LegionsCandidates[LegionsBins][LegionsBins];
		const auto GrassCoverageAt = [&GrassLayers](const FVector4f& Weights)
		{
			return Weights.X * GrassLayers.X + Weights.Y * GrassLayers.Y +
				Weights.Z * GrassLayers.Z + Weights.W * GrassLayers.W;
		};
		if (bNativeLegionsScale)
		{
			FRandomStream LegionsRandom(Random.GetInitialSeed() ^ 0x2bb975ab);
			for (int32 Y = 0; Y < LegionsBins; ++Y)
				for (int32 X = 0; X < LegionsBins; ++X)
				{
					const float TargetU = (X + LegionsRandom.FRandRange(.27f, .73f)) / LegionsBins;
					const float TargetV = (Y + LegionsRandom.FRandRange(.27f, .73f)) / LegionsBins;
					LegionsCandidates[Y][X].Target = FVector2D(TargetU, TargetV);
				}
		}
		bool& bUsedImportedGrass = CoverResult.bUsedImportedGrass;
		const bool bDetailedTurf = bDetailedGrass && !bNativeLegionsScale;
		// Streamed cells trade some tuft roots for a smaller upload. Keep the
		// layered blades, flowers and the interactive material in the near tier.
		const int32 CandidateDim = bGrassCell ? (bDetailedTurf ? (bStreamed ? 64 : 90) : (bStreamed ? ACEOutdoorTuning::FarDensity() : 64)) : 56;
		const float CandidateCompensation = FMath::Square(56.f / CandidateDim);
		// Each gap triangle needs ten existing turf triangles in this cell to pay for it.
		constexpr int32 GapBladeCost = 30;
		int32 MeadowFillCredits = 0;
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
				const float CandidateRoll = Chance;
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
				const bool bGap = Layer == INDEX_NONE;
				// The instanced pilot draws the grass itself; keep only the other cover here.
				if (bInstancedPilot && (bGap || IsGrass(GroundTile.Types[Layer]))) continue;
				const float GrassWeight = bMixedMeadow && bDetailedGrass ?
					FMath::SmoothStep(.54f, .89f, GrassCoverageAt(Coverage)) : 0.f;
				bool bGroundcoverOnly = false;
				if (bGap)
				{
					if (!bLayeredMeadow) continue;
					if (bDenseMeadow)
					{
						const float Weight = GrassCoverageAt(Coverage);
						// The terrain blend drives the canopy. Paint and growth thin it
						// within grassland without opening a gap at every brown texel.
						const float Fill = FMath::SmoothStep(.38f, .85f, Weight) *
							FMath::Lerp(bMixedMeadow ? .80f : .69f, .98f, GrassPaint) *
							FMath::Lerp(bMixedMeadow ? .87f : .77f, 1.f, FMath::SmoothStep(.12f, .78f, Growth));
						const float FillRoll = FMath::Frac(CandidateRoll * 9.731f + .37f);
						if (FillRoll >= Fill)
						{
							if (GrassWeight <= 0.f) continue;
							bGroundcoverOnly = true;
						}
					}
					else if (MeadowFillCredits < GapBladeCost || GrassPaint < .54f ||
						Growth < .46f || GrassCoverageAt(Coverage) < .85f) continue;
				}

				const float LocalX = CellX * CellSize + OffsetX, LocalY = CellY * CellSize + OffsetY;
				float Elevation = 0.f;
				FVector GroundNormal;
				if (!FACELandblockMeshBuilder::SampleHeightAc(Land, LocalX, LocalY, Elevation, &GroundNormal) ||
					GroundNormal.Z < .66 || FACELandblockMeshBuilder::GetWaterDepthAc(Land, LocalX, LocalY) > .11f) continue;
				GroundNormal.X *= -1.;
				const FVector Root(-LocalX * Scale, LocalY * Scale, Elevation * Scale);
				if (GrassWeight > 0.f)
				{
					// Short grass can bridge gaps where the taller tuft layer was rejected.
					const int32 Seed = int32(HashCombineFast(uint32(Random.GetInitialSeed()) ^ 0x7977581du,
						uint32(Y * CandidateDim + X)));
					AddMeadowGroundcover(Mesh, Root, GroundNormal, FVector2D(Px, Py), Ground, Scale * (bStreamed ? 1.07 : 1.),
						GrassWeight, GrassPaint, Seed);
				}
				if (bGroundcoverOnly) continue;
				if (bGap)
				{
					const FVector4f Weights(Coverage.X * GrassLayers.X, Coverage.Y * GrassLayers.Y,
						Coverage.Z * GrassLayers.Z, Coverage.W * GrassLayers.W);
					const FLinearColor Tint = (Cover[0].Tint * Weights.X + Cover[1].Tint * Weights.Y +
						Cover[2].Tint * Weights.Z + Cover[3].Tint * Weights.W) * (1.f / GrassCoverageAt(Coverage));
					const int32 Seed = int32(HashCombineFast(uint32(Random.GetInitialSeed()) ^ 0x0c765325u,
						uint32(Y * CandidateDim + X)));
					const FLinearColor Blade = FMath::Lerp(Ground, Tint, .72f);
					const int32 BladeCount = bDenseMeadow ? (bDetailedGrass ? 12 : 2) : 1;
					if (bMixedMeadow)
						AddMixedMeadow(Mesh, Root, GroundNormal, CoverResult.bDistantGrass ? Scale * 1.34 : Scale,
							FVector2D(Px, Py), Ground, Seed, bDetailedGrass);
					else
					{
						for (int32 BladeIndex = 0; BladeIndex < BladeCount; ++BladeIndex)
						{
							const float Variation = 1.f - float(BladeIndex % 5) * .035f;
							const int32 BladeSeed = Seed ^ int32(uint32(BladeIndex) * 0x61e37a13u);
							AddMeadowGapBlade(Mesh, Root, GroundNormal, Scale, Blade * Variation, BladeSeed, bDenseMeadow);
						}
					}
					if (bDenseMeadow && bDetailedGrass)
					{
						FRandomStream Blooms(Seed ^ 0x6a1dd835);
						const float Patch = FMath::SmoothStep(.45f, .76f,
							.5f + FMath::PerlinNoise2D(FVector2D(Px * .39 + 19., Py * .36 - 8.)));
						if (Blooms.FRand() < Patch * .055f * GrassCoverageAt(Coverage))
						{
							const double Direction = Blooms.FRandRange(0.f, float(UE_TWO_PI));
							const FVector Bend(FMath::Cos(Direction), FMath::Sin(Direction), 0.);
							AddMeadowStem(Mesh, Blooms, Root, Bend, GroundNormal, Scale, Blade, true, true);
						}
					}
					if (!bDenseMeadow) MeadowFillCredits -= GapBladeCost;
					continue;
				}
				const FCoverProfile& Profile = Cover[Layer];
				const int32 Type = GroundTile.Types[Layer];
				const FLinearColor Color = FMath::Lerp(Ground, Profile.Tint, .28f) * Random.FRandRange(.75f, 1.19f);
				const double Angle = Random.FRandRange(0.f, float(UE_TWO_PI));
				const FVector Bend(FMath::Cos(Angle), FMath::Sin(Angle), 0.);
				if (IsGrass(Type))
				{
					if (CoverResult.bDistantGrass)
					{
						FCoverProfile DistantProfile = Profile;
						DistantProfile.Width *= 1.50f;
						DistantProfile.Height *= 1.19f;
						AddGrassTurf(&Mesh, Random, Root, GroundNormal, DistantProfile, Type, Scale, Angle, Color, Growth, false, 0.f);
						continue;
					}
					const float MeadowGrowth = FMath::Clamp(.5f + FMath::PerlinNoise2D(FVector2D(Px * .15, Py * .15))
						+ .38f * (Growth - .5f), 0.f, 1.f);
					const float Dryness = FMath::SmoothStep(.48f, .80f,
						.5f + FMath::PerlinNoise2D(FVector2D(Px * .086 + 51., Py * .086 - 23.)));
					const FLinearColor Grass = FMath::Lerp(FMath::Lerp(Ground, Profile.Tint, .72f),
						FLinearColor(.31f, .272f, .106f), Dryness * .52f)
						* FMath::Lerp(.85f, 1.28f, MeadowGrowth);
					float MeadowFill = 0.f;
					if (bLayeredMeadow)
					{
						const float GrassCoverage = GrassCoverageAt(Coverage);
						MeadowFill = FMath::SmoothStep(.60f, .94f, GrassCoverage) * FMath::SmoothStep(.21f, .83f, GrassPaint);
						if (Type == 0x09) MeadowFill *= FMath::SmoothStep(.52f, .83f, Growth);
					}
					// Keep the same random stream so the AC1 acceptance grid, including
					// the bare patches and terrain transitions, matches both styles.
					const int32 TurfStart = Mesh.Indices.Num();
					AddGrassTurf(ImportedGrass ? nullptr : &Mesh, Random, Root, GroundNormal, Profile, Type,
						Scale, Angle, Grass, MeadowGrowth, bDetailedTurf, MeadowFill);
					if (bLayeredMeadow && !bDenseMeadow) MeadowFillCredits += Mesh.Indices.Num() - TurfStart;
					if (bNativeLegionsScale)
					{
						// Choose an existing accepted turf root closest to the bin's jittered center.
						// Keep sparse patches sparse by rejecting roots outside the grass-dominant blend.
						if (GrassCoverageAt(Coverage) >= .55f && GrassPaint >= .18f)
						{
							const FVector2D UV(U, V);
							const int32 BinX = FMath::Min(LegionsBins - 1, FMath::FloorToInt(U * LegionsBins));
							const int32 BinY = FMath::Min(LegionsBins - 1, FMath::FloorToInt(V * LegionsBins));
							auto& Candidate = LegionsCandidates[BinY][BinX];
							const double Score = FVector2D::DistSquared(UV, Candidate.Target);
							if (Score < Candidate.Score)
								Candidate = {Candidate.Target, UV, Root, GroundNormal, Bend, Grass, Score, MeadowGrowth};
						}
					}
					else if (ImportedGrass)
					{
						AddLegionsTurf(Mesh, *ImportedGrass, Root, GroundNormal, Bend, Profile, Grass, Scale, MeadowGrowth);
						bUsedImportedGrass = true;
					}
					if (bImportedOnly) continue;
					const float Stems = AccentRandom.FRand();
					const float Flowers = FMath::SmoothStep(.43f, .72f,
						.5f + FMath::PerlinNoise2D(FVector2D(Px * .38 - 17., Py * .38 + 29.)));
					const float BloomDensity = bDenseMeadow ? FMath::Lerp(.085f, .22f, GrassPaint) : .078f;
					const bool bFlower = bDetailedGrass && Stems < Flowers * BloomDensity * (1.f - Dryness);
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
		if (bNativeLegionsScale)
		{
			constexpr double FootprintRadius = 2.15 / CellSize;
			const FVector2D Probes[] = {{1., 0.}, {-1., 0.}, {0., 1.}, {0., -1.},
				{.707, .707}, {-.707, .707}, {.707, -.707}, {-.707, -.707}};
			for (const auto& Row : LegionsCandidates)
				for (const auto& Candidate : Row)
				{
					if (Candidate.Score == TNumericLimits<double>::Max()) continue;
					double Footprint = 1.;
					for (const FVector2D& Probe : Probes)
					{
						const FVector2D UV = Candidate.UV + Probe * FootprintRadius;
						const float Coverage = GrassCoverageAt(GroundTile.SampleWeights(UV.X, UV.Y));
						Footprint = FMath::Min(Footprint, FMath::Lerp(.30, 1., double(FMath::SmoothStep(.28f, .90f, Coverage))));
					}
					AddLegionsTurf(Mesh, *ImportedGrass, Candidate.Root, Candidate.Normal, Candidate.Bend,
						FCoverProfile{}, Candidate.Tint, Scale, Candidate.Growth, Footprint);
					bUsedImportedGrass = true;
				}
		}
	}

	UProceduralMeshComponent* NewCoverComponent(AACELandblockActor& Block, bool bGrassCell, bool bDistantGrass,
		bool bUsedImportedGrass, bool bImportedOnly)
	{
		auto* Component = NewObject<UProceduralMeshComponent>(&Block, NAME_None, RF_Transient);
		Component->ComponentTags.Add(VegetationTag);
		if (bUsedImportedGrass) Component->ComponentTags.Add(TEXT("ACEAC2Grass"));
		Component->SetupAttachment(Block.GetRootComponent());
		Component->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Component->SetGenerateOverlapEvents(false);
		Component->SetCanEverAffectNavigation(false);
		Component->SetCastShadow(false);
		const double GrassCull = bDistantGrass ? DistantGrassReleaseDistance() : GrassReleaseDistance;
		Component->SetCullDistance((bGrassCell ? GrassCull + CellSize : 58.) * Block.WorldScale);
		// Every grass tier shares the meadow material so lighting, wind and
		// trampling stay continuous from the near blades to the far ones.
		auto* Material = bImportedOnly ? GetLegionsGrassMaterial() : GetCoverMaterial(bGrassCell);
		if (bGrassCell)
			if (auto* Footprints = Block.GetWorld()->GetSubsystem<UACEMeadowFootprints>())
				Material = Footprints->GetMaterial(Material);
		Component->SetMaterial(0, Material);
		return Component;
	}

	UProceduralMeshComponent* AttachCellCover(AACELandblockActor& Block, const FGeneratedGroundCover& Cover, bool bImportedOnly)
	{
		TRACE_CPUPROFILER_EVENT_SCOPE(ACE_UploadGrassCell);
		const FCoverMesh& Mesh = Cover.Mesh;
		if (Mesh.Indices.IsEmpty()) return nullptr;
		auto* Component = NewCoverComponent(Block, Cover.bGrassCell, Cover.bDistantGrass, Cover.bUsedImportedGrass, bImportedOnly);
		Component->CreateMeshSection_LinearColor(0, Mesh.Positions, Mesh.Indices, Mesh.Normals, Mesh.UVs, Mesh.RootOffsets,
			{}, {}, Mesh.Colors, {}, false, false);
		for (int32 Kind = 0; Kind < UE_ARRAY_COUNT(Cover.Meadow); ++Kind)
		{
			const FCoverMesh& Plants = Cover.Meadow[Kind];
			if (Plants.Indices.IsEmpty()) continue;
			Component->SetMaterial(Kind + 1, Component->GetMaterial(0));
			Component->CreateMeshSection_LinearColor(Kind + 1, Plants.Positions, Plants.Indices, Plants.Normals,
				Plants.UVs, Plants.RootOffsets, {}, {}, Plants.Colors, {}, false, false);
		}
		Component->RegisterComponent();
		return Component;
	}

	// Registering a procedural mesh copies every vertex into its render proxy on
	// the game thread (about 0.14 ms per thousand vertices here). Streamed cells
	// arrive in pieces of this size so one piece fits a frame's upload budget.
	constexpr int32 GrassPieceVertices = 12000;

	/** A streamed cell converted on the worker into render-ready pieces that share one material. */
	struct FCellPieces
	{
		TArray<FProcMeshSection> Pieces;
		bool bGrassCell = false;
		bool bUsedImportedGrass = false;
		bool bDistantGrass = false;
		// Game thread only: pieces uploaded so far, and whether the build was dropped.
		TArray<TWeakObjectPtr<UProceduralMeshComponent>, TInlineAllocator<8>> Built;
		bool bAbandoned = false;
	};

	// A detailed cell also carries the far tier so the material can trade one for
	// the other on a circle around the camera instead of at the cell's square edge.
	// The tier rides in UV.x (+32 near-only, +64 far-only); the material strips it.
	constexpr float NearTierTag = 32.f, FarTierTag = 64.f;

	void TagCoverTier(FGeneratedGroundCover& Cover, float Tag)
	{
		for (FCoverMesh* Mesh : {&Cover.Mesh, &Cover.Meadow[0], &Cover.Meadow[1], &Cover.Meadow[2]})
			for (FVector2D& UV : Mesh->UVs) UV.X += Tag;
	}

	void AppendCover(FGeneratedGroundCover& Into, const FGeneratedGroundCover& From)
	{
		FCoverMesh* Targets[] = {&Into.Mesh, &Into.Meadow[0], &Into.Meadow[1], &Into.Meadow[2]};
		const FCoverMesh* Sources[] = {&From.Mesh, &From.Meadow[0], &From.Meadow[1], &From.Meadow[2]};
		for (int32 Index = 0; Index < UE_ARRAY_COUNT(Targets); ++Index)
		{
			FCoverMesh& To = *Targets[Index];
			const FCoverMesh& Source = *Sources[Index];
			const int32 Base = To.Positions.Num();
			To.Positions.Append(Source.Positions);
			To.Normals.Append(Source.Normals);
			To.Colors.Append(Source.Colors);
			To.UVs.Append(Source.UVs);
			To.RootOffsets.Append(Source.RootOffsets);
			To.Indices.Reserve(To.Indices.Num() + Source.Indices.Num());
			for (const int32 Vertex : Source.Indices) To.Indices.Add(Base + Vertex);
		}
		Into.bUsedImportedGrass |= From.bUsedImportedGrass;
	}

	void MakeCellPieces(const FGeneratedGroundCover& Cover, FCellPieces& Out)
	{
		Out.bGrassCell = Cover.bGrassCell;
		Out.bUsedImportedGrass = Cover.bUsedImportedGrass;
		Out.bDistantGrass = Cover.bDistantGrass;
		if (Cover.Mesh.Indices.IsEmpty()) return;
		TArray<int32> Remap;
		TArray<int32> Touched;
		FProcMeshSection* Piece = nullptr;
		const FCoverMesh* Sources[] = {&Cover.Mesh, &Cover.Meadow[0], &Cover.Meadow[1], &Cover.Meadow[2]};
		static_assert(UE_ARRAY_COUNT(Sources) == 1 + UE_ARRAY_COUNT(Cover.Meadow));
		for (const FCoverMesh* Source : Sources)
		{
			const int32 Count = Source->Positions.Num();
			if (Source->Indices.IsEmpty() || Count == 0) continue;
			const bool bNormals = Source->Normals.Num() == Count, bUVs = Source->UVs.Num() == Count;
			const bool bRoots = Source->RootOffsets.Num() == Count, bColors = Source->Colors.Num() == Count;
			Remap.Init(INDEX_NONE, Count);
			Touched.Reset();
			for (int32 Index = 0; Index + 2 < Source->Indices.Num(); Index += 3)
			{
				int32 Added = 0;
				for (int32 Corner = 0; Corner < 3; ++Corner)
				{
					const int32 Vertex = Source->Indices[Index + Corner];
					if (!Remap.IsValidIndex(Vertex))
					{
						Added = -1;
						break;
					}
					Added += Remap[Vertex] == INDEX_NONE;
				}
				if (Added < 0) continue;
				if (!Piece || Piece->ProcVertexBuffer.Num() + Added > GrassPieceVertices)
				{
					for (int32 Vertex : Touched) Remap[Vertex] = INDEX_NONE;
					Touched.Reset();
					Piece = &Out.Pieces.AddDefaulted_GetRef();
					Piece->ProcVertexBuffer.Reserve(GrassPieceVertices);
					Piece->ProcIndexBuffer.Reserve(GrassPieceVertices * 2);
				}
				for (int32 Corner = 0; Corner < 3; ++Corner)
				{
					const int32 Vertex = Source->Indices[Index + Corner];
					if (Remap[Vertex] == INDEX_NONE)
					{
						Remap[Vertex] = Piece->ProcVertexBuffer.Num();
						Touched.Add(Vertex);
						FProcMeshVertex& Point = Piece->ProcVertexBuffer.AddDefaulted_GetRef();
						Point.Position = Source->Positions[Vertex];
						Point.Normal = bNormals ? Source->Normals[Vertex] : FVector::UpVector;
						Point.UV0 = bUVs ? Source->UVs[Vertex] : FVector2D::ZeroVector;
						Point.UV1 = bRoots ? Source->RootOffsets[Vertex] : FVector2D::ZeroVector;
						Point.Color = bColors ? Source->Colors[Vertex].ToFColor(false) : FColor::White;
						Piece->SectionLocalBox += Point.Position;
					}
					Piece->ProcIndexBuffer.Add(uint32(Remap[Vertex]));
				}
			}
		}
	}

	UProceduralMeshComponent* AttachCellPiece(AACELandblockActor& Block, const FCellPieces& Cell, const FProcMeshSection& Piece)
	{
		TRACE_CPUPROFILER_EVENT_SCOPE(ACE_UploadGrassPiece);
		auto* Component = NewCoverComponent(Block, Cell.bGrassCell, Cell.bDistantGrass, Cell.bUsedImportedGrass, false);
		const double SectionStart = FPlatformTime::Seconds();
		Component->SetProcMeshSection(0, Piece);
		const double RegisterStart = FPlatformTime::Seconds();
		Component->RegisterComponent();
		GrassStats.SectionSeconds += RegisterStart - SectionStart;
		GrassStats.RegisterSeconds += FPlatformTime::Seconds() - RegisterStart;
		GrassStats.UploadVertices += Piece.ProcVertexBuffer.Num();
		return Component;
	}

	ACEOutdoorVegetation::FGroundTile SnapshotGroundTile(const ACEOutdoorVegetation::FGroundTile& Source)
	{
		ACEOutdoorVegetation::FGroundTile Snapshot;
		FMemory::Memcpy(Snapshot.Types, Source.Types, sizeof(Snapshot.Types));
		Snapshot.Weights = Source.Weights;
		const auto& Colors = Source.SharedColors ? *Source.SharedColors : Source.OwnedColors;
		Snapshot.ColorWidth = FMath::Min(Source.ColorWidth, 128);
		Snapshot.ColorHeight = FMath::Min(Source.ColorHeight, 128);
		Snapshot.OwnedColors.SetNumUninitialized(Snapshot.ColorWidth * Snapshot.ColorHeight);
		for (int32 Y = 0; Y < Snapshot.ColorHeight; ++Y)
			for (int32 X = 0; X < Snapshot.ColorWidth; ++X)
			{
				const int32 SourceX = X * Source.ColorWidth / Snapshot.ColorWidth;
				const int32 SourceY = Y * Source.ColorHeight / Snapshot.ColorHeight;
				Snapshot.OwnedColors[Y * Snapshot.ColorWidth + X] = Colors[SourceY * Source.ColorWidth + SourceX];
			}
		return Snapshot;
	}

	double BoundsDistanceSquared(const FVector& View, int32 X, int32 Y, double Size)
	{
		const double DX = View.X - FMath::Clamp(View.X, X * Size, (X + 1) * Size);
		const double DY = View.Y - FMath::Clamp(View.Y, Y * Size, (Y + 1) * Size);
		return DX * DX + DY * DY;
	}

	/** World position in a landblock's cell frame (AC meters, stock X reversed). */
	FVector ViewInBlock(const AACELandblockActor& Block, const FVector& World)
	{
		const FVector Local = Block.GetActorTransform().InverseTransformPosition(World) / Block.WorldScale;
		return FVector(-Local.X, Local.Y, Local.Z);
	}

	/** A finished worker build waiting for its game-thread upload. */
	struct FGrassUpload
	{
		TWeakObjectPtr<UACEOutdoorVegetationComponent> Detail;
		TSharedPtr<FCellPieces> Cell;
		int32 Piece = 0;
		int32 Key = 0;
		int32 X = 0;
		int32 Y = 0;
		bool bGrass = false;
		bool bDetailedGrass = false;
		bool bDetailedClover = false;
		/** Replaces a cell that already shows cover, so it can wait for a quiet frame. */
		bool bUpgrade = false;
		double Queued = 0.;
	};
	TArray<FGrassUpload> GrassUploads;
	// Cells with uploads outstanding (each may hold several pieces).
	constexpr int32 MaxQueuedGrassCells = 6;

	int32 QueuedGrassCells()
	{
		TSet<const FCellPieces*, DefaultKeyFuncs<const FCellPieces*>, TInlineSetAllocator<16>> Cells;
		for (const auto& Upload : GrassUploads) Cells.Add(Upload.Cell.Get());
		return Cells.Num();
	}

	void AbandonGrassCell(FGrassUpload& Upload)
	{
		FCellPieces& Cell = *Upload.Cell;
		if (Cell.bAbandoned) return;
		Cell.bAbandoned = true;
		for (const auto& Built : Cell.Built)
			if (UProceduralMeshComponent* Mesh = Built.Get()) Mesh->DestroyComponent();
		Cell.Built.Reset();
		if (auto* Detail = Upload.Detail.Get()) Detail->ForgetCellBuild(Upload.Key);
	}
	constexpr double GrassUploadBudgetSeconds = .002;
	constexpr double MaxUpgradeWaitSeconds = .5;

	void ReportGrassStream(double Now)
	{
		if (Now < GrassStats.NextReport) return;
		const bool bFirst = GrassStats.NextReport == 0.;
		GrassStats.NextReport = Now + 15.;
		if (bFirst || (GrassStats.Samples == 0 && GrassStats.Uploads == 0)) return;
		UE_LOG(LogTemp, Display,
			TEXT("ACE grass stream: late %.1f%% (%d/%d moving samples), %d uploads avg %.2f ms max %.2f ms (sections %.2f, register %.2f, %lld verts avg), %d upgrades deferred, %d building, %d queued"),
			GrassStats.Samples ? 100. * GrassStats.LateSamples / GrassStats.Samples : 0., GrassStats.LateSamples, GrassStats.Samples,
			GrassStats.Uploads, GrassStats.Uploads ? 1000. * GrassStats.UploadSeconds / GrassStats.Uploads : 0.,
			1000. * GrassStats.MaxUploadSeconds,
			GrassStats.Uploads ? 1000. * GrassStats.SectionSeconds / GrassStats.Uploads : 0.,
			GrassStats.Uploads ? 1000. * GrassStats.RegisterSeconds / GrassStats.Uploads : 0.,
			GrassStats.Uploads ? GrassStats.UploadVertices / GrassStats.Uploads : 0ll, GrassStats.DeferredUpgrades, GroundCoverBuildsInFlight, GrassUploads.Num());
		const double NextReport = GrassStats.NextReport;
		GrassStats = {};
		GrassStats.NextReport = NextReport;
	}

	/**
	 * Uploads finished cells within a small per-frame budget. New coverage goes
	 * first, nearest first. Detail upgrades wait while frames are slow because
	 * the cell keeps its coarse cover in the meantime.
	 */
	bool DrainGrassUploads(float DeltaTime)
	{
		const double Now = FPlatformTime::Seconds();
		ReportGrassStream(Now);
		if (GrassUploads.IsEmpty()) return true;
		TRACE_CPUPROFILER_EVENT_SCOPE(ACE_DrainGrassUploads);
		const bool bSlowFrame = DeltaTime > 1.f / 32.f;
		bool bDeferred = false;
		int32 Uploaded = 0;
		while (!GrassUploads.IsEmpty())
		{
			int32 Best = INDEX_NONE;
			double BestScore = TNumericLimits<double>::Max();
			for (int32 Index = GrassUploads.Num() - 1; Index >= 0; --Index)
			{
				const FGrassUpload& Upload = GrassUploads[Index];
				auto* Detail = Upload.Detail.Get();
				auto* Owner = Detail ? Cast<AACELandblockActor>(Detail->GetOwner()) : nullptr;
				const double Distance = Owner && Owner->WorldScale > 0.f && Detail->IsComponentTickEnabled() ?
					BoundsDistanceSquared(ViewInBlock(*Owner, GrassViewMotion.Position * Owner->WorldScale), Upload.X, Upload.Y, CellSize) :
					TNumericLimits<double>::Max();
				const double ReleaseDistance = Upload.bDetailedGrass ? StreamedGrassDetailReleaseDistance() :
					Upload.bGrass ? DistantGrassReleaseDistance() : CellReleaseDistance;
				if (Upload.Cell->bAbandoned || Distance > FMath::Square(ReleaseDistance))
				{
					// The viewer moved away or the landblock went inactive.
					AbandonGrassCell(GrassUploads[Index]);
					// RemoveAtSwap moves the last entry here; follow it if it was the pick.
					if (Best == GrassUploads.Num() - 1) Best = Index;
					GrassUploads.RemoveAtSwap(Index);
					continue;
				}
				if (Upload.bUpgrade && bSlowFrame && Now - Upload.Queued < MaxUpgradeWaitSeconds)
				{
					bDeferred = true;
					continue;
				}
				// Finish a cell already partly on screen before starting the next one.
				const double Score = Distance + (Upload.bUpgrade ? 1.e7 : 0.) - (Upload.Cell->Built.IsEmpty() ? 0. : 1.e8);
				if (Score < BestScore)
				{
					BestScore = Score;
					Best = Index;
				}
			}
			if (Best == INDEX_NONE) break;
			FGrassUpload Upload = MoveTemp(GrassUploads[Best]);
			GrassUploads.RemoveAtSwap(Best);
			auto* Detail = Upload.Detail.Get();
			auto* Owner = Cast<AACELandblockActor>(Detail->GetOwner());
			const double Start = FPlatformTime::Seconds();
			FCellPieces& Cell = *Upload.Cell;
			Cell.Built.Add(AttachCellPiece(*Owner, Cell, Cell.Pieces[Upload.Piece]));
			// The old cover stays until every piece of its replacement is drawn.
			if (Cell.Built.Num() == Cell.Pieces.Num())
				Detail->AdoptCellMeshes(Upload.Key, Cell.Built, Upload.bGrass, Upload.bDetailedGrass, Upload.bDetailedClover);
			const double Elapsed = FPlatformTime::Seconds() - Start;
			++Uploaded;
			++GrassStats.Uploads;
			GrassStats.UploadSeconds += Elapsed;
			GrassStats.MaxUploadSeconds = FMath::Max(GrassStats.MaxUploadSeconds, Elapsed);
			if (bSlowFrame || FPlatformTime::Seconds() - Now >= GrassUploadBudgetSeconds) break;
		}
		GrassStats.DeferredUpgrades += bDeferred && Uploaded == 0;
		return true;
	}

	void QueueGrassUpload(const FGrassUpload& Upload)
	{
		static const FTSTicker::FDelegateHandle Drain =
			FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateStatic(&DrainGrassUploads));
		if (Upload.Cell->Pieces.IsEmpty())
		{
			if (auto* Detail = Upload.Detail.Get())
				Detail->AdoptCellMeshes(Upload.Key, {}, Upload.bGrass, Upload.bDetailedGrass, Upload.bDetailedClover);
			return;
		}
		for (int32 Piece = 0; Piece < Upload.Cell->Pieces.Num(); ++Piece)
		{
			FGrassUpload& Entry = GrassUploads.Add_GetRef(Upload);
			Entry.Piece = Piece;
		}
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

namespace
{
	void ResetGroundBakeCaches();

	/** One mesh builder for every ground sampler (game thread), rebuilt if the DAT objects change. */
	FACELandblockMeshBuilder& SharedGroundBuilder(UACEDatSubsystem& Dat)
	{
		check(IsInGameThread());
		static TUniquePtr<FACELandblockMeshBuilder> Builder;
		static FACEDatDatabase* Portal = nullptr;
		static FACEDatTextureResolver* Textures = nullptr;
		if (!Builder || Portal != Dat.GetPortalDat() || Textures != Dat.GetTextureResolver())
		{
			Portal = Dat.GetPortalDat();
			Textures = Dat.GetTextureResolver();
			Builder = MakeUnique<FACELandblockMeshBuilder>(Portal, nullptr, Textures);
			ResetGroundBakeCaches();
		}
		return *Builder;
	}
}

ACEOutdoorVegetation::FGroundSampler::FGroundSampler(UACEDatSubsystem& Dat, const FACEBuiltLandblockMesh& InLand)
	: Builder(SharedGroundBuilder(Dat)), Land(InLand)
{
	for (const FACEBuiltLandblockSection& Section : Land.Sections)
	{
		if (Section.HasBakedTexture()) Sections.Add(Section.PCode, &Section);
	}
}

namespace
{
	/**
	 * Ground-tile bakes depend only on the palette code (and the DAT), but each
	 * FGroundSampler has a fresh mesh builder whose TexMerge/terrain-surface caches
	 * start cold, so an uncached bake costs ~14 ms on the game thread. The grass
	 * streamers make a sampler on every update, so keep the results here.
	 */
	struct FCachedGroundBake
	{
		bool bValid = false;
		FLinearColor Types = FLinearColor::Transparent;
		TArray<FColor> Weights;
	};
	struct FCachedPCodeColors
	{
		TArray<FColor> Pixels;
		int32 Width = 0, Height = 0;
	};
	TMap<uint32, FCachedGroundBake> GroundBakeCache;
	TMap<uint32, FCachedPCodeColors> PCodeColorCache;
	constexpr int32 MaxGroundBakes = 4096;   // 16 KiB each
	constexpr int32 MaxPCodeColors = 128;    // up to ~256 KiB each

	void ResetGroundBakeCaches()
	{
		GroundBakeCache.Reset();
		PCodeColorCache.Reset();
	}
}

const ACEOutdoorVegetation::FGroundTile* ACEOutdoorVegetation::FGroundSampler::GetTile(int32 CellX, int32 CellY)
{
	check(IsInGameThread());
	if (!Land.bHasTerrain || CellX < 0 || CellY < 0 || CellX >= CellDim || CellY >= CellDim) return nullptr;
	const uint16 A = TerrainCorner(Land, CellX, CellY), B = TerrainCorner(Land, CellX + 1, CellY);
	const uint16 C = TerrainCorner(Land, CellX + 1, CellY + 1), D = TerrainCorner(Land, CellX, CellY + 1);
	const uint32 Code = FACELandblockMeshBuilder::GetPalCode(A & 3, B & 3, C & 3, D & 3,
		TerrainType(A), TerrainType(B), TerrainType(C), TerrainType(D));
	if (const FGroundTile* Cached = Tiles.Find(Code)) return Cached->ColorWidth > 0 ? Cached : nullptr;

	FGroundTile& GroundTile = Tiles.Add(Code);
	const FCachedGroundBake* Bake = GroundBakeCache.Find(Code);
	if (!Bake)
	{
		TRACE_CPUPROFILER_EVENT_SCOPE(ACE_BakeGroundWeights);
		if (GroundBakeCache.Num() >= MaxGroundBakes) GroundBakeCache.Reset();
		FCachedGroundBake Fresh;
		Fresh.bValid = Builder.BakeGroundSurfaceWeights(Code, Fresh.Weights, Fresh.Types, TileSize) &&
			Fresh.Weights.Num() == TileSize * TileSize;
		// A failure may be a DAT surface not loaded yet: retry next time.
		if (!Fresh.bValid) return nullptr;
		Bake = &GroundBakeCache.Add(Code, MoveTemp(Fresh));
	}
	GroundTile.Weights = Bake->Weights;
	const FLinearColor Types = Bake->Types;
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
		const FCachedPCodeColors* Colors = PCodeColorCache.Find(Code);
		if (!Colors)
		{
			TRACE_CPUPROFILER_EVENT_SCOPE(ACE_BakeGroundColors);
			if (PCodeColorCache.Num() >= MaxPCodeColors) PCodeColorCache.Reset();
			FCachedPCodeColors Fresh;
			Builder.BakePCode(Code, Fresh.Pixels, Fresh.Width, Fresh.Height);
			Colors = &PCodeColorCache.Add(Code, MoveTemp(Fresh));
		}
		GroundTile.OwnedColors = Colors->Pixels;
		GroundTile.ColorWidth = Colors->Width;
		GroundTile.ColorHeight = Colors->Height;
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

UTexture2D* MakeAtlasTexture(const ACELegionsSky::FGrass& Grass);

UTexture2D* GetLegionsGrassAtlas()
{
	static TWeakObjectPtr<UTexture2D> Cached;
	if (auto* Atlas = Cached.Get()) return Atlas;
	const auto* Grass = LegionsGrass();
	if (!Grass) return nullptr;
	UTexture2D* Atlas = MakeAtlasTexture(*Grass);
	Cached = Atlas;
	return Atlas;
}

// The AC2 grass atlas for the instanced clump blades (ace.Grass.AC2Tex), loaded
// without turning on the AC2 turf meshes: the active AC2 folder, else the saved
// one, else the project's A1A3GrassSources copy.
const ACELegionsSky::FGrass* AC2BladeGrass()
{
	static const auto Grass = []() -> TOptional<ACELegionsSky::FGrass>
	{
		if (const auto* Active = LegionsGrass()) return TOptional<ACELegionsSky::FGrass>(*Active);
		for (const FString& Directory : {ACERuntimeOptions::SavedLegionsDirectory(),
			FPaths::ProjectSavedDir() / TEXT("Automation/A1A3GrassSources")})
		{
			ACELegionsSky::FGrass Import;
			if (!Directory.IsEmpty() && ACELegionsSky::ReadGrass(Directory, Import))
			{
				UE_LOG(LogTemp, Display, TEXT("AC2 blade atlas %dx%d from %s"), Import.Atlas.Width, Import.Atlas.Height, *Directory);
				return TOptional<ACELegionsSky::FGrass>(MoveTemp(Import));
			}
		}
		return {};
	}();
	return Grass.IsSet() ? &Grass.GetValue() : nullptr;
}

UTexture2D* GetAC2BladeAtlas()
{
	static TWeakObjectPtr<UTexture2D> Cached;
	if (auto* Atlas = Cached.Get()) return Atlas;
	const auto* Grass = AC2BladeGrass();
	UTexture2D* Atlas = Grass ? MakeAtlasTexture(*Grass) : nullptr;
	if (Atlas) Atlas->AddToRoot();
	Cached = Atlas;
	return Atlas;
}

// Atlas rectangle the AC2 frill mesh uses (xy origin, zw size), or zero.
FLinearColor AC2BladeRect()
{
	const auto* Grass = AC2BladeGrass();
	if (!Grass || Grass->UVs.IsEmpty()) return FLinearColor::Transparent;
	FVector2D Min(1.e9), Max(-1.e9);
	for (const FVector2D& UV : Grass->UVs) { Min = FVector2D::Min(Min, UV); Max = FVector2D::Max(Max, UV); }
	return FLinearColor(Min.X, Min.Y, Max.X - Min.X, Max.Y - Min.Y);
}

UTexture2D* MakeAtlasTexture(const ACELegionsSky::FGrass& Grass)
{
	const auto& Image = Grass.Atlas;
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
	return Atlas;
}

#if WITH_EDITORONLY_DATA
// BakedName builds a named parent for the bake commandlet (runtime textures swapped for placeholders there).
UMaterial* MakeCoverMaterial(bool bMeadow, UTexture2D* GrassAtlas, UPackage* Package = nullptr, const TCHAR* BakedName = nullptr)
{
	auto* Material = Package ? NewObject<UMaterial>(Package, TEXT("M_ACEVisualStyleGrass_v1"), RF_Public | RF_Standalone) :
		BakedName ? NewObject<UMaterial>(GetTransientPackage(), BakedName, RF_Public | RF_Transient) :
		NewObject<UMaterial>(GetTransientPackage(), NAME_None, RF_Transient);
	if (GrassAtlas || Package)
	{
		Material->BlendMode = BLEND_Masked;
		Material->OpacityMaskClipValue = .32f;
	}
	Material->SetShadingModel(bMeadow ? MSM_TwoSidedFoliage : MSM_DefaultLit);
	Material->TwoSided = true;
	// Cross-fade clump LODs instead of swapping whole cells in one frame.
	Material->DitheredLODTransition = true;
	Material->bTangentSpaceNormal = false;
	auto* Editor = Material->GetEditorOnlyData();
	auto* Vertex = NewObject<UMaterialExpressionVertexColor>(Material);
	auto* Normal = NewObject<UMaterialExpressionVertexNormalWS>(Material);
	auto* Base = NewObject<UMaterialExpressionMultiply>(Material);
	Base->A.Connect(0, Vertex);
	Base->ConstB = bMeadow ? .60f : .68f;
	auto* Ambient = NewObject<UMaterialExpressionMultiply>(Material);
	Ambient->A.Connect(0, Vertex);
	// A little diffuse fill keeps thin shaded blades and petals readable under the canopy.
	Ambient->ConstB = bMeadow ? .44f : .34f;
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
		// The instanced grass pilot draws the same material on clump meshes.
		Material->SetUsageByFlag(MATUSAGE_InstancedStaticMeshes, true);
		Material->DitheredLODTransition = true;
		Editor->SubsurfaceColor.Connect(0, Base);
		auto* BladeUV = NewObject<UMaterialExpressionTextureCoordinate>(Material);
		// The baked parent needs a parameter so the game can set the generated grain on an instance.
		UMaterialExpressionTextureBase* Grain = BakedName ? static_cast<UMaterialExpressionTextureBase*>(NewObject<UMaterialExpressionTextureObjectParameter>(Material)) :
			NewObject<UMaterialExpressionTextureObject>(Material);
		if (auto* GrainParameter = Cast<UMaterialExpressionTextureObjectParameter>(Grain)) GrainParameter->ParameterName = MeadowGrainParameter;
		Grain->Texture = Package ? LoadObject<UTexture2D>(nullptr, TEXT("/Engine/EngineResources/WhiteSquareTexture.WhiteSquareTexture")) :
			MakeMeadowSurfaceTexture();
		Grain->SamplerType = Package ? SAMPLERTYPE_Color : SAMPLERTYPE_LinearColor;
		auto* GrassTune = NewObject<UMaterialExpressionVectorParameter>(Material);
		GrassTune->ParameterName = ACEOutdoorTuning::GrassParameter;
		GrassTune->DefaultValue = ACEOutdoorTuning::Grass();
		Editor->ExpressionCollection.AddExpression(GrassTune);
		auto* FiberDistance = NewObject<UMaterialExpressionDistance>(Material);
		{
			auto* FiberPosition = NewObject<UMaterialExpressionWorldPosition>(Material);
			auto* FiberCamera = NewObject<UMaterialExpressionCameraPositionWS>(Material);
			FiberDistance->A.Connect(0, FiberPosition);
			FiberDistance->B.Connect(0, FiberCamera);
			Editor->ExpressionCollection.AddExpression(FiberPosition);
			Editor->ExpressionCollection.AddExpression(FiberCamera);
			Editor->ExpressionCollection.AddExpression(FiberDistance);
		}
		auto* DetailAmount = NewObject<UMaterialExpressionScalarParameter>(Material);
		DetailAmount->ParameterName = TEXT("MeadowPigmentDetail");
		DetailAmount->DefaultValue = 1.f;
		auto* Fibers = NewObject<UMaterialExpressionCustom>(Material);
		Fibers->OutputType = CMOT_Float3;
		Fibers->Code = TEXT(R"(
			UV.x = fmod(UV.x, 32.0);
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
			float3 Result = lerp(Paint, Color, Amount);
			// Live tuning (ace.Grass.*): far tip lift, saturation, brightness.
			Result *= lerp(1.0, Tune.z, smoothstep(1500.0, 4000.0, CamDist) * saturate(Local.y));
			Result = lerp(dot(Result, float3(0.3, 0.59, 0.11)).xxx, Result, Tune.y);
			Result *= Tune.x * InstTint;
			// Instanced clumps: the lower blade takes the terrain colour under it, and
			// with distance the whole clump leans to it, so the far edge of the grass
			// and the cell edges blend into the ground. Base colour is scaled by 0.6
			// afterwards, so divide that out to match the terrain's albedo.
			if (InstHash > 0.0)
			{
				float Height = saturate(Local.y);
				float Far = smoothstep(2500.0, 8000.0, CamDist);
				// Up close each blade keeps its own shading (darker base, brighter tip) and
				// only the lowest third takes the ground colour.
				float Near = 1.0 - Far;
				Result *= lerp(1.0, lerp(0.70, 1.15, smoothstep(0.0, 0.85, Height)), Near);
				// AC2 grass texture (Look.w): each blade samples a thin vertical strip of
				// the AC2 frill card, root at the bottom, offset per clump and per blade.
				if (Look.w > 0.0 && AC2Rect.z > 0.0 && UV.x >= 2.0 && UV.x < 4.0)
				{
					float2 Strip = float2(frac(Local.x * 0.12 + InstHash * 7.31), 1.0 - Height);
					float4 Card = Texture2DSample(AC2Atlas, AC2AtlasSampler, AC2Rect.xy + AC2Rect.zw * Strip);
					float3 Painted = (Card.rgb / 0.6) * InstTint * lerp(0.75, 1.10, Height);
					Result = lerp(Result, Painted, Look.w * smoothstep(0.15, 0.6, Card.a));
				}
				float RootShare = max(1.0 - smoothstep(0.0, lerp(0.30, 0.60, Far), Height), Look.x * Far);
				Result = lerp(Result, RootColor / 0.6, RootShare);
			}
			return Result;
		)");
		// AC2 grass texture on instanced blades (ace.Grass.AC2Tex = Look.w).
		auto* AC2Atlas = NewObject<UMaterialExpressionTextureObjectParameter>(Material);
		AC2Atlas->ParameterName = TEXT("ACEGrassAC2Atlas");
		UTexture2D* AC2Texture = bMeadow ? GetAC2BladeAtlas() : nullptr;
		AC2Atlas->Texture = AC2Texture ? AC2Texture : LoadObject<UTexture2D>(nullptr, TEXT("/Engine/EngineResources/WhiteSquareTexture.WhiteSquareTexture"));
		AC2Atlas->SamplerType = SAMPLERTYPE_Color;
		Editor->ExpressionCollection.AddExpression(AC2Atlas);
		auto* AC2Rect = NewObject<UMaterialExpressionVectorParameter>(Material);
		AC2Rect->ParameterName = TEXT("ACEGrassAC2Rect");
		AC2Rect->DefaultValue = AC2Texture ? AC2BladeRect() : FLinearColor::Transparent;
		Editor->ExpressionCollection.AddExpression(AC2Rect);
		auto* GrassLook = NewObject<UMaterialExpressionVectorParameter>(Material);
		GrassLook->ParameterName = ACEOutdoorTuning::LookParameter;
		GrassLook->DefaultValue = ACEOutdoorTuning::Look();
		Editor->ExpressionCollection.AddExpression(GrassLook);
		auto* InstTint = NewObject<UMaterialExpressionPerInstanceCustomData3Vector>(Material);
		InstTint->DataIndex = 0;
		InstTint->ConstDefaultValue = FLinearColor::White;
		Editor->ExpressionCollection.AddExpression(InstTint);
		auto* RootRank = NewObject<UMaterialExpressionPerInstanceCustomData>(Material);
		RootRank->DataIndex = 3;
		RootRank->ConstDefaultValue = 0.f;
		Editor->ExpressionCollection.AddExpression(RootRank);
		auto* RootColor = NewObject<UMaterialExpressionPerInstanceCustomData3Vector>(Material);
		RootColor->DataIndex = 4;
		RootColor->ConstDefaultValue = FLinearColor::White;
		Editor->ExpressionCollection.AddExpression(RootColor);
		auto* GroundNormal = NewObject<UMaterialExpressionPerInstanceCustomData3Vector>(Material);
		GroundNormal->DataIndex = 7;
		GroundNormal->ConstDefaultValue = FLinearColor(0.f, 0.f, 1.f);
		Editor->ExpressionCollection.AddExpression(GroundNormal);
		// Instanced clumps are lit with the ground's normal (more so with distance)
		// instead of each blade's own, like the terrain they stand on.
		auto* LitNormal = NewObject<UMaterialExpressionCustom>(Material);
		LitNormal->OutputType = CMOT_Float3;
		LitNormal->Code = TEXT(R"(
			if (InstHash <= 0.0) return N;
			// Below about 0.45 the seed heads facing away from the sun go almost black.
			float Share = lerp(0.45, 0.9, smoothstep(800.0, 5000.0, CamDist));
			return normalize(lerp(N, normalize(Up), Share));
		)");
		// Per-cell meshes keep the old diffuse fill; instanced clumps get a little,
		// so they follow the sun and shadow like the ground.
		auto* Fill = NewObject<UMaterialExpressionCustom>(Material);
		Fill->OutputType = CMOT_Float3;
		Fill->Code = TEXT("return InstHash > 0.0 ? Color * 0.2 : Color;");
		for (const auto& Pair : {TPair<FName, UMaterialExpression*>(TEXT("N"), Normal), {TEXT("Up"), GroundNormal},
			{TEXT("InstHash"), RootRank}, {TEXT("CamDist"), FiberDistance}})
		{
			auto& Pin = LitNormal->Inputs.AddDefaulted_GetRef();
			Pin.InputName = Pair.Key;
			Pin.Input.Connect(0, Pair.Value);
		}
		Editor->ExpressionCollection.AddExpression(LitNormal);
		Editor->ExpressionCollection.AddExpression(Fill);
		Editor->Normal.Connect(0, LitNormal);
		for (const auto& Pair : {TPair<FName, UMaterialExpression*>(TEXT("UV"), BladeUV), {TEXT("Paint"), Vertex},
			{TEXT("GrainMap"), Grain}, {TEXT("DetailLevel"), DetailAmount},
			{TEXT("Tune"), GrassTune}, {TEXT("CamDist"), FiberDistance}, {TEXT("InstTint"), InstTint},
			{TEXT("InstHash"), RootRank}, {TEXT("RootColor"), RootColor}, {TEXT("Look"), GrassLook},
			{TEXT("AC2Atlas"), AC2Atlas}, {TEXT("AC2Rect"), AC2Rect}})
		{
			auto& Pin = Fibers->Inputs.AddDefaulted_GetRef();
			Pin.InputName = Pair.Key;
			// Vector parameters: output 5 is RGBA.
			Pin.Input.Connect((Pair.Value == GrassTune || Pair.Value == GrassLook || Pair.Value == AC2Rect) ? 5 : 0, Pair.Value);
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
			Fibers->Code = FString(TEXT("UV.x = fmod(UV.x, 32.0);\nif (UV.x >= 8.0) return Paint * Texture2DSample(Atlas, AtlasSampler, UV - float2(8,0)).rgb;\n")) +
				Fibers->Code;

			auto* Opacity = NewObject<UMaterialExpressionCustom>(Material);
			Opacity->OutputType = CMOT_Float1;
			Opacity->Code = TEXT("UV.x = fmod(UV.x, 32.0); if (UV.x < 8.0) return 1.0; return Texture2DSample(Atlas, AtlasSampler, UV - float2(8,0)).a;");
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
		{
			auto& Pin = Fill->Inputs.AddDefaulted_GetRef();
			Pin.InputName = TEXT("Color");
			Pin.Input.Connect(0, Fibers);
			auto& Hash = Fill->Inputs.AddDefaulted_GetRef();
			Hash.InputName = TEXT("InstHash");
			Hash.Input.Connect(0, RootRank);
		}
		Ambient->A.Connect(0, Fill);
		auto* Clock = NewObject<UMaterialExpressionTime>(Material);
		auto* Preview = NewObject<UMaterialExpressionScalarParameter>(Material);
		Preview->ParameterName = TEXT("OutdoorWindPreviewTime");
		Preview->DefaultValue = -1.f;
		auto* Position = NewObject<UMaterialExpressionWorldPosition>(Material);
		Position->WorldPositionShaderOffset = WPT_ExcludeAllShaderOffsets;
		auto* Anchor = NewObject<UMaterialExpressionTextureCoordinate>(Material);
		Anchor->CoordinateIndex = 1;
		auto* Wind = NewObject<UMaterialExpressionCustom>(Material);
		auto* Camera = NewObject<UMaterialExpressionCameraPositionWS>(Material);
		auto* CamDist = NewObject<UMaterialExpressionDistance>(Material);
		CamDist->A.Connect(0, Position);
		CamDist->B.Connect(0, Camera);
		auto* ConnectedTrail = NewObject<UMaterialExpressionScalarParameter>(Material);
		ConnectedTrail->ParameterName = TEXT("MeadowConnectedTrail");
		auto* InstHash = NewObject<UMaterialExpressionPerInstanceCustomData>(Material);
		InstHash->DataIndex = 3;
		InstHash->ConstDefaultValue = 0.f;
		auto* ObjPos = NewObject<UMaterialExpressionObjectPositionWS>(Material);
		Editor->ExpressionCollection.AddExpression(InstHash);
		Editor->ExpressionCollection.AddExpression(ObjPos);
		auto* TierBlend = NewObject<UMaterialExpressionVectorParameter>(Material);
		TierBlend->ParameterName = ACEOutdoorTuning::BlendParameter;
		TierBlend->DefaultValue = ACEOutdoorTuning::Blend();
		Editor->ExpressionCollection.AddExpression(TierBlend);
		auto* Thinning = NewObject<UMaterialExpressionVectorParameter>(Material);
		Thinning->ParameterName = ACEOutdoorTuning::ThinParameter;
		Thinning->DefaultValue = ACEOutdoorTuning::Thin();
		Editor->ExpressionCollection.AddExpression(Thinning);
		auto* BladeThin = NewObject<UMaterialExpressionVectorParameter>(Material);
		BladeThin->ParameterName = ACEOutdoorTuning::BladeThinParameter;
		BladeThin->DefaultValue = ACEOutdoorTuning::BladeThin();
		Editor->ExpressionCollection.AddExpression(BladeThin);
		auto* BladeRank = NewObject<UMaterialExpressionTextureCoordinate>(Material);
		BladeRank->CoordinateIndex = 2;
		Editor->ExpressionCollection.AddExpression(BladeRank);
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
			// Far blades would shrink below a pixel. Spread each one around its root
			// with distance so the mid field keeps its coverage without more vertices,
			// then sink blades into the ground before the streaming edge.
			float Spread = 2.0 * smoothstep(1200.0, 9000.0, CamDist) + 5.0 * smoothstep(9000.0, 19000.0, CamDist);
			Offset.xy -= Anchor * Spread;
			Offset.z -= 160.0 * smoothstep(Tune.w - 2500.0, Tune.w, CamDist);
			// Detailed cells hold both tiers. Near-only blades sink away and far-only
			// blades rise across a band around the camera, so the handover is a soft
			// circle rather than the square edge of the detailed cells.
			float Tier = floor(BladeUV.x / 32.0 + 0.001);
			if (Tier > 0.5 && Blend.y > 0.0)
			{
				// Each clump (40 cm root cell) gets its own handover distance, so near
				// blades thin out one by one across the band while far blades fill in a
				// little ahead of them: no line, and no bare ring where both are low.
				float2 Clump = floor(Root / 40.0);
				float Pick = frac(sin(dot(fmod(Clump, 4096.0), float2(12.9898, 78.233)) + Tier * 7.31) * 43758.5453);
				float Switch = Blend.x - Blend.y * (Tier < 1.5 ? Pick : 0.25 + Pick);
				float Hide = smoothstep(Switch - 120.0, Switch + 120.0, CamDist);
				if (Tier > 1.5) Hide = 1.0 - Hide;
				Offset.xy += Anchor * Hide;
				Offset.z -= 130.0 * Hide;
			}
			// Pressed grass: a world-space map around the player holds how hard each
			// spot is pressed (R) and which way the blades lie (GB). Blades hinge at the
			// root (Flex is 0 there), so tips fold down and over without going under.
			if (Flex > 0.0 && Window.w > 0.0)
			{
				float2 TrampleUV = (Root - Window.xy) * Window.z;
				if (all(TrampleUV > 0.0) && all(TrampleUV < 1.0))
				{
					float4 Press = Texture2DSampleLevel(TrampleMap, TrampleMapSampler, TrampleUV, 0);
					float Pressure = Press.r;
					float2 Lie = Press.gb * 2.0 - 1.0;
					Offset *= 1.0 - 0.8 * Pressure;
					Offset += float3(Lie * 40.0, -38.0) * (Pressure * Flex);
				}
			}
			// Instanced clumps (pilot): custom data 3 is each clump's thinning rank.
			// Past 32 m, then 72 m, the higher ranks sink away and the rest widen to
			// keep cover; cells are built without the ranks that are hidden there.
			if (InstHash > 0.0)
			{
				// Thin.xy: thinning edges (cm), each faded in over the 12 m before it;
				// Thin.zw: shares kept past them (ace.Grass.MidEdge/FarEdge/MidKeep/FarKeep).
				// Thinning and growth go by the clump's ground distance from the camera,
				// not the 3D distance: a jump or a raised camera must not sink, resurface
				// or resize clumps (whole bands of them changed at once).
				float FlatDist = length(LWCToFloat(ObjPos).xy - LWCToFloat(CamPos).xy);
				float Keep = lerp(1.0, Thin.z, smoothstep(Thin.x - 1200.0, Thin.x, FlatDist));
				Keep = lerp(Keep, Thin.w, smoothstep(Thin.y - 1200.0, Thin.y, FlatDist));
				float Hide = smoothstep(Keep - 0.03, Keep + 0.03, InstHash);
				float3 Center3 = LWCToFloat(ObjPos);
				float3 Here3 = LWCToFloat(P);
				float2 Center = Center3.xy;
				float2 Here = Here3.xy;
				Offset.xy += (Here - Center) * (Look.y * (rsqrt(Keep) - 1.0) - Hide);
				// Far clumps grow (Look.z, ace.Grass.FarGrow) so their blades stay a few
				// pixels wide instead of dissolving into the ground colour.
				float Grow = Look.z * smoothstep(3000.0, 15000.0, FlatDist);
				Offset += (Here3 - Center3) * Grow;
				Offset.z -= 150.0 * Hide;
				// Per-blade thinning (UV2: rank, clump detail level). Full clumps lose
				// blades one by one with distance, down to about the single-blade level's
				// count, so the swap at the full-blade distance shows no change. The kept
				// blades spread around their roots to keep the cover.
				if (Rank.y < 3.5 && BladeThin.y > 0.0)
				{
					float BladeKeep = lerp(1.0, BladeThin.z, smoothstep(BladeThin.x, BladeThin.y, FlatDist));
					float Gone = smoothstep(BladeKeep - 0.04, BladeKeep + 0.04, Rank.x);
					float Widen = BladeThin.w * (rsqrt(max(BladeKeep, 0.02)) - 1.0) * (1.0 - Gone);
					Offset.xy += Anchor * (Gone - Widen);
					Offset.z -= 150.0 * Gone;
				}
			}
			return Offset;
		)");
		for (const auto& Pair : {TPair<FName, UMaterialExpression*>(TEXT("P"), Position),
			{TEXT("Clock"), Clock}, {TEXT("Preview"), Preview}, {TEXT("Flex"), Vertex}, {TEXT("Anchor"), Anchor},
			{TEXT("Trail"), ConnectedTrail}, {TEXT("CamDist"), CamDist}, {TEXT("Tune"), GrassTune}, {TEXT("BladeUV"), BladeUV},
			{TEXT("Blend"), TierBlend}, {TEXT("InstHash"), InstHash}, {TEXT("ObjPos"), ObjPos}, {TEXT("Thin"), Thinning},
			{TEXT("Look"), GrassLook}, {TEXT("CamPos"), Camera}, {TEXT("BladeThin"), BladeThin}, {TEXT("Rank"), BladeRank}})
		{
			auto& Pin = Wind->Inputs.AddDefaulted_GetRef();
			Pin.InputName = Pair.Key;
			Pin.Input.Connect(Pair.Value == Vertex ? 4 :
				(Pair.Value == GrassTune || Pair.Value == TierBlend || Pair.Value == Thinning || Pair.Value == GrassLook || Pair.Value == BladeThin) ? 5 : 0, Pair.Value);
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
		AddPrintPin(TEXT("Window"), TrampleWindowName);
		{
			auto* Trample = NewObject<UMaterialExpressionTextureObjectParameter>(Material);
			Trample->ParameterName = TrampleMapName;
			Trample->Texture = LoadObject<UTexture2D>(nullptr, TEXT("/Engine/EngineResources/Black.Black"));
			Trample->SamplerType = SAMPLERTYPE_LinearColor;
			Editor->ExpressionCollection.AddExpression(Trample);
			auto& Pin = Wind->Inputs.AddDefaulted_GetRef();
			Pin.InputName = TEXT("TrampleMap");
			Pin.Input.Connect(0, Trample);
		}
		for (auto* Expression : TArray<UMaterialExpression*>{Clock, Preview, Position, Anchor, ConnectedTrail, Camera, CamDist, Wind})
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
	// Cooked: an instance of the baked parent. The generated textures are set here.
	static TWeakObjectPtr<UMaterialInterface> Materials[2];
	auto& Cached = Materials[bMeadow ? 1 : 0];
	if (UMaterialInterface* Material = Cached.Get()) return Material;
	UMaterialInterface* Parent = ACEOutdoorVegetation::CoverMaterialParent(bMeadow);
	if (!Parent) return UMaterial::GetDefaultMaterial(MD_Surface);
	UMaterialInterface* Result = Parent;
	if (bMeadow)
	{
		auto* Instance = UMaterialInstanceDynamic::Create(Parent, GetTransientPackage());
		Instance->AddToRoot();
		if (auto* Grain = MakeMeadowSurfaceTexture())
		{
			Grain->AddToRoot();
			Instance->SetTextureParameterValue(MeadowGrainParameter, Grain);
		}
		if (auto* Atlas = GetAC2BladeAtlas())
		{
			Instance->SetTextureParameterValue(TEXT("ACEGrassAC2Atlas"), Atlas);
			Instance->SetVectorParameterValue(TEXT("ACEGrassAC2Rect"), AC2BladeRect());
		}
		Result = Instance;
	}
	Cached = Result;
	return Result;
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

bool ACEOutdoorVegetation::MeadowStoneAt(int32 GX, int32 GY, FMeadowStone& Out)
{
	const uint32 Hash = HashCombineFast(HashCombineFast(uint32(GX) * 0x9E3779B1u, uint32(GY) * 0x85EBCA77u), 0x51ed270bu);
	auto Unit = [Hash](uint32 Salt)
	{
		uint32 V = Hash + Salt * 0x632BE5ABu;
		V ^= V >> 15; V *= 0x2c1b3c6du; V ^= V >> 12; V *= 0x297a2d39u; V ^= V >> 15;
		return float(V & 0xFFFFFFu) / 16777216.f;
	};
	// One square in fifty outside the stony patches, one in four inside (the rock pass's patch noise).
	const float Roll = Unit(0);
	if (Roll >= .25f) return false;
	const FVector2D Middle((GX + .5) * MeadowStoneGrid, (GY + .5) * MeadowStoneGrid);
	const float Stony = FMath::SmoothStep(.18f, .55f, FMath::PerlinNoise2D(Middle * .021 + FVector2D(13.7, -4.1)) +
		.35f * FMath::PerlinNoise2D(Middle * .09 + FVector2D(-8.2, 2.9)));
	if (Roll >= FMath::Lerp(.02f, .25f, Stony)) return false;
	// Kept .6 m inside the square so the bare ring around it stays in this square.
	Out.Center = FVector2D((GX + .15 + .70 * Unit(1)) * MeadowStoneGrid, (GY + .15 + .70 * Unit(2)) * MeadowStoneGrid);
	Out.Radius = FMath::Lerp(.10f, .25f, FMath::Square(Unit(3)));
	Out.Height = Out.Radius * FMath::Lerp(.70f, 1.25f, Unit(4));
	Out.Seed = Hash;
	return true;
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

UMaterialInterface* ACEOutdoorVegetation::CoverMaterialParent(bool bMeadow)
{
#if WITH_EDITORONLY_DATA
	static TWeakObjectPtr<UMaterial> Parents[2];
	auto& Cached = Parents[bMeadow ? 1 : 0];
	if (UMaterial* Existing = Cached.Get()) return Existing;
	auto* Material = MakeCoverMaterial(bMeadow, nullptr, nullptr, CoverParentName(bMeadow));
	Cached = Material;
	return Material;
#else
	const FString Path = FString::Printf(TEXT("/Game/ACE/RuntimeMaterials/%s.%s"), CoverParentName(bMeadow), CoverParentName(bMeadow));
	UMaterial* Material = LoadObject<UMaterial>(nullptr, *Path);
	if (!Material) UE_LOG(LogTemp, Error, TEXT("ACE: missing cooked material %s; recook the package"), *Path);
	return Material;
#endif
}

UMaterialInterface* ACEOutdoorVegetation::GetGroundCoverMaterial()
{
	return GetCoverMaterial(false);
}

UMaterialInterface* UACEMeadowFootprints::GetMaterial(UMaterialInterface* Base)
{
	if (!Material && Base)
	{
		Material = UMaterialInstanceDynamic::Create(Base, this);
		Material->SetScalarParameterValue(TEXT("MeadowConnectedTrail"), ACEOutdoorStudy::IsGroundStudy() ? 1.f : 0.f);
		if (auto* Atlas = GetLegionsGrassAtlas()) Material->SetTextureParameterValue(TEXT("LegionsGrassAtlas"), Atlas);
		if (TrampleMap) Material->SetTextureParameterValue(TrampleMapName, TrampleMap);
		ACEOutdoorTuning::Apply(Material);
	}
	return Material ? Material.Get() : Base;
}

void UACEMeadowFootprints::StampTrample(const FVector2D& Center, double Radius, const FVector2D& Lie, bool bRadial)
{
	const int32 MinX = FMath::FloorToInt((Center.X - Radius) / TrampleTexel) - TrampleOrigin.X;
	const int32 MaxX = FMath::CeilToInt((Center.X + Radius) / TrampleTexel) - TrampleOrigin.X;
	const int32 MinY = FMath::FloorToInt((Center.Y - Radius) / TrampleTexel) - TrampleOrigin.Y;
	const int32 MaxY = FMath::CeilToInt((Center.Y + Radius) / TrampleTexel) - TrampleOrigin.Y;
	for (int32 Y = FMath::Max(MinY, 0); Y <= FMath::Min(MaxY, TrampleSize - 1); ++Y)
		for (int32 X = FMath::Max(MinX, 0); X <= FMath::Min(MaxX, TrampleSize - 1); ++X)
		{
			const FVector2D Texel((TrampleOrigin.X + X + .5) * TrampleTexel, (TrampleOrigin.Y + Y + .5) * TrampleTexel);
			const FVector2D Delta = Texel - Center;
			const double Distance = Delta.Size();
			if (Distance > Radius) continue;
			// Full pressure in the middle, softening to the edge of the contact.
			const float Weight = 1.f - FMath::SmoothStep(.55f, 1.f, float(Distance / Radius));
			const int32 Index = Y * TrampleSize + X;
			float& Pressure = TramplePressure[Index];
			const float Before = Pressure;
			// Pressing an already flattened spot holds it down longer.
			Pressure = FMath::Min(2.f, FMath::Max(Pressure, Weight) + (Before > .6f ? .02f * Weight : 0.f));
			const FVector2D Direction = bRadial ? (Distance > 1. ? Delta / Distance : FVector2D::ZeroVector) : Lie;
			FVector2f& Stored = TrampleLie[Index];
			Stored = FMath::Lerp(Stored, FVector2f(Direction), FMath::Clamp(Weight, 0.f, 1.f) * .5f);
		}
	bTrampleDirty = true;
}

void UACEMeadowFootprints::UpdateTrample(const FVector& Feet, bool bGrounded, double Now)
{
	if (!TrampleMap)
	{
		TrampleMap = UTexture2D::CreateTransient(TrampleSize, TrampleSize, PF_B8G8R8A8);
		if (!TrampleMap) return;
		TrampleMap->SRGB = false;
		TrampleMap->NeverStream = true;
		TrampleMap->AddressX = TrampleMap->AddressY = TA_Clamp;
		TrampleMap->Filter = TF_Bilinear;
		TrampleMap->UpdateResource();
		TramplePressure.Init(0.f, TrampleSize * TrampleSize);
		TrampleLie.Init(FVector2f::ZeroVector, TrampleSize * TrampleSize);
		if (Material) Material->SetTextureParameterValue(TrampleMapName, TrampleMap);
	}
	const FVector2D Foot(Feet);
	// Keep the window centred on the player, moving it in whole texels.
	const FIntPoint Wanted(FMath::FloorToInt(Foot.X / TrampleTexel) - TrampleSize / 2,
		FMath::FloorToInt(Foot.Y / TrampleTexel) - TrampleSize / 2);
	const FIntPoint Shift = Wanted - TrampleOrigin;
	if (!bTrampleValid || FMath::Abs(Shift.X) >= TrampleSize || FMath::Abs(Shift.Y) >= TrampleSize)
	{
		TrampleOrigin = Wanted;
		for (float& Pressure : TramplePressure) Pressure = 0.f;
		bTrampleValid = true;
		bTrampleDirty = true;
	}
	else if (FMath::Abs(Shift.X) > TrampleSize / 8 || FMath::Abs(Shift.Y) > TrampleSize / 8)
	{
		TArray<float> Pressure;
		TArray<FVector2f> Lie;
		Pressure.Init(0.f, TrampleSize * TrampleSize);
		Lie.Init(FVector2f::ZeroVector, TrampleSize * TrampleSize);
		for (int32 Y = 0; Y < TrampleSize; ++Y)
			for (int32 X = 0; X < TrampleSize; ++X)
			{
				const int32 FromX = X + Shift.X, FromY = Y + Shift.Y;
				if (FromX < 0 || FromY < 0 || FromX >= TrampleSize || FromY >= TrampleSize) continue;
				Pressure[Y * TrampleSize + X] = TramplePressure[FromY * TrampleSize + FromX];
				Lie[Y * TrampleSize + X] = TrampleLie[FromY * TrampleSize + FromX];
			}
		TramplePressure = MoveTemp(Pressure);
		TrampleLie = MoveTemp(Lie);
		TrampleOrigin = Wanted;
		bTrampleDirty = true;
	}

	const double Elapsed = LastTrampleUpdate < 0. ? 0. : FMath::Clamp(Now - LastTrampleUpdate, 0., .5);
	LastTrampleUpdate = Now;
	if (bTrampleActive && Elapsed > 0.)
	{
		const float Recovery = float(Elapsed * TrampleRecoveryPerSecond);
		bool bAny = false;
		for (float& Pressure : TramplePressure)
		{
			if (Pressure <= 0.f) continue;
			Pressure = FMath::Max(0.f, Pressure - Recovery);
			bAny |= Pressure > 0.f;
		}
		bTrampleActive = bAny;
		bTrampleDirty = true;
	}
	if (bGrounded)
	{
		// The body presses a ring of grass outward wherever it stands.
		StampTrample(Foot, 52., FVector2D::ZeroVector, true);
		if (LastTrampleFeet.IsSet())
		{
			const FVector2D Travel = Foot - LastTrampleFeet.GetValue();
			const double Length = Travel.Size();
			if (Length > 2. && Length < 400.)
			{
				// Grass along the path lies down in the direction of travel.
				const FVector2D Direction = Travel / Length;
				for (double Along = 0.; Along < Length; Along += TrampleTexel * .5)
					StampTrample(LastTrampleFeet.GetValue() + Direction * Along, 40., Direction, false);
			}
		}
		LastTrampleFeet = Foot;
		bTrampleActive = true;
	}
	else LastTrampleFeet.Reset();
	if (bTrampleDirty && Now >= NextTrampleUpload)
	{
		UploadTrample();
		NextTrampleUpload = Now + 1. / 15.;
	}
}

void UACEMeadowFootprints::UploadTrample()
{
	if (!TrampleMap || !TrampleMap->GetResource()) return;
	bTrampleDirty = false;
	auto* Pixels = new FColor[TrampleSize * TrampleSize];
	for (int32 Index = 0; Index < TrampleSize * TrampleSize; ++Index)
	{
		// Shown pressure eases in so a one-pass trail starts fully flat and springs back late.
		const float Shown = FMath::Clamp(TramplePressure[Index] * 1.25f, 0.f, 1.f);
		const FVector2f Lie = TrampleLie[Index].GetClampedToMaxSize(1.f);
		// FColor is stored BGRA, so R, G and B read back as written here.
		Pixels[Index] = FColor(uint8(Shown * 255.f + .5f), uint8((Lie.X * .5f + .5f) * 255.f + .5f),
			uint8((Lie.Y * .5f + .5f) * 255.f + .5f), 255);
	}
	auto* Region = new FUpdateTextureRegion2D(0, 0, 0, 0, TrampleSize, TrampleSize);
	TrampleMap->UpdateTextureRegions(0, 1, Region, TrampleSize * sizeof(FColor), sizeof(FColor),
		reinterpret_cast<uint8*>(Pixels), [](uint8* Data, const FUpdateTextureRegion2D* Regions)
		{
			delete[] reinterpret_cast<FColor*>(Data);
			delete Regions;
		});
	if (Material)
		Material->SetVectorParameterValue(TrampleWindowName, FLinearColor(float(TrampleOrigin.X * TrampleTexel),
			float(TrampleOrigin.Y * TrampleTexel), float(1. / (TrampleSize * TrampleTexel)), 1.f));
}

void UACEMeadowFootprints::Reset()
{
	LastTrampleFeet.Reset();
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
	// Bound the live footprint set and let distant grass skip the contact loop.
	const bool bConnectedTrail = ACEOutdoorStudy::IsGroundStudy();
	static_assert(UE_ARRAY_COUNT(Steps) == UE_ARRAY_COUNT(FootprintPins));
	const int32 StepCount = bConnectedTrail ? UE_ARRAY_COUNT(Steps) : InstantFootprintCount;
	FBox2D Bounds(ForceInit);
	for (int32 Index = 0; Index < StepCount; ++Index)
	{
		const FStep& Step = Steps[Index];
		const double Age = Now - Step.Time;
		const float Hold = bConnectedTrail ? .75f + 1.25f * (Step.Passes - 1) : .36f;
		const float End = bConnectedTrail ? float(Step.RecoveryDeadline() - Step.Time) : 3.1f;
		const float Strength = Step.Time >= 0. && Age >= 0. ?
			1.f - FMath::SmoothStep(Hold, End, float(Age)) : 0.f;
		if (Strength > 0.f) Bounds += Step.Position;
		Material->SetVectorParameterValue(FootprintPins[Index],
			FLinearColor(Step.Position.X, Step.Position.Y, Step.Heading, Strength));
	}
	const FVector2D Center = Bounds.bIsValid ? Bounds.GetCenter() : FVector2D::ZeroVector;
	const double RadiusSq = Bounds.bIsValid ? FMath::Square(Bounds.GetExtent().Size() + (bConnectedTrail ? 56. : 34.)) : 0.;
	bHasActiveSteps = Bounds.bIsValid;
	Material->SetVectorParameterValue(FootprintBounds, FLinearColor(Center.X, Center.Y, RadiusSq, 0.f));
}

void UACEMeadowFootprints::Sample(const FVector& Feet, bool bGrounded, const AActor* Walker, UACEDatSubsystem& Dat)
{
	if (!Material || !GetWorld()) return;
	const double Now = GetWorld()->GetTimeSeconds();
	if (LastWalker.Get() != Walker) Reset();
	LastWalker = Walker;
	UpdateTrample(Feet, bGrounded && Walker, Now);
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
	const FVector2D Position(Foot);
	const double Heading = FMath::Atan2(Direction.Y, Direction.X);
	if (ACEOutdoorStudy::IsGroundStudy())
	{
		int32 Closest = INDEX_NONE;
		int32 FirstToRecover = 0;
		double ClosestDistance = FMath::Square(37.);
		for (int32 Index = 0; Index < UE_ARRAY_COUNT(Steps); ++Index)
		{
			const FStep& Step = Steps[Index];
			if (Step.RecoveryDeadline() < Steps[FirstToRecover].RecoveryDeadline()) FirstToRecover = Index;
			if (Step.Time < 0. || Now >= Step.RecoveryDeadline() || Now - Step.Time < .46) continue;
			const double Distance = FVector2D::DistSquared(Position, Step.Position);
			if (Distance >= ClosestDistance) continue;
			ClosestDistance = Distance;
			Closest = Index;
		}
		if (Closest != INDEX_NONE)
		{
			FStep& Step = Steps[Closest];
			Step.Position = FMath::Lerp(Step.Position, Position, .32);
			Step.Heading = Heading;
			Step.Time = Now;
			Step.Passes = FMath::Min(Step.Passes + 1, 4);
		}
		else Steps[FirstToRecover] = {Position, Heading, Now};
	}
	else
	{
		Steps[NextStep] = {Position, Heading, Now};
		NextStep = (NextStep + 1) % InstantFootprintCount;
	}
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

namespace { void DrawGrassEdgeRings(UWorld& World, const FVector& Camera, float WorldScale); }

void UACEOutdoorVegetationComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* TickFunction)
{
	TRACE_CPUPROFILER_EVENT_SCOPE(ACE_VegetationTick);
	Super::TickComponent(DeltaTime, TickType, TickFunction);
	const APlayerController* Controller = GetWorld() ? GetWorld()->GetFirstPlayerController() : nullptr;
	if (!Controller || !Controller->IsLocalController() || !Controller->GetPawn()) return;
	const auto* Player = Cast<AACEPlayerController>(Controller);
	const bool bTransition = Player && Player->IsWorldTransitionActive();
	FVector Camera;
	FRotator Rotation;
	Controller->GetPlayerViewPoint(Camera, Rotation);
	if (const auto* Block = Cast<AACELandblockActor>(GetOwner()))
		GrassViewMotion.Update(Camera, Rotation, Block->WorldScale, bTransition, FPlatformTime::Seconds());
	if (bTransition) return;
	if (const auto* Block = Cast<AACELandblockActor>(GetOwner())) DrawGrassEdgeRings(*GetWorld(), Camera, Block->WorldScale);
	if (ACEOutdoorTuning::InstancedGrass()) UpdateInstancedGrass(Camera);
	else if (!InstancedCells.IsEmpty()) ClearInstancedGrass();
	// Beyond the full-detail ring only the far instanced grass runs.
	if (const auto* Block = Cast<AACELandblockActor>(GetOwner()); Block && !Block->HasFullResDetail()) return;
	UpdateForView(Camera, 1);
}

void UACEOutdoorVegetationComponent::OnUnregister()
{
	ClearGrassBid(this);
	ClearInstancedGrass();
	Super::OnUnregister();
}

void UACEOutdoorVegetationComponent::FStreamedCell::DestroyMeshes()
{
	for (const auto& Mesh : Meshes)
		if (UProceduralMeshComponent* Component = Mesh.Get()) Component->DestroyComponent();
	Meshes.Reset();
}

void UACEOutdoorVegetationComponent::AdoptCellMeshes(int32 Key, TArrayView<const TWeakObjectPtr<UProceduralMeshComponent>> Meshes,
	bool bGrass, bool bDetailedGrass, bool bDetailedClover)
{
	InFlight.Remove(Key);
	if (auto* Old = Cells.Find(Key)) Old->DestroyMeshes();
	FStreamedCell& Cell = Cells.Add(Key);
	Cell.Meshes.Append(Meshes.GetData(), Meshes.Num());
	Cell.bGrass = bGrass;
	Cell.bDetailedGrass = bDetailedGrass;
	Cell.bDetailedClover = bDetailedClover;
	LastSettledView.Reset();
}

void UACEOutdoorVegetationComponent::RebuildCells()
{
	ClearInstancedGrass();
	for (auto& Pair : Cells) Pair.Value.DestroyMeshes();
	Cells.Reset();
	LastSettledView.Reset();
}

void UACEOutdoorVegetationComponent::ResetStreamedCells()
{
	for (auto& Pair : Cells) Pair.Value.DestroyMeshes();
	Cells.Reset();
	LastSettledView.Reset();
}

void UACEOutdoorVegetationComponent::ForgetCellBuild(int32 Key)
{
	InFlight.Remove(Key);
	LastSettledView.Reset();
}

void UACEOutdoorVegetationComponent::UpdateForView(const FVector& ViewerWorld, int32 CellBudget)
{
	TRACE_CPUPROFILER_EVENT_SCOPE(ACE_VegUpdateForView);
	auto* Block = Cast<AACELandblockActor>(GetOwner());
	auto* DatSubsystem = Dat.Get();
	if (!Block || !DatSubsystem || Block->WorldScale <= 0.f) return;
	const FVector View = ViewInBlock(*Block, ViewerWorld);
	const bool bCapture = CellBudget > 1;
	if (!bCapture && LastSettledView.IsSet() && FVector::DistSquared2D(View, LastSettledView.GetValue()) < FMath::Square(.35)) return;
	const bool bCustomGround = WITH_EDITOR && ACEOutdoorStudy::IsGroundStudy();
	const auto* ImportedGrass = GetLegionsGrassAtlas() ? LegionsGrass() : nullptr;
#if WITH_DEV_AUTOMATION_TESTS
	static const bool bSynchronousCover = FParse::Param(FCommandLine::Get(), TEXT("ACEGrassSynchronous"));
#else
	constexpr bool bSynchronousCover = false;
#endif
	const bool bAsyncCover = !bCapture && !bSynchronousCover && bCustomGround && !ImportedGrass;
	const double LoadDistance = bAsyncCover ? DistantGrassLoadDistance() : GrassLoadDistance;
	const double GrassKeepDistance = bAsyncCover ? DistantGrassReleaseDistance() : GrassReleaseDistance;
	for (auto It = Cells.CreateIterator(); It; ++It)
	{
		const int32 X = It.Key() / CellDim, Y = It.Key() % CellDim;
		const double ReleaseDistance = It.Value().bGrass ? GrassKeepDistance : CellReleaseDistance;
		if (BoundsDistanceSquared(View, X, Y, CellSize) <= FMath::Square(ReleaseDistance)) continue;
		TRACE_CPUPROFILER_EVENT_SCOPE(ACE_VegReleaseCell);
		It.Value().DestroyMeshes();
		It.RemoveCurrent();
	}
	const double BlockDistance = BoundsDistanceSquared(View, 0, 0, BlockSize);
	if (BlockDistance > FMath::Square(LoadDistance))
	{
		ClearGrassBid(this);
		return;
	}
	if (!GroundCoverMaterial) GroundCoverMaterial = bCustomGround ? GetCoverMaterial(true) : GetLegionsGrassMaterial();
	const auto* Land = DatSubsystem->FindLandblockMesh(Block->LandblockId);
	if (!Land || !Land->bHasHeights || !Land->bHasTerrain) return;

	const double Now = FPlatformTime::Seconds();
	const bool bArriving = bAsyncCover && GrassViewMotion.IsArriving(Now);
	// Rank cells by the nearer of the viewer and where the viewer is heading,
	// and hold back cells behind the camera beyond a small turning buffer.
	const FVector LeadMeters = (GrassViewMotion.Velocity * LookAheadSeconds).GetClampedToMaxSize2D(LookAheadMaxMeters);
	const FVector Ahead = ViewInBlock(*Block, ViewerWorld + LeadMeters * Block->WorldScale);
	const FVector2D Facing = FVector2D(ViewInBlock(*Block, ViewerWorld + GrassViewMotion.Forward * Block->WorldScale) - View).GetSafeNormal();
	const auto Priority = [&](int32 X, int32 Y, double Distance)
	{
		if (!bAsyncCover) return Distance;
		double Score = FMath::Min(Distance, BoundsDistanceSquared(Ahead, X, Y, CellSize));
		const FVector2D ToCell = FVector2D((X + .5) * CellSize - View.X, (Y + .5) * CellSize - View.Y).GetSafeNormal();
		if (Distance > FMath::Square(TurnBufferMeters) && FVector2D::DotProduct(ToCell, Facing) < -.25) Score *= 2.25;
		return Score;
	};

	const auto WantsDetailedGrass = [bAsyncCover](const FStreamedCell* Cell, double Distance)
	{
		const bool bHasDetail = Cell && Cell->bDetailedGrass;
		const double Threshold = bAsyncCover ?
			(bHasDetail ? StreamedGrassDetailReleaseDistance() : StreamedGrassDetailDistance()) :
			(bHasDetail ? GrassDetailReleaseDistance : GrassDetailDistance);
		return Distance <= FMath::Square(Threshold);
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
		bool bUpgrade;
	};
	TArray<FPendingCell, TInlineAllocator<16>> Pending;
	bool bLateHere = false;
	TRACE_CPUPROFILER_EVENT_SCOPE(ACE_VegRankCells);
	for (int32 X = 0; X < CellDim; ++X)
	{
		for (int32 Y = 0; Y < CellDim; ++Y)
		{
			const int32 Key = X * CellDim + Y;
			const auto* Cell = Cells.Find(Key);
			const double Distance = BoundsDistanceSquared(View, X, Y, CellSize);
			if (Distance > FMath::Square(LoadDistance)) continue;
			const bool bGrass = Cell ? Cell->bGrass : HasGrassCorners(*Land, X, Y);
			if (!bGrass && (!bCustomGround || Distance > FMath::Square(CellLoadDistance) || !HasCoverCorners(*Land, X, Y)))
				continue;
			bLateHere |= bAsyncCover && bGrass && !Cell && Distance <= FMath::Square(3.);
			if (InFlight.Contains(Key)) continue;
			// Put cheap cover in new cells before promoting them to the near mesh.
			// While arriving, every cell gets coarse cover before any is refined,
			// except the cells right around the viewer, which go straight to dense.
			const bool bImmediate = Distance <= FMath::Square(ImmediateDetailDistance);
			const bool bDetailedGrass = bGrass && (Cell || !bAsyncCover || bImmediate) &&
				!(bArriving && Cell && !Cell->bDetailedGrass && !bImmediate) &&
				(bCustomGround || UseLegacyLegionsGrassScale()) && WantsDetailedGrass(Cell, Distance);
			// Keep clover at the detailed grass tier for live Custom grass. Crossing
			// the clover-only radius no longer regenerates the entire cell.
			const bool bDetailedClover = bCustomGround && bDetailedGrass &&
				(bAsyncCover || WantsDetailedClover(Cell, Distance));
			if (!Cell || Cell->bDetailedGrass != bDetailedGrass || Cell->bDetailedClover != bDetailedClover)
				Pending.Add({Key, Priority(X, Y, Distance) + (bAsyncCover && bDetailedGrass && !bImmediate ? FMath::Square(34.) : 0.),
					bGrass, bDetailedGrass, bDetailedClover, Cell != nullptr});
		}
	}
	if (bAsyncCover && BlockDistance <= 0. && GrassViewMotion.Velocity.SizeSquared2D() > 1.)
	{
		++GrassStats.Samples;
		GrassStats.LateSamples += bLateHere;
	}
	if (Pending.IsEmpty()) ClearGrassBid(this);
	if ((Pending.IsEmpty() && InFlight.IsEmpty()) || (!bAsyncCover && Pending.Num() <= CellBudget)) LastSettledView = View;
	const bool bBuildRocks = bCustomGround && !bBuiltRockBatch && (!bAsyncCover || !Cells.IsEmpty() || Pending.IsEmpty()) &&
		BlockDistance <= FMath::Square(CellLoadDistance);
	if (Pending.IsEmpty() && !bBuildRocks) return;
	Pending.Sort([](const FPendingCell& A, const FPendingCell& B)
	{
		return A.Distance < B.Distance;
	});
	int32 DispatchBudget = CellBudget;
	if (bAsyncCover && !bBuildRocks)
	{
		const int32 Slots = (bArriving ? ArrivalGroundCoverBuildSlots : GroundCoverBuildSlots) - GroundCoverBuildsInFlight;
		// Bid even when no slot is free so the next free slot goes to the best cell.
		const bool bBest = PlaceGrassBid(this, Pending[0].Distance, Now);
		if (!bBest || Slots <= 0 || QueuedGrassCells() >= MaxQueuedGrassCells) return;
		DispatchBudget = FMath::Min(Slots, bArriving ? 3 : 1);
	}
	if (CellBudget == 1 && LastCellAttemptFrame == GFrameCounter) return;
	if (CellBudget == 1) LastCellAttemptFrame = GFrameCounter;
	TRACE_CPUPROFILER_EVENT_SCOPE(ACE_VegDispatch);
	ACEOutdoorVegetation::FGroundSampler Sampler = [&]
	{
		TRACE_CPUPROFILER_EVENT_SCOPE(ACE_VegGroundSampler);
		return ACEOutdoorVegetation::FGroundSampler(*DatSubsystem, *Land);
	}();
	if (bBuildRocks)
	{
		// Streaming: one piece per update (each is 25-50 ms). A capture builds all at once.
		const int32 FirstStage = RockBatchStage, LastStage = bAsyncCover ? RockBatchStage : 2;
		RockBatchStage = LastStage + 1;
		bBuiltRockBatch = RockBatchStage >= 3;
		if (!bBuiltRockBatch) LastSettledView.Reset();
#if WITH_EDITOR
		for (int32 Stage = FirstStage; Stage <= LastStage; ++Stage)
		{
			if (Stage == 0)
			{
				TRACE_CPUPROFILER_EVENT_SCOPE(ACE_VegRocks);
				ACEOutdoorRocks::Attach(*Block, *Land, Sampler, Block->WorldScale);
			}
			else if (Stage == 1)
			{
				TRACE_CPUPROFILER_EVENT_SCOPE(ACE_VegLeafLitter);
				BuildLeafLitter(*Block, *DatSubsystem, *Land, Sampler);
			}
			else
			{
				TRACE_CPUPROFILER_EVENT_SCOPE(ACE_VegAntMounds);
				BuildAntMounds(*Block, *Land, Sampler);
			}
		}
#endif
		// Space the one-time debris batch apart from grass streaming work.
		if (bAsyncCover) return;
	}
	for (int32 Index = 0; Index < FMath::Min(DispatchBudget, Pending.Num()); ++Index)
	{
		const FPendingCell& Next = Pending[Index];
		const int32 Key = Next.Key, X = Key / CellDim, Y = Key % CellDim;
		const auto* GroundTile = [&] { TRACE_CPUPROFILER_EVENT_SCOPE(ACE_VegGetTile); return Sampler.GetTile(X, Y); }();
		if (bAsyncCover && GroundTile)
		{
			TRACE_CPUPROFILER_EVENT_SCOPE(ACE_VegSnapshotAndDispatch);
			// Snapshot the small heightfield and sampled paint. No worker references
			// the DAT cache, a landblock component, or a material.
			FACEBuiltLandblockMesh Heightfield;
			Heightfield.LandblockId = Land->LandblockId;
			Heightfield.bHasHeights = Land->bHasHeights;
			Heightfield.bHasTerrain = Land->bHasTerrain;
			Heightfield.bHasCellWater = Land->bHasCellWater;
			Heightfield.BlockWaterType = Land->BlockWaterType;
			FMemory::Memcpy(Heightfield.HeightsAc, Land->HeightsAc, sizeof(Heightfield.HeightsAc));
			FMemory::Memcpy(Heightfield.Terrain, Land->Terrain, sizeof(Heightfield.Terrain));
			FMemory::Memcpy(Heightfield.CellWaterType, Land->CellWaterType, sizeof(Heightfield.CellWaterType));
			const double Scale = Block->WorldScale;
			++GroundCoverBuildsInFlight;
			InFlight.Add(Key);
			LastSettledView.Reset();
			const TWeakObjectPtr<UACEOutdoorVegetationComponent> WeakDetail(this);
			AsyncTask(ENamedThreads::AnyBackgroundThreadNormalTask,
				[WeakDetail, Heightfield = MoveTemp(Heightfield), GroundSnapshot = SnapshotGroundTile(*GroundTile), Next, X, Y, Scale]
				{
					FGeneratedGroundCover Cover;
					GenerateCellCover(Cover, Heightfield, GroundSnapshot, X, Y, Scale,
						Next.bDetailedGrass, Next.bDetailedClover, nullptr, false, true);
					if (Next.bDetailedGrass && Cover.bGrassCell && !ACEOutdoorTuning::InstancedGrass())
					{
						FGeneratedGroundCover Far;
						GenerateCellCover(Far, Heightfield, GroundSnapshot, X, Y, Scale, false, false, nullptr, false, true);
						TagCoverTier(Cover, NearTierTag);
						TagCoverTier(Far, FarTierTag);
						AppendCover(Cover, Far);
					}
					TSharedPtr<FCellPieces> Cell = MakeShared<FCellPieces>();
					MakeCellPieces(Cover, *Cell);
					AsyncTask(ENamedThreads::GameThread, [WeakDetail, Cell = MoveTemp(Cell), Next, X, Y]() mutable
					{
						--GroundCoverBuildsInFlight;
						QueueGrassUpload({WeakDetail, MoveTemp(Cell), 0, Next.Key, X, Y, Next.bGrass,
							Next.bDetailedGrass, Next.bDetailedClover, Next.bUpgrade, FPlatformTime::Seconds()});
					});
				});
			continue;
		}
		TRACE_CPUPROFILER_EVENT_SCOPE(ACE_VegSyncCell);
		FGeneratedGroundCover Cover;
		if (GroundTile)
			GenerateCellCover(Cover, *Land, *GroundTile, X, Y, Block->WorldScale,
				Next.bDetailedGrass, Next.bDetailedClover, ImportedGrass, !bCustomGround);
		const TWeakObjectPtr<UProceduralMeshComponent> Mesh = AttachCellCover(*Block, Cover, !bCustomGround);
		AdoptCellMeshes(Key, Mesh.IsValid() ? TArrayView<const TWeakObjectPtr<UProceduralMeshComponent>>(&Mesh, 1) :
			TArrayView<const TWeakObjectPtr<UProceduralMeshComponent>>(), Next.bGrass, Next.bDetailedGrass, Next.bDetailedClover);
	}
}

// ---------------------------------------------------------------------------
// Instanced grass (pilot). Grass is a few clump meshes, made once in the meadow
// style with three versions each (full blades, single-segment blades, a few
// wide blades). Cells only hold instance lists, so loading is cheap and the
// same clumps reach the far edge. Past 32 m and 72 m the material sinks the
// higher thinning ranks and widens the rest; cells there are built without them.
// ---------------------------------------------------------------------------
namespace
{
	constexpr int32 ClumpVariants = 7;
	/** Variants from here on are species clumps (clover and flowers, seed heads, weeds). */
	constexpr int32 SpeciesVariant = 4;
	// Per clump: tint (3), thinning rank, root ground colour (3), ground normal (3).
	constexpr int32 InstancedCustomFloats = 10;
	TAutoConsoleVariable<int32> CVarGrassDebugCells(TEXT("ace.Grass.DebugCells"), 0,
		TEXT("Instanced grass pilot diagnostic: 1 tints each 24 m cell in a red/blue checkerboard and darkens alternate landblocks (then ace.Grass.Rebuild)."));
	// Thinning levels (ace.Grass.MidEdge/FarEdge/MidKeep/FarKeep): full, mid, far.
	double InstancedLevelEdge(int32 Index) { return Index == 0 ? ACEOutdoorTuning::ThinMidEdge() : ACEOutdoorTuning::ThinFarEdge(); }
	TAutoConsoleVariable<int32> CVarGrassHierarchical(TEXT("ace.Grass.Hierarchical"), 0,
		TEXT("Instanced grass pilot: 1 = hierarchical parts that pick the clump detail level per small cluster (no 24 m cells switching at once); 0 = one level per cell part. New parts only (ace.Grass.Rebuild)."));
	TAutoConsoleVariable<int32> CVarGrassVisible(TEXT("ace.Grass.Visible"), 1,
		TEXT("0 hides the instanced grass without dropping it (frame-time tests; grass quality Off)."));
	TAutoConsoleVariable<int32> CVarGrassShowEdges(TEXT("ace.Grass.ShowEdges"), 0,
		TEXT("Draws grass distance rings on the ground around the camera: green = full density ends (MidEdge), yellow = FarEdge, red = FarDistance."));
	void DrawGrassEdgeRings(UWorld& World, const FVector& Camera, float WorldScale)
	{
#if ENABLE_DRAW_DEBUG
		static uint64 LastFrame = 0;
		if (CVarGrassShowEdges.GetValueOnGameThread() == 0 || LastFrame == GFrameCounter || WorldScale <= 0.f) return;
		LastFrame = GFrameCounter;
		const double Radii[] = { InstancedLevelEdge(0), InstancedLevelEdge(1), ACEOutdoorTuning::FarDistance() };
		const FColor Colors[] = { FColor::Green, FColor::Yellow, FColor::Red };
		constexpr int32 Segments = 96;
		FCollisionQueryParams Query(SCENE_QUERY_STAT(ACEGrassEdgeRings), false);
		for (int32 R = 0; R < 3; ++R)
		{
			FVector Previous;
			for (int32 I = 0; I <= Segments; ++I)
			{
				const double Angle = 2. * PI * I / Segments;
				FVector Point = Camera + FVector(FMath::Cos(Angle), FMath::Sin(Angle), 0.) * Radii[R] * WorldScale;
				FHitResult Hit;
				if (World.LineTraceSingleByChannel(Hit, Point + FVector(0, 0, 500. * WorldScale), Point - FVector(0, 0, 500. * WorldScale), ECC_Visibility, Query))
					Point = Hit.ImpactPoint;
				Point.Z += 1.5 * WorldScale;
				if (I > 0) DrawDebugLine(&World, Previous, Point, Colors[R], false, -1.f, SDPG_World, 8.f + 4.f * R);
				Previous = Point;
			}
		}
#endif
	}
	float InstancedLevelKeep(int32 Level) { return Level == 0 ? 1.f : Level == 1 ? ACEOutdoorTuning::ThinMidKeep() : ACEOutdoorTuning::ThinFarKeep(); }
	int32 InstancedBuildsInFlight = 0;
	const FLinearColor ClumpGround(.20f, .25f, .10f);

	// Static meshes store vertex colour sRGB-encoded and the material reads it raw.
	// Decode first so the bytes match the procedural meshes' linear colours.
	FVector4f StaticVertexColor(const FLinearColor& Color)
	{
		const FLinearColor Decoded = FLinearColor::FromSRGBColor(Color.ToFColor(false));
		return FVector4f(Decoded.R, Decoded.G, Decoded.B, Color.A);
	}

	// Each blade's thinning rank: a hash of its root (vertex + root offset), so all of
	// a blade's vertices share it. The material sinks high ranks by distance, and the
	// lower clump detail levels keep only the low ranks, so a swap shows no change.
	// Clump detail levels 0..LastRankedLod are rank subsets of the full clump; then two far sprays.
	constexpr int32 LastRankedLod = 3;
	constexpr float LodRankKeep[LastRankedLod + 1] = {1.f, .6f, .3f, .14f};
	constexpr int32 ClumpLods = LastRankedLod + 3;
	TAutoConsoleVariable<float> CVarGrassNearKeep(TEXT("ace.Grass.NearKeep"), .75f,
		TEXT("Instanced grass pilot: share of blades the full-detail clump keeps (the rest dropped, kept blades widened), .3-1. Needs a restart."));
	float NearBladeKeep() { return FMath::Clamp(CVarGrassNearKeep.GetValueOnAnyThread(), .3f, 1.f); }

	/** Per-vertex blade rank: each connected piece (a blade) gets one value, hashed from
	 *  its lowest vertex position, so a subset of the mesh gets the same ranks. */
	TArray<float> BladeRanks(const FCoverMesh& Mesh)
	{
		const int32 Count = Mesh.Positions.Num();
		TArray<int32> Parent;
		Parent.SetNumUninitialized(Count);
		for (int32 Index = 0; Index < Count; ++Index) Parent[Index] = Index;
		auto Find = [&Parent](int32 V) { while (Parent[V] != V) V = Parent[V] = Parent[Parent[V]]; return V; };
		for (int32 Index = 0; Index + 2 < Mesh.Indices.Num(); Index += 3)
		{
			const int32 A = Find(Mesh.Indices[Index]);
			Parent[Find(Mesh.Indices[Index + 1])] = A;
			Parent[Find(Mesh.Indices[Index + 2])] = A;
		}
		auto Less = [](const FVector& L, const FVector& R) { return L.X != R.X ? L.X < R.X : L.Y != R.Y ? L.Y < R.Y : L.Z < R.Z; };
		TMap<int32, FVector> Lowest;
		for (int32 Index = 0; Index < Count; ++Index)
		{
			FVector& Low = Lowest.FindOrAdd(Find(Index), Mesh.Positions[Index]);
			if (Less(Mesh.Positions[Index], Low)) Low = Mesh.Positions[Index];
		}
		TArray<float> Ranks;
		Ranks.SetNumUninitialized(Count);
		for (int32 Index = 0; Index < Count; ++Index)
		{
			const FVector& Low = Lowest[Find(Index)];
			const uint32 Hash = HashCombineFast(HashCombineFast(GetTypeHash(FMath::RoundToInt(Low.X * 8.)), GetTypeHash(FMath::RoundToInt(Low.Y * 8.))),
				GetTypeHash(FMath::RoundToInt(Low.Z * 8.)));
			Ranks[Index] = float(Hash % 65521u) / 65521.f;
		}
		return Ranks;
	}

	/** The blades of Full whose rank is below Keep. */
	FCoverMesh RankSubset(const FCoverMesh& Full, float Keep)
	{
		const TArray<float> Ranks = BladeRanks(Full);
		FCoverMesh Out;
		TArray<int32> Remap;
		Remap.Init(INDEX_NONE, Full.Positions.Num());
		for (int32 Index = 0; Index + 2 < Full.Indices.Num(); Index += 3)
		{
			const int32 Tri[3] = {Full.Indices[Index], Full.Indices[Index + 1], Full.Indices[Index + 2]};
			if (Ranks[Tri[0]] >= Keep) continue; // one blade: all three share the rank
			for (int32 V : Tri)
			{
				if (Remap[V] == INDEX_NONE)
				{
					Remap[V] = Out.Positions.Num();
					Out.Positions.Add(Full.Positions[V]);
					Out.Normals.Add(Full.Normals[V]);
					Out.Colors.Add(Full.Colors[V]);
					Out.UVs.Add(Full.UVs[V]);
					Out.RootOffsets.Add(Full.RootOffsets[V]);
				}
				Out.Indices.Add(Remap[V]);
			}
		}
		return Out;
	}

	void CoverToDescription(const FCoverMesh& Mesh, FMeshDescription& Desc, int32 Lod = -1)
	{
		FStaticMeshAttributes Attr(Desc);
		Attr.Register();
		auto Positions = Attr.GetVertexPositions();
		auto Normals = Attr.GetVertexInstanceNormals();
		auto Colors = Attr.GetVertexInstanceColors();
		auto UVs = Attr.GetVertexInstanceUVs();
		UVs.SetNumChannels(Lod >= 0 ? 3 : 2);
		const TArray<float> Ranks = Lod >= 0 && Lod <= LastRankedLod ? BladeRanks(Mesh) : TArray<float>();
		const FPolygonGroupID Group = Desc.CreatePolygonGroup();
		Attr.GetPolygonGroupMaterialSlotNames()[Group] = TEXT("Grass");
		TArray<FVertexInstanceID> Instances;
		Instances.SetNum(Mesh.Positions.Num());
		for (int32 Index = 0; Index < Mesh.Positions.Num(); ++Index)
		{
			const FVertexID Vertex = Desc.CreateVertex();
			Positions[Vertex] = FVector3f(Mesh.Positions[Index]);
			const FVertexInstanceID Instance = Desc.CreateVertexInstance(Vertex);
			Normals[Instance] = FVector3f(Mesh.Normals[Index]);
			Colors[Instance] = StaticVertexColor(Mesh.Colors[Index]);
			UVs.Set(Instance, 0, FVector2f(Mesh.UVs[Index]));
			UVs.Set(Instance, 1, FVector2f(Mesh.RootOffsets[Index]));
			if (Lod >= 0)
			{
				// The far sprays (last level) are not part of the full clump: never thinned.
				UVs.Set(Instance, 2, FVector2f(Lod <= LastRankedLod ? Ranks[Index] : 0.f, float(Lod)));
			}
			Instances[Index] = Instance;
		}
		for (int32 Index = 0; Index + 2 < Mesh.Indices.Num(); Index += 3)
		{
			const int32 A = Mesh.Indices[Index], B = Mesh.Indices[Index + 1], C = Mesh.Indices[Index + 2];
			if (A == B || B == C || A == C) continue;
			Desc.CreateTriangle(Group, {Instances[A], Instances[B], Instances[C]});
		}
	}

	bool HasFlower(const FCoverMesh& Mesh)
	{
		for (const FLinearColor& Color : Mesh.Colors)
			if (Color.R > .5f) return true;
		return false;
	}

	/** Extra plants over a short stand for the species variants (Kind 0 clover and
	 *  flowers, 1 dry seed heads, 2 broad-leaf weeds). */
	TAutoConsoleVariable<int32> CVarGrassStyle(TEXT("ace.Grass.Style"), 2,
		TEXT("Instanced grass look (default 2, picked 2026-12-02): 0 previous, 1 stylized (AC painterly: fewer wide blades, dark root to warm tip, soft light), 2 realistic (deep roots, mixed dead blades, fine tips). Needs a restart."));
	int32 GrassStyle() { return FMath::Clamp(CVarGrassStyle.GetValueOnAnyThread(), 0, 2); }

	/** Restyles a built clump level in place (ace.Grass.Style). */
	void StyleClump(FCoverMesh& Mesh, double Scale, int32 Style)
	{
		if (Style == 0 || Mesh.Positions.IsEmpty()) return;
		const TArray<float> Ranks = BladeRanks(Mesh);
		const FVector Up = FVector::UpVector;
		for (int32 Index = 0; Index < Mesh.Positions.Num(); ++Index)
		{
			const float Height = FMath::Clamp(float(Mesh.Positions[Index].Z / (Scale * .55)), 0.f, 1.f);
			const float Blade = FMath::Frac(Ranks[Index] * 37.17f);
			FLinearColor& Color = Mesh.Colors[Index];
			const float Wind = Color.A;
			if (Style == 1)
			{
				// AC1/AC2 painterly: few tones, a strong value ramp from shadowed root to sunlit tip,
				// and light that varies by clump rather than by blade.
				const FLinearColor Root(.028f, .058f, .016f), Mid(.098f, .160f, .036f), Tip(.33f, .355f, .088f);
				const float T = FMath::SmoothStep(0.f, 1.f, FMath::Pow(Height, .8f));
				const FLinearColor Ramp = T < .5f ? FMath::Lerp(Root, Mid, T * 2.f) : FMath::Lerp(Mid, Tip, T * 2.f - 1.f);
				const bool bPlant = Color.R > Color.G * .9f || Color.B > Color.G * .9f; // flowers and seed heads keep their hue
				Color = bPlant ? Color : FMath::Lerp(Ramp, Color * (Ramp.G / FMath::Max(Color.G, .001f)), .15f) * FMath::Lerp(.88f, 1.12f, Blade);
				Mesh.Normals[Index] = FMath::Lerp(Mesh.Normals[Index], Up, .65f).GetSafeNormal();
			}
			else
			{
				// Realistic: occluded roots, a share of dead and yellowing blades, cooler fine tips.
				const float Depth = FMath::Lerp(.38f, 1.f, FMath::Pow(Height, .55f));
				if (Blade < .09f) Color = FMath::Lerp(Color, FLinearColor(.26f, .21f, .095f), .85f);
				else if (Blade < .22f) Color = FMath::Lerp(Color, FLinearColor(.24f, .26f, .07f), .45f);
				Color = Color * Depth * FMath::Lerp(.85f, 1.12f, FMath::Frac(Blade * 13.3f));
				Color = FMath::Lerp(Color, Color * FLinearColor(.92f, 1.04f, 1.08f), Height * .5f);
				Mesh.Normals[Index] = FMath::Lerp(Mesh.Normals[Index], Up, .2f).GetSafeNormal();
			}
			Color.A = Wind;
		}
	}

	void AddSpecialClump(FCoverMesh& Mesh, int32 Kind, double Scale, int32 Seed)
	{
		FRandomStream Random(Seed ^ 0x6d2b79f5);
		const FVector Up = FVector::UpVector;
		auto Spot = [&](float Spread) { return Scale * FVector(Random.FRandRange(-Spread, Spread), Random.FRandRange(-Spread, Spread), -.012); };
		auto Heading = [&]() { const float A = Random.FRandRange(0.f, float(UE_TWO_PI)); return FVector(FMath::Cos(A), FMath::Sin(A), 0.); };
		if (Kind == 0)
		{
			// White clover mat with a few yellow flowers and a seed clock.
			const FLinearColor Clover(.071f, .160f, .058f);
			for (int32 Plant = 0; Plant < 6; ++Plant)
			{
				const FVector Crown = Spot(.22f) + Up * (Scale * Random.FRandRange(.035f, .07f));
				const FVector Along = Heading();
				for (int32 Leaf = 0; Leaf < 3; ++Leaf)
				{
					const FVector Dir = Along.RotateAngleAxis(Leaf * 120.f + Random.FRandRange(-12.f, 12.f), Up);
					const double Length = Scale * Random.FRandRange(.042f, .066f);
					AddCloverLeaf(Mesh, Crown, Dir, Up, Length, Length * .82, Scale * .01, Clover * Random.FRandRange(.85f, 1.15f));
				}
			}
			const int32 Flowers = Random.RandRange(1, 3);
			for (int32 Flower = 0; Flower < Flowers; ++Flower)
				AddDandelion(Mesh, Random, Spot(.20f), Up, Heading(), Scale * Random.FRandRange(.55f, .85f), Flower == 0 && Random.FRand() < .5f);
		}
		else if (Kind == 1)
		{
			// Dry, tall seed-headed grass: straw blades and foxtails above the stand.
			const FLinearColor Straw(.33f, .30f, .12f), Tawny(.25f, .24f, .085f);
			for (int32 Blade = 0; Blade < 16; ++Blade)
			{
				const FLinearColor Color = FMath::Lerp(Tawny, Straw, Random.FRand()) * Random.FRandRange(.85f, 1.1f);
				AddMeadowBlade(Mesh, Spot(.06f), Heading(), Up, Scale * Random.FRandRange(.45f, .78f),
					Scale * Random.FRandRange(.005f, .009f), Color, Random.FRandRange(.20f, .45f), .10, 2);
			}
			for (int32 Head = 0; Head < 4; ++Head)
				AddFoxtail(Mesh, Random, Spot(.08f), Heading(), Up, Scale * Random.FRandRange(1.f, 1.3f), Straw);
		}
		else
		{
			// Plantain-like rosettes: broad flat leaves and an upright seed spike.
			const FLinearColor Leaf(.066f, .150f, .052f);
			for (int32 Rosette = 0; Rosette < 2; ++Rosette)
			{
				const FVector Crown = Spot(.16f) + Up * (Scale * .03);
				const FVector Along = Heading();
				for (int32 Index = 0; Index < 6; ++Index)
				{
					const FVector Dir = Along.RotateAngleAxis(Index * 137.5f, Up);
					const double Length = Scale * Random.FRandRange(.11f, .19f);
					AddRoundedLeaf(Mesh, Crown, Dir, Up, Length, Length * Random.FRandRange(.36f, .48f),
						Scale * Random.FRandRange(.02f, .06f), Leaf * Random.FRandRange(.85f, 1.15f), .05f);
				}
				AddMeadowBlade(Mesh, Crown, Heading(), Up, Scale * Random.FRandRange(.30f, .42f), Scale * .006,
					FLinearColor(.17f, .19f, .07f), .08, 0., 3);
			}
		}
	}

	/** Builds clump variant meshes once: 0-1 short stands, 2-3 with a tall crown, 4-6 species (AddSpecialClump). */
	UStaticMesh* GetGrassClump(int32 Variant, double Scale)
	{
		static TWeakObjectPtr<UStaticMesh> Cache[ClumpVariants];
		static double CachedScale = 0.;
		// LOD distances are baked into the mesh: a new ace.Grass.LodScale (grass quality) needs new clumps.
		static float CachedLodScale = 0.f;
		if (CachedScale != Scale || CachedLodScale != ACEOutdoorTuning::LodScale())
		{
			for (auto& Entry : Cache) Entry.Reset();
			CachedScale = Scale;
			CachedLodScale = ACEOutdoorTuning::LodScale();
		}
		if (UStaticMesh* Mesh = Cache[Variant].Get()) return Mesh;
		TRACE_CPUPROFILER_EVENT_SCOPE(ACE_BuildGrassClump);

		// Find a spot whose stand height suits the variant and has no colour patch
		// (instances carry the patch colour), then build the three versions there.
		const bool bTall = Variant >= 2 && Variant < SpeciesVariant;
		FVector2D Location(17.3 + Variant * 101.7, 41.9 + Variant * 57.1);
		for (int32 Try = 0; Try < 4000; ++Try)
		{
			const FVector2D Candidate(17.3 + Variant * 101.7 + Try * 3.71, 41.9 + Variant * 57.1 + Try * 1.93);
			const float Neighborhood = FMath::PerlinNoise2D(Candidate * .19 + FVector2D(19., -8.));
			const float Stand = FMath::SmoothStep(-.20f, .38f, Neighborhood + .31f * FMath::PerlinNoise2D(Candidate * .71));
			const FVector2f Patches = MeadowPatches(Candidate.X, Candidate.Y);
			if (Patches.X > .05f || Patches.Y > .05f || (bTall ? Stand < .8f : Stand > .25f)) continue;
			Location = Candidate;
			break;
		}
		const FVector Up = FVector::UpVector;
		FCoverMesh Lods[ClumpLods];
		int32 Seed = 0x51ed27 + Variant * 7919;
		for (int32 Try = 0; Try < 512; ++Try, Seed += 131)
		{
			FCoverMesh Under;
			AddMeadowGroundcover(Under, FVector::ZeroVector, Up, Location, ClumpGround, Scale, 1.f, .8f, Seed ^ 0x2f);
			if (HasFlower(Under)) continue;
			FCoverMesh Full;
			AddMixedMeadow(Full, FVector::ZeroVector, Up, Scale, Location, ClumpGround, Seed, true);
			if (HasFlower(Full)) continue;
			// A tall-crown variant needs its crown (the mixed meadow rolls for it).
			if (bTall && Full.Positions.Num() < 120 && Try < 500) continue;
			if (Variant >= SpeciesVariant) AddSpecialClump(Full, Variant - SpeciesVariant, Scale, Seed);
			Lods[0] = MoveTemp(Full);
			FGeneratedGroundCover Into, From;
			Into.Mesh = MoveTemp(Lods[0]);
			// Two more low sprays either side fill the clump's skirt, as the dense
			// meadow's groundcover-only spots did.
			From.Mesh = MoveTemp(Under);
			AppendCover(Into, From);
			for (const FVector& Offset : {FVector(.16 * Scale, .05 * Scale, 0.), FVector(-.09 * Scale, -.15 * Scale, 0.)})
			{
				FGeneratedGroundCover Skirt;
				AddMeadowGroundcover(Skirt.Mesh, Offset, Up, Location, ClumpGround, Scale * .85, 1.f, .8f, Seed ^ int32(Offset.X * 7.));
				if (!HasFlower(Skirt.Mesh)) AppendCover(Into, Skirt);
			}
			Lods[0] = MoveTemp(Into.Mesh);
			break;
		}
		// Grass cost is mostly vertices (half resolution saved only a fifth of it), so the
		// full clump keeps the lower ranks only and its blades are widened (as the
		// material widens thinned blades) to cover the same ground.
		{
			// The stylized look keeps half as many blades again, twice as wide.
			// Realistic keeps a fifth more (players asked for thicker grass).
			const float Keep = FMath::Clamp(NearBladeKeep() * (GrassStyle() == 1 ? .45f : GrassStyle() == 2 ? 1.2f : 1.f), .2f, 1.f);
			const double Widen = GrassStyle() == 1 ? 1.6 : .5 * (1. / FMath::Sqrt(Keep) - 1.) + .04;
			Lods[0] = RankSubset(Lods[0], Keep);
			for (int32 Index = 0; Index < Lods[0].Positions.Num(); ++Index)
			{
				const FVector2D Anchor = Lods[0].RootOffsets[Index];
				Lods[0].Positions[Index] -= FVector(Anchor.X, Anchor.Y, 0.) * Widen;
				Lods[0].RootOffsets[Index] = Anchor * (1. + Widen);
			}
		}
		for (int32 Lod = 1; Lod <= LastRankedLod; ++Lod) Lods[Lod] = RankSubset(Lods[0], LodRankKeep[Lod]);
		constexpr int32 Sprays = LastRankedLod + 1;
		AddMixedMeadow(Lods[Sprays], FVector::ZeroVector, Up, Scale * 1.12, Location, ClumpGround, Seed, false);
		AddMixedMeadow(Lods[Sprays], FVector::ZeroVector, Up, Scale * 1.12, Location + FVector2D(.37, .11), ClumpGround, Seed ^ 0x77, false);
		AddMixedMeadow(Lods[Sprays + 1], FVector::ZeroVector, Up, Scale * 1.34, Location, ClumpGround, Seed, false);
		for (int32 Lod = 0; Lod < ClumpLods; ++Lod)
			if (Lods[Lod].Indices.IsEmpty())
			{
				UE_LOG(LogTemp, Warning, TEXT("ACE instanced grass: clump %d level %d could not be built"), Variant, Lod);
				return nullptr;
			}

		for (FCoverMesh& Level : Lods) StyleClump(Level, Scale, GrassStyle());
		FMeshDescription Descriptions[ClumpLods];
		for (int32 Lod = 0; Lod < ClumpLods; ++Lod) CoverToDescription(Lods[Lod], Descriptions[Lod], Lod);
		auto* Mesh = NewObject<UStaticMesh>(GetTransientPackage(), NAME_None, RF_Transient);
		Mesh->GetStaticMaterials().Add(FStaticMaterial(GetCoverMaterial(true), TEXT("Grass")));
		// Fast runtime builds skip the editor's UV-density pass; cooked builds ensure without this.
		Mesh->GetStaticMaterials().Last().UVChannelData.bInitialized = true;
		UStaticMesh::FBuildMeshDescriptionsParams Params;
		Params.bBuildSimpleCollision = false;
		Params.bFastBuild = true;
		Params.bMarkPackageDirty = false;
		TArray<const FMeshDescription*> DescriptionPtrs;
		for (const FMeshDescription& Description : Descriptions) DescriptionPtrs.Add(&Description);
		Mesh->BuildFromMeshDescriptions(DescriptionPtrs, Params);
		FStaticMeshRenderData* Render = Mesh->GetRenderData();
		if (!Render || Render->LODResources.Num() < ClumpLods) return nullptr;
		// Screen size is about radius / distance (m) at 90 degrees. Each rank subset
		// takes over where the material's per-blade thinning has hidden the blades it
		// drops; the sprays take over at 24 m and 40 m (x ace.Grass.LodScale).
		const float Radius = FMath::Max(float(Render->Bounds.SphereRadius), 1.f);
		const FLinearColor Thin = ACEOutdoorTuning::BladeThin();
		auto KeepDistance = [&Thin](float Keep)
		{
			const float F = FMath::Clamp((1.f - Keep) / FMath::Max(1.f - Thin.B, .01f), 0.f, 1.f);
			const float T = .5f - FMath::Sin(FMath::Asin(1.f - 2.f * F) / 3.f); // inverse smoothstep
			return (Thin.R + T * (Thin.G - Thin.R)) / 100.f;
		};
		const float LodScale = ACEOutdoorTuning::LodScale();
		FString Counts;
		for (int32 Lod = 0; Lod < ClumpLods; ++Lod)
		{
			const float Meters = Lod == 0 ? 0.f : Lod <= LastRankedLod ? KeepDistance(LodRankKeep[Lod]) :
				(Lod == LastRankedLod + 1 ? 24.f : 40.f) * LodScale;
			Render->ScreenSize[Lod].Default = Lod == 0 ? 1.f : Radius / float(FMath::Max(Meters, 1.f) * Scale);
			Counts += FString::Printf(TEXT(" %d@%.0fm"), Lods[Lod].Positions.Num(), Meters);
		}
		UE_LOG(LogTemp, Display, TEXT("ACE instanced grass: clump %d (%s) verts@from%s, radius %.0f"), Variant,
			bTall ? TEXT("tall") : TEXT("short"), *Counts, Radius);
		Cache[Variant] = Mesh;
		return Mesh;
	}

	struct FInstancedBuild
	{
		TArray<FTransform> Transforms[ClumpVariants];
		TArray<float> CustomData[ClumpVariants];
		/** Streaming stats: worker placement time, and when the cell was requested. */
		double WorkerSeconds = 0.;
		double Requested = 0.;
	};

	/** Worker: clump placements for one cell, using the dense meadow's fill rules. */
	void PlaceGrassClumps(FInstancedBuild& Out, const FACEBuiltLandblockMesh& Land,
		const ACEOutdoorVegetation::FGroundTile& GroundTile, int32 CellX, int32 CellY, double Scale, int32 Level,
		TConstArrayView<FVector3f> Canopies = {})
	{
		const FVector4f GrassLayers(IsGrass(GroundTile.Types[0]) ? 1.f : 0.f, IsGrass(GroundTile.Types[1]) ? 1.f : 0.f,
			IsGrass(GroundTile.Types[2]) ? 1.f : 0.f, IsGrass(GroundTile.Types[3]) ? 1.f : 0.f);
		// Unused layers carry zero coverage, so a 0 type there adds nothing.
		const auto IsBarren = [&](int32 Index) { return GroundTile.Types[Index] == BarrenRockType ? 1.f : 0.f; };
		const FVector4f BarrenLayers(IsBarren(0), IsBarren(1), IsBarren(2), IsBarren(3));
		if (GrassLayers.X + GrassLayers.Y + GrassLayers.Z + GrassLayers.W + BarrenLayers.X + BarrenLayers.Y +
			BarrenLayers.Z + BarrenLayers.W <= 0.f) return;
		const float Keep = InstancedLevelKeep(Level);
		const double WorldX = double(Land.LandblockId >> 24) * BlockSize + CellX * CellSize;
		const double WorldY = double((Land.LandblockId >> 16) & 255u) * BlockSize + CellY * CellSize;
		FRandomStream Random(int32(Land.LandblockId ^ uint32((CellX * CellDim + CellY + 1) * 0x2C1B3C6Du)));
		FLinearColor DebugTint = FLinearColor::White;
		if (CVarGrassDebugCells.GetValueOnAnyThread() != 0)
		{
			DebugTint = (CellX + CellY) % 2 ? FLinearColor(1.6f, .6f, .6f) : FLinearColor(.6f, .8f, 1.7f);
			if (((Land.LandblockId >> 24) + ((Land.LandblockId >> 16) & 255u)) % 2) DebugTint *= .55f;
		}
		constexpr int32 Dim = 64;
		struct FBarrenDebug { int32 Spots = 0, Kept = 0, Fill = 0, Slope = 0, Placed = 0; double Green = 0., FillSum = 0.; } Debug;
		const bool bDebug = CVarGrassDebugCells.GetValueOnAnyThread() != 0;
		// Meadow stones in this cell: grass stays off a small ring around each and is shorter just outside it.
		TArray<ACEOutdoorVegetation::FMeadowStone, TInlineAllocator<8>> Stones;
		int32 StoneCut = 0, ShadeCut = 0;
		ON_SCOPE_EXIT { if (StoneCut + ShadeCut > 0) UE_LOG(LogTemp, Verbose, TEXT("ACE grass clear %08X cell %d,%d L%d: stones %d (%d cut), canopies %d (%d cut)"), Land.LandblockId, CellX, CellY, Level, Stones.Num(), StoneCut, Canopies.Num(), ShadeCut); };
		{
			const int32 GX0 = FMath::FloorToInt32(WorldX / ACEOutdoorVegetation::MeadowStoneGrid);
			const int32 GY0 = FMath::FloorToInt32(WorldY / ACEOutdoorVegetation::MeadowStoneGrid);
			const int32 Span = FMath::CeilToInt32(CellSize / ACEOutdoorVegetation::MeadowStoneGrid);
			for (int32 GY = GY0; GY < GY0 + Span; ++GY)
				for (int32 GX = GX0; GX < GX0 + Span; ++GX)
					if (ACEOutdoorVegetation::FMeadowStone Stone; ACEOutdoorVegetation::MeadowStoneAt(GX, GY, Stone)) Stones.Add(Stone);
		}
		ON_SCOPE_EXIT
		{
			if (bDebug && Debug.Spots > 0)
				UE_LOG(LogTemp, Display, TEXT("ACE barren clumps %08X cell %d,%d L%d: spots %d kept-rank %d pass-fill %d pass-slope %d placed %d, greenness avg %.3f, fill avg %.3f"),
					Land.LandblockId, CellX, CellY, Level, Debug.Spots, Debug.Kept, Debug.Fill, Debug.Slope, Debug.Placed,
					Debug.Green / Debug.Spots, Debug.FillSum / Debug.Spots);
		};
		for (int32 Y = 0; Y < Dim; ++Y)
			for (int32 X = 0; X < Dim; ++X)
			{
				const float U = (X + Random.FRand()) / Dim, V = (Y + Random.FRand()) / Dim;
				const float FillRoll = Random.FRand(), Rank = Random.FRand(), Pick = Random.FRand();
				const float Yaw = Random.FRandRange(0.f, 360.f), Size = Random.FRandRange(.84f, 1.16f), Shade = Random.FRandRange(.90f, 1.07f);
				if (Rank >= Keep) continue;
				const double Px = WorldX + U * CellSize, Py = WorldY + V * CellSize;
				float StoneShrink = 1.f;
				for (const auto& Stone : Stones)
				{
					const double Distance = FVector2D::Distance(FVector2D(Px, Py), Stone.Center);
					const double Inner = Stone.Radius * 1.5 + .15, Outer = Stone.Radius * 2.5 + .35;
					if (Distance < Inner) { StoneShrink = 0.f; ++StoneCut; break; }
					if (Distance < Outer) StoneShrink = FMath::Min(StoneShrink, float(FMath::Lerp(.45, 1., (Distance - Inner) / (Outer - Inner))));
				}
				if (StoneShrink <= 0.f) continue;
				// Shade under a canopy: grass is sparser (down to 20%) and shorter toward the trunk, so litter and
				// fallen branches show. The roll reuses Rank, already below Keep here.
				for (const FVector3f& Canopy : Canopies)
				{
					const float LocalCX = CellX * CellSize + U * CellSize, LocalCY = CellY * CellSize + V * CellSize;
					const float Shadow = 1.f - FMath::SmoothStep(.3f, 1.f, FMath::Sqrt(FMath::Square(LocalCX - Canopy.X) +
						FMath::Square(LocalCY - Canopy.Y)) / Canopy.Z);
					if (Shadow <= 0.f) continue;
					if (Rank >= Keep * (1.f - .8f * Shadow)) { StoneShrink = 0.f; ++ShadeCut; break; }
					StoneShrink = FMath::Min(StoneShrink, 1.f - .45f * Shadow);
				}
				if (StoneShrink <= 0.f) continue;
				const FVector4f Coverage = GroundTile.SampleWeights(U, V);
				// Roads take coverage from every layer over a wide soft ramp (see
				// BladeCover in OutdoorGroundSurfaces.ush): measure grass against the
				// non-road ground and stop only at the visible ribbon.
				const float NotRoad = FMath::Clamp(Coverage.X + Coverage.Y + Coverage.Z + Coverage.W, 0.f, 1.f);
				const float RoadScale = (1.f - FMath::SmoothStep(.30f, .55f, 1.f - NotRoad)) / FMath::Max(NotRoad, .05f);
				const float Weight = RoadScale * (Coverage.X * GrassLayers.X + Coverage.Y * GrassLayers.Y + Coverage.Z * GrassLayers.Z + Coverage.W * GrassLayers.W);
				const float Barren = RoadScale * (Coverage.X * BarrenLayers.X + Coverage.Y * BarrenLayers.Y + Coverage.Z * BarrenLayers.Z + Coverage.W * BarrenLayers.W);
				const FLinearColor Ground = GroundTile.SampleColor(U, V);
				const float Greenness = (Ground.G - Ground.R) / (.03f + Ground.G + Ground.R);
				const float GrassPaint = FMath::SmoothStep(-.08f, .15f, Greenness);
				const float Growth = float(.52 + .23 * FMath::Sin(Px * .73 + FMath::Sin(Py * .54)) +
					.19 * FMath::Cos(Py * .58 - FMath::Sin(Px * .32)) + .06 * FMath::Sin((Px + Py) * 1.87));
				// Wide ramp so clumps thin out gradually where grass terrain blends into
				// other terrain, instead of stopping along the (cell-shaped) blend.
				const float GrassFill = FMath::SmoothStep(.10f, .85f, Weight) * FMath::Lerp(.80f, .98f, GrassPaint) *
					FMath::Lerp(.87f, 1.f, FMath::SmoothStep(.12f, .78f, Growth));
				// BarrenRock hills: dry tufts at about half the meadow's density, patchy with
				// the growth field. (Its paint is a uniform straw, greenness ~ -0.13, so
				// paint can't steer it.)
				// Hills grow in tussocks: dense clumps a couple of metres across with near
				// bare gaps between, in drier and greener patches about 15 m across. Even
				// density read as velvet ("peach fuzz") from a distance.
				const FVector2D HillAt(Px, Py);
				const float Tussock = FMath::SmoothStep(-.05f, .50f, FMath::PerlinNoise2D(HillAt * .42 + FVector2D(7.1, 3.3)) +
					.45f * FMath::PerlinNoise2D(HillAt * 1.30 + FVector2D(-2.7, 9.4)));
				const float HillPatch = FMath::SmoothStep(-.35f, .35f, FMath::PerlinNoise2D(HillAt * .065 + FVector2D(41., -17.)));
				const float Clumping = FMath::Lerp(FMath::Lerp(.55f, 1.f, FMath::SmoothStep(.25f, .80f, Growth)),
					FMath::Lerp(.05f, 1.35f, Tussock) * FMath::Lerp(.65f, 1.1f, HillPatch), ACEOutdoorTuning::HillClump());
				const float BarrenFill = ACEOutdoorTuning::HillFill() * FMath::SmoothStep(.05f, .9f, Barren) * Clumping;
				const float Fill = FMath::Max(GrassFill, BarrenFill);
				const bool bBarrenSpot = Barren > .5f && Weight < .1f;
				if (bBarrenSpot) { ++Debug.Spots; ++Debug.Kept; Debug.Green += Greenness; Debug.FillSum += BarrenFill; }
				// Where the dense meadow would leave a tuft out it still laid groundcover
				// over strong grass paint; the clumps carry that skirt, so keep them there.
				// Lush and thin stands (tens of metres across, with smaller pockets): meadow
				// clumps are densest and tallest in the lush ones, sparse and short in thin ones.
				const float Lush = MeadowLushness(Px, Py);
				const bool bRealistic = GrassStyle() == 2;
				const float Thicken = FMath::Lerp(1.f, FMath::Lerp(bRealistic ? .74f : .52f, 1.f, Lush), 1.f - FMath::Clamp(BarrenFill * 2.f, 0.f, 1.f));
				if (FillRoll >= Thicken * FMath::Max(Fill, .92f * FMath::SmoothStep(.54f, .89f, Weight))) continue;
				if (bBarrenSpot) ++Debug.Fill;
				// Share of this clump that is a hill tuft (shorter, drier).
				const float Dry = ACEOutdoorTuning::HillDry() * (GrassFill >= BarrenFill ? 0.f : FMath::Clamp(1.f - GrassFill / FMath::Max(BarrenFill, 1e-4f), 0.f, 1.f));
				const float LocalX = CellX * CellSize + U * CellSize, LocalY = CellY * CellSize + V * CellSize;
				float Elevation = 0.f;
				FVector Normal;
				if (!FACELandblockMeshBuilder::SampleHeightAc(Land, LocalX, LocalY, Elevation, &Normal) ||
					Normal.Z < .66 || FACELandblockMeshBuilder::GetWaterDepthAc(Land, LocalX, LocalY) > .11f) continue;
				Normal.X *= -1.;
				const FVector2D Location(Px, Py);
				if (bBarrenSpot) ++Debug.Slope;
				const float Stand = FMath::SmoothStep(-.20f, .38f, FMath::PerlinNoise2D(Location * .19 + FVector2D(19., -8.)) +
					.31f * FMath::PerlinNoise2D(Location * .71));
				// Far cells (level 2) use one short and one tall variant: the pairs look alike
				// at that range, and half the parts halves the components the 400 m ring adds.
				int32 Variant = (Dry < .5f && Pick < Stand * .78f ? 2 : 0) + (Level < 2 && FMath::Frac(Pick * 13.7f) < .5f ? 1 : 0);
				// Species clumps, in regions a few hundred metres across so the mix changes
				// as you travel: clover and flowers in lush ground, seed heads in thin dry
				// ground, broad-leaf weeds anywhere. Near and mid cells only (tiny far away).
				if (Level < 2 && Dry < .5f)
				{
					auto Region = [&Location](double Freq, const FVector2D& Offset)
					{
						return FMath::SmoothStep(-.15f, .45f, FMath::PerlinNoise2D(Location * Freq + Offset));
					};
					const float CloverShare = (.03f + .20f * Region(.0045, FVector2D(3.1, 7.7))) * FMath::Lerp(.4f, 1.3f, Lush);
					const float SeedShare = (.02f + .22f * Region(.0038, FVector2D(-9.4, 2.2))) * FMath::Lerp(1.4f, .3f, Lush);
					const float WeedShare = .025f + .09f * Region(.0052, FVector2D(15.8, -6.3));
					const float Roll = FMath::Frac(Pick * 71.3f + Shade * 5.1f);
					if (Roll < CloverShare) Variant = SpeciesVariant;
					else if (Roll < CloverShare + SeedShare) Variant = SpeciesVariant + 1;
					else if (Roll < CloverShare + SeedShare + WeedShare) Variant = SpeciesVariant + 2;
				}
				const FQuat Tilt = FQuat::FindBetweenNormals(FVector::UpVector, FMath::Lerp(FVector::UpVector, Normal, .7).GetSafeNormal());
				const FVector Root(-LocalX * Scale, LocalY * Scale, (Elevation - .01f) * Scale);
				const float Scaled = Size * FMath::Lerp(.86f, 1.10f, FMath::Clamp(Growth, 0.f, 1.f)) * FMath::Lerp(1.f, .80f, Dry) *
					FMath::Lerp(.80f, 1.24f, Lush) *
					FMath::Lerp(1.f, FMath::Lerp(.80f, 1.20f, Tussock), Dry * ACEOutdoorTuning::HillClump()) * StoneShrink;
				// Realistic clumps spread 15% wider so less bare ground shows between them.
				const float Spread = bRealistic ? 1.15f : 1.f;
				Out.Transforms[Variant].Emplace(Tilt * FQuat(FVector::UpVector, FMath::DegreesToRadians(Yaw)), Root, FVector(Scaled * Spread, Scaled * Spread, Scaled));
				if (bBarrenSpot) ++Debug.Placed;
				// Colour: the same lush/dry patches and terrain paint the per-cell blades use.
				const FVector2f Patches = MeadowPatches(Px, Py);
				const FLinearColor Patch = ApplyMeadowPatches(FLinearColor::White, Patches);
				const float Moisture = FMath::SmoothStep(-.36f, .36f, FMath::PerlinNoise2D(Location * .21));
				FLinearColor Tint = Patch * Shade;
				for (int32 Channel = 0; Channel < 3; ++Channel)
				{
					const float Ratio = FMath::Clamp(Ground.Component(Channel) / FMath::Max(ClumpGround.Component(Channel), .02f), .55f, 1.6f);
					Tint.Component(Channel) *= FMath::Lerp(1.f, Ratio, .24f);
				}
				Tint.G *= FMath::Lerp(.95f, 1.05f, Moisture);
				// Thin stands are paler and drier, lush stands a deeper green.
				Tint *= FMath::Lerp(FLinearColor(1.08f, 1.03f, .84f), FLinearColor(.90f, 1.f, .92f), Lush);
				// Hill tufts: towards the straw of the BarrenRock paint.
				// By the hill share, not HillDry (at most .4): pure hill tufts are olive straw.
				const float HillShare = FMath::Clamp(Dry / FMath::Max(ACEOutdoorTuning::HillDry(), .05f), 0.f, 1.f);
				// The tint multiplies a saturated green card, so straw needs red and blue lifted
				// well past 1. Each tuft is a different mix of green and cured straw.
				const float Cured = FMath::Lerp(.30f, .90f, FMath::Frac(Pick * 7.31f));
				Tint *= FMath::Lerp(FLinearColor::White, FLinearColor(2.05f, .94f, 1.45f), Cured * HillShare);
				// Hill patches: darker olive where greener, paler straw where drier.
				Tint *= FMath::Lerp(FLinearColor::White, FMath::Lerp(FLinearColor(.80f, .92f, .74f), FLinearColor(1.10f, 1.f, .82f), HillPatch),
					Dry * ACEOutdoorTuning::HillClump());
				Tint *= DebugTint;
				// Step 1 of the grass review: the roots take the terrain's own colour
				// (with the same lush/dry patches) and the blades are lit with the
				// ground's normal, so the grass and the ground read as one surface.
				const FLinearColor RootGround = Ground * Patch * DebugTint;
				const FVector Up = Normal.GetSafeNormal();
				Out.CustomData[Variant].Append({Tint.R, Tint.G, Tint.B, .002f + .996f * Rank,
					RootGround.R, RootGround.G, RootGround.B, float(Up.X), float(Up.Y), float(Up.Z)});
			}
	}
}

void UACEOutdoorVegetationComponent::FInstancedCell::Destroy()
{
	for (const auto& Part : Parts)
		if (UInstancedStaticMeshComponent* Component = Part.Get()) Component->DestroyComponent();
	Parts.Reset();
	Level = -1;
}

void UACEOutdoorVegetationComponent::ClearInstancedGrass()
{
	for (auto& Pair : InstancedCells) Pair.Value.Destroy();
	InstancedCells.Reset();
}

namespace
{
	/**
	 * A finished worker placement waiting for its game-thread components. Each
	 * clump list is one ISM (register + GPU scene upload, ~0.2 ms); a cell has up
	 * to four. They are created within a small per-frame budget, nearest cell
	 * first, and the old cell stays drawn until all of its replacement exists.
	 */
	struct FInstancedAdopt
	{
		TWeakObjectPtr<UACEOutdoorVegetationComponent> Detail;
		TSharedPtr<FInstancedBuild> Build;
		int32 Key = 0;
		int32 Level = 0;
		int32 NextVariant = 0;
		TArray<TWeakObjectPtr<UInstancedStaticMeshComponent>, TInlineAllocator<ClumpVariants>> Built;
	};
	TArray<FInstancedAdopt> InstancedAdopts;
	constexpr double InstancedAdoptBudgetSeconds = .001;
	struct FInstancedStats
	{
		int32 Cells = 0, Parts = 0, Clumps = 0, Discarded = 0, MaxQueued = 0;
		double Seconds = 0., MaxSeconds = 0., NextReport = 0.;
		double Worker = 0., MaxWorker = 0., Latency = 0., MaxLatency = 0.;
		/** Updates that wanted cells, and how many of those found every build slot busy. */
		int32 Updates = 0, SlotsFull = 0, MaxWanted = 0;
		/** Visible pop-in: cells first drawn well inside the grass distance, and denser
		 *  levels that arrived after the viewer was already inside their edge. */
		int32 PopIn = 0, LateUpgrades = 0;
	} InstancedStats;

	void DiscardInstancedAdopt(FInstancedAdopt& Adopt)
	{
		for (const auto& Part : Adopt.Built)
			if (UInstancedStaticMeshComponent* Component = Part.Get()) Component->DestroyComponent();
		Adopt.Built.Reset();
		if (auto* Detail = Adopt.Detail.Get()) Detail->ForgetInstancedBuild(Adopt.Key, Adopt.Level);
		--InstancedBuildsInFlight;
		++InstancedStats.Discarded;
	}

	bool DrainInstancedAdopts(float DeltaTime)
	{
		const double Now = FPlatformTime::Seconds();
		if (Now >= InstancedStats.NextReport)
		{
			if (InstancedStats.Parts > 0)
			{
				UE_LOG(LogTemp, Display, TEXT("ACE instanced grass: %d cells, %d parts (%d clumps) adopted, avg %.2f ms max %.2f ms per part, %d discarded, queue max %d"),
					InstancedStats.Cells, InstancedStats.Parts, InstancedStats.Clumps, 1000. * InstancedStats.Seconds / InstancedStats.Parts,
					1000. * InstancedStats.MaxSeconds, InstancedStats.Discarded, InstancedStats.MaxQueued);
				const int32 Cells = FMath::Max(1, InstancedStats.Cells);
				UE_LOG(LogTemp, Display, TEXT("ACE instanced grass build: %d slots, worker avg %.1f ms max %.1f ms per cell, request-to-drawn avg %.2f s max %.2f s, slots full %d/%d updates (wanted max %d), pop-in %d, late upgrades %d"),
					ACEOutdoorTuning::BuildSlots(), 1000. * InstancedStats.Worker / Cells, 1000. * InstancedStats.MaxWorker,
					InstancedStats.Latency / Cells, InstancedStats.MaxLatency, InstancedStats.SlotsFull, InstancedStats.Updates,
					InstancedStats.MaxWanted, InstancedStats.PopIn, InstancedStats.LateUpgrades);
			}
			InstancedStats = {};
			InstancedStats.NextReport = Now + 15.;
		}
		if (InstancedAdopts.IsEmpty()) return true;
		TRACE_CPUPROFILER_EVENT_SCOPE(ACE_DrainInstancedAdopts);
		InstancedStats.MaxQueued = FMath::Max(InstancedStats.MaxQueued, InstancedAdopts.Num());
		// A slow frame still makes progress, one list at a time.
		const double Budget = DeltaTime > 1.f / 32.f ? 0. : InstancedAdoptBudgetSeconds;
		while (!InstancedAdopts.IsEmpty())
		{
			int32 Best = INDEX_NONE;
			double BestScore = TNumericLimits<double>::Max(), BestDistance = TNumericLimits<double>::Max();
			for (int32 Index = InstancedAdopts.Num() - 1; Index >= 0; --Index)
			{
				FInstancedAdopt& Adopt = InstancedAdopts[Index];
				auto* Detail = Adopt.Detail.Get();
				auto* Owner = Detail ? Cast<AACELandblockActor>(Detail->GetOwner()) : nullptr;
				const double Distance = Owner && Owner->WorldScale > 0.f ?
					BoundsDistanceSquared(ViewInBlock(*Owner, GrassViewMotion.Position * Owner->WorldScale),
						Adopt.Key / CellDim, Adopt.Key % CellDim, CellSize) : TNumericLimits<double>::Max();
				if (!Detail || !Detail->WantsInstancedBuild(Adopt.Key, Adopt.Level) ||
					Distance > FMath::Square(ACEOutdoorTuning::FarReleaseDistance()))
				{
					DiscardInstancedAdopt(Adopt);
					if (Best == InstancedAdopts.Num() - 1) Best = Index;
					InstancedAdopts.RemoveAtSwap(Index);
					continue;
				}
				// Finish a cell already partly built before starting the next one.
				const double Score = Distance - (Adopt.Built.IsEmpty() ? 0. : 1.e12);
				if (Score < BestScore)
				{
					BestScore = Score;
					BestDistance = Distance;
					Best = Index;
				}
			}
			if (Best == INDEX_NONE) break;
			FInstancedAdopt& Adopt = InstancedAdopts[Best];
			FInstancedBuild& Build = *Adopt.Build;
			while (Adopt.NextVariant < ClumpVariants && Build.Transforms[Adopt.NextVariant].IsEmpty()) ++Adopt.NextVariant;
			if (Adopt.NextVariant < ClumpVariants)
			{
				const double Start = FPlatformTime::Seconds();
				const int32 Variant = Adopt.NextVariant++;
				InstancedStats.Clumps += Build.Transforms[Variant].Num();
				if (UInstancedStaticMeshComponent* Part = Adopt.Detail->CreateInstancedPart(Variant,
					Build.Transforms[Variant], Build.CustomData[Variant])) Adopt.Built.Add(Part);
				Build.Transforms[Variant].Empty();
				const double Elapsed = FPlatformTime::Seconds() - Start;
				++InstancedStats.Parts;
				InstancedStats.Seconds += Elapsed;
				InstancedStats.MaxSeconds = FMath::Max(InstancedStats.MaxSeconds, Elapsed);
			}
			while (Adopt.NextVariant < ClumpVariants && Build.Transforms[Adopt.NextVariant].IsEmpty()) ++Adopt.NextVariant;
			if (Adopt.NextVariant >= ClumpVariants)
			{
				const int32 Previous = Adopt.Detail->AdoptInstancedCell(Adopt.Key, Adopt.Level, Adopt.Built);
				--InstancedBuildsInFlight;
				++InstancedStats.Cells;
				const double Waited = FPlatformTime::Seconds() - Build.Requested;
				InstancedStats.Worker += Build.WorkerSeconds;
				InstancedStats.MaxWorker = FMath::Max(InstancedStats.MaxWorker, Build.WorkerSeconds);
				InstancedStats.Latency += Waited;
				InstancedStats.MaxLatency = FMath::Max(InstancedStats.MaxLatency, Waited);
				if (BestDistance < 1.e11)
				{
					const double Distance = FMath::Sqrt(BestDistance);
					if (Previous < 0 && Distance < .8 * ACEOutdoorTuning::FarDistance()) ++InstancedStats.PopIn;
					if (Previous > Adopt.Level && Distance < InstancedLevelEdge(Adopt.Level)) ++InstancedStats.LateUpgrades;
				}
				InstancedAdopts.RemoveAtSwap(Best);
			}
			if (FPlatformTime::Seconds() - Now >= Budget) break;
		}
		return true;
	}

	void QueueInstancedAdopt(FInstancedAdopt&& Adopt)
	{
		static const FTSTicker::FDelegateHandle Drain =
			FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateStatic(&DrainInstancedAdopts));
		InstancedAdopts.Add(MoveTemp(Adopt));
	}
}

void UACEOutdoorVegetationComponent::UpdateInstancedGrass(const FVector& ViewerWorld)
{
	auto* Block = Cast<AACELandblockActor>(GetOwner());
	auto* DatSubsystem = Dat.Get();
	if (!Block || !DatSubsystem || Block->WorldScale <= 0.f) return;
	const double Now = FPlatformTime::Seconds();
	if (Now < NextInstancedUpdate) return;
	TRACE_CPUPROFILER_EVENT_SCOPE(ACE_VegUpdateInstanced);
	NextInstancedUpdate = Now + .15;
	if (const bool bVisible = CVarGrassVisible.GetValueOnGameThread() != 0; bVisible != bInstancedVisible)
	{
		bInstancedVisible = bVisible;
		for (auto& Pair : InstancedCells)
			for (const auto& Part : Pair.Value.Parts)
				if (UInstancedStaticMeshComponent* Component = Part.Get()) Component->SetVisibility(bVisible);
	}
	// Grass detail Off (ace.Grass.Quality 0) drops the clumps and builds none; Visible 0 alone only hides them (tests).
	static const IConsoleVariable* QualityCVar = IConsoleManager::Get().FindConsoleVariable(TEXT("ace.Grass.Quality"));
	if (QualityCVar && QualityCVar->GetInt() == 0)
	{
		for (auto It = InstancedCells.CreateIterator(); It; ++It)
			if (It.Value().Building < 0) { It.Value().Destroy(); It.RemoveCurrent(); }
		return;
	}
	const FVector View = ViewInBlock(*Block, ViewerWorld);
	const double Release = ACEOutdoorTuning::FarReleaseDistance();
	const double Load = ACEOutdoorTuning::FarDistance();
	if (BoundsDistanceSquared(View, 0, 0, BlockSize) > FMath::Square(Load))
	{
		for (auto It = InstancedCells.CreateIterator(); It; ++It)
			if (It.Value().Building < 0)
			{
				It.Value().Destroy();
				It.RemoveCurrent();
			}
		return;
	}
	const auto* Land = DatSubsystem->FindLandblockMesh(Block->LandblockId);
	if (!Land || !Land->bHasHeights || !Land->bHasTerrain) return;
	if (CVarGrassDebugCells.GetValueOnGameThread() != 0 && !bLoggedDebugCells)
	{
		// One line per cell row (Y): each cell's corner terrain types (hex), '*' = has a grass corner.
		bLoggedDebugCells = true;
		for (int32 Y = CellDim - 1; Y >= 0; --Y)
		{
			FString Row;
			for (int32 X = 0; X < CellDim; ++X)
				Row += FString::Printf(TEXT(" %c%02X%02X%02X%02X"), HasGrassCorners(*Land, X, Y) ? TEXT('*') : HasClumpCorners(*Land, X, Y) ? TEXT('+') : TEXT('.'),
					TerrainType(TerrainCorner(*Land, X, Y)), TerrainType(TerrainCorner(*Land, X + 1, Y)),
					TerrainType(TerrainCorner(*Land, X + 1, Y + 1)), TerrainType(TerrainCorner(*Land, X, Y + 1)));
			UE_LOG(LogTemp, Display, TEXT("ACE grass cells %08X y=%d:%s"), Block->LandblockId, Y, *Row);
		}
	}
	struct FWant
	{
		int32 Key;
		int32 Level;
		double Distance;
	};
	TArray<FWant, TInlineAllocator<64>> Wanted;
	// Pick each cell's level from the nearer of the viewer and where it is heading,
	// less a margin, so the denser level is built before the viewer gets there (a
	// jump or run otherwise landed on cells still filling in). The material thins
	// clumps by distance, so a denser level built early looks the same until needed.
	constexpr double LevelLeadMargin = 10.;
	const FVector LevelLead = (GrassViewMotion.Velocity * LookAheadSeconds).GetClampedToMaxSize2D(LookAheadMaxMeters);
	const FVector LevelAhead = ViewInBlock(*Block, ViewerWorld + LevelLead * Block->WorldScale);
	for (int32 X = 0; X < CellDim; ++X)
		for (int32 Y = 0; Y < CellDim; ++Y)
		{
			const int32 Key = X * CellDim + Y;
			const double Distance = FMath::Sqrt(BoundsDistanceSquared(View, X, Y, CellSize));
			FInstancedCell* Cell = InstancedCells.Find(Key);
			if (Distance > (Cell ? Release : Load) || !HasClumpCorners(*Land, X, Y))
			{
				if (Cell && Cell->Building < 0)
				{
					Cell->Destroy();
					InstancedCells.Remove(Key);
				}
				continue;
			}
			// Hysteresis of 6 m on the thinning levels.
			const double Lead = FMath::Min(Distance, FMath::Sqrt(BoundsDistanceSquared(LevelAhead, X, Y, CellSize))) - LevelLeadMargin;
			const int32 Current = Cell ? Cell->Level : -1;
			int32 Level = Lead < InstancedLevelEdge(0) ? 0 : Lead < InstancedLevelEdge(1) ? 1 : 2;
			if (Current >= 0 && Current < 2 && Level > Current && Lead < InstancedLevelEdge(Current) + 6.) Level = Current;
			if (Cell && (Cell->Level == Level || Cell->Building >= 0)) continue;
			Wanted.Add({Key, Level, Lead});
		}
	if (Wanted.IsEmpty()) return;
	++InstancedStats.Updates;
	InstancedStats.MaxWanted = FMath::Max(InstancedStats.MaxWanted, Wanted.Num());
	if (InstancedBuildsInFlight >= ACEOutdoorTuning::BuildSlots())
	{
		++InstancedStats.SlotsFull;
		return;
	}
	Wanted.Sort([](const FWant& A, const FWant& B) { return A.Distance < B.Distance; });
	ACEOutdoorVegetation::FGroundSampler Sampler = [&]
	{
		TRACE_CPUPROFILER_EVENT_SCOPE(ACE_VegGroundSampler);
		return ACEOutdoorVegetation::FGroundSampler(*DatSubsystem, *Land);
	}();
	if (!bCanopiesReady)
	{
		TRACE_CPUPROFILER_EVENT_SCOPE(ACE_VegCanopies);
		bCanopiesReady = true;
		TArray<FACEDatRegionSceneryItem> Trees;
		DatSubsystem->CollectRegionScenery(Block->LandblockId, Block->WorldScale, Trees);
		if (const auto Info = DatSubsystem->GetLandblockInfo(Block->LandblockId))
			for (const auto& Stab : Info->Objects)
				Trees.Add({Stab.Id, FVector(Stab.Origin), FQuat::Identity, 1.f});
		for (const auto& Tree : Trees)
			if (ShedsBranches(Tree.SetupId))
				Canopies.Emplace(float(Tree.OriginAc.X), float(Tree.OriginAc.Y), CanopyRadius(Tree.SetupId, Tree.Scale));
		UE_LOG(LogTemp, Verbose, TEXT("ACE canopies %08X: %d of %d scenery"), Block->LandblockId, Canopies.Num(), Trees.Num());
	}
	for (const FWant& Want : Wanted)
	{
		if (InstancedBuildsInFlight >= ACEOutdoorTuning::BuildSlots()) break;
		const int32 X = Want.Key / CellDim, Y = Want.Key % CellDim;
		TRACE_CPUPROFILER_EVENT_SCOPE(ACE_VegInstancedDispatch);
		const auto* GroundTile = Sampler.GetTile(X, Y);
		if (!GroundTile) continue;
		FACEBuiltLandblockMesh Heightfield;
		Heightfield.LandblockId = Land->LandblockId;
		Heightfield.bHasHeights = Land->bHasHeights;
		Heightfield.bHasTerrain = Land->bHasTerrain;
		Heightfield.bHasCellWater = Land->bHasCellWater;
		Heightfield.BlockWaterType = Land->BlockWaterType;
		FMemory::Memcpy(Heightfield.HeightsAc, Land->HeightsAc, sizeof(Heightfield.HeightsAc));
		FMemory::Memcpy(Heightfield.Terrain, Land->Terrain, sizeof(Heightfield.Terrain));
		FMemory::Memcpy(Heightfield.CellWaterType, Land->CellWaterType, sizeof(Heightfield.CellWaterType));
		InstancedCells.FindOrAdd(Want.Key).Building = Want.Level;
		++InstancedBuildsInFlight;
		const double Scale = Block->WorldScale;
		TArray<FVector3f> CellCanopies;
		for (const FVector3f& Canopy : Canopies)
		{
			const float Reach = Canopy.Z;
			if (Canopy.X > (X + 1) * CellSize + Reach || Canopy.X < X * CellSize - Reach ||
				Canopy.Y > (Y + 1) * CellSize + Reach || Canopy.Y < Y * CellSize - Reach) continue;
			CellCanopies.Add(Canopy);
		}
		const TWeakObjectPtr<UACEOutdoorVegetationComponent> WeakThis(this);
		AsyncTask(ENamedThreads::AnyBackgroundThreadNormalTask,
			[WeakThis, Heightfield = MoveTemp(Heightfield), Ground = SnapshotGroundTile(*GroundTile), Key = Want.Key, Level = Want.Level, X, Y, Scale, Requested = Now,
				CellCanopies = MoveTemp(CellCanopies)]
			{
				TSharedRef<FInstancedBuild> Build = MakeShared<FInstancedBuild>();
				Build->Requested = Requested;
				const double Start = FPlatformTime::Seconds();
				PlaceGrassClumps(*Build, Heightfield, Ground, X, Y, Scale, Level, CellCanopies);
				Build->WorkerSeconds = FPlatformTime::Seconds() - Start;
				AsyncTask(ENamedThreads::GameThread, [WeakThis, Build, Key, Level]
				{
					QueueInstancedAdopt({WeakThis, Build, Key, Level});
				});
			});
	}
}

bool UACEOutdoorVegetationComponent::WantsInstancedBuild(int32 Key, int32 Level) const
{
	const FInstancedCell* Cell = InstancedCells.Find(Key);
	return Cell && Cell->Building == Level && Cast<AACELandblockActor>(GetOwner()) && ACEOutdoorTuning::InstancedGrass();
}

void UACEOutdoorVegetationComponent::ForgetInstancedBuild(int32 Key, int32 Level)
{
	if (FInstancedCell* Cell = InstancedCells.Find(Key); Cell && Cell->Building == Level) Cell->Building = -1;
}

UInstancedStaticMeshComponent* UACEOutdoorVegetationComponent::CreateInstancedPart(int32 Variant, TArray<FTransform>& Transforms, TArray<float>& CustomData)
{
	TRACE_CPUPROFILER_EVENT_SCOPE(ACE_CreateInstancedPart);
	auto* Block = Cast<AACELandblockActor>(GetOwner());
	UStaticMesh* Clump = Block ? GetGrassClump(Variant, Block->WorldScale) : nullptr;
	if (!Clump || Transforms.IsEmpty()) return nullptr;
	UMaterialInterface* Material = GetCoverMaterial(true);
	if (auto* Footprints = GetWorld()->GetSubsystem<UACEMeadowFootprints>()) Material = Footprints->GetMaterial(Material);
	// A plain ISM picks one detail level for the whole 24 m cell, so whole cells
	// switched blades at once (seen as patches when jumping). HISM picks per cluster.
	const bool bHierarchical = CVarGrassHierarchical.GetValueOnGameThread() != 0;
	UInstancedStaticMeshComponent* Component = bHierarchical ?
		NewObject<UHierarchicalInstancedStaticMeshComponent>(Block, NAME_None, RF_Transient) :
		NewObject<UInstancedStaticMeshComponent>(Block, NAME_None, RF_Transient);
	Component->ComponentTags.Add(VegetationTag);
	Component->SetupAttachment(Block->GetRootComponent());
	Component->SetStaticMesh(Clump);
	Component->SetMaterial(0, Material);
	Component->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Component->SetGenerateOverlapEvents(false);
	Component->SetCanEverAffectNavigation(false);
	Component->SetCastShadow(false);
	Component->bAffectDistanceFieldLighting = false;
	Component->SetCullDistances(0, int32(ACEOutdoorTuning::FarReleaseDistance() * Block->WorldScale));
	// Skip occlusion culling: a fast camera move (a jump) left last frame's depth
	// hiding clumps that had just come into view, so they blinked in a frame late.
	Component->bTreatAsBackgroundForOcclusion = true;
	Component->SetVisibility(CVarGrassVisible.GetValueOnGameThread() != 0);
	Component->SetNumCustomDataFloats(InstancedCustomFloats);
	Component->AddInstances(Transforms, false, false, false);
	// Not registered yet: hand over the custom data in one go.
	if (Component->PerInstanceSMCustomData.Num() == CustomData.Num())
		Component->PerInstanceSMCustomData = MoveTemp(CustomData);
	else
		for (int32 Index = 0; Index < Transforms.Num(); ++Index)
			Component->SetCustomData(Index, MakeArrayView(CustomData.GetData() + Index * InstancedCustomFloats, InstancedCustomFloats), false);
	{
		TRACE_CPUPROFILER_EVENT_SCOPE(ACE_RegisterInstancedPart);
		Component->RegisterComponent();
		if (bHierarchical) static_cast<UHierarchicalInstancedStaticMeshComponent*>(Component)->BuildTreeIfOutdated(true, false);
	}
	return Component;
}

int32 UACEOutdoorVegetationComponent::AdoptInstancedCell(int32 Key, int32 Level, TArrayView<const TWeakObjectPtr<UInstancedStaticMeshComponent>> Parts)
{
	FInstancedCell* Cell = InstancedCells.Find(Key);
	if (!Cell || Cell->Building != Level)
	{
		for (const auto& Part : Parts)
			if (UInstancedStaticMeshComponent* Component = Part.Get()) Component->DestroyComponent();
		return -1;
	}
	const int32 Previous = Cell->Parts.IsEmpty() ? -1 : Cell->Level;
	Cell->Destroy();
	Cell->Building = -1;
	Cell->Level = Level;
	for (const auto& Part : Parts)
		if (Part.IsValid()) Cell->Parts.Add(Part);
	return Previous;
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

void ACEOutdoorVegetation::Clear(AACELandblockActor& Block, bool bKeepInstanced)
{
	if (!ACEOutdoorStudy::IsGroundStudy() && !ACEOutdoorStudy::IsTreeRefinement() &&
		ACERuntimeOptions::ActiveLegionsGrassDirectory().IsEmpty()) return;
	if (auto* Detail = Block.FindComponentByClass<UACEOutdoorVegetationComponent>())
	{
		if (bKeepInstanced) Detail->ResetStreamedCells();
		else Detail->DestroyComponent();
	}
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
	if (!Profile && !bBroadleaf) return;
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
