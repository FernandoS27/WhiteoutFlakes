#pragma once

// ============================================================================
// Help ▸ Guide: the guide staged beside the exe (`guide/`, built from the
// repository's `guide/` by scripts/guide.py; GUIDE_DESIGN.md §7), opened in the
// system's browser on the page for what the window shows, in the interface's
// theme.
// ============================================================================

#include <filesystem>

namespace whiteout::flakes {

struct DocumentState;

/// The page for @p state in the interface language: its workspace's chapter in
/// Edit Mode, the first page otherwise. Empty when no guide is staged.
std::filesystem::path GuidePage(const DocumentState& state);

/// That page in the browser, dark or light as the interface is, and its path
/// in the log. @p launch is whether a browser may open: the hidden window of a
/// scripted run opens nothing on the desktop. False when there is no page.
bool OpenGuide(const DocumentState& state, bool launch);

} // namespace whiteout::flakes
