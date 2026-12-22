#pragma once

#include "CoreMinimal.h"
#include "VR/ACEVRWidgetComponent.h"
#include "Dom/JsonObject.h"
#include "ACEPluginWorldPlate.generated.h"

struct FACEPluginPlateVital
{
    double Current=-1, Maximum=-1, Fraction=-1;
    bool IsKnown() const { return Fraction>=0 || (Current>=0 && Maximum>0); }
    double Ratio() const { return Fraction>=0 ? Fraction : Maximum>0 ? Current/Maximum : 0; }
};
struct FACEPluginPlateEffect { uint32 Spell=0, Icon=0; double Expires=0; };
struct FACEPluginWorldPlate
{
    int32 Id=0, Level=0;
    FString Name, Role;
    FLinearColor Color=FLinearColor(1,.8f,.15f);
    FLinearColor TextColor=FLinearColor::White, BackgroundColor=FLinearColor::Black;
    FLinearColor HealthColor={.65f,.015f,.04f}, StaminaColor={.75f,.5f,0}, ManaColor={0,.35f,.85f};
    bool SelectionOnly=true, Refresh=true;
    // Opacity is applied once to the composed plate, independently of mesh selection tint.
    double Opacity=1, BackgroundOpacity=1, VROpacity=-1, VRBackgroundOpacity=-1;
    double OpacityFor(bool VR) const { return VR && VROpacity>=0 ? VROpacity : Opacity; }
    double BackgroundOpacityFor(bool VR) const { return VR && VRBackgroundOpacity>=0 ? VRBackgroundOpacity : BackgroundOpacity; }
    bool Nametag=false;
    double NameScale=1, TickerScale=1;
    double Scale=1, OffsetX=0, OffsetY=0;
    TOptional<double> VRScale, VROffsetX, VROffsetY;
    double ScaleFor(bool VR) const { return VR && VRScale.IsSet() ? VRScale.GetValue() : Scale; }
    FVector2D OffsetFor(bool VR) const { return {VR && VROffsetX.IsSet()?VROffsetX.GetValue():OffsetX,VR && VROffsetY.IsSet()?VROffsetY.GetValue():OffsetY}; }
    FACEPluginPlateVital Health, Stamina, Mana;
    TArray<FACEPluginPlateEffect> Effects;
    // Original Decal D3DObj icons share the billboard lifecycle, not Lua plate styling.
    FString DecalIcon,DecalOverlay;
    FVector IconScale=FVector::OneVector,AnchorOffset=FVector::ZeroVector;
    float OrbitRadius=0,OrbitPeriod=0,Phase=0;
    bool FaceCamera=true;
};

namespace ACEPluginWorldPlate
{
    inline constexpr int32 MaxPerPlugin=12;
    bool Parse(const TArray<TSharedPtr<FJsonValue>>& Values,TArray<FACEPluginWorldPlate>& Out,FString& Error,double Now);
    FString ObjectType(const struct FACEWorldObject& Object);
}

/** A native world-space billboard: late frame positioning, stereo rendering,
 * no collision, no Lua camera polling, and a bounded transparent render target. */
UCLASS()
class ACECLIENT_API UACEPluginWorldPlateComponent : public UACEVRWidgetComponent
{
    GENERATED_BODY()
public:
    UACEPluginWorldPlateComponent();
    void SetPlate(const FACEPluginWorldPlate& Value,class UACEPluginSubsystem* InHost);
    virtual void TickComponent(float DeltaTime,ELevelTick TickType,FActorComponentTickFunction* TickFunction) override;
    FString PluginId;
    uint32 Revision=MAX_uint32;
    const FACEPluginWorldPlate& GetPlate() const { return Plate; }
private:
    friend class FACEPluginWorldPlateTest;
    void UpdatePresentation(bool VR);
    bool VRPresentation=false;
    FACEPluginWorldPlate Plate;
    TWeakObjectPtr<class UACEPluginSubsystem> Host;
    TSharedPtr<class SACEPluginWorldPlate> Surface;
    int64 LastPaintSecond=0;
    FVector2D LastBody=FVector2D::ZeroVector;
};
