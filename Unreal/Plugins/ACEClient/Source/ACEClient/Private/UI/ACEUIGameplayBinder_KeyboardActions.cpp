#include "UI/ACEUIGameplayBinder.h"
#include "UI/ACEUICanvasWidget.h"
#include "UI/ACEUIElementManager.h"
#include "UI/ACERetailTextEntry.h"
#include "ACEInputBindings.h"
#include "ACEClientSubsystem.h"
#include "ACEPlayerController.h"
#include "ACERetailSelection.h"
#include "ACEOpcodes.h"
#include "Blueprint/WidgetTree.h"
#include "Components/EditableTextBox.h"
#include "Components/TextBlock.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "HighResScreenshot.h"
#include "Styling/CoreStyle.h"

void UACEUIGameplayBinder::CycleKeyboardSelection(const FString& Kind, int32 Direction)
{
 const auto Session = Client ? Client->GetSession() : nullptr;
 if (!Session) return;
 const int32 Selected = Session->GetSelectedObject().Guid;
 if (Kind == TEXT("Fellow"))
 {
  // ClientFellowshipSystem walks membership order, including self, without a radar limit.
  const auto& Members = Session->GetFellowship().Members;
  const int32 Current = Members.IndexOfByPredicate([&](const auto& Member) { return Member.Guid == Selected; });
  const int32 Step = Direction < 0 ? -1 : 1;
  int32 Index = Current == INDEX_NONE ? (Step < 0 ? 0 : -1) : Current;
  for (int32 Count = 0; Count < Members.Num(); ++Count)
  {
   Index = (Index + Step + Members.Num()) % Members.Num();
   const int32 Guid = Members[Index].Guid;
   if (!Guid || !Session->GetWorldObjects().Contains(Guid)) continue;
   if (Guid != Selected) Client->SelectObject(Guid);
   break;
  }
  return;
 }
 FACEPosition Self = Session->GetPlayerPosition();
 if (PlayerController) PlayerController->TryGetLocallyPredictedPosition(Self);
 using ACERetailSelection::EKind;
 const EKind Type = Kind == TEXT("Player") ? EKind::Player :
     Kind == TEXT("Corpse") ? EKind::UnopenedCorpse : EKind::Compass;
 const bool Physical = CombatMode == int32(ACECombatMode::Melee) || CombatMode == int32(ACECombatMode::Missile);
 const int32 Guid = ACERetailSelection::Find(*Session, Self, Type, Direction, 0, Physical, &KeyboardOpenedCorpses);
 if (Guid && Guid != Selected) Client->SelectObject(Guid);
 if (Type == EKind::UnopenedCorpse && PlayerController)
 {
  // Both retail commands use the resulting selection. When all corpses have
  // been visited, a still-selected corpse can be used again.
  const int32 UseGuid = Session->GetSelectedObject().Guid;
  const auto* Object = Session->GetWorldObjects().Find(UseGuid);
  if (Object && Object->IsCorpse() && Object->IsSelectableWorldObject())
   PlayerController->InteractWithObject(UseGuid);
 }
}

void UACEUIGameplayBinder::HandleStackAmountCommitted(const FText& Text,ETextCommit::Type Method)
{
 if(Method!=ETextCommit::OnCleared && StackAmountEntryGuid==LastSelection.Guid)
 {
  const FString Value=Text.ToString().TrimStartAndEnd();
  // Retail commits on accept/focus loss, clamps empty/zero to one and excess to the stack size.
  SelectedStackAmount=int32(FMath::Clamp<int64>(FCString::Atoi64(*Value),1,FMath::Max(1,SelectedStackMax)));
 }
 if(StackAmountEntry)StackAmountEntry->SetText(FText::AsNumber(SelectedStackAmount,&FNumberFormattingOptions::DefaultNoGrouping()));
 RefreshSelectionOverlay();
 RefreshVendorOverlays();
}

void UACEUIGameplayBinder::RefreshStackAmountEntry(bool bShow)
{
 if(!Canvas || !Manager || !Canvas->WidgetTree)return;
 if(SelectionStackAmountLabel)SelectionStackAmountLabel->SetVisibility(ESlateVisibility::Collapsed);
 if(!bShow){if(StackAmountEntry)StackAmountEntry->SetVisibility(ESlateVisibility::Collapsed);return;}
 if(!StackAmountEntry)
 {
  StackAmountEntry=Canvas->WidgetTree->ConstructWidget<UACERetailTextEntry>();
  StackAmountEntry->bDigitsOnly=true;
  StackAmountEntry->bSelectAllOnFocus=true;
  StackAmountEntry->MaxLength=10;
  const auto Entry=Manager->FindElementByName(TEXT("StackSizeEntryBox"));
  StackAmountEntry->SetRetailElement(Canvas->GetResourceResolver(),Entry);
  if(Entry)StackAmountEntry->ContentMargins=Entry->TextMargins;
  StackAmountEntry->OnTextCommitted.AddDynamic(this,&UACEUIGameplayBinder::HandleStackAmountCommitted);
 }
 if(!StackAmountEntry->HasKeyboardFocus() || StackAmountEntryGuid!=LastSelection.Guid)
  StackAmountEntry->SetText(FText::AsNumber(SelectedStackAmount,&FNumberFormattingOptions::DefaultNoGrouping()));
 StackAmountEntryGuid=LastSelection.Guid;
 StackAmountEntry->SetVisibility(ESlateVisibility::Visible);
 Canvas->PlaceWidgetAtElement(StackAmountEntry,Manager->FindElementByName(TEXT("StackSizeEntryBox")),526);
}

void UACEUIGameplayBinder::PollAdditionalKeyboardActions(APlayerController* PC)
{
 auto Pressed=[&](const TCHAR* Name){return ACEInputBindings::Pressed(PC,ACEInputBindings::Action(Name));};
 if(Pressed(TEXT("SelectionPreviousSelection")))
 {
  const int32 Previous=Client->GetPreviousSelectedObjectGuid();
  FACEWorldObject Target;
  if(Previous && Client->GetWorldObject(Previous,Target) && !TryCompletePendingUseWithTarget(Previous))
   Client->SelectObject(Previous);
 }
 if(Pressed(TEXT("SelectionSelf")))
 {if(!TryCompletePendingUseWithTarget(Client->GetPlayerGuid()))Client->SelectObject(Client->GetPlayerGuid());}
 for(const TCHAR* Kind:{TEXT("Player"),TEXT("CompassItem"),TEXT("Fellow")})
 {
  const FString Prefix=TEXT("Selection");
  if(Pressed(*(Prefix+TEXT("Closest")+Kind)))CycleKeyboardSelection(Kind,0);
  else if(Pressed(*(Prefix+TEXT("Previous")+Kind)))CycleKeyboardSelection(Kind,-1);
  else if(Pressed(*(Prefix+TEXT("Next")+Kind)))CycleKeyboardSelection(Kind,1);
 }
 if(Pressed(TEXT("SelectionUseClosestUnopenedCorpse")))CycleKeyboardSelection(TEXT("Corpse"),0);
 else if(Pressed(TEXT("SelectionUseNextUnopenedCorpse")))CycleKeyboardSelection(TEXT("Corpse"),1);
 FACEWorldObject Item;
 const bool Owned=Client->GetWorldObject(Client->GetSelectedObject().Guid,Item) && Client->IsOwnedInventoryItem(Item);
 if(Pressed(TEXT("SelectionSplitStack")) && Item.StackSize>1)
 {
  RefreshSelectionOverlay();
  if(StackAmountEntry)StackAmountEntry->SetKeyboardFocus();
  return;
 }
 if(Pressed(TEXT("SelectionDrop")) && Owned && !Client->IsUseBusy())
 {
  const int32 Amount=FMath::Clamp(SelectedStackAmount,1,FMath::Max(1,Item.StackSize));
  if(!Item.CanDropToWorld())PostInventorySystemMessage(TEXT("You cannot drop that item."));
  else if(Amount<Item.StackSize)
  {
   TrackInventoryStackSplit(InventorySelectionSplit,Item,Amount);InventorySelectionSplit.bToWorld=true;
   Client->SendStackableSplitTo3D(Item.Guid,Amount);
  }
  else Client->SendDropItem(Item.Guid);
 }
 if(Pressed(TEXT("SelectionGive")))
 {
  // CPlayerSystem::OnAction(SelectionGive): select a recipient, then an item.
  // Keep that recipient through inventory/stock browsing, then use retail's
  // ItemHolder handoff and return selection to it. Never enter Use targeting.
  CancelPendingUseWith();
  const int32 TargetGuid=Client->GetGiveRecipientGuid();
  FACEWorldObject Target;
  if(!Owned) PostInventorySystemMessage(TEXT("Select an item in your inventory to give."));
  else if(!TargetGuid || TargetGuid==Item.Guid || TargetGuid==Client->GetPlayerGuid()
      || !Client->GetWorldObject(TargetGuid,Target) || Target.bDying || !Target.IsGiveOrCreatureTarget())
   PostInventorySystemMessage(TEXT("You must select a creature or a character to give that to."));
  else if(Client->IsUseBusy()) PostInventorySystemMessage(TEXT("You're too busy!"));
  else if(Client->GetTradeSelfItems().Contains(Item.Guid))
   PostInventorySystemMessage(TEXT("That item is already being traded."));
  else
  {
   const int32 Amount=FMath::Clamp(SelectedStackAmount,1,FMath::Max(1,Item.StackSize));
   if(Target.IsVendor())
   {
    if(OpenVendorGuid==TargetGuid) AddInventoryGuidToVendorSellCart(Item.Guid,Amount);
    else if(PlayerController)
    {
     PendingVendorSellTargetGuid=TargetGuid;PendingVendorSellGuid=Item.Guid;PendingVendorSellAmount=Amount;
     PlayerController->InteractWithObject(TargetGuid);
    }
   }
   else if(!TryOpenTradeForDraggedItem(Target,Item.Guid,Amount))
   {
    if(PlayerController)PlayerController->BeginUseApproach(TargetGuid,Target.UseRadius>0?Target.UseRadius:.6f,false,false);
    PendingVendorSellGuid=PendingVendorSellTargetGuid=0;VendorSellCart.Reset();VendorSellSelectedGuid=0;
    Client->SendGiveObjectRequest(TargetGuid,Item.Guid,Amount);
   }
   Client->SelectObject(TargetGuid);
  }
 }
 struct FEmote {const TCHAR* Action;uint32 Motion;bool Hold;};
 static const FEmote Emotes[]={
  {TEXT("AFKState"),0x4300011bu,true},{TEXT("BlowKiss"),0x1300007cu,false},
  {TEXT("BeSeeingYou"),0x1300007bu,false},{TEXT("BowDeep"),0x1300007du,false},
  {TEXT("TapFootState"),0x430000f5u,true},{TEXT("ThinkerState"),0x43000147u,true},
  {TEXT("Winded"),0x1300009au,false},{TEXT("Woah"),0x13000099u,false},{TEXT("YMCA"),0x1200009bu,false}};
 for(const auto& E:Emotes)if(Pressed(E.Action))PlayEmoteHotkey(E.Motion,E.Hold);
}
