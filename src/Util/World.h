#pragma once

#include <numbers>
#include <queue>
#include <span>
#include <unordered_set>

#include "Registry/Util/RayCast.h"

// CommonLib only declares these base virtuals, we gotta define them here so custom collectors link and reset to Havok's maximum-distance sentinel
inline RE::hkpCdPointCollector::~hkpCdPointCollector() = default;
inline void RE::hkpCdPointCollector::Reset()
{
    earlyOutDistance = std::bit_cast<float>(0x7F7FFFEEu);
}

namespace Util
{
    inline void ForEachCellInRange(RE::TESObjectREFR* a_center, float a_radius, std::function<void(RE::TESObjectCELL*)> a_forEachFunc)
    {
        if (!a_center || a_radius <= 0.0f) {
            return;
        }
        const auto TES = RE::TES::GetSingleton();
        if (!TES) {
            return;
        }
        const auto centerCoords = a_center->GetPosition();
        if (const auto interior = TES->interiorCell; interior) {
            a_forEachFunc(interior);
            return;
        }
        if (const auto grids = TES->gridCells; grids && grids->length > 0) {
            const float yPlus = centerCoords.y + a_radius;
            const float yMinus = centerCoords.y - a_radius;
            const float xPlus = centerCoords.x + a_radius;
            const float xMinus = centerCoords.x - a_radius;
            for (uint32_t x = 0; x < grids->length; ++x) {
                for (uint32_t y = 0; y < grids->length; ++y) {
                    const auto gridcell = grids->GetCell(x, y);
                    if (!gridcell || !gridcell->IsAttached()) {
                        continue;
                    }
                    const auto cellCoords = gridcell->GetCoordinates();
                    if (!cellCoords) {
                        continue;
                    }
                    const float worldX = cellCoords->worldX;
                    const float worldY = cellCoords->worldY;
                    if (worldX < xPlus && (worldX + 4096.0f) > xMinus && worldY < yPlus && (worldY + 4096.0f) > yMinus) {
                        a_forEachFunc(gridcell);
                    }
                }
            }
        }
        if (const auto ws = TES->GetRuntimeData2().worldSpace; ws) {
            if (const auto skyCell = ws->GetSkyCell(); skyCell) {
                a_forEachFunc(skyCell);
            }
        }
    }

    inline void ForEachObjectInRange(RE::TESObjectREFR* a_center, float a_radius, std::function<RE::BSContainer::ForEachResult(RE::TESObjectREFR*)> a_forEachFunc)
    {
        if (!a_center || a_radius <= 0.0f) {
            return;
        }
        const auto centerCoords = a_center->GetPosition();
        bool stopped = false;
        ForEachCellInRange(a_center, a_radius, [&](RE::TESObjectCELL* a_cell) {
            if (stopped || !a_cell) {
                return;
            }
            a_cell->ForEachReferenceInRange(centerCoords, a_radius, [&](RE::TESObjectREFR* a_ref) {
                const auto result = a_forEachFunc(a_ref);
                if (result == RE::BSContainer::ForEachResult::kStop) {
                    stopped = true;
                }
                return result;
            });
        });
    }

    namespace World
    {
        struct AABB
        {
            RE::NiPoint3 min;
            RE::NiPoint3 max;
        };

        struct ActorBound
        {
            RE::Actor* actor;
            AABB bound;
        };

        inline constexpr float ACTOR_BOUND_PADDING = 2.0f;
        inline constexpr float MINIMUM_TILE_SIZE = 10.0f;
        inline constexpr float MAX_SEARCH_DISTANCE = 1524.0f;
        inline constexpr float WORLD_CAST_GROUND_CLEARANCE = 5.0f;
        inline constexpr float MAX_NAVMESH_DISTANCE_ABOVE = 64.0f;
        inline constexpr float MAX_NAVMESH_DISTANCE_BELOW = 128.0f;
        inline constexpr std::size_t MAX_SEARCH_CANDIDATES = 456;

        inline AABB Translate(const AABB& a_box, const RE::NiPoint3& a_offset)
        {
            return {
                { a_box.min.x + a_offset.x, a_box.min.y + a_offset.y, a_box.min.z + a_offset.z },
                { a_box.max.x + a_offset.x, a_box.max.y + a_offset.y, a_box.max.z + a_offset.z }
            };
        }

        inline bool Intersects(const AABB& a_left, const AABB& a_right)
        {
            return a_left.min.x < a_right.max.x && a_left.max.x > a_right.min.x &&
                   a_left.min.y < a_right.max.y && a_left.max.y > a_right.min.y &&
                   a_left.min.z < a_right.max.z && a_left.max.z > a_right.min.z;
        }

        inline const RE::hkpCollidable* GetCharacterCollidable(RE::bhkCharacterController* a_controller)
        {
            if (!a_controller)
                return nullptr;
            const auto worldObject = reinterpret_cast<RE::hkpWorldObject*>(a_controller->GetRigidBody());
            return worldObject ? worldObject->GetCollidable() : nullptr;
        }

        inline const RE::hkpCollidable* GetRootCollidable(const RE::hkpCdBody* a_body)
        {
            if (!a_body)
                return nullptr;
            while (a_body->parent) {
                a_body = a_body->parent;
            }
            return reinterpret_cast<const RE::hkpCollidable*>(a_body);
        }

        inline RE::hkpWorldObject* GetWorldObject(const RE::hkpCollidable* a_collidable)
        {
            if (!a_collidable || a_collidable->ownerOffset >= 0)
                return nullptr;

            using enum RE::hkpWorldObject::BroadPhaseType;
            switch (static_cast<RE::hkpWorldObject::BroadPhaseType>(a_collidable->broadPhaseHandle.type)) {
            case kEntity:
                return a_collidable->GetOwner<RE::hkpRigidBody>();
            case kPhantom:
                return a_collidable->GetOwner<RE::hkpPhantom>();
            default:
                return nullptr;
            }
        }

        inline std::optional<AABB> BuildCharacterAABB(RE::Actor* a_actor)
        {
            const auto controller = a_actor ? a_actor->GetCharController() : nullptr;
            const auto bhkWorld = controller ? controller->GetHavokWorld() : nullptr;
            if (!controller || !bhkWorld)
                return std::nullopt;

            const RE::BSReadLockGuard lock{ bhkWorld->worldLock };
            const auto collidable = GetCharacterCollidable(controller);
            const auto worldObject = GetWorldObject(collidable);
            const auto motionState = worldObject ? worldObject->GetMotionState() : nullptr;
            if (!collidable || !collidable->shape || !motionState)
                return std::nullopt;

            RE::hkAabb havokBound;
            const auto worldScale = RE::bhkWorld::GetWorldScale();
            collidable->shape->GetAabbImpl(motionState->transform, ACTOR_BOUND_PADDING * worldScale, havokBound);

            alignas(16) float min[4];
            alignas(16) float max[4];
            _mm_store_ps(min, havokBound.min.quad);
            _mm_store_ps(max, havokBound.max.quad);
            const auto worldScaleInverse = RE::bhkWorld::GetWorldScaleInverse();
            return AABB{
                { min[0] * worldScaleInverse, min[1] * worldScaleInverse, min[2] * worldScaleInverse },
                { max[0] * worldScaleInverse, max[1] * worldScaleInverse, max[2] * worldScaleInverse }
            };
        }

        inline std::vector<ActorBound> GatherActorBounds(const RE::NiPoint3& a_center, std::span<RE::Actor* const> a_requiredActors)
        {
            std::vector<ActorBound> bounds;
            const auto addActor = [&](RE::Actor* a_actor, bool a_required) {
                if (!a_actor || std::ranges::contains(bounds, a_actor, &ActorBound::actor))
                    return;

                const auto position = a_actor->GetPosition();
                if (!a_required && std::hypot(position.x - a_center.x, position.y - a_center.y) > MAX_SEARCH_DISTANCE + MINIMUM_TILE_SIZE)
                    return;

                if (const auto bound = BuildCharacterAABB(a_actor))
                    bounds.push_back({ a_actor, *bound });
            };

            addActor(RE::PlayerCharacter::GetSingleton(), true);
            for (const auto actor : a_requiredActors) {
                addActor(actor, true);
            }

            const auto processLists = RE::ProcessLists::GetSingleton();
            if (!processLists)
                return bounds;

            const auto addHandle = [&](const RE::ActorHandle& a_handle) {
                const auto reference = a_handle.get();
                addActor(reference ? reference->As<RE::Actor>() : nullptr, false);
            };

            // Just in case we get everyone's handles. The lower handles are likely too far, but it's a cheap check
            for (const auto& handle : processLists->highActorHandles)
                addHandle(handle);
            for (const auto& handle : processLists->middleHighActorHandles)
                addHandle(handle);
            for (const auto& handle : processLists->middleLowActorHandles)
                addHandle(handle);
            for (const auto& handle : processLists->lowActorHandles)
                addHandle(handle);
            return bounds;
        }

        class PlacementCastCollector final : public RE::hkpCdPointCollector
        {
          public:
            PlacementCastCollector(RE::Actor* a_actor, const RE::hkpCollidable* a_collidable, std::span<const ActorBound> a_actorBounds) :
              actor(a_actor), collidable(a_collidable), actorBounds(a_actorBounds)
            {
                Reset();
            }

            ~PlacementCastCollector() override = default;

            void AddCdPoint(const RE::hkpCdPoint& a_point) override
            {
                const auto rootA = GetRootCollidable(a_point.cdBodyA);
                const auto rootB = GetRootCollidable(a_point.cdBodyB);
                if (rootA != collidable && rootB != collidable) {
                    blocked = true;
                    earlyOutDistance = 0.0f;
                    return;
                }
                const auto other = rootA == collidable ? rootB : rootA;
                if (!other || other == collidable)
                    return;

                const auto worldObject = GetWorldObject(other);
                const auto reference = worldObject ? worldObject->GetUserData() : nullptr;
                const auto hitActor = reference ? reference->As<RE::Actor>() : nullptr;
                if (hitActor && (hitActor == actor || std::ranges::contains(actorBounds, hitActor, &ActorBound::actor)))
                    return;

                alignas(16) float normal[4];
                _mm_store_ps(normal, a_point.contact.separatingNormal.quad);
                const auto normalZ = rootA == collidable ? normal[2] : -normal[2];
                if (normalZ >= 0.7f)
                    return;

                blocked = true;
                earlyOutDistance = 0.0f;
            }

            void Reset() override
            {
                earlyOutDistance = std::numeric_limits<float>::max();
                blocked = false;
            }

            bool blocked{ false };

          private:
            RE::Actor* actor;
            const RE::hkpCollidable* collidable;
            std::span<const ActorBound> actorBounds;
        };

        inline bool HasBlockingWorldCollision(RE::Actor* a_actor, const RE::NiPoint3& a_target, std::span<const ActorBound> a_actorBounds)
        {
            const auto controller = a_actor->GetCharController();
            const auto bhkWorld = controller ? controller->GetHavokWorld() : nullptr;
            const auto havokWorld = bhkWorld ? bhkWorld->GetWorld1() : nullptr;
            if (!controller || !bhkWorld || !havokWorld)
                return true;

            const RE::BSReadLockGuard lock{ bhkWorld->worldLock };
            const auto collidable = GetCharacterCollidable(controller);
            const auto worldObject = GetWorldObject(collidable);
            const auto motionState = worldObject ? worldObject->GetMotionState() : nullptr;
            if (!collidable || !motionState)
                return true;

            const auto actorPosition = a_actor->GetPosition();
            const auto scale = RE::bhkWorld::GetWorldScale();
            // Navmesh and Havok terrain can diverge a bit, so lift the destination to keep the sweep from grazing walkable ground (Might have to mess with this WORLD_CAST_GROUND_CLEARANCE var)
            const RE::hkVector4 offset{
                (a_target.x - actorPosition.x) * scale,
                (a_target.y - actorPosition.y) * scale,
                (a_target.z + WORLD_CAST_GROUND_CLEARANCE - actorPosition.z) * scale,
                0.0f
            };
            RE::hkpLinearCastInput input{};
            input.to = motionState->transform.translation + offset;
            input.maxExtraPenetration = 0.01f;
            input.startPointTolerance = 0.01f;

            PlacementCastCollector collector{ a_actor, collidable, a_actorBounds };
            havokWorld->LinearCast(collidable, input, collector);
            return collector.blocked;
        }

        inline std::optional<RE::NiPoint3> ProjectToNavmesh(RE::Actor* a_actor, const RE::NiPoint3& a_target, float a_maxHorizontalSnap, float a_maxDistanceBelow = MAX_NAVMESH_DISTANCE_BELOW)
        {
            const auto pathing = RE::Pathing::GetSingleton();
            if (!pathing || !a_actor->GetParentCell())
                return std::nullopt;

            RE::BSTSmartPointer<RE::BSPathingCell> pathingCell;
            if (!pathing->GetPathingCell(a_target, a_actor->GetParentCell(), a_actor->GetWorldspace(), pathingCell))
                return std::nullopt;

            RE::FindTriangleForLocationFilterCheckDeltaZ filter;
            filter.maxDistAbove = MAX_NAVMESH_DISTANCE_ABOVE;
            filter.maxDistBelow = a_maxDistanceBelow;
            RE::NiPoint3 projected;
            if (!pathing->FindClosestPointOnNavmesh(pathingCell, a_target, filter, projected) ||
                std::hypot(projected.x - a_target.x, projected.y - a_target.y) > a_maxHorizontalSnap)
                return std::nullopt;
            return projected;
        }

        inline bool IntersectsActor(const AABB& a_bound, RE::Actor* a_mover, std::span<const ActorBound> a_actorBounds)
        {
            return std::ranges::any_of(a_actorBounds, [&](const ActorBound& a_actorBound) {
                return a_actorBound.actor != a_mover && Intersects(a_bound, a_actorBound.bound);
            });
        }

        inline std::optional<RE::NiPoint3> FindSafePosition(RE::Actor* a_actor, const RE::NiPoint3& a_center, std::span<const ActorBound> a_actorBounds)
        {
            const auto worldBound = std::ranges::find(a_actorBounds, a_actor, &ActorBound::actor);
            const auto playerBound = std::ranges::find(a_actorBounds, RE::PlayerCharacter::GetSingleton(), &ActorBound::actor);
            if (worldBound == a_actorBounds.end() || playerBound == a_actorBounds.end())
                return std::nullopt;

            const auto actorPosition = a_actor->GetPosition();
            const auto localBound = Translate(worldBound->bound, { -actorPosition.x, -actorPosition.y, -actorPosition.z });
            const auto tileWidth = std::max({ localBound.max.x - localBound.min.x, playerBound->bound.max.x - playerBound->bound.min.x, MINIMUM_TILE_SIZE });
            const auto tileDepth = std::max({ localBound.max.y - localBound.min.y, playerBound->bound.max.y - playerBound->bound.min.y, MINIMUM_TILE_SIZE });
            const auto playerCenterX = (playerBound->bound.min.x + playerBound->bound.max.x) * 0.5f;
            const auto playerCenterY = (playerBound->bound.min.y + playerBound->bound.max.y) * 0.5f;
            const auto localCenterX = (localBound.min.x + localBound.max.x) * 0.5f;
            const auto localCenterY = (localBound.min.y + localBound.max.y) * 0.5f;
            const RE::NiPoint3 gridOrigin{ playerCenterX - localCenterX, playerCenterY - localCenterY, a_center.z };

            struct Tile
            {
                int x;
                int y;
                bool operator==(const Tile&) const = default;
            };
            constexpr std::array<Tile, 4> directions{ Tile{ 0, 1 }, Tile{ 1, 0 }, Tile{ 0, -1 }, Tile{ -1, 0 } };
            std::vector<Tile> queue{ { 0, 0 } };
            std::vector<Tile> visited{ { 0, 0 } };
            std::size_t queueIndex = 0;
            std::size_t candidateCount = 0;

            while (queueIndex < queue.size() && candidateCount < MAX_SEARCH_CANDIDATES) {
                const auto current = queue[queueIndex++];
                for (const auto& direction : directions) {
                    const Tile next{ current.x + direction.x, current.y + direction.y };
                    if (std::ranges::contains(visited, next))
                        continue;
                    visited.push_back(next);
                    if (candidateCount == MAX_SEARCH_CANDIDATES)
                        return std::nullopt;
                    candidateCount++;

                    const RE::NiPoint3 target{
                        gridOrigin.x + static_cast<float>(next.x) * tileWidth,
                        gridOrigin.y + static_cast<float>(next.y) * tileDepth,
                        gridOrigin.z
                    };
                    if (std::hypot(static_cast<float>(next.x) * tileWidth, static_cast<float>(next.y) * tileDepth) > MAX_SEARCH_DISTANCE)
                        continue;

                    const auto projected = ProjectToNavmesh(a_actor, target, std::min(tileWidth, tileDepth) * 0.5f);
                    if (!projected || HasBlockingWorldCollision(a_actor, *projected, a_actorBounds))
                        continue;

                    queue.push_back(next);
                    const auto candidateBound = Translate(localBound, *projected);
                    if (!IntersectsActor(candidateBound, a_actor, a_actorBounds))
                        return projected;
                }
            }
            return std::nullopt;
        }

        // Puts an actor that is not standing on walkable ground onto the closest navmesh spot no other actor occupies.
        // Unlike FindSafePosition this starts at the actor itself and needs no walkable path from there, so it also
        // works from on top of furniture or of another actor's collision
        inline bool MoveToFreeNavmesh(RE::Actor* a_actor)
        {
            constexpr float MAX_SNAP = 256.0f;
            constexpr float MAX_DISTANCE_BELOW = 256.0f;
            constexpr float ON_GROUND_TOLERANCE = 12.0f;
            constexpr float RING_STEP = 48.0f;
            constexpr int RING_COUNT = 4;
            constexpr int DIRECTIONS = 8;

            const std::array<RE::Actor*, 1> required{ a_actor };
            const auto position = a_actor->GetPosition();
            const auto base = ProjectToNavmesh(a_actor, position, MAX_SNAP, MAX_DISTANCE_BELOW);
            if (!base) {
                logger::warn("No navmesh within {:.0f} units of actor {:08X}.", MAX_SNAP, a_actor->GetFormID());
                return false;
            }
            if (base->GetDistance(position) <= ON_GROUND_TOLERANCE)
                return false;

            const auto bounds = GatherActorBounds(position, required);
            const auto own = std::ranges::find(bounds, a_actor, &ActorBound::actor);
            auto target = *base;
            if (own != bounds.end()) {
                const auto localBound = Translate(own->bound, { -position.x, -position.y, -position.z });
                const auto isFree = [&](const RE::NiPoint3& a_point) {
                    return !IntersectsActor(Translate(localBound, a_point), a_actor, bounds);
                };
                bool found = isFree(target);
                for (int ring = 1; ring <= RING_COUNT && !found; ring++) {
                    for (int i = 0; i < DIRECTIONS && !found; i++) {
                        const auto angle = std::numbers::pi_v<float> * 2.0f * static_cast<float>(i) / static_cast<float>(DIRECTIONS);
                        const auto radius = RING_STEP * static_cast<float>(ring);
                        const RE::NiPoint3 probe{ base->x + std::cos(angle) * radius, base->y + std::sin(angle) * radius, base->z };
                        const auto candidate = ProjectToNavmesh(a_actor, probe, RING_STEP * 0.5f);
                        if (candidate && isFree(*candidate)) {
                            target = *candidate;
                            found = true;
                        }
                    }
                }
            }
            logger::info("Moving actor {:08X} from {:.0f}, {:.0f}, {:.0f} to free navmesh at {:.0f}, {:.0f}, {:.0f}.",
                a_actor->GetFormID(), position.x, position.y, position.z, target.x, target.y, target.z);
            a_actor->SetPosition(target, true);
            return true;
        }

        // Most failure cases will be due to starting a scene at a position with no navmesh. This uses a floodfill algorithm, so missing navmesh wont be able to solve
        // No navmesh also means the NPC can't walk away, so it might be ideal to implement a failsafe (Like teleport to nearest navmesh, or previous pos)
        inline void MoveActorsAwayFromPlayer(std::span<RE::Actor* const> a_actors, bool a_movePlayer)
        {
            const auto player = RE::PlayerCharacter::GetSingleton();
            if (!player)
                return;

            auto actorBounds = GatherActorBounds(player->GetPosition(), a_actors);
            const auto playerBound = std::ranges::find(actorBounds, player, &ActorBound::actor);
            if (playerBound == actorBounds.end()) {
                logger::warn("Cannot move actors away from the player because the player's character controller shape is unavailable.");
                return;
            }

            if (a_movePlayer) {
                const auto intersectsSceneActor = std::ranges::any_of(a_actors, [&](RE::Actor* a_actor) {
                    if (!a_actor || a_actor == player)
                        return false;
                    const auto bound = std::ranges::find(actorBounds, a_actor, &ActorBound::actor);
                    return bound != actorBounds.end() && Intersects(playerBound->bound, bound->bound);
                });
                if (!intersectsSceneActor)
                    return;

                if (const auto target = FindSafePosition(player, player->GetPosition(), actorBounds)) {
                    player->SetPosition(*target, true);
                } else {
                    logger::warn("No safe position was found for the player within {:.0f} units.", MAX_SEARCH_DISTANCE);
                }
                return;
            }

            for (const auto actor : a_actors) {
                if (!actor || actor == player)
                    continue;

                const auto bound = std::ranges::find(actorBounds, actor, &ActorBound::actor);
                if (bound == actorBounds.end() || !Intersects(playerBound->bound, bound->bound))
                    continue;

                if (const auto target = FindSafePosition(actor, player->GetPosition(), actorBounds)) {
                    const auto position = actor->GetPosition();
                    bound->bound = Translate(bound->bound, { target->x - position.x, target->y - position.y, target->z - position.z });
                    actor->SetPosition(*target, true);
                } else {
                    logger::warn("No safe position was found for actor {:08X} within {:.0f} units.", actor->GetFormID(), MAX_SEARCH_DISTANCE);
                }
            }
        }

        inline bool IsBlockingDoor(const RE::TESObjectREFR* a_ref)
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

        inline RE::NiPoint3 ClosestPointOnSegment(const RE::NiPoint3& a_point, const RE::NiPoint3& a_a, const RE::NiPoint3& a_b)
        {
            const auto ab = a_b - a_a;
            const float lenSq = ab.SqrLength();
            if (lenSq <= 1e-6f) {
                return a_a;
            }
            const float t = std::clamp((a_point - a_a).Dot(ab) / lenSq, 0.0f, 1.0f);
            return a_a + ab * t;
        }

        inline RE::NiPoint3 ClosestPointOnTriangle(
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

        // Bounded Dijkstra over loaded navmesh triangles from an origin actor, respecting
        // closed/locked doors so furniture around corners, down hallways, or behind unlocked
        // doors is reachable while rooms behind locked/barred doors are excluded.
        class NavmeshReachability
        {
          public:
            NavmeshReachability(
                RE::Actor* a_originActor,
                float a_maxWalkDistance,
                std::span<const RE::TESObjectREFR* const> a_blockedDoors,
                std::span<const RE::TESObjectREFR* const> a_ignoredRefs) :
              originCell(a_originActor ? a_originActor->GetParentCell() : nullptr),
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

                const auto originPos = a_originActor->GetPosition();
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

            [[nodiscard]] bool HasNavmesh() const noexcept { return hasNavmesh; }

            [[nodiscard]] std::optional<float> GetWalkDistance(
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

                std::ranges::sort(candidates, [](const Candidate& a_lhs, const Candidate& a_rhs) {
                    return a_lhs.totalDist < a_rhs.totalDist;
                });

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

            bool IsEdgeBlockedByDoor(const RE::NiPoint3& a_fromCentroid, const RE::NiPoint3& a_toCentroid, const RE::NiPoint3& a_crossPoint) const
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

            bool HasUnobstructedAccess(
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

            RE::TESObjectCELL* originCell{ nullptr };
            std::vector<const RE::TESObjectREFR*> blockedDoors;
            std::vector<const RE::TESObjectREFR*> ignoredRefs;
            std::vector<ReachedTriangle> reached;
            bool hasNavmesh{ false };
        };
    }
}
