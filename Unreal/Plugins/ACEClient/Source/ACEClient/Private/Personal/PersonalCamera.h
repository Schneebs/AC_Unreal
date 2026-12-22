#pragma once

#include "CoreMinimal.h"

class USpringArmComponent;

/** Camera preferences: remembered zoom, adjustable height, optional free zoom and saved pitch. */
namespace PersonalCamera
{
	/** With Free Camera Restriction on: same zoom-out limit at every angle. Retail allows 450 only straight above. */
	constexpr float MaxDistanceAc = 450.f;
	constexpr float MinDistanceAc = 0.5f;
	constexpr float MinPitch = -89.f;
	constexpr float MaxPitch = 20.f;
	/** Seconds the camera must stay unchanged before its position is saved. */
	constexpr float SaveDelaySeconds = 1.f;

	/** Option rows (check boxes, off by default). */
	constexpr const TCHAR* SaveKey = TEXT("PersonalCameraSave");
	constexpr const TCHAR* FreeKey = TEXT("PersonalCameraFree");

	/** Save Camera Position: also keep pitch between sessions. Zoom is always saved. */
	bool SavePosition();
	/** Free Camera Restriction: one zoom-out limit at every angle. */
	bool FreeZoom();

	/** Orbit pivot height above the feet, in AC units. First person keeps retail's height. */
	float PivotHeightAc(bool bInHead);

	/** Zoom-out limit: 450 units with Free Camera Restriction, else retail's limit for this angle. */
	float MaxArmLength(const FRotator& Rotation, float ScaleCm);

	/** Apply saved zoom after the login reset, and pitch when Save Camera Position is on. */
	void Restore(USpringArmComponent* Boom, float& UserArmLength, float ScaleCm);

	/** Save the requested distance after input settles; optionally save pitch too. */
	void Update(const USpringArmComponent* Boom, float UserArmLength, float ScaleCm, bool bSpecialView, float DeltaSeconds);

	/** Commit pending changes before logout/shutdown, even during the save delay. */
	void Flush();
}
