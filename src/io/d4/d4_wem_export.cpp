#include "io/d4/d4_wem_export.h"

#include "io/d4/d4_asset_cache.h"
#include "io/d4/d4_model_adapter.h"
#include "io/d4/d4_player.h"
#include "io/d4/d4_wem_body.h"
#include "io/d4/d4_wem_maps.h"
#include "io/wem/adapter_wem_export.h"
#include "renderer/profiles/diablo4/d4_surface_table.h"
#include "renderer/profiles/diablo4/diablo4_profile.h"
#include "whiteout/flakes/content_provider.h"

#include <whiteout/models/wem/diagnostics.h>
#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/retarget.h>
#include <whiteout/sno/d4/appearance.h>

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

/// The items on the body as the view hangs them (ModelLoader::SpawnD4EffectActor),
/// each read once however many hands hold it. @p read keeps them.
void AddItems(const D4ModelAdapter& body, IContentProvider* provider, std::vector<shared::Node>& nodes,
              std::set<std::string>& used, std::map<i32, std::shared_ptr<D4ModelAdapter>>& read,
              std::vector<Piece>& pieces, wem::Diagnostics& diagnostics) {
    D4AssetCache cache(provider);
    u32 moving = 0;
    for (const D4ModelAdapter::Attachment& at : body.Attachments()) {
        const std::string item = std::string("item_") + D4ArmName(at.arm);
        auto found = read.find(at.actor);
        if (found == read.end())
            found = read.emplace(at.actor, D4ModelAdapter::LoadActor(body.SharedGame(), at.actor, cache, {})).first;
        if (!found->second) {
            diagnostics.warn(wem::DiagCode::Unspecified, item + " (actor " + std::to_string(at.actor) + ") does not read");
            continue;
        }
        D4ModelAdapter& model = *found->second;
        Piece piece(model);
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
/// (d4_layered.slang, d4_vfx.slang): base colour and normal, and the VFX colour.
constexpr u32 kLayeredBase = 0;
constexpr u32 kLayeredNormal = 1;
constexpr u32 kVfxColor = 0;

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
    u32 worldDyed = 0;
    u32 unsharedUv = 0;
    u32 unread = 0;
};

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

/// The slot geoset @p g of @p piece draws with, its material made on first use
/// from the surface the viewer draws it with. One material (and dye) is one slot.
/// @p recolouredOnly composes no map that only packs the game's.
u32 SlotFor(const Piece& piece, usize g, MapCache& maps, MaterialTable& table, wem::Model& model,
            wem::Document& document, std::map<u32, tx::Texture>* media, bool recolouredOnly) {
    const D4ModelAdapter& adapter = *piece.adapter;
    const d4p::D4Surface& surface = *piece.surfaces->Surface(static_cast<u32>(g));
    const d4p::D4ActorAppearance& dye = piece.surfaces->AppearanceOf(surface);
    const std::vector<renderer::model::TextureData>& textures = piece.textures;
    const Composer composer{textures, maps};
    const D4ModelAdapter::Geoset& geoset = adapter.Geosets()[g];
    const std::tuple<const D4ModelAdapter*, i32, i32> key{&adapter, geoset.material, dye.On() ? geoset.dye : -1};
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

    // Skin, hair and eyes: their colours are the program's, not a map's.
    std::optional<ComposedBody> own = media && entry ? ComposeBody(adapter, *entry, maps) : std::nullopt;
    const d4p::D4MaterialData& data = surface.data;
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
        const MapRef rough = MapOf(surface, d4p::kD4Roughness);
        const MapRef metal = MapOf(surface, d4p::kD4Metal);
        const MapRef ao = MapOf(surface, d4p::kD4Ao);
        body.roughnessFactor = bindMap(wem::PbrSlot::Roughness, rough, wem::ColorSpace::Linear) ? 1.0f : rough.absent.x;
        body.metallicFactor =
            bindMap(wem::PbrSlot::Metallic, metal, wem::ColorSpace::Linear) ? 1.0f : QuantisedMetal(metal.absent.x);
        bindMap(wem::PbrSlot::AmbientOcclusion, ao, wem::ColorSpace::Linear);
        if (actor) {
            if (data.family.y >= 0.0f) {
                common.blend = wem::BlendMode::AlphaKey;
                common.alphaTestThreshold = data.family.y;
            }
            // The emissive mask lerps the albedo to the emissive colour and
            // glows (v0.x its multiplier); no PBR slot holds the lerp.
            table.glowing += MapOf(surface, d4p::kD4EmissiveMask).texture >= 0 && data.v[0].x > 0.0f ? 1u : 0u;
        } else {
            // The cut reads max(Opaque, alpha).
            if (data.family.y >= 0.0f && data.v[0].w <= data.family.y) {
                common.blend = wem::BlendMode::AlphaKey;
                common.alphaTestThreshold = data.family.y;
            }
            // The tint and the brightness, as a factor; the HSV adjust and the
            // world dye have none.
            body.baseColorFactor = {body.baseColorFactor.x * data.color.x * data.v[0].z,
                                    body.baseColorFactor.y * data.color.y * data.v[0].z,
                                    body.baseColorFactor.z * data.color.z * data.v[0].z, body.baseColorFactor.w};
            table.worldDyed += data.v[2].w > 0.5f || data.v[1].x != 0.0f || data.v[1].y != 0.0f || data.v[1].z != 0.0f
                                   ? 1u
                                   : 0u;
        }
        if (actor && entry && albedo.texture >= 0 && IsHair(*entry)) {
            common.blend = wem::BlendMode::AlphaKey;
            common.alphaTestThreshold = 0.5f;
        }
        if (media == nullptr || own)
            break;
        // What a reader of glTF, FBX or OBJ needs composed: one ORM, and the
        // albedo where a dye or wetness changes it.
        const bool recolour = actor && ((dye.On() && MapOf(surface, d4p::kD4DyeMask).texture >= 0) || data.v[3].w > 0.0f);
        if (recolouredOnly && !recolour)
            break;
        bool unshared = false;
        for (const u32 k : {d4p::kD4Roughness, d4p::kD4Metal, d4p::kD4Ao})
            unshared = unshared || (MapOf(surface, k).texture >= 0 && !SameUv(MapOf(surface, k).uv, albedo.uv));
        table.unsharedUv += actor && unshared ? 1u : 0u;
        if (actor) {
            ComposedPair composed = ComposeActor(surface, dye, composer, recolour);
            if (composed.orm) {
                dropSlots({wem::PbrSlot::Roughness, wem::PbrSlot::Metallic, wem::PbrSlot::AmbientOcclusion});
                bindComposed(wem::PbrSlot::Orm, std::move(*composed.orm), "_orm", wem::ColorSpace::Linear, albedo.uv);
                body.roughnessFactor = 1.0f;
                body.metallicFactor = 1.0f;
            }
            if (composed.albedo)
                bindComposed(wem::PbrSlot::BaseColor, std::move(*composed.albedo), "_albedo", wem::ColorSpace::Srgb,
                             albedo.uv);
            else if (recolour && albedo.texture >= 0)
                ++table.unread;
        } else if (std::optional<tx::Texture> orm = ComposeEnvironmentOrm(surface, composer)) {
            dropSlots({wem::PbrSlot::Roughness, wem::PbrSlot::Metallic, wem::PbrSlot::AmbientOcclusion});
            bindComposed(wem::PbrSlot::Orm, std::move(*orm), "_orm", wem::ColorSpace::Linear, albedo.uv);
            body.roughnessFactor = 1.0f;
            body.metallicFactor = 1.0f;
        }
        break;
    }
    case d4p::D4Family::Layered:
        // The base layer alone (d4_layered.slang's maps 0 and 1).
        bindMap(wem::PbrSlot::BaseColor, MapOf(surface, kLayeredBase), wem::ColorSpace::Srgb);
        bindMap(wem::PbrSlot::Normal, MapOf(surface, kLayeredNormal), wem::ColorSpace::Linear);
        body.metallicFactor = 0.0f;
        ++table.layered;
        break;
    case d4p::D4Family::Vfx:
        bindMap(wem::PbrSlot::BaseColor, MapOf(surface, kVfxColor), wem::ColorSpace::Srgb);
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

bool ExportD4ToWem(D4ModelAdapter& adapter, IContentProvider* provider, wem::Document& out,
                   wem::Diagnostics& diagnostics, std::map<u32, tx::Texture>* media, bool recolouredOnly) {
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
    std::map<i32, std::shared_ptr<D4ModelAdapter>> items;
    AddItems(adapter, provider, nodes, nodeNames, items, pieces, diagnostics);
    shared::BuildNodes(nodes, model);
    // An item stands where its root is bound, so it skins by the identity there.
    for (Piece& piece : pieces)
        if (!piece.item.empty())
            piece.place = Matrix44f::inverse(piece.adapter->RestWorld(0)) *
                          Matrix44f::inverse(model.nodes.nodes[piece.firstNode].poseMatrices[0]);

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
            const u32 slot = SlotFor(piece, g, maps, materials, model, document, media, recolouredOnly);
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
         "glow where their emissive mask lerps the albedo to the emissive colour, which no PBR slot holds");
    said(materials.layered, wem::DiagCode::LayerDropped, "are layered: their base layer exports, the upper layers do not");
    said(materials.vfx, wem::DiagCode::FeatureDropped,
         "are effect programs: their colour map exports, unlit, without the noise, scrolls and dissolve");
    said(materials.worldDyed, wem::DiagCode::FeatureDropped, "shift their hue or take the world dye, which no factor holds");
    said(materials.unsharedUv, wem::DiagCode::LossyKindConversion,
         "pack a roughness, metal or AO map whose UV transform is not the albedo's, read at the albedo's");
    said(materials.unread, wem::DiagCode::TextureUnresolved, "kept their undyed albedo: a map they dye with did not read");
    if (media && materials.composed != 0)
        diagnostics.info(wem::DiagCode::Unspecified,
                         std::to_string(materials.composed) + " map(s) composed from the game's: ORMs and recoloured albedos");
    model.profileSets.push_back(std::move(materials.set));

    shared::SetBounds(model, document);
    document.models.push_back(std::move(model));
    // The game's composition takes the parent's largest scale, which a key on
    // the axes cannot always hold: the sampling says where.
    // The items' nodes hold still: no clip of the body moves them.
    if (adapter.Animation())
        shared::BuildClips(adapter, std::span<const shared::Node>(nodes).first(bodyNodes), kD4ExportFps,
                           /*physics=*/false, document, diagnostics);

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
