// The Curve Editor window's bars and menus: the key bar, the event bar and form,
// and the context menu (curve_window.h).

#include "ui/services/curve_window.h"

#include "app/viewer_app.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/sc2_events.h"
#include "edit/texture_sets.h"
#include "edit/timeline_state.h"
#include "imgui_ribbon.h"
#include "ui/color_theme.h"
#include "ui/form_kit.h"
#include "ui/game_names_ui.h"
#include "ui/hotkeys.h"
#include "ui/services/curve_editor.h"
#include "ui/services/curve_tree.h"
#include "ui/services/curve_window_shared.h"
#include "ui/services/key_properties.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <optional>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;
namespace curves = tools::curves;

using form_kit::T;
using curve_ui::Flow;
using curve_ui::Colour;

constexpr edit::Controller kControllers[] = {edit::Controller::None,    edit::Controller::Step,
                                             edit::Controller::Linear,  edit::Controller::Hermite,
                                             edit::Controller::Tcb,     edit::Controller::Bezier};

/// A rule between two groups before an item of @p width, or a new line in its
/// place.
void Divider(f32 width) {
    ImGui::SameLine();
    const f32 h = ImGui::GetFrameHeight();
    if (ImGui::GetContentRegionAvail().x < 1.0f + ImGui::GetStyle().ItemSpacing.x + width) {
        ImGui::NewLine();
        return;
    }
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(1.0f, h));
    const f32 x = std::floor(at.x) + 0.5f;
    ImGui::GetWindowDrawList()->AddLine(ImVec2(x, at.y + h * 0.15f), ImVec2(x, at.y + h * 0.85f),
                                        ImGui::GetColorU32(ImGuiCol_Separator));
    ImGui::SameLine();
}

} // namespace

void CurveWindow::BuildToolbar(edit::EditSession& session) {
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const edit::TimelineState& timeline = session.Timeline();
    EditService& editor = ctx_.app.Edit();

    // The timeline's animation, and choosing here moves the timeline (§3.4).
    const edit::TimelineClips clips = edit::ListTimelineClips(document, model);
    ImGui::SetNextItemWidth(ui::kTimelineClipComboWidth * 0.8f);
    const char* current =
        edit::IsModelClip(document, model, timeline.clip) ? document.clips[timeline.clip].name.c_str() : "";
    if (ImGui::BeginCombo("##curveclip", current)) {
        for (const std::vector<u32>* list : {&clips.animations, &clips.globalLoops}) {
            for (const u32 c : *list) {
                ImGui::PushID(static_cast<int>(c));
                if (ImGui::Selectable(document.clips[c].name.c_str(), c == timeline.clip) && c != timeline.clip)
                    editor.SetTimelineClip(c);
                ImGui::PopID();
            }
        }
        ImGui::EndCombo();
    }

    if (ImGui::IsItemHovered())
        ui::Tooltip(T("curves.clip.tip"));

    // The key tools (§5.3–5.5), an icon each and named by its tooltip, which
    // closes on its key (§10); Move's three ways are three buttons on one key.
    // A track window is narrow: the row wraps rather than clips.
    using hotkeys::Hotkey;
    const f32 side = ImGui::GetFrameHeight();
    const f32 gap = track_ui::ToolGap();
    static constexpr ui::Icon kMoveIcons[] = {ui::Icon::MoveKeys, ui::Icon::MoveKeysTime, ui::Icon::MoveKeysValue};
    static constexpr const char* kMoveKeys[] = {"curves.move.free", "curves.move.time", "curves.move.value"};
    static constexpr const char* kMoveTips[] = {"curves.move.free.tip", "curves.move.time.tip",
                                                "curves.move.value.tip"};
    for (u32 m = 0; m < 3; ++m) {
        char name[96];
        std::snprintf(name, sizeof(name), "%s: %s", T("curves.move"), T(kMoveKeys[m]));
        std::string tip = T(kMoveTips[m]);
        if (!hotkeys::Bindings(Hotkey::CurveMove).empty())
            tip += std::string("\n") + T("curves.move.again");
        if (m == 0)
            Divider(side);
        else
            Flow(side, gap);
        ImGui::PushID(static_cast<int>(m));
        const MoveMode mode = static_cast<MoveMode>(m);
        if (track_ui::ToolButton("##curvemove", kMoveIcons[m], toolMode_ == Tool::Move && moveMode_ == mode && !addMode_,
                                 name, hotkeys::WithKeys(tip.c_str(), Hotkey::CurveMove).c_str()))
            PickMove(mode);
        ImGui::PopID();
    }
    Flow(side, gap);
    if (track_ui::ToolButton("##curveadd", ui::Icon::AddKey, addMode_, T("curves.add"),
                             hotkeys::WithKeys(T("curves.add.tip"), Hotkey::CurveAdd).c_str()))
        addMode_ = !addMode_;
    Flow(side, gap);
    if (track_ui::ToolButton("##curvescaletime", ui::Icon::ScaleTime, toolMode_ == Tool::ScaleTime && !addMode_,
                             T("curves.scale_time"),
                             hotkeys::WithKeys(T("curves.scale_time.tip"), Hotkey::CurveScaleTime).c_str()))
        ToggleScale(Tool::ScaleTime);
    Flow(side, gap);
    if (track_ui::ToolButton("##curvescalevalues", ui::Icon::ScaleValues, toolMode_ == Tool::ScaleValues && !addMode_,
                             T("curves.scale_values"),
                             hotkeys::WithKeys(T("curves.scale_values.tip"), Hotkey::CurveScaleValues).c_str()))
        ToggleScale(Tool::ScaleValues);

    // The tangent commands (§5.7), greyed with the reason when nothing selected
    // has handles.
    const bool handles = SelectionHasHandles(session);
    const bool tangents = handles && !editor.TimelinePlaying();
    const auto tangentTip = [&](const char* key, Hotkey hotkey) {
        return hotkeys::WithKeys(handles ? T(key) : T("curves.tangents.none"), hotkey);
    };
    Divider(side);
    if (track_ui::ToolButton("##curvesmooth", ui::Icon::TangentSmooth, false, T("curves.smooth"),
                             tangentTip("key.smooth.tip", Hotkey::CurveSmooth).c_str(), tangents))
        RunTangents(session, Tangents::Smooth);
    Flow(side, gap);
    if (track_ui::ToolButton("##curveflat", ui::Icon::TangentFlat, false, T("curves.flat"),
                             tangentTip("curves.flat.tip", Hotkey::CurveFlat).c_str(), tangents))
        RunTangents(session, Tangents::Flat);
    Flow(side, gap);
    if (track_ui::ToolButton("##curvelinear", ui::Icon::TangentLinear, false, T("curves.linear"),
                             tangentTip("curves.linear.tip", Hotkey::CurveLinear).c_str(), tangents))
        RunTangents(session, Tangents::Linear);

    // One toggle per component, over every shown track (§3.2).
    u32 components = 1;
    bool colour = false;
    for (const Shown& shown : shown_) {
        components = std::max(components, edit::CurveComponents(shown.row.type));
        colour = colour || shown.row.target.channel == wem::Channel::Color;
    }
    if (components > 1) {
        Divider(side * static_cast<f32>(components) + gap * static_cast<f32>(components - 1));
        static const char* kXyz[] = {"X", "Y", "Z", "W"};
        static const char* kRgb[] = {"R", "G", "B", "A"};
        const ui::ThemeColors& theme = ui::Colors();
        const ui::Rgba tints[] = {theme.translation, theme.rotation, theme.scale, ui::kCurveSingle};
        for (u32 c = 0; c < components; ++c) {
            if (c > 0)
                ImGui::SameLine(0.0f, gap);
            ImGui::PushID(static_cast<int>(c));
            ImGui::PushStyleColor(ImGuiCol_Button, componentOn_[c] ? Colour(tints[c], 0.75f)
                                                                   : ImGui::GetColorU32(ImGuiCol_Button));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, Colour(tints[c], componentOn_[c] ? 0.9f : 0.45f));
            // On, the chip is its colour over the window, which in some themes
            // is a light one: the letter takes whichever ink reads on it.
            const ImVec4& under = ImGui::GetStyleColorVec4(ImGuiCol_WindowBg);
            const ui::Rgba chip{under.x + (tints[c].r - under.x) * 0.75f, under.y + (tints[c].g - under.y) * 0.75f,
                                under.z + (tints[c].b - under.z) * 0.75f, 1.0f};
            const bool dark = componentOn_[c] && ui::ReadsDarkOn(chip);
            if (dark)
                ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(16, 22, 26, 255));
            if (ImGui::Button(colour ? kRgb[c] : kXyz[c], ImVec2(side, 0.0f)))
                componentOn_[c] = !componentOn_[c];
            ImGui::PopStyleColor(dark ? 3 : 2);
            if (ImGui::IsItemHovered()) {
                char tip[128];
                std::snprintf(tip, sizeof(tip), T("curves.component.tip"), colour ? kRgb[c] : kXyz[c]);
                ui::Tooltip(tip);
            }
            ImGui::PopID();
        }
    }

    // Normalize and Frame, and a track window's way into the tool window.
    Divider(side);
    if (track_ui::ToolButton("##curvenormalize", ui::Icon::Normalize, normalize_, T("curves.normalize"),
                             hotkeys::WithKeys(T("curves.normalize.tip"), Hotkey::CurveNormalize).c_str()))
        ToggleNormalize();
    Flow(side, gap);
    if (track_ui::ToolButton("##curveframe", ui::Icon::FrameKeys, false, T("curves.frame"),
                             hotkeys::WithKeys(T("curves.frame.tip"), hotkeys::Hotkey::FrameWindow).c_str()))
        Frame(session);
    if (!tool_) {
        Flow(side, gap);
        if (track_ui::ToolButton("##curveshow", ui::Icon::Curve, false, T("curves.show_in_editor")))
            editor_.OpenTool(std::span<const edit::TrackRow>(&row_, 1));
    }
}

void CurveWindow::BuildEventForm(edit::EditSession& session) {
    if (!ImGui::BeginPopup("##eventform"))
        return;
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const u32 clip = session.Timeline().clip;
    const std::optional<edit::EventFields> now = edit::EventFieldsOf(document, clip, formEvent_);
    if (!now) {
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }
    // A StarCraft II event object's event and option are the object's, for all
    // its keys: set on the node, as its Event form sets them.
    const bool object = edit::Sc2EventObject(document, model, formEvent_.node) != nullptr;
    const auto commit = [&] {
        wem::NodeTree& tree = document.models[model].nodes;
        if (object && (formFields_.name != now->name || formFields_.option != now->option))
            session.Commit(edit::SetNodeProps(tree, formEvent_.node,
                                              edit::WithSc2Event(tree, formEvent_.node, formFields_.name,
                                                                 formFields_.option)));
        else if (formFields_.name != now->name || formFields_.option != now->option ||
                 formFields_.value != now->value || formFields_.extra != now->extra)
            session.Commit(edit::SetEventFields(document, model, clip, formEvent_, formFields_));
    };
    const wem::ProfileId profile = session.DrawnProfile();
    const bool starcraft = wem::IsStarCraft(profile);
    ImGui::TextDisabled("%.3f s", static_cast<double>(formEvent_.ms) / 1000.0);
    ImGui::SetNextItemWidth(220.0f);
    ImGui::InputText(T("curves.event.name"), &formFields_.name);
    if (ImGui::IsItemDeactivatedAfterEdit())
        commit();
    // StarCraft II's and Heroes' event names (S6.0).
    if (ui::GameNamePicker(ctx_.app, "eventname", formFields_.name, profile, edit::GameNameList::Events))
        commit();
    if (starcraft) {
        ImGui::SetNextItemWidth(220.0f);
        ImGui::InputText(T("curves.event.option"), &formFields_.option);
        if (ImGui::IsItemDeactivatedAfterEdit())
            commit();
    }
    const auto number = [&](const char* key, u32& field) {
        int typed = static_cast<int>(field);
        ImGui::SetNextItemWidth(220.0f);
        if (ImGui::InputInt(key, &typed, 1, 10, ImGuiInputTextFlags_EnterReturnsTrue) && typed >= 0) {
            field = static_cast<u32>(typed);
            commit();
        }
    };
    number(T("curves.event.value"), formFields_.value);
    if (starcraft) {
        number(T("curves.event.extra"), formFields_.extra);
        // What the game is handed beside it, carried as the file had it.
        for (const wem::ClipEvent& firing : document.clips[clip].events)
            if (firing.node == formEvent_.node && edit::Milliseconds(firing.time) == formEvent_.ms) {
                const Matrix44f& m = firing.transform;
                ImGui::TextDisabled("%s  %.3f %.3f %.3f", T("curves.event.transform"),
                                    static_cast<double>(m.data[3][0]), static_cast<double>(m.data[3][1]),
                                    static_cast<double>(m.data[3][2]));
                break;
            }
    }
    ImGui::EndPopup();
}

void CurveWindow::BuildKeyBar(edit::EditSession& session) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const edit::TimelineState& timeline = session.Timeline();
    const u32 clip = timeline.clip;
    const std::vector<edit::KeyRef> keys = edit::KeysOf(selection_);
    const usize total = keys.size() + eventSelection_.size();
    ImGui::AlignTextToFramePadding();
    if (total == 0 || !edit::IsModelClip(document, model, clip)) {
        ImGui::TextDisabled(" ");
        return;
    }
    // Whether every selected key is a visibility's: those take one value together.
    const auto visibility = [&](const edit::KeyRef& one) {
        const wem::AnimChannel* entry = document.models[model].animChannels.find(one.channel);
        return entry && entry->valueType == wem::geom::AttrType::F32 &&
               entry->target.channel == wem::Channel::Visibility;
    };
    // And every key of ONE layer's texture track: one set to pick from.
    const auto texture = [&](const edit::KeyRef& one) {
        const wem::AnimChannel* entry = document.models[model].animChannels.find(one.channel);
        return entry && one.channel == keys.front().channel && edit::IsTextureTrack(entry->target, entry->valueType);
    };
    if (total > 1) {
        ImGui::TextDisabled(T("curves.keys_selected"), static_cast<int>(total));
        const bool visibilities = std::all_of(keys.begin(), keys.end(), visibility);
        if (eventSelection_.empty() && (visibilities || std::all_of(keys.begin(), keys.end(), texture))) {
            ImGui::SameLine();
            ImGui::BeginDisabled(ctx_.app.Edit().TimelinePlaying() || gesture_ != Gesture::None);
            if (visibilities)
                BuildVisibilityField(session, keys);
            else
                BuildTextureField(session, keys);
            ImGui::EndDisabled();
        }
        return;
    }
    if (keys.empty()) {
        BuildEventBar(session);
        return;
    }
    const edit::KeyRef key = keys.front();
    const wem::AnimChannel* channel = document.models[model].animChannels.find(key.channel);
    const std::optional<edit::KeyView> view = edit::ReadKey(document, model, clip, key);
    if (!channel || !view)
        return;
    const edit::TrackRow row = edit::RowOfChannel(document, model, *channel);
    const bool locked = ctx_.app.Edit().TimelinePlaying() || gesture_ != Gesture::None;
    if (tool_) {
        ImGui::TextUnformatted((track_ui::OwnerName(session, row.target) + " · " + track_ui::TrackName(row)).c_str());
        ImGui::SameLine();
    }
    ImGui::BeginDisabled(locked);

    // The time: a move of this key, snapped as a typed time is.
    ImGui::SetNextItemWidth(ui::kTimelineTimeFieldWidth);
    f32 seconds = static_cast<f32>(key.ms) / 1000.0f;
    if (ImGui::InputFloat("##keytime", &seconds, 0.0f, 0.0f, "%.3f", ImGuiInputTextFlags_EnterReturnsTrue)) {
        const u32 duration = edit::ClipMs(document.clips[clip]);
        const u32 to = std::min(Snapped(session, seconds * 1000.0f, false), duration);
        if (to != key.ms) {
            const edit::AnimEdit edit =
                edit::MoveKeys(document, model, clip, std::span<const edit::KeyRef>(&key, 1),
                               static_cast<i32>(to) - static_cast<i32>(key.ms), false);
            const std::vector<edit::KeyMove> moves = edit.moved;
            if (session.Commit(edit))
                edit::FollowMoves(selection_, moves, true);
        }
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("key.time"));

    // The value, in the curve's unit: a field of the track's own kind.
    ImGui::SameLine();
    if (eulerKey_ != key) {
        euler_ = {};
        eulerKey_ = key;
    }
    if (visibility(key)) {
        BuildVisibilityField(session, keys);
    } else if (texture(key)) {
        BuildTextureField(session, keys);
    } else {
        std::vector<u8> value = view->value;
        const u32 components = edit::CurveComponents(view->type);
        ImGui::SetNextItemWidth(std::min(ImGui::GetContentRegionAvail().x,
                                         ImGui::GetFontSize() * (components > 1 ? 13.0f : 5.0f)));
        const bool changed = track_ui::ValueField("##keyvalue", row, value, euler_);
        if (ImGui::IsItemActivated())
            BeginField(session);
        if (changed && edit::WriteKeyValue(document, model, clip, key, value))
            session.MarkWritten();
        if (ImGui::IsItemDeactivated())
            EndField(session);
    }

    // TCB's three numbers.
    if (view->controller == edit::Controller::Tcb) {
        f32 tcb[3] = {view->tcb.x, view->tcb.y, view->tcb.z};
        const char* names[3] = {"key.tension", "key.continuity", "key.bias"};
        for (i32 i = 0; i < 3; ++i) {
            Flow(ImGui::GetFontSize() * 3.0f);
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 3.0f);
            ImGui::PushID(i);
            const bool moved = ImGui::DragFloat("##tcb", &tcb[i], 0.01f, -1.0f, 1.0f, "%.2f");
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", T(names[i]));
            if (ImGui::IsItemActivated())
                BeginField(session);
            if (moved && edit::WriteKeyTcb(document, model, clip, key, Vector3f{tcb[0], tcb[1], tcb[2]}))
                session.MarkWritten();
            if (ImGui::IsItemDeactivated())
                EndField(session);
            ImGui::PopID();
        }
    }

    // The track's controller, and Key Properties.
    Flow(track_ui::ControllerComboWidth());
    ImGui::SetNextItemWidth(track_ui::ControllerComboWidth());
    track_ui::ControllerCombo("##keycontroller", session, row, noneConfirm_);
    Flow(ImGui::GetFrameHeight());
    if (track_ui::ToolButton("##curvekeyprops", ui::Icon::KeyProperties, false, T("curves.key_properties")))
        keyProperties_.Open(key);
    ImGui::EndDisabled();
}

void CurveWindow::BuildVisibilityField(edit::EditSession& session, std::span<const edit::KeyRef> keys) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const u32 clip = session.Timeline().clip;
    const std::optional<edit::KeyView> first = edit::ReadKey(document, model, clip, keys.front());
    if (!first || first->value.size() != sizeof(f32))
        return;
    f32 value = 0.0f;
    std::memcpy(&value, first->value.data(), sizeof(value));
    // Each control is a field of its own: one entry per gesture.
    const auto field = [&](bool changed) {
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", T("track.visibility"));
        if (ImGui::IsItemActivated())
            BeginField(session);
        if (changed) {
            const std::span<const u8> bytes(reinterpret_cast<const u8*>(&value), sizeof(value));
            bool wrote = false;
            for (const edit::KeyRef& key : keys)
                wrote = edit::WriteKeyValue(document, model, clip, key, bytes) || wrote;
            if (wrote)
                session.MarkWritten();
        }
        if (ImGui::IsItemDeactivated())
            EndField(session);
    };
    bool visible = value > 0.0f;
    const bool toggled = ImGui::Checkbox("##keyvisible", &visible);
    if (toggled)
        value = visible ? 1.0f : 0.0f;
    field(toggled);
    // The number, for a fade: the write holds it to [0, 1], as the field does.
    ImGui::SameLine();
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 5.0f);
    field(ImGui::DragFloat("##keyvalue", &value, 0.01f, 0.0f, 1.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp));
}

void CurveWindow::BuildTextureField(edit::EditSession& session, std::span<const edit::KeyRef> keys) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const u32 clip = session.Timeline().clip;
    const wem::AnimChannel* channel = document.models[model].animChannels.find(keys.front().channel);
    const std::optional<edit::KeyView> first = edit::ReadKey(document, model, clip, keys.front());
    if (!channel || !first)
        return;
    std::vector<u8> value = first->value;
    ImGui::SetNextItemWidth(std::min(ImGui::GetContentRegionAvail().x, ImGui::GetFontSize() * 14.0f));
    if (!track_ui::TextureField("##keytexture", session, edit::RowOfChannel(document, model, *channel), value))
        return;
    // A pick is the whole gesture: one entry, there and then.
    BeginField(session);
    bool wrote = false;
    for (const edit::KeyRef& key : keys)
        wrote = edit::WriteKeyValue(document, model, clip, key, value) || wrote;
    if (wrote)
        session.MarkWritten();
    EndField(session);
}

void CurveWindow::BuildEventBar(edit::EditSession& session) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const u32 clip = session.Timeline().clip;
    const edit::EventRef event = eventSelection_.front();
    const std::optional<edit::TrackRow> row = edit::EventTrack(document, model, event.node);
    if (!row)
        return;
    if (tool_) {
        ImGui::TextUnformatted((track_ui::OwnerName(session, row->target) + " · " + track_ui::TrackName(*row)).c_str());
        ImGui::SameLine();
    }
    ImGui::BeginDisabled(ctx_.app.Edit().TimelinePlaying() || gesture_ != Gesture::None);
    // The time, as a key's: the one thing an event has to edit.
    ImGui::SetNextItemWidth(ui::kTimelineTimeFieldWidth);
    f32 seconds = static_cast<f32>(event.ms) / 1000.0f;
    if (ImGui::InputFloat("##eventtime", &seconds, 0.0f, 0.0f, "%.3f", ImGuiInputTextFlags_EnterReturnsTrue)) {
        const u32 to = std::min(Snapped(session, seconds * 1000.0f, false), edit::ClipMs(document.clips[clip]));
        if (to != event.ms &&
            session.Commit(edit::MoveEvents(document, model, clip, std::span<const edit::EventRef>(&event, 1),
                                            static_cast<i32>(to) - static_cast<i32>(event.ms))))
            eventSelection_ = {{event.node, to}};
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("key.time"));
    ImGui::EndDisabled();
    // Its name, which is what the game reads: the event object's code.
    for (const wem::ClipEvent& e : document.clips[clip].events) {
        if (e.node != event.node || edit::Milliseconds(e.time) != event.ms)
            continue;
        ImGui::SameLine();
        ImGui::TextDisabled("%s", e.name.c_str());
        break;
    }
}

void CurveWindow::BuildContextMenu(edit::EditSession& session) {
    if (openMenu_) {
        ImGui::OpenPopup("##curvemenu");
        openMenu_ = false;
    }
    if (!ImGui::BeginPopup("##curvemenu"))
        return;
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const u32 clip = session.Timeline().clip;
    const bool playing = ctx_.app.Edit().TimelinePlaying();
    const std::vector<edit::KeyRef> keys = edit::KeysOf(selection_);

    char label[128];
    const usize total = keys.size() + eventSelection_.size();
    std::snprintf(label, sizeof(label), "%s (%d)", T("curves.delete_keys"), static_cast<int>(total));
    if (ImGui::MenuItem(label, hotkeys::Label(hotkeys::Hotkey::Delete).c_str(), false, total > 0 && !playing))
        EraseSelected(session);
    if (ImGui::MenuItem(T("curves.key_properties"), nullptr, false, !keys.empty()))
        keyProperties_.Open(keys.front());
    ImGui::Separator();
    using hotkeys::Hotkey;
    if (ImGui::MenuItem(T("curves.smooth"), hotkeys::Label(Hotkey::CurveSmooth).c_str(), false,
                        !keys.empty() && !playing))
        RunTangents(session, Tangents::Smooth);
    if (ImGui::MenuItem(T("curves.flat"), hotkeys::Label(Hotkey::CurveFlat).c_str(), false, !keys.empty() && !playing))
        RunTangents(session, Tangents::Flat);
    if (ImGui::MenuItem(T("curves.linear"), hotkeys::Label(Hotkey::CurveLinear).c_str(), false,
                        !keys.empty() && !playing))
        RunTangents(session, Tangents::Linear);
    // The controller of each track the selection keys, or of the one track a
    // track window shows; a pick applies in every animation (§6).
    std::vector<edit::TrackRow> rows;
    for (const Shown& shown : shown_) {
        const bool selected = std::any_of(keys.begin(), keys.end(), [&](const edit::KeyRef& key) {
            return key.channel == shown.row.channel;
        });
        if (!shown.events && (selected || (!tool_ && shown_.size() == 1)))
            rows.push_back(shown.row);
    }
    if (ImGui::BeginMenu(T("timeline.controller"), !rows.empty() && !playing)) {
        ImGui::TextDisabled("%s", T("ctrl.applies_everywhere"));
        for (const edit::TrackRow& row : rows) {
            const bool many = rows.size() > 1;
            const std::string name =
                track_ui::OwnerName(session, row.target) + " · " + track_ui::TrackName(row) + "##ctl" +
                std::to_string(row.channel);
            if (many && !ImGui::BeginMenu(name.c_str()))
                continue;
            const wem::AnimChannel* found = edit::FindChannel(document.models[model], row.target);
            const edit::Controller current =
                found ? edit::ControllerOf(document, model, *found) : edit::Controller::None;
            for (const edit::Controller controller : kControllers) {
                const char* refused = track_ui::ControllerRefusalKey(controller, row.target, row.type,
                                                                     wem::GameOf(document.defaultProfile));
                if (ImGui::MenuItem(T(track_ui::ControllerNameKey(controller)), nullptr, controller == current,
                                    refused == nullptr) &&
                    controller != current) {
                    if (controller == edit::Controller::None && found) {
                        noneConfirm_.channel = found->id;
                        noneConfirm_.effect = edit::PreviewNone(document, model, found->id);
                        noneConfirm_.name = track_ui::TrackName(row);
                    } else if (current == edit::Controller::None) {
                        session.Commit(edit::AnimateTrack(document, model, clip, row.target, row.type, controller));
                    } else if (found) {
                        session.Commit(edit::SetController(document, model, found->id, controller));
                    }
                }
                if (refused && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip("%s", T(refused));
            }
            if (many)
                ImGui::EndMenu();
        }
        ImGui::EndMenu();
    }
    // Set Default Value (§7.3) for the one track: several are the tree's.
    const std::string refused =
        rows.size() == 1 ? track_ui::DefaultRefusal(session, rows.front()) : std::string();
    if (ImGui::MenuItem(T("curves.default_value"), nullptr, false, rows.size() == 1 && refused.empty() && !playing))
        track_ui::OpenDefaultValue(session, defaultValue_, rows);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", refused.empty() ? T("curves.default_value.tip") : refused.c_str());
    // Delete All Keys (§5.6), of the one track as well: it asks where first.
    bool keyed = false;
    if (rows.size() == 1) {
        const wem::TrackTarget target[] = {rows.front().target};
        keyed = edit::PreviewClearTracks(document, model, edit::ListTimelineClips(document, model).all(), target)
                    .keys != 0;
    }
    if (ImGui::MenuItem(T("curves.delete_all_keys"), nullptr, false, keyed && !playing))
        track_ui::OpenClearKeys(clearKeys_, rows);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", T("curves.delete_all_keys.tip"));
    ImGui::Separator();
    if (ImGui::MenuItem(T("curves.frame"), hotkeys::Label(hotkeys::Hotkey::FrameWindow).c_str()))
        Frame(session);
    ImGui::EndPopup();
}

} // namespace whiteout::flakes
