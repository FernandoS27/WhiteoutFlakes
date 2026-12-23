#pragma once

// A document posed at many moments (anim_sample.h).

#include "edit/anim_sample.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/anim/animator.h>
#include <whiteout/models/wem/document.h>

namespace whiteout::flakes::edit {

/// `PoseNodes` for a caller that poses one model at many moments: what a pose
/// has to look up in the document is looked up once. A cursor like the
/// `Animator` it holds: an edit of what it reads outdates it.
class NodePoser {
public:
    NodePoser(const wem::Document& document, u32 model);
    NodePose At(const PoseTime& when) const;

private:
    const wem::Document& document_;
    u32 model_;
    wem::Animator animator_;
};

} // namespace whiteout::flakes::edit
