// A model's FaceFX actor in Edit Mode (FACEFX_WRITER_DESIGN.md §8): the model
// as the game binds the actor's bones, the frames it was fitted at, Align to
// Actor, and with FrostFace the fit, the face saved as WFD or a game's files
// (across the games too) and the bones the optimize pass keeps.
//
// The fit's oracle is the game's own chain, `skin[X] = Bind[X]^-1 . L .
// Bind[parent]`: an actor carried over to an edited model must move each bone
// as it did, at rest and in every pose. The optimize pass's is the game's rule
// that an actor plays nothing once one of its bones is missing from the model
// (`ProcessFacialAnimation`).

#include <catch2/catch_test_macros.hpp>

#include "edit/edit_session.h"
#include "edit/facefx_edit.h"
#include "edit/node_edits.h"
#include "io/mdx_model_adapter.h"
#include "io/wem/wem_export.h"
#include "whiteout/flakes/content_provider.h"

#if WDX_HAVE_FACE
#include "face/face_fit.h"
#include "face/model_frames.h"
#include "io/file_content_provider.h"
#include "io/storage/casc_registry.h"

#include <frostface/wfd/convert.h>
#include <frostface/wfd/document.h>
#include <frostface/wfd/parser.h>
#if WDX_ENABLE_M3
#include <whiteout/models/m3/m3.h>
#endif
#include <whiteout/models/mdx/parser.h>
#include <whiteout/models/wem/validate.h>
#endif

#include <whiteout/models/mdx/mdx.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/reflect_bytes.h>
#include <whiteout/models/wem/rigging/rebind.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <map>
#include <random>
#include <set>
#include <span>
#include <string>
#include <vector>

using namespace whiteout::flakes;
namespace fs = std::filesystem;
namespace wem = whiteout::models::wem;

namespace {

using Bytes = std::vector<u8>;

std::string Lower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

// ---- Frames, in doubles. Row vectors: v' = v . m ----

using M4 = std::array<std::array<double, 4>, 4>;

M4 Identity() {
    M4 m{};
    for (int i = 0; i < 4; ++i)
        m[i][i] = 1.0;
    return m;
}

M4 Mul(const M4& a, const M4& b) {
    M4 out{};
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
            for (int k = 0; k < 4; ++k)
                out[r][c] += a[r][k] * b[k][c];
    return out;
}

/// An affine row-vector matrix's inverse.
M4 Invert(const M4& m) {
    const double det = m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) -
                       m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
                       m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
    M4 out = Identity();
    out[0][0] = (m[1][1] * m[2][2] - m[1][2] * m[2][1]) / det;
    out[0][1] = (m[0][2] * m[2][1] - m[0][1] * m[2][2]) / det;
    out[0][2] = (m[0][1] * m[1][2] - m[0][2] * m[1][1]) / det;
    out[1][0] = (m[1][2] * m[2][0] - m[1][0] * m[2][2]) / det;
    out[1][1] = (m[0][0] * m[2][2] - m[0][2] * m[2][0]) / det;
    out[1][2] = (m[0][2] * m[1][0] - m[0][0] * m[1][2]) / det;
    out[2][0] = (m[1][0] * m[2][1] - m[1][1] * m[2][0]) / det;
    out[2][1] = (m[0][1] * m[2][0] - m[0][0] * m[2][1]) / det;
    out[2][2] = (m[0][0] * m[1][1] - m[0][1] * m[1][0]) / det;
    for (int c = 0; c < 3; ++c) {
        out[3][c] = 0.0;
        for (int k = 0; k < 3; ++k)
            out[3][c] -= m[3][k] * out[k][c];
    }
    return out;
}

double Distance(const M4& a, const M4& b) {
    double worst = 0.0;
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
            worst = std::max(worst, std::fabs(a[r][c] - b[r][c]));
    return worst;
}

M4 FromFrame(const face::BindFrame& f) {
    M4 m = Identity();
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c)
            m[r][c] = f[static_cast<usize>(r * 3 + c)];
    for (int c = 0; c < 3; ++c)
        m[3][c] = f[static_cast<usize>(9 + c)];
    return m;
}

/// The rotation of a unit quaternion (x, y, z, w) turning column vectors.
std::array<std::array<double, 3>, 3> RotationOf(double x, double y, double z, double w) {
    const double n = std::sqrt(x * x + y * y + z * z + w * w);
    x /= n;
    y /= n;
    z /= n;
    w /= n;
    return {{{1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)},
             {2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)},
             {2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)}}};
}

/// A random rotation and a translation within @p reach, as a `BPOS` frame.
face::BindFrame RandomFrame(std::mt19937& random, double reach) {
    std::normal_distribution<double> normal;
    std::uniform_real_distribution<double> uniform(-reach, reach);
    const auto r = RotationOf(normal(random), normal(random), normal(random), normal(random));
    face::BindFrame f{};
    for (usize i = 0; i < 3; ++i)
        for (usize j = 0; j < 3; ++j)
            f[i * 3 + j] = static_cast<f32>(r[j][i]);
    for (usize j = 0; j < 3; ++j)
        f[9 + j] = static_cast<f32>(uniform(random));
    return f;
}

double FrameGap(const face::BindFrame& a, const face::BindFrame& b) {
    double worst = 0.0;
    for (usize i = 0; i < 12; ++i)
        worst = std::max(worst, static_cast<double>(std::fabs(a[i] - b[i])));
    return worst;
}

face::BindFrame BindOf(const face::BindModel& rig, const std::string& name) {
    const u32 n = rig.Find(name);
    return n < rig.nodes.size() ? rig.nodes[n].bind : face::kIdentityFrame;
}

face::BindFrame FittedOf(const face::BindModel& rig, const std::string& name) {
    const u32 n = rig.Find(name);
    return n < rig.nodes.size() && rig.nodes[n].fitted ? *rig.nodes[n].fitted : face::kIdentityFrame;
}

/// A provider of the files it was handed, and of nothing else.
class HeldFiles final : public io::IContentProvider {
public:
    std::map<std::string, Bytes> files;
    std::vector<std::string> asked;

    io::RequestId Request(const io::ContentRef& ref, io::CompletionCallback cb) override {
        io::RequestResult result;
        const std::string path = ref.path;
        asked.push_back(path);
        if (const auto found = files.find(path); found != files.end()) {
            result.ok = true;
            result.data = found->second;
        }
        cb(std::move(result));
        return ++last_;
    }
    using io::IContentProvider::Request;
    void Wait(io::RequestId) override {}
    void Cancel(io::RequestId) override {}
    void Pump() override {}

private:
    io::RequestId last_ = io::kInvalidRequestId;
};

/// root - face - bone_head - jaw, and lip under bone_head, every one at a bind
/// frame of its own; the actor at @p actorPath.
whiteout::mdx::Model MakeSpeaker(const std::string& actorPath, std::mt19937& random) {
    namespace mdx = whiteout::mdx;
    mdx::Model model;
    model.version = 1000;
    model.modelName = "speaker";
    mdx::Sequence stand;
    stand.name = "Stand";
    stand.intervalEnd = 1000;
    model.sequences.push_back(stand);
    const auto bone = [&](const std::string& name, u32 parent, const face::BindFrame& bind) {
        mdx::Bone record;
        record.node.name = name;
        record.node.objectId = static_cast<u32>(model.bones.size());
        record.node.parentId = parent;
        record.node.type = mdx::Node::NodeType::Bone;
        model.pivotPoints.push_back({bind[9], bind[10], bind[11]});
        model.bindPoses.push_back(bind);
        model.bones.push_back(record);
        return record.node.objectId;
    };
    const u32 root = bone("root", mdx::Node::NO_PARENT, face::kIdentityFrame);
    const u32 face = bone("face", root, RandomFrame(random, 30.0));
    const u32 head = bone("bone_head", face, RandomFrame(random, 30.0));
    bone("jaw", head, RandomFrame(random, 30.0));
    bone("lip", head, RandomFrame(random, 30.0));
    model.faceEffects.push_back({"Node", actorPath});
    return model;
}

/// The speaker as Edit Mode enters it: bind frames seeded, the FaceFX fit row
/// at them, and the actor's rig noted.
edit::EditSession EnteredSpeaker(std::mt19937& random, wem::ProfileId profile = wem::ProfileId::Wc3Reforged) {
    io::MdxModelAdapter adapter(MakeSpeaker("speaker.facefx", random));
    io::WemExportResult converted = io::ExportModelToWem(adapter);
    REQUIRE(converted.ok());
    wem::Document document = std::move(*converted.document);
    for (wem::Model& model : document.models) {
        wem::SeedBindFrames(model.nodes);
        wem::FoldPivotRotations(model.nodes);
        edit::SeedFaceFxFit(model.nodes);
    }
    if (profile == wem::ProfileId::Wc3Classic) {
        // A Classic-only document: no HD profile carried beside it.
        document.declare(wem::ProfileId::Wc3Classic);
        document.profiles = {wem::ProfileId::Wc3Classic};
        document.defaultProfile = wem::ProfileId::Wc3Classic;
    }
    edit::EditSession session(std::move(document), profile);
    edit::NoteFaceFxRig(session);
    return session;
}

u32 NodeNamed(const wem::NodeTree& tree, const std::string& name) {
    for (u32 n = 0; n < tree.size(); ++n)
        if (tree.nodes[n].name == name && !tree.nodes[n].removed)
            return n;
    return wem::kInvalidNode;
}

Matrix44f TurnAt(const Quaternion& turn, const Vector3f& at) {
    wem::Transform t;
    t.rotation = turn;
    return Matrix44f::translation(at * -1.0f) * wem::ToMatrix(t) * Matrix44f::translation(at);
}

/// What the form and Save commit for a face saved: the node repointed at
/// @p path, and the fit set at the frames, one step.
void Repoint(edit::EditSession& session, const std::string& path) {
    REQUIRE(edit::PointFaceFxAt(session, path, "Save as WFD"));
    CHECK(wem::FaceFxActorPath(session.Document().models[session.ModelIndex()]) == path);
}

} // namespace

TEST_CASE("an actor beside the model, under its name, is the model's own", "[facefx]") {
    CHECK(edit::IsOwnFaceFxActor("Arthas", "Arthas.facefx"));
    CHECK(edit::IsOwnFaceFxActor("Arthas", "arthas_2.FaceFX"));
    CHECK(edit::IsOwnFaceFxActor("arthas", "ARTHAS_17.facefx"));
    CHECK_FALSE(edit::IsOwnFaceFxActor("Arthas", "Units/Human/Arthas/Arthas.facefx"));
    CHECK_FALSE(edit::IsOwnFaceFxActor("Arthas", "other.facefx"));
    CHECK_FALSE(edit::IsOwnFaceFxActor("Arthas", "Arthas_.facefx"));
    CHECK_FALSE(edit::IsOwnFaceFxActor("Arthas", "Arthas_x.facefx"));
    CHECK_FALSE(edit::IsOwnFaceFxActor("Arth", "Arthas.facefx"));
}

TEST_CASE("a regenerated actor is named after its model and never over a file it does not own", "[facefx]") {
    const std::set<std::string> files = {"arthas.facefx", "arthas_2.facefx"};
    const auto taken = [&](const std::string& name) { return files.count(Lower(name)) != 0; };
    const auto none = [](const std::string&) { return false; };
    CHECK(edit::RegeneratedActorPath("Arthas", "Units/Human/Arthas/Arthas.facefx", none) == "Arthas.facefx");
    CHECK(edit::RegeneratedActorPath("Arthas", "Units/Human/Arthas/Arthas.facefx", taken) == "Arthas_3.facefx");
    // Its own file, from the last time, is written over.
    CHECK(edit::RegeneratedActorPath("Arthas", "arthas.FACEFX", taken) == "Arthas.facefx");
    CHECK(edit::RegeneratedActorPath("Arthas", "Arthas_2.facefx", taken) == "Arthas_2.facefx");

    // A picked file is stored by its source name, as shipped models store it.
    CHECK(edit::StoredFaceFxPath("Units/Human/Arthas/Arthas.facefx_ingame") == "Units/Human/Arthas/Arthas.facefx");
    CHECK(edit::StoredFaceFxPath("ArcLancer.FaceFX_InGame") == "ArcLancer.facefx");
    CHECK(edit::StoredFaceFxPath("ArcLancer.FACEFX") == "ArcLancer.facefx");
    CHECK(edit::StoredFaceFxPath("actor.bin") == "actor.bin");
}

TEST_CASE("a WFD beside the model is its own, saved under the model's name", "[facefx]") {
    CHECK(edit::IsOwnFaceFxActor("Arthas", "Arthas.wfd"));
    CHECK(edit::IsOwnFaceFxActor("Arthas", "anything.WFD"));
    CHECK(edit::IsOwnFaceFxActor("Arthas", "face.wfd.json"));
    CHECK_FALSE(edit::IsOwnFaceFxActor("Arthas", "Faces/Arthas.wfd"));
    CHECK_FALSE(edit::IsOwnFaceFxActor("Arthas", "Arthas.json"));
    const std::set<std::string> files = {"arthas.wfd"};
    const auto taken = [&](const std::string& name) { return files.count(Lower(name)) != 0; };
    CHECK(edit::RegeneratedActorPath("Arthas", "Units/Human/Arthas/Arthas.facefx", taken, ".wfd") == "Arthas_2.wfd");
    CHECK(edit::RegeneratedActorPath("Arthas", "arthas.WFD", taken, ".wfd") == "Arthas.wfd");
    CHECK(edit::StoredFaceFxPath("Faces/Arthas.wfd") == "Faces/Arthas.wfd");
}

TEST_CASE("the model is what the game binds an actor's bones to", "[facefx]") {
    std::mt19937 random(23);
    edit::EditSession session = EnteredSpeaker(random);
    const face::BindModel opened = edit::FaceFxRigOf(session);
    // The FAFX entry is not a bone; the five nodes are, parents first.
    REQUIRE(opened.nodes.size() == 5);
    const u32 head = opened.Find("bone_head");
    REQUIRE(head != face::kNoNode);
    CHECK(opened.nodes[head].parent == opened.Find("face"));
    CHECK(opened.nodes[opened.Find("root")].parent == face::kNoNode);
    for (const face::BindNode& node : opened.nodes) {
        INFO(node.name);
        REQUIRE(node.fitted.has_value());
        CHECK(FrameGap(*node.fitted, node.bind) < 1e-6);
    }
    // The node above the head goes: the head hangs under the root now, where
    // it was.
    REQUIRE(session.RemoveNodeSet({NodeNamed(*session.Nodes(), "face")}));
    const face::BindModel now = edit::FaceFxRigOf(session);
    CHECK(now.nodes.size() == 4);
    CHECK(now.nodes[now.Find("bone_head")].parent == now.Find("root"));
    CHECK(FrameGap(BindOf(now, "bone_head"), BindOf(opened, "bone_head")) < 1e-4);

    // What a fit plans from: the model the actor was fitted to, and the model
    // as it stands; an actor nothing was fitted to here, the latter twice.
    const edit::FaceFxFitModels own = edit::FaceFxFitModelsOf(session, "Speaker.FaceFX");
    CHECK(own.before.nodes.size() == 5);
    CHECK(own.after.nodes.size() == 4);
    const edit::FaceFxFitModels other = edit::FaceFxFitModelsOf(session, "other.facefx");
    CHECK(other.before.nodes.size() == 4);
    CHECK(edit::FittedFaceFxRig(session, "other.facefx") == nullptr);
}

TEST_CASE("the frames an actor was fitted at follow a re-bind of the mesh, not one of the bones", "[facefx]") {
    std::mt19937 random(41);
    edit::EditSession session = EnteredSpeaker(random);
    wem::NodeTree& tree = *session.Nodes();
    const u32 lip = NodeNamed(tree, "lip");
    const face::BindModel opened = edit::FaceFxRigOf(session);

    // A Move in Nodes is a re-bind: the bind moves, the fit stays.
    wem::Transform local = tree.nodes[lip].local;
    local.translation = local.translation + Vector3f{0, 2, 0};
    REQUIRE(session.Commit(edit::SetNodeLocal(tree, lip, local)));
    face::BindModel now = edit::FaceFxRigOf(session);
    CHECK(FrameGap(FittedOf(now, "lip"), BindOf(opened, "lip")) < 1e-6);
    CHECK(FrameGap(BindOf(now, "lip"), BindOf(opened, "lip")) > 1.0);

    // Make Rest moves the mesh with the frames: the fit goes along.
    REQUIRE(session.Undo());
    std::vector<wem::Transform> rest(tree.size());
    const Quaternion turn = Quaternion::from_axis_angle({0, 0, 1}, 0.35f);
    for (u32 n = 0; n < tree.size(); ++n) {
        rest[n].rotation = turn;
        rest[n].translation = turn.rotate_vector(tree.nodes[n].pivot);
    }
    REQUIRE(wem::Rebind(session.Document(), session.ModelIndex(), rest).ok);
    now = edit::FaceFxRigOf(session);
    for (const char* name : {"bone_head", "jaw", "lip", "face"}) {
        INFO(name);
        CHECK(FrameGap(BindOf(now, name), BindOf(opened, name)) > 1e-2);
        CHECK(FrameGap(FittedOf(now, name), BindOf(now, name)) < 1e-4);
    }
}

TEST_CASE("a saved face sets the fit at the frames, in the step that repoints the node", "[facefx]") {
    std::mt19937 random(43);
    edit::EditSession session = EnteredSpeaker(random);
    wem::NodeTree& tree = *session.Nodes();
    const u32 head = NodeNamed(tree, "bone_head");
    REQUIRE(session.Commit(edit::TurnRests(tree, {head},
                                           TurnAt(Quaternion::from_axis_angle({0, 1, 0}, 0.5f), tree.nodes[head].pivot),
                                           edit::TurnMode::Orient)));
    CHECK(FrameGap(FittedOf(edit::FaceFxRigOf(session), "bone_head"),
                   BindOf(edit::FaceFxRigOf(session), "bone_head")) > 1e-2);
    const std::vector<u8> before = wem::ReflectBytes(session.Document());

    Repoint(session, "speaker_2.facefx");
    const face::BindModel now = edit::FaceFxRigOf(session);
    for (const face::BindNode& node : now.nodes) {
        INFO(node.name);
        CHECK(FrameGap(FittedOf(now, node.name), node.bind) < 1e-6);
    }
    REQUIRE(edit::FittedFaceFxRig(session, "speaker_2.facefx") != nullptr);

    // One undo puts back both the path and the fit.
    REQUIRE(session.Undo());
    CHECK(wem::ReflectBytes(session.Document()) == before);
}

TEST_CASE("Align to Actor orients the bound bones as the actor rests, and not the ones the game aims", "[facefx]") {
    std::mt19937 random(47);
    edit::EditSession session = EnteredSpeaker(random);
    wem::NodeTree& tree = *session.Nodes();
    std::mt19937 shapes(53);
    const std::vector<face::BoneRest> rests = {{"bone_head", RandomFrame(shapes, 10.0)},
                                               {"jaw", RandomFrame(shapes, 10.0)},
                                               {"lip", RandomFrame(shapes, 10.0)}};
    const std::vector<u8> before = wem::ReflectBytes(session.Document());
    const Matrix44f headWas = tree.bindFrame(NodeNamed(tree, "bone_head"));

    edit::FaceFxAlignment report;
    REQUIRE(session.Commit(edit::AlignToFaceFxActor(session, rests, &report)));
    CHECK(report.oriented == 2);
    CHECK(report.skipped == 1);
    CHECK(report.refused == nullptr);
    // The head is a bone the game aims, and keeps its frame.
    const Matrix44f headIs = tree.bindFrame(NodeNamed(tree, "bone_head"));
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
            CHECK(headIs.data[r][c] == headWas.data[r][c]);
    // The jaw and the lip turn as `Bind[X] = L . Bind[P]`, their places kept.
    const auto turnOf = [](const Matrix44f& m) { return wem::FromMatrix(m).rotation; };
    for (usize i = 1; i < 3; ++i) {
        const u32 n = NodeNamed(tree, rests[i].bone);
        Matrix44f local = Matrix44f::identity();
        for (int r = 0; r < 3; ++r)
            for (int c = 0; c < 3; ++c)
                local.data[r][c] = rests[i].rest[static_cast<usize>(r * 3 + c)];
        const Quaternion want = turnOf(headIs) * turnOf(local);
        const Quaternion got = turnOf(tree.bindFrame(n));
        INFO(tree.nodes[n].name);
        CHECK(std::fabs(std::fabs(want.x * got.x + want.y * got.y + want.z * got.z + want.w * got.w) - 1.0f) < 1e-4f);
    }
    REQUIRE(session.Undo());
    CHECK(wem::ReflectBytes(session.Document()) == before);

    // Classic alone keeps no bone's turn: Align is refused with the reason.
    std::mt19937 again(47);
    edit::EditSession classic = EnteredSpeaker(again, wem::ProfileId::Wc3Classic);
    edit::FaceFxAlignment refused;
    CHECK(edit::AlignToFaceFxActor(classic, rests, &refused).empty());
    REQUIRE(refused.refused != nullptr);
    CHECK(std::string(refused.refused) == "edit.node.orient_needs_hd");
}

#if WDX_HAVE_FACE

namespace {

namespace wfd = frostface::wfd;

frostface::Quat RandomTurn(std::mt19937& random, float reach) {
    std::uniform_real_distribution<float> uniform(-reach, reach);
    frostface::Quat q{uniform(random), uniform(random), uniform(random), 1.0f};
    const float n = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    return {q.x / n, q.y / n, q.z / n, q.w / n};
}

/// An actor of @p bones, each at a rest of its own, under two controls whose
/// poses move and turn every one: the shape a shipped one has, written as the
/// game's file.
Bytes MakeActor(const std::vector<std::string>& bones, std::mt19937& random) {
    std::uniform_real_distribution<float> uniform(-1.0f, 1.0f);
    wfd::Document document;
    wfd::Rig& rig = document.rig.emplace();
    rig.name = "speaker";
    for (const std::string& name : bones) {
        wfd::Bone bone;
        bone.name = name;
        bone.rest.position = {uniform(random) * 10, uniform(random) * 10, uniform(random) * 10};
        bone.rest.rotation = RandomTurn(random, 0.2f);
        rig.bones.push_back(std::move(bone));
    }
    for (const char* name : {"open", "smile"}) {
        wfd::Control control;
        control.name = name;
        wfd::Pose pose;
        pose.control = static_cast<u32>(rig.controls.size());
        rig.controls.push_back(std::move(control));
        for (u32 b = 0; b < rig.bones.size(); ++b)
            pose.bones.push_back({b, {uniform(random), uniform(random), uniform(random)}, RandomTurn(random, 0.3f), {}});
        rig.poses.push_back(std::move(pose));
    }
    const wfd::ExportResult exported = wfd::exportToGame(document, wfd::Game::Warcraft3);
    for (const wfd::ExportedFile& file : exported.files)
        if (file.kind == wfd::GameFile::Warcraft3Actor)
            return file.bytes;
    FAIL("FrostFace wrote no actor");
    return {};
}

/// @p bytes read as the actor at @p path, as the Nodes form reads one.
std::shared_ptr<const face::FaceRigFile> ReadActor(const std::string& path, const Bytes& bytes) {
    HeldFiles files;
    files.files[path] = bytes;
    std::string error;
    const std::vector<std::string> candidates = {path};
    std::shared_ptr<const face::FaceRigFile> rig =
        face::ReadRig(files, face::FaceGame::Warcraft3, candidates, &error);
    INFO(error);
    REQUIRE(rig);
    REQUIRE(rig->document->rig);
    return rig;
}

/// A rest or pose as the frame its bone takes in its model parent's: each row
/// an axis's image, its scale times the rotation's column, then the position
/// (the convention `face_fit.cpp` holds the bind frames to).
M4 LocalOf(const wfd::Transform& t) {
    const auto r = RotationOf(t.rotation.x, t.rotation.y, t.rotation.z, t.rotation.w);
    const double s[3] = {t.scale.x, t.scale.y, t.scale.z};
    M4 m = Identity();
    for (usize i = 0; i < 3; ++i)
        for (usize j = 0; j < 3; ++j)
            m[i][j] = s[i] * r[j][i];
    m[3][0] = t.position.x;
    m[3][1] = t.position.y;
    m[3][2] = t.position.z;
    return m;
}

/// A pose at full weight: its offsets added to the rest, its turn after it.
wfd::Transform Posed(const wfd::Transform& rest, const wfd::PoseBone& pose) {
    wfd::Transform out = rest;
    out.position = {rest.position.x + pose.position.x, rest.position.y + pose.position.y,
                    rest.position.z + pose.position.z};
    out.scale = {rest.scale.x + pose.scale.x, rest.scale.y + pose.scale.y, rest.scale.z + pose.scale.z};
    const frostface::Quat& a = rest.rotation;
    const frostface::Quat& b = pose.rotation;
    out.rotation = {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
                    a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
    return out;
}

/// What the game does with @p bone of @p rig on @p model: its skin
/// `Bind[X]^-1 . L . Bind[P]`, the node above held at its bind, at rest ("")
/// and at each control's pose at full weight, by the control's name.
std::map<std::string, M4> Plays(const wfd::Rig& rig, const face::BindModel& model, const std::string& bone) {
    std::map<std::string, M4> out;
    u32 b = 0;
    while (b < rig.bones.size() && rig.bones[b].name != bone)
        ++b;
    const u32 n = model.Find(bone);
    if (b == rig.bones.size() || n == face::kNoNode)
        return out;
    const M4 unbind = Invert(FromFrame(model.nodes[n].bind));
    const u32 p = model.nodes[n].parent;
    const M4 above = p < model.nodes.size() ? FromFrame(model.nodes[p].bind) : Identity();
    const auto skin = [&](const wfd::Transform& local) { return Mul(Mul(unbind, LocalOf(local)), above); };
    out[""] = skin(rig.bones[b].rest);
    for (const wfd::Pose& pose : rig.poses)
        for (const wfd::PoseBone& posed : pose.bones)
            if (posed.bone == b)
                out[rig.controls[pose.control].name] = skin(Posed(rig.bones[b].rest, posed));
    return out;
}

/// The farthest @p bone moves apart between the actor before, on the model it
/// was fitted to, and the actor after, on the model it was carried to.
double WorstPlay(const face::FaceRigFile& before, const face::BindModel& was, const face::FaceRigFile& after,
                 const face::BindModel& is, const std::string& bone) {
    const std::map<std::string, M4> a = Plays(*before.document->rig, was, bone);
    const std::map<std::string, M4> b = Plays(*after.document->rig, is, bone);
    if (a.empty() || a.size() != b.size())
        return std::numeric_limits<double>::infinity();
    double worst = 0.0;
    for (const auto& [pose, skin] : a) {
        const auto found = b.find(pose);
        if (found == b.end())
            return std::numeric_limits<double>::infinity();
        worst = std::max(worst, Distance(skin, found->second));
    }
    return worst;
}

face::BindModel MakeModel(const std::vector<face::BindNode>& nodes) {
    face::BindModel model;
    model.nodes = nodes;
    return model;
}

} // namespace

TEST_CASE("the fit drops, renames and carries bones over to their new parents", "[facefx]") {
    std::mt19937 random(13);
    const face::BindFrame mid = RandomFrame(random, 20.0);
    const face::BindFrame jaw = RandomFrame(random, 20.0);
    const face::BindFrame lip = RandomFrame(random, 20.0);
    const face::BindFrame chin = RandomFrame(random, 20.0);
    const face::BindFrame tooth = RandomFrame(random, 20.0);
    const face::BindModel before = MakeModel({{"bone_head", face::kNoNode, face::kIdentityFrame, {}, 0},
                                              {"mid", 0, mid, {}, 1},
                                              {"jaw", 1, jaw, {}, 2},
                                              {"lip", 0, lip, {}, 3},
                                              {"chin", 0, chin, {}, 4},
                                              {"tooth", 4, tooth, {}, 5}});
    // `mid` and `chin` went, and the lip was renamed.
    const face::BindModel after = MakeModel({{"bone_head", face::kNoNode, face::kIdentityFrame, {}, 0},
                                             {"jaw", 0, jaw, {}, 2},
                                             {"lip_upper", 0, lip, {}, 3},
                                             {"tooth", 0, tooth, {}, 5}});
    std::mt19937 shapes(17);
    const auto actor = ReadActor("speaker.facefx", MakeActor({"bone_head", "jaw", "lip", "chin", "tooth"}, shapes));

    const face::RigFit fit = face::PlanFit(*actor, before, after, false);
    REQUIRE(fit.bones.size() == 5);
    CHECK_FALSE(fit.Fits());
    CHECK_FALSE(fit.bones[0].Changes()); // the head is where it was
    CHECK(fit.bones[1].reparented);
    CHECK(fit.bones[1].oldParent == "mid");
    CHECK(fit.bones[1].newParent == "bone_head");
    CHECK(fit.bones[1].exact);
    CHECK(fit.bones[2].renamed);
    CHECK(fit.bones[2].renamedTo == "lip_upper");
    CHECK(fit.bones[3].missing);
    CHECK(fit.bones[4].reparented);
    CHECK(fit.bones[4].parentLost); // it hung under a bound bone the model lost
    CHECK_FALSE(fit.bones[4].exact);
    CHECK(fit.Missing() == 1);
    CHECK(fit.Renamed() == 1);
    CHECK(fit.Reparented() == 2);

    std::string error;
    const std::optional<face::Refitted> made = face::RefitActor(*actor, before, after, false, &error);
    INFO(error);
    REQUIRE(made.has_value());
    const auto read = ReadActor("speaker_2.facefx", made->bytes);
    std::vector<std::string> kept;
    for (const wfd::Bone& bone : read->document->rig->bones)
        kept.push_back(bone.name);
    CHECK(kept == std::vector<std::string>{"bone_head", "jaw", "lip_upper", "tooth"});
    // Every bone the actor names is in the model now: the game plays it.
    for (const std::string& bone : kept)
        CHECK(after.Find(bone) != face::kNoNode);
    // The jaw lands where it did in every pose: mid held at its bind under the
    // head while the face played, as a deleted helper did.
    const double moved = WorstPlay(*actor, before, *read, after, "jaw");
    INFO("jaw " << moved);
    CHECK(moved < 1e-3);
    // Planned against the rig it now fits, the actor fits.
    CHECK(face::PlanFit(*read, after, after, false).Fits());
    // A model that never had the bone gets nothing to carry, only a drop.
    const face::RigFit blind = face::PlanFit(*actor, after, after, false);
    CHECK(blind.Missing() == 2);
    CHECK(blind.Reparented() == 0);
}

TEST_CASE("a sheared parent frame is carried as nearly as a bone can be", "[facefx]") {
    std::mt19937 random(5);
    face::BindFrame sheared = RandomFrame(random, 20.0);
    sheared[1] += 0.4f; // a shear no TRS holds
    const face::BindFrame jaw = RandomFrame(random, 20.0);
    const face::BindModel before = MakeModel({{"bone_head", face::kNoNode, face::kIdentityFrame, {}, 0},
                                              {"skew", 0, sheared, {}, 1},
                                              {"jaw", 1, jaw, {}, 2}});
    const face::BindModel after =
        MakeModel({{"bone_head", face::kNoNode, face::kIdentityFrame, {}, 0}, {"jaw", 0, jaw, {}, 2}});
    std::mt19937 shapes(19);
    const auto actor = ReadActor("speaker.facefx", MakeActor({"jaw"}, shapes));
    const face::RigFit fit = face::PlanFit(*actor, before, after, false);
    REQUIRE(fit.bones.size() == 1);
    CHECK(fit.bones[0].reparented);
    CHECK_FALSE(fit.bones[0].exact);
    CHECK(fit.Inexact() == 1);
}

TEST_CASE("an edited model's actor is checked against the rig it was fitted to and regenerated", "[facefx]") {
    std::mt19937 random(29);
    edit::EditSession session = EnteredSpeaker(random);
    const face::BindModel opened = edit::FaceFxRigOf(session);
    std::mt19937 shapes(31);
    const auto actor = ReadActor("speaker.facefx", MakeActor({"bone_head", "jaw", "lip"}, shapes));
    const auto plan = [&](const face::FaceRigFile& rig, const std::string& path) {
        const edit::FaceFxFitModels models = edit::FaceFxFitModelsOf(session, path);
        return face::PlanFit(rig, models.before, models.after, edit::IsOwnFaceFxActor("speaker", path));
    };
    CHECK(plan(*actor, "speaker.facefx").Fits());

    // The node above the head goes: the head hangs under the root now.
    REQUIRE(session.RemoveNodeSet({NodeNamed(*session.Nodes(), "face")}));
    const face::RigFit fit = plan(*actor, "Speaker.FaceFX");
    REQUIRE(fit.bones.size() == 3);
    CHECK(fit.bones[0].reparented);
    CHECK(fit.bones[0].oldParent == "face");
    CHECK(fit.bones[0].newParent == "root");
    CHECK_FALSE(fit.bones[0].rebound);
    CHECK_FALSE(fit.bones[1].Changes());
    CHECK_FALSE(fit.bones[2].Changes());
    // An actor nothing was fitted to here is checked by name alone.
    CHECK(plan(*actor, "other.facefx").Fits());

    const edit::FaceFxFitModels models = edit::FaceFxFitModelsOf(session, "speaker.facefx");
    std::string error;
    const std::optional<face::Refitted> made = face::RefitActor(*actor, models.before, models.after, true, &error);
    INFO(error);
    REQUIRE(made.has_value());
    const auto read = ReadActor("speaker_2.facefx", made->bytes);
    const face::BindModel now = edit::FaceFxRigOf(session);
    for (const char* bone : {"bone_head", "jaw", "lip"}) {
        const double moved = WorstPlay(*actor, opened, *read, now, bone);
        INFO(bone << " " << moved);
        CHECK(moved < 1e-3);
    }

    // The new file fits the model it was made from; the old one still fits
    // the model it was, which an undo brings back.
    Repoint(session, "speaker_2.facefx");
    CHECK(plan(*read, "speaker_2.facefx").Fits());
    REQUIRE(session.Undo());
    REQUIRE(session.Undo());
    CHECK(plan(*actor, "speaker.facefx").Fits());
}

TEST_CASE("an own actor is carried over a re-oriented bone, and a shipped one is left", "[facefx]") {
    std::mt19937 random(31);
    edit::EditSession session = EnteredSpeaker(random);
    const face::BindModel opened = edit::FaceFxRigOf(session);
    std::mt19937 shapes(37);
    const auto actor = ReadActor("speaker.facefx", MakeActor({"bone_head", "jaw", "lip"}, shapes));

    // Orient the head and the node above it, each about its own pivot.
    wem::NodeTree& tree = *session.Nodes();
    const u32 above = NodeNamed(tree, "face");
    const u32 head = NodeNamed(tree, "bone_head");
    REQUIRE(session.Commit(edit::TurnRests(tree, {above},
                                           TurnAt(Quaternion::from_axis_angle({0, 0, 1}, 0.6f), tree.nodes[above].pivot),
                                           edit::TurnMode::Orient)));
    REQUIRE(session.Commit(edit::TurnRests(tree, {head},
                                           TurnAt(Quaternion::from_axis_angle({1, 0, 0}, -0.4f), tree.nodes[head].pivot),
                                           edit::TurnMode::Orient)));
    const face::BindModel now = edit::FaceFxRigOf(session);
    // A re-bind leaves the frames the actor was fitted at.
    CHECK(FrameGap(FittedOf(now, "bone_head"), BindOf(opened, "bone_head")) < 1e-6);
    CHECK(FrameGap(BindOf(now, "bone_head"), BindOf(opened, "bone_head")) > 1e-2);

    // The model's own actor: every bone re-bound, the head by its own frame
    // and its parent's, the jaw and the lip by theirs. An Orient keeps each
    // origin, so the carry is exact.
    const edit::FaceFxFitModels models = edit::FaceFxFitModelsOf(session, "speaker.facefx");
    const face::RigFit fit = face::PlanFit(*actor, models.before, models.after, true);
    REQUIRE(fit.bones.size() == 3);
    CHECK_FALSE(fit.Fits());
    CHECK(fit.Rebound() == 3);
    CHECK(fit.Inexact() == 0);
    std::string error;
    const std::optional<face::Refitted> made = face::RefitActor(*actor, models.before, models.after, true, &error);
    INFO(error);
    REQUIRE(made.has_value());
    const auto read = ReadActor("speaker.facefx", made->bytes);
    for (const char* bone : {"bone_head", "jaw", "lip"}) {
        const double moved = WorstPlay(*actor, opened, *read, now, bone);
        INFO(bone << " " << moved);
        CHECK(moved < 1e-3);
    }

    // A shipped actor is left as it is (the user's Q3), and says why.
    const face::RigFit shipped = face::PlanFit(*actor, models.before, models.after, false);
    CHECK(shipped.Fits());
    CHECK(shipped.TurnsWithBones() == 3);
    CHECK(shipped.Rebound() == 0);
}

TEST_CASE("a moved bone is carried only nearly, and Make Rest keeps the actor fitting", "[facefx]") {
    std::mt19937 random(41);
    edit::EditSession session = EnteredSpeaker(random);
    wem::NodeTree& tree = *session.Nodes();
    std::mt19937 shapes(43);
    const auto actor = ReadActor("speaker.facefx", MakeActor({"bone_head", "jaw", "lip"}, shapes));
    const auto plan = [&] {
        const edit::FaceFxFitModels models = edit::FaceFxFitModelsOf(session, "speaker.facefx");
        return face::PlanFit(*actor, models.before, models.after, true);
    };

    // Moved, the lip's origin went with it: the carry is the nearest one.
    const u32 lip = NodeNamed(tree, "lip");
    wem::Transform local = tree.nodes[lip].local;
    local.translation = local.translation + Vector3f{0, 2, 0};
    REQUIRE(session.Commit(edit::SetNodeLocal(tree, lip, local)));
    const face::RigFit fit = plan();
    REQUIRE(fit.bones.size() == 3);
    CHECK(fit.bones[2].rebound);
    CHECK_FALSE(fit.bones[2].exact);

    REQUIRE(session.Undo());
    std::vector<wem::Transform> rest(tree.size());
    const Quaternion turn = Quaternion::from_axis_angle({0, 0, 1}, 0.35f);
    for (u32 n = 0; n < tree.size(); ++n) {
        rest[n].rotation = turn;
        rest[n].translation = turn.rotate_vector(tree.nodes[n].pivot);
    }
    REQUIRE(wem::Rebind(session.Document(), session.ModelIndex(), rest).ok);
    CHECK(plan().Fits());
}

TEST_CASE("a regenerated actor fits, and an undo brings back the one before", "[facefx]") {
    std::mt19937 random(43);
    edit::EditSession session = EnteredSpeaker(random);
    wem::NodeTree& tree = *session.Nodes();
    std::mt19937 shapes(47);
    const auto actor = ReadActor("speaker.facefx", MakeActor({"bone_head", "jaw", "lip"}, shapes));
    const auto plan = [&](const face::FaceRigFile& rig, const std::string& path) {
        const edit::FaceFxFitModels models = edit::FaceFxFitModelsOf(session, path);
        return face::PlanFit(rig, models.before, models.after, true);
    };
    const u32 head = NodeNamed(tree, "bone_head");
    REQUIRE(session.Commit(edit::TurnRests(tree, {head},
                                           TurnAt(Quaternion::from_axis_angle({0, 1, 0}, 0.5f), tree.nodes[head].pivot),
                                           edit::TurnMode::Orient)));
    REQUIRE_FALSE(plan(*actor, "speaker.facefx").Fits());

    const edit::FaceFxFitModels models = edit::FaceFxFitModelsOf(session, "speaker.facefx");
    const std::optional<face::Refitted> made = face::RefitActor(*actor, models.before, models.after, true, nullptr);
    REQUIRE(made.has_value());
    const auto read = ReadActor("speaker_2.facefx", made->bytes);
    Repoint(session, "speaker_2.facefx");
    CHECK(plan(*read, "speaker_2.facefx").Fits());

    REQUIRE(session.Undo());
    CHECK_FALSE(plan(*actor, "speaker.facefx").Fits());
}

namespace {

/// root* ─ face ─┬─ bone_head ─ chin   (the actor binds bone_head; both weigh a quad)
///               ├─ lip                (bound, and holds nothing)
///               └─ cheek              (weighs a quad)
/// `*` keyed. The file alone leaves everything under the root inert.
whiteout::mdx::Model MakeSkinnedSpeaker(const std::string& actorPath) {
    using namespace whiteout;
    mdx::Model model;
    model.version = 800;
    model.modelName = "speaker";
    mdx::Sequence stand;
    stand.name = "Stand";
    stand.intervalStart = 0;
    stand.intervalEnd = 1000;
    model.sequences.push_back(stand);
    mdx::Texture texture;
    texture.fileName = "textures/skin.blp";
    model.textures.push_back(texture);
    mdx::Material material;
    material.layers.emplace_back();
    model.materials.push_back(material);

    const auto bone = [&](const std::string& name, u32 parent, const Vector3f& pivot) {
        mdx::Bone record;
        record.node.name = name;
        record.node.objectId = static_cast<u32>(model.bones.size());
        record.node.parentId = parent;
        record.node.type = mdx::Node::NodeType::Bone;
        model.pivotPoints.push_back(pivot);
        model.bones.push_back(record);
        return record.node.objectId;
    };
    const auto quad = [&](u32 boneId, const Vector3f& at) {
        mdx::Geoset geoset;
        geoset.materialId = 0;
        geoset.vertexPositions = {at, Vector3f{at.x + 1, at.y, at.z}, Vector3f{at.x + 1, at.y + 1, at.z},
                                  Vector3f{at.x, at.y + 1, at.z}};
        geoset.vertexNormals.assign(4, Vector3f{0, 0, 1});
        geoset.vertexGroups.assign(4, 0);
        geoset.textureCoordinateSets.push_back({Vector2f{0, 0}, Vector2f{1, 0}, Vector2f{1, 1}, Vector2f{0, 1}});
        geoset.faces = {0, 1, 2, 0, 2, 3};
        geoset.matrixGroups = {1};
        geoset.matrixIndices = {boneId};
        model.geosets.push_back(geoset);
    };
    const u32 root = bone("root", mdx::Node::NO_PARENT, {0, 0, 0});
    mdx::Node& moved = model.bones[root].node;
    moved.rotationTracks.isUsed = true;
    moved.rotationTracks.interpolationType = mdx::InterpolationType::Linear;
    moved.rotationTracks.keyCount = 2;
    moved.rotationTracks.timestamps = {0, 1000};
    moved.rotationTracks.keys_data = {Quaternion{0, 0, 0, 1}, Quaternion{0, 0, 0.70710678f, 0.70710678f}};
    const u32 face = bone("face", root, {0, 0, 20});
    const u32 head = bone("bone_head", face, {0, 2, 20});
    const u32 chin = bone("chin", head, {0, 3, 19});
    bone("lip", face, {0, 2, 21});
    const u32 cheek = bone("cheek", face, {2, 1, 21});
    quad(root, {0, 0, 0});
    quad(head, {0, 2, 20});
    quad(chin, {0, 3, 19});
    quad(cheek, {2, 1, 21});
    model.faceEffects.push_back({"Node", actorPath});
    return model;
}

/// Each named node with the name of the node above it.
std::map<std::string, std::string> ParentNames(const wem::Model& model) {
    std::map<std::string, std::string> out;
    for (const wem::Node& node : model.nodes.nodes)
        out[node.name] = node.parent < model.nodes.size() ? model.nodes.nodes[node.parent].name : std::string();
    return out;
}

} // namespace

TEST_CASE("a conversion keeps what the model's actor binds", "[facefx]") {
    // The model stores the actor's source name; what ships is the published one.
    std::mt19937 shapes(59);
    HeldFiles files;
    files.files["face/speaker.facefx_ingame"] = MakeActor({"bone_head", "lip"}, shapes);
    io::MdxModelAdapter adapter(MakeSkinnedSpeaker("face/speaker.facefx"));
    io::WemExportOptions options;
    options.optimize = wem::OptimizeOptions{};
    options.optimize->mergeMeshes = false;
    options.optimize->boundBones = face::BoundBonesThrough(files);

    const io::WemExportResult kept = io::ExportModelToWem(adapter, &files, options);
    REQUIRE(kept.ok());
    // The game tries the published name first.
    CHECK(files.asked == std::vector<std::string>{"face/speaker.facefx_ingame"});
    const wem::ModelOptimizeReport& said = kept.optimized->models[0];
    CHECK_FALSE(said.nodesKeptForActor);
    CHECK(said.boundNodes == 2);
    const std::map<std::string, std::string> parents = ParentNames(kept.document->models[0]);
    REQUIRE(parents.count("bone_head") == 1);
    REQUIRE(parents.count("lip") == 1);
    CHECK(parents.at("bone_head") == "face");
    CHECK(parents.at("lip") == "face");
    // Under a bound bone, and not bound: its vertices stay its own.
    CHECK(parents.count("chin") == 1);
    // Nothing binds the cheek, and its parent can take its weights.
    CHECK(parents.count("cheek") == 0);
    CHECK(kept.optimized->nodesRemoved == 1);
    CHECK(io::DescribeOptimizeReport(*kept.optimized).find("2 bone(s) kept for the FaceFX actor") !=
          std::string::npos);

    // The actor is not where the model says: nothing is known, and nothing goes.
    HeldFiles none;
    options.optimize->boundBones = face::BoundBonesThrough(none);
    const io::WemExportResult closed = io::ExportModelToWem(adapter, &none, options);
    REQUIRE(closed.ok());
    CHECK(closed.optimized->models[0].nodesKeptForActor);
    CHECK(closed.optimized->nodesRemoved == 0);
    // The six bones, and the `FAFX` entry's own node.
    CHECK(closed.document->models[0].nodes.size() == 7);
    CHECK(io::DescribeOptimizeReport(*closed.optimized).find("FaceFX actor could not be read") != std::string::npos);

    // It is there and is not an actor: the same.
    HeldFiles broken;
    broken.files["face/speaker.facefx"] = Bytes{'F', 'A', 'C', 'E', 1, 2, 3};
    options.optimize->boundBones = face::BoundBonesThrough(broken);
    const io::WemExportResult unread = io::ExportModelToWem(adapter, &broken, options);
    REQUIRE(unread.ok());
    CHECK(unread.optimized->models[0].nodesKeptForActor);
    CHECK(broken.asked == std::vector<std::string>{"face/speaker.facefx_ingame", "face/speaker.facefx"});

    // A model that names no actor is the file's alone.
    whiteout::mdx::Model silent = MakeSkinnedSpeaker("");
    silent.faceEffects.clear();
    io::MdxModelAdapter plain(std::move(silent));
    const io::WemExportResult free = io::ExportModelToWem(plain, &none, options);
    REQUIRE(free.ok());
    CHECK_FALSE(free.optimized->models[0].nodesKeptForActor);
    // face, chin, lip and cheek: three fold into their parents and one holds nothing.
    CHECK(free.optimized->nodesRemoved == 4);
}

namespace {

fs::path CorpusRoot() {
    if (const char* v = std::getenv("WDX_TEST_WC3_CORPUS"); v && *v)
        return fs::path(v);
    return fs::path("C:/Projects/WhiteoutLib/Corpus/MDL");
}

Bytes ReadAll(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return {};
    return Bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
}

/// The first `FAFX` path of an `.mdx`, read off its chunk list alone.
std::string ActorPathOf(const Bytes& mdx) {
    usize at = 4;
    while (at + 8 <= mdx.size()) {
        u32 size = 0;
        std::memcpy(&size, mdx.data() + at + 4, 4);
        if (std::memcmp(mdx.data() + at, "FAFX", 4) == 0 && size >= 340 && at + 8 + 340 <= mdx.size()) {
            const char* path = reinterpret_cast<const char*>(mdx.data() + at + 8 + 80);
            return std::string(path, strnlen(path, 260));
        }
        at += 8 + static_cast<usize>(size);
    }
    return {};
}

/// A corpus `.mdx` and the bones its actor binds.
struct Pair {
    fs::path model;
    std::string actorPath;
    std::vector<std::string> bound;
};

/// Every corpus `.mdx` whose actor @p provider can open from the model's
/// folder: a file shipped beside it, or the game's own when one is installed.
std::vector<Pair> CorpusPairs(io::FileContentProvider& provider) {
    std::vector<fs::path> models;
    std::error_code ec;
    if (fs::is_directory(CorpusRoot(), ec)) {
        for (fs::recursive_directory_iterator it(CorpusRoot(), ec), end; it != end; it.increment(ec)) {
            if (ec)
                break;
            if (it->is_regular_file(ec) && Lower(it->path().extension().string()) == ".mdx")
                models.push_back(it->path());
        }
    }
    std::sort(models.begin(), models.end());
    std::vector<Pair> out;
    for (const fs::path& model : models) {
        const std::string actor = ActorPathOf(ReadAll(model));
        if (actor.empty())
            continue;
        provider.SetBasePath(model.parent_path());
        if (auto bound = face::Warcraft3ActorBones(provider, actor))
            out.push_back({model, actor, std::move(*bound)});
    }
    return out;
}

std::set<std::string> BoneNames(const whiteout::mdx::Model& model) {
    std::set<std::string> out;
    for (const whiteout::mdx::Bone& bone : model.bones)
        out.insert(bone.node.name);
    return out;
}

/// Per vertex of each mesh, the weight it carries on the nodes named in
/// @p bones, in mesh then vertex order.
std::vector<f32> WeightOn(const wem::Model& model, const std::set<std::string>& bones,
                          const std::vector<std::vector<u32>>& origins) {
    std::vector<std::vector<f32>> perMesh(model.meshes.size());
    for (usize m = 0; m < model.meshes.size(); ++m) {
        const auto& skin = model.meshes[m].skin;
        for (u32 v = 0; v < skin.vertexCount(); ++v) {
            f32 weight = 0.0f;
            for (const auto& influence : skin.forVertex(v))
                if (influence.bone < model.nodes.size() && bones.count(model.nodes.nodes[influence.bone].name) != 0)
                    weight += influence.weight;
            perMesh[m].push_back(weight);
        }
    }
    // In the optimized model's order when @p origins says how it was merged.
    std::vector<f32> out;
    if (origins.empty()) {
        for (const auto& mesh : perMesh)
            out.insert(out.end(), mesh.begin(), mesh.end());
        return out;
    }
    for (const auto& merged : origins)
        for (const u32 source : merged)
            out.insert(out.end(), perMesh[source].begin(), perMesh[source].end());
    return out;
}

/// Summed in whatever order each skin lists its influences, so to a rounding.
bool SameWeights(const std::vector<f32>& a, const std::vector<f32>& b) {
    if (a.size() != b.size())
        return false;
    for (usize i = 0; i < a.size(); ++i)
        if (std::fabs(a[i] - b[i]) > 1e-5f)
            return false;
    return true;
}

} // namespace

TEST_CASE("optimizing a model keeps what its actor binds", "[facefx][corpus]") {
    io::FileContentProvider provider;
    const std::vector<Pair> pairs = CorpusPairs(provider);
    if (pairs.empty())
        SKIP("no .mdx whose actor can be opened under " + CorpusRoot().string());

    usize boundTotal = 0;
    usize lostUnguarded = 0;
    for (const Pair& pair : pairs) {
        INFO("model " << pair.model.string());
        provider.SetBasePath(pair.model.parent_path());
        whiteout::mdx::Parser parser;
        const whiteout::mdx::Model parsed = parser.parse(pair.model.string());
        // The bones the game would find: an actor bone the model never had is
        // not the pass's to keep.
        const std::set<std::string> have = BoneNames(parsed);
        std::set<std::string> names;
        for (const std::string& bone : pair.bound)
            if (have.count(bone) != 0)
                names.insert(bone);

        io::MdxModelAdapter adapter(parsed, pair.model.parent_path());
        const io::WemExportResult plain = io::ExportModelToWem(adapter);
        REQUIRE(plain.ok());
        const wem::Model& source = plain.document->models[0];
        REQUIRE(wem::FaceFxActorPath(source) == pair.actorPath);

        // Told the actor binds nothing, the pass removes whatever the file
        // alone leaves inert.
        io::WemExportOptions blind;
        blind.optimize = wem::OptimizeOptions{};
        blind.optimize->boundBones = [](const wem::Document&, u32) {
            return std::optional<std::vector<std::string>>(std::vector<std::string>{});
        };
        const io::WemExportResult unguarded = io::ExportModelToWem(adapter, &provider, blind);
        REQUIRE(unguarded.ok());
        const std::map<std::string, std::string> left = ParentNames(unguarded.document->models[0]);
        for (const std::string& bone : names)
            lostUnguarded += left.count(bone) == 0 ? 1u : 0u;

        // Nobody says what the actor binds: nothing goes.
        io::WemExportOptions options;
        options.optimize = wem::OptimizeOptions{};
        const io::WemExportResult closed = io::ExportModelToWem(adapter, &provider, options);
        REQUIRE(closed.ok());
        CHECK(closed.optimized->models[0].nodesKeptForActor);
        CHECK(closed.document->models[0].nodes.size() == source.nodes.size());

        // FrostFace reads the actor, and exactly what it binds is kept.
        options.optimize->boundBones = face::BoundBonesThrough(provider);
        const io::WemExportResult guarded = io::ExportModelToWem(adapter, &provider, options);
        REQUIRE(guarded.ok());
        const wem::Model& kept = guarded.document->models[0];
        const wem::ModelOptimizeReport& said = guarded.optimized->models[0];
        CHECK_FALSE(said.nodesKeptForActor);
        CHECK(said.boundNodes >= names.size());
        const std::map<std::string, std::string> before = ParentNames(source);
        const std::map<std::string, std::string> after = ParentNames(kept);
        for (const std::string& bone : names) {
            INFO("bone " << bone);
            REQUIRE(after.count(bone) == 1);
            // Moved in the same frame: the node above it is the one it had.
            CHECK(after.at(bone) == before.at(bone));
        }
        // No vertex's share of the bound bones changed: what the actor moves
        // is what it moved.
        CHECK(SameWeights(WeightOn(kept, names, {}), WeightOn(source, names, said.meshOrigins)));
        CHECK_FALSE(wem::Validate(*guarded.document, wem::ValidateLevel::Profile).hasErrors());
        boundTotal += names.size();
    }
    std::cout << "[facefx optimize] " << pairs.size() << " model(s), " << boundTotal << " bound bone(s), "
              << lostUnguarded << " lost when blind\n";
    // The reason for all of it: without the rule the pass does break these.
    CHECK(lostUnguarded > 0);
}

TEST_CASE("FrostFace reads every actor the game ships, and its models hold every bone", "[facefx][corpus][casc]") {
    io::FileContentProvider provider;
    if (provider.GamePath(ProductId::Wc3).empty())
        SKIP("no Warcraft III install found");
    provider.SetGame(ProductId::Wc3);
    if (!provider.HasCasc())
        SKIP("Warcraft III install has no CASC storage");
    // The models that name an actor are the Reforged ones.
    provider.SetArtTier(Wc3ArtTier::Reforged);

    io::CascOpenKey key;
    key.root = provider.InstallPath();
    std::string error;
    const auto casc = io::AcquireSharedCasc(key, error);
    REQUIRE(casc);
    std::vector<std::string> models;
    std::vector<std::string> actorFiles;
    std::set<std::array<u8, 16>> seen;
    casc->Storage().enumerate([&](const whiteout::storages::casc::EnumerateEntry& e) {
        const std::string path = Lower(std::string(e.path));
        const bool actor = path.find(".facefx") != std::string::npos;
        const bool model = path.size() > 4 && path.compare(path.size() - 4, 4, ".mdx") == 0;
        if ((actor || model) && seen.insert(e.cKey).second)
            (actor ? actorFiles : models).emplace_back(e.path);
        return true;
    });
    std::sort(models.begin(), models.end());
    std::sort(actorFiles.begin(), actorFiles.end());

    usize actorsRead = 0;
    std::vector<std::string> refused;
    for (const std::string& path : actorFiles) {
        const auto bytes = provider.ReadFile(path);
        if (bytes && face::ActorBones(*bytes, path))
            ++actorsRead;
        else
            refused.push_back(path);
    }

    usize named = 0, read = 0, held = 0, unread = 0;
    std::vector<std::string> failing;
    std::map<std::string, std::optional<std::vector<std::string>>> actors;
    for (const std::string& path : models) {
        const auto bytes = provider.ReadFile(path);
        if (!bytes)
            continue;
        const std::string actor = ActorPathOf(*bytes);
        if (actor.empty())
            continue;
        ++named;
        // The actor is opened through the tier the model belongs to, as the
        // game opens it.
        const bool definitive = Lower(path).find("_de.w3mod:") != std::string::npos;
        const std::string cached = (definitive ? "de:" : "hd:") + Lower(actor);
        auto found = actors.find(cached);
        if (found == actors.end()) {
            provider.SetArtTier(definitive ? Wc3ArtTier::Definitive : Wc3ArtTier::Reforged);
            found = actors.emplace(cached, face::Warcraft3ActorBones(provider, actor)).first;
        }
        if (!found->second) {
            ++unread;
            continue;
        }
        ++read;
        whiteout::mdx::Parser parser;
        const whiteout::mdx::Model model = parser.parse(std::span<const u8>(*bytes));
        const std::set<std::string> have = BoneNames(model);
        usize missing = 0;
        for (const std::string& bone : *found->second)
            missing += have.count(bone) == 0 ? 1u : 0u;
        held += missing == 0 ? 1u : 0u;
        if (missing != 0 && failing.size() < 20)
            failing.push_back(path + " lacks " + std::to_string(missing) + " of " +
                              std::to_string(found->second->size()) + " bone(s) of " + actor);
    }
    std::cout << "[facefx casc] " << actorFiles.size() << " actor file(s), " << actorsRead << " read; "
              << models.size() << " .mdx, " << named << " name an actor, " << read << " with one that opens, "
              << unread << " with none; " << held << " hold every bone\n";
    for (const std::string& path : refused)
        std::cout << "  not read: " << path << "\n";
    for (const std::string& line : failing)
        std::cout << "  " << line << "\n";
    CHECK(refused.empty());
    CHECK(read > 0);
}

TEST_CASE("a face is written as WFD or as a game's files, named after the model", "[facefx]") {
    std::mt19937 shapes(61);
    const auto actor = ReadActor("speaker.facefx", MakeActor({"bone_head", "jaw"}, shapes));
    const face::BindModel model = MakeModel({{"bone_head", face::kNoNode, face::kIdentityFrame, {}, 0},
                                             {"jaw", 0, face::kIdentityFrame, {}, 1}});
    std::string error;
    const std::optional<face::WrittenFace> own =
        face::WriteFace(*actor, model, model, true, face::FaceTarget::Wfd, "Footman", &error);
    INFO(error);
    REQUIRE(own);
    REQUIRE(own->files.size() == 1);
    CHECK(own->files[0].name == "Footman.wfd");
    CHECK(own->fit.Fits());
    wfd::Parser parser;
    const std::optional<wfd::Document> read = parser.parse(own->files[0].bytes);
    REQUIRE(read);
    REQUIRE(read->rig);
    CHECK(read->generator == "WhiteoutFlakes");
    CHECK(read->rig->bones.size() == 2);

    // The game's: the actor first, under the name the model gives it.
    const std::optional<face::WrittenFace> wc3 =
        face::WriteFace(*actor, model, model, true, face::FaceTarget::Warcraft3, "Footman", &error);
    REQUIRE(wc3);
    REQUIRE_FALSE(wc3->files.empty());
    CHECK(wc3->files[0].name == "Footman.facefx");
    CHECK(ReadActor("Footman.facefx", wc3->files[0].bytes)->document->rig->bones.size() == 2);
    const std::optional<face::WrittenFace> sc2 =
        face::WriteFace(*actor, model, model, true, face::FaceTarget::StarCraft2, "Footman", &error);
    REQUIRE(sc2);
    REQUIRE_FALSE(sc2->files.empty());
    CHECK(sc2->files[0].name == "Footman.fxa");
}

TEST_CASE("a face crosses to the other game through the model's axes and unit", "[facefx]") {
    std::mt19937 shapes(67);
    const auto actor = ReadActor("speaker.facefx", MakeActor({"bone_head"}, shapes));
    const face::BindModel before = MakeModel({{"bone_head", face::kNoNode, face::kIdentityFrame, {}, 0}});
    // The same node as StarCraft II states it: a hundredth the size, its axes
    // turned a quarter about Z. Placed in the other game's space, where it was.
    const face::BindFrame native{0, -0.01f, 0, 0.01f, 0, 0, 0, 0, 0.01f, 0, 0, 0};
    const face::BindModel after = face::ModelSpaceOf(MakeModel({{"bone_head", face::kNoNode, native, {}, 0}}),
                                                     face::FrameGame::StarCraft2, 100.0f);
    CHECK(FrameGap(BindOf(after, "bone_head"), face::kIdentityFrame) < 1e-5);

    std::string error;
    const std::optional<face::WrittenFace> written =
        face::WriteFace(*actor, before, after, true, face::FaceTarget::Wfd, "speaker", &error);
    INFO(error);
    REQUIRE(written);
    wfd::Parser parser;
    const std::optional<wfd::Document> read = parser.parse(written->files[0].bytes);
    REQUIRE(read);
    REQUIRE(read->rig);
    // A root hangs from the model's space: its rest is in StarCraft II's
    // terms now, a hundredth the size with its axes turned back.
    const wfd::Transform& was = actor->document->rig->bones[0].rest;
    const wfd::Transform& is = read->rig->bones[0].rest;
    INFO(was.position.x << " " << was.position.y << " " << was.position.z << " -> " << is.position.x << " "
                        << is.position.y << " " << is.position.z);
    CHECK(std::abs(is.position.x - was.position.y / 100.0f) < 1e-4f);
    CHECK(std::abs(is.position.y + was.position.x / 100.0f) < 1e-4f);
    CHECK(std::abs(is.position.z - was.position.z / 100.0f) < 1e-4f);

    // Within a game, nothing crosses: the same model in its own frames.
    const face::BindModel same = face::ModelSpaceOf(before, face::FrameGame::Warcraft3, 1.0f);
    const std::optional<face::WrittenFace> kept =
        face::WriteFace(*actor, before, same, true, face::FaceTarget::Wfd, "speaker", &error);
    REQUIRE(kept);
    CHECK(kept->fit.Fits());
}

#if WDX_ENABLE_M3

namespace {

/// A StarCraft II head whose BONE values stand every bone well off where the
/// mesh is bound to it, as most portraits' do, and the same head as an export
/// writes it for Warcraft III: bound where `IREF` says, a hundred times the
/// size, its axes turned. "smoke" is no bone there.
struct TwoGameHead {
    whiteout::m3::Model sc2;
    whiteout::mdx::Model wc3;
    std::vector<std::string> names{"head", "jaw", "tongue", "tip", "smoke"};
    std::vector<int> parents{-1, 0, 1, 2, 1};
    std::vector<wfd::Transform> values; ///< The BONE values.
    std::vector<M4> binds;              ///< StarCraft II's.
    std::vector<M4> binds3;             ///< Warcraft III's.
    M4 toWc3 = Identity();

    explicit TwoGameHead(std::mt19937& random) {
        namespace mdx = whiteout::mdx;
        std::uniform_real_distribution<float> uniform(-1.0f, 1.0f);
        toWc3 = {{{0, 100, 0, 0}, {-100, 0, 0, 0}, {0, 0, 100, 0}, {0, 0, 0, 1}}};
        wc3.version = 1000;
        for (usize i = 0; i < names.size(); ++i) {
            wfd::Transform value;
            value.position = {uniform(random), uniform(random), uniform(random)};
            value.rotation = RandomTurn(random, 0.4f);
            values.push_back(value);
            wfd::Transform bind;
            bind.position = {uniform(random), uniform(random), uniform(random)};
            bind.rotation = RandomTurn(random, 0.4f);
            binds.push_back(LocalOf(bind));
            binds3.push_back(Mul(Mul(Invert(toWc3), binds[i]), toWc3));

            whiteout::m3::Bone bone;
            bone.name = names[i] + '\0';
            bone.parentIndex = parents[i] < 0 ? u16{0xFFFF} : static_cast<u16>(parents[i]);
            bone.position.initValue = {value.position.x, value.position.y, value.position.z};
            bone.rotation.initValue = {value.rotation.x, value.rotation.y, value.rotation.z, value.rotation.w};
            bone.scale.initValue = {1.0f, 1.0f, 1.0f};
            sc2.bones.push_back(bone);
            whiteout::m3::InitialReference reference;
            const M4 inverse = Invert(binds[i]);
            for (int r = 0; r < 4; ++r)
                for (int c = 0; c < 4; ++c)
                    reference.matrix.data[r][c] = static_cast<f32>(inverse[r][c]);
            sc2.initialReference.push_back(reference);

            mdx::Node node;
            node.name = names[i];
            node.objectId = static_cast<u32>(i);
            node.parentId = parents[i] < 0 ? mdx::Node::NO_PARENT : static_cast<u32>(parents[i]);
            if (names[i] == "smoke") {
                mdx::Helper helper;
                helper.node = node;
                wc3.helpers.push_back(helper);
            } else {
                mdx::Bone record;
                record.node = node;
                wc3.bones.push_back(record);
            }
            face::BindFrame frame{};
            for (usize r = 0; r < 4; ++r)
                for (usize c = 0; c < 3; ++c)
                    frame[r * 3 + c] = static_cast<f32>(binds3[i][r][c]);
            wc3.bindPoses.push_back(frame);
            wc3.pivotPoints.push_back({frame[9], frame[10], frame[11]});
        }
    }

    /// Each bone's skin, in Warcraft III's space, as StarCraft II plays @p rig
    /// at @p control's pose ("" for its rest) over the BONE values: a bone the
    /// rig does not name follows its parent.
    std::vector<M4> PlayedInSc2(const wfd::Rig& rig, const std::string& control) const {
        std::vector<M4> globals, skins;
        for (usize i = 0; i < names.size(); ++i) {
            const M4 local = LocalOf(Named(rig, control, names[i]).value_or(values[i]));
            globals.push_back(parents[i] < 0 ? local : Mul(local, globals[static_cast<usize>(parents[i])]));
            skins.push_back(Mul(Mul(Invert(toWc3), Mul(Invert(binds[i]), globals[i])), toWc3));
        }
        return skins;
    }

    /// The same as Warcraft III plays it: a bone the rig does not name keeps
    /// what the body gave it, here @p body.
    std::vector<M4> PlayedInWc3(const wfd::Rig& rig, const std::string& control, const std::vector<M4>& body) const {
        std::vector<M4> skins = body;
        for (usize i = 0; i < names.size(); ++i) {
            const std::optional<wfd::Transform> local = Named(rig, control, names[i]);
            if (!local)
                continue;
            const usize p = static_cast<usize>(parents[i]);
            const M4 above = parents[i] < 0 ? Identity() : Mul(binds3[p], skins[p]);
            skins[i] = Mul(Mul(Invert(binds3[i]), LocalOf(*local)), above);
        }
        return skins;
    }

    static std::optional<wfd::Transform> Named(const wfd::Rig& rig, const std::string& control,
                                               const std::string& bone) {
        for (u32 b = 0; b < rig.bones.size(); ++b) {
            if (rig.bones[b].name != bone)
                continue;
            for (const wfd::Pose& pose : rig.poses)
                for (const wfd::PoseBone& posed : pose.bones)
                    if (posed.bone == b && rig.controls[pose.control].name == control)
                        return Posed(rig.bones[b].rest, posed);
            return rig.bones[b].rest;
        }
        return std::nullopt;
    }
};

std::set<std::string> BonesNamed(const wfd::Rig& rig) {
    std::set<std::string> names;
    for (const wfd::Bone& bone : rig.bones)
        names.insert(bone.name);
    return names;
}

} // namespace

TEST_CASE("a face crosses the games from where the mesh is bound, not the bones' values", "[facefx]") {
    std::mt19937 random(71);
    const TwoGameHead head(random);

    // The rig names the jaw alone, at rest where the model's own values have it.
    wfd::Document document;
    wfd::Rig& rig = document.rig.emplace();
    rig.name = "head";
    rig.playback = wfd::Playback::forGame(wfd::Game::StarCraft2);
    rig.bones.push_back({"jaw", head.values[1]});
    rig.controls.push_back({});
    rig.controls.back().name = "open";
    wfd::Pose open;
    open.bones.push_back({0, {0.02f, -0.05f, 0.03f}, RandomTurn(random, 0.2f), {}});
    rig.poses.push_back(open);
    face::FaceRigFile file;
    file.game = face::FaceGame::StarCraft2;
    file.path = "head.fxa";
    file.document = std::make_shared<const wfd::Document>(document);

    const face::BindModel sc2 =
        face::ModelSpaceOf(face::StarCraft2Frames(head.sc2), face::FrameGame::StarCraft2, 1.0f);
    const face::BindModel wc3 =
        face::ModelSpaceOf(face::Warcraft3Frames(head.wc3), face::FrameGame::Warcraft3, 0.01f);
    std::string error;
    const std::optional<face::WrittenFace> written =
        face::WriteFace(file, sc2, wc3, false, face::FaceTarget::Warcraft3, "head", &error);
    INFO(error);
    REQUIRE(written);
    const auto actor = ReadActor("head.facefx", written->files.at(0).bytes);
    const wfd::Rig& made = *actor->document->rig;

    // What hangs under the jaw is named too, or Warcraft III leaves it behind;
    // a node that is no bone there is not, or the game plays no face at all.
    CHECK(BonesNamed(made) == std::set<std::string>{"jaw", "tongue", "tip"});
    REQUIRE_FALSE(written->notes.empty());
    CHECK(written->notes[0].find("tongue, tip") != std::string::npos);

    // What an export thinning the bones must leave in: every one it moves, and
    // what hangs beside them.
    CHECK(face::BonesOfFace(file, sc2) == std::vector<std::string>{"jaw", "tongue", "tip", "smoke"});
    wfd::Document tip = document;
    tip.rig->bones[0].name = "tongue";
    face::FaceRigFile lower = file;
    lower.document = std::make_shared<const wfd::Document>(tip);
    CHECK(face::BonesOfFace(lower, sc2) == std::vector<std::string>{"tongue", "tip", "smoke"});

    const std::vector<M4> body = head.PlayedInSc2({}, "");
    for (const std::string control : {"", "open"}) {
        const std::vector<M4> was = head.PlayedInSc2(rig, control);
        const std::vector<M4> is = head.PlayedInWc3(made, control, body);
        for (const usize bone : {0u, 1u, 2u, 3u}) {
            INFO("\"" << control << "\" on " << head.names[bone]);
            CHECK(Distance(was[bone], is[bone]) < 0.02);
        }
    }

    // And back: the same bones, where Warcraft III plays them.
    const face::BindModel from =
        face::ModelSpaceOf(face::Warcraft3Frames(head.wc3), face::FrameGame::Warcraft3, 1.0f);
    const face::BindModel to =
        face::ModelSpaceOf(face::StarCraft2Frames(head.sc2), face::FrameGame::StarCraft2, 100.0f);
    const std::optional<face::WrittenFace> returned =
        face::WriteFace(*actor, from, to, false, face::FaceTarget::StarCraft2, "head", &error);
    REQUIRE(returned);
    const std::shared_ptr<const face::FaceRigFile> back =
        face::ReadFaceRig("head.fxa", returned->files.at(0).bytes, &error);
    REQUIRE(back);
    CHECK(BonesNamed(*back->document->rig) == BonesNamed(made));
    for (const std::string control : {"", "open"}) {
        const std::vector<M4> was = head.PlayedInWc3(made, control, body);
        const std::vector<M4> is = head.PlayedInSc2(*back->document->rig, control);
        for (const usize bone : {0u, 1u, 2u, 3u}) {
            INFO("back, \"" << control << "\" on " << head.names[bone]);
            CHECK(Distance(was[bone], is[bone]) < 0.02);
        }
    }
}

TEST_CASE("an export that thins the bones leaves a face's in", "[facefx]") {
    // Nothing the clips play moves the jaw, the lip or the tuft under the jaw.
    std::mt19937 random(79);
    whiteout::mdx::Model model = MakeSpeaker("speaker.facefx", random);
    whiteout::mdx::Bone tuft = model.bones[3];
    tuft.node.name = "tuft";
    tuft.node.objectId = 5;
    tuft.node.parentId = 3;
    const face::BindFrame bind = RandomFrame(random, 30.0);
    model.bones.push_back(tuft);
    model.bindPoses.push_back(bind);
    model.pivotPoints.push_back({bind[9], bind[10], bind[11]});
    io::MdxModelAdapter adapter(std::move(model));
    const io::WemExportResult speaker = io::ExportModelToWem(adapter);
    REQUIRE(speaker.ok());

    io::MdxExportOptions mdx;
    mdx.profile = wem::ProfileId::Wc3Reforged;
    mdx.reduceBones = 2;
    io::M3ExportOptions m3;
    m3.reduceBones = 2;
    const auto left = [&] {
        const io::MdxExportResult toMdx = io::ConvertWemToMdx(*speaker.document, mdx);
        const io::M3ExportResult toM3 = io::ConvertWemToM3(*speaker.document, m3);
        REQUIRE(toMdx.ok());
        REQUIRE(toM3.ok());
        std::set<std::string> wc3, sc2;
        for (const whiteout::mdx::Bone& bone : toMdx.model->bones)
            wc3.insert(bone.node.name);
        for (const whiteout::m3::Bone& bone : toM3.model->bones)
            sc2.insert(bone.name.substr(0, bone.name.find('\0')));
        std::set<std::string> face;
        for (const std::string name : {"jaw", "lip", "tuft"}) {
            CHECK(wc3.count(name) == sc2.count(name));
            if (wc3.count(name) != 0)
                face.insert(name);
        }
        return face;
    };
    // A face's bones are known by their names, and any other by the face.
    CHECK(left() == std::set<std::string>{"jaw", "lip"});
    mdx.faceBones = m3.faceBones = {"tuft"};
    CHECK(left() == std::set<std::string>{"jaw", "lip", "tuft"});
}

TEST_CASE("the helper that stretches a face's bone is written as a bone", "[facefx]") {
    std::mt19937 random(83);
    whiteout::mdx::Model model = MakeSpeaker("speaker.facefx", random);
    for (const u32 bone : {3u, 4u}) {
        whiteout::mdx::Helper stretch;
        stretch.node.name = model.bones[bone].node.name + "_stretch";
        stretch.node.objectId = bone + 2;
        stretch.node.parentId = 2;
        stretch.node.type = whiteout::mdx::Node::NodeType::Helper;
        model.bones[bone].node.parentId = stretch.node.objectId;
        model.helpers.push_back(stretch);
        model.bindPoses.push_back(face::kIdentityFrame);
        model.pivotPoints.push_back({});
    }
    io::MdxModelAdapter adapter(std::move(model));
    const io::WemExportResult speaker = io::ExportModelToWem(adapter);
    REQUIRE(speaker.ok());
    io::MdxExportOptions options;
    options.profile = wem::ProfileId::Wc3Reforged;
    options.faceBones = {"jaw"};
    const io::MdxExportResult written = io::ConvertWemToMdx(*speaker.document, options);
    REQUIRE(written.ok());
    std::map<std::string, u32> bones, helpers;
    for (const whiteout::mdx::Bone& bone : written.model->bones)
        bones[bone.node.name] = bone.node.objectId;
    for (const whiteout::mdx::Helper& helper : written.model->helpers)
        helpers[helper.node.name] = helper.node.objectId;
    REQUIRE(bones.count("jaw_stretch") == 1);
    CHECK(helpers.count("jaw_stretch") == 0);
    CHECK(helpers.count("lip_stretch") == 1);
    for (const whiteout::mdx::Bone& bone : written.model->bones)
        if (bone.node.name == "jaw")
            CHECK(bone.node.parentId == bones["jaw_stretch"]);
}

TEST_CASE("a face crossing to Warcraft III holds still the bone that stretches its own", "[facefx]") {
    std::mt19937 random(89);
    const TwoGameHead head(random);
    wfd::Document document;
    wfd::Rig& rig = document.rig.emplace();
    rig.name = "head";
    rig.playback = wfd::Playback::forGame(wfd::Game::StarCraft2);
    rig.bones.push_back({"jaw", head.values[1]});
    rig.controls.push_back({});
    rig.controls.back().name = "open";
    wfd::Pose open;
    open.bones.push_back({0, {0.02f, -0.05f, 0.03f}, RandomTurn(random, 0.2f), {}});
    rig.poses.push_back(open);
    face::FaceRigFile file;
    file.game = face::FaceGame::StarCraft2;
    file.path = "head.fxa";
    file.document = std::make_shared<const wfd::Document>(document);

    // The head as an export writes it where the jaw shears: a bone between the
    // two, keyed by the body and bound at nothing.
    const auto stretched = [](TwoGameHead at, bool bone) {
        namespace mdx = whiteout::mdx;
        at.names.insert(at.names.begin() + 1, "jaw_stretch");
        at.parents = {-1, 0, 1, 2, 3, 2};
        at.values.insert(at.values.begin() + 1, wfd::Transform{});
        at.binds3.insert(at.binds3.begin() + 1, Identity());
        const u32 id = static_cast<u32>(at.wc3.bones.size() + at.wc3.helpers.size());
        mdx::Node node;
        node.name = "jaw_stretch";
        node.objectId = id;
        node.parentId = 0;
        at.wc3.bones[1].node.parentId = id;
        if (bone) {
            mdx::Bone record;
            record.node = node;
            at.wc3.bones.push_back(record);
        } else {
            mdx::Helper record;
            record.node = node;
            at.wc3.helpers.push_back(record);
        }
        at.wc3.bindPoses.push_back(face::kIdentityFrame);
        at.wc3.pivotPoints.push_back({});
        return at;
    };
    const face::BindModel sc2 =
        face::ModelSpaceOf(face::StarCraft2Frames(head.sc2), face::FrameGame::StarCraft2, 1.0f);
    const auto write = [&](const TwoGameHead& to) {
        std::string error;
        std::optional<face::WrittenFace> written = face::WriteFace(
            file, sc2, face::ModelSpaceOf(face::Warcraft3Frames(to.wc3), face::FrameGame::Warcraft3, 0.01f), false,
            face::FaceTarget::Warcraft3, "head", &error);
        INFO(error);
        REQUIRE(written);
        return *written;
    };
    const auto strays = [](const face::WrittenFace& written) {
        return std::any_of(written.notes.begin(), written.notes.end(),
                           [](const std::string& note) { return note.find("may stray") != std::string::npos; });
    };

    // No bone: nothing can hold it, which is said.
    const face::WrittenFace loose = write(stretched(head, false));
    CHECK(strays(loose));
    CHECK(BonesNamed(*ReadActor("head.facefx", loose.files.at(0).bytes)->document->rig).count("jaw_stretch") == 0);

    const face::WrittenFace written = write(stretched(head, true));
    CHECK_FALSE(strays(written));
    const auto actor = ReadActor("head.facefx", written.files.at(0).bytes);
    const wfd::Rig& made = *actor->document->rig;
    CHECK(BonesNamed(made) == std::set<std::string>{"jaw", "jaw_stretch", "tongue", "tip"});

    // Under an animation that moves the head and stretches the jaw.
    std::uniform_real_distribution<float> uniform(-1.0f, 1.0f);
    TwoGameHead moved = head;
    moved.values[0].position = {uniform(random), uniform(random), uniform(random)};
    moved.values[0].rotation = RandomTurn(random, 0.6f);
    std::vector<M4> body = moved.PlayedInSc2({}, "");
    wfd::Transform keyed;
    keyed.position = {40.0f, -25.0f, 60.0f};
    keyed.rotation = RandomTurn(random, 0.8f);
    body.insert(body.begin() + 1, LocalOf(keyed));
    for (const std::string control : {"", "open"}) {
        const std::vector<M4> was = moved.PlayedInSc2(rig, control);
        const std::vector<M4> is = stretched(moved, true).PlayedInWc3(made, control, body);
        for (const usize bone : {0u, 1u, 2u, 3u}) {
            INFO("\"" << control << "\" on " << head.names[bone]);
            CHECK(Distance(was[bone], is[bone == 0 ? 0 : bone + 1]) < 0.02);
        }
    }
}

TEST_CASE("a StarCraft II bone is framed by IREF, and by its values where it has none", "[facefx]") {
    std::mt19937 random(73);
    TwoGameHead head(random);
    head.sc2.initialReference.resize(2);
    head.sc2.initialReference[1].matrix = {}; // Inverts to nothing.
    const face::BindModel model = face::StarCraft2Frames(head.sc2);
    REQUIRE(model.nodes.size() == head.names.size());
    CHECK(model.nodes[0].name == "head");
    CHECK(Distance(FromFrame(model.nodes[0].bind), head.binds[0]) < 1e-5);
    const M4 jaw = Mul(LocalOf(head.values[1]), head.binds[0]);
    CHECK(Distance(FromFrame(model.nodes[1].bind), jaw) < 1e-5);
    CHECK(Distance(FromFrame(model.nodes[2].bind), Mul(LocalOf(head.values[2]), jaw)) < 1e-5);
    REQUIRE(model.nodes[2].unkeyed);
    CHECK(model.nodes[2].unkeyed->position.x == head.values[2].position.x);
}

#endif // WDX_ENABLE_M3

#endif // WDX_HAVE_FACE
