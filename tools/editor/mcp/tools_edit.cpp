// M1's tools (MCP_SERVER_PLAN.md M1.2-M1.7): the routers and direct tools over
// the command registry, command_find / command_run, history, edit_batch, the
// documents and the manual search. Every call that changes the document is one
// journal group, "MCP: <tool> <op>", so one Undo takes it back.

#include "mcp/tools.h"

#include "app/viewer_app.h"
#include "documents/document_loader.h"
#include "documents/document_manager.h"
#include "edit/checkpoint_restore.h"
#include "edit/commands/command_args.h"
#include "edit/commands/command_registry.h"
#include "edit/commands/reflect_json.h"
#include "edit/commands/scene_jobs.h"
#include "edit/commands/skin_jobs.h"
#include "edit/commands/soft_jobs.h"
#include "edit/edit_document.h"
#include "edit/workshop_donor.h"
#include "export/export_options.h"
#include "export/model_export_service.h"
#include "export/retopo_quantize.h"
#include "features/d4_wardrobe.h"
#include "features/game_features.h"
#include "edit/physics_simulate.h"
#include "io/load_task.h"
#include "edit/model_create.h"
#include "edit/edit_journal.h"
#include "edit/edit_session.h"
#include "io/wem/wem_import.h"
#include "localization.h"
#include "mcp/command_batch.h"
#include "mcp/routers.h"
#include "mcp/schema_check.h"
#if defined(WDX_HAVE_LUA)
#include "mcp/lua_runner.h"
#endif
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
                     const std::string& label, bool curated = false) {
    std::string error;
    edit::EditSession* session = SessionOr(app, error);
    if (!session)
        return ErrorResult(error);
    usize steps = 0;
    commands::CommandResult ran = RunGrouped(*session, spec, args, label, &steps, curated);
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

namespace {

/// The handles @p indices name now: a later step that renumbered them leaves
/// only the number, said so.
json::Value NamesOf(const edit::EditSession& session, edit::HandleKind kind, const std::vector<u32>& indices,
                    bool renumbered) {
    const std::vector<std::string>& handles = session.Handles().Of(kind);
    json::Value list = json::Value::array();
    for (const u32 i : indices)
        list.push(Str(!renumbered && i < handles.size() ? handles[i]
                                                        : "#" + std::to_string(i) +
                                                              (renumbered ? " (renumbered since)" : "")));
    return list;
}

/// history diff {since}: the steps from a checkpoint to now, each group run one
/// row, with what it touched (MCP_NEXT_PLAN.md 7.3).
ToolOutcome HistoryDiff(edit::EditSession& session, const Checkpoint& c) {
    const usize now = session.JournalCursor();
    // Whether a step after entry i renumbers nodes, clips or meshes.
    std::vector<u8> nodesMoved(now + 1, 0), clipsMoved(now + 1, 0);
    for (usize i = now; i-- > c.cursor;) {
        nodesMoved[i] = nodesMoved[i + 1];
        clipsMoved[i] = clipsMoved[i + 1];
        const edit::JournalEntry* entry = session.Journal().At(i);
        if (const edit::EditStep* step = entry ? std::get_if<edit::EditStep>(entry) : nullptr) {
            nodesMoved[i] |= edit::RenumbersNodes(*step) ? 1 : 0;
            clipsMoved[i] |= edit::RenumbersClips(*step) ? 1 : 0;
        }
    }
    json::Value rows = json::Value::array();
    usize agent = 0, user = 0;
    for (usize i = c.cursor; i < now;) {
        const u32 group = session.JournalGroupAt(i);
        usize end = i + 1;
        while (group != 0 && end < now && session.JournalGroupAt(end) == group)
            ++end;
        edit::StepTouch all;
        std::vector<std::string> kinds;
        u32 selections = 0;
        for (usize k = i; k < end; ++k) {
            const edit::JournalEntry* entry = session.Journal().At(k);
            const edit::EditStep* step = entry ? std::get_if<edit::EditStep>(entry) : nullptr;
            if (!step) {
                ++selections;
                continue;
            }
            const edit::StepTouch t = edit::Summarize(*step, session.Document(), session.ModelIndex());
            if (std::find(kinds.begin(), kinds.end(), t.kind) == kinds.end())
                kinds.emplace_back(t.kind);
            const auto merge = [](std::vector<u32>& into, const std::vector<u32>& from) {
                for (const u32 v : from)
                    if (std::find(into.begin(), into.end(), v) == into.end())
                        into.push_back(v);
            };
            merge(all.clips, t.clips);
            merge(all.nodes, t.nodes);
            merge(all.meshes, t.meshes);
            all.keysBefore += t.keysBefore;
            all.keysAfter += t.keysAfter;
            all.whole |= t.whole;
        }
        const std::string& label = session.JournalLabelAt(i);
        const bool byAgent = group != 0 && IsMcpLabel(label);
        (byAgent ? agent : user) += 1;
        json::Value row = json::Value::object();
        row.set("by", Str(byAgent ? "agent" : "user"));
        if (!label.empty())
            row.set("label", Str(label));
        json::Value kindList = json::Value::array();
        for (const std::string& k : kinds)
            kindList.push(Str(k));
        if (selections)
            kindList.push(Str(selections == 1 ? "a selection" : std::to_string(selections) + " selections"));
        row.set("kinds", std::move(kindList));
        if (!all.clips.empty())
            row.set("clips", NamesOf(session, edit::HandleKind::Clip, all.clips, clipsMoved[end] != 0));
        if (!all.nodes.empty())
            row.set("nodes", NamesOf(session, edit::HandleKind::Node, all.nodes, nodesMoved[end] != 0));
        if (!all.meshes.empty())
            row.set("meshes", NamesOf(session, edit::HandleKind::Mesh, all.meshes, false));
        if (all.keysBefore || all.keysAfter) {
            row.set("keys_before", json::Value::number(all.keysBefore));
            row.set("keys_after", json::Value::number(all.keysAfter));
        }
        if (all.whole)
            row.set("whole_document", json::Value::boolean(true));
        rows.push(std::move(row));
        i = end;
    }
    json::Value out = json::Value::object();
    out.set("since", Str(c.id));
    out.set("steps", std::move(rows));
    std::string text = "Since " + c.id + ": " + std::to_string(agent) + " step(s) of yours, " + std::to_string(user) +
                       " of the user's, oldest first.";
    return Done(TextResult(std::move(text), std::move(out)));
}

std::vector<std::string> HandleArgs(const json::Value& args, std::string_view key) {
    std::vector<std::string> out;
    const json::Value* given = args.find(key);
    if (!given)
        return out;
    if (given->isString())
        out.push_back(given->asString());
    for (usize i = 0; given->isArray() && i < given->size(); ++i)
        out.push_back(given->at(i).asString());
    return out;
}

} // namespace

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
        auto data = std::make_shared<const edit::CheckpointData>(
            edit::TakeCheckpoint(*session, args.stringOf("snapshot") == "document"));
        const Checkpoint& c = context.host.AddCheckpoint(session->Serial(), session->JournalCursor(), std::move(data));
        out.set("checkpoint", Str(c.id));
        return Done(TextResult("Checkpoint " + c.id + " at journal position " + std::to_string(c.cursor) +
                                   ", its clips and nodes kept: history diff {since} and restore {clips, nodes} read "
                                   "them.",
                               std::move(out)));
    }
    if (action == "diff" || action == "restore") {
        const std::string id = args.stringOf(action == "diff" ? "since" : "checkpoint");
        const Checkpoint* c = context.host.FindCheckpoint(id);
        if (!c)
            return Done(ErrorResult("No checkpoint is called '" + id + "'."));
        if (c->session != session->Serial())
            return Done(ErrorResult("That checkpoint belongs to another document."));
        if (c->cursor > session->JournalSize())
            return Done(ErrorResult("The journal no longer reaches that checkpoint."));
        const usize now = session->JournalCursor();
        if (c->cursor > now)
            return Done(ErrorResult("That checkpoint is ahead of the journal; history redo reaches it."));
        // The steps before the oldest one kept were dropped to save memory.
        // What the checkpoint itself keeps (clips, nodes) is still there.
        const std::string gone =
            c->cursor < session->JournalOldest()
                ? "The undo list no longer reaches " + c->id + ": its oldest steps were dropped to save memory. "
                : std::string();
        if (action == "diff")
            return gone.empty() ? HistoryDiff(*session, *c) : Done(ErrorResult(gone + "Take a new checkpoint."));
        // Scoped: what the agent names, put back as new edits; nothing the
        // user did since is undone (7.5).
        const std::vector<std::string> clips = HandleArgs(args, "clips");
        const std::vector<std::string> nodes = HandleArgs(args, "nodes");
        if (!clips.empty() || !nodes.empty()) {
            if (!c->data)
                return Done(ErrorResult(c->id + " keeps no snapshot: only the last 8 checkpoints do. Take a new one."));
            const std::string label = "MCP: history restore " + c->id;
            session->Settle();
            session->BeginGroup(label);
            const edit::RestoreReport report = edit::RestoreCheckpoint(*session, *c->data, clips, nodes);
            if (!report.error.empty()) {
                session->AbortGroup();
                return Done(ErrorResult("Nothing was restored: " + report.error + "."));
            }
            session->EndGroup();
            out.set("clips", json::Value::number(report.clips));
            out.set("nodes", json::Value::number(report.nodes));
            json::Value notes = json::Value::array();
            for (const std::string& note : report.notes)
                notes.push(Str(note));
            out.set("notes", std::move(notes));
            std::string text = "Put back " + std::to_string(report.clips) + " clip(s) and " +
                               std::to_string(report.nodes) + " node(s) as they were at " + c->id +
                               ", as one step; every other edit since stays.";
            if (report.clips || report.nodes) {
                text += " Undo: \"" + label + "\".";
                out.set("undo_label", Str(label));
            }
            for (const std::string& note : report.notes)
                text += " " + note + ".";
            return Done(TextResult(std::move(text), std::move(out)));
        }
        if (!gone.empty())
            return Done(ErrorResult(gone + "restore {checkpoint, clips, nodes} still puts back what you name."));
        bool userEdits = false;
        bool userSelections = false;
        for (usize i = c->cursor; i < now; ++i)
            if (!IsMcpLabel(session->JournalLabelAt(i)))
                (session->JournalSelectionAt(i) ? userSelections : userEdits) = true;
        if (userEdits)
            return Done(ErrorResult("The user has edited since " + c->id + "; restoring would undo their work. "
                                    "history diff {since} shows the steps; restore {checkpoint, clips, nodes} puts "
                                    "back only what you name, leaving theirs."));
        if (userSelections)
            return Done(ErrorResult("Only the user's selections since " + c->id + " stand in the way; undoing would "
                                    "take them back too. restore {checkpoint, clips, nodes} puts back what you name "
                                    "without undoing anything."));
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
    while (i > session->JournalOldest() && list.size() < count) {
        const u32 group = session->JournalGroupAt(i - 1);
        json::Value row = json::Value::object();
        if (group != 0) {
            row.set("label", Str(session->JournalLabelAt(i - 1)));
            row.set("by", Str(IsMcpLabel(session->JournalLabelAt(i - 1)) ? "agent" : "user"));
            while (i > session->JournalOldest() && session->JournalGroupAt(i - 1) == group)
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
    spec.profile = profileName == "wc3_reforged"     ? wem::ProfileId::Wc3Reforged
                   : profileName == "wc3_definitive" ? wem::ProfileId::Wc3Definitive
                   : profileName == "generic"        ? wem::ProfileId::Generic
                   : profileName == "sc2"            ? wem::ProfileId::Sc2
                   : profileName == "heroes"         ? wem::ProfileId::Heroes
                                                     : wem::ProfileId::Wc3Classic;
    const std::span<const wem::ProfileId> offered = edit::NewModelProfiles();
    if (std::find(offered.begin(), offered.end(), spec.profile) == offered.end())
        return Done(ErrorResult("This build cannot make a " + profileName + " document: " +
                                io::WemProfileUnsupportedReason(spec.profile) + "."));
    spec.name = context.args.stringOf("name");
    auto held = std::make_shared<io::WemDocument>();
    held->document = edit::NewModelDocument(spec);
    held->name = held->document.name;
    const std::string title = held->name;
    if (!app.Loader().OpenNewWemDocument(std::move(held), edit::DrawnProfile(spec.profile), title))
        return Done(ErrorResult("The new document could not be opened."));
    if (!app.Edit().Session() && !app.Edit().EnterOpened())
        return Done(ErrorResult("The new document opened but did not enter Edit Mode: " + i18n::Unshape(app.Edit().Status())));
    json::Value out = json::Value::object();
    out.set("title", Str(title));
    out.set("profile", Str(wem::ToString(spec.profile)));
    const std::string id = DocumentId(*app.Documents().Active());
    out.set("document", Str(id));
    out.set("revision", json::Value::number(static_cast<f64>(app.Edit().Session()->Revision())));
    return Done(TextResult("Opened a new " + std::string(wem::ToString(spec.profile)) + " document '" + title +
                               "' in Edit Mode as " + id + " (revision " +
                               std::to_string(app.Edit().Session()->Revision()) +
                               "). It is empty: mesh_create adds geometry, node_edit adds bones. Pass document "
                               "(and revision) on each call so none lands in another tab.",
                           std::move(out)));
}

namespace {

/// What doc_open answers with: the active document's id, and its revision in Edit Mode.
void PinOut(ViewerApp& app, json::Value& out, std::string& text) {
    const std::string id = DocumentId(*app.Documents().Active());
    out.set("document", Str(id));
    text += " Its id is " + id;
    if (const edit::EditSession* session = app.Edit().Session()) {
        out.set("revision", json::Value::number(static_cast<f64>(session->Revision())));
        text += ", at revision " + std::to_string(session->Revision());
    }
    text += ": pass document (and revision) on each call so none lands in another tab.";
}

} // namespace

ToolOutcome RunDocOpen(ToolContext& context) {
    ViewerApp& app = context.app;
    const std::string& path = context.args.stringOf("path");
    if (const std::string& id = context.args.stringOf("document"); !id.empty()) {
        if (!path.empty() || context.args.find("outfit") || context.args.find("optimize"))
            return Done(ErrorResult("document brings an open tab to the front; give it alone, or path alone."));
        i32 tab = -1;
        const Document* doc = FindDocument(app, id, &tab);
        if (!doc)
            return Done(ErrorResult("No open document is " + id + ". editor_status lists them."));
        app.ActivateDocument(tab);
        json::Value out = json::Value::object();
        out.set("title", Str(doc->title));
        std::string text = "'" + doc->title + "' is the active document again.";
        PinOut(app, out, text);
        return Done(TextResult(std::move(text), std::move(out)));
    }
    if (path.empty())
        return Done(ErrorResult("doc_open needs path (a file to open) or document (an open tab to bring back)."));
    std::shared_ptr<const io::D4PlayerDesc> d4Outfit;
    std::vector<std::string> outfitIssues;
    if (const std::string& outfit = context.args.stringOf("outfit"); !outfit.empty()) {
        // Diablo IV's opens in it; another game's is put on below.
        if (D4Wardrobe* wardrobe = app.Features().D4Outfit())
            d4Outfit = wardrobe->ParseOutfit(path, outfit, outfitIssues);
        if (!d4Outfit)
            outfitIssues.clear();
    }
    const bool dressed = d4Outfit != nullptr;
    const i32 before = app.Documents().Count();
    if (!app.Loader().LoadModel(io::FsPathFromUtf8(path), std::move(d4Outfit)))
        return Done(ErrorResult("Could not open '" + path + "': no such file, or no opened storage holds it."));
    if (app.Documents().Count() == before)
        return Done(ErrorResult("'" + path + "' did not open a new tab."));
    if (const std::string& outfit = context.args.stringOf("outfit"); !outfit.empty() && !dressed) {
        if (Wardrobe* wardrobe = app.Features().Dressing()) {
            wardrobe->SetWords(outfit, outfitIssues);
            wardrobe->Settle();
        } else {
            outfitIssues.push_back("outfit dresses a Diablo or World of Warcraft player, or a Diablo IV mount or NPC, and this is none");
        }
    }
    json::Value out = json::Value::object();
    out.set("title", Str(app.Documents().Active()->title));
    std::string issues;
    if (!outfitIssues.empty()) {
        json::Value list = json::Value::array();
        for (const std::string& issue : outfitIssues) {
            list.push(Str(issue));
            issues += " " + issue + ".";
        }
        out.set("outfit_issues", std::move(list));
        issues = " The outfit wore what it could:" + issues;
    }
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
            out.set("why", Str(i18n::Unshape(app.Edit().Status())));
            std::string text = "Opened '" + path + "' for viewing; it cannot be edited: " +
                               i18n::Unshape(app.Edit().Status()) + " render still works." + issues;
            PinOut(app, out, text);
            return Done(TextResult(std::move(text), std::move(out)));
        }
    }
    out.set("edit_mode", json::Value::boolean(true));
    const edit::EditSession* session = app.Edit().Session();
    out.set("profile", Str(wem::ToString(session->Profile())));
    std::string text = "Opened '" + path + "' in Edit Mode as " + wem::ToString(session->Profile()) +
                       ". scene_query lists what it holds." + issues;
    PinOut(app, out, text);
    return Done(TextResult(std::move(text), std::move(out)));
}

fs::path DocumentFolder(ViewerApp& app, const edit::EditSession& session) {
    if (!app.Documents().ActiveState().modelPath.empty())
        return app.Documents().ActiveState().modelPath.parent_path();
    if (!session.SavePath().empty())
        return session.SavePath().parent_path();
    return {};
}

bool InsideAllowedFolders(ToolContext& context, const edit::EditSession* session, const fs::path& full,
                          std::string& error) {
    // Allowed folders: the document's own and the ones the user listed.
    std::vector<fs::path> roots;
    if (!context.app.Documents().ActiveState().modelPath.empty())
        roots.push_back(context.app.Documents().ActiveState().modelPath.parent_path());
    if (session && !session->SavePath().empty())
        roots.push_back(session->SavePath().parent_path());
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

namespace {

/// doc_save's `options` patched over a format's own (MCP_NEXT_PLAN.md 5.9), as
/// its export dialog would set them; a physics bake bakes the run the
/// workspace recorded, as the dialog's does.
template <class T>
bool Patched(ViewerApp& app, const json::Value& args, T& options, std::string& error) {
    if (const json::Value* given = args.find("options"); given && given->isObject())
        if (!commands::JsonPatch(options, *given, error)) {
            error = "options." + error;
            return false;
        }
    if constexpr (requires { options.bakeRuns; })
        if (options.bakePhysics)
            options.bakeRuns = {app.Edit().SharedSimulateRecording()};
    return true;
}

} // namespace

ToolOutcome RunDocSave(ToolContext& context) {
    ViewerApp& app = context.app;
    std::string error;
    const fs::path target = io::FsPathFromUtf8(context.args.stringOf("path"));
    std::error_code ec;
    const fs::path full = fs::weakly_canonical(fs::absolute(target, ec), ec);
    std::string ext = io::PathToUtf8(full.extension());
    std::transform(ext.begin(), ext.end(), ext.begin(), [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
    // A print is of the model on screen, in Preview too.
    const bool print = ext == ".3mf" || ext == ".stl";
    edit::EditSession* session = print ? app.Edit().Session() : SessionOr(app, error);
    if (!session && !print)
        return Done(ErrorResult(error));
    if (!InsideAllowedFolders(context, session, full, error))
        return Done(ErrorResult(error));
    const bool textures = context.args.boolOf("textures", true);
    if (ext != ".wem" && ext != ".mdx" && ext != ".mdl" && ext != ".m3" && ext != ".gltf" && ext != ".glb" &&
        ext != ".fbx" && ext != ".obj" && !print)
        return Done(ErrorResult("'" + ext + "' is not a format doc_save writes: .wem, .mdx, .mdl, .m3, .gltf, .glb, "
                                ".fbx, .obj, .3mf or .stl."));
    // Each format's options as its dialog starts them, the call's over them;
    // a bad one refuses the save before anything is written.
    MdxExportOptions mdx;
    // The file the session is drawn as, which is always a Warcraft III one.
    if (session)
        mdx.profile = session->DrawnProfile();
    mdx.textures = textures;
    M3ExportOptions m3;
    m3.textures = textures;
    GltfExportOptions gltf;
    gltf.binary = ext == ".glb";
    gltf.textures = textures;
    FbxExportOptions fbx;
    fbx.textures = textures;
    ObjExportOptions obj;
    obj.textures = textures;
    // The pose on screen, the named file alone, as the dialog starts them.
    PrintExportOptions printing;
    printing.pose = app.Exports().CurrentPose();
    printing.files.threeMf = ext == ".3mf";
    printing.files.stl = ext == ".stl";
    if (!textures)
        printing.colour = PrintDelivery::None;
    bool patched = true;
    if (ext == ".mdx" || ext == ".mdl")
        patched = Patched(app, context.args, mdx, error);
    else if (ext == ".m3")
        patched = Patched(app, context.args, m3, error);
    else if (ext == ".gltf" || ext == ".glb")
        patched = Patched(app, context.args, gltf, error);
    else if (ext == ".fbx")
        patched = Patched(app, context.args, fbx, error);
    else if (ext == ".obj")
        patched = Patched(app, context.args, obj, error);
    else if (print) {
        // A preset fills the wall and the files, as the dialog's does; the
        // call's own fields stay over it.
        patched = Patched(app, context.args, printing, error);
        const json::Value* given = context.args.find("options");
        if (patched && given && given->find("preset")) {
            ApplyPrintPreset(printing, printing.preset);
            patched = Patched(app, context.args, printing, error);
        }
    } else if (context.args.find("options"))
        return Done(ErrorResult("A .wem has no export options: it holds the whole document."));
    if (!patched)
        return Done(ErrorResult(error));
    app.Edit().PrepareExport();
    ExportOutcome outcome;
    if (ext == ".wem") {
        outcome = app.Exports().ExportWem(full);
        if (outcome.ok)
            app.Edit().MarkSaved(full);
    } else if (ext == ".mdx" || ext == ".mdl") {
        outcome = app.Exports().ExportMdx(full, mdx);
    } else if (ext == ".m3") {
        outcome = app.Exports().ExportM3(full, m3);
    } else if (ext == ".gltf" || ext == ".glb") {
        outcome = app.Exports().ExportGltf(full, gltf);
    } else if (ext == ".fbx") {
        outcome = app.Exports().ExportFbx(full, fbx);
    } else if (print) {
        outcome = app.Exports().ExportPrint(full, printing);
    } else {
        outcome = app.Exports().ExportObj(full, obj);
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
    if (!mode.empty() && mode != "heat" && mode != "geodesic") {
        const commands::CommandSpec* spec = commands::Registry().Get("skin_auto");
        if (!spec)
            return Done(ErrorResult("That command is missing from this build."));
        return Done(RunAsTool(context.app, *spec, context.args, "MCP: skin_auto", /*curated=*/true));
    }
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

namespace {

/// physics_sim bake: an MCP-owned `BakeWorker` on its own thread, watched by
/// a task that turns its progress into the job's, and applied as one group
/// on the main thread when it is done -- unless the document moved on.
ToolOutcome RunPhysicsBake(ToolContext& context) {
    ViewerApp& app = context.app;
    std::string error;
    edit::EditSession* session = SessionOr(app, error);
    if (!session)
        return Done(ErrorResult(error));
    if (app.Edit().Baking())
        return Done(ErrorResult("The editor is baking already; job_status or the Physics workspace shows it. Call "
                                "again when it is done."));
    session->Settle();
    std::vector<u32> clips;
    {
        commands::Args args(context.args, *session);
        clips = args.Has("clips") ? args.Handles(edit::HandleKind::Clip, "clips")
                                  : edit::SetUpClips(session->Document(), session->ModelIndex());
        if (!args.Ok())
            return Done(ErrorResult(args.Error()));
    }
    if (clips.empty())
        return Done(ErrorResult("No clip is set up for the bake: physics_sim settings sets one up, or name clips."));
    auto worker = std::make_shared<edit::BakeWorker>();
    const u64 serial = session->Serial();
    worker->Start(session->Document(), session->ModelIndex(), clips, serial, nullptr);
    const std::string label = "MCP: physics_sim bake";
    ToolOutcome outcome;
    outcome.job = context.host.StartJob(label.substr(5), context.owner);
    std::shared_ptr<JobState> state = outcome.job;
    state->total = 1000;
    app.Tasks().Run(
        "Agent: physics bake",
        [worker, state](io::ProgressMonitor& monitor) {
            monitor.Begin("Agent bake", 0);
            while (!worker->Done()) {
                // Cancel stops the worker and forgets its run: nothing is left to poll.
                if (monitor.Cancelled() || state->slot->cancelled.load()) {
                    worker->Cancel();
                    break;
                }
                state->done = static_cast<u32>(worker->Progress() * 1000.0f);
                monitor.SetProgress(worker->Progress(), 1.0);
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
            }
            return io::TaskResult::Ok();
        },
        [app = &app, worker, state, label, serial](const io::TaskOutcome&) {
            McpHost* host = app->Mcp();
            if (!host)
                return;
            edit::EditSession* s = app->Edit().Session();
            ToolResult result;
            if (!s || s->Serial() != serial) {
                worker->Cancel();
                result = ErrorResult("The document closed while the clips baked; nothing was written.");
            } else {
                edit::BakeWorker::Outcome done = worker->Poll(s->Document());
                if (!done.done) {
                    result = ErrorResult("Stopped before the bake finished; nothing was written.");
                } else if (done.refused) {
                    result = ErrorResult(std::string("The bake was refused: ") + i18n::English(done.refused));
                } else if (!done.error.empty()) {
                    result = ErrorResult("The bake failed: " + done.error);
                } else {
                    u32 nodes = 0, keys = 0;
                    f32 worst = 0.0f;
                    for (const wem::BakeReport& report : done.reports) {
                        nodes += report.nodes;
                        keys += report.keys;
                        worst = (std::max)(worst, report.maxError);
                    }
                    if (!done.edit.empty()) {
                        s->BeginGroup(label);
                        s->Commit(std::move(done.edit));
                        s->EndGroup();
                    }
                    json::Value data = json::Value::object();
                    data.set("clips", json::Value::number(static_cast<f64>(done.reports.size())));
                    data.set("nodes", json::Value::number(nodes));
                    data.set("keys", json::Value::number(keys));
                    data.set("max_error", json::Value::number(worst));
                    data.set("undo_label", Str(label));
                    result = TextResult("Baked " + std::to_string(done.reports.size()) + " clip(s): " +
                                            std::to_string(nodes) + " node(s), " + std::to_string(keys) +
                                            " key(s), the fit within " + std::to_string(worst) + ". Undo: \"" + label +
                                            "\".",
                                        std::move(data));
                }
            }
            host->FinishJob(state, std::move(result));
        },
        /*cancellable=*/true, /*modal=*/false);
    return outcome;
}

} // namespace

ToolOutcome RunPhysicsSim(ToolContext& context) {
    const std::string& op = context.args.stringOf("op");
    if (op == "bake")
        return RunPhysicsBake(context);
    if (op == "test" && context.args.boolOf("render", false)) {
        json::Value commandArgs;
        std::string label;
        std::string error;
        if (!CommandOf(context.slot.tool->name, context.args, commandArgs, label, error))
            return Done(ErrorResult(error.empty() ? "That command is missing from this build." : error));
        return RunPhysicsTestStrip(context, commandArgs);
    }
    return RunCommandTool(context);
}

namespace {

/// soft_body bake: `soft_bake` on an MCP-owned `BakeWorker`, as physics_sim's
/// bake is, with the command's own prepare and finish round it.
ToolOutcome RunSoftBake(ToolContext& context, const json::Value& commandArgs, const std::string& label) {
    ViewerApp& app = context.app;
    std::string error;
    edit::EditSession* session = SessionOr(app, error);
    if (!session)
        return Done(ErrorResult(error));
    if (app.Edit().Baking())
        return Done(ErrorResult("The editor is baking already; job_status or the Soft Body tool shows it. Call "
                                "again when it is done."));
    const commands::CommandSpec* spec = commands::Registry().Get("soft_bake");
    if (!spec)
        return Done(ErrorResult("That command is missing from this build."));
    if (std::optional<SchemaError> bad = ValidateAgainst(spec->schema, commandArgs))
        return Done(ErrorResult(spec->name + ": " + bad->path + " " + bad->message + "."));
    commands::CommandContext prepareContext{*session};
    std::optional<commands::SoftBakeJob> prepared = commands::PrepareSoftBake(prepareContext, commandArgs, error);
    if (!prepared)
        return Done(ErrorResult(error));
    session->Settle();
    auto job = std::make_shared<commands::SoftBakeJob>(std::move(*prepared));
    auto worker = std::make_shared<edit::BakeWorker>();
    const u64 serial = session->Serial();
    worker->Start(session->Document(), session->ModelIndex(), job->clips, serial, nullptr);
    ToolOutcome outcome;
    outcome.job = context.host.StartJob(label.substr(5), context.owner);
    std::shared_ptr<JobState> state = outcome.job;
    state->total = 1000;
    app.Tasks().Run(
        "Agent: soft body bake",
        [worker, state](io::ProgressMonitor& monitor) {
            monitor.Begin("Agent bake", 0);
            while (!worker->Done()) {
                if (monitor.Cancelled() || state->slot->cancelled.load()) {
                    worker->Cancel();
                    break;
                }
                state->done = static_cast<u32>(worker->Progress() * 1000.0f);
                monitor.SetProgress(worker->Progress(), 1.0);
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
            }
            return io::TaskResult::Ok();
        },
        [app = &app, worker, job, state, label, serial](const io::TaskOutcome&) {
            McpHost* host = app->Mcp();
            if (!host)
                return;
            edit::EditSession* s = app->Edit().Session();
            ToolResult result;
            if (!s || s->Serial() != serial) {
                worker->Cancel();
                result = ErrorResult("The document closed while the clips baked; nothing was written.");
            } else {
                s->BeginGroup(label);
                commands::CommandResult ran = commands::FinishSoftBake(*s, *job, *worker);
                const usize steps = ran.ok ? s->GroupSize() : 0;
                if (ran.ok)
                    s->EndGroup();
                else
                    s->AbortGroup();
                if (!ran.ok) {
                    result = ErrorResult(ran.error);
                } else {
                    if (steps)
                        ran.data.set("undo_label", Str(label));
                    result = TextResult(ran.text + (steps ? " Undo: \"" + label + "\"." : ""), std::move(ran.data));
                }
            }
            host->FinishJob(state, std::move(result));
        },
        /*cancellable=*/true, /*modal=*/false);
    return outcome;
}

} // namespace

ToolOutcome RunSoftBody(ToolContext& context) {
    if (context.args.stringOf("op") == "bake") {
        json::Value commandArgs;
        std::string label;
        std::string error;
        if (!CommandOf(context.slot.tool->name, context.args, commandArgs, label, error))
            return Done(ErrorResult(error.empty() ? "That command is missing from this build." : error));
        return RunSoftBake(context, commandArgs, label);
    }
    return RunCommandTool(context);
}

namespace {

/// scene_edit merge: the donor read inside the allowed folders, through the
/// document's provider, its loose textures named again from the edited
/// model's folder, as the Scene Merger reads one.
ToolOutcome RunSceneMerge(ToolContext& context, const json::Value& args, const std::string& label) {
    std::string error;
    edit::EditSession* session = SessionOr(context.app, error);
    if (!session)
        return Done(ErrorResult(error));
    std::error_code ec;
    const fs::path full = fs::weakly_canonical(fs::absolute(io::FsPathFromUtf8(args.stringOf("path")), ec), ec);
    if (!InsideAllowedFolders(context, session, full, error))
        return Done(ErrorResult(error));
    const Document* doc = context.app.Documents().Active();
    edit::DonorModel donor = edit::LoadDonorModel(full, doc ? doc->provider.get() : nullptr, /*needNodes=*/false,
                                                  session->Document().models[session->ModelIndex()].nodes.rig);
    if (donor.ok() && doc) {
        auto rebased = std::make_shared<wem::Document>(*donor.document);
        edit::RebaseDonorTextures(*rebased, full, doc->state.modelPath);
        donor.document = std::move(rebased);
    }
    session->BeginGroup(label);
    commands::CommandResult ran = commands::MergeDonor(*session, donor, args);
    if (ran.ok)
        session->EndGroup();
    else
        session->AbortGroup();
    if (!ran.ok)
        return Done(ErrorResult(ran.error));
    if (!args.boolOf("dry_run", false)) {
        ran.text += " Undo: \"" + label + "\".";
        ran.data.set("undo_label", Str(label));
    }
    return Done(TextResult(std::move(ran.text), std::move(ran.data)));
}

/// scene_edit retopo: the meshes copied here, solved on a task with the app's
/// quantizer, and written back as one group if the model did not move.
ToolOutcome RunRetopo(ToolContext& context, const json::Value& args, const std::string& label) {
    std::string error;
    edit::EditSession* session = SessionOr(context.app, error);
    if (!session)
        return Done(ErrorResult(error));
    commands::CommandContext prepareContext{*session};
    std::optional<commands::RetopoPrepared> prepared =
        commands::PrepareRetopoCommand(prepareContext, args, MakeRetopoQuantizer(), error);
    if (!prepared)
        return Done(ErrorResult(error));
    auto job = std::make_shared<commands::RetopoPrepared>(std::move(*prepared));
    ToolOutcome outcome;
    outcome.job = context.host.StartJob(label.substr(5), context.owner);
    std::shared_ptr<JobState> state = outcome.job;
    ViewerApp* app = &context.app;
    app->Tasks().Run(
        "Agent: " + label.substr(5),
        [job, state](io::ProgressMonitor& monitor) {
            monitor.Begin("Agent retopology", 0);
            edit::retopo::RetopoControl control;
            control.cancelled = [&monitor, state] { return monitor.Cancelled() || state->slot->cancelled.load(); };
            control.progress = [&monitor, state](u32 done, u32 total) {
                monitor.SetProgress(static_cast<f64>(done), static_cast<f64>(total));
                state->total = total;
                state->done = done;
            };
            edit::SolveRetopo(job->job, control);
            return io::TaskResult::Ok();
        },
        [app, job, state, label](const io::TaskOutcome& done) {
            McpHost* host = app->Mcp();
            if (!host)
                return;
            ToolResult result;
            edit::EditSession* s = app->Edit().Session();
            if (done.cancelled || state->slot->cancelled) {
                result = ErrorResult("Stopped before the meshes came out; nothing was written.");
            } else if (!done.ok) {
                result = ErrorResult("The retopology failed; nothing was written.");
            } else if (!s) {
                result = ErrorResult("The document left Edit Mode while it solved; nothing was written.");
            } else {
                s->BeginGroup(label);
                commands::CommandResult ran = commands::FinishRetopoCommand(*s, *job);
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

/// scene_edit fracture: the call read here, broken and baked on a task, and
/// written back as one group if the model did not move.
ToolOutcome RunFracture(ToolContext& context, const json::Value& args, const std::string& label) {
    std::string error;
    edit::EditSession* session = SessionOr(context.app, error);
    if (!session)
        return Done(ErrorResult(error));
    commands::CommandContext prepareContext{*session};
    std::optional<commands::FracturePrepared> prepared = commands::PrepareFractureCommand(prepareContext, args, error);
    if (!prepared)
        return Done(ErrorResult(error));
    auto job = std::make_shared<commands::FracturePrepared>(std::move(*prepared));
    ToolOutcome outcome;
    outcome.job = context.host.StartJob(label.substr(5), context.owner);
    std::shared_ptr<JobState> state = outcome.job;
    ViewerApp* app = &context.app;
    app->Tasks().Run(
        "Agent: " + label.substr(5),
        [job, state](io::ProgressMonitor& monitor) {
            monitor.Begin("Agent fracture", 0);
            commands::SolveFracture(*job, [&monitor, state] {
                return monitor.Cancelled() || state->slot->cancelled.load();
            });
            return io::TaskResult::Ok();
        },
        [app, job, state, label](const io::TaskOutcome& done) {
            McpHost* host = app->Mcp();
            if (!host)
                return;
            ToolResult result;
            edit::EditSession* s = app->Edit().Session();
            if (done.cancelled || state->slot->cancelled) {
                result = ErrorResult("Stopped before the pieces came out; nothing was written.");
            } else if (!done.ok) {
                result = ErrorResult("The fracture failed; nothing was written.");
            } else if (!s) {
                result = ErrorResult("The document left Edit Mode while it broke; nothing was written.");
            } else {
                s->BeginGroup(label);
                commands::CommandResult ran = commands::FinishFractureCommand(*s, *job);
                if (ran.ok && !job->dry)
                    s->EndGroup();
                else
                    s->AbortGroup();
                if (ran.ok && !job->dry) {
                    ran.data.set("undo_label", Str(label));
                    result = TextResult(ran.text + " Undo: \"" + label + "\".", std::move(ran.data));
                } else if (ran.ok) {
                    result = TextResult(ran.text, std::move(ran.data));
                } else {
                    result = ErrorResult(ran.error);
                }
            }
            host->FinishJob(state, std::move(result));
        },
        /*cancellable=*/true, /*modal=*/false);
    return outcome;
}

} // namespace

ToolOutcome RunSceneEdit(ToolContext& context) {
    const std::string& op = context.args.stringOf("op");
    if (op != "merge" && op != "retopo" && op != "fracture")
        return RunCommandTool(context);
    json::Value commandArgs;
    std::string label;
    std::string error;
    if (!CommandOf(context.slot.tool->name, context.args, commandArgs, label, error))
        return Done(ErrorResult(error.empty() ? "That command is missing from this build." : error));
    if (op == "fracture")
        return RunFracture(context, commandArgs, label);
    return op == "merge" ? RunSceneMerge(context, commandArgs, label) : RunRetopo(context, commandArgs, label);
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
        if (domain == "mesh" || domain == "uv" || domain == "normals" || domain == "rig" || domain == "skin" ||
            domain == "anim" || domain.rfind("physics", 0) == 0) {
            json::Value args = domain == "mesh" || domain == "uv" || domain == "normals" ? base : json::Value::object();
            // physics:<target>, the drawn profile's when bare.
            if (domain.size() > 8 && domain[7] == ':')
                args.set("target", Str(domain.substr(8)));
            if (domain == "uv")
                if (const json::Value* set = context.args.find("set"))
                    args.set("set", *set);
            const commands::CommandSpec* spec =
                commands::Registry().Get("validate_" + domain.substr(0, domain.find(':')));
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
                profile = session->DrawnProfile();
            else if (const wem::ProfileId named = wem::ProfileFromName(target); wem::IsWc3(named))
                profile = named;
            if (profile == wem::ProfileId::Count)
                return Done(ErrorResult("'" + domain + "': export checks are export:wc3, export:wc3_classic, "
                                        "export:wc3_reforged or export:wc3_definitive."));
            // The user's open gesture is theirs to apply; a check waits for it.
            if (session->HasLive()) {
                text += " export: skipped while the user is mid-edit; ask again.";
                continue;
            }
            results.set(domain, ExportDryRun(context.app, *session, profile, ok, text));
        } else {
            return Done(ErrorResult("'" + domain + "' is not a domain: mesh, uv, normals, rig, skin, anim, physics (or "
                                    "physics:<target>), export:wc3, export:wc3_classic, export:wc3_reforged or "
                                    "export:wc3_definitive."));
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
    std::vector<std::pair<std::string, std::string>> pages;
    std::error_code ec;
    for (const fs::directory_entry& entry : fs::directory_iterator(AssetDir() / "mcp" / "manual", ec)) {
        std::ifstream file(entry.path(), std::ios::binary);
        std::stringstream all;
        all << file.rdbuf();
        std::string text = all.str();
        text.erase(std::remove(text.begin(), text.end(), '\r'), text.end());
        pages.emplace_back("whiteout://manual/" + io::PathToUtf8(entry.path().stem()), std::move(text));
    }
#if defined(WDX_HAVE_LUA)
    pages.emplace_back("whiteout://manual/lua-api", LuaApiText());
#endif
    for (const auto& [page, text] : pages) {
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
