#pragma once

#include "CoreMinimal.h"

class UACEDatSubsystem;
class UMaterialInstanceDynamic;
class UProceduralMeshComponent;
struct FProcMeshSection;
struct FACEWorldObject;

namespace ACETenassaArmor
{
	inline constexpr int32 TorsoPart = 9;
	inline constexpr uint32 Breastplate = 0x0100398Cu;
	inline constexpr uint32 ReawakenerTorso = 0x010041DAu;
	inline constexpr float ChestWear = 1.15f;
	bool IsReawakenerLimb(uint32 MeshId);
	UMaterialInstanceDynamic* Apply(UProceduralMeshComponent& Mesh, UACEDatSubsystem& Dat, uint32 MeshId,
		float WorldScale, bool bInterior, bool bEnclosed, bool bWear = true);
	int32 RefineOutfitPart(UProceduralMeshComponent& Mesh, uint32 MeshId, float WorldScale);
	int32 RefineChainmailDrape(UProceduralMeshComponent& Mesh, TConstArrayView<int32> Sections, int32 Part, float WorldScale);
	bool RefineYoroiContour(UProceduralMeshComponent& Mesh, int32 Section, double MaxOffset);
	int32 RefineYoroiFace(UProceduralMeshComponent& Mesh, TConstArrayView<int32> Sections);
	enum class EMaridHeadDetail : uint8 { None, Hair, Eyes };
	EMaridHeadDetail ClassifyMaridHeadSection(const FProcMeshSection& Section, float WorldScale);
	int32 RefineVendorContour(UProceduralMeshComponent& Mesh, TConstArrayView<int32> Sections, bool bHead, float WorldScale);
	TArray<UMaterialInstanceDynamic*> ApplyOutfitWear(UProceduralMeshComponent& Mesh, UACEDatSubsystem& Dat,
		uint32 MeshId, bool bInterior, bool bEnclosed);
	bool SaveAppearance(const FACEWorldObject& Object, const FString& File);
	bool LoadAppearance(FACEWorldObject& Object, const FString& File);
}
