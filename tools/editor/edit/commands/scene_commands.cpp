// The session's reads as commands (MCP_NEXT_PLAN.md 3.6): `scene_query`, which
// lists what the document holds, and `document_status`, the session half of
// `editor_status`. Device-free, so an edit_batch op and a script reach them as
// any other command does.

#include "edit/commands/command_args.h"
#include "edit/commands/reflect_json.h"

#include "edit/element_selection.h"
#include "edit/euler.h"
#include "edit/handle_table.h"
#include "edit/pose_metrics.h"
#include "edit/skin_state.h"

#include <whiteout/models/wem/anim/track_read.h>

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::edit::commands {

namespace {

/// Six significant digits are what a model can use; nine are noise it pays for.
json::Value Round(f32 v) {
    const f64 scale = 1e4;
    return Num(std::round(static_cast<f64>(v) * scale) / scale);
}

json::Value Rounded(const Vector3f& v) {
    json::Value out = json::Value::array();
    out.push(Round(v.x));
    out.push(Round(v.y));
    out.push(Round(v.z));
    return out;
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
    case wem::NodeKind::M2RibbonEmitter:
        return "emitter";
    case wem::NodeKind::Wc3FaceFx:
        return "facefx";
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

std::vector<std::string> StringList(const json::Value& array) {
    std::vector<std::string> out;
    for (usize i = 0; i < array.size(); ++i)
        out.push_back(array.at(i).asString());
    return out;
}

bool Wants(const std::vector<std::string>& fields, std::string_view field) {
    return std::find(fields.begin(), fields.end(), field) != fields.end();
}

CommandResult SceneQuery(CommandContext& context, const json::Value& args) {
    const EditSession& session = context.session;
    const wem::Document& document = session.Document();
    const u32 modelIndex = session.ModelIndex();
    if (modelIndex >= document.models.size())
        return CommandResult::Fail("The document holds no model; doc_new makes one.");
    const wem::Model& model = document.models[modelIndex];
    const std::string kind = args.stringOf("kind");
    const std::string pattern = args.stringOf("name");
    const u32 limit = args.find("limit") ? args.u32Of("limit") : 200u;
    u32 start = 0;
    if (const json::Value* cursor = args.find("cursor")) {
        const std::string& text = cursor->asString();
        if (text.empty() || text.find_first_not_of("0123456789") != std::string::npos)
            return CommandResult::Fail("cursor '" + text + "' is not one this tool returned; omit it for page 1.");
        start = static_cast<u32>(std::strtoul(text.c_str(), nullptr, 10));
    }
    std::vector<std::string> fields = args.find("fields") ? StringList(*args.find("fields")) : std::vector<std::string>{};

    // Each kind's columns: what is returned by default, and what may be asked.
    struct Columns {
        std::vector<std::string> defaults;
        std::vector<std::string> known;
    };
    Columns columns;
    HandleKind handleKind = HandleKind::Node;
    usize count = 0;
    if (kind == "nodes") {
        columns = {{"handle", "kind", "parent", "world"},
                   {"handle", "index", "name", "kind", "parent", "world", "local", "rig", "children", "profiles",
                    "conventions"}};
        count = model.nodes.size();
    } else if (kind == "meshes") {
        columns = {{"handle", "vertices", "faces", "materials", "bounds"},
                   {"handle", "index", "name", "vertices", "faces", "sections", "materials", "bounds", "skinned",
                    "topology_rev"}};
        handleKind = HandleKind::Mesh;
        count = model.meshes.size();
    } else if (kind == "materials") {
        columns = {{"handle", "meshes"}, {"handle", "index", "name", "meshes"}};
        handleKind = HandleKind::Material;
        count = model.materialSlots.size();
    } else if (kind == "textures") {
        // Where the viewer found each, beside the path the document names.
        columns = {{"handle", "path", "replaceable", "resolved", "status", "reason"},
                   {"handle", "index", "path", "replaceable", "resolved", "status", "reason"}};
        handleKind = HandleKind::Texture;
        count = document.textures.size();
    } else if (kind == "clips") {
        columns = {{"handle", "duration_ms", "looping", "global"},
                   {"handle", "index", "name", "duration_ms", "looping", "global", "tracks", "events"}};
        handleKind = HandleKind::Clip;
        count = document.clips.size();
    } else if (kind == "stages") {
        columns = {{"index", "name", "kind", "driven", "enabled"}, {"index", "name", "kind", "driven", "enabled", "record"}};
        count = model.poseStages.size();
    } else if (kind == "poses") {
        columns = {{"index", "name", "nodes"}, {"index", "name", "nodes", "node_count"}};
        count = model.poses.size();
    } else {
        columns = {{"node", "target", "sub", "channel", "keys", "interpolation"},
                   {"node", "target", "sub", "channel", "keys", "interpolation", "times_ms"}};
    }
    if (fields.empty())
        fields = columns.defaults;
    for (const std::string& f : fields)
        if (!Wants(columns.known, f))
            return CommandResult::Fail("Unknown field '" + f + "' for " + kind + "; known: " +
                                       reflect_json::Join(columns.known) + ".");

    const std::vector<std::string>& nodeHandles = session.Handles().Of(HandleKind::Node);
    json::Value items = json::Value::array();
    u32 missingTextures = 0;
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
        const std::vector<std::string>& clips = session.Handles().Of(HandleKind::Clip);
        const auto it = std::find(clips.begin(), clips.end(), clipHandle);
        if (clipHandle.empty() || it == clips.end())
            return CommandResult::Fail("tracks needs `clip`: one of the clip handles scene_query {\"kind\":\"clips\"} "
                                       "lists" +
                                       (clipHandle.empty() ? std::string(".") : "; '" + clipHandle + "' is not one."));
        const wem::Clip& clip = document.clips[static_cast<usize>(it - clips.begin())];
        for (const wem::SubTrackContainer& container : clip.containers)
            for (const wem::SubTrack& track : container.subTracks) {
                const wem::AnimChannel* channel = model.animChannels.find(track.channel);
                if (!channel)
                    continue;
                const wem::TrackTarget& target = channel->target;
                const bool onNode = target.kind == wem::TrackTarget::Kind::Node;
                const std::string nodeHandle =
                    onNode && target.node < nodeHandles.size() ? nodeHandles[target.node] : std::string();
                if (!pattern.empty() && (!onNode || !GlobMatch(pattern, nodeHandle)))
                    continue;
                json::Value item = json::Value::object();
                if (Wants(fields, "node"))
                    item.set("node", onNode ? Str(nodeHandle) : json::Value{});
                // A stage's weight and a source's on one node differ only here.
                if (Wants(fields, "target"))
                    item.set("target", Str(wem::ToString(target.kind)));
                if (Wants(fields, "sub"))
                    item.set("sub", Num(target.sub));
                if (Wants(fields, "channel"))
                    item.set("channel", Str(wem::ToString(target.channel)));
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
    } else if (kind == "stages") {
        for (u32 i = 0; i < count; ++i) {
            const wem::PoseStage& stage = model.poseStages[i];
            if (!pattern.empty() && !GlobMatch(pattern, stage.name))
                continue;
            json::Value item = json::Value::object();
            if (Wants(fields, "index"))
                item.set("index", Num(i));
            if (Wants(fields, "name"))
                item.set("name", Str(stage.name));
            if (Wants(fields, "kind"))
                item.set("kind", Str(wem::ToString(stage.kind)));
            if (Wants(fields, "driven")) {
                json::Value driven = json::Value::array();
                for (const u32 node : stage.driven)
                    driven.push(node < nodeHandles.size() ? Str(nodeHandles[node]) : json::Value{});
                item.set("driven", std::move(driven));
            }
            if (Wants(fields, "enabled"))
                item.set("enabled", json::Value::boolean(stage.enabled));
            if (Wants(fields, "record"))
                item.set("record", JsonRead(stage));
            if (!take(std::move(item)))
                break;
        }
    } else if (kind == "poses") {
        // The pose library (EDIT_MODE_ANIMATION_NEXT_PLAN.md P3).
        for (u32 i = 0; i < count; ++i) {
            const wem::SavedPose& pose = model.poses[i];
            if (!pattern.empty() && !GlobMatch(pattern, pose.name))
                continue;
            json::Value item = json::Value::object();
            if (Wants(fields, "index"))
                item.set("index", Num(i));
            if (Wants(fields, "name"))
                item.set("name", Str(pose.name));
            if (Wants(fields, "nodes")) {
                json::Value nodes = json::Value::array();
                for (const u32 node : pose.nodes)
                    nodes.push(node < nodeHandles.size() ? Str(nodeHandles[node]) : json::Value{});
                item.set("nodes", std::move(nodes));
            }
            if (Wants(fields, "node_count"))
                item.set("node_count", Num(static_cast<f64>(pose.nodes.size())));
            if (!take(std::move(item)))
                break;
        }
    } else {
        const std::vector<std::string>& handles = session.Handles().Of(handleKind);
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
        const std::vector<std::string>& meshHandles = session.Handles().Of(HandleKind::Mesh);
        const std::vector<std::string>& materialHandles = session.Handles().Of(HandleKind::Material);

        for (u32 i = 0; i < count; ++i) {
            if (!pattern.empty() && !GlobMatch(pattern, handles[i]))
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
                    item.set("world", Rounded(model.nodes.worldBind(i).translation));
                if (Wants(fields, "local")) {
                    json::Value local = json::Value::object();
                    local.set("translate", Rounded(node.local.translation));
                    local.set("rotate_deg", Rounded(EulerDegFromQuaternion(node.local.rotation)));
                    local.set("scale", Rounded(node.local.scale));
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
                // A bone's length and axis to its child in its own frame; a
                // prop's long axis (MCP_NEXT_PLAN.md 8.4).
                if (Wants(fields, "conventions")) {
                    const BoneConventions c = ConventionsOf(model, i);
                    json::Value conventions = json::Value::object();
                    conventions.set("length", Num(std::round(static_cast<f64>(c.length) * 1000.0) / 1000.0));
                    if (c.axis)
                        conventions.set("axis", Rounded(*c.axis));
                    if (c.longAxis)
                        conventions.set("long_axis", Rounded(*c.longAxis));
                    item.set("conventions", std::move(conventions));
                }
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
                    const wem::Extent box = MeshBox(mesh);
                    json::Value bounds = json::Value::object();
                    bounds.set("min", Rounded(box.minimum));
                    bounds.set("max", Rounded(box.maximum));
                    item.set("bounds", std::move(bounds));
                }
                if (Wants(fields, "skinned"))
                    item.set("skinned", json::Value::boolean(!mesh.skin.empty()));
                if (Wants(fields, "topology_rev"))
                    item.set("topology_rev", Num(session.TopologyNumbering(i)));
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
                const TextureLookupFn& lookup = TextureLookupHook();
                if (lookup && (Wants(fields, "resolved") || Wants(fields, "status") || Wants(fields, "reason"))) {
                    const TextureLookup found = lookup(session, i);
                    if (Wants(fields, "resolved"))
                        item.set("resolved", found.resolved.empty() ? json::Value{} : Str(found.resolved));
                    if (Wants(fields, "status"))
                        item.set("status", Str(found.status));
                    if (Wants(fields, "reason") && !found.reason.empty())
                        item.set("reason", Str(found.reason));
                    missingTextures += found.status == "missing" ? 1u : 0u;
                }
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

    CommandResult result;
    result.data.set("kind", Str(kind));
    result.data.set("items", std::move(items));
    if (next)
        result.data.set("next_cursor", Str(std::to_string(next)));
    std::string text = "Returned " + std::to_string(emitted) + " " + kind;
    if (!pattern.empty())
        text += " matching '" + pattern + "'";
    text += next ? " (more: pass cursor \"" + std::to_string(next) + "\")." : ".";
    if (missingTextures)
        text += " " + std::to_string(missingTextures) + " of them did not load, and draw white: reason says why.";
    text += " Document axes: +X forward, +Y left, +Z up.";
    result.text = std::move(text);
    return result;
}

json::Value Axes(wem::CoordSpace space) {
    json::Value axes = json::Value::object();
    const bool blizzard = space == wem::CoordSpace::Blizzard;
    axes.set("forward", Str(blizzard ? "+X" : "-Y"));
    axes.set("left", Str(blizzard ? "+Y" : "+X"));
    axes.set("up", Str("+Z"));
    return axes;
}

CommandResult DocumentStatus(CommandContext& context, const json::Value&) {
    const EditSession& session = context.session;
    const wem::Document& document = session.Document();
    CommandResult result;
    result.data.set("profile", Str(wem::ToString(session.Profile())));
    json::Value doc = json::Value::object();
    doc.set("name", Str(document.name));
    doc.set("space", Str(wem::ToString(document.space)));
    doc.set("axes", Axes(document.space));
    doc.set("unit_scale", Num(document.unitScale));
    if (session.ModelIndex() < document.models.size()) {
        const wem::Model& model = document.models[session.ModelIndex()];
        doc.set("nodes", Num(model.nodes.size()));
        doc.set("meshes", Num(static_cast<f64>(model.meshes.size())));
        doc.set("materials", Num(static_cast<f64>(model.materialSlots.size())));
        doc.set("stages", Num(static_cast<f64>(model.poseStages.size())));
    }
    doc.set("textures", Num(static_cast<f64>(document.textures.size())));
    doc.set("clips", Num(static_cast<f64>(document.clips.size())));
    result.data.set("document", std::move(doc));

    json::Value journal = json::Value::object();
    journal.set("entries", Num(static_cast<f64>(session.JournalSize())));
    journal.set("cursor", Num(static_cast<f64>(session.JournalCursor())));
    journal.set("oldest", Num(static_cast<f64>(session.JournalOldest())));
    journal.set("can_undo", json::Value::boolean(session.CanUndo()));
    journal.set("can_redo", json::Value::boolean(session.CanRedo()));
    journal.set("revision", Num(static_cast<f64>(session.Revision())));
    result.data.set("journal", std::move(journal));

    json::Value selection = json::Value::object();
    selection.set("nodes", Num(static_cast<f64>(session.Selection().Count())));
    selection.set("meshes", Num(static_cast<f64>(session.MeshPicks().Count())));
    const auto [elements, meshes] = session.ElementPicks().CountAt(session.Level());
    selection.set("elements", Num(static_cast<f64>(elements)));
    selection.set("skin_vertices", Num(static_cast<f64>(session.SkinPicks().VertexCount())));
    result.data.set("selection", std::move(selection));
    result.data.set("unsaved", json::Value::boolean(session.Unsaved()));
    result.text = "Journal " + std::to_string(session.JournalCursor()) + "/" + std::to_string(session.JournalSize()) +
                  "." + (session.Unsaved() ? " Unsaved changes." : "");
    return result;
}

} // namespace

void RegisterSceneCommands(CommandRegistry& r) {
    r.Add("scene_query",
          "List what the document holds: nodes, meshes, materials, textures, clips, pose stages, saved poses, or one "
          "clip's tracks (each with its target kind and sub, so a stage's weight and a source's tell apart). Handles, "
          "name globs, fields per kind, paging.",
          R"({
  "type":"object",
  "properties":{
    "kind":{"type":"string","enum":["nodes","meshes","materials","textures","clips","stages","poses","tracks"],
            "description":"What to list."},
    "name":{"type":"string","description":"Glob over names: * any run, ? one character. Case-insensitive."},
    "node_kind":{"type":"string",
                 "enum":["bone","helper","attachment","light","camera","emitter","event","collision","facefx","other"],
                 "description":"nodes only."},
    "rig_side":{"type":"string","enum":["left","right","centre"],"description":"nodes only: the detected side."},
    "clip":{"type":"string","description":"tracks only: the clip's handle."},
    "fields":{"type":"array","items":{"type":"string"},"maxItems":24,
              "description":"Columns to return; unknown names are reported. Omit for the defaults."},
    "limit":{"type":"integer","minimum":1,"maximum":1000,"default":200},
    "cursor":{"type":"string","description":"From the previous page's next_cursor."}
  },
  "required":["kind"],
  "additionalProperties":false
})",
          {true, false, true, false}, SceneQuery);
    r.Add("document_status",
          "The edited document in numbers: its profile, axes and units, how many nodes, meshes, materials, "
          "textures, clips and stages it holds, the undo journal, the selection's counts, unsaved changes.",
          R"({"type":"object","properties":{},"additionalProperties":false})", {true, false, true, false},
          DocumentStatus);
}

} // namespace whiteout::flakes::edit::commands
