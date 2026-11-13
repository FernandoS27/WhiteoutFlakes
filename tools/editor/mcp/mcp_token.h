#pragma once

// The HTTP server's bearer token (MCP_SERVER_PLAN.md C6): 32 random bytes as
// hex, one per install, in a per-user file rather than the ini beside the exe
// (%LOCALAPPDATA%\WhiteoutFlakes\mcp-token on Windows; beside settings.ini,
// mode 0600, elsewhere).

#include <filesystem>
#include <string>

namespace whiteout::flakes::mcp {

std::filesystem::path TokenPath();

/// The install's token, created on first use. Empty only when the file can be
/// neither read nor written.
std::string LoadOrCreateToken();

/// Replaces the token; clients holding the old one get 401 from now on.
std::string RegenerateToken();

} // namespace whiteout::flakes::mcp
