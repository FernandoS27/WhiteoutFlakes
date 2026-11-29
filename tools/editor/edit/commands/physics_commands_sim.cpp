// Physics commands, sim (clips' switches and settings, the bake, the Test): see physics_commands.cpp.

#include "edit/anim_sample.h"
#include "edit/commands/command_args.h"
#include "edit/commands/command_registry.h"
#include "edit/commands/physics_command_frame.h"
#include "edit/commands/physics_jobs.h"
#include "edit/commands/reflect_json.h"
#include "edit/edit_units.h"
#include "edit/handle_table.h"
#include "edit/physics_death.h"
#include "edit/physics_edits.h"
#include "edit/physics_select.h"
#include "edit/physics_simulate.h"
#include "edit/physics_test.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/gltf/json.h>
#include <whiteout/models/wem/anim/clip.h>
#include <whiteout/models/wem/model.h>
#include <whiteout/models/wem/physics/bake.h>
#include <whiteout/models/wem/physics/physics.h>
#include <whiteout/models/wem/physics/references.h>
#include <whiteout/models/wem/profile.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace whiteout::flakes::edit::commands {

using physics_frame::Kind;
using physics_frame::kDegree;
using physics_frame::IdsOf;
using physics_frame::PicksOf;
using physics_frame::ClipArg;
using physics_frame::Outcome;
using physics_frame::Run;
using physics_frame::Refused;
using physics_frame::Failed;
using physics_frame::kPicks;
using physics_frame::Schema;

namespace {

CommandResult SimSwitch(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 clip = ClipArg(args, session);
    const u32 ms = static_cast<u32>(std::max(0.0f, args.Number("ms", 0.0f)));
    const SwitchVerb verb =
        args.Enum("verb", {{"on", SwitchVerb::On}, {"off", SwitchVerb::Off}, {"toggle", SwitchVerb::Toggle}},
                  SwitchVerb::On);
    if (!args.Ok())
        return args.Failed();
    PhysicsSelection picks;
    std::string error;
    if (!PicksOf(session, json, picks, error))
        return CommandResult::Fail(error);
    return Run(context, json, "Switched from " + std::to_string(ms) + " ms.", [&](wem::Document& d, u32 m) {
        Outcome out;
        out.anim = SwitchPicks(d, m, clip, picks, ms, verb);
        // Empty is "already so" when something named can switch.
        const wem::Model& owner = d.models[m];
        const bool switchable = std::any_of(picks.items.begin(), picks.items.end(), [&](const PhysicsPick& pick) {
            if (pick.kind == Kind::Rig)
                return true;
            const wem::PhysicsBody* body = pick.kind == Kind::Body   ? owner.physics.body(pick.id)
                                           : pick.kind == Kind::Bone ? owner.physics.firstBodyOn(pick.id)
                                                                     : nullptr;
            return body && Keyable(owner, {SwitchRow::Kind::Body, body->id});
        });
        if (out.anim.empty() && !switchable)
            out.why = "Nothing named can switch: a Static or Inherit body takes its ancestor's state; name rigs, "
                      "or bodies that move on their own.";
        return out;
    });
}

CommandResult SimWholeClips(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    std::vector<ClipSwitch> switches;
    const json::Value& list = json.arrayOf("switches");
    for (usize i = 0; i < list.size(); ++i) {
        Args one(list.at(i), session);
        ClipSwitch s;
        s.clip = ClipArg(one, session);
        s.on = one.Bool("on", true);
        if (!one.Ok())
            return CommandResult::Fail("switches[" + std::to_string(i) + "]: " + one.Error());
        switches.push_back(s);
    }
    if (switches.empty())
        return CommandResult::Fail("switches is required: [{\"clip\": handle, \"on\": true}, ..].");
    std::vector<SwitchRow> rows;
    for (const u32 id : IdsOf(json.find("bodies")))
        rows.push_back({SwitchRow::Kind::Body, id});
    for (const u32 id : IdsOf(json.find("rigs")))
        rows.push_back({SwitchRow::Kind::Rig, id});
    for (const u32 id : IdsOf(json.find("cloths")))
        rows.push_back({SwitchRow::Kind::Cloth, id});
    Args args(json, session);
    const std::vector<u32> fields =
        args.Has("force_fields") ? args.Handles(HandleKind::Node, "force_fields") : std::vector<u32>{};
    if (!args.Ok())
        return args.Failed();
    return Run(context, json, "Switched over whole clips.", [&](wem::Document& d, u32 m) {
        Outcome out;
        out.anim = SwitchWholeClips(d, m, switches, rows, fields);
        return out;
    });
}

CommandResult SimSpansRemove(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 clip = ClipArg(args, session);
    if (!args.Ok())
        return args.Failed();
    std::vector<SpanPick> spans;
    const json::Value& list = json.arrayOf("spans");
    for (usize i = 0; i < list.size(); ++i) {
        const json::Value& s = list.at(i);
        const std::string row = s.stringOf("row");
        SpanPick pick;
        pick.row = row == "rig" ? SpanPick::Row::Rig
                   : row == "field" ? SpanPick::Row::Field
                   : row == "world" ? SpanPick::Row::World
                   : row == "cloth" ? SpanPick::Row::Cloth
                                    : SpanPick::Row::Body;
        if (pick.row == SpanPick::Row::Field) {
            Args field(s, session);
            pick.record = field.Handle(HandleKind::Node, "record");
            if (!field.Ok())
                return CommandResult::Fail("spans[" + std::to_string(i) + "]: " + field.Error());
        } else {
            pick.record = s.u32Of("record");
        }
        pick.startMs = s.u32Of("start_ms");
        spans.push_back(pick);
    }
    if (spans.empty())
        return CommandResult::Fail("spans is required: [{\"row\": body|rig|field|world|cloth, \"record\", "
                                   "\"start_ms\"}], as physics_query {\"what\":\"spans\"} lists them.");
    return Run(context, json, "Removed the spans.", [&](wem::Document& d, u32 m) {
        Outcome out;
        out.anim = DeleteSpans(d, m, clip, spans);
        return out;
    });
}

CommandResult SimSettings(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 clip = ClipArg(args, session);
    if (!args.Ok())
        return args.Failed();
    wem::ClipPhysics settings = session.Document().clips[clip].physics.value_or(wem::ClipPhysics{});
    std::string error;
    if (const json::Value* given = json.find("fields"); given && !JsonPatch(settings, *given, error))
        return CommandResult::Fail("fields." + error);
    return Run(context, json, "Set the clip's physics settings.", [&](wem::Document& d, u32 m) {
        Outcome out;
        out.anim = SetClipPhysics(d, m, clip, settings);
        return out;
    });
}

CommandResult SimApplySettings(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 from = args.Handle(HandleKind::Clip, "from");
    const std::vector<u32> to = args.Handles(HandleKind::Clip, "to");
    if (!args.Ok())
        return args.Failed();
    if (!session.Document().clips[from].physics)
        return CommandResult::Fail("from has no physics settings to give.");
    return Run(context, json, "Applied the settings to " + std::to_string(to.size()) + " clip(s).",
               [&](wem::Document& d, u32 m) {
                   Outcome out;
                   out.anim = ApplyClipPhysics(d, m, from, to);
                   return out;
               });
}

CommandResult SimUnbake(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 clip = ClipArg(args, session);
    if (!args.Ok())
        return args.Failed();
    return Run(context, json, "Unbaked the clip: its source is back.", [&](wem::Document& d, u32 m) {
        Outcome out;
        out.anim = UnbakeEdit(d, m, clip);
        if (out.anim.empty())
            out.why = "That clip is not baked.";
        return out;
    });
}

CommandResult SimTest(CommandContext& context, const json::Value& json) {
    return RunPhysicsTest(context.session, json);
}

// ---- physics_sim_bake: a job, inline only for its own tool ---------------------------------

/// The clips a bake runs: those named, else every clip set up for one.
bool BakeClips(EditSession& session, const json::Value& json, std::vector<u32>& clips, std::string& error) {
    Args args(json, session);
    clips = args.Has("clips") ? args.Handles(HandleKind::Clip, "clips")
                              : SetUpClips(session.Document(), session.ModelIndex());
    if (!args.Ok()) {
        error = args.Error();
        return false;
    }
    if (clips.empty())
        error = "No clip is set up for the bake: physics_sim settings sets one up, or name clips.";
    return error.empty();
}

/// The bake's reports as the panel sums them (`EditService::PollBake`).
void BakeAnswer(const std::vector<wem::BakeReport>& reports, json::Value& data, std::string& note) {
    u32 nodes = 0, keys = 0, loops = 0;
    f32 worst = 0.0f;
    for (const wem::BakeReport& report : reports) {
        nodes += report.nodes;
        keys += report.keys;
        worst = (std::max)(worst, report.maxError);
        loops += static_cast<u32>(report.globalLoops.size());
    }
    data.set("clips", Num(static_cast<f64>(reports.size())));
    data.set("nodes", Num(nodes));
    data.set("keys", Num(keys));
    data.set("max_error", Num(worst));
    data.set("global_loop_nodes_left", Num(loops));
    note = std::to_string(reports.size()) + " clip(s) baked: " + std::to_string(nodes) + " node(s), " +
           std::to_string(keys) + " key(s), the fit within " + std::to_string(worst) + ".";
}

CommandResult SimBake(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    std::vector<u32> clips;
    std::string error;
    if (!BakeClips(session, json, clips, error))
        return CommandResult::Fail(error);
    return Run(context, json, "Baked the clips' physics into their keys.", [&](wem::Document& d, u32 m) {
        BakeWorker worker;
        worker.Start(d, m, clips, session.Serial(), nullptr);
        while (!worker.Done())
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        BakeWorker::Outcome done = worker.Poll(d);
        if (done.refused)
            return Refused(done.refused);
        if (!done.error.empty())
            return Failed("The bake failed: " + done.error);
        Outcome out;
        out.anim = std::move(done.edit);
        BakeAnswer(done.reports, out.data, out.note);
        return out;
    });
}

} // namespace

CommandResult RunPhysicsTest(EditSession& session, const json::Value& json, u32 frames, std::vector<NodePose>* poses,
                             std::vector<u32>* times) {
    Args args(json, session);
    PhysicsTestOptions test;
    test.start = args.Enum("start",
                           {{"rest", PhysicsTestOptions::Start::Rest},
                            {"death", PhysicsTestOptions::Start::DeathClip},
                            {"clip", PhysicsTestOptions::Start::Clip}},
                           PhysicsTestOptions::Start::Rest);
    if (args.Has("clip"))
        test.clip = ClipArg(args, session);
    test.startTime = args.Number("start_ms", 0.0f) / 1000.0f;
    // The call states it in the document's units; the Test, in Warcraft III's.
    test.drop = args.Number("drop", 0.0f) / EditSize(session.Document(), 1.0f);
    test.tiltX = args.Number("tilt_x_deg", 0.0f);
    test.tiltY = args.Number("tilt_y_deg", 0.0f);
    test.floor = args.Bool("floor", true);
    test.wind = args.Bool("wind", false);
    test.windStrength = args.Number("wind_g", test.windStrength);
    test.blastAtStart = args.Bool("blast", false);
    // What is let go, and whether a looping clip loops
    // (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §7.2).
    test.loop = args.Bool("loop", true);
    test.ragdolls = args.Enum("ragdolls",
                              {{"let_go", PhysicsTestOptions::Ragdolls::LetGo},
                               {"as_animated", PhysicsTestOptions::Ragdolls::AsAnimated},
                               {"whole_model", PhysicsTestOptions::Ragdolls::WholeModel}},
                              PhysicsTestOptions::Ragdolls::LetGo);
    const f32 seconds = std::clamp(args.Number("seconds", 10.0f), 0.5f, 30.0f);
    if (!args.Ok())
        return args.Failed();
    if (test.start == PhysicsTestOptions::Start::Clip && test.clip == wem::kInvalidIndex)
        return CommandResult::Fail("start clip takes clip.");
    // The drawn times: evenly over the run, its first and last included.
    std::vector<f32> at;
    for (u32 i = 0; poses && i < frames; ++i)
        at.push_back(frames == 1 ? 0.0f : seconds * static_cast<f32>(i) / static_cast<f32>(frames - 1));
    if (times)
        for (const f32 t : at)
            times->push_back(static_cast<u32>(std::lround(t * 1000.0f)));
    const TestMeasure m = MeasureTest(session.Document(), session.ModelIndex(), test, seconds, at, poses);
    CommandResult result;
    json::Value& d = result.data;
    d.set("solver", json::Value::boolean(m.solver));
    d.set("moved", json::Value::boolean(m.moved));
    d.set("seconds", Num(m.seconds));
    d.set("height", Num(m.height));
    d.set("settled_at", m.settledAt ? Num(*m.settledAt) : json::Value{});
    d.set("worst_gap", Num(m.worstGap));
    d.set("worst_gap_joint", Num(m.worstGapJoint));
    d.set("end_gap", Num(m.restGap));
    d.set("worst_past_limit_deg", Num(m.worstExcess / kDegree));
    d.set("worst_past_limit_joint", Num(m.worstExcessJoint));
    json::Value overlaps = json::Value::array();
    for (const auto& [a, b] : m.overlaps) {
        json::Value pair = json::Value::array();
        pair.push(Num(a));
        pair.push(Num(b));
        overlaps.push(std::move(pair));
    }
    d.set("overlaps", std::move(overlaps));
    json::Value below = json::Value::array();
    for (const u32 id : m.belowFloor)
        below.push(Num(id));
    d.set("below_floor", std::move(below));
    d.set("finite", json::Value::boolean(m.finite));
    d.set("cloth_stretch", Num(m.clothStretch));
    if (!m.solver && !m.moved) {
        result.text = "Nothing moved: this build has no rigid-body solver.";
        return result;
    }
    if (!m.moved) {
        result.text = "Nothing moved: no rig starts (each is Never) and no cloth hangs.";
        return result;
    }
    char text[512];
    std::snprintf(text, sizeof text,
                  "Ran %.1f s. %s Joints opened at most %.1f%% of the height (%.1f%% at the end); the worst went "
                  "%.0f deg past its limit. %zu unjoined pair(s) overlap, %zu body(ies) below the floor%s.",
                  m.seconds, m.settledAt ? ("Settled by " + std::to_string(*m.settledAt).substr(0, 4) + " s.").c_str()
                                         : "Never settled.",
                  m.worstGap * 100.0f, m.restGap * 100.0f, m.worstExcess / kDegree, m.overlaps.size(),
                  m.belowFloor.size(), m.finite ? "" : "; a position went non-finite");
    result.text = text;
    return result;
}

void RegisterPhysicsSimCommands(CommandRegistry& r) {
    const std::string picks(kPicks);
    const std::string one = R"("body":{"type":"integer"},"shape":{"type":"integer","minimum":0})";

    r.Add("physics_sim_switch",
          "From ms in a clip: bodies dynamic or rigs Ragdoll now (on), back to the animation with a blend (off), or "
          "whichever they are not (toggle).",
          Schema(picks + R"(,"clip":{"type":"string"},"ms":{"type":"number","minimum":0},"verb":{"type":"string","enum":["on","off","toggle"]})",
                 R"("clip")"),
          {}, SimSwitch);
    r.Add("physics_sim_whole_clips", "Bodies, rigs, cloths or fields on or off for whole clips.",
          Schema(R"("switches":{"type":"array","items":{"type":"object"},"description":"[{\"clip\": handle, \"on\": true}]"},
                 "bodies":{"description":"Body ids."},"rigs":{"description":"Rig ids."},"cloths":{"description":"Cloth ids."},
                 "force_fields":{"description":"Force field node handles."})",
                 R"("switches")"),
          {}, SimWholeClips);
    r.Add("physics_sim_spans_remove", "Remove spans and world forces from a clip, as physics_query lists them.",
          Schema(R"("clip":{"type":"string"},"spans":{"type":"array","items":{"type":"object"}})", R"("clip","spans")"),
          {.destructive = true}, SimSpansRemove);
    r.Add("physics_sim_settings", "Set a clip's physics bake settings (fields, as record_get reads a clip's physics).",
          Schema(R"("clip":{"type":"string"},"fields":{"type":"object"})", R"("clip")"), {}, SimSettings);
    r.Add("physics_sim_apply_settings", "Give one clip's bake settings to others, which keep their own plays.",
          Schema(R"("from":{"type":"string"},"to":{"description":"Clip handles."})", R"("from","to")"), {},
          SimApplySettings);
    r.Add("physics_sim_unbake", "Put a baked clip's source back.", Schema(R"("clip":{"type":"string"})", R"("clip")"),
          {}, SimUnbake);
    r.Add("physics_sim_bake",
          "Bake clips' physics into their keys (the named ones, else every clip set up). A job: only the physics_sim "
          "tool's bake op runs it, on a worker, with progress.",
          Schema(R"("clips":{"description":"Clip handles; every clip set up for the bake when absent."})"),
          {.job = true}, SimBake);
}

void RegisterPhysicsTestCommand(CommandRegistry& r) {
    const std::string one = R"("body":{"type":"integer"},"shape":{"type":"integer","minimum":0})";

    r.Add("physics_sim_test",
          "Run the Test without a window: from rest, the Death clip, or a clip, dropped and tilted, for seconds (at "
          "most 30). Reports when it settled, how far joints opened and went past their limits, unjoined overlaps, "
          "bodies below the floor and cloth stretch. Changes nothing.",
          Schema(R"("start":{"type":"string","enum":["rest","death","clip"],"default":"rest"},"clip":{"type":"string"},
                 "start_ms":{"type":"number","minimum":0},"seconds":{"type":"number","minimum":0.5,"maximum":30,"default":10},
                 "drop":{"type":"number"},"tilt_x_deg":{"type":"number"},"tilt_y_deg":{"type":"number"},
                 "floor":{"type":"boolean","default":true},"wind":{"type":"boolean"},"wind_g":{"type":"number"},"blast":{"type":"boolean"},
                 "loop":{"type":"boolean","default":true,"description":"A clip that loops plays on round; off, once and held."},
                 "ragdolls":{"type":"string","enum":["let_go","as_animated","whole_model"],"default":"let_go","description":"What is let go: every ragdoll but a Never one; each as the clip has it; or, under StarCraft II, the whole model as the game drops it."},
                 "render":{"type":"boolean","description":"Through the physics_sim tool: a strip of the run, as render draws one."},
                 "frames":{"type":"integer","minimum":1,"maximum":16,"default":8,"description":"render: the strip's tiles, evenly over the run."},
                 "view":{"type":"string","enum":["front","back","left","right","top","bottom","iso"],"default":"left","description":"render: the strip's camera."})"),
          {.readOnly = true, .idempotent = true}, SimTest);
}

} // namespace whiteout::flakes::edit::commands
