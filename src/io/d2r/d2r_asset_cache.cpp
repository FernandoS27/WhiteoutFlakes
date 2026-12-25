#include "io/d2r/d2r_asset_cache.h"

#include "io/d2r/d2r_hair_table.h"
#include "io/d2r/d2r_paths.h"

#include <whiteout/models/d2r/parser.h>

#include <cstdio>
#include <cstring>

namespace whiteout::flakes::io {

namespace d2r = ::whiteout::models::d2r;

bool LooksLikeD2r(std::span<const u8> bytes) {
    // Granny's 64-bit little-endian magic, then the type tag in the header
    // that follows it (offset 32 + 0x24), which no other game writes.
    static constexpr u8 kMagic[16] = {0xE5, 0x9B, 0x49, 0x5E, 0x6F, 0x63, 0x1F, 0x14,
                                      0x1E, 0x13, 0xEB, 0xA9, 0x90, 0xBE, 0xED, 0xC4};
    constexpr usize kTagOffset = 32 + 0x24;
    if (bytes.size() < kTagOffset + 4 || std::memcmp(bytes.data(), kMagic, sizeof(kMagic)) != 0)
        return false;
    u32 tag = 0;
    std::memcpy(&tag, bytes.data() + kTagOffset, sizeof(tag));
    return tag == 0x80000039u;
}

void D2rAssetCache::SetContentProvider(IContentProvider* provider) {
    if (provider_ == provider)
        return;
    provider_ = provider;
    Clear();
}

void D2rAssetCache::Clear() {
    models_.clear();
    skeletons_.clear();
    units_.clear();
    machines_.clear();
    animations_.clear();
    hairTables_.clear();
    monsters_.reset();
    itemTransforms_.reset();
}

std::optional<std::vector<u8>> D2rAssetCache::ReadBytes(std::string_view path) {
    if (!provider_)
        return std::nullopt;
    return provider_->ReadFile(D2rCascPath(path));
}

std::shared_ptr<const d2r::ModelFile> D2rAssetCache::ParseModel(const std::string& key,
                                                                std::span<const u8> bytes) {
    d2r::Parser parser;
    std::optional<d2r::ModelFile> parsed = parser.parseModel(bytes);
    std::shared_ptr<const d2r::ModelFile> model;
    if (parsed) {
        model = std::make_shared<const d2r::ModelFile>(std::move(*parsed));
    } else {
        std::fprintf(stderr, "[d2r] '%s' is not a readable model\n", key.c_str());
        for (const std::string& issue : parser.getIssues())
            std::fprintf(stderr, "[d2r]   %s\n", issue.c_str());
    }
    models_[key] = model;
    return model;
}

std::shared_ptr<const d2r::ModelFile> D2rAssetCache::Lookup(const std::string& key, bool logMiss) {
    if (auto it = models_.find(key); it != models_.end())
        return it->second;
    const auto bytes = ReadBytes(key);
    if (!bytes || bytes->empty()) {
        if (logMiss)
            std::fprintf(stderr, "[d2r] '%s' is not shipped\n", key.c_str());
        models_[key] = nullptr;
        return nullptr;
    }
    return ParseModel(key, *bytes);
}

std::shared_ptr<const d2r::ModelFile> D2rAssetCache::Model(std::string_view path) {
    return Lookup(D2rGamePathKey(path), true);
}

std::shared_ptr<const d2r::ModelFile> D2rAssetCache::UnitModel(std::string_view path) {
    // LOD 0 first: unit files name every part without its suffix, and the
    // bare name is never shipped for one of them.
    const std::string key = D2rGamePathKey(path);
    if (auto model = Lookup(D2rGamePathKey(d2r::lodPath(key, 0)), false))
        return model;
    if (auto model = Lookup(key, false))
        return model;
    std::fprintf(stderr, "[d2r] '%s' is not shipped\n", key.c_str());
    return nullptr;
}

std::shared_ptr<const d2r::UnitDefinition> D2rAssetCache::Unit(std::string_view path) {
    const std::string key = D2rGamePathKey(path);
    if (auto it = units_.find(key); it != units_.end())
        return it->second;
    std::shared_ptr<const d2r::UnitDefinition> unit;
    if (const auto bytes = ReadBytes(key); bytes && !bytes->empty()) {
        d2r::Parser parser;
        if (auto parsed = parser.parseUnit(*bytes))
            unit = std::make_shared<const d2r::UnitDefinition>(std::move(*parsed));
        else
            std::fprintf(stderr, "[d2r] '%s' is not a readable unit file\n", key.c_str());
    } else {
        std::fprintf(stderr, "[d2r] '%s' is not shipped\n", key.c_str());
    }
    units_[key] = unit;
    return unit;
}

std::shared_ptr<const d2r::StateMachine> D2rAssetCache::StateMachine(std::string_view path) {
    const std::string key = D2rGamePathKey(path);
    if (auto it = machines_.find(key); it != machines_.end())
        return it->second;
    std::shared_ptr<const d2r::StateMachine> machine;
    if (const auto bytes = ReadBytes(key); bytes && !bytes->empty()) {
        d2r::Parser parser;
        if (auto parsed = parser.parseStateMachine(*bytes))
            machine = std::make_shared<const d2r::StateMachine>(std::move(*parsed));
        else
            std::fprintf(stderr, "[d2r] '%s' is not a readable state machine\n", key.c_str());
    } else {
        std::fprintf(stderr, "[d2r] '%s' is not shipped\n", key.c_str());
    }
    machines_[key] = machine;
    return machine;
}

std::shared_ptr<const d2r::AnimationSet> D2rAssetCache::Animations(std::string_view path) {
    const std::string key = D2rGamePathKey(path);
    if (auto it = animations_.find(key); it != animations_.end())
        return it->second;
    std::shared_ptr<const d2r::AnimationSet> set;
    if (const auto bytes = ReadBytes(key); bytes && !bytes->empty()) {
        d2r::Parser parser;
        if (auto parsed = parser.parseAnimations(*bytes)) {
            set = std::make_shared<const d2r::AnimationSet>(std::move(*parsed));
        } else {
            std::fprintf(stderr, "[d2r] '%s' is not a readable animation set\n", key.c_str());
            for (const std::string& issue : parser.getIssues())
                std::fprintf(stderr, "[d2r]   %s\n", issue.c_str());
        }
    } else {
        // 12 drawable units name a folder that has none (D2R_MODELS_PLAN.md §3).
        std::fprintf(stderr, "[d2r] '%s' is not shipped\n", key.c_str());
    }
    animations_[key] = set;
    return set;
}

std::shared_ptr<const D2rHairTable> D2rAssetCache::HairTable(std::string_view path, f32 selfShadowing) {
    // The game keys its table by file name alone, so the first material to
    // load it picks the mips; keying on the value too keeps load order out.
    const std::string file = D2rGamePathKey(path);
    const std::string key = file + "|" + std::to_string(selfShadowing);
    if (auto it = hairTables_.find(key); it != hairTables_.end())
        return it->second;
    std::shared_ptr<const D2rHairTable> table;
    if (const auto bytes = ReadBytes(file); bytes && !bytes->empty()) {
        std::string error;
        table = BuildD2rHairTable(*bytes, selfShadowing, &error);
        if (!table)
            std::fprintf(stderr, "[d2r] '%s': %s\n", file.c_str(), error.c_str());
    } else {
        std::fprintf(stderr, "[d2r] '%s' is not shipped\n", file.c_str());
    }
    hairTables_[key] = table;
    return table;
}

const d2r::MonsterAliases* D2rAssetCache::Monsters() {
    // A miss is asked again: the provider may be another game's until a
    // Diablo II Resurrected file has been opened through it.
    if (!monsters_) {
        if (const auto bytes = ReadBytes("data/hd/character/monsters.json");
            bytes && !bytes->empty()) {
            d2r::Parser parser;
            if (auto parsed = parser.parseMonsterAliases(*bytes))
                monsters_ = std::make_shared<const d2r::MonsterAliases>(std::move(*parsed));
        }
    }
    return monsters_.get();
}

std::shared_ptr<const d2r::ItemTransforms> D2rAssetCache::ItemTransforms() {
    if (!itemTransforms_) {
        if (const auto bytes = ReadBytes("data/hd/global/palette/itemtransforms.json"); bytes && !bytes->empty()) {
            d2r::Parser parser;
            if (auto parsed = parser.parseItemTransforms(*bytes))
                itemTransforms_ = std::make_shared<const d2r::ItemTransforms>(std::move(*parsed));
        }
    }
    return itemTransforms_;
}

std::shared_ptr<const d2r::ModelFile> D2rAssetCache::AdoptModel(std::string_view path,
                                                                std::span<const u8> bytes) {
    const std::string key = D2rGamePathKey(path);
    if (auto it = models_.find(key); it != models_.end() && it->second)
        return it->second;
    return ParseModel(key, bytes);
}

std::shared_ptr<const d2r::Skeleton> D2rAssetCache::Skeleton(std::string_view path) {
    const std::string key = D2rGamePathKey(path);
    if (auto it = skeletons_.find(key); it != skeletons_.end())
        return it->second;
    std::shared_ptr<const d2r::Skeleton> skeleton;
    if (const auto bytes = ReadBytes(key); bytes && !bytes->empty()) {
        d2r::Parser parser;
        if (auto parsed = parser.parseSkeleton(*bytes))
            skeleton = std::make_shared<const d2r::Skeleton>(std::move(*parsed));
        else
            std::fprintf(stderr, "[d2r] '%s' is not a readable skeleton\n", key.c_str());
    } else {
        std::fprintf(stderr, "[d2r] '%s' is not shipped\n", key.c_str());
    }
    skeletons_[key] = skeleton;
    return skeleton;
}

} // namespace whiteout::flakes::io
