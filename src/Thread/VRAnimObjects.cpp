#include "VRAnimObjects.h"
#include <cctype>
#include <Windows.h>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>

namespace Thread::VRAnimObjects
{
    namespace
    {
        struct Attachment
        {
            RE::NiPointer<RE::NiNode> parent;
            RE::NiPointer<RE::NiAVObject> model;
            std::optional<RE::NiTransform> sceneLocal;
        };
        std::unordered_map<std::string, std::vector<std::string>> events;
        std::vector<Attachment> attachments;
        RE::NiPointer<RE::NiAVObject> ownerRoot;
        std::string currentEvent;
        std::optional<Registry::Coordinate> appliedSlot, requestedSlot;
        float appliedScale{};
        std::mutex requestMutex;
        uint64_t revision{};
        bool updateQueued{};

        bool Eligible(RE::Actor* actor) { return REL::Module::IsVR() && actor && actor->IsPlayerRef(); }
        std::string Lower(std::string value)
        {
            const auto begin = value.find_first_not_of(" \t\r\n");
            if (begin == std::string::npos) return {};
            value = value.substr(begin, value.find_last_not_of(" \t\r\n") - begin + 1);
            std::ranges::transform(value, value.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return value;
        }
        bool Valid(const Registry::Coordinate& slot)
        {
            return std::isfinite(slot.location.x) && std::isfinite(slot.location.y) &&
                   std::isfinite(slot.location.z) && std::isfinite(slot.rotation);
        }
        uint64_t BeginRequest(std::optional<Registry::Coordinate> slot)
        {
            std::scoped_lock lock(requestMutex);
            requestedSlot = std::move(slot);
            updateQueued = false;
            return ++revision;
        }
        std::pair<bool, std::optional<Registry::Coordinate>> Snapshot(uint64_t token, bool finishUpdate = false)
        {
            std::scoped_lock lock(requestMutex);
            if (token != revision) return {false, std::nullopt};
            if (finishUpdate) updateQueued = false;
            return {true, requestedSlot};
        }
        void Refresh(RE::NiAVObject* model, RE::NiNode* parent)
        {
            model->CullNode(false);
            RE::NiUpdateData update{0.0f, RE::NiUpdateData::Flag::kDirty};
            model->Update(update);
            parent->UpdateWorldBound();
        }
        void RemoveModels()
        {
            for (auto& item : attachments)
                if (item.model->parent == item.parent.get())
                    item.parent->DetachChild(item.model.get());
            attachments.clear();
            ownerRoot.reset();
            appliedSlot.reset();
        }
        float BodyScale(RE::Actor* actor)
        {
            const auto* npc = actor->GetNodeByName("NPC");
            return actor->GetScale() * (npc ? npc->local.scale : 1.0f);
        }
        RE::NiTransform SlotTransform(const Registry::Coordinate& slot, float scale)
        {
            RE::NiTransform result;
            result.translate = slot.AsNiPoint();
            result.rotate.SetEulerAnglesXYZ(0, 0, slot.rotation);
            result.scale = scale;
            return result;
        }
        void Attach(RE::Actor* actor, const std::string& event, const Registry::Coordinate& slot)
        {
            RemoveModels();
            currentEvent = event;
            auto* root = actor->Get3D(false);
            if (!root)
                return;
            ownerRoot.reset(root);
            appliedSlot = slot;
            appliedScale = BodyScale(actor);
            const auto found = events.find(event);
            if (found == events.end() || !std::isfinite(appliedScale) || appliedScale <= 0)
                return;
            for (const auto& id : found->second) {
                auto* form = RE::TESForm::LookupByEditorID<RE::TESObjectANIO>(id);
                if (!form || !form->GetModel() || !*form->GetModel()) {
                    logger::warn("VR animation object '{}' has no usable ANIO model", id);
                    continue;
                }
                RE::NiPointer<RE::NiNode> loaded;
                const RE::BSModelDB::DBTraits::ArgsType args{};
                if (RE::BSModelDB::Demand(form->GetModel(), loaded, args) != RE::BSResource::ErrorCode::kNone || !loaded) {
                    logger::warn("Unable to load VR animation object model '{}'", form->GetModel());
                    continue;
                }
                RE::NiPointer<RE::NiObject> clone{loaded->Clone()};
                RE::NiPointer<RE::NiAVObject> model{netimmerse_cast<RE::NiAVObject*>(clone.get())};
                if (!model || !model->AsNode())
                    continue;
                std::string prn, frn;
                for (uint16_t i = 0; i < model->GetExtraDataSize() && (prn.empty() || frn.empty()); ++i) {
                    const auto* extra = netimmerse_cast<RE::NiStringExtraData*>(model->GetExtraDataAt(i));
                    if (!extra || !extra->value || !*extra->value) continue;
                    const auto key = Lower(extra->GetName().c_str());
                    auto* value = key == "prn" ? &prn : key == "frn" ? &frn : nullptr;
                    if (value && value->empty()) *value = extra->value;
                }
                const bool scene = prn.empty() && Lower(frn) == "scene root";
                auto* bone = root->GetObjectByName(prn.empty() ? (frn.empty() ? "NPC Root [Root]" : frn.c_str()) : prn.c_str());
                if (!bone || !bone->AsNode())
                    bone = root->GetObjectByName("NPC Root [Root]");
                auto* parent = scene && root->parent ? root->parent->AsNode() : (bone ? bone->AsNode() : nullptr);
                if (!parent)
                    continue;
                Attachment item{RE::NiPointer<RE::NiNode>(parent), model, std::nullopt};
                if (scene && parent == root->parent) {
                    item.sceneLocal = model->local;
                    model->local = parent->world.Invert() * (SlotTransform(slot, appliedScale) * *item.sceneLocal);
                }
                parent->AttachChild(model.get(), true);
                Refresh(model.get(), parent);
                attachments.push_back(std::move(item));
            }
        }
    }

    void Initialize()
    {
        if (!REL::Module::IsVR())
            return;
        events.clear();
        std::error_code error;
        const auto path = std::filesystem::current_path(error) / "Data/meshes/actors/character/animations";
        const auto options = std::filesystem::directory_options::skip_permission_denied;
        for (std::filesystem::recursive_directory_iterator it(path, options, error), end; it != end; it.increment(error)) {
            if (error) { error.clear(); continue; }
            if (!it->is_regular_file(error))
                continue;
            const auto name = it->path().filename().native();
            const auto first = name.find_first_not_of(L" \t\r\n"), last = name.find_last_not_of(L" \t\r\n");
            if (first == std::wstring::npos || last - first + 1 < 14 ||
                CompareStringOrdinal(name.c_str() + first, 5, L"fnis_", 5, TRUE) != CSTR_EQUAL ||
                CompareStringOrdinal(name.c_str() + last - 8, 9, L"_list.txt", 9, TRUE) != CSTR_EQUAL)
                continue;
            std::ifstream file(it->path());
            for (std::string line; std::getline(file, line);) {
                std::istringstream stream(line);
                std::string previous, hkx;
                while (stream >> hkx && hkx.front() != '\'' && !Lower(hkx).ends_with(".hkx")) previous = hkx;
                if (previous.empty() || !stream || hkx.front() == '\'') continue;
                auto& objects = events[Lower(previous)];
                for (std::string token; stream >> token && token.front() != '\'';) {
                    auto id = token.substr(0, token.find('/'));
                    if (!id.empty() && !std::ranges::contains(objects, id))
                        objects.push_back(std::move(id));
                }
            }
        }
    }

    void Apply(RE::Actor* actor, std::string event, const Registry::Coordinate& slot)
    {
        if (!Eligible(actor) || !Valid(slot))
            return;
        const auto token = BeginRequest(slot);
        SKSE::GetTaskInterface()->AddTask([handle = actor->GetHandle(), event = Lower(std::move(event)), token]() {
            const auto [current, slot] = Snapshot(token);
            const auto actor = handle.get();
            if (current && slot && actor)
                Attach(actor.get(), event, *slot);
        });
    }

    void Update(RE::Actor* actor, const Registry::Coordinate& slot)
    {
        if (!Eligible(actor) || !Valid(slot))
            return;
        uint64_t token;
        {
            std::scoped_lock lock(requestMutex);
            if (!requestedSlot)
                return;
            requestedSlot = slot;
            if (updateQueued)
                return;
            updateQueued = true;
            token = revision;
        }
        SKSE::GetTaskInterface()->AddTask([handle = actor->GetHandle(), token]() {
            const auto [current, slot] = Snapshot(token, true);
            if (!current) return;
            const auto actor = handle.get();
            if (!slot || !actor)
                return;
            auto* root = actor->Get3D(false);
            if (!root) {
                RemoveModels();
                return;
            }
            if (root != ownerRoot.get()) {
                const auto event = currentEvent;
                if (!event.empty()) Attach(actor.get(), event, *slot);
                return;
            }
            const auto scale = BodyScale(actor.get());
            if (!std::isfinite(scale) || scale <= 0 || (appliedSlot && *appliedSlot == *slot && scale == appliedScale))
                return;
            const auto target = SlotTransform(*slot, scale);
            for (auto& item : attachments) {
                if (item.sceneLocal && item.model->parent == item.parent.get()) {
                    item.model->local = item.parent->world.Invert() * (target * *item.sceneLocal);
                    Refresh(item.model.get(), item.parent.get());
                }
            }
            appliedSlot = slot;
            appliedScale = scale;
        });
    }

    void Clear(RE::Actor* actor)
    {
        if (!Eligible(actor))
            return;
        const auto token = BeginRequest(std::nullopt);
        SKSE::GetTaskInterface()->AddTask([token]() {
            if (!Snapshot(token).first) return;
            RemoveModels();
            currentEvent.clear();
        });
    }

    void Reset()
    {
        if (!REL::Module::IsVR())
            return;
        BeginRequest(std::nullopt);
        RemoveModels();
        currentEvent.clear();
    }
}
