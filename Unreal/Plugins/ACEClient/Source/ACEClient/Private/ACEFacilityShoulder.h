#pragma once

#include "ProceduralMeshComponent.h"
#include "ACEFacilityShoulder.generated.h"

struct FACEBuiltSetupPart;
class IConsoleVariable;
class UACEDatSubsystem;
class UMaterialInstanceDynamic;

struct FFacilityShoulderPreview
{
	static constexpr int32 LeftShoulder = 23;
	static constexpr uint32 MosswartHead = 0x010003B7;
	static constexpr uint32 PaintedShell = 0x08000997;
	static int32 FindMatchingShell(UProceduralMeshComponent& Mesh, const FACEBuiltSetupPart& Part);
	static void ApplyMatchingSculpt(UProceduralMeshComponent& Mesh, int32 Slot);
	static TSharedPtr<FFacilityShoulderPreview> Bind(UProceduralMeshComponent& Mesh, const FACEBuiltSetupPart& Part);
	bool SetShape(bool bRound, bool bSculpt, bool bApproved);
	static UTexture2D* GetHighResolutionPaint();

	TWeakObjectPtr<UProceduralMeshComponent> Mesh;
	FProcMeshSection Original;
	FProcMeshSection Rounded;
	FProcMeshSection Sculpted;
	int32 Slot = INDEX_NONE;
private:
	void OnBrowChanged(IConsoleVariable*);
	bool bRounded = false;
	bool bSculpted = false;
	bool bPinnedApproved = false;
	bool bCachedSculptRounded = false;
	int32 CachedProfile = INDEX_NONE;
};

struct FFacilityMaskLook
{
	bool bRounded = false;
	bool bSculpted = false;
	bool bHD = false;
};

USTRUCT()
struct FFacilityMaskPiece
{
	GENERATED_BODY()
	TSharedPtr<FFacilityShoulderPreview> Shape;
	FFacilityMaskLook Look;
	UPROPERTY(Transient) TObjectPtr<UMaterialInterface> OriginalMaterial;
	UPROPERTY(Transient) TObjectPtr<UMaterialInstanceDynamic> DetailMaterial;
};

/** Per-character state allocated only for the local Facility Hub preview. */
UCLASS(Transient)
class UACEFacilityMaskPreview : public UObject
{
	GENERATED_BODY()
public:
	static constexpr int32 PartIndices[] = {FFacilityShoulderPreview::LeftShoulder, 16, 24};
	void Reset();
	void Rebind(int32 PartIndex, UProceduralMeshComponent* Mesh, const FACEBuiltSetupPart* Part);
	void UpdateLighting(UACEDatSubsystem& InDat, bool bInterior, bool bEnclosed);
	FString ToggleSet();
	FString ToggleShoulderTexture();
	FString ToggleShoulderDetail();
	FString ToggleShoulderRounding();
private:
	bool Apply(FFacilityMaskPiece& Piece, FFacilityMaskLook Look, bool bApproved);
	FString SetFullSet(bool bEnable);
	void OnGeometryOnlyChanged(IConsoleVariable*);
	UPROPERTY(Transient) FFacilityMaskPiece Pieces[3];
	TWeakObjectPtr<UACEDatSubsystem> Dat;
	bool bSetActive = false;
	bool bInside = false;
	bool bEnclosedCell = false;
};
