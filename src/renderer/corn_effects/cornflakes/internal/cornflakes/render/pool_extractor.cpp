#include <cornflakes/interface/render/pool_extractor.hpp>

#include <algorithm>

namespace whiteout::cornflakes {

namespace {

u8 componentsForSlot(RenderSlot slot, RendererClass cls) noexcept {
    switch (slot) {
    case RenderSlot::Position:
        return 3;
    case RenderSlot::Size:
        return cls == RendererClass::Mesh ? 3 : 1;
    case RenderSlot::Size2:
        return 2;
    case RenderSlot::Enabled:
        return 1;
    case RenderSlot::Orientation:
        return 4;
    case RenderSlot::Axis0:
        return 3;
    case RenderSlot::Axis1:
        return 3;
    case RenderSlot::Rotation:
        return 1;
    case RenderSlot::Color:
        return 4;
    case RenderSlot::TextureID:
    case RenderSlot::TextureU:
    case RenderSlot::Cursor:
    case RenderSlot::SortKey:
        return 1;
    default:
        return 0;
    }
}

const ExternalBinding* lookupBinding(const LayerProgram& layer, std::string_view name) noexcept {
    if (name.empty()) {
        return nullptr;
    }
    if (auto* b = findBindingByName(layer.initProgram.externals, name)) {
        return b;
    }
    if (auto* b = findBindingByName(layer.timeFixedProgram.externals, name)) {
        return b;
    }
    if (auto* b = findBindingByName(layer.timeVaryingProgram.externals, name)) {
        return b;
    }
    return findBindingByName(layer.physicsProgram.externals, name);
}

RenderSource resolveSource(const LayerProgram& layer, std::string_view name, u8 components,
                           std::size_t fieldCount) {
    RenderSource source;
    if (const ExternalBinding* b = lookupBinding(layer, name)) {
        source.components = components;
        const u16 slot = resolveExternalSlot(*b);
        source.slot = slot < fieldCount ? slot : RenderSource::kConstant;
        return source;
    }
    // A field the baker folded to a constant that no program reads: every
    // particle holds that value.
    for (const auto& c : layer.fieldConstants) {
        if (!name.empty() && c.name == name) {
            source.components = components;
            source.constant = c.defaultValue;
            break;
        }
    }
    return source;
}

std::span<const f32> packValues(const ParticlePool& pool, std::size_t living,
                                const RenderSource& source, IArena& arena) {
    const std::size_t n = source.components;
    const auto buf = arenaArray<f32>(arena, living * n);
    f32* out = buf.data();
    pool.forEachLiving([&](const ParticlePage& page, u32 lane) {
        const f32* value = source.slot == RenderSource::kConstant
                               ? source.constant.data()
                               : page.cells(lane)[source.slot * kPageSlots].lanes;
        out = std::copy_n(value, n, out);
    });
    return buf;
}

std::span<const std::byte> packIds(const ParticlePool& pool, std::size_t living, bool parent,
                                   IArena& arena) {
    const auto buf = arenaArray<u64>(arena, living);
    u64* out = buf.data();
    pool.forEachLiving([&](const ParticlePage& page, u32 lane) {
        const ParticleState& state = page.state(lane);
        *out++ = parent ? state.birth.parentSelfId : state.selfId;
    });
    return std::as_bytes(buf);
}

}

RenderSources resolveRenderSources(const LayerProgram& layer, const LayerRenderer& renderer,
                                   const RenderInputMap& mapping, std::size_t fieldCount) {
    RenderSources sources;
    for (std::size_t s = 0; s < kRenderSlotCount; ++s) {
        const auto slot = static_cast<RenderSlot>(s);
        if (slot != RenderSlot::SelfID && slot != RenderSlot::ParentID) {
            sources.slots[s] = resolveSource(layer, mapping.names[s],
                                             componentsForSlot(slot, renderer.cls), fieldCount);
        }
    }
    for (const auto& in : renderer.particleInputs) {
        if (in.additionalFieldName.empty()) {
            continue;
        }
        const bool stored = in.indexInStorage < layer.renderFieldNames.size();
        sources.named.emplace_back(
            in.additionalFieldName,
            stored ? resolveSource(layer, layer.renderFieldNames[in.indexInStorage], 4, fieldCount)
                   : RenderSource{});
    }
    return sources;
}

RenderPacket extractFromPool(const ParticlePool& pool, const LayerRenderer& renderer,
                             const RenderSources& sources, bool named, IArena& arena) {
    const std::size_t living = pool.livingCount();
    RenderPacket packet;
    packet.cls = renderer.cls;
    packet.blendMode = renderer.blendMode;
    packet.billboardingMode = static_cast<u8>(renderer.billboardingMode);
    packet.particleCount = static_cast<u32>(living);
    for (std::size_t s = 0; s < kRenderSlotCount; ++s) {
        const auto slot = static_cast<RenderSlot>(s);
        if (slot == RenderSlot::SelfID || slot == RenderSlot::ParentID) {
            packet.slots[s] = packIds(pool, living, slot == RenderSlot::ParentID, arena);
        } else if (sources.slots[s].components != 0U) {
            packet.slots[s] = std::as_bytes(packValues(pool, living, sources.slots[s], arena));
        }
    }
    if (named && !sources.named.empty()) {
        const auto streams = arenaArray<NamedStream>(arena, sources.named.size());
        for (std::size_t k = 0; k < streams.size(); ++k) {
            const auto& [name, source] = sources.named[k];
            streams[k].name = name;
            if (source.components != 0U) {
                streams[k].values = packValues(pool, living, source, arena);
            }
        }
        packet.named = streams;
    }
    return packet;
}

RenderInputMap buildRenderInputMapFromAsset(const LayerRenderer& renderer,
                                            const LayerProgram& layer) {
    RenderInputMap map;
    const auto fields = layer.renderFieldNames;
    const auto setSlot = [&](RenderSlot slot, u32 idx) {
        if (idx < fields.size() && !fields[idx].empty()) {
            map.names[static_cast<std::size_t>(slot)] = fields[idx];
        }
    };
    const u32 sizeSemantic = renderer.hasEnableSize2D ? 7U : 1U;
    for (const auto& in : renderer.particleInputs) {
        if (!in.additionalFieldName.empty()) {
            const std::string_view n = in.additionalFieldName;
            // The later materials name an input by its feature too: Diablo II
            // Resurrected's `Color.Color`, `Atlas.TextureID`, `AlphaRemap.Cursor`.
            if (n == "Color" || n == "Color.Color" || n == "Diffuse.Color") {
                setSlot(RenderSlot::Color, in.indexInStorage);
            } else if (n == "TextureID" || n == "Atlas.TextureID") {
                setSlot(RenderSlot::TextureID, in.indexInStorage);
            } else if (n == "TextureU" || n == "CustomTextureU.TextureU") {
                setSlot(RenderSlot::TextureU, in.indexInStorage);
            } else if (n == "Cursor" || n == "AlphaRemap.Cursor") {
                setSlot(RenderSlot::Cursor, in.indexInStorage);
            } else if (n == "Orientation") {
                setSlot(RenderSlot::Orientation, in.indexInStorage);
            } else if (n == "Axis0" || n == "Axis") {
                setSlot(RenderSlot::Axis0, in.indexInStorage);
            } else if (n == "NormalAxis" || n == "Axis1") {
                setSlot(RenderSlot::Axis1, in.indexInStorage);
            } else if (n == "Rotation") {
                setSlot(RenderSlot::Rotation, in.indexInStorage);
            }
            continue;
        }
        switch (in.semantic) {
        case 0: setSlot(RenderSlot::Position, in.indexInStorage); break;
        case 1:
            if (sizeSemantic == 1U) {
                setSlot(RenderSlot::Size, in.indexInStorage);
            }
            break;
        case 2: setSlot(RenderSlot::Enabled, in.indexInStorage); break;
        case 3: setSlot(RenderSlot::SortKey, in.indexInStorage); break;
        case 4: setSlot(RenderSlot::Axis0, in.indexInStorage); break;
        case 5: setSlot(RenderSlot::Axis1, in.indexInStorage); break;
        case 6: setSlot(RenderSlot::Rotation, in.indexInStorage); break;
        case 7:
            if (sizeSemantic == 7U) {
                setSlot(RenderSlot::Size2, in.indexInStorage);
            }
            break;
        case 8: setSlot(RenderSlot::Axis0, in.indexInStorage); break;
        case 12: setSlot(RenderSlot::Orientation, in.indexInStorage); break;
        default: break;
        }
    }
    return map;
}

}
