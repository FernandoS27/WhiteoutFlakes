#include "edit/key_clipboard.h"

#include "edit/anim_channels.h"
#include "edit/anim_curves.h"
#include "edit/anim_edits_shared.h"
#include "edit/anim_events.h"
#include "edit/anim_key_ops.h"
#include "edit/anim_key_write.h"
#include "edit/anim_sample.h"

#include <whiteout/models/wem/model.h>
#include <whiteout/models/wem/nodes/node.h>
#include <whiteout/models/wem/retarget.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <utility>
#include <variant>

namespace whiteout::flakes::edit {

using namespace anim_detail;
using Kind = wem::TrackTarget::Kind;

namespace {

// ---- Copying -------------------------------------------------------------------------

/// The keys of @p track at @p times alone, moved to start from @p fromMs.
wem::SubTrack Cut(const wem::SubTrack& track, wem::geom::AttrType type, const std::vector<u32>& times, u32 fromMs) {
    wem::SubTrack out;
    out.interp = track.interp;
    const usize stride = wem::ValuesPerKey(track.interp) * wem::geom::AttrTypeSize(type);
    const bool tcb = track.tcb.size() == 3 * track.times.size();
    if (!track.wellSized(type))
        return out;
    for (usize i = 0; i < track.times.size(); ++i) {
        const u32 ms = Milliseconds(track.times[i]);
        if (!Holds(times, ms))
            continue;
        out.times.push_back(Seconds(static_cast<i64>(ms) - fromMs));
        const auto at = track.values.begin() + static_cast<std::ptrdiff_t>(i * stride);
        out.values.insert(out.values.end(), at, at + static_cast<std::ptrdiff_t>(stride));
        if (tcb)
            out.tcb.insert(out.tcb.end(), track.tcb.begin() + static_cast<std::ptrdiff_t>(3 * i),
                           track.tcb.begin() + static_cast<std::ptrdiff_t>(3 * i + 3));
    }
    return out;
}

// ---- Where a paste goes ----------------------------------------------------------------

/// The node of @p document's @p model a copied one is: itself back home, or the
/// first of its name.
u32 NodeNamed(const wem::NodeTree& tree, u32 index, const std::string& name, bool home) {
    if (home && index < tree.nodes.size() && tree.nodes[index].name == name)
        return index;
    for (u32 n = 0; n < tree.nodes.size(); ++n)
        if (tree.nodes[n].name == name)
            return n;
    return wem::kInvalidNode;
}

/// The node every copied track and event belongs to, or none when they are of
/// several, or of none.
std::optional<u32> OnlyNode(const KeyClipboard& from) {
    std::optional<u32> only;
    for (const ClipboardTrack& track : from.tracks) {
        if (track.target.kind != Kind::Node || (only && *only != track.target.node))
            return std::nullopt;
        only = track.target.node;
    }
    for (const ClipboardEvent& event : from.events) {
        if (only && *only != event.event.node)
            return std::nullopt;
        only = event.event.node;
    }
    return only;
}

/// Whether the copied tracks that are a layer's are all one layer's.
bool OneLayer(const KeyClipboard& from) {
    for (const ClipboardTrack& track : from.tracks) {
        // The first's, but for what it animates of the layer.
        wem::TrackTarget first = from.tracks.front().target;
        first.channel = track.target.channel;
        if (!wem::IsMaterialTarget(track.target.kind) || !SameTarget(first, track.target))
            return false;
    }
    return !from.tracks.empty();
}

/// Whether @p node can carry @p track: any node its transform, and one of the
/// same kind the rest.
bool Carries(const wem::Node& node, const ClipboardTrack& track) {
    wem::AnimChannel channel;
    channel.target = track.target;
    return TrsBit(channel) != 0 || node.kind == track.nodeKind;
}

// ---- A key on another rest --------------------------------------------------------------

wem::Transform Turn(const Quaternion& q) {
    wem::Transform out;
    out.rotation = q;
    return out;
}

/// @p q's turn from @p from, made from @p to: taken in the node's own frame, so
/// a wrist bent on its own axis bends on it there.
Quaternion OntoRest(const Quaternion& q, const Quaternion& from, const Quaternion& to) {
    const wem::Transform own = wem::Compose(wem::Inverse(Turn(from)), Turn(q));
    return wem::Compose(Turn(to), own).rotation.normalized();
}

/// @p keys, of transform @p kind, carried from the rest they were copied at to
/// @p rest: what they turn, move and scale it by stays. @p factor is one
/// model's unit in the other's.
void OntoRest(wem::SubTrack& keys, u8 kind, const std::vector<u8>& from, const std::vector<u8>& rest, f32 factor) {
    if (from == rest && factor == 1.0f)
        return;
    if (kind == kTrsRotation) {
        const Quaternion was = Loaded<Quaternion>(from).normalized(), now = Loaded<Quaternion>(rest).normalized();
        std::vector<CurveKey<Quaternion>> decoded = DecodeKeys<Quaternion>(keys);
        for (CurveKey<Quaternion>& key : decoded) {
            key.value = OntoRest(key.value.normalized(), was, now);
            key.in = OntoRest(key.in.normalized(), was, now);
            key.out = OntoRest(key.out.normalized(), was, now);
        }
        EncodeKeys(keys, decoded);
        return;
    }
    const Vector3f was = Loaded<Vector3f>(from), now = Loaded<Vector3f>(rest);
    const bool scale = kind == kTrsScale;
    // A Bezier key's two are points beside its value, a Hermite key's slopes.
    const bool points = keys.interp == wem::Interpolation::Bezier;
    const auto component = [&](f32 v, f32 a, f32 b, bool point) {
        if (scale)
            return std::fabs(a) < 1e-6f ? v : v * b / a;
        return point ? b + (v - a) * factor : v * factor;
    };
    const auto carried = [&](const Vector3f& v, bool point) {
        return Vector3f{component(v.x, was.x, now.x, point), component(v.y, was.y, now.y, point),
                        component(v.z, was.z, now.z, point)};
    };
    std::vector<CurveKey<Vector3f>> decoded = DecodeKeys<Vector3f>(keys);
    for (CurveKey<Vector3f>& key : decoded) {
        key.value = carried(key.value, true);
        key.in = carried(key.in, points);
        key.out = carried(key.out, points);
    }
    EncodeKeys(keys, decoded);
}

// ---- Writing ------------------------------------------------------------------------------

/// @p pasted's keys among @p track's, one landing on another in its place, with
/// their own tangents or, where they came with none, @p smooth ones.
template <class T>
void Merge(wem::SubTrack& track, const wem::SubTrack& pasted, bool smooth) {
    std::vector<CurveKey<T>> keys = DecodeKeys<T>(track);
    const std::vector<CurveKey<T>> added = DecodeKeys<T>(pasted);
    if (keys.size() != track.times.size() || added.size() != pasted.times.size())
        return;
    std::vector<u32> landed;
    for (const CurveKey<T>& key : added)
        landed.push_back(Milliseconds(key.time));
    std::sort(landed.begin(), landed.end());
    std::erase_if(keys, [&](const CurveKey<T>& key) { return Holds(landed, Milliseconds(key.time)); });
    keys.insert(keys.end(), added.begin(), added.end());
    std::stable_sort(keys.begin(), keys.end(),
                     [](const CurveKey<T>& a, const CurveKey<T>& b) { return a.time < b.time; });
    KeepHemispheres(keys, landed);
    if (smooth)
        for (usize i = 0; i < keys.size(); ++i)
            if (Holds(landed, Milliseconds(keys[i].time)))
                SmoothTangents(track.interp, keys, i);
    RederiveAround(track, keys, std::move(landed));
    EncodeKeys(track, keys);
}

bool HasTangents(Controller controller) {
    return controller == Controller::Hermite || controller == Controller::Tcb || controller == Controller::Bezier;
}

struct Place {
    const ClipboardTrack* track = nullptr;
    wem::TrackTarget target;
};

/// @p place's keys, from @p ms on, written into @p clip. The document is
/// captured by the caller.
void Put(wem::Document& document, u32 model, u32 clip, u32 container, const Place& place, wem::SubTrack keys,
         KeyPasteOutcome& out) {
    const wem::geom::AttrType type = place.track->type;
    const wem::AnimChannel* channel = FindChannel(document.models[model], place.target);
    const bool wasKeyed = channel && KeyedAnywhere(document, model, channel->id);
    const bool keyedHere = channel && FindSubTrack(document.clips[clip], channel->id) != nullptr;
    const TrackRests rests = RestsOf(document, model, place.target, type);
    const std::vector<u8>& before = wasKeyed ? rests.keyedElsewhere : rests.unkeyed;
    const usize stride = wem::ValuesPerKey(keys.interp) * wem::geom::AttrTypeSize(type);
    const auto valueOf = [&](usize i) {
        return std::span<const u8>(keys.values).subspan(i * stride, wem::geom::AttrTypeSize(type));
    };
    // The last of them first: it makes the channel and the track as any key
    // does, with the key at 0 a first one brings and, where the game loops a
    // track at its own last key, the one at the end, which then holds the last.
    const usize last = keys.times.size() - 1;
    WriteTrackKey(document, model, clip, place.target, type, Milliseconds(keys.times[last]), valueOf(last), before,
                  false, container);
    channel = FindChannel(document.models[model], place.target);
    wem::SubTrack* track = channel ? MutableTrack(document.clips[clip], channel->id) : nullptr;
    if (!track)
        return;
    const u32 id = channel->id;
    const Controller copied = ControllerOfTrack(keys);
    if (ControllerAllowed(copied, place.target, type)) {
        if (!wasKeyed) {
            // The hold keys the first one gave the other animations with it: one
            // controller a channel.
            for (wem::Clip& other : document.clips)
                if (wem::SubTrack* made = other.model == model ? MutableTrack(other, id) : nullptr)
                    ConvertTrack(*made, type, copied);
        } else if (!keyedHere && ControllerPerAnimation(document)) {
            ConvertTrack(*track, type, copied);
        }
    }
    const Controller to = ControllerOfTrack(*track);
    bool typed = false;
    Typed(type, [&](auto tag) {
        typed = true;
        ConvertTrack(keys, type, to);
        Merge<decltype(tag)>(*track, keys, HasTangents(to) && !HasTangents(copied));
    });
    if (!typed)
        for (usize i = 0; i < last; ++i)
            WriteTrackKey(document, model, clip, place.target, type, Milliseconds(keys.times[i]), valueOf(i), before,
                          false, container);
    for (const f32 t : keys.times)
        out.keys.push_back({id, Milliseconds(t)});
    if (place.target.kind == Kind::Node)
        out.nodes.push_back(place.target.node);
}

/// @p keys from @p ms on, less those past @p endMs, which are counted.
wem::SubTrack From(const wem::SubTrack& keys, wem::geom::AttrType type, u32 ms, u32 endMs, u32& past) {
    std::vector<u32> times;
    for (const f32 t : keys.times) {
        const u32 at = Milliseconds(t);
        if (static_cast<u64>(ms) + at > endMs)
            ++past;
        else
            times.push_back(at);
    }
    std::sort(times.begin(), times.end());
    wem::SubTrack out = Cut(keys, type, times, 0);
    for (f32& t : out.times)
        t = Seconds(static_cast<i64>(Milliseconds(t)) + ms);
    return out;
}

/// The gate of @p target's clock, with the camera's for a transform.
KeyGate GateOf(const wem::Document& document, u32 model, u32 clip, const wem::TrackTarget& target) {
    wem::AnimChannel channel;
    channel.target = target;
    const u8 kind = TrsBit(channel);
    return kind != 0 ? CanKey(document, model, clip, target.node, kind) : CanKeyTrack(document, model, clip, target);
}

} // namespace

u32 KeyClipboard::Count() const {
    usize count = events.size();
    for (const ClipboardTrack& track : tracks)
        count += track.keys.times.size();
    return static_cast<u32>(count);
}

KeyClipboard& SharedKeyClipboard() {
    static KeyClipboard clipboard;
    return clipboard;
}

KeyClipboard CopyKeysToClipboard(const wem::Document& document, u32 model, u32 clip, std::span<const KeyRef> keys,
                                 std::span<const EventRef> events, u64 session) {
    KeyClipboard out;
    if (!IsModelClip(document, model, clip) || model >= document.models.size())
        return out;
    const wem::Clip& source = document.clips[clip];
    const wem::Model& owner = document.models[model];
    out.session = session;
    out.model = model;
    out.profile = document.defaultProfile;
    out.rig = owner.nodes.rig;
    u32 first = std::numeric_limits<u32>::max();
    for (const KeyRef& key : keys)
        if (HasKey(document, clip, key))
            first = std::min(first, key.ms);
    for (const EventRef& event : events)
        if (HasEvent(document, clip, event))
            first = std::min(first, event.ms);
    for (const u32 id : ChannelsOf(keys)) {
        const wem::AnimChannel* channel = owner.animChannels.find(id);
        const wem::SubTrack* track = channel ? FindSubTrack(source, id) : nullptr;
        if (!track)
            continue;
        ClipboardTrack copied;
        copied.target = channel->target;
        copied.type = channel->valueType;
        copied.keys = Cut(*track, copied.type, TimesOn(keys, id), first);
        if (copied.keys.times.empty())
            continue;
        copied.rest = RestsOf(document, model, copied.target, copied.type).unkeyed;
        if (copied.target.kind == Kind::Node && copied.target.node < owner.nodes.size()) {
            const wem::Node& node = owner.nodes.nodes[copied.target.node];
            copied.node = node.name;
            copied.nodeKind = node.kind;
        }
        out.tracks.push_back(std::move(copied));
    }
    for (const wem::ClipEvent& event : source.events) {
        const EventRef ref{event.node, Milliseconds(event.time)};
        if (std::find(events.begin(), events.end(), ref) == events.end() || event.node >= owner.nodes.size())
            continue;
        ClipboardEvent copied{event, owner.nodes.nodes[event.node].name};
        copied.event.time = Seconds(static_cast<i64>(ref.ms) - first);
        out.events.push_back(std::move(copied));
    }
    return out;
}

KeyPasteOutcome PasteKeys(wem::Document& document, u32 model, u32 clip, u32 ms, const KeyClipboard& from,
                          const KeyPasteOn& on) {
    KeyPasteOutcome out;
    const auto refuse = [&](KeyPasteRefusal why) {
        out.refusal = why;
        return std::move(out);
    };
    if (from.empty())
        return refuse(KeyPasteRefusal::Empty);
    if (!IsModelClip(document, model, clip) || model >= document.models.size())
        return refuse(KeyPasteRefusal::NoClip);
    const wem::Model& owner = document.models[model];
    const wem::NodeTree& tree = owner.nodes;
    const bool home = from.session == on.session && from.model == model;
    const auto transform = [](const ClipboardTrack& track) {
        wem::AnimChannel channel;
        channel.target = track.target;
        return TrsBit(channel);
    };
    if (!home && from.rig != tree.rig &&
        std::any_of(from.tracks.begin(), from.tracks.end(), [&](const ClipboardTrack& t) { return transform(t) != 0; }))
        return refuse(KeyPasteRefusal::Rig);

    // One node's go on what is picked, several nodes' back on their own.
    const bool spread = OnlyNode(from).has_value() && !on.nodes.empty() && on.lanes.empty();
    const auto nodesFor = [&](u32 index, const std::string& name) {
        if (spread)
            return std::vector<u32>(on.nodes.begin(), on.nodes.end());
        const u32 node = NodeNamed(tree, index, name, home);
        return node == wem::kInvalidNode ? std::vector<u32>{} : std::vector<u32>{node};
    };
    const bool onLayer = !on.lanes.empty() && OneLayer(from);
    std::vector<Place> places;
    bool clocked = false;
    const auto place = [&](const ClipboardTrack& track, const wem::TrackTarget& target) {
        const wem::AnimChannel* channel = FindChannel(owner, target);
        if (channel && channel->valueType != track.type)
            return false;
        if (!GateOf(document, model, clip, target).ok()) {
            clocked = true;
            return false;
        }
        places.push_back({&track, target});
        return true;
    };
    for (const ClipboardTrack& track : from.tracks) {
        const u32 count = static_cast<u32>(track.keys.times.size());
        wem::TrackTarget target = track.target;
        bool placed = false;
        if (target.kind == Kind::Node) {
            for (const u32 node : nodesFor(target.node, track.node)) {
                target.node = node;
                placed |= node < tree.size() && Carries(tree.nodes[node], track) && place(track, target);
            }
        } else if (onLayer) {
            for (const TrackLane& lane : on.lanes)
                if (lane.target.channel == target.channel)
                    placed |= place(track, lane.target);
        } else if (home && FindChannel(owner, target)) {
            placed = place(track, target);
        }
        if (!placed)
            out.unplaced += count;
    }
    struct EventPlace {
        const ClipboardEvent* event;
        u32 node;
    };
    std::vector<EventPlace> fires;
    for (const ClipboardEvent& event : from.events) {
        bool placed = false;
        for (const u32 node : nodesFor(event.event.node, event.node)) {
            // On another node only one that is there to fire.
            if (node >= tree.size() || (tree.nodes[node].name != event.node &&
                                        !std::holds_alternative<wem::EventPayload>(tree.nodes[node].payload)))
                continue;
            if (!CanKeyEvents(document, model, clip, node).ok()) {
                clocked = true;
                continue;
            }
            fires.push_back({&event, node});
            placed = true;
        }
        out.unplaced += placed ? 0u : 1u;
    }
    if (places.empty() && fires.empty())
        return refuse(clocked ? KeyPasteRefusal::Clock : KeyPasteRefusal::NoTrack);

    // A first key in a track whose two rests differ writes the other animations
    // too, so the entry holds them.
    std::vector<u32> clips{clip};
    for (const Place& p : places)
        for (const u32 other : ClipsForTrack(document, model, clip, p.target, p.track->type))
            if (std::find(clips.begin(), clips.end(), other) == clips.end())
                clips.push_back(other);
    const AnimCapture capture = CaptureClips(document, model, clips);
    const u32 endMs = ClipMs(document.clips[clip]);
    const f32 factor = wem::RescaleFactorBetween(from.profile, document.defaultProfile);
    for (const Place& p : places) {
        wem::SubTrack keys = From(p.track->keys, p.track->type, ms, endMs, out.past);
        if (keys.times.empty())
            continue;
        if (const u8 kind = transform(*p.track))
            OntoRest(keys, kind, p.track->rest, RestsOf(document, model, p.target, p.track->type).unkeyed,
                     kind == kTrsTranslation ? factor : 1.0f);
        Put(document, model, clip, on.container, p, std::move(keys), out);
    }
    for (const EventPlace& fire : fires) {
        const u64 at = static_cast<u64>(ms) + Milliseconds(fire.event->event.time);
        if (at > endMs) {
            ++out.past;
            continue;
        }
        const EventRef ref{fire.node, static_cast<u32>(at)};
        std::vector<wem::ClipEvent>& events = document.clips[clip].events;
        std::erase_if(events, [&](const wem::ClipEvent& e) {
            return e.node == ref.node && Milliseconds(e.time) == ref.ms;
        });
        wem::ClipEvent event = fire.event->event;
        event.node = ref.node;
        event.time = Seconds(ref.ms);
        const wem::Node& node = document.models[model].nodes.nodes[ref.node];
        if (node.name != fire.event->node) {
            // Another object fires its own event, as `AddEvent` names it.
            event.name = node.name;
            if (const auto* object = std::get_if<wem::EventPayload>(&node.payload);
                object && !object->sc2Event.empty()) {
                event.name = object->sc2Event;
                event.option = object->sc2Option;
            }
        }
        events.push_back(std::move(event));
        out.events.push_back(ref);
        out.nodes.push_back(ref.node);
    }
    if (out.Count() == 0)
        return refuse(KeyPasteRefusal::Past);
    const auto unique = [](auto& list) {
        std::sort(list.begin(), list.end());
        list.erase(std::unique(list.begin(), list.end()), list.end());
    };
    unique(out.keys);
    unique(out.events);
    unique(out.nodes);
    out.edit = DiffClips(document, model, capture);
    return out;
}

} // namespace whiteout::flakes::edit
