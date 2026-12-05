#pragma once

#include "CoreMinimal.h"

namespace ACERuntimeOptions
{
enum class EVisualStyle : int32 { AC1, AC2, Custom };
EVisualStyle SavedVisualStyle();
EVisualStyle ActiveVisualStyle();
void SaveVisualStyle(EVisualStyle Style);
bool CustomVisualsActive();

FString SavedLegionsDirectory();
FString ActiveLegionsGrassDirectory();
void SaveLegionsDirectory(const FString& DirectoryOrFile);

bool SavedEnhancedOutdoorGround();
bool SavedLegionsGrass();
bool EnhancedOutdoorGround();
void SaveCustomGrass(bool bEnhancedGround, bool bLegionsGrass);
}
