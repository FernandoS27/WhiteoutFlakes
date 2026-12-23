// The Workshop's shots of Soft Body.

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "documents/workshop_state.h"
#include "edit/commands/command_registry.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/element_selection.h"
#include "edit/mesh_stats.h"
#include "edit/soft_edits.h"
#include "edit/soft_state.h"
#include "harness/shots/shots_workshop.h"
#include "ui/workspaces/workshop/soft_body/soft_overlay.h"
#include "ui/workspaces/workshop/workshop_workspace.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;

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
bool shots::WorkshopShots::SoftBody(ViewerApp& app, WorkshopWorkspace& workshop, std::string_view panel) {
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

} // namespace whiteout::flakes
