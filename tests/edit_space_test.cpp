// ============================================================================
// G4 and G6 — the two halves of "the markers land on the model"
// (EDIT_MODE_DESIGN.md §15).
//
// G4, the space gate. §6's formula
//
//   p_render = worldTransform · scale(worldScale)
//            · BasisChange(Document::space -> kDefaultCoordSpace)
//            · worldBind(node).translation
//
// is the identity in the Warcraft III scope — `worldScale` is 1.0, both spaces
// are Blizzard — so a wrong formula passes everything this build can edit. The
// second half of this file therefore drives it against a SYNTHETIC SC2-space,
// non-unit-scale arrangement, which is the only one in which it and the
// `Actor::ScaledWorldTransform()` mistake disagree. A screenshot of a roughly
// symmetric model catches neither.
//
// G6, the rest pose. `MdxModelAdapter` had no bind-pose branch: a negative
// sequence left the window at [0, 0] and the tracks answered with the first
// sequence's opening frame, which plenty of Warcraft III models key at global
// time 0. This drives the adapter at `sequence = -1` and checks every node lands
// on its PIVOT — first on a fixture whose child bone is keyed at 0 precisely so
// the two answers differ, then over the corpus when there is one.
//
// Device-free: parsers and arithmetic, no GPU.
// ============================================================================

#include "camera_project.h"
#include "edit/edit_space.h"
#include "edit/node_edits.h"
#include "io/mdx_animation.h"
#include "io/mdx_model_adapter.h"
#include "renderer/model/model_instance.h"
#include "whiteout/flakes/pose_request.h"

#include <whiteout/models/mdx/parser.h>
#include <whiteout/models/mdx/structures.h>
#include <whiteout/models/wem/converters.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace fs = std::filesystem;
namespace wem = ::whiteout::models::wem;

namespace {

constexpr f32 kEps = 1e-3f;

mdx::Node MdxNode(const std::string& name, u32 objectId, mdx::Node::NodeType type,
                  u32 parent = mdx::Node::NO_PARENT) {
    mdx::Node node;
    node.name = name;
    node.objectId = objectId;
    node.parentId = parent;
    node.type = type;
    return node;
}

/// Two bones and an attachment, with the CHILD keyed at global time 0.
///
/// That key is the whole point: at `sequence = -1` the window is [0, 0], so a
/// track with a key there answers with it. A rest pose that sampled the tracks
/// would put the child 33 units off its pivot, and this fixture is what says so.
mdx::Model KeyedAtZero() {
    mdx::Model model;
    model.version = 800;
    model.modelName = "rest_fixture";
    model.modelExtent.minimum = Vector3f{-1, -1, 0};
    model.modelExtent.maximum = Vector3f{1, 1, 60};
    model.modelExtent.boundsRadius = 60.0f;

    mdx::Texture texture;
    texture.fileName = "textures\\white.blp";
    model.textures.push_back(texture);
    mdx::Layer layer;
    layer.filterMode = mdx::Layer::FilterMode::None;
    layer.textureId = 0;
    layer.alpha = 1.0f;
    mdx::Material material;
    material.layers.push_back(layer);
    model.materials.push_back(material);

    mdx::Geoset geoset;
    geoset.vertexPositions = {{-1, -1, 0}, {1, -1, 0}, {1, 1, 0}, {-1, 1, 0}};
    geoset.vertexNormals = {{0, 0, 1}, {0, 0, 1}, {0, 0, 1}, {0, 0, 1}};
    geoset.textureCoordinateSets.push_back({{0, 0}, {1, 0}, {1, 1}, {0, 1}});
    geoset.faces = {0, 1, 2, 0, 2, 3};
    geoset.faceTypeGroups = {4};
    geoset.faceGroups = {6};
    geoset.vertexGroups = {0, 0, 1, 1};
    geoset.matrixGroups = {1, 1};
    geoset.matrixIndices = {0, 1};
    geoset.materialId = 0;
    geoset.extent = model.modelExtent;
    model.geosets.push_back(std::move(geoset));

    mdx::Bone root;
    root.node = MdxNode("root", 0, mdx::Node::NodeType::Bone);
    mdx::Bone child;
    child.node = MdxNode("child", 1, mdx::Node::NodeType::Bone, 0);
    child.node.translationTracks.isUsed = true;
    child.node.translationTracks.interpolationType = mdx::InterpolationType::Linear;
    child.node.translationTracks.keyCount = 2;
    child.node.translationTracks.timestamps = {0, 1000};
    child.node.translationTracks.keys_data = {Vector3f{0, 33, 0}, Vector3f{0, 0, 0}};
    model.bones.push_back(std::move(root));
    model.bones.push_back(std::move(child));

    mdx::Attachment attachment;
    attachment.node = MdxNode("hand ref", 2, mdx::Node::NodeType::Attachment, 0);
    attachment.attachmentId = 0;
    model.attachments.push_back(std::move(attachment));

    model.pivotPoints = {{0, 0, 0}, {0, 0, 40}, {6, 0, 20}};

    mdx::Sequence sequence;
    sequence.name = "Stand";
    sequence.intervalStart = 0;
    sequence.intervalEnd = 1000;
    model.sequences.push_back(std::move(sequence));
    return model;
}

/// Where the ENGINE puts each node, in model space.
///
/// `FrameState::boneWorldMatrices` is the SKINNING matrix — for a pivot rig it
/// is the identity at rest, because "a node at rest contributes nothing" is what
/// `RigConvention::PivotRelative` means — so a node's placement is its pivot
/// pushed through it. That is exactly the composition the renderer performs to
/// place an event object or a hardpoint (`BuildNodeWorld` in
/// event_emitter_pool.cpp: `translation(pivot) * bone * actorWorld`), and
/// reading `data[3]` instead would answer zero for every node and prove nothing.
std::vector<Vector3f> EvaluateAt(const io::MdxModelAdapter& adapter,
                                 const io::MdxHierarchy& hierarchy, i32 sequence, i32 timeMs) {
    ClipRef clip;
    clip.sequence = sequence; // -1 is the bind pose (pose_request.h)
    clip.timeMs = timeMs;
    PoseRequest request = PoseRequest::OneClip(clip);
    request.globalTimeMs = timeMs;
    request.world = Matrix44f::identity();
    const renderer::model::FrameState state = adapter.Evaluate(request);

    std::vector<Vector3f> out;
    out.reserve(state.boneWorldMatrices.size());
    for (usize i = 0; i < state.boneWorldMatrices.size() && i < hierarchy.Nodes().size(); ++i) {
        const Vector4f p =
            tools::MulRow(hierarchy.Nodes()[i].pivot, 1.0f, state.boneWorldMatrices[i]);
        out.push_back(Vector3f{p.x, p.y, p.z});
    }
    return out;
}

std::vector<Vector3f> EvaluateAtRest(const io::MdxModelAdapter& adapter,
                                     const io::MdxHierarchy& hierarchy) {
    return EvaluateAt(adapter, hierarchy, -1, 0);
}

void CheckClose(const Vector3f& a, const Vector3f& b, f32 eps = kEps) {
    CHECK(a.x == Catch::Approx(b.x).margin(eps));
    CHECK(a.y == Catch::Approx(b.y).margin(eps));
    CHECK(a.z == Catch::Approx(b.z).margin(eps));
}

/// Drives the whole claim over one parsed Warcraft III model: the adapter's
/// rest pose is the pivot chain, and §6's formula over it is what the overlay
/// would draw.
void CheckRestIsThePivot(const mdx::Model& model, const std::string& label) {
    INFO(label);
    io::MdxHierarchy hierarchy;
    hierarchy.Build(model);
    const io::MdxModelAdapter adapter(model);
    const std::vector<Vector3f> evaluated = EvaluateAtRest(adapter, hierarchy);
    REQUIRE(evaluated.size() == hierarchy.Nodes().size());

    renderer::model::Actor actor; // Warcraft III: scale 1, Blizzard basis.
    const Matrix44f toRender = edit::DocumentToRender(actor.worldTransform, actor.worldScale,
                                                     wem::CoordSpace::Blizzard);

    for (usize i = 0; i < evaluated.size(); ++i) {
        // A billboarded node turns to face the camera even at rest, and the
        // camera-anchored slide moves where it turns about — so its placement is
        // not its pivot and the overlay does not claim it is. Every other node
        // contributes nothing at rest, which is the claim under test.
        using NF = mdx::Node::NodeFlag;
        constexpr u32 kBillboard =
            static_cast<u32>(NF::Billboarded) | static_cast<u32>(NF::BillboardedLockX) |
            static_cast<u32>(NF::BillboardedLockY) | static_cast<u32>(NF::BillboardedLockZ) |
            static_cast<u32>(NF::CameraAnchored);
        if ((hierarchy.Nodes()[i].flags & kBillboard) != 0)
            continue;
        const Vector3f& pivot = hierarchy.Nodes()[i].pivot;
        const Vector4f drawn = tools::MulRow(pivot, 1.0f, toRender);
        INFO("node " << i);
        CheckClose(evaluated[i], Vector3f{drawn.x, drawn.y, drawn.z}, 1e-2f);
    }
}

fs::path CorpusRoot() {
    if (const char* v = std::getenv("WDX_TEST_WC3_CORPUS"); v && *v)
        return fs::path(v);
    return fs::path("C:/Projects/WhiteoutLib/Corpus/MDL");
}

std::vector<u8> ReadFile(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return {};
    return std::vector<u8>((std::istreambuf_iterator<char>(file)),
                           std::istreambuf_iterator<char>());
}

} // namespace

// ---------------------------------------------------------------------------
// G6 — the rest pose really is the rest pose
// ---------------------------------------------------------------------------

TEST_CASE("a negative sequence is the pivot rest, not the first frame", "[edit]") {
    const mdx::Model model = KeyedAtZero();
    io::MdxHierarchy hierarchy;
    hierarchy.Build(model);
    const io::MdxModelAdapter adapter(model);

    // The fixture is only worth running if the two answers differ: the child's
    // track has a key at global time 0, which is where the window would land.
    const std::vector<Vector3f> atRest = EvaluateAtRest(adapter, hierarchy);
    const std::vector<Vector3f> atZero = EvaluateAt(adapter, hierarchy, 0, 0);
    REQUIRE(atRest.size() == atZero.size());
    bool differs = false;
    for (usize i = 0; i < atRest.size(); ++i)
        differs = differs || std::abs(atRest[i].y - atZero[i].y) > 1.0f;
    CHECK(differs);

    CheckRestIsThePivot(model, "keyed-at-zero fixture");
}

TEST_CASE("the document and the adapter agree about where a node rests", "[edit]") {
    // The other end of the same chain: `fromMdx` carries the pivot as the rest,
    // and `NodeTree::worldBind` composes back to it. If these two ever part,
    // the overlay draws markers the model is not standing at.
    const mdx::Model model = KeyedAtZero();
    wem::MdxConverter converter;
    wem::Result<wem::Document> document = converter.fromMdx(model);
    REQUIRE(document.ok());
    REQUIRE_FALSE(document->models.empty());
    const wem::NodeTree& tree = document->models.front().nodes;
    REQUIRE(tree.rig == wem::RigConvention::PivotRelative);

    io::MdxHierarchy hierarchy;
    hierarchy.Build(model);
    const io::MdxModelAdapter adapter(model);
    const std::vector<Vector3f> evaluated = EvaluateAtRest(adapter, hierarchy);

    for (u32 i = 0; i < tree.size(); ++i) {
        INFO(tree.nodes[i].name);
        // Joined on the MDX `objectId` the converter carried through, not on the
        // index: `fromMdx` groups nodes by kind and the hierarchy keeps the
        // file's own order.
        const auto* objectId = tree.nodes[i].native.find("objectId");
        REQUIRE(objectId != nullptr);
        const i32 h = hierarchy.ObjectIdToNodeIndex(static_cast<i32>(objectId->value));
        REQUIRE(h >= 0);
        REQUIRE(static_cast<usize>(h) < evaluated.size());
        CheckClose(tree.worldBind(i).translation, evaluated[static_cast<usize>(h)], 1e-2f);
        CheckClose(tree.nodes[i].pivot, evaluated[static_cast<usize>(h)], 1e-2f);
    }
}

TEST_CASE("corpus Warcraft III models rest on their pivots", "[edit][corpus]") {
    const fs::path root = CorpusRoot();
    if (!fs::exists(root)) {
        WARN("no Warcraft III corpus at " << root.string() << "; set WDX_TEST_WC3_CORPUS");
        return;
    }
    // A bounded sample, SD and HD alike: the claim is about the adapter, not
    // about any one model, and a sweep here would make the suite a corpus run.
    i32 checked = 0;
    constexpr i32 kLimit = 24;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec),
         end;
         it != end && checked < kLimit; it.increment(ec)) {
        if (ec)
            break;
        if (!it->is_regular_file(ec))
            continue;
        std::string ext = it->path().extension().string();
        for (char& c : ext)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (ext != ".mdx")
            continue;
        const std::vector<u8> bytes = ReadFile(it->path());
        if (bytes.empty())
            continue;
        try {
            mdx::Parser parser;
            const mdx::Model model = parser.parse(std::span<const u8>(bytes), mdx::MDLXFormat::MDX);
            if (model.pivotPoints.empty())
                continue;
            CheckRestIsThePivot(model, it->path().filename().string());
            ++checked;
        } catch (const std::exception&) {
            continue; // Not this test's business; the parser suite owns it.
        }
    }
    CHECK(checked > 0);
}

TEST_CASE("a Warcraft III node's Local axes are its bind frame", "[edit][bind][corpus]") {
    // EDIT_MODE_BIND_ORIENTATION_PLAN.md BO5: the overlay draws a node, and
    // the Local gizmo reads its axes, by the frame `BPOS` holds. The HD
    // footman rig (the corpus keeps the two-handed one) is a Maya export whose
    // every joint is oriented.
    const fs::path path = CorpusRoot() / "TwoHandFooty/footman_two_handed_sword.mdx";
    const std::vector<u8> bytes = ReadFile(path);
    if (bytes.empty()) {
        WARN("no HD footman rig at " << path.string());
        return;
    }
    mdx::Parser parser;
    const mdx::Model model = parser.parse(std::span<const u8>(bytes), mdx::MDLXFormat::MDX);
    REQUIRE_FALSE(model.bindPoses.empty());
    wem::MdxConverter converter;
    wem::Result<wem::Document> document = converter.fromMdx(model);
    REQUIRE(document.ok());
    wem::NodeTree& tree = document->models.front().nodes;
    // As Edit Mode enters it.
    wem::SeedBindFrames(tree);
    wem::FoldPivotRotations(tree);

    const auto unit = [](const Vector3f& v) { return v * (1.0f / std::max(v.length(), 1e-12f)); };
    u32 bones = 0, turned = 0, agree = 0;
    bool hand = false;
    for (u32 n = 0; n < tree.size(); ++n) {
        if (tree.nodes[n].kind != wem::NodeKind::Bone)
            continue;
        const auto* objectId = tree.nodes[n].native.find("objectId");
        REQUIRE(objectId != nullptr);
        const std::array<f32, 12>& file = model.bindPoses[static_cast<usize>(objectId->value)];
        const Matrix44f frame = edit::NodeFrame(tree, n);
        ++bones;
        bool identity = true;
        f32 worst = 1.0f;
        for (u32 r = 0; r < 3; ++r) {
            const Vector3f row = unit(Vector3f{file[r * 3], file[r * 3 + 1], file[r * 3 + 2]});
            const Vector3f axis = unit(Vector3f{frame.data[r][0], frame.data[r][1], frame.data[r][2]});
            worst = std::min(worst, row.dot(axis));
            identity = identity && std::fabs(row.data[r] - 1.0f) < 1e-4f;
        }
        turned += !identity;
        agree += worst >= 0.9999f;
        CheckClose(Vector3f{frame.data[3][0], frame.data[3][1], frame.data[3][2]}, tree.nodes[n].pivot, 1e-3f);
        if (tree.nodes[n].name == "arm_L0_end_jnt") {
            // The left hand, named: its axes are the file's three rows.
            hand = true;
            CHECK(!identity);
            CHECK(worst >= 0.9999f);
        }
    }
    std::printf("[orient] footman rig: %u bones, %u turned by BPOS, %u drawn on their BPOS axes\n", bones, turned,
                agree);
    CHECK(hand);
    CHECK(turned > bones / 2);
    CHECK(agree == bones);
}

// ---------------------------------------------------------------------------
// G4 — the space gate
// ---------------------------------------------------------------------------

TEST_CASE("in the Warcraft III scope every term of the formula is the identity", "[edit]") {
    // Which is exactly why the next case exists: here the right formula and
    // three wrong ones all agree.
    renderer::model::Actor actor;
    REQUIRE(actor.worldScale == 1.0f);
    REQUIRE(actor.sourceSpace == renderer::kDefaultCoordSpace);

    const Matrix44f formula =
        edit::DocumentToRender(actor.worldTransform, actor.worldScale, wem::CoordSpace::Blizzard);
    const Matrix44f mistake = actor.ScaledWorldTransform();
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
            CHECK(formula.data[r][c] == Catch::Approx(mistake.data[r][c]).margin(0.0f));
}

TEST_CASE("the formula and ScaledWorldTransform disagree once a profile is not WC3", "[edit]") {
    // A StarCraft II actor: the geometry the renderer holds is in SC2's basis
    // (`toM3` rebased canonical -> SC2 on the way out) and the DOCUMENT is still
    // canonical, so `ScaledWorldTransform` applies a rotation a document-space
    // point never needed. On a symmetric model the result looks plausible.
    renderer::model::Actor actor;
    actor.worldScale = 100.0f;
    actor.sourceSpace = renderer::CoordSpace::Sc2;

    const Vector3f point{10.0f, 3.0f, 0.0f}; // Off-axis, or the error cancels.
    const Matrix44f formula =
        edit::DocumentToRender(actor.worldTransform, actor.worldScale, wem::CoordSpace::Blizzard);
    const Vector4f right = tools::MulRow(point, 1.0f, formula);
    const Vector4f wrong = tools::MulRow(point, 1.0f, actor.ScaledWorldTransform());

    // Canonical in, canonical out: the scale applies, the basis does not.
    CHECK(right.x == Catch::Approx(point.x * 100.0f).margin(1e-2f));
    CHECK(right.y == Catch::Approx(point.y * 100.0f).margin(1e-2f));
    const f32 delta = std::sqrt((right.x - wrong.x) * (right.x - wrong.x) +
                                (right.y - wrong.y) * (right.y - wrong.y) +
                                (right.z - wrong.z) * (right.z - wrong.z));
    CHECK(delta > 1.0f);
}

TEST_CASE("a document stated in SC2 space is rebased, a canonical one is not", "[edit]") {
    // `Document::space` is canonical for everything WEM writes today (§6.4), so
    // this is the arrangement that only a synthetic fixture can reach — and the
    // one that catches a formula written against the actor's basis instead of
    // the document's.
    const Matrix44f world = Matrix44f::identity();
    const Vector3f point{10.0f, 3.0f, 0.0f};

    const Vector4f blizzard =
        tools::MulRow(point, 1.0f, edit::DocumentToRender(world, 1.0f, wem::CoordSpace::Blizzard));
    CHECK(blizzard.x == Catch::Approx(point.x).margin(1e-4f));
    CHECK(blizzard.y == Catch::Approx(point.y).margin(1e-4f));

    const Vector4f sc2 =
        tools::MulRow(point, 1.0f, edit::DocumentToRender(world, 1.0f, wem::CoordSpace::Sc2));
    const Vector3f expected = renderer::CoordinateSystem::ConvertPoint(
        renderer::CoordSpace::Sc2, renderer::kDefaultCoordSpace, point);
    CheckClose(Vector3f{sc2.x, sc2.y, sc2.z}, expected);
    // And the two really are different, or this case proves nothing.
    CHECK(std::abs(sc2.x - blizzard.x) + std::abs(sc2.y - blizzard.y) > 1.0f);
}
