#pragma once
#include "CoreMinimal.h"
#include "ACETypes.h"

namespace ACERadarVisuals
{
    // CPlayerSystem::GetRadarRadius / SmartBox::is_player_outside. Selection
    // uses this same planar range, even if an object remains in the cache.
    inline float RangeAc(uint32 PlayerCell)
    {
        return (PlayerCell & 0xFFFFu) < 0x100u ? 75.f : 25.f;
    }

    // ACCWeenieObject::InqShowableOnRadar checks the behavior byte, not
    // blip color or item type. The three display modes all admit selection.
    inline bool HasRadarBehavior(const FACEWorldObject& Object)
    {
        return Object.RadarBehavior == ACERadarBehavior::ShowMovement
            || Object.RadarBehavior == ACERadarBehavior::ShowAttacking
            || Object.RadarBehavior == ACERadarBehavior::ShowAlways;
    }

    inline bool CanShowBlip(const FACEWorldObject& Object, int32 SelfGuid)
    {
        return Object.Guid && Object.Guid != SelfGuid && HasRadarBehavior(Object)
            && Object.bHasPosition && Object.Position.IsValid() && !Object.bDying
            && !Object.ParentGuid && !Object.ContainerId && !Object.WielderId
            && !Object.IsHiddenAdmin() && !Object.IsCloaked() && !Object.IsUiHidden();
    }

    // gmRadarUI reserves a one-meter rim. SelectNext uses the full radius.
    inline bool InsideBlipRange(double PlanarDistanceSquared, float Range)
    {
        return PlanarDistanceSquared < FMath::Square(Range - 1.f);
    }

    // VividTargetIndicator::OnDraw puts each 12px corner OUTSIDE the projected
    // selection sphere. Clamp the corner origins, not the object's bounds.
    inline FBox2D SelectionFrame(FVector2D Min, FVector2D Max, FVector2D View, FVector2D Scale)
    {
        const FVector2D Corner = FVector2D(12,12)*Scale, Margin = FVector2D(8,8)*Scale;
        const FVector2D Limit = View-Corner-Margin;
        FVector2D First = Min-Corner, Last = Max;
        First.X = FMath::Clamp(First.X, Margin.X, FMath::Max(Margin.X, Limit.X-Corner.X));
        First.Y = FMath::Clamp(First.Y, Margin.Y, FMath::Max(Margin.Y, Limit.Y-Corner.Y));
        Last.X = FMath::Clamp(Last.X, Margin.X+Corner.X, FMath::Max(Margin.X+Corner.X, Limit.X));
        Last.Y = FMath::Clamp(Last.Y, Margin.Y+Corner.Y, FMath::Max(Margin.Y+Corner.Y, Limit.Y));
        return FBox2D(First, Last+Corner);
    }

    // gmRadarUI::DrawPoint/DrawEdges/DrawCorners/DrawSelected paint pixels,
    // not DAT sprites. Retain those masks inside a common seven-pixel canvas.
    inline bool Pixel(int32 Shape, bool Selected, int32 X, int32 Y)
    {
        const int32 AX=FMath::Abs(X), AY=FMath::Abs(Y);
        if (Selected && ((AX==3 && AY<=2) || (AY==3 && AX<=2))) return true;
        const bool Center=AX==0 && AY==0, Edges=AX+AY==1, Corners=AX==1 && AY==1;
        switch (Shape)
        {
        case 1: return Center;
        case 2: return Edges || Corners;
        case 3: return Center || Corners;
        case 4: return Center || Edges;
        case 5: return Center || (Y==1 && AX<=1);
        case 6: return Center || (Y==-1 && AX<=1);
        case 7: return Center || Edges || Corners;
        case 8: return Edges; // player: hollow green diamond
        default: return false;
        }
    }

    // VividTargetIndicator's eight compass images, clockwise from screen-up.
    inline uint32 ArrowEnum(FVector2D Direction)
    {
        const double Degrees=FMath::RadiansToDegrees(FMath::Atan2(Direction.X,-Direction.Y));
        const int32 Octant=(FMath::RoundToInt(Degrees/45.)+8)%8;
        constexpr uint32 Images[]={6,7,9,12,11,10,8,5};
        return Images[Octant];
    }
    inline FVector2D EdgePosition(FVector2D Direction, FVector2D ViewSize, FVector2D ImageSize)
    {
        if (Direction.IsNearlyZero()) Direction=FVector2D(0,1);
        const FVector2D Half=(ViewSize-ImageSize)*.5-FVector2D(8,8);
        const double T=FMath::Min(FMath::Max(0.,Half.X)/FMath::Max(.00001,FMath::Abs(Direction.X)),
            FMath::Max(0.,Half.Y)/FMath::Max(.00001,FMath::Abs(Direction.Y)));
        return ViewSize*.5+Direction*T-ImageSize*.5;
    }
}
