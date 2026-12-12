// The Materials workspace's layer form (material_panel.h).

#include "ui/workspaces/materials/material_form_widgets.h"
#include "ui/workspaces/materials/material_forms_shared.h"
#include "ui/workspaces/materials/material_panel.h"

#include "app/viewer_app.h"
#include "edit/anim_channels.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/material_edits.h"
#include "edit/texture_sets.h"
#include "ui/form_kit.h"
#include "ui/texture_view.h"
#include "ui/track_controls.h"
#include "ui/ui_context.h"

#include <imgui.h>

#include <algorithm>
#include <cfloat>
#include <cstdio>
#include <span>
#include <string>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;
namespace native = ::whiteout::models::wem::native;

using form_kit::T;
using material_ui::Bit;
using material_ui::kFilterKeys;
using material_ui::kSlotKeys;
using material_ui::kSetKinds;
using material_ui::TextureStem;
using material_ui::BitCheckbox;
using material_ui::HexWord;
using ui::TextureLabel;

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

constexpr u32 kEnvironmentSlot = 5;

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

} // namespace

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
        MaterialCurves(session, slot, index, wem::Channel::TextureIndex, keyed.flipbook != 0);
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
        MaterialCurves(session, slot, index, wem::Channel::Alpha, keyed.alpha != 0);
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
            MaterialCurves(session, slot, index, wem::Channel::Emissive, keyed.emissive != 0);
        }
        {
            const bool changed = ImGui::ColorEdit3(T("mat.field.fresnel_colour"), layer.fresnelColor.data.data());
            ContinuousWrite(session, material, changed, block);
            FresnelCurves(session, slot, index, wem::Channel::Color, keyed.fresnelColour != 0);
        }
        {
            const bool changed =
                ImGui::SliderFloat(T("mat.field.fresnel_opacity"), &layer.fresnelOpacity, 0.0f, 1.0f, "%.3f");
            ContinuousWrite(session, material, changed, block);
            FresnelCurves(session, slot, index, wem::Channel::Alpha, keyed.fresnelOpacity != 0);
        }
        {
            const bool changed =
                ImGui::SliderFloat(T("mat.field.fresnel_team"), &layer.fresnelTeamColor, 0.0f, 1.0f, "%.3f");
            ContinuousWrite(session, material, changed, block);
            FresnelCurves(session, slot, index, wem::Channel::Weight, keyed.fresnelTeam != 0);
        }
    }

    // ---- Texture animation (§7.5): made here, keyed in a curve window or the TVAnim Editor ----
    u32 uvFeature = wem::kInvalidIndex;
    if (const wem::Material* resolved = wem::Resolve(model, slot, session.Profile()))
        for (const wem::MaterialFeature& feature : resolved->Common().features)
            if (feature.kind() == wem::FeatureKind::UvAnimation && feature.layer == index)
                uvFeature = feature.id;
    const char* uvState = keyed.uv != 0                       ? "mat.field.keyed"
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
    // Its move, turn and scale, in one window.
    const FormTracks& tracks = FormTracksOf(session, slot);
    std::vector<edit::TrackRow> rows;
    bool uvKeyed = false;
    for (usize i = 0; i < tracks.rows.size(); ++i)
        if (tracks.rows[i].target.kind == wem::TrackTarget::Kind::MaterialFeature &&
            tracks.rows[i].target.sub == uvFeature) {
            rows.push_back(tracks.rows[i]);
            uvKeyed = uvKeyed || tracks.keyed[i];
        }
    if (CurveButton("##uvcurves", uvKeyed))
        ShowTracks(rows);
    // And the tool that keys it with a gizmo (EDIT_MODE_TVANIM_DESIGN.md §2.1).
    ImGui::SameLine();
    if (ImGui::Button(T("tvanim.open"))) {
        ctx_.app.Edit().SetWorkspace(Workspace::Animations);
        ctx_.OpenTvAnim(slot, index);
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("tvanim.open.tip"));
}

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

} // namespace whiteout::flakes
