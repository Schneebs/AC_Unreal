#pragma once

#include "CoreMinimal.h"
#include "Misc/CommandLine.h"

namespace ACEOutdoorStudy
{
	inline constexpr uint32 TreeSetup = 0x02000258u; // Stock Hoshino tree.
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
		return bEnabled;
	}

	inline bool IsWaterDepthStudy()
	{
		static const bool bEnabled = FParse::Param(FCommandLine::Get(), TEXT("ACEWaterDepthStudy"));
		return bEnabled;
	}

	inline bool IsWaterStudy() { return IsWaterDepthStudy() || IsFauxWaterStudy(); }
	inline uint32 WaterBlock() { return IsWaterDepthStudy() ? WaterDepthBlock : FauxWaterBlock; }

	inline bool IsGroundStudy()
	{
		static const bool bEnabled = FParse::Param(FCommandLine::Get(), TEXT("ACEOutdoorGroundStudy"));
		return bEnabled;
	}

	inline bool IsTreeRefinement()
	{
		static const bool bEnabled = FParse::Param(FCommandLine::Get(), TEXT("ACEOutdoorTreeRefinement"));
		return bEnabled;
	}

	inline bool RefinesTree(uint32 Setup, uint32 Landblock)
	{
		return IsTreeRefinement() && Setup == TreeSetup && Landblock == 0xA1A30000u;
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
