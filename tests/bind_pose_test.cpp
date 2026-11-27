// ============================================================================
// T1 — `BPOS` across the WEM converter (EDIT_MODE_TPOSE_DESIGN.md §3.3, §10;
// EDIT_MODE_TPOSE_PLAN.md §4).
//
// MDX has no rest orientation but this chunk, and the WEM converter used to
// drop it: a `.mdx` -> WEM -> `.mdx` trip lost it on 3,910 corpus models. It
// comes back as a second `NodeTree::poseSchema` entry, "mdxBindPose", in model
// space, NOT the authoritative one and NOT `Matrix` — the two decisions P2
// measured, and the two this file holds.
//
// What is asserted, in the order a frame meets it: twelve floats are a
// row-major 3x3 and a position (not three rows of four); the array is one
// frame per `objectId` and then one per camera; the decomposition recomposes;
// the tree still says `PivotRelative` and binds at the identity; and a model
// without the chunk is untouched.
//
// Skips with a warning when the corpus is not there. `WDX_TEST_WC3_CORPUS`
// points elsewhere; `WDX_BPOS_LIMIT` caps the sweep.
// ============================================================================

#include <whiteout/models/mdx/parser.h>
#include <whiteout/models/mdx/structures.h>
#include <whiteout/models/mdx/writer.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/nodes/tree.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <vector>

using namespace whiteout;
namespace wem = ::whiteout::models::wem;
namespace fs = std::filesystem;

namespace {

constexpr const char* kEntry = "mdxBindPose";

fs::path MdlRoot() {
    if (const char* v = std::getenv("WDX_TEST_WC3_CORPUS"); v && *v)
        return fs::path(v);
    return fs::path("C:/Projects/WhiteoutLib/Corpus/MDL");
}

/// @p path as UTF-8. `path::string()` goes through the ANSI code page here and
/// throws on a name the corpus has.
std::string Utf8(const fs::path& path) {
    const std::u8string text = path.generic_u8string();
    return std::string(text.begin(), text.end());
}

std::vector<u8> ReadFile(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return {};
    return std::vector<u8>((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
}

std::vector<fs::path> MdxFiles() {
    std::vector<fs::path> out;
    std::error_code error;
    const fs::path root = MdlRoot();
    if (!fs::exists(root, error))
        return out;
    for (fs::recursive_directory_iterator it(root, error), end; it != end; it.increment(error)) {
        if (error)
            break;
        if (!it->is_regular_file(error))
            continue;
        std::string extension = Utf8(it->path().extension());
        for (char& c : extension)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (extension == ".mdx")
            out.push_back(it->path());
    }
    std::sort(out.begin(), out.end());
    if (const char* v = std::getenv("WDX_BPOS_LIMIT"); v && *v) {
        const std::size_t limit = static_cast<std::size_t>(std::atoi(v));
        if (limit > 0 && out.size() > limit)
            out.resize(limit);
    }
    return out;
}

/// The file's own `BPOS`, read off the bytes rather than through a second
/// parse: the chunk is `count` and then 48 bytes a frame, and walking to it is
/// twenty lines against a parser that throws on the corpus's protected models.
std::vector<std::array<f32, 12>> ReadBpos(const std::vector<u8>& bytes) {
    std::vector<std::array<f32, 12>> out;
    const auto word = [&bytes](std::size_t at) {
        u32 v = 0;
        std::memcpy(&v, bytes.data() + at, 4);
        return v;
    };
    if (bytes.size() < 8 || std::memcmp(bytes.data(), "MDLX", 4) != 0)
        return out;
    std::size_t at = 4;
    while (at + 8 <= bytes.size()) {
        const std::size_t size = word(at + 4);
        const std::size_t body = at + 8;
        if (body + size > bytes.size())
            break;
        if (std::memcmp(bytes.data() + at, "BPOS", 4) == 0 && size >= 4) {
            const u32 count = word(body);
            if (4 + static_cast<std::size_t>(count) * 48 <= size) {
                out.resize(count);
                for (u32 i = 0; i < count; ++i)
                    std::memcpy(out[i].data(), bytes.data() + body + 4 + std::size_t(i) * 48, 48);
            }
            return out;
        }
        at = body + size;
    }
    return out;
}

/// The largest absolute difference between two frames, in the file's own units.
f32 FrameGap(const std::array<f32, 12>& a, const std::array<f32, 12>& b) {
    f32 worst = 0;
    for (std::size_t i = 0; i < 12; ++i)
        worst = std::max(worst, std::fabs(a[i] - b[i]));
    return worst;
}

/// Which object ids of @p model are carriers: every numbered node but a bone
/// and a helper, whose frame the game never reads and whose turn an import
/// drops (EDIT_MODE_BIND_ORIENTATION_PLAN.md P4).
std::vector<bool> CarrierIds(const mdx::Model& model) {
    std::vector<bool> out(model.pivotPoints.size(), false);
    const auto mark = [&](const auto& records) {
        for (const auto& record : records)
            if (record.node.objectId < out.size())
                out[record.node.objectId] = true;
    };
    mark(model.attachments);
    mark(model.lights);
    mark(model.particleEmitters);
    mark(model.particleEmitters2);
    mark(model.ribbonEmitters);
    mark(model.cornEmitters);
    mark(model.eventObjects);
    mark(model.collisionShapes);
    return out;
}

u32 EntryOf(const wem::NodeTree& tree) {
    for (u32 i = 0; i < tree.poseSchema.size(); ++i)
        if (tree.poseSchema[i].name == kEntry)
            return i;
    return wem::kInvalidIndex;
}

} // namespace

TEST_CASE("BPOS survives the WEM converter, frame for frame", "[bpos][roundtrip][corpus]") {
    const std::vector<fs::path> files = MdxFiles();
    if (files.empty()) {
        WARN("no .mdx corpus at " << Utf8(MdlRoot()));
        return;
    }
    const wem::MdxConverter converter;
    std::size_t carried = 0, frames = 0, wrongLength = 0, parseFailed = 0, paddingOnly = 0;
    std::size_t carrierFrames = 0, carrierTurned = 0, carrierMoved = 0;
    std::size_t carrierModels = 0, camerasOmitted = 0;
    f32 worstGap = 0;
    std::string worstAt;
    std::size_t over = 0;
    std::string firstOver;
    for (const fs::path& path : files) {
        const std::vector<u8> bytes = ReadFile(path);
        if (bytes.empty())
            continue;
        const std::vector<std::array<f32, 12>> source = ReadBpos(bytes);
        if (source.empty())
            continue;
        ++carried;
        wem::Result<wem::Document> imported = converter.importFromBytes(std::span<const u8>(bytes));
        if (!imported.ok() || imported.value->models.empty()) {
            // The corpus has 419 protected models the parser refuses. They are
            // counted, not asserted on.
            ++parseFailed;
            --carried;
            continue;
        }
        wem::Result<mdx::Model> written =
            converter.toMdx(*imported.value, imported.value->defaultProfile, 900);
        REQUIRE(written.ok());
        // A file that stops at its objects leaves its cameras' frames out
        // (Highlord_portrait.mdx's Portrait_Camera): the export writes them,
        // and the objects' frames are compared as any others are.
        const bool camerasLeftOut =
            written.value->bindPoses.size() > source.size() &&
            source.size() + written.value->cameras.size() == written.value->bindPoses.size();
        camerasOmitted += camerasLeftOut;
        if (written.value->bindPoses.size() != source.size() && !camerasLeftOut) {
            ++wrongLength;
            // Measured: the only models that disagree run PAST the objects and
            // the cameras, and every frame there is `ReadBinBindPose`'s own
            // identity fill. Padding, which belongs to no node and no camera.
            const std::array<f32, 12> identity{1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
            bool padding = written.value->bindPoses.size() < source.size();
            for (std::size_t i = written.value->bindPoses.size(); padding && i < source.size();
                 ++i) {
                padding = FrameGap(source[i], identity) == 0;
            }
            if (padding)
                ++paddingOnly;
            else if (firstOver.empty())
                firstOver = Utf8(path.filename()) + " length " +
                            std::to_string(written.value->bindPoses.size()) + " for " +
                            std::to_string(source.size());
            continue;
        }
        const std::vector<bool> carriers = CarrierIds(*written.value);
        bool anyTurned = false;
        for (std::size_t i = 0; i < source.size(); ++i) {
            ++frames;
            if (i < carriers.size() && carriers[i]) {
                // A carrier comes back as the identity at the bytes it stood
                // at: its turn is dropped and nothing else is.
                ++carrierFrames;
                std::array<f32, 12> expected{1, 0, 0, 0, 1, 0, 0, 0, 1, source[i][9], source[i][10],
                                             source[i][11]};
                const bool turned = FrameGap(source[i], expected) > 0;
                carrierTurned += turned;
                anyTurned = anyTurned || turned;
                if (FrameGap(written.value->bindPoses[i], expected) != 0) {
                    ++carrierMoved;
                    if (firstOver.empty())
                        firstOver = Utf8(path.filename()) + " carrier frame " + std::to_string(i);
                }
                continue;
            }
            // The frame's own scale: a position 3,000 units out cannot be held
            // to the same absolute error as a basis vector of 1.
            f32 size = 1;
            for (const f32 v : source[i])
                size = std::max(size, std::fabs(v));
            const f32 gap = FrameGap(source[i], written.value->bindPoses[i]) / size;
            if (gap > worstGap) {
                worstGap = gap;
                worstAt = Utf8(path.filename()) + " frame " + std::to_string(i);
            }
            if (gap > 1e-3f) {
                ++over;
                if (firstOver.empty())
                    firstOver = Utf8(path.filename()) + " frame " + std::to_string(i);
            }
        }
        carrierModels += anyTurned;
    }
    std::printf("[bpos] %zu models carry BPOS, %zu frames; %zu shorter (%zu of them trailing "
                "identity padding); %zu leave their cameras out; worst relative gap %.3e at %s; %zu "
                "over 1e-3 (%s); %zu models did not parse\n",
                carried, frames, wrongLength, paddingOnly, camerasOmitted, static_cast<double>(worstGap),
                worstAt.c_str(), over, firstOver.c_str(), parseFailed);
    std::printf("[bpos] %zu carrier frames, %zu of them turned in the file (in %zu models) and "
                "written as the identity; %zu not at their bytes\n",
                carrierFrames, carrierTurned, carrierModels, carrierMoved);
    // P4: a carrier's turn is dropped and its position bytes are kept. D§2
    // counted 96 turned carrier frames in at most 33 models on the whole
    // corpus.
    CHECK(carrierMoved == 0);
    CHECK(carrierTurned <= 96);
    CHECK(carrierModels <= 33);
    // The shipped war3.w3mod tree left the loose corpus on 2026-09-29 (shipped
    // files are read from CASC now): the custom models left carry 202.
    REQUIRE(carried >= 200);
    // The layout — one frame per object id, then one per camera — is exact:
    // 3,944 of the 3,947 models that carry the chunk came back the same length,
    // and the three that do not (`Owl`, `diablo2`, `test`) each end in one
    // identity frame that belongs to no node and no camera.
    CHECK(wrongLength == paddingOnly);
    CHECK(wrongLength <= 3);
    // The values are not: the frame is stored as a TRS, and a rotation that
    // goes to a quaternion and back is float32-exact only to rounding. P2's one
    // measured exception (`orcbarracksdeath.mdx`, whose 3x3 is not a rotation
    // times a per-axis scale) is the only frame allowed past 1e-3 relative.
    CHECK(over <= 1);
}

TEST_CASE("the entry is the second pose, in model space, stored as a TRS", "[bpos][schema]") {
    const fs::path path = MdlRoot() / "war3.w3mod/_hd.w3mod/units/human/footman/footman.mdx";
    const std::vector<u8> bytes = ReadFile(path);
    if (bytes.empty()) {
        WARN("no HD footman at " << Utf8(path));
        return;
    }
    const wem::MdxConverter converter;
    wem::Result<wem::Document> imported = converter.importFromBytes(std::span<const u8>(bytes));
    REQUIRE(imported.ok());
    const wem::NodeTree& tree = imported.value->models.front().nodes;
    const u32 entry = EntryOf(tree);
    REQUIRE(entry != wem::kInvalidIndex);
    CHECK(entry == 1);
    CHECK(tree.poseSchema[entry].space == wem::PoseSpace::Model);
    CHECK(tree.poseSchema[entry].storage == wem::PoseStorage::Trs);
    CHECK_FALSE(tree.poseSchema[entry].inverse);
    // P2, as assertions: the tree still binds at the identity, so nothing
    // downstream reads the entry as a bind.
    CHECK(tree.authoritativePose == 0);
    CHECK(tree.rig == wem::RigConvention::PivotRelative);
    CHECK(tree.inferredRig() == wem::RigConvention::PivotRelative);
    for (u32 n = 0; n < tree.size(); ++n) {
        const Matrix44f inverse = tree.inverseBindMatrix(n);
        const Matrix44f expected = Matrix44f::inverse(wem::ToMatrix(tree.worldBind(n)));
        for (i32 r = 0; r < 4; ++r)
            for (i32 c = 0; c < 4; ++c)
                REQUIRE(std::fabs(inverse.data[r][c] - expected.data[r][c]) < 1e-4f);
    }
}

TEST_CASE("a bind frame is a row-major 3x3 and then the pivot", "[bpos][convention]") {
    const fs::path path = MdlRoot() / "war3.w3mod/_hd.w3mod/units/human/footman/footman.mdx";
    const std::vector<u8> bytes = ReadFile(path);
    if (bytes.empty()) {
        WARN("no HD footman at " << Utf8(path));
        return;
    }
    const wem::MdxConverter converter;
    wem::Result<wem::Document> imported = converter.importFromBytes(std::span<const u8>(bytes));
    REQUIRE(imported.ok());
    const wem::NodeTree& tree = imported.value->models.front().nodes;
    const u32 entry = EntryOf(tree);
    REQUIRE(entry != wem::kInvalidIndex);

    // §3.3: the position IS the node's pivot — the chunk adds orientations and
    // no positions at all.
    u32 atPivot = 0, bones = 0;
    for (u32 n = 0; n < tree.size(); ++n) {
        if (tree.nodes[n].kind != wem::NodeKind::Bone)
            continue;
        ++bones;
        const wem::Transform pose = tree.poseOf(n, entry);
        const Vector3f& pivot = tree.nodes[n].pivot;
        if ((pose.translation - pivot).length() < 0.01f)
            ++atPivot;
    }
    REQUIRE(bones > 0);
    CHECK(atPivot == bones);

    // And a Maya joint orient: every chain bone has one local axis pointing at
    // its child. Read back THROUGH WEM, which is what T1 is for.
    u32 chain = 0, aimed = 0;
    for (u32 n = 0; n < tree.size(); ++n) {
        if (tree.nodes[n].kind != wem::NodeKind::Bone)
            continue;
        const wem::NodeRange children = tree.children(n);
        if (children.size() != 1)
            continue;
        const u32 child = children[0];
        if (tree.nodes[child].kind != wem::NodeKind::Bone)
            continue;
        const Vector3f to = tree.nodes[child].pivot - tree.nodes[n].pivot;
        if (to.length() < 1e-3f)
            continue;
        ++chain;
        const Matrix44f frame = tree.poseMatrixOf(n, entry);
        const Vector3f unit = to * (1.0f / to.length());
        f32 best = 0;
        for (i32 r = 0; r < 3; ++r) {
            Vector3f axis{frame.data[r][0], frame.data[r][1], frame.data[r][2]};
            const f32 length = axis.length();
            if (length < 1e-6f)
                continue;
            axis = axis * (1.0f / length);
            best = std::max(best, std::fabs(axis.dot(unit)));
        }
        if (best >= 0.999f)
            ++aimed;
    }
    // 37 of the footman's 40 chain bones, measured on the file itself: the two
    // feet and the helmet are the exceptions, and a foot's orient pointing
    // along the foot rather than at the toe is the Maya convention for an end,
    // not a WEM loss.
    std::printf("[bpos] footman: %u chain bones, %u with an axis on their child\n", chain, aimed);
    REQUIRE(chain > 20);
    CHECK(aimed * 10 >= chain * 9);
}

TEST_CASE("a model without the chunk gains nothing", "[bpos][absent]") {
    mdx::Model source;
    source.version = 800;
    source.modelName = "plain";
    mdx::Sequence stand;
    stand.name = "Stand";
    stand.intervalStart = 0;
    stand.intervalEnd = 1000;
    source.sequences.push_back(stand);
    mdx::Bone bone;
    bone.node.name = "root";
    bone.node.objectId = 0;
    bone.node.parentId = mdx::Node::NO_PARENT;
    source.bones.push_back(bone);
    source.pivotPoints.push_back(Vector3f{0, 0, 0});

    const wem::MdxConverter converter;
    wem::Result<wem::Document> imported = converter.fromMdx(source);
    REQUIRE(imported.ok());
    const wem::NodeTree& tree = imported.value->models.front().nodes;
    CHECK(tree.poseSchema.size() == 1);
    CHECK(EntryOf(tree) == wem::kInvalidIndex);
    wem::Result<mdx::Model> written =
        converter.toMdx(*imported.value, imported.value->defaultProfile, 900);
    REQUIRE(written.ok());
    CHECK(written.value->bindPoses.empty());
}

TEST_CASE("a FaceFX model without the chunk gains identity frames", "[bpos][facefx]") {
    // The game reads every bound node's frame when the face plays, and with no
    // chunk that read is a null pointer (EDIT_MODE_BIND_ORIENTATION_DESIGN.md
    // §8.2). An SD model given an actor is the case: it never had one.
    mdx::Model source;
    source.version = 800;
    source.modelName = "faced";
    mdx::Sequence stand;
    stand.name = "Stand";
    stand.intervalStart = 0;
    stand.intervalEnd = 1000;
    source.sequences.push_back(stand);
    mdx::Bone bone;
    bone.node.name = "bone_head";
    bone.node.objectId = 0;
    bone.node.parentId = mdx::Node::NO_PARENT;
    source.bones.push_back(bone);
    mdx::Helper helper;
    helper.node.name = "bone_jaw";
    helper.node.objectId = 1;
    helper.node.parentId = 0;
    source.helpers.push_back(helper);
    source.pivotPoints = {Vector3f{0, 0, 60}, Vector3f{2, 0, 55}};
    mdx::Camera camera;
    camera.name = "Portrait";
    camera.position = Vector3f{120, -40, 90};
    source.cameras.push_back(camera);
    source.faceEffects.push_back({"Node", "Units/Human/Footman/Footman.facefx"});

    const wem::MdxConverter converter;
    wem::Result<wem::Document> imported = converter.fromMdx(source);
    REQUIRE(imported.ok());
    CHECK(EntryOf(imported.value->models.front().nodes) == wem::kInvalidIndex);
    wem::Result<mdx::Model> written =
        converter.toMdx(*imported.value, imported.value->defaultProfile, 1800);
    REQUIRE(written.ok());
    REQUIRE(written.value->faceEffects.size() == 1);

    const auto expect = [](const mdx::Model& model) {
        // One per object id, then one per camera: the length the game reads.
        REQUIRE(model.bindPoses.size() == model.pivotPoints.size() + model.cameras.size());
        for (std::size_t i = 0; i < model.bindPoses.size(); ++i) {
            const Vector3f at = i < model.pivotPoints.size()
                                    ? model.pivotPoints[i]
                                    : model.cameras[i - model.pivotPoints.size()].position;
            const std::array<f32, 12> identity{1, 0, 0, 0, 1, 0, 0, 0, 1, at.x, at.y, at.z};
            CHECK(FrameGap(model.bindPoses[i], identity) == 0);
        }
    };
    expect(*written.value);
    CHECK(written.value->bindPoses.size() == 3);

    // And through the text form, which writes the chunk as `BindPose`.
    mdx::Writer writer;
    const std::vector<u8> text = writer.write(*written.value, mdx::MDLXFormat::MDL);
    mdx::Parser parser;
    const mdx::Model reread = parser.parse(std::span<const u8>(text), mdx::MDLXFormat::MDL);
    expect(reread);
    CHECK(reread.bindPoses.size() == 3);
}
