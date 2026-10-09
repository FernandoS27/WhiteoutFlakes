// The FaceFX actor reader (FACEFX_ACTOR_FORMAT.md) and what the optimize
// pass does with it (EDIT_MODE_OPTIMIZE_DESIGN.md §4.4).
//
// Warcraft III binds a model's bones to an actor's by name, and plays no
// facial animation at all once one of the actor's bones is missing from the
// model (`ProcessFacialAnimation`). That rule is this file's oracle: an actor
// read right names only bones the model shipped beside it has, and a model
// optimized right still has every one of them.

#include <catch2/catch_test_macros.hpp>

#include "io/facefx_actor.h"
#include "io/file_content_provider.h"
#include "io/mdx_model_adapter.h"
#include "io/storage/casc_registry.h"
#include "io/wem/wem_export.h"

#include <whiteout/models/mdx/parser.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/validate.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <vector>

using namespace whiteout::flakes;
using whiteout::flakes::io::FaceFxActor;
using whiteout::flakes::io::FaceFxActorPaths;
using whiteout::flakes::io::ReadFaceFxActor;
using whiteout::flakes::io::WarcraftFaceFxBoneName;
using whiteout::flakes::io::WarcraftFaceFxBones;
namespace fs = std::filesystem;
namespace wem = whiteout::models::wem;

namespace {

using Bytes = std::vector<u8>;

/// An archive written the way `FxArchive` writes one, as far as the reader goes.
struct ArchiveWriter {
    Bytes out;
    u32 nextObject = 0;

    template <class T>
    void raw(T value) {
        const auto* at = reinterpret_cast<const u8*>(&value);
        out.insert(out.end(), at, at + sizeof(T));
    }
    void text(const std::string& value) {
        raw(static_cast<u32>(value.size()));
        out.insert(out.end(), value.begin(), value.end());
    }
    void zeros(usize count) {
        out.insert(out.end(), count, u8{0});
    }
    /// The tail every tree node ends in: a count, its parent, the two children
    /// @p left and @p right write, and its balance.
    template <class Left, class Right>
    void links(u32 parent, Left&& left, Right&& right) {
        raw(u32{1});
        raw(parent);
        left();
        right();
        raw(u16{0});
    }
    void none() {
        raw(0xFFFFFFFFu);
    }
};

struct ArchiveOptions {
    u32 sdk = 2181;
    u32 format = 13;
    u16 listVersion = 7;
    u16 actorVersion = 5;
    char byteOrder = 'E';
    /// Names as one chain down the right instead of a balanced tree.
    bool chained = false;
};

/// `bones` as an actor named "Actor". Returns where the bone list ends.
Bytes MakeActor(const std::vector<std::string>& bones, const ArchiveOptions& options = {},
                usize* bodyEnd = nullptr) {
    ArchiveWriter w;
    w.out = {'F', 'A', 'C', static_cast<u8>(options.byteOrder)};
    w.raw(options.sdk);
    w.raw(options.format);
    w.text(std::string("Licensee\0", 9));
    w.text(std::string("Project\0", 8));
    w.raw(u32{1000});

    // The directory: three classes, two of them sharing a bin's tree.
    w.raw(u16{2});
    w.raw(u32{3});
    w.raw(u32{2});
    w.raw(u32{7});
    w.raw(u32{2});
    const u32 actorClass = w.nextObject++;
    w.raw(actorClass);
    w.text("FxActor");
    w.raw(options.actorVersion);
    w.links(
        0xFFFFFFFFu,
        [&] {
            w.raw(w.nextObject++);
            w.text("FxMasterBoneList");
            w.raw(options.listVersion);
            // Its parent is an object already read: an id and nothing after.
            w.links(actorClass, [&] { w.none(); }, [&] { w.none(); });
        },
        [&] { w.none(); });
    w.raw(u32{19});
    w.raw(u32{1});
    w.raw(w.nextObject++);
    w.text("FxName");
    w.raw(u16{1});
    w.links(0xFFFFFFFFu, [&] { w.none(); }, [&] { w.none(); });

    // The names: index 0 is the actor's, then one per bone.
    std::vector<std::string> names = {"Actor"};
    names.insert(names.end(), bones.begin(), bones.end());
    const u32 count = static_cast<u32>(names.size());
    const auto tree = [&](auto&& self, u32 low, u32 high, u32 parent, bool byIndex) -> void {
        if (low >= high) {
            w.none();
            return;
        }
        const u32 middle = options.chained ? low : low + (high - low) / 2;
        const u32 id = w.nextObject++;
        w.raw(id);
        if (byIndex) {
            w.raw(middle);
            w.text(names[middle]);
        } else {
            w.text(names[middle]);
            w.raw(middle);
        }
        w.links(
            parent, [&] { self(self, low, middle, id, byIndex); },
            [&] { self(self, middle + 1, high, id, byIndex); });
    };
    w.raw(count);
    tree(tree, 0, count, 0xFFFFFFFFu, true);
    w.raw(count);
    tree(tree, 0, count, 0xFFFFFFFFu, false);

    // The actor: its name, whether it is published, the bones.
    w.raw(u32{0});
    if (options.actorVersion >= 5)
        w.raw(u32{1});
    w.raw(static_cast<u32>(bones.size()));
    for (u32 b = 0; b < bones.size(); ++b) {
        if (options.listVersion >= 6)
            w.raw(b);
        w.raw(b + 1);
        w.zeros(40);
        w.zeros(40);
        if (options.listVersion < 7)
            w.zeros(4);
        w.raw(1.0f);
        const u32 links = b % 3;
        w.raw(links);
        w.zeros(44 * links);
    }
    if (bodyEnd)
        *bodyEnd = w.out.size();
    // The face graph and the rest, which the reader stops short of.
    w.zeros(64);
    return w.out;
}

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

std::string Lower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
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
/// folder: a file shipped beside it, or the game's own when one is installed
/// (a custom model that reuses a unit's actor names it by the unit's path).
/// @p named counts the models that name one at all.
std::vector<Pair> CorpusPairs(io::FileContentProvider& provider, usize& named) {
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
    named = 0;
    for (const fs::path& model : models) {
        const std::string actor = ActorPathOf(ReadAll(model));
        if (actor.empty())
            continue;
        ++named;
        provider.SetBasePath(model.parent_path());
        if (auto bound = WarcraftFaceFxBones(provider, actor))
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

/// Each named node with the name of the node above it.
std::map<std::string, std::string> ParentNames(const wem::Model& model) {
    std::map<std::string, std::string> out;
    for (const wem::Node& node : model.nodes.nodes)
        out[node.name] =
            node.parent < model.nodes.size() ? model.nodes.nodes[node.parent].name : std::string();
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
                if (influence.bone < model.nodes.size() &&
                    bones.count(model.nodes.nodes[influence.bone].name) != 0)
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

TEST_CASE("an actor's bones are read out of its archive", "[facefx]") {
    const std::vector<std::string> bones = {"jaw_bind_jnt", "rig:head_bind_jnt", "L_upr_lip_bind_jnt",
                                            "tongue_02_bind_jnt", "spine_04_bind_jnt"};
    for (const u16 listVersion : {u16{5}, u16{6}, u16{7}}) {
        for (const u16 actorVersion : {u16{4}, u16{5}}) {
            ArchiveOptions options;
            options.listVersion = listVersion;
            options.actorVersion = actorVersion;
            const auto actor = ReadFaceFxActor(MakeActor(bones, options));
            INFO("bone list " << listVersion << ", actor " << actorVersion);
            REQUIRE(actor.has_value());
            CHECK(actor->name == "Actor");
            CHECK(actor->bones == bones);
        }
    }
    const auto none = ReadFaceFxActor(MakeActor({}));
    REQUIRE(none.has_value());
    CHECK(none->bones.empty());
}

TEST_CASE("an archive the reader does not know is not read", "[facefx]") {
    const std::vector<std::string> bones = {"a", "b", "c", "d", "e", "f", "g"};
    usize bodyEnd = 0;
    const Bytes whole = MakeActor(bones, {}, &bodyEnd);
    REQUIRE(ReadFaceFxActor(whole).has_value());
    // Cut anywhere before the bone list ends, there is nothing to say -- and
    // nothing read past the end on the way to finding that out.
    for (usize size = 0; size < bodyEnd; ++size) {
        const Bytes cut(whole.begin(), whole.begin() + static_cast<std::ptrdiff_t>(size));
        INFO("cut at " << size);
        CHECK_FALSE(ReadFaceFxActor(cut).has_value());
    }
    const auto with = [&](auto&& change) {
        ArchiveOptions options;
        change(options);
        return ReadFaceFxActor(MakeActor(bones, options)).has_value();
    };
    CHECK_FALSE(with([](ArchiveOptions& o) { o.byteOrder = 'B'; }));
    CHECK_FALSE(with([](ArchiveOptions& o) { o.byteOrder = 'X'; }));
    CHECK_FALSE(with([](ArchiveOptions& o) { o.sdk = 1699; }));
    CHECK_FALSE(with([](ArchiveOptions& o) { o.format = 14; }));
    CHECK_FALSE(with([](ArchiveOptions& o) { o.format = 2; }));
    CHECK_FALSE(with([](ArchiveOptions& o) { o.listVersion = 4; }));
    CHECK_FALSE(with([](ArchiveOptions& o) { o.listVersion = 8; }));

    // A tree nested deeper than any balanced one is not the SDK's.
    std::vector<std::string> many;
    for (int i = 0; i < 100; ++i)
        many.push_back("bone_" + std::to_string(i));
    ArchiveOptions chained;
    chained.chained = true;
    CHECK_FALSE(ReadFaceFxActor(MakeActor(many, chained)).has_value());
    CHECK(ReadFaceFxActor(MakeActor(many)).has_value());
}

TEST_CASE("an actor bone is looked up by the name the game gives it", "[facefx]") {
    CHECK(WarcraftFaceFxBoneName("jaw_bind_jnt") == "jaw_bind_jnt");
    CHECK(WarcraftFaceFxBoneName("rig:face:jaw_bind_jnt") == "jaw_bind_jnt");
    CHECK(WarcraftFaceFxBoneName("head_bind_jnt") == "bone_head");
    CHECK(WarcraftFaceFxBoneName("rig:head_bind_jnt") == "bone_head");
    CHECK(WarcraftFaceFxBoneName("spine_04_bind_jnt") == "bone_chest");
    CHECK(WarcraftFaceFxBoneName("spine_01_bind_jnt") == "bone_turret");
    // Exact, as the game's table is.
    CHECK(WarcraftFaceFxBoneName("Head_Bind_Jnt") == "Head_Bind_Jnt");
    CHECK(WarcraftFaceFxBoneName("spine_02_bind_jnt") == "spine_02_bind_jnt");

    using Paths = std::vector<std::string>;
    CHECK(FaceFxActorPaths("Units/Human/Arthas/Arthas.facefx") ==
          Paths{"Units/Human/Arthas/Arthas.facefx", "Units/Human/Arthas/Arthas.facefx_ingame"});
    CHECK(FaceFxActorPaths("ArcLancer.FaceFX_InGame") ==
          Paths{"ArcLancer.facefx", "ArcLancer.facefx_ingame"});
    CHECK(FaceFxActorPaths("actor.bin") == Paths{"actor.bin"});
}

namespace {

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

/// root* ─ face ─┬─ bone_head ─ chin   (the actor binds bone_head; both weigh a quad)
///               ├─ lip                (bound, and holds nothing)
///               └─ cheek              (weighs a quad)
/// `*` keyed. The file alone leaves everything under the root inert.
whiteout::mdx::Model MakeSpeaker(const std::string& actorPath) {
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
        geoset.textureCoordinateSets.push_back(
            {Vector2f{0, 0}, Vector2f{1, 0}, Vector2f{1, 1}, Vector2f{0, 1}});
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

} // namespace

TEST_CASE("a conversion reads the model's actor and keeps what it binds", "[facefx]") {
    // The model stores the actor's source name; what ships is the published one.
    HeldFiles files;
    files.files["face/speaker.facefx_ingame"] = MakeActor({"rig:head_bind_jnt", "lip"});
    io::MdxModelAdapter adapter(MakeSpeaker("face/speaker.facefx"));
    io::WemExportOptions options;
    options.optimize = wem::OptimizeOptions{};
    options.optimize->mergeMeshes = false;

    const io::WemExportResult kept = io::ExportModelToWem(adapter, &files, options);
    REQUIRE(kept.ok());
    CHECK(files.asked ==
          std::vector<std::string>{"face/speaker.facefx", "face/speaker.facefx_ingame"});
    const wem::ModelOptimizeReport& said = kept.optimized->models[0];
    CHECK_FALSE(said.nodesKeptForActor);
    // `head_bind_jnt` is the game's name for the rig's `bone_head`.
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
    const io::WemExportResult closed = io::ExportModelToWem(adapter, &none, options);
    REQUIRE(closed.ok());
    CHECK(closed.optimized->models[0].nodesKeptForActor);
    CHECK(closed.optimized->nodesRemoved == 0);
    // The six bones, and the `FAFX` entry's own node.
    CHECK(closed.document->models[0].nodes.size() == 7);
    CHECK(io::DescribeOptimizeReport(*closed.optimized).find("FaceFX actor could not be read") !=
          std::string::npos);

    // It is there and is not an actor: the same.
    HeldFiles broken;
    broken.files["face/speaker.facefx"] = Bytes{'F', 'A', 'C', 'E', 1, 2, 3};
    const io::WemExportResult unread = io::ExportModelToWem(adapter, &broken, options);
    REQUIRE(unread.ok());
    CHECK(unread.optimized->models[0].nodesKeptForActor);
    CHECK(broken.asked == std::vector<std::string>{"face/speaker.facefx"});

    // A model that names no actor is the file's alone, as before.
    whiteout::mdx::Model silent = MakeSpeaker("");
    silent.faceEffects.clear();
    io::MdxModelAdapter plain(std::move(silent));
    const io::WemExportResult free = io::ExportModelToWem(plain, &none, options);
    REQUIRE(free.ok());
    CHECK_FALSE(free.optimized->models[0].nodesKeptForActor);
    // face, chin, lip and cheek: three fold into their parents and one holds nothing.
    CHECK(free.optimized->nodesRemoved == 4);
}

TEST_CASE("corpus actors bind only bones their models have", "[facefx][corpus]") {
    io::FileContentProvider provider;
    usize named = 0;
    const std::vector<Pair> pairs = CorpusPairs(provider, named);
    if (pairs.empty())
        SKIP("no .mdx whose actor can be opened under " + CorpusRoot().string());

    usize held = 0;
    usize bones = 0;
    std::vector<std::string> lacking;
    for (const Pair& pair : pairs) {
        whiteout::mdx::Parser parser;
        const whiteout::mdx::Model model = parser.parse(pair.model.string());
        const std::set<std::string> have = BoneNames(model);
        usize missing = 0;
        for (const std::string& bone : pair.bound)
            missing += have.count(bone) == 0 ? 1u : 0u;
        held += missing == 0 ? 1u : 0u;
        bones += pair.bound.size();
        if (missing != 0)
            lacking.push_back(pair.model.filename().string() + " lacks " + std::to_string(missing) +
                              " of " + std::to_string(pair.bound.size()) + " bone(s) of " +
                              pair.actorPath);
    }
    std::cout << "[facefx corpus] " << named << " model(s) name an actor, " << pairs.size()
              << " with one that opens, " << bones << " bound bone(s); every bone found in " << held
              << "\n";
    for (const std::string& line : lacking)
        std::cout << "  " << line << "\n";
    // A model made for its actor has every bone of it: the game plays nothing
    // otherwise. One that borrows a unit's actor may not, and is listed.
    CHECK(held > 0);
}

TEST_CASE("optimizing a model keeps what its actor binds", "[facefx][corpus]") {
    io::FileContentProvider provider;
    usize named = 0;
    const std::vector<Pair> pairs = CorpusPairs(provider, named);
    if (pairs.empty())
        SKIP("no .mdx whose actor can be opened under " + CorpusRoot().string());

    usize boundTotal = 0;
    usize lostUnguarded = 0;
    usize modelsBroken = 0;
    usize nodesBefore = 0, nodesGuarded = 0, nodesUnguarded = 0;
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

        // What the pass did before it knew of actors: told the actor binds
        // nothing, it removes whatever the file alone leaves inert.
        io::WemExportOptions blind;
        blind.optimize = wem::OptimizeOptions{};
        blind.optimize->boundBones = [](const wem::Document&, u32) {
            return std::optional<std::vector<std::string>>(std::vector<std::string>{});
        };
        const io::WemExportResult unguarded = io::ExportModelToWem(adapter, &provider, blind);
        REQUIRE(unguarded.ok());
        const std::map<std::string, std::string> left = ParentNames(unguarded.document->models[0]);
        usize lost = 0;
        for (const std::string& bone : names)
            lost += left.count(bone) == 0 ? 1u : 0u;
        lostUnguarded += lost;
        modelsBroken += lost != 0 ? 1u : 0u;

        // With no provider nobody can say what the actor binds: nothing goes.
        io::WemExportOptions options;
        options.optimize = wem::OptimizeOptions{};
        const io::WemExportResult closed = io::ExportModelToWem(adapter, nullptr, options);
        REQUIRE(closed.ok());
        CHECK(closed.optimized->models[0].nodesKeptForActor);
        CHECK(closed.document->models[0].nodes.size() == source.nodes.size());

        // With one, the actor is read and exactly what it binds is kept.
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
        nodesBefore += source.nodes.size();
        nodesGuarded += kept.nodes.size();
        nodesUnguarded += unguarded.document->models[0].nodes.size();
    }
    std::cout << "[facefx optimize] " << pairs.size() << " model(s), " << boundTotal
              << " bound bone(s); nodes " << nodesBefore << " -> " << nodesGuarded
              << " keeping them (" << nodesUnguarded << " when blind, which lost " << lostUnguarded
              << " bound bone(s) and with them the lip sync of " << modelsBroken << " model(s))\n";
    // The reason for all of it: without the rule the pass does break these.
    CHECK(lostUnguarded > 0);
}

TEST_CASE("the game's own actors bind only bones its models have", "[facefx][corpus][casc]") {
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

    // The reader, on every actor the game ships: each is one it loads.
    usize actorsRead = 0;
    std::vector<std::string> refused;
    for (const std::string& path : actorFiles) {
        const auto bytes = provider.ReadFile(path);
        if (bytes && ReadFaceFxActor(*bytes))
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
        // game opens it: a Definitive model's rig is not a Reforged one's, and
        // neither is its actor.
        const bool definitive = Lower(path).find("_de.w3mod:") != std::string::npos;
        const std::string cached = (definitive ? "de:" : "hd:") + Lower(actor);
        auto found = actors.find(cached);
        if (found == actors.end()) {
            provider.SetArtTier(definitive ? Wc3ArtTier::Definitive : Wc3ArtTier::Reforged);
            found = actors.emplace(cached, WarcraftFaceFxBones(provider, actor)).first;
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
    std::cout << "[facefx casc] " << actorFiles.size() << " actor file(s), " << actorsRead
              << " read; " << models.size() << " .mdx, " << named << " name an actor, " << read
              << " with one that opens, " << unread << " with none; " << held << " hold every bone\n";
    for (const std::string& path : refused)
        std::cout << "  not read: " << path << "\n";
    for (const std::string& line : failing)
        std::cout << "  " << line << "\n";
    CHECK(refused.empty());
    CHECK(read > 0);
}
