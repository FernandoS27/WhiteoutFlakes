// The Materials workspace's StarCraft II and Heroes forms
// (EDIT_MODE_SC2_PROFILE_PLAN.md S4.6-S4.9): which form a material gets, a
// Standard material's, and a MADD as its restore draws it. The layers' are in
// material_forms_sc2_layer.cpp, the other kinds' and a Composite's in
// material_forms_sc2_kinds.cpp. Each writes the native block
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
#include <iterator>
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

using form_kit::T;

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
