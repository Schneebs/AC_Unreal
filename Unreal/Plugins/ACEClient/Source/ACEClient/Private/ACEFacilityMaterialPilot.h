#pragma once

#include "ACEEnvCellActor.h"

class UACEDatSubsystem;
class UMaterialInterface;
class UMaterialInstanceDynamic;

namespace ACEFacilityMaterialPilot
{
	// Private keys for scoped room bindings and their material cache entries.
	inline constexpr EACEHubFinish Stone = static_cast<EACEHubFinish>(253);
	inline constexpr EACEHubFinish Oak = static_cast<EACEHubFinish>(254);
	inline constexpr EACEHubFinish Iron = static_cast<EACEHubFinish>(255);

	UMaterialInstanceDynamic* CreateMaterial(UACEDatSubsystem& Dat, UMaterialInterface* Source, bool bStone);
}
