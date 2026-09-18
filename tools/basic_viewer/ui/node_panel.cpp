#include "ui/node_panel.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "localization.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"
#include "ui/widgets.h"

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <string>
#include <utility>
#include <variant>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;

namespace {

const char* T(const char* key) {
    return i18n::tr(key);
}

constexpr f32 kPi = 3.14159265358979323846f;
constexpr f32 kDegToRad = kPi / 180.0f;
constexpr f32 kRadToDeg = 180.0f / kPi;

/// What a label gets; the field takes the rest of the panel's width.
constexpr f32 kLabelWidth = 96.0f;

constexpr const char* kKindKeys[] = {
    "edit.kind.helper",        "edit.kind.bone",          "edit.kind.attachment",
    "edit.kind.light",         "edit.kind.camera",        "edit.kind.particle",
    "edit.kind.ribbon",        "edit.kind.event",         "edit.kind.collision",
    "edit.kind.wc3_particle1", "edit.kind.wc3_particle2", "edit.kind.wc3_ribbon",
    "edit.kind.sc2_particle",  "edit.kind.sc2_ribbon",
};
static_assert(std::size(kKindKeys) == static_cast<usize>(wem::NodeKind::Count));

/// Two quaternions that differ only by the sign of every component are the same
/// rotation, so a euler scratch that produced either one is still current.
bool SameRotation(const Quaternion& a, const Quaternion& b) {
    const f32 d = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
    return std::abs(std::abs(d) - 1.0f) < 1e-5f;
}

/// "Bone01", "Bone02", … — the first one no node already answers to. A format
/// that keys on names (MDX attachments do) is the reason this bothers.
std::string DefaultName(const wem::NodeTree& tree, wem::NodeKind kind) {
    const char* base = wem::ToString(kind);
    char buffer[96];
    for (u32 n = 1; n < 1000; ++n) {
        std::snprintf(buffer, sizeof(buffer), "%s%02u", base, n);
        const bool taken = std::any_of(tree.nodes.begin(), tree.nodes.end(),
                                       [&](const wem::Node& node) { return node.name == buffer; });
        if (!taken)
            return buffer;
    }
    return base;
}

bool FlagCheckbox(const char* key, wem::NodeFlags& flags, wem::NodeFlags bit) {
    bool on = wem::hasFlag(flags, bit);
    if (!ImGui::Checkbox(T(key), &on))
        return false;
    flags = static_cast<wem::NodeFlags>(on ? static_cast<u32>(flags) | static_cast<u32>(bit)
                                           : static_cast<u32>(flags) & ~static_cast<u32>(bit));
    return true;
}

bool Drag3(const char* key, Vector3f& value, f32 speed) {
    return ImGui::DragFloat3(T(key), value.data.data(), speed, 0.0f, 0.0f, "%.3f");
}

} // namespace

NodeInspector::NodeInspector(UiContext& ctx) : ctx_(ctx) {}

std::string NodeInspector::NodeLabel(const wem::NodeTree& tree, u32 node) {
    if (node >= tree.size())
        return T("edit.panel.parent.root");
    const wem::Node& self = tree.nodes[node];
    char buffer[192];
    std::snprintf(buffer, sizeof(buffer), "%s  [%u]",
                  self.name.empty() ? wem::ToString(self.kind) : self.name.c_str(), node);
    return buffer;
}

void NodeInspector::Build() {
    ViewerApp& app = ctx_.app;
    const DocumentState& state = app.Documents().ActiveState();
    if (state.mode != ViewerMode::Edit || state.workspace != Workspace::Nodes)
        return;
    edit::EditSession* session = app.Edit().Session();
    if (!session)
        return;

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const f32 top = ui::ChromeTop(app);
    const ImVec2 pos(vp->WorkPos.x + vp->WorkSize.x - ui::kNodePanelWidth, vp->WorkPos.y + top);
    const ImVec2 size(ui::kNodePanelWidth, vp->WorkSize.y - top);

    ImGui::SetNextWindowPos(pos);
    ImGui::SetNextWindowSize(size);
    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
                                        ImGuiWindowFlags_NoCollapse |
                                        ImGuiWindowFlags_NoSavedSettings |
                                        ImGuiWindowFlags_NoBringToFrontOnFocus;
    if (ImGui::Begin(T("edit.panel.title"), nullptr, kFlags))
        BuildBody(*session);
    ImGui::End();
}

void NodeInspector::BuildBody(edit::EditSession& session) {
    wem::NodeTree* tree = session.Nodes();
    if (!tree) {
        ImGui::TextUnformatted(T("edit.refused.no_model"));
        return;
    }
    if (!ImGui::BeginTabBar("##nodepanel"))
        return;

    const ImGuiTabItemFlags createFlags =
        shotTab_ == 0 ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
    const ImGuiTabItemFlags editFlags =
        shotTab_ == 1 ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;

    if (ImGui::BeginTabItem(T("edit.panel.tab.create"), nullptr, createFlags)) {
        BuildCreateTab(session, *tree);
        ImGui::EndTabItem();
    }
    if (ImGui::BeginTabItem(T("edit.panel.tab.edit"), nullptr, editFlags)) {
        const edit::NodeSelection& selection = session.Selection();
        const u32 node = selection.Count() == 1 ? selection.Nodes().front() : wem::kInvalidNode;
        if (node < tree->size()) {
            BuildEditTab(session, *tree, node);
        } else {
            // A form that greys out eleven fields says less than one sentence.
            ImGui::TextWrapped("%s", selection.Empty() ? T("edit.panel.pick_one")
                                                       : T("edit.panel.pick_one_of_many"));
            formNode_ = wem::kInvalidNode;
        }
        ImGui::EndTabItem();
    }
    ImGui::EndTabBar();
}

// ---- Create -----------------------------------------------------------------

void NodeInspector::BuildCreateTab(edit::EditSession& session, wem::NodeTree& tree) {
    // The parent follows the selection, because "put one under this" is what a
    // node is usually selected for — and stops following the moment the user
    // picks a different parent, until the selection moves again.
    const u32 primary = session.Selection().Primary();
    if (primary != lastPrimary_) {
        lastPrimary_ = primary;
        createParent_ = primary;
    }
    if (createName_.empty()) {
        createAutoName_ = DefaultName(tree, static_cast<wem::NodeKind>(createKind_));
        createName_ = createAutoName_;
    }

    ImGui::Spacing();
    ImGui::PushItemWidth(-kLabelWidth);

    // Only the kinds the session's game carries — an emitter system of another
    // game is a node nothing here could run or save (WEM §10.9) — and of those,
    // the game's own emitters rather than the generic ones (`CreatableNodeKind`).
    std::vector<wem::NodeKind> kinds;
    std::vector<const char*> kindKeys;
    for (usize k = 0; k < std::size(kKindKeys); ++k) {
        const auto kind = static_cast<wem::NodeKind>(k);
        if (edit::CreatableNodeKind(session.Profile(), kind)) {
            kinds.push_back(kind);
            kindKeys.push_back(kKindKeys[k]);
        }
    }
    const auto shownOf = [&](i32 kind) {
        const auto it = std::find(kinds.begin(), kinds.end(), static_cast<wem::NodeKind>(kind));
        return it == kinds.end() ? -1 : static_cast<i32>(it - kinds.begin());
    };
    if (shownOf(createKind_) < 0)
        createKind_ = static_cast<i32>(wem::NodeKind::Helper);
    i32 shown = shownOf(createKind_);
    if (ui::KeyCombo(T("edit.panel.kind"), shown, kindKeys) && shown >= 0 &&
        static_cast<usize>(shown) < kinds.size()) {
        createKind_ = static_cast<i32>(kinds[static_cast<usize>(shown)]);
        // Re-seed a default name, and only a default: a name the user typed is
        // theirs and survives a change of mind about the kind.
        if (createName_.empty() || createName_ == createAutoName_) {
            createAutoName_ = DefaultName(tree, static_cast<wem::NodeKind>(createKind_));
            createName_ = createAutoName_;
        }
    }
    ImGui::InputText(T("edit.panel.name"), &createName_);

    if (ImGui::BeginCombo(T("edit.panel.parent"), NodeLabel(tree, createParent_).c_str())) {
        if (ImGui::Selectable(T("edit.panel.parent.root"), createParent_ == wem::kInvalidNode))
            createParent_ = wem::kInvalidNode;
        for (u32 i = 0; i < tree.size(); ++i) {
            ImGui::PushID(static_cast<i32>(i));
            if (ImGui::Selectable(NodeLabel(tree, i).c_str(), createParent_ == i))
                createParent_ = i;
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    ImGui::PopItemWidth();

    ImGui::Spacing();
    if (ImGui::Button(T("edit.panel.create"), ImVec2(-FLT_MIN, 0.0f))) {
        wem::Node node;
        node.name = createName_;
        node.kind = static_cast<wem::NodeKind>(createKind_);
        node.parent = createParent_ < tree.size() ? createParent_ : wem::kInvalidNode;
        node.resetPayloadForKind();
        // Identity local: the node lands exactly on its parent, which is the one
        // placement that needs no answer from the user and no click in the view.
        // The gizmo is right there to move it.
        edit::NodeAddEdit add = edit::AddNode(tree, std::move(node));
        if (!add.empty()) {
            const u32 created = add.node;
            session.Commit(std::move(add));
            session.Selection().Set(created);
            lastPrimary_ = created;
            createParent_ = created;
            // Free the box for the next one rather than making the user clear a
            // name that is now taken.
            createName_.clear();
        }
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("edit.panel.create.tip"));

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::TextWrapped("%s", T("edit.panel.create.note"));
}

// ---- Edit -------------------------------------------------------------------

void NodeInspector::BuildEditTab(edit::EditSession& session, wem::NodeTree& tree, u32 node) {
    // A change can arrive with no widget ever activated — a colour picker's
    // popup writes the swatch it was opened from — and the gesture it opened
    // then has no deactivation to close it. Nothing held is nothing being
    // dragged, so it closes here, one frame after the pointer let go.
    if (gesture_ != Gesture::None && !ImGui::IsAnyItemActive())
        EndGesture(session, tree);
    SyncScratch(tree, node);

    ImGui::Spacing();
    ImGui::PushItemWidth(-kLabelWidth);
    BuildIdentity(session, tree, node);
    BuildTransform(session, tree, node);
    BuildFlags(session, tree, node);
    ImGui::SeparatorText(T(kKindKeys[static_cast<usize>(tree.nodes[node].kind)]));
    BuildPayload(session, tree, node);
    ImGui::PopItemWidth();
}

void NodeInspector::SyncScratch(const wem::NodeTree& tree, u32 node) {
    const wem::Node& self = tree.nodes[node];
    const bool moved = formNode_ != node;
    if (moved) {
        // A gesture belongs to the node it was opened on. Nothing can move the
        // selection mid-drag, so this is the safety net for the paths that can
        // take a widget away under an open one — a kind combo that changes which
        // fields exist, an undo that drops the node.
        gesture_ = Gesture::None;
        gestureNode_ = wem::kInvalidNode;
        gestureRest_.clear();
        formNode_ = node;
        nameBuffer_ = self.name;
        euler_ = self.local.rotation.to_euler_angles() * kRadToDeg;
        return;
    }
    // Nothing is being typed or dragged, and the node's own values have moved on
    // (a gizmo drag, an undo): the scratch is stale, not authoritative.
    if (ImGui::IsAnyItemActive())
        return;
    if (nameBuffer_ != self.name)
        nameBuffer_ = self.name;
    if (!SameRotation(Quaternion::from_euler_angles(euler_ * kDegToRad), self.local.rotation))
        euler_ = self.local.rotation.to_euler_angles() * kRadToDeg;
}

void NodeInspector::BuildIdentity(edit::EditSession& session, wem::NodeTree& tree, u32 node) {
    const wem::Node& self = tree.nodes[node];
    ImGui::SeparatorText(T("edit.panel.section.identity"));

    ImGui::InputText(T("edit.panel.name"), &nameBuffer_);
    // On the way out, not on every keystroke: a name typed letter by letter is
    // one edit, not eleven.
    if (ImGui::IsItemDeactivatedAfterEdit() && nameBuffer_ != self.name) {
        edit::NodeProps props = edit::CaptureNodeProps(tree, node);
        props.name = nameBuffer_;
        CommitProps(session, tree, node, std::move(props));
    }

    // Kind and parent are read-only here: both are structural, and both have a
    // consequence a form cannot show. Changing a kind throws its payload away,
    // and a new parent is the Hierarchy group's Link — picked in the view, with
    // the node kept where it is and a loop refused before it can be made.
    ImGui::LabelText(T("edit.panel.kind"), "%s", T(kKindKeys[static_cast<usize>(self.kind)]));
    ImGui::LabelText(T("edit.panel.parent"), "%s", NodeLabel(tree, self.parent).c_str());

    bool uniform = self.uniformScaleOnly;
    if (ImGui::Checkbox(T("edit.panel.uniform_scale"), &uniform)) {
        edit::NodeProps props = edit::CaptureNodeProps(tree, node);
        props.uniformScaleOnly = uniform;
        CommitProps(session, tree, node, std::move(props));
    }
}

void NodeInspector::BuildTransform(edit::EditSession& session, wem::NodeTree& tree, u32 node) {
    ImGui::SeparatorText(T("edit.panel.section.transform"));

    wem::Transform local = tree.nodes[node].local;
    bool write = false;

    if (Drag3("edit.panel.translation", local.translation, 0.05f))
        write = true;
    TrackGesture(session, tree, node, Gesture::Rest);

    Vector3f degrees = euler_;
    if (Drag3("edit.panel.rotation", degrees, 0.5f)) {
        euler_ = degrees;
        local.rotation = Quaternion::from_euler_angles(euler_ * kDegToRad);
        write = true;
    }
    TrackGesture(session, tree, node, Gesture::Rest);

    if (Drag3("edit.panel.scale", local.scale, 0.01f))
        write = true;
    TrackGesture(session, tree, node, Gesture::Rest);

    if (write)
        edit::SetNodeLocal(tree, node, local);

    // Derived, and shown because it is what a `.mdx` exporter writes (§9.3): if
    // this disagrees with the translation above, the file will not match the
    // picture.
    ImGui::BeginDisabled();
    Vector3f pivot = tree.nodes[node].pivot;
    Drag3("edit.panel.pivot", pivot, 0.0f);
    ImGui::EndDisabled();
}

void NodeInspector::BuildFlags(edit::EditSession& session, wem::NodeTree& tree, u32 node) {
    ImGui::SeparatorText(T("edit.panel.section.flags"));

    wem::NodeFlags flags = tree.nodes[node].flags;
    bool changed = false;
    changed |= FlagCheckbox("edit.panel.flag.hidden", flags, wem::NodeFlags::Hidden);
    changed |= FlagCheckbox("edit.panel.flag.no_translation", flags,
                            wem::NodeFlags::DontInheritTranslation);
    changed |=
        FlagCheckbox("edit.panel.flag.no_rotation", flags, wem::NodeFlags::DontInheritRotation);
    changed |= FlagCheckbox("edit.panel.flag.no_scale", flags, wem::NodeFlags::DontInheritScale);
    changed |= FlagCheckbox("edit.panel.flag.billboarded", flags, wem::NodeFlags::Billboarded);
    changed |= FlagCheckbox("edit.panel.flag.billboard_x", flags, wem::NodeFlags::BillboardLockX);
    changed |= FlagCheckbox("edit.panel.flag.billboard_y", flags, wem::NodeFlags::BillboardLockY);
    changed |= FlagCheckbox("edit.panel.flag.billboard_z", flags, wem::NodeFlags::BillboardLockZ);
    // `ModelSpace` is not here: only a Warcraft III PRE2 gives it a meaning,
    // so its form owns it (node_payload_forms.cpp).

    if (!changed)
        return;
    // An inherit bit moves the node's world bind without touching a local, so
    // this goes through `SetNodeProps` — which carries the pivot and the pose
    // rows with it — rather than writing the field.
    edit::NodeProps props = edit::CaptureNodeProps(tree, node);
    props.flags = flags;
    CommitProps(session, tree, node, std::move(props));
}

// ---- Gestures ---------------------------------------------------------------

void NodeInspector::BeginGesture(const wem::NodeTree& tree, u32 node, Gesture kind) {
    if (gesture_ != Gesture::None)
        return;
    gesture_ = kind;
    gestureNode_ = node;
    if (kind == Gesture::Rest)
        gestureRest_ = edit::CaptureNodeRests(tree, edit::NodesTouchedBy(tree, {node}));
    else
        gestureProps_ = edit::CaptureNodeProps(tree, node);
}

void NodeInspector::EndGesture(edit::EditSession& session, const wem::NodeTree& tree) {
    const Gesture kind = gesture_;
    const u32 node = gestureNode_;
    gesture_ = Gesture::None;
    gestureNode_ = wem::kInvalidNode;
    if (kind == Gesture::Rest) {
        session.Commit(edit::MakeRestEdit(std::move(gestureRest_), tree));
        gestureRest_.clear();
    } else if (kind == Gesture::Payload) {
        session.Commit(edit::MakePropsEdit(tree, node, std::move(gestureProps_)));
        gestureProps_ = {};
    }
}

void NodeInspector::TrackGesture(edit::EditSession& session, wem::NodeTree& tree, u32 node,
                                 Gesture kind) {
    // Activation, not the first change: a drag's first frame has already moved
    // the value, so capturing then would record the second state as the first.
    if (ImGui::IsItemActivated())
        BeginGesture(tree, node, kind);
    // Deactivation, edited or not: a click that changed nothing still has to
    // close the gesture, and the pair it makes is empty and never journalled.
    if (ImGui::IsItemDeactivated())
        EndGesture(session, tree);
}

void NodeInspector::CommitProps(edit::EditSession& session, wem::NodeTree& tree, u32 node,
                                edit::NodeProps props) {
    session.Commit(edit::SetNodeProps(tree, node, std::move(props)));
}

} // namespace whiteout::flakes
