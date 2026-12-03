#include "ACEOutdoorTuning.h"

#include "ACEOutdoorVegetation.h"
#include "HAL/IConsoleManager.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "UObject/UObjectIterator.h"

const FName ACEOutdoorTuning::MeadowParameter(TEXT("ACEMeadowTune"));
const FName ACEOutdoorTuning::GrassParameter(TEXT("ACEGrassTune"));
const FName ACEOutdoorTuning::LeafParameter(TEXT("ACELeafTune"));
const FName ACEOutdoorTuning::BlendParameter(TEXT("ACEGrassBlend"));
const FName ACEOutdoorTuning::ThinParameter(TEXT("ACEGrassThin"));
const FName ACEOutdoorTuning::LookParameter(TEXT("ACEGrassLook"));
const FName ACEOutdoorTuning::BladeThinParameter(TEXT("ACEGrassBladeThin"));

namespace ACEOutdoorTuningValues
{
	// Terrain past the blades.
	float HillTint = .72f;
	float HillCover = .35f;
	float TurfShade = 0.f;
	float Patches = 1.f;
	// Blades.
	float GrassBrightness = 1.f;
	float GrassSaturation = 1.f;
	float FarTips = 1.f;
	// Leaves.
	float LeafBrightness = 1.f;
	float LeafSaturation = 1.f;
	// Streaming and density.
	float DetailDistance = 30.f;
	float DetailRelease = 40.f;
	float FarDistance = 400.f;
	float FarRelease = 420.f;
	float BlendBand = 10.f;
	int32 FarDensity = 42;
	int32 BuildSlots = 6;
	int32 Ring = 0;
	int32 NearBlades = 16;
	int32 FarBlades = 5;
	// Pilot: grass as instanced clumps (one look at every distance) instead of per-cell meshes.
	int32 Instanced = 1;
	// Pilot thinning: share of clumps kept past each edge (AC metres).
	float MidEdge = 100.f;
	float FarEdge = 160.f;
	float MidKeep = 1.f;
	float FarKeep = 1.f;
	// Pilot far look: how far clumps lean to the ground colour, and how much survivors widen.
	float FarGround = .3f;
	float FarWiden = .6f;
	float FarGrow = 2.f;
	float LodScale = 4.f;
	float BladeStart = .25f;
	float BladeKeep = .12f;
	float BladeWiden = .5f;
	float HillFill = .9f;
	float HillDry = .4f;
	float AC2Tex = 0.f;
	float HillClump = 1.f;

	void ApplyEverywhere()
	{
		for (TObjectIterator<UMaterialInstanceDynamic> It; It; ++It)
			if (IsValid(*It)) ACEOutdoorTuning::Apply(*It);
	}

	FAutoConsoleVariableSink ColourSink(FConsoleCommandDelegate::CreateLambda([]
	{
		constexpr int32 Count = 7;
		static FLinearColor Last[Count];
		static bool bFirst = true;
		const FLinearColor Now[Count] = {ACEOutdoorTuning::Meadow(), ACEOutdoorTuning::Grass(), ACEOutdoorTuning::Leaves(),
			ACEOutdoorTuning::Blend(), ACEOutdoorTuning::Thin(), ACEOutdoorTuning::Look(), ACEOutdoorTuning::BladeThin()};
		bool bSame = !bFirst;
		for (int32 Index = 0; Index < Count; ++Index) bSame &= Now[Index] == Last[Index];
		if (bSame) return;
		const bool bWasFirst = bFirst;
		bFirst = false;
		for (int32 Index = 0; Index < Count; ++Index) Last[Index] = Now[Index];
		if (bWasFirst) return;
		ApplyEverywhere();
	}));

#define ACE_TUNE(Name, Variable, Help) \
	FAutoConsoleVariableRef CVar##Variable(TEXT(Name), Variable, TEXT(Help), ECVF_Default)

	ACE_TUNE("ace.Meadow.HillTint", HillTint, "Brightness of the meadow colour on hills past the blades (default .72).");
	ACE_TUNE("ace.Meadow.HillCover", HillCover, "How fully grass terrain takes the meadow colour, 0-1 (default .35).");
	ACE_TUNE("ace.Meadow.TurfShade", TurfShade, "How much darker the ground is under the far blades, 0-1 (default 0).");
	ACE_TUNE("ace.Meadow.Patches", Patches, "Strength of the lush and dry colour patches, 0-2 (default 1).");
	ACE_TUNE("ace.Grass.Brightness", GrassBrightness, "Grass blade brightness multiplier (default 1).");
	ACE_TUNE("ace.Grass.Saturation", GrassSaturation, "Grass blade saturation, 0 grey to 2 vivid (default 1).");
	ACE_TUNE("ace.Grass.FarTips", FarTips, "Extra brightness of far blade tips, 0-2 (default 1).");
	ACE_TUNE("ace.Trees.LeafBrightness", LeafBrightness, "Broadleaf leaf brightness multiplier (default 1).");
	ACE_TUNE("ace.Trees.LeafSaturation", LeafSaturation, "Broadleaf leaf saturation, 0 grey to 2 vivid (default 1).");
	ACE_TUNE("ace.Grass.DetailDistance", DetailDistance, "Metres within which grass is fully detailed (default 30).");
	ACE_TUNE("ace.Grass.DetailRelease", DetailRelease, "Metres beyond which detailed grass drops back (default 40).");
	ACE_TUNE("ace.Grass.FarDistance", FarDistance, "Metres to which grass blades are drawn (default 400).");
	ACE_TUNE("ace.Grass.FarRelease", FarRelease, "Metres beyond which grass blades are removed (default 420).");
	ACE_TUNE("ace.Grass.BlendBand", BlendBand, "Metres over which detailed grass hands over to far grass, ending 1 m inside DetailDistance (default 10).");
	ACE_TUNE("ace.Grass.Ring", Ring, "Pilot: landblock rings (Chebyshev) that run grass; 0 = enough to cover FarDistance, 2-4 (default 0). Applies on the next landblock crossing.");
	ACE_TUNE("ace.Grass.BuildSlots", BuildSlots, "Pilot: instanced grass cells built at once on worker threads, 1-32 (default 6).");
	ACE_TUNE("ace.Grass.FarDensity", FarDensity, "Far grass clumps per cell side, 16-90 (default 42; ace.Grass.Rebuild to see).");
	ACE_TUNE("ace.Grass.NearBlades", NearBlades, "Blades per near clump, 4-32 (default 16; ace.Grass.Rebuild to see).");
	ACE_TUNE("ace.Grass.Instanced", Instanced, "1 draws grass as instanced clumps at every distance (pilot; ace.Grass.Rebuild to apply).");
	ACE_TUNE("ace.Grass.MidEdge", MidEdge, "Pilot: metres past which only MidKeep of the clumps are drawn (default 100; ace.Grass.Rebuild to apply).");
	ACE_TUNE("ace.Grass.FarEdge", FarEdge, "Pilot: metres past which only FarKeep of the clumps are drawn (default 160; ace.Grass.Rebuild to apply).");
	ACE_TUNE("ace.Grass.MidKeep", MidKeep, "Pilot: share of clumps kept past MidEdge, .05-1 (default 1; ace.Grass.Rebuild to apply).");
	ACE_TUNE("ace.Grass.FarKeep", FarKeep, "Pilot: share of clumps kept past FarEdge, .05-1 (default 1; ace.Grass.Rebuild to apply).");
	ACE_TUNE("ace.Grass.FarGround", FarGround, "Pilot: how far distant clumps take the ground colour, 0-1 (default .3).");
	ACE_TUNE("ace.Grass.FarWiden", FarWiden, "Pilot: how much thinned clumps widen to keep cover, 0-2 (default .6).");
	ACE_TUNE("ace.Grass.LodScale", LodScale, "Pilot: clump detail distances x this (full blades 16 m, single blades 40 m at 1), 1-10 (default 4; needs a restart).");
	ACE_TUNE("ace.Grass.BladeStart", BladeStart, "Pilot: share of the full-blade distance where full clumps start thinning blade by blade, 0-.9 (default .25).");
	ACE_TUNE("ace.Grass.BladeKeep", BladeKeep, "Pilot: share of blades a full clump keeps when it hands over to single blades, .02-1 (default .12).");
	ACE_TUNE("ace.Grass.BladeWiden", BladeWiden, "Pilot: how much the kept blades spread to cover for thinned ones, 0-1 (default .5).");
	ACE_TUNE("ace.Grass.FarGrow", FarGrow, "Pilot: extra clump size far away (0 none, 1 = twice the size by 150 m; default 2).");
	ACE_TUNE("ace.Grass.HillFill", HillFill, "Pilot: clump density on grassy BarrenRock hills, 0-1 (default .9; ace.Grass.Rebuild to apply).");
	ACE_TUNE("ace.Grass.HillDry", HillDry, "Pilot: how dry and short hill clumps are, 0-1 (default .4; ace.Grass.Rebuild to apply).");
	ACE_TUNE("ace.Grass.HillClump", HillClump, "Pilot: how patchy hill grass is (tussocks and bare gaps), 0-1 (default 1; ace.Grass.Rebuild to apply).");
	ACE_TUNE("ace.Grass.AC2Tex", AC2Tex, "Pilot: how much the instanced blades take the AC2 grass texture, 0-1 (default 0; needs AC2 portal.dat).");
	ACE_TUNE("ace.Grass.FarBlades", FarBlades, "Blades per far clump, 1-12 (default 5; ace.Grass.Rebuild to see).");
#undef ACE_TUNE

	FAutoConsoleCommand RebuildCommand(TEXT("ace.Grass.Rebuild"),
		TEXT("Rebuilds all streamed grass so density changes show."),
		FConsoleCommandDelegate::CreateLambda([]
		{
			for (TObjectIterator<UACEOutdoorVegetationComponent> It; It; ++It)
				if (IsValid(*It)) It->RebuildCells();
		}));

	// Grass quality presets: -1 leaves the individual cvars alone (launch-line tuning).
	int32 GrassQuality = -1;
	FAutoConsoleVariableRef CVarGrassQuality(TEXT("ace.Grass.Quality"), GrassQuality,
		TEXT("Grass preset: 0 off, 1 low, 2 medium, 3 high; -1 = use the individual ace.Grass cvars (default -1). Rebuilds the grass."), ECVF_Default);
	FAutoConsoleVariableSink QualitySink(FConsoleCommandDelegate::CreateLambda([]
	{
		static int32 Applied = -1;
		if (GrassQuality == Applied) return;
		Applied = GrassQuality;
		if (GrassQuality < 0) return;
		struct FPreset { float Far, MidEdge, FarEdge, MidKeep, FarKeep, Lod; };
		static constexpr FPreset Presets[] = {
			{220.f, 60.f, 110.f, .35f, .2f, 1.75f}, // low
			{360.f, 80.f, 140.f, .5f, .3f, 2.5f},   // medium
			{576.f, 100.f, 160.f, .65f, .4f, 4.f},  // high
		};
		if (IConsoleVariable* Visible = IConsoleManager::Get().FindConsoleVariable(TEXT("ace.Grass.Visible")))
			Visible->Set(GrassQuality > 0 ? 1 : 0, ECVF_SetByConsole);
		if (GrassQuality == 0) return;
		const FPreset& Preset = Presets[FMath::Min(GrassQuality, 3) - 1];
		// A value typed in the console or given on the launch line wins over the preset (tests, tuning).
		auto Put = [](const TCHAR* Name, float& Value, float Target)
		{
			const IConsoleVariable* CVar = IConsoleManager::Get().FindConsoleVariable(Name);
			const uint32 SetBy = CVar ? uint32(CVar->GetFlags()) & ECVF_SetByMask : 0;
			if (SetBy != ECVF_SetByConsole && SetBy != ECVF_SetByCommandline) Value = Target;
		};
		Put(TEXT("ace.Grass.FarDistance"), FarDistance, Preset.Far);
		Put(TEXT("ace.Grass.FarRelease"), FarRelease, Preset.Far + 24.f);
		Put(TEXT("ace.Grass.MidEdge"), MidEdge, Preset.MidEdge);
		Put(TEXT("ace.Grass.FarEdge"), FarEdge, Preset.FarEdge);
		Put(TEXT("ace.Grass.MidKeep"), MidKeep, Preset.MidKeep);
		Put(TEXT("ace.Grass.FarKeep"), FarKeep, Preset.FarKeep);
		// Full blades end at 16 m x this; the biggest saving (the clumps are rebuilt).
		Put(TEXT("ace.Grass.LodScale"), LodScale, Preset.Lod);
		ApplyEverywhere(); // blade thinning distances follow LodScale
		for (TObjectIterator<UACEOutdoorVegetationComponent> It; It; ++It)
			if (IsValid(*It)) It->RebuildCells();
	}));

	FAutoConsoleCommand PrintCommand(TEXT("ace.Outdoor.Tuning"),
		TEXT("Prints every outdoor tuning value."),
		FConsoleCommandDelegate::CreateLambda([]
		{
			for (const TCHAR* Name : {TEXT("ace.Meadow.HillTint"), TEXT("ace.Meadow.HillCover"), TEXT("ace.Meadow.TurfShade"),
				TEXT("ace.Meadow.Patches"), TEXT("ace.Grass.Brightness"), TEXT("ace.Grass.Saturation"), TEXT("ace.Grass.FarTips"),
				TEXT("ace.Trees.LeafBrightness"), TEXT("ace.Trees.LeafSaturation"), TEXT("ace.Grass.DetailDistance"),
				TEXT("ace.Grass.DetailRelease"), TEXT("ace.Grass.FarDistance"), TEXT("ace.Grass.FarRelease"), TEXT("ace.Grass.BlendBand"),
				TEXT("ace.Grass.FarDensity"), TEXT("ace.Grass.NearBlades"), TEXT("ace.Grass.FarBlades"), TEXT("ace.Grass.Instanced"),
				TEXT("ace.Grass.MidEdge"), TEXT("ace.Grass.FarEdge"), TEXT("ace.Grass.MidKeep"), TEXT("ace.Grass.FarKeep"),
				TEXT("ace.Grass.FarGround"), TEXT("ace.Grass.FarWiden"), TEXT("ace.Grass.FarGrow"), TEXT("ace.Grass.HillFill"), TEXT("ace.Grass.HillDry"), TEXT("ace.Grass.AC2Tex"), TEXT("ace.Grass.HillClump")})
				if (IConsoleVariable* Variable = IConsoleManager::Get().FindConsoleVariable(Name))
					UE_LOG(LogTemp, Display, TEXT("%s %s"), Name, *Variable->GetString());
		}));
}


FLinearColor ACEOutdoorTuning::Meadow()
{
	return FLinearColor(FMath::Max(ACEOutdoorTuningValues::HillTint, 0.f), FMath::Clamp(ACEOutdoorTuningValues::HillCover, 0.f, 1.f), FMath::Clamp(ACEOutdoorTuningValues::TurfShade, 0.f, 1.f),
		FMath::Clamp(ACEOutdoorTuningValues::Patches, 0.f, 2.f));
}

FLinearColor ACEOutdoorTuning::Grass()
{
	return FLinearColor(FMath::Max(ACEOutdoorTuningValues::GrassBrightness, 0.f), FMath::Clamp(ACEOutdoorTuningValues::GrassSaturation, 0.f, 2.f), FMath::Clamp(ACEOutdoorTuningValues::FarTips, 0.f, 2.f),
		ACEOutdoorTuningValues::FarDistance * 100.f);
}

FLinearColor ACEOutdoorTuning::Blend()
{
	// Detailed cells cover everything within DetailDistance of the camera, so the
	// handover must finish just inside it.
	const float Edge = FMath::Max(DetailDistance() - 1.f, 2.f);
	const float Band = FMath::Clamp(ACEOutdoorTuningValues::BlendBand, .5f, Edge);
	return FLinearColor(Edge * 100.f, Band * 100.f, 0.f, 0.f);
}

FLinearColor ACEOutdoorTuning::Thin()
{
	return FLinearColor(ThinMidEdge() * 100.f, ThinFarEdge() * 100.f, ThinMidKeep(), ThinFarKeep());
}

FLinearColor ACEOutdoorTuning::BladeThin()
{
	// Thinning ends a little before the full-blade distance, so the swap to single blades shows no change.
	const float End = LodScale() * 16.f * 100.f * .9f;
	return FLinearColor(End * FMath::Clamp(ACEOutdoorTuningValues::BladeStart, 0.f, .9f), End,
		FMath::Clamp(ACEOutdoorTuningValues::BladeKeep, .02f, 1.f), FMath::Clamp(ACEOutdoorTuningValues::BladeWiden, 0.f, 1.f));
}

float ACEOutdoorTuning::LodScale() { return FMath::Clamp(ACEOutdoorTuningValues::LodScale, 1.f, 10.f); }

FLinearColor ACEOutdoorTuning::Look()
{
	return FLinearColor(FMath::Clamp(ACEOutdoorTuningValues::FarGround, 0.f, 1.f), FMath::Clamp(ACEOutdoorTuningValues::FarWiden, 0.f, 2.f), FMath::Clamp(ACEOutdoorTuningValues::FarGrow, 0.f, 3.f), FMath::Clamp(ACEOutdoorTuningValues::AC2Tex, 0.f, 1.f));
}

FLinearColor ACEOutdoorTuning::Leaves()
{
	return FLinearColor(FMath::Max(ACEOutdoorTuningValues::LeafBrightness, 0.f), FMath::Clamp(ACEOutdoorTuningValues::LeafSaturation, 0.f, 2.f), 0.f, 0.f);
}

void ACEOutdoorTuning::Apply(UMaterialInstanceDynamic* Material)
{
	if (!Material) return;
	FLinearColor Ignored;
	if (Material->GetVectorParameterValue(FHashedMaterialParameterInfo(MeadowParameter), Ignored))
		Material->SetVectorParameterValue(MeadowParameter, Meadow());
	if (Material->GetVectorParameterValue(FHashedMaterialParameterInfo(GrassParameter), Ignored))
		Material->SetVectorParameterValue(GrassParameter, Grass());
	if (Material->GetVectorParameterValue(FHashedMaterialParameterInfo(LeafParameter), Ignored))
		Material->SetVectorParameterValue(LeafParameter, Leaves());
	if (Material->GetVectorParameterValue(FHashedMaterialParameterInfo(BlendParameter), Ignored))
		Material->SetVectorParameterValue(BlendParameter, Blend());
	if (Material->GetVectorParameterValue(FHashedMaterialParameterInfo(ThinParameter), Ignored))
		Material->SetVectorParameterValue(ThinParameter, Thin());
	if (Material->GetVectorParameterValue(FHashedMaterialParameterInfo(LookParameter), Ignored))
		Material->SetVectorParameterValue(LookParameter, Look());
	if (Material->GetVectorParameterValue(FHashedMaterialParameterInfo(BladeThinParameter), Ignored))
		Material->SetVectorParameterValue(BladeThinParameter, BladeThin());
}

float ACEOutdoorTuning::DetailDistance() { return FMath::Max(ACEOutdoorTuningValues::DetailDistance, 0.f); }
float ACEOutdoorTuning::DetailReleaseDistance() { return FMath::Max(ACEOutdoorTuningValues::DetailRelease, DetailDistance()); }
float ACEOutdoorTuning::FarDistance() { return FMath::Max(ACEOutdoorTuningValues::FarDistance, 10.f); }
float ACEOutdoorTuning::FarReleaseDistance() { return FMath::Max(ACEOutdoorTuningValues::FarRelease, FarDistance()); }
int32 ACEOutdoorTuning::GrassRing()
{
	// A ring-r block can be as close as (r-1)*192 m to a viewer at the edge of the centre block.
	const int32 Ring = ACEOutdoorTuningValues::Ring > 0 ? ACEOutdoorTuningValues::Ring : FMath::CeilToInt(FarDistance() / 192.f);
	return FMath::Clamp(Ring, 2, 4);
}
int32 ACEOutdoorTuning::BuildSlots() { return FMath::Clamp(ACEOutdoorTuningValues::BuildSlots, 1, 32); }
int32 ACEOutdoorTuning::FarDensity() { return FMath::Clamp(ACEOutdoorTuningValues::FarDensity, 16, 90); }
int32 ACEOutdoorTuning::NearBlades() { return FMath::Clamp(ACEOutdoorTuningValues::NearBlades, 4, 32); }
int32 ACEOutdoorTuning::FarBlades() { return FMath::Clamp(ACEOutdoorTuningValues::FarBlades, 1, 12); }
bool ACEOutdoorTuning::InstancedGrass()
{
	static const bool bCommandLine = FParse::Param(FCommandLine::Get(), TEXT("ACEInstancedGrass"));
	return bCommandLine || ACEOutdoorTuningValues::Instanced != 0;
}

// The material fades each level in over the 12 m before its edge, so edges stay
// at least that far apart, and keeps never rise with distance.
float ACEOutdoorTuning::HillFill() { return FMath::Clamp(ACEOutdoorTuningValues::HillFill, 0.f, 1.f); }
float ACEOutdoorTuning::HillClump() { return FMath::Clamp(ACEOutdoorTuningValues::HillClump, 0.f, 1.f); }
float ACEOutdoorTuning::HillDry() { return FMath::Clamp(ACEOutdoorTuningValues::HillDry, 0.f, 1.f); }
float ACEOutdoorTuning::ThinMidEdge() { return FMath::Clamp(ACEOutdoorTuningValues::MidEdge, 14.f, 400.f); }
float ACEOutdoorTuning::ThinFarEdge() { return FMath::Clamp(ACEOutdoorTuningValues::FarEdge, ThinMidEdge() + 12.f, 412.f); }
float ACEOutdoorTuning::ThinMidKeep() { return FMath::Clamp(ACEOutdoorTuningValues::MidKeep, .05f, 1.f); }
float ACEOutdoorTuning::ThinFarKeep() { return FMath::Clamp(ACEOutdoorTuningValues::FarKeep, .05f, ThinMidKeep()); }
