#pragma once
#include "CoreMinimal.h"
namespace ACERuntimeOptions
{
// Render::SetDegradeLevelInternal at neutral detail.
inline constexpr int32 ClassicDynamicLightLimit = 7;
inline constexpr bool DefaultLegionsAC1DayColors = true;
struct FOption { const TCHAR* Key; const TCHAR* Label; float Default, Min, Max; };
inline constexpr FOption Values[] = {
 {TEXT("MasterVolume"),TEXT("Master Volume"),1,0,1},
 {TEXT("EffectsVolume"),TEXT("Sound Effects"),1,0,1},
 {TEXT("AmbientVolume"),TEXT("Ambient Sounds"),1,0,1},
 {TEXT("ActiveSoundOnly"),TEXT("Play Sounds Only When Active"),1,0,1},
 {TEXT("CameraStiffness"),TEXT("Camera Stiffness"),1,.25f,3},
 {TEXT("CameraAdjustment"),TEXT("Camera Adjustment Speed"),1,.25f,3},
 {TEXT("FieldOfViewDegrees"),TEXT("Field of View"),90,10,160},
 {TEXT("PersonalCameraHeight"),TEXT("Camera Height"),1.5f,1.5f,5}, // personal: camera
 {TEXT("PersonalCameraSave"),TEXT("Save Camera Position"),0,0,1}, // personal: camera
 {TEXT("PersonalCameraFree"),TEXT("Free Camera Restriction"),0,0,1}, // personal: camera
 {TEXT("ScreenBrightness"),TEXT("Screen Brightness"),1.f,.2f,2.f},
 {TEXT("Contrast"),TEXT("Screen Contrast"),1.f,.5f,2.f},
 {TEXT("Anisotropy"),TEXT("Texture Filtering"),16,1,16},
 {TEXT("DesktopUIScale"),TEXT("Desktop UI Scale"),1,1,3},
 {TEXT("ShowFrameRate"),TEXT("Show FPS overlay"),0,0,1},
 {TEXT("ChatFontFace"),TEXT("Chat Font"),2,0,4},
 {TEXT("ChatFontSize"),TEXT("Chat Font Size"),1,0,4},
 {TEXT("PluginTextScale"),TEXT("Lua Plugin Text Scale"),1,.75f,2},
 {TEXT("CursorScale"),TEXT("Cursor size"),1,.5f,3},
 {TEXT("ObjectGlow"),TEXT("Custom object highlighting"),1,0,1},
 {TEXT("UniformDungeonLighting"),TEXT("Uniform dungeon lighting"),0,0,1},
 {TEXT("LegionsGround"),TEXT("AC2 ground textures"),0,0,1},
 {TEXT("LegionsGrass"),TEXT("AC2 grass textures"),0,0,1},
 {TEXT("LegionsGroundCover"),TEXT("AC2 interactive grass"),0,0,1},
 {TEXT("LegionsBoulders"),TEXT("AC2 boulder textures"),0,0,1},
 {TEXT("LegionsTrees"),TEXT("AC2 tree models"),0,0,1},
 {TEXT("LegionsSky"),TEXT("Use imported AC2 sky"),0,0,1},
 {TEXT("LegionsAC1DayColors"),TEXT("Use AC1 daytime sky colors"),DefaultLegionsAC1DayColors,0,1},
 {TEXT("ConstrainUIWindows"),TEXT("Keep UI windows on screen"),1,0,1},
 {TEXT("DynamicLightingQuality"),TEXT("Dynamic lights"),2,0,2},
 {TEXT("CameraAlignToSlope"),TEXT("Align camera to slope"),1,0,1},
 {TEXT("ClassicRendering"),TEXT("Classic rendering"),0,0,1},
 {TEXT("DesktopLumenGI"),TEXT("Lumen indirect lighting (experimental)"),0,0,1},
 {TEXT("ClassicMovement"),TEXT("Classic movement"),0,0,1},
 {TEXT("StationaryMissileAttacks"),TEXT("Stand still to shoot"),0,0,1},
 {TEXT("EffectLightLimit"),TEXT("Effect light limit"),8,0,64},
 {TEXT("PersonalFarTerrain"),TEXT("Far Terrain"),0,0,1}, // personal: far-terrain
 {TEXT("PersonalFarTerrainRadius"),TEXT("Far Terrain Radius"),43,43,96}, // personal: far-terrain
 {TEXT("PersonalFarScenery"),TEXT("Far Terrain Objects"),0,0,1}, // personal: far-scenery
 {TEXT("PersonalFarSceneryRadius"),TEXT("Far Terrain Objects Radius"),6,3,24}, // personal: far-scenery
 {TEXT("PersonalMaxFogDistance"),TEXT("Max Fog Distance"),11,5,43}, // personal: fog-distance
 {TEXT("PersonalFarTerrainTextures"),TEXT("Far Terrain Textures"),0,0,1}, // personal: far-textures
 {TEXT("PersonalSkyHorizon"),TEXT("Far Terrain Horizon"),0,0,1}, // personal: sky-horizon
 {TEXT("PersonalFarSceneryFog"),TEXT("Hide Far Terrain with Fog"),0,0,1}, // personal: far-scenery
 {TEXT("PersonalFarWindows"),TEXT("Far Terrain Rooms"),0,0,1}, // personal: far-windows
 {TEXT("LandscapeRadius"),TEXT("Landscape Radius"),5,5,25}
};
ACECLIENT_API float Get(const TCHAR* Key);
ACECLIENT_API void Set(const TCHAR* Key, float Value);
ACECLIENT_API void Apply();
/** Applied lighting preference: 0 off, 1 reduced, 2 full. No config reads per effect. */
ACECLIENT_API int32 DynamicLightingQuality();
ACECLIENT_API bool UniformDungeonLighting();
ACECLIENT_API bool LegionsSky();
ACECLIENT_API bool LegionsAC1DayColors();
ACECLIENT_API bool ClassicMovement();
ACECLIENT_API bool ClassicRendering();
ACECLIENT_API bool SupportsDesktopLumenGI();
void ApplyDesktopLumenGI();
ACECLIENT_API int32 LandscapeDrawRadius();
ACECLIENT_API void ToggleClassicRendering();
ACECLIENT_API bool StationaryMissileAttacks();
ACECLIENT_API float SoundGain(bool bAmbient);
/** Retail EnumIDMap 25000012; actual glyph atlases from the user's DAT on every platform. */
ACECLIENT_API uint32 ChatFontId();
/** Shared by plugin labels and editable controls; at most one config read per frame. */
ACECLIENT_API float PluginTextScale();
ACECLIENT_API float DesktopUIScale(FIntPoint ViewportSize, bool bVR, float WindowDPIScale = 1.f);
ACECLIENT_API void ApplyDesktopUIScale(FIntPoint ViewportSize, bool bVR, float WindowDPIScale = 1.f);
}
