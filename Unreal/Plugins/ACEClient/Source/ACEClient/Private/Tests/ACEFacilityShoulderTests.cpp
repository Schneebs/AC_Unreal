#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "Misc/FileHelper.h"
#include "ACECharacterAppearanceComponent.h"
#include "ACECameraRetail.h"
#include "HAL/IConsoleManager.h"
#include "ACEEnvCellActor.h"
#include "ACEEffectLightSubsystem.h"
#include "ACEFacilityTorch.h"
#include "Dat/ACEEnvCellMeshBuilder.h"
#include "Materials/MaterialInterface.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "ACEFacilityShoulder.h"
#include "ACEDatSubsystem.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "Engine/Engine.h"
#include "Engine/Texture2D.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Components/SceneCaptureComponent2D.h"
#include "AssetCompilingManager.h"
#include "RenderingThread.h"
#include "ImageUtils.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEFacilityShoulderTest,"ACE.Rendering.FacilityShoulder",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FACEFacilityShoulderTest::RunTest(const FString&)
{
	FString Directory;
	if (!FParse::Param(FCommandLine::Get(), TEXT("ACEFacilityShoulder")) ||
		!FParse::Value(FCommandLine::Get(), TEXT("ACEFacilityDat="), Directory))
	{
		AddInfo(TEXT("Use the Facility shoulder test launcher flags to exercise this fixture."));
		return true;
	}
	const auto Values = UWorld::InitializationValues().AllowAudioPlayback(false).CreatePhysicsScene(true).CreateNavigation(false).CreateAISystem(false);
	auto* World = UWorld::CreateWorld(EWorldType::Game,false,NAME_None,nullptr,true,ERHIFeatureLevel::Num,&Values);
	auto& Context = GEngine->CreateNewWorldContext(EWorldType::Game);
	auto* GI = NewObject<UGameInstance>(GEngine);
	World->SetGameInstance(GI); Context.OwningGameInstance=GI; Context.SetCurrentWorld(World); GI->Init();
	ON_SCOPE_EXIT { GI->Shutdown(); GEngine->DestroyWorldContext(World); World->DestroyWorld(false); };
	auto* Dat = GI->GetSubsystem<UACEDatSubsystem>();
	if (!TestTrue(TEXT("Opens selected DATs"),Dat->LoadDatDirectory(Directory))) return false;
	auto* DeepBrow = IConsoleManager::Get().FindConsoleVariable(TEXT("ace.FacilityMask.DeepBrow"));
	if (!TestNotNull(TEXT("Brow comparison switch"), DeepBrow)) return false;
	const int32 SavedBrow = DeepBrow->GetInt();
	ON_SCOPE_EXIT { DeepBrow->SetWithCurrentPriority(SavedBrow); };
	DeepBrow->SetWithCurrentPriority(0); // Keep the historical control images reproducible.
	auto* GeometryOnly = IConsoleManager::Get().FindConsoleVariable(TEXT("ace.FacilityMask.GeometryOnly"));
	if (!TestNotNull(TEXT("Full set geometry-only switch"), GeometryOnly)) return false;
	const int32 SavedGeometryOnly = GeometryOnly->GetInt();
	ON_SCOPE_EXIT { GeometryOnly->SetWithCurrentPriority(SavedGeometryOnly); };
	GeometryOnly->SetWithCurrentPriority(0);
	auto* Actor = World->SpawnActor<AActor>();
	auto* Root = NewObject<USceneComponent>(Actor); Actor->SetRootComponent(Root); Root->RegisterComponent();
	auto* App = NewObject<UACECharacterAppearanceComponent>(Actor); App->RegisterComponent();
	App->bUseWorldLighting=true;
	FACEWorldObject Object;
	Object.SetupId=0x0200196E; Object.bIsSelf=true; Object.bIsPlayer=true;
	Object.Position.CellId=AACEEnvCellActor::FacilityLightCell;
	const auto* Cell=Dat->GetOrBuildEnvCellMesh(Object.Position.CellId,100.f);
	auto* Room=World->SpawnActor<AACEEnvCellActor>();
	if (!Cell || !Room->LoadEnvCell(Object.Position.CellId,FVector::ZeroVector)) return false;
	for (int32 I : {16,23,24})
	{
		auto& Change=Object.Appearance.AnimPartChanges.AddDefaulted_GetRef(); Change.PartIndex=I; Change.PartId=FFacilityShoulderPreview::MosswartHead;
	}
	if (!TestTrue(TEXT("Builds the three Mosswart masks on the Penumbraen rig"),App->ApplyWorldObject(Object,100.f))) return false;
	auto* Left=CastChecked<UProceduralMeshComponent>(App->GetPartMesh(23));
	auto* Right=CastChecked<UProceduralMeshComponent>(App->GetPartMesh(24));
	auto* Head=CastChecked<UProceduralMeshComponent>(App->GetPartMesh(16));
	auto FindSlot=[](UProceduralMeshComponent* Mesh,int32 IndexCount) -> int32
	{
		for (int32 S=0; S<Mesh->GetNumSections(); ++S)
			if (Mesh->IsHighestDetailSection(S) && Mesh->GetProcMeshSection(S)->ProcIndexBuffer.Num()==IndexCount) return S;
		return INDEX_NONE;
	};
	const int32 Shell=FindSlot(Left,75), Horn=FindSlot(Left,18);
	if (!TestTrue(TEXT("Identifies authored 25 shell faces and six horn faces"),Shell>=0 && Horn>=0)) return false;
	const FProcMeshSection Original=*Left->GetProcMeshSection(Shell);
	const FProcMeshSection Horns=*Left->GetProcMeshSection(Horn);
	const auto* Material=Left->GetMaterial(Shell);
	if (!TestTrue(TEXT("Enables shoulder"),App->ToggleFacilityShoulder().Contains(TEXT("rounded")))) return false;
	const auto* Rounded=Left->GetProcMeshSection(Shell);
	TestEqual(TEXT("Draw shell subdivides four ways along each edge"),Rounded->ProcIndexBuffer.Num(),75*16);
	TestTrue(TEXT("Same equipped material"),Material==Left->GetMaterial(Shell));
	TestFalse(TEXT("Render refinement has no collision"),Rounded->bEnableCollision);
	TestTrue(TEXT("Right and helmet still have the original surface"),FindSlot(Right,75)>=0 && FindSlot(Head,75)>=0);
	for (int32 I=0; I<Horns.ProcVertexBuffer.Num(); ++I)
		TestTrue(TEXT("Original horn geometry and UVs"),Horns.ProcVertexBuffer[I].Position==Left->GetProcMeshSection(Horn)->ProcVertexBuffer[I].Position &&
			Horns.ProcVertexBuffer[I].UV0==Left->GetProcMeshSection(Horn)->ProcVertexBuffer[I].UV0);
	App->ToggleFacilityShoulder();
	TestTrue(TEXT("Restores original triangles"),Original.ProcIndexBuffer==Left->GetProcMeshSection(Shell)->ProcIndexBuffer);
	if (FApp::CanEverRender() && !GUsingNullRHI)
	{
		constexpr int32 Size=384;
		auto* Capture=NewObject<USceneCaptureComponent2D>(Actor);
		auto* Target=NewObject<UTextureRenderTarget2D>(Capture); Target->InitAutoFormat(Size,Size);
		Capture->TextureTarget=Target; Capture->CaptureSource=SCS_FinalColorLDR;
		Capture->ProjectionType=ECameraProjectionMode::Orthographic; Capture->OrthoWidth=47.f;
		Capture->bCaptureEveryFrame=false; Capture->bCaptureOnMovement=false;
		Capture->PrimitiveRenderMode=ESceneCapturePrimitiveRenderMode::PRM_UseShowOnlyList;
		Capture->ShowOnlyComponent(Left); Capture->ShowFlags.SetLighting(false);
		Capture->ShowFlags.SetFog(false); Capture->ShowFlags.SetAtmosphere(false); Capture->ShowFlags.SetEyeAdaptation(false);
		Capture->ShowFlags.SetAntiAliasing(false); Capture->RegisterComponent();
		FAssetCompilingManager::Get().FinishAllCompilation();
		auto Snap=[&]()
		{
			World->SendAllEndOfFrameUpdates(); Capture->CaptureScene(); FlushRenderingCommands();
			TArray<FColor> Pixels; Target->GameThread_GetRenderTargetResource()->ReadPixels(Pixels); return Pixels;
		};
		TArray<FColor> Comparison; Comparison.SetNumUninitialized(4*Size*Size);
		for (int32 Side=0; Side<2; ++Side)
		{
			const FTransform Frame=Left->GetComponentTransform();
			const FVector Center=Frame.TransformPosition(FVector(0,0,11));
			const FVector Eye=Center+Frame.TransformVectorNoScale(FVector(12, Side==0?105.:-105.,14));
			Capture->SetWorldLocationAndRotation(Eye,(Center-Eye).Rotation());
			const auto Flat=Snap(); App->ToggleFacilityShoulder(); const auto Round=Snap(); App->ToggleFacilityShoulder();
			if (Flat.Num()!=Size*Size || Round.Num()!=Flat.Num()) return false;
			int32 Silhouette=0;
			for (int32 Y=0; Y<Size; ++Y) for (int32 X=0; X<Size; ++X)
			{
				const int32 I=Y*Size+X, Out=(Side*Size+Y)*2*Size+X;
				auto Visible=[](FColor C){return FMath::Max3(C.R,C.G,C.B)>10;};
				Silhouette+=Visible(Flat[I])!=Visible(Round[I]);
				Comparison[Out]=Flat[I].WithAlpha(255); Comparison[Out+Size]=Round[I].WithAlpha(255);
			}
			AddInfo(FString::Printf(TEXT("View %d: %d silhouette pixels changed"),Side,Silhouette));
			TestTrue(TEXT("Rounding changes the rendered outline"),Silhouette>100);
		}
		FString Folder = FPaths::ProjectSavedDir()/TEXT("Automation/FacilityShoulder");
		FString CaptureFolder;
		if (FParse::Value(FCommandLine::Get(), TEXT("ACEShoulderCaptureDir="), CaptureFolder)) Folder = CaptureFolder;
		IFileManager::Get().MakeDirectory(*Folder,true);
		TArray64<uint8> PNG; FImageUtils::PNGCompressImageArray(Size*2,Size*2,Comparison,PNG);
		TestTrue(TEXT("Saves front and rear comparison"),FFileHelper::SaveArrayToFile(PNG,*(Folder/TEXT("Shoulder.png"))));
		// Move the actor to either side of one DAT flame to check the direction of relief.
		const auto Mounts=ACEFacilityTorch::GetFlamePositions(*Dat,*Cell,100.f);
		if (!TestTrue(TEXT("Arrival room has an authored sconce"),!Mounts.IsEmpty())) return false;
		Room->SetEnvCellHiddenInGame(false);
		World->GetSubsystem<UACEEffectLightSubsystem>()->RefreshLights(.1f);
		App->ToggleFacilityShoulder();
		Capture->ShowFlags.SetLighting(true);
		const auto* HornMaterial=Left->GetMaterial(Horn);
		const auto* PeerMaterial=Right->GetMaterial(FindSlot(Right,75));
		TArray<int32> Deltas;
		for (int32 Side=0; Side<2; ++Side)
		{
			const FTransform Frame=Left->GetComponentTransform();
			const FVector Offset=Frame.TransformVectorNoScale(FVector(Side ? 130. : -130.,-100.,50.));
			const FVector Focus=Mounts[0]-Offset;
			Actor->AddActorWorldOffset(Focus-Frame.TransformPosition(FVector(0,0,11)));
			const FVector Eye=Focus+Frame.TransformVectorNoScale(FVector(12,-105,14));
			Capture->SetWorldLocationAndRotation(Eye,(Focus-Eye).Rotation());
			const auto Smooth=Snap();
			if (!TestTrue(TEXT("Enables surface detail alone"),App->ToggleFacilityShoulderDetail().EndsWith(TEXT("ON")))) return false;
			FAssetCompilingManager::Get().FinishAllCompilation();
			UTexture *A=nullptr,*B=nullptr;
			TestTrue(TEXT("Same painted face texture"),Material->GetTextureParameterValue(TEXT("ACETexture"),A) &&
				Left->GetMaterial(Shell)->GetTextureParameterValue(TEXT("ACETexture"),B) && A && A==B);
			TestTrue(TEXT("Peer and horn keep original materials"),HornMaterial==Left->GetMaterial(Horn) && PeerMaterial==Right->GetMaterial(FindSlot(Right,75)));
			const auto Rough=Snap(); App->ToggleFacilityShoulderDetail(); const auto Repeat=Snap();
			TestTrue(TEXT("Off restores equipped material"),Material==Left->GetMaterial(Shell));
			if (Smooth.Num()!=Size*Size || Rough.Num()!=Smooth.Num() || Repeat.Num()!=Smooth.Num()) return false;
			int32 Changed=0, Reversed=0;
			if (!Side) Deltas.SetNumUninitialized(Smooth.Num());
			for (int32 I=0;I<Smooth.Num();++I)
			{
				const int32 D=int32(Rough[I].G)-Smooth[I].G, Noise=FMath::Abs(int32(Repeat[I].G)-Smooth[I].G);
				if (FMath::Abs(D)>4+Noise) ++Changed;
				if (!Side) Deltas[I]=D;
				else if (FMath::Abs(D)>4+Noise && FMath::Abs(Deltas[I])>4 && D*Deltas[I]<0) ++Reversed;
				const int32 Out=(Side*Size+I/Size)*2*Size+I%Size;
				Comparison[Out]=Smooth[I].WithAlpha(255); Comparison[Out+Size]=Rough[I].WithAlpha(255);
			}
			AddInfo(FString::Printf(TEXT("Torch angle %d: %d changed armor pixels, %d reversed"),Side,Changed,Reversed));
			TestTrue(TEXT("Surface detail reads under torchlight"),Changed>200);
			if (Side) TestTrue(TEXT("Surface highlights respond to light direction"),Reversed>100);
		}
		PNG.Reset(); FImageUtils::PNGCompressImageArray(Size*2,Size*2,Comparison,PNG);
		TestTrue(TEXT("Saves armor lighting comparison"),FFileHelper::SaveArrayToFile(PNG,*(Folder/TEXT("ArmorRelief.png"))));

		// Compare against the actual previous rounded shell and its 1.35 cm paint bump.
		// Each pair uses identical paint, torch, exposure, framing and orientation.
		auto* Previous=Dat->CreateFacilityLightMaterial(Left->GetMaterial(Shell),UACEDatSubsystem::EFacilitySurface::Armor,Actor);
		if (!TestNotNull(TEXT("Previous preview material"),Previous)) return false;
		Dat->UpdateWorldObjectLighting(Previous,true,true);
		Previous->SetScalarParameterValue(TEXT("FacilityReliefCm"),1.35f);
		Previous->SetScalarParameterValue(TEXT("FacilitySpecular"),.34f);
		Previous->SetScalarParameterValue(TEXT("FacilityMaskFinish"),0.f);
		Capture->OrthoWidth=42.f;
		const FTransform Frame=Left->GetComponentTransform();
		const FVector Focus=Mounts[0]-Frame.TransformVectorNoScale(FVector(-125.,-140.,75.));
		Actor->AddActorWorldOffset(Focus-Frame.TransformPosition(FVector(0,0,11)));
		for (int32 View=0;View<2;++View)
		{
			const FVector Eye=Focus+Frame.TransformVectorNoScale(View ? FVector(-105,-66,8) : FVector(6,-115,9));
			Capture->SetWorldLocationAndRotation(Eye,(Focus-Eye).Rotation());
			auto* Equipped=Left->GetMaterial(Shell);
			Left->SetMaterial(Shell,Previous); const auto Before=Snap(); Left->SetMaterial(Shell,Equipped);
			App->ToggleFacilityShoulderDetail();
			const auto* Sculpt=Left->GetProcMeshSection(Shell);
			TestEqual(TEXT("Sculpt uses real geometry"),Sculpt->ProcIndexBuffer.Num(),75*24*24);
			TestFalse(TEXT("Sculpt is render-only"),Sculpt->bEnableCollision);
			CastChecked<UMaterialInstanceDynamic>(Left->GetMaterial(Shell))->SetScalarParameterValue(TEXT("FacilityMaskClarity"),0.f);
			const auto After=Snap(); App->ToggleFacilityShoulderDetail();
			TestEqual(TEXT("Surface off returns to rounded mesh"),Left->GetProcMeshSection(Shell)->ProcIndexBuffer.Num(),75*16);
			if (Before.Num()!=Size*Size || After.Num()!=Before.Num()) return false;
			int32 Contour=0;
			for (int32 I=0;I<Before.Num();++I)
			{
				const int32 Out=(View*Size+I/Size)*2*Size+I%Size;
				Comparison[Out]=Before[I].WithAlpha(255); Comparison[Out+Size]=After[I].WithAlpha(255);
				Contour+=(Before[I].G>16)!=(After[I].G>16);
			}
			AddInfo(FString::Printf(TEXT("Sculpt view %d: %d pixels cross the dark contour"),View,Contour));
			TestTrue(TEXT("Sculpt changes the visible form"),Contour>100);
		}
		PNG.Reset(); FImageUtils::PNGCompressImageArray(Size*2,Size*2,Comparison,PNG);
		TestTrue(TEXT("Saves previous and sculpted mask"),FFileHelper::SaveArrayToFile(PNG,*(Folder/TEXT("MaskSculpt.png"))));

		App->ToggleFacilityShoulderDetail();
		auto* Paint=CastChecked<UMaterialInstanceDynamic>(Left->GetMaterial(Shell));
		auto WorldAtUV=[&](double X, double Y)
		{
			const FVector2D UV(X/256.,Y/64.);
			const auto& Vertices=Left->GetProcMeshSection(Shell)->ProcVertexBuffer;
			double Best=MAX_dbl;
			FVector Local=FVector::ZeroVector;
			for (const auto& V : Vertices)
			{
				const double Distance=(V.UV0-UV).SizeSquared();
				if (Distance<Best) { Best=Distance; Local=V.Position; }
			}
			return Left->GetComponentTransform().TransformPosition(Local);
		};
		for (int32 View=0;View<2;++View)
		{
			const FVector Center=View ? WorldAtUV(128,39) : Focus;
			Capture->OrthoWidth=View ? 22.f : 42.f;
			const FVector Eye=Center+Frame.TransformVectorNoScale(FVector(6,-115,9));
			Capture->SetWorldLocationAndRotation(Eye,(Center-Eye).Rotation());
			Paint->SetScalarParameterValue(TEXT("FacilityMaskClarity"),0.f); const auto Before=Snap();
			Paint->SetScalarParameterValue(TEXT("FacilityMaskClarity"),1.f); const auto After=Snap();
			if (Before.Num()!=Size*Size || After.Num()!=Before.Num()) return false;
			for (int32 I=0;I<Before.Num();++I)
			{
				const int32 Out=(View*Size+I/Size)*2*Size+I%Size;
				Comparison[Out]=Before[I].WithAlpha(255); Comparison[Out+Size]=After[I].WithAlpha(255);
			}
			if (!View) continue;
			// Measure 20–80% edge widths in rendered pixels at the two slit pupils.
			// Normalize each edge to its own local dark and bright levels.
			auto Screen=[&](double U)
			{
				const FVector Offset=WorldAtUV(U,36.7)-Center;
				return FVector2D(Size*.5-.5)+FVector2D(FVector::DotProduct(Offset,Capture->GetRightVector()),
					-FVector::DotProduct(Offset,Capture->GetUpVector()))*(Size/Capture->OrthoWidth);
			};
			auto Width=[&](const TArray<FColor>& Pixels,FVector2D A,FVector2D B)
			{
				auto Brightness=[&](double T)
				{
					const FVector2D P=FMath::Lerp(A,B,T);
					const int32 X=FMath::Clamp(FMath::FloorToInt(P.X),0,Size-2), Y=FMath::Clamp(FMath::FloorToInt(P.Y),0,Size-2);
					return FMath::BiLerp(double(Pixels[Y*Size+X].G),double(Pixels[Y*Size+X+1].G),
						double(Pixels[(Y+1)*Size+X].G),double(Pixels[(Y+1)*Size+X+1].G),P.X-X,P.Y-Y);
				};
				const double Low=Brightness(0.), Range=Brightness(1.)-Low;
				if (Range<40.) return 0.;
				auto Crossing=[&](double Target)
				{
					double Previous=Low;
					for (int32 J=1; J<=64; ++J)
					{
						const double Current=Brightness(J/64.);
						if (Current>=Target) return (J-1+(Target-Previous)/(Current-Previous))/64.;
						Previous=Current;
					}
					return 1.;
				};
				return (Crossing(Low+.8*Range)-Crossing(Low+.2*Range))*(B-A).Size();
			};
			int32 Edges=0; double OldWidth=0., NewWidth=0.;
			for (double Sign : {-1.,1.}) for (double IrisOffset : {-4.5,4.5})
			{
				const double Pupil=128.+18.5*Sign;
				const FVector2D A=Screen(Pupil), B=Screen(Pupil+IrisOffset);
				const double Old=Width(Before,A,B), New=Width(After,A,B);
				if (Old>0. && New>0.) { ++Edges; OldWidth+=Old; NewWidth+=New; }
			}
			if (TestTrue(TEXT("Measures visible pupil edges"),Edges>=2))
			{
				AddInfo(FString::Printf(TEXT("%d pupil edges, mean width %.2f -> %.2f pixels"),Edges,OldWidth/Edges,NewWidth/Edges));
				TestTrue(TEXT("Pupil transitions become narrower at close range"),NewWidth<.85*OldWidth);
			}
		}
		App->ToggleFacilityShoulderDetail();
		PNG.Reset(); FImageUtils::PNGCompressImageArray(Size*2,Size*2,Comparison,PNG);
		TestTrue(TEXT("Saves matched mask paint closeups"),FFileHelper::SaveArrayToFile(PNG,*(Folder/TEXT("MaskClarity.png"))));

		// Keep this material, sculpt, sconce and exposure fixed; the live F4 handler swaps only ACETexture.
		constexpr int32 HDSize=512;
		Target->ResizeTarget(HDSize,HDSize);
		Comparison.SetNumUninitialized(4*HDSize*HDSize);
		App->ToggleFacilityShoulderDetail();
		auto* FixedMaterial=CastChecked<UMaterialInstanceDynamic>(Left->GetMaterial(Shell));
		UTexture* OriginalPaint=FixedMaterial->K2_GetTextureParameterValue(TEXT("ACETexture"));
		const int32 IndexCount=Left->GetProcMeshSection(Shell)->ProcIndexBuffer.Num();
		for (int32 View=0; View<2; ++View)
		{
			const FVector Center=View ? WorldAtUV(128.,31.) : Focus;
			Capture->OrthoWidth=View ? 25.f : 42.f;
			const FVector Eye=Center+Frame.TransformVectorNoScale(View ? FVector(-36,-115,14) : FVector(6,-115,9));
			Capture->SetWorldLocationAndRotation(Eye,(Center-Eye).Rotation());
			const auto OriginalImage=Snap();
			if (!TestTrue(TEXT("In-game toggle binds external paint"),App->ToggleFacilityMaskTexture().Contains(TEXT("High-resolution")))) return false;
			auto* HD=Cast<UTexture2D>(FixedMaterial->K2_GetTextureParameterValue(TEXT("ACETexture")));
			if (!TestTrue(TEXT("Loaded the 2048 by 512 atlas"),HD && HD!=OriginalPaint && HD->GetSizeX()==2048 && HD->GetSizeY()==512)) return false;
			TestTrue(TEXT("HD comparison preserves sculpt, material and horn paint"),Left->GetMaterial(Shell)==FixedMaterial &&
				Left->GetProcMeshSection(Shell)->ProcIndexBuffer.Num()==IndexCount && Left->GetMaterial(Horn)==HornMaterial);
			const auto HDImage=Snap();
			App->ToggleFacilityMaskTexture();
			TestTrue(TEXT("Original equipped texture restored"),OriginalPaint==FixedMaterial->K2_GetTextureParameterValue(TEXT("ACETexture")));
			if (OriginalImage.Num()!=HDSize*HDSize || HDImage.Num()!=OriginalImage.Num()) return false;
			int32 Changed=0;
			for (int32 I=0;I<OriginalImage.Num();++I)
			{
				const int32 Out=(View*HDSize+I/HDSize)*2*HDSize+I%HDSize;
				Comparison[Out]=OriginalImage[I].WithAlpha(255); Comparison[Out+HDSize]=HDImage[I].WithAlpha(255);
				if (FMath::Abs(int32(OriginalImage[I].G)-HDImage[I].G)>8) ++Changed;
			}
			TestTrue(TEXT("Replacement paint resolves in the torchlit frame"),Changed>1000);
		}
		App->ToggleFacilityShoulderDetail();
		PNG.Reset(); FImageUtils::PNGCompressImageArray(HDSize*2,HDSize*2,Comparison,PNG);
		TestTrue(TEXT("Saves DAT and HD mask comparison"),FFileHelper::SaveArrayToFile(PNG,*(Folder/TEXT("MosswartMaskHD-Compare.png"))));

		// Switch only the shape of the equipped HD mesh. Freeze the pose, paint,
		// sconce time and exposure for both perspectives and the repeat control.
		if (!TestTrue(TEXT("Equips HD mask for brow study"), App->ToggleFacilityMaskTexture().Contains(TEXT("High-resolution")))) return false;
		auto* BrowMaterial = Left->GetMaterial(Shell);
		UTexture* BrowPaint = nullptr;
		BrowMaterial->GetTextureParameterValue(TEXT("ACETexture"), BrowPaint);
		const FVector Forward = Frame.TransformVectorNoScale(FVector(0,-1,0));
		const FVector OldLip = WorldAtUV(146.,28.);
		const FVector OldEye = WorldAtUV(146.,36.);
		DeepBrow->SetWithCurrentPriority(1);
		TestTrue(TEXT("Brow projects in front of the previous lip"), FVector::DotProduct(WorldAtUV(146.,28.) - OldLip, Forward) > .4);
		TestTrue(TEXT("Eye sits behind its previous surface"), FVector::DotProduct(WorldAtUV(146.,36.) - OldEye, Forward) < -.2);
		const auto PreviousFace = Left->GetProcMeshSection(Shell)->ProcVertexBuffer;
		DeepBrow->SetWithCurrentPriority(2);
		const auto& RevisedFace = Left->GetProcMeshSection(Shell)->ProcVertexBuffer;
		if (!TestEqual(TEXT("Same painted vertex layout"), RevisedFace.Num(), PreviousFace.Num())) return false;
		bool bRegistrationPreserved = true;
		double MaxOffset = 0.;
		for (int32 I = 0; I < RevisedFace.Num(); ++I)
		{
			const auto& Before = PreviousFace[I];
			const auto& After = RevisedFace[I];
			const double X = FMath::Abs(Before.UV0.X - .5) * 256.;
			const double EyeLine = 36. - .08 * (X - 18.);
			const bool bFixed = X <= 4. || X >= 30. || FMath::Abs(Before.UV0.Y * 64. - EyeLine) <= 5.;
			const FVector Delta = After.Position - Before.Position;
			bRegistrationPreserved &= Before.UV0 == After.UV0 && Delta.X == 0. && Delta.Z == 0. && (!bFixed || Delta.Y == 0.);
			MaxOffset = FMath::Max(MaxOffset, FMath::Abs(Delta.Y));
		}
		TestTrue(TEXT("Eyes, temples and lateral outline keep their registration"), bRegistrationPreserved);
		TestTrue(TEXT("Inner relief stays below seven millimeters"), MaxOffset > .1 && MaxOffset < .7);
		TestTrue(TEXT("Deep brow is render only"), !Left->GetProcMeshSection(Shell)->bEnableCollision);
		UTexture* NewPaint = nullptr;
		Left->GetMaterial(Shell)->GetTextureParameterValue(TEXT("ACETexture"), NewPaint);
		TestTrue(TEXT("Shape switch keeps the HD paint, horn and other masks"),
			BrowPaint && BrowPaint == NewPaint && Left->GetMaterial(Shell) == BrowMaterial && Left->GetMaterial(Horn) == HornMaterial
			&& Right->GetMaterial(FindSlot(Right,75)) == PeerMaterial && FindSlot(Head,75) >= 0);
		DeepBrow->SetWithCurrentPriority(0);
		TestTrue(TEXT("Reset reproduces the previous sculpt"), WorldAtUV(146.,28.) == OldLip && WorldAtUV(146.,36.) == OldEye);

		Capture->ProjectionType = ECameraProjectionMode::Perspective;
		// Put both cameras in the room. A sconce mounted on the wall can light
		// an isolated mesh even when a full orbit crosses that wall.
		const FBox RoomBounds = Room->CellMesh->Bounds.GetBox();
		const FVector Inward = (RoomBounds.GetCenter() - Mounts[0]).GetSafeNormal2D();
		const FVector AlongWall = FVector::CrossProduct(FVector::UpVector, Inward);
		FVector Feet = Mounts[0] + 260. * Inward + 110. * AlongWall;
		Feet.Z = RoomBounds.Min.Z;
		const FVector CameraSide = (Mounts[0] - Feet).GetSafeNormal2D().RotateAngleAxis(16., FVector::UpVector);
		const FVector LocalView = Frame.TransformVectorNoScale(FVector(-.38,-1.,.10)).GetSafeNormal();
		Actor->AddActorWorldRotation(FRotator(0, CameraSide.Rotation().Yaw - LocalView.Rotation().Yaw, 0));
		Actor->SetActorLocation(Feet);
		const FVector ViewDirection = Left->GetComponentTransform().TransformVectorNoScale(FVector(-.38,-1.,.10)).GetSafeNormal();
		for (const bool bGameplay : {false, true})
		{
			const int32 Width = bGameplay ? 1280 : 720;
			const int32 Height = bGameplay ? 720 : 540;
			Target->ResizeTarget(Width, Height);
			FVector Center = WorldAtUV(128.,30.);
			FVector CameraPosition = Center + ViewDirection * 60.;
			Capture->FOVAngle = 35.f;
			if (bGameplay)
			{
				Capture->ShowOnlyActorComponents(Actor);
				Capture->ShowOnlyActorComponents(Room);
				Center = Actor->GetActorLocation() + FVector::UpVector * (100. * ACECameraRetail::DefaultPivotZAc);
				CameraPosition = Center + ViewDirection.GetSafeNormal2D() * (-100. * ACECameraRetail::DefaultOffsetYAc)
					+ FVector::UpVector * (100. * ACECameraRetail::DefaultOffsetZAc);
				Capture->FOVAngle = ACECameraRetail::HorizontalFovDegrees(float(Width)/Height);
			}
			Capture->SetWorldLocationAndRotation(CameraPosition, (Center - CameraPosition).Rotation());
			const auto OriginalBrow = Snap();
			DeepBrow->SetWithCurrentPriority(1);
			const auto OverhangingBrow = Snap();
			DeepBrow->SetWithCurrentPriority(2);
			const auto RevisedFaceImage = Snap();
			DeepBrow->SetWithCurrentPriority(1);
			const auto Restored = Snap();
			DeepBrow->SetWithCurrentPriority(0); // Use the original camera target again for the second distance.
			if (OriginalBrow.Num()!=Width*Height || OverhangingBrow.Num()!=Width*Height ||
				RevisedFaceImage.Num()!=Width*Height || Restored.Num()!=Width*Height) return false;
			auto SavePair = [&](const TArray<FColor>& Before, const TArray<FColor>& After, const TCHAR* Filename)
			{
				Comparison.SetNumUninitialized(2 * Width * Height);
				int32 Changed = 0;
				for (int32 I = 0; I < Before.Num(); ++I)
				{
					const int32 Out = (I / Width) * 2 * Width + I % Width;
					Comparison[Out] = Before[I].WithAlpha(255);
					Comparison[Out + Width] = After[I].WithAlpha(255);
					const int32 RepeatDelta = FMath::Abs(int32(OverhangingBrow[I].G) - Restored[I].G);
					if (FMath::Abs(int32(Before[I].G) - After[I].G) > 6 + RepeatDelta) ++Changed;
				}
				PNG.Reset();
				FImageUtils::PNGCompressImageArray(2 * Width, Height, Comparison, PNG);
				TestTrue(TEXT("Saves matched sculpt captures"), FFileHelper::SaveArrayToFile(PNG, *(Folder / Filename)));
				AddInfo(FString::Printf(TEXT("%s: %d pixels differ beyond repeat noise"), Filename, Changed));
				return Changed;
			};
			const int32 OldChange = SavePair(OriginalBrow, OverhangingBrow, bGameplay ? TEXT("Brow-Gameplay.png") : TEXT("Brow-Close.png"));
			const int32 NewChange = SavePair(OverhangingBrow, RevisedFaceImage, bGameplay ? TEXT("InnerRelief-Gameplay.png") : TEXT("InnerRelief-Close.png"));
			TestTrue(TEXT("Original brow difference remains visible"), OldChange > (bGameplay ? 6 : 800));
			TestTrue(TEXT("Inner relief renders above repeat noise"), NewChange > (bGameplay ? 6 : 800));

			// The initial equipped section predates all switches. Turning off both detail
			// and rounding restores its DAT vertices, UVs, material and texture together.
			App->ToggleFacilityShoulderDetail();
			App->ToggleFacilityShoulder();
			const auto* Stock = Left->GetProcMeshSection(Shell);
			if (!TestTrue(TEXT("Restores DAT indices and vertex count"),
				Stock->ProcIndexBuffer == Original.ProcIndexBuffer && Stock->ProcVertexBuffer.Num() == Original.ProcVertexBuffer.Num())) return false;
			for (int32 I = 0; I < Stock->ProcVertexBuffer.Num(); ++I)
			{
				const auto& A = Stock->ProcVertexBuffer[I];
				const auto& B = Original.ProcVertexBuffer[I];
				if (!TestTrue(TEXT("Original DAT position, normal and UV"), A.Position == B.Position && A.Normal == B.Normal && A.UV0 == B.UV0)) return false;
			}
			UTexture* StockPaint = nullptr;
			const bool bHasStockPaint = Left->GetMaterial(Shell)->GetTextureParameterValue(TEXT("ACETexture"), StockPaint);
			const auto* DatImage = Cast<UTexture2D>(StockPaint);
			if (!TestTrue(TEXT("Stock shoulder wears the original equipped material and 256x64 DAT paint"),
				Left->GetMaterial(Shell) == Material && bHasStockPaint && StockPaint == OriginalPaint &&
				DatImage && DatImage->GetSizeX() == 256 && DatImage->GetSizeY() == 64)) return false;
			const auto StockImage = Snap();
			if (!TestEqual(TEXT("Full stock frame captured"), StockImage.Num(), Width*Height)) return false;
			const int32 StockChange = SavePair(StockImage, OverhangingBrow,
				bGameplay ? TEXT("StockVsDefault-Gameplay.png") : TEXT("StockVsDefault-Close.png"));
			TestTrue(TEXT("Stock and default HD differ in the rendered view"), StockChange > (bGameplay ? 100 : 1000));
			if (bGameplay)
			{
				UProceduralMeshComponent* SetMeshes[] = {Head, Left, Right};
				int32 Slots[3];
				UMaterialInterface* StockMaterials[3];
				for (int32 I = 0; I < 3; ++I)
				{
					Slots[I] = FindSlot(SetMeshes[I],75);
					if (!TestTrue(TEXT("All three Mosswart faces start with DAT geometry"), Slots[I] != INDEX_NONE)) return false;
					StockMaterials[I] = SetMeshes[I]->GetMaterial(Slots[I]);
				}
				// The solo slider is at zero. The full-set switch always selects the approved profile.
				if (!TestTrue(TEXT("Full set enables three equipped pieces"), App->ToggleFacilityMaskSet().Contains(TEXT("3/3")))) return false;
				for (int32 I = 0; I < 3; ++I)
				{
					UTexture* Image = nullptr;
					const auto* Mesh = SetMeshes[I]->GetProcMeshSection(Slots[I]);
					TestTrue(TEXT("Each face has the approved sculpt and HD paint"),
						Mesh->ProcIndexBuffer.Num() == 75*24*24 && Mesh->ProcVertexBuffer.Num() == PreviousFace.Num() &&
						SetMeshes[I]->GetMaterial(Slots[I])->GetTextureParameterValue(TEXT("ACETexture"), Image) && Image == BrowPaint);
					if (I == 1)
						for (int32 V = 0; V < PreviousFace.Num(); ++V)
							if (!Mesh->ProcVertexBuffer.IsValidIndex(V) || Mesh->ProcVertexBuffer[V].Position != PreviousFace[V].Position)
							{ AddError(TEXT("Full set differs from the approved rounded left shoulder.")); return false; }
					TestTrue(TEXT("Each horn section keeps its authored triangles"), FindSlot(SetMeshes[I],18) >= 0);
				}
				const auto SetImage = Snap();
				if (!TestEqual(TEXT("Full set frame captured"), SetImage.Num(), StockImage.Num())) return false;
				SavePair(StockImage, SetImage, TEXT("StockVsHD-WholeSet-Gameplay.png"));
				// Isolate geometry: keep the same approved vertices, with each piece's
				// literal DAT material (including its original texture and lighting settings).
				GeometryOnly->SetWithCurrentPriority(1);
				for (int32 I = 0; I < 3; ++I)
					if (!TestTrue(TEXT("Geometry-only uses the genuine DAT material on each sculpt"),
						SetMeshes[I]->GetMaterial(Slots[I]) == StockMaterials[I] && FindSlot(SetMeshes[I],75*24*24) == Slots[I])) return false;
				const auto ShapeOnlyImage = Snap();
				if (!TestEqual(TEXT("Geometry-only gameplay frame captured"), ShapeOnlyImage.Num(), StockImage.Num())) return false;
				const int32 ShapeChange = SavePair(StockImage, ShapeOnlyImage, TEXT("BasicVsSculpt-WholeSet-Gameplay.png"));
				TestTrue(TEXT("Geometry alone changes the visible set"), ShapeChange > 100);
				GeometryOnly->SetWithCurrentPriority(0);
				if (!TestTrue(TEXT("Full set switches off"), App->ToggleFacilityMaskSet().Contains(TEXT("Stock DAT")))) return false;
				for (int32 I = 0; I < 3; ++I)
					TestTrue(TEXT("Whole set restores each original DAT mesh and material"), FindSlot(SetMeshes[I],75) == Slots[I] &&
						SetMeshes[I]->GetMaterial(Slots[I]) == StockMaterials[I]);
			}
			App->ToggleFacilityShoulder();
			if (!TestTrue(TEXT("Restores the rounded HD shoulder for the next view"),
				App->ToggleFacilityMaskTexture().Contains(TEXT("High-resolution")))) return false;
		}
		App->ToggleFacilityShoulderDetail();
	}
	// Exercise detail independently, and check both orders for the two switches.
	if (Left->GetProcMeshSection(Shell)->ProcIndexBuffer.Num()!=75) App->ToggleFacilityShoulder();
	App->ToggleFacilityShoulderDetail();
	TestEqual(TEXT("Face sculpt also works on the original shell"),Left->GetProcMeshSection(Shell)->ProcIndexBuffer.Num(),75*24*24);
	App->ToggleFacilityShoulder();
	TestEqual(TEXT("Rounding preserves the active sculpt"),Left->GetProcMeshSection(Shell)->ProcIndexBuffer.Num(),75*24*24);
	App->ToggleFacilityShoulder();
	App->ToggleFacilityShoulderDetail();
	TestTrue(TEXT("Both switches off restore original paint and mesh"),Left->GetMaterial(Shell)==Material &&
		Left->GetProcMeshSection(Shell)->ProcIndexBuffer==Original.ProcIndexBuffer);
	// Re-equipping a different item must release this fixture's preview.
	Object.Appearance.AnimPartChanges.RemoveAll([](const auto& Change){return Change.PartIndex==23;});
	if (!TestTrue(TEXT("Whole set enabled before equipment update"), App->ToggleFacilityMaskSet().Contains(TEXT("3/3")))) return false;
	App->ApplyWorldObject(Object,100.f);
	TestTrue(TEXT("Changing gear retains HD on the other two matching pieces"), FindSlot(Head,75*24*24)>=0 &&
		FindSlot(Right,75*24*24)>=0 && FindSlot(Left,75*24*24)==INDEX_NONE);
	TestTrue(TEXT("Re-equipping the missing mask reapplies full-set HD"), App->ReplacePartGfxObj(23, FFacilityShoulderPreview::MosswartHead) &&
		FindSlot(Left,75*24*24)>=0);
	App->ToggleFacilityMaskSet();
	Object.Appearance.AnimPartChanges.RemoveAll([](const auto& Change){return Change.PartIndex==24;});
	App->ApplyWorldObject(Object,100.f);
	TestTrue(TEXT("Different gear stays its own shape"),!App->ToggleFacilityShoulder().Contains(TEXT("rounded")));
	return !HasAnyErrors();
}
#endif
