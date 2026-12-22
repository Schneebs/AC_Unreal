#pragma once

#include "CoreMinimal.h"
#include "Widgets/SCompoundWidget.h"
#include "Widgets/Layout/SConstraintCanvas.h"

class UACEPluginSubsystem;
struct FACEClientPlugin;
class FJsonValue;
class SStackBox;
class SScrollBox;
class STextBlock;

/** Nonmodal desktop plugin launcher and independent movable plugin windows. */
class SACEPluginDesktop : public SCompoundWidget
{
    friend class FACEPluginHostTest;
    friend class FACEPluginWindowTest;
    friend class FACELedgerTest;
    friend class FACEUCMLogTest;
    friend class FACEActionDeckTest;
public:
    SLATE_BEGIN_ARGS(SACEPluginDesktop):_Host(nullptr),_ManagerOnly(false){} SLATE_ARGUMENT(UACEPluginSubsystem*, Host) SLATE_ARGUMENT(bool,ManagerOnly) SLATE_END_ARGS()
    void Construct(const FArguments& Args);
    void Refresh();
    /** Show and raise an existing window, creating it only on its first open. */
    bool Open(const FString& Id);
    void Toggle(const FString& Id);
    bool IsOpen(const FString& Id) const;
    bool ContainsPoint(const FString& Id, FVector2D Absolute) const;
    void SaveOverlayLayout();
    virtual void Tick(const FGeometry& Geometry, double Time, float Delta) override;
private:
    struct FWindow
    {
        TSharedPtr<SWidget> Widget;
        TSharedPtr<FJsonValue> MetaDefinition;
        TMap<int32,TSharedPtr<STextBlock>> MetaLabels;
        SConstraintCanvas::FSlot* Slot = nullptr;
        FVector2D Position, Size;
        FString Id,LedgerId;
#if PLATFORM_WINDOWS
        TWeakPtr<struct FACEDecalSurface> Surface;
        FVector2D AuthoredSize=FVector2D::ZeroVector;
        TOptional<FIntPoint> PendingResize;
        double NextResizePreview=0;
        bool DraggingDecalSize=false;
        FVector2D HudOrigin=FVector2D::ZeroVector;
        uint32 Activation=0,SkinRevision=0,GhostRevision=0;
#endif
        bool Decal=false;
        int32 Priority=0;
        uint64 StackOrder=0;
        bool LastPinned=false;
        int32 DecalTitleHeight=0;
        bool BitmapHud=false;
        bool HiddenChrome=false;
        bool Open = true;
        bool MapOverlay = false;
        bool PluginBar = false;
    };
    TWeakObjectPtr<UACEPluginSubsystem> Host;
    TSharedPtr<SConstraintCanvas> Canvas;
    TSharedPtr<SStackBox> Buttons;
    TSharedPtr<SScrollBox> BarScroll;
    TMap<FString, FWindow> Windows;
    void SyncMetaViews();
    void SyncOwnedViews(const FString& OwnerId,const FString& Prefix,uint64& Revision,TWeakPtr<FACEClientPlugin>& PreviousOwner);
    TWeakPtr<FACEClientPlugin> MiniOwner;
    uint64 SeenMiniRevision=0;
    uint64 SeenMetaRevision=0;
    TWeakPtr<FACEClientPlugin> MetaOwner;
    FString Signature;
    FVector2D ViewSize = FVector2D::ZeroVector;
    uint64 TopOrder = 1;
    bool ConstrainWindows = true;
    bool ManagerOnly = false;
    FString ResolveWindowId(const FString& Id) const;
    void Layout(FWindow& Window);
    FVector2D DisplaySize(const FWindow& Window) const;
    void Move(const FString& Id, FVector2D Delta, bool Save);
    void Resize(const FString& Id, FVector2D Delta, bool Save);
    void Raise(const FString& Id);
    void SortWindowLayers();
#if PLATFORM_WINDOWS
    uint32 LastDecalRevision=MAX_uint32;
    bool PresentingDecal=false;
    void SyncDecalSurfaces();
#endif
    void Hide(const FString& Id, bool Remember = true);
};
