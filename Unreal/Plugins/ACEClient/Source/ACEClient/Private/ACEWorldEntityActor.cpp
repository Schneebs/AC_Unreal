#include "ACEWorldEntityActor.h"
#include "ACERetailTurn.h"
#include "ACERetailUseRange.h"
#include "VR/ACEVRComponent.h"
#include "VR/ACEVRRemoteAvatarComponent.h"
#include "ACEProfiling.h"
#include "ACECharacterAppearanceComponent.h"
#include "ACEScriptComponent.h"
#include "ACEDatSubsystem.h"
#include "ACEClientSubsystem.h"
#include "ACEPlayerController.h"
#include "ACEWorldPresenterComponent.h"
#include "ACETerrainPresenterComponent.h"
#include "ACESession.h"
#include "ACEOpcodes.h"
#include "ACELandblockActor.h"
#include "ACEEnvCellActor.h"
#include "Components/StaticMeshComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/SphereComponent.h"
#include "Components/TextRenderComponent.h"
#include "Components/PrimitiveComponent.h"
#include "ProceduralMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "PhysicsEngine/BodySetup.h"
#include "Engine/World.h"
#include "Engine/GameInstance.h"
#include "GameFramework/PlayerController.h"
#include "Camera/PlayerCameraManager.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/GameModeBase.h"
#include "ACEBodySweep.h"
#include "ACELedgeSlide.h"

namespace
{
	bool IsRetailPortalEffectSetup(uint32 SetupId)
	{
		switch (SetupId)
		{
		case 0x020001B3u: // Purple
		case 0x020005D2u: // Blue
		case 0x020005D3u: // Green
		case 0x020005D4u: // Orange
		case 0x020005D5u: // Red
		case 0x020005D6u: // Yellow
		case 0x020006F4u: // White
		case 0x020008FDu: // Shadow
		case 0x02000F2Eu: // Broken
		case 0x020019E4u: // Destroyed
			return true;
		default:
			return false;
		}
	}

	// ACE uses creature descriptors for some environmental objects. Their
	// movement spheres still participate in gravity, even when created at rest.
	bool IsEnvironmentalCreature(const AACEWorldEntityActor& Actor)
	{
		return !Actor.bIsPlayer && !Actor.bIsSelf && (Actor.ItemType & ACEItemType::Creature)
			&& (Actor.PhysicsState & ACEPhysicsState::ReportCollisionsAsEnvironment)
			&& !(Actor.ObjectDescriptionFlags & ACEObjectDescFlag::Attackable);
	}

	// GeneratorProfile.Spawn allocates dynamic IDs (ACE ObjectGuid.DynamicMin/Max).
	// Generated drops such as cave-in rocks ignore other objects, but retail
	// CEnvCell still tests their movement spheres against the room. Preserve
	// authored landblock placements, including ethereal items on display.
	bool IsGeneratedDrop(const AACEWorldEntityActor& Actor)
	{
		const uint32 Guid = static_cast<uint32>(Actor.GetACEGuid());
		return Guid >= 0x80000000u && Guid != MAX_uint32 && !Actor.IsWieldedWorldItem()
			&& !Actor.bIsPlayer && !Actor.bIsSelf && !Actor.IsCorpse()
			&& Actor.ItemType && !(Actor.ItemType & (ACEItemType::Creature | ACEItemType::Portal))
			&& !IsRetailPortalEffectSetup(Actor.SetupId)
			&& (Actor.PhysicsState & ACEPhysicsState::Gravity)
			&& (Actor.PhysicsState & ACEPhysicsState::IgnoreCollisions);
	}

	void HideCollisionVisuals(UCapsuleComponent* Proxy, UTextRenderComponent* Label)
	{
		if (Proxy)
		{
			Proxy->SetHiddenInGame(true);
			Proxy->SetVisibility(false);
			Proxy->SetCastShadow(false);
			Proxy->SetRenderInMainPass(false);
			Proxy->SetVisibleInSceneCaptureOnly(false);
		}
		if (Label)
		{
			Label->SetVisibility(false);
			Label->SetHiddenInGame(true);
			Label->SetText(FText::GetEmpty());
		}
	}

	/** Setup selection sphere seeds the broad phase; retail refines per GfxObj. */
	bool TrySetupSelectionCapsule(
		UACEDatSubsystem* Dat, int32 InSetupId, float WorldScale,
		float& OutRadius, float& OutHalfHeight, FVector& OutCenterRel)
	{
		if (!Dat || InSetupId == 0)
		{
			return false;
		}
		FVector3f SelOriginAc = FVector3f::ZeroVector;
		float SelRadiusAc = 0.f;
		float IgnoredStep = 0.f, IgnoredH = 0.f, IgnoredR = 0.f;
		uint32 IgnoredAnim = 0;
		if (!Dat->TryGetSetupPhysics(
			static_cast<uint32>(InSetupId), IgnoredStep, IgnoredH, IgnoredR, IgnoredAnim,
			nullptr, &SelOriginAc, &SelRadiusAc)
			|| SelRadiusAc <= 0.05f)
		{
			return false;
		}
		OutCenterRel = FACEPosition::AceVectorToUnreal(
			FVector(SelOriginAc.X, SelOriginAc.Y, SelOriginAc.Z), WorldScale);
		const float R = FMath::Clamp(SelRadiusAc * WorldScale, 8.f, 2500.f);
		OutRadius = R;
		OutHalfHeight = R;
		return true;
	}

	void ExpandPickFromVisualBounds(
		UACECharacterAppearanceComponent* Appearance, const FTransform& ActorXform,
		float& Radius, float& HalfHeight, FVector& CenterRel)
	{
		if (!Appearance)
		{
			return;
		}
		FBox VisualBox(ForceInit);
		if (!Appearance->GetVisualWorldBounds(VisualBox) || VisualBox.IsValid == 0)
		{
			return;
		}
		const FVector Ext = VisualBox.GetExtent();
		const float GfxR = FMath::Max(Ext.X, Ext.Y);
		const float GfxH = Ext.Z;
		if (GfxR <= 1.f && GfxH <= 1.f)
		{
			return;
		}
		if (GfxR > Radius * 1.15f || GfxH > HalfHeight * 1.15f)
		{
			CenterRel = ActorXform.InverseTransformPosition(VisualBox.GetCenter());
			Radius = FMath::Clamp(FMath::Max(Radius, GfxR), 12.f, 600.f);
			HalfHeight = FMath::Clamp(FMath::Max(HalfHeight, GfxH), 12.f, 600.f);
		}
	}
}

AACEWorldEntityActor::AACEWorldEntityActor()
{
	PrimaryActorTick.bCanEverTick = true;

	Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	SetRootComponent(Root);

	Mesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Mesh"));
	Mesh->SetupAttachment(Root);
	// No engine BasicShapes capsule in UE 5.8 — leave empty. DAT appearance / CollisionProxy
	// own visuals and blocking; this component is only a rare no-DAT fallback (hidden then).
	Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Mesh->SetCanEverAffectNavigation(false);

	CollisionProxy = CreateDefaultSubobject<UCapsuleComponent>(TEXT("CollisionProxy"));
	CollisionProxy->SetupAttachment(Root);
	CollisionProxy->InitCapsuleSize(40.f, 90.f);
	CollisionProxy->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	CollisionProxy->SetHiddenInGame(true);
	CollisionProxy->bDrawOnlyIfSelected = true;
	CollisionProxy->SetVisibility(false);
	CollisionProxy->SetCastShadow(false);
	CollisionProxy->SetCanEverAffectNavigation(false);

	NameLabel = CreateDefaultSubobject<UTextRenderComponent>(TEXT("NameLabel"));
	NameLabel->SetupAttachment(Root);
	NameLabel->SetRelativeLocation(FVector(0.f, 0.f, 120.f));
	NameLabel->SetHorizontalAlignment(EHTA_Center);
	NameLabel->SetWorldSize(28.f);
	NameLabel->SetTextRenderColor(FColor::White);
	NameLabel->SetText(FText::GetEmpty());
	// Retail uses cursor hover blurbs — never draw always-on world nameplates.
	NameLabel->SetVisibility(false);
	NameLabel->SetHiddenInGame(true);

	Appearance = CreateDefaultSubobject<UACECharacterAppearanceComponent>(TEXT("Appearance"));
	Appearance->AddTickPrerequisiteActor(this);
	Appearance->bUseWorldLighting = true;
	Appearance->bHideOwnerMeshes = true;

	ScriptComponent = CreateDefaultSubobject<UACEScriptComponent>(TEXT("ScriptComponent"));
	ScriptComponent->AddTickPrerequisiteComponent(Appearance);
}

void AACEWorldEntityActor::InitializeFromObject(const FACEWorldObject& Object, float InWorldScale, bool bApplyDatAppearance)
{
	// Repeated creature descriptions deliver position and vector changes through
	// their own timestamped events. A queued descriptor can be older than either.
	const bool ExistingRemoteBody = bHaveRemotePredict && ACEGuid == Object.Guid && !ParentGuid && !bAttachedToParent
		&& Object.bHasServerPhysicsDescription && !Object.bIsSelf && !Object.IsCorpse()
		&& (Object.bIsPlayer || (Object.ItemType & ACEItemType::Creature));
	const bool ApplyPlacement = (!Object.bAppearanceOnlyUpdate || ACEGuid != Object.Guid) && !ExistingRemoteBody;
	ACEGuid = Object.Guid;
	ACEName = Object.Name;
	SetupId = Object.SetupId;
	WeenieClassId = Object.WeenieClassId;
    if (MotionTableId != Object.MotionTableId)
    {
        RemoteCycleCommand = 0;
        RemoteCycleRootTrack.Reset();
        RemoteCycleElapsed = 0.f;
        RemoteWalkingMotion.Reset();
    }
	MotionTableId = Object.MotionTableId;
	ItemType = Object.ItemType;
	bIsHouseHook = Object.bIsHouseHook;
	InitialMotionCommand = Object.InitialMotionCommand;
	ObjectDescriptionFlags = Object.ObjectDescriptionFlags;
	bRemoteUseNoncombatant = Object.AllowsDeadPoseInteraction();
	PhysicsState = Object.PhysicsState;
	UseRadius = Object.UseRadius;
	bIsSelf = Object.bIsSelf;
	bIsPlayer = Object.bIsPlayer;
	if (bIsPlayer && !bIsSelf && !FindComponentByClass<UACEVRRemoteAvatarComponent>())
	{
		auto* Remote = NewObject<UACEVRRemoteAvatarComponent>(this);
		AddInstanceComponent(Remote); Remote->RegisterComponent();
		Remote->AddTickPrerequisiteActor(this);
		Remote->AddTickPrerequisiteComponent(Appearance);
		ScriptComponent->AddTickPrerequisiteComponent(Remote);
	}
	// The session has already rejected stale descriptions. A replacement
	// reward NPC can reuse both GUID and Setup; retaining its previous death
	// animation/materials then leaves the new, usable object invisible.
	if (bReceivedDeathMotion && !Object.bDying)
	{
		if (Appearance) Appearance->ClearDeathMotion();
		if (ScriptComponent) ScriptComponent->RestoreMeshVisuals();
		RemoteDeathRootTrack.Reset();
		RemoteMotion = FACEObjectMotionState();
	}
	bReceivedDeathMotion = Object.bDying;
	ParentGuid = Object.ParentGuid;
	ParentLocation = Object.ParentLocation;
	CurrentWieldedLocation = Object.CurrentWieldedLocation;
	WielderId = Object.WielderId;
	WorldScale = InWorldScale;
	ProjectileAmmoType = Object.AmmoType;
	// Keep existing DAT mesh across ObjDesc rebroadcasts — clearing bUsingDatMesh flashed the
	// placeholder capsule every clothing/palette tick (other players blinking).
	const bool bKeepMesh = Appearance && Appearance->HasAppearance()
		&& Appearance->GetSetupId() == Object.SetupId;
	if (!bKeepMesh)
	{
		bUsingDatMesh = false;
		bParticleOnlyAppearance = false;
	}
	if (ParentGuid == 0 && GetAttachParentActor())
	{
		DetachFromActor(FDetachmentTransformRules::KeepWorldTransform);
	}
	bAttachedToParent = false;

	// Local player must never exist as a world entity (duplicate body + blocks movement).
	if (Object.bIsSelf)
	{
		Mesh->SetVisibility(false);
		NameLabel->SetVisibility(false);
		DisableAllCollision();
		SetActorHiddenInGame(true);
		SetActorEnableCollision(false);
		return;
	}

	HideCollisionVisuals(CollisionProxy, NameLabel);

	const float S = Object.GetValidObjectScale();
	HeldWeenieScale = S;
	SetActorScale3D(FVector(S));

	// Script state first — default PhysicsScripts arm only after BindTransforms exist.
	if (ScriptComponent)
	{
		ScriptComponent->InitializeFromObject(Object, WorldScale);
	}

	if (bApplyDatAppearance)
	{
		ApplyDatAppearanceFromObject(Object); // NotifyAppearanceReady inside
	}
	else if (Object.SetupId == 0 && ScriptComponent)
	{
		ScriptComponent->NotifyAppearanceReady(Object.UsesOnOffMotion());
	}

	// Freestanding world objects block the player; ethereal / missiles / corpses / self never do.
	const bool bWorldCollide = ParentGuid == 0 && !Object.bIsSelf && !Object.IsEthereal()
		&& !Object.IsCorpse()
		&& (Object.PhysicsState & ACEPhysicsState::Missile) == 0;
	ConfigureWorldCollision(bWorldCollide);
	if (bWorldCollide && Mesh)
	{
		// Keep the capsule as an invisible collision proxy when DAT mesh is showing.
		Mesh->SetVisibility(!bUsingDatMesh && ParentGuid == 0);
	}
	else
	{
		Mesh->SetVisibility(ParentGuid == 0 && !bUsingDatMesh);
	}

	if (Object.bIsPlayer && Mesh)
	{
		Mesh->SetVectorParameterValueOnMaterials(TEXT("Color"), FVector(0.2f, 0.6f, 1.f));
	}

	if (ParentGuid == 0 && Object.bHasPosition && ApplyPlacement)
	{
		SetActorHiddenInGame(!bCellVisible);
		// Carry CreateObject velocity into the position update. Pre-applying it
		// initializes prediction at the old actor position and suppresses spawn snap.
		AcePhysicsOmega = Object.Omega;
		FACEPosition SpawnPosition = Object.Position;
		if (Object.bIsPlayer && SpawnPosition.bHasContactState)
			SpawnPosition.bHasVelocity = false; // cached F748 on streamed re-entry
		if (Object.bHasPhysicsTimestamps)
		{
			SpawnPosition.bHasTeleportSequence = true;
			SpawnPosition.TeleportSequence = Object.PhysicsTimestamps[ACEPhysicsTimeStamp::Teleport];
		}
		if (Object.bHasVelocity)
		{
			SpawnPosition.bHasVelocity = true;
			SpawnPosition.Velocity = Object.Velocity;
		}
		ApplyACEPosition(SpawnPosition, false);
	}
	else if (ParentGuid != 0)
	{
		ConfigureWorldCollision(false);
		Mesh->SetVisibility(false);
		NameLabel->SetVisibility(false);
		// Stay hidden until AttachToParentActor succeeds — prevents orphan meshes at feet.
		SetActorHiddenInGame(true);
	}

	// ApplyACEPosition already consumes descriptor velocity and resolves the
	// grounded flag. Reapplying it here made grounded runners ballistic again.
	if (Object.bHasVelocity && ApplyPlacement && !Object.bHasPosition && ParentGuid == 0)
	{
		ApplyPhysicsVelocity(Object.Velocity, Object.Omega);
	}
	// Apply after proxy/collision setup as well as after a deferred DAT mesh cook.
	// Those paths must not restore server-invisible marker/creature meshes.
	ApplyPhysicsState(PhysicsState);
	RefreshActorTickEnabled();
}

void AACEWorldEntityActor::DisableAllCollision()
{
	TArray<UPrimitiveComponent*> Prims;
	GetComponents<UPrimitiveComponent>(Prims);
	for (UPrimitiveComponent* Prim : Prims)
	{
		if (Prim)
		{
			Prim->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			Prim->SetGenerateOverlapEvents(false);
			Prim->CanCharacterStepUpOn = ECB_No;
		}
	}
}

void AACEWorldEntityActor::ConfigureAttachedPickCollision()
{
	// Wielded weapons stay ethereal to the player but remain Visibility-queryable for
	// select / right-click identify (retail allows targeting held items).
	SetActorEnableCollision(!bReceivedDeathMotion);
	DisableAllCollision();
	if (Mesh)
	{
		Mesh->SetVisibility(false);
		Mesh->SetHiddenInGame(true);
	}
	HideCollisionVisuals(CollisionProxy, NameLabel);
	if (Appearance && bUsingDatMesh)
	{
		Appearance->ConfigurePartCollision(false, /*bQueryVisibilityOnly*/ true);
	}
	if (CollisionProxy)
	{
		float HalfHeight = 40.f;
		float Radius = 12.f;
		FVector CapsuleCenterRel = FVector(0.f, 0.f, HalfHeight);
		UACEDatSubsystem* Dat = nullptr;
		if (UGameInstance* GI = GetGameInstance())
		{
			Dat = GI->GetSubsystem<UACEDatSubsystem>();
		}
		if (!TrySetupSelectionCapsule(Dat, SetupId, WorldScale, Radius, HalfHeight, CapsuleCenterRel))
		{
			FBox VisualBox(ForceInit);
			if (Appearance && Appearance->GetVisualWorldBounds(VisualBox) && VisualBox.IsValid)
			{
				const FVector Ext = VisualBox.GetExtent();
				CapsuleCenterRel = GetActorTransform().InverseTransformPosition(VisualBox.GetCenter());
				Radius = FMath::Clamp(FMath::Max(Ext.X, Ext.Y), 6.f, 40.f);
				HalfHeight = FMath::Clamp(Ext.Z, 10.f, 110.f);
			}
			else if (Dat)
			{
				float StepAc = 0.5f, HeightAc = 1.f, RadiusAc = 0.2f;
				uint32 IgnoredAnim = 0;
				Dat->TryGetSetupPhysics(static_cast<uint32>(SetupId), StepAc, HeightAc, RadiusAc, IgnoredAnim);
				HalfHeight = FMath::Clamp(HeightAc * WorldScale * 0.5f, 10.f, 110.f);
				Radius = FMath::Clamp(RadiusAc * WorldScale, 6.f, 40.f);
				CapsuleCenterRel = FVector(0.f, 0.f, HalfHeight);
			}
		}
		CollisionProxy->SetRelativeLocation(CapsuleCenterRel);
		CollisionProxy->SetCapsuleSize(Radius, HalfHeight);
		CollisionProxy->SetGenerateOverlapEvents(false);
		CollisionProxy->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
		CollisionProxy->SetCollisionObjectType(ECC_WorldDynamic);
		CollisionProxy->SetCollisionResponseToAllChannels(ECR_Ignore);
		CollisionProxy->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
		CollisionProxy->CanCharacterStepUpOn = ECB_No;
		HideCollisionVisuals(CollisionProxy, NameLabel);
	}
}

void AACEWorldEntityActor::ConfigureWorldCollision(bool bEnable)
{
	// Self never participates in world pick or physics.
	if (bIsSelf)
	{
		DisableAllCollision();
		if (Appearance)
		{
			Appearance->ConfigurePartCollision(false, false);
		}
		SetActorEnableCollision(false);
		return;
	}
	// Attached / parented weapons: pick-only (no blocking).
	if (ParentGuid != 0 || bAttachedToParent)
	{
		ConfigureAttachedPickCollision();
		return;
	}

	SetActorEnableCollision(!bReceivedDeathMotion && !(bIsPlayer && bPendingGroundClamp));
	if (Mesh)
	{
		Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	}

	float StepAc = 0.5f, StepDownAc = .5f, HeightAc = 2.f, RadiusAc = 0.75f;
	uint32 IgnoredAnim = 0;
	UACEDatSubsystem* Dat = nullptr;
	if (UGameInstance* GI = GetGameInstance())
	{
		Dat = GI->GetSubsystem<UACEDatSubsystem>();
		if (Dat)
		{
			Dat->TryGetSetupPhysics(static_cast<uint32>(SetupId), StepAc, HeightAc, RadiusAc, IgnoredAnim, &StepDownAc);
		}
	}
	// Ground loot / tiny props often author near-zero cylinders — keep a usable pick volume.
	float HalfHeight = FMath::Max(25.f, HeightAc * WorldScale * 0.5f);
	float Radius = FMath::Max(25.f, RadiusAc * WorldScale);
	MovementRadius = FMath::Max(1.f, RadiusAc * WorldScale);
	MovementStepHeight = FMath::Max(0.f, StepAc * WorldScale);
	MeleeBodyHeight = FMath::Max(0.f, HeightAc * WorldScale);
	MovementHalfHeight = FMath::Max(MovementRadius, HeightAc * WorldScale * .5f);
	MovementSweepRadius=MovementRadius;MovementBodyOffsetZ=MovementHalfHeight;
	MovementStepDownHeight=FMath::Max(0.f,StepDownAc*WorldScale);
	// Setup.Radius is an enclosing/sorting bound (human: .6788, walking
	// sphere: .48). Keep that bound for retail interaction range, but never
	// use it to widen a remote character's movement collision.
	TArray<FACEDatCollisionShape> MovementShapes;
	MovementSpheresAc.Reset();
	const bool bHaveSetupMetadata=Dat && Dat->GetSetupMovementSpheres(SetupId,MovementShapes);
	bSetupHasNoMovementSpheres = bHaveSetupMetadata && MovementShapes.IsEmpty();
	if(bHaveSetupMetadata && !MovementShapes.IsEmpty())
	{
		float R=0,Bottom=MAX_flt,Top=-MAX_flt;
		for(int32 I=0;I<FMath::Min(2,MovementShapes.Num());++I)
		{
			const auto& S=MovementShapes[I];
			if (!FMath::IsFinite(S.Radius) || S.Radius<=0 || FVector(S.Origin).ContainsNaN())continue;
			MovementSpheresAc.Add(FVector4f(S.Origin,S.Radius));
			R=FMath::Max(R,S.Radius+FVector2f(S.Origin.X,S.Origin.Y).Size());
			Bottom=FMath::Min(Bottom,S.Origin.Z-(S.Height>0?0:S.Radius));
			Top=FMath::Max(Top,S.Origin.Z+(S.Height>0?S.Height:S.Radius));
		}
		if(R>0 && Top>Bottom)
		{
			MovementSweepRadius=R*WorldScale;
			MovementHalfHeight=FMath::Max(R,(Top-Bottom)*.5f)*WorldScale;
			MovementBodyOffsetZ=(Top+Bottom)*.5f*WorldScale;
		}
	}
	// Doors/chests often author wide Setup cylinders that steal clicks from nearby objects.
	if (IsDoor() || IsOpenable())
	{
		Radius = FMath::Clamp(RadiusAc * WorldScale, 25.f, 55.f);
	}

	const bool bFxOnlySetup = IsRetailPortalEffectSetup(static_cast<uint32>(SetupId));
	const bool bHavePartMesh = Appearance && bUsingDatMesh && !bFxOnlySetup;
	// Ethereal is authoritative for creatures as well as scenery. In particular,
	// ACE's Pet.SetEphemeralValues sets it even when the base setup has a body.
	const bool bBlocking = bEnable && !IsEthereal();
	const bool bCreatureLike = bIsPlayer || (ItemType & ACEItemType::Creature) != 0;
	if (Dat && (CollisionSetupId != uint32(SetupId) || !FMath::IsNearlyEqual(CollisionWorldScale, WorldScale)))
	{
		for (UPrimitiveComponent* Shape : AuthoredCollision) if (Shape) Shape->DestroyComponent();
		AuthoredCollision.Reset();
		CollisionSetupId = SetupId; CollisionWorldScale = WorldScale;
		TArray<FACEDatCollisionShape> Shapes;
		// Retain the fallback even when Setup advertises BSP: only actual part
		// physics geometry (including model replacements) can supersede it.
		if (Dat->GetSetupCollisionShapes(SetupId, Shapes, bSetupHasPhysicsBSP))
			for (const auto& Shape : Shapes)
			{
				if (!FMath::IsFinite(Shape.Radius) || Shape.Radius <= 0.f || !FMath::IsFinite(Shape.Height)) continue;
				UPrimitiveComponent* Body = nullptr;
				if (Shape.Height > 0.f)
				{
					// Retail CCylSphere has flat ends, unlike an Unreal capsule.
					// A 64-sided convex cylinder keeps radial error below 0.13%.
					auto* Cylinder = NewObject<UProceduralMeshComponent>(this);
					Cylinder->bUseComplexAsSimpleCollision = false;
					TArray<FVector> Verts;
					for (int32 I=0; I<64; ++I)
					{
						const float Angle = 2.f * PI * I / 64.f;
						const FVector P(FMath::Cos(Angle)*Shape.Radius*WorldScale, FMath::Sin(Angle)*Shape.Radius*WorldScale, 0);
						Verts.Add(P); Verts.Add(P+FVector(0,0,Shape.Height*WorldScale));
					}
					Cylinder->AddCollisionConvexMesh(Verts);
					Cylinder->GetBodySetup()->CollisionTraceFlag = CTF_UseSimpleAsComplex;
					Body = Cylinder;
				}
				else
				{
					auto* Sphere = NewObject<USphereComponent>(this);
					Sphere->bDrawOnlyIfSelected = true;
					Sphere->SetSphereRadius(Shape.Radius*WorldScale); Body = Sphere;
				}
				Body->SetupAttachment(Root);
				Body->SetMobility(EComponentMobility::Movable);
				Body->SetRelativeLocation(FACEPosition::AceVectorToUnreal(FVector(Shape.Origin), WorldScale));
				Body->SetVisibility(false); Body->SetHiddenInGame(true);
				Body->SetRenderInMainPass(false); Body->SetRenderInDepthPass(false);
				Body->SetCastShadow(false); Body->ComponentTags.Add(TEXT("ACECollisionOnly"));
				Body->SetGenerateOverlapEvents(false); Body->SetCanEverAffectNavigation(false);
				Body->CanCharacterStepUpOn = ECB_No;
				AddInstanceComponent(Body); Body->RegisterComponent(); AuthoredCollision.Add(Body);
			}
	}
	// Retail CPartArray tests actual gfx physics BSPs before falling back to
	// Setup cylinders/spheres. A model replacement must not enable both bodies.
	const bool bMeshHasPawnCollision = bHavePartMesh && Appearance->HasAuthoredPhysicsGeometry();
	for (UPrimitiveComponent* Body : AuthoredCollision)
	{
		if (bCreatureLike) Body->ComponentTags.AddUnique(TEXT("ACECreatureBody"));
		else Body->ComponentTags.Remove(TEXT("ACECreatureBody"));
		const bool bPkPlayer = bIsPlayer && IsPkOrPkLite();
		Body->SetCollisionEnabled(bBlocking && !bMeshHasPawnCollision
			? ECollisionEnabled::QueryOnly : ECollisionEnabled::NoCollision);
		Body->SetCollisionObjectType(bPkPlayer ? ECC_Pawn : ECC_WorldDynamic);
		Body->SetCollisionResponseToAllChannels(ECR_Ignore);
		Body->SetCollisionResponseToChannel(ECC_Pawn, (!bIsPlayer || bPkPlayer) ? ECR_Block : ECR_Ignore);
	}

	FVector CapsuleCenterRel = FVector(0.f, 0.f, HalfHeight);
	if (!bCreatureLike && TrySetupSelectionCapsule(Dat, SetupId, WorldScale, Radius, HalfHeight, CapsuleCenterRel))
	{
		// Weapons / loot / portals: authored selection sphere (retail pick volume).
	}
	else if (bFxOnlySetup)
	{
		Radius = FMath::Max(Radius, 1.5f * WorldScale);
		HalfHeight = Radius;
		CapsuleCenterRel = FVector(0.f, 0.f, Radius);
	}
	// Setup physics cylinders sit at the hinge/feet — size the visibility pick from the DAT mesh.
	else if ((IsDoor() || IsOpenable()) && bHavePartMesh)
	{
		FBox VisualBox(ForceInit);
		if (Appearance->GetVisualWorldBounds(VisualBox))
		{
			const FVector Ext = VisualBox.GetExtent();
			const FVector WorldCenter = VisualBox.GetCenter();
			CapsuleCenterRel = GetActorTransform().InverseTransformPosition(WorldCenter);
			Radius = FMath::Clamp(FMath::Max(Ext.X, Ext.Y), 35.f, 90.f);
			HalfHeight = FMath::Clamp(Ext.Z, 50.f, 350.f);
		}
	}

	if (!bCreatureLike && bHavePartMesh)
	{
		ExpandPickFromVisualBounds(Appearance, GetActorTransform(), Radius, HalfHeight, CapsuleCenterRel);
	}

	// An empty procedural physics section cannot replace the authored Setup body.
	const bool bDoorOrOpenable = IsDoor() || IsOpenable();
	// Creatures/players: prefer SelectionSphere over physics cylinder (retail pick).
	if (bCreatureLike && TrySetupSelectionCapsule(Dat, SetupId, WorldScale, Radius, HalfHeight, CapsuleCenterRel))
	{
		// Feet-origin actor + SelOriginAc places the capsule on torso/head.
	}
	if (bCreatureLike && bHavePartMesh && (!bBlocking || !AuthoredCollision.IsEmpty() || bMeshHasPawnCollision))
	{
		// This proxy is selection-only when authored bodies provide movement
		// collision. Include animated artwork outside Setup's small sphere (e.g.
		// floating crystal NPCs), then refine with retail polygon/sphere picking.
		// Convert to actor space so DefaultScale is not applied a second time.
		FBox VisualBox(ForceInit);
		if (Appearance->GetSelectionWorldBounds(VisualBox))
		{
			FBox LocalBox(ForceInit);
			for (int32 Corner=0; Corner<8; ++Corner)
				LocalBox += GetActorTransform().InverseTransformPosition(FVector(
					Corner&1 ? VisualBox.Max.X : VisualBox.Min.X,
					Corner&2 ? VisualBox.Max.Y : VisualBox.Min.Y,
					Corner&4 ? VisualBox.Max.Z : VisualBox.Min.Z));
			const FVector Extent=LocalBox.GetExtent(), Center=LocalBox.GetCenter();
			// Enclose a sphere around the posed art to allow its idle rotation.
			const float VisualRadius=Extent.Size();
			Radius=FMath::Max(Radius,float(FVector2D(Center-CapsuleCenterRel).Size())+VisualRadius);
			HalfHeight=FMath::Max(HalfHeight,float(FMath::Abs(Center.Z-CapsuleCenterRel.Z))+VisualRadius+Radius);
		}
	}
	// CPhysicsObj::FindObjCollisions chooses part BSP before Setup bodies even
	// for creatures. Cage-door NPCs have BSP leaves but no cylinders/spheres;
	// making their selection capsule solid blocks the approach to the door.
	// Attached weapons have already returned through ConfigureAttachedPickCollision.
	const bool bUseMeshPhysics = bMeshHasPawnCollision
		&& (bDoorOrOpenable || bBlocking);
	// An explicitly empty retail body is not a missing body. Its pick volume
	// must stay selection-only instead of manufacturing an invisible obstacle.
	const bool bProxyBlocks = bBlocking && !bUseMeshPhysics && AuthoredCollision.IsEmpty()
		&& !bHaveSetupMetadata;
	if (CollisionProxy)
	{
		if (bCreatureLike) CollisionProxy->ComponentTags.AddUnique(TEXT("ACECreatureBody"));
		else CollisionProxy->ComponentTags.Remove(TEXT("ACECreatureBody"));
		CollisionProxy->SetRelativeLocation(CapsuleCenterRel);
		CollisionProxy->SetCapsuleSize(Radius, HalfHeight);
		CollisionProxy->SetGenerateOverlapEvents(false);
		CollisionProxy->SetCanEverAffectNavigation(false);
		HideCollisionVisuals(CollisionProxy, NameLabel);
		if (bUseMeshPhysics)
		{
			CollisionProxy->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
			CollisionProxy->SetCollisionObjectType(ECC_WorldDynamic);
			CollisionProxy->SetCollisionResponseToAllChannels(ECR_Ignore);
			CollisionProxy->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
			CollisionProxy->CanCharacterStepUpOn = ECB_No;
		}
		else if (bCreatureLike && bProxyBlocks)
		{
			// QueryOnly: still hit by pawn sweeps, but WorldStatic EnvCells cannot depenetrate
			// NPCs onto another floor when indoor collision turns on.
			// Players: PK / PK Lite use ECC_Pawn so they collide with each other; NPK Ignore
			// Pawn. Local NPK Ignore ECC_Pawn so they also walk through PK capsules.
			const bool bPkPlayer = bIsPlayer && IsPkOrPkLite();
			CollisionProxy->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
			CollisionProxy->SetCollisionObjectType(bPkPlayer ? ECC_Pawn : ECC_WorldDynamic);
			CollisionProxy->SetCollisionResponseToAllChannels(ECR_Ignore);
			CollisionProxy->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
			CollisionProxy->SetCollisionResponseToChannel(ECC_Camera, ECR_Ignore);
			CollisionProxy->CanCharacterStepUpOn = ECB_No;
			if (!bIsPlayer || bPkPlayer)
			{
				CollisionProxy->SetCollisionResponseToChannel(ECC_Pawn, ECR_Block);
			}
		}
		else if (bProxyBlocks)
		{
			CollisionProxy->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
			CollisionProxy->SetCollisionObjectType(ECC_WorldStatic);
			CollisionProxy->SetCollisionResponseToAllChannels(ECR_Block);
			CollisionProxy->SetCollisionResponseToChannel(ECC_Camera, ECR_Ignore);
			CollisionProxy->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
			CollisionProxy->SetCollisionResponseToChannel(ECC_Pawn, ECR_Block);
			CollisionProxy->CanCharacterStepUpOn = ECB_No; // props: bump only, no step-up
		}
		else
		{
			CollisionProxy->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
			CollisionProxy->SetCollisionObjectType(ECC_WorldDynamic);
			CollisionProxy->SetCollisionResponseToAllChannels(ECR_Ignore);
			CollisionProxy->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
			CollisionProxy->CanCharacterStepUpOn = ECB_No;
		}
	}

	if (bHavePartMesh && bDoorOrOpenable)
	{
		Appearance->ConfigurePartCollision(bBlocking, /*bQueryVisibilityOnly*/ !bBlocking,
			/*bSelectOnMesh*/ true);
	}
	else if (bHavePartMesh && bCreatureLike)
	{
		// The proxy admits the ray; the shared picker tests drawing polygons and
		// DrawingBSP spheres. Movement independently uses the authored BSP, when
		// present, rather than filling the gaps in a cage with a selection volume.
		Appearance->ConfigurePartCollision(bBlocking && bMeshHasPawnCollision, false);
		if (bMeshHasPawnCollision)
		{
			const bool bPkPlayer = bIsPlayer && IsPkOrPkLite();
			for (int32 PartIndex = 0; ; ++PartIndex)
			{
				auto* Part = Cast<UPrimitiveComponent>(Appearance->GetPartMesh(PartIndex));
				if (!Part) break;
				Part->ComponentTags.AddUnique(TEXT("ACECreatureBody"));
				Part->SetCollisionObjectType(bPkPlayer ? ECC_Pawn : ECC_WorldDynamic);
				Part->SetCollisionResponseToChannel(ECC_Pawn, (!bIsPlayer || bPkPlayer) ? ECR_Block : ECR_Ignore);
			}
		}
	}
	else if (bHavePartMesh && bBlocking)
	{
		Appearance->ConfigurePartCollision(true, false, false);
	}
	else if (Appearance)
	{
		Appearance->ConfigurePartCollision(false, false);
	}
}

bool AACEWorldEntityActor::ApplyDatAppearanceFromObject(const FACEWorldObject& Object)
{
	if (!Appearance)
	{
		return false;
	}
	const bool bCreatureLike = Object.bIsPlayer
		|| (Object.ItemType & ACEItemType::Creature) != 0;
	// Cook DAT mesh collision for pick even on wielded items. ParentGuid used to skip
	// that cook, so ConfigureAttachedPickCollision had nothing to trace.
	bool bWantCollision = !Object.bIsSelf && (!bCreatureLike
		|| (Object.PhysicsState & ACEPhysicsState::HasPhysicsBSP) != 0);
	if (!Object.bIsSelf && bCreatureLike && !bWantCollision)
	{
		// Also honor the DAT setup before a server physics description arrives.
		// Ordinary creatures retain their Setup bodies without cooking clothing
		// meshes. BSP-backed NPCs must retain their invisible physics sections.
		if (auto* GI = GetGameInstance()) if (auto* Dat = GI->GetSubsystem<UACEDatSubsystem>())
		{
			TArray<FACEDatCollisionShape> Shapes;
			bool bHasBSP = false;
			bWantCollision = Dat->GetSetupCollisionShapes(Object.SetupId, Shapes, bHasBSP) && bHasBSP;
		}
	}
	// Always cook complex collision for freestanding objects so ethereal doors stay pickable
	// (QueryOnly Visibility) after open — response channels are set in ApplyPhysicsState.
	const uint64 RevisionBefore = Appearance->GetAppearanceRevision();
	if (Appearance->ApplyWorldObject(Object, WorldScale, bWantCollision))
	{
		bUsingDatMesh = true;
		bParticleOnlyAppearance = false;
		Mesh->SetVisibility(false);
		// Retail portal Setups use 0x0100168B as an invisible particle anchor. Its tiny
		// ClipMap can fall back to a white quad; only the scripted emitters should draw.
		if (IsRetailPortalEffectSetup(static_cast<uint32>(SetupId)))
		{
			Appearance->SetAppearanceVisible(false);
			for (int32 PartIdx = 0;; ++PartIdx)
			{
				USceneComponent* PartScene = Appearance->GetPartMesh(PartIdx);
				UProceduralMeshComponent* Part = Cast<UProceduralMeshComponent>(PartScene);
				if (!Part)
				{
					break;
				}
				Part->ClearAllMeshSections();
				Part->SetVisibility(false);
				Part->SetHiddenInGame(true);
			}
		}
		NameLabel->SetVisibility(false);
		NameLabel->SetHiddenInGame(true);
		if (ParentGuid != 0 || bAttachedToParent)
		{
			ConfigureWorldCollision(false);
		}
		else if (!bIsSelf)
		{
			Mesh->SetVisibility(false);
		}
		// Reinitialize visuals on any real mesh cook, including setup/material changes
		// with the same ObjDesc hash. Duplicate descriptors must not restart effects.
		const bool bMeshRebuilt = Appearance->GetAppearanceRevision() != RevisionBefore;
		const bool bNeedScripts = ScriptComponent
			&& (!ScriptComponent->IsEffectReady() || !ScriptComponent->HasStartedDefaultScripts());
		if (ScriptComponent && (bMeshRebuilt || bNeedScripts))
		{
			ScriptComponent->NotifyAppearanceReady(Object.UsesOnOffMotion());
		}
		ApplyPhysicsState(PhysicsState);
		return true;
	}
	bUsingDatMesh = false;
	Mesh->SetVisibility(ParentGuid == 0 && !IsMeshSuppressed());
	// Particle-only Setups (Font of Jojii 0x0200058E, Gout  PhysicsState.ParticleEmitter)
	// can fail the mesh cook while still needing DefaultScript / DefaultAnim emitters.
	if (ScriptComponent)
	{
		UGameInstance* GI = GetWorld() ? GetWorld()->GetGameInstance() : nullptr;
		UACEDatSubsystem* Dat = GI ? GI->GetSubsystem<UACEDatSubsystem>() : nullptr;
		uint32 DefScript = 0, ScriptTable = 0, SoundTable = 0;
		if (Dat && Object.SetupId != 0)
		{
			Dat->TryGetSetupRuntimeMetadata(static_cast<uint32>(Object.SetupId), DefScript, ScriptTable, SoundTable);
		}
		const bool bParticleObj = Object.WeenieClassId != 16919
			&& ((Object.PhysicsState & ACEPhysicsState::ParticleEmitter) != 0
			|| (Object.PhysicsState & ACEPhysicsState::HasDefaultScript) != 0
			|| DefScript != 0
			|| Object.DefaultAnimationId != 0);
		if (bParticleObj)
		{
			bParticleOnlyAppearance = true;
			if (Appearance)
			{
				Appearance->SetAppearanceVisible(false);
			}
			Mesh->SetVisibility(false);
			ScriptComponent->NotifyAppearanceReady(Object.UsesOnOffMotion());
			return true;
		}
	}
	// Presenter retries appearance; NotifyAppearanceReady runs on success or after give-up.
	return false;
}

void AACEWorldEntityActor::ClearAttachedState()
{
	if (GetAttachParentActor())
	{
		if (auto* ParentAppearance = GetAttachParentActor()->FindComponentByClass<UACECharacterAppearanceComponent>())
			RemoveTickPrerequisiteComponent(ParentAppearance);
		DetachFromActor(FDetachmentTransformRules::KeepWorldTransform);
	}
	bAttachedToParent = false;
	bHaveHeldLocalFrame = false;
	HeldParentPartIndex = INDEX_NONE;
	HeldLocalFrame = FTransform::Identity;
	DisableAllCollision();
	SetActorHiddenInGame(true);
	SetActorEnableCollision(false);
}

void AACEWorldEntityActor::AttachToParentActor(AActor* ParentActor, int32 InParentLocation)
{
	if (!ParentActor)
	{
		return;
	}

	ParentLocation = InParentLocation;
	if (auto* VR = ParentActor->FindComponentByClass<UACEVRComponent>(); VR && VR->IsActive())
		AddTickPrerequisiteComponent(VR);
	if (auto* Remote = ParentActor->FindComponentByClass<UACEVRRemoteAvatarComponent>())
		AddTickPrerequisiteComponent(Remote);
	UACECharacterAppearanceComponent* ParentAppearance = ParentActor->FindComponentByClass<UACECharacterAppearanceComponent>();
	if (ParentAppearance)
	{
		ParentAppearance->EnsureMeshRoot();
		// Emit only after the current hand pose has propagated to the weapon.
		AddTickPrerequisiteComponent(ParentAppearance);
	}

	USceneComponent* AttachComp = nullptr;
	FTransform Relative = FTransform::Identity;
	bHaveHeldLocalFrame = false;
	HeldParentPartIndex = INDEX_NONE;
	HeldLocalFrame = FTransform::Identity;

	// Retail: child world = Combine(parentPartFrame, holdingFrame). Attach to the animated
	// part mesh itself so the weapon rides the hand as MotionTable poses update.
	if (UWorld* World = GetWorld())
	{
		if (UGameInstance* GI = World->GetGameInstance())
		{
			if (UACEDatSubsystem* Dat = GI->GetSubsystem<UACEDatSubsystem>())
			{
				int32 ParentSetup = 0;
				if (ParentAppearance)
				{
					ParentSetup = ParentAppearance->GetSetupId();
				}
				if (ParentSetup == 0)
				{
					if (UACEClientSubsystem* Client = GI->GetSubsystem<UACEClientSubsystem>())
					{
						if (AACEWorldEntityActor* ParentEntity = Cast<AACEWorldEntityActor>(ParentActor))
						{
							ParentSetup = ParentEntity->SetupId;
						}
						else if (Cast<APawn>(ParentActor))
						{
							FACEWorldObject Self;
							if (Client->GetWorldObject(Client->GetPlayerGuid(), Self))
							{
								ParentSetup = Self.SetupId;
							}
						}
					}
				}

				int32 HoldPart = 0;
				FTransform HoldFrame;
				if (ParentSetup != 0 && Dat->GetHoldingLocation(static_cast<uint32>(ParentSetup), InParentLocation, HoldPart, HoldFrame, WorldScale))
				{
					HeldParentPartIndex = HoldPart;
					HeldLocalFrame = HoldFrame;
					bHaveHeldLocalFrame = true;
					Relative = HoldFrame;
					if (ParentAppearance)
					{
						AttachComp = ParentAppearance->GetPartMesh(HoldPart);
					}
				}
			}
		}
	}

	if (!AttachComp && ParentAppearance)
	{
		AttachComp = ParentAppearance->GetMeshRoot();
		if (bHaveHeldLocalFrame)
		{
			// Part mesh not ready yet — compose against current/bind pose under MeshRoot.
			FTransform PartXform = FTransform::Identity;
			ParentAppearance->GetPartCurrentTransform(HeldParentPartIndex, PartXform);
			// ACE Combine(part, hold) == Unreal (Part * Hold).
			Relative = PartXform * HeldLocalFrame;
		}
	}
	if (!AttachComp)
	{
		AttachComp = ParentActor->GetRootComponent();
	}
	if (!AttachComp)
	{
		return;
	}

	if (!bHaveHeldLocalFrame)
	{
		// Fallback approximate hand sockets (AC meters) if Setup HoldingLocations missing.
		FVector AceOffset = FVector::ZeroVector;
		switch (InParentLocation)
		{
		case 1: case 8: AceOffset = FVector(0.15f, 0.35f, 0.95f); break;
		case 2: case 9: AceOffset = FVector(-0.15f, 0.35f, 0.95f); break;
		case 3: AceOffset = FVector(-0.25f, 0.20f, 0.85f); break;
		case 4: AceOffset = FVector(0.f, 0.10f, 0.55f); break;
		case 5: AceOffset = FVector(-0.15f, -0.20f, 0.90f); break;
		default: AceOffset = FVector(0.f, 0.30f, 0.90f); break;
		}
		Relative = FTransform(FRotator::ZeroRotator, FACEPosition::AceVectorToUnreal(AceOffset, WorldScale));
	}

	AttachToComponent(AttachComp, FAttachmentTransformRules::SnapToTargetNotIncludingScale);
	SetActorRelativeTransform(Relative);
	SetActorScale3D(FVector(FMath::Clamp(HeldWeenieScale, 0.25f, 4.f)));
	ConfigureAttachedPickCollision();
	Mesh->SetVisibility(false);
	Mesh->SetHiddenInGame(true);
	HideCollisionVisuals(CollisionProxy, NameLabel);
	SetActorHiddenInGame(!bCellVisible);
	HideCollisionVisuals(CollisionProxy, NameLabel);
	bAttachedToParent = true;
	// Equip notifications can arrive while peaceful. The support-hand pose
	// applies immediately, without waiting for a combat-mode animation.
	UpdateHeldAttachmentPose();
	RefreshActorTickEnabled();
}

void AACEWorldEntityActor::UpdateHeldAttachmentPose()
{
	if (!bAttachedToParent)
	{
		return;
	}

	AActor* ParentActor = GetAttachParentActor();
	if (!ParentActor)
	{
		ParentActor = GetOwner();
	}
	if (auto* VR = ParentActor ? ParentActor->FindComponentByClass<UACEVRComponent>() : nullptr; VR && VR->IsActive())
		if (VR->UpdateMissileAttachment(this)) return;
	if (auto* Remote=ParentActor ? ParentActor->FindComponentByClass<UACEVRRemoteAvatarComponent>() : nullptr)
		if (Remote->UpdateMissileAttachment(this)) return;
	if (!bHaveHeldLocalFrame) return;
	UACECharacterAppearanceComponent* ParentAppearance = ParentActor
		? ParentActor->FindComponentByClass<UACECharacterAppearanceComponent>()
		: nullptr;
	if (!ParentAppearance)
	{
		return;
	}

	USceneComponent* DesiredParent = ParentAppearance->GetPartMesh(HeldParentPartIndex);
	if (auto* VR = ParentActor->FindComponentByClass<UACEVRComponent>(); VR && VR->IsActive())
	{
		if (auto* Hand = VR->GetHeldAnchor(ParentLocation, (CurrentWieldedLocation & ACEEquipMask::TwoHanded) != 0)) DesiredParent = Hand;
	}
	else if (auto* Remote = ParentActor->FindComponentByClass<UACEVRRemoteAvatarComponent>())
	{
		if (auto* Hand = Remote->GetHeldAnchor(ParentLocation, (CurrentWieldedLocation & ACEEquipMask::TwoHanded) != 0)) DesiredParent = Hand;
	}
	const bool bAttachedToPart = DesiredParent && GetRootComponent() && GetRootComponent()->GetAttachParent() == DesiredParent;
	if (DesiredParent && !bAttachedToPart)
	{
		// Hand part mesh appeared after first attach — reparent so animation drives the weapon.
		AttachToComponent(DesiredParent, FAttachmentTransformRules::SnapToTargetNotIncludingScale);
		SetActorRelativeTransform(HeldLocalFrame);
		SetActorScale3D(FVector(FMath::Clamp(HeldWeenieScale, 0.25f, 4.f)));
	}
	else if (!DesiredParent)
	{
		// Still waiting on part meshes — keep MeshRoot compose up to date with anim.
		if (USceneComponent* MeshRoot = ParentAppearance->GetMeshRoot())
		{
			if (GetRootComponent() && GetRootComponent()->GetAttachParent() != MeshRoot)
			{
				AttachToComponent(MeshRoot, FAttachmentTransformRules::SnapToTargetNotIncludingScale);
			}
			FTransform PartXform = FTransform::Identity;
			ParentAppearance->GetPartCurrentTransform(HeldParentPartIndex, PartXform);
			SetActorRelativeTransform(PartXform * HeldLocalFrame);
			SetActorScale3D(FVector(FMath::Clamp(HeldWeenieScale, 0.25f, 4.f)));
		}
	}
	else
	{
		// The component attachment already propagates the animated hand pose.
		// Reapplying picking collision here rebuilt weapon physics every frame.
		return;
	}

	ConfigureAttachedPickCollision();
}

FACECollisionBody AACEWorldEntityActor::GetMovementBody() const
{
	const float Scale = GetActorScale3D().GetAbsMax();
	const float Half = MovementHalfHeight * Scale;
	FACECollisionBody Shape(FCollisionShape::MakeCapsule(MovementSweepRadius * Scale, Half));
	if (!MovementSpheresAc.IsEmpty())
	{
		Shape.Count=FMath::Min(2,MovementSpheresAc.Num());
		for(int32 I=0;I<Shape.Count;++I)
		{
			const auto& S=MovementSpheresAc[I];
			Shape.Centers[I]=GetActorQuat().RotateVector(FACEPosition::AceVectorToUnreal(FVector(S.X,S.Y,S.Z),WorldScale*Scale))
				-FVector(0,0,MovementBodyOffsetZ*Scale);
			Shape.Radii[I]=S.W*WorldScale*Scale;
		}
	}
	return Shape;
}

FVector AACEWorldEntityActor::ResolvePredictedMovement(const FVector& From, const FVector& Destination, TOptional<bool> Grounded) const
{
	TRACE_CPUPROFILER_EVENT_SCOPE(ACE_RemoteCollision);
	// CPhysicsObj::UpdateObjectInternal (005156B0) retains XYZ when
	// CPartArray::GetNumSphere is zero, regardless of the object's item type.
	// A fallback pick capsule is not a retail movement body.
	if (bSetupHasNoMovementSpheres) return From;
	if (!GetWorld() || IsCorpse() || (PhysicsState & ACEPhysicsState::Missile)
		|| (!bIsPlayer && !(ItemType & ACEItemType::Creature))) return Destination;
	const float Scale = GetActorScale3D().GetAbsMax();
	const FACECollisionBody Shape = GetMovementBody();
	FCollisionQueryParams Query(SCENE_QUERY_STAT(ACERemoteBody), true, this);
	const FVector Offset(0, 0, MovementBodyOffsetZ * Scale);
	FVector Position = From + Offset;
	FVector Remaining = Destination - From;
	if (Grounded.Get(!bHavePhysicsVelocity))
	{
		// Retail CTransition::step_down/edge_slide constrains predicted walking
		// to supported terrain. A failed ground ray is not permission to run
		// over a cliff until the next position packet pulls the avatar back.
		const float Up=MovementStepHeight*Scale+2.f,Down=MovementStepDownHeight*Scale+2.f;
		float Ground=0;
		// Server feet can sit above the center ray on an incline (retail's
		// supporting sphere) or differ slightly after quantization. Use the
		// authored step range, rather than dropping support after a 2 cm error.
		// Creature is also used for floating interactive props. A stationary
		// velocity does not grant ground-following when the server disables gravity.
		const bool FollowGround=bClampToGround && (PhysicsState & ACEPhysicsState::Gravity) != 0
			&& TraceGroundZ(From,Ground,true)
			&& From.Z-Ground<=Down && Ground-From.Z<=Up;
		const int32 Steps=FMath::Clamp(FMath::CeilToInt(Remaining.Size2D()/FMath::Max(10.f,MovementSweepRadius*Scale*.5f)),1,32);
		const FVector Step=Remaining/Steps;
		for(int32 I=0;I<Steps;++I)
		{
			const FVector Feet=Position-Offset;
			// Ledge search, seating and validation often ask for the same XY.
			// Reuse only within this substep: moving doors/platforms and streamed
			// collision must be observed again on the next invocation.
			struct FSupport { FVector2D XY; float Z; bool Found; };
			TArray<FSupport,TInlineAllocator<4>> Samples;
			auto Sample=[&](const FVector2D& XY, float& Z)
			{
				for(const auto& S:Samples)if(S.XY==XY){Z=S.Z;return S.Found;}
				Z=0;const bool Found=TraceGroundZ(FVector(XY,Feet.Z),Z,true);
				Samples.Add({XY,Z,Found});return Found;
			};
			auto Support=[&](const FVector2D& XY)
			{
				float Z=0;return Sample(XY,Z) && Z-Feet.Z<=Up && Feet.Z-Z<=Down;
			};
			FVector Next=Feet+Step;
			if(FollowGround)
			{
				const FVector2D XY=ACELedgeSlide::Resolve(FVector2D(Feet),FVector2D(Step),Support);
				Next.X=XY.X;Next.Y=XY.Y;
				if(Sample(XY,Ground))Next.Z=Ground+1.f;
			}
			FHitResult Hit;
			const bool Blocked=ACEBodySweep::Sweep(*GetWorld(),Hit,Position,Next+Offset,Shape,Query);
			FVector Resolved=Next;
			bool Stepped=false;
			if(Blocked && FollowGround && !Hit.bStartPenetrating && !ACEBodySweep::IsCreatureBody(Hit)
				&& !ACEBodySweep::IsUpperBodyContact(Hit))
			{
				// CTransition validates rise, lateral reach and step-down. A ray
				// cannot see the next tread until the center crosses the riser,
				// although the lower sphere contacts it much earlier.
				const FVector Lifted=Position+FVector(0,0,Up);
				const FVector Reach(Next.X+Offset.X,Next.Y+Offset.Y,Lifted.Z);
				FVector Landed=Next+Offset;FHitResult RiseHit;
				Stepped=!ACEBodySweep::Sweep(*GetWorld(),RiseHit,Position,Lifted,Shape,Query)
					&& ACEBodySweep::CanTraverseStep(*GetWorld(),Lifted,Reach,Landed,Shape,Query,.6641741f,&Landed)
					&& Landed.Z>Position.Z+.1f && Landed.Z<=Position.Z+Up+.1f;
				if(Stepped)Resolved=Landed-Offset+FVector(0,0,1.f);
			}
			if(Blocked && !Stepped)Resolved=ACEBodySweep::SlideGrounded(*GetWorld(),Position,Next+Offset,Hit,Shape,Query)-Offset;
			if(FollowGround && !Support(FVector2D(Resolved)))break;
			if(FollowGround && !Stepped && Sample(FVector2D(Resolved),Ground))Resolved.Z=Ground+1.f;
			// No actor or collision geometry can move during this synchronous
			// loop. Once a substep makes no progress, retrying the same step up
			// to 32 times cannot free it. Long frames otherwise multiply the
			// cost of every creature trapped against a wall or crowded doorway.
			if((Resolved+Offset).Equals(Position,.001f))break;
			Position=Resolved+Offset;
		}
		return Position-Offset;
	}
	for (int32 Pass = 0; Pass < 3 && !Remaining.IsNearlyZero(KINDA_SMALL_NUMBER); ++Pass)
	{
		FHitResult Hit;
		if (!ACEBodySweep::Sweep(*GetWorld(), Hit, Position, Position + Remaining, Shape, Query))
		{
			Position += Remaining;
			break;
		}
		// Never resolve an overlap by teleporting through the next obstruction.
		// The next authoritative position can correct pre-existing penetration.
		if (Hit.bStartPenetrating) break;
		Position += Remaining * FMath::Max(0.f, Hit.Time - .001f);
		Remaining *= 1.f - Hit.Time;
		const FVector Normal = Hit.Normal.GetSafeNormal();
		Remaining -= Normal * FMath::Min(0.0, FVector::DotProduct(Remaining, Normal));
	}
	return Position - Offset;
}

bool AACEWorldEntityActor::ResolveFacingTarget(int32 TargetGuid, FVector& Location, bool bAllowCachedPosition) const
{
	const auto* GI = GetGameInstance();
	const auto* Client = GI ? GI->GetSubsystem<UACEClientSubsystem>() : nullptr;
	if (!Client || TargetGuid == 0 || TargetGuid == ACEGuid) return false;
	if (TargetGuid == Client->GetPlayerGuid())
	{
		// A server echo can replace the session pose before the controller's
		// packet delegate restores prediction. TargetManager reads physics, not
		// that transient network snapshot. The helper rejects pending teleports.
		FACEPosition Position = Client->GetPlayerPosition();
		if (const auto* PC = Cast<AACEPlayerController>(GetWorld()->GetFirstPlayerController()))
			PC->TryGetLocallyPredictedPosition(Position);
		if (Position.IsValid())
		{
			Location = Position.ToUnrealLocation(WorldScale);
			return true;
		}
	}
	// TargetManager::SendVoyeurUpdate reads the target's current physics frame,
	// not its last sparse F748. Using the cached packet makes melee chase/spacing
	// follow a remote player up to a whole position-update interval behind.
	if (const auto* Mode = GetWorld()->GetAuthGameMode())
		if (const auto* Presenter = Mode->FindComponentByClass<UACEWorldPresenterComponent>())
			if (const auto* Target = Presenter->FindEntityActor(TargetGuid); IsValid(Target))
			{
				Location = Target->GetActorLocation();
				return true;
			}
	// TurnToObject falls back to the packet's absolute heading when GetObjectA
	// has no physics body. Merely receiving an ObjectCreate is not sufficient.
	if (!bAllowCachedPosition) return false;
	const FACEWorldObject* Target = Client->FindWorldObject(TargetGuid);
	if (!Target || !Target->bHasPosition || !Target->Position.IsValid()) return false;
	Location = Target->Position.ToUnrealLocation(WorldScale);
	return true;
}

bool AACEWorldEntityActor::ResolveMovementTarget(int32 TargetGuid, FVector& Location, float& Radius, float& Height)
{
	if (!ResolveFacingTarget(TargetGuid, Location, false)) return false;
	auto* GI = GetGameInstance();
	const auto* Client = GI ? GI->GetSubsystem<UACEClientSubsystem>() : nullptr;
	if (const FACEWorldObject* Target = Client ? Client->FindWorldObject(TargetGuid) : nullptr)
	{
		const uint32 TargetSetupId = uint32(Target->SetupId);
		const float Scale = (Target->Scale > 0.f ? Target->Scale : 1.f) * WorldScale;
		if (ApproachTargetSetup != TargetSetupId)
		{
			float Step, H, R; uint32 Anim;
			if (auto* Dat = GI->GetSubsystem<UACEDatSubsystem>(); Dat && Dat->TryGetSetupPhysics(TargetSetupId, Step, H, R, Anim))
			{
				ApproachTargetSetup = TargetSetupId;
				ApproachTargetRadiusAc = R; ApproachTargetHeightAc = H;
			}
		}
		if (ApproachTargetSetup == TargetSetupId)
		{
			Radius = ApproachTargetRadiusAc * Scale; Height = ApproachTargetHeightAc * Scale;
		}
	}
	return true;
}

void AACEWorldEntityActor::SetRemoteLocomotion(float Forward, float Strafe, bool bRunning, float Rate)
{
	if (RemoteMotion.IsDeathMotion()) return; // Keep links queued by StopCompletely until death can begin.
	if (RemoteMotion.ActionCommand != 0)
		RemoteWalkingMotion.Reset();
	else if (const auto* GI = GetGameInstance())
		if (const auto* Dat = GI->GetSubsystem<UACEDatSubsystem>())
			RemoteWalkingMotion.SetDirection(FMath::IsNearlyZero(Forward) ? 0 : Forward < 0 ? -1 : bRunning ? 2 : 1,
				[&](int8 From, int8 To, ACEWalkingMotion::FLink& Link)
				{
					if (!Dat->BuildWalkingLink(MotionTableId, From, To, RemoteMotion.CurrentStyle, Link)) return false;
					// Packet rates are already interpreted. BuildWalkingLink uses
					// the local backward factor; do not apply it a second time.
					const float Scale = To ? FMath::Max(.05f, Rate) / (To < 0 ? .65f : 1.f) : 1.f;
					for (auto& Clip : Link.Clips) Clip.Framerate *= Scale;
					for (auto& Key : Link.Root.Keys) Key.Time /= Scale;
					return true;
				});
	const uint32 Cycle = FMath::IsNearlyZero(Forward) || RemoteMotion.ActionCommand != 0 ? 0u
        : bRunning && Forward > 0 ? 0x44000007u : 0x45000005u;
    if (Cycle != RemoteCycleCommand || RemoteCycleStyle != RemoteMotion.CurrentStyle || bRemoteCycleReverse != (Forward < 0))
    {
        RemoteCycleCommand = Cycle;
        RemoteCycleStyle = RemoteMotion.CurrentStyle;
        bRemoteCycleReverse = Forward < 0;
        RemoteCycleElapsed = 0.f;
        RemoteCycleRootTrack.Reset();
        if (Cycle && GetGameInstance())
            if (const auto* Dat = GetGameInstance()->GetSubsystem<UACEDatSubsystem>())
                Dat->BuildCycleRootTrack(MotionTableId, Cycle, RemoteCycleStyle, RemoteCycleRootTrack, bRemoteCycleReverse);
    }
	if (Appearance) Appearance->SetLocomotionInput(Forward, Strafe, bRunning, Rate, true);
}

void AACEWorldEntityActor::AdvanceRemoteTurn(const FQuat& Desired, float Speed, float Seconds)
{
	const float Delta = FMath::FindDeltaAngleDegrees(RemotePredictRotation.Rotator().Yaw, Desired.Rotator().Yaw);
	RemotePredictRotation = ACERetailTurn::Advance(RemotePredictRotation, Desired, Speed, Seconds,
		FMath::DegreesToRadians(RemoteTurnRateDegrees));
	RemoteTurnAnimationRate = RemotePredictRotation.Equals(Desired, .000001f) ? 0.f
		: FMath::Sign(-Delta * RemoteTurnRateDegrees) * Speed;
}

FVector AACEWorldEntityActor::AdvanceRemoteMoveTo(float Seconds)
{
	RemoteMoveToStepLimit = 0.f;
	FVector Target = RemotePredictLocation;
	float TargetRadius = 0.f, TargetHeight = 0.f;
	bool HaveTarget = RemoteMotion.bHaveMoveToTarget;
	if (HaveTarget)
	{
		FACEPosition P; P.CellId = RemoteMotion.MoveToCellId; P.Location = RemoteMotion.MoveToLocalAce;
		Target = P.ToUnrealLocation(WorldScale);
	}
	if (RemoteMotion.MovementType == 6)
	{
		if (!ResolveMovementTarget(RemoteMotion.MoveToTargetGuid, Target, TargetRadius, TargetHeight))
		{
			// TargetManager cancels an established pursuit when the body leaves.
			RemoteMotion.MovementType = 0;
			RemoteMotion.ForwardCommand = ACEMotion::Ready;
			RemoteMotion.bMoving = false;
			RemoteMotion.Forward = RemoteMotion.ForwardUnitsPerSecond = 0.f;
			SetRemoteLocomotion(0.f, 0.f, false, 1.f);
			return FVector::ZeroVector;
		}
		HaveTarget = true;
	}
	if (!HaveTarget) return FVector::ZeroVector;

	const FVector Offset = Target - RemotePredictLocation;
	const float Range = RemoteMotion.ApproachDistance(Offset, GetMeleeBodyRadius(), GetMeleeBodyHeight(), TargetRadius, TargetHeight) / WorldScale;
	const FVector Direction = Offset.GetSafeNormal2D();
	const FQuat Heading = Direction.IsNearlyZero() ? RemotePredictRotation : FACEPosition::QuatFromUnrealTravelDir2D(Direction);
	auto StopTranslation = [&]()
	{
		RemoteMotion.bMoving = false;
		RemoteMotion.Forward = RemoteMotion.ForwardUnitsPerSecond = 0.f;
		SetRemoteLocomotion(0, 0, false, 1);
	};
	auto Complete = [&]()
	{
		StopTranslation();
		if (RemoteMotion.MovementType == 6 && (RemoteMotion.MoveToFlags & 0x80u))
		{
			RemoteMotion.StickyTargetGuid = RemoteMotion.MoveToTargetGuid;
			RemoteStickySeconds = 1.f;
		}
		RemoteMotion.MovementType = 0;
		RemoteMotion.ForwardCommand = ACEMotion::Ready;
		RemoteMotion.Turn = 0.f;
		RemoteMoveToPhase = ERemoteMoveToPhase::Begin;
	};
	if (RemoteMoveToPhase == ERemoteMoveToPhase::Begin)
	{
		// MoveToManager queues an initial heading, a translation, then the
		// optional final heading. These are ordered nodes, not simultaneous
		// translation towards a target with a visually smoothed body rotation.
		RemoteMoveToHeading = Heading;
		RemoteMoveToFinalHeading = FACEPosition::QuatFromUnrealTravelDir2D(
			FACEPosition::UnrealDirFromAceHeadingDegrees(RemoteMotion.MoveToDesiredHeading));
		if (RemoteMotion.MovementType == 6)
			RemoteMoveToFinalHeading = (Heading * RemoteMoveToFinalHeading).GetNormalized();
		RemoteMoveToPhase = FMath::Abs(RemoteMotion.MoveToRemaining(Range)) > .0002f
			? ERemoteMoveToPhase::Turn : ERemoteMoveToPhase::FinalTurn;
	}
	if (RemoteMoveToPhase == ERemoteMoveToPhase::Turn)
	{
		StopTranslation();
		if (RemoteWalkingMotion.HasPending()) return FVector::ZeroVector;
		const bool WasTurning = !RemotePredictRotation.Equals(RemoteMoveToHeading, .000001f);
		AdvanceRemoteTurn(RemoteMoveToHeading, RemoteMotion.MoveToSpeed, Seconds);
		if (!RemotePredictRotation.Equals(RemoteMoveToHeading, .000001f)) return FVector::ZeroVector;
		RemoteMoveToPhase = ERemoteMoveToPhase::Move;
		// BeginMoveForward selects the gait once. Re-selecting it each frame
		// switched runners to walking near the destination, unlike retail.
		RemoteMotion.UpdateMoveToGait(Range);
		bRemoteMovingAway = RemoteMotion.MoveToRemaining(Range) < 0.f;
		if (bRemoteMovingAway && (RemoteMotion.MoveToFlags & 0x200u))
		{
			RemoteMotion.bRunning = false;
			RemoteMotion.AnimPlayRate = FMath::Abs(RemoteMotion.MoveToSpeed);
			RemoteMotion.ForwardCommand = 6;
		}
		// The turn consumed this physics step; the next node moves next step.
		if (WasTurning) return FVector::ZeroVector;
	}
	if (RemoteMoveToPhase == ERemoteMoveToPhase::Move)
	{
		const float Remaining = bRemoteMovingAway ? RemoteMotion.MoveToMinDistance - Range : Range - RemoteMotion.MoveToDistance;
		if (Remaining <= .0002f || Direction.IsNearlyZero())
			RemoteMoveToPhase = ERemoteMoveToPhase::FinalTurn;
		else
		{
			const float Forward = RemoteMotion.ForwardCommand == 6 ? -1.f : 1.f;
			const bool FaceAway = bRemoteMovingAway && Forward > 0;
			const FQuat Desired = FaceAway ? FACEPosition::QuatFromUnrealTravelDir2D(-Direction) : Heading;
			// HandleMoveToPosition uses a turn modifier beyond 20 degrees,
			// while translation continues along the body's current facing.
			if (!RemoteWalkingMotion.HasPending() && RemotePredictRotation.AngularDistance(Desired) > FMath::DegreesToRadians(20.f))
				AdvanceRemoteTurn(Desired, RemoteMotion.MoveToSpeed * (RemoteMotion.bRunning ? 1.5f : 1.f), Seconds);
			RemoteMoveToStepLimit = Remaining * WorldScale;
			const float Speed = (Forward < 0 ? RemoteBackSpeedAc : RemoteMotion.bRunning ? RemoteRunSpeedAc : RemoteWalkSpeedAc) * RemoteMotion.AnimPlayRate;
			RemoteMotion.Forward = Forward;
			RemoteMotion.ForwardUnitsPerSecond = Forward * Speed;
			RemoteMotion.bMoving = true;
			SetRemoteLocomotion(Forward, 0, RemoteMotion.bRunning, FMath::Max(.05f, RemoteMotion.AnimPlayRate));
			return RemotePredictRotation.RotateVector(FVector::YAxisVector) * Forward
				* FMath::Min(Speed * WorldScale * GetActorScale3D().GetAbsMax(), Remaining * WorldScale / FMath::Max(Seconds, SMALL_NUMBER));
		}
	}
	StopTranslation();
	if (RemoteMotion.MoveToFlags & 0x40u)
	{
		// BeginTurnToHeading waits for the preceding walk exit to finish.
		if (RemoteWalkingMotion.HasPending()) return FVector::ZeroVector;
		AdvanceRemoteTurn(RemoteMoveToFinalHeading, RemoteMotion.MoveToSpeed, Seconds);
		if (!RemotePredictRotation.Equals(RemoteMoveToFinalHeading, .000001f)) return FVector::ZeroVector;
	}
	Complete();
	return FVector::ZeroVector;
}

void AACEWorldEntityActor::Tick(float DeltaTime)
{
	ACE_PROFILE_SCOPE(Remote);
	Super::Tick(DeltaTime);
	FACEVRPose VRRoot;
	const auto* VRClient=GetWorld()->GetGameInstance() ? GetWorld()->GetGameInstance()->GetSubsystem<UACEClientSubsystem>() : nullptr;
	const bool HasVRRoot=bHaveVRPresentation && bIsPlayer && !bIsSelf && VRClient && VRClient->GetSession()
		&& VRClient->GetSession()->GetVRPose(ACEGuid,VRRoot) && VRRoot.Version==2;
	// PostPhysics applies the tracked root once, together with the hands. A
	// second root writer here used to undo grounding/interpolation each frame.
	if (!HasVRRoot) EndRemoteVRRoot();
	else RemoteWalkingMotion.Reset();
	RemoteTurnAnimationRate = !HasVRRoot && !bHavePhysicsVelocity && !RemoteMotion.IsDeathMotion()
		&& RemoteMotion.MovementType == 0 ? RemoteMotion.Turn : 0.f;
	if (Appearance && (HasVRRoot || bHavePhysicsVelocity)) Appearance->SetTurnInput(0.f);
	if (!HasVRRoot && !bHavePhysicsVelocity && PendingRemoteLanding.IsSet())
	{
		const FACEPosition Landing = PendingRemoteLanding.GetValue();
		PendingRemoteLanding.Reset();
		ApplyACEPosition(Landing);
	}

	if (!HasVRRoot && bIsPlayer && bPendingGroundClamp)
	{
		CheckRemotePlayerSupport();
		if (bPendingGroundClamp) return;
		SetActorLocation(RemotePredictLocation);
		SetActorHiddenInGame(!bCellVisible);
		SetActorEnableCollision(!bReceivedDeathMotion);
	}
	else if (!HasVRRoot && bPendingGroundClamp && bRetryGroundClamp && !bAttachedToParent && ParentGuid == 0
		&& !bHavePhysicsVelocity)
	{
		GroundClampRetrySeconds -= DeltaTime;
		FVector Loc = GetActorLocation();
		if (ClampLocationToGround(Loc))
		{
			RemotePredictLocation = Loc;
			if (!bRemoteCorrectionPending) RemoteAnchorLocation = Loc;
			SetActorLocation(Loc);
			bPendingGroundClamp = false;
			GroundClampRetrySeconds = 0.f;
		}
		else if (GroundClampRetrySeconds <= 0.f)
		{
			bPendingGroundClamp = false;
		}
	}

	if (!HasVRRoot && !bAttachedToParent && ParentGuid == 0 && bHaveRemotePredict)
	{
		// Prediction and animation consume the same elapsed time. Discarding time
		// below 20 FPS made actors run in place and then snap at the next F748.
		const float Step = FMath::Max(DeltaTime, 0.f);
		const FVector PredictionStart = RemotePredictLocation;
		const FQuat PredictionStartRotation = RemotePredictRotation;
		if (bHavePhysicsVelocity)
		{
			const bool HadWalkingTransition = RemoteWalkingMotion.HasPending();
			float CycleSeconds = Step;
			const FTransform WalkingDelta = RemoteWalkingMotion.Advance(Step, CycleSeconds);
			RemotePredictRotation = (RemotePredictRotation * FACEPosition::AceQuatToUnreal(WalkingDelta.GetRotation())).GetNormalized();
            if (HadWalkingTransition) { RemoteCycleRootTrack.Time = 0.f; RemoteCycleRootTrack.bApplyEntry = true; RemoteCycleElapsed = 0.f; }
            const bool AuthoredCycle = RemoteCycleCommand != 0 && RemoteCycleRootTrack.Keys.Num() > 1 && !RemoteMotion.IsDeathMotion();
            if (AuthoredCycle)
            {
                const float CycleStep = CycleSeconds*FMath::Max(.05f,RemoteMotion.AnimPlayRate);
                // Airborne physics owns translation, but the animation clock
                // continues. Landing must not replay an old part of the stride.
                RemoteCycleRootTrack.AdvanceLooping(CycleStep);
                RemoteCycleElapsed += CycleStep;
            }
            if (Appearance) Appearance->SetRemoteWalkingFrame(RemoteWalkingMotion.Display, CycleSeconds, HadWalkingTransition,
                AuthoredCycle ? RemoteCycleElapsed : -1.f);
			// StopCompletely removes animation movement, not physical flight.
			// Retail advances the death sequence in air but suppresses its
			// translation until grounded (CPhysicsObj::UpdatePositionInternal).
			if (RemoteDeathRootTrack.IsActive())
			{
				const FTransform RootDelta=RemoteDeathRootTrack.Advance(CycleSeconds*RemoteDeathPlayRate);
				RemotePredictRotation=(RemotePredictRotation*FACEPosition::AceQuatToUnreal(RootDelta.GetRotation())).GetNormalized();
			}
			// Spell / missile projectiles: integrate ACE PhysicsObj velocity (optional gravity).
			// ACE PhysicsGlobals.Gravity = 9.8 in AC units/sec² (same magnitude as Earth m/s²).
			const bool bMissile = (PhysicsState & ACEPhysicsState::Missile) != 0;
			const bool bProp = !bMissile && !bIsPlayer && !(ItemType & ACEItemType::Creature) && !IsCorpse();
			const bool bNeedsFloor = (bProp || (!bMissile && IsEnvironmentalCreature(*this)))
				&& !bSetupHasNoMovementSpheres && (PhysicsState & ACEPhysicsState::Gravity);
			// Retail enters physics only after SetPosition resolves the resident
			// cell. A terrain-height fallback is insufficient while an outdoor
			// pedestal/table or indoor furniture is still being installed.
			if (bNeedsFloor && PlacementTerrain.IsValid()
				&& !PlacementTerrain->IsObjectCellCollisionReady(LastAceCellId)) return;
			// A fast drop can travel farther in one frame than the normal step
			// probe reaches. Check the full descent before advancing past a floor.
			const FVector Acceleration = (PhysicsState & ACEPhysicsState::Gravity) != 0
				? FVector(0.f, 0.f, -9.8f) : FVector::ZeroVector;
			// CPhysicsObj::UpdatePositionInternal skips physics while hidden.
			// UpdatePhysicsInternal always advances velocity, but only offsets
			// the frame if there was velocity at the start of the quantum.
			if (bIsPlayer && ((PhysicsState & ACEPhysicsState::Hidden) || Step > 2.f)) return;
			FVector Velocity = AcePhysicsVelocity;
			FVector Displacement = FVector::ZeroVector;
			float Remaining = Step;
			do
			{
				// update_object splits long frames at MAX_QUANTUM_97, and
				// drops a post-split remainder of at most MIN_QUANTUM_97.
				const float Quantum = bIsPlayer ? FMath::Min(Remaining, 1.f / 5.f) : Remaining;
				if (bIsPlayer) Velocity = Velocity.GetClampedToMaxSize(50.);
				if (!bIsPlayer || !Velocity.IsZero())
					Displacement += Velocity * Quantum + Acceleration * (0.5f * Quantum * Quantum);
				Velocity += Acceleration * Quantum;
				Remaining -= Quantum;
			}
			while (Remaining > 1.f / 30.f);
			const FVector Travel = FACEPosition::AceVectorToUnreal(Displacement, WorldScale);
			float PropGroundZ = 0.f;
			const bool bPropSupport = bNeedsFloor && TraceGroundZ(RemotePredictLocation, PropGroundZ, true, nullptr, -Travel.Z + 1.f);
			// Wait for an unloaded room, not for a floor hit. A loaded room may
			// contain a deep pit, and a VR drop outdoors must still follow its arc.
			uint32 PropCell = 0;
			const bool bWaitForRoom = bNeedsFloor && !bPropSupport
				&& ResolveIndoorOccupancy(RemotePredictLocation, PropCell)
				&& !AACEEnvCellActor::HasActiveCollision(GetWorld(), static_cast<int32>(PropCell));
			// Sphere-less objects may still rotate, animate and emit particles.
			// They cannot translate, even if a create/vector packet carries gravity velocity.
			if (!bWaitForRoom && !bSetupHasNoMovementSpheres)
			{
				RemotePredictLocation += Travel;
				AcePhysicsVelocity = Velocity;
			}
			if (!bRemoteCorrectionPending) RemoteAnchorLocation = RemotePredictLocation;

			if (!AcePhysicsOmega.IsNearlyZero())
			{
				// Angular velocity is an axial vector: reflection of AC's X axis
				// reverses its handedness as well as its X component.
				const FVector OmegaUe = -FACEPosition::AceVectorToUnreal(AcePhysicsOmega, 1.f);
				const float Angle = OmegaUe.Size() * Step;
				if (Angle > KINDA_SMALL_NUMBER)
				{
					RemotePredictRotation = (FQuat(OmegaUe.GetSafeNormal(), Angle) * RemotePredictRotation).GetNormalized();
				}
			}
			else if (AcePhysicsVelocity.SizeSquared() > 0.01f &&
				(bMissile && (PhysicsState & ACEPhysicsState::AlignPath)))
			{
				// AlignPath: face travel direction (AC forward = +Y → Unreal after X flip).
				const FVector Dir = FACEPosition::AceVectorToUnreal(AcePhysicsVelocity, 1.f).GetSafeNormal();
				if (!Dir.IsNearlyZero())
				{
					// Only AlignPath projectiles face velocity. Creatures may
					// strafe or jump without changing their networked heading.
					RemotePredictRotation = FRotationMatrix::MakeFromYZ(Dir, FVector::UpVector).ToQuat();
				}
			}

			// CPhysicsObj::SetPositionInternal takes contact from the transition
			// that actually moved the body. A ceiling touching the upper sphere
			// is not a landing. Use the local player's swept fall for both spheres.
			const bool bPlayerFlight = bIsPlayer && !bMissile && !MovementSpheresAc.IsEmpty()
				&& (PhysicsState & ACEPhysicsState::Gravity) && GetWorld();
			if (bPlayerFlight)
			{
				const FVector Offset(0,0,MovementBodyOffsetZ*GetActorScale3D().GetAbsMax());
				const FCollisionQueryParams Params(SCENE_QUERY_STAT(ACERemoteAir),true,this);
				const auto Move = ACEBodySweep::MoveAirborne(*GetWorld(),PredictionStart+Offset,
					RemotePredictLocation+Offset,GetMovementBody(),Params,AcePhysicsVelocity.Z<=0.f,.6641741f);
				RemotePredictLocation = Move.Position-Offset;
				bool bLanded = Move.bLanded;
				// Standalone DAT previews have a heightfield but no landscape
				// collision body. Live players wait for resident collision above.
				if (!bLanded && !PlacementTerrain.IsValid() && AcePhysicsVelocity.Z<=0.f)
				{
					float GroundZ = 0.f;
					if (TraceGroundZ(RemotePredictLocation,GroundZ,true) && RemotePredictLocation.Z<=GroundZ+1.f)
					{
						RemotePredictLocation.Z = GroundZ+1.f;
						bLanded = true;
					}
				}
				if (bLanded)
				{
					AcePhysicsVelocity = FVector::ZeroVector;
					bHavePhysicsVelocity = false;
				}
				if (!bRemoteCorrectionPending) RemoteAnchorLocation = RemotePredictLocation;
			}
			else if (!bSetupHasNoMovementSpheres && !bMissile && (PhysicsState & ACEPhysicsState::Gravity) && AcePhysicsVelocity.Z <= 0.f)
			{
				float GroundZ = 0.f;
				if (bNeedsFloor ? (GroundZ = PropGroundZ, bPropSupport) : TraceGroundZ(RemotePredictLocation, GroundZ, true))
				{
					if (bProp && !MovementSpheresAc.IsEmpty())
					{
						float Bottom = MAX_flt;
						for (const auto& S : MovementSpheresAc) Bottom = FMath::Min(Bottom,S.Z-S.W);
						GroundZ -= Bottom*WorldScale*GetActorScale3D().GetAbsMax();
					}
					const float SkinCm = 1.f;
					if (RemotePredictLocation.Z <= GroundZ + SkinCm)
					{
						RemotePredictLocation.Z = GroundZ + SkinCm;
						if (!bRemoteCorrectionPending) RemoteAnchorLocation.Z = RemotePredictLocation.Z;
						if (AcePhysicsVelocity.Z < 0.f)
						{
							AcePhysicsVelocity.Z = 0.f;
						}
						// Released inventory retains its resting orientation and stops
						// at contact while awaiting the authoritative settled position.
						// Contact ends ballistic ownership; locomotion resumes from UpdateMotion.
						AcePhysicsVelocity = FVector::ZeroVector;
						if (AcePhysicsVelocity.SizeSquared() < 0.01f)
						{
							bHavePhysicsVelocity = false;
							AcePhysicsVelocity = FVector::ZeroVector;
						}
					}
				}
			}

			if (!bPlayerFlight) RemotePredictLocation = ResolvePredictedMovement(PredictionStart, RemotePredictLocation);
			if (bIsPlayer || (ItemType & ACEItemType::Creature))
			{
				// When the actor and predictor share a frame, reuse the swept
				// result. A second sweep would reject the same overlap again.
				const float Alpha = 1.f-FMath::Exp(-RemotePositionSmoothing*Step);
				FVector Display = RemotePredictLocation;
				if (!bPlayerFlight || !GetActorLocation().Equals(PredictionStart,.001))
				{
					Display = InterpolateRemoteLocation(RemotePredictLocation, Step, RemotePredictLocation-PredictionStart);
					Display = ResolvePredictedMovement(GetActorLocation(), Display);
				}
				SetActorLocationAndRotation(Display,FQuat::Slerp(GetActorQuat(),RemotePredictRotation,Alpha).GetNormalized());
			}
			else
			{
				SetActorLocationAndRotation(RemotePredictLocation,RemotePredictRotation);
			}
		}
		else
		{
			// Stock ACE only broadcasts F748 ~1 Hz. UpdateMotion is the dense signal for
			// turn + locomotion — integrate those here so remotes rotate/run continuously
			// instead of jumping once per position packet (~180° at default turn rate).
			FVector Velocity = FVector::ZeroVector;
			FVector StrafeVelocity = FVector::ZeroVector;

			const bool bMoveTo = RemoteMotion.MovementType == 6 || RemoteMotion.MovementType == 7;
			const bool bTurnTo = RemoteMotion.MovementType == 8 || RemoteMotion.MovementType == 9;

			if (bTurnTo)
			{
				// MovementManager resolves the target once when the command arrives.
				// Never resample a moving/late-spawned target on a later render frame.
				FVector FaceDir = RemoteTurnFaceDir;
				if (bHaveRemoteTurnFace && FaceDir.Normalize())
				{
					const FQuat Want = FACEPosition::QuatFromUnrealTravelDir2D(FaceDir);
					if (!bRemoteCorrectionPending)
						AdvanceRemoteTurn(Want, RemoteMotion.TurnToSpeed, DeltaTime);
					SetRemoteLocomotion(0.f, 0.f, false, 1.f);
					if (!bRemoteCorrectionPending && RemotePredictRotation.Equals(Want, .000001f))
					{
						RemotePredictRotation = Want;
						RemoteMotion.MovementType = 0;
						RemoteMotion.MoveToTargetGuid = 0;
						bHaveRemoteTurnFace = false;
					}
				}
			}
			else if (bMoveTo)
			{
				Velocity = bRemoteCorrectionPending ? FVector::ZeroVector : AdvanceRemoteMoveTo(Step);
			}
			else
			{
				if (!FMath::IsNearlyZero(RemoteMotion.Turn))
				{
					const float Rad = FMath::DegreesToRadians(
						-RemoteTurnRateDegrees * RemoteMotion.Turn * DeltaTime);
					const FQuat TurnDelta(FVector::UpVector, Rad);
					RemotePredictRotation = (TurnDelta * RemotePredictRotation).GetNormalized();
				}

				if (RemoteMotion.bMoving
					|| !FMath::IsNearlyZero(RemoteMotion.ForwardUnitsPerSecond)
					|| !FMath::IsNearlyZero(RemoteMotion.StrafeUnitsPerSecond))
				{
					const FVector Forward = RemotePredictRotation.RotateVector(FVector::YAxisVector);
					const FVector Right = RemotePredictRotation.RotateVector(FVector(-1.f, 0.f, 0.f));
					StrafeVelocity = Right * RemoteMotion.StrafeUnitsPerSecond * WorldScale * GetActorScale3D().GetAbsMax();
					Velocity = (
						Forward * RemoteMotion.ForwardUnitsPerSecond
						+ Right * RemoteMotion.StrafeUnitsPerSecond) * WorldScale * GetActorScale3D().GetAbsMax();
					{
						const float F = FMath::Clamp(RemoteMotion.Forward, -1.f, 1.f);
						const float S = FMath::Clamp(RemoteMotion.Strafe, -1.f, 1.f);
						const float Fwd = !FMath::IsNearlyZero(F) ? F
							: (RemoteMotion.ForwardUnitsPerSecond > KINDA_SMALL_NUMBER ? 1.f
								: (RemoteMotion.ForwardUnitsPerSecond < -KINDA_SMALL_NUMBER ? -1.f : 0.f));
						SetRemoteLocomotion(
							Fwd, S, RemoteMotion.bRunning,
							FMath::Max(0.05f, RemoteMotion.AnimPlayRate));
					}
				}
			}

			TOptional<FVector> StickyDestination;
			if (RemoteMotion.StickyTargetGuid != 0)
			{
				FVector Target;
				float Radius=0.f, Height=0.f;
				if (RemoteStickySeconds > 0.f && ResolveMovementTarget(RemoteMotion.StickyTargetGuid, Target, Radius, Height))
				{
					const FVector Direction = (Target - RemotePredictLocation).GetSafeNormal2D();
					if (!Direction.IsNearlyZero()) RemotePredictRotation = FACEPosition::QuatFromUnrealTravelDir2D(Direction);
					// Retail StickyManager::adjust_offset maintains 0.3m between
					// body edges, including backing away when the target moves in.
					// The ordinary body sweep below validates this displacement.
					StickyDestination = PredictionStart + ACERetailUseRange::StickyOffset(Target - RemotePredictLocation,
						GetMeleeBodyRadius() + Radius, RemoteMotion.MoveToRunRate, Step, WorldScale);
					RemoteStickySeconds=FMath::Max(0.f,RemoteStickySeconds-Step);
				}
				else RemoteMotion.StickyTargetGuid = 0;
			}

			// Update once per physics step: clearing/reapplying a directed turn
			// each frame would continually restart its animation at frame zero.
			if (Appearance) Appearance->SetTurnInput(RemoteTurnAnimationRate);
			// CPartArray advances non-cyclic position frames before the cyclic
			// velocity and before interpolation. Starting at full walk speed or
			// discarding the exit gets ahead/behind the next server position.
			const bool HadWalkingTransition = RemoteWalkingMotion.HasPending();
			float CycleSeconds = Step;
			const FTransform WalkingDelta = RemoteWalkingMotion.Advance(Step, CycleSeconds);
			RemotePredictLocation += RemotePredictRotation.RotateVector(FACEPosition::AceVectorToUnreal(
				WalkingDelta.GetTranslation(), WorldScale * GetActorScale3D().GetAbsMax()));
			RemotePredictRotation = (RemotePredictRotation * FACEPosition::AceQuatToUnreal(WalkingDelta.GetRotation())).GetNormalized();
			// Sidestep is an additive modifier, independent of forward links.
			if (HadWalkingTransition) { RemoteCycleRootTrack.Time = 0.f; RemoteCycleRootTrack.bApplyEntry = true; RemoteCycleElapsed = 0.f; }
            const bool AuthoredCycle = RemoteCycleCommand != 0 && RemoteCycleRootTrack.Keys.Num() > 1 && !RemoteMotion.IsDeathMotion();
            if (AuthoredCycle)
            {
                const float CycleStep = CycleSeconds*FMath::Max(.05f,RemoteMotion.AnimPlayRate);
                const FTransform CycleDelta = RemoteCycleRootTrack.AdvanceLooping(CycleStep);
                RemoteCycleElapsed += CycleStep;
                FVector Displacement = RemotePredictRotation.RotateVector(FACEPosition::AceVectorToUnreal(
                    CycleDelta.GetTranslation(),WorldScale*GetActorScale3D().GetAbsMax()));
                if (bMoveTo) Displacement = Displacement.GetClampedToMaxSize(RemoteMoveToStepLimit);
                RemotePredictLocation += Displacement + StrafeVelocity*Step;
                RemotePredictRotation = (RemotePredictRotation*FACEPosition::AceQuatToUnreal(CycleDelta.GetRotation())).GetNormalized();
            }
            else RemotePredictLocation += Velocity * CycleSeconds + StrafeVelocity * (Step - CycleSeconds);
            if (Appearance) Appearance->SetRemoteWalkingFrame(RemoteWalkingMotion.Display, CycleSeconds, HadWalkingTransition,
                AuthoredCycle ? RemoteCycleElapsed : -1.f);
			if (RemoteDeathRootTrack.IsActive())
			{
				// CPartArray/CSequence applies position frames before interpolation
				// and collision. A corpse is created at that final physics frame.
				const FTransform RootDelta = RemoteDeathRootTrack.Advance(CycleSeconds * RemoteDeathPlayRate);
				RemotePredictLocation += RemotePredictRotation.RotateVector(
					FACEPosition::AceVectorToUnreal(RootDelta.GetTranslation(),WorldScale*GetActorScale3D().GetAbsMax()));
				RemotePredictRotation = (RemotePredictRotation * FACEPosition::AceQuatToUnreal(RootDelta.GetRotation())).GetNormalized();
			}
			const bool Creature=bIsPlayer || (ItemType & ACEItemType::Creature) || IsCorpse();
			const bool Correcting=Creature && bRemoteCorrectionPending;
			if (Correcting)
			{
				// InterpolationManager::adjust_offset replaces (not adds to) the
				// animation displacement. The authoritative destination must stay
				// fixed while the body catches it, including after a stop/death.
				// CMotionInterp::get_adjusted_max_speed is 4 * run rate; it is
				// independent of the model's walk-cycle velocity and object scale.
				const float Speed = 8.f * FMath::Max(0.f,RemoteRunRate);
				const float Limit = (Speed>.0002f?Speed:7.5f)*WorldScale*Step;
				if (RemoteCorrectionFrames == 0)
					RemoteCorrectionStartDistance = FVector::Distance(PredictionStart, RemoteAnchorLocation);
				RemoteCorrectionTravelBudget += Limit;
				RemotePredictLocation = PredictionStart+(RemoteAnchorLocation-PredictionStart).GetClampedToMaxSize(Limit);
				// Retail replaces the complete animation offset, including rotation.
				// Directed movement keeps its heading; ordinary motion takes the
				// authoritative heading without adding another turn in this step.
				if (!StickyDestination.IsSet())
					RemotePredictRotation = bRemoteCorrectionKeepHeading ? PredictionStartRotation : RemoteAnchorRotation;
			}
			// PositionManager applies StickyManager after InterpolationManager.
			// A swing's live target spacing owns the final displacement.
			if (StickyDestination.IsSet()) RemotePredictLocation=StickyDestination.GetValue();

			// PositionManager applies ConstraintManager after interpolation and
			// sticky offsets, before collision. It counts requested travel since
			// the last accepted position, then progressively scales translation.
			// A radius of "two seconds at this speed" is not retail's constraint:
			// it freezes slow movers too early and mishandles changes in direction.
			if (Creature && bRemoteConstrained)
			{
				const float Factor = FMath::Clamp((RemoteConstraintMaxAc-RemoteConstraintTravelAc)
					/ (RemoteConstraintMaxAc-RemoteConstraintStartAc),0.f,1.f);
				const FVector Offset = (RemotePredictLocation-PredictionStart)*Factor;
				RemotePredictLocation = PredictionStart+Offset;
				RemoteConstraintTravelAc += Offset.Size()/WorldScale;
			}

			// Grounded packet corrections and locomotion share one collision body.
			// Retain presentation handover for older poses without contact metadata
			// and buffered VR/airborne state whose displayed frame is still catching up.
			const bool SharedPhysicsFrame = Creature && GetActorLocation().Equals(PredictionStart,.001f);
			const FVector Resolved=ResolvePredictedMovement(PredictionStart, RemotePredictLocation);
			const bool XYChanged=FVector::DistSquared2D(Resolved,RemotePredictLocation)>.0001;
			RemotePredictLocation=Resolved;
			if (Creature && XYChanged) ClampLocationToGround(RemotePredictLocation,&RemotePredictRotation);
			const float Alpha = 1.f - FMath::Exp(-RemotePositionSmoothing * DeltaTime);
			FVector DisplayMovement = RemotePredictLocation-PredictionStart;
			// Ground seating already corrects the displayed feet at their own XY.
			// Reapplying a predictor's vertical contact correction to those feet can
			// drive them below a platform after a slightly elevated server packet.
			// Preserve a collision-validated step-up. Ground seating can remove
			// a downward correction, but cannot lift a body already embedded in
			// the riser after transporting only XY past its rounded edge.
			if (bClampToGround && DisplayMovement.Z < 0) DisplayMovement.Z = 0;
			FVector NextLoc = SharedPhysicsFrame ? RemotePredictLocation
				: InterpolateRemoteLocation(RemotePredictLocation,DeltaTime,DisplayMovement);
			// Always seat Z for grounded remotes within the band — continuous XY integrate
			// used to leave feet floating between sparse F748s.
			// Match initial placement: Stuck signs/wall props retain the server's Z
			// even while a small network correction keeps their actor ticking.
			if (Creature)
			{
				// Retail applies interpolation offset before CTransition collision.
				// A ground ray alone allowed correction to cut through walls/risers.
				// Reuse the simulated sweep when both timelines already coincide.
				if (!GetActorLocation().Equals(PredictionStart,.001) || !NextLoc.Equals(Resolved,.001))
					NextLoc = ResolvePredictedMovement(GetActorLocation(),NextLoc);
			}
			else if (bClampToGround)
			{
				// The displayed point lags prediction. Never copy its terrain Z
				// into a prediction at different XY on a hill.
				ClampLocationToGround(NextLoc,&RemotePredictRotation);
			}
			if (Correcting)
			{
				// Retail InterpolationManager checks progress every five physics frames
				// and SetPositionSimple resynchronizes when its correction queue fails.
				// Constraints and sliding can consume the step without bringing the
				// body closer, even when no collision sweep actually blocks movement.
				const double Distance = FVector::Distance(NextLoc, RemoteAnchorLocation);
				bool Complete = Distance < .05f * WorldScale;
				bool Failed = false;
				if (!Complete && ++RemoteCorrectionFrames >= 5)
				{
					const double Progress = RemoteCorrectionStartDistance - Distance;
					if (!StickyDestination.IsSet() && RemoteCorrectionTravelBudget > 0.f
						&& (Progress < .0002f * WorldScale || Progress < .3f * RemoteCorrectionTravelBudget))
					{
						Complete = true;
						Failed = Distance >= .2f * WorldScale;
						if (Failed) ++RemoteCorrectionFailures;
					}
					RemoteCorrectionFrames = 0;
					RemoteCorrectionStartDistance = RemoteCorrectionTravelBudget = 0.f;
				}
				if (RemoteCorrectionFailures > 3 || (Failed && RemoteCorrectionQueue.IsEmpty()))
				{
					// UseTime blips to the last queued frame when interpolation fails.
					if (!RemoteCorrectionQueue.IsEmpty())
					{
						RemoteAnchorLocation = RemoteCorrectionQueue.Last().Key;
						RemoteAnchorRotation = RemoteCorrectionQueue.Last().Value;
					}
					NextLoc = RemotePredictLocation = RemoteAnchorLocation;
					if (!bRemoteCorrectionKeepHeading) RemotePredictRotation = RemoteAnchorRotation;
					RemoteCorrectionQueue.Reset();
					Complete = true;
				}
				if (Complete)
				{
					bRemoteCorrectionPending = !RemoteCorrectionQueue.IsEmpty();
					if (bRemoteCorrectionPending)
					{
						RemoteAnchorLocation = RemoteCorrectionQueue[0].Key;
						RemoteAnchorRotation = RemoteCorrectionQueue[0].Value;
						RemoteCorrectionQueue.RemoveAt(0, 1, EAllowShrinking::No);
					}
					else RemoteCorrectionFailures = 0;
					RemoteCorrectionFrames = 0;
					RemoteCorrectionStartDistance = RemoteCorrectionTravelBudget = 0.f;
				}
			}
			if (SharedPhysicsFrame) RemotePredictLocation = NextLoc;
			FQuat TargetRot = RemotePredictRotation;
			if ((TargetRot | GetActorQuat()) < 0.f)
			{
				TargetRot = TargetRot * -1.f;
			}
			// Locomotion/turning already advances the physics frame. A second
			// orientation filter delays starts, reversals and stops behind retail.
			SetActorLocationAndRotation(NextLoc,(Creature || bTurnTo) ? TargetRot
				: FQuat::Slerp(GetActorQuat(), TargetRot, Alpha).GetNormalized());
		}
	}

	if (bAttachedToParent)
	{
		UpdateHeldAttachmentPose();
	}

	RefreshActorTickEnabled();
}

bool AACEWorldEntityActor::ResolveIndoorOccupancy(const FVector& AtLocation, uint32& OutEnvCellId) const
{
	OutEnvCellId = 0;
	// Retail occupancy is the server CellId. Geometric EnvCell tests under outdoor
	// arches seated NPCs on look-in interiors (Collector floating in the gateway).
	if ((static_cast<uint32>(LastAceCellId) & 0xFFFFu) >= 0x0100u)
	{
		OutEnvCellId = static_cast<uint32>(LastAceCellId);
		return true;
	}
	(void)AtLocation;
	return false;
}

FVector AACEWorldEntityActor::InterpolateRemoteLocation(const FVector& Target, float DeltaTime, const FVector& Movement) const
{
	const float Dt=FMath::Max(0.f,DeltaTime);
	// Transport the simulated step directly; only smooth the network error.
	// Filtering ordinary locomotion added a speed-dependent trailing offset and
	// made every start/stop and sparse correction accelerate the visible body again.
	// A late packet may put the predictor just behind the displayed body. Do
	// not cancel its forward step: that turned a small timing error into a
	// backwards step. The final collision sweep now enforces walls and ledges.
	const FVector Current=GetActorLocation()+Movement;
	FVector Delta=(Target-Current)*(1.f-FMath::Exp(-RemotePositionSmoothing*Dt));
	// Retail CInterpolationManager::adjust_offset limits correction to twice
	// adjusted locomotion speed (7.5 AC/s when no speed is available). An
	// exponential blend alone can move metres in one frame after a late packet.
	// True teleports bypass this function at their explicit snap call sites.
	const float Speed=2.f*FMath::Max(RemoteWalkSpeedAc,RemoteRunSpeedAc)
		*FMath::Max(.05f,RemoteMotion.AnimPlayRate);
	const float Limit=(Speed>KINDA_SMALL_NUMBER?Speed:7.5f)*WorldScale*GetActorScale3D().GetAbsMax()*Dt;
	return Current+Delta.GetClampedToMaxSize(Limit);
}

void AACEWorldEntityActor::ApplyRemoteVRRoot(const FACEVRPose& Pose, float DeltaTime)
{
	const FVector TrackedRoot = Pose.Root * WorldScale;
	const bool NewEpoch = (bHaveVRPresentation && Pose.Teleport != VRPresentationTeleport)
		|| (bHaveRemoteTeleport && Pose.Teleport != RemoteTeleportSequence);
	const bool Snap = !bHaveRemotePredict || NewEpoch
		|| FVector::DistSquared(GetActorLocation(),TrackedRoot) > FMath::Square(RemoteSnapDistance*WorldScale);
	// Root and limbs have already been sampled on the same buffered timeline.
	// Transport that step directly; blend only a handover/correction offset.
	FVector Movement = bHaveVRPresentation && !Snap ? TrackedRoot-LastVRPresentationRoot : FVector::ZeroVector;
	const float MaxStep=2.f*FMath::Max(RemoteWalkSpeedAc,RemoteRunSpeedAc)
		*FMath::Max(.05f,RemoteMotion.AnimPlayRate)*WorldScale*GetActorScale3D().GetAbsMax()*FMath::Max(0.f,DeltaTime);
	// A buffer underrun or server correction is not a single locomotion step.
	if (Movement.SizeSquared()>FMath::Square(MaxStep)) Movement=FVector::ZeroVector;
	bHaveVRPresentation = true;
	VRPresentationTeleport = Pose.Teleport;
	bHaveRemoteTeleport = true;
	RemoteTeleportSequence = uint16(Pose.Teleport);
	LastVRPresentationRoot = TrackedRoot;
	// The pose buffer intentionally renders older samples. Keep a newer F748
	// correction intact so tracking loss/mode changes resume ordinary movement
	// at the latest server position, rather than discarding it every render frame.
	if (LastRemotePositionAt <= Pose.ReceivedAt)
	{
		RemotePredictLocation = RemoteAnchorLocation = TrackedRoot;
		bRemoteCorrectionPending = false;
		RemoteCorrectionQueue.Reset();
		RemoteCorrectionFailures = 0;
	}
	FVector Display = Snap ? TrackedRoot : InterpolateRemoteLocation(TrackedRoot,DeltaTime,Movement);
	// The latest VectorUpdate can describe a different instant from the buffered
	// pose. Establish support at this sample, never pull an older jump down merely
	// because a newer landing packet has arrived.
	float GroundZ=0;
	const bool Grounded=bClampToGround && TraceGroundZ(TrackedRoot,GroundZ,true)
		&& FMath::Abs(TrackedRoot.Z-GroundZ)<=.05f*WorldScale;
	if (!Snap) Display=ResolvePredictedMovement(GetActorLocation(),Display,Grounded);
	else if (Grounded) Display.Z=GroundZ+1.f;
	SetActorLocation(Display);
}

void AACEWorldEntityActor::EndRemoteVRRoot()
{
	if (!bHaveVRPresentation) return;
	bHaveVRPresentation = false;
	// Pose components keep ticking while a settled actor sleeps. Restore its
	// movement/correction tick even when no additional packet arrives on expiry.
	RefreshActorTickEnabled();
}

bool AACEWorldEntityActor::TraceGroundZ(const FVector& AtLocation, float& OutGroundZ, bool bCreatureSupport,
	const FQuat* Rotation, float MinDownCm) const
{
	TRACE_CPUPROFILER_EVENT_SCOPE(ACE_RemoteGround);
	UWorld* World = GetWorld();
	if (!World)
	{
		return false;
	}

	// Moving feet use a short support probe. A tall ray can choose a shop
	// ceiling/roof instead of the floor under the actor.
	const float UpProbe = bCreatureSupport ? MovementStepHeight*GetActorScale3D().GetAbsMax()+2.f : 4.f*WorldScale;
	const float DownProbe = bCreatureSupport ? FMath::Max(GroundClampBandAc*WorldScale, MinDownCm) : 16.f*WorldScale;
	const FVector Start(AtLocation.X, AtLocation.Y, AtLocation.Z + UpProbe);
	const FVector End(AtLocation.X, AtLocation.Y, AtLocation.Z - DownProbe);

	FCollisionQueryParams Params(SCENE_QUERY_STAT(ACERemoteGround), /*bTraceComplex*/ true, this);
	FCollisionObjectQueryParams ObjParams;
	ObjParams.AddObjectTypesToQuery(ECC_WorldStatic);

	uint32 OccupiedEnvCell = 0;
	const bool bIndoorCell = ResolveIndoorOccupancy(AtLocation, OccupiedEnvCell);

	// Multi-hit: skip fat prop capsules / sign-board scenery so NPCs stand on terrain,
	// not on town-sign boards or Setup cylinders.
	// Prefer the walkable surface nearest the server Z — first-hit from above often lands on
	// EnvCell roofs/ceilings (UpProbe starts above the ceiling), which put vendors on the roof.
	TArray<FHitResult> Hits;
	float BestAbsDelta = TNumericLimits<float>::Max();
	float BestZ = AtLocation.Z;
	float BestNormalZ = 0.f;
	bool bFound = false;
	if (World->LineTraceMultiByObjectType(Hits, Start, End, ObjParams, Params))
	{
		for (const FHitResult& Hit : Hits)
		{
			if (!Hit.bBlockingHit || !Hit.Component.IsValid())
			{
				continue;
			}
			if (const auto* Other = Cast<AACEWorldEntityActor>(Hit.GetActor()))
			{
				// Creature bodies and selection proxies are not floors. Authored
				// solid object meshes (bridges/platforms) are valid support.
				if (!bCreatureSupport || Other->bIsPlayer || (Other->ItemType & ACEItemType::Creature)
					|| Hit.Component->GetCollisionResponseToChannel(ECC_Pawn) != ECR_Block
					|| !Cast<UProceduralMeshComponent>(Hit.Component.Get())) continue;
			}
			if (const AACELandblockActor* Lb = Cast<AACELandblockActor>(Hit.GetActor()))
			{
				// Outdoor stabs (Yaraq town sign, flora) use forced draw collision — not walkable floors.
				// Only the heightfield TerrainMesh is ground — and never under indoor cells
				// (pulls dungeon pets/NPCs onto outdoor terrain Z through the floor).
				if ((bIndoorCell && Lb->TerrainMesh == Hit.Component.Get())
					|| (!bCreatureSupport && Lb->TerrainMesh != Hit.Component.Get()))
				{
					continue;
				}
			}
			if (bIndoorCell && Hit.Component.IsValid()
				&& Hit.Component->ComponentTags.Contains(FName(TEXT("ACEOutdoorTerrain"))))
			{
				continue;
			}
			// Indoor scenery has its own draw-visibility owner so a stair can
			// span rooms. Keep the originating cell for floor-support filtering.
			const AACEEnvCellActor* Env = Cast<AACEEnvCellActor>(Hit.GetActor());
			if (!Env && Hit.GetActor()) Env = Cast<AACEEnvCellActor>(Hit.GetActor()->GetOwner());
			if (Env)
			{
				// Outdoor pets/NPCs must never seat on EnvCells — Yaraq dungeon lids under
				// plaza footprints sit meters below grade and yanked summons under the world.
				if (!bIndoorCell && !bCreatureSupport)
				{
					continue;
				}
				// Do not choose another story just because its mesh overlaps in XY.
				if (static_cast<uint32>(Env->EnvCellId) != OccupiedEnvCell)
				{
					// A remote can cross cell portals before its next F748. Accept
					// only a streamed cell whose actual volume contains these feet.
					auto* GI = World->GetGameInstance();
					auto* Dat = GI ? GI->GetSubsystem<UACEDatSubsystem>() : nullptr;
					if (!bCreatureSupport || !Dat || !Dat->FindEnvCellMesh(Env->EnvCellId,WorldScale)
						|| !Dat->IsPointInsideEnvCell(Env->EnvCellId,Hit.ImpactPoint+FVector(0,0,2),WorldScale)) continue;
				}
				// Prefer PhysicsPolygons floors when present — draw CellMesh includes ceilings/roofs.
				if (Env->CellCollisionMesh && Env->CellCollisionMesh->GetNumSections() > 0
					&& Hit.Component.Get() == Env->CellMesh)
				{
					continue;
				}
			}
			// Walls / underside of ceilings are not standable.
			if (Hit.ImpactNormal.Z < (bIsPlayer && bCreatureSupport ? .6641741f : .45f))
			{
				continue;
			}
			float HitZ = Hit.ImpactPoint.Z;
			// Outdoor heightfield: retail contact is landZ - waterDepth (NPCs were left on the
			// dry surface until they moved, then soft-follow yanked them up to grade).
			if (const AACELandblockActor* LbTerrain = Cast<AACELandblockActor>(Hit.GetActor()))
			{
				if (LbTerrain->TerrainMesh == Hit.Component.Get())
				{
					if (UGameInstance* GI = World->GetGameInstance())
					{
						if (UACEDatSubsystem* Dat = GI->GetSubsystem<UACEDatSubsystem>())
						{
							HitZ -= Dat->GetOutdoorWaterDepthCm(AtLocation.X, AtLocation.Y, WorldScale);
						}
					}
				}
			}
			else if (Hit.Component.IsValid()
				&& Hit.Component->ComponentTags.Contains(FName(TEXT("ACEOutdoorTerrain"))))
			{
				if (UGameInstance* GI = World->GetGameInstance())
				{
					if (UACEDatSubsystem* Dat = GI->GetSubsystem<UACEDatSubsystem>())
					{
						HitZ -= Dat->GetOutdoorWaterDepthCm(AtLocation.X, AtLocation.Y, WorldScale);
					}
				}
			}
			if (bIndoorCell && (HitZ - AtLocation.Z) > 1.25f * WorldScale)
			{
				continue;
			}
			if (bCreatureSupport && (bIsPlayer || (ItemType & ACEItemType::Creature) || IsCorpse())
				&& !MovementSpheresAc.IsEmpty())
			{
				// Contact belongs to the authored spheres, not the ray at the root.
				// On an incline, seating the root directly on the plane embeds a
				// sphere. Repeated slide corrections then move it sideways each tick.
				const FVector Normal = Hit.ImpactNormal.GetSafeNormal();
				const float Scale = WorldScale*GetActorScale3D().GetAbsMax();
				float Support = -MAX_flt;
				for (const auto& Sphere : MovementSpheresAc)
				{
					const FVector Center = (Rotation ? *Rotation : GetActorQuat()).RotateVector(FACEPosition::AceVectorToUnreal(
						FVector(Sphere.X,Sphere.Y,Sphere.Z),Scale));
					Support = FMath::Max(Support,float((Sphere.W*Scale-FVector::DotProduct(Normal,Center))/Normal.Z));
				}
				HitZ += Support;
			}
			const float AbsDelta = FMath::Abs(HitZ - AtLocation.Z);
			if (AbsDelta < BestAbsDelta)
			{
				BestAbsDelta = AbsDelta;
				BestZ = HitZ;
				BestNormalZ = Hit.ImpactNormal.Z;
				bFound = true;
			}
		}
	}
	if (bFound)
	{
		// Keep the lower body sphere clear of the old tread while stepping
		// down. The center ray already verified a reachable lower floor; it
		// must not pull the body straight through the riser behind the feet.
		const float Scale=GetActorScale3D().GetAbsMax();
		const float Drop=AtLocation.Z-BestZ;
		if(bCreatureSupport && BestNormalZ>.99f && Drop>1.1f && Drop<=MovementStepDownHeight*Scale+2.f)
		{
			float Contact=BestZ;
			FCollisionQueryParams SupportParams(SCENE_QUERY_STAT(ACERemoteTread),true,this);
			if(ACEBodySweep::FindFootSupport(*World,AtLocation,MovementSweepRadius*Scale,
				Drop+1.f,SupportParams,Contact,0.f,true)) BestZ=FMath::Max(BestZ,Contact);
		}
		OutGroundZ = BestZ;
		return true;
	}

	// Indoor cells: never use outdoor heightfield — that pulls dungeon props to terrain Z.
	uint32 OccupiedEnvCellFallback = 0;
	if (ResolveIndoorOccupancy(AtLocation, OccupiedEnvCellFallback))
	{
		return false;
	}

	// Terrain mesh not streamed here yet — fall back to the outdoor heightfield sampler.
	if (UGameInstance* GI = World->GetGameInstance())
	{
		if (UACEDatSubsystem* Dat = GI->GetSubsystem<UACEDatSubsystem>())
		{
			float SampledZ = AtLocation.Z;
			if (Dat->SampleOutdoorGroundZ(AtLocation.X, AtLocation.Y, WorldScale, SampledZ))
			{
				OutGroundZ = SampledZ;
				return true;
			}
		}
	}
	return false;
}

void AACEWorldEntityActor::SetSelectionHighlight(float Strength)
{
	if (Appearance) Appearance->SetSelectionHighlight(Strength);
}

bool AACEWorldEntityActor::FindMeleeContact(const FVector& A, const FVector& B, float& Along) const
{
	FVector Blade, Body;
	FMath::SegmentDistToSegmentSafe(A,B,GetActorLocation(),GetActorLocation()+FVector(0,0,GetMeleeBodyHeight()),Blade,Body);
	bool Hit = FVector::DistSquared(Blade,Body) <= FMath::Square(GetMeleeBodyRadius()+WorldScale*.18f);
	Along = Hit ? float(FVector::Distance(A,Blade)/FMath::Max(1.,FVector::Distance(A,B))) : 1.f;
	if (!Appearance) return Hit;
	for (int32 P=0; P<Appearance->GetPartCount(); ++P)
	{
		auto* Part=Cast<UProceduralMeshComponent>(Appearance->GetPartMesh(P));
		if (!Part || !Part->IsVisible()) continue;
		const FTransform Transform=Part->GetComponentTransform();
		const FVector Start=Transform.InverseTransformPosition(A), End=Transform.InverseTransformPosition(B);
		const FVector Padding=FVector(WorldScale*.18f)/Transform.GetScale3D().GetAbs().ComponentMax(FVector(.001f));
		for (int32 S=0; S<Part->GetNumSections(); ++S)
			if (const auto* Section=Part->GetProcMeshSection(S); Section && Section->bSectionVisible)
			{
				const FBox Bounds=Section->SectionLocalBox.ExpandBy(Padding);
				float Time=0; FVector Position, Normal;
				if (Bounds.IsInsideOrOn(Start) || FMath::LineExtentBoxIntersection(Bounds,Start,End,FVector::ZeroVector,Position,Normal,Time))
				{ Along=FMath::Min(Along,Time); Hit=true; }
			}
	}
	return Hit;
}

FBox AACEWorldEntityActor::GetProjectileContactBounds(float RadiusCm) const
{
	FBox Bounds(ForceInit);
	const float Pad=FMath::Max(0.f,RadiusCm)+WorldScale*.10f;
	if(Appearance) for(int32 P=0;P<Appearance->GetPartCount();++P)
	{
		auto* Part=Cast<UProceduralMeshComponent>(Appearance->GetPartMesh(P));
		if(!Part || !Part->IsVisible()) continue;
		const FTransform& Transform=Part->GetComponentTransform();
		const FVector Padding=FVector(Pad)/Transform.GetScale3D().GetAbs().ComponentMax(FVector(.001f));
		for(int32 S=0;S<Part->GetNumSections();++S)
			if(const auto* Section=Part->GetProcMeshSection(S);Section && Section->bSectionVisible)
				Bounds+=Section->SectionLocalBox.ExpandBy(Padding).TransformBy(Transform);
	}
	if(!Bounds.IsValid)
	{
		const float R=GetMeleeBodyRadius();
		Bounds=FBox(GetActorLocation()-FVector(R,R,0),GetActorLocation()+FVector(R,R,GetMeleeBodyHeight())).ExpandBy(Pad);
	}
	return Bounds;
}

bool AACEWorldEntityActor::FindProjectileContact(const FVector& A, const FVector& B, float RadiusCm, float& Along) const
{
	Along=1.f; bool Hit=false, HasGeometry=false;
	const float Pad=FMath::Max(0.f,RadiusCm)+WorldScale*.10f;
	if (Appearance) for (int32 P=0; P<Appearance->GetPartCount(); ++P)
	{
		auto* Part=Cast<UProceduralMeshComponent>(Appearance->GetPartMesh(P));
		if (!Part || !Part->IsVisible()) continue;
		const FTransform Transform=Part->GetComponentTransform();
		const FVector Start=Transform.InverseTransformPosition(A), End=Transform.InverseTransformPosition(B);
		const FVector Padding=FVector(Pad)/Transform.GetScale3D().GetAbs().ComponentMax(FVector(.001f));
		for (int32 S=0; S<Part->GetNumSections(); ++S)
			if (const auto* Section=Part->GetProcMeshSection(S); Section && Section->bSectionVisible)
			{
				HasGeometry=true; const FBox Bounds=Section->SectionLocalBox.ExpandBy(Padding);
				float Time=0; FVector Position, Normal;
				if (Bounds.IsInsideOrOn(Start) || FMath::LineExtentBoxIntersection(Bounds,Start,End,FVector::ZeroVector,Position,Normal,Time))
				{ Along=FMath::Min(Along,Time); Hit=true; }
			}
	}
	if (!HasGeometry)
	{
		const float R=GetMeleeBodyRadius();
		const FBox Bounds=FBox(GetActorLocation()-FVector(R,R,0),GetActorLocation()+FVector(R,R,GetMeleeBodyHeight())).ExpandBy(Pad);
		FVector Position,Normal;
		if (Bounds.IsInsideOrOn(A)) { Along=0; return true; }
		return FMath::LineExtentBoxIntersection(Bounds,A,B,FVector::ZeroVector,Position,Normal,Along);
	}
	return Hit;
}

FVector AACEWorldEntityActor::GetSoundEmitLocation() const
{
	if (CollisionProxy && CollisionProxy->IsRegistered())
	{
		return CollisionProxy->GetComponentLocation();
	}
	if (Appearance && bUsingDatMesh)
	{
		FBox VisualBox(ForceInit);
		if (Appearance->GetVisualWorldBounds(VisualBox) && VisualBox.IsValid)
		{
			return VisualBox.GetCenter();
		}
	}
	return GetActorLocation();
}

void AACEWorldEntityActor::SupportDroppedItem(FVector& Location, const FQuat& Rotation) const
{
	// Corpses retain the creature's physics origin and final DAT pose. Mesh
	// bounds are not a collision body and must never lift that pose on spawn.
	if (!Appearance || ParentGuid != 0 || IsWieldedWorldItem() || bIsPlayer || bIsSelf || IsCorpse()
		|| (ItemType & ACEItemType::Creature) != 0 || (PhysicsState & ACEPhysicsState::Gravity) == 0
		|| (ObjectDescriptionFlags & ACEObjectDescFlag::Stuck) != 0
		|| IsRetailPortalEffectSetup(static_cast<uint32>(SetupId))) return;
	if (GroundSupportRevision != Appearance->GetAppearanceRevision())
	{
		GroundSupportRevision=Appearance->GetAppearanceRevision(); GroundSupportPoints.Reset();
		// Reuse visible part bounds; cache at appearance changes only. No mesh
		// generation, rigid-body simulation or extra draw calls for dropped items.
		for (int32 P=0; P<Appearance->GetPartCount() && P<8; ++P)
		{
			auto* Part=Cast<UProceduralMeshComponent>(Appearance->GetPartMesh(P));
			if (!Part || !Part->IsVisible()) continue;
			FBox Box(ForceInit);
			for (int32 S=0; S<Part->GetNumSections(); ++S)
				if (const auto* Section=Part->GetProcMeshSection(S); Section && Section->bSectionVisible) Box+=Section->SectionLocalBox;
			if (!Box.IsValid) continue;
			const FTransform PartToActor=Part->GetComponentTransform().GetRelativeTransform(GetActorTransform());
			for (int32 Corner=0; Corner<8; ++Corner)
				GroundSupportPoints.Add(PartToActor.TransformPosition(FVector(Corner&1 ? Box.Max.X : Box.Min.X,
					Corner&2 ? Box.Max.Y : Box.Min.Y,Corner&4 ? Box.Max.Z : Box.Min.Z)));
		}
	}
	UACEDatSubsystem* Dat=GetGameInstance() ? GetGameInstance()->GetSubsystem<UACEDatSubsystem>() : nullptr;
	uint32 Cell; const bool Indoor=ResolveIndoorOccupancy(Location,Cell);
	const FTransform Pose(Rotation,Location,GetActorScale3D());
	float SupportedZ=Location.Z;
	for (const FVector& Local:GroundSupportPoints)
	{
		const FVector Point=Pose.TransformPosition(Local);
		float Ground;
		const bool Found=!Indoor && Dat ? Dat->SampleOutdoorGroundZ(Point.X,Point.Y,WorldScale,Ground) : TraceGroundZ(Point,Ground);
		if (Found && (!Indoor || Ground-Location.Z<WorldScale*1.25f))
			SupportedZ=FMath::Max(SupportedZ,float(Location.Z+Ground+1.f-Point.Z));
	}
	Location.Z=SupportedZ;
}

bool AACEWorldEntityActor::ClampLocationToGround(FVector& InOutLocation, const FQuat* Rotation) const
{
	// Honor the effective network state for every item type, including Creature
	// props. ACE's explicit GravityStatus=false overrides an integer default that
	// still contains Gravity; do not reintroduce it through visual ground seating.
	if (bSetupHasNoMovementSpheres || !bClampToGround || (PhysicsState & ACEPhysicsState::Gravity) == 0)
	{
		return true;
	}
	const bool bCreatureLike = bIsPlayer || bIsSelf || IsCorpse()
		|| (ItemType & ACEItemType::Creature) != 0;
	// Stuck means the object cannot be picked up; creatures commonly carry it
	// too. Only anchored scenery keeps authored Z. Applying this exemption to
	// players/monsters left them running over slopes until the next position.
	if (!bCreatureLike && (ObjectDescriptionFlags & ACEObjectDescFlag::Stuck) != 0)
	{
		return true;
	}

	float GroundZ = 0.f;
	uint32 OccupiedEnv = 0;
	const bool bIndoorEnt = ResolveIndoorOccupancy(InOutLocation, OccupiedEnv);
	if (bCreatureLike)
	{
		// Retail advances contact/step-down along with locomotion. Sampling the
		// terrain only (or skipping indoor feet) leaves stair-step height changes
		// until the next server position. Keep jumps/flying actors out of this path.
		if (bHavePhysicsVelocity) return true;
		if (TraceGroundZ(InOutLocation,GroundZ,true,Rotation))
		{
			const float Delta = InOutLocation.Z-GroundZ;
			// CTransition steps down only within the setup's scaled step range.
			// The broad trace band is a search bound, not permission to move the
			// server origin onto any floor below it. Creature-based props (and
			// actors on raised platforms) otherwise sink on a contact update.
			const float StepDownCm=MovementStepDownHeight*GetActorScale3D().GetAbsMax()+2.f;
			if (Delta >= -MovementStepHeight*GetActorScale3D().GetAbsMax()-2.f
				&& Delta <= FMath::Min(GroundClampBandAc*WorldScale,StepDownCm)) InOutLocation.Z=GroundZ+1.f;
		}
		// Missing geometry must not make every idle NPC tick/retrace indefinitely.
		return true;
	}
	bool bHaveGround = false;
	if (!bIndoorEnt)
	{
		if (UWorld* World = GetWorld())
		{
			if (UGameInstance* GI = World->GetGameInstance())
			{
				if (UACEDatSubsystem* Dat = GI->GetSubsystem<UACEDatSubsystem>())
				{
					bHaveGround = Dat->SampleOutdoorGroundZ(InOutLocation.X, InOutLocation.Y, WorldScale, GroundZ);
				}
			}
		}
	}
	if (!bHaveGround)
	{
		bHaveGround = TraceGroundZ(InOutLocation, GroundZ);
	}
	if (!bHaveGround)
	{
		return false;
	}
	if (bIndoorEnt && (GroundZ - InOutLocation.Z) > 1.25f * WorldScale)
	{
		return true;
	}

	constexpr float SkinCm = 1.f;
	float WaterDepthCm = 0.f;
	if (UWorld* World = GetWorld())
	{
		if (UGameInstance* GI = World->GetGameInstance())
		{
			if (UACEDatSubsystem* Dat = GI->GetSubsystem<UACEDatSubsystem>())
			{
				WaterDepthCm = Dat->GetOutdoorWaterDepthCm(InOutLocation.X, InOutLocation.Y, WorldScale);
			}
		}
	}
	const float BandCm = FMath::Max(0.5f, GroundClampBandAc) * WorldScale
		+ FMath::Max(0.f, WaterDepthCm);
	const float Delta = InOutLocation.Z - GroundZ;
	const bool bPortalFx = IsRetailPortalEffectSetup(static_cast<uint32>(SetupId));
	// CPhysicsObj::enter_world places the supplied frame and resolves contact;
	// Gravity alone does not authorize projecting an item onto terrain below it.
	// Loose items can rest on tables/shelves whose collision has not streamed yet.
	// Preserve their server elevation, including during position smoothing. Keep
	// the existing penetration/slope support for items already touching the floor.
	if (!bPortalFx && Delta > SkinCm)
	{
		// An item's wide resting mesh can still intersect an uphill slope even
		// when its origin clears it. This support pass only lifts; it never drops
		// an elevated origin down to terrain beneath a table or platform.
		SupportDroppedItem(InOutLocation, Rotation ? *Rotation : GetActorQuat());
		return true;
	}
	// Keep the existing ground seating band for portal artwork. Other props only
	// resolve penetration/contact here; their elevation comes from the server.
	const float MaxDropCm = BandCm;
	if (Delta < -0.5f)
	{
		// Sunk under the surface — always lift.
		InOutLocation.Z = GroundZ + SkinCm;
		SupportDroppedItem(InOutLocation, Rotation ? *Rotation : GetActorQuat());
	}
	else if (Delta < BandCm || (bPortalFx && Delta < 8.f * WorldScale))
	{
		if (Delta <= MaxDropCm)
		{
			InOutLocation.Z = GroundZ + SkinCm;
			SupportDroppedItem(InOutLocation, Rotation ? *Rotation : GetActorQuat());
		}
	}
	return true;
}

void AACEWorldEntityActor::CheckRemotePlayerSupport()
{
	// CPhysicsObj::enter_world -> SetPositionInternal. A missing cell defers
	// placement. Once resident, a failed step down means no contact, even
	// when the next floor is completely outside the probe.
	bPendingGroundClamp = false;
	if (!bClampToGround || bIsSelf || ParentGuid || bAttachedToParent || bHaveVRPresentation
		|| !bHaveRemotePredict
		|| MovementSpheresAc.IsEmpty() || !(PhysicsState & ACEPhysicsState::Gravity)
		|| (PhysicsState & (ACEPhysicsState::Static | ACEPhysicsState::Missile))) return;
	if (PlacementTerrain.IsValid() && !PlacementTerrain->IsObjectCellCollisionReady(LastAceCellId))
	{
		bPendingGroundClamp = true;
		return;
	}
	if (bHavePhysicsVelocity) return;

	// CTransition::find_placement_position uses the scaled setup step height
	// and limits the step for a single small sphere.
	const float Scale = GetActorScale3D().Z;
	const float Radius = MovementSpheresAc[0].W * WorldScale * Scale;
	const float StepDown = ACEBodySweep::StepDownProbeDistance(Radius, MovementSpheresAc.Num(), MovementStepDownHeight * Scale);
	float Ground = 0.f;
	if (TraceGroundZ(RemotePredictLocation, Ground, true, &RemotePredictRotation, StepDown)
		&& RemotePredictLocation.Z - Ground <= StepDown)
	{
		RemotePredictLocation.Z = Ground + 1.f;
		RemoteAnchorLocation = RemotePredictLocation;
		return;
	}
	// enter_world activates dynamic bodies even at rest. Without walkable
	// contact calc_acceleration leaves gravity active until local landing.
	bHavePhysicsVelocity = true;
}

void AACEWorldEntityActor::RefreshActorTickEnabled()
{
	const bool bMissile = (PhysicsState & ACEPhysicsState::Missile) != 0;
	// Appearance has its own component tick. Settled creatures need no repeated
	// occupancy/ground queries; position and motion packets wake this actor again.
	const bool bSettling = bHaveRemotePredict &&
		(!GetActorLocation().Equals(RemotePredictLocation, 0.1f)
		 || !GetActorQuat().Equals(RemotePredictRotation, 0.0001f));
	const bool bDirectedMotion = RemoteMotion.MovementType >= 6 && RemoteMotion.MovementType <= 9;
	const bool bNeed = bAttachedToParent || bHavePhysicsVelocity || bMissile || bSettling || bDirectedMotion || RemoteMotion.StickyTargetGuid != 0
		|| bRemoteCorrectionPending || RemoteDeathRootTrack.IsActive() || RemoteWalkingMotion.HasPending()
		|| RemoteMotion.bMoving || bPendingGroundClamp || PendingRemoteLanding.IsSet()
		|| !FMath::IsNearlyZero(RemoteMotion.Turn)
		|| !FMath::IsNearlyZero(RemoteMotion.StrafeUnitsPerSecond)
		|| !FMath::IsNearlyZero(RemoteMotion.ForwardUnitsPerSecond);
	SetActorTickEnabled(bNeed);
}

void AACEWorldEntityActor::ApplyPositionPlacement(int32 PlacementId)
{
	if (Appearance && Appearance->ApplyPositionPlacement(PlacementId))
	{
		const bool bWorldCollide = ParentGuid == 0 && !bIsSelf && !IsEthereal()
			&& !IsCorpse() && (PhysicsState & ACEPhysicsState::Missile) == 0;
		ConfigureWorldCollision(bWorldCollide);
	}
}

void AACEWorldEntityActor::ApplyACEPosition(const FACEPosition& Position, bool bPositionEvent)
{
	if (bAttachedToParent || ParentGuid != 0)
	{
		return;
	}
	if (!Position.IsValid())
	{
		return;
	}
	FVector NewLocation = Position.ToUnrealLocation(WorldScale);
	FQuat NewRotation = Position.ToUnrealQuat();
	const bool NewTeleport=Position.bHasTeleportSequence && bHaveRemoteTeleport
		&& Position.TeleportSequence!=RemoteTeleportSequence;
	if (NewTeleport)
	{
		RemoteDeathRootTrack.Reset();
		// Remove link animations on world exit, retaining the current cycle.
		RemoteWalkingMotion.Pending.Reset();
		RemoteWalkingMotion.Display = {};
	}
	if (Position.bHasTeleportSequence)
	{
		bHaveRemoteTeleport=true;
		RemoteTeleportSequence=Position.TeleportSequence;
	}
	const bool Creature=bIsPlayer || (ItemType & ACEItemType::Creature) || IsCorpse();
	FVector PlayerLocation;
	const auto* Client = GetGameInstance() ? GetGameInstance()->GetSubsystem<UACEClientSubsystem>() : nullptr;
	// MoveOrTeleport chooses SetPositionSimple at player_distance >= 96 AC.
	// Nearby corrections use interpolation even for a large error; only a new
	// teleport epoch bypasses it. Error magnitude is not a teleport signal.
	const bool FarPosition = Creature && bPositionEvent && Position.bHasContactState && Position.bIsGrounded
		&& Client && ResolveFacingTarget(Client->GetPlayerGuid(), PlayerLocation)
		&& FVector::DistSquared(GetActorLocation(), PlayerLocation) >= FMath::Square(96.f * WorldScale);
	const bool bSnap = !bHaveRemotePredict || NewTeleport || FarPosition || (bIsPlayer && bPendingGroundClamp)
		// A full descriptor supplies placement, not extrapolated movement. A
		// sphere-less model cannot walk from its old placement to that frame.
		|| (bSetupHasNoMovementSpheres && !bPositionEvent)
		|| (!Creature && FVector::DistSquared(GetActorLocation(),NewLocation)>FMath::Square(RemoteSnapDistance*WorldScale));
	if (bSnap) PendingRemoteLanding.Reset();
	if (Creature && !bSnap && Position.bHasContactState)
	{
		// CPhysicsObj::MoveOrTeleport ignores non-contact F748s. Jump velocity
		// has its own VectorUpdate sequence: replaying the velocity/position from
		// a delayed F748 rewound an in-flight avatar on every correction.
		if (!Position.bIsGrounded) return;
		// Retail only applies the queued interpolation offset after local contact.
		// A landing packet must not terminate the arc ahead of the rendered body.
		if (bHavePhysicsVelocity)
		{
			PendingRemoteLanding=Position;
			return;
		}
		PendingRemoteLanding.Reset();
	}
	const int32 PreviousCell = LastAceCellId;
	LastAceCellId = Position.CellId;
	if (Appearance) Appearance->UpdateCellLighting(Position.CellId);
	// A grounded position received after Ready already accounts for the
	// follower's travel. Finish the remaining stride visually while ordinary
	// interpolation brings the body to that position.
	if (bIsPlayer && bPositionEvent && Position.bHasContactState && Position.bIsGrounded
		&& RemoteMotion.MovementType == 0 && !RemoteMotion.bMoving && !RemoteMotion.ActionCommand
		&& ACEMotion::NormalizeCommand(RemoteMotion.ForwardCommand) == ACEMotion::Ready
		&& RemoteWalkingMotion.HasPending())
	{
		RemoteWalkingMotion.bStopPositionConfirmed = true;
	}
	// SmartBox::HandleReceivedPosition constrains remote bodies from their
	// current frame after an accepted MoveOrTeleport, with zero accumulated
	// travel. CreateObject/appearance descriptors are not new position events.
	if (Creature && bPositionEvent && Position.bHasContactState)
	{
		bRemoteConstrained = true;
		RemoteConstraintTravelAc = 0.f;
		const bool Indoor = (uint32(Position.CellId)&0xffffu) >= 0x100u;
		RemoteConstraintStartAc = Indoor ? 5.f : 10.f;
		RemoteConstraintMaxAc = Indoor ? 20.f : 50.f;
	}
	else if (bSnap) bRemoteConstrained = false;
	LastRemotePositionAt = FPlatformTime::Seconds();
	if (bHaveRemotePredict && (NewRotation | RemotePredictRotation) < 0.f)
	{
		NewRotation = NewRotation * -1.f;
	}

	// MoveToManager::is_moving_to also includes TurnToObject/Heading.
	const bool KeepHeading = RemoteMotion.MovementType >= 6 && RemoteMotion.MovementType <= 9;
	// Network feet use retail sphere support; do not let a vertical seating
	// difference defeat the horizontal 5 cm tolerance and reintroduce weaving.
	if (Creature && !bSnap && Position.bIsGrounded && !bHavePhysicsVelocity && bClampToGround)
		ClampLocationToGround(NewLocation);
	const float ToleranceSq = FMath::Square(.05f * WorldScale);
	if (!bSnap && Creature && !bHaveVRPresentation && Position.bIsGrounded
		&& FVector::DistSquared(GetActorLocation(), NewLocation) > ToleranceSq)
	{
		const FVector& Tail = RemoteCorrectionQueue.IsEmpty() ? RemoteAnchorLocation : RemoteCorrectionQueue.Last().Key;
		const FVector& From = bRemoteCorrectionPending ? Tail : GetActorLocation();
		const float BlipDistance = (uint32(PreviousCell) & 0xffffu) >= 0x100u ? 20.f : 100.f;
		// InterpolateTo checks a discontinuity against the previous queued sample.
		if (FVector::DistSquared(From, NewLocation) > FMath::Square(BlipDistance * WorldScale))
			RemoteCorrectionFailures = 4;
		bRemoteCorrectionKeepHeading = KeepHeading;
		if (!bRemoteCorrectionPending || (RemoteCorrectionQueue.IsEmpty() && FVector::DistSquared(Tail, NewLocation) < ToleranceSq))
		{
			RemoteAnchorLocation = NewLocation;
			RemoteAnchorRotation = NewRotation;
			if (!bRemoteCorrectionPending)
			{
				RemoteCorrectionFrames = 0;
				RemoteCorrectionStartDistance = RemoteCorrectionTravelBudget = 0.f;
			}
		}
		else
		{
			if (!RemoteCorrectionQueue.IsEmpty() && FVector::DistSquared(Tail, NewLocation) < ToleranceSq)
				RemoteCorrectionQueue.Pop(EAllowShrinking::No);
			if (RemoteCorrectionQueue.Num() == 19)
			{
				RemoteAnchorLocation = RemoteCorrectionQueue[0].Key;
				RemoteAnchorRotation = RemoteCorrectionQueue[0].Value;
				RemoteCorrectionQueue.RemoveAt(0, 1, EAllowShrinking::No);
				RemoteCorrectionFrames = 0;
				RemoteCorrectionStartDistance = RemoteCorrectionTravelBudget = 0.f;
			}
			RemoteCorrectionQueue.Emplace(NewLocation, NewRotation);
		}
		bRemoteCorrectionPending = true;
	}
	else
	{
		RemoteCorrectionQueue.Reset();
		RemoteCorrectionFailures = 0;
		bRemoteCorrectionPending = false;
		RemoteAnchorLocation = NewLocation;
		RemoteAnchorRotation = NewRotation;
	}
	// Retail InterpolationManager completes position corrections within 0.05 AC.
	// Keep sub-tolerance noise out of the predictor (especially sideways drift
	// when running alongside someone). Larger corrections remain authoritative.
	if (Creature && !bSnap && Position.bIsGrounded && !bHaveVRPresentation)
		RemotePredictLocation = GetActorLocation();
	else if (bSnap || !Creature
		|| !Position.bIsGrounded
		|| FVector::DistSquared(RemotePredictLocation,NewLocation) >= FMath::Square(.05f*WorldScale))
		RemotePredictLocation = NewLocation;
	// CPhysicsObj::MoveOrTeleport preserves heading for every directed command,
	// including TurnTo, while ordinary interpreted motion accepts the packet frame.
	if (bSnap || (!KeepHeading && !bRemoteCorrectionPending))
	{
		RemotePredictRotation = NewRotation;
	}
	bHaveRemotePredict = true;

	const bool bMissile = (PhysicsState & ACEPhysicsState::Missile) != 0;
	// MoveOrTeleport uses a creature position packet as a destination. Its
	// sampled velocity is not a VectorUpdate impulse, even on a slope.
	if (Position.bHasVelocity && !(bPositionEvent && Creature && !bMissile))
	{
		ApplyPhysicsVelocity(Position.Velocity, AcePhysicsOmega);
	}
	else if (!bMissile)
	{
		// F748 without velocity means locomotion / grounded — stop leftover ballistic
		// integrate from a prior jump (pets/summons were falling through floors).
		bHavePhysicsVelocity = false;
		AcePhysicsVelocity = FVector::ZeroVector;
		AcePhysicsOmega = FVector::ZeroVector;
	}
	if (Position.bIsGrounded && !bMissile)
	{
		bHavePhysicsVelocity = false;
		AcePhysicsVelocity = FVector::ZeroVector;
	}

	// The next physics tick applies the accepted correction frame.

	if (bSnap)
	{
		if (bIsPlayer)
		{
			// GotoLostCell removes a body from visibility until
			// reenter_visibility can place it in the resident cell.
			CheckRemotePlayerSupport();
			NewLocation = RemotePredictLocation;
			SetActorHiddenInGame(!bCellVisible || bPendingGroundClamp);
			SetActorEnableCollision(!bPendingGroundClamp && !bReceivedDeathMotion);
		}
		// Projectiles integrate their own arc (with gravity) — don't pin them to the floor.
		// A creature CreateObject has no contact flag. Retail uses its supplied
		// frame, not a guessed floor beneath it. Object-looking NPCs can have an
		// elevated origin; grounding those here buried custom floating crystals.
		else if (!bHavePhysicsVelocity && !bMissile && (!Creature || Position.bIsGrounded))
		{
			// Indoor: TraceGroundZ hits EnvCell physics mesh when streamed; never outdoor heightfield.
			if (ClampLocationToGround(NewLocation, &NewRotation))
			{
				bPendingGroundClamp = false;
				GroundClampRetrySeconds = 0.f;
			}
			else if (bRetryGroundClamp)
			{
				bPendingGroundClamp = true;
				GroundClampRetrySeconds = 4.f;
			}
			RemoteAnchorLocation = NewLocation;
			RemotePredictLocation = NewLocation;
		}
		// MoveTo facing is owned by travel Dir each tick — don't snap to sparse F748 yaw.
		if (bSnap || !KeepHeading)
		{
			SetActorLocationAndRotation(NewLocation,NewRotation);
		}
		else SetActorLocation(NewLocation);
	}
	// CPhysicsObj::enter_world activates a non-static body even when its initial
	// velocity is zero. Stuck is an inventory permission, not a physics flag.
	// Retail UpdateObjectInternal preserves translation for setups without
	// movement spheres (e.g. hanging signs).
	const bool bEnvironmentSpawn = bSnap && !bPositionEvent && !Position.bHasContactState && IsEnvironmentalCreature(*this);
	if ((!Creature || IsCorpse() || bEnvironmentSpawn) && !bMissile && !Position.bIsGrounded && !MovementSpheresAc.IsEmpty()
		&& (PhysicsState & ACEPhysicsState::Gravity)
		&& !(PhysicsState & ACEPhysicsState::Static) && (!IsEthereal() || IsGeneratedDrop(*this)))
		bHavePhysicsVelocity = true;
	RefreshActorTickEnabled();
}

void AACEWorldEntityActor::RestoreMotionAfterAppearance(const FACEObjectMotionState& LastPacket)
{
	if (LastPacket.MovementType >= 6 && LastPacket.MovementType <= 9)
	{
		// Physics already resolved the target and may have finished the turn.
		// The next movement step supplies the new mesh with its current footwork.
		if (Appearance && RemoteMotion.CurrentStyle) Appearance->SetPreferredStyle(RemoteMotion.CurrentStyle);
		return;
	}
	ApplyMotionState(LastPacket);
}

void AACEWorldEntityActor::ApplyMotionState(const FACEObjectMotionState& Motion)
{
	const bool bDeath = Motion.IsDeathMotion();
	const bool StartDeath = bDeath && !RemoteMotion.IsDeathMotion();
	// A late Ready/locomotion update cannot resurrect a slain creature. Players
	// can revive without a replacement object, so their next state is allowed.
	if (bReceivedDeathMotion && !bIsPlayer && !bDeath) return;
	if (bReceivedDeathMotion && bIsPlayer && !bDeath && Appearance)
		Appearance->ClearDeathMotion();
	bReceivedDeathMotion = bDeath && !IsCorpse() && !bRemoteUseNoncombatant;
	SetActorEnableCollision(!bReceivedDeathMotion && !(bIsPlayer && bPendingGroundClamp));
	// A corpse is a separate object at the final death frame. Late Ready/locomotion
	// updates must not turn it back into an idle creature.
	if (IsCorpse())
	{
		if (Appearance) { Appearance->SetHeldActionMotion(ACEMotion::Dead, ACEMotion::StanceNonCombat); }
		return;
	}
	if (StartDeath)
    {
        // StopCompletely/Dead remove the cyclic tail, not pending position frames.
        // Queue the old style's walk/run exit before the death packet changes style.
        SetRemoteLocomotion(0, 0, false, 1);
    }
    else if (!bDeath && RemoteMotion.CurrentStyle != Motion.CurrentStyle)
        RemoteWalkingMotion.Reset();
	RemoteMotion = Motion;
	if (Motion.MovementType == 6)
	{
		FVector Target;
		if (!ResolveFacingTarget(Motion.MoveToTargetGuid, Target, false))
		{
			// MovementManager::unpack_movement falls back to MoveToPosition once.
			// A body appearing later cannot replace the packet's destination.
			RemoteMotion.MovementType = 7;
			RemoteMotion.MoveToTargetGuid = 0;
		}
	}
	if (Appearance)
		Appearance->SetTurnInput(!bDeath && !bHavePhysicsVelocity && Motion.MovementType == 0 ? Motion.Turn : 0.f);
	// CMotionInterp::apply_interpreted_movement remembers my_run_rate. Ready,
	// walking, turning and death do not reset the speed used by interpolation.
	if (Motion.MovementType == 0 && uint16(Motion.ForwardCommand) == 7)
		RemoteRunRate = Motion.AnimPlayRate;
	else if (Motion.MovementType == 6 || Motion.MovementType == 7)
		RemoteRunRate = Motion.MoveToRunRate;
	RemoteMoveToPhase = ERemoteMoveToPhase::Begin;
	// Movement commands queue turning before walking. Do not briefly start a
	// walk pose (and its entry link) merely because a MoveTo packet arrived.
	if (Motion.MovementType >= 6 && Motion.MovementType <= 9)
		SetRemoteLocomotion(0, 0, false, 1);
	else
		SetRemoteLocomotion(Motion.Forward, Motion.Strafe, Motion.bRunning, Motion.AnimPlayRate);
	if (Appearance && ParentGuid == 0 && !bAttachedToParent)
	{
		if (Motion.CurrentStyle != 0)
		{
			Appearance->SetPreferredStyle(Motion.CurrentStyle);
		}
		const int32 Cmd = Motion.ForwardCommand;
		const bool bDoorCmd = (UsesOnOffMotion() || bIsHouseHook)
			&& (Cmd == ACEMotion::OnCommandU16 || Cmd == ACEMotion::OffCommandU16
				|| Cmd == static_cast<int32>(ACEMotion::On) || Cmd == static_cast<int32>(ACEMotion::Off));
		if (bDoorCmd)
		{
			Appearance->PlayDoorMotion(Cmd);
			// Open immediately walkable; close waits for Ethereal clear / Off hold.
			const bool bOpening = (Cmd == ACEMotion::OnCommandU16
				|| Cmd == static_cast<int32>(ACEMotion::On)
				|| IsEthereal());
			const bool bClosing = (Cmd == ACEMotion::OffCommandU16
				|| Cmd == static_cast<int32>(ACEMotion::Off))
				&& !IsEthereal();
			if (bOpening)
			{
				ConfigureWorldCollision(false);
			}
			else if (bClosing)
			{
				ConfigureWorldCollision(true);
			}
		}
		if (!bDoorCmd)
		{
			uint32 Action = static_cast<uint32>(Motion.ActionCommand);
			if (Action == 0 && Cmd != 0)
			{
				const uint16 Low = static_cast<uint16>(Cmd & 0xFFFF);
				const bool bLocoOrDoor = Low == 0x0003 || Low == 0x0005 || Low == 0x0006 || Low == 0x0007
					|| Low == 0x000D || Low == 0x000E || Low == 0x000F || Low == 0x0010
					|| Low == ACEMotion::OnCommandU16 || Low == ACEMotion::OffCommandU16;
				if (!bLocoOrDoor)
				{
					Action = static_cast<uint32>(Cmd);
				}
			}
			if (Action != 0 && Action <= 0xFFFFu)
			{
				Action = ACEMotion::ExpandPackedCommand(static_cast<uint16>(Action));
			}
			const bool bDying = Action == ACEMotion::Dead
				|| Cmd == ACEMotion::DeadCommandU16
				|| Cmd == static_cast<int32>(ACEMotion::Dead);
			if (Action != 0)
			{
				const bool bHoldEmote = ACEMotion::IsHeldRestCommand(Action);
				if (bDying)
				{
					// Dead is a held state only for a newly created corpse. A living
					// object's Dead update must first play the Ready -> Dead link.
					Appearance->PlayActionMotion(ACEMotion::Dead, Motion.ActionSpeed, Motion.CurrentStyle);
				}
				else if (ACEMotion::IsHeldRestCommand(Action))
				{
					// A live state change plays the transition before holding its endpoint.
					Appearance->PlayActionMotion(static_cast<int32>(Action), Motion.ActionSpeed, Motion.CurrentStyle, true);
				}
				else
				{
					Appearance->PlayActionMotion(static_cast<int32>(Action), Motion.ActionSpeed, Motion.CurrentStyle, bHoldEmote, Motion.bNewAction);
				}
				if (!bHoldEmote || Motion.bNewAction)
				{
					for (int32 I=0;I<Motion.ActionFollowups.Num();++I)
					{
						const uint32 Next = ACEMotion::NormalizeCommand(static_cast<uint32>(Motion.ActionFollowups[I]));
						const bool Hold = ACEMotion::IsHeldRestCommand(Next);
						Appearance->QueueActionMotion(Motion.ActionFollowups[I], Motion.FollowupSpeed(I), Motion.CurrentStyle, Hold);
					}
				}
			}
			else if (bDying)
			{
				Appearance->PlayActionMotion(ACEMotion::Dead, Motion.AnimPlayRate > 0.f ? Motion.AnimPlayRate : 1.f, Motion.CurrentStyle);
			}
			else if (ACEMotion::IsHeldRestCommand(static_cast<uint32>(Cmd)))
			{
				Appearance->PlayActionMotion(Cmd, Motion.AnimPlayRate, Motion.CurrentStyle, true);
			}
			else if (ACEMotion::NormalizeCommand(static_cast<uint32>(Cmd)) == ACEMotion::Ready)
			{
				Appearance->CancelHeldActionMotion();
			}
			if (bDying && ScriptComponent && !bPlayedDeathSound)
			{
				// Retail death SFX is a SoundTable Death1 hook on the fall anim. Stance
				// mismatches used to skip the Link; play the table entry here as well.
				bPlayedDeathSound = true;
				ScriptComponent->PlaySound(0x0F, 1.f);
			}
			else if (!bDying && !IsCorpse())
			{
				bPlayedDeathSound = false;
			}
			if (bDying || IsCorpse())
			{
				Appearance->SetLocomotionInput(0.f, 0.f, false, 1.f);
			}
			else
			{
				float Forward = Motion.Forward;
				float Strafe = Motion.Strafe;
				if (Motion.MovementType >= 6 && Motion.MovementType <= 9)
				{
					Forward = Strafe = 0.f;
				}
				Appearance->SetLocomotionInput(
					Forward, Strafe, Motion.bRunning, Motion.AnimPlayRate, true);
			}
		}
	}
	RemoteStickySeconds=Motion.StickyTargetGuid&&!bDeath?1.f:0.f;
	if (bDeath)
	{
		RemoteMotion.StickyTargetGuid = 0;
		RemoteMotion.bMoving = false;
		RemoteMotion.Forward = RemoteMotion.Strafe = RemoteMotion.Turn = 0.f;
		RemoteMotion.ForwardUnitsPerSecond = 0.f;
		RemoteMotion.StrafeUnitsPerSecond = 0.f;
	}
	if (const auto* GI = GetGameInstance())
	{
		if (const auto* Dat = GI->GetSubsystem<UACEDatSubsystem>())
		{
			if (StartDeath)
			{
				Dat->BuildTransitionRootTrack(MotionTableId,ACEMotion::Ready,ACEMotion::Dead,Motion.CurrentStyle,RemoteDeathRootTrack);
				RemoteDeathRootTrack.bApplyEntry = RemoteWalkingMotion.HasPending();
				RemoteDeathPlayRate = FMath::Max(0.f,Motion.ActionSpeed);
			}
			else if (!bDeath) RemoteDeathRootTrack.Reset();
			FVector Velocity;
			float TurnRate = -1.5f;
			Dat->GetMotionTurnRate(MotionTableId, Motion.CurrentStyle, TurnRate);
			RemoteTurnRateDegrees = FMath::RadiansToDegrees(TurnRate);
			RemoteWalkSpeedAc = Dat->GetMotionVelocity(MotionTableId, 0x45000005, Motion.CurrentStyle, Velocity)
				? Velocity.Size2D() : 3.1199999f;
			RemoteBackSpeedAc = Dat->GetMotionVelocity(MotionTableId, 0x45000005, Motion.CurrentStyle, Velocity)
				? Velocity.Size2D() : 1.56f;
			RemoteRunSpeedAc = Dat->GetMotionVelocity(MotionTableId, 0x44000007, Motion.CurrentStyle, Velocity)
				? Velocity.Size2D() : 4.f;
			// Interpreted motion speed multiplies the actor's DAT cycle velocity.
			// Human constants alone overshoot slow creatures and underpredict large
			// players, forcing a visible correction on every sparse position packet.
			if (Motion.MovementType == 0)
			{
				const uint16 Command = uint16(Motion.ForwardCommand);
				if (Command == 5 || Command == 6)
					RemoteMotion.ForwardUnitsPerSecond *= RemoteWalkSpeedAc / 3.1199999f;
				else if (Command == 7) RemoteMotion.ForwardUnitsPerSecond *= RemoteRunSpeedAc / 4.f;
				if (Dat->GetMotionVelocity(MotionTableId, ACEMotion::SideStepRight, Motion.CurrentStyle, Velocity))
					RemoteMotion.StrafeUnitsPerSecond *= Velocity.Size2D() / 1.25f;
			}
		}
	}

	// Capture TurnTo face direction once at packet time (do not track the live target).
	bHaveRemoteTurnFace = false;
	RemoteTurnFaceDir = FVector::ZeroVector;
	if (Motion.MovementType == 8 || Motion.MovementType == 9)
	{
		if (!bHaveRemotePredict && ParentGuid == 0)
		{
			RemotePredictLocation = GetActorLocation();
			RemotePredictRotation = GetActorQuat();
			RemoteAnchorLocation = RemotePredictLocation;
			bHaveRemotePredict = true;
		}
		float Heading = Motion.MovementType == 8 ? Motion.TurnToFallbackHeading : Motion.MoveToDesiredHeading;
		FVector TargetLocation;
		if (Motion.MovementType == 8 && ResolveFacingTarget(Motion.MoveToTargetGuid, TargetLocation, false))
		{
			FACEPosition Facing;
			Facing.SetAceFacingFromUnrealDir2D(TargetLocation - RemotePredictLocation);
			Heading = Facing.GetAceHeadingDegrees() + Motion.MoveToDesiredHeading;
		}
		RemoteTurnFaceDir = FACEPosition::UnrealDirFromAceHeadingDegrees(Heading);
		bHaveRemoteTurnFace = RemoteTurnFaceDir.Normalize();
	}
	RefreshActorTickEnabled();
}

void AACEWorldEntityActor::ApplyPhysicsVelocity(const FVector& AceVelocity, const FVector& AceOmega)
{
	// CPhysicsObj::UpdateObjectInternal translates through the setup's movement
	// spheres. Creature is also used for stationary quest objects and does not
	// exempt them from the zero-sphere rule. Stuck containers with spheres settle.
	const bool bAnchoredProp = (MovementSpheresAc.IsEmpty() || (PhysicsState & ACEPhysicsState::Static)
		|| (IsEthereal() && !IsGeneratedDrop(*this)))
		&& !bIsPlayer && !bIsSelf && (ItemType & ACEItemType::Creature) == 0
		&& (PhysicsState & ACEPhysicsState::Missile) == 0;
	AcePhysicsVelocity = bAnchoredProp || bSetupHasNoMovementSpheres ? FVector::ZeroVector : AceVelocity;
	AcePhysicsOmega = AceOmega;
	// Keep angular motion without waking an idle sphere-less object for a
	// translational velocity it cannot apply (e.g. the Apostate quest crystals).
	// set_velocity changes the vector, not the contact plane. A zero vector
	// while airborne must still receive gravity on the next physics update.
	const bool Falling = bIsPlayer && bHavePhysicsVelocity && (PhysicsState & ACEPhysicsState::Gravity);
	bHavePhysicsVelocity = Falling || !AcePhysicsVelocity.IsNearlyZero()
		|| (bSetupHasNoMovementSpheres && !AcePhysicsOmega.IsNearlyZero());
	if (AcePhysicsVelocity.Z > .01f) PendingRemoteLanding.Reset();
	// VectorUpdate describes velocity, not loss of contact. Retail retains its
	// contact plane while running down a slope; treating every horizontal vector
	// as a jump leaves the body on a shelf until gravity/the next F748 catches up.
	// Upward impulses and bodies genuinely above their support remain ballistic.
	if (!Falling && !bSetupHasNoMovementSpheres && bHavePhysicsVelocity && bClampToGround && !(PhysicsState & ACEPhysicsState::Missile)
		&& (bIsPlayer || (ItemType & ACEItemType::Creature)) && AceVelocity.Z <= .01f)
	{
		float GroundZ;
		const FVector Feet = bHaveRemotePredict ? RemotePredictLocation : GetActorLocation();
		if (TraceGroundZ(Feet, GroundZ, true) && FMath::Abs(Feet.Z-GroundZ) <= 3.f)
		{
			bHavePhysicsVelocity = false;
			AcePhysicsVelocity = FVector::ZeroVector;
		}
	}
	if (!bHaveRemotePredict && ParentGuid == 0)
	{
		RemotePredictLocation = GetActorLocation();
		RemotePredictRotation = GetActorQuat();
		RemoteAnchorLocation = RemotePredictLocation;
		bHaveRemotePredict = true;
	}
	RefreshActorTickEnabled();
}

void AACEWorldEntityActor::SetCellVisible(bool bVisible)
{
	if (bCellVisible == bVisible) return;
	bCellVisible = bVisible;
	SetActorHiddenInGame(!bVisible || (bIsPlayer && bPendingGroundClamp));
	// PView is a drawing decision, not a physics transition. A solid bridge
	// still supports feet when its origin cell leaves the camera's portal view.
	ApplyPhysicsState(PhysicsState);
}

bool AACEWorldEntityActor::IsMeshSuppressed() const
{
	return !bCellVisible || (PhysicsState & (ACEPhysicsState::NoDraw | ACEPhysicsState::Hidden | ACEPhysicsState::Cloaked)) != 0
		|| (ObjectDescriptionFlags & ACEObjectDescFlag::HiddenAdmin) != 0;
}

void AACEWorldEntityActor::ApplyPhysicsState(int32 InPhysicsState)
{
	const bool bImpactBegan = (InPhysicsState & ACEPhysicsState::NoDraw) && !(PhysicsState & ACEPhysicsState::NoDraw);
	PhysicsState = InPhysicsState;
	if (ScriptComponent) ScriptComponent->SetPhysicsHidden((PhysicsState & ACEPhysicsState::Hidden) != 0);
	const bool bNowEthereal = IsEthereal();
	// PhysicsDesc's Hidden flag suppresses the object regardless of item type.
	// It is independent of animation NoDraw and must survive deferred mesh creation.
	const bool bNoDraw = IsMeshSuppressed();
	SetActorEnableCollision(!bReceivedDeathMotion && !(bIsPlayer && bPendingGroundClamp));

	if (Appearance)
	{
		Appearance->SetAppearanceVisible(
			!bNoDraw && !IsRetailPortalEffectSetup(static_cast<uint32>(SetupId)));
	}
	if (Mesh)
	{
		Mesh->SetVisibility(!bNoDraw && !bUsingDatMesh && !bParticleOnlyAppearance);
	}

	// Door open/close animation comes only from UpdateMotion On/Off. Do not also play it
	// here on Ethereal SetState — that caused the close (and open) anim to fire twice.

	if (bIsSelf || ParentGuid != 0 || bAttachedToParent)
	{
		ConfigureWorldCollision(false);
		return;
	}
	if ((PhysicsState & ACEPhysicsState::Missile) != 0)
	{
		// The server ends flight with NoDraw + Cloaked, then plays Explode.
		// Stop the launch emitter now; keep the component available for the impact script.
		if (bImpactBegan)
		{
			ApplyPhysicsVelocity(FVector::ZeroVector, FVector::ZeroVector);
			if (ScriptComponent) ScriptComponent->StopAllEffects();
		}
		DisableAllCollision();
		if (Appearance)
		{
			Appearance->ConfigurePartCollision(false, false);
		}
		SetActorEnableCollision(false);
		return;
	}
	// Doors/chests: open = walk-through (held On or Ethereal). Closed Off = solid.
	// Prefer motion state so open doors never stay blocking if Ethereal SetState lags.
	// Retail CPhysicsObj::find_obj_collisions treats an ethereal object as
	// nonblocking regardless of its creature/player/item classification.
	bool bSolid = !(bNowEthereal || IsCorpse());
	if (UsesOnOffMotion())
	{
		const bool bOpen = (Appearance && Appearance->IsDoorHeldOpen()) || bNowEthereal;
		bSolid = !bOpen && !IsCorpse();
	}
	ConfigureWorldCollision(bSolid);
	if (Mesh && !bNoDraw)
	{
		Mesh->SetVisibility(!bUsingDatMesh && !bParticleOnlyAppearance);
	}
}
