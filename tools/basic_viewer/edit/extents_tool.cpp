#include "edit/extents_tool.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::edit {

bool CurrentMeasure(const ExtentsMeasure& measure, u64 session, u32 revision) {
    return measure.extents != nullptr && measure.session == session && measure.revision == revision;
}

f32 ExtentGap(const wem::Extent& stated, const wem::Extent& measured) {
    f32 gap = 0.0f;
    for (const Vector3f& side : {stated.minimum - measured.minimum, stated.maximum - measured.maximum})
        gap = std::max({gap, std::abs(side.x), std::abs(side.y), std::abs(side.z)});
    return gap;
}

f32 LongestSide(const wem::Extent& extent) {
    if (!extent.valid())
        return 0.0f;
    const Vector3f size = extent.maximum - extent.minimum;
    return std::max({size.x, size.y, size.z});
}

bool GapMatters(f32 gap, f32 size) {
    return gap > 0.005f * size && gap > 0.0f;
}

} // namespace whiteout::flakes::edit
