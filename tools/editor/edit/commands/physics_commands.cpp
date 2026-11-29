// Physics as commands (MCP_NEXT_PLAN.md Phase 4): the Physics workspace's
// verbs -- Create, Ragdoll, Edit, Cloth, Forces, Simulate -- over the functions
// its panels call, so an agent's edit is the user's, one undo step each.
//
// Records go by id (physics_query lists them), bones by handle. A call names
// what it acts on as bones, bodies, joints, rigs, colliders or cloths, and
// `Resolve` reads them as the workspace reads its selection: a bone gives its
// bodies and the joints above them. The user's saved Symmetric never mirrors
// an agent's edit; `symmetric` asks for it. Every call reports the records it
// made and the Problems rows it fixed or caused.

#include "edit/commands/command_registry.h"
#include "edit/commands/physics_command_frame.h"

namespace whiteout::flakes::edit::commands {

void RegisterPhysicsCommands(CommandRegistry& r) {
    RegisterPhysicsBodyCommands(r);
    RegisterPhysicsJointCommands(r);
    RegisterPhysicsRigCommands(r);
    RegisterPhysicsClothCommands(r);
    RegisterPhysicsForceCommands(r);
    RegisterPhysicsSimCommands(r);
    RegisterPhysicsQueryCommands(r);
    RegisterPhysicsTestCommand(r);
}

} // namespace whiteout::flakes::edit::commands
