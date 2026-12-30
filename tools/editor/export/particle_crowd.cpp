#include "particle_crowd.h"

#include "multitex_layers.h"

#include "renderer/particle/base/particle_motion.h"
#include "renderer/particle/base/particle_shape.h"
#include "renderer/particle/base/rnd_seed.h"

#include <whiteout/models/m2/structures/base.h>
#include <whiteout/models/wem/anim/track_read.h>
#include <whiteout/models/wem/model.h>
#include <whiteout/models/wem/rigging/followers.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;
namespace particle = renderer::particle;
using PF = ::whiteout::m2::ParticleFlag;
using Property = wem::M2ParticleProperty;
using wem::geom::AttrType;

constexpr u32 kSteps = ParticleCrowd::kSteps;
constexpr u32 kPaths = 24;      ///< Particles followed.
constexpr u32 kOtherPaths = 8;  ///< Of those, an emitter's that others are seen among.
constexpr u32 kSubsteps = 4;    ///< Moves a step of the life.
constexpr u32 kMostTimes = 600; ///< Read of one animation.

/// The plane of a screen.
struct View {
    Vector3f across;
    Vector3f up;
};

/// The six ways through an icosahedron's corners: seen from all around alike.
const std::array<View, 6>& Views() {
    static const std::array<View, 6> views = [] {
        constexpr f32 kGolden = 1.618034f;
        const std::array<Vector3f, 6> ways{{{0, 1, kGolden},
                                            {0, -1, kGolden},
                                            {1, kGolden, 0},
                                            {-1, kGolden, 0},
                                            {kGolden, 0, 1},
                                            {kGolden, 0, -1}}};
        std::array<View, 6> out{};
        for (usize i = 0; i < ways.size(); ++i) {
            const Vector3f across = cross(ways[i], ways[(i + 1) % ways.size()]).normalized();
            out[i] = {across, cross(ways[i], across).normalized()};
        }
        return out;
    }();
    return views;
}

/// The emitter's scalar tracks over the animations, on steps of @ref step.
class Tracks {
public:
    Tracks(const wem::Document& document, u32 model, u32 node)
        : document_(document), model_(model), node_(node) {}

    /// @p property over @p clip at @p timesMs, or @p rest where nothing keys it.
    std::vector<f32> Read(const wem::Clip* clip, wem::Channel property, u32 sub,
                          const std::vector<i32>& timesMs, f32 rest) const {
        std::vector<f32> out(timesMs.size(), rest);
        const wem::AnimChannel* channel = Find(property, sub);
        if (channel == nullptr)
            return out;
        const auto read = [&](const wem::Clip& from, const std::vector<i32>& at) {
            const wem::SubTrack* track = wem::FindSubTrack(from, channel->id);
            if (track == nullptr || track->keyCount() == 0 || !track->wellSized(channel->valueType))
                return false;
            const auto* bytes = reinterpret_cast<const u8*>(&rest);
            const std::vector<u8> values = wem::SampleSubTrackBatch(
                from, *track, channel->valueType, at, std::span<const u8>(bytes, sizeof(f32)));
            if (values.size() == out.size() * sizeof(f32))
                std::memcpy(out.data(), values.data(), values.size());
            return true;
        };
        if (clip != nullptr && read(*clip, timesMs))
            return out;
        for (const wem::Clip& loop : document_.clips) {
            if (loop.model != model_ || !wem::IsGlobalLoop(loop))
                continue;
            const i32 length = std::max(static_cast<i32>(wem::ClipMs(loop)), 1);
            std::vector<i32> at = timesMs;
            for (i32& ms : at)
                ms %= length;
            if (read(loop, at))
                break;
        }
        return out;
    }

private:
    const wem::AnimChannel* Find(wem::Channel property, u32 sub) const {
        for (const wem::AnimChannel& channel : document_.models[model_].animChannels.channels)
            if (channel.target.kind == wem::TrackTarget::Kind::Node &&
                channel.target.node == node_ && channel.target.channel == property &&
                channel.target.sub == sub && channel.valueType == AttrType::F32)
                return &channel;
        return nullptr;
    }

    const wem::Document& document_;
    u32 model_;
    u32 node_;
};

/// An emitter as its particles are born under it.
struct Births {
    particle::SpawnParams spawn;
    f32 life = 0.0f;
    /// How many are born a second, a step of the life apart from one that is.
    std::array<f32, kSteps> rate{};
    std::vector<f32> rates; ///< At the same times of the animations for every emitter.
};

Births BirthsOf(const wem::Document& document, u32 model, u32 node,
                const wem::M2ParticleEmitterPayload& e) {
    const Tracks tracks(document, model, node);
    const auto sub = [](Property p) { return wem::EmitterPropertySub(static_cast<u32>(p)); };
    const std::pair<Property, f32> asked[] = {
        {Property::Speed, e.speed},
        {Property::SpeedVariation, e.speedVariation},
        {Property::VerticalRange, e.verticalRange},
        {Property::HorizontalRange, e.horizontalRange},
        {Property::Width, e.width},
        {Property::Length, e.length},
        {Property::ZSource, e.zSource},
        {Property::Lifespan, e.lifespan},
    };
    std::array<f64, std::size(asked)> sum{};
    f64 born = 0.0;

    std::vector<const wem::Clip*> clips;
    for (const wem::Clip& clip : document.clips)
        if (clip.model == model && !wem::IsGlobalLoop(clip) && clip.duration > 0.0f)
            clips.push_back(&clip);
    if (clips.empty())
        clips.push_back(nullptr);

    const auto eachClip = [&](f32 step, auto&& fn) {
        for (const wem::Clip* clip : clips) {
            const f32 length = clip != nullptr ? clip->duration : 10.0f;
            const u32 count = std::clamp(static_cast<u32>(length / step), 1u, kMostTimes);
            std::vector<i32> times(count);
            for (u32 i = 0; i < count; ++i)
                times[i] = static_cast<i32>(std::lround((i + 0.5f) * step * 1000.0f));
            std::vector<f32> rate = tracks.Read(clip, wem::Channel::EmitterProperty,
                                                sub(Property::EmissionRate), times, e.emissionRate);
            const std::vector<f32> on = tracks.Read(clip, wem::Channel::Visibility, 0, times, 1.0f);
            for (u32 i = 0; i < count; ++i)
                rate[i] = on[i] > 0.0f ? std::max(rate[i], 0.0f) : 0.0f;
            fn(clip, times, rate);
        }
    };

    Births out;
    // Each value as the mean particle is born under it.
    eachClip(1.0f / 30.0f, [&](const wem::Clip* clip, const std::vector<i32>& times,
                               const std::vector<f32>& rate) {
        for (usize p = 0; p < std::size(asked); ++p) {
            const std::vector<f32> values = tracks.Read(
                clip, wem::Channel::EmitterProperty, sub(asked[p].first), times, asked[p].second);
            for (usize i = 0; i < rate.size(); ++i)
                sum[p] += static_cast<f64>(rate[i]) * values[i];
        }
        for (const f32 r : rate)
            born += r;
        out.rates.insert(out.rates.end(), rate.begin(), rate.end());
    });
    if (!(born > 0.0))
        return out;
    const auto mean = [&](usize p) { return static_cast<f32>(sum[p] / born); };
    out.spawn.speed = {mean(0), mean(1)};
    out.spawn.latitude = mean(2);
    out.spawn.horizontalRange = mean(3);
    out.spawn.width = mean(4);
    out.spawn.height = mean(5);
    out.spawn.zSource = mean(6);
    out.life = std::max(mean(7), 0.0f);
    if (!(out.life > 0.0f))
        return out;

    const f32 step = out.life / kSteps;
    if ((e.flags & static_cast<u32>(PF::Squirt)) != 0) {
        out.rate[0] = e.emissionRate / step; // All of them at once.
        return out;
    }
    // Particles born together keep together: what lies on one of age `a` at age
    // `b` was born when the rate was that of `a - b` away.
    std::array<f64, kSteps> pairs{};
    f64 all = 0.0;
    eachClip(step, [&](const wem::Clip*, const std::vector<i32>&, const std::vector<f32>& rate) {
        for (usize i = 0; i < rate.size(); ++i) {
            all += rate[i];
            for (usize lag = 0; lag < kSteps; ++lag)
                pairs[lag] += static_cast<f64>(rate[i]) * rate[(i + lag) % rate.size()];
        }
    });
    for (usize lag = 0; lag < kSteps && all > 0.0; ++lag)
        out.rate[lag] = static_cast<f32>(pairs[lag] / all);
    return out;
}

std::unique_ptr<particle::IParticleShape> ShapeOf(const wem::M2ParticleEmitterPayload& e) {
    switch (e.emitterType) {
    case 2:
        return std::make_unique<particle::WowSphereShape>(
            (e.flags & static_cast<u32>(PF::HemisphereUpDirection)) != 0);
    case 3:
        return std::make_unique<particle::WowSplineShape>(e.splinePoints);
    default:
        return std::make_unique<particle::WowPlaneShape>();
    }
}

/// One particle at one step of its life.
struct Seen {
    Vector3f at{0, 0, 0};
    f32 size = 0.0f; ///< The variance of its light around that, an axis.
};
using Path = std::array<Seen, kSteps>;

std::vector<Path> PathsOf(const wem::M2ParticleEmitterPayload& e, const Births& births,
                          f32 spread) {
    std::vector<std::vector<f32>> scales;
    for (const Vector2f& s : e.scales)
        scales.push_back({s.x, s.y});
    const layers::LifetimeTrack scale(e.scaleTimes, scales);
    const f32 twinkle = (e.twinkleScale.x + e.twinkleScale.y) * 0.5f;
    const bool tails = (e.flags & static_cast<u32>(PF::TailStyle)) != 0 &&
                       (e.flags & static_cast<u32>(PF::HeadStyle)) == 0;
    const std::unique_ptr<particle::IParticleShape> shape = ShapeOf(e);
    const bool implodes =
        e.emitterType == 2 && (e.flags & static_cast<u32>(PF::ImplosionFilter)) != 0;
    const f32 dt = births.life / (kSteps * kSubsteps);
    const particle::ParticleForces forces =
        particle::CalculateForcesWow({e.gravity, e.wind, e.drag}, dt);

    std::vector<Path> out(kPaths);
    particle::RndSeed seed(particle::MixSeed(1u));
    for (Path& path : out) {
        particle::SpawnSample born;
        shape->Sample(born, births.spawn, seed);
        particle::Particle2 p{};
        p.position = born.localPos;
        p.velocity = born.localVel;
        bool alive = true;
        for (u32 i = 0; i < kSteps * kSubsteps && alive; ++i) {
            if (i % kSubsteps == kSubsteps / 2) {
                const u32 step = i / kSubsteps;
                const f32 t = (static_cast<f32>(step) + 0.5f) / kSteps;
                const f32 wide = std::abs(scale.at(t, 0) * twinkle);
                f32 high = std::abs(scale.at(t, 1) * twinkle);
                Vector3f at = p.position;
                if (tails) {
                    const f32 reach = p.velocity.length() * e.tailLength * 0.5f;
                    at = at - p.velocity * (e.tailLength * 0.5f);
                    high = std::max(high, reach);
                }
                path[step] = {at, spread * spread * wide * high};
            }
            alive = particle::MoveParticleWow(p, forces, dt, implodes, {0, 0, 0});
        }
    }
    return out;
}

/// How much of its peak @p other shows at @p point of @p view.
f32 ShownAt(const Seen& other, const Vector3f& point, const View& view) {
    if (!(other.size > 0.0f))
        return 0.0f;
    const Vector3f apart = other.at - point;
    const f32 x = apart.dot(view.across);
    const f32 y = apart.dot(view.up);
    return std::exp(-0.5f * (x * x + y * y) / other.size);
}

/// An emitter as it is seen: where its particles are and what each shows.
struct Emitter {
    Births births;
    std::vector<Path> paths;
    std::array<Vector3f, kSteps> shows{}; ///< At a particle's peak.
    Vector3f middle{0, 0, 0};
    f32 reach = 0.0f; ///< From there to where the last of its light is.
};

/// Under it a particle's light is as good as gone, in deviations.
constexpr f32 kEdge = 3.0f;

Emitter EmitterOf(const wem::Document& document, u32 model, const CrowdEmitter& of,
                  const Matrix44f& rest) {
    const auto& e = std::get<wem::M2ParticleEmitterPayload>(
        document.models[model].nodes.nodes[of.node].payload);
    Emitter out;
    out.births = BirthsOf(document, model, of.node, e);
    if (!(out.births.life > 0.0f) || !(out.births.rate[0] > 0.0f))
        return out;
    out.paths = PathsOf(e, out.births, of.picture.spread);

    std::vector<std::vector<f32>> colours, alphas;
    for (const Vector3f& c : e.colors)
        colours.push_back({c.x, c.y, c.z});
    for (const f32 a : e.alphas)
        alphas.push_back({a});
    const layers::LifetimeTrack colour(e.colorTimes, colours);
    const layers::LifetimeTrack alpha(e.alphaTimes, alphas);
    for (u32 b = 0; b < kSteps; ++b) {
        const f32 t = ParticleCrowd::Life(b);
        out.shows[b] = Vector3f{colour.at(t, 0, 1.0f) * of.picture.peak.x,
                                colour.at(t, 1, 1.0f) * of.picture.peak.y,
                                colour.at(t, 2, 1.0f) * of.picture.peak.z} *
                       (of.fades ? alpha.at(t, 0, 1.0f) : 1.0f);
    }

    f32 seen = 0.0f;
    for (Path& path : out.paths)
        for (Seen& one : path)
            if (one.size > 0.0f) {
                one.at = transform_point(one.at, rest);
                out.middle = out.middle + one.at;
                seen += 1.0f;
            }
    out.middle = out.middle * (1.0f / std::max(seen, 1.0f));
    for (const Path& path : out.paths)
        for (const Seen& one : path)
            if (one.size > 0.0f)
                out.reach = std::max(out.reach,
                                     (one.at - out.middle).length() + kEdge * std::sqrt(one.size));
    return out;
}

/// How many of @p other's particles are born a second while @p one's are.
f32 RateBeside(const Births& one, const Births& other) {
    f64 both = 0.0;
    f64 all = 0.0;
    for (usize i = 0; i < one.rates.size() && i < other.rates.size(); ++i) {
        both += static_cast<f64>(one.rates[i]) * other.rates[i];
        all += one.rates[i];
    }
    return all > 0.0 ? static_cast<f32>(both / all) : 0.0f;
}

/// How many of a particle there are, where e^-(their mean) is @p none: piles are
/// as uneven as chance makes them.
u32 Drawn(f32 none, particle::RndSeed& seed) {
    u32 count = 0;
    for (f32 left = particle::CRandom::real_(seed); left > none;
         left *= particle::CRandom::real_(seed))
        ++count;
    return count;
}

} // namespace

std::vector<ParticleCrowd> CrowdsOf(const wem::Document& document, u32 model,
                                    std::span<const CrowdEmitter> emitters) {
    const std::vector<Matrix44f> rest = wem::RestFrames(document.models[model].nodes);
    std::vector<Emitter> seen;
    for (const CrowdEmitter& of : emitters)
        seen.push_back(EmitterOf(document, model, of, rest[of.node]));

    std::vector<ParticleCrowd> out(emitters.size());
    std::array<std::vector<f32>, 3> places; // A channel's.
    for (usize n = 0; n < seen.size(); ++n) {
        const Emitter& mine = seen[n];
        if (mine.paths.empty())
            continue;
        const std::array<f32, kSteps>& rate = mine.births.rate;
        const f32 step = mine.births.life / kSteps;
        std::vector<f32> beside;
        for (const Emitter& other : seen)
            beside.push_back(other.paths.empty() || &other == &mine
                                 ? 0.0f
                                 : RateBeside(mine.births, other.births) * other.births.life /
                                       (kSteps * kOtherPaths));
        for (u32 a = 0; a < kSteps; ++a) {
            // The same chances at every step: a steady pile's is a steady light.
            particle::RndSeed seed(particle::MixSeed(2u));
            f32 all = 0.0f;
            for (u32 b = 0; b < kSteps; ++b)
                all += rate[a > b ? a - b : b - a] * step;
            // One of those is the particle itself.
            const f32 others = std::max(all - 1.0f, 0.0f) / std::max(all, 1.0f);

            for (std::vector<f32>& channel : places)
                channel.clear();
            for (const View& view : Views())
                for (u32 i = 0; i < kPaths; ++i) {
                    const Seen& one = mine.paths[i][a];
                    if (!(one.size > 0.0f))
                        continue;
                    const f32 off = std::sqrt(one.size);
                    for (const auto& [x, y] :
                         {std::pair{off, off}, {off, -off}, {-off, off}, {-off, -off}}) {
                        const Vector3f point = one.at + view.across * x + view.up * y;
                        Vector3f shown{0, 0, 0};
                        const auto add = [&](const Emitter& from, u32 paths, u32 but,
                                             auto&& count) {
                            for (u32 b = 0; b < kSteps; ++b) {
                                const f32 none = std::exp(-count(b));
                                f32 lies = 0.0f;
                                for (u32 j = 0; j < paths; ++j)
                                    if (const u32 drawn = Drawn(none, seed); drawn > 0 && j != but)
                                        lies += static_cast<f32>(drawn) *
                                                ShownAt(from.paths[j][b], point, view);
                                shown = shown + from.shows[b] * lies;
                            }
                        };
                        add(mine, kPaths, i, [&](u32 b) {
                            return rate[a > b ? a - b : b - a] * step * others / (kPaths - 1);
                        });
                        for (usize o = 0; o < seen.size(); ++o) {
                            const Vector3f apart = seen[o].middle - point;
                            if (beside[o] > 0.0f && std::hypot(apart.dot(view.across),
                                                               apart.dot(view.up)) < seen[o].reach)
                                add(seen[o], kOtherPaths, kPaths, [&](u32) { return beside[o]; });
                        }
                        places[0].push_back(shown.x);
                        places[1].push_back(shown.y);
                        places[2].push_back(shown.z);
                    }
                }
            if (places[0].empty())
                continue;
            for (std::vector<f32>& channel : places)
                std::sort(channel.begin(), channel.end());
            for (u32 k = 0; k < ParticleCrowd::kPlaces; ++k) {
                const usize at = (2 * k + 1) * places[0].size() / (2 * ParticleCrowd::kPlaces);
                out[n].others[a][k] = {places[0][at], places[1][at], places[2][at]};
            }
        }
    }
    return out;
}

} // namespace whiteout::flakes
