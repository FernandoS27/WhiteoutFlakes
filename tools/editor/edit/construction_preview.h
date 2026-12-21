#pragma once

#include "edit/element_edits.h"

namespace whiteout::flakes::edit {

/// What a construction tool would build, as lines in document space, planned on
/// copies of the views while its value steps are open. Kept until the
/// selection, the document or the settings move.
enum class ConstructionPreview { None, Bridge, Grid, Bevel, Array, Stitch };
struct ConstructionWire {
    ConstructionPreview shown = ConstructionPreview::None;
    u32 revision = 0, serial = 0;
    MeshLevel level = MeshLevel::Mesh;
    ConstructionSettings settings;
    std::vector<Vector3f> lines;
    std::vector<u8> offered;
    /// Why the last plan built nothing, and a count that moves each time it is
    /// planned again, so the host says it once per change.
    ToolRefusal refusal;
    u32 planned = 0;

    void Update(const ElementScope& scope, ConstructionPreview mode, const ConstructionSettings& settings);
};

ToolRefusal BridgeEnds(const ElementScope& scope, MeshLevel level, u32 mesh, u32& first, u32& second);
wem::geom::ModelPlan BridgePlan(wem::Mesh& mesh, MeshLevel level, u32 first, u32 second,
                                const ConstructionSettings& settings);
/// The centres of the two chains Stitch would join in the first selected mesh,
/// in the order its `meet` runs from. False when the selection is not two.
bool StitchSides(const ElementScope& scope, MeshLevel level, Vector3f& first, Vector3f& second);
/// The grid width that balances the first selected border, as Grid Fill takes
/// with a span of 0; 0 when no even border is selected.
u32 GridFillSpan(const ElementScope& scope, MeshLevel level);

} // namespace whiteout::flakes::edit
