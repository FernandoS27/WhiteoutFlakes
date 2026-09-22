#include "renderer/corn_effects/corn_effects_emitter.h"

#include "renderer/assets/asset_manager.h"

#include <cornflakes/interface/asset/effect_asset_model.hpp>
#include <cornflakes/interface/binding/effect_execution_plan.hpp>
#include <cornflakes/interface/binding/external_binding.hpp>
#include <cornflakes/interface/binding/layer_program.hpp>
#include <cornflakes/interface/core/arena.hpp>
#include <cornflakes/interface/diagnostics/issue.hpp>
#include <cornflakes/interface/render/pool_extractor.hpp>
#include <cornflakes/interface/render/render_packet.hpp>
#include <cornflakes/interface/sim/effect_runtime.hpp>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <string>
#include <vector>

namespace whiteout::flakes::renderer::corn_effects {

namespace {

std::atomic<u64> g_nextEffectId{1};

::whiteout::cornflakes::EffectId NextEffectId() {
    return ::whiteout::cornflakes::EffectId{g_nextEffectId.fetch_add(1, std::memory_order_relaxed)};
}

bool CaseInsensitiveContains(const std::string& haystack, const std::string& needle) {
    if (needle.empty())
        return true;
    if (haystack.size() < needle.size())
        return false;
    for (size_t i = 0; i + needle.size() <= haystack.size(); ++i) {
        bool match = true;
        for (size_t j = 0; j < needle.size(); ++j) {
            const char a =
                static_cast<char>(std::tolower(static_cast<unsigned char>(haystack[i + j])));
            const char b = static_cast<char>(std::tolower(static_cast<unsigned char>(needle[j])));
            if (a != b) {
                match = false;
                break;
            }
        }
        if (match)
            return true;
    }
    return false;
}

bool CaseInsensitiveEqual(const std::string& a, const std::string& b) {
    if (a.size() != b.size())
        return false;
    for (size_t i = 0; i < a.size(); ++i) {
        const char x = static_cast<char>(std::tolower(static_cast<unsigned char>(a[i])));
        const char y = static_cast<char>(std::tolower(static_cast<unsigned char>(b[i])));
        if (x != y)
            return false;
    }
    return true;
}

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

CornEffectsEmitter::CornEffectsEmitter(assets::AssetManager& assets, std::string pkbPath,
                                       std::string animVisibilityGuide, i32 replaceableId,
                                       bool cornEffectsScaling)
    : assets_(assets), pkbPath_(std::move(pkbPath)),
      animVisibilityGuide_(std::move(animVisibilityGuide)), cornEffectsScaling_(cornEffectsScaling),
      replaceableId_(replaceableId) {
    ParseAnimVisibilityGuide();
    // Acquire a Particle slot for this .pkb path. The slot starts
    // empty; the host's pump fetches + parses the bytes and the
    // model pointer swaps in via CommitPrepared. TrySpawn polls
    // ParticleAssetOf each tick until it's non-null.
    if (!pkbPath_.empty())
        assetSlot_ = assets_.Acquire(assets::AssetKind::Effect, assets::kSoleSubKind, pkbPath_);
}

CornEffectsEmitter::~CornEffectsEmitter() {
    if (assetSlot_ != 0)
        assets_.Release(assetSlot_);
}

void CornEffectsEmitter::SetWeatherParams(const Vector3f& position, const Vector2f& size,
                                          f32 emissionRate) {
    weatherPosition_ = position;
    weatherSize_ = size;
    weatherEmissionRate_ = emissionRate;
}

void CornEffectsEmitter::SetOwningAgentVisibility(bool visible) {
    const bool wasVisible = (simFlags_ & SimFlag_OwningAgentIsVisible) != 0;
    if (visible && !wasVisible) {
        simFlags_ |= SimFlag_OwningAgentBecameVisible;
    }
    if (visible)
        simFlags_ |= SimFlag_OwningAgentIsVisible;
    else
        simFlags_ &= ~SimFlag_OwningAgentIsVisible;
}

// `ParseAnimationStates` (0x14031C610): comma tokens, `always[=on|off]` the
// default (on unless a value other than "on" follows), `name` or `name=on` the
// on-list, `name=<anything else>` the off-list. Only the list opposite the
// default is ever searched, so a bare name does nothing without `always=off`.
void CornEffectsEmitter::ParseAnimVisibilityGuide() {
    defaultAnimEnabled_ = true;
    enabledAnimNames_.clear();
    disabledAnimNames_.clear();

    std::stringstream ss(animVisibilityGuide_);
    std::string token;
    while (std::getline(ss, token, ',')) {
        size_t lo = 0;
        while (lo < token.size() && std::isspace(static_cast<unsigned char>(token[lo])))
            ++lo;
        token.erase(0, lo);
        while (!token.empty() && std::isspace(static_cast<unsigned char>(token.back())))
            token.pop_back();
        if (token.empty())
            continue;

        bool enabled = true;
        const auto eq = token.find('=');
        if (eq != std::string::npos) {
            std::string val = token.substr(eq + 1);
            token = token.substr(0, eq);
            while (!token.empty() && std::isspace(static_cast<unsigned char>(token.back())))
                token.pop_back();
            size_t vlo = 0;
            while (vlo < val.size() && std::isspace(static_cast<unsigned char>(val[vlo])))
                ++vlo;
            val.erase(0, vlo);
            while (!val.empty() && std::isspace(static_cast<unsigned char>(val.back())))
                val.pop_back();
            enabled = CaseInsensitiveEqual(val, "on");
        }
        if (CaseInsensitiveEqual(token, "always")) {
            defaultAnimEnabled_ = enabled;
        } else if (enabled) {
            enabledAnimNames_.push_back(token);
        } else {
            disabledAnimNames_.push_back(token);
        }
    }
    if (!defaultAnimEnabled_)
        simFlags_ |= SimFlag_SystemDead;
}

void CornEffectsEmitter::SyncSequenceCycle(i32 cycle, bool forcedLoop) {
    if (lastSeenCycle_ < 0) {
        lastSeenCycle_ = cycle;
        return;
    }
    if (cycle != lastSeenCycle_) {
        lastSeenCycle_ = cycle;
        if (forcedLoop && sequenceScoped_) {
            RetireLive((simFlags_ & SimFlag_OwningAgentIsVisible) != 0);
            simFlags_ &= ~SimFlag_KilledByEffect;
        }
    }
}

// `SetCurrentAnimationName` (0x14031CAC0): a case-insensitive substring match
// against the list opposite the default flips it. Disabling also clears the
// natural-death bit, so an effect that died out spawns again once re-enabled.
void CornEffectsEmitter::SetCurrentAnimationName(const char* name) {
    const std::string newName = name ? std::string(name) : std::string();
    if (newName == currentAnimName_)
        return;
    currentAnimName_ = newName;

    bool enabled = defaultAnimEnabled_;
    const auto& searchList = enabled ? disabledAnimNames_ : enabledAnimNames_;
    for (const auto& s : searchList) {
        if (CaseInsensitiveContains(currentAnimName_, s)) {
            enabled = !enabled;
            break;
        }
    }
    sequenceScoped_ = enabled && !defaultAnimEnabled_;
    if (enabled) {
        simFlags_ &= ~SimFlag_SystemDead;
    } else {
        simFlags_ =
            (simFlags_ & ~(SimFlag_SystemDead | SimFlag_KilledByEffect)) | SimFlag_SystemDead;
    }
}

::whiteout::cornflakes::Mat4x3 CornEffectsEmitter::ToCornflakesL2W(const Matrix44f& m) {
    ::whiteout::cornflakes::Mat4x3 out{};
    for (i32 i = 0; i < 3; ++i) {
        for (i32 j = 0; j < 3; ++j) {
            out.m[i][j] = m.data[j][i];
        }
        out.m[i][3] = m.data[3][i];
    }
    return out;
}

namespace {

// Our view matrix and cornflakes' agree on storage — a flat row-major copy is
// read back as the same basis vectors and the same eye position — but not on
// handedness: ours is the left-handed one with +forward in column 2, while
// cornflakes (like the GL reference it was derived from) expects OpenGL's
// -forward there. Negating that column flips both the basis and the translation
// lane that pairs with it, which is exactly the conversion.
::whiteout::cornflakes::Mat4 ToCornflakesViewMat4(const Matrix44f& m) {
    ::whiteout::cornflakes::Mat4 out{};
    for (i32 r = 0; r < 4; ++r) {
        for (i32 c = 0; c < 4; ++c)
            out.m[static_cast<size_t>(r) * 4 + static_cast<size_t>(c)] =
                (c == 2) ? -m.data[r][c] : m.data[r][c];
    }
    return out;
}

// The projection that pairs with that view. Two changes, both forced by the
// view's flip: row 2 negates so the matrix consumes -z, and clip z is remapped
// from Direct3D's [0,1] to OpenGL's [-1,1] (z' = 2z - w) so the near/far planes
// cornflakes extracts from proj*view bound the frustum it actually renders.
::whiteout::cornflakes::Mat4 ToCornflakesProjMat4(const Matrix44f& m) {
    ::whiteout::cornflakes::Mat4 out{};
    for (i32 r = 0; r < 4; ++r) {
        const f32 s = (r == 2) ? -1.0f : 1.0f;
        const f32 row[4] = {s * m.data[r][0], s * m.data[r][1], s * m.data[r][2],
                            s * m.data[r][3]};
        const size_t b = static_cast<size_t>(r) * 4;
        out.m[b + 0] = row[0];
        out.m[b + 1] = row[1];
        out.m[b + 2] = 2.0f * row[2] - row[3];
        out.m[b + 3] = row[3];
    }
    return out;
}

} // namespace

bool CornEffectsEmitter::TrySpawn() {
    // Pull the latest parsed model from the slot. Returns null until
    // the host's pump fetches + parses + commits the .pkb bytes, at
    // which point the slot's generation bumps and we see the model.
    // No retry storm — Acquire was a one-time op in the constructor;
    // here we just observe the slot.
    if (assetSlot_ != 0) {
        const u32 g = assets_.GenerationOf(assetSlot_);
        if (g != lastAssetGen_) {
            assetModel_ = assets_.ParticleAssetOf(assetSlot_);
            lastAssetGen_ = g;
        }
    }
    if (!assetModel_)
        return false;
    if (live_.runtime)
        return true;
    if (!frameArena_)
        return false;

    auto bindArena =
        std::make_unique<::whiteout::cornflakes::ExpandingArena>(std::size_t{1U} << 16);

    ::whiteout::cornflakes::IssueBag issues;
    const auto effectId = NextEffectId();
    // Distinct per instance (so two copies of the same effect don't move in
    // lockstep) but reproducible across runs, unlike an address-derived seed.
    const u32 rngSeed = static_cast<u32>(effectId.value * 2654435761ull) ^ 0xC0FFEE00u;
    auto rt = std::make_unique<::whiteout::cornflakes::EffectRuntime>(
        *assetModel_, effectId, *bindArena, *frameArena_, issues, meshProvider_,
        textureProvider_, vectorFieldProvider_);
    if (!rt->isValid()) {
        std::fprintf(stderr, "[corn_fx] ERR: TrySpawn '%s' produced invalid runtime:\n",
                     pkbPath_.c_str());
        for (const auto& iss : issues.view()) {
            std::fprintf(stderr, "[corn_fx]   bind issue cat=%u code=%u sev=%u: %.*s\n",
                         (unsigned)iss.category, iss.code, (unsigned)iss.severity,
                         (int)iss.message.size(), iss.message.data());
        }
        return false;
    }

    // Input maps, then pool sizes, then the execution model — the order the
    // engine-verified reference uses. setLayerModel switches a pool over to
    // planar registers and seeds them from the particles that exist at that
    // moment, so it belongs after the resize that decides how many there are.
    if (const auto* plan = rt->plan()) {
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
            rt->setRenderInputMap(i, inferred);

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
                    rt->setRenderInputMap(
                        i, r,
                        ::whiteout::cornflakes::hasAssetInputBindings(renderer)
                            ? ::whiteout::cornflakes::buildRenderInputMapFromAsset(renderer, lp)
                            : inferred);
                }
            } else if (lp.renderers.size() > 1) {
                const auto prefixes = DiscoverRendererPrefixes(lp);
                for (size_t r = 0; r < lp.renderers.size() && r < prefixes.size(); ++r) {
                    rt->setRenderInputMap(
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
            rt->setPoolSize(i, kDefaultRenderPoolSize);
    }

    // Run every layer through the 32-lane SIMT interpreter. Selection is
    // per-layer and must land before the first tick, since it also switches the
    // pool over to planar registers. Layers whose evolve program has side
    // effects the packet model can't order (spatial inserts) detect that and
    // fall back to the scalar interpreter on their own.
    // WF_CORN_MODEL=a falls back to the scalar reference interpreter, which is
    // how a SIMT-specific divergence gets bisected (cornflakes_gl exposes the
    // same switch as CORNFLAKES_GL_MODEL).
    static const bool kUseModelA = [] {
        const char* e = std::getenv("WF_CORN_MODEL");
        return e != nullptr && (*e == 'a' || *e == 'A');
    }();
    for (size_t i = 0; i < rt->layerCount(); ++i) {
        rt->setLayerModel(i, kUseModelA
                                 ? ::whiteout::cornflakes::EffectRuntime::LayerModel::ModelA
                                 : ::whiteout::cornflakes::EffectRuntime::LayerModel::ModelB);
    }

    std::unique_ptr<CornEffectsGfxBackend> backend;
    if (backendInit_) {
        backend = std::make_unique<CornEffectsGfxBackend>(*backendInit_);
        const bool prep = rt->setBackend(backend.get(), issues);
        if (!prep) {
            std::fprintf(stderr, "[corn_fx] WARN: TrySpawn '%s' backend prepare failed:\n",
                         pkbPath_.c_str());
            for (const auto& iss : issues.view()) {
                std::fprintf(stderr, "[corn_fx]   prepare issue cat=%u code=%u sev=%u: %.*s\n",
                             (unsigned)iss.category, iss.code, (unsigned)iss.severity,
                             (int)iss.message.size(), iss.message.data());
            }
        }
    }

    live_.bindArena = std::move(bindArena);
    live_.runtime = std::move(rt);
    live_.backend = std::move(backend);
    live_.rngSeed = rngSeed;
    live_.effectAge = 0.0f;
    live_.forceVisible = false;
    return true;
}

namespace {

// Ticks an instance has to stand empty before it counts as finished: a spawn
// queued in one tick is drained in the next, so one empty tick can still be
// followed by particles.
constexpr u8 kEmptyTicksToFinish = 2;

// Any particle left in a layer that draws. A stopped instance's spawner layers
// are frozen (`setSpawnerEnabled(false)` skips them), so they never die and
// cannot be what keeps it on the dying list.
bool HasDrawnParticles(const ::whiteout::cornflakes::EffectRuntime& rt) {
    const auto* plan = rt.plan();
    for (std::size_t i = 0; i < rt.layerCount(); ++i) {
        if (plan != nullptr && i < plan->layers.size() && plan->layers[i].renderers.empty())
            continue;
        if (rt.aliveCount(i) != 0)
            return true;
    }
    return false;
}

// Any particle in any layer, spawners included: an instance with none has
// finished on its own.
bool HasAnyParticles(const ::whiteout::cornflakes::EffectRuntime& rt) {
    for (std::size_t i = 0; i < rt.layerCount(); ++i)
        if (rt.aliveCount(i) != 0)
            return true;
    return false;
}

} // namespace

// The lambda `ForEachInstance` runs on the live instance and every dying one
// (0x14031B890), with the fields as they stand.
void CornEffectsEmitter::PushAttributes(::whiteout::cornflakes::EffectRuntime& rt) {
    using ArrF4 = std::array<f32, 4>;

    rt.setAttribute("__a_Game.LifespanMultiplier", ArrF4{lifeSpanMultiplier_, 0, 0, 0});
    rt.setAttribute("__a_Game.EmissionRateMultiplier", ArrF4{emissionRateMultiplier_, 0, 0, 0});
    rt.setAttribute("__a_Game.SpeedMultiplier", ArrF4{speedMultiplier_, 0, 0, 0});
    rt.setAttribute("__a_Game.ColorMultiplier", ArrF4{color_.x, color_.y, color_.z, color_.w});

    // Only for replaceableId 0 or 1 (0 is read as 1); any other leaves the
    // effect's own default in place.
    if (replaceableId_ == 0 || replaceableId_ == 1) {
        rt.setAttribute("__a_Game.TeamColor", ArrF4{replaceableColor_.x, replaceableColor_.y,
                                                    replaceableColor_.z, replaceableColor_.w});
    }

    const f32 s = gameToCornEffectsScale_;
    // A lightning effect's far end; nothing else writes the field, so every
    // other emitter sends zero.
    rt.setAttribute("__a_Game.TargetPosition", ArrF4{0, 0, 0, 0});
    rt.setAttribute("__a_Game.Scale", ArrF4{GetCornFxScale(), 0, 0, 0});
    rt.setAttribute("__a_Weather.TileCenter", ArrF4{s * weatherPosition_.x, s * weatherPosition_.y,
                                                    s * weatherPosition_.z, 0});
    rt.setAttribute("__a_Weather.Size", ArrF4{s * weatherSize_.x, s * weatherSize_.y, 0, 0});
    rt.setAttribute("__a_Weather.EmissionRate", ArrF4{weatherEmissionRate_, 0, 0, 0});
}

// The host's restart (a rewind): the dying go, the live instance replays from
// its first frame with its own seed, and an effect that had finished may run
// again.
void CornEffectsEmitter::ResetRuntime() {
    dying_.clear();
    simFlags_ &= ~SimFlag_KilledByEffect;
    if (!live_.runtime)
        return;
    live_.runtime->reset();
    live_.effectAge = 0.0f;
    live_.emptyTicks = 0;
}

void CornEffectsEmitter::RetireLive(bool drawn) {
    if (!live_.runtime)
        return;
    live_.runtime->setSpawnerEnabled(false);
    live_.forceVisible = drawn;
    live_.emptyTicks = 0;
    dying_.push_back(std::move(live_));
    live_ = RuntimeBundle{};
}

void CornEffectsEmitter::TickBundle(RuntimeBundle& bundle, bool running, f32 dt, f32 quadScale,
                                    bool drawn) {
    const f32 s = gameToCornEffectsScale_;

    ::whiteout::cornflakes::EffectFrameInputs inputs;
    inputs.dt = dt;
    inputs.effectAge = bundle.effectAge;
    // The node's rotation, unscaled, and its translation in sim units: the
    // node's scale never reaches the simulation (`pkInstance::Update`).
    inputs.emitterL2W = ToCornflakesL2W(modelToWorld_);
    inputs.emitterL2W.m[0][3] = position_.x * s;
    inputs.emitterL2W.m[1][3] = position_.y * s;
    inputs.emitterL2W.m[2][3] = position_.z * s;
    inputs.baseRngSeed = bundle.rngSeed;
    inputs.effectIsRunning = running;

    if (bundle.backend) {
        CornEffectsFrameInputs fi = frameInputs_;
        fi.world = modelToWorld_;
        bundle.backend->SetFrameInputs(fi);
        bundle.backend->SetInstancePivot({position_.x * s, position_.y * s, position_.z * s, quadScale});
    }

    inputs.view.viewport = {frameInputs_.viewportRect.x, frameInputs_.viewportRect.y,
                            frameInputs_.viewportRect.z, frameInputs_.viewportRect.w};
    inputs.view.effectTime = frameInputs_.effectTime;
    // The camera, not just the viewport. `view.position` is a real bytecode
    // binding — plenty of shipped effects orient or fade against the eye — and
    // an unset view leaves it at the origin, where an effect that normalises
    // (particle - eye) for a particle sitting on the emitter divides by zero and
    // writes NaN into its own Position field. That reads downstream as a quad
    // with NaN corners, which the rasteriser drops: the whole effect renders
    // nothing at all.
    inputs.view.view = ToCornflakesViewMat4(frameInputs_.view);
    inputs.view.proj = ToCornflakesProjMat4(frameInputs_.projection);
    // Renderer units per sim unit, which is what the eye position is divided by
    // to land in the same space the particles live in.
    inputs.renderUnitsPerSimUnit = s > 0.0f ? (1.0f / s) : 1.0f;

    ::whiteout::cornflakes::IssueBag issues;
    bundle.runtime->setSpawnerEnabled(running);
    PushAttributes(*bundle.runtime);
    bundle.runtime->tick(inputs, issues);
    if (running)
        bundle.effectAge += dt;

    // Hidden, it still simulates; the game draws it at scale 0.
    if (!drawn && bundle.backend)
        bundle.backend->Pending().Clear();
}

// `InternalUpdate` (0x14031C040), in its order: free the dying that have
// nothing left, the teleport kill, spawn, then tick the dying and the live
// instance. The live one that finishes on its own is gone for good — only the
// guide switching it off and on, a teleport or a restart brings it back — and
// one the guide or a pause stops retires to the dying list, so what it already
// emitted lives out.
void CornEffectsEmitter::Update(f32 dt, bool paused) {
    const bool hadPrevPos = (simFlags_ & SimFlag_UpdatedByAnim) != 0;

    if (paused)
        simFlags_ |= SimFlag_Paused;
    else
        simFlags_ &= ~SimFlag_Paused;

    const Vector3f newPos = {
        modelToWorld_.data[3][0],
        modelToWorld_.data[3][1],
        modelToWorld_.data[3][2],
    };
    const Vector3f oldPos = hadPrevPos ? position_ : newPos;
    position_ = newPos;

    std::erase_if(dying_, [](const RuntimeBundle& b) {
        return !b.runtime || b.emptyTicks >= kEmptyTicksToFinish;
    });

    // A jump of more than 200 units as the owner reappears kills every
    // instance outright (`KillCurrentEffect`): nothing lives out, and one that
    // had finished may spawn again.
    if ((simFlags_ & SimFlag_OwningAgentBecameVisible) != 0) {
        simFlags_ &= ~SimFlag_OwningAgentBecameVisible;
        const f32 dx = oldPos.x - newPos.x;
        const f32 dy = oldPos.y - newPos.y;
        const f32 dz = oldPos.z - newPos.z;
        if (dx * dx + dy * dy + dz * dz > 200.0f * 200.0f) {
            dying_.clear();
            live_ = RuntimeBundle{};
            simFlags_ &= ~SimFlag_KilledByEffect;
        }
    }

    simFlags_ |= SimFlag_UpdatedByAnim;

    const bool visible = (simFlags_ & SimFlag_OwningAgentIsVisible) != 0;
    const bool finished = (simFlags_ & SimFlag_KilledByEffect) != 0;
    // Drop the `assetModel_ &&` gate so the web build's lazy retry inside
    // TrySpawn can run when the .pkb arrives after the emitter was constructed.
    // TrySpawn returns false cleanly when assetModel_ is still null.
    if (!live_.runtime && visible && ShouldBeSpawning() && !finished)
        TrySpawn();

    // A dying instance is scaled by the node whatever popcornScaling says, as
    // `InternalUpdate` passes it.
    for (RuntimeBundle& b : dying_) {
        TickBundle(b, false, dt, hostScale_, visible || b.forceVisible);
        b.emptyTicks = HasDrawnParticles(*b.runtime) ? 0 : static_cast<u8>(b.emptyTicks + 1);
    }

    if (live_.runtime) {
        TickBundle(live_, true, dt, GetQuadScale(), visible);
        live_.emptyTicks = HasAnyParticles(*live_.runtime) ? 0 : static_cast<u8>(live_.emptyTicks + 1);
        if (live_.emptyTicks >= kEmptyTicksToFinish) {
            simFlags_ |= SimFlag_KilledByEffect;
            live_ = RuntimeBundle{};
        } else if (!ShouldBeSpawning()) {
            RetireLive(visible);
        }
    }

    simFlags_ &= ~SimFlag_RenderAttempted;
}

bool CornEffectsEmitter::Alive() const {
    return TotalAlive() > 0;
}

// Particles alive in every instance, live and dying.
i32 CornEffectsEmitter::TotalAlive() const {
    i32 n = 0;
    const auto count = [&n](const RuntimeBundle& b) {
        if (!b.runtime)
            return;
        for (std::size_t i = 0; i < b.runtime->layerCount(); ++i)
            n += static_cast<i32>(b.runtime->aliveCount(i));
    };
    count(live_);
    for (const RuntimeBundle& b : dying_)
        count(b);
    return n;
}

} // namespace whiteout::flakes::renderer::corn_effects
