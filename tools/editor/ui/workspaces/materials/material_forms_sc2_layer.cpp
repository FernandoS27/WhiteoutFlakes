// The Materials workspace's StarCraft II and Heroes layer forms
// (EDIT_MODE_SC2_PROFILE_PLAN.md S4.6): a material's layer slots as rows, and
// the picked one's source -- an SC2 Bitmap's texture or the game's noise, or
// an SC2 Color -- and fields, as the Art Tools' map rollups show them. Each
// writes the native block, as material_forms_sc2.cpp's forms do.

#include "edit/layer_clipboard.h"
#include "ui/button_grid.h"
#include "ui/hotkeys.h"
#include "ui/workspaces/materials/material_form_widgets.h"
#include "ui/workspaces/materials/material_forms_sc2_shared.h"
#include "ui/workspaces/materials/material_panel.h"

#include "edit/edit_session.h"
#include "edit/material_edits.h"
#include "edit/material_preview.h"
#include "export/sc2_layer_rest.h"
#include "localization.h"
#include "ui/form_kit.h"
#include "ui/texture_view.h"
#include "ui/widgets.h"

#include <imgui.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <span>
#include <string>
#include <variant>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;
namespace native = ::whiteout::models::wem::native;

namespace {

using material_ui::Bit;
using material_ui::BitCheckbox;
using material_ui::EnumCombo;
using material_ui::FromRgba;
using material_ui::HexWord;
using material_ui::Keyed;
using material_ui::kRadians;
using material_ui::ToRgba;

using form_kit::T;
using form_kit::Note;

constexpr const char* kUvKeys[] = {
    "mat.m3.uv.explicit0",      "mat.m3.uv.explicit1",       "mat.m3.uv.reflect_cubic",
    "mat.m3.uv.reflect_sphere", "mat.m3.uv.planar_local_z",  "mat.m3.uv.planar_world_z",
    "mat.m3.uv.particle",       "mat.m3.uv.cubic",           "mat.m3.uv.sphere",
    "mat.m3.uv.explicit2",      "mat.m3.uv.explicit3",       "mat.m3.uv.planar_local_x",
    "mat.m3.uv.planar_local_y", "mat.m3.uv.planar_world_x",  "mat.m3.uv.planar_world_y",
    "mat.m3.uv.screen",         "mat.m3.uv.triplanar_local", "mat.m3.uv.triplanar_world",
    "mat.m3.uv.triplanar_world_local_z"};
constexpr const char* kUvTips[] = {
    "mat.m3.uv.explicit0.tip",      "mat.m3.uv.explicit1.tip",       "mat.m3.uv.reflect_cubic.tip",
    "mat.m3.uv.reflect_sphere.tip", "mat.m3.uv.planar_local_z.tip",  "mat.m3.uv.planar_world_z.tip",
    "mat.m3.uv.particle.tip",       "mat.m3.uv.cubic.tip",           "mat.m3.uv.sphere.tip",
    "mat.m3.uv.explicit2.tip",      "mat.m3.uv.explicit3.tip",       "mat.m3.uv.planar_local_x.tip",
    "mat.m3.uv.planar_local_y.tip", "mat.m3.uv.planar_world_x.tip",  "mat.m3.uv.planar_world_y.tip",
    "mat.m3.uv.screen.tip",         "mat.m3.uv.triplanar_local.tip", "mat.m3.uv.triplanar_world.tip",
    "mat.m3.uv.triplanar_world_local_z.tip"};
constexpr const char* kChannelKeys[] = {"mat.m3.channels.rgb", "mat.m3.channels.rgba", "mat.m3.channels.alpha",
                                        "mat.m3.channels.red", "mat.m3.channels.green", "mat.m3.channels.blue"};
constexpr const char* kChannelTips[] = {"mat.m3.channels.rgb.tip",   "mat.m3.channels.rgba.tip",
                                        "mat.m3.channels.alpha.tip", "mat.m3.channels.red.tip",
                                        "mat.m3.channels.green.tip", "mat.m3.channels.blue.tip"};

// 0x40 and 0x80 are the multiply's and the add's: Star2Exporter sets them when
// that track is keyed (FixupTextureLayerTracks), whatever the enum calls them.
// The fresnel bits are the Fresnel rollup's.
constexpr Bit kLayerBits[] = {
    {0x4, "mat.m3.layer.bit.wrap_u", "mat.m3.layer.bit.wrap.tip"},
    {0x8, "mat.m3.layer.bit.wrap_v", "mat.m3.layer.bit.wrap.tip"},
    {0x10, "mat.m3.layer.bit.invert", "mat.m3.layer.bit.invert.tip"},
    {0x20, "mat.m3.layer.bit.clamp", "mat.m3.layer.bit.clamp.tip"},
    {0x40, "mat.m3.layer.bit.multiply", "mat.m3.layer.bit.keyed.tip"},
    {0x80, "mat.m3.layer.bit.add", "mat.m3.layer.bit.keyed.tip"},
    {0x100, "mat.m3.layer.bit.particle_flipbook", "mat.m3.layer.bit.particle_flipbook.tip"},
    {0x200, "mat.m3.layer.bit.video", "mat.m3.layer.bit.video.tip"},
    {0x400, "mat.m3.layer.bit.solid", "mat.m3.layer.bit.solid.tip"},
};
constexpr const char* kFresnelModeKeys[] = {"mat.m3.fresnel.mode.none", "mat.m3.fresnel.mode.standard",
                                            "mat.m3.fresnel.mode.inverted", "mat.m3.fresnel.mode.constant_standard",
                                            "mat.m3.fresnel.mode.constant_inverted"};
constexpr const char* kFresnelModeTips[] = {
    "mat.m3.fresnel.mode.none.tip", "mat.m3.fresnel.mode.standard.tip", "mat.m3.fresnel.mode.inverted.tip",
    "mat.m3.fresnel.mode.constant_standard.tip", "mat.m3.fresnel.mode.constant_inverted.tip"};
constexpr const char* kVideoLoopKeys[] = {"mat.m3.video.loop.loop", "mat.m3.video.loop.hold"};

constexpr f32 kLayerThumb = 20.0f;
constexpr u16 kNoFrame = 0xFFFFu;

/// The document texture a layer's path names, or `kInvalidIndex`.
u32 TextureNamed(const wem::Document& document, const std::string& path) {
    const auto key = [](const std::string& p) {
        std::string out = p.substr(0, p.find('\0'));
        for (char& c : out)
            c = c == '\\' ? '/' : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return out;
    };
    const std::string wanted = key(path);
    for (u32 t = 0; t < document.textures.size(); ++t)
        if (key(document.textures[t].path) == wanted)
            return t;
    return wem::kInvalidIndex;
}

} // namespace

void MaterialPanel::BuildM3LayerList(edit::EditSession& session, u32 material, const native::M3Material& block) {
    const wem::Document& document = session.Document();
    const std::span<const edit::M3SlotInfo> slots = edit::M3SlotsOf(block);
    if (slots.empty())
        return;
    native::M3Material edited = block;
    m3Slot_ = std::min<u32>(m3Slot_, static_cast<u32>(slots.size()) - 1u);
    for (u32 i = 0; i < slots.size(); ++i) {
        const std::optional<native::M3TextureLayer>& layer = *edit::M3LayerAt(block, i);
        char row[32];
        std::snprintf(row, sizeof(row), "##m3slot%u", i);
        if (ui::PickRow(row, m3Slot_ == i, ImGuiSelectableFlags_AllowOverlap, ImVec2(0.0f, kLayerThumb))) {
            m3Slot_ = i;
            layersActive_ = true;
        }
        ImGui::SetItemTooltip("%s", T(slots[i].tip));
        const ImVec2 at = ImGui::GetItemRectMin();
        char menu[32];
        std::snprintf(menu, sizeof(menu), "##m3slotmenu%u", i);
        if (ImGui::BeginPopupContextItem(menu)) {
            if (ImGui::IsWindowAppearing()) {
                m3Slot_ = i;
                layersActive_ = true;
            }
            LayerClipMenu();
            if (ImGui::MenuItem(T("mat.m3.slot.clear"), hotkeys::Label(hotkeys::Hotkey::Delete).c_str(), false,
                                layer.has_value()))
                layerDeleteRequested_ = true;
            ImGui::EndPopup();
        }
        ImGui::SameLine(0.0f, 0.0f);
        ImGui::SetCursorScreenPos(at);
        if (layer) {
            const bool colour = edit::IsM3ColourLayer(*layer);
            const bool noise = edit::IsM3NoiseLayer(*layer);
            if (colour) {
                f32 rgba[4];
                ToRgba(layer->color.initValue, rgba);
                const ImVec2 to(at.x + kLayerThumb, at.y + kLayerThumb);
                ImDrawList* draw = ImGui::GetWindowDrawList();
                draw->AddRectFilled(at, to, ImGui::ColorConvertFloat4ToU32(ImVec4(rgba[0], rgba[1], rgba[2], 1.0f)));
                draw->AddRect(at, to, ImGui::GetColorU32(ImGuiCol_Border));
            } else if (!noise) {
                DrawTextureThumbnail(document, TextureNamed(document, layer->texturePath), at.x, at.y, kLayerThumb);
            }
            ImGui::Dummy(ImVec2(kLayerThumb, kLayerThumb));
            ImGui::SameLine();
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(T(slots[i].key));
            ImGui::SameLine();
            if (noise && !edit::M3SlotTakesNoise(block, i))
                ImGui::TextColored(ui::CautionInk(), "%s", T("mat.m3.layer.source.noise"));
            else if (colour || noise)
                ui::RowQuiet(m3Slot_ == i, T(colour ? "mat.m3.layer.source.colour" : "mat.m3.layer.source.noise"));
            else
                ui::RowQuiet(m3Slot_ == i,
                             ui::FitName(layer->texturePath.substr(0, layer->texturePath.find('\0')),
                                         std::max(ImGui::GetContentRegionAvail().x, 1.0f))
                                 .c_str());
        } else {
            ImGui::Dummy(ImVec2(kLayerThumb, kLayerThumb));
            ImGui::SameLine();
            ImGui::AlignTextToFramePadding();
            ui::RowQuiet(m3Slot_ == i, (std::string(T(slots[i].key)) + "  " + T("mat.m3.slot.empty")).c_str());
        }
    }

    LayerClipButtons(edit::M3LayerAt(block, m3Slot_)->has_value());
    if (layerCopyRequested_) {
        if (edit::LayerClipboard copied = edit::CopyM3LayerToClipboard(block, m3Slot_); !copied.empty()) {
            edit::SharedLayerClipboard() = std::move(copied);
            char text[128];
            std::snprintf(text, sizeof(text), T("mat.layer.copied"), 1u);
            notice_ = text;
        }
    }
    if (layerPasteRequested_) {
        edit::LayerPasteOutcome pasted =
            edit::PasteM3Layer(session.Document(), session.ModelIndex(), session.Profile(), material, m3Slot_,
                               edit::SharedLayerClipboard());
        notice_.clear();
        SayPasteRefused(pasted);
        session.Commit(std::move(pasted.edit));
        return;
    }

    // The source: an SC2 Bitmap's texture or the game's noise, or an SC2 Color.
    // Picking one fills an empty slot as the export makes a fresh layer.
    std::optional<native::M3TextureLayer>& picked = *edit::M3LayerAt(edited, m3Slot_);
    const edit::M3SlotInfo& info = slots[m3Slot_];
    const bool colour = picked && edit::IsM3ColourLayer(*picked);
    const bool noise = picked && edit::IsM3NoiseLayer(*picked);
    const bool bitmap = picked && !colour && !noise;
    const bool standard = std::holds_alternative<native::M3Standard>(block.body);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(T("mat.m3.layer.source"));
    ImGui::SetItemTooltip("%s", T("mat.m3.layer.source.tip"));
    ImGui::SameLine();
    ImGui::PushID("m3source");
    ImGui::BeginDisabled(document.textures.empty());
    const bool toBitmap = ImGui::RadioButton(T("mat.m3.layer.source.texture"), bitmap) && !bitmap;
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("%s", T(document.textures.empty() ? "mat.new.no_texture"
                                  : picked                   ? "mat.m3.layer.source.texture.tip"
                                  : standard                 ? "mat.m3.slot.fill.tip"
                                                             : "mat.m3.slot.fill.kind.tip"));
    // A splat terrain bake reads its maps' paths alone. Only a Volume Noise
    // draws noise; another slot shows the choice only to leave a file's noise.
    ImGui::BeginDisabled(info.pathOnly);
    const bool takesNoise = edit::M3SlotTakesNoise(block, m3Slot_);
    bool toNoise = false;
    if (takesNoise || noise) {
        ImGui::SameLine();
        ImGui::BeginDisabled(!takesNoise);
        toNoise = ImGui::RadioButton(T("mat.m3.layer.source.noise"), noise) && !noise;
        ImGui::EndDisabled();
        ImGui::SetItemTooltip("%s", T(takesNoise ? "mat.m3.layer.source.noise.tip" : "mat.m3.layer.noise_unread"));
    }
    ImGui::SameLine();
    const bool toColour = ImGui::RadioButton(T("mat.m3.layer.source.colour"), colour) && !colour;
    ImGui::SetItemTooltip("%s", T("mat.m3.layer.source.colour.tip"));
    ImGui::EndDisabled();
    ImGui::PopID();
    if (toBitmap || toNoise || toColour) {
        // A Standard's texture is its diffuse's, another kind's the one the
        // Textures tab has selected. Either falls back to the first.
        const u32 selected = session.MaterialPicks().texture;
        const auto& first = *edit::M3LayerAt(block, 0);
        u32 texture = !standard && selected < document.textures.size() ? selected
                      : first ? TextureNamed(document, first->texturePath)
                              : 0u;
        texture = texture < document.textures.size() ? texture : 0u;
        if (!picked) {
            picked = edit::NewM3SlotLayer(document, session.ModelIndex(), session.Profile(), info,
                                          toBitmap ? texture : wem::kInvalidIndex);
            if (toNoise)
                edit::SetM3LayerNoise(*picked);
        } else if (toColour) {
            edit::SetM3LayerColour(*picked);
        } else if (toNoise) {
            edit::SetM3LayerNoise(*picked);
        } else {
            edit::SetM3LayerTexture(*picked, document.textures[texture].path);
        }
        DiscreteWrite(session, material, edited);
        return;
    }
    if (!picked)
        return;
    ImGui::SameLine();
    if (ImGui::SmallButton(T("mat.m3.slot.clear")) || layerDeleteRequested_) {
        picked.reset();
        DiscreteWrite(session, material, edited);
        return;
    }
    ui::VerbTip("mat.m3.slot.clear.tip", hotkeys::Hotkey::Delete);
    BuildM3LayerForm(session, material, block);
}

void MaterialPanel::BuildM3LayerForm(edit::EditSession& session, u32 material, const native::M3Material& block) {
    const wem::Document& document = session.Document();
    const edit::M3SlotInfo& info = edit::M3SlotsOf(block)[m3Slot_];
    native::M3Material edited = block;
    const auto layerOf = [&]() -> native::M3TextureLayer& { return **edit::M3LayerAt(edited, m3Slot_); };
    const native::M3TextureLayer& layer = **edit::M3LayerAt(block, m3Slot_);
    const auto reset = [&] {
        edited = block;
        spread_.Forget();
    };
    reset();
    // An SC2 Color is its colour, and what any layer does to its sample; the
    // map's own fields are an SC2 Bitmap's, whether a texture or the noise.
    const bool bitmap = !edit::IsM3ColourLayer(layer);
    const bool noise = edit::IsM3NoiseLayer(layer);
    const u32 ordinal = edit::M3LayerOrdinal(block, m3Slot_);
    const auto curves = [&](wem::Channel channel, bool fileKeyed) {
        MaterialCurves(session, formSlot_, ordinal, channel, fileKeyed);
    };
    ImGui::PushID("m3layer");
    if (shotScrollToLayer_)
        ImGui::SetScrollHereY(0.0f);
    ImGui::SeparatorText(T(info.key));
    const bool noiseMap = edit::M3SlotTakesNoise(block, m3Slot_);
    if (noise && !noiseMap)
        ui::Warn(ui::kWarnAmber, T("mat.m3.layer.noise_unread"));

    if (noise) {
        // The Art Tools' Perlin noise spinners (params 43, 44), 0 to 1.
        const auto field = [&](const char* key, const char* tip, f32 native::M3TextureLayer::*value) {
            reset();
            const bool changed = ui::MixedDrag(T(key), &(layerOf().*value), 1, 0.005f, 0.0f, 1.0f, "%.3f", 0, spread_.Ask(edited, (layerOf().*value)));
            ContinuousWrite(session, material, changed, edited);
            ImGui::SetItemTooltip("%s", T(tip));
        };
        field("mat.m3.layer.noise_amplitude", "mat.m3.layer.noise_amplitude.tip",
              &native::M3TextureLayer::noiseAmplitude);
        field("mat.m3.layer.noise_frequency", "mat.m3.layer.noise_frequency.tip",
              &native::M3TextureLayer::noiseFrequency);
    } else if (bitmap) {
        u32 texture = TextureNamed(document, layer.texturePath);
        if (TexturePicker(T("mat.section.texture"), document, texture,
                          spread_.Ask(edited, layerOf().texturePath) != 0) &&
            texture < document.textures.size()) {
            edit::SetM3LayerTexture(layerOf(), document.textures[texture].path);
            DiscreteWrite(session, material, edited);
        }
        ImGui::SetItemTooltip("%s", T("mat.m3.layer.texture.tip"));
    } else {
        f32 rgba[4];
        ToRgba(layer.color.initValue, rgba);
        const bool changed =
            FieldColour(T("mat.m3.layer.colour"), rgba, 4, spread_.Ask(edited, layerOf().color.initValue) != 0);
        layerOf().color.initValue = FromRgba(rgba);
        ContinuousWrite(session, material, changed, edited);
        ImGui::SetItemTooltip("%s", T("mat.m3.layer.colour.tip"));
        curves(wem::Channel::Color, Keyed(layer.color));
    }
    reset();
    if (info.pathOnly || noiseMap) {
        // A splat terrain bake's maps are read for their path alone, a Volume
        // Noise's for their raw sample along each ray.
        Note(noiseMap ? "mat.m3.layer.noise_map_only" : "mat.m3.layer.path_only");
        ImGui::PopID();
        return;
    }
    if (bitmap && EnumCombo(T("mat.m3.layer.uv_mapping"), layerOf().uvMapping, kUvKeys, kUvTips, "mat.m3.layer.uv_mapping.tip", spread_.Ask(edited, layerOf().uvMapping) != 0))
        DiscreteWrite(session, material, edited);
    reset();
    if (EnumCombo(T("mat.m3.layer.channels"), layerOf().colorType, kChannelKeys, kChannelTips, "mat.m3.layer.channels.tip", spread_.Ask(edited, layerOf().colorType) != 0))
        DiscreteWrite(session, material, edited);
    reset();
    {
        const bool changed =
            ui::MixedDrag(T("mat.field.alpha"), &layerOf().mapAlpha.initValue, 1, 0.01f, 0.0f, 1.0f, "%.3f", 0, spread_.Ask(edited, layerOf().mapAlpha.initValue));
        ContinuousWrite(session, material, changed, edited);
        ImGui::SetItemTooltip("%s", T("mat.m3.layer.alpha.tip"));
        curves(wem::Channel::Alpha, Keyed(layer.mapAlpha));
    }
    reset();
    {
        const bool changed = ui::MixedDrag(T("mat.m3.layer.rgb_multiply"), &layerOf().rgbMultiply.initValue, 1, 0.01f, 0.0f, 16.0f, "%.3f", 0, spread_.Ask(edited, layerOf().rgbMultiply.initValue));
        if (changed)
            sc2layer::MakeRead(layerOf(), sc2layer::kReadsMultiply);
        ContinuousWrite(session, material, changed, edited);
        ImGui::SetItemTooltip("%s", T("mat.m3.layer.rgb_multiply.tip"));
        curves(wem::Channel::Weight, Keyed(layer.rgbMultiply));
    }
    reset();
    {
        const bool changed = ui::MixedDrag(T("mat.m3.layer.rgb_add"), &layerOf().rgbAdd.initValue, 1, 0.01f, -16.0f, 16.0f, "%.3f", 0, spread_.Ask(edited, layerOf().rgbAdd.initValue));
        if (changed)
            sc2layer::MakeRead(layerOf(), sc2layer::kReadsAdd);
        ContinuousWrite(session, material, changed, edited);
        ImGui::SetItemTooltip("%s", T("mat.m3.layer.rgb_add.tip"));
        curves(wem::Channel::ColorAdd, Keyed(layer.rgbAdd));
    }
    reset();
    if (bitmap)
        BuildM3LayerMapForm(session, material, block);
    reset();

    BuildM3FresnelForm(session, material, block);
    reset();
    if (ImGui::TreeNode(T("mat.m3.layer.flags"))) {
        u32 word = static_cast<u32>(layer.flags);
        const u32 differ = spread_.AskBits(edited, layerOf().flags);
        u32 pressed = 0;
        bool changed = false;
        for (const Bit& bit : kLayerBits)
            changed |= BitCheckbox(bit, word, differ, &pressed);
        if (HexWord(T("mat.field.raw_flags"), word, differ != 0)) {
            pressed = ~0u;
            changed = true;
        }
        ImGui::SetItemTooltip("%s", T("mat.m3.raw_flags.tip"));
        if (changed) {
            spread_.Set(pressed);
            layerOf().flags = static_cast<native::M3TextureLayerFlag>(word);
            DiscreteWrite(session, material, edited);
        }
        ImGui::TreePop();
    }
    ImGui::PopID();
}

// The UV transform: an SC2 Bitmap's offset, angle and tiling, and W's.
void MaterialPanel::BuildM3LayerUvForm(edit::EditSession& session, u32 material, const native::M3Material& block) {
    native::M3Material edited = block;
    const auto layerOf = [&]() -> native::M3TextureLayer& { return **edit::M3LayerAt(edited, m3Slot_); };
    const native::M3TextureLayer& layer = **edit::M3LayerAt(block, m3Slot_);
    const auto reset = [&] {
        edited = block;
        spread_.Forget();
    };
    reset();
    const u32 ordinal = edit::M3LayerOrdinal(block, m3Slot_);
    const auto curves = [&](wem::Channel channel, bool fileKeyed) {
        MaterialCurves(session, formSlot_, ordinal, channel, fileKeyed);
    };
    const auto uvCurves = [&](wem::Channel channel, bool fileKeyed) {
        FeatureTrackButton(session, formSlot_, ordinal, wem::FeatureKind::UvAnimation, channel, fileKeyed);
    };
    {
        f32 offset[2] = {layer.uvOffset.initValue.x, layer.uvOffset.initValue.y};
        const bool changed = ui::MixedDrag(T("mat.m3.layer.offset"), offset, 2, 0.005f, -64.0f, 64.0f, "%.3f", 0,
                                           spread_.Ask(edited, layerOf().uvOffset.initValue), spread_.Wrote());
        layerOf().uvOffset.initValue = Vector2f(offset[0], offset[1]);
        ContinuousWrite(session, material, changed, edited);
        ImGui::SetItemTooltip("%s", T("mat.m3.layer.offset.tip"));
        uvCurves(wem::Channel::UvTranslate, Keyed(layer.uvOffset));
    }
    reset();
    // W: the third texture axis, which a 3D texture reads (Art Tools params 31, 32).
    const auto w = [&](const char* key, const char* tip, native::M3AnimRef<f32> native::M3TextureLayer::*field,
                       wem::Channel channel, f32 speed) {
        reset();
        const bool changed = ui::MixedDrag(T(key), &(layerOf().*field).initValue, 1, speed, -64.0f, 64.0f, "%.3f", 0, spread_.Ask(edited, (layerOf().*field).initValue));
        ContinuousWrite(session, material, changed, edited);
        ImGui::SetItemTooltip("%s", T(tip));
        curves(channel, Keyed(layer.*field));
    };
    w("track.uv_w_offset", "mat.m3.layer.w_offset.tip", &native::M3TextureLayer::wOffset, wem::Channel::UvWTranslate,
      0.005f);
    reset();
    {
        // U, V and W as the Art Tools turn them (W spins the image about its UV
        // middle). Only the angle dragged is written back: the others keep their bits.
        const Vector3f& was = layer.uvAngle.initValue;
        const f32 shown[3] = {was.x / kRadians, was.y / kRadians, was.z / kRadians};
        f32 degrees[3] = {shown[0], shown[1], shown[2]};
        const bool changed = ui::MixedDrag(T("mat.m3.layer.angle_uvw"), degrees, 3, 0.5f, -360.0f, 360.0f, "%.1f", 0,
                                           spread_.Ask(edited, layerOf().uvAngle.initValue), spread_.Wrote());
        Vector3f& angle = layerOf().uvAngle.initValue;
        f32* const axes[3] = {&angle.x, &angle.y, &angle.z};
        for (int i = 0; i < 3; ++i)
            if (degrees[i] != shown[i])
                *axes[i] = degrees[i] * kRadians;
        ContinuousWrite(session, material, changed, edited);
        ImGui::SetItemTooltip("%s", T("mat.m3.layer.angle_uvw.tip"));
        uvCurves(wem::Channel::UvRotate, Keyed(layer.uvAngle));
    }
    reset();
    {
        f32 tiling[2] = {layer.uvTiling.initValue.x, layer.uvTiling.initValue.y};
        const bool changed = ui::MixedDrag(T("mat.m3.layer.tiling"), tiling, 2, 0.01f, -64.0f, 64.0f, "%.3f", 0,
                                           spread_.Ask(edited, layerOf().uvTiling.initValue), spread_.Wrote());
        layerOf().uvTiling.initValue = Vector2f(tiling[0], tiling[1]);
        ContinuousWrite(session, material, changed, edited);
        ImGui::SetItemTooltip("%s", T("mat.m3.layer.tiling.tip"));
        uvCurves(wem::Channel::UvScale, Keyed(layer.uvTiling));
    }
    w("track.uv_w_tiling", "mat.m3.layer.w_tiling.tip", &native::M3TextureLayer::wTiling, wem::Channel::UvWScale,
      0.01f);
}

void MaterialPanel::BuildM3LayerMapForm(edit::EditSession& session, u32 material, const native::M3Material& block) {
    native::M3Material edited = block;
    const auto layerOf = [&]() -> native::M3TextureLayer& { return **edit::M3LayerAt(edited, m3Slot_); };
    const native::M3TextureLayer& layer = **edit::M3LayerAt(block, m3Slot_);
    const auto reset = [&] {
        edited = block;
        spread_.Forget();
    };
    reset();
    const u32 ordinal = edit::M3LayerOrdinal(block, m3Slot_);
    const auto curves = [&](wem::Channel channel, bool fileKeyed) {
        MaterialCurves(session, formSlot_, ordinal, channel, fileKeyed);
    };
    // A tri-planar mapping reads its own offset and scale (below) instead of the
    // UV transform, and the exporter writes none of it.
    const u32 mapping = static_cast<u32>(layer.uvMapping);
    const bool triplanar = mapping >= static_cast<u32>(native::M3UVMappingMode::TriPlanarLocal) &&
                           mapping <= static_cast<u32>(native::M3UVMappingMode::TriPlanarWorldLocalZ);
    if (!triplanar)
        BuildM3LayerUvForm(session, material, block);
    reset();
    {
        int cells[2] = {static_cast<int>(layer.flipbookRows), static_cast<int>(layer.flipbookColumns)};
        const u32 marks = (spread_.Differs(edited, layerOf().flipbookRows) ? 1u : 0u) |
                          (spread_.Differs(edited, layerOf().flipbookColumns) ? 2u : 0u);
        u32 wrote = 0;
        const bool changed =
            ui::MixedDragInt<i32>(T("mat.m3.layer.flipbook"), cells, 2, 0.1f, 0, 64, marks, &wrote);
        layerOf().flipbookRows = static_cast<u32>(std::max(cells[0], 0));
        layerOf().flipbookColumns = static_cast<u32>(std::max(cells[1], 0));
        if ((wrote & 1u) != 0)
            spread_.Touch(layerOf().flipbookRows);
        if ((wrote & 2u) != 0)
            spread_.Touch(layerOf().flipbookColumns);
        ContinuousWrite(session, material, changed, edited);
        ImGui::SetItemTooltip("%s", T("mat.m3.layer.flipbook.tip"));
    }
    reset();
    {
        // 0xFFFF is what the exporter writes under keys: the frame is theirs,
        // or the particle's.
        int frame = layer.currentFrame.initValue == kNoFrame ? -1 : static_cast<int>(layer.currentFrame.initValue);
        const int last = std::max(static_cast<int>(layer.flipbookRows * layer.flipbookColumns) - 1, 0);
        const bool changed = ui::MixedDragInt<i32>(T("mat.m3.layer.current_frame"), &frame, 1, 0.1f, -1, last,
                                                   spread_.Ask(edited, layerOf().currentFrame.initValue));
        frame = std::clamp(frame, -1, 0xFFFE);
        layerOf().currentFrame.initValue = frame < 0 ? kNoFrame : static_cast<u16>(frame);
        ContinuousWrite(session, material, changed, edited);
        ImGui::SetItemTooltip("%s", T("mat.m3.layer.current_frame.tip"));
        curves(wem::Channel::TextureIndex, Keyed(layer.currentFrame));
    }
    reset();
    {
        int channel = static_cast<i32>(layer.textureSource);
        const bool changed =
            FieldInt(T("mat.m3.layer.rtt"), channel, spread_.Ask(edited, layerOf().textureSource) != 0);
        ImGui::SetItemTooltip("%s", T("mat.m3.layer.rtt.tip"));
        if (changed) {
            layerOf().textureSource = static_cast<u32>(std::clamp(channel, -1, 15));
            DiscreteWrite(session, material, edited);
        }
    }
    reset();

    // Tri-planar mapping's own offset and scale; any other mapping ignores them.
    if (triplanar && ImGui::TreeNodeEx(T("mat.m3.section.triplanar"), ImGuiTreeNodeFlags_DefaultOpen)) {
        const auto vector3 = [&](const char* key, const char* tip,
                                 native::M3AnimRef<Vector3f> native::M3TextureLayer::*field, wem::Channel channel,
                                 f32 speed) {
            reset();
            const Vector3f& was = (layer.*field).initValue;
            f32 v[3] = {was.x, was.y, was.z};
            const bool changed = ui::MixedDrag(T(key), v, 3, speed, -1000.0f, 1000.0f, "%.3f", 0,
                                               spread_.Ask(edited, (layerOf().*field).initValue), spread_.Wrote());
            (layerOf().*field).initValue = Vector3f(v[0], v[1], v[2]);
            ContinuousWrite(session, material, changed, edited);
            ImGui::SetItemTooltip("%s", T(tip));
            curves(channel, Keyed(layer.*field));
        };
        vector3("mat.m3.layer.triplanar_offset", "mat.m3.layer.triplanar_offset.tip",
                &native::M3TextureLayer::triplanarOffset, wem::Channel::TriplanarTranslate, 0.05f);
        vector3("mat.m3.layer.triplanar_scale", "mat.m3.layer.triplanar_scale.tip",
                &native::M3TextureLayer::triplanarScale, wem::Channel::TriplanarScale, 0.001f);
        ImGui::TreePop();
    }
    reset();

    // Video (an `.ogv`): the Art Tools' AVI rollup, offered on a video layer.
    if ((static_cast<u32>(layer.flags) & 0x200u) != 0 &&
        ImGui::TreeNodeEx(T("mat.m3.section.video"), ImGuiTreeNodeFlags_DefaultOpen)) {
        const auto toggle = [&](const char* key, const char* tip, native::M3AnimRef<u32> native::M3TextureLayer::*field,
                                wem::Channel channel) {
            reset();
            bool on = (layer.*field).initValue != 0;
            if (ui::MixedCheckbox(T(key), on, spread_.Ask(edited, (layerOf().*field).initValue) != 0)) {
                (layerOf().*field).initValue = on ? 1u : 0u;
                DiscreteWrite(session, material, edited);
            }
            ImGui::SetItemTooltip("%s", T(tip));
            curves(channel, Keyed(layer.*field));
        };
        toggle("mat.m3.video.play", "mat.m3.video.play.tip", &native::M3TextureLayer::aviPlay, wem::Channel::VideoPlay);
        toggle("mat.m3.video.restart", "mat.m3.video.restart.tip", &native::M3TextureLayer::aviRestart,
               wem::Channel::VideoRestart);
        reset();
        bool sync = layer.aviSync != 0;
        if (ui::MixedCheckbox(T("mat.m3.video.sync"), sync, spread_.Ask(edited, layerOf().aviSync) != 0)) {
            layerOf().aviSync = sync ? 1u : 0u;
            DiscreteWrite(session, material, edited);
        }
        ImGui::SetItemTooltip("%s", T("mat.m3.video.sync.tip"));
        const auto number = [&](const char* key, const char* tip, u32 native::M3TextureLayer::*field, int least) {
            reset();
            int value = static_cast<i32>(layer.*field);
            if (FieldInt(T(key), value, spread_.Ask(edited, layerOf().*field) != 0)) {
                layerOf().*field = static_cast<u32>(std::max(value, least));
                DiscreteWrite(session, material, edited);
            }
            ImGui::SetItemTooltip("%s", T(tip));
        };
        number("mat.m3.video.framerate", "mat.m3.video.framerate.tip", &native::M3TextureLayer::aviFrameRate, 1);
        number("mat.m3.video.start", "mat.m3.video.start.tip", &native::M3TextureLayer::aviStart, 0);
        number("mat.m3.video.stop", "mat.m3.video.stop.tip", &native::M3TextureLayer::aviStop, -1);
        reset();
        if (EnumCombo(T("mat.m3.video.loop"), layerOf().aviLoop, kVideoLoopKeys, {}, "mat.m3.video.loop.tip", spread_.Ask(edited, layerOf().aviLoop) != 0))
            DiscreteWrite(session, material, edited);
        ImGui::TreePop();
    }
}

void MaterialPanel::BuildM3FresnelForm(edit::EditSession& session, u32 material, const native::M3Material& block) {
    const native::M3TextureLayer& layer = **edit::M3LayerAt(block, m3Slot_);
    const bool open = ImGui::TreeNodeEx(T("mat.m3.section.fresnel"),
                                        layer.fresnelMode != native::M3FresnelMode::None ? ImGuiTreeNodeFlags_DefaultOpen : 0);
    ImGui::SetItemTooltip("%s", T("mat.m3.section.fresnel.tip"));
    if (!open)
        return;
    const u32 at = material << 8 | m3Slot_;
    const edit::M3Fresnel shown = edit::ReadM3Fresnel(layer, fresnelClampAt_ == at && fresnelClamp_);
    native::M3Material edited = block;
    // Every field writes the whole rollup, as the exporter does: the file's
    // terms are derived from all of them together.
    const auto write = [&](const edit::M3Fresnel& f, bool changed, bool continuous, const auto& same) {
        edited = block;
        if (changed)
            edit::WriteM3Fresnel(f, **edit::M3LayerAt(edited, m3Slot_));
        // Another material's from its own terms, but for the one just set.
        const M3Verb verb = [&](native::M3Material& other) {
            if (std::optional<native::M3TextureLayer>& theirs = *edit::M3LayerAt(other, m3Slot_)) {
                edit::M3Fresnel terms = edit::ReadM3Fresnel(*theirs, f.clampPosition);
                same(terms) = same(f);
                edit::WriteM3Fresnel(terms, *theirs);
            }
        };
        if (continuous)
            ContinuousWrite(session, material, changed, edited, verb);
        else if (changed)
            DiscreteWrite(session, material, edited, verb);
    };
    // Whether the picked materials share a term, each read off its own layer.
    const auto differs = [&](const auto& same) {
        bool mixed = false;
        spread_.Each<native::M3Material>([&](const native::M3Material& other) {
            native::M3Material copy = other;
            if (const std::optional<native::M3TextureLayer>& theirs = *edit::M3LayerAt(copy, m3Slot_)) {
                const edit::M3Fresnel terms = edit::ReadM3Fresnel(*theirs, shown.clampPosition);
                mixed = mixed || !(same(terms) == same(shown));
            }
        });
        return mixed;
    };
    const auto mode = [](auto& f) -> auto& { return f.mode; };
    const auto exponent = [](auto& f) -> auto& { return f.exponent; };
    const auto least = [](auto& f) -> auto& { return f.min; };
    const auto most = [](auto& f) -> auto& { return f.max; };
    const auto clamped = [](auto& f) -> auto& { return f.clampPosition; };
    const auto mirror = [](auto& f) -> auto& { return f.noMirror; };
    const auto local = [](auto& f) -> auto& { return f.localSpace; };
    const auto turned = [](auto& f) -> auto& { return f.rotation; };
    const auto masked = [](auto& f) -> auto& { return f.mask; };
    using Mode = edit::M3Fresnel::Mode;
    edit::M3Fresnel f = shown;
    {
        u32 at = static_cast<u32>(f.mode);
        const bool picked = EnumCombo(T("mat.m3.fresnel.mode"), at, kFresnelModeKeys, kFresnelModeTips, nullptr,
                                      differs(mode));
        f.mode = static_cast<Mode>(at);
        write(f, picked, false, mode);
    }
    const bool constant = shown.mode == Mode::ConstantStandard || shown.mode == Mode::ConstantInverted;
    ImGui::BeginDisabled(shown.mode == Mode::None);
    bool changed = false;
    f = shown;
    changed = ui::MixedDrag(T("mat.m3.fresnel.exponent"), &f.exponent, 1, 0.01f, 0.0f, 64.0f, "%.3f", 0, differs(exponent) ? 1u : 0u);
    write(f, changed, true, exponent);
    ImGui::SetItemTooltip("%s", T("mat.m3.fresnel.exponent.tip"));
    f = shown;
    // Shipped pairs reach past 0..1 (a max of 4): the drag keeps them.
    changed = ui::MixedDrag(T("mat.m3.fresnel.min"), &f.min, 1, 0.005f, -8.0f, 8.0f, "%.3f", 0, differs(least) ? 1u : 0u);
    write(f, changed, true, least);
    ImGui::SetItemTooltip("%s", T("mat.m3.fresnel.min.tip"));
    f = shown;
    changed = ui::MixedDrag(T("mat.m3.fresnel.max"), &f.max, 1, 0.005f, -8.0f, 8.0f, "%.3f", 0, differs(most) ? 1u : 0u);
    write(f, changed, true, most);
    ImGui::SetItemTooltip("%s", T("mat.m3.fresnel.max.tip"));
    f = shown;
    if (ui::MixedCheckbox(T("mat.m3.fresnel.clamp"), f.clampPosition, differs(clamped))) {
        fresnelClamp_ = f.clampPosition;
        fresnelClampAt_ = at;
        write(f, true, false, clamped);
    }
    ImGui::SetItemTooltip("%s", T("mat.m3.fresnel.clamp.tip"));
    f = shown;
    if (ui::MixedCheckbox(T("mat.m3.fresnel.no_mirror"), f.noMirror, differs(mirror)))
        write(f, true, false, mirror);
    ImGui::SetItemTooltip("%s", T("mat.m3.fresnel.no_mirror.tip"));
    f = shown;
    if (ui::MixedCheckbox(T("mat.m3.fresnel.local"), f.localSpace, differs(local)))
        write(f, true, false, local);
    ImGui::SetItemTooltip("%s", T("mat.m3.fresnel.local.tip"));
    f = shown;
    {
        f32 rotation[2] = {f.rotation.x, f.rotation.y};
        changed = ui::MixedDrag(T("mat.m3.fresnel.rotation"), rotation, 2, 0.5f, -180.0f, 180.0f, "%.1f", 0,
                                differs(turned) ? 3u : 0u);
        f.rotation = Vector2f(rotation[0], rotation[1]);
        write(f, changed, true, turned);
        ImGui::SetItemTooltip("%s", T("mat.m3.fresnel.rotation.tip"));
    }
    // A constant mode looks along its rotation alone; the mask is unused.
    if (!constant) {
        f = shown;
        f32 mask[3] = {f.mask.x, f.mask.y, f.mask.z};
        changed = ui::MixedDrag(T("mat.m3.fresnel.mask"), mask, 3, 0.01f, 0.0f, 1.0f, "%.2f", 0,
                                differs(masked) ? 7u : 0u);
        f.mask = Vector3f(mask[0], mask[1], mask[2]);
        write(f, changed, true, masked);
        ImGui::SetItemTooltip("%s", T("mat.m3.fresnel.mask.tip"));
    }
    ImGui::EndDisabled();
    ImGui::TreePop();
}

} // namespace whiteout::flakes
