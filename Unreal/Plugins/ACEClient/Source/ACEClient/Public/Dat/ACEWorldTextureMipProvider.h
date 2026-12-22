#pragma once
#include "Engine/TextureAllMipDataProviderFactory.h"
#include "ACEWorldTextureMipProvider.generated.h"

/** Runtime DAT textures are not cooked/streamed assets. Select their uploaded
 * mip range explicitly, retaining lossless CPU data for quality changes. */
UCLASS()
class ACECLIENT_API UACEWorldTextureMipProvider : public UTextureAllMipDataProviderFactory
{
    GENERATED_BODY()
public:
    // Preserve material bindings while switching between the two image DIDs in a retail SurfaceTexture.
    TFunction<bool(UTexture2D&, bool)> ReloadSource;
    bool bUsingClassicSource = false;
    void BeginMipChain(UTexture2D& Texture, TextureFilter Filter);
    void ApplyQuality(UTexture2D& Texture);
    void AddMip(TConstArrayView<FColor> Pixels);
    int64 GetRetainedBytes() const;
    int64 GetRetainedAllocatedBytes() const;
    static void RefreshQuality();
    virtual FStreamableRenderResourceState GetResourcePostInitState(const UTexture* Owner, bool bAllowStreaming) override;
    virtual bool GetInitialMipData(int32 FirstMipToLoad, TArrayView<void*> OutMipData,
        TArrayView<int64> OutMipSize, FStringView DebugContext) override;
private:
    struct FMip { TArray<uint8> Data; int32 Bytes=0; bool Packed=false; };
    TArray<FMip> Mips;
    TextureFilter PreferredFilter = TF_Default;
    int32 UploadedFirstMip=INDEX_NONE;
};
