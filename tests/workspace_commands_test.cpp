// ============================================================================
// The other workspaces as commands (MCP_NEXT_PLAN.md 5.1, 5.4-5.8): pose
// stages; profiles, masks and the LOD export; the T-pose and the saved pose;
// the layer stack, shaders, copies and textures; node copies; the skin's
// parts, paste, soften, mirror, test poses and Classic; and the scene: rescale,
// portrait, extents, mesh merge and removal, the lattice, UV projection and
// sets, retopology, and a model merged in and placed. Each call one undo step,
// each refusal in words. Headless.
// ============================================================================

#include "edit/commands/command_registry.h"
#include "edit/commands/scene_jobs.h"
#include "edit/model_create.h"
#include "edit/workshop_donor.h"
#include "mcp/command_batch.h"

#include "physics_humanoid.h"

#include <whiteout/models/wem/native/m3_material.h>
#include <whiteout/models/wem/reflect_bytes.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <string>
#include <variant>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
namespace commands = ::whiteout::flakes::edit::commands;
namespace json = ::whiteout::models::gltf::json;

namespace {

commands::CommandResult Call(edit::EditSession& session, const char* command, const std::string& args,
                             bool curated = false) {
    const commands::CommandSpec* spec = commands::Registry().Get(command);
    REQUIRE(spec != nullptr);
    json::ParseResult parsed = json::Parse(args);
    INFO(args);
    REQUIRE(parsed.ok());
    return mcp::RunGrouped(session, *spec, *parsed.value, std::string("MCP: ") + command, nullptr, curated);
}

commands::CommandResult Ok(edit::EditSession& session, const char* command, const std::string& args,
                           bool curated = false) {
    commands::CommandResult r = Call(session, command, args, curated);
    INFO(command << " " << args << ": " << r.error);
    REQUIRE(r.ok);
    return r;
}

/// One call, then: one Undo puts the bytes back exactly, and Redo again.
commands::CommandResult UndoesWhole(edit::EditSession& session, const char* command, const std::string& args,
                                    bool curated = false) {
    INFO(command << " " << args);
    const std::vector<u8> before = wem::ReflectBytes(session.Document());
    const commands::CommandResult r = Ok(session, command, args, curated);
    INFO(r.text);
    const std::vector<u8> after = wem::ReflectBytes(session.Document());
    CHECK(after != before);
    REQUIRE(session.Undo());
    CHECK(wem::ReflectBytes(session.Document()) == before);
    REQUIRE(session.Redo());
    CHECK(wem::ReflectBytes(session.Document()) == after);
    return r;
}

/// A call that may find nothing to do; what it changed, one Undo puts back.
void AtMostOneStep(edit::EditSession& session, const char* command, const std::string& args) {
    INFO(command << " " << args);
    const std::vector<u8> before = wem::ReflectBytes(session.Document());
    const commands::CommandResult r = Call(session, command, args);
    INFO(r.error << r.text);
    if (wem::ReflectBytes(session.Document()) == before)
        return;
    CHECK(r.ok);
    REQUIRE(session.Undo());
    CHECK(wem::ReflectBytes(session.Document()) == before);
    REQUIRE(session.Redo());
}

edit::EditSession Humanoid() {
    return edit::EditSession(physics_fixture::Humanoid(), wem::ProfileId::Wc3Reforged);
}

edit::EditSession Classic() {
    edit::NewModelSpec spec;
    spec.profile = wem::ProfileId::Wc3Classic;
    return edit::EditSession(edit::NewModelDocument(spec), spec.profile);
}

std::string Mesh(const edit::EditSession& session) {
    return session.Handles().HandleOf(edit::HandleKind::Mesh, 0);
}

} // namespace

TEST_CASE("Pose stages added, sourced, offset, from the rig and removed, each one step", "[mcp][workspaces]") {
    edit::EditSession session = Humanoid();
    const commands::CommandResult added =
        UndoesWhole(session, "stage_add", R"({"kind":"look_at","driven":["head"],"sources":["hand_L"]})");
    const std::string stage = added.data.stringOf("name");
    REQUIRE(!stage.empty());
    CHECK(added.data.arrayOf("sources").size() == 1);
    UndoesWhole(session, "stage_source_add", R"({"stage":")" + stage + R"(","node":"hand_R"})");
    UndoesWhole(session, "stage_source_remove", R"({"stage":")" + stage + R"(","node":"hand_R"})");
    CHECK_FALSE(Call(session, "stage_source_add", R"({"stage":")" + stage + R"("})").ok);
    const std::string position =
        Ok(session, "stage_add", R"({"kind":"position","driven":["hand_L"],"sources":["head"]})").data.stringOf("name");
    Ok(session, "record_set", R"({"record":{"kind":"stage","stage":")" + position + R"("},"fields":{"keepOffset":true}})");
    AtMostOneStep(session, "stage_capture_offset", R"({"stage":")" + position + R"("})");
    UndoesWhole(session, "stage_ik_from_rig", "{}");
    UndoesWhole(session, "stage_remove", R"({"stage":")" + stage + R"("})");
    CHECK_FALSE(Call(session, "stage_remove", R"({"stage":"no such stage"})").ok);
}

TEST_CASE("Profiles added, activated, masked, made main and removed, each one step", "[mcp][workspaces]") {
    edit::EditSession session = Classic();
    Ok(session, "mesh_create", R"({"primitive":"box"})");
    UndoesWhole(session, "profile_add", R"({"profile":"wc3_reforged"})");
    CHECK_FALSE(Call(session, "profile_add", R"({"profile":"wc3_reforged"})").ok);
    // Made active, a profile is the file's main one too.
    UndoesWhole(session, "profile_activate", R"({"profile":"wc3_reforged"})");
    CHECK(session.Profile() == wem::ProfileId::Wc3Reforged);
    CHECK(session.Document().defaultProfile == wem::ProfileId::Wc3Reforged);
    CHECK_FALSE(Call(session, "profile_activate", R"({"profile":"wc3_reforged"})").ok);
    UndoesWhole(session, "profile_activate", R"({"profile":"wc3_classic"})");
    CHECK(session.Profile() == wem::ProfileId::Wc3Classic);
    Ok(session, "profile_activate", R"({"profile":"wc3_reforged"})");
    UndoesWhole(session, "profile_lod_export", R"({"fields":{"generate":true,"ratio2":0.5}})");
    CHECK_FALSE(Call(session, "profile_lod_export", R"({"fields":{"ratio1":2}})").ok);
    UndoesWhole(session, "profile_masks",
                R"({"profile":"wc3_classic","meshes":[")" + Mesh(session) + R"("],"on":false})");
    // The edited profile is not removed under the user.
    CHECK_FALSE(Call(session, "profile_remove", R"({"profile":"wc3_reforged"})").ok);
    UndoesWhole(session, "profile_remove", R"({"profile":"wc3_classic"})");
    CHECK_FALSE(session.Document().carries(wem::ProfileId::Wc3Classic));
    // Reforged under its other name, the session with it, and back.
    UndoesWhole(session, "profile_convert", R"({"profile":"wc3_definitive"})");
    CHECK(session.Profile() == wem::ProfileId::Wc3Definitive);
    CHECK_FALSE(session.Document().carries(wem::ProfileId::Wc3Reforged));
    CHECK_FALSE(Call(session, "profile_convert", R"({"profile":"wc3_definitive"})").ok);
    CHECK_FALSE(Call(session, "profile_convert", R"({"profile":"wc3_classic"})").ok);
    Ok(session, "profile_convert", R"({"profile":"wc3_reforged"})");
    CHECK(session.Profile() == wem::ProfileId::Wc3Reforged);
}

TEST_CASE("The T-pose solved, its limbs mirrored and straightened, joints turned, locked and zeroed",
          "[mcp][workspaces]") {
    edit::EditSession session = Humanoid();
    CHECK_FALSE(Call(session, "repose_lock", R"({"nodes":["head"]})").ok);
    UndoesWhole(session, "repose_turn", R"({"node":"head","rotate":[0,0,20]})");
    UndoesWhole(session, "repose_reset", R"({"nodes":["head"]})");
    AtMostOneStep(session, "repose_lock", R"({"nodes":["head"]})");
    UndoesWhole(session, "tpose_solve", R"({"canon":"t","spine_and_head":true})");
    AtMostOneStep(session, "tpose_straighten", R"({"nodes":["forearm_L"]})");
    AtMostOneStep(session, "tpose_mirror", R"({"nodes":["upperarm_L"]})");
    AtMostOneStep(session, "repose_zero", R"({"nodes":["upperarm_L","forearm_L"]})");
    CHECK_FALSE(Call(session, "tpose_mirror", R"({"nodes":["sword"]})").ok);
}

TEST_CASE("The T-pose bends the fingers, and leaves them when asked", "[mcp][workspaces]") {
    // EDIT_MODE_TPOSE_NEXT_PLAN.md N6: three fingers on the left hand, curled
    // down 50 degrees a joint. A strict T lays them flat; `fingers: false`
    // leaves every one as it stood, and the hand's row says how many it bent.
    const auto session = [] {
        wem::Document document = physics_fixture::Humanoid();
        wem::Model& model = document.models.front();
        u32 hand = wem::kInvalidNode;
        for (u32 n = 0; n < model.nodes.size(); ++n)
            hand = model.nodes.nodes[n].name == "hand_L" ? n : hand;
        REQUIRE(hand != wem::kInvalidNode);
        for (const f32 across : {-1.5f, 0.0f, 1.5f}) {
            Vector3f at = model.nodes.nodes[hand].pivot + Vector3f{across, 4, 0};
            u32 parent = hand;
            for (u32 k = 0; k < 3; ++k) {
                wem::Node finger;
                finger.name = "L_finger_" + std::to_string(static_cast<int>(across * 2 + 3)) + "_0" + std::to_string(k + 1);
                finger.parent = parent;
                finger.kind = wem::NodeKind::Bone;
                finger.pivot = at;
                finger.rig.role = wem::RigRole::Digit;
                finger.rig.side = wem::RigSide::Left;
                finger.rig.limb = wem::RigLimb::Arm;
                parent = model.nodes.add(finger);
                const f32 bend = 50.0f * static_cast<f32>(k + 1) * 3.14159265f / 180.0f;
                at = at + Vector3f{0, std::cos(bend), -std::sin(bend)} * 1.5f;
            }
        }
        return edit::EditSession(std::move(document), wem::ProfileId::Wc3Reforged);
    };
    const auto bentFingers = [](edit::EditSession& s) {
        const wem::Model& model = s.Document().models.front();
        u32 bent = 0;
        for (const wem::Node& node : model.nodes.nodes)
            if (node.rig.role == wem::RigRole::Digit && model.tPose < node.skin.poseDeltas.size())
                bent += std::fabs(node.skin.poseDeltas[model.tPose].rotation.w) < 0.9999f ? 1u : 0u;
        return bent;
    };
    {
        edit::EditSession on = session();
        const commands::CommandResult r = UndoesWhole(on, "tpose_solve", R"({"canon":"t"})");
        CHECK(bentFingers(on) > 0u);
        u32 digits = 0;
        const json::Value& limbs = r.data.arrayOf("limbs");
        for (std::size_t i = 0; i < limbs.size(); ++i)
            digits += static_cast<u32>(limbs.at(i).numberOf("digits"));
        CHECK(digits == 3u);
    }
    {
        edit::EditSession off = session();
        Ok(off, "tpose_solve", R"({"canon":"t","fingers":false})");
        CHECK(bentFingers(off) == 0u);
    }
}

TEST_CASE("The layer stack, shaders, copies and textures, each one step", "[mcp][workspaces]") {
    edit::EditSession session = Classic();
    const std::string mesh = Ok(session, "mesh_create", R"({"primitive":"box"})").data.stringOf("mesh");
    const std::string texture = Ok(session, "texture_add", R"({"path":"Textures\\Crate.blp"})").data.stringOf("handle");
    const std::string material =
        Ok(session, "material_add", R"({"texture":")" + texture + R"("})").data.stringOf("handle");
    Ok(session, "material_assign", R"({"material":")" + material + R"(","meshes":")" + mesh + R"("})");
    const std::string m = R"({"material":")" + material + R"(")";
    UndoesWhole(session, "material_layer_add", m + "}");
    UndoesWhole(session, "material_layer_duplicate", m + R"(,"layer":1})");
    Ok(session, "material_layer", m + R"(,"layer":2,"alpha":0.5})");
    UndoesWhole(session, "material_layer_move", m + R"(,"layer":2,"direction":"up"})");
    UndoesWhole(session, "material_layer_remove", m + R"(,"layer":2})");
    CHECK_FALSE(Call(session, "material_shader", m + R"(,"shader":"hd"})").ok);
    UndoesWhole(session, "material_texture_animation", m + R"(,"layer":0})");
    CHECK_FALSE(Call(session, "material_texture_animation", m + R"(,"layer":0})").ok);
    // A classic SD layer's shader reads no fresnel.
    CHECK_FALSE(Call(session, "material_fresnel", m + R"(,"layer":0})").ok);
    const commands::CommandResult copied = UndoesWhole(session, "material_copy", m + "}");
    CHECK(copied.data.stringOf("handle") != material);
    CHECK_FALSE(Call(session, "material_add_to_profile", m + R"(,"profile":"wc3_classic"})").ok);
    const std::string copy =
        UndoesWhole(session, "texture_copy", R"({"texture":")" + texture + R"("})").data.stringOf("handle");
    CHECK_FALSE(Call(session, "texture_remove", R"({"textures":")" + texture + R"("})").ok);
    UndoesWhole(session, "texture_remove", R"({"textures":")" + copy + R"("})");

    // Reforged, where an HD layer reads six slots: on one layer, in a file
    // older than v1100.
    Ok(session, "material_layer_remove", m + R"(,"layer":1})");
    UndoesWhole(session, "profile_add", R"({"profile":"wc3_reforged"})");
    Ok(session, "profile_activate", R"({"profile":"wc3_reforged"})");
    UndoesWhole(session, "material_shader", m + R"(,"shader":"hd"})");
    // An HD layer starts on the stock textures but its diffuse, the colour map.
    CHECK_FALSE(Call(session, "material_stock_slot", m + R"(,"slot":"normal"})").ok);
    UndoesWhole(session, "material_stock_slot", m + R"(,"slot":"diffuse"})");
    // The colour map lands where the layer reads it.
    const commands::CommandResult set =
        Ok(session, "material_layer", m + R"(,"texture":")" + texture + R"("})");
    CHECK(set.data.arrayOf("layers").at(0).stringOf("texture") == texture);
    // An HD one reads a fresnel, made before its first key; one a layer. Last:
    // unkeyed at zero strength, the next block edit drops it as the import would.
    UndoesWhole(session, "material_fresnel", m + R"(,"layer":0})");
    CHECK_FALSE(Call(session, "material_fresnel", m + R"(,"layer":0})").ok);
}

TEST_CASE("A StarCraft Reflection and Lens flare made and set, sprites and all, each one step", "[mcp][workspaces]") {
    edit::NewModelSpec spec;
    spec.profile = wem::ProfileId::Sc2;
    edit::EditSession session(edit::NewModelDocument(spec), spec.profile);
    const auto block = [&](auto tag) -> const decltype(tag)* {
        for (const wem::Material& material : session.Document().models[0].setFor(wem::ProfileId::Sc2)->materials)
            if (const auto* m3 = std::get_if<wem::native::M3Material>(&material.Native()))
                if (const auto* body = std::get_if<decltype(tag)>(&m3->body))
                    return body;
        return nullptr;
    };

    const std::string reflection =
        UndoesWhole(session, "material_add", R"({"kind":"reflection"})").data.stringOf("handle");
    UndoesWhole(session, "material_m3",
                R"({"material":")" + reflection +
                    R"(","reflection_strength":0.5,"blur":true,"blur_angle":12,"strength_map":true})");
    const wem::native::M3Reflection* ref = block(wem::native::M3Reflection{});
    REQUIRE(ref != nullptr);
    CHECK(ref->reflectionStrength.initValue == Catch::Approx(0.5f));
    CHECK(ref->blurAngle.initValue == Catch::Approx(12.0f));
    // Strength map 0x2 and blur 0x8, as the exporter writes them.
    CHECK(static_cast<u32>(ref->flags) == 0xAu);
    const std::string mask =
        Ok(session, "texture_add", R"({"path":"Assets\\Textures\\mask.dds"})").data.stringOf("handle");
    UndoesWhole(session, "material_m3_layer",
                R"({"material":")" + reflection + R"(","slot":"blur_mask","texture":")" + mask + R"("})");
    ref = block(wem::native::M3Reflection{});
    REQUIRE(ref->blurMask.has_value());
    CHECK(ref->blurMask->colorType == wem::native::M3ColorChannelSelect::Alpha);
    // A slot holds a colour as well, the Art Tools' SC2 Color (layer bit 0x400), and goes back.
    const std::string blurMask = R"({"material":")" + reflection + R"(","slot":"blur_mask",)";
    UndoesWhole(session, "material_m3_layer", blurMask + R"("source":"colour","colour":[1,0.5,0,1]})");
    ref = block(wem::native::M3Reflection{});
    CHECK((static_cast<u32>(ref->blurMask->flags) & 0x400u) != 0);
    CHECK(ref->blurMask->texturePath.empty());
    CHECK(ref->blurMask->color.initValue.g == 128);
    CHECK_FALSE(Call(session, "material_m3_layer", blurMask + R"("source":"colour","texture":")" + mask + R"("})").ok);
    UndoesWhole(session, "material_m3_layer", blurMask + R"("texture":")" + mask + R"("})");
    ref = block(wem::native::M3Reflection{});
    CHECK((static_cast<u32>(ref->blurMask->flags) & 0x400u) == 0);
    // The game's noise is drawn only in a Volume Noise's two noise maps.
    CHECK_FALSE(Call(session, "material_m3_layer", blurMask + R"("source":"noise"})").ok);
    const std::string fog =
        UndoesWhole(session, "material_add", R"({"kind":"volume_noise"})").data.stringOf("handle");
    const std::string noise1 = R"({"material":")" + fog + R"(","slot":"noise1",)";
    CHECK_FALSE(Call(session, "material_m3_layer", noise1 + R"("source":"colour","noise_amplitude":0.5})").ok);
    CHECK_FALSE(Call(session, "material_m3_layer", noise1 + R"("source":"noise","texture":")" + mask + R"("})").ok);
    UndoesWhole(session, "material_m3_layer", noise1 + R"("source":"texture"})");
    CHECK(block(wem::native::M3VolumeNoise{})->noiseMap1->pocTexture == 0u);
    UndoesWhole(session, "material_m3_layer", noise1 + R"("source":"noise","noise_amplitude":0.25})");
    const wem::native::M3VolumeNoise* von = block(wem::native::M3VolumeNoise{});
    CHECK(von->noiseMap1->pocTexture == 2u);
    CHECK(von->noiseMap1->texturePath.empty());
    CHECK(von->noiseMap1->noiseAmplitude == Catch::Approx(0.25f));
    // A lens flare's field is not a reflection's.
    CHECK_FALSE(Call(session, "material_m3", R"({"material":")" + reflection + R"(","frames_x":2})").ok);

    const std::string flare =
        UndoesWhole(session, "material_add", R"({"kind":"lens_flare"})").data.stringOf("handle");
    UndoesWhole(session, "material_m3",
                R"({"material":")" + flare + R"(","frames_x":4,"frames_y":2,"hdr_scale":2,"sprites":[)" +
                    R"({"frame":3,"position":-0.5,"fade_in":[0.1,0.6],"offset_angle":90,"offset_distance":2},{}]})");
    const wem::native::M3LensFlare* lens = block(wem::native::M3LensFlare{});
    REQUIRE(lens != nullptr);
    CHECK(lens->columns == 4u);
    CHECK(lens->rows == 2u);
    CHECK(lens->hdrScale.initValue == Catch::Approx(2.0f));
    REQUIRE(lens->subFlares.size() == 2u);
    CHECK(lens->subFlares[0].index == 3u);
    CHECK(lens->subFlares[0].position == Catch::Approx(-0.5f));
    CHECK(lens->subFlares[0].fadeIn.y == Catch::Approx(2.0f));
    CHECK(lens->subFlares[0].offset.y == Catch::Approx(2.0f));
    // A sprite given nothing is the rollup's default.
    CHECK(lens->subFlares[1].sizeXY.x == 100.0f);
    CHECK(lens->subFlares[1].fadeOut.y == 1.0f);
    CHECK_FALSE(Call(session, "material_m3", R"({"material":")" + flare + R"(","blur":true})").ok);
}

TEST_CASE("A layer's texture set looped, numbered, replaced, cleared and keyed, each one step", "[mcp][workspaces]") {
    edit::EditSession session = Classic();
    const std::string first = Ok(session, "texture_add", R"({"path":"Textures\\Water0000.blp"})").data.stringOf("handle");
    const std::string second = Ok(session, "texture_add", R"({"path":"Textures\\Water0001.blp"})").data.stringOf("handle");
    const std::string material =
        Ok(session, "material_add", R"({"texture":")" + first + R"("})").data.stringOf("handle");
    const std::string m = R"({"material":")" + material + R"(")";
    const auto kind = [](const commands::CommandResult& r) {
        const json::Value* set = r.data.arrayOf("layers").at(0).find("texture_set");
        return set ? set->stringOf("kind") : std::string();
    };

    // Frames on a loop of their own, the second with its own time.
    const commands::CommandResult looped =
        UndoesWhole(session, "material_texture_loop",
                    m + R"(,"frames":[{"texture":")" + first + R"("},{"texture":")" + second + R"(","ms":40}],"ms":60})");
    CHECK(kind(looped) == "loop");
    const json::Value& frames = looped.data.arrayOf("layers").at(0).find("texture_set")->arrayOf("frames");
    REQUIRE(frames.size() == 2);
    CHECK(frames.at(0).numberOf("ms") == 60.0);
    CHECK(frames.at(1).numberOf("ms") == 40.0);
    CHECK_FALSE(Call(session, "material_texture_loop", m + R"(,"frames":[{"texture":"no such texture"}]})").ok);

    // A numbered run appended: the textures the document lacked are added.
    const usize textures = session.Document().textures.size();
    const commands::CommandResult numbered =
        UndoesWhole(session, "material_texture_loop_numbered",
                    m + R"(,"first":"Textures\\Water0001.blp","count":3,"ms":25})");
    CHECK(session.Document().textures.size() == textures + 2);
    CHECK(numbered.data.arrayOf("layers").at(0).find("texture_set")->arrayOf("frames").size() == 5);
    CHECK_FALSE(Call(session, "material_texture_loop_numbered", m + R"(,"first":"Textures\\Water.blp","count":3})").ok);

    UndoesWhole(session, "material_texture_set_replace", m + R"(,"from":")" + second + R"(","to":")" + first + R"("})");
    CHECK(kind(UndoesWhole(session, "material_texture_set_clear", m + "}")) == "single");
    AtMostOneStep(session, "material_texture_set_clear", m + "}");

    // A keyed set is the layer's texture keyed in a clip, named by its handle.
    const std::string clip = session.Handles().HandleOf(edit::HandleKind::Clip, 0);
    const std::string key = R"({"clip":")" + clip + R"(","ms":0,"target":{"material":")" + material +
                            R"(","channel":"textureIndex"},"value":)";
    UndoesWhole(session, "track_key", key + "\"" + second + "\"}");
    CHECK(kind(Ok(session, "material_layer", m + "}")) == "keyed");
    CHECK_FALSE(Call(session, "track_key", key + "99}").ok);

    // A classic layer has its colour map alone; an HD layer has a set for each
    // of its slots, beside the colour map's.
    const std::string loop = R"(,"frames":[{"texture":")" + first + R"("},{"texture":")" + second + R"("}],"ms":50})";
    CHECK_FALSE(Call(session, "material_texture_loop", m + R"(,"slot":"normal")" + loop).ok);
    Ok(session, "profile_add", R"({"profile":"wc3_reforged"})");
    Ok(session, "profile_activate", R"({"profile":"wc3_reforged"})");
    Ok(session, "material_shader", m + R"(,"shader":"hd"})");
    const auto slotKind = [](const commands::CommandResult& r, const char* slot) {
        const json::Value* sets = r.data.arrayOf("layers").at(0).find("slot_texture_sets");
        const json::Value* set = sets ? sets->find(slot) : nullptr;
        return set ? set->stringOf("kind") : std::string("single");
    };
    const std::string own = kind(Ok(session, "material_layer", m + "}"));
    const commands::CommandResult normal =
        UndoesWhole(session, "material_texture_loop", m + R"(,"slot":"normal")" + loop);
    CHECK(slotKind(normal, "normal") == "loop");
    CHECK(slotKind(normal, "orm") == "single");
    CHECK(kind(normal) == own);
    CHECK_FALSE(Call(session, "material_texture_loop", m + R"(,"slot":"sideways")" + loop).ok);
    // A slot is keyed on its own channel, a texture by its handle.
    const std::string ormKey = R"({"clip":")" + clip + R"(","ms":0,"target":{"material":")" + material +
                               R"(","channel":"ormTextureIndex"},"value":")" + second + R"("})";
    UndoesWhole(session, "track_key", ormKey);
    CHECK(slotKind(Ok(session, "material_layer", m + "}"), "orm") == "keyed");
    UndoesWhole(session, "material_texture_set_replace",
                m + R"(,"slot":"normal","from":")" + second + R"(","to":")" + first + R"("})");
    const commands::CommandResult cleared =
        UndoesWhole(session, "material_texture_set_clear", m + R"(,"slot":"normal"})");
    CHECK(slotKind(cleared, "normal") == "single");
    CHECK(slotKind(cleared, "orm") == "keyed");
}

TEST_CASE("Nodes copied where they stand, one step", "[mcp][workspaces]") {
    edit::EditSession session = Humanoid();
    const commands::CommandResult copied = UndoesWhole(session, "node_copy", R"({"nodes":["head","sword"]})");
    CHECK(copied.data.arrayOf("made").size() == 2);
    CHECK_FALSE(Call(session, "node_copy", R"({"nodes":["nobody"]})").ok);
}

TEST_CASE("The skin's parts, paste, soften, mirror, test poses, envelope and Classic", "[mcp][workspaces]") {
    edit::EditSession session = Humanoid();
    const std::string mesh = Mesh(session);
    const std::string head = R"("mesh":")" + mesh + R"(","where":{"position":{"axis":"z","above":90}})";
    const commands::CommandResult part = UndoesWhole(session, "skin_new_part", R"({"parent":"head",)" + head + "}");
    CHECK(!part.data.stringOf("bone").empty());
    UndoesWhole(session, "skin_paste",
                R"({"from":{"mesh":")" + mesh + R"(","where":{"position":{"axis":"z","above":95}}},"mesh":")" + mesh +
                    R"(","where":{"position":{"axis":"z","below":8}}})");
    AtMostOneStep(session, "skin_soften",
                  R"({"bone":"thigh_L","partner":"shin_L","mesh":")" + mesh +
                      R"(","where":{"position":{"axis":"z","below":36}}})");
    AtMostOneStep(session, "skin_mirror_from", "{}");
    UndoesWhole(session, "skin_mirror_override", R"({"bone":"hand_L","other":"foot_R"})");
    UndoesWhole(session, "skin_mirror_override", R"({"bone":"hand_L"})");
    UndoesWhole(session, "skin_test_pose", R"({"action":"save","name":"Reach"})");
    UndoesWhole(session, "skin_test_pose", R"({"action":"rename","pose":"Reach","name":"Grab"})");
    UndoesWhole(session, "skin_test_pose", R"({"action":"delete","pose":"Grab"})");
    CHECK_FALSE(Call(session, "skin_clear_envelope", R"({"bone":"head"})").ok);
    CHECK_FALSE(Call(session, "skin_classic", R"({"mesh":")" + mesh + R"("})").ok);
    Ok(session, "profile_add", R"({"profile":"wc3_classic"})");
    AtMostOneStep(session, "skin_classic", R"({"mesh":")" + mesh + R"("})");
}

TEST_CASE("The scene: rescale, portrait, extents, merged and removed meshes, the lattice", "[mcp][workspaces]") {
    edit::EditSession session = Humanoid();
    UndoesWhole(session, "scene_rescale", R"({"factor":2})");
    CHECK_FALSE(Call(session, "scene_rescale", R"({"factor":1})").ok);
    UndoesWhole(session, "scene_portrait", "{}");
    AtMostOneStep(session, "model_extents", "{}");
    CHECK_FALSE(Call(session, "scene_reduce_bones", R"({"quality":"best"})").ok);
    UndoesWhole(session, "scene_reduce_bones", R"({"quality":"low","keep":8})");

    edit::EditSession boxes = Classic();
    const std::string a = Ok(boxes, "mesh_create", R"({"primitive":"box"})").data.stringOf("mesh");
    const std::string b = Ok(boxes, "mesh_create", R"({"primitive":"box","at":[30,0,0]})").data.stringOf("mesh");
    Ok(boxes, "mesh_create", R"({"primitive":"box","at":[-30,0,0]})");
    UndoesWhole(boxes, "mesh_lattice",
                R"({"mesh":")" + a + R"(","moves":[{"point":[3,3,3],"by":[0,0,10]},{"point":[0,0,3],"by":[-5,0,0]}]})");
    CHECK_FALSE(Call(boxes, "mesh_lattice", R"({"mesh":")" + a + R"(","moves":[{"point":[9,0,0],"by":[1,0,0]}]})").ok);
    UndoesWhole(boxes, "mesh_merge", R"({"meshes":[")" + a + R"(",")" + b + R"("]})");
    // The merge took b in: the third box is the second mesh now.
    UndoesWhole(boxes, "mesh_remove", R"({"meshes":[")" + boxes.Handles().HandleOf(edit::HandleKind::Mesh, 1) + R"("]})");
}

TEST_CASE("UVs projected, sets added and removed, each one step", "[mcp][workspaces]") {
    edit::EditSession session = Classic();
    const std::string mesh = Ok(session, "mesh_create", R"({"primitive":"box"})").data.stringOf("mesh");
    UndoesWhole(session, "uv_project",
                R"({"mesh":")" + mesh + R"(","shape":"box","size":"world","world":64,"flip_u":true})");
    UndoesWhole(session, "uv_set_add", "{}");
    UndoesWhole(session, "uv_set_remove", R"({"set":1})");
    CHECK_FALSE(Call(session, "uv_set_remove", R"({"set":0})").ok);
}

TEST_CASE("Retopology runs only from its tool, and lands as one step", "[mcp][workspaces]") {
    edit::EditSession session = Classic();
    const std::string mesh =
        Ok(session, "mesh_create", R"({"primitive":"sphere","sides":24,"segments":12})").data.stringOf("mesh");
    const commands::CommandResult refused = Call(session, "mesh_retopo", R"({"mesh":")" + mesh + R"("})");
    CHECK_FALSE(refused.ok);
    CHECK(refused.error.find("runs as a job") != std::string::npos);
    const commands::CommandResult made =
        UndoesWhole(session, "mesh_retopo", R"({"mesh":")" + mesh + R"(","quads":120})", /*curated=*/true);
    CHECK(made.data.numberOf("quads") > 0);
}

TEST_CASE("Fracture: slices, a shared total, a collapse and its own filling, each one step", "[mcp][workspaces][fracture]") {
    edit::EditSession session = Classic();
    const std::string a = Ok(session, "mesh_create", R"({"primitive":"box"})").data.stringOf("mesh");
    const std::string b = Ok(session, "mesh_create", R"({"primitive":"box","at":[80,0,0]})").data.stringOf("mesh");
    const std::string meshes = R"("meshes":[")" + a + R"(",")" + b + R"("])";
    // It runs as a job, from its tool alone.
    CHECK_FALSE(Call(session, "scene_fracture", "{" + meshes + "}").ok);

    // Slices, as a dry run: three planes make four slabs of each box, and nothing is written.
    const std::vector<u8> before = wem::ReflectBytes(session.Document());
    const commands::CommandResult slabs = Ok(
        session, "scene_fracture",
        "{" + meshes + R"(,"method":"slices","planes":[{"along":"z","count":3}],"smallest":0,"dry_run":true})", true);
    CHECK(slabs.data.numberOf("planes") == 3);
    CHECK(slabs.data.numberOf("pieces") == 8);
    CHECK(wem::ReflectBytes(session.Document()) == before);
    // What it cannot read is refused in words.
    CHECK_FALSE(Call(session, "scene_fracture", "{" + meshes + R"(,"method":"slices","planes":[{"along":"w"}]})", true).ok);
    CHECK_FALSE(Call(session, "scene_fracture", "{" + meshes + R"(,"pins":{"No such mesh":4}})", true).ok);
    // The two boxes share a name, so it pins neither: a handle does.
    const std::string shared = session.Document().models[session.ModelIndex()].meshes[1].name;
    if (shared == session.Document().models[session.ModelIndex()].meshes[0].name)
        CHECK_FALSE(Call(session, "scene_fracture", "{" + meshes + R"(,"pins":{")" + shared + R"(":4}})", true).ok);
    CHECK_FALSE(Call(session, "scene_fracture", "{" + meshes + R"(,"filling":{"uvs":"square"}})", true).ok);
    CHECK(wem::ReflectBytes(session.Document()) == before);

    // A total of 12 with one mesh pinned at 4; no push, let go from the bottom up.
    const u32 slots = static_cast<u32>(session.Document().models[session.ModelIndex()].materialSlots.size());
    const commands::CommandResult made = UndoesWhole(
        session, "scene_fracture",
        "{" + meshes + R"(,"pieces":12,"pins":{")" + b +
            R"(":4},"push":"none","release":"bottom_up","over":0.5,"smallest":0,"filling":{"material":"new"},"bake":false})",
        true);
    CHECK(made.data.numberOf("asked") == 12);
    CHECK(made.data.numberOf("pieces") ==
          made.data.numberOf("asked") + made.data.numberOf("split") - made.data.numberOf("joined") -
              made.data.numberOf("empty"));
    // A push of none makes no field.
    CHECK(made.data.stringOf("field").empty());
    const std::string rig = made.data.stringOf("rig");
    REQUIRE(!rig.empty());
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const wem::PhysicsRig* record = nullptr;
    for (const wem::PhysicsRig& r : model.physics.rigs)
        if (r.name == rig)
            record = &r;
    REQUIRE(record != nullptr);
    REQUIRE(record->fracture.has_value());
    CHECK(record->fracture->total == 12);
    CHECK(record->fracture->pinned == std::vector<u8>{0, 1});
    CHECK(record->fracture->pieces == std::vector<u16>{8, 4});
    CHECK(record->fracture->push == 2);
    CHECK(record->fracture->release == 1);
    // The filling's own material, when the boxes wear one to copy: made with it, and gone with it.
    const bool filled = model.materialSlots.size() == slots + 1;
    CHECK(record->fracture->fillingMade == filled);
    if (filled) {
        CHECK(made.data.stringOf("filling_material") == model.materialSlots.back());
        CHECK(made.data.numberOf("filling_islands") > 0);
    }
    UndoesWhole(session, "scene_unfracture", R"({"rig":")" + rig + R"("})");
    CHECK(session.Document().models[session.ModelIndex()].materialSlots.size() == slots);
    CHECK(session.Document().models[session.ModelIndex()].physics.rigs.empty());
}

TEST_CASE("Fracture: a plane of a size of its own cuts one mesh, and the skeleton with it", "[mcp][workspaces][fracture]") {
    edit::EditSession session = Classic();
    const std::string a = Ok(session, "mesh_create", R"({"primitive":"box"})").data.stringOf("mesh");
    const std::string b = Ok(session, "mesh_create", R"({"primitive":"box","at":[80,0,0]})").data.stringOf("mesh");
    const std::string meshes = R"("meshes":[")" + a + R"(",")" + b + R"("])";
    // The second box's middle and size, to put a plane across it alone.
    const wem::Mesh& box = session.Document().models[session.ModelIndex()].meshes[1];
    Vector3f low{1e30f, 1e30f, 1e30f};
    Vector3f high{-1e30f, -1e30f, -1e30f};
    for (const Vector3f& p : box.attributes.get<Vector3f>(wem::geom::names::kPosition, wem::geom::Domain::Vertex)) {
        low = Vector3f(std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z));
        high = Vector3f(std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z));
    }
    const Vector3f middle = (low + high) * 0.5f;
    const Vector3f size = high - low;
    const auto plane = [&](f32 width) {
        char text[256];
        std::snprintf(text, sizeof(text), R"({"at":[%g,%g,%g],"normal":[0,0,1],"side":[1,0,0],"width":%g,"height":%g})",
                      static_cast<double>(middle.x), static_cast<double>(middle.y), static_cast<double>(middle.z),
                      static_cast<double>(width), static_cast<double>(size.y * 1.5f));
        return std::string(text);
    };

    // With no size it crosses both boxes: four pieces. Just wider than the
    // second box it cuts that one, and the first is left whole.
    const std::vector<u8> before = wem::ReflectBytes(session.Document());
    const commands::CommandResult both = Ok(
        session, "scene_fracture",
        "{" + meshes + R"(,"method":"slices","planes":[{"at":[0,0,)" + std::to_string(middle.z) + R"(],"normal":[0,0,1]}],"dry_run":true})",
        true);
    CHECK(both.data.numberOf("planes") == 1);
    CHECK(both.data.numberOf("pieces") == 4);
    const commands::CommandResult one = Ok(
        session, "scene_fracture",
        "{" + meshes + R"(,"method":"slices","planes":[)" + plane(size.x * 1.5f) + R"(],"dry_run":true})", true);
    CHECK(one.data.numberOf("pieces") == 3);
    CHECK(one.data.numberOf("joined") == 1);
    // One piece made static is one piece static: the first box, which is whole
    // across both of the plane's regions, and shares each with a half of the second.
    const commands::CommandResult fixed = Ok(
        session, "scene_fracture",
        "{" + meshes + R"(,"method":"slices","planes":[)" + plane(size.x * 1.5f) +
            R"(],"statics":{"pieces":[0]},"dry_run":true})",
        true);
    CHECK(fixed.data.numberOf("static") == 1);
    CHECK_FALSE(Call(session, "scene_fracture", "{" + meshes + R"(,"method":"slices","planes":[{"at":[0,0]}]})", true).ok);
    CHECK_FALSE(Call(session, "scene_fracture", "{" + meshes + R"(,"method":"slices","planes":[]})", true).ok);
    CHECK(wem::ReflectBytes(session.Document()) == before);

    // The skeleton cut with it: the pieces' own bones answered, one step, and gone with the fracture.
    const u32 nodes = session.Document().models[session.ModelIndex()].nodes.size();
    const commands::CommandResult made = UndoesWhole(
        session, "scene_fracture",
        "{" + meshes + R"(,"method":"slices","planes":[)" + plane(size.x * 1.5f) + R"(],"cut_skeleton":true,"bake":false})", true);
    CHECK(made.data.numberOf("pieces") == 3);
    CHECK(made.data.numberOf("skeleton_bones") >= 3);
    // The boxes have no ragdoll to cut with it.
    CHECK(made.data.numberOf("ragdoll_bodies") == 0);
    CHECK(made.data.numberOf("ragdoll_joints_cut") == 0);
    const std::string rig = made.data.stringOf("rig");
    REQUIRE(!rig.empty());
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const wem::PhysicsRig* record = nullptr;
    for (const wem::PhysicsRig& r : model.physics.rigs)
        if (r.name == rig)
            record = &r;
    REQUIRE(record != nullptr);
    REQUIRE(record->fracture.has_value());
    CHECK(record->fracture->cutSkeleton);
    CHECK(record->fracture->planeWidths.size() == 1);
    UndoesWhole(session, "scene_unfracture", R"({"rig":")" + rig + R"("})");
    CHECK(session.Document().models[session.ModelIndex()].nodes.size() == nodes);
}

TEST_CASE("Fracture: the whole mesh until the start, as asked, and gone with the fracture", "[mcp][workspaces][fracture]") {
    edit::EditSession session = Classic();
    const std::string box = Ok(session, "mesh_create", R"({"primitive":"box"})").data.stringOf("mesh");
    const std::string meshes = R"("meshes":[")" + box + R"("])";
    // A box rides one bone, so its pieces follow it: auto draws them.
    CHECK(Ok(session, "scene_fracture", "{" + meshes + R"(,"pieces":6,"dry_run":true})", true).data.stringOf("before") ==
          "pieces");
    CHECK_FALSE(Call(session, "scene_fracture", "{" + meshes + R"(,"before":"sometimes"})", true).ok);

    // Asked for, the whole mesh draws behind one gate and the pieces behind another.
    const u32 nodes = session.Document().models[session.ModelIndex()].nodes.size();
    const commands::CommandResult made = UndoesWhole(
        session, "scene_fracture", "{" + meshes + R"(,"pieces":6,"before":"whole","keep_whole":false,"bake":false})", true);
    CHECK(made.data.stringOf("before") == "whole");
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const std::string rig = made.data.stringOf("rig");
    const wem::PhysicsRig* record = nullptr;
    for (const wem::PhysicsRig& r : model.physics.rigs)
        if (r.name == rig)
            record = &r;
    REQUIRE(record != nullptr);
    REQUIRE(record->fracture.has_value());
    CHECK(record->fracture->before == 1);
    // The whole mesh is what draws, so it is kept whatever keep_whole says.
    CHECK(record->fracture->keepWhole);
    REQUIRE(record->fracture->wholeGate < model.nodes.size());
    REQUIRE(record->fracture->piecesGate < model.nodes.size());
    CHECK(model.nodes.nodes[record->fracture->wholeGate].name == rig + "_Whole");
    CHECK(model.nodes.nodes[record->fracture->piecesGate].name == rig + "_Pieces");
    REQUIRE(record->fracture->sources.size() == 1);
    REQUIRE(record->fracture->sources[0] < model.meshes.size());
    for (const wem::MeshSection& section : model.meshes[record->fracture->sources[0]].sections) {
        CHECK(section.profiles != 0);
        CHECK(section.native.value(wem::kSectionVisibilityNode, -1) == record->fracture->wholeGate);
    }

    UndoesWhole(session, "scene_unfracture", R"({"rig":")" + rig + R"("})");
    const wem::Model& back = session.Document().models[session.ModelIndex()];
    CHECK(back.nodes.size() == nodes);
    CHECK(back.physics.rigs.empty());
    REQUIRE(back.meshes.size() == 1);
    for (const wem::MeshSection& section : back.meshes[0].sections)
        CHECK(section.native.find(wem::kSectionVisibilityNode) == nullptr);
}

TEST_CASE("A model merged in as a group, dry run first, then placed", "[mcp][workspaces]") {
    edit::EditSession session = Humanoid();
    const edit::DonorModel donor = edit::DonorFromDocument(physics_fixture::Humanoid(), "Donor", false);
    REQUIRE(donor.ok());
    json::ParseResult dry = json::Parse(R"({"intent":"parts_only","dry_run":true,"plan":{"group":"Twin"}})");
    REQUIRE(dry.ok());
    const std::vector<u8> before = wem::ReflectBytes(session.Document());
    const commands::CommandResult plan = commands::MergeDonor(session, donor, *dry.value);
    INFO(plan.error);
    REQUIRE(plan.ok);
    CHECK(wem::ReflectBytes(session.Document()) == before);
    CHECK(plan.data.find("plan") != nullptr);
    CHECK(plan.data.arrayOf("donor_nodes").size() > 10);
    json::ParseResult run = json::Parse(R"({"intent":"parts_only","plan":{"group":"Twin"},"nodes":{"sword":{"action":"skip"}}})");
    REQUIRE(run.ok());
    session.BeginGroup("MCP: scene_merge");
    const commands::CommandResult merged = commands::MergeDonor(session, donor, *run.value);
    session.EndGroup();
    INFO(merged.error);
    REQUIRE(merged.ok);
    const std::vector<u8> after = wem::ReflectBytes(session.Document());
    CHECK(after != before);
    REQUIRE(session.Undo());
    CHECK(wem::ReflectBytes(session.Document()) == before);
    REQUIRE(session.Redo());
    const std::string group = merged.data.stringOf("group");
    REQUIRE(!group.empty());
    UndoesWhole(session, "scene_place", R"({"group":")" + group + R"(","translate":[40,0,0],"rotate":[0,0,90]})");
    CHECK_FALSE(Call(session, "scene_place", R"({"group":"nobody","translate":[1,0,0]})").ok);
}
