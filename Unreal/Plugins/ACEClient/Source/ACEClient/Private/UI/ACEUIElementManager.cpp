#include "UI/ACEUIElementManager.h"
#include "ACEDesktopDisplay.h"
#include "UI/ACEUIResourceResolver.h"
#include "ACERuntimeOptions.h"
#include "UI/ACERetailUILayout.h"
#include "HAL/IConsoleManager.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"

static TAutoConsoleVariable<int32> CVarIndexedUILookups(TEXT("ace.UI.IndexedLookups"),1,
	TEXT("Cache element names until the UI tree changes; 0 uses recursive lookups for profiling."));
static TAutoConsoleVariable<int32> CVarReuseUILookupStorage(TEXT("ace.UI.ReuseLookupStorage"),1,
	TEXT("Reuse name-index allocations when the UI tree changes."));
#include "InputCoreTypes.h"
#include "Misc/ConfigCacheIni.h"

namespace
{
	constexpr uint32 DidLockUi = 0x060074B7;
	constexpr uint32 DidLockUiUnlocked = 0x060074B8;

	/** Persisted floaty drag offsets are relative to the anchor scheme; bump to invalidate. */
	constexpr int32 FloatyLayoutSchema = 2;
	const TCHAR* const SmartBoxName = TEXT("RootGameplay_SmartBox_Field");

	bool IsVitalsFloaty(const TSharedPtr<FACEUIElement>& Floaty)
	{
		return Floaty && (Floaty->ElementName == TEXT("RootGameplay_FloatySideVitals_Field")
			|| Floaty->ElementName == TEXT("RootGameplay_FloatyVitals_Field"));
	}

	bool IsFixedSizeFloaty(const FString& Name)
	{
		return Name == TEXT("RootGameplay_FloatyIndicators_Field")
			|| Name == TEXT("RootGameplay_Radar_Field");
	}

	bool IsSavedLayoutWindow(const FString& Name)
	{
		return Name.StartsWith(TEXT("RootGameplay_Floaty"))
			|| Name == TEXT("RootGameplay_Radar_Field") || Name == TEXT("RootGameplay_PowerBar_Field")
			|| Name == SmartBoxName || Name == TEXT("RootGameplay_Admin_Field");
	}

	bool IsAncestorVisible(const TSharedPtr<FACEUIElement>& Node)
	{
		for (TSharedPtr<FACEUIElement> Cur = Node; Cur.IsValid(); Cur = Cur->Parent.Pin())
		{
			if (!Cur->bVisible)
			{
				return false;
			}
		}
		return Node.IsValid();
	}

	bool IsFrameChromeName(const FString& Name)
	{
		return Name.Contains(TEXT("TopLeftCorner")) || Name.Contains(TEXT("TopRightCorner"))
			|| Name.Contains(TEXT("BottomLeftCorner")) || Name.Contains(TEXT("BottomRightCorner"))
			|| Name.Contains(TEXT("TopBorder")) || Name.Contains(TEXT("BottomBorder"))
			|| Name.Contains(TEXT("LeftBorder")) || Name.Contains(TEXT("RightBorder"));
	}

	void SyncLockedChromeRecursive(const TSharedPtr<FACEUIElement>& Node, bool bUiLocked)
	{
		if (!Node.IsValid())
		{
			return;
		}
		const FString& Name = Node->ElementName;
		// gmRadarUI::UpdateLockedStatus hides the native move button while locked.
		if (Name == TEXT("RadarDrag")) Node->bVisible = !bUiLocked;
		if (!Name.IsEmpty() && IsFrameChromeName(Name))
		{
			const bool bLockedVariant = Name.Contains(TEXT("_Locked"));
			const FString OtherName = bLockedVariant ? Name.Replace(TEXT("_Locked"), TEXT("")) : Name + TEXT("_Locked");
			bool bHasAlternate = false;
			if (const auto Parent = Node->Parent.Pin())
				for (const auto& Sibling : Parent->Children)
					if (Sibling && Sibling->ElementName == OtherName) { bHasAlternate = true; break; }
			// Floaty chats have a single frame. Locking them disables dragging;
			// it must not hide the only border because no locked artwork exists.
			Node->bVisible = !bHasAlternate || (bLockedVariant ? bUiLocked : !bUiLocked);
		}
		if (Name == TEXT("LockUI"))
		{
			Node->ImageFileId = bUiLocked ? DidLockUi : DidLockUiUnlocked;
			// gmRadarUI owns these explicit states; the generic empty pressed
			// state must not erase the lock while the pointer is held or dragged.
			Node->bUseExplicitState = true;
			Node->DefaultState = bUiLocked ? 0x10000063u : 0x10000064u;
		}
		for (const TSharedPtr<FACEUIElement>& Child : Node->Children)
		{
			SyncLockedChromeRecursive(Child, bUiLocked);
		}
	}

	void CollectByName(
		const TSharedPtr<FACEUIElement>& Node, const FString& ElementName,
		TArray<TSharedPtr<FACEUIElement>>& Out)
	{
		if (!Node.IsValid())
		{
			return;
		}
		if (Node->ElementName == ElementName)
		{
			Out.Add(Node);
		}
		for (const TSharedPtr<FACEUIElement>& Child : Node->Children)
		{
			CollectByName(Child, ElementName, Out);
		}
	}

	TSharedPtr<FACEUIElement> FindElementByNameRecursive(
		const TSharedPtr<FACEUIElement>& Node, const FString& ElementName)
	{
		if (!Node.IsValid())
		{
			return nullptr;
		}
		if (Node->ElementName == ElementName)
		{
			return Node;
		}
		for (const TSharedPtr<FACEUIElement>& Child : Node->Children)
		{
			if (TSharedPtr<FACEUIElement> Found = FindElementByNameRecursive(Child, ElementName))
			{
				return Found;
			}
		}
		return nullptr;
	}
}

void UACEUIElementManager::Initialize()
{
	SyntheticRoot = MakeShared<FACEUIElement>();
	SyntheticRoot->DebugName = TEXT("SyntheticRoot");
	SyntheticRoot->Type = ACEUI::ElementType::Field;
	SyntheticRoot->Width = ACEUI::ReferenceWidth;
	SyntheticRoot->Height = ACEUI::ReferenceHeight;
	SyntheticRoot->bActivatable = false;

	// Retail UIElement::RegisterElementClass equivalents. FACEUIElement is one struct, so a
	// factory's job is the per-type defaults: whether the node is a click target and whether
	// it takes focus. Types with no factory fall back to Field (see CreateElementByType).
	auto RegisterTyped = [this](uint32 Type, const TCHAR* Label, bool bActivatable, bool bAcceptsFocus)
	{
		RegisterElementFactory(Type,
			[Label, bActivatable, bAcceptsFocus](uint32 ElementId, uint32 InType) -> TSharedPtr<FACEUIElement>
			{
				TSharedPtr<FACEUIElement> El = MakeShared<FACEUIElement>();
				El->ElementId = ElementId;
				El->Type = InType;
				El->bActivatable = bActivatable;
				El->bAcceptsFocus = bAcceptsFocus;
				El->DebugName = FString::Printf(TEXT("%s_0x%08X"), Label, ElementId);
				return El;
			});
	};

	// Containers / plain regions.
	RegisterTyped(ACEUI::ElementType::Field, TEXT("Field"), true, false);
	RegisterTyped(ACEUI::ElementType::Panel, TEXT("Panel"), true, false);
	RegisterTyped(ACEUI::ElementType::GroupBox, TEXT("GroupBox"), true, false);
	// Controls the player presses / drags.
	RegisterTyped(ACEUI::ElementType::Button, TEXT("Button"), true, false);
	RegisterTyped(ACEUI::ElementType::Dragbar, TEXT("Dragbar"), true, false);
	RegisterTyped(ACEUI::ElementType::Resizebar, TEXT("Resizebar"), true, false);
	RegisterTyped(ACEUI::ElementType::Scrollbar, TEXT("Scrollbar"), true, false);
	RegisterTyped(ACEUI::ElementType::Menu, TEXT("Menu"), true, false);
	RegisterTyped(ACEUI::ElementType::ColorPicker, TEXT("ColorPicker"), true, false);
	RegisterTyped(ACEUI::ElementType::Meter, TEXT("Meter"), true, false);
	RegisterTyped(ACEUI::ElementType::ListBox, TEXT("ListBox"), true, false);
	RegisterTyped(ACEUI::ElementType::Browser, TEXT("Browser"), true, false);
	// Labels and 3D render hosts are never click targets — a Viewport that swallowed clicks
	// would block world picking through PortalSpace and the inventory paperdoll.
	RegisterTyped(ACEUI::ElementType::Text, TEXT("Text"), false, false);
	RegisterTyped(ACEUI::ElementType::Viewport, TEXT("Viewport"), false, false);
}

void UACEUIElementManager::Shutdown()
{
	ResourceResolver = nullptr;
	ClearRoots();
	Factories.Reset();
	SyntheticRoot.Reset();
	FocusElement.Reset();
	ActiveElement.Reset();
	CaptureElement.Reset();
	HoverElement.Reset();
	DragFloaty.Reset();
	bHotClicking = false;
	bDragMoved = false;
}

void UACEUIElementManager::SetResourceResolver(UACEUIResourceResolver* InResolver)
{
	ResourceResolver = InResolver;
}

FIntRect UACEUIElementManager::GetCanvasViewportRect(FVector2D ViewportSize) const
{
	const int32 Vw = FMath::Max(1, FMath::FloorToInt(ViewportSize.X));
	const int32 Vh = FMath::Max(1, FMath::FloorToInt(ViewportSize.Y));
	return FIntRect(0, 0, Vw, Vh);
}

FVector2D UACEUIElementManager::GetCanvasScale(FVector2D ViewportSize) const
{
	// Retail bitmaps and glyphs are physical pixels, including the centered login panels.
	return FVector2D(1.f, 1.f);
}

namespace
{
	/**
	 * Retail UIElement::UpdateForParentSizeChange (acclient.c:158919): each edge of the
	 * authored box re-anchors independently against the parent's authored-vs-current size.
	 * Left/Top modes: 2 = follow parent delta, 3 = center, 4 = proportional, 0/1 = keep.
	 * Right/Bottom modes: 1 = follow parent delta, 3 = center, 4 = proportional, 0/2 = keep.
	 * Disagreeing edge pairs stretch the element (SmartBox/Keyboard fill, PowerBar widens).
	 */
	struct FRetailReflow
	{
		static void Reflow(const TSharedPtr<FACEUIElement>& El, int32 OPw, int32 OPh, int32 CPw, int32 CPh, bool bForce=false)
		{
			if (!El.IsValid())
			{
				return;
			}
			if (El->LayoutAuthoredW < 0)
			{
				El->LayoutAuthoredW = El->Width;
				El->LayoutAuthoredH = El->Height;
				El->LastReflowW = El->Width;
				El->LastReflowH = El->Height;
			}
			const int32 L = El->LayoutAuthoredX != MIN_int32 ? El->LayoutAuthoredX : El->X;
			const int32 T = El->LayoutAuthoredY != MIN_int32 ? El->LayoutAuthoredY : El->Y;
			const int32 W = El->LayoutAuthoredW;
			const int32 H = El->LayoutAuthoredH;
			const int32 R = L + W;
			const int32 B = T + H;
			const int32 DW = CPw - OPw;
			const int32 DH = CPh - OPh;
			const float SX = OPw > 0 ? static_cast<float>(CPw) / static_cast<float>(OPw) : 1.f;
			const float SY = OPh > 0 ? static_cast<float>(CPh) / static_cast<float>(OPh) : 1.f;

			int32 NewL = L;
			switch (El->LeftEdge)
			{
			case 2: NewL = L + DW; break;
			case 3: NewL = (CPw - W) / 2; break;
			case 4: NewL = FMath::RoundToInt(static_cast<float>(L) * SX); break;
			default: break;
			}
			int32 NewR = R;
			switch (El->RightEdge)
			{
			case 1: NewR = R + DW; break;
			case 3: NewR = (CPw + W) / 2; break;
			case 4: NewR = FMath::RoundToInt(static_cast<float>(R) * SX); break;
			default: break;
			}
			int32 NewT = T;
			switch (El->TopEdge)
			{
			case 2: NewT = T + DH; break;
			case 3: NewT = (CPh - H) / 2; break;
			case 4: NewT = FMath::RoundToInt(static_cast<float>(T) * SY); break;
			default: break;
			}
			int32 NewB = B;
			switch (El->BottomEdge)
			{
			case 1: NewB = B + DH; break;
			case 3: NewB = (CPh + H) / 2; break;
			case 4: NewB = FMath::RoundToInt(static_cast<float>(B) * SY); break;
			default: break;
			}

			El->EdgeAnchorX = NewL - El->X;
			El->EdgeAnchorY = NewT - El->Y;
			El->RecomputeLayoutOffset();

			// Only write size when the reflow result changes — elements with agreeing
			// edges keep authored size, so binder/user-resize mutations survive reflow.
			int32 NewW = FMath::Clamp(NewR - NewL, El->MinWidth, FMath::Max(El->MinWidth, El->MaxWidth));
			if (El->ElementName == TEXT("RootGameplay_PowerBar_Field"))
			{
				// The jump meter stretches with the desktop before applying its user's width adjustment.
				El->AuthoredWidth = NewW;
				NewW = FMath::Clamp(NewW + El->UserResizeW, El->MinWidth, El->MaxWidth);
			}
			const int32 NewH = FMath::Clamp(NewB - NewT, El->MinHeight, FMath::Max(El->MinHeight, El->MaxHeight));
			const bool bChangedW = bForce || NewW != El->LastReflowW;
			const bool bChangedH = bForce || NewH != El->LastReflowH;
			if (bChangedW)
			{
				El->Width = NewW;
				El->LastReflowW = NewW;
			}
			if (bChangedH)
			{
				El->Height = NewH;
				El->LastReflowH = NewH;
			}
			// Children reflow against this element's authored vs current size.
			if ((bChangedW || bChangedH) && El->ElementName != TEXT("ChatLogScrollbar"))
			{
				for (const TSharedPtr<FACEUIElement>& Child : El->Children)
				{
					Reflow(Child, W, H, El->Width, El->Height, bForce);
				}
			}
		}
	};

	bool IsChatFloaty(const TSharedPtr<FACEUIElement>& El)
	{
		return El && (El->ElementName == TEXT("RootGameplay_FloatyMainChat_Field")
			|| El->ElementName.StartsWith(TEXT("RootGameplay_FloatyChat")));
	}
}

void UACEUIElementManager::ApplyEdgeAnchoredLayout(int32 ViewportWidth, int32 ViewportHeight)
{
	if (ViewportWidth < 1 || ViewportHeight < 1) return;
	const FVector2D CharScale = GetCanvasScale(FVector2D(
		static_cast<float>(ViewportWidth), static_cast<float>(ViewportHeight)));
	const float CharS = FMath::Max(KINDA_SMALL_NUMBER, CharScale.X);


	for (const TSharedPtr<FACEUIElement>& Root : Roots)
	{
		if (!Root.IsValid())
		{
			continue;
		}

		// Character screens keep their authored 800×600 pixels and center in the viewport.
        if (Root->ElementName == TEXT("RootCharGenMaster"))
        {
            Root->Width=800;Root->Height=600;
            Root->EdgeAnchorX=FMath::RoundToInt((ViewportWidth/CharS-800)*.5f);
            Root->EdgeAnchorY=FMath::RoundToInt((ViewportHeight/CharS-600)*.5f);
            Root->RecomputeLayoutOffset();continue;
        }
		if (Root->ElementName == TEXT("CharacterManagementField"))
		{
			Root->Width = ACEUI::ReferenceWidth;
			Root->Height = ACEUI::ReferenceHeight;
			Root->EdgeAnchorX = FMath::RoundToInt(
				(static_cast<float>(ViewportWidth) / CharS - static_cast<float>(ACEUI::ReferenceWidth)) * 0.5f);
			Root->EdgeAnchorY = FMath::RoundToInt(
				(static_cast<float>(ViewportHeight) / CharS - static_cast<float>(ACEUI::ReferenceHeight)) * 0.5f);
			Root->UserDragX = 0;
			Root->UserDragY = 0;
			Root->RecomputeLayoutOffset();

			for (const TSharedPtr<FACEUIElement>& Child : Root->Children)
			{
				if (!Child.IsValid())
				{
					continue;
				}
				// The character binder owns Delete/Restore, modal and credits visibility.
				// Re-anchoring must not reopen a dismissed dialog every frame.
				Child->EdgeAnchorX = 0;
				Child->EdgeAnchorY = 0;
				Child->RecomputeLayoutOffset();
			}
			continue;
		}

		// Retail RefreshEvent: resize the root element to the display and let the
		// authored edge anchors reflow every descendant.
		if (Root->ElementName == TEXT("RootGameplay_Field"))
		{
			if (Root->LayoutAuthoredW < 0)
			{
				Root->LayoutAuthoredW = Root->Width;
				Root->LayoutAuthoredH = Root->Height;
			}
			// HUD panels retain the classic minimum layout canvas. The renderer's
			// frame and its grips always use the actual drawable desktop size.
			Root->Width = FMath::Max(ACEUI::ReferenceWidth, ViewportWidth);
			Root->Height = FMath::Max(ACEUI::ReferenceHeight, ViewportHeight);
			Root->EdgeAnchorX = 0;
			Root->EdgeAnchorY = 0;
			Root->UserDragX = 0;
			Root->UserDragY = 0;
			Root->RecomputeLayoutOffset();

			for (const TSharedPtr<FACEUIElement>& Child : Root->Children)
			{
				if (Child->ElementName == SmartBoxName)
				{
					Child->AuthoredWidth = ViewportWidth;
					Child->AuthoredHeight = ViewportHeight;
					ApplyFloatyResizeLayout(Child);
					continue;
				}
				FRetailReflow::Reflow(Child,
					Root->LayoutAuthoredW, Root->LayoutAuthoredH, Root->Width, Root->Height);
			}

			// Apply the same preference during reflow and active pointer drags.
			if (ACERuntimeOptions::Get(TEXT("ConstrainUIWindows")) <= .5f) continue;
			for (const TSharedPtr<FACEUIElement>& Child : Root->Children)
			{
				if (Child && Child->bVisible && Child->ElementName != SmartBoxName)
					ConstrainWindow(Child, FIntPoint(Root->Width, Root->Height));
			}
		}
	}
}

void UACEUIElementManager::ConstrainWindow(const TSharedPtr<FACEUIElement>& Window, FIntPoint ViewSize, bool bForce)
{
    if (FACEDesktopDisplay::IsModeChangePending() || !Window || Window->Width<=0 || Window->Height<=0 || ViewSize.X<=0 || ViewSize.Y<=0
        || (!bForce && ACERuntimeOptions::Get(TEXT("ConstrainUIWindows"))<=.5f)) return;
    // Shrinking the viewport/UI scale must leave bottom controls accessible.
    if (Window->Height>ViewSize.Y && Window->ElementName.StartsWith(TEXT("RootGameplay_Floaty"))
        && !IsFixedSizeFloaty(Window->ElementName))
    {
        if (Window->AuthoredHeight<0) Window->AuthoredHeight=Window->Height;
        Window->UserResizeH=ViewSize.Y-Window->AuthoredHeight;
        ApplyFloatyResizeLayout(Window);
    }
    const int32 X=Window->GetDrawX(),Y=Window->GetDrawY();
    Window->UserDragX+=FMath::Clamp(X,0,FMath::Max(0,ViewSize.X-Window->Width))-X;
    Window->UserDragY+=FMath::Clamp(Y,0,FMath::Max(0,ViewSize.Y-Window->Height))-Y;
    Window->RecomputeLayoutOffset();
}

bool UACEUIElementManager::ViewportToCanvas(
	FVector2D ViewportPos, FVector2D ViewportSize, int32& OutCanvasX, int32& OutCanvasY) const
{
	if (ViewportSize.X < 1.f || ViewportSize.Y < 1.f)
	{
		return false;
	}
	const FVector2D Scale = GetCanvasScale(ViewportSize);
	const float SX = FMath::Max(KINDA_SMALL_NUMBER, Scale.X);
	const float SY = FMath::Max(KINDA_SMALL_NUMBER, Scale.Y);
	OutCanvasX = FMath::FloorToInt(ViewportPos.X / SX);
	OutCanvasY = FMath::FloorToInt(ViewportPos.Y / SY);
	// Captured drags still need coordinates beyond the viewport. Ordinary hit
	// testing continues to reject those points through the return value.
	return ViewportPos.X >= 0.f && ViewportPos.Y >= 0.f
		&& ViewportPos.X < ViewportSize.X && ViewportPos.Y < ViewportSize.Y;
}

void UACEUIElementManager::ClearRoots()
{
	WorldViewElement.Reset();
	CancelPointerCapture();
	FocusElement.Reset();
	HoverElement.Reset();
	InvalidateNameLookupIndex();
	Roots.Reset();
	if (SyntheticRoot.IsValid())
	{
		SyntheticRoot->ClearChildren();
	}
	DragFloaty.Reset();
	ResizeFloaty.Reset();
	bDragMoved = false;
}

void UACEUIElementManager::AddRoot(const TSharedPtr<FACEUIElement>& Root)
{
	if (!Root.IsValid() || !SyntheticRoot.IsValid())
	{
		return;
	}
	SyntheticRoot->AddChild(Root);
	InvalidateNameLookupIndex();
	Roots.Add(Root);
	SyncLockedChromeVisibility();
}

void UACEUIElementManager::BeginNameLookupPass()
{
	++NameLookupPassDepth;
}

void UACEUIElementManager::EndNameLookupPass()
{
	check(NameLookupPassDepth > 0);
	--NameLookupPassDepth;
}

void UACEUIElementManager::InvalidateNameLookupIndex()
{
	bNameLookupIndexValid = false;
	// Do not retain references to removed windows. Reuse only the allocations,
	// never prior membership/visibility: menus can mutate children directly.
	if (CVarReuseUILookupStorage.GetValueOnGameThread())
		for (auto& Entry:NameLookupIndex) Entry.Value.Reset();
	else NameLookupIndex.Reset();
}

void UACEUIElementManager::BuildNameLookupIndex() const
{
	const uint64 Revision = SyntheticRoot ? SyntheticRoot->TreeRevision : 0;
	if (bNameLookupIndexValid && NameLookupRevision == Revision) return;
	TRACE_CPUPROFILER_EVENT_SCOPE(ACE_UINameIndex);
	for (auto& Entry : NameLookupIndex) Entry.Value.Reset();
	TFunction<void(const TSharedPtr<FACEUIElement>&)> Visit = [&](const auto& Node)
	{
		if (!Node) return;
		if (!Node->ElementName.IsEmpty()) NameLookupIndex.FindOrAdd(Node->ElementName).Add(Node);
		for (const auto& Child : Node->Children) Visit(Child);
	};
	Visit(SyntheticRoot);
	for(auto It=NameLookupIndex.CreateIterator();It;++It) if(It.Value().IsEmpty()) It.RemoveCurrent();
	bNameLookupIndexValid = true;
	NameLookupRevision = Revision;
}

TSharedPtr<FACEUIElement> UACEUIElementManager::FindElementByName(const FString& ElementName) const
{
	if (ElementName.IsEmpty() || !SyntheticRoot.IsValid())
	{
		return nullptr;
	}
	TArray<TSharedPtr<FACEUIElement>> Matches;
	const TArray<TSharedPtr<FACEUIElement>>* Candidates = &Matches;
	if (NameLookupPassDepth > 0 && CVarIndexedUILookups.GetValueOnGameThread() != 0)
	{
		BuildNameLookupIndex();
		Candidates = NameLookupIndex.Find(ElementName);
		if (!Candidates) return nullptr;
	}
	else CollectByName(SyntheticRoot, ElementName, Matches);
	for (const TSharedPtr<FACEUIElement>& Match : *Candidates)
	{
		if (IsAncestorVisible(Match))
		{
			return Match;
		}
	}
	return Candidates->Num() > 0 ? (*Candidates)[0] : nullptr;
}

TSharedPtr<FACEUIElement> UACEUIElementManager::FindElementUnder(
	const FString& AncestorName, const FString& ElementName) const
{
	if (AncestorName.IsEmpty() || ElementName.IsEmpty() || !SyntheticRoot.IsValid())
	{
		return nullptr;
	}
	TArray<TSharedPtr<FACEUIElement>> Ancestors;
	const auto* Candidates = &Ancestors;
	if (NameLookupPassDepth > 0 && CVarIndexedUILookups.GetValueOnGameThread() != 0)
	{
		BuildNameLookupIndex();
		Candidates = NameLookupIndex.Find(AncestorName);
		if (!Candidates) return nullptr;
	}
	else CollectByName(SyntheticRoot, AncestorName, Ancestors);
	TSharedPtr<FACEUIElement> Fallback;
	for (const auto& Ancestor : *Candidates)
	{
		if (auto Child = FindElementByNameRecursive(Ancestor, ElementName))
		{
			if (IsAncestorVisible(Ancestor)) return Child;
			if (!Fallback) Fallback = Child;
		}
	}
	return Fallback;
}

bool UACEUIElementManager::SetElementVisibleByName(const FString& ElementName, bool bVisible)
{
	TSharedPtr<FACEUIElement> El = FindElementByName(ElementName);
	if (!El.IsValid())
	{
		return false;
	}
	El->bVisible = bVisible;
	if (bVisible)
	{
		// A mode change can reveal several nested panels in succession. Only
		// their own chrome needs refreshing. Lock changes and layout loads
		// still walk every window, including currently hidden ones.
		if (El == SyntheticRoot || El->ElementName == TEXT("RootGameplay_Field")
			|| El->ElementName == SmartBoxName || El->Type == ACEUI::ElementType::Resizebar)
		{
			SyncLockedChromeVisibility();
		}
		else
		{
			SyncLockedChromeRecursive(El, IsUiLocked());
		}
	}
	return true;
}

void UACEUIElementManager::SetUiLocked(bool bLocked)
{
	if (bUiLocked == bLocked)
	{
		return;
	}
	bUiLocked = bLocked;
	if (IsUiLocked())
	{
		CancelPointerCapture();
	}
	SyncLockedChromeVisibility();
	SaveFloatyLayout();
}

void UACEUIElementManager::SetQuickShowUi(bool bShow)
{
	if (bQuickShowUi == bShow) return;
	bQuickShowUi = bShow;
	if (IsUiLocked())
	{
		// Commit a drag before hiding its handle; the permanent lock preference
		// is deliberately untouched by this temporary hold action.
		SaveFloatyLayout();
		CancelPointerCapture();
	}
	SyncLockedChromeVisibility();
}

void UACEUIElementManager::SyncLockedChromeVisibility()
{
	if (!SyntheticRoot.IsValid())
	{
		return;
	}
	SyncLockedChromeRecursive(SyntheticRoot, IsUiLocked());
	if (const auto View = FindElementByName(SmartBoxName))
	{
		WorldViewElement = View;
		View->bVisible = bDesktopWorldView;
		View->bActivatable = false;
		for (const auto& Child : View->Children)
			if (Child->Type == ACEUI::ElementType::Resizebar) Child->bVisible = !IsUiLocked();
	}
}

void UACEUIElementManager::SetDesktopWorldViewEnabled(bool bEnabled)
{
	if (bEnabled == bDesktopWorldView) return;
	bDesktopWorldView = bEnabled;
	SyncLockedChromeVisibility();
}

FIntRect UACEUIElementManager::GetWorldViewRect(FIntPoint CanvasSize) const
{
	const FIntRect Canvas(FIntPoint::ZeroValue, CanvasSize);
	if (bDesktopWorldView)
	{
		if (const auto View = WorldViewElement.Pin(); View && View->bVisible)
		{
			const FIntPoint Origin = View->GetScreenOrigin();
			FIntRect Rect(Origin, Origin + FIntPoint(View->Width, View->Height));
			Rect.Clip(Canvas);
			if (!Rect.IsEmpty()) return Rect;
		}
	}
	return Canvas;
}

TSharedPtr<FACEUIElement> UACEUIElementManager::FindFloatyRoot(const TSharedPtr<FACEUIElement>& Element)
{
	for (TSharedPtr<FACEUIElement> Cur = Element; Cur.IsValid(); Cur = Cur->Parent.Pin())
	{
		if (IsSavedLayoutWindow(Cur->ElementName)
			|| Cur->ElementName == TEXT("RootFloatyPowerBar_Field"))
		{
			return Cur;
		}
	}
	return nullptr;
}

bool UACEUIElementManager::IsFloatyDragHandle(const TSharedPtr<FACEUIElement>& Element)
{
	if (!Element.IsValid())
	{
		return false;
	}
	const FString& Name = Element->ElementName;
	// The native radar grip is a Button, not a Dragbar. Keep the radar face
	// available for blip selection and only move it from the authored grip.
	if (Name == TEXT("RadarDrag")) return true;
	// This meter has no clickable controls. Its fill/label are safe grab areas,
	// so repositioning a charging jump does not require hitting a five-pixel rim.
	if (const auto Window = FindFloatyRoot(Element); Window
		&& (Window->ElementName == TEXT("RootGameplay_PowerBar_Field")
			|| Window->ElementName == TEXT("RootFloatyPowerBar_Field"))) return true;
	if (Name == TEXT("InvTitleText") || Name == TEXT("TitleText") || Name == TEXT("TitleBackground")
		|| Name == TEXT("TitleBar") || Name == TEXT("DisplayedBookNameText")) return true;
	if (Name.EndsWith(TEXT("DragArea")) || Name.Contains(TEXT("TitleDrag")))
	{
		return true;
	}
	if (Element->Type == ACEUI::ElementType::Dragbar)
	{
		return true;
	}
	// Top borders double as drag strips when unlocked.
	return Name.Contains(TEXT("TopBorder")) && !Name.Contains(TEXT("Locked"));
}

bool UACEUIElementManager::IsFloatyResizeHandle(const TSharedPtr<FACEUIElement>& Element)
{
	if (!Element.IsValid())
	{
		return false;
	}
	const auto Floaty = FindFloatyRoot(Element);
	if (!Floaty || IsFixedSizeFloaty(Floaty->ElementName)) return false;
	return Element->Type == ACEUI::ElementType::Resizebar
		&& (Element->bResizeLeft || Element->bResizeRight || Element->bResizeTop || Element->bResizeBottom);
}

EMouseCursor::Type UACEUIElementManager::GetWindowCursor(FVector2D ViewportPos, FVector2D ViewportSize) const
{
	if (IsUiLocked()) return EMouseCursor::Default;
	int32 X = 0, Y = 0;
	if (!ViewportToCanvas(ViewportPos, ViewportSize, X, Y) && !CaptureElement) return EMouseCursor::Default;
	const auto Hit = CaptureElement ? CaptureElement : HitTestCanvas(X, Y);
	if (!Hit || !Hit->IsPaintVisible() || !FindFloatyRoot(Hit)) return EMouseCursor::Default;
	if (IsFloatyResizeHandle(Hit))
	{
		const bool H = Hit->bResizeLeft || Hit->bResizeRight;
		const bool V = Hit->bResizeTop || Hit->bResizeBottom;
		if (H && V) return Hit->bResizeLeft == Hit->bResizeTop
			? EMouseCursor::ResizeSouthEast : EMouseCursor::ResizeSouthWest;
		return H ? EMouseCursor::ResizeLeftRight : EMouseCursor::ResizeUpDown;
	}

	return IsFloatyDragHandle(Hit) ? EMouseCursor::CardinalCross : EMouseCursor::Default;
}

void UACEUIElementManager::ApplyFloatyResizeLayout(const TSharedPtr<FACEUIElement>& Floaty)
{
	if (!Floaty.IsValid())
	{
		return;
	}
	if (Floaty->ElementName == SmartBoxName)
	{
		const auto Parent = Floaty->Parent.Pin();
		if (!Parent) return;
		if (Floaty->LayoutAuthoredW < 0)
		{
			Floaty->LayoutAuthoredW = Floaty->Width;
			Floaty->LayoutAuthoredH = Floaty->Height;
		}
		if (Floaty->AuthoredWidth < 0) Floaty->AuthoredWidth = Parent->Width;
		if (Floaty->AuthoredHeight < 0) Floaty->AuthoredHeight = Parent->Height;
		const int32 CanvasW = Floaty->AuthoredWidth, CanvasH = Floaty->AuthoredHeight;
		const int32 H = FMath::Clamp(CanvasH + Floaty->UserResizeH,
			FMath::Min(Floaty->MinHeight, CanvasH), CanvasH);
		// gmSmartBoxUI::ResizeTo enforces a minimum width of 0.8 times height.
		const int32 W = FMath::Clamp(CanvasW + Floaty->UserResizeW,
			FMath::Min(CanvasW, FMath::Max(Floaty->MinWidth, H * 4 / 5)), CanvasW);
		Floaty->EdgeAnchorX = FMath::Clamp(Floaty->UserDragX, 0, CanvasW - W) - Floaty->UserDragX;
		Floaty->EdgeAnchorY = FMath::Clamp(Floaty->UserDragY, 0, CanvasH - H) - Floaty->UserDragY;
		Floaty->RecomputeLayoutOffset();
		if (W != Floaty->Width || H != Floaty->Height)
		{
			Floaty->Width = W;
			Floaty->Height = H;
			for (const auto& Child : Floaty->Children)
				FRetailReflow::Reflow(Child, Floaty->LayoutAuthoredW, Floaty->LayoutAuthoredH, W, H);
		}
		return;
	}
	if (Floaty->AuthoredHeight < 0)
	{
		Floaty->AuthoredHeight = Floaty->Height;
	}
	if (Floaty->ElementName == TEXT("RootGameplay_PowerBar_Field") || Floaty->ElementName == TEXT("RootFloatyPowerBar_Field"))
	{
		if (Floaty->LayoutAuthoredW < 0)
		{
			Floaty->LayoutAuthoredW = Floaty->Width;
			Floaty->LayoutAuthoredH = Floaty->Height;
		}
		if (Floaty->AuthoredWidth < 0) Floaty->AuthoredWidth = Floaty->LayoutAuthoredW;
		Floaty->Width = FMath::Clamp(Floaty->AuthoredWidth + Floaty->UserResizeW, Floaty->MinWidth, Floaty->MaxWidth);
		for (const auto& Child : Floaty->Children)
			FRetailReflow::Reflow(Child, Floaty->LayoutAuthoredW, Floaty->LayoutAuthoredH, Floaty->Width, Floaty->Height);
		return;
	}
	if (Floaty->ElementName == TEXT("RootGameplay_FloatyCombatPanel_Field"))
	{
		if (Floaty->LayoutAuthoredW < 0) Floaty->LayoutAuthoredW = Floaty->Width;
		if (Floaty->LayoutAuthoredH < 0) Floaty->LayoutAuthoredH = Floaty->Height;
		if (Floaty->AuthoredWidth < 0) Floaty->AuthoredWidth = Floaty->LayoutAuthoredW;
		Floaty->Width = FMath::Clamp(Floaty->AuthoredWidth + Floaty->UserResizeW, Floaty->MinWidth, Floaty->MaxWidth);
		Floaty->Height = FMath::Clamp(Floaty->GetLayoutHeight(), Floaty->MinHeight, Floaty->MaxHeight);
		for (const auto& Child : Floaty->Children)
		{
			if (Child->ElementName == TEXT("Spellcasting"))
			{
				// The spell binder places its scrolling icon strip and Cast button.
				Child->Width = Floaty->Width - 10;
				Child->Height = Floaty->Height - 10;
			}
			else FRetailReflow::Reflow(Child, Floaty->LayoutAuthoredW, Floaty->LayoutAuthoredH, Floaty->Width, Floaty->Height);
		}
		return;
	}
	if (Floaty->ElementName == TEXT("RootGameplay_FloatyPanel_Field"))
	{
		// Snapshot the resolved retail tree before binders place dynamic content.
		// Reflow every page from that same baseline, including currently hidden tabs.
		TFunction<void(const TSharedPtr<FACEUIElement>&)> Capture = [&](const auto& Node)
		{
			if (Node->LayoutAuthoredX != MIN_int32) return;
			Node->LayoutAuthoredX = Node->X; Node->LayoutAuthoredY = Node->Y;
			Node->LayoutAuthoredW = Node->LastReflowW = Node->Width;
			Node->LayoutAuthoredH = Node->LastReflowH = Node->Height;
			for (const auto& Child : Node->Children) Capture(Child);
		};
		for (const auto& Child : Floaty->Children) Capture(Child);
		if (Floaty->AuthoredWidth < 0) Floaty->AuthoredWidth = Floaty->Width;
		Floaty->Height = FMath::Clamp(Floaty->GetLayoutHeight(), Floaty->MinHeight, Floaty->MaxHeight);
		Floaty->UserResizeH = Floaty->Height - Floaty->AuthoredHeight;
		for (const auto& Child : Floaty->Children)
			FRetailReflow::Reflow(Child, Floaty->AuthoredWidth, Floaty->AuthoredHeight, Floaty->Width, Floaty->Height);
		return;
	}
	if (!IsChatFloaty(Floaty) && !IsVitalsFloaty(Floaty)
		&& Floaty->ElementName != TEXT("RootGameplay_FloatyEnvPanel_Field") && Floaty->AuthoredWidth >= 0)
	{
		const int32 NewW = FMath::Clamp(Floaty->AuthoredWidth + Floaty->UserResizeW, Floaty->MinWidth, Floaty->MaxWidth);
		if (NewW != Floaty->Width)
		{
			Floaty->Width = NewW;
			for (const auto& Child : Floaty->Children)
				FRetailReflow::Reflow(Child, Floaty->AuthoredWidth, Floaty->AuthoredHeight, NewW, Floaty->Height);
		}
	}
	if (Floaty->ElementName == TEXT("RootGameplay_FloatyToolbar_Field"))
		Floaty->UserResizeH = FMath::Clamp(Floaty->GetLayoutHeight(), Floaty->MinHeight, Floaty->MaxHeight) - Floaty->AuthoredHeight;
	if (IsChatFloaty(Floaty) || IsVitalsFloaty(Floaty) || Floaty->ElementName == TEXT("RootGameplay_FloatyEnvPanel_Field")
		|| Floaty->ElementName == TEXT("RootGameplay_Admin_Field"))
	{
		// Retail vitals carry horizontal resize flags and fixed min/max heights.
		// Reflow their authored anchors so meters, caps and labels follow width.
		if (Floaty->AuthoredWidth < 0) Floaty->AuthoredWidth=Floaty->Width;
		Floaty->Width=FMath::Clamp(Floaty->AuthoredWidth+Floaty->UserResizeW,Floaty->MinWidth,Floaty->MaxWidth);
		Floaty->Height=FMath::Clamp(Floaty->GetLayoutHeight(),Floaty->MinHeight,Floaty->MaxHeight);
		for (const auto& Child : Floaty->Children)
			FRetailReflow::Reflow(Child,Floaty->AuthoredWidth,Floaty->AuthoredHeight,Floaty->Width,Floaty->Height,IsChatFloaty(Floaty));
		if(IsChatFloaty(Floaty))
		{
			// Rebuild from authored anchors before adding font space. This remains
			// reversible across font changes, resizing, expansion and viewport changes.
			TSharedPtr<FACEUIElement> Entry;
			for(const auto& Child:Floaty->Children)
				if(Child->ElementName==TEXT("ChatEntryField")||Child->ElementName==TEXT("ChatPanelTextEntryField"))Entry=Child;
			if(Entry)
			{
				const int32 OldH=Entry->Height;
				int32 Extra=FMath::Max(0,Floaty->ChatEntryLineHeight+6-OldH);
				for(const auto& Child:Floaty->Children)if(Child->ElementName==TEXT("ChatLogField"))Extra=FMath::Min(Extra,FMath::Max(0,Child->Height-16));
				Entry->Height+=Extra;Entry->EdgeAnchorY-=Extra;Entry->RecomputeLayoutOffset();
				Entry->bStretchImageY=true;
				for(const auto& Child:Entry->Children)FRetailReflow::Reflow(Child,Entry->LayoutAuthoredW,Entry->LayoutAuthoredH,Entry->Width,Entry->Height,true);
				const float Scale=FMath::Max(1.f,Floaty->ChatEntryLineHeight/12.f);
				int32 LeftExtra=0,RightExtra=0;
				for(const auto& Child:Entry->Children)
				{
					if(Child->ElementName!=TEXT("ChatTarget")&&Child->ElementName!=TEXT("SendButton"))continue;
					// These are complete button faces, not repeatable border strips.
					Child->bStretchImageX=true;
					const int32 OldW=Child->Width;
					Child->Width=FMath::RoundToInt(OldW*Scale);
					if(Child->ElementName==TEXT("ChatTarget"))LeftExtra=Child->Width-OldW;
					else {RightExtra=Child->Width-OldW;Child->EdgeAnchorX-=RightExtra;Child->RecomputeLayoutOffset();}
					for(const auto& Label:Child->Children)FRetailReflow::Reflow(Label,Child->LayoutAuthoredW,Child->LayoutAuthoredH,Child->Width,Child->Height,true);
				}
				for(const auto& Child:Entry->Children)if(Child->ElementName==TEXT("ChatPanelTextEntry"))
				{
					const int32 OldW=Child->Width;
					Child->Width=FMath::Max(16,OldW-LeftExtra-RightExtra);Child->EdgeAnchorX+=LeftExtra;Child->RecomputeLayoutOffset();
					for(const auto& Cap:Child->Children)FRetailReflow::Reflow(Cap,Child->LayoutAuthoredW,Child->LayoutAuthoredH,Child->Width,Child->Height,true);
				}
				// These authored row controls and end caps have fixed 17/18px
				// maximum heights. They must grow with the font, not clamp back.
				TFunction<void(const TSharedPtr<FACEUIElement>&)> FitRow=[&](const auto& Node)
				{
					Node->Height=Entry->Height;
					// Stretch the row's art with its font height. Keep horizontal
					// tiling for the entry strip, but never repeat its top/bottom edges.
					Node->bStretchImageY=true;
					for(const auto& Part:Node->Children)FitRow(Part);
				};
				for(const auto& Child:Entry->Children)FitRow(Child);
				for(const auto& Child:Floaty->Children)if(Child->ElementName==TEXT("ChatLogField")||Child->ElementName==TEXT("ChatLogScrollbar"))
				{
					Child->Height-=Extra;
					// Reflow always starts from the authored box. Using the already
					// resized parent as the baseline collapsed the log and scrollbar
					// back to DAT size whenever chat text scaling was applied.
					for(const auto& Part:Child->Children)FRetailReflow::Reflow(Part,Child->LayoutAuthoredW,Child->LayoutAuthoredH,Child->Width,Child->Height,true);
				}
			}
		}
		return;
	}
	const int32 NewH = Floaty->GetLayoutHeight();
	Floaty->Height = NewH;

	const int32 Border = 5;
	const int32 InnerH = FMath::Max(1, NewH - Border * 2);
	const int32 BottomY = NewH - Border;

	for (const TSharedPtr<FACEUIElement>& Child : Floaty->Children)
	{
		if (!Child.IsValid())
		{
			continue;
		}
		const FString& Name = Child->ElementName;
		if (Name.Contains(TEXT("LeftBorder")) || Name.Contains(TEXT("RightBorder")))
		{
			Child->Height = InnerH;
		}
		else if (Name.Contains(TEXT("BottomLeftCorner")) || Name.Contains(TEXT("BottomRightCorner"))
			|| Name.Contains(TEXT("BottomBorder")))
		{
			Child->Y = BottomY;
		}
		else if (Name == TEXT("ToolbarField"))
		{
			Child->Height = InnerH;
		}
		else if (Name == TEXT("PanelPages"))
		{
			Child->Height = InnerH;
			for (const TSharedPtr<FACEUIElement>& Page : Child->Children)
			{
				if (Page.IsValid())
				{
					// Retail reanchors the whole subtree when the shared panel grows.
					// Updating only the page height left effects descriptions midway
					// up the window and gave the spell list none of the extra space.
					if (Page->AuthoredHeight < 0) Page->AuthoredHeight = Page->Height;
					if (Page->AuthoredWidth < 0) Page->AuthoredWidth = Page->Width;
					Page->Height = InnerH;
					for (const auto& Content : Page->Children)
						FRetailReflow::Reflow(Content, Page->AuthoredWidth, Page->AuthoredHeight, Page->Width, InnerH);
				}
			}
		}
		else if (Name == TEXT("ChatLogField"))
		{
			// MainChat: entry strip is 17px above the bottom border.
			constexpr int32 EntryH = 17;
			const int32 LogH = FMath::Max(16, NewH - Border - EntryH - Child->Y);
			Child->Height = LogH;
			for (const TSharedPtr<FACEUIElement>& LogChild : Child->Children)
			{
				if (!LogChild.IsValid())
				{
					continue;
				}
				if (LogChild->ElementName == TEXT("ChatLog")
					|| LogChild->ElementName == TEXT("ChatLogScrollbar"))
				{
					LogChild->Height = LogH;
				}
			}
		}
		else if (Name == TEXT("ChatEntryField"))
		{
			Child->Y = NewH - Border - Child->Height;
		}
		else if (Name == TEXT("ItemExamineUI") || Name == TEXT("BasicCreatureExamineUI") || Name == TEXT("SpellExamineUI"))
		{
			Child->Height = FMath::Max(64, NewH - Border - Child->Y);
			for (const auto& Sub : Child->Children)
			{
				if (!Sub) continue;
				const FString& N = Sub->ElementName;
				if (N == TEXT("ItemDisplayText") || N.StartsWith(TEXT("ItemDisplayTextScrollbar")))
					Sub->Height = FMath::Max(32, Child->Height - 79);
				else if (N == TEXT("SpellDisplayText") || N == TEXT("SpellDisplayTextScrollbar"))
					Sub->Height = FMath::Max(32, Child->Height - Sub->Y - 4);
				else if (N == TEXT("ItemExamBackground_Divider_Lower")) Sub->Y = Child->Height - 79;
				else if (N == TEXT("ItemExamBackground_Paper") || N == TEXT("ItemInscriptionText")) Sub->Y = Child->Height - 74;
				else if (N == TEXT("ItemInscriptionSignatureText")) Sub->Y = Child->Height - 17;
				else if (N == TEXT("BasicCreatureExamBackground")) Sub->Height = Child->Height;
				else if (N == TEXT("BasicCreatureExam_ExtraInfo")) Sub->Height = FMath::Max(1, Child->Height - Sub->Y);
			}
		}
	}
}

TSharedPtr<FACEUIElement> UACEUIElementManager::FindWindowAtCanvas(int32 CanvasX, int32 CanvasY) const
{
    if (!SyntheticRoot) return nullptr;
    for (int32 Ri=SyntheticRoot->Children.Num()-1; Ri>=0; --Ri)
    {
        const auto Root=SyntheticRoot->Children[Ri];
        if (!Root || !Root->bVisible || Root->ElementName != TEXT("RootGameplay_Field")) continue;
        for (int32 I=Root->Children.Num()-1; I>=0; --I)
        {
            const auto Window=Root->Children[I];
            if (!Window || !Window->IsPaintVisible() || Window->Width<=0 || Window->Height<=0
                || Window->ElementName == TEXT("RootGameplay_SmartBox_Field")) continue;
            // The keyboard root is a full-screen anchoring field; only its
            // centered frame covers other windows or receives pointer input.
            const auto Bounds=Window->ElementName==TEXT("RootGameplay_Keyboard_Field")
                ? FindElementByNameRecursive(Window,TEXT("KeyboardFrame")) : Window;
            if(!Bounds)continue;
            const FIntPoint O=Bounds->GetScreenOrigin();
            if (CanvasX>=O.X && CanvasY>=O.Y && CanvasX<O.X+Bounds->Width && CanvasY<O.Y+Bounds->Height)
                return Window;
        }
    }
    return nullptr;
}

TSharedPtr<FACEUIElement> UACEUIElementManager::HitTestCanvas(int32 CanvasX, int32 CanvasY) const
{
    const auto HitTestMask = [this](const FACEUIElement& Element, FIntPoint Point)
    {
        if (!ResourceResolver) return true;
        const FACEUIStateMedia* State = Element.States.Find(Element.PaintState);
        // An image-only rollover/pressed state does not replace the region's interaction mask.
        const uint32 MaskId = State && State->AlphaFileId ? State->AlphaFileId : Element.AlphaFileId;
        return ResourceResolver->IsPointInHitMask(MaskId, Point);
    };
    if (const auto Window=FindWindowAtCanvas(CanvasX,CanvasY))
    {
        const auto Parent=Window->Parent.Pin();
        const FIntPoint O=Parent ? Parent->GetScreenOrigin() : FIntPoint::ZeroValue;
        const auto Hit=Window->HitTestInParentSpace(CanvasX-O.X,CanvasY-O.Y,HitTestMask);
        if (IsUiLocked() && (IsFloatyDragHandle(Hit) || IsFloatyResizeHandle(Hit))) return Window;
        if (!IsUiLocked() && FindFloatyRoot(Window))
        {
            // Buttons, slots and resize grips keep priority over title/drag art.
            const bool bControl = Hit && (Hit->Type == ACEUI::ElementType::Button
                || Hit->Type == ACEUI::ElementType::Resizebar || Hit->bPanelTab
                || Hit->ElementName.EndsWith(TEXT("Button")) || Hit->ElementName.EndsWith(TEXT("Slot")));
            if (!bControl)
            {
                TFunction<TSharedPtr<FACEUIElement>(const TSharedPtr<FACEUIElement>&)> FindDrag = [&](const auto& Node) -> TSharedPtr<FACEUIElement>
                {
                    if (!Node || !Node->IsPaintVisible()) return nullptr;
                    const FIntPoint P = Node->GetScreenOrigin();
                    if (CanvasX < P.X || CanvasY < P.Y || CanvasX >= P.X + Node->Width || CanvasY >= P.Y + Node->Height) return nullptr;
                    for (int32 I = Node->Children.Num()-1; I >= 0; --I)
                        if (const auto Drag = FindDrag(Node->Children[I])) return Drag;
                    return IsFloatyResizeHandle(Node) || IsFloatyDragHandle(Node) ? Node : nullptr;
                };
                if (const auto Drag = FindDrag(Window)) return Drag;
            }
        }
        return Hit ? Hit : Window; // Empty panel bodies must not activate controls behind them.
    }

	if (!SyntheticRoot.IsValid())
	{
		return nullptr;
	}
	for (int32 i = SyntheticRoot->Children.Num() - 1; i >= 0; --i)
	{
		if (TSharedPtr<FACEUIElement> Hit =
            SyntheticRoot->Children[i]->HitTestInParentSpace(CanvasX, CanvasY, HitTestMask))
		{
			if (IsUiLocked() && (IsFloatyDragHandle(Hit) || IsFloatyResizeHandle(Hit)))
			{
				if (const auto Floaty = FindFloatyRoot(Hit)) return Floaty;
				return Hit->Parent.Pin();
			}
			return Hit;
		}
	}
	return nullptr;
}

void UACEUIElementManager::SetFocusElement(const TSharedPtr<FACEUIElement>& Element)
{
	FocusElement = Element;
}

void UACEUIElementManager::SetActiveElement(const TSharedPtr<FACEUIElement>& Element)
{
	ActiveElement = Element;
}

void UACEUIElementManager::NotifyMouseMove(FVector2D ViewportPos, FVector2D ViewportSize)
{
	int32 Cx = 0, Cy = 0;
	if (!ViewportToCanvas(ViewportPos, ViewportSize, Cx, Cy)
		&& !(ViewportSize.X >= 1.f && ViewportSize.Y >= 1.f && CaptureElement.IsValid()
			&& (ResizeFloaty.IsValid() || DragFloaty.IsValid())))
	{
		HoverElement.Reset();
		return;
	}
	PointerCanvas = FIntPoint(Cx, Cy);

	if (ResizeFloaty.IsValid() && !IsUiLocked())
	{
		const int32 Dx=Cx-ResizeGrabCanvasX, Dy=Cy-ResizeGrabCanvasY;
		if (FMath::Abs(Dx)>2 || FMath::Abs(Dy)>2) bDragMoved=true;
		const int32 W=ResizeFloaty->AuthoredWidth, H=ResizeFloaty->AuthoredHeight;
		int32 MaxW=ResizeFloaty->MaxWidth, MaxH=ResizeFloaty->MaxHeight;
		const bool bWorldView = ResizeFloaty->ElementName == SmartBoxName;
		if (bWorldView)
		{
			MaxW = bResizeLeft ? ResizeStartUserDragX + W + ResizeStartUserW : W - ResizeStartUserDragX;
			MaxH = bResizeTop ? ResizeStartUserDragY + H + ResizeStartUserH : H - ResizeStartUserDragY;
		}
		const int32 NewH=FMath::Clamp(H+ResizeStartUserH+(bResizeTop ? -Dy : bResizeBottom ? Dy : 0),FMath::Min(ResizeFloaty->MinHeight, MaxH),MaxH);
		const int32 MinW = bWorldView ? FMath::Max(ResizeFloaty->MinWidth, NewH * 4 / 5) : ResizeFloaty->MinWidth;
		const int32 NewW=FMath::Clamp(W+ResizeStartUserW+(bResizeLeft ? -Dx : bResizeRight ? Dx : 0),FMath::Min(MinW, MaxW),MaxW);
		ResizeFloaty->UserResizeW=NewW-W; ResizeFloaty->UserResizeH=NewH-H;
		if (bResizeLeft) ResizeFloaty->UserDragX=ResizeStartUserDragX-(NewW-W-ResizeStartUserW);
		if (bResizeTop) ResizeFloaty->UserDragY=ResizeStartUserDragY-(NewH-H-ResizeStartUserH);
		ResizeFloaty->RecomputeLayoutOffset(); ApplyFloatyResizeLayout(ResizeFloaty);
		if (!bWorldView) ConstrainWindow(ResizeFloaty,GetScreenLayoutSize());
		HoverElement = ResizeFloaty;
		return;
	}

	if (DragFloaty.IsValid() && !IsUiLocked())
	{
		const int32 Dx = Cx - DragGrabCanvasX;
		const int32 Dy = Cy - DragGrabCanvasY;
		if (FMath::Abs(Dx) > 2 || FMath::Abs(Dy) > 2)
		{
			bDragMoved = true;
		}
		DragFloaty->UserDragX = DragStartUserX + Dx;
		DragFloaty->UserDragY = DragStartUserY + Dy;
		DragFloaty->RecomputeLayoutOffset();
		ConstrainWindow(DragFloaty,GetScreenLayoutSize());
		HoverElement = DragFloaty;
		return;
	}

	// Capture owns the release, but must not force rollover while the pointer is outside the mask.
	TSharedPtr<FACEUIElement> Hit = HitTestCanvas(Cx, Cy);
	if (Hit != HoverElement)
	{
		HoverElement = Hit;
		OnHoverChanged.Broadcast(HoverElement);
	}
}

void UACEUIElementManager::BringFloatyToFront(const TSharedPtr<FACEUIElement>& Element)
{
	TSharedPtr<FACEUIElement> Floaty;
	for (TSharedPtr<FACEUIElement> Cur = Element; Cur.IsValid(); Cur = Cur->Parent.Pin())
	{
		TSharedPtr<FACEUIElement> Parent = Cur->Parent.Pin();
		if (!Parent.IsValid())
		{
			continue;
		}
		// Direct children of RootGameplay_Field are the floaty / chrome windows.
		if (Parent->ElementName == TEXT("RootGameplay_Field")
			|| (Parent == SyntheticRoot && Cur->ElementName.StartsWith(TEXT("RootGameplay_"))))
		{
			Floaty = Cur;
			break;
		}
	}
	if (!Floaty.IsValid() || Floaty->ElementName == TEXT("RootGameplay_SmartBox_Field"))
	{
		return;
	}
	NextFloatyZ = FMath::Max(NextFloatyZ + 1, 1000u);
	if (NextFloatyZ >= 9000)
	{
		// Preserve the existing back-to-front order when compacting runtime depths.
		// Resetting only the next counter sends newly clicked windows behind others.
		NextFloatyZ = 1000;
		if (auto Parent = Floaty->Parent.Pin())
			for (const auto& Sibling : Parent->Children)
				if (Sibling && Sibling->ZLevel >= 1000 && Sibling->ZLevel < 9000)
					Sibling->ZLevel = NextFloatyZ++;
	}
	Floaty->ZLevel = NextFloatyZ;
	if (TSharedPtr<FACEUIElement> Parent = Floaty->Parent.Pin())
	{
		Parent->SortChildrenByZ();
		InvalidateNameLookupIndex();
	}
}

void UACEUIElementManager::NotifyMouseDown(FVector2D ViewportPos, FVector2D ViewportSize, FKey Button)
{
	// A secondary button must not replace or release a pending left-button click.
	if (Button != EKeys::LeftMouseButton) return;
	CancelPointerCapture();
	int32 Cx = 0, Cy = 0;
	if (!ViewportToCanvas(ViewportPos, ViewportSize, Cx, Cy))
	{
		return;
	}
	bDragMoved = false;
	DragFloaty.Reset();
	ResizeFloaty.Reset();

	TSharedPtr<FACEUIElement> Hit = HitTestCanvas(Cx, Cy);
	PointerCanvas = FIntPoint(Cx, Cy);
	HoverElement = Hit;
	if (Hit.IsValid() && !Hit->bGhosted)
	{
		BringFloatyToFront(Hit);

		CaptureElement = Hit;
		ActiveElement = Hit;
		if (Hit->bAcceptsFocus)
		{
			FocusElement = Hit;
		}

		if (!IsUiLocked() && Button == EKeys::LeftMouseButton && IsFloatyResizeHandle(Hit))
		{
			TSharedPtr<FACEUIElement> Floaty = FindFloatyRoot(Hit);
			if (Floaty.IsValid() && !IsFixedSizeFloaty(Floaty->ElementName))
			{
				if (Floaty->AuthoredHeight < 0)
				{
					Floaty->AuthoredHeight = Floaty->Height;
				}
				ResizeFloaty = Floaty;
				if (Floaty->AuthoredWidth<0) Floaty->AuthoredWidth=Floaty->Width;
				ResizeGrabCanvasX=Cx; ResizeStartUserW=Floaty->UserResizeW; ResizeStartUserDragX=Floaty->UserDragX;
				bResizeLeft=Hit->bResizeLeft; bResizeRight=Hit->bResizeRight;
				bResizeTop=Hit->bResizeTop; bResizeBottom=Hit->bResizeBottom;
				ResizeGrabCanvasY = Cy;
				ResizeStartUserH = Floaty->UserResizeH;
				ResizeStartUserDragY = Floaty->UserDragY;
				if (Floaty->ElementName == SmartBoxName)
				{
					ResizeStartUserW = Floaty->Width - Floaty->AuthoredWidth;
					ResizeStartUserH = Floaty->Height - Floaty->AuthoredHeight;
					ResizeStartUserDragX = Floaty->UserDragX = Floaty->GetDrawX();
					ResizeStartUserDragY = Floaty->UserDragY = Floaty->GetDrawY();
				}
			}
		}
		else if (!IsUiLocked() && Button == EKeys::LeftMouseButton && IsFloatyDragHandle(Hit))
		{
			if (TSharedPtr<FACEUIElement> Floaty = FindFloatyRoot(Hit))
			{
				DragFloaty = Floaty;
				DragGrabCanvasX = Cx;
				DragGrabCanvasY = Cy;
				DragStartUserX = Floaty->UserDragX;
				DragStartUserY = Floaty->UserDragY;
			}
		}
		// UIElement_Button::MouseDown: hot controls (notably scrollbar arrows)
		// activate immediately, then use the DAT-authored repeat delays.
		if (Hit->bHotButton && !DragFloaty && !ResizeFloaty)
		{
			bHotClicking = true;
			NextHotClickTime = FPlatformTime::Seconds() + Hit->HotClickFirstInterval;
			OnElementActivated.Broadcast(Hit);
		}
	}
	else
	{
		FocusElement.Reset();
	}
}

void UACEUIElementManager::CancelPointerCapture()
{
	if (bDragMoved) SaveFloatyLayout();
	bHotClicking = false; CaptureElement.Reset(); ActiveElement.Reset();
	DragFloaty.Reset(); ResizeFloaty.Reset(); bDragMoved = false;
}

void UACEUIElementManager::TickPointerInput(double Now)
{
	if (!bHotClicking || !CaptureElement) return;
	const auto Button = CaptureElement;
	if (!Button->bHotButton || !Button->bActivatable || Button->bGhosted)
	{
		CancelPointerCapture();
		return;
	}
	// Re-hit-test after layout/visibility changes; a held button behind another
	// window or outside its mask must not continue scrolling.
	if (!HoverElement || HitTestCanvas(PointerCanvas.X, PointerCanvas.Y) != Button)
	{
		NextHotClickTime = FMath::Max(NextHotClickTime, Now);
		return;
	}
	if (Now >= NextHotClickTime)
	{
		// At most one activation per frame, including after a loading hitch.
		NextHotClickTime += Button->HotClickInterval;
		OnElementActivated.Broadcast(Button);
	}
}

void UACEUIElementManager::NotifyMouseUp(FVector2D ViewportPos, FVector2D ViewportSize, FKey Button)
{
	if (Button != EKeys::LeftMouseButton) return;
	TSharedPtr<FACEUIElement> Released;
	int32 Cx = 0, Cy = 0;
	if (ViewportToCanvas(ViewportPos, ViewportSize, Cx, Cy))
	{
		Released = HitTestCanvas(Cx, Cy);
	}
	if (Released != HoverElement)
	{
		HoverElement = Released;
		OnHoverChanged.Broadcast(HoverElement);
	}

	TSharedPtr<FACEUIElement> Activated = ActiveElement;
	const bool bClick = Activated && CaptureElement == Activated && Released == Activated
		&& !bDragMoved && !bHotClicking && Activated->bActivatable && !Activated->bGhosted;
	// Clear before callbacks, which may change screens or start a new capture.
	CancelPointerCapture();
	if (bClick) OnElementActivated.Broadcast(Activated);
}

bool UACEUIElementManager::IsCanvasOverUI(int32 CanvasX, int32 CanvasY) const
{
	if (bDesktopWorldView && !GetWorldViewRect(GetScreenLayoutSize()).Contains(FIntPoint(CanvasX, CanvasY)))
		return true;
	if (HitTestCanvas(CanvasX, CanvasY).IsValid())
	{
		return true;
	}
	if (!SyntheticRoot.IsValid())
	{
		return false;
	}
	// Full floaty bounds (including empty panel body) must block world pick.
	for (const TSharedPtr<FACEUIElement>& Root : SyntheticRoot->Children)
	{
		if (!Root.IsValid() || !Root->bVisible)
		{
			continue;
		}
		for (const TSharedPtr<FACEUIElement>& Child : Root->Children)
		{
			if (!Child.IsValid() || !Child->bVisible)
			{
				continue;
			}
			if (!Child->ElementName.StartsWith(TEXT("RootGameplay_")))
			{
				continue;
			}
			if (Child->ElementName == TEXT("RootGameplay_SmartBox_Field"))
			{
				continue;
			}
			const FIntPoint O = Child->GetScreenOrigin();
			if (CanvasX >= O.X && CanvasY >= O.Y
				&& CanvasX < O.X + Child->Width && CanvasY < O.Y + Child->Height)
			{
				return true;
			}
		}
	}
	return false;
}

void UACEUIElementManager::SaveFloatyLayout() const
{
	if (!GConfig || !SyntheticRoot.IsValid())
	{
		return;
	}
	const TCHAR* Section = TEXT("ACEClient.DatHUD");
	// Bump when floaty placement semantics change (drags are relative to the anchor
	// scheme; stale offsets from an older scheme displace panels / hide tab strips).
	GConfig->SetInt(Section, TEXT("LayoutSchema"), FloatyLayoutSchema, GGameUserSettingsIni);
	GConfig->SetBool(Section, TEXT("UiLocked"), bUiLocked, GGameUserSettingsIni);
	for (const TSharedPtr<FACEUIElement>& Root : SyntheticRoot->Children)
	{
		if (!Root.IsValid())
		{
			continue;
		}
		for (const TSharedPtr<FACEUIElement>& Child : Root->Children)
		{
			if (!Child.IsValid() || !IsSavedLayoutWindow(Child->ElementName))
			{
				continue;
			}
			const FString Key = Child->ElementName;
			if (Key == SmartBoxName && !bDesktopWorldView) continue;
			GConfig->SetInt(Section, *(Key + TEXT("_DragX")), Child->UserDragX, GGameUserSettingsIni);
			GConfig->SetInt(Section, *(Key + TEXT("_DragY")), Child->GetPersistentDragY(), GGameUserSettingsIni);
			// Fixed-size indicators must not persist a leftover resize height.
			const int32 ResizeH = IsFixedSizeFloaty(Key) ? 0 : Child->GetPersistentResizeH();
			GConfig->SetInt(Section, *(Key + TEXT("_ResizeH")), ResizeH, GGameUserSettingsIni);
			GConfig->SetInt(Section, *(Key + TEXT("_ResizeW")), Child->UserResizeW, GGameUserSettingsIni);
		}
	}
	GConfig->Flush(false, GGameUserSettingsIni);
}

void UACEUIElementManager::LoadFloatyLayout()
{
	if (!GConfig || !SyntheticRoot.IsValid())
	{
		return;
	}
	const TCHAR* Section = TEXT("ACEClient.DatHUD");
	bool bLocked = bUiLocked;
	if (GConfig->GetBool(Section, TEXT("UiLocked"), bLocked, GGameUserSettingsIni))
	{
		// Loading must not save the defaults over the persisted geometry first.
		bUiLocked = bLocked;
		SyncLockedChromeVisibility();
	}
	// Saved drags from an older anchor scheme compose against the wrong base position —
	// discard them (fresh values are written on the next SaveFloatyLayout).
	int32 SavedSchema = 0;
	GConfig->GetInt(Section, TEXT("LayoutSchema"), SavedSchema, GGameUserSettingsIni);
	if (SavedSchema != FloatyLayoutSchema)
	{
		SaveFloatyLayout();
		return;
	}
	for (const TSharedPtr<FACEUIElement>& Root : SyntheticRoot->Children)
	{
		if (!Root.IsValid())
		{
			continue;
		}
		for (const TSharedPtr<FACEUIElement>& Child : Root->Children)
		{
			if (!Child.IsValid() || !IsSavedLayoutWindow(Child->ElementName))
			{
				continue;
			}
			const FString Key = Child->ElementName;
			int32 DragX = 0, DragY = 0, ResizeH = 0;
			GConfig->GetInt(Section, *(Key + TEXT("_DragX")), DragX, GGameUserSettingsIni);
			GConfig->GetInt(Section, *(Key + TEXT("_DragY")), DragY, GGameUserSettingsIni);
			if (!IsFixedSizeFloaty(Key))
			{
				GConfig->GetInt(Section, *(Key + TEXT("_ResizeH")), ResizeH, GGameUserSettingsIni);
			}
			Child->UserDragX = DragX;
			Child->UserDragY = DragY;
			Child->ChatPeekRestore.Reset();
			Child->UserResizeH = ResizeH;
			Child->UserResizeW = 0;
			GConfig->GetInt(Section, *(Key + TEXT("_ResizeW")), Child->UserResizeW, GGameUserSettingsIni);
			if (Child->UserResizeW != 0 && Child->AuthoredWidth < 0) Child->AuthoredWidth = Child->Width;
			Child->RecomputeLayoutOffset();
			if (ResizeH != 0 || Child->UserResizeW != 0 || Child->AuthoredHeight >= 0)
			{
				ApplyFloatyResizeLayout(Child);
			}
		}
	}
}

FIntPoint UACEUIElementManager::GetScreenLayoutSize() const
{
	for (const auto& Root : Roots)
		if (Root && Root->ElementName == TEXT("RootGameplay_Field")) return FIntPoint(Root->Width, Root->Height);
	return FIntPoint::ZeroValue;
}

FString UACEUIElementManager::ExportScreenLayout() const
{
	FString Text = TEXT("# AC:Unreal / AC:VR UI geometry in logical canvas pixels.\n");
	for (const auto& Window : ACERetailUILayout::Windows)
		if (const auto Node = FindElementByName(Window.Element))
		{
			if (Node->ElementName == SmartBoxName && !bDesktopWorldView)
			{
				const FIntPoint Size = GetScreenLayoutSize();
				Text += FString::Printf(TEXT("<SBOX> X:0 Y: 0 W: %d H: %d\n"), Size.X, Size.Y);
				continue;
			}
			const int32 Y = Node->GetDrawY() + Node->GetPersistentDragY() - Node->UserDragY;
			const int32 H = Node->ChatPeekRestore.IsSet() ? Node->AuthoredHeight + Node->GetPersistentResizeH() : Node->Height;
			Text += FString::Printf(TEXT("<%s> X:%d Y: %d W: %d H: %d\n"), Window.Tag,
				Node->GetDrawX(), Y, Node->Width, H);
		}
	return Text;
}

bool UACEUIElementManager::ImportScreenLayout(const FString& Text, FString& Error)
{
	TArray<ACERetailUILayout::FRect> Rects;
	if (!ACERetailUILayout::Parse(Text, Rects, Error)) return false;
	const FIntPoint Size = GetScreenLayoutSize();
	if (Size.X <= 0 || Size.Y <= 0) { Error = TEXT("UI layouts can only be loaded while playing a character."); return false; }
	CancelPointerCapture();
	const auto View = WorldViewElement.Pin();
	const FIntPoint DesktopSize = View && View->AuthoredWidth > 0 && View->AuthoredHeight > 0
		? FIntPoint(View->AuthoredWidth, View->AuthoredHeight) : Size;
	ApplyEdgeAnchoredLayout(DesktopSize.X, DesktopSize.Y);
    const bool Constrain=ACERuntimeOptions::Get(TEXT("ConstrainUIWindows"))>.5f;
	for (const auto& Rect : Rects)
	{
		if (Rect.Tag == TEXT("SBOX") && !bDesktopWorldView) continue;
		for (const auto& Window : ACERetailUILayout::Windows)
		{
			if (Rect.Tag != Window.Tag) continue;
			const auto Node = FindElementByName(Window.Element);
			if (!Node) break;
			if (Node->ElementName == SmartBoxName)
			{
				Node->UserDragX = FMath::Clamp(Rect.X, 0, DesktopSize.X);
				Node->UserDragY = FMath::Clamp(Rect.Y, 0, DesktopSize.Y);
				Node->UserResizeW = FMath::Min(Rect.W, DesktopSize.X) - DesktopSize.X;
				Node->UserResizeH = FMath::Min(Rect.H, DesktopSize.Y) - DesktopSize.Y;
				ApplyFloatyResizeLayout(Node);
				break;
			}
			Node->ChatPeekRestore.Reset();
			const int32 W = FMath::Clamp(Rect.W, Node->MinWidth, FMath::Max(Node->MinWidth, Constrain?FMath::Min(Node->MaxWidth, Size.X):Node->MaxWidth));
			const int32 H = IsFixedSizeFloaty(Node->ElementName) ? Node->Height
				: FMath::Clamp(Rect.H, Node->MinHeight, FMath::Max(Node->MinHeight, Constrain?FMath::Min(Node->MaxHeight, Size.Y):Node->MaxHeight));
			if (Node->AuthoredWidth < 0) Node->AuthoredWidth = Node->LayoutAuthoredW >= 0 ? Node->LayoutAuthoredW : Node->Width;
			if (Node->AuthoredHeight < 0) Node->AuthoredHeight = Node->LayoutAuthoredH >= 0 ? Node->LayoutAuthoredH : Node->Height;
			Node->UserResizeW = W - Node->AuthoredWidth;
			Node->UserResizeH = H - Node->AuthoredHeight;
			ApplyFloatyResizeLayout(Node);
			// Clamp hidden windows too, so opening one later cannot strand it offscreen.
			const int32 X = Constrain?FMath::Clamp(Rect.X, 0, FMath::Max(0, Size.X - Node->Width)):Rect.X;
			const int32 Y = Constrain?FMath::Clamp(Rect.Y, 0, FMath::Max(0, Size.Y - Node->Height)):Rect.Y;
			Node->UserDragX += X - Node->GetDrawX();
			Node->UserDragY += Y - Node->GetDrawY();
			Node->RecomputeLayoutOffset();
			break;
		}
	}
	SaveFloatyLayout();
	return true;
}

void UACEUIElementManager::RegisterElementFactory(uint32 Type, FElementFactory Factory)
{
	Factories.Add(Type, MoveTemp(Factory));
}

TSharedPtr<FACEUIElement> UACEUIElementManager::CreateElementByType(
	uint32 Type, uint32 ElementId, const FString& DebugName)
{
	if (const FElementFactory* Found = Factories.Find(Type))
	{
		TSharedPtr<FACEUIElement> El = (*Found)(ElementId, Type);
		if (El.IsValid() && !DebugName.IsEmpty())
		{
			El->DebugName = DebugName;
		}
		return El;
	}
	if (const FElementFactory* Field = Factories.Find(ACEUI::ElementType::Field))
	{
		TSharedPtr<FACEUIElement> El = (*Field)(ElementId, Type);
		if (El.IsValid())
		{
			El->Type = Type;
			El->DebugName = DebugName.IsEmpty()
				? FString::Printf(TEXT("Unregistered_0x%08X"), Type)
				: DebugName;
		}
		return El;
	}
	return nullptr;
}
