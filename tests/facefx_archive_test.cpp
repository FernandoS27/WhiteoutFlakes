// The whole FaceFX actor file, read and written (FACEFX_ACTOR_FORMAT.md), and
// an actor fitted to a model whose bones changed (FACEFX_WRITER_DESIGN.md §2).
//
// The writer's oracle is the game's own files: every actor it ships, read and
// written back, must come back byte for byte. The fit's oracle is the game's
// own chain, `world[X] = Bind[X]^-1 . L . Bind[parent] . world[parent]`: a
// bone carried to another parent must land where it did, for any pose.

#include <catch2/catch_test_macros.hpp>

#include "edit/edit_session.h"
#include "edit/facefx_edit.h"
#include "io/facefx_actor.h"
#include "io/facefx_archive.h"
#include "io/facefx_fit.h"
#include "io/file_content_provider.h"
#include "io/mdx_model_adapter.h"
#include "io/storage/casc_registry.h"
#include "io/wem/wem_export.h"
#include "edit/node_edits.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <whiteout/models/mdx/mdx.h>
#include <whiteout/models/wem/reflect_bytes.h>
#include <whiteout/models/wem/rigging/rebind.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <random>
#include <set>
#include <string>
#include <vector>

using namespace whiteout::flakes;
namespace fs = std::filesystem;
namespace wem = whiteout::models::wem;

namespace {

using Bytes = std::vector<u8>;

fs::path CorpusRoot() {
    if (const char* v = std::getenv("WDX_TEST_WC3_CORPUS"); v && *v)
        return fs::path(v);
    return fs::path("C:/Projects/WhiteoutLib/Corpus/MDL");
}

Bytes ReadAll(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    return Bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
}

std::string Lower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

bool IsActorPath(const std::string& path) {
    const std::string lower = Lower(path);
    const auto ends = [&](std::string_view tail) {
        return lower.size() >= tail.size() && lower.compare(lower.size() - tail.size(), tail.size(), tail) == 0;
    };
    return ends(".facefx") || ends(".facefx_ingame");
}

/// Each distinct file read and written back. Counts what came back the same.
struct RoundTrip {
    std::set<Bytes> seen;
    usize same = 0;
    std::vector<std::string> failed;

    void Check(const std::string& name, const Bytes& bytes) {
        if (!seen.insert(bytes).second)
            return;
        std::string error;
        const std::optional<io::FaceFxArchive> archive = io::ReadFaceFxArchive(bytes, &error);
        if (!archive) {
            failed.push_back(name + ": not read: " + error);
            return;
        }
        if (io::WriteFaceFxArchive(*archive) != bytes) {
            failed.push_back(name + ": written back differently");
            return;
        }
        ++same;
    }
};

// ---- The game's chain, in doubles (tools/facefx_oracle/ffx_edit.py) ----

/// Row vectors: v' = v . m.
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

using Q = std::array<double, 4>; // w, x, y, z

Q QMul(const Q& a, const Q& b) {
    return {a[0] * b[0] - a[1] * b[1] - a[2] * b[2] - a[3] * b[3],
            a[0] * b[1] + a[1] * b[0] + a[2] * b[3] - a[3] * b[2],
            a[0] * b[2] - a[1] * b[3] + a[2] * b[0] + a[3] * b[1],
            a[0] * b[3] + a[1] * b[2] - a[2] * b[1] + a[3] * b[0]};
}

/// `trs(pos, rot, scale)`: v . S . R + p.
M4 Trs(const std::array<double, 3>& p, Q q, const std::array<double, 3>& s) {
    const double n = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    for (double& v : q)
        v /= n;
    const double w = q[0], x = q[1], y = q[2], z = q[3];
    const double r[3][3] = {{1 - 2 * (y * y + z * z), 2 * (x * y - w * z), 2 * (x * z + w * y)},
                            {2 * (x * y + w * z), 1 - 2 * (x * x + z * z), 2 * (y * z - w * x)},
                            {2 * (x * z - w * y), 2 * (y * z + w * x), 1 - 2 * (x * x + y * y)}};
    M4 m = Identity();
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            m[i][j] = s[static_cast<usize>(i)] * r[i][j];
    for (int j = 0; j < 3; ++j)
        m[3][j] = p[static_cast<usize>(j)];
    return m;
}

/// `_processFrame` for one bone at graph node values @p weights.
M4 FaceLocal(const io::FaceFxBone& bone, const std::map<u32, double>& weights) {
    std::array<double, 3> p{bone.bind.pos[0], bone.bind.pos[1], bone.bind.pos[2]};
    Q q{bone.bind.rot[0], bone.bind.rot[1], bone.bind.rot[2], bone.bind.rot[3]};
    std::array<double, 3> s{bone.bind.scale[0], bone.bind.scale[1], bone.bind.scale[2]};
    for (const io::FaceFxBoneLink& link : bone.links) {
        const auto found = weights.find(link.node);
        const double w = found != weights.end() ? found->second : 0.0;
        if (w == 0.0)
            continue;
        for (int i = 0; i < 3; ++i) {
            p[static_cast<usize>(i)] += w * link.delta.pos[static_cast<usize>(i)];
            s[static_cast<usize>(i)] += w * link.delta.scale[static_cast<usize>(i)];
        }
        Q d{w * link.delta.rot[0], w * link.delta.rot[1], w * link.delta.rot[2], w * link.delta.rot[3]};
        d[0] += 1.0;
        q = QMul(q, d);
    }
    return Trs(p, q, s);
}

/// A model vector (x, y, z) is the FaceFX (z, x, y): model -> FaceFX.
M4 ToFace() {
    M4 a{};
    a[1][0] = a[2][1] = a[0][2] = a[3][3] = 1.0;
    return a;
}

M4 FromFrame(const io::FaceFxBindFrame& f) {
    M4 m = Identity();
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c)
            m[r][c] = f[static_cast<usize>(r * 3 + c)];
    for (int c = 0; c < 3; ++c)
        m[3][c] = f[static_cast<usize>(9 + c)];
    return m;
}

/// `ApplyFaceFxAnimation`, the parent held at its bind.
M4 World(const io::FaceFxBone& bone, const std::map<u32, double>& weights, const io::FaceFxBindFrame& bind,
         const io::FaceFxBindFrame& parentBind) {
    const M4 local = Mul(Mul(ToFace(), FaceLocal(bone, weights)), Invert(ToFace()));
    return Mul(Mul(Invert(FromFrame(bind)), local), FromFrame(parentBind));
}

double Distance(const M4& a, const M4& b) {
    double worst = 0.0;
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
            worst = std::max(worst, std::fabs(a[r][c] - b[r][c]));
    return worst;
}

/// A random rotation, a translation within @p reach and a uniform @p scale,
/// as a `BPOS` frame.
io::FaceFxBindFrame RandomFrame(std::mt19937& random, double reach, double scale = 1.0) {
    std::normal_distribution<double> normal;
    std::uniform_real_distribution<double> uniform(-reach, reach);
    Q q{normal(random), normal(random), normal(random), normal(random)};
    const M4 r = Trs({uniform(random), uniform(random), uniform(random)}, q, {scale, scale, scale});
    io::FaceFxBindFrame f{};
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            f[static_cast<usize>(i * 3 + j)] = r[i][j];
    for (int j = 0; j < 3; ++j)
        f[static_cast<usize>(9 + j)] = r[3][j];
    return f;
}

/// An actor of @p bones, each with a rest and two poses, over a small graph:
/// the shape a shipped one has, made here.
io::FaceFxArchive MakeArchive(const std::vector<std::string>& bones, std::mt19937& random) {
    std::uniform_real_distribution<float> uniform(-1.0f, 1.0f);
    io::FaceFxArchive a;
    a.name = "speaker";
    for (const char* name : {"open", "smile", "blink"}) {
        io::FaceFxGraphNode node;
        node.type = 4;
        a.graph.nodes.push_back(node);
        a.graph.names.push_back(name);
        a.graph.userProps.emplace_back();
        a.graph.pvs.push_back({3, {1u}});
        a.graph.defaults.push_back(0.0f);
    }
    a.graph.alwaysOn = {3, {0u}};
    a.defaultGroup.name = "Default";
    a.phonemes.map.push_back({0, "open", 1.0f});
    a.phonemes.targets.push_back({"open", 0});
    for (const std::string& name : bones) {
        io::FaceFxBone bone;
        bone.name = name;
        bone.bind.pos = {uniform(random) * 10, uniform(random) * 10, uniform(random) * 10};
        bone.bind.rot = {1.0f, uniform(random) * 0.2f, uniform(random) * 0.2f, uniform(random) * 0.2f};
        bone.weighted = bone.bind;
        for (u32 node = 0; node < 2; ++node) {
            io::FaceFxBoneLink link;
            link.node = node;
            link.delta.pos = {uniform(random), uniform(random), uniform(random)};
            link.delta.rot = {0.0f, uniform(random) * 0.3f, uniform(random) * 0.3f, uniform(random) * 0.3f};
            link.delta.scale = {0.0f, 0.0f, 0.0f};
            bone.links.push_back(link);
        }
        a.bones.push_back(std::move(bone));
    }
    return a;
}

const io::FaceFxBone* BoneNamed(const io::FaceFxArchive& a, const std::string& name) {
    for (const io::FaceFxBone& bone : a.bones)
        if (bone.name == name)
            return &bone;
    return nullptr;
}

/// Whether @p before under @p bind / @p parent and @p after under @p bind /
/// @p newParent land alike over random poses.
double WorstPose(const io::FaceFxBone& before, const io::FaceFxBindFrame& bind, const io::FaceFxBindFrame& parent,
                 const io::FaceFxBone& after, const io::FaceFxBindFrame& newParent, std::mt19937& random) {
    std::uniform_real_distribution<double> weight(0.0, 1.0);
    double worst = 0.0;
    for (int trial = 0; trial < 32; ++trial) {
        const std::map<u32, double> w = trial == 0 ? std::map<u32, double>{}
                                                   : std::map<u32, double>{{0, weight(random)}, {1, weight(random)}};
        worst = std::max(worst, Distance(World(before, w, bind, parent), World(after, w, bind, newParent)));
    }
    return worst;
}

} // namespace

TEST_CASE("an actor made here is written and read back as it was", "[facefx]") {
    std::mt19937 random(7);
    const io::FaceFxArchive made = MakeArchive({"rig:head_bind_jnt", "jaw_bind_jnt", "lip"}, random);
    const Bytes bytes = io::WriteFaceFxArchive(made);
    std::string error;
    const std::optional<io::FaceFxArchive> read = io::ReadFaceFxArchive(bytes, &error);
    INFO(error);
    REQUIRE(read.has_value());
    CHECK(io::WriteFaceFxArchive(*read) == bytes);
    REQUIRE(read->bones.size() == 3);
    CHECK(read->bones[1].name == "jaw_bind_jnt");
    CHECK(read->bones[1].bind.pos == made.bones[1].bind.pos);
    CHECK(read->graph.names == made.graph.names);
    // The bone-list reader takes what the writer writes.
    const std::optional<io::FaceFxActor> bones = io::ReadFaceFxActor(bytes);
    REQUIRE(bones.has_value());
    CHECK(bones->bones == std::vector<std::string>{"rig:head_bind_jnt", "jaw_bind_jnt", "lip"});

    // An actor with no bones lists no `FxBone`, and still reads.
    io::FaceFxArchive none = made;
    none.bones.clear();
    const std::optional<io::FaceFxArchive> empty = io::ReadFaceFxArchive(io::WriteFaceFxArchive(none));
    REQUIRE(empty.has_value());
    CHECK(empty->bones.empty());

    // Cut short anywhere, it is not read, and nothing past the end is.
    for (usize size = 0; size < bytes.size(); size += 7)
        CHECK_FALSE(io::ReadFaceFxArchive(std::span<const u8>(bytes.data(), size)).has_value());
    Bytes longer = bytes;
    longer.push_back(0);
    CHECK_FALSE(io::ReadFaceFxArchive(longer).has_value());
}

TEST_CASE("the fit drops, renames and carries bones over to their new parents", "[facefx]") {
    std::mt19937 random(11);
    // root - head - mid - jaw; head - lip; head - gone - chin.
    io::FaceFxRig before;
    const auto add = [&](io::FaceFxRig& rig, const std::string& name, u32 parent, i64 id,
                         const io::FaceFxBindFrame& bind) {
        rig.nodes.push_back({name, parent, bind, id});
        return static_cast<u32>(rig.nodes.size() - 1);
    };
    const io::FaceFxBindFrame head = RandomFrame(random, 40.0);
    const io::FaceFxBindFrame mid = RandomFrame(random, 40.0, 1.5);
    const io::FaceFxBindFrame jaw = RandomFrame(random, 40.0);
    const io::FaceFxBindFrame lip = RandomFrame(random, 40.0);
    const io::FaceFxBindFrame gone = RandomFrame(random, 40.0);
    const io::FaceFxBindFrame chin = RandomFrame(random, 40.0);
    const u32 h = add(before, "bone_head", io::kFaceFxNoParent, 0, head);
    const u32 m = add(before, "mid", h, 1, mid);
    add(before, "jaw", m, 2, jaw);
    add(before, "lip", h, 3, lip);
    const u32 g = add(before, "gone", h, 4, gone);
    add(before, "chin", g, 5, chin);

    // mid and gone deleted, lip renamed: what a Nodes workspace session leaves.
    io::FaceFxRig after;
    const u32 h2 = add(after, "bone_head", io::kFaceFxNoParent, 0, head);
    add(after, "jaw", h2, 2, jaw);
    add(after, "lip_upper", h2, 3, lip);
    add(after, "chin", h2, 5, chin);

    std::mt19937 shapes(3);
    const io::FaceFxArchive actor = MakeArchive({"rig:head_bind_jnt", "rig:jaw", "rig:lip", "rig:gone", "rig:chin"},
                                                shapes);
    std::vector<std::string> names;
    for (const io::FaceFxBone& bone : actor.bones)
        names.push_back(bone.name);
    const io::FaceFxFit fit = io::PlanFaceFxFit(names, before, after);
    REQUIRE(fit.bones.size() == 5);
    CHECK_FALSE(fit.Fits());
    CHECK_FALSE(fit.bones[0].Changes()); // the head is where it was
    CHECK(fit.bones[1].reparented);
    CHECK(fit.bones[1].oldParent == "mid");
    CHECK(fit.bones[1].newParent == "bone_head");
    CHECK(fit.bones[1].exact); // a uniformly scaled frame carries exactly
    CHECK(fit.bones[2].renamed);
    CHECK(fit.bones[2].newName == "rig:lip_upper");
    CHECK(fit.bones[3].missing);
    CHECK(fit.bones[4].reparented);
    CHECK(fit.bones[4].parentLost); // it hung under a bound bone the model lost
    CHECK_FALSE(fit.bones[4].exact);
    CHECK(fit.Missing() == 1);
    CHECK(fit.Renamed() == 1);
    CHECK(fit.Reparented() == 2);

    io::FaceFxArchive fitted = actor;
    REQUIRE(io::ApplyFaceFxFit(fitted, fit));
    const std::optional<io::FaceFxArchive> read = io::ReadFaceFxArchive(io::WriteFaceFxArchive(fitted));
    REQUIRE(read.has_value());
    std::vector<std::string> kept;
    for (const io::FaceFxBone& bone : read->bones)
        kept.push_back(bone.name);
    CHECK(kept == std::vector<std::string>{"rig:head_bind_jnt", "rig:jaw", "rig:lip_upper", "rig:chin"});
    // Every bone the actor names is in the model now: the game plays it.
    for (const std::string& bone : kept)
        CHECK(after.Find(io::WarcraftFaceFxBoneName(bone)) != io::kFaceFxNoParent);

    // The jaw lands where it did for every pose: mid held at its bind under
    // the head while the face played, as a deleted helper did.
    const double moved = WorstPose(*BoneNamed(actor, "rig:jaw"), jaw, mid, *BoneNamed(*read, "rig:jaw"), head,
                                   random);
    INFO("jaw " << moved);
    CHECK(moved < 1e-3);
    // Planned against the rig it now fits, the actor fits.
    CHECK(io::PlanFaceFxFit(kept, after, after).Fits());
    // A model that never had the bone gets nothing to carry, only a drop.
    const io::FaceFxFit blind = io::PlanFaceFxFit(names, after, after);
    CHECK(blind.Missing() == 2);
    CHECK(blind.Reparented() == 0);
}

TEST_CASE("a sheared parent frame is carried as nearly as a bone can be", "[facefx]") {
    std::mt19937 random(5);
    io::FaceFxBindFrame sheared = RandomFrame(random, 20.0);
    sheared[1] += 0.4; // a shear no TRS holds
    io::FaceFxRig before;
    before.nodes.push_back({"bone_head", io::kFaceFxNoParent, io::kFaceFxIdentityFrame, 0});
    before.nodes.push_back({"skew", 0, sheared, 1});
    before.nodes.push_back({"jaw", 1, RandomFrame(random, 20.0), 2});
    io::FaceFxRig after;
    after.nodes.push_back({"bone_head", io::kFaceFxNoParent, io::kFaceFxIdentityFrame, 0});
    after.nodes.push_back({"jaw", 0, before.nodes[2].bind, 2});
    const io::FaceFxFit fit = io::PlanFaceFxFit(std::vector<std::string>{"jaw"}, before, after);
    REQUIRE(fit.bones.size() == 1);
    CHECK(fit.bones[0].reparented);
    CHECK_FALSE(fit.bones[0].exact);
    CHECK(fit.Inexact() == 1);
}

namespace {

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
    const auto bone = [&](const std::string& name, u32 parent, const io::FaceFxBindFrame& bind) {
        mdx::Bone record;
        record.node.name = name;
        record.node.objectId = static_cast<u32>(model.bones.size());
        record.node.parentId = parent;
        record.node.type = mdx::Node::NodeType::Bone;
        model.pivotPoints.push_back({static_cast<f32>(bind[9]), static_cast<f32>(bind[10]),
                                     static_cast<f32>(bind[11])});
        std::array<f32, 12> frame{};
        for (usize i = 0; i < 12; ++i)
            frame[i] = static_cast<f32>(bind[i]);
        model.bindPoses.push_back(frame);
        model.bones.push_back(record);
        return record.node.objectId;
    };
    const u32 root = bone("root", mdx::Node::NO_PARENT, io::kFaceFxIdentityFrame);
    const u32 face = bone("face", root, RandomFrame(random, 30.0));
    const u32 head = bone("bone_head", face, RandomFrame(random, 30.0));
    bone("jaw", head, RandomFrame(random, 30.0));
    bone("lip", head, RandomFrame(random, 30.0));
    model.faceEffects.push_back({"Node", actorPath});
    return model;
}

u32 NodeNamed(const wem::NodeTree& tree, const std::string& name) {
    for (u32 n = 0; n < tree.size(); ++n)
        if (tree.nodes[n].name == name && !tree.nodes[n].removed)
            return n;
    return wem::kInvalidNode;
}

io::FaceFxBindFrame BindOf(const io::FaceFxRig& rig, const std::string& name) {
    const u32 n = rig.Find(name);
    return n < rig.nodes.size() ? rig.nodes[n].bind : io::kFaceFxIdentityFrame;
}

} // namespace

TEST_CASE("an edited model's actor is checked against its rig and regenerated", "[facefx]") {
    std::mt19937 random(23);
    io::MdxModelAdapter adapter(MakeSpeaker("speaker.facefx", random));
    io::WemExportResult converted = io::ExportModelToWem(adapter);
    REQUIRE(converted.ok());
    edit::EditSession session(std::move(*converted.document), wem::ProfileId::Wc3Reforged);
    edit::NoteFaceFxRig(session);

    const io::FaceFxRig opened = edit::FaceFxRigOf(session);
    // The cameras and the FAFX entry are not bones; the five nodes are.
    CHECK(opened.nodes.size() == 5);
    REQUIRE(opened.Find("bone_head") != io::kFaceFxNoParent);
    CHECK(opened.nodes[opened.Find("bone_head")].parent == opened.Find("face"));

    std::mt19937 shapes(29);
    const io::FaceFxArchive actor = MakeArchive({"rig:head_bind_jnt", "jaw", "lip"}, shapes);
    std::vector<std::string> names = {"rig:head_bind_jnt", "jaw", "lip"};
    CHECK(edit::CheckFaceFxActor(session, "speaker.facefx", names).Fits());

    // The node above the head goes: the head hangs under the root now.
    REQUIRE(session.RemoveNodeSet({NodeNamed(*session.Nodes(), "face")}));
    const io::FaceFxFit fit = edit::CheckFaceFxActor(session, "Speaker.FaceFX", names);
    REQUIRE(fit.bones.size() == 3);
    CHECK(fit.bones[0].reparented);
    CHECK(fit.bones[0].oldParent == "face");
    CHECK(fit.bones[0].newParent == "root");
    CHECK_FALSE(fit.bones[1].Changes());
    // An actor nothing was fitted to here is checked by name alone.
    CHECK(edit::CheckFaceFxActor(session, "other.facefx", names).Fits());

    const std::optional<edit::FaceFxRegenerated> made = edit::RegenerateFaceFxActor(session, "speaker.facefx", actor);
    REQUIRE(made.has_value());
    const std::optional<io::FaceFxArchive> read = io::ReadFaceFxArchive(made->bytes);
    REQUIRE(read.has_value());
    REQUIRE(read->bones.size() == 3);
    const io::FaceFxRig now = edit::FaceFxRigOf(session);
    const double moved = WorstPose(actor.bones[0], BindOf(opened, "bone_head"), BindOf(opened, "face"),
                                   read->bones[0], BindOf(now, "root"), random);
    INFO("head " << moved);
    CHECK(moved < 1e-3);

    // The new file fits the model it was made from; the old one still fits
    // the model it was, which an undo brings back.
    edit::NoteFaceFxRig(session, "speaker_2.facefx");
    CHECK(edit::CheckFaceFxActor(session, "speaker_2.facefx", names).Fits());
    REQUIRE(session.Undo());
    CHECK(edit::CheckFaceFxActor(session, "speaker.facefx", names).Fits());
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
}

TEST_CASE("every corpus actor is written back byte for byte", "[facefx][corpus]") {
    RoundTrip trip;
    std::error_code ec;
    if (fs::is_directory(CorpusRoot(), ec))
        for (fs::recursive_directory_iterator it(CorpusRoot(), ec), end; it != end; it.increment(ec)) {
            if (ec)
                break;
            // Named in UTF-8: a corpus file name need not fit the code page.
            const std::string name = io::PathToUtf8(it->path());
            if (it->is_regular_file(ec) && IsActorPath(name))
                trip.Check(name, ReadAll(it->path()));
        }
    if (trip.seen.empty())
        SKIP("no FaceFX actor under " + CorpusRoot().string());
    std::cout << "[facefx archive] " << trip.seen.size() << " distinct corpus actor(s), " << trip.same
              << " written back byte for byte\n";
    for (const std::string& line : trip.failed)
        std::cout << "  " << line << "\n";
    CHECK(trip.failed.empty());
}

TEST_CASE("every actor the game ships is written back byte for byte", "[facefx][corpus][casc]") {
    io::FileContentProvider provider;
    if (provider.GamePath(ProductId::Wc3).empty())
        SKIP("no Warcraft III install found");
    provider.SetGame(ProductId::Wc3);
    if (!provider.HasCasc())
        SKIP("Warcraft III install has no CASC storage");
    provider.SetArtTier(Wc3ArtTier::Reforged);

    io::CascOpenKey key;
    key.root = provider.InstallPath();
    std::string error;
    const auto casc = io::AcquireSharedCasc(key, error);
    REQUIRE(casc);
    std::vector<std::string> paths;
    std::set<std::array<u8, 16>> keys;
    casc->Storage().enumerate([&](const whiteout::storages::casc::EnumerateEntry& e) {
        const std::string path(e.path);
        if (IsActorPath(path) && keys.insert(e.cKey).second)
            paths.push_back(path);
        return true;
    });
    RoundTrip trip;
    for (const std::string& path : paths)
        if (const std::optional<Bytes> bytes = provider.ReadFile(path))
            trip.Check(path, *bytes);
    std::cout << "[facefx archive casc] " << paths.size() << " actor file(s), " << trip.seen.size()
              << " distinct, " << trip.same << " written back byte for byte\n";
    for (const std::string& line : trip.failed)
        std::cout << "  " << line << "\n";
    CHECK(trip.same > 0);
    CHECK(trip.failed.empty());
}

// ---- Bind orientation (EDIT_MODE_BIND_ORIENTATION_PLAN.md BO7) ------------------

using whiteout::Matrix44f;
using whiteout::Quaternion;
using whiteout::Vector3f;

namespace {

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

Matrix44f TurnAt(const Quaternion& turn, const Vector3f& at) {
    wem::Transform t;
    t.rotation = turn;
    return Matrix44f::translation(at * -1.0f) * wem::ToMatrix(t) * Matrix44f::translation(at);
}

/// The rest a bone gets as the game binds it, `Bind[X]^-1 . L . Bind[parent]`,
/// before under the frames it was fitted at and after under the new ones,
/// compared over random poses.
double WorstRebound(const io::FaceFxBone& before, const io::FaceFxBindFrame& bind, const io::FaceFxBindFrame& parent,
                    const io::FaceFxBone& after, const io::FaceFxBindFrame& newBind,
                    const io::FaceFxBindFrame& newParent, std::mt19937& random) {
    std::uniform_real_distribution<double> weight(0.0, 1.0);
    double worst = 0.0;
    for (int trial = 0; trial < 32; ++trial) {
        const std::map<u32, double> w = trial == 0 ? std::map<u32, double>{}
                                                   : std::map<u32, double>{{0, weight(random)}, {1, weight(random)}};
        worst = std::max(worst, Distance(World(before, w, bind, parent), World(after, w, newBind, newParent)));
    }
    return worst;
}

io::FaceFxBindFrame FittedOf(const io::FaceFxRig& rig, const std::string& name) {
    const u32 n = rig.Find(name);
    return n < rig.nodes.size() && rig.nodes[n].fitted ? *rig.nodes[n].fitted : io::kFaceFxIdentityFrame;
}

double FrameGap(const io::FaceFxBindFrame& a, const io::FaceFxBindFrame& b) {
    double worst = 0.0;
    for (usize i = 0; i < 12; ++i)
        worst = std::max(worst, std::fabs(a[i] - b[i]));
    return worst;
}

} // namespace

TEST_CASE("an actor beside the model, under its name, is the model's own", "[facefx][bind]") {
    CHECK(edit::IsOwnFaceFxActor("Arthas", "Arthas.facefx"));
    CHECK(edit::IsOwnFaceFxActor("Arthas", "arthas_2.FaceFX"));
    CHECK(edit::IsOwnFaceFxActor("arthas", "ARTHAS_17.facefx"));
    CHECK_FALSE(edit::IsOwnFaceFxActor("Arthas", "Units/Human/Arthas/Arthas.facefx"));
    CHECK_FALSE(edit::IsOwnFaceFxActor("Arthas", "other.facefx"));
    CHECK_FALSE(edit::IsOwnFaceFxActor("Arthas", "Arthas_.facefx"));
    CHECK_FALSE(edit::IsOwnFaceFxActor("Arthas", "Arthas_x.facefx"));
    CHECK_FALSE(edit::IsOwnFaceFxActor("Arth", "Arthas.facefx"));
}

TEST_CASE("an own actor is carried over a re-oriented bone, and a shipped one is left", "[facefx][bind]") {
    std::mt19937 random(31);
    edit::EditSession session = EnteredSpeaker(random);
    const io::FaceFxRig opened = edit::FaceFxRigOf(session);
    std::mt19937 shapes(37);
    const io::FaceFxArchive actor = MakeArchive({"rig:head_bind_jnt", "jaw", "lip"}, shapes);
    const std::vector<std::string> names = {"rig:head_bind_jnt", "jaw", "lip"};
    CHECK(edit::CheckFaceFxActor(session, "speaker.facefx", names, true).Fits());

    // Orient the head and the node above it, each about its own pivot.
    wem::NodeTree& tree = *session.Nodes();
    const u32 face = NodeNamed(tree, "face");
    const u32 head = NodeNamed(tree, "bone_head");
    REQUIRE(session.Commit(edit::TurnRests(tree, {face},
                                           TurnAt(Quaternion::from_axis_angle({0, 0, 1}, 0.6f), tree.nodes[face].pivot),
                                           edit::TurnMode::Orient)));
    REQUIRE(session.Commit(edit::TurnRests(tree, {head},
                                           TurnAt(Quaternion::from_axis_angle({1, 0, 0}, -0.4f), tree.nodes[head].pivot),
                                           edit::TurnMode::Orient)));
    const io::FaceFxRig now = edit::FaceFxRigOf(session);
    // A re-bind leaves the frames the actor was fitted at.
    CHECK(FrameGap(FittedOf(now, "bone_head"), BindOf(opened, "bone_head")) < 1e-6);
    CHECK(FrameGap(BindOf(now, "bone_head"), BindOf(opened, "bone_head")) > 1e-2);

    // The model's own actor: every bone re-bound, the head by its own frame
    // and its parent's, the jaw and the lip by theirs. An Orient keeps each
    // origin, so the carry is exact.
    const io::FaceFxFit fit = edit::CheckFaceFxActor(session, "speaker.facefx", names, true);
    REQUIRE(fit.bones.size() == 3);
    CHECK_FALSE(fit.Fits());
    CHECK(fit.Rebound() == 3);
    CHECK(fit.Inexact() == 0);
    const std::optional<edit::FaceFxRegenerated> made = edit::RegenerateFaceFxActor(session, "speaker.facefx", actor, true);
    REQUIRE(made.has_value());
    const std::optional<io::FaceFxArchive> read = io::ReadFaceFxArchive(made->bytes);
    REQUIRE(read.has_value());
    REQUIRE(read->bones.size() == 3);
    const char* nodes[] = {"bone_head", "jaw", "lip"};
    const char* parents[] = {"face", "bone_head", "bone_head"};
    for (usize i = 0; i < 3; ++i) {
        const double moved = WorstRebound(actor.bones[i], BindOf(opened, nodes[i]), BindOf(opened, parents[i]),
                                          read->bones[i], BindOf(now, nodes[i]), BindOf(now, parents[i]), random);
        INFO(nodes[i] << " " << moved);
        CHECK(moved < 1e-3);
    }

    // A shipped actor is left as it is (the user's Q3), and says why.
    const io::FaceFxFit shipped = edit::CheckFaceFxActor(session, "Units/Human/Footman/Footman.facefx", names, false);
    CHECK(shipped.Fits());
    CHECK(shipped.TurnsWithBones() == 3);
    CHECK(shipped.Rebound() == 0);
}

TEST_CASE("the frames an actor was fitted at follow a re-bind of the mesh, not one of the bones", "[facefx][bind]") {
    std::mt19937 random(41);
    edit::EditSession session = EnteredSpeaker(random);
    wem::NodeTree& tree = *session.Nodes();
    const u32 lip = NodeNamed(tree, "lip");
    const io::FaceFxRig opened = edit::FaceFxRigOf(session);

    // A Move in Nodes is a re-bind: the bind moves, the fit stays.
    wem::Transform local = tree.nodes[lip].local;
    local.translation = local.translation + Vector3f{0, 2, 0};
    REQUIRE(session.Commit(edit::SetNodeLocal(tree, lip, local)));
    io::FaceFxRig now = edit::FaceFxRigOf(session);
    CHECK(FrameGap(FittedOf(now, "lip"), BindOf(opened, "lip")) < 1e-6);
    CHECK(FrameGap(BindOf(now, "lip"), BindOf(opened, "lip")) > 1.0);
    // Moved, the lip's origin went with it: the carry is the nearest one.
    const std::vector<std::string> names = {"rig:head_bind_jnt", "jaw", "lip"};
    const io::FaceFxFit fit = edit::CheckFaceFxActor(session, "speaker.facefx", names, true);
    CHECK(fit.bones[2].rebound);
    CHECK_FALSE(fit.bones[2].exact);

    // Make Rest moves the mesh with the frames: the fit goes along, and the
    // actor fits as it is.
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
    CHECK(edit::CheckFaceFxActor(session, "speaker.facefx", names, true).Fits());
}

TEST_CASE("Regenerate sets the fit at the frames, in the step that repoints the actor", "[facefx][bind]") {
    std::mt19937 random(43);
    edit::EditSession session = EnteredSpeaker(random);
    wem::NodeTree& tree = *session.Nodes();
    const u32 head = NodeNamed(tree, "bone_head");
    REQUIRE(session.Commit(edit::TurnRests(tree, {head},
                                           TurnAt(Quaternion::from_axis_angle({0, 1, 0}, 0.5f), tree.nodes[head].pivot),
                                           edit::TurnMode::Orient)));
    const std::vector<std::string> names = {"rig:head_bind_jnt", "jaw", "lip"};
    REQUIRE_FALSE(edit::CheckFaceFxActor(session, "speaker.facefx", names, true).Fits());
    const std::vector<u8> before = wem::ReflectBytes(session.Document());

    // What the form commits: the actor repointed, and the fit reset, one step.
    u32 node = wem::kInvalidNode;
    for (u32 n = 0; n < tree.size(); ++n)
        if (tree.nodes[n].kind == wem::NodeKind::Wc3FaceFx)
            node = n;
    REQUIRE(node != wem::kInvalidNode);
    edit::NodeProps props = edit::CaptureNodeProps(tree, node);
    std::get<wem::Wc3FaceFxPayload>(props.payload).actor.path = "speaker_2.facefx";
    session.BeginGroup("Regenerate");
    REQUIRE(session.Commit(edit::SetNodeProps(tree, node, std::move(props))));
    REQUIRE(session.Commit(edit::ResetFaceFxFit(tree)));
    session.EndGroup();
    edit::NoteFaceFxRig(session, "speaker_2.facefx");
    CHECK(edit::CheckFaceFxActor(session, "speaker_2.facefx", names, true).Fits());

    REQUIRE(session.Undo());
    CHECK(wem::ReflectBytes(session.Document()) == before);
    CHECK_FALSE(edit::CheckFaceFxActor(session, "speaker.facefx", names, true).Fits());
}

TEST_CASE("Align to Actor orients the bound bones as the actor rests, and not the ones the game aims",
          "[facefx][bind]") {
    std::mt19937 random(47);
    edit::EditSession session = EnteredSpeaker(random);
    wem::NodeTree& tree = *session.Nodes();
    std::mt19937 shapes(53);
    const io::FaceFxArchive actor = MakeArchive({"rig:head_bind_jnt", "jaw", "lip"}, shapes);
    const std::vector<u8> before = wem::ReflectBytes(session.Document());
    const Matrix44f headWas = tree.bindFrame(NodeNamed(tree, "bone_head"));

    edit::FaceFxAlignment report;
    REQUIRE(session.Commit(edit::AlignToFaceFxActor(session, actor, &report)));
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
        const u32 n = NodeNamed(tree, i == 1 ? "jaw" : "lip");
        const io::FaceFxBindFrame rest = io::FaceFxRestInModel(actor.bones[i]);
        Matrix44f local = Matrix44f::identity();
        for (int r = 0; r < 3; ++r)
            for (int c = 0; c < 3; ++c)
                local.data[r][c] = static_cast<f32>(rest[static_cast<usize>(r * 3 + c)]);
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
    CHECK(edit::AlignToFaceFxActor(classic, actor, &refused).empty());
    REQUIRE(refused.refused != nullptr);
    CHECK(std::string(refused.refused) == "edit.node.orient_needs_hd");
}
