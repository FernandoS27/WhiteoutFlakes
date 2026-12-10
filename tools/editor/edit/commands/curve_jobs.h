#pragma once

// ============================================================================
// `clip_fit_curves` in three steps, as `skin_auto` (skin_jobs.h): the registry
// command solves inline, the MCP adapter solves on a task and finishes on the
// main thread only when the document is still the one the fit was taken from.
// ============================================================================

#include "edit/commands/command_registry.h"
#include "edit/curve_fit_tool.h"

#include <whiteout/models/wem/anim/curve_fit.h>

#include <memory>
#include <optional>
#include <string>

namespace whiteout::flakes::edit::commands {

struct CurveFitJob {
    std::shared_ptr<wem::Document> document;  ///< The copy the solve fits.
    u32 model = 0;
    wem::CurveFitOptions options;
    CurveFitRun run;
    f32 percent = 0.5f;
    bool dryRun = false;
    u64 serial = 0;      ///< `EditSession::Serial` at the prepare.
    u32 generation = 0;  ///< `EditSession::Generation` at the prepare.
};

/// The arguments read and the copy taken. Nothing when @p error says why.
std::optional<CurveFitJob> PrepareCurveFit(CommandContext& context, const json::Value& args, std::string& error);

/// The fit, on any thread: it reads and writes only the job.
void SolveCurveFit(CurveFitJob& job);

/// The finish, on the thread that owns the session: one undo step, or a
/// failure when the model moved while it fitted.
CommandResult FinishCurveFit(EditSession& session, CurveFitJob& job);

} // namespace whiteout::flakes::edit::commands
