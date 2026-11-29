#pragma once

// ============================================================================
// What the physics commands share (physics_commands.cpp says what they do): how
// a call names records and states fields, the frame a verb runs in, and the
// schemas' common fragments. Private to edit/commands/physics_command*.
// ============================================================================

#include "edit/anim_entries.h"
#include "edit/commands/command_args.h"
#include "edit/commands/command_registry.h"
#include "edit/commands/reflect_json.h"
#include "edit/edit_session.h"
#include "edit/node_edits.h"
#include "edit/physics_create.h"
#include "edit/physics_edits.h"
#include "edit/physics_problems.h"
#include "edit/physics_select.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/gltf/json.h>
#include <whiteout/models/wem/document.h>

#include <functional>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes::edit::commands {

// The families, each adding its commands in the order the list had them.
void RegisterPhysicsBodyCommands(CommandRegistry& r);
void RegisterPhysicsJointCommands(CommandRegistry& r);
void RegisterPhysicsRigCommands(CommandRegistry& r);
void RegisterPhysicsClothCommands(CommandRegistry& r);
void RegisterPhysicsForceCommands(CommandRegistry& r);
void RegisterPhysicsSimCommands(CommandRegistry& r);
void RegisterPhysicsQueryCommands(CommandRegistry& r);
/// `physics_sim_test`, last in the list.
void RegisterPhysicsTestCommand(CommandRegistry& r);

namespace physics_frame {

using Kind = PhysicsPick::Kind;
inline constexpr f32 kDegree = 0.017453293f;

// ---- Reading a call --------------------------------------------------------------

/// One id or a list of them.
std::vector<u32> IdsOf(const json::Value* value);

/// The picks a call names, as the workspace's selection: bones by handle,
/// records by id. False, with @p error, for a handle or an id that names
/// nothing.
bool PicksOf(EditSession& session, const json::Value& json, PhysicsSelection& picks, std::string& error);

/// What @p need takes of the call's picks: node indices for bones, record
/// ids otherwise. Empty, with @p error, when they give none.
std::vector<u32> Resolved(EditSession& session, const json::Value& json, PhysicsNeed need, std::string& error);

/// An enum of @p json[@p key] by its WEM name (`ToString`), or @p fallback.
template <class E>
bool WemEnum(const json::Value& json, const char* key, E& out, std::string& error) {
    const json::Value* given = json.find(key);
    if (!given || given->isNull())
        return true;
    std::string why;
    if (!reflect_json::EnumFromJson(*given, out, why)) {
        error = std::string(key) + " " + why;
        return false;
    }
    return true;
}

/// A shape or a collider's own frame from `translate` and `rotate` (degrees),
/// in its bone's frame: easier to state than a matrix.
bool FrameArgs(EditSession& session, const json::Value& json, Matrix44f& frame, std::string& error);

/// @p json without @p keys: what is left to patch onto a record.
json::Value Without(const json::Value& json, std::initializer_list<std::string_view> keys);

/// The Create tab's form, from the call (§7.2): the material by preset id
/// or name, the state, and how a new body joins.
bool FormOf(EditSession& session, const json::Value& json, PhysicsCreateForm& form, std::string& error);

u32 ClipArg(Args& args, const EditSession& session);

// ---- The answer ----------------------------------------------------------------------

std::string Sentence(const PhysicsProblem& problem);

json::Value ProblemRow(const EditSession& session, const PhysicsProblem& problem, usize index);

/// What a verb hands back: its entry, and why it did nothing when it did.
struct Outcome {
    PhysicsEdit physics;
    AnimEdit anim;
    NodeAddEdit added;
    NodeRemoveEdit removed;
    /// A refusal; empty when an empty entry means "already so".
    std::string why;
    /// A line of its own the answer adds.
    std::string note;
    json::Value data = json::Value::object();
};

using Verb = std::function<Outcome(wem::Document& document, u32 model)>;

/// Runs @p verb as one call: the Problems before and after, the entry
/// committed with Symmetric as the call asks, and what it made.
CommandResult Run(CommandContext& context, const json::Value& json, const std::string& done, const Verb& verb);
/// A verb over the records the call resolves to by @p need.
CommandResult OverPicks(CommandContext& context, const json::Value& json, PhysicsNeed need, const std::string& done,
                        const std::function<Outcome(wem::Document&, u32, const std::vector<u32>&)>& verb);
/// A verb whose empty entry is a refusal, worded by the workspace's key.
Outcome Refused(const char* key);
Outcome Failed(std::string why);

// ---- Schemas -----------------------------------------------------------------------------

inline constexpr const char* kPicks =
    R"("bones":{"description":"Bone handles; a bone gives its bodies and the joints above them."},
       "bodies":{"description":"Body ids (physics_query lists them)."},
       "joints":{"description":"Joint ids."},
       "rigs":{"description":"Rig ids: a rig gives its members."},
       "colliders":{"description":"Cloth collider ids."},
       "cloths":{"description":"Cloth ids."},
       "symmetric":{"type":"boolean","default":false,"description":"Restate the edit on the mirror side too."})";

inline constexpr const char* kForm =
    R"("material":{"description":"A StarCraft II preset's id or name (Flesh, Metal Light, ...)."},
       "state":{"type":"string","enum":["dynamic","follows","static","inherit"]},
       "join":{"type":"boolean","default":true,"description":"Join a new body to the body above it."},
       "joint_kind":{"type":"string","enum":["spherical","revolute","coneTwist","weld","prismatic","distance"]},
       "range":{"type":"string","enum":["stiff","normal","loose","free","by_role"]},
       "pivot":{"type":"string","enum":["child","parent","contact"]},
       "collide":{"type":"boolean"},
       "hull_points":{"type":"integer","minimum":4,"maximum":64},
       "rig_name":{"type":"string"},
       "by_hand":{"type":"boolean","description":"Refuse a bone with no body instead of fitting it one."},
       "into":{"type":"object","description":"Which ragdoll what is made goes in: {\"ragdoll\": a rig id, \"new\" or \"none\", \"starts\": on_death|always|animated|never (for new)}. Absent: the ragdoll either end is in, else the On-death one, else a new one."})";

std::string Schema(std::string properties, const char* required = "");

} // namespace physics_frame
} // namespace whiteout::flakes::edit::commands
