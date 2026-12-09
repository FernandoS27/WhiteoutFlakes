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
    case kShowNames:
        view.showLabels = !view.showLabels;
        return true;
    case kShowSolidBones:
        view.solidBones = !view.solidBones;
        return true;
    default:
        return false;
    }
}

} // namespace

std::vector<ShowListRow> EmphasisRows(const NodeViewOptions& view, bool detail) {
    std::vector<ShowListRow> rows;
    if (detail) {
        rows.push_back({kShowDetailFocused, "edit.show.detail", "edit.show.detail.focused", -1,
                        view.detail == NodeDetail::Focused});
        rows.push_back({kShowDetailAll, "edit.show.detail", "edit.show.detail.all", -1,
                        view.detail == NodeDetail::All});
    }
    for (u32 hops = 0; hops <= kMaxHierarchyRadius; ++hops)
        rows.push_back({kShowHierarchy0 + hops, nullptr, "edit.show.hierarchy.n", static_cast<i32>(hops),
                        view.hierarchyRadius == hops});
    rows.push_back({kShowDimUnrelated, nullptr, "edit.show.dim_unrelated", -1, view.dimUnrelated});
    rows.push_back({kShowFocus, nullptr, "edit.show.focus", -1, view.isolateFocus});
    return rows;
}

std::vector<ShowListRow> ShowRows(const NodeViewOptions& view) {
    std::vector<ShowListRow> rows;
    rows.push_back({kShowNames, nullptr, "edit.show.labels", -1, view.showLabels});
    rows.push_back({kShowSolidBones, nullptr, "edit.show.solid_bones", -1, view.solidBones});
    // In the order of how much rig you see, which is the order `X` cycles.
    rows.push_back({kShowDepthOcclude, "edit.show.depth", "edit.show.depth.occlude", -1,
                    view.depth == SkeletonDepth::Occlude});
    rows.push_back({kShowDepthGhost, "edit.show.depth", "edit.show.depth.ghost", -1,
                    view.depth == SkeletonDepth::Ghost});
    rows.push_back({kShowDepthXray, "edit.show.depth", "edit.show.xray", -1, view.depth == SkeletonDepth::Always});
    for (const ShowListRow& row : EmphasisRows(view))
        rows.push_back(row);
    return rows;
}

std::vector<ShowListRow> AnimateRows(const NodeViewOptions& view) {
    std::vector<ShowListRow> rows;
    for (u32 count = 3; count <= kMaxGhostPoses; ++count)
        rows.push_back({kAnimateGhosts0 + count, nullptr, "edit.wheel.animate.ghosts_n", static_cast<i32>(count),
                        view.ghostPoses == count});
    constexpr const char* kEveryKeys[] = {"viewport.show.ghost_every.keys", "viewport.show.ghost_every.frame",
                                          "viewport.show.ghost_every.frames", "viewport.show.ghost_every.frames"};
    static_assert(std::size(kEveryKeys) == std::size(kGhostEveryChoices));
    for (u32 i = 0; i < std::size(kGhostEveryChoices); ++i) {
        const u8 steps = kGhostEveryChoices[i];
        rows.push_back({kAnimateEvery0 + i, "viewport.show.ghost_every", kEveryKeys[i], steps > 1 ? steps : -1,
                        view.ghostEvery == steps});
    }
    constexpr const char* kStyleKeys[] = {"viewport.show.ghost_style.bones", "viewport.show.ghost_style.outline",
                                          "viewport.show.ghost_style.both"};
    for (u32 i = 0; i < std::size(kStyleKeys); ++i)
        rows.push_back({kAnimateStyle0 + i, "viewport.show.ghost_style", kStyleKeys[i], -1,
                        view.ghostStyle == static_cast<GhostStyle>(i)});
    return rows;
}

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
        case kAnimateGhosts3:
        case kAnimateGhosts4:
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
        default:
            break;
        }
        if (id >= kAnimateEvery0 && id < kAnimateStyle0) {
            SetGhostEvery(view, kGhostEveryChoices[id - kAnimateEvery0]);
            return true;
        }
        if (id >= kAnimateStyle0 && id < kAnimateCommandCount) {
            SetGhostStyle(view, static_cast<GhostStyle>(id - kAnimateStyle0));
            return true;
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
    case kSeeThrough:
        ToggleSeeThrough(view, selection);
        return true;
    case kClearSeeThrough:
        ClearSeeThrough(view);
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
    case kCopyToClipboard:
    case kPaste:
    case kGroup:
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
