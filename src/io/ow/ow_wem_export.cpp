#include "io/ow/ow_wem_export.h"

#include "io/ow/ow_animation.h"
#include "io/ow/ow_model_adapter.h"
#include "io/ow/ow_wem_maps.h"
#include "io/wem/adapter_wem_export.h"
#include "io/wem/wem_export.h"
#include "renderer/profiles/overwatch/overwatch_profile.h"

#include <whiteout/models/wem/diagnostics.h>
#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/retarget.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace whiteout::flakes::io {

namespace {

namespace wem = ::whiteout::models::wem;
namespace ow = ::whiteout::models::ow;
namespace shared = adapter_export;
using Desc = OwSurfaceDesc;
using renderer::model::MeshData;
using renderer::model::SkinWeightData;
using renderer::model::TextureData;

// GetMeshes' baked record (DescribeOwVertex).
struct BakedVertex {
    Vector3f position;
    Vector3f normal;
    Vector2f uv;
    Vector4f tangent;
    Vector2f moreUvs[2];
};
static_assert(sizeof(BakedVertex) == 64, "DescribeOwVertex is 64 bytes");

/// What the viewer's glass hides of what is behind it, seen from the front.
constexpr f32 kGlassOpacity = 0.45f;

/// A highlight and nothing else, or a program of its own: neither is a surface
/// a material here can say.
bool HasNoMaterial(Desc::Kind kind) {
    return kind == Desc::Kind::Shell || kind == Desc::Kind::Effect;
}

std::string Label(const char* format, u32 value) {
    char out[32];
    std::snprintf(out, sizeof(out), format, value);
    return out;
}

/// The hardpoints that are the same place on every hero, each on the bone the
/// heroes have it on: one that has no use for it leaves it on another. The later
/// heroes have few of them, and the bones as the others.
struct NamedPoint {
    const char* name;
    u32 id;
    u32 bone;
};
constexpr NamedPoint kNamedPoints[] = {
    {"Overhead", 0x0e, 0x02},      {"Head", 0x12, 0x11},           {"Chest", 0x01, 0x05},
    {"Chest", 0x01, 0x04},         {"Chest", 0x01, 0x03},          {"Pelvis", 0x14, 0x53},
    {"Pelvis", 0x14, 0x02},        {"Hand Left", 0x02, 0x1c},      {"Hand Right", 0x03, 0x3a},
    {"Shoulder Left", 0x1e, 0x50}, {"Shoulder Right", 0x1d, 0x35}, {"Elbow Left", 0x1f, 0x0e},
    {"Elbow Right", 0x20, 0x37},   {"Knee Left", 0x18, 0x59},      {"Knee Right", 0x17, 0x63},
    {"Foot Left", 0x1c, 0x5a},     {"Foot Right", 0x1b, 0x64},
};

/// The points of @p body whose place is known. @p nodeOf is by its bones.
void AddPoints(const ow::Model& body, std::span<const i32> nodeOf, wem::Model& model) {
    std::set<std::string_view> have;
    const auto add = [&](const NamedPoint& named, i32 node, const ow::BoneTransform& place) {
        if (node < 0 || !have.insert(named.name).second)
            return;
        const u32 at = shared::AddPoint(model, named.name, static_cast<u32>(node), OwLocalMatrix(place));
        model.nodes.nodes[at].native.set(kOwHardpointKey, static_cast<i64>(named.id));
    };
    for (const NamedPoint& named : kNamedPoints)
        for (const ow::Hardpoint& point : body.hardpoints)
            if (static_cast<u32>(point.id) == named.id && point.bone && *point.bone < nodeOf.size() &&
                body.skeleton.bones[*point.bone].id == named.bone) {
                ow::BoneTransform place;
                place.rotation = point.rotation;
                place.translation = point.position;
                add(named, nodeOf[*point.bone], place);
            }
    for (const NamedPoint& named : kNamedPoints)
        for (usize b = 0; named.id != 0x0e && b < nodeOf.size(); ++b) // Overhead is on no bone's joint.
            if (body.skeleton.bones[b].id == named.bone)
                add(named, nodeOf[b], {});
}

/// The root and the body's bones, then what each piece in @p with hangs on and
/// its bones.
std::vector<shared::Node> NodesOf(const OwModelAdapter& adapter, const std::vector<i32>& parents,
                                  const std::vector<u8>& with) {
    std::vector<shared::Node> out;
    std::vector<i32> nodeOf(adapter.NodeCount(), -1);
    std::set<std::string> used;
    const auto add = [&](usize source, std::string name) {
        nodeOf[source] = static_cast<i32>(out.size());
        const i32 parent = parents[source];
        out.push_back({shared::UniqueName(std::move(name), used), parent < 0 ? -1 : nodeOf[static_cast<usize>(parent)],
                       source, adapter.RestWorld(source)});
    };
    add(0, "root");
    for (usize p = 0; p < adapter.Pieces().size(); ++p) {
        if (!with[p])
            continue;
        const usize first = static_cast<usize>(adapter.FirstNode(p));
        if (p > 0)
            add(first - 1, Label("carried%u", static_cast<u32>(p)));
        const std::vector<ow::Bone>& bones = adapter.Pieces()[p].model.skeleton.bones;
        for (usize b = 0; b < bones.size(); ++b)
            add(first + b, bones[b].id ? Label("bone_%08x", *bones[b].id) : Label("cloth_%u", static_cast<u32>(b)));
    }
    return out;
}

struct MaterialTable {
    wem::ProfileMaterialSet set;
    std::map<std::pair<u32, u32>, u32> slotOf; ///< Piece and surface -> slot.
    std::map<std::string, u32> textureOf;      ///< Storage path -> document texture.
    std::set<std::string> names;
    u32 glass = 0;
    u32 skin = 0;
    u32 hair = 0;
};

u32 TextureFor(const std::string& path, wem::ColorSpace space, MaterialTable& table, wem::Document& document) {
    const auto [at, added] = table.textureOf.try_emplace(path, static_cast<u32>(document.textures.size()));
    if (added) {
        wem::TextureRef ref;
        ref.key = wem::TexturePath{path};
        ref.path = path;
        ref.declaredSpace = space;
        document.textures.push_back(std::move(ref));
    }
    return at->second;
}

/// The slot geoset @p g draws with, its material made on first use.
u32 SlotFor(const OwModelAdapter& adapter, usize g, const std::vector<TextureData>& textures, MaterialTable& table,
            wem::Model& model, wem::Document& document) {
    const OwModelAdapter::Geoset& geoset = adapter.Geosets()[g];
    const std::pair<u32, u32> key{geoset.piece, geoset.surface};
    if (const auto found = table.slotOf.find(key); found != table.slotOf.end())
        return found->second;
    const Desc& desc = adapter.SurfaceOf(g).desc;
    const OwModelAdapter::GeosetMaps maps = adapter.MapsOf(g);
    const std::vector<u64>& keys = adapter.Pieces()[geoset.piece].model.materialKeys;

    wem::Material material;
    char name[32] = "material";
    if (geoset.surface < keys.size())
        std::snprintf(name, sizeof(name), "material_%016llx", static_cast<unsigned long long>(keys[geoset.surface]));
    material.name = shared::UniqueName(name, table.names);
    wem::CommonMaterial& common = material.InitCommon();
    common.body = wem::PbrDeferredBody{};
    wem::PbrDeferredBody& body = *common.pbr();
    const auto bind = [&](wem::PbrSlot slot, i32 map, wem::ColorSpace space, u8 uvSet) {
        if (map < 0)
            return false;
        wem::TextureInput input;
        input.texture = TextureFor(textures[static_cast<usize>(map)].sharedKey, space, table, document);
        input.colorSpace = space;
        input.uvSet = uvSet;
        if (uvSet == 0) {
            input.uvTransform.m[0][0] = desc.uvScale.x;
            input.uvTransform.m[1][1] = desc.uvScale.y;
        }
        body.set(slot, input);
        return true;
    };
    if (!bind(wem::PbrSlot::BaseColor, maps.baseColor, wem::ColorSpace::Srgb, 0)) {
        // Grey, or nothing but the light it gives (ow_standard.slang).
        const f32 grey = maps.emission >= 0 && !desc.emissionIsMask ? 0.0f : 0.5f;
        body.baseColorFactor = {grey, grey, grey, 1.0f};
    }
    bind(wem::PbrSlot::Normal, maps.normal, wem::ColorSpace::Linear, 0);
    if (!bind(wem::PbrSlot::Orm, maps.packed, wem::ColorSpace::Linear, 0)) {
        body.roughnessFactor = desc.kind == Desc::Kind::Eye ? 0.08f : 0.7f; // The shading's own.
        body.metallicFactor = 0.0f;
    }
    if (bind(wem::PbrSlot::Emissive, maps.emission, desc.emissionIsMask ? wem::ColorSpace::Linear : wem::ColorSpace::Srgb,
             desc.emissionUvSet))
        body.emissiveFactor = {desc.emissionScale, desc.emissionScale, desc.emissionScale};
    common.cull = desc.twoSided ? wem::CullMode::None : wem::CullMode::Back;
    if (desc.alpha == Desc::Alpha::Cutout || desc.alpha == Desc::Alpha::Strands) {
        common.blend = wem::BlendMode::AlphaKey;
        common.alphaTestThreshold = Desc::kCutOff;
    } else if (desc.alpha == Desc::Alpha::Blend) {
        common.blend = wem::BlendMode::AlphaBlend;
        common.depth.write = false;
        if (desc.kind == Desc::Kind::Glass) {
            body.baseColorFactor.w = kGlassOpacity;
            ++table.glass;
        }
    }
    table.skin += desc.kind == Desc::Kind::Skin ? 1u : 0u;
    table.hair += desc.kind == Desc::Kind::Hair ? 1u : 0u;

    const u32 slot = model.addSlot(material.name);
    table.set.materials.push_back(std::move(material));
    table.set.resizeBindings(model.materialSlots.size());
    table.set.slotBindings[slot].byLook[0] = static_cast<u32>(table.set.materials.size() - 1);
    table.slotOf.emplace(key, slot);
    return slot;
}

/// What the slots of geoset @p g's material cannot say (ow_wem_maps.h).
void Mark(const OwModelAdapter& adapter, usize g, const std::vector<TextureData>& textures, wem::NativeBag& marks) {
    const Desc& desc = adapter.SurfaceOf(g).desc;
    const OwModelAdapter::GeosetMaps maps = adapter.MapsOf(g);
    marks.set(ow_marks::kKind, static_cast<i64>(desc.kind));
    if (maps.occlusion >= 0 || (desc.baseAlphaIsOcclusion && maps.baseColor >= 0))
        marks.set(ow_marks::kOcclusion, desc.occlusionUvSet + 1);
    if (maps.occlusion >= 0)
        marks.setText(ow_marks::kOcclusion, textures[static_cast<usize>(maps.occlusion)].sharedKey);
    if (desc.opacityUvSet != 0)
        marks.set(ow_marks::kOpacity, desc.opacityUvSet + 1);
    if (desc.opacityFrom == Desc::Opacity::Map && maps.opacity >= 0)
        marks.setText(ow_marks::kOpacity, textures[static_cast<usize>(maps.opacity)].sharedKey);
    if (desc.emissionIsMask && maps.emission >= 0)
        marks.set(ow_marks::kGlowMask, 1);
    if (desc.kind == Desc::Kind::Skin && maps.extra[0] >= 0)
        marks.setText(ow_marks::kAddedColor, textures[static_cast<usize>(maps.extra[0])].sharedKey);
    if (const std::string dye = OwDyeText(desc.hair); !dye.empty()) {
        marks.setText(ow_marks::kDye, dye);
        if (maps.extra[2] >= 0)
            marks.setText(ow_marks::kDyeMask, textures[static_cast<usize>(maps.extra[2])].sharedKey);
    }
    if (desc.kind == Desc::Kind::Standard && maps.extra[0] >= 0)
        if (const std::string rim = OwRimText(desc.rim); !rim.empty()) {
            marks.setText(ow_marks::kRim, rim);
            marks.setText(ow_marks::kRimMask, textures[static_cast<usize>(maps.extra[0])].sharedKey);
        }
}

std::vector<shared::Vertex> VerticesOf(const MeshData& data) {
    std::vector<shared::Vertex> out(data.baked.data.size() / sizeof(BakedVertex));
    for (usize k = 0; k < out.size(); ++k) {
        BakedVertex v;
        std::memcpy(&v, data.baked.data.data() + k * sizeof(v), sizeof(v));
        out[k] = {v.position, v.normal, v.tangent, {v.uv, v.moreUvs[0], v.moreUvs[1]}};
    }
    return out;
}

} // namespace

void NameOwRest(const OwModelAdapter& adapter, std::vector<wem::Clip>& clips) {
    if (adapter.RestSequence() >= 0 && !clips.empty())
        clips.front().name = "Stand";
}

bool ExportOwToWem(OwModelAdapter& adapter, const shared::Sampling& sampling, wem::Document& out,
                   wem::Diagnostics& diagnostics) {
    std::vector<u8> drawn(adapter.Geosets().size(), 0);
    std::vector<u8> with(adapter.Pieces().size(), 0); // The pieces something is drawn of.
    with[0] = 1;
    u32 leftOut = 0;
    for (usize g = 0; g < drawn.size(); ++g) {
        if (!adapter.Shown(g))
            continue;
        if (HasNoMaterial(adapter.SurfaceOf(g).desc.kind)) {
            ++leftOut;
            continue;
        }
        drawn[g] = with[adapter.Geosets()[g].piece] = 1;
    }
    if (std::none_of(drawn.begin(), drawn.end(), [](u8 d) { return d != 0; })) {
        diagnostics.error(wem::DiagCode::Unspecified, "the model shows nothing to export");
        return false;
    }

    wem::Document document;
    document.declare(wem::ProfileId::Generic);
    document.defaultProfile = wem::ProfileId::Generic;
    wem::Model model;
    const std::vector<shared::Node> nodes = NodesOf(adapter, adapter.GetSkeleton().nodeParents, with);
    shared::BuildNodes(nodes, model);
    std::vector<i32> nodeOf(adapter.NodeCount(), -1);
    for (usize n = 0; n < nodes.size(); ++n)
        nodeOf[nodes[n].source] = static_cast<i32>(n);
    const ow::Model& body = adapter.Pieces()[0].model;
    AddPoints(body, std::span(nodeOf).subspan(adapter.FirstNode(0), body.skeleton.bones.size()), model);

    const std::vector<MeshData> meshes = adapter.GetMeshes();
    const std::vector<SkinWeightData> skins = adapter.GetSkinWeights();
    const std::vector<TextureData> textures = adapter.GetTextures();
    MaterialTable materials;
    materials.set.profile = wem::ProfileId::Generic;
    materials.set.looks = wem::LookTable::Single();
    std::set<std::string> meshNames;
    for (usize g = 0; g < drawn.size(); ++g) {
        if (!drawn[g])
            continue;
        const OwModelAdapter::Geoset& from = adapter.Geosets()[g];
        const ow::Submesh& submesh = adapter.Pieces()[from.piece].model.submeshes[from.submesh];
        const std::vector<shared::Vertex> vertices = VerticesOf(meshes[g]);
        shared::Geoset geoset;
        geoset.index = g;
        geoset.name = shared::UniqueName((from.piece > 0 ? Label("carried%u_", from.piece) : std::string()) +
                                             Label("mesh%u", from.submesh),
                                         meshNames);
        geoset.slot = SlotFor(adapter, g, textures, materials, model, document);
        geoset.uvSets = 1;
        for (u32 set = 1; set < ow::kMaxUvSets; ++set)
            if (!submesh.uvs[set].empty() || adapter.SurfaceOf(g).desc.emissionUvSet == set)
                geoset.uvSets = set + 1;
        geoset.vertices = vertices;
        geoset.indices = meshes[g].indices;
        geoset.skin = &skins[g];
        if (!shared::BuildMesh(geoset, nodeOf, model, diagnostics)) {
            diagnostics.warn(wem::DiagCode::Unspecified, "geoset " + std::to_string(g) + " has no triangles to export");
            continue;
        }
        for (wem::MeshSection& section : model.meshes.back().sections)
            Mark(adapter, g, textures, section.native);
    }
    const auto said = [&](u32 count, wem::DiagCode code, const std::string& what) {
        if (count != 0)
            diagnostics.info(code, std::to_string(count) + what);
    };
    said(leftOut, wem::DiagCode::FeatureDropped,
         " mesh(es) left out: the wet layer over an eye, or an effect only the game's own program draws");
    said(materials.glass, wem::DiagCode::LossyKindConversion, " material(s) are glass, and export as a clear tint");
    said(materials.skin, wem::DiagCode::FeatureDropped, " material(s) are skin, without the light that goes through it");
    said(materials.hair, wem::DiagCode::FeatureDropped,
         " material(s) are hair, without the highlights that run across its strands");
    model.profileSets.push_back(std::move(materials.set));

    shared::SetBounds(model, document);
    document.models.push_back(std::move(model));
    // Without the simulation a cloth's bones follow a blend of others, whose
    // shear a key cannot hold: the sampling says how much of it there was.
    if (adapter.Animation())
        shared::BuildClips(adapter, nodes, kOwExportFps, sampling, document, diagnostics);
    NameOwRest(adapter, document.clips);

    wem::RescaleResult rescaled = wem::RescaleDocument(
        document, renderer::profiles::overwatch::OverwatchProfile::kMetresToRendererUnits);
    diagnostics.append(rescaled.diagnostics);
    if (!rescaled.ok) {
        diagnostics.error(wem::DiagCode::Unspecified, "the document could not be restated in the viewer's units");
        return false;
    }
    out = std::move(document);
    return true;
}

} // namespace whiteout::flakes::io
