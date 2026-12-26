#include "io/d4/d4_wem_export.h"

#include "io/d4/d4_asset_cache.h"
#include "io/d4/d4_model_adapter.h"
#include "io/d4/d4_names.h"
#include "io/d4/d4_player.h"
#include "io/d4/d4_wem_body.h"
#include "io/d4/d4_wem_maps.h"
#include "io/wem/adapter_wem_export.h"
#include "io/wem/wem_export.h"
#include "renderer/effects/d4_effect_player.h"
#include "renderer/particle/d4/d4_material_anim.h"
#include "renderer/profiles/diablo4/d4_surface_table.h"
#include "renderer/profiles/diablo4/diablo4_profile.h"
#include "whiteout/flakes/content_provider.h"

#include <whiteout/models/wem/diagnostics.h>
#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/materials/features.h>
#include <whiteout/models/wem/retarget.h>
#include <whiteout/sno/d4/appearance.h>
#include <whiteout/sno/d4/game.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <map>
#include <memory>
#include <numeric>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <tuple>
#include <unordered_map>
#include <vector>

namespace whiteout::flakes::io {

namespace {

namespace wem = ::whiteout::models::wem;
namespace tx = ::whiteout::textures;
namespace d4p = ::whiteout::flakes::renderer::profiles::diablo4;
using renderer::model::MeshData;
using renderer::model::SkinWeightData;
using namespace d4_export;
namespace shared = adapter_export;

// GetMeshes' baked record (DescribeD4Vertex).
struct BakedVertex {
    Vector3f position;
    Vector3f normal;
    Vector2f uv;
    Vector4f tangent;
    Vector2f uv1;
    std::array<u8, 4> color;
};
static_assert(sizeof(BakedVertex) == 60, "DescribeD4Vertex is 60 bytes");

// ---------------------------------------------------------------------------
// Nodes
// ---------------------------------------------------------------------------

/// @p adapter's nodes after those of @p out, a bone named by its hash; its
/// first one's place. An item's root is @p item, on node @p at, and its bones
/// are named after it. @p place is its model space in the document's.
u32 AddNodes(D4ModelAdapter& adapter, std::vector<shared::Node>& out, std::set<std::string>& used,
             const std::string& item = {}, i32 at = -1, const Matrix44f& place = Matrix44f::identity()) {
    const i32 first = static_cast<i32>(out.size());
    const std::vector<i32> parents = adapter.GetSkeleton().nodeParents;
    const auto& bones = adapter.Appearance().skeleton.bones;
    const std::string root = shared::UniqueName(item.empty() ? "root" : item, used);
    for (usize n = 0; n < adapter.NodeCount(); ++n) {
        std::string name = root;
        if (n > 0 && n - 1 < bones.size()) {
            char bone[24];
            std::snprintf(bone, sizeof(bone), "bone_%08x", bones[n - 1].hash);
            name = shared::UniqueName(item.empty() ? bone : root + "_" + bone, used);
        }
        const i32 parent = n < parents.size() ? parents[n] : -1;
        out.push_back({std::move(name), parent >= 0 ? first + parent : at, n, adapter.RestWorld(n) * place});
    }
    return static_cast<u32>(first);
}

/// The actor's hardpoints on @p model's nodes, by the names that are known.
void AddHardpoints(const D4ModelAdapter& adapter, std::set<std::string>& used, wem::Model& model) {
    for (const sno::d4::Hardpoint& point : adapter.Appearance().skeleton.hardpoints) {
        i32 node = 0;
        Matrix44f offset;
        if (!adapter.Hardpoint(point.hash, node, offset))
            continue;
        std::string name(D4HardpointName(point.hash));
        if (name.empty())
            continue; // A hash no one can ask for.
        const u32 at = shared::AddPoint(model, shared::UniqueName(std::move(name), used), static_cast<u32>(node), offset);
        model.nodes.nodes[at].native.set(kD4HardpointKey, static_cast<i64>(point.hash));
    }
}

// ---------------------------------------------------------------------------
// Pieces
// ---------------------------------------------------------------------------

/// One model of the document: the actor, or an item that hangs off it.
struct Piece {
    D4ModelAdapter* adapter = nullptr;
    std::unique_ptr<d4p::D4SurfaceTable> surfaces;
    std::vector<u8> shown; ///< by geoset
    std::vector<renderer::model::TextureData> textures;
    std::string item;                         ///< An item's name; empty for the actor
    u32 firstNode = 0;                        ///< Its root in the tree
    Matrix44f place = Matrix44f::identity();  ///< Its model space in the document's, at bind

    explicit Piece(D4ModelAdapter& model) : adapter(&model), surfaces(d4p::BuildD4SurfaceTable(model)),
                                            shown(model.Geosets().size(), 0), textures(model.GetTextures()) {
        // What draws: a mesh family's surface. Held-back sub-objects, shadow
        // proxies, particle programs and the druid's discarded forms do not.
        for (usize g = 0; g < shown.size(); ++g) {
            const d4p::D4Surface* surface = surfaces->Surface(static_cast<u32>(g));
            shown[g] = surface && surface->family != d4p::D4Family::NotDrawn && !surface->moduleOnly ? 1 : 0;
        }
    }
    bool Shows() const {
        return std::any_of(shown.begin(), shown.end(), [](u8 s) { return s != 0; });
    }
};

/// How far @p m lands from a transform on the axes, which cannot always hold it.
f32 ShearOf(const Matrix44f& m) {
    const Matrix44f back = wem::ToMatrix(wem::FromMatrix(m));
    f32 residual = 0.0f;
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c)
            residual = std::max(residual, std::fabs(back.data[r][c] - m.data[r][c]));
    return residual;
}

/// A model that hangs off the body.
struct Hanging {
    D4ModelAdapter::ActorPayload actor;
    std::string name;
    i32 node = 0;
    Matrix44f offset = Matrix44f::identity(); ///< inside the node's world
    bool effect = false; ///< The creation's, and not in a hand.
};

/// The actors the body's creation makes and leaves standing: a shaman's staff,
/// a wagon's load. What it plays for a time is an effect.
class CreatedActors final : public renderer::effects::D4EffectHost {
public:
    explicit CreatedActors(const D4ModelAdapter& body) : body_(body) {
        // Whatever starts a moment late is there by now.
        constexpr f32 kSettled = 1.0f;
        renderer::effects::D4EffectPlayer player;
        player.Bind(body.Effects(), 0);
        if (player.Empty())
            return;
        player.PlayEvents(body.CreateEvents(), false, *this);
        for (const i32 group : body.LookGroups())
            player.PlayGroup(group, *this);
        player.Tick(kSettled, *this);
    }
    std::vector<Hanging> Take(const std::vector<shared::Node>& nodes) {
        std::vector<Hanging> out;
        for (auto& [object, made] : made_) {
            if (made.second) { // Placed once: it stays where the bind has it.
                made.first.offset = made.first.offset * nodes[static_cast<usize>(made.first.node)].rest *
                                    Matrix44f::inverse(nodes[0].rest);
                made.first.node = 0;
            }
            out.push_back(std::move(made.first));
        }
        return out;
    }

    u32 Start(const renderer::effects::D4EffectSpawn& s) override {
        if (s.event->kind != D4EffectKind::Actor || s.event->duration > 0.0f || s.event->life > 0.0f)
            return 0;
        Hanging hung;
        hung.actor = {s.event->sno, s.event->lookHash, body_.PayloadState(*s.event)};
        hung.effect = true;
        i32 node = -1;
        Matrix44f place = Matrix44f::identity();
        body_.AttachPoint(s.link, node, place);
        hung.node = std::max(node, 0);
        hung.offset = Matrix44f::scaling({s.scale, s.scale, s.scale}) * s.offset * place;
        if (const sno::TocEntry* entry = body_.SharedGame() ? body_.SharedGame()->find(s.event->sno) : nullptr)
            hung.name = entry->name;
        made_.emplace(++last_, std::pair(std::move(hung), s.detached));
        return last_;
    }
    void Outro(u32 object) override {
        made_.erase(object);
    }
    void Remove(u32 object) override {
        made_.erase(object);
    }
    void Detach(u32) override {}
    bool Alive(u32 object) override {
        return made_.contains(object);
    }

private:
    const D4ModelAdapter& body_;
    std::map<u32, std::pair<Hanging, bool>> made_; ///< And whether it was placed once.
    u32 last_ = 0;
};

/// The items on the body as the view hangs them (ModelLoader::SpawnD4EffectActor),
/// each read once however many hands hold it. @p read keeps them.
void AddItems(const D4ModelAdapter& body, IContentProvider* provider, std::vector<shared::Node>& nodes,
              std::set<std::string>& used,
              std::map<D4ModelAdapter::ActorPayload, std::shared_ptr<D4ModelAdapter>>& read,
              std::vector<Piece>& pieces, wem::Diagnostics& diagnostics) {
    D4AssetCache cache(provider);
    std::vector<Hanging> hangings;
    for (const D4ModelAdapter::Attachment& at : body.Attachments())
        hangings.push_back({{at.actor}, D4ArmName(at.arm), at.node, at.offset});
    for (Hanging& made : CreatedActors(body).Take(nodes))
        hangings.push_back(std::move(made));
    u32 moving = 0;
    for (const Hanging& at : hangings) {
        const std::string item = "item_" + at.name;
        auto found = read.find(at.actor);
        if (found == read.end())
            found = read.emplace(at.actor,
                                 at.effect ? D4ModelAdapter::LoadPayload(body.SharedGame(), at.actor, cache)
                                           : D4ModelAdapter::LoadActor(body.SharedGame(), at.actor.snoId, cache, {}))
                        .first;
        if (!found->second) {
            diagnostics.warn(wem::DiagCode::Unspecified,
                             item + " (actor " + std::to_string(at.actor.snoId) + ") does not read");
            continue;
        }
        D4ModelAdapter& model = *found->second;
        Piece piece(model);
        // Of what the creation makes, the glows and mists are effects.
        for (usize g = 0; at.effect && g < piece.shown.size(); ++g)
            if (piece.shown[g] && piece.surfaces->Surface(static_cast<u32>(g))->family == d4p::D4Family::Vfx)
                piece.shown[g] = 0;
        if (!piece.Shows())
            continue;
        piece.item = item;
        const i32 hand = static_cast<i32>(at.node);
        const Matrix44f place = at.offset * nodes[static_cast<usize>(hand)].rest;
        piece.firstNode = AddNodes(model, nodes, used, item, hand, place);
        if (const f32 shear = ShearOf(model.RestWorld(0) * at.offset); shear > 1e-4f)
            diagnostics.warn(wem::DiagCode::LossyKindConversion,
                             item + " hangs by a sheared offset, off by " + std::to_string(shear) + " on the axes");
        moving += model.Animation() != nullptr;
        pieces.push_back(std::move(piece));
    }
    if (moving != 0)
        diagnostics.info(wem::DiagCode::FeatureDropped,
                         std::to_string(moving) + " item(s) play clips of their own, exported at rest");
}

// ---------------------------------------------------------------------------
// Materials
// ---------------------------------------------------------------------------

/// The layered and VFX programs number their maps their own way
/// (d4_layered.slang, d4_vfx.slang): the first layer's colour and the mesh's
/// normal, and the VFX colour.
constexpr u32 kLayeredColor = 4;
constexpr u32 kLayeredNormal = 1;
constexpr u32 kVfxColor = 0;
/// The maps one ORM packs.
constexpr u32 kPackedMaps[] = {d4p::kD4Roughness, d4p::kD4Metal, d4p::kD4Ao};

struct MaterialTable {
    wem::ProfileMaterialSet set;
    /// (model, material, dye) -> slot
    std::map<std::tuple<const D4ModelAdapter*, i32, i32>, u32> slotOf;
    std::unordered_map<std::string, u32> textureOf; ///< storage path -> document texture
    std::set<std::string> names;
    std::set<std::string> composedNames;
    u32 composed = 0;
    u32 glowing = 0;
    u32 layered = 0;
    u32 vfx = 0;
    u32 shifted = 0;
    u32 worldDyed = 0;
    u32 unsharedUv = 0;
    u32 sharedTexels = 0;
    u32 unread = 0;
    u32 still = 0;
};

/// How far a second the map of @p entry's slot @p slot scrolls, where that is
/// all it does and always at one rate; none for a map that does not move so.
std::optional<Vector2f> ScrollOf(const D4ModelAdapter::MaterialEntry& entry, i32 slot) {
    namespace pd4 = renderer::particle::d4;
    if (!entry.anim || slot < 0)
        return std::nullopt;
    // Watched a while: what makes it move may follow a curve or a random draw.
    constexpr f32 kStep = 1.0f / 30.0f;
    constexpr u32 kSteps = 90;
    pd4::EvalCtx c;
    c.looped = entry.anim->looped;
    c.period = entry.anim->duration;
    pd4::MaterialAnim run(entry.anim, 0, &c);
    std::array<f32, 6> was{};
    std::vector<Vector2f> moved;
    for (u32 i = 0; i <= kSteps; ++i) {
        c.time = static_cast<f32>(i) * kStep;
        if (i != 0)
            run.Step(kStep, c.time, &c);
        run.Evaluate(c);
        const pd4::MaterialMotion::Texture* at = run.Motion() ? run.Motion()->TextureAt(slot) : nullptr;
        if (!at)
            return std::nullopt;
        if (i != 0) {
            for (const usize fixed : {0, 1, 3, 4})
                if (std::fabs(at->rows[fixed] - was[fixed]) > 1e-4f)
                    return std::nullopt;
            moved.push_back({at->rows[2] - was[2], at->rows[5] - was[5]});
        }
        was = at->rows;
    }
    // Its place comes back by a whole number of tiles now and then.
    std::vector<Vector2f> sorted = moved;
    std::nth_element(sorted.begin(), sorted.begin() + sorted.size() / 2, sorted.end(),
                     [](const Vector2f& a, const Vector2f& b) { return a.x + a.y < b.x + b.y; });
    const Vector2f step = sorted[sorted.size() / 2];
    const auto even = std::count_if(moved.begin(), moved.end(), [&](const Vector2f& m) {
        return std::fabs(m.x - step.x) < 1e-4f && std::fabs(m.y - step.y) < 1e-4f;
    });
    if (static_cast<usize>(even) * 10 < moved.size() * 8 || (step.x == 0.0f && step.y == 0.0f))
        return std::nullopt;
    return Vector2f{step.x / kStep, step.y / kStep};
}

u32 TextureFor(i32 index, wem::ColorSpace space, const std::vector<renderer::model::TextureData>& textures,
               MaterialTable& table, wem::Document& document) {
    if (index < 0 || static_cast<usize>(index) >= textures.size())
        return wem::kInvalidIndex;
    // The storage path GetTextures names it by: what the export's provider reads.
    const std::string& path = textures[static_cast<usize>(index)].sharedKey;
    const auto [found, fresh] = table.textureOf.emplace(path, static_cast<u32>(document.textures.size()));
    if (fresh) {
        wem::TextureRef ref;
        ref.key = wem::TexturePath{path};
        ref.path = path;
        ref.declaredSpace = space;
        document.textures.push_back(std::move(ref));
    }
    return found->second;
}

/// A composed map as a document texture no file holds, its pixels in @p media.
u32 AddComposed(tx::Texture pixels, const std::string& name, wem::ColorSpace space, MaterialTable& table,
                wem::Document& document, std::map<u32, tx::Texture>& media) {
    wem::TextureRef ref;
    ref.path = shared::UniqueName(name, table.composedNames) + ".png";
    ref.declaredSpace = space;
    const u32 index = static_cast<u32>(document.textures.size());
    document.textures.push_back(std::move(ref));
    media.insert_or_assign(index, std::move(pixels));
    ++table.composed;
    return index;
}

/// The game's blend, by its factors (d4_material_block.h's enums), as the
/// nearest WEM mode.
wem::BlendMode BlendOf(const d4p::D4Blend& blend) {
    constexpr u8 kOne = 2, kSrcColor = 3, kSrcAlpha = 5, kInvSrcAlpha = 6, kDestColor = 7;
    if (!blend.enable)
        return wem::BlendMode::AlphaBlend;
    if (blend.dst == kOne)
        return blend.src == kSrcAlpha ? wem::BlendMode::AdditiveAlpha : wem::BlendMode::Additive;
    if (blend.dst == kInvSrcAlpha)
        return blend.src == kOne ? wem::BlendMode::PremultipliedAlpha : wem::BlendMode::AlphaBlend;
    if (blend.src == kDestColor && blend.dst == kSrcColor)
        return wem::BlendMode::Modulate2x;
    if (blend.src <= 1 && blend.dst == kSrcColor)
        return wem::BlendMode::Modulate;
    return wem::BlendMode::AlphaBlend;
}

/// A geoset's material and dye: what one slot stands for.
std::tuple<const D4ModelAdapter*, i32, i32> SlotKey(const Piece& piece, usize g) {
    const D4ModelAdapter::Geoset& geoset = piece.adapter->Geosets()[g];
    const bool dyed = piece.surfaces->AppearanceOf(*piece.surfaces->Surface(static_cast<u32>(g))).On();
    return {piece.adapter, geoset.material, dyed ? geoset.dye : -1};
}

/// All that @p piece draws with geoset @p g's material, laid out on the maps
/// composed for it: as its albedo is.
UvRaster RasterOf(const Piece& piece, usize g, std::span<const MeshData> meshes, const wem::Matrix3x2f& toMap) {
    std::vector<UvCorner> corners;
    for (usize other = 0; other < piece.shown.size() && other < meshes.size(); ++other) {
        const MeshData& mesh = meshes[other];
        if (!piece.shown[other] || SlotKey(piece, other) != SlotKey(piece, g) || mesh.baked.stride != sizeof(BakedVertex))
            continue;
        const usize count = mesh.baked.data.size() / sizeof(BakedVertex);
        for (usize i = 0; i + 2 < mesh.indices.size(); i += 3) {
            if (mesh.indices[i] >= count || mesh.indices[i + 1] >= count || mesh.indices[i + 2] >= count)
                continue;
            for (usize c = 0; c < 3; ++c) {
                BakedVertex v;
                std::memcpy(&v, mesh.baked.data.data() + mesh.indices[i + c] * sizeof(v), sizeof(v));
                corners.push_back({v.uv, v.uv1, v.normal, v.tangent});
            }
        }
    }
    return UvRaster(corners, toMap);
}

/// @p uv repeated @p x by @p y times as often.
wem::Matrix3x2f Tiled(wem::Matrix3x2f uv, f32 x, f32 y) {
    for (int c = 0; c < 3; ++c) {
        uv.m[0][c] *= x;
        uv.m[1][c] *= y;
    }
    return uv;
}

/// The slot geoset @p g of @p piece draws with, its material made on first use
/// from the surface the viewer draws it with. One material (and dye) is one slot.
/// @p recolouredOnly composes no map that only packs the game's.
u32 SlotFor(const Piece& piece, usize g, std::span<const MeshData> meshes, MapCache& maps, MaterialTable& table,
            wem::Model& model, wem::Document& document, std::map<u32, tx::Texture>* media, bool recolouredOnly) {
    const D4ModelAdapter& adapter = *piece.adapter;
    const d4p::D4Surface& surface = *piece.surfaces->Surface(static_cast<u32>(g));
    const d4p::D4ActorAppearance& dye = piece.surfaces->AppearanceOf(surface);
    const std::vector<renderer::model::TextureData>& textures = piece.textures;
    const Composer composer{textures, maps};
    const std::tuple<const D4ModelAdapter*, i32, i32> key = SlotKey(piece, g);
    if (const auto found = table.slotOf.find(key); found != table.slotOf.end())
        return found->second;
    const D4ModelAdapter::MaterialEntry* entry = adapter.MaterialOf(g);
    std::string name = entry && !entry->name.empty() ? entry->name : "d4_material";
    if (const i32 dyed = std::get<2>(key); dyed >= 0)
        name += "_dye" + std::to_string(adapter.Dyes()[static_cast<usize>(dyed)].snoId);

    wem::Material material;
    material.name = shared::UniqueName(name, table.names);
    wem::CommonMaterial& common = material.InitCommon();
    common.body = wem::PbrDeferredBody{};
    wem::PbrDeferredBody& body = *common.pbr();
    const auto bindMap = [&](wem::PbrSlot slot, const MapRef& ref, wem::ColorSpace space) {
        const u32 texture = TextureFor(ref.texture, space, textures, table, document);
        if (texture == wem::kInvalidIndex)
            return false;
        wem::TextureInput input;
        input.texture = texture;
        input.colorSpace = space;
        input.uvTransform = ref.uv;
        body.set(slot, input);
        return true;
    };
    const auto bindComposed = [&](wem::PbrSlot slot, tx::Texture pixels, const char* suffix, wem::ColorSpace space,
                                  const wem::Matrix3x2f& uv) {
        if (slot == wem::PbrSlot::Normal) {
            pixels.setKind(tx::TextureKind::Normal);
        } else if (slot == wem::PbrSlot::Orm) {
            pixels.setKind(tx::TextureKind::Multikind);
            pixels.setChannelKind(tx::Channel::R, tx::TextureKind::AmbientOcclusion);
            pixels.setChannelKind(tx::Channel::G, tx::TextureKind::Roughness);
            pixels.setChannelKind(tx::Channel::B, tx::TextureKind::Metalness);
            pixels.setChannelKind(tx::Channel::A, tx::TextureKind::AlphaMask);
        }
        wem::TextureInput input;
        input.texture = AddComposed(std::move(pixels), material.name + suffix, space, table, document, *media);
        input.colorSpace = space;
        input.uvTransform = uv;
        body.set(slot, input);
    };
    const auto dropSlots = [&](std::initializer_list<wem::PbrSlot> slots) {
        std::erase_if(body.slots, [&](const auto& entry) {
            return std::find(slots.begin(), slots.end(), entry.first) != slots.end();
        });
    };
    // What a program makes of its maps, over the maps themselves.
    const auto take = [&](ComposedMaps composed, const wem::Matrix3x2f& uv) {
        if (composed.albedo) {
            bindComposed(wem::PbrSlot::BaseColor, std::move(*composed.albedo), "_albedo", wem::ColorSpace::Srgb, uv);
            body.baseColorFactor = {1.0f, 1.0f, 1.0f, 1.0f};
        }
        if (composed.orm) {
            dropSlots({wem::PbrSlot::Roughness, wem::PbrSlot::Metallic, wem::PbrSlot::AmbientOcclusion});
            bindComposed(wem::PbrSlot::Orm, std::move(*composed.orm), "_orm", wem::ColorSpace::Linear, uv);
            body.roughnessFactor = 1.0f;
            body.metallicFactor = 1.0f;
        }
        if (composed.normal)
            bindComposed(wem::PbrSlot::Normal, std::move(*composed.normal), "_normal", wem::ColorSpace::Linear, uv);
        if (composed.glow) {
            bindComposed(wem::PbrSlot::Emissive, std::move(*composed.glow), "_emissive", wem::ColorSpace::Srgb, uv);
            body.emissiveFactor = {composed.glowScale, composed.glowScale, composed.glowScale};
        }
    };
    const auto rasterOf = [&](const wem::Matrix3x2f& toMap) {
        UvRaster raster = RasterOf(piece, g, meshes, toMap);
        table.sharedTexels += raster.shared() > 0.05f ? 1u : 0u;
        return raster;
    };

    // Skin, hair and eyes: their colours are the program's, not a map's.
    std::optional<ComposedBody> own = media && entry ? ComposeBody(adapter, *entry, maps) : std::nullopt;
    const d4p::D4MaterialData& data = surface.data;
    std::optional<Vector2f> scroll;
    common.cull = surface.twoSided ? wem::CullMode::None : wem::CullMode::Back;
    switch (surface.family) {
    case d4p::D4Family::Actor:
    case d4p::D4Family::Environment: {
        const bool actor = surface.family == d4p::D4Family::Actor;
        const MapRef albedo = MapOf(surface, d4p::kD4Albedo);
        const MapRef normal = MapOf(surface, d4p::kD4Normal);
        if (!bindMap(wem::PbrSlot::BaseColor, albedo, wem::ColorSpace::Srgb))
            body.baseColorFactor = {albedo.absent.x, albedo.absent.y, albedo.absent.z, 1.0f};
        // The environment's normal reads at the albedo's UV, or at (0, 0)
        // under "Standard Texture UV Type", which a map cannot say.
        if (actor || data.v[2].x == 0.0f) {
            MapRef n = normal;
            if (!actor)
                n.uv = albedo.uv;
            bindMap(wem::PbrSlot::Normal, n, wem::ColorSpace::Linear);
        }
        // The game's maps as they are, for a reader of `.wem`; the factors
        // are what each reads without its map.
        MapRef rough = MapOf(surface, d4p::kD4Roughness);
        MapRef metal = MapOf(surface, d4p::kD4Metal);
        MapRef ao = MapOf(surface, d4p::kD4Ao);
        if (!actor) // The environment reads them at the albedo's UV.
            rough.uv = metal.uv = ao.uv = albedo.uv;
        body.roughnessFactor = bindMap(wem::PbrSlot::Roughness, rough, wem::ColorSpace::Linear) ? 1.0f : rough.absent.x;
        body.metallicFactor =
            bindMap(wem::PbrSlot::Metallic, metal, wem::ColorSpace::Linear) ? 1.0f : QuantisedMetal(metal.absent.x);
        if (actor || data.v[2].y == 0.0f)
            bindMap(wem::PbrSlot::AmbientOcclusion, ao, wem::ColorSpace::Linear);
        ComposeWants wants = actor ? ActorComposes(surface, dye) : EnvironmentComposes(surface);
        // Without its maps composed: a glow is the albedo's, through a mask.
        table.glowing += media == nullptr && wants.glow ? 1u : 0u;
        if (actor) {
            if (data.family.y >= 0.0f) {
                common.blend = wem::BlendMode::AlphaKey;
                common.alphaTestThreshold = data.family.y;
            }
        } else {
            // The cut reads max(Opaque, alpha).
            if (data.family.y >= 0.0f && data.v[0].w <= data.family.y) {
                common.blend = wem::BlendMode::AlphaKey;
                common.alphaTestThreshold = data.family.y;
            }
            // The tint and the brightness, as a factor; the HSV adjust has none,
            // and the world's dye changes from place to place.
            body.baseColorFactor = {body.baseColorFactor.x * data.color.x * data.v[0].z,
                                    body.baseColorFactor.y * data.color.y * data.v[0].z,
                                    body.baseColorFactor.z * data.color.z * data.v[0].z, body.baseColorFactor.w};
            table.shifted += media == nullptr && wants.albedo ? 1u : 0u;
            table.worldDyed += data.v[2].w > 0.5f ? 1u : 0u;
        }
        if (actor && entry && albedo.texture >= 0 && IsHair(*entry)) {
            common.blend = wem::BlendMode::AlphaKey;
            common.alphaTestThreshold = 0.5f;
        }
        if (media == nullptr || own)
            break;
        // What the program makes of its maps, and one ORM for a reader that
        // cannot read the game's.
        wants.orm = wants.orm || !recolouredOnly;
        if (!wants.albedo && !wants.orm && !wants.normal && !wants.glow)
            break;
        // A map laid out at a scale of its own cannot repeat with the albedo's.
        const bool apart = actor && std::any_of(std::begin(kPackedMaps), std::end(kPackedMaps), [&](u32 k) {
            return MapOf(surface, k).texture >= 0 && !SameUv(MapOf(surface, k).uv, albedo.uv);
        });
        table.unsharedUv += apart ? 1u : 0u;
        std::optional<UvRaster> raster;
        if (ReadsSecondUv(surface))
            raster = rasterOf(albedo.uv);
        const UvRaster* second = raster && !raster->empty() ? &*raster : nullptr;
        ComposedMaps composed = actor ? ComposeActor(surface, dye, composer, wants, second)
                                      : ComposeEnvironment(surface, composer, wants, second);
        table.unread += wants.albedo && !composed.albedo && albedo.texture >= 0 ? 1u : 0u;
        take(std::move(composed), albedo.uv);
        break;
    }
    case d4p::D4Family::Layered: {
        body.metallicFactor = 0.0f;
        ++table.layered;
        if (media) {
            if (const UvRaster raster = rasterOf({}); !raster.empty()) {
                take(ComposeLayered(surface, composer, raster), {});
                break;
            }
        }
        // The first layer alone, where it lies on the mesh's own UV (rows 11,
        // 16 and 19 of the program's block), and the mesh's normal.
        const auto row = [&](u32 r) -> const Vector4f& { return data.v[r - 10]; };
        MapRef color = MapOf(surface, kLayeredColor);
        color.uv = row(16).z == 0.0f ? Tiled(color.uv, row(19).x * row(11).w, row(19).y * row(11).w) : wem::Matrix3x2f{};
        MapRef normal = MapOf(surface, kLayeredNormal);
        normal.uv = {};
        bindMap(wem::PbrSlot::BaseColor, color, wem::ColorSpace::Srgb);
        bindMap(wem::PbrSlot::Normal, normal, wem::ColorSpace::Linear);
        break;
    }
    case d4p::D4Family::Vfx:
        if (bindMap(wem::PbrSlot::BaseColor, MapOf(surface, kVfxColor), wem::ColorSpace::Srgb) && entry && !own)
            scroll = ScrollOf(*entry, entry->block.uvSlots[kVfxColor]);
        body.metallicFactor = 0.0f;
        common.blend = BlendOf(surface.passBlend);
        common.depth.write = surface.depthWrite;
        if (own)
            break;
        common.flags = wem::MaterialFlags::Unlit;
        ++table.vfx;
        break;
    default:
        break;
    }
    if (own) {
        dropSlots({wem::PbrSlot::BaseColor, wem::PbrSlot::Roughness, wem::PbrSlot::Metallic,
                   wem::PbrSlot::AmbientOcclusion});
        body.baseColorFactor = {1.0f, 1.0f, 1.0f, 1.0f};
        body.roughnessFactor = own->roughness;
        body.metallicFactor = own->metal;
        if (own->albedo)
            bindComposed(wem::PbrSlot::BaseColor, std::move(*own->albedo), "_albedo", wem::ColorSpace::Srgb, {});
        if (own->orm) {
            bindComposed(wem::PbrSlot::Orm, std::move(*own->orm), "_orm", wem::ColorSpace::Linear, {});
            body.roughnessFactor = 1.0f;
            body.metallicFactor = 1.0f;
        }
        if (own->cut) {
            common.blend = wem::BlendMode::AlphaKey;
            common.alphaTestThreshold = 0.5f;
        }
        table.glowing += own->glows ? 1u : 0u;
    }
    if (scroll) {
        wem::MaterialFeature feature;
        feature.id = wem::NextFeatureId(common.features);
        feature.layer = 0; // The only map it has.
        wem::UvAnimationFeature motion;
        motion.scrollRate = *scroll;
        feature.payload = motion;
        common.features.push_back(feature);
    }
    table.still += entry && entry->anim && !scroll ? 1u : 0u;

    const u32 slot = model.addSlot(material.name);
    table.set.materials.push_back(std::move(material));
    table.set.resizeBindings(model.materialSlots.size());
    table.set.slotBindings[slot].byLook[0] = static_cast<u32>(table.set.materials.size() - 1);
    table.slotOf.emplace(key, slot);
    return slot;
}

// ---------------------------------------------------------------------------
// Geometry
// ---------------------------------------------------------------------------

/// @p v moved by @p place, its directions kept at length 1.
void Place(shared::Vertex& v, const Matrix44f& place) {
    const auto turn = [&](f32 x, f32 y, f32 z) {
        return Vector3f{x * place.data[0][0] + y * place.data[1][0] + z * place.data[2][0],
                        x * place.data[0][1] + y * place.data[1][1] + z * place.data[2][1],
                        x * place.data[0][2] + y * place.data[1][2] + z * place.data[2][2]};
    };
    const auto unit = [](const Vector3f& d) {
        const f32 length = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
        return length > 0.0f ? Vector3f{d.x / length, d.y / length, d.z / length} : d;
    };
    const Vector3f p = turn(v.position.x, v.position.y, v.position.z);
    v.position = {p.x + place.data[3][0], p.y + place.data[3][1], p.z + place.data[3][2]};
    v.normal = unit(turn(v.normal.x, v.normal.y, v.normal.z));
    const Vector3f t = unit(turn(v.tangent.x, v.tangent.y, v.tangent.z));
    v.tangent = {t.x, t.y, t.z, v.tangent.w};
}

/// @p data's record of @p piece, for the shared mesh; empty for any other.
std::vector<shared::Vertex> VerticesOf(const Piece& piece, const MeshData& data) {
    std::vector<shared::Vertex> out;
    if (data.baked.stride != sizeof(BakedVertex))
        return out;
    out.resize(data.baked.data.size() / sizeof(BakedVertex));
    for (usize k = 0; k < out.size(); ++k) {
        BakedVertex v;
        std::memcpy(&v, data.baked.data.data() + k * sizeof(v), sizeof(v));
        out[k] = {v.position, v.normal, v.tangent, {v.uv}};
        if (!piece.item.empty())
            Place(out[k], piece.place);
    }
    return out;
}

} // namespace

bool ExportD4ToWem(D4ModelAdapter& adapter, IContentProvider* provider, const shared::Sampling& sampling,
                   wem::Document& out, wem::Diagnostics& diagnostics, std::map<u32, tx::Texture>* media,
                   bool recolouredOnly) {
    std::vector<Piece> pieces;
    pieces.emplace_back(adapter);
    if (!pieces.front().Shows()) {
        diagnostics.error(wem::DiagCode::Unspecified, "the model shows nothing to export");
        return false;
    }

    wem::Document document;
    document.declare(wem::ProfileId::Generic);
    document.defaultProfile = wem::ProfileId::Generic;
    wem::Model model;
    std::vector<shared::Node> nodes;
    std::set<std::string> nodeNames;
    AddNodes(adapter, nodes, nodeNames);
    const usize bodyNodes = nodes.size();
    std::map<D4ModelAdapter::ActorPayload, std::shared_ptr<D4ModelAdapter>> items;
    AddItems(adapter, provider, nodes, nodeNames, items, pieces, diagnostics);
    shared::BuildNodes(nodes, model);
    // An item stands where its root is bound, so it skins by the identity there.
    for (Piece& piece : pieces)
        if (!piece.item.empty())
            piece.place = Matrix44f::inverse(piece.adapter->RestWorld(0)) *
                          Matrix44f::inverse(model.nodes.nodes[piece.firstNode].poseMatrices[0]);
    AddHardpoints(adapter, nodeNames, model);

    MapCache maps(media ? provider : nullptr);
    MaterialTable materials;
    materials.set.profile = wem::ProfileId::Generic;
    materials.set.looks = wem::LookTable::Single();
    std::set<std::string> meshNames;
    for (const Piece& piece : pieces) {
        const std::vector<MeshData> meshes = piece.adapter->GetMeshes();
        const std::vector<SkinWeightData> skins = piece.adapter->GetSkinWeights();
        std::vector<i32> nodeOf(piece.adapter->NodeCount());
        std::iota(nodeOf.begin(), nodeOf.end(), static_cast<i32>(piece.firstNode));
        for (usize g = 0; g < piece.shown.size() && g < meshes.size(); ++g) {
            if (!piece.shown[g])
                continue;
            const u32 slot = SlotFor(piece, g, meshes, maps, materials, model, document, media, recolouredOnly);
            const D4ModelAdapter::MaterialEntry* entry = piece.adapter->MaterialOf(g);
            const std::vector<shared::Vertex> vertices = VerticesOf(piece, meshes[g]);
            shared::Geoset geoset;
            geoset.index = g;
            geoset.name = shared::UniqueName(
                entry && !entry->name.empty() ? entry->name : "geoset_" + std::to_string(g), meshNames);
            geoset.slot = slot;
            geoset.vertices = vertices;
            geoset.indices = meshes[g].indices;
            geoset.skin = g < skins.size() ? &skins[g] : nullptr;
            geoset.root = piece.firstNode;
            if (!shared::BuildMesh(geoset, nodeOf, model, diagnostics))
                diagnostics.warn(wem::DiagCode::Unspecified, geoset.name + " has no triangles to export");
        }
    }
    const auto said = [&](u32 count, wem::DiagCode code, const std::string& what) {
        if (count != 0)
            diagnostics.info(code, std::to_string(count) + " material(s) " + what);
    };
    said(materials.glowing, wem::DiagCode::FeatureDropped,
         "glow through a mask over their albedo, which no slot of theirs holds: the glow is left out");
    if (media)
        said(materials.layered, wem::DiagCode::LossyKindConversion, "are layered: their layers are composed into one");
    else
        said(materials.layered, wem::DiagCode::LayerDropped,
             "are layered: their first layer exports, the upper one does not");
    said(materials.vfx, wem::DiagCode::FeatureDropped,
         "are effect programs: their colour map exports, unlit, without the noise and dissolve");
    said(materials.still, wem::DiagCode::FeatureDropped,
         "move in a way no material here does, a scroll under a mask or a value over time, and stand still");
    said(materials.shifted, wem::DiagCode::FeatureDropped, "shift their hue, which no factor holds");
    said(materials.worldDyed, wem::DiagCode::FeatureDropped,
         "take the dye of where they stand in the world, which is left out");
    said(materials.unsharedUv, wem::DiagCode::LossyKindConversion,
         "read a map at another scale than their albedo, which it repeats with here");
    said(materials.sharedTexels, wem::DiagCode::LossyKindConversion,
         "have triangles that share their albedo's texels but not their second UV set's: one stands for all");
    said(materials.unread, wem::DiagCode::TextureUnresolved, "kept the game's albedo: a map they compose with did not read");
    if (media && materials.composed != 0)
        diagnostics.info(wem::DiagCode::Unspecified,
                         std::to_string(materials.composed) + " map(s) composed from the game's");
    model.profileSets.push_back(std::move(materials.set));

    shared::SetBounds(model, document);
    document.models.push_back(std::move(model));
    // The game's composition takes the parent's largest scale, which a key on
    // the axes cannot always hold: the sampling says where.
    // The items' nodes hold still: no clip of the body moves them.
    if (adapter.Animation())
        shared::BuildClips(adapter, std::span<const shared::Node>(nodes).first(bodyNodes), kD4ExportFps, sampling,
                           document, diagnostics);

    // Metres to the units the viewer draws the model at, a Generic document's.
    wem::RescaleResult rescaled = wem::RescaleDocument(document, d4p::Diablo4Profile::kD4UnitsToRendererUnits);
    diagnostics.append(rescaled.diagnostics);
    if (!rescaled.ok) {
        diagnostics.error(wem::DiagCode::Unspecified, "the document could not be restated in the viewer's units");
        return false;
    }
    out = std::move(document);
    return true;
}

} // namespace whiteout::flakes::io
