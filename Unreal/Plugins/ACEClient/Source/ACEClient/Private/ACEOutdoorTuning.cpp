#include "ACEOutdoorTuning.h"

#include "ACEOutdoorVegetation.h"
#include "HAL/IConsoleManager.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "UObject/UObjectIterator.h"

const FName ACEOutdoorTuning::MeadowParameter(TEXT("ACEMeadowTune"));
const FName ACEOutdoorTuning::GrassParameter(TEXT("ACEGrassTune"));
const FName ACEOutdoorTuning::LeafParameter(TEXT("ACELeafTune"));
const FName ACEOutdoorTuning::BlendParameter(TEXT("ACEGrassBlend"));

namespace ACEOutdoorTuningValues
{
	// Terrain past the blades.
	float HillTint = .60f;
	float HillCover = .90f;
	float TurfShade = .22f;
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
	float FarDistance = 200.f;
	float FarRelease = 216.f;
	float BlendBand = 10.f;
	int32 FarDensity = 42;
	int32 NearBlades = 16;
	int32 FarBlades = 5;
	// Pilot: grass as instanced clumps (one look at every distance) instead of per-cell meshes.
	int32 Instanced = 0;

	void ApplyEverywhere()
	{
		for (TObjectIterator<UMaterialInstanceDynamic> It; It; ++It)
			if (IsValid(*It)) ACEOutdoorTuning::Apply(*It);
	}

	FAutoConsoleVariableSink ColourSink(FConsoleCommandDelegate::CreateLambda([]
	{
		static FLinearColor Last[4] = {FLinearColor(-1, -1, -1, -1), FLinearColor(-1, -1, -1, -1), FLinearColor(-1, -1, -1, -1), FLinearColor(-1, -1, -1, -1)};
		const FLinearColor Now[4] = {ACEOutdoorTuning::Meadow(), ACEOutdoorTuning::Grass(), ACEOutdoorTuning::Leaves(), ACEOutdoorTuning::Blend()};
		if (Now[0] == Last[0] && Now[1] == Last[1] && Now[2] == Last[2] && Now[3] == Last[3]) return;
		const bool bFirst = Last[0].R < 0.f;
		for (int32 Index = 0; Index < 4; ++Index) Last[Index] = Now[Index];
		if (!bFirst) ApplyEverywhere();
	}));

#define ACE_TUNE(Name, Variable, Help) \
	FAutoConsoleVariableRef CVar##Variable(TEXT(Name), Variable, TEXT(Help), ECVF_Default)

	ACE_TUNE("ace.Meadow.HillTint", HillTint, "Brightness of the meadow colour on hills past the blades (default .60).");
	ACE_TUNE("ace.Meadow.HillCover", HillCover, "How fully grass terrain takes the meadow colour, 0-1 (default .90).");
	ACE_TUNE("ace.Meadow.TurfShade", TurfShade, "How much darker the ground is under the far blades, 0-1 (default .22).");
	ACE_TUNE("ace.Meadow.Patches", Patches, "Strength of the lush and dry colour patches, 0-2 (default 1).");
	ACE_TUNE("ace.Grass.Brightness", GrassBrightness, "Grass blade brightness multiplier (default 1).");
	ACE_TUNE("ace.Grass.Saturation", GrassSaturation, "Grass blade saturation, 0 grey to 2 vivid (default 1).");
	ACE_TUNE("ace.Grass.FarTips", FarTips, "Extra brightness of far blade tips, 0-2 (default 1).");
	ACE_TUNE("ace.Trees.LeafBrightness", LeafBrightness, "Broadleaf leaf brightness multiplier (default 1).");
	ACE_TUNE("ace.Trees.LeafSaturation", LeafSaturation, "Broadleaf leaf saturation, 0 grey to 2 vivid (default 1).");
	ACE_TUNE("ace.Grass.DetailDistance", DetailDistance, "Metres within which grass is fully detailed (default 30).");
	ACE_TUNE("ace.Grass.DetailRelease", DetailRelease, "Metres beyond which detailed grass drops back (default 40).");
	ACE_TUNE("ace.Grass.FarDistance", FarDistance, "Metres to which grass blades are drawn (default 200).");
	ACE_TUNE("ace.Grass.FarRelease", FarRelease, "Metres beyond which grass blades are removed (default 216).");
	ACE_TUNE("ace.Grass.BlendBand", BlendBand, "Metres over which detailed grass hands over to far grass, ending 1 m inside DetailDistance (default 10).");
	ACE_TUNE("ace.Grass.FarDensity", FarDensity, "Far grass clumps per cell side, 16-90 (default 42; ace.Grass.Rebuild to see).");
	ACE_TUNE("ace.Grass.NearBlades", NearBlades, "Blades per near clump, 4-32 (default 16; ace.Grass.Rebuild to see).");
	ACE_TUNE("ace.Grass.Instanced", Instanced, "1 draws grass as instanced clumps at every distance (pilot; ace.Grass.Rebuild to apply).");
	ACE_TUNE("ace.Grass.FarBlades", FarBlades, "Blades per far clump, 1-12 (default 5; ace.Grass.Rebuild to see).");
#undef ACE_TUNE

	FAutoConsoleCommand RebuildCommand(TEXT("ace.Grass.Rebuild"),
		TEXT("Rebuilds all streamed grass so density changes show."),
		FConsoleCommandDelegate::CreateLambda([]
		{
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
				TEXT("ace.Grass.FarDensity"), TEXT("ace.Grass.NearBlades"), TEXT("ace.Grass.FarBlades"), TEXT("ace.Grass.Instanced")})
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
}

float ACEOutdoorTuning::DetailDistance() { return FMath::Max(ACEOutdoorTuningValues::DetailDistance, 0.f); }
float ACEOutdoorTuning::DetailReleaseDistance() { return FMath::Max(ACEOutdoorTuningValues::DetailRelease, DetailDistance()); }
float ACEOutdoorTuning::FarDistance() { return FMath::Max(ACEOutdoorTuningValues::FarDistance, 10.f); }
float ACEOutdoorTuning::FarReleaseDistance() { return FMath::Max(ACEOutdoorTuningValues::FarRelease, FarDistance()); }
int32 ACEOutdoorTuning::FarDensity() { return FMath::Clamp(ACEOutdoorTuningValues::FarDensity, 16, 90); }
int32 ACEOutdoorTuning::NearBlades() { return FMath::Clamp(ACEOutdoorTuningValues::NearBlades, 4, 32); }
int32 ACEOutdoorTuning::FarBlades() { return FMath::Clamp(ACEOutdoorTuningValues::FarBlades, 1, 12); }
bool ACEOutdoorTuning::InstancedGrass()
{
	static const bool bCommandLine = FParse::Param(FCommandLine::Get(), TEXT("ACEInstancedGrass"));
	return bCommandLine || ACEOutdoorTuningValues::Instanced != 0;
}
