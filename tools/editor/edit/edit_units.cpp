#include "edit/edit_units.h"

#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/profile.h>
#include <whiteout/models/wem/rigging/limbs.h>

#include <algorithm>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

f32 EditSize(const ::whiteout::models::wem::Document& document, f32 wc3Size) {
    const f32 scale = ::whiteout::models::wem::Profile(document.defaultProfile).sceneScale;
    return scale > 0.0f ? wc3Size / scale : wc3Size;
}

f32 RigHeight(const wem::NodeTree& tree) {
    f32 low = 0.0f;
    f32 high = 0.0f;
    bool any = false;
    for (u32 n = 0; n < tree.size(); ++n) {
        if (!wem::IsJoint(tree, n))
            continue;
        // Where the joint stands with nothing keyed: its pivot in a pivot rig,
        // its composed bind in an explicit one.
        const f32 z = tree.rig == wem::RigConvention::PivotRelative ? tree.nodes[n].pivot.z
                                                                    : tree.worldBind(n).translation.z;
        low = any ? std::min(low, z) : z;
        high = any ? std::max(high, z) : z;
        any = true;
    }
    return std::max(high - low, 1e-3f);
}

} // namespace whiteout::flakes::edit
