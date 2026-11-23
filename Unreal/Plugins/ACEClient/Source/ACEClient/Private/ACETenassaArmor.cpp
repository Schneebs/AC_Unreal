#include "ACETenassaArmor.h"
#include "ACEDatSubsystem.h"
#include "ACETypes.h"
#include "Dom/JsonObject.h"
#include "Engine/Texture2D.h"
#include "HAL/FileManager.h"
#include "JsonObjectConverter.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "ProceduralMeshComponent.h"
#include "Serialization/JsonSerializer.h"

namespace
{
	struct FArmorTrimMap
	{
		TArray<float> White;
		int32 Width = 0;
		int32 Height = 0;

		explicit FArmorTrimMap(UMaterialInterface* Material)
		{
			UTexture* Source = nullptr;
			if (!Material || !Material->GetTextureParameterValue(TEXT("ACETexture"), Source)) return;
			auto* Texture = Cast<UTexture2D>(Source);
			auto* Data = Texture ? Texture->GetPlatformData() : nullptr;
			if (!Data || Data->PixelFormat != PF_B8G8R8A8 || Data->Mips.IsEmpty()) return;
			auto& Mip = Data->Mips[0];
			if (Mip.SizeX < 2 || Mip.SizeY < 2 || Mip.SizeX > 2048 || Mip.SizeY > 2048 ||
				Mip.BulkData.GetBulkDataSize() != int64(Mip.SizeX) * Mip.SizeY * sizeof(FColor)) return;
			const auto* Colors = static_cast<const FColor*>(Mip.BulkData.LockReadOnly());
			if (Colors)
			{
				Width = Mip.SizeX;
				Height = Mip.SizeY;
				White.SetNumUninitialized(Width * Height);
				for (int32 I = 0; I < White.Num(); ++I)
				{
					const auto& C = Colors[I];
					const float Dark = FMath::Min3(C.R, C.G, C.B) / 255.f;
					const float Bright = FMath::Max3(C.R, C.G, C.B) / 255.f;
					White[I] = FMath::SmoothStep(.31f, .69f, Dark) * (1.f - FMath::SmoothStep(.10f, .32f, Bright - Dark));
				}
			}
			Mip.BulkData.Unlock();
		}

		double Sample(FVector2D UV) const
		{
			const double X = FMath::Clamp(UV.X, 0., 1.) * (Width - 1), Y = FMath::Clamp(UV.Y, 0., 1.) * (Height - 1);
			const int32 X0 = FMath::FloorToInt(X), Y0 = FMath::FloorToInt(Y);
			const int32 X1 = FMath::Min(X0 + 1, Width - 1), Y1 = FMath::Min(Y0 + 1, Height - 1);
			return FMath::Lerp(FMath::Lerp(double(White[Y0 * Width + X0]), double(White[Y0 * Width + X1]), X - X0),
				FMath::Lerp(double(White[Y1 * Width + X0]), double(White[Y1 * Width + X1]), X - X0), Y - Y0);
		}

		double Lip(FVector2D UV) const
		{
			if (White.IsEmpty()) return 0.;
			constexpr double Reach = .018;
			const double Center = Sample(UV);
			const double Neighbor = FMath::Min(FMath::Min(Sample(UV + FVector2D(Reach, 0.)), Sample(UV - FVector2D(Reach, 0.))),
				FMath::Min(Sample(UV + FVector2D(0., Reach)), Sample(UV - FVector2D(0., Reach))));
			return Center * (1. - Neighbor);
		}
	};

	double RaisedBead(FVector2D Point, TConstArrayView<FVector2D> Seam, double Width)
	{
		double DistanceSq = TNumericLimits<double>::Max();
		for (int32 Index = 1; Index < Seam.Num(); ++Index)
		{
			const FVector2D Start = Seam[Index - 1];
			const FVector2D Segment = Seam[Index] - Start;
			const double T = FMath::Clamp(FVector2D::DotProduct(Point - Start, Segment) / Segment.SizeSquared(), 0., 1.);
			DistanceSq = FMath::Min(DistanceSq, (Point - (Start + T * Segment)).SizeSquared());
		}
		return 1. - FMath::SmoothStep(0., Width * Width, DistanceSq);
	}

	FVector BreastplatePosition(FVector Flat, FVector2D UV, double UnitsPerCentimeter, bool bEquippedShell,
		const FArmorTrimMap* DetailedTrim)
	{
		const FVector P = Flat / UnitsPerCentimeter;
		const double Chest = FMath::SmoothStep(5., 13., -P.Y) * (1. - FMath::SmoothStep(18., 24., FMath::Abs(P.X)))
			* FMath::SmoothStep(-14., -6., P.Z) * (1. - FMath::SmoothStep(29., 38., P.Z));
		if (Chest <= 0.) return Flat;
		const double PlateSwell = 2.15 * FMath::Exp(-FMath::Square((P.Z - 13.) / 18.) - FMath::Square(P.X / 20.));
		if (bEquippedShell)
		{
			// Front atlas for the actual equipped torso. Trace one half of the shell edge and mirror it.
			const FVector2D Pixel(FMath::Min(UV.X, 1. - UV.X) * 256., UV.Y * 512.);
			static const FVector2D Collar[] = {{76., 74.}, {91., 90.}, {108., 101.}, {128., 104.}};
			static const FVector2D Upper[] = {{49., 119.}, {77., 151.}, {100., 174.}, {116., 205.}, {128., 213.}};
			static const FVector2D Side[] = {{60., 162.}, {37., 197.}, {33., 252.}, {42., 284.}, {72., 324.}};
			static const FVector2D Waist[] = {{68., 344.}, {93., 347.}, {111., 359.}, {128., 360.}};
			const double Edge = FMath::Max(1.55 * RaisedBead(Pixel, Collar, 9.), 2.15 * RaisedBead(Pixel, Upper, 12.))
				+ FMath::Max(1.65 * RaisedBead(Pixel, Side, 12.), 1.45 * RaisedBead(Pixel, Waist, 11.));
			if (!DetailedTrim) return Flat - FVector::RightVector * (UnitsPerCentimeter * Chest * (PlateSwell + Edge));
			// Broad convex plates show at gameplay distance. Keep the shallow fold between them.
			const double SidePlate = FMath::Exp(-FMath::Square((FMath::Abs(P.X) - 10.) / 7.8)
				- FMath::Square((P.Z - 19.) / 11.2));
			const double Abdomen = FMath::Exp(-FMath::Square(P.X / 16.) - FMath::Square((P.Z - 1.) / 7.));
			const double Band = FMath::SmoothStep(90., 126., Pixel.Y) * (1. - FMath::SmoothStep(390., 430., Pixel.Y));
			const double Lip = 4.0 * Band * DetailedTrim->Lip(UV);
			// The outer edge of the upper shell sits over the lower panel, along the painted waist seam.
			const double Join = 294. + 32. * FMath::SmoothStep(38., 125., Pixel.X);
			const double ToJoin = Join - Pixel.Y;
			const double Overlap = FMath::SmoothStep(-7., 7., ToJoin) * (1. - FMath::SmoothStep(14., 59., ToJoin));
			const double Under = 1. - FMath::SmoothStep(0., 14., FMath::Abs(ToJoin + 12.));
			const double Height = FMath::Clamp(.76 * PlateSwell + 5.4 * SidePlate + Abdomen + 1.85 * Edge + Lip
				+ 3.35 * Overlap - 1.3 * Under, 0., 9.6);
			return Flat - FVector::RightVector * (UnitsPerCentimeter * Chest * Height);
		}

		const FVector2D Pixel = UV * 256.;
		// Follow the silver edging in the original front half of the atlas.
		static const FVector2D Collar[] = {{13., 163.}, {25., 158.}, {35., 149.}, {41., 142.}};
		static const FVector2D UpperPlate[] = {{14., 171.}, {25., 181.}, {40., 192.}, {50., 190.}, {56., 181.}};
		static const FVector2D LowerPlate[] = {{14., 217.}, {29., 229.}, {43., 239.}, {50., 236.}, {61., 227.}};
		const double Ribs = 2.1 * RaisedBead(Pixel, Collar, 7.) + 2.15 * RaisedBead(Pixel, UpperPlate, 8.)
			+ 2.0 * RaisedBead(Pixel, LowerPlate, 8.);
		return Flat - FVector::RightVector * (UnitsPerCentimeter * Chest * (PlateSwell + Ribs));
	}

	template <typename ShapeType>
	FProcMeshSection RefineSection(const FProcMeshSection& Source, double Scale, int32 Steps, ShapeType Shape, bool bUpdateNormals = true)
	{
		struct FSeam
		{
			FVector Offset = FVector::ZeroVector;
			FVector NormalDelta = FVector::ZeroVector;
			double Area = 0.;
			int32 Samples = 0;
		};
		TMap<FIntVector, FSeam> Seams;
		TArray<FIntVector> Keys;
		TArray<FVector> Rest;
		FProcMeshSection Result;
		Result.bSectionVisible = Source.bSectionVisible;
		constexpr int32 MaxSteps = 20;
		for (int32 Index = 0; Index + 2 < Source.ProcIndexBuffer.Num(); Index += 3)
		{
			const auto& A = Source.ProcVertexBuffer[Source.ProcIndexBuffer[Index]];
			const auto& B = Source.ProcVertexBuffer[Source.ProcIndexBuffer[Index + 1]];
			const auto& C = Source.ProcVertexBuffer[Source.ProcIndexBuffer[Index + 2]];
			const FVector EdgeX = B.Position - A.Position, EdgeY = C.Position - A.Position;
			const FVector2D UVX = B.UV0 - A.UV0, UVY = C.UV0 - A.UV0;
			int32 Grid[MaxSteps + 1][MaxSteps + 1];
			for (int32 I = 0; I <= Steps; ++I)
			{
				for (int32 J = 0; J <= Steps - I; ++J)
				{
					const double V = double(I) / Steps, W = double(J) / Steps, U = 1. - V - W;
					const FVector Flat = A.Position + V * EdgeX + W * EdgeY;
					FProcMeshVertex Vertex;
					Vertex.UV0 = A.UV0 + V * UVX + W * UVY;
					Vertex.Normal = (U * A.Normal + V * B.Normal + W * C.Normal).GetSafeNormal();
					Vertex.Position = Shape(Flat, Vertex.UV0, A, B, C, U, V, W);
					Vertex.Tangent = A.Tangent;
					Vertex.Color = (float(U) * A.Color.ReinterpretAsLinear() + float(V) * B.Color.ReinterpretAsLinear()
						+ float(W) * C.Color.ReinterpretAsLinear()).ToFColor(false);
					Grid[I][J] = Result.ProcVertexBuffer.Add(Vertex);
					Rest.Add(Flat);
					const FVector Quantized = Flat * (1000. / Scale);
					const FIntVector Key(FMath::RoundToInt(Quantized.X), FMath::RoundToInt(Quantized.Y), FMath::RoundToInt(Quantized.Z));
					Keys.Add(Key);
					auto& Seam = Seams.FindOrAdd(Key);
					Seam.Offset += Vertex.Position - Flat;
					++Seam.Samples;
				}
			}
			for (int32 I = 0; I < Steps; ++I)
			{
				for (int32 J = 0; J < Steps - I; ++J)
				{
					Result.ProcIndexBuffer.Append({uint32(Grid[I][J]), uint32(Grid[I + 1][J]), uint32(Grid[I][J + 1])});
					if (I + J + 1 < Steps)
						Result.ProcIndexBuffer.Append({uint32(Grid[I + 1][J]), uint32(Grid[I + 1][J + 1]), uint32(Grid[I][J + 1])});
				}
			}
		}
		// Match offsets at duplicated vertices along the atlas seams, keeping each UV intact.
		for (int32 Index = 0; Index < Rest.Num(); ++Index)
		{
			const auto& Seam = Seams.FindChecked(Keys[Index]);
			auto& Vertex = Result.ProcVertexBuffer[Index];
			Vertex.Position = Rest[Index] + Seam.Offset / Seam.Samples;
			Result.SectionLocalBox += Vertex.Position;
		}
		if (!bUpdateNormals) return Result;
		for (int32 Index = 0; Index < Result.ProcIndexBuffer.Num(); Index += 3)
		{
			const auto* Face = &Result.ProcIndexBuffer[Index];
			const auto& Vertices = Result.ProcVertexBuffer;
			const FVector Flat = FVector::CrossProduct(Rest[Face[1]] - Rest[Face[0]], Rest[Face[2]] - Rest[Face[0]]);
			const FVector Curve = FVector::CrossProduct(Vertices[Face[1]].Position - Vertices[Face[0]].Position,
				Vertices[Face[2]].Position - Vertices[Face[0]].Position);
			const FVector Delta = FVector::DotProduct(Flat, Vertices[Face[0]].Normal) < 0. ? Flat - Curve : Curve - Flat;
			for (int32 Corner = 0; Corner < 3; ++Corner)
			{
				auto& Seam = Seams.FindChecked(Keys[Face[Corner]]);
				Seam.NormalDelta += Delta;
				Seam.Area += Flat.Size();
			}
		}
		for (int32 Index = 0; Index < Rest.Num(); ++Index)
		{
			const auto& Seam = Seams.FindChecked(Keys[Index]);
			auto& Vertex = Result.ProcVertexBuffer[Index];
			if (Seam.Area > UE_SMALL_NUMBER)
				Vertex.Normal = (Vertex.Normal + Seam.NormalDelta / Seam.Area).GetSafeNormal();
		}
		return Result;
	}
}

int32 ACETenassaArmor::RefineChainmailDrape(UProceduralMeshComponent& Mesh, TConstArrayView<int32> Sections,
	int32 Part, float WorldScale)
{
	const bool bTorso = Part == TorsoPart;
	const bool bUpperArm = Part == 10 || Part == 13;
	const bool bForearm = Part == 11 || Part == 14;
	if ((!bTorso && !bUpperArm && !bForearm) || WorldScale <= 0.f) return 0;

	const FVector Up = Mesh.GetComponentTransform().InverseTransformVectorNoScale(FVector::UpVector).GetSafeNormal();
	const FVector Across = Mesh.GetComponentTransform().InverseTransformVectorNoScale(
		Mesh.GetOwner()->GetActorRightVector()).GetSafeNormal();
	FBox Bounds(ForceInit);
	double Bottom = TNumericLimits<double>::Max(), Top = -Bottom;
	for (int32 Index : Sections)
	{
		if (!Mesh.IsHighestDetailSection(Index)) continue;
		for (const auto& Vertex : Mesh.GetProcMeshSection(Index)->ProcVertexBuffer)
		{
			Bounds += Vertex.Position;
			const double Height = FVector::DotProduct(Vertex.Position, Up);
			Bottom = FMath::Min(Bottom, Height);
			Top = FMath::Max(Top, Height);
		}
	}
	if (!Bounds.IsValid || Top - Bottom < UE_SMALL_NUMBER) return 0;
	const FVector Center = Bounds.GetCenter();
	const double Units = WorldScale / 100.;
	auto Fold = [](double Height, double CenterHeight, double Width)
	{
		const double T = (Height - CenterHeight) / Width;
		return FMath::Exp(-T * T) - .50 * FMath::Exp(-FMath::Square(T - 1.30));
	};
	int32 Refined = 0;
	for (const int32 Index : Sections)
	{
		if (!Mesh.IsHighestDetailSection(Index)) continue;
		auto* Source = Mesh.GetProcMeshSection(Index);
		if (!Source || Source->bEnableCollision || Source->ProcIndexBuffer.IsEmpty()) continue;
		auto Drape = [&](FVector Flat, FVector2D, const auto&, const auto&, const auto&, double, double, double)
		{
			const FVector FromCenter = Flat - Center;
			const FVector Out = (FromCenter - Up * FVector::DotProduct(FromCenter, Up)).GetSafeNormal();
			const double T = (FVector::DotProduct(Flat, Up) - Bottom) / (Top - Bottom);
			const double Slant = FMath::Clamp(FVector::DotProduct(FromCenter, Across) / (22. * Units), -1., 1.);
			// Keep both ends anchored at the garment joins and taper each crease across the part.
			const double Ends = FMath::SmoothStep(.06, .22, T) * (1. - FMath::SmoothStep(.82, .97, T));
			double Depth;
			if (bTorso)
				Depth = 1.45 * Fold(T, .25 + .07 * Slant, .072) + 1.05 * Fold(T, .40 - .065 * Slant, .080);
			else if (bUpperArm)
				Depth = 1.20 * Fold(T, .30 + .14 * Slant, .108) + 1.25 * Fold(T, .74 - .11 * Slant, .102);
			else
				Depth = 1.40 * Fold(T, .72 + .12 * Slant, .103);
			return Flat + Out * (Units * Depth * Ends);
		};
		Mesh.SetProcMeshSection(Index, RefineSection(*Source, WorldScale, 7, Drape));
		++Refined;
	}
	return Refined;
}

UMaterialInstanceDynamic* ACETenassaArmor::Apply(UProceduralMeshComponent& Mesh, UACEDatSubsystem& Dat,
	uint32 MeshId, float WorldScale, bool bInterior, bool bEnclosed, bool bWear)
{
	const bool bEquippedShell = MeshId == ReawakenerTorso;
	if (MeshId != Breastplate && !bEquippedShell) return nullptr;
	const double Scale = WorldScale / 100.;
	for (int32 Slot = 0; Slot < Mesh.GetNumSections(); ++Slot)
	{
		const auto* Source = Mesh.GetProcMeshSection(Slot);
		if (!Mesh.IsHighestDetailSection(Slot) || !Source || Source->bEnableCollision || Source->ProcIndexBuffer.IsEmpty() ||
			Source->SectionLocalBox.GetSize().X < 1.) continue;
		if (bEquippedShell && (Source->SectionLocalBox.GetCenter().Y >= -3. * Scale ||
			Source->SectionLocalBox.GetSize().X < 32. * Scale)) continue;
		auto* Finish = Dat.CreateFacilityLightMaterial(Mesh.GetMaterial(Slot), UACEDatSubsystem::EFacilitySurface::Armor, &Mesh);
		if (!Finish) return nullptr;
		// Keep the equipped atlas and palette. Disable the Mosswart face treatment.
		Finish->SetScalarParameterValue(TEXT("FacilityMaskFinish"), 0.f);
	Finish->SetScalarParameterValue(TEXT("FacilityBreastplateFinish"), 1.f);
	Finish->SetScalarParameterValue(TEXT("FacilityReliefCm"), .26f);
		const bool bUseTrim = bEquippedShell;
		Finish->SetScalarParameterValue(TEXT("FacilityReawakenerPlates"), bUseTrim ? 1.f : 0.f);
		Finish->SetScalarParameterValue(TEXT("FacilitySpecular"), bUseTrim ? .58f : .55f);
		if (bUseTrim && bWear)
		{
			Finish->SetScalarParameterValue(TEXT("FacilityArmorWear"), ChestWear);
			Finish->SetScalarParameterValue(TEXT("FacilityPlateSheen"), 1.f);
		}
		Dat.UpdateWorldObjectLighting(Finish, bInterior, bEnclosed);
		const FArmorTrimMap Trim(bUseTrim ? Mesh.GetMaterial(Slot) : nullptr);
		const auto Plate = RefineSection(*Source, Scale, bUseTrim ? 20 : 12,
			[&](FVector Flat, FVector2D UV, const auto&, const auto&, const auto&, double, double, double)
			{
			return BreastplatePosition(Flat, UV, Scale, bEquippedShell, bUseTrim ? &Trim : nullptr);
			});
		Mesh.SetProcMeshSection(Slot, Plate);
		Mesh.SetMaterial(Slot, Finish);
		return Finish;
	}
	return nullptr;
}

namespace
{
FIntVector ContourKey(const FVector& P)
{
	return FIntVector(FMath::RoundToInt(P.X * 100.), FMath::RoundToInt(P.Y * 100.), FMath::RoundToInt(P.Z * 100.));
}

using FContourNormals = TMap<FIntVector, TArray<FVector>>;
using EMaridHeadDetail = ACETenassaArmor::EMaridHeadDetail;

FVector MaridHeadRelief(EMaridHeadDetail Detail, const FVector& Position, const FVector2D& UV)
{
	if (Detail == EMaridHeadDetail::Hair)
	{
		// The separate 0x080016A3 hair shell uses a vertical-flow atlas.
		// Raise the broad locks smoothly and taper them toward the tips.
		const double Flow = UV.X + .095 * FMath::Sin(3.5 * UV.Y + 1.5 * UV.X);
		const double Ridge = .5 + .5 * FMath::Cos(UE_TWO_PI * (5.2 * Flow + .78 * UV.Y));
		const double Tip = FMath::SmoothStep(-1., 9., Position.Z);
		const double Part = (1. - FMath::SmoothStep(3., 7., FMath::Abs(Position.X))) *
			FMath::SmoothStep(15., 21., Position.Z) * (1. - FMath::SmoothStep(-7., -3., Position.Y));
		const FVector Outward = FVector(Position.X, Position.Y - 1., .7 * (Position.Z - 10.)).GetSafeNormal();
		return Outward * ((.39 + .62 * Ridge * Ridge) * Tip * (1. - .84 * Part));
	}
	if (Detail == EMaridHeadDetail::Eyes)
	{
		// Both eyes use the same mapped stock atlas. Form the socket and
		// lids around its painted opening, keeping the original iris.
		const double Across = (UV.X - .61) / .21;
		const double Arc = FMath::Max(0., 1. - Across * Across);
		const double Height = UV.Y - .852;
		const double HalfOpening = .054 * Arc;
		const double Ends = 1. - FMath::SmoothStep(.66, 1.10, FMath::Abs(Across));
		const double Socket = 1. - FMath::SmoothStep(.012, .086, FMath::Abs(Height));
		const double Upper = 1. - FMath::SmoothStep(.009, .040, FMath::Abs(Height + HalfOpening));
		const double Lower = 1. - FMath::SmoothStep(.007, .035, FMath::Abs(Height - HalfOpening));
		const double Globe = Arc * (1. - FMath::SmoothStep(.0, FMath::Max(.001, HalfOpening), FMath::Abs(Height)));
		return FVector(0., -Ends * (-.29 * Socket + .57 * Upper + .39 * Lower + .29 * Globe), 0.);
	}
	return FVector::ZeroVector;
}

bool RefineYoroiContour(UProceduralMeshComponent& Mesh, int32 Section, double MaxOffset, const FContourNormals* SkinNormals,
	int32 Steps = 6, double Scale = 1., bool bVisibleOnly = true, EMaridHeadDetail Detail = EMaridHeadDetail::None)
{
	const bool bFace = SkinNormals != nullptr;
	const auto* Source = Mesh.GetProcMeshSection(Section);
	if (!Source || !Mesh.IsHighestDetailSection(Section) || Source->bEnableCollision ||
		Source->ProcIndexBuffer.Num() < 9 || (bVisibleOnly && !Source->bSectionVisible)) return false;

	FProcMeshSection Guide = *Source;
	TMap<FIntVector, uint32> PositionIds;
	for (const auto& V : Guide.ProcVertexBuffer)
	{
		const auto Point = ContourKey(V.Position);
		if (!PositionIds.Contains(Point)) PositionIds.Add(Point, uint32(PositionIds.Num()));
	}
	auto Edge = [&](const FVector& A, const FVector& B)
	{
		const uint32 First = PositionIds.FindChecked(ContourKey(A)), Second = PositionIds.FindChecked(ContourKey(B));
		return (uint64(FMath::Min(First, Second)) << 32) | FMath::Max(First, Second);
	};
	TMap<uint64, int32> EdgeUses;
	for (int32 I = 0; I + 2 < Guide.ProcIndexBuffer.Num(); I += 3)
	{
		for (int32 Corner = 0; Corner < 3; ++Corner)
		{
			const FVector& A = Guide.ProcVertexBuffer[Guide.ProcIndexBuffer[I + Corner]].Position;
			const FVector& B = Guide.ProcVertexBuffer[Guide.ProcIndexBuffer[I + (Corner + 1) % 3]].Position;
			++EdgeUses.FindOrAdd(Edge(A, B));
		}
	}
	if (SkinNormals)
	{
		// The face atlas has duplicated positions across its UV patches. Give
		// coincident skin vertices a continuous normal while retaining hard creases.
		for (auto& V : Guide.ProcVertexBuffer)
		{
			FVector Blended = V.Normal;
			for (const FVector& N : SkinNormals->FindChecked(ContourKey(V.Position)))
				Blended += N * (4. * FMath::SmoothStep(.12, .71, FVector::DotProduct(V.Normal, N)));
			V.Normal = Blended.GetSafeNormal();
		}
	}

	const auto Rounded = RefineSection(Guide, Scale, Steps,
		[&](FVector Flat, FVector2D UV, const FProcMeshVertex& A, const FProcMeshVertex& B,
			const FProcMeshVertex& C, double U, double V, double W)
		{
			const FVector NA = A.Normal.GetSafeNormal(), NB = B.Normal.GetSafeNormal(), NC = C.Normal.GetSafeNormal();
			const double Alignment = FMath::Min3(FVector::DotProduct(NA, NB), FVector::DotProduct(NA, NC), FVector::DotProduct(NB, NC));
			const double Curved = bFace ? FMath::SmoothStep(.05, .68, Alignment) : FMath::SmoothStep(.40, .82, Alignment);
			const FVector Offset = U * NA * FVector::DotProduct(A.Position - Flat, NA)
				+ V * NB * FVector::DotProduct(B.Position - Flat, NB)
				+ W * NC * FVector::DotProduct(C.Position - Flat, NC);
			double Pin = 1.;
			// Sections are refined independently. Preserve their shared boundaries
			// so face patches and adjacent armor pieces cannot pull apart.
			if (EdgeUses.FindChecked(Edge(B.Position, C.Position)) == 1) Pin = FMath::Min(Pin, U);
			if (EdgeUses.FindChecked(Edge(C.Position, A.Position)) == 1) Pin = FMath::Min(Pin, V);
			if (EdgeUses.FindChecked(Edge(A.Position, B.Position)) == 1) Pin = FMath::Min(Pin, W);
			const FVector Shape = Curved * Offset + Scale * MaridHeadRelief(Detail, Flat / Scale, UV);
			return Flat + (FMath::SmoothStep(0., Detail == EMaridHeadDetail::Hair ? .23 : .36, Pin) * Shape)
				.GetClampedToMaxSize(MaxOffset);
		}, !bFace || Detail == EMaridHeadDetail::Hair);
	Mesh.SetProcMeshSection(Section, Rounded);
	return true;
}
}

bool ACETenassaArmor::RefineYoroiContour(UProceduralMeshComponent& Mesh, int32 Section, double MaxOffset)
{
	return ::RefineYoroiContour(Mesh, Section, MaxOffset, nullptr);
}

int32 ACETenassaArmor::RefineYoroiFace(UProceduralMeshComponent& Mesh, TConstArrayView<int32> Sections)
{
	FContourNormals Normals;
	for (int32 Section : Sections)
		for (const auto& V : Mesh.GetProcMeshSection(Section)->ProcVertexBuffer)
			Normals.FindOrAdd(ContourKey(V.Position)).AddUnique(V.Normal);
	int32 Refined = 0;
	for (int32 Section : Sections) Refined += ::RefineYoroiContour(Mesh, Section, .54, &Normals);
	return Refined;
}

ACETenassaArmor::EMaridHeadDetail ACETenassaArmor::ClassifyMaridHeadSection(const FProcMeshSection& Section, float WorldScale)
{
	if (!Section.SectionLocalBox.IsValid || !FMath::IsFinite(WorldScale) || WorldScale <= UE_SMALL_NUMBER)
		return EMaridHeadDetail::None;
	const double Scale = WorldScale / 100.;
	const auto Min = Section.SectionLocalBox.Min / Scale;
	const auto Max = Section.SectionLocalBox.Max / Scale;
	// Exact stock GfxObj 0x01004802 is checked by the caller. Match the
	// independent hair shell and eye strip by their authored bounds.
	if (Min.Equals(FVector(-10.52, -12.33, -1.60), .10) && Max.Equals(FVector(10.52, 12.24, 24.01), .10))
		return EMaridHeadDetail::Hair;
	if (Min.Equals(FVector(-7.35, -11.07, 9.75), .10) && Max.Equals(FVector(7.35, -7.04, 14.88), .10))
		return EMaridHeadDetail::Eyes;
	return EMaridHeadDetail::None;
}

int32 ACETenassaArmor::RefineVendorContour(UProceduralMeshComponent& Mesh, TConstArrayView<int32> Sections,
	bool bHead, float WorldScale)
{
	const double Scale = WorldScale / 100.;
	if (!FMath::IsFinite(Scale) || Scale <= UE_SMALL_NUMBER) return 0;

	FContourNormals Normals;
	if (bHead)
	{
		for (int32 Slot : Sections)
			for (const auto& Vertex : Mesh.GetProcMeshSection(Slot)->ProcVertexBuffer)
				Normals.FindOrAdd(ContourKey(Vertex.Position)).AddUnique(Vertex.Normal);
	}

	int32 Refined = 0;
	for (int32 Slot : Sections)
	{
		const auto Detail = bHead ? ClassifyMaridHeadSection(*Mesh.GetProcMeshSection(Slot), WorldScale)
			: EMaridHeadDetail::None;
		const int32 Steps = Detail == EMaridHeadDetail::Eyes ? 8 : Detail == EMaridHeadDetail::Hair ? 4 : 3;
		const double MaxOffset = Detail == EMaridHeadDetail::Hair ? 1.55 : bHead ? .72 : 1.60;
		Refined += ::RefineYoroiContour(Mesh, Slot, Scale * MaxOffset,
			bHead ? &Normals : nullptr, Steps, Scale, /*bVisibleOnly*/ false, Detail);
	}
	return Refined;
}

int32 ACETenassaArmor::RefineOutfitPart(UProceduralMeshComponent& Mesh, uint32 MeshId, float WorldScale)
{
	if (MeshId == 0 || MeshId == 0x010001ECu || MeshId == ReawakenerTorso) return 0;
	const double Scale = WorldScale / 100.;
	int32 Changed = 0;
	for (int32 Slot = 0; Slot < Mesh.GetNumSections(); ++Slot)
	{
		const auto* Source = Mesh.GetProcMeshSection(Slot);
		if (!Source || !Mesh.IsHighestDetailSection(Slot) || Source->bEnableCollision ||
			Source->ProcIndexBuffer.Num() < 24 || Source->SectionLocalBox.GetSize().GetMax() < 6. * Scale) continue;
		const double MaxOffset = FMath::Min(1.4 * Scale, .075 * Source->SectionLocalBox.GetSize().GetMax());
		const auto Rounded = RefineSection(*Source, Scale, 5,
			[MaxOffset](FVector Flat, FVector2D, const FProcMeshVertex& A, const FProcMeshVertex& B,
				const FProcMeshVertex& C, double U, double V, double W)
			{
				// Project onto the authored tangent planes. Corners stay in place, including spikes and claws.
				const auto Delta = [Flat](const FProcMeshVertex& Point)
				{
					const FVector Normal = Point.Normal.GetSafeNormal();
					return Normal * FVector::DotProduct(Flat - Point.Position, Normal);
				};
				const FVector Offset = -.70 * (U * Delta(A) + V * Delta(B) + W * Delta(C));
				return Flat + Offset.GetClampedToMaxSize(MaxOffset);
			});
		Mesh.SetProcMeshSection(Slot, Rounded);
		++Changed;
	}
	return Changed;
}

bool ACETenassaArmor::IsReawakenerLimb(uint32 MeshId)
{
	return MeshId == 0x01002F5Bu || MeshId == 0x01002F5Du || MeshId == 0x01002F2Du || MeshId == 0x01002F2Au;
}

TArray<UMaterialInstanceDynamic*> ACETenassaArmor::ApplyOutfitWear(UProceduralMeshComponent& Mesh, UACEDatSubsystem& Dat,
	uint32 MeshId, bool bInterior, bool bEnclosed)
{
	// These meshes are the rigid upper-arm and forearm plates on the captured outfit.
	if (!IsReawakenerLimb(MeshId)) return {};
	TArray<UMaterialInstanceDynamic*> Finishes;
	for (int32 Slot = 0; Slot < Mesh.GetNumSections(); ++Slot)
	{
		const auto* Section = Mesh.GetProcMeshSection(Slot);
		if (!Section || !Mesh.IsHighestDetailSection(Slot) || Section->bEnableCollision) continue;
		auto* Finish = Dat.CreateFacilityLightMaterial(Mesh.GetMaterial(Slot), UACEDatSubsystem::EFacilitySurface::Armor, &Mesh);
		if (!Finish) continue;
		Finish->SetScalarParameterValue(TEXT("FacilityMaskFinish"), 0.f);
		Finish->SetScalarParameterValue(TEXT("FacilityBreastplateFinish"), 1.f);
		Finish->SetScalarParameterValue(TEXT("FacilityReawakenerPlates"), 1.f);
		Finish->SetScalarParameterValue(TEXT("FacilityReliefCm"), .26f);
		Finish->SetScalarParameterValue(TEXT("FacilitySpecular"), .48f);
		Finish->SetScalarParameterValue(TEXT("FacilityArmorWear"), .85f);
		Finish->SetScalarParameterValue(TEXT("FacilityPlateSheen"), 1.f);
		Dat.UpdateWorldObjectLighting(Finish, bInterior, bEnclosed);
		Mesh.SetMaterial(Slot, Finish);
		Finishes.Add(Finish);
	}
	return Finishes;
}

bool ACETenassaArmor::SaveAppearance(const FACEWorldObject& Object, const FString& File)
{
	const auto Appearance = FJsonObjectConverter::UStructToJsonObject(Object.Appearance);
	if (!Appearance.IsValid()) return false;
	const auto Root = MakeShared<FJsonObject>();
	Root->SetNumberField(TEXT("setup"), Object.SetupId);
	Root->SetObjectField(TEXT("appearance"), Appearance);
	FString Json;
	const auto Writer = TJsonWriterFactory<>::Create(&Json);
	if (!FJsonSerializer::Serialize(Root, Writer)) return false;
	IFileManager::Get().MakeDirectory(*FPaths::GetPath(File), true);
	return FFileHelper::SaveStringToFile(Json, *File);
}

bool ACETenassaArmor::LoadAppearance(FACEWorldObject& Object, const FString& File)
{
	FString Json;
	TSharedPtr<FJsonObject> Root;
	if (!FFileHelper::LoadFileToString(Json, *File) ||
		!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json), Root) || !Root.IsValid()) return false;
	int32 Setup = 0;
	const TSharedPtr<FJsonObject>* Appearance = nullptr;
	if (!Root->TryGetNumberField(TEXT("setup"), Setup) || Setup <= 0 ||
		!Root->TryGetObjectField(TEXT("appearance"), Appearance) || !Appearance || !Appearance->IsValid()) return false;
	if (!FJsonObjectConverter::JsonObjectToUStruct(Appearance->ToSharedRef(), &Object.Appearance)) return false;
	Object.SetupId = Setup;
	return true;
}
