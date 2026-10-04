#pragma once

// The functions behind the curated tools' names (mcp_host binds them). Each
// runs on the main thread inside the drain, with the call's validated
// arguments; tool_defs_*.cpp hold what the model reads about them.

#include "mcp/mcp_host.h"

#include <filesystem>
#include <string>

namespace whiteout::flakes::edit {
class EditSession;
}

namespace whiteout::flakes::mcp {

// tools_read.cpp (M0)
ToolOutcome RunEditorStatus(ToolContext& context);
ToolOutcome RunSceneQuery(ToolContext& context);
ToolOutcome RunRender(ToolContext& context);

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
ToolOutcome RunJobStatus(ToolContext& context);
/// The active document's folder: where it was opened from or saved to; empty
/// for a new one.
std::filesystem::path DocumentFolder(ViewerApp& app, const edit::EditSession& session);
/// Whether @p full is inside a folder the agent may write into, else why not.
bool InsideAllowedFolders(ToolContext& context, const edit::EditSession& session, const std::filesystem::path& full,
                          std::string& error);

// tools_assets.cpp (M5)
ToolOutcome RunTextureImport(ToolContext& context);
/// The open storages' names, listed once per game and install as a job.
ToolOutcome RunAssetFind(ToolContext& context);

} // namespace whiteout::flakes::mcp
