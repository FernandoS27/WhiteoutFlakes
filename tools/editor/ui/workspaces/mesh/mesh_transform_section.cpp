// The Mesh panel's Snapping and Pivot sections (EDIT_MODE_MODELLING_DESIGN.md
// §5.10).

#include "ui/workspaces/mesh/mesh_transform_section.h"

#include "edit/edit_session.h"
#include "icon.h"
#include "localization.h"
#include "number_fields.h"
#include "ui/form_kit.h"
#include "ui/hotkeys.h"
#include "ui/services/element_overlay.h"
#include "ui/text_layout.h"
#include "ui/widgets.h"
#include "ui/workspaces/mesh/mesh_panel.h"

#include <imgui.h>

#include <string>

namespace whiteout::flakes {

namespace {

using edit::PivotMode;
using edit::SnapFeature;
using form_kit::T;
using hotkeys::Hotkey;

/// The tooltip of the item just drawn: @p key's words, and @p hotkey's keys.
void Tip(const char* key, Hotkey hotkey = Hotkey::Count) {
    if (!ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        return;
    const std::string text = hotkeys::Expand(T(key));
    ui::Tooltip((hotkey == Hotkey::Count ? text : hotkeys::WithKeys(text.c_str(), hotkey)).c_str());
}

/// The rows of an enum of @p count values, named by @p name and told by @p tip.
template <class Value>
bool Rows(Value& value, u32 count, const char* (*name)(Value), const char* (*tip)(Value)) {
    bool picked = false;
    for (u32 i = 0; i < count; ++i) {
        const Value row = static_cast<Value>(i);
        if (ImGui::Selectable(form_kit::Id(name(row)).c_str(), row == value)) {
            value = row;
            picked = true;
        }
        Tip(tip(row));
    }
    return picked;
}

} // namespace

namespace mesh_transform {

bool SnapRows(SnapFeature& feature) {
    return Rows(feature, edit::kSnapFeatures, edit::SnapKey, edit::SnapTipKey);
}

bool PivotRows(PivotMode& mode) {
    return Rows(mode, static_cast<u32>(PivotMode::Count), edit::PivotKey, edit::PivotTipKey);
}

} // namespace mesh_transform

void MeshPanel::BuildSnapSection(edit::EditSession& session) {
    edit::ElementSnap& snap = session.State<edit::ElementSnap>();
    // Turned on by its key or the ribbon, it opens to be set.
    if (snap.on && !snapOpened_)
        ImGui::SetNextItemOpen(true);
    snapOpened_ = snap.on;
    const bool open = ui::Section("edit.mesh.section.snap", ui::Icon::Magnet, false);
    Tip("edit.mesh.section.snap.tip", Hotkey::MeshSnap);
    if (!open)
        return;
    ImGui::PushID("Snap");
    if (bool on = snap.on; ImGui::Checkbox(T("edit.mesh.snap.on"), &on))
        elements_.SwitchSnap();
    Tip("edit.mesh.snap.on.tip", Hotkey::MeshSnap);
    ImGui::BeginDisabled(!snap.on);
    if (ImGui::BeginCombo(T("edit.mesh.snap.to"), T(edit::SnapKey(snap.to)))) {
        mesh_transform::SnapRows(snap.to);
        ImGui::EndCombo();
    }
    Tip("edit.mesh.snap.to.tip", Hotkey::MeshSnapNext);
    ImGui::EndDisabled();
    // Only a vertex can be welded to.
    ImGui::BeginDisabled(!snap.on || snap.to != SnapFeature::Vertex);
    ImGui::Checkbox(T("edit.mesh.transform.weld_on_snap"), &snap.weld);
    Tip("edit.mesh.transform.weld_on_snap.tip");
    ImGui::EndDisabled();
    ImGui::PopID();
}

void MeshPanel::BuildPivotSection(edit::EditSession& session) {
    edit::TransformPivot& pivot = session.State<edit::TransformPivot>();
    // Moved off its default by a key or the ribbon, it opens to show where.
    const bool moved = pivot.picking || pivot.mode != PivotMode::Selection;
    if (moved && !pivotOpened_)
        ImGui::SetNextItemOpen(true);
    pivotOpened_ = moved;
    const bool open = ui::Section("edit.mesh.section.pivot", ui::Icon::Aim, false);
    Tip("edit.mesh.section.pivot.tip", Hotkey::MeshPivotNext);
    if (!open)
        return;
    ImGui::PushID("Pivot");
    if (ImGui::BeginCombo(T("edit.mesh.pivot.mode"), T(edit::PivotKey(pivot.mode)))) {
        if (PivotMode mode = pivot.mode; mesh_transform::PivotRows(mode))
            elements_.SetPivot(mode);
        ImGui::EndCombo();
    }
    Tip("edit.mesh.pivot.mode.tip", Hotkey::MeshPivotNext);
    if (pivot.mode == PivotMode::Placed) {
        ui::DragFloat3(T("track.position"), &pivot.placed.x, 0.1f, 0.0f, 0.0f, "%.3f");
        Tip("edit.mesh.pivot.at.tip");
    }
    if (ui::IconButton("place", ui::Icon::Pointer, T("edit.mesh.pivot.place"), ImGui::GetContentRegionAvail().x,
                       pivot.picking))
        elements_.PlacePivot();
    Tip("edit.mesh.pivot.place.tip", Hotkey::MeshPivotPlace);
    if (pivot.picking)
        ui::WrappedText(T("edit.mesh.pivot.placing"));
    ImGui::PopID();
}

} // namespace whiteout::flakes
