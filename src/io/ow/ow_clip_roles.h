#pragma once

// What the blend trees of a set say about its clips: which one a body plays when
// nothing is asked of it, what a layer lies over, and what is played once.
//
// A tree runs on what the game keeps for an entity. Of that only the way it moves is
// taken here, one after the other; what else a condition asks may be so or not.

#include "io/ow/ow_skins.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/ow/blend_tree.h>
#include <whiteout/models/ow/guid.h>

#include <functional>
#include <unordered_map>

namespace whiteout::flakes::io {

/// All of these are as they are in the skin that is worn.
struct OwClipRole {
    models::ow::Guid over = 0;     ///< The full-body clip it is layered on; 0 for none.
    models::ow::Guid skeleton = 0; ///< Type `007`, that it was made for; 0 for the model's.
    bool once = false;             ///< Whatever plays it plays it once.
};
struct OwClipRoles {
    models::ow::Guid idle = 0; ///< 0 for none.
    std::unordered_map<models::ow::Guid, OwClipRole> clips;
};

/// @param trees What there is of the set's trees, by the GUID its items have.
/// @param fullBody Whether a clip poses the whole body.
OwClipRoles OwRolesIn(const models::ow::BlendTreeSet& set,
                      const std::unordered_map<models::ow::Guid, models::ow::BlendTree>& trees,
                      const std::function<bool(models::ow::Guid)>& fullBody,
                      const OwWorn& worn = {});

} // namespace whiteout::flakes::io
