#pragma once
#if PLATFORM_WINDOWS
#include "CoreMinimal.h"
#include "Dom/JsonObject.h"

class FACEPluginStyle;
class FACEDecalSkin;
struct FSlateFontInfo;

struct FACEDecalSurface
{
    FString Owner,Title,TitleIcon;
    int32 View=0;
    FVector2D Size=FVector2D(320,240),Position=FVector2D(90,90);
    FVector2D InitialSize=FVector2D::ZeroVector;
    FIntPoint MinimumSize=FIntPoint(1,1),ResizeInput=FIntPoint::ZeroValue;
    TSharedPtr<FJsonObject> Data;
    FString SkinWire;
    TSharedPtr<FACEDecalSkin> Skin;
    uint32 SkinRevision=0;
    FSimpleMulticastDelegate OnFrame;
    uint32 Activation=0;
    bool Resizable=true;
    bool Ghosted=false,ClickThrough=false;
    bool CanMinimize=true,CanAlpha=false,CanGhost=true;
    int32 Priority=0;
    float Opacity=1.f;
    uint32 GhostRevision=0;
    FString ButtonsWire;
    bool Apply(const FString& Encoded);
};
namespace ACEDecalSurface
{
    using FInput=TFunction<void(int32,const FString&)>;
#if WITH_DEV_AUTOMATION_TESTS
    TSharedRef<SWidget> FrameForTest(const FACEDecalSurface& Surface,TSharedRef<SWidget> Content,TAttribute<bool> HideChrome=false);
#endif
    TSharedPtr<SWidget> Artwork(const TSharedRef<FACEPluginStyle>& Style,const FString& Art);
    TSharedRef<SWidget> WindowButtons(const FACEDecalSurface& Surface,FInput Input,const TSharedRef<FACEPluginStyle>& Style);
    FSlateFontInfo TitleFont(const FACEDecalSkin& Skin);
    TSharedRef<SWidget> MakeWidget(TSharedRef<FACEDecalSurface> Surface,FInput Input,TSharedRef<FACEPluginStyle> ArtStyle);
}
#endif
