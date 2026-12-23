// The Skin workspace's verbs as commands (MCP_SERVER_PLAN.md M3.4, M3.5):
// `skin_auto` (heat, geodesic, envelopes, rigid per island), `skin_op` (the
// Weights group, mirror, transfer) and the skin half of `validate`, with a
// cross-side leak check the Problems view does not have. A vertex scope is a
// mesh, or a `where` over its vertices.

#include "edit/commands/command_args.h"
#include "edit/commands/element_offer.h"
#include "edit/commands/selection_query.h"
#include "edit/commands/skin_jobs.h"
#include "edit/skin_state.h"
#include "edit/skin_view.h"
#include "localization.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::edit::commands {

namespace {

constexpr usize kIssueRows = 50;

wem::ProfileId WrittenProfile(const EditSession& session) {
    return session.Profile() == wem::ProfileId::Generic ? session.DrawnProfile() : session.Profile();
}

/// The vertices a call names, in the document's numbering: `where` over the
/// meshes' views, carried back through each view's weld; every vertex of the
/// named meshes without one. Empty, with @p whole, when the call names neither
/// -- what "nothing selected" means to a generator, a mirror and a transfer.
SkinSelection ScopeOf(CommandContext& context, Args& args, bool whole, std::string& error) {
    EditSession& session = context.session;
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    SkinSelection picks;
    picks.Resize(static_cast<u32>(model.meshes.size()));
    const json::Value* where = args.Raw("where");
    const bool queried = where && !where->isNull();
    if (whole && !queried && !args.Has("mesh"))
        return picks;
    const std::vector<u32> meshes = MeshesArg(args, session);
    if (!queried) {
        for (const u32 m : meshes) {
            std::vector<u32> all(model.meshes[m].vertexCount());
            for (u32 v = 0; v < all.size(); ++v)
                all[v] = v;
            picks.Of(m).SetAll(all);
        }
        return picks;
    }
    Offer offer(context, meshes);
    for (const u32 m : meshes) {
        const PreparedMesh* view = offer.View(m);
        if (!view)
            continue;
        const std::vector<u32> ids = QueryElements(session, *view, m, MeshLevel::Vertex, *where, error);
        if (!error.empty())
            return picks;
        std::vector<u8> chosen(view->cast.positions.size(), 0);
        for (const u32 id : ids)
            if (id < chosen.size())
                chosen[id] = 1;
        const std::vector<u32>& vertexOf = view->report.vertexOf;
        std::vector<u32> vertices;
        for (u32 v = 0; v < model.meshes[m].vertexCount(); ++v) {
            const u32 w = v < vertexOf.size() ? vertexOf[v] : v;
            if (w < chosen.size() && chosen[w])
                vertices.push_back(v);
        }
        picks.Of(m).SetAll(vertices);
    }
    return picks;
}

bool HasBones(const wem::Model& model) {
    for (const wem::Node& node : model.nodes.nodes)
        if (node.kind == wem::NodeKind::Bone && !node.removed)
            return true;
    return false;
}

std::string Counts(const wem::skinning::SkinResult& result) {
    return std::to_string(result.changed) + " point(s) written" +
           (result.locked ? ", " + std::to_string(result.locked) + " locked left alone" : std::string()) +
           (result.refused ? ", " + std::to_string(result.refused) + " refused" : std::string());
}

CommandResult Committed(EditSession& session, SkinRun run, std::string text) {
    CommandResult result;
    result.data.set("written", Num(run.result.changed));
    result.data.set("locked", Num(run.result.locked));
    if (!run.edit.empty())
        session.Commit(std::move(run.edit));
    if (!run.setup.empty())
        session.Commit(std::move(run.setup));
    result.text = std::move(text);
    return result;
}

CommandResult SkinAuto(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    enum class Mode : u8 { Heat, Geodesic, Envelope, Rigid };
    const Mode mode = args.Enum("mode",
                                {{"heat", Mode::Heat},
                                 {"geodesic", Mode::Geodesic},
                                 {"envelope", Mode::Envelope},
                                 {"rigid_islands", Mode::Rigid}},
                                Mode::Heat);
    if (!args.Ok())
        return args.Failed();
    if (mode == Mode::Heat || mode == Mode::Geodesic) {
        std::string error;
        std::optional<SkinAutoJob> job = PrepareSkinAuto(context, json, error);
        if (!job)
            return CommandResult::Fail(error);
        SolveSkinGenerate(job->job, wem::skinning::GenerateControl{});
        return FinishSkinAuto(session, *job);
    }
    wem::Model& model = session.Document().models[session.ModelIndex()];
    if (!HasBones(model))
        return CommandResult::Fail("The model has no bones to skin to; rig_build or node_edit add them first.");
    std::string error;
    const SkinSelection picks = ScopeOf(context, args, true, error);
    if (!error.empty())
        return CommandResult::Fail(error);
    const std::span<const wem::skinning::PointTable> points = session.AllPoints();
    if (mode == Mode::Rigid) {
        RigidIslandRun done = RunRigidPerIsland(model, picks, points, args.Bool("split_islands", false));
        const std::string text = "Rigid per island: " + std::to_string(done.islands) + " island(s), " +
                                 Counts(done.run.result) + ".";
        return Committed(session, std::move(done.run), text);
    }
    const wem::skinning::EnvelopePreset preset = args.Enum("preset",
                                                           {{"organic", wem::skinning::EnvelopePreset::Organic},
                                                            {"mechanical", wem::skinning::EnvelopePreset::Mechanical},
                                                            {"hybrid", wem::skinning::EnvelopePreset::Hybrid}},
                                                           wem::skinning::EnvelopePreset::Organic);
    if (!args.Ok())
        return args.Failed();
    std::vector<u32> bones;
    for (u32 n = 0; n < model.nodes.size(); ++n)
        if (model.nodes.nodes[n].kind == wem::NodeKind::Bone && !model.nodes.nodes[n].removed &&
            !model.nodes.nodes[n].skin.locked)
            bones.push_back(n);
    // Each bone's envelope measured by the preset and saved, then applied: the
    // panel's preset button and Apply, in that order.
    for (const u32 bone : bones) {
        SkinSetupEdit saved = SaveEnvelope(model, bone, MeasuredEnvelope(model, points, picks, bone, preset));
        if (!saved.empty())
            session.Commit(std::move(saved));
    }
    SkinRun run = ApplyEnvelopes(model, picks, session.AllPoints(), bones);
    const std::string text = "Envelopes on " + std::to_string(bones.size()) + " bone(s): " + Counts(run.result) + ".";
    return Committed(session, std::move(run), text);
}

CommandResult SkinOpCommand(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    enum class Kind : u8 { Weights, Mirror, Transfer };
    struct Named {
        std::string_view name;
        Kind kind;
        SkinOp op;
    };
    static constexpr Named kOps[] = {
        {"rigid", Kind::Weights, SkinOp::Rigid},       {"set", Kind::Weights, SkinOp::Set},
        {"add", Kind::Weights, SkinOp::Add},           {"scale", Kind::Weights, SkinOp::Scale},
        {"remove", Kind::Weights, SkinOp::Remove},     {"normalize", Kind::Weights, SkinOp::Normalize},
        {"prune", Kind::Weights, SkinOp::Prune},       {"limit", Kind::Weights, SkinOp::Limit},
        {"replace", Kind::Weights, SkinOp::Replace},   {"smooth", Kind::Weights, SkinOp::Smooth},
        {"lock", Kind::Weights, SkinOp::Lock},         {"unlock", Kind::Weights, SkinOp::Unlock},
        {"unify", Kind::Weights, SkinOp::Unify},
        {"mirror", Kind::Mirror, SkinOp::Rigid},       {"transfer", Kind::Transfer, SkinOp::Rigid},
    };
    const std::string name = args.String("op");
    const auto found = std::find_if(std::begin(kOps), std::end(kOps), [&](const Named& n) { return n.name == name; });
    if (found == std::end(kOps))
        return CommandResult::Fail("op '" + name + "' is not one of: rigid, set, add, scale, remove, normalize, "
                                   "prune, limit, replace, smooth, lock, unlock, unify, mirror, transfer.");
    wem::Model& model = session.Document().models[session.ModelIndex()];
    std::string error;
    const SkinSelection picks = ScopeOf(context, args, found->kind != Kind::Weights, error);
    if (!error.empty())
        return CommandResult::Fail(error);
    const std::span<const wem::skinning::PointTable> points = session.AllPoints();
    if (found->kind == Kind::Mirror) {
        MirrorRequest request;
        request.axis = args.Enum("axis",
                                 {{"x", wem::skinning::MirrorAxis::X},
                                  {"y", wem::skinning::MirrorAxis::Y},
                                  {"z", wem::skinning::MirrorAxis::Z}},
                                 wem::skinning::MirrorAxis::Y);
        request.positive = args.Bool("positive", true);
        if (!args.Ok())
            return args.Failed();
        MirrorRun done = MirrorSkin(model, picks, points, request);
        std::string text = "Mirrored the skin from the " + std::string(request.positive ? "+" : "-") + " side: " +
                           Counts(done.run.result) + ".";
        if (done.unmapped)
            text += " " + std::to_string(done.unmapped) + " point(s) found no mirror and were left.";
        CommandResult result = Committed(session, std::move(done.run), text);
        result.data.set("unmapped", Num(done.unmapped));
        return result;
    }
    if (found->kind == Kind::Transfer) {
        std::vector<u32> sources =
            args.Has("sources") ? args.Handles(HandleKind::Mesh, "sources") : DefaultTransferSources(model, picks);
        const f32 reach = args.Number("max_distance", 0.0f);
        if (!args.Ok())
            return args.Failed();
        TransferRun done = TransferSkin(model, picks, points, sources, reach > 0.0f ? reach : 1e30f);
        const std::string text = "Transferred " + std::to_string(done.transferred) + " point(s); " +
                                 std::to_string(done.unreached) + " found no source in reach.";
        CommandResult result = Committed(session, std::move(done.run), text);
        result.data.set("unreached", Num(done.unreached));
        return result;
    }
    SkinOpRequest request;
    request.op = found->op;
    if (const std::optional<u32> bone = args.OptionalHandle(HandleKind::Node, "bone"))
        request.bone = *bone;
    if (const std::optional<u32> target = args.OptionalHandle(HandleKind::Node, "target"))
        request.target = *target;
    request.value = args.Number("value", found->op == SkinOp::Smooth ? 0.5f : 0.0f);
    request.width = static_cast<u32>(std::clamp(args.Number("width", 4.0f), 1.0f, 8.0f));
    request.passes =
        static_cast<u32>(std::clamp(args.Number("passes", 1.0f), 1.0f, static_cast<f32>(kMaxSmoothPasses)));
    if (!args.Ok())
        return args.Failed();
    const SkinCommandCheck check = CanRunSkin(model, picks, points, request);
    if (!check.ok())
        return CommandResult::Fail(std::string(i18n::English(SkinRefusalKey(check.refusal))) + " (skin_op " + name +
                                   ": pass bone, and a scope by mesh or where.)");
    SkinRun run = RunSkin(model, picks, points, request);
    // The text first: the call below moves `run`.
    const std::string text = "skin_op " + name + ": " + Counts(run.result) + ".";
    return Committed(session, std::move(run), text);
}


// ---- Parts, paste, soften, the mirror, test poses and Classic (MCP_NEXT_PLAN.md 5.6) ------

const char* kNoScope = "Name the vertices: mesh, or where over it.";

CommandResult SkinNewPart(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 parent = args.Handle(HandleKind::Node, "parent");
    const std::optional<Vector3f> pivot = args.Vec3("pivot");
    if (!args.Ok())
        return args.Failed();
    std::string error;
    const SkinSelection picks = ScopeOf(context, args, false, error);
    if (!error.empty())
        return CommandResult::Fail(error);
    if (picks.Empty())
        return CommandResult::Fail(kNoScope);
    wem::Model& model = session.Document().models[session.ModelIndex()];
    const Vector3f at = pivot ? *pivot : model.nodes.nodes[parent].pivot;
    NewPartEdit made = NewPart(model, picks, session.AllPoints(), parent, at);
    if (made.empty())
        return CommandResult::Fail("No part was made.");
    const u32 bone = made.node.node;
    session.Commit(std::move(made));
    CommandResult result;
    result.text = "Made the bone '" + session.Handles().HandleOf(HandleKind::Node, bone) +
                  "' under the parent, and gave it those points rigidly.";
    result.data.set("bone", Str(session.Handles().HandleOf(HandleKind::Node, bone)));
    return result;
}

CommandResult SkinPaste(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const json::Value* from = args.Raw("from");
    if (!from || !from->isObject())
        return CommandResult::Fail("from is required: the points to copy, {mesh, where}, as the scope reads them.");
    Args source(*from, session);
    std::string error;
    const SkinSelection copied = ScopeOf(context, source, false, error);
    if (!error.empty() || !source.Ok())
        return CommandResult::Fail("from: " + (error.empty() ? source.Error() : error));
    const SkinSelection picks = ScopeOf(context, args, false, error);
    if (!error.empty())
        return CommandResult::Fail(error);
    if (copied.Empty() || picks.Empty())
        return CommandResult::Fail(kNoScope);
    const bool nearest = args.Bool("nearest", false);
    wem::Model& model = session.Document().models[session.ModelIndex()];
    const SkinClipboard clipboard = CopySkin(model, copied, session.AllPoints(), /*wholeSelection=*/true);
    SkinRun run = nearest ? PasteNearestSkin(model, picks, session.AllPoints(), clipboard)
                          : PasteSkin(model, picks, session.AllPoints(), clipboard);
    if (run.edit.empty())
        return CommandResult::Fail("Nothing changed: those points hold those weights.");
    const std::string text = std::string(nearest ? "Pasted each point the nearest copied point's weights: "
                                                 : "Pasted the first copied point's weights: ") +
                             Counts(run.result) + ".";
    return Committed(session, std::move(run), text);
}

CommandResult SkinSoften(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 bone = args.Handle(HandleKind::Node, "bone");
    const std::optional<u32> partner = args.OptionalHandle(HandleKind::Node, "partner");
    const f32 spread = std::clamp(args.Number("spread", 1.0f), 0.0f, 1.0f);
    if (!args.Ok())
        return args.Failed();
    std::string error;
    const SkinSelection picks = ScopeOf(context, args, false, error);
    if (!error.empty())
        return CommandResult::Fail(error);
    if (picks.Empty())
        return CommandResult::Fail(kNoScope);
    wem::Model& model = session.Document().models[session.ModelIndex()];
    const u32 other = partner ? *partner : SoftenPartner(model, picks, session.AllPoints(), bone);
    if (other == wem::kInvalidNode)
        return CommandResult::Fail("No partner bone shares those points with the bone: name partner.");
    SkinRun run = Soften(model, picks, session.AllPoints(), bone, other, spread);
    if (run.edit.empty())
        return CommandResult::Fail("Nothing changed.");
    const std::string text = "Softened the boundary between '" + session.Handles().HandleOf(HandleKind::Node, bone) +
                             "' and '" + session.Handles().HandleOf(HandleKind::Node, other) + "': " +
                             Counts(run.result) + ".";
    return Committed(session, std::move(run), text);
}

CommandResult SkinMirrorFrom(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    MirrorRequest request;
    request.axis = args.Enum("axis",
                             {{"x", wem::skinning::MirrorAxis::X},
                              {"y", wem::skinning::MirrorAxis::Y},
                              {"z", wem::skinning::MirrorAxis::Z}},
                             wem::skinning::MirrorAxis::Y);
    request.positive = args.Bool("positive", true);
    request.topology = args.Bool("topology", true);
    if (!args.Ok())
        return args.Failed();
    std::string error;
    const SkinSelection picks = ScopeOf(context, args, true, error);
    if (!error.empty())
        return CommandResult::Fail(error);
    MirrorRun done = MirrorFromSelection(session.Document().models[session.ModelIndex()], picks, session.AllPoints(),
                                         request);
    std::string text = "Mirrored the weights from the named side onto the other: " + Counts(done.run.result) + ".";
    if (done.unmapped)
        text += " " + std::to_string(done.unmapped) + " point(s) found no mirror and were left.";
    CommandResult result = Committed(session, std::move(done.run), text);
    result.data.set("unmapped", Num(done.unmapped));
    return result;
}

CommandResult SkinMirrorOverride(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 bone = args.Handle(HandleKind::Node, "bone");
    const u32 other = args.Has("other") ? args.Handle(HandleKind::Node, "other") : wem::kInvalidNode;
    if (!args.Ok())
        return args.Failed();
    SkinSetupEdit edit = SetMirrorOverride(session.Document().models[session.ModelIndex()], bone, other);
    if (edit.empty())
        return CommandResult::Fail("Nothing changed: the bone mirrors onto that one already.");
    session.Commit(std::move(edit));
    CommandResult result;
    result.text = other == wem::kInvalidNode ? "The bone's mirror is found by name again."
                                             : "The bone mirrors onto '" +
                                                   session.Handles().HandleOf(HandleKind::Node, other) + "'.";
    return result;
}

CommandResult SkinTestPose(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const std::string action = args.String("action", "save");
    const std::string name = args.String("name");
    wem::Model& model = session.Document().models[session.ModelIndex()];
    u32 pose = wem::kInvalidIndex;
    if (const json::Value* given = args.Raw("pose"); given && given->isNumber() && given->asNumber() >= 0 &&
                                                     given->asNumber() < model.testPoses.size())
        pose = given->asU32();
    else if (given && given->isString())
        for (u32 i = 0; i < model.testPoses.size(); ++i)
            if (model.testPoses[i].name == given->asString())
                pose = i;
    if (action != "save" && pose == wem::kInvalidIndex)
        return CommandResult::Fail("pose names no test pose: give its index or name.");
    SkinSetupEdit edit;
    if (action == "save") {
        const std::optional<u32> clip = args.OptionalHandle(HandleKind::Clip, "clip");
        const f32 ms = args.Number("ms", 0.0f);
        if (!args.Ok())
            return args.Failed();
        if (name.empty())
            return CommandResult::Fail("name is required: the pose saved under it, replacing one of that name.");
        edit = SaveTestPose(model, name, clip.value_or(wem::kInvalidIndex), clip ? ms : 0.0f, {});
    } else if (action == "rename") {
        edit = RenameTestPose(model, pose, name);
    } else {
        edit = DeleteTestPose(model, pose);
    }
    if (edit.empty())
        return CommandResult::Fail("Nothing changed.");
    session.Commit(std::move(edit));
    CommandResult result;
    result.text = action == "save"     ? "Saved the test pose '" + name + "'."
                  : action == "rename" ? "Renamed the test pose to '" + name + "'."
                                       : std::string("Deleted the test pose.");
    return result;
}

CommandResult SkinClearEnvelope(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 bone = args.Handle(HandleKind::Node, "bone");
    if (!args.Ok())
        return args.Failed();
    SkinSetupEdit edit = ClearEnvelope(session.Document().models[session.ModelIndex()], bone);
    if (edit.empty())
        return CommandResult::Fail("That bone has no saved envelope.");
    session.Commit(std::move(edit));
    CommandResult result;
    result.text = "Cleared the bone's envelope.";
    return result;
}

CommandResult SkinClassic(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    wem::Document& document = session.Document();
    if (!document.carries(wem::ProfileId::Wc3Classic))
        return CommandResult::Fail("The document carries no Classic profile: profile_edit add makes one.");
    std::string error;
    const SkinSelection picks = ScopeOf(context, args, false, error);
    if (!error.empty())
        return CommandResult::Fail(error);
    if (picks.Empty())
        return CommandResult::Fail(kNoScope);
    const WrittenSkins classic =
        ReadWrittenSkins(document, session.ModelIndex(), session.DrawnProfile(), wem::ProfileId::Wc3Classic);
    if (!classic.classic)
        return CommandResult::Fail("The Classic file's groups could not be read.");
    SkinEdit edit = QuantizeToClassic(document.models[session.ModelIndex()], picks, session.AllPoints(), classic.meshes);
    if (edit.empty())
        return CommandResult::Fail("Nothing changed: those points weigh as Classic writes them already.");
    session.Commit(std::move(edit));
    CommandResult result;
    result.text = "Wrote those points' weights as the Classic file groups them.";
    return result;
}


CommandResult ValidateSkin(CommandContext& context, const json::Value&) {
    const EditSession& session = context.session;
    const wem::Document& document = session.Document();
    const wem::Model& model = document.models[session.ModelIndex()];
    const wem::ProfileId profile = WrittenProfile(session);
    const WrittenSkins written = ReadWrittenSkins(document, session.ModelIndex(), profile);
    const SkinProblems problems = FindSkinProblems(model, profile, written, session.AllPoints());
    CommandResult result;
    json::Value issues = json::Value::array();
    u32 errors = 0;
    u32 warnings = 0;
    const auto add = [&](bool error, const char* code, const std::string& message) {
        (error ? errors : warnings) += 1;
        if (issues.size() >= kIssueRows)
            return;
        json::Value row = json::Value::object();
        row.set("severity", Str(error ? "error" : "warning"));
        row.set("code", Str(code));
        row.set("message", Str(message));
        issues.push(std::move(row));
    };
    struct Kind {
        const char* code;
        bool error;
        const char* says;
    };
    static constexpr Kind kKinds[kSkinProblemKinds] = {
        {"Unskinned", true, "point(s) weigh to no bone: skin_auto, or skin_op rigid over them"},
        {"Unnormalised", false, "point(s) whose weights do not sum to 1: skin_op normalize"},
        {"OverLimit", true, "point(s) with more influences than the profile writes: skin_op limit"},
        {"NonBone", true, "point(s) weighted to a node that is not a bone: skin_op remove it"},
        {"WrittenDiffers", false, "point(s) the file will hold differently from the document"},
        {"PointDisagrees", false, "point(s) whose seam twins hold different weights: skin_op unify"},
        {"ClassicMerged", false, "point(s) the classic 256-group limit rebinds"},
    };
    json::Value counts = json::Value::object();
    for (u32 k = 0; k < kSkinProblemKinds; ++k) {
        counts.set(kKinds[k].code, Num(problems.points[k]));
        if (problems.points[k])
            add(kKinds[k].error, kKinds[k].code, std::to_string(problems.points[k]) + " " + kKinds[k].says + ".");
    }
    // Cross-side leaks: a vertex clearly on one side weighted to the other
    // side's bone, past the tenth or so a blend across the middle gives one
    // (heat over a body with no gap between the legs does).
    f32 halfWidth = 0.0f;
    for (const wem::Mesh& mesh : model.meshes)
        halfWidth = (std::max)(halfWidth, (std::max)(std::abs(mesh.bounds.minimum.y), std::abs(mesh.bounds.maximum.y)));
    const f32 clearly = 0.15f * halfWidth;
    u32 leaks = 0;
    std::string example;
    for (u32 m = 0; m < model.meshes.size(); ++m) {
        const wem::Mesh& mesh = model.meshes[m];
        const std::span<const Vector3f> at =
            mesh.attributes.get<Vector3f>(wem::geom::names::kPosition, wem::geom::Domain::Vertex);
        for (u32 v = 0; v < mesh.skin.vertexCount() && v < at.size(); ++v) {
            if (std::abs(at[v].y) < clearly)
                continue;
            const wem::RigSide side = at[v].y > 0.0f ? wem::RigSide::Left : wem::RigSide::Right;
            for (const wem::geom::Influence& one : mesh.skin.forVertex(v)) {
                if (one.weight < 0.25f || one.bone >= model.nodes.size())
                    continue;
                const wem::RigSide bone = model.nodes.nodes[one.bone].rig.side;
                if (bone != wem::RigSide::Centre && bone != side) {
                    ++leaks;
                    if (leaks <= 3)
                        example += (example.empty() ? "" : "; ") + std::string("mesh ") +
                                   std::string(session.Handles().HandleOf(HandleKind::Mesh, m)) + " vertex " +
                                   std::to_string(v) + " at y " + std::to_string(at[v].y) + " -> " +
                                   std::string(session.Handles().HandleOf(HandleKind::Node, one.bone)) + " " +
                                   std::to_string(one.weight);
                    break;
                }
            }
        }
    }
    counts.set("CrossSideLeak", Num(leaks));
    if (leaks)
        add(false, "CrossSideLeak",
            std::to_string(leaks) + " vertex(es) on one side weigh to the other side's bone (" + example +
                "): skin_op mirror from the good side, or remove that bone over them.");
    result.data.set("ok", json::Value::boolean(errors == 0));
    result.data.set("errors", Num(errors));
    result.data.set("warnings", Num(warnings));
    result.data.set("counts", std::move(counts));
    result.data.set("issues", std::move(issues));
    result.text = "skin: " + std::to_string(errors) + " error(s), " + std::to_string(warnings) + " warning(s).";
    return result;
}

} // namespace

std::optional<SkinAutoJob> PrepareSkinAuto(CommandContext& context, const json::Value& json, std::string& error) {
    EditSession& session = context.session;
    Args args(json, session);
    const SkinGenerator method = args.Enum(
        "mode", {{"heat", SkinGenerator::Heat}, {"geodesic", SkinGenerator::Geodesic}}, SkinGenerator::Heat);
    if (!args.Ok()) {
        error = args.Error();
        return std::nullopt;
    }
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    if (!HasBones(model)) {
        error = "The model has no bones to skin to; rig_build or node_edit add them first.";
        return std::nullopt;
    }
    const SkinSelection picks = ScopeOf(context, args, true, error);
    if (!error.empty())
        return std::nullopt;
    session.Settle();
    SkinAutoJob out;
    out.job = PrepareSkinGenerate(model, picks, session.AllPoints(), method, session.Revision());
    if (out.job.empty()) {
        error = "Nothing to skin: no mesh has a point in the scope.";
        return std::nullopt;
    }
    out.serial = session.Serial();
    out.generation = session.Generation();
    return out;
}

CommandResult FinishSkinAuto(EditSession& session, const SkinAutoJob& prepared) {
    if (prepared.job.run.cancelled)
        return CommandResult::Fail("The skin run was stopped; nothing was written.");
    if (session.Serial() != prepared.serial || session.Generation() != prepared.generation)
        return CommandResult::Fail("The model changed while the skin was solving; nothing was written. Run it "
                                   "again.");
    wem::Model& model = session.Document().models[session.ModelIndex()];
    SkinGenerateRun done = FinishSkinGenerate(model, session.AllPoints(), prepared.job, session.Revision());
    if (done.stale)
        return CommandResult::Fail("The model changed while the skin was solving; nothing was written.");
    const std::string text = std::string(prepared.job.method == SkinGenerator::Heat ? "Heat" : "Geodesic") +
                             " skin over " + std::to_string(prepared.job.meshes.size()) + " mesh(es) in " +
                             std::to_string(static_cast<i32>(prepared.job.seconds * 1000.0)) + " ms: " +
                             Counts(done.run.result) +
                             (done.unreached ? "; " + std::to_string(done.unreached) +
                                                   " point(s) no bone reached went to the nearest"
                                             : std::string()) +
                             ". validate {domains:[\"skin\"]} next.";
    CommandResult result = Committed(session, std::move(done.run), text);
    result.data.set("unreached", Num(done.unreached));
    return result;
}

void RegisterSkinCommands(CommandRegistry& r) {
    // The solves run on a task, from the skin_auto tool; inline they stall the frame.
    static constexpr std::string_view kSolveModes[] = {"heat", "geodesic"};
    r.Add("skin_auto", "Skin meshes to the bones: heat (Pinocchio's bone heat), geodesic, envelope {preset}, or "
                       "rigid_islands; over a mesh, a where, or every mesh. One whole-binding step.",
          R"({"type":"object","properties":{
            "mode":{"type":"string","enum":["heat","geodesic","envelope","rigid_islands"],"default":"heat"},
            "mesh":{"description":"A mesh handle or a list; every mesh when absent."},
            "where":{"type":"object","description":"Vertices, as select's where reads them."},
            "preset":{"type":"string","enum":["organic","mechanical","hybrid"],"default":"organic"},
            "split_islands":{"type":"boolean","default":false}},
            "additionalProperties":false})",
          CommandHints{.job = true, .jobModes = kSolveModes}, SkinAuto);
    r.Add("skin_op", "Weight commands over a vertex scope: rigid/set/add/scale/remove {bone, value}, normalize, "
                     "prune {value}, limit {width}, replace {bone, target}, smooth, lock, unlock, unify (seam twins "
                     "agree), mirror {axis, positive}, transfer {sources, max_distance}.",
          R"({"type":"object","properties":{
            "op":{"type":"string","enum":["rigid","set","add","scale","remove","normalize","prune","limit","replace","smooth","lock","unlock","unify","mirror","transfer"]},
            "bone":{"type":"string"},"target":{"type":"string"},
            "value":{"type":"number"},"width":{"type":"integer","minimum":1,"maximum":8},
            "passes":{"type":"integer","minimum":1,"maximum":20,"description":"smooth only"},
            "axis":{"type":"string","enum":["x","y","z"]},"positive":{"type":"boolean"},
            "sources":{"description":"Mesh handles to transfer from."},"max_distance":{"type":"number","minimum":0},
            "mesh":{"description":"A mesh handle or a list; every mesh when absent."},
            "where":{"type":"object","description":"Vertices, as select's where reads them."}},
            "required":["op"],"additionalProperties":false})",
          {}, SkinOpCommand);
    r.Add("validate_skin", "Skin checks: unskinned, unnormalised and over-limit points, non-bone influences, what the "
                           "file writes differently, seam twins that disagree, and cross-side leaks.",
          R"({"type":"object","properties":{},"additionalProperties":false})", {true, false, true, false},
          ValidateSkin);

    // Parts, paste, soften, the mirror, test poses and Classic (MCP_NEXT_PLAN.md 5.6).
    const std::string scope = R"("mesh":{"description":"A mesh handle or a list."},"where":{"type":"object","description":"Vertices, as select's where reads them."})";
    r.Add("skin_new_part", "Make a bone under parent at pivot (the parent's pivot by default) and give it the named "
                           "points rigidly: a part that moves on its own.",
          R"({"type":"object","properties":{"parent":{"type":"string"},
            "pivot":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},)" + scope +
              R"(},"required":["parent"],"additionalProperties":false})",
          {}, SkinNewPart);
    r.Add("skin_paste", "Copy the weights of the points from names and paste them onto the named points: the first "
                        "copied point's to all, or each its nearest copied point's.",
          R"({"type":"object","properties":{"from":{"type":"object","description":"{mesh, where}: the points copied."},
            "nearest":{"type":"boolean","default":false},)" + scope +
              R"(},"required":["from"],"additionalProperties":false})",
          {}, SkinPaste);
    r.Add("skin_soften", "Soften the boundary between a bone and its partner (found when absent) over the named points.",
          R"({"type":"object","properties":{"bone":{"type":"string"},"partner":{"type":"string"},
            "spread":{"type":"number","minimum":0,"maximum":1,"default":1,"description":"How much of the band blends."},)" + scope +
              R"(},"required":["bone"],"additionalProperties":false})",
          {}, SkinSoften);
    r.Add("skin_mirror_from", "Mirror weights from the side the named points are on onto the other (the whole model "
                              "from the positive side when none are named).",
          R"({"type":"object","properties":{"axis":{"type":"string","enum":["x","y","z"],"default":"y"},
            "positive":{"type":"boolean","default":true},"topology":{"type":"boolean","default":true},)" + scope +
              R"(},"additionalProperties":false})",
          {}, SkinMirrorFrom);
    r.Add("skin_mirror_override", "Name the bone a bone mirrors onto, where the names do not pair them; none clears it.",
          R"({"type":"object","properties":{"bone":{"type":"string"},"other":{"type":"string"}},
            "required":["bone"],"additionalProperties":false})",
          {.idempotent = true}, SkinMirrorOverride);
    r.Add("skin_test_pose", "Save a test pose (rest, or a clip at ms) under a name, rename one, or delete one.",
          R"({"type":"object","properties":{"action":{"type":"string","enum":["save","rename","delete"],"default":"save"},
            "name":{"type":"string"},"pose":{"description":"A test pose's index or name."},
            "clip":{"type":"string"},"ms":{"type":"number","minimum":0}},"additionalProperties":false})",
          {}, SkinTestPose);
    r.Add("skin_clear_envelope", "Clear a bone's saved envelope.",
          R"({"type":"object","properties":{"bone":{"type":"string"}},"required":["bone"],"additionalProperties":false})",
          {.destructive = true, .idempotent = true}, SkinClearEnvelope);
    r.Add("skin_classic", "Write the named points' weights as the Classic file groups them (four bones, 256 groups).",
          R"({"type":"object","properties":{)" + scope + R"(},"additionalProperties":false})",
          {.idempotent = true}, SkinClassic);
}

} // namespace whiteout::flakes::edit::commands
