#include "edit/bone_reduce_tool.h"

#include <algorithm>

namespace whiteout::flakes::edit {

bool CurrentRun(const BoneReduceRun& run, u64 session, u32 revision, u32 serial) {
    return run.plan != nullptr && run.session == session && run.revision == revision && run.serial == serial;
}

wem::skinning::BoneReduceOptions BoneReduceOptionsOf(i32 quality, u32 keep, const wem::NodeTree& tree,
                                                     const std::vector<std::string>& face) {
    wem::skinning::BoneReduceOptions options =
        wem::skinning::BoneReduceTier(static_cast<u32>(std::clamp(quality, 0, 3)), keep);
    for (u32 n = 0; n < tree.nodes.size(); ++n)
        if (std::find(face.begin(), face.end(), tree.nodes[n].name) != face.end())
            options.locked.push_back(n);
    return options;
}

} // namespace whiteout::flakes::edit
