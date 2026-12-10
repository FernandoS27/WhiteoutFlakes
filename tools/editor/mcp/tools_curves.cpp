// clip_edit's fit_curves as a job (SC2_CURVE_LIFT_DESIGN.md §8.2): a whole
// model takes seconds, so it fits on a task and lands as one group, as
// skin_auto's solves do. Every other clip_edit op is RunCommandTool's.

#include "mcp/tools.h"

#include "app/viewer_app.h"
#include "edit/commands/curve_jobs.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "io/load_task.h"
#include "mcp/command_batch.h"
#include "mcp/schema_check.h"

#include <memory>

namespace whiteout::flakes::mcp {

namespace commands = ::whiteout::flakes::edit::commands;

namespace {

ToolOutcome Done(ToolResult result) {
    ToolOutcome outcome;
    outcome.result = std::move(result);
    return outcome;
}

} // namespace

ToolOutcome RunClipEdit(ToolContext& context) {
    if (context.args.stringOf("op") != "fit_curves")
        return RunCommandTool(context);
    json::Value commandArgs;
    std::string label;
    std::string error;
    const commands::CommandSpec* spec = CommandOf(context.slot.tool->name, context.args, commandArgs, label, error);
    if (!spec)
        return Done(ErrorResult(error.empty() ? "That command is missing from this build." : error));
    if (std::optional<SchemaError> bad = ValidateAgainst(spec->schema, commandArgs))
        return Done(ErrorResult(spec->name + ": " + bad->path + " " + bad->message + "."));
    edit::EditSession* session = context.app.Edit().Session();
    if (!session)
        return Done(ErrorResult("The active document is not in Edit Mode. doc_open enters it."));
    commands::CommandContext prepareContext{*session};
    std::optional<commands::CurveFitJob> prepared = commands::PrepareCurveFit(prepareContext, commandArgs, error);
    if (!prepared)
        return Done(ErrorResult(error));
    auto job = std::make_shared<commands::CurveFitJob>(std::move(*prepared));
    ToolOutcome outcome;
    outcome.job = context.host.StartJob(label.substr(5), context.owner);
    std::shared_ptr<JobState> state = outcome.job;
    ViewerApp* app = &context.app;
    app->Tasks().Run(
        "Agent: " + label.substr(5),
        [job, state](io::ProgressMonitor& monitor) {
            monitor.Begin("Agent curves", 0);
            job->options.cancelled = [&monitor, state] { return monitor.Cancelled() || state->slot->cancelled.load(); };
            job->options.progress = [&monitor, state](u32 done, u32 total) {
                monitor.SetProgress(static_cast<f64>(done), static_cast<f64>(total));
                state->total = total;
                state->done = done;
            };
            commands::SolveCurveFit(*job);
            job->options.cancelled = nullptr;
            job->options.progress = nullptr;
            return io::TaskResult::Ok();
        },
        [app, job, state, label](const io::TaskOutcome& done) {
            McpHost* host = app->Mcp();
            if (!host)
                return;
            ToolResult result;
            edit::EditSession* s = app->Edit().Session();
            if (done.cancelled || state->slot->cancelled) {
                result = ErrorResult("Stopped before the curves were fitted; nothing was written.");
            } else if (!done.ok) {
                result = ErrorResult("The curve fit failed; nothing was written.");
            } else if (!s) {
                result = ErrorResult("The document left Edit Mode while the curves fitted; nothing was written.");
            } else {
                s->BeginGroup(label);
                commands::CommandResult ran = commands::FinishCurveFit(*s, *job);
                if (ran.ok)
                    s->EndGroup();
                else
                    s->AbortGroup();
                if (!ran.ok) {
                    result = ErrorResult(ran.error);
                } else if (job->dryRun) {
                    result = TextResult(ran.text, std::move(ran.data));
                } else {
                    ran.data.set("undo_label", json::Value::string(label));
                    result = TextResult(ran.text + " Undo: \"" + label + "\".", std::move(ran.data));
                }
            }
            host->FinishJob(state, std::move(result));
        },
        /*cancellable=*/true, /*modal=*/false);
    return outcome;
}

} // namespace whiteout::flakes::mcp
