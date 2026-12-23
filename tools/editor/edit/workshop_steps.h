#pragma once

// ============================================================================
// Anim Transfer's and Anim Layers' settings as their undo steps them
// (EDIT_MODE_REFINEMENT_PLAN.md §9), and what goes back and forward with them
// without being a step of its own: the previewed animation, the picked row.
// ============================================================================

#include "edit/anim_layers.h"
#include "edit/anim_transfer.h"
#include "edit/index_follower.h"
#include "whiteout/flakes/types.h"

#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace whiteout::flakes::edit {

struct TransferStep {
    /// The donor by where it is held: read once and never edited, so another
    /// pointer is another donor.
    std::shared_ptr<const wem::Document> donor;
    u32 donorModel = 0;
    std::string donorName, donorPath;
    std::vector<std::pair<std::string, u32>> manual;
    bool allClips = true;
    std::vector<u32> picked;
    AnimTransferOptions options;
    u32 previewClip = ~0u;

    bool Same(const TransferStep& other) const {
        return donor == other.donor && donorModel == other.donorModel && manual == other.manual &&
               allClips == other.allClips && picked == other.picked && options == other.options;
    }
};

struct LayersStep {
    AnimLayering layering;
    IndexFollower follow;
    i32 selected = -1;
    /// The bake's name, which picking a main animation proposes.
    std::string name;

    /// The axis a bar mirrors across is the Skin workspace's setting.
    bool Same(const LayersStep& other) const {
        AnimLayering mine = layering;
        mine.mirrorAxis = other.layering.mirrorAxis;
        return SameLayering(mine, other.layering);
    }
};

} // namespace whiteout::flakes::edit
