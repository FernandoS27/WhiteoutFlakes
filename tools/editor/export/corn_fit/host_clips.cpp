// A host's clips settled for its effects: where what one does once plays
// (D§14.2), and the Death the game's removal of the model is (D§7.3).

#include "host_plan.h"

#include "clip_keys.h"

#include "../wc3_to_sc2_export.h"

#include <whiteout/models/wem/anim/track_read.h>

#include <cctype>
#include <cstdio>
#include <cstdlib>

namespace whiteout::flakes::corn_fit {

/// Whether a clip's name starts with @p kind (lower case), case ignored: how
/// the host census sorts clips (D§14.2).
bool ClipIs(const std::string& name, std::string_view kind) {
    std::size_t i = 0;
    while (i < name.size() && std::isspace(static_cast<unsigned char>(name[i])))
        ++i;
    if (name.size() - i < kind.size())
        return false;
    for (std::size_t k = 0; k < kind.size(); ++k)
        if (std::tolower(static_cast<unsigned char>(name[i + k])) != kind[k])
            return false;
    return true;
}

/// The name the game knew @p clip by, before the export renumbered it.
const std::string& Wc3Name(const wem::Clip& clip) {
    const std::string& kept = clip.native.text(kWc3ClipName);
    return kept.empty() ? clip.name : kept;
}

std::vector<Fire> FiresIn(const wem::Clip& clip, i64 fired) {
    std::vector<Fire> fires;
    if (fired == 0)
        return fires;
    const std::string& text = clip.native.text(kWc3Fired + std::to_string(fired));
    for (const char* at = text.c_str(); *at != 0;) {
        Fire fire;
        char* next = nullptr;
        fire.start = std::strtof(at, &next);
        fire.end = std::strtof(next, &next);
        fire.played = std::strtof(next, &next);
        if (next == at || *next != ';')
            break;
        if (fire.end > fire.start)
            fires.push_back(fire);
        at = next + 1;
    }
    return fires;
}

bool EffectOn(const HostPlan& host, const NodePlan& plan, u32 c) {
    const wem::Clip& clip = host.staged.clips[c];
    if (clip.model != 0 || wem::IsGlobalLoop(clip))
        return false;
    if (plan.fired != 0)
        return plan.guide.Allows(plan.firedClip) && !FiresIn(clip, plan.fired).empty();
    return plan.guide.Allows(Wc3Name(clip));
}

/// How long what @p fit births once the effect stops shows past the stop
/// (D§7.3): its last birth and the longest life after it; an endless rate
/// counts from its start. Negative when it births nothing then.
f64 StopLength(const EffectFit& fit) {
    f64 longest = -1.0;
    const auto extend = [&](const Births& births, const cross::Sc2ParticleSpec& spec) {
        const Births::Stopped& stopped = births.stopped;
        if (stopped == Births::Stopped{})
            return;
        f64 end = stopped.rate > 0.0f ? stopped.delay + stopped.lasts : 0.0;
        for (const auto& [time, count] : stopped.squirts)
            end = std::max(end, time);
        longest = std::max(longest, end + std::max<f64>(spec.record.lifetime.initValue,
                                                        spec.record.lifetimeRandom.initValue));
    };
    for (const LayerFit& layer : fit.layers) {
        for (std::size_t k = 0; k < layer.births.size() && k < layer.particles.size(); ++k)
            extend(layer.births[k], layer.particles[k]);
        for (const LayerFit::Ride& ride : layer.riding)
            for (std::size_t k = 0; k < ride.births.size() && k < layer.particles.size(); ++k)
                extend(ride.births[k], layer.particles[k]);
    }
    return longest;
}

/// How long @p fit's records fade once the effect stops (D§14.4): until the
/// last settles. Negative when none fades.
f64 FadeLength(const EffectFit& fit) {
    f64 longest = -1.0;
    for (const LayerFit& layer : fit.layers)
        for (const Fade& fade : layer.fades)
            for (const auto* keys : {&fade.colour, &fade.coverage})
                if (!keys->empty())
                    longest = std::max(longest, keys->back().first);
    return longest;
}

namespace {

/// The added Death is whole frames long, one at the least and this many at
/// the most (30 s); a length within `kFrameSlack` frames past a whole one is
/// that one.
constexpr f64 kMostDeathFrames = 900.0;
constexpr f64 kFrameSlack = 1e-6;

/// The clip a host plays first: its Birth, else its first Stand, else its
/// first (D§14.2).
u32 FirstPlayed(const wem::Document& document) {
    for (const std::string_view kind : {"birth", "stand", ""})
        for (u32 c = 0; c < document.clips.size(); ++c)
            if (document.clips[c].model == 0 && !wem::IsGlobalLoop(document.clips[c]) &&
                ClipIs(Wc3Name(document.clips[c]), kind))
                return c;
    return wem::kInvalidIndex;
}

/// Adds to @p document a Death for the game's removal of the model (Q19),
/// played once and @p seconds long (whole frames, at most 30 s): the model's
/// sections and its other emitters keyed off in it, as the game removes them.
/// Posed and bounded as @p like. Returns its index.
u32 AddRemoval(wem::Document& document, f64 seconds, u32 like) {
    wem::Clip clip;
    clip.name = "Death";
    clip.model = 0;
    clip.looping = false;
    clip.duration = static_cast<f32>(
        std::clamp(std::ceil(seconds * kFramesPerSecond - kFrameSlack), 1.0, kMostDeathFrames) /
        kFramesPerSecond);
    clip.native.setText(kWc3ClipName, "Death");
    if (like < document.clips.size()) {
        clip.readRule = document.clips[like].readRule;
        clip.bounds = document.clips[like].bounds;
    }
    wem::SubTrackContainer& container = clip.containers.emplace_back();
    wem::Model& model = document.models.front();
    // A step to 0 on the target's visibility, or on its alpha where it keys
    // one; a visibility of rest 1 where it keys neither.
    const auto keyOff = [&](wem::TrackTarget target, bool alpha) {
        u32 id = wem::kInvalidIndex;
        for (const wem::AnimChannel& channel : model.animChannels.channels) {
            const wem::TrackTarget& held = channel.target;
            if (held.kind == target.kind && held.node == target.node && held.mesh == target.mesh &&
                held.sub == target.sub && channel.valueType == wem::geom::AttrType::F32 &&
                (held.channel == wem::Channel::Visibility ||
                 (alpha && held.channel == wem::Channel::Alpha))) {
                id = channel.id;
                break;
            }
        }
        if (id == wem::kInvalidIndex) {
            wem::AnimChannel channel;
            channel.id = std::max(1u, model.animChannels.nextFreeId());
            target.channel = wem::Channel::Visibility;
            channel.target = target;
            channel.valueType = wem::geom::AttrType::F32;
            const f32 one = 1.0f;
            channel.initValue.assign(reinterpret_cast<const u8*>(&one),
                                     reinterpret_cast<const u8*>(&one) + sizeof one);
            id = model.animChannels.add(channel);
        }
        wem::SubTrack track;
        track.channel = id;
        StepKey(track, 0.0, 0.0f);
        container.subTracks.push_back(std::move(track));
    };
    for (u32 meshIndex = 0; meshIndex < model.meshes.size(); ++meshIndex)
        for (u32 section = 0; section < model.meshes[meshIndex].sections.size(); ++section) {
            wem::TrackTarget aim;
            aim.kind = wem::TrackTarget::Kind::Section;
            aim.mesh = meshIndex;
            aim.sub = section;
            keyOff(aim, true);
        }
    // A squirting emitter's visibility does not cross (§A9): it squirts
    // nothing where no key says so.
    for (u32 nodeIndex = 0; nodeIndex < model.nodes.size(); ++nodeIndex) {
        const wem::Node& node = model.nodes.nodes[nodeIndex];
        const auto* emitter = std::get_if<wem::Wc3ParticleEmitter2Payload>(&node.payload);
        if (node.kind == wem::NodeKind::Wc3ParticleEmitter1 ||
            node.kind == wem::NodeKind::Wc3RibbonEmitter ||
            (node.kind == wem::NodeKind::Wc3ParticleEmitter2 && emitter != nullptr &&
             !emitter->squirt)) {
            wem::TrackTarget aim;
            aim.kind = wem::TrackTarget::Kind::Node;
            aim.node = nodeIndex;
            keyOff(aim, false);
        }
    }
    document.clips.push_back(std::move(clip));
    return static_cast<u32>(document.clips.size() - 1);
}

} // namespace

// An effect the guide has on from the model's start runs through every
// clip after, and what it does once plays on the first lap alone: where
// the clip played first loops, it plays once and holds when it is the
// host's only clip or its Birth (R4a), and a Birth is added as its first
// lap otherwise (R4b).
void SettleFirstLap(HostPlan& host) {
    wem::Document& staged = host.staged;
    wem::Diagnostics& diagnostics = host.diagnostics;
    std::vector<NodePlan>& plans = host.plans;
    const u32 first = host.first = FirstPlayed(staged);
    u32& starter = host.starter;
    starter = first;
    if (first != wem::kInvalidIndex && staged.clips[first].looping) {
        bool once = false;
        for (const NodePlan& plan : plans)
            once = once || (plan.fit != nullptr && plan.once && plan.guide.defaultOn && plan.fired == 0 &&
                            plan.guide.Allows(Wc3Name(staged.clips[first])));
        u32 played = 0;
        for (const wem::Clip& clip : staged.clips)
            played += clip.model == 0 && !wem::IsGlobalLoop(clip) ? 1 : 0;
        const std::string name = staged.clips[first].name;
        if (once && (played == 1 || ClipIs(Wc3Name(staged.clips[first]), "birth"))) {
            staged.clips[first].looping = false;
            diagnostics.info(wem::DiagCode::AnimClipRetimed,
                             "clip '" + name +
                                 "' plays once and holds: what a PopcornFX effect does once "
                                 "plays once (D§14.2)",
                             wem::ElementRef());
        } else if (once) {
            wem::Clip birth = staged.clips[first];
            birth.name = "Birth";
            birth.native.setText(kWc3ClipName, Wc3Name(staged.clips[first]));
            birth.looping = false;
            staged.clips.push_back(std::move(birth));
            starter = static_cast<u32>(staged.clips.size() - 1);
            for (NodePlan& plan : plans)
                if (!plan.rate.empty())
                    plan.rate.push_back(plan.rate[first]);
            diagnostics.info(wem::DiagCode::AnimClipRetimed,
                             "a Birth is added, the first lap of '" + name +
                                 "': what a PopcornFX effect does once plays in it, once (D§14.2)",
                             wem::ElementRef());
        }
    }
}

// An effect the guide never turns off stops as the game removes the
// model (D§7.3, I11). A host with no Death gains one for it (Q19), as
// long as what is born then shows; a Death of the host's own is kept as
// it is.
void AddDeath(HostPlan& host) {
    wem::Document& staged = host.staged;
    wem::Diagnostics& diagnostics = host.diagnostics;
    std::vector<NodePlan>& plans = host.plans;
    const u32 first = host.first;
    u32& removal = host.removal;
    if (first != wem::kInvalidIndex) {
        bool hasDeath = false;
        for (const wem::Clip& clip : staged.clips)
            hasDeath = hasDeath || (clip.model == 0 && !wem::IsGlobalLoop(clip) &&
                                    ClipIs(Wc3Name(clip), "death"));
        f64 lasts = -1.0;
        for (const NodePlan& plan : plans) {
            // A spawn's effect stops as the spawn ends.
            if (plan.fit == nullptr || !plan.guide.defaultOn || plan.fired != 0)
                continue;
            bool stopped = false;
            for (const wem::Clip& clip : staged.clips)
                stopped = stopped || (clip.model == 0 && !wem::IsGlobalLoop(clip) &&
                                      !plan.guide.Allows(Wc3Name(clip)));
            if (!stopped)
                lasts = std::max({lasts, StopLength(*plan.fit), FadeLength(*plan.fit)});
        }
        if (!hasDeath && lasts >= 0.0) {
            removal = AddRemoval(staged, lasts, first);
            for (NodePlan& plan : plans)
                if (!plan.rate.empty())
                    plan.rate.emplace_back();
            char seconds[32];
            std::snprintf(seconds, sizeof seconds, "%.2f", staged.clips[removal].duration);
            diagnostics.info(
                wem::DiagCode::AnimClipRetimed,
                std::string("a Death of ") + seconds +
                    " s is added, the game's removal of the model: a PopcornFX "
                    "effect its guide never turns off stops then, and what it births or "
                    "fades once it stops plays in it, the model's own drawing hidden (D§7.3)",
                wem::ElementRef());
        }
    }
}

} // namespace whiteout::flakes::corn_fit
