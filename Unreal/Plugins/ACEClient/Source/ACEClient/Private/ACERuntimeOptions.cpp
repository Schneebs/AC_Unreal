#include "ACERuntimeOptions.h"
#include "Sky/ACELegionsEnvironment.h"
#include "ACEVisualStyle.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/App.h"
#include "HAL/IConsoleManager.h"
#include "Framework/Application/SlateApplication.h"
#include "Engine/UserInterfaceSettings.h"
#include "Engine/World.h"
#include "ACEEnvCellActor.h"
#include "ACEEffectLightSubsystem.h"
#include "ACEScriptComponent.h"
#include "ACELandblockActor.h"
#include "ACECharacterAppearanceComponent.h"
#include "ACEDatSubsystem.h"
#include "ACETerrainPresenterComponent.h"
#include "Dat/ACEWorldTextureMipProvider.h"
#include "Misc/CommandLine.h"
#include "Misc/Paths.h"
#include "UObject/UObjectIterator.h"
namespace ACERuntimeOptions
{
namespace
{
 uint64 SoundSettingsFrame=MAX_uint64;
 uint64 PluginTextSettingsFrame=MAX_uint64;
 float CachedPluginTextScale=1.f;
 float AmbientGain=1.f,EffectsGain=1.f;
 int32 AppliedDynamicLightingQuality=2;
 bool bUniformDungeonLighting=false;
 bool bEnhancedFacilityHub=false;
 bool bEnhancedMatchingAssets=false;
 bool bLegionsSky=false;
 bool bClassicMovement=false;
 bool bStationaryMissileAttacks=false;
 constexpr const TCHAR* Presentation = TEXT("ACE.Presentation");
 bool ReadGrassOption(const TCHAR* Key)
 {
  int32 Value=0;
  return GConfig && GConfig->GetInt(Presentation,Key,Value,GGameUserSettingsIni) && Value!=0;
 }
}
EVisualStyle SavedVisualStyle()
{
 int32 Style=INDEX_NONE;
 if(GConfig && GConfig->GetInt(Presentation,TEXT("VisualStyle"),Style,GGameUserSettingsIni) &&
  Style>=int32(EVisualStyle::AC1) && Style<=int32(EVisualStyle::Custom))
  return EVisualStyle(Style);
 // Existing profiles have independent controls. Custom preserves their settings
 // and keeps those controls available until the player explicitly selects a preset.
 return EVisualStyle::Custom;
}
bool ResolveEnhancedWorld(const TCHAR* CommandLine, bool bSaved)
{
 if(FParse::Param(CommandLine,TEXT("ACEStockWorld"))) return false;
 // Developer study flags predate the option; each one opts its run in.
 for(const TCHAR* Flag:{TEXT("ACEEnhancedWorld"),TEXT("ACEOutdoorGroundStudy"),TEXT("ACEOutdoorTreeRefinement"),
  TEXT("ACEWaterDepthStudy"),TEXT("ACEFauxWaterStudy"),TEXT("ACEFacilityMaterialPilot"),TEXT("ACEEnhancedMatchingAssets")})
  if(FParse::Param(CommandLine,Flag)) return true;
 // Test fixtures for the enhanced Facility, visual style and AC2 grass runs.
 FString Value;
 for(const TCHAR* Key:{TEXT("ACEFacilityDat="),TEXT("ACEExpectedVisualStyle="),TEXT("ACEAC2GrassDatDir=")})
  if(FParse::Value(CommandLine,Key,Value)) return true;
 return bSaved;
}
bool SavedEnhancedWorld() { return ReadGrassOption(TEXT("EnhancedWorld")); }
bool EnhancedWorld()
{
 // Read once: the visual style, ground and grass choices below are fixed for the session.
 static const bool bEnhanced=ResolveEnhancedWorld(FCommandLine::Get(),SavedEnhancedWorld());
 return bEnhanced;
}
void SaveEnhancedWorld(bool bEnabled)
{
 if(!GConfig) return;
 EnhancedWorld(); // Keep this session's value; the choice applies after restart.
 GConfig->SetInt(Presentation,TEXT("EnhancedWorld"),bEnabled ? 1 : 0,GGameUserSettingsIni);
 if(bEnabled)
 {
  // Switching the world on turns its parts on; each stays adjustable under Custom.
  GConfig->SetInt(Presentation,TEXT("VisualStyle"),int32(EVisualStyle::Custom),GGameUserSettingsIni);
  GConfig->SetInt(Presentation,TEXT("EnhancedOutdoorGround"),1,GGameUserSettingsIni);
  GConfig->SetInt(Presentation,TEXT("EnhancedTrees"),1,GGameUserSettingsIni);
  GConfig->SetInt(Presentation,TEXT("EnhancedWater"),1,GGameUserSettingsIni);
  Set(TEXT("EnhancedFacilityHub"),1.f);
  Set(TEXT("EnhancedMatchingAssets"),1.f);
 }
 GConfig->Flush(false,GGameUserSettingsIni);
}
EVisualStyle ActiveVisualStyle()
{
 // Without Enhanced world the client is stock: no AC2 preview and no Custom extras.
 static const EVisualStyle Style=EnhancedWorld() ? SavedVisualStyle() : EVisualStyle::AC1;
 return Style;
}
void SaveVisualStyle(EVisualStyle Style)
{
 if(!GConfig || Style<EVisualStyle::AC1 || Style>EVisualStyle::Custom) return;
 ActiveVisualStyle(); // Preserve the active session before writing its next choice.
 GConfig->SetInt(Presentation,TEXT("VisualStyle"),int32(Style),GGameUserSettingsIni);
 GConfig->Flush(false,GGameUserSettingsIni);
}
FString SavedLegionsDirectory()
{
 FString Directory;
 if(GConfig) GConfig->GetString(Presentation,TEXT("LegionsDatDirectory"),Directory,GGameUserSettingsIni);
 return Directory;
}
FString ActiveLegionsGrassDirectory()
{
 static const FString Directory=[]
 {
  if(ActiveVisualStyle()==EVisualStyle::AC1) return FString();
  FString LaunchDirectory;
  if(FParse::Value(FCommandLine::Get(),TEXT("ACEAC2GrassDatDir="),LaunchDirectory)) return LaunchDirectory;
  return ActiveVisualStyle()==EVisualStyle::AC2 || SavedLegionsGrass() ?
   SavedLegionsDirectory() : FString();
 }();
 return Directory;
}
void SaveLegionsDirectory(const FString& DirectoryOrFile)
{
 if(!GConfig) return;
 ActiveLegionsGrassDirectory();
 FString Directory=DirectoryOrFile.TrimStartAndEnd().TrimQuotes();
 FPaths::NormalizeDirectoryName(Directory);
 if(FPaths::GetCleanFilename(Directory).Equals(TEXT("portal.dat"),ESearchCase::IgnoreCase))
  Directory=FPaths::GetPath(Directory);
 if(Directory.IsEmpty()) return;
 GConfig->SetString(Presentation,TEXT("LegionsDatDirectory"),*FPaths::ConvertRelativePathToFull(Directory),GGameUserSettingsIni);
 GConfig->Flush(false,GGameUserSettingsIni);
}
bool CustomVisualsActive() { return ActiveVisualStyle()==EVisualStyle::Custom; }
bool SavedEnhancedOutdoorGround() { return ReadGrassOption(TEXT("EnhancedOutdoorGround")); }
bool SavedLegionsGrass() { return ReadGrassOption(TEXT("LegionsGrass")); }
bool EnhancedOutdoorGround()
{
 static const bool bEnhanced=CustomVisualsActive() && SavedEnhancedOutdoorGround();
 return bEnhanced;
}
void SaveCustomGrass(bool bEnhancedGround, bool bLegionsGrass)
{
 if(!GConfig) return;
 EnhancedOutdoorGround();
 ActiveLegionsGrassDirectory();
 GConfig->SetInt(Presentation,TEXT("EnhancedOutdoorGround"),bEnhancedGround ? 1 : 0,GGameUserSettingsIni);
 GConfig->SetInt(Presentation,TEXT("LegionsGrass"),bLegionsGrass ? 1 : 0,GGameUserSettingsIni);
 GConfig->Flush(false,GGameUserSettingsIni);
}
bool SavedEnhancedTrees() { return ReadGrassOption(TEXT("EnhancedTrees")); }
bool SavedEnhancedWater() { return ReadGrassOption(TEXT("EnhancedWater")); }
bool EnhancedTrees()
{
 static const bool bEnhanced=EnhancedTreesAndWaterAvailable() && CustomVisualsActive() && SavedEnhancedTrees();
 return bEnhanced;
}
bool EnhancedWater()
{
 static const bool bEnhanced=EnhancedTreesAndWaterAvailable() && CustomVisualsActive() && SavedEnhancedWater();
 return bEnhanced;
}
void SaveEnhancedPart(const TCHAR* Key, bool bEnabled)
{
 if(!GConfig) return;
 EnhancedTrees(); EnhancedWater(); // Keep this session's values; the choice applies after restart.
 GConfig->SetInt(Presentation,Key,bEnabled ? 1 : 0,GGameUserSettingsIni);
 GConfig->Flush(false,GGameUserSettingsIni);
}
int32 DynamicLightingQuality() { return AppliedDynamicLightingQuality; }
bool UniformDungeonLighting() { return bUniformDungeonLighting; }
bool EnhancedFacilityHub() { return bEnhancedFacilityHub; }
bool EnhancedMatchingAssets()
{
 // The material pilot launch flag carries the Hub treatment into every interior.
 static const bool bLaunchEnabled=FParse::Param(FCommandLine::Get(),TEXT("ACEEnhancedMatchingAssets"))
  || FParse::Param(FCommandLine::Get(),TEXT("ACEFacilityMaterialPilot"));
 return CustomVisualsActive() && (bLaunchEnabled || bEnhancedMatchingAssets);
}
bool LegionsSky()
{
 if(!EnhancedWorld()) return bLegionsSky; // stock option
 return ActiveVisualStyle()==EVisualStyle::AC2 || (CustomVisualsActive() && bLegionsSky);
}
bool ClassicMovement() { return bClassicMovement; }
bool StationaryMissileAttacks() { return bStationaryMissileAttacks; }
float Get(const TCHAR* Key)
{
 for (const auto& O : Values) if (FCString::Strcmp(O.Key,Key)==0) {
  float V=O.Default;
  if (GConfig && !GConfig->GetFloat(TEXT("ACE.Presentation"),Key,V,GGameUserSettingsIni))
  {
   if (FCString::Strcmp(Key,TEXT("FieldOfViewDegrees"))==0)
   {
    // Older builds stored a multiplier. Keep the preference without silently
    // interpreting an existing value of 1 as a one-degree field of view.
    float Legacy=1.f;
    if(GConfig->GetFloat(TEXT("ACE.Presentation"),TEXT("FieldOfView"),Legacy,GGameUserSettingsIni)) V=90.f*Legacy;
   }
   else if (FCString::Strcmp(Key,TEXT("LegionsGroundCover"))==0) V=Get(TEXT("LegionsGrass"));
   else if (FCString::Strcmp(Key,TEXT("ScreenBrightness"))==0)
   {
    // Old values were gamma, not an output multiplier. Preserve the neutral
    // point and the preferred direction without turning 2.2 into 220% gain.
    float Legacy=2.2f;
    if(GConfig->GetFloat(TEXT("ACE.Presentation"),TEXT("Brightness"),Legacy,GGameUserSettingsIni) && FMath::IsFinite(Legacy))
     V=Legacy<2.2f?FMath::GetMappedRangeValueClamped(FVector2D(1.6f,2.2f),FVector2D(.2f,1.f),Legacy)
      :FMath::GetMappedRangeValueClamped(FVector2D(2.2f,2.8f),FVector2D(1.f,2.f),Legacy);
   }
  }
  return FMath::IsFinite(V)?FMath::Clamp(V,O.Min,O.Max):O.Default;
 }
 return 1;
}
void Set(const TCHAR* Key,float Value)
{
 if (!FMath::IsFinite(Value)) return;
 if (FCString::Strcmp(Key,TEXT("DesktopUIScale"))==0) Value=FMath::RoundToFloat(Value*4.f)/4.f;
 SoundSettingsFrame=MAX_uint64;
 PluginTextSettingsFrame=MAX_uint64;
 for (const auto& O : Values) if (FCString::Strcmp(O.Key,Key)==0 && GConfig)
  GConfig->SetFloat(TEXT("ACE.Presentation"),Key,FMath::Clamp(Value,O.Min,O.Max),GGameUserSettingsIni);
}
void Apply()
{
 ACELegionsSky::RefreshEnvironment();
 bLegionsSky=Get(TEXT("LegionsSky"))>.5f;
 bClassicMovement=Get(TEXT("ClassicMovement"))>.5f;
 bStationaryMissileAttacks=Get(TEXT("StationaryMissileAttacks"))>.5f;
 // Windows/Linux apply this gain to the entire audio device after focus loss.
 // Our emitter gains alone cannot override Unreal's default background mute.
 const float BackgroundGain=Get(TEXT("ActiveSoundOnly"))>.5f?0.f:1.f;
 FApp::SetUnfocusedVolumeMultiplier(BackgroundGain);
 if(!FApp::HasFocus()) FApp::SetVolumeMultiplier(BackgroundGain);
 SoundSettingsFrame=MAX_uint64;
 PluginTextSettingsFrame=MAX_uint64;
 UACEWorldTextureMipProvider::RefreshQuality();
 for (TObjectIterator<UACETerrainPresenterComponent> It;It;++It)
  if (IsValid(*It) && It->GetWorld() && It->GetWorld()->IsGameWorld())
   It->ApplyLandscapeDrawRadius(FMath::RoundToInt(Get(TEXT("LandscapeRadius"))));
 const int32 LightingQuality=FMath::RoundToInt(Get(TEXT("DynamicLightingQuality")));
 if (auto* C=IConsoleManager::Get().FindConsoleVariable(TEXT("ace.FXLightBudget")))
  C->Set(FMath::RoundToInt(Get(TEXT("EffectLightLimit"))),ECVF_SetByGameSetting);
 const bool bUniform=(!EnhancedWorld() || CustomVisualsActive()) && Get(TEXT("UniformDungeonLighting"))>.5f;
 const bool bUniformChanged=bUniform!=bUniformDungeonLighting;
 if(bUniformChanged)
 {
  bUniformDungeonLighting=bUniform;
  for(TObjectIterator<UACEDatSubsystem> It;It;++It)
   if(IsValid(*It) && !It->IsTemplate()) It->RefreshDungeonLighting();
 }
 const bool bHub=CustomVisualsActive() && Get(TEXT("EnhancedFacilityHub"))>.5f;
 const bool bHubChanged=bHub!=bEnhancedFacilityHub;
 bEnhancedFacilityHub=bHub;
 const bool bPreviouslyMatching=EnhancedMatchingAssets();
 bEnhancedMatchingAssets=Get(TEXT("EnhancedMatchingAssets"))>.5f;
 const bool bMatchingChanged=bPreviouslyMatching!=EnhancedMatchingAssets();
 const bool bRefreshMatching=bMatchingChanged || (bUniformChanged && EnhancedMatchingAssets());
 if(bHubChanged || bMatchingChanged || (bUniformChanged && (bHub || EnhancedMatchingAssets())))
  for(TObjectIterator<UACECharacterAppearanceComponent> It;It;++It)
   if(IsValid(*It) && It->GetWorld() && It->GetWorld()->IsGameWorld())
   {
    It->RefreshFacilityDoorFinish(bHub);
    if (bMatchingChanged) It->RefreshMatchingWearables(EnhancedMatchingAssets());
   }
 if(AppliedDynamicLightingQuality!=LightingQuality || bUniformChanged || bHubChanged || bMatchingChanged)
 {
  AppliedDynamicLightingQuality=LightingQuality;
  // Loaded rooms do not tick. Refresh only on preference changes; newly
  // loaded rooms apply the same preference when creating their lights.
  for(TObjectIterator<AACEEnvCellActor> It;It;++It)
   if(IsValid(*It) && It->GetWorld() && It->GetWorld()->IsGameWorld())
   {
    It->RefreshLightingOptions();
    if (bHubChanged || (bUniformChanged && bHub)) It->RefreshFacilityHub(bHub);
    if (bRefreshMatching || (bHubChanged && EnhancedMatchingAssets())) It->RefreshMatchingRoomSurfaces();
    if (bRefreshMatching) It->RefreshMatchingFurniture(EnhancedMatchingAssets());
    if (bMatchingChanged) It->RefreshMatchingFixtureGlows();
   }
 }
 if (bMatchingChanged)
 {
  for (TObjectIterator<AACELandblockActor> It;It;++It)
   if (IsValid(*It) && It->GetWorld() && It->GetWorld()->IsGameWorld()) It->RefreshMatchingScenery();
  for (TObjectIterator<UACEEffectLightSubsystem> It;It;++It)
   if (IsValid(*It) && It->GetWorld() && It->GetWorld()->IsGameWorld()) It->InvalidateSelection();
  for (TObjectIterator<UACEScriptComponent> It;It;++It)
   if (IsValid(*It) && It->GetWorld() && It->GetWorld()->IsGameWorld()) It->RefreshMatchingOutdoorTorchGlow();
 }
 // Keep the existing neutral transfer function; brightness now adjusts the
 // final world image rather than bending gamma while leaving whites at full intensity.
 if (auto* C=IConsoleManager::Get().FindConsoleVariable(TEXT("r.TonemapperGamma"))) C->Set(2.2f,ECVF_SetByGameSetting);
 if (auto* C=IConsoleManager::Get().FindConsoleVariable(TEXT("ace.Display.Brightness"))) C->Set(Get(TEXT("ScreenBrightness")),ECVF_SetByGameSetting);
 if (auto* C=IConsoleManager::Get().FindConsoleVariable(TEXT("ace.Display.Contrast"))) C->Set(Get(TEXT("Contrast")),ECVF_SetByGameSetting);
 if (auto* C=IConsoleManager::Get().FindConsoleVariable(TEXT("r.MaxAnisotropy"))) C->Set(FMath::RoundToInt(Get(TEXT("Anisotropy"))),ECVF_SetByGameSetting);
 // Independent choices: any grass level with any anti-aliasing. Both switch live.
 // SetByCode outranks project settings; a console or launch-line value still wins (tests).
 if (auto* C=IConsoleManager::Get().FindConsoleVariable(TEXT("ace.Grass.Quality"))) C->Set(FMath::RoundToInt(Get(TEXT("GrassQuality"))),ECVF_SetByCode);
 static constexpr int32 AAMethods[]={4,2,1,0}; // TSR, TAA, FXAA, off
 // The default (TSR) is the engine's own; leave the cvar alone until a player picks another.
 static bool bAntiAliasingChosen=false;
 const int32 AntiAliasing=FMath::Clamp(FMath::RoundToInt(Get(TEXT("AntiAliasing"))),0,3);
 bAntiAliasingChosen|=AntiAliasing!=0;
 if (auto* C=bAntiAliasingChosen?IConsoleManager::Get().FindConsoleVariable(TEXT("r.AntiAliasingMethod")):nullptr)
  C->Set(AAMethods[AntiAliasing],ECVF_SetByCode);
 // Enhanced world post: light sharpening and half-resolution GTAO contact shadows.
 static bool bWorldPostApplied=false;
 if (EnhancedWorld() && !bWorldPostApplied)
 {
  bWorldPostApplied=true;
  for (const TPair<const TCHAR*,float>& V:{TPair<const TCHAR*,float>(TEXT("r.Tonemapper.Sharpen"),.5f),
   TPair<const TCHAR*,float>(TEXT("r.AmbientOcclusion.Method"),1.f),TPair<const TCHAR*,float>(TEXT("r.GTAO.Downsample"),1.f)})
   if (auto* C=IConsoleManager::Get().FindConsoleVariable(V.Key)) C->Set(V.Value,ECVF_SetByCode);
 }
 if (GConfig) GConfig->Flush(false,GGameUserSettingsIni);
}
float SoundGain(bool bAmbient)
{
 // Every live emitter asks for this gain each tick. Read the shared settings
 // once per frame, with immediate invalidation when the player moves a slider.
 if (SoundSettingsFrame!=GFrameCounter)
 {
  SoundSettingsFrame=GFrameCounter;
  const bool Muted=Get(TEXT("ActiveSoundOnly"))>.5f && FSlateApplication::IsInitialized() && !FSlateApplication::Get().IsActive();
  const float Master=Muted ? 0.f : Get(TEXT("MasterVolume"));
  AmbientGain=Master*Get(TEXT("AmbientVolume"));EffectsGain=Master*Get(TEXT("EffectsVolume"));
 }
 return bAmbient?AmbientGain:EffectsGain;
}
uint32 ChatFontId()
{
 // gmClient exposes these five faces/sizes; ChatInterface changes existing
 // lines too. Do not substitute platform fonts (Quest has no Windows fonts).
 static constexpr uint32 Fonts[5][5]={
  {0x40000026,0x40000027,0x40000028,0x4000002E,0x4000002F}, // Arial
  {0x4000001E,0x4000001A,0x4000001F,0x40000030,0x40000031}, // Courier New
  {0x40000002,0x40000000,0x40000001,0x40000004,0x40000005}, // Palatino Linotype
  {0x40000008,0x40000009,0x4000000A,0x4000000B,0x4000000C}, // Tahoma
  {0x4000002A,0x4000002B,0x40000032,0x4000002C,0x4000002D}  // Times New Roman
 };
 return Fonts[FMath::Clamp(FMath::RoundToInt(Get(TEXT("ChatFontFace"))),0,4)]
  [FMath::Clamp(FMath::RoundToInt(Get(TEXT("ChatFontSize"))),0,4)];
}
float PluginTextScale()
{
 if(PluginTextSettingsFrame!=GFrameCounter)
 {
  PluginTextSettingsFrame=GFrameCounter;
  CachedPluginTextScale=Get(TEXT("PluginTextScale"));
 }
 return CachedPluginTextScale;
}
float DesktopUIScale(FIntPoint Size,bool bVR,float WindowDPIScale)
{
 if (bVR || Size.X<=0 || Size.Y<=0) return 1.f;
 // A small/unsupported display mode must still expose the complete interface
 // so Escape -> Options can recover it. Do not persist this emergency scale.
 const float MinimumFit=FMath::Min(Size.X/800.f,Size.Y/600.f);
 if (MinimumFit<1.f) return FMath::Max(.01f,MinimumFit);
 // Whole quarter steps, with room for the complete native 800x600 interface.
 const float Fit=FMath::Max(1.f,FMath::FloorToFloat(FMath::Min(Size.X/800.f,Size.Y/600.f)*4.f)/4.f);
 // SGameLayerManager cancels the window's native DPI. Include it here once
 // so all retail chrome, content and hit targets share the Windows scale.
 const float NativeScale=FMath::IsFinite(WindowDPIScale)?FMath::Clamp(WindowDPIScale,.5f,8.f):1.f;
 return FMath::Min(FMath::RoundToFloat(Get(TEXT("DesktopUIScale"))*4.f)/4.f*NativeScale,Fit);
}
void ApplyDesktopUIScale(FIntPoint Size,bool bVR,float WindowDPIScale)
{
 // Slate applies this once to the whole viewport, including child controls,
 // text rasterization and input coordinates. VR surfaces have their own scale.
 GetMutableDefault<UUserInterfaceSettings>()->ApplicationScale=DesktopUIScale(Size,bVR,WindowDPIScale);
}
}
