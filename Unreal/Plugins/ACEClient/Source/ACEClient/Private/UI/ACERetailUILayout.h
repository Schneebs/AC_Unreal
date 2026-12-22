#pragma once
#include "CoreMinimal.h"

namespace ACERetailUILayout
{
    struct FWindow { const TCHAR* Tag; const TCHAR* Element; int32 DecalId; };
    // gmGamePlayUI::SaveScreenLayout / LoadScreenLayout (retail 004EA8F0).
    inline constexpr FWindow Windows[] = {
        {TEXT("SBOX"), TEXT("RootGameplay_SmartBox_Field"), 268436634},
        {TEXT("CHAT"), TEXT("RootGameplay_FloatyMainChat_Field"), 268436993},
        {TEXT("FCH1"), TEXT("RootGameplay_FloatyChat1_Field"), 268436741},
        {TEXT("FCH2"), TEXT("RootGameplay_FloatyChat2_Field"), 268436750},
        {TEXT("FCH3"), TEXT("RootGameplay_FloatyChat3_Field"), 268436751},
        {TEXT("FCH4"), TEXT("RootGameplay_FloatyChat4_Field"), 268436752},
        {TEXT("EXAM"), TEXT("RootGameplay_FloatyExamination_Field"), 268436983},
        {TEXT("VITS"), TEXT("RootGameplay_FloatyVitals_Field"), 268436986},
        {TEXT("SVIT"), TEXT("RootGameplay_FloatySideVitals_Field"), 268437205},
        {TEXT("ENVP"), TEXT("RootGameplay_FloatyEnvPanel_Field"), 268436989},
        {TEXT("PANS"), TEXT("RootGameplay_FloatyPanel_Field"), 268436991},
        {TEXT("TBAR"), TEXT("RootGameplay_FloatyToolbar_Field"), 268436995},
        {TEXT("INDI"), TEXT("RootGameplay_FloatyIndicators_Field"), 268437009},
        {TEXT("PBAR"), TEXT("RootGameplay_PowerBar_Field"), 268437011},
        {TEXT("COMB"), TEXT("RootGameplay_FloatyCombatPanel_Field"), 268437173},
        {TEXT("RADA"), TEXT("RootGameplay_Radar_Field"), 268437202}
    };
    struct FRect { FString Tag; int32 X, Y, W, H; };
    bool Parse(const FString& Text, TArray<FRect>& Rects, FString& Error);
    bool NamedFile(const FString& Arguments, FString& Filename, FString& Error);
    FString AutoFile(const FString& Server, const FString& Character, FIntPoint Size);
    bool Save(const FString& Path, const FString& Text, FString& Error);
    bool Load(const FString& Path, FString& Text, FString& Error);
}
