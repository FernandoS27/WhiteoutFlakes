// The Curve Editor window's tracks and their samples: what the graph shows this
// frame (curve_window.h).

#include "ui/services/curve_window.h"

#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/texture_sets.h"
#include "edit/timeline_state.h"
#include "localization.h"
#include "ui/color_theme.h"
#include "ui/services/curve_editor.h"
#include "ui/services/curve_tree.h"
#include "ui/services/curve_window_shared.h"
#include "ui/services/key_properties.h"
#include "ui/ui_metrics.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <optional>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;
namespace curves = tools::curves;

using curve_ui::kRadToDeg;
using curve_ui::Colour;
using curve_ui::Floats;
using curve_ui::QuatAt;

/// One sample every this many pixels (§4.3).
constexpr f32 kSamplePx = 2.0f;

/// The first clip of @p model that keys @p channel: its clock (ANIM §1.4).
u32 ClockOf(const wem::Document& document, u32 model, u32 channel) {
    for (u32 c = 0; c < document.clips.size(); ++c) {
        if (document.clips[c].model != model)
            continue;
        const wem::SubTrack* track = edit::FindSubTrack(document.clips[c], channel);
        if (track && !track->times.empty())
            return c;
    }
    return wem::kInvalidIndex;
}

} // namespace

bool CurveWindow::ResolveTracks(edit::EditSession& session) {
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    if (model >= document.models.size())
        return false;
    const wem::Model& source = document.models[model];
    std::vector<edit::TrackRow> rows;
    if (tool_) {
        rows = tree_->Shown();
    } else {
        const bool renumbered = session.Numbering() != numbering_ ||
                                session.MaterialNumbering() != materialNumbering_ ||
                                session.MeshNumbering() != meshNumbering_;
        const auto resolve = [&](edit::TrackRow& kept) {
            // Its channel, which a renumbering carries along; or, before it has
            // one, its target, which a renumbering leaves meaning something else.
            const wem::AnimChannel* channel =
                kept.channel != edit::kNoChannel ? source.animChannels.find(kept.channel) : nullptr;
            if (channel && channel->valueType != kept.type)
                channel = nullptr;
            if (channel) {
                kept.target = channel->target;
            } else if (renumbered) {
                return false;
            } else {
                channel = edit::FindChannel(source, kept.target);
                if (channel && channel->valueType != kept.type)
                    channel = nullptr;
            }
            // Its owner gone — a node or a material deleted — and it goes (§3.3).
            std::optional<edit::TrackRow> row = edit::RowOf(document, model, kept.target);
            if (!row) {
                const std::vector<u32> unlisted =
                    channel ? edit::UnlistedChannels(document, model) : std::vector<u32>{};
                const bool other =
                    channel && std::find(unlisted.begin(), unlisted.end(), channel->id) != unlisted.end();
                if (!other ||
                    (kept.target.kind == wem::TrackTarget::Kind::Node && kept.target.node >= source.nodes.size()))
                    return false;
                row = edit::RowOfChannel(document, model, *channel);
            }
            row->channel = channel ? channel->id : edit::kNoChannel;
            kept = *row;
            return true;
        };
        for (edit::TrackRow row : rows_)
            if (resolve(row))
                rows.push_back(row);
        numbering_ = session.Numbering();
        materialNumbering_ = session.MaterialNumbering();
        meshNumbering_ = session.MeshNumbering();
        // The window closes with the last of them.
        if (rows.empty())
            return false;
        rows_ = rows;
    }
    // The samples of a track that stays are kept: the cache follows it. Each
    // old row is taken once, so a row that somehow appears twice does not get a
    // moved-from cache that still looks filled.
    std::vector<Shown> next;
    next.reserve(rows.size());
    std::vector<bool> taken(shown_.size(), false);
    bool changed = rows.size() != shown_.size();
    for (const edit::TrackRow& row : rows) {
        Shown shown;
        bool kept = false;
        for (usize o = 0; o < shown_.size(); ++o) {
            if (taken[o] || !edit::SameTarget(shown_[o].row.target, row.target) || shown_[o].row.type != row.type)
                continue;
            changed = changed || o != next.size();
            shown = std::move(shown_[o]);
            taken[o] = true;
            kept = true;
            break;
        }
        changed = changed || !kept;
        shown.row = row;
        next.push_back(std::move(shown));
    }
    shown_ = std::move(next);
    rowsChanged_ = rowsChanged_ || changed;
    return true;
}

void CurveWindow::Sample(const edit::EditSession& session, Shown& shown, f64 t0, f64 t1, f32 width) {
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const u32 clipIndex = session.Timeline().clip;
    const wem::AnimChannel* channel =
        shown.row.channel != edit::kNoChannel ? document.models[model].animChannels.find(shown.row.channel) : nullptr;
    const u32 channelId = channel ? channel->id : ~0u;
    const int language = static_cast<int>(i18n::Localizer::instance().current());
    // The cache (§4.3): a write, another animation, a zoom or a pan resamples.
    if (shown.generation == session.Generation() && shown.clip == clipIndex && shown.channel == channelId &&
        shown.t0 == t0 && shown.t1 == t1 && shown.width == width && shown.language == language)
        return;
    shown.generation = session.Generation();
    shown.clip = clipIndex;
    shown.channel = channelId;
    shown.t0 = t0;
    shown.t1 = t1;
    shown.width = width;
    shown.language = language;
    Resample(session, shown, channel, t0, t1, width);
    // Why the track refuses a key (§4.7). It walks every channel and every clip
    // to find out, so it is not asked once a frame per curve: it moves with the
    // document, the animation and the language, which the cache key holds.
    shown.refusal = shown.state == Shown::State::Keyed || shown.state == Shown::State::Rest
                        ? track_ui::KeyRefusal(session, shown.row)
                        : std::string();
}

void CurveWindow::Resample(const edit::EditSession& session, Shown& shown, const wem::AnimChannel* channel, f64 t0,
                           f64 t1, f32 width) {
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const u32 clipIndex = session.Timeline().clip;
    for (std::vector<ImVec2>& points : shown.points)
        points.clear();
    shown.keyMs.clear();
    shown.keyValue.clear();
    shown.keyEuler.clear();
    shown.bands.clear();
    shown.clock = wem::kInvalidIndex;

    const wem::geom::AttrType type = shown.row.type;
    shown.rotation = type == wem::geom::AttrType::Quat;
    shown.colour = shown.row.target.channel == wem::Channel::Color && type == wem::geom::AttrType::F32x3;
    shown.visibility = shown.row.target.channel == wem::Channel::Visibility;
    shown.events = edit::IsEventsTarget(shown.row.target);
    shown.eventMs.clear();
    shown.components = edit::CurveComponents(type);
    shown.label = track_ui::OwnerName(session, shown.row.target) + " · " + track_ui::TrackName(shown.row);

    if (!edit::IsModelClip(document, model, clipIndex)) {
        shown.state = Shown::State::NoClip;
        return;
    }
    const wem::Clip& clip = document.clips[clipIndex];
    const u32 duration = edit::ClipMs(clip);
    if (shown.events) {
        // Its times, and no curve (§4.11); on another clock, the note.
        const u32 node = shown.row.target.node;
        const edit::KeyGate gate = edit::CanKeyEvents(document, model, clipIndex, node);
        if (gate.refusal == edit::KeyRefusal::OnGlobalLoop || gate.refusal == edit::KeyRefusal::OnAnimations) {
            shown.state = Shown::State::OtherClock;
            shown.clock = gate.loop;
            for (u32 c = 0; c < document.clips.size() && shown.clock == wem::kInvalidIndex; ++c)
                if (document.clips[c].model == model && !edit::IsGlobalLoop(document.clips[c]) &&
                    !edit::EventTimes(document, c, node).empty())
                    shown.clock = c;
            return;
        }
        shown.state = Shown::State::Keyed;
        for (const u32 ms : edit::EventTimes(document, clipIndex, node))
            if (ms <= duration)
                shown.eventMs.push_back(ms);
        return;
    }
    const wem::SubTrack* track = channel ? edit::FindSubTrack(clip, channel->id) : nullptr;
    const std::vector<u32> keyTimes =
        channel && track ? edit::KeyTimes(document, clipIndex, channel->id) : std::vector<u32>{};
    if (!track || track->times.empty()) {
        // On another clock: a note, and nothing drawn (§4.7).
        const edit::KeyGate gate = edit::CanKeyTrack(document, model, clipIndex, shown.row.target);
        if (gate.refusal == edit::KeyRefusal::OnGlobalLoop || gate.refusal == edit::KeyRefusal::OnAnimations) {
            shown.state = Shown::State::OtherClock;
            shown.clock = gate.refusal == edit::KeyRefusal::OnGlobalLoop
                              ? gate.loop
                              : (channel ? ClockOf(document, model, channel->id) : wem::kInvalidIndex);
            return;
        }
        // Not keyed in this animation: its rest, as a dashed line.
        shown.state = Shown::State::Rest;
        const std::vector<u8> rest = channel ? edit::RestValue(document, model, *channel)
                                             : edit::RestValue(document, model, shown.row);
        if (rest.size() == wem::geom::AttrTypeSize(type)) {
            if (shown.rotation) {
                const Vector3f e = edit::EulerOf(QuatAt(rest.data())) * kRadToDeg;
                shown.rest = {e.x, e.y, e.z, 0.0f};
            } else {
                shown.rest = Floats(type, rest.data());
            }
        }
        return;
    }
    shown.state = Shown::State::Keyed;
    shown.held = type == wem::geom::AttrType::U32 || edit::ControllerOfTrack(*track) == edit::Controller::Step ||
                 edit::HeldByRenderer(document, model, *channel);

    // One sample every two pixels over the part of [0, duration] in view, and
    // one at every key, so a dot sits on its curve (§4.4).
    const f64 from = std::max(0.0, t0);
    const f64 to = std::min(static_cast<f64>(duration), t1);
    std::vector<i32> times;
    if (from <= to) {
        const f64 step = std::max(1.0, (t1 - t0) / std::max(1.0, static_cast<f64>(width) / kSamplePx));
        for (f64 t = from; t < to; t += step)
            times.push_back(static_cast<i32>(std::llround(t)));
        times.push_back(static_cast<i32>(std::llround(to)));
        for (const u32 ms : keyTimes)
            if (ms >= from && ms <= to)
                times.push_back(static_cast<i32>(ms));
    }
    // Every key is sampled even out of view: its dot's value is read here.
    for (const u32 ms : keyTimes)
        times.push_back(static_cast<i32>(ms));
    std::sort(times.begin(), times.end());
    times.erase(std::unique(times.begin(), times.end()), times.end());
    if (times.empty())
        return;
    const std::vector<u8> fallback = edit::RestValue(document, model, *channel);
    // A global loop is drawn on its own timeline, whose last frame is its end:
    // the game's wrap would put the last key's dot on the first key's value.
    const std::vector<u8> bytes = edit::SampleSubTrackBatch(clip, *track, type, times, fallback,
                                                            edit::HeldByRenderer(document, model, *channel),
                                                            /*holdEnd=*/true);
    const usize size = wem::geom::AttrTypeSize(type);
    if (bytes.size() != times.size() * size)
        return;

    std::vector<std::array<f32, 4>> values(times.size());
    std::vector<Vector3f> euler(shown.rotation ? times.size() : 0);
    for (usize i = 0; i < times.size(); ++i) {
        const u8* at = bytes.data() + i * size;
        if (shown.rotation) {
            // Unwrapped: each sample the triple nearest the one before (§4.4).
            const Quaternion q = QuatAt(at);
            euler[i] = i == 0 ? edit::EulerOf(q) * kRadToDeg : edit::UnwrapEuler(euler[i - 1], q);
            values[i] = {euler[i].x, euler[i].y, euler[i].z, 0.0f};
        } else {
            values[i] = Floats(type, at);
        }
    }
    const auto inView = [&](i32 ms) { return ms >= from && ms <= to; };
    for (usize i = 0; i < times.size(); ++i) {
        if (!inView(times[i]))
            continue;
        const f32 ms = static_cast<f32>(times[i]);
        // Stairs: the old value runs up to the key, then the step (§4.5). The
        // decision is one per sample, not one per component, so the components
        // keep the same number of points and index alike.
        bool step = false;
        for (u32 c = 0; shown.held && !step && c < shown.components; ++c)
            step = !shown.points[c].empty() && shown.points[c].back().y != values[i][c];
        for (u32 c = 0; c < shown.components; ++c) {
            std::vector<ImVec2>& points = shown.points[c];
            if (step && !points.empty())
                points.push_back(ImVec2(ms, points.back().y));
            points.push_back(ImVec2(ms, values[i][c]));
        }
    }
    // A hidden stretch shaded along the bottom (§4.6); a colour's strip (§4.2).
    for (usize i = 0; i + 1 < times.size(); ++i) {
        if (!inView(times[i]) || !inView(times[i + 1]))
            continue;
        if (shown.visibility && values[i][0] < 1e-4f)
            shown.bands.push_back({static_cast<f32>(times[i]), static_cast<f32>(times[i + 1]),
                                   IM_COL32(220, 70, 60, 150), true});
        if (shown.colour) {
            const ImVec4 c(std::clamp(values[i][0], 0.0f, 1.0f), std::clamp(values[i][1], 0.0f, 1.0f),
                           std::clamp(values[i][2], 0.0f, 1.0f), 1.0f);
            shown.bands.push_back({static_cast<f32>(times[i]), static_cast<f32>(times[i + 1]),
                                   ImGui::ColorConvertFloat4ToU32(c), true});
        }
    }
    for (const u32 ms : keyTimes) {
        const auto it = std::lower_bound(times.begin(), times.end(), static_cast<i32>(ms));
        if (it == times.end() || *it != static_cast<i32>(ms))
            continue;
        const usize i = static_cast<usize>(it - times.begin());
        shown.keyMs.push_back(ms);
        shown.keyValue.push_back(values[i]);
        if (shown.rotation)
            shown.keyEuler.push_back(euler[i]);
    }
}

curves::Normal CurveWindow::NormalOf(u32 track, u32 c) const {
    if (!normalize_ || track >= normals_.size())
        return {};
    return normals_[track][c];
}

ImU32 CurveWindow::ComponentColour(const Shown& shown, u32 c) const {
    if (shown.components == 1)
        return Colour(ui::kCurveSingle);
    switch (c) {
    case 0:
        return Colour(ui::Colors().translation);
    case 1:
        return Colour(ui::Colors().rotation);
    case 2:
        return Colour(ui::Colors().scale);
    default:
        return IM_COL32(200, 200, 200, 255);
    }
}

bool CurveWindow::ComponentShown(const Shown& shown, u32 c) const {
    return shown.components == 1 || componentOn_[c];
}

} // namespace whiteout::flakes
