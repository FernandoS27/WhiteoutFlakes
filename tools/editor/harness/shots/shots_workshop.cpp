// ViewerUI's shot scenarios for the Workshop workspace and its tools.

#include "harness/shots/shot_host.h"
#include "edit/anim_clip_read.h"
#include "harness/shots/shot_table.h"
#include "harness/shots/shots_workshop.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "documents/workshop_state.h"
#include "edit/anim_channels.h"
#include "edit/commands/command_registry.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/edit_units.h"
#include "edit/extent_edits.h"
#include "edit/fracture_draft.h"
#include "edit/mesh_stats.h"
#include "edit/node_filter.h"
#include "edit/pose_stage_edits.h"
#include "edit/track_set_edits.h"
#include "io/file_content_provider.h"
#include "localization.h"
#include "renderer/render_service.h"
#include "ui/workspaces/workshop/anim_layers/layer_strip.h"
#include "ui/workspaces/workshop/fracture/fracture_overlay.h"
#include "ui/workspaces/workshop/portrait/portrait_overlay.h"
#include "ui/workspaces/workshop/scene_merge/scene_merge_window.h"
#include "ui/workspaces/workshop/workshop_panel.h"
#include "ui/workspaces/workshop/workshop_workspace.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <thread>
#include <utility>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;

namespace {

WorkshopWorkspace& WorkshopOf(const shots::ShotHost& host) {
    return static_cast<WorkshopWorkspace&>(host.Module(Workspace::Workshop));
}

} // namespace

// The Workshop workspace. `edit-workshop` is the workspace as it opens, with no
// donor; `-self` takes the open model's own file as the donor, so every node
// matches by name and the preview is its own Stand; `-donor` takes the file
// `WDX_WORKSHOP_DONOR` names, as the picker would; `-transfer` is that with
// every animation brought over. `-storage-pick` arms the Storage Explorer's
// model pick; `-storage` reads the archive path `WDX_WORKSHOP_STORAGE_DONOR`
// names out of the scene's storage, as a double-click there would, and
// `-storage-transfer` brings every animation of it over.
// `-tracksets` is the Track Sets tool with a LowerBody set made of the legs,
// played by Walk (or the first animation) one above its default.
// `-stages` is Pose Stages with the rig's limb IK stages added, and `-reduce`
// Reduce Keys with its first reduction done.
// `-layers` is Anim Layers with Stand (or the first animation) as the main,
// Attack (or another) laid over it from a fifth of the way in and blended in
// and out, and a third animation mirrored, reversed, at double speed and
// played twice, paused at 40 %; `-layers-menu` holds that third bar's menu
// open, and `-layers-baked` bakes it all.
// `-rescale` is the Scene Rescaler at twice the size with its preview up, and
// `-rescaled` that applied. `-merge` is the Scene Merger with the model's own
// file (or `WDX_WORKSHOP_DONOR`'s) merged in and selected; `-merge-placed`
// stands that group beside the model, turned to face it, at half size.
// `-portrait` is the Portrait Maker as it opens, `-portrait-new` a new
// portrait camera on the subject, looked through, and `-portrait-unlit` that
// in the scene's own lighting. `-fracture` is the Fracture's draft of the
// model's largest breakable mesh at 16 pieces, `-fracture-exploded` that
// pulled half apart, `-fracture-static` with *Below a height…* armed and
// applied, `-fracture-blast` with the blast shown, `-fracture-simulate` the
// recording paused at 0.6 s, and `-fracture-made` that created and baked, seen
// in the Physics workspace. `-fracture-slices` is that mesh cut into bricks by
// five planes and pulled a little apart, `-fracture-slice-limb` one plane of
// a size of its own, picked, `-fracture-slice-skeleton` one across everything
// with the skeleton cut, `-fracture-collapse` the
// Collapse quick start with the start shown, the pieces shaded by their release,
// `-fracture-collapsed` that simulated and paused at 1.6 s,
// and `-fracture-filling` the filling in a new material laid out in one square.
// `-fracture-filling-cycle` creates that, opens it and removes it: no shot
// unless the material came with the fracture and went with it.
// The `-soft` ones are in shots_workshop_soft.cpp.
bool shots::WorkshopShots::Open(const ShotHost& host, std::string_view panel) {
    ViewerApp& app = host.app;
    WorkshopWorkspace& workshop = WorkshopOf(host);
    if (!app.Edit().Enter())
        return false;
    app.Edit().SetWorkspace(Workspace::Workshop);
    if (panel == "edit-workshop")
        return true;
    if (panel == "edit-workshop-rescale" || panel == "edit-workshop-rescaled") {
        WorkshopState& ws = app.Edit().Workshop();
        ws.tool = WorkshopState::Tool::SceneRescale;
        ws.rescaleFactor = 2.0f;
        ws.rescalePreview = panel == "edit-workshop-rescale";
        app.Edit().TouchWorkshop();
        return panel != "edit-workshop-rescaled" || app.Edit().RescaleScene(2.0f);
    }
    // The Extents tool on the model's second animation, its geosets' boxes
    // shown too; `-recomputed` after Recompute, when Undo lights if it
    // changed something; `-options` measuring another way: particles and
    // ribbons counted, a tenth of padding, the first mesh ignored and the
    // first animation left out of the model's box.
    if (panel == "edit-workshop-extents" || panel == "edit-workshop-extents-recomputed" ||
        panel == "edit-workshop-extents-options") {
        WorkshopState& ws = app.Edit().Workshop();
        ws.tool = WorkshopState::Tool::Extents;
        ws.extents.showGeosets = panel != "edit-workshop-extents-options";
        if (app.Playback().SequenceNames().size() > 1)
            app.Playback().SelectSequence(1);
        if (panel == "edit-workshop-extents-options") {
            edit::EditSession* session = app.Edit().Session();
            edit::ExtentOptions& options = edit::SessionExtentOptions(*session);
            options.particles = options.ribbons = true;
            options.padding = 10.0f;
            options.ignoredMeshes = {0};
            const std::vector<u32> clips =
                edit::ListTimelineClips(session->Document(), session->ModelIndex()).animations;
            if (!clips.empty())
                options.excludedClips = {clips.front()};
            ws.extents.openIgnored = true;
            ++ws.extents.serial;
        }
        if (panel == "edit-workshop-extents-recomputed") {
            app.Edit().RecomputeExtents();
            ws.extents.status.Done(app.Edit().Status());
        }
        return true;
    }
    if (panel == "edit-workshop-tools") {
        app.Edit().Workshop().tool = WorkshopState::Tool::SceneRescale;
        workshop.shotPopup_ = "##workshoptools";
        return true;
    }
    // Pose Stages after *Add IK from rig*, the first stage's form under the
    // list: no shot of a rig that names no arm or leg.
    if (panel == "edit-workshop-stages") {
        edit::EditSession* session = app.Edit().Session();
        if (!session)
            return false;
        app.Edit().Workshop().tool = WorkshopState::Tool::PoseStages;
        const u32 model = session->ModelIndex();
        session->Commit(edit::AddIkFromRig(session->Document(), model, i18n::tr("stages.goal"), i18n::tr("ik.pole_name")));
        return !session->Document().models[model].poseStages.empty();
    }
    // Reduce Keys as it opens: the panel starts the reduction itself, and the
    // shot's settle waits for the task.
    if (panel == "edit-workshop-reduce") {
        app.Edit().Workshop().tool = WorkshopState::Tool::ReduceKeys;
        return true;
    }
    // Reduce Bones the same way, its finding started by the panel.
    if (panel == "edit-workshop-reduce-bones") {
        app.Edit().Workshop().tool = WorkshopState::Tool::ReduceBones;
        return true;
    }
    if (panel.rfind("edit-workshop-soft", 0) == 0)
        return SoftBody(app, workshop, panel);
    if (panel.rfind("edit-workshop-fracture", 0) == 0) {
        WorkshopState& ws = app.Edit().Workshop();
        ws.tool = WorkshopState::Tool::Fracture;
        const edit::EditSession* session = app.Edit().Session();
        const ::whiteout::models::wem::Model& model = session->Document().models[session->ModelIndex()];
        u32 largest = ~0u;
        u32 most = 0;
        for (u32 m = 0; m < model.meshes.size(); ++m) {
            const u32 triangles = edit::TriangleCount(model.meshes[m]);
            if (triangles > most && ::whiteout::models::wem::geom::fracture::RefuseTarget(model, m) ==
                                        ::whiteout::models::wem::geom::fracture::Refusal::None) {
                most = triangles;
                largest = m;
            }
        }
        if (largest == ~0u)
            return false;
        // Ticked once first, so the settings are this session's.
        app.Edit().WaitFracture();
        edit::FractureSettings settings = ws.fracture.settings;
        settings.targets = {{largest, 16}};
        settings.name = model.meshes[largest].name;
        Vector3f low{0, 0, 0};
        Vector3f high{0, 0, 0};
        const bool sliced = panel.rfind("edit-workshop-fracture-slice", 0) == 0;
        if (sliced && !edit::TargetBox(session->Document(), session->ModelIndex(), settings, low, high))
            return false;
        if (panel == "edit-workshop-fracture-slices") {
            // Bricks: two planes up, two across, and one that leans.
            settings.method = 1;
            const auto add = [&](const Vector3f& normal, u32 count, f32 jitter, f32 tilt) {
                for (const edit::FracturePlane& plane :
                     edit::SpreadPlanes(low, high, normal, count, jitter, tilt, settings.seed))
                    settings.planes.push_back(plane);
            };
            add({0, 0, 1}, 2, 0.0f, 0.0f);
            add({1, 0, 0}, 2, 0.0f, 0.0f);
            add({0, 1, 0}, 1, 0.5f, 0.2f);
        }
        if (panel == "edit-workshop-fracture-slice-limb" || panel == "edit-workshop-fracture-slice-skeleton") {
            // One plane of a size of its own: two thirds of the way up, over
            // the mesh's one side and a third of its width, so it cuts what it
            // holds and no more. `-skeleton` crosses all of it, and the pieces
            // keep their skin.
            settings.method = 1;
            edit::FracturePlane plane = edit::PlaneAcross(low, high, Vector3f{0, 0, 1});
            plane.centre.z = low.z + 0.66f * (high.z - low.z);
            if (panel == "edit-workshop-fracture-slice-limb") {
                plane.along = Vector3f{0, 1, 0};
                plane.centre.y = low.y + 0.15f * (high.y - low.y);
                plane.width = 0.17f * (high.y - low.y);
                plane.height = 0.6f * (high.x - low.x);
            } else {
                settings.cutSkeleton = true;
            }
            settings.planes = {plane};
        }
        if (panel == "edit-workshop-fracture-collapse" || panel == "edit-workshop-fracture-collapsed") {
            // The Collapse quick start.
            settings.push = edit::FracturePush::None;
            settings.release = edit::FractureRelease::BottomUp;
            settings.over = 1.0f;
            settings.loosen = 0.2f;
        }
        if (panel == "edit-workshop-fracture-filling" || panel == "edit-workshop-fracture-filling-cycle") {
            settings.filling = 1;
            settings.fillingUvs = 1;
        }
        app.Edit().SetFractureSettings(settings);
        app.Edit().WaitFracture();
        if (panel == "edit-workshop-fracture-exploded")
            ws.fracture.exploded = 0.5f;
        // Pulled a little apart, so the flat cuts show.
        if (sliced)
            ws.fracture.exploded = panel == "edit-workshop-fracture-slices" ? 0.3f : 0.15f;
        // The one plane picked, with the gizmo that sizes it.
        if (panel == "edit-workshop-fracture-slice-limb") {
            ws.fracture.plane = 0;
            ws.fracture.planeTool = 2;
        }
        if (panel == "edit-workshop-fracture-static") {
            app.Edit().ApplyFractureRule(edit::StayRule::Below);
            app.Edit().WaitFracture();
        }
        ws.fracture.blastShown = panel == "edit-workshop-fracture-blast" || panel == "edit-workshop-fracture-collapse";
        if (panel == "edit-workshop-fracture-simulate" || panel == "edit-workshop-fracture-collapsed") {
            ws.fracture.simulate = true;
            app.Edit().WaitFractureRecording();
            ws.fracture.playing = false;
            ws.fracture.playhead = panel == "edit-workshop-fracture-collapsed" ? 1.6f : 0.6f;
            if (!ws.fracture.recording)
                return false;
        }
        if (panel == "edit-workshop-fracture-blast")
            FractureOverlay::FrameBlast(app);
        else
            FractureOverlay::FrameTargets(app);
        if (panel == "edit-workshop-fracture-filling-cycle") {
            // Create writes the filling's material with the fracture; opened,
            // the settings name it and the draft breaks into it again; Remove
            // takes both out.
            const auto slots = [&] { return session->Document().models[session->ModelIndex()].materialSlots.size(); };
            const std::size_t before = slots();
            ws.fracture.bake = false;
            app.Edit().CommitFracture();
            if (ws.fracture.madeRig == ~0u || slots() != before + 1 || ws.fracture.settings.filling != 0 ||
                !ws.fracture.settings.insideMade)
                return false;
            app.Edit().WaitFracture();
            if (!ws.fracture.draft || !ws.fracture.draft->result.ok() ||
                ws.fracture.draft->document.models[ws.fracture.draft->model].materialSlots.size() != before + 1)
                return false;
            app.Edit().RemoveFracture();
            if (slots() != before)
                return false;
            app.Edit().WaitFracture();
            return ws.fracture.draft && ws.fracture.draft->result.ok() && ws.fracture.settings.filling == 1;
        }
        if (panel == "edit-workshop-fracture-made") {
            app.Edit().CommitFracture();
            app.Edit().WaitFractureBake();
            if (ws.fracture.madeRig == ~0u)
                return false;
            app.Edit().SetWorkspace(Workspace::Physics);
            return true;
        }
        return ws.fracture.draft && ws.fracture.draft->result.ok();
    }
    if (panel.rfind("edit-workshop-portrait", 0) == 0) {
        WorkshopState& ws = app.Edit().Workshop();
        ws.tool = WorkshopState::Tool::Portrait;
        ws.portraitLighting = panel != "edit-workshop-portrait-unlit";
        if (panel != "edit-workshop-portrait")
            PortraitOverlay::NewCamera(app);
        // A second New Camera goes first, as the game's camera; `-other`
        // looks back through the one it displaced.
        if (panel == "edit-workshop-portrait-second" || panel == "edit-workshop-portrait-other") {
            const std::string first = ws.portraitCameraName;
            PortraitOverlay::NewCamera(app);
            if (panel == "edit-workshop-portrait-other")
                ws.portraitCameraName = first;
        }
        return true;
    }
    // The Merge Options window on the donor, at a tab: Objects with the first
    // node picked, Animations with the first use, Visibility, Summary.
    if (panel.rfind("edit-workshop-merge-options", 0) == 0) {
        WorkshopState& ws = app.Edit().Workshop();
        ws.tool = WorkshopState::Tool::SceneMerge;
        const char* named = std::getenv("WDX_WORKSHOP_DONOR");
        const std::filesystem::path donor =
            named && *named ? FsPathFromUtf8(named) : app.Documents().ActiveState().modelPath;
        if (!app.Edit().MergeSceneModel(donor, /*quick=*/false))
            return false;
        const std::string_view tail = panel.substr(std::string_view("edit-workshop-merge-options").size());
        // The donor's first particle system, for the emitter's solo preview.
        i32 emitter = -1;
        if (const edit::DonorModel& donor = ws.mergeOptions.donor; donor.ok()) {
            const ::whiteout::models::wem::NodeTree& tree = donor.document->models[donor.model].nodes;
            for (u32 n = 0; n < tree.size() && emitter < 0; ++n)
                if (edit::FamilyOf(tree.nodes[n].kind) == edit::NodeFamily::Particles)
                    emitter = static_cast<i32>(n);
        }
        if (tail == "-anims")
            workshop.sceneMergeWindow_.ShowForShot(SceneMergeWindow::Tab::Animations, 1);
        else if (tail == "-vis")
            workshop.sceneMergeWindow_.ShowForShot(SceneMergeWindow::Tab::Visibility, 1);
        else if (tail == "-summary")
            workshop.sceneMergeWindow_.ShowForShot(SceneMergeWindow::Tab::Summary, -1);
        else if (tail == "-mesh")
            workshop.sceneMergeWindow_.ShowForShot(SceneMergeWindow::Tab::Objects, 0, /*mesh=*/true);
        else if (tail == "-emitter" && emitter >= 0)
            workshop.sceneMergeWindow_.ShowForShot(SceneMergeWindow::Tab::Objects, emitter);
        else if (tail.empty())
            workshop.sceneMergeWindow_.ShowForShot(SceneMergeWindow::Tab::Objects, 1);
        else
            return false;
        return true;
    }
    if (panel == "edit-workshop-merge" || panel == "edit-workshop-merge-placed") {
        WorkshopState& ws = app.Edit().Workshop();
        ws.tool = WorkshopState::Tool::SceneMerge;
        const char* named = std::getenv("WDX_WORKSHOP_DONOR");
        const std::filesystem::path donor =
            named && *named ? FsPathFromUtf8(named) : app.Documents().ActiveState().modelPath;
        // Quick: merged at once on the window's defaults.
        if (!app.Edit().MergeSceneModel(donor, /*quick=*/true))
            return false;
        if (panel == "edit-workshop-merge")
            return true;
        const edit::EditSession* session = app.Edit().Session();
        const edit::SceneGroup group = edit::FindGroup(session->Document().models[session->ModelIndex()], ws.group);
        if (group.root == ::whiteout::models::wem::kInvalidNode)
            return false;
        const Vector3f origin = edit::GroupOrigin(session->Document().models[session->ModelIndex()].nodes, group.root);
        return app.Edit().PlaceSceneGroup(edit::PlacementAbout(
            origin, Vector3f{edit::EditSize(session->Document(), 120.0f), 0, 0},
            Quaternion::from_axis_angle(Vector3f{0, 0, 1}, 3.14159265f), 0.5f));
    }
    if (panel == "edit-workshop-tracksets") {
        edit::EditSession* session = app.Edit().Session();
        if (!session)
            return false;
        app.Edit().Workshop().tool = WorkshopState::Tool::TrackSets;
        wem::Document& document = session->Document();
        const u32 model = session->ModelIndex();
        const edit::TrackSetState before = edit::CaptureTrackSets(document, model);
        const u32 set = edit::AddTrackSet(document, model, "LowerBody");
        std::vector<wem::AnimChannel> appended;
        u32 first = wem::kInvalidNode;
        const wem::NodeTree& tree = document.models[model].nodes;
        for (u32 n = 0; n < tree.size(); ++n) {
            std::string name = tree.nodes[n].name;
            for (char& c : name)
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (tree.nodes[n].removed || (name.find("leg") == std::string::npos &&
                                          name.find("foot") == std::string::npos &&
                                          name.find("thigh") == std::string::npos))
                continue;
            first = std::min(first, n);
            std::vector<edit::TrackRow> rows = edit::NodeTracks(document, model, n);
            std::erase_if(rows, [](const edit::TrackRow& row) { return row.channel == edit::kNoChannel; });
            for (wem::AnimChannel& made : edit::SetTrackSetRows(document, model, set, rows, true))
                appended.push_back(std::move(made));
        }
        u32 walk = wem::kInvalidIndex;
        for (u32 c = 0; c < document.clips.size(); ++c) {
            if (document.clips[c].model != model)
                continue;
            const bool named = document.clips[c].name.rfind("Walk", 0) == 0;
            if (walk == wem::kInvalidIndex || named)
                walk = c;
            if (named)
                break;
        }
        if (walk != wem::kInvalidIndex)
            edit::SetClipTrackSet(document, model, walk, set, true, edit::ClipDefaultPriority(document, walk) + 1);
        session->Commit(edit::FinishTrackSets(document, model, before, std::move(appended)));
        if (first != wem::kInvalidNode)
            session->Selection().Set(first);
        return true;
    }
    if (panel == "edit-workshop-layers" || panel == "edit-workshop-layers-menu" ||
        panel == "edit-workshop-layers-baked") {
        edit::EditSession* session = app.Edit().Session();
        if (!session)
            return false;
        const wem::Document& document = session->Document();
        const u32 model = session->ModelIndex();
        const std::vector<u32> clips = edit::ListTimelineClips(document, model).animations;
        if (clips.size() < 2)
            return false;
        const auto named = [&](const char* prefix, u32 other) {
            for (const u32 c : clips)
                if (c != other && document.clips[c].name.rfind(prefix, 0) == 0)
                    return c;
            return clips[0] != other ? clips[0] : clips[1];
        };
        WorkshopState& ws = app.Edit().Workshop();
        ws.tool = WorkshopState::Tool::AnimLayers;
        ws.layering = {};
        ws.layering.main = edit::NewLayer(document, named("Stand", wem::kInvalidIndex));
        const u32 length = edit::ClipMs(document.clips[ws.layering.main.clip]);
        edit::AnimLayer attack = edit::NewLayer(document, named("Attack", ws.layering.main.clip));
        attack.bar.startMs = static_cast<i32>(length / 5);
        attack.bar.repeat = false;
        attack.bar.lengthMs = length / 2;
        attack.bar.blendInMs = length / 10;
        attack.bar.blendOutMs = length / 8;
        ws.layering.layers.push_back(std::move(attack));
        u32 third = wem::kInvalidIndex;
        for (const u32 c : clips)
            if (c != ws.layering.main.clip && c != ws.layering.layers[0].clip)
                third = c;
        if (third != wem::kInvalidIndex) {
            edit::AnimLayer other = edit::NewLayer(document, third);
            other.bar.startMs = static_cast<i32>(length / 3);
            other.bar.scale = 0.5f;
            other.bar.reversed = true;
            other.bar.mirrored = true;
            other.bar.repeat = true;
            other.bar.lengthMs = edit::ClipMs(document.clips[third]);
            edit::SetWeightKeys(other.weight, {{0, 0.4f}}, edit::WeightCurve::Linear);
            ws.layering.layers.push_back(std::move(other));
        }
        ws.layersSelected = 0;
        ws.layersName = ws.layering.main.name + " " + i18n::tr("layers.suffix");
        ws.layersMs = length * 2 / 5;
        ws.layersPinnedMs = ~0u;
        app.Playback().SetPaused(true);
        if (panel == "edit-workshop-layers-menu")
            workshop.layerStrip_.OpenMenuForShot(1 + static_cast<i32>(ws.layering.layers.size()));
        return panel != "edit-workshop-layers-baked" || app.Edit().BakeWorkshopLayers();
    }
    if (panel == "edit-workshop-storage-pick") {
        WorkshopPanel::PickDonorFromStorage(app);
        return true;
    }
    if (panel == "edit-workshop-storage" || panel == "edit-workshop-storage-transfer") {
        // What a double-click in the explorer hands over, through the scene's
        // own storage: the provider is borrowed, not owned.
        const char* named = std::getenv("WDX_WORKSHOP_STORAGE_DONOR");
        io::IContentProvider* provider = app.Service().Scene().ActiveContentProvider();
        if (!named || !*named || !provider)
            return false;
        // `WDX_WORKSHOP_STORAGE_GAME` (sc2, d3): another game's storage, open
        // beside the scene's as the explorer opens it.
        const std::string game = std::getenv("WDX_WORKSHOP_STORAGE_GAME") ? std::getenv("WDX_WORKSHOP_STORAGE_GAME") : "";
        std::shared_ptr<io::IContentProvider> from(std::shared_ptr<void>{}, provider);
        if (game == "sc2" || game == "d3") {
            auto own = std::make_shared<io::FileContentProvider>();
            own->SetGame(game == "sc2" ? ProductId::Sc2 : ProductId::D3);
            from = own;
        }
        if (!app.Edit().PickWorkshopDonorFromStorage(named, from))
            return false;
        if (panel != "edit-workshop-storage-transfer")
            return true;
        // `WDX_WORKSHOP_REPLACE` / `WDX_WORKSHOP_UNION`: that mode instead of Add;
        // `WDX_WORKSHOP_TWICE`: the transfer run a second time over the first.
        if (std::getenv("WDX_WORKSHOP_REPLACE"))
            app.Edit().Workshop().options.mode = edit::TransferMode::Replace;
        else if (std::getenv("WDX_WORKSHOP_UNION"))
            app.Edit().Workshop().options.mode = edit::TransferMode::Union;
        if (std::getenv("WDX_WORKSHOP_TWICE")) {
            if (!app.Edit().RunWorkshopTransfer())
                return false;
            while (app.Tasks().Busy()) {
                app.Tasks().Pump();
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
        }
        return app.Edit().RunWorkshopTransfer();
    }
    std::filesystem::path donor;
    if (panel == "edit-workshop-self") {
        donor = app.Documents().ActiveState().modelPath;
    } else if (panel == "edit-workshop-donor" || panel == "edit-workshop-transfer") {
        const char* named = std::getenv("WDX_WORKSHOP_DONOR");
        if (!named || !*named)
            return false;
        donor = FsPathFromUtf8(named);
    } else {
        return false;
    }
    if (!app.Edit().PickWorkshopDonor(donor))
        return false;
    return panel != "edit-workshop-transfer" || app.Edit().RunWorkshopTransfer();
}

// The half after the model is on the GPU: Soft Body's waits.
bool shots::WorkshopShots::AfterSettle(const ShotHost& host, std::string_view panel) {
    // Soft Body's view of Simulate (`WDX_SOFT_SIMULATE`): the recording
    // finished, its soft pass with it, and the playhead at `WDX_SOFT_MS`.
    if (panel == "edit-workshop-soft-fx" && std::getenv("WDX_SOFT_SIMULATE") != nullptr) {
        EditService& editor = host.app.Edit();
        editor.WaitSimulateForShot();
        if (const char* ms = std::getenv("WDX_SOFT_MS"))
            editor.SeekSimulate(static_cast<i32>(std::strtol(ms, nullptr, 10)));
        return true;
    }
    // The Soft Body tool's run over its clip is found on a worker: the frame
    // shot is one that has it.
    if (panel.rfind("edit-workshop-soft", 0) == 0) {
        // *Make the lumps real bones* bakes first, on the worker.
        if (const char* bones = std::getenv("WDX_SOFT_BONES"); bones != nullptr && *bones != 0)
            host.app.Edit().WaitBakeForShot();
        host.app.Edit().WaitSoftToolForShot();
        return true;
    }
    return false;
}

namespace shots {

namespace {

// The shots this file takes, as scripts/ui-shots.ps1 runs them (shot_table.h).
constexpr ShotInstance kRows[] = {
    {.name = "edit-workshop"},
    {.name = "edit-workshop-tracksets"},

    // The scene tools: the rescale previewed and applied, a merged group
    // selected under its gizmo, and that group placed beside the model.
    {.name = "edit-workshop-rescale"},
    {.name = "edit-workshop-rescaled"},
    {.name = "edit-workshop-extents"},
    {.name = "edit-workshop-extents-recomputed"},
    {.name = "edit-workshop-extents-options"},
    {.name = "edit-workshop-merge"},
    {.name = "edit-workshop-merge-placed"},

    // The Merge Options window on each tab.
    {.name = "edit-workshop-merge-options"},
    {.name = "edit-workshop-merge-options-anims"},
    {.name = "edit-workshop-merge-options-vis"},
    {.name = "edit-workshop-merge-options-summary"},
    {.name = "edit-workshop-merge-options-emitter",
     .env = "WDX_WORKSHOP_DONOR=$CORPUS/Conversions/raven.mdx"},
    {.name = "edit-workshop-merge-options-mesh"},

    // The Portrait Maker's viewfinder, through the model's camera and a new one.
    {.name = "edit-workshop-portrait"},
    {.name = "edit-workshop-portrait-new"},
    {.name = "edit-workshop-portrait-unlit"},
    {.name = "edit-workshop-portrait-second"},
    {.name = "edit-workshop-portrait-other"},

    // The Fracture's draft of the largest breakable mesh, and that pulled apart.
    {.name = "edit-workshop-fracture"},
    {.name = "edit-workshop-fracture-exploded"},
    {.name = "edit-workshop-fracture-static"},
    {.name = "edit-workshop-fracture-blast"},
    {.name = "edit-workshop-fracture-simulate"},
    {.name = "edit-workshop-fracture-made"},

    // The next round: bricks cut along planes, a collapse's release order, and
    // the filling in a material of its own packed into one square.
    {.name = "edit-workshop-fracture-slices"},
    {.name = "edit-workshop-fracture-collapse"},
    {.name = "edit-workshop-fracture-collapsed"},
    {.name = "edit-workshop-fracture-filling"},
    {.name = "edit-workshop-fracture-filling-cycle"},

    // Planes placed one by one: a plane of a size of its own, picked, with the
    // gizmo that sizes it; and one across everything with the skeleton cut.
    {.name = "edit-workshop-fracture-slice-limb"},
    {.name = "edit-workshop-fracture-slice-skeleton"},
    {.name = "edit-workshop-tools"},

    // Animation transfer: a donor from disk, from the model's own file, and read
    // out of a storage -- the scene's own, and StarCraft II's and Diablo III's
    // beside it.
    {.name = "edit-workshop-self"},
    {.name = "edit-workshop-donor", .env = "WDX_WORKSHOP_DONOR=$CORPUS/Conversions/monk.mdx"},
    {.name = "edit-workshop-transfer", .env = "WDX_WORKSHOP_DONOR=$CORPUS/Conversions/monk.mdx"},

    // The storage rows read the installed games.
    {.name = "edit-workshop-storage-pick"},
    {.name = "edit-workshop-storage",
     .env = "WDX_WORKSHOP_STORAGE_DONOR=Units\\Human\\Footman\\Footman.mdx"},
    {.id = "edit-workshop-storage-sc2",
     .name = "edit-workshop-storage",
     .env = "WDX_WORKSHOP_STORAGE_DONOR=Assets\\Units\\Terran\\Marine\\Marine.m3\n"
            "WDX_WORKSHOP_STORAGE_GAME=sc2"},
    {.id = "edit-workshop-storage-d3",
     .name = "edit-workshop-storage",
     .env = "WDX_WORKSHOP_STORAGE_DONOR=Base/Actor/Barbarian_Male.acr\n"
            "WDX_WORKSHOP_STORAGE_GAME=d3"},

    // The footman's transfer as Add, Replace and Union, and run a second time
    // over the first.
    {.name = "edit-workshop-storage-transfer",
     .env = "WDX_WORKSHOP_STORAGE_DONOR=Units\\Human\\Footman\\Footman.mdx"},
    {.id = "edit-workshop-storage-transfer-replace",
     .name = "edit-workshop-storage-transfer",
     .env = "WDX_WORKSHOP_REPLACE=1\n"
            "WDX_WORKSHOP_STORAGE_DONOR=Units\\Human\\Footman\\Footman.mdx"},
    {.id = "edit-workshop-storage-transfer-union",
     .name = "edit-workshop-storage-transfer",
     .env = "WDX_WORKSHOP_STORAGE_DONOR=Units\\Human\\Footman\\Footman.mdx\nWDX_WORKSHOP_UNION=1"},
    {.id = "edit-workshop-storage-transfer-twice",
     .name = "edit-workshop-storage-transfer",
     .env = "WDX_WORKSHOP_STORAGE_DONOR=Units\\Human\\Footman\\Footman.mdx\nWDX_WORKSHOP_TWICE=1"},

    // The guide's tools, at 1280.
    {.name = "edit-workshop-stages"},
    {.name = "edit-workshop-reduce"},
    {.name = "edit-workshop-reduce-bones"},
    {.name = "edit-workshop-layers"},
    {.name = "edit-workshop-layers-menu"},
    {.name = "edit-workshop-layers-baked"},

    // Soft Body on the water elemental (EDIT_MODE_SOFTBODY_PLAN.md): its biggest
    // mesh made soft and shown each way, the region named three ways, and the
    // tool on the sample that comes with its bodies made.
    {.name = "edit-workshop-soft", .model = "$SAMPLES/WaterElementalDE.wem"},
    {.name = "edit-workshop-soft-choose", .model = "$SAMPLES/WaterElementalDE.wem"},
    {.name = "edit-workshop-soft-none", .model = "$SAMPLES/WaterElementalDE.wem"},
    {.name = "edit-workshop-soft-rest", .model = "$SAMPLES/WaterElementalDE.wem"},
    {.name = "edit-workshop-soft-lanes", .model = "$SAMPLES/WaterElementalDE.wem"},
    {.name = "edit-workshop-soft-inside", .model = "$SAMPLES/WaterElementalDE.wem"},
    {.id = "edit-workshop-soft-region-model",
     .name = "edit-workshop-soft",
     .model = "$SAMPLES/WaterElementalDE.wem",
     .env = "WDX_SOFT_REGION=model"},
    {.id = "edit-workshop-soft-region-material",
     .name = "edit-workshop-soft-choose",
     .model = "$SAMPLES/WaterElementalDE.wem",
     .env = "WDX_SOFT_REGION=material:material_1"},
    {.id = "edit-workshop-soft-region-mesh",
     .name = "edit-workshop-soft-choose",
     .model = "$SAMPLES/WaterElementalDE.wem",
     .env = "WDX_SOFT_REGION=mesh:0,1"},

    // Paint softness armed (WDX_SOFT_BRUSH: subtract to 0, full strength, 40 px)
    // and a stroke let go across the arm, measured on edit-workshop-soft at 1280.
    {.id = "edit-workshop-soft-brush",
     .name = "edit-workshop-soft",
     .args = "--ui-shot-drag 480 420 640 440 --ui-shot-drop",
     .model = "$SAMPLES/WaterElementalDE.wem",
     .env = "WDX_SOFT_BRUSH=subtract,0,1,40"},
    {.name = "edit-workshop-soft-open",
     .model = "$SAMPLES/WaterElementalSoftBodyFinal.wem",
     .env = "WDX_SOFT_CLIP=Stand 1\nWDX_SOFT_MS=600"},
    {.id = "edit-workshop-soft-open-kick",
     .name = "edit-workshop-soft-open",
     .model = "$SAMPLES/WaterElementalSoftBodyFinal.wem",
     .env = "WDX_SOFT_CLIP=Stand 1\nWDX_SOFT_KICK=1\nWDX_SOFT_MS=600"},

    // The effects, run through the commands as the server runs them, and each
    // of WDX_SOFT_*'s views of them: Show's bits (lumps and the goal), Add
    // effect open, a bulge placed on the +X side, a kick, a bake, the lumps made
    // bones, and the clip in Animations, Preview and Simulate.
    {.name = "edit-workshop-soft-fx",
     .model = "$SAMPLES/WaterElementalDE.wem",
     .env = "WDX_SOFT_CLIP=Stand 1\n"
            "WDX_SOFT_MS=600\n"
            "WDX_SOFT_RUN=soft_quick_start {\"start\":\"water_elemental\"}"},
    {.id = "edit-workshop-soft-fx-show",
     .name = "edit-workshop-soft-fx",
     .model = "$SAMPLES/WaterElementalDE.wem",
     .env = "WDX_SOFT_CLIP=Stand 1\n"
            "WDX_SOFT_MS=600\n"
            "WDX_SOFT_RUN=soft_quick_start {\"start\":\"water_elemental\"}\n"
            "WDX_SOFT_SHOW=17"},
    {.id = "edit-workshop-soft-fx-add",
     .name = "edit-workshop-soft-fx",
     .model = "$SAMPLES/WaterElementalDE.wem",
     .env = "WDX_SOFT_ADD=1\nWDX_SOFT_RUN=soft_quick_start {\"start\":\"water_elemental\"}"},
    {.id = "edit-workshop-soft-fx-place",
     .name = "edit-workshop-soft-fx",
     .model = "$SAMPLES/WaterElementalDE.wem",
     .env = "WDX_SOFT_CLIP=Stand 1\n"
            "WDX_SOFT_MS=600\n"
            "WDX_SOFT_PLACE=1,0,0\n"
            "WDX_SOFT_RUN=soft_effect_add {\"kind\":\"bulge\"}"},
    {.id = "edit-workshop-soft-fx-kick",
     .name = "edit-workshop-soft-fx",
     .model = "$SAMPLES/WaterElementalDE.wem",
     .env = "WDX_SOFT_CLIP=Stand 1\n"
            "WDX_SOFT_KICK=1\n"
            "WDX_SOFT_MS=600\n"
            "WDX_SOFT_RUN=soft_quick_start {\"start\":\"jelly_belly\"};;soft_kick {\"add\":true}"},
    {.id = "edit-workshop-soft-fx-bake",
     .name = "edit-workshop-soft-fx",
     .model = "$SAMPLES/WaterElementalDE.wem",
     .env = "WDX_SOFT_BAKE=1\n"
            "WDX_SOFT_CLIP=Stand 1\n"
            "WDX_SOFT_MS=600\n"
            "WDX_SOFT_RUN=soft_quick_start {\"start\":\"water_elemental\"}"},
    {.id = "edit-workshop-soft-fx-bones",
     .name = "edit-workshop-soft-fx",
     .model = "$SAMPLES/WaterElementalDE.wem",
     .env = "WDX_SOFT_BONES=1\n"
            "WDX_SOFT_CLIP=Stand 1\n"
            "WDX_SOFT_MS=600\n"
            "WDX_SOFT_RUN=soft_quick_start {\"start\":\"water_elemental\"}"},
    {.id = "edit-workshop-soft-fx-animations",
     .name = "edit-workshop-soft-fx",
     .model = "$SAMPLES/WaterElementalDE.wem",
     .env = "WDX_SOFT_ANIMATIONS=1\n"
            "WDX_SOFT_CLIP=Stand 1\n"
            "WDX_SOFT_MS=600\n"
            "WDX_SOFT_RUN=soft_quick_start {\"start\":\"water_elemental\"}"},
    {.id = "edit-workshop-soft-fx-preview",
     .name = "edit-workshop-soft-fx",
     .model = "$SAMPLES/WaterElementalDE.wem",
     .env = "WDX_SOFT_CLIP=Stand 1\n"
            "WDX_SOFT_PREVIEW=1\n"
            "WDX_SOFT_RUN=soft_quick_start {\"start\":\"water_elemental\"}"},
    {.id = "edit-workshop-soft-fx-simulate",
     .name = "edit-workshop-soft-fx",
     .model = "$SAMPLES/WaterElementalDE.wem",
     .env = "WDX_SOFT_CLIP=Stand 1\n"
            "WDX_SOFT_MS=600\n"
            "WDX_SOFT_RUN=soft_quick_start {\"start\":\"water_elemental\"}\n"
            "WDX_SOFT_SIMULATE=1"},
};

} // namespace

const ShotScenario kWorkshopShots{"workshop", kRows, &WorkshopShots::Open, &WorkshopShots::AfterSettle};

} // namespace shots

} // namespace whiteout::flakes
