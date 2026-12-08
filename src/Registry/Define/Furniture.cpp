#include "Furniture.h"

#include <numbers>

#include "Registry/Util/RayCast.h"
#include "Util/StringUtil.h"

namespace Registry
{

#define MAPENTRY(value)                     \
    {                                       \
        #value, FurnitureType::Value::value \
    }

    static inline const std::map<RE::BSFixedString, FurnitureType::Value, FixedStringCompare> FurniTable = {
        MAPENTRY(BedRoll),
        MAPENTRY(BedSingle),
        MAPENTRY(BedDouble),
        MAPENTRY(Wall),
        MAPENTRY(Railing),
        MAPENTRY(CraftCookingPot),
        MAPENTRY(CraftAlchemy),
        MAPENTRY(CraftEnchanting),
        MAPENTRY(CraftSmithing),
        MAPENTRY(CraftAnvil),
        MAPENTRY(CraftWorkbench),
        MAPENTRY(CraftGrindstone),
        MAPENTRY(Table),
        MAPENTRY(TableCounter),
        MAPENTRY(Chair),
        MAPENTRY(ChairCommon),
        MAPENTRY(ChairWood),
        MAPENTRY(ChairBar),
        MAPENTRY(ChairNoble),
        MAPENTRY(ChairMisc),
        MAPENTRY(Bench),
        MAPENTRY(BenchNoble),
        MAPENTRY(BenchMisc),
        MAPENTRY(Throne),
        MAPENTRY(ThroneRiften),
        MAPENTRY(ThroneNordic),
        MAPENTRY(XCross),
        MAPENTRY(Pillory),
    };

#undef MAPENTRY

    FurnitureType::FurnitureType(const RE::BSFixedString& a_value)
    {
        const auto where = FurniTable.find(a_value);
        if (where != FurniTable.end()) {
            value = where->second;
        } else {
            logger::error("Unrecognized Furniture: {}", a_value.c_str());
            value = Value::None;
        }
    }

    RE::BSFixedString FurnitureType::ToString() const
    {
        for (const auto& [key, type] : FurniTable) {
            if (type == this->value) {
                return key;
            }
        }
        return "";
    }

    FurnitureType FurnitureType::GetBedType(const RE::TESObjectREFR* a_reference)
    {
        if (!a_reference) {
            return FurnitureType::None;
        }
        const auto base = a_reference->GetBaseObject();
        const auto furn = base ? base->As<RE::TESFurniture>() : nullptr;
        if (furn && ((furn->GetFormFlags() & RE::TESFurniture::RecordFlags::kIsMarker) != 0 ||
                        furn->furnFlags.any(RE::TESFurniture::ActiveMarker::kDisablesActivation))) {
            return FurnitureType::None;
        }
        if (a_reference->HasKeyword(GameForms::FurnitureBedRoll)) {
            return FurnitureType::BedRoll;
        }
        if (!furn || !furn->furnFlags.any(RE::TESFurniture::ActiveMarker::kCanSleep)) {
            return FurnitureType::None;
        }
        const auto modelStr = furn->GetModel();
        const auto model = modelStr ? Util::CastLower(std::string{ modelStr }) : std::string{};
        if (model.find("coffin") != std::string::npos || model.find("sarcophagus") != std::string::npos) {
            return FurnitureType::None;
        }
        const auto root = a_reference->Get3D();
        const auto extra = root ? root->GetExtraData("FRN") : nullptr;
        const auto node = extra ? netimmerse_cast<RE::BSFurnitureMarkerNode*>(extra) : nullptr;
        if (!node) {
            return FurnitureType::None;
        }

        size_t sleepmarkers = 0;
        for (auto&& marker : node->markers) {
            if (marker.animationType.all(RE::BSFurnitureMarker::AnimationType::kSleep)) {
                sleepmarkers += 1;
            }
        }
        switch (sleepmarkers) {
        case 0:
            return FurnitureType::None;
        case 1:
            return model.find("bedroll") != std::string::npos ? FurnitureType::BedRoll : FurnitureType::BedSingle;
        default:
            return FurnitureType::BedDouble;
        }
    }

    bool FurnitureType::IsBedType(const RE::TESObjectREFR* a_reference)
    {
        return GetBedType(a_reference).IsBed();
    }

    FurnitureDetails::FurnitureDetails(const YAML::Node& a_node)
    {
        const auto parse_node = [&](const YAML::Node& it) {
            const auto typenode = it["Type"];
            if (!typenode.IsDefined()) {
                logger::error("Missing 'Type' for node {}", a_node.Mark());
                return;
            }
            const auto typestr = typenode.as<std::string>();
            const FurnitureType furniture{ typestr };
            if (furniture.IsNone()) {
                logger::error("Unrecognized Furniture: '{}' {}", typestr, typenode.Mark());
                return;
            }
            const auto offsetnode = it["Offset"];
            if (!offsetnode.IsDefined() || !offsetnode.IsSequence()) {
                logger::error("Missing 'Offset' node for type '{}' {}", typestr, typenode.Mark());
                return;
            }
            const auto dataSize = data.size();
            const auto push = [&](const YAML::Node& node) {
                const auto vec = node.as<std::vector<float>>();
                if (vec.size() != 4) {
                    logger::error("Invalid offset size. Expected 4 but got {} {}", vec.size(), node.Mark());
                    return;
                }
                Coordinate coords{ vec };
                coords.rotation = glm::radians(coords.rotation);
                data.emplace_back(furniture, coords);
            };
            if (offsetnode[0].IsSequence()) {
                for (auto&& offset : offsetnode) {
                    push(offset);
                }
            } else {
                push(offsetnode);
            }
            if (dataSize == data.size()) {
                logger::error("Type '{}' is defined but has no valid offsets {}", typestr, typenode.Mark());
            }
        };
        if (a_node.IsSequence()) {
            for (auto&& it : a_node) {
                parse_node(it);
            }
        } else {
            parse_node(a_node);
        }
    }

    namespace
    {
        std::vector<FurnitureOffset> SelectClosestPerType(
            const std::vector<FurnitureOffset>& a_offsets,
            const Coordinate& a_refCoord,
            const Coordinate& a_center)
        {
            std::map<FurnitureType, std::vector<Coordinate>> byType{};
            for (const auto& [type, coordinates] : a_offsets) {
                byType[type].push_back(coordinates);
            }
            std::vector<FurnitureOffset> ret{};
            ret.reserve(byType.size());
            for (const auto& [type, coordinates] : byType) {
                const auto min = std::ranges::min_element(coordinates, [&](const Coordinate& a, const Coordinate& b) {
                    return a.ApplyReturn(a_refCoord).GetDistance(a_center) < b.ApplyReturn(a_refCoord).GetDistance(a_center);
                });
                if (min != coordinates.end()) {
                    ret.emplace_back(type, *min);
                }
            }
            return ret;
        }
    }

    std::vector<FurnitureOffset> FurnitureDetails::GetCoordinatesInBound(
        RE::TESObjectREFR* a_ref,
        REX::EnumSet<FurnitureType::Value> a_filter,
        std::span<const RE::TESObjectREFR* const> a_ignoredRefs) const
    {
        if (!a_ref) {
            return {};
        }
        constexpr float fullRotation = 2.0f * std::numbers::pi_v<float>;
        const float maxTilt = glm::radians(Settings::fFurnitureTiltTolerance);
        const float tiltX = std::abs(std::remainder(a_ref->GetAngleX(), fullRotation));
        const float tiltY = std::abs(std::remainder(a_ref->GetAngleY(), fullRotation));
        if (tiltX > maxTilt || tiltY > maxTilt) {
            logger::warn("GetCoordinatesInBound: Reference {:X} is tilted too much. X: {:.1f}deg, Y: {:.1f}deg",
                a_ref->GetFormID(), glm::degrees(tiltX), glm::degrees(tiltY));
            return {};
        }
        if (!a_ref->Get3D()) {
            logger::warn("GetCoordinatesInBound: No 3D object found for reference {:X}", a_ref->GetFormID());
            return {};
        }

        const Coordinate referenceCoordinates{ a_ref };
        auto* cell = a_ref->GetParentCell();
        std::vector<const RE::TESObjectREFR*> refFilter;
        refFilter.reserve(1 + a_ignoredRefs.size());
        refFilter.push_back(a_ref);
        for (const auto* ignored : a_ignoredRefs) {
            if (ignored && ignored != a_ref) {
                refFilter.push_back(ignored);
            }
        }

        const auto castRay = [&](glm::vec4 start, const glm::vec4& end) {
            constexpr int maxSteps = 8;
            std::vector<const RE::NiAVObject*> hitObjects;
            for (int step = 0; step < maxSteps; ++step) {
                auto res = Raycast::hkpCastRay(start, end, hitObjects, refFilter, cell);
                if (!res.hit) {
                    return true;
                }
                const auto hitRef = res.hitObject ? res.hitObject->GetUserData() : nullptr;
                const auto base = hitRef ? hitRef->GetBaseObject() : nullptr;
                if (!base || base->Is(RE::FormType::Static, RE::FormType::MovableStatic, RE::FormType::Furniture, RE::FormType::Door)) {
                    return false;
                }
                hitObjects.push_back(res.hitObject);
                start = res.hitPos;
            }
            return false;
        };

        std::vector<FurnitureOffset> ret{};
        const float floorSkip = std::max(Settings::fFurnitureSquareFloorSkip, 4.0f);
        for (const auto& it : data) {
            const auto& [type, offset] = it;
            if (!a_filter.any(type.value)) {
                continue;
            }

            float radius = std::min(Settings::fFurnitureSquare, 16.0f);
            float height = std::min(Settings::fFurnitureSquareHeight, 108.0f);
            if (type.IsBed()) {
                radius = std::min(Settings::fFurnitureSquare, 20.0f);
                height = std::min(Settings::fFurnitureSquareHeight, 84.0f);
            } else if (type.Is(FurnitureType::Wall) || type.Is(FurnitureType::Railing)) {
                radius = std::min(Settings::fFurnitureSquare, 12.0f);
            }

            if (height <= floorSkip) {
                ret.push_back(it);
                continue;
            }

            const auto offsetLocation = offset.ApplyReturn(referenceCoordinates);
            const auto basePos = offsetLocation.AsVec4(0.0f);
            const glm::vec4 lowOffset{ 0.0f, 0.0f, floorSkip, 0.0f };
            const glm::vec4 highOffset{ 0.0f, 0.0f, height, 0.0f };

            if (!castRay(basePos + lowOffset, basePos + highOffset)) {
                continue;
            }
            if (radius > 0.0f) {
                const float cosAngle = std::cos(-offsetLocation.rotation);
                const float sinAngle = std::sin(-offsetLocation.rotation);
                const glm::vec4 right{ cosAngle * radius, sinAngle * radius, 0.0f, 0.0f };
                const glm::vec4 forward{ -sinAngle * radius, cosAngle * radius, 0.0f, 0.0f };
                const glm::vec4 midOffset{ 0.0f, 0.0f, (floorSkip + height) * 0.5f, 0.0f };

                const std::array<std::pair<glm::vec4, glm::vec4>, 6> rays{ {
                    { basePos + right + lowOffset, basePos + right + highOffset },
                    { basePos - right + lowOffset, basePos - right + highOffset },
                    { basePos + forward + lowOffset, basePos + forward + highOffset },
                    { basePos - forward + lowOffset, basePos - forward + highOffset },
                    { basePos - right + midOffset, basePos + right + midOffset },
                    { basePos - forward + midOffset, basePos + forward + midOffset },
                } };

                if (!std::ranges::all_of(rays, [&](const auto& ray) { return castRay(ray.first, ray.second); })) {
                    continue;
                }
            }
            ret.push_back(it);
        }
        return ret;
    }

    std::vector<FurnitureOffset> FurnitureDetails::GetClosestCoordinatesInBound(
        RE::TESObjectREFR* a_ref,
        REX::EnumSet<FurnitureType::Value> a_filter,
        RE::TESObjectREFR* a_center,
        std::span<const RE::TESObjectREFR* const> a_ignoredRefs) const
    {
        if (!a_ref || !a_center) {
            return {};
        }
        const auto valids = GetCoordinatesInBound(a_ref, a_filter, a_ignoredRefs);
        return SelectClosestPerType(valids, Coordinate(a_ref), Coordinate(a_center));
    }

    std::vector<FurnitureOffset> FurnitureDetails::GetClosestCoordinates(
        RE::TESObjectREFR* a_ref,
        REX::EnumSet<FurnitureType::Value> a_filter,
        RE::TESObjectREFR* a_center) const
    {
        if (!a_ref || !a_center) {
            return {};
        }
        std::vector<FurnitureOffset> matching{};
        for (const auto& it : data) {
            if (a_filter.any(it.type.value)) {
                matching.push_back(it);
            }
        }
        return SelectClosestPerType(matching, Coordinate(a_ref), Coordinate(a_center));
    }

}  // namespace Registry
