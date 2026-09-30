#include "m2_surface_table.h"

#include <whiteout/models/m2/m2.h>

#include <algorithm>
#include <cstring>

namespace whiteout::flakes::renderer::profiles::wow {
namespace {

namespace wm2 = ::whiteout::m2;

// A combo lookup that answers -1 rather than reading off the end. Malformed
// base+stride pairs do occur in shipped data, and one is a missing texture, not
// a crash.
i32 ComboAt(const std::vector<u16>& combos, u32 base, u32 unit) {
    const u64 i = static_cast<u64>(base) + unit;
    return i < combos.size() ? static_cast<i32>(combos[i]) : -1;
}

// The first value of a track's first sequence, which is the whole of it for a
// non-animated one and the bind pose for the rest.
template <class T>
const T* FirstValue(const wm2::AnimationTrack<T>& track) {
    if (track.values.empty() || track.values[0].empty())
        return nullptr;
    return &track.values[0][0];
}

// fixed16: 0 transparent, 0x7FFF opaque.
f32 WeightToAlpha(i16 v) {
    return static_cast<f32>(v) / 32767.0f;
}

// Every batch of one skin, as LOD @p lod's surfaces.
void AppendSkinSurfaces(const wm2::Model& model, const wm2::SkinProfile& skin, u8 lod,
                        bool useCombinerCombos, bool boneWind, std::vector<M2Surface>& out) {
    for (const auto& batch : skin.batches) {
        M2Surface s;
        s.lod = lod;
        s.shaderId = batch.shaderId;
        s.textureCount =
            static_cast<u8>(std::clamp<u32>(batch.textureCount, 1u, kM2MaxTextureUnits));
        s.priorityPlane = batch.priorityPlane;
        s.materialLayer = batch.materialLayer & 7u; // InitElement packs it as (layer << 4) & 0x70
        s.skinSectionIndex = batch.skinSectionIndex;
        s.batchLayer = batch.materialLayer;
        s.sortPush = batch.flags & 3u;
        if (batch.skinSectionIndex < skin.submeshes.size()) {
            const auto& section = skin.submeshes[batch.skinSectionIndex];
            s.centerBone = section.centerBoneIndex;
            s.boneCombo = section.boneComboIndex;
            s.sortCenter = section.sortCenterPosition;
            s.sortRadius = section.sortRadius;
        }
        // 12.1 draws neither kind as geometry: a decal batch becomes a box
        // decal, a projected one goes to the scene's projector.
        if (batch.flags2(model.fileVersion) & static_cast<u16>(wm2::BatchFlags2::Decal))
            s.projection = M2Projection::Decal;
        else if (batch.flags & kM2BatchProjected)
            s.projection = M2Projection::Projected;
        if (s.projection != M2Projection::None && batch.skinSectionIndex < skin.submeshes.size()) {
            const auto& section = skin.submeshes[batch.skinSectionIndex];
            const usize base = hasFlag(model.globalFlags.value, wm2::GlobalFlag::PerSkinVertexBlocks)
                                   ? skin.lodVertexBase
                                   : 0;
            s.projectorValid = section.vertexCount >= 4;
            // A decal reads its first four vertices; a projector, all of them.
            const u32 count =
                s.projection == M2Projection::Decal ? 4u : static_cast<u32>(section.vertexCount);
            for (u32 i = 0; i < count && s.projectorValid; ++i) {
                const usize lookup = static_cast<usize>(section.vertexStart) + i;
                const usize index =
                    lookup < skin.vertices.size() ? base + skin.vertices[lookup] : model.vertices.size();
                if (index >= model.vertices.size()) {
                    s.projectorValid = false;
                    break;
                }
                const auto& mv = model.vertices[index];
                M2DecalVertex dv;
                dv.position = mv.position;
                dv.uv = mv.texCoords[0];
                for (u32 k = 0; k < 4; ++k) {
                    dv.bones[k] = mv.boneIndices[k];
                    dv.weights[k] = mv.boneWeights[k];
                }
                if (i < 4)
                    s.projector[i] = dv;
                if (s.projection == M2Projection::Projected)
                    s.projectorHull.push_back(dv);
            }
            if (!s.projectorValid)
                s.projectorHull.clear();
        }
        // The wind permutation takes `min(boneInfluences, 2)` like every other,
        // and with none it has no bone inputs to sway by.
        if (boneWind) {
            const bool influenced = batch.skinSectionIndex < skin.submeshes.size() &&
                                    skin.submeshes[batch.skinSectionIndex].boneInfluences > 0;
            s.windMode = influenced ? 2 : 1;
        }

        // The material. Global flag 0x08 redirects the *second* texture's
        // material through textureCombinerCombos[shaderId] instead of
        // materialIndex + 1; resolve it now, because CM2Shared::GetEffect does
        // not and a batch that reached the draw path unresolved picks the wrong
        // blend mode.
        u32 materialIndex = batch.materialIndex;
        if (useCombinerCombos && batch.textureCount > 1 &&
            batch.shaderId < model.textureCombinerCombos.size()) {
            materialIndex = model.textureCombinerCombos[batch.shaderId];
        }
        if (materialIndex < model.materials.size()) {
            const auto& mat = model.materials[materialIndex];
            s.blend = M2BlendFromRaw(mat.blendingMode);
            s.materialFlags = mat.flags;
        }
        s.softEdge = (s.materialFlags & kM2SoftEdge) != 0;
        for (const auto& dboc : model.depthBasedOpacityEntries) {
            if (dboc.materialIndex == batch.materialIndex) {
                s.softScale = dboc.scale;
                s.softExponent = dboc.exponent;
                break;
            }
        }
        // EDGF likewise, by the material byte at +14 of its 24-byte entry
        // (`M2Element_DrawBatch`), and only under flags2 0x8.
        if (batch.flags2(model.fileVersion) & kM2BatchFlags2EdgeFade) {
            for (const auto& e : model.edgeFadeEntries) {
                if (e.valueC[2] == batch.materialIndex) {
                    s.edgeFade = {e.value0[0], e.value0[1], e.value8};
                    break;
                }
            }
        }
        // BeginDraw reads the base layer off the batch's own fields, without
        // the 0x08 redirect.
        s.baseBlend = s.blend;
        if (batch.materialLayer != 0 && batch.materialLayer <= batch.materialIndex)
            s.baseBlend = M2BlendFromRaw(
                model.materials[batch.materialIndex - batch.materialLayer].blendingMode);

        for (u32 u = 0; u < s.textureCount; ++u) {
            const i32 tex = ComboAt(model.textureCombos, batch.textureComboIndex, u);
            s.textureId[u] = (tex >= 0 && static_cast<usize>(tex) < model.textures.size()) ? tex : -1;

            const i32 xf =
                ComboAt(model.textureTransformCombos, batch.textureTransformComboIndex, u);
            s.transformId[u] =
                (xf >= 0 && static_cast<usize>(xf) < model.textureTransforms.size()) ? xf : -1;

            const i32 w = ComboAt(model.textureWeightCombos, batch.textureWeightComboIndex, u);
            s.weightId[u] =
                (w >= 0 && static_cast<usize>(w) < model.textureWeights.size()) ? w : -1;

            if (s.weightId[u] >= 0) {
                const auto& track = model.textureWeights[s.weightId[u]].weight;
                if (const i16* v = FirstValue(track))
                    s.unitWeights[u] = WeightToAlpha(*v);
            }
        }

        // Element alpha: the colour track's alpha times the *first* unit's
        // weight — `weightCombos[batch.textureWeightComboIndex]` with no `+ u`,
        // which is all BeginDraw reads. Units above the first reach the shader
        // as the per-unit float4 and nothing else; treating one of *them* as a
        // visibility gate is what emptied `earthspiritsmall`, whose combos are
        // {0, 0, 1} with weight 1 a constant zero — every batch's third unit.
        //
        // Flag 0x40 drops the weight from the product altogether.
        s.ignoreWeights = (batch.flags & 0x40u) != 0;
        f32 elementAlpha = s.ignoreWeights ? 1.0f : s.unitWeights[0];
        s.colorIndex = batch.colorIndex;
        if (s.colorIndex >= 0 && static_cast<usize>(s.colorIndex) < model.colors.size()) {
            const auto& c = model.colors[s.colorIndex];
            if (const Vector3f* rgb = FirstValue(c.color))
                s.elementColor = *rgb;
            if (const i16* a = FirstValue(c.alpha))
                elementAlpha *= WeightToAlpha(*a);
        }
        s.elementAlpha = std::clamp(elementAlpha, 0.0f, 1.0f);

        s.pixelShader = M2PixelShaderFor(s.textureCount, s.shaderId);
        s.vertexShader = M2VertexShaderFor(s.textureCount, s.shaderId);

        out.push_back(s);
    }
}

// The skin's shadow batches (M2_FLAGS_RE.md §5.1h), each with the colour batch
// it was made from: the same section, colour and weight at layer 0. The ids are
// already looked up, as `CM2Model_OptimizeVisibleGeometry` writes them.
void AppendShadowCasters(const wm2::Model& model, const wm2::SkinProfile& skin, u8 lod,
                         const std::vector<M2Surface>& surfaces, std::vector<M2ShadowCaster>& out) {
    for (const auto& b : skin.shadowBatches) {
        M2ShadowCaster c;
        c.lod = lod;
        c.section = b.submeshId;
        c.textureId = b.textureId < model.textures.size() ? static_cast<i32>(b.textureId) : -1;
        c.flags = b.flags;
        c.flags2 = b.flags2;
        const i32 color = b.colorId < model.colors.size() ? static_cast<i32>(b.colorId) : -1;
        const i32 weight =
            b.transparencyId < model.textureWeights.size() ? static_cast<i32>(b.transparencyId) : -1;
        for (usize i = 0; i < surfaces.size(); ++i) {
            const M2Surface& s = surfaces[i];
            if (s.lod == lod && s.skinSectionIndex == b.submeshId)
                c.windMode = s.windMode;
            if (s.lod == lod && s.skinSectionIndex == b.submeshId && s.batchLayer == 0 &&
                s.colorIndex == color && s.weightId[0] == weight) {
                c.surface = static_cast<i32>(i);
                break;
            }
        }
        out.push_back(c);
    }
}

} // namespace

std::vector<const wm2::SkinProfile*> M2LodSkins(const wm2::Model& model, usize profileIndex) {
    std::vector<const wm2::SkinProfile*> out;
    if (profileIndex >= model.skinProfiles.size())
        return out;
    out.push_back(&model.skinProfiles[profileIndex]);
    // LDV1's count, with every `_lod0i` skin it names loaded; otherwise no LODs.
    if (!model.lodProfile)
        return out;
    const usize count = model.lodProfile->effectiveLodLevels();
    if (count < 2 || model.lodProfiles.size() < count - 1)
        return out;
    for (usize i = 0; i + 1 < count; ++i)
        out.push_back(&model.lodProfiles[i]);
    return out;
}

std::unique_ptr<M2SurfaceTable> BuildM2SurfaceTable(const wm2::Model& model, usize profileIndex) {
    auto table = std::make_unique<M2SurfaceTable>();
    const auto skins = M2LodSkins(model, profileIndex);
    if (skins.empty())
        return table;

    // 12.1 loads versions 272-274 and never tests 0x08 there; only an older
    // file reaches this redirect (the parser reads no combos for the rest).
    const bool useCombinerCombos =
        model.fileVersion != 0 && model.fileVersion <= 271 &&
        hasFlag(model.globalFlags.value, wm2::GlobalFlag::UseTextureCombinerCombos);
    table->SetSortsAsOneUnit(hasFlag(model.globalFlags.value, wm2::GlobalFlag::SortAsOneUnit));
    // AFRA: 16 bytes of which 12.1 reads the first float (M2InitChunkedData).
    if (model.animFrameData.size() >= sizeof(f32)) {
        f32 scale = 0.0f;
        std::memcpy(&scale, model.animFrameData.data(), sizeof(f32));
        table->SetAfraFogScale(scale);
    }
    table->SetDecalFlags(
        hasFlag(model.globalFlags.value, wm2::GlobalFlag::DecalsPaintModels),
        M2StencilMark(hasFlag(model.globalFlags.value, wm2::GlobalFlag::StencilMark0x10)));
    const bool boneWind = hasFlag(model.globalFlags.value, wm2::GlobalFlag::BoneWind);
    for (usize lod = 0; lod < skins.size(); ++lod)
        AppendSkinSurfaces(model, *skins[lod], static_cast<u8>(lod), useCombinerCombos, boneWind,
                           table->Surfaces());
    table->SetCastsShadows(
        hasFlag(model.globalFlags.value, wm2::GlobalFlag::MergeBatchesCastShadows));
    for (usize lod = 0; lod < skins.size(); ++lod)
        AppendShadowCasters(model, *skins[lod], static_cast<u8>(lod), table->Surfaces(),
                            table->ShadowCasters());
    return table;
}

core::SurfaceClass M2ClassifySurface(const M2Surface& surface, f32 modelAlpha, f32 elementAlpha,
                                     f32 fade) {
    // BeginDraw forms one scalar — model alpha times the colour track times the
    // weight — and both decisions below read that product, not either factor.
    // 12.1 exempts no blend from the cull.
    //
    // A decal batch leaves before it: BeginDraw prepares the box first, and the
    // box's own alpha is what skips it (M2_FLAGS_RE.md §5.1a).
    if (surface.projection == M2Projection::Decal)
        return {.visible = true, .decal = true};
    const f32 alpha = modelAlpha * elementAlpha;
    if (alpha * fade < kM2CullModelAlpha)
        return {.visible = false};

    core::BlendClass blend = core::BlendClass::Transparent;
    if (alpha >= kM2OpaqueModelAlpha) {
        if (surface.baseBlend == M2Blend::Opaque)
            blend = core::BlendClass::Opaque;
        else if (surface.baseBlend == M2Blend::AlphaKey)
            blend = core::BlendClass::AlphaKey;
    }

    // A transparent batch is drawn twice, a depth-only copy first, unless its
    // own material turns depth writes off without 0x4000.
    // Not a projector's, whose draw is its receivers and never the batch.
    const bool twin = blend == core::BlendClass::Transparent &&
                      surface.projection != M2Projection::Projected &&
                      (surface.materialFlags & (kM2NoDepthWrite | kM2ForceDepthTwin)) !=
                          kM2NoDepthWrite;

    return {.visible = true,
            .blend = blend,
            .needsDepthFill = twin,
            .needsDepthTwin = twin};
}

Vector4f M2ShaderWeights(const M2Surface& surface, const f32* weights) {
    if (!surface.ignoreWeights)
        return {1.0f, 1.0f, 1.0f, 1.0f};
    return {weights[0], weights[1], weights[2], weights[3]};
}

} // namespace whiteout::flakes::renderer::profiles::wow
