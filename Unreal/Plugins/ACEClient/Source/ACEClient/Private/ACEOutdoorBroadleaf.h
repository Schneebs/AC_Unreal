#pragma once

#include "CoreMinimal.h"

class AActor;
class UACEDatSubsystem;
class UInstancedStaticMeshComponent;

/**
 * Custom-visuals canopy for the common grassland broadleaf. The stock batch
 * keeps collision and shadows; a visual-only instanced copy draws the stock
 * trunk with a rounded crown of leaf clumps built from the stock leaf
 * texture, placed where the stock canopy sheets were so the AC silhouette
 * survives. One mesh per setup is shared by every instance. The DATs are not
 * modified.
 */
class UMaterialInterface;

namespace ACEOutdoorBroadleaf
{
	bool IsEnabled();
	/** Shared parents: built in the editor, baked to /Game/ACE/RuntimeMaterials for cooked builds. */
	UMaterialInterface* LeafMaterialParent();
	UMaterialInterface* BarkMaterialParent();
	bool IsBroadleaf(uint32 SetupId);
	UInstancedStaticMeshComponent* CreateVisual(UACEDatSubsystem& Dat, UInstancedStaticMeshComponent& Stock,
		float WorldScale, uint32 SetupId, int32 PlacementId);
	/**
	 * Swaying broadleaves are live actors, so they keep their authored sheets;
	 * their leaves switch to the tinted foliage material.
	 */
	void RefineLiveTree(UACEDatSubsystem& Dat, AActor& Tree, uint32 SetupId);
}
