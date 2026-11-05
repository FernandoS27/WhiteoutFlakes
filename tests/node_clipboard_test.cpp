// Copy and Paste in Nodes and in Mesh, between two models (edit/node_clipboard.h).
//
// Two v1100 files built here and read through the importer, pasted between
// through `EditSession` as Ctrl+V pastes. The oracle is the file the game
// reads: the target exported after the paste, its emitter's texture and its
// ribbon's material named by FILE, never by an index that happens to line up
// in both models. Every undo is `SameReflected` over the whole document.

#include "edit/edit_session.h"
#include "edit/node_clipboard.h"

#include <whiteout/models/mdx/structures.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/reflect_bytes.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <string>
#include <utility>
#include <variant>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
namespace mdx = ::whiteout::mdx;

namespace {

template <class T>
mdx::Track<T> MakeTrack(std::vector<u32> times, std::vector<T> values) {
    mdx::Track<T> track;
    track.isUsed = true;
    track.interpolationType = mdx::InterpolationType::Linear;
    track.keyCount = times.size();
    track.timestamps = std::move(times);
    track.keys_data = std::move(values);
    return track;
}

mdx::Layer Layer(u32 texture) {
    mdx::Layer layer;
    layer.filterMode = mdx::Layer::FilterMode::Blend;
    layer.textureAnimationId = 0xFFFFFFFF;
    mdx::Layer::SubTexture sub;
    sub.textureId = texture;
    layer.subTextures.push_back(sub);
    return layer;
}

mdx::Geoset GeosetOn(u32 material) {
    mdx::Geoset geoset;
    geoset.vertexPositions = {Vector3f{0, 0, 0}, Vector3f{1, 0, 0}, Vector3f{1, 1, 0}};
    geoset.vertexNormals = {Vector3f{0, 0, 1}, Vector3f{0, 0, 1}, Vector3f{0, 0, 1}};
    geoset.textureCoordinateSets.push_back({Vector2f{0, 0}, Vector2f{1, 0}, Vector2f{1, 1}});
    geoset.faces = {0, 1, 2};
    geoset.materialId = material;
    return geoset;
}

mdx::Texture Texture(const char* name) {
    mdx::Texture texture;
    texture.fileName = name;
    return texture;
}

mdx::Bone Bone(const char* name, u32 id, u32 parent) {
    mdx::Bone bone;
    bone.node.name = name;
    bone.node.objectId = id;
    bone.node.parentId = parent;
    return bone;
}

mdx::Sequence Sequence(const char* name, u32 start, u32 end) {
    mdx::Sequence sequence;
    sequence.name = name;
    sequence.intervalStart = start;
    sequence.intervalEnd = end;
    return sequence;
}

/// The donor: a head bone with a fire emitter (texture 1) keyed in Stand and
/// Walk, and a trail ribbon (material 1, texture 2) whose alpha runs on a
/// global sequence. Texture 0 and material 0 are the body's, which nothing
/// copied uses.
mdx::Model Source() {
    mdx::Model model;
    model.version = 1100;
    model.modelName = "source";
    model.sequences = {Sequence("Stand", 0, 1000), Sequence("Walk", 2000, 3000)};
    model.globalSequences = {1500};
    model.textures = {Texture("textures/body.blp"), Texture("textures/fire.blp"), Texture("textures/trail.blp")};
    mdx::Material body;
    body.layers.push_back(Layer(0));
    mdx::Material trail;
    trail.layers.push_back(Layer(2));
    model.materials = {body, trail};
    model.bones = {Bone("root", 0, mdx::Node::NO_PARENT), Bone("head", 1, 0)};

    mdx::ParticleEmitter2 fire;
    fire.node.name = "Fire";
    fire.node.objectId = 2;
    fire.node.parentId = 1;
    fire.textureId = 1;
    fire.visibilityTracks = MakeTrack<f32>({0, 500, 2000, 2500}, {1.0f, 0.0f, 1.0f, 0.0f});
    model.particleEmitters2.push_back(fire);

    mdx::RibbonEmitter ribbon;
    ribbon.node.name = "Trail";
    ribbon.node.objectId = 3;
    ribbon.node.parentId = 1;
    ribbon.materialId = 1;
    ribbon.rows = 1;
    ribbon.columns = 1;
    ribbon.alphaTracks = MakeTrack<f32>({0, 750}, {1.0f, 0.0f});
    ribbon.alphaTracks.globalSequenceId = 0;
    model.ribbonEmitters.push_back(ribbon);

    model.pivotPoints = {Vector3f{0, 0, 0}, Vector3f{0, 0, 50}, Vector3f{0, 0, 60}, Vector3f{0, 0, 55}};
    model.geosets.push_back(GeosetOn(0));
    return model;
}

/// The target: its own head, higher; a shorter Stand and no Walk; the fire's
/// texture already, under the same file, and none of the trail's.
mdx::Model Target() {
    mdx::Model model;
    model.version = 1100;
    model.modelName = "target";
    model.sequences = {Sequence("Stand", 0, 800)};
    model.textures = {Texture("textures/other.blp"), Texture("textures/fire.blp")};
    mdx::Material body;
    body.layers.push_back(Layer(0));
    model.materials = {body};
    model.bones = {Bone("root", 0, mdx::Node::NO_PARENT), Bone("head", 1, 0)};
    model.pivotPoints = {Vector3f{0, 0, 0}, Vector3f{0, 0, 80}};
    model.geosets.push_back(GeosetOn(0));
    return model;
}

wem::Document Convert(const mdx::Model& model) {
    const wem::MdxConverter converter;
    wem::Result<wem::Document> result = converter.fromMdx(model);
    REQUIRE(result.ok());
    return std::move(*result.value);
}

mdx::Model Export(const wem::Document& document) {
    const wem::MdxConverter converter;
    wem::Result<mdx::Model> out = converter.toMdx(document, wem::ProfileId::Wc3Reforged, 1100);
    REQUIRE(out.ok());
    return std::move(*out.value);
}

std::string Normalised(std::string path) {
    for (char& c : path)
        c = c == '\\' ? '/' : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return path;
}

u32 NodeNamed(const edit::EditSession& session, const std::string& name) {
    const wem::NodeTree& tree = session.Document().models[0].nodes;
    for (u32 n = 0; n < tree.size(); ++n)
        if (tree.nodes[n].name == name)
            return n;
    return wem::kInvalidNode;
}

/// What the exported file's texture @p id names.
std::string FileOf(const mdx::Model& model, u32 id) {
    return id < model.textures.size() ? Normalised(model.textures[id].fileName) : std::string("?");
}

u32 LayerTexture(const mdx::Layer& layer) {
    return layer.subTextures.empty() ? layer.textureId : layer.subTextures.front().textureId;
}

struct Pair {
    edit::EditSession source{Convert(Source()), wem::ProfileId::Wc3Reforged};
    edit::EditSession target{Convert(Target()), wem::ProfileId::Wc3Reforged};

    Pair() {
        REQUIRE(edit::CopyToClipboard(source, {NodeNamed(source, "Fire"), NodeNamed(source, "Trail")}));
    }
};

/// A blade from z 40 to 70 beside the hand, every vertex on matrix 2.
mdx::Geoset Blade() {
    mdx::Geoset geoset;
    geoset.vertexPositions = {Vector3f{10, 0, 40}, Vector3f{12, 0, 40}, Vector3f{12, 0, 70}, Vector3f{10, 0, 70}};
    geoset.vertexNormals.assign(4, Vector3f{0, -1, 0});
    geoset.textureCoordinateSets.push_back({Vector2f{0, 0}, Vector2f{1, 0}, Vector2f{1, 1}, Vector2f{0, 1}});
    geoset.faces = {0, 1, 2, 0, 2, 3};
    geoset.vertexGroups = {0, 0, 0, 0};
    geoset.matrixGroups = {1};
    geoset.matrixIndices = {2};
    geoset.materialId = 1;
    return geoset;
}

/// A body on the root and a sword (material 1, texture 1) skinned to the hand,
/// two bones below the root; Stand lifts the hand 10 at 500.
mdx::Model SwordSource() {
    mdx::Model model;
    model.version = 1100;
    model.modelName = "swordsman";
    model.sequences = {Sequence("Stand", 0, 1000)};
    model.textures = {Texture("textures/body.blp"), Texture("textures/sword.blp")};
    mdx::Material body;
    body.layers.push_back(Layer(0));
    mdx::Material blade;
    blade.layers.push_back(Layer(1));
    model.materials = {body, blade};
    model.bones = {Bone("root", 0, mdx::Node::NO_PARENT), Bone("arm", 1, 0), Bone("hand", 2, 1)};
    model.bones[2].node.translationTracks =
        MakeTrack<Vector3f>({0, 500}, {Vector3f{0, 0, 0}, Vector3f{0, 0, 10}});
    model.pivotPoints = {Vector3f{0, 0, 0}, Vector3f{0, 0, 50}, Vector3f{10, 0, 50}};
    mdx::Geoset torso = GeosetOn(0);
    torso.vertexGroups = {0, 0, 0};
    torso.matrixGroups = {1};
    torso.matrixIndices = {0};
    model.geosets = {torso, Blade()};
    return model;
}

/// The model's mesh with @p faces faces.
u32 MeshWithFaces(const wem::Model& model, u32 faces) {
    for (u32 m = 0; m < model.meshes.size(); ++m)
        if (model.meshes[m].faceCount() == faces)
            return m;
    return wem::kInvalidIndex;
}

const mdx::Bone* BoneWithId(const mdx::Model& model, u32 id) {
    for (const mdx::Bone& bone : model.bones)
        if (bone.node.objectId == id)
            return &bone;
    return nullptr;
}

/// The bone the exported geoset's one matrix names.
const mdx::Bone& OneBoneOf(const mdx::Model& model, const mdx::Geoset& geoset) {
    REQUIRE(geoset.matrixIndices.size() == 1);
    const mdx::Bone* bone = BoneWithId(model, geoset.matrixIndices.front());
    REQUIRE(bone != nullptr);
    return *bone;
}

/// The sword copied from the swordsman, for the target of the node tests:
/// one with a root and a head, no hand.
struct Swords {
    edit::EditSession source{Convert(SwordSource()), wem::ProfileId::Wc3Reforged};
    edit::EditSession target{Convert(Target()), wem::ProfileId::Wc3Reforged};
    u32 sword = wem::kInvalidIndex;

    Swords() {
        const wem::Model& model = source.Document().models[0];
        sword = MeshWithFaces(model, 2);
        REQUIRE(sword != wem::kInvalidIndex);
        edit::NodeClipboard clip =
            edit::CopyMeshesToClipboard(source.Document(), 0, {{sword, model.meshes[sword]}}, source.Serial());
        REQUIRE(clip.HasMeshes());
        edit::SharedNodeClipboard() = std::move(clip);
    }

    edit::PasteOutcome Paste(edit::PasteBones bones) {
        edit::PasteOptions options;
        options.bones = bones;
        options.assigned = edit::GuessBones(edit::SharedNodeClipboard(), target.Document(), 0);
        return edit::Paste(target, edit::SharedNodeClipboard(), options);
    }
};

} // namespace

TEST_CASE("the clipboard holds the nodes and only what they draw with", "[clipboard]") {
    Pair p;
    const edit::NodeClipboard& clip = edit::SharedNodeClipboard();
    const wem::Model& kept = clip.document.models.front();
    CHECK(kept.nodes.size() == 2);
    // The trail's slot alone, and the fire's and the trail's textures: the
    // body's material and texture stay behind.
    REQUIRE(kept.materialSlots.size() == 1);
    std::vector<std::string> files;
    for (const wem::TextureRef& texture : clip.document.textures)
        files.push_back(Normalised(texture.path));
    std::sort(files.begin(), files.end());
    CHECK(files == std::vector<std::string>{"textures/fire.blp", "textures/trail.blp"});
    // A paste back home asks nothing; one into another model does.
    CHECK_FALSE(edit::PasteAsks(clip, p.source.Serial(), 0));
    CHECK(edit::PasteAsks(clip, p.target.Serial(), 0));
}

TEST_CASE("pasted with their materials, the emitters draw what they drew", "[clipboard]") {
    Pair p;
    const wem::Document before = p.target.Document();
    const edit::PasteOutcome outcome =
        edit::PasteNodes(p.target, edit::SharedNodeClipboard(), edit::PasteMaterials::Copy);
    REQUIRE(outcome.ok);
    CHECK(outcome.made.size() == 2);
    CHECK(outcome.textures == 1); // the trail's; the fire's is shared
    CHECK(outcome.slots == 1);
    CHECK(outcome.loops == 1); // the ribbon's global sequence
    CHECK(outcome.keysLeft >= 1); // Walk, which the target has none of
    CHECK(p.target.Selection().Nodes() == outcome.made);

    const mdx::Model out = Export(p.target.Document());
    REQUIRE(out.particleEmitters2.size() == 1);
    REQUIRE(out.ribbonEmitters.size() == 1);
    const mdx::ParticleEmitter2& fire = out.particleEmitters2.front();
    const mdx::RibbonEmitter& trail = out.ribbonEmitters.front();
    CHECK(fire.node.name == "Fire");
    CHECK(FileOf(out, fire.textureId) == "textures/fire.blp");
    REQUIRE(trail.materialId < out.materials.size());
    CHECK(FileOf(out, LayerTexture(out.materials[trail.materialId].layers.front())) == "textures/trail.blp");
    CHECK(out.textures.size() == 3);

    // Under the target's head, where it stood in its own model.
    u32 head = ~0u;
    for (const mdx::Bone& bone : out.bones)
        if (bone.node.name == "head")
            head = bone.node.objectId;
    CHECK(fire.node.parentId == head);
    CHECK(trail.node.parentId == head);
    REQUIRE(fire.node.objectId < out.pivotPoints.size());
    CHECK(out.pivotPoints[fire.node.objectId].z == Catch::Approx(60.0f).margin(1e-4));

    // Its keys in Stand, cut at the target's shorter end; the ribbon's alpha on
    // a global sequence of its length.
    // The paste moves no window of the target's.
    const mdx::Model unpasted = Export(before);
    REQUIRE(out.sequences.size() == unpasted.sequences.size());
    for (usize s = 0; s < out.sequences.size(); ++s) {
        CHECK(out.sequences[s].intervalStart == unpasted.sequences[s].intervalStart);
        CHECK(out.sequences[s].intervalEnd == unpasted.sequences[s].intervalEnd);
    }
    REQUIRE(out.sequences.size() == 1);
    const mdx::Sequence& stand = out.sequences.front();
    REQUIRE(stand.intervalEnd - stand.intervalStart == 800);
    CHECK(fire.visibilityTracks.keyCount >= 2);
    for (const u32 t : fire.visibilityTracks.timestamps) {
        CHECK(t >= stand.intervalStart);
        CHECK(t <= stand.intervalEnd);
    }
    REQUIRE(trail.alphaTracks.globalSequenceId < out.globalSequences.size());
    CHECK(out.globalSequences[trail.alphaTracks.globalSequenceId] == 1500);

    const wem::Document after = p.target.Document();
    REQUIRE(p.target.Undo());
    CHECK(wem::SameReflected(p.target.Document(), before));
    REQUIRE(p.target.Redo());
    CHECK(wem::SameReflected(p.target.Document(), after));
}

TEST_CASE("a second paste shares the first one's material, texture and loop", "[clipboard]") {
    Pair p;
    REQUIRE(edit::PasteNodes(p.target, edit::SharedNodeClipboard(), edit::PasteMaterials::Copy).ok);
    const usize slots = p.target.Document().models[0].materialSlots.size();
    const edit::PasteOutcome again =
        edit::PasteNodes(p.target, edit::SharedNodeClipboard(), edit::PasteMaterials::Copy);
    REQUIRE(again.ok);
    CHECK(again.slots == 0);
    CHECK(again.textures == 0);
    CHECK(again.loops == 0);
    CHECK(p.target.Document().models[0].materialSlots.size() == slots);
    CHECK(NodeNamed(p.target, "Fire01") != wem::kInvalidNode);
}

TEST_CASE("pasted without their materials, they take the target's of the same name", "[clipboard]") {
    Pair p;
    const usize textures = p.target.Document().textures.size();
    const usize slots = p.target.Document().models[0].materialSlots.size();
    const edit::PasteOutcome outcome =
        edit::PasteNodes(p.target, edit::SharedNodeClipboard(), edit::PasteMaterials::Link);
    REQUIRE(outcome.ok);
    CHECK(p.target.Document().textures.size() == textures);
    CHECK(p.target.Document().models[0].materialSlots.size() == slots);
    // The fire's file the target has; the trail's material it has none of.
    CHECK(outcome.unlinked == 1);
    const wem::NodeTree& tree = p.target.Document().models[0].nodes;
    const auto& fire = std::get<wem::Wc3ParticleEmitter2Payload>(tree.nodes[NodeNamed(p.target, "Fire")].payload);
    REQUIRE(fire.texture < p.target.Document().textures.size());
    CHECK(Normalised(p.target.Document().textures[fire.texture].path) == "textures/fire.blp");
    const auto& trail = std::get<wem::Wc3RibbonEmitterPayload>(tree.nodes[NodeNamed(p.target, "Trail")].payload);
    CHECK(trail.materialSlot == wem::kInvalidIndex);
}

TEST_CASE("pasted back home, every link is the source's", "[clipboard]") {
    Pair p;
    const wem::Document& document = p.source.Document();
    const usize textures = document.textures.size();
    const usize slots = document.models[0].materialSlots.size();
    const u32 fireAt = NodeNamed(p.source, "Fire");
    const u32 trailAt = NodeNamed(p.source, "Trail");
    const edit::PasteOutcome outcome =
        edit::PasteNodes(p.source, edit::SharedNodeClipboard(), edit::PasteMaterials::Copy);
    REQUIRE(outcome.ok);
    CHECK(document.textures.size() == textures);
    CHECK(document.models[0].materialSlots.size() == slots);
    const wem::NodeTree& tree = document.models[0].nodes;
    const u32 fire = NodeNamed(p.source, "Fire01");
    const u32 trail = NodeNamed(p.source, "Trail01");
    REQUIRE(fire != wem::kInvalidNode);
    REQUIRE(trail != wem::kInvalidNode);
    CHECK(tree.nodes[fire].parent == tree.nodes[fireAt].parent);
    CHECK(std::get<wem::Wc3ParticleEmitter2Payload>(tree.nodes[fire].payload).texture ==
          std::get<wem::Wc3ParticleEmitter2Payload>(tree.nodes[fireAt].payload).texture);
    CHECK(std::get<wem::Wc3RibbonEmitterPayload>(tree.nodes[trail].payload).materialSlot ==
          std::get<wem::Wc3RibbonEmitterPayload>(tree.nodes[trailAt].payload).materialSlot);
    CHECK(tree.nodes[fire].local.translation.z == Catch::Approx(tree.nodes[fireAt].local.translation.z));
}

TEST_CASE("one emitter pasted three times back home is four that draw and play alike", "[clipboard]") {
    edit::EditSession session{Convert(Source()), wem::ProfileId::Wc3Reforged};
    REQUIRE(edit::CopyToClipboard(session, {NodeNamed(session, "Fire")}));
    REQUIRE_FALSE(edit::PasteAsks(edit::SharedNodeClipboard(), session.Serial(), 0));
    const wem::Document before = session.Document();
    for (int i = 0; i < 3; ++i) {
        const edit::PasteOutcome outcome =
            edit::PasteNodes(session, edit::SharedNodeClipboard(), edit::PasteMaterials::Link);
        REQUIRE(outcome.ok);
        CHECK(outcome.made.size() == 1);
        CHECK(outcome.slots + outcome.textures + outcome.loops + outcome.keysLeft + outcome.unlinked == 0);
    }
    CHECK(session.Document().textures.size() == before.textures.size());

    const mdx::Model out = Export(session.Document());
    const mdx::Model unpasted = Export(before);
    REQUIRE(out.particleEmitters2.size() == 4);
    const mdx::ParticleEmitter2& source = unpasted.particleEmitters2.front();
    std::vector<std::string> names;
    for (const mdx::ParticleEmitter2& fire : out.particleEmitters2) {
        names.push_back(fire.node.name);
        CHECK(FileOf(out, fire.textureId) == "textures/fire.blp");
        CHECK(fire.node.parentId == source.node.parentId);
        REQUIRE(fire.node.objectId < out.pivotPoints.size());
        CHECK(out.pivotPoints[fire.node.objectId].z == Catch::Approx(60.0f).margin(1e-4));
        // The source's keys in Stand and in Walk; a copy's are off the window,
        // so it keys each edge as well, with what the source shows there.
        const mdx::Track<f32>& keys = fire.visibilityTracks;
        const mdx::Track<f32>& from = source.visibilityTracks;
        for (usize k = 0; k < from.timestamps.size(); ++k) {
            const auto at = std::find(keys.timestamps.begin(), keys.timestamps.end(), from.timestamps[k]);
            REQUIRE(at != keys.timestamps.end());
            CHECK(keys.keys_data[at - keys.timestamps.begin()] == from.keys_data[k]);
        }
        for (const u32 t : keys.timestamps) {
            const bool edge = std::any_of(out.sequences.begin(), out.sequences.end(), [&](const mdx::Sequence& s) {
                return t == s.intervalStart || t == s.intervalEnd;
            });
            CHECK((edge || std::find(from.timestamps.begin(), from.timestamps.end(), t) != from.timestamps.end()));
        }
    }
    std::sort(names.begin(), names.end());
    CHECK(std::unique(names.begin(), names.end()) == names.end());

    // A paste a step.
    REQUIRE(session.Undo());
    CHECK(Export(session.Document()).particleEmitters2.size() == 3);
    REQUIRE(session.Undo());
    REQUIRE(session.Undo());
    CHECK(wem::SameReflected(session.Document(), before));
}

TEST_CASE("a paste between a pivot rig and an explicit one is refused, writing nothing", "[clipboard]") {
    Pair p;
    p.target.Document().models[0].nodes.rig = wem::RigConvention::ExplicitBind;
    const wem::Document before = p.target.Document();
    const edit::PasteOutcome outcome =
        edit::PasteNodes(p.target, edit::SharedNodeClipboard(), edit::PasteMaterials::Copy);
    CHECK_FALSE(outcome.ok);
    CHECK(std::string(outcome.refusal) == "node.paste.refused.rig");
    CHECK(wem::SameReflected(p.target.Document(), before));
}

// ---- Copy and Paste in Mesh -------------------------------------------------

TEST_CASE("a mesh copy holds the mesh, the chain it rides and what it draws with", "[clipboard][mesh]") {
    Swords s;
    const edit::NodeClipboard& clip = edit::SharedNodeClipboard();
    const wem::Model& kept = clip.document.models.front();
    REQUIRE(kept.meshes.size() == 1);
    // The hand and every node above it; the body's material and texture stay.
    std::vector<std::string> names;
    for (const wem::Node& node : kept.nodes.nodes)
        names.push_back(node.name);
    CHECK(names == std::vector<std::string>{"root", "arm", "hand"});
    const std::vector<u32> bones = edit::MeshBones(clip);
    REQUIRE(bones.size() == 1);
    CHECK(kept.nodes.nodes[bones.front()].name == "hand");
    CHECK(kept.materialSlots.size() == 1);
    REQUIRE(clip.document.textures.size() == 1);
    CHECK(Normalised(clip.document.textures.front().path) == "textures/sword.blp");
    // Back home it asks nothing; into a model it has no hand of, Copy first,
    // and the target's nearest bone for Assign.
    CHECK_FALSE(edit::PasteAsks(clip, s.source.Serial(), 0));
    CHECK(edit::PasteAsks(clip, s.target.Serial(), 0));
    CHECK(edit::DefaultBones(clip, s.target.Document(), 0) == edit::PasteBones::Copy);
    CHECK(edit::GuessBones(clip, s.target.Document(), 0)[bones.front()] == NodeNamed(s.target, "head"));
}

TEST_CASE("a sword pasted with its bones copied rides copies of the chain, keys and all", "[clipboard][mesh]") {
    Swords s;
    const wem::Document before = s.target.Document();
    const edit::PasteOutcome outcome = s.Paste(edit::PasteBones::Copy);
    REQUIRE(outcome.ok);
    CHECK(outcome.meshes.size() == 1);
    CHECK(outcome.made.size() == 3);
    const mdx::Model out = Export(s.target.Document());
    CHECK(out.bones.size() == 5);
    REQUIRE(out.geosets.size() == 2);
    const mdx::Geoset& sword = out.geosets.back();
    REQUIRE(sword.materialId < out.materials.size());
    CHECK(FileOf(out, LayerTexture(out.materials[sword.materialId].layers.front())) == "textures/sword.blp");
    // On the copy of the hand, under copies of the arm and the root, lifted
    // in Stand as the original was.
    const mdx::Bone& hand = OneBoneOf(out, sword);
    CHECK(hand.node.name == "hand");
    const mdx::Bone* arm = BoneWithId(out, hand.node.parentId);
    REQUIRE(arm != nullptr);
    CHECK(arm->node.name == "arm");
    const mdx::Bone* root = BoneWithId(out, arm->node.parentId);
    REQUIRE(root != nullptr);
    CHECK(root->node.name == "root01");
    const std::vector<Vector3f>& lift = hand.node.translationTracks.keys_data;
    CHECK(std::any_of(lift.begin(), lift.end(), [](const Vector3f& v) { return std::fabs(v.z - 10.0f) < 1e-4f; }));
    // Where it stood.
    REQUIRE(sword.vertexPositions.size() == 4);
    for (const Vector3f& p : sword.vertexPositions)
        CHECK((p.z == Catch::Approx(40.0f) || p.z == Catch::Approx(70.0f)));
    REQUIRE(s.target.Undo());
    CHECK(wem::SameReflected(s.target.Document(), before));
}

TEST_CASE("a sword pasted onto this model's bones follows the one picked", "[clipboard][mesh]") {
    Swords s;
    const wem::Document before = s.target.Document();
    const edit::PasteOutcome outcome = s.Paste(edit::PasteBones::Assign);
    REQUIRE(outcome.ok);
    CHECK(outcome.made.empty());
    const mdx::Model out = Export(s.target.Document());
    CHECK(out.bones.size() == 2);
    REQUIRE(out.geosets.size() == 2);
    CHECK(OneBoneOf(out, out.geosets.back()).node.name == "head");
    REQUIRE(s.target.Undo());
    CHECK(wem::SameReflected(s.target.Document(), before));
}

TEST_CASE("a sword pasted on a bone of its own stands where it stood", "[clipboard][mesh]") {
    Swords s;
    const wem::Document before = s.target.Document();
    const edit::PasteOutcome outcome = s.Paste(edit::PasteBones::NewBone);
    REQUIRE(outcome.ok);
    REQUIRE(outcome.made.size() == 1);
    const mdx::Model out = Export(s.target.Document());
    CHECK(out.bones.size() == 3);
    REQUIRE(out.geosets.size() == 2);
    // A root bone at the blade's middle, unkeyed.
    const mdx::Bone& bone = OneBoneOf(out, out.geosets.back());
    CHECK(bone.node.parentId == mdx::Node::NO_PARENT);
    CHECK(bone.node.name != "head");
    REQUIRE(bone.node.objectId < out.pivotPoints.size());
    const Vector3f pivot = out.pivotPoints[bone.node.objectId];
    CHECK(pivot.x == Catch::Approx(11.0f).margin(1e-4));
    CHECK(pivot.z == Catch::Approx(55.0f).margin(1e-4));
    CHECK(bone.node.translationTracks.keyCount == 0);
    REQUIRE(s.target.Undo());
    CHECK(wem::SameReflected(s.target.Document(), before));
}

TEST_CASE("a sword pasted back home is a second one on the same hand and material", "[clipboard][mesh]") {
    Swords s;
    const wem::Document before = s.source.Document();
    // Into the model it came from it brings no bone, whatever it is asked.
    edit::PasteOptions options;
    options.bones = edit::PasteBones::Copy;
    const edit::PasteOutcome home = edit::Paste(s.source, edit::SharedNodeClipboard(), options);
    REQUIRE(home.ok);
    CHECK(home.made.empty());
    REQUIRE(home.meshes.size() == 1);
    CHECK(s.source.MeshPicks().Items() == home.meshes);
    const mdx::Model out = Export(s.source.Document());
    CHECK(out.bones.size() == 3);
    REQUIRE(out.geosets.size() == 3);
    const mdx::Geoset& copy = out.geosets.back();
    CHECK(OneBoneOf(out, copy).node.name == "hand");
    const auto blade = std::find_if(out.geosets.begin(), out.geosets.end() - 1,
                                    [](const mdx::Geoset& g) { return g.faces.size() == 6; });
    REQUIRE(blade != out.geosets.end() - 1);
    CHECK(copy.materialId == blade->materialId);
    CHECK(out.textures.size() == 2);
    REQUIRE(s.source.Undo());
    CHECK(wem::SameReflected(s.source.Document(), before));
}

TEST_CASE("bones copied between a pivot rig and an explicit one are refused; assigned ones are not",
          "[clipboard][mesh]") {
    Swords s;
    s.target.Document().models[0].nodes.rig = wem::RigConvention::ExplicitBind;
    const wem::Document before = s.target.Document();
    const edit::PasteOutcome refused = s.Paste(edit::PasteBones::Copy);
    CHECK_FALSE(refused.ok);
    CHECK(std::string(refused.refusal) == "node.paste.refused.rig");
    CHECK(wem::SameReflected(s.target.Document(), before));
    CHECK(s.Paste(edit::PasteBones::Assign).ok);
}
