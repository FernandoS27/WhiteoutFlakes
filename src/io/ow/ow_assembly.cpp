#include "io/ow/ow_assembly.h"

#include "io/ow/ow_animation.h"
#include "io/ow/ow_asset_cache.h"
#include "io/ow/ow_catalog.h"
#include "io/ow/ow_files.h"
#include "io/ow/ow_paths.h"
#include "io/ow/ow_skins.h"
#include "whiteout/flakes/content_ref.h"

#include <whiteout/models/ow/entity.h>
#include <whiteout/models/ow/parser.h>

#include <algorithm>
#include <cstdio>
#include <map>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace whiteout::flakes::io {

namespace ow = ::whiteout::models::ow;

namespace {

// Of a look the entity names, a key it lacks is a part it does not draw. One
// picked for the model may cover only some of it.
void Dress(OwPiece& piece, ow::Guid lookFile, bool ownLook, const OwWorn& worn,
           OwAssetCache& cache) {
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
    const auto read = cache.Materials(materials, worn);
    for (usize i = 0; i < surfaces.size(); ++i) {
        if (read[i])
            surfaces[i].desc = OwDescribeMaterial(read[i]->material, read[i]->data, read[i]->hairOpacityUvSet);
        surfaces[i].drawn = (materials[i] != 0 || !ownLook) &&
                            surfaces[i].desc.kind != OwSurfaceDesc::Kind::Effect;
    }
}

std::vector<std::optional<ow::ClothSettings>> ClothSettingsOf(const ow::Model& model,
                                                              const OwWorn& worn,
                                                              OwAssetCache& cache) {
    std::vector<std::optional<ow::ClothSettings>> out;
    ow::Parser parser;
    for (const ow::Cloth& cloth : model.cloths)
        out.push_back(parser.parseClothSettings(cache.Read(worn(cloth.settings))));
    return out;
}

/// How a hero is shown in the menus, where no script has a say.
struct Menus {
    /// How many of its entities there show a child, by its identifier.
    std::unordered_map<ow::Guid, usize> shown;
    /// The set most of them play. It is small, and has the hero's idle.
    ow::Guid blendTreeSet = 0;
};

Menus MenusOf(const ow::Hero& hero, OwAssetCache& cache) {
    Menus out;
    std::map<ow::Guid, usize> sets;
    usize most = 0;
    ow::Parser parser;
    for (const ow::Guid guid : hero.otherEntities) {
        const auto entity = parser.parseEntity(cache.Read(guid));
        if (!entity)
            continue;
        if (entity->blendTreeSet != 0)
            if (const usize count = ++sets[entity->blendTreeSet]; count > most) {
                most = count;
                out.blendTreeSet = entity->blendTreeSet;
            }
        std::unordered_set<ow::Guid> shown;
        for (const ow::ChildEntity& child : entity->children)
            if (!child.startsHidden && child.identifier != 0)
                shown.insert(child.identifier);
        for (const ow::Guid identifier : shown)
            ++out.shown[identifier];
    }
    return out;
}

/// What @p children draw. One on a hardpoint the body lacks has no place to be.
void Carry(OwAssembly& assembly, std::span<const ow::ChildEntity> children,
           const Menus& shownIn, const OwWorn& worn, OwAssetCache& cache) {
    ow::Parser parser;
    std::unordered_map<ow::Guid, OwPiece> read; // some are carried nine times
    const auto menus = [&](const OwPiece& piece) {
        const auto it = shownIn.shown.find(piece.identifier);
        return it == shownIn.shown.end() ? usize{0} : it->second;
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
            const auto entity = parser.parseEntity(cache.Read(worn(child.entity)));
            if (entity && entity->model != 0) {
                auto model = parser.parseModel(cache.Read(worn(entity->model)), cache.Fetch(),
                                               ow::kMostDetailed);
                if (model && !model->submeshes.empty()) {
                    it->second.cloth = ClothSettingsOf(*model, worn, cache);
                    it->second.model = std::move(*model);
                    Dress(it->second, worn(entity->look), entity->look != 0, worn, cache);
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
    ow::Guid guid = ref.IsPath() ? ow::guidOfPath(ref.path) : 0; // 0 for a loose file not named by it
    std::vector<u8> held; // what bytes is of, once it is not the caller's
    const auto open = [&](ow::Guid other) {
        guid = other;
        held = cache.Read(guid);
        bytes = held;
    };
    const OwCatalog* catalog = cache.Catalog();
    OwWorn worn;
    if (ow::assetType(guid) == ow::AssetType::Skin) {
        const auto skin = parser.parseSkin(bytes);
        const OwSkins::Skin* changes = cache.Skins().Find(guid);
        if (!skin || skin->hero == 0 || !changes)
            return fail("is a skin with no hero, or of which nothing says what it changes");
        worn = OwWorn(changes);
        open(skin->hero);
    }
    // What entities call the model: in a skin, the one it takes the place of.
    ow::Guid model = 0;
    if (const ow::AssetType type = ow::assetType(guid);
        catalog && (type == ow::AssetType::Model || type == ow::AssetType::HeroModel)) {
        model = guid;
        if (catalog->UsesOf(model).empty())
            if (const auto place = cache.Skins().PlaceOf(model)) {
                worn = OwWorn(place->skin);
                model = place->source;
            }
        if (const ow::Guid hero = catalog->HeroOf(model); hero != 0)
            open(hero);
    }
    Menus menus;
    if (ow::assetType(guid) == ow::AssetType::Hero) {
        const auto hero = parser.parseHero(bytes);
        if (!hero || hero->entity == 0)
            return fail("is a hero with no entity");
        menus = MenusOf(*hero, cache);
        open(hero->entity);
    }
    std::optional<ow::Entity> entity;
    if (ow::assetType(guid) == ow::AssetType::Entity) {
        entity = parser.parseEntity(bytes);
        if (!entity || entity->model == 0)
            return fail("draws no model");
        model = entity->model;
        open(worn(model));
        if (held.empty())
            return fail("has a model this install cannot give");
    }

    auto mesh = parser.parseModel(bytes, cache.Fetch(), ow::kMostDetailed);
    if (!mesh || mesh->submeshes.empty()) {
        for (const std::string& issue : parser.getIssues())
            std::fprintf(stderr, "[ow] '%s': %s\n", what.c_str(), issue.c_str());
        return fail("has no mesh that can be read");
    }
    const bool ownLook = entity && entity->look != 0;
    ow::Guid look = ownLook ? entity->look : 0;
    if (look == 0 && catalog)
        look = catalog->LookFor(model, mesh->materialKeys);

    OwAssembly out;
    OwPiece& body = out.pieces.emplace_back();
    body.cloth = ClothSettingsOf(*mesh, worn, cache);
    body.model = std::move(*mesh);
    Dress(body, worn(look), ownLook, worn, cache);
    if (catalog)
        body.animation =
            OwAnimation::Load(catalog->UsesOf(model), body.model.skeleton, cache, worn,
                              menus.blendTreeSet);
    if (body.animation) {
        const OwAssetCache::ClipLabels labels = cache.GetClipLabels();
        body.animation->SetGroupLabels(labels.partial, labels.additive);
    }
    if (entity) {
        Carry(out, entity->children, menus, worn, cache);
        Animate(out, cache);
    }
    return out;
}

} // namespace whiteout::flakes::io
