#include "renderer/particle/sc2/sc2_compose.h"

#include "renderer/sc2/sc2_element.h"
#include "renderer/sc2/sc2_element_math.h"
#include "renderer/sc2/sc2_world_vertex.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <utility>

namespace whiteout::flakes::renderer::particle::sc2 {

namespace {

/// The colour nodes are packed with alpha in the HIGH byte, then r, g, b —
/// the same packing `SampleColor` produces and OP6 pinned. The vertex
/// declaration normalises the four bytes; that normalise is not measured by
/// any gate, so it is spelled out here rather than folded into the expander.
std::array<f32, 4> UnpackColor(u32 v) {
    constexpr f32 k = renderer::sc2::kInv255;
    return {static_cast<f32>((v >> 16) & 0xFFu) * k,
            static_cast<f32>((v >> 8) & 0xFFu) * k,
            static_cast<f32>(v & 0xFFu) * k,
            static_cast<f32>((v >> 24) & 0xFFu) * k};
}

} // namespace

void ParticleStore::Init(u32 maxParticles) {
    const usize n = maxParticles;
    elements.assign(n, SpawnedElement{});
    vertices.assign(n, GpuVertex{});
    list.next.assign(n, ElementList::kNull);
    list.prev.assign(n, ElementList::kNull);
    // Everything free, in index order. `ElementList::Reset` does the
    // opposite — it links a pool that is entirely LIVE, which is the fixture
    // shape the retirement gate needs and not the shape a running emitter
    // starts in.
    for (usize i = 0; i < n; ++i)
        list.next[i] = (i + 1 < n) ? static_cast<i32>(i + 1) : ElementList::kNull;
    list.head = ElementList::kSentinel;
    list.tail = ElementList::kNull;
    list.freeHead = n != 0 ? 0 : ElementList::kNull;
    list.freeTail = n != 0 ? static_cast<i32>(n - 1) : ElementList::kNull;
    list.poolCount = 0;
    recycle = RecycleArray{};
}

i32 ParticleStore::Acquire() {
    const i32 node = list.freeHead;
    if (node < 0)
        return -1;
    const usize n = static_cast<usize>(node);
    list.freeHead = list.next[n];
    if (list.freeHead < 0) {
        list.freeHead = ElementList::kNull;
        list.freeTail = ElementList::kNull;
    }

    // Appended, not prepended: the head stays the OLDEST particle, which is
    // what makes `RetireExpired`'s forward walk stop early and what makes
    // the draw order oldest-first (OP8b).
    list.next[n] = ElementList::kSentinel;
    list.prev[n] = list.tail;
    if (list.tail >= 0)
        list.next[static_cast<usize>(list.tail)] = node;
    else
        list.head = node;
    list.tail = node;
    ++list.poolCount;
    return node;
}

std::array<f32, 16> Mat16(const Matrix44f& m) {
    std::array<f32, 16> out{};
    for (usize r = 0; r < 4; ++r)
        for (usize col = 0; col < 4; ++col)
            out[r * 4 + col] = m.data[r][col];
    return out;
}

QuadCamera CameraFromView(const Matrix44f& v) {
    QuadCamera cam;
    cam.billboardRight = {v.data[0][0], v.data[1][0], v.data[2][0]};
    cam.billboardUp = {v.data[0][1], v.data[1][1], v.data[2][1]};
    // `−(right × up)`, which for an orthonormal view basis is the negated
    // third column — the same forward the WC3 builder already takes out of
    // this matrix, so the two dialects face the same way.
    cam.direction = {-v.data[0][2], -v.data[1][2], -v.data[2][2]};
    // The world position whose view-space image is the origin: `eye = −t·Rᵀ`.
    const f32 tx = v.data[3][0];
    const f32 ty = v.data[3][1];
    const f32 tz = v.data[3][2];
    cam.eye = {-(tx * v.data[0][0] + ty * v.data[0][1] + tz * v.data[0][2]),
               -(tx * v.data[1][0] + ty * v.data[1][1] + tz * v.data[1][2]),
               -(tx * v.data[2][0] + ty * v.data[2][1] + tz * v.data[2][2])};
    return cam;
}

BatchDesc BatchDescFrom(const EmitterDesc& d) {
    BatchDesc b;
    namespace mid = renderer::sc2::MidChannel;
    b.sizeMidTime = d.look.midTime[mid::Size];
    b.colorMidTime = d.look.midTime[mid::Color];
    b.alphaMidTime = d.look.midTime[mid::Alpha];
    b.rotationMidTime = d.look.midTime[mid::Rotation];
    b.sizeMidHoldTime = d.look.midHold[mid::Size];
    b.colorMidHoldTime = d.look.midHold[mid::Color];
    b.alphaMidHoldTime = d.look.midHold[mid::Alpha];
    b.rotationMidHoldTime = d.look.midHold[mid::Rotation];
    b.flipbookStartInitIndex = d.look.flipbookStartInit;
    b.flipbookStartStopIndex = d.look.flipbookStartStop;
    b.flipbookEndInitIndex = d.look.flipbookEndInit;
    b.flipbookMidTime = d.look.flipbookMidTime;
    b.flipbookColumns = d.look.flipbookColumns;
    b.flipbookRows = d.look.flipbookRows;
    b.flipbookColumnFraction = d.look.flipbookColumnFraction;
    b.flipbookRowFraction = d.look.flipbookRowFraction;
    b.worldSpace = d.emit.worldSpace;
    return b;
}

InitWords InitRuntimeWords(const EmitterDesc& d) {
    InitWords w;
    const u32 flags = static_cast<u32>(d.flags);
    if ((flags & static_cast<u32>(ParticleFlag::ScaleTimeByParent)) != 0)
        w.stateFlags |= renderer::sc2::kStateScaleTimeByParent;
    if ((flags & static_cast<u32>(ParticleFlag::UseLocalTime)) != 0)
        w.stateFlags |= renderer::sc2::kStateUseLocalTime;
    // An ASSIGNMENT, not an or: an emitter with a fallback force pair loses the
    // two time bits it was just given. Transcribed, not tidied.
    if (d.motion.forcesFallback != 0)
        w.stateFlags = renderer::sc2::kStateForces;
    if (d.Has(ParticleAdditionalFlag::WorldSpace))
        w.stateFlags |= renderer::sc2::kStateWorldSpace;
    // `local | world << 16`: any world channel puts the pair at or above this.
    constexpr u32 kFirstWorldForceChannel = 0x10000u;
    if (d.motion.forces >= kFirstWorldForceChannel)
        w.stateFlags |= renderer::sc2::kStateWorldForces;
    // Strictly above the threshold: an amplitude of exactly 0.001 demotes the
    // emitter to Euler — `CanUseGpuMotion` tests `< 0.001` — and still leaves
    // its noise off.
    if (d.motion.noiseAmplitude > renderer::sc2::kNoiseThreshold)
        w.emitFlags |= renderer::sc2::kEmitNoise;
    if ((flags & static_cast<u32>(ParticleFlag::InheritParentVelocity)) != 0)
        w.stateFlags |= renderer::sc2::kStateInheritVelocity;
    // The load already asked `CanUseGpuMotion`; asking again here would be
    // a second spelling of the one selector.
    if (d.motion.analytic)
        w.stateFlags |= renderer::sc2::kStateGpuMotion;
    return w;
}

QuadFlags QuadFlagsFrom(const EmitterDesc& d, bool flipbookUv,
                              bool uvRandomOffset) {
    QuadFlags f;
    f.instanceType = d.look.instanceType;
    f.sizeInterp = static_cast<i32>(d.look.sizeSmoothing);
    f.colorInterp = static_cast<i32>(d.look.colorSmoothing);
    f.rotationInterp = static_cast<i32>(d.look.rotationSmoothing);
    f.localSpace = !d.emit.worldSpace;
    // `b_useModelInstancing` is a RENDER-CONTEXT bit, not a `PAR_` one, so it
    // is never set from the desc — a caller with hardware model instancing on
    // sets it after this returns.
    f.modelInstancing = false;
    f.proceduralPosition = d.motion.analytic;
    f.fixedTailLength = d.Has(ParticleFlag::FixTailLengthOnCreation);
    // A Pinned quad's `vInterpolator2` is its spawn origin, which the clamp
    // must not overwrite.
    f.clampedTailLength = d.Has(ParticleFlag::ClampTailLength) &&
                          InstanceTypeOf(d.look.instanceType) != InstanceType::Pinned;
    f.randomFlipbookStart = d.Has(ParticleFlag::RandomFlipbookStart);
    f.flipbookUv = flipbookUv;
    f.uvRandomOffset = uvRandomOffset;
    return f;
}

QuadInput QuadInputFrom(const GpuVertex& v) {
    QuadInput q;
    q.position = {v.position[0], v.position[1], v.position[2]};
    // `int4 vSize` and `int4 vRotation`, fed from Short4 lanes: SIGNED, so a
    // negative key is negative and not 2048 rad past it.
    const auto s16 = [](u16 lane) { return static_cast<f32>(static_cast<i16>(lane)); };
    for (usize i = 0; i < 4; ++i)
        q.size[i] = s16(v.size[i]);
    for (usize i = 0; i < 3; ++i)
        q.color[i] = UnpackColor(v.color[i]);
    q.rotation = {s16(v.rotation[0]), s16(v.rotation[1]), s16(v.rotation[2]),
                  s16(v.flipbookRand)};
    q.birthTime = v.birthTime;
    q.deathTime = v.deathTime;
    q.drag = v.drag;
    q.invDrag = v.invDrag;
    q.velocity = {v.velocity[0], v.velocity[1], v.velocity[2]};
    q.invMass = v.invMass;
    q.instanceVec = {v.instanceVec[0], v.instanceVec[1], v.instanceVec[2]};
    q.gravityZ = v.gravityZ;
    q.noise = {v.noise[0], v.noise[1], v.noise[2]};
    q.flipbookRandStart = v.flipbookRandStart;
    return q;
}

f32 SortKeyOf(const GpuVertex& v, const QuadCamera& camera, SortKey sort) {
    if (sort == SortKey::Height)
        return v.position[2];
    // y and z summed first, then x — the decompile's grouping.
    return ((v.position[1] - camera.eye.y) * camera.direction.y +
            (v.position[2] - camera.eye.z) * camera.direction.z) +
           (v.position[0] - camera.eye.x) * camera.direction.x;
}

namespace {

using Keyed = std::pair<f32, i32>;

/// `CompareFloatAsc` (0x1029333C0): `ucomiss a, b; cmova −1`, else 1. It never
/// answers 0, and a NaN on either side answers 1.
int CompareKeys(const Keyed& a, const Keyed& b) {
    return a.first > b.first ? -1 : 1;
}

/// The qsort at 0x100D0EA50, the old C runtime's: the middle element swapped to
/// the front as the pivot, two-sided partition, the larger half pushed and the
/// smaller looped on, and below 9 elements a selection pass that moves the
/// last-found maximum to the end. Unstable, but deterministic: transcribed so
/// that equal keys land where retail's land.
void SortLikeRetail(std::vector<Keyed>& a) {
    if (a.size() < 2)
        return;
    std::vector<std::pair<usize, usize>> stack;
    usize lo = 0;
    usize hi = a.size() - 1;
    for (;;) {
        const usize size = hi - lo + 1;
        bool more = false;
        if (size < 9) {
            for (usize top = hi; top > lo; --top) {
                usize max = lo;
                for (usize p = lo + 1; p <= top; ++p) {
                    if (CompareKeys(a[p], a[max]) > 0)
                        max = p;
                }
                std::swap(a[max], a[top]);
            }
        } else {
            std::swap(a[lo + size / 2], a[lo]);
            usize loguy = lo;
            usize higuy = hi + 1;
            for (;;) {
                do {
                    ++loguy;
                } while (loguy <= hi && CompareKeys(a[loguy], a[lo]) <= 0);
                do {
                    --higuy;
                } while (higuy > lo && CompareKeys(a[higuy], a[lo]) >= 0);
                if (higuy < loguy)
                    break;
                std::swap(a[loguy], a[higuy]);
            }
            std::swap(a[lo], a[higuy]);
            // `higuy − 1 − lo >= hi − loguy` in bytes, which in whole elements
            // is the left part strictly longer than the right.
            if (static_cast<i64>(higuy - lo) > static_cast<i64>(hi) - static_cast<i64>(loguy)) {
                if (lo + 1 < higuy)
                    stack.emplace_back(lo, higuy - 1);
                if (loguy < hi) {
                    lo = loguy;
                    more = true;
                }
            } else {
                if (loguy < hi)
                    stack.emplace_back(loguy, hi);
                if (lo + 1 < higuy) {
                    hi = higuy - 1;
                    more = true;
                }
            }
        }
        if (more)
            continue;
        if (stack.empty())
            return;
        lo = stack.back().first;
        hi = stack.back().second;
        stack.pop_back();
    }
}

} // namespace

void DrawOrder(const ParticleStore& store, const QuadCamera& camera, bool sortReverse,
               SortKey sort, std::vector<i32>& order) {
    order.clear();
    if (sort == SortKey::None) {
        if (sortReverse)
            store.list.WalkBackward(order);
        else
            store.list.Walk(order);
        return;
    }
    // `BuildRenderBatch_CPU` (OP11c): the keys collected in list order, off the
    // element's own position, never taken into world space, a local emitter's
    // too; sorted DESCENDING as floats, the farthest first; SortReverse walks
    // the sorted run from its end, so its ties come out in exactly the
    // opposite order.
    store.list.Walk(order);
    std::vector<Keyed> keyed;
    keyed.reserve(order.size());
    for (const i32 node : order)
        keyed.emplace_back(SortKeyOf(store.vertices[static_cast<usize>(node)], camera, sort), node);
    SortLikeRetail(keyed);
    for (usize i = 0; i < keyed.size(); ++i)
        order[i] = keyed[sortReverse ? keyed.size() - 1 - i : i].second;
}

namespace {

// The walk, the sort and the expansion both vertex shapes share; @p emit
// writes one corner of an expanded quad.
template <class Emit>
usize BuildQuadsWith(const ParticleStore& store, const QuadBatch& batch, const QuadCamera& camera,
                     const QuadFlags& flags, bool sortReverse, SortKey sort, Emit&& emit) {
    std::vector<i32> order;
    DrawOrder(store, camera, sortReverse, sort, order);

    usize drawn = 0;
    for (const i32 node : order) {
        const usize n = static_cast<usize>(node);
        if (n >= store.vertices.size())
            break;
        const QuadResult q =
            ExpandQuad(QuadInputFrom(store.vertices[n]), batch, camera, flags);
        if (!q.supported)
            continue;
        // c0 c1 c2 / c3 c2 c1 over `kCorners` — the same winding every other
        // dialect's quad takes, so one pipeline state draws all of them.
        for (const usize k : {usize{0}, usize{1}, usize{2}, usize{3}, usize{2}, usize{1}})
            emit(q, k);
        ++drawn;
    }
    return drawn;
}

} // namespace

usize BuildQuads(const ParticleStore& store, const QuadBatch& batch,
                    const QuadCamera& camera, const QuadFlags& flags,
                    bool sortReverse, std::vector<Vertex>& out, SortKey sort,
                    f32 hostScale) {
    namespace vs = whiteout::flakes::renderer::sc2::vs;
    return BuildQuadsWith(store, batch, camera, flags, sortReverse, sort,
                          [&](const QuadResult& q, usize k) {
                              out.push_back({vs::Scale(q.corner[k].position, hostScale),
                                             q.corner[k].normal,
                                             {q.color[0], q.color[1], q.color[2], q.color[3]},
                                             q.corner[k].uv});
                          });
}

usize BuildQuads(const ParticleStore& store, const QuadBatch& batch,
                    const QuadCamera& camera, const QuadFlags& flags,
                    bool sortReverse, std::vector<renderer::sc2::M3WorldVertex>& out,
                    SortKey sort, f32 hostScale) {
    namespace vs = whiteout::flakes::renderer::sc2::vs;
    return BuildQuadsWith(store, batch, camera, flags, sortReverse, sort,
                          [&](const QuadResult& q, usize k) {
                              const QuadCorner& c = q.corner[k];
                              renderer::sc2::M3WorldVertex v;
                              v.position = vs::Scale(c.position, hostScale);
                              v.normal = c.normal;
                              // .w of the pair: the random UV offset a layer
                              // with LAYR 0x2000 adds to the plain UV.
                              v.tangent = {c.tangent.x, c.tangent.y, c.tangent.z, q.randomOffset.x};
                              v.binormal = {c.binormal.x, c.binormal.y, c.binormal.z, q.randomOffset.y};
                              v.color = {q.color[0], q.color[1], q.color[2], q.color[3]};
                              // The flipbook cell (when the flags walk one) and
                              // the plain corner UV: each layer picks its own.
                              v.uv = {c.uv.x, c.uv.y, c.plainUv.x, c.plainUv.y};
                              out.push_back(v);
                          });
}

Crossing CrossSquirtKeys(const EmitterDesc& d, std::span<const ClockSample> players,
                               SquirtMemory& memory, i32 frameDtMs) {
    Crossing out;
    if (players.empty())
        return out;
    // A sequence change: the first sample, a different player list, or a clip
    // that does not loop stepping backwards. A looping player stepping back is
    // its wrap, which the reader handles itself.
    bool changed = !memory.valid || memory.stcs.size() != players.size();
    for (usize p = 0; p < players.size() && !changed; ++p) {
        changed = memory.stcs[p] != players[p].stc ||
                  (!players[p].loop && players[p].timeMs < memory.timeMs[p]);
    }
    const usize slots = d.emit.squirt.size();
    out.bursts.assign(slots, 0u);
    if (memory.sinks.size() != slots)
        memory.sinks.assign(slots, KeySink{});

    // One contiguous run of keys per player, spanned only once the vectors
    // have stopped growing.
    struct Run {
        usize from = 0, count = 0;
        i32 frame = 0;
    };
    std::vector<i32> times;
    std::vector<u16> values;
    std::vector<Run> runs;
    std::vector<KeyPlayer> live;
    for (usize s = 0; s < slots; ++s) {
        times.clear();
        values.clear();
        runs.clear();
        for (const ClockSample& p : players) {
            const usize from = times.size();
            bool resolved = false;
            i32 trackEnd = 0;
            for (const auto& key : d.emit.squirt[s]) {
                if (key.stc != p.stc)
                    continue;
                resolved = true;
                trackEnd = key.trackEnd;
                // A looping player's frame never passes its track's end, so a
                // key authored past it is one the player can never cross. The
                // wrapped arm reports the tail from the cursor, and would count
                // it on every wrap; retail's keeps only a key AT the cursor.
                if (p.loop && key.trackEnd > 0 && static_cast<i32>(key.timeMs) > key.trackEnd)
                    continue;
                times.push_back(static_cast<i32>(key.timeMs));
                values.push_back(static_cast<u16>(static_cast<i32>(key.amount)));
            }
            // No track in this player's container, or one that ends at 0:
            // retail skips the player without consuming a cursor slot. A track
            // whose every key was clipped above still takes its slot.
            if (!resolved || trackEnd == 0) {
                times.resize(from);
                values.resize(from);
                continue;
            }
            // The whole frame modulo the track's end, truncating as `idiv`
            // does — and only for a looping player.
            const i32 frame = (p.loop && trackEnd > 0) ? p.timeMs % trackEnd : p.timeMs;
            runs.push_back({from, times.size() - from, frame});
        }
        if (runs.empty())
            continue;
        live.clear();
        for (const Run& r : runs) {
            live.push_back({{std::span<const i32>(times).subspan(r.from, r.count),
                             std::span<const u16>(values).subspan(r.from, r.count)},
                            r.frame});
        }
        KeySink& sink = memory.sinks[s];
        if (changed) {
            sink.prime = true;
            CollectCrossedKeys(live, -frameDtMs, sink);
        }
        if (CollectCrossedKeys(live, 0, sink))
            out.bursts[s] = static_cast<u32>(SquirtBurst(sink));
    }
    memory.stcs.resize(players.size());
    memory.timeMs.resize(players.size());
    for (usize p = 0; p < players.size(); ++p) {
        memory.stcs[p] = players[p].stc;
        memory.timeMs[p] = players[p].timeMs;
    }
    memory.valid = true;
    return out;
}

i32 ActiveSequence(std::span<const ClockSample> players) {
    // The players arrive in priority order, and a dead one is never among
    // them. The playlist holds a concurrent global on top for the blend
    // budget; retail inserted it before any host play, so a host play of the
    // same priority is ahead of it there. Among globals, the list's own order.
    const ClockSample* best = nullptr;
    for (const ClockSample& p : players) {
        if (p.blendingOut)
            continue;
        if (best != nullptr && (p.priority < best->priority || !best->global))
            break;
        if (best == nullptr || !p.global)
            best = &p;
    }
    return best != nullptr ? static_cast<i32>(best->sequence) : -1;
}

} // namespace whiteout::flakes::renderer::particle::sc2
