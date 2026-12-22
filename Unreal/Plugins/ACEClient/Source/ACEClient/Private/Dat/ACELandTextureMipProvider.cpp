#include "Dat/ACELandTextureMipProvider.h"
#include "Dat/ACEDatTextureResolver.h"
#include "Engine/Texture2D.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"

namespace
{
    int32 LandMipCount(int32 W, int32 H)
    {
        int32 Count=1;
        while(W>1 || H>1) { W=FMath::Max(1,W/2); H=FMath::Max(1,H/2); ++Count; }
        return Count;
    }
}

UTexture2D* UACELandTextureMipProvider::CreateTexture(UObject* Outer, FACETerrainBlendCache::FBlendPtr Source)
{
    if (!Source || !Source->IsValid()) return nullptr;
    auto* Texture=UTexture2D::CreateTransient(Source->Width,Source->Height,PF_B8G8R8A8);
    if (!Texture) return nullptr;
    Texture->Rename(nullptr,Outer);
    // Let the World texture group's anisotropic sampler honor Texture Filtering.
    // Forcing trilinear made ground/walls blur at oblique angles even at 16x/4K.
    Texture->SRGB=!Source->IsLayerMask(); Texture->NeverStream=true; Texture->Filter=TF_Default;
    Texture->AddressX=Texture->AddressY=Source->CellsAcross > 1 ? TA_Wrap : TA_Clamp;
    auto* Data=Texture->GetPlatformData(); Data->Mips.Empty();
    int32 W=Source->Width,H=Source->Height;
    for(int32 I=0,Count=LandMipCount(W,H);I<Count;++I)
    {
        auto* Mip=new FTexture2DMipMap(); Mip->SizeX=W; Mip->SizeY=H; Data->Mips.Add(Mip);
        W=FMath::Max(1,W/2); H=FMath::Max(1,H/2);
    }
    auto* Provider=NewObject<UACELandTextureMipProvider>(Texture);
    Provider->BeginMipChain(*Texture, TF_Default);
    Provider->Blend=MoveTemp(Source); Texture->AddAssetUserData(Provider);
    Texture->UpdateResource();
    return Texture;
}

bool UACELandTextureMipProvider::GetInitialMipData(int32 FirstMipToLoad, TArrayView<void*> OutMipData,
    TArrayView<int64> OutMipSize, FStringView)
{
    TRACE_CPUPROFILER_EVENT_SCOPE(ACE_UploadLandMips);
    if (!Blend || !Blend->IsValid() || FirstMipToLoad<0 || FirstMipToLoad>=LandMipCount(Blend->Width,Blend->Height)
        || OutMipData.Num()!=LandMipCount(Blend->Width,Blend->Height)-FirstMipToLoad
        || (OutMipSize.Num()!=0 && OutMipSize.Num()!=OutMipData.Num())) return false;
    // Worker-prepared mips avoid filtering millions of texels on the game thread
    // during portal entry. Decode directly into RHI-owned upload allocations.
    if (!Blend->UploadMips.IsEmpty())
    {
        for (int32 M = 0; M < OutMipData.Num(); ++M)
        {
            const int64 Bytes = Blend->UploadMips[M + FirstMipToLoad].RawBytes;
            void* Upload = FMemory::Malloc(Bytes);
            if (!Blend->CopyMip(M + FirstMipToLoad, Upload, Bytes))
            {
                FMemory::Free(Upload);
                for (int32 I = 0; I < M; ++I) { FMemory::Free(OutMipData[I]); OutMipData[I] = nullptr; if (OutMipSize.Num()) OutMipSize[I] = 0; }
                return false;
            }
            OutMipData[M] = Upload;
            if (OutMipSize.Num()) OutMipSize[M] = Bytes;
        }
        return true;
    }
    // Small synthetic/test sources may arrive unprepared. The provider remains
    // usable after resource recreation; uploads never take ownership of Blend.
    const TArray<FColor>* Pixels=&Blend->Pixels;
    TArray<FColor> Current;
    int32 W=Blend->Width,H=Blend->Height;
    for(int32 M=0,Count=LandMipCount(W,H);M<Count;++M)
    {
        if (M>=FirstMipToLoad)
        {
            const int64 Bytes=int64(W)*H*sizeof(FColor);
            void* Upload=FMemory::Malloc(Bytes); FMemory::Memcpy(Upload,Pixels->GetData(),Bytes);
            OutMipData[M-FirstMipToLoad]=Upload;
            if (OutMipSize.Num()) OutMipSize[M-FirstMipToLoad]=Bytes;
        }
        if (M+1<Count)
        {
            TArray<FColor> Next;
            FACEDatTextureResolver::BuildOpaqueMip(*Pixels,W,H,Next);
            Current=MoveTemp(Next); Pixels=&Current;
            W=FMath::Max(1,W/2); H=FMath::Max(1,H/2);
        }
    }
    return true;
}
