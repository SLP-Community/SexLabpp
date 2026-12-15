#include "Stage.h"

#include <unordered_set>

#include "Registry/Animation/Legacy/Animation.h"
#include "Registry/Util/Decode.h"

namespace Registry::Animation
{
    Stage::Stage(std::ifstream& a_stream, std::string_view a_eventHash, uint8_t a_version) :
      id(std::string(Decode::ID_SIZE, '\0')),
      eventHash(a_eventHash)
    {
        a_stream.read(id.data(), Decode::ID_SIZE);

        const auto positionCount = Decode::Read<uint64_t>(a_stream);
        positions.reserve(positionCount);
        for (uint64_t i = 0; i < positionCount; i++) {
            positions.emplace_back(a_stream, a_version);
        }

        Decode::Read(a_stream, fixedDuration);
        Decode::Read(a_stream, navigationText);
        tags = TagData{ a_stream };
    }

    Stage::Stage(const Legacy::Stage& a_legacyStage, std::string_view a_eventHash) :
      id(a_legacyStage.id),
      eventHash(a_eventHash),
      tags(a_legacyStage.tags),
      fixedDuration(a_legacyStage.fixedlength),
      navigationText(a_legacyStage.navtext)
    {
        positions.reserve(a_legacyStage.positions.size());
        for (auto&& legacyPosition : a_legacyStage.positions) {
            positions.emplace_back(legacyPosition);
        }
    }

    void Stage::Save(YAML::Node& a_node) const
    {
        if (!tags.GetAnnotations().empty()) {
            auto annotationsNode = a_node["annotations"];
            tags.Save(annotationsNode);
        }
        for (size_t i = 0; i < positions.size(); i++) {
            auto node = a_node[i];
            positions[i].Save(node);
        }
    }

    void Stage::Load(const YAML::Node& a_node)
    {
        if (auto annotations = a_node["annotations"]; annotations.IsDefined()) {
            tags.Load(annotations);
        }
        for (size_t i = 0; i < positions.size(); i++) {
            if (auto node = a_node[i]; node.IsDefined()) {
                positions[i].Load(node);
            }
        }
    }

    RE::BSFixedString Stage::GetAnimationEvent(size_t n) const
    {
        assert(n < positions.size());
        return std::format("{}{}", eventHash, positions[n].GetEvent().data());
    }

    std::vector<Stage*> Stage::GetOutgoingEdges()
    {
        std::vector<Stage*> ret{};
        ret.reserve(outgoingEdges.size());
        for (const auto& edge : outgoingEdges) {
            if (const auto stage = edge.lock()) {
                ret.push_back(stage.get());
            }
        }
        return ret;
    }

    std::vector<const Stage*> Stage::GetOutgoingEdges() const
    {
        std::vector<const Stage*> ret{};
        ret.reserve(outgoingEdges.size());
        for (const auto& edge : outgoingEdges) {
            if (const auto stage = edge.lock()) {
                ret.push_back(stage.get());
            }
        }
        return ret;
    }

    bool Stage::HasOutgoingEdges() const
    {
        return std::ranges::any_of(outgoingEdges, [](const auto& edge) { return !edge.expired(); });
    }

    size_t Stage::GetNumOutgoingEdges() const
    {
        return static_cast<size_t>(std::ranges::count_if(outgoingEdges, [](const auto& edge) { return !edge.expired(); }));
    }


    std::vector<RE::BSFixedString> Stage::GetAnimationEvents() const
    {
        std::vector<RE::BSFixedString> events;
        events.reserve(positions.size());
        for (size_t i = 0; i < positions.size(); i++) {
            events.emplace_back(GetAnimationEvent(i));
        }
        return events;
    }

    std::vector<const Stage*> Stage::GetLongestPath() const
    {
        std::unordered_set<const Stage*> inPath{};
        const auto visit = [&](this auto&& self, const Stage* stage) -> std::vector<const Stage*> {
            if (!inPath.insert(stage).second) {
                return {};
            }

            std::vector<const Stage*> longestPath{ stage };
            for (const auto* next : stage->GetOutgoingEdges()) {
                const auto path = self(next);
                if (path.size() + 1 > longestPath.size()) {
                    longestPath.clear();
                    longestPath.reserve(path.size() + 1);
                    longestPath.push_back(stage);
                    longestPath.append_range(path);
                }
            }
            inPath.erase(stage);
            return longestPath;
        };
        return visit(this);
    }

    std::vector<const Stage*> Stage::GetShortestPath() const
    {
        std::queue<const Stage*> queue{};
        std::unordered_set<const Stage*> visited{};
        std::unordered_map<const Stage*, const Stage*> parent{};

        const auto reconstructPath = [&](const Stage* end) {
            std::vector<const Stage*> path{};
            for (const Stage* current = end; current != nullptr;) {
                path.push_back(current);
                if (current == this) {
                    break;
                }
                current = parent[current];
            }
            std::ranges::reverse(path);
            return path;
        };

        queue.push(this);
        visited.insert(this);

        while (!queue.empty()) {
            const auto* stage = queue.front();
            queue.pop();

            const auto edges = stage->GetOutgoingEdges();
            if (edges.empty()) {
                return reconstructPath(stage);
            }

            for (const auto* edge : edges) {
                if (visited.insert(edge).second) {
                    parent[edge] = stage;
                    queue.push(edge);
                }
            }
        }
        return { this };
    }
}