#pragma once
#include "CoreMinimal.h"

namespace ACERetailTurn
{
// A remote key-up can arrive after the local physics pose has reached the
// requested bearing. Keep the pressed direction and cap this frame's travel.
inline float LimitKeyTurn(float Axis, float Heading, float Bearing, float StepDegrees)
{
    if (StepDegrees <= 0.f || Axis == 0.f) return 0.f;
    const float Delta = FMath::FindDeltaAngleDegrees(Heading, Bearing);
    // vTank compares the two possible endpoints with a one-degree tolerance
    // (f9.c). Within half a degree of the opposite heading either key is valid.
    if (180.f - FMath::Abs(Delta) < .5f)
    {
        const float Travel = Axis * Delta < 0.f ? 360.f - FMath::Abs(Delta) : FMath::Abs(Delta);
        return FMath::Sign(Axis) * FMath::Min(FMath::Abs(Axis), Travel / StepDegrees);
    }
    return Axis > 0.f ? FMath::Clamp(Delta / StepDegrees, 0.f, Axis)
                      : FMath::Clamp(Delta / StepDegrees, Axis, 0.f);
}
// MoveToManager::BeginTurnToHeading uses the DAT TurnRight modifier (1.5 rad/s),
// multiplied by MovementParameters.speed. It stops at the requested heading;
// exponential interpolation makes large turns faster and varies with frame rate.
inline FQuat Advance(const FQuat& Current, const FQuat& Desired, float Speed, float Seconds, float RadiansPerSecond = 1.5f)
{
    if (Seconds <= 0.f || Speed <= 0.f) return Current;
    const double Angle = Current.AngularDistance(Desired);
    return Angle <= SMALL_NUMBER ? Desired : FQuat::Slerp(Current, Desired,
        FMath::Min(1., FMath::Abs(double(RadiansPerSecond)) * Speed * Seconds / Angle)).GetNormalized();
}
}
