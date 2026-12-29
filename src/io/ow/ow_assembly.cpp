#include "io/ow/ow_assembly.h"

#include "io/ow/ow_animation.h"
#include "io/ow/ow_asset_cache.h"
#include "io/ow/ow_catalog.h"
#include "io/ow/ow_files.h"
#include "io/ow/ow_names.h"
#include "io/ow/ow_paths.h"
#include "io/ow/ow_skins.h"
#include "io/smart/ow/ow_listed.h"
#include "whiteout/flakes/content_ref.h"

#include <whiteout/models/ow/entity.h>
#include <whiteout/models/ow/parser.h>

#include <algorithm>
#include <cstdio>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace whiteout::flakes::io {

namespace ow = ::whiteout::models::ow;

namespace {

/// A look, and whether the game has the model wear it. What it then lacks a
/// material for is not drawn; a guess may cover only some of the model, and says
/// nothing of which parts are shown.
struct Dress {
    ow::Guid look = 0;
    bool known = false;
};

/// Whether @p look has something of a model with @p keys seen. The maps place much
/// that is there to be bumped into, in looks of their own.
bool HasSeen(ow::Guid look, std::span<const u64> keys, const OwWorn& worn, OwAssetCache& cache) {
    const auto read = cache.Look(worn(look));
    if (!read)
        return false;
    std::vector<ow::Guid> materials;
    for (const u64 key : keys)
        materials.push_back(read->find(key));
    return std::ranges::any_of(cache.Materials(materials, worn), [](const auto& material) {
        return material && (material->material.state & ow::Material::kNotDrawn) == 0;
    });
}

/// What @p model wears where nothing that carries it says so.
Dress DressOf(ow::Guid model, std::span<const u64> keys, const OwWorn& worn, OwAssetCache& cache) {
    const OwCatalog* catalog = cache.Catalog();
    if (!catalog)
        return {};
    const auto known = catalog->LooksOf(model);
    for (const OwCatalog::KnownLook& look : known)
        if (HasSeen(look.look, keys, worn, cache))
            return {look.look, true};
    if (!known.empty())
        return {known.front().look, true};
    return {catalog->GuessLook(model, keys), false};
}

void PutOn(OwPiece& piece, Dress dress, const OwWorn& worn, OwAssetCache& cache) {
    using Left = OwSurface::Left;
    const ow::Model& model = piece.model;
    std::vector<OwSurface>& surfaces = piece.surfaces;
    surfaces.resize(model.materialKeys.size());
    const auto look = dress.look != 0 ? cache.Look(worn(dress.look)) : nullptr;
    if (!look)
        return;
    if (dress.known)
        piece.shownParts = look->shownParts;
    std::vector<ow::Guid> materials;
    for (const u64 key : model.materialKeys)
        materials.push_back(look->find(key));
    const auto read = cache.Materials(materials, worn);
    if (cache.ReadsGamePrograms()) {
        auto game = cache.GameMaterials(read);
        for (usize i = 0; i < surfaces.size(); ++i)
            surfaces[i].game = std::move(game[i]);
    }
    for (usize i = 0; i < surfaces.size(); ++i) {
        if (read[i])
            surfaces[i].desc = OwDescribeMaterial(*read[i]);
        // The key 0 is a leftover: no look has a material for it.
        surfaces[i].left = materials[i] == 0 && (dress.known || model.materialKeys[i] == 0)
                               ? Left::ByLook
                           : read[i] && (read[i]->material.state & ow::Material::kNotDrawn) != 0
                               ? Left::Unseen
                           : surfaces[i].desc.kind == OwSurfaceDesc::Kind::Effect && !surfaces[i].desc.graph
                               ? Left::NoShader
                               : Left::No;
    }
}

/// Give @p piece, whose model things call @p source, the names a listfile has for it. A
/// skin's file that has none of its own goes by those of what it takes the place of.
void Name(OwPiece& piece, ow::Guid source, const OwWorn& worn, const OwNames* names) {
    piece.file = worn(source);
    piece.partNames.resize(piece.model.partIds.size());
    if (!names)
        return;
    for (const ow::Guid guid : {piece.file, source}) {
        if (piece.name.empty())
            piece.name = overwatch::ListedOf(names->PathOf(guid), guid).name;
        for (usize i = 0; i < piece.partNames.size(); ++i)
            if (piece.partNames[i].empty())
                piece.partNames[i] = names->PartOf(guid, piece.model.partIds[i]);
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
    std::vector<ow::Entity> usual; ///< Those with the set that most of them play.
    std::map<ow::Guid, std::vector<ow::Entity>> others; ///< The others, by their set.
};

Menus MenusOf(const ow::Hero& hero, OwAssetCache& cache) {
    Menus out;
    ow::Parser parser;
    for (const ow::Guid guid : hero.otherEntities) {
        auto entity = parser.parseEntity(cache.Read(guid));
        if (!entity)
            continue;
        std::unordered_set<ow::Guid> shown;
        for (const ow::ChildEntity& child : entity->children)
            if (!child.startsHidden && child.identifier != 0)
                shown.insert(child.identifier);
        for (const ow::Guid identifier : shown)
            ++out.shown[identifier];
        if (entity->blendTreeSet != 0)
            out.others[entity->blendTreeSet].push_back(std::move(*entity));
    }
    // The first of those that as many have.
    const auto usual = std::ranges::max_element(
        out.others, {}, [](const auto& set) { return set.second.size(); });
    if (usual != out.others.end()) {
        out.usual = std::move(usual->second);
        out.others.erase(usual);
    }
    return out;
}

/// What a body with @p model does in the gallery and by its hero's unlocks. The emotes may
/// be another body's than the rest: D.Va's are her mech's.
OwAnimation::HeroClips ClipsOf(ow::Guid model, const OwCatalog& catalog, OwAssetCache& cache) {
    OwAnimation::HeroClips out;
    const ow::Guid own = catalog.HeroOf(model), emoter = catalog.EmoterOf(model);
    ow::Parser parser;
    for (const ow::Guid guid : std::set{own, emoter}) {
        if (guid == 0 || !cache.Provider())
            continue;
        const auto hero = parser.parseHero(cache.Read(guid));
        if (!hero || !hero->playable)
            continue;
        // Of this body, though some name an older model of it too.
        if (guid == own)
            if (const auto gallery = parser.parseEntity(cache.Read(hero->galleryEntity)))
                out.gallery = gallery->blendTreeSet;
        const auto unlocks = parser.parseHeroUnlocks(cache.Read(hero->unlocks));
        if (!unlocks)
            continue;
        std::vector<ow::Guid> poses;
        OwReadFiles(*cache.Provider(), *unlocks, [&](usize, std::vector<u8>&& bytes) {
            const auto unlock = parser.parseUnlock(bytes);
            if (!unlock)
                return;
            if (guid == emoter && unlock->emote != 0)
                out.emotes.push_back(unlock->emote);
            if (guid == own && unlock->intro != 0)
                out.intros.push_back(unlock->intro);
            if (guid == own && unlock->pose != 0)
                poses.push_back(unlock->pose);
        });
        OwReadFiles(*cache.Provider(), poses, [&](usize, std::vector<u8>&& bytes) {
            if (const auto clips = parser.parseHeroPose(bytes))
                out.poses.insert(out.poses.end(), clips->begin(), clips->end());
        });
    }
    return out;
}

/// Whether what hangs from @p bone of @p body, -1 for none, is at the body's own place.
bool AtRoot(const ow::Model& body, i32 bone) {
    return bone <= 0 || body.skeleton.bones[static_cast<usize>(bone)].parent <= 0;
}

i32 BoneOf(const ow::Hardpoint& point) {
    return point.bone ? static_cast<i32>(*point.bone) : -1;
}

/// What @p entity carries, and what only the menus have it carry: D.Va has her mech
/// behind her there, which in a match is an entity of its own. The less usual ones
/// have weapons of their own too, so of theirs it is what a clip of @p body puts
/// beside it: Bastion's bird.
std::vector<ow::ChildEntity> ChildrenOf(const ow::Entity& entity, const Menus& menus,
                                        const OwPiece& body) {
    std::vector<ow::ChildEntity> out = entity.children;
    const auto puts = [&](const ow::ChildEntity& child) {
        const auto& points = body.model.hardpoints;
        const auto point = std::ranges::find(points, child.hardpoint, &ow::Hardpoint::id);
        return AtRoot(body.model, point == points.end() ? -1 : BoneOf(*point)) && body.animation &&
               !body.animation->ClipsFor(child.identifier).empty();
    };
    const auto add = [&](const ow::Entity& other, bool usual) {
        if (other.model != entity.model)
            return;
        const usize before = out.size(); // one entity may carry the same thing more than once
        for (const ow::ChildEntity& child : other.children) {
            const auto end = out.begin() + static_cast<std::ptrdiff_t>(before);
            if (!child.startsHidden && child.entity != 0 &&
                std::none_of(out.begin(), end,
                             [&](const ow::ChildEntity& has) {
                                 return has.entity == child.entity ||
                                        has.identifier == child.identifier;
                             }) &&
                (usual || puts(child)))
                out.push_back(child);
        }
    };
    for (const ow::Entity& other : menus.usual)
        add(other, true);
    for (const auto& [set, entities] : menus.others)
        for (const ow::Entity& other : entities)
            add(other, false);
    return out;
}

/// What @p children draw, the first @p own of them the body's in a match. One on a
/// hardpoint the body lacks has no place to be.
void Carry(OwAssembly& assembly, std::span<const ow::ChildEntity> children, usize own,
           const Menus& shownIn, const OwWorn& worn, OwAssetCache& cache) {
    ow::Parser parser;
    std::unordered_map<ow::Guid, OwPiece> read; // some are carried nine times
    const std::shared_ptr<const OwNames> names = cache.Names();
    const auto menus = [&](const OwPiece& piece) {
        const auto it = shownIn.shown.find(piece.identifier);
        return it == shownIn.shown.end() ? usize{0} : it->second;
    };
    usize most = 1;
    for (usize c = 0; c < children.size(); ++c) {
        const ow::ChildEntity& child = children[c];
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
                auto model = cache.Model(worn(entity->model));
                if (model && !model->submeshes.empty()) {
                    it->second.cloth = ClothSettingsOf(*model, worn, cache);
                    it->second.ragdoll = entity->ragdoll;
                    it->second.clipSkeleton = entity->clipSkeleton;
                    it->second.model = std::move(*model);
                    Name(it->second, entity->model, worn, names.get());
                    PutOn(it->second,
                          entity->look != 0
                              ? Dress{entity->look, true}
                              : DressOf(entity->model, it->second.model.materialKeys, worn, cache),
                          worn, cache);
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
            piece.bone = BoneOf(*point);
            piece.place.rotation = point->rotation;
            piece.place.translation = point->position;
        }
        piece.beside = c >= own && AtRoot(assembly.pieces[0].model, piece.bone);
        assembly.pieces.push_back(std::move(piece));
    }
    // The menus show the usual loadout, but one of them may show another weapon
    // for its own ends: half as many as for the one shown most is enough.
    for (usize p = 1; p < assembly.pieces.size(); ++p) {
        OwPiece& piece = assembly.pieces[p];
        if (piece.shown || menus(piece) * 2 < most)
            continue;
        piece.shown = true;
        piece.beside = AtRoot(assembly.pieces[0].model, piece.bone);
    }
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
        std::shared_ptr<const ow::Skeleton> madeFor;
        if (piece.clipSkeleton != 0)
            if (auto skeleton = ow::Parser().parseSkeleton(cache.Read(piece.clipSkeleton)))
                madeFor = std::make_shared<const ow::Skeleton>(std::move(*skeleton));
        std::vector<OwAnimation::File> files(clips.size());
        OwReadFiles(*cache.Provider(), clips, [&](usize i, std::vector<u8>&& bytes) {
            files[i].guid = clips[i];
            files[i].bytes = std::move(bytes);
            files[i].madeFor = madeFor;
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
    const ow::Guid opened = guid;
    const ow::Guid chosenSkin = cache.ChosenSkin(opened);
    if (ow::assetType(guid) == ow::AssetType::Skin) {
        if (chosenSkin != 0)
            open(chosenSkin);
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
        // The file of a model's finest level is that model.
        if (ow::isFinestLevel(guid))
            open(guid & ~ow::kFinestLevel);
        model = guid;
        if (catalog->UsesOf(model).empty())
            if (const auto place = cache.Skins().PlaceOf(model, chosenSkin)) {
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

    std::vector<std::string> issues;
    auto mesh = cache.Model(guid, bytes, &issues);
    if (!mesh || mesh->submeshes.empty()) {
        for (const std::string& issue : issues)
            std::fprintf(stderr, "[ow] '%s': %s\n", what.c_str(), issue.c_str());
        return fail("has no mesh that can be read");
    }
    const ow::Guid chosen = cache.ChosenLook(model);
    const Dress dress = chosen != 0                 ? Dress{chosen, true}
                        : entity && entity->look != 0 ? Dress{entity->look, true}
                                                      : DressOf(model, mesh->materialKeys, worn, cache);

    OwAssembly out;
    out.model = model;
    out.look = dress.look;
    if (worn.Skin() != 0 && worn(model) != model) {
        out.opened = opened;
        out.skin = worn.Skin();
        out.skinModel = worn(model);
    }
    OwPiece& body = out.pieces.emplace_back();
    body.cloth = ClothSettingsOf(*mesh, worn, cache);
    if (entity)
        body.ragdoll = entity->ragdoll;
    body.model = std::move(*mesh);
    Name(body, model, worn, cache.Names().get());
    PutOn(body, dress, worn, cache);
    if (catalog)
        body.animation =
            OwAnimation::Load(catalog->UsesOf(model), body.model.skeleton, cache, worn,
                              ClipsOf(model, *catalog, cache));
    if (body.animation) {
        const OwAssetCache::ClipLabels labels = cache.GetClipLabels();
        body.animation->SetGroupLabels(labels.partial, labels.additive);
    }
    if (entity) {
        Carry(out, ChildrenOf(*entity, menus, body), entity->children.size(), menus, worn, cache);
        Animate(out, cache);
    }
    for (const OwPiece& piece : out.pieces)
        for (const OwSurface& surface : piece.surfaces)
            for (const OwMap& map : surface.desc.maps)
                if (ow::assetType(map.texture) == ow::AssetType::LocalizedTexture)
                    out.locale = cache.Locale(map.texture);
    return out;
}

} // namespace whiteout::flakes::io
