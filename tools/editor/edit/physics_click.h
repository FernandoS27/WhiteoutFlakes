#pragma once

// ============================================================================
// What a click in Rig does with a tool lit (EDIT_MODE_PHYSICS_MODES_REDESIGN.md
// §5.2), device-free: the overlay finds what is under the pointer, this says
// whether the click drags a handle, makes, or picks, and the gate drives it
// without ImGui.
//
// With Body lit, in this order: a handle or the gizmo drags; a bare bone's
// dot makes, ahead of a body it stands inside; a body, a joint's marker or a
// field picks; the skin makes on a bare bone and picks a bodied one's body;
// nothing is nothing. Shift and Ctrl pick and never make. A drag makes only
// where a click would. With Joint lit a body or a bone names an end, and a
// joint's marker picks. With Field lit a field or a joint's marker picks and
// anything else is where the field goes: a body is a place for a field, not
// a thing to pick, or a ragdoll with every bone bodied would have no place.
// ============================================================================

#include "edit/physics_select.h"
#include "whiteout/flakes/types.h"

namespace whiteout::flakes::edit {

/// Rig's tools (§5.2). Auto ragdoll is a section of the panel, not a click.
enum class PhysicsTool : u8 { None, Body, Joint, Field, Auto };

/// What is under the pointer when the button goes down.
struct ToolClickHits {
    /// A shape's or a limit's handle, or the gizmo.
    bool handle = false;
    /// The nearest bone dot under the pointer that has no body.
    u32 bareBone = wem::kInvalidNode;
    /// The first record along the ray, or a marker: a body, a joint, a field;
    /// and a body's bone.
    std::optional<PhysicsPick> record;
    u32 recordBone = wem::kInvalidNode;
    /// The bone the skin under the pointer names (`RestSkin::BoneAt`), and
    /// its first body, 0 when it has none.
    u32 skinBone = wem::kInvalidNode;
    u32 skinBody = 0;
};

enum class ToolClickKind : u8 {
    Handle,  ///< The handle or the gizmo has it.
    Make,    ///< The tool takes it: @ref ToolClick::bone (none for a field on nothing), or
             ///< @ref ToolClick::pick for a joint's end.
    Pick,    ///< The pick has it: @ref ToolClick::pick.
    Marquee, ///< A box or a lasso from where it started.
    Nothing,
};

struct ToolClick {
    ToolClickKind kind = ToolClickKind::Nothing;
    u32 bone = wem::kInvalidNode;
    PhysicsPick pick;
};

/// What a press with @p tool lit does over @p hits: a click, or with @p drag
/// one that moved before it let go.
ToolClick ClickWithTool(const ToolClickHits& hits, PhysicsTool tool, bool shift, bool ctrl, bool drag);

} // namespace whiteout::flakes::edit
