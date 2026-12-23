#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "Dat/ACEDatTextureResolver.h"
#include "Dat/ACEWorldTextureMipProvider.h"
#include "ACEDatSubsystem.h"
#include "Engine/GameInstance.h"
#include "Engine/Texture2D.h"
#include "DeviceProfiles/DeviceProfile.h"
#include "DeviceProfiles/DeviceProfileManager.h"
#include "HAL/IConsoleManager.h"
#include "UObject/StrongObjectPtr.h"
#include "Misc/ScopeExit.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/Material.h"
#include "ACERuntimeOptions.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACETextureBudgetTest, "ACE.Packaging.TextureBudget",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FACETextureBudgetTest::RunTest(const FString& Parameters)
{
	auto* Limit = IConsoleManager::Get().FindConsoleVariable(TEXT("ace.Texture.MaxWorldSize"));
	if (!TestNotNull(TEXT("Runtime texture limit is registered"), Limit)) return false;
	const int32 SavedLimit = Limit->GetInt();
	ON_SCOPE_EXIT { Limit->Set(SavedLimit, ECVF_SetByCode); };
	Limit->Set(512, ECVF_SetByCode);
	TArray<FColor> Pixels; Pixels.Init(FColor(80, 120, 160, 200), 1024 * 512);
	TStrongObjectPtr<UTexture2D> World(FACEDatTextureResolver::CreateTransientRgbaWithMips(1024, 512, Pixels, true));
	if (!TestNotNull(TEXT("Limited texture builds"), World.Get())) return false;
	TestEqual(TEXT("World texture respects the mobile size budget"), World->GetSizeX(), 512);
	TestEqual(TEXT("World texture retains aspect ratio"), World->GetSizeY(), 256);
	TestEqual(TEXT("Reduced world texture keeps the mip chain"), World->GetNumMips(), 10);
	TestEqual(TEXT("Downsizing preserves the World texture group"), World->LODGroup.GetValue(), TEXTUREGROUP_World);
	TestEqual(TEXT("Downsizing retains device-profile filtering"), World->Filter.GetValue(), TF_Default);
	const auto* Profile = UDeviceProfileManager::Get().GetActiveProfile();
	if (!TestNotNull(TEXT("Active texture device profile"), Profile)) return false;
	TestEqual(TEXT("Reduced textures use the active World sampler"),
		int32(Profile->GetSamplerFilter(World.Get())), int32(Profile->GetSamplerFilter(TEXTUREGROUP_World)));
	TStrongObjectPtr<UTexture2D> UI(FACEDatTextureResolver::CreateTransientRgbaWithMips(1024, 512, Pixels, true,
		TA_Wrap, TA_Wrap, false, true, 0, TF_Trilinear, false));
	TestEqual(TEXT("UI atlas coordinates retain their authored dimensions"), UI->GetSizeX(), 1024);
	Limit->Set(0, ECVF_SetByCode);
	TStrongObjectPtr<UTexture2D> Desktop(FACEDatTextureResolver::CreateTransientRgbaWithMips(1024, 512, Pixels, true));
	TestEqual(TEXT("Desktop preserves full world texture resolution"), Desktop->GetSizeX(), 1024);

	// Most of this image is noisy, with a solid border. This catches retention
	// of a full-sized compression buffer for a partially compressible mip.
	TArray<FColor> Scratch;
	Scratch.Init(FColor::Black, 512 * 512 + 17);
	FRandomStream Noise(17);
	for (int32 I = 0; I < 512 * 416; ++I)
		Scratch[I] = FColor(Noise.GetUnsignedInt());
	const TArray<FColor> Original = Scratch;
	TStrongObjectPtr<UTexture2D> Mixed(FACEDatTextureResolver::CreateTransientRgbaWithMips(
		512, 512, Scratch, false, TA_Wrap, TA_Wrap, false, false, 2));
	auto* Provider = Mixed.IsValid() ? Mixed->GetAssetUserData<UACEWorldTextureMipProvider>() : nullptr;
	if (!TestNotNull(TEXT("World mip provider exists"), Provider)) return false;
	TestTrue(TEXT("Caller pixels and scratch tail stay unchanged"), Scratch == Original);
	TArray<FColor> Downsampled;
	FACEDatTextureResolver::BuildOpaqueMip(Scratch, 512, 512, Downsampled);
	void* Data[2] = {};
	int64 Sizes[2] = {};
	if (!TestTrue(TEXT("Reload mixed mips"), Provider->GetInitialMipData(0, Data, Sizes, {}))) return false;
	TestTrue(TEXT("Top mip excludes the scratch tail and is lossless"),
		Sizes[0] == 512 * 512 * 4 && !FMemory::Memcmp(Data[0], Original.GetData(), Sizes[0]));
	TestTrue(TEXT("Downsampled mip matches the reference filter"),
		Sizes[1] == Downsampled.Num() * 4 && !FMemory::Memcmp(Data[1], Downsampled.GetData(), Sizes[1]));
	FMemory::Free(Data[0]);
	FMemory::Free(Data[1]);
	AddInfo(FString::Printf(TEXT("Mixed texture retained %lld bytes for %lld bytes of mip data"),
		Provider->GetRetainedAllocatedBytes(), Provider->GetRetainedBytes()));
	// Reloading an existing binding still needs writable pixels for alpha
	// filtering. Dilation keeps alpha zero and premultiplication zeros that RGB.
	const TArray<FColor> Cutout{FColor(200,100,50,255), FColor(1,2,3,0), FColor::Blue};
	auto* Reloaded = FACEDatTextureResolver::CreateTransientRgbaWithMips(2, 1, Cutout, true,
		TA_Wrap, TA_Wrap, true, true, 1, TF_Default, true, Mixed.Get());
	TestTrue(TEXT("Alpha reload preserves the binding and source"), Reloaded == Mixed.Get()
		&& Cutout[1] == FColor(1,2,3,0) && Cutout[2] == FColor::Blue);
	void* AlphaData[1] = {};
	int64 AlphaSize[1] = {};
	if (TestTrue(TEXT("Reloaded mip chain replaces old data"), Provider->GetInitialMipData(0, AlphaData, AlphaSize, {})))
	{
		const FColor* Result = static_cast<const FColor*>(AlphaData[0]);
		TestTrue(TEXT("Filtered texels preserve coverage and exclude trailing pixels"),
			AlphaSize[0] == 8 && Result[0] == Cutout[0] && Result[1] == FColor::Transparent);
		FMemory::Free(AlphaData[0]);
	}

	TStrongObjectPtr<UGameInstance> Instance(NewObject<UGameInstance>());
	TStrongObjectPtr<UACEDatSubsystem> Owner(NewObject<UACEDatSubsystem>(Instance.Get()));
	TestFalse(TEXT("World cutouts retain the native-tested coverage"), Owner->EnsureAceOutdoorLitMaskedMaterialBase()->GetMaterial()->bUseAlphaToCoverage != 0);
	TestFalse(TEXT("Unlit cutouts retain the native-tested coverage"), Owner->EnsureAceUnlitMaskedMaterialBase()->GetMaterial()->bUseAlphaToCoverage != 0);
	FACEDatTextureResolver Resolver(nullptr, nullptr); Resolver.SetGcOwner(Owner.Get());
	// A short texture payload, an invalid index and a clip-map hole have
	// distinct fallback behavior. Exercise both indexed DAT encodings.
	TArray<uint32> Palette; Palette.Init(0x80402010u,9);
	for (bool Wide : {false,true}) for (bool Clip : {false,true})
	{
		FACEDatTexture Raw; Raw.Width=4; Raw.Height=1;
		Raw.Format=Wide ? EACESurfacePixelFormat::INDEX16 : EACESurfacePixelFormat::P8;
		Raw.SourceData=Wide ? TArray<uint8>{7,0,8,0,255,255,8} : TArray<uint8>{7,8,255};
		FACEDatDecodedSurface Decoded;
		if (!TestTrue(TEXT("Indexed fixture decodes"), Resolver.DecodeTexture(Raw,&Palette,Decoded,Clip))) return false;
		const FColor Authored(64,32,16,128);
		const TArray<FColor> Expected={Clip ? FColor::Transparent : Authored,Authored,
			Clip ? FColor::Transparent : FColor::Magenta,FColor::Transparent};
		TestTrue(TEXT("Indexed colors, holes, invalid indices and truncation match DAT semantics"),Decoded.Pixels==Expected);
	}
	// The strong pointer models a visible material retaining the texture while
	// the bounded cache releases it. No database is available to reload it.
	Resolver.TextureObjects.Add(123, World.Get());
	Resolver.BindRuntimeTexture(World.Get());
	Resolver.TextureLastUsed.Add(123, 0.);
	for (uint32 Key = 1000; Key < 1064; ++Key)
	{ Resolver.TextureObjects.Add(Key, nullptr); Resolver.TextureLastUsed.Add(Key, FPlatformTime::Seconds()); }
	Resolver.TrimCaches(64, 64, 64ll << 20);
	TestFalse(TEXT("LRU releases the stale strong cache entry"), Resolver.TextureObjects.Contains(123));
	TestTrue(TEXT("Evicted texture is remembered without pinning it"), Resolver.RetainedWorldTextures.Contains(123));
	TestTrue(TEXT("Visible texture is reused after eviction instead of duplicated"), Resolver.GetOrCreateUTexture(123, Owner.Get()) == World.Get());
	Resolver.DiscardNonSkyRuntimeTextures();
	TestEqual(TEXT("Explicit invalidation discards retained identities"), Resolver.RetainedWorldTextures.Num(), 0);
	for (uint32 Bits=0; Bits<16; ++Bits)
	{
		FACEDatDecodedSurface Surface; Surface.bHasPixels=true;
		Surface.Pixels.Init(FColor::White,1024*1024);Surface.Width=Surface.Height=1024;
		Surface.bFullyTransparent=(Bits&1)!=0;Surface.bUsesAlpha=(Bits&2)!=0;
		Surface.bClipMap=(Bits&4)!=0;Surface.bAdditive=(Bits&8)!=0;
		Surface.bIsSolid=(Bits&1)!=0;Surface.bSurfaceTranslucent=(Bits&2)!=0;
		Surface.Translucency=.25f;Surface.SolidColor.A=.5f;
		Resolver.SurfaceCache.Add(Bits,MoveTemp(Surface));
		const auto Before=Resolver.GetSurfaceResolveCount();
		FACEDatSurfaceRenderFlags Flags;
		for(int32 Repeat=0;Repeat<32;++Repeat)TestTrue(TEXT("Cached surface classification succeeds"),Resolver.ResolveSurfaceRenderFlags(Bits,Flags));
		TestEqual(TEXT("Classification never resolves or copies the pixel payload"),Resolver.GetSurfaceResolveCount(),Before);
		TestTrue(TEXT("All authored rendering flags survive classification"),Flags.bFullyTransparent==((Bits&1)!=0)
			&& Flags.bUsesAlpha==((Bits&2)!=0) && Flags.bClipMap==((Bits&4)!=0) && Flags.bAdditive==((Bits&8)!=0)
			&& Flags.bIsSolid==((Bits&1)!=0) && Flags.bSurfaceTranslucent==((Bits&2)!=0)
			&& Flags.Translucency==.25f && Flags.SolidAlpha==.5f);
	}
    const auto Resolved=Resolver.GetSurfaceResolveCount();
    Resolver.DiscardSurfacePixels(0);FACEDatSurfaceRenderFlags TrimmedFlags;
    TestTrue(TEXT("Discarded pixel buffers retain valid surface classification"),Resolver.ResolveSurfaceRenderFlags(0,TrimmedFlags));
    TestEqual(TEXT("Classification never reloads discarded pixels"),Resolver.GetSurfaceResolveCount(),Resolved);
	// The count limit alone would keep all 16 images. Only the two most
	// recent 4 MiB decodes fit the CPU share of a 64 MiB texture budget.
	for (uint32 Id=0; Id<16; ++Id) Resolver.TextureLastUsed.Add(Id, double(Id));
	const int64 BeforeTrim = Resolver.GetDecodedPixelBytes();
	ACEStreamingBudget::FTexturePressure Pressure;
	constexpr uint64 GiB = 1ull << 30;
	Pressure.Sample(64*GiB, 12*GiB, 10*GiB, 0.);
	Resolver.TrimCaches(Pressure.TextureCount(), 512, Pressure.TextureBytes());
	TestEqual(TEXT("Healthy desktop preserves the normal warm cache"),Resolver.GetDecodedPixelBytes(),BeforeTrim);
	Pressure.Sample(64*GiB, 20ull<<20, 10*GiB, 2.);
	TestTrue(TEXT("Low available RAM reduces cache ownership"),Pressure.bConstrained);
	Resolver.TrimCaches(Pressure.TextureCount(), 512, Pressure.TextureBytes());
	TestTrue(TEXT("Pressure reduces retained pixels to 24 MiB"),Resolver.GetDecodedPixelBytes() <= (24ll<<20));
	TestTrue(TEXT("Pressure preserves metadata and newest pixels"),Resolver.SurfaceCache.Contains(2) && Resolver.SurfaceCache.FindChecked(15).bHasPixels);
	AddInfo(FString::Printf(TEXT("Memory pressure: %.2f MiB decoded before, %.2f MiB after"),BeforeTrim/1048576.,Resolver.GetDecodedPixelBytes()/1048576.));
	Pressure.Sample(64*GiB, 12*GiB, 10*GiB, 4.);
	Pressure.Sample(64*GiB, 5*GiB, 10*GiB, 12.);
	Pressure.Sample(64*GiB, 12*GiB, 10*GiB, 16.);
	TestTrue(TEXT("Brief recovery does not cause oscillation"),Pressure.bConstrained);
	Pressure.Sample(64*GiB, 12*GiB, 10*GiB, 26.);
	TestFalse(TEXT("Sustained relief restores normal limits"),Pressure.bConstrained);
	Pressure.Sample(64*GiB, 12*GiB, 512ull<<20, 28.);
	TestTrue(TEXT("Low commit headroom also constrains caches"),Pressure.bConstrained);
	Resolver.TrimCaches(64, 64, 64ll << 20);
	TestTrue(TEXT("Cold pixel memory is bounded independently of entry count"), Resolver.GetDecodedPixelBytes() <= (8ll << 20));
	TestTrue(TEXT("Recent buffers stay resident"), Resolver.SurfaceCache.FindChecked(15).bHasPixels);
	TestFalse(TEXT("A cold buffer is discarded"), Resolver.SurfaceCache.FindChecked(2).bHasPixels);
	TestTrue(TEXT("Discarding cold buffers preserves flags"), Resolver.ResolveSurfaceRenderFlags(2,TrimmedFlags) && TrimmedFlags.bUsesAlpha);
	TestEqual(TEXT("Budget trimming still permits metadata-only access"),Resolver.GetSurfaceResolveCount(),Resolved);
	AddInfo(FString::Printf(TEXT("Decoded surface buffers %.2f MiB before trim, %.2f MiB after"),BeforeTrim/1048576.,Resolver.GetDecodedPixelBytes()/1048576.));

	Resolver.InvalidateSurfaceCache();
	FACEDatSurfaceRenderFlags MissingFlags;MissingFlags.bAdditive=true;
	TestFalse(TEXT("Invalidated flags cannot outlive their surface"),Resolver.ResolveSurfaceRenderFlags(1,MissingFlags));
	TestFalse(TEXT("A failed lookup clears old flags"),MissingFlags.bAdditive);
	TArray<FColor> LandPixels; LandPixels.Init(FColor::Green, 32 * 32);
	TStrongObjectPtr<UMaterialInterface> Land(Owner->GetOrCreateLandMaterial(0x12345678, LandPixels, 32, 32));
	if (!TestNotNull(TEXT("Terrain material builds"), Land.Get())) return false;
	const FVector ClipEye(100,200,170);
	Owner->SetLandLookOutClip(true,ClipEye,{});
	FLinearColor ClipCamera;
	auto* LandMid=Cast<UMaterialInstanceDynamic>(Land.Get());
	LandMid->GetVectorParameterValue(TEXT("LookOutCam"),ClipCamera);
	TestTrue(TEXT("An enabled portal mask follows the actual camera"),ClipCamera.Equals(FLinearColor(ClipEye)));
	Owner->SetLandLookOutClip(false,ClipEye,{});
	Owner->SetLandLookOutClip(false,ClipEye+FVector(10000,0,0),{});
	LandMid->GetVectorParameterValue(TEXT("LookOutCam"),ClipCamera);
	TestTrue(TEXT("Outdoor motion cannot dirty unused portal camera uniforms"),ClipCamera.Equals(FLinearColor(FVector::ZeroVector)));
	Owner->SetLandLookOutClip(true,ClipEye,{});
	LandMid->GetVectorParameterValue(TEXT("LookOutCam"),ClipCamera);
	TestTrue(TEXT("Re-entering a doorway restores the current camera immediately"),ClipCamera.Equals(FLinearColor(ClipEye)));
	TWeakObjectPtr<UMaterialInterface> OldLand = Land.Get();
	CollectGarbage(RF_NoFlags);
	TestTrue(TEXT("Visible terrain reuses the same material after collection"),
		Owner->GetOrCreateLandMaterial(0x12345678, LandPixels, 32, 32) == Land.Get());
	Land.Reset();
	CollectGarbage(RF_NoFlags);
	TestFalse(TEXT("Departed terrain is not pinned forever by the material cache"), OldLand.IsValid());
	Owner->TrimTextureResolverCaches();
	TStrongObjectPtr<UMaterialInterface> Replacement(Owner->GetOrCreateLandMaterial(0x12345678, LandPixels, 32, 32));
	TestNotNull(TEXT("Returning to terrain recreates collected resources"), Replacement.Get());
	TStrongObjectPtr<UMaterialInstanceDynamic> Lit(Cast<UMaterialInstanceDynamic>(Owner->GetWorldObjectMaterial(Replacement.Get())));
	if (!TestNotNull(TEXT("World lighting variant builds"), Lit.Get())) return false;
	TWeakObjectPtr<UMaterialInterface> OldSource = Replacement.Get();
	Replacement.Reset(); CollectGarbage(RF_NoFlags);
	TestFalse(TEXT("Lighting cache does not retain its departed source material"), OldSource.IsValid());
	Owner->TrimTextureResolverCaches();
	Owner->SetWorldEmissiveScale(.21f, .37f, FLinearColor::Green);
	float Emission = 0.f; Lit->GetScalarParameterValue(TEXT("EmissiveStrength"), Emission);
	TestEqual(TEXT("Live variant still follows daylight after source collection"), Emission, .37f);
	TWeakObjectPtr<UMaterialInstanceDynamic> OldLit = Lit.Get(); Lit.Reset(); CollectGarbage(RF_NoFlags);
	TestFalse(TEXT("Lighting cache releases departed appearances"), OldLit.IsValid());
	const float OldMaster=ACERuntimeOptions::Get(TEXT("MasterVolume")), OldEffects=ACERuntimeOptions::Get(TEXT("EffectsVolume"));
	const float OldAmbient=ACERuntimeOptions::Get(TEXT("AmbientVolume")), OldFocus=ACERuntimeOptions::Get(TEXT("ActiveSoundOnly"));
	ACERuntimeOptions::Set(TEXT("ActiveSoundOnly"),0);ACERuntimeOptions::Set(TEXT("MasterVolume"),.5f);
	ACERuntimeOptions::Set(TEXT("EffectsVolume"),.8f);ACERuntimeOptions::Set(TEXT("AmbientVolume"),.2f);
	TestEqual(TEXT("Cached sound settings preserve independent effects volume"),ACERuntimeOptions::SoundGain(false),.4f);
	TestEqual(TEXT("Cached sound settings preserve independent ambient volume"),ACERuntimeOptions::SoundGain(true),.1f);
	ACERuntimeOptions::Set(TEXT("MasterVolume"),.25f);
	TestEqual(TEXT("Changing a slider invalidates sound gains within the same frame"),ACERuntimeOptions::SoundGain(false),.2f);
	ACERuntimeOptions::Set(TEXT("MasterVolume"),OldMaster);ACERuntimeOptions::Set(TEXT("EffectsVolume"),OldEffects);
	ACERuntimeOptions::Set(TEXT("AmbientVolume"),OldAmbient);ACERuntimeOptions::Set(TEXT("ActiveSoundOnly"),OldFocus);
	return true;
}
#endif
