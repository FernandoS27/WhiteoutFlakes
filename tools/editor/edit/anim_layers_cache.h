#pragma once

// ============================================================================
// What a view of the Workshop's Anim Layers (edit/anim_layers.h) keeps from one
// pose to the next, so that a frame costs a pose and not every switch behind
// it: where the output switches its Links, and where each switch has left its
// node. A session slot (`EditSession::State<LayerPoseCache>()`).
// ============================================================================

#include "edit/anim_layers.h"

#include <whiteout/models/wem/anim/stages.h>

#include <map>
#include <optional>

namespace whiteout::flakes::edit {

/// Good for as long as the document and the layering stand as they were posed
/// (`Match`).
struct LayerPoseCache {
    std::optional<std::map<u32, LayerSwitch>> switches; ///< By channel id.
    wem::StageCarries carries;

    /// Emptied unless it was last matched to @p model's @p layering in a
    /// document at @p written, a number every write to the document changes.
    void Match(u64 written, u32 model, const AnimLayering& layering);

private:
    u64 written_ = 0;
    u32 model_ = wem::kInvalidIndex;
    std::optional<AnimLayering> layering_;
};

} // namespace whiteout::flakes::edit
