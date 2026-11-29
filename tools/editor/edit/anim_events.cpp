// The Animations workspace's edits, events (anim_edits.h).

#include "edit/anim_events.h"

#include "edit/anim_clip_read.h"
#include "edit/anim_entries.h"
#include "edit/anim_key_write.h"
#include "edit/anim_keys.h"
#include "edit/edit_scope.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/anim/clip.h>
#include <whiteout/models/wem/nodes/node.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <optional>
#include <span>
#include <utility>
#include <variant>
#include <vector>

namespace whiteout::flakes::edit {

// ---- Events (CURVE §4.11) ---------------------------------------------------------------

namespace {

bool Names(std::span<const EventRef> events, const wem::ClipEvent& event) {
    return std::find(events.begin(), events.end(), EventRef{event.node, Milliseconds(event.time)}) != events.end();
}

/// Each of @p events taken to `to(ms)` — or a copy of it, with @p copy — and
/// every two left on one time of one node under one name merged.
template <class To>
std::vector<EventRef> RetimeEvents(wem::Document& document, u32 clip, std::span<const EventRef> events, bool copy,
                                   const To& to) {
    std::vector<EventRef> landed;
    if (clip >= document.clips.size() || events.empty())
        return landed;
    std::vector<wem::ClipEvent>& list = document.clips[clip].events;
    std::vector<wem::ClipEvent> copies;
    for (wem::ClipEvent& event : list) {
        if (!Names(events, event))
            continue;
        const u32 ms = to(Milliseconds(event.time));
        wem::ClipEvent& moved = copy ? copies.emplace_back(event) : event;
        moved.time = static_cast<f32>(ms) / 1000.0f;
    }
    list.insert(list.end(), copies.begin(), copies.end());
    for (usize i = 0; i < list.size(); ++i)
        for (usize j = list.size(); j-- > i + 1;)
            if (list[j].node == list[i].node && list[j].name == list[i].name &&
                Milliseconds(list[j].time) == Milliseconds(list[i].time))
                list.erase(list.begin() + static_cast<std::ptrdiff_t>(j));
    for (const EventRef& event : events) {
        const EventRef at{event.node, to(event.ms)};
        if (std::find(landed.begin(), landed.end(), at) == landed.end())
            landed.push_back(at);
    }
    return landed;
}

} // namespace

std::vector<u32> EventTimes(const wem::Document& document, u32 clip, u32 node) {
    std::vector<u32> times;
    if (clip >= document.clips.size())
        return times;
    for (const wem::ClipEvent& event : document.clips[clip].events)
        if (event.node == node)
            times.push_back(Milliseconds(event.time));
    std::sort(times.begin(), times.end());
    times.erase(std::unique(times.begin(), times.end()), times.end());
    return times;
}

bool HasEvent(const wem::Document& document, u32 clip, const EventRef& event) {
    if (clip >= document.clips.size())
        return false;
    const std::vector<wem::ClipEvent>& list = document.clips[clip].events;
    return std::any_of(list.begin(), list.end(), [&](const wem::ClipEvent& e) {
        return e.node == event.node && Milliseconds(e.time) == event.ms;
    });
}

KeyGate CanKeyEvents(const wem::Document& document, u32 model, u32 clip, u32 node) {
    KeyGate gate;
    if (!IsModelClip(document, model, clip)) {
        gate.refusal = KeyRefusal::NoAnimation;
        return gate;
    }
    const bool clipLoop = IsGlobalLoop(document.clips[clip]);
    for (u32 c = 0; c < document.clips.size(); ++c) {
        const wem::Clip& other = document.clips[c];
        if (c == clip || other.model != model ||
            std::none_of(other.events.begin(), other.events.end(),
                         [&](const wem::ClipEvent& event) { return event.node == node; }))
            continue;
        if (IsGlobalLoop(other)) {
            gate.refusal = KeyRefusal::OnGlobalLoop;
            gate.loop = c;
            return gate;
        }
        if (clipLoop)
            gate.refusal = KeyRefusal::OnAnimations;
    }
    return gate;
}

AnimEdit AddEvent(wem::Document& document, u32 model, u32 clip, u32 node, u32 ms) {
    if (!CanKeyEvents(document, model, clip, node).ok() || node >= document.models[model].nodes.size())
        return {};
    ms = std::min(ms, ClipMs(document.clips[clip]));
    if (HasEvent(document, clip, {node, ms}))
        return {};
    const AnimCapture capture = CaptureClips(document, model, {clip});
    const wem::Node& fires = document.models[model].nodes.nodes[node];
    wem::ClipEvent event{static_cast<f32>(ms) / 1000.0f, node, fires.name, 0};
    // A StarCraft II event object's key fires its event with its option.
    if (const auto* object = std::get_if<wem::EventPayload>(&fires.payload); object && !object->sc2Event.empty()) {
        event.name = object->sc2Event;
        event.option = object->sc2Option;
    }
    document.clips[clip].events.push_back(std::move(event));
    return DiffClips(document, model, capture);
}

std::vector<EventRef> ShiftEvents(wem::Document& document, u32 clip, std::span<const EventRef> events,
                                  i32 offsetMs, bool copy) {
    if (clip >= document.clips.size())
        return {};
    const i64 end = ClipMs(document.clips[clip]);
    return RetimeEvents(document, clip, events, copy, [&](u32 ms) {
        return static_cast<u32>(std::clamp<i64>(static_cast<i64>(ms) + offsetMs, 0, end));
    });
}

std::vector<EventRef> ScaleEventTimes(wem::Document& document, u32 clip, std::span<const EventRef> events,
                                      i32 pivotMs, f32 factor) {
    if (clip >= document.clips.size())
        return {};
    const i64 end = ClipMs(document.clips[clip]);
    return RetimeEvents(document, clip, events, false, [&](u32 ms) {
        const f64 scaled = static_cast<f64>(pivotMs) + (static_cast<f64>(ms) - pivotMs) * factor;
        return static_cast<u32>(std::clamp<i64>(std::llround(scaled), 0, end));
    });
}

void RemoveEvents(wem::Document& document, u32 clip, std::span<const EventRef> events) {
    if (clip < document.clips.size())
        std::erase_if(document.clips[clip].events, [&](const wem::ClipEvent& event) { return Names(events, event); });
}

AnimEdit MoveEvents(wem::Document& document, u32 model, u32 clip, std::span<const EventRef> events,
                    i32 offsetMs) {
    if (!IsModelClip(document, model, clip) || events.empty() || offsetMs == 0)
        return {};
    const AnimCapture capture = CaptureClips(document, model, {clip});
    ShiftEvents(document, clip, events, offsetMs, false);
    return DiffClips(document, model, capture);
}

AnimEdit EraseEvents(wem::Document& document, u32 model, u32 clip, std::span<const EventRef> events) {
    if (!IsModelClip(document, model, clip) || events.empty())
        return {};
    const AnimCapture capture = CaptureClips(document, model, {clip});
    RemoveEvents(document, clip, events);
    return DiffClips(document, model, capture);
}

namespace {

wem::ClipEvent* FiringOf(wem::Document& document, u32 clip, const EventRef& event) {
    if (clip >= document.clips.size())
        return nullptr;
    for (wem::ClipEvent& firing : document.clips[clip].events)
        if (firing.node == event.node && Milliseconds(firing.time) == event.ms)
            return &firing;
    return nullptr;
}

} // namespace

std::optional<EventFields> EventFieldsOf(const wem::Document& document, u32 clip, const EventRef& event) {
    if (clip >= document.clips.size())
        return std::nullopt;
    const u32 model = document.clips[clip].model;
    for (const wem::ClipEvent& firing : document.clips[clip].events) {
        if (firing.node != event.node || Milliseconds(firing.time) != event.ms)
            continue;
        EventFields fields{firing.name, firing.option, firing.value, firing.extra};
        // A StarCraft II event object's keys fire what it says, as written.
        if (const wem::EventPayload* object = Sc2EventObject(document, model, firing.node)) {
            fields.name = object->sc2Event;
            fields.option = object->sc2Option;
        }
        return fields;
    }
    return std::nullopt;
}

const wem::EventPayload* Sc2EventObject(const wem::Document& document, u32 model, u32 node) {
    if (model >= document.models.size() || node >= document.models[model].nodes.size())
        return nullptr;
    const auto* object = std::get_if<wem::EventPayload>(&document.models[model].nodes.nodes[node].payload);
    return object && !object->sc2Event.empty() ? object : nullptr;
}

AnimEdit SetEventFields(wem::Document& document, u32 model, u32 clip, const EventRef& event,
                        const EventFields& fields) {
    if (!IsModelClip(document, model, clip) || !FiringOf(document, clip, event))
        return {};
    const AnimCapture capture = CaptureClips(document, model, {clip});
    wem::ClipEvent& firing = *FiringOf(document, clip, event);
    firing.name = fields.name;
    firing.option = fields.option;
    firing.value = fields.value;
    firing.extra = fields.extra;
    return DiffClips(document, model, capture);
}

} // namespace whiteout::flakes::edit
