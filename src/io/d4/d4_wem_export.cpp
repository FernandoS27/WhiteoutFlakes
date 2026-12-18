#include "io/d4/d4_wem_export.h"

#include "io/d4/d4_model_adapter.h"
#include "io/d4/d4_wem_maps.h"
#include "renderer/profiles/diablo4/d4_surface_table.h"
#include "renderer/profiles/diablo4/diablo4_profile.h"
#include "whiteout/flakes/content_provider.h"

#include <whiteout/models/wem/diagnostics.h>
#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/geometry/builder.h>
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
#include <optional>
#include <set>
#include <span>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <vector>

namespace whiteout::flakes::io {

namespace {

namespace wem = ::whiteout::models::wem;
namespace geom = ::whiteout::models::wem::geom;
namespace tx = ::whiteout::textures;
namespace d4p = ::whiteout::flakes::renderer::profiles::diablo4;
using renderer::model::MeshData;
using renderer::model::SkinWeightData;
using namespace d4_export;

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
static_assert(sizeof(Vector3f) == 12 && sizeof(Quaternion) == 16);

std::string Unique(std::string name, std::set<std::string>& used) {
    if (used.insert(name).second)
        return name;
    for (u32 k = 2;; ++k)
        if (std::string candidate = name + "_" + std::to_string(k); used.insert(candidate).second)
            return candidate;
}

// ---------------------------------------------------------------------------
// Nodes
// ---------------------------------------------------------------------------

void BuildNodes(const D4ModelAdapter& adapter, const std::vector<i32>& parents, wem::Model& model) {
    wem::NodeTree& tree = model.nodes;
    tree.rig = wem::RigConvention::ExplicitBind;
    wem::PoseSchema bind;
    bind.name = "bind";
    bind.space = wem::PoseSpace::Model;
    bind.inverse = true;
    bind.storage = wem::PoseStorage::Matrix;
    tree.poseSchema.push_back(bind);
    tree.authoritativePose = 0;

    const auto& bones = adapter.Appearance().skeleton.bones;
    std::set<std::string> used;
    std::vector<Matrix44f> world;
    for (usize n = 0; n < adapter.NodeCount(); ++n) {
        wem::Node node;
        char name[24] = "root";
        if (n > 0 && n - 1 < bones.size())
            std::snprintf(name, sizeof(name), "bone_%08x", bones[n - 1].hash);
        node.name = Unique(name, used);
        node.kind = wem::NodeKind::Bone;
        node.resetPayloadForKind();
        const i32 parent = n < parents.size() ? parents[n] : -1;
        node.parent = parent >= 0 ? static_cast<u32>(parent) : wem::kInvalidNode;
        const Matrix44f local = parent >= 0 ? adapter.RestWorld(n) * Matrix44f::inverse(adapter.RestWorld(static_cast<usize>(parent)))
                                            : adapter.RestWorld(n);
        node.local = wem::FromMatrix(local);
        // The bind is the composition WEM itself makes of the locals, so a
        // vertex at bind skins by the identity.
        const Matrix44f own = wem::ToMatrix(node.local);
        world.push_back(node.parent != wem::kInvalidNode ? own * world[node.parent] : own);
        tree.add(std::move(node));
    }
    tree.conformPoses();
    for (u32 n = 0; n < tree.size(); ++n) {
        wem::Node& node = tree.nodes[n];
        node.poseMatrices.assign(node.poses.size(), Matrix44f::identity());
        node.poseMatrices[0] = Matrix44f::inverse(world[n]);
        node.poses[0] = wem::FromMatrix(node.poseMatrices[0]);
    }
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
    std::map<std::pair<i32, i32>, u32> slotOf; ///< (material, dye) -> slot
    std::vector<i32> textureOf;                ///< adapter texture -> document texture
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
    i32& mapped = table.textureOf[static_cast<usize>(index)];
    if (mapped < 0) {
        wem::TextureRef ref;
        // The storage path GetTextures names it by: what the export's provider reads.
        ref.key = wem::TexturePath{textures[static_cast<usize>(index)].sharedKey};
        ref.path = textures[static_cast<usize>(index)].sharedKey;
        ref.declaredSpace = space;
        mapped = static_cast<i32>(document.textures.size());
        document.textures.push_back(std::move(ref));
    }
    return static_cast<u32>(mapped);
}

/// A composed map as a document texture no file holds, its pixels in @p media.
u32 AddComposed(tx::Texture pixels, const std::string& name, wem::ColorSpace space, MaterialTable& table,
                wem::Document& document, std::map<u32, tx::Texture>& media) {
    wem::TextureRef ref;
    ref.path = Unique(name, table.composedNames) + ".png";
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

/// The slot geoset @p g draws with, its material made on first use from the
/// surface the viewer draws it with. One material (and dye) is one slot.
u32 SlotFor(const D4ModelAdapter& adapter, usize g, const d4p::D4Surface& surface,
            const d4p::D4ActorAppearance& dye, const std::vector<renderer::model::TextureData>& textures,
            const Composer& composer, MaterialTable& table, wem::Model& model, wem::Document& document,
            std::map<u32, tx::Texture>* media) {
    const D4ModelAdapter::Geoset& geoset = adapter.Geosets()[g];
    const std::pair<i32, i32> key{geoset.material, dye.On() ? geoset.dye : -1};
    if (const auto found = table.slotOf.find(key); found != table.slotOf.end())
        return found->second;
    const D4ModelAdapter::MaterialEntry* entry = adapter.MaterialOf(g);
    std::string name = entry && !entry->name.empty() ? entry->name : "d4_material";
    if (key.second >= 0)
        name += "_dye" + std::to_string(adapter.Dyes()[static_cast<usize>(key.second)].snoId);

    wem::Material material;
    material.name = Unique(name, table.names);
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
        if (media == nullptr)
            break;
        // What a reader of glTF, FBX or OBJ needs composed: one ORM, and the
        // albedo where a dye or wetness changes it.
        const bool recolour = actor && ((dye.On() && MapOf(surface, d4p::kD4DyeMask).texture >= 0) || data.v[3].w > 0.0f);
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
        common.flags = wem::MaterialFlags::Unlit;
        ++table.vfx;
        break;
    default:
        break;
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

struct Influences {
    std::array<u32, 4> node{};
    std::array<f32, 4> weight{};
    u32 count = 0;
};

/// A vertex's live lanes, one a node, summing to 1; the root without any.
Influences InfluencesOf(const renderer::model::VertexInfluence* in, usize nodes) {
    Influences out;
    f32 total = 0.0f;
    for (int lane = 0; in && lane < 4; ++lane) {
        const i32 node = in->boneIdx[lane];
        if (!(in->weight[lane] > 0.0f) || node < 0 || static_cast<usize>(node) >= nodes)
            continue;
        const u32 mapped = static_cast<u32>(node);
        u32 k = 0;
        while (k < out.count && out.node[k] != mapped)
            ++k;
        if (k == out.count) {
            out.node[k] = mapped;
            out.weight[k] = 0.0f;
            ++out.count;
        }
        out.weight[k] += in->weight[lane];
        total += in->weight[lane];
    }
    for (u32 k = 0; k < out.count; ++k)
        out.weight[k] /= total;
    if (out.count == 0) {
        out.node[0] = 0;
        out.weight[0] = 1.0f;
        out.count = 1;
    }
    return out;
}

/// One drawn geoset as a mesh of one section, at bind in model space, as the
/// rest draws the raw buffer.
bool BuildMesh(usize g, const MeshData& data, const SkinWeightData* skin, usize nodes, u32 slot,
               const std::string& name, wem::Model& model, wem::Diagnostics& diagnostics) {
    const usize count = data.baked.stride == sizeof(BakedVertex) ? data.baked.data.size() / sizeof(BakedVertex) : 0;
    if (count == 0 || (skin && skin->influences.size() != count))
        return false;
    std::vector<BakedVertex> vertices(count);
    std::memcpy(vertices.data(), data.baked.data.data(), count * sizeof(BakedVertex));

    geom::MeshBuilder builder;
    wem::MeshSection section;
    section.name = name;
    section.materialSlot = slot;
    const u32 sectionIndex = builder.addSection(std::move(section));

    // Welded with every vertex at its place that deforms alike: a seam's
    // corners keep their own normals and UVs.
    std::vector<geom::VertexId> vertexOf(count);
    std::unordered_map<std::string, geom::VertexId> welded;
    for (usize k = 0; k < count; ++k) {
        const Influences influences = InfluencesOf(skin ? &skin->influences[k] : nullptr, nodes);
        const Vector3f& position = vertices[k].position;
        std::string key(reinterpret_cast<const char*>(&position), sizeof(position));
        key.append(reinterpret_cast<const char*>(influences.node.data()), sizeof(u32) * influences.count);
        key.append(reinterpret_cast<const char*>(influences.weight.data()), sizeof(f32) * influences.count);
        if (const auto found = welded.find(key); found != welded.end()) {
            vertexOf[k] = found->second;
            continue;
        }
        const geom::VertexId vertex = builder.addVertex(position);
        for (u32 i = 0; i < influences.count; ++i)
            builder.addInfluence(vertex, influences.node[i], influences.weight[i]);
        welded.emplace(std::move(key), vertex);
        vertexOf[k] = vertex;
    }

    for (usize i = 0; i + 2 < data.indices.size(); i += 3) {
        const u32 corners[3] = {data.indices[i], data.indices[i + 1], data.indices[i + 2]};
        if (corners[0] >= count || corners[1] >= count || corners[2] >= count)
            continue;
        const geom::FaceId face =
            builder.addTriangle(vertexOf[corners[0]], vertexOf[corners[1]], vertexOf[corners[2]], sectionIndex);
        for (u32 c = 0; c < 3; ++c) {
            const BakedVertex& v = vertices[corners[c]];
            builder.setCornerAttr(face, c, geom::names::kNormal, v.normal);
            builder.setCornerAttr(face, c, geom::names::kTangent, v.tangent);
            builder.setCornerAttr(face, c, geom::names::uv(0), v.uv);
        }
    }

    geom::MeshBuilder::BuildOutcome outcome = builder.build();
    if (outcome.mesh.faceCount() == 0)
        return false;
    if (outcome.repairStats.facesDropped != 0)
        diagnostics.info(wem::DiagCode::Unspecified,
                         "geoset " + std::to_string(g) + ": " + std::to_string(outcome.repairStats.facesDropped) +
                             " triangle(s) with no area left out");
    outcome.mesh.name = name;
    outcome.mesh.recomputeBounds();
    model.meshes.push_back(std::move(outcome.mesh));
    return true;
}

// ---------------------------------------------------------------------------
// Animation
// ---------------------------------------------------------------------------

/// One key per frame at @p fps over [0, endMs], the last on the end.
std::vector<i32> KeyTimesMs(i32 endMs, u32 fps) {
    std::vector<i32> out;
    for (u32 k = 0;; ++k) {
        const i32 ms = static_cast<i32>(std::lround(static_cast<f64>(k) * 1000.0 / fps));
        if (ms >= endMs)
            break;
        out.push_back(ms);
    }
    out.push_back(std::max(endMs, 0));
    if (out.size() > 1 && out[out.size() - 2] == out.back())
        out.pop_back();
    return out;
}

bool Near(const Vector3f& a, const Vector3f& b, f32 eps) {
    return std::fabs(a.x - b.x) <= eps && std::fabs(a.y - b.y) <= eps && std::fabs(a.z - b.z) <= eps;
}

bool Near(const Quaternion& a, const Quaternion& b, f32 eps) {
    const f32 dot = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
    return std::fabs(dot) >= 1.0f - eps;
}

u32 ChannelFor(wem::Model& model, u32 node, wem::Channel property, geom::AttrType type) {
    for (const wem::AnimChannel& channel : model.animChannels.channels)
        if (channel.target.kind == wem::TrackTarget::Kind::Node && channel.target.node == node &&
            channel.target.channel == property)
            return channel.id;
    wem::AnimChannel channel;
    channel.id = model.animChannels.nextFreeId();
    channel.target.kind = wem::TrackTarget::Kind::Node;
    channel.target.node = node;
    channel.target.channel = property;
    channel.valueType = type;
    return model.animChannels.add(channel);
}

/// @p keys as a track, one key when they hold still, none when they hold the bind.
template <class T>
void Track(wem::Model& model, u32 node, wem::Channel property, const std::vector<f32>& times,
           const std::vector<T>& keys, const T& bind, f32 eps, wem::SubTrackContainer& container) {
    const auto still = [&](const T& value) {
        return std::all_of(keys.begin(), keys.end(), [&](const T& key) { return Near(key, value, eps); });
    };
    if (keys.empty() || still(bind))
        return;
    constexpr bool rotation = std::is_same_v<T, Quaternion>;
    wem::SubTrack track;
    track.channel = ChannelFor(model, node, property, rotation ? geom::AttrType::Quat : geom::AttrType::F32x3);
    track.interp = rotation ? wem::Interpolation::Slerp : wem::Interpolation::Linear;
    const usize used = still(keys.front()) ? 1 : keys.size();
    track.times.assign(times.begin(), times.begin() + static_cast<std::ptrdiff_t>(used));
    track.values.resize(used * sizeof(T));
    std::memcpy(track.values.data(), keys.data(), used * sizeof(T));
    container.subTracks.push_back(std::move(track));
}

/// Each sequence from the adapter's own pose: a node's local is its world
/// under its parent's, so WEM's composition gives the world the viewer draws
/// (the game's composition takes the parent's largest scale, which a key on
/// the axes cannot always hold: said below).
void BuildClips(const D4ModelAdapter& adapter, const std::vector<i32>& parents, wem::Document& document,
                wem::Diagnostics& diagnostics) {
    if (!adapter.Animation())
        return;
    struct {
        u32 keys = 0;
        f32 worst = 0.0f;
        std::string where;
    } shear;
    wem::Model& model = document.models.front();
    const usize nodes = adapter.NodeCount();
    const std::vector<renderer::model::SequenceInfo> table = adapter.GetSequences();
    std::vector<usize> order;
    const i32 rest = adapter.RestSequence();
    if (rest >= 0 && static_cast<usize>(rest) < table.size())
        order.push_back(static_cast<usize>(rest));
    for (usize s = 0; s < table.size(); ++s)
        if (static_cast<i32>(s) != rest)
            order.push_back(s);
    for (const usize s : order) {
        const i32 length = std::max(table[s].endMs - table[s].startMs, 0);
        const std::vector<i32> ms = KeyTimesMs(length, kD4ExportFps);
        std::vector<f32> times(ms.size());
        for (usize k = 0; k < ms.size(); ++k)
            times[k] = static_cast<f32>(ms[k]) / 1000.0f;
        const bool loops = !table[s].nonLooping;

        std::vector<std::vector<wem::Transform>> keys(nodes);
        for (usize k = 0; k < ms.size(); ++k) {
            ClipRef play;
            play.sequence = static_cast<i32>(s);
            play.timeMs = table[s].startMs + ms[k];
            play.elapsedMs = ms[k];
            play.loop = loops;
            const std::vector<Matrix44f> worlds = adapter.Evaluate(PoseRequest::OneClip(play)).boneWorldMatrices;
            for (usize n = 0; n < nodes; ++n) {
                const Matrix44f& world = n < worlds.size() ? worlds[n] : adapter.RestWorld(n);
                const i32 parent = parents[n];
                const Matrix44f parentWorld = parent < 0                                     ? Matrix44f::identity()
                                              : static_cast<usize>(parent) < worlds.size() ? worlds[static_cast<usize>(parent)]
                                                                                           : adapter.RestWorld(static_cast<usize>(parent));
                const Matrix44f local = world * Matrix44f::inverse(parentWorld);
                keys[n].push_back(wem::FromMatrix(local));
                const Matrix44f back = wem::ToMatrix(keys[n].back());
                f32 residual = 0.0f;
                for (int r = 0; r < 3; ++r)
                    for (int c = 0; c < 3; ++c)
                        residual = std::max(residual, std::fabs(back.data[r][c] - local.data[r][c]));
                if (residual > 1e-4f) {
                    ++shear.keys;
                    if (residual > shear.worst) {
                        shear.worst = residual;
                        shear.where = table[s].name + ", " + model.nodes.nodes[n].name;
                    }
                }
            }
        }

        wem::Clip clip;
        clip.name = table[s].name;
        clip.model = 0;
        clip.duration = static_cast<f32>(length) / 1000.0f;
        clip.looping = loops;
        wem::SubTrackContainer container;
        for (usize n = 0; n < nodes; ++n) {
            const wem::Transform& bind = model.nodes.nodes[n].local;
            std::vector<Vector3f> translation, scale;
            std::vector<Quaternion> rotation;
            for (const wem::Transform& key : keys[n]) {
                translation.push_back(key.translation);
                scale.push_back(key.scale);
                Quaternion q = key.rotation;
                // Each key on the side of the one before, so a slerp takes the short way.
                if (!rotation.empty()) {
                    const Quaternion& p = rotation.back();
                    if (p.x * q.x + p.y * q.y + p.z * q.z + p.w * q.w < 0.0f)
                        q = Quaternion{-q.x, -q.y, -q.z, -q.w};
                }
                rotation.push_back(q);
            }
            const u32 node = static_cast<u32>(n);
            Track(model, node, wem::Channel::Translation, times, translation, bind.translation, 1e-6f, container);
            Track(model, node, wem::Channel::Rotation, times, rotation, bind.rotation, 1e-7f, container);
            Track(model, node, wem::Channel::Scale, times, scale, bind.scale, 1e-6f, container);
        }
        clip.containers.push_back(std::move(container));
        document.clips.push_back(std::move(clip));
    }
    if (shear.keys != 0)
        diagnostics.info(wem::DiagCode::LossyKindConversion,
                         std::to_string(shear.keys) + " key(s) carry a shear a scale on the axes cannot hold; at "
                                                      "worst " + std::to_string(shear.worst) + " (" + shear.where + ")");
}

} // namespace

bool ExportD4ToWem(D4ModelAdapter& adapter, IContentProvider* provider, wem::Document& out,
                   wem::Diagnostics& diagnostics, std::map<u32, tx::Texture>* media) {
    // What draws: a mesh family's surface. Held-back sub-objects, shadow
    // proxies, particle programs and the druid's discarded forms do not.
    const std::unique_ptr<d4p::D4SurfaceTable> surfaces = d4p::BuildD4SurfaceTable(adapter);
    std::vector<u8> shown(adapter.Geosets().size(), 0);
    for (usize g = 0; g < shown.size(); ++g) {
        const d4p::D4Surface* surface = surfaces->Surface(static_cast<u32>(g));
        shown[g] = surface && surface->family != d4p::D4Family::NotDrawn && !surface->moduleOnly ? 1 : 0;
    }
    if (std::none_of(shown.begin(), shown.end(), [](u8 s) { return s != 0; })) {
        diagnostics.error(wem::DiagCode::Unspecified, "the model shows nothing to export");
        return false;
    }

    wem::Document document;
    document.declare(wem::ProfileId::Generic);
    document.defaultProfile = wem::ProfileId::Generic;
    wem::Model model;
    const std::vector<i32> parents = adapter.GetSkeleton().nodeParents;
    BuildNodes(adapter, parents, model);

    const std::vector<MeshData> meshes = adapter.GetMeshes();
    const std::vector<SkinWeightData> skins = adapter.GetSkinWeights();
    const std::vector<renderer::model::TextureData> textures = adapter.GetTextures();
    MapCache maps(media ? provider : nullptr);
    const Composer composer{textures, maps};
    MaterialTable materials;
    materials.set.profile = wem::ProfileId::Generic;
    materials.set.looks = wem::LookTable::Single();
    materials.textureOf.assign(textures.size(), -1);
    std::set<std::string> meshNames;
    for (usize g = 0; g < shown.size(); ++g) {
        if (!shown[g] || g >= meshes.size())
            continue;
        const d4p::D4Surface& surface = *surfaces->Surface(static_cast<u32>(g));
        const u32 slot = SlotFor(adapter, g, surface, surfaces->AppearanceOf(surface), textures, composer, materials,
                                 model, document, media);
        const D4ModelAdapter::MaterialEntry* entry = adapter.MaterialOf(g);
        const std::string name = Unique(entry && !entry->name.empty() ? entry->name : "geoset_" + std::to_string(g),
                                        meshNames);
        if (!BuildMesh(g, meshes[g], g < skins.size() ? &skins[g] : nullptr, adapter.NodeCount(), slot, name, model,
                       diagnostics))
            diagnostics.warn(wem::DiagCode::Unspecified, "geoset " + std::to_string(g) + " has no triangles to export");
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
                         std::to_string(materials.composed) + " map(s) composed from the game's: ORMs and dyed albedos");
    model.profileSets.push_back(std::move(materials.set));

    wem::ResetExtent(model.bounds);
    for (const wem::Mesh& mesh : model.meshes) {
        wem::GrowExtent(model.bounds, mesh.bounds.minimum);
        wem::GrowExtent(model.bounds, mesh.bounds.maximum);
    }
    wem::FinishExtent(model.bounds);
    document.bounds = model.bounds;
    document.models.push_back(std::move(model));
    BuildClips(adapter, parents, document, diagnostics);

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
