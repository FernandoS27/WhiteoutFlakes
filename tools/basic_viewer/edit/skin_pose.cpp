#include "edit/skin_pose.h"

#include "io/mdx_model_adapter.h"
#include "renderer/model/model_instance.h"

#include <algorithm>
#include <utility>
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

bool operator==(const TestPoseState& a, const TestPoseState& b) {
    if (a.on != b.on || a.rest != b.rest || a.hand.size() != b.hand.size())
        return false;
    for (usize i = 0; i < a.hand.size(); ++i) {
        const NodeDelta& x = a.hand[i];
        const NodeDelta& y = b.hand[i];
        if (x.node != y.node || x.rotation.x != y.rotation.x || x.rotation.y != y.rotation.y ||
            x.rotation.z != y.rotation.z || x.rotation.w != y.rotation.w || x.translation.x != y.translation.x ||
            x.translation.y != y.translation.y || x.translation.z != y.translation.z)
            return false;
    }
    return true;
}

std::vector<NodeDelta> HandDeltas(const PoseStripState& strip) {
    // A stress run clears the hand moves to walk one bone at a time, and
    // holds them to give back.
    if (strip.stress.restore)
        return strip.stress.deltasBefore;
    std::vector<NodeDelta> hand = strip.deltas;
    for (const NodeDelta& before : strip.flexHeld)
        SetDelta(hand, before);
    return hand;
}

TestPoseState TestPoseOf(const PoseStripState& strip) {
    if (!strip.testing)
        return {false, strip.parkedRest, strip.parked};
    return {true, strip.rest, HandDeltas(strip)};
}

void SetTestPose(PoseStripState& strip, const TestPoseState& state) {
    if (!state.on) {
        strip.testing = false;
        strip.parkedRest = state.rest;
        strip.parked = state.hand;
        // The model at rest: no base, no bone moved, and nothing moving one.
        strip.rest = true;
        strip.playing = false;
        strip.deltas.clear();
        strip.flexHeld.clear();
        strip.flex.on = false;
        // A stress run still out has only its weight view left to give back.
        strip.stress.deltasBefore.clear();
        strip.stress.flexBefore.on = false;
        return;
    }
    strip.testing = true;
    strip.parkedRest = true;
    strip.parked.clear();
    strip.rest = state.rest;
    if (strip.rest)
        strip.playing = false;
    if (strip.stress.restore) {
        strip.stress.deltasBefore = state.hand;
        return;
    }
    // A bone Flex is writing keeps Flex's motion, and goes back to the hand's
    // when Flex stops.
    std::vector<NodeDelta> deltas = state.hand;
    for (NodeDelta& before : strip.flexHeld) {
        const NodeDelta* flexed = FindDelta(strip.deltas, before.node);
        const NodeDelta now = flexed ? *flexed : NodeDelta{before.node};
        const NodeDelta* hand = FindDelta(state.hand, before.node);
        before = hand ? *hand : NodeDelta{before.node};
        SetDelta(deltas, now);
    }
    strip.deltas = std::move(deltas);
}

void SetTestPose(PoseStripState& strip, bool on) {
    if (on == strip.testing)
        return;
    TestPoseState state = TestPoseOf(strip);
    state.on = on;
    SetTestPose(strip, state);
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
