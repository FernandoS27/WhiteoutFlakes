// The Materials workspace's StarCraft II and Heroes forms
// (EDIT_MODE_SC2_PROFILE_PLAN.md S4.6-S4.9): a Standard material's header and
// its eighteen `MAT_` layers, a Composite's sections, a MADD as its restore
// draws it, and every other kind kept as the file holds it. Each writes the
// native block (`edit::SetM3MaterialBlock`), as the Warcraft III forms do.

#include "ui/material_panel.h"
#include "ui/material_form_widgets.h"

#include "edit/edit_session.h"
#include "edit/material_edits.h"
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
constexpr const char* kOpKeys[] = {"mat.m3.op.mod",           "mat.m3.op.mod2x",          "mat.m3.op.add",
                                   "mat.m3.op.lerp",          "mat.m3.op.team_emissive", "mat.m3.op.team_diffuse",
                                   "mat.m3.op.add_no_alpha"};
constexpr const char* kSpecularModeKeys[] = {"mat.m3.specular_mode.rgb", "mat.m3.specular_mode.alpha"};
constexpr const char* kUvKeys[] = {
    "mat.m3.uv.explicit0",      "mat.m3.uv.explicit1",       "mat.m3.uv.reflect_cubic",
    "mat.m3.uv.reflect_sphere", "mat.m3.uv.planar_local_z",  "mat.m3.uv.planar_world_z",
    "mat.m3.uv.particle",       "mat.m3.uv.cubic",           "mat.m3.uv.sphere",
    "mat.m3.uv.explicit2",      "mat.m3.uv.explicit3",       "mat.m3.uv.planar_local_x",
    "mat.m3.uv.planar_local_y", "mat.m3.uv.planar_world_x",  "mat.m3.uv.planar_world_y",
    "mat.m3.uv.screen",         "mat.m3.uv.triplanar_local", "mat.m3.uv.triplanar_world",
    "mat.m3.uv.triplanar_world_local_z"};
constexpr const char* kChannelKeys[] = {"mat.m3.channels.rgb", "mat.m3.channels.rgba", "mat.m3.channels.alpha",
                                        "mat.m3.channels.red", "mat.m3.channels.green", "mat.m3.channels.blue"};

/// The material's bits a checkbox says, as the Art Tools name them (design
/// App. A.1). The two normal-blend bits are not here: set without their
/// factors, they crash the Galaxy editor.
constexpr Bit kMaterialBits[] = {
    {0x80000000u, "mat.m3.bit.geometry_visible"},
    {0x1, "mat.m3.bit.vertex_color"},
    {0x2, "mat.m3.bit.vertex_alpha"},
    {0x8, "mat.bit.two_sided"},
    {0x10, "mat.bit.unshaded"},
    {0x2000, "mat.bit.unfogged"},
    {0x80000, "mat.m3.bit.double_lambert"},
    {0x800, "mat.m3.bit.simulate_roughness"},
    {0x20, "mat.m3.bit.no_shadows_cast"},
    {0x80, "mat.m3.bit.no_shadows_receive"},
    {0x4000, "mat.m3.bit.transparent_shadows"},
    {0x40, "mat.m3.bit.no_hit_test"},
    {0x100, "mat.m3.bit.depth_prepass"},
    {0x40000, "mat.m3.bit.disable_soft"},
    {0x8000, "mat.m3.bit.decal_lighting"},
    {0x10000, "mat.m3.bit.transparent_depth"},
    {0x20000, "mat.m3.bit.transparent_local"},
    {0x1000, "mat.m3.bit.pixel_forward"},
    {0x100000, "mat.m3.bit.hair_sorting"},
    {0x200000, "mat.m3.bit.accept_splats"},
    {0x2000000, "mat.m3.bit.accept_splats_only"},
    {0x4000000, "mat.m3.bit.background"},
    {0x20000000, "mat.m3.bit.no_highlight"},
    {0x40000000, "mat.m3.bit.clamp_output"},
    {0x400000, "mat.m3.bit.decal_low"},
    {0x800000, "mat.m3.bit.emissive_low"},
    {0x1000000, "mat.m3.bit.specular_low"},
    {0x10000000, "mat.m3.bit.depth_prepass_low"},
};
constexpr u32 kNormalBlendBits = 0x4u | 0x08000000u;

constexpr Bit kLayerBits[] = {
    {0x4, "mat.m3.layer.bit.wrap_u"},   {0x8, "mat.m3.layer.bit.wrap_v"},
    {0x10, "mat.m3.layer.bit.invert"},  {0x20, "mat.m3.layer.bit.clamp"},
    {0x40, "mat.m3.layer.bit.add"},     {0x80, "mat.m3.layer.bit.multiply"},
    {0x100, "mat.m3.layer.bit.particle_flipbook"}, {0x200, "mat.m3.layer.bit.video"},
    {0x400, "mat.m3.layer.bit.solid"},
};

constexpr f32 kRadians = 3.14159265358979f / 180.0f;
constexpr f32 kLayerThumb = 20.0f;

/// A combo over an enum's values, named by @p keys in value order. A value past
/// them, which a newer file may hold, shows as its number. True on a pick.
template <class E>
bool EnumCombo(const char* label, E& value, std::span<const char* const> keys) {
    const u32 current = static_cast<u32>(value);
    char raw[16];
    std::snprintf(raw, sizeof(raw), "%u", current);
    bool picked = false;
    if (ImGui::BeginCombo(label, current < keys.size() ? T(keys[current]) : raw)) {
        for (u32 i = 0; i < keys.size(); ++i) {
            if (ImGui::Selectable(T(keys[i]), i == current) && i != current) {
                value = static_cast<E>(i);
                picked = true;
            }
        }
        ImGui::EndCombo();
    }
    return picked;
}

const char* KindKey(const native::M3Material& block) {
    return std::visit(
        [](const auto& body) -> const char* {
            using B = std::decay_t<decltype(body)>;
            if constexpr (std::is_same_v<B, native::M3Standard>)
                return "mat.m3.kind.standard";
            else if constexpr (std::is_same_v<B, native::M3Composite>)
                return "mat.m3.kind.composite";
            else if constexpr (std::is_same_v<B, native::M3Displacement>)
                return "mat.m3.kind.displacement";
            else if constexpr (std::is_same_v<B, native::M3Terrain>)
                return "mat.m3.kind.terrain";
            else if constexpr (std::is_same_v<B, native::M3Volume>)
                return "mat.m3.kind.volume";
            else if constexpr (std::is_same_v<B, native::M3VolumeNoise>)
                return "mat.m3.kind.volume_noise";
            else if constexpr (std::is_same_v<B, native::M3Creep>)
                return "mat.m3.kind.creep";
            else if constexpr (std::is_same_v<B, native::M3Stb>)
                return "mat.m3.kind.splat_bake";
            else if constexpr (std::is_same_v<B, native::M3Reflection>)
                return "mat.m3.kind.reflection";
            else if constexpr (std::is_same_v<B, native::M3LensFlare>)
                return "mat.m3.kind.lens_flare";
            else
                return "mat.m3.kind.madd";
        },
        block.body);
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

// ---- The forms --------------------------------------------------------------------

void MaterialPanel::BuildM3MaterialForm(edit::EditSession& session, u32 slot, u32 material,
                                        const native::M3Material& block) {
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    if (formSlot_ != slot) {
        formSlot_ = slot;
        m3Slot_ = 0;
        nameBuffer_ = model.materialSlots[slot];
    }
    if (!ImGui::IsAnyItemActive() && nameBuffer_ != model.materialSlots[slot])
        nameBuffer_ = model.materialSlots[slot];

    ImGui::SeparatorText(T("mat.section.material"));
    BuildMaterialName(session, slot);
    ImGui::LabelText(T("mat.m3.kind"), "%s", T(KindKey(block)));
    ImGui::LabelText(T("mat.field.source_version"), "%u", block.sourceVersion);
    if (std::holds_alternative<native::M3Standard>(block.body))
        BuildM3StandardForm(session, material, block);
    else if (std::holds_alternative<native::M3Composite>(block.body))
        BuildM3CompositeForm(session, slot, material, block);
    else if (std::holds_alternative<native::M3DataDriven>(block.body))
        BuildMaddView(session, material, block);
    else
        ImGui::TextWrapped("%s", T("mat.m3.other"));
}

void MaterialPanel::BuildM3StandardForm(edit::EditSession& session, u32 material, const native::M3Material& block) {
    const native::M3Standard& standard = std::get<native::M3Standard>(block.body);
    // Each field edits a copy of the block, written whole.
    native::M3Material edited = block;
    native::M3Standard& s = std::get<native::M3Standard>(edited.body);
    const auto reset = [&] { edited = block; };

    if (EnumCombo(T("mat.m3.class"), s.materialClass, kClassKeys))
        DiscreteWrite(session, material, edited);
    reset();
    if (EnumCombo(T("mat.field.filter_mode"), s.blendMode, kBlendKeys))
        DiscreteWrite(session, material, edited);
    reset();
    {
        int priority = s.priority;
        const bool changed = ImGui::DragInt(T("mat.m3.priority"), &priority, 0.2f);
        s.priority = priority;
        ContinuousWrite(session, material, changed, edited);
    }
    reset();
    {
        const bool changed = ImGui::DragFloat(T("mat.m3.specular"), &s.specularExponent, 0.1f, 0.0f, 512.0f, "%.2f");
        ContinuousWrite(session, material, changed, edited);
    }
    reset();
    if (EnumCombo(T("mat.m3.specular_mode"), s.specularMode, kSpecularModeKeys))
        DiscreteWrite(session, material, edited);
    reset();
    {
        int threshold = static_cast<int>(s.alphaTestThreshold);
        const bool changed = ImGui::DragInt(T("mat.m3.alpha_test"), &threshold, 0.5f, 0, 255);
        s.alphaTestThreshold = static_cast<u32>(std::clamp(threshold, 0, 255));
        ContinuousWrite(session, material, changed, edited);
    }
    reset();
    {
        const bool changed =
            ImGui::DragFloat(T("mat.m3.depth_falloff"), &s.depthBlendFalloff, 0.01f, 0.0f, 100.0f, "%.3f");
        ContinuousWrite(session, material, changed, edited);
    }
    reset();

    if (ImGui::TreeNode(T("mat.m3.section.hdr"))) {
        const auto multiplier = [&](const char* key, f32 native::M3Standard::*field, bool absent) {
            reset();
            ImGui::BeginDisabled(absent);
            const bool changed = ImGui::DragFloat(T(key), &(s.*field), 0.01f, 0.0f, 64.0f, "%.3f");
            ImGui::EndDisabled();
            if (absent)
                ImGui::SetItemTooltip("%s", T("mat.m3.hdr.heroes"));
            ContinuousWrite(session, material, changed, edited);
        };
        // Heroes writes `MAT_` v19, which has no environment terms.
        const bool heroes = session.Profile() == wem::ProfileId::Heroes;
        multiplier("mat.m3.hdr.specular", &native::M3Standard::hdrSpecularMultiplier, false);
        multiplier("mat.m3.hdr.emissive", &native::M3Standard::hdrEmissiveMultiplier, false);
        multiplier("mat.m3.hdr.env_constant", &native::M3Standard::hdrEnvironmentConstant, heroes);
        multiplier("mat.m3.hdr.env_diffuse", &native::M3Standard::hdrEnvironmentDiffuse, heroes);
        multiplier("mat.m3.hdr.env_specular", &native::M3Standard::hdrEnvironmentSpecular, heroes);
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
        if (changed) {
            s.flags = static_cast<native::M3MaterialFlag>(word);
            DiscreteWrite(session, material, edited);
        }
        ImGui::TreePop();
    }
    reset();

    if (ImGui::TreeNode(T("mat.m3.section.ops"))) {
        if (EnumCombo(T("mat.m3.op.layer"), s.layerBlendMode, kOpKeys))
            DiscreteWrite(session, material, edited);
        reset();
        if (EnumCombo(T("mat.m3.op.emissive1"), s.emissiveBlendMode1, kOpKeys))
            DiscreteWrite(session, material, edited);
        reset();
        if (EnumCombo(T("mat.m3.op.emissive2"), s.emissiveBlendMode2, kOpKeys))
            DiscreteWrite(session, material, edited);
        ImGui::TreePop();
    }
    reset();

    // ---- The eighteen layers ----
    const wem::Document& document = session.Document();
    const std::span<const edit::M3LayerSlot> slots = edit::M3LayerSlots();
    ImGui::SeparatorText(T("mat.section.layers"));
    m3Slot_ = std::min<u32>(m3Slot_, static_cast<u32>(slots.size()) - 1u);
    for (u32 i = 0; i < slots.size(); ++i) {
        const std::optional<native::M3TextureLayer>& layer = standard.*slots[i].layer;
        char row[32];
        std::snprintf(row, sizeof(row), "##m3slot%u", i);
        if (ImGui::Selectable(row, m3Slot_ == i, ImGuiSelectableFlags_AllowOverlap, ImVec2(0.0f, kLayerThumb)))
            m3Slot_ = i;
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

    std::optional<native::M3TextureLayer>& picked = s.*slots[m3Slot_].layer;
    if (!picked) {
        // Over the diffuse's texture, or the first: a slot is filled with a
        // layer as the export makes a fresh one.
        u32 texture = standard.diffuseLayer ? TextureNamed(document, standard.diffuseLayer->texturePath) : 0u;
        texture = texture < document.textures.size() ? texture : 0u;
        ImGui::BeginDisabled(document.textures.empty());
        if (ImGui::SmallButton(T("mat.m3.slot.fill"))) {
            picked = edit::FreshM3Layer(document, session.ModelIndex(), session.Profile(), texture);
            DiscreteWrite(session, material, edited);
        }
        ImGui::EndDisabled();
        ImGui::SetItemTooltip("%s", T(document.textures.empty() ? "mat.new.no_texture" : "mat.m3.slot.fill.tip"));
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
    const auto member = edit::M3LayerSlots()[m3Slot_].layer;
    native::M3Material edited = block;
    const auto layerOf = [&]() -> native::M3TextureLayer& {
        return *(std::get<native::M3Standard>(edited.body).*member);
    };
    const native::M3TextureLayer& layer = *(std::get<native::M3Standard>(block.body).*member);
    const auto reset = [&] { edited = block; };
    ImGui::PushID("m3layer");
    ImGui::SeparatorText(T(edit::M3LayerSlots()[m3Slot_].key));

    u32 texture = TextureNamed(document, layer.texturePath);
    if (TexturePicker("##m3texture", document, texture) && texture < document.textures.size()) {
        layerOf().texturePath = document.textures[texture].path;
        DiscreteWrite(session, material, edited);
    }
    reset();
    if (EnumCombo(T("mat.m3.layer.uv_mapping"), layerOf().uvMapping, kUvKeys))
        DiscreteWrite(session, material, edited);
    reset();
    if (EnumCombo(T("mat.m3.layer.channels"), layerOf().colorType, kChannelKeys))
        DiscreteWrite(session, material, edited);
    reset();
    {
        const bool changed =
            ImGui::DragFloat(T("mat.field.alpha"), &layerOf().mapAlpha.initValue, 0.01f, 0.0f, 1.0f, "%.3f");
        ContinuousWrite(session, material, changed, edited);
        KeyedBadge(Keyed(layer.mapAlpha));
    }
    reset();
    {
        f32 rgba[4];
        ToRgba(layer.color.initValue, rgba);
        const bool changed = ImGui::ColorEdit4(T("mat.m3.layer.colour"), rgba);
        layerOf().color.initValue = FromRgba(rgba);
        ContinuousWrite(session, material, changed, edited);
        KeyedBadge(Keyed(layer.color));
    }
    reset();
    {
        const bool changed = ImGui::DragFloat(T("mat.m3.layer.rgb_multiply"), &layerOf().rgbMultiply.initValue,
                                              0.01f, 0.0f, 16.0f, "%.3f");
        ContinuousWrite(session, material, changed, edited);
        KeyedBadge(Keyed(layer.rgbMultiply));
    }
    reset();
    {
        const bool changed = ImGui::DragFloat(T("mat.m3.layer.rgb_add"), &layerOf().rgbAdd.initValue, 0.01f,
                                              -16.0f, 16.0f, "%.3f");
        ContinuousWrite(session, material, changed, edited);
        KeyedBadge(Keyed(layer.rgbAdd));
    }
    reset();
    {
        f32 offset[2] = {layer.uvOffset.initValue.x, layer.uvOffset.initValue.y};
        const bool changed = ImGui::DragFloat2(T("mat.m3.layer.offset"), offset, 0.005f, -64.0f, 64.0f, "%.3f");
        layerOf().uvOffset.initValue = Vector2f(offset[0], offset[1]);
        ContinuousWrite(session, material, changed, edited);
        KeyedBadge(Keyed(layer.uvOffset));
    }
    reset();
    {
        // Turned about Z alone: the other two angles move a third coordinate
        // no layer here samples.
        f32 degrees = layer.uvAngle.initValue.z / kRadians;
        const bool changed = ImGui::DragFloat(T("mat.m3.layer.angle"), &degrees, 0.5f, -360.0f, 360.0f, "%.1f");
        layerOf().uvAngle.initValue.z = degrees * kRadians;
        ContinuousWrite(session, material, changed, edited);
        KeyedBadge(Keyed(layer.uvAngle));
    }
    reset();
    {
        f32 tiling[2] = {layer.uvTiling.initValue.x, layer.uvTiling.initValue.y};
        const bool changed = ImGui::DragFloat2(T("mat.m3.layer.tiling"), tiling, 0.01f, -64.0f, 64.0f, "%.3f");
        layerOf().uvTiling.initValue = Vector2f(tiling[0], tiling[1]);
        ContinuousWrite(session, material, changed, edited);
        KeyedBadge(Keyed(layer.uvTiling));
    }
    reset();
    {
        int cells[2] = {static_cast<int>(layer.flipbookRows), static_cast<int>(layer.flipbookColumns)};
        const bool changed = ImGui::DragInt2(T("mat.m3.layer.flipbook"), cells, 0.1f, 0, 64);
        layerOf().flipbookRows = static_cast<u32>(std::max(cells[0], 0));
        layerOf().flipbookColumns = static_cast<u32>(std::max(cells[1], 0));
        ContinuousWrite(session, material, changed, edited);
        KeyedBadge(Keyed(layer.currentFrame));
    }
    reset();
    if (ImGui::TreeNode(T("mat.m3.layer.flags"))) {
        u32 word = static_cast<u32>(layer.flags);
        bool changed = false;
        for (const Bit& bit : kLayerBits)
            changed |= BitCheckbox(bit, word);
        changed |= HexWord(T("mat.field.raw_flags"), word);
        if (changed) {
            layerOf().flags = static_cast<native::M3TextureLayerFlag>(word);
            DiscreteWrite(session, material, edited);
        }
        ImGui::TreePop();
    }
    ImGui::PopID();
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
    }
    // A section draws another material of the model: a Standard one, never
    // this composite or another.
    const wem::ProfileMaterialSet* set = model.setFor(session.Profile());
    const auto standardAt = [&](u32 at) {
        if (!set || at >= set->slotBindings.size() || set->slotBindings[at].byLook.empty())
            return false;
        const u32 bound = set->slotBindings[at].byLook[0];
        const auto* other =
            bound < set->materials.size() ? std::get_if<native::M3Material>(&set->materials[bound].Native()) : nullptr;
        return other && std::holds_alternative<native::M3Standard>(other->body);
    };
    ImGui::SeparatorText(T("mat.m3.composite.sections"));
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
        if (ImGui::BeginCombo(T("mat.m3.composite.material"), shown)) {
            for (u32 at = 0; at < model.materialSlots.size(); ++at) {
                if (at == slot || !standardAt(at))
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
            const bool changed = ImGui::DragFloat(T("mat.field.alpha"), &c.sections[k].mapMultiplier.initValue,
                                                  0.01f, 0.0f, 1.0f, "%.3f");
            ContinuousWrite(session, material, changed, edited);
            KeyedBadge(Keyed(section.mapMultiplier));
        }
        reset();
        if (ImGui::SmallButton(T("mat.m3.composite.remove"))) {
            c.sections.erase(c.sections.begin() + k);
            DiscreteWrite(session, material, edited);
            ImGui::PopID();
            return;
        }
        ImGui::PopID();
    }
    reset();
    u32 first = 0;
    while (first < model.materialSlots.size() && (first == slot || !standardAt(first)))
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
