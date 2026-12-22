#include "Mods/ACEDecalSkin.h"
#if PLATFORM_WINDOWS
#include "Mods/ACEPluginStyle.h"
#include "Dat/ACEDatTextureResolver.h"
#include "Misc/Base64.h"
#include "Misc/Compression.h"
#include "Serialization/JsonSerializer.h"
#include "Rendering/DrawElementTypes.h"
#include "Widgets/SLeafWidget.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SGridPanel.h"

namespace
{
using FObject=TSharedPtr<FJsonObject>;
FObject Object(const FObject& R,const TCHAR* Key)
{
    const FObject* Field=nullptr;
    return R&&R->TryGetObjectField(Key,Field)?*Field:nullptr;
}
FLinearColor ReadColor(const FObject& R,const FString& Key,FLinearColor Default)
{
    int32 V;
    if(!R||!R->TryGetNumberField(Key,V))return Default;
    const uint32 C=uint32(V);
    return FLinearColor::FromSRGBColor(FColor(uint8(C>>16),uint8(C>>8),uint8(C),uint8(C>>24)));
}
FVector4f LayerRect(const FObject& O,const TCHAR* Field,FVector4f Default)
{
    const TArray<TSharedPtr<FJsonValue>>* A=nullptr;
    if(!O->TryGetArrayField(Field,A)||A->Num()!=4)return Default;
    for(int I=0;I<4;++I)
    {
        double N;
        if(!(*A)[I]->TryGetNumber(N)||!FMath::IsFinite(N))return Default;
        Default[I]=float(FMath::Clamp(N,-8192.,8192.));
    }
    return Default;
}
struct FLayer
{
    FVector4f Anchors,Offset;
    FSlateBrush Brush;
    TStrongObjectPtr<UTexture2D> LocalImage;
    FLinearColor Tint=FLinearColor::White,End;
    bool Gradient=false;
};
class SFill final : public SLeafWidget
{
public:
    SLATE_BEGIN_ARGS(SFill){} SLATE_END_ARGS()
    void Construct(const FArguments&,TArray<FLayer> In,TSharedRef<FACEPluginStyle> Source)
    {
        Layers=MoveTemp(In);Art=Source;SetVisibility(EVisibility::HitTestInvisible);SetClipping(EWidgetClipping::ClipToBounds);
    }
    FVector2D ComputeDesiredSize(float) const override{return FVector2D::ZeroVector;}
    int32 OnPaint(const FPaintArgs&,const FGeometry& G,const FSlateRect&,FSlateWindowElementList& Out,int32 Z,const FWidgetStyle& Style,bool Enabled) const override
    {
        const FVector2f S(G.GetLocalSize());
        const FLinearColor Tint=Style.GetColorAndOpacityTint();
        if(Tint.A<=0)return Z;
        for(const auto& L:Layers)
        {
            if(L.Tint.A<=0&&(!L.Gradient||L.End.A<=0))continue;
            const FVector2f Pos(S.X*L.Anchors.X+L.Offset.X,S.Y*L.Anchors.Y+L.Offset.Y);
            const FVector2f Size(S.X*L.Anchors.Z+L.Offset.Z,S.Y*L.Anchors.W+L.Offset.W);
            if(Size.X<=0||Size.Y<=0)continue;
            const auto Geometry=G.ToPaintGeometry(Size,FSlateLayoutTransform(Pos));
            const auto Effect=Enabled?ESlateDrawEffect::None:ESlateDrawEffect::DisabledEffect;
            if(L.Gradient)
                FSlateDrawElement::MakeGradient(Out,++Z,Geometry,{FSlateGradientStop(FVector2f(0,0),L.Tint*Tint),FSlateGradientStop(FVector2f(Size.X,0),L.End*Tint)},Orient_Vertical,Effect);
            else FSlateDrawElement::MakeBox(Out,++Z,Geometry,&L.Brush,Effect,L.Tint*Tint);
        }
        return Z;
    }
private:
    TArray<FLayer> Layers;
    TSharedPtr<FACEPluginStyle> Art;
};
}

FACEDecalSkin::FACEDecalSkin(const FString& Wire)
{
    FObject Root;
    if(Wire.IsEmpty()||!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Wire),Root)||!Root)return;
    Root->TryGetStringField(TEXT("name"),Name);
    Values=Object(Root,TEXT("values"));Fills=Object(Root,TEXT("fills"));
    auto Assets=Object(Root,TEXT("images"));
    if(!Assets)return;
    int32 Total=0;
    for(auto& Pair:Assets->Values)
    {
        auto O=Pair.Value->AsObject();int32 W,H;FString Encoded;
        if(!O||!O->TryGetNumberField(TEXT("w"),W)||!O->TryGetNumberField(TEXT("h"),H)||
            W<=0||H<=0||W>512||H>512||Total+W*H>262144||!O->TryGetStringField(TEXT("pixels"),Encoded))continue;
        TArray<uint8> Compressed;
        if(!FBase64::Decode(Encoded,Compressed)||Compressed.IsEmpty())continue;
        TArray<FColor> Pixels;Pixels.SetNumUninitialized(W*H);
        if(!FCompression::UncompressMemory(NAME_Gzip,Pixels.GetData(),W*H*4,Compressed.GetData(),Compressed.Num()))continue;
        Total+=W*H;
        Images.Add(FString(*Pair.Key),TStrongObjectPtr<UTexture2D>(FACEDatTextureResolver::CreateTransientRgbaUi(W,H,Pixels)));
    }
}
int32 FACEDecalSkin::Number(const FString& Key,int32 Default) const
{
    int32 V;return Values&&Values->TryGetNumberField(Key,V)?FMath::Clamp(V,0,256):Default;
}
FString FACEDecalSkin::Text(const FString& Key,const FString& Default) const
{
    FString V;return Values&&Values->TryGetStringField(Key,V)?V:Default;
}
FLinearColor FACEDecalSkin::Ink(const FString& Key,FLinearColor Default) const{return ReadColor(Values,Key,Default);}
bool FACEDecalSkin::HasFill(const FString& Key) const{return Fills&&Fills->HasField(Key);}
FLinearColor FACEDecalSkin::FillColor(const FString& Key,FLinearColor Default) const
{
    const TArray<TSharedPtr<FJsonValue>>* Layers=nullptr;
    if(Fills && Fills->TryGetArrayField(Key,Layers))
        for(const auto& Layer:*Layers)
            if(auto Row=Layer->AsObject();Row && Row->HasField(TEXT("color")))return ReadColor(Row,TEXT("color"),Default);
    return Default;
}
FMargin FACEDecalSkin::Borders(bool Resizable) const
{
    const FString Suffix=Resizable?TEXT("_Size_Resizeable"):TEXT("_Size");
    return FMargin(Number(TEXT("ViewBorderLeft")+Suffix,0),Number(TEXT("ViewBorderTop")+Suffix,0),
        Number(TEXT("ViewBorderRight")+Suffix,0),Number(TEXT("ViewBorderBottom")+Suffix,0));
}
TSharedRef<SWidget> FACEDecalSkin::Frame(TSharedRef<SWidget> Content,TSharedRef<FACEPluginStyle> Art,bool Resizable,TAttribute<bool> HideChrome) const
{
    const auto Edges=Borders(Resizable);
    float Widths[]={Edges.Left,0,Edges.Right};
    float Heights[]={Edges.Top,0,Edges.Bottom};
    const TCHAR* Parts[][3]={{TEXT("ViewCornerUL"),TEXT("ViewBorderTop"),TEXT("ViewCornerUR")},
        {TEXT("ViewBorderLeft"),nullptr,TEXT("ViewBorderRight")},{TEXT("ViewCornerLL"),TEXT("ViewBorderBottom"),TEXT("ViewCornerLR")}};
    auto Grid=SNew(SGridPanel).Visibility(EVisibility::SelfHitTestInvisible).FillColumn(1,1).FillRow(1,1);
    Grid->AddSlot(1,1)[Content];
    // VVS clears these rectangles in ghost mode but keeps the client area in place.
    const auto BorderVisibility=TAttribute<EVisibility>::CreateLambda([HideChrome]{
        return HideChrome.Get(false)?EVisibility::Hidden:EVisibility::HitTestInvisible;
    });
    for(int32 Y=0;Y<3;++Y)
        for(int32 X=0;X<3;++X)
        {
            if(!Parts[Y][X]||(X!=1&&!Widths[X])||(Y!=1&&!Heights[Y]))continue;
            auto Edge=SNew(SBox).Visibility(BorderVisibility)[Fill(Parts[Y][X],Art)];
            if(X!=1)Edge->SetWidthOverride(Widths[X]);
            if(Y!=1)Edge->SetHeightOverride(Heights[Y]);
            Grid->AddSlot(X,Y)[Edge];
        }
    return Grid;
}
TSharedRef<SWidget> FACEDecalSkin::Fill(const FString& Key,TSharedRef<FACEPluginStyle> Art,FLinearColor Default) const
{
    const auto& White=*FCoreStyle::Get().GetBrush("WhiteBrush");
    const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
    TArray<FLayer> Layers;
    if(Fills&&Fills->TryGetArrayField(Key,Rows))
    {
        for(const auto& Item:*Rows)
        {
            auto O=Item->AsObject();if(!O||Layers.Num()>=32)continue;
            FLayer L;
            L.Anchors=LayerRect(O,TEXT("a"),FVector4f(0,0,1,1));L.Offset=LayerRect(O,TEXT("p"),FVector4f(0,0,0,0));L.Brush=White;
            int32 Dat;FString Source;
            if(O->TryGetNumberField(TEXT("dat"),Dat))
            {
                if((Dat>>24)!=6)continue;
                auto* Brush=Art->Image(Dat);
                if(!Brush||!Brush->GetResourceObject())continue;
                L.Brush=*Brush;
            }
            else if(O->TryGetStringField(TEXT("image"),Source))
            {
                auto* T=Images.Find(Source);if(!T||!T->IsValid())continue;
                L.LocalImage=*T;L.Brush.SetResourceObject(T->Get());L.Brush.ImageSize=FVector2D((*T)->GetSizeX(),(*T)->GetSizeY());
            }
            L.Tint=ReadColor(O,TEXT("color"),FLinearColor::White);
            L.Gradient=O->HasField(TEXT("end"));L.End=ReadColor(O,TEXT("end"),L.Tint);
            bool Tile=false;O->TryGetBoolField(TEXT("tile"),Tile);
            L.Brush.Tiling=Tile?ESlateBrushTileType::Both:ESlateBrushTileType::NoTile;
            const auto Crop=LayerRect(O,TEXT("crop"),FVector4f(0,0,0,0));
            if(Crop.Z>0&&Crop.W>0&&L.Brush.ImageSize.X>0&&L.Brush.ImageSize.Y>0)
            {
                FVector2f Dim(L.Brush.ImageSize);
                L.Brush.SetUVRegion(FBox2f(FVector2f(Crop.X,Crop.Y)/Dim,FVector2f(Crop.X+Crop.Z,Crop.Y+Crop.W)/Dim));
                L.Brush.ImageSize=FVector2D(Crop.Z,Crop.W);
            }
            Layers.Add(MoveTemp(L));
        }
    }
    if(Layers.IsEmpty()&&(!Rows||!Rows->IsEmpty())&&Default.A>0)
    {
        FLayer L;L.Brush=White;L.Tint=Default;L.Anchors=FVector4f(0,0,1,1);L.Offset=FVector4f(0,0,0,0);Layers.Add(L);
    }
    return SNew(SFill,MoveTemp(Layers),Art);
}
#endif
