#include "ui/workspaces/animations/tvanim_window.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/material_edits.h"
#include "edit/profile_edits.h"
#include "edit/timeline_state.h"
#include "edit/tvanim_state.h"
#include "edit/uv_pick.h"
#include "imgui_theme.h"
#include "localization.h"
#include "ui/form_kit.h"
#include "ui/hotkeys.h"
#include "ui/live_layer_uv.h"
#include "ui/services/animation_manager.h"
#include "ui/services/curve_editor.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/workspace_layout.h"

#include <whiteout/models/wem/native/mdx_native.h>

#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;
using edit::TvTrack;

using form_kit::T;

constexpr f32 kPi = 3.14159265358979f;
constexpr TvTrack kTracks[] = {TvTrack::Translation, TvTrack::Rotation, TvTrack::Scale};
/// The set at the playhead, and under it the set's own UVs.
constexpr ImU32 kSetOutline = IM_COL32(170, 190, 220, 230);
constexpr ImU32 kSetWire = IM_COL32(170, 190, 220, 70);
constexpr ImU32 kSetFill = IM_COL32(120, 160, 220, 34);
constexpr ImU32 kGhost = IM_COL32(255, 255, 255, 110);
constexpr ImU32 kCentre = IM_COL32(255, 255, 255, 170);
/// Past these the canvas leaves a set's wire, then its fill, out: an HD mesh
/// is tens of thousands of edges a frame, and the outlines still say where
/// the set lies.
constexpr usize kMostWire = 2 * 24000;
constexpr usize kMostFill = 3 * 24000;
constexpr usize kMostDashed = 2 * 1500;
/// MDX filter modes in file order, as the Materials form names them.
constexpr const char* kFilterKeys[] = {
    "edit.filter.none",      "edit.filter.alpha_key", "edit.filter.blend",     "edit.filter.additive",
    "edit.filter.add_alpha", "edit.filter.modulate",  "edit.filter.modulate2x",
};

ImVec2 Im(const Vector2f& v) {
    return ImVec2(v.x, v.y);
}
Vector2f Vec(ImVec2 v) {
    return Vector2f{v.x, v.y};
}
usize IndexOf(TvTrack track) {
    return static_cast<usize>(track);
}

uv_gizmo::Mode ModeOf(edit::TvGizmoMode gizmo) {
    return gizmo == edit::TvGizmoMode::Move     ? uv_gizmo::Mode::Move
           : gizmo == edit::TvGizmoMode::Rotate ? uv_gizmo::Mode::Rotate
           : gizmo == edit::TvGizmoMode::Scale  ? uv_gizmo::Mode::Scale
                                                : uv_gizmo::Mode::All;
}

edit::TvTool ToolOf(uv_gizmo::Mode mode) {
    return mode == uv_gizmo::Mode::Rotate ? edit::TvTool::Rotate
           : mode == uv_gizmo::Mode::Scale ? edit::TvTool::Scale
                                           : edit::TvTool::Move;
}

/// A texture's name as a layer's row shows it: the file without its folders
/// and its extension.
std::string TextureName(const wem::Document& document, u32 texture) {
    if (texture >= document.textures.size())
        return {};
    std::string name = document.textures[texture].path;
    if (const usize slash = name.find_last_of("/\\"); slash != std::string::npos)
        name.erase(0, slash + 1);
    if (const usize dot = name.find_last_of('.'); dot != std::string::npos)
        name.erase(dot);
    return name;
}

/// What a material's layers hold: 2 a keyed texture animation, 1 one that is
/// added and not keyed, 0 none.
u32 MarkOf(const wem::Document& document, u32 model, wem::ProfileId profile, u32 slot, u32 ordinal = ~0u) {
    const wem::Material* material = wem::Resolve(document.models[model], slot, profile);
    u32 mark = 0;
    for (const wem::MaterialFeature& feature : material ? material->Common().features : std::vector<wem::MaterialFeature>{}) {
        if (feature.kind() != wem::FeatureKind::UvAnimation || (ordinal != ~0u && feature.layer != ordinal))
            continue;
        mark = std::max(mark, 1u);
        for (const wem::AnimChannel& channel : document.models[model].animChannels.channels)
            if (channel.target.kind == wem::TrackTarget::Kind::MaterialFeature &&
                channel.target.material.profile == profile && channel.target.material.slot == slot &&
                channel.target.sub == feature.id && wem::KeyedAnywhere(document, model, channel.id))
                mark = 2;
    }
    return mark;
}

/// The mark, as the track bar draws a key: filled where keyed, hollow where
/// the texture animation is added and nothing keys it.
void DrawMark(u32 mark) {
    if (mark == 0)
        return;
    const ImVec2 lo = ImGui::GetItemRectMin();
    const ImVec2 hi = ImGui::GetItemRectMax();
    const f32 r = ImGui::GetTextLineHeight() * 0.26f;
    const ImVec2 c(hi.x - r * 2.2f, (lo.y + hi.y) * 0.5f);
    const ImU32 ink = ImGui::GetColorU32(ImGuiCol_Text);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 q[4] = {ImVec2(c.x, c.y - r), ImVec2(c.x + r, c.y), ImVec2(c.x, c.y + r), ImVec2(c.x - r, c.y)};
    if (mark == 2)
        dl->AddQuadFilled(q[0], q[1], q[2], q[3], ink);
    else
        dl->AddQuad(q[0], q[1], q[2], q[3], ink, 1.0f);
}

/// "2 · Additive · Water_Flow": the layer's number in the file, how it meets
/// what is under it where the material says, and its texture.
std::string LayerLabel(const wem::Document& document, u32 model, wem::ProfileId profile, u32 slot,
                       const edit::TvLayer& layer, u32 texture) {
    std::string label = std::to_string(layer.layer + 1);
    const wem::Material* material = wem::Resolve(document.models[model], slot, profile);
    const auto* block = material ? std::get_if<wem::native::MdxMaterial>(&material->Native()) : nullptr;
    if (block && layer.ordinal < block->layers.size()) {
        const u32 filter = static_cast<u32>(block->layers[layer.ordinal].filterMode);
        if (filter < std::size(kFilterKeys))
            label += std::string(" \xC2\xB7 ") + T(kFilterKeys[filter]);
    }
    if (const std::string name = TextureName(document, texture); !name.empty())
        label += " \xC2\xB7 " + name;
    return label;
}

/// Where @p channel's keys live: the first clip that keys it.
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

bool TvAnimWindowUp(const ViewerApp& app) {
    const DocumentState& state = app.Documents().ActiveState();
    const edit::EditSession* session = app.Edit().Session();
    if (state.mode != ViewerMode::Edit || state.workspace != Workspace::Animations || !session ||
        !app.Playback().FocusActor() || !edit::TvGameOf(session->Profile()))
        return false;
    return const_cast<edit::EditSession&>(*session).State<edit::TvAnimState>().open;
}

TvAnimWindow::TvAnimWindow(UiContext& ctx, CurveEditor& curves, AnimationManager& sequences)
    : ctx_(ctx), curves_(curves), sequences_(sequences) {}
TvAnimWindow::~TvAnimWindow() = default;

void TvAnimWindow::EndFrame() {
    backdrop_.EndFrame();
}

bool TvAnimWindow::GestureOpen(const edit::EditSession& session) const {
    return gesture_ && gesture_->open && session.HostToken() == gesture_.get();
}

bool TvAnimWindow::Dragging() const {
    const edit::EditSession* session = ctx_.app.Edit().Session();
    return session && GestureOpen(*session);
}

bool TvAnimWindow::HandleKeys() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!hovered_ || !session)
        return false;
    edit::TvAnimState& state = session->State<edit::TvAnimState>();
    static constexpr std::pair<hotkeys::Hotkey, edit::TvGizmoMode> kGizmos[] = {
        {hotkeys::Hotkey::Move, edit::TvGizmoMode::Move},
        {hotkeys::Hotkey::Rotate, edit::TvGizmoMode::Rotate},
        {hotkeys::Hotkey::Scale, edit::TvGizmoMode::Scale},
    };
    for (const auto& [hotkey, gizmo] : kGizmos)
        if (hotkeys::Pressed(hotkey)) {
            // One of the three alone, or with its key again all of them.
            state.gizmo = state.gizmo == gizmo ? edit::TvGizmoMode::All : gizmo;
            return true;
        }
    if (hotkeys::Pressed(hotkeys::Hotkey::UvSelectTool)) {
        state.gizmo = edit::TvGizmoMode::None;
        return true;
    }
    if (hotkeys::Pressed(hotkeys::Hotkey::FrameWindow)) {
        Frame();
        return true;
    }
    return false;
}

void TvAnimWindow::Choose(edit::EditSession& session, edit::TvAnimState& state, const edit::TvGame& game) {
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const wem::ProfileId profile = session.Profile();
    const wem::Model& source = document.models[model];
    const auto featureOn = [&](u32 slot, u32 ordinal) {
        const wem::Material* material = wem::Resolve(source, slot, profile);
        const wem::MaterialFeature* feature =
            material ? wem::FindFeature(material->Common().features, wem::FeatureKind::UvAnimation, ordinal) : nullptr;
        return feature ? feature->id : wem::kInvalidIndex;
    };
    const auto firstLayer = [&](u32 slot) {
        const std::vector<edit::TvLayer> layers = game.layers(document, model, profile, slot);
        return layers.empty() ? wem::kInvalidIndex : layers.front().ordinal;
    };

    if (wem::Resolve(source, state.slot, profile)) {
        // It stays on the texture animation it showed, by the feature's id,
        // through whatever renumbered the layers; a feature that is gone
        // leaves it on the layer when that still stands, else on the first.
        const wem::Material* material = wem::Resolve(source, state.slot, profile);
        if (state.feature != wem::kInvalidIndex)
            for (const wem::MaterialFeature& feature : material->Common().features)
                if (feature.id == state.feature && feature.kind() == wem::FeatureKind::UvAnimation)
                    state.ordinal = feature.layer;
        if (!edit::ResolveTvSubject(document, model, game, profile, state.slot, state.ordinal).Valid())
            state.ordinal = firstLayer(state.slot);
        state.feature = featureOn(state.slot, state.ordinal);
        return;
    }
    // The first layer that has a texture animation, else the first material's
    // first layer.
    state.slot = wem::kInvalidIndex;
    state.ordinal = wem::kInvalidIndex;
    state.feature = wem::kInvalidIndex;
    u32 fallback = wem::kInvalidIndex;
    for (u32 slot = 0; slot < source.materialSlots.size(); ++slot) {
        const wem::Material* material = wem::Resolve(source, slot, profile);
        if (!material)
            continue;
        if (fallback == wem::kInvalidIndex)
            fallback = slot;
        for (const edit::TvLayer& layer : game.layers(document, model, profile, slot))
            if (featureOn(slot, layer.ordinal) != wem::kInvalidIndex && state.slot == wem::kInvalidIndex) {
                state.slot = slot;
                state.ordinal = layer.ordinal;
            }
    }
    if (state.slot == wem::kInvalidIndex && fallback != wem::kInvalidIndex) {
        state.slot = fallback;
        state.ordinal = firstLayer(fallback);
    }
    state.feature = featureOn(state.slot, state.ordinal);
}

void TvAnimWindow::Build() {
    hovered_ = false;
    edit::EditSession* session = ctx_.app.Edit().Session();
    const UiContext::TvAnimRequest request = ctx_.tvAnim;
    ctx_.tvAnim = {};
    const edit::TvGame* game = session ? edit::TvGameOf(session->Profile()) : nullptr;
    if (session && game && request.raised) {
        edit::TvAnimState& state = session->State<edit::TvAnimState>();
        state.open = request.toggle ? !state.open : true;
        if (request.slot != ~0u) {
            state.slot = request.slot;
            state.ordinal = request.ordinal;
            state.feature = wem::kInvalidIndex;
            takeBar_ = true;
        }
        if (state.open)
            ui::RevealLeftPanel(ui::LeftPanel::TvAnim);
        // Opened to remove: the question is raised once the layer is resolved.
        removeAsked_ = request.remove && state.open;
        removeEffect_ = {};
    }
    const bool up = session && game && TvAnimWindowUp(ctx_.app);
    ctx_.liveLayerUv.Tick(ctx_.app, session, up);
    if (!up) {
        // Left behind by a tab or a workspace change: the drag is put back.
        if (session && GestureOpen(*session))
            EndGesture(*session, false);
        gesture_.reset();
        gizmoDrag_ = fieldDrag_ = false;
        armed_ = {};
        return;
    }
    edit::TvAnimState& state = session->State<edit::TvAnimState>();
    // An Undo cancelled the drag, or a command settled it: it is over here
    // too, and the view keeps what it showed until the rebuild or the next
    // write says otherwise.
    if (gesture_ && !GestureOpen(*session)) {
        gesture_.reset();
        gizmoDrag_ = fieldDrag_ = false;
        ctx_.liveLayerUv.Hold(*session);
    }
    Choose(*session, state, *game);

    const wem::Document& document = session->Document();
    const u32 model = session->ModelIndex();
    frame_.game = game;
    frame_.clip = session->Timeline().clip;
    frame_.ms = session->Timeline().ms;
    frame_.when = ctx_.app.Edit().PlayheadTime();
    frame_.playing = ctx_.app.Edit().TimelinePlaying();
    frame_.layers = game->layers(document, model, session->Profile(), state.slot);
    frame_.subject = edit::ResolveTvSubject(document, model, *game, session->Profile(), state.slot, state.ordinal);
    frame_.values = edit::SampleTv(document, model, *game, frame_.subject, frame_.when);
    // The track bar follows what was acted on last (§6.3). A layer with no
    // texture animation has no keys to show, and leaves the bar where it is.
    if (takeBar_)
        edit::TakeTrackBar(session->Timeline(), frame_.subject);
    takeBar_ = false;
    if (removeAsked_ && removeEffect_.keys == 0 && !removeEffect_.rate) {
        removeEffect_ = edit::PreviewTvRemove(document, model, frame_.subject);
        removeAsked_ = frame_.subject.HasFeature();
    }

    const bool visible = ui::BeginLeftPanel(ctx_.app, T("tvanim.title"),
                                            ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse,
                                            ui::LeftPanel::TvAnim);
    if (visible) {
        if (ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
            takeBar_ = true;
        BuildHeader(*session, state);
        BuildToolStrip(state);
        ImGui::SameLine();
        // Under the canvas: the three rows and the notice's line.
        const f32 below = ImGui::GetFrameHeightWithSpacing() * 4.0f + ImGui::GetStyle().ItemSpacing.y;
        BuildCanvas(*session, state, below);
        BuildRows(*session);
        BuildNotice(*session, state);
        BuildRemoveConfirm(*session);
        track_ui::BuildNoneConfirm(*session, noneConfirm_);
    }
    ImGui::End();
}

// ---- The header (§2.2, §2.3, §3) -------------------------------------------------------

void TvAnimWindow::BuildHeader(edit::EditSession& session, edit::TvAnimState& state) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const wem::ProfileId profile = session.Profile();
    const wem::Model& source = document.models[model];
    const edit::TvSubject& subject = frame_.subject;
    const ImGuiStyle& style = ImGui::GetStyle();
    const f32 avail = ImGui::GetContentRegionAvail().x;
    const bool busy = GestureOpen(session);

    // Two combos, because a layer is named by both.
    ImGui::BeginDisabled(busy);
    ImGui::SetNextItemWidth(avail * 0.24f);
    const std::string material = state.slot < source.materialSlots.size() ? source.materialSlots[state.slot] : std::string();
    if (ImGui::BeginCombo("##tvmaterial", material.c_str())) {
        for (u32 slot = 0; slot < source.materialSlots.size(); ++slot) {
            if (!wem::Resolve(source, slot, profile))
                continue;
            ImGui::PushID(static_cast<int>(slot));
            if (ImGui::Selectable(source.materialSlots[slot].c_str(), slot == state.slot) && slot != state.slot) {
                state.slot = slot;
                state.ordinal = wem::kInvalidIndex;
                state.feature = wem::kInvalidIndex;
                frameNext_ = true;
                takeBar_ = true;
            }
            DrawMark(MarkOf(document, model, profile, slot));
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("tvanim.material"));

    ImGui::SameLine();
    // The layer's row is the long one: it takes what the buttons leave.
    const f32 buttons = ImGui::CalcTextSize(T("tvanim.convert")).x + ImGui::CalcTextSize(T("tvanim.remove")).x +
                        style.FramePadding.x * 4.0f + style.ItemSpacing.x * 3.0f;
    ImGui::SetNextItemWidth(std::max(avail * 0.30f, avail * 0.76f - buttons));
    std::string current;
    if (const edit::TvLayer* layer = edit::FindTvLayer(frame_.layers, state.ordinal))
        current = LayerLabel(document, model, profile, state.slot, *layer, subject.texture);
    if (ImGui::BeginCombo("##tvlayer", current.c_str())) {
        for (const edit::TvLayer& layer : frame_.layers) {
            const edit::TvSubject listed =
                edit::ResolveTvSubject(document, model, *frame_.game, profile, state.slot, layer.ordinal);
            const std::string label = LayerLabel(document, model, profile, state.slot, layer, listed.texture);
            // A layer the tool is not offered on is listed, dimmed, with why.
            const char* refused = edit::TvRefusalKey(listed.refusal);
            ImGui::PushID(static_cast<int>(layer.ordinal));
            ImGui::BeginDisabled(refused != nullptr);
            if (ImGui::Selectable(label.c_str(), layer.ordinal == state.ordinal) && layer.ordinal != state.ordinal) {
                state.ordinal = layer.ordinal;
                state.feature = listed.feature;
                frameNext_ = true;
                takeBar_ = true;
            }
            ImGui::EndDisabled();
            DrawMark(MarkOf(document, model, profile, state.slot, layer.ordinal));
            if (refused && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("%s", T(refused));
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("tvanim.layer"));

    // Add, or Convert to Keys where the layer states a rate, and Remove.
    ImGui::SameLine();
    const bool offered = subject.Valid() && subject.refusal == edit::TvRefusal::None;
    if (subject.HasFeature() && subject.AnyRate()) {
        if (ImGui::Button(T("tvanim.convert")))
            edit::CommitTvConvert(session, *frame_.game, subject, T("tvanim.undo.convert"));
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", T("tvanim.convert.tip"));
    } else {
        ImGui::BeginDisabled(!offered || subject.HasFeature());
        if (ImGui::Button(T("tvanim.add"))) {
            session.Commit(edit::AddTextureAnimation(document, model, profile, state.slot, state.ordinal));
            takeBar_ = true;
        }
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            const char* refused = edit::TvRefusalKey(subject.refusal);
            ImGui::SetTooltip("%s", refused               ? T(refused)
                                    : subject.HasFeature() ? T("curves.add_texture_animation.has")
                                                           : T("tvanim.add.tip"));
        }
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(!subject.HasFeature());
    if (ImGui::Button(T("tvanim.remove"))) {
        // A keyed one, and one that still scrolls, ask first.
        removeEffect_ = edit::PreviewTvRemove(document, model, subject);
        if (removeEffect_.keys != 0 || removeEffect_.rate)
            removeAsked_ = true;
        else
            edit::CommitTvRemove(session, subject, T("tvanim.undo.remove"));
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", T("tvanim.remove.tip"));
    ImGui::EndDisabled();

    // The timeline's clock: the window has none of its own.
    ImGui::AlignTextToFramePadding();
    if (edit::IsModelClip(document, model, frame_.clip)) {
        char clock[192];
        std::snprintf(clock, sizeof(clock), "%s \xC2\xB7 %.3f s", document.clips[frame_.clip].name.c_str(),
                      static_cast<f32>(frame_.ms) / 1000.0f);
        ImGui::TextUnformatted(clock);
    } else {
        ImGui::TextDisabled("%s", T("timeline.refused.no_animation"));
    }

    // Snap and its grid, the ghost, and the Curve Editor, from the right.
    const f32 button = ImGui::GetFrameHeight();
    const f32 curvesWidth = ImGui::CalcTextSize(T("tvanim.curves")).x + style.FramePadding.x * 2.0f;
    const f32 cellsWidth = ImGui::GetFontSize() * 3.0f;
    const f32 snapWidth = ImGui::CalcTextSize(T("timeline.snap")).x + button + style.ItemInnerSpacing.x;
    const f32 right = snapWidth + cellsWidth + button + curvesWidth + style.ItemSpacing.x * 3.0f;
    ImGui::SameLine(std::max(ImGui::GetCursorPosX(), ImGui::GetWindowContentRegionMax().x - right));
    ImGui::Checkbox(T("timeline.snap"), &state.snap);
    if (ImGui::IsItemHovered())
        ui::Tooltip(hotkeys::Expand(T("tvanim.snap.tip")).c_str());
    ImGui::SameLine();
    ImGui::SetNextItemWidth(cellsWidth);
    int cells = static_cast<int>(state.cells);
    if (ImGui::DragInt("##tvcells", &cells, 0.1f, 1, 64))
        state.cells = static_cast<u32>(std::clamp(cells, 1, 64));
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("tvanim.snap.cells"));
    ImGui::SameLine();
    if (track_ui::ToolButton("##tvghost", ui::Icon::Islands, state.ghost, T("tvanim.ghost")))
        state.ghost = !state.ghost;
    ImGui::SameLine();
    ImGui::BeginDisabled(!subject.HasFeature());
    if (ImGui::Button(T("tvanim.curves")))
        curves_.OpenTool(subject.rows);
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", T("tvanim.curves.tip"));
}

void TvAnimWindow::BuildRemoveConfirm(edit::EditSession& session) {
    if (!removeAsked_)
        return;
    char title[128];
    std::snprintf(title, sizeof(title), "%s###tvanim.remove", T("tvanim.remove"));
    if (!ImGui::IsPopupOpen(title))
        ImGui::OpenPopup(title);
    if (ImGui::BeginPopupModal(title, nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings)) {
        const edit::TvSubject& subject = frame_.subject;
        const wem::Model& source = session.Document().models[session.ModelIndex()];
        char layer[192];
        std::snprintf(layer, sizeof(layer), T("timeline.subject.tvanim"),
                      subject.slot < source.materialSlots.size() ? source.materialSlots[subject.slot].c_str() : "",
                      subject.layer + 1);
        char text[384];
        if (removeEffect_.keys != 0)
            std::snprintf(text, sizeof(text), T("tvanim.remove.confirm"), layer, removeEffect_.keys,
                          removeEffect_.clips);
        else
            std::snprintf(text, sizeof(text), T("tvanim.remove.confirm.rate"), layer);
        ImGui::TextUnformatted(text);
        if (ImGui::Button(T("tvanim.remove"))) {
            edit::CommitTvRemove(session, subject, T("tvanim.undo.remove"));
            removeAsked_ = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button(T("app.cancel")) || hotkeys::Pressed(hotkeys::Hotkey::Cancel)) {
            removeAsked_ = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    } else if (!ImGui::IsPopupOpen(title)) {
        removeAsked_ = false;
    }
}

// ---- The tool strip (§2.2, §5.2) -------------------------------------------------------

void TvAnimWindow::BuildToolStrip(edit::TvAnimState& state) {
    struct Tool {
        edit::TvGizmoMode gizmo;
        ui::Icon icon;
        const char* id;
        const char* key;
        std::optional<hotkeys::Hotkey> hotkey;
        const char* tip = nullptr;
    };
    static constexpr Tool kTools[] = {
        {edit::TvGizmoMode::None, ui::Icon::Pointer, "##tv.tool.none", "tvanim.tool.none", hotkeys::Hotkey::UvSelectTool},
        {edit::TvGizmoMode::All, ui::Icon::Transform, "##tv.tool.all", "uv.window.tool.all", std::nullopt,
         "uv.window.tool.all.tip"},
        {edit::TvGizmoMode::Move, ui::Icon::Move, "##tv.tool.move", "uv.window.tool.move", hotkeys::Hotkey::Move},
        {edit::TvGizmoMode::Rotate, ui::Icon::Rotate, "##tv.tool.rotate", "uv.window.tool.rotate", hotkeys::Hotkey::Rotate},
        {edit::TvGizmoMode::Scale, ui::Icon::Scale, "##tv.tool.scale", "uv.window.tool.scale", hotkeys::Hotkey::Scale},
    };
    ImGui::BeginGroup();
    for (const Tool& tool : kTools) {
        const std::string keys = tool.hotkey ? hotkeys::KeysLine(*tool.hotkey) : hotkeys::Expand(T(tool.tip));
        if (track_ui::ToolButton(tool.id, tool.icon, state.gizmo == tool.gizmo, T(tool.key),
                                 keys.empty() ? nullptr : keys.c_str()))
            state.gizmo = tool.gizmo;
    }
    // What Rotate and Scale work about (§5.2), a gap under the tools.
    ImGui::Dummy(ImVec2(0.0f, ImGui::GetStyle().ItemSpacing.y));
    struct Pivot {
        edit::TvPivot pivot;
        ui::Icon icon;
        const char* id;
        const char* key;
        const char* tip;
    };
    // The default first, as the UV window lists its own.
    static constexpr Pivot kPivots[] = {
        {edit::TvPivot::Set, ui::Icon::Extents, "##tv.pivot.set", "tvanim.pivot.set", "tvanim.pivot.other.tip"},
        {edit::TvPivot::Texture, ui::Icon::Texture, "##tv.pivot.texture", "tvanim.pivot.texture",
         "tvanim.pivot.texture.tip"},
        {edit::TvPivot::Cursor, ui::Icon::SnapVertex, "##tv.pivot.cursor", "tvanim.pivot.cursor",
         "tvanim.pivot.other.tip"},
    };
    for (const Pivot& pivot : kPivots)
        if (track_ui::ToolButton(pivot.id, pivot.icon, state.pivot == pivot.pivot, T(pivot.key), T(pivot.tip)))
            state.pivot = pivot.pivot;
    ImGui::EndGroup();
}

// ---- The canvas (§4) -------------------------------------------------------------------

const TvAnimWindow::SetGeometry& TvAnimWindow::GeometryOf(edit::EditSession& session) {
    const edit::TvSubject& subject = frame_.subject;
    const u32 set = subject.uvSet.value_or(~0u);
    if (geometry_.session == session.Serial() && geometry_.revision == session.Revision() &&
        geometry_.slot == subject.slot && geometry_.set == set)
        return geometry_;
    geometry_ = {};
    geometry_.session = session.Serial();
    geometry_.revision = session.Revision();
    geometry_.slot = subject.slot;
    geometry_.set = set;
    const wem::Document& document = session.Document();
    const wem::Model& model = document.models[session.ModelIndex()];
    edit::TvSetBounds(document, session.ModelIndex(), subject, geometry_.low, geometry_.high);
    if (!subject.uvSet)
        return geometry_;
    for (const u32 m : subject.meshes) {
        const edit::UvPickTarget target = edit::MakeUvPickTarget(model.meshes[m], set, m);
        const u32 base = static_cast<u32>(geometry_.points.size());
        geometry_.points.insert(geometry_.points.end(), target.wedgeUv.begin(), target.wedgeUv.end());
        // A UV edge one face reaches is an island's outline; one two reach
        // is inside it.
        std::vector<u8> faces(target.edgeHalfedge.size(), 0);
        for (const u32 e : target.faceEdges)
            if (e < faces.size() && faces[e] < 2)
                ++faces[e];
        for (usize e = 0; e < target.edgeHalfedge.size(); ++e) {
            std::vector<u32>& into = faces[e] < 2 ? geometry_.outline : geometry_.wire;
            into.push_back(base + target.edgeWedges[e * 2]);
            into.push_back(base + target.edgeWedges[e * 2 + 1]);
        }
        for (usize f = 0; f + 1 < target.faceOffsets.size(); ++f)
            for (u32 i = target.faceOffsets[f] + 2; i < target.faceOffsets[f + 1]; ++i) {
                geometry_.triangles.push_back(base + target.faceWedges[target.faceOffsets[f]]);
                geometry_.triangles.push_back(base + target.faceWedges[i - 1]);
                geometry_.triangles.push_back(base + target.faceWedges[i]);
            }
    }
    return geometry_;
}

void TvAnimWindow::DrawSet(ImDrawList* dl, const SetGeometry& geometry, bool ghost) {
    if (geometry.points.empty())
        return;
    // The set's own UVs, as the meshes store them: how far the fixed
    // transform and the animation together have taken the set.
    if (ghost) {
        const bool dashed = geometry.outline.size() <= kMostDashed;
        for (usize i = 0; i + 1 < geometry.outline.size(); i += 2) {
            const ImVec2 a = canvas_.ToScreen(geometry.points[geometry.outline[i]]);
            const ImVec2 b = canvas_.ToScreen(geometry.points[geometry.outline[i + 1]]);
            if (dashed)
                ui::DashedLine(dl, a, b, kGhost, 1.0f, 5.0f);
            else
                dl->AddLine(a, b, kGhost, 1.0f);
        }
    }
    // The set at the playhead: the same points through the matrix the
    // renderer uploads, so where an island lies over the picture is what the
    // model shows there.
    const wem::Matrix3x2f matrix = frame_.game->matrix(frame_.values);
    std::vector<ImVec2> at(geometry.points.size());
    for (usize i = 0; i < at.size(); ++i)
        at[i] = canvas_.ToScreen(matrix.apply(geometry.points[i]));
    if (geometry.triangles.size() <= kMostFill) {
        const ImDrawListFlags flags = dl->Flags;
        dl->Flags &= ~ImDrawListFlags_AntiAliasedFill;
        for (usize i = 0; i + 2 < geometry.triangles.size(); i += 3)
            dl->AddTriangleFilled(at[geometry.triangles[i]], at[geometry.triangles[i + 1]], at[geometry.triangles[i + 2]],
                                  kSetFill);
        dl->Flags = flags;
    }
    if (geometry.wire.size() <= kMostWire)
        for (usize i = 0; i + 1 < geometry.wire.size(); i += 2)
            dl->AddLine(at[geometry.wire[i]], at[geometry.wire[i + 1]], kSetWire, 1.0f);
    for (usize i = 0; i + 1 < geometry.outline.size(); i += 2)
        dl->AddLine(at[geometry.outline[i]], at[geometry.outline[i + 1]], kSetOutline, 1.5f);
}

void TvAnimWindow::BuildCanvas(edit::EditSession& session, edit::TvAnimState& state, f32 below) {
    ImGui::BeginGroup();
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    canvas_.origin = ImGui::GetCursorScreenPos();
    canvas_.size = ImVec2(std::max(avail.x, 64.0f), std::max(avail.y - below, 64.0f));
    ImGui::InvisibleButton("##tvcanvas", canvas_.size,
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight |
                               ImGuiButtonFlags_MouseButtonMiddle);
    hovered_ = ImGui::IsItemHovered();
    const bool active = ImGui::IsItemActive();
    const ImGuiIO& io = ImGui::GetIO();
    const edit::TvSubject& subject = frame_.subject;
    const SetGeometry& geometry = GeometryOf(session);

    // Another layer, or another document, is framed anew.
    if (framedSession_ != session.Serial() || framedSlot_ != subject.slot || framedOrdinal_ != subject.ordinal) {
        framedSession_ = session.Serial();
        framedSlot_ = subject.slot;
        framedOrdinal_ = subject.ordinal;
        frameNext_ = true;
    }
    if (frameNext_ || canvas_.zoom <= 0.0f) {
        // The set at the playhead, together with the tile.
        Vector2f low{0.0f, 0.0f};
        Vector2f high{1.0f, 1.0f};
        const edit::TvBox box = frame_.game->box(frame_.values, geometry.low, geometry.high);
        for (const f32 su : {-1.0f, 1.0f})
            for (const f32 sv : {-1.0f, 1.0f}) {
                const Vector2f corner{box.centre.x + box.axisU.x * box.half.x * su + box.axisV.x * box.half.y * sv,
                                      box.centre.y + box.axisU.y * box.half.x * su + box.axisV.y * box.half.y * sv};
                low = Vector2f{std::min(low.x, corner.x), std::min(low.y, corner.y)};
                high = Vector2f{std::max(high.x, corner.x), std::max(high.y, corner.y)};
            }
        canvas_.Fit(low, high);
        frameNext_ = false;
    }
    canvas_.Navigate(hovered_, active);
    // Space and a drag pans too, as the UV window's middle button does.
    const bool panning = active && ImGui::IsKeyDown(ImGuiKey_Space) && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.0f);
    if (panning && canvas_.zoom > 0.0f)
        canvas_.pan = Vector2f{canvas_.pan.x - io.MouseDelta.x / canvas_.zoom, canvas_.pan.y - io.MouseDelta.y / canvas_.zoom};
    // Shift+right-click places the 2D cursor while it is the pivot.
    if (hovered_ && state.pivot == edit::TvPivot::Cursor && io.KeyShift && ImGui::IsMouseClicked(ImGuiMouseButton_Right))
        state.cursor = canvas_.ToUv(io.MousePos);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    canvas_.Begin(dl);
    ui::UvBackdropImage image;
    const wem::Document& document = session.Document();
    if (subject.texture < document.textures.size()) {
        image.path = document.textures[subject.texture].path;
        image.replaceable = document.textures[subject.texture].replaceableId != 0;
    }
    image.wrapU = subject.wrapU;
    image.wrapV = subject.wrapV;
    backdrop_.Draw(dl, canvas_, ctx_, image, false);
    canvas_.DrawTile(dl);
    // The texture centre, which is where the game turns and scales about.
    {
        const ImVec2 c = canvas_.ToScreen(frame_.game->centre());
        const f32 r = 5.0f * ImGuiDpiScale();
        dl->AddLine(ImVec2(c.x - r, c.y), ImVec2(c.x + r, c.y), kCentre, 1.0f);
        dl->AddLine(ImVec2(c.x, c.y - r), ImVec2(c.x, c.y + r), kCentre, 1.0f);
    }
    if (subject.uvSet)
        DrawSet(dl, geometry, state.ghost);
    if (state.pivot == edit::TvPivot::Cursor)
        uv_gizmo::DrawCursor(dl, canvas_.ToScreen(state.cursor), ImGuiDpiScale());
    PlaceGizmo(session, state, geometry);
    if (!panning)
        RunGizmo(dl, session, state);
    canvas_.End(dl);
    ImGui::EndGroup();
}

Vector2f TvAnimWindow::PivotOf(const edit::TvAnimState& state) const {
    switch (state.pivot) {
    case edit::TvPivot::Set: {
        // A set that fills its texture has its centre a hair off the
        // texture's: within what the game's part calls no swing at all, the
        // turn is about the texture's, and writes one track.
        const Vector2f centre = frame_.game->box(frame_.values, geometry_.low, geometry_.high).centre;
        return frame_.game->widestTurnAbout(centre) > 0.0f ? centre : frame_.game->centre();
    }
    case edit::TvPivot::Cursor:
        return state.cursor;
    default:
        return frame_.game->centre();
    }
}

edit::TvGate TvAnimWindow::GateOf(edit::EditSession& session, const edit::TvAnimState& state,
                                  uv_gizmo::Mode mode) const {
    return edit::CanTvGesture(session.Document(), session.ModelIndex(), frame_.subject, frame_.clip,
                              edit::TvTracksOf(*frame_.game, ToolOf(mode), PivotOf(state)));
}

std::string TvAnimWindow::GateText(edit::EditSession& session, const edit::TvGate& gate) const {
    switch (gate.why) {
    case edit::TvGate::Why::NoTextureAnimation:
        return T("tvanim.notice.none");
    case edit::TvGate::Why::Rate:
        return T("tvanim.refuse.convert_first");
    case edit::TvGate::Why::Key:
        return track_ui::KeyRefusal(session, frame_.subject.rows[IndexOf(gate.track)]);
    default:
        return {};
    }
}

std::string TvAnimWindow::RefusalOf(edit::EditSession& session, const edit::TvAnimState& state,
                                    uv_gizmo::Mode mode) const {
    return GateText(session, GateOf(session, state, mode));
}

void TvAnimWindow::PlaceGizmo(edit::EditSession& session, const edit::TvAnimState& state,
                              const SetGeometry& geometry) {
    gizmoShown_ = false;
    gizmoHot_ = {};
    const edit::TvSubject& subject = frame_.subject;
    if (state.gizmo == edit::TvGizmoMode::None || !subject.HasFeature() || subject.refusal != edit::TvRefusal::None) {
        armed_ = {};
        return;
    }
    // The box turns with the set: its frame is the set's own U and V, about
    // the canvas's middle, and the layout is made and hit-tested in it.
    const edit::TvBox box = frame_.game->box(frame_.values, geometry.low, geometry.high);
    gizmoFrame_.origin = Vector2f{canvas_.origin.x + canvas_.size.x * 0.5f, canvas_.origin.y + canvas_.size.y * 0.5f};
    gizmoFrame_.x = box.axisU;
    gizmoFrame_.y = box.axisV;
    const Vector2f centre = gizmoFrame_.From(Vec(canvas_.ToScreen(box.centre)));
    const Vector2f half{box.half.x * canvas_.zoom, box.half.y * canvas_.zoom};
    gizmoLayout_ = uv_gizmo::LayoutOf(centre - half, centre + half, Vec(canvas_.size), ImGuiDpiScale(),
                                      Vector2f{-canvas_.size.x * 0.5f, -canvas_.size.y * 0.5f});
    if (state.pivot != edit::TvPivot::Set)
        gizmoLayout_.pivot = gizmoFrame_.From(Vec(canvas_.ToScreen(PivotOf(state))));
    gizmoShown_ = true;
    if (GestureOpen(session) && gizmoDrag_)
        gizmoHot_ = dragHit_;
    else if (armed_.handle != uv_gizmo::Handle::None)
        gizmoHot_ = armed_;
    else if (hovered_ && !ImGui::IsMouseDown(ImGuiMouseButton_Middle) && !ImGui::IsKeyDown(ImGuiKey_Space))
        gizmoHot_ = uv_gizmo::HandleAt(gizmoLayout_, ModeOf(state.gizmo), gizmoFrame_.From(Vec(ImGui::GetIO().MousePos)));
}

void TvAnimWindow::DrawGizmo(ImDrawList* dl) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    const edit::TvAnimState& state = session->State<edit::TvAnimState>();
    const bool dragging = GestureOpen(*session) && gizmoDrag_;
    uv_gizmo::Paint paint;
    paint.hot = gizmoHot_;
    paint.tool = ModeOf(state.gizmo);
    paint.dragging = dragging;
    paint.drag = dragHit_;
    paint.frame = gizmoFrame_;
    // A handle whose track cannot be keyed now is dimmed, and does not grab.
    if (!dragging)
        for (const uv_gizmo::Mode mode : {uv_gizmo::Mode::Move, uv_gizmo::Mode::Rotate, uv_gizmo::Mode::Scale})
            if (frame_.playing || !GateOf(*session, state, mode).ok())
                paint.dim |= uv_gizmo::DimBit(mode);
    uv_gizmo::Draw(dl, gizmoLayout_, paint);
    if (!dragging)
        return;
    // Where it began, in the press's frame, and what it has done.
    uv_gizmo::DragPaint feedback;
    feedback.drag = dragHit_;
    feedback.pressLow = pressLayout_.low;
    feedback.pressHigh = pressLayout_.high;
    feedback.pressCentre = pressLayout_.centre;
    feedback.canvasMin = Vec(canvas_.origin);
    feedback.canvasMax = Vec(canvas_.Max());
    const Vector2f pivot = pressFrame_.At(pressLayout_.pivot);
    const Vector2f grabbed = pressFrame_.At(pressLocal_);
    feedback.grabbed = std::atan2(grabbed.y - pivot.y, grabbed.x - pivot.x);
    feedback.turn = dragTurn_;
    feedback.frame = pressFrame_;
    std::string text = uv_gizmo::DragText(dragHit_, dragDelta_, dragTurn_, dragScale_);
    if (uv_gizmo::ModeOf(dragHit_.handle) == uv_gizmo::Mode::Rotate) {
        // What the turn adds to the Rotation row, in that row's sign: the UV
        // window reads a turn anticlockwise, and this one writes a track.
        char plate[96];
        const f64 degrees = static_cast<f64>(dragTurn_ * 180.0f / kPi);
        if (gesture_ && gesture_->inBetweens != 0)
            // The whole turn, and the keys that make the game play it.
            std::snprintf(plate, sizeof(plate), T("tvanim.plate.turn"), degrees, gesture_->inBetweens);
        else
            std::snprintf(plate, sizeof(plate), "%+.1f\xC2\xB0", degrees);
        text = plate;
    }
    feedback.text = text.c_str();
    uv_gizmo::DrawDragFeedback(dl, pressLayout_, feedback);
}

bool TvAnimWindow::OpenGesture(edit::EditSession& session, u8 tracks) {
    auto gesture = std::make_shared<edit::TvGesture>();
    const edit::TvGate gate = edit::BeginTvGesture(session.Document(), session.ModelIndex(), *frame_.game,
                                                  frame_.subject, frame_.clip, frame_.when, frame_.ms, tracks, *gesture);
    if (!gate.ok())
        return false;
    session.MarkWritten();
    // The session holds it: Undo cancels it, a command settles it, and the
    // window only looks.
    edit::EditSession::HostGesture host;
    host.apply = [gesture](edit::EditSession& s) {
        s.Commit(edit::EndTvGesture(s.Document(), s.ModelIndex(), *gesture));
        s.MarkWritten();
    };
    host.cancel = [gesture](edit::EditSession& s) {
        edit::CancelTvGesture(s.Document(), s.ModelIndex(), *gesture);
        s.MarkWritten();
    };
    host.token = gesture.get();
    session.BeginHostGesture(std::move(host));
    gesture_ = std::move(gesture);
    return true;
}

void TvAnimWindow::TrackGesture(edit::EditSession& session, const edit::TvValues& values, f32 turned,
                                const Vector2f* about) {
    if (!GestureOpen(session))
        return;
    edit::TrackTvGesture(session.Document(), session.ModelIndex(), *frame_.game, *gesture_, values, turned, about);
    session.MarkWritten();
    // On screen as it happens (§7); the release rebuilds.
    ctx_.liveLayerUv.Set(ctx_.app, session, gesture_->subject, frame_.game->matrix(values));
}

void TvAnimWindow::EndGesture(edit::EditSession& session, bool keep) {
    if (!GestureOpen(session)) {
        gesture_.reset();
        gizmoDrag_ = fieldDrag_ = false;
        return;
    }
    // Out of the slot before the commit, which settles and must find it empty.
    session.EndHostGesture(gesture_.get());
    if (keep)
        session.Commit(edit::EndTvGesture(session.Document(), session.ModelIndex(), *gesture_));
    else
        edit::CancelTvGesture(session.Document(), session.ModelIndex(), *gesture_);
    session.MarkWritten();
    // Held past the release, so the texture does not snap back for the
    // quarter second before the rebuild.
    if (keep)
        ctx_.liveLayerUv.Hold(session);
    else
        ctx_.liveLayerUv.Clear(ctx_.app);
    gesture_.reset();
    gizmoDrag_ = fieldDrag_ = false;
}

bool TvAnimWindow::RunGizmo(ImDrawList* dl, edit::EditSession& session, edit::TvAnimState& state) {
    if (!gizmoShown_)
        return false;
    const ImGuiIO& io = ImGui::GetIO();
    const bool dragging = GestureOpen(session) && gizmoDrag_;
    if (armed_.handle != uv_gizmo::Handle::None) {
        // A click if it comes up where it went down, a drag once it leaves.
        const uv_gizmo::Hit hit = armed_;
        const f32 dx = io.MousePos.x - pressAt_.x;
        const f32 dy = io.MousePos.y - pressAt_.y;
        if (hotkeys::Pressed(hotkeys::Hotkey::Cancel) || !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            armed_ = {};
        } else if (dx * dx + dy * dy > io.MouseDragThreshold * io.MouseDragThreshold) {
            armed_ = {};
            const uv_gizmo::Mode mode = uv_gizmo::ModeOf(hit.handle);
            pressPivot_ = PivotOf(state);
            if (OpenGesture(session, edit::TvTracksOf(*frame_.game, ToolOf(mode), pressPivot_))) {
                gizmoDrag_ = true;
                dragHit_ = hit;
                pressFrame_ = gizmoFrame_;
                pressLayout_ = gizmoLayout_;
                pressLocal_ = pressFrame_.From(Vec(pressAt_));
                lastScreen_ = Vec(pressAt_);
                turn_ = dragTurn_ = 0.0f;
                dragDelta_ = Vector2f{0, 0};
                dragScale_ = Vector2f{1, 1};
            }
        }
        if (!(GestureOpen(session) && gizmoDrag_)) {
            DrawGizmo(dl);
            ImGui::SetMouseCursor(uv_gizmo::CursorOf(hit));
            return true;
        }
    }
    if (!dragging && !(GestureOpen(session) && gizmoDrag_)) {
        DrawGizmo(dl);
        if (gizmoHot_.handle == uv_gizmo::Handle::None)
            return false;
        // What stands in the way is said where the pointer is, and nothing grabs.
        const std::string refusal =
            frame_.playing ? std::string() : RefusalOf(session, state, uv_gizmo::ModeOf(gizmoHot_.handle));
        if (frame_.playing || !refusal.empty()) {
            if (!refusal.empty() && hovered_)
                ImGui::SetTooltip("%s", refusal.c_str());
            return false;
        }
        ImGui::SetMouseCursor(uv_gizmo::CursorOf(gizmoHot_));
        if (!hovered_ || !ImGui::IsMouseClicked(ImGuiMouseButton_Left) || GestureOpen(session))
            return false;
        pressAt_ = io.MousePos;
        armed_ = gizmoHot_;
        return true;
    }

    // In a drag: the handle's transform, every frame, journalled once on
    // release; Escape puts it all back.
    if (hotkeys::Pressed(hotkeys::Hotkey::Cancel)) {
        EndGesture(session, false);
        return true;
    }
    const edit::TvGame& game = *frame_.game;
    const edit::TvValues& press = gesture_->press;
    const f32 zoom = canvas_.zoom > 0.0f ? canvas_.zoom : 1.0f;
    // Measured in the press's frame: the box turns under a turn.
    const Vector2f now = pressFrame_.From(Vec(io.MousePos));
    const bool snap = state.snap != io.KeyCtrl;
    edit::TvValues values = press;
    f32 turned = 0.0f;
    const Vector2f* about = nullptr;
    switch (uv_gizmo::ModeOf(dragHit_.handle)) {
    case uv_gizmo::Mode::Move: {
        // Shift holds a free move to its main axis. Along the box's own axes,
        // so an arrow writes one component of the track.
        const Vector2f local = uv_gizmo::MoveDelta(dragHit_.handle, pressLocal_, now, io.KeyShift);
        const Vector2f delta{(pressFrame_.x.x * local.x + pressFrame_.y.x * local.y) / zoom,
                             (pressFrame_.x.y * local.x + pressFrame_.y.y * local.y) / zoom};
        values = game.move(press, delta);
        if (snap && state.cells > 0) {
            // To a cell of the grid: the track's own value lands on it.
            const f32 cell = 1.0f / static_cast<f32>(state.cells);
            if (dragHit_.handle != uv_gizmo::Handle::AxisV)
                values.translation.x = std::round(values.translation.x / cell) * cell;
            if (dragHit_.handle != uv_gizmo::Handle::AxisU)
                values.translation.y = std::round(values.translation.y / cell) * cell;
        }
        dragDelta_ = Vector2f{values.translation.x - press.translation.x, values.translation.y - press.translation.y};
        break;
    }
    case uv_gizmo::Mode::Rotate: {
        const Vector2f pivot = pressFrame_.At(pressLayout_.pivot);
        turn_ = uv_gizmo::Turn(turn_, pivot, lastScreen_, Vec(io.MousePos));
        turned = uv_gizmo::SnapTurn(turn_, snap ? 15.0f * kPi / 180.0f : 0.0f);
        values = game.turn(press, turned, pressPivot_);
        dragTurn_ = turned;
        about = &pressPivot_;
        break;
    }
    case uv_gizmo::Mode::Scale: {
        // Shift frees a corner's two axes.
        const Vector2f factors =
            uv_gizmo::ScaleFactors(dragHit_, pressLayout_.pivot, pressLocal_, now, io.KeyShift, snap ? 0.1f : 0.0f);
        values = game.scale(press, factors, pressPivot_);
        dragScale_ = factors;
        break;
    }
    default:
        break;
    }
    lastScreen_ = Vec(io.MousePos);
    TrackGesture(session, values, turned, about);
    // The set and the box are this frame's already; the next frame draws them
    // where the write put them.
    DrawGizmo(dl);
    ImGui::SetMouseCursor(uv_gizmo::CursorOf(dragHit_));
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
        EndGesture(session, true);
    return true;
}

// ---- The track rows (§4.3) -------------------------------------------------------------

void TvAnimWindow::BuildRows(edit::EditSession& session) {
    if (!frame_.subject.HasFeature()) {
        // The rows' room is kept, so the canvas does not jump when Add lands.
        ImGui::Dummy(ImVec2(1.0f, ImGui::GetFrameHeightWithSpacing() * 3.0f - ImGui::GetStyle().ItemSpacing.y));
        return;
    }
    for (const TvTrack track : kTracks)
        BuildRow(session, track);
}

void TvAnimWindow::BuildRow(edit::EditSession& session, TvTrack track) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const edit::TvGame& game = *frame_.game;
    const edit::TvSubject& subject = frame_.subject;
    const edit::TrackRow& row = subject.rows[IndexOf(track)];
    const ImGuiStyle& style = ImGui::GetStyle();
    ImGui::PushID(static_cast<int>(track));
    const wem::AnimChannel* channel = edit::FindChannel(document.models[model], row.target);
    const bool animated = channel && edit::KeyedAnywhere(document, model, channel->id);
    const f32 width = ImGui::GetContentRegionAvail().x;
    const f32 x0 = ImGui::GetCursorPosX();
    const f32 button = ImGui::GetFrameHeight();
    const f32 combo = track_ui::ControllerComboWidth();
    const f32 field = ImGui::GetFontSize() * 4.2f;

    // The name; hovering lists the animations that key it.
    ImGui::AlignTextToFramePadding();
    const std::string name = track_ui::TrackName(row);
    if (animated)
        ImGui::TextUnformatted(name.c_str());
    else
        ImGui::TextDisabled("%s", name.c_str());
    if (ImGui::IsItemHovered() && !animated)
        ImGui::SetTooltip("%s", T("tvanim.rest.tip"));

    // Its keys in the timeline's animation, or the loop it runs on.
    ImGui::SameLine(x0 + width * 0.20f);
    const u32 owner = channel ? ClockOf(document, model, channel->id) : wem::kInvalidIndex;
    if (owner != wem::kInvalidIndex && edit::IsGlobalLoop(document.clips[owner]) && owner != frame_.clip) {
        char label[160];
        std::snprintf(label, sizeof(label), T("animpanel.on_loop"), document.clips[owner].name.c_str());
        if (ImGui::SmallButton(label))
            ctx_.app.Edit().SetTimelineClip(owner);
        if (ImGui::IsItemHovered()) {
            char tip[256];
            std::snprintf(tip, sizeof(tip), T("animpanel.on_loop.tip"), document.clips[owner].name.c_str());
            ImGui::SetTooltip("%s", tip);
        }
    } else {
        const usize keys = channel && edit::IsModelClip(document, model, frame_.clip)
                               ? edit::KeyTimes(document, frame_.clip, channel->id).size()
                               : 0;
        if (keys != 0) {
            const f32 r = ImGui::GetTextLineHeight() * 0.28f;
            const ImVec2 at = ImGui::GetCursorScreenPos();
            const ImVec2 c(at.x + r, at.y + button * 0.5f);
            ImGui::GetWindowDrawList()->AddQuadFilled(ImVec2(c.x, c.y - r), ImVec2(c.x + r, c.y), ImVec2(c.x, c.y + r),
                                                      ImVec2(c.x - r, c.y), ImGui::GetColorU32(ImGuiCol_Text));
            ImGui::Dummy(ImVec2(r * 2.0f + style.ItemInnerSpacing.x, button));
            ImGui::SameLine(0.0f, 0.0f);
            ImGui::AlignTextToFramePadding();
            ImGui::Text("%zu", keys);
        } else {
            ImGui::Dummy(ImVec2(1.0f, button));
        }
    }

    // The controller. A track typed another game's way holds no tangents, and
    // is Linear or Don't Interpolate.
    ImGui::SameLine(x0 + width * 0.36f);
    ImGui::SetNextItemWidth(combo);
    if (game.smooth(track, row.type)) {
        track_ui::ControllerCombo("##controller", session, row, noneConfirm_);
    } else {
        const edit::Controller current = channel ? edit::ControllerOf(document, model, *channel) : edit::Controller::None;
        if (ImGui::BeginCombo("##controller", T(track_ui::ControllerNameKey(current)))) {
            for (const edit::Controller controller :
                 {edit::Controller::None, edit::Controller::Step, edit::Controller::Linear}) {
                if (!ImGui::Selectable(T(track_ui::ControllerNameKey(controller)), controller == current) ||
                    controller == current || !channel)
                    continue;
                if (controller == edit::Controller::None) {
                    noneConfirm_.channel = channel->id;
                    noneConfirm_.effect = edit::PreviewNone(document, model, channel->id);
                    noneConfirm_.name = name;
                } else if (current == edit::Controller::None) {
                    // Animated by a key at the playhead holding what it shows.
                    session.Commit(edit::SetTvKeys(document, model, game, subject, frame_.clip, frame_.when, frame_.ms,
                                                   edit::TvBit(track)));
                    if (const wem::AnimChannel* made = edit::FindChannel(document.models[model], row.target))
                        session.Commit(edit::SetTvController(document, model, made->id,
                                                             controller == edit::Controller::Step));
                } else {
                    session.Commit(
                        edit::SetTvController(document, model, channel->id, controller == edit::Controller::Step));
                }
            }
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", T("tvanim.controller.linear_only"));
    }

    // The value at the playhead, in the tool's own terms: changing it keys
    // the track there.
    const edit::TvGate gate = edit::CanTvGesture(document, model, subject, frame_.clip, edit::TvBit(track));
    const bool ours = GestureOpen(session) && fieldDrag_ && fieldTrack_ == track;
    const bool locked = frame_.playing || (!gate.ok() && !ours) || (GestureOpen(session) && !ours);
    ImGui::SameLine(0.0f, style.ItemSpacing.x);
    ImGui::BeginDisabled(locked);
    if (!animated)
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    edit::TvValues values = frame_.values;
    bool changed = false;
    bool released = false;
    f32 turned = 0.0f;
    const auto after = [&] {
        released = released || ImGui::IsItemDeactivated();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", locked && !gate.ok() ? GateText(session, gate).c_str() : T("animpanel.value.tip"));
    };
    if (track == TvTrack::Rotation) {
        // One angle, in degrees. The field keeps its own count through a
        // drag: the track's value cannot say more than a whole turn.
        f32 degrees = (ours ? fieldAngle_ : values.angle) * 180.0f / kPi;
        ImGui::SetNextItemWidth(field * 2.0f + style.ItemInnerSpacing.x);
        if (ImGui::DragFloat("##angle", &degrees, 1.0f, 0.0f, 0.0f, "%.1f\xC2\xB0")) {
            changed = true;
            const f32 start = ours ? gesture_->press.angle : values.angle;
            fieldAngle_ = degrees * kPi / 180.0f;
            turned = fieldAngle_ - start;
            values.angle = fieldAngle_;
        }
        after();
        // A rotation another tool wrote about some other axis: the game reads
        // its turn about the texture's normal alone, and so does the field.
        if (channel && channel->valueType == wem::geom::AttrType::Quat && ImGui::IsItemHovered()) {
            const std::vector<u8> raw = edit::SampleChannel(document, model, *channel, frame_.when);
            Quaternion q{0, 0, 0, 1};
            if (raw.size() == sizeof(q))
                std::memcpy(&q, raw.data(), sizeof(q));
            if (std::fabs(q.x) > 1e-4f || std::fabs(q.y) > 1e-4f)
                ImGui::SetTooltip("%s", T("tvanim.refuse.not_about_z"));
        }
    } else {
        Vector2f& pair = track == TvTrack::Translation ? values.translation : values.scale;
        const f32 speed = track == TvTrack::Translation ? 0.005f : 0.01f;
        ImGui::SetNextItemWidth(field);
        changed = ImGui::DragFloat("##u", &pair.x, speed, 0.0f, 0.0f, "%.3f") || changed;
        after();
        ImGui::SameLine(0.0f, style.ItemInnerSpacing.x);
        ImGui::SetNextItemWidth(field);
        changed = ImGui::DragFloat("##v", &pair.y, speed, 0.0f, 0.0f, "%.3f") || changed;
        after();
    }
    if (!animated)
        ImGui::PopStyleColor();
    ImGui::EndDisabled();
    if (changed && !locked) {
        if (!GestureOpen(session) && OpenGesture(session, edit::TvBit(track))) {
            fieldDrag_ = true;
            fieldTrack_ = track;
        }
        if (GestureOpen(session) && fieldDrag_ && fieldTrack_ == track) {
            // The other two tracks stay as the press found them.
            edit::TvValues written = gesture_->press;
            edit::SetTvComponent(written, track, edit::TvComponent(values, track));
            if (track == TvTrack::Rotation)
                turned = written.angle - gesture_->press.angle;
            TrackGesture(session, written, turned);
        }
    }
    if (released && GestureOpen(session) && fieldDrag_ && fieldTrack_ == track)
        EndGesture(session, true);

    // A curve window on this track.
    ImGui::SameLine(x0 + width - button);
    if (track_ui::IconButton("##curves", ui::Icon::Curve))
        curves_.OpenTrack(row);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", T("animpanel.open_curve.tip"));
    ImGui::PopID();
}

// ---- The typed transform and the notice (§5.3, §8) ---------------------------------------

void TvAnimWindow::BuildTyped(edit::EditSession& session, edit::TvAnimState& state) {
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7.0f);
    const bool entered = ImGui::InputTextWithHint("##tvtyped", T("uv.window.typed.hint"), typed_, sizeof(typed_),
                                                  ImGuiInputTextFlags_EnterReturnsTrue);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("tvanim.typed.tip"));
    if (!entered || GestureOpen(session) || frame_.playing)
        return;
    const uv_gizmo::Typed typed = uv_gizmo::ParseTyped(typed_);
    if (typed.kind == uv_gizmo::Typed::Kind::None)
        return;
    // `r 90` adds 90 degrees to the Rotation row; the parse reads it as the UV
    // window does, anticlockwise.
    const f32 turned = -typed.radians;
    const edit::TvGame& game = *frame_.game;
    const Vector2f pivot = PivotOf(state);
    const edit::TvTool tool = typed.kind == uv_gizmo::Typed::Kind::Move     ? edit::TvTool::Move
                              : typed.kind == uv_gizmo::Typed::Kind::Rotate ? edit::TvTool::Rotate
                                                                            : edit::TvTool::Scale;
    edit::TvGesture gesture;
    if (!edit::BeginTvGesture(session.Document(), session.ModelIndex(), game, frame_.subject, frame_.clip, frame_.when,
                              frame_.ms, edit::TvTracksOf(game, tool, pivot), gesture)
             .ok())
        return;
    const edit::TvValues values = tool == edit::TvTool::Move     ? game.move(gesture.press, typed.delta)
                                  : tool == edit::TvTool::Rotate ? game.turn(gesture.press, turned, pivot)
                                                                 : game.scale(gesture.press, typed.scale, pivot);
    edit::TrackTvGesture(session.Document(), session.ModelIndex(), game, gesture, values,
                         tool == edit::TvTool::Rotate ? turned : 0.0f, tool == edit::TvTool::Rotate ? &pivot : nullptr);
    session.Commit(edit::EndTvGesture(session.Document(), session.ModelIndex(), gesture));
    session.MarkWritten();
    typed_[0] = '\0';
}

void TvAnimWindow::BuildNotice(edit::EditSession& session, edit::TvAnimState& state) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const edit::TvGame& game = *frame_.game;
    const edit::TvSubject& subject = frame_.subject;
    BuildTyped(session, state);
    if (!subject.Valid())
        return;

    // One line, the most pressing first, with at most one button. Which, is
    // decided first; the button is drawn ahead of the words, so a long line
    // never pushes it off the window.
    enum class Act : u8 { None, Add, Convert, Loops, ShowLoop, Wrap, InBetweens };
    std::string text;
    std::string label;
    Act act = Act::None;
    u32 loop = wem::kInvalidIndex;
    bool wrapU = false;
    const char* profileName = T(edit::ProfileNameKey(session.DrawnProfile()));
    char line[384];
    const bool clipOk = edit::IsModelClip(document, model, frame_.clip);
    const auto decide = [&] {
        if (const char* refused = edit::TvRefusalKey(subject.refusal)) {
            text = T(refused);
            return;
        }
        if (!subject.HasFeature()) {
            text = T("tvanim.notice.none");
            label = T("tvanim.add");
            act = Act::Add;
            return;
        }
        if (subject.rateScroll || subject.rateTurn) {
            text = T("tvanim.notice.rate");
            label = T("tvanim.convert");
            act = Act::Convert;
            return;
        }
        bool keyed = false;
        for (const TvTrack track : kTracks) {
            const wem::AnimChannel* channel =
                edit::FindChannel(document.models[model], subject.rows[IndexOf(track)].target);
            keyed = keyed || (channel && edit::KeyedAnywhere(document, model, channel->id));
        }
        if (!keyed && clipOk && !edit::IsGlobalLoop(document.clips[frame_.clip])) {
            // Before the first key: where it will land, and the other choice.
            std::snprintf(line, sizeof(line), T("tvanim.notice.clock"), document.clips[frame_.clip].name.c_str());
            text = line;
            label = T("tvanim.notice.clock.button");
            act = Act::Loops;
            return;
        }
        // A track on another clock than the timeline's.
        for (const TvTrack track : kTracks) {
            const edit::KeyGate gate = edit::CanKeyTv(document, model, subject, frame_.clip, track);
            if (gate.ok() || gate.refusal == edit::KeyRefusal::NoAnimation)
                continue;
            text = track_ui::KeyRefusal(session, subject.rows[IndexOf(track)]);
            if (gate.refusal == edit::KeyRefusal::OnGlobalLoop && gate.loop < document.clips.size()) {
                std::snprintf(line, sizeof(line), T("animpanel.on_loop"), document.clips[gate.loop].name.c_str());
                label = line;
                act = Act::ShowLoop;
                loop = gate.loop;
            }
            return;
        }
        // A texture that does not wrap along an axis the keys move it.
        const bool moves =
            edit::FindChannel(document.models[model], subject.rows[IndexOf(TvTrack::Translation)].target) ||
            edit::FindChannel(document.models[model], subject.rows[IndexOf(TvTrack::Rotation)].target);
        if (moves && subject.texture < document.textures.size() && (!subject.wrapU || !subject.wrapV)) {
            wrapU = !subject.wrapU;
            text = T(wrapU ? "tvanim.notice.wrap_u" : "tvanim.notice.wrap_v");
            // MDX keeps wrap on the texture, so every layer that uses the
            // image wraps with it; a material with no block states it on the
            // layer, which is the Materials workspace's to change.
            const wem::Material* material = wem::Resolve(document.models[model], subject.slot, subject.profile);
            if (material && material->hasNative()) {
                label = T(wrapU ? "tex.field.wrap_u" : "tex.field.wrap_v");
                act = Act::Wrap;
            }
            return;
        }
        if (clipOk && edit::TvShortWayAhead(document, model, game, subject, frame_.clip, frame_.ms)) {
            text = T("tvanim.notice.short_way");
            label = T("tvanim.notice.short_way.button");
            act = Act::InBetweens;
            return;
        }
        if (subject.unplayable) {
            std::snprintf(line, sizeof(line), T("tvanim.notice.shear"), profileName);
            text = line;
            return;
        }
        if (subject.rateScale) {
            std::snprintf(line, sizeof(line), T("tvanim.notice.rate.scale"), profileName);
            text = line;
            label = T("tvanim.convert");
            act = Act::Convert;
            return;
        }
        if (subject.otherMap) {
            std::snprintf(line, sizeof(line), T("tvanim.notice.other_map"), profileName);
            text = line;
            return;
        }
        if (subject.meshes.size() > 1) {
            std::snprintf(line, sizeof(line), T("tvanim.notice.shared"), static_cast<u32>(subject.meshes.size()));
            text = line;
        }
    };
    decide();
    if (text.empty())
        return;
    ImGui::SameLine();
    // An id of its own: the header's Add and Convert wear the same words.
    label += "###tvnotice";
    if (act != Act::None && ImGui::Button(label.c_str())) {
        switch (act) {
        case Act::Add:
            session.Commit(edit::AddTextureAnimation(document, model, session.Profile(), state.slot, state.ordinal));
            takeBar_ = true;
            break;
        case Act::Convert:
            edit::CommitTvConvert(session, game, subject, T("tvanim.undo.convert"));
            break;
        case Act::Loops:
            sequences_.Open();
            break;
        case Act::ShowLoop:
            ctx_.app.Edit().SetTimelineClip(loop);
            break;
        case Act::Wrap: {
            wem::TextureRef texture = document.textures[subject.texture];
            texture.flags |= wrapU ? 0x1u : 0x2u;
            session.Commit(edit::SetTexture(document, subject.texture, texture));
            break;
        }
        case Act::InBetweens:
            session.Commit(edit::AddTvInBetweens(document, model, game, subject, frame_.clip, frame_.ms));
            break;
        default:
            break;
        }
    }
    if (act != Act::None)
        ImGui::SameLine();
    // What does not fit is cut at the window's edge, and said whole on hover.
    ImGui::AlignTextToFramePadding();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const f32 room = ImGui::GetContentRegionAvail().x;
    const ImVec2 size = ImGui::CalcTextSize(text.c_str());
    ImGui::PushClipRect(at, ImVec2(at.x + room, at.y + ImGui::GetFrameHeight()), true);
    ImGui::TextUnformatted(text.c_str());
    ImGui::PopClipRect();
    if (size.x > room && ImGui::IsItemHovered()) {
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28.0f);
        ImGui::TextUnformatted(text.c_str());
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}

} // namespace whiteout::flakes
