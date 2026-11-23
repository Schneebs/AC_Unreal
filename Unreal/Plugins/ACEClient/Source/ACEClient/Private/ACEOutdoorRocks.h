#pragma once

class AACELandblockActor;
struct FACEBuiltLandblockMesh;
namespace ACEOutdoorVegetation { class FGroundSampler; }

namespace ACEOutdoorRocks
{
#if WITH_EDITOR
	void Attach(AACELandblockActor& Block, const FACEBuiltLandblockMesh& Land,
		ACEOutdoorVegetation::FGroundSampler& Sampler, float WorldScale);
#endif
}
