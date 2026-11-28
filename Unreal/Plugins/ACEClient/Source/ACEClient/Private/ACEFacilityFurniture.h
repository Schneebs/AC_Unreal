#pragma once

#include "CoreMinimal.h"

class UACEDatSubsystem;
class UInstancedStaticMeshComponent;
enum class EACEHubFinish : uint8;
struct FProcMeshSection;

namespace ACEFurniture
{
	bool IsEligible(uint32 SetupId);
	UInstancedStaticMeshComponent* CreateVisual(UACEDatSubsystem& Dat,
		UInstancedStaticMeshComponent& Stock, float WorldScale, uint32 SetupId, int32 PlacementId = 101);
	void ApplyFinish(UACEDatSubsystem& Dat, UInstancedStaticMeshComponent& Stock,
		UInstancedStaticMeshComponent& Visual, uint32 SetupId, bool bPilotOak = false);
	FProcMeshSection RoundFacilityPropEdges(const FProcMeshSection& Source, float WorldScale, EACEHubFinish Finish);
}
