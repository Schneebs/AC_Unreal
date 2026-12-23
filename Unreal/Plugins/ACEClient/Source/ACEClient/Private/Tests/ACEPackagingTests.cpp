#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "ACEDatSubsystem.h"
#include "Engine/GameInstance.h"
#include "Materials/Material.h"
#include "Materials/MaterialParameterCollection.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "MaterialShared.h"
#include "ShaderCompiler.h"
#include "UObject/StrongObjectPtr.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEPackagingMaterialsTest, "ACE.Packaging.Materials",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FACEPackagingMaterialsTest::RunTest(const FString& Parameters)
{
	TStrongObjectPtr<UGameInstance> Instance(NewObject<UGameInstance>());
	TStrongObjectPtr<UACEDatSubsystem> Dat(NewObject<UACEDatSubsystem>(Instance.Get()));
	const auto Parents = Dat->GetRuntimeMaterialParents();
	TestEqual(TEXT("Complete world/UI/filtered VR widget/pointer/particle/sky/comfort and vegetation shader set"), Parents.Num(), 50);
	TestTrue(TEXT("Ground glows have a dedicated additive parent"), Parents.ContainsByPredicate([](const UMaterialInterface* Parent)
	{
		return Parent && Parent->GetName() == TEXT("M_ACEGroundGlow_v1") && Parent->GetBlendMode() == BLEND_Additive;
	}));
	const auto* WorldLighting = LoadObject<UMaterialParameterCollection>(nullptr,
		TEXT("/Game/ACE/RuntimeMaterials/MPC_ACEWorldFog_v2.MPC_ACEWorldFog_v2"));
	if (!TestNotNull(TEXT("Cookable world lighting collection"), WorldLighting)) return false;
	for (const TCHAR* Parameter : {TEXT("ClassicOverworld"), TEXT("ClassicSunVector"), TEXT("ClassicSunColor"),
		TEXT("ClassicLandAmbient"), TEXT("ClassicObjectAmbient")})
		TestTrue(Parameter, WorldLighting->GetParameterId(Parameter).IsValid());
	for (const TCHAR* Name : {TEXT("M_ACELegionsGrass_v1"),TEXT("M_ACELandLit_v45"),TEXT("M_ACELegionsSkyAdd_v2"),TEXT("M_ACELegionsSkyAlpha_v1"),TEXT("M_ACESkyColorFill_v8"),
		TEXT("M_ACEFarScenery_v1_0"),TEXT("M_ACEFarScenery_v1_1"),TEXT("M_ACEFarScenery_v1_2"),
		TEXT("M_ACEFarScenery_v1_3"),TEXT("M_ACEFarScenery_v1_4"),TEXT("M_ACEFarScenery_v1_5"),TEXT("M_ACELegionsLeaves_v1")})
		TestTrue(Name,Parents.ContainsByPredicate([Name](const UMaterialInterface* Parent)
		{
			return Parent && Parent->GetName()==Name;
		}));
	const auto* Grass = LoadObject<UMaterialInterface>(nullptr,TEXT("/Game/ACE/RuntimeMaterials/M_ACELegionsGrass_v1.M_ACELegionsGrass_v1"));
	if (TestNotNull(TEXT("Cookable grass material"),Grass))
	{
		FLinearColor Default;
		TestTrue(TEXT("Cookable grass supports walking contact and range fade"),Grass->GetBlendMode()==BLEND_Masked &&
			Grass->GetVectorParameterValue(TEXT("GrassContact"),Default) && Grass->GetVectorParameterValue(TEXT("GrassTrail"),Default) &&
			Grass->GetVectorParameterValue(TEXT("GrassView"),Default));
	}
	for (const TCHAR* Name : {TEXT("M_ACELegionsLeaves_v1"), TEXT("M_ACEFarScenery_v1_5")})
	{
		const FString Path = FString::Printf(TEXT("/Game/ACE/RuntimeMaterials/%s.%s"), Name, Name);
		const auto* Leaf = LoadObject<UMaterialInterface>(nullptr, *Path);
		TestTrue(FString(Name) + TEXT(" preserves cutout and back-face rendering in the cooked parent"),
			Leaf && Leaf->GetBlendMode() == BLEND_Masked && Leaf->IsTwoSided());
	}
	for (const TCHAR* Name : {TEXT("M_ACEEnvCell_v3"), TEXT("M_ACEEnvCellMasked_v3"),
		TEXT("M_ACEFarScenery_v1_3"), TEXT("M_ACEFarScenery_v1_4")})
	{
		const FString Path = FString::Printf(TEXT("/Game/ACE/RuntimeMaterials/%s.%s"), Name, Name);
		const auto* Room = LoadObject<UMaterialInterface>(nullptr, *Path);
#if WITH_EDITORONLY_DATA
		if (Room) TestTrue(FString(Name) + TEXT(" preserves room depth priority"),
			Room->GetMaterial()->GetEditorOnlyData()->PixelDepthOffset.Expression != nullptr);
#endif
		float Tiling = -1.f;
		UTexture* Image = nullptr;
		TestTrue(FString(Name) + TEXT(" has the optional retail room detail stage"), Room &&
			Room->GetScalarParameterValue(TEXT("RoomDetailTiling"), Tiling) && Tiling == 0.f &&
			Room->GetTextureParameterValue(TEXT("RoomDetailTexture"), Image) && Image);
	}
	for (const TCHAR* Name : {TEXT("M_ACEOutdoorLit_v3"), TEXT("M_ACEOutdoorLitMasked_v3"),
		TEXT("M_ACEFarScenery_v1_0"), TEXT("M_ACEFarScenery_v1_1")})
	{
		const FString Path = FString::Printf(TEXT("/Game/ACE/RuntimeMaterials/%s.%s"), Name, Name);
		const auto* Object = LoadObject<UMaterialInterface>(nullptr, *Path);
#if WITH_EDITORONLY_DATA
		if (Object) TestTrue(FString(Name) + TEXT(" avoids unused room depth work"),
			Object->GetMaterial()->GetEditorOnlyData()->PixelDepthOffset.Expression == nullptr);
#endif
		float Enabled = -1.f;
		UTexture* Lights = nullptr;
		TestTrue(FString(Name) + TEXT(" supports optional classic object lights in cooked builds"), Object &&
			Object->GetScalarParameterValue(TEXT("ClassicObjectLighting"), Enabled) && Enabled == 0.f &&
			Object->GetTextureParameterValue(TEXT("ClassicObjectLights"), Lights) && Lights);
	}
	const auto* Horizon = LoadObject<UMaterialInterface>(nullptr,TEXT("/Game/ACE/RuntimeMaterials/M_ACESkyColorFill_v8.M_ACESkyColorFill_v8"));
	float Falloff = -1.f;
	TestTrue(TEXT("Cookable horizon supports a forecast-dependent fade"), Horizon &&
		Horizon->GetScalarParameterValue(TEXT("HorizonFalloff"),Falloff) && Falloff == 0.f);
	TestTrue(TEXT("World pointer material included"), Parents.ContainsByPredicate([](const UMaterialInterface* Parent)
	{
		return Parent && Parent->GetName() == TEXT("M_ACEVRPointerWorld_v1");
	}));
	TestTrue(TEXT("Overlay pointer material included"), Parents.ContainsByPredicate([](const UMaterialInterface* Parent)
	{
		return Parent && Parent->GetName() == TEXT("M_ACEVRPointerOverlay_v1");
	}));
	if (GShaderCompilingManager) GShaderCompilingManager->FinishAllCompilation();
	for (UMaterialInterface* Parent : Parents)
	{
		if (!TestNotNull(TEXT("Runtime parent loaded"), Parent)) continue;
		const FString Name = Parent->GetName();
		if (Name.Contains(TEXT("OutdoorLit")))
		{
			float Selection=-1.f;
			TestTrue(Name+TEXT(" supports per-object selection without another draw pass"),Parent->GetScalarParameterValue(TEXT("ACESelectionStrength"),Selection));
			TestEqual(Name+TEXT(" is not highlighted by default"),Selection,0.f);
		}
#if !WITH_EDITOR
		TestTrue(Name + TEXT(" is a cooked asset"), Parent->GetPathName().StartsWith(TEXT("/Game/ACE/RuntimeMaterials/")));
		TestFalse(Name + TEXT(" is persistent"), Parent->HasAnyFlags(RF_Transient));
#endif
		const FMaterialResource* Resource = Parent->GetMaterialResource(GMaxRHIShaderPlatform);
		if (!TestNotNull(Name + TEXT(" resource"), Resource)) continue;
		TestNotNull(Name + TEXT(" compiled shader map"), Resource->GetGameThreadShaderMap());
#if WITH_EDITOR
		for (const FString& Error : Resource->GetCompileErrors()) AddError(Name + TEXT(": ") + Error);
#endif
		float Fog = 0;
		if (Parent->GetScalarParameterValue(TEXT("FogAmount"), Fog))
		{
			auto* Mid = UMaterialInstanceDynamic::Create(Parent, Dat.Get());
			Mid->SetScalarParameterValue(TEXT("FogAmount"), .37f);
			TestEqual(Name + TEXT(" runtime fog parameter"), Mid->K2_GetScalarParameterValue(TEXT("FogAmount")), .37f);
		}
	}
	return true;
}
#endif
