#include "Mods/ACEPluginDesktop.h"
#include "Mods/ACEPluginPresentation.h"
#include "Mods/ACEPluginStyle.h"
#include "Mods/ACEPluginIcon.h"
#include "Mods/ACEActionDeckSubsystem.h"
#include "Mods/ACEActionDeckLayout.h"
#include "Mods/ACEPluginOrder.h"
#include "Widgets/Images/SImage.h"
#include "Mods/ACEPluginSubsystem.h"
#include "ACEClientSubsystem.h"
#include "ACEPlayerController.h"
#include "Mobile/ACEMobileWidget.h"
#include "ACERuntimeOptions.h"
#include "UI/ACEUIElementManager.h"
#include "Engine/GameInstance.h"
#include "Engine/GameViewportClient.h"
#include "Framework/Application/SlateApplication.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/SOverlay.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Text/STextBlock.h"
#include "Brushes/SlateRoundedBoxBrush.h"
#include "Styling/CoreStyle.h"

namespace
{
    const FString BarId = TEXT("__bar");
    const FVector2D WaypointArrowFrameSize(290,225);
    void ResizeWaypointArrow(UACEPluginSubsystem& Host, FVector2D Delta, bool Save)
    {
        // Project the drag onto the frame diagonal so both axes resize the readout uniformly.
        const double Change = FVector2D::DotProduct(Delta, WaypointArrowFrameSize) / WaypointArrowFrameSize.SizeSquared();
        Host.SetWaypointArrowScale(Host.WaypointArrowScale() + Change, Save);
    }
    // Hunt Ledger was fixed-size; its old .size entry stored a snapshot with
    // editor chrome. Only new user resizes should override its automatic height.
    FString SizeKey(const FString& Id){return Id+(Id==TEXT("huntledger")?TEXT(".body_size"):TEXT(".size"));}
    const FButtonStyle& DockButtonStyle(){return FACEPluginStyle::Current()->DockButton;}
    TSharedRef<SWidget> DockIcon(const FString& Id)
    {return SNew(SBox).WidthOverride(26).HeightOverride(26)[SNew(SACEPluginIcon).Id(Id)];}
    TSharedRef<STextBlock> Caption(const FString& Text, int32 Size = 12)
    { return SNew(SACEPluginText).Text(FText::FromString(Text)).Font(FCoreStyle::GetDefaultFontStyle("Regular",Size)); }

    class SPluginFrame : public SCompoundWidget
    {
    public:
        SLATE_BEGIN_ARGS(SPluginFrame) : _Host(nullptr), _Frameless(false), _CompactWhenLocked(false), _Minimized(false) {}
            SLATE_ATTRIBUTE(FString, Title)
            SLATE_ARGUMENT(UACEPluginSubsystem*, Host)
            SLATE_ARGUMENT(FString, WindowId)
            SLATE_ARGUMENT(bool, Frameless)
            SLATE_ARGUMENT(TFunction<void(FVector2D,bool)>, Move)
            SLATE_ARGUMENT(TFunction<void(FVector2D,bool)>, Resize)
            SLATE_ARGUMENT(TFunction<void()>, Raise)
            SLATE_ARGUMENT(TFunction<void()>, Close)
            SLATE_ARGUMENT(bool, CompactWhenLocked)
            SLATE_ATTRIBUTE(bool, Locked)
            SLATE_ARGUMENT(TFunction<bool()>, CanManipulate)
            SLATE_ATTRIBUTE(bool, Minimized)
            SLATE_ARGUMENT(TFunction<void()>, ToggleMinimized)
            SLATE_DEFAULT_SLOT(FArguments, Content)
        SLATE_END_ARGS()
        void Construct(const FArguments& Args)
        {
            Host=Args._Host;Id=Args._WindowId;
            Retail=Host.IsValid()?FACEPluginStyle::Use(Host.Get(),Id):FACEPluginStyle::Current();
            ArtworkReady=Retail->HasDatArtwork();
            SetClipping(EWidgetClipping::ClipToBounds);
            Move = Args._Move; Resize = Args._Resize; Raise = Args._Raise;
            Locked=Args._Locked;
            Frameless=Args._Frameless;
            CanManipulate=Args._CanManipulate;
            if(Frameless)
            {
                if(Id==TEXT("waypoint.arrow"))
                    ChildSlot[SNew(SOverlay)
                        +SOverlay::Slot()[Args._Content.Widget]
                        +SOverlay::Slot().HAlign(HAlign_Right).VAlign(VAlign_Bottom)[MakeResizeGrip()]];
                else ChildSlot[Args._Content.Widget];
                return;
            }
            auto Title = SNew(SHorizontalBox);
            const bool IsBar=bool(Args._ToggleMinimized);
            if(IsBar)
            {
                Title->AddSlot().FillWidth(1).HAlign(HAlign_Center).VAlign(VAlign_Center)
                    [SNew(SBox).WidthOverride(22).HeightOverride(2)
                    [SNew(SBorder).BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush")).BorderBackgroundColor(FLinearColor(.6f,.65f,.7f))]];
                Title->AddSlot().AutoWidth()[SNew(SACEPluginButton).ContentPadding(FMargin(FACEPluginStyle::ChromeButtonPadding)).Tag(TEXT("PluginBarMinimize")).ButtonStyle(&DockButtonStyle()).IsFocusable(false)
                    .ToolTip(FACEPluginStyle::Tooltip(TAttribute<FText>::CreateLambda([Mini=Args._Minimized](){return FText::FromString(Mini.Get()?TEXT("Expand plugin bar"):TEXT("Minimize plugin bar"));})))
                    .OnClicked_Lambda([Toggle=Args._ToggleMinimized](){Toggle();return FReply::Handled();})
                    [SNew(SACEPluginText).Font(FCoreStyle::GetDefaultFontStyle("Bold",12))
                        .Text_Lambda([Mini=Args._Minimized](){return FText::FromString(Mini.Get()?TEXT("+"):TEXT("-"));})]];
            }
            else Title->AddSlot().FillWidth(1).VAlign(VAlign_Center)[SNew(SACEPluginText).Text_Lambda([Title=Args._Title]{return FText::FromString(Title.Get());}).Font(FCoreStyle::GetDefaultFontStyle("Regular",12))];
            if(!IsBar&&Host.IsValid())Title->AddSlot().AutoWidth()[SNew(SACEPluginButton).ContentPadding(FMargin(FACEPluginStyle::ChromeButtonPadding)).Tag(TEXT("PluginFramePin"))
                .IsFocusable(false).ButtonStyle(&Retail->DockButton)
                .ToolTip(FACEPluginStyle::Tooltip(FText::FromString(TEXT("Pin and hide frame. Hold Quick-show pinned windows to move or unpin."))))
                .OnClicked_Lambda([H=Host,Window=Id]{if(H.IsValid())H->SetPluginWindowPinned(Window,!H->IsPluginWindowPinned(Window));return FReply::Handled();})
                [SNew(SACEPluginText).Font(FCoreStyle::GetDefaultFontStyle("Regular",12))
                    .Text_Lambda([H=Host,Window=Id]{return FText::FromString(H.IsValid()&&H->IsPluginWindowPinned(Window)?TEXT("Unpin"):TEXT("Pin"));})]];
            if (Args._Close) Title->AddSlot().AutoWidth()[SNew(SACEPluginButton).ContentPadding(FMargin(FACEPluginStyle::ChromeButtonPadding)).IsFocusable(false).ButtonStyle(&DockButtonStyle())
                .ToolTip(FACEPluginStyle::Tooltip(FText::FromString(TEXT("Hide window (plugin keeps running)"))))
                .OnClicked_Lambda([Close=Args._Close](){Close();return FReply::Handled();})[Caption(TEXT("X"))]];
            ChildSlot[SNew(SBorder).BorderImage(&Retail->Frame).Padding(IsBar?0:3)
                [SNew(SVerticalBox)
                +SVerticalBox::Slot().AutoHeight()[SNew(SBox).HeightOverride(IsBar?18:ACELedger::HeaderHeight)
                    .Tag(Args._CompactWhenLocked?FName(TEXT("LedgerHeader")):FName(NAME_None))
                    .Visibility_Lambda([Lock=Locked]{return Lock.Get(false)?EVisibility::Collapsed:EVisibility::Visible;})
                    [SNew(SBorder).Tag(IsBar?TEXT("PluginBarHandle"):TEXT("PluginWindowHandle")).BorderImage(&Retail->TitleBackground)
                    .Padding(IsBar?0:3)
                    .ToolTip(FACEPluginStyle::Tooltip(TAttribute<FText>::CreateLambda([this](){return FText::FromString(CanManipulate&&!CanManipulate()?TEXT("Unlock the UI or hold Quick-show pinned windows to move"):TEXT("Drag to move"));})))
                    .Cursor_Lambda([this](){return CanManipulate&&!CanManipulate()?EMouseCursor::Default:EMouseCursor::CardinalCross;})
                    .OnMouseButtonDown_Lambda([this](const FGeometry&, const FPointerEvent& E)
                    {
                        if(E.GetEffectingButton()!=EKeys::LeftMouseButton)return FReply::Unhandled();
                        if(!Move||(CanManipulate&&!CanManipulate()))return FReply::Handled();
                        Dragging=true;return FReply::Handled().CaptureMouse(SharedThis(this));
                    })[Title]]]
                +SVerticalBox::Slot().FillHeight(1)[SNew(SBox).Padding(0,IsBar?0:3)
                    .Tag(Args._CompactWhenLocked?FName(TEXT("LedgerContent")):FName(NAME_None))
                    .Visibility_Lambda([Mini=Args._Minimized](){return Mini.Get(false)?EVisibility::Collapsed:EVisibility::Visible;})[Args._Content.Widget]]
                +SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Right)[MakeResizeGrip()]]];
        }
        virtual void Tick(const FGeometry& G,double Time,float Delta) override
        {
            SCompoundWidget::Tick(G,Time,Delta);
            if(!Host.IsValid())return;
            bool ArtworkChanged=false;
            if(!ArtworkReady){Retail->Refresh();ArtworkChanged=ArtworkReady=Retail->HasDatArtwork();}
            const float Opacity=Host->GetPluginWindowOpacity(Id);
            const bool Hide=Host->IsPluginWindowChromeHidden(Id);
            if(!ArtworkChanged&&LastOpacity==Opacity&&LastHidden==Hide)return;
            LastOpacity=Opacity;LastHidden=Hide;Retail->SetWindowAppearance(Opacity,Hide);
            // Brush updates repaint the existing tree, preserving menus, focus and scroll.
            TFunction<void(SWidget&)> Repaint=[&](SWidget& W){W.Invalidate(ArtworkChanged?EInvalidateWidgetReason::Layout|EInvalidateWidgetReason::Paint:EInvalidateWidgetReason::Paint);
                if(auto* Children=W.GetChildren())for(int32 I=0;I<Children->Num();++I)Repaint(Children->GetChildAt(I).Get());};
            Repaint(*this);
        }
        virtual FReply OnPreviewMouseButtonDown(const FGeometry&,const FPointerEvent& E) override
        {
            if(Raise)Raise();
            return FReply::Unhandled();
        }
        virtual FReply OnMouseButtonDown(const FGeometry& G,const FPointerEvent& E) override
        {
            if(!Frameless||E.GetEffectingButton()!=EKeys::LeftMouseButton||(CanManipulate&&!CanManipulate()))return FReply::Unhandled();
            const auto At=G.AbsoluteToLocal(E.GetScreenSpacePosition());
            Resizing=Resize&&At.X>=G.GetLocalSize().X-24&&At.Y>=G.GetLocalSize().Y-24;
            if(!Resizing&&!Move)return FReply::Unhandled();
            Dragging=!Resizing;return FReply::Handled().CaptureMouse(SharedThis(this));
        }
        virtual FReply OnMouseMove(const FGeometry& G,const FPointerEvent& E) override
        {
            if((!Dragging&&!Resizing)||!HasMouseCapture())return FReply::Unhandled();
            auto& Action=Resizing?Resize:Move;
            if(CanManipulate&&!CanManipulate())
            {Action(FVector2D::ZeroVector,true);Dragging=Resizing=false;return FReply::Handled().ReleaseMouseCapture();}
            Action(G.AbsoluteToLocal(E.GetScreenSpacePosition())-G.AbsoluteToLocal(E.GetLastScreenSpacePosition()),false);
            return FReply::Handled();
        }
        virtual FReply OnMouseButtonUp(const FGeometry&,const FPointerEvent& E) override
        {
            if((!Dragging&&!Resizing)||E.GetEffectingButton()!=EKeys::LeftMouseButton)return FReply::Unhandled();
            auto& Action=Resizing?Resize:Move;Action(FVector2D::ZeroVector,true);Dragging=Resizing=false;return FReply::Handled().ReleaseMouseCapture();
        }
        virtual void OnMouseCaptureLost(const FCaptureLostEvent& E) override
        { if(Dragging)Move(FVector2D::ZeroVector,true);if(Resizing&&Resize)Resize(FVector2D::ZeroVector,true);Dragging=Resizing=false;SCompoundWidget::OnMouseCaptureLost(E); }
    private:
        TSharedRef<SWidget> MakeResizeGrip()
        {
            return SNew(SBorder).Tag(TEXT("PluginResizeGrip")).Padding(Frameless?FMargin(5,2):FMargin(12,2))
                .Visibility_Lambda([this]{return Resize&&(!CanManipulate||CanManipulate())?EVisibility::Visible:EVisibility::Collapsed;})
                .ToolTip(FACEPluginStyle::Tooltip(FText::FromString(TEXT("Drag to resize")))).Cursor(EMouseCursor::ResizeSouthEast)
                .OnMouseButtonDown_Lambda([this](const FGeometry&,const FPointerEvent& E)
                {
                    if(E.GetEffectingButton()!=EKeys::LeftMouseButton||!Resize||(CanManipulate&&!CanManipulate()))return FReply::Unhandled();
                    Resizing=true;return FReply::Handled().CaptureMouse(SharedThis(this));
                })[Caption(TEXT("◢"))];
        }
        TSharedPtr<FACEPluginStyle> Retail;
        TWeakObjectPtr<UACEPluginSubsystem> Host;FString Id;
        float LastOpacity=-1;bool LastHidden=false;
        bool ArtworkReady=false;
        bool Dragging=false,Resizing=false,Frameless=false;
        TFunction<void(FVector2D,bool)> Move,Resize;
        TFunction<void()> Raise;
        TAttribute<bool> Locked;
        TFunction<bool()> CanManipulate;
    };
}

TSharedRef<SWidget> UACEPluginSubsystem::MakeWaypointArrowPreview()
{
    // The embedded preview also provides a resize corner on clients with a fixed HUD panel.
    const TWeakObjectPtr<UACEPluginSubsystem> H(this);
    return SNew(SBox).Tag(TEXT("Waypoint.ArrowPreview"))
        .Visibility_Lambda([H]{return H.IsValid()&&H->ShouldShowWaypointArrow()?EVisibility::SelfHitTestInvisible:EVisibility::Collapsed;})
        .WidthOverride_Lambda([H]{return WaypointArrowFrameSize.X*(H.IsValid()?H->WaypointArrowScale():1.f);})
        .HeightOverride_Lambda([H]{return WaypointArrowFrameSize.Y*(H.IsValid()?H->WaypointArrowScale():1.f);})
        [SNew(SPluginFrame).Frameless(true).WindowId(TEXT("waypoint.arrow"))
            .Resize([H](FVector2D Delta,bool Save){if(H.IsValid())ResizeWaypointArrow(*H.Get(),Delta,Save);})
            [MakeWaypointPanel(false,true)]];
}

void SACEPluginDesktop::Construct(const FArguments& Args)
{
    Host=Args._Host;ManagerOnly=Args._ManagerOnly;FACEPluginStyle::Use(Args._Host);
    ConstrainWindows=ACERuntimeOptions::Get(TEXT("ConstrainUIWindows"))>.5f;
    SetVisibility(EVisibility::SelfHitTestInvisible);
    SetClipping(EWidgetClipping::ClipToBounds);
    ChildSlot[SAssignNew(Canvas,SConstraintCanvas)];
    if(ManagerOnly){Toggle(TEXT("__manager"));return;}
    Canvas->AddSlot().Anchors(FAnchors(0.5f, 0.f)).Alignment(FVector2D(0.5f, 0.f))
        .Offset(FMargin(0, 8, 0, 0)).AutoSize(true)
        [SNew(STextBlock).Visibility(EVisibility::HitTestInvisible)
            .ShadowOffset(FVector2D(1, 1)).ShadowColorAndOpacity(FLinearColor::Black)
            .Text_Lambda([H=Host]()
            {
                TArray<FString> Lines;
                if (H.IsValid())
                    for (const auto& Plugin : H->Plugins)
                        if (Plugin->Enabled && Plugin->Running && !Plugin->HudText.IsEmpty())
                            Lines.Add(Plugin->HudText);
                return FText::FromString(FString::Join(Lines, TEXT("\n")));
            })];
    FWindow Bar;
    Bar.Position=Host->GetPluginWindowPosition(BarId,FVector2D(8,80));Bar.Size=FVector2D(38,120);Bar.PluginBar=true;
    Bar.Widget=SNew(SPluginFrame)
        .Minimized_Lambda([H=Host](){return H.IsValid()&&H->IsPluginBarMinimized();})
        .ToggleMinimized([H=Host](){if(H.IsValid())H->SetPluginBarMinimized(!H->IsPluginBarMinimized());})
        .CanManipulate([H=Host](){return H.IsValid()&&H->IsPluginBarUnlocked();})
        .Move([this](FVector2D D,bool Save){Move(BarId,D,Save);})
        .Raise([this](){Raise(BarId);})
        [SAssignNew(BarScroll,SScrollBox).ScrollBarVisibility(EVisibility::Collapsed)
            +SScrollBox::Slot()[SAssignNew(Buttons,SStackBox).Orientation(Orient_Vertical)]];
    Canvas->AddSlot().Expose(Bar.Slot).Alignment(FVector2D::ZeroVector).ZOrder(10000)[Bar.Widget.ToSharedRef()];
    Windows.Add(BarId,Bar);
    Refresh();
}
FVector2D SACEPluginDesktop::DisplaySize(const FWindow& W) const
{
    if(Host.IsValid())
    {
        if(!W.LedgerId.IsEmpty())
        {
            auto Size=Host->LedgerSize(W.LedgerId);
            Size.X=W.Size.X;
            if(W.Size.Y>0)
            {
                const double SavedHeight=W.Size.Y+Host->LedgerChromeHeight(W.LedgerId,Host->IsPluginWindowChromeHidden(W.LedgerId));
                // Hunt rows must fit even when restoring a height saved before a new metric was added.
                Size.Y=W.LedgerId==TEXT("huntledger")?FMath::Max(Size.Y,SavedHeight):SavedHeight;
            }
            return Size;
        }
        if(W.PluginBar&&Host->IsPluginBarMinimized())return FVector2D(Host->IsPluginBarHorizontal()?70:38,18);
        if(W.MapOverlay&&Host->WaypointOption(TEXT("map_minimized"),false))return FVector2D(70,26);
        if(W.Id==TEXT("waypoint.arrow"))return W.Size*Host->WaypointArrowScale();
    }
    auto Size=W.Size;
    if(W.Id==TEXT("actiondeck")&&Host.IsValid())
    {
        const auto* Deck=Host->GetGameInstance()->GetSubsystem<UACEActionDeckSubsystem>();
        const bool Hidden=Host->IsPluginWindowChromeHidden(W.Id);
        // Square rows, toolbar, frame padding and the resize grip.
        // Only an active macro adds the status footer.
        // The grip is outside the content area and must not cover the last row.
        Size.Y=(Size.X-6)*Deck->VisibleRows()/UACEActionDeckSubsystem::Columns+68+(Host->CanManipulatePluginWindow(W.Id)?24:0)
            +(Deck->IsConfigOpen()?300:0)-(Hidden?ACEActionDeckLayout::ToolbarHeight:0)
            +(Deck->IsMacroRunning()?ACEActionDeckLayout::StatusHeight:0);
    }
    if(!W.PluginBar&&!W.MapOverlay&&W.Id!=TEXT("waypoint.arrow")&&Host.IsValid()&&Host->IsPluginWindowChromeHidden(W.Id))
        Size.Y=FMath::Max(1.,Size.Y-ACELedger::HeaderHeight);
    return Size;
}
void SACEPluginDesktop::Layout(FWindow& W)
{
    const FVector2D Display=DisplaySize(W);
    const bool HiddenHeader=!W.PluginBar&&!W.MapOverlay&&W.Id!=TEXT("waypoint.arrow")&&Host.IsValid()&&Host->IsPluginWindowChromeHidden(W.Id);
    const bool LockedLedger=HiddenHeader&&!W.LedgerId.IsEmpty();
    const double HeaderOffset=HiddenHeader?ACELedger::HeaderHeight
        +(W.Id==TEXT("actiondeck")?ACEActionDeckLayout::ToolbarHeight:0):0.;
    // Saved placement describes the expanded window. Remove the header above
    // the content, and clamp against that same footprint in both lock states.
    // Otherwise both collapsing the header and bottom-edge clamping move rows.
    FVector2D Expanded=Display;
    if(LockedLedger)Expanded.Y+=Host->LedgerChromeHeight(W.LedgerId,false)-Host->LedgerChromeHeight(W.LedgerId,true);
    else if(HiddenHeader)Expanded.Y+=HeaderOffset;
    if(!ConstrainWindows||ViewSize.X<=0||ViewSize.Y<=0)
    {W.Slot->SetOffset(FMargin(W.Position.X,W.Position.Y+HeaderOffset,Display.X,Display.Y));return;}
    const FVector2D Size(FMath::Min(Display.X,ViewSize.X),FMath::Min(Display.Y,FMath::Max(0.,ViewSize.Y-HeaderOffset)));
    // Fit the rendered window without overwriting the user's saved placement
    // during login, minimization or a temporary viewport size change.
    const FVector2D At(FMath::Clamp(W.Position.X,0.,FMath::Max(0.,ViewSize.X-Size.X)),
        FMath::Clamp(W.Position.Y,0.,FMath::Max(0.,ViewSize.Y-Expanded.Y))+HeaderOffset);
    W.Slot->SetOffset(FMargin(At.X,At.Y,Size.X,Size.Y));
}
void SACEPluginDesktop::Tick(const FGeometry& G,double Time,float Delta)
{
    SCompoundWidget::Tick(G,Time,Delta);
    if(!ManagerOnly)SyncMetaViews();
    const bool Constrain=ACERuntimeOptions::Get(TEXT("ConstrainUIWindows"))>.5f;
    const bool BoundsChanged=Constrain!=ConstrainWindows||!G.GetLocalSize().Equals(ViewSize);
    ConstrainWindows=Constrain;ViewSize=G.GetLocalSize();
    if(auto* Map=Windows.Find(TEXT("waypoint.dungeon"));Map&&Map->Open&&Host.IsValid())
    {
        const auto P=Host->WaypointPlayerPosition();
        Map->Widget->SetVisibility(!P.IsValid()?EVisibility::Collapsed:EVisibility::Visible);
        Layout(*Map); // Minimize without replacing the saved expanded size.
    }
    for(auto& Pair:Windows)
    {
        const bool Hidden=Host.IsValid()&&Host->IsPluginWindowChromeHidden(Pair.Key);
        if(BoundsChanged||Hidden!=Pair.Value.HiddenChrome||!Pair.Value.LedgerId.IsEmpty()||Pair.Key==TEXT("actiondeck")
            ||(Pair.Value.Open&&Pair.Key==TEXT("waypoint.arrow")))Layout(Pair.Value);
        Pair.Value.HiddenChrome=Hidden;
    }
}
void SACEPluginDesktop::Move(const FString& Id,FVector2D Delta,bool Save)
{
    if(auto* W=Windows.Find(Id))
    {
        if(!Delta.IsNearlyZero()&&(!Host.IsValid()||!Host->CanManipulatePluginWindow(Id)))return;
        if(!Delta.IsNearlyZero())
        {
            const auto Offset=W->Slot->GetOffset();W->Position=FVector2D(Offset.Left,Offset.Top)+Delta;
            if(ConstrainWindows&&ViewSize.X>0&&ViewSize.Y>0)
            {const FVector2D Size=DisplaySize(*W);W->Position.X=FMath::Clamp(W->Position.X,0.,FMath::Max(0.,ViewSize.X-Size.X));W->Position.Y=FMath::Clamp(W->Position.Y,0.,FMath::Max(0.,ViewSize.Y-Size.Y));}
        }
        Layout(*W);if(Save&&Host.IsValid())Host->SavePluginWindowPosition(Id,W->Position);
    }
}
void UACEPluginSubsystem::SendMetaViewEvent(const FString& Type,const FString& View,const FString& Control,int32 ControlIndex,const FString& OwnerId)
{
    for(auto& P:Plugins)if(P->Id==OwnerId&&P->Running)
    {
        bool Current=false;
        for(const auto& Entry:P->MetaViews)
        {
            const auto Definition=Entry->AsObject();
            FString Name;bool Visible=true;
            Definition->TryGetBoolField(TEXT("visible"),Visible);
            if(!Visible||!Definition->TryGetStringField(TEXT("name"),Name)||Name!=View)continue;
            if(Type==TEXT("meta_view_close")){Current=true;break;}
            const TArray<TSharedPtr<FJsonValue>>* Controls=nullptr;
            if(Type!=TEXT("meta_view_click")||!Definition->TryGetArrayField(TEXT("controls"),Controls))break;
            if(ControlIndex>=1 && ControlIndex<=Controls->Num())
            {
                const auto Node=(*Controls)[ControlIndex-1]->AsObject();
                FString Key,Kind;bool Shown=true;
                Node->TryGetBoolField(TEXT("visible"),Shown);
                if(Shown&&Node->TryGetStringField(TEXT("name"),Key)&&Key.Equals(Control,ESearchCase::CaseSensitive)&&
                    Node->TryGetStringField(TEXT("type"),Kind)&&Kind.Equals(TEXT("button"),ESearchCase::IgnoreCase))
                {Current=true;break;}
            }
            break;
        }
        if(!Current)return;
        auto Event=MakeShared<FJsonObject>();
        Event->SetStringField(TEXT("type"),Type);
        Event->SetStringField(TEXT("view"),View);
        Event->SetStringField(TEXT("control"),Control);
        if(Type==TEXT("meta_view_click"))Event->SetNumberField(TEXT("control_index"),ControlIndex);
        QueuePluginEvent(*P,Event);
        break;
    }
}

void SACEPluginDesktop::SyncMetaViews()
{
    SyncOwnedViews(TEXT("ucm"),TEXT("__ucm_view."),SeenMetaRevision,MetaOwner);
    // The companion that provides "mini_window" owns the small floating views.
    const auto Mini=Host.IsValid()?Host->FindProvider(TEXT("mini_window")):nullptr;
    SyncOwnedViews(Mini?Mini->Id:FString(),TEXT("__mini_view."),SeenMiniRevision,MiniOwner);
}
void SACEPluginDesktop::SyncOwnedViews(const FString& OwnerId,const FString& Prefix,uint64& SeenRevision,TWeakPtr<FACEClientPlugin>& PreviousOwner)
{
    if(!Host.IsValid())return;
    TSharedPtr<FACEClientPlugin> Owner;
    for(auto& P:Host->Plugins)if(P->Id==OwnerId&&P->Running){Owner=P;break;}
    const bool bMini=Prefix==TEXT("__mini_view.");
    const uint64 Revision=Owner?Owner->MetaViewRevision:0;
    if(PreviousOwner.Pin()==Owner && SeenRevision==Revision)return;
    PreviousOwner=Owner;
    SeenRevision=Revision;
    TSet<FString> ActiveViews;
    auto ReadText=[](const TSharedPtr<FJsonObject>& Obj,const TCHAR* Key)
    {FString Text;Obj->TryGetStringField(Key,Text);return Text;};
    auto Number=[](const TSharedPtr<FJsonObject>& Obj,const TCHAR* Key,double Default)
    {double V=Default;Obj->TryGetNumberField(Key,V);return FMath::Clamp(V,-4096.,4096.);};
    auto Visible=[](const TSharedPtr<FJsonObject>& Obj)
    {bool Show=true;Obj->TryGetBoolField(TEXT("visible"),Show);return Show;};
    if(Owner)for(const auto& Entry:Owner->MetaViews)
    {
        const auto View=Entry->AsObject();
        if(!Visible(View))continue;
        const FString Name=ReadText(View,TEXT("name")),Id=Prefix+Name;
        ActiveViews.Add(Id);
        if(auto* Existing=Windows.Find(Id))
        {
            if(Existing->MetaDefinition && FJsonValue::CompareEqual(*Existing->MetaDefinition,*Entry))continue;
            if(bMini && Existing->MetaDefinition && !View->HasField(TEXT("reset_position")))
            {
                const auto Previous=Existing->MetaDefinition->AsObject();
                const auto& NewControls=View->GetArrayField(TEXT("controls"));
                if(ReadText(View,TEXT("page"))==ReadText(Previous,TEXT("page")) &&
                    NewControls.Num()==Previous->GetArrayField(TEXT("controls")).Num() && Existing->Open)
                {
                    for(const auto& Label:Existing->MetaLabels)
                        if(NewControls.IsValidIndex(Label.Key))Label.Value->SetText(FText::FromString(ReadText(NewControls[Label.Key]->AsObject(),TEXT("text"))));
                    Existing->MetaDefinition=Entry;
                    continue;
                }
            }
            Canvas->RemoveSlot(Existing->Widget.ToSharedRef());
            Windows.Remove(Id);
        }
        const FString Title=ReadText(View,TEXT("title"));
        auto Body=SNew(SConstraintCanvas);
        const TArray<TSharedPtr<FJsonValue>>* Controls=nullptr;
        if(!View->TryGetArrayField(TEXT("controls"),Controls))continue;
        FWindow W;
        for(int32 Index=0;Index<Controls->Num();++Index)
        {
            const auto Control=(*Controls)[Index]->AsObject();
            if(!Visible(Control))continue;
            const FString Kind=ReadText(Control,TEXT("type")).ToLower();
            const FString Key=ReadText(Control,TEXT("name"));
            const FText Text=FText::FromString(ReadText(Control,TEXT("text")));
            TSharedPtr<SWidget> Child;
            if(Kind==TEXT("button") && bMini)
                Child=SNew(SButton).Tag(FName(*FString::Printf(TEXT("MetaControl.%d"),Index+1)))
                    .ContentPadding(FMargin(0)).HAlign(HAlign_Center).VAlign(VAlign_Center)
                    .OnClicked_Lambda([H=Host,Name,Key,Index,OwnerId]()
                    {if(H.IsValid())H->SendMetaViewEvent(TEXT("meta_view_click"),Name,Key,Index+1,OwnerId);return FReply::Handled();})
                    [SNew(STextBlock).Text(Text).Font(FCoreStyle::GetDefaultFontStyle("Regular",8))];
            else if(Kind==TEXT("button"))Child=SNew(SButton).Tag(FName(*FString::Printf(TEXT("MetaControl.%d"),Index+1))).Text(Text).OnClicked_Lambda([H=Host,Name,Key,Index,OwnerId]()
            {if(H.IsValid())H->SendMetaViewEvent(TEXT("meta_view_click"),Name,Key,Index+1,OwnerId);return FReply::Handled();});
            else if(Kind==TEXT("label")||Kind==TEXT("statictext"))
            {
                auto Label=SNew(STextBlock).Text(Text);
                if(bMini)Label->SetFont(FCoreStyle::GetDefaultFontStyle("Regular",8));
                Child=Label;
                if(bMini)W.MetaLabels.Add(Index,Label);
            }
            else continue;
            Body->AddSlot().Alignment(FVector2D::ZeroVector).Offset(FMargin(Number(Control,TEXT("left"),0),
                Number(Control,TEXT("top"),0),Number(Control,TEXT("width"),80),Number(Control,TEXT("height"),22)))[Child.ToSharedRef()];
        }
        W.MetaDefinition=Entry;
        W.Id=Id;
        W.Position=Host->GetPluginWindowPosition(Id,bMini?FVector2D(Number(View,TEXT("left"),100),Number(View,TEXT("top"),100)):FVector2D(100,100));
        W.Size=Host->GetPluginWindowPosition(SizeKey(Id),FVector2D(Number(View,TEXT("width"),300)+8,Number(View,TEXT("height"),180)+30));
        if(bMini && View->HasField(TEXT("reset_position")) && View->GetBoolField(TEXT("reset_position")))
        {
            W.Position=FVector2D(100,100);
            W.Size=FVector2D(Number(View,TEXT("width"),300)+8,Number(View,TEXT("height"),180)+30);
            Host->SavePluginWindowPosition(Id,W.Position);
            Host->SavePluginWindowPosition(SizeKey(Id),W.Size);
        }
        W.Widget=SNew(SPluginFrame).Host(Host.Get()).WindowId(Id).Title(Title.IsEmpty()?Name:Title)
            .CanManipulate([]{return true;}).Move([this,Id](FVector2D D,bool Save){Move(Id,D,Save);})
            .Resize([this,Id](FVector2D D,bool Save){Resize(Id,D,Save);})
            .Raise([this,Id]{Raise(Id);}).Close([this,Id,Name,OwnerId]{Hide(Id,false);if(Host.IsValid())Host->SendMetaViewEvent(TEXT("meta_view_close"),Name,FString(),0,OwnerId);})[Body];
        Canvas->AddSlot().Expose(W.Slot).Alignment(FVector2D::ZeroVector).ZOrder(++TopOrder)[W.Widget.ToSharedRef()];
        Layout(W);
        Windows.Add(Id,MoveTemp(W));
    }
    for(auto It=Windows.CreateIterator();It;++It)
    {
        if(!It.Key().StartsWith(Prefix)||ActiveViews.Contains(It.Key()))continue;
        Canvas->RemoveSlot(It.Value().Widget.ToSharedRef());
        It.RemoveCurrent();
    }
}

void SACEPluginDesktop::SaveOverlayLayout()
{
    if(!Host.IsValid())return;
    // A logout during a drag must save every plugin, including third-party UI.
    for(const auto& Pair:Windows)
    {
        Host->SavePluginWindowPosition(Pair.Key,Pair.Value.Position);
        if(!Pair.Value.PluginBar&&Pair.Key!=TEXT("waypoint.arrow"))Host->SavePluginWindowPosition(SizeKey(Pair.Key),Pair.Value.Size);
    }
}
void SACEPluginDesktop::Resize(const FString& Id,FVector2D Delta,bool Save)
{
    if(!Delta.IsNearlyZero()&&(!Host.IsValid()||!Host->CanManipulatePluginWindow(Id)))return;
    if(auto* W=Windows.Find(Id))
    {
     if(Id==TEXT("waypoint.arrow"))
     {
         if(Host.IsValid()){ResizeWaypointArrow(*Host.Get(),Delta,Save);Layout(*W);}
         return;
     }
     if(UACEPluginSubsystem::IsLedger(Id))
     {
         // Persist the list area; pinning only hides the editor chrome.
         const double Chrome=Host->LedgerChromeHeight(Id,Host->IsPluginWindowChromeHidden(Id));
         const FVector2D Size=DisplaySize(*W)+Delta;
         const double MinWidth=Id==TEXT("supplyledger")?72.:160.;
         W->Size=FVector2D(FMath::Clamp(Size.X,MinWidth,FMath::Max(MinWidth,ViewSize.X)),
             FMath::Clamp(Size.Y-Chrome,40.,FMath::Max(40.,ViewSize.Y-Chrome)));
         Layout(*W);if(Save)Host->SavePluginWindowPosition(SizeKey(Id),W->Size);return;
     }
     W->Size+=Delta;const double MinWidth=Id==TEXT("actiondeck")?360.:Id==TEXT("waypoint.route")?280.:96.,MinHeight=Id==TEXT("waypoint.route")?180.:64.;W->Size.X=FMath::Clamp(W->Size.X,MinWidth,FMath::Max(MinWidth,ViewSize.X));W->Size.Y=FMath::Clamp(W->Size.Y,MinHeight,FMath::Max(MinHeight,ViewSize.Y));Layout(*W);
     if(Save&&Host.IsValid())Host->SavePluginWindowPosition(Id+TEXT(".size"),W->Size);}
}
void SACEPluginDesktop::Raise(const FString& Id)
{if(Id!=BarId)if(auto* W=Windows.Find(Id))W->Slot->SetZOrder(++TopOrder);}
FString SACEPluginDesktop::ResolveWindowId(const FString& Id) const
{
    // NAV and Map are entry views of the same interactive Waypoint interface.
    // Keep the first frame and its current page, input and layout. The pinned
    // minimap and direction arrow remain separate HUD readouts.
    if(Id==TEXT("waypoint")||Id==TEXT("waypoint.map"))
        for(const TCHAR* Existing:{TEXT("waypoint"),TEXT("waypoint.map")})
            if(Windows.Contains(Existing))return Existing;
    return Id;
}
bool SACEPluginDesktop::IsOpen(const FString& Id) const
{const auto* W=Windows.Find(ResolveWindowId(Id));return W&&W->Open;}
bool SACEPluginDesktop::ContainsPoint(const FString& Id,FVector2D Absolute) const
{
    const auto* W=Windows.Find(ResolveWindowId(Id));
    return W&&W->Open&&W->Widget&&W->Widget->GetCachedGeometry().IsUnderLocation(Absolute);
}
void SACEPluginDesktop::Hide(const FString& Id,bool Remember)
{
    if(auto* W=Windows.Find(Id))
    {
        const bool Focused=W->Widget->HasKeyboardFocus()||W->Widget->HasFocusedDescendants();
        if(Host.IsValid()&&Remember)
        {
            if(Id==TEXT("waypoint.arrow"))Host->SetWaypointOption(TEXT("arrow"),false);
            else Host->SavePluginWindowVisibility(Id,false);
        }
        W->Open=false;W->Widget->SetVisibility(EVisibility::Collapsed);
        if(Focused)FSlateApplication::Get().SetAllUserFocusToGameViewport();
    }
}
void SACEPluginDesktop::Toggle(const FString& RequestedId)
{
    const FString Id=ResolveWindowId(RequestedId);
    if(IsOpen(Id))Hide(Id);
    else Open(Id);
}
bool SACEPluginDesktop::Open(const FString& RequestedId)
{
    if(!Host.IsValid())return false;
    const FString Id=ResolveWindowId(RequestedId);
    const bool Manager=Id==TEXT("__manager");
    TSharedPtr<FACEClientPlugin> Plugin;
    FString ViewPlugin,View;
    if(UACEPluginSubsystem::SplitViewWindowId(Id,ViewPlugin,View))
    {
        for(auto P:Host->Plugins)if(P->Id==ViewPlugin&&P->Enabled&&P->Running&&P->FindView(View))Plugin=P;
        if(!Plugin)return false;
    }
    else for(auto P:Host->Plugins)if((P->Id==Id || (Id.StartsWith(TEXT("waypoint."))&&P->Id==TEXT("waypoint")) || (Id==TEXT("ucm.log")&&(P->Id==TEXT("ucm")||P->UsesCompactControls())))&&(P->Enabled||Id==TEXT("ucm.log")))Plugin=P;
    if(!Plugin&&!Manager&&!(Id==TEXT("waypoint.arrow")&&Host->ShouldShowWaypointArrow()))return false;
    if(Id==TEXT("waypoint.route")&&Host->WaypointItinerary.IsEmpty())return false;
    FACEPluginStyle::Use(Host.Get());
    const bool Arrow=Id==TEXT("waypoint.arrow");
    if(Arrow&&!Host->ShouldShowWaypointArrow())return false;
    TAttribute<EVisibility> OpenVisibility(EVisibility::Visible);
    if(Arrow)OpenVisibility.BindLambda([H=Host]()
    {
        if(!H.IsValid()||!H->ShouldShowWaypointArrow())return EVisibility::Collapsed;
        return H->IsWaypointUnlocked()?EVisibility::Visible:EVisibility::HitTestInvisible;
    });
    if(auto* W=Windows.Find(Id))
    {
        Host->SavePluginWindowVisibility(Id,true);W->Open=true;W->Widget->SetVisibility(OpenVisibility);
        Layout(*W);Raise(Id);return true;
    }
    FWindow W;W.Id=Id;W.Position=Host->GetPluginWindowPosition(Id,FVector2D(84+24*(Windows.Num()-1),80+24*(Windows.Num()-1)));W.Size=Host->GetPluginWindowPosition(Id+TEXT(".size"),FVector2D(780,700));
    const bool Dungeon=Id==TEXT("waypoint.dungeon");
    W.MapOverlay=Dungeon;
    const bool Ledger=UACEPluginSubsystem::IsLedger(Id);
    if(Ledger){W.LedgerId=Id;W.Size=Host->GetPluginWindowPosition(SizeKey(Id),FVector2D(Id==TEXT("supplyledger")?200:290,0));}
    if(Id==TEXT("ucmmicro"))W.Size=Host->GetPluginWindowPosition(Id+TEXT(".size"),FVector2D(270,360));
    if(Id==TEXT("actiondeck"))W.Size=Host->GetPluginWindowPosition(Id+TEXT(".size"),FVector2D(530,203));
    if(Id==TEXT("ucm.log"))W.Size=Host->GetPluginWindowPosition(Id+TEXT(".size"),FVector2D(700,440));
    if(Id==TEXT("waypoint.route"))W.Size=Host->GetPluginWindowPosition(Id+TEXT(".size"),FVector2D(440,360));
    if(Manager)W.Size=Host->GetPluginWindowPosition(Id+TEXT(".size"),FVector2D(740,600));
    if(Arrow)W.Size=WaypointArrowFrameSize;
    if(Dungeon)W.Size=Host->GetPluginWindowPosition(Id+TEXT(".size"),FVector2D(420,420));
    W.Widget=SNew(SPluginFrame).Host(Host.Get()).WindowId(Id).Title_Lambda([Id,Manager,Arrow,Plugin,View](){
        if(!View.IsEmpty()){const auto* V=Plugin->FindView(View);return V&&!V->Title.IsEmpty()?V->Title:Plugin->DisplayTitle();}
        return Manager?TEXT("Plugin Manager"):Id==TEXT("ucm.log")?TEXT("UCM Log"):Arrow?TEXT("Waypoint · drag when unlocked"):Id==TEXT("waypoint.map")?TEXT("Waypoint Map"):Id==TEXT("waypoint.route")?TEXT("Waypoint Route"):Plugin->DisplayTitle();})
        .Frameless(Arrow||Dungeon)
        .CompactWhenLocked(Ledger)
        .Locked_Lambda([H=Host,Id]{return H.IsValid()&&H->IsPluginWindowChromeHidden(Id);})
        .CanManipulate([H=Host,Id]{return H.IsValid()&&H->CanManipulatePluginWindow(Id);})
        .Move([this,Id](FVector2D D,bool Save){Move(Id,D,Save);})
        .Resize([this,Id](FVector2D D,bool Save){Resize(Id,D,Save);})
        .Raise([this,Id](){Raise(Id);}).Close([this,Id,Manager](){if(Manager&&ManagerOnly){Host->CloseDesktopPluginManager();return;}Hide(Id);})[!View.IsEmpty()?Host->MakeCompanionPanel(ViewPlugin,View):Manager?Host->MakePanel():Dungeon?Host->MakeWaypointDungeonOverlay():Arrow?Host->MakeWaypointPanel(false,true):Host->MakePanel(Id)];
    if(Dungeon)W.Widget->SetVisibility(EVisibility::Collapsed); // Tick validates the current cell before showing it.
    if(Arrow)W.Widget->SetVisibility(OpenVisibility);
    Canvas->AddSlot().Expose(W.Slot).Alignment(FVector2D::ZeroVector).ZOrder(++TopOrder)[W.Widget.ToSharedRef()];Layout(W);Windows.Add(Id,W);
    Host->SavePluginWindowVisibility(Id,true);
    return true;
}
void SACEPluginDesktop::Refresh()
{
    if(!Host.IsValid()||ManagerOnly)return;
    FACEPluginStyle::Use(Host.Get());
    for(const auto& P:Host->Plugins)if(P->Enabled&&Host->WasPluginWindowOpen(P->Id)&&!Windows.Contains(ResolveWindowId(P->Id)))Open(P->Id);
    Windows.FindChecked(BarId).Widget->SetVisibility(Host->IsPluginBarVisible()?EVisibility::Visible:EVisibility::Collapsed);
    Layout(Windows.FindChecked(BarId));
    const bool Horizontal=Host->IsPluginBarHorizontal();
    FString Next=(Horizontal?FString(TEXT("horizontal|")):FString(TEXT("vertical|")))+FString::FromInt(Host->GetPluginOrderRevision())+TEXT("|");TSet<FString> Enabled;
    for(auto P:Host->Plugins)if(P->Enabled){Next+=P->Id+TEXT("|");Enabled.Add(P->Id);}
    // Extra windows from a running plugin's "windows" output; they close when the plugin stops listing them.
    for(const auto& P:Host->Plugins)if(P->Enabled&&P->Running)for(const auto& V:P->Views)
    {
        const FString Id=P->Id+TEXT("#")+V.Id;Next+=Id+TEXT("|");Enabled.Add(Id);
        if(Host->WasPluginWindowOpen(Id)&&!Windows.Contains(Id))Open(Id);
    }
    if(Host->Plugins.ContainsByPredicate([](const auto& P){return P->Id==TEXT("ucm")||P->UsesCompactControls();}))Enabled.Add(TEXT("ucm.log"));
    for(const TCHAR* Id:{TEXT("ucm.log"),TEXT("waypoint.map")})
        if((Enabled.Contains(Id)||(FString(Id)==TEXT("waypoint.map")&&Enabled.Contains(TEXT("waypoint"))))
            &&Host->WasPluginWindowOpen(Id)&&!Windows.Contains(ResolveWindowId(Id)))Open(Id);
    if(Enabled.Contains(TEXT("waypoint")))
    {
        Enabled.Add(TEXT("waypoint.map"));Enabled.Add(TEXT("waypoint.arrow"));Enabled.Add(TEXT("waypoint.dungeon"));Enabled.Add(TEXT("waypoint.route"));
        if(!Host->WaypointItinerary.IsEmpty()&&Host->WasPluginWindowOpen(TEXT("waypoint.route"))&&!Windows.Contains(TEXT("waypoint.route")))Open(TEXT("waypoint.route"));

        const bool Pin=Host->WaypointOption(TEXT("dungeon_overlay"));
        if(Pin&&!IsOpen(TEXT("waypoint.dungeon")))Toggle(TEXT("waypoint.dungeon"));
        else if(!Pin&&IsOpen(TEXT("waypoint.dungeon")))Hide(TEXT("waypoint.dungeon"));
    }
    if(Host->ShouldShowWaypointArrow())
    {
        Enabled.Add(TEXT("waypoint.arrow"));
        if(!IsOpen(TEXT("waypoint.arrow")))Open(TEXT("waypoint.arrow"));
    }
    else if(IsOpen(TEXT("waypoint.arrow")))Hide(TEXT("waypoint.arrow"),false);
    if(Next==Signature&&Buttons->NumSlots())return;
    Signature=Next;
    for(auto It=Windows.CreateIterator();It;++It)if(It.Key()!=BarId&&!Enabled.Contains(It.Key()))
    {Hide(It.Key(),false);Canvas->RemoveSlot(It.Value().Widget.ToSharedRef());It.RemoveCurrent();}
    Buttons->ClearChildren();
    Buttons->SetOrientation(Horizontal?Orient_Horizontal:Orient_Vertical);
    BarScroll->SetOrientation(Horizontal?Orient_Horizontal:Orient_Vertical);
    BarScroll->ScrollToStart();
    for(const FString& Id:Host->PluginDisplayOrder())
    {
        TSharedPtr<FACEClientPlugin> P;
        for(const auto& Candidate:Host->Plugins)if(Candidate->Id==Id)P=Candidate;
        const bool Manager=Id==TEXT("__manager");
        if(!Manager&&!(P&&P->Enabled)&&!(Id==TEXT("ucm.log")&&Enabled.Contains(TEXT("ucm")))
            &&!(Id==TEXT("waypoint.map")&&Enabled.Contains(TEXT("waypoint"))))continue;
        auto Icon=P?StaticCastSharedRef<SWidget>(SNew(SACEPluginBadge).Plugin(P)):DockIcon(Manager?TEXT("plugin.options"):Id);
        Buttons->AddSlot().AutoSize().Padding(1)[SNew(SACEPluginOrderTarget).Host(Host.Get()).Id(Id).LockId(BarId).Horizontal(Horizontal)
            .Tag(FName(*(TEXT("PluginBarOrder.")+Id)))
            [SNew(SBox).WidthOverride(32).HeightOverride(32)
            [SNew(SACEPluginButton).ContentPadding(FMargin(FACEPluginStyle::IconButtonPadding)).Tag(Manager?FName(TEXT("PluginOptions")):FName(*(TEXT("PluginBarButton.")+Id)))
                .ButtonStyle(&DockButtonStyle()).IsFocusable(false).AllowDragDrop(true)
                .OnSlateButtonDragDetected_Lambda([H=Host,Id](const FGeometry&,const FPointerEvent&){return ACEPluginOrder::BeginDrag(H.Get(),Id,BarId);})
                .ToolTip(FACEPluginStyle::Tooltip(TAttribute<FText>::CreateLambda([H=Host,P,Id,Manager]()
                {
                    FString Tip=Manager?TEXT("Plugin Manager"):P?P->DisplayTitle():Id==TEXT("ucm.log")?TEXT("UCM activity and problem log"):TEXT("Waypoint world / dungeon map");
                    if(P&&P->Id==TEXT("looteditor"))
                    {
                        bool Looting=false;for(const auto& Other:H->Plugins)if(Other->Id==TEXT("ucm"))Other->Profile->TryGetBoolField(TEXT("looting"),Looting);
                        Tip+=TEXT("\nClick to open/close the editor. This does not toggle looting.\nUCM looting: ")+FString(Looting?TEXT("enabled"):TEXT("disabled"));
                    }
                    else if(P)Tip+=TEXT("\nClick to show/hide\n")+P->Status;
                    return FText::FromString(Tip+TEXT("\nDrag to reorder while unlocked. Hold Quick-show if pinned."));
                })))
                .OnClicked_Lambda([this,Id,Manager](){if(Manager)Host->TogglePanel();else Toggle(Id);return FReply::Handled();})[Icon]]]];
    }
    auto& Bar=Windows.FindChecked(BarId);
    Bar.Size=Horizontal?FVector2D(4+34*Buttons->NumSlots(),52):FVector2D(38,18+34*Buttons->NumSlots());
    Layout(Bar);
}

void UACEPluginSubsystem::UpdateDesktopDock()
{
    auto* GI=GetGameInstance();auto* V=GI->GetGameViewportClient();
    auto* PC=Cast<AACEPlayerController>(GI->GetFirstLocalPlayerController());
    auto* C=GI->GetSubsystem<UACEClientSubsystem>();
    if(!V||!PC||!C||C->GetSessionState()!=EACESessionState::InWorld||PC->IsVRActive()||PC->IsMobileActive())
    {
        const bool LeavingDesktop=DesktopDock.IsValid()||(PC&&(PC->IsVRActive()||PC->IsMobileActive()));
        RemoveDesktopDock();
        if(LeavingDesktop)CloseDesktopPluginManager(false);
        return;
    }
    if(!DesktopDock)
    {
        // A login manager may contain an embedded plugin. Desktop gameplay
        // instead opens that plugin in its one dock-owned frame.
        CloseDesktopPluginManager(false);
        DesktopDock=SNew(SACEPluginDesktop).Host(this);
        DesktopDock->SetVisibility(TAttribute<EVisibility>::CreateLambda([Weak=TWeakObjectPtr<AACEPlayerController>(PC)]()
            {return Weak.IsValid()&&!Weak->IsDesktopInterfaceHidden()?EVisibility::SelfHitTestInvisible:EVisibility::Collapsed;}));
        V->AddViewportWidgetContent(DesktopDock.ToSharedRef(),1500);
    }
    DesktopDock->Refresh();
    if(!DesktopPanel&&WasPluginWindowOpen(TEXT("__manager")))TogglePanel();
}
void UACEPluginSubsystem::RemoveDesktopDock()
{
    if(DesktopDock)DesktopDock->SaveOverlayLayout();
    if(DesktopDock)if(auto* V=GetGameInstance()->GetGameViewportClient())V->RemoveViewportWidgetContent(DesktopDock.ToSharedRef());
    DesktopDock.Reset();
}
bool UACEPluginSubsystem::OpenPluginWindow(const FString& Id)
{
    if(auto* PC=Cast<AACEPlayerController>(GetGameInstance()->GetFirstLocalPlayerController());PC&&PC->IsMobileActive()&&PC->MobileWidget)
    {
        if(Id.Contains(TEXT("#")))return false; // extra plugin windows are desktop only
        const FName Page(*(TEXT("Plugin:")+Id));
        if(PC->MobileWidget->Panel!=Page&&!PC->MobileWidget->IsHUDPluginVisible(Id))PC->MobileWidget->OpenPanel(Page);
        return IsPluginWindowOpen(Id);
    }
    UpdateDesktopDock();return DesktopDock&&DesktopDock->Open(Id);
}
void UACEPluginSubsystem::TogglePluginWindow(const FString& Id)
{
    if(auto* PC=Cast<AACEPlayerController>(GetGameInstance()->GetFirstLocalPlayerController());PC && PC->IsMobileActive() && PC->MobileWidget)
    {
        if(Id==TEXT("waypoint.arrow"))
        {
            if(PC->MobileWidget->IsHUDPluginVisible(Id))SetWaypointOption(TEXT("arrow"),false);
            return;
        }
        if(Id.Contains(TEXT("#")))return; // extra plugin windows are desktop only
        const FName Page(*(TEXT("Plugin:")+Id));
        if(PC->MobileWidget->Panel==Page)PC->MobileWidget->ClosePanel();
        else if(PC->MobileWidget->IsHUDPluginVisible(Id))PC->MobileWidget->ToggleHUDPlugin(Id);
        else PC->MobileWidget->OpenPanel(Page);
        return;
    }
    UpdateDesktopDock();if(DesktopDock)DesktopDock->Toggle(Id);
}
bool UACEPluginSubsystem::IsPluginWindowOpen(const FString& Id) const
{
    if(auto* PC=Cast<AACEPlayerController>(GetGameInstance()->GetFirstLocalPlayerController());PC && PC->IsMobileActive() && PC->MobileWidget)
        return PC->MobileWidget->Panel==FName(*(TEXT("Plugin:")+Id)) || PC->MobileWidget->IsHUDPluginVisible(Id);
    return DesktopDock&&DesktopDock->IsOpen(Id);
}
bool UACEPluginSubsystem::IsPointInsidePluginWindow(const FString& Id,FVector2D Absolute) const
{return DesktopDock&&DesktopDock->ContainsPoint(Id,Absolute);}
bool UACEPluginSubsystem::WasPluginWindowOpen(const FString& Id) const
{
    // Preserve ledger preferences from versions before ordinary windows saved
    // visibility. Arrow/pinned-map visibility remains owned by waypoint options.
    if(IsLedger(Id))return LedgerOption(Id,TEXT("visible"));
    if(Id==TEXT("waypoint.arrow"))return WaypointOption(TEXT("arrow"));
    const TSharedPtr<FJsonObject>* Visible=nullptr;bool Open=false;
    if(Settings&&Settings->TryGetObjectField(TEXT("_window_visibility"),Visible))(*Visible)->TryGetBoolField(Id,Open);
    return Open;
}
void UACEPluginSubsystem::SavePluginWindowVisibility(const FString& Id,bool Open)
{
    if(!Settings||Id==TEXT("waypoint.arrow"))return;
    if(IsLedger(Id)){SetLedgerOption(Id,TEXT("visible"),Open);return;}
    const TSharedPtr<FJsonObject>* Existing=nullptr;
    auto Visible=Settings->TryGetObjectField(TEXT("_window_visibility"),Existing)?*Existing:MakeShared<FJsonObject>();
    const FString Other=Id==TEXT("waypoint")?TEXT("waypoint.map"):Id==TEXT("waypoint.map")?TEXT("waypoint"):TEXT("");
    bool Previous=false,OtherOpen=false;
    const bool Same=Visible->TryGetBoolField(Id,Previous)&&Previous==Open;
    if(Same&&(Other.IsEmpty()||(Visible->TryGetBoolField(Other,OtherOpen)&&!OtherOpen)))return;
    // Restore only the entry view that owns the frame. A stale alias must not
    // resurrect another interface after the user closes this one.
    if(!Other.IsEmpty())Visible->SetBoolField(Other,false);
    Visible->SetBoolField(Id,Open);Settings->SetObjectField(TEXT("_window_visibility"),Visible);SaveSettings();
}
bool UACEPluginSubsystem::IsPluginBarVisible() const
{
    bool Visible=true;if(Settings)Settings->TryGetBoolField(TEXT("_show_plugin_bar"),Visible);return Visible;
}
void UACEPluginSubsystem::SetPluginBarVisible(bool Visible)
{
    if(!Settings)return;
    Settings->SetBoolField(TEXT("_show_plugin_bar"),Visible);SaveSettings();
    if(DesktopDock)DesktopDock->Refresh();
}
bool UACEPluginSubsystem::IsPluginBarMinimized() const
{
    bool Minimized=false;if(Settings)Settings->TryGetBoolField(TEXT("_plugin_bar_minimized"),Minimized);return Minimized;
}
void UACEPluginSubsystem::SetPluginBarMinimized(bool Minimized)
{
    if(!Settings)return;
    Settings->SetBoolField(TEXT("_plugin_bar_minimized"),Minimized);SaveSettings();
    if(DesktopDock)DesktopDock->Refresh();
}
bool UACEPluginSubsystem::IsPluginBarHorizontal() const
{
    bool Horizontal=false;if(Settings)Settings->TryGetBoolField(TEXT("_plugin_bar_horizontal"),Horizontal);return Horizontal;
}
void UACEPluginSubsystem::SetPluginBarHorizontal(bool Horizontal)
{
    if(!Settings)return;
    Settings->SetBoolField(TEXT("_plugin_bar_horizontal"),Horizontal);SaveSettings();
    if(DesktopDock)DesktopDock->Refresh();
}
bool UACEPluginSubsystem::IsPluginBarUnlocked() const
{
    const auto* Client=GetGameInstance()->GetSubsystem<UACEClientSubsystem>();
    const auto* Manager=Client?Client->GetUIElementManager():nullptr;
    return !Manager||!Manager->IsUiLocked();
}
FVector2D UACEPluginSubsystem::GetPluginWindowPosition(const FString& Id,const FVector2D& Default) const
{
    const TSharedPtr<FJsonObject>* Positions=nullptr;
    const TSharedPtr<FJsonObject>* Point=nullptr;double X,Y;
    if(Settings&&Settings->TryGetObjectField(TEXT("_window_positions"),Positions)&&(*Positions)->TryGetObjectField(Id,Point)
        &&(*Point)->TryGetNumberField(TEXT("x"),X)&&(*Point)->TryGetNumberField(TEXT("y"),Y)&&FMath::IsFinite(X)&&FMath::IsFinite(Y))return FVector2D(X,Y);
    return Default;
}
void UACEPluginSubsystem::SavePluginWindowPosition(const FString& Id,const FVector2D& Position)
{
    if(!Settings||!FMath::IsFinite(Position.X)||!FMath::IsFinite(Position.Y))return;
    const TSharedPtr<FJsonObject>* Existing=nullptr;
    auto Positions=Settings->TryGetObjectField(TEXT("_window_positions"),Existing)?*Existing:MakeShared<FJsonObject>();
    auto Point=MakeShared<FJsonObject>();Point->SetNumberField(TEXT("x"),Position.X);Point->SetNumberField(TEXT("y"),Position.Y);
    Positions->SetObjectField(Id,Point);Settings->SetObjectField(TEXT("_window_positions"),Positions);SaveSettings();
}
