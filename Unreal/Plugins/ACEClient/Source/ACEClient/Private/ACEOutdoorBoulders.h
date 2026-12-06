#pragma once

#include "CoreMinimal.h"

class UACEDatSubsystem;
class UInstancedStaticMeshComponent;

/**
 * Custom-visuals replacement for the stock outdoor boulders. The stock batch
 * keeps collision and shadows; a visual-only instanced copy draws a denser,
 * chipped rock with a world-projected stone surface, moss and base soil.
 * The DATs are not modified.
 */
class UMaterialInterface;

namespace ACEOutdoorBoulders
{
	bool IsEnabled();
	/** Shared parent: built in the editor, baked to /Game/ACE/RuntimeMaterials for cooked builds. */
	UMaterialInterface* RockMaterialParent();
	bool IsBoulder(uint32 SetupId);
	UInstancedStaticMeshComponent* CreateVisual(UACEDatSubsystem& Dat, UInstancedStaticMeshComponent& Stock,
		float WorldScale, uint32 SetupId, int32 PlacementId);
}
