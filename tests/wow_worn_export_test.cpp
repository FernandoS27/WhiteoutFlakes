// ============================================================================
// A dressed World of Warcraft character on its way to a file.
//
// The wardrobe exports what is worn: M2ToDocument writes the pieces into the
// character's own model. By hand here, a character with a hand its clip moves
// and a point on its back a global loop turns, holding one square at each. No
// install and no device.
// ============================================================================

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "io/m2/m2_model_adapter.h"
#include "io/m2/m2_wem_export.h"

#include <whiteout/models/m2/structures.h>
#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/posed_mesh.h>
#include <whiteout/models/wem/retarget.h>

#include <algorithm>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using namespace whiteout::flakes;
namespace m2n = ::whiteout::m2;
namespace wem = ::whiteout::models::wem;
using ::whiteout::u32;
using ::whiteout::Vector3f;

namespace {

constexpr f32 kHalf = 0.70710678f; // of a quarter turn

template <class T, class V>
void Hold(T& track, const V& value, u16 loop = 0xFFFF) {
    track.interpolationType = m2n::InterpolationType::Linear;
    track.globalSequenceId = loop;
    track.timestamps = {{0}};
    track.values.resize(1);
    track.values[0].push_back(value);
}

m2n::CompatQuaternion Pack(f32 x, f32 y, f32 z, f32 w) {
    const auto packed = [](f32 v) { return static_cast<u16>((v + 1.0f) * 0.5f * 65535.0f + 0.5f); };
    return {packed(x), packed(y), packed(z), packed(w)};
}

/// A unit square on bone 0, drawn where its opacity's one key says so; with
/// @p turned, the bone turns it a quarter round.
m2n::Model Square(bool turned = false) {
    m2n::Model model;
    model.modelName = "square";
    m2n::Texture texture;
    texture.filename = "item/square.blp";
    model.textures.push_back(texture);
    m2n::Bone root;
    root.parentBoneId = -1;
    root.pivot = Vector3f{0, 0, 0};
    if (turned)
        Hold(root.rotation, Pack(0, 0, kHalf, kHalf));
    model.bones.push_back(root);
    for (const Vector3f& corner : {Vector3f{0, 0, 0}, Vector3f{1, 0, 0}, Vector3f{1, 1, 0}, Vector3f{0, 1, 0}}) {
        m2n::Vertex vertex{};
        vertex.position = corner;
        vertex.normal = Vector3f{0, 0, 1};
        vertex.boneWeights = {255, 0, 0, 0};
        model.vertices.push_back(vertex);
    }
    model.materials.emplace_back();
    model.textureCombos = {0};
    model.textureWeightCombos = {0};
    model.textureTransformCombos = {0};
    m2n::TextureWeight weight;
    Hold(weight.weight, i16{0x7FFF});
    model.textureWeights.push_back(weight);
    m2n::SkinProfile skin;
    skin.vertices = {0, 1, 2, 3};
    skin.indices = {0, 1, 2, 0, 2, 3};
    m2n::SkinSection section{};
    section.vertexCount = 4;
    section.indexCount = 6;
    skin.submeshes.push_back(section);
    m2n::Batch batch{};
    batch.textureCount = 1;
    skin.batches.push_back(batch);
    model.skinProfiles.push_back(skin);
    m2n::Sequence stand;
    stand.duration = 1000;
    model.sequences.push_back(stand);
    return model;
}

/// The square again, with a hand (attachment 1) and a back (26).
m2n::Model Character() {
    m2n::Model model = Square();
    model.modelName = "character";
    m2n::Bone hand;
    hand.parentBoneId = 0;
    hand.pivot = Vector3f{0, 0, 0};
    Hold(hand.translation, Vector3f{0, 0, 5});
    Hold(hand.rotation, Pack(0, 0, kHalf, kHalf));
    model.bones.push_back(hand);
    m2n::Bone back;
    back.parentBoneId = 0;
    back.pivot = Vector3f{0, 0, 2};
    Hold(back.rotation, Pack(kHalf, 0, 0, kHalf), 0);
    model.bones.push_back(back);
    m2n::GlobalSequence loop;
    loop.timestamp = 1000;
    model.globalLoops.push_back(loop);
    for (const auto& [id, bone] : {std::pair{1u, 1u}, std::pair{26u, 2u}}) {
        m2n::Attachment at{};
        at.id = id;
        at.boneId = static_cast<u16>(bone);
        at.position = model.bones[bone].pivot;
        model.attachments.push_back(at);
    }
    return model;
}

struct Worn {
    std::shared_ptr<io::M2ModelAdapter> character = std::make_shared<io::M2ModelAdapter>(Character());
    wem::Document document;

    Worn() {
        std::vector<io::M2ModelAdapter::Worn> pieces(2);
        pieces[0].model = std::make_shared<io::M2ModelAdapter>(Square());
        pieces[1].model = std::make_shared<io::M2ModelAdapter>(Square(true));
        pieces[0].name = "main_hand";
        pieces[0].attachment = 1;
        pieces[1].name = "off_hand";
        pieces[1].attachment = 26;
        pieces[1].mirrored = true; // which the pose is too
        pieces[1].pose = ::whiteout::Matrix44f::scaling({1.0f, -1.0f, 1.0f});
        character->SetWornModels(std::move(pieces));
        wem::Result<wem::Document> made = io::M2ToDocument(*character);
        REQUIRE(made.ok());
        document = made.take();
    }
};

/// Where @p mesh's second corner, the one at (1, 0, 0), or its fourth, at
/// (0, 1, 0), stands in @p document's `Stand`.
struct Corners {
    u32 meshes = 0;
    std::vector<Vector3f> x, y;
};
Corners Standing(const wem::Document& document) {
    wem::PosedMeshOptions options;
    const auto stand = std::find_if(document.clips.begin(), document.clips.end(), [](const wem::Clip& clip) {
        return clip.native.value("animationId", -1) == 0;
    });
    REQUIRE(stand != document.clips.end());
    options.pose = wem::PoseAt{static_cast<u32>(stand - document.clips.begin()), 0.0f, 0.0f};
    Corners out;
    wem::Diagnostics diagnostics;
    wem::ForEachPosedMesh(document, wem::ProfileId::Wow, options, diagnostics, [&](const wem::PosedMesh& posed) {
        ++out.meshes;
        REQUIRE(posed.positions.size() == 4);
        out.x.push_back(posed.positions[1]);
        out.y.push_back(posed.positions[3]);
    });
    return out;
}

void Near(const Vector3f& a, const Vector3f& b) {
    CHECK(a.x == Catch::Approx(b.x).margin(1e-3));
    CHECK(a.y == Catch::Approx(b.y).margin(1e-3));
    CHECK(a.z == Catch::Approx(b.z).margin(1e-3));
}

} // namespace

TEST_CASE("what a character wears goes into its own model") {
    const Worn worn;
    REQUIRE(worn.document.models.size() == 1);
    CHECK(worn.document.models[0].meshes.size() == 3);
    // Its one picture once, whoever wears it.
    CHECK(worn.document.textures.size() == 1);

    // All three drawn: a piece's own opacity, keyed in its own `Stand`, holds
    // under the character's.
    const Corners corners = Standing(worn.document);
    REQUIRE(corners.meshes == 3);
    Near(corners.x[0], {1, 0, 0});
    // The hand is five up and a quarter turn round.
    Near(corners.x[1], {0, 1, 5});
    Near(corners.y[1], {-1, 0, 5});
    // The back is a quarter turn over, and this piece, turned itself, is seen
    // in a mirror.
    Near(corners.x[2], {0, 0, 1});
    Near(corners.y[2], {-1, 0, 2});
}

TEST_CASE("a back turned by a still loop is turned at rest") {
    Worn worn;
    const Corners before = Standing(worn.document);
    CHECK(wem::RestStillLoops(worn.document) >= 1);
    const Corners after = Standing(worn.document);
    REQUIRE(after.meshes == before.meshes);
    for (u32 i = 0; i < after.meshes; ++i) {
        Near(after.x[i], before.x[i]);
        Near(after.y[i], before.y[i]);
    }
    // A format that never runs the loop reads the bone's rest.
    const wem::NodeTree& tree = worn.document.models[0].nodes;
    const auto turned = std::count_if(tree.nodes.begin(), tree.nodes.end(), [](const wem::Node& node) {
        return std::abs(node.local.rotation.x) > 0.7f;
    });
    CHECK(turned == 1);
}
