#pragma once

// What the Merge Options window's tabs share (ui/workspaces/workshop/scene_merge/scene_merge_window.h): the
// catalog, the tooltips, a use said in words, and the donor reshaped for the
// preview.

#include "edit/merge_plan.h"
#include "ui/form_kit.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>

#include <string>

namespace whiteout::flakes {
class DocumentManager;
}

namespace whiteout::flakes::merge_ui {

namespace wem = ::whiteout::models::wem;

using form_kit::T;
using form_kit::Tip;
using form_kit::Note;

/// @p use in words: "Birth → into "Death", stretched, mirrored".
std::string UseSentence(const edit::MergeClipUse& use, const wem::Document& donor);

/// @p donor with every particle system and ribbon of @p model but @p node a
/// helper, and their channels gone with them: that emitter alone.
wem::Document SoloEmitter(const wem::Document& donor, u32 model, u32 node);

/// An animation of @p model in which @p node shows, or `kInvalidIndex`.
u32 ClipShowing(const wem::Document& document, u32 model, u32 node);

/// "From open tab ▾": the document tabs, this one marked; the tab picked this
/// frame, or -1. Shared by the Scene Merger and the Anim Transfer.
i32 OpenTabPicker(const char* id, const DocumentManager& documents);

} // namespace whiteout::flakes::merge_ui
