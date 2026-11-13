// The Materials workspace's StarCraft II and Heroes forms
// (EDIT_MODE_SC2_PROFILE_PLAN.md S4.6-S4.9): a Standard material's header and
// its eighteen `MAT_` layers, a Composite's sections, the Art Tools' other
// kinds (Displacement, Terrain, Creep, Volume, Volume Noise, Splat terrain
// bake, Reflection, Lens flare and its sprites) and their layers, and a MADD as
// its restore draws it. Each writes the native block
// (`edit::SetM3MaterialBlock`), as the Warcraft III forms do.

#include "ui/material_panel.h"
#include "ui/material_form_widgets.h"

#include "edit/edit_session.h"
#include "edit/material_edits.h"
#include "edit/material_preview.h"
#include "localization.h"
#include "ui/texture_view.h"

#include <imgui.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <iterator>
#include <span>
#include <string>
#include <type_traits>
#include <variant>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;
namespace native = ::whiteout::models::wem::native;

namespace {

using material_ui::Bit;
using material_ui::BitCheckbox;
using material_ui::HexWord;
using material_ui::KeyedBadge;

const char* T(const char* key) {
    return i18n::tr(key);
}

constexpr const char* kClassKeys[] = {"mat.m3.class.unit", "mat.m3.class.building", "mat.m3.class.doodad",
                                      "mat.m3.class.fx"};
constexpr const char* kBlendKeys[] = {"mat.m3.blend.opaque", "mat.m3.blend.alpha_blend", "mat.m3.blend.add",
                                      "mat.m3.blend.alpha_add",   "mat.m3.blend.mod",       "mat.m3.blend.mod2x"};
constexpr const char* kBlendTips[] = {"mat.m3.blend.opaque.tip", "mat.m3.blend.alpha_blend.tip",
                                      "mat.m3.blend.add.tip",    "mat.m3.blend.alpha_add.tip",
                                      "mat.m3.blend.mod.tip",    "mat.m3.blend.mod2x.tip"};
constexpr const char* kOpKeys[] = {"mat.m3.op.mod",           "mat.m3.op.mod2x",          "mat.m3.op.add",
                                   "mat.m3.op.lerp",          "mat.m3.op.team_emissive", "mat.m3.op.team_diffuse",
                                   "mat.m3.op.add_no_alpha"};
constexpr const char* kOpTips[] = {"mat.m3.op.mod.tip",           "mat.m3.op.mod2x.tip",
                                   "mat.m3.op.add.tip",           "mat.m3.op.lerp.tip",
                                   "mat.m3.op.team_emissive.tip", "mat.m3.op.team_diffuse.tip",
                                   "mat.m3.op.add_no_alpha.tip"};
constexpr const char* kSpecularModeKeys[] = {"mat.m3.specular_mode.rgb", "mat.m3.specular_mode.alpha"};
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
// A volume's blend is its own numbering: blend, add, mod.
constexpr const char* kVolumeBlendKeys[] = {"mat.m3.blend.alpha_blend", "mat.m3.blend.add", "mat.m3.blend.mod"};
constexpr const char* kVolumeBlendTips[] = {"mat.m3.volume.blend.blend.tip", "mat.m3.volume.blend.add.tip",
                                            "mat.m3.volume.blend.mod.tip"};
constexpr const char* kFalloffKeys[] = {"mat.m3.falloff.linear", "mat.m3.falloff.exponential"};
constexpr const char* kFalloffTips[] = {"mat.m3.falloff.linear.tip", "mat.m3.falloff.exponential.tip"};

/// The material's bits a checkbox says, as the Art Tools name them (design
/// App. A.1). The two normal-blend bits are not here: set without their
/// factors, they crash the Galaxy editor.
constexpr Bit kMaterialBits[] = {
    {0x80000000u, "mat.m3.bit.geometry_visible", "mat.m3.bit.geometry_visible.tip"},
    {0x1, "mat.m3.bit.vertex_color", "mat.m3.bit.vertex_color.tip"},
    {0x2, "mat.m3.bit.vertex_alpha", "mat.m3.bit.vertex_alpha.tip"},
    {0x8, "mat.bit.two_sided", "mat.m3.bit.two_sided.tip"},
    {0x10, "mat.bit.unshaded", "mat.m3.bit.unshaded.tip"},
    {0x2000, "mat.bit.unfogged", "mat.m3.bit.unfogged.tip"},
    {0x80000, "mat.m3.bit.double_lambert", "mat.m3.bit.double_lambert.tip"},
    {0x800, "mat.m3.bit.simulate_roughness", "mat.m3.bit.simulate_roughness.tip"},
    {0x20, "mat.m3.bit.no_shadows_cast", "mat.m3.bit.no_shadows_cast.tip"},
    {0x80, "mat.m3.bit.no_shadows_receive", "mat.m3.bit.no_shadows_receive.tip"},
    {0x4000, "mat.m3.bit.transparent_shadows", "mat.m3.bit.transparent_shadows.tip"},
    {0x40, "mat.m3.bit.no_hit_test", "mat.m3.bit.no_hit_test.tip"},
    {0x100, "mat.m3.bit.depth_prepass", "mat.m3.bit.depth_prepass.tip"},
    {0x40000, "mat.m3.bit.disable_soft", "mat.m3.bit.disable_soft.tip"},
    {0x8000, "mat.m3.bit.decal_lighting", "mat.m3.bit.decal_lighting.tip"},
    {0x10000, "mat.m3.bit.transparent_depth", "mat.m3.bit.transparent_depth.tip"},
    {0x20000, "mat.m3.bit.transparent_local", "mat.m3.bit.transparent_local.tip"},
    {0x1000, "mat.m3.bit.pixel_forward", "mat.m3.bit.pixel_forward.tip"},
    {0x100000, "mat.m3.bit.hair_sorting", "mat.m3.bit.hair_sorting.tip"},
    {0x200000, "mat.m3.bit.accept_splats", "mat.m3.bit.accept_splats.tip"},
    {0x2000000, "mat.m3.bit.accept_splats_only", "mat.m3.bit.accept_splats_only.tip"},
    {0x4000000, "mat.m3.bit.background", "mat.m3.bit.background.tip"},
    {0x20000000, "mat.m3.bit.no_highlight", "mat.m3.bit.no_highlight.tip"},
    {0x40000000, "mat.m3.bit.clamp_output", "mat.m3.bit.clamp_output.tip"},
    {0x400000, "mat.m3.bit.decal_low", "mat.m3.bit.decal_low.tip"},
    {0x800000, "mat.m3.bit.emissive_low", "mat.m3.bit.emissive_low.tip"},
    {0x1000000, "mat.m3.bit.specular_low", "mat.m3.bit.specular_low.tip"},
    {0x10000000, "mat.m3.bit.depth_prepass_low", "mat.m3.bit.depth_prepass_low.tip"},
};
constexpr u32 kNormalBlendBits = 0x4u | 0x08000000u;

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

constexpr f32 kRadians = 3.14159265358979f / 180.0f;
constexpr f32 kLayerThumb = 20.0f;
constexpr u16 kNoFrame = 0xFFFFu;
/// A volume's flag the exporter sets while Cast Shadows is off.
constexpr u32 kNoShadowCast = 0x20u;
/// A Reflection's switches, as `CStar2ReflectionMaterial::Star2_ExportMaterial`
/// writes them (the record's names for the first two are its layers').
constexpr Bit kReflectionBits[] = {
    {0x2, "mat.m3.ref.enable_strength_map", "mat.m3.ref.enable_strength_map.tip"},
    {0x1, "mat.m3.ref.enable_displacement", "mat.m3.ref.enable_displacement.tip"},
    {0x8, "mat.m3.ref.enable_blur", "mat.m3.ref.enable_blur.tip"},
    {0x10, "mat.m3.ref.enable_blur_mask", "mat.m3.ref.enable_blur_mask.tip"},
    {0x4, "mat.m3.ref.transparent_pass", "mat.m3.ref.transparent_pass.tip"},
};

/// A combo over an enum's values, named by @p keys in value order and each
/// explained by @p tips where given; the combo itself by @p tip. A value past
/// them, which a newer file may hold, shows as its number. True on a pick.
template <class E>
bool EnumCombo(const char* label, E& value, std::span<const char* const> keys, std::span<const char* const> tips = {},
               const char* tip = nullptr) {
    const u32 current = static_cast<u32>(value);
    char raw[16];
    std::snprintf(raw, sizeof(raw), "%u", current);
    bool picked = false;
    const bool open = ImGui::BeginCombo(label, current < keys.size() ? T(keys[current]) : raw);
    if (!open && tip)
        ImGui::SetItemTooltip("%s", T(tip));
    if (open) {
        for (u32 i = 0; i < keys.size(); ++i) {
            if (ImGui::Selectable(T(keys[i]), i == current) && i != current) {
                value = static_cast<E>(i);
                picked = true;
            }
            if (i < tips.size())
                ImGui::SetItemTooltip("%s", T(tips[i]));
        }
        ImGui::EndCombo();
    }
    return picked;
}

/// What each kind is called, and what it is for (the Art Tools' help).
struct KindName {
    const char* key;
    const char* tip;
};
KindName KindOf(const native::M3Material& block) {
    return std::visit(
        [](const auto& body) -> KindName {
            using B = std::decay_t<decltype(body)>;
            if constexpr (std::is_same_v<B, native::M3Standard>)
                return {"mat.m3.kind.standard", "mat.m3.kind.standard.tip"};
            else if constexpr (std::is_same_v<B, native::M3Composite>)
                return {"mat.m3.kind.composite", "mat.m3.kind.composite.tip"};
            else if constexpr (std::is_same_v<B, native::M3Displacement>)
                return {"mat.m3.kind.displacement", "mat.m3.kind.displacement.tip"};
            else if constexpr (std::is_same_v<B, native::M3Terrain>)
                return {"mat.m3.kind.terrain", "mat.m3.kind.terrain.tip"};
            else if constexpr (std::is_same_v<B, native::M3Volume>)
                return {"mat.m3.kind.volume", "mat.m3.kind.volume.tip"};
            else if constexpr (std::is_same_v<B, native::M3VolumeNoise>)
                return {"mat.m3.kind.volume_noise", "mat.m3.kind.volume_noise.tip"};
            else if constexpr (std::is_same_v<B, native::M3Creep>)
                return {"mat.m3.kind.creep", "mat.m3.kind.creep.tip"};
            else if constexpr (std::is_same_v<B, native::M3Stb>)
                return {"mat.m3.kind.splat_bake", "mat.m3.kind.splat_bake.tip"};
            else if constexpr (std::is_same_v<B, native::M3Reflection>)
                return {"mat.m3.kind.reflection", "mat.m3.kind.reflection.tip"};
            else if constexpr (std::is_same_v<B, native::M3LensFlare>)
                return {"mat.m3.kind.lens_flare", "mat.m3.kind.lens_flare.tip"};
            else
                return {"mat.m3.kind.madd", nullptr};
        },
        block.body);
}

/// A dimmed paragraph under a form's fields.
void Note(const char* key) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("%s", T(key));
    ImGui::PopStyleColor();
}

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

/// BGRA bytes as the RGBA a colour edit takes, and back.
void ToRgba(const native::M3ColorBGRA& c, f32 out[4]) {
    out[0] = c.r / 255.0f;
    out[1] = c.g / 255.0f;
    out[2] = c.b / 255.0f;
    out[3] = c.a / 255.0f;
}
native::M3ColorBGRA FromRgba(const f32 rgba[4]) {
    const auto byte = [](f32 v) { return static_cast<u8>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); };
    native::M3ColorBGRA c;
    c.r = byte(rgba[0]);
    c.g = byte(rgba[1]);
    c.b = byte(rgba[2]);
    c.a = byte(rgba[3]);
    return c;
}

/// Whether an `AnimRef` is bound to a stream in the file.
template <class T>
bool Keyed(const native::M3AnimRef<T>& ref) {
    return ref.flags != 0;
}

} // namespace

// ---- Writing ---------------------------------------------------------------------

void MaterialPanel::ContinuousWrite(edit::EditSession& session, u32 material, bool changed,
                                    const native::M3Material& block) {
    wem::Document& document = session.Document();
    if (ImGui::IsItemActivated() && !gestureActive_) {
        gestureCapture_ = edit::CaptureMaterial(document, session.ModelIndex(), session.Profile(), material);
        gestureActive_ = true;
    }
    if (changed)
        edit::ApplyM3MaterialBlock(document, session.ModelIndex(), session.Profile(), material, block);
    if (ImGui::IsItemDeactivated() && gestureActive_) {
        gestureActive_ = false;
        session.Commit(edit::MakeMaterialValueEdit(document, session.ModelIndex(), std::move(gestureCapture_)));
        gestureCapture_ = {};
    }
}

void MaterialPanel::DiscreteWrite(edit::EditSession& session, u32 material, const native::M3Material& block) {
    std::string why;
    edit::MaterialValueEdit edit =
        edit::SetM3MaterialBlock(session.Document(), session.ModelIndex(), session.Profile(), material, block, &why);
    if (!why.empty())
        notice_ = why;
    session.Commit(std::move(edit));
}

// ---- New --------------------------------------------------------------------------

void MaterialPanel::NewM3Material(native::M3MaterialKind kind) {
    edit::EditSession* session = Session();
    if (!session)
        return;
    notice_.clear();
    const edit::MaterialSelection& picks = session->MaterialPicks();
    const wem::Model& model = session->Document().models[session->ModelIndex()];
    // A composite starts drawing the selected material, where it can.
    std::vector<u32> sections;
    if (kind == native::M3MaterialKind::Composite && edit::M3SectionAllowed(model, session->Profile(), picks.slot))
        sections.push_back(picks.slot);
    session->Commit(
        edit::AddM3Material(session->Document(), session->ModelIndex(), kind, picks.texture, sections));
}

// ---- The forms --------------------------------------------------------------------

void MaterialPanel::BuildM3MaterialForm(edit::EditSession& session, u32 slot, u32 material,
                                        const native::M3Material& block) {
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    if (formSlot_ != slot) {
        formSlot_ = slot;
        m3Slot_ = 0;
        nameBuffer_ = model.materialSlots[slot];
    }
    if (shotLayer_ != wem::kInvalidIndex)
        m3Slot_ = shotLayer_;
    if (!ImGui::IsAnyItemActive() && nameBuffer_ != model.materialSlots[slot])
        nameBuffer_ = model.materialSlots[slot];

    ImGui::SeparatorText(T("mat.section.material"));
    BuildMaterialName(session, slot);
    const KindName kind = KindOf(block);
    ImGui::LabelText(T("mat.m3.kind"), "%s", T(kind.key));
    if (kind.tip)
        ImGui::SetItemTooltip("%s", T(kind.tip));
    ImGui::LabelText(T("mat.field.source_version"), "%u", block.sourceVersion);
    if (std::holds_alternative<native::M3Standard>(block.body))
        BuildM3StandardForm(session, material, block);
    else if (std::holds_alternative<native::M3Composite>(block.body))
        BuildM3CompositeForm(session, slot, material, block);
    else if (std::holds_alternative<native::M3DataDriven>(block.body))
        BuildMaddView(session, material, block);
    else if (!edit::M3SlotsOf(block).empty())
        BuildM3KindForm(session, material, block);
    else
        ImGui::TextWrapped("%s", T("mat.m3.other"));
}

void MaterialPanel::BuildM3StandardForm(edit::EditSession& session, u32 material, const native::M3Material& block) {
    const native::M3Standard& standard = std::get<native::M3Standard>(block.body);
    // Each field edits a copy of the block, written whole.
    native::M3Material edited = block;
    native::M3Standard& s = std::get<native::M3Standard>(edited.body);
    const auto reset = [&] { edited = block; };

    if (EnumCombo(T("mat.m3.class"), s.materialClass, kClassKeys, {}, "mat.m3.class.tip"))
        DiscreteWrite(session, material, edited);
    reset();
    if (EnumCombo(T("mat.field.filter_mode"), s.blendMode, kBlendKeys, kBlendTips, "mat.m3.blend.tip"))
        DiscreteWrite(session, material, edited);
    reset();
    {
        int priority = s.priority;
        const bool changed = ImGui::DragInt(T("mat.m3.priority"), &priority, 0.2f);
        s.priority = priority;
        ContinuousWrite(session, material, changed, edited);
        ImGui::SetItemTooltip("%s", T("mat.m3.priority.tip"));
    }
    reset();
    {
        const bool changed = ImGui::DragFloat(T("mat.m3.specular"), &s.specularExponent, 0.1f, 0.0f, 512.0f, "%.2f");
        ContinuousWrite(session, material, changed, edited);
        ImGui::SetItemTooltip("%s", T("mat.m3.specular.tip"));
    }
    reset();
    if (EnumCombo(T("mat.m3.specular_mode"), s.specularMode, kSpecularModeKeys, {}, "mat.m3.specular_mode.tip"))
        DiscreteWrite(session, material, edited);
    reset();
    {
        int threshold = static_cast<int>(s.alphaTestThreshold);
        const bool changed = ImGui::DragInt(T("mat.m3.alpha_test"), &threshold, 0.5f, 0, 255);
        s.alphaTestThreshold = static_cast<u32>(std::clamp(threshold, 0, 255));
        ContinuousWrite(session, material, changed, edited);
        ImGui::SetItemTooltip("%s", T("mat.m3.alpha_test.tip"));
    }
    reset();
    {
        const bool changed =
            ImGui::DragFloat(T("mat.m3.depth_falloff"), &s.depthBlendFalloff, 0.01f, 0.0f, 100.0f, "%.3f");
        ContinuousWrite(session, material, changed, edited);
        ImGui::SetItemTooltip("%s", T("mat.m3.depth_falloff.tip"));
    }
    reset();
    {
        const bool changed =
            ImGui::DragFloat(T("mat.m3.parallax"), &s.parallaxHeight.initValue, 0.001f, -8.0f, 8.0f, "%.4f");
        ContinuousWrite(session, material, changed, edited);
        ImGui::SetItemTooltip("%s", T("mat.m3.parallax.tip"));
        KeyedBadge(Keyed(standard.parallaxHeight));
    }
    reset();

    const bool hdrOpen = ImGui::TreeNode(T("mat.m3.section.hdr"));
    ImGui::SetItemTooltip("%s", T("mat.m3.section.hdr.tip"));
    if (hdrOpen) {
        const auto multiplier = [&](const char* key, const char* tip, f32 native::M3Standard::*field, bool absent) {
            reset();
            ImGui::BeginDisabled(absent);
            const bool changed = ImGui::DragFloat(T(key), &(s.*field), 0.01f, 0.0f, 64.0f, "%.3f");
            ImGui::EndDisabled();
            ImGui::SetItemTooltip("%s", T(absent ? "mat.m3.hdr.heroes" : tip));
            ContinuousWrite(session, material, changed, edited);
        };
        // Heroes writes `MAT_` v19, which has no environment terms.
        const bool heroes = session.Profile() == wem::ProfileId::Heroes;
        multiplier("mat.m3.hdr.specular", "mat.m3.hdr.specular.tip", &native::M3Standard::hdrSpecularMultiplier,
                   false);
        multiplier("mat.m3.hdr.emissive", "mat.m3.hdr.emissive.tip", &native::M3Standard::hdrEmissiveMultiplier,
                   false);
        multiplier("mat.m3.hdr.env_constant", "mat.m3.hdr.env_constant.tip",
                   &native::M3Standard::hdrEnvironmentConstant, heroes);
        multiplier("mat.m3.hdr.env_diffuse", "mat.m3.hdr.env_diffuse.tip", &native::M3Standard::hdrEnvironmentDiffuse,
                   heroes);
        multiplier("mat.m3.hdr.env_specular", "mat.m3.hdr.env_specular.tip",
                   &native::M3Standard::hdrEnvironmentSpecular, heroes);
        ImGui::TreePop();
    }
    reset();

    if (ImGui::TreeNode(T("mat.m3.section.flags"))) {
        u32 word = static_cast<u32>(s.flags);
        bool changed = false;
        for (const Bit& bit : kMaterialBits)
            changed |= BitCheckbox(bit, word);
        if (HexWord(T("mat.field.raw_flags"), word)) {
            // The normal-blend bits stay as they were: their factors are not
            // the word's to make.
            word = (word & ~kNormalBlendBits) | (static_cast<u32>(standard.flags) & kNormalBlendBits);
            changed = true;
        }
        ImGui::SetItemTooltip("%s", T("mat.m3.raw_flags.tip"));
        if (changed) {
            s.flags = static_cast<native::M3MaterialFlag>(word);
            DiscreteWrite(session, material, edited);
        }
        ImGui::TreePop();
    }
    reset();

    if (ImGui::TreeNode(T("mat.m3.section.ops"))) {
        if (EnumCombo(T("mat.m3.op.layer"), s.layerBlendMode, kOpKeys, kOpTips, "mat.m3.op.layer.tip"))
            DiscreteWrite(session, material, edited);
        reset();
        if (EnumCombo(T("mat.m3.op.emissive1"), s.emissiveBlendMode1, kOpKeys, kOpTips, "mat.m3.op.emissive.tip"))
            DiscreteWrite(session, material, edited);
        reset();
        if (EnumCombo(T("mat.m3.op.emissive2"), s.emissiveBlendMode2, kOpKeys, kOpTips, "mat.m3.op.emissive.tip"))
            DiscreteWrite(session, material, edited);
        ImGui::TreePop();
    }
    reset();

    // Normal blending (`MAT_` v19+; below, bit 0x4 is not it): the two bits
    // are written with their factors, never alone (`SetM3NormalBlend`), since a
    // bit without them crashes the editor. Open where the material blends.
    const bool blendable = block.recordVersions.empty() || block.recordVersions.front() >= 19;
    if (blendable && ImGui::TreeNodeEx(T("mat.m3.section.normal_blend"), (static_cast<u32>(standard.flags) & 0x4u) != 0
                                                                            ? ImGuiTreeNodeFlags_DefaultOpen
                                                                            : 0)) {
        const u32 flags = static_cast<u32>(standard.flags);
        const u32 masks = (flags & 0x4u) == 0 ? 0u : (flags & 0x08000000u) == 0 ? 1u : 2u;
        bool first = masks >= 1;
        if (ImGui::Checkbox(T("mat.m3.normal_blend.enable"), &first)) {
            edit::SetM3NormalBlend(s, first ? 1u : 0u);
            DiscreteWrite(session, material, edited);
        }
        ImGui::SetItemTooltip("%s", T("mat.m3.normal_blend.tip"));
        reset();
        ImGui::BeginDisabled(masks == 0);
        bool second = masks >= 2;
        if (ImGui::Checkbox(T("mat.m3.normal_blend.second"), &second)) {
            edit::SetM3NormalBlend(s, second ? 2u : 1u);
            DiscreteWrite(session, material, edited);
        }
        ImGui::EndDisabled();
        ImGui::SetItemTooltip("%s", T("mat.m3.normal_blend.second.tip"));
        reset();
        for (u32 mask = 0; mask < masks && (mask + 1) * 4u <= standard.normalBlendFactors.size(); ++mask) {
            f32 factors[4];
            bool keyed = false;
            for (u32 c = 0; c < 4; ++c) {
                factors[c] = standard.normalBlendFactors[mask * 4u + c].initValue;
                keyed |= Keyed(standard.normalBlendFactors[mask * 4u + c]);
            }
            ImGui::PushID(static_cast<int>(mask));
            const bool changed = ImGui::DragFloat4(T(mask == 0 ? "mat.m3.normal_blend.mask1" : "mat.m3.normal_blend.mask2"),
                                                   factors, 0.01f, -4.0f, 4.0f, "%.2f");
            for (u32 c = 0; c < 4; ++c)
                s.normalBlendFactors[mask * 4u + c].initValue = factors[c];
            ContinuousWrite(session, material, changed, edited);
            ImGui::SetItemTooltip("%s", T("mat.m3.normal_blend.mask.tip"));
            KeyedBadge(keyed);
            ImGui::PopID();
            reset();
        }
        ImGui::TreePop();
    }
    BuildM3LayerList(session, material, block);
}

void MaterialPanel::BuildM3KindForm(edit::EditSession& session, u32 material, const native::M3Material& block) {
    native::M3Material edited = block;
    const auto reset = [&] { edited = block; };
    // A float field over an animated value, written as it is dragged.
    const auto animated = [&](const char* key, const char* tip, native::M3AnimRef<f32>& ref, bool keyed, f32 speed,
                              f32 lowest, f32 highest) {
        const bool changed = ImGui::DragFloat(T(key), &ref.initValue, speed, lowest, highest, "%.3f");
        ContinuousWrite(session, material, changed, edited);
        ImGui::SetItemTooltip("%s", T(tip));
        KeyedBadge(keyed);
        reset();
    };
    const auto threshold = [&](const char* tip, u32& value) {
        int at = static_cast<int>(value);
        const bool changed = ImGui::DragInt(T("mat.m3.alpha_test"), &at, 0.5f, 0, 255);
        value = static_cast<u32>(std::clamp(at, 0, 255));
        ContinuousWrite(session, material, changed, edited);
        ImGui::SetItemTooltip("%s", T(tip));
        reset();
    };
    // Cast Shadows is the exporter's 0x20 the other way round.
    const auto shadows = [&](u32 word, const auto& write) {
        bool cast = (word & kNoShadowCast) == 0;
        if (ImGui::Checkbox(T("mat.m3.cast_shadows"), &cast)) {
            write(cast ? word & ~kNoShadowCast : word | kNoShadowCast);
            DiscreteWrite(session, material, edited);
        }
        ImGui::SetItemTooltip("%s", T("mat.m3.cast_shadows.tip"));
        reset();
    };
    const auto vector3 = [&](const char* key, const char* tip, native::M3AnimRef<Vector3f>& ref, bool keyed,
                             f32 speed, f32 scale) {
        f32 v[3] = {ref.initValue.x / scale, ref.initValue.y / scale, ref.initValue.z / scale};
        const bool changed = ImGui::DragFloat3(T(key), v, speed, -10000.0f, 10000.0f, "%.3f");
        if (changed)
            ref.initValue = Vector3f(v[0] * scale, v[1] * scale, v[2] * scale);
        ContinuousWrite(session, material, changed, edited);
        ImGui::SetItemTooltip("%s", T(tip));
        KeyedBadge(keyed);
        reset();
    };

    if (const auto* was = std::get_if<native::M3Displacement>(&block.body)) {
        auto& dis = std::get<native::M3Displacement>(edited.body);
        int priority = static_cast<int>(was->priority);
        const bool changed = ImGui::DragInt(T("mat.m3.priority"), &priority, 0.2f, 0, 1 << 20);
        dis.priority = static_cast<u32>(std::max(priority, 0));
        ContinuousWrite(session, material, changed, edited);
        ImGui::SetItemTooltip("%s", T("mat.m3.priority.tip"));
        reset();
        animated("mat.m3.dis.strength", "mat.m3.dis.strength.tip", std::get<native::M3Displacement>(edited.body).strength,
                 Keyed(was->strength), 0.01f, -1000.0f, 1000.0f);
    } else if (const auto* was = std::get_if<native::M3Volume>(&block.body)) {
        if (EnumCombo(T("mat.field.filter_mode"), std::get<native::M3Volume>(edited.body).blendMode, kVolumeBlendKeys,
                      kVolumeBlendTips, "mat.m3.volume.blend.tip"))
            DiscreteWrite(session, material, edited);
        reset();
        if (EnumCombo(T("mat.m3.falloff_type"), std::get<native::M3Volume>(edited.body).falloffType, kFalloffKeys,
                      kFalloffTips, "mat.m3.falloff_type.tip"))
            DiscreteWrite(session, material, edited);
        reset();
        animated("mat.m3.volume.density", "mat.m3.volume.density.tip", std::get<native::M3Volume>(edited.body).density,
                 Keyed(was->density), 0.01f, 0.0f, 1000.0f);
        threshold("mat.m3.volume.alpha_test.tip", std::get<native::M3Volume>(edited.body).alphaThreshold);
        shadows(was->flags, [&](u32 word) { std::get<native::M3Volume>(edited.body).flags = word; });
        Note("mat.m3.note.volume");
    } else if (const auto* was = std::get_if<native::M3VolumeNoise>(&block.body)) {
        const auto body = [&]() -> native::M3VolumeNoise& { return std::get<native::M3VolumeNoise>(edited.body); };
        // The Art Tools lock it to Linear.
        ImGui::LabelText(T("mat.m3.falloff_type"), "%s",
                         T(was->falloffType == native::M3VolumeFalloffType::Exponential ? "mat.m3.falloff.exponential"
                                                                                       : "mat.m3.falloff.linear"));
        ImGui::SetItemTooltip("%s", T("mat.m3.noise.falloff_type.tip"));
        animated("mat.m3.volume.density", "mat.m3.noise.density.tip", body().density, Keyed(was->density), 0.01f, 0.0f,
                 1000.0f);
        animated("mat.m3.noise.falloff", "mat.m3.noise.falloff.tip", body().falloff, Keyed(was->falloff), 0.01f, 0.0f,
                 100.0f);
        animated("mat.m3.noise.near_plane", "mat.m3.noise.near_plane.tip", body().nearPlane, Keyed(was->nearPlane),
                 0.01f, 0.0f, 1000.0f);
        threshold("mat.m3.noise.alpha_test.tip", body().alphaThreshold);
        // Both noise maps read the one frequency and amplitude, as the
        // exporter writes them.
        const bool noisy = was->noiseMap1 || was->noiseMap2;
        ImGui::BeginDisabled(!noisy);
        const auto noise = [&](const char* key, const char* tip, f32 native::M3TextureLayer::*field) {
            const std::optional<native::M3TextureLayer>& first = was->noiseMap1 ? was->noiseMap1 : was->noiseMap2;
            f32 value = first ? (*first).*field : 0.0f;
            const bool changed = ImGui::DragFloat(T(key), &value, 0.005f, 0.0f, 1.0f, "%.3f");
            for (std::optional<native::M3TextureLayer>* map : {&body().noiseMap1, &body().noiseMap2})
                if (*map)
                    (**map).*field = std::clamp(value, 0.0f, 1.0f);
            ContinuousWrite(session, material, changed, edited);
            ImGui::SetItemTooltip("%s", T(tip));
            reset();
        };
        noise("mat.m3.noise.frequency", "mat.m3.noise.frequency.tip", &native::M3TextureLayer::noiseFrequency);
        noise("mat.m3.noise.amplitude", "mat.m3.noise.amplitude.tip", &native::M3TextureLayer::noiseAmplitude);
        ImGui::EndDisabled();
        vector3("mat.m3.noise.translation", "mat.m3.noise.translation.tip", body().position, Keyed(was->position),
                0.01f, 1.0f);
        vector3("mat.m3.noise.rotation", "mat.m3.noise.rotation.tip", body().rotation, Keyed(was->rotation), 0.5f,
                kRadians);
        vector3("mat.m3.noise.scale", "mat.m3.noise.scale.tip", body().scale, Keyed(was->scale), 0.01f, 1.0f);
        vector3("mat.m3.noise.scroll", "mat.m3.noise.scroll.tip", body().scrollRate, Keyed(was->scrollRate), 0.005f,
                1.0f);
        bool before = was->drawTransparency == native::M3VolumeNoiseCameraMode::Outside;
        if (ImGui::Checkbox(T("mat.m3.noise.draw_before"), &before)) {
            body().drawTransparency =
                before ? native::M3VolumeNoiseCameraMode::Outside : native::M3VolumeNoiseCameraMode::Inside;
            DiscreteWrite(session, material, edited);
        }
        ImGui::SetItemTooltip("%s", T("mat.m3.noise.draw_before.tip"));
        reset();
        shadows(static_cast<u32>(was->flags),
                [&](u32 word) { body().flags = static_cast<native::M3VolumeNoiseMaterialFlag>(word); });
        Note("mat.m3.note.volume_noise");
    } else if (const auto* was = std::get_if<native::M3Creep>(&block.body)) {
        bool low = was->creepLow != 0;
        if (ImGui::Checkbox(T("mat.m3.creep.low"), &low)) {
            std::get<native::M3Creep>(edited.body).creepLow = low ? 1u : 0u;
            DiscreteWrite(session, material, edited);
        }
        ImGui::SetItemTooltip("%s", T("mat.m3.creep.low.tip"));
        reset();
        Note("mat.m3.note.creep");
    } else if (std::holds_alternative<native::M3Terrain>(block.body)) {
        Note("mat.m3.note.terrain");
    } else if (std::holds_alternative<native::M3Stb>(block.body)) {
        Note("mat.m3.note.splat_bake");
    } else if (const auto* was = std::get_if<native::M3Reflection>(&block.body)) {
        const auto body = [&]() -> native::M3Reflection& { return std::get<native::M3Reflection>(edited.body); };
        const u32 flags = static_cast<u32>(was->flags);
        const auto bit = [&](const Bit& b) {
            u32 word = flags;
            if (BitCheckbox(b, word)) {
                body().flags = static_cast<native::M3ReflectionMaterialFlag>(word);
                DiscreteWrite(session, material, edited);
            }
            reset();
        };
        animated("mat.m3.ref.strength", "mat.m3.ref.strength.tip", body().reflectionStrength,
                 Keyed(was->reflectionStrength), 0.01f, -1000.0f, 1000.0f);
        animated("mat.m3.ref.offset", "mat.m3.ref.offset.tip", body().reflectionOffset, Keyed(was->reflectionOffset),
                 0.01f, -1000.0f, 1000.0f);
        bit(kReflectionBits[0]);
        bit(kReflectionBits[1]);
        ImGui::Indent();
        ImGui::BeginDisabled((flags & kReflectionBits[1].mask) == 0);
        animated("mat.m3.ref.displacement_strength", "mat.m3.ref.displacement_strength.tip",
                 body().displacementStrength, Keyed(was->displacementStrength), 0.01f, -1000.0f, 1000.0f);
        ImGui::EndDisabled();
        ImGui::Unindent();
        bit(kReflectionBits[2]);
        ImGui::Indent();
        ImGui::BeginDisabled((flags & kReflectionBits[2].mask) == 0);
        animated("mat.m3.ref.blur_angle", "mat.m3.ref.blur_angle.tip", body().blurAngle, Keyed(was->blurAngle), 0.05f,
                 0.1f, 89.99f);
        animated("mat.m3.ref.blur_distance", "mat.m3.ref.blur_distance.tip", body().blurDistanceMax,
                 Keyed(was->blurDistanceMax), 0.01f, 0.0f, 10.0f);
        bit(kReflectionBits[3]);
        ImGui::EndDisabled();
        ImGui::Unindent();
        bit(kReflectionBits[4]);
        Note("mat.m3.note.reflection");
    } else if (const auto* was = std::get_if<native::M3LensFlare>(&block.body)) {
        const auto body = [&]() -> native::M3LensFlare& { return std::get<native::M3LensFlare>(edited.body); };
        // The atlas's grid, a cell per frame; the Art Tools allow 1 to 8 each way.
        const auto frames = [&](const char* key, const char* tip, u32& value) {
            int at = static_cast<int>(value);
            const bool changed = ImGui::DragInt(T(key), &at, 0.05f, 1, 8);
            value = static_cast<u32>(std::clamp(at, 1, 8));
            ContinuousWrite(session, material, changed, edited);
            ImGui::SetItemTooltip("%s", T(tip));
            reset();
        };
        frames("mat.m3.flare.frames_x", "mat.m3.flare.frames_x.tip", body().columns);
        frames("mat.m3.flare.frames_y", "mat.m3.flare.frames_y.tip", body().rows);
        {
            const bool changed = ImGui::DragFloat(T("mat.m3.flare.distance_fade"), &body().distanceFade, 1.0f, 0.0f,
                                                  100000.0f, "%.2f");
            ContinuousWrite(session, material, changed, edited);
            ImGui::SetItemTooltip("%s", T("mat.m3.flare.distance_fade.tip"));
            reset();
        }
        animated("mat.m3.flare.hdr_scale", "mat.m3.flare.hdr_scale.tip", body().hdrScale, Keyed(was->hdrScale),
                 0.01f, 0.0f, 100.0f);
        // Dirty Lens: the mask slot holds a texture. Off, the exporter keeps
        // the slot's layer and leaves its texture out.
        {
            const wem::Document& document = session.Document();
            const bool dirty = was->maskMap && !was->maskMap->texturePath.empty();
            bool on = dirty;
            ImGui::BeginDisabled(!dirty && document.textures.empty());
            if (ImGui::Checkbox(T("mat.m3.flare.dirty_lens"), &on)) {
                if (on) {
                    const u32 selected = session.MaterialPicks().texture;
                    body().maskMap = edit::FreshM3Layer(document, session.ModelIndex(), session.Profile(),
                                                        selected < document.textures.size() ? selected : 0u);
                    body().maskMap->colorType = native::M3ColorChannelSelect::RGBA;
                    m3Slot_ = 1;
                } else {
                    body().maskMap.reset();
                }
                DiscreteWrite(session, material, edited);
            }
            ImGui::EndDisabled();
            ImGui::SetItemTooltip("%s", T(!dirty && document.textures.empty() ? "mat.new.no_texture"
                                                                              : "mat.m3.flare.dirty_lens.tip"));
            reset();
        }
        const bool tracksOpen = ImGui::TreeNode(T("mat.m3.flare.section.tracks"));
        ImGui::SetItemTooltip("%s", T("mat.m3.flare.section.tracks.tip"));
        if (tracksOpen) {
            animated("mat.m3.flare.intensity", "mat.m3.flare.intensity.tip", body().intensity, Keyed(was->intensity),
                     0.01f, 0.0f, 100.0f);
            {
                f32 rgba[4];
                ToRgba(was->color.initValue, rgba);
                const bool changed = ImGui::ColorEdit4(T("mat.m3.flare.colour_tint"), rgba);
                body().color.initValue = FromRgba(rgba);
                ContinuousWrite(session, material, changed, edited);
                ImGui::SetItemTooltip("%s", T("mat.m3.flare.colour_tint.tip"));
                KeyedBadge(Keyed(was->color));
                reset();
            }
            animated("mat.m3.flare.size_scale", "mat.m3.flare.size_scale.tip", body().size, Keyed(was->size), 0.01f,
                     0.0f, 100.0f);
            {
                // The Art Tools write it empty; 89 shipped flares with no
                // sprites name one instead.
                char name[128];
                std::snprintf(name, sizeof(name), "%s", was->libName.c_str());
                if (ImGui::InputText(T("mat.m3.flare.library"), name, sizeof(name),
                                     ImGuiInputTextFlags_EnterReturnsTrue)) {
                    body().libName = name;
                    DiscreteWrite(session, material, edited);
                }
                ImGui::SetItemTooltip("%s", T("mat.m3.flare.library.tip"));
                reset();
            }
            ImGui::TreePop();
        }
        BuildM3FlareSprites(session, material, block);
        Note("mat.m3.note.lens_flare");
    }
    BuildM3LayerList(session, material, block);
}

void MaterialPanel::BuildM3FlareSprites(edit::EditSession& session, u32 material, const native::M3Material& block) {
    const native::M3LensFlare& flare = std::get<native::M3LensFlare>(block.body);
    native::M3Material edited = block;
    const auto reset = [&] { edited = block; };
    const u32 count = static_cast<u32>(flare.subFlares.size());
    ImGui::SeparatorText(T("mat.m3.flare.sprites"));
    ImGui::SetItemTooltip("%s", T("mat.m3.flare.sprites.tip"));
    // The rollup's eight groups. The file holds the enabled sprites alone, so
    // the next group past them is the one that switches on.
    for (u32 k = 0; k < std::max(count, edit::kM3FlareSprites); ++k) {
        ImGui::PushID(static_cast<int>(k));
        const bool enabled = k < count;
        auto& sprites = std::get<native::M3LensFlare>(edited.body).subFlares;
        bool on = enabled;
        ImGui::BeginDisabled(k > count);
        if (ImGui::Checkbox("##on", &on)) {
            if (on)
                sprites.push_back(edit::NewM3FlareSprite());
            else
                sprites.erase(sprites.begin() + k);
            DiscreteWrite(session, material, edited);
        }
        ImGui::EndDisabled();
        ImGui::SetItemTooltip("%s", T("mat.m3.flare.sprite.enable.tip"));
        reset();
        ImGui::SameLine();
        char title[64];
        std::snprintf(title, sizeof(title), T("mat.m3.flare.sprite"), static_cast<int>(k + 1));
        if (!enabled) {
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("%s", title);
            ImGui::PopID();
            continue;
        }
        if (!ImGui::TreeNodeEx("##sprite", ImGuiTreeNodeFlags_DefaultOpen, "%s", title)) {
            ImGui::PopID();
            continue;
        }
        const native::M3SubFlare& was = flare.subFlares[k];
        const auto sprite = [&]() -> native::M3SubFlare& {
            return std::get<native::M3LensFlare>(edited.body).subFlares[k];
        };
        // Each field writes its own words alone, so one read back from a
        // derived pair (a fade, the offset) leaves the others as they were.
        {
            int frame = static_cast<int>(was.index);
            const bool changed = ImGui::DragInt(T("mat.m3.flare.frame"), &frame, 0.1f, 0, 128);
            sprite().index = static_cast<u32>(std::clamp(frame, 0, 128));
            ContinuousWrite(session, material, changed, edited);
            ImGui::SetItemTooltip("%s", T("mat.m3.flare.frame.tip"));
            reset();
        }
        {
            const bool changed =
                ImGui::DragFloat(T("mat.m3.flare.position"), &sprite().position, 0.01f, -5.0f, 5.0f, "%.3f");
            ContinuousWrite(session, material, changed, edited);
            ImGui::SetItemTooltip("%s", T("mat.m3.flare.position.tip"));
            reset();
        }
        {
            f32 rgba[4];
            ToRgba(was.colorAlpha, rgba);
            const bool changed = ImGui::ColorEdit3(T("mat.m3.flare.colour"), rgba);
            sprite().colorAlpha = FromRgba(rgba);
            ContinuousWrite(session, material, changed, edited);
            ImGui::SetItemTooltip("%s", T("mat.m3.flare.colour.tip"));
            reset();
        }
        {
            f32 alpha = was.colorAlpha.a / 255.0f;
            const bool changed = ImGui::DragFloat(T("mat.field.alpha"), &alpha, 0.005f, 0.0f, 1.0f, "%.3f");
            sprite().colorAlpha.a = static_cast<u8>(std::clamp(alpha, 0.0f, 1.0f) * 255.0f + 0.5f);
            ContinuousWrite(session, material, changed, edited);
            ImGui::SetItemTooltip("%s", T("mat.m3.flare.alpha.tip"));
            reset();
        }
        const auto pair = [&](const char* key, const char* tip, Vector2f native::M3SubFlare::*field) {
            f32 v[2] = {(was.*field).x, (was.*field).y};
            const bool changed = ImGui::DragFloat2(T(key), v, 0.5f, 0.0f, 4000.0f, "%.1f");
            sprite().*field = Vector2f(v[0], v[1]);
            ContinuousWrite(session, material, changed, edited);
            ImGui::SetItemTooltip("%s", T(tip));
            reset();
        };
        pair("mat.m3.flare.size", "mat.m3.flare.size.tip", &native::M3SubFlare::sizeXY);
        pair("mat.m3.flare.scale", "mat.m3.flare.scale.tip", &native::M3SubFlare::scaleXY);
        {
            bool facing = was.faceCenter != 0;
            if (ImGui::Checkbox(T("mat.m3.flare.face_center"), &facing)) {
                sprite().faceCenter = facing ? 1u : 0u;
                DiscreteWrite(session, material, edited);
            }
            ImGui::SetItemTooltip("%s", T("mat.m3.flare.face_center.tip"));
            reset();
        }
        const auto fade = [&](const char* key, const char* tip, Vector2f native::M3SubFlare::*field) {
            const Vector2f shown = edit::M3FlareFade(was.*field);
            f32 v[2] = {shown.x, shown.y};
            const bool changed = ImGui::DragFloat2(T(key), v, 0.005f, 0.0f, 1.0f, "%.3f");
            if (changed)
                sprite().*field = edit::M3FlareFadeRate(Vector2f(v[0], v[1]));
            ContinuousWrite(session, material, changed, edited);
            ImGui::SetItemTooltip("%s", T(tip));
            reset();
        };
        fade("mat.m3.flare.fade_in", "mat.m3.flare.fade_in.tip", &native::M3SubFlare::fadeIn);
        fade("mat.m3.flare.fade_out", "mat.m3.flare.fade_out.tip", &native::M3SubFlare::fadeOut);
        {
            const Vector2f shown = edit::M3FlareOffset(was.offset);
            f32 angle = shown.x;
            bool changed = ImGui::DragFloat(T("mat.m3.flare.offset_angle"), &angle, 0.5f, 0.0f, 360.0f, "%.1f");
            ImGui::SetItemTooltip("%s", T("mat.m3.flare.offset_angle.tip"));
            if (changed)
                sprite().offset = edit::M3FlareOffsetVector(Vector2f(angle, shown.y));
            ContinuousWrite(session, material, changed, edited);
            reset();
            f32 distance = shown.y;
            changed = ImGui::DragFloat(T("mat.m3.flare.offset_distance"), &distance, 0.01f, 0.0f, 10.0f, "%.3f");
            ImGui::SetItemTooltip("%s", T("mat.m3.flare.offset_distance.tip"));
            if (changed)
                sprite().offset = edit::M3FlareOffsetVector(Vector2f(shown.x, distance));
            ContinuousWrite(session, material, changed, edited);
            reset();
        }
        ImGui::TreePop();
        ImGui::PopID();
    }
}

void MaterialPanel::BuildM3LayerList(edit::EditSession& session, u32 material, const native::M3Material& block) {
    const wem::Document& document = session.Document();
    const std::span<const edit::M3SlotInfo> slots = edit::M3SlotsOf(block);
    if (slots.empty())
        return;
    native::M3Material edited = block;
    ImGui::SeparatorText(T("mat.section.layers"));
    m3Slot_ = std::min<u32>(m3Slot_, static_cast<u32>(slots.size()) - 1u);
    for (u32 i = 0; i < slots.size(); ++i) {
        const std::optional<native::M3TextureLayer>& layer = *edit::M3LayerAt(block, i);
        char row[32];
        std::snprintf(row, sizeof(row), "##m3slot%u", i);
        if (ImGui::Selectable(row, m3Slot_ == i, ImGuiSelectableFlags_AllowOverlap, ImVec2(0.0f, kLayerThumb)))
            m3Slot_ = i;
        ImGui::SetItemTooltip("%s", T(slots[i].tip));
        const ImVec2 at = ImGui::GetItemRectMin();
        ImGui::SameLine(0.0f, 0.0f);
        ImGui::SetCursorScreenPos(at);
        if (layer) {
            DrawTextureThumbnail(document, TextureNamed(document, layer->texturePath), at.x, at.y, kLayerThumb);
            ImGui::Dummy(ImVec2(kLayerThumb, kLayerThumb));
            ImGui::SameLine();
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(T(slots[i].key));
            ImGui::SameLine();
            ImGui::TextDisabled("%s", layer->texturePath.c_str());
        } else {
            ImGui::Dummy(ImVec2(kLayerThumb, kLayerThumb));
            ImGui::SameLine();
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("%s  %s", T(slots[i].key), T("mat.m3.slot.empty"));
        }
    }

    std::optional<native::M3TextureLayer>& picked = *edit::M3LayerAt(edited, m3Slot_);
    if (!picked) {
        // A Standard's slot is filled over its diffuse's texture, as the
        // export makes a fresh layer; another kind's over the texture the
        // Textures tab has selected. Either falls back to the first.
        const bool standard = std::holds_alternative<native::M3Standard>(block.body);
        const u32 selected = session.MaterialPicks().texture;
        const auto& first = *edit::M3LayerAt(block, 0);
        u32 texture = !standard && selected < document.textures.size() ? selected
                      : first ? TextureNamed(document, first->texturePath)
                              : 0u;
        texture = texture < document.textures.size() ? texture : 0u;
        ImGui::BeginDisabled(document.textures.empty());
        if (ImGui::SmallButton(T("mat.m3.slot.fill"))) {
            picked = edit::FreshM3Layer(document, session.ModelIndex(), session.Profile(), texture);
            picked->colorType = slots[m3Slot_].channels;
            picked->uvMapping = slots[m3Slot_].mapping;
            DiscreteWrite(session, material, edited);
        }
        ImGui::EndDisabled();
        ImGui::SetItemTooltip("%s", T(document.textures.empty() ? "mat.new.no_texture"
                                      : standard                 ? "mat.m3.slot.fill.tip"
                                                                 : "mat.m3.slot.fill.kind.tip"));
        return;
    }
    if (ImGui::SmallButton(T("mat.m3.slot.clear"))) {
        picked.reset();
        DiscreteWrite(session, material, edited);
        return;
    }
    ImGui::SetItemTooltip("%s", T("mat.m3.slot.clear.tip"));
    BuildM3LayerForm(session, material, block);
}

void MaterialPanel::BuildM3LayerForm(edit::EditSession& session, u32 material, const native::M3Material& block) {
    const wem::Document& document = session.Document();
    const edit::M3SlotInfo& info = edit::M3SlotsOf(block)[m3Slot_];
    native::M3Material edited = block;
    const auto layerOf = [&]() -> native::M3TextureLayer& { return **edit::M3LayerAt(edited, m3Slot_); };
    const native::M3TextureLayer& layer = **edit::M3LayerAt(block, m3Slot_);
    const auto reset = [&] { edited = block; };
    ImGui::PushID("m3layer");
    if (shotScrollToLayer_)
        ImGui::SetScrollHereY(0.0f);
    ImGui::SeparatorText(T(info.key));

    u32 texture = TextureNamed(document, layer.texturePath);
    if (TexturePicker(T("mat.section.texture"), document, texture) && texture < document.textures.size()) {
        layerOf().texturePath = document.textures[texture].path;
        DiscreteWrite(session, material, edited);
    }
    ImGui::SetItemTooltip("%s", T("mat.m3.layer.texture.tip"));
    reset();
    if (info.pathOnly) {
        // A splat terrain bake's maps are read for their path alone.
        Note("mat.m3.layer.path_only");
        ImGui::PopID();
        return;
    }
    if (EnumCombo(T("mat.m3.layer.uv_mapping"), layerOf().uvMapping, kUvKeys, kUvTips, "mat.m3.layer.uv_mapping.tip"))
        DiscreteWrite(session, material, edited);
    reset();
    if (EnumCombo(T("mat.m3.layer.channels"), layerOf().colorType, kChannelKeys, kChannelTips,
                  "mat.m3.layer.channels.tip"))
        DiscreteWrite(session, material, edited);
    reset();
    {
        const bool changed =
            ImGui::DragFloat(T("mat.field.alpha"), &layerOf().mapAlpha.initValue, 0.01f, 0.0f, 1.0f, "%.3f");
        ContinuousWrite(session, material, changed, edited);
        ImGui::SetItemTooltip("%s", T("mat.m3.layer.alpha.tip"));
        KeyedBadge(Keyed(layer.mapAlpha));
    }
    reset();
    {
        f32 rgba[4];
        ToRgba(layer.color.initValue, rgba);
        const bool changed = ImGui::ColorEdit4(T("mat.m3.layer.colour"), rgba);
        layerOf().color.initValue = FromRgba(rgba);
        ContinuousWrite(session, material, changed, edited);
        ImGui::SetItemTooltip("%s", T("mat.m3.layer.colour.tip"));
        KeyedBadge(Keyed(layer.color));
    }
    reset();
    {
        const bool changed = ImGui::DragFloat(T("mat.m3.layer.rgb_multiply"), &layerOf().rgbMultiply.initValue,
                                              0.01f, 0.0f, 16.0f, "%.3f");
        ContinuousWrite(session, material, changed, edited);
        ImGui::SetItemTooltip("%s", T("mat.m3.layer.rgb_multiply.tip"));
        KeyedBadge(Keyed(layer.rgbMultiply));
    }
    reset();
    {
        const bool changed = ImGui::DragFloat(T("mat.m3.layer.rgb_add"), &layerOf().rgbAdd.initValue, 0.01f,
                                              -16.0f, 16.0f, "%.3f");
        ContinuousWrite(session, material, changed, edited);
        ImGui::SetItemTooltip("%s", T("mat.m3.layer.rgb_add.tip"));
        KeyedBadge(Keyed(layer.rgbAdd));
    }
    reset();
    {
        f32 offset[2] = {layer.uvOffset.initValue.x, layer.uvOffset.initValue.y};
        const bool changed = ImGui::DragFloat2(T("mat.m3.layer.offset"), offset, 0.005f, -64.0f, 64.0f, "%.3f");
        layerOf().uvOffset.initValue = Vector2f(offset[0], offset[1]);
        ContinuousWrite(session, material, changed, edited);
        ImGui::SetItemTooltip("%s", T("mat.m3.layer.offset.tip"));
        KeyedBadge(Keyed(layer.uvOffset));
    }
    reset();
    {
        // U, V and W as the Art Tools turn them (W spins the image about its UV
        // middle). Only the angle dragged is written back: the others keep their bits.
        const Vector3f& was = layer.uvAngle.initValue;
        const f32 shown[3] = {was.x / kRadians, was.y / kRadians, was.z / kRadians};
        f32 degrees[3] = {shown[0], shown[1], shown[2]};
        const bool changed = ImGui::DragFloat3(T("mat.m3.layer.angle_uvw"), degrees, 0.5f, -360.0f, 360.0f, "%.1f");
        Vector3f& angle = layerOf().uvAngle.initValue;
        f32* const axes[3] = {&angle.x, &angle.y, &angle.z};
        for (int i = 0; i < 3; ++i)
            if (degrees[i] != shown[i])
                *axes[i] = degrees[i] * kRadians;
        ContinuousWrite(session, material, changed, edited);
        ImGui::SetItemTooltip("%s", T("mat.m3.layer.angle_uvw.tip"));
        KeyedBadge(Keyed(layer.uvAngle));
    }
    reset();
    {
        f32 tiling[2] = {layer.uvTiling.initValue.x, layer.uvTiling.initValue.y};
        const bool changed = ImGui::DragFloat2(T("mat.m3.layer.tiling"), tiling, 0.01f, -64.0f, 64.0f, "%.3f");
        layerOf().uvTiling.initValue = Vector2f(tiling[0], tiling[1]);
        ContinuousWrite(session, material, changed, edited);
        ImGui::SetItemTooltip("%s", T("mat.m3.layer.tiling.tip"));
        KeyedBadge(Keyed(layer.uvTiling));
    }
    reset();
    {
        int cells[2] = {static_cast<int>(layer.flipbookRows), static_cast<int>(layer.flipbookColumns)};
        const bool changed = ImGui::DragInt2(T("mat.m3.layer.flipbook"), cells, 0.1f, 0, 64);
        layerOf().flipbookRows = static_cast<u32>(std::max(cells[0], 0));
        layerOf().flipbookColumns = static_cast<u32>(std::max(cells[1], 0));
        ContinuousWrite(session, material, changed, edited);
        ImGui::SetItemTooltip("%s", T("mat.m3.layer.flipbook.tip"));
    }
    reset();
    {
        // 0xFFFF is what the exporter writes under keys: the frame is theirs,
        // or the particle's.
        int frame = layer.currentFrame.initValue == kNoFrame ? -1 : static_cast<int>(layer.currentFrame.initValue);
        const int last = std::max(static_cast<int>(layer.flipbookRows * layer.flipbookColumns) - 1, 0);
        const bool changed = ImGui::DragInt(T("mat.m3.layer.current_frame"), &frame, 0.1f, -1, last);
        frame = std::clamp(frame, -1, 0xFFFE);
        layerOf().currentFrame.initValue = frame < 0 ? kNoFrame : static_cast<u16>(frame);
        ContinuousWrite(session, material, changed, edited);
        ImGui::SetItemTooltip("%s", T("mat.m3.layer.current_frame.tip"));
        KeyedBadge(Keyed(layer.currentFrame));
    }
    reset();
    {
        int channel = static_cast<i32>(layer.textureSource);
        const bool changed = ImGui::InputInt(T("mat.m3.layer.rtt"), &channel);
        ImGui::SetItemTooltip("%s", T("mat.m3.layer.rtt.tip"));
        if (changed) {
            layerOf().textureSource = static_cast<u32>(std::clamp(channel, -1, 15));
            DiscreteWrite(session, material, edited);
        }
    }
    reset();

    // Tri-planar mapping's own offset and scale; any other mapping ignores them.
    const u32 mapping = static_cast<u32>(layer.uvMapping);
    if (mapping >= static_cast<u32>(native::M3UVMappingMode::TriPlanarLocal) &&
        mapping <= static_cast<u32>(native::M3UVMappingMode::TriPlanarWorldLocalZ) &&
        ImGui::TreeNodeEx(T("mat.m3.section.triplanar"), ImGuiTreeNodeFlags_DefaultOpen)) {
        const auto vector3 = [&](const char* key, const char* tip,
                                 native::M3AnimRef<Vector3f> native::M3TextureLayer::*field, f32 speed) {
            reset();
            const Vector3f& was = (layer.*field).initValue;
            f32 v[3] = {was.x, was.y, was.z};
            const bool changed = ImGui::DragFloat3(T(key), v, speed, -1000.0f, 1000.0f, "%.3f");
            (layerOf().*field).initValue = Vector3f(v[0], v[1], v[2]);
            ContinuousWrite(session, material, changed, edited);
            ImGui::SetItemTooltip("%s", T(tip));
            KeyedBadge(Keyed(layer.*field));
        };
        vector3("mat.m3.layer.triplanar_offset", "mat.m3.layer.triplanar_offset.tip",
                &native::M3TextureLayer::triplanarOffset, 0.05f);
        vector3("mat.m3.layer.triplanar_scale", "mat.m3.layer.triplanar_scale.tip",
                &native::M3TextureLayer::triplanarScale, 0.001f);
        ImGui::TreePop();
    }
    reset();

    BuildM3FresnelForm(session, material, block);
    reset();

    // Video (an `.ogv`): the Art Tools' AVI rollup, offered on a video layer.
    if ((static_cast<u32>(layer.flags) & 0x200u) != 0 &&
        ImGui::TreeNodeEx(T("mat.m3.section.video"), ImGuiTreeNodeFlags_DefaultOpen)) {
        const auto toggle = [&](const char* key, const char* tip, native::M3AnimRef<u32> native::M3TextureLayer::*field) {
            reset();
            bool on = (layer.*field).initValue != 0;
            if (ImGui::Checkbox(T(key), &on)) {
                (layerOf().*field).initValue = on ? 1u : 0u;
                DiscreteWrite(session, material, edited);
            }
            ImGui::SetItemTooltip("%s", T(tip));
            KeyedBadge(Keyed(layer.*field));
        };
        toggle("mat.m3.video.play", "mat.m3.video.play.tip", &native::M3TextureLayer::aviPlay);
        toggle("mat.m3.video.restart", "mat.m3.video.restart.tip", &native::M3TextureLayer::aviRestart);
        reset();
        bool sync = layer.aviSync != 0;
        if (ImGui::Checkbox(T("mat.m3.video.sync"), &sync)) {
            layerOf().aviSync = sync ? 1u : 0u;
            DiscreteWrite(session, material, edited);
        }
        ImGui::SetItemTooltip("%s", T("mat.m3.video.sync.tip"));
        const auto number = [&](const char* key, const char* tip, u32 native::M3TextureLayer::*field, int least) {
            reset();
            int value = static_cast<i32>(layer.*field);
            if (ImGui::InputInt(T(key), &value)) {
                layerOf().*field = static_cast<u32>(std::max(value, least));
                DiscreteWrite(session, material, edited);
            }
            ImGui::SetItemTooltip("%s", T(tip));
        };
        number("mat.m3.video.framerate", "mat.m3.video.framerate.tip", &native::M3TextureLayer::aviFrameRate, 1);
        number("mat.m3.video.start", "mat.m3.video.start.tip", &native::M3TextureLayer::aviStart, 0);
        number("mat.m3.video.stop", "mat.m3.video.stop.tip", &native::M3TextureLayer::aviStop, -1);
        reset();
        if (EnumCombo(T("mat.m3.video.loop"), layerOf().aviLoop, kVideoLoopKeys, {}, "mat.m3.video.loop.tip"))
            DiscreteWrite(session, material, edited);
        ImGui::TreePop();
    }
    reset();

    if (ImGui::TreeNode(T("mat.m3.layer.flags"))) {
        u32 word = static_cast<u32>(layer.flags);
        bool changed = false;
        for (const Bit& bit : kLayerBits)
            changed |= BitCheckbox(bit, word);
        changed |= HexWord(T("mat.field.raw_flags"), word);
        ImGui::SetItemTooltip("%s", T("mat.m3.raw_flags.tip"));
        if (changed) {
            layerOf().flags = static_cast<native::M3TextureLayerFlag>(word);
            DiscreteWrite(session, material, edited);
        }
        ImGui::TreePop();
    }
    ImGui::PopID();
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
    const auto write = [&](const edit::M3Fresnel& f, bool changed, bool continuous) {
        edited = block;
        if (changed)
            edit::WriteM3Fresnel(f, **edit::M3LayerAt(edited, m3Slot_));
        if (continuous)
            ContinuousWrite(session, material, changed, edited);
        else if (changed)
            DiscreteWrite(session, material, edited);
    };
    using Mode = edit::M3Fresnel::Mode;
    edit::M3Fresnel f = shown;
    {
        u32 mode = static_cast<u32>(f.mode);
        const bool picked = EnumCombo(T("mat.m3.fresnel.mode"), mode, kFresnelModeKeys, kFresnelModeTips);
        f.mode = static_cast<Mode>(mode);
        write(f, picked, false);
    }
    const bool constant = shown.mode == Mode::ConstantStandard || shown.mode == Mode::ConstantInverted;
    ImGui::BeginDisabled(shown.mode == Mode::None);
    f = shown;
    write(f, ImGui::DragFloat(T("mat.m3.fresnel.exponent"), &f.exponent, 0.01f, 0.0f, 64.0f, "%.3f"), true);
    ImGui::SetItemTooltip("%s", T("mat.m3.fresnel.exponent.tip"));
    f = shown;
    // Shipped pairs reach past 0..1 (a max of 4): the drag keeps them.
    write(f, ImGui::DragFloat(T("mat.m3.fresnel.min"), &f.min, 0.005f, -8.0f, 8.0f, "%.3f"), true);
    ImGui::SetItemTooltip("%s", T("mat.m3.fresnel.min.tip"));
    f = shown;
    write(f, ImGui::DragFloat(T("mat.m3.fresnel.max"), &f.max, 0.005f, -8.0f, 8.0f, "%.3f"), true);
    ImGui::SetItemTooltip("%s", T("mat.m3.fresnel.max.tip"));
    f = shown;
    if (ImGui::Checkbox(T("mat.m3.fresnel.clamp"), &f.clampPosition)) {
        fresnelClamp_ = f.clampPosition;
        fresnelClampAt_ = at;
        write(f, true, false);
    }
    ImGui::SetItemTooltip("%s", T("mat.m3.fresnel.clamp.tip"));
    f = shown;
    if (ImGui::Checkbox(T("mat.m3.fresnel.no_mirror"), &f.noMirror))
        write(f, true, false);
    ImGui::SetItemTooltip("%s", T("mat.m3.fresnel.no_mirror.tip"));
    f = shown;
    if (ImGui::Checkbox(T("mat.m3.fresnel.local"), &f.localSpace))
        write(f, true, false);
    ImGui::SetItemTooltip("%s", T("mat.m3.fresnel.local.tip"));
    f = shown;
    {
        f32 rotation[2] = {f.rotation.x, f.rotation.y};
        const bool changed = ImGui::DragFloat2(T("mat.m3.fresnel.rotation"), rotation, 0.5f, -180.0f, 180.0f, "%.1f");
        f.rotation = Vector2f(rotation[0], rotation[1]);
        write(f, changed, true);
        ImGui::SetItemTooltip("%s", T("mat.m3.fresnel.rotation.tip"));
    }
    // A constant mode looks along its rotation alone; the mask is unused.
    if (!constant) {
        f = shown;
        f32 mask[3] = {f.mask.x, f.mask.y, f.mask.z};
        const bool changed = ImGui::DragFloat3(T("mat.m3.fresnel.mask"), mask, 0.01f, 0.0f, 1.0f, "%.2f");
        f.mask = Vector3f(mask[0], mask[1], mask[2]);
        write(f, changed, true);
        ImGui::SetItemTooltip("%s", T("mat.m3.fresnel.mask.tip"));
    }
    ImGui::EndDisabled();
    ImGui::TreePop();
}

void MaterialPanel::BuildM3CompositeForm(edit::EditSession& session, u32 slot, u32 material,
                                         const native::M3Material& block) {
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const native::M3Composite& composite = std::get<native::M3Composite>(block.body);
    native::M3Material edited = block;
    native::M3Composite& c = std::get<native::M3Composite>(edited.body);
    const auto reset = [&] { edited = block; };
    {
        int priority = static_cast<int>(c.priority);
        const bool changed = ImGui::DragInt(T("mat.m3.priority"), &priority, 0.2f, 0, 1 << 20);
        c.priority = static_cast<u32>(std::max(priority, 0));
        ContinuousWrite(session, material, changed, edited);
        ImGui::SetItemTooltip("%s", T("mat.m3.composite.priority.tip"));
    }
    // A section draws another material of the model, of a kind a composite
    // holds: Standard, Displacement, Terrain, Creep or Reflection. Never this
    // composite or another.
    const auto layerAt = [&](u32 at) { return edit::M3SectionAllowed(model, session.Profile(), at); };
    ImGui::SeparatorText(T("mat.m3.composite.sections"));
    ImGui::SetItemTooltip("%s", T("mat.m3.composite.sections.tip"));
    for (u32 k = 0; k < composite.sections.size(); ++k) {
        reset();
        ImGui::PushID(static_cast<int>(k));
        const native::M3CompositeSection& section = composite.sections[k];
        char title[96];
        std::snprintf(title, sizeof(title), T("mat.m3.composite.section"), static_cast<int>(k + 1));
        ImGui::TextUnformatted(title);
        const char* shown = section.materialIndex < model.materialSlots.size()
                                ? model.materialSlots[section.materialIndex].c_str()
                                : T("mat.m3.composite.none");
        const bool open = ImGui::BeginCombo(T("mat.m3.composite.material"), shown);
        if (!open)
            ImGui::SetItemTooltip("%s", T("mat.m3.composite.material.tip"));
        if (open) {
            for (u32 at = 0; at < model.materialSlots.size(); ++at) {
                if (at == slot || !layerAt(at))
                    continue;
                if (ImGui::Selectable(model.materialSlots[at].c_str(), at == section.materialIndex) &&
                    at != section.materialIndex) {
                    c.sections[k].materialIndex = at;
                    DiscreteWrite(session, material, edited);
                }
            }
            ImGui::EndCombo();
        }
        reset();
        {
            const bool changed = ImGui::DragFloat(T("mat.m3.composite.opacity"), &c.sections[k].mapMultiplier.initValue,
                                                  0.01f, 0.0f, 1.0f, "%.3f");
            ContinuousWrite(session, material, changed, edited);
            ImGui::SetItemTooltip("%s", T("mat.m3.composite.opacity.tip"));
            KeyedBadge(Keyed(section.mapMultiplier));
        }
        reset();
        if (ImGui::SmallButton(T("mat.m3.composite.remove"))) {
            c.sections.erase(c.sections.begin() + k);
            DiscreteWrite(session, material, edited);
            ImGui::PopID();
            return;
        }
        ImGui::SetItemTooltip("%s", T("mat.m3.composite.remove.tip"));
        ImGui::PopID();
    }
    reset();
    u32 first = 0;
    while (first < model.materialSlots.size() && (first == slot || !layerAt(first)))
        ++first;
    ImGui::BeginDisabled(first >= model.materialSlots.size());
    if (ImGui::SmallButton(T("mat.m3.composite.add"))) {
        native::M3CompositeSection section;
        section.materialIndex = first;
        section.mapMultiplier.initValue = 1.0f;
        c.sections.push_back(section);
        DiscreteWrite(session, material, edited);
    }
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("%s", T("mat.m3.composite.add.tip"));
    Note("mat.m3.note.composite");
}

void MaterialPanel::BuildMaddView(edit::EditSession& session, u32 material, const native::M3Material& block) {
    if (maddMaterial_ != material || maddRevision_ != session.Revision()) {
        maddRestore_ = edit::RestoreMadd(block);
        maddMaterial_ = material;
        maddRevision_ = session.Revision();
    }
    using State = edit::MaddRestore::State;
    const State state = maddRestore_.state;
    ImGui::TextWrapped("%s", T(state == State::Exact          ? "mat.m3.madd.exact"
                               : state == State::Approximated ? "mat.m3.madd.approximated"
                                                              : "mat.m3.madd.refused"));
    if (state != State::Refused) {
        // As it is drawn, read-only: the record itself is a shader graph.
        const native::M3Standard& standard = std::get<native::M3Standard>(maddRestore_.standard.body);
        const u32 blend = static_cast<u32>(standard.blendMode);
        ImGui::LabelText(T("mat.field.filter_mode"), "%s", blend < std::size(kBlendKeys) ? T(kBlendKeys[blend]) : "?");
        for (const edit::M3LayerSlot& slot : edit::M3LayerSlots())
            if (const auto& layer = standard.*slot.layer)
                ImGui::LabelText(T(slot.key), "%s", layer->texturePath.c_str());
    }
    ImGui::BeginDisabled(state == State::Refused);
    if (ImGui::Button(T("mat.m3.madd.convert"))) {
        std::string why;
        session.Commit(edit::ConvertMaddToStandard(session.Document(), session.ModelIndex(), session.Profile(),
                                                   material, &why));
        if (!why.empty())
            notice_ = why;
    }
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("%s", T(state == State::Approximated ? "mat.m3.madd.convert.approximated"
                                  : state == State::Refused    ? "mat.m3.madd.convert.refused"
                                                               : "mat.m3.madd.convert.tip"));
}

} // namespace whiteout::flakes
