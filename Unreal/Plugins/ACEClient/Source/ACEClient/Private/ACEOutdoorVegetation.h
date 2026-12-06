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
class UInstancedStaticMeshComponent;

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
		/** Shared across samplers so its TexMerge and terrain-surface caches stay warm. */
		FACELandblockMeshBuilder& Builder;
		const FACEBuiltLandblockMesh& Land;
		TMap<uint32, const FACEBuiltLandblockSection*> Sections;
		TMap<uint32, FGroundTile> Tiles;
	};

	/** A meadow stone poking through the grass (AC world metres). */
	struct FMeadowStone
	{
		FVector2D Center;
		float Radius = 0.f;
		float Height = 0.f;
		uint32 Seed = 0;
	};
	inline constexpr double MeadowStoneGrid = 4.;
	/** The stone in world square (GX, GY) of MeadowStoneGrid metres, if any: the rock pass draws it, the grass clears around it. */
	bool MeadowStoneAt(int32 GX, int32 GY, FMeadowStone& Out);

	UMaterialInterface* GetGroundCoverMaterial();
	/** Plain or meadow cover graph as a saved parent (the bake commandlet saves both). */
	UMaterialInterface* CoverMaterialParent(bool bMeadow);
	void Attach(AACELandblockActor& Block, UACEDatSubsystem& Dat);
	void Clear(AACELandblockActor& Block, bool bKeepInstanced = false);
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
	/** Takes a cell mesh built on a worker and uploaded by the shared budgeted queue. */
	void AdoptCellMeshes(int32 Key, TArrayView<const TWeakObjectPtr<UProceduralMeshComponent>> Meshes,
		bool bGrass, bool bDetailedGrass, bool bDetailedClover);
	/** Drops a worker build the queue discarded, so the cell can be requested again. */
	void ForgetCellBuild(int32 Key);
	/** Drops the per-cell meshes (UpdateForView) but keeps the instanced grass. */
	void ResetStreamedCells();
	/** Drops every streamed cell so it is rebuilt with the current tuning (ace.Grass.Rebuild). */
	void RebuildCells();
	/** Pilot: whether a worker build for this cell and thinning level is still wanted. */
	bool WantsInstancedBuild(int32 Key, int32 Level) const;
	/** Pilot: creates and registers one clump list of a worker-built cell (game thread, budgeted). */
	UInstancedStaticMeshComponent* CreateInstancedPart(int32 Variant, TArray<FTransform>& Transforms, TArray<float>& CustomData);
	/** Pilot: swaps a cell's clump lists for a finished replacement. */
	/** Returns the level the cell drew before (-1: none), for the streaming stats. */
	int32 AdoptInstancedCell(int32 Key, int32 Level, TArrayView<const TWeakObjectPtr<UInstancedStaticMeshComponent>> Parts);
	/** Pilot: drops a worker build the adoption queue discarded. */
	void ForgetInstancedBuild(int32 Key, int32 Level);

protected:
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* TickFunction) override;
	virtual void OnUnregister() override;

private:
	struct FStreamedCell
	{
		/** Streamed cells arrive in several pieces; synchronous builds use one mesh. */
		TArray<TWeakObjectPtr<UProceduralMeshComponent>, TInlineAllocator<4>> Meshes;
		bool bGrass = false;
		bool bDetailedGrass = false;
		bool bDetailedClover = false;
		void DestroyMeshes();
	};

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInterface> GroundCoverMaterial;

	TWeakObjectPtr<UACEDatSubsystem> Dat;
	TMap<int32, FStreamedCell> Cells;
	/** Cells with a worker build or upload outstanding. */
	TSet<int32> InFlight;
	TOptional<FVector> LastSettledView;
	/** One-time debris (rocks, leaf litter, ant mounds), one piece per update so no frame takes all three. */
	int32 RockBatchStage = 0;
	bool bLoggedDebugCells = false;
	bool bBuiltRockBatch = false;

	/** Pilot: grass as instanced clumps, one set of instance lists per cell and thinning level. */
	struct FInstancedCell
	{
		TArray<TWeakObjectPtr<UInstancedStaticMeshComponent>, TInlineAllocator<4>> Parts;
		int32 Level = -1;
		int32 Building = -1;
		void Destroy();
	};
	TMap<int32, FInstancedCell> InstancedCells;
	/** Tree canopies in this landblock (AC metres: X, Y, radius), gathered once; grass thins in their shade. */
	TArray<FVector3f> Canopies;
	bool bCanopiesReady = false;
	bool bInstancedVisible = true;
	double NextInstancedUpdate = 0.;
	void UpdateInstancedGrass(const FVector& ViewerWorld);
	void ClearInstancedGrass();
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
	/** Presses grass at the feet every frame and decays the pressed map toward upright. */
	void UpdateTrample(const FVector& Feet, bool bGrounded, double Now);
	void StampTrample(const FVector2D& Center, double Radius, const FVector2D& Lie, bool bRadial);
	void UploadTrample();
	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> Material;
	UPROPERTY(Transient)
	TObjectPtr<class UTexture2D> TrampleMap;
	/** Pressure (0..2: above 1 holds the grass down longer) and lie direction per texel. */
	TArray<float> TramplePressure;
	TArray<FVector2f> TrampleLie;
	/** World texel coordinate of the map's first texel. */
	FIntPoint TrampleOrigin = FIntPoint::ZeroValue;
	bool bTrampleValid = false;
	bool bTrampleDirty = false;
	bool bTrampleActive = false;
	double LastTrampleUpdate = -1.;
	double NextTrampleUpload = 0.;
	TOptional<FVector2D> LastTrampleFeet;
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
