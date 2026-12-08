// The Nodes workspace's shot scenarios (harness/shots/shots_nodes.h), and where
// the selection stands on screen. A friend of its module.

#include "harness/shots/shots_nodes.h"
#include "documents/playback_controller.h"
#include "harness/shots/shot_host.h"
#include "harness/shots/shot_table.h"
#include "harness/shots/shots_common.h"

#include "app/storage_explorer_host.h"
#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "documents/repose_state.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/edit_space.h"
#include "edit/edit_units.h"
#include "edit/effect_edits.h"
#include "edit/ik_goals.h"
#include "edit/node_commands.h"
#include "edit/node_create.h"
#include "edit/node_edits.h"
#include "edit/node_filter.h"
#include "edit/pose_stage_edits.h"
#include "edit/profile_mask.h"
#include "edit/repose_ik.h"
#include "localization.h"
#include "renderer/camera.h"
#include "renderer/render_service.h"
#include "settings_ini.h"
#include "ui/services/node_list_window.h"
#include "ui/services/node_overlay.h"
#include "ui/services/node_panel.h"
#include "ui/services/node_wheel.h"
#include "ui/workspaces/nodes/nodes_workspace.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <whiteout/models/wem/anim/ik_kinds.h>
#include <whiteout/models/wem/rigging/limbs.h>

#include <imgui.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <utility>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;
using shots::AddSiblingProfileForShot;
using shots::ConstrainForShot;
using shots::ShotShape;

namespace {

NodesWorkspace& NodesOf(const shots::ShotHost& host) {
    return static_cast<NodesWorkspace&>(host.Module(Workspace::Nodes));
}

// EDIT_MODE_RIGGING_DESIGN.md: Rigging on and a bone selected, its
// Bone display section up: the bone named by WDX_NODE, else the first
// that stands on its own (§3), else the first bone.
// `-many` with every bone selected, and `edit-nodes-solid` the same
// bone with Solid Bones on (§9).
bool OpenBoneDisplay(edit::EditSession& session, std::string_view panel) {
    session.Gizmo().rigging = true;
    session.View().solidBones = panel == "edit-nodes-solid";
    const wem::NodeTree& tree = *session.Nodes();
    if (panel == "edit-nodes-display-many") {
        std::vector<u32> bones;
        for (u32 i = 0; i < tree.size(); ++i)
            if (tree.nodes[i].kind == wem::NodeKind::Bone)
                bones.push_back(i);
        if (bones.size() < 2)
            return false;
        session.Selection().SetAll(bones);
        std::fprintf(stderr, "[uishot] edit-nodes-display-many: %zu bones\n", bones.size());
        return true;
    }
    const char* named = std::getenv("WDX_NODE");
    u32 pick = wem::kInvalidNode;
    for (u32 i = 0; i < tree.size() && pick == wem::kInvalidNode; ++i)
        if (named && *named && tree.nodes[i].name == named)
            pick = i;
    for (u32 i = 0; i < tree.size() && pick == wem::kInvalidNode; ++i)
        if (tree.nodes[i].kind == wem::NodeKind::Bone && !tree.nodes[i].display.linked &&
            tree.nodes[i].display.tip.length_squared() > 0.0f)
            pick = i;
    for (u32 i = 0; i < tree.size() && pick == wem::kInvalidNode; ++i)
        if (tree.nodes[i].kind == wem::NodeKind::Bone)
            pick = i;
    if (pick == wem::kInvalidNode)
        return false;
    session.Selection().Set(pick);
    std::fprintf(stderr, "[uishot] edit-nodes-display: %s\n", tree.nodes[pick].name.c_str());
    return true;
}

// The Edit tab's IK section (EDIT_MODE_LIMB_IK_DESIGN.md §5): IK added
// on the first leg's End the rig names, as its Add IK button adds it,
// the End selected; `-goal` its goal instead, drawn as a sphere a
// twentieth of the rig tall in a colour of its own.
bool OpenIk(edit::EditSession& session, std::string_view panel) {
    wem::Document& owner = session.Document();
    const u32 model = session.ModelIndex();
    for (u32 n = 0; n < owner.models[model].nodes.size(); ++n) {
        const wem::NodeTree& tree = owner.models[model].nodes;
        const wem::NodeRig& rig = tree.nodes[n].rig;
        if (rig.limb != wem::RigLimb::Leg || rig.role != wem::RigRole::End || !wem::LimbOf(tree, n))
            continue;
        if (!session.Commit(edit::AddIkForLimb(owner, model, n, i18n::tr("stages.goal"), i18n::tr("ik.pole_name"))))
            return false;
        const std::vector<u32> made = edit::IkStagesOf(owner, model, n);
        if (made.empty())
            return false;
        if (panel == "edit-nodes-ik") {
            session.Selection().Set(n);
            return true;
        }
        wem::NodeTree& now = owner.models[model].nodes;
        const u32 goal = wem::IkGoalOf(now, owner.models[model].poseStages[made.front()]);
        if (goal >= now.size())
            return false;
        wem::NodeDisplay& display = now.nodes[goal].display;
        display.helper.shape = wem::HelperShape::Sphere;
        display.helper.width = edit::RigHeight(now) * 0.05f;
        display.color = 0xFF40B4FFu;
        display.source = wem::DisplaySource::You;
        session.Selection().Set(goal);
        std::fprintf(stderr, "[uishot] edit-nodes-ik-goal: %s\n", now.nodes[goal].name.c_str());
        return true;
    }
    return false;
}

// RIGGING §8: every helper in a gizmo of its own, in turn through the
// shapes from WDX_HELPER_SHAPE's (0 Box to 6 Diamond), every other one
// in an own colour and each WDX_HELPER_WIDTH model units wide when
// given; the one WDX_NODE names, else the first, selected with its
// Helper display section up.
bool OpenHelpers(edit::EditSession& session) {
    wem::NodeTree& tree = *session.Nodes();
    const char* named = std::getenv("WDX_NODE");
    const char* first = std::getenv("WDX_HELPER_SHAPE");
    const char* width = std::getenv("WDX_HELPER_WIDTH");
    u32 pick = wem::kInvalidNode;
    u32 helpers = first && *first ? static_cast<u32>(std::atoi(first)) : 0u;
    for (u32 i = 0; i < tree.size(); ++i) {
        if (tree.nodes[i].kind != wem::NodeKind::Helper)
            continue;
        wem::NodeDisplay& display = tree.nodes[i].display;
        display.helper.shape = static_cast<wem::HelperShape>(helpers % 7);
        if (width && *width)
            display.helper.width = static_cast<f32>(std::atof(width));
        if (helpers % 2 == 1)
            display.color = 0xFF40B4FFu;
        ++helpers;
        if (pick == wem::kInvalidNode || (named && *named && tree.nodes[i].name == named))
            pick = i;
    }
    if (pick == wem::kInvalidNode)
        return false;
    session.Selection().Set(pick);
    std::fprintf(stderr, "[uishot] edit-nodes-helpers: %s\n", tree.nodes[pick].name.c_str());
    return true;
}

// RIGGING §10: the size handles of the node WDX_NODE names, else of the
// first helper, drawn as a box a fifth of the rig tall.
bool OpenHandles(edit::EditSession& session) {
    wem::NodeTree& tree = *session.Nodes();
    const char* named = std::getenv("WDX_NODE");
    const bool byName = named && *named;
    u32 pick = wem::kInvalidNode;
    for (u32 i = 0; i < tree.size() && pick == wem::kInvalidNode; ++i)
        if (byName ? tree.nodes[i].name == named : tree.nodes[i].kind == wem::NodeKind::Helper)
            pick = i;
    if (pick == wem::kInvalidNode)
        return false;
    if (!byName) {
        wem::NodeDisplay& display = tree.nodes[pick].display;
        display.helper.shape = wem::HelperShape::Box;
        display.helper.width = edit::RigHeight(tree) * 0.2f;
        display.source = wem::DisplaySource::You;
    }
    session.Selection().Set(pick);
    std::fprintf(stderr, "[uishot] edit-nodes-handles: %s\n", tree.nodes[pick].name.c_str());
    return true;
}

} // namespace

// Edit Mode: enter it, then put the workspace in the state the shot wants.
// Refused for a model §1.1 does not allow, which is what makes the harness
// see the gate rather than only the chrome.
bool shots::NodesShots::Open(const ShotHost& host, std::string_view panel) {
    ViewerApp& app = host.app;
    NodesWorkspace& ws = NodesOf(host);
    if (panel == "edit-nodes" || panel == "edit-nodes-selected" || panel == "edit-nodes-xray" ||
        panel == "edit-nodes-inspect" || panel == "edit-nodes-emitter" || panel.rfind("edit-nodes-shape", 0) == 0 ||
        panel == "edit-nodes-collision" || panel == "edit-nodes-list" ||
        panel == "edit-nodes-create" || panel == "edit-nodes-camera" ||
        panel == "edit-nodes-wheel" || panel == "edit-nodes-wheel-empty" || panel == "edit-nodes-switch-space" ||
        panel == "edit-nodes-wheel-copy" || panel == "edit-nodes-wheel-show" ||
        panel == "edit-nodes-wheel-show-selected" ||
        panel == "edit-nodes-wheel-onnode" || panel == "edit-nodes-frozen" ||
        panel == "edit-nodes-gizmo-drag" || panel == "edit-nodes-repose" ||
        panel == "edit-nodes-repose-solved" || panel == "edit-nodes-repose-report" ||
        panel == "edit-nodes-repose-fit" || panel == "edit-nodes-repose-free-move" ||
        panel == "edit-nodes-repose-apply" || panel == "edit-nodes-repose-clip" ||
        panel == "edit-nodes-constraint" || panel == "edit-nodes-gizmos" || panel == "edit-nodes-kinds" ||
        panel == "edit-nodes-facefx" || panel == "edit-nodes-facefx-pick" || panel == "edit-nodes-handles" ||
        panel == "edit-nodes-event" || panel == "edit-nodes-event-pick" ||
        panel == "edit-nodes-list-filter" || panel == "edit-nodes-mask" || panel == "edit-nodes-mask-list" ||
        panel == "edit-nodes-display" || panel == "edit-nodes-helpers" || panel == "edit-nodes-orient" ||
        panel == "edit-nodes-lookat" || panel == "edit-nodes-facefx-align" || panel == "edit-nodes-bind" ||
        panel == "edit-nodes-display-many" || panel == "edit-nodes-solid" || panel.rfind("edit-nodes-ik", 0) == 0) {
        if (!app.Edit().Enter())
            return false;
        app.Edit().SetWorkspace(Workspace::Nodes);
        edit::EditSession* session = app.Edit().Session();
        if (!session || !session->Nodes())
            return false;
        // The depth-tested shot shows the half of the rig that is outside the
        // mesh; this one shows the rig. Both are worth a baseline, because
        // "nothing is drawn" and "it is all behind the model" look the same in
        // the first one (§5.2).
        // The frozen shot is in x-ray for the same reason `edit-nodes-xray` is:
        // a footman's rig is inside the mesh it drives, and "drawn grey" and
        // "behind the model" look the same through the depth buffer.
        // Those that want the rig through the mesh ask for it outright (solid
        // bones inside it would show only their ghost edges); the rest take the
        // default ghost, which is what a user actually sees.
        session->View().depth = (panel == "edit-nodes-xray" || panel == "edit-nodes-frozen" ||
                                 panel == "edit-nodes-solid")
                                    ? edit::SkeletonDepth::Always
                                    : edit::SkeletonDepth::Ghost;
        // An explicit rig's shipped bind beside its rest, through the mesh.
        session->View().showBind = panel == "edit-nodes-bind";
        if (panel == "edit-nodes-bind")
            session->View().depth = edit::SkeletonDepth::Always;
        const bool editTab = panel == "edit-nodes-inspect" || panel == "edit-nodes-emitter" ||
                             panel.rfind("edit-nodes-shape", 0) == 0 || panel == "edit-nodes-collision" ||
                             panel == "edit-nodes-constraint" || panel == "edit-nodes-mask" ||
                             panel.rfind("edit-nodes-display", 0) == 0 || panel == "edit-nodes-solid" ||
                             panel == "edit-nodes-helpers" || panel == "edit-nodes-orient" ||
                             panel == "edit-nodes-lookat" || panel.rfind("edit-nodes-facefx", 0) == 0 ||
                             panel.rfind("edit-nodes-event", 0) == 0 || panel.rfind("edit-nodes-ik", 0) == 0 ||
                             panel == "edit-nodes-handles";
        const bool posing = panel.rfind("edit-nodes-repose", 0) == 0;
        ws.nodeInspector_.SelectTabForShot(posing ? 2 : editTab ? 1 : 0);
        if (posing) {
            // Armed as the button arms it. The bare shot is the mode with no
            // pose yet; the rest solve first, so the rows have something to
            // say, handed a twin as the picker would (a model on disk has none
            // by key). The free move and the press come after the settle.
            app.Edit().SetReposeOpen(true);
            if (panel == "edit-nodes-repose")
                return true;
            if (const char* twin = std::getenv("WDX_TPOSE_TWIN"); twin && *twin)
                if (!app.Edit().PickTPoseTwin(FsPathFromUtf8(twin)))
                    std::fprintf(stderr, "[uishot] WDX_TPOSE_TWIN=%s holds no rig: the shot has no twin\n", twin);
            if (panel == "edit-nodes-repose-solved")
                ws.nodeInspector_.OpenReposeTPoseForShot();
            // The fit shot is the report shot with D5.5's option on, so the
            // drift row that only it can produce has a baseline of its own.
            app.Edit().Repose().favourAnimations = panel == "edit-nodes-repose-fit";
            if (panel == "edit-nodes-repose-clip")
                ws.nodeInspector_.OpenReposeClipForShot();
            if (panel == "edit-nodes-repose-free-move" || panel == "edit-nodes-repose-clip")
                return true;
            // The report is the dry run's, which the armed mode keeps.
            return app.Edit().SolveTPose();
        }
        if (panel == "edit-nodes-constraint")
            return ConstrainForShot(*session);
        if (panel == "edit-nodes-display" || panel == "edit-nodes-solid" || panel == "edit-nodes-display-many")
            return OpenBoneDisplay(*session, panel);
        // EDIT_MODE_BIND_ORIENTATION_PLAN.md BO5/BO6: Rigging on and Rotate, so
        // the gizmo is Orient's, in Local space so its rings are the frame's,
        // the hand around it framed. `-orient` a finger bone (WDX_NODE, else
        // the first leaf bone named for a finger, else the first leaf bone)
        // turned 35 degrees about its own X first; `-lookat` the first bone
        // the game aims, its arrow and its note up.
        if (panel == "edit-nodes-orient" || panel == "edit-nodes-lookat") {
            wem::NodeTree& tree = *session->Nodes();
            const bool aim = panel == "edit-nodes-lookat";
            session->Gizmo().rigging = true;
            session->Gizmo().tool = edit::TransformTool::Rotate;
            session->Gizmo().space = edit::TransformSpace::Local;
            const char* named = std::getenv("WDX_NODE");
            const auto lower = [](std::string text) {
                for (char& c : text)
                    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                return text;
            };
            u32 pick = wem::kInvalidNode;
            for (u32 i = 0; i < tree.size() && pick == wem::kInvalidNode; ++i)
                if (named && *named && tree.nodes[i].name == named)
                    pick = i;
            for (u32 i = 0; i < tree.size() && pick == wem::kInvalidNode; ++i) {
                const wem::Node& node = tree.nodes[i];
                if (aim ? edit::AimsAlongX(node)
                        : node.kind == wem::NodeKind::Bone && tree.children(i).empty() &&
                              lower(node.name).find("finger") != std::string::npos)
                    pick = i;
            }
            for (u32 i = 0; i < tree.size() && pick == wem::kInvalidNode && !aim; ++i)
                if (tree.nodes[i].kind == wem::NodeKind::Bone && tree.children(i).empty())
                    pick = i;
            if (pick == wem::kInvalidNode)
                return false;
            // Two joints up, so the hand is in the picture and not one knuckle.
            u32 frame = pick;
            for (int up = 0; up < 2 && tree.nodes[frame].parent < tree.size(); ++up)
                frame = tree.nodes[frame].parent;
            session->Selection().Set(frame);
            for (const u32 n : tree.subtree(frame))
                session->Selection().Add(n);
            ws.nodeOverlay_.FrameSelection();
            session->Selection().Set(pick);
            if (!aim) {
                const Matrix44f bind = tree.bindFrame(pick);
                const Vector3f x = Vector3f{bind.data[0][0], bind.data[0][1], bind.data[0][2]}.normalized();
                wem::Transform turn;
                turn.rotation = Quaternion::from_axis_angle(x, 35.0f * 3.14159265f / 180.0f);
                const Vector3f at = tree.nodes[pick].pivot;
                session->Commit(edit::TurnRests(tree, {pick},
                                                Matrix44f::translation(at * -1.0f) * wem::ToMatrix(turn) *
                                                    Matrix44f::translation(at),
                                                edit::TurnMode::Orient));
            }
            std::fprintf(stderr, "[uishot] %.*s: %s\n", static_cast<int>(panel.size()), panel.data(),
                         tree.nodes[pick].name.c_str());
            return true;
        }
        if (panel == "edit-nodes-ik" || panel == "edit-nodes-ik-goal")
            return OpenIk(*session, panel);
        if (panel == "edit-nodes-helpers")
            return OpenHelpers(*session);
        if (panel == "edit-nodes-handles")
            return OpenHandles(*session);
        // -shape[-<kind>[-shell]] (X2, D§16.1-§16.2): the first StarCraft II
        // system with an unkeyed radius, its body and its Shape handles.
        if (panel.rfind("edit-nodes-shape", 0) == 0) {
            const wem::NodeTree& tree = *session->Nodes();
            for (u32 i = 0; i < tree.size(); ++i) {
                const auto* par = std::get_if<wem::Sc2ParticleEmitterPayload>(&tree.nodes[i].payload);
                if (!par || par->isCopy() ||
                    edit::PropertyKeyed(session->Document(), session->ModelIndex(), i,
                                        static_cast<u32>(wem::Sc2ParticleProperty::OuterRadius)))
                    continue;
                session->Selection().Set(i);
                if (panel.size() > 17)
                    ShotShape(*session, i, panel.substr(17), 1.0f);
                return true;
            }
            return false;
        }
        if (panel == "edit-nodes-emitter" || panel == "edit-nodes-collision") {
            // The first Warcraft III emitter system — its form is the longest in
            // the panel, and its body is the one shape a bone never draws — or
            // the first collider, whose shape has to land where the renderer's
            // Collision Markers (`--show-collisions`) draw it.
            const bool collider = panel == "edit-nodes-collision";
            const wem::NodeTree& tree = *session->Nodes();
            for (u32 i = 0; i < tree.size(); ++i) {
                const wem::NodeKind kind = tree.nodes[i].kind;
                const bool wanted = collider ? kind == wem::NodeKind::CollisionShape
                                             : kind == wem::NodeKind::Wc3ParticleEmitter2 ||
                                                   kind == wem::NodeKind::Wc3ParticleEmitter1 ||
                                                   kind == wem::NodeKind::Wc3RibbonEmitter;
                if (wanted) {
                    session->Selection().Set(i);
                    return true;
                }
            }
            return false;
        }
        // The model's first event object in the Edit tab: what it plays, off
        // the game's tables. Refused for a model with none. `-pick` is its
        // Which list open, WDX_EVENT_SEARCH typed into it.
        if (panel.rfind("edit-nodes-event", 0) == 0) {
            const wem::NodeTree& tree = *session->Nodes();
            for (u32 i = 0; i < tree.size(); ++i) {
                if (tree.nodes[i].kind != wem::NodeKind::Event)
                    continue;
                session->Selection().Set(i);
                if (panel == "edit-nodes-event-pick") {
                    const char* search = std::getenv("WDX_EVENT_SEARCH");
                    ws.nodeInspector_.OpenEventPickForShot(search ? search : "");
                }
                return true;
            }
            return false;
        }
        // The model's FaceFX actor in the Edit tab: its file, and what the
        // game will do with it. Refused for a model that names none. `-pick`
        // is its Browse storage button pressed, WDX_PICK_FILTER in the box.
        if (panel.rfind("edit-nodes-facefx", 0) == 0) {
            const wem::NodeTree& tree = *session->Nodes();
            for (u32 i = 0; i < tree.size(); ++i) {
                if (tree.nodes[i].kind != wem::NodeKind::Wc3FaceFx)
                    continue;
                session->Selection().Set(i);
                if (panel == "edit-nodes-facefx-pick") {
                    ws.nodeInspector_.BrowseActorForShot(i);
                    if (const char* filter = std::getenv("WDX_PICK_FILTER"))
                        app.Explorer().FilterPickerForShot(filter);
                }
                return true;
            }
            return false;
        }
        if (panel == "edit-nodes-camera") {
            // The first camera, seen from its side so its body, its frustum and
            // the target it frames are all in the picture: a camera stands well
            // outside the model the view is fitted to. Not selected, so it wears
            // its own colour and no gizmo sits on its lens.
            const wem::NodeTree& tree = *session->Nodes();
            const renderer::model::Actor* actor = app.Playback().FocusActor();
            for (u32 i = 0; actor && i < tree.size(); ++i) {
                const auto* camera = std::get_if<wem::CameraPayload>(&tree.nodes[i].payload);
                if (!camera)
                    continue;
                const Matrix44f toRender = edit::DocumentToRender(
                    actor->worldTransform, actor->worldScale, session->Document().space);
                const Vector3f eye = whiteout::transform_point(
                    Vector3f{0, 0, 0}, wem::ToMatrix(tree.worldBind(i)) * toRender);
                const Vector3f target = whiteout::transform_point(camera->target, toRender);
                const Vector3f side = ::whiteout::cross(target - eye, Vector3f{0, 0, 1});
                renderer::Camera& view = app.Service().Scene().Camera();
                view.SetTarget(eye + (target - eye) * 0.6f);
                view.SetYaw(std::atan2(side.y, side.x));
                view.SetPitch(0.3f);
                view.SetDistance(std::max((target - eye).length() * 3.0f, 50.0f));
                return true;
            }
            return false;
        }
        // Back's bar where there are no levels: the gizmo's spaces, over a
        // selected node.
        if (panel == "edit-nodes-switch-space") {
            if (session->Nodes()->empty())
                return false;
            // Back's bar, held open by the shell, whose bar it is.
            session->Selection().Set(0);
            return true;
        }
        // The node wheel (EDIT_MODE_WHEEL_PLAN.md §2): both rings, and the Copy
        // and Show submenus over their dimmed parent. The harness has no
        // pointer, so nothing is hovered and nothing can fire — which is what
        // the baseline wants: the sectors as they are laid out, not one lit.
        if (panel.rfind("edit-nodes-wheel", 0) == 0) {
            // Show ▸ hangs off both rings: `-show` takes the empty one, and
            // `-show-selected` the selection's, where it is a list row.
            const bool show = panel == "edit-nodes-wheel-show" || panel == "edit-nodes-wheel-show-selected";
            const bool empty = panel == "edit-nodes-wheel-show" || panel == "edit-nodes-wheel-empty";
            // §11.5's own shot: nothing selected, and `--ui-shot-pointer` over
            // a node. The wheel must reach Ring A off the HOVER alone, so this
            // one arranges no selection at all.
            const bool onNode = panel == "edit-nodes-wheel-onnode";
            if (empty || onNode) {
                session->Selection().Clear();
            } else {
                const wem::NodeTree& tree = *session->Nodes();
                if (tree.empty())
                    return false;
                session->Selection().Set(0);
            }
            if (show) {
                // Three families off, so the pips have something to say: a ring
                // of eight identical marks would not show that the two states
                // read differently.
                edit::SetGroupShown(session->View(), edit::NodeKindGroup::Lights, false);
                edit::SetGroupShown(session->View(), edit::NodeKindGroup::Cameras, false);
                edit::SetGroupShown(session->View(), edit::NodeKindGroup::Collision, false);
            }
            NodeWheel::ShotSubmenu submenu = NodeWheel::ShotSubmenu::None;
            if (panel == "edit-nodes-wheel-copy")
                submenu = NodeWheel::ShotSubmenu::Copy;
            else if (show)
                submenu = NodeWheel::ShotSubmenu::Show;
            ws.nodeWheel_.HoldOpenForShot(submenu);
            return true;
        }
        // A rig with some of it hidden and some of it frozen (§3.1, §3.2): the
        // hidden nodes gone from the view, the frozen ones drawn grey, and one
        // of each carrying its mark in the list.
        if (panel == "edit-nodes-frozen") {
            const wem::NodeTree& tree = *session->Nodes();
            if (tree.size() < 3)
                return false;
            edit::NodeViewOptions& view = session->View();
            // Every other node from the second on, split between the two sets,
            // so both marks are in the list and neither takes the whole rig.
            for (u32 i = 1; i < tree.size(); i += 2) {
                if (i % 4 == 1)
                    view.hidden.Add(i);
                else
                    view.frozen.Add(i);
            }
            ws.nodeList_.Open();
            return true;
        }
        // The two emitter gizmos: a PopcornFX emitter's burst and a particle
        // emitter 1's spray, made as Create makes them, either side of the
        // model at chest height. The spray fills its cone, so its rim is a
        // ring rather than Create's flat fan.
        if (panel == "edit-nodes-gizmos") {
            wem::NodeTree& tree = *session->Nodes();
            f32 height = 0.0f;
            for (u32 i = 0; i < tree.size(); ++i)
                height = std::max(height, tree.worldBind(i).translation.z);
            height = std::max(height, 40.0f);
            const auto place = [&](edit::CreateTool tool, f32 side) {
                edit::NodeDraft draft = edit::BeginDraft(tool, tree, wem::kInvalidNode, {});
                draft.node.local.translation = Vector3f{0.0f, side * height * 0.45f, height * 0.6f};
                if (auto* pe1 = std::get_if<wem::Wc3ParticleEmitter1Payload>(&draft.node.payload)) {
                    pe1->latitude = 0.35f;
                    pe1->longitude = 3.14159265f;
                }
                return session->Commit(edit::AddNode(tree, std::move(draft.node)));
            };
            session->View().detail = edit::NodeDetail::All;
            return place(edit::CreateTool::Corn, 1.0f) && place(edit::CreateTool::Particle, -1.0f) &&
                   app.Edit().Apply();
        }
        // Every body and symbol side by side: two rows of nodes over the
        // model, made as Create makes them. Below, an event for each thing one
        // plays and the three lights; above, the attach point, the four
        // emitters and a FaceFX actor. And a camera in front of it all, picked
        // by its target, so the gizmo stands on the point it looks at.
        if (panel == "edit-nodes-kinds") {
            wem::NodeTree& tree = *session->Nodes();
            const renderer::model::Actor* actor = app.Playback().FocusActor();
            if (!actor)
                return false;
            f32 height = 0.0f;
            for (u32 i = 0; i < tree.size(); ++i)
                height = std::max(height, tree.worldBind(i).translation.z);
            height = std::max(height, 40.0f);
            const f32 step = height * 0.42f;
            bool made = true;
            const auto place = [&](edit::CreateTool tool, f32 column, f32 row, const char* name = "") {
                edit::NodeDraft draft = edit::BeginDraft(tool, tree, wem::kInvalidNode, name);
                draft.node.local.translation = Vector3f{0.0f, column * step, height * (1.2f + 0.45f * row)};
                if (auto* pe2 = std::get_if<wem::Wc3ParticleEmitter2Payload>(&draft.node.payload)) {
                    pe2->length = step * 0.45f;
                    pe2->width = step * 0.3f;
                    pe2->latitude = 25.0f;
                } else if (auto* pe1 = std::get_if<wem::Wc3ParticleEmitter1Payload>(&draft.node.payload)) {
                    pe1->latitude = 0.35f;
                    pe1->longitude = 3.14159265f;
                } else if (auto* ribbon = std::get_if<wem::Wc3RibbonEmitterPayload>(&draft.node.payload)) {
                    ribbon->heightAbove = step * 0.22f;
                    ribbon->heightBelow = step * 0.22f;
                } else if (auto* event = std::get_if<wem::EventPayload>(&draft.node.payload)) {
                    // What the name spells, as an imported one's payload says it.
                    const wem::EventName spelled = wem::ParseEventObjectName(name);
                    event->category = spelled.category;
                    event->code = spelled.code;
                }
                made = made && session->Commit(edit::AddNode(tree, std::move(draft.node)));
                return tree.size() - 1;
            };
            place(edit::CreateTool::Event, -3.0f, 0.0f, "SNDxDEMO");
            place(edit::CreateTool::Event, -2.0f, 0.0f, "SPLxDEMO");
            place(edit::CreateTool::Event, -1.0f, 0.0f, "FPTxDEMO");
            place(edit::CreateTool::Event, 0.0f, 0.0f, "SPNxDEMO");
            place(edit::CreateTool::OmniLight, 1.0f, 0.0f);
            for (const auto& [column, kind] : {std::pair{2.0f, wem::LightKind::Directional},
                                               std::pair{3.0f, wem::LightKind::Ambient}}) {
                const u32 light = place(edit::CreateTool::OmniLight, column, 0.0f);
                if (auto* payload = std::get_if<wem::LightPayload>(&tree.nodes[light].payload)) {
                    payload->kind = kind;
                    payload->attenuationEnd = 0.0f; // no ring across the row
                }
            }
            place(edit::CreateTool::Attachment, -2.5f, 1.0f);
            place(edit::CreateTool::Particle2, -1.5f, 1.0f);
            place(edit::CreateTool::Particle, -0.5f, 1.0f);
            place(edit::CreateTool::Ribbon, 0.5f, 1.0f);
            place(edit::CreateTool::Corn, 1.5f, 1.0f);
            const u32 face = place(edit::CreateTool::FaceFx, 2.5f, 1.0f);
            if (auto* payload = std::get_if<wem::Wc3FaceFxPayload>(&tree.nodes[face].payload))
                payload->actor.path = "Units/Human/Arthas/Arthas.facefx";

            edit::NodeDraft shot = edit::BeginDraft(edit::CreateTool::Camera, tree, wem::kInvalidNode, {});
            shot.node.local.translation = Vector3f{height * 1.6f, -height * 1.1f, height * 0.9f};
            std::get<wem::CameraPayload>(shot.node.payload).target = Vector3f{0.0f, -step, height * 0.8f};
            made = made && session->Commit(edit::AddNode(tree, std::move(shot.node)));
            session->Selection().Set(tree.size() - 1);
            ws.nodeOverlay_.PickCameraPart(*session, edit::CameraPart::Target);
            session->View().detail = edit::NodeDetail::All;
            session->Gizmo().tool = edit::TransformTool::Move;

            const Matrix44f toRender =
                edit::DocumentToRender(actor->worldTransform, actor->worldScale, session->Document().space);
            const Vector3f centre = whiteout::transform_point(Vector3f{0.0f, 0.0f, height * 1.05f}, toRender);
            const Vector3f top = whiteout::transform_point(Vector3f{0.0f, 0.0f, height * 2.05f}, toRender);
            renderer::Camera& view = app.Service().Scene().Camera();
            view.SetTarget(centre);
            view.SetDistance((top - centre).length() * 4.4f);
            view.SetPitch(0.12f);
            return made && app.Edit().Apply();
        }
        // Profile masks (edit/profile_mask.h): the other Warcraft III profile
        // added beside the drawn one, so the boxes have two to show, then a
        // node with children left out of the drawn profile -- the helper it
        // stands in as, in its Edit tab -- and, for the list, a leaf left out
        // too, listed greyed with the nodes outside.
        if (panel == "edit-nodes-mask" || panel == "edit-nodes-mask-list") {
            if (!AddSiblingProfileForShot(*session))
                return false;
            const wem::NodeTree& tree = *session->Nodes();
            u32 parent = wem::kInvalidNode;
            for (u32 i = 0; i < tree.size() && parent == wem::kInvalidNode; ++i)
                if (tree.nodes[i].parent < tree.size() && !tree.children(i).empty())
                    parent = i;
            u32 leaf = wem::kInvalidNode;
            for (u32 i = tree.size(); i-- > 0 && leaf == wem::kInvalidNode;)
                if (tree.children(i).empty() && tree.nodes[i].kind != wem::NodeKind::Camera && i != parent)
                    leaf = i;
            if (parent == wem::kInvalidNode || leaf == wem::kInvalidNode)
                return false;
            const wem::ProfileMask bits = edit::ProfileMaskBits(session->Document(), session->Profile()) |
                                          wem::ProfileBit(session->DrawnProfile());
            std::vector<u32> out = {parent};
            if (panel == "edit-nodes-mask-list")
                out.push_back(leaf);
            if (!session->Commit(edit::SetNodeProfiles(session->Document(), session->ModelIndex(), out, bits, false)))
                return false;
            if (panel == "edit-nodes-mask") {
                session->Selection().Set(parent);
                return app.Edit().Apply();
            }
            ws.nodeList_.ShowOutsideForShot();
            ws.nodeList_.Open();
            return app.Edit().Apply();
        }
        if (panel == "edit-nodes-list-filter") {
            edit::NodeFilter filter;
            filter.text = "ref";
            ws.nodeList_.FilterForShot(std::move(filter));
            ws.nodeList_.Open();
            return true;
        }
        if (panel == "edit-nodes-selected" || panel == "edit-nodes-inspect" ||
            panel == "edit-nodes-list" || panel == "edit-nodes-gizmo-drag") {
            const wem::NodeTree& tree = *session->Nodes();
            if (tree.empty())
                return false;
            // A node with children, so the gizmo is up in either tool on any
            // profile (a Classic leaf's turn is refused, the user's Q4) — and,
            // in the list, a picked row with rows under it.
            u32 pick = 0;
            for (u32 i = 0; i < tree.size(); ++i) {
                if (!tree.children(i).empty()) {
                    pick = i;
                    break;
                }
            }
            // The inspector on the node WDX_NODE names, for a form of its own,
            // or the gizmo on it.
            if (const char* named = std::getenv("WDX_NODE");
                named && (panel == "edit-nodes-inspect" || panel == "edit-nodes-gizmo-drag"))
                for (u32 i = 0; i < tree.size(); ++i)
                    if (tree.nodes[i].name.c_str() == std::string_view(named))
                        pick = i;
            session->Selection().Set(pick);
        }
        if (panel == "edit-nodes-list")
            ws.nodeList_.Open();
        // The gizmo mid-drag (EDIT_MODE_READABILITY_DESIGN.md §9), taken with
        // `--ui-shot-drag` on one of its handles. Snap on at a step a footman
        // spreads over several pixels, so the ticks along the axis are in the
        // picture as well as the guide and the readout.
        if (panel == "edit-nodes-gizmo-drag") {
            edit::TransformOptions& tools = session->Gizmo();
            tools.tool = edit::TransformTool::Move;
            tools.snapTranslate = true;
            tools.translateStep = 5.0f;
            // WDX_GIZMO_TOOL=scale drags a StarCraft rest's Scale instead.
            if (const char* tool = std::getenv("WDX_GIZMO_TOOL"); tool && std::string_view(tool) == "scale")
                tools.tool = edit::TransformTool::Scale;
        }
        // A type picked, so the tab shows its category, the lit button and
        // what the view is waiting for. The harness has no pointer, so the
        // node in hand is not drawn.
        if (panel == "edit-nodes-create") {
            // WDX_CREATE_TOOL arms another type, by its name key's last part
            // (`sc2_particle`); a Box otherwise.
            edit::CreateTool tool = edit::CreateTool::Box;
            if (const char* named = std::getenv("WDX_CREATE_TOOL"))
                for (u32 t = 0; t < static_cast<u32>(edit::CreateTool::Count); ++t) {
                    const std::string key = edit::CreateToolNameKey(static_cast<edit::CreateTool>(t));
                    if (key == std::string("edit.create.tool.") + named)
                        tool = static_cast<edit::CreateTool>(t);
                }
            ws.nodeOverlay_.BeginCreate(tool);
        }
        return true;
    }
    return false;
}

bool shots::NodesShots::AfterSettle(const ShotHost& host, std::string_view panel) {
    if (panel != "edit-nodes-repose-free-move" && panel != "edit-nodes-repose-apply" &&
        panel != "edit-nodes-repose-clip")
        return false;
    ViewerApp& app = host.app;
    edit::EditSession* session = app.Edit().Session();
    if (!session || !session->Nodes())
        return false;
    app.Service().SetActiveScene(app.Documents().ActiveScene());
    if (panel == "edit-nodes-repose-apply") {
        // The solve stood through the settle; the press empties the pose and
        // the rebuild draws the new rest, which the shot ticks cannot wait for.
        return app.Edit().MakeReposeRest() && app.Edit().Apply();
    }
    if (panel == "edit-nodes-repose-clip") {
        // Attack's middle taken as the pose, the frame the clip gate takes.
        const wem::Document& document = session->Document();
        ReposeState& repose = app.Edit().Repose();
        for (u32 c = 0; c < document.clips.size() && repose.clip == wem::kInvalidIndex; ++c) {
            std::string name = document.clips[c].name;
            for (char& ch : name)
                ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            if (document.clips[c].model == session->ModelIndex() && name.rfind("attack", 0) == 0)
                repose.clip = c;
        }
        if (repose.clip == wem::kInvalidIndex)
            return false;
        repose.clipMs = edit::ClipMs(document.clips[repose.clip]) / 2;
        return app.Edit().TakeReposeClipFrame();
    }
    // A pad moved off what it hangs from — the first node the record calls a
    // Pad, else a Prop — as a free move with Auto IK on: it and the mesh it
    // holds follow the step, and nothing above it swings (§4).
    wem::Document& document = session->Document();
    const u32 model = session->ModelIndex();
    const wem::NodeTree& tree = *session->Nodes();
    u32 pad = wem::kInvalidNode;
    for (const wem::RigRole role : {wem::RigRole::Pad, wem::RigRole::Prop})
        for (u32 n = 0; n < tree.size() && pad == wem::kInvalidNode; ++n)
            if (tree.nodes[n].rig.role == role)
                pad = n;
    if (pad == wem::kInvalidNode)
        return false;
    session->Selection().Set(pad);
    edit::ReposeGesture gesture =
        edit::BeginReposeGesture(document, model, std::span<const u32>(&pad, 1), pad, edit::TransformTool::Move,
                                 session->Gizmo().chainLength, true, app.Edit().Repose().mirrorDrag);
    if (!edit::ApplyReposeIk(document, model, gesture.drag, Matrix44f::translation(Vector3f{0, 0, 15})))
        return false;
    edit::SkinSetupEdit step = edit::EndReposeGesture(document, model, gesture);
    if (!step.empty())
        session->Commit(std::move(step));
    session->MarkWritten();
    return true;
}

std::optional<std::pair<std::string, ImVec2>> shots::NodesShots::SelectionScreen(const ShotHost& host) {
    NodesWorkspace& ws = NodesOf(host);
    const edit::EditSession* session = host.app.Edit().Session();
    const wem::NodeTree* tree = session ? session->Nodes() : nullptr;
    const u32 node = session ? session->Selection().Primary() : wem::kInvalidNode;
    const std::optional<ImVec2> at = ws.nodeOverlay_.ScreenOf(node);
    if (!tree || node >= tree->size() || !at)
        return std::nullopt;
    return std::pair{tree->nodes[node].name, *at};
}

namespace shots {

namespace {

// The shots this file takes, as scripts/ui-shots.ps1 runs them (shot_table.h).
constexpr ShotInstance kRows[] = {
    {.name = "edit-nodes-switch-space"},

    // The wheels' halves of it: Show off the selection ring, and Skin's View.
    {.name = "edit-nodes-wheel-show-selected"},
    {.name = "edit-nodes-list-filter"},
    {.name = "edit-nodes-gizmos"},
    {.name = "edit-nodes-mask"},
    {.name = "edit-nodes-mask-list"},

    // The Nodes workspace. Kael'thas is an HD rig with no camera, emitter,
    // collider, event or FaceFX actor, so the shots of those take a model that has one.
    {.name = "edit-nodes"},
    {.name = "edit-nodes-selected"},
    {.name = "edit-nodes-xray"},
    {.name = "edit-nodes-inspect"},

    // WDX_NODE puts the inspector on an attachment, a form of its own.
    {.id = "edit-nodes-inspect-named", .name = "edit-nodes-inspect", .env = "WDX_NODE=Ref_Chest"},
    {.name = "edit-nodes-list"},
    {.name = "edit-nodes-create"},

    // WDX_CREATE_TOOL arms a StarCraft II particle system, with the tab's Shape option.
    {.id = "edit-nodes-create-sc2",
     .name = "edit-nodes-create",
     .model = "$SC2/marinetychus.m3",
     .env = "WDX_CREATE_TOOL=sc2_particle"},
    {.name = "edit-nodes-kinds"},
    {.name = "edit-nodes-frozen"},
    {.name = "edit-nodes-constraint"},
    {.name = "edit-nodes-display"},
    {.name = "edit-nodes-display-many"},
    {.name = "edit-nodes-solid"},
    {.name = "edit-nodes-helpers"},
    // The Edit tab's IK section on Kael'thas's left foot, IK added there; its goal,
    // shaped and coloured, its display first; a helper boxed, its size handles up.
    {.name = "edit-nodes-ik"},
    {.name = "edit-nodes-ik-goal"},
    {.name = "edit-nodes-handles"},

    // Kael'thas's four helpers from the fourth shape on, 40 units wide, the last one picked.
    {.id = "edit-nodes-helpers-shaped",
     .name = "edit-nodes-helpers",
     .env = "WDX_HELPER_SHAPE=3\nWDX_HELPER_WIDTH=40\nWDX_NODE=HittestFuzzy06_stretch"},
    {.name = "edit-nodes-orient"},
    {.name = "edit-nodes-lookat"},
    {.name = "edit-nodes-wheel"},
    {.name = "edit-nodes-wheel-empty"},
    {.name = "edit-nodes-wheel-copy"},
    {.name = "edit-nodes-wheel-show"},

    // The ring a node under the pointer earns: (640, 400) is Ref_Center on Kael'thas.
    {.name = "edit-nodes-wheel-onnode", .args = "--ui-shot-pointer 640 400"},

    // Move's up arrow pulled from mid-shaft, measured on the still of this shot at
    // 1280 (origin (648, 403), tip (648, 298)): the snap's ticks, guide and readout.
    {.name = "edit-nodes-gizmo-drag", .args = "--ui-shot-drag 648 350 648 310"},

    // WDX_GIZMO_TOOL=scale: a StarCraft rest's Scale, Tychus's root, its X cube at (635, 342).
    {.id = "edit-nodes-gizmo-drag-scale",
     .name = "edit-nodes-gizmo-drag",
     .args = "--ui-shot-drag 635 342 685 338",
     .model = "$SC2/marinetychus.m3",
     .env = "WDX_GIZMO_TOOL=scale"},

    // An explicit rig's bind beside its rest, and a StarCraft II system's body and
    // Shape handles (EDIT_MODE_SC2_EFFECTS_PLAN.md X2).
    {.name = "edit-nodes-bind", .model = "$SC2/marinetychus.m3"},
    {.name = "edit-nodes-shape", .model = "$SC2/marinetychus.m3"},
    {.name = "edit-nodes-shape-box-shell", .model = "$SC2/marinetychus.m3"},
    {.name = "edit-nodes-emitter", .model = "$CORPUS/MDL/Dark Soldier/DarkSoldier_Hero.mdx"},
    {.name = "edit-nodes-collision", .model = "$SAMPLES/two_handed_obsidian_knight.wem"},
    {.name = "edit-nodes-event", .model = "$SAMPLES/two_handed_obsidian_knight.wem"},
    {.name = "edit-nodes-event-pick",
     .model = "$SAMPLES/two_handed_obsidian_knight.wem",
     .env = "WDX_EVENT_SEARCH=footman"},
    {.name = "edit-nodes-camera", .model = "$SAMPLES/obsidian_knight_portrait.wem"},

    // The knight's actor names 26 bones it does not have: the form's mismatch. The
    // portrait's fits, which is the form -align is of (on one model the two are one picture).
    {.name = "edit-nodes-facefx", .model = "$CORPUS/hero_obsidian_knight.mdx"},
    {.name = "edit-nodes-facefx-pick",
     .model = "$SAMPLES/obsidian_knight_portrait.wem",
     .env = "WDX_PICK_FILTER=footman"},
    {.name = "edit-nodes-facefx-align", .model = "$SAMPLES/obsidian_knight_portrait.wem"},

    // Reposing on a classic rig, which the T-Pose tool turns (an HD one, Kael'thas
    // or the knights, is already in the pose and solves to nothing). The Dark Soldier
    // has the Attack clip -clip takes and a prop, its hammer, for -free-move.
    {.name = "edit-nodes-repose", .model = "$CORPUS/MDL/Dark Soldier/DarkSoldier_Hero.mdx"},
    {.name = "edit-nodes-repose-solved", .model = "$CORPUS/MDL/Dark Soldier/DarkSoldier_Hero.mdx"},
    {.name = "edit-nodes-repose-report", .model = "$CORPUS/MDL/Dark Soldier/DarkSoldier_Hero.mdx"},

    // WDX_TPOSE_TWIN: the same report scored against an HD twin, the knight.
    {.id = "edit-nodes-repose-report-twin",
     .name = "edit-nodes-repose-report",
     .model = "$CORPUS/MDL/Dark Soldier/DarkSoldier_Hero.mdx",
     .env = "WDX_TPOSE_TWIN=$CORPUS/hero_obsidian_knight.mdx"},
    {.name = "edit-nodes-repose-fit", .model = "$CORPUS/MDL/Dark Soldier/DarkSoldier_Hero.mdx"},
    {.name = "edit-nodes-repose-free-move",
     .model = "$CORPUS/MDL/Dark Soldier/DarkSoldier_Hero.mdx"},
    {.name = "edit-nodes-repose-apply", .model = "$CORPUS/MDL/Dark Soldier/DarkSoldier_Hero.mdx"},
    {.name = "edit-nodes-repose-clip", .model = "$CORPUS/MDL/Dark Soldier/DarkSoldier_Hero.mdx"},
    {.id = "walk-nodes-sc2-light-flag-undo",
     .name = "edit-nodes-inspect",
     .args = "--ui-shot-steps $WALKS/walk-nodes-sc2-light-flag-undo.txt",
     .model = "$SC2/marinetychus.m3",
     .env = "WDX_NODE=Star2Omni01"},
};

} // namespace

const ShotScenario kNodesShots{"nodes", kRows, &NodesShots::Open, &NodesShots::AfterSettle};

} // namespace shots

} // namespace whiteout::flakes
