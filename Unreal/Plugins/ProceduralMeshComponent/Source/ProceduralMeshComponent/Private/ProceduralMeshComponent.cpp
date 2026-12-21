// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

#include "ProceduralMeshComponent.h"
#include "ProceduralMeshViewFacing.h"
#include "BodySetupEnums.h"
#include "PrimitiveViewRelevance.h"
#include "PrimitiveSceneProxy.h"
#include "PrimitiveSceneInfo.h"
#include "Engine/World.h"
#include "MaterialDomain.h"
#include "MaterialShared.h"
#include "Materials/Material.h"
#include "Materials/MaterialRenderProxy.h"
#include "Engine/Engine.h"
#include "RenderUtils.h"
#include "PrimitiveDrawingUtils.h"
#include "PrimitiveUniformShaderParametersBuilder.h"
#include "PhysicsEngine/BodySetup.h"
#include "ProceduralMeshComponentPluginPrivate.h"
#include "DynamicMeshBuilder.h"
#include "PhysicsEngine/PhysicsSettings.h"
#include "SceneInterface.h"
#include "SceneView.h"
#include "StaticMeshResources.h"
#include "RayTracingInstance.h"
#include "HAL/IConsoleManager.h"
#include "Hash/xxhash.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"

static TAutoConsoleVariable<int32> GACETraceProxyRebuilds(TEXT("ace.Render.TraceProxyRebuilds"), 0,
	TEXT("Add procedural-mesh component paths to CPU traces when their render proxies are rebuilt."));

static TAutoConsoleVariable<int32> GACERigidDepthBatches(TEXT("ace.Render.RigidDepthBatches"), 1,
	TEXT("Share a depth/shadow draw across compatible opaque sections of a rigid part. Set before spawning."));

static TAutoConsoleVariable<int32> GACEReusePrimitiveBuffers(TEXT("ace.Render.ReusePrimitiveBuffers"), 1,
	TEXT("Reuse scene-owned primitive uniforms across procedural mesh sections, views and frames."), ECVF_RenderThreadSafe);

static TAutoConsoleVariable<int32> GACECachedWorldDraws(TEXT("ace.Render.CachedWorldDraws"), 1,
	TEXT("Cache terrain/room draw batches. Set before loading the scene; 0 uses the reference dynamic path."), ECVF_RenderThreadSafe);

#include UE_INLINE_GENERATED_CPP_BY_NAME(ProceduralMeshComponent)

DECLARE_CYCLE_STAT(TEXT("Create ProcMesh Proxy"), STAT_ProcMesh_CreateSceneProxy, STATGROUP_ProceduralMesh);
DECLARE_CYCLE_STAT(TEXT("Create Mesh Section"), STAT_ProcMesh_CreateMeshSection, STATGROUP_ProceduralMesh);
DECLARE_CYCLE_STAT(TEXT("UpdateSection GT"), STAT_ProcMesh_UpdateSectionGT, STATGROUP_ProceduralMesh);
DECLARE_CYCLE_STAT(TEXT("UpdateSection RT"), STAT_ProcMesh_UpdateSectionRT, STATGROUP_ProceduralMesh);
DECLARE_CYCLE_STAT(TEXT("Get ProcMesh Elements"), STAT_ProcMesh_GetMeshElements, STATGROUP_ProceduralMesh);
DECLARE_CYCLE_STAT(TEXT("Update Collision"), STAT_ProcMesh_UpdateCollision, STATGROUP_ProceduralMesh);

DEFINE_LOG_CATEGORY_STATIC(LogProceduralComponent, Log, All);

bool UProceduralMeshComponent::UpdateResidentVisibility()
{
	// Geometry/material changes still use the ordinary rebuild path. Only stable
	// resident meshes in game worlds can use UE's draw-visibility update; editor
	// visibility has separate rules and remains on the engine's default path.
	if (!bPreferCachedDraws || !GetWorld() || !GetWorld()->IsGameWorld()
		|| !SceneProxy || IsRenderStateDirty()) return false;
	const bool bDraw = IsVisible() && !bHiddenInGame && (!GetOwner() || !GetOwner()->IsHidden());
	// UPrimitiveComponent::SendRenderTransform_Concurrent consumes transform
	// dirtiness without uploading while hidden. The normal reveal rebuilds the
	// proxy; this resident path must explicitly resend its current transform and
	// bounds. Otherwise stationary parts stay at the pre-hide position until
	// their next animation change, splitting an idle character after a teleport.
	if (bDraw) MarkRenderTransformDirty();
	FPrimitiveSceneProxy* Proxy = SceneProxy;
	ENQUEUE_RENDER_COMMAND(ACEUpdateResidentVisibility)([Proxy, bDraw](FRHICommandListImmediate&)
	{
		// Newly registered proxies can still be pending insertion into the scene.
		// Set their initial flag directly; the full update requires a scene index.
		if (const FPrimitiveSceneInfo* Info = Proxy->GetPrimitiveSceneInfo(); Info && Info->IsIndexValid())
		{
			FPrimitiveSceneProxy* Proxies[] = {Proxy};
			Proxy->GetScene().UpdatePrimitivesIsDrawn_RenderThread(MakeArrayView(Proxies), bDraw);
		}
		else Proxy->SetIsDrawn_RenderThread(bDraw);
	});
	return true;
}

void UProceduralMeshComponent::OnActorVisibilityChanged()
{
	if (!UpdateResidentVisibility()) Super::OnActorVisibilityChanged();
}

void UProceduralMeshComponent::OnVisibilityChanged()
{
	if (!UpdateResidentVisibility()) Super::OnVisibilityChanged();
}

void UProceduralMeshComponent::OnHiddenInGameChanged()
{
	if (!UpdateResidentVisibility()) Super::OnHiddenInGameChanged();
}

void UProceduralMeshComponent::SetMeshDrawVisible(bool bDrawVisible)
{
	// UE's public setters use DirtyOnly even with propagation=false. Update this
	// component's flags and invoke its hooks without traversing attached scenery.
	const bool bVisibilityChanged = GetVisibleFlag() != bDrawVisible;
	const bool bHiddenChanged = bool(bHiddenInGame) == bDrawVisible;
	SetVisibleFlag(bDrawVisible);
	bHiddenInGame = !bDrawVisible;
	if (bVisibilityChanged) OnVisibilityChanged();
	if (bHiddenChanged) OnHiddenInGameChanged();
}

static TAutoConsoleVariable<int32> CVarRayTracingProceduralMesh(
	TEXT("r.RayTracing.Geometry.ProceduralMeshes"),
	1,
	TEXT("Include procedural meshes in ray tracing effects (default = 1 (procedural meshes enabled in ray tracing))"));

struct FProcSectionGeometry
{
	FStaticMeshVertexBuffers VertexBuffers;
	FDynamicMeshIndexBuffer32 IndexBuffer;
	FLocalVertexFactory VertexFactory;

	FProcSectionGeometry(ERHIFeatureLevel::Type FeatureLevel, TArray<FDynamicMeshVertex>& Vertices, const TArray<uint32>& Indices)
		: VertexFactory(FeatureLevel, "FProcMeshProxySection")
	{
		IndexBuffer.Indices = Indices;
		// InitFromDynamicVertex queues the three vertex buffers and their factory.
		VertexBuffers.InitFromDynamicVertex(&VertexFactory, Vertices, 4);
		BeginInitResource(&IndexBuffer);
	}

	~FProcSectionGeometry()
	{
		VertexFactory.ReleaseResource();
		IndexBuffer.ReleaseResource();
		VertexBuffers.ColorVertexBuffer.ReleaseResource();
		VertexBuffers.StaticMeshVertexBuffer.ReleaseResource();
		VertexBuffers.PositionVertexBuffer.ReleaseResource();
	}
};

static TSharedPtr<FProcSectionGeometry, ESPMode::ThreadSafe> GetSectionGeometry(
	ERHIFeatureLevel::Type FeatureLevel, TArray<FDynamicMeshVertex>& Vertices,
	const TArray<uint32>& Indices, bool bShare)
{
	if (!bShare) return MakeShared<FProcSectionGeometry, ESPMode::ThreadSafe>(FeatureLevel, Vertices, Indices);

	// Key on the actual GPU inputs: a part id alone misses DAT variants, UVs,
	// vertex colors and runtime geometry edits. Materials and poses stay per primitive.
	FXxHash128Builder Hash;
	const int32 VertexCount = Vertices.Num();
	Hash.Update(&FeatureLevel, sizeof(FeatureLevel));
	Hash.Update(&VertexCount, sizeof(VertexCount));
	Hash.Update(Vertices.GetData(), uint64(VertexCount) * sizeof(FDynamicMeshVertex));
	Hash.Update(Indices.GetData(), uint64(Indices.Num()) * sizeof(uint32));
	const FXxHash128 Key = Hash.Finalize();
	static FCriticalSection Mutex;
	static TMap<FXxHash128, TWeakPtr<FProcSectionGeometry, ESPMode::ThreadSafe>> Pool;
	static uint32 Insertions = 0;
	FScopeLock Lock(&Mutex);
	if (const auto* Entry = Pool.Find(Key))
		if (auto Existing = Entry->Pin()) return Existing;
	if (++Insertions % 256 == 0)
		for (auto It = Pool.CreateIterator(); It; ++It)
			if (!It.Value().IsValid()) It.RemoveCurrent();
	auto Geometry = MakeShared<FProcSectionGeometry, ESPMode::ThreadSafe>(FeatureLevel, Vertices, Indices);
	Pool.Add(Key, Geometry);
	return Geometry;
}

struct FProcMeshProxySection
{
	TSharedPtr<FProcSectionGeometry, ESPMode::ThreadSafe> Geometry;
	UMaterialInterface* Material = nullptr;
	bool bSectionVisible = true;
	int32 RenderIndexCount = 0;
	int32 FirstIndex = 0;
	int32 FirstVertex = 0;
	int32 NumVertices = 0;
	int32 PackedCount = 1;
#if RHI_RAYTRACING
	FRayTracingGeometry RayTracingGeometry;
#endif
};

/** 
 *	Struct used to send update to mesh data 
 *	Arrays may be empty, in which case no update is performed.
 */
class FProcMeshSectionUpdateData
{
public:
	/** Section to update */
	int32 TargetSection;
	/** New vertex information */
	TArray<FProcMeshVertex> NewVertexBuffer;
	int32 RenderIndexCount = 0;
	bool bUpdateUVs = true;
};

static void ConvertProcMeshToDynMeshVertex(FDynamicMeshVertex& Vert, const FProcMeshVertex& ProcVert)
{
	Vert.Position = (FVector3f)ProcVert.Position;
	Vert.Color = ProcVert.Color;
	Vert.TextureCoordinate[0] = FVector2f(ProcVert.UV0);	// LWC_TODO: Precision loss
	Vert.TextureCoordinate[1] = FVector2f(ProcVert.UV1);	// LWC_TODO: Precision loss
	Vert.TextureCoordinate[2] = FVector2f(ProcVert.UV2);	// LWC_TODO: Precision loss
	Vert.TextureCoordinate[3] = FVector2f(ProcVert.UV3);	// LWC_TODO: Precision loss
	Vert.TangentX = ProcVert.Tangent.TangentX;
	Vert.TangentZ = ProcVert.Normal;
	Vert.TangentZ.Vector.W = ProcVert.Tangent.bFlipTangentY ? -127 : 127;
}

/** Procedural mesh scene proxy */
class FProceduralMeshSceneProxy final : public FPrimitiveSceneProxy
{
public:
	SIZE_T GetTypeHash() const override
	{
		static size_t UniquePointer;
		return reinterpret_cast<size_t>(&UniquePointer);
	}

	FProceduralMeshSceneProxy(UProceduralMeshComponent* Component)
		: FPrimitiveSceneProxy(Component)
		, BodySetup(Component->GetBodySetup())
		, MaterialRelevance(Component->GetMaterialRelevance(GetScene().GetShaderPlatform()))
		, bCachedDraws(Component->bPreferCachedDraws && GACECachedWorldDraws.GetValueOnGameThread() != 0
			&& ((Component->DistanceLevels.IsEmpty() && !ProceduralMeshViewFacing::IsViewFacing(Component->ViewFacingMode))
				|| (Component->bShareRigidPartGeometry && !Component->DistanceLevels.IsEmpty()
					&& Component->DistanceLevels.Num() <= MAX_STATIC_MESH_LODS)))
		, bDisableOcclusionQueries(Component->bDisableOcclusionQueries)
		, ViewFacingMode(Component->ViewFacingMode)
		, ViewFacingSortCenter(Component->ViewFacingSortCenter)
		, DistanceLevels(Component->DistanceLevels)
		, DistanceUnitsPerMeter(Component->DistanceUnitsPerMeter)
		, bForceHighestDetail(Component->bForceHighestDetail)
	{
		TRACE_CPUPROFILER_EVENT_SCOPE(ACE_ProcMeshCreateProxy);
		const bool bTracePath = GACETraceProxyRebuilds.GetValueOnGameThread() != 0;
		TRACE_CPUPROFILER_EVENT_SCOPE_TEXT_CONDITIONAL(
			bTracePath ? *Component->GetPathName() : TEXT(""), bTracePath);
		bStaticElementsAlwaysUseProxyPrimitiveUniformBuffer = true;
		// Copy each section
		const bool bShareGeometry = Component->bShareRigidPartGeometry && Component->bPreferCachedDraws;
		const int32 NumSections = Component->ProcMeshSections.Num();
		Sections.AddZeroed(NumSections);
		// Only immutable, cached rigid geometry can share a buffer. Mutable
		// particle uploads and ray tracing both require per-section buffers.
		if (bShareGeometry && bCachedDraws && NumSections > 1 && GACERigidDepthBatches.GetValueOnGameThread()
			&& GetScene().GetShadingPath() == EShadingPath::Deferred
			&& (CastsDynamicShadow() || (!IsMovable() && ShouldUseAsOccluder()))
#if RHI_RAYTRACING
			&& !IsRayTracingEnabled()
#endif
			)
		{
			PackOpaqueSections(Component);
		}
		for (int SectionIdx = 0; SectionIdx < NumSections; SectionIdx++)
		{
			if (Sections[SectionIdx]) continue;
			FProcMeshSection& SrcSection = Component->ProcMeshSections[SectionIdx];
			if (!SrcSection.bCollisionOnly && SrcSection.ProcIndexBuffer.Num() > 0 && SrcSection.ProcVertexBuffer.Num() > 0)
			{
				FProcMeshProxySection* NewSection = new FProcMeshProxySection;

				// Copy data from vertex buffer
				const int32 NumVerts = SrcSection.ProcVertexBuffer.Num();
				NewSection->NumVertices = NumVerts;

				// Allocate verts

				TArray<FDynamicMeshVertex> Vertices;
				// The hash includes padding and unused UV channels. Only shared
				// sections need those bytes initialized.
				if (bShareGeometry) Vertices.SetNumZeroed(NumVerts);
				else Vertices.SetNumUninitialized(NumVerts);
				// Copy verts
				for (int VertIdx = 0; VertIdx < NumVerts; VertIdx++)
				{
					const FProcMeshVertex& ProcVert = SrcSection.ProcVertexBuffer[VertIdx];
					FDynamicMeshVertex& Vert = Vertices[VertIdx];
					ConvertProcMeshToDynMeshVertex(Vert, ProcVert);
				}

				NewSection->Geometry = GetSectionGeometry(GetScene().GetFeatureLevel(), Vertices,
					SrcSection.ProcIndexBuffer, bShareGeometry);

				// Grab material
				NewSection->Material = Component->GetMaterial(SectionIdx);
				if (NewSection->Material == NULL)
				{
					NewSection->Material = UMaterial::GetDefaultMaterial(MD_Surface);
				}

				// Copy visibility info
				NewSection->bSectionVisible = SrcSection.bSectionVisible;
				NewSection->RenderIndexCount = SrcSection.GetRenderIndexCount();

				// Save ref to new section
				Sections[SectionIdx] = NewSection;

#if RHI_RAYTRACING
				if (IsRayTracingEnabled() && NewSection->RenderIndexCount > 0)
				{
					ENQUEUE_RENDER_COMMAND(InitProceduralMeshRayTracingGeometry)(
						[this, DebugName = Component->GetFName(), NewSection](FRHICommandListImmediate& RHICmdList)
					{
						FRayTracingGeometryInitializer Initializer;
						Initializer.DebugName = DebugName;
						Initializer.IndexBuffer = NewSection->Geometry->IndexBuffer.IndexBufferRHI;
						Initializer.IndexBufferStride = NewSection->Geometry->IndexBuffer.IndexBufferRHI->GetStride();
						Initializer.TotalPrimitiveCount = NewSection->RenderIndexCount / 3;
						Initializer.GeometryType = RTGT_Triangles;
						Initializer.bFastBuild = true;
						Initializer.bAllowUpdate = false;

						FRayTracingGeometrySegment Segment;
						Segment.VertexBuffer = NewSection->Geometry->VertexBuffers.PositionVertexBuffer.VertexBufferRHI;
						Segment.MaxVertices = NewSection->Geometry->VertexBuffers.PositionVertexBuffer.GetNumVertices();
						Segment.NumPrimitives = Initializer.TotalPrimitiveCount;
						
						Initializer.Segments.Add(Segment);

						NewSection->RayTracingGeometry.SetInitializer(Initializer);
						NewSection->RayTracingGeometry.InitResource(RHICmdList);
					});
				}
#endif
			}
		}
	}

	virtual ~FProceduralMeshSceneProxy()
	{
		for (FProcMeshProxySection* Section : Sections)
		{
			if (Section != nullptr)
			{
#if RHI_RAYTRACING
				Section->RayTracingGeometry.ReleaseResource();
#endif

				delete Section;
			}
		}
	}

	/** Called on render thread to assign new dynamic data */
	void UpdateSection_RenderThread(FRHICommandListBase& RHICmdList, FProcMeshSectionUpdateData* SectionData)
	{
		SCOPE_CYCLE_COUNTER(STAT_ProcMesh_UpdateSectionRT);

		// Check we have data 
		if(	SectionData != nullptr) 			
		{
			// Check it references a valid section
			if (SectionData->TargetSection < Sections.Num() &&
				Sections[SectionData->TargetSection] != nullptr)
			{
				FProcMeshProxySection* Section = Sections[SectionData->TargetSection];

				// Lock vertex buffer
				const int32 NumVerts = SectionData->NewVertexBuffer.Num();
				Section->RenderIndexCount = SectionData->RenderIndexCount;
			
				// Iterate through vertex data, copying in new info
				for(int32 i=0; i<NumVerts; i++)
				{
					const FProcMeshVertex& ProcVert = SectionData->NewVertexBuffer[i];
					FDynamicMeshVertex Vertex;
					ConvertProcMeshToDynMeshVertex(Vertex, ProcVert);

					Section->Geometry->VertexBuffers.PositionVertexBuffer.VertexPosition(i) = Vertex.Position;
					Section->Geometry->VertexBuffers.StaticMeshVertexBuffer.SetVertexTangents(i, Vertex.TangentX.ToFVector3f(), Vertex.GetTangentY(), Vertex.TangentZ.ToFVector3f());
					if (SectionData->bUpdateUVs)
					{
						Section->Geometry->VertexBuffers.StaticMeshVertexBuffer.SetVertexUV(i, 0, Vertex.TextureCoordinate[0]);
						Section->Geometry->VertexBuffers.StaticMeshVertexBuffer.SetVertexUV(i, 1, Vertex.TextureCoordinate[1]);
						Section->Geometry->VertexBuffers.StaticMeshVertexBuffer.SetVertexUV(i, 2, Vertex.TextureCoordinate[2]);
						Section->Geometry->VertexBuffers.StaticMeshVertexBuffer.SetVertexUV(i, 3, Vertex.TextureCoordinate[3]);
					}
					Section->Geometry->VertexBuffers.ColorVertexBuffer.VertexColor(i) = Vertex.Color;
				}

				if (NumVerts > 0)
				{
					auto& VertexBuffer = Section->Geometry->VertexBuffers.PositionVertexBuffer;
					const uint32 Bytes = NumVerts * VertexBuffer.GetStride();
					void* VertexBufferData = RHICmdList.LockBuffer(VertexBuffer.VertexBufferRHI, 0, Bytes, RLM_WriteOnly);
					FMemory::Memcpy(VertexBufferData, VertexBuffer.GetVertexData(), Bytes);
					RHICmdList.UnlockBuffer(VertexBuffer.VertexBufferRHI);
				}

				if (NumVerts > 0)
				{
					auto& VertexBuffer = Section->Geometry->VertexBuffers.ColorVertexBuffer;
					const uint32 Bytes = NumVerts * VertexBuffer.GetStride();
					void* VertexBufferData = RHICmdList.LockBuffer(VertexBuffer.VertexBufferRHI, 0, Bytes, RLM_WriteOnly);
					FMemory::Memcpy(VertexBufferData, VertexBuffer.GetVertexData(), Bytes);
					RHICmdList.UnlockBuffer(VertexBuffer.VertexBufferRHI);
				}

				if (NumVerts > 0)
				{
					auto& VertexBuffer = Section->Geometry->VertexBuffers.StaticMeshVertexBuffer;
					const uint32 Bytes = (VertexBuffer.GetTangentSize() / VertexBuffer.GetNumVertices()) * NumVerts;
					void* VertexBufferData = RHICmdList.LockBuffer(VertexBuffer.TangentsVertexBuffer.VertexBufferRHI, 0, Bytes, RLM_WriteOnly);
					FMemory::Memcpy(VertexBufferData, VertexBuffer.GetTangentData(), Bytes);
					RHICmdList.UnlockBuffer(VertexBuffer.TangentsVertexBuffer.VertexBufferRHI);
				}

				if (NumVerts > 0 && SectionData->bUpdateUVs)
				{
					auto& VertexBuffer = Section->Geometry->VertexBuffers.StaticMeshVertexBuffer;
					void* VertexBufferData = RHICmdList.LockBuffer(VertexBuffer.TexCoordVertexBuffer.VertexBufferRHI, 0, VertexBuffer.GetTexCoordSize(), RLM_WriteOnly);
					FMemory::Memcpy(VertexBufferData, VertexBuffer.GetTexCoordData(), VertexBuffer.GetTexCoordSize());
					RHICmdList.UnlockBuffer(VertexBuffer.TexCoordVertexBuffer.VertexBufferRHI);
				}

#if RHI_RAYTRACING
				if (IsRayTracingEnabled())
				{
					Section->RayTracingGeometry.ReleaseResource();
					if (Section->RenderIndexCount > 0)
					{
						FRayTracingGeometryInitializer Initializer;
						Initializer.IndexBuffer = Section->Geometry->IndexBuffer.IndexBufferRHI;
						Initializer.IndexBufferStride = Section->Geometry->IndexBuffer.IndexBufferRHI->GetStride();
						Initializer.TotalPrimitiveCount = Section->RenderIndexCount / 3;
						Initializer.GeometryType = RTGT_Triangles;
						Initializer.bFastBuild = true;
						Initializer.bAllowUpdate = false;

						FRayTracingGeometrySegment Segment;
						Segment.VertexBuffer = Section->Geometry->VertexBuffers.PositionVertexBuffer.VertexBufferRHI;
						Segment.MaxVertices = Section->Geometry->VertexBuffers.PositionVertexBuffer.GetNumVertices();
						Segment.NumPrimitives = Initializer.TotalPrimitiveCount;

						Initializer.Segments.Add(Segment);

						Section->RayTracingGeometry.SetInitializer(Initializer);
						Section->RayTracingGeometry.InitResource(RHICmdList);
					}
				}
#endif
			}

			// Free data sent from game thread
			delete SectionData;
		}
	}

	void SetSectionVisibility_RenderThread(int32 SectionIndex, bool bNewVisibility)
	{
		check(IsInRenderingThread());

		if(	SectionIndex < Sections.Num() &&
			Sections[SectionIndex] != nullptr)
		{
			Sections[SectionIndex]->bSectionVisible = bNewVisibility;
		}
	}

	int32 SelectDistanceLevel(const FSceneView* View) const
	{
		return DistanceLevels.IsEmpty() ? INDEX_NONE : ProceduralMeshDistanceLOD::Select(DistanceLevels,
			ProceduralMeshDistanceLOD::Distance(FTransform(GetLocalToWorld()), ViewFacingSortCenter,
				View->ViewLocation, DistanceUnitsPerMeter), bForceHighestDetail);
	}

	bool IsViewFacingLevel(int32 Level) const
	{
		return !bForceHighestDetail && ProceduralMeshViewFacing::IsViewFacing(
			Level == INDEX_NONE ? ViewFacingMode : DistanceLevels[Level].DrawMode);
	}

	virtual FDesiredLODLevel GetDesiredLODLevel_RenderThread(const FSceneView* View) const override
	{
		if (bCachedDraws && !DistanceLevels.IsEmpty())
			return FDesiredLODLevel::CreateFixed(SelectDistanceLevel(View));
		return FPrimitiveSceneProxy::GetDesiredLODLevel_RenderThread(View);
	}

	// Keep material slots, triangle order, and individual LODs intact. Back
	// adjacent opaque slots with one buffer so depth can span them without
	// storing or uploading a second copy of the mesh.
	void PackOpaqueSections(UProceduralMeshComponent* Component)
	{
		auto Eligible = [&](int32 Index)
		{
			const auto& S = Component->ProcMeshSections[Index];
			if (!S.bSectionVisible || S.bCollisionOnly || S.ProcVertexBuffer.IsEmpty()
				|| S.ProcIndexBuffer.IsEmpty() || S.GetRenderIndexCount() != S.ProcIndexBuffer.Num()) return false;
			const auto* Mat = Component->GetMaterial(Index);
			return Mat && Mat->GetBlendMode() == BLEND_Opaque && !Mat->IsTwoSided();
		};
		for (int32 First = 0; First < Sections.Num(); )
		{
			if (!Eligible(First)) { ++First; continue; }
			const int32 Level = DistanceLevels.IndexOfByPredicate([First](const FProcMeshDistanceLevel& L)
				{ return ProceduralMeshDistanceLOD::ContainsSection(L, First); });
			if (IsViewFacingLevel(Level) || (Level == INDEX_NONE && !DistanceLevels.IsEmpty()))
			{ ++First; continue; }
			int32 End = First + 1;
			while (End < Sections.Num() && (Level == INDEX_NONE || ProceduralMeshDistanceLOD::ContainsSection(DistanceLevels[Level], End))
				&& Eligible(End)) ++End;
			if (End == First + 1) { First = End; continue; }

			TArray<FDynamicMeshVertex> Vertices;
			TArray<uint32> Indices;
			int32 TotalVertices = 0, TotalIndices = 0;
			for (int32 I = First; I < End; ++I)
			{
				TotalVertices += Component->ProcMeshSections[I].ProcVertexBuffer.Num();
				TotalIndices += Component->ProcMeshSections[I].ProcIndexBuffer.Num();
			}
			Vertices.Reserve(TotalVertices);
			Indices.Reserve(TotalIndices);
			for (int32 I = First; I < End; ++I)
			{
				const auto& S = Component->ProcMeshSections[I];
				auto* Part = Sections[I] = new FProcMeshProxySection;
				Part->Material = Component->GetMaterial(I);
				Part->NumVertices = S.ProcVertexBuffer.Num();
				Part->FirstVertex = Vertices.AddZeroed(Part->NumVertices);
				Part->FirstIndex = Indices.Num();
				Part->RenderIndexCount = S.GetRenderIndexCount();
				for (int32 V = 0; V < Part->NumVertices; ++V)
					ConvertProcMeshToDynMeshVertex(Vertices[Part->FirstVertex + V], S.ProcVertexBuffer[V]);
				for (uint32 V : S.ProcIndexBuffer) Indices.Add(Part->FirstVertex + V);
			}
			auto Geometry = GetSectionGeometry(GetScene().GetFeatureLevel(), Vertices, Indices, true);
			for (int32 I = First; I < End; ++I) Sections[I]->Geometry = Geometry;
			Sections[First]->PackedCount = End - First;
			First = End;
		}
	}

	bool CanShareDepth(int32 First, int32 Count) const
	{
		for (int32 I = First; I < First + Count; ++I)
		{
			const auto* Part = Sections[I];
			const FMaterial* Mat = Part->Material->GetRenderProxy()->GetMaterialNoFallback(GetScene().GetFeatureLevel());
			if (!Part->bSectionVisible || !Mat || !Mat->GetRenderingThreadShaderMap()
				|| Mat->GetMaterialDomain() != MD_Surface || Mat->GetBlendMode() != BLEND_Opaque
				|| Mat->IsTwoSided() || Mat->IsThinSurface() || Mat->IsSky() || Mat->IsDitheredLODTransition()
				|| Mat->GetShadingModels().HasShadingModel(MSM_SingleLayerWater)
				|| !Mat->WritesEveryPixel() || !Mat->WritesEveryPixel(true)
				|| Mat->MaterialUsesPixelDepthOffset_RenderThread() || Mat->MaterialModifiesMeshPosition_RenderThread())
				return false;
		}
		return true;
	}

	virtual void DrawStaticElements(FStaticPrimitiveDrawInterface* PDI) override
	{
		if (!bCachedDraws) return;
		// As in FStaticMeshSceneProxy, keep movable depth on the color
		// sections. UE skips their prepass when velocity already writes depth.
		const bool bSharePrepass = !IsMovable() && ShouldUseAsOccluder();
		int32 DepthEnd = 0;
		PDI->ReserveMemoryForMeshes(Sections.Num());
		for (int32 Index = 0; Index < Sections.Num(); ++Index)
		{
			const FProcMeshProxySection* Section = Sections[Index];
			if (!Section || !Section->bSectionVisible || Section->RenderIndexCount == 0) continue;
			const int32 Level = DistanceLevels.IndexOfByPredicate([Index](const FProcMeshDistanceLevel& L)
				{ return ProceduralMeshDistanceLOD::ContainsSection(L, Index); });
			if (IsViewFacingLevel(Level) || (bForceHighestDetail && Level > 0)) continue;
			FMeshBatch Mesh;
			Mesh.VertexFactory = &Section->Geometry->VertexFactory;
			Mesh.MaterialRenderProxy = Section->Material->GetRenderProxy();
			Mesh.ReverseCulling = IsLocalToWorldDeterminantNegative();
			Mesh.Type = PT_TriangleList;
			Mesh.DepthPriorityGroup = SDPG_World;
			Mesh.bCanApplyViewModeOverrides = false;
			Mesh.CastShadow = CastsDynamicShadow();
			Mesh.SegmentIndex = Index;
			Mesh.MeshIdInPrimitive = Index;
			Mesh.LODIndex = FMath::Max(0, Level);
			auto& Element = Mesh.Elements[0];
			Element.IndexBuffer = &Section->Geometry->IndexBuffer;
			Element.PrimitiveUniformBuffer = GetUniformBuffer();
			Element.FirstIndex = Section->FirstIndex;
			Element.NumPrimitives = Section->RenderIndexCount / 3;
			Element.MinVertexIndex = Section->FirstVertex;
			Element.MaxVertexIndex = Section->FirstVertex + Section->NumVertices - 1;
			if (Section->PackedCount > 1 && CanShareDepth(Index, Section->PackedCount))
			{
				DepthEnd = Index + Section->PackedCount;
				FMeshBatch Depth = Mesh;
				Depth.MeshIdInPrimitive = Sections.Num() + Index;
				Depth.bUseForMaterial = false;
				Depth.bUseForDepthPass = bSharePrepass;
				Depth.bUseAsOccluder = bSharePrepass;
				const auto* Last = Sections[DepthEnd - 1];
				Depth.Elements[0].NumPrimitives = (Last->FirstIndex + Last->RenderIndexCount) / 3;
				Depth.Elements[0].MaxVertexIndex = Section->Geometry->VertexBuffers.PositionVertexBuffer.GetNumVertices() - 1;
				PDI->DrawMesh(Depth, 1.f);
			}
			if (Index < DepthEnd)
			{
				Mesh.CastShadow = false;
				if (bSharePrepass)
				{
					Mesh.bUseForDepthPass = false;
					Mesh.bUseAsOccluder = false;
				}
			}
			PDI->DrawMesh(Mesh, 1.f);
		}
	}

	virtual void GetDynamicMeshElements(const TArray<const FSceneView*>& Views, const FSceneViewFamily& ViewFamily, uint32 VisibilityMap, FMeshElementCollector& Collector) const override
	{
		SCOPE_CYCLE_COUNTER(STAT_ProcMesh_GetMeshElements);
		TRACE_CPUPROFILER_EVENT_SCOPE(ACE_ProcMeshGather);


		// Set up wireframe material (if needed)
		const bool bWireframe = AllowDebugViewmodes() && ViewFamily.EngineShowFlags.Wireframe;

		FColoredMaterialRenderProxy* WireframeMaterialInstance = NULL;
		if (bWireframe)
		{
			WireframeMaterialInstance = new FColoredMaterialRenderProxy(
				GEngine->WireframeMaterial ? GEngine->WireframeMaterial->GetRenderProxy() : NULL,
				FLinearColor(0, 0.5f, 1.f)
				);

			Collector.RegisterOneFrameMaterialProxy(WireframeMaterialInstance);
		}

		TArray<int32, TInlineAllocator<4>> ViewLevels;
		for (const FSceneView* View : Views)
			ViewLevels.Add(SelectDistanceLevel(View));
		// Each view chooses from immutable buffers; camera motion never rebuilds
		// the body or resets animation/material hooks on the game thread.
		for (int32 SectionIndex = 0; SectionIndex < Sections.Num(); ++SectionIndex)
		{
			const FProcMeshProxySection* Section = Sections[SectionIndex];
			if (Section != nullptr && Section->bSectionVisible && Section->RenderIndexCount > 0)
			{
				FMaterialRenderProxy* MaterialProxy = bWireframe ? WireframeMaterialInstance : Section->Material->GetRenderProxy();

				// For each view..
				for (int32 ViewIndex = 0; ViewIndex < Views.Num(); ViewIndex++)
				{
					if (VisibilityMap & (1 << ViewIndex))
					{
						const FSceneView* View = Views[ViewIndex];
						const int32 Level = ViewLevels[ViewIndex];
						if (bCachedDraws && !bWireframe && !IsViewFacingLevel(Level)) continue;
						if (Level != INDEX_NONE && !ProceduralMeshDistanceLOD::ContainsSection(DistanceLevels[Level], SectionIndex)) continue;
						const uint32 DrawMode = bForceHighestDetail ? 1 : Level != INDEX_NONE ? DistanceLevels[Level].DrawMode : ViewFacingMode;
						// Draw the mesh.
						FMeshBatch& Mesh = Collector.AllocateMesh();
						FMeshBatchElement& BatchElement = Mesh.Elements[0];
						BatchElement.IndexBuffer = &Section->Geometry->IndexBuffer;
						Mesh.bWireframe = bWireframe;
						Mesh.VertexFactory = &Section->Geometry->VertexFactory;
						Mesh.MaterialRenderProxy = MaterialProxy;

						if (ProceduralMeshViewFacing::IsViewFacing(DrawMode))
						{
							const FTransform Draw = ProceduralMeshViewFacing::DrawTransform(
								FTransform(GetLocalToWorld()), ViewFacingSortCenter, DrawMode, View->ViewLocation);
							auto& Uniform = Collector.AllocateOneFrameResource<FDynamicPrimitiveUniformBuffer>();
							FPrimitiveUniformShaderParametersBuilder Builder;
							BuildUniformShaderParameters(Builder);
							Builder.LocalToWorld(Draw.ToMatrixWithScale()).PreviousLocalToWorld(Draw.ToMatrixWithScale());
							Uniform.Set(Collector.GetRHICommandList(), Builder);
							BatchElement.PrimitiveUniformBufferResource = &Uniform.UniformBuffer;
						}
						else if (GACEReusePrimitiveBuffers.GetValueOnRenderThread() && GetUniformBuffer())
						{
							// FPrimitiveSceneProxy updates this on transform/material changes.
							// Allocating it per section and per eye needlessly churns Vulkan
							// buffers for every visible AC body part and room each frame.
							BatchElement.PrimitiveUniformBuffer = GetUniformBuffer();
						}
						else
						{
							FDynamicPrimitiveUniformBuffer& DynamicPrimitiveUniformBuffer = Collector.AllocateOneFrameResource<FDynamicPrimitiveUniformBuffer>();
							FPrimitiveUniformShaderParametersBuilder Builder;
							BuildUniformShaderParameters(Builder);
							DynamicPrimitiveUniformBuffer.Set(Collector.GetRHICommandList(), Builder);
							BatchElement.PrimitiveUniformBufferResource = &DynamicPrimitiveUniformBuffer.UniformBuffer;
						}

						BatchElement.FirstIndex = Section->FirstIndex;
						BatchElement.NumPrimitives = Section->RenderIndexCount / 3;
						BatchElement.MinVertexIndex = Section->FirstVertex;
						BatchElement.MaxVertexIndex = Section->FirstVertex + Section->NumVertices - 1;
						Mesh.ReverseCulling = IsLocalToWorldDeterminantNegative();
						Mesh.Type = PT_TriangleList;
						Mesh.DepthPriorityGroup = SDPG_World;
						Mesh.bCanApplyViewModeOverrides = false;
						Collector.AddMesh(ViewIndex, Mesh);
					}
				}
			}
		}

		// Draw bounds
#if !(UE_BUILD_SHIPPING || UE_BUILD_TEST)
		for (int32 ViewIndex = 0; ViewIndex < Views.Num(); ViewIndex++)
		{
			if (VisibilityMap & (1 << ViewIndex))
			{	 
				// Draw simple collision as wireframe if 'show collision', and collision is enabled, and we are not using the complex as the simple
				if (ViewFamily.EngineShowFlags.Collision && IsCollisionEnabled() && BodySetup->GetCollisionTraceFlag() != ECollisionTraceFlag::CTF_UseComplexAsSimple)
				{
					FTransform GeomTransform(GetLocalToWorld());
					BodySetup->AggGeom.GetAggGeom(GeomTransform, GetSelectionColor(FColor(157, 149, 223, 255), IsSelected(), IsHovered()).ToFColor(true), NULL, false, false, AlwaysHasVelocity(), ViewIndex, Collector);
				}

				// Render bounds
				RenderBounds(Collector.GetPDI(ViewIndex), ViewFamily.EngineShowFlags, GetBounds(), IsSelected());
			}
		}
#endif
	}

	virtual FPrimitiveViewRelevance GetViewRelevance(const FSceneView* View) const
	{
		FPrimitiveViewRelevance Result;
		Result.bDrawRelevance = IsShown(View);
		Result.bShadowRelevance = IsShadowCast(View);
		const bool bDebugDraw = AllowDebugViewmodes() && View->Family->EngineShowFlags.Wireframe;
		const bool bStaticView = bCachedDraws && !bDebugDraw && !IsViewFacingLevel(SelectDistanceLevel(View));
		Result.bDynamicRelevance = !bStaticView;
		Result.bStaticRelevance = bStaticView;
		Result.bRenderInMainPass = ShouldRenderInMainPass();
		Result.bUsesLightingChannels = GetLightingChannelMask() != GetDefaultLightingChannelMask();
		Result.bRenderCustomDepth = ShouldRenderCustomDepth();
		Result.bTranslucentSelfShadow = bCastVolumetricTranslucentShadow;
		MaterialRelevance.SetPrimitiveViewRelevance(Result);
		Result.bVelocityRelevance = DrawsVelocity() && Result.bOpaque && Result.bRenderInMainPass;
		return Result;
	}

	virtual bool CanBeOccluded() const override
	{
		return !bDisableOcclusionQueries && !MaterialRelevance.bDisableDepthTest;
	}

	virtual uint32 GetMemoryFootprint(void) const
	{
		return(sizeof(*this) + GetAllocatedSize());
	}

	uint32 GetAllocatedSize(void) const
	{
		return(FPrimitiveSceneProxy::GetAllocatedSize());
	}


#if RHI_RAYTRACING
	virtual bool IsRayTracingRelevant() const override { return true; }

	virtual bool HasRayTracingRepresentation() const override { return true; }

	virtual void GetDynamicRayTracingInstances(FRayTracingInstanceCollector& Collector) override final
	{
		if (!CVarRayTracingProceduralMesh.GetValueOnRenderThread())
		{
			return;
		}

		TConstArrayView<const FSceneView*> Views = Collector.GetViews();
		const uint32 VisibilityMap = Collector.GetVisibilityMap();

		// RT geometry will be generated based on first active view and then reused for all other views
		// TODO: Expose a way for developers to control whether to reuse RT geometry or create one per-view
		const int32 FirstActiveViewIndex = FMath::CountTrailingZeros(VisibilityMap);
		checkf(Views.IsValidIndex(FirstActiveViewIndex), TEXT("There should be at least one active view when calling GetDynamicRayTracingInstances(...)."));

		const FSceneView* FirstActiveView = Views[FirstActiveViewIndex];
		const int32 Level = DistanceLevels.IsEmpty() ? INDEX_NONE : ProceduralMeshDistanceLOD::Select(DistanceLevels,
			ProceduralMeshDistanceLOD::Distance(FTransform(GetLocalToWorld()), ViewFacingSortCenter,
				FirstActiveView->ViewLocation, DistanceUnitsPerMeter), bForceHighestDetail);
		const uint32 DrawMode = bForceHighestDetail ? 1 : Level != INDEX_NONE ? DistanceLevels[Level].DrawMode : ViewFacingMode;
		const FTransform Draw = ProceduralMeshViewFacing::IsViewFacing(DrawMode)
			? ProceduralMeshViewFacing::DrawTransform(FTransform(GetLocalToWorld()), ViewFacingSortCenter, DrawMode, FirstActiveView->ViewLocation)
			: FTransform(GetLocalToWorld());

		for (int32 SegmentIndex = 0; SegmentIndex < Sections.Num(); ++SegmentIndex)
		{
			if (Level != INDEX_NONE && !ProceduralMeshDistanceLOD::ContainsSection(DistanceLevels[Level], SegmentIndex)) continue;
			const FProcMeshProxySection* Section = Sections[SegmentIndex];
			if (Section != nullptr && Section->bSectionVisible && Section->RenderIndexCount > 0)
			{
				FMaterialRenderProxy* MaterialProxy = Section->Material->GetRenderProxy();
				
				if (Section->RayTracingGeometry.IsValid())
				{
					check(Section->RayTracingGeometry.GetInitializer().IndexBuffer.IsValid());

					FRayTracingInstance RayTracingInstance;
					RayTracingInstance.Geometry = &Section->RayTracingGeometry;
					RayTracingInstance.InstanceTransforms.Add(Draw.ToMatrixWithScale());

					uint32 SectionIdx = 0;
					FMeshBatch MeshBatch;

					MeshBatch.VertexFactory = &Section->Geometry->VertexFactory;
					MeshBatch.SegmentIndex = 0;
					MeshBatch.MaterialRenderProxy = Section->Material->GetRenderProxy();
					MeshBatch.ReverseCulling = IsLocalToWorldDeterminantNegative();
					MeshBatch.Type = PT_TriangleList;
					MeshBatch.DepthPriorityGroup = SDPG_World;
					MeshBatch.bCanApplyViewModeOverrides = false;
					MeshBatch.CastRayTracedShadow = IsShadowCast(FirstActiveView);

					FMeshBatchElement& BatchElement = MeshBatch.Elements[0];
					BatchElement.IndexBuffer = &Section->Geometry->IndexBuffer;

					FDynamicPrimitiveUniformBuffer& DynamicPrimitiveUniformBuffer = Collector.AllocateOneFrameResource<FDynamicPrimitiveUniformBuffer>();
					FPrimitiveUniformShaderParametersBuilder Builder;
					BuildUniformShaderParameters(Builder);
					Builder.LocalToWorld(Draw.ToMatrixWithScale()).PreviousLocalToWorld(Draw.ToMatrixWithScale());
					DynamicPrimitiveUniformBuffer.Set(Collector.GetRHICommandList(), Builder);

					BatchElement.PrimitiveUniformBufferResource = &DynamicPrimitiveUniformBuffer.UniformBuffer;

					BatchElement.FirstIndex = 0;
					BatchElement.NumPrimitives = Section->RenderIndexCount / 3;
					BatchElement.MinVertexIndex = 0;
					BatchElement.MaxVertexIndex = Section->Geometry->VertexBuffers.PositionVertexBuffer.GetNumVertices() - 1;

					RayTracingInstance.Materials.Add(MeshBatch);
					
					for (int32 ViewIndex = 0; ViewIndex < Views.Num(); ViewIndex++)
					{
						if ((VisibilityMap & (1 << ViewIndex)) == 0)
						{
							continue;
						}

						Collector.AddRayTracingInstance(ViewIndex, RayTracingInstance);
					}
				}
			}
		}
	}
	
#endif

private:
	/** Array of sections */
	TArray<FProcMeshProxySection*> Sections;

	UBodySetup* BodySetup;

	FMaterialRelevance MaterialRelevance;
	bool bCachedDraws;
	bool bDisableOcclusionQueries;
	uint32 ViewFacingMode;
	FVector ViewFacingSortCenter;
	TArray<FProcMeshDistanceLevel> DistanceLevels;
	float DistanceUnitsPerMeter;
	bool bForceHighestDetail;
};

//////////////////////////////////////////////////////////////////////////


UProceduralMeshComponent::UProceduralMeshComponent(const FObjectInitializer& ObjectInitializer)
: Super(ObjectInitializer)
{
	bUseComplexAsSimpleCollision = true;
}

void UProceduralMeshComponent::PostLoad()
{
	Super::PostLoad();

	if (ProcMeshBodySetup && IsTemplate())
	{
		ProcMeshBodySetup->SetFlags(RF_Public | RF_ArchetypeObject);
	}
}

void UProceduralMeshComponent::CreateMeshSection_LinearColor(int32 SectionIndex, const TArray<FVector>& Vertices, const TArray<int32>& Triangles, const TArray<FVector>& Normals, const TArray<FVector2D>& UV0, const TArray<FVector2D>& UV1, const TArray<FVector2D>& UV2, const TArray<FVector2D>& UV3, const TArray<FLinearColor>& VertexColors, const TArray<FProcMeshTangent>& Tangents, bool bCreateCollision, bool bSRGBConversion)
{
	// Convert FLinearColors to FColors
	TArray<FColor> Colors;
	if (VertexColors.Num() > 0)
	{
		Colors.SetNum(VertexColors.Num());

		for (int32 ColorIdx = 0; ColorIdx < VertexColors.Num(); ColorIdx++)
		{
			Colors[ColorIdx] = VertexColors[ColorIdx].ToFColor(bSRGBConversion);
		}
	}

	CreateMeshSection(SectionIndex, Vertices, Triangles, Normals, UV0, UV1, UV2, UV3, Colors, Tangents, bCreateCollision);
}

void UProceduralMeshComponent::CreateMeshSection(int32 SectionIndex, const TArray<FVector>& Vertices, const TArray<int32>& Triangles, const TArray<FVector>& Normals, const TArray<FVector2D>& UV0, const TArray<FVector2D>& UV1, const TArray<FVector2D>& UV2, const TArray<FVector2D>& UV3, const TArray<FColor>& VertexColors, const TArray<FProcMeshTangent>& Tangents, bool bCreateCollision)
{
	SCOPE_CYCLE_COUNTER(STAT_ProcMesh_CreateMeshSection);

	// Ensure sections array is long enough
	if (SectionIndex >= ProcMeshSections.Num())
	{
		ProcMeshSections.SetNum(SectionIndex + 1, EAllowShrinking::No);
	}

	// Reset this section (in case it already existed)
	FProcMeshSection& NewSection = ProcMeshSections[SectionIndex];
	const bool bHadCollision = NewSection.bEnableCollision;
	NewSection.Reset();

	// Copy data to vertex buffer
	const int32 NumVerts = Vertices.Num();
	NewSection.ProcVertexBuffer.Reset();
	NewSection.ProcVertexBuffer.AddUninitialized(NumVerts);
	for (int32 VertIdx = 0; VertIdx < NumVerts; VertIdx++)
	{
		FProcMeshVertex& Vertex = NewSection.ProcVertexBuffer[VertIdx];

		Vertex.Position = Vertices[VertIdx];
		Vertex.Normal = (Normals.Num() == NumVerts) ? Normals[VertIdx] : FVector(0.f, 0.f, 1.f);
		Vertex.UV0 = (UV0.Num() == NumVerts) ? UV0[VertIdx] : FVector2D(0.f, 0.f);
		Vertex.UV1 = (UV1.Num() == NumVerts) ? UV1[VertIdx] : FVector2D(0.f, 0.f);
		Vertex.UV2 = (UV2.Num() == NumVerts) ? UV2[VertIdx] : FVector2D(0.f, 0.f);
		Vertex.UV3 = (UV3.Num() == NumVerts) ? UV3[VertIdx] : FVector2D(0.f, 0.f);
		Vertex.Color = (VertexColors.Num() == NumVerts) ? VertexColors[VertIdx] : FColor(255, 255, 255);
		Vertex.Tangent = (Tangents.Num() == NumVerts) ? Tangents[VertIdx] : FProcMeshTangent();

		// Update bounding box
		NewSection.SectionLocalBox += Vertex.Position;
	}

	// Get triangle indices, clamping to vertex range
	const int32 MaxIndex = NumVerts - 1;
	const auto GetTriIndices = [&Triangles, MaxIndex](int32 Idx)
	{
		return TTuple<int32, int32, int32>(FMath::Min(Triangles[Idx    ], MaxIndex),
										   FMath::Min(Triangles[Idx + 1], MaxIndex),
			                               FMath::Min(Triangles[Idx + 2], MaxIndex));
	};

	const int32 NumTriIndices = (Triangles.Num() / 3) * 3; // Ensure number of triangle indices is multiple of three

	// Detect degenerate triangles, i.e. non-unique vertex indices within the same triangle
	int32 NumDegenerateTriangles = 0;
	for (int32 IndexIdx = 0; IndexIdx < NumTriIndices; IndexIdx += 3)
	{
		int32 a, b, c;
		Tie(a, b, c) = GetTriIndices(IndexIdx);
		NumDegenerateTriangles += a == b || a == c || b == c; //-V614
	}
	if (NumDegenerateTriangles > 0)
	{
		UE_LOGF(LogProceduralComponent, Warning, "Detected %d degenerate triangle%ls with non-unique vertex indices for created mesh section in '%ls'; degenerate triangles will be dropped.",
			   NumDegenerateTriangles, NumDegenerateTriangles > 1 ? TEXT("s") : TEXT(""), *GetFullName());
	}

	// Copy index buffer for non-degenerate triangles
	NewSection.ProcIndexBuffer.Reset();
	NewSection.ProcIndexBuffer.AddUninitialized(NumTriIndices - NumDegenerateTriangles * 3);
	int32 CopyIndexIdx = 0;
	for (int32 IndexIdx = 0; IndexIdx < NumTriIndices; IndexIdx += 3)
	{
		int32 a, b, c;
		Tie(a, b, c) = GetTriIndices(IndexIdx);

		if (a != b && a != c && b != c) //-V614
		{
			NewSection.ProcIndexBuffer[CopyIndexIdx++] = a;
			NewSection.ProcIndexBuffer[CopyIndexIdx++] = b;
			NewSection.ProcIndexBuffer[CopyIndexIdx++] = c;
		}
		else
		{
			--NumDegenerateTriangles;
		}
	}
	check(NumDegenerateTriangles == 0);
	check(CopyIndexIdx == NewSection.ProcIndexBuffer.Num());

	NewSection.bEnableCollision = bCreateCollision;

	SectionChanged(true, bHadCollision || bCreateCollision);
}

void UProceduralMeshComponent::UpdateMeshSection_LinearColor(int32 SectionIndex, const TArray<FVector>& Vertices, const TArray<FVector>& Normals, const TArray<FVector2D>& UV0, const TArray<FVector2D>& UV1, const TArray<FVector2D>& UV2, const TArray<FVector2D>& UV3, const TArray<FLinearColor>& VertexColors, const TArray<FProcMeshTangent>& Tangents, bool bSRGBConversion)
{
	// Convert FLinearColors to FColors
	TArray<FColor> Colors;
	if (VertexColors.Num() > 0)
	{
		Colors.SetNum(VertexColors.Num());

		for (int32 ColorIdx = 0; ColorIdx < VertexColors.Num(); ColorIdx++)
		{
			Colors[ColorIdx] = VertexColors[ColorIdx].ToFColor(bSRGBConversion);
		}
	}

	UpdateMeshSection(SectionIndex, Vertices, Normals, UV0, UV1, UV2, UV3, Colors, Tangents);
}

void UProceduralMeshComponent::UpdateMeshSection(int32 SectionIndex, const TArray<FVector>& Vertices, const TArray<FVector>& Normals, const TArray<FVector2D>& UV0, const TArray<FVector2D>& UV1, const TArray<FVector2D>& UV2, const TArray<FVector2D>& UV3, const TArray<FColor>& VertexColors, const TArray<FProcMeshTangent>& Tangents)
{
	SCOPE_CYCLE_COUNTER(STAT_ProcMesh_UpdateSectionGT);

	if(SectionIndex < ProcMeshSections.Num())
	{
		FProcMeshSection& Section = ProcMeshSections[SectionIndex];
		const int32 NumVerts = Vertices.Num();
		const int32 PreviousNumVerts = Section.ProcVertexBuffer.Num();

		// See if positions are changing
		const bool bSameVertexCount = PreviousNumVerts == NumVerts;

		// Update bounds, if we are getting new position data
		if (bSameVertexCount)
		{
			Section.RenderIndexCount = INDEX_NONE;
			Section.SectionLocalBox = Vertices.Num() ? FBox(Vertices) : FBox(EForceInit::ForceInit);

			// Iterate through vertex data, copying in new info
			for (int32 VertIdx = 0; VertIdx < NumVerts; VertIdx++)
			{
				FProcMeshVertex& ModifyVert = Section.ProcVertexBuffer[VertIdx];

				// Position data
				if (Vertices.Num() == NumVerts)
				{
					ModifyVert.Position = Vertices[VertIdx];
				}

				// Normal data
				if (Normals.Num() == NumVerts)
				{
					ModifyVert.Normal = Normals[VertIdx];
				}

				// Tangent data
				if (Tangents.Num() == NumVerts)
				{
					ModifyVert.Tangent = Tangents[VertIdx];
				}

				// UV0 data
				if (UV0.Num() == NumVerts)
				{
					ModifyVert.UV0 = UV0[VertIdx];
				}
				// UV1 data
				if (UV1.Num() == NumVerts)
				{
					ModifyVert.UV1 = UV1[VertIdx];
				}
				// UV2 data
				if (UV2.Num() == NumVerts)
				{
					ModifyVert.UV2 = UV2[VertIdx];
				}
				// UV3 data
				if (UV3.Num() == NumVerts)
				{
					ModifyVert.UV3 = UV3[VertIdx];
				}

				// Color data
				if (VertexColors.Num() == NumVerts)
				{
					ModifyVert.Color = VertexColors[VertIdx];
				}
			}

			// If we have collision enabled on this section, update that too
			if (Section.bEnableCollision)
			{
				TArray<FVector> CollisionPositions;

				// We have one collision mesh for all sections, so need to build array of _all_ positions
				for (const FProcMeshSection& CollisionSection : ProcMeshSections)
				{
					// If section has collision, copy it
					if (CollisionSection.bEnableCollision)
					{
						for (int32 VertIdx = 0; VertIdx < CollisionSection.ProcVertexBuffer.Num(); VertIdx++)
						{
							CollisionPositions.Add(CollisionSection.ProcVertexBuffer[VertIdx].Position);
						}
					}
				}

				// Pass new positions to trimesh
				BodyInstance.UpdateTriMeshVertices(CollisionPositions);
			}

			if (bPreferCachedDraws) MarkRenderStateDirty();
			// If we have a valid proxy and it is not pending recreation
			if (SceneProxy && !IsRenderStateDirty())
			{
				// Create data to update section
				FProcMeshSectionUpdateData* SectionData = new FProcMeshSectionUpdateData;
				SectionData->TargetSection = SectionIndex;
				SectionData->NewVertexBuffer = Section.ProcVertexBuffer;
				SectionData->RenderIndexCount = Section.GetRenderIndexCount();

				// Enqueue command to send to render thread
				FProceduralMeshSceneProxy* ProcMeshSceneProxy = (FProceduralMeshSceneProxy*)SceneProxy;
				ENQUEUE_RENDER_COMMAND(FProcMeshSectionUpdate)
				([ProcMeshSceneProxy, SectionData](FRHICommandListImmediate& RHICmdList) { ProcMeshSceneProxy->UpdateSection_RenderThread(RHICmdList, SectionData); });
			}

			UpdateLocalBounds();		 // Update overall bounds
			MarkRenderTransformDirty();  // Need to send new bounds to render thread
		}
		else
		{
			UE_LOGF(LogProceduralComponent, Error, "Trying to update a procedural mesh component section with a different number of vertices [Previous: %i, New: %i] (clear and recreate mesh section instead)", PreviousNumVerts, NumVerts);
		}
	}
}

bool UProceduralMeshComponent::UpdateMeshSectionActivePrefix(int32 SectionIndex,
	TConstArrayView<FVector> Vertices, TConstArrayView<FVector> Normals,
	TConstArrayView<FColor> Colors, int32 ActiveIndexCount, const FBox* PreparedBounds)
{
	SCOPE_CYCLE_COUNTER(STAT_ProcMesh_UpdateSectionGT);
	if (!ProcMeshSections.IsValidIndex(SectionIndex)) return false;
	FProcMeshSection& Section = ProcMeshSections[SectionIndex];
	const int32 Count = Vertices.Num();
	if (Section.bEnableCollision || Count > Section.ProcVertexBuffer.Num()
		|| Normals.Num() != Count || Colors.Num() != Count || ActiveIndexCount < 0
		|| ActiveIndexCount > Section.ProcIndexBuffer.Num() || ActiveIndexCount % 3 != 0
		|| (ActiveIndexCount > 0 && Count == 0)) return false;
#if DO_GUARD_SLOW
	for (int32 I = 0; I < ActiveIndexCount; ++I) checkSlow(Section.ProcIndexBuffer[I] < uint32(Count));
#endif
	Section.RenderIndexCount = ActiveIndexCount;
	if (bPreferCachedDraws) MarkRenderStateDirty();
	Section.SectionLocalBox = PreparedBounds ? *PreparedBounds : FBox(ForceInit);
	for (int32 I = 0; I < Count; ++I)
	{
		auto& Vertex = Section.ProcVertexBuffer[I];
		Vertex.Position = Vertices[I]; Vertex.Normal = Normals[I]; Vertex.Color = Colors[I];
		if (!PreparedBounds) Section.SectionLocalBox += Vertices[I];
	}
	// Copy only the active prefix into the queued update. UVs and source tangents
	// remain in the fixed-capacity buffers; no topology or resource recreation.
	if (SceneProxy && !IsRenderStateDirty())
	{
		auto* Data = new FProcMeshSectionUpdateData;
		Data->TargetSection = SectionIndex;
		Data->NewVertexBuffer.Append(Section.ProcVertexBuffer.GetData(), Count);
		Data->RenderIndexCount = ActiveIndexCount;
		Data->bUpdateUVs = false;
		auto* Proxy = static_cast<FProceduralMeshSceneProxy*>(SceneProxy);
		ENQUEUE_RENDER_COMMAND(FProcMeshPrefixUpdate)([Proxy, Data](FRHICommandListImmediate& RHICmdList)
		{
			Proxy->UpdateSection_RenderThread(RHICmdList, Data);
		});
	}
	UpdateLocalBounds();
	MarkRenderTransformDirty();
	return true;
}

void UProceduralMeshComponent::ClearMeshSection(int32 SectionIndex)
{
	if (ProcMeshSections.IsValidIndex(SectionIndex))
	{
		const bool bHadCollision = ProcMeshSections[SectionIndex].bEnableCollision;
		ProcMeshSections[SectionIndex].Reset();
		SectionChanged(true, bHadCollision);
	}
}

void UProceduralMeshComponent::ClearAllMeshSections()
{
	const bool bHadCollision = ProcMeshSections.ContainsByPredicate(
		[](const FProcMeshSection& Section) { return Section.bEnableCollision; });
	DistanceLevels.Reset();
	ProcMeshSections.Empty();
	SectionChanged(true, bHadCollision);
}

void UProceduralMeshComponent::SetMeshSectionVisible(int32 SectionIndex, bool bNewVisibility)
{
	if(ProcMeshSections.IsValidIndex(SectionIndex))
	{
		// Set game thread state
		if (ProcMeshSections[SectionIndex].bCollisionOnly || ProcMeshSections[SectionIndex].bSectionVisible == bNewVisibility) return;
		ProcMeshSections[SectionIndex].bSectionVisible = bNewVisibility;
		if (bPreferCachedDraws)
		{
			MarkRenderStateDirty();
			return;
		}

		if (SceneProxy)
		{
			// Enqueue command to modify render thread info
			FProceduralMeshSceneProxy* ProcMeshSceneProxy = (FProceduralMeshSceneProxy*)SceneProxy;
			ENQUEUE_RENDER_COMMAND(FProcMeshSectionVisibilityUpdate)(
				[ProcMeshSceneProxy, SectionIndex, bNewVisibility](FRHICommandListImmediate& RHICmdList)
				{
					ProcMeshSceneProxy->SetSectionVisibility_RenderThread(SectionIndex, bNewVisibility);
				});
		}
	}
}

bool UProceduralMeshComponent::IsMeshSectionVisible(int32 SectionIndex) const
{
	return (SectionIndex < ProcMeshSections.Num()) ? ProcMeshSections[SectionIndex].bSectionVisible : false;
}

int32 UProceduralMeshComponent::GetNumSections() const
{
	return ProcMeshSections.Num();
}

void UProceduralMeshComponent::AddCollisionConvexMesh(TArray<FVector> ConvexVerts)
{
	if(ConvexVerts.Num() >= 4)
	{ 
		// New element
		FKConvexElem NewConvexElem;
		// Copy in vertex info
		NewConvexElem.VertexData = ConvexVerts;
		// Update bounding box
		NewConvexElem.ElemBox = FBox(ConvexVerts);
		// Add to array of convex elements
		CollisionConvexElems.Add(NewConvexElem);
		// Refresh collision
		UpdateCollision();
	}
}

void UProceduralMeshComponent::ClearCollisionConvexMeshes()
{
	// Empty simple collision info
	CollisionConvexElems.Empty();
	// Refresh collision
	UpdateCollision();
}

void UProceduralMeshComponent::SetCollisionConvexMeshes(const TArray< TArray<FVector> >& ConvexMeshes)
{
	CollisionConvexElems.Reset();

	// Create element for each convex mesh
	for (int32 ConvexIndex = 0; ConvexIndex < ConvexMeshes.Num(); ConvexIndex++)
	{
		FKConvexElem NewConvexElem;
		NewConvexElem.VertexData = ConvexMeshes[ConvexIndex];
		NewConvexElem.ElemBox = FBox(NewConvexElem.VertexData);

		CollisionConvexElems.Add(NewConvexElem);
	}

	UpdateCollision();
}


void UProceduralMeshComponent::UpdateLocalBounds()
{
	FBox LocalBox(ForceInit);

	for (const FProcMeshSection& Section : ProcMeshSections)
	{
		LocalBox += Section.SectionLocalBox;
	}

	LocalBounds = LocalBox.IsValid ? FBoxSphereBounds(LocalBox) : FBoxSphereBounds(FVector::ZeroVector, FVector::ZeroVector, 0); // fallback to reset box sphere bounds

	// Update global bounds
	UpdateBounds();
	// Need to send to render thread
	MarkRenderTransformDirty();
}

FPrimitiveSceneProxy* UProceduralMeshComponent::CreateSceneProxy()
{
	SCOPE_CYCLE_COUNTER(STAT_ProcMesh_CreateSceneProxy);

	return new FProceduralMeshSceneProxy(this);
}

int32 UProceduralMeshComponent::GetNumMaterials() const
{
	return ProcMeshSections.Num();
}


FProcMeshSection* UProceduralMeshComponent::GetProcMeshSection(int32 SectionIndex)
{
	if (SectionIndex < ProcMeshSections.Num())
	{
		return &ProcMeshSections[SectionIndex];
	}
	else
	{
		return nullptr;
	}
}


void UProceduralMeshComponent::SetProcMeshSection(int32 SectionIndex, const FProcMeshSection& Section)
{
	// Ensure sections array is long enough
	if (SectionIndex >= ProcMeshSections.Num())
	{
		ProcMeshSections.SetNum(SectionIndex + 1, EAllowShrinking::No);
	}

	ProcMeshSections[SectionIndex] = Section;

	SectionChanged(true, true);
}

void UProceduralMeshComponent::FScopedSectionUpdate::Finish()
{
	if (Mesh)
	{
		UProceduralMeshComponent* Component = Mesh;
		Mesh = nullptr;
		if (--Component->SectionUpdateDepth == 0)
		{
			Component->FlushSectionChanges();
		}
	}
}

void UProceduralMeshComponent::SectionChanged(bool bBoundsChanged, bool bCollisionChanged)
{
	bSectionBoundsDirty |= bBoundsChanged;
	bSectionCollisionDirty |= bCollisionChanged;
	if (SectionUpdateDepth == 0)
	{
		FlushSectionChanges();
	}
}

void UProceduralMeshComponent::FlushSectionChanges()
{
	const bool bUpdateBounds = bSectionBoundsDirty;
	const bool bUpdateCollision = bSectionCollisionDirty;
	bSectionBoundsDirty = false;
	bSectionCollisionDirty = false;
	if (bUpdateBounds) UpdateLocalBounds();
	if (bUpdateCollision) UpdateCollision();
	if (bUpdateBounds || bUpdateCollision) MarkRenderStateDirty();
}

void UProceduralMeshComponent::SetMeshSectionCollisionEnabled(int32 SectionIndex, bool bEnabled)
{
	if (ProcMeshSections.IsValidIndex(SectionIndex) && ProcMeshSections[SectionIndex].bEnableCollision != bEnabled)
	{
		ProcMeshSections[SectionIndex].bEnableCollision = bEnabled;
		SectionChanged(false, true);
	}
}

void UProceduralMeshComponent::CreateCollisionSection(int32 SectionIndex, const TArray<FVector>& Vertices,
	const TArray<int32>& Triangles, const TArray<FVector2D>& UV0)
{
	FScopedSectionUpdate Update(*this);
	CreateMeshSection(SectionIndex, Vertices, Triangles, {}, UV0, {}, {}, true);
	ProcMeshSections[SectionIndex].bCollisionOnly = true;
	ProcMeshSections[SectionIndex].bSectionVisible = false;
}

void UProceduralMeshComponent::SetDistanceLevels(TArray<FProcMeshDistanceLevel> Levels, float UnitsPerMeter)
{
	DistanceLevels = MoveTemp(Levels);
	DistanceUnitsPerMeter = FMath::Max(UE_SMALL_NUMBER, UnitsPerMeter);
	UpdateBounds();
	MarkRenderStateDirty();
}

void UProceduralMeshComponent::SetForceHighestDetail(bool bForce)
{
	if (bForceHighestDetail == bForce) return;
	bForceHighestDetail = bForce;
	MarkRenderStateDirty();
}

void UProceduralMeshComponent::SetViewFacing(uint32 Mode, const FVector& SortCenter)
{
	if (ViewFacingMode == Mode && ViewFacingSortCenter == SortCenter) return;
	ViewFacingMode = Mode;
	ViewFacingSortCenter = SortCenter;
	UpdateBounds();
	MarkRenderTransformDirty();
	MarkRenderStateDirty();
}

FBoxSphereBounds UProceduralMeshComponent::GetHighestDetailBounds() const
{
	if (DistanceLevels.IsEmpty()) return Bounds;
	FBox Box(ForceInit);
	for (int32 I = 0; I < ProcMeshSections.Num(); ++I)
		if (IsHighestDetailSection(I)) Box += ProcMeshSections[I].SectionLocalBox;
	return FBoxSphereBounds(Box).TransformBy(GetComponentTransform());
}

FBoxSphereBounds UProceduralMeshComponent::CalcBounds(const FTransform& LocalToWorld) const
{
	FBoxSphereBounds Ret(LocalBounds.TransformBy(LocalToWorld));
	if (ProceduralMeshViewFacing::IsViewFacing(ViewFacingMode)
		|| DistanceLevels.ContainsByPredicate([](const auto& L) { return ProceduralMeshViewFacing::IsViewFacing(L.DrawMode); }))
	{
		// A thin card's original AABB cannot cull its rotated draw frame. Enclose
		// every rotation about the part origin, including off-center giant models.
		const double Radius = (LocalBounds.Origin.GetAbs() + LocalBounds.BoxExtent).Size()
			* LocalToWorld.GetMaximumAxisScale();
		Ret = FBoxSphereBounds(LocalToWorld.GetLocation(), FVector(Radius), Radius);
	}

	Ret.BoxExtent *= BoundsScale;
	Ret.SphereRadius *= BoundsScale;

	return Ret;
}

bool UProceduralMeshComponent::GetTriMeshSizeEstimates(struct FTriMeshCollisionDataEstimates& OutTriMeshEstimates, bool bInUseAllTriData) const
{
	for (const FProcMeshSection& Section : ProcMeshSections)
	{
		if (Section.bEnableCollision)
		{
			OutTriMeshEstimates.VerticeCount += Section.ProcVertexBuffer.Num();
		}
	}

	return true;
}

bool UProceduralMeshComponent::GetPhysicsTriMeshData(struct FTriMeshCollisionData* CollisionData, bool InUseAllTriData)
{
	int32 VertexBase = 0; // Base vertex index for current section

	// See if we should copy UVs
	bool bCopyUVs = UPhysicsSettings::Get()->bSupportUVFromHitResults; 
	if (bCopyUVs)
	{
		CollisionData->UVs.AddZeroed(1); // only one UV channel
	}

	// For each section..
	for (int32 SectionIdx = 0; SectionIdx < ProcMeshSections.Num(); SectionIdx++)
	{
		FProcMeshSection& Section = ProcMeshSections[SectionIdx];
		// Do we have collision enabled?
		if (Section.bEnableCollision)
		{
			// Copy vert data
			for (int32 VertIdx = 0; VertIdx < Section.ProcVertexBuffer.Num(); VertIdx++)
			{
				CollisionData->Vertices.Add((FVector3f)Section.ProcVertexBuffer[VertIdx].Position);

				// Copy UV if desired
				if (bCopyUVs)
				{
					CollisionData->UVs[0].Add(Section.ProcVertexBuffer[VertIdx].UV0);
				}
			}

			// Copy triangle data
			const int32 NumTriangles = Section.ProcIndexBuffer.Num() / 3;
			for (int32 TriIdx = 0; TriIdx < NumTriangles; TriIdx++)
			{
				// Need to add base offset for indices
				FTriIndices Triangle;
				Triangle.v0 = Section.ProcIndexBuffer[(TriIdx * 3) + 0] + VertexBase;
				Triangle.v1 = Section.ProcIndexBuffer[(TriIdx * 3) + 1] + VertexBase;
				Triangle.v2 = Section.ProcIndexBuffer[(TriIdx * 3) + 2] + VertexBase;
				CollisionData->Indices.Add(Triangle);

				// Also store material info
				CollisionData->MaterialIndices.Add(SectionIdx);
			}

			// Remember the base index that new verts will be added from in next section
			VertexBase = CollisionData->Vertices.Num();
		}
	}

	CollisionData->bFlipNormals = true;
	CollisionData->bDeformableMesh = true;
	CollisionData->bFastCook = true;

	return true;
}

bool UProceduralMeshComponent::ContainsPhysicsTriMeshData(bool InUseAllTriData) const
{
	for (const FProcMeshSection& Section : ProcMeshSections)
	{
		if (Section.ProcIndexBuffer.Num() >= 3 && Section.bEnableCollision)
		{
			return true;
		}
	}

	return false;
}

UBodySetup* UProceduralMeshComponent::CreateBodySetupHelper()
{
	// The body setup in a template needs to be public since the property is Tnstanced and thus is the archetype of the instance meaning there is a direct reference
	UBodySetup* NewBodySetup = NewObject<UBodySetup>(this, NAME_None, (IsTemplate() ? RF_Public | RF_ArchetypeObject : RF_NoFlags));
	NewBodySetup->BodySetupGuid = FGuid::NewGuid();

	NewBodySetup->bGenerateMirroredCollision = false;
	NewBodySetup->bDoubleSidedGeometry = true;
	NewBodySetup->CollisionTraceFlag = bUseComplexAsSimpleCollision ? CTF_UseComplexAsSimple : CTF_UseDefault;

	return NewBodySetup;
}

void UProceduralMeshComponent::CreateProcMeshBodySetup()
{
	if (ProcMeshBodySetup == nullptr)
	{
		ProcMeshBodySetup = CreateBodySetupHelper();
	}
}

void UProceduralMeshComponent::UpdateCollision()
{
	SCOPE_CYCLE_COUNTER(STAT_ProcMesh_UpdateCollision);

	UWorld* World = GetWorld();
	const bool bUseAsyncCook = World && World->IsGameWorld() && bUseAsyncCooking;

	if(bUseAsyncCook)
	{
		// Abort all previous ones still standing
		for (UBodySetup* OldBody : AsyncBodySetupQueue)
		{
			OldBody->AbortPhysicsMeshAsyncCreation();
		}

		AsyncBodySetupQueue.Add(CreateBodySetupHelper());
	}
	else
	{
		AsyncBodySetupQueue.Empty();	//If for some reason we modified the async at runtime, just clear any pending async body setups
		CreateProcMeshBodySetup();
	}
	
	UBodySetup* UseBodySetup = bUseAsyncCook ? AsyncBodySetupQueue.Last() : ProcMeshBodySetup;

	// Fill in simple collision convex elements
	UseBodySetup->AggGeom.ConvexElems = CollisionConvexElems;

	// Set trace flag
	UseBodySetup->CollisionTraceFlag = bUseComplexAsSimpleCollision ? CTF_UseComplexAsSimple : CTF_UseDefault;

	if(bUseAsyncCook)
	{
		UseBodySetup->CreatePhysicsMeshesAsync(FOnAsyncPhysicsCookFinished::CreateUObject(this, &UProceduralMeshComponent::FinishPhysicsAsyncCook, UseBodySetup));
	}
	else
	{
		// New GUID as collision has changed
		UseBodySetup->BodySetupGuid = FGuid::NewGuid();
		// Also we want cooked data for this
		UseBodySetup->bHasCookedCollisionData = true;
		UseBodySetup->InvalidatePhysicsData();
		UseBodySetup->CreatePhysicsMeshes();
		RecreatePhysicsState();
	}
}

void UProceduralMeshComponent::FinishPhysicsAsyncCook(bool bSuccess, UBodySetup* FinishedBodySetup)
{
	TArray<UBodySetup*> NewQueue;
	NewQueue.Reserve(AsyncBodySetupQueue.Num());

	int32 FoundIdx;
	if(AsyncBodySetupQueue.Find(FinishedBodySetup, FoundIdx))
	{
		// Note: currently no-cook-needed is reported identically to cook failed.
		// Checking AggGeom.ConvexElems & ContainsPhysicsTriMeshData here is a hack to distinguish the no-cook-needed case
		// These checks mirror those from UBodySetup::GetCookInfo.
		// TODO: remove this hack to distinguish the no-cook-needed case when/if that is no longer identical to the cook failed case
		const ECollisionTraceFlag BodyCollisionType = FinishedBodySetup->GetCollisionTraceFlag();
		const bool bEmptySimpleCollision = FinishedBodySetup->AggGeom.ConvexElems.Num() == 0;
		const bool bEmptyComplexCollision = !ContainsPhysicsTriMeshData(false);
		const bool bNoCookNeeded =
			(BodyCollisionType == CTF_UseSimpleAsComplex && bEmptySimpleCollision) ||
			(BodyCollisionType == CTF_UseComplexAsSimple && bEmptyComplexCollision) ||
			(BodyCollisionType == CTF_UseSimpleAndComplex && bEmptySimpleCollision && bEmptyComplexCollision);
		if (bSuccess || bNoCookNeeded)
		{
			//The new body was found in the array meaning it's newer so use it
			ProcMeshBodySetup = FinishedBodySetup;
			RecreatePhysicsState();

			//remove any async body setups that were requested before this one
			for (int32 AsyncIdx = FoundIdx + 1; AsyncIdx < AsyncBodySetupQueue.Num(); ++AsyncIdx)
			{
				NewQueue.Add(AsyncBodySetupQueue[AsyncIdx]);
			}

			AsyncBodySetupQueue = NewQueue;
		}
		else
		{
			AsyncBodySetupQueue.RemoveAt(FoundIdx);
		}
	}
}

UBodySetup* UProceduralMeshComponent::GetBodySetup()
{
	CreateProcMeshBodySetup();
	return ProcMeshBodySetup;
}

UMaterialInterface* UProceduralMeshComponent::GetMaterialFromCollisionFaceIndex(int32 FaceIndex, int32& SectionIndex) const
{
	UMaterialInterface* Result = nullptr;
	SectionIndex = 0;

	if (FaceIndex >= 0)
	{
		// Look for element that corresponds to the supplied face
		int32 TotalFaceCount = 0;
		for (int32 SectionIdx = 0; SectionIdx < ProcMeshSections.Num(); SectionIdx++)
		{
			const FProcMeshSection& Section = ProcMeshSections[SectionIdx];
			int32 NumFaces = Section.ProcIndexBuffer.Num() / 3;
			TotalFaceCount += NumFaces;

			if (FaceIndex < TotalFaceCount)
			{
				// Grab the material
				Result = GetMaterial(SectionIdx);
				SectionIndex = SectionIdx;
				break;
			}
		}
	}

	return Result;
}

