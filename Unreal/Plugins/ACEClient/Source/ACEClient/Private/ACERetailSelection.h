#pragma once

#include "ACESession.h"
#include "UI/ACERadarVisuals.h"

namespace ACERetailSelection
{
    enum class EKind { Item, Compass, Monster, Player, UnopenedCorpse };

    inline bool Matches(const FACESession& Session, const FACEWorldObject& Object, EKind Kind,
        bool PhysicalCombat, const TSet<int32>* OpenedCorpses = nullptr)
    {
        if (!Object.IsSelectableWorldObject() || !Object.Position.IsValid() || Object.Guid == Session.GetPlayerGuid()
            || Object.IsCloaked() || Object.IsHiddenAdmin()) return false;

        const bool Landmark = (Object.ObjectDescriptionFlags &
            (ACEObjectDescFlag::Portal | ACEObjectDescFlag::LifeStone | ACEObjectDescFlag::BindStone)) != 0;
        const bool Radar = ACERadarVisuals::HasRadarBehavior(Object);
        switch (Kind)
        {
        case EKind::Item:
            return Landmark || (Object.RadarBehavior == ACERadarBehavior::Undefined
                && !Object.bIsPlayer && !(Object.ItemType & ACEItemType::Creature));
        case EKind::UnopenedCorpse:
            return Object.IsCorpse() && (!OpenedCorpses || !OpenedCorpses->Contains(Object.Guid));
        case EKind::Player:
            return Object.bIsPlayer && Radar;
        case EKind::Compass:
            if (!Radar && !Landmark) return false;
            if (!PhysicalCombat) return true;
            if (Object.PhysicsState & ACEPhysicsState::ReportCollisionsAsEnvironment) return false;
            break;
        case EKind::Monster:
            if (!Radar) return false;
            break;
        }
        return !Object.IsVendor() && !Object.PetOwnerId && Session.IsCombatTarget(Object.Guid)
            && !Session.GetFellowship().Members.ContainsByPredicate(
                [&](const FACEFellowshipMember& Member) { return Member.Guid == Object.Guid; });
    }

    struct FOrder
    {
        double Distance;
        int32 Guid;

        bool operator<(const FOrder& Other) const
        {
            return Distance == Other.Distance ? uint32(Guid) < uint32(Other.Guid) : Distance < Other.Distance;
        }
    };

    // CPlayerSystem::SelectNext and Farther compare the current object's position
    // even when it belongs to another category. Keep the wrap candidate in the
    // same pass so cycling never copies or sorts the session's object records.
    inline int32 Find(const FACESession& Session, const FACEPosition& Self, EKind Kind, int32 Direction,
        int32 ExcludeGuid = 0, bool PhysicalCombat = false, const TSet<int32>* OpenedCorpses = nullptr)
    {
        if (!Self.IsValid()) return 0;
        const auto& Objects = Session.GetWorldObjects();
        const FVector Origin = Self.ToUnrealLocation(1.f);
        const double RangeSquared = FMath::Square(ACERadarVisuals::RangeAc(Self.CellId));
        const auto* Current = Direction ? Objects.Find(Session.GetSelectedObject().Guid) : nullptr;
        FOrder Pivot{};
        if (Current && Current->bHasPosition && Current->Position.IsValid()
            && !Current->ContainerId && !Current->WielderId && !Current->ParentGuid)
        {
            const FVector Delta = Current->Position.ToUnrealLocation(1.f) - Origin;
            Pivot = {Delta.Size2D() + 1.2 * FMath::Abs(Delta.Z), Current->Guid};
        }

        // Without a world selection, retail starts Previous at the nearest
        // object and Next at the farthest. Closest always starts at the near end.
        const bool WantLargest = Pivot.Guid ? Direction < 0 : Direction > 0;
        FOrder Best{}, Wrap{};
        for (const auto& Pair : Objects)
        {
            const FACEWorldObject& Object = Pair.Value;
            if (Object.Guid == ExcludeGuid || !Object.bHasPosition) continue;
            const FVector Delta = Object.Position.ToUnrealLocation(1.f) - Origin;
            const double XY = Delta.SizeSquared2D();
            if (XY > RangeSquared || !Matches(Session, Object, Kind, PhysicalCombat, OpenedCorpses)) continue;
            const FOrder Candidate{FMath::Sqrt(XY) + 1.2 * FMath::Abs(Delta.Z), Object.Guid};
            const bool Beyond = !Pivot.Guid || (Direction < 0 ? Candidate < Pivot : Pivot < Candidate);
            FOrder& Choice = Beyond ? Best : Wrap;
            if (!Choice.Guid || (WantLargest ? Choice < Candidate : Candidate < Choice)) Choice = Candidate;
        }
        return Best.Guid ? Best.Guid : Wrap.Guid;
    }
}
