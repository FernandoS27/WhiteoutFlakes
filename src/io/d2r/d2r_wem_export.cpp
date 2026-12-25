#include "io/d2r/d2r_wem_export.h"

#include "io/d2r/d2r_animation.h"
#include "io/d2r/d2r_model_adapter.h"
#include "io/wem/adapter_wem_export.h"
#include "renderer/profiles/diablo2r/d2r_surface_table.h"
#include "renderer/profiles/diablo2r/diablo2r_profile.h"
#include "whiteout/flakes/content_provider.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <whiteout/models/d2r/item_colour.h>
#include <whiteout/models/d2r/model.h>
#include <whiteout/models/wem/diagnostics.h>
#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/geometry/builder.h>
#include <whiteout/models/wem/retarget.h>
#include <whiteout/textures/d2r_texture/parser.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <vector>

namespace whiteout::flakes::io {

namespace {

namespace wem = ::whiteout::models::wem;
namespace geom = ::whiteout::models::wem::geom;
namespace d2r = ::whiteout::models::d2r;
namespace tx = ::whiteout::textures;
namespace d2rp = ::whiteout::flakes::renderer::profiles::diablo2r;
using renderer::model::MeshData;
using renderer::model::SkinWeightData;

// GetMeshes' baked record (DescribeD2rVertex).
struct BakedVertex {
    Vector3f position;
    Vector3f normal;
    Vector2f uv;
    Vector4f tangent;
};
static_assert(sizeof(BakedVertex) == 48, "DescribeD2rVertex is 48 bytes");
// A track's keys are these, packed.
static_assert(sizeof(Vector3f) == 12 && sizeof(Quaternion) == 16);

// Row vectors, as the adapter's matrices are.
Vector3f Point(const Matrix44f& m, const Vector3f& v) {
    return {v.x * m.data[0][0] + v.y * m.data[1][0] + v.z * m.data[2][0] + m.data[3][0],
            v.x * m.data[0][1] + v.y * m.data[1][1] + v.z * m.data[2][1] + m.data[3][1],
            v.x * m.data[0][2] + v.y * m.data[1][2] + v.z * m.data[2][2] + m.data[3][2]};
}

Vector3f Direction(const Matrix44f& m, const Vector3f& v) {
    return {v.x * m.data[0][0] + v.y * m.data[1][0] + v.z * m.data[2][0],
            v.x * m.data[0][1] + v.y * m.data[1][1] + v.z * m.data[2][1],
            v.x * m.data[0][2] + v.y * m.data[1][2] + v.z * m.data[2][2]};
}

Vector3f Normalised(const Vector3f& v, const Vector3f& fallback) {
    const f32 length = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
    return length > 1e-12f ? Vector3f{v.x / length, v.y / length, v.z / length} : fallback;
}

f32 Determinant3(const Matrix44f& m) {
    return m.data[0][0] * (m.data[1][1] * m.data[2][2] - m.data[1][2] * m.data[2][1]) -
           m.data[0][1] * (m.data[1][0] * m.data[2][2] - m.data[1][2] * m.data[2][0]) +
           m.data[0][2] * (m.data[1][0] * m.data[2][1] - m.data[1][1] * m.data[2][0]);
}

std::string Unique(std::string name, std::set<std::string>& used) {
    if (used.insert(name).second)
        return name;
    for (u32 k = 2;; ++k)
        if (std::string candidate = name + "_" + std::to_string(k); used.insert(candidate).second)
            return candidate;
}

/// The nodes kept: the unit's own, and each graft that something shown rides.
/// An attachment's other variants are skeletons with nothing on them.
std::vector<i32> KeptNodes(const D2rModelAdapter& adapter, const std::vector<u8>& shown) {
    std::vector<u8> graftShown(adapter.Grafts().size(), 0);
    for (usize g = 0; g < shown.size(); ++g) {
        const i32 graft = adapter.Parts()[adapter.Geosets()[g].part].graft;
        if (shown[g] && graft >= 0)
            graftShown[static_cast<usize>(graft)] = 1;
    }
    std::vector<i32> newIndex(adapter.NodeCount(), -1);
    i32 next = 0;
    for (usize n = 0; n < adapter.NodeCount(); ++n) {
        const i32 graft = adapter.NodeGraft(n);
        if (graft < 0 || graftShown[static_cast<usize>(graft)])
            newIndex[n] = next++;
    }
    return newIndex;
}

void BuildNodes(const D2rModelAdapter& adapter, const std::vector<i32>& newIndex, wem::Model& model) {
    wem::NodeTree& tree = model.nodes;
    tree.rig = wem::RigConvention::ExplicitBind;
    wem::PoseSchema bind;
    bind.name = "bind";
    bind.space = wem::PoseSpace::Model;
    bind.inverse = true;
    bind.storage = wem::PoseStorage::Matrix;
    tree.poseSchema.push_back(bind);
    tree.authoritativePose = 0;

    // Bone names repeat across skeletons (every item's starts `root`,
    // `translate`, `anim`); a graft's take its name in front.
    std::set<std::string> used;
    std::vector<Matrix44f> world;
    for (usize n = 0; n < adapter.NodeCount(); ++n) {
        if (newIndex[n] < 0)
            continue;
        wem::Node node;
        const i32 graft = adapter.NodeGraft(n);
        std::string name = adapter.NodeName(n);
        if (graft >= 0 && used.count(name) != 0)
            name = adapter.Grafts()[static_cast<usize>(graft)].name + "_" + name;
        node.name = Unique(std::move(name), used);
        node.kind = wem::NodeKind::Bone;
        node.resetPayloadForKind();
        const i32 parent = adapter.NodeParent(n);
        node.parent = parent >= 0 ? static_cast<u32>(newIndex[static_cast<usize>(parent)])
                                  : wem::kInvalidNode;
        node.local = wem::FromMatrix(adapter.NodeLocalBind(n));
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

struct MaterialTable {
    wem::ProfileMaterialSet set;
    std::map<std::string, u32> slotOf; ///< surface -> slot
    std::vector<i32> textureOf;                ///< adapter texture -> document texture
    std::set<std::string> names;
    u32 glowing = 0;

    /// Where the maps are read and the pictures made of them go; null for none.
    IContentProvider* provider = nullptr;
    std::map<u32, tx::Texture>* media = nullptr;
    /// (albedo, mask, colour) -> the document's texture, invalid when a map did
    /// not read.
    std::map<std::tuple<i32, i32, const d2r::ColorTransform*>, u32> coloured;
    std::set<std::string> pictures;
    u32 uncoloured = 0;
};

/// A section's glow strength in millionths: Diablo II Resurrected emits
/// `albedo * (1 - orm.a) * strength` (d2r_standard.slang).
constexpr const char* kGlowPpm = "glowPpm";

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

std::optional<tx::Texture> ReadMap(IContentProvider& provider, const std::string& path) {
    const auto bytes = provider.ReadFile(ContentRef::FromPath(path));
    std::optional<tx::Texture> map = bytes ? tx::d2r_texture::Parser().parse(*bytes) : std::nullopt;
    if (map)
        map->format(tx::PixelFormat::RGBA8);
    return map && map->width() != 0 && map->height() != 0 ? std::move(map) : std::nullopt;
}

/// How much of the item's colour each texel of @p mask takes, read at @p u, @p v
/// as the sampler does: its three channels together.
f32 ColouredAt(const tx::Texture& mask, std::span<const u8> texels, f32 u, f32 v) {
    const i32 w = static_cast<i32>(mask.width()), h = static_cast<i32>(mask.height());
    const f32 x = u * static_cast<f32>(w) - 0.5f, y = v * static_cast<f32>(h) - 0.5f;
    const i32 x0 = static_cast<i32>(std::floor(x)), y0 = static_cast<i32>(std::floor(y));
    const f32 fx = x - static_cast<f32>(x0), fy = y - static_cast<f32>(y0);
    const auto at = [&](i32 tx, i32 ty) {
        const usize p = (static_cast<usize>((ty % h + h) % h) * static_cast<usize>(w) +
                         static_cast<usize>((tx % w + w) % w)) * 4;
        return static_cast<f32>(texels[p] + texels[p + 1] + texels[p + 2]) / 255.0f;
    };
    return std::min((at(x0, y0) * (1.0f - fx) + at(x0 + 1, y0) * fx) * (1.0f - fy) +
                        (at(x0, y0 + 1) * (1.0f - fx) + at(x0 + 1, y0 + 1) * fx) * fy,
                    1.0f);
}

/// @p albedo in an item's colour, as d2r_standard.slang draws it (D2rItemColour).
tx::Texture Coloured(const tx::Texture& albedo, const tx::Texture& mask, const d2r::ColorTransform& colour) {
    static const std::array<f32, 256> kLinear = [] {
        std::array<f32, 256> table{};
        for (usize i = 0; i < table.size(); ++i) {
            const f32 s = static_cast<f32>(i) / 255.0f;
            table[i] = s <= 0.04045f ? s / 12.92f : std::pow((s + 0.055f) / 1.055f, 2.4f);
        }
        return table;
    }();
    const auto stored = [](f32 v) {
        const f32 c = std::clamp(v, 0.0f, 1.0f);
        return static_cast<u8>(
            std::lround((c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f) * 255.0f));
    };
    const u32 w = albedo.width(), h = albedo.height();
    tx::Texture out = tx::Texture::create2D(tx::PixelFormat::RGBA8, w, h);
    out.setSrgb(true);
    const std::span<const u8> src = albedo.mipData(0), how = mask.mipData(0);
    const std::span<u8> dst = out.mipData(0);
    for (u32 y = 0; y < h; ++y) {
        for (u32 x = 0; x < w; ++x) {
            const usize p = (static_cast<usize>(y) * w + x) * 4;
            std::copy_n(src.begin() + static_cast<std::ptrdiff_t>(p), 4, dst.begin() + static_cast<std::ptrdiff_t>(p));
            const f32 much = ColouredAt(mask, how, (static_cast<f32>(x) + 0.5f) / static_cast<f32>(w),
                                        (static_cast<f32>(y) + 0.5f) / static_cast<f32>(h));
            if (much <= 0.0f)
                continue;
            const Vector3f rgb{kLinear[src[p]], kLinear[src[p + 1]], kLinear[src[p + 2]]};
            const Vector3f to = d2r::applyItemColour(colour, rgb);
            dst[p] = stored(rgb.x + (to.x - rgb.x) * much);
            dst[p + 1] = stored(rgb.y + (to.y - rgb.y) * much);
            dst[p + 2] = stored(rgb.z + (to.z - rgb.z) * much);
        }
    }
    return out;
}

/// The albedo of @p surface in the colour its item has, as a texture no file
/// holds; invalid where it has none or the maps do not read.
u32 ColouredTexture(const d2rp::D2rSurface& surface, const d2r::ColorTransform* colour,
                    const std::vector<renderer::model::TextureData>& textures, MaterialTable& table,
                    wem::Document& document) {
    if (!colour || surface.mask < 0 || surface.albedo < 0 || static_cast<usize>(surface.mask) >= textures.size() ||
        static_cast<usize>(surface.albedo) >= textures.size())
        return wem::kInvalidIndex;
    const auto [found, fresh] = table.coloured.try_emplace({surface.albedo, surface.mask, colour}, wem::kInvalidIndex);
    if (!fresh)
        return found->second;
    const std::string& path = textures[static_cast<usize>(surface.albedo)].sharedKey;
    const auto albedo = table.media && table.provider ? ReadMap(*table.provider, path) : std::nullopt;
    const auto mask =
        albedo ? ReadMap(*table.provider, textures[static_cast<usize>(surface.mask)].sharedKey) : std::nullopt;
    if (!mask) {
        ++table.uncoloured;
        return wem::kInvalidIndex;
    }
    wem::TextureRef ref;
    ref.path =
        adapter_export::UniqueName(PathToUtf8(FsPathFromUtf8(path).stem()) + "_coloured", table.pictures) + ".png";
    ref.declaredSpace = wem::ColorSpace::Srgb;
    found->second = static_cast<u32>(document.textures.size());
    document.textures.push_back(std::move(ref));
    table.media->insert_or_assign(found->second, Coloured(*albedo, *mask, *colour));
    return found->second;
}

/// The slot geoset @p g draws with, its material made on first use from the
/// same surface the viewer draws it with. Parts repeat their materials (the
/// Barbarian's body is in four of them), so one surface is one material.
u32 SlotFor(const D2rModelAdapter& adapter, usize g, const d2rp::D2rSurface& surface,
            const std::vector<renderer::model::TextureData>& textures, MaterialTable& table,
            wem::Model& model, wem::Document& document) {
    const d2r::Material* source = adapter.MaterialOf(g);
    // One colour's setting is one object: the adapter's table of them.
    const d2r::ColorTransform* colour = surface.mask >= 0 ? adapter.TintOf(g) : nullptr;
    char state[128];
    std::snprintf(state, sizeof(state), "|%p|%d|%d|%d|%d|%g|%g|%d", static_cast<const void*>(colour), surface.albedo, surface.normal, surface.orm,
                  static_cast<int>(surface.blend), static_cast<double>(surface.alphaThreshold),
                  static_cast<double>(surface.alphaScale), surface.twoSided ? 1 : 0);
    const std::string key = (source ? source->name : std::string()) + state;
    if (const auto found = table.slotOf.find(key); found != table.slotOf.end())
        return found->second;

    wem::Material material;
    material.name = Unique(source && !source->name.empty() ? source->name : "d2r_material", table.names);
    wem::CommonMaterial& common = material.InitCommon();
    common.body = wem::PbrDeferredBody{};
    wem::PbrDeferredBody& body = *common.pbr();
    const auto bind = [&](wem::PbrSlot slot, u32 texture, wem::ColorSpace space) {
        if (texture == wem::kInvalidIndex)
            return false;
        wem::TextureInput input;
        input.texture = texture;
        input.colorSpace = space;
        body.set(slot, input);
        return true;
    };
    const auto bindMap = [&](wem::PbrSlot slot, i32 index, wem::ColorSpace space) {
        return bind(slot, TextureFor(index, space, textures, table, document), space);
    };
    if (!bind(wem::PbrSlot::BaseColor, ColouredTexture(surface, colour, textures, table, document),
              wem::ColorSpace::Srgb))
        bindMap(wem::PbrSlot::BaseColor, surface.albedo, wem::ColorSpace::Srgb);
    bindMap(wem::PbrSlot::Normal, surface.normal, wem::ColorSpace::Linear);
    // ORM is R occlusion, G roughness, B metalness: glTF's order. Without one
    // the surface is a plain dielectric.
    if (!bindMap(wem::PbrSlot::Orm, surface.orm, wem::ColorSpace::Linear))
        body.metallicFactor = 0.0f;
    common.cull = surface.twoSided ? wem::CullMode::None : wem::CullMode::Back;
    switch (surface.blend) {
    case renderer::core::BlendClass::AlphaKey:
        common.blend = wem::BlendMode::AlphaKey;
        common.alphaTestThreshold = surface.alphaThreshold;
        break;
    case renderer::core::BlendClass::Transparent:
        common.blend = wem::BlendMode::AlphaBlend;
        common.depth.write = false;
        body.baseColorFactor.w = surface.alphaScale;
        break;
    default:
        break;
    }
    // D2R's emission is the albedo under the ORM's inverted alpha, which no
    // PBR slot reads; said once for the document below.
    table.glowing += surface.emissive > 0.0f ? 1u : 0u;

    const u32 slot = model.addSlot(material.name);
    table.set.materials.push_back(std::move(material));
    table.set.resizeBindings(model.materialSlots.size());
    table.set.slotBindings[slot].byLook[0] = static_cast<u32>(table.set.materials.size() - 1);
    table.slotOf.emplace(key, slot);
    return slot;
}

struct Influences {
    std::array<u32, 4> node{};
    std::array<f32, 4> weight{};
    u32 count = 0;
};

/// A vertex's live lanes on the kept nodes, one per node, summing to 1.
Influences InfluencesOf(const renderer::model::VertexInfluence& in, const std::vector<i32>& newIndex) {
    Influences out;
    f32 total = 0.0f;
    for (int lane = 0; lane < 4; ++lane) {
        const i32 node = in.boneIdx[lane];
        if (!(in.weight[lane] > 0.0f) || node < 0 || static_cast<usize>(node) >= newIndex.size() ||
            newIndex[static_cast<usize>(node)] < 0)
            continue;
        const u32 mapped = static_cast<u32>(newIndex[static_cast<usize>(node)]);
        u32 k = 0;
        while (k < out.count && out.node[k] != mapped)
            ++k;
        if (k == out.count) {
            out.node[k] = mapped;
            out.weight[k] = 0.0f;
            ++out.count;
        }
        out.weight[k] += in.weight[lane];
        total += in.weight[lane];
    }
    for (u32 k = 0; k < out.count; ++k)
        out.weight[k] /= total;
    // No live lane: where the adapter leaves such a vertex, on the basis.
    if (out.count == 0) {
        out.node[0] = 0;
        out.weight[0] = 1.0f;
        out.count = 1;
    }
    return out;
}

/// One shown geoset as a mesh of one section, at bind in model space.
bool BuildMesh(const D2rModelAdapter& adapter, usize g, const MeshData& data, const SkinWeightData& skin,
               const std::vector<i32>& newIndex, u32 slot, const std::string& sectionName, wem::Model& model,
               wem::Diagnostics& diagnostics) {
    const usize count = data.baked.stride == sizeof(BakedVertex) ? data.baked.data.size() / sizeof(BakedVertex) : 0;
    if (count == 0 || skin.influences.size() != count)
        return false;
    std::vector<BakedVertex> vertices(count);
    std::memcpy(vertices.data(), data.baked.data.data(), count * sizeof(BakedVertex));

    geom::MeshBuilder builder;
    wem::MeshSection section;
    section.name = sectionName;
    section.materialSlot = slot;
    const u32 sectionIndex = builder.addSection(std::move(section));

    // Each vertex placed where it is drawn at bind (an item's by its graft),
    // then welded with every vertex at its place that deforms alike: a seam's
    // corners keep their own normals and UVs.
    std::vector<geom::VertexId> vertexOf(count);
    std::vector<Vector3f> normals(count);
    std::vector<Vector4f> tangents(count);
    std::unordered_map<std::string, geom::VertexId> welded;
    bool mirrored = false;
    for (usize k = 0; k < count; ++k) {
        const Influences influences = InfluencesOf(skin.influences[k], newIndex);
        const i32 first = skin.influences[k].boneIdx[0];
        const Matrix44f& palette = adapter.BindPalette(first >= 0 ? static_cast<usize>(first) : 0);
        const Matrix44f inverse = Matrix44f::inverse(palette);
        const BakedVertex& v = vertices[k];
        const Vector3f position = Point(palette, v.position);
        // A normal goes by the inverse transpose.
        const Vector3f n{v.normal.x * inverse.data[0][0] + v.normal.y * inverse.data[0][1] + v.normal.z * inverse.data[0][2],
                         v.normal.x * inverse.data[1][0] + v.normal.y * inverse.data[1][1] + v.normal.z * inverse.data[1][2],
                         v.normal.x * inverse.data[2][0] + v.normal.y * inverse.data[2][1] + v.normal.z * inverse.data[2][2]};
        normals[k] = Normalised(n, {0, 0, 1});
        const f32 handed = Determinant3(palette) < 0.0f ? -1.0f : 1.0f;
        mirrored = mirrored || handed < 0.0f;
        const Vector3f t = Normalised(Direction(palette, {v.tangent.x, v.tangent.y, v.tangent.z}), {1, 0, 0});
        // WEM's side is the other one: D2R's bitangent is w * cross(T, N).
        tangents[k] = {t.x, t.y, t.z, -v.tangent.w * handed};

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
        u32 corners[3] = {data.indices[i], data.indices[i + 1], data.indices[i + 2]};
        if (corners[0] >= count || corners[1] >= count || corners[2] >= count)
            continue;
        // A mirrored placement turns the faces over; the order turns them back.
        if (mirrored)
            std::swap(corners[1], corners[2]);
        const geom::FaceId face =
            builder.addTriangle(vertexOf[corners[0]], vertexOf[corners[1]], vertexOf[corners[2]], sectionIndex);
        for (u32 c = 0; c < 3; ++c) {
            const u32 source = corners[c];
            builder.setCornerAttr(face, c, geom::names::kNormal, normals[source]);
            builder.setCornerAttr(face, c, geom::names::kTangent, tangents[source]);
            builder.setCornerAttr(face, c, geom::names::uv(0), vertices[source].uv);
        }
    }

    geom::MeshBuilder::BuildOutcome outcome = builder.build();
    if (outcome.mesh.faceCount() == 0)
        return false;
    if (outcome.repairStats.facesDropped != 0)
        diagnostics.info(wem::DiagCode::Unspecified,
                         "geoset " + std::to_string(g) + ": " + std::to_string(outcome.repairStats.facesDropped) +
                             " triangle(s) with no area left out");
    const D2rModelAdapter::Geoset& geoset = adapter.Geosets()[g];
    const d2r::Mesh& mesh = adapter.Parts()[geoset.part].model->meshes[geoset.mesh];
    outcome.mesh.name = mesh.groups.size() > 1 ? mesh.name + "_" + std::to_string(geoset.group) : mesh.name;
    outcome.mesh.recomputeBounds();
    model.meshes.push_back(std::move(outcome.mesh));
    return true;
}

/// One key per frame at @p fps over [0, endMs], on the milliseconds the viewer
/// plays at, the last on the end.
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
    // q and -q are one rotation.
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

/// @p keys as a track, one key when they hold still, none when they hold the
/// bind; true when it keys anything.
template <class T>
bool Track(wem::Model& model, u32 node, wem::Channel property, const std::vector<f32>& times,
           const std::vector<T>& keys, const T& bind, f32 eps, wem::SubTrackContainer& container) {
    const auto still = [&](const T& value) {
        return std::all_of(keys.begin(), keys.end(), [&](const T& key) { return Near(key, value, eps); });
    };
    if (keys.empty() || still(bind))
        return false;
    constexpr bool rotation = std::is_same_v<T, Quaternion>;
    wem::SubTrack track;
    track.channel = ChannelFor(model, node, property, rotation ? geom::AttrType::Quat : geom::AttrType::F32x3);
    track.interp = rotation ? wem::Interpolation::Slerp : wem::Interpolation::Linear;
    const usize used = still(keys.front()) ? 1 : keys.size();
    track.times.assign(times.begin(), times.begin() + static_cast<std::ptrdiff_t>(used));
    track.values.resize(used * sizeof(T));
    std::memcpy(track.values.data(), keys.data(), used * sizeof(T));
    container.subTracks.push_back(std::move(track));
    return true;
}

void BuildClips(const D2rModelAdapter& adapter, const std::vector<i32>& newIndex, wem::Document& document,
                wem::Diagnostics& diagnostics) {
    const D2rAnimation* animation = adapter.Animation();
    if (!animation || animation->Sequences().empty())
        return;
    // A Granny local's scale/shear is a whole 3x3; a key holds a scale on the
    // axes. What a key could not hold, at its worst.
    struct {
        u32 keys = 0;
        f32 worst = 0.0f;
        std::string where;
    } shear;
    wem::Model& model = document.models.front();
    // The unit's own bones are what a clip drives; the basis and the grafts
    // hold their bind locals, which is their rest.
    std::vector<u32> driven;
    for (usize n = 1; n < adapter.NodeCount(); ++n)
        if (adapter.NodeGraft(n) < 0 && newIndex[n] >= 0)
            driven.push_back(static_cast<u32>(n));

    const std::vector<SequenceInfo> table = adapter.GetSequences();
    // The rest state first: a reader with no rest of its own (the viewer's
    // `.wem` and glTF, Blender) opens on the first clip, as the unit opens on
    // its `Neutral`. The rest keep the adapter's order.
    std::vector<usize> order;
    const i32 rest = adapter.RestSequence();
    if (rest >= 0 && static_cast<usize>(rest) < table.size())
        order.push_back(static_cast<usize>(rest));
    for (usize s = 0; s < table.size(); ++s)
        if (static_cast<i32>(s) != rest)
            order.push_back(s);
    for (const usize s : order) {
        const std::vector<i32> ms = KeyTimesMs(table[s].endMs, kD2rExportFps);
        std::vector<f32> times(ms.size());
        for (usize k = 0; k < ms.size(); ++k)
            times[k] = static_cast<f32>(ms[k]) / 1000.0f;
        const bool loops = !table[s].nonLooping;

        std::vector<std::vector<wem::Transform>> keys(driven.size());
        for (usize k = 0; k < ms.size(); ++k) {
            ClipRef play;
            play.sequence = static_cast<i32>(s);
            play.timeMs = ms[k];
            play.elapsedMs = ms[k];
            play.loop = loops;
            const std::vector<Matrix44f> locals = adapter.PoseLocals(PoseRequest::OneClip(play));
            for (usize d = 0; d < driven.size(); ++d) {
                keys[d].push_back(wem::FromMatrix(locals[driven[d]]));
                const Matrix44f back = wem::ToMatrix(keys[d].back());
                f32 residual = 0.0f;
                for (int r = 0; r < 3; ++r)
                    for (int c = 0; c < 3; ++c)
                        residual = std::max(residual, std::fabs(back.data[r][c] - locals[driven[d]].data[r][c]));
                if (residual > 1e-4f) {
                    ++shear.keys;
                    if (residual > shear.worst) {
                        shear.worst = residual;
                        shear.where = table[s].name + ", " + adapter.NodeName(driven[d]);
                    }
                }
            }
        }

        wem::Clip clip;
        clip.name = table[s].name;
        clip.model = 0;
        clip.duration = static_cast<f32>(table[s].endMs) / 1000.0f;
        clip.looping = loops;
        wem::SubTrackContainer container;
        for (usize d = 0; d < driven.size(); ++d) {
            const u32 node = static_cast<u32>(newIndex[driven[d]]);
            const wem::Transform& bind = model.nodes.nodes[node].local;
            std::vector<Vector3f> translation, scale;
            std::vector<Quaternion> rotation;
            for (const wem::Transform& key : keys[d]) {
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

bool ExportD2rToWem(D2rModelAdapter& adapter, IContentProvider* provider, wem::Document& out,
                    wem::Diagnostics& diagnostics, std::map<u32, tx::Texture>* media) {
    const std::span<const u8> hidden = adapter.GeosetHidden();
    std::vector<u8> shown(adapter.Geosets().size(), 1);
    for (usize g = 0; g < shown.size() && g < hidden.size(); ++g)
        shown[g] = hidden[g] ? 0 : 1;
    // An effect's copy of a model draws only through the effect.
    for (usize g = 0; g < shown.size(); ++g)
        if (adapter.Geosets()[g].fxEffect >= 0)
            shown[g] = 0;
    if (std::none_of(shown.begin(), shown.end(), [](u8 s) { return s != 0; })) {
        diagnostics.error(wem::DiagCode::Unspecified, "the model shows nothing to export");
        return false;
    }

    wem::Document document;
    document.declare(wem::ProfileId::Generic);
    document.defaultProfile = wem::ProfileId::Generic;
    wem::Model model;
    const std::vector<i32> newIndex = KeptNodes(adapter, shown);
    BuildNodes(adapter, newIndex, model);

    const std::vector<MeshData> meshes = adapter.GetMeshes();
    const std::vector<SkinWeightData> skins = adapter.GetSkinWeights();
    const std::vector<renderer::model::TextureData> textures = adapter.GetTextures();
    const std::unique_ptr<d2rp::D2rSurfaceTable> surfaces = d2rp::BuildD2rSurfaceTable(adapter);
    MaterialTable materials;
    materials.provider = provider;
    materials.media = media;
    materials.set.profile = wem::ProfileId::Generic;
    materials.set.looks = wem::LookTable::Single();
    materials.textureOf.assign(textures.size(), -1);
    for (usize g = 0; g < shown.size(); ++g) {
        if (!shown[g] || g >= meshes.size() || g >= skins.size())
            continue;
        const d2rp::D2rSurface* surface = surfaces->Surface(static_cast<u32>(g));
        if (!surface)
            continue;
        const u32 slot = SlotFor(adapter, g, *surface, textures, materials, model, document);
        if (!BuildMesh(adapter, g, meshes[g], skins[g], newIndex, slot, model.materialSlots[slot], model,
                       diagnostics)) {
            diagnostics.warn(wem::DiagCode::Unspecified, "geoset " + std::to_string(g) + " has no triangles to export");
        } else if (surface->emissive > 0.0f) {
            // The glow's strength, which no PBR slot holds: the section keeps
            // it, and an export that writes pictures bakes the glow from it.
            for (wem::MeshSection& section : model.meshes.back().sections)
                section.native.set(kGlowPpm, std::llround(static_cast<f64>(surface->emissive) * 1e6));
        }
    }
    if (materials.uncoloured != 0)
        diagnostics.warn(wem::DiagCode::FeatureDropped,
                         std::to_string(materials.uncoloured) +
                             " map(s) an item's colour changes go as the game has them: the colour needs textures "
                             "written with the model");
    if (materials.glowing != 0)
        diagnostics.info(wem::DiagCode::FeatureDropped,
                         std::to_string(materials.glowing) +
                             " material(s) glow where the ORM's alpha is dark, which no PBR slot holds; "
                             "each section keeps the strength, and the picture exports bake the glow");
    model.profileSets.push_back(std::move(materials.set));

    wem::ResetExtent(model.bounds);
    for (const wem::Mesh& mesh : model.meshes) {
        wem::GrowExtent(model.bounds, mesh.bounds.minimum);
        wem::GrowExtent(model.bounds, mesh.bounds.maximum);
    }
    wem::FinishExtent(model.bounds);
    document.bounds = model.bounds;
    document.models.push_back(std::move(model));
    BuildClips(adapter, newIndex, document, diagnostics);

    // Feet to the units the viewer draws the unit at, Warcraft III's, which
    // are a Generic document's.
    wem::RescaleResult rescaled =
        wem::RescaleDocument(document, d2rp::Diablo2rProfile::kD2rUnitsToRendererUnits);
    diagnostics.append(rescaled.diagnostics);
    if (!rescaled.ok) {
        diagnostics.error(wem::DiagCode::Unspecified, "the document could not be restated in Warcraft III's units");
        return false;
    }
    out = std::move(document);
    return true;
}

} // namespace whiteout::flakes::io
