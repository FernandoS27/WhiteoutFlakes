// The Materials workspace's forms (EDIT_MODE_MATERIALS_DESIGN.md §7, §8): the
// material header, the layer stack, the classic and Reforged layer, the
// read-only animation list, and the texture form with its image.
//
// Every field is listed in the design with what reads it, and that is what the
// form offers: a value nothing reads is not a field here. Every write goes
// through `edit/material_edits.h` — the native block, re-derived through
// `MdxConverter::setMaterialBlock` — and a held widget journals once, when it
// lets go (§6.2).

#include "ui/material_panel.h"
#include "ui/hotkeys.h"

#include "app/storage_explorer_host.h"
#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/edit_document.h"
#include "edit/anim_channels.h"
#include "edit/edit_session.h"
#include "edit/material_edits.h"
#include "export/texture_io.h"
#include "localization.h"
#include "renderer/model/model_instance.h"
#include "renderer/model/model_source_utils.h"
#include "texture_thumbnail_cache.h"
#include "ui/curve_editor.h"
#include "ui/file_dialogs.h"
#include "ui/material_preview_pool.h"
#include "ui/ui_context.h"
#include "ui/ui_metrics.h"
#include "whiteout/flakes/util/path_utf8.h"
#include "whiteout/flakes/util/replaceable_paths.h"

#include <whiteout/models/wem/converters.h>

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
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

struct Bit {
    u32 mask;
    const char* key;
    const char* tip = nullptr;
};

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

bool BitCheckbox(const Bit& bit, u32& word) {
    bool on = (word & bit.mask) != 0;
    if (!ImGui::Checkbox(T(bit.key), &on))
        return false;
    word = on ? (word | bit.mask) : (word & ~bit.mask);
    return true;
}

bool HexWord(const char* label, u32& word) {
    return ImGui::InputScalar(label, ImGuiDataType_U32, &word, nullptr, nullptr, "%08X",
                              ImGuiInputTextFlags_CharsHexadecimal);
}

/// "keyed": a static value under a channel still plays outside the keys, so the
/// field stays editable and says why the model may not follow it (§7.5).
void KeyedBadge(bool keyed) {
    if (!keyed)
        return;
    ImGui::SameLine();
    ImGui::TextDisabled("%s", T("mat.field.keyed"));
    ImGui::SetItemTooltip("%s", T("mat.field.keyed.tip"));
}

std::string TextureName(const wem::Document& document, u32 texture) {
    if (texture >= document.textures.size())
        return "-";
    const wem::TextureRef& ref = document.textures[texture];
    char buffer[200];
    if (ref.replaceableId != 0) {
        const char* known = nullptr;
        for (const ReplaceableTexture& entry : KnownReplaceables())
            if (entry.id == ref.replaceableId)
                known = T(entry.key);
        if (known)
            std::snprintf(buffer, sizeof(buffer), "[%u] %s", texture, known);
        else
            std::snprintf(buffer, sizeof(buffer), "[%u] %s %u", texture, T("tex.field.replaceable"),
                          ref.replaceableId);
        return buffer;
    }
    const auto cut = ref.path.find_last_of("/\\");
    std::snprintf(buffer, sizeof(buffer), "[%u] %s", texture,
                  (cut == std::string::npos ? ref.path : ref.path.substr(cut + 1)).c_str());
    return buffer;
}

/// Where the image of @p texture comes from: its path as the loader keys it,
/// or the file a tileset replaceable resolves to. Empty for a replaceable no
/// file backs.
std::string ImageKey(const wem::TextureRef& texture) {
    if (texture.replaceableId != 0) {
        const char* path = ReplaceableCanonicalPath(static_cast<i32>(texture.replaceableId));
        return path ? renderer::model::NormalizeTextureKey(std::string_view(path)) : std::string();
    }
    return renderer::model::NormalizeTextureKey(std::string_view(texture.path));
}

/// Team colour and glow are the owning player's swatch: nothing to decode.
bool IsTeamReplaceable(u32 id) {
    return id == 1 || id == 2;
}

/// Checkers under a picture with alpha: a 2D image composites in ImGui, so here
/// ImGui's checker is the right tool (§8.2).
void DrawCheckers(ImDrawList* dl, ImVec2 a, ImVec2 b, f32 cell) {
    const ImU32 dark = IM_COL32(60, 60, 60, 255);
    const ImU32 light = IM_COL32(100, 100, 100, 255);
    dl->AddRectFilled(a, b, dark);
    for (f32 y = a.y; y < b.y; y += cell)
        for (f32 x = a.x; x < b.x; x += cell) {
            const int ix = static_cast<int>((x - a.x) / cell);
            const int iy = static_cast<int>((y - a.y) / cell);
            if ((ix + iy) % 2 == 0)
                dl->AddRectFilled(ImVec2(x, y), ImVec2(std::min(x + cell, b.x), std::min(y + cell, b.y)),
                                  light);
        }
}

/// @p image fitted inside (@p a, @p b), aspect kept.
void DrawFitted(ImDrawList* dl, gfx::TextureHandle texture, int width, int height, ImVec2 a, ImVec2 b) {
    if (width <= 0 || height <= 0)
        return;
    const f32 boxW = b.x - a.x;
    const f32 boxH = b.y - a.y;
    const f32 scale = std::min(boxW / static_cast<f32>(width), boxH / static_cast<f32>(height));
    const f32 w = static_cast<f32>(width) * scale;
    const f32 h = static_cast<f32>(height) * scale;
    const ImVec2 at(a.x + (boxW - w) * 0.5f, a.y + (boxH - h) * 0.5f);
    dl->AddImage(static_cast<ImTextureID>(static_cast<std::uint64_t>(texture)), at,
                 ImVec2(at.x + w, at.y + h));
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

bool MaterialPanel::TexturePicker(const char* id, const wem::Document& document, u32& texture) {
    bool picked = false;
    if (ImGui::BeginCombo(id, TextureName(document, texture).c_str())) {
        for (u32 t = 0; t < document.textures.size(); ++t) {
            if (ImGui::Selectable(TextureName(document, t).c_str(), t == texture)) {
                picked = t != texture;
                texture = t;
            }
            if (!document.textures[t].path.empty() && ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", document.textures[t].path.c_str());
        }
        ImGui::EndCombo();
    }
    return picked;
}

// ---- The material form (§7) ------------------------------------------------------

void MaterialPanel::BuildMaterialForm(edit::EditSession& session, u32 slot) {
    wem::Document& document = session.Document();
    const wem::Model& model = document.models[session.ModelIndex()];
    const u32 material = BoundMaterial(model, session.Profile(), slot);
    const wem::ProfileMaterialSet* set = model.setFor(session.Profile());
    if (!set || material >= set->materials.size())
        return;
    const auto* found = std::get_if<native::MdxMaterial>(&set->materials[material].Native());
    if (!found)
        return;
    const native::MdxMaterial block = *found;
    if (formSlot_ != slot) {
        formSlot_ = slot;
        formLayer_ = 0;
        nameBuffer_ = model.materialSlots[slot];
    }
    formLayer_ = std::min<u32>(formLayer_, static_cast<u32>(block.layers.size()) - 1u);
    // An undo, a rename from the list: the scratch follows the document unless
    // the field is being typed into.
    if (!ImGui::IsAnyItemActive() && nameBuffer_ != model.materialSlots[slot])
        nameBuffer_ = model.materialSlots[slot];

    // ---- The header (§7.1) ----
    ImGui::SeparatorText(T("mat.section.material"));
    const edit::NameProblem problem = edit::CheckMaterialName(model, slot, nameBuffer_);
    ImGui::InputText(T("mat.name"), &nameBuffer_);
    ImGui::SetItemTooltip("%s", problem == edit::NameProblem::None
                                    ? T("mat.name.tip")
                                    : T(problem == edit::NameProblem::Empty ? "mat.name.empty"
                                                                            : "mat.name.taken"));
    // On the way out, as one edit; refused, the field keeps what was typed.
    if (ImGui::IsItemDeactivatedAfterEdit() && problem == edit::NameProblem::None)
        session.Commit(edit::RenameMaterial(document, session.ModelIndex(), slot, nameBuffer_));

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
            ImGui::SetTooltip("%s%s%s", TextureName(document, map).c_str(), i == 0 ? "\n" : "",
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
    (void)slot;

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
        // layer (§6.1 steps 3 and 4).
        DiscreteWrite(session, material, op.block, op.remap);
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
    if (!hd) {
        u32 texture = edit::ColourMapOfLayer(layer);
        if (TexturePicker(T("mat.field.colour_map"), document, texture)) {
            edit::SetColourMap(layer, texture);
            DiscreteWrite(session, material, block);
            return;
        }
        KeyedBadge(keyed.flipbook != 0);
    } else {
        const wem::MdxConverter converter;
        for (u32 s = 0; s < std::size(kSlotKeys) && s < layer.subTextures.size(); ++s) {
            ImGui::PushID(static_cast<int>(s));
            // The engine substitutes the map's own reflection for whatever is
            // bound, so the row is shown and not offered (§7.4).
            ImGui::BeginDisabled(s == kEnvironmentSlot);
            u32 texture = layer.subTextures[s].textureId;
            ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.55f);
            if (TexturePicker(T(kSlotKeys[s]), document, texture)) {
                layer.subTextures[s].textureId = texture;
                DiscreteWrite(session, material, block);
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
        (void)converter;
    }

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
        const bool classic = profile != wem::ProfileId::Wc3Reforged;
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
                    pickedPath_ = path;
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
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 a(x, y);
    const ImVec2 b(x + size, y + size);
    if (texture < document.textures.size() && rowCache_) {
        const wem::TextureRef& ref = document.textures[texture];
        if (IsTeamReplaceable(ref.replaceableId)) {
            const renderer::model::Actor* actor = ctx_.app.Playback().FocusActor();
            const u32 bgr = actor ? actor->teamColor : 0x000000FFu;
            dl->AddRectFilled(a, b, IM_COL32(bgr & 0xFF, (bgr >> 8) & 0xFF, (bgr >> 16) & 0xFF, 255), 3.0f);
            return;
        }
        const std::string key = ImageKey(ref);
        if (!key.empty()) {
            const tools::TextureThumbnail& image = rowCache_->Acquire(key, frame_);
            if (image.ok) {
                DrawCheckers(dl, a, b, 4.0f);
                DrawFitted(dl, image.texture, image.width, image.height, a, b);
                return;
            }
        }
    }
    dl->AddRect(a, b, ImGui::GetColorU32(ImGuiCol_Border), 3.0f);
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
        const renderer::model::Actor* actor = ctx_.app.Playback().FocusActor();
        const u32 bgr = actor ? actor->teamColor : 0x000000FFu;
        dl->AddRectFilled(ImVec2(a.x + width * 0.25f, a.y + kPaneHeight * 0.2f),
                          ImVec2(a.x + width * 0.75f, a.y + kPaneHeight * 0.8f),
                          IM_COL32(bgr & 0xFF, (bgr >> 8) & 0xFF, (bgr >> 16) & 0xFF, 255), 4.0f);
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
        ImGui::TextColored(ImVec4(0.9f, 0.55f, 0.35f, 1.0f), "%s", T("tex.preview.missing"));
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

wem::ProfileId OtherProfile(wem::ProfileId profile) {
    return profile == wem::ProfileId::Wc3Reforged ? wem::ProfileId::Wc3Classic
                                                  : wem::ProfileId::Wc3Reforged;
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
    const wem::ProfileId other = OtherProfile(session.Profile());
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
    std::snprintf(corner, sizeof(corner), "%s - %s",
                  shown == wem::ProfileId::Wc3Reforged ? "HD" : "SD",
                  shown == wem::ProfileId::Wc3Reforged ? "Reforged" : "Classic");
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
        std::snprintf(line, sizeof(line), T("preview.read_only"),
                      other == wem::ProfileId::Wc3Reforged ? "Reforged" : "Classic");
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
    ctx_.app.Explorer().BeginPick(
        [this](const std::string& path) {
            pickedPath_ = path;
            pickArrived_ = true;
        },
        StorageExplorerHost::PickKind::Texture, session->Profile());
}

void MaterialPanel::NewTextureFromDisk() {
    if (DiskPickRefusalKey())
        return;
    if (pickPurpose_ != PickPurpose::Relink)
        pickPurpose_ = PickPurpose::NewTexture;
    const std::filesystem::path folder = ctx_.app.Documents().ActiveState().modelPath.parent_path();
    const std::optional<std::filesystem::path> picked = PickTextureFile(folder);
    if (!picked) {
        pickPurpose_ = PickPurpose::None;
        return;
    }
    // Relative to the model's folder, which is what the adapter's resolver
    // finds and a map archive's layout mirrors. A drive path is refused: a
    // model stores a game path, and copying files beside a model is Save As's
    // job, not a texture field's (§5.6).
    const std::optional<std::string> relative = RelativeToModelFolder(*picked, folder);
    if (!relative) {
        notice_ = T("tex.pick.outside_folder");
        pickPurpose_ = PickPurpose::None;
        return;
    }
    pickedPath_ = *relative;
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
    notice_.clear();
    if (purpose == PickPurpose::NewTexture) {
        wem::TextureRef texture;
        texture.path = pickedPath_;
        // An empty word is clamp, not "no opinion" (§5.1).
        texture.flags = 0x3u;
        AddTextureFrom(texture);
    } else if (purpose == PickPurpose::Relink && pickTexture_ < session.Document().textures.size()) {
        wem::TextureRef value = session.Document().textures[pickTexture_];
        value.path = pickedPath_;
        value.replaceableId = 0;
        CommitTexture(session, pickTexture_, value);
    }
}

} // namespace whiteout::flakes
