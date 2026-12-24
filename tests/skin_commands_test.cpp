// ============================================================================
// The skin commands an agent calls (MCP_SERVER_PLAN.md G-M3 item 2): heat
// through the job's three steps, solved inline, on a rigged body leaves no
// vertex unskinned or unnormalised and nothing leaking across the middle; an
// injected leak and an injected unweighted vertex are both found; the other
// modes and ops run and undo whole. Headless: no device.
// ============================================================================

#include "edit/commands/command_registry.h"
#include "edit/commands/skin_jobs.h"
#include "edit/envelope_preview.h"
#include "edit/model_create.h"
#include "mcp/command_batch.h"

#include <whiteout/models/wem/reflect_bytes.h>

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <string>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
namespace commands = ::whiteout::flakes::edit::commands;
namespace json = ::whiteout::models::gltf::json;

namespace {

edit::EditSession NewSession() {
    edit::NewModelSpec spec;
    spec.profile = wem::ProfileId::Wc3Reforged;
    spec.name = "skin";
    return edit::EditSession(edit::NewModelDocument(spec), spec.profile);
}

json::Value Parsed(const std::string& text) {
    json::ParseResult parsed = json::Parse(text);
    REQUIRE(parsed.ok());
    return *parsed.value;
}

/// As the curated tools call: skin_auto's solves run here as its job would.
commands::CommandResult Call(edit::EditSession& session, const char* command, const std::string& args) {
    const commands::CommandSpec* spec = commands::Registry().Get(command);
    REQUIRE(spec != nullptr);
    return mcp::RunGrouped(session, *spec, Parsed(args), std::string("MCP: ") + command, nullptr, /*curated=*/true);
}

commands::CommandResult Ok(edit::EditSession& session, const char* command, const std::string& args) {
    commands::CommandResult r = Call(session, command, args);
    INFO(command << " " << args << ": " << r.error);
    REQUIRE(r.ok);
    return r;
}

f64 Count(const commands::CommandResult& checked, const char* kind) {
    const json::Value* counts = checked.data.find("counts");
    REQUIRE(counts != nullptr);
    return counts->numberOf(kind, -1);
}

/// A body 100 tall, cut fine enough to bend, and a biped rig in it.
void RiggedBody(edit::EditSession& session) {
    Ok(session, "mesh_create", R"({"primitive":"box","size":[12,24,50],"at":[0,0,50],"name":"Body"})");
    Ok(session, "mesh_subdivide", R"({"mesh":"Body","levels":2,"scheme":"linear"})");
    Ok(session, "rig_build", R"({"template":"biped","attachments":false})");
}

u32 NodeNamed(const edit::EditSession& session, const char* name) {
    const edit::HandleTable::Lookup found = session.Handles().Resolve(edit::HandleKind::Node, name);
    INFO(found.error);
    REQUIRE(found.Found());
    return found.index;
}

} // namespace

TEST_CASE("Heat through the job's steps leaves a clean skin", "[mcp][skin]") {
    edit::EditSession session = NewSession();
    RiggedBody(session);
    // The adapter's three steps, the solve inline.
    commands::CommandContext context{session};
    std::string error;
    std::optional<commands::SkinAutoJob> job = commands::PrepareSkinAuto(context, Parsed(R"({"mode":"heat"})"), error);
    INFO(error);
    REQUIRE(job.has_value());
    edit::SolveSkinGenerate(job->job, wem::skinning::GenerateControl{});
    session.BeginGroup("MCP: skin_auto heat");
    const commands::CommandResult done = commands::FinishSkinAuto(session, *job);
    INFO(done.error << done.text);
    REQUIRE(done.ok);
    session.EndGroup();

    const commands::CommandResult checked = Ok(session, "validate_skin", "{}");
    INFO(checked.text);
    CHECK(Count(checked, "Unskinned") == 0);
    CHECK(Count(checked, "Unnormalised") == 0);
    std::string issues;
    for (usize i = 0; i < checked.data.arrayOf("issues").size(); ++i)
        issues += checked.data.arrayOf("issues").at(i).stringOf("message") + " | ";
    INFO(issues);
    CHECK(Count(checked, "CrossSideLeak") == 0);

    // A finish against a document that moved since is refused, and writes nothing.
    std::optional<commands::SkinAutoJob> stale = commands::PrepareSkinAuto(context, Parsed(R"({"mode":"heat"})"), error);
    REQUIRE(stale.has_value());
    edit::SolveSkinGenerate(stale->job, wem::skinning::GenerateControl{});
    Ok(session, "node_add", R"({"kind":"helper","name":"Moved"})");
    const std::vector<u8> moved = wem::ReflectBytes(session.Document());
    const commands::CommandResult late = commands::FinishSkinAuto(session, *stale);
    REQUIRE_FALSE(late.ok);
    CHECK(late.error.find("changed") != std::string::npos);
    CHECK(wem::ReflectBytes(session.Document()) == moved);
}

TEST_CASE("An injected leak and an unweighted vertex are both found", "[mcp][skin]") {
    edit::EditSession session = NewSession();
    RiggedBody(session);
    Ok(session, "skin_auto", R"({"mode":"heat"})");
    wem::Model& model = session.Document().models[0];
    wem::Mesh& body = model.meshes.back();
    const std::span<const Vector3f> at = body.attributes.get<Vector3f>(wem::geom::names::kPosition,
                                                                      wem::geom::Domain::Vertex);
    // A vertex far on the right, weighted to the left hand; another with nothing.
    u32 right = wem::kInvalidIndex;
    u32 other = wem::kInvalidIndex;
    for (u32 v = 0; v < at.size(); ++v) {
        if (at[v].y < -20.0f && right == wem::kInvalidIndex)
            right = v;
        else if (std::abs(at[v].y) < 2.0f && other == wem::kInvalidIndex)
            other = v;
    }
    REQUIRE(right != wem::kInvalidIndex);
    REQUIRE(other != wem::kInvalidIndex);
    const wem::geom::Influence left{NodeNamed(session, "bone_hand_left"), 1.0f};
    edit::WriteVertexInfluences(body, right, std::span<const wem::geom::Influence>(&left, 1));
    edit::WriteVertexInfluences(body, other, {});
    const commands::CommandResult checked = Ok(session, "validate_skin", "{}");
    INFO(checked.text);
    CHECK(Count(checked, "CrossSideLeak") >= 1);
    CHECK(Count(checked, "Unskinned") >= 1);
    CHECK_FALSE(checked.data.boolOf("ok", true));
}

TEST_CASE("The other modes and the ops run and undo whole", "[mcp][skin]") {
    edit::EditSession session = NewSession();
    RiggedBody(session);
    for (const char* args : {R"({"mode":"rigid_islands"})", R"({"mode":"envelope","preset":"hybrid"})",
                             R"({"mode":"geodesic"})"}) {
        const std::vector<u8> before = wem::ReflectBytes(session.Document());
        Ok(session, "skin_auto", args);
        REQUIRE(session.Undo());
        CHECK(wem::ReflectBytes(session.Document()) == before);
    }
    Ok(session, "skin_auto", R"({"mode":"heat"})");
    const std::vector<u8> skinned = wem::ReflectBytes(session.Document());
    const std::string ops[] = {
        R"({"op":"rigid","bone":"head_bind_jnt","where":{"position":{"axis":"z","above":90}}})",
        R"({"op":"smooth","value":0.5})",
        R"({"op":"limit","width":2})",
        R"({"op":"mirror","axis":"y","positive":true})",
        R"({"op":"replace","bone":"bone_hand_left","target":"L_lwr_arm_bind_jnt"})",
    };
    for (const std::string& op : ops) {
        INFO(op);
        Ok(session, "skin_op", op);
        REQUIRE(session.Undo());
        CHECK(wem::ReflectBytes(session.Document()) == skinned);
    }
    // A refusal is the panel's own sentence.
    const commands::CommandResult refused = Call(session, "skin_op", R"({"op":"set","value":0.5})");
    REQUIRE_FALSE(refused.ok);
}

// ============================================================================
// The Envelopes tool's preview as the session holds it (§8.2): it is in the
// document, so whatever ends it says whether it stays.
// ============================================================================

TEST_CASE("An envelope preview is saved as it is shown, and an undo takes it back", "[skin][envelope]") {
    edit::EditSession session = NewSession();
    RiggedBody(session);
    Ok(session, "skin_auto", R"({"mode":"rigid_islands"})");
    const u32 hand = NodeNamed(session, "bone_hand_left");
    session.SetPrimaryBone(hand);
    wem::Model& model = session.Document().models[0];
    const auto bytes = [&] { return wem::ReflectBytes(session.Document()); };
    const std::vector<u8> before = bytes();
    session.MarkSaved({});
    REQUIRE_FALSE(session.Unsaved());

    std::shared_ptr<edit::EnvelopePreview> preview;
    edit::WriteEnvelopePreview(session, preview);
    REQUIRE(preview);
    CHECK(preview->open);
    CHECK_FALSE(preview->meshes.empty());
    const std::vector<u8> shown = bytes();
    REQUIRE(shown != before);
    // The tab's mark, and Undo's button.
    CHECK(session.Unsaved());
    CHECK(session.CanUndo());

    wem::Envelope wide;
    wide.innerStart = wide.innerEnd = 20.0f;
    wide.outerStart = wide.outerEnd = 60.0f;

    SECTION("what settles it journals it: a save, an export, a command") {
        session.Settle();
        CHECK_FALSE(preview->open);
        CHECK(bytes() == shown);
        CHECK(session.Undo());
        CHECK(bytes() == before);
        CHECK(session.Redo());
        CHECK(bytes() == shown);
    }
    SECTION("Undo puts it back and steps nothing else") {
        const u32 entries = session.PendingEdits();
        CHECK(session.Undo());
        CHECK_FALSE(preview->open);
        CHECK(bytes() == before);
        CHECK(session.PendingEdits() == entries);
        CHECK_FALSE(session.Unsaved());
    }
    SECTION("Cancel leaves the document as it was saved") {
        edit::CancelEnvelopePreview(session, *preview);
        CHECK(bytes() == before);
        CHECK_FALSE(session.Unsaved());
        CHECK(session.HostToken() == nullptr);
    }
    SECTION("a change of the envelope is its own entry, and the preview follows it") {
        edit::CommitEnvelope(session, preview, edit::SaveEnvelope(model, hand, wide));
        REQUIRE(preview->open);
        CHECK(preview->bone == hand);
        const std::vector<u8> followed = bytes();
        CHECK(followed != shown);
        // Cancelled, the envelope stays and the weights are the first ones.
        edit::CancelEnvelopePreview(session, *preview);
        REQUIRE(model.nodes.nodes[hand].skin.envelope.has_value());
        CHECK(session.Undo());
        CHECK(bytes() == before);
    }
    SECTION("applied after a change, it is two steps") {
        edit::CommitEnvelope(session, preview, edit::SaveEnvelope(model, hand, wide));
        edit::ApplyEnvelopePreview(session, *preview);
        CHECK_FALSE(preview->open);
        CHECK(session.Undo());
        CHECK(model.nodes.nodes[hand].skin.envelope.has_value());
        CHECK(session.Undo());
        CHECK(bytes() == before);
    }
    SECTION("written again, it is still one entry over the first weights") {
        model.nodes.nodes[hand].skin.envelope = wide;
        edit::WriteEnvelopePreview(session, preview);
        model.nodes.nodes[hand].skin.envelope.reset();
        edit::WriteEnvelopePreview(session, preview);
        CHECK(bytes() == shown);
        edit::ApplyEnvelopePreview(session, *preview);
        CHECK(session.Undo());
        CHECK(bytes() == before);
    }
}

TEST_CASE("A radius typed into an envelope moves its pair, and no digit on the way stays", "[skin][envelope]") {
    wem::Envelope base;
    base.innerStart = 3.0f;
    base.outerStart = 8.0f;
    base.innerEnd = 1.0f;
    base.outerEnd = 2.0f;

    // Outer typed to 12, a digit at a time: the 1 takes the inner one along,
    // and the 12 gives it back.
    wem::Envelope next = base;
    next.outerStart = 1.0f;
    wem::Envelope shown = edit::TypedEnvelope(base, base, next);
    CHECK(shown.outerStart == 1.0f);
    CHECK(shown.innerStart == 1.0f);
    next = shown;
    next.outerStart = 12.0f;
    shown = edit::TypedEnvelope(base, shown, next);
    CHECK(shown.outerStart == 12.0f);
    CHECK(shown.innerStart == 3.0f);

    // Inner past the outer pushes it, and one below 0 is 0.
    next = base;
    next.innerEnd = 5.0f;
    shown = edit::TypedEnvelope(base, base, next);
    CHECK(shown.innerEnd == 5.0f);
    CHECK(shown.outerEnd == 5.0f);
    CHECK(shown.innerStart == 3.0f);
    CHECK(shown.outerStart == 8.0f);
    next = base;
    next.outerEnd = -4.0f;
    shown = edit::TypedEnvelope(base, base, next);
    CHECK(shown.outerEnd == 0.0f);
    CHECK(shown.innerEnd == 0.0f);

    // Whoever saves one, it is a shape.
    wem::Model model;
    model.nodes.nodes.emplace_back();
    wem::Envelope crossed;
    crossed.innerStart = 4.0f;
    crossed.outerStart = 1.0f;
    edit::SaveEnvelope(model, 0, crossed);
    REQUIRE(model.nodes.nodes[0].skin.envelope.has_value());
    CHECK(model.nodes.nodes[0].skin.envelope->outerStart == 4.0f);
}
