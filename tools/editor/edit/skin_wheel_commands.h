#pragma once

// ============================================================================
// The Skin wheel's rings (EDIT_MODE_SKIN_UX_DESIGN.md §4), device-free.
//
// For a given state this says what every ring and submenu holds: the eight
// sectors in order, the list under them, which are refused and why, which are
// toggles and which way, and which fire without closing the ring. The wiring
// (`ui/skin_wheel`) turns each into a `WheelEntry` and runs what fires; this
// half is what the gate drives, as `edit/wheel_commands` is for the node wheel.
//
// Three directions mean the same in every ring, so they are learnt once: S is
// Bones Here ▸, NW is View ▸, and N is the ring's main verb. A refused sector
// is dim and says why; it is never absent, so no direction moves.
// ============================================================================

#include "edit/edit_session.h"
#include "edit/skin_brush.h"
#include "edit/skin_state.h"
#include "icon.h"
#include "wheel_check.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/geometry/skin.h>
#include <whiteout/models/wem/nodes/tree.h>

#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes::edit {

/// Which first ring a right click opens (§4.1). Decided when it opens and not
/// changed while it is up.
enum class SkinRing : u8 { Selection, Empty, Paint };

/// A second ring, in `WheelPopup`'s numbering: 0 is none.
enum class SkinSubmenu : u8 { None = 0, SetWeight, Select, BonesHere, Replace, View, Auto, Tool, Brush };

/// What an entry runs. One id space over every ring, so the dispatch can be
/// checked against all of it; the rows that name something -- a bone, a set, a
/// value -- carry which one as the argument (@ref PackSkinWheel).
enum class SkinWheelCommand : u8 {
    None = 0,
    // The Selection ring, and its list.
    Rigid,
    Smooth,
    MirrorWeights,
    Normalize,
    Prune,
    Limit,
    Unify,
    Soften,
    RemoveBone,
    CopyWeights,
    PasteWeights,
    PasteNearest,
    Hide,
    Isolate,
    Frame,
    LockPoints,
    UnlockPoints,
    // Set Weight ▸: the value in hundredths, and the two steps.
    SetWeight,
    AddTenth,
    SubtractTenth,
    // Select ▸, and a saved set by its index in the state's list.
    SelectAll,
    SelectNone,
    SelectInvert,
    Grow,
    Shrink,
    Islands,
    Loop,
    Ring,
    SelectByBone,
    SelectMirror,
    RecallSet,
    // A bone to make primary (Bones Here ▸), or to hand the primary's weight
    // to (Replace ▸).
    PickBone,
    ReplaceWith,
    // View ▸: a `core::WeightViewMode`, the contours, the points shown, the
    // hidden meshes.
    SetView,
    Contours,
    PointsShown,
    HiddenMeshes,
    // View ▸'s tail: the rig as this workspace draws it. Its own Bones and
    // Depth (an `edit::SkeletonDepth`), then the shared node view's emphasis
    // rows, by their `wheel::ShowRow`.
    ShowBones,
    ShowDepth,
    ShowRig,
    // The Empty ring, and its list.
    Generate,       ///< 0 Heat, 1 Geodesic, 2 Envelopes, 3 Rigid per Island.
    ShowAll,
    MirrorModel,
    SetTool,        ///< A `SkinTool`.
    FrameAll,
    SelectProblem,  ///< A `SkinProblem` bit.
    // The Paint ring, Brush ▸ and the strength rows.
    BrushMode,      ///< A `BrushMode`.
    Symmetry,
    FrontFaces,
    Through,
    PaintLimit,
    Falloff,        ///< A `BrushFalloff`.
    Strength,       ///< Hundredths.
    Count,
};

/// The Auto ▸ methods, in their sectors' order.
enum class SkinAutoMethod : u8 { Heat = 0, Geodesic, Envelopes, RigidPerIsland };

/// A command and its argument in one `WheelEntry::id`.
constexpr u32 PackSkinWheel(SkinWheelCommand command, u32 arg = 0) {
    return (static_cast<u32>(command) << 24) | (arg & 0x00FFFFFFu);
}
constexpr SkinWheelCommand SkinWheelCommandOf(u32 id) {
    return static_cast<SkinWheelCommand>(id >> 24);
}
constexpr u32 SkinWheelArgOf(u32 id) {
    return id & 0x00FFFFFFu;
}

/// One bone a ring offers: Bones Here ▸ and Replace ▸.
struct SkinWheelBone {
    u32 node = ::whiteout::models::wem::kInvalidNode;
    std::string name;
    /// Its weight on the point, or across the selection; below zero for a bone
    /// offered for its place in the tree rather than for a weight it holds.
    f32 weight = -1.0f;
    /// A packed colour, r | g<<8 | b<<16, as the views draw the bone.
    u32 colour = 0;
};

/// Everything a ring reads, so the gate needs no ImGui and no session.
struct SkinWheelState {
    /// Looks a catalog key up. The identity by default, which is what the
    /// gate uses: it compares ids and states, never text.
    const char* (*tr)(const char* key) = [](const char* key) { return key; };

    SkinTool tool = SkinTool::Select;
    bool selection = false;
    u32 primary = ::whiteout::models::wem::kInvalidNode;
    std::string primaryName;
    BrushState brush;
    SkinViewOptions view;
    /// The shared node view's emphasis, which View ▸ lists under Skin's own
    /// Bones and Depth (VIEWPORT_MENU_REDESIGN.md §8.7).
    u8 hierarchyRadius = 1;
    bool dimUnrelated = true;
    bool isolateFocus = false;
    bool anyHidden = false;
    bool clipboard = false;
    /// Soften needs a far bone to blend to (§9.4).
    bool softenPartner = false;
    /// The saved selection sets, by name.
    std::vector<std::string> sets;
    /// Per `SkinProblem` kind, how many points carry it.
    std::vector<u32> problems;
    /// Bones Here ▸, as `BonesHere` found them when the wheel opened.
    std::vector<SkinWheelBone> here;
    /// Replace ▸: the bones the selection carries other than the primary,
    /// heaviest first.
    std::vector<SkinWheelBone> carried;
};

/// One sector or row, finished: labels and notes already looked up.
struct SkinWheelItem {
    ui::Icon icon = ui::Icon::None;
    std::string label;
    bool enabled = true;
    /// Said beside the pointer while hovered; empty when there is nothing.
    std::string note;
    tools::WheelCheck check = tools::WheelCheck::None;
    /// A packed bone colour, drawn as a dot; 0 draws none.
    u32 swatch = 0;
    SkinSubmenu opens = SkinSubmenu::None;
    u32 id = 0;
    bool sticky = false;
};

/// A ring: its sectors, then the list rows under it.
struct SkinWheelRing {
    std::vector<SkinWheelItem> items;
    i32 sectors = 0;
};

/// §4.1: Paint while the Paint tool is up, else Selection or Empty.
SkinRing SkinRingFor(SkinTool tool, bool selection);

SkinWheelRing BuildSkinRing(SkinRing ring, const SkinWheelState& state);
SkinWheelRing BuildSkinSubmenu(SkinSubmenu submenu, const SkinWheelState& state);

/// Bones Here ▸ (§4.3), built once as the wheel opens, from what is under its
/// centre: the bone marker there, then the point's influences heaviest first,
/// then the dominant bone's parent and child bones (the point's heaviest bone,
/// or the marker over no point), then @p recent's first.
/// Nothing repeats, a node that takes no weight is skipped, and there are at
/// most eight. Over nothing -- no marker, no influence -- it is @p recent.
///
/// The answer's `weight` is the point's for the bones it carries, and below
/// zero for the rest. Names and colours are the caller's to fill.
std::vector<SkinWheelBone> BonesHere(const ::whiteout::models::wem::NodeTree& tree,
                                     std::span<const ::whiteout::models::wem::geom::Influence> point,
                                     u32 marker, std::span<const u32> recent);

/// The most a Bones Here ▸ or Replace ▸ ring holds as sectors.
inline constexpr usize kSkinWheelBones = 8;

} // namespace whiteout::flakes::edit
