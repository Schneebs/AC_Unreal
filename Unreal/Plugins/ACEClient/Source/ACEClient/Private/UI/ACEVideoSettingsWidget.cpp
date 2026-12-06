#include "UI/ACEVideoSettingsWidget.h"
#include "Sky/ACELegionsSky.h"
#include "ACEOutdoorVegetation.h"
#include "ACEVisualStyle.h"
#include "Async/Async.h"
#include "Components/Button.h"
#include "ACEHoverTooltipWidget.h"
#include "ACECameraSettings.h"
#include "ACEScreenshotSettings.h"
#include "Components/EditableTextBox.h"
#include "ACERuntimeOptions.h"
#include "ACEClientSubsystem.h"
#include "ACEPlayerController.h"
#include "ACEDesktopDisplay.h"
#include "ACECharacterOptions.h"
#include "Components/ScrollBox.h"
#include "Engine/GameInstance.h"
#include "UI/ACERetailTextBlock.h"
#include "UI/ACEUICanvasWidget.h"
#include "UI/ACEUIResourceResolver.h"
#include "Blueprint/WidgetTree.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Components/HorizontalBox.h"
#include "Components/HorizontalBoxSlot.h"
#include "Components/SizeBox.h"
#include "Components/TextBlock.h"
#include "Components/Image.h"
#include "UI/ACERetailComboBoxString.h"
#include "Components/CheckBox.h"
#include "Components/Slider.h"
#include "Engine/Texture2D.h"
#include "GameFramework/GameUserSettings.h"
#include "Styling/CoreStyle.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/Paths.h"
#include "Personal/PersonalOptionCheckBox.h"
#include "Personal/PersonalFarTerrain.h"
#include "Personal/PersonalSkyHorizon.h"
#include "Personal/PersonalSliderLabel.h" // personal: far-scenery
#include "Brushes/SlateRoundedBoxBrush.h"
#include "Framework/Application/SlateApplication.h"
#if PLATFORM_WINDOWS
#include "Windows/WindowsHWrapper.h"
#include <shobjidl.h>
#elif PLATFORM_LINUX
#include <SDL3/SDL.h>
#endif

namespace
{
bool SavedFarTerrainCheck(const FString& Key)
{
 // Legacy profiles used a zero radius to disable terrain.
 return Key == PersonalFarTerrain::OptionKey ? PersonalFarTerrain::IsOn() : ACERuntimeOptions::Get(*Key) > .5f;
}
}

TSharedRef<SWidget> UACEVideoSettingsWidget::RebuildWidget()
{
 if (Resolution) return Super::RebuildWidget();
 auto* Canvas = GetTypedOuter<UACEUICanvasWidget>();
 auto* Resources = Canvas ? Canvas->GetResourceResolver() : nullptr;
 auto Brush = [Resources](uint32 Did, FVector2D Size, bool bBorder = false)
 {
  FSlateBrush B; B.SetResourceObject(Resources ? Resources->ResolveTexture(Did) : nullptr);
  B.ImageSize=Size; B.DrawAs=bBorder ? ESlateBrushDrawType::Box : ESlateBrushDrawType::Image;
  if (bBorder) B.Margin=FMargin(2.f/Size.X,2.f/Size.Y);
  return B;
 };
 auto* Box=WidgetTree->ConstructWidget<UVerticalBox>();
 Scroll=WidgetTree->ConstructWidget<UScrollBox>(); Scroll->SetScrollBarVisibility(ESlateVisibility::Collapsed); Scroll->SetAllowOverscroll(false); Scroll->SetAnimateWheelScrolling(true); Scroll->AddChild(Box); WidgetTree->RootWidget=Scroll;
 auto Label=[&](const TCHAR* Text, int32 Size=8)
 {
  auto* L=WidgetTree->ConstructWidget<UACERetailTextBlock>();
  L->SetText(FText::FromString(Text)); L->SetFont(FCoreStyle::GetDefaultFontStyle(TEXT("Regular"),Size));
  L->SetColorAndOpacity(FLinearColor::White); return L;
 };
 auto Fixed=[&](UWidget* Widget,float W,float H)
 {
  auto* S=WidgetTree->ConstructWidget<USizeBox>(); S->SetWidthOverride(W); S->SetHeightOverride(H); S->SetContent(Widget); return S;
 };
 auto Section=[&](const TCHAR* Name)
 {
  auto* Divider=WidgetTree->ConstructWidget<UImage>(); Divider->SetBrush(Brush(0x060012C5,FVector2D(292,8)));
  Box->AddChild(Fixed(Divider,272,8));
  auto* Title=Label(Name); Title->SetColorAndOpacity(FLinearColor::Yellow); Box->AddChild(Fixed(Title,272,22));
 };
 auto Row=[&](const TCHAR* Name,UWidget* Widget,float Height=20.f)
 {
  auto* R=WidgetTree->ConstructWidget<UHorizontalBox>();
  auto* Caption=Label(Name); Caption->SetJustification(ETextJustify::Right);
  R->AddChildToHorizontalBox(Fixed(Caption,130,14))->SetVerticalAlignment(VAlign_Center);
  R->AddChildToHorizontalBox(Fixed(Widget,120,18))->SetVerticalAlignment(VAlign_Center);
  Box->AddChild(Fixed(R,272,Height));
 };
 auto Combo=[&](const TCHAR* Name)
 {
  auto* C=WidgetTree->ConstructWidget<UACERetailComboBoxString>();
  FButtonStyle Button;
  const auto Background=Brush(0x060012B3,FVector2D(103,18),true);
  Button.SetNormal(Background).SetHovered(Background).SetPressed(Background);
  Button.SetNormalPadding(FMargin(0)).SetPressedPadding(FMargin(0));
  FComboBoxStyle Style=C->GetWidgetStyle();
  Style.ComboButtonStyle.SetButtonStyle(Button).SetDownArrowImage(Brush(0x060012B1,FVector2D(17,19)))
   .SetDownArrowPadding(FMargin(0)).SetContentPadding(FMargin(2,0,0,0)).SetMenuBorderBrush(Background).SetMenuBorderPadding(FMargin(2));
  C->SetWidgetStyle(Style); C->SetContentPadding(FMargin(0));
  auto Items=C->GetItemStyle();
  const auto Selected=Brush(0x060012B4,FVector2D(103,18),true);
  Items.SetEvenRowBackgroundBrush(Background).SetOddRowBackgroundBrush(Background)
   .SetEvenRowBackgroundHoveredBrush(Selected).SetOddRowBackgroundHoveredBrush(Selected)
   .SetActiveBrush(Selected).SetActiveHoveredBrush(Selected).SetInactiveBrush(Selected).SetInactiveHoveredBrush(Selected)
   .SetSelectorFocusedBrush(Selected).SetTextColor(FLinearColor::White).SetSelectedTextColor(FLinearColor::White);
  C->SetItemStyle(Items); C->OnGenerateWidgetEvent.BindDynamic(this,&UACEVideoSettingsWidget::GenerateOption);
  Row(Name,C); return C;
 };
 FSliderStyle RuntimeSlider;
 RuntimeSlider.SetNormalBarImage(Brush(0x06001285,FVector2D(120,12))).SetHoveredBarImage(RuntimeSlider.NormalBarImage).SetDisabledBarImage(RuntimeSlider.NormalBarImage)
  .SetNormalThumbImage(Brush(0x06001286,FVector2D(7,12))).SetHoveredThumbImage(RuntimeSlider.NormalThumbImage).SetDisabledThumbImage(RuntimeSlider.NormalThumbImage).SetBarThickness(4);
 FCheckBoxStyle RoundToggle;
 RoundToggle.SetUncheckedImage(Brush(0x06004D15,FVector2D(13,13))).SetUncheckedHoveredImage(RoundToggle.UncheckedImage).SetUncheckedPressedImage(Brush(0x06004D16,FVector2D(13,13)))
  .SetCheckedImage(Brush(0x06004D17,FVector2D(13,13))).SetCheckedHoveredImage(RoundToggle.CheckedImage).SetCheckedPressedImage(Brush(0x06004D18,FVector2D(13,13)));
 auto AddValue = [&](const TCHAR* Key) {
  // Resolve by key: adding a command-only option must not shift UI controls.
  const ACERuntimeOptions::FOption* Option=nullptr;
  for (const auto& Candidate:ACERuntimeOptions::Values)
   if (FCString::Strcmp(Candidate.Key,Key)==0) {Option=&Candidate;break;}
  if (!ensureMsgf(Option,TEXT("Unknown presentation option: %s"),Key)) return;
  const auto& O=*Option;
  auto* V=WidgetTree->ConstructWidget<USlider>(USlider::StaticClass(),O.Key); V->SetWidgetStyle(RuntimeSlider); V->SetMinValue(O.Min); V->SetMaxValue(O.Max); V->SetStepSize(.01f);
  V->SetValue(ACERuntimeOptions::Get(O.Key)); ValueSliders.Add(O.Key,V); Row(O.Label,V);
  if (FCString::Strcmp(O.Key,TEXT("FieldOfViewDegrees"))==0)
  {
   V->SetStepSize(1.f); V->OnValueChanged.AddDynamic(this,&UACEVideoSettingsWidget::ChangeFieldOfView);
   FieldOfViewLabel=Label(TEXT(""),7); FieldOfViewLabel->SetJustification(ETextJustify::Right);
   Box->AddChild(Fixed(FieldOfViewLabel,250,14)); ChangeFieldOfView(V->GetValue());
  }
 };
 Section(TEXT("Sound Options"));
 for (const TCHAR* Key:{TEXT("MasterVolume"),TEXT("EffectsVolume"),TEXT("AmbientVolume")}) AddValue(Key);
 BackgroundAudio=WidgetTree->ConstructWidget<UCheckBox>(UCheckBox::StaticClass(),TEXT("BackgroundAudio"));
 BackgroundAudio->SetWidgetStyle(RoundToggle); BackgroundAudio->SetContent(Label(TEXT("Play Audio in Background")));
 BackgroundAudio->SetToolTipText(FText::FromString(TEXT("Keep game sounds audible while using another application.")));
 Box->AddChild(Fixed(BackgroundAudio,272,20));
 Section(TEXT("Camera Options"));
 for (const TCHAR* Key:{TEXT("CameraStiffness"),TEXT("CameraAdjustment"),TEXT("PersonalCameraHeight"),TEXT("FieldOfViewDegrees")}) AddValue(Key); // personal: camera
 Box->AddChild(Fixed(UPersonalOptionCheckBox::Make(WidgetTree,RoundToggle,Label(TEXT("Save Camera Position")),TEXT("PersonalCameraSave"),TEXT("Keep the camera distance and pitch between sessions. Changes apply and save immediately.")),272,20)); // personal: camera
 Box->AddChild(Fixed(UPersonalOptionCheckBox::Make(WidgetTree,RoundToggle,Label(TEXT("Free Camera Restriction")),TEXT("PersonalCameraFree"),TEXT("Zoom out to the same distance at every camera angle. Off keeps the limit that depends on the camera angle. Changes apply and save immediately.")),272,20)); // personal: camera
 CameraAlignToSlope=WidgetTree->ConstructWidget<UCheckBox>(UCheckBox::StaticClass(),TEXT("CameraAlignToSlope"));
 CameraAlignToSlope->SetWidgetStyle(RoundToggle); CameraAlignToSlope->SetContent(Label(TEXT("Align camera to slope"))); Box->AddChild(Fixed(CameraAlignToSlope,272,20));
 Section(TEXT("Graphics Options"));
 EnhancedWorld=WidgetTree->ConstructWidget<UCheckBox>(UCheckBox::StaticClass(),TEXT("EnhancedWorld"));
 EnhancedWorld->SetWidgetStyle(RoundToggle);
 EnhancedWorld->SetContent(Label(TEXT("Enhanced world")));
 Box->AddChild(Fixed(EnhancedWorld,272,20));
 EnhancedWorld->OnCheckStateChanged.AddDynamic(this,&UACEVideoSettingsWidget::ChangeEnhancedWorld);
 UACEHoverTooltipWidget::SetWidgetTooltip(EnhancedWorld,FText::FromString(TEXT("Turns on the enhanced look: terrain and grass, sky grading, Facility Hub interiors and matching furniture. Pick the parts below. Off shows the standard client. Saved immediately; restart to apply.")));
 VisualStyle=Combo(TEXT("Visual style"));
 VisualStyle->Rename(TEXT("VisualStyle"));
 VisualStyle->AddOption(TEXT("AC1"));
 VisualStyle->AddOption(TEXT("AC2 Preview"));
 VisualStyle->AddOption(TEXT("Custom"));
 VisualStyle->OnSelectionChanged.AddDynamic(this,&UACEVideoSettingsWidget::ChangeVisualStyle);
 // The parts of Enhanced world sit indented under it and grey out while it is off.
 auto IndentLast=[&]
 {
  UWidget* Last=Box->GetChildAt(Box->GetChildrenCount()-1);
  if(auto* Size=Cast<USizeBox>(Last)) Size->SetWidthOverride(256);
  if(auto* Slot=Cast<UVerticalBoxSlot>(Last->Slot)) Slot->SetPadding(FMargin(16,0,0,0));
 };
 auto AddGrassCheck=[&](const TCHAR* Name,const TCHAR* Caption)
 {
  auto* Check=WidgetTree->ConstructWidget<UCheckBox>(UCheckBox::StaticClass(),FName(Name));
  Check->SetWidgetStyle(RoundToggle);
  Check->SetContent(Label(Caption));
  Box->AddChild(Fixed(Check,272,20));
  Check->OnCheckStateChanged.AddDynamic(this,&UACEVideoSettingsWidget::ChangeCustomGrass);
  IndentLast();
  return Check;
 };
 EnhancedOutdoorGround=AddGrassCheck(TEXT("EnhancedOutdoorGround"),TEXT("Terrain and grass"));
 LegionsGrass=AddGrassCheck(TEXT("LegionsGrass"),TEXT("Use imported AC2 grass"));
 auto AddPartCheck=[&](const TCHAR* Name,const TCHAR* Caption,const TCHAR* Hint)
 {
  auto* Check=WidgetTree->ConstructWidget<UCheckBox>(UCheckBox::StaticClass(),FName(Name));
  Check->SetWidgetStyle(RoundToggle);
  Check->SetContent(Label(Caption));
  Box->AddChild(Fixed(Check,272,20));
  IndentLast();
  UACEHoverTooltipWidget::SetWidgetTooltip(Check,FText::FromString(Hint));
  return Check;
 };
 EnhancedTrees=AddPartCheck(TEXT("EnhancedTrees"),TEXT("Trees"),TEXT("Refined outdoor trees and bushes. Restart to apply. Editor builds only for now."));
 EnhancedTrees->OnCheckStateChanged.AddDynamic(this,&UACEVideoSettingsWidget::ChangeEnhancedTrees);
 EnhancedWater=AddPartCheck(TEXT("EnhancedWater"),TEXT("Water"),TEXT("Water with depth and shorelines. Restart to apply. Editor builds only for now."));
 EnhancedWater->OnCheckStateChanged.AddDynamic(this,&UACEVideoSettingsWidget::ChangeEnhancedWater);
 EnhancedFacilityHub=WidgetTree->ConstructWidget<UCheckBox>(UCheckBox::StaticClass(),TEXT("EnhancedFacilityHub"));
 EnhancedFacilityHub->SetWidgetStyle(RoundToggle);
 EnhancedFacilityHub->SetContent(Label(TEXT("Facility Hub interiors")));
 Box->AddChild(Fixed(EnhancedFacilityHub,272,20));
 IndentLast();
 EnhancedFacilityHub->OnCheckStateChanged.AddDynamic(this,&UACEVideoSettingsWidget::ChangeEnhancedFacilityHub);
 UACEHoverTooltipWidget::SetWidgetTooltip(EnhancedFacilityHub,FText::FromString(TEXT("Bring out stone and wood grain and extend sconce light throughout the Facility Hub. For torch shadows use Full dynamic lights and turn off uniform dungeon lighting.")));
 EnhancedMatchingAssets=WidgetTree->ConstructWidget<UCheckBox>(UCheckBox::StaticClass(),TEXT("EnhancedMatchingAssets"));
 EnhancedMatchingAssets->SetWidgetStyle(RoundToggle);
 EnhancedMatchingAssets->SetContent(Label(TEXT("Matching furniture and surfaces")));
 Box->AddChild(Fixed(EnhancedMatchingAssets,272,20));
 IndentLast();
 EnhancedMatchingAssets->OnCheckStateChanged.AddDynamic(this,&UACEVideoSettingsWidget::ChangeEnhancedMatchingAssets);
 UACEHoverTooltipWidget::SetWidgetTooltip(EnhancedMatchingAssets,FText::FromString(TEXT("Use the enhanced finish on supported furniture and world surfaces wherever their stock artwork appears.")));
 VisualStyleStatus=Label(TEXT(""));
 VisualStyleStatus->SetAutoWrapText(true);
 Box->AddChild(Fixed(VisualStyleStatus,272,32));
 DesktopScale=Combo(TEXT("Desktop UI scale"));
 DesktopScale->Rename(TEXT("DesktopUIScale"));
 for(int32 Percent=100;Percent<=300;Percent+=25) DesktopScale->AddOption(FString::Printf(TEXT("%d%%"),Percent));
 UACEHoverTooltipWidget::SetWidgetTooltip(DesktopScale, FText::FromString(TEXT("Scales the desktop interface in 25% steps. Limited to fit the window; VR uses its own panel scale. 200% and 300% give whole-pixel enlargement of native artwork.")));
 ConstrainUIWindows=WidgetTree->ConstructWidget<UCheckBox>(UCheckBox::StaticClass(),TEXT("ConstrainUIWindows"));
 ConstrainUIWindows->SetWidgetStyle(RoundToggle);ConstrainUIWindows->SetContent(Label(TEXT("Keep UI windows on screen")));Box->AddChild(Fixed(ConstrainUIWindows,272,20));
 UACEHoverTooltipWidget::SetWidgetTooltip(ConstrainUIWindows,FText::FromString(TEXT("Keep game and plugin windows inside the game interface. Turn off to allow dragging windows beyond its edges. Apply to bring offscreen windows back into view.")));
 CursorScale=WidgetTree->ConstructWidget<USlider>(USlider::StaticClass(),TEXT("CursorScale"));
 CursorScale->SetWidgetStyle(RuntimeSlider); CursorScale->SetMinValue(.5f); CursorScale->SetMaxValue(3.f); CursorScale->SetStepSize(.25f); CursorScale->MouseUsesStep=true;
 CursorScale->OnValueChanged.AddDynamic(this,&UACEVideoSettingsWidget::ChangeCursorScale);
 Row(TEXT("Cursor size"),CursorScale);
 CursorScaleLabel=Label(TEXT("100%")); CursorScaleLabel->SetJustification(ETextJustify::Right); Box->AddChild(Fixed(CursorScaleLabel,250,14));
 UACEHoverTooltipWidget::SetWidgetTooltip(CursorScale, FText::FromString(TEXT("50% to 300% in 25% steps. Previews and saves immediately, including move, resize, and targeting pointers.")));
 ObjectGlow=WidgetTree->ConstructWidget<UCheckBox>(UCheckBox::StaticClass(),TEXT("ObjectGlow"));
 ObjectGlow->SetWidgetStyle(RoundToggle); ObjectGlow->SetContent(Label(TEXT("Custom object highlighting"))); Box->AddChild(Fixed(ObjectGlow,272,20));
 ObjectGlow->OnCheckStateChanged.AddDynamic(this,&UACEVideoSettingsWidget::ChangeObjectGlow);
 UACEHoverTooltipWidget::SetWidgetTooltip(ObjectGlow,FText::FromString(TEXT("Glow on selected and hovered objects, including your own character. Turn off to remove the custom glow in desktop and VR. Selection and interaction still work. Changes apply and save immediately.")));
 UniformDungeonLighting=WidgetTree->ConstructWidget<UCheckBox>(UCheckBox::StaticClass(),TEXT("UniformDungeonLighting"));
 UniformDungeonLighting->SetWidgetStyle(RoundToggle); UniformDungeonLighting->SetContent(Label(TEXT("Uniform dungeon lighting"))); Box->AddChild(Fixed(UniformDungeonLighting,272,20));
 UniformDungeonLighting->OnCheckStateChanged.AddDynamic(this,&UACEVideoSettingsWidget::ChangeUniformDungeonLighting);
 UACEHoverTooltipWidget::SetWidgetTooltip(UniformDungeonLighting,FText::FromString(TEXT("Light enclosed dungeon rooms, objects, and characters evenly. Turn off for torchlight and shadows. Changes apply and save immediately.")));
 LegionsDirectory=WidgetTree->ConstructWidget<UEditableTextBox>(UEditableTextBox::StaticClass(),TEXT("LegionsDatPath"));
 const FLinearColor Bronze(.37f,.23f,.085f), Gold(.78f,.53f,.16f);
 const FSlateRoundedBoxBrush Field(FLinearColor(.018f,.014f,.01f),1.f,Bronze,1.f);
 const FSlateRoundedBoxBrush Focus(FLinearColor(.035f,.026f,.015f),1.f,Gold,1.f);
 auto PathStyle=LegionsDirectory->GetWidgetStyle();
 PathStyle.SetTextStyle(FTextBlockStyle(PathStyle.TextStyle).SetFont(FCoreStyle::GetDefaultFontStyle(TEXT("Regular"),9)))
  .SetBackgroundImageNormal(Field).SetBackgroundImageHovered(Focus).SetBackgroundImageFocused(Focus)
  .SetForegroundColor(FLinearColor::White).SetFocusedForegroundColor(FLinearColor::White).SetPadding(FMargin(5,2));
 LegionsDirectory->SetWidgetStyle(PathStyle);
 LegionsDirectory->SetHintText(FText::FromString(TEXT("Legions folder or portal.dat")));
 auto* ImportRow=WidgetTree->ConstructWidget<UHorizontalBox>();
 auto* PathSlot=ImportRow->AddChildToHorizontalBox(LegionsDirectory);
 PathSlot->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
 auto AddImportButton=[&](const TCHAR* Caption,const TCHAR* Name,float Width)
 {
  auto* Button=WidgetTree->ConstructWidget<UButton>(UButton::StaticClass(),Name);
  FButtonStyle Style;
  Style.SetNormal(FSlateRoundedBoxBrush(FLinearColor(.12f,.018f,.009f),1.f,Bronze,1.f))
   .SetHovered(FSlateRoundedBoxBrush(FLinearColor(.21f,.032f,.014f),1.f,Gold,1.f))
   .SetPressed(Field).SetNormalPadding(FMargin(1)).SetPressedPadding(FMargin(1));
  Button->SetStyle(Style); Button->SetContent(Label(Caption));
  ImportRow->AddChildToHorizontalBox(Fixed(Button,Width,22))->SetPadding(FMargin(3,0,0,0));
  return Button;
 };
#if PLATFORM_WINDOWS || PLATFORM_LINUX
 LegionsBrowse=AddImportButton(TEXT("Browse…"),TEXT("BrowseLegionsDat"),54);
 LegionsBrowse->OnClicked.AddDynamic(this,&UACEVideoSettingsWidget::BrowseLegionsDat);
#endif
 LegionsImport=AddImportButton(TEXT("Import"),TEXT("ImportLegionsDat"),47);
 LegionsImport->OnClicked.AddDynamic(this,&UACEVideoSettingsWidget::ImportLegionsSky);
 Box->AddChild(Fixed(ImportRow,272,22));
 LegionsStatus=Label(TEXT("")); LegionsStatus->SetAutoWrapText(true); Box->AddChild(LegionsStatus);
 LegionsSky=WidgetTree->ConstructWidget<UCheckBox>(UCheckBox::StaticClass(),TEXT("LegionsSky"));
 LegionsSky->SetWidgetStyle(RoundToggle);
 LegionsSky->SetContent(Label(TEXT("Use imported AC2 sky")));
 UACEHoverTooltipWidget::SetWidgetTooltip(LegionsSky,FText::FromString(TEXT("Show the Legions sky outdoors with AC1 weather and sun and moon positions for your server’s time of day.")));
 Box->AddChild(Fixed(LegionsSky,272,20));
 LegionsSky->OnCheckStateChanged.AddDynamic(this,&UACEVideoSettingsWidget::ChangeLegionsSky);
 auto ArtworkToggle=[&](const TCHAR* Key,const TCHAR* Caption,const TCHAR* Hint)
 {
  auto* Toggle=WidgetTree->ConstructWidget<UCheckBox>(UCheckBox::StaticClass(),FName(Key));
  Toggle->SetWidgetStyle(RoundToggle);
  Toggle->SetContent(Label(Caption));
  UACEHoverTooltipWidget::SetWidgetTooltip(Toggle,FText::FromString(Hint));
  Box->AddChild(Fixed(Toggle,272,20));
  Toggle->OnCheckStateChanged.AddDynamic(this,&UACEVideoSettingsWidget::ChangeLegionsEnvironment);
  LegionsEnvironmentChecks.Add(Key,Toggle);
 };
 ArtworkToggle(TEXT("LegionsGround"),TEXT("AC2 ground textures"),TEXT("Use matching AC2 ground and road textures. Other surfaces keep their AC1 artwork."));
 ArtworkToggle(TEXT("LegionsGrass"),TEXT("AC2 grass textures"),TEXT("Use Legions grass on grassy terrain."));
 ArtworkToggle(TEXT("LegionsGroundCover"),TEXT("AC2 interactive grass"),TEXT("Draw grass tufts outdoors that bend as you walk through them."));
 ArtworkToggle(TEXT("LegionsBoulders"),TEXT("AC2 boulder textures"),TEXT("Use Legions stone textures on matching outdoor boulders."));
 ArtworkToggle(TEXT("LegionsTrees"),TEXT("AC2 tree models"),TEXT("Replace supported outdoor tree models and their bark and leaves."));
 ShowFrameRate=WidgetTree->ConstructWidget<UCheckBox>(UCheckBox::StaticClass(),TEXT("ShowFrameRate"));
 ShowFrameRate->SetWidgetStyle(RoundToggle);ShowFrameRate->SetContent(Label(TEXT("Show FPS overlay")));Box->AddChild(Fixed(ShowFrameRate,272,20));
 auto AddFarTerrainCheck = [&](const TCHAR* Key, const TCHAR* Caption, const TCHAR* Tooltip)
 {
  auto* Check = WidgetTree->ConstructWidget<UCheckBox>(UCheckBox::StaticClass(), Key);
  Check->SetWidgetStyle(RoundToggle);
  Check->SetContent(Label(Caption));
  UACEHoverTooltipWidget::SetWidgetTooltip(Check, FText::FromString(Tooltip));
  Box->AddChild(Fixed(Check,272,20));
  FarTerrainChecks.Add(Key,Check);
 };
 AddFarTerrainCheck(TEXT("PersonalFarTerrain"), TEXT("Far Terrain"), TEXT("Draw low-detail terrain past the loaded landblocks, out to Far Terrain Radius. Use Apply to update the terrain and its dependent options."));
 AddValue(TEXT("PersonalFarTerrainRadius")); ValueSliders[TEXT("PersonalFarTerrainRadius")]->SetStepSize(1.f); // personal: far-terrain
 Box->AddChild(Fixed(UPersonalSliderLabel::Make(WidgetTree,ValueSliders[TEXT("PersonalFarTerrainRadius")],Label(TEXT(""),7),TEXT("landblocks")),250,14)); // personal: far-terrain
 AddFarTerrainCheck(TEXT("PersonalFarScenery"), TEXT("Far Terrain Objects"), TEXT("Draw trees, rocks, buildings and other objects past the landblocks where they are drawn today, out to Far Terrain Objects Radius. Needs Far Terrain."));
 AddValue(TEXT("PersonalFarSceneryRadius")); ValueSliders[TEXT("PersonalFarSceneryRadius")]->SetStepSize(1.f); // personal: far-scenery
 Box->AddChild(Fixed(UPersonalSliderLabel::Make(WidgetTree,ValueSliders[TEXT("PersonalFarSceneryRadius")],Label(TEXT(""),7),TEXT("landblocks")),250,14)); // personal: far-scenery
 AddValue(TEXT("PersonalMaxFogDistance")); ValueSliders[TEXT("PersonalMaxFogDistance")]->SetStepSize(1.f); // personal: fog-distance
 Box->AddChild(Fixed(UPersonalSliderLabel::Make(WidgetTree,ValueSliders[TEXT("PersonalMaxFogDistance")],Label(TEXT(""),7),TEXT("landblocks")),250,14)); // personal: fog-distance
 AddFarTerrainCheck(TEXT("PersonalFarSceneryFog"), TEXT("Hide Far Terrain with Fog"), TEXT("Draw no far terrain objects past the fog end. Off keeps them as a skyline in fog and at night."));
 AddFarTerrainCheck(TEXT("PersonalFarWindows"), TEXT("Far Terrain Rooms"), TEXT("Show the rooms behind the windows and other openings of far buildings, with their lights at night, and close far doors with dark panels. Needs Far Terrain Objects."));
 AddFarTerrainCheck(TEXT("PersonalFarTerrainTextures"), TEXT("Far Terrain Textures"), TEXT("Draw the far terrain within about 2.7 km with the terrain textures. Off leaves it at flat colors. Needs Far Terrain."));
 AddFarTerrainCheck(TEXT("PersonalSkyHorizon"), TEXT("Far Terrain Horizon"), TEXT("Continue the night sky below eye level, down to the far terrain. Removes the bright strip at the horizon from sunset to dawn. Needs Far Terrain."));
 Resolution=Combo(TEXT("Resolution")); Resolution->Rename(TEXT("DisplayResolution"));
 Resolution->OnOpening.AddDynamic(this,&UACEVideoSettingsWidget::RefreshResolutions);
 UACEHoverTooltipWidget::SetWidgetTooltip(Resolution,FText::FromString(TEXT("Resolution for fullscreen and windowed modes. Borderless fills the desktop at its native resolution.")));
 WindowMode=Combo(TEXT("Display")); WindowMode->Rename(TEXT("DisplayMode")); for(const TCHAR* S:{TEXT("Fullscreen"),TEXT("Borderless"),TEXT("Windowed")})WindowMode->AddOption(S);
 FrameLimit=Combo(TEXT("Frame limit")); for(const TCHAR* S:{TEXT("Unlimited"),TEXT("30"),TEXT("60"),TEXT("120"),TEXT("144"),TEXT("240")})FrameLimit->AddOption(S);
 VSync=WidgetTree->ConstructWidget<UCheckBox>();
 FCheckBoxStyle Toggle;
 Toggle.SetUncheckedImage(Brush(0x06004D15,FVector2D(13,13))).SetUncheckedHoveredImage(Brush(0x06004D15,FVector2D(13,13)))
  .SetUncheckedPressedImage(Brush(0x06004D16,FVector2D(13,13))).SetCheckedImage(Brush(0x06004D17,FVector2D(13,13)))
  .SetCheckedHoveredImage(Brush(0x06004D17,FVector2D(13,13))).SetCheckedPressedImage(Brush(0x06004D18,FVector2D(13,13)))
  .SetPadding(FMargin(3,0));
 VSync->SetWidgetStyle(Toggle); VSync->SetContent(Label(TEXT("Sync with Refresh Rate"))); Box->AddChild(Fixed(VSync,272,20));
 AddValue(TEXT("ScreenBrightness"));
 auto* Brightness=ValueSliders[TEXT("ScreenBrightness")].Get();
 Brightness->OnValueChanged.AddDynamic(this,&UACEVideoSettingsWidget::ChangeScreenBrightness);
 ScreenBrightnessLabel=Label(TEXT(""),7); ScreenBrightnessLabel->SetJustification(ETextJustify::Right);
 Box->AddChild(Fixed(ScreenBrightnessLabel,250,14));
 UACEHoverTooltipWidget::SetWidgetTooltip(Brightness,FText::FromString(TEXT("Dims or brightens the world, including glowing effects. 100% is neutral. Changes save immediately.")));
 AddValue(TEXT("Contrast"));
 auto* Contrast=ValueSliders[TEXT("Contrast")].Get();
 Contrast->OnValueChanged.AddDynamic(this,&UACEVideoSettingsWidget::ChangeScreenContrast);
 ScreenContrastLabel=Label(TEXT(""),7); ScreenContrastLabel->SetJustification(ETextJustify::Right);
 Box->AddChild(Fixed(ScreenContrastLabel,250,14));
 UACEHoverTooltipWidget::SetWidgetTooltip(Contrast,FText::FromString(TEXT("Adjusts the difference between light and dark. 100% is neutral. Changes save immediately.")));
 Section(TEXT("Rendering Quality Options"));
 Quality=Combo(TEXT("Graphics quality")); for(const TCHAR* S:{TEXT("Low"),TEXT("Medium"),TEXT("High"),TEXT("Epic"),TEXT("Cinematic"),TEXT("Custom")})Quality->AddOption(S);
 Quality->Rename(TEXT("GraphicsQuality"));
 static const TCHAR* QualityNames[] = {TEXT("Texture Detail"),TEXT("Landscape Draw Distance"),TEXT("Shadows"),TEXT("Effects"),TEXT("Post Processing"),TEXT("Anti-Aliasing"),TEXT("Foliage"),TEXT("Shading")};
 for (const TCHAR* Name : QualityNames) {
  auto* C=Combo(Name);
  if(FCString::Strcmp(Name,TEXT("Texture Detail"))==0)
  {
   C->Rename(TEXT("TextureQuality"));
   UACEHoverTooltipWidget::SetWidgetTooltip(C,FText::FromString(TEXT("Low uses quarter-resolution world textures; Medium uses half resolution. High and above preserve full DAT detail. Applies to loaded terrain, objects and effects without restarting. Interface artwork stays sharp.")));
  }
  if(FCString::Strcmp(Name,TEXT("Shadows"))==0)
  {
   C->Rename(TEXT("ShadowQuality"));
   for(const TCHAR* V:{TEXT("Off"),TEXT("Low"),TEXT("Medium"),TEXT("High"),TEXT("Cinematic")}) C->AddOption(V);
   UACEHoverTooltipWidget::SetWidgetTooltip(C,FText::FromString(TEXT("Off removes dynamic shadows. With Full desktop lighting, Low and Medium cast shadows from two nearby dungeon fixtures. High and Cinematic allow every visible fixture to cast shadows.")));
  }
  else for(const TCHAR* V:{TEXT("Low"),TEXT("Medium"),TEXT("High"),TEXT("Epic"),TEXT("Cinematic")}) C->AddOption(V);
  QualityLevels.Add(C);
 }
 AntiAliasingMethod=Combo(TEXT("Anti-aliasing method")); AntiAliasingMethod->Rename(TEXT("AntiAliasingMethod"));
 for(const TCHAR* V:{TEXT("TSR"),TEXT("TAA"),TEXT("FXAA"),TEXT("Off")}) AntiAliasingMethod->AddOption(V);
 UACEHoverTooltipWidget::SetWidgetTooltip(AntiAliasingMethod,FText::FromString(TEXT("TSR is the sharpest and the most expensive (about 3-4 ms per frame). TAA is nearly as smooth for about a quarter of the cost and slightly softer. FXAA is cheapest but blurs and leaves grass shimmering. Off shows jagged edges. Saved with Apply.")));
 GrassQuality=Combo(TEXT("Grass detail")); GrassQuality->Rename(TEXT("GrassQuality"));
 for(const TCHAR* V:{TEXT("Off"),TEXT("Low"),TEXT("Medium"),TEXT("High")}) GrassQuality->AddOption(V);
 UACEHoverTooltipWidget::SetWidgetTooltip(GrassQuality,FText::FromString(TEXT("High draws full grass to the horizon. Medium looks almost the same for about a fifth less GPU time. Low thins grass beyond 15 m and ends it sooner. Off removes the grass blades. Works with any anti-aliasing method. Saved with Apply.")));
 DynamicLighting=Combo(TEXT("Dynamic lights")); DynamicLighting->Rename(TEXT("DynamicLightingQuality"));
 for(const TCHAR* V:{TEXT("Off"),TEXT("Low"),TEXT("Full")}) DynamicLighting->AddOption(V);
 UACEHoverTooltipWidget::SetWidgetTooltip(DynamicLighting,FText::FromString(TEXT("Full lights every visible dungeon fixture on desktop. Low shares two nearby lights between fixtures and effects. Off disables local lighting. Saved with Apply.")));
 Box->AddChild(Fixed(Label(TEXT("Older hardware: turn shadows and dynamic lights off."),7),272,18));
 AddValue(TEXT("EffectLightLimit"));
 auto* LightLimit=ValueSliders[TEXT("EffectLightLimit")].Get();
 LightLimit->SetStepSize(1.f); LightLimit->MouseUsesStep=true;
 LightLimit->OnValueChanged.AddDynamic(this,&UACEVideoSettingsWidget::ChangeEffectLightLimit);
 EffectLightLimitLabel=Label(TEXT(""),7); EffectLightLimitLabel->SetJustification(ETextJustify::Right);
 Box->AddChild(Fixed(EffectLightLimitLabel,250,14));
 UACEHoverTooltipWidget::SetWidgetTooltip(LightLimit,FText::FromString(TEXT("Maximum simultaneous desktop weapon, portal and spell lights. More lights reduce switching in crowds but cost more GPU time. Default: 8. Dynamic lights Off disables them; Low caps this at 2. Saved with Apply.")));
 Filtering=Combo(TEXT("Texture Filtering")); for (const TCHAR* V:{TEXT("1x"),TEXT("2x"),TEXT("4x"),TEXT("8x"),TEXT("16x")}) Filtering->AddOption(V);
 Section(TEXT("Input Options"));
 ClassicMovement=WidgetTree->ConstructWidget<UCheckBox>(UCheckBox::StaticClass(),TEXT("ClassicMovement"));
 ClassicMovement->SetWidgetStyle(RoundToggle); ClassicMovement->SetContent(Label(TEXT("Classic movement"))); Box->AddChild(Fixed(ClassicMovement,272,20));
 UACEHoverTooltipWidget::SetWidgetTooltip(ClassicMovement,FText::FromString(TEXT("Use retail spellcasting movement. Forward and backward travel waits for the casting animation. You can strafe, turn, and jump when the gesture permits.")));
 StationaryMissileAttacks=WidgetTree->ConstructWidget<UCheckBox>(UCheckBox::StaticClass(),TEXT("StationaryMissileAttacks"));
 StationaryMissileAttacks->SetWidgetStyle(RoundToggle); StationaryMissileAttacks->SetContent(Label(TEXT("Stand still to shoot"))); Box->AddChild(Fixed(StationaryMissileAttacks,272,20));
 UACEHoverTooltipWidget::SetWidgetTooltip(StationaryMissileAttacks,FText::FromString(TEXT("Stop walking, running or strafing and land before firing a missile weapon. You can turn to aim.")));
 InvertMouseX=WidgetTree->ConstructWidget<UCheckBox>(UCheckBox::StaticClass(),TEXT("InvertMouseX"));
 InvertMouseY=WidgetTree->ConstructWidget<UCheckBox>(UCheckBox::StaticClass(),TEXT("InvertMouseY"));
 InvertMouseX->SetWidgetStyle(RoundToggle);InvertMouseX->SetContent(Label(TEXT("Invert mouse X (horizontal look)")));Box->AddChild(Fixed(InvertMouseX,272,20));
 InvertMouseY->SetWidgetStyle(RoundToggle);InvertMouseY->SetContent(Label(TEXT("Invert mouse Y (vertical look)")));Box->AddChild(Fixed(InvertMouseY,272,20));
 ToggleMouseLook=WidgetTree->ConstructWidget<UCheckBox>(UCheckBox::StaticClass(),TEXT("ToggleMouseLook"));
 ToggleMouseLook->SetWidgetStyle(RoundToggle);ToggleMouseLook->SetContent(Label(TEXT("Toggle mouse look with right-click")));Box->AddChild(Fixed(ToggleMouseLook,272,20));
 MouseTurnSpeed=WidgetTree->ConstructWidget<USlider>(USlider::StaticClass(),TEXT("MouseTurnSpeed"));
 FSliderStyle Slider;
 Slider.SetNormalBarImage(Brush(0x06001285,FVector2D(120,12))).SetHoveredBarImage(Slider.NormalBarImage).SetDisabledBarImage(Slider.NormalBarImage)
  .SetNormalThumbImage(Brush(0x06001286,FVector2D(7,12))).SetHoveredThumbImage(Slider.NormalThumbImage).SetDisabledThumbImage(Slider.NormalThumbImage).SetBarThickness(4);
 MouseTurnSpeed->SetWidgetStyle(Slider); MouseTurnSpeed->SetMinValue(ACECameraSettings::MinMouseTurnSpeed); MouseTurnSpeed->SetMaxValue(ACECameraSettings::MaxMouseTurnSpeed);
 MouseTurnSpeed->SetValue(ACECameraSettings::GetMouseTurnSpeed()); MouseTurnSpeed->SetStepSize(.05f);
 MouseTurnSpeed->OnValueChanged.AddDynamic(this,&UACEVideoSettingsWidget::ChangeMouseTurnSpeed);
 Row(TEXT("Mouse Turn Speed"),MouseTurnSpeed);
 auto* Ends=Label(TEXT("Slow                         Fast"),7); Ends->SetJustification(ETextJustify::Right); Box->AddChild(Fixed(Ends,250,14));
 TArray<const FACECharacterOptionDesc*> Options; ACECharacterOptions::GetPageOptions(ACECharacterOptions::PageConfig,Options);
 for (const auto* O:Options) {
  auto* C=WidgetTree->ConstructWidget<UCheckBox>(); C->SetWidgetStyle(RoundToggle); C->SetContent(Label(O->Label)); Box->AddChild(Fixed(C,272,20)); CharacterChecks.Add(O->Option,C);
 }
 Section(TEXT("User Interface Options"));
 ChatFontFace=Combo(TEXT("Chat Font")); ChatFontFace->Rename(TEXT("ChatFontFace"));
 for(const TCHAR* Name:{TEXT("Arial"),TEXT("Courier New"),TEXT("Palatino Linotype"),TEXT("Tahoma"),TEXT("Times New Roman")}) ChatFontFace->AddOption(Name);
 ChatFontSize=Combo(TEXT("Chat Font Size")); ChatFontSize->Rename(TEXT("ChatFontSize"));
 for(const TCHAR* Name:{TEXT("Tiny"),TEXT("Small"),TEXT("Medium"),TEXT("Large"),TEXT("Extra Large")}) ChatFontSize->AddOption(Name);
 PluginTextScale=Combo(TEXT("Lua Plugin Text Scale")); PluginTextScale->Rename(TEXT("PluginTextScale"));
 for(int32 Percent=75;Percent<=200;Percent+=25)PluginTextScale->AddOption(FString::Printf(TEXT("%d%%"),Percent));
 UACEHoverTooltipWidget::SetWidgetTooltip(PluginTextScale,FText::FromString(TEXT("Scales plugin labels, buttons and editable text independently of chat. Applies to bundled and third-party Lua plugins, including open windows. Saved with Apply.")));
 Section(TEXT("Screenshots"));
 Box->AddChild(Fixed(Label(TEXT("Save screenshots to:")),272,18));
 ScreenshotDirectory=WidgetTree->ConstructWidget<UEditableTextBox>(UEditableTextBox::StaticClass(),TEXT("ScreenshotDirectory"));
 auto ScreenshotStyle=ScreenshotDirectory->GetWidgetStyle();
 ScreenshotStyle.SetTextStyle(FTextBlockStyle(ScreenshotStyle.TextStyle).SetFont(FCoreStyle::GetDefaultFontStyle(TEXT("Regular"),11)).SetColorAndOpacity(FLinearColor::White));
 ScreenshotStyle.SetForegroundColor(FLinearColor::White).SetFocusedForegroundColor(FLinearColor::White)
  .SetBackgroundColor(FLinearColor(.025f,.035f,.05f,1.f)).SetPadding(FMargin(6,4));
 FSlateBrush PathBackground; PathBackground.DrawAs=ESlateBrushDrawType::Box; PathBackground.TintColor=FLinearColor::White;
 ScreenshotStyle.SetBackgroundImageNormal(PathBackground).SetBackgroundImageHovered(PathBackground).SetBackgroundImageFocused(PathBackground);
 ScreenshotDirectory->SetWidgetStyle(ScreenshotStyle);
 ScreenshotDirectory->SetHintText(FText::FromString(ACEScreenshotSettings::DefaultDirectory()));
 UACEHoverTooltipWidget::SetWidgetTooltip(ScreenshotDirectory, FText::FromString(TEXT("Screenshot folder. Leave blank to use the default. Use Apply to save changes.")));
 Box->AddChild(Fixed(ScreenshotDirectory,272,32));
 Quality->OnSelectionChanged.AddDynamic(this,&UACEVideoSettingsWidget::ChangeQuality);
 ResetVideo();
 return Super::RebuildWidget();
}
void UACEVideoSettingsWidget::NativeTick(const FGeometry& Geometry, float DeltaTime)
{
 Super::NativeTick(Geometry,DeltaTime);
 auto* S=UGameUserSettings::GetGameUserSettings();
 if (!S || !Resolution || !WindowMode) return;
 // Alt+Enter changes only the display controls; preserve unapplied quality edits.
 const auto R=S->GetScreenResolution(); const int32 Mode=int32(S->GetFullscreenMode());
 if (Mode!=ObservedWindowMode || R!=ObservedResolution)
 {
  ObservedWindowMode=Mode; ObservedResolution=R;
  WindowMode->SetSelectedIndex(Mode);
  RefreshResolutions();
  const FString Value=FString::Printf(TEXT("%d x %d"),R.X,R.Y);
  if(Resolution->FindOptionIndex(Value)<0)Resolution->AddOption(Value);
  Resolution->SetSelectedOption(Value);
 }
}
void UACEVideoSettingsWidget::RefreshResolutions()
{
 if(!Resolution)return;
 const FString Selected=Resolution->GetSelectedOption();
 Resolution->ClearOptions();
 const auto Mode=EWindowMode::Type(FMath::Clamp(WindowMode->GetSelectedIndex(),0,2));
 for(const auto& Size:FACEDesktopDisplay::GetAvailableResolutions(Cast<AACEPlayerController>(GetOwningPlayer()),Mode))
  Resolution->AddOption(FString::Printf(TEXT("%d x %d"),Size.X,Size.Y));
 // Refresh when reopening after moving between monitors or hotplugging one.
 // Keep the user's unapplied selection, including a custom window size.
 if(!Selected.IsEmpty())
 {
  if(Resolution->FindOptionIndex(Selected)<0)Resolution->AddOption(Selected);
  Resolution->SetSelectedOption(Selected);
 }
}
void UACEVideoSettingsWidget::ResetVideo()
{
 TGuardValue<bool> Loading(LoadingSettings,true);
 auto* S=UGameUserSettings::GetGameUserSettings();if(!S||!Resolution)return;
 WindowMode->SetSelectedIndex(int32(S->GetFullscreenMode()));
 RefreshResolutions();
 const auto R=S->GetScreenResolution(); ObservedResolution=R; ObservedWindowMode=int32(S->GetFullscreenMode()); const FString Value=FString::Printf(TEXT("%d x %d"),R.X,R.Y);
 if(Resolution->FindOptionIndex(Value)<0)Resolution->AddOption(Value);Resolution->SetSelectedOption(Value);
 const int32 Q=S->GetOverallScalabilityLevel();Quality->SetSelectedIndex(Q>=0?Q:5);
 const int32 FPS=FMath::RoundToInt(S->GetFrameRateLimit());const FString Limit=FPS>0?FString::FromInt(FPS):TEXT("Unlimited");
 if(FrameLimit->FindOptionIndex(Limit)<0)FrameLimit->AddOption(Limit);FrameLimit->SetSelectedOption(Limit);
 VSync->SetIsChecked(S->IsVSyncEnabled());
 InitialQuality=Quality->GetSelectedIndex();
 const int32 Levels[]={S->GetTextureQuality(),S->GetViewDistanceQuality(),S->GetShadowQuality(),S->GetVisualEffectQuality(),S->GetPostProcessingQuality(),S->GetAntiAliasingQuality(),S->GetFoliageQuality(),S->GetShadingQuality()};
 for(int32 I=0;I<QualityLevels.Num();++I)QualityLevels[I]->SetSelectedIndex(Levels[I]);
 DynamicLighting->SetSelectedIndex(FMath::RoundToInt(ACERuntimeOptions::Get(TEXT("DynamicLightingQuality"))));
 GrassQuality->SetSelectedIndex(FMath::RoundToInt(ACERuntimeOptions::Get(TEXT("GrassQuality"))));
 AntiAliasingMethod->SetSelectedIndex(FMath::RoundToInt(ACERuntimeOptions::Get(TEXT("AntiAliasing"))));
 for(auto& P:ValueSliders)P.Value->SetValue(ACERuntimeOptions::Get(*P.Key.ToString()));
 for(const auto& P : FarTerrainChecks) P.Value->SetIsChecked(SavedFarTerrainCheck(P.Key));
 ChangeFieldOfView(GetPreviewFieldOfView());
 ChangeScreenBrightness(ValueSliders[TEXT("ScreenBrightness")]->GetValue());
 ChangeScreenContrast(ValueSliders[TEXT("Contrast")]->GetValue());
 ChangeEffectLightLimit(ValueSliders[TEXT("EffectLightLimit")]->GetValue());
 BackgroundAudio->SetIsChecked(ACERuntimeOptions::Get(TEXT("ActiveSoundOnly"))<=.5f);
 CameraAlignToSlope->SetIsChecked(ACERuntimeOptions::Get(TEXT("CameraAlignToSlope"))>.5f);
 Filtering->SetSelectedIndex(FMath::Clamp(FMath::FloorLog2(FMath::RoundToInt(ACERuntimeOptions::Get(TEXT("Anisotropy")))),0,4));
 if(auto* GI=GetGameInstance()) if(auto* Client=GI->GetSubsystem<UACEClientSubsystem>()) for(auto& P:CharacterChecks)P.Value->SetIsChecked(Client->IsCharacterOptionSet(P.Key));
 if(MouseTurnSpeed)MouseTurnSpeed->SetValue(ACECameraSettings::GetMouseTurnSpeed());
 InvertMouseX->SetIsChecked(ACECameraSettings::GetInvertMouseX());InvertMouseY->SetIsChecked(ACECameraSettings::GetInvertMouseY());
 ToggleMouseLook->SetIsChecked(ACECameraSettings::GetToggleMouseLook());
 ClassicMovement->SetIsChecked(ACERuntimeOptions::ClassicMovement());
 StationaryMissileAttacks->SetIsChecked(ACERuntimeOptions::StationaryMissileAttacks());
 DesktopScale->SetSelectedIndex(FMath::RoundToInt((ACERuntimeOptions::Get(TEXT("DesktopUIScale"))-1.f)*4.f));
 CursorScale->SetValue(ACERuntimeOptions::Get(TEXT("CursorScale")));
 CursorScaleLabel->SetText(FText::FromString(FString::Printf(TEXT("%d%%"),FMath::RoundToInt(CursorScale->GetValue()*100.f))));
 ObjectGlow->SetIsChecked(ACERuntimeOptions::Get(TEXT("ObjectGlow"))>.5f);
 UniformDungeonLighting->SetIsChecked(ACERuntimeOptions::Get(TEXT("UniformDungeonLighting"))>.5f);
 RefreshLegionsOptions();
 EnhancedFacilityHub->SetIsChecked(ACERuntimeOptions::Get(TEXT("EnhancedFacilityHub"))>.5f);
 EnhancedMatchingAssets->SetIsChecked(ACERuntimeOptions::Get(TEXT("EnhancedMatchingAssets"))>.5f);
 bool NeedsWeather=false;
 ACELegionsSky::HasCache(&NeedsWeather);
 if (NeedsWeather && LegionsImport->GetIsEnabled())
  LegionsStatus->SetText(FText::FromString(TEXT("Reimport your Legions DAT to add storm skies and lighting.")));
 LegionsSky->SetIsChecked(ACERuntimeOptions::Get(TEXT("LegionsSky"))>.5f);
 EnhancedWorld->SetIsChecked(ACERuntimeOptions::SavedEnhancedWorld());
 VisualStyle->SetSelectedIndex(int32(ACERuntimeOptions::SavedVisualStyle()));
 EnhancedOutdoorGround->SetIsChecked(ACERuntimeOptions::SavedEnhancedOutdoorGround());
 EnhancedTrees->SetIsChecked(ACERuntimeOptions::SavedEnhancedTrees());
 EnhancedWater->SetIsChecked(ACERuntimeOptions::SavedEnhancedWater());
 LegionsGrass->SetIsChecked(ACERuntimeOptions::SavedLegionsGrass());
 if(LegionsDirectory->GetText().IsEmpty())
  LegionsDirectory->SetText(FText::FromString(ACERuntimeOptions::SavedLegionsDirectory()));
 RefreshVisualStyleControls();
 ConstrainUIWindows->SetIsChecked(ACERuntimeOptions::Get(TEXT("ConstrainUIWindows"))>.5f);
 RefreshFrameRateOption();
 ChatFontFace->SetSelectedIndex(FMath::RoundToInt(ACERuntimeOptions::Get(TEXT("ChatFontFace"))));
 ChatFontSize->SetSelectedIndex(FMath::RoundToInt(ACERuntimeOptions::Get(TEXT("ChatFontSize"))));
 PluginTextScale->SetSelectedIndex(FMath::RoundToInt((ACERuntimeOptions::Get(TEXT("PluginTextScale"))-.75f)*4.f));
 ScreenshotDirectory->SetText(FText::FromString(ACEScreenshotSettings::GetDirectory()));
}
void UACEVideoSettingsWidget::RefreshFrameRateOption()
{
 // Chat toggles only this setting, leaving other unapplied options intact.
 if(ShowFrameRate)ShowFrameRate->SetIsChecked(ACERuntimeOptions::Get(TEXT("ShowFrameRate"))>.5f);
}
UWidget* UACEVideoSettingsWidget::GenerateOption(FString Option)
{
 auto* Row=WidgetTree->ConstructWidget<UACERetailOptionWidget>();
 Row->Option=MoveTemp(Option);
 return Row;
}
TSharedRef<SWidget> UACERetailOptionWidget::RebuildWidget()
{
 if (!WidgetTree->RootWidget)
 {
  auto* Label=WidgetTree->ConstructWidget<UACERetailTextBlock>();
  Label->SetText(FText::FromString(Option));
  Label->SetFont(FCoreStyle::GetDefaultFontStyle(TEXT("Regular"),8));
  Label->SetJustification(ETextJustify::Center);
  Label->SetColorAndOpacity(FSlateColor(FLinearColor(.95f,.91f,.78f,1)));
  WidgetTree->RootWidget=Label;
 }
 return Super::RebuildWidget();
}
float UACEVideoSettingsWidget::GetPreviewFieldOfView() const
{
 const auto* Slider=ValueSliders.Find(TEXT("FieldOfViewDegrees"));
 return Slider ? (*Slider)->GetValue() : ACERuntimeOptions::Get(TEXT("FieldOfViewDegrees"));
}
void UACEVideoSettingsWidget::ChangeFieldOfView(float Value)
{
 if(FieldOfViewLabel) FieldOfViewLabel->SetText(FText::FromString(FString::Printf(TEXT("%.0f degrees (live preview)"),Value)));
}
bool UACEVideoSettingsWidget::HasPendingChanges() const
{
 const auto* S=UGameUserSettings::GetGameUserSettings(); if(!S || !Resolution) return false;
 const auto R=S->GetScreenResolution();
 if(Resolution->GetSelectedOption()!=FString::Printf(TEXT("%d x %d"),R.X,R.Y)
  || WindowMode->GetSelectedIndex()!=int32(S->GetFullscreenMode())
  || Quality->GetSelectedIndex()!=InitialQuality
  || DynamicLighting->GetSelectedIndex()!=FMath::RoundToInt(ACERuntimeOptions::Get(TEXT("DynamicLightingQuality")))
  || GrassQuality->GetSelectedIndex()!=FMath::RoundToInt(ACERuntimeOptions::Get(TEXT("GrassQuality")))
  || AntiAliasingMethod->GetSelectedIndex()!=FMath::RoundToInt(ACERuntimeOptions::Get(TEXT("AntiAliasing")))
  || !FMath::IsNearlyEqual(FCString::Atof(*FrameLimit->GetSelectedOption()),S->GetFrameRateLimit())
  || VSync->IsChecked()!=S->IsVSyncEnabled()) return true;
 const int32 Levels[]={S->GetTextureQuality(),S->GetViewDistanceQuality(),S->GetShadowQuality(),S->GetVisualEffectQuality(),S->GetPostProcessingQuality(),S->GetAntiAliasingQuality(),S->GetFoliageQuality(),S->GetShadingQuality()};
 for(int32 I=0;I<QualityLevels.Num();++I) if(QualityLevels[I]->GetSelectedIndex()!=Levels[I]) return true;
 for(const auto& P:ValueSliders) if(!FMath::IsNearlyEqual(P.Value->GetValue(),ACERuntimeOptions::Get(*P.Key.ToString()))) return true;
 for(const auto& P : FarTerrainChecks) if(P.Value->IsChecked() != SavedFarTerrainCheck(P.Key)) return true;
 if(BackgroundAudio->IsChecked()!=(ACERuntimeOptions::Get(TEXT("ActiveSoundOnly"))<=.5f)
  || Filtering->GetSelectedIndex()!=FMath::Clamp(FMath::FloorLog2(FMath::RoundToInt(ACERuntimeOptions::Get(TEXT("Anisotropy")))),0,4)) return true;
 if(auto* GI=GetGameInstance()) if(auto* Client=GI->GetSubsystem<UACEClientSubsystem>())
  for(const auto& P:CharacterChecks) if(P.Value->IsChecked()!=Client->IsCharacterOptionSet(P.Key)) return true;
 return InvertMouseX->IsChecked()!=ACECameraSettings::GetInvertMouseX()
  || CameraAlignToSlope->IsChecked()!=(ACERuntimeOptions::Get(TEXT("CameraAlignToSlope"))>.5f)
  || ToggleMouseLook->IsChecked()!=ACECameraSettings::GetToggleMouseLook()
  || ClassicMovement->IsChecked()!=ACERuntimeOptions::ClassicMovement()
  || StationaryMissileAttacks->IsChecked()!=ACERuntimeOptions::StationaryMissileAttacks()
  || InvertMouseY->IsChecked()!=ACECameraSettings::GetInvertMouseY()
  || DesktopScale->GetSelectedIndex()!=FMath::RoundToInt((ACERuntimeOptions::Get(TEXT("DesktopUIScale"))-1.f)*4.f)
  || ObjectGlow->IsChecked()!=(ACERuntimeOptions::Get(TEXT("ObjectGlow"))>.5f)
  || UniformDungeonLighting->IsChecked()!=(ACERuntimeOptions::Get(TEXT("UniformDungeonLighting"))>.5f)
  || EnhancedFacilityHub->IsChecked()!=(ACERuntimeOptions::Get(TEXT("EnhancedFacilityHub"))>.5f)
  || EnhancedMatchingAssets->IsChecked()!=(ACERuntimeOptions::Get(TEXT("EnhancedMatchingAssets"))>.5f)
  || ConstrainUIWindows->IsChecked()!=(ACERuntimeOptions::Get(TEXT("ConstrainUIWindows"))>.5f)
  || ShowFrameRate->IsChecked()!=(ACERuntimeOptions::Get(TEXT("ShowFrameRate"))>.5f)
  || ChatFontFace->GetSelectedIndex()!=FMath::RoundToInt(ACERuntimeOptions::Get(TEXT("ChatFontFace")))
  || ChatFontSize->GetSelectedIndex()!=FMath::RoundToInt(ACERuntimeOptions::Get(TEXT("ChatFontSize")))
  || PluginTextScale->GetSelectedIndex()!=FMath::RoundToInt((ACERuntimeOptions::Get(TEXT("PluginTextScale"))-.75f)*4.f)
  || ScreenshotDirectory->GetText().ToString()!=ACEScreenshotSettings::GetDirectory();
}

void UACEVideoSettingsWidget::ApplyVideo()
{
 auto* S=UGameUserSettings::GetGameUserSettings();if(!S||!Resolution)return;
 S->ValidateSettings();
 auto* PC=Cast<AACEPlayerController>(GetOwningPlayer());
 FIntPoint Requested=S->GetScreenResolution();
 FString X,Y;if(Resolution->GetSelectedOption().Split(TEXT(" x "),&X,&Y))Requested=FIntPoint(FCString::Atoi(*X),FCString::Atoi(*Y));
 const auto Mode=EWindowMode::Type(FMath::Clamp(WindowMode->GetSelectedIndex(),0,2));
 Requested=FACEDesktopDisplay::ResolveResolution(S->GetFullscreenMode(),Mode,Requested,
  FACEDesktopDisplay::GetMonitorResolution(PC),Requested!=ObservedResolution);
 ApplyRenderingOptions();
 // Validation can reload/reset the config on first launch or after an engine
 // settings-version change. Save our preferences after that reload completes.
 S->SetFrameRateLimit(FCString::Atof(*FrameLimit->GetSelectedOption()));S->SetVSyncEnabled(VSync->IsChecked());
 S->ApplyNonResolutionSettings();
 FACEDesktopDisplay::ApplyModeChange(PC,Mode,Requested);
 ApplyRuntimeOptions(); ResetVideo();
 if(PC)PC->RefreshDesktopDisplayInputMode();
}

void UACEVideoSettingsWidget::ApplyRenderingOptions()
{
 auto* S=UGameUserSettings::GetGameUserSettings(); if(!S || !Quality) return;
 if(Quality->GetSelectedIndex()<5 && Quality->GetSelectedIndex()!=InitialQuality) S->SetOverallScalabilityLevel(Quality->GetSelectedIndex());
 if(QualityLevels.Num()==8) {
  S->SetTextureQuality(QualityLevels[0]->GetSelectedIndex()); S->SetViewDistanceQuality(QualityLevels[1]->GetSelectedIndex()); S->SetShadowQuality(QualityLevels[2]->GetSelectedIndex());
  S->SetVisualEffectQuality(QualityLevels[3]->GetSelectedIndex()); S->SetPostProcessingQuality(QualityLevels[4]->GetSelectedIndex()); S->SetAntiAliasingQuality(QualityLevels[5]->GetSelectedIndex());
  S->SetFoliageQuality(QualityLevels[6]->GetSelectedIndex()); S->SetShadingQuality(QualityLevels[7]->GetSelectedIndex());
 }
}

void UACEVideoSettingsWidget::ChangeQuality(FString, ESelectInfo::Type)
{
 if(LoadingSettings || !Quality || Quality->GetSelectedIndex()<0 || Quality->GetSelectedIndex()>=5)return;
 // Show what the preset will apply, and let subsequent individual edits win.
 for(auto Level:QualityLevels)Level->SetSelectedIndex(Quality->GetSelectedIndex());
}

void UACEVideoSettingsWidget::ApplyRuntimeOptions()
{
 const bool bHadExtendedHorizon = PersonalSkyHorizon::IsEnabled();
 for(const auto& P:ValueSliders) ACERuntimeOptions::Set(*P.Key.ToString(),P.Value->GetValue());
 for(const auto& P : FarTerrainChecks) ACERuntimeOptions::Set(*P.Key,P.Value->IsChecked() ? 1.f : 0.f);
 if(bHadExtendedHorizon != PersonalSkyHorizon::IsEnabled()) PersonalSkyHorizon::RebuildSky();
 ACERuntimeOptions::Set(TEXT("DynamicLightingQuality"),DynamicLighting->GetSelectedIndex());
 ACERuntimeOptions::Set(TEXT("GrassQuality"),GrassQuality->GetSelectedIndex());
 ACERuntimeOptions::Set(TEXT("AntiAliasing"),AntiAliasingMethod->GetSelectedIndex());
 ApplyInterfaceOptions();
 // Preserve existing profiles: the legacy key is the inverse of this toggle.
 ACERuntimeOptions::Set(TEXT("ActiveSoundOnly"),BackgroundAudio->IsChecked()?0:1);
 ACERuntimeOptions::Set(TEXT("CameraAlignToSlope"),CameraAlignToSlope->IsChecked()?1:0);
 ACERuntimeOptions::Set(TEXT("ClassicMovement"),ClassicMovement->IsChecked()?1:0);
 ACERuntimeOptions::Set(TEXT("StationaryMissileAttacks"),StationaryMissileAttacks->IsChecked()?1:0);
 ACERuntimeOptions::Set(TEXT("Anisotropy"),float(1<<FMath::Clamp(Filtering->GetSelectedIndex(),0,4)));
 if(auto* GI=GetGameInstance()) if(auto* Client=GI->GetSubsystem<UACEClientSubsystem>()) for(auto& P:CharacterChecks)Client->SendSetSingleCharacterOption(P.Key,P.Value->IsChecked());
 ACERuntimeOptions::Apply();
}


void UACEVideoSettingsWidget::ApplyInterfaceOptions()
{
 if(ScreenshotDirectory) ACEScreenshotSettings::SetDirectory(ScreenshotDirectory->GetText().ToString());
 ACECameraSettings::SetMouseInversion(InvertMouseX->IsChecked(),InvertMouseY->IsChecked());
 ACECameraSettings::SetToggleMouseLook(ToggleMouseLook->IsChecked());
 if(DesktopScale->GetSelectedIndex()>=0) ACERuntimeOptions::Set(TEXT("DesktopUIScale"),1.f+DesktopScale->GetSelectedIndex()*.25f);
 if(CursorScale) ACERuntimeOptions::Set(TEXT("CursorScale"),CursorScale->GetValue());
 ACERuntimeOptions::Set(TEXT("ObjectGlow"),ObjectGlow->IsChecked()?1.f:0.f);
 ACERuntimeOptions::Set(TEXT("UniformDungeonLighting"),UniformDungeonLighting->IsChecked()?1.f:0.f);
 ACERuntimeOptions::Set(TEXT("EnhancedFacilityHub"),EnhancedFacilityHub->IsChecked()?1.f:0.f);
 ACERuntimeOptions::Set(TEXT("EnhancedMatchingAssets"),EnhancedMatchingAssets->IsChecked()?1.f:0.f);
 ACERuntimeOptions::Set(TEXT("ConstrainUIWindows"),ConstrainUIWindows->IsChecked()?1.f:0.f);
 ACERuntimeOptions::Set(TEXT("ShowFrameRate"),ShowFrameRate->IsChecked()?1.f:0.f);
 if(ChatFontFace->GetSelectedIndex()>=0) ACERuntimeOptions::Set(TEXT("ChatFontFace"),ChatFontFace->GetSelectedIndex());
 if(ChatFontSize->GetSelectedIndex()>=0) ACERuntimeOptions::Set(TEXT("ChatFontSize"),ChatFontSize->GetSelectedIndex());
 if(PluginTextScale->GetSelectedIndex()>=0) ACERuntimeOptions::Set(TEXT("PluginTextScale"),.75f+PluginTextScale->GetSelectedIndex()*.25f);
 ACERuntimeOptions::Apply();
}

void UACEVideoSettingsWidget::ChangeCursorScale(float Value)
{
 Value=FMath::Clamp(FMath::RoundToFloat(Value*4.f)/4.f,.5f,3.f);
 CursorScale->SetValue(Value);
 if(CursorScaleLabel) CursorScaleLabel->SetText(FText::FromString(FString::Printf(TEXT("%d%%"),FMath::RoundToInt(Value*100.f))));
 if(!FMath::IsNearlyEqual(Value,ACERuntimeOptions::Get(TEXT("CursorScale"))))
 {
  ACERuntimeOptions::Set(TEXT("CursorScale"),Value);
  if(GConfig)GConfig->Flush(false,GGameUserSettingsIni);
 }
}

void UACEVideoSettingsWidget::ChangeObjectGlow(bool bEnabled)
{
 const float Value=bEnabled?1.f:0.f;
 if(ACERuntimeOptions::Get(TEXT("ObjectGlow"))!=Value)
 {
  ACERuntimeOptions::Set(TEXT("ObjectGlow"),Value);
  if(GConfig)GConfig->Flush(false,GGameUserSettingsIni);
 }
}

void UACEVideoSettingsWidget::ChangeUniformDungeonLighting(bool bEnabled)
{
 if(LoadingSettings || (ACERuntimeOptions::Get(TEXT("UniformDungeonLighting"))>.5f)==bEnabled) return;
 ACERuntimeOptions::Set(TEXT("UniformDungeonLighting"),bEnabled?1.f:0.f);
 ACERuntimeOptions::Apply();
}

void UACEVideoSettingsWidget::ChangeEnhancedFacilityHub(bool bEnabled)
{
 if(LoadingSettings || bEnabled==(ACERuntimeOptions::Get(TEXT("EnhancedFacilityHub"))>.5f)) return;
 ACERuntimeOptions::Set(TEXT("EnhancedFacilityHub"),bEnabled?1.f:0.f);
 ACERuntimeOptions::Apply();
}

void UACEVideoSettingsWidget::ChangeEnhancedMatchingAssets(bool bEnabled)
{
 if (LoadingSettings || bEnabled==(ACERuntimeOptions::Get(TEXT("EnhancedMatchingAssets"))>.5f)) return;
 ACERuntimeOptions::Set(TEXT("EnhancedMatchingAssets"),bEnabled?1.f:0.f);
 ACERuntimeOptions::Apply();
}

void UACEVideoSettingsWidget::ChangeLegionsSky(bool bEnabled)
{
 if (LoadingSettings || bEnabled==(ACERuntimeOptions::Get(TEXT("LegionsSky"))>.5f)) return;
 ACERuntimeOptions::Set(TEXT("LegionsSky"),bEnabled ? 1.f : 0.f);
 ACERuntimeOptions::Apply();
}

void UACEVideoSettingsWidget::RefreshLegionsOptions()
{
 TGuardValue<bool> Guard(LoadingSettings,true);
 bool HasEnvironment=false, HasCards=false, HasDerethTrees=false, HasGroundDetail=false, HasBoulders=false;
 const bool HasSky=ACELegionsSky::HasCache(nullptr,&HasEnvironment,&HasCards,&HasDerethTrees,&HasGroundDetail,&HasBoulders);
 LegionsSky->SetIsEnabled(HasSky);
 LegionsSky->SetIsChecked(HasSky && ACERuntimeOptions::LegionsSky());
 for (const auto& Choice : LegionsEnvironmentChecks)
 {
  const bool Available=Choice.Key==TEXT("LegionsGroundCover") ? HasCards : Choice.Key==TEXT("LegionsBoulders") ? HasBoulders : HasEnvironment;
  Choice.Value->SetIsEnabled(Available);
  Choice.Value->SetIsChecked(Available && ACERuntimeOptions::Get(*Choice.Key)>.5f);
 }
 if (HasEnvironment && !HasCards)
  LegionsStatus->SetText(FText::FromString(TEXT("Reimport your Legions DAT to add interactive grass.")));
 else if (HasEnvironment && !HasDerethTrees)
  LegionsStatus->SetText(FText::FromString(TEXT("Reimport your Legions DAT to add trees across Dereth.")));
 else if (HasDerethTrees && !HasGroundDetail)
  LegionsStatus->SetText(FText::FromString(TEXT("Reimport your Legions DAT to add ground detail.")));
 else if (HasGroundDetail && !HasBoulders)
  LegionsStatus->SetText(FText::FromString(TEXT("Reimport your Legions DAT to add boulder textures.")));
 else if (HasSky && !HasEnvironment)
  LegionsStatus->SetText(FText::FromString(TEXT("Reimport your Legions DAT to add outdoor textures and trees.")));
}

void UACEVideoSettingsWidget::ChangeLegionsEnvironment(bool)
{
 if (LoadingSettings) return;
 for (const auto& Choice : LegionsEnvironmentChecks)
  if (Choice.Value->GetIsEnabled()) ACERuntimeOptions::Set(*Choice.Key,Choice.Value->IsChecked()?1.f:0.f);
 ACERuntimeOptions::Apply();
 LegionsStatus->SetText(FText::FromString(TEXT("Outdoor artwork updated.")));
}

void UACEVideoSettingsWidget::ChangeEnhancedWorld(bool bEnabled)
{
 if(LoadingSettings || bEnabled==ACERuntimeOptions::SavedEnhancedWorld()) return;
 ACERuntimeOptions::SaveEnhancedWorld(bEnabled);
 TGuardValue<bool> Guard(LoadingSettings,true);
 VisualStyle->SetSelectedIndex(int32(ACERuntimeOptions::SavedVisualStyle()));
 EnhancedOutdoorGround->SetIsChecked(ACERuntimeOptions::SavedEnhancedOutdoorGround());
 EnhancedTrees->SetIsChecked(ACERuntimeOptions::SavedEnhancedTrees());
 EnhancedWater->SetIsChecked(ACERuntimeOptions::SavedEnhancedWater());
 EnhancedFacilityHub->SetIsChecked(ACERuntimeOptions::Get(TEXT("EnhancedFacilityHub"))>.5f);
 EnhancedMatchingAssets->SetIsChecked(ACERuntimeOptions::Get(TEXT("EnhancedMatchingAssets"))>.5f);
 RefreshVisualStyleControls();
}

void UACEVideoSettingsWidget::ChangeVisualStyle(FString, ESelectInfo::Type)
{
 if(LoadingSettings || VisualStyle->GetSelectedIndex()<0) return;
 ACERuntimeOptions::SaveVisualStyle(ACERuntimeOptions::EVisualStyle(VisualStyle->GetSelectedIndex()));
 RefreshVisualStyleControls();
}

void UACEVideoSettingsWidget::ChangeEnhancedTrees(bool bEnabled)
{
 if(LoadingSettings) return;
 ACERuntimeOptions::SaveEnhancedPart(TEXT("EnhancedTrees"),bEnabled);
 RefreshVisualStyleControls();
}

void UACEVideoSettingsWidget::ChangeEnhancedWater(bool bEnabled)
{
 if(LoadingSettings) return;
 ACERuntimeOptions::SaveEnhancedPart(TEXT("EnhancedWater"),bEnabled);
 RefreshVisualStyleControls();
}

void UACEVideoSettingsWidget::ChangeCustomGrass(bool)
{
 if(LoadingSettings) return;
 ACERuntimeOptions::SaveCustomGrass(EnhancedOutdoorGround->IsChecked(),LegionsGrass->IsChecked());
 VisualStyleStatus->SetText(FText::FromString(TEXT("Grass settings saved. Restart to apply.")));
}

void UACEVideoSettingsWidget::RefreshVisualStyleControls()
{
 using namespace ACERuntimeOptions;
 // Controls follow the saved choice; the running session keeps the one it started with.
 const bool bWorld=SavedEnhancedWorld();
 const EVisualStyle Selected=bWorld ? SavedVisualStyle() : EVisualStyle::AC1;
 const bool bCustom=Selected==EVisualStyle::Custom;
 VisualStyle->SetIsEnabled(bWorld);
 const bool bHasSky=ACELegionsSky::HasCache();
 const FString Source=SavedLegionsDirectory();
 const bool bHasSource=!Source.IsEmpty() && FPaths::FileExists(Source/TEXT("portal.dat"));
 for(UCheckBox* Check:{EnhancedFacilityHub.Get(),EnhancedMatchingAssets.Get()})
  Check->SetIsEnabled(bCustom);
 // Off = stock: uniform lighting and the imported sky behave as in the standard client.
 UniformDungeonLighting->SetIsEnabled(!bWorld || bCustom);
 LegionsSky->SetIsEnabled((!bWorld || bCustom) && bHasSky);
 EnhancedOutdoorGround->SetIsEnabled(bCustom);
 for(UCheckBox* Check:{EnhancedTrees.Get(),EnhancedWater.Get()})
  Check->SetIsEnabled(bCustom && EnhancedTreesAndWaterAvailable());
 const bool bGrassAvailable=bHasSource && ACEOutdoorVegetation::SupportsImportedGrass();
 LegionsGrass->SetIsEnabled(bCustom && bGrassAvailable);
 FString Status;
 if(Selected==EVisualStyle::AC2)
  Status=!bHasSky ? TEXT("Import AC2 DATs to enable the preview.") :
   bGrassAvailable ? TEXT("AC2 sky and grass. Other assets use AC1.") : TEXT("AC2 sky. Other assets use AC1.");
 else if(!bWorld)
  Status=TEXT("Off: standard AC:Unreal graphics.");
 const bool bPartsChanged=bCustom && EnhancedTreesAndWaterAvailable()
  && (SavedEnhancedTrees()!=ACERuntimeOptions::EnhancedTrees() || SavedEnhancedWater()!=ACERuntimeOptions::EnhancedWater());
 if(Selected!=ActiveVisualStyle() || bWorld!=ACERuntimeOptions::EnhancedWorld() || bPartsChanged)
 {
  if(!Status.IsEmpty()) Status+=TEXT(" ");
  Status+=TEXT("Restart to apply.");
 }
 VisualStyleStatus->SetText(FText::FromString(Status));
}

void UACEVideoSettingsWidget::BrowseLegionsDat()
{
#if PLATFORM_WINDOWS
 const HRESULT Init=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
 IFileOpenDialog* Dialog=nullptr;
 HRESULT Result=CoCreateInstance(CLSID_FileOpenDialog,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&Dialog));
 if (SUCCEEDED(Result))
 {
  DWORD Options=0; Dialog->GetOptions(&Options);
  Dialog->SetOptions(Options|FOS_FORCEFILESYSTEM|FOS_FILEMUSTEXIST|FOS_NOCHANGEDIR);
  const COMDLG_FILTERSPEC Filter{L"Legions portal.dat",L"portal.dat"};
  Dialog->SetFileTypes(1,&Filter); Dialog->SetTitle(L"Select your AC2 Legions portal.dat");
  Result=Dialog->Show(static_cast<HWND>(const_cast<void*>(FSlateApplication::Get().FindBestParentWindowHandleForDialogs(GetCachedWidget()))));
  IShellItem* Item=nullptr;
  if (SUCCEEDED(Result)) Result=Dialog->GetResult(&Item);
  if (Item)
  {
   PWSTR Path=nullptr; Result=Item->GetDisplayName(SIGDN_FILESYSPATH,&Path);
   if (SUCCEEDED(Result)) { LegionsDirectory->SetText(FText::FromString(Path)); LegionsStatus->SetText(FText::GetEmpty()); }
   CoTaskMemFree(Path); Item->Release();
  }
  Dialog->Release();
 }
 if (SUCCEEDED(Init)) CoUninitialize();
 if (FAILED(Result) && Result!=HRESULT_FROM_WIN32(ERROR_CANCELLED))
  LegionsStatus->SetText(FText::FromString(TEXT("Could not open the file picker. Enter the folder or portal.dat path.")));
#elif PLATFORM_LINUX
 using FWeakWidget=TWeakObjectPtr<UACEVideoSettingsWidget>;
 LegionsBrowse->SetIsEnabled(false);
 static const SDL_DialogFileFilter Filter{"AC2 DAT files","dat"};
 SDL_ShowOpenFileDialog([](void* Context,const char* const* Files,int)
 {
  TUniquePtr<FWeakWidget> Weak(static_cast<FWeakWidget*>(Context));
  const FString Path=Files && Files[0] ? UTF8_TO_TCHAR(Files[0]) : TEXT("");
  AsyncTask(ENamedThreads::GameThread,[Weak=*Weak,Path,Failed=!Files]()
  {
   if (auto* Widget=Weak.Get())
   {
    Widget->LegionsBrowse->SetIsEnabled(Widget->LegionsImport->GetIsEnabled());
    if (!Path.IsEmpty()) { Widget->LegionsDirectory->SetText(FText::FromString(Path)); Widget->LegionsStatus->SetText(FText::GetEmpty()); }
    if (Failed) Widget->LegionsStatus->SetText(FText::FromString(TEXT("Could not open the file picker. Enter the folder or portal.dat path.")));
   }
  });
 },new FWeakWidget(this),static_cast<SDL_Window*>(const_cast<void*>(FSlateApplication::Get().FindBestParentWindowHandleForDialogs(GetCachedWidget()))),&Filter,1,nullptr,false);
#endif
}

void UACEVideoSettingsWidget::ImportLegionsSky()
{
 const FString Input=LegionsDirectory->GetText().ToString().TrimStartAndEnd();
 if (Input.IsEmpty())
 {
  LegionsStatus->SetText(FText::FromString(TEXT("Enter the folder containing your AC2 portal.dat.")));
  return;
 }
 LegionsImport->SetIsEnabled(false);
 LegionsDirectory->SetIsEnabled(false);
 if (LegionsBrowse) LegionsBrowse->SetIsEnabled(false);
 LegionsStatus->SetText(FText::FromString(TEXT("Importing artwork from your AC2 DATs…")));
 const FString Destination=ACELegionsSky::CachePath();
 Async(EAsyncExecution::ThreadPool,[Weak=TWeakObjectPtr<UACEVideoSettingsWidget>(this),Input,Destination]()
 {
  FString Error;
  const bool Ok=ACELegionsSky::Import(Input,Destination,Error);
  AsyncTask(ENamedThreads::GameThread,[Weak,Input,Ok,Error=MoveTemp(Error)]() mutable
  {
   if (Ok) { ACERuntimeOptions::SaveLegionsDirectory(Input); ACERuntimeOptions::Apply(); }
   if (auto* Widget=Weak.Get())
   {
    Widget->LegionsImport->SetIsEnabled(true);
    Widget->LegionsDirectory->SetIsEnabled(true);
    if (Widget->LegionsBrowse) Widget->LegionsBrowse->SetIsEnabled(true);
    Widget->LegionsStatus->SetText(FText::FromString(Ok ? TEXT("Imported. Choose the artwork to use.") : Error));
    if (Ok)
    {
     Widget->RefreshLegionsOptions();
     if (!Widget->LegionsEnvironmentChecks.FindChecked(TEXT("LegionsTrees"))->GetIsEnabled())
      Widget->LegionsStatus->SetText(FText::FromString(TEXT("Sky imported. These DATs lack supported outdoor artwork.")));
     Widget->RefreshVisualStyleControls();
    }
   }
  });
 });
}

void UACEVideoSettingsWidget::ChangeMouseTurnSpeed(float Value)
{
 ACECameraSettings::SetMouseTurnSpeed(Value);
 UACEHoverTooltipWidget::SetWidgetTooltip(MouseTurnSpeed, FText::FromString(FString::Printf(TEXT("Mouse turn speed: %d%%"),FMath::RoundToInt(Value*100.f))));
}
void UACEVideoSettingsWidget::ChangeScreenBrightness(float Value)
{
 if(ScreenBrightnessLabel) ScreenBrightnessLabel->SetText(FText::FromString(FString::Printf(TEXT("%.0f%% (saved immediately)"),Value*100.f)));
 if(!FMath::IsNearlyEqual(Value,ACERuntimeOptions::Get(TEXT("ScreenBrightness"))))
 {
  ACERuntimeOptions::Set(TEXT("ScreenBrightness"),Value);
  ACERuntimeOptions::Apply();
 }
}
void UACEVideoSettingsWidget::ChangeEffectLightLimit(float Value)
{
 if(EffectLightLimitLabel)EffectLightLimitLabel->SetText(FText::FromString(FString::Printf(TEXT("%d lights (saved with Apply)"),FMath::RoundToInt(Value))));
}
void UACEVideoSettingsWidget::ChangeScreenContrast(float Value)
{
 if(ScreenContrastLabel) ScreenContrastLabel->SetText(FText::FromString(FString::Printf(TEXT("%.0f%% (saved immediately)"),Value*100.f)));
 if(!FMath::IsNearlyEqual(Value,ACERuntimeOptions::Get(TEXT("Contrast"))))
 {
  ACERuntimeOptions::Set(TEXT("Contrast"),Value);
  ACERuntimeOptions::Apply();
 }
}
void UACEVideoSettingsWidget::ResetMouseTurnSpeed()
{
 ACECameraSettings::SetMouseTurnSpeed(ACECameraSettings::DefaultMouseTurnSpeed);
 if(MouseTurnSpeed)MouseTurnSpeed->SetValue(ACECameraSettings::DefaultMouseTurnSpeed);
}
void UACEVideoSettingsWidget::DefaultsVideo()
{
 if(!Resolution)return;
 WindowMode->SetSelectedIndex(0); Quality->SetSelectedIndex(2); FrameLimit->SetSelectedIndex(0); VSync->SetIsChecked(false);
 for(const auto& O:ACERuntimeOptions::Values)
 {
  if(auto* V=ValueSliders.Find(O.Key)) (*V)->SetValue(O.Default);
  if(auto* Check=FarTerrainChecks.Find(O.Key)) (*Check)->SetIsChecked(O.Default > .5f);
 }
 ChangeFieldOfView(GetPreviewFieldOfView());
 ChangeScreenBrightness(ValueSliders[TEXT("ScreenBrightness")]->GetValue());
 ChangeScreenContrast(ValueSliders[TEXT("Contrast")]->GetValue());
 BackgroundAudio->SetIsChecked(false); Filtering->SetSelectedIndex(4);
 CameraAlignToSlope->SetIsChecked(true);
 for(UComboBoxString* C:QualityLevels)C->SetSelectedIndex(2);
 DynamicLighting->SetSelectedIndex(2);
 GrassQuality->SetSelectedIndex(3); AntiAliasingMethod->SetSelectedIndex(0);
 for(auto& P:CharacterChecks) if(const auto* O=ACECharacterOptions::Find(P.Key)) P.Value->SetIsChecked(((O->bInOptions2?ACECharacterOptions::Options2Default:ACECharacterOptions::Options1Default)&O->Flag)!=0);
 ResetMouseTurnSpeed();
 InvertMouseX->SetIsChecked(false);InvertMouseY->SetIsChecked(false);DesktopScale->SetSelectedIndex(0);
 ToggleMouseLook->SetIsChecked(false);
 ClassicMovement->SetIsChecked(false);
 StationaryMissileAttacks->SetIsChecked(false);
 CursorScale->SetValue(1.f); ChangeCursorScale(1.f);
 ObjectGlow->SetIsChecked(true); ChangeObjectGlow(true);
 UniformDungeonLighting->SetIsChecked(false); ChangeUniformDungeonLighting(false);
 EnhancedFacilityHub->SetIsChecked(false); ChangeEnhancedFacilityHub(false);
 EnhancedMatchingAssets->SetIsChecked(false); ChangeEnhancedMatchingAssets(false);
 LegionsSky->SetIsChecked(false); ChangeLegionsSky(false);
 for (auto& Choice : LegionsEnvironmentChecks) Choice.Value->SetIsChecked(false);
 ChangeLegionsEnvironment(false);
 ConstrainUIWindows->SetIsChecked(true);
 ShowFrameRate->SetIsChecked(false);
 ChatFontFace->SetSelectedIndex(2); ChatFontSize->SetSelectedIndex(1);
 PluginTextScale->SetSelectedIndex(1);
 ScreenshotDirectory->SetText(FText::FromString(ACEScreenshotSettings::DefaultDirectory()));
}

float UACEVideoSettingsWidget::GetScrollOffset() const { return Scroll?Scroll->GetScrollOffset():0; }
float UACEVideoSettingsWidget::GetScrollEnd() const { return Scroll?Scroll->GetScrollOffsetOfEnd():0; }
void UACEVideoSettingsWidget::SetScrollOffset(float Offset) { if(Scroll)Scroll->SetScrollOffset(FMath::Clamp(Offset,0.f,GetScrollEnd())); }
