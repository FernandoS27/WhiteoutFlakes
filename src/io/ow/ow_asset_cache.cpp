#include "io/ow/ow_asset_cache.h"

#include "io/file_content_provider.h"
#include "io/ow/ow_files.h"
#include "io/ow/ow_graphs.h"
#include "io/ow/ow_paths.h"
#include "whiteout/flakes/content_provider.h"

#include <whiteout/models/ow/parser.h>

#include <algorithm>
#include <cstdio>

namespace whiteout::flakes::io {

namespace {

/// Fills @p data with what a team brings, in the place of what stands there for none.
void PutTeam(ow::MaterialData& data, const ow::MaterialData& team) {
    // Older team skins have a palette of their own, under the same name as a team's shades.
    if (data.texture(ow::slots::kPaletteIndex) != 0)
        return;
    const auto put = [](auto& all, const auto& one, auto key) {
        const auto own = std::ranges::find(all, one.*key, key);
        if (own != all.end())
            *own = one;
        else
            all.push_back(one);
    };
    for (const ow::Constant& constant : team.constants)
        put(data.constants, constant, &ow::Constant::id);
    for (const ow::TextureSlot& slot : team.textures)
        put(data.textures, slot, &ow::TextureSlot::slot);
}

} // namespace

OwAssetCache::OwAssetCache(IContentProvider* provider)
    : provider_(provider), install_(provider) {}

void OwAssetCache::SetContentProvider(IContentProvider* provider) {
    const InstallRef from(provider);
    const bool same = from.Same(install_);
    provider_ = provider;
    install_ = from;
    if (!same)
        Clear();
}

std::shared_ptr<const OwNames> OwAssetCache::Names() const {
    const auto* files = dynamic_cast<const FileContentProvider*>(provider_);
    return files ? files->OverwatchNames() : nullptr;
}

void OwAssetCache::Clear() {
    catalog_.reset();
    catalogTried_ = false;
    environment_.reset();
    locale_.clear();
    skins_.reset();
    looks_.clear();
    materials_.clear();
    teams_.clear();
    programs_.clear();
    gamePrograms_.clear();
    isPicture_.clear();
    chosenLooks_.clear();
}

void OwAssetCache::ChooseLook(Guid model, Guid look) {
    if (look != 0)
        chosenLooks_[model] = look;
    else
        chosenLooks_.erase(model);
}

ow::Guid OwAssetCache::ChosenLook(Guid model) const {
    auto it = chosenLooks_.find(model);
    if (it == chosenLooks_.end())
        it = chosenLooks_.find(0);
    return it == chosenLooks_.end() ? 0 : it->second;
}

void OwAssetCache::ChooseSkin(Guid file, Guid skin) {
    chosenSkins_[file] = skin;
}

ow::Guid OwAssetCache::ChosenSkin(Guid file) const {
    const auto it = chosenSkins_.find(file);
    return it == chosenSkins_.end() ? 0 : it->second;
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

const std::string& OwAssetCache::Locale(Guid text) {
    // An install has one or two of these, and only a few models ask.
    constexpr const char* kLocales[] = {"enus", "engb", "dede", "eses", "esmx", "frfr", "itit", "jajp",
                                        "kokr", "plpl", "ptbr", "ruru", "thth", "trtr", "zhcn", "zhtw"};
    if (locale_.empty() && provider_)
        for (const char* locale : kLocales)
            if (provider_->ReadFile(OwTextPath(text, locale))) {
                locale_ = locale;
                break;
            }
    return locale_;
}

const OwSkins& OwAssetCache::Skins() {
    if (!skins_)
        skins_ = provider_ ? OwSkins::Read(*provider_)
                           : std::make_unique<OwSkins>(std::vector<OwSkins::Skin>{});
    return *skins_;
}

std::vector<u8> OwAssetCache::Read(Guid guid) {
    if (!provider_ || guid == 0)
        return {};
    return provider_->ReadFile(OwAssetPath(guid)).value_or(std::vector<u8>{});
}

ow::FetchFile OwAssetCache::Fetch() {
    return [this](Guid guid) { return Read(guid); };
}

std::optional<ow::Model> OwAssetCache::Model(Guid guid, std::span<const u8> bytes,
                                             std::vector<std::string>* issues) {
    ow::Parser parser;
    const auto parse = [&](std::span<const u8> file, ow::LodMask lods,
                           const ow::Skeleton* skeleton = nullptr) {
        auto model = parser.parseModel(file, Fetch(), lods, skeleton);
        if (!model && issues)
            *issues = parser.getIssues();
        return model;
    };
    const std::vector<u8> finest =
        guid == 0 || ow::isFinestLevel(guid) ? std::vector<u8>{} : Read(guid | ow::kFinestLevel);
    if (finest.empty())
        return parse(bytes, ow::kMostDetailed);
    auto model = parse(bytes, ow::kAllLods);
    const auto rest = model ? parse(finest, ow::kMostDetailed, &model->skeleton) : std::nullopt;
    if (!rest)
        return parse(bytes, ow::kMostDetailed);
    model->setFinestLevel(*rest);
    return model;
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

std::shared_ptr<const ow::MaterialData> OwAssetCache::TeamOf(Guid skin) {
    if (skin == 0)
        return nullptr;
    const auto [it, added] = teams_.try_emplace(skin);
    if (added) {
        ow::Parser parser;
        const auto worn = parser.parseSkin(Read(skin));
        const auto colors = worn && worn->team != 0 ? parser.parseTeamColors(Read(worn->team)) : std::nullopt;
        if (auto data = colors ? parser.parseMaterialData(Read(colors->constants)) : std::nullopt)
            it->second = std::make_shared<const ow::MaterialData>(std::move(*data));
    }
    return it->second;
}

void OwAssetCache::ReadPrograms(std::span<OwMaterial> materials) {
    std::vector<Guid> groups;
    for (const OwMaterial& m : materials)
        if (programs_.try_emplace(m.material.shaderGroup).second)
            groups.push_back(m.material.shaderGroup);
    if (!groups.empty()) {
        std::vector<std::shared_ptr<OwProgram>> read(groups.size());
        // What the colour's two programs read, by their lists of names. Those leave out
        // what is read of the vertices, for which some need a program itself.
        std::vector<Guid> reflections(groups.size() * 2, 0), depths(groups.size(), 0), colors(groups.size(), 0);
        ow::Parser parser;
        OwReadFiles(*provider_, groups, [&](usize i, std::vector<u8>&& bytes) {
            const auto group = parser.parseShaderGroup(bytes);
            const ow::ShaderProgram* pixel = group ? OwSurfaceProgram(*group) : nullptr;
            if (!pixel)
                return;
            read[i] = std::make_shared<OwProgram>();
            read[i]->flags = group->flags;
            reflections[i * 2] = pixel->reflection;
            colors[i] = pixel->shader;
            read[i]->graph = OwGraphOf(pixel->shader);
            if (const ow::ShaderProgram* vertex = group->mainVertex())
                reflections[i * 2 + 1] = vertex->reflection;
            if (group->programs.size() > ow::ShaderGroup::kDepth)
                depths[i] = group->programs[ow::ShaderGroup::kDepth].shader;
        });
        // Only a program itself says which map is in which register.
        std::vector<Guid> graphs(groups.size(), 0);
        std::vector<std::vector<u8>> codes(groups.size());
        for (usize i = 0; i < groups.size(); ++i)
            if (read[i] && read[i]->graph)
                graphs[i] = colors[i];
        OwReadFiles(*provider_, graphs, [&](usize i, std::vector<u8>&& bytes) { codes[i] = std::move(bytes); });
        OwReadFiles(*provider_, reflections, [&](usize i, std::vector<u8>&& bytes) {
            const std::span<const u8> code = i % 2 == 0 ? std::span<const u8>(codes[i / 2]) : std::span<const u8>{};
            auto reflection = parser.parseShaderReflection(bytes, code);
            if (reflection && read[i / 2])
                (i % 2 == 0 ? read[i / 2]->pixel : read[i / 2]->vertex) = std::move(*reflection);
        });
        for (usize i = 0; i < groups.size(); ++i) {
            // One that reads nothing at all was not read.
            if (read[i] && read[i]->pixel.buffers.empty() && read[i]->pixel.textures.empty())
                read[i] = nullptr;
            if (!read[i] || (!read[i]->reads(ow::slots::kStrandNoise) && !read[i]->reads(ow::slots::kFurColor)))
                depths[i] = 0;
            if (!read[i] || ((read[i]->flags & ow::ShaderGroup::kDecal) == 0 &&
                             (!read[i]->reads(ow::slots::kBaseOverlay) || read[i]->reads(ow::slots::kBaseAo))))
                colors[i] = 0;
        }
        OwReadFiles(*provider_, depths, [&](usize i, std::vector<u8>&& bytes) {
            if (read[i])
                read[i]->opacityUvSets = parser.parseShaderInputs(bytes).value_or(ow::ShaderInputs{}).uvSets;
        });
        OwReadFiles(*provider_, colors, [&](usize i, std::vector<u8>&& bytes) {
            if (read[i])
                read[i]->vertexColor = parser.parseShaderInputs(bytes).value_or(ow::ShaderInputs{}).color;
        });
        for (usize i = 0; i < groups.size(); ++i)
            programs_[groups[i]] = std::move(read[i]);
    }
    for (OwMaterial& m : materials)
        m.program = programs_[m.material.shaderGroup];
}

void OwAssetCache::FindPictures(std::span<OwMaterial> materials) {
    std::vector<std::vector<Guid>> candidates;
    std::vector<Guid> asked;
    for (const OwMaterial& m : materials)
        for (const Guid guid : candidates.emplace_back(OwPictureCandidates(m)))
            if (isPicture_.try_emplace(guid, false).second)
                asked.push_back(guid);
    OwReadFiles(*provider_, asked, [&](usize i, std::vector<u8>&& bytes) {
        isPicture_[asked[i]] = OwIsPicture(bytes);
    });
    for (usize i = 0; i < materials.size(); ++i) {
        const auto found = std::ranges::find_if(candidates[i], [&](Guid guid) { return isPicture_[guid]; });
        if (found != candidates[i].end())
            materials[i].picture = *found;
    }
}

std::vector<std::shared_ptr<const OwMaterial>> OwAssetCache::Materials(
    std::span<const Guid> guids, const OwWorn& worn) {
    std::vector<Guid> wanted;
    const std::shared_ptr<const ow::MaterialData> team = TeamOf(worn.Skin());
    const Guid by = team ? worn.Skin() : worn.Materials();
    for (const Guid guid : guids)
        if (guid != 0 && materials_.try_emplace({guid, by}).second)
            wanted.push_back(guid);
    if (provider_ && !wanted.empty()) {
        ow::Parser parser;
        std::vector<OwMaterial> read(wanted.size());
        std::vector<Guid> dataFiles(wanted.size(), 0);
        std::vector<Guid> files;
        for (const Guid guid : wanted)
            files.push_back(worn(guid));
        OwReadFiles(*provider_, files, [&](usize i, std::vector<u8>&& bytes) {
            if (auto material = parser.parseMaterial(bytes)) {
                read[i].material = *material;
                dataFiles[i] = worn(material->data);
            }
        });
        std::vector<bool> whole(wanted.size(), false);
        OwReadFiles(*provider_, dataFiles, [&](usize i, std::vector<u8>&& bytes) {
            if (auto data = parser.parseMaterialData(bytes)) {
                for (ow::TextureSlot& slot : data->textures)
                    slot.texture = worn(slot.texture);
                if (team)
                    PutTeam(*data, *team);
                read[i].data = std::move(*data);
                whole[i] = true;
            } else {
                std::fprintf(stderr, "[ow] material %016llx cannot be read\n",
                             static_cast<unsigned long long>(wanted[i]));
            }
        });
        ReadPrograms(read);
        FindPictures(read);
        for (usize i = 0; i < wanted.size(); ++i)
            if (whole[i])
                materials_[{wanted[i], by}] = std::make_shared<const OwMaterial>(std::move(read[i]));
    }
    std::vector<std::shared_ptr<const OwMaterial>> out;
    out.reserve(guids.size());
    for (const Guid guid : guids)
        out.push_back(guid != 0 ? materials_[{guid, by}] : nullptr);
    return out;
}

} // namespace whiteout::flakes::io
