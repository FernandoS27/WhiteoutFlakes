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
#include "edit/skin_brush.h"
#include "edit/skin_motion.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/skin.h>
#include <whiteout/models/wem/skinning/generate.h>
#include <whiteout/models/wem/skinning/mirror.h>
#include <whiteout/models/wem/skinning/ops.h>
#include <whiteout/models/wem/skinning/points.h>
#include <whiteout/models/wem/skinning/setup.h>
#include <whiteout/models/wem/skinning/transfer.h>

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
        /// The mesh had no binding at all. The first write makes one for every
        /// vertex, and the way back is no binding, not one of empty vertices.
        bool unskinned = false;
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

/// The meshes @p edit rewrites, ascending and without repeats: the scope the
/// live skin re-sends (§11.6).
std::vector<u32> MeshesOf(const SkinEdit& edit);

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
    /// One pass of `skinning::Smooth` over the selection at `value` strength
    /// (0.5 when unset): the brush's Smooth as a command, reading the ring
    /// outside the selection and writing only inside it
    /// (EDIT_MODE_SKIN_UX_DESIGN.md §3.4).
    Smooth,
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

/// The Problems section's Fix (EDIT_MODE_SKIN_UX_DESIGN.md §7): the command
/// that clears @p kind, one `SkinProblem` bit, when it runs over the points
/// carrying it. Nothing for a kind no weight command clears. @p width is the
/// drawn profile's influence limit, which Over the limit is measured against.
std::optional<SkinOpRequest> SkinFixOf(u8 kind, u32 width);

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

// ---- Paint (§7.2) ---------------------------------------------------------

/// Record the vertices of @p dab's points that @p capture does not hold yet.
/// What every dab of a stroke does before it writes: the FIRST reading of a
/// point is the one the stroke started at, so fifty dabs over one shoulder are
/// still one entry with one before-image (§7.2).
void CaptureDab(SkinCapture& capture, const wem::Model& model, u32 mesh,
                std::span<const wem::skinning::PointTable> points, const BrushDab& dab);

/// One dab, written live (§7.1). @p mode is the brush's own list -- §6's
/// operations plus Select -- and @p request carries the bone and, for Set, the
/// target. The dab carries the scope and the per-point strength, which is
/// §6.1's `r` blended by the falloff.
///
/// The brush's modes are its own enum rather than `SkinOp` because two of them
/// are not commands: Smooth and Sharpen have no button in the Weights group,
/// and Select writes no weight at all. A dab of Select is a change to the
/// SELECTION, so it writes nothing here and returns nothing written.
///
/// Limit(4) runs after it when @p limit, so a stroke cannot leave a point with
/// more influences than the file or the GPU holds (§6.3).
wem::skinning::SkinResult WriteDab(wem::Model& model, u32 mesh,
                                   std::span<const wem::skinning::PointTable> points,
                                   const BrushDab& dab, BrushMode mode,
                                   const SkinOpRequest& request, bool limit);

/// Put @p capture back, vertex for vertex. Esc during a stroke and Esc after an
/// envelope preview both do exactly this, and neither is an entry (§7.2, §8.2).
void RestoreSkin(wem::Model& model, const SkinCapture& capture);

// ---- Copy and Paste (§7.4) ---------------------------------------------------

/// What Copy took: each copied point's influences and the position it was
/// copied from, so Paste Nearest can find the nearest one again.
struct SkinClipboard {
    std::vector<Vector3f> at;
    std::vector<std::vector<wem::geom::Influence>> weights;
    /// The copied model's node names, by index. A paste resolves every bone by
    /// its NAME: a node index means another bone after a removal, and another
    /// model's bone in another document, while a name means the same joint.
    std::vector<std::string> names;

    bool empty() const {
        return weights.empty();
    }
};

/// Copy (§7.4): the primary point's influences, or -- with @p wholeSelection --
/// every selected point's, each with its rest position.
SkinClipboard CopySkin(const wem::Model& model, const SkinSelection& picks,
                       std::span<const wem::skinning::PointTable> points, bool wholeSelection);

/// Paste: the first copied set goes to every selected point, replacing the
/// unlocked share as Rigid does for one bone.
SkinRun PasteSkin(wem::Model& model, const SkinSelection& picks,
                  std::span<const wem::skinning::PointTable> points,
                  const SkinClipboard& clipboard);

/// Paste Nearest: each selected point takes the influences of the nearest
/// copied point, by the position the copy kept (§7.4).
SkinRun PasteNearestSkin(wem::Model& model, const SkinSelection& picks,
                         std::span<const wem::skinning::PointTable> points,
                         const SkinClipboard& clipboard);

// ---- Mirror (§7.5) --------------------------------------------------------

/// How a mirror was asked for. None of it is saved: the axis and the direction
/// are the command's arguments (§7.5), and only a bone OVERRIDE is document.
struct MirrorRequest {
    wem::skinning::MirrorAxis axis = wem::skinning::MirrorAxis::Y;
    /// Write the negative side from the positive one, or the reverse.
    bool positive = true;
    /// Fall back to the ring walk for the points the position map missed.
    bool topology = true;
};

/// What a mirror did, beside the weights: the points it could not place, which
/// the caller selects so the user sees exactly which ones (§7.5).
struct MirrorRun {
    SkinRun run;
    u32 unmapped = 0;
    /// Per mesh, the vertices of those points. As long as the model's mesh list.
    std::vector<std::vector<u32>> unmappedVertices;
};

/// Mirror the selection (§7.5), or the whole model with nothing selected. A
/// point on the plane gets the symmetric average, a point on the destination
/// side is written from its mirror, and a point on the source side is left.
MirrorRun MirrorSkin(wem::Model& model, const SkinSelection& picks,
                     std::span<const wem::skinning::PointTable> points,
                     const MirrorRequest& request);

/// Mirror with the selection as the SOURCE (EDIT_MODE_SKIN_UX_DESIGN.md §5.5):
/// select the arm that was fixed, press Mirror, and the other arm is written
/// from it, whatever @p request's direction says. A selection that lies on one
/// side of the plane is the source; one that straddles it, lies on it, or is
/// empty is `MirrorSkin` exactly as asked. Selected points with no mirror are
/// reported as unmapped, as MirrorSkin reports its own.
MirrorRun MirrorFromSelection(wem::Model& model, const SkinSelection& picks,
                              std::span<const wem::skinning::PointTable> points,
                              const MirrorRequest& request);

/// Save or clear a bone's mirror override (§7.5): one `SkinSetupEdit`, because
/// `Node::skin.mirror` is the document and follows a removal or a reorder.
SkinSetupEdit SetMirrorOverride(wem::Model& model, u32 bone, u32 other);

// ---- Transfer and To LODs (§7.6) --------------------------------------------

/// What a transfer did: the entry, and the points that found nothing in reach.
struct TransferRun {
    SkinRun run;
    u32 transferred = 0;
    u32 unreached = 0;
};

/// Transfer (§7.6): the selected points take the weights of the nearest surface
/// of @p sources. With nothing selected it is every point of every mesh that is
/// not itself a source.
TransferRun TransferSkin(wem::Model& model, const SkinSelection& picks,
                         std::span<const wem::skinning::PointTable> points,
                         std::span<const u32> sources, f32 maxDistance);

/// The meshes Transfer offers by default: every mesh outside the selection
/// (§7.6). A document holds no level of detail but LOD 0
/// (EDIT_MODE_MODELLING_DESIGN.md §8.1), so none is filtered out as one.
std::vector<u32> DefaultTransferSources(const wem::Model& model, const SkinSelection& picks);

// ---- Asking before destroying (EDIT_MODE_SKIN_UX_DESIGN.md §9) -----------------

/// The commands that can rewrite weights the user did not point at. Every
/// other command refuses without a selection, so it only ever writes what was
/// selected, and a brush or an envelope shows its change before it commits.
enum class SkinAskCommand : u8 {
    Auto,          ///< A generator with nothing selected: every point of every mesh.
    MirrorModel,   ///< Mirror with nothing selected: one half written from the other.
    TransferModel, ///< Transfer with nothing selected: every mesh that is not a source.
    Quantize,      ///< The selection's classic groups, in a document that also carries Reforged.
    Count,
};

/// Whether to ask, and the numbers the question states.
struct SkinAsk {
    bool ask = false;
    u32 points = 0; ///< The points the command would rewrite.
    u32 meshes = 0; ///< The meshes they are in.
};

/// §9's rule: ask when the command would rewrite weights on points the user did
/// not point at, and some of those points carry weights now — so a first skin
/// on a bare model never asks. No dry run: the scope is counted, and searched
/// for one influence.
///
/// @p mirror decides the half Mirror writes; @p sources are Transfer's source
/// meshes, which it never writes; @p alsoReforged is whether the document
/// carries Reforged beside Classic, which is what makes Quantize reach a file
/// that is not on screen.
SkinAsk SkinAskOf(SkinAskCommand command, const wem::Model& model, const SkinSelection& picks,
                  std::span<const wem::skinning::PointTable> points, const MirrorRequest& mirror,
                  std::span<const u32> sources, bool alsoReforged);

// ---- Envelopes (§8.2) ------------------------------------------------------

/// The envelope @p bone HAS: its saved one, or the Organic measure when it has
/// none (§8.2). What the handles stand on and what the panel's fields show.
///
/// Measured on the mesh holding the primary point, or on the first mesh with
/// any: an envelope is one record shared by every mesh, so the default has to
/// be measured on one of them, and the one the user is pointing at is the one
/// they are looking at. The moment a handle moves, the saved value is what
/// every mesh reads.
wem::Envelope EnvelopeOf(const wem::Model& model,
                         std::span<const wem::skinning::PointTable> points,
                         const SkinSelection& picks, u32 bone);

/// What @p preset measures for @p bone, whatever is saved: what a preset button
/// applies (§8.2).
wem::Envelope MeasuredEnvelope(const wem::Model& model,
                               std::span<const wem::skinning::PointTable> points,
                               const SkinSelection& picks, u32 bone,
                               wem::skinning::EnvelopePreset preset);

/// Save @p envelope on @p bone, or clear it. One `SkinSetupEdit` per release
/// (§8.2): the envelope is the recipe, and Apply is what writes weights from it.
SkinSetupEdit SaveEnvelope(wem::Model& model, u32 bone, const wem::Envelope& envelope);
SkinSetupEdit ClearEnvelope(wem::Model& model, u32 bone);

/// Write the weights @p bones' envelopes give (§8.2), over the selection or the
/// whole model. @p bones empty is every unlocked bone.
///
/// The live preview and Apply are the same write: the preview is this call with
/// no entry kept, and Apply is this call journalled (§13.1).
SkinRun ApplyEnvelopes(wem::Model& model, const SkinSelection& picks,
                       std::span<const wem::skinning::PointTable> points,
                       std::span<const u32> bones);

// ---- Rigid per Island (§8.3) ---------------------------------------------

/// What Rigid per Island wrote: the entry, and the counts its line shows.
struct RigidIslandRun {
    SkinRun run;
    u32 islands = 0;
    u32 unreached = 0;
};

/// Each island of the selection's meshes, or of every mesh with nothing
/// selected, wholly to one bone -- or each point to its own nearest bone with
/// @p splitIslands. A generator captures whole bindings (§8.1): it touches
/// most of a mesh anyway. The caller commits `run.edit`.
RigidIslandRun RunRigidPerIsland(wem::Model& model, const SkinSelection& picks,
                                 std::span<const wem::skinning::PointTable> points, bool splitIslands);

// ---- Heat and Geodesic (§8.4-8.5) ----------------------------------------

/// The generators that take seconds and so run as a task (§8.1).
enum class SkinGenerator : u8 {
    Heat,
    Geodesic,
};

/**
 * @brief A heavy run, from the host thread to the task's and back (§8.1).
 *
 * `PrepareSkinGenerate` COPIES what the solve reads -- the meshes, their point
 * tables and the skeleton -- so the solve never touches the document: the host
 * keeps drawing it, rebuilding it and posing it while the task runs.
 * `SolveSkinGenerate` fills `run` on the task thread. `FinishSkinGenerate`
 * writes it back on the host thread as one whole-binding entry, and only when
 * the document is still at the revision the job was taken at.
 */
struct SkinGenerateJob {
    SkinGenerator method = SkinGenerator::Heat;
    std::vector<u32> meshes;                          ///< Model mesh indices, ascending.
    std::vector<wem::Mesh> snapshot;                  ///< Parallel to `meshes`.
    std::vector<wem::skinning::PointTable> points;    ///< Parallel to `meshes`.
    std::vector<std::vector<u32>> scopes;             ///< Parallel; empty is every point.
    wem::NodeTree nodes;
    wem::skinning::GenerateOptions options;
    u32 revision = 0; ///< The session's revision when the job was taken.

    wem::skinning::GeneratedRun run; ///< What the solve decided.
    f64 seconds = 0.0;               ///< How long the solve took.

    bool empty() const {
        return meshes.empty();
    }
};

/// Take a job over the selection, or over every point of every mesh with
/// nothing selected (§8.1). Empty when there is nothing to generate.
SkinGenerateJob PrepareSkinGenerate(const wem::Model& model, const SkinSelection& picks,
                                    std::span<const wem::skinning::PointTable> points,
                                    SkinGenerator method, u32 revision);

/// The solve. Reads only @p job, so it may run on any thread.
void SolveSkinGenerate(SkinGenerateJob& job, const wem::skinning::GenerateControl& control);

/// What a finished job wrote: the entry, and the counts the result line shows.
struct SkinGenerateRun {
    SkinRun run;
    u32 islands = 0;
    u32 unreached = 0;
    bool stale = false; ///< The document moved on while it ran; nothing written.
};

/// Write what @p job decided into @p model: one whole-binding `SkinEdit` over
/// every mesh it wrote (§8.1). Nothing when the run was stopped, or when
/// @p revision is not the one the job was taken at -- the weights were solved
/// for a document that is no longer there.
SkinGenerateRun FinishSkinGenerate(wem::Model& model,
                                   std::span<const wem::skinning::PointTable> points,
                                   const SkinGenerateJob& job, u32 revision);

} // namespace whiteout::flakes::edit
