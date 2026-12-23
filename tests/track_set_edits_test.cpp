// The Workshop's Track Sets (edit/track_set_edits.h): the sets, the tracks in
// them, the clips that play them, and the journal entry either way.

#include "edit/anim_channels.h"
#include "edit/track_set_edits.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <vector>

namespace {

using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;

wem::TrackTarget NodeTarget(u32 node, wem::Channel channel) {
    wem::TrackTarget target;
    target.kind = wem::TrackTarget::Kind::Node;
    target.node = node;
    target.channel = channel;
    return target;
}

/// Two bones; the root's translation (channel 0) and the child's rotation
/// (channel 1) keyed in Walk and Attack.
wem::Document TwoBones() {
    wem::Document document;
    wem::Model& model = document.models.emplace_back();
    for (u32 n = 0; n < 2; ++n) {
        wem::Node& node = model.nodes.nodes.emplace_back();
        node.kind = wem::NodeKind::Bone;
        node.name = n == 0 ? "Root" : "Leg";
        node.parent = n == 0 ? wem::kInvalidNode : 0;
    }
    wem::AnimChannel move;
    move.id = 0;
    move.target = NodeTarget(0, wem::Channel::Translation);
    model.animChannels.add(move);
    wem::AnimChannel turn;
    turn.id = 1;
    turn.target = NodeTarget(1, wem::Channel::Rotation);
    turn.valueType = wem::geom::AttrType::Quat;
    model.animChannels.add(turn);
    for (const char* name : {"Walk", "Attack"}) {
        wem::Clip& clip = document.clips.emplace_back();
        clip.name = name;
        clip.model = 0;
        wem::SubTrackContainer& container = clip.containers.emplace_back();
        for (u32 id : {0u, 1u}) {
            wem::SubTrack track;
            track.channel = id;
            container.subTracks.push_back(track);
        }
    }
    return document;
}

} // namespace

TEST_CASE("track sets are named uniquely and renamed", "[workshop][trackset]") {
    wem::Document document = TwoBones();
    CHECK(edit::AddTrackSet(document, 0, "LowerBody") == 0u);
    CHECK(edit::AddTrackSet(document, 0, "LowerBody") == 1u);
    CHECK(document.models[0].trackSets[1].name == "LowerBody2");
    edit::RenameTrackSet(document, 0, 1, "Arms");
    CHECK(document.models[0].trackSets[1].name == "Arms");
}

TEST_CASE("a node's tracks go in a set and an unkeyed one is declared", "[workshop][trackset]") {
    wem::Document document = TwoBones();
    const edit::TrackSetState before = edit::CaptureTrackSets(document, 0);
    const u32 set = edit::AddTrackSet(document, 0, "LowerBody");
    // The leg's position, rotation and scale: only its rotation has a channel.
    const std::vector<edit::TrackRow> rows = edit::NodeTracks(document, 0, 1);
    REQUIRE(rows.size() == 3u);
    std::vector<wem::AnimChannel> appended = edit::SetTrackSetRows(document, 0, set, rows, true);
    CHECK(appended.size() == 2u);
    CHECK(document.models[0].animChannels.channels.size() == 4u);
    CHECK(document.models[0].trackSets[set].channels.size() == 3u);
    CHECK(document.models[0].trackSets[set].contains(1));

    const edit::TrackSetEdit step = edit::FinishTrackSets(document, 0, before, std::move(appended));
    REQUIRE_FALSE(step.empty());
    edit::Undo(document, step, 0);
    CHECK(document.models[0].trackSets.empty());
    CHECK(document.models[0].animChannels.channels.size() == 2u);
    edit::Redo(document, step, 0);
    REQUIRE(document.models[0].trackSets.size() == 1u);
    CHECK(document.models[0].trackSets[0].channels.size() == 3u);
    CHECK(document.models[0].animChannels.channels.size() == 4u);

    // Out again: the channels stay, declared, and only the set forgets them.
    edit::SetTrackSetRows(document, 0, 0, rows, false);
    CHECK(document.models[0].trackSets[0].channels.empty());
    CHECK(document.models[0].animChannels.channels.size() == 4u);
}

TEST_CASE("a clip plays a set at its priority and the default at container 0's", "[workshop][trackset]") {
    wem::Document document = TwoBones();
    edit::AddTrackSet(document, 0, "LowerBody");
    edit::AddTrackSet(document, 0, "Arms");
    const edit::TrackSetState before = edit::CaptureTrackSets(document, 0);
    edit::SetClipTrackSet(document, 0, 0, 0, true, 10);
    edit::SetClipTrackSet(document, 0, 0, 1, true, 4);
    edit::SetClipTrackSetPriority(document, 0, 1, 7);
    edit::SetClipDefaultPriority(document, 0, 5);
    REQUIRE(edit::ClipTrackSetUse(document, 0, 1));
    CHECK(edit::ClipTrackSetUse(document, 0, 1)->priority == 7);
    CHECK(edit::ClipDefaultPriority(document, 0) == 5);
    CHECK_FALSE(edit::ClipTrackSetUse(document, 1, 0));

    const edit::TrackSetEdit step = edit::FinishTrackSets(document, 0, before);
    edit::Undo(document, step, 0);
    CHECK(document.clips[0].trackSets.empty());
    CHECK(edit::ClipDefaultPriority(document, 0) == 0);
    edit::Redo(document, step, 0);
    CHECK(document.clips[0].trackSets.size() == 2u);

    // Removing a set drops its uses and renumbers the ones past it.
    edit::RemoveTrackSet(document, 0, 0);
    REQUIRE(document.clips[0].trackSets.size() == 1u);
    CHECK(document.clips[0].trackSets[0].set == 0u);
    CHECK(document.clips[0].trackSets[0].priority == 7);

    edit::SetClipTrackSet(document, 0, 0, 0, false, 0);
    CHECK(document.clips[0].trackSets.empty());
}

TEST_CASE("Opaque alone is an edit, and undoes", "[workshop][trackset]") {
    wem::Document document = TwoBones();
    edit::AddTrackSet(document, 0, "Arms");
    edit::SetClipTrackSet(document, 0, 0, 0, true, 3);
    const edit::TrackSetState before = edit::CaptureTrackSets(document, 0);
    edit::SetClipTrackSetConcurrent(document, 0, 0, false);
    const edit::TrackSetEdit step = edit::FinishTrackSets(document, 0, before);
    REQUIRE_FALSE(step.empty());
    edit::Undo(document, step, 0);
    CHECK(document.clips[0].trackSets[0].concurrent);
    edit::Redo(document, step, 0);
    CHECK_FALSE(document.clips[0].trackSets[0].concurrent);
}

TEST_CASE("an edit that changed nothing is empty", "[workshop][trackset]") {
    wem::Document document = TwoBones();
    const edit::TrackSetState before = edit::CaptureTrackSets(document, 0);
    edit::RenameTrackSet(document, 0, 0, "Nothing");
    CHECK(edit::FinishTrackSets(document, 0, before).empty());
}

TEST_CASE("an animation's SC2 priority follows the Art Tools' name table", "[workshop][trackset]") {
    CHECK(edit::Sc2NamePriority("Walk") == 5);
    CHECK(edit::Sc2NamePriority("Walk Start") == 6);
    CHECK(edit::Sc2NamePriority("Attack Slam") == 9);
    CHECK(edit::Sc2NamePriority("attack") == 9);
    CHECK(edit::Sc2NamePriority("Stand") == 3);
    CHECK(edit::Sc2NamePriority("Stand Work") == 6);
    CHECK(edit::Sc2NamePriority("Stand Ready Fidget") == 7);
    CHECK(edit::Sc2NamePriority("GLstand") == 12);
    CHECK(edit::Sc2NamePriority("Death") == 11);
    CHECK(edit::Sc2NamePriority("Portrait") == 5);

    wem::Document document = TwoBones();
    CHECK(edit::ApplySc2NamePriorities(document, 0) == 2u);
    CHECK(edit::ClipDefaultPriority(document, 0) == 5);
    CHECK(edit::ClipDefaultPriority(document, 1) == 9);
    CHECK(edit::ApplySc2NamePriorities(document, 0) == 0u);
}

TEST_CASE("the game's animpriorities.txt rules replace the built-in table", "[workshop][trackset]") {
    // EDIT_MODE_SC2_PROFILE_PLAN.md S6.2: lines `"<regex>" <n>`, first match
    // wins, case-insensitive; a line that is not one is skipped.
    const std::vector<edit::NamePriorityRule> rules =
        edit::ParseAnimPriorities("// the game's own\n\"^Stand Work.*\" 2\r\n\"^Walk$\" 4\nnot a rule\n\"Spell\" 10\n");
    REQUIRE(rules.size() == 3u);
    CHECK(rules[0].pattern == "^Stand Work.*");
    CHECK(rules[0].priority == 2);
    CHECK(edit::Sc2NamePriority("Stand Work", rules) == 2);
    CHECK(edit::Sc2NamePriority("walk", rules) == 4);
    CHECK(edit::Sc2NamePriority("Walk Fast", rules) == 5);
    CHECK(edit::Sc2NamePriority("Attack Spell", rules) == 10);
    // The built-in table's two rows the game's file has and it lacked.
    CHECK(edit::Sc2NamePriority("Flail Bounce") == 9);
    CHECK(edit::Sc2NamePriority("Stand Cover") == 4);
}

TEST_CASE("a set counts the clips that play it", "[workshop][trackset]") {
    wem::Document document = TwoBones();
    const u32 set = edit::AddTrackSet(document, 0, "Legs");
    CHECK(edit::TrackSetUses(document, 0, set) == 0u);
    edit::SetClipTrackSet(document, 0, 1, set, true, 10);
    CHECK(edit::TrackSetUses(document, 0, set) == 1u);
}
