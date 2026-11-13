#pragma once

// ============================================================================
// One viewer per exe for what the shell opens. A model double-clicked while
// this exe's viewer is up opens as a tab of that viewer, which comes forward,
// and the launch the shell made for it exits. Windows only: the Finder hands a
// Mac's to the running application itself, and elsewhere each launch opens its
// own window.
// ============================================================================

#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes::platform {

/// An interactive run, before its window: true when a viewer of this exe that
/// is already open took @p documents, and this launch is to exit. Otherwise
/// this launch is the one later launches hand theirs to; with no documents it
/// only becomes that.
bool JoinOpenViewer(std::span<const std::filesystem::path> documents);

/// The documents later launches handed over since the last call, as UTF-8
/// paths. They arrive while the window's events are dispatched.
std::vector<std::string> TakeHandedDocuments();

} // namespace whiteout::flakes::platform
