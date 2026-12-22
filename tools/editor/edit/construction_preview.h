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

/// What a bridge joins: two polygons, an edge of each of two border loops, or
/// at the Edge level the selected edges, whose two runs the plan finds.
struct BridgeEnds {
    u32 first = 0, second = 0;
    std::vector<u32> edges;
};
ToolRefusal FindBridgeEnds(const ElementScope& scope, MeshLevel level, u32 mesh, BridgeEnds& ends);
wem::geom::ModelPlan BridgePlan(wem::Mesh& mesh, MeshLevel level, const BridgeEnds& ends,
                                const ConstructionSettings& settings);
/// How many of a bridge's two sides the Edge level's selection answers: its
/// runs of border edges, and both for one run that turns a corner.
u32 BridgeSidesHeld(const ElementScope& scope);
/// The centres of the two chains Stitch would join in the first selected mesh,
/// in the order its `meet` runs from. False when the selection is not two.
bool StitchSides(const ElementScope& scope, MeshLevel level, Vector3f& first, Vector3f& second);
/// The grid width that balances the first selected border, as Grid Fill takes
/// with a span of 0; 0 when no even border is selected.
u32 GridFillSpan(const ElementScope& scope, MeshLevel level);

} // namespace whiteout::flakes::edit
