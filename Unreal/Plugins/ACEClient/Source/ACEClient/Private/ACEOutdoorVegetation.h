#pragma once

#include "Components/ActorComponent.h"
#include "Dat/ACELandblockMeshBuilder.h"
#include "Subsystems/WorldSubsystem.h"
#include "ACEOutdoorVegetation.generated.h"

class AACELandblockActor;
class UACEDatSubsystem;
class UMaterialInterface;
class UMaterialInstanceDynamic;
class UProceduralMeshComponent;

namespace ACEOutdoorVegetation
{
	bool SupportsImportedGrass();
#if WITH_EDITOR
	UMaterialInterface* BakeLegionsGrassMaterial();
#endif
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
	void AddTreeBranches(AACELandblockActor& Block, uint32 SetupId, const FTransform& Tree);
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

/** Recent local boot contacts shared by the opt-in meadow material for this world. */
UCLASS(Transient)
class UACEMeadowFootprints final : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	UMaterialInterface* GetMaterial(UMaterialInterface* Base);
	void Sample(const FVector& Feet, bool bGrounded, const AActor* Walker, UACEDatSubsystem& Dat);
	void Reset();

private:
	void UpdateMaterial(double Now);
	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> Material;
	TWeakObjectPtr<const AActor> LastWalker;
	TOptional<FVector> Previous;
	FVector LastStep = FVector::ZeroVector;
	double LastStepTime = -1.;
	double NextUpdate = 0.;
	int32 NextStep = 0;
	bool bLeft = false;
	bool bHasActiveSteps = false;
	struct FStep
	{
		FVector2D Position = FVector2D::ZeroVector;
		double Heading = 0.;
		double Time = -1.;
		int32 Passes = 1;
		double RecoveryDeadline() const { return Time + 4.4 + 5.5 * (Passes - 1); }
	};
	FStep Steps[16];
};
