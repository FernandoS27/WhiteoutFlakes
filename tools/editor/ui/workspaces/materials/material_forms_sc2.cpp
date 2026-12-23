// The Materials workspace's StarCraft II and Heroes forms
// (EDIT_MODE_SC2_PROFILE_PLAN.md S4.6-S4.9): a Standard material's header and
// its eighteen `MAT_` layers, a Composite's sections, the Art Tools' other
// kinds (Displacement, Terrain, Creep, Volume, Volume Noise, Splat terrain
// bake, Reflection, Lens flare and its sprites) and their layers, and a MADD as
// its restore draws it. Each writes the native block
// (`edit::SetM3MaterialBlock`), as the Warcraft III forms do.

#include "ui/text_layout.h"
#include "ui/widgets.h"
#include "ui/workspaces/materials/material_form_widgets.h"
#include "ui/workspaces/materials/material_forms_sc2_shared.h"
#include "ui/workspaces/materials/material_panel.h"

#include "edit/edit_session.h"
#include "edit/material_edits.h"
#include "edit/material_preview.h"
#include "localization.h"
#include "ui/form_kit.h"
#include "ui/texture_view.h"

#include <imgui.h>

#include <algorithm>
#include <climits>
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
using material_ui::EnumCombo;
using material_ui::FromRgba;
using material_ui::kRadians;
using material_ui::ToRgba;

using form_kit::T;
using form_kit::Note;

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

} // namespace

// ---- Writing ---------------------------------------------------------------------

void MaterialPanel::ContinuousWrite(edit::EditSession& session, u32 material, bool changed,
                                    const native::M3Material& block, const M3Verb& verb) {
    wem::Document& document = session.Document();
    if (ImGui::IsItemActivated())
        BeginGesture(session, material);
    if (changed) {
        edit::ApplyM3MaterialBlock(document, session.ModelIndex(), session.Profile(), material, block);
        for (const auto& [other, theirs] : spread_.After(block, verb))
            edit::ApplyM3MaterialBlock(document, session.ModelIndex(), session.Profile(), other, theirs);
    }
    if (ImGui::IsItemDeactivated())
        EndGesture(session);
}

void MaterialPanel::DiscreteWrite(edit::EditSession& session, u32 material, const native::M3Material& block,
                                  const M3Verb& verb) {
    std::vector<edit::MaterialValueEdit> edits;
    const auto set = [&](u32 one, const native::M3Material& to) {
        std::string why;
        edits.push_back(
            edit::SetM3MaterialBlock(session.Document(), session.ModelIndex(), session.Profile(), one, to, &why));
        if (!why.empty())
            notice_ = why;
    };
    set(material, block);
    for (const auto& [other, theirs] : spread_.After(block, verb))
        set(other, theirs);
    CommitTogether(session, std::move(edits));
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
        layersActive_ = false;
        nameBuffer_ = model.materialSlots[slot];
    }
    if (shotLayer_ != wem::kInvalidIndex)
        m3Slot_ = shotLayer_;
    if (!ImGui::IsAnyItemActive() && nameBuffer_ != model.materialSlots[slot])
        nameBuffer_ = model.materialSlots[slot];

    const bool slots = !edit::M3SlotsOf(block).empty();
    if (MaterialSection()) {
        const char* const widest = std::holds_alternative<native::M3LensFlare>(block.body)
                                       ? "mat.m3.flare.distance_fade"
                                       : "mat.m3.specular";
        const form_kit::LabelRoom room({"mat.field.source_version", widest, "mat.m3.specular_mode",
                                        "mat.m3.alpha_test", "mat.m3.depth_falloff"});
        BuildMaterialName(session, slot);
        const KindName kind = KindOf(block);
        ImGui::LabelText(T("mat.m3.kind"), "%s", T(kind.key));
        if (kind.tip)
            ImGui::SetItemTooltip("%s", T(kind.tip));
        ImGui::LabelText(T("mat.field.source_version"), "%u", block.sourceVersion);
        ImGui::SetItemTooltip("%s", T("mat.field.source_version.tip"));
        if (std::holds_alternative<native::M3Standard>(block.body))
            BuildM3StandardForm(session, material, block);
        else if (std::holds_alternative<native::M3Composite>(block.body))
            BuildM3CompositeForm(session, slot, material, block);
        else if (std::holds_alternative<native::M3DataDriven>(block.body))
            BuildMaddView(session, material, block);
        else if (slots)
            BuildM3KindForm(session, material, block);
        else
            ui::WrappedText(T("mat.m3.other"));
    }
    if (!slots || !ui::Section("mat.section.layers", ui::Icon::Frames)) {
        ForgetLayerRequests();
        return;
    }
    // The fields above may have just rewritten the block.
    const auto* current = std::get_if<native::M3Material>(
        &session.Document().models[session.ModelIndex()].setFor(session.Profile())->materials[material].Native());
    if (current) {
        const native::M3Material fresh = *current;
        // A curve button follows the labels of what a layer animates.
        const form_kit::LabelRoom room({"mat.m3.layer.uv_mapping", "mat.m3.layer.rgb_multiply",
                                        "mat.m3.layer.current_frame", "mat.m3.layer.angle_uvw",
                                        "mat.m3.layer.flipbook", "mat.m3.layer.rtt"},
                                       ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.x);
        BuildM3LayerList(session, material, fresh);
    }
    ForgetLayerRequests();
}

void MaterialPanel::BuildM3StandardForm(edit::EditSession& session, u32 material, const native::M3Material& block) {
    const native::M3Standard& standard = std::get<native::M3Standard>(block.body);
    // Each field edits a copy of the block, written whole.
    native::M3Material edited = block;
    native::M3Standard& s = std::get<native::M3Standard>(edited.body);
    const auto reset = [&] {
        edited = block;
        spread_.Forget();
    };
    reset();

    if (EnumCombo(T("mat.m3.class"), s.materialClass, kClassKeys, {}, "mat.m3.class.tip", spread_.Ask(edited, s.materialClass) != 0))
        DiscreteWrite(session, material, edited);
    reset();
    if (EnumCombo(T("mat.field.filter_mode"), s.blendMode, kBlendKeys, kBlendTips, "mat.m3.blend.tip", spread_.Ask(edited, s.blendMode) != 0))
        DiscreteWrite(session, material, edited);
    reset();
    {
        int priority = s.priority;
        const bool changed = ui::MixedDragInt<i32>(T("mat.m3.priority"), &priority, 1, 0.2f, INT_MIN, INT_MAX,
                                                   spread_.Ask(edited, s.priority));
        s.priority = priority;
        ContinuousWrite(session, material, changed, edited);
        ImGui::SetItemTooltip("%s", T("mat.m3.priority.tip"));
    }
    reset();
    {
        const bool changed = ui::MixedDrag(T("mat.m3.specular"), &s.specularExponent, 1, 0.1f, 0.0f, 512.0f, "%.2f", 0, spread_.Ask(edited, s.specularExponent));
        ContinuousWrite(session, material, changed, edited);
        ImGui::SetItemTooltip("%s", T("mat.m3.specular.tip"));
    }
    reset();
    if (EnumCombo(T("mat.m3.specular_mode"), s.specularMode, kSpecularModeKeys, {}, "mat.m3.specular_mode.tip", spread_.Ask(edited, s.specularMode) != 0))
        DiscreteWrite(session, material, edited);
    reset();
    {
        int threshold = static_cast<int>(s.alphaTestThreshold);
        const bool changed = ui::MixedDragInt<i32>(T("mat.m3.alpha_test"), &threshold, 1, 0.5f, 0, 255,
                                                   spread_.Ask(edited, s.alphaTestThreshold));
        s.alphaTestThreshold = static_cast<u32>(std::clamp(threshold, 0, 255));
        ContinuousWrite(session, material, changed, edited);
        ImGui::SetItemTooltip("%s", T("mat.m3.alpha_test.tip"));
    }
    reset();
    {
        const bool changed =
            ui::MixedDrag(T("mat.m3.depth_falloff"), &s.depthBlendFalloff, 1, 0.01f, 0.0f, 100.0f, "%.3f", 0, spread_.Ask(edited, s.depthBlendFalloff));
        ContinuousWrite(session, material, changed, edited);
        ImGui::SetItemTooltip("%s", T("mat.m3.depth_falloff.tip"));
    }
    reset();
    {
        const bool changed =
            ui::MixedDrag(T("mat.m3.parallax"), &s.parallaxHeight.initValue, 1, 0.001f, -8.0f, 8.0f, "%.4f", 0, spread_.Ask(edited, s.parallaxHeight.initValue));
        ContinuousWrite(session, material, changed, edited);
        ImGui::SetItemTooltip("%s", T("mat.m3.parallax.tip"));
        MaterialCurves(session, formSlot_, wem::kWholeMaterial, wem::Channel::ParallaxHeight);
    }
    reset();
    {
        const bool changed =
            ui::MixedDrag(T("track.motion_blur"), &s.motionBlurAmount.initValue, 1, 0.01f, 0.0f, 16.0f, "%.3f", 0, spread_.Ask(edited, s.motionBlurAmount.initValue));
        ContinuousWrite(session, material, changed, edited);
        ImGui::SetItemTooltip("%s", T("mat.m3.motion_blur.tip"));
        MaterialCurves(session, formSlot_, wem::kWholeMaterial, wem::Channel::MotionBlur);
    }
    reset();

    const bool hdrOpen = ImGui::TreeNode(T("mat.m3.section.hdr"));
    ImGui::SetItemTooltip("%s", T("mat.m3.section.hdr.tip"));
    if (hdrOpen) {
        const auto multiplier = [&](const char* key, const char* tip, f32 native::M3Standard::*field, bool absent) {
            reset();
            ImGui::BeginDisabled(absent);
            const bool changed = ui::MixedDrag(T(key), &(s.*field), 1, 0.01f, 0.0f, 64.0f, "%.3f", 0, spread_.Ask(edited, (s.*field)));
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
        const u32 differ = spread_.AskBits(edited, s.flags);
        u32 pressed = 0;
        bool changed = false;
        for (const Bit& bit : kMaterialBits)
            changed |= BitCheckbox(bit, word, differ, &pressed);
        if (HexWord(T("mat.field.raw_flags"), word, (differ & ~kNormalBlendBits) != 0)) {
            // The normal-blend bits stay as they were: their factors are not
            // the word's to make.
            word = (word & ~kNormalBlendBits) | (static_cast<u32>(standard.flags) & kNormalBlendBits);
            pressed = ~kNormalBlendBits;
            changed = true;
        }
        ImGui::SetItemTooltip("%s", T("mat.m3.raw_flags.tip"));
        if (changed) {
            spread_.Set(pressed);
            s.flags = static_cast<native::M3MaterialFlag>(word);
            DiscreteWrite(session, material, edited);
        }
        ImGui::TreePop();
    }
    reset();

    if (ImGui::TreeNode(T("mat.m3.section.ops"))) {
        if (EnumCombo(T("mat.m3.op.layer"), s.layerBlendMode, kOpKeys, kOpTips, "mat.m3.op.layer.tip", spread_.Ask(edited, s.layerBlendMode) != 0))
            DiscreteWrite(session, material, edited);
        reset();
        if (EnumCombo(T("mat.m3.op.emissive1"), s.emissiveBlendMode1, kOpKeys, kOpTips, "mat.m3.op.emissive.tip", spread_.Ask(edited, s.emissiveBlendMode1) != 0))
            DiscreteWrite(session, material, edited);
        reset();
        if (EnumCombo(T("mat.m3.op.emissive2"), s.emissiveBlendMode2, kOpKeys, kOpTips, "mat.m3.op.emissive.tip", spread_.Ask(edited, s.emissiveBlendMode2) != 0))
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
        // Each material's own factors go with its bits.
        const u32 differ = spread_.AskBits(edited, s.flags);
        spread_.Forget();
        const auto blend = [](u32 count) {
            return [count](native::M3Material& other) {
                if (auto* theirs = std::get_if<native::M3Standard>(&other.body))
                    edit::SetM3NormalBlend(*theirs, count);
            };
        };
        bool first = masks >= 1;
        if (ui::MixedCheckbox(T("mat.m3.normal_blend.enable"), first, (differ & 0x4u) != 0)) {
            edit::SetM3NormalBlend(s, first ? 1u : 0u);
            DiscreteWrite(session, material, edited, blend(first ? 1u : 0u));
        }
        ImGui::SetItemTooltip("%s", T("mat.m3.normal_blend.tip"));
        reset();
        ImGui::BeginDisabled(masks == 0);
        bool second = masks >= 2;
        if (ui::MixedCheckbox(T("mat.m3.normal_blend.second"), second, (differ & 0x08000000u) != 0)) {
            edit::SetM3NormalBlend(s, second ? 2u : 1u);
            DiscreteWrite(session, material, edited, blend(second ? 2u : 1u));
        }
        ImGui::EndDisabled();
        ImGui::SetItemTooltip("%s", T("mat.m3.normal_blend.second.tip"));
        reset();
        for (u32 mask = 0; mask < masks && (mask + 1) * 4u <= standard.normalBlendFactors.size(); ++mask) {
            f32 factors[4];
            u32 marks = 0, wrote = 0;
            for (u32 c = 0; c < 4; ++c) {
                factors[c] = standard.normalBlendFactors[mask * 4u + c].initValue;
                marks |= spread_.Differs(edited, s.normalBlendFactors[mask * 4u + c].initValue) ? 1u << c : 0u;
            }
            ImGui::PushID(static_cast<int>(mask));
            const bool changed =
                ui::MixedDrag(T(mask == 0 ? "mat.m3.normal_blend.mask1" : "mat.m3.normal_blend.mask2"), factors, 4,
                              0.01f, -4.0f, 4.0f, "%.2f", 0, marks, &wrote);
            for (u32 c = 0; c < 4; ++c) {
                f32& factor = s.normalBlendFactors[mask * 4u + c].initValue;
                factor = factors[c];
                if ((wrote >> c & 1u) != 0)
                    spread_.Touch(factor);
            }
            ContinuousWrite(session, material, changed, edited);
            ImGui::SetItemTooltip("%s", T("mat.m3.normal_blend.mask.tip"));
            // The mask's four factors, each its own track (`sub` the factor).
            MaterialCurves(session, formSlot_, mask * 4u, wem::Channel::NormalBlendFactor, false, 4u);
            ImGui::PopID();
            reset();
        }
        ImGui::TreePop();
    }
}

void MaterialPanel::BuildM3KindForm(edit::EditSession& session, u32 material, const native::M3Material& block) {
    native::M3Material edited = block;
    const auto reset = [&] {
        edited = block;
        spread_.Forget();
    };
    reset();
    // A float field over an animated value, written as it is dragged.
    const auto animated = [&](const char* key, const char* tip, native::M3AnimRef<f32>& ref, wem::Channel channel,
                              f32 speed, f32 lowest, f32 highest) {
        const bool changed = ui::MixedDrag(T(key), &ref.initValue, 1, speed, lowest, highest, "%.3f", 0, spread_.Ask(edited, ref.initValue));
        ContinuousWrite(session, material, changed, edited);
        ImGui::SetItemTooltip("%s", T(tip));
        MaterialCurves(session, formSlot_, wem::kWholeMaterial, channel);
        reset();
    };
    const auto threshold = [&](const char* tip, u32& value) {
        int at = static_cast<int>(value);
        const bool changed =
            ui::MixedDragInt<i32>(T("mat.m3.alpha_test"), &at, 1, 0.5f, 0, 255, spread_.Ask(edited, value));
        value = static_cast<u32>(std::clamp(at, 0, 255));
        ContinuousWrite(session, material, changed, edited);
        ImGui::SetItemTooltip("%s", T(tip));
        reset();
    };
    // Cast Shadows is the exporter's 0x20 the other way round.
    const auto shadows = [&](auto& flags) {
        using Word = std::remove_reference_t<decltype(flags)>;
        const u32 word = static_cast<u32>(flags);
        bool cast = (word & kNoShadowCast) == 0;
        if (ui::MixedCheckbox(T("mat.m3.cast_shadows"), cast, (spread_.AskBits(edited, flags) & kNoShadowCast) != 0)) {
            flags = static_cast<Word>(cast ? word & ~kNoShadowCast : word | kNoShadowCast);
            spread_.Set(kNoShadowCast);
            DiscreteWrite(session, material, edited);
        }
        ImGui::SetItemTooltip("%s", T("mat.m3.cast_shadows.tip"));
        reset();
    };
    const auto vector3 = [&](const char* key, const char* tip, native::M3AnimRef<Vector3f>& ref, wem::Channel channel,
                             f32 speed, f32 scale) {
        f32 v[3] = {ref.initValue.x / scale, ref.initValue.y / scale, ref.initValue.z / scale};
        const bool changed = ui::MixedDrag(T(key), v, 3, speed, -10000.0f, 10000.0f, "%.3f", 0,
                                           spread_.Ask(edited, ref.initValue), spread_.Wrote());
        for (u32 c = 0; c < 3; ++c)
            if ((*spread_.Wrote() >> c & 1u) != 0)
                ref.initValue.data[c] = v[c] * scale;
        ContinuousWrite(session, material, changed, edited);
        ImGui::SetItemTooltip("%s", T(tip));
        MaterialCurves(session, formSlot_, wem::kWholeMaterial, channel);
        reset();
    };

    if (const auto* was = std::get_if<native::M3Displacement>(&block.body)) {
        auto& dis = std::get<native::M3Displacement>(edited.body);
        int priority = static_cast<int>(was->priority);
        const bool changed = ui::MixedDragInt<i32>(T("mat.m3.priority"), &priority, 1, 0.2f, 0, 1 << 20,
                                                   spread_.Ask(edited, dis.priority));
        dis.priority = static_cast<u32>(std::max(priority, 0));
        ContinuousWrite(session, material, changed, edited);
        ImGui::SetItemTooltip("%s", T("mat.m3.priority.tip"));
        reset();
        animated("mat.m3.dis.strength", "mat.m3.dis.strength.tip",
                 std::get<native::M3Displacement>(edited.body).strength, wem::Channel::DisplacementStrength, 0.01f,
                 -1000.0f, 1000.0f);
    } else if (const auto* was = std::get_if<native::M3Volume>(&block.body)) {
        if (EnumCombo(T("mat.field.filter_mode"), std::get<native::M3Volume>(edited.body).blendMode, kVolumeBlendKeys, kVolumeBlendTips, "mat.m3.volume.blend.tip", spread_.Ask(edited, std::get<native::M3Volume>(edited.body).blendMode) != 0))
            DiscreteWrite(session, material, edited);
        reset();
        if (EnumCombo(T("mat.m3.falloff_type"), std::get<native::M3Volume>(edited.body).falloffType, kFalloffKeys, kFalloffTips, "mat.m3.falloff_type.tip", spread_.Ask(edited, std::get<native::M3Volume>(edited.body).falloffType) != 0))
            DiscreteWrite(session, material, edited);
        reset();
        animated("mat.m3.volume.density", "mat.m3.volume.density.tip", std::get<native::M3Volume>(edited.body).density,
                 wem::Channel::VolumeDensity, 0.01f, 0.0f, 1000.0f);
        threshold("mat.m3.volume.alpha_test.tip", std::get<native::M3Volume>(edited.body).alphaThreshold);
        shadows(std::get<native::M3Volume>(edited.body).flags);
        Note("mat.m3.note.volume");
    } else if (const auto* was = std::get_if<native::M3VolumeNoise>(&block.body)) {
        const auto body = [&]() -> native::M3VolumeNoise& { return std::get<native::M3VolumeNoise>(edited.body); };
        // The Art Tools lock it to Linear.
        ImGui::LabelText(T("mat.m3.falloff_type"), "%s",
                         T(was->falloffType == native::M3VolumeFalloffType::Exponential ? "mat.m3.falloff.exponential"
                                                                                       : "mat.m3.falloff.linear"));
        ImGui::SetItemTooltip("%s", T("mat.m3.noise.falloff_type.tip"));
        animated("mat.m3.volume.density", "mat.m3.noise.density.tip", body().density, wem::Channel::VolumeDensity,
                 0.01f, 0.0f, 1000.0f);
        animated("mat.m3.noise.falloff", "mat.m3.noise.falloff.tip", body().falloff, wem::Channel::VolumeFalloff, 0.01f,
                 0.0f, 100.0f);
        animated("mat.m3.noise.near_plane", "mat.m3.noise.near_plane.tip", body().nearPlane,
                 wem::Channel::VolumeNearPlane, 0.01f, 0.0f, 1000.0f);
        threshold("mat.m3.noise.alpha_test.tip", body().alphaThreshold);
        // Both noise maps read the one frequency and amplitude, as the
        // exporter writes them.
        const bool noisy = was->noiseMap1 || was->noiseMap2;
        ImGui::BeginDisabled(!noisy);
        const auto noise = [&](const char* key, const char* tip, f32 native::M3TextureLayer::*field) {
            const std::optional<native::M3TextureLayer>& first = was->noiseMap1 ? was->noiseMap1 : was->noiseMap2;
            f32 value = first ? (*first).*field : 0.0f;
            const std::optional<native::M3TextureLayer>& asked = was->noiseMap1 ? body().noiseMap1 : body().noiseMap2;
            const bool changed = ui::MixedDrag(T(key), &value, 1, 0.005f, 0.0f, 1.0f, "%.3f", 0,
                                               asked ? spread_.Ask(edited, (*asked).*field) : 0u);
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
        vector3("mat.m3.noise.translation", "mat.m3.noise.translation.tip", body().position,
                wem::Channel::NoiseTranslate, 0.01f, 1.0f);
        vector3("mat.m3.noise.rotation", "mat.m3.noise.rotation.tip", body().rotation, wem::Channel::NoiseRotate, 0.5f,
                kRadians);
        vector3("mat.m3.noise.scale", "mat.m3.noise.scale.tip", body().scale, wem::Channel::NoiseScale, 0.01f, 1.0f);
        vector3("mat.m3.noise.scroll", "mat.m3.noise.scroll.tip", body().scrollRate, wem::Channel::NoiseScroll, 0.005f,
                1.0f);
        bool before = was->drawTransparency == native::M3VolumeNoiseCameraMode::Outside;
        if (ui::MixedCheckbox(T("mat.m3.noise.draw_before"), before,
                              spread_.Ask(edited, body().drawTransparency) != 0)) {
            body().drawTransparency =
                before ? native::M3VolumeNoiseCameraMode::Outside : native::M3VolumeNoiseCameraMode::Inside;
            DiscreteWrite(session, material, edited);
        }
        ImGui::SetItemTooltip("%s", T("mat.m3.noise.draw_before.tip"));
        reset();
        shadows(body().flags);
        Note("mat.m3.note.volume_noise");
    } else if (const auto* was = std::get_if<native::M3Creep>(&block.body)) {
        bool low = was->creepLow != 0;
        if (ui::MixedCheckbox(T("mat.m3.creep.low"), low,
                              spread_.Ask(edited, std::get<native::M3Creep>(edited.body).creepLow) != 0)) {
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
            u32 word = flags, pressed = 0;
            if (BitCheckbox(b, word, spread_.AskBits(edited, body().flags), &pressed)) {
                spread_.Set(pressed);
                body().flags = static_cast<native::M3ReflectionMaterialFlag>(word);
                DiscreteWrite(session, material, edited);
            }
            reset();
        };
        animated("mat.m3.ref.strength", "mat.m3.ref.strength.tip", body().reflectionStrength,
                 wem::Channel::ReflectionStrength, 0.01f, -1000.0f, 1000.0f);
        animated("mat.m3.ref.offset", "mat.m3.ref.offset.tip", body().reflectionOffset, wem::Channel::ReflectionOffset,
                 0.01f, -1000.0f, 1000.0f);
        bit(kReflectionBits[0]);
        bit(kReflectionBits[1]);
        ImGui::Indent();
        ImGui::BeginDisabled((flags & kReflectionBits[1].mask) == 0);
        animated("mat.m3.ref.displacement_strength", "mat.m3.ref.displacement_strength.tip",
                 body().displacementStrength, wem::Channel::DisplacementStrength, 0.01f, -1000.0f, 1000.0f);
        ImGui::EndDisabled();
        ImGui::Unindent();
        bit(kReflectionBits[2]);
        ImGui::Indent();
        ImGui::BeginDisabled((flags & kReflectionBits[2].mask) == 0);
        animated("mat.m3.ref.blur_angle", "mat.m3.ref.blur_angle.tip", body().blurAngle, wem::Channel::BlurAngle, 0.05f,
                 0.1f, 89.99f);
        animated("mat.m3.ref.blur_distance", "mat.m3.ref.blur_distance.tip", body().blurDistanceMax,
                 wem::Channel::BlurDistance, 0.01f, 0.0f, 10.0f);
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
            const bool changed = ui::MixedDragInt<i32>(T(key), &at, 1, 0.05f, 1, 8, spread_.Ask(edited, value));
            value = static_cast<u32>(std::clamp(at, 1, 8));
            ContinuousWrite(session, material, changed, edited);
            ImGui::SetItemTooltip("%s", T(tip));
            reset();
        };
        frames("mat.m3.flare.frames_x", "mat.m3.flare.frames_x.tip", body().columns);
        frames("mat.m3.flare.frames_y", "mat.m3.flare.frames_y.tip", body().rows);
        {
            const bool changed = ui::MixedDrag(T("mat.m3.flare.distance_fade"), &body().distanceFade, 1, 1.0f, 0.0f, 100000.0f, "%.2f", 0, spread_.Ask(edited, body().distanceFade));
            ContinuousWrite(session, material, changed, edited);
            ImGui::SetItemTooltip("%s", T("mat.m3.flare.distance_fade.tip"));
            reset();
        }
        animated("mat.m3.flare.hdr_scale", "mat.m3.flare.hdr_scale.tip", body().hdrScale, wem::Channel::FlareHdrScale,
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
            animated("mat.m3.flare.intensity", "mat.m3.flare.intensity.tip", body().intensity,
                     wem::Channel::FlareIntensity, 0.01f, 0.0f, 100.0f);
            {
                f32 rgba[4];
                ToRgba(was->color.initValue, rgba);
                const bool changed = FieldColour(T("mat.m3.flare.colour_tint"), rgba, 4,
                                                 spread_.Ask(edited, body().color.initValue) != 0);
                body().color.initValue = FromRgba(rgba);
                ContinuousWrite(session, material, changed, edited);
                ImGui::SetItemTooltip("%s", T("mat.m3.flare.colour_tint.tip"));
                MaterialCurves(session, formSlot_, wem::kWholeMaterial, wem::Channel::FlareColor);
                reset();
            }
            animated("mat.m3.flare.size_scale", "mat.m3.flare.size_scale.tip", body().size, wem::Channel::FlareSize,
                     0.01f, 0.0f, 100.0f);
            {
                // The Art Tools write it empty; 89 shipped flares with no
                // sprites name one instead.
                char name[128];
                const bool mixed = spread_.Ask(edited, body().libName) != 0;
                std::snprintf(name, sizeof(name), "%s", mixed ? "" : was->libName.c_str());
                if (ImGui::InputTextWithHint(T("mat.m3.flare.library"), mixed ? ui::kMixed : "", name, sizeof(name),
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
}

void MaterialPanel::BuildM3FlareSprites(edit::EditSession& session, u32 material, const native::M3Material& block) {
    const native::M3LensFlare& flare = std::get<native::M3LensFlare>(block.body);
    native::M3Material edited = block;
    const auto reset = [&] {
        edited = block;
        spread_.Forget();
    };
    reset();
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
            const bool changed = ui::MixedDragInt<i32>(T("mat.m3.flare.frame"), &frame, 1, 0.1f, 0, 128,
                                                       spread_.Ask(edited, sprite().index));
            sprite().index = static_cast<u32>(std::clamp(frame, 0, 128));
            ContinuousWrite(session, material, changed, edited);
            ImGui::SetItemTooltip("%s", T("mat.m3.flare.frame.tip"));
            reset();
        }
        {
            const bool changed =
                ui::MixedDrag(T("mat.m3.flare.position"), &sprite().position, 1, 0.01f, -5.0f, 5.0f, "%.3f", 0, spread_.Ask(edited, sprite().position));
            ContinuousWrite(session, material, changed, edited);
            ImGui::SetItemTooltip("%s", T("mat.m3.flare.position.tip"));
            reset();
        }
        {
            f32 rgba[4];
            ToRgba(was.colorAlpha, rgba);
            // Its alpha is the next field's.
            native::M3ColorBGRA& colour = sprite().colorAlpha;
            const bool mixed = spread_.Differs(edited, colour.r) || spread_.Differs(edited, colour.g) ||
                               spread_.Differs(edited, colour.b);
            const bool changed = FieldColour(T("mat.m3.flare.colour"), rgba, 3, mixed);
            const u8 alpha = colour.a;
            colour = FromRgba(rgba);
            colour.a = alpha;
            if (changed) {
                spread_.Touch(colour.r);
                spread_.Touch(colour.g);
                spread_.Touch(colour.b);
            }
            ContinuousWrite(session, material, changed, edited);
            ImGui::SetItemTooltip("%s", T("mat.m3.flare.colour.tip"));
            reset();
        }
        {
            f32 alpha = was.colorAlpha.a / 255.0f;
            const bool changed = ui::MixedDrag(T("mat.field.alpha"), &alpha, 1, 0.005f, 0.0f, 1.0f, "%.3f", 0,
                                               spread_.Ask(edited, sprite().colorAlpha.a));
            sprite().colorAlpha.a = static_cast<u8>(std::clamp(alpha, 0.0f, 1.0f) * 255.0f + 0.5f);
            ContinuousWrite(session, material, changed, edited);
            ImGui::SetItemTooltip("%s", T("mat.m3.flare.alpha.tip"));
            reset();
        }
        const auto pair = [&](const char* key, const char* tip, Vector2f native::M3SubFlare::*field) {
            f32 v[2] = {(was.*field).x, (was.*field).y};
            const bool changed = ui::MixedDrag(T(key), v, 2, 0.5f, 0.0f, 4000.0f, "%.1f", 0,
                                               spread_.Ask(edited, sprite().*field), spread_.Wrote());
            sprite().*field = Vector2f(v[0], v[1]);
            ContinuousWrite(session, material, changed, edited);
            ImGui::SetItemTooltip("%s", T(tip));
            reset();
        };
        pair("mat.m3.flare.size", "mat.m3.flare.size.tip", &native::M3SubFlare::sizeXY);
        pair("mat.m3.flare.scale", "mat.m3.flare.scale.tip", &native::M3SubFlare::scaleXY);
        {
            bool facing = was.faceCenter != 0;
            if (ui::MixedCheckbox(T("mat.m3.flare.face_center"), facing,
                                  spread_.Ask(edited, sprite().faceCenter) != 0)) {
                sprite().faceCenter = facing ? 1u : 0u;
                DiscreteWrite(session, material, edited);
            }
            ImGui::SetItemTooltip("%s", T("mat.m3.flare.face_center.tip"));
            reset();
        }
        const auto fade = [&](const char* key, const char* tip, Vector2f native::M3SubFlare::*field) {
            const Vector2f shown = edit::M3FlareFade(was.*field);
            f32 v[2] = {shown.x, shown.y};
            const bool changed = ui::MixedDrag(T(key), v, 2, 0.005f, 0.0f, 1.0f, "%.3f", 0,
                                               spread_.Ask(edited, sprite().*field), spread_.Wrote());
            const Vector2f rate = edit::M3FlareFadeRate(Vector2f(v[0], v[1]));
            for (u32 c = 0; c < 2; ++c)
                if ((*spread_.Wrote() >> c & 1u) != 0)
                    (sprite().*field).data[c] = rate.data[c];
            ContinuousWrite(session, material, changed, edited);
            ImGui::SetItemTooltip("%s", T(tip));
            reset();
        };
        fade("mat.m3.flare.fade_in", "mat.m3.flare.fade_in.tip", &native::M3SubFlare::fadeIn);
        fade("mat.m3.flare.fade_out", "mat.m3.flare.fade_out.tip", &native::M3SubFlare::fadeOut);
        {
            // Kept as a vector, set as an angle and a distance: each material
            // turns its own, or moves it out.
            const Vector2f shown = edit::M3FlareOffset(was.offset);
            const auto of = [&](auto& other) {
                auto* theirs = std::get_if<native::M3LensFlare>(&other.body);
                return theirs && k < theirs->subFlares.size() ? &theirs->subFlares[k].offset : nullptr;
            };
            const auto differs = [&](u32 axis) {
                u32 mixed = 0;
                spread_.Each<native::M3Material>([&](const native::M3Material& other) {
                    if (const Vector2f* offset = of(other))
                        mixed |= std::fabs(edit::M3FlareOffset(*offset).data[axis] - shown.data[axis]) > 1e-3f ? 1u : 0u;
                });
                return mixed;
            };
            const auto turn = [&](u32 axis, f32 to) -> M3Verb {
                return [&of, axis, to](native::M3Material& other) {
                    if (Vector2f* offset = of(other)) {
                        Vector2f polar = edit::M3FlareOffset(*offset);
                        polar.data[axis] = to;
                        *offset = edit::M3FlareOffsetVector(polar);
                    }
                };
            };
            f32 angle = shown.x;
            bool changed = ui::MixedDrag(T("mat.m3.flare.offset_angle"), &angle, 1, 0.5f, 0.0f, 360.0f, "%.1f", 0,
                                         differs(0));
            ImGui::SetItemTooltip("%s", T("mat.m3.flare.offset_angle.tip"));
            if (changed)
                sprite().offset = edit::M3FlareOffsetVector(Vector2f(angle, shown.y));
            ContinuousWrite(session, material, changed, edited, turn(0, angle));
            reset();
            f32 distance = shown.y;
            changed = ui::MixedDrag(T("mat.m3.flare.offset_distance"), &distance, 1, 0.01f, 0.0f, 10.0f, "%.3f", 0,
                                    differs(1));
            ImGui::SetItemTooltip("%s", T("mat.m3.flare.offset_distance.tip"));
            if (changed)
                sprite().offset = edit::M3FlareOffsetVector(Vector2f(shown.x, distance));
            ContinuousWrite(session, material, changed, edited, turn(1, distance));
            reset();
        }
        ImGui::TreePop();
        ImGui::PopID();
    }
}

void MaterialPanel::BuildM3CompositeForm(edit::EditSession& session, u32 slot, u32 material,
                                         const native::M3Material& block) {
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const native::M3Composite& composite = std::get<native::M3Composite>(block.body);
    native::M3Material edited = block;
    native::M3Composite& c = std::get<native::M3Composite>(edited.body);
    const auto reset = [&] {
        edited = block;
        spread_.Forget();
    };
    reset();
    {
        int priority = static_cast<int>(c.priority);
        const bool changed = ui::MixedDragInt<i32>(T("mat.m3.priority"), &priority, 1, 0.2f, 0, 1 << 20,
                                                   spread_.Ask(edited, c.priority));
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
        const bool mixed = spread_.Ask(edited, c.sections[k].materialIndex) != 0;
        const bool open = ImGui::BeginCombo(T("mat.m3.composite.material"), mixed ? ui::kMixed : shown);
        if (!open)
            ImGui::SetItemTooltip("%s", T("mat.m3.composite.material.tip"));
        if (open) {
            for (u32 at = 0; at < model.materialSlots.size(); ++at) {
                if (at == slot || !layerAt(at))
                    continue;
                const bool held = at == section.materialIndex && !mixed;
                if (ImGui::Selectable(model.materialSlots[at].c_str(), held) && !held) {
                    c.sections[k].materialIndex = at;
                    DiscreteWrite(session, material, edited);
                }
            }
            ImGui::EndCombo();
        }
        reset();
        {
            const bool changed = ui::MixedDrag(T("mat.m3.composite.opacity"), &c.sections[k].mapMultiplier.initValue, 1, 0.01f, 0.0f, 1.0f, "%.3f", 0, spread_.Ask(edited, c.sections[k].mapMultiplier.initValue));
            ContinuousWrite(session, material, changed, edited);
            ImGui::SetItemTooltip("%s", T("mat.m3.composite.opacity.tip"));
            MaterialCurves(session, slot, k, wem::Channel::SectionWeight);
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
    ui::WrappedText(T(state == State::Exact          ? "mat.m3.madd.exact"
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
