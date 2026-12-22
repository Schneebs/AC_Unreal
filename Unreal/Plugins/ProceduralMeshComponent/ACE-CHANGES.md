# Project override of UE 5.9 ProceduralMeshComponent

Upstream: installed Epic Games UE 5.9.0 runtime plugin. Original
`Private/ProceduralMeshComponent.cpp` SHA256:
`50D22A635375F4C065FA1A3616FCD07FFF37AB0B3EB121B76FE5F20ED024D890`.

The raster mesh path reuses the scene proxy's persistent primitive uniform buffer
instead of allocating one per section, eye, and frame. The scene proxy maintains
the buffer when transforms and primitive data change. The original allocation
path remains the fallback when a persistent buffer is unavailable.
Use `ace.Render.ReusePrimitiveBuffers 0` for a controlled comparison.

Terrain, scenery and character builders use `FScopedSectionUpdate` to publish
bounds and cook collision once after all material sections are in place.
`CreateCollisionSection` retains authored physics triangles and hit UVs on
the CPU. The scene proxy skips GPU buffer allocation for these sections.

Non-colliding particle batches can update a packed prefix of their fixed-capacity
vertex buffers and submit only its live indices. UV buffers stay unchanged; the
position, tangent and color uploads scale with the live vertex count. Empty
sections issue no draw. Proxy recreation and ray-tracing geometry use the same
active index count. Normal procedural meshes still update and draw their full
sections. Unused CPU vertex slots are unspecified until a full update.
Use `ace.Particles.ActivePrefix 0` to compare the original full-capacity path.
`ACE.Rendering.ParticlePrefixRender` compares rendered translucent/additive output
through growth, swap removal, clearing, refill and scene-proxy recreation.

`Quest/Sync-ClientSource.ps1` mirrors this source and plugin descriptor into
the native project. Both projects already explicitly enable this plugin. Keep
this override aligned with the engine version when upgrading Unreal.

Terrain and interior components opt into `bPreferCachedDraws`. Their stable
sections use `DrawStaticElements` so Unreal can cache mesh draw commands rather
than rebuilding every section per eye every frame. Transforms use the proxy
uniform buffer; geometry/section-visibility edits recreate the proxy. Wireframe
uses the dynamic path. Particles retain dynamic submission; actor policy is
controlled separately below.
Use `ace.Render.CachedWorldDraws 0` before loading a scene for a reference run.
`ACE.Rendering.CachedWorldDraws` compares real rendered pixels after transforms,
material changes, hide/show, vertex edits, and clearing geometry.

Actor parts can independently opt into cached submission with
`ace.Render.CachedActorDraws` (desktop default on, Android default off). The native
September 27 comparison did not justify enabling it on Android: command setup
decreased but repeated cached-command construction increased.

Rigid character and held-item sections with identical vertices and indices share
GPU buffers when actor caching is enabled. Each view selects its authored DAT
detail level. Camera-facing levels still use a per-view transform. Part poses,
material effects, collision, and attachment points belong to each actor.

`ACE_ProcMeshCreateProxy` and `ACE_ProcMeshGather` CPU trace scopes distinguish
buffer/proxy creation from normal submission. `ace.Render.TraceProxyRebuilds 1`
adds component-path scopes during proxy construction to identify recurring
rebuilds. It defaults to zero and does not generate path strings when disabled.
