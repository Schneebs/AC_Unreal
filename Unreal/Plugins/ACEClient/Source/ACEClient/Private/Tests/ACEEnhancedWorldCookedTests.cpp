#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "ACEDatSubsystem.h"
#include "Engine/GameInstance.h"
#include "Engine/Texture.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpressionTextureBase.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"

// Enhanced-world features run in cooked builds only if every parent they request
// is in the bake list and saved under the name the cooked loader asks for.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEEnhancedWorldCookedParentsTest, "ACE.EnhancedWorld.CookedParents",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FACEEnhancedWorldCookedParentsTest::RunTest(const FString&)
{
	TStrongObjectPtr<UGameInstance> Instance(NewObject<UGameInstance>());
	TStrongObjectPtr<UACEDatSubsystem> Dat(NewObject<UACEDatSubsystem>(Instance.Get()));
	const TArray<FString>& Names = UACEDatSubsystem::GetEnhancedWorldMaterialNames();
	const TArray<UMaterialInterface*> Enhanced = Dat->GetEnhancedWorldMaterialParents();
	const TArray<UMaterialInterface*> All = Dat->GetRuntimeMaterialParents();
	TestEqual(TEXT("One saved name per Enhanced-world parent"), Enhanced.Num(), Names.Num());
	for (UMaterialInterface* Parent : Enhanced)
	{
		if (!TestNotNull(TEXT("Enhanced-world parent built"), Parent)) continue;
		const FString Name = Parent->GetName();
		TestTrue(Name + TEXT(" has a stable saved name"), Names.Contains(Name));
		TestTrue(Name + TEXT(" is in the cook list"), All.Contains(Parent));
	}
	for (const FString& Name : Names)
	{
		const FString Path = FString::Printf(TEXT("/Game/ACE/RuntimeMaterials/%s.%s"), *Name, *Name);
		const UMaterial* Saved = LoadObject<UMaterial>(nullptr, *Path, nullptr, LOAD_NoWarn);
		if (!TestNotNull(Name + TEXT(" is baked (run ACEPrepareRuntimeMaterials)"), Saved)) continue;
#if WITH_EDITORONLY_DATA
		for (UMaterialExpression* Expression : Saved->GetExpressions())
			if (const auto* Sample = Cast<UMaterialExpressionTextureBase>(Expression); Sample && Sample->Texture)
				TestTrue(Name + TEXT(" references only saved textures"), Sample->Texture->GetOutermost() != GetTransientPackage());
#endif
	}
	if (TestTrue(TEXT("Enhanced ground parent listed"), Names.Contains(TEXT("M_ACELandGround_v45"))))
	{
		const UMaterial* Saved = LoadObject<UMaterial>(nullptr, TEXT("/Game/ACE/RuntimeMaterials/M_ACELandGround_v45.M_ACELandGround_v45"), nullptr, LOAD_NoWarn);
		UTexture* Value = nullptr;
		float Amount = -1.f;
		TestTrue(TEXT("Cooked ground parent takes per-PCode weights and runtime strokes"), Saved &&
			Saved->GetTextureParameterValue(FMaterialParameterInfo(TEXT("OutdoorGroundWeights")), Value) &&
			Saved->GetTextureParameterValue(FMaterialParameterInfo(TEXT("MeadowGrassStrokes")), Value) &&
			Saved->GetScalarParameterValue(FMaterialParameterInfo(TEXT("OutdoorGroundStudy")), Amount));
	}
	for (const TCHAR* Name : {TEXT("M_ACETreeOutdoorStudy"), TEXT("M_ACECanopyOutdoorStudy")})
	{
		const UMaterial* Saved = LoadObject<UMaterial>(nullptr, *FString::Printf(TEXT("/Game/ACE/RuntimeMaterials/%s.%s"), Name, Name), nullptr, LOAD_NoWarn);
		float Amount = -1.f;
		TestTrue(FString(Name) + TEXT(" is listed and takes the per-instance study amount"), Names.Contains(Name) && Saved &&
			Saved->GetScalarParameterValue(FMaterialParameterInfo(TEXT("OutdoorStudy")), Amount));
	}
	if (const UMaterial* Meadow = LoadObject<UMaterial>(nullptr, TEXT("/Game/ACE/RuntimeMaterials/M_ACEOutdoorCoverMeadow_v1.M_ACEOutdoorCoverMeadow_v1"), nullptr, LOAD_NoWarn))
	{
		UTexture* Value = nullptr;
		TestTrue(TEXT("Cooked meadow cover parent takes the generated grain"),
			Meadow->GetTextureParameterValue(FMaterialParameterInfo(TEXT("MeadowGrain")), Value));
	}
	return true;
}
#endif
