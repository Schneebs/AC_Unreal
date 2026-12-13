#include "Sky/ACELegionsSkyRenderer.h"
#include "Sky/ACELegionsEnvironment.h"
#include "GameFramework/Actor.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "ProceduralMeshComponent.h"

namespace
{
constexpr uint32 SunSetup = 0x04000023;
constexpr uint32 MoonSetup = 0x040000b6;
constexpr uint32 AsteroidBeltSetup = 0x04000729;
constexpr uint32 IcefireAsteroidBeltSetup = 0x04000417; // Same sky mesh in the 2017 catalog.
constexpr uint32 CloudSheetSetup = 0x04000089;
constexpr uint32 DayTintSetup = 0x040000b4;
constexpr uint32 HorizonTintSetup = 0x040001ca;
}

void FACELegionsSkyRenderer::Clear()
{
	for (const auto& Layer : Layers)
		if (auto* Mesh = Layer.Mesh.Get())
		{
			Mesh->GetOwner()->RemoveInstanceComponent(Mesh);
			Mesh->DestroyComponent();
		}
	Layers.Reset();
	AnimatedPositions.Empty();
	CloudMask.Reset();
	CloudShadowOpacity = 0.f;
	MoonShape = {};
	MoonTextures.Reset();
	ActiveMoonTexture = 0;
	Sky = {};
}

bool FACELegionsSkyRenderer::Build(AActor& Owner, ACELegionsSky::FBackdrop&& Imported)
{
	Clear();
	auto* Alpha = MaterialParent(false);
	auto* Add = MaterialParent(true);
	if (!Alpha || !Add)
		return false;
	TMap<uint32, UTexture2D*> Textures;
	for (const auto& Pair : Imported.Images)
	{
		const auto& Image = Pair.Value;
		auto* Tex = ACELegionsSky::CreateImportedTexture(Image);
		if (!Tex) return false;
		Textures.Add(Pair.Key, Tex);
	}
	Imported.Images.Empty();
	for (const auto& Day : Imported.Days)
		if (Day.MoonTexture) MoonTextures.FindOrAdd(Day.MoonTexture).Reset(Textures.FindChecked(Day.MoonTexture));
	CloudMask.Reset(Textures.FindRef(Imported.CloudMask));
	CloudMotion = Imported.CloudMotion;
	Sky = MoveTemp(Imported);
	for (auto& L : Sky.Layers)
	{
		if (L.Setup == MoonSetup && Sky.bHasMoonVariants)
			for (const auto& Section : L.Sections)
				if (!Section.Additive) MoonTextures.FindOrAdd(Section.Texture).Reset(Textures.FindChecked(Section.Texture));
		if (L.Setup == MoonSetup)
			for (const auto& Section : L.Sections)
				if (!Section.Additive)
				{
					MoonShape = ACESkyMotion::FBodyShape::Measure(L.Vertices,Section.Indices);
					break;
				}
		auto& State = Layers.AddDefaulted_GetRef();
		if (L.Setup == CloudSheetSetup)
			for (const auto& S : L.Sections)
			{
				State.CloudBasis.Consider(L.Vertices,L.UVs,S.Indices);
				// The two-stage material can double its alpha before saturation.
				const float Opacity = FMath::Clamp(S.Tint.A * (S.StageOps.A > .5f ? 2.f : 1.f),0.f,1.f);
				State.CloudMaterialOpacity = FMath::Max(State.CloudMaterialOpacity,Opacity);
			}
		auto* Mesh = NewObject<UProceduralMeshComponent>(&Owner);
		Owner.AddInstanceComponent(Mesh);
		Mesh->SetupAttachment(Owner.GetRootComponent());
		Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Mesh->SetGenerateOverlapEvents(false);
		Mesh->SetCanEverAffectNavigation(false);
		Mesh->SetCastShadow(false);
		Mesh->SetReceivesDecals(false);
		Mesh->bUseAsOccluder = false;
		Mesh->bNeverDistanceCull = true;
		// Leave room between the imported orbs and clouds for AC1's second moon.
		Mesh->SetTranslucentSortPriority(BackdropSortPriority + 2 * (Layers.Num() - 1));
		for (int32 I = 0; I < L.Sections.Num(); ++I)
		{
			auto& S = L.Sections[I];
			Mesh->CreateMeshSection(I, L.Vertices, S.Indices, {}, L.UVs, {}, {}, false);
			auto* Mid = UMaterialInstanceDynamic::Create(S.Additive ? Add : Alpha, Mesh);
			Mid->SetTextureParameterValue(TEXT("ACETexture"), Textures.FindChecked(S.Texture));
			// The moon's second card is a grayscale light falloff. Preserve its
			// DAT stage gain and source alpha; color the resulting additive light
			// after decoding the ramp. Tinting the faint texels before the sRGB
			// conversion crushes the outer edge against the night sky.
			const bool MoonGlow = L.Setup == MoonSetup && S.Additive;
			Mid->SetVectorParameterValue(TEXT("MaterialFactor"), MoonGlow ? FLinearColor(1,1,1,S.Tint.A) : S.Tint);
			Mid->SetVectorParameterValue(TEXT("StageOps"), S.StageOps);
			Mid->SetVectorParameterValue(TEXT("UVOffset"), FLinearColor(S.Offset[0].X,S.Offset[0].Y,S.Offset[1].X,S.Offset[1].Y));
			// CPU supplies wrapped offsets from the synchronized sky clock.
			Mid->SetVectorParameterValue(TEXT("UVVelocity"), FLinearColor::Transparent);
			Mesh->SetMaterial(I, Mid);
			S.Indices.Empty();
		}
		L.Vertices.Empty();
		L.UVs.Empty();
		Mesh->RegisterComponent();
		State.Mesh = Mesh;
	}
	Update(.5f,{});
	return !Layers.IsEmpty();
}

void FACELegionsSkyRenderer::SetVisible(bool Visible)
{
	for (const auto& Layer : Layers)
		if (auto* Mesh = Layer.Mesh.Get())
			Mesh->SetHiddenInGame(!Visible);
}

FLinearColor FACELegionsSkyRenderer::Update(float Time, const FACELegionsSkyFrame& Frame)
{
	CloudShadowOpacity = 0.f;
	CloudLayerOpacity = 0.f;
	CloudMotion = Sky.CloudMotion;
	if (!Frame.CloudDirection.IsNearlyZero())
	{
		const float Speed = FVector2D(Sky.CloudMotion.G,Sky.CloudMotion.B).Size();
		CloudMotion.G = -Frame.CloudDirection.X * Speed;
		CloudMotion.B = -Frame.CloudDirection.Y * Speed;
	}
	// Bracket the current time between native wet keys on the circular AC2
	// day. AC1 controls storm strength independently of those original hours.
	struct FRainAnchor
	{
		const ACELegionsSky::FRainDay* Day = nullptr;
		const ACELegionsSky::FKey* Wet = nullptr;
		float Distance = 2.f;

		void Consider(const ACELegionsSky::FRainDay& Candidate, const ACELegionsSky::FKey& Key, float Delta)
		{
			if (Delta < 0.f) Delta += 1.f;
			if (Delta < Distance)
			{
				Day = &Candidate;
				Wet = &Key;
				Distance = Delta;
			}
		}
	};
	FRainAnchor Previous, Following;
	const float Cover = FMath::Max(Frame.Overcast, Frame.Rain);
	if (Cover > 0.f)
		for (const auto& Day : Sky.RainDays)
			for (const auto& Key : Day.Keys)
				if (Key.Rain == Day.Keys[Day.Wet].Rain)
				{
					Previous.Consider(Day,Key,Time-Key.Time);
					Following.Consider(Day,Key,Key.Time-Time);
				}
	const auto* RainDay = Previous.Distance < Following.Distance ? Previous.Day : Following.Day;
	const int32 CalendarIndex = Sky.CalendarIndex(Frame.CalendarDay);
	const auto& DryKeys = Sky.Days.IsValidIndex(CalendarIndex) && !Sky.Days[CalendarIndex].Keys.IsEmpty()
		? Sky.Days[CalendarIndex].Keys : Sky.Keys;
	const auto& Keys = RainDay ? RainDay->Keys : DryKeys;
	auto Bracket = [Time](const TArray<ACELegionsSky::FKey>& Schedule)
	{
		int32 Next = 1;
		while (Next + 1 < Schedule.Num() && Time > Schedule[Next].Time)
			++Next;
		return Next;
	};
	const int32 Next = Bracket(Keys);
	const auto& A = Keys[Next - 1];
	const auto& B = Keys[Next];
	const float T = (Time - A.Time) / (B.Time - A.Time);
	auto DisplayColor = [](const FLinearColor& C) { return FLinearColor::FromSRGBColor(C.ToFColor(false)); };
	Haze = FLinearColor::LerpUsingHSV(A.Haze, B.Haze, T);
	FogMin = FMath::Lerp(A.FogMin,B.FogMin,T);
	FogMax = FMath::Lerp(A.FogMax,B.FogMax,T);
	Current.DirectColor = DisplayColor(FLinearColor::LerpUsingHSV(A.DirectColor,B.DirectColor,T));
	Current.AmbientColor = DisplayColor(FLinearColor::LerpUsingHSV(A.AmbientColor,B.AmbientColor,T));
	Current.Direct = FMath::Lerp(A.Direct,B.Direct,T);
	Current.Ambient = FMath::Lerp(A.Ambient,B.Ambient,T);
	if (RainDay)
	{
		// Scale the native approach-to-rain and peak fog by the AC1 cloud
		// and precipitation envelopes. A rainless gap in AC1 stays clear
		// even if the AC2 day would have scheduled a shower at this time.
		const int32 DryNext = Bracket(DryKeys);
		const auto& DryA = DryKeys[DryNext - 1];
		const auto& DryB = DryKeys[DryNext];
		const float DryT = (Time - DryA.Time) / (DryB.Time - DryA.Time);
		const float WetFraction = Frame.Rain / Cover;
		const float Span = Previous.Distance + Following.Distance;
		const float Phase = Span > 0.f ? Previous.Distance / Span : 0.f;
		const auto& CloudA = Previous.Day->Keys[Previous.Day->Cloudy];
		const auto& CloudB = Following.Day->Keys[Following.Day->Cloudy];
		const auto DryColor = FLinearColor::LerpUsingHSV(DryA.Haze, DryB.Haze, DryT);
		const auto CloudColor = FLinearColor::LerpUsingHSV(CloudA.Haze, CloudB.Haze, Phase);
		const auto RainColor = FLinearColor::LerpUsingHSV(Previous.Wet->Haze, Following.Wet->Haze, Phase);
		const auto StormColor = FLinearColor::LerpUsingHSV(CloudColor,RainColor,WetFraction);
		// Keep night storms dark when the server schedules rain outside the
		// source episode. Use its authored hue at the local palette brightness.
		const float Brightness = FMath::Min(1.f, Haze.GetLuminance() / FMath::Max(.001f, StormColor.GetLuminance()));
		Haze = FMath::Lerp(DryColor, StormColor * Brightness, Cover);
		Haze.A = FMath::Lerp(DryColor.A, StormColor.A, Cover);
		auto FogDistance = [&](float ACELegionsSky::FKey::*Field)
		{
			const float Dry = FMath::Lerp(DryA.*Field,DryB.*Field,DryT);
			const float Cloudy = FMath::Lerp(CloudA.*Field,CloudB.*Field,Phase);
			const float Wet = FMath::Lerp(Previous.Wet->*Field,Following.Wet->*Field,Phase);
			return FMath::Lerp(Dry,FMath::Lerp(Cloudy,Wet,WetFraction),Cover);
		};
		FogMin = FogDistance(&ACELegionsSky::FKey::FogMin);
		FogMax = FogDistance(&ACELegionsSky::FKey::FogMax);
		Current.DirectColor = FMath::Lerp(DisplayColor(FLinearColor::LerpUsingHSV(DryA.DirectColor,DryB.DirectColor,DryT)),Current.DirectColor,Cover);
		Current.AmbientColor = FMath::Lerp(DisplayColor(FLinearColor::LerpUsingHSV(DryA.AmbientColor,DryB.AmbientColor,DryT)),Current.AmbientColor,Cover);
		Current.Direct = FMath::Lerp(FMath::Lerp(DryA.Direct,DryB.Direct,DryT), Current.Direct, Cover);
		Current.Ambient = FMath::Lerp(FMath::Lerp(DryA.Ambient,DryB.Ambient,DryT), Current.Ambient, Cover);
	}
	// CDayDesc::GetWorldFog supplies the authored fog RGB independently of
	// each sky object's tint. LScapeSky::Draw uses fog_sky only as the alpha
	// of its sky quad; neither the dome/ramp hue nor cloud fill recolors
	// distance fog. Preserve that separation when adapting AC1 weather.
	SkyFogColor = DisplayColor(Haze);
	FogColor = SkyFogColor;
	FogColor.A = 1.f;
	// Keep the readability adjustment on the storm cloud artwork only.
	const float NightScatter = Cover * (1.f - FMath::SmoothStep(.06f,.35f,Haze.GetLuminance()));
	if (!HasRainDays())
	{
		// Older caches have just the clear day. Keep their AC1 storm layer
		// and lighting until the player reimports the weather records.
		FogColor = FMath::Lerp(FogColor,Frame.WeatherFogColor,Frame.Overcast);
		SkyFogColor = FMath::Lerp(SkyFogColor,Frame.WeatherFogColor,Frame.Overcast);
		FogMin = FMath::Lerp(FogMin,Frame.WeatherFogMin,Frame.Overcast);
		FogMax = FMath::Lerp(FogMax,Frame.WeatherFogMax,Frame.Overcast);
		Current.Direct = FMath::Lerp(Current.Direct,Frame.WeatherDirect,Frame.Overcast);
	}
	// The horizon stays bright near sunset even as the AC1 sun card fades.
	// Use the native palette's display luminance for that transition.
	const float SkyBrightness = Haze.GetLuminance();
	ClearDaylight = Frame.bClearForecast
		? FMath::SmoothStep(.04f, .45f, SkyBrightness) * (1.f - Cover) : 0.f;
	Current.Direction = Frame.LightDirection;
	const ACELegionsSky::FKey::FOverride Default{0, 0, FLinearColor::White};
	for (int32 I = 0; I < Layers.Num(); ++I)
	{
		auto& State = Layers[I];
		auto* Mesh = State.Mesh.Get();
		if (!Mesh)
			continue;
		const auto& L = Sky.Layers[I];
		if (L.CalendarIndex != INDEX_NONE && L.CalendarIndex != CalendarIndex)
		{
			Mesh->SetVisibility(false);
			continue;
		}
		const bool Up = L.Begin == L.End ||
		                (L.Begin < L.End ? Time >= L.Begin && Time < L.End : Time >= L.Begin || Time < L.End);
		const bool SeparateEffectKeys = L.Animation && RainDay;
		const int32 EffectNext = SeparateEffectKeys ? Bracket(DryKeys) : Next;
		const auto& SourceA = SeparateEffectKeys ? DryKeys[EffectNext-1] : A;
		const auto& SourceB = SeparateEffectKeys ? DryKeys[EffectNext] : B;
		const auto* First = SourceA.Objects.Find(L.Name);
		const auto* Second = SourceB.Objects.Find(L.Name);
		const auto& Before = First ? *First : Default;
		const float LayerT = SeparateEffectKeys ? (Time-SourceA.Time)/(SourceB.Time-SourceA.Time) : T;
		FLinearColor Color = FLinearColor::LerpUsingHSV(Before.Tint, Second ? Second->Tint : Before.Tint, LayerT);
		if (L.Setup == DayTintSetup || L.Setup == HorizonTintSetup)
			Color.A *= 1.f - Frame.AC1BackdropOpacity;
		const auto* Body = L.Setup == SunSetup ? &Frame.Sun : L.Setup == MoonSetup ? &Frame.Moon : nullptr;
		if (Body)
			Color.A = Body->Opacity;
		if (L.Setup == MoonSetup && Sky.bHasMoonVariants)
		{
			const uint32 Variant = Sky.MoonTextureForDay(Frame.CalendarDay);
			if (Variant != ActiveMoonTexture)
			{
				for (int32 J = 0; J < L.Sections.Num(); ++J)
					if (!L.Sections[J].Additive)
						CastChecked<UMaterialInstanceDynamic>(Mesh->GetMaterial(J))->SetTextureParameterValue(TEXT("ACETexture"),
							MoonTextures.FindChecked(Variant ? Variant : L.Sections[J].Texture).Get());
				ActiveMoonTexture = Variant;
			}
		}
		if (L.Setup == CloudSheetSetup)
		{
			CloudLayerOpacity = Up ? FMath::Clamp(Color.A,0.f,1.f) : 0.f;
			// The haze obscures the celestial layers. A storm cloud is in front
			// of that haze, even at hours when the clear-day cloud sheet sleeps.
			const bool StormSheet = HasRainDays() && Cover > 0.f;
			const int32 Order = StormSheet ? -2399 : BackdropSortPriority + 2 * I;
			if (Mesh->TranslucencySortPriority != Order) Mesh->SetTranslucentSortPriority(Order);
			if (StormSheet)
			{
				// At night the authored fog approaches black. Keep enough scattered
				// light on the sheet for the moving texture to remain distinguishable.
				const FLinearColor CloudLight = FMath::Lerp(FLinearColor(.16f,.18f,.21f),
					FLinearColor(.36f,.40f,.48f), NightScatter);
				FLinearColor StormTint = Haze * .65f + CloudLight;
				StormTint.A = 1.f;
				Color = FMath::Lerp(Color,StormTint,Cover);
			}
			Color.A *= Frame.CloudOpacity;
		}
		const bool Visible = (Body || Up || (L.Setup == CloudSheetSetup && HasRainDays() && Cover > 0.f)) && Color.A > KINDA_SMALL_NUMBER;
		Mesh->SetVisibility(Visible);
		if (!Visible)
			continue;
		if (L.Animation)
		{
			L.Animation->Sample(Frame.Seconds,AnimatedPositions);
			for (int32 J = 0; J < L.Sections.Num(); ++J)
				Mesh->UpdateMeshSection(J,AnimatedPositions,{},{},{},{});
		}
		if (L.Setup == CloudSheetSetup)
		{
			CloudShadowOpacity = FMath::Max(CloudShadowOpacity,FMath::Clamp(Color.A,0.f,1.f)*State.CloudMaterialOpacity);
		}
		const float Span = L.End - L.Begin + (L.End < L.Begin ? 1.f : 0.f);
		// Celestial lifetime comes from AC1 too. Using palette time here would
		// extrapolate the native moon's roll outside its shorter visibility window
		// and make it snap as that unrelated window wraps around midnight.
		const float Phase = Body ? Body->OrbitPhase
			: Span > 0 ? (Time - L.Begin + (Time < L.Begin ? 1.f : 0.f)) / Span : 0;
		auto Sweep = [&](float From, float To) {
			if (!L.West && To < From)
				From -= 360;
			if (L.West && From < To)
				To += 360;
			return FMath::Lerp(From, To, Phase);
		};
		const float Pitch = Before.Pitch + Sweep(L.BeginPitch, L.EndPitch);
		const float Heading = Before.Heading + Sweep(L.BeginHeading, L.EndHeading);
		const FQuat Rotation = FQuat(FVector::YAxisVector, -FMath::DegreesToRadians(Pitch)) *
		                       FQuat(FVector::UpVector, -FMath::DegreesToRadians(Heading));
		if (L.Setup == MoonSetup && !MoonShape.Center.IsNearlyZero())
		{
			// Keep the native orbital roll: a zero-roll look-at turns this artwork
			// upside down early in the night. Transport its authored frame to AC1's
			// bearing, aiming the solid disc rather than the offset glow bounds.
			const FVector NativeDirection = Rotation.RotateVector(MoonShape.Center).GetSafeNormal();
			const FQuat Aim = FQuat::FindBetweenNormals(NativeDirection,Body->Direction) * Rotation;
			const double Scale = Body->TanHalfAngle > 0. && MoonShape.TanHalfAngle > 0.
				? Body->TanHalfAngle / MoonShape.TanHalfAngle : 1.;
			Mesh->SetRelativeRotation(Aim);
			Mesh->SetRelativeScale3D(FVector(Scale));
			// Scaling about the disc keeps its bearing and sky depth fixed, and
			// scales the native halo in proportion instead of leaving a huge glow.
			Mesh->SetRelativeLocation(Aim.RotateVector(MoonShape.Center*(1.-Scale)));
		}
		else
			Mesh->SetRelativeRotation(Body
				? Body->Direction.Rotation().Quaternion() * L.Center.Rotation().Quaternion().Inverse()
				: Rotation);
		auto Tint = DisplayColor(Color);
		// The source sun is an additive LDR flare. Give its emissive pixels
		// the directional light's intensity so it reads through the daytime clouds.
		if (L.Setup == SunSetup)
			Tint *= FMath::Max(1.f, FLighting::SunIntensity(Current.Direct));
		Tint.A = Color.A;
		const bool TintChanged = !State.AppliedTint.IsSet() || State.AppliedTint.GetValue() != Tint;
		State.AppliedTint = Tint;
		for (int32 J = 0; J < L.Sections.Num(); ++J)
		{
			auto* Mid = CastChecked<UMaterialInstanceDynamic>(Mesh->GetMaterial(J));
			const auto& Section = L.Sections[J];
			if (!Section.Velocity[0].IsZero() || !Section.Velocity[1].IsZero())
			{
				FVector2D Offset[2];
				for (int32 Stage = 0; Stage < 2; ++Stage)
				{
					auto Velocity = Section.Velocity[Stage];
					if (L.Setup == CloudSheetSetup && !Frame.CloudDirection.IsNearlyZero())
						Velocity = State.CloudBasis.Along(Rotation.UnrotateVector(Frame.CloudDirection),Velocity.Size());
					Offset[Stage] = FVector2D(ACESkyMotion::Offset(Frame.Seconds,Velocity.X,Section.Offset[Stage].X),
						ACESkyMotion::Offset(Frame.Seconds,Velocity.Y,Section.Offset[Stage].Y));
				}
				Mid->SetVectorParameterValue(TEXT("UVOffset"),FLinearColor(Offset[0].X,Offset[0].Y,Offset[1].X,Offset[1].Y));
			}
			if (TintChanged)
			{
				FLinearColor SectionTint = Tint;
				if (L.Setup == MoonSetup && Section.Additive)
				{
					SectionTint *= Section.Tint.ToFColorSRGB().ReinterpretAsLinear();
					SectionTint.A = Tint.A; // source alpha already lives in MaterialFactor
				}
				Mid->SetVectorParameterValue(TEXT("SkyTint"), SectionTint);
			}
			if (L.Setup == SunSetup && L.Sections[J].Additive)
				Mid->SetScalarParameterValue(TEXT("SunHorizonGlow"),
					ClearDaylight * (1.f - FMath::SmoothStep(0.f,.65f,float(Frame.Sun.Direction.Z))));
			if (L.Setup == SunSetup || L.Setup == AsteroidBeltSetup || L.Setup == IcefireAsteroidBeltSetup)
				Mid->SetScalarParameterValue(TEXT("DaylightBackdrop"), ClearDaylight * SkyBrightness);
		}
	}
	for (const auto* Body : {&Frame.Sun, &Frame.Moon})
		if (Body->Opacity > 0.f && Body->Direction.Z > 0.)
		{
			Current.Direction = -Body->Direction;
			break;
		}
	return Haze;
}
