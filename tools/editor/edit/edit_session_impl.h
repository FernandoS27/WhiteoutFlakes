#pragma once

// What the edit_session*.cpp files implement `EditSession` with. Private to
// them.

#include "edit/edit_journal.h"
#include "edit/edit_session.h"
#include "edit/effect_view.h"
#include "edit/element_selection.h"
#include "edit/geometry_edits.h"
#include "edit/handle_table.h"
#include "edit/key_reduce_tool.h"
#include "edit/material_preview.h"
#include "edit/mesh_view.h"
#include "edit/node_view.h"
#include "edit/opaque_cache.h"
#include "edit/physics_edits.h"
#include "edit/physics_select.h"
#include "edit/skin_pose.h"
#include "edit/skin_state.h"
#include "edit/texture_set_staging.h"
#include "edit/timeline_state.h"
#include "edit/transform_options.h"
#include "edit/uv_edit.h"
#include "edit/uv_state.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/skinning/points.h>

#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace whiteout::flakes::edit {

/// What the header names without defining: each workspace's state, the caches,
/// the journal, and the selection as the journal last saw it.
struct EditSession::Impl {
    NodeViewOptions view;
    MeshViewOptions meshView;
    UvViewOptions uvView;
    PhysicsViewOptions physicsView;
    EffectViewOptions effectView;
    PhysicsSelection physicsPicks;
    KeyReduceSettings keyReduce;
    ElementSelections elementPicks;
    UvSelections uvPicks;
    std::optional<LiveGesture> live;
    OpaqueCache elementCache;
    OpaqueCache uvCache;
    ElementTools elementTools;
    SkinSelection skinPicks;
    SkinViewOptions skinView;
    SkinToolState skinTool;
    PoseStripState poseStrip;
    /// The point tables and the mesh numbering they were built at. A cache of
    /// what the document already says.
    std::vector<::whiteout::models::wem::skinning::PointTable> points;
    u32 pointsNumbering = ~0u;
    /// Per mesh, the (topology, positions) counters its table was built at.
    std::vector<std::pair<u32, u32>> pointsKeys;
    TransformOptions transform;
    /// A cache of what the document says, minted on the first read.
    HandleTable handles;
    MaterialPreviewOptions preview;
    TextureSetStaging textureSets;
    MaterialSelection materialPicks;
    TimelineState timeline;
    /// `State<T>`'s objects, by their type's key.
    std::vector<std::pair<const void*, OpaqueCache>> slots;

    EditJournal journal;
    /// The selection as the journal last saw it, and the change a held button
    /// is still making (`RecordSelection`).
    SelectionState recordedSelection;
    std::optional<SelectionState> heldSelection;
    /// A host records the selection: only then is there a click for a gesture's
    /// start to journal first (UND-3).
    bool recording = false;
    /// The tab's geoset view sets as the host last handed them over, and
    /// whether a step has put others in their place since (`KeepGeosetView`).
    std::vector<i32> hiddenGeosets;
    std::vector<i32> frozenGeosets;
    std::vector<i32> seeThroughGeosets;
    bool geosetsStepped = false;
    /// The journal's cursor when the open group began, and the next group id.
    usize groupStart = 0;
    u32 nextGroup = 1;
    /// Live geometry's tiers (EDIT_MODE_LIVE_GEOMETRY_DESIGN.md §4.3): the
    /// host's answer, the meshes owed a write, and whether the step being
    /// followed kept the actor.
    EditSession::DrawnStands drawnStands;
    std::vector<u32> keptWrites;
    bool keptStep = false;
    /// The meshes whose first edit moved their counters as its gesture began:
    /// its step does not move them for that again.
    std::vector<u32> swapsNoted;
    /// Since the last build: the meshes whose topology moved, and whether
    /// anything else the actor draws did (`ReshapedSinceBuild`).
    std::vector<u32> reshaped;
    bool wholeSinceBuild = false;
};

/// Whether @p changes, stepped @p forward, keep the actor (`DrawnStands`).
bool KeepsActor(const EditSession::DrawnStands& stands, std::span<const MeshGeometryEdit::Change> changes,
                bool forward);

} // namespace whiteout::flakes::edit
