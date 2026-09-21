#include "ui/node_wheel.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/node_create.h"
#include "edit/node_emphasis.h"
#include "localization.h"
#include "ui/node_list_window.h"
#include "ui/node_overlay.h"
#include "ui/ui_context.h"
#include "ui/ui_metrics.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <string>
#include <utility>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

using tools::WheelItem;

/// What a sector or row runs. A submenu's rows carry the submenu's own id space
/// — a `NodeKindGroup` for Select by Kind and Show, a `CreateTool` for Create —
/// which is why `Run` is told which menu the id came from.
enum Id : u32 {
    kCopyPlain,
    kCopyMirrorX,
    kCopyMirrorY,
    kCopyMirrorZ,
    kExpandChain,
    kSelectSubtree,
    kSelectInverse,
    kSelectAll,
    kSelectNone,
    kSelectList,
    kSelectParent,
    kSelectChild,
    kHide,
    kIsolate,
    kFreeze,
    kUnhideAll,
    kUnfreezeAll,
    kFrameSelection,
    kFrameAll,
    kLink,
    kUnlink,
    kDelete,
};

const char* T(const char* key) {
    return i18n::tr(key);
}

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

/// `Show ▸`'s overflow rows (§11.3), in that submenu's own id space: the eight
/// kind filters are a `NodeKindGroup` and these carry on from the last of them.
/// Ten, in the order of the menu they mirror.
enum ShowRow : u32 {
    kShowDepthOcclude = static_cast<u32>(edit::NodeKindGroup::Count),
    kShowDepthGhost,
    kShowDepthXray,
    kShowDetailFocused,
    kShowDetailAll,
    kShowHierarchy0,
    kShowDimUnrelated = kShowHierarchy0 + edit::kMaxHierarchyRadius + 1,
    kShowFocus,
};

/// The Display group's eight filters, in the order Show ▸ and Select by Kind ▸
/// list them — which is `NodeKindGroup`'s own order.
constexpr std::array<const char*, static_cast<usize>(edit::NodeKindGroup::Count)> kGroupKeys = {
    "edit.show.bones",    "edit.show.helpers", "edit.show.attachments", "edit.show.lights",
    "edit.show.cameras",  "edit.show.emitters", "edit.show.events",     "edit.show.collision",
};

/// The drawable half of a command list: the widget takes items, the caller
/// keeps what each one runs beside it at the same index.
std::vector<WheelItem> ItemsOf(const std::vector<NodeWheel::Command>& commands) {
    std::vector<WheelItem> items;
    items.reserve(commands.size());
    for (const NodeWheel::Command& command : commands)
        items.push_back(command.item);
    return items;
}

} // namespace

NodeWheel::NodeWheel(UiContext& ctx, NodeOverlay& overlay, NodeListWindow& list)
    : ctx_(ctx), overlay_(overlay), list_(list) {}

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
        out.push_back({structural ? Opens(ui::Icon::Copy, "edit.wheel.copy", true) : Absent(),
                       Submenu::Copy, 0});
        out.push_back({Sector(ui::Icon::Link, "edit.wheel.expand_chain", true), Submenu::None,
                       kExpandChain});
        out.push_back({Sector(ui::Icon::Nodes, "edit.wheel.select_subtree", true), Submenu::None,
                       kSelectSubtree});
        out.push_back({Sector(ui::Icon::Pointer, "edit.wheel.select_inverse", true), Submenu::None,
                       kSelectInverse});
        out.push_back({Sector(ui::Icon::Hidden, "edit.wheel.hide", true), Submenu::None, kHide});
        out.push_back({Sector(ui::Icon::Frozen, "edit.wheel.freeze", true), Submenu::None, kFreeze});
        out.push_back({Sector(ui::Icon::Cube, "edit.wheel.isolate", true), Submenu::None,
                       kIsolate});
        out.push_back({Sector(ui::Icon::Extents, "edit.wheel.frame", true), Submenu::None,
                       kFrameSelection});
        sectors = static_cast<i32>(out.size());

        out.push_back({Sector(ui::Icon::None, "edit.wheel.select_all", true), Submenu::None,
                       kSelectAll});
        out.push_back({Sector(ui::Icon::None, "edit.wheel.clear", true), Submenu::None,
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
        if (structural) {
            out.push_back({Sector(ui::Icon::Link, "edit.link", any), Submenu::None, kLink});
            out.push_back({Sector(ui::Icon::Unlink, "edit.unlink", any), Submenu::None, kUnlink});
            out.push_back({Sector(ui::Icon::Delete, "edit.delete", any), Submenu::None, kDelete});
        }
        return;
    }

    out.push_back({Sector(ui::Icon::Pointer, "edit.wheel.select_all", true), Submenu::None,
                   kSelectAll});
    out.push_back({Opens(ui::Icon::Nodes, "edit.wheel.select_by_kind", true),
                   Submenu::SelectByKind, 0});
    out.push_back({Sector(ui::Icon::Hidden, "edit.wheel.unhide_all", !view.hidden.Empty()),
                   Submenu::None, kUnhideAll});
    out.push_back({Sector(ui::Icon::Frozen, "edit.wheel.unfreeze_all", !view.frozen.Empty()),
                   Submenu::None, kUnfreezeAll});
    out.push_back({structural ? Opens(ui::Icon::Edit, "edit.wheel.create", true) : Absent(),
                   Submenu::Create, 0});
    out.push_back({Sector(ui::Icon::List, "edit.wheel.select_list", !list_.IsOpen()),
                   Submenu::None, kSelectList});
    out.push_back({Sector(ui::Icon::Extents, "edit.wheel.frame_all", true), Submenu::None,
                   kFrameAll});
    out.push_back({Opens(ui::Icon::Cube, "edit.wheel.show", true), Submenu::Show, 0});
    sectors = static_cast<i32>(out.size());
}

void NodeWheel::BuildSubmenu(Submenu submenu, std::vector<Command>& out, i32& sectors) {
    const edit::EditSession* session = ctx_.app.Edit().Session();
    out.clear();
    switch (submenu) {
    case Submenu::Copy: {
        // Warcraft III faces +X with +Y to the left, so a character's own
        // mirror is Y (`skinning/mirror.h`); X and Z are offered because a
        // model is not always a character. The copies are unanimated until the
        // channel clone lands, and the ring says so rather than leaving the
        // user to find out.
        const char* note = T("edit.wheel.copy.no_channels");
        out.push_back({WheelItem{ui::Icon::Copy, T("edit.wheel.copy.plain"), true, false, note},
                       Submenu::None, kCopyPlain});
        out.push_back({WheelItem{ui::Icon::Copy, T("edit.wheel.copy.mirror_y"), true, false, note},
                       Submenu::None, kCopyMirrorY});
        out.push_back({WheelItem{ui::Icon::Copy, T("edit.wheel.copy.mirror_x"), true, false, note},
                       Submenu::None, kCopyMirrorX});
        out.push_back({WheelItem{ui::Icon::Copy, T("edit.wheel.copy.mirror_z"), true, false, note},
                       Submenu::None, kCopyMirrorZ});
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
        // rows read as one choice rather than three switches. They mirror the
        // viewport menu row for row and call the same setters (§6).
        usize slot = 0;
        const auto row = [&](std::string text, u32 id, bool on) {
            showLabels_[slot] = std::move(text);
            out.push_back({WheelItem{ui::Icon::None, showLabels_[slot].c_str(), true, false,
                                     nullptr,
                                     on ? tools::WheelCheck::On : tools::WheelCheck::Off},
                           Submenu::None, id, true});
            ++slot;
        };
        // "Depth: Ghost" rather than "Ghost": the list is one column of ten and
        // a bare value would not say what it is a value of.
        const auto named = [](const char* group, const char* value) {
            return std::string(T(group)) + ": " + T(value);
        };
        row(named("edit.show.depth", "edit.show.depth.occlude"), kShowDepthOcclude,
            view.depth == edit::SkeletonDepth::Occlude);
        row(named("edit.show.depth", "edit.show.depth.ghost"), kShowDepthGhost,
            view.depth == edit::SkeletonDepth::Ghost);
        row(named("edit.show.depth", "edit.show.xray"), kShowDepthXray,
            view.depth == edit::SkeletonDepth::Always);
        row(named("edit.show.detail", "edit.show.detail.focused"), kShowDetailFocused,
            view.detail == edit::NodeDetail::Focused);
        row(named("edit.show.detail", "edit.show.detail.all"), kShowDetailAll,
            view.detail == edit::NodeDetail::All);
        for (u32 hops = 0; hops <= edit::kMaxHierarchyRadius; ++hops) {
            char label[64];
            std::snprintf(label, sizeof(label), T("edit.show.hierarchy.n"), hops);
            row(label, kShowHierarchy0 + hops, view.hierarchyRadius == hops);
        }
        row(T("edit.show.dim_unrelated"), kShowDimUnrelated, view.dimUnrelated);
        row(T("edit.show.focus"), kShowFocus, view.isolateFocus);
        return;
    }
    case Submenu::Create: {
        // Every type the profile offers, as the Create panel lists them and
        // under the same names (`CreateToolNameKey`). A ring rather than the
        // panel's categories: a click here arms the very same tool.
        for (u32 t = 0; t < static_cast<u32>(edit::CreateTool::Count); ++t) {
            const auto tool = static_cast<edit::CreateTool>(t);
            if (!edit::ToolOffered(session->Profile(), tool))
                continue;
            out.push_back({WheelItem{ui::Icon::Edit, T(edit::CreateToolNameKey(tool)), true, false,
                                     nullptr},
                           Submenu::None, t});
        }
        sectors = static_cast<i32>(out.size());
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
    edit::NodeViewOptions& view = session->View();
    edit::NodeSelection& selection = session->Selection();

    if (from == Submenu::SelectByKind) {
        edit::SelectByKind(*tree, view, static_cast<edit::NodeKindGroup>(id), selection);
        return;
    }
    if (from == Submenu::Show) {
        if (id < static_cast<u32>(edit::NodeKindGroup::Count)) {
            const auto group = static_cast<edit::NodeKindGroup>(id);
            edit::SetGroupShown(view, group, !edit::GroupShown(view, group));
            return;
        }
        if (id >= kShowHierarchy0 && id < kShowDimUnrelated) {
            edit::SetHierarchyRadius(view, id - kShowHierarchy0);
            return;
        }
        switch (id) {
        case kShowDepthOcclude:
            edit::SetSkeletonDepth(view, edit::SkeletonDepth::Occlude);
            return;
        case kShowDepthGhost:
            edit::SetSkeletonDepth(view, edit::SkeletonDepth::Ghost);
            return;
        case kShowDepthXray:
            edit::SetSkeletonDepth(view, edit::SkeletonDepth::Always);
            return;
        case kShowDetailFocused:
            edit::SetNodeDetail(view, edit::NodeDetail::Focused);
            return;
        case kShowDetailAll:
            edit::SetNodeDetail(view, edit::NodeDetail::All);
            return;
        case kShowDimUnrelated:
            edit::SetDimUnrelated(view, !view.dimUnrelated);
            return;
        case kShowFocus:
            edit::SetIsolateFocus(view, !view.isolateFocus);
            return;
        default:
            return;
        }
    }
    if (from == Submenu::Create) {
        overlay_.BeginCreate(static_cast<edit::CreateTool>(id));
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
    case kExpandChain:
        edit::ExpandChain(*tree, view, selection);
        return;
    case kSelectSubtree:
        edit::SelectSubtree(*tree, view, selection);
        return;
    case kSelectInverse:
        edit::SelectInverse(*tree, view, selection);
        return;
    case kSelectAll:
        edit::SelectAll(*tree, view, selection);
        return;
    case kSelectNone:
        edit::SelectNone(selection);
        return;
    case kSelectList:
        list_.Open();
        return;
    case kSelectParent:
        edit::PickWalk(*tree, view, edit::WalkDirection::Parent, false, selection);
        return;
    case kSelectChild:
        edit::PickWalk(*tree, view, edit::WalkDirection::Child, false, selection);
        return;
    case kHide:
        edit::HideSelected(view, selection);
        return;
    case kIsolate:
        edit::IsolateSelected(*tree, view, selection);
        return;
    case kFreeze:
        edit::FreezeSelected(view, selection);
        return;
    case kUnhideAll:
        edit::UnhideAll(view);
        return;
    case kUnfreezeAll:
        edit::UnfreezeAll(view);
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
    default:
        return;
    }
}

void NodeWheel::Build() {
    ViewerApp& app = ctx_.app;
    const DocumentState& state = app.Documents().ActiveState();
    edit::EditSession* session = app.Edit().Session();
    const wem::NodeTree* tree = session ? session->Nodes() : nullptr;
    const bool shown = state.mode == ViewerMode::Edit && tree &&
                       (state.workspace == Workspace::Nodes ||
                        state.workspace == Workspace::Animations);
    if (!shown) {
        open_ = false;
        shotHold_ = false;
        session_ = nullptr;
        return;
    }
    // Another document's buffer: a ring opened on one selection must not fire
    // on the next tab's tree.
    if (session != session_) {
        open_ = false;
        session_ = session;
    }

    ImGuiIO& io = ImGui::GetIO();
    const bool harness = shotHold_;
    if (!open_) {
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
        // A quick right CLICK: `MouseDragMaxDistanceSqr` is the furthest the
        // pointer got over the WHOLE press, so this is "pressed and released
        // without moving" in one term — a right drag is the orbit camera's and
        // must not cost a menu (node_create_tool.cpp's own rule).
        constexpr f32 kSlop = ui::kMarqueeThreshold;
        const bool clicked = !taken && !overlay_.LinkPicking() &&
                             ImGui::IsMouseReleased(ImGuiMouseButton_Right) &&
                             io.MouseDragMaxDistanceSqr[ImGuiMouseButton_Right] <= kSlop * kSlop;
        if (!clicked && !harness)
            return;
        // §11.5: a right click ON a node acts on that node. The overlay is
        // built before the wheel, so `Hovered` is THIS frame's pick, and it is
        // blank during a drag — a right click mid-drag selects nothing.
        //
        // Only when the node is not already in the selection: right-clicking
        // one of a dozen chosen nodes must not throw the other eleven away.
        // The ring is then chosen from the new selection, which is the point,
        // and the decision still happens exactly once, at open (W§2).
        const u32 under = overlay_.Hovered();
        if (under != wem::kInvalidNode && !session->Selection().Contains(under))
            session->Selection().Set(under);
        // Which ring is decided HERE and does not change while it is up (§2).
        ring_ = session->Selection().Empty() ? Ring::Empty : Ring::Selection;
        submenu_ = Submenu::None;
        // Each shot submenu hangs off the ring that offers it: Copy off the
        // selection ring, Show off the empty one.
        if (harness && shotSubmenu_ == ShotSubmenu::Copy && ring_ == Ring::Selection)
            submenu_ = Submenu::Copy;
        if (harness && shotSubmenu_ == ShotSubmenu::Show && ring_ == Ring::Empty)
            submenu_ = Submenu::Show;
        centre_ = harness ? ImGui::GetMainViewport()->GetCenter() : io.MousePos;
        session_ = session;
        open_ = true;
        // `NoReopen` because the harness asks every frame: a window appearing
        // takes focus and closes popups, and a second `OpenPopup` on one that
        // is already up would reset it (`ViewportMenu::HoldOpenForShot`).
        ImGui::OpenPopup("##nodewheel", harness ? ImGuiPopupFlags_NoReopen : 0);
    }

    std::vector<Command> parent;
    i32 parentSectors = 0;
    BuildRing(ring_, parent, parentSectors);
    std::vector<Command> child;
    i32 childSectors = 0;
    if (submenu_ != Submenu::None)
        BuildSubmenu(submenu_, child, childSectors);

    tools::WheelStyle style;
    style.radius = ui::kNodeWheelRadius;
    style.deadZone = ui::kNodeWheelDeadZone;
    style.reach = ui::kNodeWheelReach;
    style.rowWidth = ui::kNodeWheelRowWidth;
    // A second ring is concentric with the first and outside it, so the parent
    // stays legible behind it and the pointer near the centre still chooses
    // nothing.
    tools::WheelStyle outer = style;
    outer.deadZone = style.radius + style.reach * 0.5f;
    outer.radius = outer.deadZone + style.radius * 0.55f;

    const tools::WheelStyle& live = submenu_ == Submenu::None ? style : outer;
    // A submenu can have a list too, now that `Show ▸` has ten rows under its
    // eight sectors (§11.3). Its rows hang below the OUTER ring, which is the
    // one being aimed at.
    const std::vector<Command>& listed = submenu_ == Submenu::None ? parent : child;
    const i32 listRows =
        static_cast<i32>(listed.size()) - (submenu_ == Submenu::None ? parentSectors
                                                                     : childSectors);
    const tools::WheelLayout layout =
        tools::LayoutWheel(submenu_ == Submenu::None ? parentSectors : childSectors, listRows,
                           live);
    // Clamped into the viewport by hand. ImGui clamps a popup it places
    // itself, but not one given an explicit position, and `Show ▸`'s ten list
    // rows are what made that visible: the last row fell off the bottom of a
    // 1280x800 view with the ring at its centre. The ring is redrawn at
    // wherever the window actually landed (below), so it slides with it.
    const ImGuiViewport& viewport = *ImGui::GetMainViewport();
    const auto fit = [](f32 want, f32 lo, f32 span, f32 size) {
        return std::max(lo, std::min(want, lo + std::max(span - size, 0.0f)));
    };
    ImGui::SetNextWindowPos(
        ImVec2(fit(centre_.x - layout.centre.x, viewport.WorkPos.x, viewport.WorkSize.x,
                   layout.size.x),
               fit(centre_.y - layout.centre.y, viewport.WorkPos.y, viewport.WorkSize.y,
                   layout.size.y)));
    ImGui::SetNextWindowSize(layout.size);
    ImGui::SetNextWindowBgAlpha(0.0f);
    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoDecoration |
                                        ImGuiWindowFlags_NoMove |
                                        ImGuiWindowFlags_NoSavedSettings;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize, 0.0f);
    const bool up = ImGui::BeginPopup("##nodewheel", kFlags);
    ImGui::PopStyleVar(2);
    if (!up) {
        // Esc steps back ONE ring rather than closing both (§6). ImGui handles
        // Escape at the top of the frame, so by the time this runs the popup is
        // already gone: the parent ring is opened again rather than the wheel
        // closing. Anything else — a click outside — closed it for good.
        if (submenu_ != Submenu::None && ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
            submenu_ = Submenu::None;
            ImGui::OpenPopup("##nodewheel");
            return;
        }
        open_ = false;
        return;
    }

    // Where the ring ACTUALLY is: a popup opened near the edge of the screen is
    // clamped into the viewport, and a ring drawn at the click would then be
    // cut off by its own window. Taken from the window, so the wheel slides
    // away from the edge the way every menu does.
    const ImVec2 origin = ImGui::GetWindowPos();
    const ImVec2 centre(origin.x + layout.centre.x, origin.y + layout.centre.y);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    // A right click closes it with nothing chosen, as Esc and a click outside
    // do: the button that opens the wheel is the button that dismisses it.
    // (It opened on a RELEASE, so the press that opened it cannot close it.)
    if (!harness && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
        open_ = false;
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }
    const std::vector<WheelItem> parentItems = ItemsOf(parent);
    i32 chosen = tools::kNoSector;
    if (submenu_ == Submenu::None) {
        chosen = tools::DrawWheel(dl, centre, parentItems, parentSectors, style);
        if (chosen != tools::kNoSector) {
            const Command& command = parent[static_cast<usize>(chosen)];
            if (command.opens != Submenu::None) {
                submenu_ = command.opens;
            } else {
                Run(Submenu::None, command.id);
                open_ = false;
                ImGui::CloseCurrentPopup();
            }
        }
    } else {
        tools::WheelStyle behind = style;
        behind.dimmed = true;
        tools::DrawWheel(dl, centre, parentItems, parentSectors, behind);
        chosen = tools::DrawWheel(dl, centre, ItemsOf(child), childSectors, outer);
        if (chosen != tools::kNoSector) {
            const Command& command = child[static_cast<usize>(chosen)];
            Run(submenu_, command.id);
            // A sticky sector leaves the ring up, and the next frame rebuilds
            // the submenu — so the pip under the pointer has already flipped.
            // It fires once per click whatever the button does, because
            // `DrawWheel` answers on a click and not on a hold.
            if (!command.sticky) {
                open_ = false;
                ImGui::CloseCurrentPopup();
            }
        }
    }
    ImGui::EndPopup();
}

} // namespace whiteout::flakes
