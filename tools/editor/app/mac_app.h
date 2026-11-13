#pragma once

// ============================================================================
// What the viewer is to macOS beyond its window: the files the Finder hands
// it, a trackpad's gestures, the File menu and Settings in the menu bar, and
// the window's document mark. Implemented in mac_app.mm and compiled on a Mac
// alone; every caller sits behind `#if defined(__APPLE__)`.
//
// GLFW owns the application delegate and its event loop, so each of these
// hooks in beside it and is read by polling: nothing here calls back into the
// viewer from inside AppKit.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <string>
#include <vector>

namespace whiteout::flakes::mac {

/// Before glfwInit: a file opened from the Finder arrives while the
/// application is still launching.
void InstallOpenHandler();
/// The files opened since the last call, as UTF-8 paths.
std::vector<std::string> TakeOpenedPaths();

/// After the window exists.
void InstallGestureMonitor();
/// The scroll being dispatched came from a trackpad or a Magic Mouse, whose
/// deltas are continuous, and not from a wheel's notches.
bool ScrollIsPrecise();
/// And is the coasting after the fingers lifted, not the fingers themselves.
bool ScrollIsMomentum();
/// The pinch since the last call, as the share the fingers moved apart by.
f64 TakeMagnify();

/// The File menu and Settings, in the active language and with the keys bound
/// now. Once a frame; it rebuilds only when either has changed. An item runs
/// its command through hotkeys::Trigger.
void SyncMenu();

/// The dot in the close button for unsaved edits, and the file behind the
/// title bar's icon; an empty @p path is no file.
void SetDocument(void* nsWindow, const std::string& path, bool edited);

} // namespace whiteout::flakes::mac
