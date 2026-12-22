#include "Mods/ACEDecalSurface.h"
#if PLATFORM_WINDOWS
#include "Widgets/Text/SRichTextBlock.h"
#include "Mods/ACEPluginStyle.h"
#include "Mods/ACEDecalSkin.h"
#include "Mods/ACEDecalBar.h"
#include "Dat/ACEDatTextureResolver.h"
#include "Engine/Texture2D.h"
#include "Misc/Base64.h"
#include "Misc/Compression.h"
#include "Brushes/SlateColorBrush.h"
#include "Misc/Paths.h"
#include "HAL/PlatformMisc.h"
#include "Fonts/CompositeFont.h"
#include "Serialization/JsonSerializer.h"
#include "Rendering/DrawElementTypes.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/Input/SCheckBox.h"
#include "Widgets/Input/SComboBox.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Widgets/Input/SSlider.h"
#include "Widgets/Layout/SConstraintCanvas.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Layout/SScrollBar.h"
#include "Widgets/Layout/SScaleBox.h"
#include "Widgets/Layout/SWidgetSwitcher.h"
#include "Widgets/Views/SListView.h"

bool FACEDecalSurface::Apply(const FString& Encoded)
{
    FString Json;
    TSharedPtr<FJsonObject> Next;
    int32 W=0,H=0;
    if(!FBase64::Decode(Encoded,Json)||!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json),Next)||!Next||
        !Next->TryGetNumberField(TEXT("w"),W)||!Next->TryGetNumberField(TEXT("h"),H)||W<=0||H<=0||W>8192||H>8192||
        !Next->TryGetStringField(TEXT("title"),Title))return false;
    int32 NextPriority=0;
    Next->TryGetNumberField(TEXT("priority"),NextPriority);
    if(View>=0)
    {
        const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
        if(!Next->TryGetArrayField(TEXT("controls"),Rows)||Rows->Num()>2048)return false;
        int32 InitialW=W,InitialH=H;
        Next->TryGetNumberField(TEXT("defaultW"),InitialW);
        Next->TryGetNumberField(TEXT("defaultH"),InitialH);
        Next->TryGetNumberField(TEXT("minW"),MinimumSize.X);
        Next->TryGetNumberField(TEXT("minH"),MinimumSize.Y);
        Next->TryGetNumberField(TEXT("resizeW"),ResizeInput.X);
        Next->TryGetNumberField(TEXT("resizeH"),ResizeInput.Y);
        InitialSize=FVector2D(FMath::Clamp(InitialW,1,8192),FMath::Clamp(InitialH,1,8192));
        bool CanResize=true;
        Next->TryGetBoolField(TEXT("resizable"),CanResize);
        if(CanResize!=Resizable){Resizable=CanResize;++SkinRevision;}
        bool ShowClose=true,ShowAlpha=false,ShowGhost=true;
        Next->TryGetBoolField(TEXT("canMinimize"),ShowClose);
        Next->TryGetBoolField(TEXT("canAlpha"),ShowAlpha);
        Next->TryGetBoolField(TEXT("canGhost"),ShowGhost);
        if(CanMinimize!=ShowClose||CanAlpha!=ShowAlpha||CanGhost!=ShowGhost)
        {
            CanMinimize=ShowClose;CanAlpha=ShowAlpha;CanGhost=ShowGhost;
            ++SkinRevision;
        }
        FString Icon;
        Next->TryGetStringField(TEXT("icon"),Icon);
        bool ShowIcon=true;Next->TryGetBoolField(TEXT("showIcon"),ShowIcon);if(!ShowIcon)Icon.Empty();
        bool NextGhost=false;Next->TryGetBoolField(TEXT("ghosted"),NextGhost);
        if(Ghosted!=NextGhost){Ghosted=NextGhost;++GhostRevision;}
        Next->TryGetBoolField(TEXT("clickThrough"),ClickThrough);
        int32 Alpha=255;
        Next->TryGetNumberField(TEXT("alpha"),Alpha);
        Opacity=FMath::Clamp(Alpha,40,255)/255.f;
        const TArray<TSharedPtr<FJsonValue>>* Buttons=nullptr;
        FString ButtonState;
        if(Next->TryGetArrayField(TEXT("buttons"),Buttons)&&Buttons->Num()<=16)
            FJsonSerializer::Serialize(*Buttons,TJsonWriterFactory<TCHAR,TCondensedJsonPrintPolicy<TCHAR>>::Create(&ButtonState));
        if(ButtonsWire!=ButtonState){ButtonsWire=MoveTemp(ButtonState);++SkinRevision;}
        if(Icon!=TitleIcon){TitleIcon=MoveTemp(Icon);++SkinRevision;}
        FString Wire;
        const bool HasSkin=Next->TryGetStringField(TEXT("skin"),Wire);
        if(!Skin||(HasSkin&&Wire!=SkinWire)){Skin=MakeShared<FACEDecalSkin>(Wire);SkinWire=MoveTemp(Wire);++SkinRevision;}
    }
    else
    {
        int32 X=0,Y=0;
        if(!Next->TryGetNumberField(TEXT("x"),X)||!Next->TryGetNumberField(TEXT("y"),Y))return false;
        Next->TryGetBoolField(TEXT("clickThrough"),ClickThrough);
        Position=FVector2D(X,Y);
    }
    Priority=NextPriority;
    Data=Next; Size=FVector2D(W,H);
    OnFrame.Broadcast();
    return true;
}

namespace ACEDecalSurface
{
using FRow=TSharedPtr<FJsonObject>;
static int32 Num(const FRow& R,const TCHAR* Key){int32 N=0;R->TryGetNumberField(Key,N);return N;}
static FString Str(const FRow& R,const TCHAR* Key){FString S;R->TryGetStringField(Key,S);return S;}
// VVS Float theme. Plugin XML and runtime overrides arrive in each row.
static const FLinearColor ControlFill=FLinearColor::FromSRGBColor(FColor(0,0,0,220));
static const FLinearColor PanelFill=FLinearColor::FromSRGBColor(FColor(0,0,0,180));
static FLinearColor Color(const FRow& R,const TCHAR* Key,FLinearColor Default)
{
    int32 Argb;
    if(!R||!R->TryGetNumberField(Key,Argb))return Default;
    const uint32 C=static_cast<uint32>(Argb);
    return FLinearColor::FromSRGBColor(FColor(uint8(C>>16),uint8(C>>8),uint8(C),uint8(C>>24)));
}
static FSlateFontInfo Font(const FRow& R,int32 DefaultSize=8)
{
    bool Bold=false,Italic=false;
    FString Name;
    int32 Size=DefaultSize;
    if(R)
    {
        R->TryGetStringField(TEXT("font"),Name);
        R->TryGetBoolField(TEXT("bold"),Bold);R->TryGetBoolField(TEXT("italic"),Italic);
        int32 Points;
        if(R->TryGetNumberField(TEXT("points"),Points))Size=FMath::Clamp(Points,1,96);
    }
    // Only resolve known system fonts. A plugin's face name is never a path.
    const bool Serif=Name.IsEmpty()||Name.Equals(TEXT("Times New Roman"),ESearchCase::IgnoreCase);
    if(Serif||Name.Equals(TEXT("Arial"),ESearchCase::IgnoreCase))
    {
        static const FString Directory=FPlatformMisc::GetEnvironmentVariable(TEXT("WINDIR"))/TEXT("Fonts");
        const TCHAR* Variant=Serif?(Bold?(Italic?TEXT("timesbi.ttf"):TEXT("timesbd.ttf")):(Italic?TEXT("timesi.ttf"):TEXT("times.ttf")))
            :(Bold?(Italic?TEXT("arialbi.ttf"):TEXT("arialbd.ttf")):(Italic?TEXT("ariali.ttf"):TEXT("arial.ttf")));
        const FString File=Directory/Variant;
        static TMap<FString,TSharedPtr<const FCompositeFont>> Fonts;
        if(!Fonts.Contains(File))
        {
            auto& Cached=Fonts.Add(File);
            if(FPaths::FileExists(File))
                Cached=MakeShared<FCompositeFont>(NAME_None,File,EFontHinting::Default,EFontLoadingPolicy::LazyLoad);
        }
        if(const auto& Cached=Fonts.FindChecked(File))return FSlateFontInfo(Cached,Size);
    }
    return FCoreStyle::GetDefaultFontStyle(Bold?(Italic?"BoldItalic":"Bold"):(Italic?"Italic":"Regular"),Size);
}
static FRow ThemeFont(const FACEDecalSkin& Skin,const FString& Face,const FString& Size,int Default)
{
    auto Row=MakeShared<FJsonObject>();
    Row->SetStringField(TEXT("font"),Skin.Text(Face,TEXT("Times New Roman")));
    Row->SetNumberField(TEXT("points"),Skin.Number(Size,Default));
    return Row;
}
FSlateFontInfo TitleFont(const FACEDecalSkin& Skin){return Font(ThemeFont(Skin,TEXT("TitleFontName_Selected"),TEXT("TitleFontSize_Selected"),8));}
static TSharedRef<SWidget> Label(const FString& Text,const FRow& R=nullptr,FLinearColor Ink=FLinearColor::White,int32 Size=8,TSharedPtr<STextBlock>* LiveText=nullptr)
{
    const int32 Align=R?Num(R,TEXT("align")):0;
    auto Caption=SNew(STextBlock).Font(Font(R,Size)).ColorAndOpacity(Color(R,TEXT("ink"),Ink)).Text(FText::FromString(Text));
    if(LiveText)*LiveText=Caption;
    return SNew(SBox).Clipping(EWidgetClipping::ClipToBounds)
        .HAlign((Align&2)?HAlign_Right:(Align&1)?HAlign_Center:HAlign_Left)
        .VAlign((Align&8)?VAlign_Bottom:(Align&4)?VAlign_Center:VAlign_Top)
        [Caption];
}
static const FButtonStyle& FlatButton()
{
    static const auto Style=FButtonStyle().SetNormal(FSlateColorBrush(FLinearColor::White))
        .SetHovered(FSlateColorBrush(FLinearColor::White)).SetPressed(FSlateColorBrush(FLinearColor::White))
        .SetNormalPadding(FMargin(0)).SetPressedPadding(FMargin(0));
    return Style;
}
struct FBitmap
{
    TStrongObjectPtr<UTexture2D> Texture;
    FSlateBrush Brush;
};
static TSharedPtr<FBitmap> Bitmap(int32 W,int32 H,const TArray<uint8>& Bytes)
{
    if(W<1||H<1||W>2048||H>2048||Bytes.Num()!=W*H*4)return nullptr;
    TArray<FColor> Colors;Colors.SetNumUninitialized(W*H);
    FMemory::Memcpy(Colors.GetData(),Bytes.GetData(),Bytes.Num());
    auto B=MakeShared<FBitmap>();
    B->Texture.Reset(FACEDatTextureResolver::CreateTransientRgbaUi(W,H,Colors));
    if(!B->Texture.IsValid())return nullptr;
    B->Brush.SetResourceObject(B->Texture.Get()); B->Brush.ImageSize=FVector2D(W,H);
    return B;
}

// Paint only the visible part of sparse HUD artwork. Desired size, input and
// drag coordinates still use the original plugin surface.
class SHudImage : public SImage
{
public:
    void SetPixels(const FSlateBrush& Brush,const TArray<uint8>& Bytes,int32 W,int32 H)
    {
        FIntRect Bounds(W,H,0,0);
        for(int32 Y=0;Y<H;++Y)
        {
            const uint8* Row=Bytes.GetData()+Y*W*4;
            int32 Left=0,Right=W;
            while(Left<Right && Row[Left*4+3]==0)++Left;
            if(Left==Right)continue;
            while(Row[(Right-1)*4+3]==0)--Right;
            Bounds.Min=Bounds.Min.ComponentMin(FIntPoint(Left,Y));
            Bounds.Max=Bounds.Max.ComponentMax(FIntPoint(Right,Y+1));
        }
        Empty=Bounds.Min.X>=Bounds.Max.X;
        Crop=false;
        if(!Empty)
        {
            // Preserve the bilinear filtering footprint at every visible edge.
            Bounds.Min=(Bounds.Min-FIntPoint(1,1)).ComponentMax(FIntPoint::ZeroValue);
            Bounds.Max=(Bounds.Max+FIntPoint(1,1)).ComponentMin(FIntPoint(W,H));
            Crop=Bounds.Area()<W*H/2;
            if(Crop)
            {
                const FVector2f Size(W,H);
                CroppedBrush=Brush;
                UV=FBox2f(FVector2f(Bounds.Min)/Size,FVector2f(Bounds.Max)/Size);
                CroppedBrush.SetUVRegion(UV);
            }
        }
        SetImage(&Brush);
        Invalidate(EInvalidateWidgetReason::Paint);
    }
    int32 OnPaint(const FPaintArgs& Args,const FGeometry& G,const FSlateRect& Clip,FSlateWindowElementList& Out,
        int32 Layer,const FWidgetStyle& Style,bool Enabled) const override
    {
        if(Empty)return Layer;
        if(Crop)
        {
            const FVector2f Size(G.GetLocalSize());
            const FVector2f Min=Size*UV.Min,Max=Size*UV.Max;
            // For fractional scaling, keep Slate's original vertex snapping and texel centers.
            auto OnPixel=[&](FVector2f P){
                const FVector2D At=G.LocalToAbsolute(P);
                return FMath::IsNearlyEqual(At.X,FMath::RoundToDouble(At.X),1.e-4)
                    && FMath::IsNearlyEqual(At.Y,FMath::RoundToDouble(At.Y),1.e-4);
            };
            if(OnPixel(FVector2f::ZeroVector)&&OnPixel(Size)&&OnPixel(Min)&&OnPixel(Max))
            {
                const auto Effect=ShouldBeEnabled(Enabled)?ESlateDrawEffect::None:ESlateDrawEffect::DisabledEffect;
                FSlateDrawElement::MakeBox(Out,Layer,G.ToPaintGeometry(Max-Min,FSlateLayoutTransform(Min)),
                    &CroppedBrush,Effect,Style.GetColorAndOpacityTint()*GetColorAndOpacityAttribute().Get().GetColor(Style)*CroppedBrush.GetTint(Style));
                return Layer;
            }
        }
        return SImage::OnPaint(Args,G,Clip,Out,Layer,Style,Enabled);
    }
private:
    bool Empty=true,Crop=false;
    FSlateBrush CroppedBrush;
    FBox2f UV{ForceInit};
};

// Bitmap HUDs and drawn VVS controls keep their brush while the plugin repaints.
struct FDynamicBitmap
{
    TSharedPtr<FBitmap> Pixels;
    FString Last;
    void Update(SHudImage& Image,const FRow& Row,int32 Limit)
    {
        const int32 W=Num(Row,TEXT("bw")),H=Num(Row,TEXT("bh"));
        if(W<1||H<1||W>Limit||H>Limit)return;
        FString Next=Str(Row,TEXT("pixels"));
        const bool SameSize=Pixels&&Pixels->Brush.ImageSize==FVector2D(W,H);
        if(SameSize&&Next==Last)return;
        TArray<uint8> Packed,Bytes;
        if(!FBase64::Decode(Next,Packed)||Packed.IsEmpty())return;
        Bytes.SetNumUninitialized(W*H*4);
        if(!FCompression::UncompressMemory(NAME_Gzip,Bytes.GetData(),Bytes.Num(),Packed.GetData(),Packed.Num()))return;
        if(SameSize&&Pixels->Texture->GetResource())
        {
            // Keep the upload alive across both the render and RHI threads.
            struct FUpload {FUpdateTextureRegion2D Region;TArray<uint8> Bytes;};
            auto Upload=MakeShared<FUpload,ESPMode::ThreadSafe>();
            Upload->Region=FUpdateTextureRegion2D(0,0,0,0,W,H);
            Image.SetPixels(Pixels->Brush,Bytes,W,H);
            Upload->Bytes=MoveTemp(Bytes);
            Pixels->Texture->UpdateTextureRegions(0,1,&Upload->Region,W*4,4,Upload->Bytes.GetData(),
                [Upload](uint8*,const FUpdateTextureRegion2D*){});
        }
        else
        {
            auto New=Bitmap(W,H,Bytes);
            if(!New)return;
            Image.SetPixels(New->Brush,Bytes,W,H);
            Pixels=MoveTemp(New);
        }
        Last=MoveTemp(Next);
    }
};
TSharedPtr<SWidget> Artwork(const TSharedRef<FACEPluginStyle>& Style,const FString& Art)
{
    uint32 Did=0;
    if(LexTryParseString(Did,*Art)&&Did)
    {
        if(Did<=0xffff)Did|=0x06000000;
        if((Did>>24)==6)if(auto* Brush=Style->Image(Did);Brush&&Brush->GetResourceObject())
            return SNew(SImage).Image_Lambda([Style,Brush]{return Brush;});
    }
    if(Art.StartsWith(TEXT("@")))
    {
        int32 W=32,H=32,Start=1,Colon;
        if(Art.FindChar(':',Colon))
        {
            FString Width,Height;
            if(!Art.Mid(1,Colon-1).Split(TEXT("x"),&Width,&Height)||!LexTryParseString(W,*Width)||!LexTryParseString(H,*Height)||
                W<1||W>128||H<1||H>128)return nullptr;
            Start=Colon+1;
        }
        if(Art.Len()-Start!=int32(FBase64::GetEncodedDataSize(W*H*4)))return nullptr;
        TArray<uint8> Bytes;
        if(FBase64::Decode(Art.Mid(Start),Bytes))if(auto B=Bitmap(W,H,Bytes))
            return SNew(SImage).Image_Lambda([B]{return &B->Brush;});
    }
    return nullptr;
}
static TSharedPtr<SWidget> CheckMark(const TSharedRef<FACEPluginStyle>& Style,const TSharedRef<FACEDecalSkin>& Skin,bool Checked)
{
    const FString Key=Checked?TEXT("CheckBoxChecked"):TEXT("CheckBoxUnchecked");
    TSharedPtr<SWidget> Art=Skin->HasFill(Key)?TSharedPtr<SWidget>(Skin->Fill(Key,Style)):Artwork(Style,Checked?TEXT("100683031"):TEXT("100683029"));
    if(!Art)return nullptr;
    return SNew(SBox).WidthOverride(13).HeightOverride(13)[Art.ToSharedRef()];
}
TSharedRef<SWidget> WindowButtons(const FACEDecalSurface& Surface,FInput Input,const TSharedRef<FACEPluginStyle>& Style)
{
    auto Strip=SNew(SHorizontalBox);
    const TArray<TSharedPtr<FJsonValue>>* Buttons=nullptr;
    if(!Surface.Data||!Surface.Data->TryGetArrayField(TEXT("buttons"),Buttons)||Buttons->Num()>16)return Strip;
    for(const auto& Value:*Buttons)
    {
        const auto Row=Value->AsObject();if(!Row)continue;
        const int32 Id=Num(Row,TEXT("id")),Size=Surface.Skin->Number(TEXT("ButtonSize"),14);
        auto Layers=SNew(SOverlay);
        auto Button=SNew(SButton).ButtonStyle(FCoreStyle::Get(),"NoBorder").ContentPadding(0)
            .IsEnabled(Row->GetBoolField(TEXT("enabled"))).ToolTipText(FText::FromString(Str(Row,TEXT("tip"))))
            .OnClicked_Lambda([Input,Id]{Input(Id,TEXT("click"));return FReply::Handled();})[Layers];
        for(bool Down:{false,true})if(auto Art=Artwork(Style,Str(Row,Down?TEXT("pressed"):TEXT("art"))))
        {
            Art->SetVisibility(TAttribute<EVisibility>::CreateLambda([Weak=TWeakPtr<SButton>(Button),Down]{auto B=Weak.Pin();return B&&B->IsPressed()==Down?EVisibility::HitTestInvisible:EVisibility::Collapsed;}));
            Layers->AddSlot()[SNew(SScaleBox).Stretch(EStretch::ScaleToFit)[Art.ToSharedRef()]];
        }
        Strip->AddSlot().AutoWidth().VAlign(VAlign_Center)[SNew(SBox).WidthOverride(Size).HeightOverride(Size)[Button]];
    }
    return Strip;
}
static TSharedRef<SWidget> Face(const TSharedRef<FACEPluginStyle>& Style,const TSharedRef<FACEDecalSkin>& Skin,const FRow& R)
{
    bool Checked;
    if(R->TryGetBoolField(TEXT("on"),Checked))
        if(auto Mark=CheckMark(Style,Skin,Checked))return Mark.ToSharedRef();
    if(auto Icon=Artwork(Style,Str(R,TEXT("art"))))
        return SNew(SScaleBox).Stretch(EStretch::ScaleToFit).HAlign(HAlign_Center).VAlign(VAlign_Center)[Icon.ToSharedRef()];
    const FString Caption=Str(R,TEXT("text"));
    return Label(Caption,R);
}

class SVvsSlider : public SCompoundWidget
{
public:
    SLATE_BEGIN_ARGS(SVvsSlider){} SLATE_END_ARGS()
    void Construct(const FArguments&, const FRow& Row, TSharedRef<FACEPluginStyle> Art,
        TSharedRef<FACEDecalSkin> Skin, TFunction<void(int32)> Changed)
    {
        const int32 W=Num(Row,TEXT("w")), H=Num(Row,TEXT("h"));
        const int32 NubW=Skin->Number(TEXT("SliderNubWidth"),7), NubH=Skin->Number(TEXT("SliderNubHeight"),12);
        const int32 Min=Num(Row,TEXT("min")), Max=FMath::Max(Min,Num(Row,TEXT("max")));
        Position=FMath::Clamp(Num(Row,TEXT("value")),Min,Max);
        if(H<NubH||W<NubW)return;

        const auto White=FCoreStyle::Get().GetBrush("WhiteBrush");
        auto Nub=Skin->Fill(TEXT("SliderNub"),Art,FLinearColor::White);
        if(Skin->HasFill(TEXT("SliderNub_MouseOver")))
        {
            Nub=SNew(SWidgetSwitcher).WidgetIndex_Lambda([this]{return IsHovered()?1:0;})
                +SWidgetSwitcher::Slot()[Nub]+SWidgetSwitcher::Slot()[Skin->Fill(TEXT("SliderNub_MouseOver"),Art)];
        }
        const int32 BarY=(H-3)/2;
        auto Canvas=SNew(SConstraintCanvas)
            +SConstraintCanvas::Slot().Alignment(FVector2D::ZeroVector).Offset(FMargin(0,BarY,W,3))
            [SNew(SImage).Image(White).ColorAndOpacity(Skin->Ink(TEXT("SliderBarOuter"),FLinearColor::Black))]
            +SConstraintCanvas::Slot().Alignment(FVector2D::ZeroVector).Offset(FMargin(0,BarY+1,W,1))
            [SNew(SImage).Image(White).ColorAndOpacity(Skin->Ink(TEXT("SliderBarInner"),FLinearColor::White))]
            +SConstraintCanvas::Slot().Alignment(FVector2D::ZeroVector).Offset_Lambda([this,W,H,NubW,NubH,Min,Max]{
                const int32 X=Max>Min?int32((int64(Position)-Min)*(W-NubW)/(int64(Max)-Min)):0;
                return FMargin(X,(H-NubH)/2,NubW,NubH);
            })[Nub];
        // Slate handles pointer capture, touch and keyboard input. Align its hit geometry with the VVS nub.
        InputStyle=FCoreStyle::Get().GetWidgetStyle<FSliderStyle>("Slider");
        InputStyle.NormalThumbImage.ImageSize=InputStyle.HoveredThumbImage.ImageSize=InputStyle.DisabledThumbImage.ImageSize=FVector2f(NubW,NubH);
        ChildSlot[SNew(SOverlay)+SOverlay::Slot()[Canvas]+SOverlay::Slot()[
            SAssignNew(Input,SSlider).RenderOpacity(0.f).Style(&InputStyle).IndentHandle(false)
            .MinValue(Min).MaxValue(Max).StepSize(1.f).Value_Lambda([this]{return float(Position);})
            .OnValueChanged_Lambda([this,Changed=MoveTemp(Changed),Min,Max](float Value){
                const int32 Next=FMath::Clamp(FMath::RoundToInt(Value),Min,Max);
                if(Next!=Position){Position=Next;Changed(Next);}
            })]];
    }
    void ApplyPosition(int32 Value){if(!Input||!Input->HasMouseCapture())Position=Value;}
private:
    int32 Position=0;
    FSliderStyle InputStyle;
    TSharedPtr<SSlider> Input;
};

class SCells : public SCompoundWidget
{
public:
    double ScrollOffset() const{return List->GetScrollOffset();}
    void RestoreScrollOffset(double Offset){List->SetScrollOffset(Offset);}
    SLATE_BEGIN_ARGS(SCells){} SLATE_END_ARGS()
    void Construct(const FArguments&,TSharedRef<FACEPluginStyle> Style,TSharedRef<FACEDecalSkin> Skin,FRow R,TFunction<void(int32,int32)> Click)
    {
        const auto& Data=R->GetArrayField(TEXT("rows"));
        for(int32 I=0;I<Data.Num();++I)Items.Add(MakeShared<int32>(I));
        static const auto ListStyle=FTableViewStyle().SetBackgroundBrush(FSlateNoResource());
        static const auto RowStyle=FTableRowStyle(FCoreStyle::Get().GetWidgetStyle<FTableRowStyle>("TableView.Row"))
            .SetEvenRowBackgroundBrush(FSlateNoResource()).SetOddRowBackgroundBrush(FSlateNoResource());
        TSharedPtr<SWidget> Background=Artwork(Style,Str(R,TEXT("backArt")));
        if(!Background&&R->HasField(TEXT("fill")))
            Background=SNew(SImage).Image(FCoreStyle::Get().GetBrush("WhiteBrush")).ColorAndOpacity(Color(R,TEXT("fill"),FLinearColor::Transparent));
        if(!Background)Background=Skin->Fill(TEXT("ListBackground"),Style,FLinearColor::Transparent);
        const float BarWidth=FMath::Clamp(Skin->Number(TEXT("VScrollBarButtonSize"),16),1,64);
        auto Scroll=SNew(SScrollBar).AlwaysShowScrollbar(true).Thickness(FVector2D(BarWidth,BarWidth));
        auto Table=SAssignNew(List,SListView<TSharedPtr<int32>>).ExternalScrollbar(Scroll).ListViewStyle(&ListStyle).ListItemsSource(&Items).SelectionMode(ESelectionMode::Single)
            .OnGenerateRow_Lambda([Style,Skin,R,Click](TSharedPtr<int32> Index,const TSharedRef<STableViewBase>& Owner)
            {
                auto Line=SNew(SHorizontalBox);
                const auto& Widths=R->GetArrayField(TEXT("widths"));
                const auto& Cells=R->GetArrayField(TEXT("rows"))[*Index]->AsArray();
                for(int32 J=0;J<FMath::Min(Widths.Num(),Cells.Num());++J)
                {
                    const auto Cell=Cells[J]->AsObject();
                    if(!Cell)continue;
                    const bool IsCheck=Cell->HasField(TEXT("on"));
                    const float Padding=FMath::Clamp(Num(R,J==0?TEXT("inset"):TEXT("gap")),0,128);
                    Line->AddSlot().AutoWidth().Padding(Padding,0,0,0)[SNew(SBox).WidthOverride(FMath::Clamp(Widths[J]->AsNumber(),0.,8192.)).HeightOverride(R->HasField(TEXT("rowHeight"))?FMath::Clamp(Num(R,TEXT("rowHeight")),1,256):20)
                        [SNew(SButton).ContentPadding(IsCheck?0:1).ButtonStyle(FAppStyle::Get(),"NoBorder")
                            .HAlign(IsCheck?HAlign_Left:HAlign_Fill).VAlign(IsCheck?VAlign_Top:VAlign_Fill)
                            .OnClicked_Lambda([Click,I=*Index,J]{Click(I,J);return FReply::Handled();})[Face(Style,Skin,Cell)]]];
                }
                return SNew(STableRow<TSharedPtr<int32>>,Owner).Style(&RowStyle)[Line];
            });
        auto Arrow=[this,Style,Skin,BarWidth](const TCHAR* Glyph,int32 Step) {
            return SNew(SBox).HeightOverride(BarWidth)[SNew(SButton).ButtonStyle(FCoreStyle::Get(),"NoBorder")
                .ContentPadding(0).IsFocusable(false).OnClicked_Lambda([this,Step]{
                    List->SetScrollOffset(List->GetScrollOffset()+Step);return FReply::Handled();
                })[Skin->Fill(Glyph,Style)]];
        };
        const float Cap=Skin->Number(TEXT("VScrollBarBarTBHeight"),3);
        auto Thumb=SNew(SVerticalBox)
            +SVerticalBox::Slot().AutoHeight()[SNew(SBox).HeightOverride(Cap)[Skin->Fill(TEXT("VScrollBarBubbleTop"),Style)]]
            +SVerticalBox::Slot().FillHeight(1)[Skin->Fill(TEXT("VScrollBarBubbleMiddle"),Style)]
            +SVerticalBox::Slot().AutoHeight()[SNew(SBox).HeightOverride(Cap)[Skin->Fill(TEXT("VScrollBarBubbleBottom"),Style)]];
        auto Track=SNew(SVerticalBox).Visibility(EVisibility::HitTestInvisible)
            +SVerticalBox::Slot().FillHeight(TAttribute<float>::CreateLambda([Scroll]{return Scroll->DistanceFromTop();}))[SNullWidget::NullWidget]
            +SVerticalBox::Slot().FillHeight(TAttribute<float>::CreateLambda([Scroll]{return Scroll->ThumbSizeFraction();}))[Thumb]
            +SVerticalBox::Slot().FillHeight(TAttribute<float>::CreateLambda([Scroll]{return Scroll->DistanceFromBottom();}))[SNullWidget::NullWidget];
        Scroll->SetRenderOpacity(0);
        auto Bar=SNew(SVerticalBox)
            +SVerticalBox::Slot().AutoHeight()[Arrow(TEXT("VScrollBarUpArrow"),-1)]
            +SVerticalBox::Slot().FillHeight(1)[SNew(SOverlay)+SOverlay::Slot()[Skin->Fill(TEXT("VScrollBarBackground"),Style)]
                +SOverlay::Slot()[Scroll]+SOverlay::Slot()[Track]]
            +SVerticalBox::Slot().AutoHeight()[Arrow(TEXT("VScrollBarDownArrow"),1)];
        ChildSlot[SNew(SOverlay)+SOverlay::Slot()[Background.ToSharedRef()]+SOverlay::Slot()[
            SNew(SHorizontalBox)+SHorizontalBox::Slot().FillWidth(1)[Table]
                +SHorizontalBox::Slot().AutoWidth()[SNew(SBox).WidthOverride(BarWidth)[Bar]]]];
    }
private:
    TSharedPtr<SListView<TSharedPtr<int32>>> List;
    TArray<TSharedPtr<int32>> Items;
};

class SChoices : public SCompoundWidget
{
public:
    SLATE_BEGIN_ARGS(SChoices){} SLATE_END_ARGS()
    void Construct(const FArguments&,TSharedRef<FACEPluginStyle> Style,TSharedRef<FACEDecalSkin> Skin,FRow R,TFunction<void(const FString&)> Send)
    {
        const bool Classic=R->HasField(TEXT("classic"));
        TSharedPtr<FString> Selected;
        int32 I=0;
        for(const auto& V:R->GetArrayField(TEXT("items")))
        {
            auto Item=MakeShared<FString>(V->AsString()); Items.Add(Item);
            if(I++==Num(R,TEXT("index")))Selected=Item;
        }
        ComboStyle=FCoreStyle::Get().GetWidgetStyle<FComboBoxStyle>("ComboBox");
        auto ComboButton=ComboStyle.ComboButtonStyle;
        auto Button=FlatButton();
        Button.SetNormal(FSlateNoResource()).SetHovered(FSlateNoResource()).SetPressed(FSlateNoResource());
        ComboButton.SetButtonStyle(Button).SetMenuBorderBrush(FSlateColorBrush(Skin->FillColor(TEXT("ComboBackground_Unselected"),ControlFill)));
        ComboStyle.SetComboButtonStyle(ComboButton);
        // HudCombo draws the glyph in a 16px square at the control's top-right corner.
        constexpr float ArrowSize=16;
        auto Choices=SAssignNew(Combo,SComboBox<TSharedPtr<FString>>).HasDownArrow(false).ComboBoxStyle(&ComboStyle)
            .MaxListHeight(FMath::Clamp(Num(R,TEXT("menuHeight")),450,8192))
            // The game viewport hosts menus in this window and keeps the world ticking.
            // Forcing Method here bypasses its no-throttle policy.
            .OptionsSource(&Items)
            .ContentPadding(FMargin(1,0,ArrowSize,0)).InitiallySelectedItem(Selected)
            .OnGenerateWidget_Lambda([R](TSharedPtr<FString> S){return Label(*S,R);})
            .OnComboBoxOpening_Lambda([Classic,Send]{if(Classic)Send(TEXT("dropdown"));})
            .OnSelectionChanged_Lambda([this,Send](TSharedPtr<FString> S,ESelectInfo::Type)
            {
                // Slate also commits keyboard/controller choices as Direct. InitiallySelectedItem is silent.
                const int32 Index=Items.Find(S);
                if(Index!=INDEX_NONE)Send(TEXT("choice\t")+FString::FromInt(Index));
            })[Label(Selected?*Selected:FString(),R,FLinearColor::White,8,&Caption)];
        ChildSlot[SNew(SOverlay)
            +SOverlay::Slot()[Skin->Fill(TEXT("ComboBackground_Unselected"),Style,ControlFill)]
            +SOverlay::Slot()[Choices]
            +SOverlay::Slot().HAlign(HAlign_Right).VAlign(VAlign_Top)
            [SNew(SBox).WidthOverride(ArrowSize).HeightOverride(ArrowSize).Visibility(EVisibility::HitTestInvisible)
                [SNew(SWidgetSwitcher).WidgetIndex_Lambda([Choices]{return Choices->IsOpen()?1:0;})
                    +SWidgetSwitcher::Slot()[Skin->HasFill(TEXT("ComboArrowDown"))?Skin->Fill(TEXT("ComboArrowDown"),Style):Label(TEXT("v"))]
                    +SWidgetSwitcher::Slot()[Skin->HasFill(TEXT("ComboArrowUp"))?Skin->Fill(TEXT("ComboArrowUp"),Style):Label(TEXT("^"))]]]];
    }
    // A classic DropDown callback can replace the choices after the popup has opened.
    bool RefreshOpenMenu(const FRow& Row)
    {
        if(!Combo->IsOpen())return false;
        const auto& Values=Row->GetArrayField(TEXT("items"));
        Items.SetNum(Values.Num());
        for(int32 I=0;I<Values.Num();++I)
        {
            const FString Value=Values[I]->AsString();
            if(!Items[I] || *Items[I]!=Value)Items[I]=MakeShared<FString>(Value);
        }
        const int32 Index=Num(Row,TEXT("index"));
        Caption->SetText(FText::FromString(Items.IsValidIndex(Index)?*Items[Index]:FString()));
        Combo->RefreshOptions();
        return true;
    }
private:
    TSharedPtr<SComboBox<TSharedPtr<FString>>> Combo;
    TSharedPtr<STextBlock> Caption;
    FComboBoxStyle ComboStyle;
    TArray<TSharedPtr<FString>> Items;
};

class SClassicEdit : public SEditableTextBox
{
public:
    void Construct(const FArguments& Args,TFunction<void(const FString&)> InSend)
    {
        Send=MoveTemp(InSend);
        auto EditArgs=Args;
        EditArgs.OnKeyDownHandler_Lambda([this](const FGeometry&,const FKeyEvent& Key){
            if(Key.GetKey()!=EKeys::Escape)return FReply::Unhandled();
            Cancelled=true;
            SetText(Original);
            Send(TEXT("escape"));
            return FReply::Handled().ClearUserFocus();
        })
        .OnTextChanged_Lambda([this](const FText& T){
            if(!Cancelled && HasFocusedDescendants())Send(TEXT("change\t")+FBase64::Encode(T.ToString().Left(4096)));
        })
        .OnTextCommitted_Lambda([this](const FText& T,ETextCommit::Type Cause){
            if(!Cancelled)Send(FString(Cause==ETextCommit::OnEnter?TEXT("enter\t"):TEXT("edit\t"))+FBase64::Encode(T.ToString().Left(4096)));
        });
        SEditableTextBox::Construct(EditArgs);
    }
    virtual void OnFocusChanging(const FWeakWidgetPath& Old,const FWidgetPath& Next,const FFocusEvent& Event) override
    {
        SEditableTextBox::OnFocusChanging(Old,Next,Event);
        if(!Old.ContainsWidget(this) && Next.ContainsWidget(this))
        {
            Original=GetText();
            Cancelled=false;
            Send(TEXT("focus"));
        }
    }
private:
    TFunction<void(const FString&)> Send;
    FText Original;
    bool Cancelled=false;
};

// Keep capture and keyboard focus while a HudEmulator repaints its texture.
class SDrawnControl : public SCompoundWidget
{
public:
    SLATE_BEGIN_ARGS(SDrawnControl){} SLATE_END_ARGS()
    void Construct(const FArguments&,const FRow& Row,TFunction<void(const FString&)> InSend)
    {Send=MoveTemp(InSend);ChildSlot[SAssignNew(Image,SHudImage)];Update(Row);}
    void Update(const FRow& Row)
    {
        Origin=FVector2D(Num(Row,TEXT("x")),Num(Row,TEXT("y")));
        Size=FVector2D(Num(Row,TEXT("w")),Num(Row,TEXT("h")));
        BitmapFrame.Update(*Image,Row,2048);
    }
    virtual bool SupportsKeyboardFocus() const override{return true;}
    virtual FReply OnMouseButtonDown(const FGeometry& G,const FPointerEvent& E) override
    {Pointer(G,E,TEXT("down"));return FReply::Handled().CaptureMouse(SharedThis(this)).SetUserFocus(SharedThis(this));}
    virtual FReply OnMouseButtonUp(const FGeometry& G,const FPointerEvent& E) override
    {Pointer(G,E,TEXT("up"));return FReply::Handled().ReleaseMouseCapture();}
    virtual FReply OnMouseMove(const FGeometry& G,const FPointerEvent& E) override
    {Pointer(G,E,TEXT("move"));return FReply::Handled();}
    virtual FReply OnMouseWheel(const FGeometry& G,const FPointerEvent& E) override
    {Pointer(G,E,TEXT("wheel"));return FReply::Handled();}
    virtual void OnFocusLost(const FFocusEvent& E) override{Send(TEXT("blur"));SCompoundWidget::OnFocusLost(E);}
private:
    void Pointer(const FGeometry& G,const FPointerEvent& E,const TCHAR* Kind)
    {
        const FVector2D Local=G.AbsoluteToLocal(E.GetScreenSpacePosition()),Draw=G.GetLocalSize();
        if(Draw.X<=0||Draw.Y<=0)return;
        const FVector2D At=Origin+Local*Size/Draw;
        const int32 Button=E.GetEffectingButton()==EKeys::RightMouseButton||E.IsMouseButtonDown(EKeys::RightMouseButton)?2:
            E.GetEffectingButton()==EKeys::LeftMouseButton||E.IsMouseButtonDown(EKeys::LeftMouseButton)?1:0;
        Send(FString::Printf(TEXT("pointer\t%s\t%d\t%d\t%d\t%d"),Kind,FMath::RoundToInt32(At.X),FMath::RoundToInt32(At.Y),Button,FMath::RoundToInt(E.GetWheelDelta()*120)));
    }
    TFunction<void(const FString&)> Send;
    TSharedPtr<SHudImage> Image;
    FDynamicBitmap BitmapFrame;
    FVector2D Origin,Size;
};

class SSurface : public SCompoundWidget
{
public:
    SLATE_BEGIN_ARGS(SSurface){} SLATE_END_ARGS()
    void Construct(const FArguments&,TSharedRef<FACEDecalSurface> In,FInput Send,TSharedRef<FACEPluginStyle> ArtStyle)
    {
        Model=In;Input=MoveTemp(Send);Owner=ArtStyle;
        if(Model->View<0)ChildSlot[SAssignNew(Image,SHudImage).Image(nullptr)];
        else ChildSlot[SNew(SOverlay)+SOverlay::Slot()[Model->Skin->Fill(TEXT("ViewBackground"),ArtStyle,PanelFill)]+SOverlay::Slot()[SAssignNew(Canvas,SConstraintCanvas).Clipping(EWidgetClipping::ClipToBounds)]];
        Model->OnFrame.AddSP(this,&SSurface::RequestUpdate);
        SetCanTick(false);
        Update();
    }
    virtual void Tick(const FGeometry& G,double Time,float Delta) override
    {
        SCompoundWidget::Tick(G,Time,Delta);
        SetCanTick(false);
        // Slate calls OnReleased before OnClicked. A release without the latter
        // means the pointer was dragged off the button or capture was lost.
        for(int32 Id:PendingReleases)Input(Id,TEXT("cancel"));
        PendingReleases.Reset();
        Update();
    }
    virtual bool SupportsKeyboardFocus() const override{return true;}
    virtual FReply OnKeyDown(const FGeometry&,const FKeyEvent& E) override{return Key(E,true);}
    virtual FReply OnKeyUp(const FGeometry&,const FKeyEvent& E) override{return Key(E,false);}
    virtual FReply OnMouseButtonDown(const FGeometry& G,const FPointerEvent& E) override
    {return Pointer(G,E,TEXT("down"))?FReply::Handled().CaptureMouse(SharedThis(this)):FReply::Unhandled();}
    virtual FReply OnMouseButtonUp(const FGeometry& G,const FPointerEvent& E) override
    {return Pointer(G,E,TEXT("up"))?FReply::Handled().ReleaseMouseCapture():FReply::Unhandled();}
    virtual FReply OnMouseMove(const FGeometry& G,const FPointerEvent& E) override
    {return Pointer(G,E,TEXT("move"))?FReply::Handled():FReply::Unhandled();}
    virtual FReply OnMouseWheel(const FGeometry& G,const FPointerEvent& E) override
    {return Pointer(G,E,TEXT("wheel"))?FReply::Handled():FReply::Unhandled();}
    virtual void OnMouseCaptureLost(const FCaptureLostEvent& E) override
    {HudDragging=false;SCompoundWidget::OnMouseCaptureLost(E);}
private:
    TSharedPtr<FACEDecalSurface> Model;
    bool HudDragging=false;
    FVector2D HudPressScreen,HudPressClient,HudInputScale;
    FInput Input;
    TSharedPtr<FACEPluginStyle> Owner;
    void RequestUpdate(){SetCanTick(true);}
    TSharedPtr<SConstraintCanvas> Canvas;
    TSharedPtr<SHudImage> Image;
    FDynamicBitmap BitmapFrame;
    struct FControl
    {
        FString Last;
        TSharedPtr<SWidget> Widget;
        TSharedPtr<STextBlock> Caption;
        TSharedPtr<SBox> ProgressFill;
        TSharedPtr<SDrawnControl> Drawing;
        TSharedPtr<SVvsSlider> Slider;
        TSharedPtr<SCells> Cells;
        TSharedPtr<SChoices> Choices;
        TSharedPtr<SClassicEdit> Editor;
        SConstraintCanvas::FSlot* Slot=nullptr;
    };
    TMap<int32,FControl> Controls;
    TSet<int32> PendingReleases;
    FReply Key(const FKeyEvent& E,bool Down)
    {
        if(E.GetKeyCode()==0||E.GetKeyCode()>255)return FReply::Unhandled();
        int32 Code=E.GetKeyCode()|(E.IsAltDown()?0x40000:0)|(E.IsControlDown()?0x20000:0)|(E.IsShiftDown()?0x10000:0);
        Input(0,FString::Printf(TEXT("key\t%d\t%d"),Down?1:0,Code));
        return FReply::Handled();
    }
    bool Pointer(const FGeometry& G,const FPointerEvent& E,const TCHAR* Kind)
    {
        if(!Image)return false;
        const auto At=G.AbsoluteToLocal(E.GetScreenSpacePosition());
        const auto Size=G.GetLocalSize();
        if(Size.X<=0||Size.Y<=0)return false;
        int32 Flags=E.GetEffectingButton()==EKeys::RightMouseButton||E.IsMouseButtonDown(EKeys::RightMouseButton)?2:1;
        if(E.GetWheelDelta()!=0)Flags=FMath::RoundToInt(E.GetWheelDelta()*120)*65536;
        FVector2D Client=Model->Position+At*Model->Size/Size;
        if(FCString::Strcmp(Kind,TEXT("down"))==0)
        {
            HudDragging=true;HudPressScreen=E.GetScreenSpacePosition();HudPressClient=Client;
            const FVector2D Step=G.AbsoluteToLocal(HudPressScreen+FVector2D(1,1))-At;
            HudInputScale=Step*Model->Size/Size;
        }
        else if(HudDragging)
            Client=HudPressClient+(E.GetScreenSpacePosition()-HudPressScreen)*HudInputScale;
        if(FCString::Strcmp(Kind,TEXT("up"))==0)HudDragging=false;
        // The helper may have moved the HUD again before this event arrives.
        // Send client coordinates captured here, never offsets from its future region.
        Input(0,FString::Printf(TEXT("absolute-%s\t%d\t%d\t%d"),Kind,FMath::RoundToInt32(Client.X),FMath::RoundToInt32(Client.Y),Flags));
        return true;
    }
    static float ProgressWidth(const FRow& R)
    {
        const int32 Min=Num(R,TEXT("min")),Max=Num(R,TEXT("max"));
        const double Fraction=Max>Min?FMath::Clamp((double(Num(R,TEXT("value")))-Min)/(double(Max)-Min),0.,1.):0.;
        const int32 Edge=FMath::Clamp(Num(R,TEXT("edgeWidth")),0,16);
        return FMath::Max(0,Num(R,TEXT("w"))-2*Edge)*Fraction;
    }
    TSharedRef<SWidget> Control(const FRow& R,FControl& Item)
    {
        const auto Style=Owner.ToSharedRef();
        const auto Skin=Model->Skin.ToSharedRef();
        auto Send=[Fn=Input,Id=Num(R,TEXT("id"))](const FString& Event){Fn(Id,Event);};
        const FString Kind=Str(R,TEXT("kind")),Caption=Str(R,TEXT("text"));
        const FName ControlTag(*FString::Printf(TEXT("Decal.Control.%d"),Num(R,TEXT("id"))));
        if(Kind==TEXT("canvas"))return SAssignNew(Item.Drawing,SDrawnControl,R,Send);
        if(Kind==TEXT("chat"))
        {
            auto Chat=SNew(SScrollBox);
            const TArray<TSharedPtr<FJsonValue>>* Lines=nullptr;
            if(R->TryGetArrayField(TEXT("lines"),Lines))for(const auto& Line:*Lines)
            {
                auto Entry=Line->AsObject();if(!Entry)continue;
                const int32 Code=Num(Entry,TEXT("color"));
                const auto Ink=FLinearColor::FromSRGBColor(FColor(uint32(Code)));
                FString Markup;
                if(Entry->TryGetStringField(TEXT("markup"),Markup)&&!Markup.IsEmpty())
                {
                    const FTextBlockStyle RowStyle=FTextBlockStyle().SetFont(Font(R)).SetColorAndOpacity(Ink);
                    Chat->AddSlot()[SNew(SRichTextBlock).TextStyle(&RowStyle).AutoWrapText(true).Text(FText::FromString(Markup))
                        +SRichTextBlock::HyperlinkDecorator(TEXT("vvs"),FSlateHyperlinkRun::FOnClick::CreateLambda([Send](const FSlateHyperlinkRun::FMetadata& Data)
                        {if(const FString* Target=Data.Find(TEXT("href")))Send(TEXT("link\t")+*Target);}))];
                }
                else Chat->AddSlot()[SNew(STextBlock).Font(Font(R)).ColorAndOpacity(Ink).AutoWrapText(true).Text(FText::FromString(Str(Entry,TEXT("text"))))];
            }
            Chat->ScrollToEnd();return Chat;
        }
        if(Kind==TEXT("tabs"))
        {
            auto Band=SNew(SHorizontalBox);
            auto Strip=SNew(SScrollBox).Orientation(Orient_Horizontal).ScrollBarVisibility(EVisibility::Collapsed)
                +SScrollBox::Slot()[Band];
            TSharedPtr<SWidget> ActiveTab;
            const auto& Items=R->GetArrayField(TEXT("items"));
            int32 I=0;
            for(const auto& Tab:Items)
            {
                const int32 Page=I++;
                const auto TabTag=FName(*FString::Printf(TEXT("DecalTab.%d.%d"),Num(R,TEXT("id")),Page));
                const bool Selected=Page==Num(R,TEXT("index"));
                const FString Prefix=Selected?TEXT("TabViewSelected_"):TEXT("TabViewNormal_");
                const FString Suffix=Selected?TEXT("_Selected"):TEXT("_Deselected");
                auto Background=SNew(SHorizontalBox);
                Background->AddSlot().AutoWidth()[SNew(SBox).WidthOverride(Skin->Number(TEXT("TabLeftBorder_Size"),0))[Skin->Fill(Prefix+TEXT("Left"),Style)]];
                Background->AddSlot().FillWidth(1)[Skin->Fill(Prefix+TEXT("Center"),Style,PanelFill)];
                Background->AddSlot().AutoWidth()[SNew(SBox).WidthOverride(Skin->Number(TEXT("TabRightBorder_Size"),0))[Skin->Fill(Prefix+TEXT("Right"),Style)]];
                const auto TextStyle=ThemeFont(*Skin,TEXT("TabTextFontName")+Suffix,TEXT("TabTextFontSize")+Suffix,7);
                const auto Ink=Skin->Ink(TEXT("TabTextFontColor")+Suffix,FLinearColor::FromSRGBColor(Selected?FColor(218,165,32):FColor(128,128,128)));
                const float HalfPad=Skin->Number(TEXT("TabTextHPadding"),8)*.5f;
                const float MinWidth=Skin->Number(TEXT("TabLeftBorder_Size"),0)+Skin->Number(TEXT("TabRightBorder_Size"),0)+2*HalfPad;
                auto TabWidget=SNew(SBox).MinDesiredWidth(MinWidth)[SNew(SOverlay)+SOverlay::Slot()[Background]+SOverlay::Slot()[
                    SNew(SButton).Tag(TabTag).ButtonStyle(&FlatButton()).ButtonColorAndOpacity(FLinearColor::Transparent)
                    .HAlign(HAlign_Center).ContentPadding(FMargin(HalfPad,0)).OnClicked_Lambda([Send,Page]{Send(TEXT("tab\t")+FString::FromInt(Page));return FReply::Handled();})[Label(Tab->AsString(),TextStyle,Ink)]]];
                const TArray<TSharedPtr<FJsonValue>>* Widths=nullptr;
                if(R->TryGetArrayField(TEXT("textWidths"),Widths)&&Widths->IsValidIndex(Page))
                    TabWidget->SetWidthOverride(FMath::Max(MinWidth,2*HalfPad+float(FMath::Clamp((*Widths)[Page]->AsNumber(),0.,8192.))));
                Band->AddSlot().AutoWidth()[TabWidget];
                if(Selected)ActiveTab=TabWidget;
            }
            if(ActiveTab)Strip->ScrollDescendantIntoView(ActiveTab,false);
            return Strip;
        }
        if(Kind==TEXT("list"))return SAssignNew(Item.Cells,SCells,Style,Skin,R,[Send](int32 I,int32 J){Send(FString::Printf(TEXT("cell\t%d\t%d"),I,J));});
        if(Kind==TEXT("choice"))return SAssignNew(Item.Choices,SChoices,Style,Skin,R,Send);
        if(Kind==TEXT("check"))
        {
            const bool Checked=R->GetBoolField(TEXT("on"));
            if(auto Mark=CheckMark(Style,Skin,Checked))
                return SNew(SButton).Tag(ControlTag).ButtonStyle(FCoreStyle::Get(),"NoBorder").ContentPadding(0)
                    .OnClicked_Lambda([Send]{Send(TEXT("click"));return FReply::Handled();})
                    [SNew(SHorizontalBox)+SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Top)[Mark.ToSharedRef()]
                    +SHorizontalBox::Slot().FillWidth(1).Padding(4,0,0,0)[Label(Caption,R)]];
            return SNew(SCheckBox).Tag(ControlTag).IsChecked(Checked?ECheckBoxState::Checked:ECheckBoxState::Unchecked)
                .OnCheckStateChanged_Lambda([Send](ECheckBoxState){Send(TEXT("click"));})[Label(Caption,R)];
        }
        if(Kind==TEXT("edit"))
        {
            static const auto EditStyle=FEditableTextBoxStyle(FCoreStyle::Get().GetWidgetStyle<FEditableTextBoxStyle>("NormalEditableTextBox"))
                .SetBackgroundImageNormal(FSlateColorBrush(FLinearColor::Transparent))
                .SetBackgroundImageHovered(FSlateColorBrush(FLinearColor::Transparent))
                .SetBackgroundImageFocused(FSlateColorBrush(FLinearColor::Transparent));
            auto Layers=SNew(SOverlay);
            auto EditImage=Artwork(Style,Str(R,TEXT("art")));
            Layers->AddSlot()[EditImage?EditImage.ToSharedRef():Skin->Fill(TEXT("TextBoxBackground"),Style,ControlFill)];
            for(int32 Edge=0;Edge<4;++Edge)
            {
                const bool Horizontal=Edge<2;
                auto Strip=SNew(SBox)[Skin->Fill((Edge==0||Edge==2)?TEXT("ButtonHighlight"):TEXT("ButtonShadow"),Style)];
                if(Horizontal)Strip->SetHeightOverride(1);else Strip->SetWidthOverride(1);
                Layers->AddSlot().HAlign(Horizontal?HAlign_Fill:Edge==2?HAlign_Left:HAlign_Right)
                    .VAlign(!Horizontal?VAlign_Fill:Edge==0?VAlign_Top:VAlign_Bottom)[Strip];
            }
            auto Args=SEditableTextBox::FArguments().Style(&EditStyle).Padding(FMargin(2,0)).Font(Font(R,10))
                .ForegroundColor(Color(R,TEXT("ink"),FLinearColor::White)).Text(FText::FromString(Caption))
                .OnTextCommitted_Lambda([Send](const FText& T,ETextCommit::Type Cause){
                    Send(FString(Cause==ETextCommit::OnEnter?TEXT("enter\t"):TEXT("edit\t"))+FBase64::Encode(T.ToString().Left(4096)));
                });
            if(R->HasField(TEXT("classic")))
            {
                Item.Editor=SArgumentNew(Args,SClassicEdit,Send);
                Layers->AddSlot()[Item.Editor.ToSharedRef()];
            }
            else Layers->AddSlot()[SArgumentNew(Args,SEditableTextBox)];
            return Layers;
        }
        if(Kind==TEXT("progress"))
        {
            const auto* White=FCoreStyle::Get().GetBrush("WhiteBrush");
            const int32 Edge=FMath::Clamp(Num(R,TEXT("edgeWidth")),0,16);
            auto Bar=SNew(SOverlay);
            if(auto Art=Artwork(Style,Str(R,TEXT("backArt"))))Bar->AddSlot()[Art.ToSharedRef()];
            else Bar->AddSlot()[R->HasField(TEXT("fill"))?StaticCastSharedRef<SWidget>(SNew(SImage).Image(White).ColorAndOpacity(Color(R,TEXT("fill"),ControlFill))):Skin->Fill(TEXT("ProgressBarEmpty"),Style,ControlFill)];
            auto Filled=Artwork(Style,Str(R,TEXT("filledArt")));
            if(!Filled)Filled=R->HasField(TEXT("progressInk"))?StaticCastSharedRef<SWidget>(SNew(SImage).Image(White).ColorAndOpacity(Color(R,TEXT("progressInk"),FLinearColor::White))):Skin->Fill(TEXT("ProgressBarFilled"),Style,FLinearColor::White);
            Bar->AddSlot().HAlign(HAlign_Left)[SAssignNew(Item.ProgressFill,SBox).WidthOverride(ProgressWidth(R))[Filled.ToSharedRef()]];
            if(R->GetBoolField(TEXT("drawText")))Bar->AddSlot().VAlign(VAlign_Center)[Label(Caption,R,FLinearColor::White,8,&Item.Caption)];
            return SNew(SBorder).BorderImage(White).Padding(Edge).BorderBackgroundColor(Edge?Color(R,TEXT("edge"),FLinearColor::Black):FLinearColor::Transparent)[Bar];
        }
        if(Kind==TEXT("slider"))return SAssignNew(Item.Slider,SVvsSlider,R,Style,Skin,[Send](int32 V){Send(TEXT("slide\t")+FString::FromInt(V));});
        if(Kind==TEXT("button")||Kind==TEXT("picture")||Kind==TEXT("hit"))
        {
            auto Layers=SNew(SOverlay);
            // Compact XML spinner buttons can be just 12 x 8 px.
            const bool Classic=R->HasField(TEXT("classic"));
            const int32 Id=Num(R,TEXT("id"));
            const TWeakPtr<SSurface> WeakSurface=SharedThis(this);
            auto Button=SNew(SButton).Tag(ControlTag).ButtonStyle(&FlatButton())
                .ButtonColorAndOpacity((!R->HasField(TEXT("fill"))&&!R->HasField(TEXT("backArt"))&&Kind==TEXT("button")?ControlFill:FLinearColor::Transparent))
                .ContentPadding(FMargin(0)).HAlign(HAlign_Fill).VAlign(VAlign_Fill)
                .OnPressed_Lambda([Classic,WeakSurface,Id,Send]{
                    if(!Classic)return;
                    if(auto Surface=WeakSurface.Pin();Surface && Surface->PendingReleases.Remove(Id))Send(TEXT("cancel"));
                    Send(TEXT("press"));
                })
                .OnReleased_Lambda([Classic,WeakSurface,Id]{
                    if(auto Surface=WeakSurface.Pin();Classic && Surface){Surface->PendingReleases.Add(Id);Surface->RequestUpdate();}
                })
                .OnClicked_Lambda([Classic,WeakSurface,Id,Send]{
                    if(auto Surface=WeakSurface.Pin();Classic && Surface)Surface->PendingReleases.Remove(Id);
                    Send(TEXT("click"));return FReply::Handled();
                })[Layers];
            if(Kind==TEXT("button")&&!R->HasField(TEXT("fill"))&&!R->HasField(TEXT("backArt"))&&Skin->HasFill(TEXT("ButtonBackground")))
            {
                Button->SetBorderBackgroundColor(FLinearColor::Transparent);
                auto Up=Skin->Fill(TEXT("ButtonBackground"),Style);
                auto Down=Skin->Fill(TEXT("ButtonBackground_Down"),Style);
                const auto Weak=TWeakPtr<SButton>(Button);
                Up->SetVisibility(TAttribute<EVisibility>::CreateLambda([Weak]{auto B=Weak.Pin();return B&&B->IsPressed()?EVisibility::Collapsed:EVisibility::HitTestInvisible;}));
                Down->SetVisibility(TAttribute<EVisibility>::CreateLambda([Weak]{auto B=Weak.Pin();return B&&B->IsPressed()?EVisibility::HitTestInvisible:EVisibility::Collapsed;}));
                Layers->AddSlot()[Up];Layers->AddSlot()[Down];
            }
            bool Bevel=false;
            if(R->TryGetBoolField(TEXT("bevel"),Bevel)&&Bevel)
            {
                // Float's ButtonHighlight and ButtonShadow swap when pressed.
                const auto Light=FLinearColor::FromSRGBColor(FColor(143,120,84));
                const auto Dark=FLinearColor::FromSRGBColor(FColor(103,85,59));
                const auto Weak=TWeakPtr<SButton>(Button);
                auto Edge=[&](EHorizontalAlignment H,EVerticalAlignment V,bool Highlight)
                {
                    auto Strip=SNew(SBox);
                    if(H==HAlign_Fill)Strip->SetHeightOverride(1);else Strip->SetWidthOverride(1);
                    if(Skin->HasFill(TEXT("ButtonHighlight"))&&Skin->HasFill(TEXT("ButtonShadow")))
                    {
                        auto Normal=Skin->Fill(Highlight?TEXT("ButtonHighlight"):TEXT("ButtonShadow"),Style);
                        auto Pressed=Skin->Fill(Highlight?TEXT("ButtonShadow"):TEXT("ButtonHighlight"),Style);
                        Normal->SetVisibility(TAttribute<EVisibility>::CreateLambda([Weak]{auto B=Weak.Pin();return B&&B->IsPressed()?EVisibility::Collapsed:EVisibility::HitTestInvisible;}));
                        Pressed->SetVisibility(TAttribute<EVisibility>::CreateLambda([Weak]{auto B=Weak.Pin();return B&&B->IsPressed()?EVisibility::HitTestInvisible:EVisibility::Collapsed;}));
                        Strip->SetContent(SNew(SOverlay)+SOverlay::Slot()[Normal]+SOverlay::Slot()[Pressed]);
                    }
                    else Strip->SetContent(SNew(SImage).Image(FCoreStyle::Get().GetBrush("WhiteBrush"))
                        .ColorAndOpacity_Lambda([Weak,Light,Dark,Highlight]
                        {const auto P=Weak.Pin();return Highlight!=(P&&P->IsPressed())?Light:Dark;}));
                    Layers->AddSlot().HAlign(H).VAlign(V)[Strip];
                };
                Edge(HAlign_Fill,VAlign_Top,true);Edge(HAlign_Left,VAlign_Fill,true);
                Edge(HAlign_Fill,VAlign_Bottom,false);Edge(HAlign_Right,VAlign_Fill,false);
            }
            bool HasArt=false;
            for(const TCHAR* Key:{TEXT("base"),TEXT("base2"),TEXT("art")})
                if(auto Layer=Artwork(Style,Str(R,Key))){if(FCString::Strcmp(Key,TEXT("art"))==0)Layers->AddSlot()[SNew(SScaleBox).Stretch(EStretch::ScaleToFit)[Layer.ToSharedRef()]];
                    else Layers->AddSlot()[Layer.ToSharedRef()];
                    HasArt=true;}
            if(auto Pressed=Artwork(Style,Str(R,TEXT("pressed"))))
            {
                Pressed->SetVisibility(TAttribute<EVisibility>::CreateLambda([Weak=TWeakPtr<SButton>(Button)]
                    {auto B=Weak.Pin();return B&&B->IsPressed()?EVisibility::HitTestInvisible:EVisibility::Collapsed;}));
                Layers->AddSlot()[SNew(SScaleBox).Stretch(EStretch::ScaleToFit)[Pressed.ToSharedRef()]];
            }
            if(auto Icon=Artwork(Style,Str(R,TEXT("overlayArt"))))
            {
                const int32 W=Num(R,TEXT("overlayW")),H=Num(R,TEXT("overlayH"));
                if(W>0&&H>0)
                    Layers->AddSlot().HAlign(HAlign_Left).VAlign(VAlign_Top).Padding(Num(R,TEXT("overlayX")),Num(R,TEXT("overlayY")),0,0)
                        [SNew(SBox).WidthOverride(W).HeightOverride(H)[Icon.ToSharedRef()]];
                else Layers->AddSlot()[Icon.ToSharedRef()];
                HasArt=true;
            }
            if(!HasArt&&Num(R,TEXT("h"))<=12&&(Caption==TEXT("+")||Caption==TEXT("-")))
            {
                auto Stroke=[](float W,float H){return SNew(SBox).WidthOverride(W).HeightOverride(H)
                    [SNew(SImage).Image(FCoreStyle::Get().GetBrush("WhiteBrush"))];};
                Layers->AddSlot().HAlign(HAlign_Center).VAlign(VAlign_Center)[Stroke(5,1)];
                if(Caption==TEXT("+"))Layers->AddSlot().HAlign(HAlign_Center).VAlign(VAlign_Center)[Stroke(1,5)];
            }
            else if((!HasArt&&(Kind!=TEXT("hit")||!Caption.IsEmpty()))||(!Caption.IsEmpty()&&Caption!=Str(R,TEXT("name"))))
                Layers->AddSlot().HAlign(HAlign_Center).VAlign(VAlign_Center)[Label(Caption,R)];
            return Button;
        }
        if(Kind==TEXT("panel"))
        {
            if(auto Art=Artwork(Style,Str(R,TEXT("art"))))return Art.ToSharedRef();
            return SNew(SBox);
        }
        return Label(Caption,R,FLinearColor::White,8,Kind==TEXT("label")?&Item.Caption:nullptr);
    }
    void Update()
    {
        const auto R=Model->Data;
        if(Image)
        {
            BitmapFrame.Update(*Image,R,512);
            Image->SetRenderOpacity(Num(R,TEXT("alpha"))/255.f);
            return;
        }
        TSet<int32> Live;
        int32 Z=0;
        for(const auto& V:R->GetArrayField(TEXT("controls")))
        {
            const auto Row=V->AsObject();
            if(!Row)continue;
            const int32 Id=Num(Row,TEXT("id"));
            if(Id<=0)continue;
            Live.Add(Id);++Z;
            auto& Item=Controls.FindOrAdd(Id);
            FMargin Bounds(Num(Row,TEXT("x")),Num(Row,TEXT("y")),Num(Row,TEXT("w")),Num(Row,TEXT("h")));
            FString Signature;
            const FString Kind=Str(Row,TEXT("kind"));
            FRow Layout=Row;
            if(Kind==TEXT("label")||Kind==TEXT("progress"))
            {
                Layout=MakeShared<FJsonObject>(*Row);
                Layout->RemoveField(TEXT("text"));
                if(Kind==TEXT("progress"))Layout->RemoveField(TEXT("value"));
            }
            if(Kind==TEXT("slider"))
            {
                // A plugin echoes its new position during a drag. Keep capture on the same widget.
                Layout=MakeShared<FJsonObject>(*Row);
                Layout->RemoveField(TEXT("value"));
                if(Item.Slider)Item.Slider->ApplyPosition(Num(Row,TEXT("value")));
            }
            if(Kind==TEXT("canvas"))
            {
                Layout=MakeShared<FJsonObject>(*Row);Layout->RemoveField(TEXT("pixels"));
                if(Item.Drawing)Item.Drawing->Update(Row);
            }
            FJsonSerializer::Serialize(Layout.ToSharedRef(),TJsonWriterFactory<TCHAR,TCondensedJsonPrintPolicy<TCHAR>>::Create(&Signature));
            if(Item.Last!=Signature && Row->HasField(TEXT("classic")))
            {
                if(Kind==TEXT("choice") && Item.Choices && Item.Choices->RefreshOpenMenu(Row))
                {
                    Item.Last=MoveTemp(Signature);
                    continue;
                }
                if(Kind==TEXT("edit") && Item.Editor && Item.Editor->HasFocusedDescendants())continue;
            }
            if(Item.Last==Signature)
            {
                if(Item.ProgressFill)Item.ProgressFill->SetWidthOverride(ProgressWidth(Row));
                if(Item.Caption)
                {
                    const FString Text=Str(Row,TEXT("text"));
                    if(Item.Caption->GetText().ToString()!=Text)Item.Caption->SetText(FText::FromString(Text));
                }
                Item.Slot->SetZOrder(Z);continue;
            }
            const double Scroll=Item.Cells&&Item.Slot&&Item.Slot->GetOffset()!=Bounds?Item.Cells->ScrollOffset():0.;
            if(Item.Widget)Canvas->RemoveSlot(Item.Widget.ToSharedRef());
            Item.Last=MoveTemp(Signature);
            Item.Slider.Reset();
            Item.Drawing.Reset();
            Item.Caption.Reset();
            Item.ProgressFill.Reset();
            Item.Cells.Reset();
            Item.Choices.Reset();
            Item.Editor.Reset();
            Item.Widget=Control(Row,Item);
            if(Item.Cells&&Scroll>0)Item.Cells->RestoreScrollOffset(Scroll);
            if(Kind!=TEXT("list")&&Kind!=TEXT("edit")&&Kind!=TEXT("progress")&&(Row->HasField(TEXT("backArt"))||Row->HasField(TEXT("fill"))))
            {
                auto Background=SNew(SOverlay);
                const auto Fill=Color(Row,TEXT("fill"),FLinearColor::Transparent);
                if(Fill.A>0)Background->AddSlot()[SNew(SImage).Image(FCoreStyle::Get().GetBrush("WhiteBrush")).ColorAndOpacity(Fill)];
                if(auto Art=Artwork(Owner.ToSharedRef(),Str(Row,TEXT("backArt"))))Background->AddSlot()[Art.ToSharedRef()];
                Background->AddSlot()[Item.Widget.ToSharedRef()];
                Item.Widget=Background;
            }
            if(Kind==TEXT("panel")||Kind==TEXT("label"))Item.Widget->SetVisibility(EVisibility::HitTestInvisible);
            Item.Widget->SetEnabled(Row->GetBoolField(TEXT("enabled")));
            Item.Widget->SetClipping(EWidgetClipping::ClipToBounds);
            const FString Tip=Str(Row,TEXT("tip"));
            if(!Tip.IsEmpty())Item.Widget->SetToolTipText(FText::FromString(Tip));
            const TArray<TSharedPtr<FJsonValue>>* Clip=nullptr;
            if(Row->TryGetArrayField(TEXT("clip"),Clip)&&Clip->Num()==4)
            {
                // Clip at the original parent edge without resizing the artwork or its input geometry.
                const FMargin Visible((*Clip)[0]->AsNumber(),(*Clip)[1]->AsNumber(),(*Clip)[2]->AsNumber(),(*Clip)[3]->AsNumber());
                const FMargin Local(Bounds.Left-Visible.Left,Bounds.Top-Visible.Top,Bounds.Right,Bounds.Bottom);
                Item.Widget=SNew(SConstraintCanvas).Clipping(EWidgetClipping::ClipToBounds)
                    +SConstraintCanvas::Slot().Alignment(FVector2D::ZeroVector).Offset(Local)[Item.Widget.ToSharedRef()];
                Bounds=Visible;
            }
            Canvas->AddSlot().Expose(Item.Slot).Alignment(FVector2D::ZeroVector).ZOrder(Z).Offset(Bounds)[Item.Widget.ToSharedRef()];
        }
        for(auto It=Controls.CreateIterator();It;++It)
            if(!Live.Contains(It.Key())){Canvas->RemoveSlot(It.Value().Widget.ToSharedRef());It.RemoveCurrent();}
    }
};
TSharedRef<SWidget> MakeWidget(TSharedRef<FACEDecalSurface> Surface,FInput Input,TSharedRef<FACEPluginStyle> ArtStyle)
{return SNew(SSurface,Surface,MoveTemp(Input),ArtStyle);}
}
#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "Slate/WidgetRenderer.h"
#include "Input/HittestGrid.h"
#include "Widgets/SVirtualWindow.h"
#include "Widgets/SInvalidationPanel.h"
#include "ACEDatSubsystem.h"
#include "Engine/GameInstance.h"
#include "UI/ACEUIResourceResolver.h"
#include "Engine/TextureRenderTarget2D.h"
#include "ImageUtils.h"
#include "Misc/FileHelper.h"
#include "Misc/CommandLine.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEDecalStatusRepaintTest,"ACE.Plugins.Decal.StatusRepaint",EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FACEDecalStatusRepaintTest::RunTest(const FString&)
{
    auto Model=MakeShared<FACEDecalSurface>();Model->View=1;
    auto Apply=[&](int Value){
        const FString Json=FString::Printf(TEXT(R"({"title":"Status","w":100,"h":36,"controls":[
            {"id":1,"kind":"label","x":0,"y":0,"w":100,"h":16,"text":"HP %d","enabled":true},
            {"id":2,"kind":"progress","x":0,"y":16,"w":100,"h":20,"text":"%d","enabled":true,"drawText":true,
             "min":0,"max":100,"value":%d,"fill":-16777216,"progressInk":-16711936}]})"),Value,Value,Value);
        return Model->Apply(FBase64::Encode(Json));
    };
    if(!TestTrue(TEXT("Read initial status"),Apply(25)))return false;
    auto Panel=ACEDecalSurface::MakeWidget(Model,[](int32,const FString&){},FACEPluginStyle::Current());
    auto FindText=[&](const FString& Text)->TSharedPtr<STextBlock>{
        TArray<TSharedRef<SWidget>> Queue={Panel};
        while(!Queue.IsEmpty())
        {
            auto W=Queue.Pop();
            if(W->GetType()==TEXT("STextBlock"))
            {
                auto Caption=StaticCastSharedRef<STextBlock>(W);
                if(Caption->GetText().ToString()==Text)return Caption;
            }
            auto* Children=W->GetAllChildren();
            for(int I=0;I<Children->Num();++I)Queue.Add(Children->GetChildAt(I));
        }
        return nullptr;
    };
    auto Label=FindText(TEXT("HP 25")),Value=FindText(TEXT("25"));
    if(!TestTrue(TEXT("Initial label and progress value are visible"),Label&&Value))return false;
    if(!TestTrue(TEXT("Read updated status"),Apply(75)))return false;
    Panel->Tick(FGeometry::MakeRoot(Model->Size,FSlateLayoutTransform()),FPlatformTime::Seconds(),.05f);
    TestTrue(TEXT("Label changes on the original text widget"),FindText(TEXT("HP 75"))==Label);
    TestTrue(TEXT("Progress text changes on the original bar"),FindText(TEXT("75"))==Value);
    if(FApp::CanEverRender()&&!GUsingNullRHI)
    {
        FWidgetRenderer Renderer(false,true);
        auto* Target=FWidgetRenderer::CreateTargetFor(Model->Size,TF_Bilinear,true);
        Renderer.DrawWidget(Target,Panel,Model->Size,0.f);
        TArray<FColor> Pixels;
        if(!TestTrue(TEXT("Read updated progress fill"),Target->GameThread_GetRenderTargetResource()->ReadPixels(Pixels)&&Pixels.Num()==3600))return false;
        TestEqual(TEXT("Newly filled region is green"),Pixels[32*100+65],FColor::Green);
        TestEqual(TEXT("Unfilled region stays black"),Pixels[32*100+85],FColor::Black);
    }
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEDecalBitmapRepaintTest,"ACE.Plugins.Decal.BitmapRepaint",EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FACEDecalBitmapRepaintTest::RunTest(const FString&)
{
    if(!FApp::CanEverRender()||GUsingNullRHI){AddInfo(TEXT("Requires a rendering RHI for pixel readback."));return true;}
    ACEDecalSurface::FDynamicBitmap Bitmap;
    auto Image=SNew(ACEDecalSurface::SHudImage);
    auto Row=MakeShared<FJsonObject>();
    Row->SetNumberField(TEXT("bw"),1);Row->SetNumberField(TEXT("bh"),1);
    FWidgetRenderer Renderer(false,true);
    const FVector2D Size(8,8);
    auto* Target=FWidgetRenderer::CreateTargetFor(Size,TF_Bilinear,true);
    UTexture2D* First=nullptr;
    for(FColor Color:{FColor::Red,FColor::Green})
    {
        int32 Length=FCompression::CompressMemoryBound(NAME_Gzip,sizeof(Color));
        TArray<uint8> Packed;Packed.SetNumUninitialized(Length);
        if(!FCompression::CompressMemory(NAME_Gzip,Packed.GetData(),Length,&Color,sizeof(Color)))return false;
        Row->SetStringField(TEXT("pixels"),FBase64::Encode(Packed.GetData(),Length));
        Bitmap.Update(*Image,Row,512);
        if(!TestTrue(TEXT("Created the HUD brush"),Bitmap.Pixels.IsValid()))return false;
        if(First)TestTrue(TEXT("Repainting reuses the first texture"),First==Bitmap.Pixels->Texture.Get());
        First=Bitmap.Pixels->Texture.Get();
        Renderer.DrawWidget(Target,Image,Size,0.f);
        TArray<FColor> Pixels;
        if(!TestTrue(TEXT("Read HUD pixels"),Target->GameThread_GetRenderTargetResource()->ReadPixels(Pixels)&&Pixels.Num()==64))return false;
        TestEqual(TEXT("Latest plugin color is visible"),Pixels[36],Color);
    }
    // Compare the cropped draw against Slate's full-size brush, including
    // low-alpha pixels, canvas edges and changes to an entirely clear frame.
    constexpr int32 W=32,H=24;
    Row->SetNumberField(TEXT("bw"),W);Row->SetNumberField(TEXT("bh"),H);
    TArray<FColor> Source;Source.Init(FColor(0,0,0,0),W*H);
    for(int32 Pass=0;Pass<3;++Pass)
    {
        if(Pass==1){Source[2*W+6]=FColor(0,255,0,1);Source[5*W+7]=FColor::Red;}
        if(Pass==2){Source[5*W+7]=FColor::Transparent;Source[0]=FColor::White;}
        const int32 Bytes=Source.Num()*sizeof(FColor);
        int32 Length=FCompression::CompressMemoryBound(NAME_Gzip,Bytes);
        TArray<uint8> Packed;Packed.SetNumUninitialized(Length);
        if(!FCompression::CompressMemory(NAME_Gzip,Packed.GetData(),Length,Source.GetData(),Bytes))return false;
        Row->SetStringField(TEXT("pixels"),FBase64::Encode(Packed.GetData(),Length));
        Bitmap.Update(*Image,Row,512);
        auto Full=SNew(SImage).Image(&Bitmap.Pixels->Brush);
        for(FVector2D DrawSize:{FVector2D(W,H),FVector2D(2*W,2*H),FVector2D(39,29)})
        {
            auto* Buffer=FWidgetRenderer::CreateTargetFor(DrawSize,TF_Bilinear,true);
            TArray<FColor> Expected,Actual;
            Renderer.DrawWidget(Buffer,Full,DrawSize,0.f);
            if(!Buffer->GameThread_GetRenderTargetResource()->ReadPixels(Expected))return false;
            Renderer.DrawWidget(Buffer,Image,DrawSize,0.f);
            TestTrue(TEXT("Trimming transparent margins preserves every rendered pixel"),
                Buffer->GameThread_GetRenderTargetResource()->ReadPixels(Actual)&&Actual==Expected);
        }
    }
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEDecalHudDragTest,"ACE.Plugins.Decal.HudDrag",EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FACEDecalHudDragTest::RunTest(const FString&)
{
    auto Model=MakeShared<FACEDecalSurface>();Model->View=-1;Model->Position=FVector2D(100,200);Model->Size=FVector2D(200,100);
    Model->Data=MakeShared<FJsonObject>();
    TArray<FString> Events;
    auto Widget=ACEDecalSurface::MakeWidget(Model,[&](int32,const FString& Event){Events.Add(Event);},FACEPluginStyle::Current());
    const FGeometry Initial=FGeometry::MakeRoot(FVector2D(200,100),FSlateLayoutTransform(1.5f,FVector2D(300,400)));
    TSet<FKey> Pressed;Pressed.Add(EKeys::LeftMouseButton);
    auto Mouse=[&](FVector2D At,FKey Button){return FPointerEvent(0,At,At,Pressed,Button,0,FModifierKeysState());};
    Widget->OnMouseButtonDown(Initial,Mouse(FVector2D(330,430),EKeys::LeftMouseButton));
    // The helper moved twice, but Slate has not laid out either reply yet.
    Model->Position=FVector2D(140,210);
    Widget->OnMouseMove(Initial,Mouse(FVector2D(360,460),EKeys::Invalid));
    Model->Position=FVector2D(90,170);
    const FGeometry Moved=FGeometry::MakeRoot(FVector2D(200,100),FSlateLayoutTransform(1.5f,FVector2D(900,800)));
    Widget->OnMouseMove(Moved,Mouse(FVector2D(390,490),EKeys::Invalid));
    Widget->OnMouseButtonUp(Moved,Mouse(FVector2D(390,490),EKeys::LeftMouseButton));
    if(!TestEqual(TEXT("One event per pointer update"),Events.Num(),4))return false;
    TestEqual(TEXT("Drag begins in plugin client coordinates"),Events[0],TEXT("absolute-down\t120\t220\t1"));
    TestEqual(TEXT("Delayed HUD movement does not accelerate the cursor"),Events[1],TEXT("absolute-move\t140\t240\t1"));
    TestEqual(TEXT("A changed layout does not reverse or amplify the drag"),Events[2],TEXT("absolute-move\t160\t260\t1"));
    TestEqual(TEXT("Release uses the same stable transform"),Events[3],TEXT("absolute-up\t160\t260\t1"));
    return true;
}

static void CheckListCheckboxSize(FAutomationTestBase& Test,TSharedRef<FACEPluginStyle> Style)
{
    // Use solid skin layers so the painted bounds include every pixel of each mark.
    const auto Skin=MakeShared<FACEDecalSkin>(TEXT(R"({"fills":{"CheckBoxChecked":[{"color":-16711936}],"CheckBoxUnchecked":[{"color":-65536}]}})"));
    ACEDecalSurface::FRow Row;
    const FString Json=TEXT(R"({"widths":[13,32],"inset":3,"gap":7,"rowHeight":20,"rows":[[{"on":true},{"on":false}]]})");
    if(!Test.TestTrue(TEXT("Read checkbox list fixture"),FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json),Row)))return;
    auto List=SNew(ACEDecalSurface::SCells,Style,Skin,Row,[](int32,int32){});
    const FIntPoint Size(96,48);
    FWidgetRenderer Renderer(false,true);
    auto* Target=FWidgetRenderer::CreateTargetFor(FVector2D(Size),TF_Bilinear,true);
    for(int32 Draw=0;Draw<3;++Draw)Renderer.DrawWidget(Target,List,FVector2D(Size),0.f);
    TArray<FColor> Pixels;
    if(!Test.TestTrue(TEXT("Read checkbox pixels"),Target->GameThread_GetRenderTargetResource()->ReadPixels(Pixels)))return;
    for(int32 Y=0;Y<20;++Y)
        for(int32 X=0;X<55;++X)
        {
            const auto Pixel=Pixels[Y*Size.X+X];
            if((Pixel==FColor::Green)!=(Y<13 && X>=3 && X<16) || (Pixel==FColor::Red)!=(Y<13 && X>=23 && X<36))
            {
                Test.AddError(FString::Printf(TEXT("List checkbox differs from its retail 13x13 rectangle at (%d, %d)"),X,Y));
                return;
            }
        }
}

static bool CheckPinnedView(FAutomationTestBase& Test,const FACEDecalSurface& Surface,TSharedRef<SWidget> Panel)
{
    const FMargin Edges=Surface.Skin->Borders(Surface.Resizable);
    const int32 TitleHeight=Surface.Skin->Number(TEXT("ViewTitleBar_Size"),16)+Surface.Skin->Number(TEXT("ViewTitleBottomBorder_Size"),0);
    const FIntPoint FrameSize(FMath::RoundToInt(Surface.Size.X+Edges.Left+Edges.Right),
        FMath::RoundToInt(Surface.Size.Y+Edges.Top+Edges.Bottom+TitleHeight));
    bool Pinned=false;
    auto Frame=ACEDecalSurface::FrameForTest(Surface,Panel,TAttribute<bool>::CreateLambda([&Pinned]{return Pinned;}));
    // The desktop keeps the client area anchored when it hides the title.
    auto Scene=SNew(SOverlay)
        +SOverlay::Slot()[SNew(SImage).Image(FCoreStyle::Get().GetBrush("WhiteBrush")).ColorAndOpacity(FLinearColor(1,0,1,1))]
        +SOverlay::Slot().Padding(TAttribute<FMargin>::CreateLambda([&]{return FMargin(0,Pinned?TitleHeight:0,0,0); }))[Frame];
    const FVector2D Size(FrameSize);
    FWidgetRenderer Renderer(false,true);
    auto* Target=FWidgetRenderer::CreateTargetFor(Size,TF_Bilinear,true);
    auto Capture=[&](bool Hidden,TArray<FColor>& Pixels){
        Pinned=Hidden;
        Renderer.DrawWidget(Target,Scene,Size,0.f);
        return Target->GameThread_GetRenderTargetResource()->ReadPixels(Pixels);
    };
    TArray<FColor> Open,Ghost,Restored;
    // Let Slate realize visible list rows before taking the unpinned reference.
    Renderer.DrawWidget(Target,Scene,Size,0.f);
    if(!Test.TestTrue(TEXT("Capture plugin frame in all pin states"),Capture(false,Open)&&Capture(true,Ghost)&&Capture(false,Restored)))return false;
    const FIntRect Client(Edges.Left,Edges.Top+TitleHeight,FrameSize.X-Edges.Right,FrameSize.Y-Edges.Bottom);
    int32 DrawnChrome=0,VisiblePinnedChrome=0,ChangedContent=0;
    for(int32 Y=0;Y<FrameSize.Y;++Y)
        for(int32 X=0;X<FrameSize.X;++X)
        {
            const int32 I=Y*FrameSize.X+X;
            if(Client.Contains(FIntPoint(X,Y)))ChangedContent+=Open[I]!=Ghost[I];
            else
            {
                DrawnChrome+=Open[I]!=FColor::Magenta;
                VisiblePinnedChrome+=Ghost[I]!=FColor::Magenta;
            }
        }
    Test.TestTrue(Surface.Title+TEXT(" paints its open frame"),DrawnChrome>0);
    Test.TestEqual(Surface.Title+TEXT(" leaves the scene visible across the entire pinned frame"),VisiblePinnedChrome,0);
    Test.TestEqual(Surface.Title+TEXT(" preserves pinned controls at their original pixels"),ChangedContent,0);
    Test.TestTrue(Surface.Title+TEXT(" restores its frame on reveal"),Open==Restored);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEDecalSurfaceTest,"ACE.Plugins.Decal.InGameViews",EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FACEDecalSurfaceTest::RunTest(const FString&)
{
    const bool Originals=FParse::Param(FCommandLine::Get(),TEXT("TestDecalOriginalViews"));
    const FString Dir=FPaths::ConvertRelativePathToFull(FPaths::ProjectDir()/TEXT("../TestOutput/Decal"));
    auto ArtStyle=FACEPluginStyle::Current();
    if(FApp::CanEverRender() && FParse::Param(FCommandLine::Get(),TEXT("CaptureDecalViews")))CheckListCheckboxSize(*this,ArtStyle);
    FString DatDir;
    if(FParse::Value(FCommandLine::Get(),TEXT("RetailDatDir="),DatDir))
    {
        auto* Dat=NewObject<UACEDatSubsystem>(NewObject<UGameInstance>());
        if(!TestTrue(TEXT("Open installed UI artwork"),Dat->LoadDatDirectory(DatDir)))return false;
        auto* Resolver=NewObject<UACEUIResourceResolver>();Resolver->Initialize(Dat);
        ArtStyle=MakeShared<FACEPluginStyle>(Resolver);
        for(uint32 Id:{100683029u,100683031u,100668081u})
            if(!TestNotNull(TEXT("Resolve VVS Float control image"),ArtStyle->Image(Id)->GetResourceObject()))return false;
    }
    TArray<FString> PluginNames={TEXT("GoArrow"),TEXT("uTank2")};
    FString ResizeDir;
    if(FParse::Value(FCommandLine::Get(),TEXT("DecalResizeFrames="),ResizeDir))
    {
        auto Surface=MakeShared<FACEDecalSurface>();Surface->View=1;
        TSharedPtr<SWidget> Panel;
        FWidgetRenderer Renderer(false,true);
        for(int32 Width:{392,648,392})
        {
            FString Frame;
            const FString Path=ResizeDir/FString::Printf(TEXT("advanced-%d.txt"),Width);
            if(!TestTrue(TEXT("Load vTank Advanced Options resize frame"),FFileHelper::LoadFileToString(Frame,*Path)&&Surface->Apply(Frame)))return false;
            if(!Panel)Panel=ACEDecalSurface::MakeWidget(Surface,[](int32,const FString&){},ArtStyle);
            auto* Target=FWidgetRenderer::CreateTargetFor(Surface->Size,TF_Bilinear,true);
            for(int32 Draw=0;Draw<3;++Draw)Renderer.DrawWidget(Target,Panel.ToSharedRef(),Surface->Size,.05f);
            if(FParse::Param(FCommandLine::Get(),TEXT("CaptureDecalViews")))
            {
                TArray<FColor> Pixels;
                if(!TestTrue(TEXT("Read Advanced Options render"),Target->GameThread_GetRenderTargetResource()->ReadPixels(Pixels)))return false;
                TArray64<uint8> PNG;FImageUtils::PNGCompressImageArray(int32(Surface->Size.X),int32(Surface->Size.Y),Pixels,PNG);
                FFileHelper::SaveArrayToFile(PNG,*(ResizeDir/FString::Printf(TEXT("advanced-%d.png"),Width)));
            }
            FString Option;
            for(const auto& Value:Surface->Data->GetArrayField(TEXT("controls")))
            {
                const auto Control=Value->AsObject();
                if(ACEDecalSurface::Str(Control,TEXT("name"))!=TEXT("lOptionList"))continue;
                const auto& Rows=Control->GetArrayField(TEXT("rows"));
                if(!TestTrue(TEXT("Original vTank supplied additional settings"),Rows.Num()>17))return false;
                Option=ACEDecalSurface::Str(Rows[17]->AsArray()[0]->AsObject(),TEXT("text"));
            }
            if(!TestFalse(TEXT("Extra setting has a name"),Option.IsEmpty()))return false;
            bool Visible=false;
            TArray<TSharedRef<SWidget>> Queue={Panel.ToSharedRef()};
            while(!Queue.IsEmpty())
            {
                const auto Widget=Queue.Pop();
                if(Widget->GetType()==TEXT("STextBlock")&&StaticCastSharedRef<STextBlock>(Widget)->GetText().ToString()==Option)
                {
                    const auto Position=Panel->GetCachedGeometry().AbsoluteToLocal(Widget->GetCachedGeometry().GetAbsolutePosition());
                    Visible=Position.Y>=0&&Position.Y+Widget->GetCachedGeometry().GetLocalSize().Y<=Surface->Size.Y;
                    break;
                }
                auto* Children=Widget->GetChildren();
                for(int32 I=0;I<Children->Num();++I)Queue.Add(Children->GetChildAt(I));
            }
            if(!TestEqual(TEXT("Eighteenth setting becomes visible only in the taller grid"),Visible,Width==648))return false;
        }
    }
    FString ProfileDir;
    if(FParse::Value(FCommandLine::Get(),TEXT("DecalProfileFrames="),ProfileDir))
    {
        for(const TCHAR* Tab:{TEXT("route"),TEXT("meta")})
        {
            auto Surface=MakeShared<FACEDecalSurface>();Surface->View=1;
            TSharedPtr<SWidget> Panel;
            TArray<FColor> Before;
            FWidgetRenderer Renderer(false,true);
            for(int32 File=1;File<=2;++File)
            {
                FString Encoded;
                const FString Path=ProfileDir/FString::Printf(TEXT("%s-%d.txt"),Tab,File);
                if(!TestTrue(TEXT("Open original profile frame ")+Path,FFileHelper::LoadFileToString(Encoded,*Path)&&Surface->Apply(Encoded)))return false;
                if(!Panel)Panel=ACEDecalSurface::MakeWidget(Surface,[](int32,const FString&){},ArtStyle);
                auto* Target=FWidgetRenderer::CreateTargetFor(Surface->Size,TF_Bilinear,true);
                // Allow Slate's virtualized list to realize its new rows after the tab updates.
                for(int32 Draw=0;Draw<3;++Draw)Renderer.DrawWidget(Target,Panel.ToSharedRef(),Surface->Size,.05f);
                TArray<FColor> Pixels;
                if(!TestTrue(TEXT("Read rendered profile"),Target->GameThread_GetRenderTargetResource()->ReadPixels(Pixels)))return false;
                if(File==1){Before=MoveTemp(Pixels);continue;}
                const int32 Width=int32(Surface->Size.X);
                if(!TestEqual(TEXT("Steady profile viewport"),Pixels.Num(),Before.Num()))return false;
                // The fixtures differ only in the command text in the first row.
                bool Changed=false;
                for(int32 Y=32;Y<52 && Y*Width+Width<=Pixels.Num();++Y)
                    for(int32 X=0;X<Width;++X)Changed|=Pixels[Y*Width+X]!=Before[Y*Width+X];
                TestTrue(FString(Tab)+TEXT(" list repainted after file switch"),Changed);
            }
        }
    }
    if(Originals&&FParse::Param(FCommandLine::Get(),TEXT("TestDecalSenseView")))PluginNames.Add(TEXT("VirindiSense"));
    for(const FString& Plugin:PluginNames)
    {
        FString Encoded=FBase64::Encode(FString(TEXT("{\"title\":\"Sample\",\"w\":240,\"h\":160,\"controls\":[{\"id\":1,\"kind\":\"tabs\",\"x\":0,\"y\":0,\"w\":240,\"h\":24,\"index\":0,\"enabled\":true,\"items\":[\"Main\",\"Options\"]}]}")));
        if(Originals&&!TestTrue(TEXT("Read original view ")+Plugin,FFileHelper::LoadFileToString(Encoded,*(Dir/(Plugin+TEXT("-view.txt"))))))return false;
        auto Surface=MakeShared<FACEDecalSurface>();Surface->View=1;
        if(!TestTrue(TEXT("Decode ")+Plugin,Surface->Apply(Encoded.TrimStartAndEnd())))return false;
        const auto& Rows=Surface->Data->GetArrayField(TEXT("controls"));
        if(!TestTrue(TEXT("View contains authored controls"),Rows.Num()>0))return false;
        const auto First=Rows[0]->AsObject();
        const int32 Id=ACEDecalSurface::Num(First,TEXT("id")),Page=ACEDecalSurface::Num(First,TEXT("index"))==0?1:0;
        const FName Tag(*FString::Printf(TEXT("DecalTab.%d.%d"),Id,Page));
        FString Sent;
        auto Panel=ACEDecalSurface::MakeWidget(Surface,[&](int32 Control,const FString& Action)
            {Sent=FString::Printf(TEXT("INPUT\t1\t%d\t%s"),Control,*Action);},ArtStyle);
        if(Originals&&FParse::Param(FCommandLine::Get(),TEXT("CaptureDecalViews"))&&FApp::CanEverRender())
        {
            if(!CheckPinnedView(*this,*Surface,Panel))return false;
            const FVector2D Size=Surface->Size;
            FWidgetRenderer Renderer(false,true);
            auto* Target=FWidgetRenderer::CreateTargetFor(Size,TF_Bilinear,true);
            Renderer.DrawWidget(Target,Panel,Size,0.f);
            TArray<FColor> Pixels;
            if(!TestTrue(TEXT("Read in-game plugin view"),Target->GameThread_GetRenderTargetResource()->ReadPixels(Pixels)))return false;
            if(Plugin==TEXT("VirindiSense"))
            {
                // Sense lays out the remove glyph in the second column, whose position
                // depends on the original plugin's saved view width.
                const auto* Detected=Rows.FindByPredicate([](const auto& V){
                    return ACEDecalSurface::Str(V->AsObject(),TEXT("name"))==TEXT("lstDetected");
                });
                if(!TestNotNull(TEXT("Find original detected-items list"),Detected))return false;
                const auto List=(*Detected)->AsObject();
                const auto& Widths=List->GetArrayField(TEXT("widths"));
                if(!TestTrue(TEXT("Detected-items list includes a glyph column"),Widths.Num()>=2))return false;
                const int32 Left=ACEDecalSurface::Num(List,TEXT("x"))+ACEDecalSurface::Num(List,TEXT("inset"))+
                    int32(Widths[0]->AsNumber())+ACEDecalSurface::Num(List,TEXT("gap"));
                const int32 Top=ACEDecalSurface::Num(List,TEXT("y"));
                const int32 Right=FMath::Min(int32(Size.X),Left+int32(Widths[1]->AsNumber()));
                const int32 Bottom=FMath::Min(int32(Size.Y),Top+(List->HasField(TEXT("rowHeight"))?ACEDecalSurface::Num(List,TEXT("rowHeight")):20));
                FIntRect Red(Right,Bottom,Left,Top);
                for(int32 Y=FMath::Max(0,Top);Y<Bottom;++Y)
                    for(int32 X=FMath::Max(0,Left);X<Right;++X)
                    {
                        const FColor& P=Pixels[Y*int32(Size.X)+X];
                        if(P.R>120&&P.G<70&&P.B<70)
                        {
                            Red.Min.X=FMath::Min(X,Red.Min.X);Red.Max.X=FMath::Max(X+1,Red.Max.X);
                            Red.Min.Y=FMath::Min(Y,Red.Min.Y);Red.Max.Y=FMath::Max(Y+1,Red.Max.Y);
                        }
                    }
                TestTrue(TEXT("Virindi Sense DAT glyph fits the row and retains its proportions"),
                    Red.Height()>=8&&Red.Width()<=21&&FMath::Abs(Red.Width()-Red.Height())<=3);
            }
            TArray64<uint8> PNG;
            FImageUtils::PNGCompressImageArray(int32(Size.X),int32(Size.Y),Pixels,PNG);
            FFileHelper::SaveArrayToFile(PNG,*(Dir/(Plugin+TEXT("-view.png"))));
        }
        TArray<TSharedRef<SWidget>> Queue={Panel};
        while(!Queue.IsEmpty())
        {
            auto Widget=Queue.Pop();
            if(Widget->GetTag()==Tag){StaticCastSharedRef<SButton>(Widget)->SimulateClick();break;}
            auto* Children=Widget->GetChildren();
            for(int32 I=0;I<Children->Num();++I)Queue.Add(Children->GetChildAt(I));
        }
        if(!TestEqual(TEXT("Native tab sends the original control and page"),Sent,FString::Printf(TEXT("INPUT\t1\t%d\ttab\t%d"),Id,Page)))return false;
        if(Originals&&!TestTrue(TEXT("Save click for replay"),FFileHelper::SaveStringToFile(Sent,*(Dir/(Plugin+TEXT("-view-click.txt"))))))return false;
        // Incremental control frames omit the skin sent when the view was opened.
        const auto InitialSkin=Surface->Skin;
        if(!TestTrue(TEXT("Apply incremental control frame"),Surface->Apply(FBase64::Encode(FString(TEXT("{\"title\":\"Updated\",\"w\":200,\"h\":120,\"controls\":[]}"))))))return false;
        if(!TestTrue(TEXT("Keep the open view's skin on control updates"),Surface->Skin==InitialSkin))return false;
    }
    if(Originals)
    {
        FString Encoded;
        auto Hud=MakeShared<FACEDecalSurface>();Hud->View=-1;
        if(!TestTrue(TEXT("Read original GoArrow HUD frame"),FFileHelper::LoadFileToString(Encoded,*(Dir/TEXT("GoArrow-hud.txt")))&&Hud->Apply(Encoded.TrimStartAndEnd())))return false;
        auto Widget=ACEDecalSurface::MakeWidget(Hud,[](int32,const FString&){},ArtStyle);
        if(FParse::Param(FCommandLine::Get(),TEXT("CaptureDecalViews"))&&FApp::CanEverRender())
        {
            // Composite the game window as well as the plugin pixels over a known scene color.
            auto Framed=ACEDecalSurface::FrameForTest(*Hud,Widget);
            auto Scene=SNew(SOverlay)+SOverlay::Slot()[SNew(SImage).Image(FCoreStyle::Get().GetBrush("WhiteBrush")).ColorAndOpacity(FLinearColor(1,0,1,1))]
                +SOverlay::Slot()[Framed];
            FWidgetRenderer Renderer(false,true);
            auto* Target=FWidgetRenderer::CreateTargetFor(Hud->Size,TF_Bilinear,true);
            Renderer.DrawWidget(Target,Scene,Hud->Size,0.f);
            TArray<FColor> Pixels;
            if(!TestTrue(TEXT("Read composited GoArrow HUD"),Target->GameThread_GetRenderTargetResource()->ReadPixels(Pixels)))return false;
            int32 Clear=0;
            for(const FColor& P:Pixels)if(P.R>245&&P.G<10&&P.B>245)++Clear;
            TestTrue(TEXT("Scene shows through around the visible GoArrow arrow"),Clear>Pixels.Num()*0.8&&Clear<Pixels.Num()-100);
            TArray64<uint8> PNG;
            FImageUtils::PNGCompressImageArray(int32(Hud->Size.X),int32(Hud->Size.Y),Pixels,PNG);
            FFileHelper::SaveArrayToFile(PNG,*(Dir/TEXT("GoArrow-hud-composited.png")));
        }
        auto Image=StaticCastSharedRef<SImage>(Widget->GetChildren()->GetChildAt(0));
        Widget->SlatePrepass(1.f);
        TestTrue(TEXT("GoArrow HUD pixels produce a game texture of the authored size"),Image->GetDesiredSize().Equals(
            FVector2D(ACEDecalSurface::Num(Hud->Data,TEXT("bw")),ACEDecalSurface::Num(Hud->Data,TEXT("bh")))));
    }
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEDecalHudsTest,"ACE.Plugins.Decal.Huds",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::NonNullRHI|EAutomationTestFlags::EngineFilter)
bool FACEDecalHudsTest::RunTest(const FString&)
{
    FString Dir,DatDir;
    if(!FParse::Value(FCommandLine::Get(),TEXT("DecalHudsFrames="),Dir))
    {AddInfo(TEXT("Pass -DecalHudsFrames=<Test-SharedPlugins output> to replay original HUDs."));return true;}
    if(!TestTrue(TEXT("Retail artwork directory supplied"),FParse::Value(FCommandLine::Get(),TEXT("RetailDatDir="),DatDir)))return false;
    auto* Dat=NewObject<UACEDatSubsystem>(NewObject<UGameInstance>());
    if(!TestTrue(TEXT("Open HUD artwork"),Dat->LoadDatDirectory(DatDir)))return false;
    auto* Resolver=NewObject<UACEUIResourceResolver>();Resolver->Initialize(Dat);
    auto Art=MakeShared<FACEPluginStyle>(Resolver);
    // Supply the same asynchronous DAT art records as the production host on
    // the next original-DLL replay (HSM caches these textures during Login).
    TArray<FString> HostLines,ArtLines;TSet<uint32> Requested;
    FFileHelper::LoadFileToStringArray(HostLines,*(Dir/TEXT("VirindiHUDs.log")));
    for(const auto& Line:HostLines)if(Line.StartsWith(TEXT("GETHUDART\t")))
    {
        uint32 Id=0;if(!LexTryParseString(Id,*Line.Mid(10))||Requested.Contains(Id))continue;Requested.Add(Id);
        FACEDatTexture Source;FACEDatDecodedSurface Icon;auto* Textures=Dat->GetTextureResolver();
        if(!Textures->LoadTextureForUi(Id,Source)||!Textures->DecodeTextureForUi(Source,Icon)||Icon.Width<=0||Icon.Height<=0||Icon.Pixels.Num()!=int64(Icon.Width)*Icon.Height)continue;
        const int32 W=FMath::Min(Icon.Width,256),H=FMath::Min(Icon.Height,256);TArray<FColor> Pixels;
        for(int32 Y=0;Y<H;++Y)for(int32 X=0;X<W;++X)Pixels.Add(Icon.Pixels[(Y*Icon.Height/H)*Icon.Width+X*Icon.Width/W]);
        ArtLines.Add(FString::Printf(TEXT("HUDART\t%u\t%d\t%d\t%s"),Id,W,H,*FBase64::Encode(reinterpret_cast<const uint8*>(Pixels.GetData()),Pixels.Num()*4)));
    }
    FFileHelper::SaveStringArrayToFile(ArtLines,*(FPaths::GetPath(Dir)/TEXT("HUDs-art.txt")));
    TArray<FString> BarLines;
    if(!TestTrue(TEXT("Read original HUDs bar records"),FFileHelper::LoadFileToStringArray(BarLines,*(Dir/TEXT("HUDs-bar.txt")))))return false;
    TMap<int32,TSharedPtr<ACEDecalBar::FEntry>> Entries;
    for(const auto& Line:BarLines)ACEDecalBar::Apply(Line,Entries);
    auto Bar=SNew(SStackBox);TArray<int32> Opened;
    ACEDecalBar::Append(*Bar,TEXT("huds"),Entries,[&](int32 Id){Opened.Add(Id);});
    for(int32 Index=0;Index<Bar->NumSlots();++Index)
        StaticCastSharedRef<SButton>(Bar->GetChildren()->GetChildAt(Index)->GetChildren()->GetChildAt(0))->SimulateClick();
    TestTrue(TEXT("Game plugin bar opens original MiniRemote"),Opened.Contains(MIN_int32+1));
    for(const TCHAR* Name:{TEXT("VT MiniRemote"),TEXT("HSM Bar"),TEXT("Game Chat"),TEXT("VIT Comps HUD")})
    {
        FString Json;auto Surface=MakeShared<FACEDecalSurface>();Surface->View=1;
        if(!TestTrue(TEXT("Read original HUD ")+FString(Name),FFileHelper::LoadFileToString(Json,*(Dir/(FString(Name)+TEXT(".json"))))&&Surface->Apply(FBase64::Encode(Json))))return false;
        TArray<FString> Inputs;
        auto Panel=ACEDecalSurface::MakeWidget(Surface,[&](int32 Id,const FString& Event){Inputs.Add(FString::Printf(TEXT("%d\t%s"),Id,*Event));},Art);
        FWidgetRenderer Renderer(false,true);
        auto* Target=FWidgetRenderer::CreateTargetFor(Surface->Size,TF_Bilinear,true);
        for(int32 Draw=0;Draw<3;++Draw)Renderer.DrawWidget(Target,Panel,Surface->Size,.02f);
        TArray<FColor> Pixels;
        if(!TestTrue(TEXT("Capture native ")+FString(Name),Target->GameThread_GetRenderTargetResource()->ReadPixels(Pixels)))return false;
        TestEqual(TEXT("Original authored dimensions"),Pixels.Num(),int32(Surface->Size.X*Surface->Size.Y));
        TArray64<uint8> PNG;FImageUtils::PNGCompressImageArray(int32(Surface->Size.X),int32(Surface->Size.Y),Pixels,PNG);
        FFileHelper::SaveArrayToFile(PNG,*(Dir/(FString(Name)+TEXT("-native.png"))));
        if(FString(Name)==TEXT("VT MiniRemote"))
        {
            TestEqual(TEXT("Retail MiniRemote client size"),Surface->Size,FVector2D(78,96));
            auto Window=SNew(SVirtualWindow).Size(Surface->Size);
            Window->SetContent(Panel);
            FHittestGrid Grid;
            Renderer.DrawWindow(Target,Grid,Window,1.f,Surface->Size,.02f);
            for(const auto& Value:Surface->Data->GetArrayField(TEXT("controls")))
            {
                auto Row=Value->AsObject();const FString Caption=ACEDecalSurface::Str(Row,TEXT("text"));
                const bool Check=ACEDecalSurface::Str(Row,TEXT("kind"))==TEXT("check");
                if(!Check&&Caption!=TEXT("F")&&Caption!=TEXT("CF")&&Caption!=TEXT("FC"))continue;
                const int32 Id=ACEDecalSurface::Num(Row,TEXT("id"));const FName Tag(*FString::Printf(TEXT("Decal.Control.%d"),Id));
                const FVector2D Origin(ACEDecalSurface::Num(Row,TEXT("x")),ACEDecalSurface::Num(Row,TEXT("y")));
                for(int32 Part=0;Part<(Check?2:1);++Part)
                {
                    const auto Hits=Grid.GetBubblePath(Origin+FVector2D(Part?20:6,6),0,false);
                    const auto* Hit=Hits.FindByPredicate([&](const auto& H){return H.Widget->GetTag()==Tag;});
                    if(!TestTrue(Caption+TEXT(" is clickable at its drawn position"),Hit!=nullptr))return false;
                    const int32 Before=Inputs.Num();
                    StaticCastSharedRef<SButton>(Hit->Widget)->SimulateClick();
                    if(!TestTrue(Caption+TEXT(" dispatches exactly its own control"),Inputs.Num()==Before+1&&Inputs.Last()==FString::Printf(TEXT("%d\tclick"),Id)))return false;
                }
            }
            Window->SetContent(SNullWidget::NullWidget);
            FFileHelper::SaveStringArrayToFile(Inputs,*(Dir/TEXT("MiniRemote-native-clicks.txt")));
            auto Cached=SNew(SInvalidationPanel)[Panel];
            TArray<FColor> Marks[3];
            for(int32 Index=0;Index<3;++Index)
            {
                const TCHAR* File=Index==1?TEXT("MiniRemote-combat-on.json"):TEXT("MiniRemote-combat-off.json");
                if(!TestTrue(TEXT("Apply the original MiniRemote checkbox frame"),FFileHelper::LoadFileToString(Json,*(Dir/File))&&Surface->Apply(FBase64::Encode(Json))))return false;
                for(int32 Draw=0;Draw<3;++Draw)Renderer.DrawWidget(Target,Cached,Surface->Size,.02f);
                if(!TestTrue(TEXT("Read the open MiniRemote after the setting changes"),Target->GameThread_GetRenderTargetResource()->ReadPixels(Pixels)))return false;
                for(int32 Y=32;Y<45;++Y)Marks[Index].Append(&Pixels[Y*78],13);
            }
            TestTrue(TEXT("Combat checkbox changes on screen"),Marks[0]!=Marks[1]);
            TestTrue(TEXT("Combat checkbox returns to its original appearance"),Marks[0]==Marks[2]);
        }
    }
    return true;
}
#endif
#endif
