#pragma once

#include "CoreMinimal.h"

class UMaterialInstanceDynamic;

/**
 * Live console tuning for the outdoor meadow, grass and broadleaf leaves.
 *
 * Colour values reach the materials as vector parameters and change on the
 * next frame. Distance values are read every streaming update. Density
 * values apply to newly built grass; `ace.Grass.Rebuild` rebuilds it all.
 * `ace.Outdoor.Tuning` prints every current value, ready to paste back.
 */
namespace ACEOutdoorTuning
{
	extern const FName MeadowParameter; // terrain: hill tint, meadow cover, turf base shade, colour patches
	extern const FName GrassParameter;  // blades: brightness, saturation, far-tip lift, far edge (cm)
	extern const FName LeafParameter;   // broadleaf leaves: brightness, saturation
	extern const FName BlendParameter;  // grass tiers: handover edge (cm), band width (cm)
	extern const FName ThinParameter;   // instanced pilot thinning: mid edge (cm), far edge (cm), mid keep, far keep
	extern const FName BladeThinParameter; // instanced pilot per-blade thinning: start (cm), end (cm), blades kept at end, widening
	extern const FName LookParameter;   // instanced pilot far look: ground colour share, widening

	FLinearColor Meadow();
	FLinearColor Grass();
	FLinearColor Leaves();
	FLinearColor Blend();
	FLinearColor Thin();
	FLinearColor Look();
	FLinearColor BladeThin();
	/** Multiplies the clump detail distances (full blades 16 m, single blades 40 m at 1). */
	float LodScale();

	/** Sets the tuning parameters on a material instance (unused ones are ignored). */
	void Apply(UMaterialInstanceDynamic* Material);

	// Grass streaming (AC metres) and density, read live.
	float DetailDistance();
	float DetailReleaseDistance();
	float FarDistance();
	float FarReleaseDistance();
	int32 BuildSlots();
	/** Chebyshev landblock ring out to which grass runs (beyond the full-detail ring 2: far grass only). */
	int32 GrassRing();
	int32 FarDensity();
	int32 NearBlades();
	int32 FarBlades();
	/** Pilot: grass drawn as instanced clumps (-ACEInstancedGrass or ace.Grass.Instanced 1). */
	bool InstancedGrass();
	/** Pilot thinning: clumps kept past the mid and far edges (AC metres, share 0-1). */
	float HillFill();
	float HillDry();
	float HillClump();
	float ThinMidEdge();
	float ThinFarEdge();
	float ThinMidKeep();
	float ThinFarKeep();
}
