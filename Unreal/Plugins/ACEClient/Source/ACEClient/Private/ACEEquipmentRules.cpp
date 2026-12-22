#include "ACEEquipmentRules.h"
#include "ACEClientSubsystem.h"

int64 ACEEquipmentRules::ResolveWieldLocation(const UACEClientSubsystem& Client, const FACEWorldObject& Obj, int64 PreferredSlotMask)
{
	if (PreferredSlotMask == ACEEquipMask::Shield && ACEEquipmentRules::CanWieldInSlot(Obj, PreferredSlotMask))
		return ACEEquipMask::Shield;
	if (Obj.ValidLocations == 0)
	{
		return 0;
	}
	// Armor / clothing: ACE expects the full ValidLocations mask.
	if ((Obj.ItemType & (ACEItemType::Armor | ACEItemType::Clothing)) != 0)
	{
		return Obj.ValidLocations;
	}

	auto SlotOccupied = [&Client](int64 Bit) -> bool
	{
		if (Bit == 0)
		{
			return false;
		}
		for (const FACEWorldObject& Eq : Client.GetEquippedItems())
		{
			if ((Eq.CurrentWieldedLocation & Bit) != 0)
			{
				return true;
			}
		}
		return false;
	};

	auto PickDual = [&](int64 Left, int64 Right) -> int64
	{
		const int64 Both = Left | Right;
		if ((Obj.ValidLocations & Both) == 0)
		{
			return 0;
		}
		if (PreferredSlotMask != 0 && (Obj.ValidLocations & PreferredSlotMask) != 0
			&& (PreferredSlotMask & Both) != 0 && !SlotOccupied(PreferredSlotMask))
		{
			return PreferredSlotMask;
		}
		const bool bCanLeft = (Obj.ValidLocations & Left) != 0;
		const bool bCanRight = (Obj.ValidLocations & Right) != 0;
		if (bCanLeft && !SlotOccupied(Left))
		{
			return Left;
		}
		if (bCanRight && !SlotOccupied(Right))
		{
			return Right;
		}
		// Both occupied (or only one valid and occupied) — return preferred/left for swap.
		if (PreferredSlotMask != 0 && (Obj.ValidLocations & PreferredSlotMask) != 0
			&& (PreferredSlotMask & Both) != 0)
		{
			return PreferredSlotMask;
		}
		if (bCanLeft)
		{
			return Left;
		}
		if (bCanRight)
		{
			return Right;
		}
		return 0;
	};

	if (const int64 Finger = PickDual(ACEEquipMask::FingerWearLeft, ACEEquipMask::FingerWearRight))
	{
		return Finger;
	}
	if (const int64 Wrist = PickDual(ACEEquipMask::WristWearLeft, ACEEquipMask::WristWearRight))
	{
		return Wrist;
	}

	// Never return a multi-bit doll mask (e.g. full ShirtWear) as the wield location —
	// ACE clothing/armor already returned ValidLocations above; other wearables need a bit.
	auto IsSingleBit = [](int64 M) { return M != 0 && (M & (M - 1)) == 0; };
	if (PreferredSlotMask != 0 && (Obj.ValidLocations & PreferredSlotMask) != 0
		&& IsSingleBit(PreferredSlotMask))
	{
		return PreferredSlotMask;
	}
	if (PreferredSlotMask != 0)
	{
		const int64 Overlap = Obj.ValidLocations & PreferredSlotMask;
		if (IsSingleBit(Overlap))
		{
			return Overlap;
		}
		// Multi-bit overlap (shirt core): use the object's authored ValidLocations.
		if (Overlap != 0)
		{
			return Obj.ValidLocations;
		}
	}
	static const int64 Priority[] = {
		ACEEquipMask::Held,
		ACEEquipMask::MeleeWeapon,
		ACEEquipMask::TwoHanded,
		ACEEquipMask::MissileWeapon,
		ACEEquipMask::Shield,
		ACEEquipMask::MissileAmmo,
		ACEEquipMask::HeadWear,
		ACEEquipMask::ChestArmor,
		ACEEquipMask::ChestWear,
		ACEEquipMask::AbdomenArmor,
		ACEEquipMask::UpperArmArmor,
		ACEEquipMask::LowerArmArmor,
		ACEEquipMask::HandWear,
		ACEEquipMask::UpperLegArmor,
		ACEEquipMask::LowerLegArmor,
		ACEEquipMask::FootWear,
		ACEEquipMask::NeckWear,
		ACEEquipMask::WristWearLeft,
		ACEEquipMask::WristWearRight,
		ACEEquipMask::FingerWearLeft,
		ACEEquipMask::FingerWearRight,
	};
	for (const int64 Bit : Priority)
	{
		if ((Obj.ValidLocations & Bit) != 0)
		{
			return Bit;
		}
	}
	return Obj.ValidLocations;
}
