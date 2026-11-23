#include "ACEOutdoorRocks.h"

#if WITH_EDITOR
#include "ACEOutdoorVegetation.h"
#include "ACELandblockActor.h"
#include "ACETypes.h"
#include "Dat/ACELandblockMeshBuilder.h"
#include "ProceduralMeshComponent.h"

namespace
{
	struct FStoneProfile { float Chance; float MinRadius; float MaxRadius; };

	constexpr FStoneProfile StoneProfile(uint32 Type)
	{
		switch (Type)
		{
		case 0x00: return {.19f, .034f, .122f}; // Barren rock
		case 0x01: return {.042f, .022f, .055f}; // Grassland
		case 0x03: return {.020f, .016f, .042f}; // Lush grass
		case 0x06: return {.15f, .04f, .095f};  // Obsidian
		case 0x07: return {.14f, .020f, .052f}; // Packed dirt
		case 0x08: return {.21f, .025f, .080f}; // Patchy dirt
		case 0x09: return {.072f, .025f, .064f}; // Patchy grassland
		case 0x0B: return {.10f, .022f, .055f}; // Grey sand
		case 0x0C: return {.32f, .038f, .145f}; // Rock-strewn sand
		case 0x0D: return {.17f, .035f, .110f}; // Sedimentary rock
		case 0x0E: return {.24f, .038f, .115f}; // Semi-barren rock
		case 0x15: return {.042f, .020f, .060f}; // Forest soil
		case 0x18: return {.14f, .025f, .070f}; // Clay
		case 0x19: return {.10f, .035f, .095f}; // Cooled flanks of molten terrain
		case 0x1A: return {.21f, .036f, .125f}; // Cooled lava
		case 0x1E: return {.11f, .024f, .075f}; // Olthoi ground
		case 0x1F: return {.24f, .030f, .100f}; // Desolate Lands
		default: return {};
		}
	}
}

void ACEOutdoorRocks::Attach(AACELandblockActor& Block, const FACEBuiltLandblockMesh& Land,
	ACEOutdoorVegetation::FGroundSampler& Sampler, float WorldScale)
{
	const FName Tag(TEXT("ACEOutdoorGroundRocks"));
	for (const auto* Component : TInlineComponentArray<UProceduralMeshComponent*>(&Block))
		if (Component->ComponentHasTag(Tag)) return;
	auto* Material = ACEOutdoorVegetation::GetGroundCoverMaterial();
	if (!Material) return;

	constexpr int32 Axis = 96, Candidates = Axis * Axis, MaxStones = 1000;
	constexpr float Gap = FACELandblockMeshBuilder::LandblockSize / Axis;
	const uint32 BlockSeed = static_cast<uint32>(Block.LandblockId);
	FRandomStream Random(int32(HashCombineFast(BlockSeed, 0x581930f9u)));
	const int32 Offset = Random.RandRange(0, Candidates - 1);
	TArray<FVector> Positions, Normals;
	TArray<int32> Triangles;
	TArray<FLinearColor> Colors;
	int32 Count = 0;
	for (int32 Candidate = 0; Candidate < Candidates && Count < MaxStones; ++Candidate)
	{
		// A coprime stride visits the grid without concentrating the cap in one corner.
		const int32 Index = (Candidate * 8191 + Offset) % Candidates;
		const float X = (Index / Axis + Random.FRandRange(.03f, .97f)) * Gap;
		const float Y = (Index % Axis + Random.FRandRange(.03f, .97f)) * Gap;
		const float TX = X / FACELandblockMeshBuilder::CellSize;
		const float TY = Y / FACELandblockMeshBuilder::CellSize;
		const int32 CellX = int32(TX), CellY = int32(TY);
		const auto* GroundTile = Sampler.GetTile(CellX, CellY);
		if (!GroundTile) continue;
		const float U = TX - CellX, V = TY - CellY;
		const FVector4f W = GroundTile->SampleWeights(U, V);
		if (W.X + W.Y + W.Z + W.W < .95f) continue; // Keep authored road tread clear.
		float Choice = Random.FRand();
		uint32 Type = 0;
		FStoneProfile Profile{};
		for (int32 Layer = 0; Layer < 4; ++Layer)
		{
			const uint32 CandidateType = GroundTile->Types[Layer];
			const FStoneProfile CandidateProfile = StoneProfile(CandidateType);
			Choice -= W[Layer] * CandidateProfile.Chance;
			if (Choice < 0.f) { Type = CandidateType; Profile = CandidateProfile; break; }
		}
		if (Profile.Chance == 0.f) continue;

		const FLinearColor Paint = GroundTile->SampleColor(U, V);
		if ((Type == 0x01 || Type == 0x03 || Type == 0x09 || Type == 0x15) &&
			Paint.G > 1.22f * Paint.R) continue;
		if (Type == 0x19 && Paint.R > .10f && Paint.R > 2.f * Paint.B) continue;
		float Height = 0.f;
		FVector NormalAc;
		if (!FACELandblockMeshBuilder::SampleHeightAc(Land, X, Y, Height, &NormalAc) || NormalAc.Z < .69f)
			continue;

		const FVector Center = FACEPosition::AceVectorToUnreal(FVector(X, Y, Height), WorldScale);
		const FVector Up = FACEPosition::AceVectorToUnreal(NormalAc, 1.f).GetSafeNormal();
		const FMatrix Axes = FRotationMatrix::MakeFromZ(Up);
		const FVector East = Axes.GetUnitAxis(EAxis::X), North = Axes.GetUnitAxis(EAxis::Y);
		const float Size = FMath::Lerp(Profile.MinRadius, Profile.MaxRadius, FMath::Square(Random.FRand())) * WorldScale;
		const float TopHeight = Size * Random.FRandRange(.30f, .67f);
		const float Angle = Random.FRandRange(0.f, UE_TWO_PI);
		const float Flatten = Random.FRandRange(.67f, 1.f);
		const float Lightness = Paint.GetLuminance();
		const bool bDark = Type == 0x06 || Type == 0x19;
		const FLinearColor Neutral = bDark ? FLinearColor(.036f, .041f, .052f) :
			FLinearColor(.16f, .145f, .115f) * FMath::Clamp(.75f + Lightness, .75f, 1.5f);
		const FLinearColor Tone = FMath::Lerp(Paint, Neutral, .40f) * Random.FRandRange(.75f, 1.35f);
		FVector Rock[10];
		for (int32 Side = 0; Side < 5; ++Side)
		{
			const float Direction = Angle + Side * (UE_TWO_PI / 5.f) + Random.FRandRange(-.17f, .17f);
			const FVector Radial = East * FMath::Cos(Direction) + North * (FMath::Sin(Direction) * Flatten);
			const FVector Edge = Radial * (Size * Random.FRandRange(.79f, 1.18f));
			Rock[Side] = Center + Edge - Up * (TopHeight * .23f);
			Rock[Side + 5] = Center + Edge * Random.FRandRange(.45f, .74f) +
				Up * (TopHeight * Random.FRandRange(.66f, 1.2f));
		}
		auto Face = [&](int32 A, int32 B, int32 C)
		{
			const FVector Normal = FVector::CrossProduct(Rock[B] - Rock[A], Rock[C] - Rock[A]).GetSafeNormal();
			const FLinearColor FaceColor = Tone * (.82f + .18f * FMath::Max(0., FVector::DotProduct(Normal, Up)));
			for (int32 I : {A, C, B})
			{
				Triangles.Add(Positions.Num());
				Positions.Add(Rock[I]);
				Normals.Add((Normal + Up * .19).GetSafeNormal());
				Colors.Add(FaceColor);
			}
		};
		for (int32 Side = 0; Side < 5; ++Side)
		{
			const int32 Next = (Side + 1) % 5;
			Face(Side, Next, Next + 5);
			Face(Side, Next + 5, Side + 5);
		}
		for (int32 Corner = 6; Corner < 9; ++Corner) Face(5, Corner, Corner + 1);
		++Count;
	}
	if (Triangles.IsEmpty()) return;

	auto* Mesh = NewObject<UProceduralMeshComponent>(&Block, Tag);
	Mesh->ComponentTags.Add(Tag);
	Mesh->SetupAttachment(Block.GetRootComponent());
	Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Mesh->SetGenerateOverlapEvents(false);
	Mesh->SetCanEverAffectNavigation(false);
	Mesh->SetCastShadow(false);
	Mesh->SetCullDistance(FACELandblockMeshBuilder::LandblockSize * WorldScale);
	Mesh->SetMaterial(0, Material);
	Mesh->CreateMeshSection_LinearColor(0, Positions, Triangles, Normals, {}, Colors, {}, false, false);
	Mesh->RegisterComponent();
}
#endif
