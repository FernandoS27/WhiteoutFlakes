#pragma once

// Tools ▸ MCP Log (MCP_SERVER_PLAN.md M1.8): one row per agent call -- time,
// client, tool, what it was given, what it answered, how long it took -- and
// Stop, which fails the queued calls and cancels the running one. Opened from
// the menu or by clicking the indicator on the ribbon's menu strip.

namespace whiteout::flakes {
class ViewerApp;
}

namespace whiteout::flakes::ui {

void DrawMcpLog(ViewerApp& app, bool* open);

} // namespace whiteout::flakes::ui
