#pragma once

#include <span>

// https://gitlab.com/Shrimperator/skyrim-mod-betterthirdpersonselection/-/blob/main/src/SmoothCamStuff/RayCast.h?ref_type=heads

/* From SmoothCam */
namespace Raycast
{
    struct hkpGenericShapeData
    {
        intptr_t* unk;
        uint32_t shapeType;
    };

    struct rayHitShapeInfo
    {
        hkpGenericShapeData* hitShape;
        uint32_t unk;
    };

    typedef __declspec(align(16)) struct bhkRayResult
    {
        // The actual param given to the engine
        union
        {
            uint32_t data[16];
            struct
            {
                // Might be surface normal
                glm::vec4 rayUnkPos;
                // The normal vector of the ray
                glm::vec4 rayNormal;

                rayHitShapeInfo colA;
                rayHitShapeInfo colB;
            };
        };

        // Custom utility data, not part of the game

        // True if the trace hit something before reaching it's end position
        bool hit;
        // If the ray hit an object, this will point to it
        RE::NiAVObject* hitObject;
        // The length of the ray from start to hitPos
        float rayLength;
        // The position the ray hit, in world space
        glm::vec4 hitPos;

        // pad to 128
        uint64_t _pad;

        bhkRayResult() noexcept :
          hit(false), hitObject(nullptr) {}
    } RayResult;
    //static_assert(sizeof(RayResult) == 128);

    // Cast a ray from 'start' to 'end', returning the first thing it hits
    // This variant is used by the camera to test with the world for clipping
    //	Params:
    //		glm::vec4 start:     Starting position for the trace in world space
    //		glm::vec4 end:       End position for the trace in world space
    //		float traceHullSize: Size of the collision hull used for the trace
    //
    // Returns:
    //	RayResult:
    //		A structure holding the results of the ray cast.
    //		If the ray hit something, result.hit will be true.
    RayResult CastRay(glm::vec4 start, glm::vec4 end, float traceHullSize) noexcept;

    // Cast a ray from 'start' to 'end', returning the first thing it hits
    // This variant collides with pretty much any solid geometry
    //	Params:
    //		glm::vec4 start:     Starting position for the trace in world space
    //		glm::vec4 end:       End position for the trace in world space
    //
    // Returns:
    //	RayResult:
    //		A structure holding the results of the ray cast.
    //		If the ray hit something, result.hit will be true.
    RayResult hkpCastRay(const glm::vec4& start, const glm::vec4& end, std::span<const RE::NiAVObject* const> a_objectFilter = {}, std::span<const RE::TESObjectREFR* const> a_refFilter = {}, RE::TESObjectCELL* a_cell = nullptr) noexcept;

    // Casts repeatedly, stepping past every hit whose reference a_passThrough accepts.
    // Returns a miss if the path is clear, otherwise the first rejected hit (or the last hit once a_maxSteps runs out).
    template <class F>
    RayResult hkpCastRayThrough(glm::vec4 a_start, const glm::vec4& a_end, std::span<const RE::TESObjectREFR* const> a_refFilter, RE::TESObjectCELL* a_cell, int a_maxSteps, F&& a_passThrough)
    {
        std::vector<const RE::NiAVObject*> hitObjects;
        RayResult res{};
        for (int step = 0; step < a_maxSteps; ++step) {
            res = hkpCastRay(a_start, a_end, hitObjects, a_refFilter, a_cell);
            if (!res.hit || !a_passThrough(res.hitObject ? res.hitObject->GetUserData() : nullptr)) {
                break;
            }
            hitObjects.push_back(res.hitObject);
            a_start = res.hitPos;
        }
        return res;
    }
}
