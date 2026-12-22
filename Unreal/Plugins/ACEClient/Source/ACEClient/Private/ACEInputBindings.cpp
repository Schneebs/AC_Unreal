#include "ACEInputBindings.h"
#include "Tests/ACEHuntProfile.h"
#include "ACERetailInputActions.h"
#include "Mods/ACEActionDeckSubsystem.h"
#include "Engine/GameInstance.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerInput.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/Paths.h"
#include "Framework/Application/SlateApplication.h"
#include "Layout/WidgetPath.h"
namespace ACEInputBindings
{
struct FBinding : FInputChord
{
 TArray<FKey> ControllerModifiers;
 FBinding()=default;
 FBinding(const FInputChord& Chord,const TArray<FKey>& Modifiers={}):FInputChord(Chord)
 {
  if(Key.IsValid())for(FKey Modifier:Modifiers)
   if(Modifier.IsValid()&&Modifier.IsGamepadKey()&&Modifier.IsDigital()&&Modifier!=Key)ControllerModifiers.AddUnique(Modifier);
  ControllerModifiers.Sort([](FKey A,FKey B){return A.GetFName().LexicalLess(B.GetFName());});
 }
 bool operator==(const FBinding& Other)const
 {return FInputChord::operator==(Other)&&ControllerModifiers==Other.ControllerModifiers;}
};
static TArray<FBinding> DefaultBindings(const FAction& Action)
{
 TArray<FBinding> Result;for(const auto& Chord:Action.DefaultBindings)Result.Emplace(Chord);return Result;
}
static TMap<FKey,TArray<FBinding>> Live, Draft;
static TArray<FBlockedBinding> LiveBlocked, DraftBlocked;
static FString LiveFileName, DraftFileName;
FKey ApplicationsKey()
{
 static const FKey Key(TEXT("ACEApplications"));
 if(!Key.IsValid())EKeys::AddKey(FKeyDetails(Key,NSLOCTEXT("ACEInput","Applications","Menu"),0));
 return Key;
}
struct FCandidate {FKey ActionKey;FBinding Chord;};
FKey NumpadEnterKey()
{
 static const FKey Key(TEXT("ACENumpadEnter"));
 if(!Key.IsValid())EKeys::AddKey(FKeyDetails(Key,NSLOCTEXT("ACEInput","NumpadEnter","Num Enter"),0));
 return Key;
}
static TMap<FKey,TArray<FCandidate>> PhysicalBindings;
static uint32 BindingRevision=0;
static void IndexBindings()
{
 PhysicalBindings.Reset();
 ++BindingRevision;
 for(const auto& Pair:Live)for(const auto& Chord:Pair.Value)if(Chord.Key.IsValid())PhysicalBindings.FindOrAdd(Chord.Key).Add({Pair.Key,Chord});
}
static bool bLoaded=false, bEditing=false;
static int32 ActiveContext=1;
void SetCombatContext(int32 Mode){ActiveContext=Mode;}
FKey Action(const TCHAR* Name)
{
 TStringBuilder<96> Id;
 Id << TEXT("ACE.") << Name;
 return FKey(FName(Id.ToString()));
}
// Cache action identities only. Chords and contexts are still resolved live.
FKey Shortcut(int32 Slot)
{
 static const auto Keys=[]{
  TArray<FKey> Result;
  for(int32 I=1;I<=18;++I) Result.Add(Action(*FString::Printf(TEXT("Shortcut%d"),I)));
  return Result;
 }();
 return Keys.IsValidIndex(Slot)?Keys[Slot]:Action(*FString::Printf(TEXT("Shortcut%d"),Slot+1));
}
FKey SpellSlot(int32 Slot)
{
 static const auto Keys=[]{
  TArray<FKey> Result;
  for(int32 I=1;I<=12;++I) Result.Add(Action(*FString::Printf(TEXT("Spell%d"),I)));
  return Result;
 }();
 return Keys.IsValidIndex(Slot)?Keys[Slot]:Action(*FString::Printf(TEXT("Spell%d"),Slot+1));
}
const TArray<FAction>& Actions()
{
 static const TArray<FAction> List=[]
 {
  // client_portal.dat 14000000 + 14000002: gmDefaultMap and DefaultMap.
  TArray<FAction> Result={
   {EKeys::W,TEXT("Move forward"),TEXT("Movement"),{FInputChord(EKeys::W),FInputChord(EKeys::Up)}},
   {EKeys::S,TEXT("Move backward"),TEXT("Movement"),{FInputChord(EKeys::X),FInputChord(EKeys::Down)}},
   {EKeys::A,TEXT("Turn left"),TEXT("Movement"),{FInputChord(EKeys::A),FInputChord(EKeys::Left)}},
   {EKeys::D,TEXT("Turn right"),TEXT("Movement"),{FInputChord(EKeys::D),FInputChord(EKeys::Right)}},
   {EKeys::Q,TEXT("Strafe left"),TEXT("Movement"),{FInputChord(EKeys::Z),FInputChord(EKeys::A,false,false,true,false),FInputChord(EKeys::Left,false,false,true,false)}},
   {EKeys::E,TEXT("Strafe right"),TEXT("Movement"),{FInputChord(EKeys::C),FInputChord(EKeys::D,false,false,true,false),FInputChord(EKeys::Right,false,false,true,false)}},
   {EKeys::LeftShift,TEXT("Run / walk modifier"),TEXT("Movement"),{FInputChord(EKeys::LeftShift)}},
   {EKeys::SpaceBar,TEXT("Jump"),TEXT("Movement"),{FInputChord(EKeys::SpaceBar)}},
   {EKeys::NumLock,TEXT("Autorun"),TEXT("Movement"),{FInputChord(EKeys::Q)}},
   {Action(TEXT("Stop")),TEXT("Stop moving"),TEXT("Movement"),{FInputChord(EKeys::S)}},
   {EKeys::NumPadFour,TEXT("Rotate camera left"),TEXT("Camera"),{FInputChord(EKeys::NumPadFour)}},
   {EKeys::NumPadSix,TEXT("Rotate camera right"),TEXT("Camera"),{FInputChord(EKeys::NumPadSix)}},
   {EKeys::NumPadEight,TEXT("Rotate camera up"),TEXT("Camera"),{FInputChord(EKeys::NumPadEight)}},
   {EKeys::NumPadTwo,TEXT("Rotate camera down"),TEXT("Camera"),{FInputChord(EKeys::NumPadTwo)}},
   {EKeys::Add,TEXT("Zoom camera in"),TEXT("Camera"),{FInputChord(EKeys::Subtract),FInputChord(EKeys::MouseScrollUp)}},
   {EKeys::Subtract,TEXT("Zoom camera out"),TEXT("Camera"),{FInputChord(EKeys::Add),FInputChord(EKeys::MouseScrollDown)}},
   {Action(TEXT("ToggleClassicRendering")),TEXT("Toggle classic rendering"),TEXT("Camera"),{FInputChord(EKeys::V,false,false,true,false)}},
   {Action(TEXT("ToggleWorldView")),TEXT("Show / hide 3D world"),TEXT("Camera"),{FInputChord(EKeys::H,false,false,true,false)}},
   {EKeys::NumPadZero,TEXT("Reset camera"),TEXT("Camera"),{FInputChord(EKeys::NumPadZero)}},
   {EKeys::NumPadFive,TEXT("First person camera"),TEXT("Camera"),{FInputChord(EKeys::Decimal)}},
   {EKeys::NumPadThree,TEXT("Overhead camera"),TEXT("Camera"),{FInputChord(EKeys::NumPadFive)}},
   {EKeys::Tilde,TEXT("Combat mode"),TEXT("Combat"),{FInputChord(EKeys::Tilde)}},
   {EKeys::Home,TEXT("Last attacker"),TEXT("Combat"),{FInputChord(EKeys::Home)}},
   {EKeys::Semicolon,TEXT("Previous monster"),TEXT("Combat"),{FInputChord(EKeys::L)}},
   {EKeys::Apostrophe,TEXT("Next monster"),TEXT("Combat"),{FInputChord(EKeys::Semicolon)}},
   {Action(TEXT("ClosestMonster")),TEXT("Closest monster"),TEXT("Combat"),{FInputChord(EKeys::Apostrophe)}},
   {Action(TEXT("MeleeDecrease")),TEXT("Melee: decrease power"),TEXT("Combat"),{FInputChord(EKeys::Insert)},2},
   {Action(TEXT("MeleeIncrease")),TEXT("Melee: increase power"),TEXT("Combat"),{FInputChord(EKeys::PageUp)},2},
   {Action(TEXT("MeleeLow")),TEXT("Melee: low attack"),TEXT("Combat"),{FInputChord(EKeys::Delete)},2},
   {Action(TEXT("MeleeMedium")),TEXT("Melee: medium attack"),TEXT("Combat"),{FInputChord(EKeys::End)},2},
   {Action(TEXT("MeleeHigh")),TEXT("Melee: high attack"),TEXT("Combat"),{FInputChord(EKeys::PageDown)},2},
   {Action(TEXT("MissileDecrease")),TEXT("Missile: decrease accuracy"),TEXT("Combat"),{FInputChord(EKeys::Insert)},4},
   {Action(TEXT("MissileIncrease")),TEXT("Missile: increase accuracy"),TEXT("Combat"),{FInputChord(EKeys::PageUp)},4},
   {Action(TEXT("MissileLow")),TEXT("Missile: low attack"),TEXT("Combat"),{FInputChord(EKeys::Delete)},4},
   {Action(TEXT("MissileMedium")),TEXT("Missile: medium attack"),TEXT("Combat"),{FInputChord(EKeys::End)},4},
   {Action(TEXT("MissileHigh")),TEXT("Missile: high attack"),TEXT("Combat"),{FInputChord(EKeys::PageDown)},4},
   {Action(TEXT("SpellPrevTab")),TEXT("Magic: previous spell tab"),TEXT("Combat"),{FInputChord(EKeys::Insert)},8},
   {Action(TEXT("SpellNextTab")),TEXT("Magic: next spell tab"),TEXT("Combat"),{FInputChord(EKeys::PageUp)},8},
   {Action(TEXT("SpellPrevious")),TEXT("Magic: previous spell"),TEXT("Combat"),{FInputChord(EKeys::Delete)},8},
   {Action(TEXT("SpellCast")),TEXT("Magic: cast selected spell"),TEXT("Combat"),{FInputChord(EKeys::End)},8},
   {Action(TEXT("SpellNext")),TEXT("Magic: next spell"),TEXT("Combat"),{FInputChord(EKeys::PageDown)},8},
   {Action(TEXT("SpellFirstTab")),TEXT("Magic: first spell tab"),TEXT("Combat"),{FInputChord(EKeys::Insert,false,true,false,false)},8},
   {Action(TEXT("SpellLastTab")),TEXT("Magic: last spell tab"),TEXT("Combat"),{FInputChord(EKeys::PageUp,false,true,false,false)},8},
   {Action(TEXT("SpellFirst")),TEXT("Magic: first spell"),TEXT("Combat"),{FInputChord(EKeys::Delete,false,true,false,false)},8},
   {Action(TEXT("SpellLast")),TEXT("Magic: last spell"),TEXT("Combat"),{FInputChord(EKeys::PageDown,false,true,false,false)},8},
   {EKeys::LeftBracket,TEXT("Previous nearby item"),TEXT("UI"),{FInputChord(EKeys::LeftBracket)}},
   {EKeys::RightBracket,TEXT("Next nearby item"),TEXT("UI"),{FInputChord(EKeys::RightBracket)}},
   {Action(TEXT("ClosestItem")),TEXT("Closest nearby item"),TEXT("UI"),{FInputChord(EKeys::Backslash)}},
   {EKeys::F,TEXT("Use selected object"),TEXT("UI"),{FInputChord(EKeys::R)}},
   {Action(TEXT("Pickup")),TEXT("Pick up selected object"),TEXT("UI"),{FInputChord(EKeys::F)}},
   {Action(TEXT("Examine")),TEXT("Examine selected object"),TEXT("UI"),{FInputChord(EKeys::E)}},
   {Action(TEXT("Chat")),TEXT("Begin chat"),TEXT("UI"),{FInputChord(EKeys::Enter)}},
   {Action(TEXT("ToggleChat")),TEXT("Toggle Chat Entry"),TEXT("UI"),{FInputChord(EKeys::Tab)}},
   {Action(TEXT("ToggleUCM")),TEXT("UCM Start / Stop"),TEXT("UI"),{}},
   {Action(TEXT("QuickShowUI")),TEXT("Quick-show pinned windows (hold)"),TEXT("UI"),{FInputChord(EKeys::LeftControl)}},
   {EKeys::Escape,TEXT("Dismiss window / options"),TEXT("UI"),{FInputChord(EKeys::Escape)}},
   {EKeys::I,TEXT("Inventory"),TEXT("UI"),{FInputChord(EKeys::F12)}},
   {EKeys::P,TEXT("Attributes"),TEXT("CharacterSettings"),{FInputChord(EKeys::F8)}},
   {Action(TEXT("Skills")),TEXT("Skills"),TEXT("CharacterSettings"),{FInputChord(EKeys::F9)}},
   {EKeys::M,TEXT("Spellbook"),TEXT("UI"),{FInputChord(EKeys::F5)}},
   {Action(TEXT("Components")),TEXT("Spell components"),TEXT("UI"),{FInputChord(EKeys::F6)}},
   {EKeys::U,TEXT("Contract journal"),TEXT("UI"),{}},
   {EKeys::O,TEXT("Options"),TEXT("UI"),{FInputChord(EKeys::F11)}},
   {Action(TEXT("ToggleInterface")),TEXT("Show / hide interface"),TEXT("UI"),{FInputChord(EKeys::Z,false,false,true,false)}},
   {Action(TEXT("World")),TEXT("World panel"),TEXT("UI"),{FInputChord(EKeys::F10)}},
   {Action(TEXT("Allegiance")),TEXT("Allegiance"),TEXT("CharacterSettings"),{FInputChord(EKeys::F3)}},
   {Action(TEXT("Fellowship")),TEXT("Fellowship"),TEXT("CharacterSettings"),{FInputChord(EKeys::F4)}},
   {EKeys::G,TEXT("Sit"),TEXT("Emotes"),{FInputChord(EKeys::G)}},
   {EKeys::B,TEXT("Lie down"),TEXT("Emotes"),{FInputChord(EKeys::B)}},
   {EKeys::C,TEXT("Crouch"),TEXT("Emotes"),{FInputChord(EKeys::H)}},
   {EKeys::K,TEXT("Point"),TEXT("Emotes"),{FInputChord(EKeys::K)}},
   {EKeys::J,TEXT("Wave"),TEXT("Emotes"),{FInputChord(EKeys::J)}},
   {Action(TEXT("Ready")),TEXT("Ready"),TEXT("Emotes"),{FInputChord(EKeys::Y)}},
   {Action(TEXT("Laugh")),TEXT("Laugh"),TEXT("Emotes"),{FInputChord(EKeys::I)}},
   {Action(TEXT("Cheer")),TEXT("Cheer"),TEXT("Emotes"),{FInputChord(EKeys::O)}},
   {Action(TEXT("Cry")),TEXT("Cry"),TEXT("Emotes"),{FInputChord(EKeys::U)}},
   {EKeys::Zero,TEXT("Create shortcut"),TEXT("UI"),{FInputChord(EKeys::Zero),FInputChord(EKeys::Zero,false,true,false,false)},QuickslotContext},
  };
  static const FKey Digits[]={EKeys::One,EKeys::Two,EKeys::Three,EKeys::Four,EKeys::Five,EKeys::Six,EKeys::Seven,EKeys::Eight,EKeys::Nine};
  static const TCHAR* Labels[]={TEXT("Shortcut 1"),TEXT("Shortcut 2"),TEXT("Shortcut 3"),TEXT("Shortcut 4"),TEXT("Shortcut 5"),TEXT("Shortcut 6"),TEXT("Shortcut 7"),TEXT("Shortcut 8"),TEXT("Shortcut 9"),TEXT("Shortcut 10"),TEXT("Shortcut 11"),TEXT("Shortcut 12"),TEXT("Shortcut 13"),TEXT("Shortcut 14"),TEXT("Shortcut 15"),TEXT("Shortcut 16"),TEXT("Shortcut 17"),TEXT("Shortcut 18")};
  for(int32 I=0;I<18;++I)
  {
   TArray<FInputChord> Keys;
   if(I<9){Keys.Add(FInputChord(Digits[I]));Keys.Add(FInputChord(Digits[I],false,true,false,false));}
   else Keys.Add(FInputChord(Digits[I-9],false,false,true,false));
   Result.Emplace(Shortcut(I),Labels[I],TEXT("Combat"),MoveTemp(Keys),QuickslotContext);
  }
  static const TCHAR* SpellLabels[]={TEXT("Magic: spell 1"),TEXT("Magic: spell 2"),TEXT("Magic: spell 3"),TEXT("Magic: spell 4"),TEXT("Magic: spell 5"),TEXT("Magic: spell 6"),TEXT("Magic: spell 7"),TEXT("Magic: spell 8"),TEXT("Magic: spell 9"),TEXT("Magic: spell 10"),TEXT("Magic: spell 11"),TEXT("Magic: spell 12")};
  for(int32 I=0;I<12;++I)
  {
   TArray<FInputChord> Keys;
   if(I<9)Keys.Emplace(Digits[I]);
   Result.Emplace(SpellSlot(I),SpellLabels[I],TEXT("Combat"),MoveTemp(Keys),8);
  }
  Result.Append(ACERetailAdditionalActions());
  // Keep the three retail mapping slots intact, including imported keymaps.
  const TMap<FKey,FKey> Controller={
   {EKeys::W,EKeys::Gamepad_LeftStick_Up},{EKeys::S,EKeys::Gamepad_LeftStick_Down},
   {EKeys::Q,EKeys::Gamepad_LeftStick_Left},{EKeys::E,EKeys::Gamepad_LeftStick_Right},
   {EKeys::NumPadFour,EKeys::Gamepad_RightStick_Left},{EKeys::NumPadSix,EKeys::Gamepad_RightStick_Right},
   {EKeys::NumPadEight,EKeys::Gamepad_RightStick_Up},{EKeys::NumPadTwo,EKeys::Gamepad_RightStick_Down},
   {EKeys::SpaceBar,EKeys::Gamepad_FaceButton_Bottom},{EKeys::F,EKeys::Gamepad_FaceButton_Right},
   {Action(TEXT("Examine")),EKeys::Gamepad_FaceButton_Left},{Action(TEXT("Pickup")),EKeys::Gamepad_FaceButton_Top},
   {EKeys::Tilde,EKeys::Gamepad_LeftShoulder},{Action(TEXT("ClosestMonster")),EKeys::Gamepad_LeftTrigger},
   {EKeys::Apostrophe,EKeys::Gamepad_RightShoulder},{EKeys::NumLock,EKeys::Gamepad_LeftThumbstick},
   {EKeys::NumPadZero,EKeys::Gamepad_RightThumbstick},{EKeys::I,EKeys::Gamepad_Special_Right},
   {EKeys::Escape,EKeys::Gamepad_Special_Left},{EKeys::Add,EKeys::Gamepad_DPad_Right},{EKeys::Subtract,EKeys::Gamepad_DPad_Left},
   {Action(TEXT("MeleeMedium")),EKeys::Gamepad_RightTrigger},{Action(TEXT("MissileMedium")),EKeys::Gamepad_RightTrigger},
   {Action(TEXT("SpellCast")),EKeys::Gamepad_RightTrigger},
   {Action(TEXT("MeleeIncrease")),EKeys::Gamepad_DPad_Up},{Action(TEXT("MeleeDecrease")),EKeys::Gamepad_DPad_Down},
   {Action(TEXT("MissileIncrease")),EKeys::Gamepad_DPad_Up},{Action(TEXT("MissileDecrease")),EKeys::Gamepad_DPad_Down},
   {Action(TEXT("SpellNext")),EKeys::Gamepad_DPad_Up},{Action(TEXT("SpellPrevious")),EKeys::Gamepad_DPad_Down}
  };
  for(auto& A:Result){A.DefaultBindings.SetNum(BindingSlots);if(const auto* Key=Controller.Find(A.Key))A.DefaultBindings[3]=FInputChord(*Key);}
  return Result;
 }();
 return List;
}
static int32 Context(FKey Key)
{
 static const TMap<FKey,int32> Contexts=[] {TMap<FKey,int32> Map;for(const auto& A:Actions())Map.Add(A.Key,A.Context);return Map;}();
 return Contexts.FindRef(Key);
}
static int32 Priority(int32 Mode)
{
 if(Mode==AlternateCameraContext)return 3;
 if(Mode==QuickslotContext)return 1;
 return Mode?2:0;
}
static void Load()
{
 if(bLoaded)return; bLoaded=true;
 LiveFileName=TEXT("acclient.keymap");
 FString SavedFileName;
 if(GConfig->GetString(TEXT("ACE.InputBindings"),TEXT("KeymapFileName"),SavedFileName,GGameUserSettingsIni)
    && !SavedFileName.IsEmpty())LiveFileName=FPaths::GetCleanFilename(SavedFileName);
 ApplicationsKey(); // Register imported physical keys before indexing saved chords.
 TSet<FKey> SavedActions;
 for(const auto& A:Actions())
 {
  auto& Bindings=Live.Add(A.Key,DefaultBindings(A)); Bindings.SetNum(BindingSlots);
  for(int32 S=0;S<BindingSlots;++S)
  {
   FString Text; if(!GConfig->GetString(TEXT("ACE.InputBindings"),*FString::Printf(TEXT("%s.%d"),*A.Key.ToString(),S),Text,GGameUserSettingsIni))continue;
   TArray<FString> Fields; Text.ParseIntoArray(Fields,TEXT("|"),false);
   if(Fields.Num()==5||Fields.Num()==6)
   {
    SavedActions.Add(A.Key);
    TArray<FKey> Modifiers;
    if(Fields.Num()==6)
    {
     TArray<FString> Names;Fields[5].ParseIntoArray(Names,TEXT(","),true);
     bool Valid=true;
     for(const FString& Name:Names)
     {
      const FKey Modifier(*Name);
      if(!Modifier.IsValid()||!Modifier.IsGamepadKey()||!Modifier.IsDigital()||Modifier==FKey(*Fields[0])){Valid=false;break;}
      Modifiers.Add(Modifier);
     }
     // A malformed modifier must not silently become a plain button binding.
     if(!Valid){Bindings[S]=FBinding();continue;}
    }
    Bindings[S]=FBinding(FInputChord(FKey(*Fields[0]),Fields[1]==TEXT("1"),Fields[2]==TEXT("1"),Fields[3]==TEXT("1"),Fields[4]==TEXT("1")),Modifiers);
   }
  }
 }
 // Newly exposed actions must not steal an existing player customization.
 for(auto& Pair:Live)if(!SavedActions.Contains(Pair.Key))for(auto& Chord:Pair.Value)
  for(FKey Saved:SavedActions)if(Context(Pair.Key)==Context(Saved) && Chord.Key.IsValid() && Live[Saved].Contains(Chord))Chord=FInputChord();
 IndexBindings();
 TArray<FString> Blocks;GConfig->GetArray(TEXT("ACE.InputBindings"),TEXT("Blocked"),Blocks,GGameUserSettingsIni);
 for(const auto& Text:Blocks)
 {
  TArray<FString> F;Text.ParseIntoArray(F,TEXT("|"),false);
  if(F.Num()==7)LiveBlocked.Add({F[0],FInputChord(FKey(*F[1]),F[2]==TEXT("1"),F[3]==TEXT("1"),F[4]==TEXT("1"),F[5]==TEXT("1")),F[0]==TEXT("QuickslotCommands")?QuickslotContext:FCString::Atoi(*F[6])});
 }
}
static int32 Specificity(const FInputChord& C){return C.bShift+C.bCtrl+C.bAlt+C.bCmd;}
static int32 Specificity(const FBinding& C){return Specificity(static_cast<const FInputChord&>(C))+C.ControllerModifiers.Num();}
static bool Allows(const FInputChord& C,const FInputChord& Input)
{
 return C.Key.IsValid() && C.Key==Input.Key && (!C.bShift||Input.bShift)
  && (!C.bCtrl||Input.bCtrl) && (!C.bAlt||Input.bAlt) && (!C.bCmd||Input.bCmd);
}
static bool Held(const APlayerController* PC,FKey Key)
{
 if(!PC||!PC->PlayerInput)return false;
 // Immediate actions run before ProcessInputStack. Include queued transitions
 // so RT then A in the same frame works, and a released RT cannot remain active.
 if(const auto* State=PC->PlayerInput->GetKeyState(Key))
 {
  const auto& Press=State->EventAccumulator[IE_Pressed];
  const auto& Release=State->EventAccumulator[IE_Released];
  if(!Press.IsEmpty()||!Release.IsEmpty())return Release.IsEmpty()||(!Press.IsEmpty()&&Press.Last()>Release.Last());
  return State->bDown;
 }
 return false;
}
static bool Allows(const FBinding& C,const FInputChord& Input,const APlayerController* PC)
{
 if(!Allows(static_cast<const FInputChord&>(C),Input))return false;
 for(FKey Modifier:C.ControllerModifiers)if(!Held(PC,Modifier))return false;
 return true;
}
bool Matches(FKey Key,const FInputChord& Input,const APlayerController* PC)
{
 Load();if(bEditing)return false;
 // CameraManager registers the alternate map only while the activation is held.
 // Resolve the activation in the base map so it can always be released or rebound.
 static const FKey CameraHold=Action(TEXT("CameraActivateAlternateMode"));
 auto Active=[&](int32 Mode)
 {
  if(Mode==AlternateCameraContext)return Key!=CameraHold && PC && Down(PC,CameraHold);
  return !Mode||Mode==QuickslotContext||Mode==ActiveContext;
 };
 const int32 Mode=Context(Key);
 if(!Active(Mode))return false;
 // Input can already be queued when Override is enabled. Filtering only a
 // Slate event cannot protect the item/spell bars (or other polled actions).
 if(PC&&PC->GetGameInstance())
  if(const auto* Deck=PC->GetGameInstance()->GetSubsystem<UACEActionDeckSubsystem>();Deck&&Deck->ReservesKey(Input))return false;
 const auto* Bindings=Live.Find(Key);if(!Bindings)return Input.Key==Key;
 for(const auto& C:*Bindings)if(Allows(C,Input,PC))
 {
  bool MoreSpecific=false;
  for(const auto& B:LiveBlocked)if(Allows(B.Chord,Input)&&Active(B.Context)
   && (Specificity(B.Chord)>Specificity(C) || (Specificity(B.Chord)==Specificity(C) && Priority(B.Context)>=Priority(Mode))))MoreSpecific=true;
  // Alt+A must strafe rather than also turn. Shift+W still moves while the
  // separate run/walk modifier is held; only an actual chord takes precedence.
  if(const auto* Candidates=PhysicalBindings.Find(Input.Key))for(const auto& Other:*Candidates)if(Other.ActionKey!=Key && Active(Context(Other.ActionKey)))
   if(Allows(Other.Chord,Input,PC) && (Specificity(Other.Chord)>Specificity(C)
    || (Specificity(Other.Chord)==Specificity(C) && Priority(Context(Other.ActionKey))>Priority(Mode))))MoreSpecific=true;
  if(!MoreSpecific)return true;
 }
 return false;
}
bool IsTextEntryFocused()
{
 if(!FSlateApplication::IsInitialized())return false;
 const auto Focus=FSlateApplication::Get().GetKeyboardFocusedWidget();
 // A collapsed/removed panel may retain Slate focus until the next click or
 // portal. Only a visible, enabled path can own typing and suppress hotkeys.
 if(!Focus)return false;
 const FString Type=Focus->GetTypeAsString();
 if(!Type.Contains(TEXT("EditableText")) && !Type.Contains(TEXT("RetailTextEntry")))return false;
 FWidgetPath Path;
 if(!FSlateApplication::Get().GeneratePathToWidgetUnchecked(Focus.ToSharedRef(),Path))return false;
 for(auto W=Focus;W;W=W->GetParentWidget())
  if(!W->GetVisibility().IsVisible()||!W->IsEnabled())return false;
 // DAT panels use our bitmap-font editor rather than Slate's EditableText.
 // Both must own typing before either polled or immediate gameplay bindings.
 return true;
}
static FInputChord CurrentChord(const APlayerController* PC,FKey Physical)
{
 return FInputChord(Physical,
  PC->IsInputKeyDown(EKeys::LeftShift)||PC->IsInputKeyDown(EKeys::RightShift),
  PC->IsInputKeyDown(EKeys::LeftControl)||PC->IsInputKeyDown(EKeys::RightControl),
  PC->IsInputKeyDown(EKeys::LeftAlt)||PC->IsInputKeyDown(EKeys::RightAlt),
  PC->IsInputKeyDown(EKeys::LeftCommand)||PC->IsInputKeyDown(EKeys::RightCommand));
}
static bool Check(const APlayerController* PC,FKey Key,bool bPressed)
{
 ACE_HUNT_SCOPE(CheckInput);
 Load(); if(!PC || bEditing)return false;
 const auto* Bindings=Live.Find(Key);
 // Most actions have no physical input this tick. Resolve focus and modifiers
 // only on a hit, keeping changes of keyboard focus within a frame visible.
 if(!Bindings)return (bPressed?PC->WasInputKeyJustPressed(Key):PC->IsInputKeyDown(Key))
  && !IsTextEntryFocused() && Matches(Key,CurrentChord(PC,Key),PC);
 for(const auto& C:*Bindings)
  if(C.Key.IsValid() && ((bPressed||C.Key==EKeys::MouseScrollUp||C.Key==EKeys::MouseScrollDown)?PC->WasInputKeyJustPressed(C.Key):PC->IsInputKeyDown(C.Key))
   // Wheel zoom is applied once by the axis handler, with fractional deltas.
   // Other actions use the wheel as a one-frame pulse, including held actions.
   && (bPressed || (Key!=EKeys::Add && Key!=EKeys::Subtract) || (C.Key!=EKeys::MouseScrollUp && C.Key!=EKeys::MouseScrollDown))
   && !IsTextEntryFocused() && Matches(Key,CurrentChord(PC,C.Key),PC))return true;
 return false;
}
bool Down(const APlayerController* PC,FKey Key){return Check(PC,Key,false);}
bool Pressed(const APlayerController* PC,FKey Key){return Check(PC,Key,true);}
FKey StickDirectionKey(FKey Axis,float V)
{
 if(Axis==EKeys::Gamepad_LeftX)return V>=0?EKeys::Gamepad_LeftStick_Right:EKeys::Gamepad_LeftStick_Left;
 if(Axis==EKeys::Gamepad_LeftY)return V>=0?EKeys::Gamepad_LeftStick_Up:EKeys::Gamepad_LeftStick_Down;
 if(Axis==EKeys::Gamepad_RightX)return V>=0?EKeys::Gamepad_RightStick_Right:EKeys::Gamepad_RightStick_Left;
 if(Axis==EKeys::Gamepad_RightY)return V>=0?EKeys::Gamepad_RightStick_Up:EKeys::Gamepad_RightStick_Down;
 return FKey();
}
float Value(const APlayerController* PC,FKey ActionKey)
{
 if(!Down(PC,ActionKey))return 0.f;
 float Result=0.f;
 const auto* Bindings=Live.Find(ActionKey);if(!Bindings)return 1.f;
 for(const auto& C:*Bindings)
 {
  if(!C.Key.IsValid() || !(PC->IsInputKeyDown(C.Key)||((C.Key==EKeys::MouseScrollUp||C.Key==EKeys::MouseScrollDown)&&PC->WasInputKeyJustPressed(C.Key)))
     || !Matches(ActionKey,CurrentChord(PC,C.Key),PC))continue;
  float Amount=1.f;
  for(FKey Axis:{EKeys::Gamepad_LeftX,EKeys::Gamepad_LeftY,EKeys::Gamepad_RightX,EKeys::Gamepad_RightY})
   if(C.Key==StickDirectionKey(Axis,1.f)||C.Key==StickDirectionKey(Axis,-1.f))
    Amount=FMath::Clamp((FMath::Abs(PC->GetInputAnalogKeyState(Axis))-.2f)/.8f,0.f,1.f);
  Result=FMath::Max(Result,Amount);
 }
 return Result;
}
float MovementAxis(const APlayerController* PC,FKey Positive,FKey Negative,const TMap<FKey,uint64>& PressOrder,
 FKey AdditionalPositive,FKey AdditionalNegative,uint64 AfterPress)
{
 if(!PC)return 0.f;
 auto Latest=[&](FKey ActionKey)
 {
  uint64 Order=0;
  if(const auto* Bindings=Live.Find(ActionKey))for(const auto& Binding:*Bindings)
  {
   if(Binding.Key.IsValid() && PC->IsInputKeyDown(Binding.Key)&&Matches(ActionKey,CurrentChord(PC,Binding.Key),PC))
    Order=FMath::Max(Order,PressOrder.FindRef(Binding.Key));
  }
  return Order;
 };
 auto ActiveValue=[&](FKey Key)
 {
  return Key.IsValid() && (!AfterPress || Latest(Key)>AfterPress) ? Value(PC,Key) : 0.f;
 };
 const float P=FMath::Max(ActiveValue(Positive),ActiveValue(AdditionalPositive));
 const float N=FMath::Max(ActiveValue(Negative),ActiveValue(AdditionalNegative));
 if(!P||!N)return P?P:-N;
 return FMath::Max(Latest(Positive),Latest(AdditionalPositive))>=FMath::Max(Latest(Negative),Latest(AdditionalNegative))?1.f:-1.f;
}
void BeginEdit(){Load();Draft=Live;DraftBlocked=LiveBlocked;DraftFileName=LiveFileName;bEditing=true;}
void Reload(){bLoaded=false;bEditing=false;ActiveContext=1;Live.Reset();Draft.Reset();LiveBlocked.Reset();DraftBlocked.Reset();Load();}
void Defaults(){DraftFileName=TEXT("acclient.keymap");DraftBlocked.Reset();for(const auto& A:Actions()){auto& B=Draft.FindOrAdd(A.Key);B=DefaultBindings(A);B.SetNum(BindingSlots);}}
void Revert(){Draft=Live;DraftBlocked=LiveBlocked;DraftFileName=LiveFileName;}
void Cancel(){Revert();bEditing=false;}
void ReplaceBlockedBindings(const TSet<FString>& Groups,const TArray<FBlockedBinding>& Bindings)
{
 if(!bEditing)return;
 DraftBlocked.RemoveAll([&](const FBlockedBinding& B){return Groups.Contains(B.Group);});
 DraftBlocked.Append(Bindings);
}
const TArray<FBlockedBinding>& GetBlockedBindings(){Load();return bEditing?DraftBlocked:LiveBlocked;}
bool IsEditing(){return bEditing;}
FString GetKeymapFileName(){Load();return bEditing?DraftFileName:LiveFileName;}
void SetKeymapFileName(const FString& Name){if(bEditing&&!Name.IsEmpty())DraftFileName=FPaths::GetCleanFilename(Name);}
FInputChord Get(FKey Key,int32 Slot){Load();const auto* B=(bEditing?Draft:Live).Find(Key);return B&&B->IsValidIndex(Slot)?static_cast<const FInputChord&>((*B)[Slot]):FInputChord();}
FString LiveBindingLabel(FKey ActionKey)
{
 Load();
 if(const auto* Bindings=Live.Find(ActionKey))
  for(const auto& Binding:*Bindings)
   if(Binding.Key.IsValid())
   {
    FString Label;
    for(FKey Modifier:Binding.ControllerModifiers)Label+=Modifier.GetDisplayName().ToString()+TEXT("+");
    return Label+Binding.GetInputText().ToString();
   }
 return {};
}
FKey LiveKeyboardKey(FKey ActionKey)
{
 Load();
 if(const auto* Bindings=Live.Find(ActionKey))
  for(const auto& Binding:*Bindings)
   if(Binding.Key.IsValid() && !Binding.Key.IsGamepadKey() && !Binding.Key.IsAxis1D()
      && Binding.ControllerModifiers.IsEmpty() && !Binding.HasAnyModifierKeys())return Binding.Key;
 return FKey();
}
uint32 LiveRevision(){Load();return BindingRevision;}
TArray<FKey> GetControllerModifiers(FKey Key,int32 Slot)
{Load();const auto* B=(bEditing?Draft:Live).Find(Key);return B&&B->IsValidIndex(Slot)?(*B)[Slot].ControllerModifiers:TArray<FKey>();}
void Set(FKey Key,int32 Slot,FInputChord Chord,const TArray<FKey>& ControllerModifiers)
{
 if(!bEditing||Slot<0||Slot>=BindingSlots)return;
 const FBinding Binding(Chord,ControllerModifiers);
 if(Chord.Key.IsValid()&&Binding.ControllerModifiers.IsEmpty())DraftBlocked.RemoveAll([&](const FBlockedBinding& B){return B.Context==Context(Key)&&B.Chord==Chord;});
 if(Chord.Key.IsValid())for(auto& Pair:Draft)if(Context(Pair.Key)==Context(Key))for(auto& C:Pair.Value)if(C==Binding)C=FBinding();
 auto& B=Draft.FindOrAdd(Key);B.SetNum(BindingSlots);B[Slot]=Binding;
}
TArray<FString> MonsterCycleConflicts(bool bRelease)
{
 TArray<FString> Conflicts;
 if(!bEditing)return Conflicts;
 for(const auto& ActionDef:Actions())
 {
  if(ActionDef.Context!=2 && ActionDef.Context!=4 && ActionDef.Context!=8)continue;
  // Retail selects the active combat map before global actions. Offer the
  // player a choice for overlapping keyboard bindings on the two cycle keys.
  for(int32 Slot=0;Slot<3;++Slot)
  {
   const FInputChord Combat=Get(ActionDef.Key,Slot);
   if(!Combat.Key.IsValid() || !GetControllerModifiers(ActionDef.Key,Slot).IsEmpty())continue;
   for(FKey Cycle:{EKeys::Semicolon,EKeys::Apostrophe})
    for(int32 I=0;I<3;++I)
     if(Combat==Get(Cycle,I) && GetControllerModifiers(Cycle,I).IsEmpty())
     {
      Conflicts.AddUnique(FString::Printf(TEXT("%s also uses %s"),ActionDef.Label,*Combat.GetInputText().ToString()));
      if(bRelease)Set(ActionDef.Key,Slot,FInputChord());
     }
  }
 }
 return Conflicts;
}
void Commit()
{
 if(!bEditing)return; Live=Draft;LiveBlocked=DraftBlocked;LiveFileName=DraftFileName;bEditing=false;
 GConfig->SetString(TEXT("ACE.InputBindings"),TEXT("KeymapFileName"),*LiveFileName,GGameUserSettingsIni);
 IndexBindings();
 for(const auto& Pair:Live)for(int32 S=0;S<Pair.Value.Num();++S)
 {
  const auto& C=Pair.Value[S]; FString Value=FString::Printf(TEXT("%s|%d|%d|%d|%d"),*C.Key.ToString(),C.bShift,C.bCtrl,C.bAlt,C.bCmd);
  if(!C.ControllerModifiers.IsEmpty())
  {
   TArray<FString> Names;for(FKey Modifier:C.ControllerModifiers)Names.Add(Modifier.ToString());
   Value+=TEXT("|")+FString::Join(Names,TEXT(","));
  }
  GConfig->SetString(TEXT("ACE.InputBindings"),*FString::Printf(TEXT("%s.%d"),*Pair.Key.ToString(),S),*Value,GGameUserSettingsIni);
 }
 TArray<FString> Blocks;
 for(const auto& B:LiveBlocked){const auto& C=B.Chord;Blocks.Add(FString::Printf(TEXT("%s|%s|%d|%d|%d|%d|%d"),*B.Group,*C.Key.ToString(),C.bShift,C.bCtrl,C.bAlt,C.bCmd,B.Context));}
 GConfig->SetArray(TEXT("ACE.InputBindings"),TEXT("Blocked"),Blocks,GGameUserSettingsIni);
 GConfig->Flush(false,GGameUserSettingsIni);
}
}
