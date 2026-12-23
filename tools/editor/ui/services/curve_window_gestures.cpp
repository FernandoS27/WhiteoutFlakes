// The Curve Editor window's selection and gestures: what the pointer did, turned
// into edits (curve_window.h).

#include "ui/services/curve_window.h"

#include "app/viewer_app.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/key_clipboard.h"
#include "edit/select_combine.h"
#include "edit/texture_set_view.h"
#include "edit/timeline_state.h"
#include "imgui_timeline.h"
#include "ui/game_names_ui.h"
#include "ui/services/curve_editor.h"
#include "ui/services/curve_tree.h"
#include "ui/services/curve_window_shared.h"
#include "ui/services/key_properties.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <optional>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;
namespace curves = tools::curves;

using tools::CurveGraphResult;
using curve_ui::kRadToDeg;
using curve_ui::Floats;
using curve_ui::QuatAt;

/// Pixels of horizontal drag that double a scale (§5.3).
constexpr f32 kScalePx = 200.0f;

bool IsTransform(const wem::TrackTarget& target) {
    return target.kind == wem::TrackTarget::Kind::Node &&
           (target.channel == wem::Channel::Translation || target.channel == wem::Channel::Rotation ||
            target.channel == wem::Channel::Scale);
}

} // namespace

bool CurveWindow::DotSelected(const DotRef& dot) const {
    const Shown& shown = shown_[dot.track];
    const edit::KeyRef key{shown.row.channel, shown.keyMs[dot.key]};
    for (const edit::CurveKeyRef& ref : selection_)
        if (ref.key == key && (ref.components & (1u << dot.component)))
            return true;
    return false;
}

void CurveWindow::SelectDot(const DotRef& dot, edit::SelectCombine combine) {
    const Shown& shown = shown_[dot.track];
    const edit::KeyRef key{shown.row.channel, shown.keyMs[dot.key]};
    const u8 bit = static_cast<u8>(1u << dot.component);
    combine = edit::SettledCombine(combine, DotSelected(dot));
    if (combine == edit::SelectCombine::Replace)
        ClearSelection();
    const bool remove = combine == edit::SelectCombine::Remove;
    for (edit::CurveKeyRef& ref : selection_) {
        if (ref.key != key)
            continue;
        ref.components = static_cast<u8>(remove ? ref.components & ~bit : ref.components | bit);
        std::erase_if(selection_, [](const edit::CurveKeyRef& r) { return r.components == 0; });
        return;
    }
    if (!remove)
        selection_.push_back({key, bit});
}

edit::EventRef CurveWindow::EventOf(u32 mark) const {
    const auto [track, index] = markRefs_[mark];
    return {shown_[track].row.target.node, shown_[track].eventMs[index]};
}

bool CurveWindow::MarkSelected(const edit::EventRef& event) const {
    return std::find(eventSelection_.begin(), eventSelection_.end(), event) != eventSelection_.end();
}

void CurveWindow::SelectMark(u32 mark, edit::SelectCombine combine) {
    const edit::EventRef event = EventOf(mark);
    if (combine == edit::SelectCombine::Replace)
        ClearSelection();
    edit::CombineKeys(eventSelection_, combine, {event});
}

void CurveWindow::PruneSelection(const edit::EditSession& session) {
    if (gesture_ != Gesture::None)
        return;
    const u32 clip = session.Timeline().clip;
    std::erase_if(selection_, [&](const edit::CurveKeyRef& ref) {
        if (!edit::HasKey(session.Document(), clip, ref))
            return true;
        return std::none_of(shown_.begin(), shown_.end(), [&](const Shown& shown) {
            return shown.state == Shown::State::Keyed && shown.row.channel == ref.key.channel;
        });
    });
    std::erase_if(eventSelection_, [&](const edit::EventRef& event) {
        if (!edit::HasEvent(session.Document(), clip, event))
            return true;
        return std::none_of(shown_.begin(), shown_.end(), [&](const Shown& shown) {
            return shown.events && shown.state == Shown::State::Keyed && shown.row.target.node == event.node;
        });
    });
}

void CurveWindow::SelectAll(edit::EditSession& session) {
    (void)session;
    ClearSelection();
    for (const Shown& shown : shown_) {
        if (shown.events && shown.state == Shown::State::Keyed)
            for (const u32 ms : shown.eventMs)
                eventSelection_.push_back({shown.row.target.node, ms});
        if (shown.state != Shown::State::Keyed || shown.row.channel == edit::kNoChannel)
            continue;
        u8 mask = 0;
        for (u32 c = 0; c < shown.components; ++c)
            if (ComponentShown(shown, c))
                mask |= static_cast<u8>(1u << c);
        for (const u32 ms : shown.keyMs)
            selection_.push_back({{shown.row.channel, ms}, mask});
    }
}

void CurveWindow::SelectKeysOf(edit::EditSession& session, const wem::TrackTarget& target) {
    (void)session;
    // A row the graph does not show yet: done once it does.
    if (std::none_of(shown_.begin(), shown_.end(),
                     [&](const Shown& shown) { return edit::SameTarget(shown.row.target, target); })) {
        pending_ = Pending::SelectKeys;
        pendingTarget_ = target;
        return;
    }
    ClearSelection();
    for (const Shown& shown : shown_) {
        if (!edit::SameTarget(shown.row.target, target) || shown.state != Shown::State::Keyed)
            continue;
        for (const u32 ms : shown.events ? shown.eventMs : std::vector<u32>{})
            eventSelection_.push_back({shown.row.target.node, ms});
        u8 mask = 0;
        for (u32 c = 0; c < shown.components; ++c)
            mask |= static_cast<u8>(1u << c);
        for (const u32 ms : shown.keyMs)
            selection_.push_back({{shown.row.channel, ms}, mask});
    }
}

u32 CurveWindow::Snapped(const edit::EditSession& session, f32 ms, bool invert) const {
    const edit::TimelineState& timeline = session.Timeline();
    return tools::timeline::SnapMs(ms, edit::SnapStepMs(timeline), edit::SnapOn(timeline) != invert);
}

void CurveWindow::HandleResult(edit::EditSession& session, const CurveGraphResult& result) {
    EditService& editor = ctx_.app.Edit();
    if (result.seek)
        editor.SeekTimeline(Snapped(session, result.seekMs, ImGui::GetIO().KeyCtrl));
    const auto dotOf = [&](i32 index) -> const DotRef* {
        return index >= 0 && static_cast<usize>(index) < dotRefs_.size() ? &dotRefs_[static_cast<usize>(index)]
                                                                         : nullptr;
    };
    const auto markOf = [&](i32 index) {
        return index >= 0 && static_cast<usize>(index) < markRefs_.size() ? index : -1;
    };
    // One rule for a click and a box (select_combine.h).
    const edit::SelectCombine click = edit::CombineOf(result.ctrl, result.shift, edit::SelectGesture::Click);
    if (const DotRef* dot = dotOf(result.clickedDot))
        SelectDot(*dot, click);
    if (const i32 mark = markOf(result.clickedMark); mark >= 0)
        SelectMark(static_cast<u32>(mark), click);
    if (result.clickedEmpty && click == edit::SelectCombine::Replace)
        ClearSelection();
    if (result.marqueeEnded) {
        edit::SelectCombine box = edit::CombineOf(result.ctrl, result.shift, edit::SelectGesture::Drag);
        if (box == edit::SelectCombine::Replace) {
            ClearSelection();
            box = edit::SelectCombine::Add;
        }
        if (result.marqueeLane0 >= 0) {
            const f32 m0 = std::min(result.marqueeMs0, result.marqueeMs1);
            const f32 m1 = std::max(result.marqueeMs0, result.marqueeMs1);
            for (usize m = 0; m < marks_.size(); ++m) {
                const i32 lane = static_cast<i32>(marks_[m].lane);
                if (!marks_[m].dimmed && marks_[m].ms >= m0 && marks_[m].ms <= m1 && lane >= result.marqueeLane0 &&
                    lane <= result.marqueeLane1)
                    SelectMark(static_cast<u32>(m), box);
            }
        }
        const f32 m0 = std::min(result.marqueeMs0, result.marqueeMs1);
        const f32 m1 = std::max(result.marqueeMs0, result.marqueeMs1);
        const f32 v0 = std::min(result.marqueeValue0, result.marqueeValue1);
        const f32 v1 = std::max(result.marqueeValue0, result.marqueeValue1);
        for (usize d = 0; d < dots_.size(); ++d)
            if (!dots_[d].dimmed && dots_[d].ms >= m0 && dots_[d].ms <= m1 && dots_[d].value >= v0 &&
                dots_[d].value <= v1)
                SelectDot(dotRefs_[d], box);
    }
    if (const DotRef* dot = dotOf(result.doubleClickedDot)) {
        const Shown& shown = shown_[dot->track];
        keyProperties_.Open({shown.row.channel, shown.keyMs[dot->key]});
    }
    if (result.rightClicked) {
        if (const DotRef* dot = dotOf(result.rightClickedDot); dot && !DotSelected(*dot))
            SelectDot(*dot, edit::SelectCombine::Replace);
        if (const i32 mark = markOf(result.rightClickedMark); mark >= 0 && !MarkSelected(EventOf(static_cast<u32>(mark))))
            SelectMark(static_cast<u32>(mark), edit::SelectCombine::Replace);
        openMenu_ = true;
    }

    if (result.cancelled) {
        EndGesture(session, false);
        return;
    }
    if (result.handleBegan && result.handle >= 0 && static_cast<usize>(result.handle) < handleRefs_.size())
        BeginHandle(session, handleRefs_[static_cast<usize>(result.handle)]);
    if (gesture_ == Gesture::Handle && result.handleDragging)
        UpdateHandle(session, result);
    if (result.handleEnded && gesture_ == Gesture::Handle)
        EndGesture(session, true);

    if (result.add && result.addLane >= 0)
        BeginAddEvent(session, result);
    else if (result.add)
        BeginAdd(session, result);
    if (result.moveBegan) {
        // A press on a dot or a mark outside the selection moves it alone.
        if (const DotRef* dot = dotOf(result.moveDot); dot && !DotSelected(*dot))
            SelectDot(*dot, edit::SelectCombine::Replace);
        if (const i32 mark = markOf(result.moveMark); mark >= 0 && !MarkSelected(EventOf(static_cast<u32>(mark))))
            SelectMark(static_cast<u32>(mark), edit::SelectCombine::Replace);
        BeginMove(session, result.copy);
    }
    if ((gesture_ == Gesture::Move || gesture_ == Gesture::Add) && result.moving)
        UpdateMove(session, result);
    if (result.moveEnded && (gesture_ == Gesture::Move || gesture_ == Gesture::Add))
        EndGesture(session, true);
}

std::vector<u32> CurveWindow::TransformNodes(const edit::EditSession& session,
                                             std::span<const edit::CurveKeyRef> refs) const {
    std::vector<u32> nodes;
    const wem::AnimChannelTable& table = session.Document().models[session.ModelIndex()].animChannels;
    for (const edit::CurveKeyRef& ref : refs) {
        const wem::AnimChannel* channel = table.find(ref.key.channel);
        if (channel && IsTransform(channel->target) &&
            std::find(nodes.begin(), nodes.end(), channel->target.node) == nodes.end())
            nodes.push_back(channel->target.node);
    }
    return nodes;
}

void CurveWindow::BeginMove(edit::EditSession& session, bool copy) {
    if ((selection_.empty() && eventSelection_.empty()) || gesture_ != Gesture::None)
        return;
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const u32 clip = session.Timeline().clip;
    EditService& editor = ctx_.app.Edit();
    if (editor.TimelinePlaying())
        editor.StopTimeline();
    // One ref per component: under Normalize each has its own scale (§4.8).
    dragRefs_.clear();
    dragNear_.clear();
    dragScale_.clear();
    for (const edit::CurveKeyRef& ref : selection_) {
        const Shown* shown = nullptr;
        u32 track = 0;
        for (u32 t = 0; t < shown_.size(); ++t)
            if (shown_[t].row.channel == ref.key.channel && shown_[t].state == Shown::State::Keyed)
                shown = &shown_[(track = t)];
        if (!shown || !shown->refusal.empty())
            continue;
        Vector3f near{};
        for (usize k = 0; k < shown->keyMs.size(); ++k)
            if (shown->keyMs[k] == ref.key.ms && k < shown->keyEuler.size())
                near = shown->keyEuler[k];
        for (u32 c = 0; c < 4; ++c) {
            if (!(ref.components & (1u << c)))
                continue;
            dragRefs_.push_back({ref.key, static_cast<u8>(1u << c)});
            dragNear_.push_back(near);
            const curves::Normal normal = NormalOf(track, c);
            dragScale_.push_back(static_cast<f32>(1.0 / normal.scale));
        }
    }
    // The events whose lanes take them.
    dragEvents_.clear();
    for (const edit::EventRef& event : eventSelection_)
        if (std::any_of(shown_.begin(), shown_.end(), [&](const Shown& shown) {
                return shown.events && shown.state == Shown::State::Keyed && shown.refusal.empty() &&
                       shown.row.target.node == event.node;
            }))
            dragEvents_.push_back(event);
    dragLanded_ = dragEvents_;
    if (dragRefs_.empty() && dragEvents_.empty())
        return;
    drag_ = edit::BeginKeyDrag(document, model, clip, !dragRefs_.empty());
    dragCopy_ = copy;
    dragChanged_ = false;
    dragOffset_ = 0;
    dragValue_ = 0.0f;
    dragFactor_ = 1.0f;
    gesture_ = Gesture::Move;
    const std::vector<u32> nodes = TransformNodes(session, dragRefs_);
    dragTransform_ = !nodes.empty();
    session.MarkWritten();
}

void CurveWindow::UpdateMove(edit::EditSession& session, const CurveGraphResult& result) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const edit::TimelineState& timeline = session.Timeline();
    const u32 clip = timeline.clip;
    if (!edit::IsModelClip(document, model, clip))
        return;
    const u32 duration = edit::ClipMs(document.clips[clip]);
    const std::vector<edit::KeyRef> keys = edit::KeysOf(dragRefs_);
    const f32 pxPerMs = static_cast<f32>((graph_.view.x1 - graph_.view.x0) /
                                         std::max(1e-6, graph_.view.t1 - graph_.view.t0));
    const bool add = gesture_ == Gesture::Add;
    const Tool tool = add ? Tool::Move : toolMode_;
    // An added key is pulled to its value, an added event along in time.
    const MoveMode mode = add ? (dragRefs_.empty() ? MoveMode::Time : MoveMode::Value) : moveMode_;

    i32 offset = 0;
    f32 value = 0.0f;
    f32 factor = 1.0f;
    if (tool == Tool::Move) {
        if (mode != MoveMode::Value && (!keys.empty() || !dragEvents_.empty())) {
            u32 earliest = ~0u;
            u32 latest = 0;
            for (const edit::KeyRef& key : keys) {
                earliest = std::min(earliest, key.ms);
                latest = std::max(latest, key.ms);
            }
            for (const edit::EventRef& event : dragEvents_) {
                earliest = std::min(earliest, event.ms);
                latest = std::max(latest, event.ms);
            }
            offset = tools::timeline::MoveOffsetMs(result.moveMs, edit::SnapStepMs(timeline),
                                                   edit::SnapOn(timeline) != result.invertSnap, earliest, latest,
                                                   duration, earliest);
        }
        if (mode != MoveMode::Time)
            value = result.moveValue;
    } else {
        factor = 1.0f + result.moveMs * pxPerMs / kScalePx;
        if (tool == Tool::ScaleTime)
            factor = std::max(0.0f, factor);
    }
    if (offset == dragOffset_ && value == dragValue_ && factor == dragFactor_)
        return;
    dragOffset_ = offset;
    dragValue_ = value;
    dragFactor_ = factor;
    dragChanged_ = offset != 0 || value != 0.0f || factor != 1.0f || add;

    // Each frame writes over the press's state (ANIM §5.4).
    if (add)
        document.clips[drag_.clip] = drag_.base;
    else
        edit::ResetKeyDrag(document, model, drag_);
    if (tool == Tool::ScaleTime) {
        edit::ScaleKeyTimes(document, model, clip, keys, static_cast<i32>(timeline.ms), factor);
    } else if (tool == Tool::ScaleValues) {
        edit::ScaleKeyValues(document, model, clip, dragRefs_, factor);
    } else {
        if (offset != 0 || dragCopy_)
            edit::ShiftKeys(document, model, clip, keys, offset, dragCopy_);
        if (value != 0.0f) {
            // The keys where the shift put them, each component by its own
            // scale's worth of the pointer's travel.
            std::vector<edit::CurveKeyRef> moved = dragRefs_;
            for (edit::CurveKeyRef& ref : moved)
                ref.key.ms = static_cast<u32>(static_cast<i64>(ref.key.ms) + offset);
            std::vector<f32> deltas(moved.size());
            for (usize r = 0; r < moved.size(); ++r)
                deltas[r] = value * dragScale_[r];
            edit::OffsetKeyValues(document, model, clip, moved, deltas, dragNear_);
        }
    }
    // The events along in time; a value moves none of them.
    if (tool == Tool::ScaleTime)
        dragLanded_ = edit::ScaleEventTimes(document, clip, dragEvents_, static_cast<i32>(timeline.ms), factor);
    else if (tool == Tool::Move && (offset != 0 || dragCopy_))
        dragLanded_ = edit::ShiftEvents(document, clip, dragEvents_, offset, dragCopy_);
    else
        dragLanded_ = dragEvents_;
    session.MarkWritten();
}

void CurveWindow::BeginHandle(edit::EditSession& session, const HandleRef& handle) {
    if (gesture_ != Gesture::None || handle.track >= shown_.size())
        return;
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const u32 clip = session.Timeline().clip;
    const Shown& shown = shown_[handle.track];
    const edit::KeyRef key{shown.row.channel, shown.keyMs[handle.key]};
    EditService& editor = ctx_.app.Edit();
    if (editor.TimelinePlaying())
        editor.StopTimeline();
    drag_ = edit::BeginKeyDrag(document, model, clip);
    // The first edit detaches the animation (ANIM §1.5): the spans are read
    // after it, as the write will see them.
    const std::optional<edit::KeyView> view = edit::ReadKey(document, model, clip, key);
    const wem::SubTrack* track = edit::FindSubTrack(document.clips[clip], key.channel);
    if (!view || !track || view->in.size() != view->value.size()) {
        edit::CancelKeyDrag(document, model, drag_);
        return;
    }
    const std::vector<u32> times = edit::KeyTimes(document, clip, key.channel);
    const auto at = std::find(times.begin(), times.end(), key.ms);
    const u32 duration = edit::ClipMs(document.clips[clip]);
    const f32 wrap = times.empty() ? 1.0f : static_cast<f32>(duration - times.back() + times.front()) / 1000.0f;
    f32 before = wrap;
    f32 after = wrap;
    if (at != times.end()) {
        if (at != times.begin())
            before = static_cast<f32>(*at - *(at - 1)) / 1000.0f;
        if (at + 1 != times.end())
            after = static_cast<f32>(*(at + 1) - *at) / 1000.0f;
    }
    dragSpanIn_ = before > 0.0f ? before : after;
    dragSpanOut_ = after > 0.0f ? after : before;
    dragHandle_ = handle;
    dragInterp_ = track->interp;
    dragValueAt_ = Floats(shown.row.type, view->value.data())[handle.component];
    dragIn_ = Floats(shown.row.type, view->in.data())[handle.component];
    dragOut_ = Floats(shown.row.type, view->out.data())[handle.component];
    dragRefs_ = {{key, static_cast<u8>(1u << handle.component)}};
    dragChanged_ = false;
    gesture_ = Gesture::Handle;
    const std::vector<u32> nodes = TransformNodes(session, dragRefs_);
    dragTransform_ = !nodes.empty();
    session.MarkWritten();
}

void CurveWindow::UpdateHandle(edit::EditSession& session, const CurveGraphResult& result) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const u32 clip = session.Timeline().clip;
    const curves::Normal normal = NormalOf(dragHandle_.track, dragHandle_.component);
    const f32 h = static_cast<f32>(curves::FromNormal(normal, result.handleValue));
    const edit::HandleSide side = dragHandle_.side;
    const bool out = side == edit::HandleSide::Out;
    const f32 moved = edit::TangentFromHandle(dragInterp_, side, dragValueAt_, h);
    // Unified by default: the other side takes the same slope; Shift at the
    // press breaks them (§5.4).
    const f32 other = result.broken ? (out ? dragIn_ : dragOut_)
                                    : edit::MirroredTangent(dragInterp_, side, dragValueAt_, moved,
                                                            out ? dragSpanOut_ : dragSpanIn_,
                                                            out ? dragSpanIn_ : dragSpanOut_);
    edit::ResetKeyDrag(document, model, drag_);
    edit::WriteKeyComponentTangents(document, model, clip, dragRefs_.front().key, dragHandle_.component,
                                    out ? other : moved, out ? moved : other);
    dragChanged_ = true;
    session.MarkWritten();
}

void CurveWindow::BeginAdd(edit::EditSession& session, const CurveGraphResult& result) {
    if (gesture_ != Gesture::None)
        return;
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const u32 clip = session.Timeline().clip;
    if (!edit::IsModelClip(document, model, clip) || ctx_.app.Edit().TimelinePlaying())
        return;
    // Which track and component was clicked: a curve, or a rest line.
    u32 track = ~0u;
    u32 component = 0;
    if (result.addLine >= 0 && static_cast<usize>(result.addLine) < lineRefs_.size()) {
        track = lineRefs_[static_cast<usize>(result.addLine)].first;
        component = lineRefs_[static_cast<usize>(result.addLine)].second;
    } else if (result.addRest >= 0 && static_cast<usize>(result.addRest) < restRefs_.size()) {
        track = restRefs_[static_cast<usize>(result.addRest)].first;
        component = restRefs_[static_cast<usize>(result.addRest)].second;
    }
    if (track >= shown_.size() || !shown_[track].refusal.empty())
        return;
    const Shown& shown = shown_[track];
    const u32 duration = edit::ClipMs(document.clips[clip]);
    const u32 ms = std::min(Snapped(session, result.addMs, ImGui::GetIO().KeyCtrl), duration);
    const edit::TrackRow row = shown.row;

    // The value on the curve there, which the key keeps (§5.5), or the rest.
    const wem::AnimChannel* channel =
        row.channel != edit::kNoChannel ? document.models[model].animChannels.find(row.channel) : nullptr;
    std::vector<u8> value = channel ? edit::RestValue(document, model, *channel) : edit::RestValue(document, model, row);
    const std::vector<u8> rest = value;
    const wem::SubTrack* sub = channel ? edit::FindSubTrack(document.clips[clip], channel->id) : nullptr;
    const bool onCurve = shown.state == Shown::State::Keyed && sub;
    if (onCurve) {
        const i32 at[] = {static_cast<i32>(ms)};
        value = edit::SampleSubTrackBatch(document.clips[clip], *sub, row.type, at, rest,
                                          edit::HeldByRenderer(document, model, *channel), /*holdEnd=*/true);
    }
    Vector3f near{};
    if (shown.rotation && value.size() == sizeof(Quaternion)) {
        near = edit::EulerOf(QuatAt(value.data())) * kRadToDeg;
        // Nearest the curve as drawn, so the pulled angle is the one seen. All
        // three components are read at one index, so the shortest bounds it.
        usize length = shown.points[0].size();
        for (u32 c = 1; c < 3; ++c)
            length = std::min(length, shown.points[c].size());
        for (usize i = 0; i < length; ++i) {
            if (static_cast<u32>(shown.points[0][i].x) < ms)
                continue;
            near = edit::UnwrapEuler(Vector3f{shown.points[0][i].y, shown.points[1][i].y, shown.points[2][i].y},
                                     QuatAt(value.data()));
            break;
        }
    }

    // Every clip the write may touch, before it (§7.2), and the added key as
    // the base a drag after it writes over.
    drag_ = {};
    drag_.before = edit::CaptureClips(document, model, edit::ClipsForTrack(document, model, clip, row.target, row.type));
    edit::WriteTrackKey(document, model, clip, row.target, row.type, ms, value, rest, onCurve,
                        session.Timeline().container);
    drag_.clip = clip;
    drag_.base = document.clips[clip];
    const wem::AnimChannel* made = edit::FindChannel(document.models[model], row.target);
    if (!made) {
        edit::Undo(document, edit::DiffClips(document, model, drag_.before), model);
        return;
    }
    selection_ = {{{made->id, ms}, static_cast<u8>(1u << component)}};
    selectionClip_ = clip;
    dragRefs_ = selection_;
    dragNear_ = {near};
    dragScale_ = {static_cast<f32>(1.0 / NormalOf(track, component).scale)};
    dragCopy_ = false;
    dragOffset_ = 0;
    dragValue_ = 0.0f;
    dragFactor_ = 1.0f;
    dragChanged_ = true;
    gesture_ = Gesture::Add;
    const std::vector<u32> nodes = TransformNodes(session, dragRefs_);
    dragTransform_ = !nodes.empty();
    session.MarkWritten();
}

void CurveWindow::BeginAddEvent(edit::EditSession& session, const CurveGraphResult& result) {
    if (gesture_ != Gesture::None || result.addLane < 0 || static_cast<usize>(result.addLane) >= laneTracks_.size())
        return;
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const u32 clip = session.Timeline().clip;
    if (!edit::IsModelClip(document, model, clip) || ctx_.app.Edit().TimelinePlaying())
        return;
    const Shown& shown = shown_[laneTracks_[static_cast<usize>(result.addLane)]];
    if (!shown.refusal.empty())
        return;
    const u32 ms = std::min(Snapped(session, result.addMs, ImGui::GetIO().KeyCtrl), edit::ClipMs(document.clips[clip]));
    const edit::EventRef event{shown.row.target.node, ms};
    ClearSelection();
    selectionClip_ = clip;
    eventSelection_ = {event};
    if (edit::HasEvent(document, clip, event))
        return;
    // The event added, and the clip with it the base a drag writes over; the
    // entry is the release's diff.
    drag_ = {};
    drag_.clip = clip;
    drag_.before = edit::CaptureClips(document, model, {clip});
    edit::AddEvent(document, model, clip, event.node, event.ms);
    drag_.base = document.clips[clip];
    dragRefs_.clear();
    dragNear_.clear();
    dragScale_.clear();
    dragEvents_ = eventSelection_;
    dragLanded_ = dragEvents_;
    dragCopy_ = false;
    dragOffset_ = 0;
    dragValue_ = 0.0f;
    dragFactor_ = 1.0f;
    dragChanged_ = true;
    dragTransform_ = false;
    gesture_ = Gesture::Add;
    session.MarkWritten();
}

void CurveWindow::EndGesture(edit::EditSession& session, bool keep) {
    if (gesture_ == Gesture::None)
        return;
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const Gesture gesture = gesture_;
    gesture_ = Gesture::None;
    if (keep && dragChanged_) {
        edit::AnimEdit edit = edit::DiffClips(document, model, drag_.before);
        std::vector<edit::KeyMove> moves;
        if (gesture == Gesture::Move && toolMode_ == Tool::Move && dragOffset_ != 0)
            moves = edit::MovesOf(edit::KeysOf(dragRefs_), dragOffset_);
        else if (gesture == Gesture::Move && toolMode_ == Tool::ScaleTime) {
            // The moves the scale made, for the selection to follow.
            const edit::TimelineState& timeline = session.Timeline();
            for (const edit::KeyRef& key : edit::KeysOf(dragRefs_)) {
                const f64 scaled = static_cast<f64>(timeline.ms) +
                                   (static_cast<f64>(key.ms) - timeline.ms) * static_cast<f64>(dragFactor_);
                const u32 duration = edit::ClipMs(document.clips[drag_.clip]);
                moves.push_back({key.channel, key.ms,
                                 static_cast<u32>(std::clamp<i64>(std::llround(scaled), 0, duration))});
            }
        }
        if (!edit.empty())
            edit.moved = moves;
        session.Commit(std::move(edit));
        if (!moves.empty() && !dragCopy_)
            edit::FollowMoves(selection_, moves, true);
        if (!dragCopy_ && !dragEvents_.empty())
            eventSelection_ = dragLanded_;
    } else {
        // Everything since the press put back, the added key and its hold
        // keys included.
        edit::Undo(document, edit::DiffClips(document, model, drag_.before), model);
        if (gesture == Gesture::Add)
            ClearSelection();
    }
    session.MarkWritten();
    drag_ = {};
    dragRefs_.clear();
    dragNear_.clear();
    dragScale_.clear();
    dragEvents_.clear();
    dragLanded_.clear();
    dragTransform_ = false;
}

void CurveWindow::EraseSelected(edit::EditSession& session) {
    if (gesture_ != Gesture::None || (selection_.empty() && eventSelection_.empty()) ||
        ctx_.app.Edit().TimelinePlaying())
        return;
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const u32 clip = session.Timeline().clip;
    // Whole keys: a key is atomic (§5.6).
    const std::vector<edit::KeyRef> keys = edit::KeysOf(selection_);
    if (eventSelection_.empty()) {
        session.Commit(edit::EraseKeys(document, model, clip, keys));
    } else if (keys.empty()) {
        session.Commit(edit::EraseEvents(document, model, clip, eventSelection_));
    } else {
        // Both as one entry. The keys' erase can key the other animations
        // (CURVE §7.2), so every clip of the model is captured.
        const edit::TimelineClips all = edit::ListTimelineClips(document, model);
        std::vector<u32> clips = all.animations;
        clips.insert(clips.end(), all.globalLoops.begin(), all.globalLoops.end());
        const edit::AnimCapture capture = edit::CaptureClips(document, model, clips);
        edit::EraseKeys(document, model, clip, keys);
        edit::RemoveEvents(document, clip, eventSelection_);
        session.Commit(edit::DiffClips(document, model, capture));
    }
    ClearSelection();
}

void CurveWindow::CopySelected(const edit::EditSession& session) {
    edit::KeyClipboard copied =
        edit::CopyKeysToClipboard(session.Document(), session.ModelIndex(), session.Timeline().clip,
                                  edit::KeysOf(selection_), eventSelection_, session.Serial());
    if (!copied.empty())
        edit::SharedKeyClipboard() = std::move(copied);
}

void CurveWindow::BeginField(edit::EditSession& session) {
    if (field_)
        return;
    field_ = true;
    fieldCapture_ = edit::CaptureClips(session.Document(), session.ModelIndex(), {session.Timeline().clip});
}

void CurveWindow::EndField(edit::EditSession& session) {
    if (!field_)
        return;
    field_ = false;
    session.Commit(edit::DiffClips(session.Document(), session.ModelIndex(), fieldCapture_));
    fieldCapture_ = {};
}

} // namespace whiteout::flakes
