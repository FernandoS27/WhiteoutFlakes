// ============================================================================
// G4 — "no clip is detached", through the RENDERER's evaluation of the export
// (EDIT_MODE_TPOSE_DESIGN.md §5.4; EDIT_MODE_TPOSE_PLAN.md §11).
//
// `rebind_test [exact]` already holds the pose at every key and every midpoint,
// but it holds it through a sampler the test states itself, over the document
// in memory. This is the other witness, and the one the claim is actually
// about: export the model before and after a re-bind, read both files back the
// way the viewer reads a `.mdx`, and step the whole animation a MILLISECOND at
// a time through `MdxHierarchy` — the renderer's own evaluator, the one that
// decides what a person sees.
//
// A bone's frame is compared by what it CARRIES: three points rigidly attached
// to it, moved across by the same `B(b)` the re-bind moved the mesh with. A
// frame that agreed on its origin and disagreed on its axes would pass a
// position check and still be wrong.
//
// And the two file-level halves of the claim, which are what "detached" would
// actually look like: the sequence table is unchanged — count, names and
// intervals — and no track lost a key.
// ============================================================================

#include "io/mdx_animation.h"

#include <whiteout/models/mdx/structures.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/rigging/detect.h>
#include <whiteout/models/wem/rigging/rebind.h>
#include <whiteout/models/wem/rigging/tpose.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
namespace fs = std::filesystem;

namespace {

fs::path MdlRoot() {
    if (const char* v = std::getenv("WDX_TEST_WC3_CORPUS"); v && *v)
        return fs::path(v);
    return fs::path("C:/Projects/WhiteoutLib/Corpus/MDL");
}

std::string Utf8(const fs::path& path) {
    const std::u8string text = path.generic_u8string();
    return std::string(text.begin(), text.end());
}

std::optional<wem::Document> ImportMdx(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return std::nullopt;
    const std::vector<u8> bytes((std::istreambuf_iterator<char>(file)),
                                std::istreambuf_iterator<char>());
    if (bytes.empty())
        return std::nullopt;
    const wem::MdxConverter converter;
    wem::Result<wem::Document> imported = converter.importFromBytes(std::span<const u8>(bytes));
    if (!imported.ok() || imported.value->models.empty())
        return std::nullopt;
    return std::move(*imported.value);
}

mdx::Model Export(const wem::Document& document) {
    wem::MdxConverter converter;
    wem::Result<mdx::Model> result = converter.toMdx(document, document.defaultProfile);
    REQUIRE(result.ok());
    return std::move(*result.value);
}

Vector3f Turn(const Quaternion& q, const Vector3f& v) {
    const Vector3f u{q.x, q.y, q.z};
    const Vector3f t = ::whiteout::cross(u, v) * 2.0f;
    return v + t * q.w + ::whiteout::cross(u, t);
}

Vector3f Apply(const Matrix44f& m, const Vector3f& p) {
    return Vector3f{p.x * m.data[0][0] + p.y * m.data[1][0] + p.z * m.data[2][0] + m.data[3][0],
                    p.x * m.data[0][1] + p.y * m.data[1][1] + p.z * m.data[2][1] + m.data[3][1],
                    p.x * m.data[0][2] + p.y * m.data[1][2] + p.z * m.data[2][2] + m.data[3][2]};
}

f32 ModelSize(const wem::Model& model) {
    Vector3f low{1e30f, 1e30f, 1e30f}, high{-1e30f, -1e30f, -1e30f};
    bool any = false;
    for (const wem::Mesh& mesh : model.meshes)
        for (const Vector3f& p : mesh.attributes.get<Vector3f>(wem::geom::names::kPosition,
                                                               wem::geom::Domain::Vertex)) {
            low = Vector3f{std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
            high = Vector3f{std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
            any = true;
        }
    if (!any)
        return 1.0f;
    const Vector3f span = high - low;
    return std::max(1.0f, std::max(span.x, std::max(span.y, span.z)));
}

bool Billboarded(const wem::Node& node) {
    return hasFlag(node.flags, wem::NodeFlags::Billboarded) ||
           hasFlag(node.flags, wem::NodeFlags::BillboardLockX) ||
           hasFlag(node.flags, wem::NodeFlags::BillboardLockY) ||
           hasFlag(node.flags, wem::NodeFlags::BillboardLockZ);
}

/// Every key time a node's three tracks hold, by `objectId`, so two files can
/// be asked the same question without either one's node order mattering.
std::map<int, std::vector<u32>> TrackTimes(const io::MdxHierarchy& hierarchy) {
    std::map<int, std::vector<u32>> out;
    for (const io::HierarchyNode& node : hierarchy.Nodes()) {
        std::vector<u32>& times = out[node.objectId];
        for (const mdx::Track<Vector3f>* track : {node.translation, node.scaling})
            if (track != nullptr && track->isUsed)
                times.insert(times.end(), track->timestamps.begin(), track->timestamps.end());
        if (node.rotation != nullptr && node.rotation->isUsed)
            times.insert(times.end(), node.rotation->timestamps.begin(),
                         node.rotation->timestamps.end());
        std::sort(times.begin(), times.end());
        times.erase(std::unique(times.begin(), times.end()), times.end());
    }
    return out;
}

} // namespace

namespace {

/// The rules these cases solve under: a strict T, band off. They test the
/// mechanics on rigs already in HD's pose, which the default canon (R§2)
/// would leave alone.
wem::TPoseRules Tee() {
    wem::TPoseRules rules;
    rules.canon = wem::TPoseCanon::StrictT();
    return rules;
}

} // namespace

TEST_CASE("a re-bind leaves the rendered animation where it was", "[tpose][render][g4]") {
    // Two rigs rather than one: the Footman is the model every other gate in
    // this phase is quoted on, and the Huntress is the one whose limbs the
    // solver turns furthest.
    const char* models[] = {"human/footman/footman.mdx", "nightelf/huntress/huntress.mdx"};
    u32 measured = 0;
    for (const char* name : models) {
        const fs::path path = MdlRoot() / "war3.w3mod/_hd.w3mod/units" / name;
        std::optional<wem::Document> before = ImportMdx(path);
        if (!before) {
            WARN("no model at " << Utf8(path));
            continue;
        }
        wem::EnsureRig(before->models.front());
        const wem::TPoseResult solved = wem::SolveTPose(*before, 0, Tee());
        if (solved.empty()) {
            WARN("no limb solved on " << name);
            continue;
        }
        const std::vector<wem::Transform> rest = wem::TPoseRest(before->models.front(), solved);
        wem::Document after = *before;
        const wem::RebindResult result = wem::Rebind(after, 0, rest);
        REQUIRE(result.ok);
        REQUIRE(result.nodesMoved > 0);

        const mdx::Model wasFile = Export(*before);
        const mdx::Model nowFile = Export(after);

        // No window moves. This is what "detached" would look like on the wire,
        // and it is checked on the FILES rather than on the documents, because
        // the export's "first claim wins" is where a detach does its damage.
        REQUIRE(wasFile.sequences.size() == nowFile.sequences.size());
        REQUIRE_FALSE(wasFile.sequences.empty());
        for (std::size_t s = 0; s < wasFile.sequences.size(); ++s) {
            CAPTURE(s);
            CHECK(wasFile.sequences[s].name == nowFile.sequences[s].name);
            CHECK(wasFile.sequences[s].intervalStart == nowFile.sequences[s].intervalStart);
            CHECK(wasFile.sequences[s].intervalEnd == nowFile.sequences[s].intervalEnd);
        }

        io::MdxHierarchy was;
        io::MdxHierarchy now;
        was.Build(wasFile);
        now.Build(nowFile);

        // And no key is lost: every time a node was keyed at, it is still keyed
        // at. A re-bind writes new VALUES at unchanged times and adds constant
        // keys to nodes that had none, so this may only ever grow.
        const std::map<int, std::vector<u32>> hadTimes = TrackTimes(was);
        const std::map<int, std::vector<u32>> hasTimes = TrackTimes(now);
        u32 keptKeys = 0;
        for (const auto& [id, times] : hadTimes) {
            const auto found = hasTimes.find(id);
            REQUIRE(found != hasTimes.end());
            for (const u32 at : times) {
                CHECK(std::binary_search(found->second.begin(), found->second.end(), at));
                ++keptKeys;
            }
        }
        CHECK(keptKeys > 100);

        const wem::NodeTree& tree = before->models.front().nodes;
        const std::vector<u32> wasIds =
            wem::MdxExportMapOf(*before, 0, before->defaultProfile).nodeObjectId;
        const std::vector<u32> nowIds =
            wem::MdxExportMapOf(after, 0, after.defaultProfile).nodeObjectId;
        REQUIRE(wasIds.size() == tree.size());
        REQUIRE(nowIds.size() == tree.size());
        const f32 size = ModelSize(before->models.front());

        f32 worst = 0;
        u64 sampled = 0;
        u32 skipped = 0;
        std::vector<Matrix44f> bonesA, allA, bonesB, allB;
        for (const mdx::Sequence& sequence : wasFile.sequences) {
            const i32 start = static_cast<i32>(sequence.intervalStart);
            const i32 end = static_cast<i32>(sequence.intervalEnd);
            for (i32 ms = start; ms <= end; ++ms) {
                was.Evaluate(ms, start, end, wasFile.globalSequences, bonesA, allA, nullptr, ms);
                now.Evaluate(ms, start, end, nowFile.globalSequences, bonesB, allB, nullptr, ms);
                for (u32 n = 0; n < tree.size(); ++n) {
                    if (wasIds[n] == wem::kInvalidIndex || nowIds[n] == wem::kInvalidIndex ||
                        Billboarded(tree.nodes[n])) {
                        ++skipped;
                        continue;
                    }
                    const i32 a = was.ObjectIdToNodeIndex(static_cast<i32>(wasIds[n]));
                    const i32 b = now.ObjectIdToNodeIndex(static_cast<i32>(nowIds[n]));
                    if (a < 0 || b < 0 || static_cast<std::size_t>(a) >= allA.size() ||
                        static_cast<std::size_t>(b) >= allB.size()) {
                        ++skipped;
                        continue;
                    }
                    const Vector3f from = tree.nodes[n].pivot;
                    for (const Vector3f probe :
                         {Vector3f{0, 0, 0}, Vector3f{7, -3, 2}, Vector3f{-4, 9, -6}}) {
                        const Vector3f v = from + probe;
                        // The same rigid `B(b)` the mesh went across by.
                        const Vector3f moved =
                            Turn(rest[n].rotation, v - from) + rest[n].translation;
                        const f32 off =
                            (Apply(allB[static_cast<std::size_t>(b)], moved) -
                             Apply(allA[static_cast<std::size_t>(a)], v))
                                .length() /
                            size;
                        worst = std::max(worst, off);
                        ++sampled;
                    }
                }
            }
        }
        std::printf("[g4] %-30s %llu points over %zu sequences at 1 ms, %u skipped; "
                    "worst %.3e of the model\n",
                    name, static_cast<unsigned long long>(sampled), wasFile.sequences.size(),
                    skipped, static_cast<double>(worst));
        ++measured;
        REQUIRE(sampled > 100000);
        // D§5.3's bound for these models is 1.11% and 0.74% of model size, and
        // that is the BLEND's cost on a vertex, not a bone's. A bone carries
        // its points exactly, so what is left here is float32 down a 54-node
        // chain and the export's own round trip. Measured: 5.2e-07 on the
        // Footman over 71 million points, 3.9e-07 on the Huntress over 90
        // million. The bound is twenty times that, which still leaves the
        // reversed conjugation (34% of the model) nowhere to hide.
        CHECK(worst < 1e-5f);
    }
    if (measured == 0)
        WARN("no HD corpus: the rendered claim was not gated");
}
