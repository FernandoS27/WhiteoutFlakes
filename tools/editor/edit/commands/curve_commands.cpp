// Fit Curves as commands (SC2_CURVE_LIFT_DESIGN.md §8.2): a copy fitted and
// applied as one undo step, as `clip_reduce` reduces, and the way back to
// lines. `anim_commands.cpp` is at its ceiling, so the two live here.

#include "edit/commands/curve_jobs.h"

#include "edit/anim_entries.h"
#include "edit/commands/command_args.h"
#include "edit/curve_fit_tool.h"
#include "edit/edit_session.h"

#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/profile.h>

#include <algorithm>
#include <memory>

namespace whiteout::flakes::edit::commands {

namespace {

std::vector<u32> ClipsArg(Args& args, const EditSession& session) {
    if (args.Has("clips") && !LiftsEveryClip(session.Document(), session.ModelIndex()))
        return args.Handles(HandleKind::Clip, "clips");
    std::vector<u32> clips;
    for (u32 c = 0; c < session.Document().clips.size(); ++c)
        if (session.Document().clips[c].model == session.ModelIndex())
            clips.push_back(c);
    return clips;
}

/// The nodes' channels, or every channel when no `nodes` came.
std::vector<u32> ChannelsArg(Args& args, const EditSession& session) {
    if (!args.Has("nodes"))
        return {};
    const std::vector<u32> nodes = args.Handles(HandleKind::Node, "nodes");
    return NodeChannels(session.Document(), session.ModelIndex(), nodes);
}

const char* kOffered = "Fit Curves is offered under the StarCraft II and Warcraft III profiles only.";
const char* kEvery = "Under Warcraft III a channel holds one controller, so curves are fitted and baked in every "
                     "animation: clips is refused there.";

bool Offered(const EditSession& session) {
    return wem::IsStarCraft(session.Profile()) || wem::IsWc3(session.Profile());
}

json::Value Row(const EditSession& session, const wem::CurveFitRow& row) {
    json::Value out = json::Value::object();
    out.set("node", json::Value::string(session.Handles().HandleOf(HandleKind::Node, row.index)));
    out.set("keys_before", Num(static_cast<f64>(row.keysBefore)));
    out.set("keys_after", Num(static_cast<f64>(row.keysAfter)));
    out.set("tracks_lifted", Num(row.tracksLifted));
    out.set("tracks_left", Num(row.tracksLeft));
    out.set("max_error", Num(row.maxError));
    return out;
}

CommandResult ClipFitCurves(CommandContext& context, const json::Value& json) {
    std::string error;
    std::optional<CurveFitJob> job = PrepareCurveFit(context, json, error);
    if (!job)
        return CommandResult::Fail(error);
    SolveCurveFit(*job);
    return FinishCurveFit(context.session, *job);
}
CommandResult ClipBakeCurves(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    if (!Offered(session))
        return CommandResult::Fail(kOffered);
    if (LiftsEveryClip(session.Document(), session.ModelIndex()) && json.find("clips"))
        return CommandResult::Fail(kEvery);
    Args args(json, session);
    const std::vector<u32> clips = ClipsArg(args, session);
    const std::vector<u32> channels = ChannelsArg(args, session);
    if (!args.Ok())
        return args.Failed();
    std::pair<u64, u64> keys;
    AnimEdit edit = BakeToLinear(session.Document(), session.ModelIndex(), clips, channels, &keys);
    if (!session.Commit(std::move(edit)))
        return CommandResult::Fail("No curve in the scope to bake.");
    CommandResult result;
    result.text = "Baked the curves to lines: keys " + std::to_string(keys.first) + " to " +
                  std::to_string(keys.second) + ".";
    result.data.set("keys_before", Num(static_cast<f64>(keys.first)));
    result.data.set("keys_after", Num(static_cast<f64>(keys.second)));
    return result;
}

} // namespace

std::optional<CurveFitJob> PrepareCurveFit(CommandContext& context, const json::Value& json, std::string& error) {
    EditSession& session = context.session;
    if (!Offered(session)) {
        error = kOffered;
        return std::nullopt;
    }
    if (LiftsEveryClip(session.Document(), session.ModelIndex()) && json.find("clips")) {
        error = kEvery;
        return std::nullopt;
    }
    Args args(json, session);
    CurveFitJob job;
    job.run.clips = ClipsArg(args, session);
    job.options.channels = ChannelsArg(args, session);
    job.percent = args.Number("percent", 0.5f);
    const bool bezier = args.Enum("curve", {{"hermite", false}, {"bezier", true}}, false);
    const f32 worth = args.Number("worth_percent", 75.0f);
    job.options.refine = args.Bool("refine", false);
    job.dryRun = args.Bool("dry_run", false);
    if (!args.Ok()) {
        error = args.Error();
        return std::nullopt;
    }
    session.Settle();
    job.model = session.ModelIndex();
    job.document = std::make_shared<wem::Document>(session.Document());
    job.run.height = wem::ModelHeight(job.document->models[job.model]);
    job.options.tolerance = std::max(job.percent, 0.001f) * 0.01f * job.run.height;
    job.options.vectors = bezier ? wem::Interpolation::Bezier : wem::Interpolation::Hermite;
    job.options.worthShare = worth * 0.01f;
    job.options.clips = job.run.clips;
    job.serial = session.Serial();
    job.generation = session.Generation();
    return job;
}

void SolveCurveFit(CurveFitJob& job) {
    job.run.report = wem::FitCurves(*job.document, job.model, job.options);
    job.run.fitted = std::move(job.document);
}

CommandResult FinishCurveFit(EditSession& session, CurveFitJob& job) {
    if (session.Serial() != job.serial || session.Generation() != job.generation)
        return CommandResult::Fail("The model changed while the curves were fitting; nothing was written. Run it "
                                   "again.");
    const wem::CurveFitReport& report = job.run.report;
    if (!job.dryRun && (report.tracksLifted == 0 ||
                        !session.Commit(ApplyCurveFit(session.Document(), job.model, job.run))))
        return CommandResult::Fail("No track pays to lift at that tolerance.");
    CommandResult result;
    result.text = std::string(job.dryRun ? "Would lift " : "Lifted ") + std::to_string(report.tracksLifted) +
                  " tracks to curves, keys " + std::to_string(report.keysBefore) + " to " +
                  std::to_string(report.keysAfter) + ", within " + std::to_string(job.percent) +
                  "% of the model's height.";
    result.data.set("keys_before", Num(static_cast<f64>(report.keysBefore)));
    result.data.set("keys_after", Num(static_cast<f64>(report.keysAfter)));
    result.data.set("split_keys", Num(static_cast<f64>(report.splitKeys)));
    result.data.set("tracks_lifted", Num(report.tracksLifted));
    result.data.set("tracks_left", Num(report.tracksLeft));
    result.data.set("tolerance", Num(report.tolerance));
    result.data.set("max_error", Num(report.maxError));
    result.data.set("kept_linear", Num(static_cast<f64>(report.kept.size())));
    json::Value nodes = json::Value::array();
    for (const wem::CurveFitRow& row : report.nodes)
        nodes.push(Row(session, row));
    result.data.set("nodes", std::move(nodes));
    return result;
}

void RegisterCurveCommands(CommandRegistry& r) {
    r.Add("clip_fit_curves",
          "Lift clips' linear tracks to Hermite or Bezier curves that play the same within percent of the model's "
          "height (0.5 by default), where a track's curve stores at most worth_percent of its keys' numbers. "
          "StarCraft II and Warcraft III profiles; under Warcraft III every animation, a channel in all or in none.",
          R"({"type":"object","properties":{"clips":{"description":"Clip handles; all of the model's when absent."},
            "nodes":{"description":"Node handles: only their tracks; all when absent."},
            "percent":{"type":"number","minimum":0.001,"maximum":10,"default":0.5},
            "curve":{"type":"string","enum":["hermite","bezier"],"default":"hermite"},
            "worth_percent":{"type":"number","minimum":1,"maximum":300,"default":75},
            "refine":{"type":"boolean","default":false,
              "description":"Lawson's reweighting where a solve just misses: some fewer keys, slower."},
            "dry_run":{"type":"boolean","default":false}},"additionalProperties":false})",
          {}, ClipFitCurves);
    r.Add("clip_bake_curves",
          "Bake clips' Hermite and Bezier tracks to linear keys on the frame grid, thinned within 0.1% of the "
          "model's height: Fit Curves' way back. StarCraft II and Warcraft III profiles (every animation there).",
          R"({"type":"object","properties":{"clips":{"description":"Clip handles; all of the model's when absent."},
            "nodes":{"description":"Node handles: only their tracks; all when absent."}},
            "additionalProperties":false})",
          {}, ClipBakeCurves);
}

} // namespace whiteout::flakes::edit::commands
