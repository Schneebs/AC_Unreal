#pragma once

#include "CoreMinimal.h"

class UMaterial;
class UMaterialEditorOnlyData;
class UMaterialExpression;
class UMaterialExpressionTextureSampleParameter2D;

namespace ACEOutdoorBushStudy
{
	inline constexpr const TCHAR* SpeciesParameter = TEXT("OutdoorBushSpecies");

	bool IsEnabled();
	float SpeciesForSurface(uint32 SurfaceId);

#if WITH_EDITORONLY_DATA
	UMaterialExpression* WireMaterial(UMaterial* Material, UMaterialEditorOnlyData* Editor,
		UMaterialExpressionTextureSampleParameter2D* Sample, UMaterialExpression* Albedo);
#endif
}
