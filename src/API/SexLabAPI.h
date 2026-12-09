#pragma once

#include <cstdint>

#include "RE/B/BSPointerHandle.h"

namespace SexLab::API
{
    inline constexpr auto kPluginDLL = L"SexLabUtil.dll";
    inline constexpr auto kGetAPIFunctionNameV1 = "SexLab_GetAPI_V1";
    inline constexpr std::uint32_t kVersion = 1;

    // Bitmask mirroring Registry::Tag in SexLab P+.
    enum class BaseTag : std::uint64_t
    {
        None = 0,

        SixtyNine = 1ULL << 0,
        Anal = 1ULL << 1,
        Asphyxiation = 1ULL << 2,
        Blowjob = 1ULL << 3,
        Boobjob = 1ULL << 4,
        BreastSucking = 1ULL << 5,
        Buttjob = 1ULL << 6,
        Cowgirl = 1ULL << 7,
        Cunnilingus = 1ULL << 8,
        Deepthroat = 1ULL << 9,
        Doggy = 1ULL << 10,
        Dominant = 1ULL << 11,
        DoublePenetration = 1ULL << 12,
        FaceSitting = 1ULL << 13,
        Facial = 1ULL << 14,
        Feet = 1ULL << 15,
        Fingering = 1ULL << 16,
        Fisting = 1ULL << 17,
        Footjob = 1ULL << 18,
        Forced = 1ULL << 19,
        Grinding = 1ULL << 20,
        Handjob = 1ULL << 21,
        Humiliation = 1ULL << 22,
        LeadIn = 1ULL << 23,
        LotusPosition = 1ULL << 24,
        Masturbation = 1ULL << 25,
        Missionary = 1ULL << 26,
        Oral = 1ULL << 27,
        Penetration = 1ULL << 28,
        ProneBone = 1ULL << 29,
        ReverseCowgirl = 1ULL << 30,
        ReverseSpitroast = 1ULL << 31,
        Rimming = 1ULL << 32,
        Spanking = 1ULL << 33,
        Spitroast = 1ULL << 34,
        Teasing = 1ULL << 35,
        Toys = 1ULL << 36,
        Tribadism = 1ULL << 37,
        TriplePenetration = 1ULL << 38,
        Vaginal = 1ULL << 39,

        Behind = 1ULL << 40,
        Facing = 1ULL << 41,
        Holding = 1ULL << 42,
        Hugging = 1ULL << 43,
        Kissing = 1ULL << 44,
        Kneeling = 1ULL << 45,
        Loving = 1ULL << 46,
        Lying = 1ULL << 47,
        Magic = 1ULL << 48,
        Sitting = 1ULL << 49,
        Spooning = 1ULL << 50,
        Standing = 1ULL << 51,

        Ryona = 1ULL << 52,
        Gore = 1ULL << 53,
        Oviposition = 1ULL << 54,
    };

    [[nodiscard]] constexpr BaseTag operator|(BaseTag a_lhs, BaseTag a_rhs) noexcept
    {
        return static_cast<BaseTag>(static_cast<std::uint64_t>(a_lhs) | static_cast<std::uint64_t>(a_rhs));
    }

    [[nodiscard]] constexpr BaseTag operator&(BaseTag a_lhs, BaseTag a_rhs) noexcept
    {
        return static_cast<BaseTag>(static_cast<std::uint64_t>(a_lhs) & static_cast<std::uint64_t>(a_rhs));
    }

    [[nodiscard]] constexpr bool HasBaseTag(BaseTag a_flags, BaseTag a_check) noexcept
    {
        return (a_flags & a_check) == a_check;
    }

    [[nodiscard]] constexpr bool HasAnyBaseTag(BaseTag a_flags, BaseTag a_check) noexcept
    {
        return (a_flags & a_check) != BaseTag::None;
    }

    enum class FilterSource : std::uint32_t
    {
        Lookup = 0,         // Registry::Library::LookupScenes
        ThreadPrimary = 1,  // Thread::Instance::InitializeScenes (Primary)
        ThreadLeadIn = 2,   // Thread::Instance::InitializeScenes (LeadIn)
        ThreadCustom = 3,   // Thread::Instance::InitializeScenes (Custom / Forced)
        Validate = 4,       // SexLabRegistry::ValidateScenes*
    };

    enum class FilterAction : std::uint32_t
    {
        // Apply the keep[] mask as modified by the callback.
        Apply = 0,
        // Lookup only, first pass, and only if the caller passed required or optional tags: drop the caller's
        // required and optional tags and invoke all registered filters again (isRetryPass = true) against every
        // enabled scene for these actors. The caller's disallowed tags (including custom ones) are still applied.
        RetryWithoutCallerTags = 1,
    };

    struct SceneView
    {
        // Temporary opaque handle valid only during the callback; pass to InterfaceV1::SceneViewHasTag.
        const void* opaque = nullptr;
        const char* id = nullptr;
        const char* name = nullptr;
        BaseTag baseTags = BaseTag::None;
        std::uint32_t positionCount = 0;
        bool isPrivate = false;
        bool hasCreatures = false;
        bool requiresFurniture = false;
    };

    struct SceneFilterEvent
    {
        std::uint32_t apiVersion = kVersion;
        std::uint32_t size = sizeof(SceneFilterEvent);

        FilterSource source = FilterSource::Lookup;
        bool hasCallerTags = false;
        bool isRetryPass = false;

        BaseTag callerRequiredBaseTags = BaseTag::None;
        BaseTag callerDisallowedBaseTags = BaseTag::None;
        BaseTag callerOptionalBaseTags = BaseTag::None;

        const RE::ActorHandle* actors = nullptr;
        std::uint32_t actorCount = 0;

        const RE::ActorHandle* submissives = nullptr;
        std::uint32_t submissiveCount = 0;

        const SceneView* scenes = nullptr;
        // Initialized to true for all scenes before the first listener runs; set keep[i] = false to exclude.
        bool* keep = nullptr;
        std::uint32_t sceneCount = 0;
    };

    using FilterHandle = std::uint64_t;
    using SceneFilterCallback = FilterAction(__cdecl*)(const SceneFilterEvent* a_event, void* a_userData);

    using RegisterSceneFilterFn = FilterHandle(__cdecl*)(SceneFilterCallback a_callback, void* a_userData);
    using UnregisterSceneFilterFn = bool(__cdecl*)(FilterHandle a_handle);

    // Checks base tags, extra tags, and annotations on a SceneView::opaque handle during a filter callback.
    using SceneViewHasTagFn = bool(__cdecl*)(const void* a_sceneOpaque, const char* a_tag);

    struct InterfaceV1
    {
        std::uint32_t version = kVersion;
        std::uint32_t size = sizeof(InterfaceV1);

        RegisterSceneFilterFn RegisterSceneFilter = nullptr;
        UnregisterSceneFilterFn UnregisterSceneFilter = nullptr;

        SceneViewHasTagFn SceneViewHasTag = nullptr;
    };

    // Thread-safe registration/unregistration. Filter callbacks may execute on Papyrus VM or worker threads
    // (such as thread-instance creation), so callbacks must not perform game-thread-only mutations directly.
    // SceneFilterEvent and all nested pointers (including SceneView::opaque) are temporary; copy any needed
    // data before returning from the callback.
    // The same scenes may be filtered more than once per scene start (e.g. scenes found by Lookup are filtered
    // again as ThreadPrimary), so callbacks must be deterministic and free of side effects.

    // Resolve with GetProcAddress(GetModuleHandleW(kPluginDLL), kGetAPIFunctionNameV1).
    using GetAPIV1Fn = const InterfaceV1*(__cdecl*)();
}  // namespace SexLab::API
