// The scene as commands (MCP_NEXT_PLAN.md 5.8): rescaling, placing a merged
// group, the portrait camera, the extents, merging meshes and models, and
// retopology, each one journal entry. The Workshop windows' own state is
// never read: a call says what it wants, over the verbs' defaults.

#include "edit/commands/command_args.h"
#include "edit/commands/element_offer.h"
#include "edit/commands/reflect_json.h"
#include "edit/commands/scene_jobs.h"

#include "edit/extent_edits.h"
#include "edit/fracture_edits.h"
#include "edit/merge_plan.h"
#include "edit/mesh_edits.h"
#include "edit/node_create.h"
#include "edit/node_edits.h"
#include "edit/portrait.h"
#include "edit/scene_edits.h"
#include "io/wem/wem_profiles.h"
#include "localization.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <whiteout/models/wem/physics/materials.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <memory>
#include <thread>

namespace whiteout::flakes::edit::commands {

namespace fr = ::whiteout::models::wem::geom::fracture;

namespace {

CommandResult SceneRescale(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const f32 factor = args.Number("factor", 1.0f);
    if (!args.Ok())
        return args.Failed();
    if (!std::isfinite(factor) || factor <= 0.0f || factor == 1.0f)
        return CommandResult::Fail("factor scales the scene: above 0, and not 1.");
    session.Settle();
    wem::SceneRescaleResult result;
    SceneImageEdit step = RescaleSceneEdit(session.Document(), session.ModelIndex(), factor, &result);
    if (step.empty())
        return CommandResult::Fail("The scene could not be rescaled.");
    session.Commit(EditStep{std::move(step)});
    CommandResult out;
    out.data.set("vertices", Num(result.rescale.verticesScaled));
    out.data.set("nodes", Num(result.rescale.nodesScaled));
    out.data.set("frames", Num(result.framesScaled));
    out.text = "Scaled the scene by " + std::to_string(factor) + ": " + std::to_string(result.rescale.verticesScaled) +
               " vertices, " + std::to_string(result.rescale.nodesScaled) + " nodes, their keys with them.";
    return out;
}

CommandResult ScenePlace(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const std::string name = args.String("group");
    const Vector3f move = args.Vec3("translate").value_or(Vector3f{0, 0, 0});
    const Quaternion turn = args.Rotation("rotate").value_or(Quaternion{0, 0, 0, 1});
    const f32 scale = args.Number("scale", 1.0f);
    if (!args.Ok())
        return args.Failed();
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const SceneGroup group = FindGroup(model, name);
    if (group.root == wem::kInvalidNode)
        return CommandResult::Fail("group names no merged group: it is the helper a merge made, by name.");
    const Vector3f pivot = model.nodes.nodes[group.root].pivot;
    session.Settle();
    wem::PlaceResult result;
    ScenePlaceEdit step = PlaceGroupEdit(session.Document(), session.ModelIndex(), group.root,
                                         PlacementAbout(pivot, move, turn, scale), &result);
    if (step.empty())
        return CommandResult::Fail("Nothing moved: give translate, rotate or scale.");
    session.Commit(EditStep{std::move(step)});
    CommandResult out;
    out.data.set("nodes", Num(result.nodesPlaced));
    out.data.set("vertices", Num(result.verticesPlaced));
    out.data.set("keys", Num(result.keysRewritten));
    out.text = "Placed the group about its helper's pivot: " + std::to_string(result.nodesPlaced) + " nodes, " +
               std::to_string(result.verticesPlaced) + " vertices, " + std::to_string(result.keysRewritten) +
               " keys rewritten.";
    return out;
}

CommandResult ScenePortrait(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const std::optional<u32> camera = args.OptionalHandle(HandleKind::Node, "camera");
    if (!args.Ok())
        return args.Failed();
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    wem::NodeTree& tree = document.models[model].nodes;
    session.Settle();
    std::string name;
    if (camera) {
        if (!std::holds_alternative<wem::CameraPayload>(tree.nodes[*camera].payload))
            return CommandResult::Fail("camera names a node that is not a camera.");
        name = tree.nodes[*camera].name;
    }
    const std::vector<u32> cameras = CameraNodes(tree, session.DrawnProfile());
    if (camera && !cameras.empty() && cameras.front() == *camera)
        return CommandResult::Fail("That camera is the portrait camera already: the game looks through the first.");
    if (!camera && cameras.empty()) {
        // The model's first camera, framed on its head as the Portrait Maker
        // frames a new one.
        wem::Node node = BeginDraft(CreateTool::Camera, tree, wem::kInvalidNode, {}).node;
        auto* payload = std::get_if<wem::CameraPayload>(&node.payload);
        if (!payload)
            return CommandResult::Fail("No camera could be made.");
        const PortraitShot shot = DefaultPortraitShot(document.models[model], document.space, payload->fov);
        node = Aimed(std::move(node), shot.aim);
        payload = std::get_if<wem::CameraPayload>(&node.payload);
        payload->nearClip = shot.nearClip;
        payload->farClip = shot.farClip;
        name = node.name;
        NodeAddEdit add = AddNode(tree, std::move(node));
        if (add.empty())
            return CommandResult::Fail("No camera could be made.");
        session.Commit(std::move(add));
    } else {
        // Made (or named) and swapped into the first camera's place, one step.
        SceneImageEdit step;
        step.before = std::make_shared<const wem::Document>(document);
        wem::Document after = document;
        u32 node = camera.value_or(wem::kInvalidNode);
        if (!camera) {
            wem::Node made = BeginDraft(CreateTool::Camera, after.models[model].nodes, wem::kInvalidNode, {}).node;
            auto* payload = std::get_if<wem::CameraPayload>(&made.payload);
            if (!payload)
                return CommandResult::Fail("No camera could be made.");
            const PortraitShot shot = DefaultPortraitShot(after.models[model], after.space, payload->fov);
            made = Aimed(std::move(made), shot.aim);
            payload = std::get_if<wem::CameraPayload>(&made.payload);
            payload->nearClip = shot.nearClip;
            payload->farClip = shot.farClip;
            name = made.name;
            const NodeAddEdit add = AddNode(after.models[model].nodes, std::move(made));
            if (add.empty())
                return CommandResult::Fail("No camera could be made.");
            node = add.node;
        }
        if (!MakePortraitCamera(after, model, node, session.DrawnProfile()))
            return CommandResult::Fail("That camera cannot be the portrait camera.");
        step.after = std::make_shared<const wem::Document>(std::move(after));
        step.model = model;
        step.renumbersNodes = true;
        document = *step.after;
        session.Commit(EditStep{std::move(step)});
    }
    CommandResult out;
    out.text = "'" + name + "' is the portrait camera: the first, the one the game looks through. node_edit "
               "set_local and record_set move and aim it.";
    out.data.set("camera", Str(name));
    return out;
}

CommandResult ModelExtents(CommandContext& context, const json::Value&) {
    EditSession& session = context.session;
    session.Settle();
    ExtentEdit edit = RecomputeExtents(session.Document(), session.ModelIndex());
    CommandResult out;
    out.text = session.Commit(EditStep{std::move(edit)})
                   ? "Recomputed the model's and every clip's extents from what they show."
                   : "The extents are current.";
    return out;
}

CommandResult MeshMerge(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const std::vector<u32> meshes = args.Handles(HandleKind::Mesh, "meshes");
    if (!args.Ok())
        return args.Failed();
    if (meshes.size() < 2)
        return CommandResult::Fail("Name two meshes or more: the first takes the others in.");
    IndexSelection picks;
    picks.SetAll(meshes);
    picks.Add(meshes.front());
    wem::Document& document = session.Document();
    const MergeCheck check = CanMerge(document, session.ModelIndex(), picks, session.DrawnProfile(),
                                      io::MdxVersionForWemProfile(session.DrawnProfile()));
    if (check.refusal != MergeRefusal::None) {
        char text[512];
        std::snprintf(text, sizeof(text), i18n::English(MergeRefusalKey(check.refusal)), check.count);
        return CommandResult::Fail(std::string("Refused: ") + text);
    }
    const usize differences = MergeDifferences(document, session.ModelIndex(), picks).size();
    const std::string into = session.Handles().HandleOf(HandleKind::Mesh, meshes.front());
    session.Settle();
    MeshMergeEdit edit = MergeMeshes(document, session.ModelIndex(), picks);
    if (edit.empty())
        return CommandResult::Fail("The meshes could not be merged.");
    session.Commit(std::move(edit));
    CommandResult out;
    out.text = "Merged " + std::to_string(meshes.size() - 1) + " mesh(es) into '" + into + "'." +
               (differences ? " " + std::to_string(differences) +
                                  " way(s) they differed (material, colour, alpha, flags, keys) now follow '" + into +
                                  "'."
                            : std::string());
    out.data.set("differences", Num(static_cast<f64>(differences)));
    return out;
}

CommandResult MeshRemove(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const std::vector<u32> meshes = args.Handles(HandleKind::Mesh, "meshes");
    if (!args.Ok())
        return args.Failed();
    wem::Document& document = session.Document();
    i32 keyed = 0;
    for (const u32 mesh : meshes)
        keyed += AnimationsKeyingMesh(document, session.ModelIndex(), mesh);
    json::Value removed = HandleList(session, HandleKind::Mesh, meshes);
    session.Settle();
    MeshRemoveEdit edit = RemoveMeshes(document, session.ModelIndex(), meshes);
    if (edit.empty())
        return CommandResult::Fail("No mesh was removed.");
    session.Commit(std::move(edit));
    CommandResult out;
    out.text = "Removed " + std::to_string(meshes.size()) + " mesh(es)" +
               (keyed ? ", and the keys " + std::to_string(keyed) + " animation(s) had on them." : std::string(".")) +
               " Mesh handles after them have moved: read scene_query again.";
    out.data.set("removed", std::move(removed));
    return out;
}

const char* WarningName(MergeWarningKind kind) {
    constexpr const char* kNames[] = {"stale",       "pair_bind", "overwrites", "conflict", "cut",
                                      "loop_driven", "by_name",   "portrait",   "refused"};
    return static_cast<u32>(kind) < std::size(kNames) ? kNames[static_cast<u32>(kind)] : "?";
}

CommandResult SceneMerge(CommandContext& context, const json::Value& json) {
    Args args(json, context.session);
    const std::string path = args.String("path");
    if (path.empty())
        return CommandResult::Fail("path is required: the model file to merge in.");
    return MergeDonor(context.session, LoadDonorModel(io::FsPathFromUtf8(path), nullptr, /*needNodes=*/false), json);
}

CommandResult SceneFracture(CommandContext& context, const json::Value& json) {
    std::string error;
    std::optional<FracturePrepared> prepared = PrepareFractureCommand(context, json, error);
    if (!prepared)
        return CommandResult::Fail(error);
    SolveFracture(*prepared, [] { return false; });
    return FinishFractureCommand(context.session, *prepared);
}

CommandResult SceneUnfracture(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 model = session.ModelIndex();
    const wem::Model& owner = session.Document().models[model];
    u32 rig = wem::kInvalidIndex;
    if (args.Has("rig")) {
        const std::string name = args.String("rig");
        for (u32 r = 0; r < owner.physics.rigs.size() && rig == wem::kInvalidIndex; ++r)
            if (owner.physics.rigs[r].fracture && owner.physics.rigs[r].name == name)
                rig = r;
    } else if (args.Has("mesh")) {
        const std::optional<u32> mesh = args.OptionalHandle(HandleKind::Mesh, "mesh");
        if (mesh)
            rig = FractureOfMesh(owner, *mesh);
    }
    if (!args.Ok())
        return args.Failed();
    if (rig == wem::kInvalidIndex)
        return CommandResult::Fail("No fracture there: name a fracture's rig, or a mesh one made.");
    const std::string name = owner.physics.rigs[rig].name;
    session.Settle();
    wem::Document after = session.Document();
    if (!Unfracture(after, model, rig))
        return CommandResult::Fail("The fracture could not be taken out; nothing changed.");
    SceneImageEdit step;
    step.before = std::make_shared<const wem::Document>(session.Document());
    step.model = model;
    step.addsMeshes = true;
    step.renumbersNodes = true;
    step.after = std::make_shared<const wem::Document>(std::move(after));
    session.Document() = *step.after;
    session.Selection().Clear();
    session.MeshPicks().Clear();
    session.Commit(EditStep{std::move(step)});
    CommandResult out;
    out.data.set("rig", Str(name));
    out.text = "Took fracture " + name + " out: its meshes are whole again, and its bones, bodies, rig and field gone.";
    return out;
}

CommandResult MeshRetopo(CommandContext& context, const json::Value& json) {
    std::string error;
    std::optional<RetopoPrepared> prepared = PrepareRetopoCommand(context, json, {}, error);
    if (!prepared)
        return CommandResult::Fail(error);
    retopo::RetopoControl control;
    control.cancelled = [] { return false; };
    control.progress = [](u32, u32) {};
    SolveRetopo(prepared->job, control);
    return FinishRetopoCommand(context.session, *prepared);
}

} // namespace

CommandResult MergeDonor(EditSession& session, const DonorModel& donor, const json::Value& json) {
    if (!donor.ok())
        return CommandResult::Fail(std::string("The donor could not be read: ") +
                                   (donor.refusal ? i18n::English(donor.refusal) : "") + " " + donor.detail);
    Args args(json, session);
    const MergeIntent intent = args.Enum("intent",
                                         {{"everything", MergeIntent::Everything},
                                          {"animations_only", MergeIntent::AnimationsOnly},
                                          {"parts_only", MergeIntent::PartsOnly}},
                                         MergeIntent::Everything);
    const bool dry = args.Bool("dry_run", false);
    if (!args.Ok())
        return args.Failed();
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    MergePlan plan = DefaultMergePlan(document, model, donor, intent);
    ApplyClipPreset(document, model, donor, plan, plan.clipPreset);
    plan.profile = session.DrawnProfile();
    std::string error;
    if (const json::Value* given = args.Raw("plan"); given && given->isObject()) {
        if (const json::Value* preset = given->find("clipPreset")) {
            ClipPreset wanted = plan.clipPreset;
            if (!reflect_json::EnumFromJson(*preset, wanted, error))
                return CommandResult::Fail("plan.clipPreset " + error);
            ApplyClipPreset(document, model, donor, plan, wanted);
        }
        if (!JsonPatch(plan, *given, error))
            return CommandResult::Fail("plan." + error);
    }
    // The donor's nodes by name: {"Bone_Arm": {"action": "into", "into": "Bone_Arm_R"}}.
    const wem::Model& from = donor.document->models[donor.model];
    if (const json::Value* named = args.Raw("nodes"); named && named->isObject()) {
        for (usize i = 0; i < named->size(); ++i) {
            const std::string& name = named->memberAt(i).key;
            const json::Value& choice = named->memberAt(i).value;
            u32 node = 0;
            while (node < from.nodes.size() && from.nodes.nodes[node].name != name)
                ++node;
            if (node >= plan.nodes.size())
                return CommandResult::Fail("nodes: the donor has no node '" + name + "'.");
            MergeNodeChoice& row = plan.nodes[node];
            const std::string action = choice.stringOf("action");
            if (!action.empty())
                row.action = action == "into" ? wem::MergeNodeAction::Into
                             : action == "skip" ? wem::MergeNodeAction::Skip
                                                : wem::MergeNodeAction::Add;
            if (const json::Value* into = choice.find("into"))
                row.into = into->asString();
            if (const json::Value* parent = choice.find("parent"))
                row.parent = parent->asString();
            if (const json::Value* motion = choice.find("motion"); motion && !reflect_json::EnumFromJson(*motion, row.motion, error))
                return CommandResult::Fail("nodes." + name + ".motion " + error);
            row.byDefault = false;
        }
    }
    const MergeReview review = ReviewMergePlan(document, model, donor, plan);
    CommandResult out;
    json::Value warnings = json::Value::array();
    for (const MergeWarning& warning : review.warnings) {
        json::Value row = json::Value::object();
        row.set("kind", Str(WarningName(warning.kind)));
        row.set("row", Num(warning.row));
        row.set("name", Str(warning.name));
        warnings.push(std::move(row));
    }
    json::Value counts = json::Value::object();
    counts.set("nodes_added", Num(review.nodesAdded));
    counts.set("nodes_into", Num(review.nodesInto));
    counts.set("nodes_skipped", Num(review.nodesSkipped));
    counts.set("meshes", Num(review.meshes));
    counts.set("clips_new", Num(review.clipsNew));
    counts.set("clips_into", Num(review.clipsInto));
    counts.set("clips_skipped", Num(review.clipsSkipped));
    counts.set("loops", Num(review.loops));
    out.data.set("review", std::move(counts));
    out.data.set("warnings", std::move(warnings));
    if (dry) {
        json::Value names = json::Value::array();
        for (const wem::Node& node : from.nodes.nodes)
            names.push(Str(node.name));
        json::Value clips = json::Value::array();
        for (const wem::Clip& clip : donor.document->clips)
            clips.push(Str(clip.name));
        out.data.set("plan", JsonRead(plan));
        out.data.set("donor_nodes", std::move(names));
        out.data.set("donor_clips", std::move(clips));
        out.text = "The plan, reviewed; nothing was merged. plan.nodes, .meshes, .slots follow donor_nodes and the "
                   "donor's meshes and materials; plan.clips are the uses. Patch it with plan, or nodes by name.";
        return out;
    }
    if (review.refused)
        return CommandResult::Fail("Refused: the donor's materials cannot be merged into this profile.");
    session.Settle();
    MergeOutcome outcome;
    SceneImageEdit step = ApplyMergePlan(document, model, donor, plan, &outcome);
    if (step.empty())
        return CommandResult::Fail(std::string("Nothing was merged: ") +
                                   i18n::English(outcome.refusal ? outcome.refusal : "merge.refused.failed"));
    session.Commit(EditStep{std::move(step)});
    const wem::Model& merged = document.models[model];
    const std::string group =
        outcome.parts.group < merged.nodes.size() ? merged.nodes.nodes[outcome.parts.group].name : std::string();
    out.data.set("group", Str(group));
    out.text = "Merged '" + donor.name + "' as the group '" + group + "': " + std::to_string(outcome.parts.nodes) +
               " node(s), " + std::to_string(outcome.parts.meshes) + " mesh(es), " +
               std::to_string(outcome.transferredKeys) + " key(s) transferred. scene_edit place moves the group.";
    return out;
}

std::optional<RetopoPrepared> PrepareRetopoCommand(CommandContext& context, const json::Value& json,
                                                   retopo::QuantizeSolver solver, std::string& error) {
    EditSession& session = context.session;
    Args args(json, session);
    const std::vector<u32> meshes = MeshesArg(args, session);
    ElementTools tools = session.ElementToolState();
    tools.retopoQuads = static_cast<u32>(args.Number("quads", static_cast<f32>(tools.retopoQuads)));
    if (args.Has("method"))
        tools.retopoLayout = args.String("method") == "layout";
    tools.retopoAdaptivity = args.Number("adaptivity", tools.retopoAdaptivity);
    tools.retopoSharp = args.Bool("sharp", tools.retopoSharp);
    tools.retopoSeams = args.Bool("seams", tools.retopoSeams);
    tools.retopoCollapse = args.Bool("collapse", tools.retopoCollapse);
    if (!args.Ok()) {
        error = args.Error();
        return std::nullopt;
    }
    session.Settle();
    RetopoPrepared prepared;
    prepared.job = PrepareRetopo(session.Document().models[session.ModelIndex()], meshes, tools, std::move(solver));
    if (prepared.job.empty()) {
        error = "No mesh to retopologize: name meshes with faces.";
        return std::nullopt;
    }
    prepared.serial = session.Serial();
    prepared.generation = session.Generation();
    return prepared;
}

CommandResult FinishRetopoCommand(EditSession& session, const RetopoPrepared& prepared) {
    if (session.Serial() != prepared.serial || session.Generation() != prepared.generation)
        return CommandResult::Fail("The model changed while it solved; nothing was written.");
    if (prepared.job.cancelled)
        return CommandResult::Fail("Stopped before the meshes came out; nothing was written.");
    const RetopoSummary summary = SummarizeRetopo(prepared.job);
    if (summary.meshes == 0)
        return CommandResult::Fail("No mesh came out of the retopology (failure " +
                                   std::to_string(static_cast<u32>(summary.failure)) + "); nothing was written.");
    MeshGeometryEdit edit = FinishRetopo(session, prepared.job);
    if (edit.empty())
        return CommandResult::Fail("No mesh came out of the retopology; nothing was written.");
    session.Commit(EditStep{std::move(edit)});
    CommandResult out;
    out.data.set("meshes", Num(summary.meshes));
    out.data.set("failed", Num(summary.failed));
    out.data.set("quads", Num(summary.quads));
    out.data.set("other_faces", Num(summary.otherFaces));
    out.data.set("irregular", Num(summary.irregular));
    out.text = "Retopologized " + std::to_string(summary.meshes) + " mesh(es): " + std::to_string(summary.quads) +
               " quads, " + std::to_string(summary.otherFaces) + " other faces, " + std::to_string(summary.irregular) +
               " irregular vertices." +
               (summary.failed ? " " + std::to_string(summary.failed) + " mesh(es) were left as they were." : "");
    return out;
}

std::optional<FracturePrepared> PrepareFractureCommand(CommandContext& context, const json::Value& json,
                                                       std::string& error) {
    EditSession& session = context.session;
    Args args(json, session);
    FracturePrepared out;
    out.model = session.ModelIndex();
    const wem::Model& model = session.Document().models[out.model];
    if (!args.Has("meshes")) {
        error = "meshes is required: the meshes to break.";
        return std::nullopt;
    }
    const std::vector<u32> meshes = MeshesArg(args, session, "meshes");
    const u16 pieces = static_cast<u16>(std::clamp(args.Number("pieces", 16.0f), 1.0f, 250.0f));
    FractureSettings& s = out.settings;
    for (const u32 m : meshes) {
        const fr::Refusal refusal = fr::RefuseTarget(model, m);
        if (refusal != fr::Refusal::None) {
            error = "Mesh " + (m < model.meshes.size() ? model.meshes[m].name : std::to_string(m)) +
                    " cannot break: " + fr::ToString(refusal) + ".";
            return std::nullopt;
        }
        s.targets.push_back({m, pieces});
    }
    s.name = args.String("name", meshes.empty() ? std::string("Fracture") : model.meshes[meshes.front()].name);
    s.seed = static_cast<u32>(std::max(args.Number("seed", 1.0f), 0.0f));
    s.nearBlast = std::clamp(args.Number("near_blast", s.nearBlast), 0.0f, 1.0f);
    s.even = std::clamp(args.Number("even", s.even), 0.0f, 1.0f);
    s.grain = args.Enum<u8>("grain", {{"none", 0}, {"x", 1}, {"y", 2}, {"z", 3}}, 0);
    s.stretch = std::clamp(args.Number("stretch", s.stretch), 1.0f, 8.0f);
    s.smallest = std::clamp(args.Number("smallest", s.smallest), 0.0f, 0.25f);
    s.openParts = args.Enum<u8>("open_parts", {{"solid", 0}, {"thicken", 1}}, 0);
    s.thickness = std::max(args.Number("thickness", 0.0f), 0.0f);
    if (args.Has("inside_material")) {
        const std::string slot = args.String("inside_material");
        const auto found = std::find(model.materialSlots.begin(), model.materialSlots.end(), slot);
        if (found == model.materialSlots.end()) {
            error = "inside_material names no material slot of the model: " + slot + ".";
            return std::nullopt;
        }
        s.inside = static_cast<u32>(found - model.materialSlots.begin());
    }
    s.uvScale = std::max(args.Number("uv_scale", s.uvScale), 0.01f);
    s.keepWhole = args.Bool("keep_whole", true);
    s.hullPoints = static_cast<u32>(std::clamp(args.Number("hull_points", 16.0f), 4.0f, 64.0f));
    if (const json::Value* material = args.Raw("material")) {
        bool found = false;
        for (const wem::PhysicsMaterialPreset& preset : wem::Sc2PhysicsMaterials())
            if ((material->isNumber() && material->asU32() == preset.id) ||
                (material->isString() && material->asString() == preset.name)) {
                s.material = preset.id;
                found = true;
            }
        if (!found) {
            error = "material names no physics preset: give its id or its name.";
            return std::nullopt;
        }
    }
    if (const json::Value* blast = args.Raw("blast"); blast && blast->isObject()) {
        if (const json::Value* centre = blast->find("centre"); centre && centre->isArray() && centre->size() == 3) {
            s.blastSet = true;
            s.blastCentre = Vector3f(centre->at(0).asF32(), centre->at(1).asF32(), centre->at(2).asF32());
        }
        out.radius = std::max(blast->f32Of("radius", 0.0f), 0.0f);
        s.strength = std::max(blast->f32Of("strength_g", s.strength), 0.0f);
        s.length = std::clamp(blast->f32Of("length", s.length), 0.01f, 2.0f);
        // Timelines start at 0.
        s.at = std::max(blast->f32Of("at", 0.0f), 0.0f);
        if (const std::string& clip = blast->stringOf("clip"); !clip.empty()) {
            const std::vector<wem::Clip>& clips = session.Document().clips;
            for (u32 c = 0; c < clips.size() && s.clip == wem::kInvalidIndex; ++c)
                if (clips[c].model == out.model && clips[c].name == clip)
                    s.clip = c;
            if (s.clip == wem::kInvalidIndex) {
                error = "blast.clip names no clip of the model: " + clip + ".";
                return std::nullopt;
            }
        }
    }
    if (const json::Value* statics = args.Raw("statics"); statics && statics->isObject()) {
        // A height in model space, or true for 15 % up the targets.
        if (const json::Value* below = statics->find("below")) {
            out.below = below->isNumber() || below->asBool(false);
            if (below->isNumber())
                out.belowHeight = below->asF32();
        }
        out.outsideBlast = statics->boolOf("outside_blast", false);
        out.touchingGround = statics->boolOf("touching_ground", false);
        const json::Value& named = statics->arrayOf("pieces");
        for (std::size_t i = 0; i < named.size(); ++i)
            out.staticPieces.push_back(named.at(i).asU32());
    }
    const bool warcraft = wem::GameOf(session.Document().defaultProfile) == wem::Game::Warcraft;
    out.bake = args.Bool("bake", warcraft);
    out.dry = args.Bool("dry_run", false);
    if (!args.Ok()) {
        error = args.Error();
        return std::nullopt;
    }
    session.Settle();
    out.document = session.Document();
    out.serial = session.Serial();
    out.revision = session.Revision();
    return out;
}

void SolveFracture(FracturePrepared& prepared, const std::function<bool()>& cancelled) {
    FractureSettings settings = prepared.settings;
    // A reach with no place: the default place, reaching that far.
    if (!settings.blastSet && prepared.radius > 0.0f) {
        Vector3f low, high;
        if (TargetBox(prepared.document, prepared.model, settings, low, high)) {
            f32 radius = 0.0f;
            DefaultBlast(low, high, settings.blastCentre, radius);
            settings.blastSet = true;
        }
    }
    if (prepared.radius > 0.0f)
        settings.blastRadius = prepared.radius;
    std::shared_ptr<FractureDraft> draft =
        MakeFractureDraft(prepared.document, prepared.model, settings, 1, prepared.revision);
    if (!draft->result.ok()) {
        prepared.error = std::string("The break was refused: ") + fr::ToString(draft->result.refusal) + ".";
        return;
    }
    // The statics, by rule and by piece (§7.2), kept as places and drafted
    // again: the same break, the physics anew.
    Vector3f centre{0, 0, 0};
    f32 radius = 0.0f;
    BlastOf(prepared.document, prepared.model, settings, draft.get(), centre, radius);
    std::vector<u8> statics = draft->statics;
    if (prepared.below) {
        const f32 height = prepared.belowHeight >= 0.0f ? prepared.belowHeight
                                                        : draft->low.z + 0.15f * (draft->high.z - draft->low.z);
        statics = ApplyStayRule(*draft, statics, StayRule::Below, height, centre, radius);
    }
    if (prepared.outsideBlast)
        statics = ApplyStayRule(*draft, statics, StayRule::OutsideBlast, 0.0f, centre, radius);
    if (prepared.touchingGround)
        statics = ApplyStayRule(*draft, statics, StayRule::Ground, 0.0f, centre, radius);
    for (const u32 p : prepared.staticPieces)
        if (p < statics.size())
            statics[p] = 1;
    if (statics != draft->statics) {
        KeepStaticPlaces(*draft, statics, settings);
        draft = MakeFractureDraft(prepared.document, prepared.model, settings, 2, prepared.revision, draft.get());
    }
    // The bake (§11.4), into the draft's own document.
    if (prepared.bake && !prepared.dry && draft->made.clip < draft->document.clips.size()) {
        BakeWorker baker;
        baker.Start(draft->document, prepared.model,
                    FractureBakeClips(draft->document, prepared.model, draft->made.clip), prepared.serial, nullptr);
        while (!baker.Done()) {
            if (cancelled())
                baker.Cancel();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        const BakeWorker::Outcome outcome = baker.Poll(draft->document);
        if (outcome.refused != nullptr) {
            prepared.error = std::string("The bake did not finish: ") + i18n::English(outcome.refused) + " " +
                             outcome.error;
            return;
        }
    }
    prepared.settings = settings;
    prepared.draft = std::move(draft);
}

CommandResult FinishFractureCommand(EditSession& session, const FracturePrepared& prepared) {
    if (!prepared.error.empty())
        return CommandResult::Fail(prepared.error + " Nothing was written.");
    if (!prepared.draft)
        return CommandResult::Fail("Nothing was broken; nothing was written.");
    if (session.Serial() != prepared.serial || session.Revision() != prepared.revision)
        return CommandResult::Fail("The model changed while it broke; nothing was written.");
    const FractureDraft& draft = *prepared.draft;
    const wem::Model& made = draft.document.models[prepared.model];
    u32 fixed = 0;
    for (const u8 s : draft.statics)
        fixed += s != 0 ? 1 : 0;
    CommandResult out;
    out.data.set("pieces", Num(static_cast<f64>(draft.result.pieces.size())));
    out.data.set("static", Num(fixed));
    out.data.set("triangles_added",
                 Num(static_cast<f64>(draft.result.trianglesAfter) - static_cast<f64>(draft.result.trianglesBefore)));
    out.data.set("bones", Num(static_cast<f64>(draft.result.pieces.size())));
    std::string rig;
    for (const wem::PhysicsRig& r : made.physics.rigs)
        if (r.id == draft.made.rig)
            rig = r.name;
    out.data.set("rig", Str(rig));
    out.data.set("field", Str(draft.made.field < made.nodes.size() ? made.nodes.nodes[draft.made.field].name : ""));
    out.data.set("clip", Str(draft.made.clip < draft.document.clips.size() ? draft.document.clips[draft.made.clip].name
                                                                           : ""));
    out.data.set("baked", json::Value::boolean(prepared.bake && !prepared.dry));
    const std::string counts = std::to_string(draft.result.pieces.size()) + " pieces (" + std::to_string(fixed) +
                               " static)";
    if (prepared.dry) {
        json::Value volumes = json::Value::array();
        for (const fr::FracturePiece& piece : draft.result.pieces)
            volumes.push(Num(piece.volume));
        out.data.set("volumes", std::move(volumes));
        out.text = "Would break into " + counts + "; nothing was written.";
        return out;
    }
    session.Settle();
    SceneImageEdit step;
    step.before = std::make_shared<const wem::Document>(session.Document());
    step.model = prepared.model;
    step.addsNodes = true;
    step.addsMeshes = true;
    step.addsClips = draft.document.clips.size() != session.Document().clips.size();
    step.renumbersNodes = true;
    step.after = std::make_shared<const wem::Document>(draft.document);
    session.Document() = *step.after;
    session.Selection().Clear();
    session.MeshPicks().Clear();
    session.Commit(EditStep{std::move(step)});
    out.text = "Broke into " + counts + ", rig " + rig + (prepared.bake ? ", baked." : ", set up and not baked.");
    return out;
}

void RegisterSceneEditCommands(CommandRegistry& r) {
    r.Add("scene_rescale", "Scale the whole scene by a factor: vertices, pivots, keys and effects alike.",
          R"({"type":"object","properties":{"factor":{"type":"number","minimum":0}},"required":["factor"],"additionalProperties":false})",
          {}, SceneRescale);
    r.Add("scene_place", "Move, turn or scale a merged group about its helper's pivot, its keys rewritten.",
          R"({"type":"object","properties":{"group":{"type":"string","description":"The group helper's name."},
            "translate":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},
            "rotate":{"description":"[x,y,z] degrees, Euler XYZ, or {\"quat\":[x,y,z,w]}."},
            "scale":{"type":"number","minimum":0,"default":1}},"required":["group"],"additionalProperties":false})",
          {}, ScenePlace);
    r.Add("scene_portrait",
          "Make a camera the portrait camera (the first, the one the game looks through), or make one framed on the "
          "head when none is named.",
          R"({"type":"object","properties":{"camera":{"type":"string"}},"additionalProperties":false})", {},
          ScenePortrait);
    r.Add("model_extents", "Recompute the model's and every clip's extents (bounds) from what they show.",
          R"({"type":"object","properties":{},"additionalProperties":false})", {.idempotent = true}, ModelExtents);
    r.Add("mesh_merge", "Merge meshes into the first named: one mesh, its sections kept.",
          R"({"type":"object","properties":{"meshes":{"description":"Mesh handles; the first takes the others in."}},
            "required":["meshes"],"additionalProperties":false})",
          {}, MeshMerge);
    r.Add("mesh_remove", "Remove meshes and the keys animations had on them.",
          R"({"type":"object","properties":{"meshes":{"description":"A mesh handle or a list."}},
            "required":["meshes"],"additionalProperties":false})",
          {.destructive = true}, MeshRemove);
    r.Add("scene_merge",
          "Merge another model in as a group: everything, its animations onto our rig, or its parts. dry_run returns "
          "the plan and its review; plan patches it (as the dry run reads it), nodes chooses by donor node name.",
          R"({"type":"object","properties":{"path":{"type":"string"},
            "intent":{"type":"string","enum":["everything","animations_only","parts_only"],"default":"everything"},
            "dry_run":{"type":"boolean","default":false},
            "plan":{"type":"object","description":"group, attachTo, matchUnits, skipUnused, clearUnfed, clipPreset, nodes, meshes, slots, clips, ..."},
            "nodes":{"type":"object","description":"{\"<donor node>\": {\"action\": \"add|into|skip\", \"into\", \"parent\", \"motion\": \"transfer|pair|none\"}}"}},
            "required":["path"],"additionalProperties":false})",
          {}, SceneMerge);
    r.Add("mesh_retopo",
          "Retopologize meshes into quads: about quads of them (half the triangles by default), along the shape's "
          "flow (field) or a coarse layout. A job: scene_edit's retopo runs it on a worker.",
          R"({"type":"object","properties":{"mesh":{"description":"A mesh handle or a list; every mesh when absent."},
            "quads":{"type":"integer","minimum":0},"method":{"type":"string","enum":["field","layout"],"default":"field"},
            "adaptivity":{"type":"number","minimum":0,"maximum":1},"sharp":{"type":"boolean"},"seams":{"type":"boolean"},
            "collapse":{"type":"boolean"}},"additionalProperties":false})",
          {.job = true}, MeshRetopo);
    r.Add("scene_fracture",
          "Break meshes into pieces a blast throws apart (the Workshop's Fracture): the pieces' bones and hulls, an "
          "Animated rig, a radial field pulsed in the blast clip (the first Death, or a 3 s one added), baked for "
          "games with no physics. dry_run answers with the pieces and their volumes. A job: scene_edit's fracture "
          "runs it on a worker.",
          R"({"type":"object","properties":{"meshes":{"description":"A mesh handle or a list."},
            "pieces":{"type":"integer","minimum":1,"maximum":250,"default":16},"name":{"type":"string"},
            "seed":{"type":"integer","minimum":0},"near_blast":{"type":"number","minimum":0,"maximum":1},
            "even":{"type":"number","minimum":0,"maximum":1},"grain":{"type":"string","enum":["none","x","y","z"]},
            "stretch":{"type":"number","minimum":1,"maximum":8},"smallest":{"type":"number","minimum":0,"maximum":0.25},
            "open_parts":{"type":"string","enum":["solid","thicken"]},"thickness":{"type":"number","minimum":0},
            "inside_material":{"type":"string","description":"A material slot's name."},"uv_scale":{"type":"number"},
            "statics":{"type":"object","description":"{'below': height or true (15 %), 'outside_blast', 'touching_ground', 'pieces': [index]}"},
            "blast":{"type":"object","description":"{'centre': [x,y,z], 'strength_g', 'radius', 'length', 'clip': name, 'at': seconds}"},
            "material":{"description":"A physics preset's id or name."},"hull_points":{"type":"integer","minimum":4,"maximum":64},
            "keep_whole":{"type":"boolean","default":true},"bake":{"type":"boolean"},
            "dry_run":{"type":"boolean","default":false}},"required":["meshes"],"additionalProperties":false})",
          {.job = true}, SceneFracture);
    r.Add("scene_unfracture",
          "Take a fracture out: its whole meshes back (or its pieces rejoined), and its bones, bodies, rig, field and "
          "keys gone.",
          R"({"type":"object","properties":{"rig":{"type":"string","description":"The fracture's rig name."},
            "mesh":{"description":"A mesh the fracture made."}},"additionalProperties":false})",
          {.destructive = true}, SceneUnfracture);
}

} // namespace whiteout::flakes::edit::commands
