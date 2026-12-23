// ============================================================================
// Copy and Paste of keys and of material layers (EDIT_MODE_REFINEMENT_PLAN.md
// §11.2): what a copy holds, where a paste puts it, in the same model and in
// another, what it leaves out and why, and that each paste is one entry that
// undoes to the byte.
//
// Device-free.
// ============================================================================

#include "edit/anim_channels.h"
#include "edit/anim_edits.h"
#include "edit/anim_events.h"
#include "edit/edit_session.h"
#include "edit/key_clipboard.h"
#include "edit/layer_clipboard.h"

#include <whiteout/models/mdx/structures.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/reflect_bytes.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <string>
#include <algorithm>
#include <utility>
#include <variant>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
using Catch::Approx;

namespace {

mdx::Track<Vector3f> Moves(mdx::InterpolationType interp, std::vector<u32> times, std::vector<Vector3f> keys) {
    mdx::Track<Vector3f> track;
    track.isUsed = true;
    track.interpolationType = interp;
    track.keyCount = times.size();
    track.timestamps = std::move(times);
    track.keys_data = std::move(keys);
    return track;
}

/// Stand [0,1000] and Walk [2000,3000]; "arm" keys a Hermite move in Stand,
/// "leg" and "tail" nothing. Two materials: a stack of two layers over two
/// textures, and one layer.
wem::Document Model(const std::string& texture = "textures/body.blp") {
    mdx::Model model;
    model.version = 800;
    model.modelName = "clip";
    for (const auto& [name, start] : {std::pair{"Stand", 0u}, std::pair{"Walk", 2000u}}) {
        mdx::Sequence sequence;
        sequence.name = name;
        sequence.intervalStart = start;
        sequence.intervalEnd = start + 1000;
        model.sequences.push_back(sequence);
    }
    for (const std::string& path : {texture, std::string("textures/glow.blp")}) {
        mdx::Texture entry;
        entry.fileName = path;
        model.textures.push_back(entry);
    }
    const auto layer = [](u32 textureId, mdx::Layer::FilterMode mode) {
        mdx::Layer out;
        out.filterMode = mode;
        out.textureId = textureId;
        out.textureAnimationId = 0xFFFFFFFF;
        return out;
    };
    mdx::Material stack;
    stack.layers = {layer(0, mdx::Layer::FilterMode::None), layer(1, mdx::Layer::FilterMode::Additive)};
    mdx::Material plain;
    plain.layers = {layer(0, mdx::Layer::FilterMode::None)};
    model.materials = {stack, plain};
    for (u32 g = 0; g < 2; ++g) {
        mdx::Geoset geoset;
        geoset.vertexPositions = {Vector3f{0, 0, 0}, Vector3f{1, 0, 0}, Vector3f{1, 1, 0}};
        geoset.vertexNormals = {Vector3f{0, 0, 1}, Vector3f{0, 0, 1}, Vector3f{0, 0, 1}};
        geoset.textureCoordinateSets.push_back({Vector2f{0, 0}, Vector2f{1, 0}, Vector2f{1, 1}});
        geoset.faces = {0, 1, 2};
        geoset.materialId = g;
        model.geosets.push_back(geoset);
    }
    u32 id = 0;
    for (const char* name : {"arm", "leg", "tail"}) {
        mdx::Bone bone;
        bone.node.name = name;
        bone.node.objectId = id++;
        bone.node.parentId = mdx::Node::NO_PARENT;
        if (id == 1)
            bone.node.translationTracks =
                Moves(mdx::InterpolationType::Hermite, {200, 500, 800},
                      {Vector3f{1, 0, 0}, Vector3f{9, 0, 0}, Vector3f{8, 0, 0}, Vector3f{2, 0, 0}, Vector3f{7, 0, 0},
                       Vector3f{6, 0, 0}, Vector3f{3, 0, 0}, Vector3f{5, 0, 0}, Vector3f{4, 0, 0}});
        model.bones.push_back(bone);
        model.pivotPoints.push_back(Vector3f{static_cast<f32>(id), 0, 0});
    }
    wem::Result<wem::Document> result = wem::MdxConverter{}.fromMdx(model);
    REQUIRE(result.ok());
    return std::move(*result.value);
}

edit::EditSession Session(const std::string& texture = "textures/body.blp") {
    return edit::EditSession(Model(texture), wem::ProfileId::Wc3Classic);
}

u32 Clip(const edit::EditSession& session, const std::string& name) {
    const wem::Document& document = session.Document();
    for (u32 c = 0; c < document.clips.size(); ++c)
        if (document.clips[c].name == name)
            return c;
    return wem::kInvalidIndex;
}

std::vector<edit::KeyRef> KeysOf(const edit::EditSession& session, u32 clip, u32 node) {
    const wem::AnimChannel* channel = edit::TrsChannel(session.Document().models[0], node, edit::kTrsTranslation);
    std::vector<edit::KeyRef> keys;
    if (channel)
        for (const u32 ms : edit::KeyTimes(session.Document(), clip, channel->id))
            keys.push_back({channel->id, ms});
    return keys;
}

std::vector<u32> Times(const edit::EditSession& session, u32 clip, u32 node) {
    std::vector<u32> times;
    for (const edit::KeyRef& key : KeysOf(session, clip, node))
        times.push_back(key.ms);
    return times;
}

/// Whether @p node still has "arm"'s own keys: an animation's first edit gives
/// a track of an imported one a key at each end too (`edit::Detach`).
bool KeepsOwn(const edit::EditSession& session, u32 clip, u32 node) {
    const std::vector<u32> times = Times(session, clip, node);
    const std::vector<u32> own{200, 500, 800};
    return std::includes(times.begin(), times.end(), own.begin(), own.end());
}

edit::KeyPasteOutcome Paste(edit::EditSession& session, u32 clip, u32 ms, const edit::KeyClipboard& from,
                            std::vector<u32> nodes) {
    return edit::PasteKeys(session.Document(), 0, clip, ms, from, {session.Serial(), nodes, {}, 0});
}

const wem::native::MdxMaterial& Block(const edit::EditSession& session, u32 material) {
    return std::get<wem::native::MdxMaterial>(
        session.Document().models[0].setFor(wem::ProfileId::Wc3Classic)->materials[material].Native());
}

} // namespace

TEST_CASE("copied keys land at the playhead of another animation with their own tangents", "[clipboard]") {
    edit::EditSession session = Session();
    const u32 stand = Clip(session, "Stand"), walk = Clip(session, "Walk");
    const std::vector<edit::KeyRef> keys = KeysOf(session, stand, 0);
    REQUIRE(keys.size() == 3);
    const edit::KeyClipboard copied = edit::CopyKeysToClipboard(session.Document(), 0, stand, keys, {}, session.Serial());
    REQUIRE(copied.Count() == 3);
    // From the earliest of them.
    CHECK(copied.tracks[0].keys.times.front() == 0.0f);
    const std::vector<u8> before = wem::ReflectBytes(session.Document());

    edit::KeyPasteOutcome pasted = Paste(session, walk, 100, copied, {0});
    REQUIRE(pasted.refusal == edit::KeyPasteRefusal::None);
    CHECK(pasted.Count() == 3);
    CHECK(pasted.nodes == std::vector<u32>{0});
    REQUIRE(session.Commit(std::move(pasted.edit)));
    // The first key of a track away from 0 brings the one at 0 every first key does.
    CHECK(Times(session, walk, 0) == std::vector<u32>{0, 100, 400, 700});
    for (const auto& [from, to] : {std::pair{200u, 100u}, std::pair{500u, 400u}, std::pair{800u, 700u}}) {
        const auto was = edit::ReadKey(session.Document(), 0, stand, {keys[0].channel, from});
        const auto now = edit::ReadKey(session.Document(), 0, walk, {keys[0].channel, to});
        REQUIRE(was);
        REQUIRE(now);
        CHECK(now->controller == edit::Controller::Hermite);
        CHECK(now->value == was->value);
        CHECK(now->in == was->in);
        CHECK(now->out == was->out);
    }
    REQUIRE(session.Undo());
    CHECK(wem::ReflectBytes(session.Document()) == before);
}

TEST_CASE("one node's keys go on every picked node, and an unkeyed one takes their controller", "[clipboard]") {
    edit::EditSession session = Session();
    const u32 stand = Clip(session, "Stand");
    const edit::KeyClipboard copied = edit::CopyKeysToClipboard(session.Document(), 0, stand, KeysOf(session, stand, 0),
                                                                {}, session.Serial());
    const std::vector<u8> before = wem::ReflectBytes(session.Document());
    edit::KeyPasteOutcome pasted = Paste(session, stand, 0, copied, {1, 2});
    REQUIRE(pasted.refusal == edit::KeyPasteRefusal::None);
    CHECK(pasted.Count() == 6);
    CHECK(pasted.nodes == std::vector<u32>{1, 2});
    REQUIRE(session.Commit(std::move(pasted.edit)));
    for (const u32 node : {1u, 2u}) {
        CHECK(Times(session, stand, node) == std::vector<u32>{0, 300, 600});
        const wem::AnimChannel* channel = edit::TrsChannel(session.Document().models[0], node, edit::kTrsTranslation);
        REQUIRE(channel);
        CHECK(edit::ControllerOf(session.Document(), 0, *channel) == edit::Controller::Hermite);
    }
    // The one copied from is as it was.
    CHECK(KeepsOwn(session, stand, 0));
    REQUIRE(session.Undo());
    CHECK(wem::ReflectBytes(session.Document()) == before);
}

TEST_CASE("a paste replaces the key it lands on, keeps the ones between and leaves out what falls past the end",
          "[clipboard]") {
    edit::EditSession session = Session();
    const u32 stand = Clip(session, "Stand");
    const std::vector<edit::KeyRef> keys = KeysOf(session, stand, 0);
    const edit::KeyClipboard copied =
        edit::CopyKeysToClipboard(session.Document(), 0, stand, keys, {}, session.Serial());
    edit::KeyPasteOutcome pasted = Paste(session, stand, 500, copied, {0});
    CHECK(pasted.past == 1);
    CHECK(pasted.Count() == 2);
    REQUIRE(session.Commit(std::move(pasted.edit)));
    CHECK(KeepsOwn(session, stand, 0));
    // The first copied key, at 200, is what stands at 500 now.
    const auto at = edit::ReadKey(session.Document(), 0, stand, {keys[0].channel, 500});
    const auto first = edit::ReadKey(session.Document(), 0, stand, {keys[0].channel, 200});
    REQUIRE((at && first));
    CHECK(at->value == first->value);

    CHECK(Paste(session, stand, 2000, copied, {0}).refusal == edit::KeyPasteRefusal::Past);
    CHECK(Paste(session, stand, 0, {}, {0}).refusal == edit::KeyPasteRefusal::Empty);
    CHECK(Paste(session, 99, 0, copied, {0}).refusal == edit::KeyPasteRefusal::NoClip);
}

TEST_CASE("keys go into another model by their node's name", "[clipboard]") {
    edit::EditSession source = Session();
    edit::EditSession target = Session();
    const u32 stand = Clip(source, "Stand");
    const edit::KeyClipboard copied =
        edit::CopyKeysToClipboard(source.Document(), 0, stand, KeysOf(source, stand, 0), {}, source.Serial());
    // Nothing picked there: the node of that name.
    edit::KeyPasteOutcome pasted = Paste(target, Clip(target, "Walk"), 0, copied, {});
    REQUIRE(pasted.refusal == edit::KeyPasteRefusal::None);
    CHECK(pasted.nodes == std::vector<u32>{0});
    CHECK(target.Commit(std::move(pasted.edit)));

    target.Document().models[0].nodes.nodes[0].name = "other";
    pasted = Paste(target, Clip(target, "Walk"), 0, copied, {});
    CHECK(pasted.refusal == edit::KeyPasteRefusal::NoTrack);
    CHECK(pasted.unplaced == 3);
    // A model that keys its bones another way takes no turn or move of this one's.
    target.Document().models[0].nodes.rig = wem::RigConvention::ExplicitBind;
    CHECK(Paste(target, Clip(target, "Walk"), 0, copied, {0}).refusal == edit::KeyPasteRefusal::Rig);
}

TEST_CASE("layers go into another material, and bring the textures another model lacks", "[clipboard]") {
    edit::EditSession session = Session();
    constexpr wem::ProfileId kClassic = wem::ProfileId::Wc3Classic;
    const std::vector<u32> both{0, 1};
    const edit::LayerClipboard copied = edit::CopyLayersToClipboard(session.Document(), Block(session, 0), both);
    REQUIRE(copied.layers.size() == 2);
    CHECK(copied.textures.size() == 2);
    const std::vector<u8> before = wem::ReflectBytes(session.Document());

    edit::LayerPasteOutcome pasted = edit::PasteLayers(session.Document(), 0, kClassic, 1, 0, copied);
    REQUIRE(pasted.refusal == edit::LayerPasteRefusal::None);
    CHECK(pasted.made == std::vector<u32>{1, 2});
    CHECK(pasted.remap == std::vector<u32>{0});
    // The same model has both files.
    CHECK(pasted.edit.textures.empty());
    REQUIRE(session.Commit(std::move(pasted.edit)));
    REQUIRE(Block(session, 1).layers.size() == 3);
    CHECK(edit::ColourMapOfLayer(Block(session, 1).layers[2]) == edit::ColourMapOfLayer(Block(session, 0).layers[1]));
    CHECK(Block(session, 1).layers[2].filterMode == Block(session, 0).layers[1].filterMode);
    REQUIRE(session.Undo());
    CHECK(wem::ReflectBytes(session.Document()) == before);

    // Another model names one of the two files.
    edit::EditSession other = Session("textures/other.blp");
    const usize textures = other.Document().textures.size();
    const std::vector<u8> untouched = wem::ReflectBytes(other.Document());
    pasted = edit::PasteLayers(other.Document(), 0, kClassic, 1, 0, copied);
    REQUIRE(pasted.refusal == edit::LayerPasteRefusal::None);
    REQUIRE(other.Commit(std::move(pasted.edit)));
    REQUIRE(other.Document().textures.size() == textures + 1);
    CHECK(other.Document().textures.back().path == "textures/body.blp");
    CHECK(edit::ColourMapOfLayer(Block(other, 1).layers[1]) == textures);
    REQUIRE(other.Undo());
    CHECK(wem::ReflectBytes(other.Document()) == untouched);
}

TEST_CASE("a layer the material cannot draw is refused, and says which way", "[clipboard]") {
    edit::EditSession session = Session();
    constexpr wem::ProfileId kClassic = wem::ProfileId::Wc3Classic;
    CHECK(edit::PasteLayers(session.Document(), 0, kClassic, 0, 0, {}).refusal == edit::LayerPasteRefusal::Empty);
    edit::LayerClipboard hd = edit::CopyLayersToClipboard(session.Document(), Block(session, 0), std::vector<u32>{0});
    hd.layers[0].isHd = true;
    const std::vector<u8> before = wem::ReflectBytes(session.Document());
    CHECK(edit::PasteLayers(session.Document(), 0, kClassic, 0, 0, hd).refusal == edit::LayerPasteRefusal::Shader);
    edit::LayerClipboard starcraft;
    starcraft.m3 = wem::native::M3TextureLayer{};
    CHECK(edit::PasteLayers(session.Document(), 0, kClassic, 0, 0, starcraft).refusal == edit::LayerPasteRefusal::Game);
    CHECK(edit::PasteM3Layer(session.Document(), 0, kClassic, 0, 0, starcraft).refusal ==
          edit::LayerPasteRefusal::Game);
    CHECK(wem::ReflectBytes(session.Document()) == before);
}
