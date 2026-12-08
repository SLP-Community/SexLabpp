#include "Navmesh.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <queue>
#include <unordered_map>
#include <unordered_set>

#include "Registry/Util/RayCast.h"
#include "Util/World.h"

namespace Util::World
{
    bool IsBlockingDoor(const RE::TESObjectREFR* a_ref)
    {
        if (!a_ref || a_ref->IsDisabled() || a_ref->IsDeleted()) {
            return false;
        }
        const auto base = a_ref->GetBaseObject();
        if (!base || !base->Is(RE::FormType::Door)) {
            return false;
        }
        const auto openState = RE::BGSOpenCloseForm::GetOpenState(a_ref);
        if (openState == RE::BGSOpenCloseForm::OPEN_STATE::kOpen ||
            openState == RE::BGSOpenCloseForm::OPEN_STATE::kOpening) {
            return false;
        }
        const bool inaccessible = (a_ref->GetFormFlags() & RE::TESObjectREFR::RecordFlags::kInaccessible) != 0;
        return a_ref->IsLocked() || a_ref->IsActivationBlocked() || inaccessible;
    }

    RE::NiPoint3 ClosestPointOnSegment(const RE::NiPoint3& a_point, const RE::NiPoint3& a_a, const RE::NiPoint3& a_b)
    {
        const auto ab = a_b - a_a;
        const float lenSq = ab.SqrLength();
        if (lenSq <= 1e-6f) {
            return a_a;
        }
        const float t = std::clamp((a_point - a_a).Dot(ab) / lenSq, 0.0f, 1.0f);
        return a_a + ab * t;
    }

    RE::NiPoint3 ClosestPointOnTriangle(
        const RE::NiPoint3& a_point,
        const RE::NiPoint3& a_a,
        const RE::NiPoint3& a_b,
        const RE::NiPoint3& a_c)
    {
        const auto ab = a_b - a_a;
        const auto ac = a_c - a_a;
        const auto ap = a_point - a_a;
        const float d1 = ab.Dot(ap);
        const float d2 = ac.Dot(ap);
        if (d1 <= 0.0f && d2 <= 0.0f) {
            return a_a;
        }

        const auto bp = a_point - a_b;
        const float d3 = ab.Dot(bp);
        const float d4 = ac.Dot(bp);
        if (d3 >= 0.0f && d4 <= d3) {
            return a_b;
        }

        const float vc = d1 * d4 - d3 * d2;
        if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) {
            const float v = d1 / (d1 - d3);
            return a_a + ab * v;
        }

        const auto cp = a_point - a_c;
        const float d5 = ab.Dot(cp);
        const float d6 = ac.Dot(cp);
        if (d6 >= 0.0f && d5 <= d6) {
            return a_c;
        }

        const float vb = d5 * d2 - d1 * d6;
        if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) {
            const float w = d2 / (d2 - d6);
            return a_a + ac * w;
        }

        const float va = d3 * d6 - d5 * d4;
        if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f) {
            const float w = (d4 - d3) / ((d4 - d3) + (d5 - d6));
            return a_b + (a_c - a_b) * w;
        }

        const float sum = va + vb + vc;
        if (sum <= 0.0f) {
            return a_a;
        }
        const float denom = 1.0f / sum;
        const float v = vb * denom;
        const float w = vc * denom;
        return a_a + ab * v + ac * w;
    }

    NavmeshReachability::NavmeshReachability(
        RE::Actor* a_originActor,
        float a_maxWalkDistance,
        std::span<const RE::TESObjectREFR* const> a_blockedDoors,
        std::span<const RE::TESObjectREFR* const> a_ignoredRefs) :
      originCell(a_originActor ? a_originActor->GetParentCell() : nullptr),
      originPos(a_originActor ? a_originActor->GetPosition() : RE::NiPoint3{}),
      blockedDoors(a_blockedDoors.begin(), a_blockedDoors.end()),
      ignoredRefs(a_ignoredRefs.begin(), a_ignoredRefs.end())
    {
        if (!a_originActor || !originCell || a_maxWalkDistance <= 0.0f) {
            return;
        }

        std::unordered_map<RE::FormID, const RE::BSNavmesh*> navMeshes;
        std::unordered_set<std::uint64_t> blockedDoorTris;
        Util::ForEachCellInRange(a_originActor, a_maxWalkDistance, [&](RE::TESObjectCELL* a_cell) {
            if (!a_cell || !a_cell->GetRuntimeData().navMeshes) {
                return;
            }
            for (const auto& navMesh : a_cell->GetRuntimeData().navMeshes->navMeshes) {
                if (!navMesh || navMesh->triangles.empty() || navMesh->vertices.empty()) {
                    continue;
                }
                const auto meshID = navMesh->GetFormID();
                if (!navMeshes.emplace(meshID, navMesh.get()).second) {
                    continue;
                }
                for (const auto& closedDoor : navMesh->closedDoors) {
                    if (!closedDoor.door) {
                        continue;
                    }
                    if (const auto pathingDoor = skyrim_cast<RE::PathingDoor*>(closedDoor.door.get())) {
                        if (const auto doorRef = RE::TESObjectREFR::LookupByHandle(pathingDoor->refHandle)) {
                            if (IsBlockingDoor(doorRef.get())) {
                                blockedDoorTris.insert(MakeTriKey(meshID, closedDoor.triangleIndex));
                            }
                        }
                    }
                }
            }
        });

        if (navMeshes.empty()) {
            return;
        }

        const auto seedPos = ProjectToNavmesh(a_originActor, originPos, 96.0f).value_or(originPos);

        RE::FormID startMeshID = 0;
        const RE::BSNavmesh* startMesh = nullptr;
        std::uint16_t startTri = 0;
        RE::NiPoint3 startPoint{};
        float bestStartDistSq = std::numeric_limits<float>::max();

        constexpr float START_MAX_HORIZ = 128.0f;
        for (const auto& [meshID, mesh] : navMeshes) {
            const auto vertCount = mesh->vertices.size();
            for (std::uint32_t i = 0; i < mesh->triangles.size(); ++i) {
                const auto& tri = mesh->triangles[i];
                if (tri.triangleFlags.any(RE::BSNavmeshTriangle::TriangleFlag::kDeleted)) {
                    continue;
                }
                if (tri.vertices[0] >= vertCount || tri.vertices[1] >= vertCount || tri.vertices[2] >= vertCount) {
                    continue;
                }
                const auto& v0 = mesh->vertices[tri.vertices[0]].location;
                const auto& v1 = mesh->vertices[tri.vertices[1]].location;
                const auto& v2 = mesh->vertices[tri.vertices[2]].location;

                if (seedPos.x < std::min({ v0.x, v1.x, v2.x }) - START_MAX_HORIZ ||
                    seedPos.x > std::max({ v0.x, v1.x, v2.x }) + START_MAX_HORIZ ||
                    seedPos.y < std::min({ v0.y, v1.y, v2.y }) - START_MAX_HORIZ ||
                    seedPos.y > std::max({ v0.y, v1.y, v2.y }) + START_MAX_HORIZ) {
                    continue;
                }

                const auto closest = ClosestPointOnTriangle(seedPos, v0, v1, v2);
                const float horiz = std::hypot(closest.x - seedPos.x, closest.y - seedPos.y);
                const float dz = seedPos.z - closest.z;
                if (horiz > START_MAX_HORIZ || dz < -MAX_NAVMESH_DISTANCE_ABOVE || dz > MAX_NAVMESH_DISTANCE_BELOW) {
                    continue;
                }
                const float distSq = closest.GetSquaredDistance(seedPos);
                if (distSq < bestStartDistSq) {
                    bestStartDistSq = distSq;
                    startMeshID = meshID;
                    startMesh = mesh;
                    startTri = static_cast<std::uint16_t>(i);
                    startPoint = closest;
                }
            }
        }

        if (!startMesh) {
            return;
        }

        struct QueueNode
        {
            float dist;
            RE::FormID meshID;
            const RE::BSNavmesh* mesh;
            std::uint16_t tri;
            RE::NiPoint3 entryPoint;

            bool operator>(const QueueNode& a_rhs) const noexcept { return dist > a_rhs.dist; }
        };

        constexpr std::array<RE::BSNavmeshTriangle::TriangleFlag, 3> edgeLinkFlags{
            RE::BSNavmeshTriangle::TriangleFlag::kEdge0_Link,
            RE::BSNavmeshTriangle::TriangleFlag::kEdge1_Link,
            RE::BSNavmeshTriangle::TriangleFlag::kEdge2_Link,
        };

        std::unordered_map<std::uint64_t, float> bestDist;
        std::priority_queue<QueueNode, std::vector<QueueNode>, std::greater<QueueNode>> queue;

        const auto startKey = MakeTriKey(startMeshID, startTri);
        bestDist.emplace(startKey, 0.0f);
        queue.push({ 0.0f, startMeshID, startMesh, startTri, startPoint });

        while (!queue.empty()) {
            const auto cur = queue.top();
            queue.pop();

            const auto curKey = MakeTriKey(cur.meshID, cur.tri);
            if (const auto it = bestDist.find(curKey); it != bestDist.end() && cur.dist > it->second) {
                continue;
            }

            const auto& tri = cur.mesh->triangles[cur.tri];
            const auto& cv0 = cur.mesh->vertices[tri.vertices[0]].location;
            const auto& cv1 = cur.mesh->vertices[tri.vertices[1]].location;
            const auto& cv2 = cur.mesh->vertices[tri.vertices[2]].location;
            const auto curCentroid = (cv0 + cv1 + cv2) / 3.0f;
            const auto triCross = (cv1 - cv0).Cross(cv2 - cv0);
            const float triCrossLen = triCross.Length();
            const bool flatTriangle = triCrossLen > 1e-4f && (std::abs(triCross.z) / triCrossLen) >= 0.94f;

            reached.push_back({
                .v0 = cv0,
                .v1 = cv1,
                .v2 = cv2,
                .min = { std::min({ cv0.x, cv1.x, cv2.x }), std::min({ cv0.y, cv1.y, cv2.y }), std::min({ cv0.z, cv1.z, cv2.z }) },
                .max = { std::max({ cv0.x, cv1.x, cv2.x }), std::max({ cv0.y, cv1.y, cv2.y }), std::max({ cv0.z, cv1.z, cv2.z }) },
                .entryPoint = cur.entryPoint,
                .walkDist = cur.dist,
            });

            for (std::size_t edge = 0; edge < 3; ++edge) {
                const std::uint16_t rawNeighbor = tri.triangles[edge];
                RE::FormID nextMeshID = cur.meshID;
                const RE::BSNavmesh* nextMesh = cur.mesh;
                std::uint16_t nextTri = rawNeighbor;

                if (tri.triangleFlags.any(edgeLinkFlags[edge])) {
                    if (rawNeighbor >= cur.mesh->extraEdgeInfo.size()) {
                        continue;
                    }
                    const auto& extra = cur.mesh->extraEdgeInfo[rawNeighbor];
                    if (extra.type != RE::EDGE_EXTRA_INFO_TYPE::kPortal) {
                        continue;
                    }
                    const auto meshIt = navMeshes.find(extra.portal.otherMeshID);
                    if (meshIt == navMeshes.end()) {
                        continue;
                    }
                    nextMeshID = extra.portal.otherMeshID;
                    nextMesh = meshIt->second;
                    nextTri = extra.portal.triangle;
                } else if (rawNeighbor >= cur.mesh->triangles.size()) {
                    if (flatTriangle) {
                        const auto& ev0 = cur.mesh->vertices[tri.vertices[edge]].location;
                        const auto& ev1 = cur.mesh->vertices[tri.vertices[(edge + 1) % 3]].location;
                        const float dx = ev1.x - ev0.x;
                        const float dy = ev1.y - ev0.y;
                        const float edgeLen = std::hypot(dx, dy);
                        if (edgeLen >= 12.0f && std::abs(ev1.z - ev0.z) <= edgeLen * 0.25f) {
                            const auto mid = (ev0 + ev1) * 0.5f;
                            const auto& opp = cur.mesh->vertices[tri.vertices[(edge + 2) % 3]].location;
                            glm::vec2 outward{ -dy / edgeLen, dx / edgeLen };
                            if (glm::dot(outward, glm::vec2{ opp.x - mid.x, opp.y - mid.y }) > 0.0f) {
                                outward = -outward;
                            }
                            boundaryEdges.push_back({ ev0, ev1, mid, cur.entryPoint, outward, cur.dist });
                        }
                    }
                    continue;
                }

                if (!nextMesh || nextTri >= nextMesh->triangles.size()) {
                    continue;
                }
                const auto& nextTriData = nextMesh->triangles[nextTri];
                if (nextTriData.triangleFlags.any(RE::BSNavmeshTriangle::TriangleFlag::kDeleted)) {
                    continue;
                }
                const auto nextVertCount = nextMesh->vertices.size();
                if (nextTriData.vertices[0] >= nextVertCount ||
                    nextTriData.vertices[1] >= nextVertCount ||
                    nextTriData.vertices[2] >= nextVertCount) {
                    continue;
                }
                const auto nextKey = MakeTriKey(nextMeshID, nextTri);
                if (blockedDoorTris.contains(nextKey)) {
                    continue;
                }

                const auto& ev0 = cur.mesh->vertices[tri.vertices[edge]].location;
                const auto& ev1 = cur.mesh->vertices[tri.vertices[(edge + 1) % 3]].location;
                const auto crossPoint = ClosestPointOnSegment(cur.entryPoint, ev0, ev1);
                const float newDist = cur.dist + cur.entryPoint.GetDistance(crossPoint);
                if (newDist > a_maxWalkDistance) {
                    continue;
                }
                if (const auto it = bestDist.find(nextKey); it != bestDist.end() && newDist >= it->second) {
                    continue;
                }

                if (!blockedDoors.empty()) {
                    const auto& nv0 = nextMesh->vertices[nextTriData.vertices[0]].location;
                    const auto& nv1 = nextMesh->vertices[nextTriData.vertices[1]].location;
                    const auto& nv2 = nextMesh->vertices[nextTriData.vertices[2]].location;
                    const auto nextCentroid = (nv0 + nv1 + nv2) / 3.0f;
                    if (IsEdgeBlockedByDoor(curCentroid, nextCentroid, crossPoint)) {
                        continue;
                    }
                }

                bestDist[nextKey] = newDist;
                queue.push({ newDist, nextMeshID, nextMesh, nextTri, crossPoint });
            }
        }

        hasNavmesh = !reached.empty();
    }

    std::optional<float> NavmeshReachability::GetWalkDistance(
        const RE::NiPoint3& a_targetPos,
        const RE::TESObjectREFR* a_furnitureRef,
        float a_snapRadius) const
    {
        if (!hasNavmesh) {
            return std::nullopt;
        }

        struct Candidate
        {
            RE::NiPoint3 floorPoint;
            float totalDist;
        };

        constexpr float MAX_TARGET_BELOW_FLOOR = 64.0f;
        constexpr float MAX_TARGET_ABOVE_FLOOR = 96.0f;
        std::vector<Candidate> candidates;

        for (const auto& tri : reached) {
            if (a_targetPos.x < tri.min.x - a_snapRadius || a_targetPos.x > tri.max.x + a_snapRadius ||
                a_targetPos.y < tri.min.y - a_snapRadius || a_targetPos.y > tri.max.y + a_snapRadius ||
                a_targetPos.z < tri.min.z - MAX_TARGET_BELOW_FLOOR || a_targetPos.z > tri.max.z + MAX_TARGET_ABOVE_FLOOR) {
                continue;
            }
            const auto closest = ClosestPointOnTriangle(a_targetPos, tri.v0, tri.v1, tri.v2);
            const float horiz = std::hypot(closest.x - a_targetPos.x, closest.y - a_targetPos.y);
            const float dz = a_targetPos.z - closest.z;
            if (horiz > a_snapRadius || dz < -MAX_TARGET_BELOW_FLOOR || dz > MAX_TARGET_ABOVE_FLOOR) {
                continue;
            }
            const float totalDist = tri.walkDist + tri.entryPoint.GetDistance(closest) + closest.GetDistance(a_targetPos);
            candidates.push_back({ closest, totalDist });
        }

        if (candidates.empty()) {
            return std::nullopt;
        }

        std::ranges::sort(candidates, {}, &Candidate::totalDist);

        std::vector<const RE::TESObjectREFR*> refFilter;
        refFilter.reserve(1 + ignoredRefs.size());
        if (a_furnitureRef) {
            refFilter.push_back(a_furnitureRef);
        }
        for (const auto* ignored : ignoredRefs) {
            if (ignored && ignored != a_furnitureRef) {
                refFilter.push_back(ignored);
            }
        }

        constexpr std::size_t MAX_ACCESS_CHECKS = 24;
        constexpr float FAILED_CLUSTER_RADIUS_SQ = 20.0f * 20.0f;
        std::vector<RE::NiPoint3> failedPoints;
        std::size_t checks = 0;
        for (const auto& cand : candidates) {
            if (checks >= MAX_ACCESS_CHECKS) {
                break;
            }
            const bool nearFailed = std::ranges::any_of(failedPoints, [&](const RE::NiPoint3& a_prev) {
                return cand.floorPoint.GetSquaredDistance(a_prev) <= FAILED_CLUSTER_RADIUS_SQ;
            });
            if (nearFailed) {
                continue;
            }
            ++checks;
            if (HasUnobstructedAccess(cand.floorPoint, a_targetPos, refFilter)) {
                return cand.totalDist;
            }
            failedPoints.push_back(cand.floorPoint);
        }
        return std::nullopt;
    }

    bool NavmeshReachability::IsEdgeBlockedByDoor(const RE::NiPoint3& a_fromCentroid, const RE::NiPoint3& a_toCentroid, const RE::NiPoint3& a_crossPoint) const
    {
        constexpr float DOOR_PROXIMITY_XY = 140.0f;
        constexpr float DOOR_PROXIMITY_Z_BELOW = 120.0f;
        constexpr float DOOR_PROXIMITY_Z_ABOVE = 160.0f;

        const bool nearBlockedDoor = std::ranges::any_of(blockedDoors, [&](const RE::TESObjectREFR* a_door) {
            const auto pos = a_door->GetPosition();
            const float dz = a_crossPoint.z - pos.z;
            return std::hypot(a_crossPoint.x - pos.x, a_crossPoint.y - pos.y) <= DOOR_PROXIMITY_XY &&
                   dz >= -DOOR_PROXIMITY_Z_BELOW && dz <= DOOR_PROXIMITY_Z_ABOVE;
        });
        if (!nearBlockedDoor) {
            return false;
        }

        const auto nudgeToward = [](const RE::NiPoint3& a_from, const RE::NiPoint3& a_toward, float a_maxStep) {
            const auto dir = a_toward - a_from;
            const float len = dir.Length();
            if (len <= a_maxStep || len <= 1e-4f) {
                return a_toward;
            }
            return a_from + dir * (a_maxStep / len);
        };
        const auto fromPt = nudgeToward(a_crossPoint, a_fromCentroid, 24.0f);
        const auto toPt = nudgeToward(a_crossPoint, a_toCentroid, 24.0f);

        glm::vec4 start{ fromPt.x, fromPt.y, fromPt.z + 48.0f, 0.0f };
        const glm::vec4 end{ toPt.x, toPt.y, toPt.z + 48.0f, 0.0f };
        std::vector<const RE::NiAVObject*> hitObjects;
        constexpr int maxSteps = 6;
        for (int step = 0; step < maxSteps; ++step) {
            const auto res = Raycast::hkpCastRay(start, end, hitObjects, ignoredRefs, originCell);
            if (!res.hit) {
                return false;
            }
            const RE::TESObjectREFR* hitRef = res.hitObject ? res.hitObject->GetUserData() : nullptr;
            if (hitRef && std::ranges::contains(blockedDoors, hitRef)) {
                return true;
            }
            hitObjects.push_back(res.hitObject);
            start = res.hitPos;
        }
        return false;
    }

    bool NavmeshReachability::HasUnobstructedAccess(
        const RE::NiPoint3& a_floorPoint,
        const RE::NiPoint3& a_targetPos,
        std::span<const RE::TESObjectREFR* const> a_refFilter) const
    {
        glm::vec4 start{ a_floorPoint.x, a_floorPoint.y, a_floorPoint.z + 48.0f, 0.0f };
        const glm::vec4 end{ a_targetPos.x, a_targetPos.y, a_targetPos.z + 24.0f, 0.0f };
        std::vector<const RE::NiAVObject*> hitObjects;
        constexpr int maxSteps = 8;
        for (int step = 0; step < maxSteps; ++step) {
            const auto res = Raycast::hkpCastRay(start, end, hitObjects, a_refFilter, originCell);
            if (!res.hit) {
                return true;
            }
            const auto hitRef = res.hitObject ? res.hitObject->GetUserData() : nullptr;
            const auto base = hitRef ? hitRef->GetBaseObject() : nullptr;
            if (!base || base->Is(RE::FormType::Static, RE::FormType::MovableStatic, RE::FormType::Furniture)) {
                return false;
            }
            if (base->Is(RE::FormType::Door) && IsBlockingDoor(hitRef)) {
                return false;
            }
            hitObjects.push_back(res.hitObject);
            start = res.hitPos;
        }
        return false;
    }
}
