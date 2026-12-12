// The Materials workspace's texture sets: a loop, numbered frames or keyed
// textures, and the change from one kind to another; and the button beside
// each animatable field that shows its track in the Curve Editor
// (material_panel.h).

#include "imgui_palette.h"
#include "ui/hotkeys.h"
#include "ui/workspaces/materials/material_form_widgets.h"
#include "ui/workspaces/materials/material_forms_shared.h"
#include "ui/workspaces/materials/material_panel.h"

#include "app/storage_explorer_host.h"
#include "app/viewer_app.h"
#include "edit/anim_channels.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/material_edits.h"
#include "edit/texture_sets.h"
#include "edit/timeline_state.h"
#include "ui/form_kit.h"
#include "ui/services/curve_editor.h"
#include "ui/texture_view.h"
#include "ui/track_controls.h"
#include "ui/ui_context.h"

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;
namespace native = ::whiteout::models::wem::native;

using form_kit::T;
using material_ui::kSlotKeys;
using material_ui::SetKind;
using material_ui::kSetKinds;
using material_ui::TextureStem;
using ui::TextureLabel;

/// Each one's texture track, as the Curve Editor names it (`edit::MaterialTracks`).
constexpr const char* kMapTrackKeys[] = {"track.texture",          "track.texture.normal", "track.texture.orm",
                                         "track.texture.emissive", "track.texture.team",   "track.texture.environment"};

/// What a frame made here shows for: ten a second, until it is given its own.
constexpr u32 kNewFrameMs = 100;

constexpr int kLongestFrameMs = 600000;

constexpr int kMostNumberedFrames = 512;

/// A loop's rows before its list scrolls inside the form.
constexpr usize kLoopRowsShown = 10;

/// How much of their start the stems of @p textures have in common, cut back
/// to the start of a number: `Fountain_0001_Normal` and `Fountain_0012_Normal`
/// share `Fountain_`. Nothing, for fewer than two.
usize SharedStem(const wem::Document& document, std::span<const u32> textures) {
    if (textures.size() < 2)
        return 0;
    const std::string first = TextureStem(document, textures.front());
    usize shared = first.size();
    for (const u32 texture : textures.subspan(1)) {
        const std::string stem = TextureStem(document, texture);
        usize same = 0;
        while (same < shared && same < stem.size() && stem[same] == first[same])
            ++same;
        shared = same;
    }
    while (shared > 0 && std::isdigit(static_cast<unsigned char>(first[shared - 1])))
        --shared;
    // Never inside a UTF-8 sequence.
    while (shared > 0 && shared < first.size() && (static_cast<u8>(first[shared]) & 0xC0) == 0x80)
        --shared;
    return shared;
}

/// The id of @p ordinal's feature of @p kind on the material at @p slot, or
/// `kInvalidIndex`.
u32 FeatureOf(const edit::EditSession& session, u32 slot, u32 ordinal, wem::FeatureKind kind) {
    const wem::Material* material =
        wem::Resolve(session.Document().models[session.ModelIndex()], slot, session.Profile());
    if (material)
        for (const wem::MaterialFeature& feature : material->Common().features)
            if (feature.kind() == kind && feature.layer == ordinal)
                return feature.id;
    return wem::kInvalidIndex;
}

} // namespace

edit::TextureSetKind MaterialPanel::SetKindShown(const edit::EditSession& session, u32 slot, u32 layer,
                                                 u32 map) const {
    const wem::Document& document = session.Document();
    const edit::TextureSetKind kind =
        edit::TextureSetOf(document, session.ModelIndex(), session.Profile(), slot, layer, map).kind;
    // One staged as a keyed set reads as one before its first key.
    const bool staged =
        session.TextureSets().Staged(document.models[session.ModelIndex()], session.Profile(), slot, layer, map);
    return kind == edit::TextureSetKind::Single && staged ? edit::TextureSetKind::Keyed : kind;
}

bool MaterialPanel::CommitLoop(edit::EditSession& session, u32 slot, u32 map,
                               std::span<const edit::LoopFrame> frames) {
    std::string why;
    edit::TextureSetEdit edit = edit::SetTextureLoop(session.Document(), session.ModelIndex(), session.Profile(),
                                                     slot, formLayer_, map, frames, &why);
    if (!why.empty())
        notice_ = why;
    return edit::CommitTextureSet(session, std::move(edit), T("texset.undo.loop"));
}

void MaterialPanel::TextureTrackButton(edit::EditSession& session, u32 slot, const edit::TextureSetView& view) {
    const wem::TrackTarget target = edit::TextureTrack(session.Profile(), slot, formLayer_, formMap_);
    const FormTracks& tracks = FormTracksOf(session, slot);
    std::vector<edit::TrackRow> rows;
    bool keyed = false;
    for (usize i = 0; i < tracks.rows.size(); ++i)
        if (edit::SameTarget(tracks.rows[i].target, target)) {
            rows.push_back(tracks.rows[i]);
            keyed = keyed || tracks.keyed[i];
        }
    if (!CurveButton("##setcurves", keyed))
        return;
    ShowTracks(rows);
    // A loop's keys are on its own clock: the window shows that loop.
    if (view.kind == edit::TextureSetKind::Loop)
        ctx_.app.Edit().SetTimelineClip(view.loop);
}

bool MaterialPanel::BuildTextureSet(edit::EditSession& session, u32 slot, u32 material,
                                    const native::MdxMaterial& block) {
    const wem::Document& document = session.Document();
    const edit::TextureSetView view =
        edit::TextureSetOf(document, session.ModelIndex(), session.Profile(), slot, formLayer_, formMap_);
    if (!view.valid)
        return false;
    const edit::TextureSetKind shown = SetKindShown(session, slot, formLayer_, formMap_);

    // An HD layer has a set for each slot: the combo says whose this is.
    char label[192];
    if (block.layers[formLayer_].isHd) {
        char named[160];
        std::snprintf(named, sizeof(named), T("texset.label.of"), T(kSlotKeys[formMap_]));
        std::snprintf(label, sizeof(label), "%s###texset", named);
    } else {
        std::snprintf(label, sizeof(label), "%s###texset", T("texset.label"));
    }
    bool wrote = false;
    if (ImGui::BeginCombo(label, T(kSetKinds[static_cast<usize>(shown)].key))) {
        for (const SetKind& kind : kSetKinds) {
            const bool picked = ImGui::Selectable(T(kind.key), kind.kind == shown);
            if (kind.tip)
                ImGui::SetItemTooltip("%s", T(kind.tip));
            if (picked && kind.kind != shown) {
                wrote = ChangeSetKind(session, slot, view, shown, kind.kind);
                break;
            }
        }
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip("%s", T("texset.tip"));
    wrote = BuildSetConfirm(session) || wrote;
    if (wrote)
        return true;
    if (shown == edit::TextureSetKind::Loop)
        wrote = BuildLoopSet(session, slot, view);
    else if (shown == edit::TextureSetKind::Keyed)
        wrote = BuildKeyedSet(session, slot, material, block, view);
    // The keyed set's controller combo asks before None drops its keys.
    return track_ui::BuildNoneConfirm(session, setNoneConfirm_) || wrote;
}

bool MaterialPanel::ChangeSetKind(edit::EditSession& session, u32 slot, const edit::TextureSetView& view,
                                  edit::TextureSetKind shown, edit::TextureSetKind to) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const wem::ProfileId profile = session.Profile();
    const u32 layer = formLayer_;
    const u32 map = formMap_;
    edit::TextureSetStaging& staging = session.TextureSets();
    // Leaving a keyed set drops its keys in every animation: asked first.
    if (shown == edit::TextureSetKind::Keyed && view.keys != 0) {
        setConfirm_ = {slot, layer, map, to, view.keys, view.clips};
        return false;
    }
    switch (to) {
    case edit::TextureSetKind::Single:
        staging.Drop(document.models[model], profile, slot, layer, map);
        return edit::CommitTextureSet(session, edit::ClearTextureSet(document, model, profile, slot, layer, map),
                                      T("texset.undo.clear"));
    case edit::TextureSetKind::Loop: {
        // What the set held so far, a frame each.
        std::vector<edit::LoopFrame> frames;
        for (const u32 texture :
             edit::SetTextures(view, staging.Offered(document, model, profile, slot, layer, map)))
            frames.push_back({texture, kNewFrameMs});
        staging.Drop(document.models[model], profile, slot, layer, map);
        return CommitLoop(session, slot, map, frames);
    }
    case edit::TextureSetKind::Keyed: {
        // The loop's textures stay on offer, so the set keeps what it had.
        std::vector<u32> textures;
        for (const edit::LoopFrame& frame : view.frames)
            textures.push_back(frame.texture);
        const bool cleared = edit::CommitTextureSet(
            session, edit::ClearTextureSet(document, model, profile, slot, layer, map), T("texset.undo.clear"));
        staging.Stage(document.models[model], profile, slot, layer, map);
        for (const u32 texture : textures)
            staging.Offer(document, model, profile, slot, layer, map, texture);
        return cleared;
    }
    }
    return false;
}

bool MaterialPanel::BuildSetConfirm(edit::EditSession& session) {
    char title[128];
    std::snprintf(title, sizeof(title), "%s###texsetconfirm", T("ctrl.none.remove"));
    if (setConfirm_.slot != wem::kInvalidIndex && !ImGui::IsPopupOpen(title))
        ImGui::OpenPopup(title);
    bool wrote = false;
    if (ImGui::BeginPopupModal(title, nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings)) {
        char text[256];
        std::snprintf(text, sizeof(text), T("texset.confirm"), static_cast<int>(setConfirm_.keys),
                      static_cast<int>(setConfirm_.clips));
        ImGui::TextUnformatted(text);
        if (ImGui::Button(T("ctrl.none.remove"))) {
            const SetConfirm confirmed = std::exchange(setConfirm_, {});
            ImGui::CloseCurrentPopup();
            wem::Document& document = session.Document();
            const u32 model = session.ModelIndex();
            const wem::ProfileId profile = session.Profile();
            edit::TextureSetStaging& staging = session.TextureSets();
            const edit::TextureSetView view =
                edit::TextureSetOf(document, model, profile, confirmed.slot, confirmed.layer, confirmed.map);
            std::vector<edit::LoopFrame> frames;
            for (const u32 texture :
                 edit::SetTextures(view, staging.Offered(document, model, profile, confirmed.slot, confirmed.layer,
                                                         confirmed.map)))
                frames.push_back({texture, kNewFrameMs});
            staging.Drop(document.models[model], profile, confirmed.slot, confirmed.layer, confirmed.map);
            // A loop takes the set's textures as its frames, the keys going with it.
            wrote = edit::CommitTextureSet(
                session,
                confirmed.to == edit::TextureSetKind::Loop
                    ? edit::SetTextureLoop(document, model, profile, confirmed.slot, confirmed.layer,
                                           confirmed.map, frames)
                    : edit::ClearTextureSet(document, model, profile, confirmed.slot, confirmed.layer,
                                            confirmed.map),
                T(confirmed.to == edit::TextureSetKind::Loop ? "texset.undo.loop" : "texset.undo.clear"));
        }
        ImGui::SameLine();
        if (ImGui::Button(T("app.cancel")) || hotkeys::Pressed(hotkeys::Hotkey::Cancel)) {
            setConfirm_ = {};
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    } else if (setConfirm_.slot != wem::kInvalidIndex && !ImGui::IsPopupOpen(title)) {
        setConfirm_ = {};
    }
    return wrote;
}

bool MaterialPanel::BuildLoopSet(edit::EditSession& session, u32 slot, const edit::TextureSetView& view) {
    const wem::Document& document = session.Document();
    const ImGuiStyle& style = ImGui::GetStyle();
    const f32 line = ImGui::GetFrameHeight();
    const f32 msWidth = ImGui::GetFontSize() * 3.5f;
    std::vector<edit::LoopFrame> frames = view.frames;
    if (frames.empty())
        return false;
    ImGui::Indent();

    // Every frame's time at once; each row holds its own.
    {
        int ms = static_cast<int>(frames.front().ms);
        const bool every = CommittedInt("##frametime", ms, 1, kLongestFrameMs, msWidth);
        ImGui::SameLine(0.0f, style.ItemInnerSpacing.x);
        ImGui::TextUnformatted(T("texset.loop.frame_time"));
        ImGui::SetItemTooltip("%s", T("texset.loop.frame_time.tip"));
        if (every) {
            for (edit::LoopFrame& frame : frames)
                frame.ms = static_cast<u32>(ms);
            ImGui::Unindent();
            return CommitLoop(session, slot, formMap_, frames);
        }
    }
    char summary[160];
    std::snprintf(summary, sizeof(summary), T("texset.loop.summary"), static_cast<int>(frames.size()),
                  static_cast<int>(edit::LoopMs(frames)));
    ImGui::TextDisabled("%s", summary);
    if (view.loopCompany != 0 && view.loop < document.clips.size()) {
        char shared[320];
        std::snprintf(shared, sizeof(shared), T("texset.loop.shared"), document.clips[view.loop].name.c_str(),
                      static_cast<int>(view.loopCompany));
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextDisabled("%s", shared);
        ImGui::PopTextWrapPos();
    }

    // The frames in order: number, picture, texture, time, and its place.
    std::vector<u32> shown;
    shown.reserve(frames.size());
    for (const edit::LoopFrame& frame : frames)
        shown.push_back(frame.texture);
    const usize shared = SharedStem(document, shown);
    const bool scrolls = frames.size() > kLoopRowsShown;
    if (scrolls)
        ImGui::BeginChild("##loopframes", ImVec2(0.0f, static_cast<f32>(kLoopRowsShown) * (line + style.ItemSpacing.y)));
    const f32 numberWidth = ImGui::CalcTextSize("000").x;
    bool changed = false;
    for (u32 i = 0; i < frames.size() && !changed; ++i) {
        ImGui::PushID(static_cast<int>(i));
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%u", i);
        ImGui::SameLine(ImGui::GetCursorPosX() + numberWidth + style.ItemInnerSpacing.x);
        const ImVec2 at = ImGui::GetCursorScreenPos();
        DrawTextureThumbnail(document, frames[i].texture, at.x, at.y, line);
        ImGui::Dummy(ImVec2(line, line));
        ImGui::SameLine(0.0f, style.ItemInnerSpacing.x);
        const f32 tail = msWidth + 3.0f * line + 4.0f * style.ItemInnerSpacing.x;
        u32 texture = frames[i].texture;
        if (SetTextureCombo("##frametexture", document, texture,
                            std::max(ImGui::GetContentRegionAvail().x - tail, line * 2.0f), {}, shared)) {
            frames[i].texture = texture;
            changed = true;
        }
        ImGui::SameLine(0.0f, style.ItemInnerSpacing.x);
        int ms = static_cast<int>(frames[i].ms);
        if (CommittedInt("##framems", ms, 1, kLongestFrameMs, msWidth)) {
            frames[i].ms = static_cast<u32>(ms);
            changed = true;
        }
        ImGui::SetItemTooltip("%s", T("texset.loop.frame_ms.tip"));
        ImGui::SameLine(0.0f, style.ItemInnerSpacing.x);
        ImGui::BeginDisabled(i == 0);
        if (ImGui::ArrowButton("##up", ImGuiDir_Up)) {
            std::swap(frames[i], frames[i - 1]);
            changed = true;
        }
        ImGui::EndDisabled();
        ImGui::SameLine(0.0f, style.ItemInnerSpacing.x);
        ImGui::BeginDisabled(i + 1 >= frames.size());
        if (ImGui::ArrowButton("##down", ImGuiDir_Down)) {
            std::swap(frames[i], frames[i + 1]);
            changed = true;
        }
        ImGui::EndDisabled();
        ImGui::SameLine(0.0f, style.ItemInnerSpacing.x);
        // A loop keeps a frame: Single texture is what removes the set.
        if (track_ui::IconButton("##remove", ui::Icon::Delete, frames.size() > 1)) {
            frames.erase(frames.begin() + i);
            changed = true;
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", T(frames.size() > 1 ? "mat.layer.remove" : "texset.loop.last"));
        ImGui::PopID();
    }
    if (scrolls)
        ImGui::EndChild();
    if (changed) {
        ImGui::Unindent();
        return CommitLoop(session, slot, formMap_, frames);
    }

    if (ImGui::Button(T("texset.loop.add"))) {
        frames.push_back(frames.back());
        ImGui::Unindent();
        return CommitLoop(session, slot, formMap_, frames);
    }
    ImGui::SameLine();
    TextureTrackButton(session, slot, view);
    const bool added = BuildNumberedFrames(session, slot, view);
    ImGui::Unindent();
    return added;
}

bool MaterialPanel::BuildNumberedFrames(edit::EditSession& session, u32 slot, const edit::TextureSetView& view) {
    const wem::Document& document = session.Document();
    const bool open = ImGui::TreeNode(T("texset.loop.numbered"));
    ImGui::SetItemTooltip("%s", T("texset.loop.numbered.tip"));
    if (!open)
        return false;
    const u32 last = view.frames.empty() ? wem::kInvalidIndex : view.frames.back().texture;
    // It starts where the loop leaves off: Water0003 after a last frame of
    // Water0002. A loop that counts some other way (Water43-0, Water44-0) is
    // not guessed at: the field starts on its last frame's own path.
    if (numberedSlot_ != slot || numberedLayer_ != formLayer_ || numberedMap_ != formMap_) {
        numberedSlot_ = slot;
        numberedLayer_ = formLayer_;
        numberedMap_ = formMap_;
        numberedFirst_.clear();
        if (last < document.textures.size()) {
            const std::string& path = document.textures[last].path;
            const std::vector<std::string> next = edit::NumberedPaths(path, 2);
            bool counts = next.size() == 2;
            if (counts && view.frames.size() > 1) {
                const u32 before = view.frames[view.frames.size() - 2].texture;
                const std::vector<std::string> run =
                    before < document.textures.size() ? edit::NumberedPaths(document.textures[before].path, 2)
                                                      : std::vector<std::string>{};
                counts = run.size() == 2 && run[1] == path;
            }
            numberedFirst_ = counts ? next[1] : path;
            numberedMs_ = static_cast<int>(view.frames.back().ms);
        }
    }
    // The section is indented twice: the fields leave their labels room.
    f32 labels = 0.0f;
    for (const char* key : {"texset.loop.first", "texset.loop.count", "texset.loop.frame_time"})
        labels = std::max(labels, ImGui::CalcTextSize(T(key)).x);
    ImGui::PushItemWidth(-(labels + ImGui::GetStyle().ItemInnerSpacing.x));
    ImGui::InputText(T("texset.loop.first"), &numberedFirst_);
    // One file is where the run starts; several are the run (`ApplyPick`).
    if (ImGui::Button(T("tex.field.browse_storage"))) {
        pickPurpose_ = PickPurpose::LoopFirst;
        pickMap_ = {slot, formLayer_, formMap_};
        ctx_.app.Explorer().BeginPickMany(
            [this](const std::vector<std::string>& paths) {
                pickedPaths_ = paths;
                pickArrived_ = true;
            },
            StorageExplorerHost::PickKind::Texture, session.Profile());
    }
    ImGui::SetItemTooltip("%s", T("texset.loop.browse.tip"));
    ImGui::SameLine();
    const char* diskRefusal = DiskPickRefusalKey();
    ImGui::BeginDisabled(diskRefusal != nullptr);
    if (ImGui::Button(T("tex.field.browse_disk"))) {
        pickPurpose_ = PickPurpose::LoopFirst;
        pickMap_ = {slot, formLayer_, formMap_};
        NewTextureFromDisk();
    }
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("%s", T(diskRefusal ? diskRefusal : "texset.loop.browse.tip"));
    ImGui::InputInt(T("texset.loop.count"), &numberedCount_);
    numberedCount_ = std::clamp(numberedCount_, 1, kMostNumberedFrames);
    ImGui::InputInt(T("texset.loop.frame_time"), &numberedMs_);
    numberedMs_ = std::clamp(numberedMs_, 1, kLongestFrameMs);
    ImGui::PopItemWidth();

    const std::vector<std::string> paths = edit::NumberedPaths(numberedFirst_, static_cast<u32>(numberedCount_));
    ImGui::PushTextWrapPos(0.0f);
    if (paths.empty()) {
        ImGui::TextDisabled("%s", T("texset.loop.numbered.none"));
    } else {
        char range[640];
        std::snprintf(range, sizeof(range), T("texset.loop.numbered.range"), paths.front().c_str(),
                      paths.back().c_str());
        ImGui::TextDisabled("%s", range);
    }
    ImGui::PopTextWrapPos();
    bool wrote = false;
    ImGui::BeginDisabled(paths.empty());
    if (ImGui::Button(T("texset.loop.numbered.add"))) {
        // Wrapped as the loop's last frame is: a run is one picture over time.
        const u32 flags = last < document.textures.size() ? document.textures[last].flags : 0x3u;
        std::string why;
        edit::TextureSetEdit edit =
            edit::AppendLoopFrames(session.Document(), session.ModelIndex(), session.Profile(), slot, formLayer_,
                                   formMap_, paths, flags, static_cast<u32>(numberedMs_), &why);
        if (!why.empty())
            notice_ = why;
        wrote = edit::CommitTextureSet(session, std::move(edit), T("texset.undo.loop"));
        // The next run starts after this one.
        if (wrote)
            numberedSlot_ = wem::kInvalidIndex;
    }
    ImGui::EndDisabled();
    ImGui::TreePop();
    return wrote;
}

bool MaterialPanel::BuildKeyedSet(edit::EditSession& session, u32 slot, u32 material,
                                  const native::MdxMaterial& block, const edit::TextureSetView& view) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const wem::ProfileId profile = session.Profile();
    const u32 layer = formLayer_;
    const u32 map = formMap_;
    const ImGuiStyle& style = ImGui::GetStyle();
    const f32 line = ImGui::GetFrameHeight();
    edit::TextureSetStaging& staging = session.TextureSets();
    // The default, the textures the keys name, then the ones on offer.
    const std::vector<u32> textures =
        edit::SetTextures(view, staging.Offered(document, model, profile, slot, layer, map));

    // What each row says of itself — how many keys name it, or that it is the
    // default or not keyed yet — measured first so the combos line up.
    std::vector<std::string> notes(textures.size());
    f32 noteWidth = 0.0f;
    for (usize i = 0; i < textures.size(); ++i) {
        const edit::SetMember* member = i < view.members.size() ? &view.members[i] : nullptr;
        if (member && member->keys != 0) {
            char count[96];
            std::snprintf(count, sizeof(count), T("texset.keyed.keys"), static_cast<int>(member->keys));
            notes[i] = count;
        } else {
            notes[i] = T(i == 0 ? "texset.keyed.default" : "texset.keyed.unkeyed");
        }
        noteWidth = std::max(noteWidth, ImGui::CalcTextSize(notes[i].c_str()).x);
    }

    const usize shared = SharedStem(document, textures);
    ImGui::Indent();
    bool wrote = false;
    for (u32 i = 0; i < textures.size() && !wrote; ++i) {
        const u32 texture = textures[i];
        const edit::SetMember* member = i < view.members.size() ? &view.members[i] : nullptr;
        const bool keyed = member && member->keys != 0;
        ImGui::PushID(static_cast<int>(i));
        // The default: what an animation shows until it keys another.
        const bool makeDefault = ImGui::RadioButton("##default", i == 0) && i != 0;
        ImGui::SetItemTooltip("%s", T("texset.keyed.default.tip"));
        ImGui::SameLine(0.0f, style.ItemInnerSpacing.x);
        const ImVec2 at = ImGui::GetCursorScreenPos();
        DrawTextureThumbnail(document, texture, at.x, at.y, line);
        ImGui::Dummy(ImVec2(line, line));
        ImGui::SameLine(0.0f, style.ItemInnerSpacing.x);
        const f32 avail = ImGui::GetContentRegionAvail().x;
        const f32 right = ImGui::GetCursorPosX() + avail;
        const f32 tail = std::min(noteWidth, avail * 0.45f) + line + 2.0f * style.ItemInnerSpacing.x;
        u32 picked = texture;
        const bool replaced =
            SetTextureCombo("##member", document, picked, std::max(avail - tail, line * 2.0f), textures, shared);
        ImGui::SameLine(0.0f, style.ItemInnerSpacing.x);
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%s", notes[i].c_str());
        if (keyed) {
            char usage[200];
            std::snprintf(usage, sizeof(usage), T("texset.keyed.usage"), static_cast<int>(member->keys),
                          static_cast<int>(member->clips));
            ImGui::SetItemTooltip("%s", usage);
        } else if (i != 0) {
            ImGui::SetItemTooltip("%s", T("texset.keyed.unkeyed.tip"));
        }
        bool removed = false;
        if (i != 0) {
            ImGui::SameLine(right - line);
            removed = track_ui::IconButton("##remove", ui::Icon::Delete);
            ImGui::SetItemTooltip("%s", T(keyed ? "texset.keyed.remove.tip" : "mat.layer.remove"));
        }
        ImGui::PopID();

        if (makeDefault) {
            // The one it was stays in the set: on offer, when no key names it.
            // This one stays on offer too, so an Undo finds it still listed.
            staging.Offer(document, model, profile, slot, layer, map, view.texture);
            native::MdxMaterial edited = block;
            edit::SetMapOfLayer(edited.layers[layer], map, texture);
            DiscreteWrite(session, material, edited);
            wrote = true;
        } else if (replaced && member) {
            // Another texture in its place: every key naming it follows, and
            // the map's own texture when it is the default.
            wrote = edit::CommitTextureSet(
                session, edit::ReplaceSetTexture(document, model, profile, slot, layer, map, texture, picked),
                T("texset.undo.replace"));
        } else if (replaced) {
            staging.Withdraw(document, model, profile, slot, layer, map, texture);
            staging.Offer(document, model, profile, slot, layer, map, picked);
        } else if (removed && keyed) {
            // Out of the set: its keys show the default instead.
            wrote = edit::CommitTextureSet(
                session, edit::ReplaceSetTexture(document, model, profile, slot, layer, map, texture, view.texture),
                T("texset.undo.replace"));
        } else if (removed) {
            staging.Withdraw(document, model, profile, slot, layer, map, texture);
        }
    }
    if (wrote) {
        ImGui::Unindent();
        return true;
    }

    // Add: any texture of the document the set does not hold yet.
    ImGui::SetNextItemWidth(ImGui::CalcTextSize(T("texset.keyed.add")).x + line * 2.0f);
    if (ImGui::BeginCombo("##addmember", T("texset.keyed.add"))) {
        for (u32 t = 0; t < document.textures.size(); ++t) {
            if (std::find(textures.begin(), textures.end(), t) != textures.end())
                continue;
            if (ImGui::Selectable(TextureLabel(document, t).c_str()))
                staging.Offer(document, model, profile, slot, layer, map, t);
            if (!document.textures[t].path.empty() && ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", document.textures[t].path.c_str());
        }
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip("%s", T("texset.keyed.add.tip"));

    // Its keys: None or Don't Interpolate, which is all a texture's track takes
    // (CURVE §6.1), and the Curve Editor where they are set. The track's own
    // combo keys the timeline's animation, and this workspace may never have
    // shown a timeline: the first key lands in the model's first animation then.
    const wem::TrackTarget target = edit::TextureTrack(profile, slot, layer, map);
    const wem::AnimChannel* channel = edit::FindChannel(document.models[model], target);
    const edit::Controller current =
        channel ? edit::ControllerOf(document, model, *channel) : edit::Controller::None;
    const edit::TimelineClips clips = edit::ListTimelineClips(document, model);
    u32 clip = session.Timeline().clip;
    if (std::find(clips.animations.begin(), clips.animations.end(), clip) == clips.animations.end())
        clip = clips.animations.empty() ? wem::kInvalidIndex : clips.animations.front();
    ImGui::SetNextItemWidth(track_ui::ControllerComboWidth());
    if (ImGui::BeginCombo(T("timeline.controller"), T(track_ui::ControllerNameKey(current)))) {
        if (ImGui::Selectable(T("ctrl.none"), current == edit::Controller::None) &&
            current != edit::Controller::None && channel) {
            // None drops the keys everywhere: asked first (CURVE §6.2).
            setNoneConfirm_.channel = channel->id;
            setNoneConfirm_.effect = edit::PreviewNone(document, model, channel->id);
            setNoneConfirm_.name = T(kMapTrackKeys[map]);
        }
        const bool keyable = current != edit::Controller::None || clip != wem::kInvalidIndex;
        ImGui::BeginDisabled(!keyable);
        if (ImGui::Selectable(T("ctrl.step"), current == edit::Controller::Step) &&
            current != edit::Controller::Step) {
            wrote = session.Commit(current == edit::Controller::None
                                       ? edit::AnimateTrack(document, model, clip, target, wem::geom::AttrType::U32,
                                                            edit::Controller::Step)
                                       : edit::SetController(document, model, channel->id, edit::Controller::Step));
        }
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            if (!keyable)
                ImGui::SetTooltip("%s", T("timeline.refused.no_animation"));
            else if (current == edit::Controller::None)
                ImGui::SetTooltip("%s", T("ctrl.animate.tip"));
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    TextureTrackButton(session, slot, view);
    ImGui::Unindent();
    return wrote;
}

void MaterialPanel::BuildAnimation(edit::EditSession& session, u32 slot) {
    if (!ImGui::CollapsingHeader(T("mat.section.animation")))
        return;
    const std::vector<edit::LayerAnimation> layers =
        edit::AnimationOfSlot(session.Document(), session.ModelIndex(), session.Profile(), slot);
    bool any = false;
    for (u32 i = 0; i < layers.size(); ++i) {
        const edit::LayerAnimation& layer = layers[i];
        if (!layer.any())
            continue;
        any = true;
        char title[64];
        std::snprintf(title, sizeof(title), T("mat.layer.row"), static_cast<int>(i));
        ImGui::TextUnformatted(title);
        const auto line = [](const char* key, u32 clips) {
            if (clips == 0)
                return;
            char count[64];
            std::snprintf(count, sizeof(count), T("mat.anim.sequences"), static_cast<int>(clips));
            ImGui::BulletText("%s: %s", T(key), count);
        };
        line("mat.anim.alpha", layer.alpha);
        line("mat.anim.flipbook", layer.flipbook);
        line("mat.anim.emissive", layer.emissive);
        line("mat.anim.fresnel_colour", layer.fresnelColour);
        line("mat.anim.fresnel_opacity", layer.fresnelOpacity);
        line("mat.anim.fresnel_team", layer.fresnelTeam);
        line("mat.anim.uv", layer.uv);
    }
    if (!any)
        ImGui::TextDisabled("%s", T("mat.anim.none"));
}

const MaterialPanel::FormTracks& MaterialPanel::FormTracksOf(edit::EditSession& session, u32 slot) {
    FormTracks& tracks = formTracks_;
    if (tracks.session == &session && tracks.slot == slot && tracks.revision == session.Revision() &&
        tracks.profile == session.Profile())
        return tracks;
    tracks.session = &session;
    tracks.slot = slot;
    tracks.revision = session.Revision();
    tracks.profile = session.Profile();
    const wem::Document& document = session.Document();
    tracks.rows = edit::MaterialTracks(document, session.ModelIndex(), session.Profile(), slot);
    tracks.keyed.assign(tracks.rows.size(), false);
    for (usize i = 0; i < tracks.rows.size(); ++i)
        if (tracks.rows[i].channel != edit::kNoChannel)
            tracks.keyed[i] = edit::ClipsKeying(document, session.ModelIndex(), tracks.rows[i].channel).Keyed();
    return tracks;
}

void MaterialPanel::ShowTracks(std::span<const edit::TrackRow> rows) {
    if (rows.empty())
        curveEditor_.OpenTool();
    else
        curveEditor_.OpenTrack(rows);
}

bool MaterialPanel::CurveButton(const char* id, bool keyed) {
    const bool clicked = track_ui::IconButton(id, ui::Icon::Curve);
    if (!keyed) {
        ImGui::SetItemTooltip("%s", T("mat.field.texture_animation.curves"));
        return clicked;
    }
    ImGui::GetWindowDrawList()->AddRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(),
                                        ui::ChromeInk(IM_COL32(235, 90, 80, 255)), ImGui::GetStyle().FrameRounding, 0,
                                        2.0f);
    ImGui::SetItemTooltip("%s\n%s", T("mat.field.texture_animation.curves"), T("mat.field.keyed.tip"));
    return clicked;
}

void MaterialPanel::TrackButton(edit::EditSession& session, u32 slot, wem::TrackTarget::Kind kind, u32 sub,
                                wem::Channel channel, bool fileKeyed, u32 subs) {
    const FormTracks& tracks = FormTracksOf(session, slot);
    const auto shown = [&](const wem::TrackTarget& target) {
        return target.kind == kind && target.channel == channel && target.sub >= sub && target.sub - sub < subs;
    };
    usize first = tracks.rows.size();
    bool keyed = false;
    for (usize i = 0; i < tracks.rows.size(); ++i)
        if (shown(tracks.rows[i].target)) {
            first = std::min(first, i);
            keyed = keyed || tracks.keyed[i];
        }
    if (first == tracks.rows.size()) {
        material_ui::KeyedBadge(fileKeyed);
        return;
    }
    ImGui::SameLine();
    ImGui::PushID(static_cast<int>(first));
    const bool clicked = CurveButton("##curves", keyed);
    ImGui::PopID();
    if (!clicked)
        return;
    std::vector<edit::TrackRow> rows;
    for (const edit::TrackRow& row : tracks.rows)
        if (shown(row.target))
            rows.push_back(row);
    ShowTracks(rows);
}

void MaterialPanel::FeatureTrackButton(edit::EditSession& session, u32 slot, u32 ordinal, wem::FeatureKind kind,
                                       wem::Channel channel, bool fileKeyed) {
    if (ordinal == wem::kInvalidIndex) {
        material_ui::KeyedBadge(fileKeyed);
        return;
    }
    if (const u32 feature = FeatureOf(session, slot, ordinal, kind); feature != wem::kInvalidIndex) {
        TrackButton(session, slot, wem::TrackTarget::Kind::MaterialFeature, feature, channel, fileKeyed);
        return;
    }
    // A texture animation is made on the spot, as the layer heading's menu
    // makes one, and so is a fresnel: the form shows its fields only on a
    // layer whose shader reads one.
    if (kind != wem::FeatureKind::UvAnimation && kind != wem::FeatureKind::Fresnel) {
        material_ui::KeyedBadge(fileKeyed);
        return;
    }
    ImGui::SameLine();
    ImGui::PushID(static_cast<int>(channel));
    const bool clicked = CurveButton("##addcurves", fileKeyed);
    ImGui::PopID();
    if (!clicked)
        return;
    if (kind == wem::FeatureKind::Fresnel)
        session.Commit(edit::AddFresnel(session.Document(), session.ModelIndex(), session.Profile(), slot, ordinal));
    else
        session.Commit(
            edit::AddTextureAnimation(session.Document(), session.ModelIndex(), session.Profile(), slot, ordinal));
    const u32 added = FeatureOf(session, slot, ordinal, kind);
    for (const edit::TrackRow& row : FormTracksOf(session, slot).rows)
        if (row.target.kind == wem::TrackTarget::Kind::MaterialFeature && row.target.sub == added &&
            row.target.channel == channel) {
            const edit::TrackRow shown = row;
            ShowTracks(std::span<const edit::TrackRow>(&shown, 1));
            return;
        }
}

void MaterialPanel::MaterialCurves(edit::EditSession& session, u32 slot, u32 sub, wem::Channel channel,
                                   bool fileKeyed, u32 subs) {
    TrackButton(session, slot, wem::TrackTarget::Kind::MaterialLayer, sub, channel, fileKeyed, subs);
}

void MaterialPanel::FresnelCurves(edit::EditSession& session, u32 slot, u32 ordinal, wem::Channel channel,
                                  bool fileKeyed) {
    FeatureTrackButton(session, slot, ordinal, wem::FeatureKind::Fresnel, channel, fileKeyed);
}

} // namespace whiteout::flakes
