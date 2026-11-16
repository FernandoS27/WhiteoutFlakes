#include "renderer/corn_effects/corn_render_inputs.h"

#include <cornflakes/interface/binding/layer_program.hpp>
#include <cornflakes/interface/binding/effect_execution_plan.hpp>
#include <cornflakes/interface/render/render_packet.hpp>
#include <cornflakes/interface/sim/effect_runtime.hpp>

#include <algorithm>
#include <cctype>
#include <span>
#include <string>
#include <string_view>

namespace whiteout::flakes::renderer::corn_effects {

namespace {

std::string_view FindExternalBySuffix(const ::whiteout::cornflakes::LayerProgram& lp,
                                      std::string_view suffix) {
    auto scan =
        [&](std::span<const ::whiteout::cornflakes::ExternalBinding> bs) -> std::string_view {
        for (const auto& ext : bs) {
            if (ext.name.size() >= suffix.size() &&
                ext.name.substr(ext.name.size() - suffix.size()) == suffix) {
                return ext.name;
            }
        }
        return {};
    };
    if (auto n = scan(lp.initProgram.externals); !n.empty())
        return n;
    if (auto n = scan(lp.physicsProgram.externals); !n.empty())
        return n;
    if (auto n = scan(lp.timeFixedProgram.externals); !n.empty())
        return n;
    if (auto n = scan(lp.timeVaryingProgram.externals); !n.empty())
        return n;
    return {};
}

std::string_view FindExternalByPrefix(const ::whiteout::cornflakes::LayerProgram& lp,
                                      std::string_view prefix) {
    auto scan =
        [&](std::span<const ::whiteout::cornflakes::ExternalBinding> bs) -> std::string_view {
        for (const auto& ext : bs) {
            if (ext.name.size() >= prefix.size() && ext.name.substr(0, prefix.size()) == prefix) {
                return ext.name;
            }
        }
        return {};
    };
    if (auto n = scan(lp.initProgram.externals); !n.empty())
        return n;
    if (auto n = scan(lp.physicsProgram.externals); !n.empty())
        return n;
    if (auto n = scan(lp.timeFixedProgram.externals); !n.empty())
        return n;
    if (auto n = scan(lp.timeVaryingProgram.externals); !n.empty())
        return n;
    return {};
}

std::string_view FindRenderInput(const ::whiteout::cornflakes::LayerProgram& lp,
                                 std::string_view suffix, std::string_view prefix) {
    if (auto n = FindExternalBySuffix(lp, suffix); !n.empty())
        return n;
    return FindExternalByPrefix(lp, prefix);
}

// Every external whose name opens with a `n<digits>__` node prefix, in first-seen
// order. A multi-renderer layer with no asset input pins routes each renderer
// through its own node's fields, and those prefixes are the only thing that
// tells them apart.
std::vector<std::string> DiscoverRendererPrefixes(
    const ::whiteout::cornflakes::LayerProgram& lp) {
    std::vector<std::string> prefixes;
    auto consider = [&](std::span<const ::whiteout::cornflakes::ExternalBinding> bs) {
        for (const auto& ext : bs) {
            if (ext.name.size() < 4 || ext.name[0] != 'n')
                continue;
            size_t p = 1;
            while (p < ext.name.size() && std::isdigit(static_cast<unsigned char>(ext.name[p])))
                ++p;
            if (p == 1 || p + 2 > ext.name.size())
                continue;
            if (ext.name[p] != '_' || ext.name[p + 1] != '_')
                continue;
            std::string prefix(ext.name.substr(0, p + 2));
            if (std::find(prefixes.begin(), prefixes.end(), prefix) == prefixes.end())
                prefixes.push_back(std::move(prefix));
        }
    };
    consider(lp.initProgram.externals);
    consider(lp.physicsProgram.externals);
    consider(lp.timeFixedProgram.externals);
    consider(lp.timeVaryingProgram.externals);
    return prefixes;
}

std::string_view FindExternalWithPrefixSuffix(const ::whiteout::cornflakes::LayerProgram& lp,
                                              std::string_view prefix, std::string_view suffix) {
    auto scan =
        [&](std::span<const ::whiteout::cornflakes::ExternalBinding> bs) -> std::string_view {
        for (const auto& ext : bs) {
            if (ext.name.size() < prefix.size() + suffix.size())
                continue;
            if (ext.name.substr(0, prefix.size()) != prefix)
                continue;
            if (ext.name.substr(ext.name.size() - suffix.size()) != suffix)
                continue;
            return ext.name;
        }
        return {};
    };
    if (auto n = scan(lp.initProgram.externals); !n.empty())
        return n;
    if (auto n = scan(lp.physicsProgram.externals); !n.empty())
        return n;
    if (auto n = scan(lp.timeFixedProgram.externals); !n.empty())
        return n;
    if (auto n = scan(lp.timeVaryingProgram.externals); !n.empty())
        return n;
    return {};
}

::whiteout::cornflakes::LayerRenderInputMap InferLayerRenderInputMap(
    const ::whiteout::cornflakes::LayerProgram& lp, bool useSize2) {
    using ::whiteout::cornflakes::RenderSlot;
    ::whiteout::cornflakes::LayerRenderInputMap m;
    m.names[static_cast<size_t>(RenderSlot::Position)] =
        FindRenderInput(lp, "__Position", "Position_");
    // Exactly ONE of Size / Size2, mirroring the engine's own resolve (see
    // buildRenderInputMapFromAsset). The backend reads a bound Size2 as "this
    // renderer is non-square" and prefers it, so binding both lets a SIBLING
    // node's `__Size2` hijack a scalar renderer. The baker spells the two as
    // distinct fields — `<node>__Size2` vs `<node>__Size` — so neither lookup
    // picks up the other.
    if (useSize2) {
        m.names[static_cast<size_t>(RenderSlot::Size2)] = FindRenderInput(lp, "__Size2", "Size2_");
    } else {
        m.names[static_cast<size_t>(RenderSlot::Size)] = FindRenderInput(lp, "__Size", "Size_");
    }
    m.names[static_cast<size_t>(RenderSlot::Enabled)] =
        FindRenderInput(lp, "__Enabled", "Enabled_");
    m.names[static_cast<size_t>(RenderSlot::Orientation)] =
        FindRenderInput(lp, "__Orientation", "Orientation_");
    m.names[static_cast<size_t>(RenderSlot::Axis0)] = FindRenderInput(lp, "__Axis", "Axis_");
    m.names[static_cast<size_t>(RenderSlot::Axis1)] =
        FindRenderInput(lp, "__NormalAxis", "NormalAxis_");
    m.names[static_cast<size_t>(RenderSlot::Rotation)] =
        FindRenderInput(lp, "__Rotation", "Rotation_");
    m.names[static_cast<size_t>(RenderSlot::Color)] = FindRenderInput(lp, "__Color", "Color_");
    m.names[static_cast<size_t>(RenderSlot::TextureID)] =
        FindRenderInput(lp, "__TextureID", "TextureID_");
    return m;
}

// One renderer's map when the layer carries several and the asset has no input
// pins to route them. Prefer the field owned by THIS renderer's node prefix;
// fall back to the layer-wide lookup, because siblings often share a stream
// (two billboards over one Axis/NormalAxis pair) and a prefix-only lookup would
// leave that slot empty — which collapses the quad.
::whiteout::cornflakes::LayerRenderInputMap InferRendererInputMapForPrefix(
    const ::whiteout::cornflakes::LayerProgram& lp, std::string_view prefix, bool useSize2) {
    using ::whiteout::cornflakes::RenderSlot;
    ::whiteout::cornflakes::LayerRenderInputMap m;
    auto bind = [&](std::string_view suffix, std::string_view layerSuffix,
                    std::string_view layerPrefix) -> std::string_view {
        if (auto n = FindExternalWithPrefixSuffix(lp, prefix, suffix); !n.empty())
            return n;
        return FindRenderInput(lp, layerSuffix, layerPrefix);
    };
    m.names[static_cast<size_t>(RenderSlot::Position)] =
        bind("Position", "__Position", "Position_");
    // One or the other, never both — see InferLayerRenderInputMap.
    if (useSize2) {
        m.names[static_cast<size_t>(RenderSlot::Size2)] = bind("Size2", "__Size2", "Size2_");
    } else {
        m.names[static_cast<size_t>(RenderSlot::Size)] = bind("Size", "__Size", "Size_");
    }
    m.names[static_cast<size_t>(RenderSlot::Enabled)] = bind("Enabled", "__Enabled", "Enabled_");
    m.names[static_cast<size_t>(RenderSlot::Orientation)] =
        bind("Orientation", "__Orientation", "Orientation_");
    m.names[static_cast<size_t>(RenderSlot::Axis0)] = bind("Axis", "__Axis", "Axis_");
    m.names[static_cast<size_t>(RenderSlot::Axis1)] =
        bind("NormalAxis", "__NormalAxis", "NormalAxis_");
    m.names[static_cast<size_t>(RenderSlot::Rotation)] = bind("Rotation", "__Rotation", "Rotation_");
    m.names[static_cast<size_t>(RenderSlot::Color)] = bind("Color", "__Color", "Color_");
    m.names[static_cast<size_t>(RenderSlot::TextureID)] =
        bind("TextureID", "__TextureID", "TextureID_");
    return m;
}

} // namespace

std::vector<::whiteout::cornflakes::RenderInputMap> RendererInputMaps(const ::whiteout::cornflakes::LayerProgram& lp) {
    std::vector<::whiteout::cornflakes::RenderInputMap> out;
    if (lp.renderers.empty())
        return out;
    // The same choice ApplyRenderInputMaps makes, renderer by renderer.
    const bool layerUsesSize2 = std::any_of(lp.renderers.begin(), lp.renderers.end(),
                                            [](const auto& rnd) { return rnd.hasEnableSize2D; });
    const auto inferred = InferLayerRenderInputMap(lp, layerUsesSize2);
    bool anyAssetBindings = false;
    for (const auto& renderer : lp.renderers)
        anyAssetBindings = anyAssetBindings || ::whiteout::cornflakes::hasAssetInputBindings(renderer);
    const std::vector<std::string> prefixes =
        !anyAssetBindings && lp.renderers.size() > 1 ? DiscoverRendererPrefixes(lp) : std::vector<std::string>{};
    for (std::size_t r = 0; r < lp.renderers.size(); ++r) {
        const auto& renderer = lp.renderers[r];
        if (anyAssetBindings)
            out.push_back(::whiteout::cornflakes::hasAssetInputBindings(renderer)
                              ? ::whiteout::cornflakes::buildRenderInputMapFromAsset(renderer, lp)
                              : inferred);
        else if (r < prefixes.size())
            out.push_back(InferRendererInputMapForPrefix(lp, prefixes[r], renderer.hasEnableSize2D));
        else
            out.push_back(inferred);
    }
    return out;
}

void ApplyRenderInputMaps(::whiteout::cornflakes::EffectRuntime& rt, std::size_t poolSize) {
    if (const auto* plan = rt.plan()) {
        for (size_t i = 0; i < plan->layers.size(); ++i) {
            const auto& lp = plan->layers[i];
            if (lp.renderers.empty())
                continue;
            // A layer-wide map is the fallback for renderers with no asset
            // pins, so there is no single renderer to read the flag off: any
            // EnableSize2D renderer means the layer's size field is the float2.
            // A layer mixing the two gets per-renderer maps below.
            const bool layerUsesSize2 =
                std::any_of(lp.renderers.begin(), lp.renderers.end(),
                            [](const auto& rnd) { return rnd.hasEnableSize2D; });
            const auto inferred = InferLayerRenderInputMap(lp, layerUsesSize2);
            rt.setRenderInputMap(i, inferred);

            // Multi-renderer layers route each renderer to its own
            // Position/Color/TextureID field. The asset's input pins say so
            // exactly; failing those, each renderer's own `n<id>__` node prefix
            // is what tells the streams apart — layer-wide inference collapses
            // them onto whichever renderer's fields it happened to find first.
            bool anyAssetBindings = false;
            for (const auto& renderer : lp.renderers) {
                if (::whiteout::cornflakes::hasAssetInputBindings(renderer)) {
                    anyAssetBindings = true;
                    break;
                }
            }
            if (anyAssetBindings) {
                for (size_t r = 0; r < lp.renderers.size(); ++r) {
                    const auto& renderer = lp.renderers[r];
                    rt.setRenderInputMap(
                        i, r,
                        ::whiteout::cornflakes::hasAssetInputBindings(renderer)
                            ? ::whiteout::cornflakes::buildRenderInputMapFromAsset(renderer, lp)
                            : inferred);
                }
            } else if (lp.renderers.size() > 1) {
                const auto prefixes = DiscoverRendererPrefixes(lp);
                for (size_t r = 0; r < lp.renderers.size() && r < prefixes.size(); ++r) {
                    rt.setRenderInputMap(
                        i, r,
                        InferRendererInputMapForPrefix(lp, prefixes[r],
                                                       lp.renderers[r].hasEnableSize2D));
                }
            }
        }
        // Every layer, renderer AND spawner. The pool is only a starting
        // capacity — the runtime grows it on demand rather than dropping
        // spawns — but leaving a spawner at the default 1 collapses a ring of
        // orbiting emitters to a single arc.
        for (size_t i = 0; i < plan->layers.size(); ++i)
            rt.setPoolSize(i, poolSize);
    }
}

} // namespace whiteout::flakes::renderer::corn_effects
