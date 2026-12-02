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
	// A faceted stone: Sides points at ground level (sunk by Bury x height) and a smaller top ring.
	// Moss greens the faces that look up.
	auto AddRock = [&](const FVector& Center, const FVector& Up, float Size, float TopHeight, const FLinearColor& Tone,
		float Angle, float Flatten, int32 Sides, float Moss, float Bury)
	{
		const FMatrix Axes = FRotationMatrix::MakeFromZ(Up);
		const FVector East = Axes.GetUnitAxis(EAxis::X), North = Axes.GetUnitAxis(EAxis::Y);
		const FLinearColor MossTone(.045f, .075f, .022f);
		FVector Rock[16];
		for (int32 Side = 0; Side < Sides; ++Side)
		{
			const float Direction = Angle + Side * (UE_TWO_PI / Sides) + Random.FRandRange(-.17f, .17f);
			const FVector Radial = East * FMath::Cos(Direction) + North * (FMath::Sin(Direction) * Flatten);
			const FVector Edge = Radial * (Size * Random.FRandRange(.79f, 1.18f));
			Rock[Side] = Center + Edge - Up * (TopHeight * Bury);
			Rock[Side + Sides] = Center + Edge * Random.FRandRange(.45f, .74f) +
				Up * (TopHeight * Random.FRandRange(.66f, 1.2f));
		}
		auto Face = [&](int32 A, int32 B, int32 C)
		{
			const FVector Normal = FVector::CrossProduct(Rock[B] - Rock[A], Rock[C] - Rock[A]).GetSafeNormal();
			const float Facing = FMath::Max(0., FVector::DotProduct(Normal, Up));
			const FLinearColor FaceColor = FMath::Lerp(Tone, MossTone, Moss * FMath::SmoothStep(.35f, .9f, Facing)) * (.82f + .18f * Facing);
			for (int32 I : {A, C, B})
			{
				Triangles.Add(Positions.Num());
				Positions.Add(Rock[I]);
				Normals.Add((Normal + Up * .19).GetSafeNormal());
				Colors.Add(FaceColor);
			}
		};
		for (int32 Side = 0; Side < Sides; ++Side)
		{
			const int32 Next = (Side + 1) % Sides;
			Face(Side, Next, Next + Sides);
			Face(Side, Next + Sides, Side + Sides);
		}
		for (int32 Corner = Sides + 1; Corner < 2 * Sides - 1; ++Corner) Face(Sides, Corner, Corner + 1);
	};
	// A weathered, rounded stone: a sunk base ring, a bulging shoulder, a shallow crown and a top point,
	// shaded smooth like an ellipsoid (7 sides, 35 triangles). Moss and lichen gather on top.
	auto AddRoundStone = [&](FRandomStream& Shape, const FVector& Center, const FVector& Up, float Radius, float Height,
		const FLinearColor& Tone, float Moss)
	{
		constexpr int32 Sides = 7;
		const FMatrix Axes = FRotationMatrix::MakeFromZ(Up);
		const FVector East = Axes.GetUnitAxis(EAxis::X), North = Axes.GetUnitAxis(EAxis::Y);
		const float Angle = Shape.FRandRange(0.f, UE_TWO_PI), Flatten = Shape.FRandRange(.6f, .95f);
		const FVector Lean = (East * Shape.FRandRange(-.18f, .18f) + North * Shape.FRandRange(-.18f, .18f)) * Radius;
		const FLinearColor MossTone(.07f, .095f, .035f), Lichen(.33f, .32f, .26f);
		constexpr float RingHeight[3] = {-.25f, .40f, .82f}, RingWidth[3] = {.92f, 1.f, .62f};
		const int32 Start = Positions.Num();
		for (int32 Ring = 0; Ring < 3; ++Ring)
			for (int32 Side = 0; Side < Sides; ++Side)
			{
				const float Direction = Angle + Side * (UE_TWO_PI / Sides) + Shape.FRandRange(-.2f, .2f);
				const FVector Radial = East * FMath::Cos(Direction) + North * (FMath::Sin(Direction) * Flatten);
				const float Reach = Radius * RingWidth[Ring] * Shape.FRandRange(.86f, 1.12f);
				const FVector P = Center + Radial * Reach + Up * (Height * RingHeight[Ring] * Shape.FRandRange(.9f, 1.1f)) +
					Lean * FMath::Max(0.f, RingHeight[Ring]);
				constexpr float Rise[3] = {-.15f, .35f, .80f};
				const FVector Normal = (Radial * (1.f - Rise[Ring]) + Up * (Rise[Ring] + .1f)).GetSafeNormal();
				const float Top = FMath::Max(0.f, float(FVector::DotProduct(Normal, Up)));
				FLinearColor Color = FMath::Lerp(Tone, MossTone, Moss * FMath::SmoothStep(.5f, .95f, Top));
				if (Shape.FRand() < .25f) Color = FMath::Lerp(Color, Lichen, .35f * Top);
				Positions.Add(P);
				Normals.Add(Normal);
				Colors.Add(Color * (.78f + .22f * Top));
			}
		const int32 Peak = Positions.Num();
		Positions.Add(Center + Up * Height * Shape.FRandRange(.92f, 1.05f) + Lean);
		Normals.Add(Up);
		Colors.Add(FMath::Lerp(Tone, MossTone, Moss));
		for (int32 Ring = 0; Ring < 2; ++Ring)
			for (int32 Side = 0; Side < Sides; ++Side)
			{
				const int32 A = Start + Ring * Sides + Side, B = Start + Ring * Sides + (Side + 1) % Sides;
				Triangles.Append({A, B + Sides, B, A, A + Sides, B + Sides});
			}
		for (int32 Side = 0; Side < Sides; ++Side)
			Triangles.Append({Start + 2 * Sides + Side, Peak, Start + 2 * Sides + (Side + 1) % Sides});
	};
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
		const float Size = FMath::Lerp(Profile.MinRadius, Profile.MaxRadius, FMath::Square(Random.FRand())) * WorldScale;
		const float TopHeight = Size * Random.FRandRange(.30f, .67f);
		const float Angle = Random.FRandRange(0.f, UE_TWO_PI);
		const float Flatten = Random.FRandRange(.67f, 1.f);
		const float Lightness = Paint.GetLuminance();
		const bool bDark = Type == 0x06 || Type == 0x19;
		const FLinearColor Neutral = bDark ? FLinearColor(.036f, .041f, .052f) :
			FLinearColor(.16f, .145f, .115f) * FMath::Clamp(.75f + Lightness, .75f, 1.5f);
		const FLinearColor Tone = FMath::Lerp(Paint, Neutral, .40f) * Random.FRandRange(.75f, 1.35f);
		AddRock(Center, Up, Size, TopHeight, Tone, Angle, Flatten, 5, 0.f, .23f);
		++Count;
	}
	// Grassland stones: stony patches tens of metres across (and a thin scatter elsewhere) hold
	// clusters of pebbles to fist-sized stones, and now and then a shoe- to loaf-sized stone that pokes through the grass.
	{
		FRandomStream Field(int32(HashCombineFast(BlockSeed, 0x2c1b3c6du)));
		constexpr int32 GrassAxis = 48, MaxGrassStones = 900;
		constexpr float GrassGap = FACELandblockMeshBuilder::LandblockSize / GrassAxis;
		const FVector2D Origin = FVector2D(double((Block.LandblockId >> 24) & 255u), double((Block.LandblockId >> 16) & 255u)) *
			FACELandblockMeshBuilder::LandblockSize;
		int32 GrassStones = 0;
		for (int32 Index = 0; Index < GrassAxis * GrassAxis && GrassStones < MaxGrassStones; ++Index)
		{
			const float X = (Index / GrassAxis + Field.FRandRange(.05f, .95f)) * GrassGap;
			const float Y = (Index % GrassAxis + Field.FRandRange(.05f, .95f)) * GrassGap;
			const float Roll = Field.FRand(), BigRoll = Field.FRand();
			const FVector2D World = Origin + FVector2D(X, Y);
			const float Stony = FMath::SmoothStep(.18f, .55f, FMath::PerlinNoise2D(World * .021 + FVector2D(13.7, -4.1)) +
				.35f * FMath::PerlinNoise2D(World * .09 + FVector2D(-8.2, 2.9)));
			// Clusters per 4 m square: about one in three inside stony patches, one in thirty elsewhere.
			if (Roll >= FMath::Lerp(.035f, .34f, Stony)) continue;
			const float TX = X / FACELandblockMeshBuilder::CellSize, TY = Y / FACELandblockMeshBuilder::CellSize;
			const int32 CellX = int32(TX), CellY = int32(TY);
			const auto* GroundTile = Sampler.GetTile(CellX, CellY);
			if (!GroundTile) continue;
			const float U = TX - CellX, V = TY - CellY;
			const FVector4f W = GroundTile->SampleWeights(U, V);
			if (W.X + W.Y + W.Z + W.W < .95f) continue;
			float Grassy = 0.f;
			for (int32 Layer = 0; Layer < 4; ++Layer)
			{
				const uint32 T = GroundTile->Types[Layer];
				if (T == 0x01 || T == 0x03 || T == 0x09 || T == 0x15) Grassy += W[Layer];
			}
			if (Grassy < .6f) continue;
			(void)BigRoll; // Kept so the pebble layout stays as it was.
			const int32 Pieces = Field.RandRange(2, 6);
			const FLinearColor Stone = FMath::Lerp(FLinearColor(.105f, .102f, .095f), FLinearColor(.14f, .122f, .098f), Field.FRand());
			for (int32 Piece = 0; Piece < Pieces; ++Piece)
			{
				const float Spread = Field.FRandRange(.15f, .9f);
				const float Around = Field.FRandRange(0.f, UE_TWO_PI);
				const float SX = X + Spread * FMath::Cos(Around), SY = Y + Spread * FMath::Sin(Around);
				float Height = 0.f;
				FVector NormalAc;
				if (!FACELandblockMeshBuilder::SampleHeightAc(Land, SX, SY, Height, &NormalAc) || NormalAc.Z < .72f) continue;
				const FVector Center = FACEPosition::AceVectorToUnreal(FVector(SX, SY, Height), WorldScale);
				const FVector Up = FACEPosition::AceVectorToUnreal(NormalAc, 1.f).GetSafeNormal();
				const float Size = FMath::Lerp(.04f, .13f, FMath::Square(Field.FRand())) * WorldScale;
				const FLinearColor Tone = Stone * Field.FRandRange(.8f, 1.2f);
				AddRock(Center, Up, Size, Size * Field.FRandRange(.45f, .80f), Tone,
					Field.FRandRange(0.f, UE_TWO_PI), Field.FRandRange(.65f, 1.f), 5, Field.FRandRange(0.f, .2f), .20f);
				++GrassStones;
			}
		}
		// Meadow stones, 20-50 cm across, that poke through the grass: the grass leaves a ring around each
		// (ACEOutdoorVegetation::MeadowStoneAt), with a pebble or two beside it.
		int32 MeadowStones = 0;
		const int32 GX0 = FMath::RoundToInt32(Origin.X / ACEOutdoorVegetation::MeadowStoneGrid);
		const int32 GY0 = FMath::RoundToInt32(Origin.Y / ACEOutdoorVegetation::MeadowStoneGrid);
		for (int32 Index = 0; Index < GrassAxis * GrassAxis; ++Index)
		{
			ACEOutdoorVegetation::FMeadowStone Meadow;
			if (!ACEOutdoorVegetation::MeadowStoneAt(GX0 + Index / GrassAxis, GY0 + Index % GrassAxis, Meadow)) continue;
			const FVector2D Local = Meadow.Center - Origin;
			const float TX = Local.X / FACELandblockMeshBuilder::CellSize, TY = Local.Y / FACELandblockMeshBuilder::CellSize;
			const int32 CellX = int32(TX), CellY = int32(TY);
			const auto* GroundTile = Sampler.GetTile(CellX, CellY);
			if (!GroundTile) continue;
			const FVector4f W = GroundTile->SampleWeights(TX - CellX, TY - CellY);
			if (W.X + W.Y + W.Z + W.W < .95f) continue; // No stones on roads.
			float Height = 0.f;
			FVector NormalAc;
			if (!FACELandblockMeshBuilder::SampleHeightAc(Land, Local.X, Local.Y, Height, &NormalAc) || NormalAc.Z < .66f ||
				FACELandblockMeshBuilder::GetWaterDepthAc(Land, Local.X, Local.Y) > .05f) continue;
			FRandomStream Shape(int32(Meadow.Seed));
			const FVector Up = FACEPosition::AceVectorToUnreal(NormalAc, 1.f).GetSafeNormal();
			// Weathered grey stone, a little warm or cool.
			const FLinearColor Tone = FMath::Lerp(FLinearColor(.13f, .125f, .113f), FLinearColor(.21f, .19f, .16f), Shape.FRand());
			AddRoundStone(Shape, FACEPosition::AceVectorToUnreal(FVector(Local.X, Local.Y, Height), WorldScale), Up,
				Meadow.Radius * WorldScale, Meadow.Height * WorldScale, Tone, Shape.FRandRange(.1f, .6f));
			Random = Shape; // AddRock jitters with Random.
			++MeadowStones;
			for (int32 Pebble = Shape.RandRange(0, 2); Pebble > 0; --Pebble)
			{
				const float Around = Shape.FRandRange(0.f, UE_TWO_PI), Spread = Meadow.Radius + Shape.FRandRange(.06f, .25f);
				const float SX = Local.X + Spread * FMath::Cos(Around), SY = Local.Y + Spread * FMath::Sin(Around);
				float PebbleHeight = 0.f;
				if (!FACELandblockMeshBuilder::SampleHeightAc(Land, SX, SY, PebbleHeight, nullptr)) continue;
				const float Size = Shape.FRandRange(.04f, .09f) * WorldScale;
				AddRock(FACEPosition::AceVectorToUnreal(FVector(SX, SY, PebbleHeight), WorldScale), Up, Size, Size * Shape.FRandRange(.5f, .8f),
					Tone * Shape.FRandRange(.85f, 1.15f), Shape.FRandRange(0.f, UE_TWO_PI), Shape.FRandRange(.65f, 1.f), 5, 0.f, .2f);
			}
		}
		UE_LOG(LogTemp, Verbose, TEXT("ACE ground rocks %08X: %d stones, %d pebbles in grass, %d meadow stones"), Block.LandblockId, Count,
			GrassStones, MeadowStones);
	}
	if (Triangles.IsEmpty()) return;

	auto* Mesh = NewObject<UProceduralMeshComponent>(&Block, Tag);
	Mesh->ComponentTags.Add(Tag);
	Mesh->SetupAttachment(Block.GetRootComponent());
	Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Mesh->SetGenerateOverlapEvents(false);
	Mesh->SetCanEverAffectNavigation(false);
	Mesh->SetCastShadow(true); // Grounds the half-buried rocks in the grass.
	Mesh->SetCullDistance(FACELandblockMeshBuilder::LandblockSize * WorldScale);
	Mesh->SetMaterial(0, Material);
	Mesh->CreateMeshSection_LinearColor(0, Positions, Triangles, Normals, {}, Colors, {}, false, false);
	Mesh->RegisterComponent();
}
#endif
