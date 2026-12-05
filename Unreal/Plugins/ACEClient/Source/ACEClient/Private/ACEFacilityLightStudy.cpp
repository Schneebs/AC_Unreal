#include "ACEEnvCellActor.h"
#include "ACEFacilityFurniture.h"
#include "ACEFacilityMaterialPilot.h"
#include "ACEFacilityTorch.h"
#include "ACERegionSceneryActor.h"
#include "Dat/ACEDatTextureResolver.h"
#include "Engine/Texture2D.h"
#include "ACEEffectLightSubsystem.h"
#include "Engine/World.h"
#include "ACERuntimeOptions.h"
#include "ACEDatSubsystem.h"
#include "Dat/ACEDatCursor.h"
#include "Dat/ACEEnvCellMeshBuilder.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/PointLightComponent.h"
#include "Engine/GameInstance.h"
#include "Engine/StaticMesh.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "ProceduralMeshComponent.h"

static TArray<FVector> GetFixturePositions(const UACEDatSubsystem& Dat, const FACEBuiltEnvCellMesh& Cell, float WorldScale,
	bool (*IsFixture)(uint32))
{
	// Existing streamed tile caches retain light positions but not their source setup IDs.
	// Resolve the authored lights only in rooms containing one of these fixtures.
	TArray<FVector> Result;
	TMap<uint32, FACEDatSetupModel> Models;
	for (const auto& Stab : Cell.StaticObjects)
	{
		if (!IsFixture(Stab.Id)) continue;
		const FACEDatSetupModel* Model = Models.Find(Stab.Id);
		if (!Model)
		{
			FACEDatSetupModel Unpacked;
			TArray<uint8> Data;
			if (!Dat.GetPortalDat() || !Dat.GetPortalDat()->ReadFile(Stab.Id, Data)) continue;
			FACEDatCursor Cursor(Data);
			if (!ACEDatUnpack::UnpackSetupModel(Cursor, Unpacked)) continue;
			Model = &Models.Add(Stab.Id, MoveTemp(Unpacked));
		}
		const FTransform Mount(FQuat(Stab.Orientation), FVector(Stab.Origin));
		for (const auto& Light : Model->Lights)
			if (Light.Value.Intensity > 0 && Light.Value.Falloff > 0)
				Result.Add(FACEPosition::AceVectorToUnreal(Mount.TransformPosition(FVector(Light.Value.Origin)), WorldScale));
	}
	return Result;
}

TArray<FVector> ACEFacilityTorch::GetFlamePositions(const UACEDatSubsystem& Dat, const FACEBuiltEnvCellMesh& Cell, float WorldScale)
{
	return GetFixturePositions(Dat, Cell, WorldScale, &IsTorch);
}

TArray<FVector> ACEFacilityLantern::GetLightPositions(const UACEDatSubsystem& Dat, const FACEBuiltEnvCellMesh& Cell, float WorldScale)
{
	return GetFixturePositions(Dat, Cell, WorldScale, &IsLantern);
}

struct FFacilityLanternRounding
{
	TWeakObjectPtr<UProceduralMeshComponent> Mesh;
	int32 Slot = INDEX_NONE;
	FProcMeshSection Original;
	FProcMeshSection Rounded;
	bool bApplied = false;
	bool bRim = false;
};

struct FFacilityRimFillet
{
	FVector Corner;
	FVector Inward;
	FVector CircleCenter;
	double Radius;
	double TangentDepth;
};

static TArray<FFacilityRimFillet> FindLanternRimFillets(const FProcMeshSection& Section, float WorldScale)
{
	TArray<FVector> Outline;
	const double Top = Section.SectionLocalBox.Max.Z;
	for (const auto& Vertex : Section.ProcVertexBuffer)
		if (FMath::IsNearlyEqual(Vertex.Position.Z, Top, .001 * WorldScale))
			Outline.AddUnique(FVector(Vertex.Position.X, Vertex.Position.Y, Top));
	TArray<FFacilityRimFillet> Fillets;
	if (Outline.Num() < 3) return Fillets;
	FVector Center = FVector::ZeroVector;
	for (const FVector& Corner : Outline) Center += Corner;
	Center /= Outline.Num();
	Outline.Sort([Center](const FVector& A, const FVector& B)
	{
		return FMath::Atan2(A.Y - Center.Y, A.X - Center.X) < FMath::Atan2(B.Y - Center.Y, B.X - Center.X);
	});
	for (int32 Index = 0; Index < Outline.Num(); ++Index)
	{
		const FVector Corner = Outline[Index];
		const FVector Previous = Outline[(Index + Outline.Num() - 1) % Outline.Num()] - Corner;
		const FVector Next = Outline[(Index + 1) % Outline.Num()] - Corner;
		const FVector A = Previous.GetSafeNormal(), B = Next.GetSafeNormal();
		const double SinHalf = FMath::Sqrt(FMath::Clamp(.5 * (1. - FVector::DotProduct(A, B)), 0., 1.));
		const FVector Inward = (A + B).GetSafeNormal();
		if (SinHalf < .1 || Inward.IsNearlyZero()) continue;
		// Limit the tangent point along each straight side rather than capping
		// the radius by edge length. Shallow corners need a larger radius.
		const double CosHalf = FMath::Sqrt(1. - SinHalf * SinHalf);
		const double TangentLength = .44 * FMath::Min(Previous.Size(), Next.Size());
		const double Radius = FMath::Min(.46 * WorldScale, TangentLength * SinHalf / FMath::Max(CosHalf, .01));
		const double CenterDepth = Radius / SinHalf;
		Fillets.Add({Corner, Inward, Corner + Inward * CenterDepth, Radius, CenterDepth * (1. - SinHalf * SinHalf)});
	}
	return Fillets;
}

static FProcMeshSection RoundLanternSection(const FProcMeshSection& Original, float WorldScale, bool bRim)
{
	FProcMeshSection Rounded;
	constexpr int32 RimSteps = 32;
	const int32 Steps = bRim ? RimSteps : 16;
	const auto Fillets = bRim ? FindLanternRimFillets(Original, WorldScale) : TArray<FFacilityRimFillet>();
	const double RimZ = Original.SectionLocalBox.Max.Z;
	const double Height = Original.SectionLocalBox.GetSize().Z;
	const FVector Center = Original.SectionLocalBox.GetCenter();
	// Associate the authored lower ring with the nearest points of the rim.
	// Adjacent triangles use the same ring motion even across UV seams.
	TArray<FVector> ToRim;
	ToRim.Init(FVector::ZeroVector, Original.ProcVertexBuffer.Num());
	for (int32 Index = 0; !bRim && Index < Original.ProcVertexBuffer.Num(); ++Index)
	{
		const FVector Bottom = Original.ProcVertexBuffer[Index].Position;
		if (Bottom.Z > RimZ - Height * .9) continue;
		double Distance = TNumericLimits<double>::Max();
		for (const auto& Candidate : Original.ProcVertexBuffer)
		{
			if (!FMath::IsNearlyEqual(Candidate.Position.Z, RimZ, .001 * WorldScale)) continue;
			const FVector Delta(Candidate.Position.X - Bottom.X, Candidate.Position.Y - Bottom.Y, 0.);
			if (Delta.SizeSquared() >= Distance) continue;
			Distance = Delta.SizeSquared();
			ToRim[Index] = Delta;
		}
	}
	Rounded.ProcVertexBuffer.Reserve(Original.ProcIndexBuffer.Num() / 3 * (Steps + 1) * (Steps + 2) / 2);
	Rounded.ProcIndexBuffer.Reserve(Original.ProcIndexBuffer.Num() * Steps * Steps);
	for (int32 Index = 0; Index + 2 < Original.ProcIndexBuffer.Num(); Index += 3)
	{
		const uint32 Ia = Original.ProcIndexBuffer[Index], Ib = Original.ProcIndexBuffer[Index + 1], Ic = Original.ProcIndexBuffer[Index + 2];
		const auto& A = Original.ProcVertexBuffer[Ia];
		const auto& B = Original.ProcVertexBuffer[Ib];
		const auto& C = Original.ProcVertexBuffer[Ic];
		uint32 Grid[RimSteps + 1][RimSteps + 1];
		for (int32 Row = 0; Row <= Steps; ++Row) for (int32 Column = 0; Column <= Steps - Row; ++Column)
		{
			const double V = double(Row) / Steps, W = double(Column) / Steps, U = 1. - V - W;
			const FVector Flat = U * A.Position + V * B.Position + W * C.Position;
			const auto ProjectToPlane = [&](const FProcMeshVertex& Vertex)
			{
				return Vertex.Normal * FVector::DotProduct(Flat - Vertex.Position, Vertex.Normal);
			};
			// An elliptical profile leaves the rim vertically and rolls into the base.
			const double Depth = FMath::Clamp((RimZ - Flat.Z) / Height, 0., 1.);
			const double Profile = 1. - FMath::Sqrt(FMath::Max(0., 1. - Depth * Depth));
			const FVector ProfileOffset = (U * ToRim[Ia] + V * ToRim[Ib] + W * ToRim[Ic]) *
				((Depth - Profile) / FMath::Max(Depth, .001));
			const FVector Offset = -.45 * Depth * (U * ProjectToPlane(A) + V * ProjectToPlane(B) + W * ProjectToPlane(C));
			const FVector BaseInset = FVector(Center.X - Flat.X, Center.Y - Flat.Y, 0.) *
				(.10 * FMath::Square(FMath::Square(Depth)));
			FProcMeshVertex Point = A;
			Point.Position = Flat + ProfileOffset + FVector(Offset.X, Offset.Y, 0.).GetClampedToMaxSize(.025 * WorldScale) + BaseInset;
			if (bRim)
			{
				// Roll only the topmost band. The ember bed and the lower joint
				// remain pinned below it where they meet unmodified sections.
				const double Lip = 1. - FMath::SmoothStep(0., .11 * WorldScale, RimZ - Flat.Z);
				const FVector Inward = (Center - Flat).GetSafeNormal2D();
				const FVector Curve = -(U * ProjectToPlane(A) + V * ProjectToPlane(B) + W * ProjectToPlane(C));
				Point.Position = Flat + Lip * (Curve.GetClampedToMaxSize(.023 * WorldScale) +
					Lip * WorldScale * (Inward * .033 - FVector::UpVector * .024));
				// Connect the original straight sides with circular arcs. Fade
				// below the silver band and stop just above the ember bed.
				const double CornerBlend = 1. - FMath::SmoothStep(.038 * WorldScale, .155 * WorldScale, RimZ - Flat.Z);
				for (const auto& Fillet : Fillets)
				{
					if (FVector::DotProduct(Flat - Fillet.Corner, Fillet.Inward) >= Fillet.TangentDepth) continue;
					const FVector Radial(Flat.X - Fillet.CircleCenter.X, Flat.Y - Fillet.CircleCenter.Y, 0.);
					Point.Position += CornerBlend * (Radial.GetClampedToMaxSize(Fillet.Radius) - Radial);
				}
			}
			Point.Position = Point.Position.BoundToBox(Original.SectionLocalBox.Min, Original.SectionLocalBox.Max);
			Point.Normal = (U * A.Normal + V * B.Normal + W * C.Normal).GetSafeNormal();
			Point.UV0 = U * A.UV0 + V * B.UV0 + W * C.UV0;
			Point.UV1 = U * A.UV1 + V * B.UV1 + W * C.UV1;
			Point.UV2 = U * A.UV2 + V * B.UV2 + W * C.UV2;
			Point.UV3 = U * A.UV3 + V * B.UV3 + W * C.UV3;
			Point.Color = (float(U) * A.Color.ReinterpretAsLinear() + float(V) * B.Color.ReinterpretAsLinear() +
				float(W) * C.Color.ReinterpretAsLinear()).ToFColor(false);
			Grid[Row][Column] = Rounded.ProcVertexBuffer.Add(Point);
			Rounded.SectionLocalBox += Point.Position;
		}
		for (int32 Row = 0; Row < Steps; ++Row) for (int32 Column = 0; Column < Steps - Row; ++Column)
		{
			Rounded.ProcIndexBuffer.Append({Grid[Row][Column], Grid[Row + 1][Column], Grid[Row][Column + 1]});
			if (Row + Column + 1 < Steps)
				Rounded.ProcIndexBuffer.Append({Grid[Row + 1][Column], Grid[Row + 1][Column + 1], Grid[Row][Column + 1]});
		}
	}
	return Rounded;
}

void AACEEnvCellActor::SetFacilityLanternRounding(bool bEnabled, bool bIncludeRim)
{
	for (const auto& Bowl : FacilityLanternBowls)
	{
		auto* Mesh = Bowl->Mesh.Get();
		const auto* Current = Mesh ? Mesh->GetProcMeshSection(Bowl->Slot) : nullptr;
		const bool bApply = bEnabled && (bIncludeRim || !Bowl->bRim);
		if (!Current || Current->bEnableCollision || Bowl->bApplied == bApply) continue;
		if (bApply && Bowl->Rounded.ProcVertexBuffer.IsEmpty())
			Bowl->Rounded = RoundLanternSection(Bowl->Original, WorldScale, Bowl->bRim);
		auto& Section = bApply ? Bowl->Rounded : Bowl->Original;
		Section.bSectionVisible = Current->bSectionVisible;
		Mesh->SetProcMeshSection(Bowl->Slot, Section);
		Bowl->bApplied = bApply;
	}
}

static void RoundFacilityChairPoint(const FVector& P, FProcMeshVertex& Point)
{
	constexpr double SeatRadius = .022;
	const FVector SeatCore = P.BoundToBox(
		FVector(-.27 + SeatRadius, -.255 + SeatRadius, .41 + SeatRadius),
		FVector(.27 - SeatRadius, .27, .50 - SeatRadius));
	const FVector SeatEdge = P - SeatCore;
	const double SeatWeight = FMath::SmoothStep(.405, .426, P.Z) *
		(1. - FMath::SmoothStep(.499, .525, P.Z)) * (1. - FMath::SmoothStep(-.04, .10, P.Y));
	const FVector SeatTrim = SeatEdge.GetClampedToMaxSize(SeatRadius) - SeatEdge;
	Point.Position += SeatWeight * SeatTrim;
	const double SeatNormalWeight = SeatWeight * FMath::SmoothStep(0., .009, SeatTrim.Size());
	Point.Normal = FMath::Lerp(Point.Normal, SeatEdge.GetSafeNormal(), SeatNormalWeight).GetSafeNormal();

	constexpr double BackRadius = .043;
	const FVector BackCore(FMath::Clamp(P.X, -.27 + BackRadius, .27 - BackRadius),
		P.Y, FMath::Min(P.Z, 1.13 - BackRadius));
	const FVector BackEdge = P - BackCore;
	if (P.Z > 1.13 - BackRadius && FMath::Abs(P.X) > .27 - BackRadius)
	{
		const FVector Trim = BackEdge.GetClampedToMaxSize(BackRadius) - BackEdge;
		Point.Position += Trim;
		Point.Normal = FMath::Lerp(Point.Normal, BackEdge.GetSafeNormal(),
			FMath::SmoothStep(0., .009, Trim.Size())).GetSafeNormal();
	}
}

static void RoundFacilityPortalBasePoint(const FVector& P, FProcMeshVertex& Point)
{
	// The original plinth has two ten-sided rings at these heights. Round the
	// exposed stone lips while retaining the inset insignia and upper supports.
	constexpr double Step = UE_PI / 5.;
	const double Radius = P.Size2D();
	double Angle = FMath::Atan2(P.Y, P.X);
	if (Angle < 0.) Angle += 2. * UE_PI;
	const double FaceAngle = (FMath::FloorToDouble(Angle / Step) + .5) * Step;
	const FVector FaceNormal(FMath::Cos(FaceAngle), FMath::Sin(FaceAngle), 0.);
	for (const FVector& Ring : {FVector(2., .177, .060), FVector(1.5, .307, .046)})
	{
		const double Footprint = Ring.X, Top = Ring.Y, Bevel = Ring.Z;
		if (Radius > Footprint + .012 || P.Z < Top - 1.25 * Bevel || P.Z > Top + .012) continue;
		const double Edge = FVector::DotProduct(P, FaceNormal) - Footprint * FMath::Cos(Step * .5);
		if (Edge < -Bevel) continue;
		const FVector2D Corner(Edge + Bevel, FMath::Max(P.Z - Top + Bevel, 0.));
		const FVector2D Offset = Corner.GetSafeNormal() * FMath::Min(Corner.Size(), Bevel) - Corner;
		const double HeightWeight = FMath::SmoothStep(Top - 1.25 * Bevel, Top - .35 * Bevel, P.Z);
		const FVector Radial = P.GetSafeNormal2D();
		const double TrimPoint = FMath::Max(0., Radius - (Footprint - .54 * Bevel));
		// Keep the stacked stone bands at their authored heights. Soften the
		// silhouette in plan and roll the lighting across the narrow top edge.
		Point.Position -= HeightWeight * Radial * TrimPoint;
		const double Weight = .62 * HeightWeight * FMath::SmoothStep(0., .035, Offset.Size() + TrimPoint);
		const FVector BevelNormal = (Corner.X * FaceNormal + Corner.Y * FVector::UpVector).GetSafeNormal();
		Point.Normal = FMath::Lerp(Point.Normal, BevelNormal, Weight).GetSafeNormal();
	}
}
static double BarrelBandHeight(double V)
{
	const double Distance = FMath::Min3(FMath::Abs(V - .108), FMath::Abs(V - .503), FMath::Abs(V - .898));
	const double Edge = 1. - FMath::SmoothStep(.043, .062, Distance);
	return .009 * Edge;
}

static void RoundFacilityBarrelPoint(const FVector& P, FProcMeshVertex& Point, bool bSide)
{
	const FVector Radial(P.X, P.Y + .0049, 0.);
	const FVector Direction = Radial.GetSafeNormal();
	const double Radius = Radial.Size();
	const double Angle = FMath::Atan2(Direction.Y, Direction.X);
	constexpr double Sector = UE_PI / 3.;
	const double FaceAngle = (FMath::FloorToDouble(Angle / Sector) + .5) * Sector;
	const double Belly = FMath::Min(FMath::SmoothStep(.0064, .3421, P.Z), 1. - FMath::SmoothStep(.6779, 1.0136, P.Z));
	const double RingRadius = FMath::Lerp(.3296, .4069, Belly);
	const double FaceRadius = RingRadius * FMath::Cos(Sector * .5) / FMath::Cos(Angle - FaceAngle);
	const double CornerFraction = FMath::Clamp(Radius / FaceRadius, 0., 1.);
	Point.Position += Direction * (.72 * CornerFraction * (RingRadius - FaceRadius));

	// Trim the rim only near the outside of the lid and the foot. Cap and
	// stave triangles use the same position-based profile along their seam.
	constexpr double RimRadius = .029;
	const double FromEnd = FMath::Min(P.Z - .0064, 1.0136 - P.Z);
	const double End = FMath::Clamp(1. - FromEnd / RimRadius, 0., 1.);
	const double Inset = RimRadius * (1. - FMath::Sqrt(FMath::Max(0., 1. - End * End)));
	const double Rim = FMath::SmoothStep(.80, 1., CornerFraction);
	Point.Position -= Rim * Inset * Direction;
	if (bSide)
	{
		const double V = Point.UV0.Y;
		Point.Position += Direction * BarrelBandHeight(V);
		const double BandSlope = (BarrelBandHeight(V + .002) - BarrelBandHeight(V - .002)) / .004;
		const double Slope = FMath::Lerp(Point.Normal.Z, 0., .45);
		Point.Normal = (Direction * FMath::Sqrt(FMath::Max(.15, 1. - Slope * Slope))
			+ FVector::UpVector * (Slope + .62 * BandSlope)).GetSafeNormal();
	}
	const double EndFacing = P.Z > .5 ? 1. : -1.;
	const FVector RimNormal = (Direction * FMath::Sqrt(FMath::Max(0., 1. - End * End))
		+ FVector::UpVector * (EndFacing * End)).GetSafeNormal();
	Point.Normal = FMath::Lerp(Point.Normal, RimNormal, Rim * End).GetSafeNormal();
}

FProcMeshSection ACEFurniture::RoundFacilityPropEdges(const FProcMeshSection& Source, float WorldScale, EACEHubFinish Finish)
{
	FProcMeshSection Result;
	for (int32 Index = 0; Index + 2 < Source.ProcIndexBuffer.Num(); Index += 3)
	{
		const auto& A = Source.ProcVertexBuffer[Source.ProcIndexBuffer[Index]];
		const auto& B = Source.ProcVertexBuffer[Source.ProcIndexBuffer[Index + 1]];
		const auto& C = Source.ProcVertexBuffer[Source.ProcIndexBuffer[Index + 2]];
		// Subdivide only surfaces that can intersect the bevels.
		constexpr int32 MaxSteps = 20;
		const bool bBarrel = Finish == EACEHubFinish::RoundedBarrel;
		const bool bChair = Finish == EACEHubFinish::Chair;
		const double Lowest = FMath::Min3(A.Position.Z, B.Position.Z, C.Position.Z);
		const double Highest = FMath::Max3(A.Position.Z, B.Position.Z, C.Position.Z);
		const bool bNeedsSubdivision = bChair ? Highest >= .40 * WorldScale : Lowest <= .32 * WorldScale;
		const bool bBarrelSide = bBarrel && Highest - Lowest > .01 * WorldScale;
		const int32 Steps = bBarrel ? MaxSteps : bNeedsSubdivision ? (bChair ? MaxSteps : 16) : 1;
		uint32 Grid[MaxSteps + 1][MaxSteps + 1];
		for (int32 Row = 0; Row <= Steps; ++Row) for (int32 Column = 0; Column <= Steps - Row; ++Column)
		{
			double V = double(Row) / Steps, W = double(Column) / Steps, U = 1. - V - W;
			if (!bChair && !bBarrel)
			{
				// Concentrate samples near the stock edges, where the stone rolls over.
				const double Sum = U * U + V * V + W * W;
				U = U * U / Sum;
				V = V * V / Sum;
				W = W * W / Sum;
			}
			const FVector P = (U * A.Position + V * B.Position + W * C.Position) / WorldScale;
			FProcMeshVertex Point = A;
			Point.Position = P;
			Point.Normal = (U * A.Normal + V * B.Normal + W * C.Normal).GetSafeNormal();
			Point.UV0 = U * A.UV0 + V * B.UV0 + W * C.UV0;
			if (bChair) RoundFacilityChairPoint(P, Point);
			else if (bBarrel) RoundFacilityBarrelPoint(P, Point, bBarrelSide);
			else RoundFacilityPortalBasePoint(P, Point);
			Point.Position *= WorldScale;
			Point.UV1 = U * A.UV1 + V * B.UV1 + W * C.UV1;
			Point.UV2 = U * A.UV2 + V * B.UV2 + W * C.UV2;
			Point.UV3 = U * A.UV3 + V * B.UV3 + W * C.UV3;
			Point.Color = (float(U) * A.Color.ReinterpretAsLinear() + float(V) * B.Color.ReinterpretAsLinear() +
				float(W) * C.Color.ReinterpretAsLinear()).ToFColor(false);
			Grid[Row][Column] = Result.ProcVertexBuffer.Add(Point);
			Result.SectionLocalBox += Point.Position;
		}
		for (int32 Row = 0; Row < Steps; ++Row) for (int32 Column = 0; Column < Steps - Row; ++Column)
		{
			Result.ProcIndexBuffer.Append({Grid[Row][Column], Grid[Row + 1][Column], Grid[Row][Column + 1]});
			if (Row + Column + 1 < Steps)
				Result.ProcIndexBuffer.Append({Grid[Row + 1][Column], Grid[Row + 1][Column + 1], Grid[Row][Column + 1]});
		}
	}
	Result.bSectionVisible = Source.bSectionVisible;
	return Result;
}

void AACEEnvCellActor::AddFacilityPropVisual(UACEDatSubsystem& Dat, uint32 Setup, const FTransform& Placement)
{
	auto* Root = GetStaticSceneryRoot();
	if (!Root) return;
	auto* Visual = NewObject<UProceduralMeshComponent>(Root->GetOwner());
	Visual->SetupAttachment(Root);
	Visual->SetRelativeTransform(Placement);
	Visual->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Visual->SetCanEverAffectNavigation(false);
	if (!Dat.ApplySetupToProceduralMesh(Visual, Setup, WorldScale, false, UACEDatSubsystem::ACEPlacementResting))
	{
		Visual->DestroyComponent();
		SetFacilityPropFinish(Setup, false);
		return;
	}
	const EACEHubFinish PropFinish = Setup == FacilityChairSetup ? EACEHubFinish::Chair :
		Setup == FacilityBarrelSetup ? EACEHubFinish::RoundedBarrel : EACEHubFinish::PortalBase;
	ConfigureSceneryLighting(Visual, &Dat);
	for (int32 Slot = 0; Slot < Visual->GetNumSections(); ++Slot)
	{
		const auto* Source = Visual->GetProcMeshSection(Slot);
		if (!Source || Source->bEnableCollision || Source->ProcIndexBuffer.IsEmpty()) continue;
		Visual->SetProcMeshSection(Slot, ACEFurniture::RoundFacilityPropEdges(*Source, WorldScale, PropFinish));
		if (auto* Finish = Dat.GetFacilityHubMaterial(Visual->GetMaterial(Slot), PropFinish))
			Visual->SetMaterial(Slot, Finish);
	}
	auto& Visuals = GetFacilityPropVisuals(Setup);
	Visuals.Add(Visual);
	SetFacilityPropFinish(Setup, bHubEnhanced || ACERuntimeOptions::EnhancedMatchingAssets());
	Visual->RegisterComponent();
}

TArray<TObjectPtr<UProceduralMeshComponent>>& AACEEnvCellActor::GetFacilityPropVisuals(uint32 Setup)
{
	return Setup == FacilityChairSetup ? FacilityChairVisuals : Setup == FacilityBarrelSetup ? FacilityBarrelVisuals : FacilityPortalBaseVisuals;
}

void AACEEnvCellActor::SetFacilityPropFinish(uint32 Setup, bool bEnabled)
{
	const auto* Stock = StaticObjectHisms.Find(Setup);
	if (!Stock || !*Stock) return;
	const auto& Visuals = GetFacilityPropVisuals(Setup);
	const bool bShowRounded = bEnabled && !Visuals.IsEmpty() && (*Stock)->GetInstanceCount() == Visuals.Num();
	(*Stock)->SetRenderInMainPass(!bShowRounded);
	(*Stock)->SetRenderInDepthPass(!bShowRounded);
	(*Stock)->SetCastShadow(!bShowRounded && !bSeenOutside);
	for (UProceduralMeshComponent* Visual : Visuals)
	{
		Visual->SetRenderInMainPass(bShowRounded);
		Visual->SetRenderInDepthPass(bShowRounded);
		Visual->SetCastShadow(bShowRounded && !bSeenOutside);
	}
}

static const FName FeatheredGlowName(TEXT("FacilityFeatheredGlow"));

void ACEFacilityTorch::FeatherGlow(UACEDatSubsystem& Dat, UMaterialInstanceDynamic& Material)
{
	// The animated fire and pale halo occupy separate particle surfaces on this mount.
	constexpr uint32 GlowSurface = 0x080001D2u;
	auto* Base = Dat.GetOrCreateParticleMaterial(GlowSurface);
	UTexture* Original = nullptr;
	if (!Base || !Base->GetTextureParameterValue(TEXT("ACETexture"), Original) || !Original ||
		Material.K2_GetTextureParameterValue(TEXT("ACETexture")) != Original) return;
	auto* Feathered = FindObjectFast<UTexture2D>(Original, FeatheredGlowName);
	if (!IsValid(Feathered))
	{
		FACEDatDecodedSurface Glow;
		if (!Dat.GetTextureResolver()->ResolveSurface(GlowSurface, Glow) || (!Glow.bHasPixels && !Glow.bIsSolid)) return;
		const int32 Width = FMath::Max(64, Glow.Width), Height = FMath::Max(64, Glow.Height);
		TArray<FColor> Pixels;
		Pixels.SetNumUninitialized(Width * Height);
		for (int32 Y = 0; Y < Height; ++Y) for (int32 X = 0; X < Width; ++X)
		{
			const float U = (X + .5f) / Width, V = (Y + .5f) / Height;
			const float R2 = FMath::Square(2.f * U - 1.f) + FMath::Square(2.f * V - 1.f);
			// The mounted card extends through both walls of a corner. Confine its
			// visible halo to the wick so the masonry cannot cut a line through it.
			const float Fade = .23f * FMath::Exp(-95.f * R2) * (1.f - FMath::SmoothStep(.016f, .046f, R2));
			FColor Color = Glow.SampleUV(U, V);
			Color.A = uint8(FMath::RoundToInt(Color.A * Fade));
			Pixels[Y * Width + X] = Color;
		}
		Feathered = FACEDatTextureResolver::CreateTransientRgbaWithMips(Width, Height, Pixels, true,
			TA_Clamp, TA_Clamp, false, false, 4, TF_Bilinear);
		if (!Feathered) return;
		Feathered->Rename(*FeatheredGlowName.ToString(), Original);
	}
	Material.SetTextureParameterValue(TEXT("ACETexture"), Feathered);
}

void ACEFacilityTorch::SetSoftGlow(UACEDatSubsystem& Dat, AActor& Sconce, bool bEnabled)
{
	if (bEnabled) Sconce.Tags.AddUnique(SoftGlowTag);
	else Sconce.Tags.Remove(SoftGlowTag);
	// Also update pooled particles, which may become visible again without rebuilding their materials.
	TInlineComponentArray<UMeshComponent*> Meshes(&Sconce);
	for (auto* Mesh : Meshes) for (auto* Material : Mesh->GetMaterials())
	{
		auto* Mid = Cast<UMaterialInstanceDynamic>(Material);
		if (!Mid || Mid->GetOuter() != Mesh) continue;
		if (bEnabled) FeatherGlow(Dat, *Mid);
		else if (auto* Tex = Mid->K2_GetTextureParameterValue(TEXT("ACETexture")); Tex && Tex->GetFName() == FeatheredGlowName)
			Mid->SetTextureParameterValue(TEXT("ACETexture"), CastChecked<UTexture>(Tex->GetOuter()));
	}
}

void AACEEnvCellActor::EndFacilityLight()
{
	for (const auto& Binding : FacilityLightBindings)
		if (IsValid(Binding.Mesh)) Binding.Mesh->SetMaterial(Binding.Slot, Binding.Original);
	FacilityLightBindings.Reset();
	if (FacilityLight) FacilityLight->DestroyComponent();
	FacilityLight = nullptr;
	FacilityLightStep = 0;
	bFacilityDetail = false;
}

EACEHubFinish AACEEnvCellActor::ClassifyHubSurface(uint32 SurfaceId, bool bCeiling)
{
	// IDs refer to the original artwork, independent of texture quality and wrap mode.
	using F = EACEHubFinish;
	switch (SurfaceId)
	{
	case 0x0800037D: case 0x080070A0: return bCeiling ? F::Plaster : F::ArrivalStone;
	case 0x08000375: case 0x08000376: case 0x08000379: case 0x0800037A: case 0x0800037B:
		return bCeiling ? F::Plaster : F::Masonry;
	case 0x08000370: case 0x08000371: case 0x08000372: return F::Masonry;
	case 0x08000373: return F::Flagstone;
	case 0x08000374: return F::PlasterWithStoneTrim;
	case 0x08000377: return F::Paving;
	case 0x08000378: case 0x0800037C: return F::Plaster;
	case 0x0800037E: case 0x08000421: case 0x08000424: case 0x08000425: return F::Decorated;
	case 0x0800032A: case 0x0800037F: case 0x08000539: return F::Timber;
	// Most frequent stock interior surfaces outside the Hub (cell DAT survey).
	// Dungeon plank and stud panels; house frame panels.
	case 0x08000183: case 0x08000184: case 0x08000133: case 0x08000723: case 0x080008DE: return F::Timber;
	// Brick and block walls, mossy sewer brick.
	case 0x0800038A: case 0x0800038D: case 0x08000387: case 0x08000388: case 0x080001A5: case 0x0800016F:
		return bCeiling ? F::Plaster : F::Masonry;
	// Cave rock and worn stone tiles carry their own joints.
	case 0x08000241: case 0x08000245: case 0x08000246: case 0x0800017C: case 0x0800017A:
	case 0x08000110: case 0x08000111: case 0x08000112: case 0x08000113: case 0x080002DD:
		return F::Flagstone;
	// Plaster or brick infill in timber frames.
	case 0x08000722: case 0x080008DF: return F::PlasterWithStoneTrim;
	case 0x08000389: case 0x08000423: case 0x080008E0: return F::Decorated;
	default: return F::Original;
	}
}

UMaterialInstanceDynamic* UACEDatSubsystem::GetFacilityHubMaterial(UMaterialInterface* Source, EACEHubFinish Finish)
{
#if WITH_EDITORONLY_DATA
	static const bool bPilotRequested = FParse::Param(FCommandLine::Get(), TEXT("ACEFacilityMaterialPilot"));
#else
	constexpr bool bPilotRequested = false;
#endif
	const EACEHubFinish ScopedFinish = Finish;
	float PilotProfile = 0.f;
	if (Finish == ACEFacilityMaterialPilot::Stone) { Finish = EACEHubFinish::ArrivalStone; PilotProfile = 1.f; }
	else if (Finish == ACEFacilityMaterialPilot::Oak) { Finish = EACEHubFinish::Furniture; PilotProfile = 2.f; }
	else if (Finish == ACEFacilityMaterialPilot::Iron) { Finish = EACEHubFinish::Door; PilotProfile = 3.f; }
	EACEHubFinish PilotKey = ScopedFinish;
	if (PilotProfile == 0.f && bPilotRequested && ACERuntimeOptions::EnhancedMatchingAssets())
	{
		// Outside the arrival room the pilot response follows the finish family:
		// stone chips on masonry and rock, oak grain on joinery, pitting on iron doors.
		switch (Finish)
		{
		case EACEHubFinish::ArrivalStone: case EACEHubFinish::Masonry: case EACEHubFinish::Flagstone:
		case EACEHubFinish::Paving:
			PilotProfile = 1.f; break;
		case EACEHubFinish::Furniture: case EACEHubFinish::MatteJoinery: case EACEHubFinish::BenchWood:
		case EACEHubFinish::Chair: case EACEHubFinish::Timber:
			PilotProfile = 2.f; break;
		case EACEHubFinish::Door: PilotProfile = 3.f; break;
		default: break;
		}
		// Keep these apart from the stock-response cache entries of the same finish.
		PilotKey = static_cast<EACEHubFinish>(uint8(Finish) | 0x80u);
	}
	const bool bPilot = PilotProfile > 0.f && bPilotRequested &&
		(ACERuntimeOptions::EnhancedFacilityHub() || ACERuntimeOptions::EnhancedMatchingAssets());
	const TPair<TWeakObjectPtr<UMaterialInterface>, EACEHubFinish> Key(Source, bPilot ? PilotKey : Finish);
	if (auto* Cached = HubMaterials.Find(Key))
		if (auto* Material = Cached->Get()) return Material;
	// Room geometry uses DAT vertex lighting. Placed props use object lighting.
	const bool bSharedFurniture = Finish == EACEHubFinish::MatteJoinery || Finish == EACEHubFinish::BenchWood ||
		Finish == EACEHubFinish::BookcaseFace || Finish == EACEHubFinish::GildedTrim || Finish == EACEHubFinish::Shell;
	const bool bProp = bSharedFurniture || Finish == EACEHubFinish::Tableware || Finish == EACEHubFinish::Furniture || Finish == EACEHubFinish::Barrel || Finish == EACEHubFinish::RoundedBarrel ||
		Finish == EACEHubFinish::Door || Finish == EACEHubFinish::Lantern || Finish == EACEHubFinish::Chair || Finish == EACEHubFinish::PortalBase;
	auto* Material = bPilot ? ACEFacilityMaterialPilot::CreateMaterial(*this, Source, !bProp) : nullptr;
	const bool bPilotMaterial = Material != nullptr;
	if (!Material) Material = CreateFacilityLightMaterial(Source, bProp ? EFacilitySurface::Wood : EFacilitySurface::Stone, this);
	if (!Material) return nullptr;
	struct FResponse { float ReliefCm, Roughness, Cavity, Specular; };
	FResponse Response;
	switch (Finish)
	{
	case EACEHubFinish::ArrivalStone: Response = {5.f, .74f, .95f, .22f}; break;
	case EACEHubFinish::Furniture:    Response = {1.25f, .46f, .7f, .36f}; break;
	case EACEHubFinish::Chair:        Response = {1.15f, .60f, .50f, .29f}; break;
	case EACEHubFinish::MatteJoinery: Response = {3.f, .81f, .95f, .15f}; break;
	case EACEHubFinish::BenchWood:    Response = {1.8f, .75f, .65f, .20f}; break;
	case EACEHubFinish::BookcaseFace: Response = {2.7f, .84f, .62f, .16f}; break;
	case EACEHubFinish::Tableware:   Response = {.28f, .53f, .20f, .44f}; break;
	case EACEHubFinish::GildedTrim:   Response = {2.2f, .62f, .48f, .46f}; break;
	case EACEHubFinish::Shell:        Response = {3.5f, .77f, .54f, .26f}; break;
	case EACEHubFinish::PortalBase:   Response = {1.25f, .84f, .42f, .16f}; break;
	case EACEHubFinish::Barrel:
	case EACEHubFinish::RoundedBarrel: Response = {2.1f, .69f, .58f, .25f}; break;
	case EACEHubFinish::Lantern:      Response = {1.7f, .45f, .62f, .39f}; break;
	case EACEHubFinish::Door:         Response = {2.4f, .60f, .80f, .36f}; break;
	case EACEHubFinish::Masonry:      Response = {1.7f, .91f, .38f, .10f}; break;
	case EACEHubFinish::Paving:       Response = {2.1f, .88f, .46f, .18f}; break;
	// These stock textures carry their own joints and trim. Use the sampled
	// texture derivatives rather than projecting the Hub's paving grid.
	case EACEHubFinish::Flagstone:    Response = {3.2f, .88f, .67f, .19f}; break;
	case EACEHubFinish::PlasterWithStoneTrim: Response = {1.55f, .93f, .39f, .11f}; break;
	case EACEHubFinish::Plaster:      Response = {.65f, .94f, .22f, .09f}; break;
	case EACEHubFinish::Decorated:    Response = {.55f, .82f, .18f, .18f}; break;
	case EACEHubFinish::Timber:       Response = {1.f, .64f, .40f, .22f}; break;
	default: return nullptr;
	}
	Material->SetScalarParameterValue(TEXT("FacilityReliefCm"), Response.ReliefCm);
	Material->SetScalarParameterValue(TEXT("FacilityRoughness"), Response.Roughness);
	Material->SetScalarParameterValue(TEXT("FacilityCavity"), Response.Cavity);
	Material->SetScalarParameterValue(TEXT("FacilitySpecular"), Response.Specular);
	if (bSharedFurniture)
	{
		Material->SetScalarParameterValue(TEXT("FacilityFurnitureRelief"), 1.f);
		Material->SetScalarParameterValue(TEXT("FacilityFurnitureParallaxCm"), Finish == EACEHubFinish::BookcaseFace ? 1.25f : .90f);
	}
	if (Finish == EACEHubFinish::BookcaseFace)
		Material->SetScalarParameterValue(TEXT("FacilityFurnitureProfile"), 1.f);
	else if (Finish == EACEHubFinish::GildedTrim)
		Material->SetScalarParameterValue(TEXT("FacilityFurnitureProfile"), 2.f);
	else if (Finish == EACEHubFinish::Shell)
		Material->SetScalarParameterValue(TEXT("FacilityFurnitureProfile"), 3.f);
	if (Finish == EACEHubFinish::RoundedBarrel)
		Material->SetScalarParameterValue(TEXT("FacilityBarrelRivets"), 1.f);
	// Preserve the arrival stone's baked color beneath the warm local lights.
	if (Finish == EACEHubFinish::ArrivalStone)
		Material->SetScalarParameterValue(TEXT("FacilityDirectDiffuse"), .24f);
	if (Finish == EACEHubFinish::Door)
	{
		Material->SetScalarParameterValue(TEXT("FacilityDoorHardware"), 1.f);
		if (auto* Face = Cast<UTexture2D>(Material->K2_GetTextureParameterValue(TEXT("ACETexture")));
			Face && Face->GetSizeY() == 2 * Face->GetSizeX())
			Material->SetScalarParameterValue(TEXT("FacilityParallaxCm"), 4.2f);
	}
	if (Finish == EACEHubFinish::Paving)
	{
		Material->SetScalarParameterValue(TEXT("FacilityPavingJoints"), 1.f);
		Material->SetScalarParameterValue(TEXT("FacilityParallaxCm"), 4.0f);
	}
	if (bPilotMaterial)
		Material->SetScalarParameterValue(TEXT("FacilityMaterialPilotProfile"), PilotProfile);
	HubMaterials.Add(Key, Material);
	return Material;
}

void AACEEnvCellActor::TrackHubSlot(UMeshComponent* Mesh, int32 Slot, EACEHubFinish Finish)
{
	if (Finish == EACEHubFinish::Original) return;
	if (Finish == EACEHubFinish::ArrivalStone && uint32(EnvCellId) == FacilityLightCell && Mesh == CellMesh.Get())
		Finish = ACEFacilityMaterialPilot::Stone;
	auto* Original = Mesh->GetMaterial(Slot);
	if (!Original || Original->GetBlendMode() != BLEND_Opaque) return;
	auto& Binding = HubSlots.AddDefaulted_GetRef();
	Binding.Mesh = Mesh;
	Binding.Slot = Slot;
	Binding.Original = Original;
	Binding.Finish = Finish;
	if (bHubEnhanced || (Finish == EACEHubFinish::Lantern && ACERuntimeOptions::EnhancedMatchingAssets()))
		if (auto* Dat = GetGameInstance()->GetSubsystem<UACEDatSubsystem>())
			if (auto* Material = Dat->GetFacilityHubMaterial(Original, Finish)) Mesh->SetMaterial(Slot, Material);
}

void AACEEnvCellActor::TrackHubFurniture(UMeshComponent* Mesh, uint32 SetupId)
{
	if (!IsFacilityHub(EnvCellId) && SetupId != ACEFacilityLantern::BowlSetup) return;
	EACEHubFinish Finish;
	switch (SetupId)
	{
	case 0x0200011Fu: case 0x020070A0u:
		Finish = uint32(EnvCellId) == FacilityLightCell ? ACEFacilityMaterialPilot::Oak : EACEHubFinish::Furniture;
		break;
	case 0x020000A5u: Finish = EACEHubFinish::Barrel; break;
	case ACEFacilityLantern::BowlSetup: Finish = EACEHubFinish::Lantern; break;
	default: return;
	}
	for (int32 Slot = 0; Slot < Mesh->GetNumMaterials(); ++Slot)
	{
		auto* Source = Mesh->GetMaterial(Slot);
		float Emission = 0.f;
		if (Finish == EACEHubFinish::Lantern && Source &&
			Source->GetScalarParameterValue(TEXT("AuthoredLuminosity"), Emission) && Emission >= .75f) continue;
		TrackHubSlot(Mesh, Slot, Finish);
	}
	if (Finish != EACEHubFinish::Lantern) return;
	auto* BowlMesh = Cast<UProceduralMeshComponent>(Mesh);
	if (!BowlMesh) return;
	for (int32 Slot = 0; Slot < BowlMesh->GetNumSections(); ++Slot)
	{
		const auto* Section = BowlMesh->GetProcMeshSection(Slot);
		if (!Section || Section->bEnableCollision || Section->ProcIndexBuffer.IsEmpty() ||
			Section->SectionLocalBox.GetSize().Z < .27 * WorldScale) continue;
		// The rim reaches +0.304 m, the underside ends near zero, and the
		// separate ember surface is flat at +0.138 m.
		const bool bRim = Section->SectionLocalBox.Min.Z > -.01 * WorldScale &&
			Section->SectionLocalBox.Max.Z > .29 * WorldScale;
		const bool bUnderside = Section->SectionLocalBox.Max.Z < .01 * WorldScale;
		if (!bRim && !bUnderside) continue;
		auto Bowl = MakeShared<FFacilityLanternRounding>();
		Bowl->Mesh = BowlMesh;
		Bowl->Slot = Slot;
		Bowl->Original = *Section;
		Bowl->bRim = bRim;
		FacilityLanternBowls.Add(MoveTemp(Bowl));
	}
	SetFacilityLanternRounding(bHubEnhanced || ACERuntimeOptions::EnhancedMatchingAssets());
}

void AACEEnvCellActor::RefreshFacilityHub(bool bEnable)
{
	if (!IsFacilityHub(EnvCellId) || !GetGameInstance()) return;
	// The standalone white-lamp and single-wall diagnostics own their own A/B states.
	if (FParse::Param(FCommandLine::Get(), TEXT("ACEFacilityTorches")) || FParse::Param(FCommandLine::Get(), TEXT("ACEFacilityLightStudy"))) return;
	auto* Dat = GetGameInstance()->GetSubsystem<UACEDatSubsystem>();
	if (!Dat) return;
	const bool bChanged = bHubEnhanced != bEnable;
	bFacilityTorchSpill = bHubEnhanced = bEnable;
	RefreshFacilityFurniture();
	const bool bEnhanceLantern = bEnable || ACERuntimeOptions::EnhancedMatchingAssets();
	SetFacilityLanternRounding(bEnhanceLantern);
	for (const auto& Binding : HubSlots)
	{
		if (!IsValid(Binding.Mesh)) continue;
		const bool bApply = Binding.Finish == EACEHubFinish::Lantern ? bEnhanceLantern : bEnable;
		UMaterialInterface* Material = bApply ? Dat->GetFacilityHubMaterial(Binding.Original, Binding.Finish) : nullptr;
		Binding.Mesh->SetMaterial(Binding.Slot, Material ? Material : Binding.Original.Get());
	}
	if (!bChanged) return;
	RefreshMatchingFixtureGlows();
	if (auto* Lights = GetWorld()->GetSubsystem<UACEEffectLightSubsystem>()) Lights->InvalidateSelection();
}

void AACEEnvCellActor::RefreshMatchingFixtureGlows()
{
	auto* Dat = GetGameInstance() ? GetGameInstance()->GetSubsystem<UACEDatSubsystem>() : nullptr;
	if (!Dat) return;
	const bool bEnhanced = bHubEnhanced || ACERuntimeOptions::EnhancedMatchingAssets();
	for (AACERegionSceneryActor* Sconce : AnimatedStabs)
		if (IsValid(Sconce) && Sconce->ActorHasTag(ACEFacilityTorch::MountTag))
			ACEFacilityTorch::SetSoftGlow(*Dat, *Sconce, bEnhanced);
	SetFacilityLanternRounding(bEnhanced);
	for (const auto& Binding : HubSlots)
	{
		if (Binding.Finish != EACEHubFinish::Lantern || !IsValid(Binding.Mesh)) continue;
		UMaterialInterface* Material = bEnhanced ? Dat->GetFacilityHubMaterial(Binding.Original, Binding.Finish) : nullptr;
		Binding.Mesh->SetMaterial(Binding.Slot, Material ? Material : Binding.Original.Get());
	}
}

void AACEEnvCellActor::RefreshMatchingRoomSurfaces()
{
	const bool bHub = IsFacilityHub(EnvCellId);
	if (bHub && (FParse::Param(FCommandLine::Get(), TEXT("ACEFacilityTorches")) ||
		FParse::Param(FCommandLine::Get(), TEXT("ACEFacilityLightStudy")))) return;
	const bool bApply = ACERuntimeOptions::EnhancedMatchingAssets() ||
		(bHub && ACERuntimeOptions::EnhancedFacilityHub());
	auto* GI = GetGameInstance();
	auto* Dat = GI ? GI->GetSubsystem<UACEDatSubsystem>() : nullptr;
	if (!Dat || !IsValid(CellMesh)) return;
	for (const auto& Binding : HubSlots)
	{
		if (Binding.Mesh.Get() != CellMesh || Binding.Finish == EACEHubFinish::Original) continue;
		UMaterialInterface* Material = bApply ? Dat->GetFacilityHubMaterial(Binding.Original, Binding.Finish) : nullptr;
		CellMesh->SetMaterial(Binding.Slot, Material ? Material : Binding.Original.Get());
	}
}

FString AACEEnvCellActor::AdjustFacilityLight(EACEFacilityLightAction Action, const FVector& ViewLocation, const FVector& ViewRight)
{
	if (Action == EACEFacilityLightAction::End)
	{
		const bool bHadLamp = FacilityLight != nullptr;
		EndFacilityLight();
		return bHadLamp ? TEXT("Facility light removed. Original room materials restored.") : TEXT("Facility torches | Original wall and table materials restored");
	}
	if (Action == EACEFacilityLightAction::ToggleTorchSpill)
	{
		if (!IsFacilityHub(EnvCellId)) return TEXT("Torch comparison requires the Facility Hub.");
		if (ACERuntimeOptions::UniformDungeonLighting() || ACERuntimeOptions::DynamicLightingQuality() != 2)
			return TEXT("Torch comparison requires Full dynamic lighting and Uniform dungeon lighting off.");
		bFacilityTorchSpill = !bFacilityTorchSpill;
		if (auto* Lights = GetWorld()->GetSubsystem<UACEEffectLightSubsystem>()) Lights->InvalidateSelection();
		return bFacilityTorchSpill ? TEXT("Facility torchlight | Extended flame light") : TEXT("Facility torchlight | Original light");
	}
	if (uint32(EnvCellId) != FacilityLightCell) return TEXT("Facility light requires the arrival room.");
	const bool bTorch = Action == EACEFacilityLightAction::TorchDetail;
	if (bTorch && !FacilityLightBindings.IsEmpty())
	{
		EndFacilityLight();
		return TEXT("Facility torches | Wall and table detail OFF");
	}
	auto* Tables = StaticObjectHisms.FindRef(0x020070A0u).Get();
	if (!Tables) Tables = StaticObjectHisms.FindRef(0x0200011Fu).Get();
	if (!Tables || !Tables->GetStaticMesh() || !Tables->GetInstanceCount() || FacilityWallSlots.IsEmpty())
		return TEXT("Facility light: wait for the arrival room wall and tables to load, then try again.");
	if (FacilityLightBindings.IsEmpty())
	{
		auto* GI = GetGameInstance();
		auto* Dat = GI ? GI->GetSubsystem<UACEDatSubsystem>() : nullptr;
		if (!Dat) return TEXT("Facility light: room data is unavailable.");
		auto Bind = [&](UMeshComponent* Mesh, int32 Slot, bool bStone)
		{
			auto* Original = Mesh->GetMaterial(Slot);
			using Surface = UACEDatSubsystem::EFacilitySurface;
			auto* PreviewMaterial = Dat->CreateFacilityLightMaterial(Original, bStone ? Surface::Stone : Surface::Wood, this);
			if (!PreviewMaterial) return false;
			if (!bTorch) // The movable white lamp also works with uniform dungeon fill.
				PreviewMaterial->SetScalarParameterValue(TEXT("EmissiveStrength"),
					FMath::Min(.35f, PreviewMaterial->K2_GetScalarParameterValue(TEXT("EmissiveStrength"))));
			auto& Binding = FacilityLightBindings.AddDefaulted_GetRef();
			Binding.Mesh = Mesh;
			Binding.Slot = Slot;
			Binding.Original = Original;
			Binding.Preview = PreviewMaterial;
			Mesh->SetMaterial(Slot, PreviewMaterial);
			return true;
		};
		bool bBound = Tables->GetNumMaterials() > 0;
		for (int32 Slot : FacilityWallSlots) bBound &= Bind(CellMesh, Slot, true);
		for (int32 Slot = 0; Slot < Tables->GetNumMaterials(); ++Slot) bBound &= Bind(Tables, Slot, false);
		if (!bBound)
		{
			EndFacilityLight();
			return TEXT("Facility light: could not bind the stone and wood materials.");
		}
	}
	if (!bTorch && !FacilityLight)
	{
		// Both DATs place two tables. Aim at the wall just above the one the player approaches.
		FVector Target = FVector::ZeroVector;
		double Nearest = TNumericLimits<double>::Max();
		for (int32 I = 0; I < Tables->GetInstanceCount(); ++I)
		{
			FTransform Placement;
			if (!Tables->GetInstanceTransform(I, Placement, true)) continue;
			const FBox Bounds = Tables->GetStaticMesh()->GetBoundingBox().TransformBy(Placement);
			const double Distance = FVector::DistSquared(ViewLocation, Bounds.GetCenter());
			if (Distance >= Nearest) continue;
			Nearest = Distance;
			Target = Bounds.GetCenter();
			Target.Z = Bounds.Max.Z + 36.;
		}
		const FTransform CellToWorld = CellMesh->GetComponentTransform();
		FVector WallPoint = FVector::ZeroVector, Inward = FVector::ZeroVector;
		double WallDistance = TNumericLimits<double>::Max();
		for (int32 Slot : FacilityWallSlots)
		{
			auto* Section = CellMesh->GetProcMeshSection(Slot);
			if (!Section) continue;
			const auto& Indices = Section->ProcIndexBuffer;
			for (int32 I = 0; I + 2 < Indices.Num(); I += 3)
			{
				auto Position = [&](int32 Corner) { return CellToWorld.TransformPosition(Section->ProcVertexBuffer[Indices[I + Corner]].Position); };
				const FVector A = Position(0), B = Position(1), C = Position(2);
				const FVector Normal = FVector::CrossProduct(B-A,C-A).GetSafeNormal();
				if (Normal.IsNearlyZero() || FMath::Abs(Normal.Z) > .25) continue;
				const FVector Point = FMath::ClosestPointOnTriangleToPoint(Target, A, B, C);
				const double Distance = FVector::DistSquared(Point, Target);
				if (Distance >= WallDistance) continue;
				WallDistance = Distance;
				WallPoint = Point;
				Inward = FVector::DotProduct(Normal, Target-Point) >= 0 ? Normal : -Normal;
			}
		}
		if (Inward.IsNearlyZero())
		{
			EndFacilityLight();
			return TEXT("Facility light: no upright stone face found beside this table.");
		}
		const FVector Along = FVector::CrossProduct(FVector::UpVector, Inward).GetSafeNormal();
		FacilityLightCenter = CellToWorld.InverseTransformPosition(WallPoint + Inward * 73.);
		FacilityLightRight = CellToWorld.InverseTransformVector(FVector::DotProduct(Along,ViewRight) >= 0 ? Along : -Along);

		FacilityLight = NewObject<UPointLightComponent>(this);
		FacilityLight->SetupAttachment(CellMesh);
		FacilityLight->SetMobility(EComponentMobility::Movable);
		FacilityLight->SetRelativeLocation(FacilityLightCenter);
		FacilityLight->SetIntensityUnits(ELightUnits::Lumens);
		FacilityLight->SetIntensity(650.f);
		FacilityLight->SetAttenuationRadius(380.f);
		FacilityLight->SetSourceRadius(7.f);
		FacilityLight->SetLightColor(FLinearColor::White);
		FacilityLight->SetLightingChannels(false, true, false);
		FacilityLight->SetCastShadows(true);
		FacilityLight->SetAffectTranslucentLighting(false);
		FacilityLight->RegisterComponent();
	}
	if (bTorch || Action == EACEFacilityLightAction::ToggleDetail)
	{
		bFacilityDetail = !bFacilityDetail;
		for (const auto& Binding : FacilityLightBindings)
		{
			const bool bStone = Binding.Mesh == CellMesh;
			const float Relief = bTorch ? (bStone ? 5.f : 1.25f) : (bStone ? 3.f : .65f);
			const float Roughness = bTorch ? (bStone ? .74f : .46f) : (bStone ? .82f : .53f);
			Binding.Preview->SetScalarParameterValue(TEXT("FacilityReliefCm"), bFacilityDetail ? Relief : 0.f);
			Binding.Preview->SetScalarParameterValue(TEXT("FacilityRoughness"), bFacilityDetail ? Roughness : 1.f);
			Binding.Preview->SetScalarParameterValue(TEXT("FacilityCavity"), bTorch && bFacilityDetail ? (bStone ? .95f : .7f) : 0.f);
			Binding.Preview->SetScalarParameterValue(TEXT("FacilitySpecular"), bFacilityDetail ? (bStone ? .22f : .36f) : 0.f);
		}
	}
	else
	{
		FacilityLightStep = FMath::Clamp(FacilityLightStep + (Action == EACEFacilityLightAction::MoveRight ? 1 : -1), -5, 5);
		FacilityLight->SetRelativeLocation(FacilityLightCenter + FacilityLightRight * (30. * FacilityLightStep));
	}
	if (bTorch) return TEXT("Facility torches | Wall and table detail ON");
	return FString::Printf(TEXT("Facility light | Surface detail %s | Lamp %+d cm | Shift+F6 detail, F7/F8 with Shift slide, Shift+F9 end"),
		bFacilityDetail ? TEXT("ON") : TEXT("OFF"), 30 * FacilityLightStep);
}
