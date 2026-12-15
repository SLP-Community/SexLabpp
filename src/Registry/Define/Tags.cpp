#include "Tags.h"

#include "Registry/Util/Decode.h"
#include "Util/StringUtil.h"

namespace Registry
{
#define MAPENTRY(value) \
    {                   \
        #value, value   \
    }

    using enum Tag;
    static inline const std::map<RE::BSFixedString, Tag, FixedStringCompare> TagTable = {
        MAPENTRY(SixtyNine),
        MAPENTRY(Anal),
        MAPENTRY(Asphyxiation),
        MAPENTRY(Blowjob),
        MAPENTRY(Boobjob),
        MAPENTRY(BreastSucking),
        MAPENTRY(Buttjob),
        MAPENTRY(Cowgirl),
        MAPENTRY(Cunnilingus),
        MAPENTRY(Deepthroat),
        MAPENTRY(Doggy),
        MAPENTRY(Dominant),
        MAPENTRY(DoublePenetration),
        MAPENTRY(FaceSitting),
        MAPENTRY(Facial),
        MAPENTRY(Feet),
        MAPENTRY(Fingering),
        MAPENTRY(Fisting),
        MAPENTRY(Footjob),
        MAPENTRY(Forced),
        MAPENTRY(Grinding),
        MAPENTRY(Handjob),
        MAPENTRY(Humiliation),
        MAPENTRY(LeadIn),
        MAPENTRY(LotusPosition),
        MAPENTRY(Masturbation),
        MAPENTRY(Missionary),
        MAPENTRY(Oral),
        MAPENTRY(Penetration),
        MAPENTRY(ProneBone),
        MAPENTRY(ReverseCowgirl),
        MAPENTRY(ReverseSpitroast),
        MAPENTRY(Rimming),
        MAPENTRY(Spanking),
        MAPENTRY(Spitroast),
        MAPENTRY(Teasing),
        MAPENTRY(Toys),
        MAPENTRY(Tribadism),
        MAPENTRY(TriplePenetration),
        MAPENTRY(Vaginal),

        MAPENTRY(Holding),
        MAPENTRY(Spooning),
        MAPENTRY(Hugging),
        MAPENTRY(Kissing),
        MAPENTRY(Sitting),
        MAPENTRY(Kneeling),
        MAPENTRY(Standing),
        MAPENTRY(Loving),
        MAPENTRY(Lying),
        MAPENTRY(Behind),
        MAPENTRY(Facing),
        MAPENTRY(Magic),

        MAPENTRY(Ryona),
        MAPENTRY(Gore),
        MAPENTRY(Oviposition)
    };

#undef MAPENTRY

    TagData::TagData(std::ifstream& a_stream)
    {
        uint64_t tag_count;
        Decode::Read(a_stream, tag_count);
        for (size_t j = 0; j < tag_count; j++) {
            RE::BSFixedString tag;
            Decode::Read(a_stream, tag);
            AddTag(tag);
        }
    }

    void TagData::AddTag(Tag a_tag)
    {
        _basetags.set(a_tag);
    }

    void TagData::AddTag(const TagData& a_tag)
    {
        _basetags.set(a_tag._basetags.get());
        _extratags.reserve(_extratags.size() + a_tag._extratags.size());
        _annotations.reserve(_annotations.size() + a_tag._annotations.size());
        for (auto&& tag : a_tag._extratags) {
            AddExtraTag(tag);
        }
        for (auto&& tag : a_tag._annotations) {
            AddAnnotation(tag);
        }
    }

    void TagData::AddTag(RE::BSFixedString a_tag)
    {
        const auto where = TagTable.find(a_tag);
        if (where != TagTable.end()) {
            _basetags.set(where->second);
        } else {
            AddExtraTag(a_tag);
        }
    }

    void TagData::RemoveTag(Tag a_tag)
    {
        _basetags.reset(a_tag);
    }

    void TagData::RemoveTag(const TagData& a_tag)
    {
        _basetags.reset(a_tag._basetags.get());
        for (auto&& tag : a_tag._extratags) {
            RemoveExtraTag(tag);
        }
    }

    void TagData::RemoveTag(const RE::BSFixedString& a_tag)
    {
        const auto where = TagTable.find(a_tag);
        if (where != TagTable.end()) {
            _basetags.reset(where->second);
        } else {
            RemoveExtraTag(a_tag);
        }
    }

    void TagData::IntersectTags(const TagData& a_tags)
    {
        const auto otherBase = a_tags.GetEffectiveBaseTags();
        _basetags &= otherBase;
        _annoBasetags &= otherBase;
        std::erase_if(_extratags, [&](const auto& tag) { return !a_tags.HasTag(tag); });
        std::erase_if(_annotations, [&](const auto& tag) { return !a_tags.HasTag(tag); });
    }

    bool TagData::RemoveAnnotation(const RE::BSFixedString& a_tag)
    {
        const auto where = std::ranges::find(_annotations, a_tag);
        if (where == _annotations.end()) {
            return false;
        }
        if (const auto tagIt = TagTable.find(a_tag); tagIt != TagTable.end()) {
            _annoBasetags.reset(tagIt->second);
        }
        _annotations.erase(where);
        return true;
    }

    void TagData::ClearAnnotations()
    {
        _annotations.clear();
        _annoBasetags.reset();
    }

    bool TagData::HasTag(Tag a_tag) const
    {
        return GetEffectiveBaseTags().all(a_tag);
    }

    bool TagData::HasTag(const RE::BSFixedString& a_tag) const
    {
        const auto where = TagTable.find(a_tag);
        if (where != TagTable.end()) {
            return HasTag(where->second);
        }
        return HasExtraTag(a_tag) || HasAnnotation(a_tag);
    }

    bool TagData::HasTags(const TagData& a_tag, bool a_all) const
    {
        const auto myBase = GetEffectiveBaseTags();
        const auto otherBase = a_tag.GetEffectiveBaseTags();
        if (a_all) {
            return myBase.all(otherBase.get()) &&
                   std::ranges::all_of(a_tag._extratags, [&](const auto& tag) { return HasTag(tag); }) &&
                   std::ranges::all_of(a_tag._annotations, [&](const auto& tag) { return HasTag(tag); });
        } else {
            return a_tag.IsEmpty() ||
                   myBase.any(otherBase.get()) ||
                   std::ranges::any_of(a_tag._extratags, [&](const auto& tag) { return HasTag(tag); }) ||
                   std::ranges::any_of(a_tag._annotations, [&](const auto& tag) { return HasTag(tag); });
        }
    }

    uint32_t TagData::CountTags(const TagData& a_tag) const
    {
        const auto baseMatches = std::popcount((GetEffectiveBaseTags() & a_tag.GetEffectiveBaseTags()).underlying());
        const auto extraMatches = std::ranges::count_if(_extratags, [&](const auto& tag) { return a_tag.HasTag(tag); });
        const auto annoMatches = std::ranges::count_if(_annotations, [&](const auto& tag) {
            return !TagTable.contains(tag) && a_tag.HasTag(tag);
        });
        return static_cast<uint32_t>(baseMatches + extraMatches + annoMatches);
    }

    bool TagData::IsEmpty() const
    {
        return _basetags.underlying() == 0 && _annoBasetags.underlying() == 0 && _extratags.empty() && _annotations.empty();
    }

    bool TagData::HasAnnotation(const RE::BSFixedString& a_tag) const
    {
        return std::ranges::contains(_annotations, a_tag);
    }

    bool TagData::AddAnnotation(RE::BSFixedString a_tag)
    {
        if (a_tag.empty() || HasTag(a_tag)) {
            return false;
        }
        if (const auto where = TagTable.find(a_tag); where != TagTable.end()) {
            _annoBasetags.set(where->second);
        }
        _annotations.push_back(std::move(a_tag));
        return true;
    }

    std::vector<RE::BSFixedString> TagData::AsVector() const
    {
        std::vector<RE::BSFixedString> ret{ _extratags.begin(), _extratags.end() };
        ret.reserve(ret.size() + static_cast<size_t>(std::popcount(_basetags.underlying())) + _annotations.size());
        for (auto&& [tag_str, tag] : TagTable) {
            if (_basetags.all(tag)) {
                ret.push_back(tag_str);
            }
        }
        ret.append_range(_annotations);
        return ret;
    }

    void TagData::AddExtraTag(const RE::BSFixedString& a_tag)
    {
        if (HasExtraTag(a_tag)) {
            return;
        }
        _extratags.push_back(a_tag);
    }

    void TagData::RemoveExtraTag(const RE::BSFixedString& a_tag)
    {
        std::erase(_extratags, a_tag);
    }

    bool TagData::HasExtraTag(const RE::BSFixedString& a_tag) const
    {
        return std::ranges::contains(_extratags, a_tag);
    }

    TagDetails::TagDetails(const std::string_view a_tags) :
      TagDetails(Util::StringSplit(a_tags, ",")) {}

    TagDetails::TagDetails(const std::vector<std::string_view> a_tags)
    {
        for (auto&& tag : a_tags) {
            if (tag.empty())
                continue;

            switch (tag[0]) {
            case '!':  // Scene Meta for Papyrus, ignore
                continue;
            case '~':
                _tags[TagType::Optional].AddTag(std::string(tag.substr(1)));
                break;
            case '-':
                _tags[TagType::Disallow].AddTag(std::string(tag.substr(1)));
                break;
            default:
                _tags[TagType::Required].AddTag(std::string(tag));
                break;
            }
        }
    }

    TagDetails::TagDetails(const std::array<TagData, TagType::Total> a_tags)
    {
        for (size_t i = 0; i < TagType::Total; i++)
            _tags[i] = a_tags[i];
    }

    bool TagDetails::MatchTags(const TagData& a_data) const
    {
        if (!_tags[TagType::Disallow].IsEmpty() && a_data.HasTags(_tags[TagType::Disallow], false))
            return false;
        if (!_tags[TagType::Optional].IsEmpty() && !a_data.HasTags(_tags[TagType::Optional], false))
            return false;
        return _tags[TagType::Required].IsEmpty() || a_data.HasTags(_tags[TagType::Required], true);
    }

    void TagData::Save(YAML::Node& a_node) const
    {
        for (auto&& anno : _annotations) {
            a_node.push_back(anno.c_str());
        }
    }

    void TagData::Load(const YAML::Node& a_node)
    {
        ClearAnnotations();
        for (auto&& anno : a_node) {
            AddAnnotation(anno.as<std::string>());
        }
    }
}