// ============================================================================
// A2 — `DetectRig` on the corpus (EDIT_MODE_AUTO_IK_DESIGN.md §11's A2 row;
// EDIT_MODE_AUTO_IK_PLAN.md §4.3), through the real converters.
//
// Every `.mdx` under Corpus/MDL (portraits left out), and a slice of
// Corpus/WoW's creatures: the rows of the design's gate, each against what the
// names or the file say the rig is.
//
//   - Official HD hands: the chain above is `upr_arm` + `lwr_arm`, >= 95%.
//   - Name coverage, per family, at least what `namechain.py`'s first cut found.
//   - One End and one Lower to a limb's line (official HD).
//   - Every leg with a `leg_03` above its foot is found three-joint.
//   - A pelvis and a turret on one point are one Body figure.
//   - Every face-rig root rides a head (or the neck where there is none).
//   - Every rider's Body rides its mount.
//   - `knightnorider.mdx`: one figure, and no Body rides anything.
//   - WoW: knees, hips and feet from the attachment ids.
//   - EnsureRig on the HD Footman and the HD Knight: under 50 ms each.
//
// Skips with a warning when the corpus is not there, as anim_key_test's Footman
// case does. `WDX_TEST_WC3_CORPUS` and `WDX_TEST_WOW_CORPUS` point elsewhere;
// `WDX_RIG_WOW_LIMIT` caps the WoW slice (400 by default).
// ============================================================================

#include "edit/anim_edits.h"
#include "edit/anim_sample.h"

#include <whiteout/models/mdx/structures.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/retarget.h>
#include <whiteout/models/wem/rigging/detect.h>
#include <whiteout/models/wem/rigging/record.h>

#if WDX_ENABLE_M2
#include "io/file_content_provider.h"
#include "io/m2/m2_model_adapter.h"
#include "whiteout/flakes/content_ref.h"
#endif

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
namespace fs = std::filesystem;

namespace {

using Role = wem::RigRole;

fs::path MdlRoot() {
    if (const char* v = std::getenv("WDX_TEST_WC3_CORPUS"); v && *v)
        return fs::path(v);
    return fs::path("C:/Projects/WhiteoutLib/Corpus/MDL");
}

/// @p path as UTF-8. `path::string()` goes through the ANSI code page here and
/// throws on a name it cannot hold, which the corpus has.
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

std::string Lower(std::string s) {
    for (char& c : s)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool Has(const std::string& text, const char* part) {
    return text.find(part) != std::string::npos;
}

std::vector<fs::path> Files(const fs::path& root, const char* extension) {
    std::vector<fs::path> out;
    std::error_code ec;
    if (!fs::is_directory(root, ec))
        return out;
    for (fs::recursive_directory_iterator it(root, ec), end; it != end; it.increment(ec)) {
        if (ec)
            break;
        if (!it->is_regular_file(ec))
            continue;
        if (Lower(Utf8(it->path().extension())) == extension)
            out.push_back(it->path());
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::optional<wem::Document> ImportMdx(const fs::path& path) {
    const std::vector<u8> bytes = ReadFile(path);
    if (bytes.empty())
        return std::nullopt;
    const wem::MdxConverter converter;
    wem::Result<wem::Document> imported = converter.importFromBytes(std::span<const u8>(bytes));
    if (!imported.ok() || imported.value->models.empty())
        return std::nullopt;
    return std::move(*imported.value);
}

/// A tree read by name and by record, for the rows below.
struct View {
    const wem::NodeTree& tree;
    std::vector<std::string> names;

    explicit View(const wem::NodeTree& t) : tree(t) {
        for (const wem::Node& node : tree.nodes)
            names.push_back(Lower(node.name));
    }
    u32 Parent(u32 n) const {
        const u32 p = tree.nodes[n].parent;
        return p < tree.size() && p != n ? p : wem::kInvalidNode;
    }
    bool Joint(u32 n) const {
        return tree.nodes[n].kind == wem::NodeKind::Bone || tree.nodes[n].kind == wem::NodeKind::Helper;
    }
    const wem::NodeRig& Rig(u32 n) const {
        return tree.nodes[n].rig;
    }
    /// The first ancestor of @p n whose record has @p role.
    u32 Up(u32 n, Role role) const {
        for (u32 at = Parent(n); at != wem::kInvalidNode; at = Parent(at))
            if (Rig(at).role == role)
                return at;
        return wem::kInvalidNode;
    }
    /// The first ancestor of @p n named with @p part and not a twist bone.
    u32 UpNamed(u32 n, const char* part) const {
        for (u32 at = Parent(n); at != wem::kInvalidNode; at = Parent(at))
            if (Has(names[at], part) && !Has(names[at], "twist"))
                return at;
        return wem::kInvalidNode;
    }
    /// A figure's top: a root, or a child of the stage HD hangs its figures
    /// from (`root_bind_jnt`), a root the record gives no role.
    bool Top(u32 n) const {
        const u32 p = Parent(n);
        return Joint(n) && (p == wem::kInvalidNode ||
                            (Parent(p) == wem::kInvalidNode && Rig(p).role == Role::None));
    }
    u32 Named(const char* name) const {
        for (u32 n = 0; n < tree.size(); ++n)
            if (names[n] == name)
                return n;
        return wem::kInvalidNode;
    }
    f32 Size() const {
        Vector3f low{std::numeric_limits<f32>::max(), std::numeric_limits<f32>::max(),
                     std::numeric_limits<f32>::max()};
        Vector3f high{-low.x, -low.y, -low.z};
        for (u32 n = 0; n < tree.size(); ++n) {
            if (!Joint(n))
                continue;
            const Vector3f p = tree.nodes[n].pivot;
            low = Vector3f{std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
            high = Vector3f{std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
        }
        const Vector3f e = high - low;
        return std::max({e.x, e.y, e.z, 1e-3f});
    }
};

enum Family : u32 { kHdOfficial, kHdCustom, kSdOfficial, kOtherCustom, kFamilies };
constexpr const char* kFamilyNames[] = {"official HD", "HD-named custom", "SD official",
                                        "other custom"};
/// `namechain.py`'s first cut: the named hands and feet it found a chain for,
/// one to a line. Counted as it first was, a helper hung under a hand and
/// named for it (SD's `Geo_HandL`) was a second hand: {2198, 327, 82, 199}.
constexpr u32 kFirstCut[] = {2110, 317, 68, 170};

struct Row {
    u32 of = 0;
    u32 good = 0;
    std::vector<std::string> misses;

    void Count(bool ok, const std::string& what) {
        ++of;
        if (ok)
            ++good;
        else if (misses.size() < 6)
            misses.push_back(what);
    }
    std::string Report(const char* title) const {
        std::string out = std::string(title) + ": " + std::to_string(good) + "/" + std::to_string(of);
        for (const std::string& miss : misses)
            out += "\n    " + miss;
        return out;
    }
};

struct Tally {
    u32 models = 0;
    Row hdHands;
    Row coverage[kFamilies];
    Row threeJoint;
    Row lines[kFamilies];
    Row pelvisTurret;
    Row faces;
    Row riders;
};

const Tally& MdxTally() {
    static const Tally tally = [] {
        Tally t;
        for (const fs::path& path : Files(MdlRoot(), ".mdx")) {
            const std::string file = Lower(Utf8(path.filename()));
            if (Has(file, "portrait"))
                continue;
            std::optional<wem::Document> document = ImportMdx(path);
            if (!document)
                continue;
            wem::Model& model = document->models[0];
            wem::DetectRig(model, {});
            ++t.models;
            const View v(model.nodes);
            const std::string where = Utf8(path.filename());
            const bool official = Has(Lower(Utf8(path)), "war3.w3mod");
            bool hd = false;
            for (const std::string& name : v.names)
                hd = hd || (name.size() > 9 && name.compare(name.size() - 9, 9, "_bind_jnt") == 0);
            const Family family = hd ? (official ? kHdOfficial : kHdCustom)
                                     : (official ? kSdOfficial : kOtherCustom);

            for (u32 n = 0; n < v.tree.size(); ++n) {
                if (!v.Joint(n))
                    continue;
                const wem::NodeRig& rig = v.Rig(n);
                const std::string& name = v.names[n];
                // Official HD hands: the chain the names say, found.
                if (family == kHdOfficial && rig.role == Role::End && rig.limb == wem::RigLimb::Arm &&
                    Has(name, "hand") && name.rfind("mount_", 0) != 0) {
                    const u32 lwr = v.UpNamed(n, "lwr_arm");
                    const u32 upr = lwr == wem::kInvalidNode ? wem::kInvalidNode : v.UpNamed(lwr, "upr_arm");
                    if (upr != wem::kInvalidNode)
                        t.hdHands.Count(v.Up(n, Role::Lower) == lwr && v.Up(n, Role::Upper) == upr,
                                        where + " " + v.tree.nodes[n].name);
                }
                // Coverage: a named, sided End whose Lower and Upper names found.
                if (rig.role == Role::End && rig.source == wem::RigSource::Name &&
                    rig.side != wem::RigSide::Centre) {
                    const u32 lower = v.Up(n, Role::Lower);
                    const u32 upper = lower == wem::kInvalidNode ? wem::kInvalidNode : v.Up(lower, Role::Upper);
                    t.coverage[family].Count(lower != wem::kInvalidNode && upper != wem::kInvalidNode &&
                                                 v.Rig(lower).source == wem::RigSource::Name &&
                                                 v.Rig(upper).source == wem::RigSource::Name,
                                             where + " " + v.tree.nodes[n].name);
                }
                // One End and one Lower to a line: nothing above an End, up to
                // where the limb starts, is another End, and at most one joint
                // there is a Lower.
                if (rig.role == Role::End) {
                    u32 ends = 0;
                    u32 lowers = 0;
                    for (u32 up = v.Parent(n); up != wem::kInvalidNode; up = v.Parent(up)) {
                        const Role role = v.Rig(up).role;
                        if (role == Role::Upper || role == Role::Clavicle || role == Role::Body ||
                            role == Role::Spine || role == Role::Neck || role == Role::Head)
                            break;
                        ends += role == Role::End ? 1u : 0u;
                        lowers += role == Role::Lower ? 1u : 0u;
                    }
                    t.lines[family].Count(ends == 0 && lowers <= 1, where + " " + v.tree.nodes[n].name);
                }
                // Three-joint legs: a `leg_03` above the foot is its Hock.
                if (family == kHdOfficial && rig.role == Role::End) {
                    const u32 hock = v.UpNamed(n, "leg_03");
                    if (hock != wem::kInvalidNode && v.Up(n, Role::Upper) != wem::kInvalidNode)
                        t.threeJoint.Count(v.Rig(hock).role == Role::Hock, where + " " + v.tree.nodes[n].name);
                }
            }

            // The pelvis and the turret on one point: one Body figure.
            const u32 pelvis = v.Named("pelvis_bind_jnt");
            const u32 turret = v.Named("bone_turret");
            if (pelvis != wem::kInvalidNode && turret != wem::kInvalidNode &&
                v.Parent(pelvis) == v.Parent(turret) && v.Top(pelvis) &&
                (v.tree.nodes[pelvis].pivot - v.tree.nodes[turret].pivot).length() <= 0.01f * v.Size())
                t.pelvisTurret.Count(v.Rig(pelvis).role == Role::Body && v.Rig(turret).role == Role::Body &&
                                         v.Rig(pelvis).ridesWith == v.Rig(turret).ridesWith,
                                     where);

            if (family != kHdOfficial)
                continue;
            // Face-rig roots ride a head, or the neck where there is none, or
            // the body of a creature with neither. A wisp, a face and nothing
            // else, has nothing to ride and is not counted.
            for (const char* face : {"hd_anim_bind_jnt", "mount_hd_anim_bind_jnt"}) {
                const u32 root = v.Named(face);
                if (root == wem::kInvalidNode || !v.Top(root))
                    continue;
                bool anything = false;
                for (u32 n = 0; n < v.tree.size(); ++n) {
                    const Role role = v.Rig(n).role;
                    anything = anything || (role == Role::Head || role == Role::Neck || role == Role::Spine ||
                                            role == Role::Body);
                }
                if (!anything)
                    continue;
                const u32 host = v.Rig(root).ridesWith;
                const Role role = host < v.tree.size() ? v.Rig(host).role : Role::None;
                t.faces.Count(role == Role::Head || role == Role::Neck || role == Role::Spine ||
                                  role == Role::Body,
                              where + " " + face);
            }
            // A rider's Body rides its mount: a figure whose top is `mount_`
            // named. A stray `mount_bone_chest` inside an unprefixed body (the
            // packhorse, the dryads) is no mount.
            bool mount = false;
            for (u32 n = 0; n < v.tree.size(); ++n)
                mount = mount || (v.Top(n) && v.names[n].rfind("mount_", 0) == 0 &&
                                  (v.Rig(n).role == Role::Body || v.Rig(n).role == Role::Spine));
            std::vector<u32> riders;
            for (u32 n = 0; n < v.tree.size(); ++n)
                if (v.Top(n) && v.Rig(n).role == Role::Body && v.names[n].rfind("mount_", 0) != 0)
                    riders.push_back(n);
            if (mount && !riders.empty()) {
                bool all = true;
                for (const u32 rider : riders) {
                    const u32 host = v.Rig(rider).ridesWith;
                    all = all && host < v.tree.size() && v.names[host].rfind("mount_", 0) == 0;
                }
                t.riders.Count(all, where);
            }
        }
        return t;
    }();
    return tally;
}

bool HaveMdl() {
    std::error_code ec;
    return fs::is_directory(MdlRoot() / "war3.w3mod", ec);
}

} // namespace

TEST_CASE("rig detection on the MDX corpus matches what the names say", "[rig][corpus]") {
    if (!HaveMdl()) {
        WARN("no corpus at " << Utf8(MdlRoot()));
        return;
    }
    const Tally& t = MdxTally();
    INFO("models " << t.models);
    INFO(t.hdHands.Report("official HD hands on upr_arm + lwr_arm"));
    // One message for the rows kept per family: an INFO inside a loop ends
    // with its iteration and would say nothing at the checks below.
    std::string families;
    for (u32 f = 0; f < kFamilies; ++f)
        families += t.coverage[f].Report(kFamilyNames[f]) + "\n" +
                    t.lines[f].Report((std::string("one End and one Lower to a line, ") + kFamilyNames[f]).c_str()) +
                    "\n";
    INFO(families);
    INFO(t.threeJoint.Report("three-joint legs"));
    INFO(t.pelvisTurret.Report("pelvis + turret one Body"));
    INFO(t.faces.Report("face roots ride a head"));
    INFO(t.riders.Report("riders ride their mount"));
    CHECK(t.models > 3000u);

    REQUIRE(t.hdHands.of > 0u);
    CHECK(t.hdHands.good * 100u >= t.hdHands.of * 95u);
    for (u32 f = 0; f < kFamilies; ++f) {
        CAPTURE(kFamilyNames[f]);
        CHECK(t.coverage[f].good >= kFirstCut[f]);
    }
    CHECK(t.threeJoint.of > 0u);
    CHECK(t.threeJoint.good == t.threeJoint.of);
    CHECK(t.lines[kHdOfficial].of > 0u);
    CHECK(t.lines[kHdOfficial].good == t.lines[kHdOfficial].of);
    CHECK(t.pelvisTurret.of > 0u);
    CHECK(t.pelvisTurret.good == t.pelvisTurret.of);
    CHECK(t.faces.of > 0u);
    CHECK(t.faces.good == t.faces.of);
    CHECK(t.riders.of > 0u);
    CHECK(t.riders.good == t.riders.of);
    // The counts, for the record.
    WARN("official HD hands " << t.hdHands.good << "/" << t.hdHands.of << "; coverage "
                               << t.coverage[0].good << "/" << t.coverage[0].of << ", "
                               << t.coverage[1].good << "/" << t.coverage[1].of << ", "
                               << t.coverage[2].good << "/" << t.coverage[2].of << ", "
                               << t.coverage[3].good << "/" << t.coverage[3].of << "; three-joint "
                               << t.threeJoint.of << "; pelvis+turret " << t.pelvisTurret.of
                               << "; faces " << t.faces.of << "; riders " << t.riders.of << "; lines "
                               << t.lines[0].good << "/" << t.lines[0].of << ", " << t.lines[1].good << "/"
                               << t.lines[1].of << ", " << t.lines[2].good << "/" << t.lines[2].of << ", "
                               << t.lines[3].good << "/" << t.lines[3].of);
}

// Not a gate: prints what detection makes of the one `.mdx` WDX_RIG_DUMP names,
// node by node, for reading a row's misses. Hidden; run it by its tag.
TEST_CASE("dump one model's detected rig", "[.rig-dump]") {
    const char* file = std::getenv("WDX_RIG_DUMP");
    if (!file || !*file)
        return;
    std::optional<wem::Document> document = ImportMdx(fs::path(file));
    REQUIRE(document);
    wem::Model& model = document->models[0];
    wem::DetectRig(model, {});
    const View v(model.nodes);
    for (u32 n = 0; n < v.tree.size(); ++n) {
        if (!v.Joint(n))
            continue;
        const wem::NodeRig& rig = v.Rig(n);
        const Vector3f p = v.tree.nodes[n].pivot;
        const u32 parent = v.Parent(n);
        std::printf("%4u %-34s parent %-26s %-9s %-6s %-5s %-10s rides %-22s (%.1f %.1f %.1f)\n", n,
                    v.tree.nodes[n].name.c_str(),
                    parent == wem::kInvalidNode ? "-" : v.tree.nodes[parent].name.c_str(),
                    wem::ToString(rig.role), wem::ToString(rig.side),
                    wem::ToString(rig.limb), wem::ToString(rig.source),
                    rig.ridesWith < v.tree.size() ? v.tree.nodes[rig.ridesWith].name.c_str() : "-", p.x, p.y,
                    p.z);
    }
}

TEST_CASE("the Knight without a rider is one figure and no Body rides", "[rig][corpus]") {
    const fs::path path = MdlRoot() / "war3.w3mod/_hd.w3mod/units/human/knightnorider/knightnorider.mdx";
    std::optional<wem::Document> document = ImportMdx(path);
    if (!document) {
        WARN("no knightnorider at " << Utf8(path));
        return;
    }
    wem::Model& model = document->models[0];
    wem::DetectRig(model, {});
    const View v(model.nodes);
    u32 bodies = 0;
    for (u32 n = 0; n < v.tree.size(); ++n) {
        if (!v.Joint(n) || v.Parent(n) != wem::kInvalidNode || v.Rig(n).role != Role::Body)
            continue;
        ++bodies;
        CAPTURE(v.tree.nodes[n].name);
        CHECK(v.Rig(n).ridesWith == wem::kInvalidNode);
    }
    CHECK(bodies >= 1u);
}

TEST_CASE("EnsureRig on the HD Footman and the HD Knight takes under 50 ms", "[rig][corpus]") {
    for (const char* file : {"war3.w3mod/_hd.w3mod/units/human/footman/footman.mdx",
                             "war3.w3mod/_hd.w3mod/units/human/knight/knight.mdx"}) {
        std::optional<wem::Document> document = ImportMdx(MdlRoot() / file);
        if (!document) {
            WARN("no " << file);
            continue;
        }
        CAPTURE(file);
        // The editor's own call, clips and all (the plan's P3, P4).
        wem::RigDetectOptions options;
        options.poses = edit::RigPosesOf(*document, 0);
        const auto start = std::chrono::steady_clock::now();
        REQUIRE(wem::EnsureRig(document->models[0], options));
        const f64 ms =
            std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - start).count();
        WARN(file << ": EnsureRig " << ms << " ms");
#ifdef NDEBUG
        CHECK(ms < 50.0);
#endif
    }
}

#if WDX_ENABLE_M2
namespace {

/// zlib's CRC32, written out here so the test does not lean on the library's.
u32 Crc32(const std::string& text) {
    u32 crc = 0xFFFFFFFFu;
    for (const char c : text) {
        crc ^= static_cast<u8>(c);
        for (i32 k = 0; k < 8; ++k)
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return crc ^ 0xFFFFFFFFu;
}

/// The M2 spec's key-bone roles (§7.7), by id.
std::string KeyRole(i64 key) {
    static const char* const kFirst[] = {"ArmL",          "ArmR",          "ShoulderL",    "ShoulderR",
                                         "SpineLow",      "Waist",         "Head",         "Jaw",
                                         "IndexFingerR",  "MiddleFingerR", "PinkyFingerR", "RingFingerR",
                                         "ThumbR",        "IndexFingerL",  "MiddleFingerL", "PinkyFingerL",
                                         "RingFingerL",   "ThumbL"};
    if (key >= 0 && key < 18)
        return kFirst[key];
    if (key == 26)
        return "Root";
    if (key >= 27 && key <= 34)
        return "Wheel" + std::to_string(key - 26);
    return {};
}

} // namespace

TEST_CASE("WoW key bones are named by role when their CRC says so", "[rig][corpus][wow]") {
    // EDIT_MODE_AUTO_IK_PLAN.md I1: a key bone's name is known exactly, since
    // its CRC is the CRC32 of its role's name. Named only then, and only once
    // per model; every other bone keeps `bone_N`. The M2 written back is the
    // same whatever the names say, and an MDX export carries them.
    fs::path root = "C:/Projects/WhiteoutLib/Corpus/WoW";
    if (const char* v = std::getenv("WDX_TEST_WOW_CORPUS"); v && *v)
        root = v;
    u32 limit = 400;
    if (const char* v = std::getenv("WDX_RIG_WOW_LIMIT"); v && *v)
        limit = static_cast<u32>(std::strtoul(v, nullptr, 10));
    std::vector<fs::path> models;
    for (const fs::path& path : Files(root, ".m2"))
        if (Has(Lower(Utf8(path)), "creature"))
            models.push_back(path);
    if (models.empty()) {
        WARN("no creature .m2 under " << Utf8(root));
        return;
    }
    io::FileContentProvider provider;
    provider.SetGame(ProductId::Wow);
    std::map<std::string, u32> named;
    u32 read = 0;
    u32 roundTrips = 0;
    u32 carried = 0;
    for (const fs::path& path : models) {
        if (read >= limit)
            break;
        provider.SetBasePath(path.parent_path());
        const std::string utf8 = Utf8(path);
        auto bytes = provider.ReadFile(utf8);
        if (!bytes || bytes->empty())
            continue;
        auto adapter = io::M2ModelAdapter::Load(ContentRef::FromPath(utf8),
                                                std::span<const u8>(bytes->data(), bytes->size()), &provider);
        if (!adapter)
            continue;
        const wem::M2Converter converter;
        wem::Result<wem::Document> converted = converter.fromM2(adapter->SourceModel());
        if (!converted.ok() || converted.value->models.empty())
            continue;
        ++read;
        CAPTURE(utf8);
        wem::Document& document = *converted.value;
        wem::NodeTree& tree = document.models[0].nodes;
        std::set<std::string> names;
        for (u32 n = 0; n < tree.size(); ++n) {
            const wem::Node& node = tree.nodes[n];
            // Bones only: a file may list one attachment id twice, and both
            // are `attachment_<id>` from before key bones had names.
            if (node.kind != wem::NodeKind::Bone)
                continue;
            CAPTURE(node.name);
            CHECK(names.insert(node.name).second); // no two bones share a name
            const std::string role = KeyRole(node.native.value("keyBoneId", -1));
            const u32 crc = static_cast<u32>(node.native.value("boneNameCRC"));
            if (!role.empty() && Crc32(role) == crc) {
                CHECK(node.name == role);
                ++named[role];
            } else {
                CHECK(node.name.rfind("bone_", 0) == 0);
            }
        }
        // The names change nothing written back: the CRC comes from `native`.
        if (roundTrips < 25) {
            const wem::Result<std::vector<u8>> withNames = converter.exportToBytes(document, wem::ProfileId::Wow);
            wem::Document plain = document;
            for (u32 n = 0; n < plain.models[0].nodes.size(); ++n)
                if (plain.models[0].nodes.nodes[n].kind == wem::NodeKind::Bone)
                    plain.models[0].nodes.nodes[n].name = "bone_" + std::to_string(n);
            const wem::Result<std::vector<u8>> without = converter.exportToBytes(plain, wem::ProfileId::Wow);
            REQUIRE(withNames.ok() == without.ok());
            if (withNames.ok()) {
                CHECK(*withNames.value == *without.value);
                ++roundTrips;
            }
        }
        // And an MDX export carries them.
        if (carried < 10 && !named.empty()) {
            wem::Document toWc3 = document;
            wem::DeriveProfile(toWc3, wem::ProfileId::Wow, wem::ProfileId::Wc3Classic);
            const wem::MdxConverter mdx;
            const wem::Result<mdx::Model> exported = mdx.toMdx(toWc3, wem::ProfileId::Wc3Classic);
            if (exported.ok()) {
                std::set<std::string> written;
                for (const mdx::Bone& bone : exported.value->bones)
                    written.insert(bone.node.name);
                for (const wem::Node& node : tree.nodes)
                    if (node.kind == wem::NodeKind::Bone && node.name.rfind("bone_", 0) != 0)
                        CHECK(written.count(node.name) == 1u);
                ++carried;
            }
        }
    }
    std::string counts;
    for (const auto& [role, count] : named)
        counts += role + " " + std::to_string(count) + "; ";
    WARN("WoW: " << read << " creatures, " << roundTrips << " M2 round trips, " << carried
                 << " MDX exports; named: " << counts);
    CHECK(!named.empty());
    CHECK(roundTrips > 0u);
    CHECK(carried > 0u);
}

TEST_CASE("WoW limbs come from the attachment ids", "[rig][corpus][wow]") {
    // Corpus/WoW's creatures, a deterministic slice. Every leg whose hip, knee
    // and foot attachments are all there has its End, Lower and Upper from the
    // file.
    fs::path root = "C:/Projects/WhiteoutLib/Corpus/WoW";
    if (const char* v = std::getenv("WDX_TEST_WOW_CORPUS"); v && *v)
        root = v;
    u32 limit = 400;
    if (const char* v = std::getenv("WDX_RIG_WOW_LIMIT"); v && *v)
        limit = static_cast<u32>(std::strtoul(v, nullptr, 10));
    std::vector<fs::path> models;
    for (const fs::path& path : Files(root, ".m2"))
        if (Has(Lower(Utf8(path)), "creature"))
            models.push_back(path);
    if (models.empty()) {
        WARN("no creature .m2 under " << Utf8(root));
        return;
    }
    io::FileContentProvider provider;
    provider.SetGame(ProductId::Wow);
    Row legs;
    u32 read = 0;
    for (const fs::path& path : models) {
        if (read >= limit)
            break;
        provider.SetBasePath(path.parent_path());
        const std::string utf8 = Utf8(path);
        auto bytes = provider.ReadFile(utf8);
        if (!bytes || bytes->empty())
            continue;
        auto adapter = io::M2ModelAdapter::Load(ContentRef::FromPath(utf8),
                                                std::span<const u8>(bytes->data(), bytes->size()), &provider);
        if (!adapter)
            continue;
        const wem::M2Converter converter;
        wem::Result<wem::Document> converted = converter.fromM2(adapter->SourceModel());
        if (!converted.ok() || converted.value->models.empty())
            continue;
        ++read;
        wem::Model& model = converted.value->models[0];
        wem::DetectRig(model, {});
        const View v(model.nodes);
        // Attachment id -> the attachment node.
        std::vector<u32> byId(64, wem::kInvalidNode);
        for (u32 n = 0; n < v.tree.size(); ++n) {
            const i64 id = v.tree.nodes[n].native.value("m2AttachmentId", -1);
            if (v.tree.nodes[n].kind == wem::NodeKind::Attachment && id >= 0 && id < 64)
                byId[static_cast<usize>(id)] = n;
        }
        for (const auto& [foot, knee, hip] : {std::tuple{47u, 8u, 10u}, std::tuple{48u, 7u, 9u}}) {
            if (byId[foot] == wem::kInvalidNode || byId[knee] == wem::kInvalidNode ||
                byId[hip] == wem::kInvalidNode)
                continue;
            // The foot's End: the anchor's parent when the anchor is a leaf.
            u32 end = v.Parent(byId[foot]);
            bool leaf = true;
            for (u32 n = 0; n < v.tree.size(); ++n)
                leaf = leaf && !(v.Parent(n) == end && v.Joint(n));
            if (end != wem::kInvalidNode && leaf && v.Parent(end) != wem::kInvalidNode)
                end = v.Parent(end);
            // A foot parked on a bone with no joints above it (some creatures
            // hang the attachments off loose root bones) is no limb to find.
            u32 above = 0;
            for (u32 up = end == wem::kInvalidNode ? end : v.Parent(end); up != wem::kInvalidNode; up = v.Parent(up))
                ++above;
            if (above < 2)
                continue;
            const bool ok = end != wem::kInvalidNode && v.Rig(end).role == Role::End &&
                            v.Rig(end).source == wem::RigSource::File &&
                            v.Up(end, Role::Lower) != wem::kInvalidNode &&
                            v.Rig(v.Up(end, Role::Lower)).source == wem::RigSource::File &&
                            v.Up(end, Role::Upper) != wem::kInvalidNode &&
                            v.Rig(v.Up(end, Role::Upper)).source == wem::RigSource::File;
            legs.Count(ok, Utf8(path.filename()));
        }
    }
    INFO(legs.Report("WoW legs from attachment ids"));
    WARN("WoW: " << read << " creatures read, legs " << legs.good << "/" << legs.of);
    REQUIRE(legs.of > 0u);
    CHECK(legs.good == legs.of);
}
#endif
