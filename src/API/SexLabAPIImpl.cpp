#include "API/SexLabAPIImpl.h"

namespace
{
    namespace API = SexLab::API;

    static_assert(sizeof(bool) == 1);

#define VERIFY_BASE_TAG(name) \
    static_assert(std::to_underlying(API::BaseTag::name) == std::to_underlying(Registry::Tag::name))

    VERIFY_BASE_TAG(SixtyNine);
    VERIFY_BASE_TAG(Anal);
    VERIFY_BASE_TAG(Asphyxiation);
    VERIFY_BASE_TAG(Blowjob);
    VERIFY_BASE_TAG(Boobjob);
    VERIFY_BASE_TAG(BreastSucking);
    VERIFY_BASE_TAG(Buttjob);
    VERIFY_BASE_TAG(Cowgirl);
    VERIFY_BASE_TAG(Cunnilingus);
    VERIFY_BASE_TAG(Deepthroat);
    VERIFY_BASE_TAG(Doggy);
    VERIFY_BASE_TAG(Dominant);
    VERIFY_BASE_TAG(DoublePenetration);
    VERIFY_BASE_TAG(FaceSitting);
    VERIFY_BASE_TAG(Facial);
    VERIFY_BASE_TAG(Feet);
    VERIFY_BASE_TAG(Fingering);
    VERIFY_BASE_TAG(Fisting);
    VERIFY_BASE_TAG(Footjob);
    VERIFY_BASE_TAG(Forced);
    VERIFY_BASE_TAG(Grinding);
    VERIFY_BASE_TAG(Handjob);
    VERIFY_BASE_TAG(Humiliation);
    VERIFY_BASE_TAG(LeadIn);
    VERIFY_BASE_TAG(LotusPosition);
    VERIFY_BASE_TAG(Masturbation);
    VERIFY_BASE_TAG(Missionary);
    VERIFY_BASE_TAG(Oral);
    VERIFY_BASE_TAG(Penetration);
    VERIFY_BASE_TAG(ProneBone);
    VERIFY_BASE_TAG(ReverseCowgirl);
    VERIFY_BASE_TAG(ReverseSpitroast);
    VERIFY_BASE_TAG(Rimming);
    VERIFY_BASE_TAG(Spanking);
    VERIFY_BASE_TAG(Spitroast);
    VERIFY_BASE_TAG(Teasing);
    VERIFY_BASE_TAG(Toys);
    VERIFY_BASE_TAG(Tribadism);
    VERIFY_BASE_TAG(TriplePenetration);
    VERIFY_BASE_TAG(Vaginal);
    VERIFY_BASE_TAG(Behind);
    VERIFY_BASE_TAG(Facing);
    VERIFY_BASE_TAG(Holding);
    VERIFY_BASE_TAG(Hugging);
    VERIFY_BASE_TAG(Kissing);
    VERIFY_BASE_TAG(Kneeling);
    VERIFY_BASE_TAG(Loving);
    VERIFY_BASE_TAG(Lying);
    VERIFY_BASE_TAG(Magic);
    VERIFY_BASE_TAG(Sitting);
    VERIFY_BASE_TAG(Spooning);
    VERIFY_BASE_TAG(Standing);
    VERIFY_BASE_TAG(Ryona);
    VERIFY_BASE_TAG(Gore);
    VERIFY_BASE_TAG(Oviposition);

#undef VERIFY_BASE_TAG

    struct SceneFilterListener
    {
        API::FilterHandle handle = 0;
        API::SceneFilterCallback callback = nullptr;
        void* userData = nullptr;
    };

    std::shared_mutex g_filterMutex{};
    std::vector<SceneFilterListener> g_sceneFilters{};
    std::atomic<bool> g_hasSceneFilters{ false };
    API::FilterHandle g_nextFilterHandle = 1;

    API::FilterHandle __cdecl RegisterSceneFilter(API::SceneFilterCallback a_callback, void* a_userData)
    {
        if (!a_callback) {
            return 0;
        }
        std::unique_lock lock{ g_filterMutex };
        const auto handle = g_nextFilterHandle++;
        g_sceneFilters.push_back({ handle, a_callback, a_userData });
        g_hasSceneFilters.store(true, std::memory_order_release);
        return handle;
    }

    bool __cdecl UnregisterSceneFilter(API::FilterHandle a_handle)
    {
        if (a_handle == 0) {
            return false;
        }
        std::unique_lock lock{ g_filterMutex };
        const auto it = std::ranges::find(g_sceneFilters, a_handle, &SceneFilterListener::handle);
        if (it == g_sceneFilters.end()) {
            return false;
        }
        g_sceneFilters.erase(it);
        g_hasSceneFilters.store(!g_sceneFilters.empty(), std::memory_order_release);
        return true;
    }

    bool __cdecl SceneViewHasTag(const void* a_sceneOpaque, const char* a_tag)
    {
        if (!a_sceneOpaque || !a_tag || a_tag[0] == '\0') {
            return false;
        }
        const auto* scene = static_cast<const Registry::Animation::Scene*>(a_sceneOpaque);
        return scene->GetTags().HasTag(RE::BSFixedString(a_tag));
    }

    constexpr API::InterfaceV1 g_interfaceV1{
        .RegisterSceneFilter = RegisterSceneFilter,
        .UnregisterSceneFilter = UnregisterSceneFilter,
        .SceneViewHasTag = SceneViewHasTag,
    };
}  // namespace

namespace SexLab::APIImpl
{
    API::FilterAction FilterScenes(const std::vector<RE::Actor*>& a_actors, const std::vector<RE::Actor*>& a_submissives, std::vector<const Registry::Animation::Scene*>& a_scenes, API::FilterSource a_source, const Registry::TagDetails* a_callerTags, bool a_isRetryPass)
    {
        if (a_scenes.empty() || !g_hasSceneFilters.load(std::memory_order_acquire)) {
            return API::FilterAction::Apply;
        }
        std::vector<SceneFilterListener> listeners;
        {
            std::shared_lock lock{ g_filterMutex };
            listeners = g_sceneFilters;
        }
        if (listeners.empty()) {
            return API::FilterAction::Apply;
        }

        const auto toHandles = [](const std::vector<RE::Actor*>& a_list) {
            return a_list | std::views::transform([](RE::Actor* a_actor) {
                return a_actor ? a_actor->GetHandle() : RE::ActorHandle{};
            }) | std::ranges::to<std::vector>();
        };
        const auto actorHandles = toHandles(a_actors);
        const auto submissiveHandles = toHandles(a_submissives);

        const auto views = a_scenes | std::views::transform([](const Registry::Animation::Scene* a_scene) {
            return API::SceneView{
                .opaque = a_scene,
                .id = a_scene->GetId().c_str(),
                .name = a_scene->GetName().c_str(),
                .baseTags = static_cast<API::BaseTag>(a_scene->GetTags().GetBaseTagsRaw()),
                .positionCount = a_scene->GetNumPositions(),
                .isPrivate = a_scene->IsPrivate(),
                .hasCreatures = a_scene->HasCreatures(),
                .requiresFurniture = a_scene->RequiresFurniture(),
            };
        }) | std::ranges::to<std::vector>();

        auto keep = std::make_unique<bool[]>(a_scenes.size());
        std::fill_n(keep.get(), a_scenes.size(), true);

        const auto callerBaseTags = [&](Registry::TagDetails::TagType a_type) {
            return a_callerTags ? static_cast<API::BaseTag>(a_callerTags->GetTags(a_type).GetBaseTagsRaw()) : API::BaseTag::None;
        };
        const API::SceneFilterEvent event{
            .source = a_source,
            .hasCallerTags = a_callerTags && !a_callerTags->IsEmpty(),
            .isRetryPass = a_isRetryPass,
            .callerRequiredBaseTags = callerBaseTags(Registry::TagDetails::Required),
            .callerDisallowedBaseTags = callerBaseTags(Registry::TagDetails::Disallow),
            .callerOptionalBaseTags = callerBaseTags(Registry::TagDetails::Optional),
            .actors = actorHandles.data(),
            .actorCount = static_cast<std::uint32_t>(actorHandles.size()),
            .submissives = submissiveHandles.data(),
            .submissiveCount = static_cast<std::uint32_t>(submissiveHandles.size()),
            .scenes = views.data(),
            .keep = keep.get(),
            .sceneCount = static_cast<std::uint32_t>(views.size()),
        };

        // Retrying only relaxes required/optional tags; with neither present it would yield the same pool
        const bool canRetry = a_source == API::FilterSource::Lookup && !a_isRetryPass && a_callerTags &&
                              (!a_callerTags->GetTags(Registry::TagDetails::Required).IsEmpty() || !a_callerTags->GetTags(Registry::TagDetails::Optional).IsEmpty());
        for (const auto& listener : listeners) {
            const auto action = listener.callback(&event, listener.userData);
            if (canRetry && action == API::FilterAction::RetryWithoutCallerTags) {
                return action;
            }
        }

        std::size_t kept = 0;
        for (std::size_t i = 0; i < a_scenes.size(); ++i) {
            if (keep[i]) {
                a_scenes[kept++] = a_scenes[i];
            }
        }
        a_scenes.resize(kept);
        return API::FilterAction::Apply;
    }
}  // namespace SexLab::APIImpl

extern "C" DLLEXPORT const SexLab::API::InterfaceV1* __cdecl SexLab_GetAPI_V1()
{
    return &g_interfaceV1;
}
