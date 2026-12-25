#pragma once

// The functions behind the curated tools' names (mcp_host binds them). Each
// runs on the main thread inside the drain, with the call's validated
// arguments; tool_defs_*.cpp hold what the model reads about them.

#include "mcp/mcp_host.h"

#include <filesystem>
#include <string>
#include <string_view>

namespace whiteout::flakes {
struct Document;
}

namespace whiteout::flakes::edit {
class EditSession;
}

namespace whiteout::flakes::mcp {

// tools_read.cpp (M0)
/// How an agent names an open document: `doc<scene>`, never reused while the
/// editor runs (MCP pins a call to one with it).
std::string DocumentId(const Document& doc);
/// The open document @p id names, and its tab; null when none does.
Document* FindDocument(ViewerApp& app, std::string_view id, i32* tab = nullptr);

ToolOutcome RunEditorStatus(ToolContext& context);
ToolOutcome RunSceneQuery(ToolContext& context);
ToolOutcome RunRender(ToolContext& context);
/// A StarCraft II trail's forecast (EDIT_MODE_SC2_EFFECTS_PLAN.md X8, C18).
ToolOutcome RunEffectForecast(ToolContext& context);
/// physics_sim test with `render: true` (MCP_NEXT_PLAN.md 9.5): the run
/// measured, and a strip of it drawn from its own poses.
ToolOutcome RunPhysicsTestStrip(ToolContext& context, const json::Value& commandArgs);

// tools_edit.cpp (M1)
/// The routers (node_edit, material_set, clip_edit) and the direct tools
/// (select, selection_get, transform): one registry command each call.
ToolOutcome RunCommandTool(ToolContext& context);
ToolOutcome RunCommandFind(ToolContext& context);
ToolOutcome RunCommandRun(ToolContext& context);
/// `cmd_<name>`, `?ext=all`'s tool for one registry command.
ToolOutcome RunExtendedCommand(ToolContext& context);
ToolOutcome RunEditBatch(ToolContext& context);
ToolOutcome RunHistory(ToolContext& context);
ToolOutcome RunDocNew(ToolContext& context);
ToolOutcome RunDocOpen(ToolContext& context);
ToolOutcome RunDocSave(ToolContext& context);
ToolOutcome RunDocsSearch(ToolContext& context);
ToolOutcome RunValidate(ToolContext& context);
/// `skin_auto`: heat and geodesic as a job (M3.1), the rest at once.
ToolOutcome RunSkinAuto(ToolContext& context);
/// The physics_sim router: every op a command, but bake a job (MCP_NEXT_PLAN.md 4.5).
ToolOutcome RunPhysicsSim(ToolContext& context);
/// scene_edit: merge reads its donor inside the allowed folders, retopo
/// solves as a job; every other op is RunCommandTool's.
ToolOutcome RunSceneEdit(ToolContext& context);
/// The soft_body router: every op a command, but bake a job.
ToolOutcome RunSoftBody(ToolContext& context);
ToolOutcome RunJobStatus(ToolContext& context);
// tools_curves.cpp
/// clip_edit: fit_curves fits as a job; every other op is RunCommandTool's.
ToolOutcome RunClipEdit(ToolContext& context);
// tools_script.cpp (MCP_SERVER_PLAN.md N8)
/// script_run: a Lua script against the registry, as one journal group.
ToolOutcome RunScriptTool(ToolContext& context);
/// The active document's folder: where it was opened from or saved to; empty
/// for a new one.
std::filesystem::path DocumentFolder(ViewerApp& app, const edit::EditSession& session);
/// Whether @p full is inside a folder the agent may write into, else why not.
bool InsideAllowedFolders(ToolContext& context, const edit::EditSession* session, const std::filesystem::path& full,
                          std::string& error);

// tools_wardrobe.cpp
/// A player's outfit, or a Diablo IV mount's: what it wears, a change to it,
/// and what a slot or the body may have.
ToolOutcome RunWardrobe(ToolContext& context);

// tools_assets.cpp (M5)
ToolOutcome RunTextureImport(ToolContext& context);
/// The open storages' names, listed once per game and install as a job.
ToolOutcome RunAssetFind(ToolContext& context);

} // namespace whiteout::flakes::mcp
