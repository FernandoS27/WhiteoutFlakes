// The Skin workspace's shot scenarios (harness/shots/shots_skin.h). A friend of
// its module.

#include "harness/shots/shots_skin.h"
#include "documents/playback_controller.h"
#include "edit/anim_clip_read.h"
#include "edit/node_view.h"
#include "edit/viewport_profile.h"
#include "harness/shots/shot_host.h"
#include "harness/shots/shot_table.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/skin_pose.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "renderer/core/weight_slots.h"
#include "renderer/render_service.h"
#include "settings_ini.h"
#include "ui/workspaces/skin/pose_strip.h"
#include "ui/workspaces/skin/skin_overlay.h"
#include "ui/workspaces/skin/skin_wheel.h"
#include "ui/workspaces/skin/skin_workspace.h"

#include <utility>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;

namespace {

SkinWorkspace& SkinOf(const shots::ShotHost& host) {
    return static_cast<SkinWorkspace&>(host.Module(Workspace::Skin));
}

} // namespace

// The Skin workspace (EDIT_MODE_SKIN_DESIGN.md §17, S8). The harness has no
// pointer, so the primary bone, the selection and the hover are set here.
//
//   edit-skin              the Bone view on the bone that moves the most points,
//                          a ring of its heaviest points selected;
//   edit-skin-influences   the Influences view, nothing selected;
//   edit-skin-problems     the Problems view, with the first kind that fired
//                          selected — a model with none shows an empty section,
//                          which is also worth seeing;
//   edit-skin-sd-group     the Count view on a classic file, where a group of
//                          more than four bones reads purple;
//   edit-skin-mech        the Influences view on the rigid islands of a
//                          building, where each part is one flat colour;
//   edit-skin-rigidisland  the Count view after Rigid per Island over the whole
//                          model: one influence everywhere, and nothing applied;
//   edit-skin-assign       the Assign group, held open, with a selection, so
//                          every button is in the state it would be clicked in;
//   edit-skin-generate     the same for Generate;
//   edit-skin-posed        the model at a third of the way into its first
//                          animation, with no edit -- the control;
//   edit-skin-handposed    the same pose with a bone turned BY HAND, which is
//                          what makes it a test pose (§11.2);
//   edit-skin-envelope     the Envelopes tool on the busiest bone: its capsule
//                          in the scene, its four handles, and the panel's
//                          radii, falloff and presets;
//   edit-skin-brush        the Paint tool up, with the Brush section;
//   edit-skin-radial       the same, with F's radial control up at
//                          `--ui-shot-pointer` (UX §10);
//   edit-skin-wheel        the Skin wheel held open over edit-skin's selection:
//                          the Selection ring (UX §4.2); `-wheel-empty` the
//                          Empty ring, `-wheel-paint` the Paint ring, and
//                          `-wheel-bones` Bones Here from the point under
//                          `--ui-shot-pointer` (UX §4.3);
//   edit-skin-classic     the panel's Classic section on a document that
//                          carries the classic profile (§12.6);
//   edit-skin-written-classic  the same, with Weights ▸ Written as ▸ Classic,
//                          so the viewport and the views show the classic file;
//   edit-skin-rigid        the same pose, with the first mesh sent Rigid to a
//                          bone and NOT applied, the whole mesh left selected.
//                          What it shows is the workspace AROUND a command --
//                          the bone counts, the weight rows, the selection and
//                          the frame it is camera-framed on. NOT the live skin:
//                          this hook runs before the first frame, and a geoset
//                          the loader has not uploaded yet has no writable bone
//                          stream, so the write is refused and the model does
//                          not move. `edit-skin-live` is the shot that makes
//                          that claim;
//   edit-skin-live         `edit-skin-posed` again, and then, once the model is
//                          on the GPU, the first mesh sent Rigid to a bone and
//                          NOT applied -- ending in the control's own state, so
//                          that the weights are the one thing left that can
//                          differ. The shot ticks dt = 0, so no rebuild can
//                          have carried it: this and the control differ by the
//                          live skin and nothing else (§11.6);
//   edit-skin-undone       `edit-skin-posed` again, and then, once the model
//                          is on the GPU (`EditAfterSettleForShot`), the same
//                          Rigid command and an undo of it, ending back in the
//                          control's own state -- no selection, the same
//                          primary bone. So this shot and `edit-skin-posed` are
//                          the same picture of the same model, and they agree
//                          only if the undo reached the RENDERER as well as the
//                          buffer. The shot ticks dt = 0, so no rebuild can
//                          have carried it: the undo has to send the live skin
//                          the way the command did (§11.6);
//   edit-skin-heat         the Influences view after Heat over the whole model,
//   edit-skin-geodesic     or Geodesic, run through the task the menu starts and
//                          applied once it has landed (§8.4-8.5). Beside
//                          `edit-skin-influences`, the shipped weights in the
//                          same view, they are S7's numbers as a picture.
bool shots::SkinShots::AfterSettle(const ShotHost& host, std::string_view panel) {
    ViewerApp& app = host.app;
    SkinWorkspace& ws = SkinOf(host);
    // The run landed during the settle; the rebuild is what shows all of it.
    // Between frames the active scene is whatever the last one left, so the
    // document's is named before anything is spawned into it.
    if (panel == "edit-skin-heat" || panel == "edit-skin-geodesic") {
        app.Service().SetActiveScene(app.Documents().ActiveScene());
        return app.Edit().Apply();
    }
    // F's radial control, begun as the key begins it: at wherever the pointer
    // stands, which is `--ui-shot-pointer` by now.
    if (panel == "edit-skin-radial") {
        ws.overlay_.BeginRadial(/*strength=*/false);
        return true;
    }
    const bool undo = panel == "edit-skin-undone";
    if (!undo && panel != "edit-skin-live")
        return false;
    edit::EditSession* session = app.Edit().Session();
    if (!session)
        return false;
    const wem::Model& model = session->Document().models[session->ModelIndex()];
    if (model.meshes.empty())
        return false;
    // This runs BETWEEN frames, and the active scene is whatever the last one
    // left set. Everything the live skin needs is found through the active
    // scene -- `FocusActor` most of all -- so it is named here rather than
    // assumed: without it the command writes the buffer, the overlay follows
    // it, and the model on screen does not move at all.
    app.Service().SetActiveScene(app.Documents().ActiveScene());
    if (!app.Playback().FocusActor())
        return false;

    // The same two bones `edit-skin-rigid` picks, found the same way.
    const std::span<const u32> counts = ws.overlay_.Frame().pointsPerBone;
    u32 best = wem::kInvalidNode;
    u32 most = 0;
    for (u32 n = 0; n < counts.size(); ++n) {
        if (counts[n] > most) {
            most = counts[n];
            best = n;
        }
    }
    u32 second = wem::kInvalidNode;
    u32 runnerUp = 0;
    for (u32 n = 0; n < counts.size(); ++n) {
        if (n != best && counts[n] > runnerUp) {
            runnerUp = counts[n];
            second = n;
        }
    }
    if (second == wem::kInvalidNode)
        return false;

    // The command, exactly as `edit-skin-rigid` runs it -- and now against a
    // model whose geosets are uploaded, so the live skin lands.
    session->SetPrimaryBone(second);
    std::vector<u32> all(model.meshes.front().vertexCount());
    for (u32 v = 0; v < all.size(); ++v)
        all[v] = v;
    ws.overlay_.SelectVertices(0, all);
    edit::SkinOpRequest request;
    request.op = edit::SkinOp::Rigid;
    request.bone = second;
    ws.overlay_.RunCommand(request);

    // And back: the undo, then the control's own state, so that everything
    // left in the picture -- the camera, the heat, the selection -- is the
    // control's and the weights are the only thing that could still differ.
    // `edit-skin-live` stops before the undo, in the same state otherwise: it
    // is how big the difference is when nothing takes the command back.
    if (undo)
        session->Undo();
    session->SkinPicks().Clear();
    if (best != wem::kInvalidNode)
        session->SetPrimaryBone(best);
    return true;
}

bool shots::SkinShots::Open(const ShotHost& host, std::string_view panel) {
    ViewerApp& app = host.app;
    SkinWorkspace& ws = SkinOf(host);
    if (!app.Edit().Enter())
        return false;
    app.Edit().SetWorkspace(Workspace::Skin);
    edit::EditSession* session = app.Edit().Session();
    if (!session)
        return false;
    const wem::Model& model = session->Document().models[session->ModelIndex()];
    edit::SkinViewOptions& view = session->SkinView();
    // The surface is a SAVED setting, so a shot would otherwise inherit
    // whatever the last session left in the ini. These shots are about the
    // weight picture over the shaded model, so they say so, exactly as
    // `edit-mesh-wire` says Wireframe.
    app.Views().Of(Workspace::Skin) = {};
    // The hook runs before the first frame, so the derived state is asked for
    // rather than waited on.
    ws.overlay_.RefreshForShot();

    // The bone that moves the most points is the one worth showing the heat of.
    const std::span<const u32> counts = ws.overlay_.Frame().pointsPerBone;
    u32 best = wem::kInvalidNode;
    u32 most = 0;
    for (u32 n = 0; n < counts.size(); ++n) {
        if (counts[n] > most) {
            most = counts[n];
            best = n;
        }
    }
    if (best != wem::kInvalidNode)
        session->SetPrimaryBone(best);

    // `edit-skin` shows the workspace as it OPENS, x-ray rig and all (§2.5).
    // The four view shots are about the weight picture, so they put the rig
    // away — a state the viewport menu reaches, and the only way the colours
    // can be judged on a rig of a hundred bones. `edit-skin-wheel` is the
    // workspace as it opens too, with the ring over it.
    if (panel != "edit-skin" && panel != "edit-skin-wheel") {
        view.depth = static_cast<u8>(edit::SkeletonDepth::Occlude);
        view.bones = false;
        // And they frame the model: a shot of a weight picture is no use at
        // whatever distance the file's own camera left the view at.
        ws.overlay_.FrameOnNextBuild();
    }

    if (panel == "edit-skin-assign" || panel == "edit-skin-generate") {
        // The ribbon collapses these groups at the shot's 1280 px, so the shot
        // holds the caret open: a group nothing can show is a group nothing
        // reviews.
        ui::HoldGroupOpen(i18n::tr(panel == "edit-skin-assign" ? "ribbon.group.skin.assign"
                                                               : "ribbon.group.skin.generate"));
        // With a selection, so the buttons are in their enabled state.
        if (!model.meshes.empty()) {
            std::vector<u32> all(model.meshes.front().vertexCount());
            for (u32 v = 0; v < all.size(); ++v)
                all[v] = v;
            ws.overlay_.SelectVertices(0, all);
        }
        return true;
    }
    if (panel == "edit-skin-posed" || panel == "edit-skin-rigid" ||
        panel == "edit-skin-undone") {
        // The pose strip on Animation, a third of the way into the first clip,
        // where a turret or an arm has moved off its rest (§11.1).
        const edit::TimelineClips clips =
            edit::ListTimelineClips(session->Document(), session->ModelIndex());
        if (clips.animations.empty())
            return true;
        edit::PoseStripState& pose = session->PoseStrip();
        edit::SetTestPose(pose, true);
        pose.rest = false;
        pose.clip = clips.animations.front();
        pose.ms = edit::ClipMs(session->Document().clips[pose.clip]) / 3;
        pose.playing = false;
        if (panel == "edit-skin-posed" || panel == "edit-skin-undone")
            return true;

        // And the edit, committed but NOT applied. The bone is the second
        // busiest, so the mesh has somewhere to move to.
        u32 second = wem::kInvalidNode;
        u32 runnerUp = 0;
        for (u32 n = 0; n < counts.size(); ++n) {
            if (n != best && counts[n] > runnerUp) {
                runnerUp = counts[n];
                second = n;
            }
        }
        if (second == wem::kInvalidNode || model.meshes.empty())
            return true;
        session->SetPrimaryBone(second);
        std::vector<u32> all(model.meshes.front().vertexCount());
        for (u32 v = 0; v < all.size(); ++v)
            all[v] = v;
        ws.overlay_.SelectVertices(0, all);
        edit::SkinOpRequest request;
        request.op = edit::SkinOp::Rigid;
        request.bone = second;
        ws.overlay_.RunCommand(request);
        return true;
    }
    if (panel == "edit-skin-handposed") {
        // A bone turned by hand, on top of the rest pose: the strip says Test
        // Pose, and nothing about it is in the document (§11.2).
        if (best == wem::kInvalidNode)
            return true;
        session->SetPrimaryBone(best);
        session->SkinTools().tool = edit::SkinTool::Pose;
        edit::SetTestPose(session->PoseStrip(), true);
        edit::SetDelta(session->PoseStrip().deltas,
                       {best, Quaternion::from_axis_angle(Vector3f{1, 0, 0}, 0.6f), {0, 0, 0}});
        return true;
    }
    if (panel == "edit-skin-classic" || panel == "edit-skin-written-classic") {
        // The Classic section needs something selected for its Pin and
        // Quantize, and a pose for its tolerance to have anything to measure
        // (§12.6).
        if (!model.meshes.empty()) {
            std::vector<u32> all(model.meshes.front().vertexCount());
            for (u32 v = 0; v < all.size(); ++v)
                all[v] = v;
            ws.overlay_.SelectVertices(0, all);
        }
        const edit::TimelineClips clips =
            edit::ListTimelineClips(session->Document(), session->ModelIndex());
        if (!clips.animations.empty()) {
            edit::PoseStripState& pose = session->PoseStrip();
            edit::SetTestPose(pose, true);
            pose.rest = false;
            pose.clip = clips.animations.front();
            pose.ms = edit::ClipMs(session->Document().clips[pose.clip]) / 3;
        }
        // And the second shot switches the file the whole view is OF. That is
        // one REBUILD (§12.6), and the harness settles at dt = 0, so Edit Mode's
        // auto-rebuild timer never reaches its delay: without this the two
        // shots are the same picture.
        // Only where the document carries the profile, as the menu and the
        // panel are gated (C28): a shot that showed a file no export could
        // write would be showing something the UI refuses.
        if (!session->Document().carries(wem::ProfileId::Wc3Classic))
            return true;
        session->SkinView().writtenAsClassic = panel == "edit-skin-written-classic";
        session->MarkWritten();
        return app.Edit().Apply();
    }
    if (panel == "edit-skin-envelope") {
        // The Envelopes tool up on the busiest bone: its capsule is drawn in
        // the scene with its four handles, and the panel holds its radii, its
        // falloff and the three presets (§8.2).
        if (best == wem::kInvalidNode)
            return true;
        session->SetPrimaryBone(best);
        session->SkinTools().tool = edit::SkinTool::Envelopes;
        // The capsule takes the workspace's own rig depth (§8.2), which the
        // Skin workspace opens x-ray. The rig itself stays off, as it does for
        // every other view shot: a hundred bones over the capsule is a shot of
        // the rig, not of the envelope.
        view.depth = static_cast<u8>(edit::SkeletonDepth::Always);
        return true;
    }
    if (panel == "edit-skin-brush" || panel == "edit-skin-radial") {
        // The Paint tool up, with a bone to paint: the Brush section is what
        // the shot is of, since the ring itself follows a pointer the harness
        // does not have (§7.1). `-radial` raises F's control after the settle.
        if (best != wem::kInvalidNode)
            session->SetPrimaryBone(best);
        session->SkinTools().tool = edit::SkinTool::Paint;
        return true;
    }
    if (panel == "edit-skin-influences") {
        view.view = static_cast<u32>(renderer::core::WeightViewMode::Influences);
        return true;
    }
    if (panel == "edit-skin-mech") {
        view.view = static_cast<u32>(renderer::core::WeightViewMode::Influences);
        view.mode = static_cast<u8>(edit::SkinPickMode::Island);
        return true;
    }
    if (panel == "edit-skin-rigidisland" || panel == "edit-skin-rigidisland-applied") {
        // Rigid per Island over the WHOLE model, in the Count view: every point
        // it wrote binds exactly one bone, so a correct run is a model with no
        // blend left anywhere (§8.3). Not applied, so what is drawn is the
        // live skin.
        view.view = static_cast<u32>(renderer::core::WeightViewMode::Count);
        ws.overlay_.SelectNone();
        // The run is the subject here, not the question it would ask first.
        ws.overlay_.SilenceAsksForShot();
        ws.overlay_.RigidPerIsland(false);
        // `-applied` rebuilds, which is the way to tell a geoset the live skin
        // REFUSED (its new bone is outside the spawned palette, §11.6) from a
        // generator that left a blend behind.
        if (panel == "edit-skin-rigidisland-applied")
            app.Edit().Apply();
        return true;
    }
    if (panel == "edit-skin-heat" || panel == "edit-skin-geodesic") {
        // Heat or Geodesic over the whole model, through the very task the menu
        // starts (§8.1): the harness waits for it, its end commits the entry,
        // and `EditAfterSettleForShot` applies -- so what is drawn is the
        // rebuilt model, not the part of the answer the live skin could send.
        view.view = static_cast<u32>(renderer::core::WeightViewMode::Influences);
        ws.overlay_.SelectNone();
        ws.overlay_.SilenceAsksForShot();
        ws.overlay_.Generate(panel == "edit-skin-heat" ? edit::SkinGenerator::Heat
                                                        : edit::SkinGenerator::Geodesic);
        return true;
    }
    if (panel == "edit-skin-ask") {
        // Heat asked for with nothing selected, on a model that has weights:
        // UX §9's question, which is the one thing this shot is of.
        ws.overlay_.SelectNone();
        ws.overlay_.Generate(edit::SkinGenerator::Heat);
        return true;
    }
    if (panel == "edit-skin-sd-group") {
        view.view = static_cast<u32>(renderer::core::WeightViewMode::Count);
        return true;
    }
    if (panel == "edit-skin-problems") {
        view.view = static_cast<u32>(renderer::core::WeightViewMode::Problems);
        const edit::SkinProblems& problems = ws.overlay_.Frame().problems;
        for (u32 k = 0; k < edit::kSkinProblemKinds; ++k) {
            if (problems.points[k] == 0)
                continue;
            ws.overlay_.SelectProblem(edit::SkinProblemBit(k));
            break;
        }
        return true;
    }

    if (panel.rfind("edit-skin-wheel", 0) == 0) {
        // The Skin wheel held open (UX §4). Which ring follows the tool and the
        // selection, as a right click's does: `-wheel` takes edit-skin's own
        // selection below, and the rest select nothing. `-bones` opens Bones
        // Here from the point under `--ui-shot-pointer`.
        if (panel == "edit-skin-wheel-paint")
            session->SkinTools().tool = edit::SkinTool::Paint;
        // `-view` opens View, whose list ends in the rig's rows.
        ws.wheel_.HoldOpenForShot(panel == "edit-skin-wheel-bones"  ? edit::SkinSubmenu::BonesHere
                                   : panel == "edit-skin-wheel-view" ? edit::SkinSubmenu::View
                                                                     : edit::SkinSubmenu::None);
        if (panel != "edit-skin-wheel")
            return true;
    }

    // `edit-skin` itself: the Bone view, with the points that bone moves most
    // selected, so the panel's table has rows and the view has dots.
    view.view = static_cast<u32>(renderer::core::WeightViewMode::Bone);
    if (best == wem::kInvalidNode)
        return true;
    for (u32 m = 0; m < model.meshes.size(); ++m) {
        const wem::Mesh& mesh = model.meshes[m];
        std::vector<u32> heavy;
        for (u32 v = 0; v < mesh.skin.vertexCount() && heavy.size() < 40; ++v)
            for (const wem::geom::Influence& influence : mesh.skin.forVertex(v))
                if (influence.bone == best && influence.weight > 0.5f) {
                    heavy.push_back(v);
                    break;
                }
        if (!heavy.empty()) {
            ws.overlay_.SelectVertices(m, std::move(heavy));
            break;
        }
    }
    return true;
}

std::pair<f32, f32> shots::SkinShots::PoseStripFit(const ShotHost& host) {
    return SkinOf(host).strip_.Fit();
}

namespace shots {

namespace {

// The shots this file takes, as scripts/ui-shots.ps1 runs them (shot_table.h).
constexpr ShotInstance kRows[] = {
    {.name = "edit-skin"},
    {.name = "edit-skin-influences"},
    {.name = "edit-skin-problems"},

    // Weights' and Generate's drop-downs, held open: at 1280 both groups fit
    // and there is nothing to hold, so these are taken at 1100, where they fold.
    {.name = "edit-skin-assign", .args = "--ui-shot-width 1100"},
    {.name = "edit-skin-generate", .args = "--ui-shot-width 1100"},
    {.name = "edit-skin-brush"},

    // The Paint tool's ring on the model, and F's radial control, at a point of
    // the robe measured on edit-skin-influences (the framed view) at 1280.
    {.id = "edit-skin-brush-hover", .name = "edit-skin-brush", .args = "--ui-shot-pointer 620 450"},
    {.name = "edit-skin-radial", .args = "--ui-shot-pointer 620 450"},
    {.name = "edit-skin-envelope"},
    {.name = "edit-skin-ask"},
    {.name = "edit-skin-heat"},
    {.name = "edit-skin-geodesic"},
    {.name = "edit-skin-rigidisland"},
    {.name = "edit-skin-rigidisland-applied"},
    {.name = "edit-skin-posed"},
    {.name = "edit-skin-handposed"},
    {.name = "edit-skin-rigid"},
    {.name = "edit-skin-live"},
    {.name = "edit-skin-undone"},

    // A rigid HD building; an SD character's Count view and Classic session; and
    // a model carrying Classic beside its HD set, viewed as itself and as the
    // classic file it writes.
    {.name = "edit-skin-mech", .model = "$SAMPLES/SimpleHousePainted.wem"},
    {.name = "edit-skin-sd-group", .model = "$CORPUS/MDL/Samurai/Samurai.mdx"},
    {.id = "edit-skin-classic-sd",
     .name = "edit-skin-classic",
     .model = "$CORPUS/MDL/Samurai/Samurai.mdx"},
    {.name = "edit-skin-classic", .model = "$SAMPLES/two_handed_obsidian_knight.wem"},
    {.name = "edit-skin-written-classic", .model = "$SAMPLES/two_handed_obsidian_knight.wem"},
    {.name = "edit-skin-wheel"},
    {.name = "edit-skin-wheel-empty"},
    {.name = "edit-skin-wheel-paint"},

    // Bones Here from the robe's point, as edit-skin-radial's.
    {.name = "edit-skin-wheel-bones", .args = "--ui-shot-pointer 620 450"},
    {.name = "edit-skin-wheel-view"},
};

} // namespace

const ShotScenario kSkinShots{"skin", kRows, &SkinShots::Open, &SkinShots::AfterSettle};

} // namespace shots

} // namespace whiteout::flakes
