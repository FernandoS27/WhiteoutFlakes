// The read-only tools (MCP_SERVER_PLAN.md M0.6): editor_status, scene_query
// and render. Nothing here writes the document.

#include "mcp/tools.h"

#include "app/viewer_app.h"
#include "edit/edit_session.h"
#include "edit/euler.h"
#include "edit/handle_table.h"
#include "mcp/agent_render.h"
#include "mcp/base64.h"
#include "mcp/agent_scene.h"
#include "mcp/uv_layout.h"
#include "edit/commands/element_offer.h"
#include "edit/pose_sheet.h"
#include "edit/skin_pose.h"

#include <whiteout/models/wem/converters.h>
#include "renderer/core/weight_slots.h"
#include "documents/playback_controller.h"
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
    switch (w) {
    case Workspace::Preview:
        return "preview";
    case Workspace::Nodes:
        return "nodes";
    case Workspace::Materials:
        return "materials";
    case Workspace::Animations:
        return "animations";
    case Workspace::Mesh:
        return "mesh";
    case Workspace::Skin:
        return "skin";
    case Workspace::Profiles:
        return "profiles";
    case Workspace::Uv:
        return "uv";
    case Workspace::Workshop:
        return "workshop";
    case Workspace::Physics:
        return "physics";
    case Workspace::Effects:
        return "effects";
    }
    return "?";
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
    default:
        return "";
    }
}

json::Value Axes(wem::CoordSpace space) {
    json::Value axes = json::Value::object();
    const bool blizzard = space == wem::CoordSpace::Blizzard;
    axes.set("forward", Str(blizzard ? "+X" : "-Y"));
    axes.set("left", Str(blizzard ? "+Y" : "+X"));
    axes.set("up", Str("+Z"));
    return axes;
}

/// The node kinds `scene_query`'s `node_kind` names.
const char* NodeKindGroup(wem::NodeKind kind) {
    switch (kind) {
    case wem::NodeKind::Bone:
        return "bone";
    case wem::NodeKind::Helper:
        return "helper";
    case wem::NodeKind::Attachment:
        return "attachment";
    case wem::NodeKind::Light:
        return "light";
    case wem::NodeKind::Camera:
        return "camera";
    case wem::NodeKind::Event:
        return "event";
    case wem::NodeKind::CollisionShape:
        return "collision";
    case wem::NodeKind::ParticleEmitter:
    case wem::NodeKind::RibbonEmitter:
    case wem::NodeKind::Wc3ParticleEmitter1:
    case wem::NodeKind::Wc3ParticleEmitter2:
    case wem::NodeKind::Wc3RibbonEmitter:
    case wem::NodeKind::Sc2ParticleEmitter:
    case wem::NodeKind::Sc2RibbonEmitter:
    case wem::NodeKind::Wc3CornEmitter:
    case wem::NodeKind::M2ParticleEmitter:
        return "emitter";
    default:
        return "other";
    }
}

const char* SideName(wem::RigSide side) {
    switch (side) {
    case wem::RigSide::Left:
        return "left";
    case wem::RigSide::Right:
        return "right";
    default:
        return "centre";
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

std::vector<std::string> StringList(const json::Value& array) {
    std::vector<std::string> out;
    for (usize i = 0; i < array.size(); ++i)
        out.push_back(array.at(i).asString());
    return out;
}

bool Wants(const std::vector<std::string>& fields, std::string_view field) {
    return std::find(fields.begin(), fields.end(), field) != fields.end();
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

} // namespace

// ---- editor_status ---------------------------------------------------------------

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
    a.set("workspace", Str(WorkspaceName(active->state.workspace)));
    const edit::EditSession* session = app.Edit().Session();
    const edit::EditRefusal refusal = app.Edit().Refusal();
    a.set("edit_mode", json::Value::boolean(session != nullptr));
    if (!session)
        a.set("cannot_edit_because", refusal == edit::EditRefusal::None ? json::Value{} : Str(RefusalText(refusal)));
    if (session) {
        const wem::Document& document = session->Document();
        a.set("profile", Str(wem::ToString(session->Profile())));
        json::Value doc = json::Value::object();
        doc.set("name", Str(document.name));
        doc.set("space", Str(wem::ToString(document.space)));
        doc.set("axes", Axes(document.space));
        doc.set("unit_scale", Num(document.unitScale));
        if (session->ModelIndex() < document.models.size()) {
            const wem::Model& model = document.models[session->ModelIndex()];
            doc.set("nodes", Num(model.nodes.size()));
            doc.set("meshes", Num(static_cast<f64>(model.meshes.size())));
            doc.set("materials", Num(static_cast<f64>(model.materialSlots.size())));
        }
        doc.set("textures", Num(static_cast<f64>(document.textures.size())));
        doc.set("clips", Num(static_cast<f64>(document.clips.size())));
        a.set("document", std::move(doc));

        json::Value journal = json::Value::object();
        journal.set("entries", Num(static_cast<f64>(session->JournalSize())));
        journal.set("cursor", Num(static_cast<f64>(session->JournalCursor())));
        journal.set("can_undo", json::Value::boolean(session->CanUndo()));
        journal.set("can_redo", json::Value::boolean(session->CanRedo()));
        journal.set("revision", Num(session->Revision()));
        a.set("journal", std::move(journal));

        json::Value selection = json::Value::object();
        selection.set("nodes", Num(static_cast<f64>(session->Selection().Count())));
        selection.set("meshes", Num(static_cast<f64>(session->MeshPicks().Count())));
        const auto [elements, meshes] = session->ElementPicks().CountAt(session->Level());
        selection.set("elements", Num(static_cast<f64>(elements)));
        selection.set("skin_vertices", Num(static_cast<f64>(session->SkinPicks().VertexCount())));
        a.set("selection", std::move(selection));
        a.set("unsaved", json::Value::boolean(session->Unsaved()));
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

    text = "Active: '" + active->title + "' (" + WorkspaceName(active->state.workspace) + ", " +
           (session ? "Edit Mode" : "Preview") + "). " + std::to_string(documents.Count()) + " document(s) open.";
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
    const wem::Document& document = session->Document();
    const u32 modelIndex = session->ModelIndex();
    if (modelIndex >= document.models.size()) {
        outcome.result = ErrorResult("The document holds no model; doc_new makes one.");
        return outcome;
    }
    const wem::Model& model = document.models[modelIndex];
    const json::Value& args = context.args;
    const std::string kind = args.stringOf("kind");
    const std::string pattern = args.stringOf("name");
    const u32 limit = args.find("limit") ? args.u32Of("limit") : 200u;
    u32 start = 0;
    if (const json::Value* cursor = args.find("cursor")) {
        const std::string& text = cursor->asString();
        if (text.empty() || text.find_first_not_of("0123456789") != std::string::npos) {
            outcome.result = ErrorResult("cursor '" + text + "' is not one this tool returned; omit it for page 1.");
            return outcome;
        }
        start = static_cast<u32>(std::strtoul(text.c_str(), nullptr, 10));
    }
    std::vector<std::string> fields = args.find("fields") ? StringList(*args.find("fields")) : std::vector<std::string>{};

    // Each kind's columns: what is returned by default, and what may be asked.
    struct Columns {
        std::vector<std::string> defaults;
        std::vector<std::string> known;
    };
    Columns columns;
    edit::HandleKind handleKind = edit::HandleKind::Node;
    usize count = 0;
    if (kind == "nodes") {
        columns = {{"handle", "kind", "parent", "world"},
                   {"handle", "index", "name", "kind", "parent", "world", "local", "rig", "children", "profiles"}};
        count = model.nodes.size();
    } else if (kind == "meshes") {
        columns = {{"handle", "vertices", "faces", "materials", "bounds"},
                   {"handle", "index", "name", "vertices", "faces", "sections", "materials", "bounds", "skinned",
                    "topology_rev"}};
        handleKind = edit::HandleKind::Mesh;
        count = model.meshes.size();
    } else if (kind == "materials") {
        columns = {{"handle", "meshes"}, {"handle", "index", "name", "meshes"}};
        handleKind = edit::HandleKind::Material;
        count = model.materialSlots.size();
    } else if (kind == "textures") {
        columns = {{"handle", "path", "replaceable"}, {"handle", "index", "path", "replaceable"}};
        handleKind = edit::HandleKind::Texture;
        count = document.textures.size();
    } else if (kind == "clips") {
        columns = {{"handle", "duration_ms", "looping", "global"},
                   {"handle", "index", "name", "duration_ms", "looping", "global", "tracks", "events"}};
        handleKind = edit::HandleKind::Clip;
        count = document.clips.size();
    } else {
        columns = {{"node", "channel", "keys", "interpolation"}, {"node", "channel", "keys", "interpolation", "times_ms"}};
    }
    if (fields.empty())
        fields = columns.defaults;
    std::vector<std::string> unknown;
    for (const std::string& f : fields)
        if (!Wants(columns.known, f))
            unknown.push_back(f);
    if (!unknown.empty()) {
        std::string known;
        for (const std::string& f : columns.known)
            known += (known.empty() ? "" : ", ") + f;
        outcome.result = ErrorResult("Unknown field '" + unknown.front() + "' for " + kind + "; known: " + known + ".");
        return outcome;
    }

    const std::vector<std::string>& nodeHandles = session->Handles().Of(edit::HandleKind::Node);
    json::Value items = json::Value::array();
    usize matched = 0;
    u32 emitted = 0;
    u32 next = 0;
    const auto take = [&](json::Value item) {
        if (matched++ < start)
            return true;
        if (emitted >= limit) {
            next = static_cast<u32>(matched - 1);
            return false;
        }
        items.push(std::move(item));
        ++emitted;
        return true;
    };

    if (kind == "tracks") {
        const std::string clipHandle = args.stringOf("clip");
        const std::vector<std::string>& clips = session->Handles().Of(edit::HandleKind::Clip);
        const auto it = std::find(clips.begin(), clips.end(), clipHandle);
        if (clipHandle.empty() || it == clips.end()) {
            outcome.result = ErrorResult("tracks needs `clip`: one of the clip handles scene_query {\"kind\":\"clips\"} "
                                         "lists" + (clipHandle.empty() ? std::string(".") : "; '" + clipHandle + "' is not one."));
            return outcome;
        }
        const wem::Clip& clip = document.clips[static_cast<usize>(it - clips.begin())];
        for (const wem::SubTrackContainer& container : clip.containers)
            for (const wem::SubTrack& track : container.subTracks) {
                const wem::AnimChannel* channel = model.animChannels.find(track.channel);
                if (!channel || channel->target.kind != wem::TrackTarget::Kind::Node)
                    continue;
                const u32 node = channel->target.node;
                const std::string nodeHandle = node < nodeHandles.size() ? nodeHandles[node] : "?";
                if (!pattern.empty() && !edit::GlobMatch(pattern, nodeHandle))
                    continue;
                json::Value item = json::Value::object();
                if (Wants(fields, "node"))
                    item.set("node", Str(nodeHandle));
                if (Wants(fields, "channel"))
                    item.set("channel", Str(wem::ToString(channel->target.channel)));
                if (Wants(fields, "keys"))
                    item.set("keys", Num(static_cast<f64>(track.times.size())));
                if (Wants(fields, "interpolation"))
                    item.set("interpolation", Str(wem::ToString(track.interp)));
                if (Wants(fields, "times_ms")) {
                    json::Value times = json::Value::array();
                    for (f32 t : track.times)
                        times.push(Num(std::round(static_cast<f64>(t) * 1000.0)));
                    item.set("times_ms", std::move(times));
                }
                if (!take(std::move(item)))
                    break;
            }
    } else {
        const std::vector<std::string>& handles = session->Handles().Of(handleKind);
        const std::string nodeKind = args.stringOf("node_kind");
        const std::string side = args.stringOf("rig_side");
        // Which meshes wear each material slot, for the materials and meshes columns.
        std::vector<std::vector<u32>> slotMeshes(model.materialSlots.size());
        for (u32 m = 0; m < model.meshes.size(); ++m)
            for (const wem::MeshSection& section : model.meshes[m].sections)
                if (section.materialSlot < slotMeshes.size() &&
                    std::find(slotMeshes[section.materialSlot].begin(), slotMeshes[section.materialSlot].end(), m) ==
                        slotMeshes[section.materialSlot].end())
                    slotMeshes[section.materialSlot].push_back(m);
        const std::vector<std::string>& meshHandles = session->Handles().Of(edit::HandleKind::Mesh);
        const std::vector<std::string>& materialHandles = session->Handles().Of(edit::HandleKind::Material);

        for (u32 i = 0; i < count; ++i) {
            if (!pattern.empty() && !edit::GlobMatch(pattern, handles[i]))
                continue;
            json::Value item = json::Value::object();
            if (Wants(fields, "handle"))
                item.set("handle", Str(handles[i]));
            if (Wants(fields, "index"))
                item.set("index", Num(i));
            if (kind == "nodes") {
                const wem::Node& node = model.nodes.nodes[i];
                if (node.removed)
                    continue;
                if (!nodeKind.empty() && nodeKind != NodeKindGroup(node.kind))
                    continue;
                if (!side.empty() && side != SideName(node.rig.side))
                    continue;
                if (Wants(fields, "name"))
                    item.set("name", Str(node.name));
                if (Wants(fields, "kind"))
                    item.set("kind", Str(NodeKindGroup(node.kind)));
                if (Wants(fields, "parent"))
                    item.set("parent", node.parent < nodeHandles.size() ? Str(nodeHandles[node.parent]) : json::Value{});
                if (Wants(fields, "world"))
                    item.set("world", Vec(model.nodes.worldBind(i).translation));
                if (Wants(fields, "local")) {
                    json::Value local = json::Value::object();
                    local.set("translate", Vec(node.local.translation));
                    local.set("rotate_deg", Vec(edit::EulerDegFromQuaternion(node.local.rotation)));
                    local.set("scale", Vec(node.local.scale));
                    item.set("local", std::move(local));
                }
                if (Wants(fields, "rig")) {
                    if (node.rig.empty()) {
                        item.set("rig", json::Value{});
                    } else {
                        json::Value rig = json::Value::object();
                        rig.set("role", Str(wem::ToString(node.rig.role)));
                        rig.set("side", Str(SideName(node.rig.side)));
                        rig.set("limb", Str(wem::ToString(node.rig.limb)));
                        item.set("rig", std::move(rig));
                    }
                }
                if (Wants(fields, "children")) {
                    u32 children = 0;
                    for (const wem::Node& other : model.nodes.nodes)
                        children += other.parent == i && !other.removed ? 1u : 0u;
                    item.set("children", Num(children));
                }
                if (Wants(fields, "profiles"))
                    item.set("profiles", Num(static_cast<f64>(static_cast<u32>(node.profiles))));
            } else if (kind == "meshes") {
                const wem::Mesh& mesh = model.meshes[i];
                if (Wants(fields, "name"))
                    item.set("name", Str(mesh.name));
                if (Wants(fields, "vertices"))
                    item.set("vertices", Num(mesh.vertexCount()));
                if (Wants(fields, "faces"))
                    item.set("faces", Num(mesh.faceCount()));
                if (Wants(fields, "sections"))
                    item.set("sections", Num(static_cast<f64>(mesh.sections.size())));
                if (Wants(fields, "materials")) {
                    json::Value materials = json::Value::array();
                    for (const wem::MeshSection& section : mesh.sections)
                        materials.push(section.materialSlot < materialHandles.size()
                                           ? Str(materialHandles[section.materialSlot])
                                           : json::Value{});
                    item.set("materials", std::move(materials));
                }
                if (Wants(fields, "bounds")) {
                    json::Value bounds = json::Value::object();
                    bounds.set("min", Vec(mesh.bounds.minimum));
                    bounds.set("max", Vec(mesh.bounds.maximum));
                    item.set("bounds", std::move(bounds));
                }
                if (Wants(fields, "skinned"))
                    item.set("skinned", json::Value::boolean(!mesh.skin.empty()));
                if (Wants(fields, "topology_rev"))
                    item.set("topology_rev", Num(session->TopologyNumbering(i)));
            } else if (kind == "materials") {
                if (Wants(fields, "name"))
                    item.set("name", Str(model.materialSlots[i]));
                if (Wants(fields, "meshes")) {
                    json::Value meshes = json::Value::array();
                    for (u32 m : slotMeshes[i])
                        meshes.push(Str(meshHandles[m]));
                    item.set("meshes", std::move(meshes));
                }
            } else if (kind == "textures") {
                const wem::TextureRef& texture = document.textures[i];
                if (Wants(fields, "path"))
                    item.set("path", Str(texture.path));
                if (Wants(fields, "replaceable"))
                    item.set("replaceable", Num(texture.replaceableId));
            } else if (kind == "clips") {
                const wem::Clip& clip = document.clips[i];
                if (Wants(fields, "name"))
                    item.set("name", Str(clip.name));
                if (Wants(fields, "duration_ms"))
                    item.set("duration_ms", Num(std::round(static_cast<f64>(clip.duration) * 1000.0)));
                if (Wants(fields, "looping"))
                    item.set("looping", json::Value::boolean(clip.looping));
                if (Wants(fields, "global"))
                    item.set("global", json::Value::boolean(wem::IsGlobalLoop(clip)));
                if (Wants(fields, "tracks")) {
                    usize tracks = 0;
                    for (const wem::SubTrackContainer& container : clip.containers)
                        tracks += container.subTracks.size();
                    item.set("tracks", Num(static_cast<f64>(tracks)));
                }
                if (Wants(fields, "events"))
                    item.set("events", Num(static_cast<f64>(clip.events.size())));
            }
            if (!take(std::move(item)))
                break;
        }
    }

    json::Value out = json::Value::object();
    out.set("kind", Str(kind));
    out.set("items", std::move(items));
    if (next)
        out.set("next_cursor", Str(std::to_string(next)));
    std::string text = "Returned " + std::to_string(emitted) + " " + kind;
    if (!pattern.empty())
        text += " matching '" + pattern + "'";
    text += next ? " (more: pass cursor \"" + std::to_string(next) + "\")." : ".";
    text += " Document axes: +X forward, +Y left, +Z up.";
    outcome.result = TextResult(text, std::move(out));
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
                grow(model.meshes[m].bounds.minimum);
                grow(model.meshes[m].bounds.maximum);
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
    request.shading = shading == "clay" || shading == "selection" || shading == "weights" ? AgentShading::Clay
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
    const bool filmstrip = args.find("clip") != nullptr;
    // A pose, a clip's frames or a weight view is drawn on the agent's own copy
    // (C12): the user's actor keeps its clip, its time and its picture.
    const bool privateScene = poseSheet || weights || filmstrip;
    u32 weightBone = wem::kInvalidNode;
    u32 stripClip = wem::kInvalidIndex;
    std::string stripName;
    std::vector<u32> stripTimes;

    // A render never shows a stale picture: the actor catches up first (R§5.5).
    if (edit::EditSession* session = app.Edit().Session()) {
        if (session->Stale())
            app.Edit().RebuildNow();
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
        if (filmstrip) {
            const edit::HandleTable::Lookup clip = session->Handles().Resolve(edit::HandleKind::Clip, args.stringOf("clip"));
            if (!clip.Found()) {
                outcome.result = ErrorResult("clip: " + clip.error);
                return outcome;
            }
            const wem::Clip& c = session->Document().clips[clip.index];
            stripClip = clip.index;
            stripName = c.name;
            const u32 duration = static_cast<u32>(std::lround(c.duration * 1000.0f));
            const u32 frames = args.find("frames") ? std::clamp(args.u32Of("frames"), 1u, 16u) : 8u;
            // A loop's last frame is its first: the strip stops a step short of it.
            const u32 steps = c.looping ? frames : (std::max)(frames - 1, 1u);
            for (u32 i = 0; i < frames; ++i)
                stripTimes.push_back(frames == 1 ? 0 : std::min(duration, duration * i / steps));
            if (poseSheet) {
                outcome.result = ErrorResult("Ask for a pose_sheet or a clip's frames, not both.");
                return outcome;
            }
        }
        // The rest pose's bones; a pose sheet and a strip draw each tile's own.
        if (bones && !poseSheet && !filmstrip) {
            std::vector<Vector3f> joints;
            for (const edit::RigSegment& s :
                 edit::RigSegments(session->Document(), session->ModelIndex(), wem::kInvalidIndex, 0, joints))
                request.overlay.edges.push_back({s.from, s.to, {}, SheetOverlay::kBone});
            for (const Vector3f& j : joints)
                request.overlay.points.push_back({j, {}, SheetOverlay::kBone});
        }
    } else if (shading == "selection" || frameSelection || privateScene || bones) {
        outcome.result = ErrorResult("Selection, bones, weights and pose sheets need the document in Edit Mode.");
        return outcome;
    }
    if ((poseSheet || filmstrip) && request.views.size() > 1)
        request.views.resize(1);

    McpHost* host = &context.host;
    outcome.render = [&app, host, request, shading, privateScene, poseSheet, bones, weights, weightBone, filmstrip,
                      stripClip, stripName, stripTimes]() mutable {
        Document* doc = app.Documents().Active();
        if (!doc)
            return ErrorResult("The document closed before it could be rendered.");
        request.scene = doc->scene;
        request.actor = doc->state.focusActor;
        if (privateScene) {
            edit::EditSession* s = app.Edit().Session();
            if (!s)
                return ErrorResult("The document left Edit Mode before it could be rendered.");
            wem::Document copy = s->Document();
            // The copy's own node map: what its spawn numbers the renderer's
            // nodes by, so a bone is found whatever the user's actor last built.
            const std::vector<u32> nodeMap =
                weights ? wem::MdxExportMapOf(copy, s->ModelIndex(), s->DrawnProfile()).nodeObjectId
                        : std::vector<u32>{};
            edit::PoseSheet staged;
            if (poseSheet) {
                staged = edit::StagePoseSheet(copy, s->ModelIndex());
                const ViewSpec view = request.views.front();
                request.views.clear();
                for (const edit::PoseSheetTile& tile : staged.tiles) {
                    ViewSpec one = view;
                    one.label = tile.label;
                    request.views.push_back(one);
                    if (bones) {
                        SheetOverlay posed;
                        std::vector<Vector3f> joints;
                        for (const edit::RigSegment& b : edit::RigSegments(copy, s->ModelIndex(), staged.clip,
                                                                             tile.ms, joints))
                            posed.edges.push_back({b.from, b.to, {}, SheetOverlay::kBone});
                        for (const Vector3f& j : joints)
                            posed.points.push_back({j, {}, SheetOverlay::kBone});
                        request.tileOverlays.push_back(std::move(posed));
                    }
                }
            }
            if (filmstrip) {
                const ViewSpec view = request.views.front();
                request.views.clear();
                for (const u32 ms : stripTimes) {
                    ViewSpec one = view;
                    one.label = std::to_string(ms) + " ms";
                    request.views.push_back(one);
                    if (bones) {
                        SheetOverlay posed;
                        std::vector<Vector3f> joints;
                        for (const edit::RigSegment& b : edit::RigSegments(copy, s->ModelIndex(), stripClip, ms, joints))
                            posed.edges.push_back({b.from, b.to, {}, SheetOverlay::kBone});
                        for (const Vector3f& j : joints)
                            posed.points.push_back({j, {}, SheetOverlay::kBone});
                        request.tileOverlays.push_back(std::move(posed));
                    }
                }
            }
            AgentScene& agent = host->Scene();
            if (!agent.Spawn(*doc, *s, std::move(copy)))
                return ErrorResult("The agent's copy of the model did not spawn; nothing was rendered.");
            request.scene = agent.Scene();
            request.actor = agent.Actor();
            if (weights) {
                const renderer::model::Actor* actor = app.Service().SceneAt(agent.Scene()).Actors().Find(agent.Actor());
                const i32 node = actor ? edit::RendererNodeOf(*actor, nodeMap, weightBone) : -1;
                if (node < 0)
                    return ErrorResult("That bone draws no weights: the drawn profile writes no such bone.");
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
                request.prepareTile = [&agent, clip, tiles](usize tile) {
                    agent.Pose(tile < tiles.size() ? clip : std::string(), tile < tiles.size() ? tiles[tile].ms : 0);
                };
            } else if (filmstrip) {
                request.prepareTile = [&agent, stripName, stripTimes](usize tile) {
                    agent.Pose(stripName, tile < stripTimes.size() ? static_cast<i32>(stripTimes[tile]) : 0);
                };
            } else {
                agent.Pose(std::string(), 0);
            }
        }
        const Sheet sheet = host->Renderer().Render(request);
        if (!sheet.error.empty())
            return ErrorResult("Render failed: " + sheet.error + ".");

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
        std::string text = "Rendered " + std::to_string(sheet.tiles.size()) + " view(s) of '" + doc->title + "' (" +
                           shading + "), " + std::to_string(sheet.width) + "x" + std::to_string(sheet.height) +
                           " in " + std::to_string(sheet.tile) + " px tiles. " + layout +
                           ". Triad: X red (forward), Y green (left), Z blue (up).";
        if (most < 0.005f)
            text += " Every tile is almost empty: the model may be hidden, empty or far smaller than its bounds.";

        ToolResult result = TextResult(text);
        json::Value image = json::Value::object();
        image.set("type", Str("image"));
        image.set("data", json::Value::string(EncodeBase64(sheet.png)));
        image.set("mimeType", Str("image/png"));
        result.content.push(std::move(image));

        json::Value structured = json::Value::object();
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
    };
    return outcome;
}

} // namespace whiteout::flakes::mcp
