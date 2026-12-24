#include "io/ow/ow_assembly.h"

#include "io/ow/ow_animation.h"
#include "io/ow/ow_asset_cache.h"
#include "io/ow/ow_catalog.h"
#include "io/ow/ow_files.h"
#include "io/ow/ow_paths.h"
#include "whiteout/flakes/content_ref.h"

#include <whiteout/models/ow/entity.h>
#include <whiteout/models/ow/parser.h>

#include <algorithm>
#include <cstdio>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace whiteout::flakes::io {

namespace ow = ::whiteout::models::ow;

namespace {

// Of a look the entity names, a key it lacks is a part it does not draw. One
// picked for the model may cover only some of it.
void Dress(OwPiece& piece, ow::Guid lookFile, bool ownLook, OwAssetCache& cache) {
    const ow::Model& model = piece.model;
    std::vector<OwSurface>& surfaces = piece.surfaces;
    surfaces.resize(model.materialKeys.size());
    const auto look = lookFile != 0 ? cache.Look(lookFile) : nullptr;
    if (!look)
        return;
    piece.shownParts = look->shownParts;
    std::vector<ow::Guid> materials;
    for (const u64 key : model.materialKeys)
        materials.push_back(look->find(key));
    const auto read = cache.Materials(materials);
    for (usize i = 0; i < surfaces.size(); ++i) {
        if (read[i])
            surfaces[i].desc = OwDescribeMaterial(read[i]->material, read[i]->data, read[i]->hairOpacityUvSet);
        surfaces[i].drawn = (materials[i] != 0 || !ownLook) &&
                            surfaces[i].desc.kind != OwSurfaceDesc::Kind::Effect;
    }
}

std::vector<std::optional<ow::ClothSettings>> ClothSettingsOf(const ow::Model& model,
                                                              OwAssetCache& cache) {
    std::vector<std::optional<ow::ClothSettings>> out;
    ow::Parser parser;
    for (const ow::Cloth& cloth : model.cloths)
        out.push_back(parser.parseClothSettings(cache.Read(cloth.settings)));
    return out;
}

/// How many of @p hero's entities for the menus show a child, by its identifier.
using ShownBy = std::unordered_map<ow::Guid, usize>;

ShownBy MenusShow(const ow::Hero& hero, OwAssetCache& cache) {
    ShownBy out;
    ow::Parser parser;
    for (const ow::Guid guid : hero.otherEntities) {
        const auto entity = parser.parseEntity(cache.Read(guid));
        if (!entity)
            continue;
        std::unordered_set<ow::Guid> shown;
        for (const ow::ChildEntity& child : entity->children)
            if (!child.startsHidden && child.identifier != 0)
                shown.insert(child.identifier);
        for (const ow::Guid identifier : shown)
            ++out[identifier];
    }
    return out;
}

/// What @p children draw. One on a hardpoint the body lacks has no place to be.
void Carry(OwAssembly& assembly, std::span<const ow::ChildEntity> children,
           const ShownBy& shownBy, OwAssetCache& cache) {
    ow::Parser parser;
    std::unordered_map<ow::Guid, OwPiece> read; // some are carried nine times
    const auto menus = [&](const OwPiece& piece) {
        const auto it = shownBy.find(piece.identifier);
        return it == shownBy.end() ? usize{0} : it->second;
    };
    usize most = 1;
    for (const ow::ChildEntity& child : children) {
        if (child.entity == 0)
            continue;
        const std::vector<ow::Hardpoint>& points = assembly.pieces[0].model.hardpoints;
        const auto point = std::find_if(points.begin(), points.end(), [&](const ow::Hardpoint& p) {
            return p.id == child.hardpoint;
        });
        if (child.hardpoint != 0 && point == points.end())
            continue;
        const auto [it, added] = read.try_emplace(child.entity);
        if (added) {
            const auto entity = parser.parseEntity(cache.Read(child.entity));
            if (entity && entity->model != 0) {
                auto model = parser.parseModel(cache.Read(entity->model), cache.Fetch(),
                                               ow::kMostDetailed);
                if (model && !model->submeshes.empty()) {
                    it->second.cloth = ClothSettingsOf(*model, cache);
                    it->second.model = std::move(*model);
                    Dress(it->second, entity->look, entity->look != 0, cache);
                }
            }
        }
        if (it->second.model.submeshes.empty())
            continue;
        OwPiece piece = it->second;
        piece.entity = child.entity;
        piece.identifier = child.identifier;
        piece.shown = !child.startsHidden;
        most = std::max(most, menus(piece));
        if (child.hardpoint != 0) {
            piece.bone = point->bone ? static_cast<i32>(*point->bone) : -1;
            piece.place.rotation = point->rotation;
            piece.place.translation = point->position;
        }
        assembly.pieces.push_back(std::move(piece));
    }
    // The menus show the usual loadout, but one of them may show another weapon
    // for its own ends: half as many as for the one shown most is enough.
    for (usize p = 1; p < assembly.pieces.size(); ++p)
        if (menus(assembly.pieces[p]) * 2 >= most)
            assembly.pieces[p].shown = true;
}

/// The clips the body's have each child play.
void Animate(OwAssembly& assembly, OwAssetCache& cache) {
    const OwAnimation* body = assembly.pieces[0].animation.get();
    if (!body || !cache.Provider())
        return;
    for (usize p = 1; p < assembly.pieces.size(); ++p) {
        OwPiece& piece = assembly.pieces[p];
        const std::vector<ow::Guid> clips = body->ClipsFor(piece.identifier);
        if (clips.empty())
            continue;
        std::vector<OwAnimation::File> files(clips.size());
        OwReadFiles(*cache.Provider(), clips, [&](usize i, std::vector<u8>&& bytes) {
            files[i].guid = clips[i];
            files[i].bytes = std::move(bytes);
        });
        piece.animation = std::make_shared<OwAnimation>(std::move(files), piece.model.skeleton,
                                                        OwAnimation::Idle::Bind);
    }
}

} // namespace

std::optional<OwAssembly> OwAssemble(const ContentRef& ref, std::span<const u8> bytes,
                                     OwAssetCache& cache) {
    const std::string what = ref.Describe();
    const auto fail = [&](const char* why) {
        std::fprintf(stderr, "[ow] '%s' %s\n", what.c_str(), why);
        return std::nullopt;
    };
    ow::Parser parser;
    ow::Guid guid = ref.IsPath() ? ow::guidOfPath(ref.path) : 0;
    std::vector<u8> held; // what bytes is of, once it is not the caller's
    ShownBy shownBy;
    if (ow::assetType(guid) == ow::AssetType::Hero) {
        const auto hero = parser.parseHero(bytes);
        if (!hero || hero->entity == 0)
            return fail("is a hero with no entity");
        shownBy = MenusShow(*hero, cache);
        guid = hero->entity;
        held = cache.Read(guid);
        bytes = held;
    }
    std::optional<ow::Entity> entity;
    if (ow::assetType(guid) == ow::AssetType::Entity) {
        entity = parser.parseEntity(bytes);
        if (!entity || entity->model == 0)
            return fail("draws no model");
        guid = entity->model;
        held = cache.Read(guid);
        if (held.empty())
            return fail("has a model this install cannot give");
        bytes = held;
    }

    auto model = parser.parseModel(bytes, cache.Fetch(), ow::kMostDetailed);
    if (!model || model->submeshes.empty()) {
        for (const std::string& issue : parser.getIssues())
            std::fprintf(stderr, "[ow] '%s': %s\n", what.c_str(), issue.c_str());
        return fail("has no mesh that can be read");
    }
    const OwCatalog* catalog = cache.Catalog();
    const bool ownLook = entity && entity->look != 0;
    ow::Guid look = ownLook ? entity->look : 0;
    // The GUID is 0 for a loose file not named by it.
    if (look == 0 && catalog)
        look = catalog->LookFor(guid, model->materialKeys);

    OwAssembly out;
    OwPiece& body = out.pieces.emplace_back();
    body.cloth = ClothSettingsOf(*model, cache);
    body.model = std::move(*model);
    Dress(body, look, ownLook, cache);
    if (catalog)
        body.animation = OwAnimation::Load(catalog->UsesOf(guid), body.model.skeleton, cache);
    if (body.animation) {
        const OwAssetCache::ClipLabels labels = cache.GetClipLabels();
        body.animation->SetGroupLabels(labels.partial, labels.additive);
    }
    if (entity) {
        Carry(out, entity->children, shownBy, cache);
        Animate(out, cache);
    }
    return out;
}

} // namespace whiteout::flakes::io
