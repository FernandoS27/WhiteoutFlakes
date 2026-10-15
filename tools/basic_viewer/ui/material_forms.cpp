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

#include "ui/material_panel.h"
#include "ui/hotkeys.h"
#include "ui/material_form_widgets.h"
#include "ui/widgets.h"

#include "app/storage_explorer_host.h"
#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "edit/edit_document.h"
#include "edit/anim_channels.h"
#include "edit/edit_session.h"
#include "edit/material_edits.h"
#include "edit/texture_sets.h"
#include "edit/timeline_state.h"
#include "export/texture_io.h"
#include "imgui_palette.h"
#include "localization.h"
#include "renderer/model/model_instance.h"
#include "texture_thumbnail_cache.h"
#include "ui/curve_editor.h"
#include "ui/file_dialogs.h"
#include "ui/material_preview_pool.h"
#include "ui/texture_view.h"
#include "ui/track_controls.h"
#include "ui/ui_context.h"
#include "ui/ui_metrics.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <whiteout/models/wem/converters.h>

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <span>
#include <string>
#include <utility>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;
namespace native = ::whiteout::models::wem::native;

namespace {

const char* T(const char* key) {
    return i18n::tr(key);
}

/// The pane a texture's picture is fitted into, and a row thumbnail's square.
constexpr f32 kPaneHeight = 180.0f;
constexpr f32 kRowThumb = 32.0f;
constexpr int kPaneEdge = 1024;
constexpr int kRowEdge = 64;

/// MDX filter modes in file order, as the form names them (§7.3). The first
/// layer's is how the whole stack meets the scene, which its row says.
constexpr const char* kFilterKeys[] = {
    "edit.filter.none",      "edit.filter.alpha_key", "edit.filter.blend",     "edit.filter.additive",
    "edit.filter.add_alpha", "edit.filter.modulate",  "edit.filter.modulate2x",
};
static_assert(std::size(kFilterKeys) == static_cast<usize>(native::MdxFilterMode::Count));

using material_ui::Bit;
using material_ui::BitCheckbox;
using material_ui::HexWord;
using material_ui::KeyedBadge;

/// The material header's named bits (§7.1). Read by nothing in 3.0.0 and by
/// the viewer only for Two-sided, so they sit under "Legacy flags".
constexpr Bit kMaterialBits[] = {
    {0x1, "mat.bit.constant_colour"},       {0x2, "mat.bit.two_sided"},
    {0x4, "mat.bit.unfogged"},              {0x8, "mat.bit.sort_primitives_near_z"},
    {0x10, "mat.bit.sort_primitives_far_z"}, {0x20, "mat.bit.full_resolution"},
};

/// A layer's shading bits a checkbox can say the effect of (§7.3, §7.4). Wrap
/// is on the texture and Unlit is unmeasured: both stay in the raw word only.
constexpr Bit kLayerBits[] = {
    {0x1, "mat.bit.unshaded"},      {0x10, "mat.bit.two_sided"},   {0x20, "mat.bit.unfogged"},
    {0x40, "mat.bit.no_depth_test"}, {0x80, "mat.bit.no_depth_set"},
};
/// Read by the shadow pass from any layer Reforged's HD pass draws.
constexpr Bit kBackFacesShadows{0x200, "mat.bit.back_faces_shadows"};
/// Read only with an ORM map, which only the six-slot layers have.
constexpr Bit kAmbientOcclusion{0x400, "mat.bit.ambient_occlusion", "mat.bit.ambient_occlusion.tip"};
constexpr u32 kSphereEnvMap = 0x2;

struct Shader {
    native::MdxShaderType type;
    const char* key;
    const char* tip = nullptr;
};
/// Warcraft III's model shaders. A Reforged model uses all four and a classic
/// model SD alone (§7.2); `edit::ShaderAllowed` is the rule, and the combo
/// offers what it allows.
constexpr Shader kShaders[] = {
    {native::MdxShaderType::HD, "mat.shader.hd"},
    {native::MdxShaderType::Crystal, "mat.shader.crystal", "mat.shader.crystal.tip"},
    {native::MdxShaderType::SDOnHD, "mat.shader.sd_on_hd"},
    {native::MdxShaderType::SD, "mat.shader.sd"},
};

/// The six Reforged slots, by position — the adapter reads them by position and
/// never looks at their `slot` field, so the rows are fixed (§7.4).
constexpr const char* kSlotKeys[] = {"mat.slot.diffuse", "mat.slot.normal", "mat.slot.orm",
                                     "mat.slot.emissive", "mat.slot.team", "mat.slot.environment"};
constexpr u32 kEnvironmentSlot = 5;
/// Each one's texture track, as the Curve Editor names it (`edit::MaterialTracks`).
constexpr const char* kMapTrackKeys[] = {"track.texture",          "track.texture.normal", "track.texture.orm",
                                         "track.texture.emissive", "track.texture.team",   "track.texture.environment"};

/// A texture set's kinds, as its combo names them (§7.6).
struct SetKind {
    edit::TextureSetKind kind;
    const char* key;
    const char* tip = nullptr;
};
constexpr SetKind kSetKinds[] = {
    {edit::TextureSetKind::Single, "texset.kind.single"},
    {edit::TextureSetKind::Loop, "texset.kind.loop", "texset.kind.loop.tip"},
    {edit::TextureSetKind::Keyed, "texset.kind.keyed", "texset.kind.keyed.tip"},
};
/// What a frame made here shows for: ten a second, until it is given its own.
constexpr u32 kNewFrameMs = 100;
constexpr int kLongestFrameMs = 600000;
constexpr int kMostNumberedFrames = 512;
/// A loop's rows before its list scrolls inside the form.
constexpr usize kLoopRowsShown = 10;


using ui::DrawCheckers;
using ui::DrawFitted;
using ui::ImageKey;
using ui::IsTeamReplaceable;
using ui::TextureLabel;

/// What a set's row calls its texture: the file's stem, a replaceable's name.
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

/// A set row's texture in the room a narrow panel leaves it. The whole stem
/// when it fits. Else what the set's rows share (@p shared of its start) goes
/// first and then its end, so a numbered run keeps the number that tells its
/// rows apart wherever in the name it is; with nothing shared, the end stays.
std::string RowTextureName(const wem::Document& document, u32 texture, f32 room, usize shared) {
    constexpr const char* kEllipsis = "\xE2\x80\xA6";
    const std::string stem = TextureStem(document, texture);
    const auto fits = [&](const std::string& text) { return ImGui::CalcTextSize(text.c_str()).x <= room; };
    if (fits(stem))
        return stem;
    if (shared > 0 && shared < stem.size()) {
        std::string rest = stem.substr(shared);
        if (fits(kEllipsis + rest))
            return kEllipsis + rest;
        while (rest.size() > 1) {
            // A whole character at a time, never half a UTF-8 sequence.
            while (!rest.empty()) {
                const u8 last = static_cast<u8>(rest.back());
                rest.pop_back();
                if ((last & 0xC0) != 0x80)
                    break;
            }
            if (fits(kEllipsis + rest + kEllipsis))
                break;
        }
        return kEllipsis + rest + kEllipsis;
    }
    usize from = 0;
    while (from < stem.size() && !fits(kEllipsis + stem.substr(from))) {
        ++from;
        while (from < stem.size() && (static_cast<u8>(stem[from]) & 0xC0) == 0x80)
            ++from;
    }
    return kEllipsis + stem.substr(from);
}

u32 BoundMaterial(const wem::Model& model, wem::ProfileId profile, u32 slot) {
    const wem::ProfileMaterialSet* set = model.setFor(profile);
    if (!set || slot >= set->slotBindings.size() || set->slotBindings[slot].byLook.empty())
        return wem::kInvalidIndex;
    return set->slotBindings[slot].byLook[0];
}

} // namespace

// ---- Writing ---------------------------------------------------------------------

void MaterialPanel::ContinuousWrite(edit::EditSession& session, u32 material, bool changed,
                                    const native::MdxMaterial& block) {
    wem::Document& document = session.Document();
    // Captured on activation, BEFORE this frame's write: a slider clicked
    // somewhere along its track has already moved on the frame it activates.
    if (ImGui::IsItemActivated() && !gestureActive_) {
        gestureCapture_ = edit::CaptureMaterial(document, session.ModelIndex(), session.Profile(), material);
        gestureActive_ = true;
    }
    if (changed)
        edit::ApplyMaterialBlock(document, session.ModelIndex(), session.Profile(), material, block);
    if (ImGui::IsItemDeactivated() && gestureActive_) {
        gestureActive_ = false;
        session.Commit(edit::MakeMaterialValueEdit(document, session.ModelIndex(),
                                                   std::move(gestureCapture_)));
        gestureCapture_ = {};
    }
}

void MaterialPanel::DiscreteWrite(edit::EditSession& session, u32 material,
                                  const native::MdxMaterial& block, const std::vector<u32>& remap) {
    std::string why;
    edit::MaterialValueEdit edit = edit::SetMaterialBlock(
        session.Document(), session.ModelIndex(), session.Profile(), material, block, remap, &why);
    if (!why.empty())
        notice_ = why;
    session.Commit(std::move(edit));
}

void MaterialPanel::CommitTexture(edit::EditSession& session, u32 texture,
                                  const wem::TextureRef& value) {
    session.Commit(edit::SetTexture(session.Document(), texture, value));
}

bool MaterialPanel::TexturePicker(const char* id, const wem::Document& document, u32& texture, f32 narrower) {
    bool picked = false;
    ImGui::PushID(id);
    // The arrow opens the texture on the Textures tab.
    ImGui::SetNextItemWidth(std::max(ui::GoToFieldWidth() - narrower, 1.0f));
    if (ImGui::BeginCombo("##texture", TextureLabel(document, texture).c_str())) {
        for (u32 t = 0; t < document.textures.size(); ++t) {
            if (ImGui::Selectable(TextureLabel(document, t).c_str(), t == texture)) {
                picked = t != texture;
                texture = t;
            }
            if (!document.textures[t].path.empty() && ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", document.textures[t].path.c_str());
        }
        ImGui::EndCombo();
    }
    ui::GoToThenLabel(ctx_, id, UiContext::GoToRequest::Kind::Texture, texture, texture < document.textures.size());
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

void MaterialPanel::BuildMaterialForm(edit::EditSession& session, u32 slot) {
    wem::Document& document = session.Document();
    const wem::Model& model = document.models[session.ModelIndex()];
    const u32 material = BoundMaterial(model, session.Profile(), slot);
    const wem::ProfileMaterialSet* set = model.setFor(session.Profile());
    if (!set || material >= set->materials.size())
        return;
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
        nameBuffer_ = model.materialSlots[slot];
    }
    if (shotLayer_ != wem::kInvalidIndex)
        formLayer_ = shotLayer_;
    formLayer_ = std::min<u32>(formLayer_, static_cast<u32>(block.layers.size()) - 1u);
    // An undo, a rename from the list: the scratch follows the document unless
    // the field is being typed into.
    if (!ImGui::IsAnyItemActive() && nameBuffer_ != model.materialSlots[slot])
        nameBuffer_ = model.materialSlots[slot];

    // ---- The header (§7.1) ----
    ImGui::SeparatorText(T("mat.section.material"));
    BuildMaterialName(session, slot);

    {
        native::MdxMaterial edited = block;
        int priority = edited.priorityPlane;
        const bool changed = ImGui::DragInt(T("mat.field.priority_plane"), &priority, 0.2f);
        edited.priorityPlane = priority;
        ContinuousWrite(session, material, changed, edited);
    }
    if (ImGui::TreeNode(T("mat.field.legacy_flags"))) {
        ImGui::SetItemTooltip("%s", T("mat.field.legacy_flags.tip"));
        native::MdxMaterial edited = block;
        u32 word = static_cast<u32>(edited.flags);
        bool changed = false;
        for (const Bit& bit : kMaterialBits)
            changed |= BitCheckbox(bit, word);
        // The word itself, so an unnamed bit round-trips.
        if (HexWord(T("mat.field.raw_flags"), word))
            changed = true;
        if (changed) {
            edited.flags = static_cast<native::MdxMaterialFlag>(word);
            DiscreteWrite(session, material, edited);
        }
        ImGui::TreePop();
    } else {
        ImGui::SetItemTooltip("%s", T("mat.field.legacy_flags.tip"));
    }
    ImGui::LabelText(T("mat.field.source_version"), "%u", block.sourceVersion);

    BuildLayerStack(session, slot, material, block);
    // The stack may have just been rewritten; the form reads the block afresh.
    const auto* current = std::get_if<native::MdxMaterial>(
        &session.Document().models[session.ModelIndex()].setFor(session.Profile())->materials[material].Native());
    if (current && formLayer_ < current->layers.size())
        BuildLayerForm(session, slot, material, *current);
    BuildAnimation(session, slot);
}

void MaterialPanel::BuildLayerStack(edit::EditSession& session, u32 slot, u32 material,
                                    const native::MdxMaterial& block) {
    const wem::Document& document = session.Document();
    ImGui::SeparatorText(T("mat.section.layers"));
    // Each row: its index, its colour map's thumbnail, its filter mode and its
    // alpha. The first is marked base: its filter mode is how the whole stack
    // meets the scene, so moving a layer into first place changes the
    // material's blend (§7.2).
    constexpr f32 kLayerThumb = 20.0f;
    for (u32 i = 0; i < block.layers.size(); ++i) {
        const native::MdxLayer& layer = block.layers[i];
        const u32 filter = std::min<u32>(static_cast<u32>(layer.filterMode),
                                         static_cast<u32>(std::size(kFilterKeys)) - 1u);
        char row[256];
        std::snprintf(row, sizeof(row), "##layer%u", i);
        if (ImGui::Selectable(row, formLayer_ == i, ImGuiSelectableFlags_AllowOverlap,
                              ImVec2(0.0f, kLayerThumb)))
            formLayer_ = i;
        const ImVec2 at = ImGui::GetItemRectMin();
        const u32 map = edit::ColourMapOfLayer(layer);
        if (ImGui::IsItemHovered())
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
            ImGui::TextDisabled("%s", T("mat.layer.base"));
        }
    }

    edit::LayerEdit op;
    u32 selectAfter = formLayer_;
    if (ImGui::SmallButton(T("mat.layer.add"))) {
        op = edit::AddLayer(block, formLayer_);
        selectAfter = formLayer_ + 1;
    }
    ImGui::SameLine();
    if (ImGui::SmallButton(T("mat.layer.duplicate"))) {
        op = edit::DuplicateLayer(block, formLayer_);
        selectAfter = formLayer_ + 1;
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(block.layers.size() <= 1);
    if (ImGui::SmallButton(T("mat.layer.remove")))
        op = edit::RemoveLayer(block, formLayer_);
    ImGui::EndDisabled();
    if (block.layers.size() <= 1)
        ImGui::SetItemTooltip("%s", T("mat.layer.last"));
    ImGui::SameLine();
    ImGui::BeginDisabled(formLayer_ == 0);
    if (ImGui::SmallButton(T("mat.layer.up"))) {
        op = edit::MoveLayer(block, formLayer_, true);
        selectAfter = formLayer_ - 1;
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(formLayer_ + 1 >= block.layers.size());
    if (ImGui::SmallButton(T("mat.layer.down"))) {
        op = edit::MoveLayer(block, formLayer_, false);
        selectAfter = formLayer_ + 1;
    }
    ImGui::EndDisabled();
    if (op.ok) {
        // One entry, the layer map carrying every track and feature with its
        // layer (§6.1 steps 3 and 4), and what a keyed set was offered (§7.6).
        const u32 revision = session.Revision();
        DiscreteWrite(session, material, op.block, op.remap);
        if (session.Revision() != revision)
            session.TextureSets().Remap(document.models[session.ModelIndex()], session.Profile(), slot, op.remap);
        formLayer_ = std::min<u32>(selectAfter, static_cast<u32>(op.block.layers.size()) - 1u);
    }
}

void MaterialPanel::BuildLayerForm(edit::EditSession& session, u32 slot, u32 material,
                                   native::MdxMaterial block) {
    const wem::Document& document = session.Document();
    const wem::Model& model = document.models[session.ModelIndex()];
    const u32 index = formLayer_;
    const std::vector<edit::LayerAnimation> animation =
        edit::AnimationOfSlot(document, session.ModelIndex(), session.Profile(), slot);
    const edit::LayerAnimation keyed = index < animation.size() ? animation[index] : edit::LayerAnimation{};
    native::MdxLayer& layer = block.layers[index];
    // The layer's own shading, not the set's: a Reforged model's SD layer takes
    // the classic fields. The import writes `isHd` from the shader.
    const bool hd = layer.isHd;
    if (shotMap_ != wem::kInvalidIndex)
        formMap_ = shotMap_;
    // A classic layer has its colour map alone, and the environment slot is not
    // the form's to set.
    if (!hd || formMap_ >= layer.subTextures.size() || formMap_ == kEnvironmentSlot)
        formMap_ = 0;
    // HD, Crystal and SD on HD also take the Reforged layer's own fields: the
    // emissive gain, the fresnel and the shadow bit. SD on HD keeps its one
    // colour map.
    const bool reforgedFields = hd || layer.shaderType == native::MdxShaderType::SDOnHD;

    char title[64];
    std::snprintf(title, sizeof(title), T("mat.layer.row"), static_cast<int>(index));
    if (shotScrollToLayer_)
        ImGui::SetScrollHereY(0.0f);
    ImGui::SeparatorText(title);

    // ---- Blend mode ----
    {
        int filter = static_cast<int>(layer.filterMode);
        if (ImGui::Combo(T("mat.field.filter_mode"), &filter,
                         [](void*, int i) { return T(kFilterKeys[i]); }, nullptr,
                         static_cast<int>(std::size(kFilterKeys)))) {
            layer.filterMode = static_cast<native::MdxFilterMode>(filter);
            DiscreteWrite(session, material, block);
            return;
        }
    }

    // ---- Maps: one colour map for a classic layer, six fixed rows for HD ----
    // A looping set plays its frames, and the map's own texture is the first
    // of them (§7.6): picked here, it is picked there.
    const auto mapPicked = [&](u32 map, u32 texture) {
        const edit::TextureSetView set =
            edit::TextureSetOf(document, session.ModelIndex(), session.Profile(), slot, index, map);
        if (set.kind == edit::TextureSetKind::Loop && !set.frames.empty()) {
            std::vector<edit::LoopFrame> frames = set.frames;
            frames.front().texture = texture;
            CommitLoop(session, slot, map, frames);
            return;
        }
        edit::SetMapOfLayer(layer, map, texture);
        DiscreteWrite(session, material, block);
    };
    if (!hd) {
        u32 texture = edit::ColourMapOfLayer(layer);
        if (TexturePicker(T("mat.field.colour_map"), document, texture)) {
            mapPicked(0, texture);
            return;
        }
        KeyedBadge(keyed.flipbook != 0);
    } else {
        const f32 side = ImGui::GetFrameHeight();
        const f32 inner = ImGui::GetStyle().ItemInnerSpacing.x;
        for (u32 s = 0; s < std::size(kSlotKeys) && s < layer.subTextures.size(); ++s) {
            ImGui::PushID(static_cast<int>(s));
            // Every slot has a texture set of its own (§7.6). Its button leads
            // the row, where the narrowest panel still shows it: it puts this
            // slot's set under the rows, and wears a dot while the slot is
            // more than a single texture.
            if (s == kEnvironmentSlot) {
                ImGui::Dummy(ImVec2(side, side));
            } else {
                const edit::TextureSetKind kind = SetKindShown(session, slot, index, s);
                char name[160];
                std::snprintf(name, sizeof(name), T("texset.label.of"), T(kSlotKeys[s]));
                if (track_ui::ToolButton("##set", ui::Icon::Frames, formMap_ == s, name,
                                         T(kSetKinds[static_cast<usize>(kind)].key)))
                    formMap_ = s;
                if (kind != edit::TextureSetKind::Single) {
                    const ImVec2 corner(ImGui::GetItemRectMax().x - 4.0f, ImGui::GetItemRectMin().y + 4.0f);
                    ImGui::GetWindowDrawList()->AddCircleFilled(corner, 3.0f, ImGui::GetColorU32(ImGuiCol_CheckMark));
                }
            }
            ImGui::SameLine(0.0f, inner);
            // The engine substitutes the map's own reflection for whatever is
            // bound, so the row is shown and not offered (§7.4).
            ImGui::BeginDisabled(s == kEnvironmentSlot);
            u32 texture = layer.subTextures[s].textureId;
            if (TexturePicker(T(kSlotKeys[s]), document, texture, side + inner)) {
                mapPicked(s, texture);
                ImGui::EndDisabled();
                ImGui::PopID();
                return;
            }
            ImGui::SameLine();
            if (ImGui::SmallButton(T("mat.slot.stock"))) {
                session.Commit(edit::SetSlotToStock(session.Document(), session.ModelIndex(),
                                                    session.Profile(), material, index, s));
                ImGui::EndDisabled();
                ImGui::PopID();
                return;
            }
            ImGui::SetItemTooltip("%s", T("mat.slot.stock.tip"));
            ImGui::EndDisabled();
            if (s == kEnvironmentSlot)
                ImGui::SetItemTooltip("%s", T("mat.slot.environment.tip"));
            ImGui::PopID();
        }
    }

    // ---- The texture set: one of the maps over time (§7.6) ----
    if (BuildTextureSet(session, slot, material, block))
        return;

    // ---- Alpha ----
    {
        const bool changed = ImGui::SliderFloat(T("mat.field.alpha"), &layer.alpha, 0.0f, 1.0f, "%.3f");
        ContinuousWrite(session, material, changed, block);
        KeyedBadge(keyed.alpha != 0);
    }

    // ---- Shading ----
    ImGui::TextDisabled("%s", T("mat.field.shading"));
    {
        u32 word = static_cast<u32>(layer.shadingFlags);
        bool changed = false;
        for (const Bit& bit : kLayerBits)
            changed |= BitCheckbox(bit, word);
        if (reforgedFields)
            changed |= BitCheckbox(kBackFacesShadows, word);
        if (hd) {
            changed |= BitCheckbox(kAmbientOcclusion, word);
            ImGui::SetItemTooltip("%s", T(kAmbientOcclusion.tip));
        } else {
            const Bit sphere{kSphereEnvMap, "mat.bit.sphere_env"};
            changed |= BitCheckbox(sphere, word);
        }
        if (HexWord(T("mat.field.raw_flags"), word))
            changed = true;
        if (changed) {
            layer.shadingFlags = static_cast<native::MdxShadingFlag>(word);
            DiscreteWrite(session, material, block);
            return;
        }
    }

    // ---- UV set: disabled while the sphere map replaces it ----
    {
        const bool sphere = !hd && (static_cast<u32>(layer.shadingFlags) & kSphereEnvMap) != 0;
        // What the model holds AND what the session's profile writes: a layer
        // pointed at an authoring set would sample nothing in the game
        // (EDIT_MODE_UV_DESIGN.md §9.1).
        const int sets = static_cast<int>(std::min(edit::WidestUvSetCount(model),
                                                   edit::ExportedUvSets(session.Profile())));
        int coord = static_cast<int>(layer.coordId);
        ImGui::BeginDisabled(sphere);
        const bool changed = ImGui::SliderInt(T("mat.field.uv_set"), &coord, 0, std::max(0, sets - 1));
        layer.coordId = static_cast<u32>(std::clamp(coord, 0, std::max(0, sets - 1)));
        ContinuousWrite(session, material, changed, block);
        ImGui::EndDisabled();
    }

    // ---- Shader: all four in a Reforged model, SD alone in a classic one ----
    {
        const wem::ProfileId profile = session.Profile();
        const bool classic = !wem::IsWc3Hd(profile);
        const bool materialWide = block.sourceVersion < 1100;
        const char* current = "?";
        for (const Shader& shader : kShaders)
            if (shader.type == layer.shaderType)
                current = T(shader.key);
        if (ImGui::BeginCombo(T("mat.field.shader"), current)) {
            for (const Shader& shader : kShaders) {
                // A classic model's list is SD alone: the others are not its to use.
                if (classic && !edit::ShaderAllowed(block, profile, shader.type))
                    continue;
                const bool allowed = edit::ShaderAllowed(block, profile, shader.type);
                ImGui::BeginDisabled(!allowed);
                const bool picked = ImGui::Selectable(T(shader.key), shader.type == layer.shaderType);
                ImGui::EndDisabled();
                if (!allowed)
                    ImGui::SetItemTooltip("%s", T("mat.shader.one_hd_layer.tip"));
                else if (shader.tip)
                    ImGui::SetItemTooltip("%s", T(shader.tip));
                if (picked && allowed && shader.type != layer.shaderType) {
                    ImGui::EndCombo();
                    // Reshaped where the renderer reads it, the neutrals an HD
                    // layer needs interned, in one entry.
                    session.Commit(edit::SetLayerShader(session.Document(), session.ModelIndex(),
                                                        profile, material, index, shader.type));
                    return;
                }
            }
            ImGui::EndCombo();
        }
        if (classic)
            ImGui::SetItemTooltip("%s", T("mat.shader.classic_sd.tip"));
        else if (materialWide)
            ImGui::SetItemTooltip("%s", T("mat.shader.material_wide.tip"));
    }

    if (reforgedFields) {
        // ---- Emissive and fresnel (§7.4) ----
        {
            const bool changed = ImGui::DragFloat(T("mat.field.emissive_gain"), &layer.emissiveGain,
                                                  0.01f, 0.0f, FLT_MAX, "%.3f");
            layer.emissiveGain = std::max(0.0f, layer.emissiveGain);
            ContinuousWrite(session, material, changed, block);
            KeyedBadge(keyed.emissive != 0);
        }
        {
            const bool changed = ImGui::ColorEdit3(T("mat.field.fresnel_colour"), layer.fresnelColor.data.data());
            ContinuousWrite(session, material, changed, block);
            KeyedBadge(keyed.fresnelColour != 0);
        }
        {
            const bool changed =
                ImGui::SliderFloat(T("mat.field.fresnel_opacity"), &layer.fresnelOpacity, 0.0f, 1.0f, "%.3f");
            ContinuousWrite(session, material, changed, block);
            KeyedBadge(keyed.fresnelOpacity != 0);
        }
        {
            const bool changed =
                ImGui::SliderFloat(T("mat.field.fresnel_team"), &layer.fresnelTeamColor, 0.0f, 1.0f, "%.3f");
            ContinuousWrite(session, material, changed, block);
            KeyedBadge(keyed.fresnelTeam != 0);
        }
    }

    // ---- Texture animation (§7.5): made here, keyed in the Animations workspace ----
    u32 uvFeature = wem::kInvalidIndex;
    if (const wem::Material* resolved = wem::Resolve(model, slot, session.Profile()))
        for (const wem::MaterialFeature& feature : resolved->Common().features)
            if (feature.kind() == wem::FeatureKind::UvAnimation && feature.layer == index)
                uvFeature = feature.id;
    const char* uvState = keyed.uv != 0                       ? "mat.field.keyed_animation"
                          : uvFeature != wem::kInvalidIndex ? "mat.field.texture_animation.unkeyed"
                                                            : "mat.field.texture_animation.none";
    ImGui::LabelText(T("mat.field.texture_animation"), "%s", T(uvState));
    if (uvFeature == wem::kInvalidIndex) {
        if (ImGui::Button(T("curves.add_texture_animation")))
            session.Commit(edit::AddTextureAnimation(session.Document(), session.ModelIndex(), session.Profile(),
                                                     slot, index));
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", T("mat.field.texture_animation.add.tip"));
        return;
    }
    if (ImGui::ArrowButton("##uvcurves", ImGuiDir_Right)) {
        std::vector<edit::TrackRow> rows;
        for (const edit::TrackRow& row :
             edit::MaterialTracks(session.Document(), session.ModelIndex(), session.Profile(), slot))
            if (row.target.kind == wem::TrackTarget::Kind::MaterialFeature && row.target.sub == uvFeature)
                rows.push_back(row);
        ctx_.app.Edit().SetWorkspace(Workspace::Animations);
        curveEditor_.OpenTool(rows);
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("mat.field.texture_animation.curves"));
    // And the tool that keys it with a gizmo (EDIT_MODE_TVANIM_DESIGN.md §2.1).
    ImGui::SameLine();
    if (ImGui::Button(T("tvanim.open"))) {
        ctx_.app.Edit().SetWorkspace(Workspace::Animations);
        ctx_.OpenTvAnim(slot, index);
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("tvanim.open.tip"));
}

// ---- A layer's texture set (§7.6) ------------------------------------------------------

bool MaterialPanel::SetTextureCombo(const char* id, const wem::Document& document, u32& texture, f32 width,
                                    std::span<const u32> taken, usize shared) {
    bool picked = false;
    const u32 shown = texture;
    const f32 room = width - ImGui::GetFrameHeight() - ImGui::GetStyle().FramePadding.x * 2.0f;
    ImGui::SetNextItemWidth(width);
    if (ImGui::BeginCombo(id, RowTextureName(document, texture, room, shared).c_str())) {
        for (u32 t = 0; t < document.textures.size(); ++t) {
            // One the set holds already is not picked a second time.
            const bool held = t != texture && std::find(taken.begin(), taken.end(), t) != taken.end();
            ImGui::BeginDisabled(held);
            if (ImGui::Selectable(TextureLabel(document, t).c_str(), t == texture) && t != texture) {
                texture = t;
                picked = true;
            }
            ImGui::EndDisabled();
            if (!document.textures[t].path.empty() && ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", document.textures[t].path.c_str());
        }
        ImGui::EndCombo();
    }
    // The row shows a short name: the whole of it is here.
    if (shown < document.textures.size() && ImGui::IsItemHovered())
        ImGui::SetTooltip("%s\n%s", TextureLabel(document, shown).c_str(), document.textures[shown].path.c_str());
    return picked;
}

bool MaterialPanel::CommittedInt(const char* id, int& value, int lowest, int highest, f32 width) {
    ImGui::SetNextItemWidth(width);
    int typed = value;
    const bool edited = ImGui::InputInt(id, &typed, 0, 0);
    const ImGuiID item = ImGui::GetItemID();
    if (edited) {
        intField_ = item;
        intValue_ = typed;
    }
    if (!ImGui::IsItemDeactivatedAfterEdit() || intField_ != item)
        return false;
    intField_ = 0;
    const int committed = std::clamp(intValue_, lowest, highest);
    if (committed == value)
        return false;
    value = committed;
    return true;
}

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

void MaterialPanel::OpenTextureTrack(edit::EditSession& session, u32 slot, const edit::TextureSetView& view) {
    const wem::TrackTarget target = edit::TextureTrack(session.Profile(), slot, formLayer_, formMap_);
    std::vector<edit::TrackRow> rows;
    for (const edit::TrackRow& row :
         edit::MaterialTracks(session.Document(), session.ModelIndex(), session.Profile(), slot))
        if (edit::SameTarget(row.target, target))
            rows.push_back(row);
    ctx_.app.Edit().SetWorkspace(Workspace::Animations);
    // A loop's keys are on its own clock: the timeline shows that loop.
    if (view.kind == edit::TextureSetKind::Loop)
        ctx_.app.Edit().SetTimelineClip(view.loop);
    curveEditor_.OpenTool(rows);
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
    if (track_ui::IconButton("##setcurves", ui::Icon::Curve))
        OpenTextureTrack(session, slot, view);
    ImGui::SetItemTooltip("%s", T("mat.field.texture_animation.curves"));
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
    if (track_ui::IconButton("##setcurves", ui::Icon::Curve))
        OpenTextureTrack(session, slot, view);
    ImGui::SetItemTooltip("%s", T("mat.field.texture_animation.curves"));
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

// ---- The texture form (§8.1) ---------------------------------------------------------

void MaterialPanel::BuildTextureForm(edit::EditSession& session, u32 texture) {
    const wem::Document& document = session.Document();
    if (texture >= document.textures.size())
        return;
    const wem::TextureRef current = document.textures[texture];
    if (formTexture_ != texture || (!ImGui::IsAnyItemActive() && pathBuffer_ != current.path)) {
        formTexture_ = texture;
        pathBuffer_ = current.path;
    }

    ImGui::SeparatorText(T("mat.section.texture"));
    // The renderer takes the replaceable branch before it reads the path, and
    // the radio is that order made visible.
    const bool replaceable = current.replaceableId != 0;
    ImGui::TextUnformatted(T("tex.field.source"));
    ImGui::SameLine();
    if (ImGui::RadioButton(T("tex.field.file"), !replaceable) && replaceable) {
        wem::TextureRef value = current;
        value.replaceableId = 0;
        CommitTexture(session, texture, value);
        return;
    }
    ImGui::SameLine();
    if (ImGui::RadioButton(T("tex.field.replaceable"), replaceable) && !replaceable) {
        // The path is cleared, and the undo puts it back.
        wem::TextureRef value = current;
        value.replaceableId = 1;
        value.path.clear();
        CommitTexture(session, texture, value);
        return;
    }

    if (!replaceable) {
        if (std::exchange(focusPath_, false))
            ImGui::SetKeyboardFocusHere();
        ImGui::InputText(T("tex.field.path"), &pathBuffer_);
        if (ImGui::IsItemDeactivatedAfterEdit() && pathBuffer_ != current.path) {
            wem::TextureRef value = current;
            value.path = pathBuffer_;
            CommitTexture(session, texture, value);
            return;
        }
        if (ImGui::Button(T("tex.field.browse_storage"))) {
            pickPurpose_ = PickPurpose::Relink;
            pickTexture_ = texture;
            ctx_.app.Explorer().BeginPick(
                [this](const std::string& path) {
                    pickedPaths_ = {path};
                    pickArrived_ = true;
                },
                StorageExplorerHost::PickKind::Texture, session.Profile());
        }
        ImGui::SameLine();
        const char* diskRefusal = DiskPickRefusalKey();
        ImGui::BeginDisabled(diskRefusal != nullptr);
        if (ImGui::Button(T("tex.field.browse_disk"))) {
            pickPurpose_ = PickPurpose::Relink;
            pickTexture_ = texture;
            NewTextureFromDisk();
        }
        ImGui::EndDisabled();
        if (diskRefusal)
            ImGui::SetItemTooltip("%s", T(diskRefusal));
    } else {
        const char* known = nullptr;
        for (const ReplaceableTexture& entry : KnownReplaceables())
            if (entry.id == current.replaceableId)
                known = T(entry.key);
        if (ImGui::BeginCombo(T("tex.field.replaceable"), known ? known : T("tex.replaceable.other"))) {
            for (const ReplaceableTexture& entry : KnownReplaceables()) {
                if (ImGui::Selectable(T(entry.key), entry.id == current.replaceableId) &&
                    entry.id != current.replaceableId) {
                    wem::TextureRef value = current;
                    value.replaceableId = entry.id;
                    ImGui::EndCombo();
                    CommitTexture(session, texture, value);
                    return;
                }
            }
            ImGui::EndCombo();
        }
        // Other...: an integer, for an id Warcraft III backs with nothing named.
        u32 id = current.replaceableId;
        if (ImGui::InputScalar(T("tex.field.replaceable_id"), ImGuiDataType_U32, &id) && id != 0 &&
            id != current.replaceableId) {
            wem::TextureRef value = current;
            value.replaceableId = id;
            CommitTexture(session, texture, value);
            return;
        }
    }

    // Unticked is clamp, and the tooltip says it in those words (§8.1).
    bool wrapU = (current.flags & 0x1u) != 0;
    bool wrapV = (current.flags & 0x2u) != 0;
    const bool u = ImGui::Checkbox(T("tex.field.wrap_u"), &wrapU);
    ImGui::SetItemTooltip("%s", T("tex.field.wrap.tip"));
    ImGui::SameLine();
    const bool v = ImGui::Checkbox(T("tex.field.wrap_v"), &wrapV);
    ImGui::SetItemTooltip("%s", T("tex.field.wrap.tip"));
    if (u || v) {
        wem::TextureRef value = current;
        value.flags = (current.flags & ~0x3u) | (wrapU ? 0x1u : 0u) | (wrapV ? 0x2u : 0u);
        CommitTexture(session, texture, value);
    }
}

// ---- The image (§8.2) ------------------------------------------------------------------

void MaterialPanel::EnsureCaches() {
    const Document* doc = ctx_.app.Documents().Active();
    const void* provider = doc ? doc->provider.get() : nullptr;
    if (paneCache_ && cacheProvider_ == provider)
        return;
    paneCache_.reset();
    rowCache_.reset();
    cacheProvider_ = provider;
    if (!doc || !doc->provider)
        return;
    // The document scene's provider, so a texture missing from the model is
    // missing here too (§8.2).
    paneCache_ = std::make_unique<tools::TextureThumbnailCache>(ctx_.app.Service(), doc->provider,
                                                                /*cap*/ 8, kPaneEdge);
    rowCache_ = std::make_unique<tools::TextureThumbnailCache>(ctx_.app.Service(), doc->provider,
                                                               /*cap*/ 128, kRowEdge);
}

void MaterialPanel::DrawTextureThumbnail(const wem::Document& document, u32 texture, f32 x, f32 y,
                                         f32 size) {
    ui::DrawThumbnail(ImGui::GetWindowDrawList(), rowCache_.get(), frame_, document, texture,
                      ctx_.app.Playback().FocusActor(), ImVec2(x, y), ImVec2(x + size, y + size));
}

void MaterialPanel::BuildTexturePane(edit::EditSession& session, u32 texture) {
    const wem::Document& document = session.Document();
    if (texture >= document.textures.size())
        return;
    const wem::TextureRef& ref = document.textures[texture];

    // The channel buttons: an ORM or a team-colour mask is illegible in RGB.
    constexpr const char* kChannelKeys[] = {"tex.preview.channel.rgb", "tex.preview.channel.r",
                                            "tex.preview.channel.g", "tex.preview.channel.b",
                                            "tex.preview.channel.a"};
    for (u8 c = 0; c < std::size(kChannelKeys); ++c) {
        if (c)
            ImGui::SameLine();
        const bool lit = channel_ == c;
        if (lit)
            ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        if (ImGui::SmallButton(T(kChannelKeys[c])))
            channel_ = c;
        if (lit)
            ImGui::PopStyleColor();
    }

    const ImVec2 a = ImGui::GetCursorScreenPos();
    const f32 width = ImGui::GetContentRegionAvail().x;
    const ImVec2 b(a.x + width, a.y + kPaneHeight);
    ImGui::Dummy(ImVec2(width, kPaneHeight));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    DrawCheckers(dl, a, b, 10.0f);

    if (IsTeamReplaceable(ref.replaceableId)) {
        // What the model wears: the focus actor's team colour.
        dl->AddRectFilled(ImVec2(a.x + width * 0.25f, a.y + kPaneHeight * 0.2f),
                          ImVec2(a.x + width * 0.75f, a.y + kPaneHeight * 0.8f),
                          ui::TeamSwatch(ctx_.app.Playback().FocusActor()), 4.0f);
        return;
    }
    const std::string key = ImageKey(ref);
    if (key.empty()) {
        ImGui::TextDisabled("%s", T("tex.replaceable.no_file"));
        return;
    }
    if (!paneCache_)
        return;
    const tools::TextureThumbnail& image =
        paneCache_->Acquire(key, frame_, static_cast<tools::TextureChannel>(channel_));
    if (image.ok) {
        DrawFitted(dl, image.texture, image.width, image.height, a, b);
        char info[160];
        std::snprintf(info, sizeof(info), T("tex.preview.info"), image.width, image.height,
                      image.format.c_str(), image.mips);
        ImGui::TextDisabled("%s, %s", info, T(image.hasAlpha ? "tex.preview.alpha" : "tex.preview.no_alpha"));
    } else if (!image.error.empty()) {
        // Missing here is missing on the model: it draws the placeholder.
        ImGui::TextColored(ui::ChromeInk(ImVec4(0.9f, 0.55f, 0.35f, 1.0f)), "%s", T("tex.preview.missing"));
    }
}

bool MaterialPanel::RenderOffscreen(f32 dt) {
    // Decoded after the frame asked for them, as the explorer's images are.
    if (paneCache_)
        paneCache_->EndFrame();
    if (rowCache_)
        rowCache_->EndFrame();
    if (!pool_)
        return false;
    // A document's cells go when its tab closes or it leaves Edit Mode.
    // Closing a tab never passes through SetWorkspace (C6), so the pool asks
    // the documents rather than waiting to be told.
    std::vector<renderer::SceneId> live;
    const DocumentManager& documents = ctx_.app.Documents();
    for (i32 i = 0; i < documents.Count(); ++i)
        if (const Document* doc = documents.At(i); doc && doc->state.edit)
            live.push_back(doc->scene);
    pool_->KeepOnly(live);
    // It renders only while the workspace is up: every cell it renders was
    // asked for by this frame's panel (§2.2).
    return pool_->Render(dt);
}

void MaterialPanel::Shutdown() {
    paneCache_.reset();
    rowCache_.reset();
    cacheProvider_ = nullptr;
    // Before the device goes, and through DestroyScene (the pool's own Clear).
    pool_.reset();
}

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
    const Document* doc = ctx_.app.Documents().Active();
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    if (!pool_ || !doc || slot >= model.materialSlots.size())
        return;
    // The other set's material, read-only, is the one place it can be seen at
    // all (§9.5); it is only offered when that set binds the slot.
    const wem::ProfileId other = OtherProfile(model, session.Profile());
    const bool otherBinds = edit::SlotBound(model, slot, other);
    if (!otherBinds)
        previewOther_ = false;
    const wem::ProfileId shown =
        previewOther_ ? other : PreviewProfile(model, slot, session.Profile());

    const f32 width = ImGui::GetContentRegionAvail().x;
    const f32 height = std::min(width, 190.0f);
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const ImVec2 b(a.x + width, a.y + height);
    ImGui::InvisibleButton("##preview", ImVec2(width, height),
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    // The main view's own mapping (EDIT_MODE §7.1): right-drag orbits, the
    // wheel zooms; a double-click resets. Nothing in a preview is selectable.
    const ImGuiIO& io = ImGui::GetIO();
    if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Right, 0.0f))
        pool_->Orbit(io.MouseDelta.x, io.MouseDelta.y);
    if (ImGui::IsItemHovered() && io.MouseWheel != 0.0f)
        pool_->Zoom(io.MouseWheel);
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
    const f32 side = std::min(width, height);
    const ImVec2 at(a.x + (width - side) * 0.5f, a.y);
    const gfx::TextureHandle texture = pool_->Large(request, static_cast<int>(side));
    if (texture != gfx::TextureHandle::Invalid)
        dl->AddImage(static_cast<ImTextureID>(static_cast<std::uint64_t>(texture)), at,
                     ImVec2(at.x + side, at.y + side));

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
    ImGui::SetCursorScreenPos(ImVec2(a.x, b.y + ImGui::GetStyle().ItemSpacing.y));
    ImGui::Dummy(ImVec2(0.0f, 0.0f));
}

// ---- Picking a file (§5.5, §5.6) -------------------------------------------------------

const char* MaterialPanel::DiskPickRefusalKey() const {
    const std::filesystem::path& model = ctx_.app.Documents().ActiveState().modelPath;
    // A model read out of storage names an archive path, not a file on disk.
    if (model.empty() || !model.is_absolute() || !std::filesystem::is_directory(model.parent_path()))
        return "tex.pick.no_folder";
    return nullptr;
}

void MaterialPanel::NewTextureFromStorage() {
    pickPurpose_ = PickPurpose::NewTexture;
    pickTexture_ = edit::wem::kInvalidIndex;
    notice_ = hotkeys::Expand(T("tex.pick.storage"));
    const edit::EditSession* session = Session();
    if (!session)
        return;
    // Several at once: a sequence is a run of files (§5.5).
    ctx_.app.Explorer().BeginPickMany(
        [this](const std::vector<std::string>& paths) {
            pickedPaths_ = paths;
            pickArrived_ = true;
        },
        StorageExplorerHost::PickKind::Texture, session->Profile());
}

void MaterialPanel::NewTextureFromDisk() {
    if (DiskPickRefusalKey())
        return;
    if (pickPurpose_ != PickPurpose::Relink && pickPurpose_ != PickPurpose::LoopFirst)
        pickPurpose_ = PickPurpose::NewTexture;
    const std::filesystem::path folder = ctx_.app.Documents().ActiveState().modelPath.parent_path();
    // A new texture and a loop's frames take a whole run of files; a relink
    // names one.
    std::vector<std::filesystem::path> picked;
    if (pickPurpose_ != PickPurpose::Relink)
        picked = PickTextureFiles(folder);
    else if (const std::optional<std::filesystem::path> one = PickTextureFile(folder))
        picked.push_back(*one);
    if (picked.empty()) {
        pickPurpose_ = PickPurpose::None;
        return;
    }
    // Relative to the model's folder, which is what the adapter's resolver
    // finds and a map archive's layout mirrors. A drive path is refused: a
    // model stores a game path, and copying files beside a model is Save As's
    // job, not a texture field's (§5.6).
    pickedPaths_.clear();
    for (const std::filesystem::path& file : picked) {
        const std::optional<std::string> relative = RelativeToModelFolder(file, folder);
        if (!relative) {
            notice_ = T("tex.pick.outside_folder");
            pickPurpose_ = PickPurpose::None;
            pickedPaths_.clear();
            return;
        }
        pickedPaths_.push_back(*relative);
    }
    pickArrived_ = true;
}

void MaterialPanel::CancelPick() {
    if (pickPurpose_ != PickPurpose::None && ctx_.app.Explorer().Picking())
        ctx_.app.Explorer().CancelPick();
    pickPurpose_ = PickPurpose::None;
    pickArrived_ = false;
}

void MaterialPanel::ApplyPick(edit::EditSession& session) {
    if (!pickArrived_)
        return;
    pickArrived_ = false;
    const PickPurpose purpose = std::exchange(pickPurpose_, PickPurpose::None);
    std::vector<std::string> paths = std::exchange(pickedPaths_, {});
    notice_.clear();
    if (paths.empty())
        return;
    if (purpose == PickPurpose::NewTexture) {
        AddTexturesFrom(std::move(paths));
    } else if (purpose == PickPurpose::Relink && pickTexture_ < session.Document().textures.size()) {
        wem::TextureRef value = session.Document().textures[pickTexture_];
        value.path = paths.front();
        value.replaceableId = 0;
        CommitTexture(session, pickTexture_, value);
    } else if (purpose == PickPurpose::LoopFirst && paths.size() == 1) {
        // Add numbered frames counts up from it; nothing is written yet.
        numberedFirst_ = paths.front();
    } else if (purpose == PickPurpose::LoopFirst) {
        // Several files are the frames themselves, as a numbered run reads,
        // on the map whose Browse was pressed.
        std::sort(paths.begin(), paths.end(), edit::NumberedPathLess);
        paths.erase(std::unique(paths.begin(), paths.end()), paths.end());
        const wem::Document& document = session.Document();
        const edit::TextureSetView view = edit::TextureSetOf(document, session.ModelIndex(), session.Profile(),
                                                             pickMap_.slot, pickMap_.layer, pickMap_.map);
        const u32 last = view.frames.empty() ? wem::kInvalidIndex : view.frames.back().texture;
        const u32 flags = last < document.textures.size() ? document.textures[last].flags : 0x3u;
        std::string why;
        edit::TextureSetEdit edit =
            edit::AppendLoopFrames(session.Document(), session.ModelIndex(), session.Profile(), pickMap_.slot,
                                   pickMap_.layer, pickMap_.map, paths, flags, static_cast<u32>(numberedMs_), &why);
        if (!why.empty())
            notice_ = why;
        // The next run starts after this one.
        if (edit::CommitTextureSet(session, std::move(edit), T("texset.undo.loop")))
            numberedSlot_ = wem::kInvalidIndex;
    }
}

} // namespace whiteout::flakes
