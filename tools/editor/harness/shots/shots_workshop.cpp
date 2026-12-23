// ViewerUI's shot scenarios for the Workshop workspace and its tools.

#include "harness/shots/shot_host.h"
#include "edit/anim_clip_read.h"
#include "harness/shots/shot_table.h"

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
#include "edit/soft_edits.h"
#include "edit/soft_state.h"
#include "edit/track_set_edits.h"
#include "io/file_content_provider.h"
#include "localization.h"
#include "renderer/render_service.h"
#include "ui/workspaces/workshop/anim_layers/layer_strip.h"
#include "ui/workspaces/workshop/fracture/fracture_overlay.h"
#include "ui/workspaces/workshop/portrait/portrait_overlay.h"
#include "ui/workspaces/workshop/scene_merge/scene_merge_window.h"
#include "ui/workspaces/workshop/soft_body/soft_overlay.h"
#include "ui/workspaces/workshop/workshop_panel.h"
#include "ui/workspaces/workshop/workshop_workspace.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <limits>
#include <thread>
#include <utility>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;

namespace shots {

/// What WorkshopWorkspace names a friend.
struct WorkshopShots {
    static bool Open(const ShotHost& host, std::string_view panel);
    static bool AfterSettle(const ShotHost& host, std::string_view panel);
};

} // namespace shots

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
// `-soft-choose` is Soft Body with *Choose points* armed and a region chosen:
// the one `WDX_SOFT_REGION` names as the census's list writes it (`mesh:0,3`,
// `material:skin,shell` or `model`), else the mesh of the most triangles.
// `-soft` is that made a soft body, `-soft-lanes` its points by the bones they
// ride, `-soft-inside` the parts it keeps clear of. `-soft-rest` is the body
// with nothing shown and `-soft-none` the same view with no body made: the two
// are the same picture while the lumps are at rest. `-soft-fx` is the body with
// the commands `WDX_SOFT_RUN` lists run on it (`name {json}`, `;;` apart), its
// first effect picked, shown in the animation `WDX_SOFT_CLIP` names at
// `WDX_SOFT_MS`, with `WDX_SOFT_SHOW`'s bits of *Show*. `WDX_SOFT_PLACE`, an
// `x,y,z`, puts that effect's place on the body's face farthest that way.
// `WDX_SOFT_KICK` picks the body's first kick, so the panel shows it.
// `WDX_SOFT_ADD` opens the panel's *Add effect* menu, as the ribbon's button does.
// `WDX_SOFT_BAKE` bakes that animation first, and `WDX_SOFT_ANIMATIONS` then
// shows it in the Animations workspace, where a baked clip draws through its
// lumps' tracks: the same frame as the tool's own. `WDX_SOFT_PREVIEW` shows
// it in Preview, where the model plays by itself. `WDX_SOFT_SIMULATE` shows
// it in Physics ▸ Simulate, whose strip has the *Soft bodies* rows.
// `WDX_SOFT_BONES` confirms *Make the lumps real bones* last. `-soft-open` is
// the tool on the document as its file came, no body made here: it takes
// `WDX_SOFT_CLIP`, `WDX_SOFT_MS` and `WDX_SOFT_KICK` alone.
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
    if (panel.rfind("edit-workshop-soft", 0) == 0) {
        namespace wem = ::whiteout::models::wem;
        WorkshopState& ws = app.Edit().Workshop();
        ws.tool = WorkshopState::Tool::SoftBody;
        edit::EditSession* session = app.Edit().Session();
        const wem::Model& model = session->Document().models[session->ModelIndex()];
        if (panel == "edit-workshop-soft-open") {
            if (const char* clip = std::getenv("WDX_SOFT_CLIP"))
                for (const u32 c : edit::SoftClips(session->Document(), session->ModelIndex()))
                    if (session->Document().clips[c].name == clip)
                        ws.soft.clip = c;
            if (const char* ms = std::getenv("WDX_SOFT_MS"))
                ws.soft.ms = static_cast<u32>(std::strtoul(ms, nullptr, 10));
            // A kick is of a picked body: the first, as the tool opens on.
            if (std::getenv("WDX_SOFT_KICK") != nullptr && !model.physics.soft.empty()) {
                const wem::SoftBody& body = model.physics.soft.front();
                if (const std::vector<edit::SoftKick> kicks = edit::SoftKicksOf(body); !kicks.empty()) {
                    ws.soft.body = body.id;
                    ws.soft.kick = kicks.front().id;
                }
            }
            return true;
        }
        const char* named = std::getenv("WDX_SOFT_REGION");
        const std::string_view asked = named ? named : "";
        // A comma list after the colon.
        const auto listed = [&](std::string_view prefix) {
            std::vector<std::string> items;
            if (asked.rfind(prefix, 0) != 0)
                return items;
            std::string_view rest = asked.substr(prefix.size());
            while (!rest.empty()) {
                const std::size_t comma = rest.find(',');
                items.emplace_back(rest.substr(0, comma));
                rest = comma == std::string_view::npos ? std::string_view() : rest.substr(comma + 1);
            }
            return items;
        };
        if (asked == "model") {
            workshop.softOverlay_.ChooseModel(*session);
        } else if (const std::vector<std::string> slots = listed("material:"); !slots.empty()) {
            std::vector<u32> picked;
            for (u32 s = 0; s < model.materialSlots.size(); ++s)
                if (std::find(slots.begin(), slots.end(), model.materialSlots[s]) != slots.end())
                    picked.push_back(s);
            workshop.softOverlay_.ChooseMaterials(*session, picked, false);
        } else {
            std::vector<u32> meshes;
            for (const std::string& item : listed("mesh:"))
                meshes.push_back(static_cast<u32>(std::strtoul(item.c_str(), nullptr, 10)));
            if (meshes.empty()) {
                u32 most = 0;
                for (u32 m = 0; m < model.meshes.size(); ++m)
                    if (const u32 triangles = edit::TriangleCount(model.meshes[m]); triangles > most) {
                        most = triangles;
                        meshes = {m};
                    }
            }
            workshop.softOverlay_.ChooseMeshes(*session, meshes, false);
        }
        const std::vector<wem::SoftMeshPoints> region = workshop.softOverlay_.Chosen(*session);
        if (region.empty())
            return false;
        workshop.softOverlay_.FrameRegion();
        if (panel == "edit-workshop-soft-choose") {
            ws.soft.choosing = true;
            return true;
        }
        if (panel == "edit-workshop-soft-none") {
            workshop.softOverlay_.Command(*session, edit::ElementCommand::None);
            return true;
        }
        if (edit::CanMakeSoft(session->Document(), session->ModelIndex(), region) != nullptr)
            return false;
        edit::SoftMakeOptions options;
        options.detail = edit::ProposedSoftDetail(
            wem::CountSoftRegion(model, region, edit::SoftTargetOf(session->Profile()).cap));
        options.insideFound = true;
        u32 made = 0;
        if (!session->Commit(edit::MakeSoft(session->Document(), session->ModelIndex(), session->Profile(), region,
                                            options, &made)))
            return false;
        workshop.softOverlay_.Command(*session, edit::ElementCommand::None);
        ws.soft.body = made;
        using Show = WorkshopState::Soft;
        ws.soft.show = panel == "edit-workshop-soft-rest"     ? 0
                       : panel == "edit-workshop-soft-lanes"  ? Show::Lumps | Show::Lanes
                       : panel == "edit-workshop-soft-inside" ? Show::Lumps | Show::Softness | Show::Inside
                                                              : Show::Lumps | Show::Softness;
        // *Paint softness* armed for a --ui-shot-drag over the body
        // (`WDX_SOFT_BRUSH`: a mode or `as-is`, then a value, a strength and
        // a radius).
        if (const char* brush = std::getenv("WDX_SOFT_BRUSH"); brush != nullptr && *brush != 0) {
            edit::SoftState& st = session->State<edit::SoftState>();
            const std::string_view said = brush;
            const std::string_view mode = said.substr(0, said.find(','));
            st.brushMode = mode == "subtract" ? edit::SoftBrushMode::Subtract
                           : mode == "set"    ? edit::SoftBrushMode::Set
                           : mode == "smooth" ? edit::SoftBrushMode::Smooth
                           : mode == "add"    ? edit::SoftBrushMode::Add
                                              : st.brushMode;
            f32* const fields[] = {&st.brushValue, &st.brushStrength, &st.brushPixels};
            const char* at = std::strchr(brush, ',');
            for (f32* field : fields) {
                if (at == nullptr)
                    break;
                char* next = nullptr;
                const f32 read = std::strtof(at + 1, &next);
                if (next != at + 1)
                    *field = read;
                at = std::strchr(at + 1, ',');
            }
            ws.soft.painting = true;
        }
        if (panel != "edit-workshop-soft-fx")
            return true;
        // The whole body in view, with room for what the effects add to it.
        workshop.softOverlay_.FrameRegion(0.15f);
        const char* run = std::getenv("WDX_SOFT_RUN");
        std::string_view rest = run ? run : "";
        while (!rest.empty()) {
            const std::size_t cut = rest.find(";;");
            const std::string_view one = rest.substr(0, cut);
            rest = cut == std::string_view::npos ? std::string_view() : rest.substr(cut + 2);
            const std::size_t space = one.find(' ');
            const std::string name(one.substr(0, space));
            const std::string args(space == std::string_view::npos ? std::string_view("{}") : one.substr(space + 1));
            const edit::commands::CommandSpec* spec = edit::commands::Registry().Get(name);
            const ::whiteout::models::gltf::json::ParseResult parsed = ::whiteout::models::gltf::json::Parse(args);
            if (spec == nullptr || !parsed.ok()) {
                std::fprintf(stderr, "[uishot] soft: no command or bad arguments: %s %s\n", name.c_str(), args.c_str());
                return false;
            }
            // One undo step a command, as the server runs one: through the
            // registry alone, which a build without the server has too.
            edit::commands::CommandContext context{*session};
            const bool writes = !spec->hints.readOnly;
            if (writes)
                session->BeginGroup("shot: " + name);
            const edit::commands::CommandResult result = spec->run(context, *parsed.value);
            if (writes && result.ok)
                session->EndGroup();
            else if (writes)
                session->AbortGroup();
            if (!result.ok) {
                std::fprintf(stderr, "[uishot] soft: %s: %s\n", name.c_str(), result.error.c_str());
                return false;
            }
        }
        const wem::Document& document = session->Document();
        if (const char* clip = std::getenv("WDX_SOFT_CLIP")) {
            for (const u32 c : edit::SoftClips(document, session->ModelIndex()))
                if (document.clips[c].name == clip)
                    ws.soft.clip = c;
            // Not one of the model's: its own are said, so the next run can name one.
            if (ws.soft.clip == ~0u)
                for (const u32 c : edit::SoftClips(document, session->ModelIndex()))
                    std::fprintf(stderr, "[uishot] soft: clip '%s' %.3f s\n", document.clips[c].name.c_str(),
                                 static_cast<double>(document.clips[c].duration));
        }
        if (const char* ms = std::getenv("WDX_SOFT_MS"))
            ws.soft.ms = static_cast<u32>(std::strtoul(ms, nullptr, 10));
        if (const char* show = std::getenv("WDX_SOFT_SHOW"))
            ws.soft.show = static_cast<u8>(std::strtoul(show, nullptr, 10));
        if (std::getenv("WDX_SOFT_ADD") != nullptr)
            ws.soft.adding = true;
        if (const char* bones = std::getenv("WDX_SOFT_BONES"); bones != nullptr && *bones != 0)
            ws.soft.toBones = true;
        const wem::SoftBody* body = document.models[session->ModelIndex()].physics.softBody(made);
        if (body == nullptr || body->effects.empty())
            return true;
        ws.soft.effect = body->effects.front().id;
        if (std::getenv("WDX_SOFT_KICK") != nullptr)
            if (const std::vector<edit::SoftKick> kicks = edit::SoftKicksOf(*body); !kicks.empty())
                ws.soft.kick = kicks.front().id;
        if (const char* toward = std::getenv("WDX_SOFT_PLACE")) {
            char* next = nullptr;
            Vector3f way{0, 0, 0};
            way.x = std::strtof(toward, &next);
            way.y = std::strtof(*next == ',' ? next + 1 : next, &next);
            way.z = std::strtof(*next == ',' ? next + 1 : next, &next);
            wem::SoftPlace place;
            f32 farthest = -std::numeric_limits<f32>::max();
            for (u32 m = 0; m < model.meshes.size(); ++m) {
                const wem::Mesh& mesh = model.meshes[m];
                const std::span<const u32> bodyOf =
                    mesh.attributes.get<u32>(wem::geom::names::kSoftBody, wem::geom::Domain::Vertex);
                const std::span<const Vector3f> at =
                    mesh.attributes.get<Vector3f>(wem::geom::names::kPosition, wem::geom::Domain::Vertex);
                const wem::geom::FaceSet& faces = mesh.faceSet();
                std::size_t corner = 0;
                for (u32 f = 0; f < faces.faceCount(); corner += faces.faceValence[f], ++f) {
                    if (faces.faceValence[f] < 3)
                        continue;
                    const u32 v[3] = {faces.cornerVertex[corner], faces.cornerVertex[corner + 1],
                                      faces.cornerVertex[corner + 2]};
                    if (v[0] >= bodyOf.size() || v[1] >= bodyOf.size() || v[2] >= bodyOf.size() ||
                        bodyOf[v[0]] != made || bodyOf[v[1]] != made || bodyOf[v[2]] != made)
                        continue;
                    const f32 along = ((at[v[0]] + at[v[1]] + at[v[2]]) * (1.0f / 3.0f)).dot(way);
                    if (along > farthest) {
                        farthest = along;
                        place.mesh = m;
                        place.face = f;
                    }
                }
            }
            if (place.mesh != wem::kInvalidIndex) {
                wem::SoftEffect value = body->effects.front();
                place.weights = Vector3f{1.0f / 3.0f, 1.0f / 3.0f, 1.0f / 3.0f};
                place.radius = value.place.radius;
                value.place = place;
                session->Commit(edit::SetSoftEffect(session->Document(), session->ModelIndex(), made, value));
            }
        }
        if (std::getenv("WDX_SOFT_BAKE") != nullptr && ws.soft.clip != ~0u) {
            app.Edit().StartBake({ws.soft.clip});
            app.Edit().WaitBakeForShot();
            const wem::Clip& clip = session->Document().clips[ws.soft.clip];
            if (!(clip.physics && clip.physics->baked)) {
                std::fprintf(stderr, "[uishot] soft: the bake did not apply\n");
                return false;
            }
            for (std::size_t i = 0; i < clip.physics->baked->softIds.size(); ++i)
                std::fprintf(stderr, "[uishot] soft: baked body %u: %u lumps, %u keys, within %.4f, follows %.1f %%\n",
                             clip.physics->baked->softIds[i], clip.physics->baked->softLumps[i],
                             clip.physics->baked->softKeys[i], static_cast<double>(clip.physics->baked->softWithin[i]),
                             static_cast<double>(clip.physics->baked->softFollows[i] * 100.0f));
        }
        if (std::getenv("WDX_SOFT_ANIMATIONS") != nullptr && ws.soft.clip != ~0u) {
            const u32 clip = ws.soft.clip, ms = ws.soft.ms;
            app.Edit().SetWorkspace(Workspace::Animations);
            app.Edit().SetTimelineClip(clip);
            app.Edit().SeekTimeline(ms);
        }
        if (std::getenv("WDX_SOFT_PREVIEW") != nullptr && ws.soft.clip != ~0u) {
            const i32 sequence = app.Documents().ActiveState().drawn->Sequence(
                session->Document(), session->ModelIndex(), session->DrawnProfile(), ws.soft.clip);
            app.Edit().SetWorkspace(Workspace::Preview);
            if (sequence >= 0)
                app.Playback().SelectSequence(sequence);
        }
        // Physics ▸ Simulate on that animation: its strip's *Soft bodies* rows.
        if (std::getenv("WDX_SOFT_SIMULATE") != nullptr && ws.soft.clip != ~0u) {
            const u32 clip = ws.soft.clip;
            app.Edit().SetWorkspace(Workspace::Physics);
            app.Edit().SetPhysicsMode(edit::PhysicsMode::Simulate);
            app.Edit().SetSimulateClip(clip);
        }
        return true;
    }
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
