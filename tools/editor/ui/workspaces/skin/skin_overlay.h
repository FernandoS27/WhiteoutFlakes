#pragma once

// ============================================================================
// The Skin workspace's view half (EDIT_MODE_SKIN_DESIGN.md §3, §4): the posed
// pick under the pointer, click, marquee and lasso, and the two things it hands
// the renderer every frame — the element states and the weight view.
//
// It draws almost nothing of its own: a weight picture is renderer state
// (`RenderService::SetWeightView`), so it shows in every geometry mode and
// costs a constant. Only the hover is the host's, as a screen-space dot, since
// pushing hover through the element states would repack a buffer on every
// pointer move (§4.3, §4.5).
//
// Built last in the frame, after the node overlay, so every panel has claimed
// the mouse before it hit-tests, and so the Pose tool's overrides land after
// the rig has been drawn (C23).
// ============================================================================

#include "camera_project.h"
#include "edit/anim_sample.h"
#include "edit/shift_path.h"
#include "edit/skin_edits.h"
#include "edit/skin_path.h"
#include "edit/skin_pick.h"
#include "edit/skin_state.h"
#include "edit/skin_view.h"
#include "whiteout/flakes/types.h"

#include <imgui.h>

#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;

class NodeOverlay;
struct UiContext;

namespace edit {
class EditSession;
struct EnvelopePreview;
}

class SkinOverlay {
public:
    /// @p nodes draws the rig here, and so is who knows which bone the pointer
    /// is on.
    SkinOverlay(UiContext& ctx, NodeOverlay& nodes);

    void Build();

    /// §2.6: the left button is the workspace's while the pointer is over the
    /// view and not taken by a panel or Alt.
    bool WantsMouse() const {
        return wantsMouse_;
    }

    /// What the panel prints, computed once for both (§5).
    const edit::SkinFrameState& Frame() const {
        return frame_;
    }
    /// The shots choose their bone and their problem BEFORE the first frame, so
    /// they ask for the derived state rather than waiting for `Build` to make
    /// it. Does nothing outside the workspace.
    void RefreshForShot();

    // ---- The Selection group and its keys (§2.4, §3.3) ----
    void SelectAll();
    void SelectNone();
    void SelectInvert();
    /// Ctrl+PgUp and Ctrl+PgDn: one ring of the welded adjacency, across seams.
    void Grow();
    /// The loops, or the rings, through every edge both of whose points are
    /// selected, added to the selection.
    void SelectLoops(bool ring);
    void Shrink();
    /// Every point of every island the selection touches (UX §3.3).
    void GrowToIslands();
    /// Show @p node's heat in the Bone view for this frame only, in place of
    /// the primary bone's: what a bone row the pointer rests on does (UX §6.2).
    void PreviewBone(u32 node) {
        previewBone_ = node;
    }
    /// Mirror ▾'s "show them": the bone list filtered to the bones with no
    /// mirror twin, until it is turned off (UX §6.5).
    void ShowUnpairedBones(bool on) {
        showUnpaired_ = on;
    }
    bool ShowingUnpairedBones() const {
        return showUnpaired_;
    }
    /// A Problems kind's Fix (UX §7): the command that cures it, over exactly
    /// the points it flags, as one entry, which are left selected so the
    /// result is on screen. Limit for over the limit, Normalize for
    /// unnormalised, Unify for a seam whose members disagree.
    void FixProblem(u8 kind);
    /// Whether @p kind has a Fix at all.
    static bool ProblemFixable(u8 kind);
    /// Every point whose primary-bone weight is above the view's threshold.
    void SelectByBone();
    /// I: the dominant bone of the point under the pointer becomes the primary.
    void Eyedropper();
    /// What is under @p at, cast now whatever the tool is up: the bone marker
    /// there, and the point's influences, each bone at its heaviest over the
    /// point's members. What I and the wheel's Bones Here read (UX §4.3).
    struct Under {
        u32 marker = ::whiteout::models::wem::kInvalidNode;
        std::vector<wem::geom::Influence> influences;
    };
    Under UnderPointer(ImVec2 at) const;
    /// The Skin wheel's claim on this frame: an open ring, and the click that
    /// dismisses it, reach nothing behind it. The wheel is built after the
    /// overlay, so it asks for the frame after.
    void BlockForFrame() {
        blockFrame_ = true;
    }
    /// Select the points a Problems kind flags (§5.4), over every mesh.
    void SelectProblem(u8 kinds);
    /// Select one mesh's vertices outright — what the panel's list rows and the
    /// shot hook use.
    void SelectVertices(u32 mesh, const std::vector<u32>& vertices);

    // ---- The Weights group (§6.3) ----

    /// Whether @p request can run over the selection as it stands, and why not.
    /// What the ribbon asks to enable a button and what the tooltip prints.
    edit::SkinCommandCheck CanRun(const edit::SkinOpRequest& request) const;
    /// The bone half alone, for a caller asking about many bones in one frame:
    /// the weight table, which has a row per bone and one selection (§5.3).
    edit::SkinRefusal CanRunOnBone(const edit::SkinOpRequest& request) const;
    /// Run @p request, journal it as one entry, and show it before the rebuild.
    /// Does nothing when `CanRun` refuses, so a caller may simply call it.
    void RunCommand(const edit::SkinOpRequest& request);
    /// The last weight command again, on what is selected now: Rigid, Smooth and
    /// the rest, Soften, Mirror and the two pastes. One that worked on the
    /// primary bone works on the bone that is primary now.
    void RunLast();
    /// Rigid per Island over the selection, or the whole model with none
    /// (§8.3). One entry, and the result line the status bar prints.
    void RigidPerIsland(bool splitIslands);
    /// The Auto menu's Envelopes: the envelope weights over the selection, or
    /// the whole model with none. Asked first as every generator is (UX §9),
    /// where the Envelopes tool's own Apply is not: its change is on screen.
    void GenerateEnvelopes();

    // ---- Asking before destroying (UX §9) ----

    /// For the shots whose subject is not the question: as if every "Don't
    /// ask again" had been ticked.
    void SilenceAsksForShot() {
        askSilenced_.fill(true);
    }

    // ---- Heat and Geodesic (§8.4-8.5) ----

    /// Start @p method over the selection, or the whole model with none, as a
    /// cancellable task behind the progress modal (§8.1). The solve reads a
    /// copy; what it decided is written as ONE entry when it finishes, and
    /// nothing is written when it is cancelled or the document moved under it.
    void Generate(edit::SkinGenerator method);
    /// A run is out: the menu does not start a second.
    bool Generating() const {
        return generating_;
    }
    /// How the last heavy run ended, for the result line (§8.1).
    struct GenerateStatus {
        enum class Outcome : u8 { None, Written, Cancelled, Stale, Failed };
        Outcome outcome = Outcome::None;
        edit::SkinGenerator method = edit::SkinGenerator::Heat;
        u32 islands = 0;
        u32 unreached = 0;
        f64 seconds = 0.0;
    };
    const GenerateStatus& LastGenerate() const {
        return generateStatus_;
    }

    // ---- New Part (§9.2) and Soften (§9.4) ----

    /// Arm New Part: the NEXT click on the mesh sets the hinge, and Esc
    /// cancels. A bone with no pivot is a bone in the wrong place, so the
    /// command asks for the one thing it cannot guess.
    void ArmNewPart();
    void CancelNewPart();
    bool NewPartArmed() const {
        return newPart_;
    }
    // ---- The classic file (§12.6) ----

    /// Whether §12.6's tools are offered: the document carries `Wc3Classic`,
    /// so there is a classic file to check (C28).
    bool ClassicOffered() const;
    /// Set every selected point's pin: @p k bones, or 0 for Automatic. One
    /// `SkinSetupEdit` over the `classicBones` layer, which names no node and
    /// so never goes stale (§12.6).
    void SetClassicPin(u16 k);
    /// The group @p k would give the primary point, named: what the combo's
    /// entries preview. Empty when there is no primary point.
    std::string ClassicPinPreview(u16 k) const;
    /// Quantize: each selected point's weights become its classic group's equal
    /// split, so the document says exactly what the classic file holds. One
    /// `SkinEdit`.
    void Quantize();
    /// Select what the Classic section counts (§12.6).
    enum class ClassicSet : u8 { Merged, Pinned, Tolerance };
    void SelectClassic(ClassicSet which, f32 tolerance);

    /// The bone Soften would blend the band's far end to, or `kInvalidNode`
    /// when there is none: what disables the button and what its tooltip names.
    u32 SoftenPartner() const;
    /// Blend the selected band from the primary bone to that one. One entry.
    void SoftenJoint();

    /// The weight table's slider (§5.3), as Node's forms do it: the gesture
    /// captures once, every frame of the drag writes the document and shows it,
    /// and the release commits ONE entry. Beginning a gesture that is already
    /// open does nothing, so a widget may call it on both activation and change.
    /// The bone list's lock (§5.2, §6.2): no operation changes that bone's
    /// weight on any point. One `SkinSetupEdit`, because it is the document.
    void ToggleBoneLock(u32 node);
    /// Lock or unlock every bone of @p nodes as ONE entry: Lock all, Unlock
    /// all and a row's Lock all others (UX §6.1, §6.2).
    void SetBonesLocked(const std::vector<u32>& nodes, bool locked);
    void BeginWeightGesture();
    void WriteWeight(u32 bone, f32 value);
    void EndWeightGesture();
    bool WeightGestureOpen() const {
        return weightGesture_;
    }
    /// The bone the open gesture is dragging, or `kInvalidNode`. Its row stays
    /// in the table while the gesture is open: a drag to 0 empties the bone,
    /// and a row that vanished under the pointer would never report its release.
    u32 WeightGestureBone() const {
        return weightGesture_ ? weightBone_ : ::whiteout::models::wem::kInvalidNode;
    }

    /// End the field gestures this workspace holds uncommitted before the
    /// journal steps. The envelope preview is the session's own gesture, which
    /// the step cancels.
    void SettleLive();

    /// The colour the weight views give @p node: the renderer's slot table is
    /// coloured by ITS node numbering, so the panel's swatches must be too.
    u32 WeightColourOf(u32 node) const;

    /// What the last command reported, for the status line (§5.4).
    const wem::skinning::SkinResult& LastResult() const {
        return lastResult_;
    }
    /// And which command it was, so the line can name it.
    edit::SkinOp LastOp() const {
        return lastOp_;
    }

    // ---- Saved selections (§3.7) ----

    /// Every set the model carries, by name, sorted. Read from the meshes'
    /// `selection.` layers, so it is the document that holds the list.
    std::vector<std::string> SelectionSets() const;
    /// Replace, add to, or take away from the selection.
    enum class SetAction : u8 { Replace, Add, Subtract };
    void RecallSet(const std::string& name, SetAction action);
    /// Write the selection under @p name, over the set if it is there already.
    /// One `SkinSetupEdit`, over every mesh the set touches or used to.
    void SaveSet(const std::string& name);
    void RenameSet(const std::string& from, const std::string& to);
    void DeleteSet(const std::string& name);

    // ---- The view commands (§2.4) ----
    /// H: the selection's meshes join the view's hidden set.
    void HideSelected();
    /// Shift+H: every other mesh's geosets do.
    void IsolateSelected();
    /// Ctrl+H: the hidden set empties.
    void ShowAll();
    /// Z: the orbit target to the selection's posed bounds; the whole model with
    /// nothing selected.
    void FrameSelection();

    // ---- The pose (§11.2) ----

    /// Test Pose on or off: what the strip's switch, the Pose tool and its key
    /// do. Off stops a stress run, puts the Pose tool down and stands the
    /// model at rest, keeping the pose for the next time. An undo step, as
    /// every hand move in it is (`edit::TestPoseState`).
    void SetTestPose(bool on);
    bool TestPose() const;
    /// Reset: every bone moved by hand goes back to the base pose. Never the
    /// document's -- a hand pose is not in it (§11.1) -- and undone all the same.
    void ResetPose();
    /// Whether any bone is moved by hand: what makes the strip say Test Pose.
    bool Posed() const;
    /// The posed frame of every node, as the gizmo and the markers stand on it.
    /// Rebuilt with the pose, not per frame.
    const edit::NodePose& PosedNodes() const {
        return nodePose_;
    }

    // ---- Flex and the stress test (§11.3) ----

    /// The stress test: Flex over every bone the selection names, one at a
    /// time, with the Stretch view up. Starting one clears the last run's rows.
    void StartStress();
    /// Stop it where it is, keeping what it has found.
    void StopStress();
    /// Pose the model at the moment row @p row found, and select the faces it
    /// found there. What a click on a row does (§11.3).
    void RecallStressRow(usize row);
    /// Save the strip's Flex as the primary bone's joint, or clear it (§9.3).
    /// Both are one `SkinSetupEdit`.
    void SaveJoint();
    void ClearJoint();

    // ---- Saved test poses (§11.5) ----

    /// Recall a saved pose: its base and every node's delta become the
    /// session's pose. It writes nothing (§11.1).
    void RecallPose(u32 pose);
    /// Save the pose as it stands under @p name, over one of that name if it is
    /// there. One `SkinSetupEdit` over the pose list and every node.
    void SavePose(const std::string& name);
    void RenamePose(u32 pose, const std::string& name);
    void DeletePose(u32 pose);

    /// Frame the model once the cast exists. The shots ask before the first
    /// frame, and `FrameSelection` reads posed positions that `Build` makes.
    void FrameOnNextBuild() {
        frameWanted_ = true;
    }

    // ---- Paint (§7) ----

    /// Whether a stroke is down. The panel greys what a stroke must not change
    /// under it, and Esc knows there is something to cancel.
    bool Painting() const {
        return stroke_;
    }
    /// Esc during a stroke: the captures go back and nothing is committed
    /// (§7.2).
    void CancelStroke();
    /// F and Shift+F (UX §10): the brush's radius, or its strength, follows
    /// the pointer's distance from where the key was pressed, a click sets it,
    /// and Esc or a right click puts it back. Blender's radial control. Only
    /// while a brush is up: Paint, or the Select tool's Brush shape.
    void BeginRadial(bool strength);
    bool RadialActive() const {
        return radial_ != 0;
    }

    // ---- Copy, Paste, Mirror and Transfer (§7.4-7.6) ----

    /// Copy (§7.4): every selected point, the PRIMARY first. One clipboard
    /// serves both pastes -- Paste writes the primary's set to everything, and
    /// Paste Nearest chooses from the rest by position.
    void CopyWeights();
    bool HasClipboard() const {
        return !clipboard_.empty();
    }
    /// Paste, and Paste Nearest. One entry each.
    void PasteWeights();
    void PasteNearestWeights();

    /// Mirror the selection, or the whole model with none (§7.5). One entry,
    /// and the points it could not place end up selected.
    void MirrorWeights();
    /// Select ▸ Mirror (§3.3): the selection's own mirror, through the same map.
    void SelectMirror();
    /// The bone map the Mirror section lists, built on the session's axis.
    std::vector<wem::skinning::BoneMirror> BoneMirrors() const;
    /// Save a row's override, or clear it with `kInvalidNode` (§7.5). One
    /// `SkinSetupEdit`, because it is the document.
    void SetMirrorOverride(u32 bone, u32 other);

    /// What the last Mirror could not place (§7.5), and what the last Transfer
    /// moved and could not reach (§7.6): the line each section prints under its
    /// button. A count rather than a list, because the points themselves are
    /// already selected.
    u32 LastUnmapped() const {
        return lastUnmapped_;
    }
    u32 LastTransferred() const {
        return lastTransferred_;
    }
    u32 LastUnreached() const {
        return lastUnreached_;
    }

    /// Transfer from @p sources into the selection (§7.6). One entry.
    void TransferWeights(std::span<const u32> sources);

    // ---- Envelopes (§8.2) ----

    /// The primary bone's envelope, saved or measured: what the handles stand
    /// on and what the panel's fields show.
    wem::Envelope PrimaryEnvelope() const;
    /// Save the primary bone's envelope: one `SkinSetupEdit`, and the preview
    /// weights follow it (§8.2).
    void SetEnvelope(const wem::Envelope& envelope);
    /// A preset, measured on the model and saved (§8.2).
    void ApplyEnvelopePreset(wem::skinning::EnvelopePreset preset);
    /// Forget the primary bone's saved envelope: it goes back to the default.
    void ClearEnvelope();
    /// Apply: the preview weights become an entry (§8.2).
    void ApplyEnvelopeWeights();
    /// Esc, or a change of primary bone: the preview weights go back and the
    /// saved envelope stays.
    void CancelEnvelopePreview();
    bool EnvelopePreviewing() const;
    /// A radius field of the panel, as the weight slider is done: the gesture
    /// captures once, every frame of the drag writes the envelope and its
    /// preview, and letting go commits ONE `SkinSetupEdit`. Beginning one that
    /// is open does nothing.
    void BeginEnvelopeEdit();
    void WriteEnvelope(const wem::Envelope& envelope);
    void EndEnvelopeEdit();

    /// The harness has no pointer: hold this point as hovered (§14's shots).
    void HoverForShot(u32 mesh, u32 point) {
        shotMesh_ = mesh;
        shotPoint_ = point;
    }

private:
    /// Put UX §9's question up for @p command, keeping @p run for a yes, and
    /// answer true: the caller must stop. False when it need not be asked --
    /// nothing the user did not point at would be rewritten, or they said not
    /// to ask again -- and the caller simply runs. @p methodKey names the
    /// generator in Auto's question; @p sources are Transfer's.
    bool AskFirst(edit::SkinAskCommand command, const char* methodKey, std::span<const u32> sources,
                  std::function<void()> run);
    /// The question itself, every frame while it is up: modal, centred, Enter
    /// confirms and Esc cancels.
    void BuildAsk();
    /// The frame's pickable set, the cast and the derived state.
    bool Prepare(edit::EditSession& session);
    void Interact(edit::EditSession& session, bool blocked);
    void Publish(bool shown);
    /// The weight view alone: a constant and a table, cheap enough to re-state
    /// every frame, unlike the element states above it.
    void PublishView(const edit::EditSession& session, u32 handle);
    void DrawHover();
    /// What a click would take, again when the pointer, the keys, the pick
    /// mode, the selection or the view moved.
    void RefreshHover(const edit::EditSession& session);
    /// The way a Shift-click takes to @p hit from the selection, at Point; none
    /// under other keys and modes.
    std::vector<u32> WayTo(const edit::EditSession& session, const edit::SkinHit& hit) const;
    /// The + or - beside the pointer while Shift or Ctrl is held in the Select
    /// tool: what the next click or drag will do (UX §5.1).
    void DrawSelectBadge(bool blocked) const;
    /// One line in the view's bottom-left corner: what the mouse does with
    /// @p tool (UX §10).
    void DrawToolHint(edit::SkinTool tool);
    std::function<void()> last_; ///< What @ref RunLast runs.
    /// Says @p key at the view's foot, by the hint, until the model, the
    /// selection or the bone changes: why a command wrote nothing.
    void Say(const char* key);
    /// The same for a command that ran: silent when it wrote all it was asked,
    /// @p wrote whether it wrote anything.
    void SayResult(bool wrote);
    /// What a notice was said of; it goes when this moves.
    u64 NoticeKey() const;
    /// The camera's eye in document space, for the visibility test.
    Vector3f EyeInDocument() const;
    /// The way an orthographic camera looks, in document space, or zero: then
    /// a sight line runs along it and not to the eye.
    Vector3f SightInDocument() const;
    /// The renderer hierarchy node a DOCUMENT node is, through the drawn file
    /// (§4.1). -1 for a node the file does not write, or one renumbered since
    /// the build — the weight view then shows no bone, which is the truth.
    i32 RendererNodeOf(u32 node) const;
    /// Send @p meshes' written skin to the actor, so the change shows before the
    /// rebuild (§11.6). A refusal leaves that geoset to the rebuild.
    void SendLiveSkin(std::span<const u32> meshes);
    /// The meshes a `SkinEdit` touched, ascending.
    static std::vector<u32> MeshesOf(const edit::SkinEdit& edit);
    /// Send the live skin for what an undo or a redo just stepped (§11.6).
    /// Called once per frame: the journal is reached from the ribbon and from
    /// Ctrl+Z alike, and neither is a place that knows about the renderer.
    void FollowJournal(const edit::EditSession& session);
    /// The pose the cast, the gizmo and the overrides all read (§11.2).
    /// Rebuilt only when the strip, the hand moves or the written skin moved:
    /// it is a matrix per node and an influence list per vertex, and an
    /// animation playing moves the strip every frame.
    void RefreshPose(edit::EditSession& session);
    /// Per mesh, the vertices a command selects (By Bone, a Problems count, a
    /// classic count), into the selection by UX §5.1's rule for a command.
    void ApplyFound(edit::EditSession& session, const std::vector<std::vector<u32>>& found);
    /// The Pose tool (§11.2): the gizmo on the primary bone, and a click that
    /// makes another bone primary. Returns whether it took the mouse.
    bool RunPoseTool(edit::EditSession& session, bool blocked);
    /// Alt aims at a bone, whatever the tool: the one under the pointer is lit
    /// and named, and a click makes it the primary, as Blender's weight paint
    /// picks one. A drag is still the camera's pan.
    void RunBonePick(edit::EditSession& session, bool blocked);
    /// The Bone marker within a marker's reach of @p at, nearest first, or
    /// kInvalidNode: what a Pose click picks and Bones Here offers first.
    u32 MarkerAt(const wem::NodeTree& tree, ImVec2 at) const;
    /// The brush (§7.2): the ring under the pointer, a dab every 25 % of the
    /// radius along the path, and one entry on release.
    /// @p selecting is the Select tool's Brush shape (UX §5.2): the same ring
    /// and walk, catching points for the selection rather than writing weights.
    bool RunPaintTool(edit::EditSession& session, bool blocked, bool selecting = false);
    /// One dab at @p hit, if the pointer has moved far enough since the last.
    void DabAtHit(edit::EditSession& session, const edit::SkinHit& hit, bool ctrl, bool shift);
    /// The brush's mode this frame: Ctrl subtracts and Shift smooths while
    /// held, whatever the mode (§7.2).
    static edit::BrushMode ModeNow(const edit::BrushState& brush, bool ctrl, bool shift);
    /// The stroke's release: one `SkinEdit`, or the selection Select painted.
    void EndStroke(edit::EditSession& session);
    /// Paste and Paste Nearest, which differ only in which copied set a point
    /// is given.
    void PasteOnto(bool nearest);
    /// The posed normals of @p mesh, for Front faces only. Rebuilt with the
    /// cast rather than per dab: a stroke is fifty dabs over one mesh.
    std::span<const Vector3f> BrushNormals(u32 mesh);
    /// The Envelopes tool (§8.2): the primary bone's capsule in the scene, its
    /// four handles, and the live preview a drag writes.
    bool RunEnvelopeTool(edit::EditSession& session, bool blocked);
    /// Draw the capsule's inner and outer outlines through the scene overlay,
    /// and answer where the four handles are on screen.
    struct EnvelopeHandles {
        ImVec2 at[4]{};
        bool shown[4]{};
    };
    EnvelopeHandles DrawEnvelope(const edit::EditSession& session, u32 bone,
                                 const wem::Envelope& envelope);
    /// Write the envelope weights live (`edit::WriteEnvelopePreview`).
    void PreviewEnvelopes(edit::EditSession& session);
    /// `edit::CommitEnvelope`, and the preview it wrote again shown.
    void CommitEnvelope(edit::EditSession& session, edit::SkinSetupEdit setup);
    /// The preview over, its weights an entry when @p keep and put back
    /// otherwise, in the document it is in.
    void EndEnvelopePreview(bool keep);
    /// The preview's counts and weights, on the panel and on the model.
    void ShowEnvelopePreview(const edit::EditSession& session);
    /// Flex, or the stress test, writing this frame's deltas (§11.3). Before
    /// the pose is rebuilt, since it is what the pose is of.
    void TickPoseMotion(edit::EditSession& session);
    /// One sample of the stress test's measurement, off the cast the pick
    /// already keeps posed — the same `sqrt(posed / rest) - 1` the Stretch view
    /// draws, so the list and the picture agree.
    void SampleStress(edit::EditSession& session);
    /// The Across axis for @p bone, in the model's space: perpendicular to its
    /// segment and to the view (§11.3).
    Vector3f AcrossAxis(const wem::NodeTree& tree, u32 bone) const;

    UiContext& ctx_;
    NodeOverlay& nodes_;
    tools::CameraProjection camera_;
    Matrix44f toRender_ = Matrix44f::identity();
    edit::SkinCast cast_;
    edit::SkinFrameState frame_;
    edit::SkinPose pose_;
    std::vector<u8> pickable_;
    /// The hovered point, and the mesh it is in.
    u32 hoverMesh_ = ~0u;
    u32 hoverPoint_ = ~0u;
    /// The cast's whole answer, and what a click there would take: the way at
    /// Point, else the shape and its outline from where the view stands.
    edit::SkinHit hover_;
    u64 hoverKey_ = 0;
    std::vector<u32> hoverWay_;
    edit::SkinShape hoverShape_;
    std::vector<std::array<Vector3f, 2>> hoverOutline_;
    u64 outlineKey_ = 0;
    edit::ShiftPath shiftPath_;
    u32 shotMesh_ = ~0u;
    u32 shotPoint_ = ~0u;
    bool frameWanted_ = false;
    // The cast is repeated only when the pointer or the document moved.
    ImVec2 castAt_{-1.0f, -1.0f};
    u32 castGeneration_ = ~0u;
    u32 castNumbering_ = ~0u;
    bool pressing_ = false;
    bool marquee_ = false;
    bool lasso_ = false;
    /// The press was the second of a double-click: its release picks the island.
    bool pressDouble_ = false;
    ImVec2 pressAt_{0.0f, 0.0f};
    std::vector<ImVec2> trail_; ///< The lasso's polygon, in pixels.
    bool wantsMouse_ = false;
    /// BlockForFrame's request, taken by the next Build.
    bool blockFrame_ = false;
    /// How many times the on-screen map has been refilled under us: the derived
    /// state is rebuilt with it.
    u32 mapRevision_ = 0;
    /// The session's `StepSerial` at the last `FollowJournal`.
    u32 stepSerial_ = 0;
    usize mapSize_ = 0;
    u32 mapBuild_ = ~0u; ///< `DocumentState::rebuildSerial` the map revision was moved at.
    /// The actor last given states, so leaving the workspace, or switching to a
    /// tab with another actor, clears them where they were set.
    u32 markedActor_ = 0;
    /// What the element states were last written FOR. A flag change repacks the
    /// geoset's whole buffer, so the states are rewritten when the selection or
    /// the problems move and not once a frame (§4.5). `~0` means "not written".
    u64 statesKey_ = ~0ull;
    /// What the last command did, for the status line.
    wem::skinning::SkinResult lastResult_;
    /// The view foot's notice (`Say`), and what it was said of.
    std::string notice_;
    u64 noticeKey_ = 0;
    edit::SkinOp lastOp_ = edit::SkinOp::Rigid;
    /// The heavy run that is out, and how the last one ended (§8.1).
    bool generating_ = false;
    GenerateStatus generateStatus_;
    /// Write a finished run back, on the host thread. @p owner is the serial of
    /// the session the job was taken from and @p generation its generation
    /// then: a run that finishes in another document, or after anything wrote
    /// that document meanwhile -- an undo, or a live write -- writes nothing.
    void FinishGenerate(const edit::SkinGenerateJob& job, u64 owner, u32 generation, bool ok,
                        bool cancelled);
    /// The weight slider's gesture: what was there before its first write, and
    /// the meshes it has written, so the release sends only those.
    edit::SkinCapture weightCapture_;
    std::vector<u32> weightMeshes_;
    bool weightGesture_ = false;
    /// Whose gesture it is, and the bone it drags.
    u64 weightSerial_ = 0;
    u32 weightBone_ = ::whiteout::models::wem::kInvalidNode;

    // ---- Per document ----
    /// The session the per-document state above and below belongs to. Two
    /// documents both in Skin share this overlay, and every cache here is keyed
    /// on counters each session starts at zero: a tab switch starts them over.
    u64 sessionSerial_ = 0;
    /// The whole model's live skin is re-sent once after a switch: the actor
    /// may wear weights a preview or an undo left on it.
    bool resendAll_ = false;
    /// The tool last frame: the envelope preview lives while Envelopes is up.
    edit::SkinTool lastTool_ = edit::SkinTool::Select;
    /// The session by its serial, or null once it is gone.
    edit::EditSession* SessionOf(u64 serial) const;
    /// Settle the old document's live state and start this one's over.
    void SwitchSession(edit::EditSession* session);
    /// The envelope preview is journalled before any other write, which is
    /// made on what the screen shows.
    void SettleEnvelopePreview();

    // ---- The pose ----
    /// Every node's posed frame and skin matrix, hand moves included.
    edit::NodePose nodePose_;
    /// What that was computed FOR: the strip, the hand moves and the written
    /// skin, mixed. `~0` means "not computed".
    u64 poseKey_ = ~0ull;
    /// The Pose drag: the delta the bone carried when it began, and the frame
    /// the gizmo's world delta is solved against.
    edit::NodeDelta poseBefore_;
    edit::NodeSolveFrame poseFrame_;
    bool posing_ = false;
    bool poseMoved_ = false;
    /// Esc during a Pose drag put the bone back; the gizmo is still held until
    /// the release, and nothing it reports until then is applied (§2.4).
    bool poseCancelled_ = false;
    /// What `pose_.written` was built from: it is the written skin, not the
    /// pose, so it is rebuilt when that moves and not per posed frame.
    u64 writtenPoseKey_ = ~0ull;
    /// New Part, waiting for the click that gives it a hinge (§9.2).
    bool newPart_ = false;
    /// Alt's press, and where: its release picks the bone if it has not moved.
    bool aimPress_ = false;
    ImVec2 aimAt_{0.0f, 0.0f};

    // ---- The brush (§7) ----
    /// The stroke: what it has captured, where its last dab fell, and the mesh
    /// it began on -- a stroke stays on one mesh, so a dab that slipped onto
    /// the body behind an arm cannot paint it.
    bool stroke_ = false;
    /// The stroke is the Select tool's Brush, not Paint's.
    bool strokeSelecting_ = false;
    bool strokeFirst_ = true;
    u32 strokeMesh_ = ~0u;
    Vector3f strokeAt_{0, 0, 0};
    edit::SkinCapture strokeCapture_;
    wem::skinning::SkinResult strokeResult_;
    /// Select's catch, per mesh, added to the selection on release.
    std::vector<u32> strokeSelected_;
    /// §7.5's maps, built once at the press when Symmetry is on: they are a
    /// walk over the whole mesh and a stroke is fifty dabs.
    std::vector<u32> strokeMirror_;
    std::vector<wem::skinning::BoneMirror> strokeBones_;
    /// The posed normals Front faces only tests against, and what they were
    /// computed for.
    std::vector<Vector3f> brushNormals_;
    u32 brushNormalsMesh_ = ~0u;
    u32 brushNormalsKey_ = ~0u;

    /// The radial control (BeginRadial): 0 off, 1 radius, 2 strength; where it
    /// began, and the value it puts back on a cancel.
    u8 radial_ = 0;
    ImVec2 radialAt_{0.0f, 0.0f};
    f32 radialBefore_ = 0.0f;
    /// Run it for this frame; true while it owns the mouse.
    bool RunRadial(edit::EditSession& session);
    /// The bone a panel row previews this frame, or none (PreviewBone).
    u32 previewBone_ = ::whiteout::models::wem::kInvalidNode;
    bool showUnpaired_ = false;

    // ---- Asking before destroying (UX §9) ----
    edit::SkinAsk ask_;
    edit::SkinAskCommand askCommand_ = edit::SkinAskCommand::Count;
    const char* askMethodKey_ = nullptr;
    /// What a yes runs, and the document it was asked about: a question left
    /// up across a tab switch answers nothing.
    std::function<void()> askRun_;
    u64 askSerial_ = 0;
    bool askRequested_ = false;
    bool askDontAgain_ = false;
    /// Set while a yes runs the command again, so it does not ask twice.
    bool bypassAsk_ = false;
    /// "Don't ask again", per question, until the viewer closes (Q5).
    std::array<bool, static_cast<usize>(edit::SkinAskCommand::Count)> askSilenced_{};

    // ---- Copy and Paste (§7.4) ----
    edit::SkinClipboard clipboard_;
    /// What the last Mirror and the last Transfer reported.
    u32 lastUnmapped_ = 0;
    u32 lastTransferred_ = 0;
    u32 lastUnreached_ = 0;

    // ---- Envelopes (§8.2) ----
    /// The preview: the weights the envelopes wrote without an entry (§8.2).
    /// The session holds it too, and may have ended it since the last frame.
    std::shared_ptr<edit::EnvelopePreview> preview_;
    /// The handle a drag has hold of, 1 to 4, or 0 for none.
    u8 envelopeHandle_ = 0;
    /// What the envelope was when the drag began, for Esc (§2.4).
    wem::Envelope envelopeBefore_;
    /// The bone's saved setup at the press: the release commits it against
    /// what the drag wrote, and Esc puts back exactly it -- no envelope saved
    /// included.
    edit::SkinSetupCapture envelopeSetup_;
    std::optional<wem::Envelope> envelopeSaved_;
    /// A panel field's gesture (BeginEnvelopeEdit): open, whose, and on which
    /// bone. It shares `envelopeSetup_` with a handle's drag, which the one
    /// pointer cannot be making at the same time.
    bool envelopeTyping_ = false;
    u64 typingSerial_ = 0;
    u32 typingBone_ = ::whiteout::models::wem::kInvalidNode;
    /// The envelope as the field was entered (`edit::TypedEnvelope`).
    wem::Envelope typingBase_;
    /// The measured default the panel and the tool both ask for each frame: a
    /// walk over every point of every mesh, keyed on what it reads.
    mutable wem::Envelope measured_;
    mutable std::array<u64, 5> measuredKey_{};
    /// The stress test's last measured sample, so one moment is measured once
    /// however many frames it is on screen.
    i32 stressSample_ = -1;
};

} // namespace whiteout::flakes
