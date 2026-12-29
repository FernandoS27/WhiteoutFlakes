#include "ui/anim_track_strip.h"

#include "app/storage_explorer_host.h"
#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/edit_document.h"
#include "features/game_features.h"
#include "imgui_palette.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "number_fields.h"
#include "storage_explorer.h"
#include "ui/pick_lists.h"
#include "ui/text_layout.h"
#include "ui/track_controls.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"
#include "ui/widgets.h"
#include "ui/workspaces/workshop/anim_layers/layer_strip.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <nfd.hpp>

namespace whiteout::flakes {

namespace {

using Owner = PlaybackController::LivePlay::Owner;
using i18n::tr;

/// The main animation's violet is Anim Layers' own; a loop the model starts by
/// itself is grey among the colours.
constexpr ImU32 kMainColour = IM_COL32(118, 96, 200, 255);
constexpr ImU32 kLoopColour = IM_COL32(128, 144, 156, 255);

/// How much of a bar's colour is laid over the well: past the playhead, up to
/// it, and in one that shows nothing.
constexpr f32 kAheadAlpha = 0.28f;
constexpr f32 kPlayedAlpha = 0.62f;
constexpr f32 kDimmedAlpha = 0.12f;

ImU32 Tinted(ImU32 colour, f32 alpha) {
    return (colour & ~IM_COL32_A_MASK) | (static_cast<ImU32>(alpha * 255.0f + 0.5f) << IM_COL32_A_SHIFT);
}

std::string TimeText(i32 timeMs, i32 lengthMs) {
    char text[64];
    std::snprintf(text, sizeof(text), "%.2f / %.2f s", static_cast<f64>(timeMs) / 1000.0,
                  static_cast<f64>(lengthMs) / 1000.0);
    return text;
}

f32 TipWrap() {
    return ImGui::GetFontSize() * 24.0f;
}

/// A tooltip over the last item: under it, it would hide the rows the item is
/// about.
void BeginTipAbove() {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const f32 widest = TipWrap() + ImGui::GetStyle().WindowPadding.x * 2.0f;
    const f32 x = std::min(ImGui::GetIO().MousePos.x, vp->WorkPos.x + vp->WorkSize.x - widest);
    ImGui::SetNextWindowPos(ImVec2(std::max(x, vp->WorkPos.x), ImGui::GetItemRectMin().y - ImGui::GetStyle().ItemSpacing.y),
                            ImGuiCond_Always, ImVec2(0.0f, 1.0f));
    ImGui::BeginTooltip();
}

/// The last item's tooltip, wrapped.
void Tip(const char* key) {
    if (!ImGui::IsItemHovered())
        return;
    BeginTipAbove();
    ui::WrappedTooltipText(tr(key), TipWrap());
    ImGui::EndTooltip();
}

/// Quiet words in a cell @p width wide, cut to it and whole in their tooltip.
void QuietCell(std::string_view text, f32 width) {
    const std::string shown = ui::FitName(text, width);
    ImGui::AlignTextToFramePadding();
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetColorU32(ImGuiCol_TextDisabled));
    ImGui::TextUnformatted(shown.c_str());
    ImGui::PopStyleColor();
    if (shown != text && ImGui::IsItemHovered())
        ImGui::SetTooltip("%.*s", static_cast<int>(text.size()), text.data());
}

} // namespace

AnimTrackStrip::AnimTrackStrip(UiContext& ctx) : ctx_(ctx) {}

void AnimTrackStrip::Build() {
    ViewerApp& app = ctx_.app;
    if (!ui::TrackStripUp(app)) {
        resizing_ = false;
        return;
    }
    Sc2AnimationFiles& sc2 = *app.Features().Sc2();
    if (errorScene_ != app.Documents().ActiveScene())
        attachError_.clear();

    // The rectangle `ViewportRect` leaves under the view.
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const ui::LayerStripRows rows = ui::TrackStripHeights(app);
    const f32 height = rows.total();
    const f32 rail = ui::RibbonMetrics().railW;
    const f32 width = std::max(1.0f, vp->WorkSize.x - rail - ui::InspectorWidth(app));
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + rail, vp->WorkPos.y + vp->WorkSize.y - height));
    ImGui::SetNextWindowSize(ImVec2(width, height));
    constexpr ImGuiWindowFlags kFlags =
        ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
        ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus;
    // Edge to edge in the strip alone: a popup it opens is laid out as any other.
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    const bool open = ImGui::Begin("##trackstrip", nullptr, kFlags);
    ImGui::PopStyleVar();
    if (open) {
        rowHeight_ = rows.row;
        const ImVec2 top = ImGui::GetWindowPos();
        BuildResize(top, width);
        BuildControls(sc2, top, width, rows.controls);
        const Columns columns = LayColumns(width);
        BuildHeader(columns, ImVec2(top.x, top.y + rows.controls), width, rows.ruler);
        const f32 above = rows.controls + rows.ruler;
        ImGui::SetCursorScreenPos(ImVec2(top.x, top.y + above));
        BuildRows(sc2, columns, ImVec2(width, std::max(height - above, 1.0f)));
    }
    ImGui::End();
}

void AnimTrackStrip::BuildResize(ImVec2 at, f32 width) {
    PlaybackController::AdvancedMode& mode = ctx_.app.Playback().Advanced();
    ImGui::SetCursorScreenPos(at);
    ImGui::InvisibleButton("##tsresize", ImVec2(width, 4.0f));
    if (ImGui::IsItemHovered() || ImGui::IsItemActive())
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
    const f32 y = ImGui::GetIO().MousePos.y;
    if (ImGui::IsItemActivated()) {
        resizing_ = true;
        resizeFromY_ = y;
        resizeFromRows_ = ui::TrackStripHeights(ctx_.app).rows;
    }
    if (resizing_ && ImGui::IsItemActive() && rowHeight_ > 0.0f) {
        const i32 rows = static_cast<i32>(resizeFromRows_) + static_cast<i32>(std::lround((resizeFromY_ - y) / rowHeight_));
        mode.rows = static_cast<u32>(std::max(rows, 2));
    } else {
        resizing_ = false;
    }
    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
        mode.rows = 0;
}

void AnimTrackStrip::BuildControls(Sc2AnimationFiles& sc2, ImVec2 at, f32 width, f32 height) {
    const ImGuiStyle& style = ImGui::GetStyle();
    const f32 frame = ImGui::GetFrameHeight();
    const f32 y = at.y + std::floor((height - frame) * 0.5f);
    ImGui::GetWindowDrawList()->AddRectFilled(at, ImVec2(at.x + width, at.y + height),
                                              ImGui::GetColorU32(ImGuiCol_MenuBarBg));
    ImGui::SetCursorScreenPos(ImVec2(at.x + style.ItemSpacing.x, y));
    if (ui::IconButton("##tsadd", ui::Icon::Add, tr("anim.tracks.add")))
        ctx_.app.Playback().AddTrack();
    Tip("anim.tracks.help");

    ImGui::SameLine();
    if (ui::IconButton("##tsattach", ui::Icon::Animation, tr("anim.files.add")))
        ImGui::OpenPopup("##tsattachmenu");
    Tip("anim.files.add.tip");
    if (ImGui::BeginPopup("##tsattachmenu")) {
        if (ImGui::MenuItem(tr("dialog.m3a.from_file")))
            AttachFromFiles(sc2);
        if (ImGui::MenuItem(tr("dialog.m3a.from_storage")))
            AttachFromStorage(sc2);
        ImGui::EndPopup();
    }

    ImGui::SameLine();
    BuildFiles(sc2);

    if (!attachError_.empty()) {
        ImGui::SameLine(0.0f, style.ItemSpacing.x * 2.0f);
        ImGui::AlignTextToFramePadding();
        ui::ErrorText(tr("anim.files.failed"), attachError_.c_str());
    }

    ImGui::SetCursorScreenPos(ImVec2(at.x + width - style.ItemSpacing.x - frame, y));
    if (track_ui::ToolButton("##tsclose", ui::Icon::Cross, false, tr("anim.strip.close")))
        ctx_.app.Playback().Advanced().on = false;
}

void AnimTrackStrip::BuildFiles(Sc2AnimationFiles& sc2) {
    const std::vector<Sc2AnimationFiles::Attached> attached = sc2.AttachedFiles();
    char label[160];
    std::snprintf(label, sizeof(label), tr("anim.files.count"), static_cast<int>(attached.size()));
    if (ui::IconButton("##tsfiles", ui::Icon::List, label))
        ImGui::OpenPopup("##tsfilelist");
    if (!ImGui::BeginPopup("##tsfilelist"))
        return;
    if (attached.empty())
        ImGui::TextDisabled("%s", tr("anim.files.none"));
    for (usize i = 0; i < attached.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        const bool drop = track_ui::IconButton("##drop", ui::Icon::Cross);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", tr("anim.files.remove"));
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(attached[i].label.c_str());
        ImGui::SameLine();
        ImGui::TextDisabled("(%zu)", attached[i].sequenceCount);
        ImGui::PopID();
        if (drop) {
            // The list is a snapshot, and what follows the removed one shifts.
            ctx_.app.Edit().DropEntry();
            sc2.Detach(i);
            break;
        }
    }
    ImGui::EndPopup();
}

AnimTrackStrip::Columns AnimTrackStrip::LayColumns(f32 width) const {
    const ImGuiStyle& style = ImGui::GetStyle();
    const f32 gap = style.ItemSpacing.x;
    const f32 frame = ImGui::GetFrameHeight();
    Columns c;
    c.who = gap;
    // The swatch, then "Main", a number or a loop's box.
    c.whoWidth = ImGui::GetTextLineHeight() + std::max(ImGui::CalcTextSize(tr("anim.track.main")).x, frame);
    c.loopWidth = std::max(frame, ImGui::CalcTextSize(tr("anim.track.loop")).x);
    const f32 fixed = c.who + c.whoWidth + c.loopWidth + frame + gap * 7.0f;
    const f32 wanted = f32{ui::kTrackSequenceWidth} + f32{ui::kTrackSetWidth} + f32{ui::kTrackWeightWidth};
    const f32 give = std::clamp((width * (1.0f - ui::kTrackBarsMinShare) - fixed) / wanted, 0.35f, 1.0f);
    c.sequence = c.who + c.whoWidth + gap;
    c.sequenceWidth = std::floor(ui::kTrackSequenceWidth * give);
    c.set = c.sequence + c.sequenceWidth + gap;
    c.setWidth = std::floor(ui::kTrackSetWidth * give);
    c.weight = c.set + c.setWidth + gap;
    c.weightWidth = std::floor(ui::kTrackWeightWidth * give);
    c.loop = c.weight + c.weightWidth + gap;
    c.remove = c.loop + c.loopWidth + gap;
    c.bars = c.remove + frame + gap;
    return c;
}

void AnimTrackStrip::BuildHeader(const Columns& columns, ImVec2 at, f32 width, f32 height) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(at, ImVec2(at.x + width, at.y + height), ImGui::GetColorU32(ImGuiCol_FrameBg));
    const f32 y = at.y + std::floor((height - ImGui::GetTextLineHeight()) * 0.5f);
    const auto name = [&](f32 x, f32 room, const char* key) {
        dl->AddText(ImVec2(at.x + x, y), ImGui::GetColorU32(ImGuiCol_TextDisabled), ui::FitName(tr(key), room).c_str());
    };
    name(columns.sequence, columns.sequenceWidth, "anim.track.sequence");
    name(columns.set, columns.setWidth, "anim.track.set");
    name(columns.weight, columns.weightWidth, "anim.track.weight");
    name(columns.loop, columns.loopWidth, "anim.track.loop");
}

void AnimTrackStrip::BuildRows(Sc2AnimationFiles& sc2, const Columns& columns, ImVec2 size) {
    PlaybackController& playback = ctx_.app.Playback();
    const std::vector<SequenceInfo>& sequences = playback.Sequences();
    const std::vector<std::string>& names = playback.SequenceNames();

    std::vector<Entry> entries;
    entries.push_back({Owner::Main, 0, playback.ActiveSequence(), {}, false, kMainColour});
    for (usize i = 0; i < playback.Tracks().size(); ++i) {
        const AnimTrackInfo& info = playback.Tracks()[i].info;
        entries.push_back({Owner::Track, i, info.sequence, info.subtrack, false, LayerColour(i)});
    }
    for (const PlaybackController::GlobalLoop& g : playback.GlobalLoops())
        entries.push_back({Owner::GlobalLoop, static_cast<usize>(g.sequence), g.sequence, {}, !g.enabled, kLoopColour});

    const std::vector<LivePlay> plays = playback.LivePlays();
    std::vector<Sc2AnimationFiles::Play> asked;
    for (const LivePlay& p : plays)
        asked.push_back({p.sequence, p.subtrack, p.weight});
    const std::vector<Sc2AnimationFiles::PlayedSet> played = sc2.SetsOf(asked);
    const auto runningOf = [&](const Entry& e) {
        Running r;
        for (usize p = 0; p < plays.size() && !r.play; ++p) {
            if (plays[p].owner != e.owner || plays[p].index != e.index)
                continue;
            r.play = &plays[p];
            for (const auto& set : played)
                if (set.play == p)
                    r.sets.push_back(set);
        }
        return r;
    };

    ImGui::BeginChild("##tsrows", size);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 lo = ImGui::GetWindowPos();
    const ImVec2 hi(lo.x + size.x, lo.y + size.y);
    const f32 right = lo.x + ImGui::GetContentRegionMax().x - ImGui::GetStyle().ItemSpacing.x;
    dl->AddRectFilled(lo, ImVec2(lo.x + columns.bars, hi.y), ImGui::GetColorU32(ImGuiCol_FrameBg, 0.6f));
    dl->AddRectFilled(ImVec2(lo.x + columns.bars, lo.y), hi, ui::StripColor());

    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const f32 air = std::floor(rowHeight_ * 0.12f);
    i32 row = 0;
    const auto barAt = [&](const Bar& bar) {
        const f32 y = origin.y + static_cast<f32>(row) * rowHeight_;
        BuildBar(bar, ImVec2(lo.x + columns.bars + ImGui::GetStyle().ItemSpacing.x, y + air),
                 ImVec2(right, y + rowHeight_ - air));
    };
    for (const Entry& e : entries) {
        const bool known = e.sequence >= 0 && static_cast<usize>(e.sequence) < sequences.size();
        const std::vector<Sc2AnimationFiles::Subtrack> sets = sc2.SubtracksOf(e.sequence);
        const Running running = runningOf(e);
        // A pick the stack has not taken up yet starts from its first frame.
        const bool caughtUp = running.play && running.play->sequence == e.sequence;

        ImGui::PushID(static_cast<int>(e.owner));
        ImGui::PushID(static_cast<int>(e.index));
        const ImVec2 at(lo.x, origin.y + static_cast<f32>(row) * rowHeight_);
        dl->AddLine(at, ImVec2(hi.x, at.y), ImGui::GetColorU32(ImGuiCol_Border, 0.5f));
        const bool kept = BuildFields(e, sets, columns, at);

        Bar bar;
        bar.entry = &e;
        bar.label = known ? names[static_cast<usize>(e.sequence)].c_str() : "";
        bar.timeMs = caughtUp ? std::max(running.play->timeMs, 0) : 0;
        const auto shownOf = [&](bool covered) {
            if (e.off)
                return Shown::Off;
            if (!running.play)
                return e.owner == Owner::GlobalLoop ? Shown::Yes : Shown::Ended;
            if (!caughtUp)
                return Shown::Yes;
            return running.play->weight <= 0.0f ? Shown::NoWeight : covered ? Shown::Covered : Shown::Yes;
        };
        const bool allCovered = !running.sets.empty() &&
                                std::all_of(running.sets.begin(), running.sets.end(), [](const auto& s) { return s.covered; });
        bar.shown = shownOf(allCovered);
        // One it runs alone says which it is on the bar itself.
        const i32 only = e.subtrack ? *e.subtrack : sets.size() == 1 ? 0 : -1;
        if (only >= 0 && static_cast<usize>(only) < sets.size())
            bar.set = &sets[static_cast<usize>(only)];
        if (kept)
            barAt(bar);
        ++row;

        // Several: a bar each, under the animation's.
        if (kept && !e.off && !e.subtrack && sets.size() > 1) {
            for (usize s = 0; s < sets.size(); ++s) {
                ImGui::PushID(static_cast<int>(s));
                const f32 y = origin.y + static_cast<f32>(row) * rowHeight_;
                ImGui::SetCursorScreenPos(ImVec2(lo.x + columns.set, y + (rowHeight_ - ImGui::GetFrameHeight()) * 0.5f));
                QuietCell(sets[s].name, columns.bars - columns.set - ImGui::GetStyle().ItemSpacing.x);
                Bar part = bar;
                part.label = sets[s].name.c_str();
                part.set = &sets[s];
                const auto state = std::find_if(running.sets.begin(), running.sets.end(), [&](const auto& r) {
                    return r.subtrack == static_cast<i32>(s);
                });
                part.shown = shownOf(state != running.sets.end() && state->covered);
                barAt(part);
                ++row;
                ImGui::PopID();
            }
        }
        ImGui::PopID();
        ImGui::PopID();
        if (!kept)
            break;
    }
    // What the rows take, for the scroll.
    ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y + static_cast<f32>(row) * rowHeight_));
    ImGui::Dummy(ImVec2(0.0f, 0.0f));
    dl->AddLine(ImVec2(lo.x + columns.bars, lo.y), ImVec2(lo.x + columns.bars, hi.y), ImGui::GetColorU32(ImGuiCol_Border));
    ImGui::EndChild();
}

bool AnimTrackStrip::BuildFields(const Entry& entry, const std::vector<Sc2AnimationFiles::Subtrack>& sets,
                                 const Columns& columns, ImVec2 at) {
    PlaybackController& playback = ctx_.app.Playback();
    const std::vector<std::string>& names = playback.SequenceNames();
    const f32 frame = ImGui::GetFrameHeight();
    const f32 y = at.y + std::floor((rowHeight_ - frame) * 0.5f);
    const auto cell = [&](f32 x) { ImGui::SetCursorScreenPos(ImVec2(at.x + x, y)); };
    const char* name = entry.sequence >= 0 && static_cast<usize>(entry.sequence) < names.size()
                           ? names[static_cast<usize>(entry.sequence)].c_str()
                           : "";

    // Whose it is.
    const f32 side = std::floor(ImGui::GetTextLineHeight() * 0.6f);
    const f32 mid = y + frame * 0.5f;
    ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(at.x + columns.who, mid - side * 0.5f),
                                              ImVec2(at.x + columns.who + side, mid + side * 0.5f), entry.colour,
                                              side * 0.25f);
    cell(columns.who + ImGui::GetTextLineHeight());
    if (entry.owner == Owner::GlobalLoop) {
        bool on = !entry.off;
        if (ImGui::Checkbox("##on", &on))
            playback.SetGlobalLoopEnabled(entry.sequence, on);
        Tip("anim.globals.help");
        cell(columns.sequence);
        QuietCell(name, columns.sequenceWidth);
    } else {
        ImGui::AlignTextToFramePadding();
        if (entry.owner == Owner::Main) {
            ImGui::TextUnformatted(tr("anim.track.main"));
            Tip("anim.track.main.tip");
        } else {
            ImGui::Text("%d", static_cast<int>(entry.index) + 1);
        }
    }

    AnimTrackInfo info;
    if (entry.owner == Owner::Track)
        info = playback.Tracks()[entry.index].info;
    bool changed = false;

    // Its animation.
    if (entry.owner != Owner::GlobalLoop) {
        cell(columns.sequence);
        ImGui::SetNextItemWidth(columns.sequenceWidth);
        if (ui::SearchCombo combo("##sequence", name, names.size()); combo) {
            for (i32 i = 0; i < static_cast<i32>(names.size()); ++i) {
                ImGui::PushID(i);
                if (combo.Row(names[static_cast<usize>(i)].c_str(), i == entry.sequence) && i != entry.sequence) {
                    if (entry.owner == Owner::Main) {
                        playback.SelectSequence(i);
                    } else {
                        info.sequence = i;
                        // The old index named a set of the old animation, and the
                        // two groups are not parallel.
                        info.subtrack.reset();
                        changed = true;
                    }
                }
                ImGui::PopID();
            }
        }
    }

    // Its track set. An animation of one has nothing to choose, and the main
    // one and the model's own loops play all of theirs.
    cell(columns.set);
    if (sets.size() <= 1) {
        QuietCell(sets.empty() ? "-" : sets[0].name.c_str(), columns.setWidth);
    } else if (entry.owner != Owner::Track) {
        QuietCell(tr("anim.track.all"), columns.setWidth);
    } else {
        const char* shown = tr("anim.track.all");
        if (info.subtrack && *info.subtrack >= 0 && static_cast<usize>(*info.subtrack) < sets.size())
            shown = sets[static_cast<usize>(*info.subtrack)].name.c_str();
        ImGui::SetNextItemWidth(columns.setWidth);
        if (ImGui::BeginCombo("##set", shown)) {
            if (ImGui::Selectable(tr("anim.track.all"), !info.subtrack) && info.subtrack) {
                info.subtrack.reset();
                changed = true;
            }
            for (i32 i = 0; i < static_cast<i32>(sets.size()); ++i) {
                ImGui::PushID(i);
                if (ImGui::Selectable(sets[static_cast<usize>(i)].name.c_str(), info.subtrack == i) &&
                    info.subtrack != i) {
                    info.subtrack = i;
                    changed = true;
                }
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
    }
    if (entry.owner != Owner::Track)
        return true;

    cell(columns.weight);
    ImGui::SetNextItemWidth(columns.weightWidth);
    changed |= ui::DragFloat("##weight", &info.weight, 0.01f, 0.0f, 1.0f, "%.2f");
    Tip("anim.track.weight.tip");
    cell(columns.loop);
    changed |= ImGui::Checkbox("##loop", &info.loop);
    cell(columns.remove);
    if (track_ui::IconButton("##remove", ui::Icon::Cross)) {
        playback.RemoveTrack(entry.index);
        return false;
    }
    Tip("anim.track.remove");
    if (changed)
        playback.SetTrack(entry.index, info);
    return true;
}

void AnimTrackStrip::BuildBar(const Bar& bar, ImVec2 lo, ImVec2 hi) {
    const Entry& entry = *bar.entry;
    PlaybackController& playback = ctx_.app.Playback();
    const std::vector<SequenceInfo>& sequences = playback.Sequences();
    if (hi.x - lo.x < 4.0f || entry.sequence < 0 || static_cast<usize>(entry.sequence) >= sequences.size())
        return;
    const SequenceInfo& sequence = sequences[static_cast<usize>(entry.sequence)];
    const i32 length = std::max(sequence.endMs - sequence.startMs, 0);

    ImGui::SetCursorScreenPos(lo);
    ImGui::InvisibleButton("##bar", ImVec2(hi.x - lo.x, hi.y - lo.y));
    const bool hovered = ImGui::IsItemHovered();
    if (!entry.off) {
        if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            if (entry.owner == Owner::Track)
                playback.ReplayTrack(entry.index);
            else
                playback.SeekPlay(entry.owner, entry.index, 0);
        } else if (length > 0 && ImGui::IsItemActive() &&
                   (ImGui::IsItemActivated() || ImGui::GetIO().MouseDelta.x != 0.0f || !playback.IsPaused()) &&
                   ImGui::GetIO().MouseClickedCount[ImGuiMouseButton_Left] < 2) {
            const f32 share = std::clamp((ImGui::GetIO().MousePos.x - lo.x) / (hi.x - lo.x), 0.0f, 1.0f);
            playback.SeekPlay(entry.owner, entry.index, static_cast<i32>(std::lround(share * static_cast<f32>(length))));
        }
    }

    const bool lit = bar.shown == Shown::Yes;
    const f32 round = std::floor((hi.y - lo.y) * 0.2f);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(lo, hi, ui::WellColor(), round);
    dl->AddRectFilled(lo, hi, Tinted(entry.colour, lit ? kAheadAlpha : kDimmedAlpha), round);
    const bool running = bar.shown != Shown::Ended && bar.shown != Shown::Off;
    if (running && length > 0) {
        const f32 x = lo.x + (hi.x - lo.x) * std::clamp(static_cast<f32>(bar.timeMs) / static_cast<f32>(length), 0.0f, 1.0f);
        ImGui::PushClipRect(lo, ImVec2(x, hi.y), true);
        dl->AddRectFilled(lo, hi, Tinted(entry.colour, lit ? kPlayedAlpha : kDimmedAlpha), round);
        ImGui::PopClipRect();
        const f32 at = std::clamp(x, lo.x + 1.0f, hi.x - 1.0f);
        dl->AddLine(ImVec2(at, lo.y), ImVec2(at, hi.y), lit ? ui::WellInk() : ui::WellInkQuiet(), 2.0f);
    }

    // The name to the left; to the right the clock, in room it never outgrows,
    // and before it why a bar shows nothing.
    const f32 pad = ImGui::GetStyle().FramePadding.x;
    const f32 textY = std::floor((lo.y + hi.y - ImGui::GetTextLineHeight()) * 0.5f);
    const ImU32 ink = lit ? ui::WellInk() : ui::WellInkQuiet();
    ImGui::PushClipRect(lo, hi, true);
    f32 end = hi.x - pad;
    const f32 clock = ImGui::CalcTextSize(TimeText(length, length).c_str()).x;
    if (clock < (hi.x - lo.x) * 0.5f) {
        end -= clock;
        dl->AddText(ImVec2(end, textY), ink, TimeText(running ? bar.timeMs : 0, length).c_str());
        end -= pad * 3.0f;
    }
    const char* why = bar.shown == Shown::Covered    ? "anim.state.covered"
                      : bar.shown == Shown::NoWeight ? "anim.state.no_weight"
                      : bar.shown == Shown::Ended    ? "anim.state.ended"
                      : bar.shown == Shown::Off      ? "anim.state.off"
                                                     : nullptr;
    if (why) {
        const f32 wide = ImGui::CalcTextSize(tr(why)).x;
        if (end - wide > lo.x + pad) {
            end -= wide;
            dl->AddText(ImVec2(end, textY), ink, tr(why));
            end -= pad * 3.0f;
        }
    }
    if (const f32 room = end - lo.x - pad; room > ImGui::GetFontSize() * 2.0f)
        dl->AddText(ImVec2(lo.x + pad, textY), ink, ui::FitName(bar.label, room).c_str());
    ImGui::PopClipRect();

    if (!hovered || ImGui::IsItemActive())
        return;
    const f32 wrap = TipWrap();
    BeginTipAbove();
    ImGui::TextUnformatted(bar.label);
    if (bar.set)
        ui::WrappedTooltipText(i18n::Formatted(bar.set->concurrent ? "anim.set.concurrent" : "anim.set.exclusive",
                                               static_cast<int>(bar.set->priority), static_cast<int>(bar.set->trackCount))
                                   .c_str(),
                               wrap);
    if (bar.shown == Shown::Covered)
        ui::WrappedTooltipText(tr("anim.state.covered.tip"), wrap);
    if (!entry.off) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetColorU32(ImGuiCol_TextDisabled));
        ui::WrappedTooltipText(tr(entry.owner == Owner::Track ? "anim.bar.track.tip" : "anim.bar.tip"), wrap);
        ImGui::PopStyleColor();
    }
    ImGui::EndTooltip();
}

void AnimTrackStrip::AttachFromFiles(Sc2AnimationFiles& sc2) {
    attachError_.clear();
    NFD::UniquePathSet outPaths;
    nfdu8filteritem_t filter[1] = {{"StarCraft II animations", "m3a"}};
    if (NFD::OpenDialogMultiple(outPaths, filter, 1) != NFD_OKAY)
        return;
    nfdpathsetsize_t count = 0;
    if (NFD::PathSet::Count(outPaths, count) != NFD_OKAY)
        return;
    errorScene_ = ctx_.app.Documents().ActiveScene();
    ctx_.app.Edit().DropEntry();
    for (nfdpathsetsize_t i = 0; i < count; ++i) {
        NFD::UniquePathSetPathU8 path;
        if (NFD::PathSet::GetPath(outPaths, i, path) != NFD_OKAY)
            continue;
        const std::filesystem::path p = io::FsPathFromUtf8(path.get());
        if (!sc2.Attach(p))
            attachError_ = io::PathToUtf8(p.filename());
    }
}

void AnimTrackStrip::AttachFromStorage(Sc2AnimationFiles& sc2) {
    attachError_.clear();
    const u32 scene = ctx_.app.Documents().ActiveScene();
    ctx_.app.Explorer().BeginPickFiles(
        [this, scene](const std::vector<tools::ActivatedFile>& files) {
            // The picker stays up while the user works: the files go to the tab
            // that asked for them, or nowhere once it is closed.
            ViewerApp& app = ctx_.app;
            i32 tab = 0;
            while (tab < app.Documents().Count() && app.Documents().At(tab)->scene != scene)
                ++tab;
            if (tab == app.Documents().Count())
                return;
            app.ActivateDocument(tab);
            Sc2AnimationFiles* target = app.Features().Sc2();
            if (!target || !target->CanAttach())
                return;
            errorScene_ = scene;
            app.Edit().DropEntry();
            for (const tools::ActivatedFile& file : files)
                if (!file.provider || !target->AttachFrom(*file.provider, file.path))
                    attachError_ = io::PathToUtf8(io::FsPathFromUtf8(file.path).filename());
        },
        StorageExplorerHost::PickKind::Animation, sc2.Game());
}

} // namespace whiteout::flakes
