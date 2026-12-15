#include "ACESkyDomeActor.h"
#include "ACEGameEngine.h"
#include "Sky/ACELegionsSkyRenderer.h"
#include "Sky/ACESkyMotion.h"
#include "ACERuntimeOptions.h"
#include "ACETerrainPresenterComponent.h"
#include "GameFramework/GameModeBase.h"
#include "Personal/PersonalFarTerrainSubsystem.h"
#include "Async/Async.h"
#include "ACEProfiling.h"
#include "ACEDatSubsystem.h"
#include "ACEClientSubsystem.h"
#include "ACEPlayerController.h"
#include "ACESession.h"
#include "ACEScriptComponent.h"
#include "ACETypes.h"
#include "Dat/ACERetailGameTime.h"
#include "Dat/ACEDatTextureResolver.h"
#include "ProceduralMeshComponent.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Engine/ExponentialHeightFog.h"
#include "Components/ExponentialHeightFogComponent.h"
#include "Engine/DirectionalLight.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/LightComponent.h"
#include "Engine/SkyLight.h"
#include "Components/SkyLightComponent.h"
#include "Engine/World.h"
#include "Engine/GameInstance.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/Pawn.h"
#include "Camera/PlayerCameraManager.h"
#include "HAL/IConsoleManager.h"
#include "SceneInterface.h"
#include "UObject/UObjectIterator.h"
#include "Personal/PersonalSkyHorizon.h" // personal: sky-horizon
#include "Personal/PersonalFog.h" // personal: fog-distance

namespace
{
	TAutoConsoleVariable<float> CVarSkyFogUpdateHz(TEXT("ace.Sky.FogUpdateHz"),10.f,
		TEXT("World fog parameter update rate. 0 updates every frame; sky motion is always frame-rate independent."));
	/** Retail SkyObject.Properties bits (GameSky). */
	constexpr uint32 SkyProp_After = 0x1u;
	constexpr uint32 SkyProp_SkipUnderFog = 0x2u;
	constexpr uint32 SkyProp_Weather = 0x4u;
	constexpr uint32 SkyProp_NoWeatherZ = 0x8u;

	/** Retail weather objects sit at Z = -120 AC unless Properties&8. */
	constexpr float RetailWeatherZAc = -120.f;

	FQuat AcAxisAngleToUnreal(const FVector& AcAxis, float AngleRad)
	{
		const float Half = AngleRad * 0.5f;
		const FVector A = AcAxis.GetSafeNormal() * FMath::Sin(Half);
		return FACEPosition::AceQuatToUnreal(FMath::Cos(Half), A);
	}

	/** GameSky::CalcFrame — heading about Z, then rotation about −Y (BeginAngle→EndAngle). */
	FQuat CalcFrameQuat(float HeadingDeg, float RotationDeg)
	{
		// Frame::set_heading points AC +Y along (sin H, cos H, 0).
		// Compass bearings therefore turn clockwise about the AC +Z axis.
		const FQuat HeadingQ = AcAxisAngleToUnreal(FVector(0.f, 0.f, 1.f), FMath::DegreesToRadians(-HeadingDeg));
		const FQuat RotQ = AcAxisAngleToUnreal(FVector(0.f, -1.f, 0.f), FMath::DegreesToRadians(RotationDeg));
		// Frame::grotate pre-multiplies the heading by a world-axis rotation.
		return RotQ * HeadingQ;
	}

	bool IsRetailSkyShellGfx(uint32 GfxId)
	{
		return GfxId == 0x010015EEu || GfxId == 0x010015EFu
			|| GfxId == 0x010015F0u || GfxId == 0x010015F1u || GfxId == 0x010015F2u;
	}

	// Vertical direction cosine at the top of the feathered horizon.
	constexpr float HorizonFadeHeight = .18f;
	constexpr float ClearHorizonFadeHeight = .035f; // two degrees above eye level

	constexpr uint32 RetailSun = 0x01001348;
	constexpr uint32 RetailPrimaryMoon = 0x01001F6A;
	constexpr uint32 RetailSecondaryMoon = 0x01001F67;
	constexpr uint32 RetailStars = 0x010015EF;
	constexpr uint32 RetailOvercast = 0x01004C35;
	constexpr uint32 RetailSkyGlowScript = 0x330007DB;
	bool IsClearCloud(uint32 Gfx)
	{
		return Gfx == 0x01004C39 || Gfx == 0x01004C3A;
	}
	bool IsCloudDeck(const FACEDatSkyObject& Def)
	{
		return !(Def.Properties & (SkyProp_After | SkyProp_Weather)) &&
		       (!FMath::IsNearlyZero(Def.TexVelocityX) || !FMath::IsNearlyZero(Def.TexVelocityY));
	}
	bool IsRetailDayBackdrop(uint32 Gfx)
	{
		return Gfx != RetailStars && IsRetailSkyShellGfx(Gfx);
	}
	bool IsStockCloudDeck(uint32 Gfx)
	{
		// Other scrolling artwork (including server-specific night effects) is
		// independent of the cloud sheet supplied by the imported backdrop.
		return Gfx == 0x010015B6 || (Gfx >= RetailOvercast && Gfx <= 0x01004C3A);
	}
	bool UsesImportedCloudSheet(uint32 Gfx, bool HasRainDays, bool UseAC1DayColors)
	{
		// The standard AC2 option uses AC1's sparse clear-day cards. With the
		// AC1 backdrop, their coverage instead drives the imported cloud sheet.
		return IsStockCloudDeck(Gfx) && (UseAC1DayColors || !IsClearCloud(Gfx)) && (Gfx != RetailOvercast || HasRainDays);
	}
}

int32 AACESkyDomeActor::SlotDrawOrder(const FSkySlot& Slot)
{
	if (Slot.bAfterPass) return 2000+Slot.ObjectIndex;
	if (Slot.bWeather) return -900+Slot.ObjectIndex;
	// Keep the authored order within each layer, but atmospheric sheets must
	// composite over celestial cards. A planet's later DAT index otherwise
	// draws it in front of nearer moving clouds in Unreal's translucent pass.
	const bool Clouds=!FMath::IsNearlyZero(Slot.Def.TexVelocityX) || !FMath::IsNearlyZero(Slot.Def.TexVelocityY);
	return (Clouds ? -1000 : -2000)+Slot.ObjectIndex;
}

AACESkyDomeActor::AACESkyDomeActor()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.TickGroup = TG_PostUpdateWork;

	USceneComponent* Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	SetRootComponent(Root);

	WeatherScripts = CreateDefaultSubobject<UACEScriptComponent>(TEXT("WeatherScripts"));
}

void AACESkyDomeActor::BeginPlay()
{
	Super::BeginPlay();

	if (UWorld* World = GetWorld())
	{
		if (UGameInstance* GI = World->GetGameInstance())
		{
			DatSubsystem = GI->GetSubsystem<UACEDatSubsystem>();
			ClientSubsystem = GI->GetSubsystem<UACEClientSubsystem>();
		}
	}
	SnapToView();
}

void AACESkyDomeActor::SnapToView()
{
	UWorld* World = GetWorld();
	APlayerController* PC = World ? World->GetFirstPlayerController() : nullptr;
	if (!PC)
	{
		return;
	}
	FVector CamLoc = FVector::ZeroVector;
	bool bHaveCam = false;
	if (PC->PlayerCameraManager)
	{
		CamLoc = PC->PlayerCameraManager->GetCameraLocation();
		bHaveCam = !CamLoc.IsNearlyZero();
	}
	if (!bHaveCam)
	{
		FRotator Ignored;
		PC->GetPlayerViewPoint(CamLoc, Ignored);
		bHaveCam = !CamLoc.IsNearlyZero();
	}
	if (!bHaveCam)
	{
		if (AActor* View = PC->GetViewTarget())
		{
			CamLoc = View->GetActorLocation();
			bHaveCam = !CamLoc.IsNearlyZero();
		}
	}
	if (!bHaveCam)
	{
		if (APawn* Pawn = PC->GetPawn())
		{
			CamLoc = Pawn->GetActorLocation();
			bHaveCam = !CamLoc.IsNearlyZero();
		}
	}
	if (bHaveCam)
	{
		SetActorLocation(CamLoc);
	}
}

FLinearColor AACESkyDomeActor::ArgbToLinear(uint32 Argb)
{
	const FColor C(
		static_cast<uint8>((Argb >> 16) & 0xFF),
		static_cast<uint8>((Argb >> 8) & 0xFF),
		static_cast<uint8>(Argb & 0xFF),
		static_cast<uint8>((Argb >> 24) & 0xFF));
	return FLinearColor::FromSRGBColor(C);
}

int32 AACESkyDomeActor::PickDayGroup(const FACEDatRegionSky& Sky, double Ticks) const
{
	const int32 NumGroups = Sky.DayGroups.Num();
	if (NumGroups <= 0)
	{
		return INDEX_NONE;
	}
	// SkyDesc::CalcPresentDayGroup hashes GameTime's day and absolute portal year.
	const uint32 Seed = ACERetailGameTime::DaySeed(Ticks, Sky);
	const uint32 H = 0x6A42FDB2u * Seed - 0x7541E9AEu;
	const int32 Group = static_cast<int32>((static_cast<uint64>(H) * static_cast<uint64>(NumGroups)) >> 32);
	if (Group < 0 || Group >= NumGroups)
	{
		return 0;
	}
	return Group;
}

bool AACESkyDomeActor::BracketTimeOfDay(const TArray<FACEDatSkyTimeOfDay>& Keys, float DayFraction,
	int32& OutIdxA, int32& OutIdxB, float& OutAlpha)
{
	OutIdxA = INDEX_NONE;
	OutIdxB = INDEX_NONE;
	OutAlpha = 0.f;
	if (Keys.Num() == 0)
	{
		return false;
	}

	for (int32 i = 0; i < Keys.Num(); ++i)
	{
		if (Keys[i].Begin <= DayFraction)
		{
			OutIdxA = i;
		}
	}

	if (OutIdxA == INDEX_NONE)
	{
		// Before first key — wrap from previous day's last key (retail midnight wrap).
		OutIdxA = Keys.Num() - 1;
		OutIdxB = 0;
		const float SpanStart = Keys[OutIdxA].Begin - 1.f;
		const float Span = FMath::Max(KINDA_SMALL_NUMBER, Keys[OutIdxB].Begin - SpanStart);
		OutAlpha = FMath::Clamp((DayFraction - SpanStart) / Span, 0.f, 1.f);
		return true;
	}

	OutIdxB = (OutIdxA + 1) % Keys.Num();
	const float SpanEnd = (OutIdxB == 0) ? Keys[OutIdxB].Begin + 1.f : Keys[OutIdxB].Begin;
	const float Span = FMath::Max(KINDA_SMALL_NUMBER, SpanEnd - Keys[OutIdxA].Begin);
	OutAlpha = FMath::Clamp((DayFraction - Keys[OutIdxA].Begin) / Span, 0.f, 1.f);
	return true;
}

void AACESkyDomeActor::EndPlay(const EEndPlayReason::Type Reason)
{
	ResetImportedSky();
	Super::EndPlay(Reason);
}

void AACESkyDomeActor::ClearSky(bool KeepImported)
{
	// AC1 day groups and material caches rebuild independently of the imported DAT.
	if (!KeepImported) ResetImportedSky();
	else if (bImportedVisible)
	{
		ImportedSky->SetVisible(false);
		bImportedVisible=false;
		if (DatSubsystem) DatSubsystem->SetLandSky(nullptr,FLinearColor::Transparent,FLinearColor::White);
	}
	for (FSkySlot& Slot : Slots)
	{
		SyncSlotPes(Slot,false);
		DestroySlotMesh(Slot);
	}
	Slots.Reset();
	SlotMeshes.Reset();
	SlotMids.Reset();
	ActiveGroup = FACEDatSkyDayGroup();
	LastImportedTime = -1.f;
	bBuilt = false;
	BuiltSkyMeshFormat = 0;
	FogUpdateAccumulator = 0.f;
	LastFogDayFraction = -1.f;
	if (WeatherScripts)
	{
		WeatherScripts->StopAllEffects();
	}
	DestroyColorFillMesh();
}

void AACESkyDomeActor::DestroySlotMesh(FSkySlot& Slot)
{
	if (Slot.Mesh)
	{
		SlotMeshes.Remove(Slot.Mesh);
		Slot.Mesh->DestroyComponent();
		Slot.Mesh = nullptr;
	}
	for (UMaterialInstanceDynamic* Mid : Slot.Mids)
	{
		SlotMids.Remove(Mid);
	}
	Slot.Mids.Reset();
	Slot.SurfaceLighting.Reset();
	Slot.ActiveGfxId = 0;
	Slot.LocalBodyDirection = FVector::ZeroVector;
	Slot.LocalCloudTravel = FVector::ZeroVector;
	Slot.CloudTextureOpacity = 1.f;
	Slot.BodyTanHalfAngle = 0.;
}

void AACESkyDomeActor::DestroyColorFillMesh()
{
	if (ColorFillMesh)
	{
		ColorFillMesh->DestroyComponent();
		ColorFillMesh = nullptr;
	}
	if (HorizonMesh)
	{
		HorizonMesh->DestroyComponent();
		HorizonMesh = nullptr;
	}
	HorizonMid = nullptr;
	ColorFillMid = nullptr;
	LastFillColor = FLinearColor::Transparent;
}

void AACESkyDomeActor::EnsureColorFillMesh()
{
	if (ColorFillMesh || !DatSubsystem)
	{
		return;
	}
	UMaterialInterface* Base = DatSubsystem->EnsureAceSkyColorFillMaterialBase();
	if (!Base)
	{
		UE_LOG(LogTemp, Warning, TEXT("ACESky: color-fill material missing — sky backdrop skipped"));
		return;
	}

	auto MakeSkyMesh = [this](int32 Order)
	{
		auto* Mesh = NewObject<UProceduralMeshComponent>(this);
		Mesh->SetupAttachment(GetRootComponent());
		Mesh->SetCastShadow(false);
		Mesh->bUseAsOccluder = false;
		Mesh->bNeverDistanceCull = true;
		Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Mesh->SetGenerateOverlapEvents(false);
		Mesh->SetCanEverAffectNavigation(false);
		Mesh->SetReceivesDecals(false);
		Mesh->SetBoundsScale(8.f);
		Mesh->SetTranslucentSortPriority(Order);
		Mesh->RegisterComponent();
		return Mesh;
	};
	ColorFillMesh = MakeSkyMesh(-3000);
	HorizonMesh = MakeSkyMesh(-950);

	const float Half = WorldScale * FMath::Max(0.5f, SkyDistanceScale) * 1080.f;
	TArray<FVector> Verts;
	TArray<int32> Tris;
	TArray<FLinearColor> Colors;
	TArray<FVector> Norms;
	TArray<FVector2D> UVs;
	const FLinearColor Seed(0.7f, 0.75f, 0.9f, 1.f);
	constexpr int32 LatSegments = 10;
	constexpr int32 LonSegments = 20;
	for (int32 Lat = 0; Lat <= LatSegments; ++Lat)
	{
		const float V = static_cast<float>(Lat) / static_cast<float>(LatSegments);
		const float Theta = V * PI;
		const float SinTheta = FMath::Sin(Theta);
		const float CosTheta = FMath::Cos(Theta);
		for (int32 Lon = 0; Lon <= LonSegments; ++Lon)
		{
			const float U = static_cast<float>(Lon) / static_cast<float>(LonSegments);
			const float Phi = U * 2.f * PI;
			const FVector Dir(
				FMath::Sin(Phi) * SinTheta,
				FMath::Cos(Phi) * SinTheta,
				CosTheta);
			Verts.Add(Dir * Half);
			Norms.Add(Dir);
			Colors.Add(Seed);
			UVs.Add(FVector2D(U, V));
		}
	}
	for (int32 Lat = 0; Lat < LatSegments; ++Lat)
	{
		for (int32 Lon = 0; Lon < LonSegments; ++Lon)
		{
			const int32 I0 = Lat * (LonSegments + 1) + Lon;
			const int32 I1 = I0 + 1;
			const int32 I2 = I0 + LonSegments + 1;
			const int32 I3 = I2 + 1;
			Tris.Add(I0);
			Tris.Add(I2);
			Tris.Add(I1);
			Tris.Add(I1);
			Tris.Add(I2);
			Tris.Add(I3);
		}
	}
	ColorFillMesh->CreateMeshSection_LinearColor(0, Verts, Tris, Norms, UVs, Colors,
		TArray<FProcMeshTangent>(), false);
	ColorFillMid = UMaterialInstanceDynamic::Create(Base, this);
	ColorFillMid->SetScalarParameterValue(TEXT("OpacityMul"), 1.f);
	ColorFillMid->SetScalarParameterValue(TEXT("EmissiveStrength"), 1.f);
	ColorFillMid->SetVectorParameterValue(TEXT("FillColor"), Seed);
	ColorFillMesh->SetMaterial(0, ColorFillMid);

	// Where no more landblocks exist, continue the fully fogged land color
	// below the horizon. Only draw the lower hemisphere and its feathered rim.
	const int32 FirstHorizonIndex = (LatSegments / 2 - 2) * LonSegments * 6;
	Tris.RemoveAt(0,FirstHorizonIndex);
	HorizonMesh->CreateMeshSection_LinearColor(0, Verts, Tris, Norms, UVs, Colors,
		TArray<FProcMeshTangent>(), false);
	HorizonMid = UMaterialInstanceDynamic::Create(Base,this);
	HorizonMid->SetScalarParameterValue(TEXT("HorizonFalloff"),1.f / HorizonFadeHeight);
	HorizonMid->SetScalarParameterValue(TEXT("EmissiveStrength"),1.f);
	HorizonMid->SetVectorParameterValue(TEXT("FillColor"),Seed);
	HorizonMesh->SetMaterial(0,HorizonMid);
	UE_LOG(LogTemp, Log,
			TEXT("ACESky: color-fill sphere verts=%d half=%.0f (fog-color backdrop)"),
		Verts.Num(), Half);
}

void AACESkyDomeActor::UpdateColorFill(const FLinearColor& Color)
{
	if (!ColorFillMesh)
	{
		EnsureColorFillMesh();
	}
	if (!ColorFillMesh || !ColorFillMid)
	{
		return;
	}
	FLinearColor Fill = Color;
	Fill.A = 1.f;
	if (LastFillColor.Equals(Fill, 0.0002f))
	{
		return;
	}
	LastFillColor = Fill;
	ColorFillMid->SetVectorParameterValue(TEXT("FillColor"), Fill);
	ColorFillMid->SetScalarParameterValue(TEXT("EmissiveStrength"), 1.f);
	static double LastTintLogSec = 0.0;
	const double NowSec = FPlatformTime::Seconds();
	if (NowSec - LastTintLogSec >= 30.0)
	{
		LastTintLogSec = NowSec;
		UE_LOG(LogTemp, Verbose,
			TEXT("ACESky: color-fill tint R=%.2f G=%.2f B=%.2f"), Fill.R, Fill.G, Fill.B);
	}
}

void AACESkyDomeActor::RebuildSlotMesh(FSkySlot& Slot, uint32 GfxId)
{
	if (GfxId == 0 || !DatSubsystem)
	{
		DestroySlotMesh(Slot);
		return;
	}

	const float ShellScale = WorldScale * FMath::Max(0.5f, SkyDistanceScale);
	// Weather curtains use their native dimensions around the viewer.
	const float BuildScale = (Slot.bWeather || Slot.bAfterPass) ? WorldScale : ShellScale;
	const auto Built = DatSubsystem->GetOrBuildSetupMeshShared(GfxId, BuildScale);
	if (!Built || Built->IsEmpty())
	{
		// DAT placeholder Setups (e.g. 0x02000714 → null GfxObj 0x010001EC) are intentional
		// empty sky slots. Still stamp ActiveGfxId so UpdateSky does not rebuild every tick.
		if (Slot.ActiveGfxId != GfxId)
		{
			UE_LOG(LogTemp, Verbose,
				TEXT("ACESky: gfx 0x%08X has no drawable geometry (placeholder — skipped)"), GfxId);
		}
		DestroySlotMesh(Slot);
		Slot.ActiveGfxId = GfxId;
		return;
	}

	DestroySlotMesh(Slot);

	FACEDatTextureResolver* Resolver = DatSubsystem->GetTextureResolver();
	UProceduralMeshComponent* Mesh = NewObject<UProceduralMeshComponent>(this);
	Mesh->SetupAttachment(GetRootComponent());
	Mesh->RegisterComponent();
	Mesh->SetCastShadow(false);
	Mesh->bCastDynamicShadow = false;
	Mesh->bCastStaticShadow = false;
	Mesh->bCastFarShadow = false;
	Mesh->bCastInsetShadow = false;
	Mesh->bCastContactShadow = false;
	Mesh->bCastVolumetricTranslucentShadow = false;
	Mesh->bUseAsOccluder = false;
	Mesh->bNeverDistanceCull = true;
	Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Mesh->SetCanEverAffectNavigation(false);
	Mesh->bUseAsyncCooking = false;
	Mesh->SetReceivesDecals(false);
	Mesh->bAffectDistanceFieldLighting = false;
	Mesh->bAffectDynamicIndirectLighting = false;
	Mesh->SetBoundsScale(Slot.bWeather ? 4.f : 8.f);

	// Before-pass: behind other translucents; depth test vs opaque world.
	// The outdoor after-pass composites over the landscape.
	Mesh->SetTranslucentSortPriority(SlotDrawOrder(Slot));

	if (Slot.bForceWeatherZ)
	{
		FVector Location = GetActorLocation();
		Location.Z = RetailWeatherZAc * WorldScale - GetWorld()->OriginLocation.Z;
		Mesh->SetWorldLocation(Location);
	}

	int32 SectionIndex = 0;
	ACESkyMotion::FUVBasis CloudBasis;

	for (const FACEBuiltSetupPart& Part : Built->Parts)
	{
		for (const FACEBuiltMeshSection& Sec : Part.Sections)
		{
			if (Sec.IsEmpty() || Sec.bFullyTransparent || Sec.bCollisionOnly)
			{
				continue;
			}

			bool bAdditive = false;
			bool bSoftAlpha = false;
			bool bClipMap = false;
			UTexture2D* Tex = nullptr;
			const bool bScrolls = !FMath::IsNearlyZero(Slot.Def.TexVelocityX)
				|| !FMath::IsNearlyZero(Slot.Def.TexVelocityY);

			TArray<FVector> Verts = Sec.Vertices;
			TArray<FVector> Norms = Sec.Normals;
			TArray<FVector2D> UVs = Sec.UVs;
			TArray<FLinearColor> Colors = Sec.VertexColors;
			TArray<int32> Triangles = Sec.Triangles;
			for (int32 v = 0; v < Verts.Num(); ++v)
			{
				Verts[v] = Part.BindTransform.TransformPosition(Verts[v]);
				Norms[v] = Part.BindTransform.TransformVectorNoScale(Norms[v]).GetSafeNormal();
			}
			PersonalSkyHorizon::ExtendSection(GfxId, Verts, Triangles, Norms, UVs, Colors); // personal: sky-horizon
			if (IsCloudDeck(Slot.Def) && UVs.Num() == Verts.Num())
				CloudBasis.Consider(Verts, UVs, Triangles);

			// GameSky draws the authored polygons in DAT order without depth writes.
			// The shared builder already converts winding. Reversing it here exposes
			// the far walls; projecting the cloud cards onto a sphere bends the horizon.
			const bool bSkyShell = !Slot.bWeather && IsRetailSkyShellGfx(GfxId);
			const bool bCloudLayer = bScrolls && !bSkyShell && !Slot.bWeather;
			const bool bNeedWrap = bCloudLayer || (Slot.bWeather && bScrolls) || GfxId == 0x010015EFu;

			FACEDatDecodedSurface Decoded;
			if (Resolver && Sec.SurfaceId != 0)
			{
				if (Resolver->ResolveSurface(Sec.SurfaceId, Decoded))
				{
					bAdditive = Decoded.bAdditive && !(Decoded.bClipMap && Decoded.bSurfaceTranslucent);
					bSoftAlpha = Decoded.bUsesAlpha || Decoded.bSurfaceTranslucent;
					bClipMap = Decoded.bClipMap;
					// The stock fair-weather cards each use one surface. Their
					// opacity keys are identical at noon, but their texture masks differ.
					if (bCloudLayer && IsStockCloudDeck(GfxId) && GfxId != RetailOvercast &&
						!Decoded.Pixels.IsEmpty())
					{
						uint64 AlphaSum = 0;
						for (const FColor& Pixel : Decoded.Pixels) AlphaSum += Pixel.A;
						Slot.CloudTextureOpacity = float(double(AlphaSum) / (255.0 * Decoded.Pixels.Num()));
					}
				}
				Tex = Resolver->GetOrCreateSkyUTexture(Sec.SurfaceId, DatSubsystem, bNeedWrap);
			}
			// ACEPolygonMeshBuilder already converts DAT winding and emits authored backs.
			// Reorienting those triangles toward the origin reverses Unreal's front faces
			// and culls the rain cylinder when viewed from inside.

			// Starfield is authored SrcAlpha/InvSrcAlpha: its black background replaces
			// the day shell at night. An additive override leaked the multicolor dome.

			if (!Tex)
			{
				// Vertex colors were already sampled from the DAT surface in the setup
				// cook. Draw the authored cube — do not tessellate/spherize (that made
				// the aurora-curtain sky). Skip empty geometry.
				if (Triangles.Num() < 3 || Verts.Num() < 3)
				{
					UE_LOG(LogTemp, Warning,
						TEXT("ACESky: gfx 0x%08X surface 0x%08X has no texture and no verts — skipped"),
						GfxId, Sec.SurfaceId);
					continue;
				}
				UE_LOG(LogTemp, Warning,
					TEXT("ACESky: gfx 0x%08X surface 0x%08X using vertex-color cube (no UTexture)"),
					GfxId, Sec.SurfaceId);
				if (Colors.Num() != Verts.Num())
				{
					Colors.SetNum(Verts.Num());
					for (FLinearColor& C : Colors)
					{
						C = FLinearColor::White;
					}
				}
				Mesh->CreateMeshSection_LinearColor(SectionIndex, Verts, Triangles, Norms, UVs,
					Colors, TArray<FProcMeshTangent>(), /*bCreateCollision*/ false);
				if (UMaterialInterface* VcBase = DatSubsystem->EnsureAceSkyVertexColorMaterialBase())
				{
					UMaterialInstanceDynamic* Mid = UMaterialInstanceDynamic::Create(VcBase, this);
					Mid->SetScalarParameterValue(TEXT("OpacityMul"), 1.f);
					Mid->SetScalarParameterValue(TEXT("DiffuseStrength"), 1.f);
					Mid->SetScalarParameterValue(TEXT("EmissiveStrength"), 1.f);
					Mid->SetVectorParameterValue(TEXT("UVOffset"), FLinearColor(0.f, 0.f, 0.f, 0.f));
					Mesh->SetMaterial(SectionIndex, Mid);
					Slot.Mids.Add(Mid);
					Slot.SurfaceLighting.Add(FVector3f(Decoded.Luminosity, Decoded.Diffuse,
						(Slot.bWeather || (Decoded.bAdditive && !bAdditive)) && Decoded.bSurfaceTranslucent ? 1.f - Decoded.Translucency : 1.f));
					SlotMids.Add(Mid);
					++SectionIndex;
				}
				else
				{
					UE_LOG(LogTemp, Warning,
						TEXT("ACESky: gfx 0x%08X vertex-color material missing — skipped section (avoids pink PMC)"),
						GfxId);
					Mesh->ClearMeshSection(SectionIndex);
				}
				continue;
			}

			// The after-sky cell draws after the landscape with DEPTHTEST_ALWAYS.
			UMaterialInterface* Base = nullptr;
			const bool bDayCube = bSkyShell && GfxId != 0x010015EFu && !bAdditive;

			if (Slot.bWeather && Slot.bAfterPass && !bDayCube)
			{
				Base = bAdditive
					? DatSubsystem->EnsureAceWeatherAdditiveMaterialBase()
					: DatSubsystem->EnsureAceWeatherTranslucentMaterialBase();
			}
			else if (bAdditive)
			{
				Base = DatSubsystem->EnsureAceSkyAdditiveMaterialBase();
			}
			else if (bNeedWrap)
			{
				Base = DatSubsystem->EnsureAceSkyTranslucentWrapMaterialBase();
			}
			else
			{
				Base = DatSubsystem->EnsureAceSkyTranslucentMaterialBase();
			}
			if (!Base)
			{
				Base = DatSubsystem->EnsureAceSkyVertexColorMaterialBase();
			}
			if (!Base)
			{
				UE_LOG(LogTemp, Warning,
					TEXT("ACESky: gfx 0x%08X surface 0x%08X has no sky material — skipped (avoids pink PMC)"),
					GfxId, Sec.SurfaceId);
				continue;
			}
			Mesh->CreateMeshSection_LinearColor(SectionIndex, Verts, Triangles, Norms, UVs,
				Colors, TArray<FProcMeshTangent>(), /*bCreateCollision*/ false);
			{
				UMaterialInstanceDynamic* Mid = UMaterialInstanceDynamic::Create(Base, this);
				Mid->SetTextureParameterValue(TEXT("ACETexture"), Tex);
				// A few retail glow images have faint nonblack edge texels. Fade
				// only their outer border; tiled stars/cloud layers keep wrapping.
				Mid->SetScalarParameterValue(TEXT("SkyCardEdgeFade"),bAdditive && !bNeedWrap ? 1.f : 0.f);
				Mid->SetScalarParameterValue(TEXT("SkyAlphaTestReference"), bClipMap && !Decoded.bSurfaceTranslucent ? Decoded.AlphaTestReference : 0.f);
				Mid->SetScalarParameterValue(TEXT("OpacityMul"), 1.f);
				Mid->SetScalarParameterValue(TEXT("DiffuseStrength"), 1.f);
				Mid->SetScalarParameterValue(TEXT("EmissiveStrength"), 1.f);
				Mid->SetVectorParameterValue(TEXT("UVOffset"), FLinearColor(0.f, 0.f, 0.f, 0.f));
				Mesh->SetMaterial(SectionIndex, Mid);
				Slot.Mids.Add(Mid);
				Slot.SurfaceLighting.Add(FVector3f(Decoded.Luminosity, Decoded.Diffuse,
					(Slot.bWeather || (Decoded.bAdditive && !bAdditive)) && Decoded.bSurfaceTranslucent ? 1.f - Decoded.Translucency : 1.f));
				SlotMids.Add(Mid);
			}
			if (bDayCube && SectionIndex == 0)
			{
				int32 MeanR = 0, MeanG = 0, MeanB = 0, MeanA = 0;
				const int32 NPix = Decoded.Pixels.Num();
				if (NPix > 0)
				{
					int64 SumR = 0, SumG = 0, SumB = 0, SumA = 0;
					for (const FColor& C : Decoded.Pixels)
					{
						SumR += C.R; SumG += C.G; SumB += C.B; SumA += C.A;
					}
					MeanR = static_cast<int32>(SumR / NPix);
					MeanG = static_cast<int32>(SumG / NPix);
					MeanB = static_cast<int32>(SumB / NPix);
					MeanA = static_cast<int32>(SumA / NPix);
				}
				UE_LOG(LogTemp, Log,
					TEXT("ACESky: day-dome gfx=0x%08X surf=0x%08X %s tex=%dx%d softA=%d meanRGBA=%d,%d,%d,%d"),
					GfxId, Sec.SurfaceId,
					TEXT("authored sky"),
					Tex->GetSizeX(), Tex->GetSizeY(), bSoftAlpha ? 1 : 0,
					MeanR, MeanG, MeanB, MeanA);
			}
			++SectionIndex;
		}
	}

	Slot.Mesh = Mesh;
	Slot.ActiveGfxId = GfxId;
	Slot.LocalCloudTravel = CloudBasis.Travel(FVector2D(Slot.Def.TexVelocityX, Slot.Def.TexVelocityY));
	if (GfxId == RetailSun || GfxId == RetailPrimaryMoon)
	{
		Slot.LocalBodyDirection = Mesh->CalcBounds(FTransform::Identity).Origin.GetSafeNormal();
		if (GfxId == RetailPrimaryMoon)
			if (const auto* Disc = Mesh->GetProcMeshSection(0))
			{
				TArray<FVector> Positions;
				TArray<int32> Indices;
				for (const auto& V : Disc->ProcVertexBuffer) Positions.Add(V.Position);
				for (uint32 Index : Disc->ProcIndexBuffer) Indices.Add(Index);
				const auto Shape = ACESkyMotion::FBodyShape::Measure(Positions,Indices);
				Slot.LocalBodyDirection = Shape.Center.GetSafeNormal();
				Slot.BodyTanHalfAngle = Shape.TanHalfAngle;
			}
	}
	SlotMeshes.Add(Mesh);
}

bool AACESkyDomeActor::TryBuild()
{
	SnapToView();
	if ((ClientSubsystem && !ClientSubsystem->HasGameTime()) || !DatSubsystem || !DatSubsystem->IsDatReady())
	{
		return false;
	}

	const FACEDatRegionSky* Sky = DatSubsystem->GetRegionSkyInfo();
	if (!Sky || !Sky->bValid)
	{
		return false;
	}

	const double Ticks = ClientSubsystem ? ClientSubsystem->GetGameTimeTicks() : 0.0;
	const int32 DayNumber = ClientSubsystem ? ClientSubsystem->GetGameDayNumber() : 0;
	const int32 GroupIdx = PickDayGroup(*Sky, Ticks);
	if (GroupIdx == INDEX_NONE)
	{
		return false;
	}

	ActiveGroup = Sky->DayGroups[GroupIdx];
	BuiltDayNumber = DayNumber;
	CalendarDay = ACERetailGameTime::DaySeed(Ticks, *Sky);
	const int32 Stars = ActiveGroup.Objects.IndexOfByPredicate([](const FACEDatSkyObject& O)
		{ return O.DefaultGfxObjectId == RetailStars; });
	// Read the four ends of the two star-field fades once per server day.
	// Older/custom regions without these keys retain the retail calendar defaults.
	FVector4f Bounds(-1.f,-1.f,-1.f,-1.f);
	for (const auto& Key : ActiveGroup.TimesOfDay)
	{
		const auto* R = Key.Replaces.FindByPredicate([Stars](const auto& Entry){ return Entry.ObjectIndex == Stars; });
		if (!R) continue;
		if (R->Transparent == 0.f && Bounds.Y < 0.f) Bounds.X = Key.Begin;
		if (R->Transparent == 100.f)
		{
			if (Bounds.Y < 0.f) Bounds.Y = Key.Begin;
			Bounds.Z = Key.Begin;
		}
		if (R->Transparent == 0.f && Bounds.Z >= 0.f && Bounds.W < 0.f) Bounds.W = Key.Begin;
	}
	Twilight = Bounds.X >= 0.f && Bounds.X < Bounds.Y && Bounds.Y < Bounds.Z && Bounds.Z < Bounds.W
		? Bounds : FVector4f(.16f,.27f,.84f,.96f);

	UE_LOG(LogTemp, Log,
		TEXT("ACESky: day=%d group=%d/%d name='%s' chance=%.3f ticks=%.0f frac=%.3f"),
		DayNumber, GroupIdx, Sky->DayGroups.Num(), *ActiveGroup.DayName, ActiveGroup.ChanceOfOccur,
		Ticks,
		ClientSubsystem ? ClientSubsystem->GetGameDayFraction(0.5f) : 0.5f);

	if (WeatherScripts)
	{
		WeatherScripts->InitializeForEnvironment(WorldScale);
		// A lightning pulse lasts only one particle update. Request its material
		// as the forecast loads so the first pulse can use the compiled shader.
		if (ActiveGroup.Objects.ContainsByPredicate([](const FACEDatSkyObject& Def)
			{ return Def.DefaultPesObjectId && (Def.Properties & SkyProp_After); }))
			DatSubsystem->EnsureAceWeatherAdditiveMaterialBase();
	}

	BuildSkySlots();
	bBuilt = Slots.Num() > 0;
	if (bBuilt)
	{
		BuiltSkyMeshFormat = SkyMeshFormatVersion;
		bBuiltClassic = ACERuntimeOptions::ClassicRendering();
		AppliedSkyMaterialGeneration = DatSubsystem ? DatSubsystem->GetSkyMaterialGeneration() : AppliedSkyMaterialGeneration;
		EnsureColorFillMesh();
		UE_LOG(LogTemp, Log,
			TEXT("ACESky: retail GameSky build '%s' — %d slots, day %d, fmt %d, scale=%.1f"),
			*ActiveGroup.DayName, Slots.Num(), BuiltDayNumber, BuiltSkyMeshFormat,
			WorldScale * SkyDistanceScale);
	}
	return bBuilt;
}

void AACESkyDomeActor::BuildSkySlots()
{
	// SkyDesc indexes every slot. A time-of-day key can supply the only
	// artwork for a slot whose default GFX and particle script are both zero.
	Slots.Reserve(ActiveGroup.Objects.Num());
	for (int32 ObjIdx = 0; ObjIdx < ActiveGroup.Objects.Num(); ++ObjIdx)
	{
		const FACEDatSkyObject& Def = ActiveGroup.Objects[ObjIdx];

		FSkySlot Slot;
		Slot.Def = Def;
		Slot.ObjectIndex = ObjIdx;
		Slot.PesScriptId = Def.DefaultPesObjectId;
		Slot.bAfterPass = (Def.Properties & SkyProp_After) != 0;
		Slot.bWeather = (Def.Properties & SkyProp_Weather) != 0;
		Slot.bForceWeatherZ = Slot.bWeather && (Def.Properties & SkyProp_NoWeatherZ) == 0;

		if (Def.DefaultGfxObjectId != 0 && (!ImportedSky || !IsRetailSkyShellGfx(Def.DefaultGfxObjectId)))
		{
			RebuildSlotMesh(Slot, Def.DefaultGfxObjectId);
		}

		UE_LOG(LogTemp, Verbose,
			TEXT("ACESky: obj[%d] gfx=0x%08X pes=0x%08X props=0x%X after=%d weather=%d zfix=%d"),
			ObjIdx, Def.DefaultGfxObjectId, Def.DefaultPesObjectId, Def.Properties,
			Slot.bAfterPass ? 1 : 0, Slot.bWeather ? 1 : 0, Slot.bForceWeatherZ ? 1 : 0);

		Slots.Add(MoveTemp(Slot));
	}
}

void AACESkyDomeActor::ResolveCelestialState(float DayFraction, int32 IdxA, int32 IdxB, float Alpha,
	int32 ObjIndex, const FACEDatSkyObject& Def, FCelestialState& Out) const
{
	Out = FCelestialState();
	Out.GfxId = Def.DefaultGfxObjectId;

	const bool bTimed = Def.BeginTime != Def.EndTime;
	// SkyDesc::GetSky uses an exclusive interval, or an always-visible object
	// when both times match. Replacement records can supply a different mesh.
	Out.bVisible = !bTimed || (DayFraction > Def.BeginTime && DayFraction < Def.EndTime);
	Out.RotationDeg = bTimed
		? FMath::Lerp(Def.BeginAngle,Def.EndAngle,(DayFraction-Def.BeginTime)/(Def.EndTime-Def.BeginTime))
		: Def.BeginAngle;

	const TArray<FACEDatSkyTimeOfDay>& Keys = ActiveGroup.TimesOfDay;
	if (!Keys.IsValidIndex(IdxA) || !Keys.IsValidIndex(IdxB)) return;
	auto FindReplace = [](const FACEDatSkyTimeOfDay& Key, int32 Index) -> const FACEDatSkyObjectReplace*
	{
		return Key.Replaces.FindByPredicate([Index](const FACEDatSkyObjectReplace& R) { return R.ObjectIndex == Index; });
	};

	// SkyDesc::GetSky applies discrete mesh/heading replacements from the
	// preceding key. Only luminosity, diffusion, and opacity interpolate.
	const FACEDatSkyObjectReplace* A = FindReplace(Keys[IdxA], ObjIndex);
	const FACEDatSkyObjectReplace* B = FindReplace(Keys[IdxB], ObjIndex);
	if (!A) return;
	if (A->GfxObjId != 0) { Out.GfxId = A->GfxObjId; Out.bVisible = true; }
	Out.HeadingDeg = A->Rotate;
	if (B)
	{
		if (A->Transparent >= 0.f && B->Transparent >= 0.f)
			Out.Transparent = FMath::Lerp(A->Transparent, B->Transparent, Alpha);
		if (A->Luminosity > 0.f && B->Luminosity > 0.f)
			Out.Luminosity = FMath::Lerp(A->Luminosity, B->Luminosity, Alpha);
		if (A->MaxBright > 0.f && B->MaxBright > 0.f)
			Out.MaxBright = FMath::Lerp(A->MaxBright, B->MaxBright, Alpha);
	}
	if (Out.Transparent >= 100.f) Out.bVisible = false;
}

void AACESkyDomeActor::ApplySlotFrame(FSkySlot& Slot, const FCelestialState& State)
{
	if (!Slot.Mesh)
	{
		return;
	}
	// GameSky::Update applies CalcFrame to every celestial object. Properties
	// select render pass/position behavior; they do not disable the DAT rotation.
	Slot.Mesh->SetRelativeRotation(CalcFrameQuat(State.HeadingDeg, State.RotationDeg));
	if (Slot.bForceWeatherZ)
	{
		FVector Location = GetActorLocation();
		Location.Z = RetailWeatherZAc * WorldScale - GetWorld()->OriginLocation.Z;
		Slot.Mesh->SetWorldLocation(Location);
	}
}

void AACESkyDomeActor::Tick(float DeltaSeconds)
{
	ACE_PROFILE_SCOPE(Sky);
	Super::Tick(DeltaSeconds);
	// A disconnected account must not keep displaying the previous server's rain.
	// Wait for the new connection's authenticated clock before choosing a day group.
	if (ACEBackgroundActivity::IsWorldViewHidden(GetWorld()) || (ClientSubsystem && !ClientSubsystem->HasGameTime()))
	{
		if (bBuilt) ClearSky();
		return;
	}

	// Retail GameSky is player-centered. Building the fill sphere at world origin paints
	// a horizon band until the first camera snap.
	SnapToView();

	if (!bBuilt)
	{
		RetryAccumulator += DeltaSeconds;
		if (RetryAccumulator >= 0.5f)
		{
			RetryAccumulator = 0.f;
			TryBuild();
		}
		if (!bBuilt)
		{
			return;
		}
	}

	const int32 DayNumber = ClientSubsystem ? ClientSubsystem->GetGameDayNumber() : 0;
	const int32 SkyMatGen = DatSubsystem ? DatSubsystem->GetSkyMaterialGeneration() : AppliedSkyMaterialGeneration;
	if (DayNumber != BuiltDayNumber
		|| bBuiltClassic != ACERuntimeOptions::ClassicRendering()
		|| BuiltSkyMeshFormat != SkyMeshFormatVersion
		|| SkyMatGen != AppliedSkyMaterialGeneration)
	{
		ClearSky(ACERuntimeOptions::LegionsSky());
		if (!TryBuild())
		{
			return;
		}
	}

	const float DayFraction = ClientSubsystem ? ClientSubsystem->GetGameDayFraction(0.5f) : 0.5f;
	UpdateSky(DayFraction, DeltaSeconds, ACERuntimeOptions::LegionsSky());
}

void AACESkyDomeActor::ResetImportedSky()
{
	if (bImportedVisible && DatSubsystem) DatSubsystem->SetLandSky(nullptr,FLinearColor::Transparent,FLinearColor::White);
	if (ImportedSky) ImportedSky->Clear();
	ImportedSky.Reset();
	PendingSky={};
	ImportedRevision=INDEX_NONE;
	bImportedVisible=false;
	bImportedClouds=false;
	LastImportedTime=-1.f;
	if (ColorFillMesh) { ColorFillMesh->SetTranslucentSortPriority(-3000); ColorFillMesh->SetVisibility(true); }
	if (ColorFillMid) ColorFillMid->SetScalarParameterValue(TEXT("OpacityMul"),1.f);
	LastFogDayFraction=-1;
	LastFillColor=FLinearColor::Transparent;
}

float AACESkyDomeActor::ImportedPaletteTime(float Time) const
{
	// Legions clear-day keys mark night, morning, afternoon and night again.
	// Align those palette transitions with the active AC1 group's star-field fades.
	auto Map = [](float X, float A, float B, float C, float D) { return FMath::Lerp(C,D,(X-A)/(B-A)); };
	if (Time < Twilight.X || Time >= Twilight.W)
		return Map(Time < Twilight.X ? Time + 1.f : Time,Twilight.W,Twilight.X+1.f,0.f,.18f);
	if (Time < Twilight.Y) return Map(Time,Twilight.X,Twilight.Y,.18f,.45f);
	if (Time < Twilight.Z)
	{
		// Keep the native noon key at noon while adapting sunrise and sunset
		// to Dereth. A single daytime ramp samples the afternoon sky at noon.
		if (Twilight.Y < .5f && .5f < Twilight.Z)
			return Time < .5f ? Map(Time,Twilight.Y,.5f,.45f,.5f) : Map(Time,.5f,Twilight.Z,.5f,.8f);
		return Map(Time,Twilight.Y,Twilight.Z,.45f,.8f);
	}
	return Map(Time,Twilight.Z,Twilight.W,.8f,1.f);
}

AACESkyDomeActor::FSampleTime AACESkyDomeActor::SampleSkySlots(float DayFraction)
{
	FSampleTime Sample{DayFraction};
	BracketTimeOfDay(ActiveGroup.TimesOfDay,DayFraction,Sample.KeyA,Sample.KeyB,Sample.Alpha);
	for (FSkySlot& Slot : Slots)
		ResolveCelestialState(DayFraction,Sample.KeyA,Sample.KeyB,Sample.Alpha,Slot.ObjectIndex,Slot.Def,Slot.State);
	return Sample;
}

bool AACESkyDomeActor::UpdateImportedSky(const FSampleTime& Sample, bool bEnabled, bool FogOverride)
{
	ImportedDayBackdropWeight = 0.f;
	if (!bEnabled || !DatSubsystem)
	{
		if (ImportedRevision!=INDEX_NONE) ResetImportedSky();
		return false;
	}
	if (ImportedRevision!=ACELegionsSky::Revision())
	{
		ResetImportedSky();
		ImportedRevision=ACELegionsSky::Revision();
		const FString Path=ACELegionsSky::CachePath();
		PendingSky=Async(EAsyncExecution::ThreadPool,[Path]() -> TSharedPtr<ACELegionsSky::FBackdrop>
		{
			auto Data=MakeShared<ACELegionsSky::FBackdrop>();
			FString Error;
			if (ACELegionsSky::Load(Path,*Data,Error)) return Data;
			UE_LOG(LogTemp,Warning,TEXT("AC2 sky: %s"),*Error);
			return nullptr;
		});
	}
	if (PendingSky.IsValid() && PendingSky.IsReady())
	{
		auto Data=PendingSky.Get();
		PendingSky={};
		if (Data)
		{
			auto Renderer=MakeShared<FACELegionsSkyRenderer>();
			if (Renderer->Build(*this,MoveTemp(*Data)))
			{
				Renderer->SetVisible(false);
				ImportedSky=Renderer;
			}
		}
	}
	if (!ImportedSky) return false;
	const bool Visible=!DatSubsystem->IsIndoorEnvironment();
	if (Visible!=bImportedVisible)
	{
		UE_LOG(LogTemp, Log, TEXT("ACESky: imported AC2 backdrop %s (day %d, %s)"),
			Visible ? TEXT("visible") : TEXT("hidden"), BuiltDayNumber, *ActiveGroup.DayName);
		ImportedSky->SetVisible(Visible);
		if (Visible) EnsureColorFillMesh();
		else
		{
			DatSubsystem->SetLandSky(nullptr,FLinearColor::Transparent,FLinearColor::White);
			if (ColorFillMesh) ColorFillMesh->SetVisibility(true);
		}
		if (ColorFillMesh) ColorFillMesh->SetTranslucentSortPriority(Visible ? -2400 : -3000);
		if (ColorFillMid) ColorFillMid->SetScalarParameterValue(TEXT("OpacityMul"),1.f);
		LastFogDayFraction=-1;
		LastImportedTime=-1.f;
		bImportedVisible=Visible;
	}
	if (Visible)
	{
		const auto& [DayFraction, A, B, Alpha] = Sample;
		LastImportedTime=DayFraction;
		FACELegionsSkyFrame Frame;
		const bool UseAC1DayColors = ACERuntimeOptions::LegionsAC1DayColors();
		if (UseAC1DayColors)
			ImportedDayBackdropWeight = FMath::SmoothStep(Twilight.X,Twilight.Y,DayFraction) *
				(1.f - FMath::SmoothStep(Twilight.Z,Twilight.W,DayFraction));
		Frame.CalendarDay = CalendarDay;
		Frame.Seconds = ClientSubsystem && ClientSubsystem->HasGameTime()
			? ClientSubsystem->GetGameTimeTicks() : GetWorld()->GetTimeSeconds();
		float WindOpacity = -1.f;
		bool SuppressStormSheet = false;
		Frame.bClearForecast = ActiveGroup.DayName == TEXT("Clear") || ActiveGroup.DayName == TEXT("Sunny");
		if (ActiveGroup.TimesOfDay.IsValidIndex(A) && ActiveGroup.TimesOfDay.IsValidIndex(B))
		{
			const auto& Before=ActiveGroup.TimesOfDay[A];
			const auto& After=ActiveGroup.TimesOfDay[B];
			Frame.WeatherFogMin=FMath::Lerp(Before.MinWorldFog,After.MinWorldFog,Alpha);
			Frame.WeatherFogMax=FMath::Lerp(Before.MaxWorldFog,After.MaxWorldFog,Alpha);
			Frame.WeatherFogColor=FMath::Lerp(ArgbToLinear(Before.WorldFogColor),ArgbToLinear(After.WorldFogColor),Alpha);
			Frame.WeatherDirect=FMath::Lerp(Before.DirBright,After.DirBright,Alpha);
			const float Pitch=FMath::DegreesToRadians(FMath::Lerp(Before.DirPitch,After.DirPitch,Alpha));
			const float Heading=FMath::DegreesToRadians(FMath::Lerp(Before.DirHeading,After.DirHeading,Alpha));
			Frame.LightDirection=-FACEPosition::AceVectorToUnreal(FVector(FMath::Cos(Pitch)*FMath::Sin(Heading),
				FMath::Cos(Pitch)*FMath::Cos(Heading),FMath::Sin(Pitch)));
		}
		for (FSkySlot& Slot : Slots)
		{
			const FCelestialState& State = Slot.State;
			if (!State.bVisible) continue;
			const uint32 Gfx=State.GfxId;
			const bool CloudDeck=IsStockCloudDeck(Gfx) && IsCloudDeck(Slot.Def);
			const bool RainCurtain = Gfx == 0x01004C42 || Gfx == 0x01004C44;
			const float Opacity=1.f-FMath::Clamp(State.Transparent/100.f,0.f,1.f);
			if (FogOverride && !Slot.bAfterPass && (Slot.Def.Properties & SkyProp_SkipUnderFog))
			{
				if (CloudDeck && Gfx == RetailOvercast)
				{
					// GameSky culls the object. The day still supplies its overcast palette.
					Frame.Overcast = Opacity;
					SuppressStormSheet = true;
				}
				continue;
			}
			if (ImportedDayBackdropWeight > 0.f && IsRetailDayBackdrop(Gfx) && Opacity > 0.f)
			{
				if (Gfx != Slot.ActiveGfxId) RebuildSlotMesh(Slot,Gfx);
				if (Slot.Mesh && !Slot.Mids.IsEmpty())
					Frame.AC1BackdropOpacity = FMath::Max(Frame.AC1BackdropOpacity,Opacity * ImportedDayBackdropWeight);
			}
			if (Gfx != RetailSun && Gfx != RetailPrimaryMoon && !CloudDeck && !RainCurtain)
				continue;
			if (RainCurtain)
			{
				// This samples the forecast for the AC2 palette. The weather checkbox
				// gates drawing the rain curtain independently of world fog and light.
				Frame.Rain=FMath::Max(Frame.Rain,Opacity);
			}
			else if (CloudDeck)
			{
				if (State.GfxId != Slot.ActiveGfxId) RebuildSlotMesh(Slot,State.GfxId);
				if (Opacity > WindOpacity && !Slot.LocalCloudTravel.IsNearlyZero())
				{
					Frame.CloudDirection = CalcFrameQuat(State.HeadingDeg,State.RotationDeg)
						.RotateVector(Slot.LocalCloudTravel).GetSafeNormal2D();
					WindOpacity = Opacity;
				}
				if (State.GfxId == RetailOvercast) Frame.Overcast=Opacity;
				else if (UsesImportedCloudSheet(Gfx, ImportedSky->HasRainDays(), UseAC1DayColors))
					Frame.CloudOpacity=FMath::Max(Frame.CloudOpacity,Opacity * Slot.CloudTextureOpacity);
			}
			else
			{
				if (State.GfxId != Slot.ActiveGfxId) RebuildSlotMesh(Slot,State.GfxId);
				if (Slot.LocalBodyDirection.IsNearlyZero()) continue;
				auto& Body=Gfx == RetailSun ? Frame.Sun : Frame.Moon;
				Body.Direction=CalcFrameQuat(State.HeadingDeg,State.RotationDeg).RotateVector(Slot.LocalBodyDirection);
				Body.Opacity=Opacity;
				Body.TanHalfAngle=Slot.BodyTanHalfAngle;
				Body.OrbitPhase=Slot.Def.EndTime > Slot.Def.BeginTime
					? FMath::Clamp((DayFraction-Slot.Def.BeginTime)/(Slot.Def.EndTime-Slot.Def.BeginTime),0.f,1.f) : 0.f;
			}
		}
		if (ImportedSky->HasRainDays())
		{
			if (!SuppressStormSheet) Frame.CloudOpacity=FMath::Max3(Frame.CloudOpacity,Frame.Overcast,Frame.Rain);
		}
		else
			Frame.CloudOpacity*=1.f-Frame.Overcast;
		const auto Haze=ImportedSky->Update(ImportedPaletteTime(DayFraction),Frame);
		bImportedClouds=ImportedSky->CloudShadowOpacity > KINDA_SMALL_NUMBER;
		if (ColorFillMesh) ColorFillMesh->SetVisibility(Haze.A > KINDA_SMALL_NUMBER);
		if (Haze.A > KINDA_SMALL_NUMBER)
		{
			UpdateColorFill(ImportedSky->SkyFogColor);
			if (ColorFillMid) ColorFillMid->SetScalarParameterValue(TEXT("OpacityMul"),Haze.A);
		}
	}
	return Visible;
}

void AACESkyDomeActor::UpdateSky(float DayFraction, float DeltaSeconds, bool bUseImported)
{
	const auto* PC = Cast<AACEPlayerController>(GetWorld()->GetFirstPlayerController());
	const bool bDistanceFog = !(ClientSubsystem && ClientSubsystem->IsCharacterOptionSet(0x30))
		&& !(PC && PC->IsCameraMapView());
	if (DatSubsystem && bDriveWorldFog) DatSubsystem->SetWorldDistanceFogEnabled(bDistanceFog);
	const auto Session = ClientSubsystem ? ClientSubsystem->GetSession() : nullptr;
	const bool FogOverride = bDistanceFog && Session && Session->HasEnvironmentFogOverride();
	const FSampleTime Sample = SampleSkySlots(DayFraction);
	const bool UseImported=UpdateImportedSky(Sample, bUseImported && !ACERuntimeOptions::ClassicRendering(), FogOverride);
	const double SkySeconds = ClientSubsystem && ClientSubsystem->HasGameTime()
		? ClientSubsystem->GetGameTimeTicks() : GetWorld()->GetTimeSeconds();
	if (WeatherScripts && ClientSubsystem && ClientSubsystem->HasGameTime())
		WeatherScripts->SetEnvironmentSkyTime(SkySeconds);
	const TArray<FACEDatSkyTimeOfDay>& Keys = ActiveGroup.TimesOfDay;
	const bool bHaveTod = Sample.KeyA != INDEX_NONE;
	// GameSky::Draw renders the DAT sky objects over the clear color. The
	// feathered fog rim belongs to the extended landscape presentation.
	const bool ShowHorizon = bHaveTod && bDriveWorldFog && bDistanceFog && !ACERuntimeOptions::ClassicRendering();
	if (HorizonMesh && HorizonMesh->IsVisible() != ShowHorizon)
		HorizonMesh->SetVisibility(ShowHorizon);

	// Fog broadcasts touch all loaded material caches. Time-of-day changes are
	// slow; keep that work at 10 Hz without throttling head tracking, sky motion,
	// weather simulation or shadow updates. Clock jumps and rebuilds apply now.
	FogUpdateAccumulator += FMath::Max(0.f,DeltaSeconds);
	const float FogHz=CVarSkyFogUpdateHz.GetValueOnGameThread();
	if (bDriveWorldFog && bHaveTod && (FogHz<=0.f || DeltaSeconds<=0.f
		|| LastFogDayFraction<0.f || FMath::Abs(DayFraction-LastFogDayFraction)>.005f
		|| FogUpdateAccumulator>=1.f/FMath::Max(FogHz,1.f)))
	{
		ACE_PROFILE_SCOPE(SkyFog);
		UpdateFog(Keys[Sample.KeyA], Keys[Sample.KeyB], Sample.Alpha);
		FogUpdateAccumulator=0.f;
		LastFogDayFraction=DayFraction;
	}
	// LScape::SetDay changes the time passed to GetLighting only. GetSky and
	// GetWorldFog continue to use the server's present time and day group.
	const bool FixedDay = bPersistentAtDay || (ClientSubsystem && ClientSubsystem->IsCharacterOptionSet(0x05));
	TOptional<FLandscapeLight> LandscapeLight;
	if (bHaveTod)
	{
		int32 LightA = Sample.KeyA, LightB = Sample.KeyB;
		float LightAlpha = Sample.Alpha;
		if (FixedDay) BracketTimeOfDay(Keys, .5f, LightA, LightB, LightAlpha);
		LandscapeLight.Emplace(Keys[LightA], Keys[LightB], LightAlpha);
		if (bDriveWorldLighting)
		{
			ACE_PROFILE_SCOPE(SkyLighting);
			UpdateWorldLighting(*LandscapeLight, DayFraction, FixedDay);
		}
		if (WeatherScripts)
			WeatherScripts->SetEnvironmentLighting(LandscapeLight->AmbientColor * LandscapeLight->ObjectAmbient(),
				LandscapeLight->DirectColor * LandscapeLight->Direct, FLinearColor(LandscapeLight->TowardSun));
	}
	if (DatSubsystem && UseImported) DatSubsystem->SetSkyAnimationTime(SkySeconds);

	const bool AllowWeather = IsWeatherEnabled();
	for (FSkySlot& Slot : Slots)
	{
		const FCelestialState& State = Slot.State;
		const bool WeatherAllowed=Slot.WeatherAllowsDraw(AllowWeather, bPlayerIsOutside);

		float Opacity = 1.f;
		if (State.Transparent >= 0.f)
		{
			Opacity = 1.f - FMath::Clamp(State.Transparent / 100.f, 0.f, 1.f);
		}

		const bool HiddenByFog = FogOverride && !Slot.bAfterPass && (Slot.Def.Properties & SkyProp_SkipUnderFog);
		const bool Active=State.bVisible && WeatherAllowed && !HiddenByFog && Opacity > KINDA_SMALL_NUMBER;
		// A script can supply its own sky artwork even on an empty parent mesh.
		SyncSlotPes(Slot,Active);
		const bool SparseCloud = IsClearCloud(State.GfxId) && IsCloudDeck(Slot.Def);
		if (UseImported && SparseCloud) Opacity *= ImportedSky->CloudLayerOpacity;
		if (UseImported && IsRetailDayBackdrop(State.GfxId)) Opacity *= ImportedDayBackdropWeight;
		const bool ImportedBody = State.GfxId == RetailStars || State.GfxId == RetailSun || State.GfxId == RetailPrimaryMoon;
		const bool bDraw = Active && Opacity > KINDA_SMALL_NUMBER && State.GfxId != 0 && !(UseImported && (ImportedBody ||
			(UsesImportedCloudSheet(State.GfxId, ImportedSky->HasRainDays(), ACERuntimeOptions::LegionsAC1DayColors()) && IsCloudDeck(Slot.Def))));
		if (Slot.Def.DefaultGfxObjectId == 0x010015EFu)
		{
			static float StarLogAcc = 0.f;
			StarLogAcc += DeltaSeconds;
			if (StarLogAcc >= 5.f)
			{
				StarLogAcc = 0.f;
				UE_LOG(LogTemp, Log,
					TEXT("ACESky: stars %s frac=%.3f trans=%.1f opac=%.2f '%s'"),
					bDraw ? TEXT("ON") : TEXT("OFF"), DayFraction, State.Transparent, Opacity,
					*ActiveGroup.DayName);
			}
		}

		if (!bDraw)
		{
			if (Slot.Mesh)
			{
				Slot.Mesh->SetVisibility(false, true);
				Slot.Mesh->SetHiddenInGame(true, true);
			}
			continue;
		}

		if (State.GfxId != 0 && State.GfxId != Slot.ActiveGfxId)
		{
			RebuildSlotMesh(Slot, State.GfxId);
		}

		if (Slot.Mesh)
		{
			if (IsRetailDayBackdrop(State.GfxId))
			{
				const int32 Order = UseImported ? FACELegionsSkyRenderer::BackdropSortPriority + 1 : SlotDrawOrder(Slot);
				if (Slot.Mesh->TranslucencySortPriority != Order) Slot.Mesh->SetTranslucentSortPriority(Order);
			}
			else if (State.GfxId == RetailSecondaryMoon)
			{
				const int32 Order = UseImported ? -2489 : SlotDrawOrder(Slot);
				if (Slot.Mesh->TranslucencySortPriority != Order) Slot.Mesh->SetTranslucentSortPriority(Order);
			}
			else if (SparseCloud)
			{
				const int32 Order = UseImported ? -2486 : SlotDrawOrder(Slot);
				if (Slot.Mesh->TranslucencySortPriority != Order) Slot.Mesh->SetTranslucentSortPriority(Order);
			}
			Slot.Mesh->SetHiddenInGame(false, true);
			Slot.Mesh->SetVisibility(true, true);
			ApplySlotFrame(Slot, State);
		}

		const bool bScrolls = !FMath::IsNearlyZero(Slot.Def.TexVelocityX)
			|| !FMath::IsNearlyZero(Slot.Def.TexVelocityY);
		if (bScrolls)
		{
			// Rain falls at its authored speed; cloud movement follows the same
			// synchronized clock as the sun, moons and day/night palette.
			const double Seconds = Slot.bWeather ? DeltaSeconds : SkySeconds;
			Slot.UvOffset.X = ACESkyMotion::Offset(Seconds, Slot.Def.TexVelocityX, Slot.bWeather ? Slot.UvOffset.X : 0.);
			Slot.UvOffset.Y = ACESkyMotion::Offset(Seconds, Slot.Def.TexVelocityY, Slot.bWeather ? Slot.UvOffset.Y : 0.);
		}

		for (int32 MaterialIndex = 0; MaterialIndex < Slot.Mids.Num(); ++MaterialIndex)
		{
			UMaterialInstanceDynamic* Mid = Slot.Mids[MaterialIndex];
			const FVector3f Surface = Slot.SurfaceLighting[MaterialIndex];
			if (!Mid)
			{
				continue;
			}
			Mid->SetScalarParameterValue(TEXT("OpacityMul"),
				Opacity * Surface.Z);
			Mid->SetScalarParameterValue(TEXT("EmissiveStrength"), State.Luminosity > 0.f ? State.Luminosity * .01f : Surface.X);
			Mid->SetScalarParameterValue(TEXT("DiffuseStrength"), State.MaxBright > 0.f ? State.MaxBright * .01f : Surface.Y);
			if (LandscapeLight.IsSet())
			{
				Mid->SetVectorParameterValue(TEXT("SkyAmbient"), LandscapeLight->AmbientColor * LandscapeLight->ObjectAmbient());
				Mid->SetVectorParameterValue(TEXT("SkySunColor"), LandscapeLight->DirectColor * LandscapeLight->Direct);
				Mid->SetVectorParameterValue(TEXT("SkySunDirection"), FLinearColor(LandscapeLight->TowardSun));
			}
			if (bScrolls)
			{
				Mid->SetVectorParameterValue(TEXT("UVOffset"),
					FLinearColor(Slot.UvOffset.X, Slot.UvOffset.Y, 0.f, 0.f));
			}
		}
	}
}

void AACESkyDomeActor::SyncSlotPes(FSkySlot& Slot, bool bVisible)
{
	if (Slot.PesScriptId == 0 || !WeatherScripts)
	{
		return;
	}
	// In the imported sky the three AC1 glow sprites sit between the orbs
	// and the cloud sheet. The storm haze can still cover them.
	const int32 Order = bImportedVisible && Slot.PesScriptId == RetailSkyGlowScript && !Slot.bAfterPass && !Slot.bWeather
		? -2487 : SlotDrawOrder(Slot);
	if (Slot.PlayingPesDrawOrder.IsSet() && (!bVisible || Slot.PlayingPesDrawOrder.GetValue() != Order))
	{
		WeatherScripts->StopSkyScript(Slot.ObjectIndex);
		Slot.PlayingPesDrawOrder.Reset();
	}
	if (bVisible && !Slot.PlayingPesDrawOrder.IsSet())
	{
		// GameSky::Draw recursively draws particle children with their owning
		// celestial slot. Later cloud/star layers may cover these particles.
		WeatherScripts->StartSkyScript(Slot.ObjectIndex, Slot.PesScriptId, Order);
		Slot.PlayingPesDrawOrder = Order;
	}
}

void AACESkyDomeActor::InvalidateAndRebuild()
{
	ClearSky(ACERuntimeOptions::LegionsSky());
	BuiltDayNumber = INDEX_NONE;
	bDirShadowSettingsApplied = false;
	AppliedShadowSettingsRev = -1;
	LastDirShadowIndoor = -1;
	bHaveAppliedSunRotation = false;
	AppliedDirIntensity = -1.f;
	AppliedSkyIntensity = -1.f;
	TryBuild();
}

bool AACESkyDomeActor::IsWeatherEnabled() const
{
	return bWeatherEnabled && !(ClientSubsystem && ClientSubsystem->IsCharacterOptionSet(0x04));
}

void AACESkyDomeActor::SetWeatherEnabled(bool bEnabled, bool bPlayerOutside)
{
	if (bWeatherEnabled == bEnabled && bPlayerIsOutside == bPlayerOutside)
	{
		return;
	}
	bWeatherEnabled = bEnabled;
	bPlayerIsOutside = bPlayerOutside;
	LastImportedTime = -1.f;
	const bool AllowWeather = IsWeatherEnabled();
	if (!AllowWeather || !bPlayerIsOutside)
	{
		for (FSkySlot& Slot : Slots)
		{
			if (Slot.WeatherAllowsDraw(AllowWeather, bPlayerIsOutside))
			{
				continue;
			}
			if (Slot.Mesh)
			{
				Slot.Mesh->SetVisibility(false, true);
			}
			SyncSlotPes(Slot, false);
		}
		// Before-pass celestial particles remain visible indoors and when weather
		// is disabled. SyncSlotPes stopped only the gated slots above.
	}
	// Re-enabling is applied by UpdateSky with the current DAT time window.

}

void AACESkyDomeActor::UpdateFog(const FACEDatSkyTimeOfDay& A, const FACEDatSkyTimeOfDay& B, float Alpha)
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}

	bool bIndoor = false;
	UACEDatSubsystem* Dat = DatSubsystem;
	if (UGameInstance* GI = World->GetGameInstance())
	{
		Dat = GI->GetSubsystem<UACEDatSubsystem>();
		bIndoor = Dat && Dat->IsIndoorEnvironment();
	}

	if (!FogActor)
	{
		if (TActorIterator<AExponentialHeightFog> It(World); It)
		{
			FogActor = *It;
		}
	}
	if (FogActor)
	{
		if (UExponentialHeightFogComponent* Fog = FogActor->FindComponentByClass<UExponentialHeightFogComponent>())
		{
			// Retail fog is linear distance fog on world geometry (MinWorldFog→MaxWorldFog).
			// ExponentialHeightFog painted a lighting gradient across the sky and never reached
			// emissive DAT materials — so the horizon stayed sharp while the sky washed out.
			Fog->SetVisibility(false);
			Fog->SetFogDensity(0.f);
			Fog->SetVolumetricFog(false);
			Fog->SetDirectionalInscatteringColor(FLinearColor::Black);
		}
	}
	// Keep the AC1 visibility interval as the gameplay baseline. With imported
	// artwork, do not extinguish the world sooner than the AC2 palette's own
	// authored range: its warm dusk fog is intended for 1500m, not AC1's 800m.
	// Taking the longer endpoint also avoids shortening Dereth storms to the
	// 250m Legions rain range (less than the drop below an AC1 summit).
	const bool UseImportedRange = bImportedVisible && A.MaxWorldFog <= 0.f && B.MaxWorldFog <= 0.f;
	const float MinFog = UseImportedRange ? ImportedSky->FogMin : FMath::Lerp(A.MinWorldFog,B.MinWorldFog,Alpha);
	const float RetailMaxFog = FMath::Lerp(A.MaxWorldFog,B.MaxWorldFog,Alpha);
	const float MaxFog = bImportedVisible ? FMath::Max(RetailMaxFog,ImportedSky->FogMax) : RetailMaxFog;
	// GameSky interpolates the packed display channels before rendering.
	const FLinearColor DisplayFog = FMath::Lerp(FColor(A.WorldFogColor).ReinterpretAsLinear(),
		FColor(B.WorldFogColor).ReinterpretAsLinear(), Alpha);
	const FLinearColor FogColor = bImportedVisible ? ImportedSky->FogColor :
		FLinearColor::FromSRGBColor(DisplayFog.ToFColor(false));
	// Even in clear weather, reach the horizon color before the closest side
	// of the streamed square. The shell extends that limit when it is visible.
	float End = MaxFog;
	const auto* Mode = World->GetAuthGameMode();
	const auto* Terrain = Mode ? Mode->FindComponentByClass<UACETerrainPresenterComponent>() : nullptr;
	const auto* Shell = World->GetSubsystem<UPersonalFarTerrainSubsystem>();
	const bool Classic = ACERuntimeOptions::ClassicRendering();
	const int32 FarRadius = !Classic && Shell ? Shell->VisibleRadius() : 0;
	if (HorizonMesh)
	{
		// The optional extended retail star field fades in below eye level.
		// Composite those stars over the rim while that option is in use.
		int32 Order = -950;
		if (!bImportedVisible && FarRadius > 0 && ACERuntimeOptions::Get(PersonalSkyHorizon::OptionKey) > .5f)
		{
			const auto* Stars = Slots.FindByPredicate([](const FSkySlot& S){ return S.Def.DefaultGfxObjectId == RetailStars; });
			const bool HasClouds = Slots.ContainsByPredicate([](const FSkySlot& Slot)
			{
				return Slot.Mesh && Slot.Mesh->IsVisible() && IsCloudDeck(Slot.Def);
			});
			if (!HasClouds && Stars && Stars->Mesh && Stars->Mesh->IsVisible()) Order = SlotDrawOrder(*Stars) - 1;
		}
		if (HorizonMesh->TranslucencySortPriority != Order) HorizonMesh->SetTranslucentSortPriority(Order);
	}
	if (FarRadius > 0)
	{
		// Short storm visibility stays weather-limited. A clear forecast can
		// reveal distant ridges, with full extinction before the shell ends.
		// A clear forecast remains clear at dusk/night; its shorter native fog
		// key is not a new storm. Retain the far-view extension through that
		// palette transition, while other forecasts keep their weather envelope.
		const bool ClearForecast = ActiveGroup.DayName == TEXT("Clear") || ActiveGroup.DayName == TEXT("Sunny");
		const float FairVisibility = ClearForecast ? 1.f : FMath::SmoothStep(1500.f,2400.f,MaxFog);
		// The shell can still be centered on the previous landblock while a
		// replacement is built. Use the actual mesh coverage from this camera,
		// including its boom offset, rather than the requested player radius.
		const float Extent = Shell->FogCoverageDistanceCm(GetActorLocation()) / FMath::Max(WorldScale,1.f);
		End = FMath::Min(Extent,MaxFog * (1.f + 3.f * FairVisibility));
	}
	else if (!Classic && Terrain && Terrain->LoadRadius > 0)
		End = FMath::Min(End,Terrain->LoadRadius * 192.f);
	End = PersonalFog::LimitFogEnd(End, FarRadius, Shell, GetActorLocation(), WorldScale); // personal: fog-distance
	if (!Classic && FogClampLandblocks > 0.f) End = FMath::Min(End,FogClampLandblocks * 192.f);
	const float MaxCm = FMath::Max(1.f,End * WorldScale);
	const float MinCm = PersonalFog::FogStartCm(FMath::Clamp(MinFog * WorldScale,0.f,MaxCm - 1.f), MaxCm, FarRadius, ActiveGroup.DayName, Shell, WorldScale); // personal: fog-distance
	// LScape keeps the last device fog properties when SkyDesc has no fog on either key.
	if (Dat && (!Classic || (A.WorldFog && B.WorldFog)))
	{
		Dat->SetWorldDistanceFog(MinCm, MaxCm, FogColor, PersonalFog::FogAmount(FarRadius)); // personal: fog-distance
	}
	UpdateColorFill(bImportedVisible ? ImportedSky->SkyFogColor : FogColor);
	if (HorizonMid)
	{
		HorizonMid->SetVectorParameterValue(TEXT("FillColor"),FogColor);
		// Continue fully fogged terrain below eye level where streaming ends.
		// Above it, Legions draws only the DAT sky fog quad. Keep the optional
		// extended horizon's feathering when the player explicitly selects it.
		const float Height = FMath::Lerp(HorizonFadeHeight, ClearHorizonFadeHeight,
			bImportedVisible ? ImportedSky->ClearDaylight : 0.f);
		// Leave a subpixel transition that fits a half-precision material scalar.
		const float Falloff = bImportedVisible && !PersonalSkyHorizon::IsEnabled()
			? 1.f / KINDA_SMALL_NUMBER : 1.f / Height;
		HorizonMid->SetScalarParameterValue(TEXT("HorizonFalloff"), Falloff);
		HorizonMid->SetScalarParameterValue(TEXT("OpacityMul"), PersonalFog::HorizonOpacity()); // personal: fog-distance
	}

	static double LastFogLog = 0.0;
	const double Now = FPlatformTime::Seconds();
	if (Now - LastFogLog >= 30.0)
	{
		LastFogLog = Now;
		UE_LOG(LogTemp, Verbose,
			TEXT("ACESky: world-fog min=%.0f max=%.0f amount=%.2f col=(%.2f,%.2f,%.2f) indoor=%d"),
			MinCm, MaxCm, 1.f, FogColor.R, FogColor.G, FogColor.B, bIndoor ? 1 : 0);
	}
}

AACESkyDomeActor::FLandscapeLight::FLandscapeLight(const FACEDatSkyTimeOfDay& A, const FACEDatSkyTimeOfDay& B, float Alpha)
{
	// SkyDesc::GetLighting interpolates byte coefficients in their original color space.
	auto Color = [Alpha](uint32 From, uint32 To)
	{
		auto Channel = [=](uint32 Shift)
		{
			return float(uint8(FMath::Lerp(float((From >> Shift) & 255), float((To >> Shift) & 255), Alpha))) / 255.f;
		};
		return FLinearColor(Channel(16), Channel(8), Channel(0));
	};
	AmbientColor = Color(A.AmbColor, B.AmbColor);
	DirectColor = Color(A.DirColor, B.DirColor);
	// LScape applies its default minimum ambient before calculating object light.
	Ambient = FMath::Max(.2f, FMath::Lerp(A.AmbBright, B.AmbBright, Alpha));
	Direct = FMath::Lerp(A.DirBright, B.DirBright, Alpha);
	const float Heading = FMath::DegreesToRadians(FMath::Lerp(A.DirHeading, B.DirHeading, Alpha));
	const float Pitch = FMath::DegreesToRadians(FMath::Lerp(A.DirPitch, B.DirPitch, Alpha));
	TowardSun = FACEPosition::AceVectorToUnreal(FVector(FMath::Cos(Pitch) * FMath::Sin(Heading),
		FMath::Cos(Pitch) * FMath::Cos(Heading), FMath::Sin(Pitch)), 1.f).GetSafeNormal();
}

void AACESkyDomeActor::UpdateWorldLighting(const FLandscapeLight& Light, float DayFraction, bool FixedDay)
{
	UWorld* World = GetWorld();
	if (!World) return;

	const auto* Legions = bImportedVisible ? &ImportedSky->Current : nullptr;
	// The character option belongs to the active AC1 region, even when the artwork comes from Legions.
	const bool UseImportedLight = Legions && !FixedDay;
	const FLinearColor AmbColor = UseImportedLight ? Legions->AmbientColor : Light.AmbientColor;
	const float Ambient = UseImportedLight ? Legions->Ambient : Light.Ambient;
	const float Direct = UseImportedLight ? Legions->Direct : Light.Direct;
	const float ObjectAmbient = Light.ObjectAmbient();

	UACEDatSubsystem* Dat = nullptr;
	if (UGameInstance* GI = World->GetGameInstance())
	{
		Dat = GI->GetSubsystem<UACEDatSubsystem>();
	}
	const bool bIndoor = Dat && Dat->IsIndoorEnvironment();
	if (Dat)
	{
		Dat->SetInteriorAmbient(Light.AmbientColor * ObjectAmbient);
		if (Legions)
		{
			FLinearColor Motion = ImportedSky->CloudMotion;
			Motion.R /= FMath::Max(1.f,WorldScale);
			Motion.A = ImportedSky->CloudShadowOpacity;
			Dat->SetLandSky(bImportedClouds ? ImportedSky->CloudMask.Get() : nullptr,
				bImportedClouds ? Motion : FLinearColor::Transparent,AmbColor);
		}
	}
	// DirBright is ~0.25 night … 0.80 noon. Do not square — that crushed night to near-black.
	const float Dayness = FMath::Clamp((Light.Direct - 0.20f) / 0.62f, 0.f, 1.f);
	const bool Classic = ACERuntimeOptions::ClassicRendering();
	// Unreal normalizes diffuse lighting by pi. Match the DAT sunlight coefficient.
	const float DirIntensity = Classic ? PI * FMath::Max(Direct, 0.f)
		: Legions ? FACELegionsSkyRenderer::FLighting::SunIntensity(Direct) : FMath::Lerp(5.5f, 8.5f, Dayness);
	// The Legions ambient term is already applied by the land and scenery materials.
	const float SkyIntensityOut = (Classic || Legions) ? 0.f : FMath::Lerp(1.05f, 1.35f, Dayness);
	// Skylight diffuse is global and ignores the dungeon lighting channel.
	// Keep the exterior sky for doorways that still present the landscape.
	const float SkyIntensity = bIndoor && !Dat->IsBuildingInteriorFill() ? 0.f : SkyIntensityOut;
	const float LandEmis = (Classic || Legions) ? Ambient : FMath::Lerp(0.14f, 0.09f, Dayness);
	// Outdoor shells/plants are DefaultLit — keep emissive low so CSM shows on walls/foliage.
	// EnvCells use authored static vertex lights and the retail world ambient separately.
	const float SceneryEmis = UseImportedLight ? Legions->Ambient : ObjectAmbient;

	if (!SunLightActor || !IsValid(SunLightActor))
	{
		SunLightActor = nullptr;
		for (TActorIterator<ADirectionalLight> It(World); It; ++It)
		{
			if (*It && (*It)->ActorHasTag(FName(TEXT("ACERuntimeLight"))))
			{
				SunLightActor = *It;
				break;
			}
		}
		if (!SunLightActor)
		{
			FActorSpawnParameters Params;
			Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
			SunLightActor = World->SpawnActor<ADirectionalLight>(FVector::ZeroVector, FRotator::ZeroRotator, Params);
		}
	}
	if (SunLightActor)
	{
		SunLightActor->Tags.AddUnique(FName(TEXT("ACERuntimeLight")));
		if (UDirectionalLightComponent* DirEarly = SunLightActor->FindComponentByClass<UDirectionalLightComponent>())
		{
			if (DirEarly->Mobility != EComponentMobility::Movable)
			{
				DirEarly->SetMobility(EComponentMobility::Movable);
			}
		}
		if (Classic && Dat)
			Dat->SetClassicSunlight(Light.TowardSun * Light.Direct, Light.DirectColor, Light.AmbientColor * LandEmis, Light.AmbientColor * ObjectAmbient);
		FVector LightDir = -Light.TowardSun;
		// Night DAT pitch can put the moon under the horizon so upward land faces get N·L≤0
		// and read as fully shadowed. Keep moonlight steep enough for CSM (~25°) — 9°
		// (Z=-0.16) peter-panned large Yaraq casters while character specks still showed.
		if (UseImportedLight) LightDir = Legions->Direction;
		else if (!Classic && !FixedDay && LightDir.Z > -0.35f)
		{
			LightDir.Z = -0.42f;
			LightDir.Normalize();
		}
		const FRotator SunRot = LightDir.Rotation();
		const bool bSunRotChanged = !bHaveAppliedSunRotation || !SunRot.Equals(AppliedSunRotation, 0.12f);
		if (bSunRotChanged)
		{
			SunLightActor->SetActorRotation(SunRot);
			AppliedSunRotation = SunRot;
			bHaveAppliedSunRotation = true;
		}
		if (UDirectionalLightComponent* Dir = SunLightActor->FindComponentByClass<UDirectionalLightComponent>())
		{
			if (Dir->Mobility != EComponentMobility::Movable)
			{
				Dir->SetMobility(EComponentMobility::Movable);
			}
			const FLinearColor SunColor = UseImportedLight ? Legions->DirectColor : Light.DirectColor;
			if (!FMath::IsNearlyEqual(AppliedDirIntensity, DirIntensity, 0.04f))
			{
				Dir->SetIntensity(DirIntensity);
				AppliedDirIntensity = DirIntensity;
			}
			if (!AppliedDirColor.Equals(SunColor, 0.008f))
			{
				Dir->SetLightColor(SunColor);
				AppliedDirColor = SunColor;
			}
			Dir->SetVisibility(true);
			static constexpr int32 ShadowSettingsRev = 22;
			static const auto* ShadowQualityCVar = IConsoleManager::Get().FindConsoleVariable(TEXT("sg.ShadowQuality"));
			const int32 ShadowQuality = Classic ? 0 : ShadowQualityCVar ? FMath::Clamp(ShadowQualityCVar->GetInt(), 0, 4) : 3;
			const bool bWantDirShadows = ShadowQuality > 0;
			const int8 DirShadowIndoor = 0;
			if (!bDirShadowSettingsApplied || AppliedShadowSettingsRev != ShadowSettingsRev
				|| LastDirShadowIndoor != DirShadowIndoor || AppliedShadowQuality != ShadowQuality)
			{
				if (AppliedShadowQuality == 0 && bWantDirShadows && World->Scene)
				{
					// UE omits cached shadow draw commands for meshes created or
					// updated at r.ShadowQuality=0. Re-enable those passes once,
					// without recreating geometry buffers or physics components.
					TArray<FPrimitiveSceneProxy*> Casters;
					for (TObjectIterator<UPrimitiveComponent> It; It; ++It)
						if (IsValid(*It) && It->GetWorld() == World && It->IsRegistered() && It->CastShadow && It->SceneProxy)
							Casters.Add(It->SceneProxy);
					ENQUEUE_RENDER_COMMAND(ACERefreshEnabledShadowPasses)(
						[Scene=World->Scene, Casters=MoveTemp(Casters)](FRHICommandListImmediate&)
						{
							for (auto* Proxy : Casters) Scene->UpdateCachedRenderStates(Proxy);
						});
				}
				Dir->bAllowMegaLights = false;
				Dir->SetCastRaytracedShadows(ECastRayTracedShadow::Disabled);
				Dir->bUseRayTracedDistanceFieldShadows = false;
				Dir->SetForceCachedShadowsForMovablePrimitives(false);
				// All casters share the same shadow projection and density.
				Dir->bUseInsetShadowsForMovableObjects = false;
				Dir->SetAtmosphereSunLight(false);
				Dir->SetSpecularScale(0.f);
				Dir->bCastShadowsOnClouds = false;
				if (bWantDirShadows)
				{
					Dir->SetCastShadows(true);
					Dir->SetShadowBias(0.22f);
					Dir->SetShadowSlopeBias(0.35f);
					const bool Mobile=World->GetFeatureLevel()==ERHIFeatureLevel::ES3_1;
					// Mobile switches cascades abruptly by view depth (no desktop
					// blend), so pitching the headset swept a quality line across
					// the world. One 2048 map over 40m retains nearby definition
					// with no internal quality boundary and one shadow pass.
					// Desktop Low/Medium reduce both coverage and shadow passes.
					// High retains the full four cascades and 600m coverage.
					Dir->DynamicShadowDistanceMovableLight = Mobile ? 4000.f : ShadowQuality == 1 ? 10000.f : ShadowQuality == 2 ? 30000.f : 60000.f;
					Dir->DynamicShadowCascades = Mobile || ShadowQuality == 1 ? 1 : ShadowQuality == 2 ? 2 : 4;
					Dir->CascadeDistributionExponent = Mobile ? 1.f : 4.f;
					Dir->CascadeTransitionFraction = 0.1f;
					Dir->ShadowDistanceFadeoutFraction = 0.12f;
					Dir->ShadowAmount = 0.88f;
				}
				else
				{
					Dir->SetCastShadows(false);
				}
				Dir->MarkRenderStateDirty();
				AppliedShadowSettingsRev = ShadowSettingsRev;
				AppliedShadowQuality = ShadowQuality;
				bDirShadowSettingsApplied = true;
				LastDirShadowIndoor = DirShadowIndoor;
			}
		}
	}

	if (!AmbientSkyLightActor || !IsValid(AmbientSkyLightActor))
	{
		AmbientSkyLightActor = nullptr;
		for (TActorIterator<ASkyLight> It(World); It; ++It)
		{
			if (*It && (*It)->ActorHasTag(FName(TEXT("ACERuntimeLight"))))
			{
				AmbientSkyLightActor = *It;
				break;
			}
		}
		if (!AmbientSkyLightActor)
		{
			FActorSpawnParameters Params;
			Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
			AmbientSkyLightActor = World->SpawnActor<ASkyLight>(FVector::ZeroVector, FRotator::ZeroRotator, Params);
		}
	}
	if (AmbientSkyLightActor)
	{
		AmbientSkyLightActor->Tags.AddUnique(FName(TEXT("ACERuntimeLight")));
		if (USkyLightComponent* Sky = AmbientSkyLightActor->FindComponentByClass<USkyLightComponent>())
		{
			// UE's setter queues a six-face sky capture even if the value is
			// already false. Calling it every lighting tick stalls both threads.
			if (Sky->bRealTimeCapture) Sky->SetRealTimeCaptureEnabled(false);
			if (Sky->Mobility != EComponentMobility::Stationary)
			{
				Sky->SetMobility(EComponentMobility::Stationary);
			}
			Sky->bLowerHemisphereIsBlack = false;
			if (!Legions) Sky->SetLowerHemisphereColor(AmbColor * 0.55f);
			if (!FMath::IsNearlyEqual(AppliedSkyIntensity, SkyIntensity, 0.03f))
			{
				Sky->SetIntensity(SkyIntensity);
				AppliedSkyIntensity = SkyIntensity;
			}
			if (!AppliedSkyColor.Equals(AmbColor, 0.008f))
			{
				Sky->SetLightColor(AmbColor);
				AppliedSkyColor = AmbColor;
			}
			Sky->SetVisibility(true);
		}
	}

	if (Dat)
	{
		Dat->SetWorldEmissiveScale(LandEmis, SceneryEmis, AmbColor);
	}

	static double LastSkyDiagSec = 0.0;
	const double NowSec = FPlatformTime::Seconds();
	if (NowSec - LastSkyDiagSec >= 30.0)
	{
		LastSkyDiagSec = NowSec;
		UE_LOG(LogTemp, Verbose,
			TEXT("ACESky: dayFrac=%.3f indoor=%d dirI=%.2f skyI=%.2f land=%.2f scenery=%.2f (day=%d group='%s')"),
			DayFraction, bIndoor ? 1 : 0, DirIntensity, SkyIntensity, LandEmis, SceneryEmis,
			BuiltDayNumber, *ActiveGroup.DayName);
	}
}
