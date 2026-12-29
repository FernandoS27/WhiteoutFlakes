#include "io/ow/ow_wem_export.h"

#include "io/ow/ow_animation.h"
#include "io/ow/ow_color_work.h"
#include "io/ow/ow_model_adapter.h"
#include "io/ow/ow_space.h"
#include "io/ow/ow_wem_maps.h"
#include "io/wem/adapter_wem_export.h"
#include "io/wem/wem_export.h"
#include "renderer/profiles/overwatch/overwatch_profile.h"

#include <whiteout/models/wem/diagnostics.h>
#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/retarget.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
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
    u8 color[4];
};
static_assert(sizeof(BakedVertex) == 68, "DescribeOwVertex is 68 bytes");

/// What the viewer's glass hides of what is behind it, seen from the front.
constexpr f32 kGlassOpacity = 0.45f;

/// A highlight and nothing else, a program of its own, a decal without a colour that
/// covers, clouds, or a sky without a picture: none is a surface a material here can say.
bool HasNoMaterial(const Desc& desc) {
    return desc.kind == Desc::Kind::Shell || desc.kind == Desc::Kind::Effect ||
           (desc.kind == Desc::Kind::Decal && !desc.decal.covers()) ||
           desc.opacityFrom == Desc::Opacity::Emission ||
           (desc.kind == Desc::Kind::Unlit && !desc.maps[Desc::kEmission]);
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
    std::map<std::tuple<u32, u32, OwLayerPart>, u32> slotOf; ///< By piece, surface and layer.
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

/// By the names a listfile has: `broken`, `pulse_pistol_mesh0`. What has none is numbered.
std::string MeshName(const OwModelAdapter& adapter, const OwModelAdapter::Geoset& geoset) {
    const std::string& piece = adapter.Pieces()[geoset.piece].name;
    std::string out = geoset.piece == 0 ? std::string()
                      : piece.empty()   ? Label("carried%u_", geoset.piece)
                                        : piece + "_";
    const std::string* part =
        geoset.anyOf.size() == 1 ? &adapter.Parts()[geoset.anyOf[0]].name : nullptr;
    return out + (part && !part->empty() ? *part : Label("mesh%u", geoset.submesh));
}

/// Which of its maps a layer of a surface is made of.
struct PlainMaps {
    Desc::Map base = Desc::kBaseColor;
    Desc::Map normal = Desc::kNormal;
    Desc::Map packed = Desc::kPacked;
};
PlainMaps PlainOf(const Desc& desc, OwLayerPart part) {
    if (part == OwLayerPart::Upper)
        return {Desc::kLayerColor, Desc::kLayerNormal, Desc::kLayerPacked};
    // A team's glass is the grey of its paint, which a ramp makes a colour.
    if (desc.kind == Desc::Kind::Glass && desc.glass.team != OwGlassDesc::Team::None)
        return {.base = Desc::kGlassPaint};
    return {};
}

/// How much is left, on the whole, of what is seen the less the more it is seen from the side,
/// or the other way round: a sphere's mean facing is two thirds.
f32 MeanSeen(const OwSeenThroughDesc& seen) {
    if (!seen.on || seen.curved())
        return 1.0f;
    const auto mean = [](const OwSeenThroughDesc::Part& part) { return part.least + part.facing * (2.0f / 3.0f); };
    return std::clamp(mean(seen.times) + mean(seen.plus), 0.0f, 1.0f);
}

/// The slot @p part of geoset @p g draws with, its material made on first use.
u32 SlotFor(const OwModelAdapter& adapter, usize g, OwLayerPart part, const std::vector<TextureData>& textures,
            MaterialTable& table, wem::Model& model, wem::Document& document) {
    const OwModelAdapter::Geoset& geoset = adapter.Geosets()[g];
    const std::tuple key{geoset.piece, geoset.surface, part};
    if (const auto found = table.slotOf.find(key); found != table.slotOf.end())
        return found->second;
    const Desc& desc = adapter.SurfaceOf(g).desc;
    const OwModelAdapter::GeosetMaps maps = adapter.MapsOf(g);
    const std::vector<u64>& keys = adapter.Pieces()[geoset.piece].model.materialKeys;

    wem::Material material;
    char name[32] = "material";
    if (geoset.surface < keys.size())
        std::snprintf(name, sizeof(name), "material_%016llx", static_cast<unsigned long long>(keys[geoset.surface]));
    material.name = shared::UniqueName(name + std::string(part == OwLayerPart::Upper ? "_over" : ""), table.names);
    wem::CommonMaterial& common = material.InitCommon();
    common.body = wem::PbrDeferredBody{};
    wem::PbrDeferredBody& body = *common.pbr();
    const auto bind = [&](wem::PbrSlot slot, Desc::Map map) {
        if (maps[map] < 0)
            return false;
        const OwMap& from = desc.maps[map];
        const wem::ColorSpace space = from.color ? wem::ColorSpace::Srgb : wem::ColorSpace::Linear;
        wem::TextureInput input;
        input.texture = TextureFor(textures[static_cast<usize>(maps[map])].sharedKey, space, table, document);
        input.colorSpace = space;
        input.uvSet = from.uvSet;
        input.uvTransform.m[0][0] = from.scale.x;
        input.uvTransform.m[1][1] = from.scale.y;
        input.uvTransform.m[0][2] = from.offset.x;
        input.uvTransform.m[1][2] = from.offset.y;
        body.set(slot, input);
        return true;
    };
    const bool glass = desc.kind == Desc::Kind::Glass;
    // Glass that takes nothing from the light is only what is painted on it, as the
    // shadow under a hero's eyelid is.
    const bool paint = glass && desc.glass.team == OwGlassDesc::Team::None && desc.glass.thickness == 0.0f &&
                       maps[Desc::kGlassPaint] >= 0;
    const PlainMaps plain = PlainOf(desc, part);
    if (!bind(wem::PbrSlot::BaseColor, paint ? Desc::kGlassPaint : plain.base)) {
        // Grey, clear, or nothing but the light it gives (ow_material.slang).
        const bool light = desc.kind == Desc::Kind::Unlit || (desc.emits() && maps[Desc::kEmission] >= 0 && !desc.emissionIsMask);
        const f32 grey = light ? 0.0f : glass ? 1.0f : 0.5f;
        body.baseColorFactor = {grey, grey, grey, 1.0f};
    }
    bind(wem::PbrSlot::Normal, plain.normal);
    if (!bind(wem::PbrSlot::Orm, plain.packed)) {
        body.roughnessFactor = desc.kind == Desc::Kind::Eye ? 0.08f : 0.7f; // The shading's own.
        body.metallicFactor = 0.0f;
    }
    if (desc.emits() && bind(wem::PbrSlot::Emissive, Desc::kEmission))
        body.emissiveFactor = {desc.emissionScale * desc.emissionTint.x, desc.emissionScale * desc.emissionTint.y,
                               desc.emissionScale * desc.emissionTint.z};
    common.cull = desc.twoSided ? wem::CullMode::None : wem::CullMode::Back;
    if (desc.alpha == Desc::Alpha::Cutout || desc.alpha == Desc::Alpha::Strands) {
        common.blend = wem::BlendMode::AlphaKey;
        common.alphaTestThreshold = Desc::kCutOff;
    } else if (desc.alpha == Desc::Alpha::Blend) {
        common.blend = desc.over == Desc::Over::Add ? wem::BlendMode::Additive : wem::BlendMode::AlphaBlend;
        common.depth.write = false;
        if (glass) {
            if (!paint)
                body.baseColorFactor.w = kGlassOpacity;
            ++table.glass;
        }
        body.baseColorFactor.w *= MeanSeen(desc.seenThrough);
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

/// The tints of gear by the angle, those that come up at the edge, as the rims they are.
std::array<Desc::RimTint, 2> RimsOf(const OwGearDesc& gear) {
    std::array<Desc::RimTint, 2> out;
    if (gear.tintByMap)
        return out;
    for (usize i = 0; i < out.size(); ++i)
        out[i] = {gear.tints[gear.oneRim > 0.0f ? 0 : i].color,
                  gear.oneRim > 0.0f ? gear.oneRim : std::max(gear.tints[i].power, 0.0f)};
    return out;
}

/// What the slots of the material that @p part of geoset @p g has cannot say (ow_wem_maps.h).
void Mark(const OwModelAdapter& adapter, usize g, OwLayerPart part, const std::vector<TextureData>& textures,
          wem::NativeBag& marks) {
    const Desc& desc = adapter.SurfaceOf(g).desc;
    const OwModelAdapter::GeosetMaps maps = adapter.MapsOf(g);
    const auto nameMap = [&](const char* mark, Desc::Map map) {
        marks.setText(mark, textures[static_cast<usize>(maps[map])].sharedKey);
    };
    marks.set(ow_marks::kKind, static_cast<i64>(desc.kind));
    const std::string work = OwColorWorkText(OwColorWorkOf(desc, part, PlainOf(desc, part).base, [&](Desc::Map map) {
        return maps[map] >= 0 ? textures[static_cast<usize>(maps[map])].sharedKey : std::string();
    }));
    if (!work.empty())
        marks.setText(ow_marks::kWork, work);
    if (part == OwLayerPart::Upper)
        return; // It has nothing but its plain maps.
    const bool occludes = desc.occludes() && maps[Desc::kOcclusion] >= 0;
    if (occludes || (desc.baseAlphaIsOcclusion && maps[Desc::kBaseColor] >= 0))
        marks.set(ow_marks::kOcclusion, desc.maps[Desc::kOcclusion].uvSet + 1);
    if (occludes)
        nameMap(ow_marks::kOcclusion, Desc::kOcclusion);
    if (desc.opacityFrom != Desc::Opacity::None && desc.maps[Desc::kOpacity].uvSet != 0)
        marks.set(ow_marks::kOpacity, desc.maps[Desc::kOpacity].uvSet + 1);
    if (desc.opacityFrom == Desc::Opacity::Map && maps[Desc::kOpacity] >= 0)
        nameMap(ow_marks::kOpacity, Desc::kOpacity);
    if (desc.emissionIsMask && maps[Desc::kEmission] >= 0)
        marks.set(ow_marks::kGlowMask, desc.emissionIsLinear ? 2 : 1);
    if (desc.packing != Desc::Packing::Usual)
        marks.set(ow_marks::kPacking, static_cast<i64>(desc.packing));
    if (desc.kind == Desc::Kind::Skin && maps[Desc::kSkinColor] >= 0)
        nameMap(ow_marks::kAddedColor, Desc::kSkinColor);
    if (const std::string dye = OwDyeText(desc.hair); !dye.empty()) {
        marks.setText(ow_marks::kDye, dye);
        if (maps[Desc::kDyeMask] >= 0)
            nameMap(ow_marks::kDyeMask, Desc::kDyeMask);
    }
    if (desc.glowColor && desc.emissionIsMask)
        marks.setText(ow_marks::kGlowColor, OwRimText({Desc::RimTint{*desc.glowColor, 1.0f}, {}}));
    if (desc.kind == Desc::Kind::Standard && maps[Desc::kRimMask] >= 0)
        if (const std::string rim = OwRimText(desc.gear.dressed ? RimsOf(desc.gear) : desc.rim); !rim.empty()) {
            marks.setText(ow_marks::kRim, rim);
            nameMap(ow_marks::kRimMask, Desc::kRimMask);
        }
}

std::vector<shared::Vertex> VerticesOf(const MeshData& data) {
    std::vector<shared::Vertex> out(data.baked.data.size() / sizeof(BakedVertex));
    for (usize k = 0; k < out.size(); ++k) {
        BakedVertex v;
        std::memcpy(&v, data.baked.data.data() + k * sizeof(v), sizeof(v));
        out[k] = {v.position, v.normal, v.tangent, {v.uv, v.moreUvs[0], v.moreUvs[1]}, v.color[0] / 255.0f};
    }
    return out;
}

/// The triangles of @p data that show more of one of the two layers of @p desc than of the
/// other: no format mixes two materials across a triangle. The height is taken as in its middle.
std::array<std::vector<u32>, 2> SplitByLayer(const MeshData& data, const Desc& desc) {
    const Desc::Layers& layers = desc.layers;
    const Vector3f toward = OwToRenderer(layers.liesToward);
    const auto upperAt = [&](u32 vertex) {
        BakedVertex v;
        std::memcpy(&v, data.baked.data.data() + usize{vertex} * sizeof(v), sizeof(v));
        const f32 alpha = v.color[3] / 255.0f;
        const f32 there = std::clamp(std::fabs(layers.lies.x) * (v.normal.x * toward.x + v.normal.y * toward.y +
                                                                 v.normal.z * toward.z) + layers.lies.y, 0.0f, 1.0f);
        const f32 height = 0.5f + (layers.lies.x > 0.0f ? there : layers.lies.x < 0.0f ? -there : 0.0f);
        return std::clamp(alpha + (height + alpha - 1.0f) / std::clamp(v.color[1] / 255.0f, 0.01f, 1.0f), 0.0f, 1.0f);
    };
    std::array<std::vector<u32>, 2> out;
    const usize count = data.baked.data.size() / sizeof(BakedVertex);
    for (usize i = 0; i + 2 < data.indices.size(); i += 3) {
        const u32* const c = &data.indices[i];
        if (c[0] >= count || c[1] >= count || c[2] >= count)
            continue;
        std::vector<u32>& to = out[upperAt(c[0]) + upperAt(c[1]) + upperAt(c[2]) > 1.5f ? 1 : 0];
        to.insert(to.end(), c, c + 3);
    }
    return out;
}

/// The vertices @p indices use of all of a geoset's, and what they deform by.
struct UsedVertices {
    std::vector<shared::Vertex> vertices;
    SkinWeightData skin;
    std::vector<u32> indices;
};
UsedVertices UsedOf(const std::vector<shared::Vertex>& all, const SkinWeightData& skin, const std::vector<u32>& indices) {
    UsedVertices out;
    std::vector<u32> placeOf(all.size(), ~0u);
    const bool weighted = skin.influences.size() == all.size();
    for (const u32 index : indices) {
        if (placeOf[index] == ~0u) {
            placeOf[index] = static_cast<u32>(out.vertices.size());
            out.vertices.push_back(all[index]);
            if (weighted)
                out.skin.influences.push_back(skin.influences[index]);
        }
        out.indices.push_back(placeOf[index]);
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
        if (HasNoMaterial(adapter.SurfaceOf(g).desc)) {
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
    u32 layeredMeshes = 0;
    for (usize g = 0; g < drawn.size(); ++g) {
        if (!drawn[g])
            continue;
        const OwModelAdapter::Geoset& from = adapter.Geosets()[g];
        const ow::Submesh& submesh = adapter.Pieces()[from.piece].model.submeshes[from.submesh];
        const Desc& desc = adapter.SurfaceOf(g).desc;
        const std::vector<shared::Vertex> vertices = VerticesOf(meshes[g]);
        const bool layered = desc.layers.upper && adapter.MapsOf(g)[Desc::kLayerColor] >= 0;
        layeredMeshes += layered ? 1u : 0u;
        std::array<std::vector<u32>, 2> parts;
        if (layered)
            parts = SplitByLayer(meshes[g], desc);
        bool any = false;
        for (const OwLayerPart part : {OwLayerPart::Lower, OwLayerPart::Upper}) {
            const std::vector<u32>& indices = layered ? parts[static_cast<usize>(part)] : meshes[g].indices;
            if (part == OwLayerPart::Upper && !layered)
                break;
            if (layered && indices.empty())
                continue;
            const UsedVertices used = layered ? UsedOf(vertices, skins[g], indices) : UsedVertices();
            shared::Geoset geoset;
            geoset.index = g;
            geoset.name = shared::UniqueName(
                MeshName(adapter, from) + (part == OwLayerPart::Upper ? "_over" : ""), meshNames);
            geoset.slot = SlotFor(adapter, g, part, textures, materials, model, document);
            geoset.uvSets = 1;
            for (u32 set = 1; set < ow::kMaxUvSets; ++set)
                if (!submesh.uvs[set].empty() || desc.maps[Desc::kEmission].uvSet == set)
                    geoset.uvSets = set + 1;
            geoset.occluded = desc.vertexOcclusion;
            geoset.vertices = layered ? used.vertices : vertices;
            geoset.indices = layered ? used.indices : indices;
            geoset.skin = layered ? &used.skin : &skins[g];
            if (!shared::BuildMesh(geoset, nodeOf, model, diagnostics))
                continue;
            any = true;
            for (wem::MeshSection& section : model.meshes.back().sections)
                Mark(adapter, g, part, textures, section.native);
        }
        if (!any)
            diagnostics.warn(wem::DiagCode::Unspecified, "geoset " + std::to_string(g) + " has no triangles to export");
    }
    const auto said = [&](u32 count, wem::DiagCode code, const std::string& what) {
        if (count != 0)
            diagnostics.info(code, std::to_string(count) + what);
    };
    said(leftOut, wem::DiagCode::FeatureDropped,
         " mesh(es) left out: the wet layer over an eye, or an effect only the game's own program draws");
    said(layeredMeshes, wem::DiagCode::LossyKindConversion,
         " mesh(es) have two layers painted over each other: each triangle is of the one that covers more of it");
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
