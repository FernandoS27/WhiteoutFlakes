#include "edit/extents_tool.h"

#include "edit/edit_session.h"
#include "edit/extent_edits.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::edit {

namespace {

/// A session's options, and the numberings its picks were made at.
struct ExtentSetup {
    ExtentOptions options;
    u32 meshNumbering = 0;
    u32 clipNumbering = 0;
};

} // namespace

bool CurrentMeasure(const ExtentsMeasure& measure, u64 session, u32 revision, u32 serial) {
    return measure.extents != nullptr && measure.session == session && measure.revision == revision &&
           measure.serial == serial;
}

ExtentOptions& SessionExtentOptions(EditSession& session) {
    ExtentSetup& setup = session.State<ExtentSetup>();
    if (setup.meshNumbering != session.MeshNumbering())
        setup.options.ignoredMeshes.clear();
    if (setup.clipNumbering != session.ClipNumbering())
        setup.options.excludedClips.clear();
    setup.meshNumbering = session.MeshNumbering();
    setup.clipNumbering = session.ClipNumbering();
    return setup.options;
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
