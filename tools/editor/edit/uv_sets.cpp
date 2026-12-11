#include "edit/uv_sets.h"

#include "edit/edit_session.h"
#include "edit/element_edits.h"

#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/uv/islands.h>
#include <whiteout/models/wem/materials/looks.h>
#include <whiteout/models/wem/native/m3_native.h>
#include <whiteout/models/wem/native/mdx_native.h>

#include <algorithm>
#include <type_traits>

namespace whiteout::flakes::edit {

namespace {

namespace geom = ::whiteout::models::wem::geom;

/// The most any writer can spell, and what Add refuses at.
constexpr u32 kMaxUvSets = 8;

/// M3 says which set a layer reads through its mapping mode, and only four of
/// the modes are a set at all (`m3_native.h`). The other modes are projections
/// and name no set.
std::optional<u32> m3SetOf(wem::native::M3UVMappingMode mode) {
    switch (mode) {
    case wem::native::M3UVMappingMode::ExplicitUV0:
        return 0u;
    case wem::native::M3UVMappingMode::ExplicitUV1:
        return 1u;
    case wem::native::M3UVMappingMode::ExplicitUV2:
        return 2u;
    case wem::native::M3UVMappingMode::ExplicitUV3:
        return 3u;
    default:
        return std::nullopt;
    }
}

std::optional<wem::native::M3UVMappingMode> m3ModeOf(u32 set) {
    switch (set) {
    case 0:
        return wem::native::M3UVMappingMode::ExplicitUV0;
    case 1:
        return wem::native::M3UVMappingMode::ExplicitUV1;
    case 2:
        return wem::native::M3UVMappingMode::ExplicitUV2;
    case 3:
        return wem::native::M3UVMappingMode::ExplicitUV3;
    default:
        // M3 spells four and no more; a set past them cannot be written, and
        // saying so is better than writing the wrong one.
        return std::nullopt;
    }
}

/// The texture layers an M3 material's body holds, in the order the record
/// declares them and present ones only.
///
/// M3 has no layer vector: every kind of body names its slots, and which slots
/// there are depends on the kind. "Layer N" of an M3 material is therefore the
/// N-th slot it actually holds, which is the same order `m3_core.cpp` walks
/// when it derives the common view -- so the number in a refusal means the same
/// thing in both.
template <class M3>
auto m3LayersOf(M3& material) {
    using Layer = std::conditional_t<std::is_const_v<M3>, const wem::native::M3TextureLayer,
                                     wem::native::M3TextureLayer>;
    std::vector<Layer*> out;
    const auto take = [&out](auto& slot) {
        if (slot.has_value()) {
            out.push_back(&*slot);
        }
    };
    const auto takeAll = [&take](auto&&... slots) { (take(slots), ...); };

    if (auto* b = std::get_if<wem::native::M3Standard>(&material.body)) {
        takeAll(b->diffuseLayer, b->decalLayer, b->specularLayer, b->glossLayer, b->emissiveLayer1,
                b->emissiveLayer2, b->environmentLayer, b->environmentMaskLayer, b->alphaLayer1,
                b->alphaLayer2, b->normalLayer, b->heightLayer, b->lightMapLayer,
                b->ambientOcclusionLayer, b->normalBlend1MaskLayer, b->normalBlend2MaskLayer,
                b->normalBlend1Layer, b->normalBlend2Layer);
    } else if (auto* b = std::get_if<wem::native::M3Displacement>(&material.body)) {
        takeAll(b->normalMap, b->strengthMap);
    } else if (auto* b = std::get_if<wem::native::M3Terrain>(&material.body)) {
        takeAll(b->terrainMap);
    } else if (auto* b = std::get_if<wem::native::M3Volume>(&material.body)) {
        takeAll(b->colorMap, b->noiseMap1, b->noiseMap2);
    } else if (auto* b = std::get_if<wem::native::M3Creep>(&material.body)) {
        takeAll(b->maskMap);
    } else if (auto* b = std::get_if<wem::native::M3VolumeNoise>(&material.body)) {
        takeAll(b->colorMap, b->noiseMap1, b->noiseMap2);
    } else if (auto* b = std::get_if<wem::native::M3Stb>(&material.body)) {
        takeAll(b->diffuseMap, b->normalMap, b->specularMap);
    } else if (auto* b = std::get_if<wem::native::M3Reflection>(&material.body)) {
        takeAll(b->normalMap, b->strengthMap, b->blurMask);
    } else if (auto* b = std::get_if<wem::native::M3LensFlare>(&material.body)) {
        takeAll(b->flareMap, b->maskMap);
    }
    // A composite body names other materials rather than textures, and a
    // data-driven one keeps its layers in the property blob: neither reads a UV
    // set through a slot this can point at.
    return out;
}

const wem::CompositeBody* compositeOf(const wem::Material& material) {
    return std::get_if<wem::CompositeBody>(&material.Common().body);
}

} // namespace

u32 LayerCountOf(const wem::Material& material) {
    if (const auto* mdx = std::get_if<wem::native::MdxMaterial>(&material.Native())) {
        return static_cast<u32>(mdx->layers.size());
    }
    if (const auto* m3 = std::get_if<wem::native::M3Material>(&material.Native())) {
        return static_cast<u32>(m3LayersOf(*m3).size());
    }
    if (const wem::CompositeBody* body = compositeOf(material)) {
        return static_cast<u32>(body->layers.size());
    }
    return 0;
}

namespace {

bool samplesNormal(const wem::Material& material, u32 layer) {
    if (const auto* mdx = std::get_if<wem::native::MdxMaterial>(&material.Native())) {
        if (layer >= mdx->layers.size()) {
            return false;
        }
        for (const wem::native::MdxSubTexture& sub : mdx->layers[layer].subTextures) {
            if (sub.slot == wem::native::MdxSlotType::NormalMap) {
                return true;
            }
        }
        return false;
    }
    if (const auto* m3 = std::get_if<wem::native::M3Material>(&material.Native())) {
        // The slots the game shades as a tangent-space normal, as
        // `m3_surface_table.cpp` takes them; an empty one draws nothing.
        const auto layers = m3LayersOf(*m3);
        if (layer >= layers.size() || layers[layer]->texturePath.empty()) {
            return false;
        }
        const wem::native::M3TextureLayer* at = layers[layer];
        const auto is = [at](const auto& slot) { return slot.has_value() && &*slot == at; };
        if (const auto* b = std::get_if<wem::native::M3Standard>(&m3->body)) {
            return is(b->normalLayer) || is(b->normalBlend1Layer) || is(b->normalBlend2Layer);
        }
        if (const auto* b = std::get_if<wem::native::M3Displacement>(&m3->body)) {
            return is(b->normalMap);
        }
        if (const auto* b = std::get_if<wem::native::M3Stb>(&m3->body)) {
            return is(b->normalMap);
        }
        if (const auto* b = std::get_if<wem::native::M3Reflection>(&m3->body)) {
            return is(b->normalMap);
        }
        return false;
    }
    if (material.hasNative()) {
        return false;
    }
    const wem::CompositeBody* body = compositeOf(material);
    return body && layer < body->layers.size() && body->layers[layer].target == wem::SurfaceChannel::Normal;
}

} // namespace

std::vector<u32> NormalMapSets(const wem::Document& document, u32 model) {
    std::vector<u32> out;
    if (model >= document.models.size()) {
        return out;
    }
    for (const wem::ProfileMaterialSet& set : document.models[model].profileSets) {
        for (const wem::Material& material : set.materials) {
            for (u32 layer = 0; layer < LayerCountOf(material); ++layer) {
                if (samplesNormal(material, layer)) {
                    if (const std::optional<u32> reads = LayerUvSet(material, layer)) {
                        out.push_back(*reads);
                    }
                }
            }
        }
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

std::optional<u32> LayerUvSet(const wem::Material& material, u32 layer) {
    if (const auto* mdx = std::get_if<wem::native::MdxMaterial>(&material.Native())) {
        if (layer >= mdx->layers.size()) {
            return std::nullopt;
        }
        return mdx->layers[layer].coordId;
    }
    if (const auto* m3 = std::get_if<wem::native::M3Material>(&material.Native())) {
        const auto layers = m3LayersOf(*m3);
        if (layer >= layers.size()) {
            return std::nullopt;
        }
        return m3SetOf(layers[layer]->uvMapping);
    }
    if (const wem::CompositeBody* body = compositeOf(material)) {
        if (layer >= body->layers.size()) {
            return std::nullopt;
        }
        const wem::TextureInput& input = body->layers[layer].input;
        // A projection makes its own coordinates and reads no set.
        if (input.mapping != wem::UVMappingMode::ExplicitUV) {
            return std::nullopt;
        }
        return input.uvSet;
    }
    return std::nullopt;
}

bool SetLayerUvSet(wem::Material& material, u32 layer, u32 set) {
    if (!LayerUvSet(material, layer).has_value()) {
        return false;
    }
    // The native block is the truth where there is one (§7.1), and the common
    // view is what every other profile reads: both are written, so a material
    // re-derived later says the same thing either way. The block goes back
    // through `SetNativeInSync`, because moving which set a layer reads is a
    // change the common view can state exactly -- it is a number in both.
    const bool wasAuthoritative = material.NativeIsAuthoritative();
    if (const auto* mdx = std::get_if<wem::native::MdxMaterial>(&material.Native())) {
        if (layer >= mdx->layers.size()) {
            return false;
        }
        wem::native::MdxMaterial block = *mdx;
        block.layers[layer].coordId = set;
        if (wasAuthoritative) {
            material.SetNativeAuthoritative(std::move(block));
        } else {
            material.SetNativeInSync(std::move(block));
        }
    } else if (const auto* m3 = std::get_if<wem::native::M3Material>(&material.Native())) {
        const std::optional<wem::native::M3UVMappingMode> mode = m3ModeOf(set);
        if (!mode.has_value()) {
            // M3 spells four sets and no more; writing the wrong one would be
            // worse than saying no.
            return false;
        }
        wem::native::M3Material block = *m3;
        const auto layers = m3LayersOf(block);
        if (layer >= layers.size()) {
            return false;
        }
        layers[layer]->uvMapping = *mode;
        if (wasAuthoritative) {
            material.SetNativeAuthoritative(std::move(block));
        } else {
            material.SetNativeInSync(std::move(block));
        }
    }
    if (auto* body = std::get_if<wem::CompositeBody>(&material.InitCommon().body)) {
        if (layer < body->layers.size() &&
            body->layers[layer].input.mapping == wem::UVMappingMode::ExplicitUV) {
            body->layers[layer].input.uvSet = set;
        }
    }
    return true;
}

std::vector<LayerRef> ReadersOfSet(const wem::Document& document, u32 model, u32 set) {
    std::vector<LayerRef> out;
    if (model >= document.models.size()) {
        return out;
    }
    for (const wem::ProfileMaterialSet& materials : document.models[model].profileSets) {
        for (u32 m = 0; m < materials.materials.size(); ++m) {
            const wem::Material& material = materials.materials[m];
            const u32 layers = LayerCountOf(material);
            for (u32 layer = 0; layer < layers; ++layer) {
                const std::optional<u32> reads = LayerUvSet(material, layer);
                if (reads.has_value() && *reads == set) {
                    out.push_back(LayerRef{materials.profile, m, layer});
                }
            }
        }
    }
    return out;
}

u32 UvSetCount(const wem::Model& model) {
    u32 widest = 0;
    for (const wem::Mesh& mesh : model.meshes) {
        widest = std::max(widest, geom::UvSetCount(mesh.attributes));
    }
    return widest;
}

u32 ExportedUvSets(wem::ProfileId profile) {
    return wem::Profile(profile).maxUvSets;
}

u32 UvsPastM3Range(const wem::Model& model, u32 set) {
    // `M3VertexEncoder`'s clamp, in coordinates.
    constexpr f32 kLow = -32768.0f / 2048.0f;
    constexpr f32 kHigh = 32767.0f / 2048.0f;
    const std::string name = geom::names::uv(set);
    u32 past = 0;
    for (const wem::Mesh& mesh : model.meshes)
        for (const geom::Domain domain : {geom::Domain::Vertex, geom::Domain::Halfedge})
            for (const Vector2f& uv : mesh.attributes.get<Vector2f>(name, domain))
                past += uv.x < kLow || uv.x > kHigh || uv.y < kLow || uv.y > kHigh ? 1u : 0u;
    return past;
}

// ---- The journal entry ---------------------------------------------------------

namespace {

/// Puts the meshes and materials of @p edit back as @p pick says: `before` for
/// an undo, `after` for a redo. One function, so the two cannot drift.
void step(wem::Document& document, const UvSetEdit& edit, u32 model, bool undo) {
    if (model >= document.models.size()) {
        return;
    }
    wem::Model& target = document.models[model];
    for (const UvSetEdit::MeshChange& change : edit.meshes) {
        const std::shared_ptr<const wem::Mesh>& value = undo ? change.before : change.after;
        if (change.mesh < target.meshes.size() && value) {
            target.meshes[change.mesh] = *value;
        }
    }
    for (const UvSetEdit::MaterialChange& change : edit.materials) {
        for (wem::ProfileMaterialSet& materials : target.profileSets) {
            if (materials.profile != change.profile ||
                change.material >= materials.materials.size()) {
                continue;
            }
            materials.materials[change.material] = undo ? change.before : change.after;
        }
    }
}

} // namespace

void Undo(wem::Document& document, const UvSetEdit& edit, u32 model) {
    step(document, edit, model, true);
    // The textures were appended, so undo pops exactly as many as were added:
    // nothing else can have taken an index past them while this entry was the
    // last one (`MaterialValueEdit`'s rule).
    for (std::size_t i = 0; i < edit.textures.size() && !document.textures.empty(); ++i) {
        document.textures.pop_back();
    }
}

void Redo(wem::Document& document, const UvSetEdit& edit, u32 model) {
    for (const wem::TextureRef& texture : edit.textures) {
        document.textures.push_back(texture);
    }
    step(document, edit, model, false);
}

std::vector<u32> MeshesOf(const UvSetEdit& edit) {
    std::vector<u32> out;
    out.reserve(edit.meshes.size());
    for (const UvSetEdit::MeshChange& change : edit.meshes) {
        out.push_back(change.mesh);
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

// ---- Add and Delete ------------------------------------------------------------

namespace {

/// Copies set @p from's four layers onto set @p to, creating them. A layer the
/// source does not have is created empty, which is what a set with no marks or
/// pins means.
/// The four layers of @p set, zero-filled and sized to their domains. Not
/// `EnsureUvSet`: a document mesh has no connectivity, so there are no cuts to
/// derive and no edges to derive them onto. The workspace derives them on the
/// prepared view, where there are.
void ensureSetLayers(wem::Mesh& mesh, u32 set) {
    mesh.attributes.create(geom::names::uv(set), geom::Domain::Halfedge,
                           geom::AttrType::F32x2);
    mesh.attributes.create(geom::names::uvSeam(set), geom::Domain::Edge, geom::AttrType::Bool);
    mesh.attributes.create(geom::names::uvPin(set), geom::Domain::Halfedge,
                           geom::AttrType::Bool);
    mesh.attributes.create(geom::names::uvFree(set), geom::Domain::Face, geom::AttrType::Bool);
}

void copySet(wem::Mesh& mesh, u32 from, u32 to) {
    ensureSetLayers(mesh, from);
    const auto copy = [&](const std::string& source, const std::string& target,
                          geom::Domain domain, geom::AttrType type) {
        // The bytes first: `create` may grow the layer vector, and a pointer
        // into it taken before that is a pointer into the old buffer.
        std::vector<u8> data;
        if (const geom::AttrLayer* layer = mesh.attributes.layer(source, domain)) {
            data = layer->data;
        }
        mesh.attributes.create(target, domain, type);
        geom::AttrLayer* written = mesh.attributes.layer(target, domain);
        if (written != nullptr && written->data.size() == data.size()) {
            written->data = std::move(data);
        }
    };
    copy(geom::names::uv(from), geom::names::uv(to), geom::Domain::Halfedge,
         geom::AttrType::F32x2);
    copy(geom::names::uvSeam(from), geom::names::uvSeam(to), geom::Domain::Edge,
         geom::AttrType::Bool);
    copy(geom::names::uvPin(from), geom::names::uvPin(to), geom::Domain::Halfedge,
         geom::AttrType::Bool);
    copy(geom::names::uvFree(from), geom::names::uvFree(to), geom::Domain::Face,
         geom::AttrType::Bool);
    // Which marks the file brought, where the source knows.
    if (mesh.attributes.has(geom::names::uvFileSeam(from), geom::Domain::Edge))
        copy(geom::names::uvFileSeam(from), geom::names::uvFileSeam(to), geom::Domain::Edge,
             geom::AttrType::Bool);
}

/// Moves set @p from's four layers onto set @p to, leaving @p from without
/// them: the shift Delete makes.
void moveSet(wem::Mesh& mesh, u32 from, u32 to) {
    const auto move = [&](const std::string& source, const std::string& target,
                          geom::Domain domain, geom::AttrType type) {
        std::vector<u8> data;
        {
            const geom::AttrLayer* layer = mesh.attributes.layer(source, domain);
            if (layer == nullptr) {
                mesh.attributes.remove(target, domain);
                return;
            }
            // Copied before `create`, for the reason `copySet` gives.
            data = layer->data;
        }
        mesh.attributes.create(target, domain, type);
        if (geom::AttrLayer* written = mesh.attributes.layer(target, domain)) {
            written->data = std::move(data);
        }
    };
    move(geom::names::uv(from), geom::names::uv(to), geom::Domain::Halfedge,
         geom::AttrType::F32x2);
    move(geom::names::uvSeam(from), geom::names::uvSeam(to), geom::Domain::Edge,
         geom::AttrType::Bool);
    move(geom::names::uvPin(from), geom::names::uvPin(to), geom::Domain::Halfedge,
         geom::AttrType::Bool);
    move(geom::names::uvFree(from), geom::names::uvFree(to), geom::Domain::Face,
         geom::AttrType::Bool);
    move(geom::names::uvFileSeam(from), geom::names::uvFileSeam(to), geom::Domain::Edge,
         geom::AttrType::Bool);
}

void removeSet(wem::Mesh& mesh, u32 set) {
    mesh.attributes.remove(geom::names::uv(set), geom::Domain::Halfedge);
    mesh.attributes.remove(geom::names::uvSeam(set), geom::Domain::Edge);
    mesh.attributes.remove(geom::names::uvPin(set), geom::Domain::Halfedge);
    mesh.attributes.remove(geom::names::uvFree(set), geom::Domain::Face);
    mesh.attributes.remove(geom::names::uvFileSeam(set), geom::Domain::Edge);
}

} // namespace

std::optional<UvSetRefusal> AddUvSet(const ElementScope& scope, u32 active, UvSetEdit& out) {
    wem::Document& document = scope.session.Document();
    const u32 model = scope.session.ModelIndex();
    if (model >= document.models.size()) {
        return UvSetRefusal{"edit.uv.sets.add.refused.none", {}, 0};
    }
    wem::Model& target = document.models[model];
    const u32 count = UvSetCount(target);
    if (count >= kMaxUvSets) {
        return UvSetRefusal{"edit.uv.sets.add.refused.limit", {}, count};
    }

    for (u32 m = 0; m < target.meshes.size(); ++m) {
        wem::Mesh& mesh = target.meshes[m];
        UvSetEdit::MeshChange change;
        change.mesh = m;
        change.before = std::make_shared<const wem::Mesh>(mesh);
        // A mesh short of the model's sets gets the missing ones first, so the
        // run stays contiguous on every mesh and not only on the widest.
        for (u32 set = geom::UvSetCount(mesh.attributes); set < count; ++set) {
            ensureSetLayers(mesh, set);
        }
        copySet(mesh, std::min(active, count - 1), count);
        change.after = std::make_shared<const wem::Mesh>(mesh);
        out.meshes.push_back(std::move(change));
    }
    out.activeAfter = count;
    return std::nullopt;
}

std::optional<UvSetRefusal> DeleteUvSet(const ElementScope& scope, u32 set, UvSetEdit& out) {
    wem::Document& document = scope.session.Document();
    const u32 model = scope.session.ModelIndex();
    if (model >= document.models.size()) {
        return UvSetRefusal{"edit.uv.sets.delete.refused.none", {}, set};
    }
    wem::Model& target = document.models[model];
    const u32 count = UvSetCount(target);
    if (count <= 1 || set >= count) {
        // A mesh with no UVs at all is not a thing this workspace can make.
        return UvSetRefusal{"edit.uv.sets.delete.refused.last", {}, set};
    }
    const std::vector<LayerRef> readers = ReadersOfSet(document, model, set);
    if (!readers.empty()) {
        // Named, because "a material reads it" is not something anyone can act
        // on and "layer 2 of Body reads it" is.
        return UvSetRefusal{"edit.uv.sets.delete.refused.reader", readers.front(), set};
    }

    for (u32 m = 0; m < target.meshes.size(); ++m) {
        wem::Mesh& mesh = target.meshes[m];
        UvSetEdit::MeshChange change;
        change.mesh = m;
        change.before = std::make_shared<const wem::Mesh>(mesh);
        removeSet(mesh, set);
        for (u32 above = set + 1; above < count; ++above) {
            moveSet(mesh, above, above - 1);
        }
        // The top index is left holding what it was moved down from, so it has
        // to go or the run would be as long as it was.
        removeSet(mesh, count - 1);
        change.after = std::make_shared<const wem::Mesh>(mesh);
        out.meshes.push_back(std::move(change));
    }

    // Every reader of a set above the deleted one comes down with it, in all
    // three spellings.
    for (wem::ProfileMaterialSet& materials : target.profileSets) {
        for (u32 m = 0; m < materials.materials.size(); ++m) {
            wem::Material& material = materials.materials[m];
            const u32 layers = LayerCountOf(material);
            wem::Material before = material;
            bool moved = false;
            for (u32 layer = 0; layer < layers; ++layer) {
                const std::optional<u32> reads = LayerUvSet(material, layer);
                if (reads.has_value() && *reads > set) {
                    moved = SetLayerUvSet(material, layer, *reads - 1) || moved;
                }
            }
            if (moved) {
                out.materials.push_back(UvSetEdit::MaterialChange{
                    materials.profile, m, std::move(before), material});
            }
        }
    }
    out.activeAfter = set > 0 ? set - 1 : 0;
    return std::nullopt;
}

} // namespace whiteout::flakes::edit
