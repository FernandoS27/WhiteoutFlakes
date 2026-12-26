#include "sc2_corn_fields.h"

#include "sc2_corn_gains.h"

#include "renderer/sc2/sc2_force_field.h"

#include <whiteout/models/wem/anim/channel.h>
#include <whiteout/models/wem/anim/clip.h>
#include <whiteout/models/wem/anim/track_read.h>
#include <whiteout/models/wem/nodes/emitters.h>
#include <whiteout/models/wem/nodes/fields.h>

#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;
using Field = wem::ForceFieldProperty;
constexpr u32 kNone = 0xFFFFFFFFu;

/// A row this far from where it was has moved: less is the poses' rounding.
constexpr f32 kStill = 1e-3f;
constexpr const char* kDropped = "no lane is left for all that moves in the force fields; that holds at its average";

std::array<Vector3f, 4> RowsOf(const Matrix44f& m) {
    std::array<Vector3f, 4> rows;
    for (int r = 0; r < 4; ++r)
        rows[r] = {m.data[r][0], m.data[r][1], m.data[r][2]};
    return rows;
}

/// The mean of @p made over the sequences.
std::vector<f32> Average(const wem::Document& staged, u32 model, const Sc2CornMadeSource& made) {
    constexpr int kSamples = 16;
    std::vector<f32> sum(made.components, 0.0f);
    f32 weight = 0.0f;
    for (u32 c = 0; c < staged.clips.size(); ++c) {
        const wem::Clip& clip = staged.clips[c];
        if (clip.model != model || (made.timeline == kNone ? wem::IsGlobalLoop(clip) : c != made.timeline))
            continue;
        const f32 duration = std::max(clip.duration, 0.001f);
        for (int k = 0; k < kSamples; ++k) {
            const std::vector<f32> v = made.at(c, duration * (static_cast<f32>(k) + 0.5f) / kSamples);
            for (std::size_t i = 0; i < sum.size() && i < v.size(); ++i)
                sum[i] += v[i] * duration;
            weight += duration;
        }
    }
    for (f32& x : sum)
        x /= std::max(weight, 0.001f);
    return sum;
}

} // namespace

// --- Sc2NodeFrames ------------------------------------------------------------

Sc2NodeFrames::Sc2NodeFrames(const wem::Document& source, u32 model, u32 against, u32 node,
                             const std::vector<u32>& sourceOf, const Matrix44f& own)
    : source_(source), model_(model), against_(against), node_(node), sourceOf_(sourceOf), own_(own) {}

std::array<Vector3f, 4> Sc2NodeFrames::RowsAt(u32 stagedClip, f32 t) {
    const wem::ClipPose* pose = Pose(stagedClip);
    if (pose == nullptr || pose->empty())
        return RowsOf(own_);
    const Matrix44f frame = own_ * pose->frame(node_, t);
    return RowsOf(against_ == kNone ? frame : frame * Matrix44f::inverse(pose->frame(against_, t)));
}

void Sc2NodeFrames::Times(u32 stagedClip, std::vector<f32>& times) {
    const wem::ClipPose* pose = Pose(stagedClip);
    if (pose == nullptr)
        return;
    times.insert(times.end(), pose->keyTimes().begin(), pose->keyTimes().end());
    const f32 duration = source_.clips[sourceOf_[stagedClip]].duration;
    for (f32 t = 0.0f; t < duration; t += 1.0f / 30.0f)
        times.push_back(t);
}

Sc2NodeFrames::Motion Sc2NodeFrames::Over(const wem::Document& staged) {
    Motion out;
    std::optional<std::array<Vector3f, 4>> first;
    for (u32 c = 0; c < staged.clips.size(); ++c) {
        if (staged.clips[c].model != model_ || wem::IsGlobalLoop(staged.clips[c]) || sourceOf_[c] == kNone)
            continue;
        std::vector<f32> times;
        Times(c, times);
        times.push_back(0.0f);
        for (const f32 t : times) {
            const std::array<Vector3f, 4> rows = RowsAt(c, t);
            if (!first)
                first = rows;
            for (int r = 0; r < 4; ++r)
                out.moves[r] = out.moves[r] || (rows[r] - (*first)[r]).length() > kStill;
        }
    }
    if (first)
        out.rows = *first;
    return out;
}

const wem::ClipPose* Sc2NodeFrames::Pose(u32 stagedClip) {
    if (stagedClip >= sourceOf_.size() || sourceOf_[stagedClip] == kNone)
        return nullptr;
    auto [it, fresh] = poses_.try_emplace(stagedClip);
    if (fresh)
        it->second = std::make_unique<wem::ClipPose>(source_, model_, sourceOf_[stagedClip]);
    return it->second.get();
}

// --- Sc2FieldPlanner ----------------------------------------------------------

std::vector<Sc2CornField> Sc2FieldPlanner::Plan(u32 forces, u32 fallback, u32 rider, const Vector3f& origin,
                                                std::vector<Sc2CornMadeSource>& made) {
    using renderer::sc2::ForceKind;
    using renderer::sc2::ForceVolume;
    std::vector<Sc2CornField> out;
    const wem::Model& model = source_.models[model_];
    if (fallback == 0)
        return out;
    // The model's own by the emitter's first channels, then whatever the scene
    // holds within its reach, which here is the model again
    // (`CollectForceFields`).
    std::vector<u32> nodes;
    for (const bool local : {true, false}) {
        for (u32 n = 0; n < model.nodes.size(); ++n) {
            const auto* f = std::get_if<wem::ForceFieldPayload>(&model.nodes.nodes[n].payload);
            if (f == nullptr || model.nodes.nodes[n].removed || (fallback & f->channels) == 0)
                continue;
            const bool own = f->scope == 0 && (forces & f->channels) != 0;
            if (own == local && (local || forces >= 0x10000u))
                nodes.push_back(n);
        }
    }
    if (nodes.size() > renderer::sc2::kMaxCollectedFields)
        nodes.resize(renderer::sc2::kMaxCollectedFields);

    for (const u32 n : nodes) {
        const auto& f = std::get<wem::ForceFieldPayload>(model.nodes.nodes[n].payload);
        if (!f.affectsParticles)
            continue;
        Sc2CornField field;
        field.kind = static_cast<u32>(f.kind);
        field.volume = static_cast<u32>(f.volume);
        field.falloff = f.falloff;
        field.heightGradient = f.heightGradient;
        field.unbounded = f.unbounded;
        field.slot = slots_++;

        // Its frame. An axis nothing reads stays out of the lanes.
        frames_.push_back(std::make_unique<Sc2NodeFrames>(source_, model_, rider, n, sourceOf_, f.transform));
        Sc2NodeFrames* frames = frames_.back().get();
        const Sc2NodeFrames::Motion motion = frames->Over(staged_);
        const bool ball = field.volume == static_cast<u32>(ForceVolume::Sphere);
        const bool box = field.volume == static_cast<u32>(ForceVolume::Box);
        const bool axis = !ball || field.heightGradient || field.kind == static_cast<u32>(ForceKind::Directional) ||
                          field.kind == static_cast<u32>(ForceKind::Vortex);
        const std::array<bool, 4> read{box, box, axis, true};
        for (u32 r = 0; r < 4; ++r) {
            Sc2CornMadeSource value;
            value.property = Sc2CornFieldValue(field, r == 3 ? kSc2FieldOrigin : kSc2FieldAxisX + r);
            value.components = 3;
            const Vector3f off = r == 3 ? origin : Vector3f{0, 0, 0};
            const Vector3f rest = motion.rows[r] + off;
            value.rest = {rest.x, rest.y, rest.z};
            if (read[r] && motion.moves[r]) {
                value.at = [frames, r, off](u32 clip, f32 t) {
                    const Vector3f row = frames->RowsAt(clip, t)[r] + off;
                    return std::vector<f32>{row.x, row.y, row.z};
                };
                value.times = [frames](u32 clip, std::vector<f32>& times) { frames->Times(clip, times); };
                value.held = Average(staged_, model_, value);
                value.dropped = kDropped;
            } else {
                value.at = [rest](u32, f32) { return std::vector<f32>{rest.x, rest.y, rest.z}; };
                value.times = [](u32, std::vector<f32>&) {};
            }
            made.push_back(std::move(value));
        }

        // Its strength and size.
        const std::array<std::pair<Field, f32>, 4> sizes{{{Field::Strength, f.strength},
                                                          {Field::Width, f.width},
                                                          {Field::Height, f.height},
                                                          {Field::Length, f.length}}};
        for (u32 k = 0; k < sizes.size(); ++k) {
            Sc2CornMadeSource value;
            value.property = Sc2CornFieldValue(field, kSc2FieldStrength + k);
            const f32 rest = sizes[k].second;
            value.rest = {rest};
            value.at = [rest](u32, f32) { return std::vector<f32>{rest}; };
            value.times = [](u32, std::vector<f32>&) {};
            const u32 sub = wem::EmitterPropertySub(static_cast<u32>(sizes[k].first));
            for (const wem::AnimChannel& channel : model.animChannels.channels) {
                if (channel.target.kind != wem::TrackTarget::Kind::Node || channel.target.node != n ||
                    channel.target.channel != wem::Channel::EmitterProperty || channel.target.sub != sub)
                    continue;
                bool sequences = false;
                for (u32 c = 0; c < sourceOf_.size(); ++c) {
                    if (sourceOf_[c] == kNone || staged_.clips[c].model != model_ ||
                        wem::FindSubTrack(source_.clips[sourceOf_[c]], channel.id) == nullptr)
                        continue;
                    if (!wem::IsGlobalLoop(staged_.clips[c]))
                        sequences = true;
                    else if (value.timeline == kNone)
                        value.timeline = c;
                }
                if (sequences)
                    value.timeline = kNone;
                const wem::AnimChannel* track = &channel;
                value.at = [this, track, rest](u32 clip, f32 t) {
                    if (clip >= sourceOf_.size() || sourceOf_[clip] == kNone ||
                        wem::FindSubTrack(source_.clips[sourceOf_[clip]], track->id) == nullptr)
                        return std::vector<f32>{rest};
                    return std::vector<f32>{Sc2ChannelAt(source_.clips[sourceOf_[clip]], *track, t)[0]};
                };
                value.times = [this, track](u32 clip, std::vector<f32>& times) {
                    if (clip < sourceOf_.size() && sourceOf_[clip] != kNone)
                        Sc2ChannelTimes(source_.clips[sourceOf_[clip]], *track, times);
                };
                value.held = Average(staged_, model_, value);
                value.dropped = kDropped;
                break;
            }
            made.push_back(std::move(value));
        }
        out.push_back(field);
    }
    return out;
}

} // namespace whiteout::flakes
