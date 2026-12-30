#pragma once

#include <optional>
#include <span>
#include <vector>

namespace Util::World
{
    bool IsBlockingDoor(const RE::TESObjectREFR* a_ref);
    // True if a walking actor can get past a ray hit on a_hitRef (anything but statics, furniture and blocking doors)
    bool CanWalkPast(const RE::TESObjectREFR* a_hitRef);

    RE::NiPoint3 ClosestPointOnSegment(const RE::NiPoint3& a_point, const RE::NiPoint3& a_a, const RE::NiPoint3& a_b);
    RE::NiPoint3 ClosestPointOnTriangle(const RE::NiPoint3& a_point, const RE::NiPoint3& a_a, const RE::NiPoint3& a_b, const RE::NiPoint3& a_c);

    // Bounded Dijkstra over loaded navmesh triangles from an origin actor, respecting
    // closed/locked doors so furniture around corners, down hallways, or behind unlocked
    // doors is reachable while rooms behind locked/barred doors are excluded.
    class NavmeshReachability
    {
      public:
        struct BoundaryEdge
        {
            RE::NiPoint3 v0;
            RE::NiPoint3 v1;
            RE::NiPoint3 mid;
            RE::NiPoint3 entryPoint;
            glm::vec2 outward;
            float triWalkDist;
        };

        NavmeshReachability(RE::Actor* a_originActor, float a_maxWalkDistance, std::span<const RE::TESObjectREFR* const> a_blockedDoors, std::span<const RE::TESObjectREFR* const> a_ignoredRefs);

        [[nodiscard]] bool HasNavmesh() const noexcept { return hasNavmesh; }
        [[nodiscard]] RE::TESObjectCELL* GetOriginCell() const noexcept { return originCell; }
        [[nodiscard]] const RE::NiPoint3& GetOriginPos() const noexcept { return originPos; }
        [[nodiscard]] std::span<const RE::TESObjectREFR* const> GetIgnoredRefs() const noexcept { return ignoredRefs; }
        [[nodiscard]] std::span<const BoundaryEdge> GetBoundaryEdges() const noexcept { return boundaryEdges; }

        [[nodiscard]] std::optional<float> GetWalkDistance(const RE::NiPoint3& a_targetPos, const RE::TESObjectREFR* a_furnitureRef, float a_snapRadius) const;

      private:
        struct ReachedTriangle
        {
            RE::NiPoint3 v0;
            RE::NiPoint3 v1;
            RE::NiPoint3 v2;
            RE::NiPoint3 min;
            RE::NiPoint3 max;
            RE::NiPoint3 entryPoint;
            float walkDist;
        };

        static constexpr std::uint64_t MakeTriKey(RE::FormID a_meshID, std::uint16_t a_tri) noexcept
        {
            return (static_cast<std::uint64_t>(a_meshID) << 16) | a_tri;
        }

        bool IsEdgeBlockedByDoor(const RE::NiPoint3& a_fromCentroid, const RE::NiPoint3& a_toCentroid, const RE::NiPoint3& a_crossPoint) const;
        bool HasUnobstructedAccess(const RE::NiPoint3& a_floorPoint, const RE::NiPoint3& a_targetPos, std::span<const RE::TESObjectREFR* const> a_refFilter) const;

        RE::TESObjectCELL* originCell{ nullptr };
        RE::NiPoint3 originPos{};
        std::vector<const RE::TESObjectREFR*> blockedDoors;
        std::vector<const RE::TESObjectREFR*> ignoredRefs;
        std::vector<ReachedTriangle> reached;
        std::vector<BoundaryEdge> boundaryEdges;
        bool hasNavmesh{ false };
    };
}
