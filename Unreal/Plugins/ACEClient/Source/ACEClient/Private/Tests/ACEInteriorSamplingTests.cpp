#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "ACEDatSubsystem.h"
#include "ACEEnvCellActor.h"
#include "ACEEffectLightSubsystem.h"
#include "ACEFacilityTorch.h"
#include "ACERegionSceneryActor.h"
#include "ACEScriptComponent.h"
#include "Dat/ACEEnvCellMeshBuilder.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "Engine/Texture2D.h"
#include "Engine/StaticMesh.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/PointLightComponent.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/Material.h"
#include "MaterialShared.h"
#include "AssetCompilingManager.h"
#include "ImageUtils.h"
#include "Misc/FileHelper.h"
#include "Components/SceneCaptureComponent2D.h"
#include "Engine/TextureRenderTarget2D.h"
#include "RenderingThread.h"
#include "Materials/MaterialInterface.h"
#include "Misc/CommandLine.h"
#include "ProceduralMeshComponent.h"
#include "UObject/UObjectIterator.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEInteriorSamplingTest,"ACE.RetailParity.InteriorSampling",
 EAutomationTestFlags::EditorContext|EAutomationTestFlags::ClientContext|EAutomationTestFlags::EngineFilter)
bool FACEInteriorSamplingTest::RunTest(const FString&)
{
 const auto Values=UWorld::InitializationValues().AllowAudioPlayback(false).CreatePhysicsScene(false)
  .CreateNavigation(false).CreateAISystem(false);
 auto* World=UWorld::CreateWorld(EWorldType::Game,false,NAME_None,nullptr,true,ERHIFeatureLevel::Num,&Values);
 auto& Context=GEngine->CreateNewWorldContext(EWorldType::Game);
 auto* GI=NewObject<UGameInstance>(GEngine);World->SetGameInstance(GI);
 Context.OwningGameInstance=GI;Context.SetCurrentWorld(World);GI->Init();
 ON_SCOPE_EXIT { GI->Shutdown();GEngine->DestroyWorldContext(World);World->DestroyWorld(false); };
 auto* Dat=GI->GetSubsystem<UACEDatSubsystem>();
 if(!Dat->LoadDatDirectory(TEXT("C:/Turbine/Asheron's Call")))return false;
 int32 RepeatingSections=0,Ceilings=0;
 // Walls from the reported Town Network room, plus its one-polygon ceiling caps.
 for(uint32 Id:{0x00070127u,0x00070136u,0x00070159u,0x000701A6u,0x000701A7u})
 {
  const auto* Mesh=Dat->GetOrBuildEnvCellMesh(Id,100);
  if(!TestNotNull(TEXT("Town Network sampling fixture loads"),Mesh))continue;
  auto* Room=World->SpawnActor<AACEEnvCellActor>();
  TestTrue(TEXT("Actual room uploads its split draw sections"),Room->LoadEnvCell(Id,FVector(0,134400,0),100));
  TSet<UMaterialInterface*> Expected;
  const auto Actual=Room->CellMesh->GetMaterials();
  const auto SameSampler=[](UMaterialInterface* A,UMaterialInterface* B)
  {
   if(A==B)return true;
   if(!A||!B||A->GetMaterial()!=B->GetMaterial())return false;
   UTexture *TextureA=nullptr,*TextureB=nullptr;
   return A->GetTextureParameterValue(TEXT("ACETexture"),TextureA)
    && B->GetTextureParameterValue(TEXT("ACETexture"),TextureB) && TextureA==TextureB;
  };
  for(const auto& Section:Mesh->Sections)
  {
   if(Section.IsEmpty() || Section.bFullyTransparent)continue;
   auto* Material=Dat->GetOrCreateEnvCellMaterial(Section.SurfaceId,Section.bWrapTexture,!Mesh->CanSeeOutside());
   if(!Material)Material=Dat->GetVertexColorMaterial();
   Expected.Add(Material);
   if(Section.bWrapTexture)++RepeatingSections;
   for(const auto& Normal:Section.Normals)if(Normal.Z<-.35f){++Ceilings;break;}
   // Entrance lighting can instance the material per room. Verify what is
   // sampled, including the wrap-specific texture, independently of identity.
   TestTrue(TEXT("Floor/wall/ceiling split preserves the authored material sampler"),
    Actual.ContainsByPredicate([&](auto* Candidate){return SameSampler(Material,Candidate);}));
  }
  for(auto* Material:Actual)
  {
   bool Found=false;
   for(auto* Candidate:Expected)if(SameSampler(Material,Candidate)){Found=true;break;}
   TestTrue(TEXT("Every emitted room section uses a source sampler variant"),Found);
  }
  AddInfo(FString::Printf(TEXT("Town Network %08X: %d source sections, %d rendered sections"),Id,Mesh->Sections.Num(),Room->CellMesh->GetNumSections()));
  Room->Destroy();
 }
 TestTrue(TEXT("Fixture covers repeated walls and floors"),RepeatingSections>0);
 TestTrue(TEXT("Fixture covers the separate ceiling bucket"),Ceilings>0);
 return !HasAnyErrors();
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEFacilityDatTest, "ACE.Rendering.FacilityHubDat",
 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FACEFacilityDatTest::RunTest(const FString&)
{
 FString Directory;
 if (!FParse::Value(FCommandLine::Get(), TEXT("ACEFacilityDat="), Directory))
 {
  AddInfo(TEXT("Supply -ACEFacilityDat to exercise the optional 994 test pack."));
  return true;
 }
 auto* Dat = NewObject<UACEDatSubsystem>(NewObject<UGameInstance>());
 if (!TestTrue(TEXT("Opens the selected test DATs"), Dat->LoadDatDirectory(Directory))) return false;
 const auto* Room = Dat->GetOrBuildEnvCellMesh(0x8A020212u, 100);
 if (!TestNotNull(TEXT("Arrival room"), Room)) return false;
 const uint32 Setup = 0x020070A0u;
 int32 Tables = 0;
 for (const auto& Stab : Room->StaticObjects) if (Stab.Id == Setup) ++Tables;
 TestEqual(TEXT("Scoped table placements"), Tables, 2);
 TestTrue(TEXT("Scoped stone on room geometry"), Room->Sections.ContainsByPredicate(
  [](const FACEBuiltMeshSection& S){ return S.SurfaceId == 0x080070A0u && !S.IsEmpty(); }));
 for (uint32 Id : {0x080070A0u, 0x080070A1u, 0x080070A2u})
 {
  auto* Mat = Id == 0x080070A0u ? Dat->GetOrCreateEnvCellMaterial(Id, true, true) : Dat->GetOrCreateStaticMeshMaterial(Id);
  UTexture* Texture = nullptr;
  if (Mat) Mat->GetTextureParameterValue(TEXT("ACETexture"), Texture);
  const auto* Image = Cast<UTexture2D>(Texture);
  if (!TestNotNull(TEXT("Native material binds artwork"), Image)) return false;
  TestEqual(TEXT("Enhanced source width"), Image->GetSizeX(), 512);
 }
 const auto* Mesh = Dat->GetOrBuildSetupMesh(Setup, 100);
 if (!TestNotNull(TEXT("Table mesh"), Mesh) || !TestEqual(TEXT("One table part"), Mesh->Parts.Num(), 1)) return false;
 const auto& Sections = Mesh->Parts[0].Sections;
 TestTrue(TEXT("Rounded tabletop draws through the native mesh builder"), Sections.ContainsByPredicate(
  [](const FACEBuiltMeshSection& S){ return S.SurfaceId == 0x080070A2u && S.Triangles.Num() > 100; }));
 return !HasAnyErrors();
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEFacilityWallTest, "ACE.Rendering.FacilityHubWall",
 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FACEFacilityWallTest::RunTest(const FString&)
{
 auto* Dat = NewObject<UACEDatSubsystem>(NewObject<UGameInstance>());
 if (!TestTrue(TEXT("Read installed DATs"), Dat->LoadDatDirectory(TEXT("C:/Turbine/Asheron's Call")))) return false;
 const auto* Room = Dat->GetOrBuildEnvCellMesh(0x8A020212u, 100);
 if (!TestNotNull(TEXT("Load Facility Hub arrival room"), Room)) return false;
 FString OverridePath;
 const bool bEnhanced = FParse::Value(FCommandLine::Get(), TEXT("ACEFacilityWall="), OverridePath);
 bool bCheckedWall = false, bCheckedFloor = false;
 for (const auto& Section : Room->Sections)
 {
  const bool bWall = Section.SurfaceId == 0x0800037Du;
  if (!bWall && Section.SurfaceId != 0x0800032Au) continue;
  auto* Material = Dat->GetOrCreateEnvCellMaterial(Section.SurfaceId, Section.bWrapTexture, true);
  UTexture* Bound = nullptr;
  if (Material) Material->GetTextureParameterValue(TEXT("ACETexture"), Bound);
  auto* Texture = Cast<UTexture2D>(Bound);
  if (!TestNotNull(TEXT("World material binds a texture"), Texture)) return false;
  const int32 Expected = bWall ? (bEnhanced ? 512 : 256) : 128;
  TestEqual(TEXT("Bound texture width"), Texture->GetSizeX(), Expected);
  TestEqual(TEXT("Bound texture height"), Texture->GetSizeY(), Expected);
  TestEqual(TEXT("Complete mip chain"), Texture->GetNumMips(), int32(FMath::FloorLog2(uint32(Expected))) + 1);
  bCheckedWall |= bWall;
  bCheckedFloor |= !bWall;
 }
 TestTrue(TEXT("Room contains both marked wall and stock floor"), bCheckedWall && bCheckedFloor);
 return !HasAnyErrors();
}
#if WITH_EDITOR
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEFacilityLightStudyTest, "ACE.Rendering.FacilityHubLightStudy",
 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FACEFacilityLightStudyTest::RunTest(const FString&)
{
 FString Directory;
 if (!FParse::Value(FCommandLine::Get(), TEXT("ACEFacilityDat="), Directory))
 {
  AddInfo(TEXT("Supply -ACEFacilityDat to exercise the comparison on stock or enhanced data."));
  return true;
 }
 const auto Values = UWorld::InitializationValues().AllowAudioPlayback(false).CreatePhysicsScene(true)
  .CreateNavigation(false).CreateAISystem(false);
 auto* World = UWorld::CreateWorld(EWorldType::Game, false, NAME_None, nullptr, true, ERHIFeatureLevel::Num, &Values);
 auto& Context = GEngine->CreateNewWorldContext(EWorldType::Game);
 auto* GI = NewObject<UGameInstance>(GEngine);
 World->SetGameInstance(GI);
 Context.OwningGameInstance = GI;
 Context.SetCurrentWorld(World);
 GI->Init();
 ON_SCOPE_EXIT { GI->Shutdown(); GEngine->DestroyWorldContext(World); World->DestroyWorld(false); };
 auto* Dat = GI->GetSubsystem<UACEDatSubsystem>();
 if (!TestTrue(TEXT("Opens selected DATs"), Dat->LoadDatDirectory(Directory))) return false;
 const auto* Cell = Dat->GetOrBuildEnvCellMesh(AACEEnvCellActor::FacilityLightCell, 100.f);
 if (!TestNotNull(TEXT("Arrival room mesh"), Cell)) return false;
 const TArray<FACEDatStab> Placements = Cell->StaticObjects;
 const bool bTorchTest = FParse::Param(FCommandLine::Get(), TEXT("ACEFacilityTorches"));
 FString CaptureFolder;
 const bool bSaveRoomPhotos = FParse::Value(FCommandLine::Get(), TEXT("ACEFacilityCaptureDir="), CaptureFolder);
 if (!bSaveRoomPhotos) CaptureFolder = FPaths::ProjectSavedDir()/TEXT("Automation/FacilityShoulder");
 auto* Room = World->SpawnActor<AACEEnvCellActor>();
 if (!TestTrue(TEXT("Builds room"), Room->LoadEnvCell(AACEEnvCellActor::FacilityLightCell, FVector::ZeroVector))) return false;
 for (const auto& Stab : Placements)
 {
  if (Stab.Id != 0x020070A0u && Stab.Id != 0x0200011Fu && !(bTorchTest && Stab.Id == ACEFacilityTorch::Setup)) continue;
  Dat->GetOrBuildSetupMesh(Stab.Id, 100.f, UACEDatSubsystem::ACEPlacementResting);
  if (!TestTrue(TEXT("Streams room prop"), Room->TrySpawnOneStaticObject(Dat, Stab))) return false;
 }
 TestNull(TEXT("No lamp on entry"), Room->FacilityLight.Get());
 const auto Act = [&](EACEFacilityLightAction Action)
 { return Room->AdjustFacilityLight(Action, Room->GetActorLocation(), FVector::RightVector); };
 const auto Status = Act(EACEFacilityLightAction::ToggleDetail);
 if (!TestNotNull(*Status, Room->FacilityLight.Get())) return false;
 const auto Bindings = Room->FacilityLightBindings;
 TestTrue(TEXT("Stone bound"), Bindings.ContainsByPredicate([&](const auto& B){return B.Mesh == Room->CellMesh;}));
 TestTrue(TEXT("Wood bound"), Bindings.ContainsByPredicate([&](const auto& B){return B.Mesh != Room->CellMesh;}));
 FAssetCompilingManager::Get().FinishAllCompilation();
 for (const auto& B : Bindings)
 {
  auto* Resource = B.Preview->GetMaterial()->GetMaterialResource(GMaxRHIShaderPlatform);
  if (!TestNotNull(TEXT("Compiled preview resource"), Resource)) return false;
  TestNotNull(TEXT("Preview shader map available"), Resource->GetGameThreadShaderMap());
  for (const auto& Error : Resource->GetCompileErrors()) AddError(Error);
  UTexture *Before = nullptr, *After = nullptr;
  TestTrue(TEXT("Same DAT artwork bound"), B.Original->GetTextureParameterValue(TEXT("ACETexture"),Before) &&
   B.Preview->GetTextureParameterValue(TEXT("ACETexture"),After) && Before && Before == After);
  TestTrue(TEXT("Live mesh has preview material"), B.Mesh->GetMaterial(B.Slot) == B.Preview);
  TestTrue(TEXT("Positive surface relief"), B.Preview->K2_GetScalarParameterValue(TEXT("FacilityReliefCm")) > 0.f);
 }
 auto* Lamp = Room->FacilityLight.Get();
 const auto Center = Lamp->GetComponentLocation();
 const float Intensity = Lamp->Intensity;
 Act(EACEFacilityLightAction::MoveRight);
 const auto Right = Lamp->GetComponentLocation();
 TestTrue(TEXT("Lamp slides 30 cm horizontally"), FMath::IsNearlyEqual(FVector::Dist(Center,Right),30.,.01) && FMath::IsNearlyEqual(Center.Z,Right.Z,.01));
 Act(EACEFacilityLightAction::ToggleDetail);
 TestTrue(TEXT("A/B keeps the lamp and light output fixed"), Lamp == Room->FacilityLight && Lamp->GetComponentLocation().Equals(Right) && Lamp->Intensity == Intensity);
 for (const auto& B : Bindings)
  TestEqual(TEXT("Off is flat"), B.Preview->K2_GetScalarParameterValue(TEXT("FacilityReliefCm")), 0.f);
 Act(EACEFacilityLightAction::MoveLeft);
 TestTrue(TEXT("Lamp returns to center"), Lamp->GetComponentLocation().Equals(Center));
 if (FApp::CanEverRender() && !GUsingNullRHI)
 {
  Room->SetEnvCellHiddenInGame(false);
  auto* Capture = NewObject<USceneCaptureComponent2D>(Room);
  auto* Target = NewObject<UTextureRenderTarget2D>(Capture);
  Target->InitAutoFormat(384, 288);
  Capture->TextureTarget = Target;
  Capture->CaptureSource = SCS_FinalColorLDR;
  Capture->bCaptureEveryFrame = false;
  Capture->bCaptureOnMovement = false;
  Capture->PrimitiveRenderMode = ESceneCapturePrimitiveRenderMode::PRM_UseShowOnlyList;
  Capture->ShowFlags.SetEyeAdaptation(false);
  Capture->ShowFlags.SetFog(false);
  Capture->ShowFlags.SetAtmosphere(false);
  Capture->ShowFlags.SetAntiAliasing(false);
  Capture->RegisterComponent();
  FVector Inward = FVector::CrossProduct((Right-Center).GetSafeNormal(), FVector::UpVector);
  if (FVector::DotProduct(Inward,Room->CellMesh->Bounds.Origin-Center) < 0.) Inward = -Inward;
  const FVector Eye = Center + Inward*210. + FVector::UpVector*45.;
  Capture->SetWorldLocationAndRotation(Eye,(Center-FVector::UpVector*22.-Eye).Rotation());
  Capture->FOVAngle = 64.f;
  auto CaptureMesh = [&](UMeshComponent* Mesh, UMeshComponent* Second = nullptr)
  {
   Capture->ClearShowOnlyComponents();
   Capture->ShowOnlyComponent(Mesh);
   if (Second) Capture->ShowOnlyComponent(Second);
   World->SendAllEndOfFrameUpdates();
   Capture->CaptureScene();
   FlushRenderingCommands();
   TArray<FColor> Pixels;
   Target->GameThread_GetRenderTargetResource()->ReadPixels(Pixels);
   return Pixels;
  };
  auto* Table = Bindings.FindByPredicate([&](const auto& B){return B.Mesh != Room->CellMesh;});
  if (!Table) return false;
  const auto CompareAction = bTorchTest ? EACEFacilityLightAction::TorchDetail : EACEFacilityLightAction::ToggleDetail;
  if (bTorchTest)
  {
   Act(EACEFacilityLightAction::End);
   auto* Pool = World->GetSubsystem<UACEEffectLightSubsystem>();
   Pool->RefreshLights(.1f);
   Pool->RefreshLights(1.f);
   TestTrue(TEXT("Authored room fixtures illuminate the test"), Pool->GetVisibleLightCount(Room->GetRootComponent()) > 0);
   auto* BaseFlame = Dat->GetOrCreateParticleMaterial(0x08000143u);
   auto* BaseGlow = Dat->GetOrCreateParticleMaterial(0x080001D2u);
   UTexture *Flame = nullptr, *Glow = nullptr;
   if (!BaseFlame || !BaseGlow || !BaseFlame->GetTextureParameterValue(TEXT("ACETexture"), Flame) ||
       !BaseGlow->GetTextureParameterValue(TEXT("ACETexture"), Glow)) return false;
   int32 Sconces = 0;
   for (AACERegionSceneryActor* Sconce : Room->AnimatedStabs)
   {
    if (!Sconce->ActorHasTag(ACEFacilityTorch::MountTag)) continue;
    ++Sconces;
    for (int32 I = 0; I < 60; ++I)
     Sconce->ScriptComponent->TickComponent(1.f/60.f, LEVELTICK_All, nullptr);
    TArray<UMeshComponent*> Meshes;
    Sconce->GetComponents(Meshes);
    bool bCore = false, bGlow = false;
    for (const auto* Mesh : Meshes) for (int32 Slot = 0; Slot < Mesh->GetNumMaterials(); ++Slot)
    {
     UTexture* Image = nullptr;
     auto* M = Mesh->GetMaterial(Slot);
     if (!M || !M->GetTextureParameterValue(TEXT("ACETexture"), Image) || !Image) continue;
     bCore |= Image == Flame;
     bGlow |= Image == Glow;
    }
    TestTrue(TEXT("Live sconce uses the authored DAT flame and glow"), bCore && bGlow);
   }
   TestEqual(TEXT("Four scripted torch placements"), Sconces, 4);
  }
  if (bTorchTest)
  {
   // A fixed camera and fixed table isolate the shadow from the outline or the painted grain.
   auto* Lights = World->GetSubsystem<UACEEffectLightSubsystem>();
   auto ToggleSpill = [&]() { Act(EACEFacilityLightAction::ToggleTorchSpill); Lights->RefreshLights(.1f); };
   const FTransform TableView=Capture->GetComponentTransform();
   FVector Midpoint=FVector::ZeroVector;
   const auto Mounts=ACEFacilityTorch::GetFlamePositions(*Dat,*Cell,100.f);
   if (!TestEqual(TEXT("Four physical flame anchors"),Mounts.Num(),4)) return false;
   for (const FVector& Mount : Mounts) Midpoint+=Mount;
   Midpoint/=Mounts.Num();
   // Look vertically at the middle of the floor, beyond the original sconce radii.
   Capture->SetWorldLocationAndRotation(Midpoint-FVector::UpVector*45.,FRotator(-90.,0.,0.));
   const auto MiddleOn=CaptureMesh(Room->CellMesh);
   ToggleSpill();
   const auto MiddleOff=CaptureMesh(Room->CellMesh);
   if (MiddleOn.Num()!=384*288 || MiddleOff.Num()!=MiddleOn.Num()) return false;
   double FloorDifference=0.;
   for (int32 Y=120;Y<168;++Y) for (int32 X=168;X<216;++X)
    FloorDifference+=int32(MiddleOn[Y*384+X].R)-int32(MiddleOff[Y*384+X].R);
   AddInfo(FString::Printf(TEXT("Mid-room floor: mean red increase %.1f / 255"),FloorDifference/(48*48)));
   TestTrue(TEXT("Extended light reaches beyond the original corner pools"),FloorDifference/(48*48)>4.);
   Capture->SetWorldTransform(TableView);
   const auto ShortReach = CaptureMesh(Room->CellMesh, Table->Mesh);
   ToggleSpill();
   const auto WithShadow = CaptureMesh(Room->CellMesh, Table->Mesh);
   TArray<UPointLightComponent*> OtherLights;
   int32 FlameLights=0;
   for (TObjectIterator<UPointLightComponent> It; It; ++It)
   {
    if (It->GetWorld()!=World || !It->IsVisible()) continue;
    if (Mounts.ContainsByPredicate([&](const FVector& P){return P.Equals(It->GetComponentLocation(),.1);}))
    {
     ++FlameLights;
     TestTrue(TEXT("Sconce casts shadows with bounded near-wall brightness"),!It->bUseInverseSquaredFalloff && It->CastShadows && It->LightFalloffExponent > 0.f);
    }
    else { OtherLights.Add(*It); It->SetVisibility(false); }
   }
   TestEqual(TEXT("All four sconces keep one pooled light each"),FlameLights,4);
   const auto OnlyTorches=CaptureMesh(Room->CellMesh,Table->Mesh);
   Table->Mesh->SetCastShadow(false);
   const auto WithoutShadow = CaptureMesh(Room->CellMesh, Table->Mesh);
   Table->Mesh->SetCastShadow(true);
   const auto RepeatShadow = CaptureMesh(Room->CellMesh, Table->Mesh);
   for (auto* L : OtherLights) L->SetVisibility(true);
   if (ShortReach.Num() != 384*288 || WithShadow.Num()!=ShortReach.Num() ||
       WithoutShadow.Num()!=ShortReach.Num() || RepeatShadow.Num()!=ShortReach.Num() || OnlyTorches.Num()!=ShortReach.Num()) return false;
   int32 SpillPixels=0, ShadowPixels=0;
   for (int32 I=0; I<WithShadow.Num(); ++I)
   {
    const int32 On=OnlyTorches[I].R, Noise=FMath::Abs(On-int32(RepeatShadow[I].R));
    if (int32(WithShadow[I].R)-int32(ShortReach[I].R)>Noise+5) ++SpillPixels;
    if (int32(WithoutShadow[I].R)-On>Noise+5) ++ShadowPixels;
   }
   AddInfo(FString::Printf(TEXT("Torch A/B: %d brighter pixels, %d darkened by the table casting a shadow"),SpillPixels,ShadowPixels));
   TestTrue(TEXT("Flames illuminate the table area"),SpillPixels>100);
   TestTrue(TEXT("Table visibly occludes flame lighting"),ShadowPixels>50);
   TArray<FColor> SpillImage;
   for (int32 Y=0;Y<288;++Y)
   {
    SpillImage.Append(ShortReach.GetData()+384*Y,384);
    SpillImage.Append(WithShadow.GetData()+384*Y,384);
   }
   for (auto& Pixel : SpillImage) Pixel.A=255;
   IFileManager::Get().MakeDirectory(*CaptureFolder,true);
   TArray64<uint8> SpillPNG; FImageUtils::PNGCompressImageArray(768,288,SpillImage,SpillPNG);
   TestTrue(TEXT("Saves torch reach and shadow comparison"),FFileHelper::SaveArrayToFile(SpillPNG,*(CaptureFolder/TEXT("TorchShadows.png"))));
   const auto Original = CaptureMesh(Room->CellMesh, Table->Mesh);
   Act(CompareAction);
   const auto Detail = CaptureMesh(Room->CellMesh, Table->Mesh);
   Act(CompareAction);
   if (Original.Num()!=384*288 || Detail.Num()!=Original.Num()) return false;
   TArray<FColor> Image;
   for (int32 Y=0; Y<288; ++Y)
   {
    Image.Append(Original.GetData()+384*Y,384);
    Image.Append(Detail.GetData()+384*Y,384);
   }
   for (auto& Pixel : Image) Pixel.A=255;
   TArray64<uint8> PNG; FImageUtils::PNGCompressImageArray(768,288,Image,PNG);
   TestTrue(TEXT("Saves torch comparison"),FFileHelper::SaveArrayToFile(PNG,*(CaptureFolder/TEXT("TorchDetail.png"))));
  }
  for (auto* Mesh : {static_cast<UMeshComponent*>(Room->CellMesh), Table->Mesh.Get()})
  {
   const auto Flat = CaptureMesh(Mesh);
   Act(CompareAction);
   if (bTorchTest) TestNull(TEXT("Torch comparison adds no white light"), Room->FacilityLight.Get());
   const auto Relief = CaptureMesh(Mesh);
   Act(CompareAction);
   const auto Repeat = CaptureMesh(Mesh);
   if (!TestEqual(TEXT("Full render readback"), Flat.Num(),384*288) ||
       !TestEqual(TEXT("Same frame dimensions"), Relief.Num(),Flat.Num()) || Repeat.Num()!=Flat.Num()) return false;
   int32 Changed = 0;
   int64 Difference = 0, ControlDifference = 0;
   for (int32 I = 0; I < Flat.Num(); ++I)
   {
    const auto& A = Flat[I]; const auto& B = Relief[I];
    const auto& C = Repeat[I];
    Difference += FMath::Abs(A.R-B.R)+FMath::Abs(A.G-B.G)+FMath::Abs(A.B-B.B);
    ControlDifference += FMath::Abs(A.R-C.R)+FMath::Abs(A.G-C.G)+FMath::Abs(A.B-C.B);
    if (FMath::Max3(FMath::Abs(A.R-B.R),FMath::Abs(A.G-B.G),FMath::Abs(A.B-B.B)) >= 3) ++Changed;
   }
   AddInfo(FString::Printf(TEXT("%s: %d pixels changed under %s"), *Mesh->GetName(),Changed,bTorchTest ? TEXT("authored room lights") : TEXT("the fixed test lamp")));
   TestTrue(TEXT("Detail toggle changes rendered pixels"), Changed > 100);
   if (bTorchTest) TestTrue(TEXT("Torch detail exceeds repeated stock frame variation"),Difference > 2*ControlDifference);
  }
  if (bTorchTest && bSaveRoomPhotos)
  {
   constexpr int32 Width = 1000, Height = 700;
   Target->ResizeTarget(Width, Height);
   const FVector Up = FVector::UpVector;
   const FVector Along = (Right - Center).GetSafeNormal();
   auto SaveView = [&](const FString& Name, const FVector& Camera, const FVector& Aim)
   {
    Capture->SetWorldLocationAndRotation(Camera, (Aim - Camera).Rotation());
    auto Pixels = CaptureMesh(Room->CellMesh, Table->Mesh);
    if (!TestEqual(TEXT("Photo readback size"), Pixels.Num(), Width * Height)) return;
    for (FColor& Pixel : Pixels) Pixel.A = 255;
    TArray64<uint8> PNG;
    FImageUtils::PNGCompressImageArray(Width, Height, Pixels, PNG);
    TestTrue(*Name, FFileHelper::SaveArrayToFile(PNG, *(CaptureFolder / (Name + TEXT(".png")))));
   };
   auto SaveViews = [&](const FString& State)
   {
    SaveView(TEXT("Room-") + State, Eye, Center - Up*22.);
    SaveView(TEXT("Stone-") + State, Center + Inward*65. + Along*16. + Up*63., Center - Inward*73. + Up*56.);
    SaveView(TEXT("Table-") + State, Center + Inward*128. + Along*52. + Up*72., Center - Inward*33. - Up*48.);
   };
   auto SwitchTorchReach = [&]()
   {
    Act(EACEFacilityLightAction::ToggleTorchSpill);
    World->GetSubsystem<UACEEffectLightSubsystem>()->RefreshLights(.1f);
   };
   // Keep an intermediate exposure to isolate surface detail from the change in torch reach.
   SaveViews(TEXT("ExtendedLight"));
   SwitchTorchReach();
   SaveViews(TEXT("Standard"));
   SwitchTorchReach();
   Act(EACEFacilityLightAction::TorchDetail);
   SaveViews(TEXT("Enhanced"));
  }
 }
 Act(EACEFacilityLightAction::End);
 TestNull(TEXT("Ending removes lamp"), Room->FacilityLight.Get());
 for (const auto& B : Bindings) TestTrue(TEXT("Ending restores the original material"), B.Mesh->GetMaterial(B.Slot) == B.Original);
 return !HasAnyErrors();
}

#endif
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEFacilityTableTest, "ACE.Rendering.FacilityHubTable",
 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FACEFacilityTableTest::RunTest(const FString&)
{
 const auto Values = UWorld::InitializationValues().AllowAudioPlayback(false).CreatePhysicsScene(true)
  .CreateNavigation(false).CreateAISystem(false);
 auto* World = UWorld::CreateWorld(EWorldType::Game, false, NAME_None, nullptr, true, ERHIFeatureLevel::Num, &Values);
 auto& Context = GEngine->CreateNewWorldContext(EWorldType::Game);
 auto* GI = NewObject<UGameInstance>(GEngine);
 World->SetGameInstance(GI);
 Context.OwningGameInstance = GI;
 Context.SetCurrentWorld(World);
 GI->Init();
 ON_SCOPE_EXIT { GI->Shutdown(); GEngine->DestroyWorldContext(World); World->DestroyWorld(false); };
 auto* Dat = GI->GetSubsystem<UACEDatSubsystem>();
 if (!Dat->LoadDatDirectory(TEXT("C:/Turbine/Asheron's Call"))) return false;
 constexpr uint32 TableId = 0x0200011Fu;
 constexpr uint32 RoomId = 0x8A020212u;
 const auto* Cell = Dat->GetOrBuildEnvCellMesh(RoomId, 100.f);
 if (!TestNotNull(TEXT("Arrival room"), Cell) ||
     !TestNotNull(TEXT("DAT table"), Dat->GetOrBuildSetupMesh(TableId, 100.f, UACEDatSubsystem::ACEPlacementResting))) return false;
 auto* Room = World->SpawnActor<AACEEnvCellActor>();
 Room->EnvCellId = RoomId;
 for (const FACEDatStab& Stab : Cell->StaticObjects)
  if (Stab.Id == TableId) TestTrue(TEXT("Room spawns table"), Room->TrySpawnOneStaticObject(Dat, Stab));
 auto* Original = Room->StaticObjectHisms.FindRef(TableId).Get();
 if (!TestNotNull(TEXT("Original table instances"), Original)) return false;
 const bool Enhanced = FParse::Param(FCommandLine::Get(), TEXT("ACEFacilityTable"));
 TestEqual(TEXT("Both placements present"), Original->GetInstanceCount(), 2);
 TestEqual(TEXT("Stock mesh hidden only in enhanced mode"), !!Original->bHiddenInGame, Enhanced);
 TestTrue(TEXT("Original physics and pawn blocking"), Original->GetStaticMesh()->GetBodySetup() != nullptr &&
  Original->GetCollisionResponseToChannel(ECC_Pawn) == ECR_Block);
 auto* Visual = Room->FacilityTableVisuals.Get();
 TestEqual(TEXT("Enhanced model follows launcher choice"), Visual != nullptr, Enhanced);
 if (Visual)
 {
  TestEqual(TEXT("Enhanced placements"), Visual->GetInstanceCount(), 2);
  TestEqual(TEXT("No duplicate collision"), Visual->GetCollisionEnabled(), ECollisionEnabled::NoCollision);
  TestEqual(TEXT("Wood and contact shadow slots"), Visual->GetNumMaterials(), 2);
  for (int32 I = 0; I < 2; ++I)
  {
   FTransform A, B;
   TestTrue(TEXT("Visual aligned to DAT placement"), Original->GetInstanceTransform(I, A) &&
    Visual->GetInstanceTransform(I, B) && A.Equals(B));
  }
 }
 return !HasAnyErrors();
}
#endif
