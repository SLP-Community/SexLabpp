#include "VRFaceVisibility.h"
#include "Collision/CollisionHandler.h"
#include <chrono>

namespace Thread::VRFaceVisibility
{
    namespace
    {
        using Object = RE::NiAVObject;
        using Ptr = RE::NiPointer<Object>;
        using Part = RE::BGSHeadPart;
        using Feature = RE::BSShaderMaterial::Feature;
        using Clock = std::chrono::steady_clock;

        Ptr root;
        Clock::time_point nextScan{};
        std::vector<Ptr> hidden;

        std::string_view Name(const RE::BSFixedString& text)
        {
            return text.c_str() ? text.c_str() : "";
        }

        enum class Kind { Skin, Hair, Other };

        // Custom FaceGen shapes may share shaders or carry a numeric NIF suffix.
        Kind Classify(std::string_view name, Feature shader, bool face, bool hair)
        {
            if (shader == Feature::kEye) return Kind::Other;
            if (face) return Kind::Skin;
            if (hair) return Kind::Hair;

            const auto index = name.rfind(':');
            if (index != name.npos && index + 1 < name.size() && name.find_first_not_of("0123456789", index + 1) == name.npos)
                name = name.substr(0, index);
            const auto token = name.substr(name.find_last_of("_ ") + 1);
            auto matches = [](std::string_view value, std::string_view key) {
                return value.size() == key.size() && _strnicmp(value.data(), key.data(), key.size()) == 0;
            };
            for (auto key : { "eye", "eyes", "iris", "sclera", "brows", "eyebrows", "lashes", "eyelashes", "mouth", "teeth", "tongue", "tearline" })
                if (matches(token, key)) return Kind::Other;
            const auto stem = token.substr(0, token.find_last_not_of("0123456789") + 1);
            if (matches(stem, "hair") || matches(stem, "hairline") || shader == Feature::kHairTint)
                return Kind::Hair;
            if (matches(token, "head") || matches(token, "femalehead") || matches(token, "malehead") ||
                shader == Feature::kFaceGen || shader == Feature::kFaceGenRGBTint)
                return Kind::Skin;
            return Kind::Other;
        }

        struct Scan
        {
            std::string_view face;
            bool skinFound{};
            std::vector<Part*> hair;
            std::vector<Object*> targets;

            void AddHair(Part* part)
            {
                if (!part || std::ranges::contains(hair, part)) return;
                hair.push_back(part);
                for (auto* extra : part->extraParts)
                    AddHair(extra);
            }

            void Visit(Object* obj)
            {
                if (!obj) return;
                if (auto* node = obj->AsNode()) {
                    for (auto& child : node->GetChildren()) Visit(child.get());
                    return;
                }
                auto* shape = obj->AsGeometry();
                if (!shape) return;
                const auto name = Name(obj->name);
                const auto& prop = shape->GetGeometryRuntimeData().shaderProperty;
                auto* material = prop ? prop->GetBaseMaterial() : nullptr;
                const auto shader = material ? material->GetFeature() : Feature::kDefault;
                const bool isHair = !name.empty() && std::ranges::any_of(hair, [&](Part* p) { return Name(p->formEditorID) == name; });
                const auto kind = Classify(name, shader, !face.empty() && name == face, isHair);
                if (kind == Kind::Skin) skinFound = true;
                if (kind == Kind::Other) targets.push_back(obj);
            }
        };

        void Refresh(RE::PlayerCharacter* player)
        {
            static Scan scan;
            scan.hair.clear();
            scan.targets.clear();
            scan.skinFound = false;
            auto* npc = player->GetActorBase();
            auto* mesh = root->GetObjectByName("BSFaceGenNiNodeSkinned");
            if (!mesh) mesh = player->GetFaceNodeSkinned();
            if (npc && mesh && mesh != root.get()) {
                auto* face = npc->GetCurrentHeadPartByType(Part::HeadPartType::kFace);
                scan.face = face ? Name(face->formEditorID) : std::string_view{};
                scan.AddHair(npc->GetCurrentHeadPartByType(Part::HeadPartType::kHair));
                scan.Visit(mesh);
            }

            // Leave unrecognised faces alone. Only restore shapes we hid ourselves.
            if (!scan.skinFound) scan.targets.clear();
            std::erase_if(hidden, [&](const Ptr& ptr) {
                if (std::ranges::contains(scan.targets, ptr.get())) return false;
                ptr->SetAppCulled(false);
                return true;
            });
            for (auto* obj : scan.targets)
                if (!obj->GetAppCulled() && std::ranges::none_of(hidden, [obj](const Ptr& p) { return p.get() == obj; }))
                    hidden.emplace_back(obj);
        }
    }

    void Reset()
    {
        for (const auto& mesh : hidden) mesh->SetAppCulled(false);
        hidden.clear();
        root.reset();
    }

    void Update()
    {
        auto* player = RE::PlayerCharacter::GetSingleton();
        if (!player || !Settings::bHasVRIK || (Settings::iPOVModeVR != 0 && Settings::iPOVModeVR != 1) ||
            !Collision::CollisionHandler::HasActor(player->GetFormID()) || !player->Is3DLoaded())
            return Reset();
        auto* current = player->Get3D(false);
        if (!current) return Reset();
        const auto now = Clock::now();
        if (root.get() != current || now >= nextScan) {
            if (root.get() != current) {
                Reset();
                root.reset(current);
            }
            Refresh(player);
            nextScan = now + std::chrono::milliseconds(250);
        }
        for (const auto& mesh : hidden)
            if (!mesh->GetAppCulled()) mesh->SetAppCulled(true);
    }
}
