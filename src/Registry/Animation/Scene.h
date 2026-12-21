#pragma once

#include <stack>
#include <unordered_set>

#include "Registry/Define/Furniture.h"
#include "Stage.h"

namespace Registry::Animation
{
    namespace Legacy
    {
        struct Scene;
    }

    struct Scene
    {
        Scene(std::ifstream& a_stream, uint8_t a_version);
        Scene(const Legacy::Scene& a_legacyScene, std::string_view a_hash, std::vector<std::shared_ptr<Stage>>& a_ownedStages);
        ~Scene() = default;

        _NODISCARD const RE::BSFixedString& GetId() const { return id; }
        _NODISCARD const std::string& GetName() const { return name; }

        _NODISCARD bool IsEnabled() const { return isEnabled; }
        _NODISCARD bool IsPrivate() const { return isPrivate; }
        _NODISCARD bool HasCreatures() const;
        _NODISCARD bool RequiresFurniture() const { return furnitureTypes != FurnitureType::None; }

        _NODISCARD auto&& GetTags(this auto&& self) { return self.tags; }
        _NODISCARD bool IsCompatibleTags(const TagData& a_tags) const;
        _NODISCARD bool IsCompatibleTags(const TagDetails& a_details) const;
        _NODISCARD bool IsCompatibleFurniture(FurnitureType a_furniture) const;
        _NODISCARD bool IsCompatibleFurniture(const FurnitureDetails* a_details) const;
        _NODISCARD bool IsCompatibleFurniture(const RE::TESObjectREFR* a_reference) const;

        _NODISCARD uint32_t GetNumPositions() const { return static_cast<uint32_t>(positions.size()); }
        _NODISCARD uint32_t GetNumSubmissives() const;
        _NODISCARD auto&& GetPositions(this auto&& self) { return self.positions; }
        _NODISCARD const PositionMetaData& GetNthPosition(size_t n) const;
        void SetEnabled(bool a_enabled) { isEnabled = a_enabled; }

        _NODISCARD auto&& GetFurnitureOffset(this auto&& self) { return self.furnitureOffset; }
        _NODISCARD REX::EnumSet<FurnitureType::Value> GetFurnitureTypes() const;
        _NODISCARD std::vector<std::vector<RE::Actor*>> FindAssignments(const std::vector<ActorFragment>& a_fragments) const;

        _NODISCARD size_t GetNumStages() const;
        _NODISCARD std::vector<const Stage*> GetAllStages() const;

        template <typename Self>
        _NODISCARD auto* GetStageById(this Self&& self, const RE::BSFixedString& a_key)
        {
            using Ptr = std::conditional_t<std::is_const_v<std::remove_reference_t<Self>>, const Stage*, Stage*>;
            if (a_key.empty()) {
                return static_cast<Ptr>(self.start.lock().get());
            }
            Ptr ret = nullptr;
            self.ForEachStage([&](Ptr a_stage) {
                if (a_key == a_stage->GetId()) {
                    ret = a_stage;
                    return true;
                }
                return false;
            });
            return ret;
        }

        _NODISCARD std::vector<const Stage*> GetEndingStages() const;
        _NODISCARD std::vector<const Stage*> GetClimaxStages() const;
        _NODISCARD std::vector<const Stage*> GetFixedLengthStages() const;

        template <typename Self, typename Fn>
        void ForEachStage(this Self&& self, Fn&& a_visitor)
        {
            self.ForEachStage(self.start.lock().get(), std::forward<Fn>(a_visitor));
        }

        template <typename Self, typename StagePtr, typename Fn>
        void ForEachStage(this Self&&, StagePtr a_start, Fn&& a_visitor)
        {
            using Ptr = std::conditional_t<std::is_const_v<std::remove_reference_t<Self>>, const Stage*, Stage*>;
            Ptr startPtr = a_start;
            if (!startPtr) {
                return;
            }

            std::stack<Ptr> stack{};
            std::unordered_set<const Stage*> visited{};
            stack.push(startPtr);

            while (!stack.empty()) {
                auto* stage = stack.top();
                stack.pop();

                if (!visited.insert(stage).second) {
                    continue;
                }

                if (a_visitor(stage)) {
                    return;
                }

                for (auto* edge : stage->GetOutgoingEdges()) {
                    stack.push(edge);
                }
            }
        }

        void Save(YAML::Node& a_node) const;
        void Load(const YAML::Node& a_node);

      public:
        _NODISCARD bool Legacy_IsCompatibleSexCount(int32_t a_males, int32_t a_females) const;
        _NODISCARD bool Legacy_IsCompatibleSexCountCrt(int32_t a_males, int32_t a_females) const;

      private:
        RE::BSFixedString id{};
        std::string name{ "???" };

        std::weak_ptr<Stage> start{};
        std::vector<PositionMetaData> positions{};

        TagData tags{};
        bool isEnabled{ true };
        bool isPrivate{ false };

      private:
        bool allowBed{ false };
        Transform furnitureOffset{};
        REX::EnumSet<FurnitureType::Value> furnitureTypes{ FurnitureType::None };
    };
}
