#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/ScopeExit.h"
#include "ACEDatSubsystem.h"
#include "Dat/ACEDatTextureResolver.h"
#include "ACECharacterAppearanceComponent.h"
#include "ACEWorldEntityActor.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/Texture2D.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/GarbageCollection.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEResolvedAppearanceCacheTest,"ACE.Rendering.ResolvedAppearanceCache",
 EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FACEResolvedAppearanceCacheTest::RunTest(const FString&)
{
 const auto Values=UWorld::InitializationValues().AllowAudioPlayback(false).CreatePhysicsScene(false).CreateNavigation(false).CreateAISystem(false);
 auto* World=UWorld::CreateWorld(EWorldType::Game,false,NAME_None,nullptr,true,ERHIFeatureLevel::Num,&Values);
 auto& Context=GEngine->CreateNewWorldContext(EWorldType::Game);Context.SetCurrentWorld(World);
 auto* GI=NewObject<UGameInstance>(GEngine);World->SetGameInstance(GI);Context.OwningGameInstance=GI;
 GI->OnWorldChanged(nullptr,World);GI->Init();
 ON_SCOPE_EXIT { GI->Shutdown();GEngine->DestroyWorldContext(World);World->DestroyWorld(false); };
 auto* Dat=GI->GetSubsystem<UACEDatSubsystem>();
 if(!TestNotNull(TEXT("DAT subsystem"),Dat))return false;
 // Opaque material classifications can grow without adding resolved textures.
 for(uint64 I=0;I<256;++I)Dat->ResolvedMaterialCache.Add(I,NewObject<UMaterialInstanceDynamic>(Dat));
 Dat->TrimResolvedTextureCache(64);
 TestTrue(TEXT("Material retention is bounded even with no resolved textures"),Dat->ResolvedMaterialCache.Num()<=64);
 Dat->ResolvedMaterialCache.Reset();
 FString DatDirectory=TEXT("C:/Turbine/Asheron's Call");
 FParse::Value(FCommandLine::Get(),TEXT("RetailDatDir="),DatDirectory);
 if(!TestTrue(TEXT("Retail DAT loads"),Dat->LoadDatDirectory(DatDirectory)))return false;
 // Apply the normal first-use material-version invalidation before warming.
 if(!TestTrue(TEXT("DAT material version is ready"),Dat->EnsureLoaded()))return false;
 auto* Resolver=Dat->GetTextureResolver();
 FACEDatDecodedSurface First,Reloaded;
 // The outfit swatch below is a solid DAT color. Use a textured foliage
 // surface for actual pixel eviction and reloading.
 constexpr uint32 TexturedSurface=0x08000018;
 if(!TestTrue(TEXT("The test surface has DAT pixels"),Resolver->ResolveSurface(TexturedSurface,First)&&First.bHasPixels))return false;
 Resolver->DiscardSurfacePixels(TexturedSurface);
 TestTrue(TEXT("An evicted decode reloads identical pixels"),Resolver->ResolveSurface(TexturedSurface,Reloaded)&&Reloaded.Pixels==First.Pixels);
 FACEObjDesc Outfit;Outfit.PaletteBaseId=0x0400007E;
 auto& Dye=Outfit.SubPalettes.AddDefaulted_GetRef();Dye.SubPaletteId=0x0400008E;Dye.NumColors=256;
 auto& Limb=Outfit.AnimPartChanges.AddDefaulted_GetRef();Limb.PartIndex=2;Limb.PartId=0x01000001;
 auto* Left=Dat->GetOrCreateResolvedMaterial(0x080000DF,1,Outfit,0,1,Outfit.PaletteBaseId);
 auto* Right=Dat->GetOrCreateResolvedMaterial(0x080000DF,2,Outfit,0,1,Outfit.PaletteBaseId);
 TestTrue(TEXT("Different limb geometry shares identical surface bindings"),Left && Left==Right);
 Outfit.SubPalettes[0].Offset=8;
 TestTrue(TEXT("Changing a dye range gets a separate material"),
  Dat->GetOrCreateResolvedMaterial(0x080000DF,2,Outfit,0,1,Outfit.PaletteBaseId)!=Left);
 TArray<TStrongObjectPtr<UMaterialInterface>> Visible;
 for(int32 I=0;I<128;++I)
 {
  auto* Material=Dat->GetOrCreateResolvedMaterial(0x080000DF,0,FACEObjDesc(),float(I+1)/255,1);
  if(!TestNotNull(TEXT("Appearance material builds"),Material))return false;
  Visible.Emplace(Material);
 }
 TSet<UTexture*> Textures;
 for(const auto& Material:Visible)
 {
  UTexture* Texture=nullptr;
  if(!TestTrue(TEXT("An opacity variant binds a texture"),Material->GetTextureParameterValue(TEXT("ACETexture"),Texture) && Texture))return false;
  Textures.Add(Texture);
 }
 AddInfo(FString::Printf(TEXT("128 opacity variants use %d textures"),Textures.Num()));
 TestEqual(TEXT("Opacity variants share a single image"),Textures.Num(),1);
 TestTrue(TEXT("Fades keep their distinct material opacity"),Visible[0].Get()!=Visible.Last().Get());
 UTexture* Wrapped=nullptr;
 auto* OtherSampler=Dat->GetOrCreateResolvedMaterial(0x080000DF,0,FACEObjDesc(),.25f,2);
 TestTrue(TEXT("Wrap axes still select separate textures"),OtherSampler && OtherSampler->GetTextureParameterValue(TEXT("ACETexture"),Wrapped) && Wrapped && !Textures.Contains(Wrapped));
 auto* Newest=Dat->GetOrCreateResolvedMaterial(TexturedSurface,0,FACEObjDesc(),.25f,1);
 UTexture* NewestImage=nullptr;
 if(!TestTrue(TEXT("The newest image has a real allocation"),Newest && Newest->GetTextureParameterValue(TEXT("ACETexture"),NewestImage)&&Cast<UTexture2D>(NewestImage)))return false;
 const int32 Budget=FACEDatTextureResolver::EstimateTextureGpuBytes(CastChecked<UTexture2D>(NewestImage));
 Dat->TrimResolvedTextureCache(384,Budget);
 TestTrue(TEXT("An exact byte budget keeps just the newest image and releases older variants"),
  Dat->ResolvedTextureCache.Num()==1 && Dat->ResolvedMaterialCache.Num()==1 && Dat->ResolvedMaterialCache.CreateConstIterator().Value().Get()==Newest);
 const uint64 Resolves=Dat->GetTextureResolver()->GetSurfaceResolveCount();
 Dat->TrimResolvedTextureCache(384,0);
 TestTrue(TEXT("A byte budget releases cold image references even under the count limit"),Dat->ResolvedTextureCache.IsEmpty());
 TestTrue(TEXT("Opacity variants cannot keep evicted images pinned"),Dat->ResolvedMaterialCache.IsEmpty());
 TestTrue(TEXT("Visible material promotes the original image without rebuilding"),
  Dat->GetOrCreateResolvedMaterial(0x080000DF,0,FACEObjDesc(),1.f/255,1)==Visible[0].Get()&&Dat->ResolvedTextureCache.Num()==1);
 int32 Rebuilt=0;
 for(int32 Pass=0;Pass<8;++Pass)
 {
  Dat->TrimResolvedTextureCache(64);
  TestTrue(TEXT("Cold texture retention remains bounded"),Dat->ResolvedTextureCache.Num()<=64);
  TestTrue(TEXT("Cold material retention remains bounded"),Dat->ResolvedMaterialCache.Num()<=64);
  for(int32 I=0;I<Visible.Num();++I)
   Rebuilt+=Dat->GetOrCreateResolvedMaterial(0x080000DF,0,FACEObjDesc(),float(I+1)/255,1)!=Visible[I].Get();
 }
 TestEqual(TEXT("A visible crowd larger than the retention budget reuses its materials"),Rebuilt,0);
 TestEqual(TEXT("Repeated crowd refreshes do not decode pixels again"),Dat->GetTextureResolver()->GetSurfaceResolveCount(),Resolves);
 AddInfo(FString::Printf(TEXT("128 live appearances, 8 trim/refresh cycles, rebuilt=%d, extra resolves=%llu"),Rebuilt,Dat->GetTextureResolver()->GetSurfaceResolveCount()-Resolves));
 // Private actor lighting copies must not lose their shared source at GC.
 FACEWorldObject Object;Object.Guid=0x7100C000;Object.SetupId=0x02001A33;Object.MotionTableId=0x0900000C;
 Object.ItemType=ACEItemType::Creature;Object.Name=TEXT("Cache lifetime fixture");
 auto* Actor=World->SpawnActor<AACEWorldEntityActor>();Actor->InitializeFromObject(Object,100,true);
 TestTrue(TEXT("Lit appearance retains its shared sources"),!Actor->Appearance->AppearanceSourceMaterials.IsEmpty());
 Dat->ResolvedMaterialCache.Reset();Dat->ResolvedTextureCache.Reset();Dat->TexturedMaterialCache.Reset();
 CollectGarbage(RF_NoFlags);
 for(const auto& Source:Actor->Appearance->AppearanceSourceMaterials)
  TestTrue(TEXT("Actor-owned source survives cache eviction and GC"),IsValid(Source.Get()));
 Dat->TrimResolvedTextureCache(64);
 const uint64 AfterGC=Dat->GetTextureResolver()->GetSurfaceResolveCount();
 for(int32 I=0;I<Visible.Num();++I)
  TestTrue(TEXT("Visible source survives GC and reuses cache identity"),Dat->GetOrCreateResolvedMaterial(0x080000DF,0,FACEObjDesc(),float(I+1)/255,1)==Visible[I].Get());
 TestEqual(TEXT("GC cannot reintroduce repeated appearance decoding"),Dat->GetTextureResolver()->GetSurfaceResolveCount(),AfterGC);
 Actor->Appearance->ClearAppearance();
 TestTrue(TEXT("Appearance retirement releases source ownership"),Actor->Appearance->AppearanceSourceMaterials.IsEmpty());
 Actor->Destroy();
 TArray<TWeakObjectPtr<UMaterialInterface>> Retired;
 for(const auto& Material:Visible)Retired.Add(Material.Get());
 Visible.Reset();Dat->ResolvedMaterialCache.Reset();Dat->ResolvedTextureCache.Reset();
 CollectGarbage(RF_NoFlags);
 Dat->TrimResolvedTextureCache(64);
 for(const auto& Material:Retired)TestFalse(TEXT("Weak reuse does not retain retired appearances"),Material.IsValid());
 return !HasAnyErrors();
}
#endif
