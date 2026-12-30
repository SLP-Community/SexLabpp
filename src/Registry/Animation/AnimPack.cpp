#include "AnimPack.h"

#include "Registry/Animation/Legacy/Animation.h"
#include "Registry/Util/Decode.h"

namespace Registry::Animation
{
    std::vector<const Stage*> AnimPack::GetStages() const
    {
        return stages | std::views::transform([](const auto& stage) -> const Stage* { return stage.get(); }) | std::ranges::to<std::vector>();
    }

    AnimPack::AnimPack(const fs::path& a_file)
    {
        std::ifstream stream(a_file, std::ios::binary);
        stream.unsetf(std::ios::skipws);
        stream.exceptions(std::fstream::eofbit | std::fstream::badbit | std::fstream::failbit);

        uint8_t version;
        stream.read(reinterpret_cast<char*>(&version), 1);
        if (version < kMinVersion || version > kCurrentVersion) {
            throw std::runtime_error(std::format("Invalid version: {}", version));
        } else if (version <= kFinalLegacyVersion) {
            Legacy::AnimPackage legacyPack{ stream, version };
            name = legacyPack.name;
            author = legacyPack.author;
            hash = legacyPack.hash;

            scenes.reserve(legacyPack.scenes.size());
            for (const auto& legacyScene : legacyPack.scenes) {
                scenes.push_back(std::make_unique<Scene>(*legacyScene, hash, stages));
            }
        } else {
            Decode::Read(stream, name);
            Decode::Read(stream, author);
            hash.resize(Decode::HASH_SIZE);
            stream.read(hash.data(), Decode::HASH_SIZE);

            const auto stageCount = Decode::Read<uint64_t>(stream);
            stages.reserve(stageCount);
            for (uint64_t i = 0; i < stageCount; i++) {
                stages.push_back(std::make_shared<Stage>(stream, hash, version));
            }

            const auto sceneCount = Decode::Read<uint64_t>(stream);
            scenes.reserve(sceneCount);
            for (uint64_t i = 0; i < sceneCount; i++) {
                scenes.push_back(std::make_unique<Scene>(stream, version));
            }
        }
    }
}
