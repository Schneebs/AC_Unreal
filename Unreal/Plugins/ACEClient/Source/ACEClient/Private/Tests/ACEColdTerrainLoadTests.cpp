#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "Dat/ACELandblockMeshBuilder.h"
#include "Async/ParallelFor.h"
#include "HAL/PlatformMemory.h"
#include "Dat/ACEStreamingBudget.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEShoushiTerrainBudgetTest, "ACE.RetailParity.ShoushiTerrainBudget",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FACEShoushiTerrainBudgetTest::RunTest(const FString&)
{
    FACEDatDatabase Portal, Cell;
    if (!Portal.Open(TEXT("C:/Turbine/Asheron's Call/client_portal.dat"))
        || !Cell.Open(TEXT("C:/Turbine/Asheron's Call/client_cell_1.dat"))) return false;
    // Geometry-only builder measures all palette combinations without allocating
    // gigabytes of textures just to count them. This is the actual crash arrival.
    FACELandblockMeshBuilder Builder(&Portal,&Cell,nullptr);
    TestEqual(TEXT("Desktop retains the full retail range"),ACEStreamingBudget::TerrainRadius(5,false),5);
    TestEqual(TEXT("Native load and unload ranges share the memory cap"),ACEStreamingBudget::TerrainRadius(6,true),3);
    for (int32 R : {1,2,3,4,5})
    {
        TSet<uint32> Codes;
        for (int32 X=-R;X<=R;++X) for (int32 Y=-R;Y<=R;++Y)
        {
            FACEBuiltLandblockMesh Mesh;
            TestTrue(TEXT("Shoushi terrain exists"),Builder.BuildLandblock((uint32(0xDA+X)<<24)|(uint32(0x55+Y)<<16),100,Mesh));
            for (const auto& Section : Mesh.Sections) Codes.Add(Section.PCode);
        }
        AddInfo(FString::Printf(TEXT("Shoushi radius %d: %d unique blends, %.1f MiB BGRA8+mips, %.1f MiB CPU base pixels"),
            R,Codes.Num(),Codes.Num()*16.0/3,Codes.Num()*4.0));
        if (R==ACEStreamingBudget::TerrainRadius(5,true))
            TestTrue(TEXT("Native Shoushi terrain keeps GPU and shared CPU pixels below 2.5 GiB"),Codes.Num()*(16.0/3+4.0)<2560);
    }
    return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEColdTerrainLoadTest, "ACE.RetailParity.ColdTerrainLoad",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FACEColdTerrainLoadTest::RunTest(const FString& Parameters)
{
    FACEDatDatabase Portal, Cell, HighRes;
    const double OpenStart = FPlatformTime::Seconds();
    if (!Portal.Open(TEXT("C:/Turbine/Asheron's Call/client_portal.dat"))
        || !Cell.Open(TEXT("C:/Turbine/Asheron's Call/client_cell_1.dat"))
        || !HighRes.Open(TEXT("C:/Turbine/Asheron's Call/client_highres.dat"))) return false;
    AddInfo(FString::Printf(TEXT("DAT indexing: %.3fs"), FPlatformTime::Seconds()-OpenStart));
    // Two cold login destinations and the volcanic hunt. Build all 121 blocks
    // with the two-worker limit, without a warm disk cache.
    for (uint32 Center : {0x2B120000u, 0x7E650000u, 0x09080000u})
    {
        TArray<uint32> Blocks;
        for (int32 X=-5; X<=5; ++X) for (int32 Y=-5; Y<=5; ++Y)
            Blocks.Add((uint32(int32(Center>>24)+X)<<24) | (uint32(int32((Center>>16)&255)+Y)<<16));
        TSet<uint32> Codes; FCriticalSection Mutex;
        int32 Errors=0, Sections=0;
        uint64 Pixels=0;
        const double Start=FPlatformTime::Seconds();
        auto Blends = MakeShared<FACETerrainBlendCache, ESPMode::ThreadSafe>();
        TArray<FACETerrainBlendCache::FBlendPtr> CenterImages;
        ParallelFor(2,[&](int32 Lane)
        {
            for (int32 I=Lane; I<Blocks.Num(); I+=2)
            {
                FACEDatTextureResolver Textures(&Portal,&HighRes);
                FACELandblockMeshBuilder Builder(&Portal,&Cell,&Textures,Blends);
                FACEBuiltLandblockMesh Mesh;
                const bool Ok=Builder.BuildLandblock(Blocks[I],100,Mesh);
                FScopeLock Lock(&Mutex);
                if (!Ok || !Mesh.bHasHeights || !Mesh.bHasTerrain || Mesh.IsEmpty()) ++Errors;
                for (const auto& Section : Mesh.Sections)
                {
                    ++Sections; Codes.Add(Section.PCode);
                    if (Blocks[I]==Center && Section.SharedBake) CenterImages.Add(Section.SharedBake);
                    Pixels+=Section.GetBakedPixels().Num();
                    if (!Section.HasBakedTexture()) ++Errors;
                }
            }
        });
        TestEqual(TEXT("All visible terrain and textures build"),Errors,0);
        TestTrue(TEXT("Recent blend retention is bounded"),Blends->GetRetainedBytes() <= (128ull << 20));
        AddInfo(FString::Printf(TEXT("ColdTerrain %08X: %.3fs, %d blocks, %d sections, %d unique blends, %.1f MiB pixel output, %.1f MiB process memory"),
            Center,FPlatformTime::Seconds()-Start,Blocks.Num(),Sections,Codes.Num(),Pixels*4.0/(1024*1024),
            FPlatformMemory::GetStats().UsedPhysical/(1024.0*1024.0)));
        const uint64 Initial=Blends->GetRetainedBytes();
        const double TrimStart=FPlatformTime::Seconds();
        Blends->TrySetRetentionBudget(32ull<<20);
        const double TrimMs=(FPlatformTime::Seconds()-TrimStart)*1000.;
        const uint64 Trimmed=Blends->GetRetainedBytes();
        TestTrue(TEXT("Pressure limits retained terrain blends"),Trimmed<=(32ull<<20) && Trimmed<=Initial);
        TestTrue(TEXT("Center block has visible terrain"),!CenterImages.IsEmpty());
        for (const auto& Image : CenterImages)
            TestTrue(TEXT("Visible mip source survives trim"),Image->IsValid() && !Image->CopyBasePixels().IsEmpty());
        AddInfo(FString::Printf(TEXT("Terrain pressure %08X: %.2f to %.2f MiB retained, %d live center sections, %.3f ms trim"),
            Center,Initial/1048576.,Trimmed/1048576.,CenterImages.Num(),TrimMs));
    }
    // Independent raw TexMerge output is the oracle: sharing cannot change pixels,
    // including a road transition, nor the terrain's height/geometry at that blend.
    FACEDatTextureResolver Textures(&Portal,&HighRes);
    FACELandblockMeshBuilder Builder(&Portal,&Cell,&Textures);
    FACEBuiltLandblockMesh Mesh;
    TestTrue(TEXT("Comparison terrain loads"),Builder.BuildLandblock(0x7E650000,100,Mesh));
    for (const auto& Section : Mesh.Sections)
    {
        TArray<FColor> Raw; int32 W=0,H=0;
        TestTrue(TEXT("Raw reference TexMerge bake"),Builder.BakePCode(Section.PCode,Raw,W,H));
        TestTrue(TEXT("Shared pixels exactly match raw TexMerge"),Raw==Section.GetBakedPixels()
            && W==Section.BakeWidth && H==Section.BakeHeight);
    }
    // Concurrent neighboring jobs must neither duplicate the bake nor corrupt it.
    FACETerrainBlendCache Cache(0);
    TArray<FACETerrainBlendCache::FBlendPtr> Held; Held.SetNum(16);
    FThreadSafeCounter Builds;
    auto Build=[&]() -> FACETerrainBlendCache::FBlendPtr
    {
        Builds.Increment();
        auto B=MakeShared<FACETerrainBlend,ESPMode::ThreadSafe>();
        B->Width=1; B->Height=1; B->Pixels={FColor::Red}; return B;
    };
    ParallelFor(16,[&](int32 I) { Held[I]=Cache.GetOrBuild(7,11,Build); });
    TestEqual(TEXT("Concurrent requests bake one immutable result"),Builds.GetValue(),1);
    for (const auto& B:Held) TestTrue(TEXT("Neighbors share the same storage"),B==Held[0]);
    TestEqual(TEXT("Visible users keep data alive without retained cache memory"),Cache.GetRetainedBytes(),uint64(0));
    auto Changed=Cache.GetOrBuild(7,12,Build);
    TestTrue(TEXT("Different DAT version gets different pixels"),Changed!=Held[0]);
    Held.Empty();
    auto Rebuilt=Cache.GetOrBuild(7,11,Build);
    TestEqual(TEXT("Unreferenced evicted data is rebuilt safely"),Builds.GetValue(),3);
    FACETerrainBlendCache Dynamic;
    const auto Visible=Dynamic.GetOrBuild(1,1,Build);
    const uint64 One=Dynamic.GetRetainedBytes();
    TestTrue(TEXT("Fixture retains nonempty blend data"),One>0);
    Dynamic.GetOrBuild(2,1,Build);
    Dynamic.TrySetRetentionBudget(One);
    TestEqual(TEXT("Pressure trims cached terrain immediately"),Dynamic.GetRetainedBytes(),One);
    TestTrue(TEXT("Evicted but visible terrain is reused"),Visible==Dynamic.GetOrBuild(1,1,Build));
    const int32 Before=Builds.GetValue();
    Dynamic.GetOrBuild(2,1,Build);
    TestEqual(TEXT("Most recent terrain stays warm"),Builds.GetValue(),Before);
    Dynamic.GetOrBuild(3,1,Build);
    TestEqual(TEXT("Pressure also limits new terrain"),Dynamic.GetRetainedBytes(),One);
    Dynamic.TrySetRetentionBudget(FACETerrainBlendCache::DefaultBudget);
    TestEqual(TEXT("Recovery does not eagerly refill"),Dynamic.GetRetainedBytes(),One);
    Dynamic.GetOrBuild(4,1,Build);
    TestEqual(TEXT("Recovered cache retains new blends"),Dynamic.GetRetainedBytes(),One*2);
    return !HasAnyErrors();
}
#endif
