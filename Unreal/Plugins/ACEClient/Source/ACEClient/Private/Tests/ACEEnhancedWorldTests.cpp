#include "Misc/AutomationTest.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/ScopeExit.h"
#include "HAL/IConsoleManager.h"
#include "Blueprint/WidgetTree.h"
#include "Components/CheckBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Components/PanelWidget.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "ACERuntimeOptions.h"
#include "ACEVisualStyle.h"
#include "ACEOutdoorStudy.h"
#include "UI/ACEVideoSettingsWidget.h"

#if WITH_DEV_AUTOMATION_TESTS

// One switch decides whether any enhanced graphic runs. Off must be the stock client.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEEnhancedWorldResolveTest, "ACE.EnhancedWorld.Resolve",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FACEEnhancedWorldResolveTest::RunTest(const FString&)
{
	using ACERuntimeOptions::ResolveEnhancedWorld;
	TestFalse(TEXT("Off by default"), ResolveEnhancedWorld(TEXT(""), false));
	TestTrue(TEXT("The saved option turns it on"), ResolveEnhancedWorld(TEXT(""), true));
	TestTrue(TEXT("-ACEEnhancedWorld forces it on"), ResolveEnhancedWorld(TEXT("-ACEEnhancedWorld"), false));
	TestFalse(TEXT("-ACEStockWorld forces it off"), ResolveEnhancedWorld(TEXT("-ACEStockWorld"), true));
	TestFalse(TEXT("-ACEStockWorld wins over every opt-in"),
		ResolveEnhancedWorld(TEXT("-ACEEnhancedWorld -ACEOutdoorGroundStudy -ACEStockWorld"), true));
	for (const TCHAR* Flag : {TEXT("-ACEOutdoorGroundStudy"), TEXT("-ACEOutdoorTreeRefinement"), TEXT("-ACEWaterDepthStudy"),
		TEXT("-ACEFauxWaterStudy"), TEXT("-ACEFacilityMaterialPilot"), TEXT("-ACEEnhancedMatchingAssets"),
		TEXT("-ACEFacilityDat=C:/Dats"), TEXT("-ACEExpectedVisualStyle=2"), TEXT("-ACEAC2GrassDatDir=C:/AC2")})
		TestTrue(FString::Printf(TEXT("Developer flag %s opts its run in"), Flag), ResolveEnhancedWorld(Flag, false));
	TestFalse(TEXT("Unrelated flags leave it off"), ResolveEnhancedWorld(TEXT("-nullrhi -game -ACEPerfQuit"), false));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEEnhancedWorldStockTest, "ACE.EnhancedWorld.StockWhenOff",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FACEEnhancedWorldStockTest::RunTest(const FString&)
{
	using namespace ACERuntimeOptions;
	if (EnhancedWorld())
	{
		AddInfo(TEXT("Enhanced world is on for this session; run without it (or with -ACEStockWorld) to check the stock path."));
		return true;
	}
	const float Hub = Get(TEXT("EnhancedFacilityHub")), Matching = Get(TEXT("EnhancedMatchingAssets"));
	const float Sky = Get(TEXT("LegionsSky")), Uniform = Get(TEXT("UniformDungeonLighting"));
	ON_SCOPE_EXIT
	{
		Set(TEXT("EnhancedFacilityHub"), Hub); Set(TEXT("EnhancedMatchingAssets"), Matching);
		Set(TEXT("LegionsSky"), Sky); Set(TEXT("UniformDungeonLighting"), Uniform);
		Apply();
	};
	TestEqual(TEXT("The stock client runs the AC1 style"), int32(ActiveVisualStyle()), int32(EVisualStyle::AC1));
	TestFalse(TEXT("No Custom extras"), CustomVisualsActive());
	TestFalse(TEXT("No ground study"), ACEOutdoorStudy::IsGroundStudy());
	TestFalse(TEXT("No tree refinement"), ACEOutdoorStudy::IsTreeRefinement());
	TestFalse(TEXT("No water study"), ACEOutdoorStudy::IsWaterStudy());
	TestFalse(TEXT("No enhanced trees"), EnhancedTrees());
	TestFalse(TEXT("No enhanced water"), EnhancedWater());
	TestFalse(TEXT("No enhanced ground"), EnhancedOutdoorGround());
	TestTrue(TEXT("No AC2 grass"), ActiveLegionsGrassDirectory().IsEmpty());
	Set(TEXT("EnhancedFacilityHub"), 1.f); Set(TEXT("EnhancedMatchingAssets"), 1.f);
	Set(TEXT("UniformDungeonLighting"), 1.f); Set(TEXT("LegionsSky"), 1.f);
	Apply();
	TestFalse(TEXT("A saved Hub choice is ignored"), EnhancedFacilityHub());
	TestFalse(TEXT("A saved matching-assets choice is ignored"), EnhancedMatchingAssets());
	TestTrue(TEXT("Uniform dungeon lighting works as in the stock client"), UniformDungeonLighting());
	TestTrue(TEXT("The imported sky follows the stock option"), LegionsSky());
	Set(TEXT("LegionsSky"), 0.f); Apply();
	TestFalse(TEXT("The imported sky follows the stock option off"), LegionsSky());
	if (auto* C = IConsoleManager::Get().FindConsoleVariable(TEXT("r.Tonemapper.Sharpen")))
		TestEqual(TEXT("No extra sharpening"), C->GetFloat(), 0.f);
	if (auto* C = IConsoleManager::Get().FindConsoleVariable(TEXT("r.AmbientOcclusion.Method")))
		TestFalse(TEXT("AO method is not set by the client"), (C->GetFlags() & ECVF_SetByMask) == ECVF_SetByCode);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEEnhancedWorldOptionTest, "ACE.EnhancedWorld.VideoOption",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FACEEnhancedWorldOptionTest::RunTest(const FString&)
{
	using namespace ACERuntimeOptions;
	UGameInstance* GI = nullptr;
	if (GEngine)
		for (const FWorldContext& Context : GEngine->GetWorldContexts())
			if (Context.OwningGameInstance) { GI = Context.OwningGameInstance; break; }
	if (!GI) { AddInfo(TEXT("No game instance; the Video Options check needs a running game.")); return true; }
	const TCHAR* Section = TEXT("ACE.Presentation");
	int32 World = 0, Style = INDEX_NONE, Ground = 0, Trees = 0, Water = 0;
	const bool bHadTrees = GConfig->GetInt(Section, TEXT("EnhancedTrees"), Trees, GGameUserSettingsIni);
	const bool bHadWater = GConfig->GetInt(Section, TEXT("EnhancedWater"), Water, GGameUserSettingsIni);
	const bool bHadWorld = GConfig->GetInt(Section, TEXT("EnhancedWorld"), World, GGameUserSettingsIni);
	const bool bHadStyle = GConfig->GetInt(Section, TEXT("VisualStyle"), Style, GGameUserSettingsIni);
	const bool bHadGround = GConfig->GetInt(Section, TEXT("EnhancedOutdoorGround"), Ground, GGameUserSettingsIni);
	const float Hub = Get(TEXT("EnhancedFacilityHub")), Matching = Get(TEXT("EnhancedMatchingAssets"));
	const bool bRunning = EnhancedWorld();
	ON_SCOPE_EXIT
	{
		auto Restore = [&](const TCHAR* Key, bool bHad, int32 Value)
		{
			if (bHad) GConfig->SetInt(Section, Key, Value, GGameUserSettingsIni);
			else GConfig->RemoveKey(Section, Key, GGameUserSettingsIni);
		};
		Restore(TEXT("EnhancedWorld"), bHadWorld, World);
		Restore(TEXT("VisualStyle"), bHadStyle, Style);
		Restore(TEXT("EnhancedOutdoorGround"), bHadGround, Ground);
		Restore(TEXT("EnhancedTrees"), bHadTrees, Trees);
		Restore(TEXT("EnhancedWater"), bHadWater, Water);
		Set(TEXT("EnhancedFacilityHub"), Hub); Set(TEXT("EnhancedMatchingAssets"), Matching);
		GConfig->Flush(false, GGameUserSettingsIni);
		Apply();
	};
	GConfig->SetInt(Section, TEXT("EnhancedWorld"), 0, GGameUserSettingsIni);
	GConfig->SetInt(Section, TEXT("EnhancedTrees"), 0, GGameUserSettingsIni);
	GConfig->SetInt(Section, TEXT("EnhancedWater"), 0, GGameUserSettingsIni);
	auto* Video = CreateWidget<UACEVideoSettingsWidget>(GI);
	if (!TestNotNull(TEXT("Opens Video Options"), Video)) return false;
	Video->TakeWidget();
	auto* Check = Cast<UCheckBox>(Video->WidgetTree->FindWidget(TEXT("EnhancedWorld")));
	if (!TestNotNull(TEXT("Video Options has an Enhanced world switch"), Check)) return false;
	TestFalse(TEXT("It shows the saved Off"), Check->IsChecked());
	Check->SetIsChecked(true); Check->OnCheckStateChanged.Broadcast(true);
	TestTrue(TEXT("Ticking saves it"), SavedEnhancedWorld());
	TestEqual(TEXT("Its parts start on under Custom"), int32(SavedVisualStyle()), int32(EVisualStyle::Custom));
	TestTrue(TEXT("Enhanced ground starts on"), SavedEnhancedOutdoorGround());
	TestEqual(TEXT("Enhanced Hub starts on"), Get(TEXT("EnhancedFacilityHub")), 1.f);
	TestEqual(TEXT("Matching assets start on"), Get(TEXT("EnhancedMatchingAssets")), 1.f);
	TestFalse(TEXT("Trees stay off until the player ticks them"), SavedEnhancedTrees());
	TestFalse(TEXT("Water stays off until the player ticks it"), SavedEnhancedWater());
	for (const TCHAR* Part : {TEXT("EnhancedOutdoorGround"), TEXT("EnhancedTrees"), TEXT("EnhancedWater"),
		TEXT("EnhancedFacilityHub"), TEXT("EnhancedMatchingAssets")})
	{
		UWidget* Child = Video->WidgetTree->FindWidget(Part);
		UPanelWidget* Holder = Child ? Child->GetParent() : nullptr;
		auto* Slot = Holder ? Cast<UVerticalBoxSlot>(Holder->Slot) : nullptr;
		if (TestNotNull(FString::Printf(TEXT("Video Options lists %s"), Part), Slot))
			TestEqual(FString::Printf(TEXT("%s sits indented under the switch"), Part), Slot->GetPadding().Left, 16.f);
	}
	if (auto* TreesCheck = Cast<UCheckBox>(Video->WidgetTree->FindWidget(TEXT("EnhancedTrees"))))
	{
		TestEqual(TEXT("Trees can only be picked where they run"), TreesCheck->GetIsEnabled(), EnhancedTreesAndWaterAvailable());
		TestFalse(TEXT("Trees show unticked"), TreesCheck->IsChecked());
		TreesCheck->SetIsChecked(true); TreesCheck->OnCheckStateChanged.Broadcast(true);
		TestTrue(TEXT("Ticking Trees saves it on"), SavedEnhancedTrees());
		TreesCheck->SetIsChecked(false); TreesCheck->OnCheckStateChanged.Broadcast(false);
		TestFalse(TEXT("Unticking Trees saves it off"), SavedEnhancedTrees());
	}
	TestEqual(TEXT("The running session keeps its value until restart"), EnhancedWorld(), bRunning);
	Check->SetIsChecked(false); Check->OnCheckStateChanged.Broadcast(false);
	TestFalse(TEXT("Unticking saves Off"), SavedEnhancedWorld());
	if (auto* HubCheck = Video->WidgetTree->FindWidget(TEXT("EnhancedFacilityHub")))
		TestFalse(TEXT("Its parts grey out while it is off"), HubCheck->GetIsEnabled());
	return true;
}

#endif
