#pragma once

// ============================================================================
// The sizes a user drags windows and the panes inside them to, kept with Dear
// ImGui's own window layout (a `[Flakes][Sizes]` section in it), so they come
// back the next run and go with it when the layout is cleared. Beside them,
// `[Flakes][Sections]`: the panel sections the user left open or closed against
// the way they come; and `[Flakes][Display]`: the scale the layout was made at.
//
// Whatever was saved, what comes back fits the display: a layout from a larger
// monitor, or edited by hand, never opens a window past the display's edge or
// smaller than a title and a few rows, and never sizes a pane outside the
// bounds its caller gives.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <imgui.h>

namespace whiteout::flakes::ui {

/// The section's reader and writer, on the current context, whose display is at
/// @p displayScale. Before the layout is loaded, or what it holds of the
/// section is dropped.
void RegisterSavedSizes(f32 displayScale = 1.0f);

/// Before a window's Begin, as ImGui::SetNextWindowSize with @p cond: the size
/// it was last left at under @p key, @p fallback until then, fitted to the
/// display. An axis @p fallback holds at 0 fits the window's contents and is
/// never saved. Returns the size asked for, for a caller that places the
/// window by it.
ImVec2 SetNextWindowSavedSize(const char* key, ImVec2 fallback, ImGuiCond cond);
/// After its Begin, while it shows: the size the user drags it to is kept
/// under @p key. Windows may share a key; the next opens as the last was left.
void KeepWindowSize(const char* key);

/// A pane's length the user drags (a list's height, a tree's width) as last
/// left under @p key, @p fallback until then; within @p min..@p max whatever
/// was saved.
f32 SavedLength(const char* key, f32 fallback, f32 min, f32 max);
void SetSavedLength(const char* key, f32 length);

/// Whether the panel section @p key was left open, @p fallback until the user
/// opened or closed it. Only what differs from @p fallback is saved.
bool SavedOpen(const char* key, bool fallback);
void SetSavedOpen(const char* key, bool open, bool fallback);
/// The layout was cleared a moment ago: what is up goes back to the way it
/// comes at once.
bool LayoutJustCleared();

/// @p size within a usable window and the main viewport's work area, and
/// @p pos moved so all of a window that size is on it.
ImVec2 FitWindowSize(ImVec2 size);
ImVec2 FitWindowPos(ImVec2 pos, ImVec2 size);

/// After the first NewFrame of a loaded layout, before any window: a layout
/// made at another display scale brought to this one's, and every window it
/// places fitted to the display. False while the display has no
/// room yet (a minimized window), to be asked again the next frame.
bool FitSavedWindows();

} // namespace whiteout::flakes::ui
