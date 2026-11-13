#include "edit/effect_life.h"

#include "edit/material_edits.h"
#include "renderer/particle/sc2/sc2_kernels_build.h"
#include "renderer/sc2/sc2_constants.h"
#include "renderer/sc2/sc2_element_math.h"

#include <whiteout/models/wem/document.h>

#include <algorithm>

namespace whiteout::flakes::edit {

namespace {

namespace native = ::whiteout::models::wem::native;
namespace sc2 = ::whiteout::flakes::renderer::particle::sc2;

constexpr u32 kRandomFlipbookStart = 0x10000u;

/// The block @p slot is bound to in @p profile's set, and its index there.
const native::M3Material* BlockOf(const wem::Model& model, wem::ProfileId profile, u32 slot, u32& index) {
    const wem::ProfileMaterialSet* set = model.setFor(profile);
    if (!set || slot >= set->slotBindings.size() || set->slotBindings[slot].byLook.empty())
        return nullptr;
    index = set->slotBindings[slot].byLook[0];
    return index < set->materials.size() ? std::get_if<native::M3Material>(&set->materials[index].Native()) : nullptr;
}

/// Filled as the runtime counts a layer: a colour, or an image (`M3LayerActive`).
bool Filled(const native::M3TextureLayer& layer) {
    if ((static_cast<u32>(layer.flags) & static_cast<u32>(native::M3TextureLayerFlag::Color)) != 0)
        return true;
    return !layer.texturePath.empty() && layer.texturePath.find_first_not_of('\0') != std::string::npos;
}

f32 Mid(f32 t) {
    return std::min(t, renderer::sc2::kMidTimeCeil);
}

} // namespace

Sc2FlipbookStatus Sc2FlipbookOf(const wem::Document& document, u32 model, wem::ProfileId profile,
                                const wem::Sc2ParticleEmitterPayload& p) {
    Sc2FlipbookStatus out;
    out.grid = p.flipbookColumns != 0 && p.flipbookRows != 0;
    if (model >= document.models.size())
        return out;
    u32 index = ~0u;
    const native::M3Material* block = BlockOf(document.models[model], profile, p.materialSlot, index);
    const auto* standard = block ? std::get_if<native::M3Standard>(&block->body) : nullptr;
    if (!standard)
        return out;
    out.material = index;
    // Any filled layer mapping the flipbook plays it (`M3ParticleFlipbookUv`).
    const std::span<const M3LayerSlot> slots = M3LayerSlots();
    for (usize i = 0; i < slots.size(); ++i) {
        const std::optional<native::M3TextureLayer>& layer = standard->*(slots[i].layer);
        if (!layer || !Filled(*layer))
            continue;
        if (out.layer < 0) {
            out.layer = static_cast<i32>(i);
            // Without the terminator the record keeps, as the renderer reads it.
            if ((static_cast<u32>(layer->flags) & static_cast<u32>(native::M3TextureLayerFlag::Color)) == 0)
                out.texture = layer->texturePath.c_str();
        }
        out.mapped = out.mapped || layer->uvMapping == native::M3UVMappingMode::ParticleFlipbook;
    }
    return out;
}

std::optional<native::M3Material> Sc2FlipbookBlock(const wem::Document& document, u32 model, wem::ProfileId profile,
                                                   const wem::Sc2ParticleEmitterPayload& p) {
    const Sc2FlipbookStatus status = Sc2FlipbookOf(document, model, profile, p);
    if (status.layer < 0)
        return std::nullopt;
    u32 index = ~0u;
    native::M3Material block = *BlockOf(document.models[model], profile, p.materialSlot, index);
    auto& standard = std::get<native::M3Standard>(block.body);
    (standard.*(M3LayerSlots()[static_cast<usize>(status.layer)].layer))->uvMapping =
        native::M3UVMappingMode::ParticleFlipbook;
    return block;
}

std::vector<Sc2LifePoint> Sc2LifeLanes(const wem::Sc2ParticleEmitterPayload& p, const Sc2ElementKeys& keys,
                                       u32 samples, bool flipbookPlays) {
    namespace vs = ::whiteout::flakes::renderer::sc2::vs;
    std::vector<Sc2LifePoint> out;
    samples = std::max(samples, 1u);
    out.reserve(samples + 1);
    // The batch row's mid keys and their plain reciprocals, as uploaded.
    const f32 sizeMid = Mid(p.sizeMidTime), colourMid = Mid(p.colorMidTime), alphaMid = Mid(p.alphaMidTime),
              turnMid = Mid(p.rotationMidTime);
    const i32 sizeMode = static_cast<i32>(p.sizeSmoothing), colourMode = static_cast<i32>(p.colorSmoothing),
              turnMode = static_cast<i32>(p.rotationSmoothing);
    // The cell walk, by the build's own function, the random start off.
    sc2::BatchDesc batch;
    batch.flipbookStartInitIndex = p.flipbookStartInitIndex;
    batch.flipbookStartStopIndex = p.flipbookStartStopIndex;
    batch.flipbookEndInitIndex = p.flipbookEndInitIndex;
    batch.flipbookMidTime = Mid(p.flipbookMidTime);
    batch.flipbookColumns = p.flipbookColumns;
    batch.flipbookRows = p.flipbookRows;
    batch.flipbookColumnFraction = p.flipbookColumnFraction;
    batch.flipbookRowFraction = p.flipbookRowFraction;
    sc2::QuadBatch row;
    sc2::WriteQuadBatch(row, batch, {});
    sc2::QuadFlags flags;
    flags.flipbookUv = flipbookPlays;
    flags.randomFlipbookStart = (p.flags & kRandomFlipbookStart) != 0;
    const sc2::QuadInput input;
    const auto rgb = [&](usize k) { return Vector3f{keys.colour[k].x, keys.colour[k].y, keys.colour[k].z}; };
    for (u32 i = 0; i <= samples; ++i) {
        Sc2LifePoint point;
        point.age = static_cast<f32>(i) / static_cast<f32>(samples);
        const f32 a = point.age;
        // The element's half extent, interpolated, and the full width it draws.
        point.size = 2.0f * vs::InterpolateValue(a, keys.halfSize[0], keys.halfSize[1], keys.halfSize[2], sizeMid,
                                                 1.0f / sizeMid, p.sizeMidHoldTime, sizeMode);
        point.turn = vs::InterpolateValue(a, keys.turn[0], keys.turn[1], keys.turn[2], turnMid, 1.0f / turnMid,
                                          p.rotationMidHoldTime, turnMode);
        point.colour = vs::InterpolateValue3(a, rgb(0), rgb(1), rgb(2), colourMid, 1.0f / colourMid,
                                             p.colorMidHoldTime, colourMode);
        // The alpha has its own mid key and hold, and the colour's mode.
        point.alpha = vs::InterpolateValue(a, keys.colour[0].w, keys.colour[1].w, keys.colour[2].w, alphaMid,
                                           1.0f / alphaMid, p.alphaMidHoldTime, colourMode);
        point.cell = sc2::FlipbookCell(input, a, row, flags);
        out.push_back(point);
    }
    return out;
}

Sc2FlipbookWalk Sc2WalkOf(const wem::Sc2ParticleEmitterPayload& p) {
    return {p.flipbookStartInitIndex, p.flipbookStartStopIndex, p.flipbookEndInitIndex};
}

void SetSc2Walk(wem::Sc2ParticleEmitterPayload& p, const Sc2FlipbookWalk& walk) {
    const auto cell = [](u32 v) { return static_cast<u8>(std::min(v, 255u)); };
    p.flipbookStartInitIndex = cell(walk.start);
    p.flipbookStartStopIndex = cell(walk.mid);
    p.flipbookEndInitIndex = cell(walk.end);
    p.flipbookEndStopIndex = cell(walk.end);
}

} // namespace whiteout::flakes::edit
