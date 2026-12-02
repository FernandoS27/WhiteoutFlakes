#include <cornflakes/interface/render/pool_extractor.hpp>

#include <cstring>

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
        return 1;
    case RenderSlot::SelfID:
    case RenderSlot::ParentID:
        return 2;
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

std::span<const std::byte> packSlot(const ParticlePool& pool, const LayerProgram& layer,
                                    std::string_view name, u8 components, IArena& arena) {
    const ExternalBinding* b = lookupBinding(layer, name);
    if (components == 0U || pool.size() == 0U) {
        return {};
    }
    if (b == nullptr) {
        // A field the baker folded to a constant that no program reads: every
        // particle holds that value.
        for (const auto& c : layer.fieldConstants) {
            if (name.empty() || c.name != name) {
                continue;
            }
            const std::size_t total = pool.size() * static_cast<std::size_t>(components);
            auto buf = arenaArray<f32>(arena, total);
            for (std::size_t i = 0; i < pool.size(); ++i) {
                for (u8 k = 0; k < components; ++k) {
                    buf[i * components + k] = pool.particle(i).isDead() ? 0.0F : c.defaultValue[k];
                }
            }
            return std::span<const std::byte>{reinterpret_cast<const std::byte*>(buf.data()), total * sizeof(f32)};
        }
        return {};
    }
    const std::size_t totalFloats = pool.size() * static_cast<std::size_t>(components);
    auto buf = arenaArray<f32>(arena, totalFloats);
    for (std::size_t i = 0; i < pool.size(); ++i) {
        const auto& particle = pool.particle(i);
        if (particle.isDead()) {
            for (u8 c = 0; c < components; ++c) {
                buf[i * components + c] = 0.0F;
            }
            continue;
        }
        const auto exts = particle.externals();

        const u16 resolved = (b->canonicalSlot == 0U && b->slot != 0U) ? b->slot : b->canonicalSlot;
        const auto slotIdx = static_cast<std::size_t>(resolved);
        const bool inRange = slotIdx < exts.size();
        const RegisterValue src = inRange ? exts[slotIdx] : RegisterValue{};
        for (u8 c = 0; c < components; ++c) {
            buf[i * components + c] = inRange ? src.lanes[c] : 0.0F;
        }
    }
    return std::span<const std::byte>{reinterpret_cast<const std::byte*>(buf.data()),
                                      totalFloats * sizeof(f32)};
}

std::span<const std::byte> packSelfIds(const ParticlePool& pool, IArena& arena, bool parent) {
    if (pool.size() == 0U) {
        return {};
    }
    auto buf = arenaArray<u64>(arena, pool.size());
    for (std::size_t i = 0; i < pool.size(); ++i) {
        const auto& particle = pool.particle(i);

        if (particle.isDead()) {
            buf[i] = 0U;
            continue;
        }
        buf[i] = parent ? particle.parentSelfId() : particle.selfId();
    }
    return std::span<const std::byte>{reinterpret_cast<const std::byte*>(buf.data()),
                                      pool.size() * sizeof(u64)};
}

}

RenderPacket extractFromPool(const ParticlePool& pool, const LayerProgram& layer, EmitterId emitter,
                             RendererClass cls, const RenderInputMap& mapping, IArena& arena,
                             IssueBag&) {
    RenderPacket packet;
    packet.emitter = emitter;
    packet.layer = layer.id;
    packet.cls = cls;
    packet.particleCount = static_cast<u32>(pool.size());

    for (std::size_t s = 0; s < kRenderSlotCount; ++s) {
        const auto slot = static_cast<RenderSlot>(s);

        if (slot == RenderSlot::SelfID) {
            packet.slots[s] = packSelfIds(pool, arena, false);
            continue;
        }
        if (slot == RenderSlot::ParentID) {
            packet.slots[s] = packSelfIds(pool, arena, true);
            continue;
        }
        const u8 components = componentsForSlot(slot, cls);
        packet.slots[s] = packSlot(pool, layer, mapping.names[s], components, arena);
    }
    return packet;
}

std::span<const NamedStream> extractNamedStreams(const ParticlePool& pool, const LayerProgram& layer,
                                                 const LayerRenderer& renderer, IArena& arena) {
    std::size_t n = 0;
    for (const auto& in : renderer.particleInputs) {
        n += in.additionalFieldName.empty() ? 0U : 1U;
    }
    if (n == 0U) {
        return {};
    }
    const auto out = arenaArray<NamedStream>(arena, n);
    std::size_t k = 0;
    for (const auto& in : renderer.particleInputs) {
        if (in.additionalFieldName.empty()) {
            continue;
        }
        NamedStream s;
        s.name = in.additionalFieldName;
        if (in.indexInStorage < layer.renderFieldNames.size()) {
            const auto bytes = packSlot(pool, layer, layer.renderFieldNames[in.indexInStorage], 4, arena);
            s.values = {reinterpret_cast<const f32*>(bytes.data()), bytes.size() / sizeof(f32)};
        }
        out[k++] = s;
    }
    return {out.data(), k};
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
