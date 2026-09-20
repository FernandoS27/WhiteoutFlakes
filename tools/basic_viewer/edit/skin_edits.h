#pragma once

// ============================================================================
// The Skin workspace's journal entries (EDIT_MODE_SKIN_DESIGN.md §13.1).
//
// Two kinds, because the workspace writes two different things:
//
//  - `SkinEdit`     — the weights themselves, from a command, a stroke, an
//                     envelope Apply, a generator or Quantize.
//  - `SkinSetupEdit`— the saved setup (§13.4): a lock, an envelope, a joint, a
//                     mirror override, a test pose, a selection set or a pin.
//
// Both follow the node edits' pattern: `Capture*` records what is there before
// the gesture, the gesture writes the document LIVE, and `Make*Edit` pairs the
// capture with what the document holds now. A vertex, a node or a layer that
// ended where it started is left out, and a gesture that changed nothing is no
// entry at all.
//
// A generator captures whole bindings rather than a vertex list, as
// `NodeGraphState` does, because it touches most of a mesh.
//
// Device-free.
// ============================================================================

#include "edit/node_edits.h"
#include "edit/skin_motion.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/skin.h>
#include <whiteout/models/wem/skinning/ops.h>
#include <whiteout/models/wem/skinning/points.h>
#include <whiteout/models/wem/skinning/setup.h>

#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

struct SkinSelection;

// ---- The weights (§13.1) -----------------------------------------------------

/// One vertex's influences on either side of a gesture.
struct SkinVertexChange {
    u32 vertex = 0;
    std::vector<wem::geom::Influence> before;
    std::vector<wem::geom::Influence> after;
};

/// What one mesh changed. Either a vertex list — what a command or a stroke
/// makes — or the whole binding, which is what a generator writes.
struct SkinMeshChange {
    u32 mesh = wem::kInvalidIndex;
    std::vector<SkinVertexChange> vertices; ///< Ascending; only what changed.
    std::optional<wem::geom::SkinBinding> beforeWhole;
    std::optional<wem::geom::SkinBinding> afterWhole;
};

/// One gesture, across every mesh it wrote.
struct SkinEdit {
    std::vector<SkinMeshChange> meshes;

    bool empty() const {
        return meshes.empty();
    }
};

/**
 * @brief What a gesture records as it starts.
 *
 * Kept apart from the entry because the gesture writes between the two: the
 * capture is what was there, and `MakeSkinEdit` reads what is there now. A
 * whole-mesh capture and a vertex-list one are the same struct so that a
 * command and a generator can be journalled by the same caller.
 */
struct SkinCapture {
    struct MeshEntry {
        u32 mesh = wem::kInvalidIndex;
        /// Ascending. Empty when `whole` is set.
        std::vector<u32> vertices;
        /// Parallel to `vertices`.
        std::vector<std::vector<wem::geom::Influence>> before;
        /// The binding before, for a generator (§8.1).
        std::optional<wem::geom::SkinBinding> whole;
    };
    std::vector<MeshEntry> meshes;

    bool empty() const {
        return meshes.empty();
    }
};

/// Record every vertex of @p picks, mesh by mesh. The selection already holds
/// every member of each point (§3.2), so this is the scope a command writes.
SkinCapture CaptureSkin(const wem::Model& model, const SkinSelection& picks);

/// Record the vertices themselves — what a brush dab, which has no selection of
/// its own, captures for its footprint.
SkinCapture CaptureSkinVertices(const wem::Model& model, u32 mesh,
                                std::span<const u32> vertices);

/// Record each of @p meshes' whole binding: a generator's capture.
SkinCapture CaptureSkinWhole(const wem::Model& model, std::span<const u32> meshes);

/// The entry for a gesture that started at @p capture: every vertex whose
/// influences moved since, with what they are now. Empty when none moved.
SkinEdit MakeSkinEdit(const wem::Model& model, SkinCapture capture);

void Undo(wem::Document& document, const SkinEdit& edit, u32 model);
void Redo(wem::Document& document, const SkinEdit& edit, u32 model);

/// Write one vertex's influences, sorted and CSR-spliced. The way everything
/// outside `wem::skinning::ops` writes a weight, so a caller never has to know
/// that the binding is CSR.
void WriteVertexInfluences(wem::Mesh& mesh, u32 vertex,
                           std::span<const wem::geom::Influence> influences);

/**
 * @brief New Part (§9.2): a bone made at the hinge, and the selection assigned
 *        rigid to it, as ONE entry.
 *
 * `EditStep` stays a flat variant rather than becoming recursive, which
 * D§13.1's `BatchEdit` would have made it — that would touch every `std::visit`
 * and all of the kinds (C24). This is the one composite the workspace needs, so
 * it names its two halves instead of holding a list of anything.
 *
 * Stepped node first on redo and skin first on undo, because the weights name
 * the bone: a skin edit applied before the bone exists would write an index
 * into a tree that has no such node.
 */
struct NewPartEdit {
    NodeAddEdit node;
    SkinEdit skin;

    bool empty() const {
        return node.empty() && skin.empty();
    }
};

void Undo(wem::Document& document, const NewPartEdit& edit, u32 model);
void Redo(wem::Document& document, const NewPartEdit& edit, u32 model);
/// The tree half alone, for the journal's tree-only overload.
void Undo(wem::NodeTree& tree, const NewPartEdit& edit);
void Redo(wem::NodeTree& tree, const NewPartEdit& edit);

/// Make a Bone at @p pivot under @p parent, named `<parent>_PartNN`, and assign
/// @p picks to it rigid: §9.2's whole command, as one entry. The bone is made
/// through `AddNode`, with the pivot conformed, so it is the bone the Nodes
/// workspace's Create would have made (C25).
///
/// Empty when there is nothing selected, or when @p parent is not a node.
NewPartEdit NewPart(wem::Model& model, const SkinSelection& picks,
                    std::span<const wem::skinning::PointTable> points, u32 parent,
                    const Vector3f& pivot);

// ---- The saved setup (§13.4) -------------------------------------------------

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
    /// Set only when the list itself changed.
    std::optional<std::vector<wem::TestPose>> posesBefore;
    std::optional<std::vector<wem::TestPose>> posesAfter;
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

/**
 * @brief Quantize (§12.6): each selected point's weights become what the
 *        classic file holds for it.
 *
 * For a model that will only ever be classic. The table stops showing `→` on
 * those points, painting starts from what the game draws, and nothing hidden in
 * the float weights can surprise the next export.
 *
 * @p classic is `MdxConverter::writtenSkin` per mesh, read as `Wc3Classic`. It
 * is passed in rather than computed here because the host already keeps that
 * reading for the panel, and it costs 33 ms on a footman.
 *
 * It is idempotent: quantizing twice is one change, because the quantizer snaps
 * an equal split over `m` bones to those same `m`.
 */
SkinEdit QuantizeToClassic(wem::Model& model, const SkinSelection& picks,
                           std::span<const wem::skinning::PointTable> points,
                           std::span<const wem::WrittenSkin> classic);

/// Saving a test pose (§11.5): the base, and every hand-moved node's delta.
/// A pose of @p name that is already there is written over rather than
/// doubled, so Save As twice under one name is one pose.
///
/// One `SkinSetupEdit` over the pose LIST and every node, because the list is
/// parallel to each node's `poseDeltas` and adding one resizes all of them.
SkinSetupEdit SaveTestPose(wem::Model& model, const std::string& name, u32 clip, f32 timeMs,
                           std::span<const NodeDelta> deltas);
SkinSetupEdit RenameTestPose(wem::Model& model, u32 pose, const std::string& name);
SkinSetupEdit DeleteTestPose(wem::Model& model, u32 pose);
/// What recalling one gives the session. Recalling is not journalled (§11.1).
std::vector<NodeDelta> TestPoseDeltas(const wem::Model& model, u32 pose);

/// The nodes a setup edit touched: what the host re-reads after stepping one,
/// since a bone lock changes which commands are enabled.
std::vector<u32> NodesOf(const SkinSetupEdit& edit);

// ---- The commands (§6.3) -------------------------------------------------------

/// Every button of the Weights group, and the two locks. One enum rather than
/// one function per command because the ribbon, the panel and the brush all
/// ask the same two questions of them -- can this run, and run it -- and a
/// command added without an answer to both should not compile.
enum class SkinOp : u8 {
    Rigid,
    Set,
    Add,
    Scale,
    Remove,
    Normalize,
    Prune,
    Limit,
    Replace,
    Unify,
    Lock,   ///< A vertex lock over the selection (§6.2).
    Unlock,
};

/// Why a command is disabled, in the order it is asked. The panel prints the
/// reason rather than greying a button with no explanation.
enum class SkinRefusal : u8 {
    None,
    NoSelection, ///< Nothing picked.
    NoBone,      ///< The command needs a bone and none is primary.
    NotABone,    ///< The named node is a helper or an emitter (§6.4).
    NoTarget,    ///< Replace needs a second bone.
    SameBone,    ///< Replace a -> a.
    BoneLocked,  ///< The bone the command would write is locked.
    AllLocked,   ///< Every point in the selection is locked.
    NoChange,    ///< Nothing to do: Lock on locked points, Unlock on free ones.
};

struct SkinCommandCheck {
    SkinRefusal refusal = SkinRefusal::None;
    /// How many points the command would write. The tooltip names it, and a
    /// command with none is refused as `AllLocked` rather than run on nothing.
    u32 points = 0;

    bool ok() const {
        return refusal == SkinRefusal::None;
    }
};

/// The i18n key of @p refusal; empty for None.
const char* SkinRefusalKey(SkinRefusal refusal);

/// What a command is asked to do. The fields a command does not read are
/// ignored, so one struct serves the ribbon, the weight table and a brush dab.
struct SkinOpRequest {
    SkinOp op = SkinOp::Rigid;
    u32 bone = wem::kInvalidNode;   ///< Rigid, Set, Add, Scale, Remove, Replace's source.
    u32 target = wem::kInvalidNode; ///< Replace's destination.
    /// Set's value, Add's delta, Scale's factor, Prune's epsilon.
    f32 value = 0.0f;
    u32 width = 4; ///< Limit's lanes; `skinning::kToolInfluenceLimit`.
};

/// Whether @p request can run over @p picks, asked before anything is written.
SkinCommandCheck CanRunSkin(const wem::Model& model, const SkinSelection& picks,
                            std::span<const wem::skinning::PointTable> points,
                            const SkinOpRequest& request);

/// The BONE half of that check alone: the reasons that read the tree and not
/// the selection (§6.4, §6.2's bone lock). It costs nothing.
///
/// Split out because the weight table asks the question once per ROW per frame,
/// and the scope half walks every selected vertex of every mesh -- the same
/// answer, recomputed twenty times for twenty bones.
SkinRefusal CheckSkinBone(const wem::Model& model, const SkinOpRequest& request);

/// And the SCOPE half: how many points the command would write, over every
/// mesh. `0` is `AllLocked` for a weight command and `NoChange` for a lock.
u32 WritableSkinPoints(const wem::Model& model, const SkinSelection& picks,
                       std::span<const wem::skinning::PointTable> points,
                       const SkinOpRequest& request);

/// What running one left behind: the entry to journal, and the counts the
/// status line prints. A refused request writes nothing and returns an empty
/// edit, so a caller may run first and check the edit.
struct SkinRun {
    SkinEdit edit;
    SkinSetupEdit setup; ///< Lock and Unlock write this one instead.
    wem::skinning::SkinResult result;
};

/// Run @p request over @p picks, writing @p model live. The caller commits the
/// entry -- or does not, while a slider is still down.
SkinRun RunSkin(wem::Model& model, const SkinSelection& picks,
                std::span<const wem::skinning::PointTable> points,
                const SkinOpRequest& request);

/// Soften (§9.4): the selected band blended from bone A to bone B across it.
///
/// `A` is @p bone, the primary. `B` is found for the caller by `SoftenPartner`:
/// the bone that holds the most points wholly just outside the band, on the
/// other side of it. Both are refused when either cannot be found, because a
/// blend with one end is not a blend.
u32 SoftenPartner(const wem::Model& model, const SkinSelection& picks,
                  std::span<const wem::skinning::PointTable> points, u32 bone);
/// Write it: `t = smoothstep(0, 1, dA / (dA + dB))`, then `Set(A, 1 - t)` and
/// `Set(B, t)` on each point, with both distances measured over the welded
/// adjacency within the selection plus one ring.
SkinRun Soften(wem::Model& model, const SkinSelection& picks,
               std::span<const wem::skinning::PointTable> points, u32 boneA, u32 boneB);

/// The vertices a command over @p picks would write: every MEMBER of every
/// point in scope, not only the vertices that were clicked (§3.2). What a live
/// gesture -- a slider held down, a stroke -- captures once before its first
/// write, so the whole gesture is one entry.
SkinCapture CaptureSkinScope(const wem::Model& model, const SkinSelection& picks,
                             std::span<const wem::skinning::PointTable> points);

/// Write @p request without capturing and without journalling: what a slider
/// does while it is held. The caller pairs its own `CaptureSkinScope` with
/// `MakeSkinEdit` when the gesture ends. Lock and Unlock are not live and are
/// refused here -- they are a setup edit, which is one click.
wem::skinning::SkinResult WriteSkin(wem::Model& model, const SkinSelection& picks,
                                    std::span<const wem::skinning::PointTable> points,
                                    const SkinOpRequest& request);

/// Every bone some selected point names, ascending: what Flex moves and what
/// the stress test walks (§11.3). With nothing selected it is the whole model's
/// bones, because that is what "the selection" means everywhere else here.
std::vector<u32> BonesOfSelection(const wem::Model& model, const SkinSelection& picks);

/// The point ids of @p mesh's selected vertices, deduplicated and ascending:
/// the scope every operation takes. A vertex whose point the table does not
/// know is skipped rather than guessed at.
std::vector<u32> ScopeOf(const SkinSelection& picks, u32 mesh,
                         std::span<const wem::skinning::PointTable> points);

} // namespace whiteout::flakes::edit
