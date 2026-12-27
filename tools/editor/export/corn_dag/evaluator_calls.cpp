// The calls a program makes, as the cornflakes VM runs them
// (`cbem_dispatchers.cpp`).

#include "../corn_dag.h"

#include "dag_values.h"
#include "evaluator.h"

#include <cornflakes/sampler/turbulence.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <string_view>

namespace whiteout::flakes::corn_dag {

const Value* Evaluator::Handing::At(const std::string& name, u32 k) const {
    if (const auto it = spread.find(name); it != spread.end() && k < it->second.size())
        return &it->second[k];
    const auto it = elements.find(name);
    return it != elements.end() ? &it->second : nullptr;
}

std::vector<Value> Evaluator::Spread(const Lerp& lerp, u32 count) const {
    const auto places = spreads_.find(lerp.key);
    std::vector<Value> out;
    for (u32 k = 0; k < count; ++k) {
        const f64 t =
            places != spreads_.end() && k < places->second.size() ? places->second[k] : 1.0;
        Value v = lerp.a;
        v.width = std::max(lerp.a.width, lerp.b.width);
        f64 length = 0.0;
        for (std::size_t lane = 0; lane < 4; ++lane) {
            v.v[lane] = lerp.a.v[lane] + (lerp.b.v[lane] - lerp.a.v[lane]) * t;
            length += v.v[lane] * v.v[lane];
        }
        constexpr u8 kTurnWidth = 4;
        if (lerp.unit && v.width == kTurnWidth && length > 0.0)
            for (f64& lane : v.v)
                lane /= std::sqrt(length);
        out.push_back(v);
    }
    return out;
}

Value Evaluator::Timeline(const corn_read::Sampler& times, f64 end, const Scene& scene) {
    // The root timeline: a burst at each listed time inside the window, the
    // first placed where its event falls in it (the game's EventStream; the
    // root template's times leave it the rest).
    u32 count = 0;
    f64 cursor = 1.0;
    const f64 t0 = end - scene.dt;
    std::vector<f64> spread;
    for (const f32 t : times.eventTimes)
        if (t >= t0 && t < end) {
            const f64 place = scene.dt > 0.0 ? std::min((t - t0) / scene.dt, 1.0) : 1.0;
            if (count++ == 0)
                cursor = place;
            spread.push_back(place);
        }
    const i64 key = keys_++;
    generated_[key] = count;
    cursors_[key] = cursor;
    spreads_[key] = std::move(spread);
    if (std::abs(end - scene.effectAge) > scene.dt)
        away_.insert(key);
    Value out = Vec({0.0, static_cast<f64>(count), static_cast<f64>(key)});
    out.integral = true;
    return out;
}

void Evaluator::Build(i32 node, const Value& generated, const Value& a, const Value& b,
                      f64 packed) {
    // `dispatchBuildPayloadElement`: an element of semantic 0 hands its first
    // value; any other lerps toward the second, each spawn at its place in
    // the step; 3 and 4 keep a turn of unit length.
    const u32 semantic = static_cast<u32>(packed) & 0xFFu;
    constexpr u32 kTurnSemantic = 3, kOrientationSemantic = 4;
    if (semantic != 0)
        built_[node] = {a, b, static_cast<i64>(Lane(generated, 2)),
                        semantic == kTurnSemantic || semantic == kOrientationSemantic};
}

void Evaluator::Hand(const std::string& event, u32 count) {
    const auto p = pending_.find(event);
    if (p == pending_.end())
        return;
    // What it hands its spawns, each element by its declared name.
    if (count > 0) {
        const std::string_view name =
            std::string_view(event).substr(event.rfind("__e_", 0) == 0 ? 4 : 0);
        const corn_read::EventDecl* decl = nullptr;
        for (const corn_read::EventDecl& d : layer_.eventDecls)
            if (d.name == name || d.name == event)
                decl = &d;
        Handing h{event, count, {}, {}};
        const auto lerps = pendingLerps_.find(event);
        for (const auto& [index, value] : p->second) {
            if (decl == nullptr || index >= decl->payload.size())
                continue;
            h.elements[decl->payload[index]] = value;
            if (lerps == pendingLerps_.end())
                continue;
            if (const auto lerp = lerps->second.find(index); lerp != lerps->second.end())
                h.spread[decl->payload[index]] = Spread(lerp->second, count);
        }
        handed_.push_back(std::move(h));
    }
    pending_.erase(p);
    pendingLerps_.erase(event);
}

Value Evaluator::Call(const DagNode& n, Fields& fields, const Scene& scene, Rng& rng) {
    const auto arg = [&](std::size_t k) -> const Value& {
        static const Value kZero{};
        if (k >= n.args.size())
            return kZero;
        const auto it = index_.find(n.args[k]);
        return it == index_.end() ? kZero : values_[it->second];
    };
    Value out;
    out.width = n.width;
    out.integral = n.integral;
    const std::string& c = n.name;

    if (!n.object.empty()) {
        const corn_read::Sampler* s = layer_.FindSampler(n.object);
        const corn_read::SamplerKind kind =
            s != nullptr ? s->kind : corn_read::SamplerKind::Unknown;
        if (kind == corn_read::SamplerKind::Curve && c == "sample") {
            const std::array<f32, 4> v = s->curve.Sample(static_cast<f32>(Lane(arg(0), 0)));
            for (int k = 0; k < 4; ++k)
                out.v[k] = v[k];
            return out;
        }
        if (kind == corn_read::SamplerKind::Shape && c == "samplePosition") {
            std::array<f64, 3> p{};
            if (!SampleShape(s->shape, rng, p))
                Note("shape " + std::to_string(static_cast<u32>(s->shape.type)));
            if (scene.pins != nullptr)
                if (const auto pin = scene.pins->find(n.object); pin != scene.pins->end())
                    p = pin->second;
            p = RotateEuler(p, s->shape.euler);
            for (int k = 0; k < 3; ++k)
                out.v[k] = p[k] * s->shape.scale[k] + s->shape.position[k];
            out.width = 3;
            return out;
        }
        if (kind == corn_read::SamplerKind::EventStream && c == "duration") {
            const f64 d = s->eventTimes.empty() ? 0.0 : s->eventTimes.back();
            return Scalar(d);
        }
        // Events: a spawn is the count its generator made, once kicked.
        if (c == "initPayload") {
            // The generator's i32x3 carries its key in lane 2.
            return Scalar(Lane(arg(n.args.size() > 1 ? 1 : 0), 2), true);
        }
        if (c == "kick") {
            const i64 key = static_cast<i64>(Lane(arg(0), 0));
            u32 count = 0;
            if (const auto it = generated_.find(key); it != generated_.end())
                kicked_[n.object] += count = it->second;
            if (away_.contains(key))
                kickedAway_.push_back(n.object);
            if (count > 0 && !kickTimes_.contains(n.object)) {
                // A step's window runs from its dt down to 0; a spawn (init)
                // sits at one moment, the time it was born with.
                const auto cursor = cursors_.find(key);
                const f64 at = cursor != cursors_.end() ? cursor->second : 0.0;
                kickTimes_[n.object] = scene.dt * (program_.stage == "init" ? 1.0 : 1.0 - at);
            }
            Hand(n.object, count);
            return out;
        }
        // A spatial layer stages a place (handle, place, payload id) and
        // files it under a key (handle, key), as cornflakes' `insert` does.
        const bool spatial = std::any_of(
            program_.externals.begin(), program_.externals.end(),
            [&](const corn_read::External& e) { return e.is == "spatial" && e.name == n.object; });
        if (spatial && c == "appendPayload") {
            staged_[n.object] = arg(1);
            return arg(0);
        }
        if (spatial && c == "insert") {
            const auto it = staged_.find(n.object);
            filed_.push_back({n.object, it != staged_.end() ? it->second : arg(1), arg(1)});
            return out;
        }
        if (c == "appendPayload" && n.args.size() >= 3) {
            const u32 index = static_cast<u32>(Lane(arg(1), 0));
            pending_[n.object][index] = arg(2);
            if (const auto built = built_.find(n.args[2]); built != built_.end())
                pendingLerps_[n.object][index] = built->second;
            return arg(0);
        }
        if (c == "appendPayload" || c == "allocatePayload" || c == "insert")
            return out;
        if (kind == corn_read::SamplerKind::EventStream && c == "generate")
            return Timeline(*s, n.args.size() > 2 ? Lane(arg(2), 0) : scene.effectAge, scene);
        // A spatial-layer query is dropped (D§9.7): it finds nothing.
        if (c == "closestF3" || c.rfind("sumKernel", 0) == 0)
            return out;
        // Turbulence as cornflakes builds and samples its procedural field
        // (`buildTurbulenceSampler`, `sampleTurbulenceToReg`); a vector
        // field's is not read.
        if (scene.turbulence && kind == corn_read::SamplerKind::Turbulence && c == "sample" &&
            s->Number("DataSource", 0.0) != 1.0) {
            namespace cf = ::whiteout::cornflakes;
            cf::SamplerTurbulence tb;
            const auto number = [&](std::string_view field, f64 fallback) {
                return static_cast<f32>(s->Number(field, fallback));
            };
            tb.strength = number("Strength", 0.1);
            tb.wavelength = number("Wavelength", 0.5);
            tb.globalScale = number("GlobalScale", 1.0);
            tb.lacunarity = number("Lacunarity", 0.5);
            tb.gain = number("Gain", 0.5);
            tb.gainMultiplier = number("GainMultiplier", 1.0);
            tb.octaves = static_cast<u32>(s->Number("Octaves", 2.0));
            tb.interpolator = static_cast<u32>(s->Number("Interpolator", 1.0));
            tb.seed = static_cast<u32>(s->Number("InitialSeed", 1114229502.0));
            tb.timeScale = number("TimeScale", 0.0);
            tb.timeBase = number("TimeBase", 0.0);
            tb.timeRandomVariation = number("TimeRandomVariation", 0.5);
            std::array<f32, cf::kTurbulenceGradientCount> basis{}, spin{}, grads{};
            cf::generateTurbulenceBasis(tb.seed, tb.timeRandomVariation, basis, spin);
            cf::rotateTurbulenceBasis(basis, spin, 0.0f, grads);
            tb.rigidBasis = basis;
            tb.spinRate = spin;
            tb.gradients = grads;
            const Value& at = arg(0);
            const cf::Float3 v = cf::sampleTurbulenceVelocity(
                tb,
                cf::Float3{static_cast<f32>(Lane(at, 0)), static_cast<f32>(Lane(at, 1)),
                           static_cast<f32>(Lane(at, 2))},
                static_cast<f32>(scene.effectAge));
            out = Vec({v.x, v.y, v.z});
            return out;
        }
        // A calm scene: turbulence is still.
        if (scene.calm && kind == corn_read::SamplerKind::Turbulence)
            return out;
        Note("call " + n.object + "." + c);
        return out;
    }

    // A calm scene: every ray misses, as cornflakes' `scene.intersect` returns
    // with nothing hit (the normal +x, the distance infinite). With a ground,
    // (origin, dir, length, enabled) hits its plane as `PlaneSceneQuery` does.
    if ((scene.calm || scene.ground) && c.rfind("scene.intersect", 0) == 0) {
        out.v = {1.0, 0.0, 0.0, std::numeric_limits<f64>::infinity()};
        out.width = 4;
        if (n.args.size() >= 3) {
            const f64 length = Lane(arg(2), 0) > 0.0 ? Lane(arg(2), 0) : 1.0;
            Ray ray;
            for (std::size_t k = 0; k < 3; ++k) {
                ray.from[k] = Lane(arg(0), k);
                ray.to[k] = ray.from[k] + Lane(arg(1), k) * length;
            }
            rays_.push_back(ray);
        }
        if (scene.ground && n.args.size() >= 4 && Lane(arg(3), 0) != 0.0)
            if (const f64 dz = Lane(arg(1), 2); dz != 0.0) {
                const f64 t = (*scene.ground - Lane(arg(0), 2)) / dz;
                if (t >= 0.0 && t <= 1.0 && t < Lane(arg(2), 0))
                    out.v = {0.0, 0.0, 1.0, t};
            }
        return out;
    }

    if (c == "rand") {
        const Value& lo = arg(0);
        const Value& hi = arg(1);
        const std::size_t w = std::max<std::size_t>({1, n.width, lo.width, hi.width});
        for (std::size_t k = 0; k < w && k < 4; ++k)
            out.v[k] = Lane(lo, k) + (Lane(hi, k) - Lane(lo, k)) * rng.Uniform();
        out.width = static_cast<u8>(std::min<std::size_t>(4, w));
        return out;
    }
    if (c == "vrand") {
        const f64 phi = rng.Uniform() * kTwoPi;
        const f64 cosT = 1.0 - 2.0 * rng.Uniform();
        const f64 sinT = std::sqrt(std::max(0.0, 1.0 - cosT * cosT));
        f64 r = 1.0;
        if (n.args.size() >= 2) {
            const f64 a = std::max(0.0, Lane(arg(0), 0));
            const f64 b = std::max(0.0, Lane(arg(1), 0));
            const f64 r3min = std::pow(std::min(a, b), 3.0);
            const f64 r3max = std::pow(std::max(a, b), 3.0);
            r = std::cbrt(r3min + (r3max - r3min) * rng.Uniform());
        }
        // As the VM lays it out: the polar axis is y.
        return Vec({sinT * std::cos(phi) * r, cosT * r, sinT * std::sin(phi) * r});
    }
    if (c == "generate") {
        // generate(accumulator, offset, interval, start, end): the carry rides
        // lane 0 as a float's bits, the running total lane 1.
        const Value& acc = arg(0);
        const f64 carry = FloatBitsOf(Lane(acc, 0));
        const f64 offset = Lane(arg(1), 0);
        const f64 interval = Lane(arg(2), 0);
        const i32 prior = AsI32(Lane(acc, 1));
        u32 count = 0;
        f64 newCarry = std::isfinite(carry) ? carry : 0.0;
        f64 cursor = 0.0;
        std::vector<f64> spread;
        if (interval > 1e-12) {
            const f64 perStep = offset * (1.0 / interval);
            const f64 total = std::max(0.0, newCarry + perStep);
            if (total > 1e-10)
                count = static_cast<u32>(static_cast<f32>(total));
            // The first spawn's place in the frame: one step past the carry,
            // inside the generate's [start, end] of the frame.
            if (perStep > 1e-8) {
                const f64 start = std::isfinite(Lane(arg(3), 0)) ? Lane(arg(3), 0) : 0.0;
                const f64 end = std::isfinite(Lane(arg(4), 0)) ? Lane(arg(4), 0) : 0.0;
                cursor = start + (end - start) * std::min((1.0 - newCarry) / perStep, 1.0);
                // Each spawn a step past the last, as cornflakes places it.
                for (u32 k = 0; k < count; ++k)
                    spread.push_back(std::min((k + 1.0 - newCarry) / perStep, 1.0));
            }
            newCarry = total - std::floor(total);
        }
        const i64 key = keys_++;
        generated_[key] = count;
        cursors_[key] = cursor;
        spreads_[key] = std::move(spread);
        out = Vec({BitsOfFloat(newCarry), static_cast<f64>(prior + static_cast<i32>(count)),
                   static_cast<f64>(key)});
        out.integral = true;
        return out;
    }
    if (c == "trigger") {
        const u32 fire = Lane(arg(0), 0) != 0.0 ? 1u : 0u;
        const i64 key = keys_++;
        generated_[key] = fire;
        cursors_[key] = std::clamp(Lane(arg(1), 0), 0.0, 1.0);
        spreads_[key] = std::vector<f64>(fire, cursors_[key]);
        out = Vec({0.0, static_cast<f64>(fire), static_cast<f64>(key)});
        out.integral = true;
        return out;
    }
    if (c == "self.kill") {
        if (Lane(arg(0), 0) != 0.0)
            killed_ = true;
        return out;
    }
    if (c == "effect.age")
        return Scalar(std::max(0.0, scene.effectAge));
    if (c == "effect.isRunning")
        return Scalar(scene.running ? 1.0 : 0.0, true);
    if (c == "effect.position")
        return Vec({scene.emitter.t[0], scene.emitter.t[1], scene.emitter.t[2]});
    if (c == "effect.axisUp" || c == "effect.axisSide" || c == "effect.axisForward") {
        const int col = c == "effect.axisSide" ? 0 : (c == "effect.axisForward" ? 1 : 2);
        return Vec({scene.emitter.r[0][col], scene.emitter.r[1][col], scene.emitter.r[2][col]});
    }
    if (c.rfind("xform_", 0) == 0) {
        const bool point = c.find("_f_") != std::string::npos;
        u32 mask = kFilter | (kSpaceLocalBit << kSpaceEnterShift);
        if (n.args.size() >= 2) {
            const i32 mv = AsI32(Lane(arg(1), 0));
            if (mv != 0)
                mask = static_cast<u32>(mv);
        }
        const u32 filter = mask & kFilter;
        const u32 enter = (mask >> kSpaceEnterShift) & kSpaceMask;
        const u32 leave = (mask >> kSpaceLeaveShift) & kSpaceMask;
        const std::array<f64, 3> in = Xyz(arg(0));
        std::array<f64, 3> v = in;
        const bool bothLocal = (enter & kSpaceLocalBit) != 0 && (leave & kSpaceLocalBit) != 0;
        if (enter != leave && !bothLocal) {
            const bool toWorld = (enter & kSpaceLocalBit) != 0;
            const bool toLocal = (leave & kSpaceLocalBit) != 0;
            if (toWorld && !toLocal && scene.handedAt && program_.stage == "init") {
                // cornflakes' payload path: the handed turn, then the handed place.
                if ((filter & kFilterQ) != 0 && scene.handedTurns)
                    v = ApplyFrame(scene.emitter, in, kFilterQ, point, false);
                if (point && (filter & kFilterT) != 0) {
                    const std::array<f64, 3> at =
                        ApplyFrame(scene.emitter, *scene.handedAt, kFilter, true, false);
                    for (int k = 0; k < 3; ++k)
                        v[k] += at[k];
                }
            } else if (toWorld || toLocal) {
                v = ApplyFrame(scene.emitter, in, filter, point, !toWorld);
            }
        }
        return Vec({v[0], v[1], v[2]});
    }
    if (c == "view.position")
        return Vec({scene.eye[0], scene.eye[1], scene.eye[2]});
    if (c.rfind("scene.orientation", 0) == 0) {
        // The turn of +z onto the forward (cornflakes' dispatchSceneOrientation).
        const std::array<f64, 3> f = Xyz(arg(0));
        f64 q[4] = {-f[1], f[0], 0.0, 1.0 + f[2]};
        const f64 m = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
        if (m < 1e-6)
            return Vec({1.0, 0.0, 0.0, 0.0});
        return Vec({q[0] / m, q[1] / m, q[2] / m, q[3] / m});
    }
    if (c == "rgb2hsv") {
        const Value& a = arg(0);
        const f64 r = Lane(a, 0), g = Lane(a, 1), b = Lane(a, 2);
        const f64 vmax = std::max({r, g, b});
        const f64 vmin = std::min({r, g, b});
        const f64 d = vmax - vmin;
        f64 h = 0.0, s = 0.0;
        if (d > 1e-6) {
            if (vmax == r) {
                h = (g - b) / d;
                if (h < 0.0)
                    h += 6.0;
            } else if (vmax == g) {
                h = 2.0 + (b - r) / d;
            } else {
                h = 4.0 + (r - g) / d;
            }
            h /= 6.0;
            s = d / vmax;
        }
        return Vec({h, s, vmax, a.width >= 4 ? Lane(a, 3) : 1.0});
    }
    if (c == "hsv2rgb") {
        const Value& a = arg(0);
        const f64 h = Lane(a, 0);
        const f64 s = std::clamp(Lane(a, 1), 0.0, 1.0);
        const f64 v = std::max(0.0, Lane(a, 2));
        const auto frac = [](f64 x) { return x - std::floor(x); };
        const f64 rx = std::clamp(std::abs(frac(h + 1.0) * 6.0 - 3.0) - 1.0, 0.0, 1.0);
        const f64 ry = std::clamp(std::abs(frac(h + 2.0 / 3.0) * 6.0 - 3.0) - 1.0, 0.0, 1.0);
        const f64 rz = std::clamp(std::abs(frac(h + 1.0 / 3.0) * 6.0 - 3.0) - 1.0, 0.0, 1.0);
        return Vec({v * (1.0 + (rx - 1.0) * s), v * (1.0 + (ry - 1.0) * s),
                    v * (1.0 + (rz - 1.0) * s), a.width >= 4 ? Lane(a, 3) : 1.0});
    }
    if (c == "radians.rotate") {
        const std::array<f64, 3> v = Xyz(arg(0));
        std::array<f64, 3> ax = Xyz(arg(1));
        const f64 ang = Lane(arg(2), 0);
        const f64 len = std::sqrt(ax[0] * ax[0] + ax[1] * ax[1] + ax[2] * ax[2]);
        for (f64& x : ax)
            x /= std::max(len, 1e-12);
        const f64 co = std::cos(ang), si = std::sin(ang);
        const f64 d = ax[0] * v[0] + ax[1] * v[1] + ax[2] * v[2];
        const std::array<f64, 3> cr{ax[1] * v[2] - ax[2] * v[1], ax[2] * v[0] - ax[0] * v[2],
                                    ax[0] * v[1] - ax[1] * v[0]};
        return Vec({v[0] * co + cr[0] * si + ax[0] * d * (1 - co),
                    v[1] * co + cr[1] * si + ax[1] * d * (1 - co),
                    v[2] * co + cr[2] * si + ax[2] * d * (1 - co)});
    }
    if (c == "rotate") {
        const std::array<f64, 3> v = Xyz(arg(0));
        const Value& q = arg(1);
        const std::array<f64, 3> qv{Lane(q, 0), Lane(q, 1), Lane(q, 2)};
        const f64 qw = Lane(q, 3);
        const std::array<f64, 3> t{2 * (qv[1] * v[2] - qv[2] * v[1]),
                                   2 * (qv[2] * v[0] - qv[0] * v[2]),
                                   2 * (qv[0] * v[1] - qv[1] * v[0])};
        return Vec({v[0] + qw * t[0] + (qv[1] * t[2] - qv[2] * t[1]),
                    v[1] + qw * t[1] + (qv[2] * t[0] - qv[0] * t[2]),
                    v[2] + qw * t[2] + (qv[0] * t[1] - qv[1] * t[0])});
    }
    if (c == "orientation_axisSide" || c == "orientation_axisForward" ||
        c == "orientation_axisUp") {
        // The quaternion's x, -y or z axis: the game's coordinate frame 1
        // (`pkSystem::Init`) makes forward its -y.
        const Value& q = arg(0);
        const f64 x = Lane(q, 0), y = Lane(q, 1), z = Lane(q, 2), w = Lane(q, 3);
        if (c == "orientation_axisSide")
            return Vec({1 - 2 * (y * y + z * z), 2 * (x * y + w * z), 2 * (x * z - w * y)});
        if (c == "orientation_axisForward")
            return Vec({-2 * (x * y - w * z), -(1 - 2 * (x * x + z * z)), -2 * (y * z + w * x)});
        return Vec({2 * (x * z + w * y), 2 * (y * z - w * x), 1 - 2 * (x * x + y * y)});
    }
    if (c == "orientation_mult") {
        const Value& a = arg(0);
        const Value& b = arg(1);
        const f64 ax = Lane(a, 0), ay = Lane(a, 1), az = Lane(a, 2), aw = Lane(a, 3);
        const f64 bx = Lane(b, 0), by = Lane(b, 1), bz = Lane(b, 2), bw = Lane(b, 3);
        return Vec({aw * bx + ax * bw + ay * bz - az * by, aw * by - ax * bz + ay * bw + az * bx,
                    aw * bz + ax * by - ay * bx + az * bw, aw * bw - ax * bx - ay * by - az * bz});
    }
    if (c.rfind("extractPayloadElement", 0) == 0) {
        // The element is named by the root payload's declaration at its index.
        const u32 index = n.args.empty() ? 0u : static_cast<u32>(Lane(arg(0), 0));
        const std::string name = index < layer_.rootPayload.size() ? layer_.rootPayload[index] : "";
        if (name == "Position" && scene.handedAt) {
            const std::array<f64, 3> w =
                ApplyFrame(scene.emitter, *scene.handedAt, kFilter, true, false);
            return Vec({w[0], w[1], w[2]});
        }
        if (name == "Orientation" && scene.handedTurns)
            return Vec({0.0, 0.0, 0.0, 1.0});
        if (c.rfind("extractPayloadElementI", 0) == 0 && scene.spawnIndex)
            return Scalar(*scene.spawnIndex, true);
        if (scene.payload && !name.empty())
            if (const std::optional<Value> v = scene.payload(name))
                return *v;
        return out;
    }
    // An element as its kick hands it: its first value, and its lerp (`Build`).
    if (c == "buildPayloadElement") {
        if (const std::size_t at = n.args.size() >= 6 ? 5 : 3; n.args.size() >= 3)
            Build(n.id, arg(0), arg(1), arg(2), n.args.size() > at ? Lane(arg(at), 0) : 1.0);
        return n.args.size() >= 2 ? arg(1) : out;
    }
    Note("call " + c);
    return out;
}

} // namespace whiteout::flakes::corn_dag
