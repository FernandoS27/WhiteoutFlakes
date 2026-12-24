// The Animations timeline's dope sheet (EDIT_MODE_ANIMATION_NEXT_PLAN.md T3): the
// rows, their keys and the drag that moves them.

#include "ui/workspaces/animations/animation_timeline.h"

#include "app/viewer_app.h"
#include "edit/anim_curve_keys.h"
#include "edit/anim_events.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/key_clipboard.h"
#include "edit/select_combine.h"
#include "edit/timeline_state.h"
#include "edit/tvanim.h"
#include "imgui_ribbon.h"
#include "imgui_timeline.h"
#include "localization.h"
#include "ui/hotkeys.h"
#include "ui/pick_lists.h"
#include "ui/services/animation_manager.h"
#include "ui/services/key_properties.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"
#include "ui/workspaces/animations/animation_timeline_shared.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <span>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

using timeline_ui::TimeText;

} // namespace

// ---- The dope sheet (EDIT_MODE_ANIMATION_NEXT_PLAN.md T3) ----------------------

namespace {

/// The lane colour a track's keys take: its transform kind's, or none.
u8 KindOfChannel(const wem::Model& model, u32 channel) {
    const wem::AnimChannel* found = model.animChannels.find(channel);
    if (!found || found->target.kind != wem::TrackTarget::Kind::Node)
        return 0;
    switch (found->target.channel) {
    case wem::Channel::Translation:
        return edit::kTrsTranslation;
    case wem::Channel::Rotation:
        return edit::kTrsRotation;
    case wem::Channel::Scale:
        return edit::kTrsScale;
    default:
        return 0;
    }
}

} // namespace

void AnimationTimeline::BuildResize(edit::EditSession& session, ImVec2 at, f32 width, f32 keysHeight,
                                    f32 rowHeight) {
    edit::TimelineState& timeline = session.Timeline();
    ImGui::SetCursorScreenPos(at);
    ImGui::InvisibleButton("##dopeedge", ImVec2(width, 4.0f));
    const bool hovered = ImGui::IsItemHovered();
    if (hovered || ImGui::IsItemActive())
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
    if (hovered && !ImGui::IsItemActive())
        ui::Tooltip(i18n::tr("dope.edge.tip"));
    const f32 y = ImGui::GetIO().MousePos.y;
    const ui::DopeStripRows dope = ui::DopeStripHeights(ctx_.app);
    if (ImGui::IsItemActivated()) {
        resizing_ = true;
        resizeFromY_ = y;
        resizeFromHeight_ = dope.rows == 0 ? keysHeight : rowHeight * static_cast<f32>(dope.rows);
    }
    if (resizing_ && ImGui::IsItemActive() && rowHeight > 0.0f) {
        // Below two rows the sheet is the bar again.
        const i32 rows = static_cast<i32>(std::lround((resizeFromHeight_ + resizeFromY_ - y) / rowHeight));
        timeline.rows = rows < 2 ? 0u : static_cast<u32>(std::min<i32>(rows, static_cast<i32>(edit::kMaxDopeRows)));
    } else if (resizing_) {
        resizing_ = false;
        ctx_.MarkSettingsDirty();
    }
    if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        timeline.rows = 0;
        ctx_.MarkSettingsDirty();
    }
}

void AnimationTimeline::RefreshDope(const edit::EditSession& session) {
    const edit::TimelineState& timeline = session.Timeline();
    // The rows' nodes: the selection, or what a name's click kept.
    const std::vector<u32>& selected = session.Selection().Nodes();
    if (!dopeHeldFor_.empty() && dopeHeldFor_ != selected) {
        dopeHeld_.clear();
        dopeHeldFor_.clear();
    }
    const std::vector<u32>& nodes = dopeHeldFor_.empty() ? selected : dopeHeld_;
    if (dopeSession_ == &session && dopeGeneration_ == session.Generation() && dopeClip_ == timeline.clip &&
        dopeNodes_ == nodes && dopeOpenBuilt_ == dopeOpen_ && dopeFilter_ == timeline.filter)
        return;
    if (dopeSession_ != &session)
        dopeOpen_.clear();
    // An undo or another clip can take a selected event away.
    if (dopeSession_ != &session || dopeClip_ != timeline.clip)
        dopeEvents_.clear();
    else if (!keyMoving_ && !keyScaling_)
        std::erase_if(dopeEvents_, [&](const edit::EventRef& event) {
            return !edit::HasEvent(session.Document(), timeline.clip, event);
        });
    dopeSession_ = &session;
    dopeGeneration_ = session.Generation();
    dopeClip_ = timeline.clip;
    dopeNodes_ = nodes;
    dopeOpenBuilt_ = dopeOpen_;
    dopeFilter_ = timeline.filter;
    dopeRows_ = edit::DopeRowsOf(session.Document(), session.ModelIndex(), timeline.clip, nodes, dopeOpen_,
                                 timeline.filter);
    dopeTimes_.clear();
    for (const edit::DopeRow& row : dopeRows_)
        dopeTimes_.push_back(edit::RowKeyTimes(session.Document(), timeline.clip, row));
}

void AnimationTimeline::BuildDope(edit::EditSession& session, ImVec2 at, ImVec2 size, f32 rowHeight, u32 durationMs,
                                  const tools::TrackBarStyle& barStyle) {
    edit::TimelineState& timeline = session.Timeline();
    const wem::Model& shape = session.Document().models[session.ModelIndex()];
    if (keyScaling_ && hotkeys::Pressed(hotkeys::Hotkey::Cancel)) {
        tools::ResetTrackBar();
        EndKeyScale(session, false);
    }
    RefreshDope(session);
    const f32 ruler = barStyle.rulerHeight;
    const f32 names = std::floor(std::min(f32{ui::kDopeNamesWidth}, size.x * 0.3f));
    const i32 count = static_cast<i32>(dopeRows_.size());
    const i32 shown = std::max(1, static_cast<i32>((size.y - ruler) / std::max(rowHeight, 1.0f)));
    dopeFirst_ = std::clamp(dopeFirst_, 0, std::max(0, count - shown));

    // The marks of the rows on screen: selected where any of the row's keys
    // there is, or, while a move is in flight, where they have gone.
    std::vector<edit::KeyRef> chosen;
    if (keyMoving_) {
        for (const edit::KeyRef& key : keyMoveKeys_)
            chosen.push_back({key.channel, static_cast<u32>(std::max<i64>(0, static_cast<i64>(key.ms) + keyMoveOffset_))});
    } else {
        chosen = timeline.keys;
    }
    std::sort(chosen.begin(), chosen.end());
    std::vector<edit::EventRef> chosenEvents = keyMoving_ || keyScaling_ ? eventsLanded_ : dopeEvents_;
    std::sort(chosenEvents.begin(), chosenEvents.end());
    std::vector<std::vector<tools::TimelineColumn>> marks(static_cast<usize>(count));
    std::vector<std::span<const tools::TimelineColumn>> spans(static_cast<usize>(count));
    for (i32 r = dopeFirst_; r < count && r < dopeFirst_ + shown + 1; ++r) {
        const edit::DopeRow& row = dopeRows_[static_cast<usize>(r)];
        const u8 kind = row.kind == edit::DopeRow::Kind::Track ? KindOfChannel(shape, row.channels.front()) : 0;
        std::vector<tools::TimelineColumn>& out = marks[static_cast<usize>(r)];
        for (const u32 ms : dopeTimes_[static_cast<usize>(r)]) {
            const bool selected = std::any_of(row.channels.begin(), row.channels.end(),
                                              [&](u32 channel) {
                                                  return std::binary_search(chosen.begin(), chosen.end(),
                                                                            edit::KeyRef{channel, ms});
                                              }) ||
                                  std::any_of(row.events.begin(), row.events.end(), [&](u32 node) {
                                      return std::binary_search(chosenEvents.begin(), chosenEvents.end(),
                                                                edit::EventRef{node, ms});
                                  });
            out.push_back({ms, kind, selected,
                           keyMoving_ && std::binary_search(overwritten_.begin(), overwritten_.end(), ms)});
        }
        spans[static_cast<usize>(r)] = out;
    }

    tools::KeyRowsStyle style;
    style.bar = barStyle;
    style.rowHeight = rowHeight;
    style.firstRow = dopeFirst_;
    u32 from = std::numeric_limits<u32>::max(), to = 0;
    for (const edit::KeyRef& key : keyScaling_ ? keyScaleKeys_ : timeline.keys) {
        from = std::min(from, key.ms);
        to = std::max(to, key.ms);
    }
    for (const edit::EventRef& event : keyScaling_ ? eventsCarried_ : dopeEvents_) {
        from = std::min(from, event.ms);
        to = std::max(to, event.ms);
    }
    style.scalable = !keyMoving_ && from < to;
    style.selectionFromMs = from;
    style.selectionToMs = to;

    BuildDopeNames(session, at, ImVec2(names, size.y), ruler, rowHeight);
    ImGui::SetCursorScreenPos(ImVec2(at.x + names, at.y));
    if (!style.bar.view.Whole())
        ImGui::SetNextItemAllowOverlap();
    const tools::KeyRowsResult sheet =
        tools::KeyRows("##dopesheet", timeline.ms, durationMs, spans, style, ImVec2(size.x - names, size.y));
    barMin_ = ImGui::GetItemRectMin();
    barMax_ = ImGui::GetItemRectMax();
    barDurationMs_ = durationMs;
    ApplyRuler(session, sheet.bar, durationMs);
    HandleDope(session, sheet, durationMs);
    BuildFit(session, ruler);
    BuildSaid(session, ruler);
    if (sheet.scrollRows != 0)
        dopeFirst_ = std::clamp(dopeFirst_ + sheet.scrollRows, 0, std::max(0, count - shown));

    const u32 fps = edit::FramesPerSecond(timeline.scale);
    if (keyMoving_) {
        MoveTip(fps);
    } else if (keyScaling_) {
        ImGui::SetTooltip("%s x%.2f", i18n::tr("dope.scale"), static_cast<double>(keyScaleFactor_));
    } else if (sheet.hoveredRow >= 0 && sheet.bar.hoveredColumn >= 0 && !sheet.bar.marquee &&
               !ImGui::IsPopupOpen("##keymenu") && static_cast<usize>(sheet.hoveredRow) < dopeRows_.size()) {
        const edit::DopeRow& row = dopeRows_[static_cast<usize>(sheet.hoveredRow)];
        const std::vector<u32>& times = dopeTimes_[static_cast<usize>(sheet.hoveredRow)];
        if (static_cast<usize>(sheet.bar.hoveredColumn) < times.size()) {
            const u32 ms = times[static_cast<usize>(sheet.bar.hoveredColumn)];
            ImGui::BeginTooltip();
            if (fps != 0)
                ImGui::Text(i18n::tr("timeline.frame_at"), TimeText(ms, fps).c_str());
            else
                ImGui::Text("%.3f s", static_cast<double>(ms) / 1000.0);
            char line[96];
            const std::span<const u32> at(&ms, 1);
            std::snprintf(line, sizeof(line), i18n::tr("dope.keys_here"),
                          static_cast<int>(edit::RowKeysAt(session.Document(), timeline.clip, row, at).size() +
                                           edit::RowEventsAt(session.Document(), timeline.clip, row, at).size()));
            ImGui::TextUnformatted(line);
            ImGui::EndTooltip();
        }
    }
}

void AnimationTimeline::HandleDope(edit::EditSession& session, const tools::KeyRowsResult& sheet, u32 durationMs) {
    edit::TimelineState& timeline = session.Timeline();
    const wem::Document& document = session.Document();
    const tools::TrackBarResult& bar = sheet.bar;
    // What a row holds at a column: its keys, and its events.
    struct Picked {
        std::vector<edit::KeyRef> keys;
        std::vector<edit::EventRef> events;
        bool Empty() const { return keys.empty() && events.empty(); }
    };
    const auto pickedAt = [&](i32 row, i32 column) -> Picked {
        if (row < 0 || static_cast<usize>(row) >= dopeRows_.size() || column < 0 ||
            static_cast<usize>(column) >= dopeTimes_[static_cast<usize>(row)].size())
            return {};
        const u32 ms = dopeTimes_[static_cast<usize>(row)][static_cast<usize>(column)];
        const edit::DopeRow& at = dopeRows_[static_cast<usize>(row)];
        const std::span<const u32> times(&ms, 1);
        return {edit::RowKeysAt(document, timeline.clip, at, times),
                edit::RowEventsAt(document, timeline.clip, at, times)};
    };
    const auto boxed = [&](u32 first, u32 last, f32 fromMs, f32 toMs) -> Picked {
        return {edit::KeysInBox(document, timeline.clip, dopeRows_, first, last, fromMs, toMs),
                edit::EventsInBox(document, timeline.clip, dopeRows_, first, last, fromMs, toMs)};
    };
    const auto selected = [&](const edit::KeyRef& key) {
        return std::binary_search(timeline.keys.begin(), timeline.keys.end(), key);
    };
    const auto eventSelected = [&](const edit::EventRef& event) {
        return std::binary_search(dopeEvents_.begin(), dopeEvents_.end(), event);
    };
    // The keys and the events are one catch: a toggle takes them out only when
    // it holds all of both.
    const auto take = [&](edit::SelectCombine combine, const Picked& picked) {
        combine = edit::SettledCombine(combine, !picked.Empty() &&
                                                    std::all_of(picked.keys.begin(), picked.keys.end(), selected) &&
                                                    std::all_of(picked.events.begin(), picked.events.end(), eventSelected));
        edit::CombineKeys(timeline.keys, combine, picked.keys);
        edit::CombineKeys(dopeEvents_, combine, picked.events);
    };
    std::sort(timeline.keys.begin(), timeline.keys.end());
    std::sort(dopeEvents_.begin(), dopeEvents_.end());

    // A click takes a row's keys at a time; Shift adds the row's keys from the
    // last click's time to this one's.
    if (bar.clickedColumn >= 0 && sheet.clickedRow >= 0 && static_cast<usize>(sheet.clickedRow) < dopeTimes_.size() &&
        static_cast<usize>(bar.clickedColumn) < dopeTimes_[static_cast<usize>(sheet.clickedRow)].size()) {
        const u32 ms = dopeTimes_[static_cast<usize>(sheet.clickedRow)][static_cast<usize>(bar.clickedColumn)];
        const edit::SelectCombine combine = edit::CombineOf(bar.ctrl, bar.shift, edit::SelectGesture::Click);
        const bool run = combine == edit::SelectCombine::Add && hasAnchor_;
        const u32 row = static_cast<u32>(sheet.clickedRow);
        take(combine, run ? boxed(row, row, static_cast<f32>(std::min(anchorMs_, ms)),
                                  static_cast<f32>(std::max(anchorMs_, ms)))
                          : pickedAt(sheet.clickedRow, bar.clickedColumn));
        if (!run) {
            anchorMs_ = ms;
            hasAnchor_ = true;
        }
    }
    if (bar.clickedEmpty && !bar.ctrl && !bar.shift) {
        take(edit::SelectCombine::Replace, {});
        hasAnchor_ = false;
    }
    // The marquee: the keys of every row it crosses, in its time.
    if (bar.marqueeEnded && sheet.marqueeRows.first <= sheet.marqueeRows.last) {
        take(edit::CombineOf(bar.ctrl, bar.shift, edit::SelectGesture::Drag),
             boxed(static_cast<u32>(sheet.marqueeRows.first), static_cast<u32>(sheet.marqueeRows.last),
                   bar.marqueeFromMs, bar.marqueeToMs));
    }
    if (bar.doubleClickedColumn >= 0)
        if (const Picked picked = pickedAt(sheet.doubleClickedRow, bar.doubleClickedColumn); !picked.keys.empty())
            keyProperties_.Open(picked.keys.front());
    // A right-click takes the row's keys there first, when none was selected,
    // and the menu acts on them.
    if (bar.rightClicked) {
        const Picked picked = pickedAt(sheet.rightClickedRow, bar.rightClickedColumn);
        menuKeys_ = picked.keys;
        menuEvents_ = picked.events;
        menuOnColumn_ = !picked.Empty();
        menuFromSheet_ = true;
        if (menuOnColumn_) {
            menuMs_ = !picked.keys.empty() ? picked.keys.front().ms : picked.events.front().ms;
            if (std::none_of(picked.keys.begin(), picked.keys.end(), selected) &&
                std::none_of(picked.events.begin(), picked.events.end(), eventSelected)) {
                take(edit::SelectCombine::Replace, picked);
                anchorMs_ = menuMs_;
                hasAnchor_ = true;
            }
        }
        openMenu_ = true;
    }

    // A move, as the bar's: the selection, whatever rows it is in.
    if (bar.moveBegan) {
        const std::vector<u32>* times = sheet.moveRow >= 0 && static_cast<usize>(sheet.moveRow) < dopeTimes_.size()
                                            ? &dopeTimes_[static_cast<usize>(sheet.moveRow)]
                                            : nullptr;
        BeginKeyMove(session, bar.copy,
                     times && bar.moveColumn >= 0 && static_cast<usize>(bar.moveColumn) < times->size()
                         ? (*times)[static_cast<usize>(bar.moveColumn)]
                         : 0);
    }
    if (bar.moving && keyMoving_)
        UpdateKeyMove(session, bar, durationMs);
    if (bar.moveEnded)
        EndKeyMove(session, true);

    // A scale (D5): the selection's times about the end not in hand, each
    // frame on the press's state, one entry on the release.
    if (sheet.scaleBegan && (!timeline.keys.empty() || !dopeEvents_.empty())) {
        EditService& editor = ctx_.app.Edit();
        if (editor.TimelinePlaying())
            editor.StopTimeline();
        keyScale_ = edit::BeginKeyDrag(session.Document(), session.ModelIndex(), timeline.clip, !timeline.keys.empty());
        keyScaleKeys_ = timeline.keys;
        keyScaleMoves_.clear();
        keyScaleFactor_ = 1.0f;
        eventsCarried_ = dopeEvents_;
        eventsLanded_ = dopeEvents_;
        keyScaling_ = true;
        session.MarkWritten();
    }
    if (sheet.scaling && keyScaling_ && sheet.scaleFactor != keyScaleFactor_) {
        keyScaleFactor_ = sheet.scaleFactor;
        edit::ResetKeyDrag(session.Document(), session.ModelIndex(), keyScale_);
        keyScaleMoves_ = edit::ScaleKeyTimes(session.Document(), session.ModelIndex(), timeline.clip, keyScaleKeys_,
                                             static_cast<i32>(sheet.scalePivotMs), keyScaleFactor_);
        eventsLanded_ = edit::ScaleEventTimes(session.Document(), timeline.clip, eventsCarried_,
                                              static_cast<i32>(sheet.scalePivotMs), keyScaleFactor_);
        session.MarkWritten();
    }
    if (sheet.scaleEnded)
        EndKeyScale(session, true);
}

void AnimationTimeline::EndKeyScale(edit::EditSession& session, bool keep) {
    if (!keyScaling_)
        return;
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    if (keep && keyScaleFactor_ != 1.0f) {
        edit::AnimEdit edit = edit::DiffClips(document, model, keyScale_.before);
        if (!edit.empty())
            edit.moved = keyScaleMoves_;
        session.Commit(std::move(edit));
        dopeEvents_ = eventsLanded_;
    } else {
        edit::CancelKeyDrag(document, model, keyScale_);
    }
    session.MarkWritten();
    keyScaling_ = false;
    keyScale_ = {};
    keyScaleKeys_.clear();
    keyScaleMoves_.clear();
    keyScaleFactor_ = 1.0f;
    eventsCarried_.clear();
    eventsLanded_.clear();
}

} // namespace whiteout::flakes
