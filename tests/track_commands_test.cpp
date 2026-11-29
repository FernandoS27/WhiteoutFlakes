// ============================================================================
// Any animated track, clips from poses, and events as commands
// (MCP_NEXT_PLAN.md 5.2, 5.3): a node's visibility and a material layer's
// alpha keyed; a track animated, its tangents and TCB set; keys moved, copied,
// scaled, flattened and linearized; a clip from a pose, a pose copied and
// mirrored, a whole clip mirrored, keys reduced; an event fired, moved and
// removed. Each call one undo step. Headless, over the physics warrior's clips.
// ============================================================================

#include "edit/anim_clip_read.h"
#include "edit/commands/command_registry.h"
#include "edit/model_create.h"
#include "mcp/command_batch.h"

#include "physics_warrior.h"

#include <whiteout/models/wem/reflect_bytes.h>

#include <catch2/catch_test_macros.hpp>

#include <string>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
namespace commands = ::whiteout::flakes::edit::commands;
namespace json = ::whiteout::models::gltf::json;

namespace {

commands::CommandResult Call(edit::EditSession& session, const char* command, const std::string& args) {
    const commands::CommandSpec* spec = commands::Registry().Get(command);
    REQUIRE(spec != nullptr);
    json::ParseResult parsed = json::Parse(args);
    INFO(args);
    REQUIRE(parsed.ok());
    return mcp::RunGrouped(session, *spec, *parsed.value, std::string("MCP: ") + command);
}

commands::CommandResult Ok(edit::EditSession& session, const char* command, const std::string& args) {
    commands::CommandResult r = Call(session, command, args);
    INFO(command << " " << args << ": " << r.error);
    REQUIRE(r.ok);
    return r;
}

/// One call, then: one Undo puts the bytes back exactly, and Redo again.
commands::CommandResult UndoesWhole(edit::EditSession& session, const char* command, const std::string& args) {
    INFO(command << " " << args);
    const std::vector<u8> before = wem::ReflectBytes(session.Document());
    const commands::CommandResult r = Ok(session, command, args);
    INFO(r.text);
    const std::vector<u8> after = wem::ReflectBytes(session.Document());
    CHECK(after != before);
    REQUIRE(session.Undo());
    CHECK(wem::ReflectBytes(session.Document()) == before);
    REQUIRE(session.Redo());
    CHECK(wem::ReflectBytes(session.Document()) == after);
    return r;
}

edit::EditSession Warrior() {
    return edit::EditSession(physics_fixture::MakeWarrior().document, wem::ProfileId::Wc3Reforged);
}

const wem::AnimChannel* ChannelOf(const edit::EditSession& session, u32 node, wem::Channel channel) {
    for (const wem::AnimChannel& c : session.Document().models[0].animChannels.channels)
        if (c.target.kind == wem::TrackTarget::Kind::Node && c.target.node == node && c.target.channel == channel)
            return &c;
    return nullptr;
}

} // namespace

TEST_CASE("track_key keys a node's visibility and a material layer's alpha, each one step", "[mcp][anim]") {
    edit::EditSession session = Warrior();
    const std::string ref =
        Ok(session, "node_add", R"({"kind":"attachment","name":"Hand Right Ref","parent":"hand_R"})").data.stringOf("handle");
    REQUIRE(!ref.empty());
    UndoesWhole(session, "track_key",
                R"({"clip":"Stand","ms":500,"target":{"node":")" + ref + R"(","channel":"visibility"},"value":0})");
    // A bone has no visibility track; refused, and said why.
    const commands::CommandResult wrong =
        Call(session, "track_key", R"({"clip":"Stand","ms":0,"target":{"node":"head","channel":"visibility"},"value":1})");
    CHECK_FALSE(wrong.ok);
    CHECK(wrong.error.find("no such track") != std::string::npos);
    // One value through every animation, Stand's keys replaced; then through
    // those named alike.
    const std::string visibility = R"({"node":")" + ref + R"(","channel":"visibility"})";
    UndoesWhole(session, "track_default", R"({"target":)" + visibility + R"(,"value":0,"replace":true})");
    UndoesWhole(session, "track_default", R"({"target":)" + visibility + R"(,"value":1,"name_contains":"decay"})");
    CHECK_FALSE(Call(session, "track_default", R"({"target":)" + visibility + R"(,"value":1,"name_contains":"swim"})").ok);

    edit::NewModelSpec spec;
    spec.profile = wem::ProfileId::Wc3Classic;
    edit::EditSession crate(edit::NewModelDocument(spec), spec.profile);
    const std::string mesh = Ok(crate, "mesh_create", R"({"primitive":"box"})").data.stringOf("mesh");
    const std::string texture =
        Ok(crate, "texture_add", R"({"path":"Textures\\Footman.blp"})").data.stringOf("handle");
    const std::string material =
        Ok(crate, "material_add", R"({"texture":")" + texture + R"("})").data.stringOf("handle");
    Ok(crate, "material_assign", R"({"material":")" + material + R"(","meshes":")" + mesh + R"("})");
    Ok(crate, "clip_add", R"({"name":"Stand","duration_ms":1000})");
    UndoesWhole(crate, "track_key",
                R"({"clip":"Stand","ms":500,"target":{"material":")" + material +
                    R"(","layer":0,"channel":"alpha"},"value":0.25})");
    UndoesWhole(crate, "track_erase",
                R"({"clip":"Stand","target":{"material":")" + material + R"(","layer":0,"channel":"alpha"},"ms":[500]})");
}

TEST_CASE("A track animated, its tangents and its TCB set, each one step", "[mcp][anim]") {
    edit::EditSession session = Warrior();
    const std::string head = R"({"node":"head","channel":"translation"})";
    UndoesWhole(session, "track_animate",
                R"({"clip":"Stand","target":)" + head + R"(,"controller":"hermite"})");
    Ok(session, "track_key", R"({"clip":"Stand","ms":500,"target":)" + head + R"(,"value":[0,0,5]})");
    UndoesWhole(session, "key_tangents",
                R"({"clip":"Stand","ms":500,"target":)" + head + R"(,"in":[1,0,0],"out":[0,1,0]})");
    UndoesWhole(session, "track_animate", R"({"clip":"Stand","target":)" + head + R"(,"controller":"tcb"})");
    UndoesWhole(session, "key_tcb",
                R"({"clip":"Stand","ms":500,"target":)" + head + R"(,"tension":0.5,"continuity":-0.25,"bias":0.1})");
    // Tangents are a Hermite or Bezier track's: refused, and said why.
    const commands::CommandResult refused =
        Call(session, "key_tangents", R"({"clip":"Stand","ms":500,"target":)" + head + R"(,"in":[1,0,0],"out":[1,0,0]})");
    CHECK_FALSE(refused.ok);
    CHECK(refused.error.find("Hermite") != std::string::npos);
}

TEST_CASE("Keys moved, copied, scaled, flattened and linearized, each one step", "[mcp][anim]") {
    edit::EditSession session = Warrior();
    const std::string pelvis = R"({"node":"pelvis","channel":"translation"})";
    UndoesWhole(session, "keys_move", R"({"clip":"Walk","node":"chest","channels":["rotate"],"ms":[500],"by_ms":100})");
    UndoesWhole(session, "keys_move",
                R"({"clip":"Walk","target":)" + pelvis + R"(,"ms":[250],"by_ms":-100,"copy":true})");
    UndoesWhole(session, "keys_scale", R"({"clip":"Walk","target":)" + pelvis + R"(,"what":"time","factor":0.5})");
    UndoesWhole(session, "keys_scale", R"({"clip":"Walk","target":)" + pelvis + R"(,"what":"value","factor":2})");
    Ok(session, "track_animate", R"({"clip":"Walk","target":)" + pelvis + R"(,"controller":"hermite"})");
    UndoesWhole(session, "keys_flatten", R"({"clip":"Walk","target":)" + pelvis + "}");
    UndoesWhole(session, "keys_linearize", R"({"clip":"Walk","target":)" + pelvis + "}");
    CHECK_FALSE(Call(session, "keys_move", R"({"clip":"Walk","node":"chest","ms":[333],"by_ms":10})").ok);
}

TEST_CASE("track_clear erases a track's keys in one clip and where named and everywhere", "[mcp][anim]") {
    // The pelvis moves in Walk and in the two Decays.
    edit::EditSession session = Warrior();
    const std::string pelvis = R"({"target":{"node":"pelvis","channel":"translation"})";
    UndoesWhole(session, "track_clear", pelvis + R"(,"clip":"Walk"})");
    UndoesWhole(session, "track_clear", pelvis + R"(,"name_contains":"decay f"})");
    const commands::CommandResult rest = UndoesWhole(session, "track_clear", pelvis + "}");
    CHECK(rest.text.find("in 1 clip(s)") != std::string::npos);
    // Nothing is left to erase; a word no animation carries; where said twice.
    CHECK_FALSE(Call(session, "track_clear", pelvis + "}").ok);
    CHECK_FALSE(Call(session, "track_clear", pelvis + R"(,"name_contains":"swim"})").ok);
    CHECK_FALSE(Call(session, "track_clear", pelvis + R"(,"clip":"Walk","name_contains":"walk"})").ok);
}

TEST_CASE("Clips from poses, a pose copied and mirrored, a clip mirrored, keys reduced", "[mcp][anim]") {
    edit::EditSession session = Warrior();
    const commands::CommandResult made =
        UndoesWhole(session, "clip_from_pose", R"({"name":"Raised","from_clip":"Attack","ms":400,"duration_ms":500})");
    CHECK(made.data.stringOf("handle") == "Raised");
    UndoesWhole(session, "clip_copy_pose",
                R"({"from_clip":"Attack","from_ms":400,"clip":"Stand","ms":200,"nodes":["upperarm_R"]})");
    UndoesWhole(session, "clip_copy_pose",
                R"({"from_clip":"Attack","from_ms":400,"clip":"Stand","ms":300,"nodes":["upperarm_R"],"mirror":true})");
    // A global loop is a source too, for the channels it runs.
    Ok(session, "clip_add", R"({"name":"Blink","duration_ms":1000,"global":true})");
    Ok(session, "key_set", R"({"clip":"Blink","node":"head","ms":0,"scale":[2,2,2]})");
    Ok(session, "key_set", R"({"clip":"Blink","node":"head","ms":500,"scale":[1,1,1]})");
    UndoesWhole(session, "clip_copy_pose", R"({"from_clip":"Blink","from_ms":0,"clip":"Blink","ms":1000,"nodes":["head"]})");
    // Several places at once, in two clips, are one step too.
    const commands::CommandResult many = UndoesWhole(
        session, "clip_copy_pose",
        R"({"from_clip":"Attack","from_ms":400,"nodes":["upperarm_R"],
            "to":[{"clip":"Stand","ms":0},{"clip":"Stand","ms":600},{"clip":"Walk","ms":0}]})");
    CHECK(many.text.find("3 places") != std::string::npos);
    CHECK_FALSE(Call(session, "clip_copy_pose", R"({"from_clip":"Attack","from_ms":400,"to":[{"clip":"Swim","ms":0}]})").ok);
    CHECK_FALSE(Call(session, "clip_copy_pose", R"({"from_clip":"Attack","from_ms":400})").ok);
    UndoesWhole(session, "clip_mirror", R"({"clip":"Attack"})");
    // A straight line keyed every tenth of a second: all but its ends go.
    for (u32 ms = 0; ms <= 1000; ms += 100)
        Ok(session, "track_key",
           R"({"clip":"Stand","ms":)" + std::to_string(ms) +
               R"(,"target":{"node":"head","channel":"translation"},"value":[0,0,)" + std::to_string(ms / 100) + "]}");
    const commands::CommandResult reduced = UndoesWhole(session, "clip_reduce", R"({"clips":["Stand"],"percent":1})");
    CHECK(reduced.data.numberOf("keys_after") < reduced.data.numberOf("keys_before"));
}

TEST_CASE("An event fired, moved and removed, each one step", "[mcp][anim]") {
    edit::EditSession session = Warrior();
    const std::string node = Ok(session, "node_add", R"({"kind":"event","name":"SNDxFOOT"})").data.stringOf("handle");
    REQUIRE(!node.empty());
    UndoesWhole(session, "event_add", R"({"clip":"Walk","node":")" + node + R"(","ms":250})");
    UndoesWhole(session, "event_move", R"({"clip":"Walk","node":")" + node + R"(","by_ms":100})");
    UndoesWhole(session, "event_remove", R"({"clip":"Walk","node":")" + node + R"("})");
    CHECK_FALSE(Call(session, "event_remove", R"({"clip":"Walk","node":")" + node + R"(","ms":[999]})").ok);
}

TEST_CASE("Two clips swap what they play, each keeping its name, in one step", "[mcp][anim]") {
    edit::EditSession session = Warrior();
    const std::vector<wem::Clip>& clips = session.Document().clips;
    u32 walk = 0;
    while (clips[walk].name != "Walk")
        ++walk;
    f32 attackLength = 0.0f;
    for (const wem::Clip& c : clips)
        if (c.name == "Attack")
            attackLength = c.duration;
    UndoesWhole(session, "clip_swap", R"({"clip":"Walk","with":"Attack"})");
    CHECK(session.Document().clips[walk].name == "Walk");
    CHECK(session.Document().clips[walk].duration == attackLength);
    CHECK_FALSE(Call(session, "clip_swap", R"({"clip":"Walk","with":"Walk"})").ok);
}

TEST_CASE("An animation moved to the head of the list in one step, keeping its handle", "[mcp][anim]") {
    edit::EditSession session = Warrior();
    const commands::CommandResult moved = UndoesWhole(session, "clip_move", R"({"clip":"Walk","to":0})");
    CHECK(moved.data.numberOf("place") == 0);
    const edit::TimelineClips clips = edit::ListTimelineClips(session.Document(), 0);
    REQUIRE_FALSE(clips.animations.empty());
    CHECK(session.Document().clips[clips.animations.front()].name == "Walk");
    // The handle names the clip where it went, and moving it there again changes nothing.
    const std::vector<u8> before = wem::ReflectBytes(session.Document());
    CHECK(Ok(session, "clip_move", R"({"clip":"Walk","to":0})").text.find("already") != std::string::npos);
    CHECK(wem::ReflectBytes(session.Document()) == before);
}

TEST_CASE("A shorter clip trims what validate counts past its end, or keeps it when asked", "[mcp][anim]") {
    physics_fixture::Warrior warrior = physics_fixture::MakeWarrior();
    // A key at 800.3 ms: past an 800 ms end, though not by a whole millisecond.
    for (wem::Clip& clip : warrior.document.clips)
        if (clip.name == "Walk")
            for (wem::SubTrackContainer& container : clip.containers)
                for (wem::SubTrack& track : container.subTracks)
                    for (f32& t : track.times)
                        if (t > 0.74f && t < 0.76f)
                            t = 0.8003f;
    edit::EditSession session(std::move(warrior.document), wem::ProfileId::Wc3Reforged);
    const commands::CommandResult kept =
        UndoesWhole(session, "clip_duration", R"({"clip":"Walk","duration_ms":800,"stretch":false,"trim":false})");
    CHECK(kept.data.numberOf("keys_past_end") > 0);
    REQUIRE(session.Undo());
    const commands::CommandResult trimmed =
        UndoesWhole(session, "clip_duration", R"({"clip":"Walk","duration_ms":800,"stretch":false})");
    CHECK(trimmed.data.numberOf("keys_erased") > 0);
    CHECK(trimmed.data.numberOf("keys_past_end") == 0);
}

TEST_CASE("A layer's texture animation moved, turned, converted and removed, each one step", "[mcp][anim][tvanim]") {
    // EDIT_MODE_TVANIM_DESIGN.md §9: tvanim_transform keys the layer's whole UV
    // set at a time of a clip, and Remove takes the feature and its keys.
    edit::NewModelSpec spec;
    spec.profile = wem::ProfileId::Wc3Classic;
    edit::EditSession crate(edit::NewModelDocument(spec), spec.profile);
    const std::string mesh = Ok(crate, "mesh_create", R"({"primitive":"box"})").data.stringOf("mesh");
    const std::string texture =
        Ok(crate, "texture_add", R"({"path":"Textures\\Water.blp"})").data.stringOf("handle");
    const std::string material =
        Ok(crate, "material_add", R"({"texture":")" + texture + R"("})").data.stringOf("handle");
    Ok(crate, "material_assign", R"({"material":")" + material + R"(","meshes":")" + mesh + R"("})");
    Ok(crate, "clip_add", R"({"name":"Stand","duration_ms":1000})");
    const std::string named = R"("material":")" + material + R"(","clip":"Stand")";

    // A layer with no texture animation is refused, and told what adds one.
    const commands::CommandResult bare = Call(crate, "tvanim_transform", "{" + named + R"(,"ms":500,"move":[0.5,0]})");
    CHECK_FALSE(bare.ok);
    CHECK(bare.error.find("material_texture_animation") != std::string::npos);
    UndoesWhole(crate, "material_texture_animation", R"({"material":")" + material + R"("})");

    const commands::CommandResult moved =
        UndoesWhole(crate, "tvanim_transform", "{" + named + R"(,"ms":500,"move":[0.5,-0.25]})");
    CHECK(moved.text.find("500 ms") != std::string::npos);
    // Anticlockwise positive, as the window's plate reads; past 120 degrees
    // from the key before, the keys between come with it.
    const commands::CommandResult turned =
        UndoesWhole(crate, "tvanim_transform", "{" + named + R"(,"ms":900,"rotate":200})");
    CHECK(turned.text.find("in-between") != std::string::npos);
    // A scale about the set's own centre keys the translation with it.
    UndoesWhole(crate, "tvanim_transform", "{" + named + R"(,"ms":700,"scale":2,"pivot":"set"})");

    CHECK_FALSE(Call(crate, "tvanim_transform", "{" + named + R"(,"ms":500,"move":[1,0],"rotate":5})").ok);
    CHECK_FALSE(Call(crate, "tvanim_transform", "{" + named + R"(,"ms":5000,"move":[1,0]})").ok);
    CHECK_FALSE(Call(crate, "tvanim_transform", "{" + named + R"(,"ms":500,"scale":0})").ok);
    // No rate to convert on a layer keyed by hand.
    CHECK_FALSE(Call(crate, "tvanim_convert", R"({"material":")" + material + R"("})").ok);
    CHECK_FALSE(Call(crate, "material_texture_animation_remove", R"({"material":")" + material + R"(","layer":3})").ok);

    const commands::CommandResult removed =
        UndoesWhole(crate, "material_texture_animation_remove", R"({"material":")" + material + R"("})");
    CHECK(removed.text.find("key(s)") != std::string::npos);
    CHECK_FALSE(Call(crate, "material_texture_animation_remove", R"({"material":")" + material + R"("})").ok);
}
