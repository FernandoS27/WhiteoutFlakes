#include "io/d2r/d2r_unit_assembly.h"

#include "io/d2r/d2r_animation.h"
#include "io/d2r/d2r_asset_cache.h"
#include "io/d2r/d2r_model_adapter.h"
#include "io/d2r/d2r_paths.h"
#include "io/d2r/d2r_unit_layout.h"

#include <whiteout/models/d2r/model.h>
#include <whiteout/models/d2r/parser.h>
#include <whiteout/models/d2r/skeleton.h>
#include <whiteout/models/d2r/unit.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <unordered_set>

namespace whiteout::flakes::io {

namespace d2r = ::whiteout::models::d2r;

namespace {

using Layout = D2rUnitLayout;

// Scale, then rotation, then translation, for row vectors. The library's
// rotation matrix is written for column vectors, hence the transpose.
Matrix44f RowTrs(const Vector3f& scale, const Quaternion& rotation, const Vector3f& translation) {
    const Matrix44f r = Matrix44f::rotation(rotation).transpose();
    const f32 s[3] = {scale.x, scale.y, scale.z};
    Matrix44f m = Matrix44f::identity();
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            m.data[i][j] = s[i] * r.data[i][j];
    m.data[3][0] = translation.x;
    m.data[3][1] = translation.y;
    m.data[3][2] = translation.z;
    return m;
}

Matrix44f AttachMatrix(const d2r::AttachTransform& t) {
    return RowTrs(t.scale, d2r::attachRotation(t), t.translation);
}

Matrix44f EntityMatrix(const d2r::EntityTransform& t) {
    return RowTrs(t.scale, t.orientation, t.position);
}

// The effects a unit's clips spawn (`SpawnVFX`): one emitter an event, which
// the adapter fires as a playing clip passes it.
void AddTimelineEffects(const D2rAnimation& animation, D2rAssetCache& cache,
                        std::vector<D2rModelAdapter::Effect>& out) {
    d2r::Parser parser;
    for (const std::string& path : animation.TimelinesPaths()) {
        const auto bytes = cache.ReadBytes(path);
        if (!bytes)
            continue;
        const auto timelines = parser.parseTimelines(*bytes);
        if (!timelines)
            continue;
        for (const d2r::AnimationTimeline& t : timelines->timelines)
            for (const d2r::TimelineVfx& v : t.vfx) {
                if (v.file.empty())
                    continue;
                D2rModelAdapter::Effect fx;
                fx.path = v.file;
                fx.bone = v.bone;
                d2r::AttachTransform offset;
                offset.translation = v.translation;
                offset.rotation = v.rotation;
                fx.local = AttachMatrix(offset);
                fx.timeline = path + "|" + D2rGamePathKey(t.name);
                fx.eventMs = static_cast<i32>(std::lround(v.time * 1000.0f));
                fx.follows = v.attachToEntity;
                out.push_back(std::move(fx));
            }
    }
}

std::string StemOf(std::string_view path) {
    const usize slash = path.find_last_of("/\\");
    std::string_view name = slash == std::string_view::npos ? path : path.substr(slash + 1);
    if (const usize dot = name.rfind('.'); dot != std::string_view::npos)
        name = name.substr(0, dot);
    return std::string(name);
}

// §6 Q2: `lit` where the slot has it, else the first variant listed; an
// attachment slot the first listed. Among the variants that draw something
// first, so a stale reference does not undress the slot. A player is dressed
// as the classic game dresses one with nothing equipped: `lit`, and nothing
// in a slot that has none (items and skill states fill those).
i32 DefaultVariant(const Layout::Slot& slot, bool player) {
    if (player && std::none_of(slot.variants.begin(), slot.variants.end(),
                               [](const Layout::Variant& v) { return v.name == "lit"; }))
        return -1;
    for (const bool drawnOnly : {true, false}) {
        i32 first = -1;
        for (usize v = 0; v < slot.variants.size(); ++v) {
            if (drawnOnly && slot.variants[v].parts.empty() && slot.variants[v].effects.empty())
                continue;
            if (first < 0)
                first = static_cast<i32>(v);
            if (!slot.attachment && slot.variants[v].name == "lit")
                return static_cast<i32>(v);
        }
        if (first >= 0)
            return first;
    }
    return -1;
}

// What one assembly gathers: the adapter's parts and grafts, and the layout
// that says what each part is.
class Assembler {
public:
    Assembler(D2rAssetCache& cache, std::shared_ptr<const d2r::Skeleton> skeleton, Layout& layout)
        : cache_(cache), skeleton_(std::move(skeleton)), layout_(layout) {}

    /// One model entity's model; its part index, or -1 when not shipped.
    i32 AddModel(const d2r::ModelReference& ref, i32 graft, Layout::Part info) {
        auto model = cache_.UnitModel(ref.path);
        if (!model) {
            ++layout_.census.modelsMissing;
            return -1;
        }
        info.visibleLayers = ref.visibleLayers;
        parts_.push_back({ref.path, std::move(model), graft});
        layout_.parts.push_back(info);
        return static_cast<i32>(parts_.size() - 1);
    }

    /// A model entity with a target bone rides that bone, placed by its own
    /// transform; -1 for one without.
    i32 GraftOf(const d2r::Entity& e) {
        if (e.targetBone.empty())
            return -1;
        D2rModelAdapter::Graft graft;
        graft.bone = e.targetBone;
        if (e.transform)
            graft.transform = EntityMatrix(*e.transform);
        graft.name = StemOf(e.model ? e.model->path : e.name);
        grafts_.push_back(std::move(graft));
        return static_cast<i32>(grafts_.size() - 1);
    }

    /// An item's unit file on @p bone: its skeleton grafted there with
    /// @p transform, and its models bound to it. The parts it added.
    std::vector<u32> AttachItem(const d2r::UnitDefinition& item, std::string_view itemPath,
                                const std::string& bone, const Matrix44f& transform,
                                Layout::Part info) {
        // D2R matches attach bones exactly; counted here, resolved by the adapter.
        if (skeleton_ && !bone.empty() && !skeleton_->find(bone)) {
            if (skeleton_->findIgnoringCase(bone))
                ++layout_.census.attachBonesByCase;
            else
                ++layout_.census.attachBonesMissing;
        }
        D2rModelAdapter::Graft graft;
        graft.bone = bone;
        graft.transform = transform;
        graft.name = StemOf(itemPath);
        // 433 of 508 items have a skeleton of their own (most share
        // `dropped_items.skeleton`); the rest ride their model's.
        if (!item.skeletonPath.empty())
            graft.skeleton = cache_.Skeleton(item.skeletonPath);
        const i32 g = static_cast<i32>(grafts_.size());
        grafts_.push_back(std::move(graft));
        std::vector<u32> added;
        for (const d2r::Entity& e : item.entities)
            if (e.model)
                if (const i32 p = AddModel(*e.model, g, info); p >= 0)
                    added.push_back(static_cast<u32>(p));
        if (added.empty()) {
            grafts_.pop_back();
            return added;
        }
        // A weapon's glow: an object effect over the item's model, on its graft.
        for (const d2r::Entity& e : item.entities)
            AddEffects(e, g);
        return added;
    }

    /// The effects entity @p e plays, on @p graft (-1 the unit's own).
    void AddEffects(const d2r::Entity& e, i32 graft) {
        for (const auto* ref : {e.vfx ? &*e.vfx : nullptr, e.objectEffect ? &*e.objectEffect : nullptr}) {
            if (!ref)
                continue;
            D2rModelAdapter::Effect fx;
            fx.path = ref->path;
            fx.bone = e.targetBone;
            fx.graft = graft;
            if (e.transform)
                fx.local = EntityMatrix(*e.transform);
            if (ref == (e.objectEffect ? &*e.objectEffect : nullptr) && e.model)
                for (usize p = 0; p < parts_.size(); ++p)
                    if (parts_[p].graft == graft && parts_[p].path == e.model->path) {
                        fx.part = static_cast<i32>(p);
                        break;
                    }
            effects_.push_back(std::move(fx));
        }
    }
    std::vector<D2rModelAdapter::Effect> TakeEffects() {
        return std::move(effects_);
    }
    usize EffectCount() const {
        return effects_.size();
    }

    std::vector<D2rModelAdapter::Part> TakeParts() {
        return std::move(parts_);
    }
    std::vector<D2rModelAdapter::Graft> TakeGrafts() {
        return std::move(grafts_);
    }
    bool Empty() const {
        return parts_.empty();
    }

private:
    D2rAssetCache& cache_;
    std::shared_ptr<const d2r::Skeleton> skeleton_;
    Layout& layout_;
    std::vector<D2rModelAdapter::Part> parts_;
    std::vector<D2rModelAdapter::Graft> grafts_;
    std::vector<D2rModelAdapter::Effect> effects_;
};

} // namespace

bool LooksLikeD2rUnit(std::span<const u8> bytes) {
    // JSON first: every model of every format that reaches the test would
    // otherwise be searched end to end for the type string.
    usize i = 0;
    if (bytes.size() >= 3 && bytes[0] == 0xEF && bytes[1] == 0xBB && bytes[2] == 0xBF)
        i = 3;
    while (i < bytes.size() &&
           (bytes[i] == ' ' || bytes[i] == '\t' || bytes[i] == '\r' || bytes[i] == '\n'))
        ++i;
    return i < bytes.size() && bytes[i] == '{' && d2r::Parser::detect(bytes) == d2r::FileKind::Unit;
}

std::optional<i32> D2rPlayerClassOf(std::string_view unitPath) {
    const std::string key = D2rGamePathKey(unitPath);
    const usize slash = key.find_last_of('/');
    if (slash == std::string::npos)
        return std::nullopt;
    const std::string_view folder = std::string_view(key).substr(0, slash);
    if (folder != "player" && (folder.size() < 7 || folder.substr(folder.size() - 7) != "/player"))
        return std::nullopt;
    static constexpr std::pair<std::string_view, d2r::PlayerClass> kClasses[] = {
        {"amazon", d2r::PlayerClass::Amazon},           {"sorceress", d2r::PlayerClass::Sorceress},
        {"necromancer", d2r::PlayerClass::Necromancer}, {"paladin", d2r::PlayerClass::Paladin},
        {"barbarian", d2r::PlayerClass::Barbarian},     {"druid", d2r::PlayerClass::Druid},
        {"assassin", d2r::PlayerClass::Assassin},       {"warlock", d2r::PlayerClass::Warlock},
    };
    const std::string stem = StemOf(key);
    for (const auto& [name, cls] : kClasses)
        if (stem == name)
            return static_cast<i32>(cls);
    return std::nullopt;
}

std::optional<std::string> D2rUnitForMonster(D2rAssetCache& cache, std::string_view name) {
    const d2r::MonsterAliases* monsters = cache.Monsters();
    if (!monsters)
        return std::nullopt;
    const std::optional<std::string> unit = monsters->unitFor(name);
    if (!unit)
        return std::nullopt;
    for (const char* folder : {"enemy", "npc", "player"}) {
        const std::string path = std::string("data/hd/character/") + folder + "/" + *unit + ".json";
        if (const auto bytes = cache.ReadBytes(path); bytes && !bytes->empty())
            return path;
    }
    return std::nullopt;
}

std::vector<std::string> D2rItemUnitPaths(std::span<const std::string> listing) {
    constexpr std::string_view kItems = "data/hd/items/";
    constexpr std::string_view kJson = ".json";
    std::unordered_set<std::string> jsons;
    for (const std::string& path : listing) {
        std::string key = D2rGamePathKey(path);
        if (key.size() > kItems.size() + kJson.size() &&
            key.compare(0, kItems.size(), kItems) == 0 &&
            key.compare(key.size() - kJson.size(), kJson.size(), kJson) == 0)
            jsons.insert(std::move(key));
    }
    std::vector<std::string> out;
    for (const std::string& key : jsons) {
        const std::string_view rest = std::string_view(key).substr(kItems.size());
        if (rest.rfind("dropped_items/", 0) == 0 || std::count(rest.begin(), rest.end(), '/') < 2)
            continue;
        if (jsons.count(key.substr(0, key.rfind('/')) + std::string(kJson)))
            continue;
        out.push_back(key);
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::shared_ptr<D2rModelAdapter> AssembleD2rUnit(std::string_view path, std::span<const u8> bytes,
                                                 D2rAssetCache& cache,
                                                 const D2rPlayerItems& items) {
    d2r::Parser parser;
    const std::optional<d2r::UnitDefinition> parsed = parser.parseUnit(bytes);
    if (!parsed) {
        std::fprintf(stderr, "[d2r] '%.*s' is not a readable unit file\n",
                     static_cast<int>(path.size()), path.data());
        for (const std::string& issue : parser.getIssues())
            std::fprintf(stderr, "[d2r]   %s\n", issue.c_str());
        return nullptr;
    }
    const d2r::UnitDefinition& unit = *parsed;
    auto layout = std::make_shared<Layout>();
    layout->unitKey = D2rGamePathKey(path);
    layout->name = unit.name.empty() ? StemOf(path) : unit.name;
    layout->playerClass = D2rPlayerClassOf(path);

    std::shared_ptr<const d2r::Skeleton> skeleton;
    if (!unit.skeletonPath.empty())
        skeleton = cache.Skeleton(unit.skeletonPath);
    Assembler assembler(cache, skeleton, *layout);

    for (const d2r::Entity* e : unit.baseModels())
        assembler.AddModel(*e->model, assembler.GraftOf(*e), {});

    // A slot's entities, effect-only ones too: they play with their variant.
    std::vector<std::string> slotNames;
    for (const d2r::Entity& e : unit.entities)
        if (!e.slot.empty() && (e.model || e.attachment || e.vfx || e.objectEffect) &&
            std::find(slotNames.begin(), slotNames.end(), e.slot) == slotNames.end())
            slotNames.push_back(e.slot);
    for (const std::string& slotName : slotNames) {
        Layout::Slot slot;
        slot.name = slotName;
        const i32 s = static_cast<i32>(layout->slots.size());
        const std::optional<i32> location = d2r::slotLocation(slotName);
        for (const d2r::Entity& entity : unit.entities) {
            const d2r::Entity* e = &entity;
            if (e->slot != slotName || (!e->model && !e->attachment && !e->vfx && !e->objectEffect))
                continue;
            const usize firstEffect = assembler.EffectCount();
            // Entities naming one variant are one variant: Izual's torso is
            // five models, all `lit`.
            auto found =
                std::find_if(slot.variants.begin(), slot.variants.end(),
                             [&](const Layout::Variant& v) { return v.name == e->variant; });
            if (found == slot.variants.end()) {
                slot.variants.push_back({});
                slot.variants.back().name = e->variant;
                found = slot.variants.end() - 1;
            }
            Layout::Variant& variant = *found;
            Layout::Part info;
            info.slot = s;
            info.variant = static_cast<i32>(found - slot.variants.begin());
            if (e->model) {
                info.kind = Layout::PartKind::Variant;
                if (const i32 p = assembler.AddModel(*e->model, assembler.GraftOf(*e), info);
                    p >= 0)
                    variant.parts.push_back(static_cast<u32>(p));
            }
            if (e->attachment) {
                const d2r::Attachment& a = *e->attachment;
                slot.attachment = true;
                variant.itemPath = a.itemPath;
                // An empty override takes the slot's default bone (0x141728940).
                std::string bone = a.bone;
                if (bone.empty() && location)
                    bone = std::string(d2r::defaultAttachBone(*location));
                info.kind = Layout::PartKind::Item;
                if (const auto item = cache.Unit(a.itemPath)) {
                    // Monsters have no class: an item's default layer change.
                    info.layerChange = item->layerChange;
                    const Matrix44f transform =
                        a.transform ? AttachMatrix(*a.transform) : Matrix44f::identity();
                    for (const u32 p :
                         assembler.AttachItem(*item, a.itemPath, bone, transform, info))
                        variant.parts.push_back(p);
                } else {
                    ++layout->census.itemsMissing;
                }
            }
            assembler.AddEffects(*e, -1);
            for (usize fx = firstEffect; fx < assembler.EffectCount(); ++fx)
                variant.effects.push_back(static_cast<u32>(fx));
        }
        if (slot.variants.empty())
            continue;
        const bool player = layout->playerClass.has_value();
        slot.defaultVariant = DefaultVariant(slot, player);
        slot.canBeEmpty = slot.attachment || slot.defaultVariant < 0;
        layout->slots.push_back(std::move(slot));
    }

    // A player carries what the host chose (§6 Q5), on the location's bone.
    // Its transform is the item's for this class, else the unit's for the
    // location, else none: alternatives, never composed (sub_1405567B0).
    if (layout->playerClass) {
        const i32 cls = *layout->playerClass;
        for (const auto& [location, itemPath] : items) {
            if (itemPath.empty())
                continue;
            const auto item = cache.Unit(itemPath);
            if (!item) {
                ++layout->census.itemsMissing;
                continue;
            }
            Matrix44f transform = Matrix44f::identity();
            if (const auto it = item->classAttachTransforms.find(cls);
                it != item->classAttachTransforms.end())
                transform = AttachMatrix(it->second);
            else if (const auto dt = unit.defaultAttachTransforms.find(location);
                     dt != unit.defaultAttachTransforms.end())
                transform = AttachMatrix(dt->second);
            Layout::Part info;
            info.kind = Layout::PartKind::Item;
            info.location = location;
            info.layerChange = item->layerChangeFor(cls);
            if (!assembler
                     .AttachItem(*item, itemPath, std::string(d2r::defaultAttachBone(location)),
                                 transform, info)
                     .empty())
                layout->playerItems[location] = D2rGamePathKey(itemPath);
        }
    }

    // The unit's own effects, once its models are in (an object effect names
    // one); a slot's went in with their variant.
    for (const d2r::Entity& e : unit.entities)
        if (e.slot.empty())
            assembler.AddEffects(e, -1);

    // Most objects, items and missiles have no skeleton to load: their models
    // stand on their own bones. Most missiles have no model either, only effects.
    if (assembler.Empty() && assembler.EffectCount() == 0) {
        std::fprintf(stderr, "[d2r] '%s': nothing to draw (it has no model or effect that is shipped)\n",
                     layout->name.c_str());
        return nullptr;
    }

    const d2r::EntityTransform* root = unit.rootTransform();
    auto adapter =
        std::make_shared<D2rModelAdapter>(assembler.TakeParts(), skeleton, assembler.TakeGrafts(),
                                          root ? EntityMatrix(*root) : Matrix44f::identity());
    const Layout::Census& census = layout->census;
    std::fprintf(
        stderr,
        "[d2r] '%s': %zu parts over %zu slots, %zu grafts; not shipped: %u models, %u items; "
        "attach bones by case %u, missing %u; mesh bones bound to root %u\n",
        layout->name.c_str(), adapter->Parts().size(), layout->slots.size(),
        adapter->Grafts().size(), census.modelsMissing, census.itemsMissing,
        census.attachBonesByCase, census.attachBonesMissing, adapter->BonesBoundToRoot());
    const bool player = layout->playerClass.has_value();
    adapter->SetUnitLayout(std::move(layout));
    adapter->LoadHairTables(cache);
    if (player)
        adapter->LoadItemColours(cache);
    // What it plays: its state machine's states, on its own skeleton, and the
    // effects its clips spawn.
    std::vector<D2rModelAdapter::Effect> effects = assembler.TakeEffects();
    auto animation = skeleton ? D2rAnimation::Load(unit, *skeleton, cache) : nullptr;
    if (animation)
        AddTimelineEffects(*animation, cache, effects);
    adapter->SetEffects(std::move(effects));
    if (animation)
        adapter->SetAnimation(std::move(animation), *skeleton);
    return adapter;
}

} // namespace whiteout::flakes::io
