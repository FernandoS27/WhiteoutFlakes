#pragma once

// ============================================================================
// Entering and leaving Edit Mode, and the policy that decides when the actor on
// screen catches up with the buffer (EDIT_MODE_DESIGN.md §2, §5, §10).
//
// This is the only part of the editor that touches the renderer, and it touches
// it through the paths that already existed: `io::ExportModelToWem` on the way
// in, `ModelLoader::SpawnWemDocument` on the way back. No new renderer IR, no
// per-node write-back into `mdx::Model`, and no index map between a document
// node and a renderer bone.
//
// §1.1's predicate lives next door in edit_scope.h, so the Edit button, its
// tooltip and the entry all read one function and a device-free test can reach
// it without linking this one.
// ============================================================================

#include "documents/document.h"
#include "edit/edit_scope.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/fwd.h>
#include <whiteout/models/wem/profile.h>

#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>

namespace whiteout::flakes::renderer {
class RenderService;
namespace model {
struct Actor;
}
} // namespace whiteout::flakes::renderer

namespace whiteout::flakes::io {
class LoadTaskRunner;
struct WemDocument;   // io/wem/wem_import.h
struct WemMdxOptions; // io/wem/wem_profiles.h
} // namespace whiteout::flakes::io

// What the service's functions pass on, and the header that defines each.
namespace whiteout::flakes::edit {
struct BoneReduceState;            // bone_reduce_tool.h
struct CrossingChoices;            // profile_edits.h
struct DonorModel;                 // workshop_donor.h
struct EditDefaults;               // edit_defaults.h
class EditSession;                 // edit_session.h
struct FractureDraft;              // fracture_draft.h
struct FractureSettings;           // fracture_settings.h
struct MergePlan;                  // merge_plan.h
struct NodeEquivalence;            // anim_transfer.h
struct NodePose;                   // anim_sample.h
struct PoseTime;                   //
enum class PhysicsMode : u8;       // physics_mode.h
struct SkinSetupEdit;              // skin_edits.h
enum class StayRule : u8;          // fracture_settings.h
enum class StepOwner : u8;         // tool_history.h
struct TestMeasure;                // physics_test.h
struct GameLine;                   // physics_game_line.h
namespace wheel {
enum ReposeCommand : u32;          // wheel_commands.h
}
} // namespace whiteout::flakes::edit

namespace whiteout::flakes {
namespace wem = ::whiteout::models::wem;
struct ClothState;         // export/cloth_host.h
struct ConversionOptimize; // settings_ini.h
struct EntryInput;         // host/entry_host.h
struct EntryMade;          //
struct Sc2EntryChoices;    // settings_ini.h
class StagePhysics;        // export/pose_stage_physics.h
struct WorldForce;         //
} // namespace whiteout::flakes

namespace whiteout::flakes {

class DocumentLoader;
class DocumentManager;
class PlaybackController;

class EditService {
public:
    EditService(renderer::RenderService& service, DocumentManager& documents,
                PlaybackController& playback, DocumentLoader& loader, io::LoadTaskRunner& tasks);
    ~EditService();

    // ---- The gate (§1.1) ----
    /// Why the active document cannot be edited, or @ref EditRefusal::None.
    /// @p profile, when given, receives what the entry would use.
    edit::EditRefusal Refusal(::whiteout::models::wem::ProfileId* profile = nullptr) const;

    /// The active document's buffer, or null while it is in Preview mode.
    edit::EditSession* Session();
    const edit::EditSession* Session() const;
    /// What the entry, or the last command since, reported, for the ribbon's
    /// status line.
    const std::string& Status() const {
        return status_;
    }

    // ---- Entering and leaving (§2, §2.1) ----
    /// Convert the active document to a `wem::Document` — or, for a `.wem`,
    /// copy the one it was opened from — open the buffer and respawn the actor
    /// from it. False leaves the document in Preview and says why in @ref Status.
    bool Enter();
    /// The same with @p optimize in place of the settings' for this entry
    /// alone: what an agent's `doc_open` passes, every step off unless it asks,
    /// so its handles match the file it opened (MCP_SERVER_PLAN.md C10).
    bool Enter(const ConversionOptimize& optimize);
    /// The button's way in: the conversion runs on a worker, the model playing
    /// on, and the document opens on the frame it is done. What says no says so
    /// at once.
    void EnterOffFrame();
    /// Whether the active document's conversion is still out.
    bool Entering() const;
    /// Gives up a conversion that is out, and waits for it: before the model it
    /// reads changes.
    void DropEntry();
    /// A `.wem` or glTF tab just opened: enter when §1.1 allows it AND the
    /// entry draws what the tab already shows. One opened as a profile the
    /// editor does not edit — StarCraft II beside a Warcraft III set — was
    /// opened that way on purpose, and stays in Preview with Edit on the button.
    bool EnterOpened();
    /// File ▸ Close Editor: discard the buffer and reload the file from disk.
    /// Destructive, so the caller asks first when the buffer is @ref Unsaved.
    void CloseEditor();

    // ---- Saving ----
    /// Whether document @p index holds edits no file has: what the tab's dot
    /// and the prompt on closing a tab, the editor or the viewer read.
    bool Unsaved(i32 index) const;
    bool AnyUnsaved() const;
    /// The active buffer was just written to @p path: Save writes there from
    /// now on without asking, and the status line says so.
    void MarkSaved(const std::filesystem::path& path);
    /// A Save that wrote nothing says why on the status line, not only in the
    /// log: the user pressed a button and has to see that it did not work.
    void ReportSaveFailed(const std::string& error);

    // ---- The workspaces (§5) ----
    void SetWorkspace(Workspace workspace);
    Workspace ActiveWorkspace() const;

    // ---- The Animations workspace's timeline (EDIT_MODE_ANIMATIONS_DESIGN.md §4) ----
    /// Put @p clip on the timeline with the playhead at 0. An animation also
    /// becomes the document's active sequence, so Preview plays what was being
    /// edited (§2.2).
    void SetTimelineClip(u32 clip);
    /// Move the playhead to @p ms, clamped to the clip. A seek stops playback
    /// first: it is a pose, not a jump inside a running play (§4.5).
    void SeekTimeline(u32 ms);
    /// Whether the timeline's animation is playing (§4.5).
    bool TimelinePlaying() const;
    /// Game preview on or off, rebuilding the actor at once.
    void SetGamePreview(bool on);
    /// Play from the playhead: the buffer is synced first, the global loops are
    /// released to the scene clock, and the playhead follows the play. Stop
    /// leaves the playhead where the play had reached.
    void PlayTimeline();
    void StopTimeline();

    // ---- The Physics workspace's preview (WEM_PHYSICS_DESIGN.md §9) ----
    /// Its rigs falling from rest under the game's gravity onto the grid, or
    /// held where they got to.
    void SetPhysicsPreview(bool playing);
    bool PhysicsPreviewPlaying() const;
    /// Back to rest; a playing preview starts again from there.
    void ResetPhysicsPreview();
    /// @p seconds of the preview at once, at 60 Hz: what a shot, whose frames
    /// take no time, shows.
    void AdvancePhysicsPreview(f32 seconds);
    /// The body on @p node pulled toward @p target (document space) while held.
    void GrabPhysics(u32 node, const Vector3f& target);
    void ReleasePhysics();
    /// The body on @p node struck at @p point (document space), gaining
    /// @p velocity there: the test's kick (R§14).
    void KickPhysics(u32 node, const Vector3f& point, const Vector3f& velocity);
    /// A blast, from the next tick, on the World channel the Test's options
    /// name (R§25.4).
    void BlastPhysics();
    /// The Test's Report (EDIT_MODE_PHYSICS_MODES_PLAN.md P12): the Test as its
    /// options stand, run for @p seconds on a worker over a copy of the
    /// document; the view's own run is left alone.
    void MeasurePhysicsTest(f32 seconds);
    /// The last Report: null before one; `current` while the document is the
    /// one it measured; `running` while the next is under way.
    struct PhysicsReport {
        const edit::TestMeasure* measure = nullptr;
        bool current = false;
        bool running = false;
    };
    PhysicsReport PhysicsTestReport();
    /// *In the game* for the active tab (EDIT_MODE_PHYSICS_MODES_PLAN.md P12):
    /// the last answer, found again on a worker over a copy of the document
    /// when an edit or the profile moves it; `current` while it still holds.
    struct PhysicsGameLineNow {
        const edit::GameLine* line = nullptr;
        bool current = false;
    };
    PhysicsGameLineNow PhysicsGameLine();
    /// The world's forces the last tick pushed with, model space: what the
    /// overlay draws while the test plays.
    std::span<const WorldForce> PhysicsWorldForces() const;
    /// Every node's frame where the preview has it: what the overlay draws
    /// the bodies on. In Simulate, the playhead's; before a run, the rest with
    /// its constraints on, or empty when nothing constrains it.
    std::span<const Matrix44f> PhysicsPreviewFrames() const;
    /// Where the soft bodies' lumps put mesh @p mesh's vertices this frame, in
    /// document space: what the Soft Body view draws its points on. Empty for
    /// a mesh the feed does not pose.
    std::span<const Vector3f> SoftPositions(u32 mesh) const;
    /// Soft body @p body's lumps this frame, document space: each one's anchor
    /// where its carrier has it, or (@p posed) where the effects put it. Empty
    /// when nothing was fed.
    std::span<const Vector3f> SoftLumps(u32 body, bool posed) const;
    /// The Soft Body tool's bodies stepped for the document as it stands now.
    /// A panel writes it after the tick stepped them and before the view reads
    /// them, and a stepper is not read past an edit: without this the handles
    /// drawn from a step miss the frame of every write, and a slider being
    /// dragged hides them throughout. Nothing where they are this edit's.
    void RefreshSoftTool();
    /// The Soft Body tool's run over its clip found, where one is out: the shots'.
    void WaitSoftToolForShot();
    /// Workshop ▸ Soft Body opened on body @p body, its strip on @p clip at
    /// @p ms when @p clip is a clip of the model's: what a double-click on the
    /// Physics strip's row does.
    void OpenSoftBody(u32 body, u32 clip, u32 ms);
    /// That tool is up with *Choose points* armed: the element levels stand
    /// down for it, as for the cloth's *Choose faces*.
    bool ChoosingSoft() const;
    /// Whether the Test or Simulate posed it: the view then shows what runs,
    /// and the gizmo stands down.
    bool PhysicsPreviewLive() const;
    /// The cloths where the Test has them (EDIT_MODE_PHYSICS_CLOTH_DESIGN.md
    /// §9.2): their particles' frames, which the overlay draws the cages on.
    /// Empty before a run, and for a model with none.
    std::span<const ClothState> PhysicsClothStates() const;

    // ---- Physics ▸ Simulate (EDIT_MODE_PHYSICS_BAKE_DESIGN.md §3, §6) ----
    /// Rig, Cloth, Test or Simulate (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §4).
    /// Simulate plays a clip with its physics from a recording, on the
    /// timeline's clip (§3.1); into or out of it the Test stops. Among the
    /// other three the Test keeps running (`ModeChangeOf`).
    void SetPhysicsMode(edit::PhysicsMode mode);
    /// The active tab's mode; Rig without one.
    edit::PhysicsMode PhysicsModeNow() const;
    /// The mode is Simulate, in the Physics workspace.
    bool PhysicsSimulating() const;
    /// The clip Simulate plays, from its start.
    void SetSimulateClip(u32 clip);
    /// The playhead to @p ms of the clip, held to 0 and its length; a seek
    /// stops the play.
    void SeekSimulate(i32 ms);
    void PlaySimulate(bool playing);
    /// The recording shown, when it is of the clip on the timeline; null
    /// while none is made yet.
    const ::whiteout::models::wem::BakeRun* SimulateRecording() const;
    std::shared_ptr<const ::whiteout::models::wem::BakeRun> SharedSimulateRecording() const;
    bool SimulateRunning() const;
    f32 SimulateProgress() const;
    /// The recording asked for, finished and shown: the shots' (they take no
    /// time).
    void WaitSimulateForShot();
    // ---- Baking (EDIT_MODE_PHYSICS_BAKE_DESIGN.md §8) ----
    /// What the last bake did, or why it did not, and in which session
    /// (edit/bake_status.h).
    struct BakeStatus;
    /// Bake, Rebake and *Bake all*: @p clips run and baked on a worker, in
    /// order, and applied as one entry once done (§8.5).
    void StartBake(std::vector<u32> clips);
    /// A bake runs, in any document: there is one worker.
    bool Baking() const;
    bool BakingIn(u64 session) const;
    f32 BakeShareDone() const;
    void CancelBake();
    const BakeStatus& LastBake() const;
    /// The bake in flight finished and applied: the shots'.
    void WaitBakeForShot();
    /// The recording shown is not of the document as it stands.
    bool SimulateOutOfDate() const;
    /// Each body's state at the playhead: the recording's, or the rule's
    /// before one is made.
    std::span<const ::whiteout::models::wem::BodySwitch> SimulateSwitches() const;
    /// Which profile's FILE the Skin workspace is showing (§12.6): the session's
    /// own, unless Weights ▸ Written as says Classic in a Reforged session.
    /// Absent everywhere else, which means "the profile's own".
    std::optional<::whiteout::models::wem::ProfileId> SkinAs(const DocumentState& state) const;

    /// The moment the markers, the gizmo and Set Key read the document at
    /// (§4.1): the timeline's animation at the playhead, or — on a global
    /// loop's timeline — the animation the actor was left on; and the global
    /// clock the ticker reads, pinned or the scene's.
    edit::PoseTime PlayheadTime() const;
    /// Where @p actor is in the animation it plays by itself: the document's
    /// clip of its sequence, the time in it, and the global clock.
    edit::PoseTime ActorTime(const DocumentState& state, const renderer::model::Actor& actor) const;

    /// Blend ± ms (EDIT_MODE_AUTO_IK_DESIGN.md §7): how far either side of the
    /// playhead a key drag fades. Viewer-wide and kept until the viewer closes,
    /// never saved (the plan's P8); 0, the default, keys the playhead alone.
    u32 BlendMs() const {
        return blendMs_;
    }
    void SetBlendMs(u32 ms) {
        // Past the field's top it is the whole animation (P4, `edit::kBlendWhole`).
        blendMs_ = ms <= kBlendMsMax ? ms : 0xFFFFFFFFu;
    }
    static constexpr u32 kBlendMsMax = 1000;

    // ---- Reposing (EDIT_MODE_REPOSING_DESIGN.md §3-§6) ----
    //
    // Viewer state, never saved: whether the mode is armed, its options and
    // report, and the T-Pose tool's rules, twin and last solve. The pose ITSELF
    // is the document's (`Model::tPose`), so it survives a save; this is what
    // the panel is showing about it.
    //
    // It lives on the DOCUMENT (`DocumentState::repose`) and is only reached
    // from here: every one of these fields describes one model, so a service
    // that held one copy would show a footman's report over a paladin and
    // would skip the per-document work `SetReposeOpen` does on the way in.

    /// Whether Reposing is armed: every Nodes gesture writes the pending
    /// repose, the mesh wears it, and Auto IK shows in the ribbon.
    bool ReposeOpen() const;
    void SetReposeOpen(bool open);

    /// The active document's Reposing state, or a scratch one when no document
    /// is open — `DocumentManager::ActiveState`'s shape, for its reason.
    ReposeState& Repose();
    const ReposeState& Repose() const;

    /// Solve the edited model's T-pose under the current rules and store it,
    /// as one entry. False when it changed nothing: a rig with no limb the
    /// record can name, or one already standing where the solve puts it.
    bool SolveTPose();
    /// The stored pose measured again, for the panel's Still off list. Cheap;
    /// called after a solve and at the end of a gesture.
    void ScoreTPose();
    /// Per frame while armed: drops what the tool shows of a pose that is gone
    /// (the rows after a journal step or a renumbering, the clip pick after a
    /// clip renumbering) and measures a taken score again when what it read
    /// moved (`TPoseTool::scoredAt`).
    void RefreshTPoseTool();
    /// Make the pending repose the rest pose: the whole re-bind and the pose
    /// emptied, one entry (EDIT_MODE_REPOSING_DESIGN.md §5.4).
    bool MakeReposeRest();
    /// Every node's delta back to the identity, in one entry (Discard the pose).
    bool DiscardRepose();
    /// The panel's clip at its millisecond as the whole pose, one entry (§6.2).
    bool TakeReposeClipFrame();
    /// One of the selection's verbs (§6.3) — Match the twin, Mirror from the
    /// other side, Straighten, Zero — as the wheel's Repose ▸ and the panel's
    /// Selection row both fire it. False when it changed nothing.
    bool ReposeVerb(edit::wheel::ReposeCommand verb);
    /// What that press would do, run on a scratch copy when the document or
    /// an option on the Apply row changed since the last run — never per
    /// frame, and never while a gesture is live (`ReposeState::gesturing`).
    void RefreshReposeReport();
    /// The active document's twin (R§3.0): one picked from disk stands; an HD
    /// unit (`io::Wc3TierForModel`, so one from disk too) is its own; a DE one
    /// out of the install has its HD rig under the same key, and that rig's
    /// bind is where the solve aims. Looked up once per document — a DE one's
    /// once a storage can be read; true when there is one.
    bool FindTPoseTwin();
    /// A twin from disk (Q6), for a model the install cannot pair.
    bool PickTPoseTwin(const std::filesystem::path& file);
    /// Back to the install's twin or the rig's own, or to none; @p forGood
    /// keeps them away until the document changes (a strict T is asked for,
    /// and no twin answers it; or the twin is let go of).
    void ClearTPoseTwin(bool forGood = false);

    // ---- The Workshop workspace (anim_transfer.h, workshop_donor.h) ----
    /// The active document's Workshop state, or a scratch one when no
    /// document is open, as `Repose` gives.
    WorkshopState& Workshop();
    const WorkshopState& Workshop() const;
    /// Its Reduce Bones state alone, for the panel that needs no more of it.
    edit::BoneReduceState& BoneReduce();
    /// Read @p file as the donor and match its nodes to ours. False with the
    /// reason in the state's `status`; the donor held before is kept then.
    bool PickWorkshopDonor(const std::filesystem::path& file);
    /// The same for a model out of a storage: @p archivePath, read through the
    /// Storage Explorer's @p provider, which its siblings are read through too.
    bool PickWorkshopDonorFromStorage(const std::string& archivePath,
                                      const std::shared_ptr<io::IContentProvider>& provider);
    void ClearWorkshopDonor();
    /// The equivalence for the model as it stands: the automatic match with the
    /// hand's changes on top, made again when our nodes are renumbered.
    const edit::NodeEquivalence& WorkshopMap();
    /// Our @p node driven by the donor's @p source by hand; `kInvalidNode`
    /// unmatches it.
    void SetWorkshopSource(u32 node, u32 source);
    /// Auto match: the hand's changes dropped. Clear all: every node unmatched.
    void RematchWorkshop();
    void ClearWorkshopMatch();
    /// Something the preview shows changed: it is rebuilt on the next tick.
    void TouchWorkshop();
    /// The transfer the panel describes started as a task, one journal entry
    /// once it is done; false, with the reason in the status, when it is not.
    bool RunWorkshopTransfer();
    /// Anim Layers' output as a new animation (`edit::BakeLayers`), one
    /// journal entry; the reason in the state's `layersStatus` when refused.
    /// With @p replace, in place of what the last bake made, in the one step.
    bool BakeWorkshopLayers(bool replace = false);
    /// Reduce Keys' last run written into the buffer, one journal entry
    /// (EDIT_MODE_KEY_OPTIMIZE_DESIGN.md §5.1). Refused, the reason in the
    /// tool's status, when the run is not for the buffer as it stands.
    bool ApplyKeyReduce();
    /// Fit Curves' last run written into the buffer, one journal entry
    /// (SC2_CURVE_LIFT_DESIGN.md §8.1); refused as Reduce Keys' is.
    bool ApplyCurveFit();
    /// The smooth tracks in Fit Curves' scope restated as lines on the frame
    /// grid and thinned, one journal entry: the lift's way back.
    bool BakeCurvesToLinear();
    /// Anim Layers' playhead to @p ms, the actor pinned there again.
    void SeekWorkshopLayers(u32 ms);

    // ---- Undo and redo (EDIT_MODE_REFINEMENT_PLAN.md §4.3) ----
    /// One step back or forward, as Ctrl+Z, Ctrl+Y and the ribbon's buttons
    /// take it: the Workshop tool's own settings or the model, whichever was
    /// done last. The only way in; nothing in the UI steps the session itself.
    bool UndoStep();
    bool RedoStep();
    /// One step back (@p undo) or forward: what the two above are.
    bool TakeStep(bool undo);
    /// Whose the next step is.
    edit::StepOwner NextStep(bool undo) const;
    /// What the next step is called, or empty: the tool for its settings, the
    /// journal's label for the model.
    std::string StepLabel(bool undo) const;
    /// Every number the active document's Workshop tools hold, brought to the
    /// model as it stands (index_follower.h), and the settings that belong to
    /// a step of the journal brought after it. Once a frame, and by the panel
    /// before it draws.
    void FollowWorkshop();
    /// What the frame did to the settings of Anim Transfer and Anim Layers,
    /// which their panels write where they stand, as a step of the tool's own.
    /// Once a frame, after the panel and the strip.
    void WatchWorkshop();

    // ---- The Workshop's scene tools (scene_edits.h) ----
    /// Scene Rescaler: every length of the document at @p factor, its
    /// emitters' included, as one journal entry; the outcome in the state's
    /// `rescaleStatus`.
    bool RescaleScene(f32 factor);
    /// Reduce Bones: the last finding's bones taken out and their vertices
    /// weighted anew, as one journal entry (BONE_REDUCTION_RESEARCH.md §7.3).
    /// Refused, the reason in the tool's status, when the finding is not for
    /// the buffer as it stands.
    bool ApplyBoneReduce();
    /// Scene Merger: @p file read, and the Merge Options window opened on it;
    /// with @p quick (Shift at the pick) merged at once on the window's
    /// defaults, under a group of its own that is then the selected one, as one
    /// journal entry. The outcome in the state's `mergeStatus`.
    bool MergeSceneModel(const std::filesystem::path& file, bool quick = false);
    /// The same for a model out of a storage, read through @p provider.
    bool MergeSceneModelFromStorage(const std::string& archivePath,
                                    const std::shared_ptr<io::IContentProvider>& provider, bool quick = false);
    /// The same for document tab @p tab: its edit buffer, unsaved edits and
    /// all, else its file (EDIT_MODE_SCENE_MERGER_DESIGN.md §9.1).
    bool MergeSceneTab(i32 tab, bool quick = false);
    /// Tab @p tab as the Anim Transfer's donor.
    bool PickWorkshopDonorFromTab(i32 tab);
    /// Tab @p tab read as a donor.
    edit::DonorModel DonorFromTab(i32 tab, bool needNodes) const;

    // ---- Merge Options (EDIT_MODE_SCENE_MERGER_DESIGN.md §9) ----
    /// The window's plan merged, as one journal entry; the window closes.
    bool ApplyMergeOptions();
    /// The window closed; its donor and plan are kept for Reopen.
    void CancelMergeOptions();
    /// Whether options closed without merging can be opened again, and that.
    bool CanResumeMergeOptions() const;
    bool ResumeMergeOptions();
    /// The donor picked while the window held changed options: opened in their
    /// place, or let go.
    void AnswerNextMergeDonor(bool take);
    /// The plan changed: the review and the Result preview follow.
    void TouchMergeOptions();
    /// Whether the last merge can go back into the window: it is the newest
    /// step of this tab, and nothing has written the document since.
    bool CanReopenMergeOptions() const;
    /// Undo the last merge and open the window on its donor and plan again.
    bool ReopenMergeOptions();
    /// The selected group moved by @p placement (document space), one entry.
    bool PlaceSceneGroup(const ::whiteout::models::wem::Placement& placement);

    // ---- Fracture (EDIT_MODE_FRACTURE_DESIGN.md §3) ----
    /// @p settings as the draft's: the ones before kept in its history, and a
    /// new draft asked of the worker. Nothing is journalled.
    void SetFractureSettings(const edit::FractureSettings& settings);
    /// A new draft: the opened fracture stays as it is, and the settings keep
    /// how it breaks but not its name, its meshes or what it holds still.
    void NewFracture();
    /// Blocks until the draft asked for has landed: the shots'.
    void WaitFracture();
    /// The draft's pieces static (1) or dynamic (0) by @p statics, one per
    /// piece, kept as places (§7.3).
    void SetFractureStatics(const std::vector<u8>& statics);
    /// The picked pieces made static or dynamic.
    void SetFracturePicksStatic(bool fixed);
    /// A Stays rule on every piece. `Below` arms the height plane at 15 % of
    /// the targets' height, or disarms it.
    void ApplyFractureRule(edit::StayRule rule);
    /// The armed plane at @p height (model space), its rule applied again.
    void SetFractureHeight(f32 height);
    /// The blast placed by hand.
    void SetFractureBlast(const Vector3f& centre, f32 radius);
    /// Blocks until the draft's recording has landed: the shots'.
    void WaitFractureRecording();
    /// Create (§11.1), or with a fracture opened Update (§11.2): the draft
    /// shown committed as one entry, baked first when *Bake* is on.
    void CommitFracture();
    /// Remove (§11.3): the opened fracture taken out, one entry.
    void RemoveFracture();
    /// The fracture at @p rig (an index into the model's rigs) opened in the
    /// tool: its settings, blast and static places (§11.2).
    void OpenFracture(u32 rig);
    void CancelFractureBake();
    bool FractureBaking() const;
    f32 FractureBakeProgress() const;
    /// Blocks until a Create's bake is done and committed: the shots'.
    void WaitFractureBake();
    bool FractureRecording() const;

    // ---- Keeping the picture honest (§10) ----
    /// Rebuild the actor from the buffer now. What the Apply button calls.
    bool Apply();
    /// A geometry change rebuilds at once, whatever the budget says
    /// (EDIT_MODE_MODELLING_DESIGN.md §6.4): a forced rebuild never turns
    /// auto-rebuild off. `Tick` calls it when the session asks
    /// (`RebuildSerial()`), for the active document only, so a request made in
    /// a document left for another waits until it is active again.
    bool RebuildNow();
    /// A rebuild before something that must not see a stale picture: pressing
    /// Play, saving, exporting.
    void SyncIfStale();
    /// Preview level (§8.3): @p level 1-3 rebuilds the actor from a copy with
    /// the ladder made and pins it there, 0 rebuilds from the document. It
    /// never drives the saved LOD override (C17), and the element levels are
    /// unavailable meanwhile, since the drawn meshes are not the document's.
    /// Mesh's and Preview's: any other workspace draws the document.
    void SetLodPreview(u32 level);
    u32 LodPreview() const;
    /// Why the export would write no ladder to preview, as a catalog key: a
    /// classic file, a build without the simplifier, generation off. Null
    /// where a level can be picked.
    const char* LodPreviewBlocked() const;
    bool LodPreviewing() const {
        return LodPreview() != 0;
    }
    /// What a mesh that wears no material is drawn in, for every document:
    /// multiplied into its geosets in place of the file's white. Setting it
    /// repaints the actor on screen at once; @p save writes it to the ini.
    const Vector3f& NoMaterialColor() const {
        return noMaterialColor_;
    }
    void SetNoMaterialColor(const Vector3f& color, bool save);
    /// The colour the actor on screen's geosets are multiplied by, laid again:
    /// that colour, and a frozen mesh's dimming (`DocumentState::frozenGeosets`),
    /// which a freeze changes between rebuilds.
    void RepaintGeosets();
    /// Once a frame, after the UI: the active session's options become the
    /// ones a new tab opens with (edit_defaults.h), written to the ini once no
    /// button is held, so dragging a step is one write rather than one a frame.
    void KeepDefaults(bool settled);
    /// A scripted run -- a shot, a bench -- opens every tab on the built-in
    /// options and never writes them, so what it draws does not hang on the ini.
    /// Nor does it optimize a conversion, which `--optimize` asks for.
    void UseBuiltInDefaults();
    /// A gate or a shot reads an answer in the frame that asks for it, so the
    /// sessions opened from here on get no pool to work it out on.
    void AnswerOnTheSpot();
    /// What a conversion to WEM does to the document it makes: entering Edit
    /// Mode, and File ▸ Export ▸ WEM (EDIT_MODE_OPTIMIZE_DESIGN.md §1).
    /// @p save writes it to the ini.
    const ConversionOptimize& Optimize() const;
    void SetOptimize(const ConversionOptimize& optimize, bool save);
    /// The same, as File ▸ Export ▸ WEM takes it: none when every step is off.
    /// Entering keeps what the T-pose reads as well (`edit::OptimizeOptionsOf`).
    /// A model's FaceFX actor is read through the active provider, which must
    /// still be the one when the options run.
    std::optional<::whiteout::models::wem::OptimizeOptions> ConversionOptions() const;
    /// Whether entering Edit Mode on the active document converts it — and so
    /// optimizes, and asks how first when `ConversionOptimize::ask` (or, for a
    /// shipped `.m3`, `Sc2EntryChoices::ask`) says to. A `.wem` is already a
    /// document.
    bool EnterConverts() const;
    /// Whether the active document enters as StarCraft II or Heroes: a shipped
    /// `.m3`, prepared by its own set (EDIT_MODE_SC2_RIG_REBUILD_PLAN.md R6).
    bool EntersStarCraft() const;
    const Sc2EntryChoices& Sc2Entry() const;
    void SetSc2Entry(const Sc2EntryChoices& choices, bool save);

    // ---- The Profiles workspace (profile_edits.h) ----
    /// Add @p profile's material set, derived from @p from's; Delete one; and
    /// make one the profile the session edits and draws. Each commits one
    /// journal entry and says what came of it in @ref Status. Make Active
    /// rebuilds at once: the picture is another file from that moment. A set
    /// added from the other game's writes what @p choices says, all of it
    /// when null.
    bool AddProfile(::whiteout::models::wem::ProfileId profile, ::whiteout::models::wem::ProfileId from,
                    const edit::CrossingChoices* choices = nullptr);
    /// Whether a set added from the other game's has a folder to write its
    /// maps and effects in: the model's, or the `.wem`'s it saves to.
    bool WritesBeside() const;
    bool RemoveProfile(::whiteout::models::wem::ProfileId profile);
    bool ActivateProfile(::whiteout::models::wem::ProfileId profile);
    /// Convert: the Reforged set becomes @p profile, Definitive, or the other
    /// way, whole and in place (`edit::ConvertProfile`).
    bool ConvertProfile(::whiteout::models::wem::ProfileId profile);

    // ---- Extents (extent_edits.h) ----
    /// The Workshop's Extents tool's Recompute: measure every bound the model
    /// states again, as the tool's options for this tab say
    /// (`SessionExtentOptions`), journalled as one edit, and say what came of
    /// it in @ref Status. False when nothing moved, or there is no buffer.
    bool RecomputeExtents();
    /// What every write of the buffer calls first — Save As and each export:
    /// the extents recomputed, then the actor rebuilt if that or an earlier edit
    /// left it behind, since the exports that convert read the actor.
    void PrepareExport();
    /// One frame of the auto-rebuild timer, and the rest-pose flag the Nodes
    /// workspace holds the actor at. Called outside the ImGui frame — it can
    /// destroy and respawn the actor the frame would otherwise be reading.
    void Tick(f32 dt);

private:
    /// SetWorkspace's two halves, in this order: leaving Nodes may restart the
    /// transport that entering Animations then records and pauses again.
    void LeaveWorkspace(DocumentState& state, Workspace workspace);
    void EnterWorkspace(Document& doc, Workspace workspace);
    /// Which clip the timeline shows on entering (§2.2): the one it showed,
    /// unless the active sequence moved since; then the active sequence's clip,
    /// the first animation, or the first global loop.
    void ResolveTimelineClip(DocumentState& state);
    /// The Animations workspace's share of `Tick`: the Loop setting, the global
    /// clock, and the pose at the playhead or the playhead following the play.
    void TickTimeline(DocumentState& state, renderer::model::Actor& actor);
    /// The scene's clock at the timeline's speed while Animations plays, and
    /// at 1 otherwise (EDIT_MODE_ANIMATION_NEXT_PLAN.md T1). Written only when
    /// that changes, so whatever sets the scale for itself meanwhile keeps it.
    void ApplyTimelineSpeed(const Document* doc);
    /// Pose @p actor at the playhead the way the Frames export scrubs (§4.1).
    void PoseAtPlayhead(DocumentState& state, renderer::model::Actor& actor);
    /// The paused timeline's effects, simulated to the playhead: what one
    /// particle or trail edge lives is replayed up to it, without drawing, so a
    /// scrub shows what a play arriving there would.
    void ReplayTimelineEffects(DocumentState& state, renderer::model::Actor& actor);
    /// Anim Layers' share of `Tick`: its playhead played on, and the actor's
    /// own sequence pinned to the main's time under the pose feed's.
    void TickWorkshopLayers(DocumentState& state, renderer::model::Actor& actor, f32 dt);
    /// The pose feed (WEM_ANIMATION_RUNTIME_DESIGN.md §7.2): the pose the up
    /// workspace's host shows (host/workspace_host.h), from WEM, written as
    /// @p actor's host overrides, its cloths and soft bodies with it. None
    /// rests the model.
    void FeedPose(DocumentState& state, renderer::model::Actor& actor);
    /// What StarCraft II's own stages read from their host
    /// (EDIT_MODE_SC2_PROFILE_PLAN.md S7.4-S7.5): the Pose Stages tool's test
    /// ground as the renderer's ground query, and its aim point as @p actor's.
    void ApplyStagePreview(DocumentState& state, renderer::model::Actor& actor);
    /// The Physics workspace's share of `Tick`: its preview stepped by @p dt.
    void TickPhysicsPreview(DocumentState& state, f32 dt);
    /// Simulate's: the recording asked for once an edit is released, the
    /// playhead played on, and the pose there.
    void TickSimulate(DocumentState& state, f32 dt);
    /// The Fracture's share of `Tick`: a landed draft taken, a new one asked
    /// for when the settings or the document moved.
    void TickFracture(DocumentState& state, f32 dt);
    /// Simulate's recording of the draft, and its playhead (§10).
    void RunFracture(DocumentState& state, f32 dt);
    /// A Create's bake collected, and the draft committed with it.
    void PollFractureBake(DocumentState& state);
    /// Fracture's own step back or forward, and its share of `FollowWorkshop`.
    bool StepFracture(DocumentState& state, bool undo);
    void FollowFracture(DocumentState& state);
    /// The press a change of a tool's settings is part of, for its history: a
    /// number of the button held or just let go, or 0.
    static u64 ToolPress();
    /// @p draft's document @p after committed over the session's, one entry.
    void FinishFracture(DocumentState& state, const edit::FractureDraft& draft, wem::Document after);
    /// Its share of `FeedPose`: the draft's pieces posed through the staged
    /// copy's own map, pulled apart by the exploded view, and tinted. False
    /// when the draft is not what the view shows.
    bool FeedFracture(DocumentState& state, renderer::model::Actor& actor);
    /// The entry's *Fit curves* row (SC2_CURVE_LIFT_DESIGN.md §8.3): with it
    /// ticked, Fit Curves over every animation on a task, its result the
    /// session's first undo step unless an edit came first.
    void FitCurvesAfterEntry(Document& doc, ::whiteout::models::wem::ProfileId profile);
    /// A finished bake applied to the session it was for, whichever document
    /// is active; dropped once that session is gone.
    void PollBake();
    /// The timeline's pose with its physics stages stepped to the playhead.
    edit::NodePose PoseWithPhysics(const edit::EditSession& session, const ::whiteout::models::wem::Mix& mix,
                                   const edit::PoseTime& at);
    /// The renderer sequence the timeline's clip plays as, through the export's
    /// own map; -1 for a global loop or no clip.
    i32 TimelineSequence(const DocumentState& state) const;
    /// @p forced skips the budget's bookkeeping (§6.4). The entry's own leaves
    /// the pose stages to the bake `Tick` then asks for, posed live meanwhile.
    bool RebuildActor(Document& doc, bool forced = false, bool entering = false);
    /// What every rebuild does once its actor is spawned: the host's state and
    /// maps made for @p hero, the request @p request answered. @p stagedDocument
    /// is the copy it was converted from; @p earlierMs the frame time the
    /// rebuild spent before the spawn returned, which the budget counts.
    bool LandActor(Document& doc, renderer::model::Actor* hero, const ::whiteout::models::wem::Document& stagedDocument,
                   u32 team, i32 sequence, bool catchingUp, u32 request, f32 earlierMs);
    /// A full rebuild converted off the frame (EDIT_MODE_LIVE_GEOMETRY_DESIGN.md
    /// §4.7): staged here, converted on a worker while the actor on screen
    /// plays on, spawned by `LandOffFrame`. False where it cannot be -- an
    /// actor that has to change at once, a conversion that reads through the
    /// provider or bakes pose stages, edits that outran two builds in a row --
    /// and the caller rebuilds at once.
    bool StartOffFrame(Document& doc, bool forced);
    /// The build `StartOffFrame` began, spawned when its worker is done and
    /// the document is still what it was staged from. True while one is out
    /// and on the frame it lands; a build the document outran is dropped.
    bool LandOffFrame(Document& doc);
    /// The document's copy a build converts, the views staged into it; false
    /// when the drawn set cannot be derived.
    bool StageCopy(DocumentState& state, io::WemDocument& staged);
    /// Whether the actor @p doc needs waits for its pose stages to be baked: on
    /// the task thread, the actor on screen playing on, posed live. Begins the
    /// bake; false once it is kept, and where nothing is to bake.
    bool AwaitBake(Document& doc);
    /// The kept bake where it is of @p state as it stands, else null.
    std::shared_ptr<const ::whiteout::models::wem::Document> KeptBake(const DocumentState& state) const;
    /// Drops the bakes of a closed document.
    void DropBakes();
    /// The clip and moment the actor on screen plays, and a new actor sent on
    /// from there.
    std::optional<edit::PoseTime> PlayingAt(const DocumentState& state) const;
    void PlayOn(const DocumentState& state, const edit::PoseTime& at);
    /// `StageCopy` and the options the build converts it with, the view states
    /// it is built with stamped. Pose stages not baked yet: with @p bake, by it.
    bool StageBuild(DocumentState& state, io::WemDocument& staged, io::WemMdxOptions& mdx,
                    const ::whiteout::models::wem::StageHooks& hooks, bool bake = true);
    /// The meshes reshaped since the build drawn again in the actor on screen,
    /// from a fresh conversion and with nothing spawned
    /// (EDIT_MODE_LIVE_GEOMETRY_DESIGN.md §4.3, T1). False, and the rebuild
    /// still owed, where they cannot be.
    bool RedrawReshaped(Document& doc);
    /// The Workshop preview a rebuild of @p state should carry: the state's
    /// serial while one is up, 0 otherwise.
    u32 WantedWorkshopPreview(const DocumentState& state) const;
    /// RebuildActor's share of it: the previewed donor clip transferred into
    /// the staged copy, or Reduce Keys' reduction laid over it; never the buffer.
    void StageWorkshopPreview(DocumentState& state, ::whiteout::models::wem::Document& staged);
    /// Both picks' second half: the donor read, or its refusal said; @p from is
    /// what the panel's tooltip names it by.
    bool AdoptWorkshopDonor(edit::DonorModel donor, const std::string& from);
    /// A finished transfer committed to the session it was made for, unless an
    /// edit came between.
    struct TransferJob;
    void LandTransfer(TransferJob& job);
    /// The Scene Merger's picks' second half: the window opened on the donor,
    /// or with @p quick the model merged on its defaults; or why not.
    bool MergeSceneDonor(edit::DonorModel donor, const std::string& from, bool quick);
    /// @p plan of @p donor merged, one journal entry, the status said.
    bool CommitMergePlan(const edit::DonorModel& donor, const edit::MergePlan& plan, const std::string& from);
    /// The Scene Merger's drag as @p actor's override on the group's helper,
    /// while it runs and until the rebuild after its commit lands; false
    /// when there is none.
    bool FeedSceneDrag(DocumentState& state, renderer::model::Actor& actor);
    /// A tab switch is seen a frame late (plan C46): an open gesture in the
    /// session left is applied into it, and its rebuild waits for the tab.
    void SettleSwitchedAway();
    /// The render mode the active document's scene is in — §2's tie-break
    /// between the two Warcraft III profiles.
    bool IsHd() const;
    /// Lays `noMaterialColor_` on @p actor's geosets that wear no material, and
    /// dims the frozen ones.
    void PaintNoMaterial(const DocumentState& state, renderer::model::Actor& actor) const;
    /// `SolveTPose` without the commit: the solve stored in the document, and
    /// its entry. Empty when the rig has no limb the record can name.
    edit::SkinSetupEdit StoreSolvedTPose();

    /// The entry as far as the gate: what is to be converted. Null, and why on
    /// the status line, for a model it refuses; null for a `.wem` too, whose
    /// copy @p made then holds.
    std::shared_ptr<const EntryInput> BeginEntry(const DocumentState& state, EntryMade& made);
    /// The rest of the entry: the session opened on what was converted, and the
    /// actor drawn from it.
    bool OpenBuffer(Document& doc, EntryMade made);
    /// Opens what `EnterOffFrame` began, once it is done and its tab is up.
    void LandEntry();

    /// The one writer of `Status`.
    void SetStatus(std::string line) {
        status_ = std::move(line);
    }

    renderer::RenderService& service_;
    DocumentManager& documents_;
    PlaybackController& playback_;
    DocumentLoader& loader_;
    /// The app's task thread: a repose dry run past a frame's budget runs
    /// there (EDIT_MODE_REPOSING_PLAN.md §0 row 14), one at a time.
    io::LoadTaskRunner& tasks_;
    bool reportRunning_ = false;
    std::string status_;
    u32 blendMs_ = 0;
    /// The scene time scale `ApplyTimelineSpeed` last wrote.
    f32 timelineScale_ = 1.0f;
    /// What `Repose()` hands back with no document open, so the panel and the
    /// overlay still have somewhere to read. Never shown.
    std::unique_ptr<ReposeState> noDocument_;
    std::unique_ptr<WorkshopState> noWorkshop_;
    /// The session that was active last frame (`EditSession::Serial`).
    u64 activeSession_ = 0;
    Vector3f noMaterialColor_;
    /// Behind a pointer: it holds every workspace's options, which this header
    /// would otherwise hand to everything that includes it.
    std::unique_ptr<edit::EditDefaults> defaults_;
    bool defaultsUnsaved_ = false;
    bool keepDefaults_ = true;
    /// The actor's host deforms: the Test's or Simulate's cloths in Physics;
    /// elsewhere, a clip baked in full detail through its drivers at the
    /// playhead (EDIT_MODE_PHYSICS_CLOTH_DESIGN.md §10.3), @p pose the nodes'.
    void FeedClothDeforms(DocumentState& state, renderer::model::Actor& actor, const edit::NodePose& pose);
    /// The Test's air and blasts onto an `.m3` actor's own cloth, which its
    /// mesh draws while the overlay draws the editor's.
    void FeedNativeCloth(DocumentState& state, renderer::model::Actor& actor);
    /// The soft bodies' share, appended to the cloths': their geosets posed by
    /// the lumps (EDIT_MODE_SOFTBODY_DESIGN.md §10), at rest until a pass moves
    /// them. Fed while the Soft Body tool is up; otherwise a soft geoset is
    /// skinned as it always was.
    /// @p baked a clip: its lumps' baked tracks at @p seconds, where it holds
    /// any. None: the Soft Body tool's own step at its strip's playhead, or
    /// with @p recorded what Simulate's soft pass left at the step it shows.
    void FeedSoftDeforms(DocumentState& state, renderer::model::Actor& actor, const edit::NodePose& pose, u32 baked,
                         f32 seconds, bool recorded = false);
    /// Whether @p clip holds a soft lump's baked track: asked once an edit.
    bool SoftKeysIn(const edit::EditSession& session, u32 clip);
    /// The Soft Body tool's playhead: advanced while it plays, and the actor
    /// pinned to its clip and time, as the Skin strip pins it.
    void TickSoftTool(DocumentState& state, renderer::model::Actor& actor, f32 dt);
    /// What this header names without defining: the core's build in flight and
    /// each group's state (host/edit_document_impl.h). Last, so it goes first:
    /// the workers join while the rest is alive.
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace whiteout::flakes
