#include "io/wem/wem_replaceables.h"

#include "whiteout/flakes/content_provider.h"

#include <algorithm>
#include <map>
#include <optional>
#include <utility>
#include <vector>

namespace whiteout::flakes::io {

namespace wem = ::whiteout::models::wem;

namespace {

std::optional<ReplaceableMap> MapOfSlot(wem::PbrSlot slot) {
    switch (slot) {
    case wem::PbrSlot::BaseColor: return ReplaceableMap::Diffuse;
    case wem::PbrSlot::Normal: return ReplaceableMap::Normal;
    case wem::PbrSlot::Orm: return ReplaceableMap::Orm;
    default: return std::nullopt;
    }
}

ReplaceableScene Named(const wem::Document& document, const ReplaceableScene& scene) {
    ReplaceableScene named = scene;
    if (named.modelName.empty())
        named.modelName = document.name;
    return named;
}

/// An entry two maps of an HD layer share, given one entry each.
void SplitSharedMaps(wem::Document& document) {
    std::map<u32, ReplaceableMap> keeps;                   // what each entry stays
    std::map<std::pair<u32, ReplaceableMap>, u32> others; // and the entry of its other maps
    const auto entryFor = [&](u32 texture, ReplaceableMap map) {
        if (keeps.try_emplace(texture, map).first->second == map)
            return texture;
        const auto [other, made] =
            others.try_emplace({texture, map}, static_cast<u32>(document.textures.size()));
        if (made)
            document.textures.push_back(wem::TextureRef(document.textures[texture]));
        return other->second;
    };
    for (wem::Model& model : document.models)
        for (wem::ProfileMaterialSet& set : model.profileSets)
            for (wem::Material& material : set.materials) {
                const wem::PbrDeferredBody* body = material.Common().pbr();
                if (body == nullptr)
                    continue;
                std::vector<std::pair<std::size_t, u32>> moved;
                for (std::size_t i = 0; i < body->slots.size(); ++i) {
                    const auto& [slot, input] = body->slots[i];
                    const auto map = MapOfSlot(slot);
                    if (!map || input.texture >= document.textures.size() ||
                        document.textures[input.texture].replaceableId < kFirstFileReplaceable)
                        continue;
                    if (const u32 entry = entryFor(input.texture, *map); entry != input.texture)
                        moved.emplace_back(i, entry);
                }
                if (moved.empty())
                    continue;
                auto& slots = material.MutableCommon().pbr()->slots;
                for (const auto& [i, entry] : moved)
                    slots[i].second.texture = entry;
            }
}

} // namespace

ReplaceableMap MapOfTexture(const wem::Document& document, u32 texture) {
    for (const wem::Model& model : document.models)
        for (const wem::ProfileMaterialSet& set : model.profileSets)
            for (const wem::Material& material : set.materials)
                if (const wem::PbrDeferredBody* body = material.Common().pbr())
                    for (const auto& [slot, input] : body->slots)
                        if (input.texture == texture)
                            if (const auto map = MapOfSlot(slot))
                                return *map;
    return ReplaceableMap::Plain;
}

std::string ReplaceableFile(const wem::Document& document, u32 texture, const ReplaceableScene& scene,
                            IContentProvider* provider) {
    if (texture >= document.textures.size() || document.textures[texture].replaceableId < kFirstFileReplaceable)
        return {};
    // The question points into it.
    const ReplaceableScene named = Named(document, scene);
    const std::vector<std::string> files =
        ResolveReplaceable(
            named.Of(static_cast<i32>(document.textures[texture].replaceableId), MapOfTexture(document, texture)))
            .files;
    if (files.empty())
        return {};
    if (provider != nullptr)
        for (const std::string& file : files)
            if (provider->ReadFile(file))
                return file;
    return files.front();
}

int NameReplaceableFiles(wem::Document& document, const ReplaceableScene& scene, IContentProvider* provider) {
    const auto unnamed = [](const wem::TextureRef& ref) {
        return ref.replaceableId >= kFirstFileReplaceable && ref.path.empty() &&
               wem::KeyKind(ref.key) == wem::TextureKeyKind::None;
    };
    if (std::none_of(document.textures.begin(), document.textures.end(), unnamed))
        return 0;
    LoadGameDataFiles(provider);
    SplitSharedMaps(document);
    int named = 0;
    for (u32 i = 0; i < document.textures.size(); ++i) {
        wem::TextureRef& ref = document.textures[i];
        if (!unnamed(ref))
            continue;
        std::string path = ReplaceableFile(document, i, scene, provider);
        if (path.empty())
            continue;
        ref.key = wem::TexturePath{path};
        ref.path = std::move(path);
        ++named;
    }
    return named;
}

} // namespace whiteout::flakes::io
