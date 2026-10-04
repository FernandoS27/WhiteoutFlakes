#pragma once

// ============================================================================
// The MCP server's face in the editor (MCP_SERVER_PLAN.md M0.7, C4):
//
//   - the approval modal the first call from a new HTTP client raises
//     (Allow for this run, Always allow, Deny);
//   - the indicator beside the task status on the ribbon's menu strip, which
//     names the clients and the last call, and opens the MCP log;
//   - Preferences ▸ General ▸ MCP server.
//
// Viewer-only and compiled with WDX_ENABLE_MCP; every string is in the 11
// catalogs, and the tool descriptions the model reads stay English (R§11).
// ============================================================================

namespace whiteout::flakes {
class ViewerApp;
}

namespace whiteout::flakes::ui {

/// Once a frame, inside the ImGui frame.
void DrawMcpApproval(ViewerApp& app);

/// On the ribbon's menu strip, after the task status. True when clicked.
bool DrawMcpIndicator(ViewerApp& app);

/// Preferences ▸ General's section.
void BuildMcpSection(ViewerApp& app);

} // namespace whiteout::flakes::ui
