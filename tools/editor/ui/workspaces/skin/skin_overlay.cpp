#include "edit/anim_clip_read.h"
#include "ui/hotkeys.h"
#include "ui/text_layout.h"
#include "ui/workspaces/skin/skin_overlay.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "edit/drawn_file.h"
#include "edit/edit_document.h"
#include "edit/edit_scope.h"
#include "edit/edit_session.h"
#include "edit/edit_space.h"
#include "edit/mesh_pick.h"
#include "edit/node_view.h"
#include "edit/select_combine.h"
#include "edit/skin_pose.h"
#include "edit/transform_options.h"
#include "io/load_task.h"
#include "io/mdx_model_adapter.h"
#include "localization.h"
#include "renderer/camera.h"
#include "renderer/core/weight_colour.h"
#include "renderer/core/weight_slots.h"
#include "renderer/model/model_instance.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "renderer/scene_overlay.h"
#include "ui/services/node_overlay.h"
#include "ui/theme_ink.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"
#include "ui/widgets.h"

#include "imgui_gizmo.h"
#include "imgui_palette.h"
#include "imgui_theme.h"

#include <whiteout/models/wem/skinning/generate.h>
#include <whiteout/models/wem/skinning/mirror.h>
#include <whiteout/utils/simple_thread_pool.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>
#include <string>
#include <thread>

namespace whiteout::flakes {

namespace {

namespace model = renderer::model;
namespace core = renderer::core;
namespace wem = ::whiteout::models::wem;
namespace skinning = ::whiteout::models::wem::skinning;

constexpr u32 kNone = ~0u;
// The Nodes marquee's colours, so a drag reads the same in every workspace.
constexpr ImU32 kHoverRing = IM_COL32(255, 235, 140, 235);
constexpr ImU32 kHoverDot = IM_COL32(255, 255, 255, 255);
/// The brush ring, and the radial control that sizes it (§7.1, UX §10).
constexpr ImU32 kBrushRing = IM_COL32(255, 220, 120, 210);
constexpr ImU32 kBrushCore = IM_COL32(255, 220, 120, 70);
/// The hovered point's dot and ring, in pixels (§4.3).
constexpr f32 kHoverRadius = 7.0f;

/// Mirror's arguments as the session keeps them (§7.5).
edit::MirrorRequest MirrorOf(const edit::SkinToolState& tools) {
    edit::MirrorRequest request;
    request.axis = static_cast<skinning::MirrorAxis>(tools.mirrorAxis);
    request.positive = tools.mirrorPositive;
    request.topology = tools.mirrorTopology;
    return request;
}

bool InSkin(const DocumentState& state) {
    return state.mode == ViewerMode::Edit && state.workspace == Workspace::Skin;
}

const std::vector<u32>& GeosetsOf(const DocumentState& state, u32 mesh) {
    static const std::vector<u32> kNoGeosets;
    return mesh < state.drawn->Parts().size() ? state.drawn->Parts()[mesh] : kNoGeosets;
}

bool Hidden(const DocumentState& state, u32 geoset) {
    return std::binary_search(state.hiddenGeosets.begin(), state.hiddenGeosets.end(),
                              static_cast<i32>(geoset));
}

bool Frozen(const DocumentState& state, u32 geoset) {
    return std::binary_search(state.frozenGeosets.begin(), state.frozenGeosets.end(),
                              static_cast<i32>(geoset));
}

} // namespace

SkinOverlay::SkinOverlay(UiContext& ctx, NodeOverlay& nodes) : ctx_(ctx), nodes_(nodes) {}

// ---- The frame ----------------------------------------------------------------

Vector3f SkinOverlay::EyeInDocument() const {
    return ::whiteout::transform_point(camera_.eye, Matrix44f::inverse(toRender_));
}

Vector3f SkinOverlay::SightInDocument() const {
    return camera_.orthographic
               ? ::whiteout::transform_normal(camera_.forward, Matrix44f::inverse(toRender_)).normalized()
               : Vector3f{0, 0, 0};
}

bool SkinOverlay::Prepare(edit::EditSession& session) {
    ViewerApp& app = ctx_.app;
    DocumentState& state = app.Documents().ActiveState();
    model::Actor* actor = app.Playback().FocusActor();
    const wem::Model& mdl = session.Document().models[session.ModelIndex()];
    const u32 meshCount = static_cast<u32>(mdl.meshes.size());
    session.SkinPicks().Resize(meshCount);
    FollowJournal(session);
    if (resendAll_) {
        resendAll_ = false;
        std::vector<u32> all(meshCount);
        for (u32 m = 0; m < meshCount; ++m)
            all[m] = m;
        SendLiveSkin(all);
    }

    // EDIT_MODE_MESH §3.4's filter, unchanged (§3.5).
    const bool ghosts = session.SkinView().hiddenMeshes;
    pickable_.assign(meshCount, 0);
    // A mesh the Mesh wheel froze is not picked here either.
    for (u32 m = 0; m < meshCount; ++m) {
        bool viewHidden = false;
        bool frozen = false;
        for (const u32 g : GeosetsOf(state, m)) {
            viewHidden = viewHidden || Hidden(state, g);
            frozen = frozen || Frozen(state, g);
        }
        pickable_[m] = edit::WhyMeshAbsent(mdl, m, session.Profile(), viewHidden, ghosts) ==
                                   edit::MeshAbsence::None &&
                               !frozen
                           ? 1
                           : 0;
    }

    // The on-screen map is refilled at every rebuild, and on entering; the
    // derived state follows it. By the rebuild's serial, not the map's size:
    // an undo of a geometry edit in Skin rebuilds with the same geoset count
    // and other vertices (EDIT_MODE_MODELLING_DESIGN.md §7.2).
    if (state.drawn->Vertices().size() != mapSize_ || state.rebuildSerial != mapBuild_) {
        mapSize_ = state.drawn->Vertices().size();
        mapBuild_ = state.rebuildSerial;
        ++mapRevision_;
    }
    frame_.Refresh(session, *state.drawn, mapRevision_,
                   app.Edit().SkinAs(state), ClassicOffered());

    // Where the strip, the hand moves and Flex put the model (§11.2). At Rest
    // with nothing moved by hand the pose is EMPTY, not an identity one, and
    // the cast then leaves every vertex where the document put it.
    TickPoseMotion(session);
    RefreshPose(session);
    cast_.Update(mdl, pickable_, pose_, session.MeshNumbering(), session.TopologyNumberings(),
                 session.PositionNumberings());
    // And the measurement, off the cast the pick already keeps posed (§11.3).
    SampleStress(session);
    return true;
}

// ---- The pose (§11.2) ---------------------------------------------------------

bool SkinOverlay::Posed() const {
    const edit::EditSession* session = ctx_.app.Edit().Session();
    return session && !session->PoseStrip().deltas.empty();
}

bool SkinOverlay::TestPose() const {
    const edit::EditSession* session = ctx_.app.Edit().Session();
    return session && session->PoseStrip().testing;
}

void SkinOverlay::SetTestPose(bool on) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    edit::PoseStripState& strip = session->PoseStrip();
    if (!on) {
        // What the run put up and wrote over goes back first, so the pose
        // kept for the next time is the user's.
        if (strip.stress.running)
            StopStress();
        posing_ = false;
        if (session->SkinTools().tool == edit::SkinTool::Pose)
            session->SkinTools().tool = edit::SkinTool::Select;
    }
    edit::SetTestPose(strip, on);
}

void SkinOverlay::RefreshPose(edit::EditSession& session) {
    const edit::PoseStripState& strip = session.PoseStrip();
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();

    // What the pose is OF, as a fingerprint rather than a compare: it is a
    // matrix per node and an influence list per vertex, and an animation
    // playing moves the strip every frame.
    u64 print = 0xcbf29ce484222325ull;
    const auto mix = [&](u64 value) { print = (print ^ value) * 0x100000001B3ull; };
    const auto mixF = [&](f32 value) {
        u32 bits = 0;
        std::memcpy(&bits, &value, sizeof(bits));
        mix(bits);
    };
    mix(strip.rest ? 1u : 0u);
    mix(strip.clip);
    mix(strip.ms);
    mix(strip.deltas.size());
    for (const edit::NodeDelta& delta : strip.deltas) {
        mix(delta.node);
        mixF(delta.rotation.x);
        mixF(delta.rotation.y);
        mixF(delta.rotation.z);
        mixF(delta.rotation.w);
        mixF(delta.translation.x);
        mixF(delta.translation.y);
        mixF(delta.translation.z);
    }
    mix(frame_.written.generation);
    mix(session.MeshNumbering());
    // A geometry edit moves the positions the pose starts from (§7.2).
    for (const u32 counter : session.PositionNumberings())
        mix(counter);
    if (print == poseKey_)
        return;
    poseKey_ = print;

    // The frames are wanted whatever the strip says: the Pose gizmo stands on
    // one, and at rest that is `worldBind`, which `PoseNodes` also gives.
    edit::PoseTime when;
    if (!strip.rest && edit::IsModelClip(document, model, strip.clip)) {
        when.clip = strip.clip;
        when.ms = strip.ms;
        when.globalMs = static_cast<i32>(strip.ms);
    }
    nodePose_ = edit::PoseNodes(document, model, when, strip.deltas);

    // A pivot rig's rest skin is the identity. An explicit rig draws its rest
    // through `worldBind · inverseBind`, which is not: Marine's stands 2.2
    // units off its vertices (EDIT_MODE_SC2_PROFILE_PLAN.md S3.3).
    if (strip.AtRest() && document.models[model].nodes.rig == wem::RigConvention::PivotRelative) {
        pose_.skin.clear();
        pose_.written.clear();
        writtenPoseKey_ = ~0ull;
        ++pose_.key;
        return;
    }
    pose_.skin = nodePose_.skin;
    // What the FILE binds, not the document's weights: the pick has to agree
    // with the surface on screen, and that is the written skin (§3.5, §4.1).
    // It depends on the written skin alone, so a pose that moves every frame --
    // playback, Flex, the stress test -- reuses it; and it is read one geoset
    // walk per mesh, the first geoset naming a vertex speaking for it, as
    // `WrittenOf` does -- asking `WrittenOf` per vertex scans the geoset each
    // time.
    u64 writtenKey = (static_cast<u64>(frame_.written.generation) << 32) ^
                     static_cast<u64>(session.MeshNumbering());
    // And the vertices it is per: a geometry edit renumbers them (§7.2).
    for (const u32 counter : session.TopologyNumberings())
        writtenKey = (writtenKey ^ counter) * 0x100000001B3ull;
    if (writtenKey != writtenPoseKey_ || pose_.written.empty()) {
        writtenPoseKey_ = writtenKey;
        const std::vector<wem::Mesh>& meshes = document.models[model].meshes;
        pose_.written.assign(meshes.size(), {});
        for (u32 m = 0; m < meshes.size() && m < frame_.written.meshes.size(); ++m) {
            const u32 vertices = meshes[m].vertexCount();
            std::vector<std::vector<wem::geom::Influence>>& out = pose_.written[m];
            out.assign(vertices, {});
            std::vector<u8> seen(vertices, 0);
            for (const wem::WrittenGeosetSkin& geoset : frame_.written.meshes[m].geosets) {
                for (usize v = 0; v < geoset.vertices.size() && v < geoset.influences.size(); ++v) {
                    const u32 vertex = geoset.vertices[v];
                    if (vertex >= vertices || seen[vertex] != 0)
                        continue;
                    seen[vertex] = 1;
                    out[vertex].reserve(geoset.influences[v].size());
                    for (const wem::WrittenInfluence& one : geoset.influences[v])
                        out[vertex].push_back({one.node, one.weight});
                }
            }
        }
    }
    ++pose_.key;
}

namespace {

/// Row @p row of @p m as a direction, or +Z when it is degenerate.
Vector3f AxisOf(const Matrix44f& m, i32 row) {
    const Vector3f a{m.data[row][0], m.data[row][1], m.data[row][2]};
    return a.length_squared() > 1e-10f ? a.normalized() : Vector3f{0, 0, 1};
}

} // namespace

u32 SkinOverlay::MarkerAt(const wem::NodeTree& tree, ImVec2 at) const {
    u32 nearest = wem::kInvalidNode;
    f32 best = ui::kNodeMarkerPixels;
    for (u32 n = 0; n < tree.size() && n < nodePose_.frame.size(); ++n) {
        if (tree.nodes[n].kind != wem::NodeKind::Bone)
            continue;
        const Matrix44f frame = nodePose_.frame[n] * toRender_;
        ImVec2 screen;
        f32 depth = 0.0f;
        if (!tools::WorldToScreen(camera_, Vector3f{frame.data[3][0], frame.data[3][1], frame.data[3][2]},
                                  &screen, &depth))
            continue;
        const f32 away = std::sqrt((screen.x - at.x) * (screen.x - at.x) + (screen.y - at.y) * (screen.y - at.y));
        if (away < best) {
            best = away;
            nearest = n;
        }
    }
    return nearest;
}

SkinOverlay::Under SkinOverlay::UnderPointer(ImVec2 at) const {
    Under under;
    const edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || !ImGui::IsMousePosValid(&at))
        return under;
    const wem::Model& mdl = session->Document().models[session->ModelIndex()];
    // The rig is drawn in x-ray over the surface, so the marker is what the
    // pointer is on when there is one (UX §4.3).
    if (session->SkinView().bones && ctx_.app.OverlaysShown())
        under.marker = MarkerAt(mdl.nodes, at);
    const std::span<const skinning::PointTable> points = session->AllPoints();
    Vector3f origin, direction;
    tools::ScreenToRay(camera_, at, &origin, &direction);
    const edit::SkinHit hit = edit::PickSkin(mdl, cast_, points, toRender_, origin, direction, pickable_);
    if (!hit.Hit() || hit.mesh >= points.size() || hit.mesh >= mdl.meshes.size())
        return under;
    const wem::Mesh& mesh = mdl.meshes[hit.mesh];
    for (const u32 vertex : points[hit.mesh].membersOf(hit.point)) {
        if (vertex >= mesh.skin.vertexCount())
            continue;
        for (const wem::geom::Influence& influence : mesh.skin.forVertex(vertex)) {
            const auto same = std::find_if(under.influences.begin(), under.influences.end(),
                                           [&](const wem::geom::Influence& had) { return had.bone == influence.bone; });
            if (same == under.influences.end())
                under.influences.push_back(influence);
            else
                same->weight = std::max(same->weight, influence.weight);
        }
    }
    return under;
}

namespace {

/// The bone that weighs most among @p influences, or `kInvalidNode` for none.
u32 HeaviestBone(std::span<const wem::geom::Influence> influences) {
    u32 best = wem::kInvalidNode;
    f32 heaviest = 0.0f;
    for (const wem::geom::Influence& influence : influences)
        if (influence.weight > heaviest) {
            heaviest = influence.weight;
            best = influence.bone;
        }
    return best;
}

} // namespace

void SkinOverlay::RunBonePick(edit::EditSession& session, bool blocked) {
    const ImGuiIO& io = ImGui::GetIO();
    // Never under a gesture: a stroke with Alt pressed mid-way is still a stroke.
    const bool busy = stroke_ || posing_ || pressing_ || envelopeHandle_ != 0 || radial_ != 0 || newPart_;
    if (!io.KeyAlt || busy || blocked || !ImGui::IsMousePosValid()) {
        aimPress_ = false;
        return;
    }
    // The bone drawn under the pointer; where the rig is put away, or the
    // pointer is on none of it, the one that weighs most on the surface there.
    u32 bone = nodes_.BoneUnder(io.MousePos);
    if (bone == wem::kInvalidNode)
        bone = HeaviestBone(UnderPointer(io.MousePos).influences);
    const wem::NodeTree& tree = session.Document().models[session.ModelIndex()].nodes;
    if (bone < tree.size()) {
        nodes_.LightBone(bone);
        const wem::Node& node = tree.nodes[bone];
        ui::DrawPointerHint(ImGui::GetBackgroundDrawList(), node.name.empty() ? wem::ToString(node.kind) : node.name.c_str(),
                            ui::PointerWaiting(), i18n::tr("skin.hint.pickbone"));
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    }
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        aimPress_ = true;
        aimAt_ = io.MousePos;
    }
    if (!aimPress_ || ImGui::IsMouseDown(ImGuiMouseButton_Left))
        return;
    aimPress_ = false;
    // A press that travelled was the camera's pan, which Alt still is.
    const f32 dx = io.MousePos.x - aimAt_.x;
    const f32 dy = io.MousePos.y - aimAt_.y;
    if (bone < tree.size() && std::sqrt(dx * dx + dy * dy) <= ui::kMarqueeThreshold)
        session.SetPrimaryBone(bone);
}

bool SkinOverlay::RunPoseTool(edit::EditSession& session, bool blocked) {
    const wem::Model& mdl = session.Document().models[session.ModelIndex()];
    const wem::NodeTree& tree = mdl.nodes;
    const edit::PoseStripState& strip = session.PoseStrip();
    ImDrawList* dl = ImGui::GetBackgroundDrawList();

    // A click picks a bone, whatever else the frame does: the gizmo is on the
    // primary bone, so choosing one has to be possible with the tool up (§2.6).
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    if (!posing_ && !blocked && ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
        !tools::GizmoIsDragging()) {
        const u32 nearest = MarkerAt(tree, mouse);
        if (nearest != wem::kInvalidNode)
            session.SetPrimaryBone(nearest);
    }

    const u32 primary = session.PrimaryBone();
    if (primary >= tree.size() || primary >= nodePose_.frame.size())
        return false;
    // Nothing edits while the animation plays, as in Animations (§11.1).
    if (!strip.rest && strip.playing)
        return false;

    const Matrix44f frameOf = nodePose_.frame[primary] * toRender_;
    tools::GizmoFrame gizmo;
    gizmo.origin = Vector3f{frameOf.data[3][0], frameOf.data[3][1], frameOf.data[3][2]};
    const edit::TransformOptions& opts = session.Gizmo();
    if (opts.space == edit::TransformSpace::Local) {
        for (i32 a = 0; a < 3; ++a)
            gizmo.axis[a] = AxisOf(frameOf, a);
    } else if (opts.space == edit::TransformSpace::Parent) {
        const u32 parent = tree.nodes[primary].parent;
        if (parent < tree.size() && parent < nodePose_.frame.size()) {
            const Matrix44f at = nodePose_.frame[parent] * toRender_;
            for (i32 a = 0; a < 3; ++a)
                gizmo.axis[a] = AxisOf(at, a);
        }
    } else if (opts.space == edit::TransformSpace::View) {
        tools::AlignToView(gizmo, camera_);
    }

    const bool invert = ImGui::GetIO().KeyCtrl;
    tools::GizmoOptions options;
    options.owner = tools::GizmoOwner::Skin;
    options.mode = session.SkinTools().move ? tools::GizmoMode::Move : tools::GizmoMode::Rotate;
    options.pixelRadius = ui::kGizmoRadius;
    options.dpiScale = ImGuiDpiScale();
    if (opts.snapTranslate != invert)
        options.translateSnap = std::max(opts.translateStep, 0.001f);
    if (opts.snapRotate != invert)
        options.rotateSnapRad = std::max(opts.rotateStepDeg, 0.1f) * 3.14159265f / 180.0f;
    options.inputEnabled = !blocked;

    const tools::GizmoResult result = tools::DrawGizmo(dl, camera_, gizmo, options);
    if (posing_ && hotkeys::Pressed(hotkeys::Hotkey::Cancel)) {
        // Esc puts the bone back where the drag found it, as every gesture
        // does (§2.4). The gizmo is held until the release; nothing it reports
        // until then is applied.
        edit::SetDelta(session.PoseStrip().deltas, poseBefore_);
        posing_ = false;
        poseMoved_ = false;
        poseCancelled_ = true;
    }
    if (poseCancelled_ && result.ended)
        poseCancelled_ = false;
    if (result.began && !poseCancelled_) {
        posing_ = true;
        poseMoved_ = false;
        // The delta the bone already carries, and the frame the drag's TOTAL
        // world delta is solved against: each frame writes over this base
        // rather than over the frame before it (§11.2).
        const edit::NodeDelta* held = edit::FindDelta(strip.deltas, primary);
        poseBefore_ = held ? *held : edit::NodeDelta{primary, {0, 0, 0, 1}, {0, 0, 0}};
        poseBefore_.node = primary;
        poseFrame_ = edit::SolveFrameOf(tree, nodePose_, primary);
    }
    if (posing_ && result.changed) {
        poseMoved_ = true;
        // The drag is a world delta in RENDER space; the pose is the
        // document's, as the Animations gizmo does it.
        const Matrix44f inDocument =
            toRender_ * result.delta * Matrix44f::inverse(toRender_);
        edit::NodeDelta moved = poseBefore_;
        if (session.SkinTools().move) {
            const Vector3f step = edit::StepInBasis(poseFrame_, inDocument);
            moved.translation.x += step.x;
            moved.translation.y += step.y;
            moved.translation.z += step.z;
        } else {
            moved.rotation =
                edit::ComposeTurn(poseBefore_.rotation, edit::TurnInBasis(poseFrame_, inDocument));
        }
        edit::SetDelta(session.PoseStrip().deltas, moved);
    }
    if (posing_ && result.ended) {
        posing_ = false;
        poseMoved_ = false;
    }
    return result.hovered || result.dragging;
}

// ---- The classic file (§12.6) --------------------------------------------------

bool SkinOverlay::ClassicOffered() const {
    const edit::EditSession* session = ctx_.app.Edit().Session();
    // The tools are offered where there IS a classic file: a document that
    // carries the profile. The export dialog cannot make one out of a document
    // that does not (C28).
    return session && session->Document().carries(wem::ProfileId::Wc3Classic);
}

std::string SkinOverlay::ClassicPinPreview(u16 k) const {
    const edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return {};
    const edit::SkinSelection& picks = session->SkinPicks();
    const wem::Model& mdl = session->Document().models[session->ModelIndex()];
    if (picks.primaryMesh >= mdl.meshes.size() || picks.primaryVertex == wem::kInvalidIndex)
        return {};
    const wem::Mesh& mesh = mdl.meshes[picks.primaryMesh];
    if (picks.primaryVertex >= mesh.skin.vertexCount())
        return {};
    // The `k` heaviest, which is what a pin means: it counts bones rather than
    // naming them, so it cannot go stale when the arm is repainted.
    std::vector<wem::geom::Influence> held(mesh.skin.forVertex(picks.primaryVertex).begin(),
                                           mesh.skin.forVertex(picks.primaryVertex).end());
    std::sort(held.begin(), held.end(),
              [](const wem::geom::Influence& a, const wem::geom::Influence& b) {
                  return a.weight > b.weight;
              });
    const usize take = k == 0 ? held.size() : std::min<usize>(k, held.size());
    std::string out;
    for (usize i = 0; i < take; ++i) {
        if (held[i].bone >= mdl.nodes.size())
            continue;
        if (!out.empty())
            out += " + ";
        out += mdl.nodes.nodes[held[i].bone].name;
    }
    return out;
}

void SkinOverlay::SetClassicPin(u16 k) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || session->SkinPicks().Empty())
        return;
    wem::Model& mdl = session->Document().models[session->ModelIndex()];
    const edit::SkinSelection& picks = session->SkinPicks();
    const std::span<const skinning::PointTable> points = session->AllPoints();

    edit::SkinSetupCapture capture;
    for (u32 m = 0; m < mdl.meshes.size(); ++m) {
        if (!edit::ScopeOf(picks, m, points).empty())
            edit::CaptureSkinLayer(capture, mdl, m, wem::geom::names::kClassicBones);
    }
    for (u32 m = 0; m < mdl.meshes.size(); ++m) {
        const std::vector<u32> scope = edit::ScopeOf(picks, m, points);
        if (scope.empty())
            continue;
        const std::span<u16> pins = mdl.meshes[m].attributes.getOrCreate<u16>(
            wem::geom::names::kClassicBones, wem::geom::Domain::Vertex, wem::geom::AttrType::U16);
        // Every member, because the group is a property of the POINT and a
        // seam whose two halves pin differently is a seam that opens (§3.2).
        for (const u32 point : scope)
            for (const u32 vertex : points[m].membersOf(point))
                if (vertex < pins.size())
                    pins[vertex] = k;
    }
    session->Commit(edit::MakeSkinSetupEdit(mdl, std::move(capture)));
    // A pin changes the classic file and nothing else, so what has to be
    // re-sent is the live skin (§11.6) -- and only while that file is shown.
    if (frame_.written.classic) {
        std::vector<u32> meshes;
        for (u32 m = 0; m < mdl.meshes.size(); ++m)
            if (!edit::ScopeOf(picks, m, points).empty())
                meshes.push_back(m);
        SendLiveSkin(meshes);
    }
}

void SkinOverlay::Quantize() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || session->SkinPicks().Empty())
        return;
    // In a document that also carries Reforged, Quantize flattens those
    // weights too: the one case where it reaches a file not on screen (UX §9).
    if (AskFirst(edit::SkinAskCommand::Quantize, nullptr, {}, [this] { Quantize(); }))
        return;
    SettleEnvelopePreview();
    const edit::WrittenSkins& classic = frame_.Classic();
    if (!classic.classic)
        return;
    wem::Model& mdl = session->Document().models[session->ModelIndex()];
    edit::SkinEdit made = edit::QuantizeToClassic(mdl, session->SkinPicks(), session->AllPoints(),
                                                  classic.meshes);
    if (made.empty())
        return;
    const std::vector<u32> meshes = MeshesOf(made);
    session->Commit(std::move(made));
    SendLiveSkin(meshes);
}

void SkinOverlay::SelectClassic(ClassicSet which, f32 tolerance) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    const wem::Model& mdl = session->Document().models[session->ModelIndex()];
    edit::ClassicPoints found;
    switch (which) {
    case ClassicSet::Merged:
        found = edit::MergedPoints(mdl, frame_.Classic());
        break;
    case ClassicSet::Pinned:
        found = edit::PinnedPoints(mdl);
        break;
    case ClassicSet::Tolerance:
        found = edit::TolerancePoints(mdl, frame_.Classic(), pose_.skin, session->AllPoints(),
                                      tolerance);
        break;
    }
    ApplyFound(*session, found.meshes);
}

// ---- New Part (§9.2) and Soften (§9.4) --------------------------------------

void SkinOverlay::ArmNewPart() {
    const edit::EditSession* session = ctx_.app.Edit().Session();
    // Nothing to give the bone, and no parent to hang it from: the command is
    // refused rather than armed to do nothing.
    if (!session || session->SkinPicks().Empty())
        return;
    newPart_ = true;
}

void SkinOverlay::CancelNewPart() {
    newPart_ = false;
}

u32 SkinOverlay::SoftenPartner() const {
    const edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || session->SkinPicks().Empty())
        return wem::kInvalidNode;
    return edit::SoftenPartner(session->Document().models[session->ModelIndex()],
                               session->SkinPicks(), session->AllPoints(), session->PrimaryBone());
}

void SkinOverlay::SoftenJoint() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    last_ = [this] { SoftenJoint(); };
    const u32 partner = SoftenPartner();
    if (partner == wem::kInvalidNode) {
        Say(session->SkinPicks().Empty() ? "skin.refuse.selection" : "skin.refuse.nochange");
        return;
    }
    SettleEnvelopePreview();
    wem::Model& mdl = session->Document().models[session->ModelIndex()];
    edit::SkinRun run = edit::Soften(mdl, session->SkinPicks(), session->AllPoints(),
                                     session->PrimaryBone(), partner, session->SkinTools().amounts.soften);
    lastResult_ = run.result;
    lastOp_ = edit::SkinOp::Set;
    if (run.edit.empty()) {
        SayResult(false);
        return;
    }
    const std::vector<u32> meshes = MeshesOf(run.edit);
    session->Commit(std::move(run.edit));
    SendLiveSkin(meshes);
    SayResult(true);
}

// ---- Flex and the stress test (§11.3) ------------------------------------------

namespace {

/// The cycle Flex and each stress stage run over.
constexpr f32 kFlexSeconds = 2.0f;
constexpr f32 kStressSeconds = 1.0f;
/// How many moments of a stress stage are MEASURED. The picture is continuous;
/// the measurement is not, or a slow frame would change what the list says.
constexpr i32 kStressSamples = 16;
/// What counts as torn (§11.3), and how a row is ranked: how far past its own
/// threshold it went, so a stretch and a squash compare honestly.
constexpr f32 kStretchLimit = 0.5f;
constexpr f32 kSquashLimit = 0.4f;

f32 Severity(f32 stretch) {
    return stretch >= 0.0f ? stretch / kStretchLimit : -stretch / kSquashLimit;
}

f32 TriangleArea(const Vector3f& a, const Vector3f& b, const Vector3f& c) {
    return 0.5f * ::whiteout::cross(b - a, c - a).length();
}

} // namespace

Vector3f SkinOverlay::AcrossAxis(const wem::NodeTree& tree, u32 bone) const {
    const Vector3f segment = edit::BoneSegment(tree, bone);
    if (segment.length_squared() <= 1e-12f)
        return {0, 0, 0};
    // Perpendicular to the segment and to the line of sight, so a bend about it
    // is the one the user can actually see happen.
    const Vector3f eye = EyeInDocument();
    const Vector3f at = bone < tree.size() ? tree.nodes[bone].pivot : Vector3f{0, 0, 0};
    const Vector3f look = at - eye;
    const Vector3f across = ::whiteout::cross(segment, look);
    return across.length_squared() > 1e-12f ? across.normalized() : Vector3f{0, 0, 0};
}

void SkinOverlay::TickPoseMotion(edit::EditSession& session) {
    edit::PoseStripState& strip = session.PoseStrip();
    const wem::Model& mdl = session.Document().models[session.ModelIndex()];
    const wem::NodeTree& tree = mdl.nodes;
    const f32 dt = ImGui::GetIO().DeltaTime;

    if (strip.stress.running) {
        edit::StressState& stress = strip.stress;
        if (stress.at >= stress.bones.size()) {
            StopStress();
            return;
        }
        const u32 bone = stress.bones[stress.at];
        if (bone >= tree.size()) {
            ++stress.at;
            return;
        }
        const std::vector<edit::FlexState> stages =
            edit::StressStages(tree, bone, mdl.nodes.nodes[bone].skin);
        if (stages.empty() || stress.stage >= stages.size()) {
            // Nothing to move this bone through: on to the next.
            stress.stage = 0;
            stress.phase = 0.0f;
            stressSample_ = -1;
            strip.deltas.clear();
            ++stress.at;
            return;
        }
        edit::FlexState stage = stages[stress.stage];
        stage.phase = stress.phase;
        // One bone at a time, so the list names the bone that caused the tear.
        strip.deltas.clear();
        edit::SetDelta(strip.deltas,
                       edit::FlexDelta(tree, nodePose_, bone, stage, AcrossAxis(tree, bone)));
        strip.flex = stage;
        stress.phase += dt / kStressSeconds;
        if (stress.phase >= 1.0f) {
            stress.phase = 0.0f;
            stressSample_ = -1;
            if (static_cast<usize>(++stress.stage) >= stages.size()) {
                stress.stage = 0;
                ++stress.at;
            }
        }
        return;
    }

    if (!strip.flex.on)
        return;
    if (strip.flex.playing) {
        strip.flex.phase += dt / kFlexSeconds;
        strip.flex.phase -= std::floor(strip.flex.phase);
    }
    // The axis is mapped through the PARENT's posed frame, which is last
    // frame's here: a bone's own delta never moves its parent, so the only lag
    // is on a bone whose parent is flexing too, and that is one frame of a
    // direction.
    for (const u32 bone : edit::BonesOfSelection(mdl, session.SkinPicks())) {
        // What the bone carried before Flex wrote over it, for Flex off.
        edit::HoldForFlex(strip.flexHeld, strip.deltas, bone);
        edit::SetDelta(strip.deltas, edit::FlexDelta(tree, nodePose_, bone, strip.flex,
                                                     AcrossAxis(tree, bone)));
    }
}

void SkinOverlay::SampleStress(edit::EditSession& session) {
    edit::PoseStripState& strip = session.PoseStrip();
    edit::StressState& stress = strip.stress;
    if (!stress.running || stress.at >= stress.bones.size())
        return;
    const i32 sample = std::min(static_cast<i32>(stress.phase * kStressSamples), kStressSamples - 1);
    if (sample == stressSample_)
        return;
    stressSample_ = sample;

    const wem::Model& mdl = session.Document().models[session.ModelIndex()];
    const u32 bone = stress.bones[stress.at];
    f32 worst = 0.0f;
    std::vector<std::pair<u32, u32>> points;
    for (u32 m = 0; m < mdl.meshes.size() && m < cast_.MeshCount(); ++m) {
        if (!cast_.Ready(m))
            continue;
        const edit::SkinMeshCast& one = cast_.Of(m);
        const std::span<const Vector3f> rest =
            mdl.meshes[m].attributes.get<const Vector3f>(wem::geom::names::kPosition,
                                                         wem::geom::Domain::Vertex);
        const usize triangles = one.triangleVertex.size() / 3;
        for (usize t = 0; t < triangles; ++t) {
            const u32 a = one.triangleVertex[t * 3 + 0];
            const u32 b = one.triangleVertex[t * 3 + 1];
            const u32 c = one.triangleVertex[t * 3 + 2];
            if (a >= rest.size() || b >= rest.size() || c >= rest.size() ||
                a >= one.posed.size() || b >= one.posed.size() || c >= one.posed.size())
                continue;
            const f32 was = TriangleArea(rest[a], rest[b], rest[c]);
            if (was <= 1e-12f)
                continue;
            // The Stretch view's own measurement, so the list and the picture
            // cannot disagree (`mesh_overlay.slang`).
            const f32 now = TriangleArea(one.posed[a], one.posed[b], one.posed[c]);
            const f32 stretch = std::sqrt(now / was) - 1.0f;
            if (Severity(stretch) <= 1.0f)
                continue;
            if (Severity(stretch) > Severity(worst)) {
                worst = stretch;
                points.clear();
            }
            if (points.size() < 64 && std::abs(Severity(stretch) - Severity(worst)) < 1e-3f) {
                points.push_back({m, a});
                points.push_back({m, b});
                points.push_back({m, c});
            }
        }
    }
    if (Severity(worst) <= 1.0f)
        return;
    // Worst per bone: one row, replaced when this moment beats the last.
    const auto at = std::find_if(stress.rows.begin(), stress.rows.end(),
                                 [&](const edit::StressRow& row) { return row.bone == bone; });
    if (at != stress.rows.end() && Severity(at->stretch) >= Severity(worst))
        return;
    edit::StressRow row;
    row.bone = bone;
    row.stretch = worst;
    row.at = strip.flex;
    row.points = std::move(points);
    // And the classic column, while that file is shown: a dual-profile model is
    // stress-tested for both files in one run (§11.3, §12.6).
    if (frame_.Classic().classic)
        row.classic = edit::WorstClassicDisplacement(mdl, frame_.Classic(), pose_.skin);
    if (at != stress.rows.end())
        *at = std::move(row);
    else
        stress.rows.push_back(std::move(row));
    std::sort(stress.rows.begin(), stress.rows.end(),
              [](const edit::StressRow& a, const edit::StressRow& b) {
                  return Severity(a.stretch) > Severity(b.stretch);
              });
}

void SkinOverlay::StartStress() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    const wem::Model& mdl = session->Document().models[session->ModelIndex()];
    edit::PoseStripState& strip = session->PoseStrip();
    edit::SetTestPose(strip, true);
    strip.stress = {};
    strip.stress.bones = edit::BonesOfSelection(mdl, session->SkinPicks());
    if (strip.stress.bones.empty())
        return;
    // The Stretch view is up while it runs (§11.3), and the view the user had,
    // their Flex and their hand moves are put back when it ends -- saved
    // BEFORE the run turns Flex off and clears the moves.
    strip.stress.viewBefore = session->SkinView().view;
    strip.stress.flexBefore = strip.flex;
    edit::ReleaseFlex(strip.deltas, strip.flexHeld);
    strip.stress.deltasBefore = strip.deltas;
    strip.stress.restore = true;
    strip.stress.running = true;
    strip.flex.on = false;
    strip.deltas.clear();
    stressSample_ = -1;
    session->SkinView().view = static_cast<u32>(core::WeightViewMode::Stretch);
}

void SkinOverlay::StopStress() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    edit::PoseStripState& strip = session->PoseStrip();
    strip.stress.running = false;
    strip.deltas.clear();
    stressSample_ = -1;
    if (strip.stress.restore) {
        session->SkinView().view = strip.stress.viewBefore;
        strip.flex = strip.stress.flexBefore;
        strip.deltas = strip.stress.deltasBefore;
        strip.stress.deltasBefore.clear();
        strip.stress.restore = false;
    }
}

void SkinOverlay::RecallStressRow(usize row) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    edit::PoseStripState& strip = session->PoseStrip();
    if (strip.stress.running)
        StopStress();
    if (row >= strip.stress.rows.size())
        return;
    // The list stays in the panel with Test Pose off: a row is a pose to look at.
    edit::SetTestPose(strip, true);
    const edit::StressRow& found = strip.stress.rows[row];
    const wem::Model& mdl = session->Document().models[session->ModelIndex()];
    strip.flex = found.at;
    strip.flex.on = false;
    strip.deltas.clear();
    edit::SetDelta(strip.deltas, edit::FlexDelta(mdl.nodes, nodePose_, found.bone, found.at,
                                                 AcrossAxis(mdl.nodes, found.bone)));
    session->SetPrimaryBone(found.bone);
    // And the faces it found: the point of a row is to look at what tore.
    edit::SkinSelection& picks = session->SkinPicks();
    picks.Clear();
    const std::span<const skinning::PointTable> points = session->AllPoints();
    for (const std::pair<u32, u32>& one : found.points) {
        if (one.first >= points.size())
            continue;
        const u32 point = points[one.first].pointOfVertex(one.second);
        if (point == wem::kInvalidIndex)
            continue;
        for (const u32 member : points[one.first].membersOf(point))
            picks.Of(one.first).Add(member);
    }
    if (!found.points.empty()) {
        picks.primaryMesh = found.points.front().first;
        picks.primaryVertex = found.points.front().second;
    }
}

// ---- Joints (§9.3) and saved test poses (§11.5) --------------------------------

void SkinOverlay::SaveJoint() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    wem::Model& mdl = session->Document().models[session->ModelIndex()];
    const u32 bone = session->PrimaryBone();
    wem::Joint joint;
    if (bone >= mdl.nodes.size() || !edit::JointOfFlex(session->PoseStrip().flex, joint))
        return;
    edit::SkinSetupCapture capture;
    const std::vector<u32> nodes{bone};
    edit::CaptureSkinNodes(capture, mdl, nodes);
    mdl.nodes.nodes[bone].skin.joint = joint;
    session->Commit(edit::MakeSkinSetupEdit(mdl, std::move(capture)));
}

void SkinOverlay::ClearJoint() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    wem::Model& mdl = session->Document().models[session->ModelIndex()];
    const u32 bone = session->PrimaryBone();
    if (bone >= mdl.nodes.size() || !mdl.nodes.nodes[bone].skin.joint.has_value())
        return;
    edit::SkinSetupCapture capture;
    const std::vector<u32> nodes{bone};
    edit::CaptureSkinNodes(capture, mdl, nodes);
    mdl.nodes.nodes[bone].skin.joint.reset();
    session->Commit(edit::MakeSkinSetupEdit(mdl, std::move(capture)));
}

void SkinOverlay::RecallPose(u32 pose) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    const wem::Model& mdl = session->Document().models[session->ModelIndex()];
    if (pose >= mdl.testPoses.size())
        return;
    const wem::TestPose& saved = mdl.testPoses[pose];
    edit::PoseStripState& strip = session->PoseStrip();
    edit::SetTestPose(strip, true);
    // Recalling writes nothing: it is where the user is looking, not what the
    // model is (§11.1).
    const bool hasClip = edit::IsModelClip(session->Document(), session->ModelIndex(), saved.clip);
    strip.rest = !hasClip;
    strip.playing = false;
    strip.flex.on = false;
    if (hasClip) {
        strip.clip = saved.clip;
        strip.ms = static_cast<u32>(std::max(saved.timeMs, 0.0f));
    }
    strip.deltas = edit::TestPoseDeltas(mdl, pose);
}

void SkinOverlay::SavePose(const std::string& name) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    wem::Model& mdl = session->Document().models[session->ModelIndex()];
    const edit::PoseStripState& strip = session->PoseStrip();
    session->Commit(edit::SaveTestPose(mdl, name,
                                       strip.rest ? wem::kInvalidIndex : strip.clip,
                                       strip.rest ? 0.0f : static_cast<f32>(strip.ms),
                                       strip.deltas));
}

void SkinOverlay::RenamePose(u32 pose, const std::string& name) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    wem::Model& mdl = session->Document().models[session->ModelIndex()];
    session->Commit(edit::RenameTestPose(mdl, pose, name));
}

void SkinOverlay::DeletePose(u32 pose) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    wem::Model& mdl = session->Document().models[session->ModelIndex()];
    session->Commit(edit::DeleteTestPose(mdl, pose));
}

void SkinOverlay::ResetPose() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    session->PoseStrip().deltas.clear();
    // With what Flex held of them: turned on again, it starts from the reset.
    session->PoseStrip().flexHeld.clear();
    session->PoseStrip().flex.on = false;
    posing_ = false;
}

i32 SkinOverlay::RendererNodeOf(u32 node) const {
    const DocumentState& state = ctx_.app.Documents().ActiveState();
    const model::Actor* actor = ctx_.app.Playback().FocusActor();
    if (!actor)
        return -1;
    // The map is the last build's. An undone removal renumbers the document's
    // nodes without a rebuild, and a node crossed through the old map would
    // name another bone -- "no bone" until the rebuild is the truth.
    const edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || session->Numbering() != state.drawn->NodeNumbering())
        return -1;
    return state.drawn->RendererNode(*actor, node);
}

void SkinOverlay::RefreshForShot() {
    const DocumentState& state = ctx_.app.Documents().ActiveState();
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!InSkin(state) || !session)
        return;
    frame_.Refresh(*session, *state.drawn, mapRevision_,
                   ctx_.app.Edit().SkinAs(state), ClassicOffered());
}

edit::EditSession* SkinOverlay::SessionOf(u64 serial) const {
    if (serial == 0)
        return nullptr;
    const DocumentManager& documents = ctx_.app.Documents();
    for (i32 d = 0; d < documents.Count(); ++d) {
        const Document* document = documents.At(d);
        if (document && document->state.edit && document->state.edit->Serial() == serial)
            return document->state.edit.get();
    }
    return nullptr;
}

void SkinOverlay::SwitchSession(edit::EditSession* session) {
    // The old document's uncommitted state goes back into THAT document: the
    // preview's capture is its weights, and an open gesture its entry.
    if (envelopeTyping_)
        EndEnvelopeEdit();
    SettleEnvelopePreview();
    if (weightGesture_)
        EndWeightGesture();
    if (stroke_)
        CancelStroke();
    // And every cache starts over: each is keyed on a session's own counters,
    // which begin at zero in every session, so two documents of the same shape
    // would otherwise read each other's cast, frame and pose.
    cast_.Clear();
    frame_.Clear();
    pose_ = {};
    poseKey_ = ~0ull;
    writtenPoseKey_ = ~0ull;
    nodePose_ = {};
    ++mapRevision_;
    mapSize_ = ~usize{0};
    statesKey_ = ~0ull;
    stepSerial_ = session ? session->StepSerial() : 0;
    hoverMesh_ = hoverPoint_ = kNone;
    pressing_ = marquee_ = lasso_ = false;
    trail_.clear();
    posing_ = poseMoved_ = poseCancelled_ = false;
    aimPress_ = false;
    envelopeHandle_ = 0;
    newPart_ = false;
    stressSample_ = -1;
    brushNormalsMesh_ = kNone;
    lastResult_ = {};
    measuredKey_ = {};
    lastTool_ = session ? session->SkinTools().tool : edit::SkinTool::Select;
    resendAll_ = session != nullptr;
    sessionSerial_ = session ? session->Serial() : 0;
}

// ---- Asking before destroying (UX §9) ------------------------------------------

bool SkinOverlay::AskFirst(edit::SkinAskCommand command, const char* methodKey,
                           std::span<const u32> sources, std::function<void()> run) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    const usize which = static_cast<usize>(command);
    if (bypassAsk_ || !session || which >= askSilenced_.size() || askSilenced_[which])
        return false;
    // One question at a time: a second command asked for while one is up
    // waits behind it rather than replacing it.
    if (askRun_)
        return true;
    const wem::Document& document = session->Document();
    const edit::SkinAsk ask =
        edit::SkinAskOf(command, document.models[session->ModelIndex()], session->SkinPicks(),
                        session->AllPoints(), MirrorOf(session->SkinTools()), sources,
                        edit::CarriesWc3Hd(document));
    if (!ask.ask)
        return false;
    ask_ = ask;
    askCommand_ = command;
    askMethodKey_ = methodKey;
    askRun_ = std::move(run);
    askSerial_ = session->Serial();
    askRequested_ = true;
    askDontAgain_ = false;
    return true;
}

void SkinOverlay::BuildAsk() {
    if (askRequested_) {
        ImGui::OpenPopup("##skin.ask");
        askRequested_ = false;
    }
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal("##skin.ask", nullptr,
                                ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings))
        return;
    // The question is about one document: another tab, or none, and it goes.
    const edit::EditSession* session = ctx_.app.Edit().Session();
    const usize which = static_cast<usize>(askCommand_);
    if (!session || session->Serial() != askSerial_ || !askRun_ || which >= askSilenced_.size()) {
        askRun_ = {};
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }
    struct Words {
        const char* title;
        const char* body;
        const char* confirm;
    };
    static constexpr Words kWords[static_cast<usize>(edit::SkinAskCommand::Count)] = {
        {"skin.ask.auto.title", "skin.ask.auto.body", "skin.ask.replace"},
        {"skin.ask.mirror.title", "skin.ask.mirror.body", "skin.ask.mirror"},
        {"skin.ask.transfer.title", "skin.ask.transfer.body", "skin.ask.replace"},
        {"skin.ask.quantize.title", "skin.ask.quantize.body", "skin.ask.quantize"},
    };
    const Words& words = kWords[which];
    ImGui::TextUnformatted(i18n::tr(words.title));
    ImGui::Separator();
    // The scope in numbers: what the click will reach is the whole reason to
    // ask, and "the whole model" alone does not say how much that is.
    char body[512];
    if (askCommand_ == edit::SkinAskCommand::Auto)
        i18n::Format(body, sizeof(body), words.body, i18n::tr(askMethodKey_ ? askMethodKey_ : ""),
                     static_cast<unsigned>(ask_.points), static_cast<unsigned>(ask_.meshes));
    else
        i18n::Format(body, sizeof(body), words.body, static_cast<unsigned>(ask_.points),
                     static_cast<unsigned>(ask_.meshes));
    ui::WrappedText(hotkeys::Expand(body).c_str(), ImGui::GetFontSize() * 26.0f);
    ImGui::Spacing();
    ImGui::Checkbox(i18n::tr("skin.ask.dontask"), &askDontAgain_);
    ImGui::Separator();
    // Enter answers yes: the question was asked for, so the confirming key is
    // the obvious one. Esc answers no.
    bool confirm = ImGui::Button(i18n::tr(words.confirm), ImVec2(ui::kDialogButtonWidth, 0.0f));
    ImGui::SameLine();
    bool cancel = ImGui::Button(i18n::tr("app.cancel"), ImVec2(ui::kDialogCancelWidth, 0.0f));
    confirm = confirm || hotkeys::Pressed(hotkeys::Hotkey::Apply);
    cancel = cancel || hotkeys::Pressed(hotkeys::Hotkey::Cancel);
    if (!confirm && !cancel) {
        ImGui::EndPopup();
        return;
    }
    std::function<void()> run = std::move(askRun_);
    askRun_ = {};
    if (confirm && askDontAgain_)
        askSilenced_[which] = true;
    askDontAgain_ = false;
    ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
    if (confirm && run) {
        bypassAsk_ = true;
        run();
        bypassAsk_ = false;
    }
}

void SkinOverlay::GenerateEnvelopes() {
    if (AskFirst(edit::SkinAskCommand::Auto, "skin.generate.envelopes", {}, [this] { GenerateEnvelopes(); }))
        return;
    ApplyEnvelopeWeights();
}

void SkinOverlay::SettleEnvelopePreview() {
    if (envelopePreview_)
        CancelEnvelopePreview();
}

void SkinOverlay::SettleLive() {
    if (envelopeTyping_)
        EndEnvelopeEdit();
    SettleEnvelopePreview();
    if (weightGesture_)
        EndWeightGesture();
}

u32 SkinOverlay::WeightColourOf(u32 node) const {
    return core::WeightColour(RendererNodeOf(node));
}

void SkinOverlay::Build() {
    ViewerApp& app = ctx_.app;
    DocumentState& state = app.Documents().ActiveState();
    edit::EditSession* session = app.Edit().Session();
    model::Actor* actor = app.Playback().FocusActor();
    if ((session ? session->Serial() : 0) != sessionSerial_)
        SwitchSession(session);
    const bool wheelBlock = blockFrame_;
    blockFrame_ = false;
    // UX §9's question, drawn wherever it was asked from: a ribbon button, the
    // wheel, a key.
    BuildAsk();
    // A weight gesture ends when its slider does. The table keeps the dragged
    // bone's row alive, so this is the net under it: no slider active means
    // no drag, whatever the row did.
    if (weightGesture_ && !ImGui::IsAnyItemActive())
        EndWeightGesture();
    // The envelope preview is the Envelopes tool's: its Apply and its Cancel
    // are that tool's section, and another tool's first write would otherwise
    // be restored over by a cancel it never sees (§8.2).
    if (session) {
        // The Pose tool is Test Pose's: taking it up goes in, and out of Test
        // Pose -- by its switch, or an undo -- there is nothing for it to move.
        edit::PoseStripState& strip = session->PoseStrip();
        edit::SkinTool& held = session->SkinTools().tool;
        if (held == edit::SkinTool::Pose && !strip.testing) {
            if (lastTool_ != edit::SkinTool::Pose)
                edit::SetTestPose(strip, true);
            else
                held = edit::SkinTool::Select;
        }
        if (!strip.testing && strip.stress.running)
            StopStress();
        const edit::SkinTool tool = held;
        if (tool != lastTool_ && tool != edit::SkinTool::Envelopes)
            SettleEnvelopePreview();
        lastTool_ = tool;
    }
    // A field's gesture ends when its field does, as a weight's below.
    if (envelopeTyping_ && !ImGui::IsAnyItemActive())
        EndEnvelopeEdit();
    const bool shown = InSkin(state) && session && actor;
    if (!shown) {
        hoverMesh_ = hoverPoint_ = kNone;
        pressing_ = marquee_ = lasso_ = false;
        wantsMouse_ = false;
        pickable_.clear();
        trail_.clear();
        cast_.Clear();
        frame_.Clear();
        // A stroke and an envelope preview are in flight exactly as the hand
        // pose is: neither is in the journal, so leaving without putting them
        // back would leave a half-painted model no undo could reach (§7.2).
        if (session && stroke_)
            CancelStroke();
        if (session && envelopePreview_)
            CancelEnvelopePreview();
        if (session && radial_ != 0) {
            edit::BrushState& brush = session->SkinTools().brush;
            (radial_ == 1 ? brush.radiusPixels : brush.strength) = radialBefore_;
            radial_ = 0;
        }
        // The hand pose goes with the workspace: the pose feed shows it only
        // here (§11.2, WEM_ANIMATION_RUNTIME_DESIGN.md §7.2).
        posing_ = false;
        aimPress_ = false;
        poseKey_ = ~0ull;
        pose_ = {};
        Publish(false);
        return;
    }

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    camera_ = tools::MakeCameraProjection(app.Service().Scene().Camera(), vp->Pos, vp->Size);
    toRender_ = edit::DocumentToRender(actor->worldTransform, actor->worldScale,
                                       session->Document().space);
    Prepare(*session);

    ImGuiIO& io = ImGui::GetIO();
    // Alt+left falls through to the camera, which pans with it (§2.6), and
    // an open wheel keeps the frame (BlockForFrame).
    const bool blocked = io.WantCaptureMouse || io.KeyAlt || wheelBlock;
    // F's radial control owns the mouse while it is up, and the click that
    // sets it is not also a dab (UX §10).
    const bool radial = RunRadial(*session);
    if (radial) {
        wantsMouse_ = true;
        hoverMesh_ = hoverPoint_ = kNone;
    }
    switch (radial ? static_cast<edit::SkinTool>(0xFF) : session->SkinTools().tool) {
    case edit::SkinTool::Pose:
        // The Pose tool owns the left button: nothing it does selects, so the
        // marquee and the click pick never run under it (§2.6).
        wantsMouse_ = RunPoseTool(*session, blocked) || (!blocked && !io.WantCaptureMouse);
        hoverMesh_ = hoverPoint_ = kNone;
        break;
    case edit::SkinTool::Paint:
        // Paint owns it too. The hover dot goes: the ring under the pointer is
        // what says where the brush is, and a dab casts its own ray for the
        // point it walks out from.
        wantsMouse_ = RunPaintTool(*session, blocked) || (!blocked && !io.WantCaptureMouse);
        hoverMesh_ = hoverPoint_ = kNone;
        break;
    case edit::SkinTool::Envelopes:
        wantsMouse_ = RunEnvelopeTool(*session, blocked) || (!blocked && !io.WantCaptureMouse);
        hoverMesh_ = hoverPoint_ = kNone;
        break;
    case edit::SkinTool::Select:
        // The Brush shape is the brush ring painting the selection (UX §5.2) —
        // except while New Part waits for its hinge, which is a click Interact
        // takes whatever the shape.
        if (session->SkinTools().region == edit::SkinRegion::Brush && !newPart_) {
            wantsMouse_ = RunPaintTool(*session, blocked, /*selecting=*/true) ||
                          (!blocked && !io.WantCaptureMouse);
            hoverMesh_ = hoverPoint_ = kNone;
        } else {
            Interact(*session, blocked);
        }
        DrawSelectBadge(blocked);
        break;
    default:
        break;
    }
    RunBonePick(*session, io.WantCaptureMouse || wheelBlock);
    DrawToolHint(session->SkinTools().tool);
    DrawHover();
    Publish(true);
    if (frameWanted_) {
        frameWanted_ = false;
        FrameSelection();
    }
}

// ---- The mouse ----------------------------------------------------------------

void SkinOverlay::Interact(edit::EditSession& session, bool blocked) {
    ViewerApp& app = ctx_.app;
    const wem::Model& mdl = session.Document().models[session.ModelIndex()];
    const std::span<const skinning::PointTable> points = session.AllPoints();
    ImGuiIO& io = ImGui::GetIO();
    const ImVec2 mouse = io.MousePos;

    // The cast, again only when the pointer or the document moved.
    const auto lost = [&] {
        hoverMesh_ = hoverPoint_ = kNone;
        hover_ = {};
    };
    if (!blocked && ImGui::IsMousePosValid()) {
        if (mouse.x != castAt_.x || mouse.y != castAt_.y ||
            session.Generation() != castGeneration_ ||
            session.MeshNumbering() != castNumbering_) {
            Vector3f origin, direction;
            tools::ScreenToRay(camera_, mouse, &origin, &direction);
            const edit::SkinHit hit =
                edit::PickSkin(mdl, cast_, points, toRender_, origin, direction, pickable_);
            hoverMesh_ = hit.Hit() ? hit.mesh : kNone;
            hoverPoint_ = hit.Hit() ? hit.point : kNone;
            hover_ = hit;
            castAt_ = mouse;
            castGeneration_ = session.Generation();
            castNumbering_ = session.MeshNumbering();
        }
    } else if (!pressing_) {
        lost();
        castAt_ = ImVec2(-1.0f, -1.0f);
    }
    wantsMouse_ = !blocked || pressing_;

    edit::SkinSelection& picks = session.SkinPicks();
    // New Part takes the next click and nothing else does: it is the hinge, and
    // a click that also moved the selection would leave the bone somewhere the
    // user was not looking (§9.2).
    if (newPart_ && !blocked && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        Vector3f origin, direction;
        tools::ScreenToRay(camera_, mouse, &origin, &direction);
        const edit::SkinHit hit =
            edit::PickSkin(mdl, cast_, points, toRender_, origin, direction, pickable_);
        newPart_ = false;
        if (!hit.Hit())
            return;
        SettleEnvelopePreview();
        wem::Model& mutableModel = session.Document().models[session.ModelIndex()];
        edit::NewPartEdit made = edit::NewPart(mutableModel, picks, points,
                                               session.PrimaryBone(), hit.position);
        if (made.empty())
            return;
        const std::vector<u32> meshes = MeshesOf(made.skin);
        const u32 bone = made.node.node;
        session.Commit(std::move(made));
        // The new bone becomes the primary: it is what the user just made, and
        // every command in the group is about to be asked of it.
        session.SetPrimaryBone(bone);
        SendLiveSkin(meshes);
        return;
    }
    if (!pressing_ && !blocked && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        pressing_ = true;
        marquee_ = false;
        // The drag shape the ribbon chose, or L held at the press, which makes
        // this one drag a lasso whatever the key does after (§3.3, UX §5.2).
        lasso_ = hotkeys::Down(hotkeys::Hotkey::SkinLasso) || session.SkinTools().region == edit::SkinRegion::Lasso;
        // The second press of a double-click picks the island under it (UX
        // §5.1): decided at the press, which is where ImGui counts clicks.
        pressDouble_ = ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
        pressAt_ = mouse;
        trail_.clear();
        trail_.push_back(mouse);
    }
    if (!pressing_)
        return;

    // A press that moves is a region pick, from anywhere: nothing here moves,
    // so a drag that starts on a point has nothing else to mean.
    const f32 dx = mouse.x - pressAt_.x;
    const f32 dy = mouse.y - pressAt_.y;
    if (!marquee_ && std::sqrt(dx * dx + dy * dy) > ui::kMarqueeThreshold)
        marquee_ = true;
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    if (marquee_ && lasso_) {
        // One point per few pixels: a free polygon, not every sample.
        const ImVec2 last = trail_.back();
        if (std::abs(mouse.x - last.x) + std::abs(mouse.y - last.y) > 3.0f)
            trail_.push_back(mouse);
        if (trail_.size() > 1)
            dl->AddPolyline(trail_.data(), static_cast<i32>(trail_.size()), ui::MarqueeLine(),
                            ImDrawFlags_None, 1.4f);
    } else if (marquee_) {
        const ImVec2 lo(std::min(pressAt_.x, mouse.x), std::min(pressAt_.y, mouse.y));
        const ImVec2 hi(std::max(pressAt_.x, mouse.x), std::max(pressAt_.y, mouse.y));
        dl->AddRectFilled(lo, hi, ui::MarqueeFill());
        dl->AddRect(lo, hi, ui::MarqueeLine(), 0.0f, 0, 1.4f);
    }
    if (ImGui::IsMouseDown(ImGuiMouseButton_Left))
        return;

    pressing_ = false;
    const edit::SkinPickMode mode = static_cast<edit::SkinPickMode>(session.SkinView().mode);
    if (marquee_) {
        marquee_ = false;
        // Pixels to NDC, y up.
        const auto ndc = [&](ImVec2 p) {
            return Vector2f{((p.x - camera_.origin.x) / camera_.size.x) * 2.0f - 1.0f,
                            1.0f - ((p.y - camera_.origin.y) / camera_.size.y) * 2.0f};
        };
        std::vector<Vector2f> polygon;
        if (lasso_) {
            polygon.reserve(trail_.size());
            for (const ImVec2& p : trail_)
                polygon.push_back(ndc(p));
        } else {
            const ImVec2 lo(std::min(pressAt_.x, mouse.x), std::min(pressAt_.y, mouse.y));
            const ImVec2 hi(std::max(pressAt_.x, mouse.x), std::max(pressAt_.y, mouse.y));
            polygon = {ndc(lo), ndc(ImVec2(hi.x, lo.y)), ndc(hi), ndc(ImVec2(lo.x, hi.y))};
        }
        lasso_ = false;
        trail_.clear();
        const std::vector<edit::SkinRegionPick> caught = edit::PickSkinInPolygon(
            mdl, cast_, points, toRender_, camera_.viewProj, polygon, pickable_, mode,
            session.SkinView().visibleOnly, EyeInDocument(), SightInDocument());
        // One rule for every workspace (UX §5.1): Shift or Ctrl adds, both
        // take away.
        const edit::SelectCombine combine =
            edit::CombineOf(io.KeyCtrl, io.KeyShift, edit::SelectGesture::Drag);
        edit::BeginCombine(picks, combine);
        for (const edit::SkinRegionPick& mesh : caught)
            edit::CombineInto(picks.Of(mesh.mesh), edit::PerMeshCombine(combine),
                              edit::VerticesOfPoints(points[mesh.mesh], mesh.points));
        if (!caught.empty() && combine != edit::SelectCombine::Remove) {
            picks.primaryMesh = caught.front().mesh;
            const std::span<const u32> members =
                points[caught.front().mesh].membersOf(caught.front().points.front());
            picks.primaryVertex = members.empty() ? wem::kInvalidIndex : members.front();
        }
        return;
    }
    lasso_ = false;
    trail_.clear();
    const bool twice = pressDouble_;
    pressDouble_ = false;
    const edit::SelectCombine combine = edit::CombineOf(
        io.KeyCtrl, io.KeyShift, twice ? edit::SelectGesture::DoubleClick : edit::SelectGesture::Click);
    // A double-click's first click was a click: the way that one took goes back.
    if (twice && io.KeyShift && shiftPath_.Current(static_cast<u32>(picks.VertexCount())))
        picks.Of(shiftPath_.mesh) = std::move(shiftPath_.before);
    shiftPath_ = {};
    if (hoverMesh_ == kNone || hoverPoint_ == kNone) {
        // Empty space: Replace clears, and every modifier leaves it be.
        if (combine == edit::SelectCombine::Replace)
            picks.Clear();
        return;
    }
    // A click at the mode's granularity (§3.3), and a double-click at the
    // island's whatever the mode (UX §5.1). The cast is repeated rather than
    // remembered: Face and Island need the FACE, which the hover keeps only
    // the point of, and a click happens once.
    Vector3f origin, direction;
    tools::ScreenToRay(camera_, mouse, &origin, &direction);
    const edit::SkinHit hit =
        edit::PickSkin(mdl, cast_, points, toRender_, origin, direction, pickable_);
    if (!hit.Hit())
        return;
    const std::vector<u32> selected =
        edit::PointsOfHit(mdl, points[hit.mesh], hit, twice ? edit::SkinPickMode::Island : mode);
    const std::vector<u32> vertices = edit::VerticesOfPoints(points[hit.mesh], selected);
    // With Shift, what lies on the way to the point as well (select_combine.h).
    std::vector<u32> way = twice ? std::vector<u32>{} : WayTo(session, hit);
    edit::IndexSelection before = picks.Of(hit.mesh);
    edit::BeginCombine(picks, combine);
    if (!way.empty()) {
        std::sort(way.begin(), way.end());
        edit::CombineInto(picks.Of(hit.mesh), edit::SelectCombine::Add, edit::VerticesOfPoints(points[hit.mesh], way));
    }
    if (edit::CombineInto(picks.Of(hit.mesh), edit::PerMeshCombine(combine), vertices)) {
        picks.primaryMesh = hit.mesh;
        picks.primaryVertex = hit.vertex;
    }
    // This selection moves no serial: how much it holds stands for one, and
    // nothing comes between a double-click's two clicks.
    if (!way.empty())
        shiftPath_ = {hit.mesh, static_cast<u32>(picks.VertexCount()), std::move(before)};
}

std::vector<u32> SkinOverlay::WayTo(const edit::EditSession& session, const edit::SkinHit& hit) const {
    const ImGuiIO& io = ImGui::GetIO();
    const edit::SkinSelection& picks = session.SkinPicks();
    if (!io.KeyShift || io.KeyCtrl || !hit.Hit() ||
        static_cast<edit::SkinPickMode>(session.SkinView().mode) != edit::SkinPickMode::Point ||
        picks.Of(hit.mesh).Empty())
        return {};
    const wem::Mesh& mesh = session.Document().models[session.ModelIndex()].meshes[hit.mesh];
    const skinning::PointTable& points = session.AllPoints()[hit.mesh];
    return edit::PointPath(
        points, mesh.attributes.get<const Vector3f>(wem::geom::names::kPosition, wem::geom::Domain::Vertex),
        edit::PointsOfVertices(points, picks.Of(hit.mesh).Items()), hit.point);
}

namespace {
/// How many pixels from the radial control's centre a strength of 1 is.
constexpr f32 kRadialStrengthSpan = 200.0f;
/// The frame the radial control began on: the F that began it must not also
/// set it.
i32 s_radialFrame = -1;
} // namespace

void SkinOverlay::BeginRadial(bool strength) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || stroke_ || radial_ != 0 || !ImGui::IsMousePosValid())
        return;
    const edit::SkinToolState& tools = session->SkinTools();
    const bool brush = tools.tool == edit::SkinTool::Paint ||
                       (tools.tool == edit::SkinTool::Select && tools.region == edit::SkinRegion::Brush);
    if (!brush)
        return;
    radial_ = strength ? 2 : 1;
    radialBefore_ = strength ? tools.brush.strength : tools.brush.radiusPixels;
    // The centre sits left of the pointer by the present value, so the ring
    // appears at the size it already is and the pointer is on its edge.
    const f32 reach = strength ? tools.brush.strength * kRadialStrengthSpan : tools.brush.radiusPixels;
    radialAt_ = ImVec2(ImGui::GetIO().MousePos.x - reach, ImGui::GetIO().MousePos.y);
    s_radialFrame = ImGui::GetFrameCount();
}

bool SkinOverlay::RunRadial(edit::EditSession& session) {
    if (radial_ == 0)
        return false;
    edit::BrushState& brush = session.SkinTools().brush;
    const ImGuiIO& io = ImGui::GetIO();
    const f32 dx = io.MousePos.x - radialAt_.x;
    const f32 dy = io.MousePos.y - radialAt_.y;
    const f32 reach = std::sqrt(dx * dx + dy * dy);
    const bool strength = radial_ == 2;
    if (strength)
        brush.strength = std::clamp(reach / kRadialStrengthSpan, 0.0f, 1.0f);
    else
        brush.radiusPixels = std::clamp(reach, 2.0f, 400.0f);

    ImDrawList* dl = ImGui::GetForegroundDrawList();
    if (strength) {
        dl->AddCircle(radialAt_, kRadialStrengthSpan, kBrushRing, 48, 1.0f);
        dl->AddCircleFilled(radialAt_, brush.strength * kRadialStrengthSpan, kBrushCore, 48);
    } else {
        dl->AddCircleFilled(radialAt_, brush.radiusPixels, kBrushCore, 48);
        dl->AddCircle(radialAt_, brush.radiusPixels, kBrushRing, 48, 1.6f);
    }
    char label[128];
    std::snprintf(label, sizeof(label), i18n::tr(strength ? "skin.radial.strength" : "skin.radial.radius"),
                  static_cast<double>(strength ? brush.strength : brush.radiusPixels));
    std::snprintf(label, sizeof(label), "%s", hotkeys::Expand(label).c_str());
    // A shadow under it: the label sits over the model, which is as often
    // light as dark.
    const ImVec2 at(io.MousePos.x + 16.0f, io.MousePos.y + 16.0f);
    dl->AddText(ImVec2(at.x + 1.0f, at.y + 1.0f), IM_COL32(0, 0, 0, 200), label);
    dl->AddText(at, IM_COL32(255, 255, 255, 230), label);

    const bool began = ImGui::GetFrameCount() == s_radialFrame;
    if (hotkeys::Pressed(hotkeys::Hotkey::Cancel) || ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
        (strength ? brush.strength : brush.radiusPixels) = radialBefore_;
        radial_ = 0;
    } else if (!began && (ImGui::IsMouseClicked(ImGuiMouseButton_Left) || hotkeys::Pressed(hotkeys::Hotkey::SkinRadius) ||
                          hotkeys::Pressed(hotkeys::Hotkey::SkinStrength))) {
        radial_ = 0;
    }
    return true;
}

u64 SkinOverlay::NoticeKey() const {
    const edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return 0;
    const edit::SkinSelection& picks = session->SkinPicks();
    u64 key = session->Serial();
    for (const u64 part : {static_cast<u64>(session->Generation()), static_cast<u64>(picks.VertexCount()),
                           static_cast<u64>(picks.primaryVertex), static_cast<u64>(session->PrimaryBone()),
                           static_cast<u64>(session->SkinTools().tool)})
        key = key * 1099511628211ull + part;
    return key;
}

void SkinOverlay::Say(const char* key) {
    notice_ = key ? i18n::tr(key) : "";
    noticeKey_ = NoticeKey();
}

void SkinOverlay::SayResult(bool wrote) {
    const edit::EditSession* session = ctx_.app.Edit().Session();
    if (wrote) {
        notice_.clear();
        // Some of it was left out: how much, and for what.
        if (lastResult_.locked != 0 || lastResult_.refused != 0)
            notice_ = i18n::Formatted("skin.status", lastResult_.changed, lastResult_.locked, lastResult_.refused);
        noticeKey_ = NoticeKey();
        return;
    }
    Say(edit::SkinRefusalKey(session && session->SkinPicks().Empty() ? edit::SkinRefusal::NoSelection
                             : lastResult_.locked != 0               ? edit::SkinRefusal::AllLocked
                                                                     : edit::SkinRefusal::NoChange));
}

void SkinOverlay::DrawToolHint(edit::SkinTool tool) {
    // What the mouse does with this tool, in the view's bottom-left corner
    // (UX §10): how Blender's status bar teaches its modifiers, and the answer
    // to "how do I add to the selection" before anyone has to ask it.
    const char* key = "skin.hint.select";
    switch (tool) {
    case edit::SkinTool::Paint:
        key = "skin.hint.paint";
        break;
    case edit::SkinTool::Envelopes:
        key = "skin.hint.envelopes";
        break;
    case edit::SkinTool::Pose:
        key = "skin.hint.pose";
        break;
    case edit::SkinTool::Select:
        if (const edit::EditSession* session = ctx_.app.Edit().Session();
            session && static_cast<edit::SkinPickMode>(session->SkinView().mode) == edit::SkinPickMode::Point)
            key = "skin.hint.select.point";
        break;
    }
    const ui::Rect view = ui::ViewportRectAboveTray(ctx_.app);
    const std::string hint = hotkeys::Expand(i18n::tr(key));
    const char* text = hint.c_str();
    const f32 pad = ImGui::GetStyle().FramePadding.x;
    const ImVec2 at(view.min.x + pad * 2.0f, view.max.y - ImGui::GetTextLineHeight() - pad * 1.5f);
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const ImVec2 size = ImGui::CalcTextSize(text);
    // A shade under the words, so they read over a bright model as well.
    dl->AddRectFilled(ImVec2(at.x - pad, at.y - pad * 0.5f), ImVec2(at.x + size.x + pad, at.y + size.y + pad * 0.5f),
                      ui::kPointerPlate, pad);
    dl->AddText(at, ui::WellInkQuiet(), text);
    if (!notice_.empty() && noticeKey_ != NoticeKey())
        notice_.clear();
    if (notice_.empty())
        return;
    // Why the last command wrote nothing, over the hint.
    const ImVec2 said = ImGui::CalcTextSize(notice_.c_str());
    const ImVec2 top(at.x, at.y - said.y - pad * 1.5f);
    dl->AddRectFilled(ImVec2(top.x - pad, top.y - pad * 0.5f),
                      ImVec2(top.x + said.x + pad, top.y + said.y + pad * 0.5f), ui::kPointerPlate, pad);
    dl->AddText(top, ui::kWarnAmber, notice_.c_str());
}

void SkinOverlay::DrawSelectBadge(bool blocked) const {
    // Beside the pointer, what the held modifiers will do to the selection
    // (UX §5.1): a plus to add, a minus to take away, nothing to replace.
    // Drawn, not typed: no glyph outside the catalogs reaches the font atlas.
    const ImGuiIO& io = ImGui::GetIO();
    if (blocked || !ImGui::IsMousePosValid() || (!io.KeyCtrl && !io.KeyShift))
        return;
    const edit::SelectCombine combine = edit::CombineOf(io.KeyCtrl, io.KeyShift, edit::SelectGesture::Drag);
    const f32 size = ImGui::GetFontSize() * 0.36f;
    const ImVec2 at(io.MousePos.x + size * 3.2f, io.MousePos.y + size * 3.2f);
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    dl->AddCircleFilled(at, size * 1.35f, IM_COL32(20, 22, 26, 210), 16);
    dl->AddLine(ImVec2(at.x - size, at.y), ImVec2(at.x + size, at.y), ui::MarqueeLine(), 2.0f);
    if (combine != edit::SelectCombine::Remove)
        dl->AddLine(ImVec2(at.x, at.y - size), ImVec2(at.x, at.y + size), ui::MarqueeLine(), 2.0f);
}

void SkinOverlay::RefreshHover(const edit::EditSession& session) {
    const ImGuiIO& io = ImGui::GetIO();
    const edit::SkinPickMode mode = static_cast<edit::SkinPickMode>(session.SkinView().mode);
    const edit::SkinSelection& picks = session.SkinPicks();
    u64 key = 0x9E3779B97F4A7C15ull;
    const auto mix = [&key](u64 value) { key = (key ^ value) * 0x100000001B3ull; };
    mix(hover_.mesh);
    mix(mode == edit::SkinPickMode::Point ? hover_.point : hover_.face);
    mix(static_cast<u64>(mode) | (io.KeyShift ? 8u : 0u) | (io.KeyCtrl ? 16u : 0u));
    mix((static_cast<u64>(castGeneration_) << 32) | castNumbering_);
    mix((static_cast<u64>(picks.primaryVertex) << 32) | picks.VertexCount());
    if (key != hoverKey_) {
        hoverKey_ = key;
        outlineKey_ = 0;
        hoverWay_ = WayTo(session, hover_);
        hoverShape_ = hover_.Hit() ? edit::ShapeOfHit(cast_, session.AllPoints()[hover_.mesh], hover_, mode)
                                   : edit::SkinShape{};
    }
    if (hoverShape_.Empty()) {
        hoverOutline_.clear();
        return;
    }
    // Where the surface turns away is the view's and the pose's to say.
    const Vector3f eye = EyeInDocument();
    const Vector3f along = SightInDocument();
    u64 seen = key;
    for (const f32 each : {eye.x, eye.y, eye.z, along.x, along.y, along.z})
        seen = (seen ^ std::bit_cast<u32>(each)) * 0x100000001B3ull;
    seen = (seen ^ pose_.key) * 0x100000001B3ull | 1u;
    if (seen == outlineKey_)
        return;
    outlineKey_ = seen;
    hoverOutline_ = edit::SeenOutline(hoverShape_, cast_, hover_.mesh, eye, along);
}

void SkinOverlay::DrawHover() {
    const u32 mesh = shotMesh_ != kNone ? shotMesh_ : hoverMesh_;
    const u32 point = shotMesh_ != kNone ? shotPoint_ : hoverPoint_;
    if (mesh == kNone || point == kNone || !cast_.Ready(mesh))
        return;
    const edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    const std::span<const skinning::PointTable> points = session->AllPoints();
    if (mesh >= points.size())
        return;
    // The host draws the hover rather than the element states: a flag change
    // repacks the geoset's whole buffer, and the pointer moves every frame
    // (§4.3, §4.5).
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const auto screenOf = [&](const Vector3f& at, ImVec2& out) {
        return tools::WorldToScreen(camera_, ::whiteout::transform_point(at, toRender_), &out);
    };
    if (shotMesh_ == kNone && !marquee_)
        RefreshHover(*session);
    // A face, an island or a mesh: its outline, since all of it is taken.
    if (shotMesh_ == kNone && !hoverShape_.Empty()) {
        for (const auto& [from, to] : hoverOutline_) {
            ImVec2 a, b;
            if (screenOf(from, a) && screenOf(to, b))
                dl->AddLine(a, b, kHoverRing, 2.0f);
        }
        return;
    }
    const std::vector<Vector3f>& posed = cast_.Of(mesh).posed;
    const auto pointAt = [&](u32 p, ImVec2& out) {
        const std::span<const u32> members = points[mesh].membersOf(p);
        return !members.empty() && members.front() < posed.size() && screenOf(posed[members.front()], out);
    };
    // With Shift, the way a click would take there.
    if (shotMesh_ == kNone)
        for (usize i = 1; i < hoverWay_.size(); ++i) {
            ImVec2 a, b;
            if (!pointAt(hoverWay_[i - 1], a) || !pointAt(hoverWay_[i], b))
                continue;
            dl->AddLine(a, b, kHoverRing, 2.0f);
            if (i + 1 < hoverWay_.size())
                dl->AddCircleFilled(b, 3.0f, kHoverRing);
        }
    ImVec2 screen;
    if (!pointAt(point, screen))
        return;
    dl->AddCircle(screen, kHoverRadius, kHoverRing, 0, 1.6f);
    dl->AddCircleFilled(screen, 2.2f, kHoverDot);
}

// ---- What the renderer is told -------------------------------------------------

void SkinOverlay::Publish(bool shown) {
    ViewerApp& app = ctx_.app;
    renderer::RenderService& service = app.Service();
    model::Actor* actor = app.Playback().FocusActor();
    const u32 handle = actor ? actor->handle : 0;
    constexpr u8 kMask = core::kMeshElementSelected | core::kMeshElementLocked |
                         core::kMeshElementFlagged;
    // States set on another actor — the tab before, or the actor before a
    // rebuild that has not been freed — come off it first.
    if (markedActor_ != 0 && (markedActor_ != handle || !shown)) {
        service.ClearMeshElementFlags(markedActor_, kMask);
        service.SetWeightView(markedActor_, core::WeightView{});
        markedActor_ = 0;
        statesKey_ = ~0ull;
    }
    if (!shown || !actor)
        return;

    const edit::EditSession* session = app.Edit().Session();
    const wem::Model& mdl = session->Document().models[session->ModelIndex()];
    const edit::SkinSelection& picks = session->SkinPicks();

    // What the states are FOR: the selection, the problems, and the actor they
    // would be written to. A flag change repacks the geoset's whole buffer —
    // about 2 MB for an HD footman — so they are rewritten when one of those
    // moves rather than once a frame (§4.5).
    u64 key = static_cast<u64>(handle) * 0x9E3779B97F4A7C15ull;
    const auto mix = [&](u64 value) { key = (key ^ value) * 0x100000001B3ull; };
    mix(picks.VertexCount());
    mix(picks.MeshCount());
    for (u32 m = 0; m < picks.meshes.size(); ++m) {
        const std::vector<u32>& items = picks.Of(m).Items();
        if (items.empty())
            continue;
        // The ends and the count pin a sorted set well enough to notice a
        // click; a full hash of a 60,000-vertex selection every frame would
        // cost more than the repack it is avoiding.
        mix((static_cast<u64>(m) << 32) | items.size());
        mix((static_cast<u64>(items.front()) << 32) | items.back());
    }
    mix(frame_.problems.flaggedVertices);
    mix(frame_.elements.meshes.size());
    // And the locks: SK2 makes them writable, so a Lock has to repack for the
    // same reason a selection does (§4.3, §6.2). The layer's bytes are the
    // cheapest honest key -- a count would miss a lock moved from one point to
    // another in the same gesture.
    for (const wem::Mesh& mesh : mdl.meshes) {
        const std::span<const u8> locks =
            mesh.attributes.get<u8>(wem::geom::names::kSkinLocked, wem::geom::Domain::Vertex);
        u64 locked = locks.size();
        for (u32 v = 0; v < locks.size(); ++v) {
            if (locks[v] != 0)
                locked = (locked ^ (v + 1)) * 0x100000001B3ull;
        }
        mix(locked);
    }
    if (key == statesKey_) {
        markedActor_ = handle;
        return PublishView(*session, handle);
    }

    // Every geoset the selection or a problem touches is rewritten, and every
    // other one cleared, so a deselect is not left on screen.
    service.ClearMeshElementFlags(handle, kMask);
    // A geoset the loader has not uploaded yet refuses the write. The key is
    // kept only once every write has landed, so the frames before the upload
    // are retried rather than remembered as done.
    bool landed = true;
    for (u32 m = 0; m < mdl.meshes.size(); ++m) {
        const std::vector<u32>& selected = picks.Of(m).Items();
        if (!selected.empty()) {
            for (const edit::GeosetElements& g : edit::ElementsOf(frame_.elements, m, selected))
                landed &= service.SetMeshElementFlags(handle, g.geoset,
                                                      core::MeshElementKind::Vertex, g.elements,
                                                      core::kMeshElementSelected,
                                                      core::kMeshElementSelected);
        }
        const std::vector<u32> flagged = frame_.problems.VerticesOf(m, 0xFFu);
        if (!flagged.empty()) {
            for (const edit::GeosetElements& g : edit::ElementsOf(frame_.elements, m, flagged))
                landed &= service.SetMeshElementFlags(handle, g.geoset,
                                                      core::MeshElementKind::Vertex, g.elements,
                                                      core::kMeshElementFlagged,
                                                      core::kMeshElementFlagged);
        }
        // A locked point is drawn dimmed, and a stroke passes over it (§4.3,
        // §6.2): the only way a lock is visible before a command refuses.
        const std::span<const u8> locks = mdl.meshes[m].attributes.get<u8>(
            wem::geom::names::kSkinLocked, wem::geom::Domain::Vertex);
        std::vector<u32> locked;
        for (u32 v = 0; v < locks.size(); ++v) {
            if (locks[v] != 0)
                locked.push_back(v);
        }
        if (!locked.empty()) {
            for (const edit::GeosetElements& g : edit::ElementsOf(frame_.elements, m, locked))
                landed &= service.SetMeshElementFlags(handle, g.geoset,
                                                      core::MeshElementKind::Vertex, g.elements,
                                                      core::kMeshElementLocked,
                                                      core::kMeshElementLocked);
        }
    }
    statesKey_ = landed ? key : ~0ull;

    markedActor_ = handle;
    PublishView(*session, handle);
}

void SkinOverlay::PublishView(const edit::EditSession& session, u32 handle) {
    // The weight picture is a per-draw constant and a 256-entry table, not a
    // vertex buffer, so it costs nothing to re-state every frame (§4.1).
    core::WeightView view;
    view.mode = static_cast<core::WeightViewMode>(session.SkinView().view);
    // A bone row the pointer rests on previews that bone's heat (UX §6.2):
    // the constant is re-stated every frame anyway, so the preview costs
    // nothing and writes nothing.
    view.node = RendererNodeOf(previewBone_ != wem::kInvalidNode ? previewBone_ : session.PrimaryBone());
    previewBone_ = wem::kInvalidNode;
    view.opacity = session.SkinView().opacity;
    view.contours = session.SkinView().contours;
    view.limit = static_cast<u8>(wem::Profile(session.DrawnProfile()).maxBoneInfluences);
    view.points = ctx_.app.OverlaysShown() ? static_cast<core::WeightPoints>(session.SkinView().points)
                                           : core::WeightPoints::None;
    ctx_.app.Service().SetWeightView(handle, view);
}

// ---- The Selection group -------------------------------------------------------

void SkinOverlay::SelectVertices(u32 mesh, const std::vector<u32>& vertices) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    edit::SkinSelection& picks = session->SkinPicks();
    picks.Of(mesh).SetAll(vertices);
    picks.primaryMesh = vertices.empty() ? wem::kInvalidIndex : mesh;
    picks.primaryVertex = vertices.empty() ? wem::kInvalidIndex : vertices.front();
}

void SkinOverlay::SelectAll() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    const wem::Model& mdl = session->Document().models[session->ModelIndex()];
    edit::SkinSelection& picks = session->SkinPicks();
    picks.Clear();
    for (u32 m = 0; m < mdl.meshes.size(); ++m) {
        if (m >= pickable_.size() || pickable_[m] == 0)
            continue;
        const u32 count = static_cast<u32>(
            mdl.meshes[m]
                .attributes.get<const Vector3f>(wem::geom::names::kPosition, wem::geom::Domain::Vertex)
                .size());
        std::vector<u32> all(count);
        for (u32 v = 0; v < count; ++v)
            all[v] = v;
        picks.Of(m).SetAll(all);
        if (picks.primaryMesh == wem::kInvalidIndex && count != 0) {
            picks.primaryMesh = m;
            picks.primaryVertex = 0;
        }
    }
}

void SkinOverlay::SelectNone() {
    if (edit::EditSession* session = ctx_.app.Edit().Session())
        session->SkinPicks().Clear();
}

void SkinOverlay::SelectInvert() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    const wem::Model& mdl = session->Document().models[session->ModelIndex()];
    edit::SkinSelection& picks = session->SkinPicks();
    for (u32 m = 0; m < mdl.meshes.size(); ++m) {
        if (m >= pickable_.size() || pickable_[m] == 0) {
            picks.Of(m).Clear();
            continue;
        }
        const u32 count = static_cast<u32>(
            mdl.meshes[m]
                .attributes.get<const Vector3f>(wem::geom::names::kPosition, wem::geom::Domain::Vertex)
                .size());
        picks.Of(m).Invert(count);
    }
    picks.primaryMesh = wem::kInvalidIndex;
    picks.primaryVertex = wem::kInvalidIndex;
}

namespace {

/// Grow or Shrink, through the welded ring (§3.3). Shrink drops every point
/// with a neighbour that is out, which is Grow's complement on the inverse.
void RingStep(const skinning::PointTable& table, std::vector<u32>& points, bool grow) {
    if (grow) {
        points = skinning::GrowPoints(table, points, 1);
        return;
    }
    std::vector<u8> in(table.pointCount, 0);
    for (const u32 p : points)
        if (p < in.size())
            in[p] = 1;
    std::vector<u32> kept;
    for (const u32 p : points) {
        bool edge = false;
        for (const u32 neighbour : table.ringOf(p))
            edge = edge || neighbour >= in.size() || in[neighbour] == 0;
        if (!edge)
            kept.push_back(p);
    }
    points = std::move(kept);
}

} // namespace

void SkinOverlay::GrowToIslands() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    const std::span<const skinning::PointTable> tables = session->AllPoints();
    edit::SkinSelection& picks = session->SkinPicks();
    for (u32 m = 0; m < picks.meshes.size() && m < tables.size(); ++m) {
        if (picks.Of(m).Empty())
            continue;
        const std::vector<u32> points = edit::PointsOfVertices(tables[m], picks.Of(m).Items());
        picks.Of(m).SetAll(edit::VerticesOfPoints(tables[m], edit::IslandsOfPoints(tables[m], points)));
    }
}

void SkinOverlay::Grow() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    const std::span<const skinning::PointTable> tables = session->AllPoints();
    edit::SkinSelection& picks = session->SkinPicks();
    for (u32 m = 0; m < picks.meshes.size() && m < tables.size(); ++m) {
        if (picks.Of(m).Empty())
            continue;
        std::vector<u32> points = edit::PointsOfVertices(tables[m], picks.Of(m).Items());
        RingStep(tables[m], points, true);
        picks.Of(m).SetAll(edit::VerticesOfPoints(tables[m], points));
    }
}

void SkinOverlay::SelectLoops(bool ring) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    const wem::Model& model = session->Document().models[session->ModelIndex()];
    const std::span<const skinning::PointTable> tables = session->AllPoints();
    edit::SkinSelection& picks = session->SkinPicks();
    bool walked = false;
    for (u32 m = 0; m < picks.meshes.size() && m < tables.size(); ++m) {
        if (picks.Of(m).Empty())
            continue;
        const std::vector<u32> points = edit::PointsOfVertices(tables[m], picks.Of(m).Items());
        const std::vector<u32> found = edit::PointLoops(model.meshes[m], tables[m], points, ring);
        if (found.empty())
            continue;
        walked = true;
        edit::CombineInto(picks.Of(m), edit::SelectCombine::Add, edit::VerticesOfPoints(tables[m], found));
    }
    if (!walked)
        Say("skin.refuse.edge");
}

void SkinOverlay::Shrink() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    const std::span<const skinning::PointTable> tables = session->AllPoints();
    edit::SkinSelection& picks = session->SkinPicks();
    for (u32 m = 0; m < picks.meshes.size() && m < tables.size(); ++m) {
        if (picks.Of(m).Empty())
            continue;
        std::vector<u32> points = edit::PointsOfVertices(tables[m], picks.Of(m).Items());
        RingStep(tables[m], points, false);
        picks.Of(m).SetAll(edit::VerticesOfPoints(tables[m], points));
    }
}

void SkinOverlay::SelectByBone() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || session->PrimaryBone() == wem::kInvalidNode)
        return;
    const wem::Model& mdl = session->Document().models[session->ModelIndex()];
    const u32 bone = session->PrimaryBone();
    const f32 threshold = session->SkinView().byBoneThreshold;
    std::vector<std::vector<u32>> found(mdl.meshes.size());
    for (u32 m = 0; m < mdl.meshes.size(); ++m) {
        if (m >= pickable_.size() || pickable_[m] == 0)
            continue;
        const wem::Mesh& mesh = mdl.meshes[m];
        for (u32 v = 0; v < mesh.skin.vertexCount(); ++v) {
            for (const wem::geom::Influence& influence : mesh.skin.forVertex(v)) {
                if (influence.bone == bone && influence.weight > threshold) {
                    found[m].push_back(v);
                    break;
                }
            }
        }
    }
    ApplyFound(*session, found);
}

void SkinOverlay::ApplyFound(edit::EditSession& session, const std::vector<std::vector<u32>>& found) {
    // A command that selects follows the one rule too (UX §5.1): alone it
    // replaces, Shift or Ctrl adds, both take away — read off the keys held
    // as the button, the row or the sector was clicked.
    const ImGuiIO& io = ImGui::GetIO();
    const edit::SelectCombine combine =
        edit::CombineOf(io.KeyCtrl, io.KeyShift, edit::SelectGesture::Command);
    edit::SkinSelection& picks = session.SkinPicks();
    edit::BeginCombine(picks, combine);
    bool primary = false;
    for (u32 m = 0; m < found.size(); ++m) {
        if (found[m].empty())
            continue;
        if (edit::CombineInto(picks.Of(m), edit::PerMeshCombine(combine), found[m]) && !primary) {
            picks.primaryMesh = m;
            picks.primaryVertex = found[m].front();
            primary = true;
        }
    }
}

void SkinOverlay::Eyedropper() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    // Cast here rather than read the hover, which only the Select tool keeps:
    // I is at its most useful with the brush up. The dominant bone of the
    // point is the heaviest over its members, which for a point that agrees
    // is simply the heaviest influence.
    const u32 best = HeaviestBone(UnderPointer(ImGui::GetIO().MousePos).influences);
    if (best != wem::kInvalidNode)
        session->SetPrimaryBone(best);
}

void SkinOverlay::SelectProblem(u8 kinds) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    std::vector<std::vector<u32>> found(frame_.problems.meshes.size());
    for (u32 m = 0; m < frame_.problems.meshes.size(); ++m)
        found[m] = frame_.problems.VerticesOf(m, kinds);
    ApplyFound(*session, found);
}

bool SkinOverlay::ProblemFixable(u8 kind) {
    return edit::SkinFixOf(kind, 0).has_value();
}

void SkinOverlay::FixProblem(u8 kind) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    // Over the limit is measured against what the drawn profile writes, so the
    // Fix limits to that and not to the tools' own four (§1.4).
    std::optional<edit::SkinOpRequest> request =
        edit::SkinFixOf(kind, wem::Profile(session->DrawnProfile()).maxBoneInfluences);
    if (!request)
        return;
    // Exactly the flagged points, whatever keys are held: the Fix is for them.
    edit::SkinSelection& picks = session->SkinPicks();
    picks.Clear();
    for (u32 m = 0; m < frame_.problems.meshes.size(); ++m) {
        const std::vector<u32> vertices = frame_.problems.VerticesOf(m, kind);
        if (vertices.empty())
            continue;
        picks.Of(m).SetAll(vertices);
        if (picks.primaryMesh == wem::kInvalidIndex) {
            picks.primaryMesh = m;
            picks.primaryVertex = vertices.front();
        }
    }
    request->bone = session->PrimaryBone();
    RunCommand(*request);
}

// ---- The view commands ---------------------------------------------------------

void SkinOverlay::HideSelected() {
    DocumentState& state = ctx_.app.Documents().ActiveState();
    const edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    const edit::SkinSelection& picks = session->SkinPicks();
    for (u32 m = 0; m < picks.meshes.size(); ++m) {
        if (picks.Of(m).Empty())
            continue;
        for (const u32 g : GeosetsOf(state, m))
            state.hiddenGeosets.push_back(static_cast<i32>(g));
    }
    std::sort(state.hiddenGeosets.begin(), state.hiddenGeosets.end());
    state.hiddenGeosets.erase(std::unique(state.hiddenGeosets.begin(), state.hiddenGeosets.end()),
                              state.hiddenGeosets.end());
}

void SkinOverlay::IsolateSelected() {
    DocumentState& state = ctx_.app.Documents().ActiveState();
    const edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || session->SkinPicks().Empty())
        return;
    const edit::SkinSelection& picks = session->SkinPicks();
    std::vector<i32> hidden;
    for (u32 m = 0; m < state.drawn->Parts().size(); ++m) {
        if (!picks.Of(m).Empty())
            continue;
        for (const u32 g : state.drawn->Parts()[m])
            hidden.push_back(static_cast<i32>(g));
    }
    std::sort(hidden.begin(), hidden.end());
    hidden.erase(std::unique(hidden.begin(), hidden.end()), hidden.end());
    state.hiddenGeosets = std::move(hidden);
}

void SkinOverlay::ShowAll() {
    ctx_.app.Documents().ActiveState().hiddenGeosets.clear();
}

void SkinOverlay::FrameSelection() {
    ViewerApp& app = ctx_.app;
    const edit::EditSession* session = app.Edit().Session();
    const model::Actor* actor = app.Playback().FocusActor();
    if (!session || !actor)
        return;
    const edit::SkinSelection& picks = session->SkinPicks();
    constexpr f32 kBig = std::numeric_limits<f32>::max();
    Vector3f lo{kBig, kBig, kBig};
    Vector3f hi = -lo;
    bool any = false;
    // The POSED positions, which is where the points are drawn (§3.5).
    const auto add = [&](const Vector3f& p) {
        const Vector3f at = ::whiteout::transform_point(p, toRender_);
        lo = Vector3f{std::min(lo.x, at.x), std::min(lo.y, at.y), std::min(lo.z, at.z)};
        hi = Vector3f{std::max(hi.x, at.x), std::max(hi.y, at.y), std::max(hi.z, at.z)};
        any = true;
    };
    for (u32 m = 0; m < cast_.MeshCount(); ++m) {
        if (!cast_.Ready(m))
            continue;
        const std::vector<u32>& selected = picks.Of(m).Items();
        if (picks.Empty()) {
            for (const Vector3f& p : cast_.Of(m).posed)
                add(p);
        } else {
            for (const u32 vertex : selected)
                if (vertex < cast_.Of(m).posed.size())
                    add(cast_.Of(m).posed[vertex]);
        }
    }
    if (!any)
        return;
    ui::FrameWorldBounds(app, lo, hi);
}

// ============================================================================
// The Weights group (§6.3) and the live skin (§11.6)
// ============================================================================

std::vector<u32> SkinOverlay::MeshesOf(const edit::SkinEdit& edit) {
    return edit::MeshesOf(edit);
}

void SkinOverlay::FollowJournal(const edit::EditSession& session) {
    if (session.StepSerial() == stepSerial_)
        return;
    stepSerial_ = session.StepSerial();
    // §11.6 lists what sends the live skin: a dab, an envelope drag, a
    // command. An undo is none of the three, and it rewrites the same weights
    // they do -- so without this the model keeps wearing the weights the undo
    // has just taken back, until a rebuild. A document whose rebuild is over
    // EDIT_MODE §10's budget never gets one, so "until" means "never" on
    // exactly the models that are worth skinning by hand.
    SendLiveSkin(session.SteppedSkinMeshes());
    // A lock is drawn as a vertex state and an undo can take one back (§4.3).
    statesKey_ = ~0ull;
}

void SkinOverlay::SendLiveSkin(std::span<const u32> meshes) {
    ViewerApp& app = ctx_.app;
    const edit::EditSession* session = app.Edit().Session();
    const model::Actor* actor = app.Playback().FocusActor();
    const DocumentState& state = app.Documents().ActiveState();
    if (!session || !actor || meshes.empty() || !state.drawn->Live(edit::LiveKind::Skin))
        return;
    const auto* adapter = dynamic_cast<const io::MdxModelAdapter*>(actor->animation.Source().get());
    if (!adapter)
        return;
    // The actor is made editable at its spawn, which is BEFORE the loader has
    // uploaded a single geoset -- so the call that entered the workspace, or
    // the one the last rebuild made, had nothing to convert. Asking again here
    // converts whatever has arrived since; without it every write below is
    // refused, and the model stops following the workspace after the first
    // rebuild (§11.6).
    app.Service().EnableLiveSkin(actor->handle);

    // The WRITTEN influences, per MDX vertex: the same function `toMdx` calls,
    // so the live picture is the rebuilt picture rather than a second opinion
    // about what the file will hold (§11.6, §12.3).
    for (const u32 mesh : meshes) {
        if (mesh >= state.drawn->Parts().size())
            continue;
        // Written as ▸ Classic sends the classic groups, as §12.6 says the
        // whole picture follows it: the actor was built that way too.
        const wem::WrittenSkin written = state.drawn->WrittenSkin(
            session->Document(), session->ModelIndex(), session->DrawnProfile(), mesh, app.Edit().SkinAs(state));
        const std::vector<u32>& geosets = state.drawn->Parts()[mesh];
        for (usize g = 0; g < written.geosets.size() && g < geosets.size(); ++g) {
            const wem::WrittenGeosetSkin& geoset = written.geosets[g];
            // A classic group of five to eight bones is drawn through a pseudo
            // slot only the spawn makes, and four lanes cannot carry it: the
            // geoset waits for the rebuild rather than losing bones (§11.6,
            // `PlanGeosetSkin`).
            const bool wide = std::any_of(
                geoset.influences.begin(), geoset.influences.end(),
                [](const std::vector<wem::WrittenInfluence>& one) { return one.size() > 4; });
            if (wide)
                continue;
            std::vector<model::VertexInfluence> influences(geoset.influences.size());
            bool mapped = true;
            for (usize v = 0; v < geoset.influences.size() && mapped; ++v) {
                model::VertexInfluence& out = influences[v];
                for (i32 k = 0; k < 4; ++k) {
                    out.boneIdx[k] = 0;
                    out.weight[k] = 0.0f;
                }
                for (usize k = 0; k < geoset.influences[v].size() && k < 4; ++k) {
                    const wem::WrittenInfluence& in = geoset.influences[v][k];
                    const i32 node = RendererNodeOf(in.node);
                    if (node < 0) {
                        // A bone the export does not write. Saying nothing is
                        // better than naming the wrong node: the geoset then
                        // waits for the rebuild, which is what §11.6 asks.
                        mapped = false;
                        break;
                    }
                    out.boneIdx[k] = node;
                    out.weight[k] = in.weight;
                }
            }
            if (!mapped)
                continue;
            app.Service().SetGeosetSkin(actor->handle, static_cast<i32>(geosets[g]), influences);
        }
    }
    // The element states are keyed on the selection and the problems, and a
    // weight change moves the problems, so the next frame has to re-state them.
    statesKey_ = ~0ull;
}

edit::SkinCommandCheck SkinOverlay::CanRun(const edit::SkinOpRequest& request) const {
    const edit::EditSession* session = ctx_.app.Edit().Session();
    const DocumentState& state = ctx_.app.Documents().ActiveState();
    if (!session || !InSkin(state))
        return {edit::SkinRefusal::NoSelection, 0};
    const wem::Model& model = session->Document().models[session->ModelIndex()];
    return edit::CanRunSkin(model, session->SkinPicks(), session->AllPoints(), request);
}

edit::SkinRefusal SkinOverlay::CanRunOnBone(const edit::SkinOpRequest& request) const {
    const edit::EditSession* session = ctx_.app.Edit().Session();
    const DocumentState& state = ctx_.app.Documents().ActiveState();
    if (!session || !InSkin(state))
        return edit::SkinRefusal::NoSelection;
    if (session->SkinPicks().Empty())
        return edit::SkinRefusal::NoSelection;
    return edit::CheckSkinBone(session->Document().models[session->ModelIndex()], request);
}

void SkinOverlay::RunLast() {
    if (!last_) {
        Say("edit.repeat.nothing");
        return;
    }
    // A copy: running it writes over the one kept.
    const std::function<void()> again = last_;
    again();
}

void SkinOverlay::RunCommand(const edit::SkinOpRequest& request) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    const DocumentState& state = ctx_.app.Documents().ActiveState();
    if (!session || !InSkin(state))
        return;
    if (request.op != edit::SkinOp::Lock && request.op != edit::SkinOp::Unlock)
        last_ = [this, request, primary = request.bone == session->PrimaryBone()] {
            edit::SkinOpRequest again = request;
            if (const edit::EditSession* now = ctx_.app.Edit().Session(); now && primary)
                again.bone = now->PrimaryBone();
            RunCommand(again);
        };
    SettleEnvelopePreview();
    wem::Model& model = session->Document().models[session->ModelIndex()];
    const edit::SkinCommandCheck check =
        edit::CanRunSkin(model, session->SkinPicks(), session->AllPoints(), request);

    edit::SkinRun run =
        edit::RunSkin(model, session->SkinPicks(), session->AllPoints(), request);
    lastResult_ = run.result;
    lastOp_ = request.op;
    if (run.edit.empty() && run.setup.empty()) {
        if (check.ok())
            SayResult(false);
        else
            Say(edit::SkinRefusalKey(check.refusal));
        return;
    }

    // The weights first, then the picture: `Commit` bumps the revision, and the
    // live skin is what holds the view right until the rebuild it schedules.
    if (!run.edit.empty()) {
        const std::vector<u32> touched = MeshesOf(run.edit);
        session->Commit(std::move(run.edit));
        SendLiveSkin(touched);
    }
    if (!run.setup.empty()) {
        session->Commit(std::move(run.setup));
        statesKey_ = ~0ull; // a lock is drawn as a vertex state (§4.3)
    }
    SayResult(true);
}

void SkinOverlay::RigidPerIsland(bool splitIslands) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    const DocumentState& state = ctx_.app.Documents().ActiveState();
    if (!session || !InSkin(state))
        return;
    if (AskFirst(edit::SkinAskCommand::Auto, "skin.generate.rigidisland", {},
                 [this, splitIslands] { RigidPerIsland(splitIslands); }))
        return;
    SettleEnvelopePreview();
    wem::Model& model = session->Document().models[session->ModelIndex()];
    edit::RigidIslandRun done =
        edit::RunRigidPerIsland(model, session->SkinPicks(), session->AllPoints(), splitIslands);
    lastResult_ = done.run.result;
    lastOp_ = edit::SkinOp::Rigid;

    edit::SkinEdit entry = std::move(done.run.edit);
    if (entry.empty()) {
        SayResult(false);
        return;
    }
    const std::vector<u32> touched = MeshesOf(entry);
    session->Commit(std::move(entry));
    SendLiveSkin(touched);
    SayResult(true);
}

void SkinOverlay::Generate(edit::SkinGenerator method) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    const DocumentState& state = ctx_.app.Documents().ActiveState();
    if (generating_ || !session || !InSkin(state))
        return;
    if (AskFirst(edit::SkinAskCommand::Auto,
                 method == edit::SkinGenerator::Heat ? "skin.generate.heat" : "skin.generate.geodesic", {},
                 [this, method] { Generate(method); }))
        return;
    // A live envelope preview is weights in the document that no entry owns
    // yet. Put them back first, so the run's before-image is the document's.
    CancelEnvelopePreview();
    const wem::Model& model = session->Document().models[session->ModelIndex()];
    auto job = std::make_shared<edit::SkinGenerateJob>(edit::PrepareSkinGenerate(
        model, session->SkinPicks(), session->AllPoints(), method, session->Revision()));
    if (job->empty()) {
        Say("skin.refuse.nochange");
        return;
    }

    generating_ = true;
    generateStatus_ = {};
    generateStatus_.method = method;
    // By serial, not by pointer: a document closed while the run is out can
    // leave its address to the next one opened.
    const u64 owner = session->Serial();
    const u32 generation = session->Generation();
    // A copy: the task outlives this frame, and a language switch may not.
    const std::string title = i18n::tr(method == edit::SkinGenerator::Heat
                                           ? "skin.generate.heat.task"
                                           : "skin.generate.geodesic.task");
    ctx_.app.Tasks().Run(
        title,
        [job, title](io::ProgressMonitor& monitor) {
            monitor.Begin(title, 0);
            // The bones in parallel (§8.4). A pool of its own rather than the
            // storages': a task squatting on the pool it then waits on is the
            // deadlock `load_task.h` warns about.
            const u32 cores = std::thread::hardware_concurrency();
            whiteout::utils::SimpleThreadPool pool(cores > 2 ? cores - 1 : 1);
            skinning::GenerateControl control;
            control.pool = &pool;
            control.cancelled = [&monitor] { return monitor.Cancelled(); };
            control.progress = [&monitor](u32 done, u32 total) {
                monitor.SetProgress(static_cast<f64>(done), static_cast<f64>(total));
            };
            edit::SolveSkinGenerate(*job, control);
            return io::TaskResult::Ok();
        },
        [this, job, owner, generation](const io::TaskOutcome& outcome) {
            FinishGenerate(*job, owner, generation, outcome.ok,
                           outcome.cancelled || job->run.cancelled);
        },
        /*cancellable=*/true, /*modal=*/true);
}

void SkinOverlay::FinishGenerate(const edit::SkinGenerateJob& job, u64 owner, u32 generation,
                                 bool ok, bool cancelled) {
    using Outcome = GenerateStatus::Outcome;
    generating_ = false;
    generateStatus_.method = job.method;
    generateStatus_.seconds = job.seconds;
    if (cancelled) {
        generateStatus_.outcome = Outcome::Cancelled;
        return;
    }
    if (!ok) {
        generateStatus_.outcome = Outcome::Failed;
        return;
    }
    // The document it was taken from, as it was taken, or nothing: the modal
    // blocks the screen, but a run queued behind another task is not modal
    // until it starts, and a tab switch, an undo or a live write (a preview, a
    // stroke) in the meantime must not have it land over them. The generation
    // moves with every one of those; the revision only with a commit.
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (session == nullptr || session->Serial() != owner || session->Generation() != generation) {
        generateStatus_.outcome = Outcome::Stale;
        return;
    }
    wem::Model& model = session->Document().models[session->ModelIndex()];
    edit::SkinGenerateRun done =
        edit::FinishSkinGenerate(model, session->AllPoints(), job, session->Revision());
    if (done.stale) {
        generateStatus_.outcome = Outcome::Stale;
        return;
    }
    generateStatus_.outcome = Outcome::Written;
    generateStatus_.islands = done.islands;
    generateStatus_.unreached = done.unreached;
    lastResult_ = done.run.result;
    lastOp_ = edit::SkinOp::Rigid;
    if (done.run.edit.empty()) {
        SayResult(false);
        return;
    }
    const std::vector<u32> touched = MeshesOf(done.run.edit);
    session->Commit(std::move(done.run.edit));
    SendLiveSkin(touched);
    SayResult(true);
}

void SkinOverlay::SetBonesLocked(const std::vector<u32>& nodes, bool locked) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    const DocumentState& state = ctx_.app.Documents().ActiveState();
    if (!session || !InSkin(state))
        return;
    wem::Model& model = session->Document().models[session->ModelIndex()];
    // Only the bones whose lock changes are captured: the entry is what moved.
    std::vector<u32> changing;
    for (const u32 node : nodes)
        if (node < model.nodes.size() && model.nodes.nodes[node].skin.locked != locked)
            changing.push_back(node);
    if (changing.empty())
        return;
    edit::SkinSetupCapture capture;
    edit::CaptureSkinNodes(capture, model, changing);
    for (const u32 node : changing)
        model.nodes.nodes[node].skin.locked = locked;
    session->Commit(edit::MakeSkinSetupEdit(model, std::move(capture)));
}

void SkinOverlay::ToggleBoneLock(u32 node) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    const DocumentState& state = ctx_.app.Documents().ActiveState();
    if (!session || !InSkin(state))
        return;
    wem::Model& model = session->Document().models[session->ModelIndex()];
    if (node >= model.nodes.size())
        return;
    edit::SkinSetupCapture capture;
    const std::vector<u32> nodes{node};
    edit::CaptureSkinNodes(capture, model, nodes);
    wem::NodeSkinSetup& setup = model.nodes.nodes[node].skin;
    setup.locked = !setup.locked;
    session->Commit(edit::MakeSkinSetupEdit(model, std::move(capture)));
}

void SkinOverlay::BeginWeightGesture() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    const DocumentState& state = ctx_.app.Documents().ActiveState();
    if (weightGesture_ || !session || !InSkin(state))
        return;
    SettleEnvelopePreview();
    const wem::Model& model = session->Document().models[session->ModelIndex()];
    weightCapture_ = edit::CaptureSkinScope(model, session->SkinPicks(), session->AllPoints());
    weightMeshes_.clear();
    weightGesture_ = true;
    weightSerial_ = session->Serial();
    weightBone_ = wem::kInvalidNode;
}

void SkinOverlay::WriteWeight(u32 bone, f32 value) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    const DocumentState& state = ctx_.app.Documents().ActiveState();
    if (!session || !InSkin(state))
        return;
    // A change with no activation before it still gets its "before": nothing
    // has been written yet, and beginning an open gesture is a no-op.
    BeginWeightGesture();
    if (!weightGesture_ || weightSerial_ != session->Serial())
        return;
    weightBone_ = bone;
    wem::Model& model = session->Document().models[session->ModelIndex()];

    edit::SkinOpRequest request;
    request.op = edit::SkinOp::Set;
    request.bone = bone;
    request.value = value;
    lastResult_ = edit::WriteSkin(model, session->SkinPicks(), session->AllPoints(), request);
    lastOp_ = edit::SkinOp::Set;
    // The revision stays where it is until the release: the drag is one entry,
    // and a rebuild per frame is what §13.1's live write exists to avoid. The
    // GENERATION moves, so the posed cast and the panel follow the slider.
    session->MarkWritten();

    for (const edit::SkinCapture::MeshEntry& entry : weightCapture_.meshes) {
        if (std::find(weightMeshes_.begin(), weightMeshes_.end(), entry.mesh) ==
            weightMeshes_.end())
            weightMeshes_.push_back(entry.mesh);
    }
    SendLiveSkin(weightMeshes_);
}

void SkinOverlay::EndWeightGesture() {
    if (!weightGesture_)
        return;
    weightGesture_ = false;
    weightBone_ = wem::kInvalidNode;
    // Into the document the capture was taken from, whichever is active now.
    edit::EditSession* session = SessionOf(weightSerial_);
    if (!session) {
        weightCapture_ = {};
        return;
    }
    wem::Model& model = session->Document().models[session->ModelIndex()];
    edit::SkinEdit entry = edit::MakeSkinEdit(model, std::move(weightCapture_));
    weightCapture_ = {};
    if (entry.empty())
        return;
    const std::vector<u32> touched = MeshesOf(entry);
    session->Commit(std::move(entry));
    if (session == ctx_.app.Edit().Session())
        SendLiveSkin(touched);
}

// ============================================================================
// Saved selections (§3.7)
// ============================================================================

std::vector<std::string> SkinOverlay::SelectionSets() const {
    const edit::EditSession* session = ctx_.app.Edit().Session();
    std::vector<std::string> names;
    if (!session)
        return names;
    const wem::Model& model = session->Document().models[session->ModelIndex()];
    for (const wem::Mesh& mesh : model.meshes) {
        for (const wem::geom::AttrLayer& layer : mesh.attributes.layers()) {
            const std::string set = wem::geom::selectionSetOf(layer.name);
            if (!set.empty() && std::find(names.begin(), names.end(), set) == names.end())
                names.push_back(set);
        }
    }
    std::sort(names.begin(), names.end());
    return names;
}

void SkinOverlay::RecallSet(const std::string& name, SetAction action) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    const wem::Model& model = session->Document().models[session->ModelIndex()];
    edit::SkinSelection& picks = session->SkinPicks();
    picks.Resize(static_cast<u32>(model.meshes.size()));
    const std::string layer = wem::geom::selectionLayer(name);

    for (u32 m = 0; m < model.meshes.size(); ++m) {
        const std::span<const u8> flags =
            model.meshes[m].attributes.get<u8>(layer, wem::geom::Domain::Vertex);
        std::vector<u32> held =
            action == SetAction::Replace ? std::vector<u32>{} : picks.Of(m).Items();
        if (action == SetAction::Subtract) {
            std::vector<u32> kept;
            for (const u32 vertex : held) {
                if (vertex >= flags.size() || flags[vertex] == 0)
                    kept.push_back(vertex);
            }
            picks.Of(m).SetAll(kept);
            continue;
        }
        for (u32 v = 0; v < flags.size(); ++v) {
            if (flags[v] != 0)
                held.push_back(v);
        }
        std::sort(held.begin(), held.end());
        held.erase(std::unique(held.begin(), held.end()), held.end());
        picks.Of(m).SetAll(held);
    }
    statesKey_ = ~0ull;
}

void SkinOverlay::SaveSet(const std::string& name) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || name.empty())
        return;
    wem::Model& model = session->Document().models[session->ModelIndex()];
    const edit::SkinSelection& picks = session->SkinPicks();
    const std::span<const skinning::PointTable> points = session->AllPoints();
    const std::string layer = wem::geom::selectionLayer(name);

    edit::SkinSetupCapture capture;
    for (u32 m = 0; m < model.meshes.size(); ++m)
        edit::CaptureSkinLayer(capture, model, m, layer);

    for (u32 m = 0; m < model.meshes.size(); ++m) {
        const std::vector<u32> scope = edit::ScopeOf(picks, m, points);
        if (scope.empty()) {
            // A mesh the set does not reach carries no layer at all, rather
            // than a layer of zeroes: that is what "this set is the turret" is,
            // and it keeps the document the size of the set.
            model.meshes[m].attributes.remove(layer, wem::geom::Domain::Vertex);
            continue;
        }
        const std::span<u8> flags = model.meshes[m].attributes.getOrCreate<u8>(
            layer, wem::geom::Domain::Vertex, wem::geom::AttrType::Bool);
        std::fill(flags.begin(), flags.end(), static_cast<u8>(0));
        // Every member of each point, so a set recalled later is the same
        // selection a click would make (§3.2, §3.7).
        for (const u32 point : scope) {
            for (const u32 vertex : points[m].membersOf(point)) {
                if (vertex < flags.size())
                    flags[vertex] = 1;
            }
        }
    }
    session->Commit(edit::MakeSkinSetupEdit(model, std::move(capture)));
}

void SkinOverlay::RenameSet(const std::string& from, const std::string& to) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || from.empty() || to.empty() || from == to)
        return;
    // Onto a name another set already has, the two would become one: a mesh
    // holding both keeps the target's layer and loses the renamed one's.
    const std::vector<std::string> sets = SelectionSets();
    if (std::find(sets.begin(), sets.end(), to) != sets.end())
        return;
    wem::Model& model = session->Document().models[session->ModelIndex()];
    const std::string was = wem::geom::selectionLayer(from);
    const std::string now = wem::geom::selectionLayer(to);

    edit::SkinSetupCapture capture;
    for (u32 m = 0; m < model.meshes.size(); ++m) {
        edit::CaptureSkinLayer(capture, model, m, was);
        edit::CaptureSkinLayer(capture, model, m, now);
    }
    for (wem::Mesh& mesh : model.meshes) {
        const wem::geom::AttrLayer* held = mesh.attributes.layer(was, wem::geom::Domain::Vertex);
        if (held == nullptr)
            continue;
        const std::vector<u8> data = held->data;
        mesh.attributes.remove(was, wem::geom::Domain::Vertex);
        wem::geom::AttrLayer& made =
            mesh.attributes.create(now, wem::geom::Domain::Vertex, wem::geom::AttrType::Bool);
        made.data = data;
    }
    session->Commit(edit::MakeSkinSetupEdit(model, std::move(capture)));
}

void SkinOverlay::DeleteSet(const std::string& name) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || name.empty())
        return;
    wem::Model& model = session->Document().models[session->ModelIndex()];
    const std::string layer = wem::geom::selectionLayer(name);

    edit::SkinSetupCapture capture;
    for (u32 m = 0; m < model.meshes.size(); ++m)
        edit::CaptureSkinLayer(capture, model, m, layer);
    for (wem::Mesh& mesh : model.meshes)
        mesh.attributes.remove(layer, wem::geom::Domain::Vertex);
    session->Commit(edit::MakeSkinSetupEdit(model, std::move(capture)));
}

// ============================================================================
// The brush (§7.1-7.3)
// ============================================================================

namespace {

/// A dab every quarter of the radius along the path (§7.2).
constexpr f32 kDabSpacing = 0.25f;
/// The envelope's two outlines, and a handle (§8.2).
constexpr ImU32 kHandle = IM_COL32(255, 210, 90, 255);
constexpr ImU32 kHandleHot = IM_COL32(255, 255, 255, 255);
constexpr f32 kHandleRadius = 5.0f;
/// How many segments a ring of the capsule is drawn with.
constexpr u32 kRingSteps = 24;

Vector4f InnerColour() {
    return Vector4f{1.0f, 0.78f, 0.25f, 1.0f};
}
Vector4f OuterColour() {
    return Vector4f{0.35f, 0.72f, 1.0f, 1.0f};
}

/// The half of a line the model hides is a SECOND draw at a dimmer colour, not
/// an alpha: the line PSO does not blend (scene_overlay.h), so an alpha of 0.28
/// draws at full brightness and the ghost is no fainter than the line.
Vector4f Ghost(const Vector4f& colour) {
    constexpr f32 kGhost = 0.35f;
    return Vector4f{colour.x * kGhost, colour.y * kGhost, colour.z * kGhost, colour.w};
}

} // namespace

edit::BrushMode SkinOverlay::ModeNow(const edit::BrushState& brush, bool ctrl, bool shift) {
    // Shift smooths and Ctrl subtracts while held, whatever the mode (§7.2).
    // Shift wins, because a smooth is the gesture a user reaches for mid-stroke
    // and Ctrl is also the selection's modifier.
    if (shift)
        return edit::BrushMode::Smooth;
    if (!ctrl)
        return brush.mode;
    switch (brush.mode) {
    case edit::BrushMode::Subtract:
        return edit::BrushMode::Add;
    case edit::BrushMode::Select:
        return edit::BrushMode::Select;
    default:
        break;
    }
    return edit::BrushMode::Subtract;
}

std::span<const Vector3f> SkinOverlay::BrushNormals(u32 mesh) {
    if (!cast_.Ready(mesh))
        return {};
    const edit::SkinMeshCast& made = cast_.Of(mesh);
    if (brushNormalsMesh_ != mesh || brushNormalsKey_ != pose_.key) {
        brushNormals_ = edit::PosedNormals(made.posed, made.triangleVertex);
        brushNormalsMesh_ = mesh;
        brushNormalsKey_ = pose_.key;
    }
    return brushNormals_;
}

void SkinOverlay::DabAtHit(edit::EditSession& session, const edit::SkinHit& hit, bool ctrl,
                           bool shift) {
    const edit::BrushState& brush = session.SkinTools().brush;
    // A stroke stays on the mesh it began on: a dab that slipped onto the body
    // behind an arm would paint what the user was not pointing at.
    if (strokeMesh_ != kNone && hit.mesh != strokeMesh_)
        return;
    if (!cast_.Ready(hit.mesh))
        return;

    // The world radius, from the pixels at the depth of the hit (§7.1).
    const Vector3f at = ::whiteout::transform_point(hit.position, toRender_);
    const f32 perUnit = tools::PixelsPerUnit(camera_, at);
    const f32 radius = perUnit > 0.0f ? brush.radiusPixels / perUnit : 0.0f;
    if (!(radius > 0.0f))
        return;

    // The spacing is measured in the WORLD, so a slow drag and a fast one lay
    // down the same amount (§7.2).
    if (!strokeFirst_) {
        const Vector3f gap{hit.position.x - strokeAt_.x, hit.position.y - strokeAt_.y,
                           hit.position.z - strokeAt_.z};
        if (gap.length() < radius * kDabSpacing)
            return;
    }
    strokeAt_ = hit.position;
    strokeFirst_ = false;
    strokeMesh_ = hit.mesh;

    const std::span<const skinning::PointTable> points = session.AllPoints();
    if (hit.mesh >= points.size())
        return;
    const edit::BrushDab dab =
        edit::DabAt(points[hit.mesh], cast_.Of(hit.mesh).posed,
                    brush.frontFacesOnly ? BrushNormals(hit.mesh) : std::span<const Vector3f>{},
                    hit.point, hit.position, radius, brush, EyeInDocument());
    if (dab.empty())
        return;

    // A selecting stroke is the Select tool's (UX §5.2): its modifiers are the
    // selection's, applied at the release, and never Paint's smooth or
    // subtract.
    const edit::BrushMode mode = strokeSelecting_ ? edit::BrushMode::Select : ModeNow(brush, ctrl, shift);
    if (mode == edit::BrushMode::Select) {
        // A dab of Select changes the SELECTION and not the document, so it is
        // neither captured nor journalled (§7.1).
        const std::vector<u32> vertices = edit::VerticesOfPoints(points[hit.mesh], dab.points);
        strokeSelected_.insert(strokeSelected_.end(), vertices.begin(), vertices.end());
        return;
    }

    wem::Model& mdl = session.Document().models[session.ModelIndex()];
    edit::SkinOpRequest request;
    request.bone = session.PrimaryBone();
    request.value = brush.target;
    if (request.bone == wem::kInvalidNode)
        return;

    edit::CaptureDab(strokeCapture_, mdl, hit.mesh, points, dab);
    strokeResult_ += edit::WriteDab(mdl, hit.mesh, points, dab, mode, request, brush.limit);

    // Symmetry: the same dab through §7.5's maps, on the mirrored bone (§7.1).
    if (brush.symmetry && !strokeMirror_.empty()) {
        edit::BrushDab other;
        for (std::size_t i = 0; i < dab.points.size(); ++i) {
            const u32 point = dab.points[i];
            const u32 twin = point < strokeMirror_.size() ? strokeMirror_[point] : ~0u;
            if (twin == wem::kInvalidIndex || twin >= points[hit.mesh].pointCount)
                continue;
            other.points.push_back(twin);
            other.strength.push_back(dab.strength[i]);
        }
        edit::SkinOpRequest mirrored = request;
        if (request.bone < strokeBones_.size() &&
            strokeBones_[request.bone].node != wem::kInvalidNode)
            mirrored.bone = strokeBones_[request.bone].node;
        if (!other.empty()) {
            edit::CaptureDab(strokeCapture_, mdl, hit.mesh, points, other);
            strokeResult_ +=
                edit::WriteDab(mdl, hit.mesh, points, other, mode, mirrored, brush.limit);
        }
    }

    // The picture follows the stroke (§7.2): the live skin now, and the cast
    // refit because the write moved the posed mesh under the brush (§7.3).
    //
    // The GENERATION moves and the revision does not, exactly as the weight
    // slider's live write does it: the stroke is one entry, and the heat, the
    // count and the posed cast all follow the generation.
    session.MarkWritten();
    const u32 meshes[1]{hit.mesh};
    SendLiveSkin(meshes);
    castAt_ = ImVec2(-1.0f, -1.0f);
}

void SkinOverlay::EndStroke(edit::EditSession& session) {
    stroke_ = false;
    strokeSelecting_ = false;
    if (!strokeSelected_.empty()) {
        // The selection's rule, as a drag (UX §5.1).
        edit::SkinSelection& picks = session.SkinPicks();
        const ImGuiIO& io = ImGui::GetIO();
        const edit::SelectCombine combine =
            edit::CombineOf(io.KeyCtrl, io.KeyShift, edit::SelectGesture::Drag);
        edit::BeginCombine(picks, combine);
        if (strokeMesh_ != kNone &&
            edit::CombineInto(picks.Of(strokeMesh_), edit::PerMeshCombine(combine), strokeSelected_)) {
            picks.primaryMesh = strokeMesh_;
            picks.primaryVertex = strokeSelected_.front();
        }
        strokeSelected_.clear();
        strokeCapture_ = {};
        return;
    }
    if (strokeCapture_.empty()) {
        strokeCapture_ = {};
        return;
    }
    wem::Model& mdl = session.Document().models[session.ModelIndex()];
    edit::SkinEdit stroke = edit::MakeSkinEdit(mdl, std::move(strokeCapture_));
    strokeCapture_ = {};
    lastResult_ = strokeResult_;
    lastOp_ = edit::SkinOp::Set;
    if (stroke.empty())
        return;
    // One entry for the whole stroke, however many dabs it was (§7.2).
    const std::vector<u32> meshes = MeshesOf(stroke);
    session.Commit(std::move(stroke));
    SendLiveSkin(meshes);
}

void SkinOverlay::CancelStroke() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    stroke_ = false;
    strokeSelecting_ = false;
    strokeSelected_.clear();
    if (!session || strokeCapture_.empty()) {
        strokeCapture_ = {};
        return;
    }
    wem::Model& mdl = session->Document().models[session->ModelIndex()];
    edit::RestoreSkin(mdl, strokeCapture_);
    std::vector<u32> meshes;
    for (const edit::SkinCapture::MeshEntry& entry : strokeCapture_.meshes)
        meshes.push_back(entry.mesh);
    strokeCapture_ = {};
    session->MarkWritten();
    SendLiveSkin(meshes);
}

bool SkinOverlay::RunPaintTool(edit::EditSession& session, bool blocked, bool selecting) {
    ImGuiIO& io = ImGui::GetIO();
    // Paint paints weights; selecting is the Select tool's Brush shape (UX
    // §5.2). A session still holding the old Select mode paints Add.
    if (!selecting && session.SkinTools().brush.mode == edit::BrushMode::Select)
        session.SkinTools().brush.mode = edit::BrushMode::Add;
    const edit::BrushState& brush = session.SkinTools().brush;
    const ImVec2 mouse = io.MousePos;

    // The ring IS the brush: its radius is in pixels, so this is the whole of
    // what the setting means (§7.1).
    if (!blocked && ImGui::IsMousePosValid()) {
        ImDrawList* dl = ImGui::GetBackgroundDrawList();
        dl->AddCircleFilled(mouse, brush.radiusPixels, kBrushCore, 32);
        dl->AddCircle(mouse, brush.radiusPixels, kBrushRing, 32, 1.6f);
    }

    if (stroke_ && hotkeys::Pressed(hotkeys::Hotkey::Cancel)) {
        CancelStroke();
        return true;
    }
    if (!stroke_) {
        if (blocked || !ImGui::IsMouseClicked(ImGuiMouseButton_Left))
            return !blocked;
        if (session.PrimaryBone() == wem::kInvalidNode && !selecting)
            return !blocked;
        stroke_ = true;
        strokeSelecting_ = selecting;
        strokeFirst_ = true;
        strokeMesh_ = kNone;
        strokeCapture_ = {};
        strokeResult_ = {};
        strokeSelected_.clear();
        strokeMirror_.clear();
        strokeBones_.clear();
        if (brush.symmetry && !selecting) {
            // Built once at the press: each map is a walk over the whole mesh,
            // and a stroke is fifty dabs (§7.5).
            const wem::Model& mdl = session.Document().models[session.ModelIndex()];
            strokeBones_ = skinning::BuildBoneMirror(
                mdl.nodes, static_cast<skinning::MirrorAxis>(session.SkinTools().mirrorAxis));
        }
    }

    const wem::Model& mdl = session.Document().models[session.ModelIndex()];
    const std::span<const skinning::PointTable> points = session.AllPoints();
    if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        Vector3f origin, direction;
        tools::ScreenToRay(camera_, mouse, &origin, &direction);
        const edit::SkinHit hit =
            edit::PickSkin(mdl, cast_, points, toRender_, origin, direction, pickable_);
        if (hit.Hit()) {
            if (session.SkinTools().brush.symmetry && !strokeSelecting_ && strokeMirror_.empty() &&
                hit.mesh < points.size()) {
                strokeMirror_ = skinning::BuildPointMirrorTopology(
                    mdl.meshes[hit.mesh], points[hit.mesh],
                    static_cast<skinning::MirrorAxis>(session.SkinTools().mirrorAxis));
            }
            DabAtHit(session, hit, io.KeyCtrl, io.KeyShift);
        }
        return true;
    }
    EndStroke(session);
    return true;
}

// ============================================================================
// Copy, Paste, Mirror and Transfer (§7.4-7.6)
// ============================================================================

void SkinOverlay::CopyWeights() {
    const edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    clipboard_ = edit::CopySkin(session->Document().models[session->ModelIndex()],
                                session->SkinPicks(), session->AllPoints(),
                                /*wholeSelection=*/true);
}

void SkinOverlay::PasteWeights() {
    PasteOnto(/*nearest=*/false);
}

void SkinOverlay::PasteNearestWeights() {
    PasteOnto(/*nearest=*/true);
}

void SkinOverlay::PasteOnto(bool nearest) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || clipboard_.empty())
        return;
    last_ = [this, nearest] { PasteOnto(nearest); };
    SettleEnvelopePreview();
    wem::Model& mdl = session->Document().models[session->ModelIndex()];
    edit::SkinRun run =
        nearest ? edit::PasteNearestSkin(mdl, session->SkinPicks(), session->AllPoints(),
                                         clipboard_)
                : edit::PasteSkin(mdl, session->SkinPicks(), session->AllPoints(), clipboard_);
    lastResult_ = run.result;
    lastOp_ = edit::SkinOp::Rigid;
    if (run.edit.empty()) {
        SayResult(false);
        return;
    }
    const std::vector<u32> meshes = MeshesOf(run.edit);
    session->Commit(std::move(run.edit));
    SendLiveSkin(meshes);
    SayResult(true);
}

void SkinOverlay::MirrorWeights() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    if (AskFirst(edit::SkinAskCommand::MirrorModel, nullptr, {}, [this] { MirrorWeights(); }))
        return;
    last_ = [this] { MirrorWeights(); };
    SettleEnvelopePreview();
    wem::Model& mdl = session->Document().models[session->ModelIndex()];
    // The selection is the source when it lies on one side (UX §5.5).
    edit::MirrorRun run = edit::MirrorFromSelection(mdl, session->SkinPicks(), session->AllPoints(),
                                                    MirrorOf(session->SkinTools()));
    lastUnmapped_ = run.unmapped;
    lastResult_ = run.run.result;
    lastOp_ = edit::SkinOp::Rigid;
    const bool wrote = !run.run.edit.empty();
    if (wrote) {
        const std::vector<u32> meshes = MeshesOf(run.run.edit);
        session->Commit(std::move(run.run.edit));
        SendLiveSkin(meshes);
    }
    SayResult(wrote);
    // The points it could not place are SELECTED, so the user sees exactly
    // which ones rather than a count (§7.5).
    if (run.unmapped == 0)
        return;
    edit::SkinSelection& picks = session->SkinPicks();
    picks.Clear();
    for (u32 mesh = 0; mesh < run.unmappedVertices.size(); ++mesh) {
        if (run.unmappedVertices[mesh].empty())
            continue;
        picks.Of(mesh).AddAll(run.unmappedVertices[mesh]);
        if (picks.primaryMesh == wem::kInvalidIndex) {
            picks.primaryMesh = mesh;
            picks.primaryVertex = run.unmappedVertices[mesh].front();
        }
    }
}

void SkinOverlay::SelectMirror() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    const wem::Model& mdl = session->Document().models[session->ModelIndex()];
    const std::span<const skinning::PointTable> points = session->AllPoints();
    const edit::SkinToolState& tools = session->SkinTools();
    edit::SkinSelection& picks = session->SkinPicks();

    for (u32 mesh = 0; mesh < mdl.meshes.size() && mesh < points.size(); ++mesh) {
        const std::vector<u32> scope = edit::ScopeOf(picks, mesh, points);
        if (scope.empty())
            continue;
        const std::vector<u32> map =
            tools.mirrorTopology
                ? skinning::BuildPointMirrorTopology(
                      mdl.meshes[mesh], points[mesh],
                      static_cast<skinning::MirrorAxis>(tools.mirrorAxis))
                : skinning::BuildPointMirror(mdl.meshes[mesh], points[mesh],
                                             static_cast<skinning::MirrorAxis>(tools.mirrorAxis));
        std::vector<u32> twins;
        for (const u32 point : scope) {
            const u32 other = point < map.size() ? map[point] : wem::kInvalidIndex;
            if (other != wem::kInvalidIndex && other < points[mesh].pointCount)
                twins.push_back(other);
        }
        picks.Of(mesh).AddAll(edit::VerticesOfPoints(points[mesh], twins));
    }
}

std::vector<skinning::BoneMirror> SkinOverlay::BoneMirrors() const {
    const edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return {};
    return skinning::BuildBoneMirror(
        session->Document().models[session->ModelIndex()].nodes,
        static_cast<skinning::MirrorAxis>(session->SkinTools().mirrorAxis));
}

void SkinOverlay::SetMirrorOverride(u32 bone, u32 other) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    wem::Model& mdl = session->Document().models[session->ModelIndex()];
    edit::SkinSetupEdit setup = edit::SetMirrorOverride(mdl, bone, other);
    if (!setup.empty())
        session->Commit(std::move(setup));
}

void SkinOverlay::TransferWeights(std::span<const u32> sources) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || sources.empty())
        return;
    // With nothing selected Transfer writes every mesh that is not a source.
    if (AskFirst(edit::SkinAskCommand::TransferModel, nullptr, sources,
                 [this, kept = std::vector<u32>(sources.begin(), sources.end())] { TransferWeights(kept); }))
        return;
    SettleEnvelopePreview();
    wem::Model& mdl = session->Document().models[session->ModelIndex()];
    edit::TransferRun run =
        edit::TransferSkin(mdl, session->SkinPicks(), session->AllPoints(), sources,
                           session->SkinTools().transferDistance);
    lastTransferred_ = run.transferred;
    lastUnreached_ = run.unreached;
    lastResult_ = run.run.result;
    lastOp_ = edit::SkinOp::Rigid;
    if (run.run.edit.empty()) {
        SayResult(false);
        return;
    }
    const std::vector<u32> meshes = MeshesOf(run.run.edit);
    session->Commit(std::move(run.run.edit));
    SendLiveSkin(meshes);
    SayResult(true);
}

// ============================================================================
// Envelopes (§8.2)
// ============================================================================

wem::Envelope SkinOverlay::PrimaryEnvelope() const {
    const edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || session->PrimaryBone() == wem::kInvalidNode)
        return {};
    const wem::Model& mdl = session->Document().models[session->ModelIndex()];
    const u32 bone = session->PrimaryBone();
    if (bone < mdl.nodes.size() && mdl.nodes.nodes[bone].skin.envelope.has_value())
        return *mdl.nodes.nodes[bone].skin.envelope;
    // The measured default walks every point of every mesh, and the panel and
    // the tool both ask for it every frame. It reads the skeleton and the
    // meshes' positions, which only a commit (or its undo) moves.
    const std::array<u64, 5> key{session->Serial(), bone, session->Revision(),
                                 session->MeshNumbering(), session->Numbering()};
    if (key != measuredKey_) {
        measured_ = edit::EnvelopeOf(mdl, session->AllPoints(), session->SkinPicks(), bone);
        measuredKey_ = key;
    }
    return measured_;
}

void SkinOverlay::SetEnvelope(const wem::Envelope& envelope) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || session->PrimaryBone() == wem::kInvalidNode)
        return;
    wem::Model& mdl = session->Document().models[session->ModelIndex()];
    edit::SkinSetupEdit setup = edit::SaveEnvelope(mdl, session->PrimaryBone(), envelope);
    if (!setup.empty())
        session->Commit(std::move(setup));
    PreviewEnvelopes(*session);
}

void SkinOverlay::BeginEnvelopeEdit() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (envelopeTyping_ || envelopeHandle_ != 0 || !session)
        return;
    const wem::Model& mdl = session->Document().models[session->ModelIndex()];
    const u32 bone = session->PrimaryBone();
    if (bone >= mdl.nodes.size())
        return;
    // What the bone's setup is before the field writes it live, as a handle's
    // press takes it.
    envelopeTyping_ = true;
    typingSerial_ = session->Serial();
    typingBone_ = bone;
    envelopeSetup_ = {};
    const u32 nodes[1]{bone};
    edit::CaptureSkinNodes(envelopeSetup_, mdl, nodes);
}

void SkinOverlay::WriteEnvelope(const wem::Envelope& envelope) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    // A change with no activation before it still gets its "before".
    BeginEnvelopeEdit();
    if (!envelopeTyping_ || typingSerial_ != session->Serial() || typingBone_ != session->PrimaryBone())
        return;
    session->Document().models[session->ModelIndex()].nodes.nodes[typingBone_].skin.envelope = envelope;
    PreviewEnvelopes(*session);
}

void SkinOverlay::EndEnvelopeEdit() {
    if (!envelopeTyping_)
        return;
    envelopeTyping_ = false;
    // Into the document the capture was taken from, whichever is active now.
    edit::EditSession* session = SessionOf(typingSerial_);
    if (!session) {
        envelopeSetup_ = {};
        return;
    }
    wem::Model& mdl = session->Document().models[session->ModelIndex()];
    edit::SkinSetupEdit setup = edit::MakeSkinSetupEdit(mdl, std::move(envelopeSetup_));
    envelopeSetup_ = {};
    if (!setup.empty())
        session->Commit(std::move(setup));
}

void SkinOverlay::ApplyEnvelopePreset(skinning::EnvelopePreset preset) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || session->PrimaryBone() == wem::kInvalidNode)
        return;
    const wem::Model& mdl = session->Document().models[session->ModelIndex()];
    SetEnvelope(edit::MeasuredEnvelope(mdl, session->AllPoints(), session->SkinPicks(),
                                       session->PrimaryBone(), preset));
}

void SkinOverlay::ClearEnvelope() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || session->PrimaryBone() == wem::kInvalidNode)
        return;
    CancelEnvelopePreview();
    wem::Model& mdl = session->Document().models[session->ModelIndex()];
    edit::SkinSetupEdit setup = edit::ClearEnvelope(mdl, session->PrimaryBone());
    if (!setup.empty())
        session->Commit(std::move(setup));
}

void SkinOverlay::PreviewEnvelopes(edit::EditSession& session) {
    wem::Model& mdl = session.Document().models[session.ModelIndex()];
    // The FIRST preview captures; the ones after it write over their own
    // preview, so Esc still reaches what the document held before any of them.
    if (envelopePreview_ && previewSerial_ != session.Serial())
        CancelEnvelopePreview();
    if (envelopePreview_) {
        edit::RestoreSkin(mdl, envelopeCapture_);
    } else {
        previewSerial_ = session.Serial();
        envelopeCapture_ = {};
        const std::span<const skinning::PointTable> points = session.AllPoints();
        for (u32 mesh = 0; mesh < mdl.meshes.size() && mesh < points.size(); ++mesh) {
            edit::BrushDab whole;
            whole.points.resize(points[mesh].pointCount);
            for (u32 point = 0; point < points[mesh].pointCount; ++point)
                whole.points[point] = point;
            edit::CaptureDab(envelopeCapture_, mdl, mesh, points, whole);
        }
    }
    envelopePreview_ = true;
    envelopeBone_ = session.PrimaryBone();
    edit::SkinRun run =
        edit::ApplyEnvelopes(mdl, session.SkinPicks(), session.AllPoints(), {});
    lastResult_ = run.result;
    lastOp_ = edit::SkinOp::Rigid;
    session.MarkWritten();

    std::vector<u32> meshes;
    for (const edit::SkinCapture::MeshEntry& entry : envelopeCapture_.meshes)
        meshes.push_back(entry.mesh);
    SendLiveSkin(meshes);
}

void SkinOverlay::ApplyEnvelopeWeights() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    wem::Model& mdl = session->Document().models[session->ModelIndex()];
    if (envelopePreview_ && previewSerial_ != session->Serial())
        CancelEnvelopePreview();
    if (!envelopePreview_)
        PreviewEnvelopes(*session);
    // The preview IS the write; Apply is the entry that pairs it with what was
    // there before it (§8.2, §13.1).
    edit::SkinEdit made = edit::MakeSkinEdit(mdl, std::move(envelopeCapture_));
    envelopeCapture_ = {};
    envelopePreview_ = false;
    envelopeBone_ = wem::kInvalidNode;
    if (made.empty())
        return;
    const std::vector<u32> meshes = MeshesOf(made);
    session->Commit(std::move(made));
    SendLiveSkin(meshes);
}

void SkinOverlay::CancelEnvelopePreview() {
    // The document the capture was TAKEN from, which after a tab switch is not
    // the active one: restoring one model's weights into another's meshes would
    // be a write no entry owns, in a document that never had a preview.
    edit::EditSession* session = SessionOf(previewSerial_);
    if (!session || !envelopePreview_) {
        envelopePreview_ = false;
        envelopeCapture_ = {};
        envelopeBone_ = wem::kInvalidNode;
        return;
    }
    wem::Model& mdl = session->Document().models[session->ModelIndex()];
    edit::RestoreSkin(mdl, envelopeCapture_);
    std::vector<u32> meshes;
    for (const edit::SkinCapture::MeshEntry& entry : envelopeCapture_.meshes)
        meshes.push_back(entry.mesh);
    envelopeCapture_ = {};
    envelopePreview_ = false;
    envelopeBone_ = wem::kInvalidNode;
    session->MarkWritten();
    if (session == ctx_.app.Edit().Session())
        SendLiveSkin(meshes);
}

SkinOverlay::EnvelopeHandles SkinOverlay::DrawEnvelope(const edit::EditSession& session, u32 bone,
                                                       const wem::Envelope& envelope) {
    EnvelopeHandles handles;
    // Depth-tested like the Nodes BODIES (§8.2), which means the rule
    // `node_shapes.cpp` follows rather than a fixed test: the workspace's own
    // Show setting decides. It matters here -- the Skin workspace opens with
    // the rig x-ray, and a capsule that insisted on the depth test would be the
    // one line set in the viewport the model was allowed to hide.
    const bool always = session.SkinView().depth == static_cast<u8>(edit::SkeletonDepth::Always);
    const renderer::OverlayDepth solid =
        always ? renderer::OverlayDepth::Always : renderer::OverlayDepth::Front;
    const wem::Model& mdl = session.Document().models[session.ModelIndex()];
    const skinning::BoneSegments segments = skinning::BuildBoneSegments(mdl.nodes, {});
    const skinning::BoneSegments::Segment* found = nullptr;
    for (const skinning::BoneSegments::Segment& segment : segments.segments) {
        if (segment.bone == bone) {
            found = &segment;
            break;
        }
    }
    if (found == nullptr)
        return handles;

    // A frame across the segment, for the rings and for where the handles sit.
    Vector3f along{found->end.x - found->start.x, found->end.y - found->start.y,
                   found->end.z - found->start.z};
    if (along.length_squared() <= 1e-10f)
        along = Vector3f{0, 0, 1};
    along = along.normalized();
    const Vector3f eye = EyeInDocument();
    Vector3f side = ::whiteout::cross(along, found->start - eye);
    if (side.length_squared() <= 1e-10f)
        side = ::whiteout::cross(along, Vector3f{0, 0, 1});
    if (side.length_squared() <= 1e-10f)
        side = ::whiteout::cross(along, Vector3f{1, 0, 0});
    side = side.normalized();
    const Vector3f up = ::whiteout::cross(along, side).normalized();

    renderer::SceneOverlay& overlay = ctx_.app.Service().Scene().Overlay();
    const auto ring = [&](const Vector3f& centre, f32 radius, const Vector4f& colour) {
        if (!(radius > 0.0f))
            return;
        Vector3f last{0, 0, 0};
        for (u32 step = 0; step <= kRingSteps; ++step) {
            const f32 angle = 6.2831853f * static_cast<f32>(step) / static_cast<f32>(kRingSteps);
            const f32 c = std::cos(angle) * radius;
            const f32 s = std::sin(angle) * radius;
            const Vector3f at = ::whiteout::transform_point(
                Vector3f{centre.x + side.x * c + up.x * s, centre.y + side.y * c + up.y * s,
                         centre.z + side.z * c + up.z * s},
                toRender_);
            if (step != 0) {
                // In the scene and depth-tested, like the Nodes bodies (§8.2).
                overlay.AddLine(last, at, colour, solid);
                if (!always)
                    overlay.AddLine(last, at, Ghost(colour), renderer::OverlayDepth::Behind);
            }
            last = at;
        }
    };
    const auto rail = [&](f32 startRadius, f32 endRadius, const Vector4f& colour) {
        for (u32 half = 0; half < 2; ++half) {
            const Vector3f axis = half == 0 ? side : up;
            for (i32 sign = -1; sign <= 1; sign += 2) {
                const f32 s = static_cast<f32>(sign);
                const Vector3f a = ::whiteout::transform_point(
                    Vector3f{found->start.x + axis.x * startRadius * s,
                             found->start.y + axis.y * startRadius * s,
                             found->start.z + axis.z * startRadius * s},
                    toRender_);
                const Vector3f b = ::whiteout::transform_point(
                    Vector3f{found->end.x + axis.x * endRadius * s,
                             found->end.y + axis.y * endRadius * s,
                             found->end.z + axis.z * endRadius * s},
                    toRender_);
                overlay.AddLine(a, b, colour, solid);
                if (!always)
                    overlay.AddLine(a, b, Ghost(colour), renderer::OverlayDepth::Behind);
            }
        }
    };
    ring(found->start, envelope.innerStart, InnerColour());
    ring(found->end, envelope.innerEnd, InnerColour());
    ring(found->start, envelope.outerStart, OuterColour());
    ring(found->end, envelope.outerEnd, OuterColour());
    rail(envelope.innerStart, envelope.innerEnd, InnerColour());
    rail(envelope.outerStart, envelope.outerEnd, OuterColour());

    // The four handles, on the camera-facing plane through each end (§8.2).
    const f32 radii[4]{envelope.innerStart, envelope.outerStart, envelope.innerEnd,
                       envelope.outerEnd};
    for (u32 i = 0; i < 4; ++i) {
        const Vector3f& centre = i < 2 ? found->start : found->end;
        const Vector3f at = ::whiteout::transform_point(
            Vector3f{centre.x + side.x * radii[i], centre.y + side.y * radii[i],
                     centre.z + side.z * radii[i]},
            toRender_);
        f32 depth = 0.0f;
        handles.shown[i] = tools::WorldToScreen(camera_, at, &handles.at[i], &depth);
    }
    return handles;
}

bool SkinOverlay::RunEnvelopeTool(edit::EditSession& session, bool blocked) {
    const u32 bone = session.PrimaryBone();
    // Changing the primary bone without applying puts the preview back (§8.2).
    if (envelopePreview_ && envelopeBone_ != bone)
        CancelEnvelopePreview();
    if (bone == wem::kInvalidNode)
        return false;

    wem::Envelope envelope = PrimaryEnvelope();
    const EnvelopeHandles handles = DrawEnvelope(session, bone, envelope);
    ImGuiIO& io = ImGui::GetIO();
    const ImVec2 mouse = io.MousePos;
    if (bone >= session.Document().models[session.ModelIndex()].nodes.size())
        return false;

    if (envelopeHandle_ != 0 && hotkeys::Pressed(hotkeys::Hotkey::Cancel)) {
        // Esc during a drag puts the HANDLE back, as every gesture does
        // (§2.4), with no entry: the saved setup is what it was at the press,
        // no envelope saved included. The preview weights follow it.
        envelopeHandle_ = 0;
        if (bone < session.Document().models[session.ModelIndex()].nodes.size()) {
            session.Document().models[session.ModelIndex()].nodes.nodes[bone].skin.envelope =
                envelopeSaved_;
            session.MarkWritten();
            PreviewEnvelopes(session);
        }
        envelopeSetup_ = {};
        return true;
    }
    // Esc meant for a text field is the field's (C26): the bone filter, a set's
    // name, a radius typed into the panel.
    const bool keysFree = !io.WantTextInput && !ImGui::IsAnyItemActive();
    if (envelopePreview_ && envelopeHandle_ == 0 && keysFree &&
        hotkeys::Pressed(hotkeys::Hotkey::Cancel)) {
        CancelEnvelopePreview();
        return true;
    }

    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    i32 hot = -1;
    for (u32 i = 0; i < 4; ++i) {
        if (!handles.shown[i])
            continue;
        const f32 dx = mouse.x - handles.at[i].x;
        const f32 dy = mouse.y - handles.at[i].y;
        const bool under = !blocked && std::sqrt(dx * dx + dy * dy) <= kHandleRadius * 2.0f;
        if (under && hot < 0)
            hot = static_cast<i32>(i);
        dl->AddCircleFilled(handles.at[i], kHandleRadius,
                            under || envelopeHandle_ == i + 1 ? kHandleHot : kHandle, 12);
    }

    if (envelopeHandle_ == 0) {
        if (blocked || hot < 0 || !ImGui::IsMouseClicked(ImGuiMouseButton_Left))
            return hot >= 0;
        envelopeHandle_ = static_cast<u8>(hot + 1);
        envelopeBefore_ = envelope;
        // What the bone's setup was before the drag writes it live: the
        // release's entry is made against THIS, since by then the node already
        // holds what the drag wrote.
        const wem::Model& held = session.Document().models[session.ModelIndex()];
        envelopeSaved_ = held.nodes.nodes[bone].skin.envelope;
        envelopeSetup_ = {};
        const u32 nodes[1]{bone};
        edit::CaptureSkinNodes(envelopeSetup_, held, nodes);
        return true;
    }
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        // The release is what commits: one `SkinSetupEdit` per drag (§8.2).
        envelopeHandle_ = 0;
        wem::Model& mdl = session.Document().models[session.ModelIndex()];
        mdl.nodes.nodes[bone].skin.envelope = envelope;
        edit::SkinSetupEdit setup = edit::MakeSkinSetupEdit(mdl, std::move(envelopeSetup_));
        envelopeSetup_ = {};
        if (!setup.empty())
            session.Commit(std::move(setup));
        return true;
    }

    // The drag, measured on the camera-facing plane through the segment's end:
    // how far the pointer is from the end, in the model's units.
    const skinning::BoneSegments segments = skinning::BuildBoneSegments(
        session.Document().models[session.ModelIndex()].nodes, {});
    const skinning::BoneSegments::Segment* found = nullptr;
    for (const skinning::BoneSegments::Segment& segment : segments.segments) {
        if (segment.bone == bone) {
            found = &segment;
            break;
        }
    }
    if (found == nullptr)
        return true;
    const u32 which = envelopeHandle_ - 1u;
    const Vector3f& centre = which < 2 ? found->start : found->end;
    const Vector3f at = ::whiteout::transform_point(centre, toRender_);
    ImVec2 screen;
    f32 depth = 0.0f;
    if (!tools::WorldToScreen(camera_, at, &screen, &depth))
        return true;
    const f32 perUnit = tools::PixelsPerUnit(camera_, at);
    if (!(perUnit > 0.0f))
        return true;
    const f32 dx = mouse.x - screen.x;
    const f32 dy = mouse.y - screen.y;
    const f32 radius = std::max(0.0f, std::sqrt(dx * dx + dy * dy) / perUnit);

    switch (which) {
    case 0:
        envelope.innerStart = std::min(radius, envelope.outerStart);
        break;
    case 1:
        envelope.outerStart = std::max(radius, envelope.innerStart);
        break;
    case 2:
        envelope.innerEnd = std::min(radius, envelope.outerEnd);
        break;
    default:
        envelope.outerEnd = std::max(radius, envelope.innerEnd);
        break;
    }
    // Live: the weights under the envelope follow the handle, and Apply is only
    // what commits them (§8.2).
    wem::Model& mdl = session.Document().models[session.ModelIndex()];
    mdl.nodes.nodes[bone].skin.envelope = envelope;
    PreviewEnvelopes(session);
    return true;
}

} // namespace whiteout::flakes
