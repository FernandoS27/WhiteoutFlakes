#include "edit/wheel_commands.h"

namespace whiteout::flakes::edit {

using namespace wheel;

namespace {

bool ApplyShowRow(u32 id, NodeViewOptions& view) {
    if (id < static_cast<u32>(NodeKindGroup::Count)) {
        const auto group = static_cast<NodeKindGroup>(id);
        SetGroupShown(view, group, !GroupShown(view, group));
        return true;
    }
    if (id >= kShowHierarchy0 && id < kShowDimUnrelated) {
        SetHierarchyRadius(view, id - kShowHierarchy0);
        return true;
    }
    switch (id) {
    case kShowDepthOcclude:
        SetSkeletonDepth(view, SkeletonDepth::Occlude);
        return true;
    case kShowDepthGhost:
        SetSkeletonDepth(view, SkeletonDepth::Ghost);
        return true;
    case kShowDepthXray:
        SetSkeletonDepth(view, SkeletonDepth::Always);
        return true;
    case kShowDetailFocused:
        SetNodeDetail(view, NodeDetail::Focused);
        return true;
    case kShowDetailAll:
        SetNodeDetail(view, NodeDetail::All);
        return true;
    case kShowDimUnrelated:
        SetDimUnrelated(view, !view.dimUnrelated);
        return true;
    case kShowFocus:
        SetIsolateFocus(view, !view.isolateFocus);
        return true;
    default:
        return false;
    }
}

} // namespace

bool ApplyViewCommand(const wem::NodeTree& tree, Menu menu, u32 id, NodeViewOptions& view,
                      NodeSelection& selection) {
    switch (menu) {
    case Menu::SelectByKind:
        if (id >= static_cast<u32>(NodeKindGroup::Count))
            return false;
        SelectByKind(tree, view, static_cast<NodeKindGroup>(id), selection);
        return true;
    case Menu::Show:
        return ApplyShowRow(id, view);
    case Menu::Animate:
        switch (static_cast<AnimateCommand>(id)) {
        case kAnimateTrail:
            SetMotionTrail(view, !view.motionTrail);
            return true;
        case kAnimateGhosts0:
        case kAnimateGhosts1:
        case kAnimateGhosts2:
            SetGhostPoses(view, id - kAnimateGhosts0);
            return true;
        case kAnimatePips:
            SetChannelPips(view, !view.channelPips);
            return true;
        case kAnimateRing:
            SetKeyedRing(view, !view.keyedRing);
            return true;
        case kAnimateCommandCount:
            return false;
        }
        return false;
    case Menu::Copy:
    case Menu::Create:
    case Menu::Pose:
    // Every Rig ▸ entry writes the rig record, and every Repose ▸ entry the
    // pending repose: nothing there previews.
    case Menu::Rig:
    case Menu::Repose:
        return false;
    case Menu::Ring:
        break;
    }

    // The ring, one case per command and no default: the previewable set is
    // this list, and a command added to `wheel::Command` falls through to
    // `false` until somebody decides otherwise HERE.
    switch (static_cast<Command>(id)) {
    case kExpandChain:
        ExpandChain(tree, view, selection);
        return true;
    case kSelectSubtree:
        SelectSubtree(tree, view, selection);
        return true;
    case kSelectInverse:
        SelectInverse(tree, view, selection);
        return true;
    case kSelectAll:
        SelectAll(tree, view, selection);
        return true;
    case kSelectNone:
        SelectNone(selection);
        return true;
    case kSelectParent:
        PickWalk(tree, view, WalkDirection::Parent, false, selection);
        return true;
    case kSelectChild:
        PickWalk(tree, view, WalkDirection::Child, false, selection);
        return true;
    case kHide:
        HideSelected(view, selection);
        return true;
    case kIsolate:
        IsolateSelected(tree, view, selection);
        return true;
    case kFreeze:
        FreezeSelected(view, selection);
        return true;
    case kUnhideAll:
        UnhideAll(view);
        return true;
    case kUnfreezeAll:
        UnfreezeAll(view);
        return true;
    // The document, a window or the camera: fired elsewhere, never previewed.
    case kCopyPlain:
    case kCopyMirrorX:
    case kCopyMirrorY:
    case kCopyMirrorZ:
    case kSelectList:
    case kFrameSelection:
    case kFrameAll:
    case kLink:
    case kUnlink:
    case kDelete:
    case kCommandCount:
        return false;
    }
    return false;
}

std::optional<WheelPreview> PreviewCommand(const wem::NodeTree& tree, Menu menu, u32 id,
                                           const NodeViewOptions& view,
                                           const NodeSelection& selection) {
    WheelPreview preview{view, selection};
    if (!ApplyViewCommand(tree, menu, id, preview.view, preview.selection))
        return std::nullopt;
    return preview;
}

} // namespace whiteout::flakes::edit
