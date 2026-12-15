#pragma once

// ============================================================================
// The rows of the Physics workspace's Select from List
// (EDIT_MODE_PHYSICS_REDESIGN.md §6): device-free, so the gate reads them
// without a window.
//
// Three views. *Ragdoll* has a row per link -- a body, and on the same row the
// joint that holds it -- nested by joints under a heading per rig, then *Not
// in a ragdoll*. *Bones* is the node tree, each row carrying its body and
// joint. *Flat* is two tables, Bodies and Joints. Every view ends with the
// model's force fields (§25.3).
//
// A row can be two targets: its joint column picks the joint, the rest of it
// the body. The search matches the words a row shows, translated, so a German
// list is searched in German.
// ============================================================================

#include "edit/physics_select.h"
#include "whiteout/flakes/types.h"

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes::i18n {
struct FormatArg;
}

namespace whiteout::flakes::edit {

enum class PhysicsListView : u8 { Ragdoll, Bones, Flat, Count };

/// What the list keeps (§6.4).
struct PhysicsListFilter {
    std::string search;
    /// A row's translated words as written, for the search to match what is
    /// typed (i18n::Unshape); none when they are drawn as written.
    std::string (*plain)(std::string_view) = nullptr;
    /// A catalog value with its arguments in (i18n::FormatArgs), for a
    /// heading's counts; none leaves them out.
    std::string (*format)(const char* key, std::span<const i18n::FormatArg> args) = nullptr;
    /// The kind toggles. In *Flat* they pick the tables; in the other views a
    /// row with none of the shown kinds' records is dropped, and a column of a
    /// hidden kind is blank.
    bool bodies = true;
    bool joints = true;
    bool bones = false;
    /// The rows touching the selection (the Behavior Editor's *Filter By
    /// Selected Bones*).
    bool selectedOnly = false;
    /// The rows @p problems names; none when there are no problems to show.
    bool problemsOnly = false;
};

struct PhysicsListRow {
    enum class Kind : u8 { Heading, Link, Bone, Body, Joint, Force } kind = Kind::Link;
    u32 depth = 0;
    /// What a click on the row picks; none for a heading that names nothing.
    std::optional<PhysicsPick> pick;
    /// What a click in the joint column picks.
    std::optional<PhysicsPick> jointPick;
    /// The columns' words, translated.
    std::string name;
    std::string joint;
    std::string shape;
    std::string state;
    /// A heading's counts.
    std::string detail;
    f32 mass = 0.0f;
    bool weighed = false;
    /// The lock of what the row's lock mark toggles: its body, or a joint
    /// row's joint.
    bool locked = false;
    bool lockable = false;
};

/// @p model's rows in @p view, filtered by @p filter against @p selection
/// and, for *Problems only*, @p problems. A heading with nothing left under it
/// is dropped. @p tr looks up a catalog key.
/// A body's State is read as @p game, the document's, reads it.
std::vector<PhysicsListRow> BuildPhysicsRows(const wem::Model& model, PhysicsListView view,
                                             const PhysicsListFilter& filter, const PhysicsSelection& selection,
                                             const char* (*tr)(const char*),
                                             std::span<const PhysicsPick> problems = {},
                                             wem::Game game = wem::Game::Warcraft);

/// The words a joint's column shows (§6.3): its kind and its range in degrees.
std::string JointWords(const wem::PhysicsJoint& joint, const char* (*tr)(const char*));
/// A mass in three figures, a thousand's steps as k, M and G: a Warcraft III
/// figure weighs tens of millions of its own units, and the column is for
/// comparing, not for reading off.
std::string MassWords(f32 mass);

/// Catalog keys for a joint's kind, a shape's kind, a body's state and a rig's
/// start, which the list, the inspector and the wheel all show.
const char* JointKindKey(wem::JointKind kind);
const char* ShapeKindKey(wem::PhysicsShapeKind kind);
/// `physics_tune.h`'s, which reaches this header through `physics_edits.h`.
enum class BodyState : u8;
const char* BodyStateKey(BodyState state);
const char* BodyStateKey(const wem::PhysicsBody& body);
/// A StarCraft II material preset's name key, `physics.material.<id>`.
std::string MaterialKey(u32 preset);
const char* RigStartKey(wem::RigStart start);

} // namespace whiteout::flakes::edit
