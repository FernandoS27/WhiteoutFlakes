#pragma once

// ============================================================================
// File ▸ New — the prompt, and the tab it opens.
//
// It asks one question, because one question is all a new model cannot answer
// for itself: which profile it is authored in. That answer is its materials,
// its `.mdx` generation and the game its textures resolve against, and nothing
// about an empty model implies any of them (edit/model_create.h). The name is
// asked for beside it, because a document that has never been saved has no
// filename to take one from and nothing else in the editor renames a model.
//
// What it makes goes through the `.wem` path every profile-picked open already
// goes through, with no file behind it — so the tab opens in Edit Mode by the
// same callback a `.wem` does, and the first Save asks where to write.
// ============================================================================

#include "edit/model_create.h"
#include "whiteout/flakes/types.h"

#include <string>

namespace whiteout::flakes {

struct UiContext;

class NewModelDialog {
public:
    explicit NewModelDialog(UiContext& ctx);

    /// Put the prompt up, at the name it last made a model under.
    void Open();
    /// The modal; draws nothing while nothing is asking.
    void Build();

    /// The `--ui-shot` harness: make one without the prompt, as @p profile.
    bool CreateForShot(::whiteout::models::wem::ProfileId profile);

private:
    /// Build the document and open its tab. False when the open failed, which
    /// leaves the prompt up rather than closing over a tab that is not there.
    bool Create();

    UiContext& ctx_;
    bool openRequested_ = false;
    /// Up: the modal is asking. Cleared with the popup, either way.
    bool asking_ = false;
    /// Into `edit::NewModelProfiles()`.
    i32 selection_ = 0;
    std::string name_;
};

} // namespace whiteout::flakes
