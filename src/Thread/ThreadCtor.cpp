#include "Thread.h"

#include "API/SexLabAPIImpl.h"
#include "Registry/Util/RayCast.h"
#include "Registry/Util/RayCast/Offsets.h"
#include "Thread/Interface/FurnSelectMenu.h"
#include "Util/Navmesh.h"
#include "Util/WallDetector.h"
#include "Util/World.h"
#include <future>
#include <tuple>

namespace Thread
{
    Instance::Position::Position(RE::BGSRefAlias* alias, RE::Actor* actor, bool submissive, bool dominant) :
      alias(alias), data(actor, submissive)
    {
        const auto library = Registry::Library::GetSingleton();
        voice = library->GetVoice(actor, { "" });
        if (data.IsHuman()) {
            Registry::TagDetails tags{ submissive ? "Victim" : (dominant ? "Aggressor" : "") };
            expression = library->GetExpression(tags);
        } else {
            expression = nullptr;
        }
    }

    Instance::Instance(RE::TESQuest* a_linkedQst, const std::vector<RE::Actor*>& a_submissives, const SceneMapping& a_scenes, FurniturePreference a_furniturepref) :
      linkedQst(a_linkedQst), center(nullptr), scenes({})
    {
        const auto centerAct = InitializeReferences(a_submissives);
        const auto fragments = InitializeScenes(a_scenes, a_furniturepref);
        InitializeCenter(centerAct, a_furniturepref);
        if (Instance::pendingQst != nullptr) {
            return;  // pending impl handled by FinalizeCenterRefSelection()
        }
        FinalizeInstanceMake();
    }

    void Instance::FinalizeInstanceMake()
    {
        auto& priorityScenes = scenes[SceneType::Custom].empty() ? scenes[SceneType::Primary] : scenes[SceneType::Custom];
        const auto& centerTy = center.offset.type;
        for (auto&& sceneArr : scenes) {
            const auto removed = std::erase_if(sceneArr, [&](const auto& scene) {
                return !scene->IsCompatibleFurniture(centerTy);
            });
            if (&sceneArr == &priorityScenes) {
                if (sceneArr.empty())
                    throw std::runtime_error("No compatible scenes found for thread.");
                const auto centerName = center.GetRef() ? center.GetRef()->GetDisplayFullName() : "None";
                const auto centerId = center.GetRef() ? center.GetRef()->GetFormID() : 0;
                const auto totalScenes = sceneArr.size() + removed;
                logger::info("Thread validated. Center: {}, {:X}, Scenes: {}/{} scenes are compatible.", centerName, centerId, sceneArr.size(), totalScenes);
            }
        }
        const auto firstScene = Random::draw(scenes[SceneType::LeadIn].empty() ? priorityScenes : scenes[SceneType::LeadIn]);
        [[maybe_unused]] const auto success = SetActiveScene(firstScene);
        assert(success && "Failed to set active scene.");
    }

    RE::Actor* Instance::InitializeReferences(const std::vector<RE::Actor*>& a_submissives)
    {
        RE::Actor* centerAct{ nullptr };
        linkedQst->aliasAccessLock.LockForRead();
        for (auto&& alias : linkedQst->aliases) {
            const auto aliasref = alias ? skyrim_cast<RE::BGSRefAlias*>(alias) : nullptr;
            if (!aliasref)
                continue;
            if (alias->aliasName == CENTER_REF_NAME) {
                center = { aliasref };
            } else if (const auto ref = aliasref->GetActorReference()) {
                positions.emplace_back(aliasref, ref, std::ranges::contains(a_submissives, ref), !a_submissives.empty());
                if (ref->IsPlayerRef() || !centerAct) {
                    centerAct = ref;
                }
            }
        }
        linkedQst->aliasAccessLock.UnlockForRead();
        const auto centerId = center.GetRef() ? center.GetRef()->GetFormID() : 0;
        const auto centerName = center.GetRef() ? center.GetRef()->GetDisplayFullName() : "None";
        logger::info("Thread initialized. Center: {}, {:X}, Actors: {}.", centerName, centerId, positions.size());
        return centerAct;
    }

    std::vector<Registry::ActorFragment> Instance::InitializeScenes(const SceneMapping& a_scenes, FurniturePreference a_furniturepref)
    {
        logger::info("Initializing scenes: [{},{},{}].", a_scenes[SceneType::Primary].size(), a_scenes[SceneType::LeadIn].size(), a_scenes[SceneType::Custom].size());
        const auto fragments = std::ranges::fold_left(positions, std::vector<Registry::ActorFragment>{}, [&](auto&& acc, const auto& it) {
            return (acc.push_back(it.data), acc);
        });
        const auto getActor = [](const auto& it) { return it.data.GetActor(); };
        const auto isSubmissive = [](const auto& it) { return it.data.IsSubmissive(); };
        const auto actors = positions | std::views::transform(getActor) | std::ranges::to<std::vector>();
        const auto submissives = positions | std::views::filter(isSubmissive) | std::views::transform(getActor) | std::ranges::to<std::vector>();
        constexpr std::array<SexLab::API::FilterSource, SceneType::Total> filterSources{
            SexLab::API::FilterSource::ThreadPrimary,
            SexLab::API::FilterSource::ThreadLeadIn,
            SexLab::API::FilterSource::ThreadCustom,
        };
        for (size_t i = 0; i < SceneType::Total; i++) {
            scenes[i] = std::ranges::fold_left(a_scenes[i], std::vector<const Registry::Animation::Scene*>{}, [&](auto&& acc, const Registry::Animation::Scene* it) {
                if (it->FindAssignments(fragments).empty()) {
                    logger::warn("Scene {}, {} has no assignments.", it->GetId(), it->GetName());
                    return acc;
                } else if (it->RequiresFurniture() && a_furniturepref == FurniturePreference::Disallow) {
                    logger::warn("Scene {}, {} requires furniture, but furniture is disallowed.", it->GetId(), it->GetName());
                    return acc;
                }
                acc.push_back(it);
                return acc;
            });
            SexLab::APIImpl::FilterScenes(actors, submissives, scenes[i], filterSources[i]);
            if (i == SceneType::Primary && scenes[i].empty()) {
                logger::warn("No primary scenes found for thread.");
                const auto lib = Registry::Library::GetSingleton();
                auto subm = submissives;
                do {
                    scenes[i] = lib->LookupScenes(actors, {}, subm);
                    if (a_furniturepref == FurniturePreference::Disallow) {
                        std::erase_if(scenes[i], [](const Registry::Animation::Scene* a_scene) {
                            return a_scene->RequiresFurniture();
                        });
                    }
                    if (!scenes[i].empty())
                        break;
                    if (subm.empty())
                        break;
                    subm.pop_back();
                } while (true);
            }
        }
        logger::info("Scenes initialized: [{},{},{}].", scenes[SceneType::Primary].size(), scenes[SceneType::LeadIn].size(), scenes[SceneType::Custom].size());
        return fragments;
    }

    std::vector<const Registry::Animation::Scene*>& Instance::InitializeCenter(RE::Actor* centerAct, FurniturePreference furniturePreference)
    {
        auto& prioScenes = scenes[SceneType::Custom].empty() ? scenes[SceneType::Primary] : scenes[SceneType::Custom];
        if (prioScenes.empty()) {
            throw std::runtime_error("No primary scenes found for thread.");
        }
        const auto sceneTypes = std::ranges::fold_left(prioScenes, REX::EnumSet{ Registry::FurnitureType::None }, [](auto&& acc, const auto& it) {
            return acc | it->GetFurnitureTypes();
        });
        const bool allRequireFurniture = std::ranges::all_of(prioScenes, [](const auto* a_scene) {
            return a_scene->RequiresFurniture();
        });
        FurnitureMapping furnitureMap;
        std::promise<bool> promise;
        auto future = promise.get_future();
        auto selectionMethod = GetSelectionMethod(furniturePreference);
        if (allRequireFurniture && furniturePreference != FurniturePreference::Disallow && selectionMethod == CenterSelection::Actor) {
            selectionMethod = CenterSelection::Furniture;
        }
        SKSE::GetTaskInterface()->AddTask([&]() mutable {
            if (((bool (*)(void))Offsets::NotOnGameThread.address())()) {
                logger::error("Task is not on valid thread, this should never happen and can cause random CTD/freezes");
            }
            try {
                if (center.GetRef() && InitializeFixedCenter(centerAct, prioScenes, sceneTypes)) {
                    logger::info("Using fixed center {:X} with offset {}.", center.GetRef()->GetFormID(), center.offset.type.ToString());
                } else if (sceneTypes == Registry::FurnitureType::None) {
                    logger::info("No Furniture scenes found in thread. Using actor {:X} as center.", centerAct->GetFormID());
                    center.SetReference(centerAct, {});
                } else if (selectionMethod == CenterSelection::Actor) {
                    logger::info("Using actor {:X} as center.", centerAct->GetFormID());
                    center.SetReference(centerAct, {});
                } else {
                    furnitureMap = GetUniqueFurnituesOfTypeInBound(centerAct, sceneTypes);
                    if (furnitureMap.empty()) {
                        logger::info("No furniture found in range. Using actor {:X} as center.", centerAct->GetFormID());
                        center.SetReference(centerAct, {});
                    } else if (selectionMethod == CenterSelection::SelectionMenu) {
                        promise.set_value(false);
                        return;
                    } else {
                        const auto& chosen = furnitureMap.front();
                        center.SetReference(chosen.ref, chosen.offset, chosen.worldCoordinates);
                        if (chosen.offset.type.Is(Registry::FurnitureType::None)) {
                            logger::info("Using actor {:X} as center.", centerAct->GetFormID());
                        } else if (chosen.worldCoordinates) {
                            logger::info("Using detected {} surface (source {:X}) as center.", chosen.offset.type.ToString(), chosen.displayFormId);
                        } else {
                            logger::info("Using furniture {:X} with offset {} as center.", chosen.ref->GetFormID(), chosen.offset.type.ToString());
                        }
                    }
                }
            } catch (const std::exception& e) {
                logger::error("Thread initialization failed: {}", e.what());
                if (!center.GetRef() && centerAct) {
                    center.SetReference(centerAct, {});
                }
            }
            promise.set_value(true);
        });
        future.wait();
        if (!future.get()) {
            InitializeCenterRefMenu(furnitureMap, centerAct);
        }
        return prioScenes;
    }

    bool Instance::InitializeFixedCenter(RE::Actor* centerAct, std::vector<const Registry::Animation::Scene*>& prioScenes, REX::EnumSet<Registry::FurnitureType::Value> sceneTypes)
    {
        const auto& details = center.details = Registry::Library::GetSingleton()->GetFurnitureDetails(center.GetRef());
        if (((bool (*)(void))Offsets::NotOnGameThread.address())()) {
            logger::error("Initialize Fixed Center called on wrong thread, not executing!");
            return false;
        }
        if (details) {
            const auto isCompatible = [&](Registry::FurnitureType a_type) {
                return std::ranges::any_of(prioScenes, [&](const auto& scene) { return scene->IsCompatibleFurniture(a_type); });
            };
            auto matched = PickFurnitureOffset(details->GetClosestCoordinatesInBound(center.GetRef(), sceneTypes, centerAct, GetPositionRefs()), isCompatible);
            if (!matched) {
                matched = PickFurnitureOffset(details->GetClosestCoordinates(center.GetRef(), sceneTypes, centerAct), isCompatible);
            }
            if (matched) {
                center.offset = *matched;
                return true;
            }
        }
        if (std::ranges::any_of(prioScenes, [](const auto& scene) { return scene->IsCompatibleFurniture(Registry::FurnitureType::None); })) {
            center.offset = { Registry::FurnitureType::None, {} };
            return true;
        }
        logger::warn("Center reference {:X} is not compatible with any scene.", center.GetRef()->GetFormID());
        return false;
    }

    std::optional<Registry::FurnitureOffset> Instance::PickFurnitureOffset(const std::vector<Registry::FurnitureOffset>& a_offsets, const std::function<bool(Registry::FurnitureType)>& a_isCompatible)
    {
        // Prefer a bed, otherwise the first compatible offset
        std::optional<Registry::FurnitureOffset> ret;
        for (const auto& offset : a_offsets) {
            if (!a_isCompatible(offset.type)) {
                continue;
            }
            if (offset.type.IsBed()) {
                return offset;
            }
            if (!ret) {
                ret = offset;
            }
        }
        return ret;
    }

    Instance::CenterSelection Instance::GetSelectionMethod(FurniturePreference furniturePreference)
    {
        if (furniturePreference == FurniturePreference::Disallow) {
            return CenterSelection::Actor;
        } else if (furniturePreference == FurniturePreference::Prefer) {
            return CenterSelection::Furniture;
        }
        const auto pickRandom = []() {
            return Random::draw<float>(0.0f, 1.0f) < Settings::fFurniturePreference ? CenterSelection::Furniture : CenterSelection::Actor;
        };
        const auto player = RE::PlayerCharacter::GetSingleton();
        const auto position = GetPosition(player);
        if (!position) {
            switch (Settings::FurnitureSlection(Settings::iNPCBed)) {
            case Settings::FurnitureSlection::Never:
                return CenterSelection::Actor;
            case Settings::FurnitureSlection::Always:
                return CenterSelection::Furniture;
            case Settings::FurnitureSlection::Sometimes:
                return pickRandom();
            default:
                logger::error("Invalid furniture selection setting (npc): {}", Settings::iNPCBed);
                return CenterSelection::Actor;
            }
        } else {
            switch (Settings::FurnitureSlection(Settings::iAskBed)) {
            case Settings::FurnitureSlection::Never:
                return CenterSelection::Actor;
            case Settings::FurnitureSlection::Always:
                return CenterSelection::Furniture;
            case Settings::FurnitureSlection::AskAlways:
                return CenterSelection::SelectionMenu;
            case Settings::FurnitureSlection::IfNotSubmissive:
                if (!position->data.IsSubmissive()) {
                    return CenterSelection::SelectionMenu;
                }
                __fallthrough;
            case Settings::FurnitureSlection::Sometimes:
                return pickRandom();
            default:
                logger::error("Invalid furniture selection setting (player): {}", Settings::iAskBed);
                return CenterSelection::Actor;
            }
        }
    }

    Instance::FurnitureMapping Instance::GetUniqueFurnituesOfTypeInBound(RE::Actor* a_centerAct, REX::EnumSet<Registry::FurnitureType::Value> a_furnitureTypes)
    {
        if (!a_centerAct) {
            return {};
        }

        const auto ignoredRefs = GetPositionRefs();

        std::vector<const RE::TESObjectREFR*> inUseFurniture{};
        std::vector<RE::NiPoint3> excludedWallPositions{};
        if (const auto processlist = RE::ProcessLists::GetSingleton()) {
            for (const auto& handle : processlist->highActorHandles) {
                const auto it = handle.get().get();
                if (!it || GetPosition(it))
                    continue;
                if (const auto furni = it->GetOccupiedFurniture().get()) {
                    inUseFurniture.push_back(furni.get());
                }
            }
        }
        {
            std::shared_lock lock{ _mInstances };
            for (const auto& inst : instances) {
                if (inst->isEnding) {
                    continue;
                }
                if (inst->center.worldCoordinates) {
                    excludedWallPositions.push_back(inst->center.worldCoordinates->AsNiPoint());
                } else if (const auto usedRef = inst->GetCenterRef()) {
                    inUseFurniture.push_back(usedRef);
                }
            }
        }

        const float scanRadius = Settings::fFurnitureScanRadius;
        const float scanRadiusSq = scanRadius * scanRadius;
        const float maxWalkDistance = scanRadius * 1.5f;
        const auto centerPos = a_centerAct->GetPosition();
        const auto library = Registry::Library::GetSingleton();

        struct CandidateRef
        {
            RE::TESObjectREFR* ref;
            const Registry::FurnitureDetails* details;
        };
        std::vector<CandidateRef> candidates{};
        std::vector<const RE::TESObjectREFR*> blockedDoors{};

        Util::ForEachObjectInRange(a_centerAct, maxWalkDistance, [&](RE::TESObjectREFR* a_ref) {
            if (!a_ref || a_ref->IsDisabled() || a_ref->IsDeleted()) {
                return RE::BSContainer::ForEachResult::kContinue;
            }
            if (Util::World::IsBlockingDoor(a_ref)) {
                blockedDoors.push_back(a_ref);
                return RE::BSContainer::ForEachResult::kContinue;
            }
            if (a_ref->IsDestroyed() || centerPos.GetSquaredDistance(a_ref->GetPosition()) > scanRadiusSq) {
                return RE::BSContainer::ForEachResult::kContinue;
            }
            if (std::ranges::contains(inUseFurniture, a_ref)) {
                return RE::BSContainer::ForEachResult::kContinue;
            }
            const auto details = library->GetFurnitureDetails(a_ref);
            if (!details || details->GetTypes().none(a_furnitureTypes.get())) {
                return RE::BSContainer::ForEachResult::kContinue;
            }
            candidates.push_back({ a_ref, details });
            return RE::BSContainer::ForEachResult::kContinue;
        });

        const bool scanWalls = a_furnitureTypes.any(Registry::FurnitureType::Wall);
        if (candidates.empty() && !scanWalls) {
            return {};
        }

        const Util::World::NavmeshReachability navmesh{ a_centerAct, maxWalkDistance, blockedDoors, ignoredRefs };
        const auto fallbackReachDistance = [&](const RE::TESObjectREFR* a_ref, const RE::NiPoint3& a_targetPos) -> std::optional<float> {
            auto refFilter = ignoredRefs;
            refFilter.push_back(a_ref);
            auto* cell = a_ref->GetParentCell();
            const glm::vec4 endPoint{ a_targetPos.x, a_targetPos.y, a_targetPos.z + 32.0f, 0.0f };
            const bool reachable = std::ranges::any_of(ignoredRefs, [&](const RE::TESObjectREFR* a_act) {
                const auto actPos = a_act->GetPosition();
                const glm::vec4 startPoint{ actPos.x, actPos.y, actPos.z + 56.0f, 0.0f };
                return !Raycast::hkpCastRayThrough(startPoint, endPoint, refFilter, cell, 8, Util::World::CanWalkPast).hit;
            });
            return reachable ? std::optional<float>{ centerPos.GetDistance(a_targetPos) } : std::nullopt;
        };

        struct ScoredFurniture
        {
            FurnitureCandidate candidate;
            float walkDist;
            float bestRefDist;
        };
        std::vector<ScoredFurniture> scoredResults{};

        for (const auto& [ref, details] : candidates) {
            const auto validOffsets = details->GetCoordinatesInBound(ref, a_furnitureTypes, ignoredRefs);
            if (validOffsets.empty()) {
                continue;
            }
            const Registry::Coordinate refCoord{ ref };
            std::map<Registry::FurnitureType, std::pair<Registry::Coordinate, float>> bestPerType{};
            for (const auto& [type, offset] : validOffsets) {
                const auto worldPos = offset.ApplyReturn(refCoord).AsNiPoint();
                const float snapRadius = type.IsBed() ? 110.0f : 80.0f;
                const auto walkDist = navmesh.HasNavmesh() ?
                                          navmesh.GetWalkDistance(worldPos, ref, snapRadius) :
                                          fallbackReachDistance(ref, worldPos);
                if (!walkDist) {
                    continue;
                }
                auto [it, inserted] = bestPerType.try_emplace(type, offset, *walkDist);
                if (!inserted && *walkDist < it->second.second) {
                    it->second = { offset, *walkDist };
                }
            }
            if (bestPerType.empty()) {
                continue;
            }
            const float bestRefDist = std::ranges::min(bestPerType | std::views::values | std::views::elements<1>);
            for (const auto& [type, entry] : bestPerType) {
                if (type.Is(Registry::FurnitureType::Wall)) {
                    excludedWallPositions.push_back(entry.first.ApplyReturn(refCoord).AsNiPoint());
                }
                scoredResults.push_back({
                    .candidate = { ref, { type, entry.first }, std::nullopt, ref->GetFormID() },
                    .walkDist = entry.second,
                    .bestRefDist = bestRefDist,
                });
            }
        }

        if (scanWalls && navmesh.HasNavmesh()) {
            constexpr float EXCLUDED_WALL_DEDUP_SQ = 90.0f * 90.0f;
            for (const auto& wall : Util::World::FindReachableWalls(navmesh, scanRadius)) {
                const auto wallPos = wall.coordinates.AsNiPoint();
                const bool nearExcluded = std::ranges::any_of(excludedWallPositions, [&](const RE::NiPoint3& a_pos) {
                    return wallPos.GetSquaredDistance(a_pos) <= EXCLUDED_WALL_DEDUP_SQ;
                });
                if (nearExcluded) {
                    continue;
                }
                scoredResults.push_back({
                    .candidate = { a_centerAct, { Registry::FurnitureType::Wall }, wall.coordinates, wall.sourceFormId },
                    .walkDist = wall.walkDist,
                    .bestRefDist = wall.walkDist,
                });
            }
        }

        // Authored furniture (beds/chairs/tables) takes priority over generic room walls
        // unless the actor is already standing right up against a wall or no other furniture exists.
        constexpr float WALL_IMMEDIATE_RADIUS = 90.0f;
        const auto sortKey = [](const ScoredFurniture& a_item) {
            const bool isDynamicWall = a_item.candidate.worldCoordinates.has_value();
            return std::tuple{
                isDynamicWall && a_item.walkDist > WALL_IMMEDIATE_RADIUS,
                a_item.bestRefDist,
                isDynamicWall,
                a_item.candidate.ref->GetFormID(),
                !a_item.candidate.offset.type.IsBed(),
                a_item.walkDist
            };
        };
        std::ranges::sort(scoredResults, {}, sortKey);
        return scoredResults | std::views::transform(&ScoredFurniture::candidate) | std::ranges::to<FurnitureMapping>();
    }

    void Instance::InitializeCenterRefMenu(const FurnitureMapping& a_furnitures, RE::Actor* a_tmpCenter)
    {
        std::vector<Interface::FurnSelectMenu::Item> items;
        const auto actName = std::format("{}", a_tmpCenter->GetDisplayFullName());
        const auto actID = std::format("0x{:X}", a_tmpCenter->GetFormID());
        items.emplace_back(actName, "", actID);
        for (const auto& candidate : a_furnitures) {
            const auto itemName = candidate.worldCoordinates ? std::string{} : std::format("{}", candidate.ref->GetDisplayFullName());
            const auto itemType = std::format("{}", candidate.offset.type.ToString());
            const auto itemID = candidate.displayFormId ? std::format("0x{:X}", candidate.displayFormId) : std::string{};
            items.emplace_back(itemName, itemType, itemID);
        }
        Instance::pendingFurnitureMap = a_furnitures;
        Instance::pendingCenterAct = a_tmpCenter;
        Instance::pendingQst = linkedQst;
        Interface::FurnSelectMenu::GetSingleton().Open(linkedQst, items);
    }

    void Instance::SetCenterRefSelected(size_t a_index)
    {
        // Called by Interface::FurnSelectMenu
        if (a_index == 0 || a_index > pendingFurnitureMap.size()) {
            logger::info("SetCenterRefSelected: using actor {:X} as center.", Instance::pendingCenterAct->GetFormID());
            center.SetReference(Instance::pendingCenterAct, {});
        } else {
            const auto selected = pendingFurnitureMap.at(a_index - 1);
            center.SetReference(selected.ref, selected.offset, selected.worldCoordinates);
            if (selected.offset.type.Is(Registry::FurnitureType::None)) {
                logger::info("SetCenterRefSelected: using actor {:X} as center.", pendingCenterAct->GetFormID());
            } else if (selected.worldCoordinates) {
                logger::info("SetCenterRefSelected: using detected {} surface (source {:X}) as center.", selected.offset.type.ToString(), selected.displayFormId);
            } else {
                logger::info("SetCenterRefSelected: using furniture {:X} with offset {} as center.", selected.ref->GetFormID(), selected.offset.type.ToString());
            }
        }
        Instance::pendingFurnitureMap.clear();
        Instance::pendingCenterAct = nullptr;
        const auto qst = Instance::pendingQst;
        Instance::pendingQst = nullptr;
        FinalizeCenterRefSelection(qst);
    }

    void Instance::FinalizeCenterRefSelection(RE::TESQuest* a_linkedQst)
    {
        std::thread([a_linkedQst]() {
            std::unique_ptr<Instance> instance{};
            {
                std::unique_lock lock{ _mInstances };
                const auto it = std::ranges::find_if(pendingInstances, [a_linkedQst](const auto& i) { return i->linkedQst == a_linkedQst; });
                if (it == pendingInstances.end()) {
                    logger::error("FinalizeCenterRefSelection: no pending instance found for TESQuest {:X}.", a_linkedQst->formID);
                    DispatchContinueSetup(a_linkedQst, false);
                    return;
                }
                instance = std::move(*it);
                pendingInstances.erase(it);
            }
            try {
                instance->FinalizeInstanceMake();
                std::unique_lock lock{ _mInstances };
                instances.emplace_back(std::move(instance));
                DispatchContinueSetup(a_linkedQst, true);
            } catch (const std::exception& e) {
                logger::error("FinalizeCenterRefSelection: Failed to complete thread instance: {}", e.what());
                DispatchContinueSetup(a_linkedQst, false);
            }
        }).detach();
    }

}  // namespace Thread
