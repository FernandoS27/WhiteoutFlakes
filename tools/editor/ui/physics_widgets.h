#pragma once

// The words and widgets the Physics panels share: the host panel, the
// inspector, and the panels each mode draws.

#include "ui/form_kit.h"
#include "whiteout/flakes/types.h"

#include <imgui.h>
#include <whiteout/models/wem/physics/physics.h>

#include <string>
#include <vector>

namespace whiteout::flakes {

namespace ui {
enum class Icon; // imgui_ribbon.h
}

namespace edit {
enum class RangePreset : u8;
enum class JoinPivot : u8;
enum class JointFrameOp : u8; // physics_tune.h
} // namespace edit

namespace physics_ui {

inline constexpr f32 kLabelWidth = 96.0f;
inline constexpr f32 kDegrees = 180.0f / 3.14159265f;

inline constexpr const char* kRangeKeys[] = {"physics.range.stiff", "physics.range.normal", "physics.range.loose",
                                             "physics.range.free", "physics.range.by_role"};
inline constexpr const char* kPivotKeys[] = {"physics.pivot.child", "physics.pivot.parent", "physics.pivot.contact"};

inline const char* RangeKey(edit::RangePreset preset) {
    return kRangeKeys[static_cast<usize>(preset)];
}

inline const char* PivotKey(edit::JoinPivot pivot) {
    return kPivotKeys[static_cast<usize>(pivot)];
}

using form_kit::T;
using form_kit::Id;
using form_kit::Note;
using form_kit::LitButton;

const char* StartKey(::whiteout::models::wem::RigStart start);
std::string NodeName(const ::whiteout::models::wem::NodeTree& tree, u32 node);
bool Contains(const std::vector<u32>& ids, u32 id);
const char* CageKindKey(::whiteout::models::wem::ClothCageKind kind);
const char* BakeIntoKey(::whiteout::models::wem::ClothBakeInto into);
const char* JointKey(::whiteout::models::wem::JointKind kind);
/// What each Pivot & axes button does (§13.6).
const char* ReframeTip(edit::JointFrameOp op);
/// The force channels of @p mask as toggles (R§25.2); a channel in @p mixed,
/// which the picks disagree on, is marked and unlit. The bit clicked, or -1.
i32 ChannelGridOf(u32 mask, u32 mixed);
/// The cloth bones as a line of names and a ▾ that ticks bones in and out,
/// filtered as typed. True when @p bones changed.
bool BoneChecklist(const char* key, const ::whiteout::models::wem::NodeTree& tree, std::vector<u32>& bones,
                   const char* none);
/// A lit button with @p icon before its word.
bool GlyphButton(const char* label, ui::Icon icon, bool lit, ImVec2 size);
/// The tooltip of the item just drawn: @p refusal when it cannot run, else @p tip.
void TipOrRefusal(const char* tip, const char* refusal);

/// A combo over @p count values of @p E, each named by @p key. True on a pick.
template <class E>
bool EnumCombo(const char* label, E& value, u32 count, const char* (*key)(E)) {
    bool picked = false;
    if (ImGui::BeginCombo(label, T(key(value)))) {
        for (u32 k = 0; k < count; ++k) {
            const E option = static_cast<E>(k);
            if (ImGui::Selectable(Id(key(option)).c_str(), option == value) && option != value) {
                value = option;
                picked = true;
            }
        }
        ImGui::EndCombo();
    }
    return picked;
}

} // namespace physics_ui

} // namespace whiteout::flakes
