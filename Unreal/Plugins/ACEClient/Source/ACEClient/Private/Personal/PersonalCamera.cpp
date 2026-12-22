#include "Personal/PersonalCamera.h"
#include "ACECameraRetail.h"
#include "ACERuntimeOptions.h"
#include "GameFramework/SpringArmComponent.h"
#include "Misc/ConfigCacheIni.h"

namespace PersonalCamera
{
	namespace
	{
		constexpr const TCHAR* Section = TEXT("personal.Camera");
		constexpr const TCHAR* DistanceKey = TEXT("Distance");
		constexpr const TCHAR* PitchKey = TEXT("Pitch");

		// Distance is in AC units so it does not depend on the world scale.
		float SeenDistance = -1.f, SeenPitch = 0.f;
		float SavedDistance = -1.f, SavedPitch = 0.f;
		float QuietSeconds = 0.f;
		bool bSavedPitch = false, bPendingPitch = false;
		FString PendingSettingsFile;

		bool Same(float A, float B) { return FMath::IsNearlyEqual(A, B, .001f); }
	}

	bool SavePosition() { return ACERuntimeOptions::Get(SaveKey) > .5f; }
	bool FreeZoom() { return ACERuntimeOptions::Get(FreeKey) > .5f; }

	float PivotHeightAc(bool bInHead)
	{
		return bInHead ? ACECameraRetail::DefaultPivotZAc : ACERuntimeOptions::Get(TEXT("PersonalCameraHeight"));
	}

	float MaxArmLength(const FRotator& Rotation, float ScaleCm)
	{
		return FreeZoom() ? MaxDistanceAc * ScaleCm : ACECameraRetail::MaximumArmLength(Rotation, ScaleCm);
	}

	void Restore(USpringArmComponent* Boom, float& UserArmLength, float ScaleCm)
	{
		if (!Boom || !FMath::IsFinite(ScaleCm) || ScaleCm <= 0.f) return;
		Flush();
		float Distance = 0.f, Pitch = 0.f;
		const bool bSave = SavePosition();
		if (bSave && GConfig
			&& GConfig->GetFloat(Section, PitchKey, Pitch, GGameUserSettingsIni)
			&& FMath::IsFinite(Pitch))
		{
			FRotator Rotation = Boom->GetRelativeRotation();
			Rotation.Pitch = FMath::Clamp(Pitch, MinPitch, MaxPitch);
			Boom->SetRelativeRotation(Rotation);
		}
		if (GConfig && GConfig->GetFloat(Section, DistanceKey, Distance, GGameUserSettingsIni)
			&& FMath::IsFinite(Distance))
		{
			// Distance is always remembered. As with ordinary orbiting, restoring
			// another pitch must not shorten an already chosen zoom distance.
			UserArmLength = Boom->TargetArmLength = FMath::Clamp(Distance, MinDistanceAc, MaxDistanceAc) * ScaleCm;
		}
		// Start from the current position so a login alone does not write the file.
		SeenDistance = UserArmLength / ScaleCm;
		SeenPitch = Boom->GetRelativeRotation().Pitch;
		SavedDistance = SeenDistance;
		SavedPitch = SeenPitch;
		bSavedPitch = bSave;
		QuietSeconds = 0.f;
	}

	void Update(const USpringArmComponent* Boom, float UserArmLength, float ScaleCm, bool bSpecialView, float DeltaSeconds)
	{
		// First person, look-down and map views are not saved.
		if (bSpecialView) { Flush(); return; }
		if (!Boom || !FMath::IsFinite(ScaleCm) || ScaleCm <= 0.f
			|| !FMath::IsFinite(UserArmLength) || UserArmLength < 0.f || !GConfig) return;
		const float Distance = UserArmLength / ScaleCm;
		const float Pitch = Boom->GetRelativeRotation().Pitch;
		if (!FMath::IsFinite(Distance) || !FMath::IsFinite(Pitch)) return;
		const bool bSave = SavePosition();
		const bool bChanged = !Same(Distance, SeenDistance) || (bSave && !Same(Pitch, SeenPitch));
		SeenDistance = Distance;
		SeenPitch = Pitch;
		if (!bSave) bSavedPitch = false;
		if (Same(Distance, SavedDistance) && (!bSave || (bSavedPitch && Same(Pitch, SavedPitch))))
		{
			PendingSettingsFile.Reset();
			QuietSeconds = 0.f;
			return;
		}
		PendingSettingsFile = GGameUserSettingsIni;
		bPendingPitch = bSave;
		QuietSeconds = bChanged ? 0.f : QuietSeconds + FMath::Max(0.f, DeltaSeconds);
		if (QuietSeconds >= SaveDelaySeconds) Flush();
	}

	void Flush()
	{
		if (!GConfig || PendingSettingsFile.IsEmpty()) return;
		GConfig->SetFloat(Section, DistanceKey, SeenDistance, PendingSettingsFile);
		if (bPendingPitch) GConfig->SetFloat(Section, PitchKey, SeenPitch, PendingSettingsFile);
		GConfig->Flush(false, PendingSettingsFile);
		SavedDistance = SeenDistance;
		SavedPitch = SeenPitch;
		bSavedPitch = bPendingPitch;
		PendingSettingsFile.Reset();
		QuietSeconds = 0.f;
	}
}
