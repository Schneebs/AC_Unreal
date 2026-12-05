# ILT graphics inventory (origin/master...codex/interiors)

Generated 2026-12-05 by static read of git refs (no checkout, no build). Line numbers are on `codex/interiors` unless noted.
Diff size: 179 files, +23708/-202. Source root `SRC` = `Unreal/Plugins/ACEClient/Source/ACEClient`; `Private/` below is `SRC/Private/`.

`codex/interiors` = `codex/graphics` (72 commits) + e9e455143 (Facility Hub treatment in every interior) + f4c3911e2 (perf-scene cell camera).
`codex/grass-perf` = graphics minus 8 newest (ground fractures, snow, hills, sand/cliff rock, pine bark/roots, tree crowns) + 2 commits (see section 9).

There is no `ViewShots/GRAPHICS_STATUS.md` on any of these branches (path absent). Measured costs below come from commit messages.

## 0. How the gates work

| Gate | Where | Value with nothing set |
|---|---|---|
| Visual style | `Private/ACERuntimeOptions.cpp:39-50` `SavedVisualStyle()` / `ActiveVisualStyle()` (static, read once) | **Custom** (no saved `VisualStyle` -> returns Custom, line 46) |
| `CustomVisualsActive()` | ACERuntimeOptions.cpp:91 | **true** by default. Custom only means "the new options are allowed"; each option below is still default-off |
| `EnhancedOutdoorGround` (saved ini `ACE.Presentation`) | ACERuntimeOptions.cpp:92-98 | false (`ReadGrassOption`, ini int, absent = 0) |
| `LegionsGrass` (saved ini) | ACERuntimeOptions.cpp:93, 67-77 | false. `ActiveLegionsGrassDirectory()` is empty unless AC2 style, saved LegionsGrass, or `-ACEAC2GrassDatDir=` |
| Runtime options `UniformDungeonLighting`, `EnhancedFacilityHub`, `EnhancedMatchingAssets`, `LegionsSky` | `Public/ACERuntimeOptions.h:27-30` (all default 0); applied ACERuntimeOptions.cpp:157-200 | all false |
| `EnhancedMatchingAssets()` | ACERuntimeOptions.cpp:111-117 | false; also true with `-ACEEnhancedMatchingAssets` or `-ACEFacilityMaterialPilot` (e9e455143 made the pilot flag turn it on) |
| `IsGroundStudy()` | `Private/ACEOutdoorStudy.h:35-38` | Custom && (`-ACEOutdoorGroundStudy` or EnhancedOutdoorGround): false |
| `IsTreeRefinement()` / `IsWaterDepthStudy()` / `IsFauxWaterStudy()` | ACEOutdoorStudy.h:41-44 / 26-29 / 20-23 | Custom && launch flag: false |

Bottom line: with no flags and all options at default, the new graphics features do not run. The exceptions are listed in section 10.

## 1. Grass streaming / vegetation

| Change | Files (added lines) | Gate (file:line) | Default-on? | Editor-only? | Cost |
|---|---|---|---|---|---|
| Streamed instanced grass: clump meshes (hierarchical parts, LOD, species mix, lush/dry, hill tussocks, `ace.Grass.Style` default 2), async cell build, 1 ms/frame adoption budget, ground-tile bake cache | `Private/ACEOutdoorVegetation.cpp` (+4671), `.h` (+192) | `ACEOutdoorVegetation::Attach` ACEOutdoorVegetation.cpp:4323-4331: component only created if (`WITH_EDITOR && IsGroundStudy()`) OR (`GetLegionsGrassAtlas()` && `GetLegionsGrassMaterial()`). Atlas needs `ActiveLegionsGrassDirectory()` non-empty (AC2 style, saved `LegionsGrass`, or launch dir). Called from ACELandblockActor.cpp:804, 1702 | **No** (no AC2 DAT dir => returns, no component) | Custom-ground path (`bCustomGround`, :3121, :4325) editor-only. Packaged build can run only the AC2-grass path, using cooked `M_ACEVisualStyleGrass_v1` (:2705) | see section 11 |
| Clear / SetEnabled hooks | same | ACEOutdoorVegetation.cpp:4333-4337, 4349-4353 return early unless ground study / tree refinement / AC2 grass dir | No-ops by default | no | trivial |
| Grass cvars (`ace.Grass.*`, `ace.Meadow.*`, `ace.Trees.Leaf*`): FarDistance 400, DetailDistance 30, Instanced 1, MidEdge 100, FarEdge 160, Keep 1/1, LodScale 4, Style 2, Hierarchical 0, NearKeep .75, etc. | `Private/ACEOutdoorTuning.cpp` (+243), `.h` (+59); cvars also at ACEOutdoorVegetation.cpp:3354-3521 | Registered cvars only; read when grass component exists | cvars register always; values matter only with grass | no | n/a |
| `ace.Grass.Rebuild`, `ace.Outdoor.Tuning` commands, colour sink | ACEOutdoorTuning.cpp:68-135 | `FAutoConsoleVariableSink` runs on every cvar change; `ApplyEverywhere()` iterates all `UMaterialInstanceDynamic` only when a tune value changed | registered | no | negligible |
| Grass footstep/trample | ACEPlayerController.cpp:1001-1002 | `(WITH_EDITOR && IsGroundStudy()) \|\| !ActiveLegionsGrassDirectory().IsEmpty()` | No | partly | - |
| Study grass blades (procedural mesh in study block 4BE3) | ACELandblockActor.cpp:42-228 (`#if WITH_EDITOR`), called :1827, :1880 | `-ACEOutdoorStudy` on block `0x4BE30000`, skipped when `IsGroundStudy()` (:219) | No | **Yes** | - |
| Grass cell tests | `Private/Tests/ACEOutdoorCatalogTests.cpp` (+1336), `ACEOutdoorStudyTests.cpp` (+665) | `WITH_DEV_AUTOMATION_TESTS` | n/a | n/a | none at runtime |

## 2. Trees, bark, roots, broadleaf

| Change | Files | Gate | Default-on? | Editor-only? | Cost |
|---|---|---|---|---|---|
| Broadleaf/conifer refined meshes, shared canopy, bark/fissure/roots, per-tree crown colour, `RefineLiveTree` | `Private/ACEOutdoorBroadleaf.cpp` (+1100), `.h` (+28) | `ACEOutdoorBroadleaf::IsEnabled()` ACEOutdoorBroadleaf.cpp:923-926 = `WITH_EDITOR && Custom && (EnhancedMatchingAssets \|\| IsTreeRefinement)`. Call sites ACELandblockActor.cpp:1062-1081, 1388 (RefineLiveTree returns at :937 if disabled), 1563-1565 | **No** | **Yes** (`WITH_EDITOR` in IsEnabled; mesh builders in `WITH_EDITORONLY_DATA`, :16-299, 818) | commits: 46b1c746f GPU "unchanged (14.6 vs 14.75 ms, 1440p)" |
| Tree branches / needle sprays | `ACEOutdoorVegetation.cpp:4366-4664` `AddTreeBranches` | ACELandblockActor.cpp:1558-1561 `#if WITH_EDITOR` + `ACEOutdoorStudy::RefinesTree` (needs `-ACEOutdoorTreeRefinement`); ACEOutdoorVegetation.cpp:4370 `if (!WITH_EDITOR ...) return` | No | **Yes** | - |
| Study material override on HISM (`OutdoorStudy` scalar 2/3) | ACELandblockActor.cpp:1242-1280 | `#if WITH_EDITOR`; needs `-ACEOutdoorStudy` or tree refinement | No | **Yes** | - |
| Bush species study | `ACEOutdoorBushStudy.cpp` (+105), `OutdoorBushStudy.ush` (+77) | ACEOutdoorBushStudy.cpp:19-21 `WITH_EDITOR && -ACEOutdoorBushStudy`; use at ACEDatSubsystem.cpp:5008, :4341-4346 | No | Yes | - |
| Tree outdoor material variants `M_ACETreeOutdoorStudy`, canopy materials | ACEDatSubsystem.cpp:4324-4350 | `WITH_EDITOR && (IsTreeRefinement \|\| -ACEOutdoorStudy)`; otherwise stock `M_ACEOutdoorLit_v3` | No | Yes | - |

## 3. Ground shader (soil, cliffs, sand, hills, snow, cracks, rocks, boulders)

| Change | Files | Gate | Default-on? | Editor-only? | Cost |
|---|---|---|---|---|---|
| Ground surface shader (layered rock on steep faces, sand ripples, dry stony hill soil, snow drifts, Voronoi fracture plates, no brown ring) | `Shaders/OutdoorGroundSurfaces.ush` (+740), `OutdoorStudy.ush` (+470), `OutdoorWaterProfiles.ush` (+220); wiring in ACEDatSubsystem.cpp:271-773 (`WireOutdoorGround`, `WireOutdoorStudy`) | ACEDatSubsystem.cpp:3315 `bGroundStudy = IsGroundStudy()`, :3394 `if (bGroundStudy \|\| IsWaterDepthStudy())`; whole land-material builder in `#if WITH_EDITORONLY_DATA` (:3311-3663) | **No** (stock `M_ACELandLit_v42`) | **Yes**: cooked builds `LoadCookedAceMaterial("M_ACELandLit_v42")` (:3663-3665) | ed7b49b27: GPU 14.6 ms vs 14.75 ms 1440p unchanged |
| Per-PCode ground bake with surface weights | `Private/Dat/ACELandblockMeshBuilder.cpp` (+168): `BakeGroundSurfaceWeights`, `BakeGrassCoverage`, `BakePCodeLayers` (:945-1090) | `BakePCode` now forwards to `BakePCodeLayers(...,0)` (same output); new bakes called only from ground study / study grass | New functions not called by default | no (code is shared, call sites editor/study) | none by default |
| Ground-study land material per PCode (`GetOrCreateLandMaterial`) | ACEDatSubsystem.cpp:5681-5711 | `#if WITH_EDITOR` + `IsGroundStudy()` or water depth | No | Yes | - |
| Ground rocks / meadow stones / mossy rocks | `ACEOutdoorRocks.cpp` (+298) | study / ground-study paths; `MeadowStoneAt` is used by grass build | No | rocks `WITH_EDITORONLY_DATA` | - |
| Outdoor boulders (refined) | `ACEOutdoorBoulders.cpp` (+399) | ACEOutdoorBoulders.cpp:361-362 `WITH_EDITOR && Custom && (EnhancedMatchingAssets \|\| IsGroundStudy)`; ACELandblockActor.cpp:1072-1081, 1563 | No | **Yes** | - |
| Study tests | `ACEBoulderCaptureTests.cpp` (+187) | automation tests | n/a | n/a | - |

## 4. Water depth

| Change | Files | Gate | Default-on? | Editor-only? | Cost |
|---|---|---|---|---|---|
| Water depth / faux water study (depth mask, footstep sampling, wet profiles) | `OutdoorWaterProfiles.ush`; ACEDatSubsystem.cpp:417, 702, 2314-2400 (`SampleFauxWaterFootsteps`, under `#if WITH_EDITOR`), 3398, 5683 | `IsWaterDepthStudy()` / `IsFauxWaterStudy()` ACEOutdoorStudy.h:20-32: `Custom && -ACEWaterDepthStudy / -ACEFauxWaterStudy` | No | **Yes** | - |

## 5. Sky / post

| Change | Files | Gate | Default-on? | Editor-only? | Cost |
|---|---|---|---|---|---|
| **Outdoor post volume** (saturation 1.04/1.05/1.03, contrast 1.04, warm highlights, cool shadows, bloom .25, AO intensity .55, vignette .15) | `Private/ACESkyDomeActor.cpp` (+29): create :134-149, cvar `ace.Post.Outdoor` :154, tick :897-898 | `if (ACERuntimeOptions::CustomVisualsActive())` ACESkyDomeActor.cpp:134. `ace.Post.Outdoor 0` disables at runtime (:898) | **YES** (Custom is the default style; no option to turn it off in the UI) | No | commit fd392176d gives no ms figure |
| **Global engine ini changes** | `Unreal/Config/DefaultEngine.ini` | none | **YES for every player** (even AC1 style): `r.Tonemapper.Sharpen` 0 -> 0.5, `r.AmbientOcclusion.Method=1`, `r.GTAO.Downsample=1` | No | not measured in commit; GTAO half-res |
| AC2 Legions sky tweaks | `Private/Sky/ACELegionsSky.cpp` (+96) | `LegionsSky()` ACERuntimeOptions.cpp:118: AC2 style or (Custom && `LegionsSky` option) | No | No | - |

## 6. Facility Hub and interiors (props, lighting, materials, armor, wearables)

| Change | Files | Gate | Default-on? | Editor-only? | Cost |
|---|---|---|---|---|---|
| Hub / room surface finishes (stone, plank, plaster, flagstone, parallax relief), matching floors | `ACEFacilityLightStudy.cpp` (+908), `FacilityParallax.ush` (+106), `FacilityMaterialPilot.ush` (+72), ACEDatSubsystem.cpp:1099-1500 (`FacilityMaterialParent`, graphs), 5577-5610 `CreateFacilityLightMaterial` | `RefreshMatchingRoomSurfaces` ACEFacilityLightStudy.cpp:748-760: applies only if `EnhancedMatchingAssets()` or (hub && `EnhancedFacilityHub()`); `TrackHubSlot` :645-660 (see section 10) | No | graphs in `WITH_EDITORONLY_DATA`; cooked: `M_ACEFacilityLight_Stone/Wood_0/1` uassets added | - |
| Furniture (table, chairs, barrels, cabinet, wardrobe, bed, bevel/joinery finish), oak table asset | `ACEFacilityFurniture.cpp` (+1049), `Content/ACE/FacilityTest/*` (4 uassets), tools/OneWallTest/build_table_asset.py | `RefreshFurnitureVisual` ACEFacilityFurniture.cpp:1008-1030 (enabled arg = `EnhancedMatchingAssets()`; hub: `bHubEnhanced`); table swap only with `-ACEFacilityTable` (ACEEnvCellActor.cpp:740) | No | uses `GeometryCore`/`DynamicMesh` (editor and runtime module deps, see section 10) | - |
| Torches / sconces / lanterns: soft glow, flame light, photometric profile | `ACEFacilityTorch.h` (+47), ACEEffectLightSubsystem.cpp:353-395, 486-523, ACEScriptComponent.cpp:139, 3074-3085 | `bSconce`/`bLantern` use `bMatchingFixtures \|\| UsesFacilityTorchSpill()` (ACEEffectLightSubsystem.cpp:493-496); `SoftGlowTag` only if `bHubEnhanced \|\| EnhancedMatchingAssets` (ACEEnvCellActor.cpp:815-820); `RefreshMatchingOutdoorTorchGlow` ACEScriptComponent.cpp:3074 | No | No | shadow slots capped to 4 sconces |
| Portal spill light (Enhanced portals) | ACEEffectLightSubsystem.cpp:33-52 `UsesEnhancedPortalSpill`; ACEScriptComponent.cpp:3096-3205 | `EnhancedFacilityHub() && IsFacilityHub(cell)` or `EnhancedMatchingAssets()` + listed setups | No | No | portal shadows max 2 |
| Armor / wearable finishes (Tenassa/Reawakener armor, Mosswart mask, Marid head/body, door finish) | `ACETenassaArmor.cpp` (+578), `ACEFacilityShoulder.cpp` (+387), `FacilityArmorWear.ush` (+135), `FacilityMaskPaint.ush` (+54), ACECharacterAppearanceComponent.cpp:251-443 (`TrackMatchingWearable`, `RefreshMatchingWearables`), :1108-1167, 1342-1398 | `-ACETenassaArmor` (:1108), `-ACEFacilityShoulder` (:274-275, 1130), `EnhancedMatchingAssets()` via `RefreshMatchingWearables(bEnabled)` (ACERuntimeOptions.cpp:187); door finish `RefreshFacilityDoorFinish` :1370-1378 | No | graphs editor; no cooked `M_ACEFacilityLight_Armor_*` or `M_ACEFacilityPilot_*` uasset was added (only Stone/Wood) | - |
| Hub hotkeys | ACEPlayerController.cpp:828-885 | Shift+F6 / Shift+F9 in the Facility Hub cell toggle `EnhancedFacilityHub` live (HubKey, :833-834, 856); other keys need study flags | **Reachable by any player** standing in Hub cell and pressing Shift+F6 | No | - |
| Hub tests | `ACEFacilityHubRolloutTests.cpp` (+1148), `ACEMatchingFurnitureTests/LightsTests/OakTests/WearablesTests/RoomSurfaceTests`, `ACEInteriorSamplingTests.cpp`, `ACEFacilityShoulderTests.cpp`, `ACETenassaArmorTests.cpp`, `ACEMarketplaceVendorTests.cpp` | `WITH_DEV_AUTOMATION_TESTS` | n/a | n/a | none at runtime |

## 7. Perf tuning and shared caches

| Change | Where | Gate | Default-on? | Notes |
|---|---|---|---|---|
| Editor material warm-up (build all runtime material parents once DAT installed) | ACEDatSubsystem.cpp:2885-2905 | `#if WITH_EDITORONLY_DATA` | Editor only | avoids 1.3 s per material `PostEditChange` render-state recreate (2.7 s freeze on first emitter), 38b78e11d |
| Cooked runtime-material async preload now includes new Facility materials | ACEDatSubsystem.cpp:2188-2245 (`GetRuntimeMaterialParents`, `PrepareRuntimeMaterials`) | `#else` (cooked) branch loads every asset under `/Game/ACE/RuntimeMaterials` | **Yes in cooked** (5 more small assets loaded; was already a bulk preload) | |
| Grass upload queue, clump adoption budget, ground-tile bake cache, sampler sharing | ACEOutdoorVegetation.cpp / `.h:42` ("shared across samplers so TexMerge and terrain-surface caches stay warm") | only exists with grass | No | bc4d92a53: average upload 9 -> 2 ms on A1A3 route; 9fe6515ca: instanced dispatch 11.7 -> 0.16 ms avg, 80-108 ms single-frame hitch removed |
| `ACELandblockMeshBuilder` refactor | `Private/Dat/ACELandblockMeshBuilder.cpp` :945-1090 | `BakePCode` behaviour unchanged (CoverageSize 0) | shared code, no new caches by default | |
| Perf harness `ace.PerfScene` | `Private/Tests/ACEPerformanceScene.cpp` (+304), `-ACEPerfViewHeight/-Pitch`, `cell` camera | automation / dev | n/a | |

## 8. Plugin / mod API and other non-graphics changes

See section 12 for the full list (they ride in the same branch; mostly inside commit 9f0adb602 "Checkpoint uncommitted Codex graphics work").

## 9. codex/grass-perf delta (vs codex/graphics)

Files: ACEOutdoorTuning.cpp (+40), ACEOutdoorVegetation.cpp (+23/-), ACERuntimeOptions.cpp (+6), ACERuntimeOptions.h (+2), ACEVideoSettingsWidget.cpp/.h (+13/+2), ACEOutdoorBroadleaf.cpp (rename `Surface` -> `SurfaceId`, build fix).

| Change | Gate | Default? | Cost |
|---|---|---|---|
| `ace.Grass.Quality` presets 0 off/1 low/2 medium/3 high, -1 = individual cvars (ACEOutdoorTuning.cpp, QualitySink). Presets set FarDistance 220/360/576, MidEdge, FarEdge, Keep, LodScale 1.75/2.5/4 | `ace.Grass.Quality` set by `ACERuntimeOptions::Apply()` from option `GrassQuality` (default **3 = high**) | Default high = FarDistance 576 m, MidKeep .65, FarKeep .4, LodScale 4. This is **different from codex/graphics defaults** (400 m, keep 1/1); only matters when grass runs | medium at LodScale 2: GPU 13.7 -> 11.0 ms (1440p, 3090) |
| `ace.Grass.Visible` cvar | cvar default 1 | on | test hook |
| Video options "Grass detail" and "Anti-aliasing method" (TSR/TAA/FXAA/Off), saved `GrassQuality`, `AntiAliasing` | `Public/ACERuntimeOptions.h`: `AntiAliasing` default 0 = TSR, Apply sets `r.AntiAliasingMethod` (value 4) via `ECVF_SetByCode` every Apply | **Applies to all players** (UI shown for all). Default TSR = same as engine default | TSR ~3-4 ms/frame vs TAA about a quarter (tooltip text, no measurement) |

## 10. Ungated with default settings

What a player gets with no flags, default Visual style (Custom), all new options at default. File:line on codex/interiors.

| # | file:line | What it does with defaults |
|---|---|---|
| 1 | `Unreal/Config/DefaultEngine.ini` (Sharpen 0.5; `r.AmbientOcclusion.Method=1`; `r.GTAO.Downsample=1`) | Engine-wide for all players and all visual styles: tonemapper sharpen on, GTAO ambient occlusion at half resolution. Real GPU cost, not measured separately. |
| 2 | `Private/ACESkyDomeActor.cpp:134-149` (+ tick 897-898, cvar :154) | Creates an unbound post-process volume (colour grade, bloom .25, AO .55, vignette .15) whenever style is Custom, which is the default. Only `ace.Post.Outdoor 0` disables it. Affects every world, not just outdoors. |
| 3 | `Private/ACEEffectLightSubsystem.cpp:426-428` | Default behaviour change: dungeon fixture lights (`Fixtures`) in rooms with `bSeenOutside` are no longer added to the candidate list unless `EnhancedMatchingAssets` and fixture mode are on. Stock added them. Fewer fixture lights in outdoor-visible rooms. |
| 4 | `Private/ACEEffectLightSubsystem.cpp:486-523` | Per pooled light each selection pass now calls `SetSourceRadius/SoftSourceRadius/SpecularScale/SetLightFalloffExponent/ShadowResolutionScale` and `SetIESTexture(nullptr)`. Defaults restore stock values (36/64/0/2/1.0), so visual change none, small CPU. Also `bIndoorFixture` now excludes fixtures in seen-outside rooms (:487). |
| 5 | `Private/ACEEnvCellActor.cpp:1152-1172` (+1158 `GetFlamePositions`, `GetLightPositions`) | On every EnvCell load the point-light loop now runs for all cells (was `if (!bSeenOutside)`), computes torch/lantern flame positions from the setup meshes (DAT read) and skips non-sconce lights in seen-outside rooms. Extra CPU per cell load. |
| 6 | `Private/ACEEnvCellActor.cpp:1047, 1276`; `ACEFacilityLightStudy.cpp:645-660`, `ACEEnvCellActor.cpp:762, 848, 914` | Every interior cell load classifies every wall section (`ClassifyHubSurface`) and records `HubSlots` / `TrackHubFurniture` bookkeeping (stores original material per slot). No material change by default. Small CPU/memory. Also `LoadEnvCell` :945 `ClearStaticObjects()` for the Hub cell. |
| 7 | `Private/ACEEnvCellActor.cpp:864`, `ACEEnvCellActor.cpp:1277-1278` `RefreshMatchingRoomSurfaces()`/`RefreshFurnitureVisual` | Called on every cell load; early-outs when the options are off (bApply false => restores originals). Small CPU. |
| 8 | `Private/ACELandblockActor.cpp:411, 441-445, 778-784, 986-993, 1051+` | `SetEnabled` on grass (no-op), loop over empty `MatchingSceneryVisuals` map; `ApplyDegradeCull` lambda now also applies to matching visuals (empty). Negligible. |
| 9 | `Private/ACELandblockActor.cpp:1388`, `1563-1565` | `RefineLiveTree` and `RefreshMatchingSceneryBatch` called per spawned scenery item; all return immediately because `IsEnabled()` is `WITH_EDITOR && ...`. In cooked builds compile-time false. |
| 10 | `Private/ACEScriptComponent.cpp:139, 3074-3085, 3096-3205` | Per script-component init and particle-light tick: `RefreshMatchingOutdoorTorchGlow` (early-outs if not a torch / EnhancedMatchingAssets false), portal profile computed with `UsesEnhancedPortalSpill` (false by default). Small CPU. |
| 11 | `Private/ACEDatSubsystem.cpp:2255-2262` | `Initialize` now reads `-ACEFacilityDat=` and calls `PrepareRuntimeMaterials()` (cooked: async preload of all `/Game/ACE/RuntimeMaterials`; editor: no-op). |
| 12 | `Private/ACEDatSubsystem.cpp:2188-2245` | `GetRuntimeMaterialParents()` includes the 4 `M_ACEFacilityLight_*` parents; cooked preload loads those assets, editor builds them up front (editor only, :2885). |
| 13 | `Private/ACEDatSubsystem.cpp:4848-4850` | `RefreshDungeonLighting` also resets `HubMaterials` (cache). Negligible. |
| 14 | `Private/ACEPlayerController.cpp:756-759` | `#if !UE_BUILD_SHIPPING`: Pause/Break added as a console key. Non-shipping only. |
| 15 | `Private/ACEPlayerController.cpp:828-885` | Shift+F6 / Shift+F9 inside the Facility Hub toggles Enhanced Facility Hub with no flag (HubKey). |
| 16 | `Private/ACERuntimeOptions.cpp:157-200` | `Apply()` additionally walks all `AACEEnvCellActor`, `UACECharacterAppearanceComponent` and landblock actors when matching/hub/uniform state changes (only on change). |
| 17 | `ACEClient.Build.cs` (+`GeometryCore`, `DynamicMesh`, `ImageCore`), `ACEClient.uplugin` (+`GeometryProcessing` plugin enabled) | Build/packaging: the packaged client now links GeometryCore/DynamicMesh and ships the GeometryProcessing plugin; used by `ACEFacilityFurniture.cpp`. Binary size, no default runtime cost. |
| 18 | `Unreal/Content/ACE/RuntimeMaterials/*.uasset` (50 modified, same byte sizes; 5 added) | All cooked runtime materials re-saved (including `M_ACELandLit_v42`, `M_ACEEnvCell*`, `M_ACEInteriorObject_*`, sky, particles). Contents may differ in GUIDs/shader-map data; verify visually after cook. See section 11. |
| 19 | `Unreal/.gitignore` (+`!/Content/ACE/FacilityTest/`) | Tracks the 4 FacilityTest assets. |
| 20 | `Private/ACESession.cpp:2016-2019, 2049, 4453-4465, 5051-5086, 6713-6716` | Gameplay/session behaviour, not graphics: see section 12. |

Not ungated (verified): streamed grass (needs AC2 grass dir or editor ground study, :4325-4331), broadleaf shared canopy (`IsEnabled()` is `WITH_EDITOR`, :925), boulders (:361), ground shader (editor graph only), water depth, all `Facility*Study` flags, particle material warm-up (editor only, :2885; there is no runtime warm-up in cooked), upload budgets (inside the grass component).

## 11. Editor-only vs cooked/packaged, and measured costs

### Editor-only
- Runtime materials built from Custom-expression graphs (`UMaterialExpressionCustom`, `IncludeFilePaths "/ACERetail/*.ush"`) are in `#if WITH_EDITORONLY_DATA`: ACEDatSubsystem.cpp:271-773 (outdoor study, ground, water), 922-1500 (armor, facility), 1740-2070 (parallax/pilot), 3311-3663 (land material). Cooked path = `LoadCookedAceMaterial(...)` / asset preload (`PrepareRuntimeMaterials` else-branch :2196-2240).
- `ACEPrepareRuntimeMaterialsCommandlet` (`Unreal/Plugins/ACEWorldBake`, **unchanged on this branch**) saves `GetRuntimeMaterialParents()` as `/Game/ACE/RuntimeMaterials/*.uasset`. So the uassets are the cooked replacement for the stock-graph parents only. None of the study variants (ground study, water depth, tree study `M_ACETreeOutdoorStudy`, canopy bush study, facility pilot/armor materials) exist as cooked assets: `M_ACEFacilityLight_Armor_*` and `M_ACEFacilityPilot_*` have no uasset; only Stone/Wood 0/1 were added.
- `UI/ACEVideoSettingsWidget.cpp:663` `EnhancedOutdoorGround->SetIsEnabled(bCustom && WITH_EDITOR)`: in packaged builds the "Enhanced outdoor terrain and grass" checkbox is disabled; `LegionsGrass` (:665) is enabled when a source DAT and `SupportsImportedGrass()` (cooked `M_ACEVisualStyleGrass_v1` loads, ACEOutdoorVegetation.cpp:2739-2746).
- Broadleaf/boulders/bush/water study/tree branches/study grass: `WITH_EDITOR` or `WITH_EDITORONLY_DATA` throughout (sections 2-4).
- `ACELandblockActor.cpp:27-34` `#if WITH_EDITOR` includes `Dat/ACELandblockMeshBuilder.h`, Material expression headers.

### Works in a packaged build
- AC2 imported grass (streamed instanced grass, Style 2 look) with cooked `M_ACEVisualStyleGrass_v1` (new uasset).
- Outdoor post volume, DefaultEngine.ini changes, Facility Hub / matching-assets finishes **only to the extent their parents are cooked** (Stone/Wood). Armor and pilot parents would be null in cooked builds.
- Effect-light changes, EnvCell light/bookkeeping changes, sky changes.

### Measured cost (commit messages; all 1440p RTX 3090 unless noted)
| Commit | Result |
|---|---|
| 46b1c746f (trees) | GPU 14.6 ms vs 14.75 ms, unchanged |
| ed7b49b27 (ground fractures) | GPU 14.6 ms vs 14.75 ms, unchanged |
| cbf5f89b6 (meadow stones, fallen branches) | moving mean 16.7 ms, p99 22.2 ms, unchanged |
| 8cd0e3d53 (grass NearKeep) | GPU moving mean 16.5 -> 15.6 ms, p99 21.8 -> 20.8; grass ~5.3 ms, mostly vertices |
| ffc704b45 | mean 17.1 ms (58 fps), p99 22.7; plain LOD0 to 80 m p99 30 ms |
| 58e41dc1a (hierarchical) | full density to 576 m: HISM mean 12.4 / p99 16.3 ms (81 fps) vs ISM 13.1 / 18.0 |
| a14f036f9 / cf16877ad | F659 meadow p99: 44 m 16.5, 100 m 19.3 ... full to 576 m 17.8 (mean 13.8, 72 fps); GPU ~6.5 ms, render-thread bound; worker build 1.8 vs 1.1 ms/cell |
| 12fa077a9 (1080p, 10 m/s) | mean 10.2 ms, p99 22.8, max 54 |
| 5f3973ef9 | instanced grass 5.5 ms/frame vs 9.1 ms per-cell grass |
| bc4d92a53 | average upload 9 -> 2 ms on the A1A3 route |
| 9fe6515ca | instanced dispatch 11.7 -> 0.16 ms avg; 80-108 ms single frame removed; ~14 ms game thread terrain texture decode |
| e7dd91900 | clump adoption budget 1 ms/frame |
| 38b78e11d | editor runtime-material render-state recreate: 105 ms pilot, 1.5 s each when outdoors loaded |
| 2746d8809 (grass-perf) | medium preset at LodScale 2: GPU 13.7 -> 11.0 ms |
| 7e90bde50 (grass-perf) | tooltip: TSR about 3-4 ms/frame, TAA about a quarter (unmeasured) |

No figure exists in the commits for the post volume, GTAO half-res, sharpen, or the interior hub/sconce lighting (portals max 2 shadows, sconce profile lights max 4 shadows).

## 12. Non-graphics riders (candidates for their own branch)

| Item | Files | Notes |
|---|---|---|
| Lua plugin VM, Companion, public API: item counts by name (`names` up to 16), spell effect id/name rows, `IsOwnedPluginItem`, companion actions/output | `Private/Mods/ACEPluginVM.cpp` (+165), `ACEPluginCompanion.cpp` (+191), `ACEPluginPublicAPI.cpp` (+82), `ACEPluginAutomation.cpp` (+139), `ACEPluginDesktop.cpp` (+13), `ACEPluginTargetData.cpp` (+5), `ACEPluginVM.h`, `Public/Mods/ACEPluginSubsystem.h` (+3), `Docs/Plugins/PublicAPI.md`; tests `ACEPluginPublicAPITests.cpp` (+101), `ACEPluginCompanionTests.cpp` | Landed inside 9f0adb602 (checkpoint) |
| Spell tables / descriptions / single-target offensive spell query | `Private/ACEDatSubsystem.cpp` (`EnsureSpellTableLoaded`, `IsPluginSingleTargetOffensiveSpell` :10364, `TryGetSpellDescription/Examination`, `EnsureSpellComponentTableLoaded`, `GetSpellComponents`), `Public/ACEDatSubsystem.h` (+37), `Tests/ACESpellComponentTests.cpp` (+62) | |
| Session / inventory: corpse-opened flag (`bCorpseOpenedByPlayer`), experience and luminance earned tracking (keys 2 and 6), `SendPutItemInContainer(..., bAllowMerge)` stack-merge | `Private/ACESession.cpp` (+25/-) and header; `Tests/ACEClosedContainerLifetimeTests.cpp`, `ACEEquipmentAssessmentCacheTests.cpp` | |
| Developer console on Pause/Break | ACEPlayerController.cpp:756-759 (`!UE_BUILD_SHIPPING`) | |
| Facility Hub session DAT: `-ACEFacilityDat=` | ACEDatSubsystem.cpp:2255-2262 | test harness input |
| Test harness / tools | `tools/OneWallTest/**` (FacilityV2 C# tool, Decal `FacilityArt.cs`, build_table_asset.py, build_retail_table.py, retail-textures-only.patch, Unreal-Wall-Test.cmd, Retail-Wall-Mode.cmd, Sync-WallTestLogin.ps1, art .bc1/.png, README) | not part of the client; Windows scripts |
| Test-only | `Private/Tests/*` (about 6000 added lines: Outdoor*, FacilityHubRollout, Matching*, Marketplace, TenassaArmor, InteriorSampling, ACEPerformanceScene, VT regex, VR scenery collision, packaging, DAT integrity, low-end video settings), `Unreal/Docs/OUTDOOR_GRAPHICS_BACKLOG.md` | only built with `WITH_DEV_AUTOMATION_TESTS` |
| Content | `Unreal/Content/ACE/FacilityTest/*` (4 assets), re-saved RuntimeMaterials (see #18) | |

## 13. Suggested split of the branch (for PR planning)
1. Graphics default-on set: DefaultEngine.ini + ACESkyDomeActor post volume (items 1-2). Needs explicit approval and a measured cost before shipping to all players.
2. AC2 imported grass (opt-in: needs AC2 DAT, cooked `M_ACEVisualStyleGrass_v1`) plus `ace.Grass.Quality` and the Video Options "Grass detail" and "Anti-aliasing method" (codex/grass-perf).
3. Interiors / Facility Hub (default-off options, but the EnvCell and EffectLight bookkeeping in items 3-7 runs for everyone; item 3 changes default fixture lighting).
4. Editor-only study code (ground, trees, water, bush, armor): inert in cooked builds.
5. Non-graphics riders (section 12): plugin API, spell tables, session fixes, tools/OneWallTest.

## 14. The single switch on ilt/main (7ed8d643f)

`ACERuntimeOptions::EnhancedWorld()` (ACEVisualStyle.h / ACERuntimeOptions.cpp) is the one player
setting: Video Options > Graphics Options > "Enhanced world", saved as
`[ACE.Presentation] EnhancedWorld` in GameUserSettings.ini, default 0, applied on restart.

| Item from section 10 | With Enhanced world off |
|---|---|
| DefaultEngine.ini sharpen 0.5 / GTAO half-res | ini back to upstream; cvars set at runtime only when on |
| Outdoor post volume (ACESkyDomeActor) | off: active style is AC1, so `CustomVisualsActive()` is false |
| Fixture lights in rooms with `bSeenOutside` (ACEEffectLightSubsystem) | stock selection and shadow rule |
| Shift+F6/F9 Hub hotkey (ACEPlayerController) | inactive |
| Uniform dungeon lighting, imported AC2 sky | stock behaviour (option works as upstream) |
| AA option forcing `r.AntiAliasingMethod` every Apply | cvar untouched until the player picks a non-default method |
| Hub / matching assets / ground / tree / water / broadleaf / boulders / AC2 grass+sky preview | all off (every gate goes through `CustomVisualsActive()` or `ActiveVisualStyle()`) |
| EnvCell flame/lantern bookkeeping, extra Facility parents in the preload list, GeometryCore/DynamicMesh deps, re-saved RuntimeMaterials | still present: no visible effect, negligible cost; the preload list is the cook list |

Developer flags still work and opt that run into Enhanced world: `-ACEOutdoorGroundStudy`,
`-ACEOutdoorTreeRefinement`, `-ACEWaterDepthStudy`, `-ACEFauxWaterStudy`,
`-ACEFacilityMaterialPilot`, `-ACEEnhancedMatchingAssets`, the fixture values `-ACEFacilityDat=`,
`-ACEExpectedVisualStyle=` and `-ACEAC2GrassDatDir=`, and the explicit `-ACEEnhancedWorld`.
`-ACEStockWorld` forces off and wins. The `ace.Grass.*`, `ace.Meadow.*`, `ace.Trees.*` and
`ace.Post.Outdoor` cvars only act on objects that exist when the switch is on.

Tests: `ACE.EnhancedWorld.Resolve`, `ACE.EnhancedWorld.StockWhenOff`, `ACE.EnhancedWorld.VideoOption`.

**Release blocker (section 11):** the switch works in a packaged build, but most of what it
turns on is editor-only. A cooked ilt/main build with Enhanced world on gets the post grade,
AC2 grass/sky (if the player imported Legions DATs) and the Stone/Wood Hub finishes. The
ground shader, trees, broadleaf, boulders, water depth and the armor/pilot finishes need
their Custom-expression materials baked into cooked `/Game/ACE/RuntimeMaterials` assets first.
