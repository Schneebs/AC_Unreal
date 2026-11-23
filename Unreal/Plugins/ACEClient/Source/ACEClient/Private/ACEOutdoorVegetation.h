#pragma once

#include "Components/ActorComponent.h"
#include "Dat/ACELandblockMeshBuilder.h"
#include "ACEOutdoorVegetation.generated.h"

class AACELandblockActor;
class UACEDatSubsystem;
class UMaterialInterface;
class UProceduralMeshComponent;

namespace ACEOutdoorVegetation
{
	struct FGroundTile
	{
		int32 Types[4] = {};
		TArray<FColor> Weights;
		const TArray<FColor>* SharedColors = nullptr;
		TArray<FColor> OwnedColors;
		int32 ColorWidth = 0;
		int32 ColorHeight = 0;

		// U and V increase along the AC cell axes. The stock paint UVs reverse both.
		FVector4f SampleWeights(float U, float V) const;
		FLinearColor SampleColor(float U, float V) const;
	};

	class FGroundSampler
	{
	public:
		FGroundSampler(UACEDatSubsystem& Dat, const FACEBuiltLandblockMesh& Land);
		const FGroundTile* GetTile(int32 CellX, int32 CellY);

	private:
		FACELandblockMeshBuilder Builder;
		const FACEBuiltLandblockMesh& Land;
		TMap<uint32, const FACEBuiltLandblockSection*> Sections;
		TMap<uint32, FGroundTile> Tiles;
	};

	UMaterialInterface* GetGroundCoverMaterial();
	void Attach(AACELandblockActor& Block, UACEDatSubsystem& Dat);
	void Clear(AACELandblockActor& Block);
	void SetEnabled(AACELandblockActor& Block, bool bEnabled);
	void BuildForView(AACELandblockActor& Block, UACEDatSubsystem& Dat, const FVector& ViewerWorld);
}

/** Streams decorative ground cover beside the view while the landblock's detail is active. */
UCLASS(NotBlueprintable, Transient)
class UACEOutdoorVegetationComponent final : public UActorComponent
{
	GENERATED_BODY()

public:
	UACEOutdoorVegetationComponent();
	void SetDat(UACEDatSubsystem& InDat);
	void UpdateForView(const FVector& ViewerWorld, int32 CellBudget);

protected:
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* TickFunction) override;

private:
	struct FStreamedCell
	{
		TWeakObjectPtr<UProceduralMeshComponent> Mesh;
		bool bGrass = false;
		bool bDetailedGrass = false;
		bool bDetailedClover = false;
	};

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInterface> GroundCoverMaterial;

	TWeakObjectPtr<UACEDatSubsystem> Dat;
	TMap<int32, FStreamedCell> Cells;
	TOptional<FVector> LastSettledView;
	bool bBuiltRockBatch = false;
};
