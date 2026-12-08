#include "../RayCast.h"
#include "Offsets.h"
#include "bhkLinearCastCollector.h"

/* From SmoothCam */
SkyrimSE::bhkLinearCastCollector* getCastCollector() noexcept
{
    static SkyrimSE::bhkLinearCastCollector collector = SkyrimSE::bhkLinearCastCollector();
    return &collector;
}

#ifdef SKYRIMVR
Raycast::RayResult Raycast::CastRay(glm::vec4, glm::vec4, float) noexcept
{
    logger::critical("No VR implementation for RayCast::CastRay");
    return {};
}
#else
Raycast::RayResult Raycast::CastRay(glm::vec4 start, glm::vec4 end, float traceHullSize) noexcept
{
    if (((bool (*)(void))Offsets::NotOnGameThread.address())()) {
        logger::error("CastRay was called on wrong thread, this should never happen and can cause random CTD/freezes");
    }
    RayResult res;

    const auto ply = RE::PlayerCharacter::GetSingleton();
    const auto cam = RE::PlayerCamera::GetSingleton()->GetRuntimeData();
    if (!ply->parentCell || !cam.unk120)
        return res;

    auto physicsWorld = ply->parentCell->GetbhkWorld();
    if (physicsWorld) {
        typedef bool(__fastcall * RayCastFunType)(
            RE::PlayerCamera::Unk120 * physics, RE::bhkWorld * world, glm::vec4 & rayStart,
            glm::vec4 & rayEnd, uint32_t * rayResultInfo, RE::NiAVObject * *hitActor, float traceHullSize);

        static auto cameraCaster = REL::Relocation<RayCastFunType>(Offsets::CameraCaster);
        res.hit = cameraCaster(
            cam.unk120, physicsWorld,
            start, end, static_cast<uint32_t*>(res.data), &res.hitObject,
            traceHullSize);
    }

    if (res.hit) {
        res.hitPos = end;
        res.rayLength = glm::length(static_cast<glm::vec3>(res.hitPos) - static_cast<glm::vec3>(start));
    }

    return res;
}
#endif


Raycast::RayResult Raycast::hkpCastRay(const glm::vec4& start, const glm::vec4& end) noexcept
{
    return hkpCastRay(start, end, {}, {}, nullptr);
}

Raycast::RayResult Raycast::hkpCastRay(const glm::vec4& start, const glm::vec4& end, std::initializer_list<const RE::TESObjectREFR*> a_filter) noexcept
{
    return hkpCastRay(start, end, {}, std::span<const RE::TESObjectREFR* const>{ a_filter.begin(), a_filter.size() }, nullptr);
}

Raycast::RayResult Raycast::hkpCastRay(const glm::vec4& start, const glm::vec4& end, const std::vector<RE::NiAVObject*>& a_filter) noexcept
{
    return hkpCastRay(start, end, std::span<const RE::NiAVObject* const>{ a_filter.data(), a_filter.size() }, {}, nullptr);
}

Raycast::RayResult Raycast::hkpCastRay(
    const glm::vec4& start,
    const glm::vec4& end,
    std::span<const RE::NiAVObject* const> a_objectFilter,
    std::span<const RE::TESObjectREFR* const> a_refFilter,
    RE::TESObjectCELL* a_cell) noexcept
{
    if (((bool (*)(void))Offsets::NotOnGameThread.address())()) {
        logger::error("hkpCastRay was called on wrong thread, this should never happen and can cause random CTD/freezes");
    }
    const auto dif = end - start;
    const auto dif3 = glm::vec3(dif);
    if (glm::dot(dif3, dif3) < 1e-6f) {
        return {};
    }

    auto* cell = a_cell;
    if (!cell) {
        const auto player = RE::PlayerCharacter::GetSingleton();
        cell = player ? player->parentCell : nullptr;
    }
    if (!cell)
        return {};

    auto physicsWorld = cell->GetbhkWorld();
    if (!physicsWorld)
        return {};

    const auto hkpScale = RE::bhkWorld::GetWorldScale();

    SkyrimSE::bhkRayCastInfo info;
    info.start = start * hkpScale;
    info.end = dif * hkpScale;
    info.collector = getCastCollector();
    info.collector->reset();

    for (const auto niobj : a_objectFilter) {
        info.collector->addFilter(niobj);
    }
    for (const auto ref : a_refFilter) {
        info.collector->addRefFilter(ref);
    }

    typedef void (__thiscall RE::bhkWorld::*CastRay)(SkyrimSE::hkpRayCastInfo*) const;
    (physicsWorld->*reinterpret_cast<CastRay>(&RE::bhkWorld::PickObject))(&info);

    SkyrimSE::bhkRayHitResult best = {};
    best.hitFraction = 1.0f;
    glm::vec4 bestPos = {};

    for (auto& hit : info.collector->results) {
        const auto pos = (dif * hit.hitFraction) + start;
        if (best.hit == nullptr || hit.hitFraction < best.hitFraction) {
            best = hit;
            bestPos = pos;
        }
    }

    RayResult result;
    result.hitPos = bestPos;
    result.rayLength = glm::length(bestPos - start);

    if (!best.hit)
        return result;

    result.rayNormal = glm::vec4(best.normal, 0.0f);

    typedef RE::NiAVObject* (*_GetUserData)(SkyrimSE::bhkShapeList*);
    auto getAVObject = REL::Relocation<_GetUserData>(Offsets::GetNiAVObject);
    auto av = getAVObject(best.hit);

    result.hit = av != nullptr;
    result.hitObject = av;

    return result;
}
