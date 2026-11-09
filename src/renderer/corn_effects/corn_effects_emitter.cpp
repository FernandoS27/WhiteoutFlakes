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
#include <cornflakes/interface/sim/state_digest.hpp>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace whiteout::flakes::renderer::corn_effects {

namespace {

std::atomic<u64> g_nextEffectId{1};

::whiteout::cornflakes::EffectId NextEffectId() {
    return ::whiteout::cornflakes::EffectId{g_nextEffectId.fetch_add(1, std::memory_order_relaxed)};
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

// `ParseAnimationStates` (0x14031C610), in corn_guide.h.
void CornEffectsEmitter::ParseAnimVisibilityGuide() {
    guide_ = CornGuide::Parse(animVisibilityGuide_);
    if (!guide_.defaultOn)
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

    const bool enabled = guide_.Allows(currentAnimName_);
    sequenceScoped_ = enabled && !guide_.defaultOn;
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

// Pull the latest parsed model from the slot. Null until the host's pump
// fetches + parses + commits the .pkb bytes, at which point the slot's
// generation bumps and we see the model. No retry storm — Acquire was a
// one-time op in the constructor; here we just observe the slot.
const ::whiteout::cornflakes::EffectAssetModel* CornEffectsEmitter::PollAssetModel() {
    if (assetSlot_ != 0) {
        const u32 g = assets_.GenerationOf(assetSlot_);
        if (g != lastAssetGen_) {
            assetModel_ = assets_.ParticleAssetOf(assetSlot_);
            lastAssetGen_ = g;
        }
    }
    return assetModel_;
}

bool CornEffectsEmitter::TrySpawn() {
    if (!PollAssetModel())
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
    const u32 rngSeed =
        fixedSeed_ ? *fixedSeed_ : static_cast<u32>(effectId.value * 2654435761ull) ^ 0xC0FFEE00u;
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
        RecordIssues(issues, 0.0f);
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

    // The bind's issues and the backend prepare's, together.
    RecordIssues(issues, 0.0f);

    live_.bindArena = std::move(bindArena);
    live_.runtime = std::move(rt);
    live_.backend = std::move(backend);
    live_.rngSeed = rngSeed;
    live_.effectAge = 0.0f;
    live_.forceVisible = false;
    spawned_ = true;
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

    for (const auto& [name, value] : attributeOverrides_)
        rt.setAttribute(name, value);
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

void CornEffectsEmitter::Restart() {
    dying_.clear();
    live_ = RuntimeBundle{};
    simFlags_ &= ~(SimFlag_KilledByEffect | SimFlag_HostStopped);
    spawned_ = false;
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
    RecordIssues(issues, bundle.effectAge);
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
    // A zero step simulates nothing, so it is no evidence an instance is done:
    // a paused view renders any number of them.
    const bool stepped = dt > 0.0f;
    for (RuntimeBundle& b : dying_) {
        TickBundle(b, false, dt, hostScale_, visible || b.forceVisible);
        if (stepped)
            b.emptyTicks = HasDrawnParticles(*b.runtime) ? 0 : static_cast<u8>(b.emptyTicks + 1);
    }

    if (live_.runtime) {
        TickBundle(live_, true, dt, GetQuadScale(), visible);
        if (stepped)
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

// ---- The probe (EffectView) ----

namespace {

constexpr std::size_t kMaxIssues = 256;
constexpr std::string_view kAttributePrefix = "__a_";

std::string_view WithoutAttributePrefix(std::string_view name) {
    if (name.starts_with(kAttributePrefix))
        name.remove_prefix(kAttributePrefix.size());
    return name;
}

// The attribute some layer declares as @p name, in the runtime's own spelling.
const ::whiteout::cornflakes::AttributeDefault* FindDeclaredAttribute(
    const ::whiteout::cornflakes::EffectRuntime& rt, std::string_view name) {
    if (const auto* plan = rt.plan())
        for (const auto& layer : plan->layers)
            for (const auto& attr : layer.attributeDefaults)
                if (WithoutAttributePrefix(attr.name) == name)
                    return &attr;
    return nullptr;
}

void AppendJsonString(std::string& out, std::string_view s) {
    out += '"';
    for (const char c : s) {
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (static_cast<unsigned char>(c) < 0x20) {
            char esc[8];
            std::snprintf(esc, sizeof(esc), "\\u%04x", static_cast<unsigned>(c));
            out += esc;
        } else {
            out += c;
        }
    }
    out += '"';
}

// JSON has no NaN or infinity.
void AppendJsonNumber(std::string& out, f32 v) {
    if (!std::isfinite(v)) {
        out += "null";
        return;
    }
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.9g", static_cast<double>(v));
    out += buf;
}

// An integer or bool register keeps its bits in the float lanes.
bool IsIntegerBank(u8 b) {
    namespace bank = ::whiteout::cornflakes::bank;
    return b == bank::kBool || b == bank::kBool3 || b == bank::kInt || b == bank::kInt2 ||
           b == bank::kInt2Alt || b == bank::kInt3 || b == bank::kInt4;
}

} // namespace

const ::whiteout::cornflakes::EffectRuntime* CornEffectsEmitter::NewestRuntime() const {
    if (live_.runtime)
        return live_.runtime.get();
    for (auto it = dying_.rbegin(); it != dying_.rend(); ++it)
        if (it->runtime)
            return it->runtime.get();
    return nullptr;
}

std::size_t CornEffectsEmitter::LayerCount() const {
    const auto* rt = NewestRuntime();
    return rt ? rt->layerCount() : 0;
}

std::string_view CornEffectsEmitter::LayerName(std::size_t layer) const {
    const auto* rt = NewestRuntime();
    const auto* plan = rt ? rt->plan() : nullptr;
    return plan && layer < plan->layers.size() ? plan->layers[layer].name : std::string_view{};
}

u32 CornEffectsEmitter::AliveCount(std::size_t layer) const {
    std::size_t n = 0;
    if (live_.runtime)
        n += live_.runtime->aliveCount(layer);
    for (const RuntimeBundle& b : dying_)
        if (b.runtime)
            n += b.runtime->aliveCount(layer);
    return static_cast<u32>(n);
}

u64 CornEffectsEmitter::SpawnedTotal(std::size_t layer) const {
    u64 n = 0;
    if (live_.runtime)
        n += live_.runtime->spawnedTotal(layer);
    for (const RuntimeBundle& b : dying_)
        if (b.runtime)
            n += b.runtime->spawnedTotal(layer);
    return n;
}

u32 CornEffectsEmitter::LivePoolSize(std::size_t layer) const {
    return live_.runtime ? static_cast<u32>(live_.runtime->poolSize(layer)) : 0;
}

// In sim units, both sources. As ComputeWorldParticleBounds: the draw-time
// scale about the emitter, then corn space to game units.
bool CornEffectsEmitter::LayerBounds(std::size_t layer, Vector3f& outMin, Vector3f& outMax) const {
    namespace cf = ::whiteout::cornflakes;
    const f32 s = gameToCornEffectsScale_;
    const f32 pivot[3] = {position_.x * s, position_.y * s, position_.z * s};
    f32 lo[3] = {1e30f, 1e30f, 1e30f};
    f32 hi[3] = {-1e30f, -1e30f, -1e30f};
    bool have = false;
    const auto add = [&](const RuntimeBundle& b, f32 quadScale) {
        if (!b.runtime)
            return;
        const cf::EffectRuntime& rt = *b.runtime;
        f32 mn[3] = {1e30f, 1e30f, 1e30f};
        f32 mx[3] = {-1e30f, -1e30f, -1e30f};
        bool found = rt.positionSpread(layer, mn, mx) != 0;
        // positionSpread finds the field by the baker's names (`__Position`,
        // `Position_`); cornsyrup keeps its source's. A layer that draws says
        // which field it draws at: its packets carry that field.
        if (!found && rt.aliveCount(layer) != 0 && layer < rt.layerCount()) {
            const u32 id = rt.plan()->layers[layer].id.value;
            for (const auto& pkt : rt.lastPackets()) {
                if (pkt.layer.value != id)
                    continue;
                const auto bytes = pkt.slots[static_cast<std::size_t>(cf::RenderSlot::Position)];
                const std::size_t n = std::min<std::size_t>(pkt.particleCount, bytes.size() / sizeof(cf::Float3));
                const auto* pos = reinterpret_cast<const cf::Float3*>(bytes.data());
                for (std::size_t p = 0; p < n; ++p) {
                    const f32 at[3] = {pos[p].x, pos[p].y, pos[p].z};
                    for (int c = 0; c < 3; ++c) {
                        mn[c] = std::min(mn[c], at[c]);
                        mx[c] = std::max(mx[c], at[c]);
                    }
                    found = true;
                }
            }
        }
        if (!found)
            return;
        const f32 w = std::max(quadScale, 0.0f);
        for (int c = 0; c < 3; ++c) {
            lo[c] = std::min(lo[c], pivot[c] + (mn[c] - pivot[c]) * w);
            hi[c] = std::max(hi[c], pivot[c] + (mx[c] - pivot[c]) * w);
        }
        have = true;
    };
    add(live_, GetQuadScale());
    for (const RuntimeBundle& b : dying_)
        add(b, hostScale_);
    if (!have)
        return false;
    const f32 toGame = s > 0.0f ? (1.0f / s) : 1.0f;
    outMin = {lo[0] * toGame, lo[1] * toGame, lo[2] * toGame};
    outMax = {hi[0] * toGame, hi[1] * toGame, hi[2] * toGame};
    return true;
}

std::vector<std::string> CornEffectsEmitter::DeclaredAttributes() const {
    std::vector<std::string> out;
    const auto* rt = NewestRuntime();
    const auto* plan = rt ? rt->plan() : nullptr;
    if (!plan)
        return out;
    for (const auto& layer : plan->layers)
        for (const auto& attr : layer.attributeDefaults) {
            const std::string_view name = WithoutAttributePrefix(attr.name);
            if (std::find(out.begin(), out.end(), name) == out.end())
                out.emplace_back(name);
        }
    return out;
}

bool CornEffectsEmitter::SetAttributeOverride(std::string_view name, const std::array<f32, 4>& value) {
    const auto* rt = NewestRuntime();
    const auto* attr = rt ? FindDeclaredAttribute(*rt, name) : nullptr;
    if (!attr)
        return false;
    for (auto& [key, held] : attributeOverrides_)
        if (key == attr->name) {
            held = value;
            return true;
        }
    attributeOverrides_.emplace_back(std::string(attr->name), value);
    return true;
}

// The runtime keeps the last value it was sent, and PushAttributes resends only
// the attributes the game sends; any other goes back to its default here.
void CornEffectsEmitter::ClearAttributeOverrides() {
    const auto restore = [&](RuntimeBundle& b) {
        if (!b.runtime)
            return;
        for (const auto& [key, held] : attributeOverrides_)
            if (const auto* attr = FindDeclaredAttribute(*b.runtime, WithoutAttributePrefix(key)))
                b.runtime->setAttribute(key, attr->defaultValue);
    };
    restore(live_);
    for (RuntimeBundle& b : dying_)
        restore(b);
    attributeOverrides_.clear();
}

// Deduplicated on what the issue says, not on when: an invalid effect retries
// its spawn every Update, and one bad layer reports on every tick.
void CornEffectsEmitter::RecordIssues(const ::whiteout::cornflakes::IssueBag& bag, f32 effectAge) {
    for (const auto& issue : bag.view()) {
        const auto same = std::find_if(issues_.begin(), issues_.end(), [&](const IssueRecord& r) {
            return r.category == issue.category && r.code == issue.code && r.message == issue.message;
        });
        if (same != issues_.end()) {
            ++same->repeats;
            continue;
        }
        if (issues_.size() >= kMaxIssues)
            continue;
        issues_.push_back(
            {issue.severity, issue.category, issue.code, std::string(issue.message), 1, effectAge});
    }
}

u64 CornEffectsEmitter::DigestCombined() const {
    const auto* rt = NewestRuntime();
    return rt ? ::whiteout::cornflakes::digestEffect(*rt).combined : 0;
}

u64 CornEffectsEmitter::DigestLayer(std::size_t layer) const {
    const auto* rt = NewestRuntime();
    if (!rt)
        return 0;
    const auto digest = ::whiteout::cornflakes::digestEffect(*rt);
    if (layer >= digest.layers.size())
        return 0;
    ::whiteout::cornflakes::DigestHasher h;
    h.mixU64(digest.layers[layer].particles);
    h.mixU64(digest.layers[layer].spawnQueue);
    return h.value();
}

std::string CornEffectsEmitter::InspectParticle(std::size_t layer, std::size_t slot) const {
    const auto* rt = NewestRuntime();
    const auto* plan = rt ? rt->plan() : nullptr;
    if (!plan || layer >= plan->layers.size())
        return "{}";
    const auto p = rt->inspectParticle(layer, slot);
    if (!p.valid)
        return "{}";

    std::string out = "{\"layer\":" + std::to_string(layer) + ",\"slot\":" + std::to_string(slot) +
                      ",\"dead\":" + (p.dead ? "true" : "false") + ",\"lifeRatio\":";
    AppendJsonNumber(out, p.lifeRatio);
    out += ",\"selfId\":" + std::to_string(p.selfId) + ",\"fields\":{";
    // Each external once, under the name the layer's programs bind it by.
    std::vector<u16> seen;
    for (const auto& scope : ::whiteout::cornflakes::layerScopeExternals(plan->layers[layer]))
        for (const auto& binding : scope) {
            const u16 at = ::whiteout::cornflakes::resolveExternalSlot(binding);
            if (at >= p.externals.size() || std::find(seen.begin(), seen.end(), at) != seen.end())
                continue;
            if (!seen.empty())
                out += ',';
            seen.push_back(at);
            AppendJsonString(out, binding.name);
            out += ":[";
            const auto v = p.externals[at];
            const u8 n = v.componentCount > 0 ? std::min<u8>(v.componentCount, 4) : 4;
            for (u8 c = 0; c < n; ++c) {
                if (c > 0)
                    out += ',';
                if (IsIntegerBank(v.typeBank)) {
                    i32 bits = 0;
                    std::memcpy(&bits, &v.lanes[c], sizeof(bits));
                    out += std::to_string(bits);
                } else {
                    AppendJsonNumber(out, v.lanes[c]);
                }
            }
            out += ']';
        }
    out += "}}";
    return out;
}

} // namespace whiteout::flakes::renderer::corn_effects
