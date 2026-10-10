#include "edit/skin_pose.h"

#include "io/mdx_model_adapter.h"
#include "renderer/model/model_instance.h"

#include <algorithm>
#include <vector>

namespace whiteout::flakes::edit {

namespace model = renderer::model;

i32 RendererNodeOf(const model::Actor& actor, std::span<const u32> nodeObjectId, u32 node) {
    if (node == ::whiteout::models::wem::kInvalidNode || node >= nodeObjectId.size()) {
        return -1;
    }
    const u32 objectId = nodeObjectId[node];
    if (objectId == ::whiteout::models::wem::kInvalidIndex) {
        return -1;
    }
    const auto* adapter = dynamic_cast<const io::MdxModelAdapter*>(actor.animation.Source().get());
    return adapter ? adapter->Hierarchy().ObjectIdToNodeIndex(static_cast<i32>(objectId)) : -1;
}

void PoseActorAt(model::Actor& actor, const PoseRequest& request) {
    // A pose is a jump, not a play: the events it passes over stay unfired.
    actor.events.Seek();
    // The pin first: a global loop's time IS the global clock, so for one of
    // those the pin is the whole pose and the actor's own sequence is left
    // where it was (§11.1).
    if (request.clock == PoseRequest::Clock::Pin) {
        actor.globalClockMs = static_cast<i32>(request.ms);
        // On a loop's own timeline the last frame is its end, not its start.
        actor.globalClockHoldsEnd = request.globalLoop;
    } else if (request.clock == PoseRequest::Clock::Free) {
        actor.globalClockMs.reset();
        actor.globalClockHoldsEnd = false;
    }
    if (request.globalLoop)
        return;

    const std::vector<SequenceInfo> seqs = actor.animation.Sequences();
    // A clip added since the last build has no sequence yet: the rebuild that
    // brings it re-poses. An actor with no sequences is left alone, as the
    // Frames export leaves it.
    if (request.sequence < 0 || request.sequence >= static_cast<i32>(seqs.size()) ||
        !actor.animation.HasSource())
        return;

    const SequenceInfo& seq = seqs[static_cast<usize>(request.sequence)];
    const i32 duration = seq.endMs - seq.startMs;
    const i32 offset = static_cast<i32>(request.ms);
    actor.cursor = {};
    actor.animation.SetActiveSequenceIndex(request.sequence);
    actor.animation.Playlist().Restart(0);
    actor.animation.Advance(0, actor.ignoreNonLooping);
    actor.animation.Playlist().SetPrimaryTimeMs(
        seq.startMs + std::clamp(offset, 0, std::max(duration, 0)), 0, seqs);
    // Latched now rather than on the next clock step, so the frame being built
    // is already at the playhead.
    actor.animation.Advance(0, actor.ignoreNonLooping);
}

} // namespace whiteout::flakes::edit
