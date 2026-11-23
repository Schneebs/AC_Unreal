#include "ACEFacilityShoulder.h"
#include "ACEDatSubsystem.h"
#include "Dat/ACESetupMeshBuilder.h"
#include "Dat/ACEDatTextureResolver.h"
#include "Engine/Texture2D.h"
#include "HAL/IConsoleManager.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "ImageCore.h"
#include "ImageUtils.h"
#include "Misc/Paths.h"

namespace
{
	TAutoConsoleVariable<int32> DeepBrow(TEXT("ace.FacilityMask.DeepBrow"), 1,
		TEXT("Mosswart left shoulder sculpt: 0 first sculpt, 1 overhanging brow (default), 2 subtle brow and cheek relief."));

	// Landmarks in the original 256 x 64 paint atlas. Both eyes share the same
	// profile mirrored about the bridge. Keep the back, perimeter and horn seats fixed.
	double FaceHeight(const FVector2D& UV)
	{
		const double X = FMath::Abs(UV.X-.5)*256., Y = UV.Y*64.;
		if (X >= 49. || Y <= 3. || Y >= 60.) return 0.;
		auto Lobe = [X,Y](double CenterX, double CenterY, double Width, double Height)
		{
			return FMath::Exp(-.5*(FMath::Square((X-CenterX)/Width)+FMath::Square((Y-CenterY)/Height)));
		};
		const double EyeLine = 36.0 - .08*(X-18.);
		const double BrowLine = 28.5 - .73*X + .012*X*X;
		const double Forehead = 1.25*Lobe(0.,15.,16.,8.) + 1.85*Lobe(15.,BrowLine,13.,3.7);
		const double Socket = -2.25*Lobe(18.,EyeLine,11.,6.);
		const double OrbitalRadius=FMath::Sqrt(FMath::Square((X-18.)/10.5)+FMath::Square((Y-EyeLine)/4.2));
		const double Eye = 1.4*Lobe(18.,EyeLine,6.5,2.8) + .62*FMath::Exp(-.5*FMath::Square((OrbitalRadius-1.)/.26));
		const double Cheek = 1.65*Lobe(26.,44.-.30*(X-22.),9.,4.3);
		const double Snout = 1.6*Lobe(0.,34.5,4.6,9.) + 2.45*Lobe(0.,44.,9.,4.);
		const double Mouth = -.85*Lobe(0.,51.,18.,1.8) + .95*Lobe(0.,55.,16.,3.);
		const double Feather = (1.-FMath::SmoothStep(36.,49.,X))*FMath::SmoothStep(3.,10.,Y)*(1.-FMath::SmoothStep(55.,60.,Y));
		return Feather*(Forehead+Socket+Eye+Cheek+Snout+Mouth);
	}

	// In the same atlas coordinates as FaceHeight, build a lip just above each
	// painted upper lid. Move it forward and slightly down over the recessed eye.
	FVector BrowOffset(const FVector2D& UV, const FVector& Normal)
	{
		const double X = FMath::Abs(UV.X - .5) * 256.;
		const double Y = UV.Y * 64.;
		if (X >= 38. || Y <= 12. || Y >= 48.) return FVector::ZeroVector;
		const double EyeX = X - 18.;
		const double EyeLine = 36. - .08 * EyeX;
		const double LipLine = EyeLine - 8.3 + .012 * FMath::Square(EyeX);
		const double Lip = FMath::Exp(-.5 * (FMath::Square(EyeX / 9.8) + FMath::Square((Y - LipLine) / 3.7)));
		const double Socket = FMath::Exp(-.5 * (FMath::Square(EyeX / 8.9) + FMath::Square((Y - EyeLine) / 4.3)));
		const double Edge = (1. - FMath::SmoothStep(30., 38., X)) * FMath::SmoothStep(12., 18., Y)
			* (1. - FMath::SmoothStep(42., 48., Y));
		return Edge * (Normal * (2.15 * Lip - 1.05 * Socket) - FVector::UpVector * (.45 * Lip));
	}

	// Shallow relief inside the painted face. Taper to zero at the eyes, bridge and temples.
	double InnerFaceRelief(const FVector2D& UV)
	{
		const double X = FMath::Abs(UV.X - .5) * 256.;
		const double Y = UV.Y * 64.;
		if (X <= 4. || X >= 30. || Y <= 12. || Y >= 55.) return 0.;
		auto Lobe = [X, Y](double CenterX, double CenterY, double Width, double Height)
		{
			return FMath::Exp(-.5 * (FMath::Square((X - CenterX) / Width) + FMath::Square((Y - CenterY) / Height)));
		};
		const double EyeLine = 36. - .08 * (X - 18.);
		const double CheekLine = 45. - .22 * (X - 20.);
		const double Brow = Lobe(16., EyeLine - 11., 8., 4.2);
		const double Cheek = Lobe(20., CheekLine, 8., 3.6);
		const double Hollow = Lobe(20., CheekLine + 5.6, 8., 2.8);
		const double Fade = FMath::SmoothStep(4., 10., X) * (1. - FMath::SmoothStep(22., 30., X))
			* FMath::SmoothStep(12., 18., Y) * (1. - FMath::SmoothStep(51., 55., Y))
			* FMath::SmoothStep(5., 8., FMath::Abs(Y - EyeLine));
		return Fade * (.65 * Brow + .35 * Cheek - .45 * Hollow);
	}

	void SculptFace(FProcMeshSection& Section, double AssetScale, int32 Profile)
	{
		struct FNormalChange { FVector AreaDelta = FVector::ZeroVector; double Area = 0.; };
		TMap<FIntVector,FNormalChange> Changes;
		TArray<FIntVector> Keys;
		TArray<FVector> Rest;
		for (auto& V : Section.ProcVertexBuffer)
		{
			Rest.Add(V.Position);
			// Weld only the normal calculation across the tessellated triangle and UV seams.
			const FVector Key = V.Position*(1000./AssetScale);
			Keys.Emplace(FMath::RoundToInt(Key.X),FMath::RoundToInt(Key.Y),FMath::RoundToInt(Key.Z));
			const double Front=FMath::SmoothStep(2.,6.,-V.Position.Y/AssetScale);
			FVector Offset = V.Normal * FaceHeight(V.UV0);
			if (Profile >= 1) Offset += BrowOffset(V.UV0, V.Normal);
			if (Profile >= 2) Offset.Y -= InnerFaceRelief(V.UV0);
			V.Position += AssetScale * Front * Offset;
		}
		for (int32 I=0; I<Section.ProcIndexBuffer.Num(); I+=3)
		{
			const auto* Id=&Section.ProcIndexBuffer[I];
			const auto& V=Section.ProcVertexBuffer;
			const FVector Before=FVector::CrossProduct(Rest[Id[1]]-Rest[Id[0]],Rest[Id[2]]-Rest[Id[0]]);
			const FVector After=FVector::CrossProduct(V[Id[1]].Position-V[Id[0]].Position,V[Id[2]].Position-V[Id[0]].Position);
			const FVector Delta=FVector::DotProduct(Before,V[Id[0]].Normal)<0. ? Before-After : After-Before;
			for (int32 K=0; K<3; ++K)
			{
				auto& Change=Changes.FindOrAdd(Keys[Id[K]]);
				Change.AreaDelta+=Delta;
				Change.Area+=Before.Size();
			}
		}
		Section.SectionLocalBox.Init();
		for (int32 I=0; I<Section.ProcVertexBuffer.Num(); ++I)
		{
			auto& V=Section.ProcVertexBuffer[I];
			const auto& Change=Changes.FindChecked(Keys[I]);
			if (Change.Area>UE_SMALL_NUMBER)
				V.Normal=(V.Normal+Change.AreaDelta/Change.Area).GetSafeNormal();
			Section.SectionLocalBox+=V.Position;
		}
	}

	FProcMeshSection BuildShell(const FProcMeshSection& Source, bool bRound, bool bSculpt, int32 Profile)
	{
		FProcMeshSection Result;
		const int32 Divisions = bSculpt ? 24 : 4;
		// Phong tessellation. Authored corners stay fixed, and each UV seam
		// keeps the interpolation of its own triangle. Shared edges use the
		// same positions and DAT normals on both sides of the seam.
		for (int32 T = 0; T+2 < Source.ProcIndexBuffer.Num(); T+=3)
		{
			const auto& A = Source.ProcVertexBuffer[Source.ProcIndexBuffer[T]];
			const auto& B = Source.ProcVertexBuffer[Source.ProcIndexBuffer[T+1]];
			const auto& C = Source.ProcVertexBuffer[Source.ProcIndexBuffer[T+2]];
			int32 Grid[25][25];
			for (int32 I = 0; I <= Divisions; ++I) for (int32 J = 0; J <= Divisions-I; ++J)
			{
				const double V = double(I)/Divisions, W = double(J)/Divisions, U = 1.-V-W;
				const FVector Flat = U*A.Position + V*B.Position + W*C.Position;
				auto Correction = [&](const FProcMeshVertex& P){ return P.Normal * FVector::DotProduct(Flat-P.Position, P.Normal); };
				FProcMeshVertex P;
				P.Position = bRound ? Flat - .55*(U*Correction(A) + V*Correction(B) + W*Correction(C)) : Flat;
				P.Normal = (U*A.Normal + V*B.Normal + W*C.Normal).GetSafeNormal();
				P.UV0 = U*A.UV0 + V*B.UV0 + W*C.UV0;
				P.Tangent = A.Tangent;
				const auto Color = float(U)*A.Color.ReinterpretAsLinear() + float(V)*B.Color.ReinterpretAsLinear() + float(W)*C.Color.ReinterpretAsLinear();
				P.Color = Color.ToFColor(false);
				Grid[I][J] = Result.ProcVertexBuffer.Add(P);
				Result.SectionLocalBox += P.Position;
			}
			for (int32 I = 0; I < Divisions; ++I) for (int32 J = 0; J < Divisions-I; ++J)
			{
				Result.ProcIndexBuffer.Append({uint32(Grid[I][J]),uint32(Grid[I+1][J]),uint32(Grid[I][J+1])});
				if (I+J+1 < Divisions)
					Result.ProcIndexBuffer.Append({uint32(Grid[I+1][J]),uint32(Grid[I+1][J+1]),uint32(Grid[I][J+1])});
			}
		}
		if (bSculpt) SculptFace(Result, Source.SectionLocalBox.GetSize().X/34.46, Profile);
		return Result;
	}
}

int32 FFacilityShoulderPreview::FindMatchingShell(UProceduralMeshComponent& Mesh, const FACEBuiltSetupPart& Part)
{
	if (Part.GfxObjId != MosswartHead) return INDEX_NONE;
	for (const auto& Shell : Part.Sections)
	{
		if (Shell.bCollisionOnly || Shell.IsEmpty() || Shell.SurfaceId != PaintedShell) continue;
		for (int32 Slot = 0; Slot < Mesh.GetNumSections(); ++Slot)
		{
			const auto* Draw = Mesh.GetProcMeshSection(Slot);
			if (!Mesh.IsHighestDetailSection(Slot) || !Draw || Draw->bEnableCollision ||
				Draw->ProcVertexBuffer.Num() != Shell.Vertices.Num() || Draw->ProcIndexBuffer.Num() != Shell.Triangles.Num()) continue;
			bool Matches = true;
			for (int32 I = 0; I < Shell.Vertices.Num() && Matches; ++I) Matches = Draw->ProcVertexBuffer[I].Position == Shell.Vertices[I];
			if (Matches) return Slot;
		}
	}
	return INDEX_NONE;
}

void FFacilityShoulderPreview::ApplyMatchingSculpt(UProceduralMeshComponent& Mesh, int32 Slot)
{
	if (const auto* Shell = Mesh.GetProcMeshSection(Slot); Shell && !Shell->bEnableCollision)
		Mesh.SetProcMeshSection(Slot, BuildShell(*Shell, true, true, 1));
}

TSharedPtr<FFacilityShoulderPreview> FFacilityShoulderPreview::Bind(UProceduralMeshComponent& Mesh, const FACEBuiltSetupPart& Part)
{
	const int32 Slot = FindMatchingShell(Mesh, Part);
	if (Slot == INDEX_NONE) return nullptr;
	auto ShoulderPreview = MakeShared<FFacilityShoulderPreview>();
	ShoulderPreview->Mesh = &Mesh;
	ShoulderPreview->Slot = Slot;
	ShoulderPreview->Original = *Mesh.GetProcMeshSection(Slot);
	DeepBrow.AsVariable()->OnChangedDelegate().AddSP(ShoulderPreview, &FFacilityShoulderPreview::OnBrowChanged);
	return ShoulderPreview;
}

UTexture2D* FFacilityShoulderPreview::GetHighResolutionPaint()
{
	static TWeakObjectPtr<UTexture2D> Cached;
	if (Cached.IsValid()) return Cached.Get();
	const FString Path=FPaths::ConvertRelativePathToFull(FPaths::ProjectDir()/TEXT("../tools/OneWallTest/MosswartMaskHD.png"));
	FImage Image;
	if (!FImageUtils::LoadImage(*Path,Image) || Image.SizeX!=2048 || Image.SizeY!=512 || Image.NumSlices!=1)
		return nullptr;
	Image.ChangeFormat(ERawImageFormat::BGRA8,EGammaSpace::sRGB);
	const TArray<FColor> Pixels(Image.AsBGRA8().GetData(),Image.SizeX*Image.SizeY);
	Cached=FACEDatTextureResolver::CreateTransientRgbaWithMips(Image.SizeX,Image.SizeY,Pixels,false,
		TA_Wrap,TA_Wrap,false,false,0,TF_Trilinear);
	return Cached.Get();
}

void FFacilityShoulderPreview::OnBrowChanged(IConsoleVariable*)
{
	if (bSculpted && !bPinnedApproved) SetShape(bRounded, true, false);
}

bool FFacilityShoulderPreview::SetShape(bool bRound, bool bSculpt, bool bApproved)
{
	auto* Part = Mesh.Get();
	auto* Current = Part && Slot >= 0 && Slot < Part->GetNumSections() ? Part->GetProcMeshSection(Slot) : nullptr;
	if (!Current || Current->bEnableCollision) return false;
	const int32 Profile = bApproved ? 1 : FMath::Clamp(DeepBrow.GetValueOnGameThread(), 0, 2);
	if (bSculpt && (Sculpted.ProcVertexBuffer.IsEmpty() || bCachedSculptRounded!=bRound || CachedProfile!=Profile))
	{
		Sculpted = BuildShell(Original,bRound,true,Profile);
		bCachedSculptRounded = bRound;
		CachedProfile = Profile;
	}
	if (!bSculpt && bRound && Rounded.ProcVertexBuffer.IsEmpty()) Rounded = BuildShell(Original,true,false,0);
	auto& Shape = bSculpt ? Sculpted : bRound ? Rounded : Original;
	Shape.bSectionVisible = Current->bSectionVisible;
	Part->SetProcMeshSection(Slot, Shape);
	bRounded = bRound;
	bSculpted = bSculpt;
	bPinnedApproved = bApproved;
	return true;
}

namespace
{
	TAutoConsoleVariable<int32> GeometryOnly(TEXT("ace.FacilityMask.GeometryOnly"), 1,
		TEXT("Full Mosswart set: 1 (default) uses the sculpt with each DAT material; 0 uses optional HD paint and finish."));
	FFacilityMaskLook FullSetLook()
	{
		return {true, true, GeometryOnly.GetValueOnGameThread() == 0};
	}
	constexpr const TCHAR* SoloControls = TEXT("Mask set | Turn the full set off with Shift+F3 to compare the left shoulder.");
}

void UACEFacilityMaskPreview::Reset()
{
	GeometryOnly.AsVariable()->OnChangedDelegate().RemoveAll(this);
	for (auto& Piece : Pieces) Piece = {};
	bSetActive = false;
	Dat.Reset();
}

void UACEFacilityMaskPreview::UpdateLighting(UACEDatSubsystem& InDat, bool bInterior, bool bEnclosed)
{
	if (!Dat.IsValid())
		GeometryOnly.AsVariable()->OnChangedDelegate().AddUObject(this, &UACEFacilityMaskPreview::OnGeometryOnlyChanged);
	Dat = &InDat;
	bInside = bInterior;
	bEnclosedCell = bEnclosed;
	for (const auto& Piece : Pieces)
		if (Piece.DetailMaterial) InDat.UpdateWorldObjectLighting(Piece.DetailMaterial, bInside, bEnclosedCell);
}

void UACEFacilityMaskPreview::Rebind(int32 PartIndex, UProceduralMeshComponent* Mesh, const FACEBuiltSetupPart* Part)
{
	for (int32 I = 0; I < UE_ARRAY_COUNT(PartIndices); ++I)
	{
		if (PartIndex != PartIndices[I]) continue;
		auto& Piece = Pieces[I];
		const auto Look = bSetActive ? FullSetLook() : Piece.Look;
		Piece = {};
		if (Mesh && Part) Piece.Shape = FFacilityShoulderPreview::Bind(*Mesh, *Part);
		if (Piece.Shape && (Look.bRounded || Look.bSculpted))
			Apply(Piece, Look, bSetActive);
		return;
	}
}

bool UACEFacilityMaskPreview::Apply(FFacilityMaskPiece& Piece, FFacilityMaskLook Look, bool bApproved)
{
	auto* Mesh = Piece.Shape ? Piece.Shape->Mesh.Get() : nullptr;
	if (!Mesh || !Dat.IsValid()) return false;
	const int32 Slot = Piece.Shape->Slot;
	auto* Original = Piece.OriginalMaterial ? Piece.OriginalMaterial.Get() : Mesh->GetMaterial(Slot);
	auto* Detail = Piece.DetailMaterial.Get();
	UTexture* Paint = nullptr;
	const bool bDetailMaterial = Look.bSculpted && (!bApproved || Look.bHD);
	if (bDetailMaterial)
	{
		if (!Original) return false;
		if (Look.bHD) Paint = FFacilityShoulderPreview::GetHighResolutionPaint();
		else Original->GetTextureParameterValue(TEXT("ACETexture"), Paint);
		if (!Paint) return false;
		if (!Detail) Detail = Dat->CreateFacilityLightMaterial(Original, UACEDatSubsystem::EFacilitySurface::Armor, this);
		if (!Detail) return false;
	}
	if (!Piece.Shape->SetShape(Look.bRounded, Look.bSculpted, bApproved)) return false;
	if (bDetailMaterial)
	{
		Detail->SetTextureParameterValue(TEXT("ACETexture"), Paint);
		Dat->UpdateWorldObjectLighting(Detail, bInside, bEnclosedCell);
		Mesh->SetMaterial(Slot, Detail);
		Piece.DetailMaterial = Detail;
		Piece.OriginalMaterial = Original;
	}
	else if (Piece.OriginalMaterial)
	{
		Mesh->SetMaterial(Slot, Original);
		Piece.DetailMaterial = nullptr;
		Piece.OriginalMaterial = nullptr;
	}
	Piece.Look = Look;
	return true;
}

FString UACEFacilityMaskPreview::ToggleSet()
{
	return SetFullSet(!bSetActive);
}

void UACEFacilityMaskPreview::OnGeometryOnlyChanged(IConsoleVariable*)
{
	if (bSetActive) SetFullSet(true);
}

FString UACEFacilityMaskPreview::SetFullSet(bool bEnable)
{
	const FFacilityMaskLook Target = bEnable ? FullSetLook() : FFacilityMaskLook{};
	FFacilityMaskLook Previous[UE_ARRAY_COUNT(PartIndices)];
	int32 Count = 0;
	for (int32 I = 0; I < UE_ARRAY_COUNT(PartIndices); ++I)
	{
		auto& Piece = Pieces[I];
		Previous[I] = Piece.Look;
		if (!Piece.Shape) continue;
		if (!Apply(Piece, Target, bEnable))
		{
			for (int32 J = 0; J < I; ++J)
				if (Pieces[J].Shape) Apply(Pieces[J], Previous[J], bSetActive);
			return TEXT("Mask set | Could not switch the equipped Mosswart pieces.");
		}
		++Count;
	}
	if (bEnable && !Count) return TEXT("Mask set | Equip the Mosswart mask look.");
	bSetActive = bEnable;
	if (!bEnable) return TEXT("Mosswart mask set | Stock DAT appearance");
	return FString::Printf(TEXT("Mosswart mask set | %s on %d/3 pieces"),
		Target.bHD ? TEXT("Approved HD") : TEXT("Sculpt with DAT paint"), Count);
}

FString UACEFacilityMaskPreview::ToggleShoulderTexture()
{
	if (bSetActive) return SoloControls;
	auto& Piece = Pieces[0];
	auto Look = Piece.Look;
	Look.bHD = !Look.bHD;
	Look.bSculpted = true;
	if (!Apply(Piece, Look, false)) return TEXT("Mask texture | Equip a compatible Mosswart left shoulder.");
	return Look.bHD ? TEXT("Left shoulder mask | High-resolution paint") : TEXT("Left shoulder mask | Original DAT paint");
}

FString UACEFacilityMaskPreview::ToggleShoulderDetail()
{
	if (bSetActive) return SoloControls;
	auto& Piece = Pieces[0];
	auto Look = Piece.Look;
	Look.bSculpted = !Look.bSculpted;
	Look.bHD = false;
	if (!Apply(Piece, Look, false)) return TEXT("Armor detail requires the three-face Mosswart Mask look.");
	return Look.bSculpted ? TEXT("Armor | Left shoulder sculpted face ON") : TEXT("Armor | Left shoulder surface detail OFF");
}

FString UACEFacilityMaskPreview::ToggleShoulderRounding()
{
	if (bSetActive) return SoloControls;
	auto& Piece = Pieces[0];
	auto Look = Piece.Look;
	Look.bRounded = !Look.bRounded;
	if (!Apply(Piece, Look, false)) return TEXT("Armor preview: equip the three-face Mosswart Mask look on your character.");
	return Look.bRounded ? TEXT("Armor preview: LEFT shoulder rounded. Right shoulder original.") : TEXT("Armor preview: LEFT shoulder original shape.");
}
