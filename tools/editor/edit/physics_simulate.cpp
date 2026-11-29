#include "edit/physics_simulate.h"

#include "edit/anim_channels.h"
#include "edit/anim_clip_read.h"
#include "edit/anim_curve_keys.h"
#include "edit/anim_sample.h"
#include "edit/physics_edits.h"
#include "edit/physics_forces.h"
#include "edit/physics_tune.h"
#include "export/pose_stage_physics.h"

#include <whiteout/models/wem/anim/track_read.h>
#include <whiteout/models/wem/nodes/fields.h>
#include <whiteout/models/wem/physics/crossing.h>
#include <whiteout/models/wem/physics/soft_run.h>
#include <whiteout/models/wem/physics/soft_step.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace whiteout::flakes::edit {

ClipSwitches SampleSwitches(const wem::Document& document, u32 model, u32 clip, u32 stepMs) {
    ClipSwitches out;
    out.clip = clip;
    out.stepMs = std::max<u32>(stepMs, 1);
    if (model >= document.models.size() || clip >= document.clips.size() || document.clips[clip].model != model)
        return out;
    const wem::Model& owner = document.models[model];
    const wem::SwitchReader reader(document, model, clip, wem::SwitchScope::Simulate);
    const u32 duration = wem::ClipMs(document.clips[clip]);
    out.steps = duration / out.stepMs + 1;
    out.bodies = static_cast<u32>(owner.physics.bodies.size());
    out.rigs = static_cast<u32>(owner.physics.rigs.size());
    out.states.reserve(static_cast<std::size_t>(out.steps) * out.bodies);
    out.dropped.reserve(static_cast<std::size_t>(out.steps) * out.rigs);
    std::vector<wem::BodySwitch> previous, now;
    for (u32 k = 0; k < out.steps; ++k) {
        const f32 t = static_cast<f32>(std::min(k * out.stepMs, duration)) / 1000.0f;
        reader.read(t, previous, now);
        out.states.insert(out.states.end(), now.begin(), now.end());
        for (u32 r = 0; r < out.rigs; ++r)
            out.dropped.push_back(reader.dropped(r, t) ? 1 : 0);
        previous = now;
    }
    for (u32 r = 0; r < out.rigs; ++r)
        out.rigKeyed.push_back(reader.keysRig(r) ? 1 : 0);
    for (u32 b = 0; b < out.bodies; ++b)
        out.bodyKeyed.push_back(reader.keysBody(b) ? 1 : 0);
    return out;
}

namespace {

/// Runs of @p on over the samples, as spans in milliseconds: each ends where
/// the next sample would start.
template <class On, class Span>
std::vector<SwitchSpan> Runs(u32 steps, u32 stepMs, On on, Span describe) {
    std::vector<SwitchSpan> out;
    for (u32 k = 0; k < steps;) {
        if (!on(k)) {
            ++k;
            continue;
        }
        const u32 first = k;
        while (k < steps && on(k))
            ++k;
        SwitchSpan span;
        span.startMs = first * stepMs;
        span.endMs = k * stepMs;
        span.blendFromMs = span.endMs;
        describe(first, k, span);
        out.push_back(span);
    }
    return out;
}

} // namespace

std::vector<SwitchSpan> BodySpans(const ClipSwitches& switches, u32 body) {
    if (body >= switches.bodies)
        return {};
    const auto at = [&](u32 k) -> const wem::BodySwitch& {
        return switches.states[static_cast<std::size_t>(k) * switches.bodies + body];
    };
    return Runs(
        switches.steps, switches.stepMs, [&](u32 k) { return at(k).active; },
        [&](u32 first, u32 last, SwitchSpan& span) {
            span.why = at(first).why;
            span.derived = span.why != wem::SwitchWhy::Keyed && span.why != wem::SwitchWhy::Dropped;
            for (u32 k = first; k < last; ++k)
                if (at(k).returning()) {
                    span.blendFromMs = k * switches.stepMs;
                    break;
                }
        });
}

std::vector<SwitchSpan> ExemptSpans(const ClipSwitches& switches, u32 body) {
    if (body >= switches.bodies)
        return {};
    return Runs(
        switches.steps, switches.stepMs,
        [&](u32 k) {
            return switches.states[static_cast<std::size_t>(k) * switches.bodies + body].why == wem::SwitchWhy::Exempt;
        },
        [](u32, u32, SwitchSpan& span) {
            span.why = wem::SwitchWhy::Exempt;
            span.derived = true;
        });
}

std::vector<SwitchSpan> RigSpans(const ClipSwitches& switches, u32 rig) {
    if (rig >= switches.rigs)
        return {};
    return Runs(
        switches.steps, switches.stepMs,
        [&](u32 k) { return switches.dropped[static_cast<std::size_t>(k) * switches.rigs + rig] != 0; },
        [&](u32, u32, SwitchSpan& span) {
            span.derived = switches.rigKeyed[rig] == 0;
            span.why = span.derived ? wem::SwitchWhy::Death : wem::SwitchWhy::Dropped;
        });
}

std::vector<SwitchSpan> FieldSpans(const wem::Document& document, u32 model, u32 clip, u32 node,
                                   std::vector<std::pair<f32, f32>>* curve) {
    if (model >= document.models.size() || clip >= document.clips.size())
        return {};
    const wem::Model& owner = document.models[model];
    if (node >= owner.nodes.size())
        return {};
    const auto* field = std::get_if<wem::ForceFieldPayload>(&owner.nodes.nodes[node].payload);
    if (field == nullptr)
        return {};
    const wem::Clip& played = document.clips[clip];
    const wem::SubTrack* track = nullptr;
    for (const wem::AnimChannel& channel : owner.animChannels.channels)
        if (channel.target.kind == wem::TrackTarget::Kind::Node && channel.target.node == node &&
            channel.target.channel == wem::Channel::EmitterProperty &&
            channel.target.sub == static_cast<u32>(wem::ForceFieldProperty::Strength))
            if (const wem::SubTrack* found = wem::FindSubTrack(played, channel.id); found && !found->times.empty())
                track = found;
    constexpr u32 kStepMs = 16;
    const u32 duration = wem::ClipMs(played);
    const u32 steps = duration / kStepMs + 1;
    std::vector<f32> strength(steps, field->strength);
    if (track != nullptr)
        for (u32 k = 0; k < steps; ++k) {
            const f32 fallback = field->strength;
            const std::vector<u8> value = wem::SampleSubTrack(
                played, *track, wem::geom::AttrType::F32, wem::ClipWindow(played, std::min(k * kStepMs, duration), -1),
                std::span<const u8>(reinterpret_cast<const u8*>(&fallback), sizeof fallback));
            if (value.size() == sizeof(f32))
                std::memcpy(&strength[k], value.data(), sizeof(f32));
        }
    if (curve != nullptr) {
        f32 peak = 0.0f;
        for (const f32 s : strength)
            peak = std::max(peak, std::abs(s));
        curve->clear();
        for (u32 k = 0; k < steps; ++k)
            curve->emplace_back(static_cast<f32>(std::min(k * kStepMs, duration)),
                                peak > 0.0f ? std::abs(strength[k]) / peak : 0.0f);
    }
    return Runs(
        steps, kStepMs, [&](u32 k) { return strength[k] != 0.0f; },
        [&](u32, u32, SwitchSpan& span) {
            span.derived = track == nullptr;
            span.why = track != nullptr ? wem::SwitchWhy::Keyed : wem::SwitchWhy::Rest;
        });
}

const char* SwitchLabelKey(wem::SwitchWhy why, bool rig) {
    if (rig)
        return why == wem::SwitchWhy::Death ? "physics.start.on_death" : "physics.sim.span.ragdoll_now";
    switch (why) {
    case wem::SwitchWhy::Dropped:
        return "physics.sim.span.dropped";
    case wem::SwitchWhy::Death:
        return "physics.start.on_death";
    case wem::SwitchWhy::Carried:
        return "physics.sim.span.carried";
    case wem::SwitchWhy::Inherited:
        return "physics.sim.span.inherited";
    case wem::SwitchWhy::Exempt:
        return "physics.sim.span.exempt";
    case wem::SwitchWhy::Simulate:
        return "physics.sim.span.simulate";
    default:
        return "physics.state.dynamic";
    }
}

const char* SwitchWhyKey(const wem::BodySwitch& state) {
    using W = wem::SwitchWhy;
    if (state.active) {
        switch (state.why) {
        case W::Keyed:
            return "physics.sim.why.keyed";
        case W::Dropped:
            return "physics.sim.why.dropped";
        case W::Death:
            return "physics.sim.why.death";
        case W::Carried:
            return "physics.sim.why.carried";
        case W::Inherited:
            return "physics.sim.why.inherited";
        case W::Simulate:
            return "physics.sim.why.simulate";
        default:
            return "physics.sim.why.rest";
        }
    }
    switch (state.why) {
    case W::Still:
        return "physics.sim.why.still";
    case W::Keyed:
        return "physics.sim.why.keyed_follows";
    case W::Inherited:
        return "physics.sim.why.inherited_follows";
    case W::Exempt:
        return "physics.sim.why.exempt";
    default:
        return "physics.sim.why.follows";
    }
}

const char* RigWhyKey(bool keyed) {
    return keyed ? "physics.sim.why.rig_keyed" : "physics.sim.why.rig_death";
}

std::vector<SimulateRow> SimulateRows(const wem::Document& document, u32 model, u32 clip,
                                      const PhysicsViewOptions& view) {
    std::vector<SimulateRow> out;
    if (model >= document.models.size())
        return out;
    const wem::Model& owner = document.models[model];
    const wem::PhysicsSet& physics = owner.physics;
    const auto hidden = [&](u32 id) { return std::find(view.hidden.begin(), view.hidden.end(), id) != view.hidden.end(); };
    const auto holds = [&](const wem::PhysicsRig& rig, u32 id) {
        return std::find(rig.bodies.begin(), rig.bodies.end(), id) != rig.bodies.end();
    };
    if (!physics.rigs.empty())
        out.push_back(SimulateRow{SimulateRow::Kind::RigHeader, 0, wem::kInvalidIndex});
    for (u32 r = 0; r < physics.rigs.size(); ++r) {
        const wem::PhysicsRig& rig = physics.rigs[r];
        out.push_back(SimulateRow{SimulateRow::Kind::Rig, rig.id, r});
        if (std::find(view.sim.folded.begin(), view.sim.folded.end(), rig.id) != view.sim.folded.end())
            continue;
        for (u32 b = 0; b < physics.bodies.size(); ++b)
            if (holds(rig, physics.bodies[b].id) && !hidden(physics.bodies[b].id))
                out.push_back(SimulateRow{SimulateRow::Kind::Member, physics.bodies[b].id, b});
    }
    bool looseHeader = false;
    for (u32 b = 0; b < physics.bodies.size(); ++b) {
        const u32 id = physics.bodies[b].id;
        if (hidden(id) || std::any_of(physics.rigs.begin(), physics.rigs.end(),
                                      [&](const wem::PhysicsRig& rig) { return holds(rig, id); }))
            continue;
        if (!looseHeader)
            out.push_back(SimulateRow{SimulateRow::Kind::LooseHeader, 0, wem::kInvalidIndex});
        looseHeader = true;
        out.push_back(SimulateRow{SimulateRow::Kind::Loose, id, b});
    }
    // The cloths' *Active* (cloth design §9.4).
    if (!physics.cloths.empty())
        out.push_back(SimulateRow{SimulateRow::Kind::ClothHeader, 0, wem::kInvalidIndex});
    for (u32 c = 0; c < physics.cloths.size(); ++c)
        out.push_back(SimulateRow{SimulateRow::Kind::Cloth, physics.cloths[c].id, c});
    // The soft bodies: where their effects act (soft body design §15).
    if (!physics.soft.empty())
        out.push_back(SimulateRow{SimulateRow::Kind::SoftHeader, 0, wem::kInvalidIndex});
    for (u32 s = 0; s < physics.soft.size(); ++s)
        out.push_back(SimulateRow{SimulateRow::Kind::Soft, physics.soft[s].id, s});
    std::vector<u32> fields;
    for (u32 n = 0; n < owner.nodes.size(); ++n)
        if (!owner.nodes.nodes[n].removed && owner.nodes.nodes[n].kind == wem::NodeKind::ForceField)
            fields.push_back(n);
    if (!fields.empty()) {
        out.push_back(SimulateRow{SimulateRow::Kind::ForcesHeader, 0, wem::kInvalidIndex});
        if (!view.sim.forcesFolded)
            for (const u32 n : fields)
                out.push_back(SimulateRow{SimulateRow::Kind::Field, 0, n});
    }
    out.push_back(SimulateRow{SimulateRow::Kind::WorldHeader, 0, wem::kInvalidIndex});
    if (!view.sim.worldFolded && clip < document.clips.size() && document.clips[clip].physics.has_value())
        for (u32 w = 0; w < document.clips[clip].physics->world.size(); ++w)
            out.push_back(SimulateRow{SimulateRow::Kind::World, 0, w});
    return out;
}

std::vector<SoftRowSpan> SoftRowSpans(const wem::Document& document, u32 model, u32 clip, u32 body) {
    std::vector<SoftRowSpan> out;
    if (model >= document.models.size() || clip >= document.clips.size() || document.clips[clip].model != model)
        return out;
    const wem::SoftBody* record = document.models[model].physics.softBody(body);
    if (record == nullptr)
        return out;
    const u32 length = ClipMs(document.clips[clip]);
    const auto ms = [&](f32 seconds) {
        return std::min(static_cast<u32>(std::lround(std::max(seconds, 0.0f) * 1000.0f)), length);
    };
    for (const wem::SoftEffect& effect : record->effects) {
        if (!effect.enabled)
            continue;
        const std::vector<wem::SoftSpan> spans = wem::SoftSpansOf(document, model, clip, body, effect.id);
        for (const wem::SoftSpan& span : spans) {
            SoftRowSpan row;
            row.effect = effect.id;
            row.startMs = ms(span.start);
            row.endMs = std::max(ms(span.end), row.startMs);
            row.easeInMs = std::min(ms(span.easeIn), row.endMs - row.startMs);
            row.easeOutMs = std::min(ms(span.easeOut), row.endMs - row.startMs - row.easeInMs);
            out.push_back(row);
        }
        if (spans.empty() && effect.everywhere) {
            SoftRowSpan row;
            row.effect = effect.id;
            row.endMs = length;
            row.everywhere = true;
            out.push_back(row);
        }
    }
    return out;
}

// ---- Span edits ----------------------------------------------------------------

namespace {

wem::Channel SwitchChannel(const SwitchRow& row) {
    return row.kind == SwitchRow::Kind::Rig     ? wem::Channel::PhysicsRagdoll
           : row.kind == SwitchRow::Kind::Cloth ? wem::Channel::ClothActive
                                                : wem::Channel::PhysicsDynamic;
}

/// An F32 track's keys, in whole milliseconds.
std::vector<std::pair<u32, f32>> KeysOf(const wem::SubTrack* track) {
    std::vector<std::pair<u32, f32>> out;
    if (track == nullptr)
        return out;
    for (std::size_t k = 0; k < track->times.size() && (k + 1) * sizeof(f32) <= track->values.size(); ++k) {
        f32 value = 0.0f;
        std::memcpy(&value, track->values.data() + k * sizeof(f32), sizeof value);
        out.emplace_back(static_cast<u32>(std::lround(std::max(track->times[k], 0.0f) * 1000.0f)), value);
    }
    return out;
}

const wem::SubTrack* TrackOf(const wem::Document& document, u32 model, u32 clip, u32 record, wem::Channel channel) {
    const u32 id = wem::FindPhysicsChannel(document.models[model], record, channel);
    const wem::SubTrack* track = id != wem::kInvalidIndex ? wem::FindSubTrack(document.clips[clip], id) : nullptr;
    return track != nullptr && !track->times.empty() ? track : nullptr;
}

} // namespace

void SetTrack(wem::Clip& clip, u32 channel, wem::Interpolation interp, const std::vector<std::pair<u32, f32>>& keys) {
    wem::SubTrack* track = nullptr;
    for (wem::SubTrackContainer& container : clip.containers)
        for (wem::SubTrack& each : container.subTracks)
            if (each.channel == channel)
                track = &each;
    if (track == nullptr) {
        if (clip.containers.empty())
            clip.containers.emplace_back();
        clip.containers.front().subTracks.emplace_back();
        track = &clip.containers.front().subTracks.back();
        track->channel = channel;
    }
    track->interp = interp;
    track->times.clear();
    track->values.clear();
    track->tcb.clear();
    for (const auto& [ms, value] : keys) {
        track->times.push_back(static_cast<f32>(ms) / 1000.0f);
        const u8* bytes = reinterpret_cast<const u8*>(&value);
        track->values.insert(track->values.end(), bytes, bytes + sizeof value);
    }
}

void DropTrack(wem::Clip& clip, u32 channel) {
    for (wem::SubTrackContainer& container : clip.containers)
        std::erase_if(container.subTracks, [&](const wem::SubTrack& track) { return track.channel == channel; });
}

namespace {

/// Sorted, inside [0, @p endMs], none empty, and those that touch merged.
std::vector<KeyedSpan> Tidy(std::vector<KeyedSpan> spans, u32 endMs) {
    for (KeyedSpan& span : spans) {
        span.endMs = std::min(span.endMs, endMs);
        span.blendFromMs = std::clamp(span.blendFromMs, span.startMs, std::max(span.endMs, span.startMs));
    }
    std::erase_if(spans, [](const KeyedSpan& span) { return span.startMs >= span.endMs; });
    std::sort(spans.begin(), spans.end(), [](const KeyedSpan& a, const KeyedSpan& b) { return a.startMs < b.startMs; });
    std::vector<KeyedSpan> out;
    for (const KeyedSpan& span : spans) {
        if (!out.empty() && span.startMs <= out.back().endMs) {
            // The later end hands back as it did.
            if (span.endMs >= out.back().endMs) {
                out.back().endMs = span.endMs;
                out.back().blendFromMs = std::max(span.blendFromMs, out.back().startMs);
            }
            continue;
        }
        out.push_back(span);
    }
    return out;
}

} // namespace

bool Keyable(const wem::Model& model, const SwitchRow& row) {
    if (row.kind == SwitchRow::Kind::Cloth)
        return model.physics.cloth(row.record) != nullptr;
    if (row.kind == SwitchRow::Kind::Rig)
        return std::any_of(model.physics.rigs.begin(), model.physics.rigs.end(),
                           [&](const wem::PhysicsRig& rig) { return rig.id == row.record; });
    // The switch rule reads no key of a Static or an Inherit body, whatever
    // the rest of its State says.
    const wem::PhysicsBody* body = model.physics.body(row.record);
    return body != nullptr && body->motion != wem::BodyMotion::Static && !body->inheritDynamic;
}

std::vector<KeyedSpan> KeyedSpans(const wem::Document& document, u32 model, u32 clip, const SwitchRow& row,
                                  bool* keyed) {
    if (keyed != nullptr)
        *keyed = false;
    if (model >= document.models.size() || clip >= document.clips.size())
        return {};
    const wem::Model& owner = document.models[model];
    const u32 end = wem::ClipMs(document.clips[clip]);
    const std::vector<std::pair<u32, f32>> keys = KeysOf(TrackOf(document, model, clip, row.record, SwitchChannel(row)));
    if (keys.empty()) {
        bool on = false;
        if (row.kind == SwitchRow::Kind::Rig) {
            // The rule's default: an *On death* drop, or one carried in.
            for (u32 r = 0; r < owner.physics.rigs.size(); ++r)
                if (owner.physics.rigs[r].id == row.record)
                    on = wem::SwitchReader(document, model, clip, wem::SwitchScope::Simulate).dropped(r, 0.0f);
        } else {
            wem::TrackTarget target;
            target.kind = wem::TrackTarget::Kind::Physics;
            target.sub = row.record;
            target.channel = SwitchChannel(row);
            on = wem::PhysicsSwitchRest(owner, target, wem::GameOf(document.defaultProfile)) >= 0.5f;
        }
        return on ? std::vector<KeyedSpan>{KeyedSpan{0, end, end}} : std::vector<KeyedSpan>{};
    }
    if (keyed != nullptr)
        *keyed = true;
    // Stepped: each key holds to the next; the first holds back to 0.
    std::vector<KeyedSpan> spans;
    for (std::size_t k = 0; k < keys.size(); ++k) {
        const u32 from = k == 0 ? 0 : keys[k].first;
        const u32 to = k + 1 < keys.size() ? keys[k + 1].first : end;
        if (keys[k].second >= 0.5f && from < to)
            spans.push_back(KeyedSpan{from, to, to});
    }
    spans = Tidy(std::move(spans), end);
    // A hand-back: 1 at its handle and 0 at the span's end.
    const std::vector<std::pair<u32, f32>> blend =
        KeysOf(TrackOf(document, model, clip, row.record, wem::Channel::PhysicsBlend));
    for (KeyedSpan& span : spans)
        for (std::size_t k = 1; k < blend.size(); ++k)
            if (blend[k].first == span.endMs && blend[k].second < 0.5f && blend[k - 1].second >= 0.5f &&
                blend[k - 1].first >= span.startMs && blend[k - 1].first < span.endMs)
                span.blendFromMs = blend[k - 1].first;
    return spans;
}

void WriteSpans(wem::Document& document, u32 model, u32 clip, const SwitchRow& row, std::vector<KeyedSpan> spans) {
    if (model >= document.models.size() || clip >= document.clips.size())
        return;
    wem::Model& owner = document.models[model];
    wem::Clip& played = document.clips[clip];
    const u32 end = wem::ClipMs(played);
    spans = Tidy(std::move(spans), end);
    // A cloth's faces go back to their skin at once: there is nothing to blend.
    if (row.kind == SwitchRow::Kind::Cloth)
        for (KeyedSpan& span : spans)
            span.blendFromMs = span.endMs;
    std::vector<std::pair<u32, f32>> keys;
    if (spans.empty() || spans.front().startMs > 0)
        keys.emplace_back(0, 0.0f);
    std::vector<std::pair<u32, f32>> blend;
    // A step of the run, as the bake takes it.
    const f64 rate = played.physics ? played.physics->stepRate : wem::ClipPhysics{}.stepRate;
    const u32 step = static_cast<u32>(std::lround(1000.0 / std::max(rate, 1.0)));
    for (usize i = 0; i < spans.size(); ++i) {
        const KeyedSpan& span = spans[i];
        keys.emplace_back(span.startMs, 1.0f);
        if (span.endMs < end)
            keys.emplace_back(span.endMs, 0.0f);
        if (span.blendFromMs < span.endMs) {
            blend.emplace_back(span.blendFromMs, 1.0f);
            blend.emplace_back(span.endMs, 0.0f);
            // Back to 1 a step on, or where the next span starts if that is
            // sooner, which its own hand-back may start at too.
            const u32 back = i + 1 < spans.size() ? std::min(span.endMs + step, spans[i + 1].startMs) : span.endMs + step;
            if (back <= end)
                blend.emplace_back(back, 1.0f);
        }
    }
    blend.erase(std::unique(blend.begin(), blend.end(), [](const auto& a, const auto& b) { return a.first == b.first; }),
                blend.end());
    SetTrack(played, wem::PhysicsSwitchChannel(owner, row.record, SwitchChannel(row)), wem::Interpolation::Step, keys);
    if (!blend.empty())
        SetTrack(played, wem::PhysicsSwitchChannel(owner, row.record, wem::Channel::PhysicsBlend),
                 wem::Interpolation::Linear, blend);
    else if (const u32 id = wem::FindPhysicsChannel(owner, row.record, wem::Channel::PhysicsBlend);
             id != wem::kInvalidIndex)
        DropTrack(played, id);
}

void ClearSpans(wem::Document& document, u32 model, u32 clip, const SwitchRow& row) {
    if (model >= document.models.size() || clip >= document.clips.size())
        return;
    const wem::Model& owner = document.models[model];
    for (const wem::Channel channel : {SwitchChannel(row), wem::Channel::PhysicsBlend})
        if (const u32 id = wem::FindPhysicsChannel(owner, row.record, channel); id != wem::kInvalidIndex)
            DropTrack(document.clips[clip], id);
}

std::vector<KeyedSpan> OnFrom(std::vector<KeyedSpan> spans, u32 ms, u32 endMs) {
    spans.push_back(KeyedSpan{ms, endMs, endMs});
    return Tidy(std::move(spans), endMs);
}

std::vector<KeyedSpan> OffFrom(std::vector<KeyedSpan> spans, u32 ms, u32 blendMs) {
    std::vector<KeyedSpan> out;
    for (KeyedSpan span : spans) {
        if (span.startMs >= ms)
            continue;
        if (span.endMs > ms) {
            span.endMs = ms;
            span.blendFromMs = ms > span.startMs + blendMs ? ms - blendMs : span.startMs;
        }
        out.push_back(span);
    }
    return out;
}

AnimEdit SpanEdit(wem::Document& document, u32 model, std::vector<u32> clips, const std::function<void()>& write,
                  bool detach) {
    const AnimCapture capture = CaptureClips(document, model, std::move(clips));
    for (const u32 clip : capture.clips) {
        if (detach)
            Detach(document, model, clip);
        // The first edit in Simulate sets the clip up: settings a bake alone
        // gave it are its own from here.
        wem::SetUpClip(document.clips[clip]);
    }
    write();
    return DiffClips(document, model, capture);
}

// ---- Baking ----------------------------------------------------------------------

std::vector<u32> SetUpClips(const wem::Document& document, u32 model) {
    std::vector<u32> out;
    for (u32 c = 0; c < document.clips.size(); ++c)
        if (document.clips[c].model == model && document.clips[c].physics && !wem::IsGlobalLoop(document.clips[c]))
            out.push_back(c);
    return out;
}

AnimEdit SetClipPhysics(wem::Document& document, u32 model, u32 clip, const wem::ClipPhysics& settings) {
    if (clip >= document.clips.size())
        return {};
    return SpanEdit(
        document, model, {clip},
        [&] {
            std::optional<wem::ClipPhysics>& physics = document.clips[clip].physics;
            std::optional<wem::PhysicsBake> baked = std::move(physics->baked);
            physics = settings;
            physics->baked = std::move(baked);
        },
        false);
}

AnimEdit ApplyClipPhysics(wem::Document& document, u32 model, u32 from, std::span<const u32> to) {
    if (from >= document.clips.size() || !document.clips[from].physics)
        return {};
    const wem::ClipPhysics settings = *document.clips[from].physics;
    std::vector<u32> clips;
    for (const u32 c : to)
        if (c != from && c < document.clips.size() && document.clips[c].model == model)
            clips.push_back(c);
    return SpanEdit(
        document, model, clips,
        [&] {
            for (const u32 c : clips) {
                wem::ClipPhysics& physics = *document.clips[c].physics;
                physics.preheat = settings.preheat;
                physics.match = settings.match;
                physics.where = settings.where;
                physics.window = settings.window;
                physics.ease = settings.ease;
                physics.curve = settings.curve;
                physics.tolerance = settings.tolerance;
                physics.meshMeasure = settings.meshMeasure;
                physics.keyRate = settings.keyRate;
                physics.stepRate = settings.stepRate;
                physics.floor = settings.floor;
            }
        },
        false);
}

AnimEdit UnbakeEdit(wem::Document& document, u32 model, u32 clip) {
    if (clip >= document.clips.size() || !document.clips[clip].physics || !document.clips[clip].physics->baked)
        return {};
    // Not a `SpanEdit`, which sets the clip up: a clip its bake alone gave
    // settings goes back to having none.
    const AnimCapture capture = CaptureClips(document, model, {clip});
    wem::UnbakeClip(document, clip, false);
    return DiffClips(document, model, capture);
}

BakeWorker::~BakeWorker() {
    Stop();
}

void BakeWorker::Stop() {
    if (job_)
        job_->cancel = true;
    if (thread_.joinable())
        thread_.join();
    job_.reset();
}

void BakeWorker::Cancel() {
    Stop();
}

void BakeWorker::Start(const wem::Document& document, u32 model, std::vector<u32> clips, u64 session,
                       std::shared_ptr<const wem::BakeRun> reuse) {
    Stop();
    auto job = std::make_shared<Job>();
    job->document = document;
    job->model = model;
    job->session = session;
    job->clips = wem::BakeOrder(document, std::move(clips));
    for (const u32 clip : job->clips)
        job->inputs.push_back(wem::BakeInputs(document, clip));
    job->reuse = std::move(reuse);
    job_ = job;
    thread_ = std::thread([job] {
        StagePhysics host;
        const wem::BakeHooks hooks = host.BakeHooks();
        // A soft body's modes are found once for the clips it is baked in.
        wem::SoftModesCache softModes;
        for (const u32 clip : job->clips) {
            if (job->cancel)
                break;
            // The recording on screen when it is still of this clip as it stands.
            wem::BakeRun fresh;
            const wem::BakeRun* run = job->reuse.get();
            if (run == nullptr || run->clip != clip || !run->complete ||
                run->inputs != wem::BakeInputs(job->document, clip)) {
                fresh = wem::SimulateClip(job->document, clip, hooks, &job->cancel, &job->progress);
                run = &fresh;
            }
            if (!run->complete) {
                job->error = run->error;
                break;
            }
            job->reports.push_back(wem::BakeClip(job->document, *run, nullptr, &softModes));
            if (!job->reports.back().ok) {
                job->error = job->reports.back().error;
                break;
            }
            ++job->finished;
        }
        job->done = true;
    });
}

f32 BakeWorker::Progress() const {
    if (!job_ || job_->clips.empty())
        return 1.0f;
    const u32 steps = job_->progress.steps;
    const f32 inRun = steps > 0 ? std::min(static_cast<f32>(job_->progress.step) / static_cast<f32>(steps), 1.0f) : 0.0f;
    return std::min((static_cast<f32>(job_->finished) + inRun) / static_cast<f32>(job_->clips.size()), 1.0f);
}

BakeWorker::Outcome BakeWorker::Poll(wem::Document& document) {
    Outcome out;
    if (!job_ || !job_->done)
        return out;
    if (thread_.joinable())
        thread_.join();
    std::shared_ptr<Job> job = std::move(job_);
    out.done = true;
    out.session = job->session;
    out.reports = std::move(job->reports);
    if (job->cancel) {
        out.refused = "physics.bake.refused.cancelled";
        return out;
    }
    if (!job->error.empty() || job->finished != job->clips.size()) {
        out.refused = "physics.bake.refused.failed";
        out.error = job->error;
        return out;
    }
    // Nothing it read may have changed since it started.
    const u32 model = job->model;
    if (model >= document.models.size())
        return out;
    for (std::size_t i = 0; i < job->clips.size(); ++i)
        if (job->clips[i] >= document.clips.size() || wem::BakeInputs(document, job->clips[i]) != job->inputs[i]) {
            out.refused = "physics.bake.refused.changed";
            return out;
        }
    const AnimCapture capture = CaptureClips(document, model, job->clips);
    for (const u32 clip : job->clips)
        document.clips[clip] = job->document.clips[clip];
    // The channels the bake declared, appended: the journal undoes a table
    // that only grew.
    wem::AnimChannelTable& table = document.models[model].animChannels;
    for (const wem::AnimChannel& channel : job->document.models[model].animChannels.channels)
        if (table.find(channel.id) == nullptr)
            table.add(channel);
    out.edit = DiffClips(document, model, capture);
    return out;
}

namespace {

constexpr u32 kFrameMs = 17; ///< A frame at 60, the ramp a step takes.

u32 StrengthChannel(const wem::Model& model, u32 node) {
    for (const wem::AnimChannel& channel : model.animChannels.channels)
        if (channel.target.kind == wem::TrackTarget::Kind::Node && channel.target.node == node &&
            channel.target.channel == wem::Channel::EmitterProperty &&
            channel.target.sub == wem::EmitterPropertySub(static_cast<u32>(wem::ForceFieldProperty::Strength)))
            return channel.id;
    return wem::kInvalidIndex;
}

std::vector<FieldSpan> TidyFields(std::vector<FieldSpan> spans, u32 endMs) {
    for (FieldSpan& span : spans)
        span.endMs = std::min(span.endMs, endMs);
    std::erase_if(spans, [](const FieldSpan& span) { return span.startMs >= span.endMs; });
    std::sort(spans.begin(), spans.end(), [](const FieldSpan& a, const FieldSpan& b) { return a.startMs < b.startMs; });
    std::vector<FieldSpan> out;
    for (const FieldSpan& span : spans) {
        if (!out.empty() && span.startMs <= out.back().endMs) {
            if (span.endMs >= out.back().endMs) {
                out.back().endMs = span.endMs;
                out.back().rampOutMs = span.rampOutMs;
            }
            continue;
        }
        out.push_back(span);
    }
    // A ramp stays inside its span.
    for (FieldSpan& span : out) {
        const u32 length = span.endMs - span.startMs;
        span.rampInMs = std::min(span.rampInMs, length);
        span.rampOutMs = std::min(span.rampOutMs, length - span.rampInMs);
    }
    return out;
}

} // namespace

std::vector<FieldSpan> KeyedFieldSpans(const wem::Document& document, u32 model, u32 clip, u32 node, bool* keyed) {
    if (keyed != nullptr)
        *keyed = false;
    if (model >= document.models.size() || clip >= document.clips.size() ||
        node >= document.models[model].nodes.size())
        return {};
    const wem::Model& owner = document.models[model];
    const auto* field = std::get_if<wem::ForceFieldPayload>(&owner.nodes.nodes[node].payload);
    if (field == nullptr)
        return {};
    const u32 end = wem::ClipMs(document.clips[clip]);
    const u32 channel = StrengthChannel(owner, node);
    const wem::SubTrack* track = channel != wem::kInvalidIndex ? wem::FindSubTrack(document.clips[clip], channel) : nullptr;
    const std::vector<std::pair<u32, f32>> keys = KeysOf(track);
    if (keys.empty())
        return field->strength != 0.0f ? std::vector<FieldSpan>{FieldSpan{0, end, 0, 0}} : std::vector<FieldSpan>{};
    if (keyed != nullptr)
        *keyed = true;
    // Linear: a span rises from the last 0 before it, and falls to the next 0.
    std::vector<FieldSpan> spans;
    std::size_t k = 0;
    while (k < keys.size()) {
        if (keys[k].second == 0.0f) {
            ++k;
            continue;
        }
        FieldSpan span;
        span.startMs = k == 0 ? 0 : keys[k - 1].first;
        span.rampInMs = k == 0 ? 0 : keys[k].first - span.startMs;
        while (k < keys.size() && keys[k].second != 0.0f)
            ++k;
        span.endMs = k < keys.size() ? keys[k].first : end;
        span.rampOutMs = k < keys.size() ? keys[k].first - keys[k - 1].first : 0;
        spans.push_back(span);
    }
    return TidyFields(std::move(spans), end);
}

u32 FractureStartClip(const wem::Document& document, u32 model, u32 rig) {
    if (model >= document.models.size() || rig >= document.models[model].physics.rigs.size())
        return wem::kInvalidIndex;
    const wem::Model& owner = document.models[model];
    const wem::PhysicsRig& made = owner.physics.rigs[rig];
    if (!made.fracture)
        return wem::kInvalidIndex;
    SwitchRow row;
    row.kind = SwitchRow::Kind::Rig;
    row.record = made.id;
    const u32 field = made.fracture->field;
    for (u32 c = 0; c < document.clips.size(); ++c) {
        if (document.clips[c].model != model)
            continue;
        bool keyed = false;
        KeyedSpans(document, model, c, row, &keyed);
        if (!keyed && field < owner.nodes.size())
            KeyedFieldSpans(document, model, c, field, &keyed);
        // A staggered release keys the pieces, not the rig.
        row.kind = SwitchRow::Kind::Body;
        for (std::size_t b = 0; b < made.bodies.size() && !keyed; ++b) {
            row.record = made.bodies[b];
            KeyedSpans(document, model, c, row, &keyed);
        }
        row.kind = SwitchRow::Kind::Rig;
        row.record = made.id;
        if (keyed)
            return c;
    }
    return wem::kInvalidIndex;
}

f32 FieldPeak(const wem::Document& document, u32 model, u32 clip, u32 node) {
    if (model >= document.models.size() || clip >= document.clips.size() ||
        node >= document.models[model].nodes.size())
        return 0.0f;
    const wem::Model& owner = document.models[model];
    const auto* field = std::get_if<wem::ForceFieldPayload>(&owner.nodes.nodes[node].payload);
    if (field == nullptr)
        return 0.0f;
    f32 strength = field->strength;
    const u32 channel = StrengthChannel(owner, node);
    if (strength == 0.0f && channel != wem::kInvalidIndex)
        for (const auto& [ms, value] : KeysOf(wem::FindSubTrack(document.clips[clip], channel)))
            if (std::abs(value) > std::abs(strength))
                strength = value;
    return strength;
}

void WriteFieldSpans(wem::Document& document, u32 model, u32 clip, u32 node, std::vector<FieldSpan> spans) {
    if (model >= document.models.size() || clip >= document.clips.size() ||
        node >= document.models[model].nodes.size())
        return;
    wem::Model& owner = document.models[model];
    const auto* field = std::get_if<wem::ForceFieldPayload>(&owner.nodes.nodes[node].payload);
    if (field == nullptr)
        return;
    wem::Clip& played = document.clips[clip];
    const u32 end = wem::ClipMs(played);
    spans = TidyFields(std::move(spans), end);
    u32 channel = StrengthChannel(owner, node);
    f32 strength = FieldPeak(document, model, clip, node);
    if (strength == 0.0f)
        strength = 1.0f;
    if (channel == wem::kInvalidIndex) {
        wem::AnimChannel made;
        made.id = owner.animChannels.nextFreeId();
        made.target.kind = wem::TrackTarget::Kind::Node;
        made.target.node = node;
        made.target.channel = wem::Channel::EmitterProperty;
        made.target.sub = wem::EmitterPropertySub(static_cast<u32>(wem::ForceFieldProperty::Strength));
        made.valueType = wem::geom::AttrType::F32;
        channel = owner.animChannels.add(made);
    }
    std::vector<std::pair<u32, f32>> keys;
    if (spans.empty() || spans.front().startMs > 0)
        keys.emplace_back(0, 0.0f);
    for (const FieldSpan& span : spans) {
        // A ramp at the clip's own ends is kept, as anywhere else.
        if (span.startMs > 0 || span.rampInMs > 0) {
            if (keys.empty() || keys.back().first != span.startMs)
                keys.emplace_back(span.startMs, 0.0f);
            keys.emplace_back(span.startMs + std::max(span.rampInMs, 1u), strength);
        } else {
            keys.emplace_back(0, strength);
        }
        if (span.endMs < end || span.rampOutMs > 0) {
            if (keys.back().first < span.endMs - std::min(std::max(span.rampOutMs, 1u), span.endMs))
                keys.emplace_back(span.endMs - std::max(span.rampOutMs, 1u), strength);
            keys.emplace_back(span.endMs, 0.0f);
        }
    }
    SetTrack(played, channel, wem::Interpolation::Linear, keys);
}

void ClearFieldSpans(wem::Document& document, u32 model, u32 clip, u32 node) {
    if (model >= document.models.size() || clip >= document.clips.size())
        return;
    if (const u32 channel = StrengthChannel(document.models[model], node); channel != wem::kInvalidIndex)
        DropTrack(document.clips[clip], channel);
}

std::vector<FieldSpan> FieldOnFrom(std::vector<FieldSpan> spans, u32 ms, u32 endMs) {
    const u32 from = ms > kFrameMs ? ms - kFrameMs : 0;
    spans.push_back(FieldSpan{from, endMs, ms - from, 0});
    return TidyFields(std::move(spans), endMs);
}

std::vector<FieldSpan> FieldOffFrom(std::vector<FieldSpan> spans, u32 ms) {
    std::vector<FieldSpan> out;
    for (FieldSpan span : spans) {
        if (span.startMs >= ms)
            continue;
        if (span.endMs > ms) {
            span.endMs = ms;
            span.rampOutMs = std::min<u32>(kFrameMs, ms - span.startMs);
        }
        out.push_back(span);
    }
    return out;
}

std::vector<FieldSpan> FieldPulse(std::vector<FieldSpan> spans, u32 ms, u32 endMs) {
    const u32 length = static_cast<u32>(std::lround(::whiteout::flakes::kBlastSeconds * 1000.0f));
    spans.push_back(FieldSpan{ms, std::min(ms + length, endMs), 1, 1});
    return TidyFields(std::move(spans), endMs);
}

u32 AddWorldForce(wem::Document& document, u32 clip, wem::BakeWorldForce::Kind kind, u32 ms) {
    if (clip >= document.clips.size())
        return wem::kInvalidIndex;
    wem::Clip& played = document.clips[clip];
    wem::SetUpClip(played);
    wem::BakeWorldForce force;
    force.kind = kind;
    force.start = static_cast<f32>(ms) / 1000.0f;
    if (kind == wem::BakeWorldForce::Kind::Wind) {
        force.end = std::min(force.start + 1.0f, played.duration);
        force.rampIn = force.rampOut = std::min(0.1f, (force.end - force.start) * 0.5f);
        force.channels = 1u << 16;
    } else {
        force.channels = 1u << 17;
    }
    played.physics->world.push_back(force);
    return static_cast<u32>(played.physics->world.size() - 1);
}

std::vector<u32> DeathClips(const wem::Document& document, u32 model) {
    std::vector<u32> out;
    for (u32 c = 0; c < document.clips.size(); ++c)
        if (document.clips[c].model == model &&
            (wem::IsDeathClipName(document.clips[c].name) || wem::IsCorpseClipName(document.clips[c].name)))
            out.push_back(c);
    return out;
}

AnimEdit SwitchPicks(wem::Document& document, u32 model, u32 clip, const PhysicsSelection& picks, u32 ms,
                     SwitchVerb verb, u8 which) {
    if (model >= document.models.size() || clip >= document.clips.size() || document.clips[clip].model != model)
        return {};
    const wem::Model& owner = document.models[model];
    std::vector<SwitchRow> rows;
    for (const PhysicsPick& pick : picks.items) {
        const SwitchRow row{pick.kind == PhysicsPick::Kind::Rig     ? SwitchRow::Kind::Rig
                            : pick.kind == PhysicsPick::Kind::Cloth ? SwitchRow::Kind::Cloth
                                                                    : SwitchRow::Kind::Body,
                            pick.id};
        // A cloth's *Active* switches as a body's state does.
        const bool wanted = pick.kind == PhysicsPick::Kind::Rig ? (which & kSwitchRigs) != 0
                            : pick.kind == PhysicsPick::Kind::Body || pick.kind == PhysicsPick::Kind::Cloth
                                ? (which & kSwitchBodies) != 0
                                : false;
        if (wanted && Keyable(owner, row))
            rows.push_back(row);
    }
    if (rows.empty())
        return {};
    const u32 end = wem::ClipMs(document.clips[clip]);
    return SpanEdit(document, model, {clip}, [&] {
        for (const SwitchRow& row : rows) {
            std::vector<KeyedSpan> spans = KeyedSpans(document, model, clip, row);
            const bool on = std::any_of(spans.begin(), spans.end(),
                                        [&](const KeyedSpan& span) { return span.startMs <= ms && ms < span.endMs; });
            const bool want = verb == SwitchVerb::Toggle ? !on : verb == SwitchVerb::On;
            WriteSpans(document, model, clip, row, want ? OnFrom(spans, ms, end) : OffFrom(spans, ms, kSwitchBlendMs));
        }
    });
}

AnimEdit DeleteSpans(wem::Document& document, u32 model, u32 clip, std::span<const SpanPick> spans) {
    if (model >= document.models.size() || clip >= document.clips.size() || spans.empty())
        return {};
    return SpanEdit(document, model, {clip}, [&] {
        std::vector<u32> world;
        std::vector<SpanPick> done;
        for (const SpanPick& pick : spans) {
            if (pick.row == SpanPick::Row::World) {
                world.push_back(pick.record);
                continue;
            }
            // Each row once, with every picked span of it gone.
            if (std::any_of(done.begin(), done.end(),
                            [&](const SpanPick& d) { return d.row == pick.row && d.record == pick.record; }))
                continue;
            done.push_back(pick);
            const auto picked = [&](u32 startMs) {
                return std::any_of(spans.begin(), spans.end(), [&](const SpanPick& s) {
                    return s.row == pick.row && s.record == pick.record && s.startMs == startMs;
                });
            };
            if (pick.row == SpanPick::Row::Field) {
                std::vector<FieldSpan> kept = KeyedFieldSpans(document, model, clip, pick.record);
                std::erase_if(kept, [&](const FieldSpan& span) { return picked(span.startMs); });
                WriteFieldSpans(document, model, clip, pick.record, kept);
            } else {
                const SwitchRow row{pick.row == SpanPick::Row::Rig     ? SwitchRow::Kind::Rig
                                    : pick.row == SpanPick::Row::Cloth ? SwitchRow::Kind::Cloth
                                                                       : SwitchRow::Kind::Body,
                                    pick.record};
                std::vector<KeyedSpan> kept = KeyedSpans(document, model, clip, row);
                std::erase_if(kept, [&](const KeyedSpan& span) { return picked(span.startMs); });
                WriteSpans(document, model, clip, row, kept);
            }
        }
        std::sort(world.rbegin(), world.rend());
        world.erase(std::unique(world.begin(), world.end()), world.end());
        if (std::optional<wem::ClipPhysics>& physics = document.clips[clip].physics)
            for (const u32 w : world)
                if (w < physics->world.size())
                    physics->world.erase(physics->world.begin() + w);
    });
}

WholeClip WholeClipOf(const wem::Document& document, u32 model, u32 clip, const SwitchRow& row) {
    const std::vector<KeyedSpan> spans = KeyedSpans(document, model, clip, row);
    if (spans.empty())
        return WholeClip::Off;
    return spans.size() == 1 && spans.front().startMs == 0 && spans.front().endMs >= wem::ClipMs(document.clips[clip])
               ? WholeClip::On
               : WholeClip::Part;
}

WholeClip FieldWholeClipOf(const wem::Document& document, u32 model, u32 clip, u32 node) {
    const std::vector<FieldSpan> spans = KeyedFieldSpans(document, model, clip, node);
    if (spans.empty())
        return WholeClip::Off;
    return spans.size() == 1 && spans.front().startMs == 0 && spans.front().rampInMs == 0 &&
                   spans.front().endMs >= wem::ClipMs(document.clips[clip])
               ? WholeClip::On
               : WholeClip::Part;
}

AnimEdit SwitchWholeClips(wem::Document& document, u32 model, std::span<const ClipSwitch> switches,
                          std::span<const SwitchRow> rows, std::span<const u32> fields) {
    if (model >= document.models.size())
        return {};
    const wem::Model& owner = document.models[model];
    const auto isField = [&](u32 node) {
        return node < owner.nodes.size() && std::holds_alternative<wem::ForceFieldPayload>(owner.nodes.nodes[node].payload);
    };
    // Whether a target is not yet as @p s asks, and the clips where one is not.
    const auto rowDiffers = [&](const ClipSwitch& s, const SwitchRow& row) {
        return Keyable(owner, row) && WholeClipOf(document, model, s.clip, row) != (s.on ? WholeClip::On : WholeClip::Off);
    };
    const auto fieldDiffers = [&](const ClipSwitch& s, u32 node) {
        return isField(node) && FieldWholeClipOf(document, model, s.clip, node) != (s.on ? WholeClip::On : WholeClip::Off);
    };
    std::vector<u32> clips;
    for (const ClipSwitch& s : switches)
        if (IsModelClip(document, model, s.clip) && std::find(clips.begin(), clips.end(), s.clip) == clips.end() &&
            (std::any_of(rows.begin(), rows.end(), [&](const SwitchRow& row) { return rowDiffers(s, row); }) ||
             std::any_of(fields.begin(), fields.end(), [&](u32 node) { return fieldDiffers(s, node); })))
            clips.push_back(s.clip);
    if (clips.empty())
        return {};
    return SpanEdit(document, model, clips, [&] {
        for (const ClipSwitch& s : switches) {
            if (std::find(clips.begin(), clips.end(), s.clip) == clips.end())
                continue;
            const u32 end = wem::ClipMs(document.clips[s.clip]);
            for (const SwitchRow& row : rows)
                if (rowDiffers(s, row))
                    WriteSpans(document, model, s.clip, row,
                               s.on ? std::vector<KeyedSpan>{KeyedSpan{0, end, end}} : std::vector<KeyedSpan>{});
            for (const u32 node : fields)
                if (fieldDiffers(s, node))
                    WriteFieldSpans(document, model, s.clip, node,
                                    s.on ? std::vector<FieldSpan>{FieldSpan{0, end, 0, 0}} : std::vector<FieldSpan>{});
        }
    });
}

// ---- The recording ----------------------------------------------------------------

SimulateRecorder::~SimulateRecorder() {
    Stop();
}

void SimulateRecorder::Stop() {
    if (job_)
        job_->cancel = true;
    if (thread_.joinable())
        thread_.join();
    job_.reset();
}

void SimulateRecorder::Clear() {
    Stop();
    recording_.reset();
    soft_.reset();
    wanted_ = 0;
    clip_ = wem::kInvalidIndex;
    session_ = 0;
}

std::vector<wem::SoftRun> SoftOverRecording(const wem::Document& document, const wem::BakeRun& run,
                                            const std::atomic<bool>* cancel, wem::SoftModesCache* modes) {
    std::vector<wem::SoftRun> out;
    if (run.clip >= document.clips.size() || run.steps == 0 || !run.complete ||
        run.recorded() < run.first + run.steps + 1)
        return out;
    const u32 model = document.clips[run.clip].model;
    if (model >= document.models.size())
        return out;
    const wem::Model& owner = document.models[model];
    const auto acts = [](const wem::SoftBody& body) { return !body.effects.empty() && !body.lumps.empty(); };
    if (std::none_of(owner.physics.soft.begin(), owner.physics.soft.end(), acts))
        return out;
    out.resize(owner.physics.soft.size());
    // The clip's own steps as Simulate shows them: the keys, with what the run
    // recorded laid over them.
    const wem::Animator animator(document, model);
    std::vector<std::vector<Matrix44f>> skins(run.steps + 1);
    for (u32 i = 0; i <= run.steps; ++i) {
        wem::Pose pose;
        RecordedStepPose(document, model, animator, run, run.first + i, pose);
        skins[i] = std::move(pose.skinning);
    }
    const wem::SoftPoseAt poseAt = [&](f32 seconds, std::vector<Matrix44f>& skin) {
        // A step's own pose; what reads the motion asks between two, and gets
        // the line between them.
        const f32 at = std::clamp(seconds / run.dt, 0.0f, static_cast<f32>(run.steps));
        const u32 a = std::min(static_cast<u32>(at), run.steps), b = std::min(a + 1, run.steps);
        const f32 u = at - static_cast<f32>(a);
        skin = skins[a];
        for (usize n = 0; u > 1e-4f && n < skin.size() && n < skins[b].size(); ++n)
            for (int r = 0; r < 4; ++r)
                for (int c = 0; c < 4; ++c)
                    skin[n].data[r][c] += (skins[b][n].data[r][c] - skin[n].data[r][c]) * u;
    };
    for (usize b = 0; b < owner.physics.soft.size(); ++b) {
        const wem::SoftBody& body = owner.physics.soft[b];
        out[b].body = body.id;
        if (cancel != nullptr && cancel->load())
            break;
        if (!acts(body))
            continue;
        wem::SoftRun soft = wem::RunSoft(document, model, body.id, run.clip, run.steps, run.dt, poseAt, modes, cancel);
        if (cancel != nullptr && cancel->load())
            break;
        if (soft.lumps == body.lumps.size() && soft.moves())
            out[b] = std::move(soft);
        out[b].body = body.id;
    }
    return out;
}

std::vector<wem::Transform> SoftRecordedDepartures(const wem::Document& document, u32 model, const wem::BakeRun& run,
                                                   std::span<const wem::SoftRun> soft, u32 step) {
    std::vector<wem::Transform> out;
    if (model >= document.models.size() || soft.empty())
        return out;
    const u32 at = step > run.first ? std::min(step - run.first, run.steps) : 0;
    bool any = false;
    for (const wem::SoftBody& body : document.models[model].physics.soft) {
        const auto of = std::find_if(soft.begin(), soft.end(),
                                     [&](const wem::SoftRun& each) { return each.body == body.id; });
        const wem::Transform* from =
            of != soft.end() && of->lumps != 0 && of->lumps == body.lumps.size() ? of->at(at) : nullptr;
        if (from != nullptr)
            out.insert(out.end(), from, from + of->lumps);
        else
            out.insert(out.end(), body.lumps.size(), wem::Transform{});
        any = any || from != nullptr;
    }
    if (!any)
        out.clear();
    return out;
}

std::vector<wem::Transform> SimulateRecorder::SoftDepartures(const wem::Document& document, u32 model, u32 step) const {
    return recording_ && soft_ ? SoftRecordedDepartures(document, model, *recording_, *soft_, step)
                               : std::vector<wem::Transform>{};
}

void SimulateRecorder::Want(const wem::Document& document, u32 model, u32 clip, u64 session, bool soft) {
    if (clip >= document.clips.size() || model >= document.models.size())
        return;
    if (session != session_ || clip != clip_) {
        recording_.reset();
        soft_.reset();
    }
    const u64 inputs = wem::BakeInputs(document, clip);
    if (session == session_ && clip == clip_ && inputs == wanted_ && soft == withSoft_)
        return;
    session_ = session;
    clip_ = clip;
    wanted_ = inputs;
    withSoft_ = soft;
    Stop();
    auto job = std::make_shared<Job>();
    job->document = document;
    // Meshes are most of a document, and a run reads none but a cloth's and a
    // soft body's: the rest are emptied in place, so their indices hold.
    for (wem::Model& each : job->document.models)
        for (u32 m = 0; m < each.meshes.size(); ++m) {
            const bool caged = std::any_of(each.physics.cloths.begin(), each.physics.cloths.end(),
                                           [m](const wem::Cloth& cloth) { return cloth.cage.mesh == m; });
            const bool softened = soft && std::any_of(each.physics.soft.begin(), each.physics.soft.end(),
                                                      [m](const wem::SoftBody& body) {
                                                          return std::find(body.meshes.begin(), body.meshes.end(),
                                                                           m) != body.meshes.end();
                                                      });
            if (!caged && !softened)
                each.meshes[m] = wem::Mesh{};
        }
    job->clip = clip;
    job->inputs = inputs;
    job_ = job;
    if (soft && !modes_)
        modes_ = std::make_shared<wem::SoftModesCache>();
    thread_ = std::thread([job, modes = soft ? modes_ : nullptr] {
        StagePhysics host;
        const wem::BakeHooks hooks = host.BakeHooks();
        job->run = wem::SimulateClip(job->document, job->clip, hooks, &job->cancel, &job->progress);
        // The run stamps itself with its own copy's inputs, and that copy has
        // meshes emptied which the run reads none of: a soft body's, where the
        // soft pass was not asked for. It is the recording of what was asked.
        job->run.inputs = job->inputs;
        // The soft bodies last, on the poses just recorded (soft design §11.1).
        if (modes && job->run.complete && !job->cancel)
            job->soft = std::make_shared<std::vector<wem::SoftRun>>(
                SoftOverRecording(job->document, job->run, &job->cancel, modes.get()));
        job->done = true;
    });
}

void SimulateRecorder::Poll() {
    if (!job_ || !job_->done)
        return;
    if (thread_.joinable())
        thread_.join();
    if (!job_->cancel && job_->run.complete && job_->inputs == wanted_) {
        recording_ = std::make_shared<const wem::BakeRun>(std::move(job_->run));
        soft_ = std::move(job_->soft);
    }
    job_.reset();
}

void SimulateRecorder::Wait() {
    if (thread_.joinable())
        thread_.join();
    Poll();
}

f32 SimulateRecorder::Progress() const {
    if (!job_)
        return 1.0f;
    const u32 steps = job_->progress.steps;
    return steps > 0 ? std::min(static_cast<f32>(job_->progress.step) / static_cast<f32>(steps), 1.0f) : 0.0f;
}

} // namespace whiteout::flakes::edit
