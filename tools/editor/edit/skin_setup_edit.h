#pragma once

// ============================================================================
// The skin setup's journal entry (EDIT_MODE_SKIN_DESIGN.md §13.4): node skin
// records, the test poses and vertex layers, before and after one gesture.
// Reposing, the T-pose and the rig repose write it as much as Skin does.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/model.h>
#include <whiteout/models/wem/profile.h>
#include <whiteout/models/wem/skinning/setup.h>

#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

/// One vertex layer on either side. An absent `before` means the layer did not
/// exist; an absent `after` means the gesture removed it.
struct SkinLayerChange {
    u32 mesh = wem::kInvalidIndex;
    std::string layer; ///< `skinLocked`, `classicBones`, `selection.<name>`.
    std::optional<wem::geom::AttrLayer> before;
    std::optional<wem::geom::AttrLayer> after;
};

/// One gesture over the setup. Whole records, not fields: a node's `skin` is
/// small and a vertex layer is a few tens of kilobytes, and saving or deleting
/// a test pose resizes every node's `poseDeltas` anyway (§13.1).
struct SkinSetupEdit {
    std::vector<std::pair<u32, wem::NodeSkinSetup>> nodesBefore;
    std::vector<std::pair<u32, wem::NodeSkinSetup>> nodesAfter; ///< Parallel.
    /// Set only when the list itself changed. `Model::tPose` is an index into
    /// it, so it travels with it rather than in an edit of its own.
    std::optional<std::vector<wem::TestPose>> posesBefore;
    std::optional<std::vector<wem::TestPose>> posesAfter;
    u32 tPoseBefore = wem::kInvalidIndex;
    u32 tPoseAfter = wem::kInvalidIndex;
    std::vector<SkinLayerChange> layers;

    bool empty() const {
        return nodesBefore.empty() && layers.empty() && !posesBefore.has_value();
    }
};

/// What a setup gesture records as it starts. Built up by the three `Capture`
/// calls below, in any combination: a lock takes nodes, a vertex lock takes a
/// layer, and saving a test pose takes both the pose list and every node.
struct SkinSetupCapture {
    std::vector<std::pair<u32, wem::NodeSkinSetup>> nodes;
    std::optional<std::vector<wem::TestPose>> poses;
    u32 tPose = wem::kInvalidIndex;
    struct Layer {
        u32 mesh = wem::kInvalidIndex;
        std::string layer;
        std::optional<wem::geom::AttrLayer> before;
    };
    std::vector<Layer> layers;

    bool empty() const {
        return nodes.empty() && layers.empty() && !poses.has_value();
    }
};

/// Add each of @p nodes' `skin` record to @p capture. A node already captured
/// is not captured twice: the first reading is the one the gesture started at.
void CaptureSkinNodes(SkinSetupCapture& capture, const wem::Model& model,
                      std::span<const u32> nodes);
/// Add every node's record — what a change to the pose list needs, since it
/// resizes every `poseDeltas`.
void CaptureSkinAllNodes(SkinSetupCapture& capture, const wem::Model& model);
/// Add the pose list.
void CaptureSkinPoses(SkinSetupCapture& capture, const wem::Model& model);
/// Add one mesh's vertex layer, absent when the mesh has no such layer yet.
void CaptureSkinLayer(SkinSetupCapture& capture, const wem::Model& model, u32 mesh,
                      const std::string& layer);

/// The entry for a setup gesture that started at @p capture. Empty when nothing
/// moved.
SkinSetupEdit MakeSkinSetupEdit(const wem::Model& model, SkinSetupCapture capture);

void Undo(wem::Document& document, const SkinSetupEdit& edit, u32 model);
void Redo(wem::Document& document, const SkinSetupEdit& edit, u32 model);

/// The nodes a setup edit touched: what the host re-reads after stepping one,
/// since a bone lock changes which commands are enabled.
std::vector<u32> NodesOf(const SkinSetupEdit& edit);

} // namespace whiteout::flakes::edit
