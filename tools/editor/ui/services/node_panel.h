#pragma once

// ============================================================================
// The Nodes workspace's right-edge inspector (EDIT_MODE_DESIGN.md §11).
//
// Two tabs, because a node editor asks two different questions:
//
//   * **Create** — what to add, and where to hang it: a type picked by
//     category, as 3ds Max's Create panel picks one, and then placed and sized
//     in the view (ui/services/node_create_tool.h). No selection needed, so a model
//     with nothing selected is not a dead panel.
//   * **Edit** — the base values of the one selected node: its name, its rest
//     transform, its flags, its per-kind payload, the constraints that drive
//     it (ui/services/node_constraints.cpp) and its IK set up
//     (ui/services/ik_section.h). Exactly one node, because
//     "set this field on eleven nodes of four different kinds" is a different
//     feature with a different form, and pretending otherwise is how a panel
//     ends up writing a Light's falloff onto a Bone.
//
// Nothing here knows how to write the tree. Every field goes through
// `edit/node_edits.h`, so a value typed into a box and a value dragged out of a
// gizmo produce the same journal entry and undo identically — which is the seam
// this panel was left blank for.
//
// **One interaction is one journal entry.** A slider reports a change on every
// frame it is held; the write happens live so the picture follows the mouse,
// and the entry is made once, when the widget lets go (§8's shape, `Gesture`
// below).
//
// It overlays the 3D view rather than reflowing it — the scene fills the render
// target and `Viewport` has no sub-rect — which is what the ribbon and the tab
// strip already do. `ui/ui_layout.h` is where that subtraction lives, so the
// view cube knows to stay out of this panel's corner.
// ============================================================================

#include "edit/bone_display.h"
#include "edit/node_edits.h"
#include "edit/node_spread.h"
#include "face/face_fit.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/anim/pose_stage.h>

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace whiteout::flakes::edit {
class EditSession;
}

namespace whiteout::flakes::tools {
class TextureThumbnailCache;
}

namespace whiteout::flakes {

class NodeOverlay;
class CurveEditor;
class IkSection;
struct UiContext;

/// The i18n key naming a node of @p kind, as the inspector's header shows it.
const char* NodeKindKey(::whiteout::models::wem::NodeKind kind);

class NodeInspector {
public:
    /// @p overlay is where a picked type waits for its clicks.
    NodeInspector(UiContext& ctx, NodeOverlay& overlay, CurveEditor& curves);
    ~NodeInspector();

    /// One frame. Draws nothing outside the Nodes workspace.
    ///
    /// Built right after the ribbon so its `WantCaptureMouse` claim is already
    /// established when the node overlay hit-tests.
    void Build();

    /// `--ui-shot` only: pin the panel to one tab, since which tab is up is
    /// ImGui state the harness has no other way to reach. -1 leaves it free.
    void SelectTabForShot(i32 tab) {
        shotTab_ = tab;
    }
    /// Opens the Edit tab on the next frame: a go-to button's jump to a node.
    void ShowEditTab() {
        showEdit_ = true;
    }
    /// F2: the Edit tab, with the picked node's name in hand.
    void BeginRename() {
        showEdit_ = focusName_ = true;
    }
    /// `--ui-shot` only: open ▸ From a clip, whose header is ImGui state too.
    void OpenReposeClipForShot() {
        shotClipOpen_ = true;
    }
    /// `--ui-shot` only: open ▸ T-Pose, for its rows and its Still off list.
    void OpenReposeTPoseForShot() {
        shotTPoseOpen_ = true;
    }
    /// The Effects host's clock for the wave plots (§9.2), asked only while a
    /// plot is open: the emitter's wave clock now and the moments its live
    /// elements read their waves, false when it has none. Nodes has no stage
    /// and sets none; `ClearWaveClock` after the form.
    using WaveClock = std::function<bool(f32& now, std::vector<f32>& reads)>;
    void SetWaveClock(WaveClock clock) {
        waveClock_ = std::move(clock);
    }
    void ClearWaveClock() {
        waveClock_ = nullptr;
    }
    /// `--ui-shot` only: a form's rollouts all closed but the one whose key
    /// ends in @p rollout (`physics`, `noise`, `advanced`, which also turns
    /// Advanced on), so a rollout below the window's height is in the picture.
    void OpenRolloutForShot(std::string rollout) {
        showNulls_ = showNulls_ || rollout == "advanced";
        shotRollout_ = std::move(rollout);
    }

    /// The kind's own form for @p node, drawn into the caller's current
    /// window: the Effects panel hosts the same form (EDIT_MODE_EFFECTS_PLAN.md
    /// C11). Never drawn in the frame `Build` draws, so one gesture serves both.
    void BuildEmbeddedForm(u32 node);
    /// The next form drawn opens its section @p section, scrolls to its field
    /// @p field and marks it, once: catalog keys both, as the form names them.
    void Reveal(const char* section, const char* field) {
        revealSection_ = section;
        revealField_ = field;
    }
    /// What its curve buttons open: the host's own aids open it too.
    CurveEditor& Curves() {
        return curves_;
    }

    /// After the frame: the texture combo's thumbnails it asked for decode.
    void RenderOffscreen();
    /// Free them while the device is alive.
    void Shutdown();

    /// A node as a list entry: its name (or its kind, for one with none) and
    /// its index, because plenty of nodes have no name and several share one.
    static std::string NodeLabel(const edit::wem::NodeTree& tree, u32 node);

    /// The field helpers the payload forms are written in
    /// (node_payload_forms.cpp). Public only so that file's per-kind form
    /// functions can take one; nothing else has a way to build one.
    class Fields;
    /// What a field browses for: a PopcornFX effect, the model a `PREM` emits,
    /// or a FaceFX actor.
    enum class Browse : u8 { Effect, Model, FaceFx };
    /// `--ui-shot` only: the Storage Picker, as @p node's actor field opens it.
    void BrowseActorForShot(u32 node) {
        PickFromStorage(node, Browse::FaceFx);
    }
    /// `--ui-shot` only: the selected event's Which list open, @p search typed.
    void OpenEventPickForShot(std::string search) {
        eventPick_ = true;
        eventShotSearch_ = std::move(search);
    }

private:
    /// What a gesture in flight is writing, and therefore what it journals when
    /// it ends. A payload never moves the rest chain, so the two capture
    /// different things and there is no single "before" that covers both.
    enum class Gesture : u8 { None, Rest, Payload };

    void BuildBody(edit::EditSession& session);
    void BuildCreateTab(edit::EditSession& session, edit::wem::NodeTree& tree);
    void BuildEditTab(edit::EditSession& session, edit::wem::NodeTree& tree, u32 node);
    /// The whole rig's pending repose, not one node's: pose it, solve a
    /// T-pose into it, and make it the rest (EDIT_MODE_REPOSING_DESIGN.md §6).
    void BuildReposeTab(edit::EditSession& session, edit::wem::NodeTree& tree);

    void BuildIdentity(edit::EditSession& session, edit::wem::NodeTree& tree, u32 node);
    void BuildTransform(edit::EditSession& session, edit::wem::NodeTree& tree, u32 node);
    /// What the selected nodes are to the rig (edit/rig_edits.h): role, side,
    /// limb, plant, a twist bone's share and what each rides, a field they do
    /// not share read as mixed and written to every one of them.
    void BuildRig(edit::EditSession& session, edit::wem::NodeTree& tree);
    /// The selected nodes' flags, one step however many they are.
    void BuildFlags(edit::EditSession& session, edit::wem::NodeTree& tree);
    /// How the selected nodes of @p kind, bones or helpers, are drawn
    /// (EDIT_MODE_RIGGING_DESIGN.md §6, §8): @p node's record shown, or the
    /// first's, a field the others do not share read as mixed, and each field
    /// written to every one of them.
    void BuildDisplay(edit::EditSession& session, edit::wem::NodeTree& tree, edit::wem::NodeKind kind, u32 node);
    /// The display gesture's entry, once nothing is held any more.
    void EndDisplayGesture(edit::EditSession& session, const edit::wem::NodeTree& tree);
    /// Which of the document's profiles hold the selected nodes
    /// (edit/profile_mask.h), one box per profile, mixed where they differ.
    void BuildProfiles(edit::EditSession& session, const edit::wem::NodeTree& tree);
    /// The kind's own values. In node_payload_forms.cpp, with the forms.
    void BuildPayload(edit::EditSession& session, edit::wem::NodeTree& tree, u32 node);
    /// `BuildPayload`, or the note saying the drawn profile writes @p node as
    /// a helper.
    void BuildKindForm(edit::EditSession& session, edit::wem::NodeTree& tree, u32 node);
    /// It under the kind's name, with the count of the picked ones it edits.
    void BuildKindSection(edit::EditSession& session, edit::wem::NodeTree& tree, u32 node);
    /// The two safety nets every host of the form runs first: a gesture no
    /// widget holds any more ends, and one opened on another node is dropped.
    void GuardGesture(edit::EditSession& session, const edit::wem::NodeTree& tree, u32 node);
    /// The model's node groups (EDIT_MODE_NODE_GROUPS_DESIGN.md): made from the
    /// selection, each hidden, frozen and seen through as one. In node_group_tab.cpp.
    void BuildGroupsTab(edit::EditSession& session, edit::wem::NodeTree& tree);
    /// The constraints driving @p node, and a new one. In node_constraints.cpp.
    void BuildConstraints(edit::EditSession& session, edit::wem::NodeTree& tree, u32 node);
    /// Constraint @p index's fields; true when an edit changed the list, which
    /// ends the section's frame. @p editing is set while a field is dragged.
    bool BuildConstraint(edit::EditSession& session, edit::wem::NodeTree& tree, u32 node, u32 index,
                         bool& editing);

    /// Capture the state the gesture started from, once. Called on the frame a
    /// widget takes the mouse, not on the frame it first changes a value: a
    /// drag's first frame has already moved the node.
    void BeginGesture(const edit::wem::NodeTree& tree, u32 node, Gesture kind);
    /// Pair that capture with what the tree holds now and journal it. Drops a
    /// gesture that put everything back.
    void EndGesture(edit::EditSession& session, const edit::wem::NodeTree& tree);
    /// `BeginGesture` on the widget just submitted if it took the mouse, and
    /// `EndGesture` if it let go having edited. The two lines every float field
    /// in this panel repeats.
    void TrackGesture(edit::EditSession& session, edit::wem::NodeTree& tree, u32 node,
                      Gesture kind);

    /// Write a discrete change — a checkbox, a combo, a committed name. One
    /// change is one entry, so it journals immediately rather than opening a
    /// gesture that has nothing to wait for.
    void CommitProps(edit::EditSession& session, edit::wem::NodeTree& tree, u32 node,
                     edit::NodeProps props);
    /// A change a kind's form made, as one entry with what it makes on the
    /// other nodes the form is drawn for.
    void CommitForm(edit::EditSession& session, edit::wem::NodeTree& tree, edit::NodePropsEdit edit);

    /// Re-read the scratch a form cannot hold in the document: the rotation in
    /// degrees, and the name being typed. Called when the selection moves, and
    /// whenever the node's own value stopped agreeing with the scratch.
    void SyncScratch(const edit::wem::NodeTree& tree, u32 node);

    UiContext& ctx_;
    NodeOverlay& overlay_;
    i32 shotTab_ = -1;
    bool showEdit_ = false;
    bool focusName_ = false;
    bool shotClipOpen_ = false;
    bool shotTPoseOpen_ = false;
    std::string shotRollout_;
    /// While `BuildEmbeddedForm` draws.
    bool embedded_ = false;
    const char* revealSection_ = nullptr;
    const char* revealField_ = nullptr;
    /// The field `Reveal` last marked, and when: the mark fades out from there.
    const char* markedField_ = nullptr;
    f64 markedAt_ = 0.0;
    WaveClock waveClock_;
    /// Advanced: a StarCraft II property's `nullValue` under its rest value.
    bool showNulls_ = false;
    /// Whether the Reposing tab has actually come up since Reposing went on,
    /// and whether it was the one up the last frame.
    bool sawRepose_ = false;
    bool posedLast_ = false;
    /// Reposing's own state the last frame, so the tab follows the button.
    bool wasOpen_ = false;

    /// The Create tab's category. The form's own values are the tool's
    /// (`NodeCreateTool`), since the click that reads them is in the view.
    i32 category_ = 0;

    // ---- The Edit form's scratch ----
    u32 formNode_ = edit::wem::kInvalidNode;
    /// Degrees. A quaternion has many euler triples, so regenerating them from
    /// the node every frame would make the fields jump mid-drag.
    Vector3f euler_{0, 0, 0};
    std::string nameBuffer_;

    // ---- The gesture in flight ----
    Gesture gesture_ = Gesture::None;
    u32 gestureNode_ = edit::wem::kInvalidNode;
    std::vector<edit::NodeRestState> gestureRest_;
    edit::NodeProps gestureProps_;
    /// The same of each other node the form writes with it.
    std::vector<std::pair<u32, edit::NodeProps>> gestureOthers_;
    /// The nodes the kind's form is drawn for, one or several.
    edit::NodeSpread spread_;
    /// A bone picked for a new emission point, added once the form is drawn:
    /// a node added under it would move the ones it is reading.
    u32 emissionPoint_ = edit::wem::kInvalidNode;

    // ---- The Bone display section's gesture ----
    /// The records before the first write, open until nothing is held: a
    /// drag, a combo's click, or a colour picker's popup alike.
    edit::DisplayRecords displayBefore_;
    bool displayGesture_ = false;
    u64 displaySession_ = 0;
    /// The gradient's two colours, packed as `NodeDisplay::color`: blue at the
    /// top of the hierarchy, green at its ends, until changed.
    u32 gradientFrom_ = 0xFFFF8040u;
    u32 gradientTo_ = 0xFF80E060u;

    /// The Edit tab's IK section: the Animations panel's, set up only.
    std::unique_ptr<IkSection> ik_;

    // ---- A file being browsed for (node_payload_forms.cpp) ----
    /// The Browse buttons: a file from disk, relative to the model's folder,
    /// or from the Storage Picker, which answers a frame or more later. Either
    /// lands in `picked_` for @p node, which its form then commits.
    void PickFromDisk(u32 node, Browse kind);
    /// The model's folder on disk, or empty for one opened from storage.
    std::filesystem::path DiskFolder() const;
    /// Where a file of @p kind is picked from and found: the model's folder,
    /// or for a face the one Edit Mode saved the model into (`FaceFolderOf`).
    std::filesystem::path FolderFor(Browse kind) const;
    void PickFromStorage(u32 node, Browse kind);
    u32 pickNode_ = edit::wem::kInvalidNode;
    bool pickArrived_ = false;
    std::string picked_;
    /// Why the last pick came to nothing, or what the picker is waiting for.
    const char* pickNotice_ = nullptr;
    /// The Visibility guide's free-text exception being typed.
    std::string guideName_;
    /// An event's Which list: what is typed to narrow it, and a category
    /// change asking for it to open; and its code field's text while typed.
    std::string eventSearch_;
    std::string eventShotSearch_;
    bool eventPick_ = false;
    std::string eventCode_;
    u32 eventCodeNode_ = edit::wem::kInvalidNode;
    /// What the open Which list found, kept while its query and rows stand: a
    /// search of the game's 42,000 sounds is no per-frame cost.
    std::vector<u32> eventFound_;
    std::string eventFoundQuery_;
    const void* eventFoundRows_ = nullptr;
    usize eventFoundCount_ = 0;
    u8 eventFoundCategory_ = 0;
    /// The StarCraft II pickers' lists (`io::ReadSc2EventLists`), read on a
    /// task for the install the session reads the first time a form asks.
    struct Sc2Lists;
    std::shared_ptr<Sc2Lists> sc2Lists_;

    /// The FaceFX actor at a node's path, read through FrostFace from the
    /// document's own provider as the game opens it
    /// (`face::Warcraft3RigCandidates`), and how it fits the model.
    struct FaceActor {
        std::string path;
        const void* provider = nullptr;
        u32 serial = 0;
        bool read = false;
        std::string opened; ///< The file that opened; empty when none did.
        /// The rig read from it; null where the file is not an actor
        /// FrostFace reads, as the game takes nothing from it.
        std::shared_ptr<const face::FaceRigFile> rig;
        std::string error; ///< Why FrostFace refused the file that opened.
        face::RigSummary summary;
        std::vector<face::BoneRest> rests;
        /// Against the edited model, re-planned when the session moves.
        face::RigFit fit;
        /// The file this model's Regenerate writes (`edit::IsOwnFaceFxActor`):
        /// the one a re-bind in Nodes is carried for (the user's Q3).
        bool own = false;
        u64 fitSession = 0;
        u32 fitGeneration = ~0u;
        u32 fitRevision = ~0u;
        u32 fitNumbering = ~0u;
        /// What the last save as WFD did.
        std::string notice;
        bool noticeFailed = false;
    };
    /// Read again only when the path, the document or `faceActorSerial_`
    /// moved, and fitted again when the session did.
    FaceActor& ReadFaceActor(edit::EditSession& session, const std::string& path);
    FaceActor faceActor_;
    /// Moved by a save as WFD, which may rewrite the file the path names.
    u32 faceActorSerial_ = 0;
    /// A game's actor was just picked: the form asks to save it as WFD.
    bool faceAskWfd_ = false;

    // ---- The forms' texture thumbnails and keyed chips (EDIT_MODE_EFFECTS_DESIGN.md §7.4) ----
    /// The thumbnail cache, begun for the frame on its first use in it.
    tools::TextureThumbnailCache* Thumbnails();
    std::unique_ptr<tools::TextureThumbnailCache> thumbnails_;
    const void* thumbnailsProvider_ = nullptr;
    u64 thumbnailsFrame_ = 0;
    /// Scale the track's factor, as typed.
    f32 trackFactor_ = 1.0f;
    /// Where a keyed chip opens its track.
    CurveEditor& curves_;

    // ---- The Groups tab (node_group_tab.cpp) ----
    /// The name the next group is made with; empty makes the next "GroupNNN".
    std::string groupName_;
    /// The group whose name is being typed, and the text; focused once.
    u32 renameGroup_ = edit::wem::kInvalidIndex;
    std::string renameBuffer_;
    bool renameFocus_ = false;

    // ---- The Constraints section (node_constraints.cpp) ----
    /// The constraint whose weight is being dragged, as it stands mid-drag.
    edit::wem::PoseStage constraintDraft_;
    bool constraintEditing_ = false;
};

} // namespace whiteout::flakes
