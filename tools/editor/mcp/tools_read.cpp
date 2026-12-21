// The read-only tools (MCP_SERVER_PLAN.md M0.6): editor_status, scene_query
// and render. Nothing here writes the document.

#include "mcp/tools.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/drawn_file.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/euler.h"
#include "edit/extent_edits.h"
#include "edit/physics_edits.h"
#include "edit/physics_fit.h"
#include "edit/physics_wire.h"
#include "export/pose_stage_physics.h"
#include "edit/handle_table.h"
#include "mcp/agent_render.h"
#include "mcp/base64.h"
#include "mcp/agent_scene.h"
#include "mcp/uv_layout.h"
#include "edit/anim_trail.h"
#include "edit/checkpoint_restore.h"
#include "edit/commands/command_args.h"
#include "edit/commands/command_registry.h"
#include "edit/commands/element_offer.h"
#include "edit/commands/physics_jobs.h"
#include "edit/pose_feed.h"
#include "mcp/command_batch.h"
#include "edit/pose_sheet.h"
#include "edit/ribbon_forecast_view.h"
#include "edit/edit_space.h"
#include "edit/effect_clock.h"
#include "edit/effect_gizmo_math.h"
#include "edit/skin_pose.h"
#include "io/m3/m3_model_adapter.h"
#include "renderer/ribbon/ribbon_emitter.h"
#include "renderer/ribbon/ribbon_forecast.h"

#include <whiteout/models/wem/converters.h>
#include "renderer/core/weight_slots.h"
#include "documents/playback_controller.h"
#include "renderer/frame_ticker.h"
#include "renderer/model/model_instance.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "mcp/schema_check.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <whiteout/models/wem/anim/track_read.h>
#include <whiteout/models/wem/geometry/attributes.h>

#include <algorithm>
#include <cstdio>
#include <optional>
#include <span>

namespace whiteout::flakes::mcp {

namespace wem = ::whiteout::models::wem;

namespace {

json::Value Str(std::string_view s) {
    return json::Value::string(std::string(s));
}

json::Value Num(f64 n) {
    return json::Value::number(n);
}

/// Six significant digits are what a model can use; nine are noise it pays for.
json::Value Round(f32 v) {
    const f64 scale = 1e4;
    return Num(std::round(static_cast<f64>(v) * scale) / scale);
}

json::Value Vec(const Vector3f& v) {
    json::Value out = json::Value::array();
    out.push(Round(v.x));
    out.push(Round(v.y));
    out.push(Round(v.z));
    return out;
}

const char* WorkspaceName(Workspace w) {
    return WorkspaceKey(w);
}

const char* RefusalText(edit::EditRefusal refusal) {
    switch (refusal) {
    case edit::EditRefusal::Profile:
        return "its profile is not one the editor edits (Warcraft III Classic, Reforged or Generic)";
    case edit::EditRefusal::Derived:
        return "it is shown as a profile the document does not carry";
    case edit::EditRefusal::Retargeted:
        return "it is shown through a skeleton retarget";
    case edit::EditRefusal::NoModel:
        return "there is nothing to edit (an effect, or an empty document)";
    case edit::EditRefusal::ViewOnly:
        return "its format is viewed and exported, not edited yet";
    case edit::EditRefusal::ShowOnly:
        return "its format is only viewed, not exported or edited yet";
    default:
        return "";
    }
}

/// The active document's edit session, or a teaching error.
edit::EditSession* SessionOr(ViewerApp& app, ToolResult& error) {
    if (edit::EditSession* session = app.Edit().Session())
        return session;
    if (!app.Documents().Active()) {
        error = ErrorResult("No document is open. Open one in the editor, or call doc_new / doc_open.");
        return nullptr;
    }
    const edit::EditRefusal refusal = app.Edit().Refusal();
    if (refusal != edit::EditRefusal::None)
        error = ErrorResult(std::string("The active document cannot be edited: ") + RefusalText(refusal) + ".");
    else
        error = ErrorResult("The active document is in Preview, not Edit Mode. doc_open enters Edit Mode; the user "
                            "can also press Edit in the ribbon.");
    return nullptr;
}

/// The box the drawn meshes' faces span, in document space: what an agent
/// edits, and tighter than a sequence's framing extent, which the file states
/// generously. Nothing when no face is drawn.
std::optional<std::pair<Vector3f, Vector3f>> GeometryBounds(const edit::EditSession& session) {
    const wem::Document& document = session.Document();
    if (session.ModelIndex() >= document.models.size())
        return std::nullopt;
    const wem::Model& model = document.models[session.ModelIndex()];
    bool any = false;
    Vector3f lo{0, 0, 0};
    Vector3f hi{0, 0, 0};
    for (u32 m = 0; m < model.meshes.size(); ++m) {
        if (!session.MeshInProfile(m))
            continue;
        const wem::Mesh& mesh = model.meshes[m];
        const std::span<const Vector3f> positions =
            mesh.attributes.get<const Vector3f>(wem::geom::names::kPosition, wem::geom::Domain::Vertex);
        for (u32 v : mesh.faceSet().cornerVertex) {
            if (v >= positions.size())
                continue;
            const Vector3f& p = positions[v];
            lo = any ? Vector3f{(std::min)(lo.x, p.x), (std::min)(lo.y, p.y), (std::min)(lo.z, p.z)} : p;
            hi = any ? Vector3f{(std::max)(hi.x, p.x), (std::max)(hi.y, p.y), (std::max)(hi.z, p.z)} : p;
            any = true;
        }
    }
    if (!any)
        return std::nullopt;
    return std::pair{lo, hi};
}

/// @p model's physics at @p frames as a render draws it (MCP_NEXT_PLAN.md
/// 4.6): the view's wireframe, each joint's range a share of the figure's
/// @p height, and each body labelled with its id and mass, each joint with its id.
SheetOverlay PhysicsSheet(const wem::Model& model, std::span<const Matrix44f> frames, f32 height) {
    // The wireframe's colours are ImGui's packing; a sheet's are 0xRRGGBB.
    const auto rgb = [](u32 rgba) { return ((rgba & 0xFFu) << 16) | (rgba & 0xFF00u) | ((rgba >> 16) & 0xFFu); };
    SheetOverlay out;
    edit::wire::Physics(
        [&](const Vector3f& a, const Vector3f& b, u32 rgba) { out.edges.push_back({a, b, {}, rgb(rgba), 1}); }, model,
        frames, 0.06f * height);
    const auto origin = [](const Matrix44f& m) { return Vector3f{m.data[3][0], m.data[3][1], m.data[3][2]}; };
    const std::vector<u8> moving = BodyMoves(model.physics, model.nodes);
    for (usize i = 0; i < model.physics.bodies.size(); ++i) {
        const wem::PhysicsBody& body = model.physics.bodies[i];
        if (body.node >= frames.size())
            continue;
        char text[48];
        std::snprintf(text, sizeof text, "b%u %.3g", body.id,
                      static_cast<double>(edit::fit::MassOf(model.nodes, body)));
        out.labels.push_back({origin(frames[body.node]), text,
                              rgb(edit::wire::BodyColour(body, i < moving.size() && moving[i] != 0))});
    }
    for (const wem::PhysicsJoint& joint : model.physics.joints)
        if (const wem::PhysicsBody* a = model.physics.body(joint.bodyA); a && a->node < frames.size())
            out.labels.push_back({origin(joint.frameA * frames[a->node]), "j" + std::to_string(joint.id),
                                  rgb(edit::wire::kJoint)});
    return out;
}

/// @p box grown round @p extent; an empty extent leaves it.
std::optional<std::pair<Vector3f, Vector3f>> GrownBy(std::optional<std::pair<Vector3f, Vector3f>> box,
                                                   const wem::Extent& extent) {
    if (!extent.valid())
        return box;
    const Vector3f& a = extent.minimum;
    const Vector3f& b = extent.maximum;
    if (!box)
        return std::pair{a, b};
    return std::pair{Vector3f{(std::min)(box->first.x, a.x), (std::min)(box->first.y, a.y), (std::min)(box->first.z, a.z)},
                     Vector3f{(std::max)(box->second.x, b.x), (std::max)(box->second.y, b.y),
                              (std::max)(box->second.z, b.z)}};
}

} // namespace

// ---- editor_status ---------------------------------------------------------------

std::string DocumentId(const Document& doc) {
    return "doc" + std::to_string(doc.scene);
}

Document* FindDocument(ViewerApp& app, std::string_view id, i32* tab) {
    DocumentManager& documents = app.Documents();
    for (i32 i = 0; i < documents.Count(); ++i)
        if (Document* doc = documents.At(i); DocumentId(*doc) == id) {
            if (tab)
                *tab = i;
            return doc;
        }
    return nullptr;
}

ToolOutcome RunEditorStatus(ToolContext& context) {
    ViewerApp& app = context.app;
    DocumentManager& documents = app.Documents();
    json::Value out = json::Value::object();
    json::Value list = json::Value::array();
    std::string text;
    for (i32 i = 0; i < documents.Count(); ++i) {
        const Document* doc = documents.At(i);
        json::Value d = json::Value::object();
        d.set("index", Num(i));
        d.set("document", Str(DocumentId(*doc)));
        d.set("title", Str(doc->title));
        d.set("active", json::Value::boolean(i == documents.ActiveIndex()));
        d.set("edit_mode", json::Value::boolean(doc->state.edit != nullptr));
        d.set("unsaved", json::Value::boolean(app.Edit().Unsaved(i)));
        d.set("path", Str(io::PathToUtf8(doc->state.modelPath)));
        list.push(std::move(d));
    }
    out.set("documents", std::move(list));
    out.set("user_busy", json::Value::boolean(context.host.UserBusy()));

    const Document* active = documents.Active();
    if (!active) {
        out.set("active", json::Value{});
        text = "No document is open. doc_new makes one; doc_open opens a file.";
        ToolOutcome outcome;
        outcome.result = TextResult(text, std::move(out));
        return outcome;
    }
    json::Value a = json::Value::object();
    a.set("title", Str(active->title));
    a.set("id", Str(DocumentId(*active)));
    a.set("workspace", Str(WorkspaceName(active->state.workspace)));
    const edit::EditSession* session = app.Edit().Session();
    const edit::EditRefusal refusal = app.Edit().Refusal();
    a.set("edit_mode", json::Value::boolean(session != nullptr));
    if (!session)
        a.set("cannot_edit_because", refusal == edit::EditRefusal::None ? json::Value{} : Str(RefusalText(refusal)));
    if (session)
        a.set("revision", Num(static_cast<f64>(session->Revision())));
    if (session) {
        // The session's half is the `document_status` command's.
        edit::commands::CommandContext commandContext{*app.Edit().Session()};
        const edit::commands::CommandResult status =
            edit::commands::Registry().Get("document_status")->run(commandContext, json::Value::object());
        for (usize i = 0; i < status.data.size(); ++i)
            a.set(status.data.memberAt(i).key, status.data.memberAt(i).value);
    }
    // What the user's view is playing: renders of poses never move it.
    if (const renderer::model::Actor* actor = app.Playback().FocusActor()) {
        json::Value playback = json::Value::object();
        const i32 index = actor->animation.ActiveSequenceIndex();
        const auto sequences = actor->animation.Sequences();
        playback.set("sequence", index >= 0 && static_cast<usize>(index) < sequences.size()
                                     ? Str(sequences[static_cast<usize>(index)].name)
                                     : json::Value{});
        playback.set("time_ms", Num(actor->animation.TimeMs()));
        a.set("playback", std::move(playback));
    }
    out.set("active", std::move(a));

    text = "Active: '" + active->title + "' (" + DocumentId(*active) +
           (session ? ", revision " + std::to_string(session->Revision()) : std::string()) + "; " +
           WorkspaceName(active->state.workspace) + ", " + (session ? "Edit Mode" : "Preview") + "). " +
           std::to_string(documents.Count()) + " document(s) open.";
    if (session)
        text += " Journal " + std::to_string(session->JournalCursor()) + "/" + std::to_string(session->JournalSize()) +
                "." + (session->Unsaved() ? " Unsaved changes." : "");
    if (context.host.UserBusy())
        text += " The user is mid-gesture: edits wait for it.";
    ToolOutcome outcome;
    outcome.result = TextResult(text, std::move(out));
    return outcome;
}

// ---- scene_query -----------------------------------------------------------------

ToolOutcome RunSceneQuery(ToolContext& context) {
    ToolOutcome outcome;
    edit::EditSession* session = SessionOr(context.app, outcome.result);
    if (!session)
        return outcome;
    const edit::commands::CommandSpec* spec = edit::commands::Registry().Get("scene_query");
    const edit::commands::CommandResult ran = Invoke(*session, *spec, context.args);
    outcome.result = ran.ok ? TextResult(ran.text, ran.data) : ErrorResult(ran.error);
    return outcome;
}

// ---- render ----------------------------------------------------------------------

/// The selection as a render draws it (M2.6): the element level's faces, edges
/// or points, and the selected nodes; @p box grows round all of it, and round
/// the selected meshes at the Mesh level. False when nothing is selected.
bool SelectionShapes(edit::EditSession& session, SheetOverlay& overlay, std::pair<Vector3f, Vector3f>& box) {
    namespace geom = ::whiteout::models::wem::geom;
    bool any = false;
    const auto grow = [&](const Vector3f& p) {
        box.first = any ? Vector3f{(std::min)(box.first.x, p.x), (std::min)(box.first.y, p.y), (std::min)(box.first.z, p.z)} : p;
        box.second = any ? Vector3f{(std::max)(box.second.x, p.x), (std::max)(box.second.y, p.y), (std::max)(box.second.z, p.z)} : p;
        any = true;
    };
    const edit::MeshLevel level = session.Level();
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    if (level == edit::MeshLevel::Mesh) {
        for (const u32 m : session.MeshPicks().Items())
            if (m < model.meshes.size() && model.meshes[m].faceCount()) {
                const wem::Extent mesh = edit::commands::MeshBox(model.meshes[m]);
                grow(mesh.minimum);
                grow(mesh.maximum);
            }
    } else {
        std::vector<u32> meshes;
        for (u32 m = 0; m < session.ElementPicks().meshes.size(); ++m)
            if (!session.ElementPicks().meshes[m].At(level).Empty())
                meshes.push_back(m);
        edit::commands::CommandContext context{session};
        edit::commands::Offer offer(context, meshes);
        for (const u32 m : meshes) {
            const edit::PreparedMesh* view = offer.View(m);
            const edit::ElementSelection* picks = session.ElementPicks().Find(m);
            if (!view || !picks)
                continue;
            const wem::Mesh& mesh = view->View(model, m);
            if (!mesh.hasConnectivity())
                continue;
            const geom::Topology& topology = mesh.topology();
            const std::vector<Vector3f>& at = view->cast.positions;
            const auto faceNormal = [&](geom::FaceId f) {
                std::vector<Vector3f> loop;
                for (const geom::VertexId v : topology.fv(f))
                    loop.push_back(at[v.index()]);
                Vector3f n{0, 0, 0};
                for (usize i = 0; i < loop.size(); ++i)
                    n = n + ::whiteout::cross(loop[i], loop[(i + 1) % loop.size()]);
                return n;
            };
            for (const u32 id : picks->At(level).Items()) {
                if (level == edit::MeshLevel::Polygon) {
                    if (id >= topology.faceCount() || topology.isDeleted(geom::FaceId(id)))
                        continue;
                    SheetOverlay::Face face;
                    for (const geom::VertexId v : topology.fv(geom::FaceId(id))) {
                        face.points.push_back(at[v.index()]);
                        grow(at[v.index()]);
                    }
                    face.normal = faceNormal(geom::FaceId(id));
                    overlay.faces.push_back(std::move(face));
                } else if (level == edit::MeshLevel::Vertex) {
                    if (id >= at.size())
                        continue;
                    Vector3f n{0, 0, 0};
                    for (const geom::FaceId f : topology.vf(geom::VertexId(id)))
                        if (f.valid())
                            n = n + faceNormal(f);
                    overlay.points.push_back({at[id], n});
                    grow(at[id]);
                } else if (id * 2 + 1 < view->cast.edgeVertex.size()) {
                    SheetOverlay::Edge edge{at[view->cast.edgeVertex[id * 2]], at[view->cast.edgeVertex[id * 2 + 1]]};
                    for (u32 side = 0; side < 2; ++side)
                        if (const geom::FaceId f = topology.face(geom::Topology::halfedge(geom::EdgeId(id), side));
                            f.valid())
                            edge.normal = edge.normal + faceNormal(f);
                    grow(edge.a);
                    grow(edge.b);
                    overlay.edges.push_back(edge);
                }
            }
        }
    }
    if (const wem::NodeTree* tree = session.Nodes())
        for (const u32 n : session.Selection().Items())
            if (n < tree->size()) {
                overlay.points.push_back({tree->worldBind(n).translation, Vector3f{0, 0, 0}});
                grow(tree->worldBind(n).translation);
            }
    // A single point or a flat selection still frames as a small box.
    if (any) {
        const f32 pad = (std::max)((box.second - box.first).length() * 0.15f, 1.0f);
        box.first = box.first - Vector3f{pad, pad, pad};
        box.second = box.second + Vector3f{pad, pad, pad};
    }
    return any;
}

ToolOutcome RunUvLayout(ToolContext& context, const json::Value& spec) {
    ToolOutcome outcome;
    ToolResult error;
    edit::EditSession* session = SessionOr(context.app, error);
    if (!session) {
        outcome.result = error;
        return outcome;
    }
    std::vector<u32> meshes;
    const json::Value* named = spec.isObject() ? spec.find("mesh") : nullptr;
    if (named && !named->isNull()) {
        const json::Value list = named->isArray() ? *named : [&] {
            json::Value one = json::Value::array();
            one.push(*named);
            return one;
        }();
        for (usize i = 0; i < list.size(); ++i) {
            const edit::HandleTable::Lookup found = session->Handles().Resolve(edit::HandleKind::Mesh, list.at(i).asString());
            if (!found.Found()) {
                outcome.result = ErrorResult(found.error);
                return outcome;
            }
            meshes.push_back(found.index);
        }
    } else {
        const wem::Model& model = session->Document().models[session->ModelIndex()];
        for (u32 m = 0; m < model.meshes.size(); ++m)
            if (model.meshes[m].faceCount())
                meshes.push_back(m);
    }
    const u32 set = spec.isObject() && spec.find("set") ? spec.u32Of("set") : session->UvView().set;
    const i32 size = context.args.find("size") ? static_cast<i32>(context.args.u32Of("size")) : 1024;
    const UvLayoutImage image = RenderUvLayout(*session, meshes, set, size);
    if (!image.error.empty()) {
        outcome.result = ErrorResult("uv_layout: " + image.error + ".");
        return outcome;
    }
    std::string text = "UV set " + std::to_string(set) + ": " + std::to_string(image.islands) + " island(s), " +
                       std::to_string(image.faces) + " face(s), " +
                       std::to_string(static_cast<i32>(std::lround(image.overlap * 100.0f))) +
                       "% of the drawn texels overlap (red; islands stacked on purpose are not red). Islands are "
                       "coloured, cuts white, the 0-1 square yellow; u right, v down.";
    if (!image.unmapped.empty())
        text += " No such set on " + std::to_string(image.unmapped.size()) + " mesh(es).";
    ToolResult result = TextResult(text);
    json::Value png = json::Value::object();
    png.set("type", Str("image"));
    png.set("data", json::Value::string(EncodeBase64(image.png)));
    png.set("mimeType", Str("image/png"));
    result.content.push(std::move(png));
    json::Value structured = json::Value::object();
    structured.set("set", Num(set));
    structured.set("size", Num(image.size));
    structured.set("islands", Num(image.islands));
    structured.set("faces", Num(image.faces));
    structured.set("overlap", Round(image.overlap));
    json::Value unmapped = json::Value::array();
    for (const std::string& handle : image.unmapped)
        unmapped.push(Str(handle));
    structured.set("unmapped", std::move(unmapped));
    result.structured = std::move(structured);
    outcome.result = std::move(result);
    return outcome;
}

namespace {

/// @p box padded as `framing: selection` pads it: a point or a flat set still
/// frames as a small box.
std::pair<Vector3f, Vector3f> Padded(const std::pair<Vector3f, Vector3f>& box) {
    const f32 pad = (std::max)((box.second - box.first).length() * 0.15f, 1.0f);
    return {box.first - Vector3f{pad, pad, pad}, box.second + Vector3f{pad, pad, pad}};
}

void Grow(std::optional<std::pair<Vector3f, Vector3f>>& box, const Vector3f& p) {
    box = box ? std::pair{Vector3f{(std::min)(box->first.x, p.x), (std::min)(box->first.y, p.y),
                                   (std::min)(box->first.z, p.z)},
                          Vector3f{(std::max)(box->second.x, p.x), (std::max)(box->second.y, p.y),
                                   (std::max)(box->second.z, p.z)}}
              : std::pair{p, p};
}

Vector3f OriginOf(const Matrix44f& m) {
    return Vector3f{m.data[3][0], m.data[3][1], m.data[3][2]};
}

/// Every mesh's faces, for a document no session draws: a checkpoint's.
std::optional<std::pair<Vector3f, Vector3f>> DocumentBounds(const wem::Document& document, u32 model) {
    std::optional<std::pair<Vector3f, Vector3f>> box;
    if (model >= document.models.size())
        return box;
    for (const wem::Mesh& mesh : document.models[model].meshes) {
        const std::span<const Vector3f> positions =
            mesh.attributes.get<const Vector3f>(wem::geom::names::kPosition, wem::geom::Domain::Vertex);
        for (const u32 v : mesh.faceSet().cornerVertex)
            if (v < positions.size())
                Grow(box, positions[v]);
    }
    return box;
}

std::optional<std::pair<Vector3f, Vector3f>> Union(std::optional<std::pair<Vector3f, Vector3f>> a,
                                                   const std::optional<std::pair<Vector3f, Vector3f>>& b) {
    if (b) {
        Grow(a, b->first);
        Grow(a, b->second);
    }
    return a;
}

/// One row of a filmstrip: a clip and its tiles' times (MCP_NEXT_PLAN.md 9.3).
struct StripRow {
    u32 clip = wem::kInvalidIndex;
    std::string name;
    std::vector<u32> times;
};

/// `focus` (9.1): the nodes' origins and their children's at each row's times
/// (the rest when there are none), padded.
std::optional<std::pair<Vector3f, Vector3f>> FocusBox(const wem::Document& document, u32 model,
                                                      std::span<const u32> nodes, std::span<const StripRow> rows) {
    std::optional<std::pair<Vector3f, Vector3f>> box;
    if (model >= document.models.size() || nodes.empty())
        return box;
    const wem::NodeTree& tree = document.models[model].nodes;
    std::vector<u32> watched(nodes.begin(), nodes.end());
    for (u32 n = 0; n < tree.size(); ++n)
        if (std::find(nodes.begin(), nodes.end(), tree.nodes[n].parent) != nodes.end())
            watched.push_back(n);
    const auto grow = [&](const edit::NodePose& pose) {
        for (const u32 n : watched)
            if (n < pose.frame.size())
                Grow(box, OriginOf(pose.frame[n]));
    };
    if (rows.empty())
        grow(edit::PoseNodes(document, model, edit::PoseTime{}));
    for (const StripRow& row : rows)
        for (const u32 ms : row.times)
            grow(edit::PoseNodes(document, model, edit::PoseTime{row.clip, ms, static_cast<i32>(ms)}));
    if (box)
        box = Padded(*box);
    return box;
}

/// `trail` (9.2): a node, or a point it carries, over a clip.
struct TrailSpec {
    u32 node = wem::kInvalidNode;
    u32 stepMs = edit::kTrailStepMs;
    std::optional<Vector3f> offset;
};

struct TrailPath {
    std::vector<edit::TrailSample> samples;
};

/// The point @p trail follows at @p pose.
Vector3f TrailPoint(const TrailSpec& trail, const edit::NodePose& pose) {
    if (trail.node >= pose.frame.size())
        return Vector3f{0, 0, 0};
    return trail.offset ? transform_point(*trail.offset, pose.frame[trail.node]) : OriginOf(pose.frame[trail.node]);
}

TrailPath TrailOf(const wem::Document& document, u32 model, const TrailSpec& trail, u32 clip) {
    const u32 one[] = {trail.node};
    TrailPath path;
    std::vector<std::vector<edit::TrailSample>> sampled = edit::SampleTrails(document, model, clip, one, trail.stepMs);
    if (!sampled.empty())
        path.samples = std::move(sampled.front());
    if (trail.offset)
        for (edit::TrailSample& s : path.samples)
            s.position = TrailPoint(trail, edit::PoseNodes(document, model, edit::PoseTime{clip, s.ms, static_cast<i32>(s.ms)}));
    return path;
}

/// The path as one polyline, its keys dotted and labelled in ms (a dozen at
/// most), and where it stands at @p now ringed in white.
void DrawTrail(SheetOverlay& overlay, const TrailPath& path, const Vector3f& now) {
    constexpr u32 kTrail = 0xF0C832;
    for (usize i = 1; i < path.samples.size(); ++i)
        overlay.edges.push_back({path.samples[i - 1].position, path.samples[i].position, {}, kTrail, 2});
    usize keys = 0;
    for (const edit::TrailSample& s : path.samples)
        keys += s.isKey ? 1 : 0;
    const usize every = keys > 12 ? (keys + 11) / 12 : 1;
    usize k = 0;
    for (const edit::TrailSample& s : path.samples) {
        if (!s.isKey)
            continue;
        overlay.points.push_back({s.position, {}, kTrail});
        if (k++ % every == 0)
            overlay.labels.push_back({s.position, std::to_string(s.ms), kTrail});
    }
    overlay.points.push_back({now, {}, 0xFFFFFF});
}

/// The tool result for @p sheet: the layout in words, the PNG, each tile's camera.
ToolResult SheetResult(const Sheet& sheet, const std::string& title, const std::string& shading,
                       const std::string& lead, json::Value structured = json::Value::object()) {
    std::string layout;
    for (i32 row = 0; row < sheet.rows; ++row) {
        layout += (row ? "; row " : "Row ") + std::to_string(row + 1) + ": ";
        for (i32 col = 0; col < sheet.columns; ++col) {
            const usize at = static_cast<usize>(row * sheet.columns + col);
            if (at < sheet.tiles.size())
                layout += (col ? ", " : "") + sheet.tiles[at].label;
        }
    }
    f32 most = 0.0f;
    for (f32 c : sheet.coverage)
        most = (std::max)(most, c);
    std::string text = lead + "Rendered " + std::to_string(sheet.tiles.size()) + " view(s) of '" + title + "' (" +
                       shading + "), " + std::to_string(sheet.width) + "x" + std::to_string(sheet.height) + " in " +
                       std::to_string(sheet.tile) + " px tiles. " + layout +
                       ". Triad: X red (forward), Y green (left), Z blue (up).";
    if (most < 0.005f)
        text += " Every tile is almost empty: the model may be hidden, empty or far smaller than its bounds.";

    ToolResult result = TextResult(text);
    json::Value image = json::Value::object();
    image.set("type", Str("image"));
    image.set("data", json::Value::string(EncodeBase64(sheet.png)));
    image.set("mimeType", Str("image/png"));
    result.content.push(std::move(image));

    structured.set("width", Num(sheet.width));
    structured.set("height", Num(sheet.height));
    structured.set("columns", Num(sheet.columns));
    structured.set("rows", Num(sheet.rows));
    structured.set("tile", Num(sheet.tile));
    structured.set("shading", Str(shading));
    json::Value tiles = json::Value::array();
    for (usize i = 0; i < sheet.tiles.size(); ++i) {
        const SheetTile& t = sheet.tiles[i];
        json::Value tile = json::Value::object();
        tile.set("label", Str(t.label));
        tile.set("eye", Vec(t.eye));
        tile.set("target", Vec(t.target));
        tile.set("up", Vec(t.up));
        tile.set("fov_deg", Round(t.fovDeg));
        tile.set("coverage", Round(i < sheet.coverage.size() ? sheet.coverage[i] : 0.0f));
        tiles.push(std::move(tile));
    }
    structured.set("tiles", std::move(tiles));
    result.structured = std::move(structured);
    return result;
}

/// A view-only document's actor posed @p ms into sequence @p index, its clock
/// stopped there, as the agent's copy is posed (AgentScene::Pose).
void PoseShown(renderer::RenderService& service, renderer::SceneId sceneId, renderer::model::Actor& actor,
               i32 index, i32 ms) {
    renderer::SceneManager& scene = service.SceneAt(sceneId);
    const auto sequences = actor.animation.Sequences();
    if (index < 0 || static_cast<usize>(index) >= sequences.size())
        return;
    const i32 at = sequences[static_cast<usize>(index)].startMs + ms;
    actor.playbackSpeed = 0.0f;
    actor.restPose = false;
    actor.events.Seek();
    actor.cursor.actorTimeMs = 0;
    actor.animation.CutToSequenceIndex(index);
    actor.animation.Playlist().Restart(0);
    actor.animation.Advance(0, actor.ignoreNonLooping);
    actor.animation.Playlist().SetPrimaryTimeMs(at, 0, sequences);
    actor.animation.Advance(0, actor.ignoreNonLooping);
    actor.animation.SetTimeMs(at);
    scene.Update(0.0f);
    service.Ticker().Tick(scene, 0.0f);
}

/// A strip of a view-only document's own sequences: with no Edit Mode there
/// is no copy to stage, so the user's actor is posed per tile and put back
/// after, at the sequence and time it was playing (C12 kept by a restore).
ToolResult ViewerStrip(renderer::RenderService& service, AgentRenderer& renderer, SheetRequest request,
                       const std::vector<StripRow>& rows, const Document& doc, const std::string& shading) {
    renderer::model::Actor* actor = service.SceneAt(doc.scene).Actors().Find(doc.state.focusActor);
    if (!actor)
        return ErrorResult("The document has nothing on screen to render.");
    const ViewSpec view = request.views.front();
    request.views.clear();
    std::vector<std::pair<i32, i32>> poses;
    for (const StripRow& row : rows)
        for (const u32 ms : row.times) {
            ViewSpec one = view;
            one.label = rows.size() > 1 ? row.name + " " + std::to_string(ms) : std::to_string(ms) + " ms";
            request.views.push_back(one);
            poses.emplace_back(static_cast<i32>(row.clip), static_cast<i32>(ms));
        }
    const i32 wasSequence = actor->animation.ActiveSequenceIndex();
    const i32 wasTime = actor->animation.TimeMs();
    const i32 wasClock = actor->cursor.actorTimeMs;
    const f32 wasSpeed = actor->playbackSpeed;
    const bool wasRest = actor->restPose;
    request.prepareTile = [&](usize tile) {
        if (tile < poses.size())
            PoseShown(service, doc.scene, *actor, poses[tile].first, poses[tile].second);
    };
    const Sheet sheet = renderer.Render(request);

    const auto sequences = actor->animation.Sequences();
    actor->cursor.actorTimeMs = wasClock;
    actor->animation.CutToSequenceIndex(wasSequence);
    actor->animation.Playlist().Restart(wasClock);
    actor->animation.Advance(wasClock, actor->ignoreNonLooping);
    actor->animation.Playlist().SetPrimaryTimeMs(wasTime, wasClock, sequences);
    actor->animation.Advance(wasClock, actor->ignoreNonLooping);
    actor->playbackSpeed = wasSpeed;
    actor->restPose = wasRest;
    if (!sheet.error.empty())
        return ErrorResult("Render failed: " + sheet.error + ".");
    return SheetResult(sheet, doc.title, shading, "");
}

/// Bones as a render draws them: links and joints in cyan.
void DrawBones(SheetOverlay& overlay, const wem::Document& document, u32 model, u32 clip, u32 ms) {
    std::vector<Vector3f> joints;
    for (const edit::RigSegment& b : edit::RigSegments(document, model, clip, ms, joints))
        overlay.edges.push_back({b.from, b.to, {}, SheetOverlay::kBone});
    for (const Vector3f& j : joints)
        overlay.points.push_back({j, {}, SheetOverlay::kBone});
}

} // namespace

ToolOutcome RunRender(ToolContext& context) {
    ToolOutcome outcome;
    ViewerApp& app = context.app;
    if (!app.Documents().Active()) {
        outcome.result = ErrorResult("No document is open; there is nothing to render.");
        return outcome;
    }
    const json::Value& args = context.args;
    if (const json::Value* layout = args.find("uv_layout"); layout && !layout->isNull() && layout->asBool(true))
        return RunUvLayout(context, *layout);
    SheetRequest request;
    if (const json::Value* views = args.find("views")) {
        for (usize i = 0; i < views->size(); ++i) {
            const json::Value& v = views->at(i);
            ViewSpec spec;
            if (v.isString()) {
                spec.name = v.asString();
            } else {
                const json::Value& eye = v.arrayOf("eye");
                const json::Value& target = v.arrayOf("target");
                spec.eye = Vector3f{eye.at(0).asF32(), eye.at(1).asF32(), eye.at(2).asF32()};
                spec.target = Vector3f{target.at(0).asF32(), target.at(1).asF32(), target.at(2).asF32()};
                spec.label = v.stringOf("label").empty() ? "view " + std::to_string(i + 1) : v.stringOf("label");
                if ((spec.eye - spec.target).length() < 1e-6f) {
                    outcome.result = ErrorResult("views[" + std::to_string(i) + "]: eye and target are the same point.");
                    return outcome;
                }
            }
            request.views.push_back(std::move(spec));
        }
    } else {
        for (const char* name : {"front", "left", "top", "iso"})
            request.views.push_back(ViewSpec{name, {}, {}, {}});
    }
    const std::string shading = args.find("shading") ? args.stringOf("shading") : "lit";
    request.shading = shading == "clay" || shading == "selection" || shading == "weights" || shading == "physics"
                          ? AgentShading::Clay
                      : shading == "wire"                         ? AgentShading::Wire
                      : shading == "normals"                      ? AgentShading::Normals
                      : shading == "uv_checker"                   ? AgentShading::UvChecker
                                                                  : AgentShading::Lit;
    request.longEdge = args.find("size") ? static_cast<i32>(args.u32Of("size")) : 1536;
    const bool frameSelection = args.stringOf("framing") == "selection";
    const bool bones = args.boolOf("bones", false);
    const json::Value* sheetArg = args.find("pose_sheet");
    const bool poseSheet = sheetArg && !sheetArg->isNull() && sheetArg->asBool(true);
    const bool weights = shading == "weights";
    const bool filmstrip = args.find("clip") != nullptr || args.find("clips") != nullptr;
    const std::string compareId = args.stringOf("compare");
    const bool compare = !compareId.empty();
    // A pose, a clip's frames, a weight view or a comparison is drawn on the
    // agent's own copy (C12): the user's actor keeps its clip, its time and its picture.
    const bool privateScene = poseSheet || weights || filmstrip || compare;
    u32 weightBone = wem::kInvalidNode;
    std::vector<StripRow> strip;
    std::vector<u32> focus;
    std::optional<TrailSpec> trail;
    std::shared_ptr<const wem::Document> then;
    // A strip of a view-only document's own sequences, on the user's actor.
    bool viewerStrip = false;

    // A render never shows a stale picture: the actor catches up first (R§5.5).
    if (edit::EditSession* session = app.Edit().Session()) {
        if (session->Stale())
            app.Edit().RebuildNow();
        const wem::Document& document = session->Document();
        const u32 model = session->ModelIndex();
        request.frame = GeometryBounds(*session);
        if (shading == "selection" || frameSelection) {
            SheetOverlay overlay;
            std::pair<Vector3f, Vector3f> box;
            const bool any = SelectionShapes(*session, overlay, box);
            if (!any) {
                outcome.result = ErrorResult("Nothing is selected to show or frame; select first (select, or "
                                             "where on an edit), or render without selection.");
                return outcome;
            }
            if (shading == "selection")
                request.overlay = std::move(overlay);
            if (frameSelection)
                request.frame = box;
        }
        if (weights) {
            const edit::HandleTable::Lookup bone =
                session->Handles().Resolve(edit::HandleKind::Node, args.stringOf("bone"));
            if (!bone.Found()) {
                outcome.result = ErrorResult("shading weights needs bone, a node handle: " + bone.error);
                return outcome;
            }
            weightBone = bone.index;
        }
        if (compare) {
            const Checkpoint* checkpoint = context.host.FindCheckpoint(compareId);
            if (!checkpoint || checkpoint->session != session->Serial()) {
                outcome.result = ErrorResult("compare: no checkpoint '" + compareId +
                                             "' on this document; history {action: \"list\"} names them.");
                return outcome;
            }
            if (!checkpoint->data || !checkpoint->data->document) {
                outcome.result = ErrorResult("compare: checkpoint '" + compareId +
                                             "' kept no copy of the document. Take one with history {action: "
                                             "\"checkpoint\", snapshot: \"document\"}; only the last 8 keep theirs.");
                return outcome;
            }
            if (poseSheet || weights) {
                outcome.result = ErrorResult("compare draws views or a clip's frames, not a pose sheet or weights.");
                return outcome;
            }
            then = checkpoint->data->document;
            request.frame = Union(request.frame, DocumentBounds(*then, model));
        }
        if (filmstrip) {
            if (args.find("clip") && args.find("clips")) {
                outcome.result = ErrorResult("Give clip or clips, not both.");
                return outcome;
            }
            if (poseSheet) {
                outcome.result = ErrorResult("Ask for a pose_sheet or a clip's frames, not both.");
                return outcome;
            }
            std::vector<std::string> names;
            if (const json::Value* list = args.find("clips"))
                for (usize i = 0; i < list->size(); ++i)
                    names.push_back(list->at(i).asString());
            else
                names.push_back(args.stringOf("clip"));
            // A row per clip; more rows, fewer frames each, so a sheet stays readable.
            const u32 frames = args.find("frames") ? std::clamp(args.u32Of("frames"), 1u, 16u)
                               : names.size() == 1 ? 8u
                                                   : (std::max)(4u, 16u / static_cast<u32>(names.size()));
            for (const std::string& name : names) {
                const edit::HandleTable::Lookup clip = session->Handles().Resolve(edit::HandleKind::Clip, name);
                if (!clip.Found()) {
                    outcome.result = ErrorResult("clip: " + clip.error);
                    return outcome;
                }
                const wem::Clip& c = document.clips[clip.index];
                StripRow row;
                row.clip = clip.index;
                row.name = c.name;
                const u32 duration = static_cast<u32>(std::lround(c.duration * 1000.0f));
                if (const json::Value* times = args.find("ms")) {
                    for (usize i = 0; i < times->size(); ++i)
                        row.times.push_back(std::min(duration, static_cast<u32>(std::max(0.0, times->at(i).asNumber()))));
                } else {
                    // A loop's last frame is its first: the strip stops a step short of it.
                    const u32 steps = c.looping ? frames : (std::max)(frames - 1, 1u);
                    for (u32 i = 0; i < frames; ++i)
                        row.times.push_back(frames == 1 ? 0 : std::min(duration, duration * i / steps));
                }
                if (row.times.empty()) {
                    outcome.result = ErrorResult("ms lists no time; give at least one, or frames.");
                    return outcome;
                }
                // One camera for the strip, round everything each clip reaches.
                request.frame = GrownBy(request.frame, edit::PosedExtent(document, model, clip.index));
                if (then)
                    for (u32 k = 0; k < then->clips.size(); ++k)
                        if (then->clips[k].name == c.name)
                            request.frame = GrownBy(request.frame, edit::PosedExtent(*then, model, k));
                strip.push_back(std::move(row));
            }
            request.refit = false;
            if (strip.size() > 1)
                request.columns = static_cast<i32>(strip.front().times.size());
        }
        if (const json::Value* list = args.find("focus")) {
            for (usize i = 0; i < list->size(); ++i) {
                const edit::HandleTable::Lookup node =
                    session->Handles().Resolve(edit::HandleKind::Node, list->at(i).asString());
                if (!node.Found()) {
                    outcome.result = ErrorResult("focus[" + std::to_string(i) + "]: " + node.error);
                    return outcome;
                }
                focus.push_back(node.index);
            }
            // A pose sheet's poses are staged on the copy; its box is made there.
            if (!poseSheet)
                if (const auto box = FocusBox(document, model, focus, strip)) {
                    request.frame = box;
                    request.refit = false;
                }
        }
        if (const json::Value* t = args.find("trail"); t && !t->isNull()) {
            if (strip.empty()) {
                outcome.result = ErrorResult("trail draws a path over a clip: give clip (or clips) too.");
                return outcome;
            }
            const edit::HandleTable::Lookup node = session->Handles().Resolve(edit::HandleKind::Node, t->stringOf("node"));
            if (!node.Found()) {
                outcome.result = ErrorResult("trail.node: " + node.error);
                return outcome;
            }
            TrailSpec spec;
            spec.node = node.index;
            spec.stepMs = std::clamp(t->u32Of("step_ms", edit::kTrailStepMs), 5u, 500u);
            if (const json::Value& offset = t->arrayOf("offset"); offset.size() == 3)
                spec.offset = Vector3f{offset.at(0).asF32(), offset.at(1).asF32(), offset.at(2).asF32()};
            trail = spec;
        }
        // The physics at rest; a strip draws each tile's pose.
        if (shading == "physics" && !filmstrip && model < document.models.size()) {
            const wem::Model& owner = document.models[model];
            std::vector<Matrix44f> rest(owner.nodes.size());
            for (u32 n = 0; n < rest.size(); ++n)
                rest[n] = edit::RestFrame(owner.nodes, n);
            const f32 height = request.frame ? request.frame->second.z - request.frame->first.z : 100.0f;
            request.overlay = PhysicsSheet(owner, rest, height);
        }
        // The rest pose's bones; a pose sheet and a strip draw each tile's own.
        if (bones && !poseSheet && !filmstrip)
            DrawBones(request.overlay, document, model, wem::kInvalidIndex, 0);
    } else if (shading == "selection" || frameSelection || poseSheet || weights || compare || bones ||
               args.find("focus") || args.find("trail")) {
        outcome.result = ErrorResult("Selection, bones, focus, trails, weights, pose sheets and comparisons need the "
                                     "document in Edit Mode.");
        return outcome;
    } else if (filmstrip) {
        // A view-only document (a Diablo II Resurrected unit): its own
        // sequences, by the names the viewer lists them by.
        const renderer::model::Actor* actor = app.Playback().FocusActor();
        if (!actor || !actor->animation.HasSource()) {
            outcome.result = ErrorResult("clip: the document has nothing on screen that plays.");
            return outcome;
        }
        if (args.find("clip") && args.find("clips")) {
            outcome.result = ErrorResult("Give clip or clips, not both.");
            return outcome;
        }
        std::vector<std::string> names;
        if (const json::Value* list = args.find("clips"))
            for (usize i = 0; i < list->size(); ++i)
                names.push_back(list->at(i).asString());
        else
            names.push_back(args.stringOf("clip"));
        const u32 frames = args.find("frames") ? std::clamp(args.u32Of("frames"), 1u, 16u)
                           : names.size() == 1 ? 8u
                                               : (std::max)(4u, 16u / static_cast<u32>(names.size()));
        const auto sequences = actor->animation.Sequences();
        for (const std::string& name : names) {
            const auto found = std::find_if(sequences.begin(), sequences.end(),
                                            [&](const SequenceInfo& s) { return s.name == name; });
            if (found == sequences.end()) {
                outcome.result = ErrorResult("clip: the document plays no sequence called '" + name +
                                             "'; editor_status names the one playing.");
                return outcome;
            }
            StripRow row;
            row.clip = static_cast<u32>(found - sequences.begin());
            row.name = name;
            const u32 duration = static_cast<u32>((std::max)(found->endMs - found->startMs, 0));
            if (const json::Value* times = args.find("ms")) {
                for (usize i = 0; i < times->size(); ++i)
                    row.times.push_back(
                        std::min(duration, static_cast<u32>(std::max(0.0, times->at(i).asNumber()))));
            } else {
                const u32 steps = found->nonLooping ? (std::max)(frames - 1, 1u) : frames;
                for (u32 i = 0; i < frames; ++i)
                    row.times.push_back(frames == 1 ? 0 : std::min(duration, duration * i / steps));
            }
            strip.push_back(std::move(row));
        }
        request.refit = false;
        if (strip.size() > 1)
            request.columns = static_cast<i32>(strip.front().times.size());
        viewerStrip = true;
    }
    if ((poseSheet || filmstrip) && request.views.size() > 1)
        request.views.resize(1);

    McpHost* host = &context.host;
    outcome.render = [&app, host, request, shading, privateScene, poseSheet, bones, weights, weightBone, strip, focus,
                      trail, then, compareId, viewerStrip]() mutable -> ToolResult {
        Document* doc = app.Documents().Active();
        if (!doc)
            return ErrorResult("The document closed before it could be rendered.");
        request.scene = doc->scene;
        request.actor = doc->state.focusActor;
        if (viewerStrip)
            return ViewerStrip(app.Service(), host->Renderer(), request, strip, *doc, shading);
        if (!privateScene) {
            const Sheet sheet = host->Renderer().Render(request);
            if (!sheet.error.empty())
                return ErrorResult("Render failed: " + sheet.error + ".");
            return SheetResult(sheet, doc->title, shading, "");
        }
        edit::EditSession* s = app.Edit().Session();
        if (!s)
            return ErrorResult("The document left Edit Mode before it could be rendered.");
        const u32 model = s->ModelIndex();
        AgentScene& agent = host->Scene();
        const bool physics = shading == "physics";
        // One document's tiles and overlays, spawned into the agent's scene,
        // its tiles labelled with @p suffix. An error, or empty.
        const auto stage = [&](wem::Document copy, SheetRequest& r, const std::string& suffix) -> std::string {
            // The copy's own node map: what its spawn numbers the renderer's
            // nodes by, so a bone is found whatever the user's actor last built.
            edit::DrawnFile copyDrawn;
            if (weights)
                copyDrawn.MapNodes(copy, model, s->DrawnProfile());
            edit::PoseSheet staged;
            if (poseSheet) {
                staged = edit::StagePoseSheet(copy, model);
                r.frame = GrownBy(r.frame, edit::PosedExtent(copy, model, staged.clip));
                r.refit = false;
                const ViewSpec view = r.views.front();
                r.views.clear();
                std::vector<StripRow> rows(1);
                rows[0].clip = staged.clip;
                for (const edit::PoseSheetTile& tile : staged.tiles) {
                    ViewSpec one = view;
                    one.label = tile.label + suffix;
                    r.views.push_back(one);
                    rows[0].times.push_back(tile.ms);
                    if (bones) {
                        SheetOverlay posed;
                        DrawBones(posed, copy, model, staged.clip, tile.ms);
                        r.tileOverlays.push_back(std::move(posed));
                    }
                }
                if (const auto box = FocusBox(copy, model, focus, rows))
                    r.frame = box;
            } else if (!strip.empty()) {
                const ViewSpec view = r.views.front();
                r.views.clear();
                const f32 height = r.frame ? r.frame->second.z - r.frame->first.z : 100.0f;
                for (const StripRow& row : strip) {
                    const TrailPath path = trail ? TrailOf(copy, model, *trail, row.clip) : TrailPath{};
                    for (const edit::TrailSample& sample : path.samples)
                        Grow(r.frame, sample.position);
                    for (const u32 ms : row.times) {
                        ViewSpec one = view;
                        one.label = (strip.size() > 1 ? row.name + " " + std::to_string(ms) : std::to_string(ms) + " ms") +
                                    suffix;
                        r.views.push_back(one);
                        SheetOverlay posed;
                        if (bones)
                            DrawBones(posed, copy, model, row.clip, ms);
                        const edit::NodePose at =
                            physics || trail ? edit::PoseNodes(copy, model, edit::PoseTime{row.clip, ms, static_cast<i32>(ms)})
                                             : edit::NodePose{};
                        if (physics) {
                            SheetOverlay wire = PhysicsSheet(copy.models[model], at.frame, height);
                            posed.edges.insert(posed.edges.end(), wire.edges.begin(), wire.edges.end());
                            posed.labels = std::move(wire.labels);
                        }
                        if (trail)
                            DrawTrail(posed, path, TrailPoint(*trail, at));
                        r.tileOverlays.push_back(std::move(posed));
                    }
                }
            }
            if (!agent.Spawn(*doc, *s, std::move(copy)))
                return "The agent's copy of the model did not spawn; nothing was rendered.";
            r.scene = agent.Scene();
            r.actor = agent.Actor();
            if (weights) {
                const renderer::model::Actor* actor = app.Service().SceneAt(agent.Scene()).Actors().Find(agent.Actor());
                const i32 node = actor ? copyDrawn.RendererNode(*actor, weightBone) : -1;
                if (node < 0)
                    return "That bone draws no weights: the drawn profile writes no such bone.";
                renderer::core::WeightView view;
                view.mode = renderer::core::WeightViewMode::Bone;
                view.node = node;
                view.opacity = 0.9f;
                view.points = renderer::core::WeightPoints::None;
                app.Service().SetWeightView(agent.Actor(), view);
            }
            if (poseSheet) {
                const std::string clip = staged.name;
                const std::vector<edit::PoseSheetTile> tiles = staged.tiles;
                r.prepareTile = [&agent, clip, tiles](usize tile) {
                    agent.Pose(tile < tiles.size() ? clip : std::string(), tile < tiles.size() ? tiles[tile].ms : 0);
                };
            } else if (!strip.empty()) {
                const std::vector<StripRow> rows = strip;
                r.prepareTile = [&agent, rows](usize tile) {
                    usize at = tile;
                    for (const StripRow& row : rows) {
                        if (at < row.times.size()) {
                            agent.Pose(row.name, static_cast<i32>(row.times[at]));
                            return;
                        }
                        at -= row.times.size();
                    }
                    agent.Pose(std::string(), 0);
                };
            } else {
                for (ViewSpec& view : r.views)
                    view.label = (view.label.empty() ? view.name : view.label) + suffix;
                agent.Pose(std::string(), 0);
            }
            return {};
        };
        if (!then) {
            if (const std::string error = stage(s->Document(), request, ""); !error.empty())
                return ErrorResult(error);
            const Sheet sheet = host->Renderer().Render(request);
            if (!sheet.error.empty())
                return ErrorResult("Render failed: " + sheet.error + ".");
            return SheetResult(sheet, doc->title, shading, "");
        }
        // The checkpoint first; then now, from the cameras it was drawn with
        // (9.4). A strip's rows stack, the checkpoint's above.
        if (!strip.empty() && strip.size() == 1)
            request.columns = static_cast<i32>(strip.front().times.size());
        SheetRequest before = request;
        if (const std::string error = stage(*then, before, " " + compareId); !error.empty())
            return ErrorResult(error);
        const Sheet left = host->Renderer().Render(before);
        if (!left.error.empty())
            return ErrorResult("Render failed: " + left.error + ".");
        SheetRequest after = request;
        if (const std::string error = stage(s->Document(), after, " now"); !error.empty())
            return ErrorResult(error);
        for (usize i = 0; i < after.views.size() && i < left.tiles.size(); ++i) {
            ViewSpec& view = after.views[i];
            view.label = view.label.empty() ? view.name : view.label;
            view.name.clear();
            view.eye = left.tiles[i].eye;
            view.target = left.tiles[i].target;
        }
        const Sheet right = host->Renderer().Render(after);
        if (!right.error.empty())
            return ErrorResult("Render failed: " + right.error + ".");
        const bool below = !strip.empty();
        const Sheet both = SideBySide(left, right, below);
        if (!both.error.empty())
            return ErrorResult("Render failed: " + both.error + ".");
        json::Value structured = json::Value::object();
        structured.set("compare", Str(compareId));
        return SheetResult(both, doc->title, shading,
                           below ? "Above: checkpoint " + compareId + "; below: now, from the same cameras. "
                                 : "Left: checkpoint " + compareId + "; right: now, from the same cameras. ",
                           std::move(structured));
    };
    return outcome;
}

ToolOutcome RunPhysicsTestStrip(ToolContext& context, const json::Value& commandArgs) {
    ToolOutcome outcome;
    ViewerApp& app = context.app;
    edit::EditSession* session = app.Edit().Session();
    if (!session || !app.Documents().Active()) {
        outcome.result = ErrorResult("physics_sim test with render needs a document in Edit Mode.");
        return outcome;
    }
    if (session->Stale())
        app.Edit().RebuildNow();
    const u32 frames = std::clamp(commandArgs.u32Of("frames", 8), 1u, 16u);
    std::vector<edit::NodePose> poses;
    std::vector<u32> times;
    edit::commands::CommandResult ran = edit::commands::RunPhysicsTest(*session, commandArgs, frames, &poses, &times);
    if (!ran.ok) {
        outcome.result = ErrorResult(ran.error);
        return outcome;
    }
    const u32 model = session->ModelIndex();
    // One camera round the rest and every pose the run drew.
    std::optional<std::pair<Vector3f, Vector3f>> box = GeometryBounds(*session);
    std::optional<std::pair<Vector3f, Vector3f>> moved;
    for (const edit::NodePose& pose : poses)
        for (const Matrix44f& frame : pose.frame)
            Grow(moved, OriginOf(frame));
    if (moved)
        box = Union(box, Padded(*moved));
    SheetRequest request;
    request.views.push_back(ViewSpec{commandArgs.stringOf("view").empty() ? "left" : commandArgs.stringOf("view"), {},
                                     {}, {}});
    request.shading = AgentShading::Clay;
    request.frame = box;
    request.refit = false;
    McpHost* host = &context.host;
    outcome.render = [&app, host, request, poses = std::move(poses), times = std::move(times), model,
                      ran = std::move(ran)]() mutable -> ToolResult {
        Document* doc = app.Documents().Active();
        edit::EditSession* s = app.Edit().Session();
        if (!doc || !s)
            return ErrorResult("The document left Edit Mode before it could be rendered.");
        wem::Document copy = s->Document();
        edit::DrawnFile copyDrawn;
        copyDrawn.MapNodes(copy, model, s->DrawnProfile());
        const f32 height = request.frame ? request.frame->second.z - request.frame->first.z : 100.0f;
        const ViewSpec view = request.views.front();
        request.views.clear();
        for (usize i = 0; i < poses.size(); ++i) {
            ViewSpec one = view;
            one.label = std::to_string(i < times.size() ? times[i] : 0) + " ms";
            request.views.push_back(one);
            request.tileOverlays.push_back(PhysicsSheet(copy.models[model], poses[i].frame, height));
        }
        AgentScene& agent = host->Scene();
        if (!agent.Spawn(*doc, *s, std::move(copy)))
            return ErrorResult("The agent's copy of the model did not spawn; nothing was rendered.");
        request.scene = agent.Scene();
        request.actor = agent.Actor();
        const renderer::model::Actor* actor = app.Service().SceneAt(agent.Scene()).Actors().Find(agent.Actor());
        if (!actor)
            return ErrorResult("The agent's copy of the model did not spawn; nothing was rendered.");
        const std::vector<i32> targets = copyDrawn.Targets(*actor);
        // Each tile's simulated pose, as the pose feed writes one onto the actor.
        std::vector<std::vector<NodeOverride>> overrides;
        for (const edit::NodePose& pose : poses)
            overrides.push_back(copyDrawn.PoseOverrides(s->Document(), model, pose, targets));
        request.prepareTile = [&agent, overrides = std::move(overrides)](usize tile) {
            agent.Pose(std::string(), 0,
                       tile < overrides.size() ? std::span<const NodeOverride>(overrides[tile])
                                               : std::span<const NodeOverride>());
        };
        const Sheet sheet = host->Renderer().Render(request);
        if (!sheet.error.empty())
            return ErrorResult("Render failed: " + sheet.error + ".");
        return SheetResult(sheet, doc->title, "physics", ran.text + " ", std::move(ran.data));
    };
    return outcome;
}

// ---- effect_forecast (EDIT_MODE_SC2_EFFECTS_PLAN.md X8, C18) ------------------

ToolOutcome RunEffectForecast(ToolContext& context) {
    ToolOutcome outcome;
    ViewerApp& app = context.app;
    edit::EditSession* session = app.Edit().Session();
    if (!app.Documents().Active() || !session) {
        outcome.result = ErrorResult("No document is in Edit Mode; there is nothing to forecast.");
        return outcome;
    }
    const json::Value& args = context.args;
    const edit::HandleTable::Lookup found = session->Handles().Resolve(edit::HandleKind::Node, args.stringOf("effect"));
    if (!found.Found()) {
        outcome.result = ErrorResult("effect: " + found.error);
        return outcome;
    }
    const u32 node = found.index;
    const u32 model = session->ModelIndex();
    const auto* trail =
        std::get_if<wem::Sc2RibbonEmitterPayload>(&session->Document().models[model].nodes.nodes[node].payload);
    if (!trail || !trail->splinePoints.empty()) {
        outcome.result = ErrorResult("effect: " + args.stringOf("effect") +
                                     " is no StarCraft II ribbon without a spline; a spline is drawn whole each frame "
                                     "and has nothing to forecast.");
        return outcome;
    }
    const std::string clip = args.stringOf("clip");
    const i32 timeMs = static_cast<i32>(std::lround(std::max(args.numberOf("time_s", 1.0), 0.0) * 1000.0));
    const bool lengthEnded = trail->cullMethod == wem::Sc2RibbonCull::Length;
    const f32 seconds = edit::ForecastWindowSeconds(lengthEnded, trail->lifetime.initValue, trail->maxLength.initValue,
                                                    trail->initialSpeed.initValue, 0.0f);
    const f32 lifetime = trail->lifetime.initValue;
    const f32 maxLength = trail->maxLength.initValue;
    McpHost* host = &context.host;
    outcome.render = [&app, host, node, model, clip, timeMs, seconds, lengthEnded, lifetime,
                      maxLength]() -> ToolResult {
        Document* doc = app.Documents().Active();
        edit::EditSession* s = app.Edit().Session();
        if (!doc || !s)
            return ErrorResult("The document left Edit Mode before the trail could be forecast.");
        const wem::CoordSpace space = s->Document().space;
        AgentScene& agent = host->Scene();
        if (!agent.Spawn(*doc, *s, s->Document()))
            return ErrorResult("The agent's copy of the model did not spawn; nothing was forecast.");
        agent.Pose(clip, timeMs);
        renderer::RenderService& service = app.Service();
        const renderer::model::Actor* actor = service.SceneAt(agent.Scene()).Actors().Find(agent.Actor());
        const auto* m3 = actor ? dynamic_cast<const io::M3ModelAdapter*>(actor->animation.Source().get()) : nullptr;
        if (!m3)
            return ErrorResult("The agent's copy of the model is no StarCraft II model; nothing was forecast.");
        const u32 emitter = edit::M3DrawnEmitter(m3->DrawnMap().get(), node);
        renderer::ribbon::ForecastRequest request;
        request.steps = edit::ForecastSteps(60, edit::EffectStepsTo(60, timeMs), seconds, false);
        request.endWallMs = timeMs;
        renderer::ribbon::RibbonForecast forecast;
        if (emitter == wem::kInvalidIndex ||
            !service.ForecastRibbon(agent.Scene(), agent.Actor(), static_cast<i32>(emitter), request, forecast))
            return ErrorResult("The game holds no trail for that node in the agent's copy; nothing was forecast.");

        // Back into document space, as every other tool answers.
        const Matrix44f toDocument =
            Matrix44f::inverse(edit::DocumentToRender(actor->worldTransform, actor->worldScale, space));
        const f32 unit = actor->worldScale > 0.0f ? actor->worldScale : 1.0f;
        json::Value nodes = json::Value::array();
        usize kept = 0;
        for (const renderer::ribbon::ForecastNode& n : forecast.nodes) {
            json::Value row = json::Value::object();
            row.set("position", Vec(transform_point(n.position, toDocument)));
            row.set("half_width", Round(n.halfWidth / unit));
            row.set("age", Round(n.age));
            if (n.extended)
                row.set("extended", json::Value::boolean(true));
            else
                ++kept;
            nodes.push(std::move(row));
        }
        const usize count = forecast.nodes.size();
        f32 length = 0.0f;
        for (usize i = 1; i < count; ++i)
            if (!forecast.nodes[i - 1].extended)
                length += (forecast.nodes[i].position - forecast.nodes[i - 1].position).length();
        f32 reach = 0.0f;
        for (const renderer::ribbon::ForecastNode& n : forecast.nodes)
            if (!n.extended && count)
                reach = std::max(reach, (n.position - forecast.nodes.back().position).length());
        const usize triangles =
            (kept > 0 ? kept - 1 : 0) * 2 * (forecast.section.tube ? static_cast<usize>(forecast.section.ringEdges) : 1);
        static constexpr const char* kTechniques[] = {"analytic", "spline", "analytic (length-ended)",
                                                      "analytic (accurate tangents)", "stepped"};
        json::Value reasons = json::Value::array();
        static constexpr std::pair<u32, const char*> kReasons[] = {
            {renderer::ribbon::kForecastForceCpu, "forced to the CPU"},
            {renderer::ribbon::kForecastNoise, "noise"},
            {renderer::ribbon::kForecastForces, "force fields"},
            {renderer::ribbon::kForecastTerrain, "terrain"},
            {renderer::ribbon::kForecastObjects, "objects"},
            {renderer::ribbon::kForecastLengthAndTime, "length and time"},
            {renderer::ribbon::kForecastTangents, "accurate tangents"},
            {renderer::ribbon::kForecastLength, "length-ended"},
        };
        for (const auto& [bit, name] : kReasons)
            if (forecast.reasons & bit)
                reasons.push(Str(name));
        json::Value out = json::Value::object();
        out.set("nodes", std::move(nodes));
        if (forecast.cut >= 0) {
            json::Value cut = json::Value::object();
            cut.set("node", Num(forecast.cut));
            cut.set("position", Vec(transform_point(forecast.cutPoint, toDocument)));
            out.set("cut", std::move(cut));
        }
        out.set("segments", Num(static_cast<f64>(kept)));
        out.set("triangles", Num(static_cast<f64>(triangles)));
        out.set("length", Round(length / unit));
        out.set("reach", Round(reach / unit));
        out.set("technique", Str(kTechniques[std::min<usize>(static_cast<usize>(forecast.technique), 4)]));
        out.set("reasons", std::move(reasons));
        out.set("window_s", Round(seconds));

        // What the forecast finds (X8b), from the record's own values.
        const auto& rib = std::get<wem::Sc2RibbonEmitterPayload>(s->Document().models[model].nodes.nodes[node].payload);
        edit::TrailFacts facts;
        facts.lengthEnded = lengthEnded;
        facts.lifetime = lifetime;
        facts.maxLength = maxLength;
        facts.divisions = rib.divisions;
        renderer::EffectInspect placed;
        if (service.InspectEmitter(agent.Scene(), agent.Actor(), renderer::EffectKind::Ribbon, static_cast<i32>(emitter),
                                   Matrix44f::identity(), 0, placed))
            facts.rowScale = std::max(renderer::ribbon::MaxRowLength(placed.emitterWorld), 1e-6f);
        const wem::Sc2Variation* waves[] = {&rib.yaw, &rib.pitch, &rib.speed, &rib.size, &rib.alpha};
        for (usize c = 0; c < std::size(waves); ++c)
            facts.waves[c] = {waves[c]->type, waves[c]->amplitude.initValue, waves[c]->frequency.initValue,
                              rib.overlay.initValue};
        facts.billboard = forecast.section.xsec == decltype(forecast.section.xsec)::Billboard;
        facts.twisted = rib.rotationAnimation.initValue.z != 0.0f;
        static constexpr const char* kKinds[] = {"coarse", "edge_on", "faceted", "short_of_length", "nothing_to_draw",
                                                 "billboard_twist"};
        static constexpr const char* kChannels[] = {"yaw", "pitch", "speed", "size", "alpha"};
        json::Value findings = json::Value::array();
        std::string named;
        for (const edit::TrailFinding& x : edit::FindTrail(forecast, facts)) {
            json::Value row = json::Value::object();
            row.set("kind", Str(kKinds[static_cast<usize>(x.kind)]));
            switch (x.kind) {
            case edit::TrailFindingKind::Coarse:
                row.set("wave", Str(kChannels[std::min<usize>(x.channel, 4)]));
                row.set("segments_a_cycle", Round(x.measure));
                row.set("aliased", json::Value::boolean(x.aliased));
                row.set("fix_divisions", Round(x.fix));
                break;
            case edit::TrailFindingKind::EdgeOn:
                row.set("share_of_length", Round(x.measure));
                row.set("fix_flag", Num(static_cast<f64>(edit::kAccurateTangents)));
                break;
            case edit::TrailFindingKind::Faceted:
                row.set("segments", Round(x.measure));
                row.set("fix_divisions", Round(x.fix));
                break;
            case edit::TrailFindingKind::ShortOfLength:
                row.set("reach", Round(x.measure));
                row.set("fix_max_length", Round(x.fix));
                break;
            default:
                break;
            }
            named += std::string(named.empty() ? " Finds: " : ", ") + kKinds[static_cast<usize>(x.kind)];
            findings.push(std::move(row));
        }
        out.set("findings", std::move(findings));
        if (!named.empty())
            named += ".";
        char text[320];
        std::snprintf(text, sizeof(text),
                      "%zu segments, %zu triangles; %s %.3f, reach %.3f, from a %.2f s window; %s.%s", kept, triangles,
                      lengthEnded ? "length" : "life", static_cast<double>(lengthEnded ? maxLength : lifetime),
                      static_cast<double>(reach / unit), static_cast<double>(seconds),
                      kTechniques[std::min<usize>(static_cast<usize>(forecast.technique), 4)],
                      count < 2 ? " Nothing to draw: give the trail a motion or a launch." : "");
        return TextResult(std::string(text) + named, std::move(out));
    };
    return outcome;
}

} // namespace whiteout::flakes::mcp
