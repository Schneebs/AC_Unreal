#pragma once
#include "CoreMinimal.h"

namespace ACEStreamingBudget
{
    // Sample on the existing DAT maintenance tick. Hold the smaller budgets
    // through short recoveries so that cache churn does not amplify paging.
    struct FTexturePressure
    {
        bool bConstrained = false;
        double RecoveryStart = -1.;

        void Sample(uint64 TotalPhysical, uint64 AvailablePhysical, uint64 CommitHeadroom, double Now)
        {
            const uint64 Low = FMath::Clamp<uint64>(TotalPhysical / 16, 512ull << 20, 4ull << 30);
            if (AvailablePhysical < Low || CommitHeadroom < (1ull << 30))
                bConstrained = true;
            if (!bConstrained || AvailablePhysical < Low + Low / 2 || CommitHeadroom < (2ull << 30))
                RecoveryStart = -1.;
            else if (RecoveryStart < 0.)
                RecoveryStart = Now;
            else if (Now - RecoveryStart >= 10.)
                bConstrained = false;
        }

        int32 TextureCount() const { return bConstrained ? 512 : 1024; }
        int64 TextureBytes() const { return bConstrained ? 192ll << 20 : 768ll << 20; }
        int32 AppearanceCount() const { return bConstrained ? 192 : 384; }
        int64 AppearanceBytes() const { return bConstrained ? 24ll << 20 : 64ll << 20; }
    };

    // Full-resolution uncompressed blends are much larger than retail's old
    // managed textures. Bound native Quest residency, including the unload ring.
    // PC clients retain the retail terrain range. Source resolution is unchanged.
    inline int32 TerrainRadius(int32 Requested, bool NativeQuest = PLATFORM_ANDROID)
    {
        return FMath::Clamp(Requested,0,NativeQuest ? 3 : MAX_int32);
    }

    inline int32 EnvCellWorkers(bool NativeQuest = PLATFORM_ANDROID)
    {
        // Each worker unpacks its own Environment and BSP trees. A long queue
        // should not increase peak memory precisely when streaming is busiest.
        return NativeQuest ? 2 : 4;
    }
}
