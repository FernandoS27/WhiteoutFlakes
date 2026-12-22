#include "ui/services/node_wheel.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "documents/repose_state.h"
#include "edit/anim_cycle.h"
#include "edit/anim_key_ops.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/node_clipboard.h"
#include "edit/node_create.h"
#include "edit/node_emphasis.h"
#include "edit/node_group_edits.h"
#include "edit/pose_library.h"
#include "edit/rig_edits.h"
#include "edit/rig_repose.h"
#include "edit/timeline_state.h"
#include "edit/tpose_edits.h"
#include "edit/wheel_commands.h"
#include "localization.h"
#include "ui/form_kit.h"
#include "ui/services/node_list_window.h"
#include "ui/services/node_overlay.h"
#include "ui/ui_context.h"
#include "ui/ui_metrics.h"
#include "ui/workspaces/animations/animation_timeline.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <span>
#include <string>
#include <utility>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

using tools::WheelItem;
// What a sector or row runs, and `Show ▸`'s rows: edit/wheel_commands.h,
// beside the half of the commands that may preview (§11.4).
using namespace edit::wheel;

/// `Rig ▸`'s twist rows, in order: what each writes to `NodeRig::twistShare`.
constexpr f32 kTwistShareOf[] = {0.0f, -1.0f, 0.25f, 0.5f, 0.75f, 1.0f};
static_assert(std::size(kTwistShareOf) == kRigCommandCount - kRigTwist0);

using form_kit::T;

/// A sector that this workspace does not offer: it draws nothing and refuses,
/// so every other direction stays where the user last found it. Absent rather
/// than dimmed (C4) — a labelled sector that can never fire is noise, and a ring
/// that closed up around it would move the seven that can.
WheelItem Absent() {
    return WheelItem{ui::Icon::None, "", false, false, nullptr};
}

WheelItem Sector(ui::Icon icon, const char* key, bool enabled, const char* note = nullptr) {
    return WheelItem{icon, T(key), enabled, false, note};
}

/// A sector that opens a second ring. Named for what it draws rather than for
/// `NodeWheel::Submenu`, which it would otherwise shadow inside every member.
WheelItem Opens(ui::Icon icon, const char* key, bool enabled, const char* note = nullptr) {
    return WheelItem{icon, T(key), enabled, true, note};
}

/// The wheel's submenu, as the command layer names the menu an id is from.
Menu MenuOf(NodeWheel::Submenu submenu) {
    switch (submenu) {
    case NodeWheel::Submenu::Copy:
        return Menu::Copy;
    case NodeWheel::Submenu::SelectByKind:
        return Menu::SelectByKind;
    case NodeWheel::Submenu::Create:
        return Menu::Create;
    case NodeWheel::Submenu::Show:
        return Menu::Show;
    case NodeWheel::Submenu::Pose:
        return Menu::Pose;
    case NodeWheel::Submenu::Animate:
        return Menu::Animate;
    case NodeWheel::Submenu::Rig:
        return Menu::Rig;
    case NodeWheel::Submenu::Repose:
        return Menu::Repose;
    case NodeWheel::Submenu::None:
        break;
    }
    return Menu::Ring;
}

/// Create ▸'s row past the types, whose ids are a `CreateTool` each.
constexpr u32 kCreateCameraFromView = static_cast<u32>(edit::CreateTool::Count);

/// The Display group's eight filters, in the order Show ▸ and Select by Kind ▸
/// list them — which is `NodeKindGroup`'s own order.
constexpr std::array<const char*, static_cast<usize>(edit::NodeKindGroup::Count)> kGroupKeys = {
    "edit.show.bones",    "edit.show.helpers", "edit.show.attachments", "edit.show.lights",
    "edit.show.cameras",  "edit.show.emitters", "edit.show.events",     "edit.show.collision",
};

/// The popup's half of a command list: what it draws, whether it opens a
/// second ring or stays up. The id is carried back at the same index.
std::vector<WheelEntry> EntriesOf(const std::vector<NodeWheel::Command>& commands) {
    std::vector<WheelEntry> entries;
    entries.reserve(commands.size());
    for (const NodeWheel::Command& command : commands)
        entries.push_back(WheelEntry{command.item, static_cast<u8>(command.opens), command.id, command.sticky});
    return entries;
}

} // namespace

NodeWheel::NodeWheel(UiContext& ctx, NodeOverlay& overlay, NodeListWindow& list)
    : ctx_(ctx), overlay_(overlay), list_(list) {}

namespace {

/// The clipboard's pose as @p tree numbers its nodes: each copied node paired
/// with the node of its name here, @p unmatched counting the ones with none.
wem::SavedPose PairedByName(const edit::PoseCopy& copy, std::span<const std::string> names, const wem::NodeTree& tree,
                            u32* unmatched) {
    wem::SavedPose paired;
    u32 missing = 0;
    for (usize i = 0; i < copy.nodes.size() && i < names.size(); ++i) {
        const u32 from = copy.nodes[i];
        u32 here = wem::kInvalidNode;
        for (u32 n = 0; n < tree.size() && here == wem::kInvalidNode; ++n)
            if (tree.nodes[n].name == names[i])
                here = n;
        if (here == wem::kInvalidNode || from >= copy.pose.t.size()) {
            ++missing;
            continue;
        }
        paired.nodes.push_back(here);
        paired.locals.push_back(wem::Transform{copy.pose.t[from], copy.pose.r[from], copy.pose.s[from]});
    }
    if (unmatched)
        *unmatched = missing;
    return paired;
}

} // namespace

bool NodeWheel::SameRigCopy(const edit::EditSession& session) const {
    return !poseCopy_.empty() && poseSession_ == &session && poseModel_ == session.ModelIndex() &&
           poseNumbering_ == session.Numbering();
}

bool NodeWheel::CanPastePose(const edit::EditSession& session) const {
    if (poseCopy_.empty())
        return false;
    return SameRigCopy(session) || !PairedByName(poseCopy_, poseNames_, *session.Nodes(), nullptr).nodes.empty();
}

bool NodeWheel::StructuralEdits() const {
    // Animations already gets the ribbon's Selection group without Delete, for
    // the same reason: here Del erases keys, and nodes are made, copied,
    // relinked and deleted in Nodes (C4).
    return ctx_.app.Documents().ActiveState().workspace == Workspace::Nodes;
}

void NodeWheel::BuildRing(Ring ring, std::vector<Command>& out, i32& sectors) const {
    const edit::EditSession* session = ctx_.app.Edit().Session();
    const edit::NodeViewOptions& view = session->View();
    const bool structural = StructuralEdits();
    const bool any = !session->Selection().Empty();
    out.clear();

    if (ring == Ring::Selection) {
        // N, then clockwise (§2). A sector's DIRECTION is the thing a user
        // learns, so the eight slots are the same in both workspaces and the
        // ones Nodes alone offers go empty rather than closing up.
        // N: Copy in Nodes, Pose in Animations — the slot Nodes alone used,
        // so no Nodes user loses a learnt direction (§11.2).
        out.push_back(structural
                          ? Command{Opens(ui::Icon::Duplicate, "edit.wheel.copy", true), Submenu::Copy, 0}
                          : Command{Opens(ui::Icon::Pose, "edit.wheel.pose", true), Submenu::Pose,
                                    0});
        out.push_back({Sector(ui::Icon::Link, "edit.wheel.expand_chain", true), Submenu::None,
                       kExpandChain});
        out.push_back({Sector(ui::Icon::Nodes, "edit.wheel.select_subtree", true), Submenu::None,
                       kSelectSubtree});
        out.push_back({Sector(ui::Icon::SelectInvert, "edit.wheel.select_inverse", true), Submenu::None,
                       kSelectInverse});
        out.push_back({Sector(ui::Icon::Hidden, "edit.wheel.hide", true), Submenu::None, kHide});
        out.push_back({Sector(ui::Icon::Frozen, "edit.wheel.freeze", true), Submenu::None, kFreeze});
        out.push_back({Sector(ui::Icon::Isolate, "edit.wheel.isolate", true), Submenu::None,
                       kIsolate});
        out.push_back({Sector(ui::Icon::Extents, "edit.wheel.frame", true), Submenu::None,
                       kFrameSelection});
        sectors = static_cast<i32>(out.size());

        out.push_back({Sector(ui::Icon::SelectAll, "edit.wheel.select_all", true), Submenu::None,
                       kSelectAll});
        out.push_back({Sector(ui::Icon::SelectNone, "edit.wheel.clear", true), Submenu::None,
                       kSelectNone});
        // The pick-walk, for the hand that is already on the mouse
        // (§10.1). Rows rather than sectors: the eight directions are learnt
        // and these two arrived late, and a walk is aimed at by name.
        out.push_back({Sector(ui::Icon::None, "edit.wheel.select_parent", true,
                              T("edit.wheel.select_parent.note")),
                       Submenu::None, kSelectParent});
        out.push_back({Sector(ui::Icon::None, "edit.wheel.select_child", true,
                              T("edit.wheel.select_child.note")),
                       Submenu::None, kSelectChild});
        // Rig ▸, beside the walk, as a row: no learnt direction moves for it
        // (EDIT_MODE_AUTO_IK_PLAN.md A3).
        out.push_back({Opens(ui::Icon::None, "edit.wheel.rig", true), Submenu::Rig, 0});
        // Show ▸ here too, a row for the same reason: its emphasis rows are
        // all about a selection, and the empty ring is the one that opens
        // without one (VIEWPORT_MENU_REDESIGN.md §8.3).
        out.push_back({Opens(ui::Icon::None, "edit.wheel.show", true), Submenu::Show, 0});
        // Repose ▸ beside it while the mode is armed, a row for the same reason.
        if (structural && ctx_.app.Edit().Repose().open)
            out.push_back({Opens(ui::Icon::TPose, "edit.wheel.repose", true), Submenu::Repose, 0});
        // See-Through, a row: the eight directions are learnt, and it is a
        // toggle the user aims at by name.
        WheelItem seeThrough = Sector(ui::Icon::SeeThrough, "edit.wheel.see_through", true);
        seeThrough.check = edit::SelectionSeeThrough(view, session->Selection()) ? tools::WheelCheck::On
                                                                                   : tools::WheelCheck::Off;
        out.push_back({seeThrough, Submenu::None, kSeeThrough});
        if (structural) {
            out.push_back({Sector(ui::Icon::None, "edit.wheel.group", any), Submenu::None, kGroup});
            out.push_back({Sector(ui::Icon::Link, "edit.link", any), Submenu::None, kLink});
            out.push_back({Sector(ui::Icon::Unlink, "edit.unlink", any), Submenu::None, kUnlink});
            out.push_back({Sector(ui::Icon::Delete, "edit.delete", any), Submenu::None, kDelete});
        }
        return;
    }

    out.push_back({Sector(ui::Icon::SelectAll, "edit.wheel.select_all", true), Submenu::None,
                   kSelectAll});
    out.push_back({Opens(ui::Icon::Nodes, "edit.wheel.select_by_kind", true),
                   Submenu::SelectByKind, 0});
    out.push_back({Sector(ui::Icon::Hidden, "edit.wheel.unhide_all", !view.hidden.Empty()),
                   Submenu::None, kUnhideAll});
    out.push_back({Sector(ui::Icon::Frozen, "edit.wheel.unfreeze_all", !view.frozen.Empty()),
                   Submenu::None, kUnfreezeAll});
    // Create's slot opens Animate in Animations, for the same reason.
    out.push_back(structural
                      ? Command{Opens(ui::Icon::Edit, "edit.wheel.create", true), Submenu::Create, 0}
                      : Command{Opens(ui::Icon::Animation, "edit.wheel.animate", true),
                                Submenu::Animate, 0});
    out.push_back({Sector(ui::Icon::List, "edit.wheel.select_list", !list_.IsOpen()),
                   Submenu::None, kSelectList});
    out.push_back({Sector(ui::Icon::Extents, "edit.wheel.frame_all", true), Submenu::None,
                   kFrameAll});
    out.push_back({Opens(ui::Icon::Cube, "edit.wheel.show", true), Submenu::Show, 0});
    sectors = static_cast<i32>(out.size());
    out.push_back({Sector(ui::Icon::SeeThrough, "edit.wheel.clear_see_through", !view.seeThrough.Empty()),
                   Submenu::None, kClearSeeThrough});
    // A row: the eight directions are learnt, and a paste wants nothing selected.
    if (structural) {
        const bool copied = !edit::SharedNodeClipboard().empty();
        out.push_back({Sector(ui::Icon::Paste, "edit.wheel.paste", copied, copied ? nullptr : T("edit.wheel.paste.none")),
                       Submenu::None, kPaste});
    }
}

void NodeWheel::AddListRows(const std::vector<edit::ShowListRow>& rows, std::vector<Command>& out) {
    showLabels_.clear();
    // The items point INTO these strings: no growth past here.
    showLabels_.reserve(rows.size());
    for (const edit::ShowListRow& row : rows) {
        // "Depth: Ghost" rather than "Ghost": the list is one column and a
        // bare value would not say what it is a value of.
        std::string text = row.group ? std::string(T(row.group)) + ": " : std::string();
        if (row.number >= 0) {
            char label[64];
            std::snprintf(label, sizeof(label), T(row.key), row.number);
            text += label;
        } else {
            text += T(row.key);
        }
        showLabels_.push_back(std::move(text));
        out.push_back({WheelItem{ui::Icon::None, showLabels_.back().c_str(), true, false, nullptr,
                                 row.on ? tools::WheelCheck::On : tools::WheelCheck::Off},
                       Submenu::None, row.id, true});
    }
}

void NodeWheel::BuildSubmenu(Submenu submenu, std::vector<Command>& out, i32& sectors) {
    const edit::EditSession* session = ctx_.app.Edit().Session();
    out.clear();
    switch (submenu) {
    case Submenu::Copy: {
        // Warcraft III faces +X with +Y to the left, so a character's own
        // mirror is Y (`skinning/mirror.h`); X and Z are offered because a
        // model is not always a character. The copies take their sources'
        // animation, mirrored with them (EDIT_MODE_WHEEL_PLAN.md W6).
        out.push_back({WheelItem{ui::Icon::Duplicate, T("edit.wheel.copy.plain"), true, false},
                       Submenu::None, kCopyPlain});
        out.push_back({WheelItem{ui::Icon::Duplicate, T("edit.wheel.copy.mirror_y"), true, false},
                       Submenu::None, kCopyMirrorY});
        out.push_back({WheelItem{ui::Icon::Duplicate, T("edit.wheel.copy.mirror_x"), true, false},
                       Submenu::None, kCopyMirrorX});
        out.push_back({WheelItem{ui::Icon::Duplicate, T("edit.wheel.copy.mirror_z"), true, false},
                       Submenu::None, kCopyMirrorZ});
        // The clipboard's, for a paste here or in another model.
        out.push_back({WheelItem{ui::Icon::Copy, T("edit.wheel.copy.clipboard"), true, false,
                                 T("edit.wheel.copy.clipboard.note")},
                       Submenu::None, kCopyToClipboard});
        out.push_back({WheelItem{ui::Icon::Paste, T("edit.wheel.paste"), !edit::SharedNodeClipboard().empty(), false,
                                 edit::SharedNodeClipboard().empty() ? T("edit.wheel.paste.none") : nullptr},
                       Submenu::None, kPaste});
        sectors = static_cast<i32>(out.size());
        return;
    }
    case Submenu::SelectByKind:
    case Submenu::Show: {
        const edit::NodeViewOptions& view = session->View();
        const bool showing = submenu == Submenu::Show;
        for (u32 g = 0; g < static_cast<u32>(edit::NodeKindGroup::Count); ++g) {
            const auto group = static_cast<edit::NodeKindGroup>(g);
            // Show ▸ is a set of toggles, so a row that is already on still
            // fires — it turns the family off. It says which way it is thrown,
            // and it STAYS UP, because turning three families off is one
            // decision and was three right clicks (§11.1).
            const bool on = edit::GroupShown(view, group);
            const bool enabled = showing || on;
            const auto check = showing ? (on ? tools::WheelCheck::On : tools::WheelCheck::Off)
                                       : tools::WheelCheck::None;
            out.push_back({WheelItem{ui::Icon::None, T(kGroupKeys[g]), enabled, false, nullptr,
                                     check},
                           Submenu::None, g, showing});
        }
        sectors = static_cast<i32>(out.size());
        if (!showing)
            return;

        // Everything past here is a LIST row, under the eight sectors: the
        // filters are the most used thing in the menu and none of them may
        // move, and the list is exactly what does not earn a direction (W§6).
        //
        // All sticky and all pipped. A radio group draws `On` for the member
        // that is current and `Off` for the others, which is what makes three
        // rows read as one choice rather than three switches. The rows are
        // `edit::ShowRows`', which the viewport bar and the Skin wheel read too.
        AddListRows(edit::ShowRows(view), out);
        return;
    }
    case Submenu::Create: {
        // Every type the profile offers, as the Create panel lists them and
        // under the same names (`CreateToolNameKey`). A ring rather than the
        // panel's categories: a click here arms the very same tool.
        for (u32 t = 0; t < static_cast<u32>(edit::CreateTool::Count); ++t) {
            const auto tool = static_cast<edit::CreateTool>(t);
            if (!edit::ToolOffered(session->DrawnProfile(), tool))
                continue;
            out.push_back({WheelItem{ui::Icon::Edit, T(edit::CreateToolNameKey(tool)), true, false,
                                     nullptr},
                           Submenu::None, t});
        }
        sectors = static_cast<i32>(out.size());
        // A camera from the view, under the types: a row, since it places
        // nothing and so arms nothing.
        if (edit::ToolOffered(session->DrawnProfile(), edit::CreateTool::Camera))
            out.push_back({WheelItem{ui::Icon::None, T("viewport.view.create_camera"), true, false, nullptr},
                           Submenu::None, kCreateCameraFromView});
        return;
    }
    case Submenu::Pose: {
        // The selection, at the playhead (§11.2). Not sticky: each is a thing
        // done once, and the ring closing says it was.
        const edit::EditSession& here = *session;
        const edit::TimelineState& timeline = here.Timeline();
        const bool keyable = timeline_->CanSetKey();
        setKeyNote_ = keyable ? std::string() : overlay_.KeyRefusalText(here, edit::KeyTool::Move);
        const u32 at = timeline.ms;
        const bool keyedHere =
            !edit::KeysAt(here.Document(), here.ModelIndex(), timeline.clip, here.Selection().Nodes(),
                          timeline.filter, std::span<const u32>(&at, 1))
                 .empty();
        out.push_back({Sector(ui::Icon::KeyedOnly, "timeline.set_key", keyable,
                              setKeyNote_.empty() ? nullptr : setKeyNote_.c_str()),
                       Submenu::None, kPoseSetKey});
        // Copy Key opens a window (§10.7): the one sector here that never
        // previews, and closes the ring because a dialog is taking over.
        out.push_back({Sector(ui::Icon::AddKey, "edit.wheel.pose.create_key", true), Submenu::None,
                       kPoseCreateKey});
        out.push_back({Sector(ui::Icon::Copy, "edit.wheel.pose.copy", true), Submenu::None,
                       kPoseCopy});
        const bool pasteable = CanPastePose(here);
        // From another tab or model the copy pairs by name, and says how well.
        pasteNote_.clear();
        if (pasteable && !SameRigCopy(here)) {
            u32 unmatched = 0;
            const usize paired = PairedByName(poseCopy_, poseNames_, *here.Nodes(), &unmatched).nodes.size();
            char note[160];
            i18n::Format(note, sizeof(note), "edit.wheel.pose.paste_by_name", static_cast<int>(paired),
                         static_cast<int>(unmatched));
            pasteNote_ = note;
        }
        out.push_back({Sector(ui::Icon::Pose, "edit.wheel.pose.paste", pasteable,
                              pasteable ? (pasteNote_.empty() ? nullptr : pasteNote_.c_str())
                                        : T("edit.wheel.pose.nothing_copied")),
                       Submenu::None, kPosePaste});
        out.push_back({Sector(ui::Icon::Delete, "edit.wheel.pose.delete_here", keyedHere,
                              keyedHere ? nullptr : T("edit.wheel.pose.no_key_here")),
                       Submenu::None, kPoseDeleteHere});
        // A breakdown held at the pointer (EDIT_MODE_ANIMATION_NEXT_PLAN.md
        // P1), and the pose at the playhead onto the other side (P2): the
        // selection's, or every bone's with none.
        out.push_back({Sector(ui::Icon::Curve, "edit.wheel.pose.tween", keyable,
                              setKeyNote_.empty() ? nullptr : setKeyNote_.c_str()),
                       Submenu::None, kPoseTween});
        out.push_back({Sector(ui::Icon::Symmetry, "edit.wheel.pose.mirror", keyable,
                              setKeyNote_.empty() ? nullptr : setKeyNote_.c_str()),
                       Submenu::None, kPoseMirror});
        // A foot or a hand held over the timeline's range (K4): a window.
        out.push_back({Sector(ui::Icon::Pin, "edit.wheel.pose.hold", keyable,
                              setKeyNote_.empty() ? nullptr : setKeyNote_.c_str()),
                       Submenu::None, kPoseHold});
        sectors = static_cast<i32>(out.size());
        return;
    }
    case Submenu::Animate: {
        // The posing aids: all view state, all sticky and pipped, so turning
        // the trail on and ghosts to 2 is one right click (§11.2). Every one
        // previews, which is the point of pointing at it.
        const edit::NodeViewOptions& view = session->View();
        const auto aid = [&](const char* key, u32 id, bool on) {
            out.push_back({WheelItem{ui::Icon::None, T(key), true, false, nullptr,
                                     on ? tools::WheelCheck::On : tools::WheelCheck::Off},
                           Submenu::None, id, true});
        };
        aid("edit.wheel.animate.trail", kAnimateTrail, view.motionTrail);
        aid("edit.wheel.animate.ghosts_off", kAnimateGhosts0, view.ghostPoses == 0);
        aid("edit.wheel.animate.ghosts_1", kAnimateGhosts1, view.ghostPoses == 1);
        aid("edit.wheel.animate.ghosts_2", kAnimateGhosts2, view.ghostPoses == 2);
        aid("edit.wheel.animate.pips", kAnimatePips, view.channelPips);
        aid("edit.wheel.animate.ring", kAnimateRing, view.keyedRing);
        // A drag on one side keys the other too (K7): off by default.
        out.push_back({WheelItem{ui::Icon::None, T("edit.wheel.animate.mirror"), true, false, nullptr,
                                 session->Gizmo().mirrorDrag ? tools::WheelCheck::On : tools::WheelCheck::Off},
                       Submenu::None, kAnimateMirrorDrag, true});
        sectors = static_cast<i32>(out.size());
        // More ghosts, their spacing and their style (P5): list rows, the
        // bar's Show rows again, so no learnt direction moves.
        AddListRows(edit::AnimateRows(view), out);
        return;
    }
    case Submenu::Repose: {
        // On the limbs the selection touches; a joint of no limb has none.
        const wem::Model& model = session->Document().models[session->ModelIndex()];
        // The limb verbs are the T-pose's, hidden where it is.
        if (!edit::TPoseRigRefusal(model)) {
            const bool limbs = !edit::TPoseLimbJoints(model, session->Selection().Nodes()).empty();
            const char* note = limbs ? nullptr : T("edit.wheel.repose.no_limb");
            out.push_back({Sector(ui::Icon::Link, "edit.wheel.repose.match", limbs, note), Submenu::None, kReposeMatch});
            out.push_back({Sector(ui::Icon::Symmetry, "edit.wheel.repose.mirror", limbs, note), Submenu::None, kReposeMirror});
            out.push_back({Sector(ui::Icon::Straighten, "edit.wheel.repose.straighten", limbs, note), Submenu::None,
                           kReposeStraighten});
        }
        out.push_back({Sector(ui::Icon::Restart, "edit.wheel.repose.zero", !session->Selection().Empty()),
                       Submenu::None, kReposeZero});
        sectors = static_cast<i32>(out.size());
        return;
    }
    case Submenu::Rig: {
        // The primary's record ticks the rows: a correction is made looking at
        // one node, and applies to every one selected.
        const wem::NodeTree& tree = *session->Nodes();
        const u32 primary = session->Selection().Primary();
        const wem::NodeRig rig = primary < tree.size() ? tree.nodes[primary].rig : wem::NodeRig{};
        bool riding = false;
        for (const u32 node : session->Selection().Nodes())
            riding = riding || (node < tree.size() && tree.nodes[node].rig.ridesWith < tree.size());
        out.push_back({Sector(ui::Icon::Nodes, "edit.wheel.rig.detect", true), Submenu::None, kRigDetect});
        out.push_back({Sector(ui::Icon::Link, "edit.wheel.rig.rides", true), Submenu::None, kRigRides});
        out.push_back({Sector(ui::Icon::Unlink, "edit.wheel.rig.not_riding", riding), Submenu::None,
                       kRigNotRiding});
        sectors = static_cast<i32>(out.size());

        // Rows, sticky and pipped like Show ▸'s: "Role: Body" rather than a
        // bare "Body", because the list is one column and a bare value would
        // not say what it is a value of.
        static constexpr const char* kSides[] = {"rig.side.left", "rig.side.centre", "rig.side.right"};
        static constexpr wem::RigSide kSideOf[] = {wem::RigSide::Left, wem::RigSide::Centre,
                                                   wem::RigSide::Right};
        // In the enum's order: Goal and Pole, an IK stage's controls which no
        // file is written with (EDIT_MODE_ANIMATION_NEXT_PLAN.md K2), then Digit,
        // appended after them (EDIT_MODE_TPOSE_NEXT_PLAN.md N1).
        static constexpr const char* kRoles[] = {"rig.role.none",  "rig.role.body",  "rig.role.spine",
                                                 "rig.role.neck",  "rig.role.head",  "rig.role.clavicle",
                                                 "rig.role.upper", "rig.role.lower", "rig.role.hock",
                                                 "rig.role.end",   "rig.role.toe",   "rig.role.twist",
                                                 "rig.role.pad",   "rig.role.prop",  "rig.role.goal",
                                                 "rig.role.pole",  "rig.role.digit"};
        static_assert(std::size(kRoles) == kRigLimb0 - kRigRole0);
        static constexpr const char* kLimbs[] = {"rig.limb.other", "rig.limb.arm", "rig.limb.leg"};
        static constexpr const char* kPlants[] = {"rig.plant.by_role", "rig.plant.on_ground",
                                                  "rig.plant.always", "rig.plant.free"};
        rigLabels_.clear();
        rigLabels_.reserve(3 + std::size(kRoles) + 3 + 4 + 6);
        struct Row {
            u32 id;
            bool on;
        };
        std::vector<Row> rows;
        const auto named = [&](const char* group, const char* value, u32 id, bool on) {
            rigLabels_.push_back(std::string(T(group)) + ": " + T(value));
            rows.push_back({id, on});
        };
        for (u32 i = 0; i < 3; ++i)
            named("edit.wheel.rig.side", kSides[i], kRigSide0 + i, rig.side == kSideOf[i]);
        for (u32 i = 0; i < std::size(kRoles); ++i)
            named("edit.wheel.rig.role", kRoles[i], kRigRole0 + i, static_cast<u32>(rig.role) == i);
        for (u32 i = 0; i < 3; ++i)
            named("edit.wheel.rig.limb", kLimbs[i], kRigLimb0 + i, static_cast<u32>(rig.limb) == i);
        for (u32 i = 0; i < 4; ++i)
            named("edit.wheel.rig.plant", kPlants[i], kRigPlant0 + i, static_cast<u32>(rig.plant) == i);
        if (rig.role == wem::RigRole::Twist) {
            static constexpr const char* kTwists[] = {"rig.twist.animations", "rig.twist.none", "rig.twist.25",
                                                      "rig.twist.50", "rig.twist.75", "rig.twist.100"};
            for (u32 i = 0; i < std::size(kTwists); ++i)
                named("edit.wheel.rig.twist", kTwists[i], kRigTwist0 + i, rig.twistShare == kTwistShareOf[i]);
        }
        for (usize i = 0; i < rows.size(); ++i)
            out.push_back({WheelItem{ui::Icon::None, rigLabels_[i].c_str(), true, false, nullptr,
                                     rows[i].on ? tools::WheelCheck::On : tools::WheelCheck::Off},
                           Submenu::None, rows[i].id, true});
        return;
    }
    case Submenu::None:
        sectors = 0;
        return;
    }
}

void NodeWheel::Run(Submenu from, u32 id) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    wem::NodeTree* tree = session ? session->Nodes() : nullptr;
    if (!tree)
        return;
    // The view and the selection first, through the function the preview runs
    // too: what a sector showed while pointed at is what it does when fired.
    if (edit::ApplyViewCommand(*tree, MenuOf(from), id, session->View(), session->Selection()))
        return;
    if (from == Submenu::Animate && id == kAnimateMirrorDrag) {
        session->Gizmo().mirrorDrag = !session->Gizmo().mirrorDrag;
        return;
    }
    if (from == Submenu::Create) {
        if (id == kCreateCameraFromView)
            overlay_.CreateCameraFromView();
        else
            overlay_.BeginCreate(static_cast<edit::CreateTool>(id));
        return;
    }
    if (from == Submenu::Repose) {
        ctx_.app.Edit().ReposeVerb(static_cast<ReposeCommand>(id));
        return;
    }
    if (from == Submenu::Rig) {
        wem::Model& model = session->Document().models[session->ModelIndex()];
        const std::vector<u32> nodes = session->Selection().Nodes();
        if (id == kRigDetect) {
            session->Commit(edit::DetectAgain(session->Document(), session->ModelIndex()));
        } else if (id == kRigRides) {
            overlay_.BeginRidePick();
        } else if (id == kRigNotRiding) {
            session->Commit(edit::SetRig(model, nodes, edit::RigField::RidesWith, wem::kInvalidNode));
        } else if (id < kRigRole0) {
            static constexpr wem::RigSide kSideOf[] = {wem::RigSide::Left, wem::RigSide::Centre,
                                                       wem::RigSide::Right};
            session->Commit(edit::SetRig(model, nodes, edit::RigField::Side,
                                         static_cast<u32>(kSideOf[id - kRigSide0])));
        } else if (id < kRigLimb0) {
            session->Commit(edit::SetRig(model, nodes, edit::RigField::Role, id - kRigRole0));
        } else if (id < kRigPlant0) {
            session->Commit(edit::SetRig(model, nodes, edit::RigField::Limb, id - kRigLimb0));
        } else if (id < kRigTwist0) {
            session->Commit(edit::SetRig(model, nodes, edit::RigField::Plant, id - kRigPlant0));
        } else if (id < kRigCommandCount) {
            session->Commit(edit::SetTwistShare(model, nodes, kTwistShareOf[id - kRigTwist0]));
        }
        return;
    }
    if (from == Submenu::Pose) {
        wem::Document& document = session->Document();
        const u32 model = session->ModelIndex();
        const edit::TimelineState& timeline = session->Timeline();
        const edit::PoseTime when = ctx_.app.Edit().PlayheadTime();
        switch (static_cast<PoseCommand>(id)) {
        case kPoseSetKey:
            timeline_->SetKey();
            return;
        case kPoseCreateKey:
            ctx_.createKeyRequested = true;
            return;
        case kPoseCopy:
            poseCopy_ = edit::PoseCopy{edit::PoseNodes(document, model, when),
                                       session->Selection().Nodes()};
            poseNames_.clear();
            for (const u32 node : poseCopy_.nodes)
                poseNames_.push_back(node < session->Nodes()->size() ? session->Nodes()->nodes[node].name
                                                                     : std::string());
            poseSession_ = session;
            poseModel_ = model;
            poseNumbering_ = session->Numbering();
            return;
        case kPosePaste:
            // Copy Key with the clipboard for its source (§10.7): the same
            // write, the same two rules, one entry. From another rig, the
            // nodes paired by name, keyed as a saved pose is (P3).
            if (SameRigCopy(*session))
                session->Commit(edit::CreateKeys(document, model, timeline.clip, poseCopy_.nodes,
                                                 timeline.filter, timeline.ms, poseCopy_.pose,
                                                 edit::PoseNodes(document, model, when)));
            else if (CanPastePose(*session))
                session->Commit(edit::ApplyPose(document, model, timeline.clip, timeline.ms,
                                                PairedByName(poseCopy_, poseNames_, *session->Nodes(), nullptr), {},
                                                1.0f, std::nullopt));
            return;
        case kPoseDeleteHere: {
            const u32 at = timeline.ms;
            const std::vector<edit::KeyRef> keys =
                edit::KeysAt(document, model, timeline.clip, session->Selection().Nodes(),
                             timeline.filter, std::span<const u32>(&at, 1));
            if (!keys.empty())
                session->Commit(edit::EraseKeys(document, model, timeline.clip, keys));
            return;
        }
        case kPoseTween:
            ctx_.tweenRequested = true;
            return;
        case kPoseMirror:
            session->Commit(
                edit::MirrorPoseAt(document, model, timeline.clip, timeline.ms, session->Selection().Nodes()));
            return;
        case kPoseHold:
            ctx_.holdRequested = true;
            return;
        case kPoseCommandCount:
            return;
        }
        return;
    }

    switch (id) {
    case kCopyPlain:
        session->CopySelected(std::nullopt);
        return;
    case kCopyMirrorX:
        session->CopySelected(edit::MirrorAxis::X);
        return;
    case kCopyMirrorY:
        session->CopySelected(edit::MirrorAxis::Y);
        return;
    case kCopyMirrorZ:
        session->CopySelected(edit::MirrorAxis::Z);
        return;
    case kCopyToClipboard:
        ctx_.clipCopyRequested = true;
        return;
    case kPaste:
        ctx_.clipPasteRequested = true;
        return;
    case kSelectList:
        list_.Open();
        return;
    case kFrameSelection:
        overlay_.FrameSelection();
        return;
    case kFrameAll:
        overlay_.FrameAll();
        return;
    case kLink:
        overlay_.BeginLinkPick();
        return;
    case kUnlink:
        session->UnlinkSelected();
        return;
    case kDelete:
        session->RemoveSelected();
        return;
    case kGroup:
        session->Commit(edit::MakeGroup(*tree, session->Selection().Nodes()));
        return;
    default:
        return;
    }
}

void NodeWheel::Build() {
    // Cleared first, so every way out of this frame — closed, another
    // workspace, nothing under the pointer — leaves no preview standing.
    preview_.reset();
    ctx_.wheelPreview = nullptr;
    ViewerApp& app = ctx_.app;
    const DocumentState& state = app.Documents().ActiveState();
    edit::EditSession* session = app.Edit().Session();
    const wem::NodeTree* tree = session ? session->Nodes() : nullptr;
    const bool shown = state.mode == ViewerMode::Edit && tree &&
                       (state.workspace == Workspace::Nodes ||
                        state.workspace == Workspace::Animations);
    if (!shown) {
        popup_.Close();
        shotHold_ = false;
        session_ = nullptr;
        return;
    }
    // Another document's buffer: a ring opened on one selection must not fire
    // on the next tab's tree.
    if (session != session_) {
        popup_.Close();
        session_ = session;
    }

    ImGuiIO& io = ImGui::GetIO();
    const bool harness = shotHold_;
    if (!popup_.IsOpen()) {
        // §1's precedence, highest first: ImGui wants the mouse; Create is
        // armed and takes its own right click back; Link's pick cancels on one;
        // a left drag is in flight. The wheel is last in that queue.
        const bool taken = io.WantCaptureMouse || overlay_.Create().Armed() ||
                           ImGui::IsMouseDown(ImGuiMouseButton_Left);
        if (!taken && overlay_.LinkPicking() &&
            ImGui::IsMouseReleased(ImGuiMouseButton_Right)) {
            overlay_.CancelLinkPick();
            return;
        }
        // A quick right CLICK: a right drag is the orbit camera's and must not
        // cost a menu (`WheelPopup::QuickRightClick`).
        const bool clicked = !taken && !overlay_.LinkPicking() && WheelPopup::QuickRightClick();
        if (!clicked && !harness)
            return;
        const ImVec2 at = harness ? ImGui::GetMainViewport()->GetCenter() : io.MousePos;
        // §11.5: a right click ON a node acts on that node. The overlay is
        // built before the wheel, so `Hovered` is THIS frame's pick, and it is
        // blank during a drag — a right click mid-drag selects nothing.
        //
        // Only when the node is not already in the selection: right-clicking
        // one of a dozen chosen nodes must not throw the other eleven away.
        // The ring is then chosen from the new selection, which is the point,
        // and the decision still happens exactly once, at open (W§2).
        //
        // Strictly it is the node under the ring's CENTRE, which is the
        // pointer for every real right click. The harness is the one caller
        // that opens the ring somewhere else, and a shot resting the pointer
        // on a sector must not also have clicked the node behind that sector.
        const f32 dx = io.MousePos.x - at.x;
        const f32 dy = io.MousePos.y - at.y;
        const bool atCentre = dx * dx + dy * dy <= ui::kNodeWheelDeadZone * ui::kNodeWheelDeadZone;
        const u32 under = overlay_.Hovered();
        if (atCentre && under != wem::kInvalidNode && !session->Selection().Contains(under))
            session->Selection().Set(under);
        // Which ring is decided HERE and does not change while it is up (§2).
        ring_ = session->Selection().Empty() ? Ring::Empty : Ring::Selection;
        session_ = session;
        popup_.Open(at, harness);
        // Each shot submenu hangs off the ring that offers it: Copy off the
        // selection ring, Show off either.
        if (harness && shotSubmenu_ == ShotSubmenu::Copy && ring_ == Ring::Selection)
            popup_.OpenSubmenu(static_cast<u8>(Submenu::Copy));
        if (harness && shotSubmenu_ == ShotSubmenu::Show)
            popup_.OpenSubmenu(static_cast<u8>(Submenu::Show));
        if (harness && shotSubmenu_ == ShotSubmenu::Pose && ring_ == Ring::Selection &&
            !StructuralEdits())
            popup_.OpenSubmenu(static_cast<u8>(Submenu::Pose));
    }

    const Submenu open = static_cast<Submenu>(popup_.Submenu());
    std::vector<Command> parent;
    i32 parentSectors = 0;
    BuildRing(ring_, parent, parentSectors);
    std::vector<Command> child;
    i32 childSectors = 0;
    if (open != Submenu::None)
        BuildSubmenu(open, child, childSectors);

    tools::WheelStyle style;
    style.radius = ui::kNodeWheelRadius;
    style.deadZone = ui::kNodeWheelDeadZone;
    style.reach = ui::kNodeWheelReach;
    style.rowWidth = ui::kNodeWheelRowWidth;
    const WheelPopup::Outcome outcome =
        popup_.Build(EntriesOf(parent), parentSectors, EntriesOf(child), childSectors, style);
    if (outcome.fired != tools::kNoSector) {
        const std::vector<Command>& from = outcome.ring == 0 ? parent : child;
        Run(static_cast<Submenu>(outcome.ring), from[static_cast<usize>(outcome.fired)].id);
        return;
    }
    // §11.4: what the hovered item would do, as a speculative copy of the view
    // and the selection. An item that opens a ring, that is refused, or that is
    // not view-or-selection only (the command layer decides) shows nothing.
    //
    // The overlay is built BEFORE the wheel, so it draws this next frame: the
    // same one-frame lag `WantCaptureMouse` and `IsOpen` already have
    // (EDIT_MODE_DESIGN.md §7.1). Reordering the two would break the rule
    // that the click dismissing the ring cannot also pick a marker.
    if (outcome.hovered != tools::kNoSector) {
        const std::vector<Command>& over = outcome.ring == 0 ? parent : child;
        if (static_cast<usize>(outcome.hovered) < over.size()) {
            const Command& command = over[static_cast<usize>(outcome.hovered)];
            if (command.item.enabled && command.opens == Submenu::None) {
                preview_ = edit::PreviewCommand(*tree, MenuOf(static_cast<Submenu>(outcome.ring)), command.id,
                                                session->View(), session->Selection());
                ctx_.wheelPreview = preview_ ? &*preview_ : nullptr;
            }
        }
    }
}

} // namespace whiteout::flakes
