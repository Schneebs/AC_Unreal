#pragma once

#include "CoreMinimal.h"

namespace ACERuntimeOptions
{
enum class EVisualStyle : int32 { AC1, AC2, Custom };
/** One player switch for every enhanced graphic (Video Options, applies after restart).
 *  Off (default) = stock client: the active style is AC1 and no Custom extras run.
 *  -ACEEnhancedWorld or a developer study flag forces it on, -ACEStockWorld forces it off. */
bool ResolveEnhancedWorld(const TCHAR* CommandLine, bool bSaved);
bool SavedEnhancedWorld();
bool EnhancedWorld();
void SaveEnhancedWorld(bool bEnabled);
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
// Water builds its materials from DAT data at run time; until those are baked it runs only
// in editor builds, and packaged builds keep stock water. Trees use baked parents.
constexpr bool EnhancedWaterAvailable() { return WITH_EDITOR != 0; }
bool SavedEnhancedTrees();
bool SavedEnhancedWater();
bool EnhancedTrees();
bool EnhancedWater();
void SaveEnhancedPart(const TCHAR* Key, bool bEnabled);
}
