#pragma once

#include "CoreMinimal.h"

class UACEDatSubsystem;
class UMaterialInstanceDynamic;
class AActor;
struct FACEBuiltEnvCellMesh;

namespace ACEFacilityTorch
{
	inline constexpr uint32 Setup = 0x020001E5u;
	// Stock wall torches sharing the Hub sconce mesh and flame (they differ only
	// in light falloff and flicker script). Together about 30,000 dungeon placements.
	inline bool IsTorch(uint32 SetupId)
	{
		return SetupId == Setup || SetupId == 0x020001EBu || SetupId == 0x0200026Eu || SetupId == 0x0200026Du;
	}
	inline const FName MountTag(TEXT("ACEFacilityTorchMount"));
	inline const FName SoftGlowTag(TEXT("ACEFacilitySoftTorchGlow"));
	TArray<FVector> GetFlamePositions(const UACEDatSubsystem& Dat, const FACEBuiltEnvCellMesh& Cell, float WorldScale);
	void FeatherGlow(UACEDatSubsystem& Dat, UMaterialInstanceDynamic& Material);
	void SetSoftGlow(UACEDatSubsystem& Dat, AActor& Sconce, bool bEnabled);
}

namespace ACEFacilityLantern
{
	inline constexpr uint32 BowlSetup = 0x020017CFu;
	inline constexpr uint32 LightSetup = 0x02000834u;
	// Warm stock fixtures lit like the Hub lantern: house floor lamps and candle
	// stands, table lamps, braziers and the hearth. Their authored lights are
	// otherwise dropped in rooms that can see outside.
	inline bool IsLantern(uint32 SetupId)
	{
		switch (SetupId)
		{
		case LightSetup:
		case 0x020005D9u: case 0x020005D8u: // standing lamps (26,000 in houses)
		case 0x020001BDu: // table lamp
		case 0x02000242u: case 0x02000229u: case 0x02000285u: // braziers
		case 0x02000081u: // hearth
			return true;
		default: return false;
		}
	}
	TArray<FVector> GetLightPositions(const UACEDatSubsystem& Dat, const FACEBuiltEnvCellMesh& Cell, float WorldScale);
}
