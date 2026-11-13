#include "edit/bone_reduce_tool.h"

#include <algorithm>

namespace whiteout::flakes::edit {

bool CurrentRun(const BoneReduceRun& run, u64 session, u32 revision, u32 serial) {
    return run.plan != nullptr && run.session == session && run.revision == revision && run.serial == serial;
}

wem::skinning::BoneReduceOptions BoneReduceOptionsOf(i32 quality, u32 keep) {
    return wem::skinning::BoneReduceTier(static_cast<u32>(std::clamp(quality, 0, 3)), keep);
}

} // namespace whiteout::flakes::edit
