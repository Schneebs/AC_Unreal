#pragma once

#include "CoreMinimal.h"

class UACEDatSubsystem;
class UMaterialInstanceDynamic;
class AActor;
struct FACEBuiltEnvCellMesh;

namespace ACEFacilityTorch
{
	inline constexpr uint32 Setup = 0x020001E5u;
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
	TArray<FVector> GetLightPositions(const UACEDatSubsystem& Dat, const FACEBuiltEnvCellMesh& Cell, float WorldScale);
}
