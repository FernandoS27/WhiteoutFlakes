#pragma once

// ============================================================================
// Help ▸ What's New: the release notes of this version and of every one before
// it (changelog.h), a version a row down the left and its notes beside them.
// It opens by itself on the first launch after an update. A modal, which gives
// way to any other (a load's progress, the welcome wizard, a question) and
// comes back once that one is answered.
// ============================================================================

#include "changelog.h"
#include "whiteout/flakes/types.h"

#include <vector>

namespace whiteout::flakes {

class ViewerUI;

class WhatsNewWindow {
public:
    /// On the newest version's notes. Nothing where the file is missing.
    void Open();
    /// An interactive launch: opens after an update, and records the version
    /// that ran. @p welcoming: the welcome wizard is up, so nothing is new.
    void OpenAtLaunch(bool welcoming);
    /// The `--ui-shot` harness: on the @p index-th version's notes,
    /// or the oldest's past the end.
    bool OpenForShot(usize index);
    /// Among the modals.
    void Build();

    /// Whether the notes are staged beside the exe.
    static bool Available();

private:
    void BuildVersions(f32 height);
    void BuildNotes(const changelog::Release& release);

    std::vector<changelog::Release> releases_;
    usize shown_ = 0;
    /// Up, or waiting under another modal to come back.
    bool wanted_ = false;
    /// The notes scroll to their top when the version changes.
    bool turned_ = false;
};

/// An interactive launch's `OpenAtLaunch`. Defined beside ViewerUI, which holds
/// the window.
void OpenWhatsNewAtLaunch(ViewerUI& ui, bool welcoming);

} // namespace whiteout::flakes
