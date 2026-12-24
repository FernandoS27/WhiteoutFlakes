// ============================================================================
// R0 — the rest pose answers the surface's tracks with their static values
// (EDIT_MODE_MESH_PLAN.md R0, the user's decision on EDIT_MODE_MESH_DESIGN.md Q3).
//
// `MdxModelAdapter` at `sequence = -1` already gave the nodes their bind pose,
// but a geoset or layer track still answered at t = 0 in an empty window: a key
// sitting at 0 beat the static value, a keyed geoset alpha rested at 1, and a
// global track read its own clock at 0. Every positive case below is built so
// the old answer and the static differ, and the playing arm holds the same
// model at sequence 0 to its keys — so this proves the branch, its scope, and
// that nothing moved while an animation plays.
//
// Device-free: an in-memory `mdx::Model` and the adapter's Evaluate, as G6 does.
// ============================================================================

#include "io/mdx_animation.h"
#include "io/mdx_model_adapter.h"
#include "whiteout/flakes/pose_request.h"

#include <whiteout/models/mdx/structures.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;

namespace {

constexpr u32 kNone = mdx::Track<f32>::kNoGlobalSequence;
constexpr u32 kNoTextureAnimation = 0xFFFFFFFFu;

template <typename T>
mdx::Track<T> Keyed(std::vector<u32> times, std::vector<T> values,
                    mdx::InterpolationType interp = mdx::InterpolationType::Linear,
                    u32 globalSequence = kNone) {
    mdx::Track<T> track;
    track.isUsed = true;
    track.interpolationType = interp;
    track.globalSequenceId = globalSequence;
    track.keyCount = times.size();
    track.timestamps = std::move(times);
    track.keys_data = std::move(values);
    return track;
}

mdx::Geoset Quad(u32 material) {
    mdx::Geoset geoset;
    geoset.vertexPositions = {{-1, -1, 0}, {1, -1, 0}, {1, 1, 0}, {-1, 1, 0}};
    geoset.vertexNormals = {{0, 0, 1}, {0, 0, 1}, {0, 0, 1}, {0, 0, 1}};
    geoset.textureCoordinateSets.push_back({{0, 0}, {1, 0}, {1, 1}, {0, 1}});
    geoset.faces = {0, 1, 2, 0, 2, 3};
    geoset.faceTypeGroups = {4};
    geoset.faceGroups = {6};
    geoset.vertexGroups = {0, 0, 0, 0};
    geoset.matrixGroups = {1};
    geoset.matrixIndices = {0};
    geoset.materialId = material;
    return geoset;
}

mdx::Layer PlainLayer(u32 texture) {
    mdx::Layer layer;
    layer.textureId = texture;
    layer.textureAnimationId = kNoTextureAnimation;
    return layer;
}

// Geosets: 0 keyed alpha over a static 0.5; 1 keyed alpha over a static 0;
// 2 keyed to 0 at t = 0 over a static 1, gating bone 0; 3 a keyed colour.
constexpr i32 kHalfAlpha = 0, kHiddenAlpha = 1, kGating = 2, kColoured = 3;
const Vector3f kStaticRgb{1.0f, 0.5f, 0.25f}; // red first, as GEOA stores it
const Vector3f kKeyBgr{0.1f, 0.2f, 0.3f};      // blue first, as KGAC stores it
const Vector3f kStaticFresnel{1.0f, 0.0f, 0.0f};
const Vector3f kKeyedFresnel{0.0f, 1.0f, 0.0f};

/// Every scoped track keyed at t = 0 (or, for the global one, keyed away from
/// global time 0), each with a static value the key does not equal, plus one
/// out-of-scope PRE2 property keyed the same way.
mdx::Model Fixture() {
    mdx::Model model;
    model.version = 1000;
    model.modelName = "rest_pose_fixture";
    model.globalSequences = {1000};
    for (int i = 0; i < 3; ++i) {
        mdx::Texture texture;
        texture.fileName = "textures\\white.blp";
        model.textures.push_back(texture);
    }

    // Material 0: layer alpha, fresnel and emissive keyed at 0 (layer 0); a
    // classic flipbook (layer 1); an HD sub-texture flipbook (layer 2).
    mdx::Material m0;
    mdx::Layer alphaLayer = PlainLayer(0);
    alphaLayer.alpha = 0.7f;
    alphaLayer.alphaTracks = Keyed<f32>({0, 1000}, {0.0f, 1.0f});
    alphaLayer.fresnelColor = kStaticFresnel;
    alphaLayer.fresnelColorTracks =
        Keyed<Vector3f>({0, 1000}, {kKeyedFresnel, kKeyedFresnel});
    alphaLayer.fresnelOpacity = 0.3f;
    alphaLayer.fresnelAlphaTracks = Keyed<f32>({0, 1000}, {0.9f, 0.9f});
    alphaLayer.fresnelTeamColor = 0.2f;
    alphaLayer.fresnelTeamColorTracks = Keyed<f32>({0, 1000}, {0.8f, 0.8f});
    alphaLayer.emissiveGain = 2.0f;
    alphaLayer.emissiveGainTracks = Keyed<f32>({0, 1000}, {5.0f, 5.0f});
    m0.layers.push_back(alphaLayer);

    mdx::Layer flipbook = PlainLayer(1);
    flipbook.textureIdTracks = Keyed<u32>({0, 500}, {2u, 0u}, mdx::InterpolationType::None);
    m0.layers.push_back(flipbook);

    mdx::Layer hd = PlainLayer(0);
    mdx::Layer::SubTexture sub;
    sub.textureId = 1;
    sub.slot = mdx::Layer::SlotType::DiffuseMap;
    sub.tracks = Keyed<u32>({0, 500}, {2u, 0u}, mdx::InterpolationType::None);
    hd.subTextures.push_back(sub);
    m0.layers.push_back(hd);
    model.materials.push_back(m0);

    // Material 1: a global-sequence alpha whose first key is at 300, so global
    // time 0 lands in the wrap between the last key and the first; and the
    // texture animation.
    mdx::Material m1;
    mdx::Layer global = PlainLayer(0);
    global.alpha = 0.6f;
    global.alphaTracks =
        Keyed<f32>({300, 700}, {0.0f, 0.2f}, mdx::InterpolationType::Linear, /*global=*/0);
    global.textureAnimationId = 0;
    m1.layers.push_back(global);
    model.materials.push_back(m1);

    mdx::TextureAnimation txan;
    txan.translationTracks =
        Keyed<Vector3f>({0, 1000}, {Vector3f{0.25f, 0.5f, 0}, Vector3f{0.25f, 0.5f, 0}});
    const f32 s45 = std::sqrt(0.5f);
    txan.rotationTracks =
        Keyed<Quaternion>({0, 1000}, {Quaternion(0, 0, s45, s45), Quaternion(0, 0, s45, s45)});
    txan.scalingTracks = Keyed<Vector3f>({0, 1000}, {Vector3f{2, 3, 1}, Vector3f{2, 3, 1}});
    model.textureAnimations.push_back(txan);

    for (u32 g = 0; g < 4; ++g)
        model.geosets.push_back(Quad(0));

    mdx::GeosetAnimation half;
    half.geosetId = kHalfAlpha;
    half.alpha = 0.5f;
    half.alphaTracks = Keyed<f32>({0, 1000}, {0.0f, 1.0f});
    mdx::GeosetAnimation hidden;
    hidden.geosetId = kHiddenAlpha;
    hidden.alpha = 0.0f;
    hidden.alphaTracks = Keyed<f32>({0, 1000}, {1.0f, 1.0f});
    mdx::GeosetAnimation gating;
    gating.geosetId = kGating;
    gating.alpha = 1.0f;
    gating.alphaTracks = Keyed<f32>({0, 1000}, {0.0f, 1.0f});
    mdx::GeosetAnimation coloured;
    coloured.geosetId = kColoured;
    coloured.color = kStaticRgb;
    coloured.colorTracks = Keyed<Vector3f>({0, 1000}, {kKeyBgr, kKeyBgr});
    model.geosetAnimations = {half, hidden, gating, coloured};

    // Bone 0 is gated on geoset 2 through its record; the attachment under it
    // shows the gate, and the PRE2 is the out-of-scope negative case.
    mdx::Bone bone;
    bone.node.name = "gated";
    bone.node.objectId = 0;
    bone.node.parentId = mdx::Node::NO_PARENT;
    bone.node.type = mdx::Node::NodeType::Bone;
    bone.geosetId = kGating;
    bone.geosetAnimationId = 2;
    model.bones.push_back(bone);

    mdx::Attachment attachment;
    attachment.node.name = "under the gate";
    attachment.node.objectId = 1;
    attachment.node.parentId = 0;
    attachment.node.type = mdx::Node::NodeType::Attachment;
    model.attachments.push_back(attachment);

    mdx::ParticleEmitter2 emitter;
    emitter.node.name = "emitter";
    emitter.node.objectId = 2;
    emitter.node.parentId = mdx::Node::NO_PARENT;
    emitter.node.type = mdx::Node::NodeType::ParticleEmitter2;
    emitter.emissionRate = 10.0f;
    emitter.emissionRateTracks = Keyed<f32>({0, 1000}, {40.0f, 40.0f});
    model.particleEmitters2.push_back(emitter);

    model.pivotPoints = {{0, 0, 0}, {0, 0, 10}, {0, 0, 20}};

    mdx::Sequence stand;
    stand.name = "Stand";
    stand.intervalStart = 0;
    stand.intervalEnd = 1000;
    model.sequences.push_back(stand);
    return model;
}

FrameState EvaluateAt(const io::MdxModelAdapter& adapter, i32 sequence) {
    ClipRef clip;
    clip.sequence = sequence; // -1 is the bind pose (pose_request.h)
    clip.timeMs = 0;
    PoseRequest request = PoseRequest::OneClip(clip);
    request.globalTimeMs = 0; // what the ticker hands a rest-posed actor
    request.world = Matrix44f::identity();
    return adapter.Evaluate(request);
}

const FrameState::LayerAlphaState* LayerAlpha(const FrameState& fs, i32 material, i32 layer) {
    for (const auto& s : fs.layerAlphas)
        if (s.materialId == material && s.layerIndex == layer)
            return &s;
    return nullptr;
}

const FrameState::LayerFresnelState* LayerFresnel(const FrameState& fs, i32 material, i32 layer) {
    for (const auto& s : fs.layerFresnels)
        if (s.materialId == material && s.layerIndex == layer)
            return &s;
    return nullptr;
}

const FrameState::LayerTextureIdState* LayerTexture(const FrameState& fs, i32 material,
                                                    i32 layer) {
    for (const auto& s : fs.layerTextureIds)
        if (s.materialId == material && s.layerIndex == layer)
            return &s;
    return nullptr;
}

void CheckVec3(const Vector3f& got, const Vector3f& want) {
    CHECK(got.x == Catch::Approx(want.x).margin(1e-4));
    CHECK(got.y == Catch::Approx(want.y).margin(1e-4));
    CHECK(got.z == Catch::Approx(want.z).margin(1e-4));
}

} // namespace

TEST_CASE("the rest pose answers geoset tracks with their static values", "[r0]") {
    const io::MdxModelAdapter adapter(Fixture());
    const FrameState rest = EvaluateAt(adapter, -1);
    REQUIRE(rest.geosetAlphas.size() == 4);

    // Keyed, so playback ignores the static; at rest it is the answer (C15).
    CHECK(rest.geosetAlphas[kHalfAlpha] == Catch::Approx(0.5f));
    CHECK(rest.geosetAlphas[kHiddenAlpha] == Catch::Approx(0.0f));
    CHECK(rest.geosetAlphas[kGating] == Catch::Approx(1.0f));
    // The key is stored blue first and the static red first; the static wins.
    CheckVec3(rest.geosetColors[kColoured], kStaticRgb);
}

TEST_CASE("the rest pose answers layer tracks with their static values", "[r0]") {
    const io::MdxModelAdapter adapter(Fixture());
    const FrameState rest = EvaluateAt(adapter, -1);

    const auto* alpha = LayerAlpha(rest, 0, 0);
    REQUIRE(alpha);
    CHECK(alpha->alpha == Catch::Approx(0.7f));

    // Global time 0 falls between the last key and the first (C16).
    const auto* global = LayerAlpha(rest, 1, 0);
    REQUIRE(global);
    CHECK(global->alpha == Catch::Approx(0.6f));

    const auto* fresnel = LayerFresnel(rest, 0, 0);
    REQUIRE(fresnel);
    CheckVec3(fresnel->fresnelColor, kStaticFresnel);
    CHECK(fresnel->fresnelOpacity == Catch::Approx(0.3f));
    CHECK(fresnel->fresnelTeamColor == Catch::Approx(0.2f));
    CHECK(fresnel->emissiveGain == Catch::Approx(2.0f));

    const auto* flipbook = LayerTexture(rest, 0, 1);
    REQUIRE(flipbook);
    CHECK(flipbook->textureId == 1);
    const auto* hd = LayerTexture(rest, 0, 2);
    REQUIRE(hd);
    CHECK(hd->slot == FrameState::LayerTexSlot::Diffuse);
    CHECK(hd->textureId == 1);
}

TEST_CASE("the rest pose leaves texture animations at the identity", "[r0]") {
    const io::MdxModelAdapter adapter(Fixture());
    const FrameState rest = EvaluateAt(adapter, -1);
    REQUIRE(rest.texAnims.size() == 1);
    const auto& t = rest.texAnims.front();
    CHECK(t.uOff == Catch::Approx(0.0f).margin(1e-6));
    CHECK(t.vOff == Catch::Approx(0.0f).margin(1e-6));
    CHECK(t.uTile == Catch::Approx(1.0f));
    CHECK(t.vTile == Catch::Approx(1.0f));
    CHECK(t.rotation == Catch::Approx(0.0f).margin(1e-6));
    REQUIRE(rest.texAnimMatrices.size() == 1);
    const auto& m = rest.texAnimMatrices.front();
    CHECK(m.row0[0] == Catch::Approx(1.0f));
    CHECK(m.row0[1] == Catch::Approx(0.0f).margin(1e-6));
    CHECK(m.row0[3] == Catch::Approx(0.0f).margin(1e-6));
    CHECK(m.row1[1] == Catch::Approx(1.0f));
}

TEST_CASE("the rest pose is scoped to the surface and emitters still play", "[r0]") {
    // PRE2 is not in the decision's scope: a key at 0 still answers at rest.
    const io::MdxModelAdapter adapter(Fixture());
    const FrameState rest = EvaluateAt(adapter, -1);
    REQUIRE(rest.particleStates.size() == 1);
    CHECK(rest.particleStates.front().emissionRate == Catch::Approx(40.0f));
}

TEST_CASE("a bone gated on a geoset follows its static alpha at rest", "[r0]") {
    // Geoset 2 is keyed to 0 at t = 0 over a static 1: the old rest hid the
    // bone, and the attachment under it, with it.
    const io::MdxModelAdapter adapter(Fixture());
    const FrameState rest = EvaluateAt(adapter, -1);
    REQUIRE(rest.attachmentStates.size() == 1);
    CHECK(rest.attachmentStates.front().visibility == Catch::Approx(1.0f));
    CHECK(rest.particleStates.front().visibility == Catch::Approx(1.0f));
}

TEST_CASE("nothing changes while an animation plays", "[r0]") {
    // Sequence 0 at t = 0: every key at 0 answers, exactly as before R0.
    const io::MdxModelAdapter adapter(Fixture());
    const FrameState play = EvaluateAt(adapter, 0);

    CHECK(play.geosetAlphas[kHalfAlpha] == Catch::Approx(0.0f));
    CHECK(play.geosetAlphas[kHiddenAlpha] == Catch::Approx(1.0f));
    CHECK(play.geosetAlphas[kGating] == Catch::Approx(0.0f));
    CheckVec3(play.geosetColors[kColoured], Vector3f{kKeyBgr.z, kKeyBgr.y, kKeyBgr.x});

    const auto* alpha = LayerAlpha(play, 0, 0);
    REQUIRE(alpha);
    CHECK(alpha->alpha == Catch::Approx(0.0f).margin(1e-6));
    // The global track reads its own clock at 0, in its own [0, duration]
    // window, whatever the game's edge rule makes of that.
    const auto* global = LayerAlpha(play, 1, 0);
    REQUIRE(global);
    const mdx::Model model = Fixture();
    const mdx::Track<f32>& globalTrack = model.materials[1].layers[0].alphaTracks;
    CHECK(global->alpha == Catch::Approx(io::EvaluateTrackF32(globalTrack, 0, 0, 1000, 1.0f)));
    CHECK(global->alpha != Catch::Approx(0.6f));

    const auto* fresnel = LayerFresnel(play, 0, 0);
    REQUIRE(fresnel);
    CheckVec3(fresnel->fresnelColor, kKeyedFresnel);
    CHECK(fresnel->fresnelOpacity == Catch::Approx(0.9f));
    CHECK(fresnel->fresnelTeamColor == Catch::Approx(0.8f));
    CHECK(fresnel->emissiveGain == Catch::Approx(5.0f));

    CHECK(LayerTexture(play, 0, 1)->textureId == 2);
    CHECK(LayerTexture(play, 0, 2)->textureId == 2);

    REQUIRE(play.texAnims.size() == 1);
    CHECK(play.texAnims.front().uOff == Catch::Approx(0.25f));
    CHECK(play.texAnims.front().vOff == Catch::Approx(0.5f));
    CHECK(play.texAnims.front().uTile == Catch::Approx(2.0f));
    CHECK(play.texAnims.front().vTile == Catch::Approx(3.0f));
    CHECK(play.texAnims.front().rotation == Catch::Approx(1.5707963f));

    CHECK(play.particleStates.front().emissionRate == Catch::Approx(40.0f));
    CHECK(play.attachmentStates.front().visibility == Catch::Approx(0.0f));
}

namespace {

mdx::Bone BoneOf(u32 id, u32 parent) {
    mdx::Bone bone;
    bone.node.name = "bone";
    bone.node.objectId = id;
    bone.node.parentId = parent;
    return bone;
}

} // namespace

TEST_CASE("a node hierarchy stands whatever ids and parents its file holds", "[mdx][rest-pose]") {
    constexpr u32 kNoParent = mdx::Node::NO_PARENT;
    mdx::Model model;
    model.pivotPoints = {{1, 0, 0}, {2, 0, 0}, {3, 0, 0}};
    const auto build = [&](std::vector<mdx::Bone> bones) {
        model.bones = std::move(bones);
        io::MdxHierarchy hierarchy;
        hierarchy.Build(model);
        std::vector<Matrix44f> skin;
        std::vector<Matrix44f> frames;
        hierarchy.Evaluate(0, 0, 0, {}, skin, frames);
        CHECK(skin.size() == model.bones.size());
        // Every walk up ends.
        for (const io::HierarchyNode& node : hierarchy.Nodes()) {
            i32 up = node.parentIdx;
            i32 steps = 0;
            while (up >= 0 && steps <= hierarchy.NodeCount()) {
                up = hierarchy.Nodes()[up].parentIdx;
                ++steps;
            }
            CHECK(up < 0);
        }
        return hierarchy;
    };

    // An id before or past the pivots reads none of them.
    for (const u32 id : {0xFFFFFFFFu, 0x80000000u, 3u}) {
        const io::MdxHierarchy odd = build({BoneOf(0, kNoParent), BoneOf(id, 0)});
        CHECK(odd.Nodes()[1].pivot.x == 0.0f);
        CHECK(odd.Nodes()[1].parentIdx == 0);
    }

    // Two nodes with one id: it names the first.
    const io::MdxHierarchy twice =
        build({BoneOf(1, kNoParent), BoneOf(1, kNoParent), BoneOf(2, 1)});
    CHECK(twice.ObjectIdToNodeIndex(1) == twice.BoneIndexToNodeIndex(0));
    CHECK(twice.Nodes()[twice.BoneIndexToNodeIndex(2)].parentIdx == twice.BoneIndexToNodeIndex(0));

    // A loop of two and a node on it, beside a whole tree: the tree is as it
    // would be alone, and the loop is cut at its first node.
    const io::MdxHierarchy loop = build({BoneOf(5, 6), BoneOf(6, 5), BoneOf(7, 6), BoneOf(1, 0),
                                         BoneOf(0, kNoParent)});
    CHECK(loop.Nodes()[loop.BoneIndexToNodeIndex(0)].parentIdx == -1);
    CHECK(loop.Nodes()[loop.BoneIndexToNodeIndex(1)].parentIdx == loop.BoneIndexToNodeIndex(0));
    CHECK(loop.Nodes()[loop.BoneIndexToNodeIndex(2)].parentIdx == loop.BoneIndexToNodeIndex(1));
    CHECK(loop.Nodes()[loop.BoneIndexToNodeIndex(3)].parentIdx == loop.BoneIndexToNodeIndex(4));
    CHECK(build({BoneOf(4, 4)}).Nodes()[0].parentIdx == -1);
}
