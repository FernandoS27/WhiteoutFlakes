// The Materials workspace's forms (EDIT_MODE_MATERIALS_DESIGN.md §7, §8): the
// material header, the layer stack, the classic and Reforged layer, a layer's
// texture set, the read-only animation list, and the texture form with its
// image.
//
// Every field is listed in the design with what reads it, and that is what the
// form offers: a value nothing reads is not a field here. Every write goes
// through `edit/material_edits.h` — the native block, re-derived through
// `MdxConverter::setMaterialBlock` — and a held widget journals once, when it
// lets go (§6.2).

#include "edit/layer_clipboard.h"
#include "ui/button_grid.h"
#include "ui/hotkeys.h"
#include "ui/mixed_fields.h"
#include "ui/pick_lists.h"
#include "ui/text_layout.h"
#include "ui/widgets.h"
#include "ui/workspaces/materials/material_form_widgets.h"
#include "ui/workspaces/materials/material_forms_shared.h"
#include "ui/workspaces/materials/material_panel.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/material_edits.h"
#include "edit/texture_sets.h"
#include "imgui_saved_sizes.h"
#include "imgui_window_chrome.h"
#include "imgui_zoom_wheel.h"
#include "renderer/model/model_instance.h"
#include "ui/form_kit.h"
#include "ui/services/curve_editor.h"
#include "ui/services/material_preview_pool.h"
#include "ui/texture_view.h"
#include "ui/track_controls.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"

#include <imgui.h>
#include <imgui_internal.h> // IsDragDropActive
#include <imgui_stdlib.h>

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <span>
#include <string>
#include <utility>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;
namespace native = ::whiteout::models::wem::native;

namespace {

using form_kit::T;

using material_ui::Bit;
using material_ui::kFilterKeys;
using material_ui::TextureStem;
using material_ui::BitCheckbox;
using material_ui::HexWord;

/// The material header's named bits (§7.1). Read by nothing in 3.0.0 and by
/// the viewer only for Two-sided, so they sit under "Legacy flags".
constexpr Bit kMaterialBits[] = {
    {0x1, "mat.bit.constant_colour"},       {0x2, "mat.bit.two_sided"},
    {0x4, "mat.bit.unfogged"},              {0x8, "mat.bit.sort_primitives_near_z"},
    {0x10, "mat.bit.sort_primitives_far_z"}, {0x20, "mat.bit.full_resolution"},
};

/// The layer rows' drag; the rows themselves are the picked ones.
constexpr const char* kLayersPayload = "WDX_MATERIAL_LAYERS";

using ui::TextureLabel;

u32 BoundMaterial(const wem::Model& model, wem::ProfileId profile, u32 slot) {
    const wem::ProfileMaterialSet* set = model.setFor(profile);
    if (!set || slot >= set->slotBindings.size() || set->slotBindings[slot].byLook.empty())
        return wem::kInvalidIndex;
    return set->slotBindings[slot].byLook[0];
}

} // namespace

namespace material_ui {

std::string TextureStem(const wem::Document& document, u32 texture) {
    std::string name = TextureLabel(document, texture);
    if (texture < document.textures.size() && document.textures[texture].replaceableId == 0) {
        const std::string& path = document.textures[texture].path;
        const auto cut = path.find_last_of("/\\");
        name = cut == std::string::npos ? path : path.substr(cut + 1);
        if (const auto dot = name.find_last_of('.'); dot != std::string::npos && dot != 0)
            name.erase(dot);
    }
    return name;
}

} // namespace material_ui

// ---- Writing ---------------------------------------------------------------------

void MaterialPanel::CommitTogether(edit::EditSession& session, std::vector<edit::MaterialValueEdit> edits) {
    std::erase_if(edits, [](const edit::MaterialValueEdit& one) { return one.empty(); });
    const bool several = edits.size() > 1;
    if (several)
        session.BeginGroup(
            i18n::Formatted("edit.panel.counted", T("mat.section.material"), static_cast<i32>(edits.size())));
    for (edit::MaterialValueEdit& one : edits)
        session.Commit(std::move(one));
    if (several)
        session.EndGroup();
}

void MaterialPanel::BeginGesture(const edit::EditSession& session, u32 material) {
    if (gestureActive_)
        return;
    const auto capture = [&](u32 one) {
        gestureCaptures_.push_back(
            edit::CaptureMaterial(session.Document(), session.ModelIndex(), session.Profile(), one));
    };
    gestureCaptures_.clear();
    capture(material);
    std::for_each(spread_.Others().begin(), spread_.Others().end(), capture);
    gestureActive_ = true;
}

void MaterialPanel::EndGesture(edit::EditSession& session) {
    if (!gestureActive_)
        return;
    gestureActive_ = false;
    std::vector<edit::MaterialValueEdit> edits;
    for (edit::MaterialCapture& before : std::exchange(gestureCaptures_, {}))
        edits.push_back(edit::MakeMaterialValueEdit(session.Document(), session.ModelIndex(), std::move(before)));
    CommitTogether(session, std::move(edits));
}

void MaterialPanel::ContinuousWrite(edit::EditSession& session, u32 material, bool changed,
                                    const native::MdxMaterial& block) {
    wem::Document& document = session.Document();
    // Captured on activation, BEFORE this frame's write: a slider clicked
    // somewhere along its track has already moved on the frame it activates.
    if (ImGui::IsItemActivated())
        BeginGesture(session, material);
    if (changed) {
        edit::ApplyMaterialBlock(document, session.ModelIndex(), session.Profile(), material, block);
        for (const auto& [other, theirs] : spread_.After(block))
            edit::ApplyMaterialBlock(document, session.ModelIndex(), session.Profile(), other, theirs);
    }
    if (ImGui::IsItemDeactivated())
        EndGesture(session);
}

void MaterialPanel::DiscreteWrite(edit::EditSession& session, u32 material,
                                  const native::MdxMaterial& block, const std::vector<u32>& remap) {
    const auto* was = std::get_if<native::MdxMaterial>(
        &session.Document().models[session.ModelIndex()].setFor(session.Profile())->materials[material].Native());
    const bool stack = !remap.empty() || !was || was->layers.size() != block.layers.size();
    std::vector<edit::MaterialValueEdit> edits;
    const auto set = [&](u32 one, const native::MdxMaterial& to, const std::vector<u32>& layers) {
        std::string why;
        edits.push_back(edit::SetMaterialBlock(session.Document(), session.ModelIndex(), session.Profile(), one, to,
                                               layers, &why));
        if (!why.empty())
            notice_ = why;
    };
    set(material, block, remap);
    if (!stack)
        for (const auto& [other, theirs] : spread_.After(block))
            set(other, theirs, {});
    CommitTogether(session, std::move(edits));
}

void MaterialPanel::CommitTexture(edit::EditSession& session, u32 texture,
                                  const wem::TextureRef& value) {
    session.Commit(edit::SetTexture(session.Document(), texture, value));
}

bool MaterialPanel::FieldColour(const char* label, f32* colour, i32 parts, bool mixed) {
    // Under one ID mixed or not while several are picked: the first change
    // makes them agree.
    if (spread_.Several())
        return ui::MixedColor(label, colour, parts, 0, mixed);
    return parts == 4 ? ImGui::ColorEdit4(label, colour) : ImGui::ColorEdit3(label, colour);
}

bool MaterialPanel::FieldInt(const char* label, i32& value, bool mixed) {
    return spread_.Several() ? ui::MixedInput(label, value, "%d", 0, mixed) : ImGui::InputInt(label, &value);
}

bool MaterialPanel::TexturePicker(const char* id, const wem::Document& document, u32& texture, bool mixed) {
    bool picked = false;
    ImGui::PushID(id);
    // The arrow opens the texture on the Textures tab.
    const f32 width = ui::GoToFieldWidth();
    const f32 room = width - ImGui::GetFrameHeight() - ImGui::GetStyle().FramePadding.x * 2.0f;
    ImGui::SetNextItemWidth(width);
    const std::string shown =
        mixed ? std::string(ui::kMixed) : ui::FitName(TextureLabel(document, texture), std::max(room, 1.0f));
    if (ui::SearchCombo combo("##texture", shown.c_str(), document.textures.size()); combo) {
        const u32 was = texture;
        for (u32 t = 0; t < document.textures.size(); ++t) {
            const std::string name = TextureLabel(document, t);
            if (!combo.Shows(name.c_str()))
                continue;
            const bool held = t == was && !mixed;
            if (combo.Row(name.c_str(), held)) {
                picked = !held;
                texture = t;
            }
            if (!document.textures[t].path.empty() && ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", document.textures[t].path.c_str());
        }
    } else if (!mixed && texture < document.textures.size() && !document.textures[texture].path.empty() &&
               ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", document.textures[texture].path.c_str());
    }
    ui::GoToThenLabel(ctx_, id, UiContext::GoToRequest::Kind::Texture, texture,
                      texture < document.textures.size() && !mixed);
    ImGui::PopID();
    return picked;
}

// ---- The material form (§7) ------------------------------------------------------

void MaterialPanel::BuildMaterialName(edit::EditSession& session, u32 slot) {
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const edit::NameProblem problem = edit::CheckMaterialName(model, slot, nameBuffer_);
    ImGui::InputText(T("mat.name"), &nameBuffer_);
    ImGui::SetItemTooltip("%s", problem == edit::NameProblem::None
                                    ? T("mat.name.tip")
                                    : T(problem == edit::NameProblem::Empty ? "mat.name.empty"
                                                                            : "mat.name.taken"));
    // On the way out, as one edit; refused, the field keeps what was typed.
    if (ImGui::IsItemDeactivatedAfterEdit() && problem == edit::NameProblem::None)
        session.Commit(edit::RenameMaterial(session.Document(), session.ModelIndex(), slot, nameBuffer_));
}

bool MaterialPanel::MaterialSection() {
    const usize several = spread_.Others().size() + 1;
    const std::string title =
        several > 1 ? i18n::Formatted("edit.panel.counted", T("mat.section.material"), static_cast<i32>(several))
                    : std::string(T("mat.section.material"));
    const bool open = ui::Section("mat.section.material", ui::Icon::Material, true, title.c_str());
    if (several > 1)
        ImGui::SetItemTooltip("%s", T("mat.several.tip"));
    return open;
}

void MaterialPanel::BuildMaterialForm(edit::EditSession& session, u32 slot) {
    wem::Document& document = session.Document();
    const wem::Model& model = document.models[session.ModelIndex()];
    const u32 material = BoundMaterial(model, session.Profile(), slot);
    const wem::ProfileMaterialSet* set = model.setFor(session.Profile());
    if (!set || material >= set->materials.size())
        return;
    const std::vector<u32> picked = slotPicks_.Rows();
    spread_.Open(document, session.ModelIndex(), session.Profile(), material,
                 edit::MaterialsLike(document, session.ModelIndex(), session.Profile(), material, picked));
    // Of another game's block or another kind: the form is of the one alone.
    if (!spread_.Several())
        ui::SeveralPicked(slotPicks_.Count(), model.materialSlots[slot].c_str());
    // A StarCraft II or Heroes block has its own forms (material_forms_sc2.cpp).
    if (const auto* m3 = std::get_if<native::M3Material>(&set->materials[material].Native())) {
        const native::M3Material block = *m3;
        BuildM3MaterialForm(session, slot, material, block);
        return;
    }
    const auto* found = std::get_if<native::MdxMaterial>(&set->materials[material].Native());
    if (!found)
        return;
    const native::MdxMaterial block = *found;
    if (formSlot_ != slot) {
        formSlot_ = slot;
        formLayer_ = 0;
        formMap_ = 0;
        layersActive_ = false;
        nameBuffer_ = model.materialSlots[slot];
    }
    if (shotLayer_ != wem::kInvalidIndex)
        formLayer_ = shotLayer_;
    formLayer_ = std::min<u32>(formLayer_, static_cast<u32>(block.layers.size()) - 1u);
    // An undo, a rename from the list: the scratch follows the document unless
    // the field is being typed into.
    if (!ImGui::IsAnyItemActive() && nameBuffer_ != model.materialSlots[slot])
        nameBuffer_ = model.materialSlots[slot];

    // The longest of the labels, a curve button after them.
    const form_kit::LabelRoom room({"mat.field.priority_plane", "mat.field.filter_mode", "mat.field.source_version",
                                    "mat.field.emissive_gain", "mat.field.fresnel_colour",
                                    "mat.field.fresnel_opacity", "mat.field.fresnel_team"},
                                   ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.x);
    if (MaterialSection())
        BuildMaterialHeader(session, slot, material, block);
    if (ui::Section("mat.section.layers", ui::Icon::Frames)) {
        BuildLayerStack(session, slot, material, block);
        // The stack may have just been rewritten; the form reads the block afresh.
        const auto* current = std::get_if<native::MdxMaterial>(
            &session.Document().models[session.ModelIndex()].setFor(session.Profile())->materials[material].Native());
        if (current && formLayer_ < current->layers.size())
            BuildLayerForm(session, slot, material, *current);
    }
    ForgetLayerRequests();
    BuildAnimation(session, slot);
}

// ---- The header (§7.1) -----------------------------------------------------------

void MaterialPanel::BuildMaterialHeader(edit::EditSession& session, u32 slot, u32 material,
                                        const native::MdxMaterial& block) {
    BuildMaterialName(session, slot);

    {
        native::MdxMaterial edited = block;
        int priority = edited.priorityPlane;
        const bool changed = ui::MixedDragInt<i32>(T("mat.field.priority_plane"), &priority, 1, 0.2f, INT_MIN, INT_MAX,
                                                   spread_.Ask(edited, edited.priorityPlane));
        edited.priorityPlane = priority;
        ContinuousWrite(session, material, changed, edited);
        ImGui::SetItemTooltip("%s", T("mat.field.priority_plane.tip"));
    }
    if (ImGui::TreeNode(T("mat.field.legacy_flags"))) {
        ImGui::SetItemTooltip("%s", T("mat.field.legacy_flags.tip"));
        native::MdxMaterial edited = block;
        u32 word = static_cast<u32>(edited.flags);
        const u32 differ = spread_.AskBits(edited, edited.flags);
        u32 pressed = 0;
        bool changed = false;
        for (const Bit& bit : kMaterialBits)
            changed |= BitCheckbox(bit, word, differ, &pressed);
        // The word itself, so an unnamed bit round-trips.
        if (HexWord(T("mat.field.raw_flags"), word, differ != 0)) {
            pressed = ~0u;
            changed = true;
        }
        ImGui::SetItemTooltip("%s", T("mat.m3.raw_flags.tip"));
        if (changed) {
            spread_.Set(pressed);
            edited.flags = static_cast<native::MdxMaterialFlag>(word);
            DiscreteWrite(session, material, edited);
        }
        ImGui::TreePop();
    } else {
        ImGui::SetItemTooltip("%s", T("mat.field.legacy_flags.tip"));
    }
    ImGui::LabelText(T("mat.field.source_version"), "%u", block.sourceVersion);
    ImGui::SetItemTooltip("%s", T("mat.field.source_version.tip"));
}

void MaterialPanel::SayPasteRefused(const edit::LayerPasteOutcome& outcome) {
    using enum edit::LayerPasteRefusal;
    switch (outcome.refusal) {
    case None:
        return;
    case Empty:
        notice_ = T("mat.layer.paste.empty");
        return;
    case Game:
        notice_ = T("mat.layer.paste.game");
        return;
    case Shader:
        notice_ = T("mat.layer.paste.shader");
        return;
    case Slot:
        notice_ = T("mat.layer.paste.slot");
        return;
    case Block:
        notice_ = outcome.why.empty() ? std::string(T("mat.layer.paste.shader")) : outcome.why;
        return;
    }
}

void MaterialPanel::LayerClipButtons(bool canCopy) {
    using hotkeys::Hotkey;
    if (track_ui::IconButton("##copylayer", ui::Icon::Copy, canCopy))
        layerCopyRequested_ = true;
    ui::VerbTip("mat.layer.copy.tip", Hotkey::LayerCopy);
    ImGui::SameLine();
    const bool held = !edit::SharedLayerClipboard().empty();
    if (track_ui::IconButton("##pastelayer", ui::Icon::Paste, held))
        layerPasteRequested_ = true;
    ui::VerbTip(held ? "mat.layer.paste.tip" : "mat.layer.paste.empty", Hotkey::LayerPaste);
}

void MaterialPanel::LayerClipMenu() {
    using hotkeys::Hotkey;
    if (ImGui::MenuItem(T("mat.layer.copy"), hotkeys::Label(Hotkey::LayerCopy).c_str()))
        layerCopyRequested_ = true;
    if (ImGui::MenuItem(T("mat.layer.paste"), hotkeys::Label(Hotkey::LayerPaste).c_str(), false,
                        !edit::SharedLayerClipboard().empty()))
        layerPasteRequested_ = true;
}

void MaterialPanel::BuildLayerStack(edit::EditSession& session, u32 slot, u32 material,
                                    const native::MdxMaterial& block) {
    const wem::Document& document = session.Document();
    // Each row: its index, its colour map's thumbnail, its filter mode and its
    // alpha. The first is marked base: its filter mode is how the whole stack
    // meets the scene, so moving a layer into first place changes the
    // material's blend (§7.2).
    constexpr f32 kLayerThumb = 20.0f;
    layerPicks_.Follow(formLayer_, block.layers.size(), (session.Serial() << 20) ^ material);
    const ImGuiIO& io = ImGui::GetIO();
    const u32 count = static_cast<u32>(block.layers.size());
    // Asked for by the buttons, the rows' menu, a drag or the Delete key.
    enum class Ask : u8 { None, Add, Duplicate, Remove, Up, Down, Drop };
    Ask ask = layerDeleteRequested_ ? Ask::Remove : Ask::None;
    u32 dropAt = 0;
    for (u32 i = 0; i < count; ++i) {
        const native::MdxLayer& layer = block.layers[i];
        const u32 filter = std::min<u32>(static_cast<u32>(layer.filterMode),
                                         static_cast<u32>(std::size(kFilterKeys)) - 1u);
        char row[256];
        std::snprintf(row, sizeof(row), "##layer%u", i);
        const bool picked = layerPicks_.Has(i);
        if (ui::PickRow(row, picked, ImGuiSelectableFlags_AllowOverlap, ImVec2(0.0f, kLayerThumb))) {
            layerPicks_.Click(i, io.KeyCtrl, io.KeyShift);
            formLayer_ = layerPicks_.Primary();
            layersActive_ = true;
            notice_.clear();
        }
        const ImVec2 at = ImGui::GetItemRectMin();
        const ImVec2 to = ImGui::GetItemRectMax();
        // A row drags to another place, with the others picked when it is one
        // of them.
        if (count > 1 && ImGui::BeginDragDropSource()) {
            layerPicks_.Menu(i);
            formLayer_ = layerPicks_.Primary();
            layersActive_ = true;
            ImGui::SetDragDropPayload(kLayersPayload, nullptr, 0);
            char dragged[64];
            std::snprintf(dragged, sizeof(dragged), T("mat.layer.row"), static_cast<int>(i));
            ui::SeveralPicked(layerPicks_.Count(), dragged);
            if (layerPicks_.Count() == 1)
                ImGui::TextUnformatted(dragged);
            ImGui::EndDragDropSource();
        }
        if (ImGui::BeginDragDropTarget()) {
            const bool below = io.MousePos.y > (at.y + to.y) * 0.5f;
            if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(
                    kLayersPayload, ImGuiDragDropFlags_AcceptBeforeDelivery | ImGuiDragDropFlags_AcceptNoDrawDefaultRect)) {
                const f32 y = below ? to.y : at.y;
                ImGui::GetWindowDrawList()->AddLine(ImVec2(at.x, y), ImVec2(to.x, y),
                                                    ImGui::GetColorU32(ImGuiCol_DragDropTarget), 2.0f);
                if (payload->IsDelivery()) {
                    ask = Ask::Drop;
                    dropAt = below ? i + 1 : i;
                }
            }
            ImGui::EndDragDropTarget();
        }
        char menu[32];
        std::snprintf(menu, sizeof(menu), "##layermenu%u", i);
        if (ImGui::BeginPopupContextItem(menu)) {
            if (ImGui::IsWindowAppearing()) {
                layerPicks_.Menu(i);
                formLayer_ = layerPicks_.Primary();
                layersActive_ = true;
            }
            LayerClipMenu();
            if (ImGui::MenuItem(T("mat.layer.duplicate")))
                ask = Ask::Duplicate;
            if (ImGui::MenuItem(T("mat.layer.up"), nullptr, false, layerPicks_.Rows().front() > 0))
                ask = Ask::Up;
            if (ImGui::MenuItem(T("mat.layer.down"), nullptr, false, layerPicks_.Rows().back() + 1 < count))
                ask = Ask::Down;
            if (ImGui::MenuItem(T("mat.layer.remove"), hotkeys::Label(hotkeys::Hotkey::Delete).c_str(), false,
                                layerPicks_.Count() < count))
                ask = Ask::Remove;
            ImGui::EndPopup();
        }
        const u32 map = edit::ColourMapOfLayer(layer);
        if (ImGui::IsItemHovered() && !ImGui::IsDragDropActive())
            ImGui::SetTooltip("%s%s%s", TextureLabel(document, map).c_str(), i == 0 ? "\n" : "",
                              i == 0 ? T("mat.layer.base.tip") : "");
        ImGui::SameLine(0.0f, 0.0f);
        ImGui::SetCursorScreenPos(at);
        ImGui::AlignTextToFramePadding();
        ImGui::Text("%u", i);
        ImGui::SameLine();
        DrawTextureThumbnail(document, map, ImGui::GetCursorScreenPos().x, at.y, kLayerThumb);
        ImGui::Dummy(ImVec2(kLayerThumb, kLayerThumb));
        ImGui::SameLine();
        ImGui::Text("%s  %.2f", T(kFilterKeys[filter]), static_cast<double>(layer.alpha));
        if (i == 0) {
            ImGui::SameLine();
            ui::RowQuiet(picked, T("mat.layer.base"));
        }
    }
    const std::vector<u32> picked = layerPicks_.Rows();
    char name[64];
    std::snprintf(name, sizeof(name), T("mat.layer.row"), static_cast<int>(formLayer_));
    ui::SeveralPicked(picked.size(), name);

    const bool last = picked.size() >= count;
    if (ui::IconButton("##addlayer", ui::Icon::Add, T("mat.layer.add")))
        ask = Ask::Add;
    ui::VerbTip("mat.layer.add.tip");
    ImGui::SameLine();
    if (track_ui::IconButton("##duplicatelayer", ui::Icon::Duplicate))
        ask = Ask::Duplicate;
    ui::VerbTip("mat.layer.duplicate.tip");
    ImGui::SameLine();
    LayerClipButtons(!picked.empty());
    ImGui::SameLine();
    if (track_ui::IconButton("##removelayer", ui::Icon::Delete, !last))
        ask = Ask::Remove;
    if (last)
        ui::VerbTip("mat.layer.last");
    else
        ui::VerbTip("mat.layer.remove.tip", hotkeys::Hotkey::Delete);
    ImGui::SameLine();
    ImGui::BeginDisabled(picked.empty() || picked.front() == 0);
    if (ImGui::ArrowButton("##layerup", ImGuiDir_Up))
        ask = Ask::Up;
    ImGui::EndDisabled();
    ui::VerbTip("mat.layer.up.tip");
    ImGui::SameLine();
    ImGui::BeginDisabled(picked.empty() || picked.back() + 1 >= count);
    if (ImGui::ArrowButton("##layerdown", ImGuiDir_Down))
        ask = Ask::Down;
    ImGui::EndDisabled();
    ui::VerbTip("mat.layer.down.tip");

    // What the menu or a drag picked this frame counts.
    const std::vector<u32> rows = layerPicks_.Rows();
    if (layerCopyRequested_ && !rows.empty()) {
        edit::SharedLayerClipboard() = edit::CopyLayersToClipboard(document, block, rows);
        char text[128];
        std::snprintf(text, sizeof(text), T("mat.layer.copied"), static_cast<u32>(rows.size()));
        notice_ = text;
    }
    if (layerPasteRequested_) {
        // After the last of the picked ones, as Add and Duplicate put theirs.
        edit::LayerPasteOutcome pasted =
            edit::PasteLayers(session.Document(), session.ModelIndex(), session.Profile(), material,
                              rows.empty() ? count - 1u : rows.back(), edit::SharedLayerClipboard());
        notice_.clear();
        SayPasteRefused(pasted);
        if (session.Commit(std::move(pasted.edit))) {
            session.TextureSets().Remap(document.models[session.ModelIndex()], session.Profile(), slot, pasted.remap);
            layerPicks_.Made(pasted.made, count + pasted.made.size());
            formLayer_ = layerPicks_.Primary();
            layersActive_ = true;
        }
        return;
    }
    edit::LayerEdit op;
    std::vector<u32> made;
    switch (ask) {
    case Ask::None:
        break;
    case Ask::Add:
        op = edit::AddLayer(block, formLayer_);
        made = {formLayer_ + 1};
        break;
    case Ask::Duplicate:
        op = edit::DuplicateLayers(block, rows);
        for (u32 k = 0; k < rows.size(); ++k)
            made.push_back(rows[k] + k + 1);
        break;
    case Ask::Remove:
        op = edit::RemoveLayers(block, rows);
        if (op.ok)
            made = {std::min<u32>(rows.front(), static_cast<u32>(op.block.layers.size()) - 1u)};
        else
            notice_ = T("mat.layer.last");
        break;
    case Ask::Up:
        op = edit::MoveLayers(block, rows, rows.front() - 1);
        break;
    case Ask::Down:
        op = edit::MoveLayers(block, rows, rows.back() + 2);
        break;
    case Ask::Drop:
        op = edit::MoveLayers(block, rows, dropAt);
        break;
    }
    if (op.ok && made.empty())
        for (const u32 row : rows)
            made.push_back(op.remap[row]);
    if (op.ok) {
        // One entry, the layer map carrying every track and feature with its
        // layer (§6.1 steps 3 and 4), and what a keyed set was offered (§7.6).
        const u32 revision = session.Revision();
        DiscreteWrite(session, material, op.block, op.remap);
        if (session.Revision() != revision)
            session.TextureSets().Remap(document.models[session.ModelIndex()], session.Profile(), slot, op.remap);
        layerPicks_.Made(made, op.block.layers.size());
        formLayer_ = layerPicks_.Primary();
    }
}

// ---- A layer's texture set (§7.6) ------------------------------------------------------

// ---- The texture form (§8.1) ---------------------------------------------------------

// ---- The image (§8.2) ------------------------------------------------------------------

// ---- The material preview (§9) ----------------------------------------------------

namespace {

/// The profile that draws @p slot for a preview: the one asked for when it
/// binds the slot, else whichever Warcraft III set does.
wem::ProfileId PreviewProfile(const wem::Model& model, u32 slot, wem::ProfileId wanted) {
    if (edit::IsMaterialProfile(wanted) && edit::SlotBound(model, slot, wanted))
        return wanted;
    for (const wem::ProfileMaterialSet& set : model.profileSets)
        if (edit::IsMaterialProfile(set.profile) && edit::SlotBound(model, slot, set.profile))
            return set.profile;
    // A Generic session's thumbnail is of a Warcraft III set when the slot has
    // one, and otherwise of nothing: no preview draws Generic.
    return edit::DrawnProfile(wanted);
}

/// The model's other generation beside @p profile: Classic for an HD one, and
/// for anything else the HD set it carries.
wem::ProfileId OtherProfile(const wem::Model& model, wem::ProfileId profile) {
    if (wem::IsStarCraft(profile))
        return profile == wem::ProfileId::Sc2 ? wem::ProfileId::Heroes : wem::ProfileId::Sc2;
    if (wem::IsWc3Hd(profile))
        return wem::ProfileId::Wc3Classic;
    return !model.setFor(wem::ProfileId::Wc3Reforged) && model.setFor(wem::ProfileId::Wc3Definitive)
               ? wem::ProfileId::Wc3Definitive
               : wem::ProfileId::Wc3Reforged;
}

/// A Warcraft III set by the two words its corner reads. Game terms, in no
/// catalog.
const char* ShadingWord(wem::ProfileId profile) {
    if (wem::IsStarCraft(profile))
        return profile == wem::ProfileId::Heroes ? "HotS" : "SC2";
    return profile == wem::ProfileId::Wc3Definitive ? "DE" : wem::IsWc3Hd(profile) ? "HD" : "SD";
}
const char* GenerationWord(wem::ProfileId profile) {
    if (wem::IsStarCraft(profile))
        return profile == wem::ProfileId::Heroes ? "Heroes of the Storm" : "StarCraft II";
    return profile == wem::ProfileId::Wc3Definitive ? "Definitive"
           : wem::IsWc3Hd(profile)                  ? "Reforged"
                                                    : "Classic";
}

} // namespace

void MaterialPanel::DrawMaterialThumbnail(edit::EditSession& session, u32 slot, f32 x, f32 y,
                                          f32 size) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 a(x, y);
    const ImVec2 b(x + size, y + size);
    const Document* doc = ctx_.app.Documents().Active();
    // Only rows on screen ask for a cell (§9.7).
    if (pool_ && doc && ImGui::IsRectVisible(a, b)) {
        const wem::Model& model = session.Document().models[session.ModelIndex()];
        MaterialPreviewPool::Request request;
        request.documentScene = doc->scene;
        request.provider = doc->provider;
        request.document = &session.Document();
        request.model = session.ModelIndex();
        request.profile = PreviewProfile(model, slot, session.Profile());
        request.slot = slot;
        request.options = session.PreviewOptions();
        request.options.animate = false;
        const renderer::model::Actor* actor = ctx_.app.Playback().FocusActor();
        request.teamColor = actor ? actor->teamColor : 0x000000FFu;
        // A 64-pixel target drawn at 32 points: a still, never animated.
        const gfx::TextureHandle texture = pool_->Thumbnail(request, static_cast<int>(size * 2.0f));
        if (texture != gfx::TextureHandle::Invalid) {
            dl->AddImage(static_cast<ImTextureID>(static_cast<std::uint64_t>(texture)), a, b);
            return;
        }
    }
    dl->AddRect(a, b, ImGui::GetColorU32(ImGuiCol_Border), 3.0f);
}

void MaterialPanel::BuildPreviewPane(edit::EditSession& session, u32 slot) {
    if (previewWindowShown_) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%s", T("preview.window.shown"));
        ImGui::SameLine();
        if (ImGui::SmallButton(T("preview.window.close")))
            previewWindow_ = false;
        return;
    }
    const f32 width = ImGui::GetContentRegionAvail().x;
    BuildPreviewView(session, slot, width, std::min(width, 190.0f), false);
}

void MaterialPanel::BuildPreviewWindow(edit::EditSession& session) {
    previewWindowShown_ = false;
    if (!previewWindow_ || !session.Nodes())
        return;
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const u32 slot = session.MaterialPicks().slot;
    const bool forms = edit::IsMaterialProfile(session.Profile());
    const bool shows = forms && slot < model.materialSlots.size();

    // The window's name stays put while its title follows the selection.
    std::string title = T("preview.window.title");
    if (shows)
        title += " - " + model.materialSlots[slot];
    title += "###materialpreview";
    // Centred on the view, 70 % of its short side, the first time.
    const ui::Rect view = ui::ViewportRect(ctx_.app);
    const f32 side = 0.7f * std::min(view.max.x - view.min.x, view.max.y - view.min.y);
    ui::SetNextWindowSavedSize("materialpreview", ImVec2(side, side), ImGuiCond_Once);
    ImGui::SetNextWindowPos(ImVec2(0.5f * (view.min.x + view.max.x), 0.5f * (view.min.y + view.max.y)),
                            ImGuiCond_Once, ImVec2(0.5f, 0.5f));
    bool open = true;
    if (ui::BeginToolWindow(title.c_str(), &open,
                            ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar |
                                ImGuiWindowFlags_NoScrollWithMouse)) {
        ui::KeepWindowSize("materialpreview");
        const ImVec2 avail = ImGui::GetContentRegionAvail();
        if (shows)
            previewWindowShown_ = BuildPreviewView(session, slot, std::floor(std::max(avail.x, 64.0f)),
                                                   std::floor(std::max(avail.y, 64.0f)), true);
        if (!previewWindowShown_)
            ui::WrappedText(T(!forms ? "mat.panel.generic" : "mat.panel.empty"));
    }
    ImGui::End();
    if (!open)
        previewWindow_ = false;
}

bool MaterialPanel::BuildPreviewView(edit::EditSession& session, u32 slot, f32 width, f32 height, bool fill) {
    const Document* doc = ctx_.app.Documents().Active();
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    if (!pool_ || !doc || slot >= model.materialSlots.size())
        return false;
    // The other set's material, read-only, is the one place it can be seen at
    // all (§9.5); it is only offered when that set binds the slot.
    const wem::ProfileId other = OtherProfile(model, session.Profile());
    const bool otherBinds = edit::SlotBound(model, slot, other);
    if (!otherBinds)
        previewOther_ = false;
    const wem::ProfileId shown =
        previewOther_ ? other : PreviewProfile(model, slot, session.Profile());

    const ImVec2 a = ImGui::GetCursorScreenPos();
    const ImVec2 b(a.x + width, a.y + height);
    // Under the buttons drawn over it, which take the pointer where they are.
    ImGui::SetNextItemAllowOverlap();
    ImGui::InvisibleButton("##preview", ImVec2(width, height),
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    // The main view's own mapping (EDIT_MODE §7.1): right-drag orbits, the
    // wheel zooms; a double-click resets. Nothing in a preview is selectable.
    // The wheel is taken from the panel's scroll while the pointer is here; a
    // wheel the panel is still scrolling with stays the panel's.
    const ImGuiIO& io = ImGui::GetIO();
    if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Right, 0.0f))
        pool_->Orbit(io.MouseDelta.x, io.MouseDelta.y);
    if (ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY) && io.MouseWheel != 0.0f)
        pool_->Zoom(ui::ZoomWheel());
    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
        pool_->ResetCamera();

    MaterialPreviewPool::Request request;
    request.documentScene = doc->scene;
    request.provider = doc->provider;
    request.document = &session.Document();
    request.model = session.ModelIndex();
    request.profile = shown;
    request.slot = slot;
    request.options = session.PreviewOptions();
    // The ribbon lists the edited profile's views. Showing the other profile,
    // one it cannot answer would draw the hatch, so it is drawn shaded.
    if (!DebugViewInFamily(request.options.view, edit::PreviewFamilyOf(shown)))
        request.options.view = DebugView::Off;
    const renderer::model::Actor* actor = ctx_.app.Playback().FocusActor();
    request.teamColor = actor ? actor->teamColor : 0x000000FFu;
    request.sequence = ctx_.app.Playback().ActiveSequence();

    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(a, b, ImGui::GetColorU32(ImGuiCol_FrameBg));
    if (fill) {
        const MaterialPreviewPool::Framed image =
            pool_->LargeBox(request, static_cast<int>(width), static_cast<int>(height));
        if (image.texture != gfx::TextureHandle::Invalid)
            dl->AddImage(static_cast<ImTextureID>(static_cast<std::uint64_t>(image.texture)), a, b,
                         ImVec2(image.u, image.v), ImVec2(1.0f - image.u, 1.0f - image.v));
    } else {
        const f32 side = std::min(width, height);
        const ImVec2 at(a.x + (width - side) * 0.5f, a.y);
        const gfx::TextureHandle texture = pool_->Large(request, static_cast<int>(side));
        if (texture != gfx::TextureHandle::Invalid)
            dl->AddImage(static_cast<ImTextureID>(static_cast<std::uint64_t>(texture)), at,
                         ImVec2(at.x + side, at.y + side));
        // Top right: the same preview in a window of its own.
        ImGui::SetCursorScreenPos(ImVec2(b.x - ImGui::GetFrameHeight() - 6.0f, a.y + 6.0f));
        if (track_ui::IconButton("##previewwindow", ui::Icon::PopOut))
            previewWindow_ = true;
        ImGui::SetItemTooltip("%s", T("preview.window.tip"));
    }

    // The corner: which profile this is, and whether it follows the mouse.
    char corner[96];
    std::snprintf(corner, sizeof(corner), "%s - %s", ShadingWord(shown), GenerationWord(shown));
    const ImVec2 chip(a.x + 6.0f, b.y - ImGui::GetTextLineHeight() - 6.0f);
    ImGui::SetCursorScreenPos(chip);
    if (otherBinds) {
        if (ImGui::SmallButton(corner))
            previewOther_ = !previewOther_;
        ImGui::SetItemTooltip("%s", T("preview.other_profile.tip"));
    } else {
        ImGui::TextUnformatted(corner);
    }
    if (previewOther_) {
        char line[96];
        std::snprintf(line, sizeof(line), T("preview.read_only"), GenerationWord(other));
        ImGui::SameLine();
        ImGui::TextDisabled("%s", line);
    }
    const char* state = pool_->ReleaseOnly() ? T("preview.release_only")
                                             : (request.options.animate ? T("preview.animate") : nullptr);
    if (state) {
        const f32 w = ImGui::CalcTextSize(state).x;
        ImGui::SetCursorScreenPos(ImVec2(b.x - w - 6.0f, chip.y));
        ImGui::TextDisabled("%s", state);
    }
    // The window's box is all of it, so nothing is left below to scroll to.
    ImGui::SetCursorScreenPos(ImVec2(a.x, fill ? b.y : b.y + ImGui::GetStyle().ItemSpacing.y));
    ImGui::Dummy(ImVec2(0.0f, 0.0f));
    return true;
}

// ---- Picking a file (§5.5, §5.6) -------------------------------------------------------

} // namespace whiteout::flakes
