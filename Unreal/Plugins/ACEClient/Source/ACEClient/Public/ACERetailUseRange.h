#pragma once

#include "CoreMinimal.h"

namespace ACERetailUseRange
{
	// MoveToManager::BeginMoveForward / CheckProgressMade / HandleUpdateTarget.
	// Track a walking leg, independent of time spent turning or waiting for UseDone.
	struct FApproachProgress
	{
		FVector Target = FVector::ZeroVector;
		double Elapsed = 0.;
		double SampleTime = 0.;
		double LastProgressTime = 0.;
		float StartDistance = 0.f;
		float SampleDistance = 0.f;
		bool bStarted = false;

		bool IsStalled(const FVector& TargetLocation, float RemainingAc, float DeltaSeconds)
		{
			// The signed distance to the requested boundary decreases in magnitude
			// both when closing and when retreating to min_distance.
			const float Distance = FMath::Abs(RemainingAc);
			if (!bStarted || !Target.Equals(TargetLocation))
			{
				bStarted = true;
				Target = TargetLocation;
				Elapsed = SampleTime = LastProgressTime = 0.;
				StartDistance = SampleDistance = Distance;
				return false;
			}
			Elapsed += DeltaSeconds;
			const double Window = Elapsed - SampleTime;
			// A failed interval stays open. A single frame of collision jitter
			// can't reset it, but a real recovery can still satisfy the average.
			if (Window > 1. && SampleDistance - Distance >= .25 * Window)
			{
				SampleDistance = Distance;
				SampleTime = Elapsed;
				if (StartDistance - Distance >= .25 * Elapsed) LastProgressTime = Elapsed;
			}
			// Retain the client's existing blocked-walk timeout. Retail exposes
			// failed samples separately from the move's displacement limit.
			return Elapsed - LastProgressTime >= 2.5;
		}
	};

	// StickyManager::adjust_offset uses a horizontal offset, 0.3m edge spacing,
	// and five times the maximum movement speed (15m/s without a motion table).
	inline FVector StickyOffset(const FVector& ToTarget, float CombinedRadiusCm, float RunRate, float Seconds, float WorldScale)
	{
		const float Gap = ToTarget.Size2D() - CombinedRadiusCm - .3f * WorldScale;
		const float Speed = 20.f * RunRate;
		const float Limit = (Speed > .0002f ? Speed : 15.f) * Seconds * WorldScale;
		return ToTarget.GetSafeNormal2D() * FMath::Clamp(Gap, -Limit, Limit);
	}

	// Position::cylinder_distance is deliberately based on the full origin
	// distance (even cylinder_distance_no_z uses XYZ), followed by vertical
	// cylinder separation. Flattening it to XY opens corpses too soon on slopes.
	inline float CylinderDistance(const FVector& SelfOrigin, float SelfRadius, float SelfHeight,
		const FVector& TargetOrigin, float TargetRadius, float TargetHeight)
	{
		const float Reach = FVector::Distance(SelfOrigin, TargetOrigin) - SelfRadius - TargetRadius;
		const float VerticalGap = SelfOrigin.Z <= TargetOrigin.Z
			? TargetOrigin.Z - (SelfOrigin.Z + SelfHeight)
			: SelfOrigin.Z - (TargetOrigin.Z + TargetHeight);
		if (VerticalGap > 0.f && Reach > 0.f) return FMath::Sqrt(VerticalGap * VerticalGap + Reach * Reach);
		if (VerticalGap < 0.f && Reach < 0.f) return -FMath::Sqrt(VerticalGap * VerticalGap + Reach * Reach);
		return Reach;
	}
}
