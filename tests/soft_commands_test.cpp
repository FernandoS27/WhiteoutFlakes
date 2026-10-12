// ============================================================================
// The Workshop's Soft Body as commands (EDIT_MODE_SOFTBODY_DESIGN.md §17): a
// body made, remade, renamed, painted, folded and removed through the
// registry, each call one undo step. Headless.
// ============================================================================

#include "edit/commands/command_registry.h"
#include "edit/mesh_edits.h"
#include "edit/physics_edits.h"
#include "edit/soft_edits.h"
#include "mcp/command_batch.h"

#include "soft_figure.h"

#include <whiteout/models/wem/physics/soft_drip.h>
#include <whiteout/models/wem/physics/soft_fields.h>
#include <whiteout/models/wem/physics/soft_modes.h>
#include <whiteout/models/wem/physics/soft_run.h>
#include <whiteout/models/wem/physics/soft_step.h>
#include <whiteout/models/wem/reflect_bytes.h>
#include <whiteout/models/wem/validate.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <string>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
namespace geom = ::whiteout::models::wem::geom;
namespace commands = ::whiteout::flakes::edit::commands;
namespace json = ::whiteout::models::gltf::json;

namespace {

commands::CommandResult Call(edit::EditSession& session, const char* command, const std::string& args) {
    const commands::CommandSpec* spec = commands::Registry().Get(command);
    REQUIRE(spec != nullptr);
    json::ParseResult parsed = json::Parse(args);
    INFO(args);
    REQUIRE(parsed.ok());
    return mcp::RunGrouped(session, *spec, *parsed.value, std::string("MCP: ") + command);
}

commands::CommandResult Ok(edit::EditSession& session, const char* command, const std::string& args) {
    commands::CommandResult r = Call(session, command, args);
    INFO(command << " " << args << ": " << r.error);
    REQUIRE(r.ok);
    return r;
}

/// One call, then: one Undo puts the bytes back exactly, and Redo again.
commands::CommandResult UndoesWhole(edit::EditSession& session, const char* command, const std::string& args) {
    INFO(command << " " << args);
    const std::vector<u8> before = wem::ReflectBytes(session.Document());
    const commands::CommandResult r = Ok(session, command, args);
    INFO(r.text);
    const std::vector<u8> after = wem::ReflectBytes(session.Document());
    CHECK(after != before);
    REQUIRE(session.Undo());
    CHECK(wem::ReflectBytes(session.Document()) == before);
    REQUIRE(session.Redo());
    CHECK(wem::ReflectBytes(session.Document()) == after);
    return r;
}

const wem::PhysicsSet& Physics(const edit::EditSession& session) {
    return session.Document().models[session.ModelIndex()].physics;
}

/// `{"<key>":["<handle>"]<rest>}`: a call that names one thing of the model.
std::string Naming(const edit::EditSession& session, const char* key, edit::HandleKind kind, u32 index,
                   const std::string& rest = {}) {
    return std::string("{\"") + key + "\":[\"" + std::string(session.Handles().HandleOf(kind, index)) + "\"]" +
           rest + "}";
}

} // namespace

TEST_CASE("soft commands: a body is made, changed and removed, one undo step a call", "[soft][commands]") {
    edit::EditSession session{soft_fixture::Figure(), wem::ProfileId::Wc3Reforged};
    const std::vector<u8> untouched = wem::ReflectBytes(session.Document());
    CHECK(Ok(session, "soft_query", "{}").data.find("bodies")->size() == 0u);

    // By material: the tube, and not the box beside it.
    const commands::CommandResult made =
        UndoesWhole(session, "soft_make",
                    Naming(session, "materials", edit::HandleKind::Material, 0, R"(,"name":"Jelly","detail":6)"));
    REQUIRE(Physics(session).soft.size() == 1u);
    const wem::SoftBody& body = Physics(session).soft[0];
    CHECK(body.name == "Jelly");
    CHECK(body.meshes == std::vector<u32>{0});
    CHECK(made.data.find("points")->asU32() == 19u * 12u);
    CHECK(made.data.find("lumps")->find("surface")->asU32() == 6u);
    // The whole tube rides three bones in a chain: the two under the tip are
    // copied, and the tip too, since lumps of the surface hang from it.
    CHECK(made.data.find("lumps")->find("as_they_are")->asU32() == 0u);
    CHECK(made.data.find("lumps")->find("copies")->asU32() == 3u);
    CHECK(made.data.find("bones_added_in_a_file")->asU32() == 9u);
    CHECK(Ok(session, "soft_query", "{}").data.find("bodies")->size() == 1u);

    // The same points again are refused, and the call is told why.
    const commands::CommandResult taken =
        Call(session, "soft_make", Naming(session, "meshes", edit::HandleKind::Mesh, 0));
    CHECK(!taken.ok);
    CHECK(!taken.error.empty());
    // A second body beside it, by mesh.
    UndoesWhole(session, "soft_make", Naming(session, "meshes", edit::HandleKind::Mesh, 1));
    CHECK(Physics(session).soft.size() == 2u);
    // Two of them: a call has to say which.
    CHECK(!Call(session, "soft_remove", "{}").ok);
    UndoesWhole(session, "soft_remove", R"({"body":"Soft"})");
    REQUIRE(Physics(session).soft.size() == 1u);

    UndoesWhole(session, "soft_set", R"({"name":"Belly"})");
    CHECK(Physics(session).soft[0].name == "Belly");
    CHECK(!Call(session, "soft_set", R"({"name":""})").ok);

    const commands::CommandResult remade =
        UndoesWhole(session, "soft_remake", R"({"body":"Belly","detail":9,"copy_all":true})");
    CHECK(remade.data.find("lumps")->find("copies")->asU32() == 3u);
    CHECK(remade.data.find("lumps")->find("surface")->asU32() == 9u);

    // The points of the tip bone, half soft.
    const commands::CommandResult painted =
        UndoesWhole(session, "soft_paint", Naming(session, "bones", edit::HandleKind::Node, 2, R"(,"value":0.5)"));
    CHECK(painted.data.find("points")->asU32() == 10u * 12u);
    const auto softness = session.Document().models[0].meshes[0].attributes.get<f32>(
        geom::names::kSoftSoftness, geom::Domain::Vertex);
    const auto positions = session.Document().models[0].meshes[0].attributes.get<Vector3f>(
        geom::names::kPosition, geom::Domain::Vertex);
    for (u32 v = 0; v < positions.size(); ++v)
        CHECK(softness[v] == Catch::Approx(positions[v].z >= 3.0f - 1e-4f ? 0.5f : 1.0f));

    // Nothing to fold on a skin of two clean weights a point, dry or not.
    const commands::CommandResult dry = Ok(session, "soft_fold_weights", R"({"dry_run":true})");
    CHECK(dry.data.find("points_changed")->asU32() == 0u);
    CHECK(!Call(session, "soft_fold_weights", R"({"under":0.7})").ok);

    UndoesWhole(session, "soft_remove", "{}");
    CHECK(Physics(session).soft.empty());
    CHECK(wem::ReflectBytes(session.Document()) == untouched);
    // With none left, a call is told so.
    CHECK(!Call(session, "soft_remove", "{}").ok);
    CHECK(!Call(session, "soft_make", "{}").ok);
    CHECK(!Call(session, "soft_make", R"({"bones":["nobody"]})").ok);
}

TEST_CASE("soft commands: soft_split moves a body's faces to a section of their own, once", "[soft][commands][split]") {
    edit::EditSession session{soft_fixture::Figure(), wem::ProfileId::Wc3Reforged};
    // The whole tube is its section already: nothing to split, and the call is told so.
    Ok(session, "soft_make", Naming(session, "meshes", edit::HandleKind::Mesh, 0, R"(,"name":"Whole")"));
    const commands::CommandResult none = Call(session, "soft_split", "{}");
    CHECK(!none.ok);
    CHECK(none.error.find("Whole") != std::string::npos);
    Ok(session, "soft_remove", "{}");
    // The points of the tip bone: the tube's one section draws them beside the rest.
    Ok(session, "soft_make", Naming(session, "bones", edit::HandleKind::Node, 2, R"(,"name":"Tip")"));
    REQUIRE(session.Document().models[0].meshes[0].sections.size() == 1u);
    const commands::CommandResult split = UndoesWhole(session, "soft_split", R"({"body":"Tip"})");
    CHECK(split.data.find("sections")->asU32() == 1u);
    CHECK(split.text.find("Tip") != std::string::npos);
    CHECK(session.Document().models[0].meshes[0].sections.size() == 2u);
    // Once: the region is its own section now.
    CHECK(!Call(session, "soft_split", "{}").ok);
    CHECK(session.Document().models[0].meshes[0].sections.size() == 2u);
    CHECK(!Call(session, "soft_split", R"({"body":"Nobody"})").ok);
}

TEST_CASE("soft commands: a fold says what it would change before it writes", "[soft][commands]") {
    wem::Document figure = soft_fixture::Figure();
    // A trace of the far bone on every point under it.
    wem::Mesh& mesh = figure.models[0].meshes[0];
    for (u32 v = 0; v < mesh.vertexCount(); ++v) {
        std::vector<geom::Influence> skin(mesh.skin.forVertex(v).begin(), mesh.skin.forVertex(v).end());
        bool onFar = false;
        for (geom::Influence& influence : skin) {
            influence.weight *= 0.96f;
            onFar = onFar || influence.bone == 2;
        }
        if (!onFar) {
            skin.push_back({2, 0.04f});
            mesh.skin.assignVertex(v, skin);
        }
    }
    edit::EditSession session{figure, wem::ProfileId::Wc3Reforged};
    Ok(session, "soft_make", Naming(session, "meshes", edit::HandleKind::Mesh, 0));
    const std::vector<u8> before = wem::ReflectBytes(session.Document());
    const commands::CommandResult dry = Ok(session, "soft_fold_weights", R"({"dry_run":true})");
    const u32 changed = dry.data.find("points_changed")->asU32();
    CHECK(changed > 0u);
    // The clips turn the far bone, so the points that lose it move, and by how much is said.
    CHECK(dry.data.find("largest_shift")->asF32() > 0.0f);
    CHECK(wem::ReflectBytes(session.Document()) == before);
    const commands::CommandResult folded = UndoesWhole(session, "soft_fold_weights", "{}");
    CHECK(folded.data.find("points_changed")->asU32() == changed);
    CHECK(Ok(session, "soft_fold_weights", R"({"dry_run":true})").data.find("points_changed")->asU32() == 0u);
}

TEST_CASE("soft commands: an effect is added, changed, placed in clips and removed", "[soft][commands]") {
    edit::EditSession session{soft_fixture::Figure(), wem::ProfileId::Wc3Reforged};
    Ok(session, "soft_make", Naming(session, "meshes", edit::HandleKind::Mesh, 0, R"(,"name":"Jelly")"));
    const u32 id = Physics(session).soft[0].id;
    const auto effects = [&]() -> const std::vector<wem::SoftEffect>& { return Physics(session).soft[0].effects; };

    // Added with fields set, in one step.
    const commands::CommandResult added = UndoesWhole(
        session, "soft_effect_add", R"({"kind":"wobble","fields":{"amount":0.1,"name":"Sway","wobble":{"speed":2}}})");
    REQUIRE(effects().size() == 1u);
    CHECK(effects()[0].kind == wem::SoftEffectKind::Wobble);
    CHECK(effects()[0].name == "Sway");
    CHECK(effects()[0].amount == Catch::Approx(0.1f));
    REQUIRE(effects()[0].wobble.has_value());
    CHECK(effects()[0].wobble->speed == Catch::Approx(2.0f));
    CHECK(added.data.find("id")->asU32() == effects()[0].id);
    CHECK(Ok(session, "soft_query", "{}").data.find("bodies")->at(0).find("effects")->size() == 1u);
    // A kind there is not, and another kind's settings, are refused, and nothing is left behind.
    CHECK(!Call(session, "soft_effect_add", R"({"kind":"smoke"})").ok);
    CHECK(!Call(session, "soft_effect_add", R"({"kind":"inflate","fields":{"wobble":{"speed":2}}})").ok);
    CHECK(effects().size() == 1u);

    UndoesWhole(session, "soft_effect_set", R"({"effect":"Sway","fields":{"amount":0.2,"everywhere":true}})");
    CHECK(effects()[0].everywhere);
    CHECK(effects()[0].amount == Catch::Approx(0.2f));
    CHECK(!Call(session, "soft_effect_set", R"({"fields":{"id":7}})").ok);
    CHECK(!Call(session, "soft_effect_set", R"({"fields":{"amount":0.2}})").ok);
    CHECK(!Call(session, "soft_effect_set", R"({"effect":"Nobody","fields":{"amount":0.3}})").ok);

    // A second one, moved to run first.
    Ok(session, "soft_effect_add", R"({"kind":"inflate"})");
    REQUIRE(effects().size() == 2u);
    CHECK(effects()[1].name == "Inflate");
    const u32 inflate = effects()[1].id;
    const u32 sway = effects()[0].id;
    // Two of them: a call has to say which.
    CHECK(!Call(session, "soft_effect_set", R"({"fields":{"amount":0.5}})").ok);
    UndoesWhole(session, "soft_effect_set", R"({"effect":"Inflate","before":0})");
    CHECK(effects()[0].id == inflate);

    // Placed in one clip: a span, and the clip is set up for the bake.
    const std::string walk = session.Handles().HandleOf(edit::HandleKind::Clip, 1);
    const commands::CommandResult placed = UndoesWhole(
        session, "soft_span", R"({"effect":"Inflate","clip":")" + walk + R"(","from":0.2,"to":0.8,"ease_in":0.1})");
    CHECK(placed.data.find("clips_changed")->asU32() == 1u);
    std::vector<wem::SoftSpan> spans = wem::SoftSpansOf(session.Document(), 0, 1, id, inflate);
    REQUIRE(spans.size() == 1u);
    CHECK(spans[0].start == Catch::Approx(0.2f));
    CHECK(spans[0].end == Catch::Approx(0.8f));
    CHECK(spans[0].easeIn == Catch::Approx(0.1f));
    CHECK(spans[0].easeOut == 0.0f);
    CHECK(session.Document().clips[1].physics.has_value());
    CHECK(!session.Document().clips[0].physics.has_value());
    CHECK(wem::SoftSpansOf(session.Document(), 0, 0, id, inflate).empty());
    // A second span joins the first with add, and replaces it without.
    UndoesWhole(session, "soft_span",
                R"({"effect":"Inflate","clip":")" + walk + R"(","from":0.85,"to":0.95,"add":true})");
    CHECK(wem::SoftSpansOf(session.Document(), 0, 1, id, inflate).size() == 2u);
    CHECK(!Call(session, "soft_span", R"({"effect":"Inflate","clip":")" + walk + R"(","from":0.5,"to":0.4})").ok);
    CHECK(!Call(session, "soft_span", R"({"effect":"Inflate"})").ok);

    // In every animation, the whole clip.
    UndoesWhole(session, "soft_span", R"({"effect":"Sway","every":true})");
    for (u32 c = 0; c < session.Document().clips.size(); ++c) {
        spans = wem::SoftSpansOf(session.Document(), 0, c, id, sway);
        REQUIRE(spans.size() == 1u);
        CHECK(spans[0].start == 0.0f);
        CHECK(spans[0].end == Catch::Approx(session.Document().clips[c].duration));
    }
    UndoesWhole(session, "soft_span", R"({"effect":"Sway","clip":")" + walk + R"(","clear":true})");
    CHECK(wem::SoftSpansOf(session.Document(), 0, 1, id, sway).empty());
    CHECK(wem::SoftSpansOf(session.Document(), 0, 0, id, sway).size() == 1u);

    // An effect removed takes its spans; the body removed takes the rest.
    UndoesWhole(session, "soft_effect_remove", R"({"effect":"Inflate"})");
    CHECK(effects().size() == 1u);
    CHECK(wem::SoftAmountChannel(session.Document().models[0], id, inflate) == wem::kInvalidIndex);
    CHECK(wem::SoftSpansOf(session.Document(), 0, 1, id, inflate).empty());
    UndoesWhole(session, "soft_remove", "{}");
    for (const wem::AnimChannel& channel : session.Document().models[0].animChannels.channels)
        CHECK(!wem::IsSoftChannel(channel.target.channel));
    // The figure names no material, which is not this test's to mend: nothing structural is wrong.
    CHECK_FALSE(wem::Validate(session.Document(), wem::ValidateLevel::Structural).hasErrors());
}

TEST_CASE("soft commands: a body has one Jiggle, and says which of its bones swing", "[soft][commands]") {
    edit::EditSession session{soft_fixture::Figure(), wem::ProfileId::Wc3Reforged};
    Ok(session, "soft_make", Naming(session, "meshes", edit::HandleKind::Mesh, 0, R"(,"name":"Jelly")"));
    const auto body = [&]() -> const wem::SoftBody& { return Physics(session).soft[0]; };

    const commands::CommandResult added = UndoesWhole(
        session, "soft_effect_add", R"({"kind":"jiggle","fields":{"jiggle":{"looseness":1.5,"bounce":0.6}}})");
    REQUIRE(body().effects.size() == 1u);
    const wem::SoftEffect& jiggle = body().effects[0];
    CHECK(jiggle.kind == wem::SoftEffectKind::Jiggle);
    // On in every clip as it is added: it needs no span.
    CHECK(jiggle.everywhere);
    REQUIRE(jiggle.jiggle.has_value());
    CHECK(jiggle.jiggle->looseness == Catch::Approx(1.5f));
    CHECK(jiggle.jiggle->bounce == Catch::Approx(0.6f));
    CHECK(added.data.find("id")->asU32() == jiggle.id);
    // A second is refused, and the call is told why.
    const commands::CommandResult second = Call(session, "soft_effect_add", R"({"kind":"jiggle"})");
    CHECK(!second.ok);
    CHECK(!second.error.empty());
    CHECK(body().effects.size() == 1u);
    UndoesWhole(session, "soft_effect_set", R"({"fields":{"jiggle":{"weight":0.9,"keepInPlace":true}}})");
    CHECK(body().effects[0].jiggle->weight == Catch::Approx(0.9f));
    CHECK(body().effects[0].jiggle->keepInPlace);

    // The tube's tip is the one bone used as it is. Nobody has detected a rig
    // on the figure, and a chain of three bones has no limb: it swings.
    const auto tip = [&]() -> const wem::SoftLump& {
        for (const wem::SoftLump& lump : body().lumps)
            if (lump.kind == wem::SoftLumpKind::Bone)
                return lump;
        return body().lumps.front();
    };
    REQUIRE(tip().kind == wem::SoftLumpKind::Bone);
    CHECK(tip().node == 2u);
    CHECK(tip().swings);
    CHECK(Ok(session, "soft_query", "{}").data.find("bodies")->at(0).find("bones_that_do_not_swing")->size() == 0u);

    const commands::CommandResult stayed =
        UndoesWhole(session, "soft_swings", Naming(session, "bones", edit::HandleKind::Node, 2, R"(,"on":false)"));
    CHECK(!tip().swings);
    CHECK(stayed.data.find("bones_as_they_are")->asU32() == 1u);
    CHECK(stayed.data.find("swinging")->asU32() == 0u);
    CHECK(Ok(session, "soft_query", "{}").data.find("bodies")->at(0).find("bones_that_do_not_swing")->size() == 1u);
    // Said again, nothing changes and no step is made.
    const std::vector<u8> before = wem::ReflectBytes(session.Document());
    const commands::CommandResult again =
        Ok(session, "soft_swings", Naming(session, "bones", edit::HandleKind::Node, 2, R"(,"on":false)"));
    CHECK(!again.data.find("changed")->asBool());
    CHECK(wem::ReflectBytes(session.Document()) == before);
    // A copied bone has no choice: it always swings.
    CHECK(!Call(session, "soft_swings", Naming(session, "bones", edit::HandleKind::Node, 0, R"(,"on":false)")).ok);
    CHECK(!Call(session, "soft_swings", "{}").ok);

    // A remake keeps what was said; the default puts it back.
    Ok(session, "soft_remake", R"({"blend":0.25})");
    REQUIRE(tip().kind == wem::SoftLumpKind::Bone);
    CHECK(!tip().swings);
    UndoesWhole(session, "soft_swings", R"({"reset":true})");
    CHECK(tip().swings);
}

TEST_CASE("soft commands: Blobify, Melt and Ripple are added with their settings", "[soft][commands]") {
    edit::EditSession session{soft_fixture::Figure(), wem::ProfileId::Wc3Reforged};
    Ok(session, "soft_make", Naming(session, "meshes", edit::HandleKind::Mesh, 0, R"(,"name":"Jelly","detail":8)"));
    const u32 id = Physics(session).soft[0].id;
    const auto effects = [&]() -> const std::vector<wem::SoftEffect>& { return Physics(session).soft[0].effects; };

    UndoesWhole(session, "soft_effect_add",
                R"({"kind":"blobify","fields":{"amount":0.6,"everywhere":true,"blobify":{"roundness":0.8,"swell":0.1}}})");
    REQUIRE(effects().size() == 1u);
    CHECK(effects()[0].kind == wem::SoftEffectKind::Blobify);
    REQUIRE(effects()[0].blobify.has_value());
    CHECK(effects()[0].blobify->roundness == Catch::Approx(0.8f));
    CHECK(effects()[0].blobify->swell == Catch::Approx(0.1f));

    // A Melt reads its span as a progress: it is placed, and has no everywhere.
    UndoesWhole(session, "soft_effect_add", R"({"kind":"melt","fields":{"melt":{"puddle":3,"order":1,"backward":true}}})");
    REQUIRE(effects().size() == 2u);
    const wem::SoftEffect& melt = effects()[1];
    CHECK(melt.kind == wem::SoftEffectKind::Melt);
    REQUIRE(melt.melt.has_value());
    CHECK(melt.melt->puddle == Catch::Approx(3.0f));
    CHECK(melt.melt->order == wem::SoftMeltOrder::Bottom);
    CHECK(melt.melt->backward);
    CHECK(edit::SoftReadsProgress(melt));
    const std::string stand = session.Handles().HandleOf(edit::HandleKind::Clip, 0);
    UndoesWhole(session, "soft_span", R"({"effect":"Melt","clip":")" + stand + R"(","from":0.1,"to":0.9})");
    CHECK(wem::SoftSpansOf(session.Document(), 0, 0, id, melt.id).size() == 1u);

    // A Ripple runs along the surface on a body with lumps spread over it.
    UndoesWhole(session, "soft_effect_add",
                R"({"kind":"ripple","fields":{"amount":0.05,"ripple":{"plays":1,"wavelength":1.5,"speed":2,"through":1}}})");
    REQUIRE(effects().size() == 3u);
    const wem::SoftEffect& ripple = effects()[2];
    CHECK(ripple.kind == wem::SoftEffectKind::Ripple);
    REQUIRE(ripple.ripple.has_value());
    CHECK(ripple.ripple->along == wem::SoftAlong::Surface);
    CHECK(ripple.ripple->plays == wem::SoftRipplePlays::Loops);
    CHECK(ripple.ripple->wavelength == Catch::Approx(1.5f));
    CHECK(ripple.ripple->through == wem::SoftThrough::Body);
    // Another kind's settings are refused, and nothing is left behind.
    CHECK(!Call(session, "soft_effect_add", R"({"kind":"melt","fields":{"ripple":{"speed":2}}})").ok);
    CHECK(effects().size() == 3u);
    CHECK(Ok(session, "soft_query", "{}").data.find("bodies")->at(0).find("effects")->size() == 3u);
    CHECK_FALSE(wem::Validate(session.Document(), wem::ValidateLevel::Structural).hasErrors());
}

TEST_CASE("soft commands: a bake runs only from its tool, a dry run writes nothing, and each is one step",
          "[soft][commands]") {
    edit::EditSession session{soft_fixture::Figure(), wem::ProfileId::Wc3Reforged};
    const std::string tube = Naming(session, "meshes", edit::HandleKind::Mesh, 0);
    Ok(session, "soft_make", tube);
    Ok(session, "soft_effect_add", R"({"kind":"inflate","fields":{"amount":0.25}})");
    // Nothing placed: nothing needs the bake.
    const commands::CommandSpec* bake = commands::Registry().Get("soft_bake");
    REQUIRE(bake != nullptr);
    const auto curated = [&](const std::string& args) {
        json::ParseResult parsed = json::Parse(args);
        REQUIRE(parsed.ok());
        return mcp::RunGrouped(session, *bake, *parsed.value, "MCP: soft_body bake", nullptr, /*curated=*/true);
    };
    CHECK_FALSE(curated("{}").ok);
    const std::string walk(session.Handles().HandleOf(edit::HandleKind::Clip, 1));
    Ok(session, "soft_span", R"({"clip":")" + walk + R"(","from":0.2,"to":0.8,"ease_in":0.1,"ease_out":0.1})");

    // A job: the plain command refuses, its tool's op runs it.
    const commands::CommandResult refused = Call(session, "soft_bake", "{}");
    CHECK_FALSE(refused.ok);
    CHECK(refused.error.find("runs as a job") != std::string::npos);

    // A dry run answers with what a bake would write, and writes nothing.
    const std::vector<u8> before = wem::ReflectBytes(session.Document());
    const std::vector<u8> clipBefore = wem::ReflectBytes(session.Document().clips[1]);
    const commands::CommandResult dry = curated(R"({"dry_run":true})");
    INFO(dry.error << dry.text);
    REQUIRE(dry.ok);
    CHECK(wem::ReflectBytes(session.Document()) == before);
    CHECK(dry.data.find("dry_run")->asBool());
    REQUIRE(dry.data.find("clips")->size() == 1u);
    REQUIRE(dry.data.find("bodies")->size() == 1u);
    const json::Value& body = dry.data.find("bodies")->at(0);
    CHECK(body.numberOf("keys") > 0.0);
    CHECK(body.numberOf("lumps_keyed") > 0.0);
    CHECK(body.numberOf("bones_as_they_are") + body.numberOf("copies") + body.numberOf("surface") ==
          static_cast<double>(Physics(session).soft[0].lumps.size()));
    CHECK(body.find("keyed_in_place")->size() == static_cast<usize>(body.numberOf("bones_as_they_are")));
    CHECK(body.find("area_by_bones")->size() == 4u);
    // No Jiggle: no swing to say anything of.
    CHECK(dry.data.find("jiggle")->size() == 0u);

    // The bake: one undo step; then nothing needs it.
    const commands::CommandResult baked = curated("{}");
    INFO(baked.error << baked.text);
    REQUIRE(baked.ok);
    CHECK(baked.data.find("bodies")->at(0).numberOf("keys") == body.numberOf("keys"));
    const std::vector<u8> after = wem::ReflectBytes(session.Document());
    CHECK(after != before);
    REQUIRE(session.Undo());
    CHECK(wem::ReflectBytes(session.Document()) == before);
    REQUIRE(session.Redo());
    CHECK(wem::ReflectBytes(session.Document()) == after);
    CHECK_FALSE(curated("{}").ok);
    // Named, or all, it bakes again; the same keys.
    REQUIRE(curated(R"({"all":true})").ok);

    // Unbake: its own step, and a dry run of it.
    const commands::CommandResult would = Ok(session, "soft_unbake", R"({"dry_run":true})");
    CHECK(would.data.find("clips")->size() == 1u);
    UndoesWhole(session, "soft_unbake", "{}");
    // The clip's keys are as they were; the channels the bake declared stay
    // declared, keyed by nothing, until the bake itself is undone.
    CHECK((wem::ReflectBytes(session.Document().clips[1]) == clipBefore));
    CHECK(!wem::ClipKeysSoftLumps(session.Document(), 1));
    CHECK_FALSE(Call(session, "soft_unbake", "{}").ok);
}

TEST_CASE("soft commands: the lumps are made real bones, one way and one step", "[soft][commands]") {
    edit::EditSession session{soft_fixture::Figure(), wem::ProfileId::Wc3Reforged};
    CHECK(!Call(session, "soft_to_bones", "{}").ok);
    Ok(session, "soft_make", Naming(session, "meshes", edit::HandleKind::Mesh, 0, R"(,"name":"Jelly","detail":6)"));
    const u32 nodes = session.Document().models[0].nodes.size();
    const commands::CommandResult made = UndoesWhole(session, "soft_to_bones", "{}");
    CHECK(made.data.find("bodies")->asU32() == 1u);
    // Three bones copied, the tip among them for the lumps it carries, and six
    // lumps on the surface.
    CHECK(made.data.find("bones")->asU32() == 9u);
    CHECK(made.data.find("clips_not_baked")->asU32() == 0u);
    CHECK(Physics(session).soft.empty());
    CHECK(session.Document().models[0].nodes.size() == nodes + 9u);
    CHECK(!Call(session, "soft_to_bones", "{}").ok);
    CHECK_FALSE(wem::Validate(session.Document(), wem::ValidateLevel::Structural).hasErrors());
}

TEST_CASE("soft commands: made bones, a clip that needs the bake is baked first and keeps its effect",
          "[soft][commands][bake]") {
    edit::EditSession session{soft_fixture::Figure(), wem::ProfileId::Wc3Reforged};
    Ok(session, "soft_make", Naming(session, "meshes", edit::HandleKind::Mesh, 0, R"(,"name":"Jelly","detail":6)"));
    Ok(session, "soft_effect_add", R"({"kind":"inflate"})");
    Ok(session, "soft_span", R"({"every":true})");
    const u32 needed = static_cast<u32>(edit::SoftClipsToBake(session.Document(), 0).size());
    REQUIRE(needed > 0u);
    // The bake and the bones, one step.
    const commands::CommandResult made = UndoesWhole(session, "soft_to_bones", "{}");
    CHECK(made.data.find("clips_baked_first")->asU32() == needed);
    CHECK(made.data.find("clips_not_baked")->asU32() == 0u);
    CHECK(made.data.find("keys")->asU32() > 0u);
    CHECK(Physics(session).soft.empty());
    CHECK_FALSE(wem::Validate(session.Document(), wem::ValidateLevel::Structural).hasErrors());
}

TEST_CASE("soft commands: a quick start sets a body's effects and places them by the clips' names",
          "[soft][commands]") {
    edit::EditSession session{soft_fixture::Figure(), wem::ProfileId::Wc3Reforged};
    Ok(session, "soft_make", Naming(session, "meshes", edit::HandleKind::Mesh, 0, R"(,"name":"Jelly","detail":6)"));
    const u32 id = Physics(session).soft[0].id;
    const auto effects = [&]() -> const std::vector<wem::SoftEffect>& { return Physics(session).soft[0].effects; };
    CHECK(!Call(session, "soft_quick_start", R"({"start":"nothing"})").ok);

    // The figure has a Stand and a Walk: a heartbeat goes in the Stand.
    const commands::CommandResult beat = UndoesWhole(session, "soft_quick_start", R"({"start":"heartbeat"})");
    REQUIRE(effects().size() == 1u);
    CHECK(effects()[0].kind == wem::SoftEffectKind::Inflate);
    CHECK(effects()[0].inflate->pulse == wem::SoftPulse::Heartbeat);
    CHECK(!effects()[0].everywhere);
    CHECK(beat.data.find("clips_placed")->asU32() == 1u);
    CHECK(wem::SoftSpansOf(session.Document(), 0, 0, id, effects()[0].id).size() == 1u);
    CHECK(wem::SoftSpansOf(session.Document(), 0, 1, id, effects()[0].id).empty());
    CHECK(session.Document().clips[0].physics.has_value());

    // A bounce in the Walk; and a second start sets the Jiggle the body has.
    UndoesWhole(session, "soft_quick_start", R"({"start":"cartoon_bounce"})");
    REQUIRE(effects().size() == 3u);
    const wem::SoftEffect* jiggle = edit::SoftJiggleOf(Physics(session).soft[0]);
    REQUIRE(jiggle != nullptr);
    CHECK(jiggle->jiggle->preset == wem::SoftJigglePreset::Jelly);
    CHECK(wem::SoftSpansOf(session.Document(), 0, 1, id, jiggle->id).size() == 1u);
    UndoesWhole(session, "soft_quick_start", R"({"start":"jelly_belly"})");
    CHECK(effects().size() == 3u);
    CHECK(edit::SoftJiggleOf(Physics(session).soft[0])->jiggle->preset == wem::SoftJigglePreset::Fat);
    // A belly swings half as far again as the preset alone, so it is seen to.
    CHECK(edit::SoftJiggleOf(Physics(session).soft[0])->amount == Catch::Approx(1.5f));

    // With no Death to melt over, a Melt is added and placed nowhere.
    const commands::CommandResult melt = UndoesWhole(session, "soft_quick_start", R"({"start":"melt_away"})");
    CHECK(effects().back().kind == wem::SoftEffectKind::Melt);
    CHECK(melt.data.find("clips_placed")->asU32() == 0u);

    CHECK(edit::SoftDripOf(Physics(session).soft[0]) == nullptr);

    // A slime on a skeleton remakes the body first, and its Drip hangs in the Stand.
    const u32 nodes = session.Document().models[0].nodes.size();
    UndoesWhole(session, "soft_quick_start", R"({"start":"slime_on_skeleton"})");
    CHECK(Physics(session).soft[0].copyAll);
    CHECK(Physics(session).soft[0].detail == 16u);
    CHECK(edit::SoftJiggleOf(Physics(session).soft[0])->jiggle->preset == wem::SoftJigglePreset::Slime);
    REQUIRE(effects().size() >= 2u);
    CHECK(effects()[effects().size() - 2].kind == wem::SoftEffectKind::Wobble);
    const wem::SoftEffect* strands = edit::SoftDripOf(Physics(session).soft[0]);
    REQUIRE(strands != nullptr);
    CHECK(strands->drip->preset == wem::SoftDripPreset::Slime);
    CHECK(!strands->drip->strandAt.empty());
    CHECK(session.Document().models[0].nodes.size() == nodes + 3u * strands->drip->strandAt.size());
    CHECK(wem::SoftSpansOf(session.Document(), 0, 0, id, strands->id).size() == 1u);
    CHECK(wem::SoftSpansOf(session.Document(), 0, 1, id, strands->id).empty());

    // The water elemental's Ripple runs from the body's base.
    UndoesWhole(session, "soft_quick_start", R"({"start":"water_elemental"})");
    const wem::SoftEffect* ripple = nullptr;
    for (const wem::SoftEffect& effect : effects())
        ripple = effect.kind == wem::SoftEffectKind::Ripple ? &effect : ripple;
    REQUIRE(ripple != nullptr);
    CHECK(ripple->place.mesh == 0u);
    CHECK(ripple->ripple->plays == wem::SoftRipplePlays::Loops);
    // Rings, not the whole body swelling, and low enough that a waist keeps its width.
    CHECK(ripple->amount < 0.01f);
    CHECK(ripple->ripple->wavelength < 0.5f);
    // And it is never still: a slow roll through its column, in the Stand.
    const wem::SoftEffect* restless = nullptr;
    for (const wem::SoftEffect& effect : effects())
        if (effect.kind == wem::SoftEffectKind::Wobble && effect.wobble->pattern == wem::SoftWobblePattern::Roll)
            restless = &effect;
    REQUIRE(restless != nullptr);
    CHECK(restless->amount == Catch::Approx(0.012f));
    CHECK(restless->wobble->speed == Catch::Approx(0.5f));
    // Its swing is held to a creature's shape: quick, light, and a fraction of a pool's reach.
    const wem::SoftEffect* slosh = nullptr;
    for (const wem::SoftEffect& effect : effects())
        slosh = effect.kind == wem::SoftEffectKind::Jiggle ? &effect : slosh;
    REQUIRE(slosh != nullptr);
    CHECK(slosh->jiggle->looseness > 2.0f);
    CHECK(slosh->jiggle->weight < 0.2f);
    CHECK(slosh->jiggle->limit < 0.1f);
    CHECK(wem::SoftSpansOf(session.Document(), 0, 0, id, restless->id).size() == 1u);
    CHECK(wem::SoftSpansOf(session.Document(), 0, 1, id, restless->id).empty());
    CHECK_FALSE(wem::Validate(session.Document(), wem::ValidateLevel::Structural).hasErrors());
}

TEST_CASE("soft commands: a Drip comes with its strands, builds them again and takes them when it goes",
          "[soft][commands][drip]") {
    edit::EditSession session{soft_fixture::Figure(), wem::ProfileId::Wc3Reforged};
    Ok(session, "soft_make", Naming(session, "meshes", edit::HandleKind::Mesh, 0, R"(,"name":"Jelly","detail":6)"));
    const auto body = [&]() -> const wem::SoftBody& { return Physics(session).soft[0]; };
    const auto model = [&]() -> const wem::Model& { return session.Document().models[0]; };
    const u32 nodes = model().nodes.size();
    const usize meshes = model().meshes.size();
    CHECK(!Call(session, "soft_drip_remake", "{}").ok);

    // Three bones a strand and one mesh, the body's own, in the call's one step.
    const commands::CommandResult added = UndoesWhole(
        session, "soft_effect_add",
        R"({"kind":"drip","fields":{"name":"Ooze","drip":{"sites":3,"toGround":false,"length":0.3}}})");
    REQUIRE(body().effects.size() == 1u);
    CHECK(body().effects[0].name == "Ooze");
    CHECK(added.data.find("strands")->asU32() == 3u);
    CHECK(added.data.find("bones_added")->asU32() == 9u);
    CHECK(body().effects[0].drip->strandAt.size() == 3u);
    CHECK(!body().effects[0].drip->toGround);
    CHECK(model().nodes.size() == nodes + 9u);
    REQUIRE(model().meshes.size() == meshes + 1u);
    CHECK(body().drips == meshes);
    CHECK(model().meshes[meshes].name == "Jelly Drips");
    CHECK(model().nodes.nodes[body().effects[0].drip->strandNodes[0]].name == "Ooze 01 base");
    const commands::CommandResult read = Ok(session, "soft_query", "{}");
    CHECK(read.data.find("bodies")->at(0).find("strands")->asU32() == 3u);
    // The tube's tip swings and the strands' tips do not: they are not Swings' to list.
    CHECK(read.data.find("bodies")->at(0).find("bones_that_do_not_swing")->size() == 0u);
    CHECK(read.data.find("bodies")->at(0).find("lumps")->find("surface")->asU32() == 6u);
    // One a body.
    const commands::CommandResult second = Call(session, "soft_effect_add", R"({"kind":"drip"})");
    CHECK(!second.ok);
    CHECK(!second.error.empty());

    // A field that does not shape the strands leaves them; one that does builds them again in the step.
    const std::vector<u32> built = body().effects[0].drip->strandNodes;
    UndoesWhole(session, "soft_effect_set", R"({"fields":{"drip":{"speed":0.8}}})");
    CHECK(body().effects[0].drip->strandNodes == built);
    UndoesWhole(session, "soft_effect_set", R"({"fields":{"drip":{"sites":2}}})");
    CHECK(body().effects[0].drip->strandAt.size() == 2u);
    CHECK(body().effects[0].drip->strandNodes.size() == 6u);
    // Pinch off set, each strand has a droplet's bone as well, built in the step; set to 0, they go.
    {
        const u32 before = model().nodes.size();
        UndoesWhole(session, "soft_effect_set", R"({"fields":{"drip":{"pinchEvery":2.5,"pull":0.5}}})");
        CHECK(body().effects[0].drip->dropNodes.size() == 2u);
        CHECK(body().effects[0].drip->pull == 0.5f);
        CHECK(model().nodes.size() == before + 2u);
        UndoesWhole(session, "soft_effect_set", R"({"fields":{"drip":{"pinchEvery":0}}})");
        CHECK(body().effects[0].drip->dropNodes.empty());
        CHECK(model().nodes.size() == before);
    }
    CHECK(model().nodes.size() == nodes + 6u);
    CHECK(model().meshes.size() == meshes + 1u);
    // What is built is not a field to set.
    Ok(session, "soft_effect_set", R"({"fields":{"amount":0.5,"drip":{"strandNodes":[0,1,2]}}})");
    CHECK(body().effects[0].drip->strandNodes.size() == 6u);
    CHECK(body().effects[0].amount == Catch::Approx(0.5f));

    // Built again as they stand they are the same strands: nothing to do, and no step.
    {
        const std::vector<u8> standing = wem::ReflectBytes(session.Document());
        CHECK(!Call(session, "soft_drip_remake", "{}").ok);
        CHECK(wem::ReflectBytes(session.Document()) == standing);
    }
    CHECK(model().nodes.size() == nodes + 6u);
    CHECK_FALSE(wem::Validate(session.Document(), wem::ValidateLevel::Structural).hasErrors());

    // Removed, its bones and its mesh go with it.
    UndoesWhole(session, "soft_effect_remove", "{}");
    CHECK(body().effects.empty());
    CHECK(model().nodes.size() == nodes);
    CHECK(model().meshes.size() == meshes);
    CHECK(body().drips == wem::kInvalidIndex);

    // And a body removed takes its Drip's with it, in the one step.
    Ok(session, "soft_effect_add", R"({"kind":"drip"})");
    CHECK(model().nodes.size() > nodes);
    UndoesWhole(session, "soft_remove", "{}");
    CHECK(Physics(session).soft.empty());
    CHECK(model().nodes.size() == nodes);
    CHECK(model().meshes.size() == meshes);
    CHECK_FALSE(wem::Validate(session.Document(), wem::ValidateLevel::Structural).hasErrors());
}

TEST_CASE("soft commands: a Drip's sites are listed, placed by hand and let go", "[soft][commands][drip]") {
    edit::EditSession session{soft_fixture::Figure(), wem::ProfileId::Wc3Reforged};
    Ok(session, "soft_make", Naming(session, "meshes", edit::HandleKind::Mesh, 0, R"(,"name":"Jelly","detail":6)"));
    const auto drip = [&]() -> const wem::SoftDrip& { return *Physics(session).soft[0].effects[0].drip; };
    const auto model = [&]() -> const wem::Model& { return session.Document().models[0]; };
    // With no Drip there is nothing to place.
    CHECK(!Call(session, "soft_sites", "{}").ok);
    Ok(session, "soft_effect_add", R"({"kind":"drip","fields":{"drip":{"sites":3}}})");
    const u32 nodes = model().nodes.size();

    // Listed: where its strands were built, and nothing written.
    const std::vector<u8> before = wem::ReflectBytes(session.Document());
    const commands::CommandResult listed = Ok(session, "soft_sites", "{}");
    CHECK(wem::ReflectBytes(session.Document()) == before);
    CHECK(!listed.data.find("by_hand")->asBool());
    REQUIRE(listed.data.find("sites")->size() == 3u);
    CHECK(listed.data.find("strands")->asU32() == 3u);
    const json::Value& first = listed.data.find("sites")->at(0);
    REQUIRE(first.find("place") != nullptr);
    const u32 mesh = first.find("place")->find("mesh")->asU32();
    const u32 face = first.find("place")->find("face")->asU32();
    CHECK(first.find("thickness")->asF32() > 0.0f);
    // It finds its own already.
    CHECK(!Call(session, "soft_sites", R"({"auto":true})").ok);

    // Two placed by hand: two strands, in the call's one step.
    const std::string place = R"({"mesh":)" + std::to_string(mesh) + R"(,"face":)" + std::to_string(face) + ",";
    const commands::CommandResult placed = UndoesWhole(
        session, "soft_sites",
        R"({"sites":[{"place":)" + place + R"("weights":[1,0,0]}},{"place":)" + place +
            R"("weights":[0.2,0.3,0.5]},"thickness":0.02}]})");
    CHECK(placed.data.find("by_hand")->asBool());
    CHECK(placed.data.find("sites")->size() == 2u);
    CHECK(placed.data.find("strands")->asU32() == 2u);
    CHECK(placed.data.find("bones")->asU32() == 6u);
    CHECK(drip().sitesByHand);
    REQUIRE(drip().strandAt.size() == 2u);
    CHECK(drip().siteThickness[1] == Catch::Approx(0.02f));
    CHECK(model().nodes.size() == nodes - 3u);
    CHECK(Ok(session, "soft_sites", "{}").data.find("by_hand")->asBool());

    // What it refuses: both ways at once, a list that is no list of places.
    CHECK(!Call(session, "soft_sites", R"({"auto":true,"sites":[]})").ok);
    CHECK(!Call(session, "soft_sites", R"({"sites":[]})").ok);
    CHECK(!Call(session, "soft_sites", R"({"sites":[{"thickness":0.1}]})").ok);
    CHECK(!Call(session, "soft_sites", R"({"sites":7})").ok);

    // Let go: it finds its own three again.
    const commands::CommandResult found = UndoesWhole(session, "soft_sites", R"({"auto":true})");
    CHECK(!found.data.find("by_hand")->asBool());
    CHECK(found.data.find("strands")->asU32() == 3u);
    CHECK(!drip().sitesByHand);
    CHECK(model().nodes.size() == nodes);
    CHECK_FALSE(wem::Validate(session.Document(), wem::ValidateLevel::Structural).hasErrors());
}

TEST_CASE("soft commands: a part rides rigidly by soft_make and is let go by soft_remake", "[soft][commands][riders]") {
    edit::EditSession session{soft_fixture::Figure(), wem::ProfileId::Wc3Reforged};
    const std::string box = std::string(session.Handles().HandleOf(edit::HandleKind::Mesh, 1));
    const commands::CommandResult made =
        UndoesWhole(session, "soft_make",
                    Naming(session, "materials", edit::HandleKind::Material, 0,
                           R"(,"name":"Jelly","detail":6,"riders_meshes":[")" + box + R"("])"));
    REQUIRE(Physics(session).soft.size() == 1u);
    const auto body = [&]() -> const wem::SoftBody& { return Physics(session).soft[0]; };
    CHECK(body().riders.size() == 1u);
    CHECK(body().meshes == std::vector<u32>{0, 1});
    CHECK(made.text.find("rides it rigidly") != std::string::npos);
    CHECK(made.data.find("lumps")->find("rigid")->asU32() == 1u);
    CHECK(made.data.find("lumps")->find("surface")->asU32() == 6u);
    CHECK(made.data.find("bones_added_in_a_file")->asU32() == 10u);
    REQUIRE(made.data.find("rides_rigidly")->size() == 1u);
    CHECK(made.data.find("rides_rigidly")->at(0).find("mesh")->asString() == "box");
    CHECK(made.data.find("rides_rigidly")->at(0).find("points")->asU32() == 8u);

    // A remake that does not name the riders keeps them.
    UndoesWhole(session, "soft_remake", R"({"detail":9})");
    CHECK(body().riders.size() == 1u);
    // Named as none, they are let go: the box is no part of the body.
    const commands::CommandResult off = UndoesWhole(session, "soft_remake", R"({"riders_meshes":[]})");
    CHECK(body().riders.empty());
    CHECK(body().meshes == std::vector<u32>{0});
    CHECK(off.data.find("lumps")->find("rigid")->asU32() == 0u);
    CHECK(off.data.find("rides_rigidly")->size() == 0u);
    // And taken on again by material.
    const commands::CommandResult on =
        UndoesWhole(session, "soft_remake", Naming(session, "riders_materials", edit::HandleKind::Material, 1));
    CHECK(body().riders.size() == 1u);
    CHECK(on.data.find("lumps")->find("rigid")->asU32() == 1u);
}

TEST_CASE("soft commands: soft_link lists the loose bones' pairs, and links them as one step", "[soft][commands][link]") {
    wem::Document flat = soft_fixture::Figure();
    flat.models[0].nodes.nodes[2].parent = wem::kInvalidNode;
    flat.models[0].nodes.nodes[2].local.translation = flat.models[0].nodes.nodes[2].pivot;
    edit::EditSession session{std::move(flat), wem::ProfileId::Wc3Reforged};
    Ok(session, "soft_make", Naming(session, "meshes", edit::HandleKind::Mesh, 0));
    const auto stages = [&] { return session.Document().models[0].poseStages.size(); };

    // Said without writing.
    const std::vector<u8> before = wem::ReflectBytes(session.Document());
    const commands::CommandResult dry = Ok(session, "soft_link", R"({"dry_run":true})");
    CHECK(wem::ReflectBytes(session.Document()) == before);
    REQUIRE(dry.data.find("links")->size() == 1u);
    CHECK(dry.data.find("links")->at(0).find("bone")->asString() == "b2");
    CHECK(dry.data.find("links")->at(0).find("to")->asString() == "b1");
    CHECK(dry.data.find("shares_no_skin")->size() == 0u);
    CHECK(stages() == 0u);

    const commands::CommandResult linked = UndoesWhole(session, "soft_link", "{}");
    CHECK(linked.data.find("stages_added")->asU32() == 1u);
    REQUIRE(stages() == 1u);
    CHECK(session.Document().models[0].poseStages[0].kind == wem::StageKind::Link);
    CHECK(session.Document().models[0].poseStages[0].sources[0].weight == 0.0f);
    // Nothing is left to link: said, and nothing written.
    const commands::CommandResult again = Ok(session, "soft_link", "{}");
    CHECK(again.data.find("links")->size() == 0u);
    CHECK(stages() == 1u);

    // The box rides b1 from outside the body, so b1 was a copy all along.
    CHECK(linked.data.find("ridden_and_used_as_they_are")->asU32() == 0u);
    CHECK(linked.text.find("soft_remake") == std::string::npos);
}

TEST_CASE("soft commands: soft_link says when a bone used as it is comes to be ridden, and a remake copies it",
          "[soft][commands][link]") {
    wem::Document flat = soft_fixture::Figure();
    flat.models[0].nodes.nodes[2].parent = wem::kInvalidNode;
    flat.models[0].nodes.nodes[2].local.translation = flat.models[0].nodes.nodes[2].pivot;
    edit::EditSession session{std::move(flat), wem::ProfileId::Wc3Reforged};
    // The whole model with no lump on its surface: nothing outside the body
    // rides b1 and nothing skinned hangs below it, so it is used as it is.
    Ok(session, "soft_make", R"({"model":true,"detail":0})");
    const auto kindOf = [&](const char* bone) {
        const wem::Model& model = session.Document().models[0];
        for (const wem::SoftLump& lump : model.physics.soft[0].lumps)
            if (lump.kind != wem::SoftLumpKind::Surface && model.nodes.nodes[lump.node].name == bone)
                return lump.kind;
        return wem::SoftLumpKind::Surface;
    };
    REQUIRE(kindOf("b1") == wem::SoftLumpKind::Bone);
    REQUIRE(kindOf("b2") == wem::SoftLumpKind::Bone);
    const commands::CommandResult linked = UndoesWhole(session, "soft_link", "{}");
    REQUIRE(linked.data.find("links")->size() == 1u);
    CHECK(linked.data.find("links")->at(0).find("to")->asString() == "b1");
    // A bake keys b1 in place, and b2 would be carried by that on top of its own.
    CHECK(linked.data.find("ridden_and_used_as_they_are")->asU32() == 1u);
    CHECK(linked.text.find("soft_remake") != std::string::npos);
    UndoesWhole(session, "soft_remake", "{}");
    CHECK(kindOf("b1") == wem::SoftLumpKind::Copy);
    // The link's own bone is carried with its keys: it stays as it is.
    CHECK(kindOf("b2") == wem::SoftLumpKind::Bone);
}

TEST_CASE("soft commands: a bake says how far a Jiggle swings in a clip, and a kick given no place lands at once",
          "[soft][commands][kicks]") {
    edit::EditSession session{soft_fixture::Figure(), wem::ProfileId::Wc3Reforged};
    const auto model = [&]() -> const wem::Model& { return session.Document().models[0]; };
    Ok(session, "soft_make", Naming(session, "meshes", edit::HandleKind::Mesh, 0, R"(,"name":"Jelly","detail":8)"));
    const auto body = [&]() -> const wem::SoftBody& { return model().physics.soft[0]; };
    Ok(session, "soft_effect_add", R"({"kind":"jiggle"})");
    const commands::CommandSpec* bake = commands::Registry().Get("soft_bake");
    REQUIRE(bake != nullptr);
    const std::string clip(session.Handles().HandleOf(edit::HandleKind::Clip, 0));
    // A dry run of that clip's bake: the Jiggle's row there.
    const auto swing = [&] {
        json::ParseResult parsed = json::Parse(R"({"dry_run":true,"clips":[")" + clip + R"("]})");
        REQUIRE(parsed.ok());
        const commands::CommandResult dry =
            mcp::RunGrouped(session, *bake, *parsed.value, "MCP: soft_body bake", nullptr, /*curated=*/true);
        INFO(dry.error << dry.text);
        REQUIRE(dry.ok);
        REQUIRE(dry.data.find("jiggle")->size() == 1u);
        const json::Value& row = dry.data.find("jiggle")->at(0);
        CHECK(row.find("clip")->asString() == clip);
        CHECK(row.find("body")->asU32() == body().id);
        // What is not seen is said in words too.
        CHECK((dry.text.find("little there throws it") != std::string::npos) ==
              (row.numberOf("reach") < static_cast<double>(edit::kSoftSwingSeen)));
        return row.numberOf("reach");
    };
    const double quiet = swing();
    // No place and no strength said: on the body's front, at the strength that shows.
    const commands::CommandResult added =
        UndoesWhole(session, "soft_kick", R"({"add":true,"clip":")" + clip + R"(","at":0.1})");
    REQUIRE(edit::SoftKicksOf(body()).size() == 1u);
    CHECK(edit::SoftKicksOf(body())[0].place.mesh != wem::kInvalidIndex);
    CHECK(edit::SoftKicksOf(body())[0].strength == edit::SoftKick{}.strength);
    CHECK(added.text.find("not placed") == std::string::npos);
    REQUIRE(added.data.find("lands")->size() == 1u);
    const double kicked = swing();
    CHECK(kicked > quiet);
    CHECK(kicked >= static_cast<double>(edit::kSoftSwingSeen));
    // One added with no mark says that it lands nowhere yet.
    const commands::CommandResult bare = Ok(session, "soft_kick", R"({"add":true})");
    CHECK(bare.text.find("lands in no animation yet") != std::string::npos);
}

TEST_CASE("soft commands: a Jiggle's kick is added, placed, marked and removed; a body's colliders are listed and set",
          "[soft][commands][kicks]") {
    edit::EditSession session{soft_fixture::Figure(), wem::ProfileId::Wc3Reforged};
    const auto model = [&]() -> const wem::Model& { return session.Document().models[0]; };
    Ok(session, "soft_make", Naming(session, "meshes", edit::HandleKind::Mesh, 0, R"(,"name":"Jelly","detail":8)"));
    const auto body = [&]() -> const wem::SoftBody& { return model().physics.soft[0]; };
    // A kick is a Jiggle's.
    CHECK(!Call(session, "soft_kick", R"({"add":true})").ok);
    Ok(session, "soft_effect_add", R"({"kind":"jiggle"})");
    // Neither add nor a kick named, or both: which is not said.
    CHECK(!Call(session, "soft_kick", R"({"strength":3})").ok);
    const commands::CommandResult added = UndoesWhole(
        session, "soft_kick", R"({"add":true,"place":{"mesh":0,"face":18,"weights":[1,0,0]},"strength":3})");
    REQUIRE(edit::SoftKicksOf(body()).size() == 1u);
    const u32 kick = edit::SoftKicksOf(body())[0].id;
    CHECK(added.data.find("kick")->asU32() == kick);
    CHECK(added.data.find("into_the_body")->asBool());
    CHECK(edit::SoftKicksOf(body())[0].place.face == 18u);
    CHECK(edit::SoftKicksOf(body())[0].strength == 3.0f);
    const std::string named = R"("kick":)" + std::to_string(kick);
    // Changed, and marked in an animation, in the one step.
    const std::string clip = std::string(session.Handles().HandleOf(edit::HandleKind::Clip, 0));
    const commands::CommandResult set = UndoesWhole(
        session, "soft_kick", "{" + named + R"(,"direction":[0,1,0],"strength":6,"clip":")" + clip + R"(","at":[0.5,0.2]})");
    CHECK(edit::SoftKicksOf(body())[0].strength == 6.0f);
    CHECK(edit::SoftKicksOf(body())[0].direction.y == 1.0f);
    CHECK(!set.data.find("into_the_body")->asBool());
    REQUIRE(set.data.find("lands")->size() == 1u);
    CHECK(set.data.find("lands")->at(0).find("at")->size() == 2u);
    CHECK(edit::SoftKickMarks(session.Document(), 0, 0, body().id, kick).size() == 2u);
    // As it is, nothing changes; marks need their clip; a kick that is not there is not one.
    CHECK(!Call(session, "soft_kick", "{" + named + R"(,"strength":6})").ok);
    CHECK(!Call(session, "soft_kick", "{" + named + R"(,"at":[0.1]})").ok);
    CHECK(!Call(session, "soft_kick", R"({"kick":9999,"strength":1})").ok);
    // An empty list clears its marks in that clip.
    UndoesWhole(session, "soft_kick", "{" + named + R"(,"clip":")" + clip + R"(","at":[]})");
    CHECK(edit::SoftKickMarks(session.Document(), 0, 0, body().id, kick).empty());
    // Removed.
    CHECK(!Call(session, "soft_kick", R"({"remove":true})").ok);
    UndoesWhole(session, "soft_kick", "{" + named + R"(,"remove":true})");
    CHECK(edit::SoftKicksOf(body()).empty());

    // Colliders: the model has none, so the body meets none, and one it lacks is refused.
    const commands::CommandResult none = Ok(session, "soft_colliders", "{}");
    CHECK(none.data.find("colliders")->size() == 0u);
    CHECK(!Call(session, "soft_colliders", R"({"colliders":[77]})").ok);
    std::vector<u32> made;
    const u32 bone = 2;
    REQUIRE(session.Commit(edit::AddColliders(session.Document(), 0, {&bone, 1}, &made)));
    REQUIRE(made.size() == 1u);
    // Made with the body there, it is met already.
    const commands::CommandResult listed = Ok(session, "soft_colliders", "{}");
    REQUIRE(listed.data.find("colliders")->size() == 1u);
    CHECK(listed.data.find("colliders")->at(0).find("id")->asU32() == made[0]);
    CHECK(listed.data.find("colliders")->at(0).find("met")->asBool());
    CHECK(listed.data.find("colliders")->at(0).find("bone")->asString() == "b2");
    UndoesWhole(session, "soft_colliders", R"({"colliders":[]})");
    CHECK(body().colliders.empty());
    CHECK(!Call(session, "soft_colliders", R"({"colliders":[]})").ok);
    UndoesWhole(session, "soft_colliders", R"({"all":true})");
    CHECK(body().colliders == made);
}

// ---- What the second read of the whole found ------------------------------------

TEST_CASE("soft commands: a name gone wrong is no name, and fields the model would refuse are refused",
          "[soft][commands]") {
    edit::EditSession session{soft_fixture::Figure(), wem::ProfileId::Wc3Reforged};
    Ok(session, "soft_make", Naming(session, "meshes", edit::HandleKind::Mesh, 0));
    // The only body needs no naming. What is given and is no id or name does
    // not name it by default: a remove would take the wrong one.
    for (const char* wrong : {R"({"body":{"id":5}})", R"({"body":[1]})", R"({"body":true})"}) {
        const commands::CommandResult refused = Call(session, "soft_remove", wrong);
        INFO(wrong);
        CHECK(!refused.ok);
        CHECK(Physics(session).soft.size() == 1u);
    }
    Ok(session, "soft_effect_add", R"({"kind":"jiggle"})");
    CHECK(!Call(session, "soft_effect_set", R"({"effect":{"id":1},"fields":{"amount":0.5}})").ok);
    Ok(session, "soft_effect_add", R"({"kind":"bulge"})");

    // Lists that run side by side keep one length, a place stays on its mesh,
    // and a line names nodes the model has: what validate refuses of the record.
    const std::vector<u8> before = wem::ReflectBytes(session.Document());
    for (const char* unsound : {R"({"effect":"Jiggle","fields":{"jiggle":{"kickStrength":[1,2]}}})",
                                R"({"effect":"Bulge","fields":{"place":{"mesh":0,"face":999999}}})",
                                R"({"effect":"Bulge","fields":{"bulge":{"chain":[99]}}})"}) {
        const commands::CommandResult refused = Call(session, "soft_effect_set", unsound);
        INFO(unsound << ": " << refused.error);
        CHECK(!refused.ok);
        CHECK(refused.error.find("refuses") != std::string::npos);
    }
    CHECK(wem::ReflectBytes(session.Document()) == before);
    CHECK_FALSE(wem::Validate(session.Document(), wem::ValidateLevel::Structural).hasErrors());

    // Two effects and none named: the answer says there are two, and which.
    const commands::CommandResult which = Call(session, "soft_span", R"({"every":true})");
    CHECK(!which.ok);
    CHECK(which.error.find("say which") != std::string::npos);
    // Spans that are not there cleared: nothing changes, and no clip is set up by it.
    CHECK(!Call(session, "soft_span", R"({"effect":"Bulge","every":true,"clear":true})").ok);
    CHECK(wem::ReflectBytes(session.Document()) == before);
    for (const wem::Clip& clip : session.Document().clips)
        CHECK(!clip.physics.has_value());
}

TEST_CASE("soft commands: a body left with its strands' mesh alone answers, and goes with them", "[soft][commands][drip]") {
    edit::EditSession session{soft_fixture::Figure(), wem::ProfileId::Wc3Reforged};
    Ok(session, "soft_make", Naming(session, "meshes", edit::HandleKind::Mesh, 0, R"(,"name":"Jelly","detail":6)"));
    Ok(session, "soft_effect_add", R"({"kind":"drip","fields":{"drip":{"sites":3,"toGround":false,"length":0.3}}})");
    const u32 id = Physics(session).soft[0].id;
    // Its own mesh deleted: its strands' mesh is all it holds.
    {
        edit::MeshRemoveEdit removed = edit::RemoveMeshes(session.Document(), 0, {0});
        REQUIRE_FALSE(removed.empty());
        REQUIRE(session.Commit(std::move(removed)));
    }
    REQUIRE(Physics(session).softBody(id) != nullptr);
    REQUIRE(Physics(session).softBody(id)->meshes.size() == 1u);
    const std::vector<u8> held = wem::ReflectBytes(session.Document());

    // Listed as it stands.
    CHECK(Ok(session, "soft_sites", "{}").data.find("sites") != nullptr);
    // A field that shapes the strands builds them again, with no surface left
    // to hang one from: the body goes with them, and the call says so.
    const commands::CommandResult set = Ok(session, "soft_effect_set", R"({"fields":{"drip":{"sites":2}}})");
    CHECK(set.data.find("body_removed") != nullptr);
    CHECK(Physics(session).softBody(id) == nullptr);
    REQUIRE(session.Undo());
    CHECK(wem::ReflectBytes(session.Document()) == held);
    const commands::CommandResult remade = Ok(session, "soft_drip_remake", "{}");
    CHECK(remade.data.find("body_removed") != nullptr);
    REQUIRE(session.Undo());
    CHECK(wem::ReflectBytes(session.Document()) == held);
    // And it can be removed: its strands go first, and it with them.
    Ok(session, "soft_remove", "{}");
    CHECK(Physics(session).soft.empty());
    REQUIRE(session.Undo());
    CHECK(wem::ReflectBytes(session.Document()) == held);
}

TEST_CASE("soft commands: a quick start asked for again is no step", "[soft][commands]") {
    edit::EditSession session{soft_fixture::Figure(), wem::ProfileId::Wc3Reforged};
    Ok(session, "soft_make", Naming(session, "meshes", edit::HandleKind::Mesh, 0));
    Ok(session, "soft_quick_start", R"({"start":"jelly_belly"})");
    const std::vector<u8> once = wem::ReflectBytes(session.Document());
    const usize steps = session.JournalSize();
    CHECK(!Call(session, "soft_quick_start", R"({"start":"jelly_belly"})").ok);
    CHECK(wem::ReflectBytes(session.Document()) == once);
    CHECK(session.JournalSize() == steps);
}

TEST_CASE("soft commands: soft_region adds points to a body, removes them and sets them, its effects kept",
          "[soft][commands][region]") {
    edit::EditSession session{soft_fixture::Figure(), wem::ProfileId::Wc3Reforged};
    Ok(session, "soft_make", Naming(session, "meshes", edit::HandleKind::Mesh, 0, R"(,"detail":6)"));
    Ok(session, "soft_effect_add", R"({"kind":"inflate"})");
    REQUIRE(Physics(session).soft.size() == 1u);
    const auto body = [&]() -> const wem::SoftBody& { return Physics(session).soft[0]; };

    // The box beside the tube joins it: add is what a call means when it says no mode.
    const commands::CommandResult added =
        UndoesWhole(session, "soft_region", Naming(session, "meshes", edit::HandleKind::Mesh, 1));
    CHECK(body().meshes == std::vector<u32>{0, 1});
    CHECK(body().effects.size() == 1u);
    CHECK(added.data.find("points")->asU32() == 19u * 12u + 8u);
    // Again, there is nothing to add.
    CHECK(!Call(session, "soft_region", Naming(session, "meshes", edit::HandleKind::Mesh, 1)).ok);

    UndoesWhole(session, "soft_region", Naming(session, "meshes", edit::HandleKind::Mesh, 0, R"(,"mode":"remove")"));
    CHECK(body().meshes == std::vector<u32>{1});
    CHECK(body().effects.size() == 1u);
    // The last of it does not leave: the call is told to remove the body.
    const commands::CommandResult last =
        Call(session, "soft_region", Naming(session, "meshes", edit::HandleKind::Mesh, 1, R"(,"mode":"remove")"));
    CHECK(!last.ok);
    CHECK(!last.error.empty());

    // Set: these points and no other.
    UndoesWhole(session, "soft_region", Naming(session, "meshes", edit::HandleKind::Mesh, 0, R"(,"mode":"set")"));
    CHECK(body().meshes == std::vector<u32>{0});
    CHECK(body().effects.size() == 1u);
    CHECK(!Call(session, "soft_region", R"({"mode":"add"})").ok);
    CHECK(!Call(session, "soft_region", R"({"body":"Nobody","model":true})").ok);
}

TEST_CASE("soft commands: a choice is said by its name, a place by a point, a bone by its handle, and the spans listed",
          "[soft][commands][names]") {
    edit::EditSession session{soft_fixture::Figure(), wem::ProfileId::Wc3Reforged};
    const commands::CommandResult made =
        Ok(session, "soft_make", Naming(session, "meshes", edit::HandleKind::Mesh, 0, R"(,"name":"Jelly")"));
    // The sentence counts what the answer's own points does.
    CHECK(made.text.find("over " + std::to_string(made.data.find("points")->asU32()) + " points") != std::string::npos);
    const u32 id = Physics(session).soft[0].id;
    const auto effects = [&]() -> const std::vector<wem::SoftEffect>& { return Physics(session).soft[0].effects; };

    // A choice by its name, and read back by it.
    const commands::CommandResult added = Ok(
        session, "soft_effect_add", R"({"kind":"wobble","fields":{"name":"Sway","wobble":{"pattern":"sway","axis":"up"}}})");
    REQUIRE(effects().size() == 1u);
    CHECK(effects()[0].wobble->pattern == wem::SoftWobblePattern::Sway);
    CHECK(effects()[0].wobble->axis == wem::SoftAxis::Up);
    CHECK(added.data.find("wobble")->find("pattern")->asString() == "sway");
    // By its number still; and a name that is none is refused with the names there are.
    Ok(session, "soft_effect_set", R"({"effect":"Sway","fields":{"wobble":{"pattern":2}}})");
    CHECK(effects()[0].wobble->pattern == wem::SoftWobblePattern::Roll);
    const commands::CommandResult wrong =
        Call(session, "soft_effect_set", R"({"effect":"Sway","fields":{"wobble":{"pattern":"wiggle"}}})");
    CHECK(!wrong.ok);
    CHECK(wrong.error.find("jelly") != std::string::npos);

    // A place by a point of the model: the body's own face nearest it, and the
    // radius given kept.
    const wem::Model& model = session.Document().models[0];
    const std::span<const Vector3f> positions =
        model.meshes[0].attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    const Vector3f corner = positions[positions.size() / 2];
    // A little way off the surface: the place is on it.
    const Vector3f asked = corner + Vector3f{0.05f, 0.03f, 0.0f};
    const std::string point = "[" + std::to_string(asked.x) + "," + std::to_string(asked.y) + "," +
                              std::to_string(asked.z) + "]";
    Ok(session, "soft_effect_add",
       R"({"kind":"bulge","fields":{"name":"Bump","place":{"point":)" + point + R"(,"radius":0.5}}})");
    REQUIRE(effects().size() == 2u);
    const wem::SoftPlace place = effects()[1].place;
    CHECK(place.mesh == 0u);
    CHECK(place.radius == Catch::Approx(0.5f));
    CHECK(place.weights.x + place.weights.y + place.weights.z == Catch::Approx(1.0f).margin(1e-4));
    {
        const wem::SoftRig rig(session.Document().models[0], id);
        const wem::SoftPlaceAt at = wem::ResolveSoftPlace(session.Document().models[0], rig, place);
        REQUIRE(at.valid);
        CHECK((at.at - corner).length() < 0.2f);
    }
    // The same through the edit: no face is nearer the point than the one it names.
    CHECK(edit::SoftPlaceNear(session.Document(), 0, id, asked).face == place.face);
    // A body that is none has no place; a point said wrong is refused.
    CHECK(edit::SoftPlaceNear(session.Document(), 0, id + 7, asked).mesh == wem::kInvalidIndex);
    CHECK(!Call(session, "soft_effect_set", R"({"effect":"Bump","fields":{"place":{"point":[1,2]}}})").ok);
    // A place's mesh by its handle.
    Ok(session, "soft_effect_set",
       R"({"effect":"Bump","fields":{"place":{"mesh":")" +
           std::string(session.Handles().HandleOf(edit::HandleKind::Mesh, 0)) + R"(","face":3,"weights":[1,0,0]}}})");
    CHECK(effects()[1].place.mesh == 0u);
    CHECK(effects()[1].place.face == 3u);

    // A bone by its handle: a Bulge's chain, in the order given.
    const std::string b0(session.Handles().HandleOf(edit::HandleKind::Node, 0));
    const std::string b1(session.Handles().HandleOf(edit::HandleKind::Node, 1));
    Ok(session, "soft_effect_set",
       R"({"effect":"Bump","fields":{"bulge":{"travels":true,"chain":[")" + b1 + R"(",")" + b0 + R"("]}}})");
    CHECK(effects()[1].bulge->chain == std::vector<u32>{1, 0});
    CHECK(!Call(session, "soft_effect_set", R"({"effect":"Bump","fields":{"bulge":{"chain":["no such bone"]}}})").ok);

    // The query lists where each effect acts, beside the effects: an effect's
    // record is what fields takes back, and holds no span.
    Ok(session, "soft_span",
       R"({"effect":"Sway","clip":")" + std::string(session.Handles().HandleOf(edit::HandleKind::Clip, 0)) +
           R"(","from":0.1,"to":0.4,"ease_in":0.05})");
    const commands::CommandResult listed = Ok(session, "soft_query", "{}");
    const json::Value& row = listed.data.find("bodies")->at(0);
    const json::Value* spans = row.find("spans");
    REQUIRE(spans != nullptr);
    REQUIRE(spans->size() == 1u);
    CHECK(spans->at(0).find("effect")->asString() == "Sway");
    CHECK(spans->at(0).find("from")->asF32() == Catch::Approx(0.1f));
    CHECK(spans->at(0).find("to")->asF32() == Catch::Approx(0.4f));
    CHECK(spans->at(0).find("ease_in")->asF32() == Catch::Approx(0.05f));
    CHECK(row.find("effects")->at(0).find("spans") == nullptr);
    CHECK(row.find("effects")->at(1).find("bulge")->find("shape")->asString() == "round");

    // A preset named is its settings, and what else the call gives is set over them.
    Ok(session, "soft_effect_add", R"({"kind":"jiggle","fields":{"jiggle":{"preset":"water","bounce":0.5}}})");
    const wem::SoftEffect* slosh = edit::SoftJiggleOf(Physics(session).soft[0]);
    REQUIRE(slosh != nullptr);
    CHECK(slosh->jiggle->preset == wem::SoftJigglePreset::Water);
    CHECK(slosh->jiggle->looseness == Catch::Approx(wem::SoftJigglePresetOf(wem::SoftJigglePreset::Water).looseness));
    CHECK(slosh->jiggle->bounce == Catch::Approx(0.5f));
    Ok(session, "soft_effect_add", R"({"kind":"drip","fields":{"drip":{"preset":"water","sway":0.5}}})");
    const wem::SoftEffect* drops = edit::SoftDripOf(Physics(session).soft[0]);
    REQUIRE(drops != nullptr);
    CHECK(drops->drip->preset == wem::SoftDripPreset::Water);
    CHECK(drops->drip->thickness == Catch::Approx(wem::SoftDripPresetOf(wem::SoftDripPreset::Water).thickness));
    CHECK(drops->drip->pinches());
    CHECK(drops->drip->sway == Catch::Approx(0.5f));

    // With nothing baked an unbake says so, in a sentence.
    const commands::CommandResult none = Call(session, "soft_unbake", "{}");
    CHECK(!none.ok);
    CHECK(none.error.find("nothing to unbake") != std::string::npos);
    CHECK_FALSE(wem::Validate(session.Document(), wem::ValidateLevel::Structural).hasErrors());
}
