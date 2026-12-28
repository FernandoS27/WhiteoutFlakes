#include "renderer/model/render_model.h"

#include "renderer/profiles/wc3/wc3_surface_table.h"

#include <algorithm>
#include <cstring>

namespace whiteout::flakes::renderer::model {

using namespace ::whiteout::flakes::renderer::effects;

void RenderModel::ApplyViewHidden() {
    for (GPUGeoset& geo : gpuGeosets) {
        geo.viewHidden = std::binary_search(viewHiddenGeosets.begin(), viewHiddenGeosets.end(), geo.geosetId);
        geo.seeThrough = std::binary_search(seeThroughGeosets.begin(), seeThroughGeosets.end(), geo.geosetId);
    }
}

void RenderModel::ApplyGeosetStates(const FrameState& state) {
    for (i32 i = 0; i < (i32)state.geosetTransforms.size() && i < (i32)gpuGeosets.size(); i++)
        gpuGeosets[i].worldMatrix = state.geosetTransforms[i];

    for (i32 i = 0; i < (i32)state.geosetAlphas.size() && i < (i32)gpuGeosets.size(); i++)
        gpuGeosets[i].geosetAlpha = state.geosetAlphas[i];

    for (i32 i = 0; i < (i32)state.geosetHidden.size() && i < (i32)gpuGeosets.size(); i++)
        gpuGeosets[i].hidden = state.geosetHidden[i] != 0;

    geosetSortPoints = state.geosetSortPoints;

    // A geoset the state colours nothing (an `.m3` has no geoset colour) is
    // white again each frame: the host's scales below multiply this value.
    for (i32 i = 0; i < (i32)gpuGeosets.size(); i++)
        gpuGeosets[i].geosetColor = i < (i32)state.geosetColors.size() ? state.geosetColors[i] : Vector3f{1, 1, 1};

    for (i32 i = 0; i < (i32)state.geosetDyes.size() && i < (i32)gpuGeosets.size(); i++)
        gpuGeosets[i].dye = state.geosetDyes[i];
}

void RenderModel::ApplyGeosetTintOverrides(std::span<const GeosetTintOverride> overrides) {
    // By id: the states above are positional, and a host names a geoset by the
    // id its export map gave it.
    for (const GeosetTintOverride& o : overrides) {
        for (GPUGeoset& geo : gpuGeosets) {
            if (geo.geosetId != o.geosetId)
                continue;
            geo.geosetColor = o.color;
            geo.geosetAlpha = o.alpha;
        }
    }
}

void RenderModel::ApplyLayerUvOverrides(std::span<const LayerUvOverride> overrides) {
    layerUvOverrides.assign(overrides.begin(), overrides.end());
}

const LayerUvOverride* RenderModel::LayerUvOverrideOf(i32 materialId, i32 layerIndex) const {
    for (const LayerUvOverride& o : layerUvOverrides)
        if (o.materialId == materialId && o.layerIndex == layerIndex)
            return &o;
    return nullptr;
}

void RenderModel::ApplyGeosetColorScales(std::span<const GeosetColorScale> scales) {
    for (const GeosetColorScale& s : scales) {
        for (GPUGeoset& geo : gpuGeosets) {
            if (geo.geosetId != s.geosetId)
                continue;
            geo.geosetColor = {geo.geosetColor.x * s.scale.x, geo.geosetColor.y * s.scale.y,
                               geo.geosetColor.z * s.scale.z};
        }
    }
}

bool RenderModel::SetGeosetMarks(std::span<const core::GeosetMark> marks) {
    std::vector<core::GeosetMark> sorted;
    sorted.reserve(marks.size());
    for (const core::GeosetMark& m : marks)
        if (m.flags != 0)
            sorted.push_back(m);
    std::stable_sort(sorted.begin(), sorted.end(),
                     [](const core::GeosetMark& a, const core::GeosetMark& b) {
                         return a.geosetId < b.geosetId;
                     });
    // Two entries for one geoset combine, as two flags on one element would.
    std::vector<core::GeosetMark> merged;
    for (const core::GeosetMark& m : sorted) {
        if (!merged.empty() && merged.back().geosetId == m.geosetId)
            merged.back().flags |= m.flags;
        else
            merged.push_back(m);
    }
    if (merged == geosetMarks)
        return false;
    geosetMarks = std::move(merged);
    return true;
}

void RenderModel::ApplyLayerStates(const FrameState& state) {

    // Sized to the highest surface the source reported, not to the table:
    // a source may animate fewer surfaces than the table holds, and a reader
    // falls back to the table's constant for anything past the end.
    i32 maxSurface = -1;
    for (const auto& ss : state.surfaceStates)
        maxSurface = std::max(maxSurface, ss.surface);
    surfaceAnim.assign(static_cast<usize>(maxSurface + 1), SurfaceAnim{});
    for (const auto& ss : state.surfaceStates) {
        if (ss.surface < 0 || ss.surface > maxSurface)
            continue;
        auto& e = surfaceAnim[static_cast<usize>(ss.surface)];
        e.color = ss.color;
        e.alpha = ss.alpha;
        for (i32 k = 0; k < 4; ++k)
            e.unitWeights[k] = ss.unitWeights[k];
    }

    matTexAnim.clear();
    for (auto& ta : state.texAnims) {
        i32 key = ta.materialId * 1000 + ta.layerIndex;
        matTexAnim[key] = {ta.uOff, ta.vOff, ta.uTile, ta.vTile, ta.rotation};
    }

    i32 maxTexAnimId = -1;
    for (auto& tam : state.texAnimMatrices) {
        if (tam.textureAnimId > maxTexAnimId)
            maxTexAnimId = tam.textureAnimId;
    }
    texAnimPalette.assign(std::max(0, maxTexAnimId + 1),
                          TexAnimPaletteEntry{{1.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f, 0.0f}});
    for (auto& tam : state.texAnimMatrices) {
        if (tam.textureAnimId < 0 || tam.textureAnimId > maxTexAnimId)
            continue;
        auto& e = texAnimPalette[tam.textureAnimId];
        for (i32 k = 0; k < 4; ++k) {
            e.row0[k] = tam.row0[k];
            e.row1[k] = tam.row1[k];
        }
    }

    i32 maxMapAlphaId = -1;
    for (const auto& ma : state.layerMapAlphas)
        maxMapAlphaId = std::max(maxMapAlphaId, ma.layerId);
    layerMapAlphaPalette.assign(static_cast<usize>(maxMapAlphaId + 1), kNoLayerMapAlpha);
    for (const auto& ma : state.layerMapAlphas) {
        if (ma.layerId >= 0)
            layerMapAlphaPalette[static_cast<usize>(ma.layerId)] = ma.alpha;
    }

    i32 maxLayerColorId = -1;
    for (const auto& lc : state.layerColors)
        maxLayerColorId = std::max(maxLayerColorId, lc.layerId);
    layerColorPalette.assign(static_cast<usize>(maxLayerColorId + 1), LayerColorEntry{});
    for (const auto& lc : state.layerColors) {
        if (lc.layerId < 0)
            continue;
        auto& e = layerColorPalette[static_cast<usize>(lc.layerId)];
        for (i32 k = 0; k < 4; ++k)
            e.color[k] = lc.color[k];
        e.multiply = lc.multiply;
        e.add = lc.add;
        e.driven = true;
    }

    // The animated half of the material. It lives in the table because the
    // submission path reads it from there, but it is rewritten every frame —
    // which is why Wc3SurfaceTable is mutable rather than build-once. An actor
    // whose table hasn't been built yet has nothing to animate; the empty
    // stand-in keeps the loops below bounds-checked without a branch each.
    static const std::vector<GPUMaterial> kNoMaterials;
    // Only Warcraft III keeps its animated material state in the surface table.
    // An `.m2` or `.m3` actor has its own product's table here, so asking for
    // WC3's is a product-boundary crossing rather than the benign "no table
    // yet" case — check the product first, which is the contract
    // ISurfaceTable::Product documents. Casting unconditionally tripped
    // SurfaceTableCast's assert on every M3/M2 actor from the frame their
    // surface tables started being built; the release path was already null
    // here, so nothing about what gets drawn changes.
    auto* table =
        (surfaceTable && surfaceTable->Product() == profiles::wc3::Wc3SurfaceTable::kProduct)
            ? core::SurfaceTableCast<profiles::wc3::Wc3SurfaceTable>(surfaceTable.get())
            : nullptr;
    auto& gpuMaterials =
        table ? table->Materials() : const_cast<std::vector<GPUMaterial>&>(kNoMaterials);
    for (auto& la : state.layerAlphas) {
        if (la.materialId >= 0 && la.materialId < (i32)gpuMaterials.size()) {
            auto& layers = gpuMaterials[la.materialId].cpu.layers;
            if (la.layerIndex >= 0 && la.layerIndex < (i32)layers.size())
                layers[la.layerIndex].alpha = la.alpha;
        }
    }

    for (auto& lt : state.layerTextureIds) {
        if (lt.materialId < 0 || lt.materialId >= (i32)gpuMaterials.size())
            continue;
        auto& layers = gpuMaterials[lt.materialId].cpu.layers;
        if (lt.layerIndex < 0 || lt.layerIndex >= (i32)layers.size())
            continue;
        auto& L = layers[lt.layerIndex];
        switch (lt.slot) {
        case FrameState::LayerTexSlot::Diffuse:
            L.textureId = lt.textureId;
            break;
        case FrameState::LayerTexSlot::Normal:
            L.normalMapId = lt.textureId;
            break;
        case FrameState::LayerTexSlot::ORM:
            L.ormMapId = lt.textureId;
            break;
        case FrameState::LayerTexSlot::Emissive:
            L.emissiveMapId = lt.textureId;
            break;
        case FrameState::LayerTexSlot::TeamColor:

            if (L.teamColorMapId != kHdTeamColorActive)
                L.teamColorMapId = lt.textureId;
            break;
        }
    }

    for (auto& lf : state.layerFresnels) {
        if (lf.materialId >= 0 && lf.materialId < (i32)gpuMaterials.size()) {
            auto& layers = gpuMaterials[lf.materialId].cpu.layers;
            if (lf.layerIndex >= 0 && lf.layerIndex < (i32)layers.size()) {
                auto& L = layers[lf.layerIndex];
                L.fresnelColor = lf.fresnelColor;
                L.fresnelOpacity = lf.fresnelOpacity;
                L.fresnelTeamColor = lf.fresnelTeamColor;
                L.emissiveGain = lf.emissiveGain;
            }
        }
    }

    activeLights = state.lights;
    cameraPoses = state.cameras;
    compositeWeights = state.compositeWeights;
    volumeDensities = state.volumeDensities;
    displaceStrengths = state.displaceStrengths;
    reflections = state.reflections;
    volumeNoises = state.volumeNoises;
    activeLensFlares = state.lensFlares;
}

std::shared_ptr<const MeshOverlaySource> MakeMeshOverlaySource(const MeshData& mesh) {
    auto src = std::make_shared<MeshOverlaySource>();
    src->positions = mesh.positions;
    if (mesh.normals.size() == mesh.positions.size())
        src->normals = mesh.normals;
    src->indices = mesh.indices;

    // `.m3` carries its weights inside the record, so no bone stream will be
    // built for the overlay to re-pack from. Only the byte formats the adapters
    // write are read; anything else leaves the overlay rigid.
    if (!mesh.baked.Valid())
        return src;
    const VertexAttribute* weights = nullptr;
    const VertexAttribute* indices = nullptr;
    const VertexAttribute* normal = nullptr;
    for (const auto& a : mesh.baked.attributes) {
        if (a.semantic == VertexSemantic::BoneWeights && a.semanticIndex == 0)
            weights = &a;
        else if (a.semantic == VertexSemantic::BoneIndices && a.semanticIndex == 0)
            indices = &a;
        else if (a.semantic == VertexSemantic::Normal && a.semanticIndex == 0)
            normal = &a;
    }
    const u32 count = mesh.baked.VertexCount();
    const u32 stride = mesh.baked.stride;

    // A record that carries its normals alone (`.m3`, the WoW and Diablo III
    // formats): See-Through shades by them, so they are read back out.
    const bool floatNormal = normal && normal->format == gfx::Format::R32G32B32_FLOAT &&
                             normal->offset + sizeof(Vector3f) <= stride;
    const bool unitNormal = normal && normal->encoding == VertexEncoding::M3Unit &&
                            normal->offset + 3u <= stride;
    if (src->normals.empty() && count == src->positions.size() && (floatNormal || unitNormal)) {
        src->normals.resize(count);
        for (u32 v = 0; v < count; ++v) {
            const u8* at = mesh.baked.data.data() + static_cast<usize>(v) * stride + normal->offset;
            if (floatNormal) {
                std::memcpy(&src->normals[v], at, sizeof(Vector3f));
            } else {
                // UNORM8 of v * 0.5 + 0.5 (VertexEncoding::M3Unit).
                const auto axis = [&](u32 k) { return static_cast<f32>(at[k]) / 127.5f - 1.0f; };
                src->normals[v] = {axis(0), axis(1), axis(2)};
            }
        }
    }

    if (!weights || !indices || weights->format != gfx::Format::R8G8B8A8_UNORM ||
        indices->format != gfx::Format::R8G8B8A8_UINT)
        return src;
    if (weights->offset + 4u > stride || indices->offset + 4u > stride)
        return src;
    src->boneWeights.resize(static_cast<usize>(count) * 4);
    src->boneIndices.resize(static_cast<usize>(count) * 4);
    for (u32 v = 0; v < count; ++v) {
        const u8* record = mesh.baked.data.data() + static_cast<usize>(v) * stride;
        std::copy_n(record + weights->offset, 4, src->boneWeights.data() + v * 4);
        std::copy_n(record + indices->offset, 4, src->boneIndices.data() + v * 4);
    }
    return src;
}

} // namespace whiteout::flakes::renderer::model
