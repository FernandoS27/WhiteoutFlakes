#include "io/ow/ow_asset_cache.h"

#include "io/file_content_provider.h"
#include "io/ow/ow_files.h"
#include "io/ow/ow_paths.h"
#include "whiteout/flakes/content_provider.h"

#include <whiteout/models/ow/parser.h>

#include <bit>
#include <cstdio>

namespace whiteout::flakes::io {

namespace {

// The folder of the install @p provider reads Overwatch from; empty when it
// cannot say.
std::string InstallOf(const IContentProvider* provider) {
    const auto* files = dynamic_cast<const FileContentProvider*>(provider);
    return files && files->Game() == ProductId::Overwatch ? files->InstallPath() : std::string();
}

} // namespace

OwAssetCache::OwAssetCache(IContentProvider* provider)
    : provider_(provider), install_(InstallOf(provider)) {}

void OwAssetCache::SetContentProvider(IContentProvider* provider) {
    // One provider reads several games in turn, so the same one may have come to
    // Overwatch since, or left it.
    const std::string install = InstallOf(provider);
    if (provider_ == provider && install_ == install)
        return;
    provider_ = provider;
    if (install.empty() || install != install_)
        Clear();
    install_ = install;
}

void OwAssetCache::Clear() {
    catalog_.reset();
    catalogTried_ = false;
    environment_.reset();
    looks_.clear();
    materials_.clear();
    hairUvSets_.clear();
}

const OwCatalog* OwAssetCache::Catalog() {
    if (!catalogTried_ && provider_) {
        catalogTried_ = true;
        catalog_ = OwCatalog::Read(*provider_, nullptr, catalogFile_);
        if (!catalog_)
            std::fprintf(stderr,
                         "[ow] no Overwatch storage: models open without materials or clips\n");
    }
    return catalog_.get();
}

void OwAssetCache::AdoptCatalog(std::unique_ptr<OwCatalog> catalog) {
    catalog_ = std::move(catalog);
    catalogTried_ = true;
}

const OwEnvironment& OwAssetCache::Environment() {
    if (!environment_)
        environment_ = OwReadEnvironment(provider_);
    return *environment_;
}

std::vector<u8> OwAssetCache::Read(Guid guid) {
    if (!provider_ || guid == 0)
        return {};
    return provider_->ReadFile(OwAssetPath(guid)).value_or(std::vector<u8>{});
}

ow::FetchFile OwAssetCache::Fetch() {
    return [this](Guid guid) { return Read(guid); };
}

std::shared_ptr<const ow::Look> OwAssetCache::Look(Guid guid) {
    if (guid == 0)
        return nullptr;
    const auto [it, added] = looks_.try_emplace(guid);
    if (added) {
        ow::Parser parser;
        if (auto look = parser.parseLook(Read(guid)))
            it->second = std::make_shared<const ow::Look>(std::move(*look));
        else
            std::fprintf(stderr, "[ow] look %016llx cannot be read\n",
                         static_cast<unsigned long long>(guid));
    }
    return it->second;
}

void OwAssetCache::ReadHairUvSets(std::span<OwMaterial> materials) {
    const auto isHair = [](const OwMaterial& m) {
        return m.data.texture(ow::slots::kStrandNoise) != 0;
    };
    std::vector<Guid> groups;
    for (const OwMaterial& m : materials)
        if (isHair(m) && hairUvSets_.try_emplace(m.material.shaderGroup, u8{0}).second)
            groups.push_back(m.material.shaderGroup);
    if (!groups.empty()) {
        ow::Parser parser;
        std::vector<Guid> shaders(groups.size(), 0);
        OwReadFiles(*provider_, groups, [&](usize i, std::vector<u8>&& bytes) {
            const auto group = parser.parseShaderGroup(bytes);
            if (group && group->shaders.size() > ow::ShaderGroup::kDepth)
                shaders[i] = group->shaders[ow::ShaderGroup::kDepth];
        });
        OwReadFiles(*provider_, shaders, [&](usize i, std::vector<u8>&& bytes) {
            // The last of them: one that reads two thins the hair by a mask on the first.
            if (const u32 sets = parser.parseShaderUvSets(bytes).value_or(0); sets != 0)
                hairUvSets_[groups[i]] = static_cast<u8>(std::bit_width(sets) - 1);
        });
    }
    for (OwMaterial& m : materials)
        if (isHair(m))
            m.hairOpacityUvSet = hairUvSets_[m.material.shaderGroup];
}

std::vector<std::shared_ptr<const OwMaterial>> OwAssetCache::Materials(
    std::span<const Guid> guids) {
    std::vector<Guid> wanted;
    for (const Guid guid : guids)
        if (guid != 0 && materials_.try_emplace(guid).second)
            wanted.push_back(guid);
    if (provider_ && !wanted.empty()) {
        ow::Parser parser;
        std::vector<OwMaterial> read(wanted.size());
        std::vector<Guid> dataFiles(wanted.size(), 0);
        OwReadFiles(*provider_, wanted, [&](usize i, std::vector<u8>&& bytes) {
            if (auto material = parser.parseMaterial(bytes)) {
                read[i].material = *material;
                dataFiles[i] = material->data;
            }
        });
        std::vector<bool> whole(wanted.size(), false);
        OwReadFiles(*provider_, dataFiles, [&](usize i, std::vector<u8>&& bytes) {
            if (auto data = parser.parseMaterialData(bytes)) {
                read[i].data = std::move(*data);
                whole[i] = true;
            } else {
                std::fprintf(stderr, "[ow] material %016llx cannot be read\n",
                             static_cast<unsigned long long>(wanted[i]));
            }
        });
        ReadHairUvSets(read);
        for (usize i = 0; i < wanted.size(); ++i)
            if (whole[i])
                materials_[wanted[i]] = std::make_shared<const OwMaterial>(std::move(read[i]));
    }
    std::vector<std::shared_ptr<const OwMaterial>> out;
    out.reserve(guids.size());
    for (const Guid guid : guids)
        out.push_back(guid != 0 ? materials_[guid] : nullptr);
    return out;
}

} // namespace whiteout::flakes::io
