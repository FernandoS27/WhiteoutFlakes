// Each `CORN` node of a host planned: its effect read and fitted at the
// node's own values, frame and speed (D§14.3, F2, F7).

#include "host_plan.h"

#include "../wc3_to_sc2_export.h"

#include <whiteout/models/wem/anim/pose.h>
#include <whiteout/models/wem/anim/track_read.h>

#include <cstring>
#include <span>

namespace whiteout::flakes::corn_fit {

namespace {

/// A node's turn is sampled this many times a clip, at each sample's middle.
constexpr int kTurnSamples = 8;
/// Quaternions that sum to less than this have no mean turn: the node stands
/// at rest.
constexpr f64 kNoTurn = 1e-9;
/// A node's path is sampled this often, a second of its clip, two samples at
/// the least.
constexpr f32 kPathSamplesPerSecond = 30.0f;
constexpr int kLeastPathSteps = 2;
/// The game writes a node's multiplier at this many keys a second
/// (`SetPopcornValues`); a clip's times are in milliseconds.
constexpr u32 kMultiplierKeysPerSecond = 60;
constexpr u32 kMsPerSecond = 1000;
/// A node that moves faster than this, Warcraft III units a second, in the
/// clips that play its effect lays its trails at its own speed.
constexpr f64 kMoves = 1.0;
/// A spawner born later than this after its root is a delay a clip that runs
/// the effect on would miss: a frame or two (B4) is none.
constexpr f64 kLate = 0.1;

/// The frame @p plan's node plays its effect in, as rows (`FitOptions::frame`):
/// its turn averaged over the clips that play it (`EffectOn`), after the +90°
/// about z the game spawns every effect with. A node no clip plays it in
/// stands at rest.
std::array<std::array<f64, 3>, 3> PlayedFrame(const HostPlan& host, const NodePlan& plan) {
    const wem::Document& staged = host.staged;
    const u32 node = plan.node;
    f64 sum[4] = {0.0, 0.0, 0.0, 0.0};
    Quaternion first{};
    bool any = false;
    for (u32 c = 0; c < staged.clips.size(); ++c) {
        const wem::Clip& clip = staged.clips[c];
        if (!EffectOn(host, plan, c))
            continue;
        const wem::ClipPose pose(staged, 0, c);
        if (pose.empty())
            continue;
        for (int k = 0; k < kTurnSamples; ++k) {
            const f32 time = clip.duration * (static_cast<f32>(k) + 0.5f) / kTurnSamples;
            const Quaternion turn = wem::FromMatrix(pose.frame(node, time)).rotation;
            if (!any)
                first = turn;
            any = true;
            const f64 sign =
                turn.x * first.x + turn.y * first.y + turn.z * first.z + turn.w * first.w < 0.0f
                    ? -1.0
                    : 1.0;
            sum[0] += sign * turn.x;
            sum[1] += sign * turn.y;
            sum[2] += sign * turn.z;
            sum[3] += sign * turn.w;
        }
    }
    const f64 length =
        std::sqrt(sum[0] * sum[0] + sum[1] * sum[1] + sum[2] * sum[2] + sum[3] * sum[3]);
    const Quaternion mean =
        length > kNoTurn
            ? Quaternion{static_cast<f32>(sum[0] / length), static_cast<f32>(sum[1] / length),
                         static_cast<f32>(sum[2] / length), static_cast<f32>(sum[3] / length)}
            : Quaternion{0.0f, 0.0f, 0.0f, 1.0f};
    // Rows of Rz(90°)·R, the spawn's turn first, a direction being d·frame.
    // `rotation` is the column-vector form: its transpose is R's rows.
    const Matrix44f rotation = Matrix44f::rotation(mean);
    std::array<std::array<f64, 3>, 3> rows{};
    for (std::size_t j = 0; j < 3; ++j) {
        rows[0][j] = rotation.data[j][1];
        rows[1][j] = -rotation.data[j][0];
        rows[2][j] = rotation.data[j][2];
    }
    return rows;
}

/// How fast @p plan's node moves in the clips that play its effect, in
/// Warcraft III units a second: its path's length over their time, sampled
/// at 30 Hz.
f64 PlayedSpeed(const HostPlan& host, const NodePlan& plan) {
    const wem::Document& staged = host.staged;
    const u32 node = plan.node;
    f64 path = 0.0, time = 0.0;
    for (u32 c = 0; c < staged.clips.size(); ++c) {
        const wem::Clip& clip = staged.clips[c];
        if (!EffectOn(host, plan, c) || !(clip.duration > 0.0f))
            continue;
        const wem::ClipPose pose(staged, 0, c);
        if (pose.empty())
            continue;
        const int steps = std::max(
            kLeastPathSteps, static_cast<int>(std::ceil(clip.duration * kPathSamplesPerSecond)));
        Vector3f last = wem::FromMatrix(pose.frame(node, 0.0f)).translation;
        for (int k = 1; k <= steps; ++k) {
            const Vector3f place =
                wem::FromMatrix(pose.frame(node, clip.duration * static_cast<f32>(k) / steps))
                    .translation;
            path += std::sqrt(static_cast<f64>((place.x - last.x) * (place.x - last.x) +
                                               (place.y - last.y) * (place.y - last.y) +
                                               (place.z - last.z) * (place.z - last.z)));
            last = place;
        }
        time += clip.duration;
    }
    // The staged document is in StarCraft II's units, a hundredth of Warcraft
    // III's.
    return time > 0.0 ? kWc3Units * path / time : 0.0;
}

/// A node's emission-rate multiplier (`KPPE`) over each clip of @p document,
/// as the game writes it (`SetPopcornValues`): in a clip that keys it, its
/// keys at 60 Hz, a step where the value changes; in one that does not, 1.
/// Empty when the node keys it nowhere: its static value stands.
std::vector<std::vector<std::pair<f32, f32>>> Multiplier(const wem::Document& document, u32 node) {
    std::vector<std::vector<std::pair<f32, f32>>> clips;
    const wem::AnimChannel* channel = nullptr;
    for (const wem::AnimChannel& candidate : document.models.front().animChannels.channels)
        if (candidate.target.kind == wem::TrackTarget::Kind::Node &&
            candidate.target.node == node &&
            candidate.target.channel == wem::Channel::EmitterProperty &&
            candidate.target.sub ==
                wem::EmitterPropertySub(static_cast<u32>(wem::Wc3CornProperty::EmissionRate)) &&
            candidate.valueType == decltype(candidate.valueType)::F32)
            channel = &candidate;
    if (channel == nullptr)
        return clips;
    const f32 one = 1.0f;
    const std::span<const u8> fallback(reinterpret_cast<const u8*>(&one), sizeof one);
    for (const wem::Clip& clip : document.clips) {
        const wem::SubTrack* track =
            clip.model == 0 ? wem::FindSubTrack(clip, channel->id) : nullptr;
        std::vector<std::pair<f32, f32>>& steps = clips.emplace_back();
        if (track == nullptr || track->times.empty() || !track->wellSized(channel->valueType)) {
            steps = {{0.0f, 1.0f}};
            continue;
        }
        std::vector<i32> times;
        const u32 end = wem::ClipMs(clip);
        for (u32 frame = 0; frame * kMsPerSecond / kMultiplierKeysPerSecond < end; ++frame)
            times.push_back(static_cast<i32>(frame * kMsPerSecond / kMultiplierKeysPerSecond));
        times.push_back(static_cast<i32>(end));
        const std::vector<u8> sampled =
            wem::SampleSubTrackBatch(clip, *track, channel->valueType, times, fallback);
        for (std::size_t i = 0; i < times.size() && (i + 1) * sizeof(f32) <= sampled.size(); ++i) {
            f32 value = 0.0f;
            std::memcpy(&value, sampled.data() + i * sizeof value, sizeof value);
            if (steps.empty() || steps.back().second != value)
                steps.emplace_back(static_cast<f32>(times[i]) / static_cast<f32>(kMsPerSecond),
                                   value);
        }
    }
    return clips;
}

// Each node's effect fitted, before the clips are settled: what it does
// once decides where its host's first lap plays (D§14.2).
void PlanNode(HostPlan& host, u32 index) {
    wem::Document& staged = host.staged;
    const auto& nodes = host.staged.models.front().nodes.nodes;
    const ReadFn& read = host.read;
    const FitOptions& base = host.base;
    std::vector<NodePlan>& plans = host.plans;
    auto& effects = host.effects;
    auto& fitted = host.fitted;
    auto& framedFits = host.framedFits;
    const wem::Node& node = nodes[index];
    const auto* corn = std::get_if<wem::Wc3CornEmitterPayload>(&node.payload);
    if (node.kind != wem::NodeKind::Wc3CornEmitter || corn == nullptr)
        return;
    NodePlan& plan = plans.emplace_back();
    plan.node = index;
    plan.fate.node = node.name;
    plan.fate.effect = corn->effect.path;
    plan.fired = node.native.value(kWc3Fired, 0);
    plan.firedClip = node.native.text(kWc3Fired);
    auto effect = effects.find(corn->effect.path);
    if (effect == effects.end()) {
        std::optional<corn_read::ReadResult> result;
        if (const std::optional<std::vector<u8>> bytes = ReadCornEffect(corn->effect.path, read))
            result = corn_read::ReadEffect(*bytes);
        effect = effects.emplace(corn->effect.path, std::move(result)).first;
    }
    if (!effect->second) {
        plan.fate.stop = "its effect '" + corn->effect.path + "' does not read";
        return;
    }
    if (!effect->second->model) {
        plan.fate.stop = "its effect does not read: " + effect->second->error;
        return;
    }
    for (const corn_read::Layer& source : effect->second->model->layers)
        plan.fate.drawn += source.Drawn() ? 1 : 0;
    // The node's own values, where `PushAttributes` sends them. A keyed
    // multiplier is fitted at its peak and keyed over it per clip: every
    // keyed change the corpus holds is a step between 0 and 1 (D§14.3).
    FitOptions options = base;
    f32 rate = corn->emissionRate;
    plan.rate = Multiplier(staged, index);
    if (!plan.rate.empty()) {
        f32 peak = 0.0f;
        for (const auto& steps : plan.rate)
            for (const auto& [time, value] : steps)
                peak = std::max(peak, value);
        for (auto& steps : plan.rate)
            for (auto& [time, value] : steps)
                value = peak > 0.0f ? value / peak : 0.0f;
        rate = peak > 0.0f ? peak : 1.0f;
        options.gated = true;
    }
    for (AttributeWrite& attribute : options.attributes) {
        if (attribute.first == "Game.LifespanMultiplier")
            attribute.second = {corn->lifespan, 0, 0, 0};
        else if (attribute.first == "Game.EmissionRateMultiplier")
            attribute.second = {rate, 0, 0, 0};
        else if (attribute.first == "Game.SpeedMultiplier")
            attribute.second = {corn->speed, 0, 0, 0};
        else if (attribute.first == "Game.ColorMultiplier")
            attribute.second = {corn->color.x, corn->color.y, corn->color.z, corn->alpha};
    }
    auto known = fitted.find({corn->effect.path, options.attributes, options.gated});
    if (known == fitted.end())
        known = fitted
                    .emplace(std::tuple{corn->effect.path, options.attributes, options.gated},
                             FitEffect(*effect->second->model, options))
                    .first;
    plan.fit = &known->second;
    plan.guide = renderer::corn_effects::CornGuide::Parse(corn->animVisibilityGuide);
    bool again = plan.fit->framed &&
                 (options.frame = PlayedFrame(host, plan)) != FitOptions{}.frame;
    // A host no missile data names stands: a node that moves in the clips
    // that play its effect lays its trails at that speed, the hands of a
    // tree as they sway. One that stands keeps the nominal, as a missile
    // the data misses flies (D§7.4).
    if (plan.fit->bySpeed && options.trail.named.empty())
        if (const f64 speed = PlayedSpeed(host, plan); speed > kMoves) {
            options.trail.nominal = options.trail.slowest = options.trail.fastest = speed;
            options.trail.played = again = true;
        }
    if (again) {
        const auto key = std::tuple{corn->effect.path, options.attributes,    options.gated,
                                    options.frame,     options.trail.nominal, options.trail.played};
        auto knownFramed = framedFits.find(key);
        if (knownFramed == framedFits.end())
            knownFramed = framedFits.emplace(key, FitEffect(*effect->second->model, options)).first;
        plan.fit = &knownFramed->second;
    }
    // A spawner born a frame or two after its root (B4) is no delay a
    // clip that runs it on would miss. What rides a head is born as its
    // records are, and a head that lives and dies is born once too.
    const auto once = [&](const Births& births) {
        plan.once = plan.once || (!births.squirts.empty() && !births.first) ||
                    births.delay - births.lead > kLate || births.lasts > 0.0;
    };
    for (const LayerFit& layer : plan.fit->layers) {
        std::for_each(layer.births.begin(), layer.births.end(), once);
        for (const LayerFit::Ride& ride : layer.riding) {
            std::for_each(ride.births.begin(), ride.births.end(), once);
            std::for_each(ride.strips.begin(), ride.strips.end(), once);
        }
        for (const LayerFit::Life& life : layer.lives)
            once(life.births);
    }
    for (const LayerFit& head : plan.fit->heads)
        for (const LayerFit::Life& life : head.lives)
            once(life.births);
}

} // namespace

void PlanNodes(HostPlan& host) {
    const auto& nodes = host.staged.models.front().nodes.nodes;
    for (u32 n = 0; n < nodes.size(); ++n)
        PlanNode(host, n);
}

} // namespace whiteout::flakes::corn_fit
