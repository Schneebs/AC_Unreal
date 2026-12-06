#pragma once

#include "CoreMinimal.h"
#include "ACEVisualStyle.h"
#include "Misc/CommandLine.h"

namespace ACEOutdoorStudy
{
	inline constexpr uint32 TreeSetup = 0x02000258u; // Stock Hoshino tree.
	inline constexpr uint32 BroadleafSetup = 0x02000246u;
	inline constexpr uint32 TreeStudyBlock = 0xA1A30000u;
	inline constexpr uint32 DefaultBlock = 0x4BE30000u;
	inline constexpr uint32 FauxWaterBlock = 0x0D070000u;
	inline constexpr uint32 WaterDepthBlock = 0x10340000u;
	inline constexpr int32 WaterMaskSize = 128;
	inline constexpr const TCHAR* FootstepParameters[] = {
		TEXT("WaterFootstep0"), TEXT("WaterFootstep1"), TEXT("WaterFootstep2"), TEXT("WaterFootstep3")
	};

	inline bool IsFauxWaterStudy()
	{
		static const bool bEnabled = FParse::Param(FCommandLine::Get(), TEXT("ACEFauxWaterStudy"));
		return ACERuntimeOptions::CustomVisualsActive() && bEnabled;
	}

	inline bool IsWaterDepthStudy()
	{
		static const bool bEnabled = FParse::Param(FCommandLine::Get(), TEXT("ACEWaterDepthStudy"));
		return ACERuntimeOptions::CustomVisualsActive() && (bEnabled || ACERuntimeOptions::EnhancedWater());
	}

	inline bool IsWaterStudy() { return IsWaterDepthStudy() || IsFauxWaterStudy(); }
	inline uint32 WaterBlock() { return IsWaterDepthStudy() ? WaterDepthBlock : FauxWaterBlock; }

	inline bool IsGroundStudy()
	{
		static const bool bEnabled = FParse::Param(FCommandLine::Get(), TEXT("ACEOutdoorGroundStudy"));
		return ACERuntimeOptions::CustomVisualsActive() && (bEnabled || ACERuntimeOptions::EnhancedOutdoorGround());
	}

	inline bool IsTreeRefinement()
	{
		static const bool bEnabled = FParse::Param(FCommandLine::Get(), TEXT("ACEOutdoorTreeRefinement"));
		return ACERuntimeOptions::CustomVisualsActive() && (bEnabled || ACERuntimeOptions::EnhancedTrees());
	}

	struct FConiferProfile
	{
		double WidthScale;
		double CrownBase;
		double CrownTop;
		FLinearColor NeedleTint;
	};

	// Match the extent and foliage palette of the authored parts. The last
	// setup shares the rust-colored parts with a 1.75x authored default scale.
	inline const FConiferProfile* ConiferProfile(uint32 Setup)
	{
		static const FConiferProfile Sapling{.29, 1.02, 6.08, {1.04f, .91f, .92f}};
		static const FConiferProfile Pilot{1., 4.15, 22.22, FLinearColor::White};
		static const FConiferProfile GreenPine{.84, 4.62, 32.0, {.85f, 1.01f, .87f}};
		static const FConiferProfile BluePine{.84, 2.22, 29.6, {.68f, .94f, 1.27f}};
		static const FConiferProfile RustPine{.84, 4.62, 32.0, {1.30f, .78f, .65f}};
		static const FConiferProfile TallRustPine{.84 * 1.75, 4.62 * 1.75, 56., RustPine.NeedleTint};
		switch (Setup)
		{
		case 0x02000257u: return &Sapling;
		case TreeSetup: return &Pilot;
		case 0x020002D3u: return &GreenPine;
		case 0x020002D8u: return &BluePine;
		case 0x020002D9u: return &RustPine;
		case 0x020002DAu: return &TallRustPine;
		default: return nullptr;
		}
	}

	inline bool RefinesTree(uint32 Setup, uint32 Landblock)
	{
		return IsTreeRefinement() &&
			FMath::Abs(int32(Landblock >> 24) - int32(TreeStudyBlock >> 24)) <= 1 &&
			FMath::Abs(int32((Landblock >> 16) & 0xFF) - int32((TreeStudyBlock >> 16) & 0xFF)) <= 1 &&
			// The broadleaf is drawn everywhere by ACEOutdoorBroadleaf's shared canopy.
			ConiferProfile(Setup);
	}

	inline uint32 Block()
	{
		static const uint32 Value = []
		{
			FString Hex;
			if (FParse::Value(FCommandLine::Get(), TEXT("ACEOutdoorStudyBlock="), Hex) && Hex.Len() == 4)
			{
				const uint32 Parsed = FCString::Strtoui64(*Hex, nullptr, 16);
				if (Parsed > 0 && Parsed <= 0xFFFF) return Parsed << 16;
			}
			return DefaultBlock;
		}();
		return Value;
	}

	inline FLinearColor Region(uint32 Id)
	{
		return FLinearColor(-(float(Id >> 24) + .5f) * 19200.f,
			(float((Id >> 16) & 255u) + .5f) * 19200.f, 28500.f, 0.f);
	}
}
