// M1's tools (MCP_SERVER_PLAN.md M1.2-M1.7): the routers and direct tools over
// the command registry, command_find / command_run, history, edit_batch, the
// documents and the manual search. Every call that changes the document is one
// journal group, "MCP: <tool> <op>", so one Undo takes it back.

#include "mcp/tools.h"

#include "app/viewer_app.h"
#include "edit/commands/command_registry.h"
#include "edit/commands/skin_jobs.h"
#include "io/load_task.h"
#include "edit/model_create.h"
#include "edit/edit_session.h"
#include "io/wem/wem_import.h"
#include "mcp/command_batch.h"
#include "mcp/routers.h"
#include "settings_ini.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <thread>

#include <whiteout/utils/simple_thread_pool.h>

namespace whiteout::flakes::mcp {

namespace commands = ::whiteout::flakes::edit::commands;
namespace wem = ::whiteout::models::wem;
namespace fs = std::filesystem;

namespace {

json::Value Str(std::string_view s) {
    return json::Value::string(std::string(s));
}

ToolOutcome Done(ToolResult result) {
    ToolOutcome outcome;
    outcome.result = std::move(result);
    return outcome;
}

edit::EditSession* SessionOr(ViewerApp& app, std::string& error) {
    if (edit::EditSession* session = app.Edit().Session())
        return session;
    error = app.Documents().Active()
                ? "The active document is not in Edit Mode. doc_open enters it; so does Edit in the ribbon."
                : "No document is open. doc_new makes one; doc_open opens a file.";
    return nullptr;
}

/// One registry command as one journal group, as the model reads it.
ToolResult RunAsTool(ViewerApp& app, const commands::CommandSpec& spec, const json::Value& args,
                     const std::string& label) {
    std::string error;
    edit::EditSession* session = SessionOr(app, error);
    if (!session)
        return ErrorResult(error);
    usize steps = 0;
    commands::CommandResult ran = RunGrouped(*session, spec, args, label, &steps);
    if (!ran.ok)
        return ErrorResult(ran.error);
    std::string text = ran.text;
    if (steps) {
        text += " Undo: \"" + label + "\".";
        ran.data.set("undo_label", Str(label));
    }
    return TextResult(std::move(text), std::move(ran.data));
}

bool IsMcpLabel(const std::string& label) {
    return label.rfind("MCP:", 0) == 0;
}

} // namespace

// ---- The registry's tools -----------------------------------------------------------

ToolOutcome RunCommandTool(ToolContext& context) {
    json::Value commandArgs;
    std::string label;
    std::string error;
    const commands::CommandSpec* spec = CommandOf(context.slot.tool->name, context.args, commandArgs, label, error);
    if (!spec)
        return Done(ErrorResult(error.empty() ? "That command is missing from this build." : error));
    return Done(RunAsTool(context.app, *spec, commandArgs, label));
}

ToolOutcome RunCommandFind(ToolContext& context) {
    const json::Value& args = context.args;
    const commands::CommandRegistry& registry = commands::Registry();
    json::Value list = json::Value::array();
    if (const std::string& name = args.stringOf("name"); !name.empty()) {
        const commands::CommandSpec* spec = registry.Get(name);
        if (!spec) {
            std::string near;
            for (const commands::CommandSpec* s : registry.Find(name, 5))
                near += (near.empty() ? "" : ", ") + s->name;
            return Done(ErrorResult("No command is called '" + name + "'." +
                                    (near.empty() ? "" : " Nearest: " + near + ".")));
        }
        json::Value item = json::Value::object();
        item.set("name", Str(spec->name));
        item.set("summary", Str(spec->summary));
        item.set("schema", spec->schema);
        item.set("read_only", json::Value::boolean(spec->hints.readOnly));
        item.set("destructive", json::Value::boolean(spec->hints.destructive));
        list.push(std::move(item));
        json::Value out = json::Value::object();
        out.set("commands", std::move(list));
        return Done(TextResult(spec->name + ": " + spec->summary, std::move(out)));
    }
    const usize limit = args.find("limit") ? args.u32Of("limit") : 20u;
    const std::vector<const commands::CommandSpec*> found = registry.Find(args.stringOf("query"), limit);
    for (const commands::CommandSpec* spec : found) {
        json::Value item = json::Value::object();
        item.set("name", Str(spec->name));
        item.set("summary", Str(spec->summary));
        list.push(std::move(item));
    }
    json::Value out = json::Value::object();
    out.set("commands", std::move(list));
    out.set("total", json::Value::number(static_cast<f64>(registry.All().size())));
    return Done(TextResult(std::to_string(found.size()) + " of " + std::to_string(registry.All().size()) +
                               " commands. command_find {\"name\": ...} gives one's schema.",
                           std::move(out)));
}

ToolOutcome RunCommandRun(ToolContext& context) {
    const std::string& name = context.args.stringOf("name");
    const commands::CommandSpec* spec = commands::Registry().Get(name);
    if (!spec)
        return Done(ErrorResult("No command is called '" + name + "'. command_find lists them."));
    const json::Value* args = context.args.find("args");
    const json::Value empty = json::Value::object();
    return Done(RunAsTool(context.app, *spec, args ? *args : empty, "MCP: " + name));
}

ToolOutcome RunExtendedCommand(ToolContext& context) {
    const std::string name = context.slot.tool->name.substr(4);
    const commands::CommandSpec* spec = commands::Registry().Get(name);
    if (!spec)
        return Done(ErrorResult("No command is called '" + name + "'. command_find lists them."));
    return Done(RunAsTool(context.app, *spec, context.args, "MCP: " + name));
}

// ---- edit_batch ---------------------------------------------------------------------

ToolOutcome RunEditBatch(ToolContext& context) {
    std::string error;
    edit::EditSession* session = SessionOr(context.app, error);
    if (!session)
        return Done(ErrorResult(error));
    const json::Value& ops = context.args.arrayOf("ops");
    const bool dryRun = context.args.boolOf("dry_run", false);
    const std::string label = "MCP: edit_batch (" + std::to_string(ops.size()) + " ops)";
    BatchOutcome outcome = RunBatch(*session, ops, context.args.boolOf("atomic", true), dryRun, label);
    json::Value out = json::Value::object();
    out.set("ops", std::move(outcome.ops));
    out.set("before", std::move(outcome.before));
    out.set("after", std::move(outcome.after));
    out.set("applied", json::Value::boolean(outcome.applied));
    if (!outcome.error.empty()) {
        ToolResult result = TextResult("Nothing was applied (atomic): " + outcome.error, std::move(out));
        result.isError = true;
        return Done(std::move(result));
    }
    std::string text;
    if (dryRun)
        text = "Dry run: " + std::to_string(outcome.ran) + " op(s) ran and were undone; data.after is what they "
               "would leave.";
    else
        text = "Ran " + std::to_string(outcome.ran) + " op(s) as one step" +
               (outcome.failed ? " (" + std::to_string(outcome.failed) + " failed, see data.ops)" : std::string()) +
               ". Undo: \"" + label + "\".";
    ToolResult result = TextResult(std::move(text), std::move(out));
    result.isError = outcome.ran == 0;
    return Done(std::move(result));
}

// ---- history --------------------------------------------------------------------------

ToolOutcome RunHistory(ToolContext& context) {
    std::string error;
    edit::EditSession* session = SessionOr(context.app, error);
    if (!session)
        return Done(ErrorResult(error));
    const json::Value& args = context.args;
    const std::string& action = args.stringOf("action");
    const bool includeUser = args.boolOf("include_user", false);
    const u32 steps = args.find("steps") ? args.u32Of("steps") : 1u;
    json::Value out = json::Value::object();

    if (action == "undo" || action == "redo") {
        const bool undo = action == "undo";
        u32 done = 0;
        for (; done < steps; ++done) {
            const std::string& label = undo ? session->UndoLabel() : session->RedoLabel();
            if (!(undo ? session->CanUndo() : session->CanRedo()))
                break;
            if (!includeUser && !IsMcpLabel(label)) {
                if (done == 0)
                    return Done(ErrorResult(std::string("The next step to ") + action +
                                            " is the user's, not yours; pass include_user to step it anyway."));
                break;
            }
            if (!(undo ? session->Undo() : session->Redo()))
                break;
        }
        out.set("steps", json::Value::number(done));
        out.set("journal_cursor", json::Value::number(static_cast<f64>(session->JournalCursor())));
        return Done(TextResult((undo ? "Undid " : "Redid ") + std::to_string(done) + " step(s).", std::move(out)));
    }
    if (action == "checkpoint") {
        const Checkpoint& c = context.host.AddCheckpoint(session->Serial(), session->JournalCursor());
        out.set("checkpoint", Str(c.id));
        return Done(TextResult("Checkpoint " + c.id + " at journal position " + std::to_string(c.cursor) + ".",
                               std::move(out)));
    }
    if (action == "restore") {
        const Checkpoint* c = context.host.FindCheckpoint(args.stringOf("checkpoint"));
        if (!c)
            return Done(ErrorResult("No checkpoint is called '" + args.stringOf("checkpoint") + "'."));
        if (c->session != session->Serial())
            return Done(ErrorResult("That checkpoint belongs to another document."));
        if (c->cursor > session->JournalSize())
            return Done(ErrorResult("The journal no longer reaches that checkpoint."));
        const usize now = session->JournalCursor();
        if (c->cursor > now)
            return Done(ErrorResult("That checkpoint is ahead of the journal; history redo reaches it."));
        for (usize i = c->cursor; i < now; ++i)
            if (!IsMcpLabel(session->JournalLabelAt(i)))
                return Done(ErrorResult("The user has edited since " + c->id + "; restoring would undo their work. "
                                        "history list shows the steps."));
        u32 undone = 0;
        while (session->JournalCursor() > c->cursor && session->Undo())
            ++undone;
        out.set("steps", json::Value::number(undone));
        return Done(TextResult("Restored " + c->id + ": undid " + std::to_string(undone) + " step(s).", std::move(out)));
    }
    // list
    const u32 count = args.find("count") ? args.u32Of("count") : 10u;
    json::Value list = json::Value::array();
    usize i = session->JournalCursor();
    while (i > 0 && list.size() < count) {
        const u32 group = session->JournalGroupAt(i - 1);
        json::Value row = json::Value::object();
        if (group != 0) {
            row.set("label", Str(session->JournalLabelAt(i - 1)));
            row.set("by", Str(IsMcpLabel(session->JournalLabelAt(i - 1)) ? "agent" : "user"));
            while (i > 0 && session->JournalGroupAt(i - 1) == group)
                --i;
        } else {
            row.set("label", Str(session->JournalSelectionAt(i - 1) ? "a selection" : "an edit"));
            row.set("by", Str("user"));
            --i;
        }
        list.push(std::move(row));
    }
    // The text first: an argument list may move `out` before it reads it.
    std::string text = "The last " + std::to_string(list.size()) + " step(s), newest first.";
    out.set("steps", std::move(list));
    out.set("can_redo", json::Value::boolean(session->CanRedo()));
    return Done(TextResult(std::move(text), std::move(out)));
}

// ---- Documents --------------------------------------------------------------------------

ToolOutcome RunDocNew(ToolContext& context) {
    ViewerApp& app = context.app;
    const std::string& profileName = context.args.stringOf("profile");
    edit::NewModelSpec spec;
    spec.profile = profileName == "wc3_reforged" ? wem::ProfileId::Wc3Reforged
                   : profileName == "generic"    ? wem::ProfileId::Generic
                                                 : wem::ProfileId::Wc3Classic;
    spec.name = context.args.stringOf("name");
    auto held = std::make_shared<io::WemDocument>();
    held->document = edit::NewModelDocument(spec);
    held->name = held->document.name;
    const std::string title = held->name;
    if (!app.Loader().OpenNewWemDocument(std::move(held), edit::DrawnProfile(spec.profile), title))
        return Done(ErrorResult("The new document could not be opened."));
    if (!app.Edit().Session() && !app.Edit().EnterOpened())
        return Done(ErrorResult("The new document opened but did not enter Edit Mode: " + app.Edit().Status()));
    json::Value out = json::Value::object();
    out.set("title", Str(title));
    out.set("profile", Str(wem::ToString(spec.profile)));
    return Done(TextResult("Opened a new " + std::string(wem::ToString(spec.profile)) + " document '" + title +
                               "' in Edit Mode. It is empty: mesh_create adds geometry, node_edit adds bones.",
                           std::move(out)));
}

ToolOutcome RunDocOpen(ToolContext& context) {
    ViewerApp& app = context.app;
    const std::string& path = context.args.stringOf("path");
    const i32 before = app.Documents().Count();
    if (!app.Loader().LoadModel(io::FsPathFromUtf8(path)))
        return Done(ErrorResult("Could not open '" + path + "': no such file, or no opened storage holds it."));
    if (app.Documents().Count() == before)
        return Done(ErrorResult("'" + path + "' did not open a new tab."));
    json::Value out = json::Value::object();
    out.set("title", Str(app.Documents().Active()->title));
    if (!app.Edit().Session()) {
        ConversionOptimize optimize;
        optimize.meshes = optimize.blended = optimize.nodes = optimize.materials = optimize.keys = false;
        optimize.ask = false;
        if (context.args.boolOf("optimize", false)) {
            optimize = app.Edit().Optimize();
            optimize.ask = false;
        }
        if (!app.Edit().Enter(optimize)) {
            out.set("edit_mode", json::Value::boolean(false));
            out.set("why", Str(app.Edit().Status()));
            return Done(TextResult("Opened '" + path + "' for viewing; it cannot be edited: " + app.Edit().Status() +
                                       " render still works.",
                                   std::move(out)));
        }
    }
    out.set("edit_mode", json::Value::boolean(true));
    const edit::EditSession* session = app.Edit().Session();
    out.set("profile", Str(wem::ToString(session->Profile())));
    return Done(TextResult("Opened '" + path + "' in Edit Mode as " + wem::ToString(session->Profile()) +
                               ". scene_query lists what it holds.",
                           std::move(out)));
}

fs::path DocumentFolder(ViewerApp& app, const edit::EditSession& session) {
    if (!app.Documents().ActiveState().modelPath.empty())
        return app.Documents().ActiveState().modelPath.parent_path();
    if (!session.SavePath().empty())
        return session.SavePath().parent_path();
    return {};
}

bool InsideAllowedFolders(ToolContext& context, const edit::EditSession& session, const fs::path& full,
                          std::string& error) {
    // Allowed folders: the document's own and the ones the user listed.
    std::vector<fs::path> roots;
    if (!context.app.Documents().ActiveState().modelPath.empty())
        roots.push_back(context.app.Documents().ActiveState().modelPath.parent_path());
    if (!session.SavePath().empty())
        roots.push_back(session.SavePath().parent_path());
    for (const std::string& root : context.host.Roots())
        roots.push_back(io::FsPathFromUtf8(root));
    std::error_code ec;
    for (const fs::path& root : roots) {
        const fs::path base = fs::weakly_canonical(root, ec);
        const fs::path relative = full.lexically_relative(base);
        if (!relative.empty() && relative.native()[0] != '.')
            return true;
    }
    std::string list;
    for (const fs::path& root : roots)
        list += (list.empty() ? "" : ", ") + io::PathToUtf8(root);
    error = "'" + io::PathToUtf8(full) + "' is outside the folders the agent may write into (" +
            (list.empty() ? std::string("none yet") : list) +
            "). The user adds folders to Mcp.Roots in the editor's settings file, or starts it with --mcp-root <dir>.";
    return false;
}

ToolOutcome RunDocSave(ToolContext& context) {
    ViewerApp& app = context.app;
    std::string error;
    edit::EditSession* session = SessionOr(app, error);
    if (!session)
        return Done(ErrorResult(error));
    const fs::path target = io::FsPathFromUtf8(context.args.stringOf("path"));
    std::error_code ec;
    const fs::path full = fs::weakly_canonical(fs::absolute(target, ec), ec);
    if (!InsideAllowedFolders(context, *session, full, error))
        return Done(ErrorResult(error));
    std::string ext = io::PathToUtf8(full.extension());
    std::transform(ext.begin(), ext.end(), ext.begin(), [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
    const bool textures = context.args.boolOf("textures", true);
    app.Edit().PrepareExport();
    ExportOutcome outcome;
    if (ext == ".wem") {
        outcome = app.Exports().ExportWem(full);
        if (outcome.ok)
            app.Edit().MarkSaved(full);
    } else if (ext == ".mdx" || ext == ".mdl") {
        MdxExportOptions options;
        options.profile = session->DrawnProfile() == wem::ProfileId::Wc3Classic ? wem::ProfileId::Wc3Classic
                                                                                : wem::ProfileId::Wc3Reforged;
        options.textures = textures;
        outcome = app.Exports().ExportMdx(full, options);
    } else if (ext == ".m3") {
        M3ExportOptions options;
        options.textures = textures;
        outcome = app.Exports().ExportM3(full, options);
    } else if (ext == ".gltf" || ext == ".glb") {
        GltfExportOptions options;
        options.binary = ext == ".glb";
        options.textures = textures;
        outcome = app.Exports().ExportGltf(full, options);
    } else if (ext == ".fbx") {
        FbxExportOptions options;
        options.textures = textures;
        outcome = app.Exports().ExportFbx(full, options);
    } else if (ext == ".obj") {
        ObjExportOptions options;
        options.textures = textures;
        outcome = app.Exports().ExportObj(full, options);
    } else {
        return Done(ErrorResult("'" + ext + "' is not a format doc_save writes: .wem, .mdx, .mdl, .m3, .gltf, .glb, "
                                ".fbx or .obj."));
    }
    LogOutcome("MCP doc_save", outcome);
    if (!outcome.ok)
        return Done(ErrorResult("The save failed: " + outcome.error));
    json::Value out = json::Value::object();
    out.set("path", Str(io::PathToUtf8(full)));
    json::Value written = json::Value::array();
    for (const std::string& line : outcome.summary)
        written.push(Str(line));
    json::Value notes = json::Value::array();
    for (const std::string& line : outcome.notes)
        notes.push(Str(line));
    out.set("written", std::move(written));
    out.set("notes", std::move(notes));
    out.set("diagnostics", Str(outcome.diagnostics));
    std::string text = "Wrote " + io::PathToUtf8(full) + ".";
    for (const std::string& line : outcome.summary)
        text += " " + line;
    if (outcome.diagnosticCount)
        text += " " + std::to_string(outcome.diagnosticCount) + " conversion diagnostic(s): see data.diagnostics.";
    return Done(TextResult(std::move(text), std::move(out)));
}

// ---- Jobs (M3.1) ----------------------------------------------------------------------

ToolOutcome RunSkinAuto(ToolContext& context) {
    const std::string& mode = context.args.stringOf("mode");
    if (!mode.empty() && mode != "heat" && mode != "geodesic")
        return RunCommandTool(context);
    std::string error;
    edit::EditSession* session = SessionOr(context.app, error);
    if (!session)
        return Done(ErrorResult(error));
    // Prepared here, in the drain, against the document as it is now.
    commands::CommandContext prepareContext{*session};
    std::optional<commands::SkinAutoJob> prepared = commands::PrepareSkinAuto(prepareContext, context.args, error);
    if (!prepared)
        return Done(ErrorResult(error));
    auto job = std::make_shared<commands::SkinAutoJob>(std::move(*prepared));
    const std::string label = "MCP: skin_auto " + (mode.empty() ? std::string("heat") : mode);
    ToolOutcome outcome;
    outcome.job = context.host.StartJob(label.substr(5), context.owner);
    std::shared_ptr<JobState> state = outcome.job;
    ViewerApp* app = &context.app;
    // The solve on a task: it reads only the job, and talks back through the
    // job's atomics, which the drain turns into progress.
    app->Tasks().Run(
        "Agent: " + label.substr(5),
        [job, state](io::ProgressMonitor& monitor) {
            monitor.Begin("Agent skin", 0);
            const u32 cores = std::thread::hardware_concurrency();
            whiteout::utils::SimpleThreadPool pool(cores > 2 ? cores - 1 : 1);
            wem::skinning::GenerateControl control;
            control.pool = &pool;
            control.cancelled = [&monitor, state] { return monitor.Cancelled() || state->slot->cancelled.load(); };
            control.progress = [&monitor, state](u32 done, u32 total) {
                monitor.SetProgress(static_cast<f64>(done), static_cast<f64>(total));
                state->total = total;
                state->done = done;
            };
            edit::SolveSkinGenerate(job->job, control);
            return io::TaskResult::Ok();
        },
        // Finished on the main thread, as one group, if the document is still
        // the one it was taken from.
        [app, job, state, label](const io::TaskOutcome& done) {
            McpHost* host = app->Mcp();
            if (!host)
                return;
            ToolResult result;
            edit::EditSession* s = app->Edit().Session();
            if (done.cancelled || job->job.run.cancelled || state->slot->cancelled) {
                result = ErrorResult("Stopped before the skin was solved; nothing was written.");
            } else if (!done.ok) {
                result = ErrorResult("The skin solve failed; nothing was written.");
            } else if (!s) {
                result = ErrorResult("The document left Edit Mode while the skin solved; nothing was written.");
            } else {
                s->BeginGroup(label);
                commands::CommandResult ran = commands::FinishSkinAuto(*s, *job);
                if (ran.ok)
                    s->EndGroup();
                else
                    s->AbortGroup();
                if (ran.ok) {
                    ran.data.set("undo_label", Str(label));
                    result = TextResult(ran.text + " Undo: \"" + label + "\".", std::move(ran.data));
                } else {
                    result = ErrorResult(ran.error);
                }
            }
            host->FinishJob(state, std::move(result));
        },
        /*cancellable=*/true, /*modal=*/false);
    return outcome;
}

ToolOutcome RunJobStatus(ToolContext& context) {
    const std::string& wanted = context.args.stringOf("job");
    json::Value list = json::Value::array();
    std::string text;
    for (const std::shared_ptr<JobState>& job : context.host.Jobs()) {
        if (!wanted.empty() && job->id != wanted)
            continue;
        json::Value row = json::Value::object();
        row.set("job", Str(job->id));
        row.set("tool", Str(job->tool));
        row.set("state", Str(!job->finished ? "running" : job->failed ? "failed" : "done"));
        row.set("done", json::Value::number(job->done.load()));
        row.set("total", json::Value::number(job->total.load()));
        row.set("seconds", json::Value::number(std::chrono::duration<f64>(Clock::now() - job->started).count()));
        if (job->finished)
            row.set("outcome", Str(job->outcome));
        text += " " + job->id + " " + job->tool + ": " +
                (!job->finished ? "running (" + std::to_string(job->done.load()) + "/" +
                                      std::to_string(job->total.load()) + ")"
                                : job->outcome);
        list.push(std::move(row));
    }
    if (!wanted.empty() && list.size() == 0)
        return Done(ErrorResult("No job is called '" + wanted + "'; job_status with no job lists them."));
    json::Value out = json::Value::object();
    out.set("jobs", std::move(list));
    return Done(TextResult(text.empty() ? "No jobs this session." : "Jobs:" + text, std::move(out)));
}

// ---- validate ---------------------------------------------------------------------------

namespace {

/// `export:<profile>`: the .mdx written to a scratch file without textures, its
/// report kept, the file deleted. No `PrepareExport`: it journals the extents,
/// and a check must not add a step.
json::Value ExportDryRun(ViewerApp& app, const edit::EditSession& session, wem::ProfileId profile, bool& ok,
                         std::string& text) {
    json::Value out = json::Value::object();
    std::error_code ec;
    const fs::path scratch =
        fs::temp_directory_path(ec) / ("whiteoutflakes-validate-" + std::to_string(session.Serial()) + ".mdx");
    MdxExportOptions options;
    options.profile = profile;
    options.textures = false;
    const ExportOutcome outcome = app.Exports().ExportMdx(scratch, options);
    fs::remove(scratch, ec);
    out.set("ok", json::Value::boolean(outcome.ok));
    if (!outcome.ok)
        out.set("error", Str(outcome.error));
    json::Value notes = json::Value::array();
    for (const std::string& line : outcome.notes)
        notes.push(Str(line));
    out.set("notes", std::move(notes));
    out.set("diagnostic_count", json::Value::number(static_cast<f64>(outcome.diagnosticCount)));
    out.set("diagnostics", Str(outcome.diagnostics));
    ok = ok && outcome.ok;
    text += outcome.ok ? " export: writes, with " + std::to_string(outcome.diagnosticCount) +
                             " conversion diagnostic(s)" + (outcome.diagnosticCount ? " (see diagnostics)." : ".")
                       : " export: fails: " + outcome.error;
    return out;
}

} // namespace

ToolOutcome RunValidate(ToolContext& context) {
    std::string error;
    edit::EditSession* session = SessionOr(context.app, error);
    if (!session)
        return Done(ErrorResult(error));
    const json::Value& domains = context.args.arrayOf("domains");
    json::Value base = json::Value::object();
    if (const json::Value* mesh = context.args.find("mesh"))
        base.set("mesh", *mesh);
    json::Value results = json::Value::object();
    bool ok = true;
    std::string text;
    for (usize i = 0; i < domains.size(); ++i) {
        const std::string& domain = domains.at(i).asString();
        if (domain == "mesh" || domain == "uv" || domain == "rig" || domain == "skin" || domain == "anim") {
            json::Value args = domain == "mesh" || domain == "uv" ? base : json::Value::object();
            if (domain == "uv")
                if (const json::Value* set = context.args.find("set"))
                    args.set("set", *set);
            const commands::CommandSpec* spec = commands::Registry().Get("validate_" + domain);
            commands::CommandResult ran = Invoke(*session, *spec, args);
            if (!ran.ok)
                return Done(ErrorResult(ran.error));
            ok = ok && ran.data.boolOf("ok", true);
            text += " " + ran.text;
            results.set(domain, std::move(ran.data));
        } else if (domain.rfind("export:", 0) == 0) {
            const std::string target = domain.substr(7);
            wem::ProfileId profile = wem::ProfileId::Count;
            if (target == "wc3")
                profile = session->DrawnProfile() == wem::ProfileId::Wc3Classic ? wem::ProfileId::Wc3Classic
                                                                                : wem::ProfileId::Wc3Reforged;
            else if (target == "wc3_classic")
                profile = wem::ProfileId::Wc3Classic;
            else if (target == "wc3_reforged")
                profile = wem::ProfileId::Wc3Reforged;
            if (profile == wem::ProfileId::Count)
                return Done(ErrorResult("'" + domain + "': export checks are export:wc3, export:wc3_classic or "
                                        "export:wc3_reforged."));
            // The user's open gesture is theirs to apply; a check waits for it.
            if (session->HasLive()) {
                text += " export: skipped while the user is mid-edit; ask again.";
                continue;
            }
            results.set(domain, ExportDryRun(context.app, *session, profile, ok, text));
        } else {
            return Done(ErrorResult("'" + domain + "' is not a domain: mesh, uv, rig, skin, anim, export:wc3, "
                                    "export:wc3_classic or export:wc3_reforged."));
        }
    }
    json::Value out = json::Value::object();
    out.set("ok", json::Value::boolean(ok));
    out.set("domains", std::move(results));
    return Done(TextResult(std::string(ok ? "No errors." : "Errors found.") + text, std::move(out)));
}

// ---- The manual ----------------------------------------------------------------------

ToolOutcome RunDocsSearch(ToolContext& context) {
    std::vector<std::string> words;
    {
        std::string word;
        for (const char c : context.args.stringOf("query") + " ") {
            if (std::isalnum(static_cast<unsigned char>(c))) {
                word += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            } else if (!word.empty()) {
                if (word.size() > 2)
                    words.push_back(word);
                word.clear();
            }
        }
    }
    struct Hit {
        i32 score = 0;
        std::string page;
        std::string text;
    };
    std::vector<Hit> hits;
    std::error_code ec;
    for (const fs::directory_entry& entry : fs::directory_iterator(AssetDir() / "mcp" / "manual", ec)) {
        std::ifstream file(entry.path(), std::ios::binary);
        std::stringstream all;
        all << file.rdbuf();
        std::string text = all.str();
        text.erase(std::remove(text.begin(), text.end(), '\r'), text.end());
        const std::string page = "whiteout://manual/" + io::PathToUtf8(entry.path().stem());
        // Sections are what a search returns: a page is too long, a line too short.
        usize start = 0;
        while (start < text.size()) {
            usize next = text.find("\n## ", start + 1);
            if (next == std::string::npos)
                next = text.size();
            const std::string section = text.substr(start, next - start);
            std::string lower = section;
            std::transform(lower.begin(), lower.end(), lower.begin(), [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
            i32 score = 0;
            for (const std::string& w : words)
                for (usize at = lower.find(w); at != std::string::npos; at = lower.find(w, at + 1))
                    ++score;
            if (score > 0)
                hits.push_back({score, page, section});
            start = next + 1;
        }
    }
    std::stable_sort(hits.begin(), hits.end(), [](const Hit& a, const Hit& b) { return a.score > b.score; });
    std::string text;
    json::Value list = json::Value::array();
    for (usize i = 0; i < hits.size() && i < 4; ++i) {
        text += "From " + hits[i].page + ":\n" + hits[i].text + "\n\n";
        list.push(Str(hits[i].page));
    }
    if (hits.empty())
        return Done(TextResult("Nothing in the manual matches; resources/list names its pages."));
    json::Value out = json::Value::object();
    out.set("pages", std::move(list));
    return Done(TextResult(std::move(text), std::move(out)));
}

} // namespace whiteout::flakes::mcp
