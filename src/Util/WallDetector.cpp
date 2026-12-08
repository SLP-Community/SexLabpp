#include "WallDetector.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

#include "Registry/Util/RayCast.h"

namespace Util::World
{
    namespace
    {
        constexpr float PROBE_BACKSET = 8.0f;
        constexpr float PROBE_MAX_DIST = 72.0f;
        constexpr float WALL_HALF_WIDTH = 20.0f;
        constexpr float HEIGHT_LOW = 45.0f;
        constexpr float HEIGHT_HIGH = 95.0f;
        constexpr float MAX_NORMAL_Z = 0.2f;
        constexpr float MIN_NORMAL_DOT = 0.96f;
        constexpr float MAX_PLANE_DEV = 5.0f;

        constexpr float FLOOR_SNAP_OFFSET = 18.0f;
        constexpr float FLOOR_SNAP_RANGE = 48.0f;
        constexpr float FLOOR_MAX_DELTA = 24.0f;

        constexpr float FRONT_STAND_OFFSET = 26.0f;
        constexpr float FRONT_CLEAR_DEPTH = 48.0f;
        constexpr float FRONT_HALF_WIDTH = 16.0f;
        constexpr float FRONT_LOW_Z = 16.0f;
        constexpr float FRONT_LOW_DEPTH_Z = 22.0f;
        constexpr float FRONT_HIGH_Z = 104.0f;
        constexpr float FRONT_MID_Z = 56.0f;

        constexpr float DEDUP_PROBE_DIST_SQ = 28.0f * 28.0f;
        constexpr float DEDUP_WALL_DIST_SQ = 120.0f * 120.0f;
        constexpr std::size_t MAX_EDGE_PROBES = 48;

        struct WallHit
        {
            glm::vec3 pos;
            glm::vec3 normal;
            RE::FormID formId{ 0 };
        };

        std::optional<WallHit> ProbeWallRay(
            glm::vec4 a_start,
            const glm::vec4& a_end,
            std::span<const RE::TESObjectREFR* const> a_ignoredRefs,
            RE::TESObjectCELL* a_cell)
        {
            const auto rayDir = glm::vec3(a_end - a_start);
            std::vector<const RE::NiAVObject*> hitObjects;
            constexpr int maxSteps = 4;
            for (int step = 0; step < maxSteps; ++step) {
                const auto res = Raycast::hkpCastRay(a_start, a_end, hitObjects, a_ignoredRefs, a_cell);
                if (!res.hit) {
                    return std::nullopt;
                }
                const auto hitRef = res.hitObject ? res.hitObject->GetUserData() : nullptr;
                const auto base = hitRef ? hitRef->GetBaseObject() : nullptr;
                if (base) {
                    if (base->Is(RE::FormType::Door, RE::FormType::Furniture, RE::FormType::Activator, RE::FormType::Container, RE::FormType::Tree)) {
                        return std::nullopt;
                    }
                    if (!base->Is(RE::FormType::Static, RE::FormType::MovableStatic)) {
                        hitObjects.push_back(res.hitObject);
                        a_start = res.hitPos;
                        continue;
                    }
                }
                auto normal = glm::vec3(res.rayNormal);
                const float nLen = glm::length(normal);
                if (nLen < 1e-4f) {
                    return std::nullopt;
                }
                normal /= nLen;
                if (glm::dot(normal, rayDir) > 0.0f) {
                    normal = -normal;
                }
                if (std::abs(normal.z) > MAX_NORMAL_Z) {
                    return std::nullopt;
                }
                return WallHit{ glm::vec3(res.hitPos), normal, hitRef ? hitRef->GetFormID() : 0u };
            }
            return std::nullopt;
        }

        bool IsClearRay(
            glm::vec4 a_start,
            const glm::vec4& a_end,
            std::span<const RE::TESObjectREFR* const> a_ignoredRefs,
            RE::TESObjectCELL* a_cell)
        {
            std::vector<const RE::NiAVObject*> hitObjects;
            constexpr int maxSteps = 6;
            for (int step = 0; step < maxSteps; ++step) {
                const auto res = Raycast::hkpCastRay(a_start, a_end, hitObjects, a_ignoredRefs, a_cell);
                if (!res.hit) {
                    return true;
                }
                const auto hitRef = res.hitObject ? res.hitObject->GetUserData() : nullptr;
                const auto base = hitRef ? hitRef->GetBaseObject() : nullptr;
                if (!base || base->Is(RE::FormType::Static, RE::FormType::MovableStatic, RE::FormType::Furniture, RE::FormType::Door, RE::FormType::Container, RE::FormType::Activator, RE::FormType::Tree)) {
                    return false;
                }
                hitObjects.push_back(res.hitObject);
                a_start = res.hitPos;
            }
            return false;
        }

        float ResolveFloorZ(
            const glm::vec2& a_xy,
            float a_navmeshZ,
            std::span<const RE::TESObjectREFR* const> a_ignoredRefs,
            RE::TESObjectCELL* a_cell)
        {
            glm::vec4 top{ a_xy.x, a_xy.y, a_navmeshZ + FLOOR_SNAP_RANGE, 0.0f };
            const glm::vec4 bottom{ a_xy.x, a_xy.y, a_navmeshZ - FLOOR_SNAP_RANGE, 0.0f };
            std::vector<const RE::NiAVObject*> hitObjects;
            constexpr int maxSteps = 4;
            for (int step = 0; step < maxSteps; ++step) {
                const auto res = Raycast::hkpCastRay(top, bottom, hitObjects, a_ignoredRefs, a_cell);
                if (!res.hit) {
                    return a_navmeshZ;
                }
                const auto hitRef = res.hitObject ? res.hitObject->GetUserData() : nullptr;
                const auto base = hitRef ? hitRef->GetBaseObject() : nullptr;
                if (!base || base->Is(RE::FormType::Static, RE::FormType::MovableStatic)) {
                    return std::abs(res.hitPos.z - a_navmeshZ) <= FLOOR_MAX_DELTA ? res.hitPos.z : a_navmeshZ;
                }
                hitObjects.push_back(res.hitObject);
                top = res.hitPos;
            }
            return a_navmeshZ;
        }

        bool HasFrontClearance(
            const glm::vec2& a_wallXY,
            float a_floorZ,
            const glm::vec2& a_wallNormal,
            const glm::vec2& a_wallTangent,
            std::span<const RE::TESObjectREFR* const> a_ignoredRefs,
            RE::TESObjectCELL* a_cell)
        {
            const glm::vec2 standXY = a_wallXY + a_wallNormal * FRONT_STAND_OFFSET;
            const glm::vec2 leftXY = standXY - a_wallTangent * FRONT_HALF_WIDTH;
            const glm::vec2 rightXY = standXY + a_wallTangent * FRONT_HALF_WIDTH;
            const glm::vec2 nearWallXY = a_wallXY + a_wallNormal * 8.0f;
            const glm::vec2 farRoomXY = a_wallXY + a_wallNormal * FRONT_CLEAR_DEPTH;

            const float zLow = a_floorZ + FRONT_LOW_Z;
            const float zLowDepth = a_floorZ + FRONT_LOW_DEPTH_Z;
            const float zHigh = a_floorZ + FRONT_HIGH_Z;
            const float zMid = a_floorZ + FRONT_MID_Z;

            const std::array<std::pair<glm::vec4, glm::vec4>, 6> rays{ {
                { { standXY.x, standXY.y, zLow, 0.0f }, { standXY.x, standXY.y, zHigh, 0.0f } },
                { { leftXY.x, leftXY.y, zLow, 0.0f }, { leftXY.x, leftXY.y, zHigh, 0.0f } },
                { { rightXY.x, rightXY.y, zLow, 0.0f }, { rightXY.x, rightXY.y, zHigh, 0.0f } },
                { { leftXY.x, leftXY.y, zMid, 0.0f }, { rightXY.x, rightXY.y, zMid, 0.0f } },
                { { nearWallXY.x, nearWallXY.y, zMid, 0.0f }, { farRoomXY.x, farRoomXY.y, zMid, 0.0f } },
                { { nearWallXY.x, nearWallXY.y, zLowDepth, 0.0f }, { farRoomXY.x, farRoomXY.y, zLowDepth, 0.0f } },
            } };

            return std::ranges::all_of(rays, [&](const auto& a_ray) {
                return IsClearRay(a_ray.first, a_ray.second, a_ignoredRefs, a_cell);
            });
        }
    }

    std::vector<WallCandidate> FindReachableWalls(
        const NavmeshReachability& a_navmesh,
        float a_scanRadius,
        std::size_t a_maxResults)
    {
        if (!a_navmesh.HasNavmesh() || a_scanRadius <= 0.0f || a_maxResults == 0) {
            return {};
        }

        const auto edges = a_navmesh.GetBoundaryEdges();
        if (edges.empty()) {
            return {};
        }

        auto* cell = a_navmesh.GetOriginCell();
        const auto& originPos = a_navmesh.GetOriginPos();
        const auto ignoredRefs = a_navmesh.GetIgnoredRefs();
        const float scanRadiusSq = a_scanRadius * a_scanRadius;

        struct EdgeProbe
        {
            RE::NiPoint3 sample;
            glm::vec2 outward;
            float walkDist;
        };

        std::vector<EdgeProbe> probes;
        probes.reserve(edges.size());

        const auto addProbe = [&](const NavmeshReachability::BoundaryEdge& a_edge, const RE::NiPoint3& a_sample) {
            if (originPos.GetSquaredDistance(a_sample) > scanRadiusSq) {
                return;
            }
            const float walkDist = a_edge.triWalkDist + a_edge.entryPoint.GetDistance(a_sample);
            probes.push_back({ a_sample, a_edge.outward, walkDist });
        };

        for (const auto& edge : edges) {
            const auto closest = ClosestPointOnSegment(originPos, edge.v0, edge.v1);
            addProbe(edge, closest);

            // If closest landed near a corner endpoint of a longer edge, also sample inset toward midpoint
            const float edgeLen = edge.v0.GetDistance(edge.v1);
            if (edgeLen >= 48.0f && (closest.GetDistance(edge.v0) < 16.0f || closest.GetDistance(edge.v1) < 16.0f)) {
                const auto toMid = edge.mid - closest;
                const float toMidLen = toMid.Length();
                if (toMidLen > 1e-4f) {
                    const float step = std::min(24.0f, toMidLen);
                    addProbe(edge, closest + toMid * (step / toMidLen));
                }
            }
        }

        std::ranges::sort(probes, {}, &EdgeProbe::walkDist);

        struct TestedAnchor
        {
            RE::NiPoint3 pos;
            glm::vec2 dir;
        };
        std::vector<TestedAnchor> testedAnchors;
        std::vector<std::pair<glm::vec2, glm::vec2>> acceptedPlanes;  // { wallXY, wallNormal }
        std::vector<WallCandidate> results;

        std::size_t probeCount = 0;
        for (const auto& probe : probes) {
            if (results.size() >= a_maxResults || probeCount >= MAX_EDGE_PROBES) {
                break;
            }

            const bool duplicateProbe = std::ranges::any_of(testedAnchors, [&](const TestedAnchor& a_prev) {
                return probe.sample.GetSquaredDistance(a_prev.pos) <= DEDUP_PROBE_DIST_SQ &&
                       glm::dot(probe.outward, a_prev.dir) > 0.90f;
            });
            if (duplicateProbe) {
                continue;
            }
            testedAnchors.push_back({ probe.sample, probe.outward });
            ++probeCount;

            const glm::vec2 sampleXY{ probe.sample.x, probe.sample.y };
            const glm::vec2 startXY = sampleXY - probe.outward * PROBE_BACKSET;
            const glm::vec2 endXY = sampleXY + probe.outward * PROBE_MAX_DIST;
            const auto centerHit = ProbeWallRay(
                { startXY.x, startXY.y, probe.sample.z + HEIGHT_LOW, 0.0f },
                { endXY.x, endXY.y, probe.sample.z + HEIGHT_LOW, 0.0f },
                ignoredRefs,
                cell);
            if (!centerHit) {
                continue;
            }

            const glm::vec2 normalXY{ centerHit->normal.x, centerHit->normal.y };
            const float normalXYLen = glm::length(normalXY);
            if (normalXYLen < 0.5f) {
                continue;
            }
            const glm::vec2 wallNormal = normalXY / normalXYLen;
            const glm::vec3 wallNormal3{ wallNormal.x, wallNormal.y, 0.0f };
            const glm::vec2 wallTangent{ -wallNormal.y, wallNormal.x };
            const glm::vec2 wallXY{ centerHit->pos.x, centerHit->pos.y };

            const bool duplicatePlane = std::ranges::any_of(acceptedPlanes, [&](const auto& a_plane) {
                const auto delta = wallXY - a_plane.first;
                return glm::dot(delta, delta) <= DEDUP_WALL_DIST_SQ && glm::dot(wallNormal, a_plane.second) > 0.90f;
            });
            if (duplicatePlane) {
                continue;
            }

            // Verify a flat, full-height wall patch (+/-WALL_HALF_WIDTH along tangent, waist to upper chest)
            const std::array<std::pair<float, float>, 5> patchSamples{ {
                { 0.0f, HEIGHT_HIGH },
                { -WALL_HALF_WIDTH, HEIGHT_LOW },
                { -WALL_HALF_WIDTH, HEIGHT_HIGH },
                { WALL_HALF_WIDTH, HEIGHT_LOW },
                { WALL_HALF_WIDTH, HEIGHT_HIGH },
            } };

            const bool flatWall = std::ranges::all_of(patchSamples, [&](const auto& a_sample) {
                const auto [lateral, height] = a_sample;
                const glm::vec2 baseXY = wallXY + wallTangent * lateral;
                const glm::vec2 rayFrom = baseXY + wallNormal * 24.0f;
                const glm::vec2 rayTo = baseXY - wallNormal * 16.0f;
                const float z = probe.sample.z + height;
                const auto hit = ProbeWallRay(
                    { rayFrom.x, rayFrom.y, z, 0.0f },
                    { rayTo.x, rayTo.y, z, 0.0f },
                    ignoredRefs,
                    cell);
                if (!hit) {
                    return false;
                }
                if (glm::dot(hit->normal, wallNormal3) < MIN_NORMAL_DOT) {
                    return false;
                }
                const float planeDeviation = std::abs(glm::dot(hit->pos - centerHit->pos, wallNormal3));
                return planeDeviation <= MAX_PLANE_DEV;
            });
            if (!flatWall) {
                continue;
            }

            const float floorZ = ResolveFloorZ(wallXY + wallNormal * FLOOR_SNAP_OFFSET, probe.sample.z, ignoredRefs, cell);
            if (!HasFrontClearance(wallXY, floorZ, wallNormal, wallTangent, ignoredRefs, cell)) {
                continue;
            }

            const float facingWallRot = std::atan2(-wallNormal.x, -wallNormal.y);
            const float wallWalkDist = probe.walkDist + glm::distance(sampleXY, wallXY);
            acceptedPlanes.emplace_back(wallXY, wallNormal);
            results.push_back({
                .coordinates = Registry::Coordinate{ wallXY.x, wallXY.y, floorZ, facingWallRot },
                .walkDist = wallWalkDist,
                .sourceFormId = centerHit->formId,
            });
        }

        return results;
    }
}
