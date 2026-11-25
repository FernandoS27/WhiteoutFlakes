// ============================================================================
// Rig census: what the rig record detects across a game's shipped models.
//
// Hidden, by hand, against a real install: WDX_RIG_CENSUS_GAME names the game
// (wc3, sc2, wow, d3) and WDX_RIG_CENSUS_OUT a folder. Each model is read the
// way the viewer reads it, its rig detected as the editor detects it, and two
// files written: `<game>_models.csv`, one row per model with what was found,
// and `<game>_names.csv`, the joints nothing recognised, grouped by the shape
// of their names and ranked by how many models carry them. A rig with sided
// joints (`L_`, `Right`) and fewer than two whole limbs is where detection
// fails a figure: its tree goes to `<game>_misses.txt` and its undetected
// names to `<game>_missnames.csv`. WDX_RIG_CENSUS_LIMIT caps the models read,
// WDX_RIG_CENSUS_FILTER keeps paths containing it, and WDX_RIG_CENSUS_SHARD
// (`i/n`) reads every n-th from the i-th, for n processes side by side.
// ============================================================================

#include "io/file_content_provider.h"
#include "io/m2/m2_model_adapter.h"
#include "io/wem/wem_export.h"
#include "whiteout/flakes/content_ref.h"

#include <whiteout/models/m3/parser.h>
#include <whiteout/models/wem/anim/animator.h>
#include <whiteout/models/wem/anim/key_reduce.h>
#include <whiteout/models/wem/anim/track_read.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/d3_converter.h>
#include <whiteout/models/wem/optimize.h>
#include <whiteout/models/wem/rigging/detect.h>
#include <whiteout/models/wem/rigging/ik_joints.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cctype>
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
#include <span>
#include <string>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;

namespace {

std::string Lower(std::string text) {
    for (char& c : text)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

bool EndsWith(const std::string& text, const char* suffix) {
    const std::string s = suffix;
    return text.size() >= s.size() && text.compare(text.size() - s.size(), s.size(), s) == 0;
}

/// A name's shape: lower-cased, digit runs as `#`, sides as `<s>`, so every
/// `Box04` and every `L_finger_02` count as one.
std::string Shape(const std::string& name) {
    std::string out;
    std::string word;
    const auto flush = [&] {
        if (word.empty())
            return;
        if (word == "l" || word == "r" || word == "left" || word == "right" || word == "lf" || word == "rt")
            word = "<s>";
        out += word;
        word.clear();
    };
    for (usize i = 0; i < name.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(name[i]);
        if (std::isdigit(c)) {
            flush();
            if (out.empty() || out.back() != '#')
                out.push_back('#');
            continue;
        }
        if (!std::isalpha(c)) {
            flush();
            if (!out.empty() && out.back() != '_')
                out.push_back('_');
            continue;
        }
        if (!word.empty() && std::isupper(c) && std::islower(static_cast<unsigned char>(name[i - 1]))) {
            flush();
            out.push_back('_');
        }
        word.push_back(static_cast<char>(std::tolower(c)));
    }
    flush();
    while (!out.empty() && out.back() == '_')
        out.pop_back();
    return out;
}

struct NameTally {
    u32 models = 0;
    u32 joints = 0;
    std::string example;
    std::string exampleModel;
};

void Tally(std::map<std::string, NameTally>& names, std::set<std::string>& seen, const std::string& name,
           const std::string& path) {
    const std::string shape = Shape(name);
    NameTally& tally = names[shape];
    ++tally.joints;
    if (seen.insert(shape).second)
        ++tally.models;
    if (tally.example.empty()) {
        tally.example = name;
        tally.exampleModel = path;
    }
}

void WriteNames(const std::filesystem::path& file, const std::map<std::string, NameTally>& names) {
    std::vector<std::pair<std::string, NameTally>> ranked(names.begin(), names.end());
    std::sort(ranked.begin(), ranked.end(),
              [](const auto& a, const auto& b) { return a.second.models > b.second.models; });
    std::ofstream out(file, std::ios::binary);
    out << "shape,models,joints,example,model\n";
    for (const auto& [shape, tally] : ranked)
        out << '"' << shape << "\"," << tally.models << ',' << tally.joints << ",\"" << tally.example << "\",\""
            << tally.exampleModel << "\"\n";
}

struct Census {
    std::string game;
    std::ofstream models;
    std::ofstream misses;
    std::map<std::string, NameTally> names;
    std::map<std::string, NameTally> missNames;
    u32 missed = 0; ///< Sided rigs with fewer than two whole limbs.
    u32 read = 0;
    u32 failed = 0;
    u32 rigs = 0; ///< Models with at least four joints.
    u32 none = 0; ///< ...of which nothing was detected.
    u32 limbless = 0; ///< ...with joints enough for limbs and no hand or foot.
    u32 complete = 0; ///< ...with a Body, a Head and two whole arms and legs.

    void Record(const std::string& path, const wem::Document& document) {
        ++read;
        for (const wem::Model& model : document.models) {
            const wem::NodeTree& tree = model.nodes;
            u32 joints = 0;
            u32 found = 0;
            std::map<wem::RigRole, u32> roles;
            // Per limb and side: Upper, Lower, End seen.
            std::map<std::pair<wem::RigLimb, wem::RigSide>, u32> chains;
            std::set<std::string> shapes;
            u32 sided = 0;
            for (u32 n = 0; n < tree.size(); ++n) {
                const wem::Node& node = tree.nodes[n];
                if (node.kind != wem::NodeKind::Bone && node.kind != wem::NodeKind::Helper)
                    continue;
                ++joints;
                sided += Shape(node.name).find("<s>") != std::string::npos;
                const wem::NodeRig& rig = node.rig;
                if (rig.role == wem::RigRole::None) {
                    Tally(names, shapes, node.name, path);
                    continue;
                }
                ++found;
                ++roles[rig.role];
                u32& bits = chains[{rig.limb, rig.side}];
                if (rig.role == wem::RigRole::Upper)
                    bits |= 1;
                if (rig.role == wem::RigRole::Lower)
                    bits |= 2;
                if (rig.role == wem::RigRole::End)
                    bits |= 4;
            }
            if (joints == 0)
                continue;
            const auto whole = [&](wem::RigLimb limb, wem::RigSide side) {
                const auto it = chains.find({limb, side});
                return it != chains.end() && it->second == 7;
            };
            const u32 arms = whole(wem::RigLimb::Arm, wem::RigSide::Left) + whole(wem::RigLimb::Arm, wem::RigSide::Right);
            const u32 legs = whole(wem::RigLimb::Leg, wem::RigSide::Left) + whole(wem::RigLimb::Leg, wem::RigSide::Right);
            const u32 ends = roles[wem::RigRole::End];
            // WDX_RIG_CENSUS_DUMP writes every tree, not only the misses.
            const bool miss = sided >= 2 && arms + legs < 2;
            if (miss || std::getenv("WDX_RIG_CENSUS_DUMP")) {
                missed += miss;
                misses << "== " << path << "  (" << joints << " joints, " << found << " detected, arms " << arms
                       << ", legs " << legs << ")\n";
                std::set<std::string> missShapes;
                // Depth first, so the indentation is the tree.
                std::vector<std::vector<u32>> children(tree.size());
                std::vector<std::pair<u32, u32>> stack; // node, depth
                for (u32 n = tree.size(); n-- > 0;) {
                    const u32 parent = tree.nodes[n].parent;
                    if (parent < tree.size() && parent != n)
                        children[parent].push_back(n);
                    else
                        stack.emplace_back(n, 0);
                }
                for (usize guard = 0; !stack.empty() && guard <= tree.size(); ++guard) {
                    const auto [n, depth] = stack.back();
                    stack.pop_back();
                    for (auto it = children[n].begin(); it != children[n].end(); ++it)
                        stack.emplace_back(*it, depth + 1);
                    const wem::Node& node = tree.nodes[n];
                    const bool joint = node.kind == wem::NodeKind::Bone || node.kind == wem::NodeKind::Helper;
                    if (!joint && node.kind != wem::NodeKind::Attachment)
                        continue;
                    if (joint && node.rig.role == wem::RigRole::None)
                        Tally(missNames, missShapes, node.name, path);
                    const Vector3f point = tree.rig == wem::RigConvention::PivotRelative
                                               ? node.pivot
                                               : tree.worldBind(n).translation;
                    char line[512];
                    std::snprintf(line, sizeof(line), "%*s%s  [%s %s/%s/%s]  (%.2f %.2f %.2f)\n", 2 * depth, "",
                                  node.name.c_str(), wem::ToString(node.kind), wem::ToString(node.rig.role),
                                  wem::ToString(node.rig.side), wem::ToString(node.rig.limb), point.x, point.y,
                                  point.z);
                    misses << line;
                }
            }
            if (joints >= 4) {
                ++rigs;
                none += found == 0;
                limbless += joints >= 12 && ends == 0;
                complete += roles[wem::RigRole::Body] > 0 && roles[wem::RigRole::Head] > 0 && arms == 2 && legs == 2;
            }
            models << '"' << path << "\"," << joints << ',' << found << ',' << roles[wem::RigRole::Body] << ','
                   << roles[wem::RigRole::Spine] << ',' << roles[wem::RigRole::Head] << ','
                   << roles[wem::RigRole::Clavicle] << ',' << ends << ',' << arms << ',' << legs << ','
                   << roles[wem::RigRole::Twist] << ',' << roles[wem::RigRole::Pad] << ','
                   << roles[wem::RigRole::Prop] << '\n';
        }
    }

    void Finish(const std::filesystem::path& out) {
        WriteNames(out / (game + "_names.csv"), names);
        WriteNames(out / (game + "_missnames.csv"), missNames);
        std::printf("[census] %s: %u read, %u failed; %u rigs of 4+ joints: %u nothing detected, "
                    "%u of 12+ joints with no hand or foot, %u whole bipeds; %u sided rigs short of limbs\n",
                    game.c_str(), read, failed, rigs, none, limbless, complete, missed);
    }
};

std::optional<wem::Document> Detected(wem::Result<wem::Document> result) {
    if (!result.ok() || !result.value)
        return std::nullopt;
    wem::Document document = std::move(*result.value);
    for (wem::Model& model : document.models)
        wem::EnsureRig(model);
    return document;
}

} // namespace

TEST_CASE("Rig census over a game's models", "[.rig-census]") {
    const char* gameName = std::getenv("WDX_RIG_CENSUS_GAME");
    const char* outName = std::getenv("WDX_RIG_CENSUS_OUT");
    if (!gameName || !outName)
        SKIP("set WDX_RIG_CENSUS_GAME (wc3, sc2, wow, d3) and WDX_RIG_CENSUS_OUT");
    const std::string game = gameName;
    const std::filesystem::path out = outName;
    std::filesystem::create_directories(out);
    const u32 limit = std::getenv("WDX_RIG_CENSUS_LIMIT") ? std::atoi(std::getenv("WDX_RIG_CENSUS_LIMIT")) : ~0u;
    const std::string filter = std::getenv("WDX_RIG_CENSUS_FILTER") ? Lower(std::getenv("WDX_RIG_CENSUS_FILTER")) : "";
    u32 shard = 0;
    u32 shards = 1;
    if (const char* named = std::getenv("WDX_RIG_CENSUS_SHARD"))
        std::sscanf(named, "%u/%u", &shard, &shards);
    shards = std::max(shards, 1u);

    Census census;
    census.game = shards > 1 ? game + "_" + std::to_string(shard) : game;
    census.models.open(out / (census.game + "_models.csv"), std::ios::binary);
    census.misses.open(out / (census.game + "_misses.txt"), std::ios::binary);
    census.models << "path,joints,detected,body,spine,head,clavicle,ends,whole_arms,whole_legs,twist,pad,prop\n";
    const auto started = std::chrono::steady_clock::now();
    u32 candidate = 0;
    const auto wanted = [&](const std::string& path) {
        if (census.read + census.failed >= limit || (!filter.empty() && Lower(path).find(filter) == std::string::npos))
            return false;
        return candidate++ % shards == shard;
    };

    if (game == "d3") {
        // The loose corpus: an appearance carries the skeleton and its hardpoints.
        for (const auto& entry : std::filesystem::recursive_directory_iterator("C:/Projects/WhiteoutLib/Corpus/D3/Appearances")) {
            const std::string path = entry.path().generic_string();
            if (!entry.is_regular_file() || !EndsWith(Lower(path), ".app") || !wanted(path))
                continue;
            std::ifstream in(entry.path(), std::ios::binary);
            const std::vector<u8> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            const std::optional<wem::Document> document =
                Detected(wem::D3Converter{}.importFromBytes(std::span<const u8>(bytes.data(), bytes.size())));
            if (document)
                census.Record(entry.path().filename().string(), *document);
            else
                ++census.failed;
        }
    } else {
        io::FileContentProvider provider;
        const ProductId product = game == "wc3" ? ProductId::Wc3 : game == "sc2" ? ProductId::Sc2 : ProductId::Wow;
        provider.SetGame(product);
        if (product == ProductId::Wow) {
            provider.SetListfilePath("C:/Projects/WhiteoutLib/Corpus/community-listfile.csv");
            provider.SetTactKeyPath("C:/Projects/WhiteoutLib/Corpus/tactkeys.txt");
        }
        REQUIRE(provider.HasCasc());
        const char* extension = product == ProductId::Wc3 ? ".mdx" : product == ProductId::Sc2 ? ".m3" : ".m2";
        std::vector<std::string> paths;
        for (const std::string& path : provider.ListFiles("", true))
            if (EndsWith(Lower(path), extension))
                paths.push_back(path);
        std::printf("[census] %s: %zu %s files listed\n", game.c_str(), paths.size(), extension);
        for (const std::string& path : paths) {
            if (!wanted(path))
                continue;
            if (product == ProductId::Wc3) {
                // Each tier its own model; one that only falls back reads the
                // same bytes as the tier before and is not counted twice.
                std::vector<std::vector<u8>> seen;
                for (const auto& [tier, label] : {std::pair{Wc3ArtTier::Classic, "sd"}, std::pair{Wc3ArtTier::Reforged, "hd"},
                                                  std::pair{Wc3ArtTier::Definitive, "de"}}) {
                    provider.SetArtTier(tier);
                    const std::optional<std::vector<u8>> bytes = provider.ReadFile(path);
                    if (!bytes || bytes->empty() || std::find(seen.begin(), seen.end(), *bytes) != seen.end())
                        continue;
                    seen.push_back(*bytes);
                    const std::optional<wem::Document> document =
                        Detected(wem::MdxConverter{}.importFromBytes(std::span<const u8>(bytes->data(), bytes->size())));
                    if (document)
                        census.Record(std::string(label) + ":" + path, *document);
                    else
                        ++census.failed;
                }
                continue;
            }
            const std::optional<std::vector<u8>> bytes = provider.ReadFile(path);
            if (!bytes || bytes->empty()) {
                ++census.failed;
                continue;
            }
            std::optional<wem::Document> document;
            if (product == ProductId::Sc2) {
                document = Detected(wem::M3Converter{}.importFromBytes(std::span<const u8>(bytes->data(), bytes->size())));
            } else {
                const std::shared_ptr<io::M2ModelAdapter> source = io::M2ModelAdapter::Load(
                    ContentRef::FromPath(path), std::span<const u8>(bytes->data(), bytes->size()), &provider,
                    /*lazyAnimations=*/true);
                if (source) {
                    io::WemExportResult exported = io::ExportModelToWem(*source, &provider, io::WemExportOptions{});
                    if (exported.ok()) {
                        for (wem::Model& model : exported.document->models)
                            wem::EnsureRig(model);
                        document = std::move(*exported.document);
                    }
                }
            }
            if (document)
                census.Record(path, *document);
            else
                ++census.failed;
            if ((census.read + census.failed) % 500 == 0)
                std::printf("[census] %s: %u models, %.0f s\n", game.c_str(), census.read + census.failed,
                            std::chrono::duration<f64>(std::chrono::steady_clock::now() - started).count());
        }
    }
    census.models.close();
    census.Finish(out);
    std::printf("[census] %s: %.0f s\n", game.c_str(),
                std::chrono::duration<f64>(std::chrono::steady_clock::now() - started).count());
}

// Force-channel census (EDIT_MODE_PHYSICS_REDESIGN.md §25): every StarCraft II
// force field and the channel masks its bodies ship with, so the World
// channels are named from shipped art. Hidden; WDX_FORCE_CENSUS_OUT names a
// folder, which gets `forces.csv` (one row per field) and `bodies.csv` (one
// row per body mask, with how many bodies carry it).
TEST_CASE("Force-channel census over StarCraft II's models", "[.force-channel-census]") {
    const char* outDir = std::getenv("WDX_FORCE_CENSUS_OUT");
    REQUIRE(outDir != nullptr);
    const std::filesystem::path out = outDir;
    std::filesystem::create_directories(out);
    const char* limitText = std::getenv("WDX_FORCE_CENSUS_LIMIT");
    const u32 limit = limitText ? static_cast<u32>(std::strtoul(limitText, nullptr, 10)) : ~0u;

    io::FileContentProvider provider;
    provider.SetGame(ProductId::Sc2);
    REQUIRE(provider.HasCasc());
    std::vector<std::string> paths;
    for (const std::string& path : provider.ListFiles("", true))
        if (EndsWith(Lower(path), ".m3"))
            paths.push_back(path);
    std::printf("[forces] %zu .m3 files listed\n", paths.size());

    std::ofstream forces(out / "forces.csv");
    forces << "path,bone,kind,volume,flags,channels,scope,strength,width,height,length\n";
    std::map<std::pair<u32, u32>, u32> masks;
    std::map<std::pair<u32, u32>, std::string> maskExample;
    u32 read = 0, fields = 0, bodies = 0;
    for (const std::string& path : paths) {
        if (read >= limit)
            break;
        const std::optional<std::vector<u8>> bytes = provider.ReadFile(path);
        if (!bytes || bytes->empty())
            continue;
        ++read;
        m3::Parser parser;
        const m3::Model m = parser.parse(std::span<const u8>(bytes->data(), bytes->size()));
        const auto boneName = [&](u32 bone) { return bone < m.bones.size() ? m.bones[bone].name : std::string("?"); };
        for (const m3::Force& f : m.forces) {
            ++fields;
            char row[512];
            std::snprintf(row, sizeof row, ",%u,%u,0x%x,0x%x,%u,%g,%g,%g,%g\n", static_cast<u32>(f.forceType),
                          static_cast<u32>(f.forceShape), static_cast<u32>(f.flags), f.localChannels, f.unknown,
                          f.strength.initValue, f.width.initValue, f.height.initValue, f.length.initValue);
            forces << path << "," << boneName(f.boneIndex) << row;
        }
        for (const m3::RigidBody& b : m.rigidBodies) {
            ++bodies;
            const std::pair<u32, u32> key{b.localForces, b.worldForces};
            if (masks[key]++ == 0)
                maskExample[key] = path;
        }
        if (read % 2000 == 0)
            std::printf("[forces] %u models, %u fields, %u bodies\n", read, fields, bodies);
    }
    std::ofstream bodyRows(out / "bodies.csv");
    bodyRows << "local,world,bodies,example\n";
    for (const auto& [key, count] : masks) {
        char row[64];
        std::snprintf(row, sizeof row, "0x%x,0x%x,%u,", key.first, key.second, count);
        bodyRows << row << maskExample[key] << "\n";
    }
    std::printf("[forces] %u models, %u fields, %u bodies\n", read, fields, bodies);
}

// StarCraft II IK census (EDIT_MODE_SC2_RIG_REBUILD_PLAN.md R0): the shipped
// rigs were animated in 3ds Max, where an IK goal holds a limb's tip and a foot
// or hand often hangs from the goal or the root rather than from the shin.
// `wem::FindIkJoints` finds them from the clips; this counts them over the
// storage, tells a goal (nothing skinned under it) from a loose End (skinned),
// and counts how densely the clips are keyed and what the conversion's
// optimize would take. Hidden; WDX_SC2_IK_OUT names a folder for `models.csv`
// and `pinned.csv`; WDX_SC2_IK_FILTER, _LIMIT and _SHARD (`i/n`) as the rig
// census reads them; WDX_SC2_IK_REDUCE=1 also runs the tolerance key reduction.
namespace {

struct IkCensus {
    std::ofstream models;
    std::ofstream pinned;
    u32 read = 0, failed = 0, rigs = 0, animated = 0;
    u32 withGoal = 0, withLooseEnd = 0, looseEnds = 0, goals = 0;
    u32 limbEnds = 0, limbEndsApart = 0;
    u64 keys = 0, keysExact = 0, keysReduced = 0, keysReducedFrom = 0;
    u64 tracks = 0, denseTracks = 0;
    u32 nodesRemoved = 0, meshesBefore = 0, meshesMerged = 0, slotsMerged = 0;
    std::map<u32, u32> intervals; ///< A track's median key interval in ms, for tracks of 4+ keys.
};

/// A track's median key spacing in ms; 0 under two keys.
u32 MedianInterval(const std::vector<f32>& times) {
    if (times.size() < 2)
        return 0;
    std::vector<f32> gaps;
    for (usize i = 1; i < times.size(); ++i)
        gaps.push_back(times[i] - times[i - 1]);
    std::nth_element(gaps.begin(), gaps.begin() + gaps.size() / 2, gaps.end());
    return static_cast<u32>(std::lround(gaps[gaps.size() / 2] * 1000.0f));
}

u64 KeysOf(const wem::Document& document) {
    u64 n = 0;
    for (const wem::Clip& clip : document.clips)
        for (const wem::SubTrackContainer& container : clip.containers)
            for (const wem::SubTrack& track : container.subTracks)
                n += track.times.size();
    return n;
}

void RecordIk(IkCensus& census, const std::string& path, wem::Document& document, bool reduce) {
    ++census.read;
    if (document.models.empty())
        return;
    const wem::Model& model = document.models[0];
    const wem::NodeTree& tree = model.nodes;
    const u32 n = static_cast<u32>(tree.size());
    std::vector<u8> joint(n, 0);
    u32 joints = 0;
    for (u32 i = 0; i < n; ++i)
        if (tree.nodes[i].kind == wem::NodeKind::Bone || tree.nodes[i].kind == wem::NodeKind::Helper)
            joint[i] = 1, ++joints;
    if (joints < 8)
        return;
    ++census.rigs;
    const auto parentOf = [&](u32 i) {
        const u32 p = tree.nodes[i].parent;
        return p < n && p != i ? p : wem::kInvalidNode;
    };

    // A detected limb End whose Lower is not above it.
    u32 ends = 0, endsApart = 0;
    for (u32 i = 0; i < n; ++i) {
        const wem::NodeRig& rig = tree.nodes[i].rig;
        if (rig.role != wem::RigRole::End || (rig.limb != wem::RigLimb::Arm && rig.limb != wem::RigLimb::Leg))
            continue;
        ++ends;
        bool under = false;
        for (u32 p = parentOf(i), guard = 0; p != wem::kInvalidNode && guard <= n && !under; p = parentOf(p), ++guard)
            under = tree.nodes[p].rig.role == wem::RigRole::Lower && tree.nodes[p].rig.side == rig.side;
        endsApart += !under;
    }
    census.limbEnds += ends;
    census.limbEndsApart += endsApart;

    // Key density, of the joints' transform tracks.
    u64 tracks = 0, dense = 0;
    std::vector<u32> nodeInterval(n, 0);
    for (const wem::Clip& clip : document.clips) {
        if (clip.model != 0)
            continue;
        for (const wem::SubTrackContainer& container : clip.containers)
            for (const wem::SubTrack& track : container.subTracks) {
                const wem::AnimChannel* channel = model.animChannels.find(track.channel);
                if (!channel || channel->target.kind != wem::TrackTarget::Kind::Node ||
                    channel->target.node >= n || !joint[channel->target.node] ||
                    static_cast<u8>(channel->target.channel) > static_cast<u8>(wem::Channel::Scale) ||
                    track.times.size() < 4)
                    continue;
                ++tracks;
                const u32 gap = MedianInterval(track.times);
                ++census.intervals[gap];
                dense += gap > 0 && gap <= 40;
                u32& at = nodeInterval[channel->target.node];
                at = at == 0 ? gap : std::min(at, gap);
            }
    }
    census.tracks += tracks;
    census.denseTracks += dense;

    std::vector<u32> clips;
    for (u32 c = 0; c < document.clips.size(); ++c) {
        const wem::Clip& clip = document.clips[c];
        if (clip.model == 0 && clip.duration > 0.0f && !wem::IsGlobalLoop(clip))
            clips.push_back(c);
    }
    const f32 height = std::max(wem::ModelHeight(model), 1e-3f);
    u32 goals = 0, loose = 0;
    if (!clips.empty()) {
        ++census.animated;
        for (const wem::IkJoint& found : wem::FindIkJoints(document, 0)) {
            const bool skinned = found.part != wem::kInvalidNode;
            if (found.chain)
                (skinned ? loose : goals) += 1;
            const wem::Node& en = tree.nodes[found.node];
            const wem::Node& hn = tree.nodes[found.host];
            census.pinned << '"' << path << "\",\"" << en.name << "\"," << wem::ToString(en.rig.role) << ','
                          << wem::ToString(en.rig.side) << ',' << wem::ToString(en.rig.limb) << ",\""
                          << (en.parent < n ? tree.nodes[en.parent].name : std::string()) << "\",\"" << hn.name
                          << "\"," << wem::ToString(hn.rig.role) << ',' << wem::ToString(hn.rig.limb) << ','
                          << found.travel << ',' << found.held << ',' << found.clips.size() << ','
                          << found.turnedClips << ',' << clips.size() << ',' << found.miss << ','
                          << found.atHost.length() / height << ',' << found.atNode.length() / height << ','
                          << found.chainJoints << ',' << (skinned ? "skinned" : "bare") << ','
                          << nodeInterval[found.node] << ',' << nodeInterval[found.host] << ',' << found.chain
                          << '\n';
        }
    }
    census.goals += goals;
    census.looseEnds += loose;
    census.withGoal += goals > 0;
    census.withLooseEnd += loose > 0;

    // What the conversion's optimize takes, every step on, node rules of
    // every game; then, asked, the tolerance reduction at 0.1 % of height.
    wem::Document copy = document;
    const u64 keysBefore = KeysOf(copy);
    wem::OptimizeOptions options;
    options.reduceNodesOfEveryGame = true;
    const wem::OptimizeReport report = wem::OptimizeDocument(copy, options);
    const u64 keysExact = KeysOf(copy);
    u64 keysReduced = 0;
    if (reduce && !clips.empty()) {
        wem::KeyReduceOptions reduceOptions;
        reduceOptions.threads = 1;
        wem::ReduceKeys(copy, 0, reduceOptions);
        keysReduced = KeysOf(copy);
        census.keysReduced += keysReduced;
        census.keysReducedFrom += keysExact;
    }
    census.keys += keysBefore;
    census.keysExact += keysExact;
    census.nodesRemoved += report.nodesRemoved;
    census.meshesBefore += static_cast<u32>(model.meshes.size());
    census.meshesMerged += report.meshesMerged + report.meshesRemoved;
    census.slotsMerged += report.slotsMerged + report.slotsRemoved;
    census.models << '"' << path << "\"," << joints << ',' << clips.size() << ',' << height << ',' << ends << ','
                  << endsApart << ',' << goals << ',' << loose << ',' << tracks << ',' << dense << ',' << keysBefore
                  << ',' << keysExact << ',' << keysReduced << ',' << report.nodesRemoved << ','
                  << model.meshes.size() << ',' << report.meshesMerged + report.meshesRemoved << ','
                  << report.slotsMerged + report.slotsRemoved << '\n';
}

} // namespace

TEST_CASE("StarCraft II IK census: goals, loose Ends and key density", "[.sc2-ik-census]") {
    const char* outName = std::getenv("WDX_SC2_IK_OUT");
    if (!outName)
        SKIP("set WDX_SC2_IK_OUT");
    const std::filesystem::path out = outName;
    std::filesystem::create_directories(out);
    const u32 limit = std::getenv("WDX_SC2_IK_LIMIT") ? std::atoi(std::getenv("WDX_SC2_IK_LIMIT")) : ~0u;
    const std::string filter = std::getenv("WDX_SC2_IK_FILTER") ? Lower(std::getenv("WDX_SC2_IK_FILTER")) : "";
    const bool reduce = std::getenv("WDX_SC2_IK_REDUCE") != nullptr;
    u32 shard = 0, shards = 1;
    if (const char* named = std::getenv("WDX_SC2_IK_SHARD"))
        std::sscanf(named, "%u/%u", &shard, &shards);
    shards = std::max(shards, 1u);
    const std::string suffix = shards > 1 ? "_" + std::to_string(shard) : "";

    IkCensus census;
    census.models.open(out / ("models" + suffix + ".csv"), std::ios::binary);
    census.pinned.open(out / ("pinned" + suffix + ".csv"), std::ios::binary);
    census.models << "path,joints,clips,height,limb_ends,ends_apart,goals,loose,tracks,dense,keys,keys_exact,"
                     "keys_reduced,nodes_removed,meshes,meshes_merged,slots_merged\n";
    census.pinned << "path,node,role,side,limb,parent,host,host_role,host_limb,travel,held,held_clips,turned_clips,"
                     "clips,miss,reach_host,reach_node,chain_joints,kind,node_ms,host_ms,limb\n";

    io::FileContentProvider provider;
    provider.SetGame(ProductId::Sc2);
    REQUIRE(provider.HasCasc());
    std::vector<std::string> paths;
    for (const std::string& path : provider.ListFiles("", true))
        if (EndsWith(Lower(path), ".m3") && (filter.empty() || Lower(path).find(filter) != std::string::npos))
            paths.push_back(path);
    const auto started = std::chrono::steady_clock::now();
    u32 candidate = 0;
    for (const std::string& path : paths) {
        if (census.read + census.failed >= limit)
            break;
        if (candidate++ % shards != shard)
            continue;
        const std::optional<std::vector<u8>> bytes = provider.ReadFile(path);
        if (!bytes || bytes->empty()) {
            ++census.failed;
            continue;
        }
        const m3::Model parsed = m3::Parser().parse(std::span<const u8>(bytes->data(), bytes->size()));
        wem::M3ImportOptions layout;
        layout.foldRecordBones = layout.splitByMaterial = true;
        wem::Result<wem::Document> imported = wem::M3Converter{}.fromM3(parsed, wem::ProfileId::Count, layout);
        if (!imported.ok() || !imported.value) {
            ++census.failed;
            continue;
        }
        for (wem::Model& model : imported.value->models)
            wem::EnsureRig(model);
        RecordIk(census, path, *imported.value, reduce);
        if ((census.read + census.failed) % 500 == 0)
            std::printf("[sc2-ik] %u models, %.0f s\n", census.read + census.failed,
                        std::chrono::duration<f64>(std::chrono::steady_clock::now() - started).count());
    }
    std::ofstream gaps(out / ("intervals" + suffix + ".csv"), std::ios::binary);
    gaps << "ms,tracks\n";
    for (const auto& [ms, count] : census.intervals)
        gaps << ms << ',' << count << '\n';
    std::printf("[sc2-ik] %u read, %u failed; %u rigs of 8+ joints, %u animated; limb Ends %u, %u with no Lower "
                "above; %u rigs with a goal (%u goals), %u with a loose End (%u); tracks %llu, %llu dense; keys "
                "%llu, exact %llu, reduced %llu of %llu; nodes removed %u, meshes %u merged of %u, slots %u; %.0f s\n",
                census.read, census.failed, census.rigs, census.animated, census.limbEnds, census.limbEndsApart,
                census.withGoal, census.goals, census.withLooseEnd, census.looseEnds,
                static_cast<unsigned long long>(census.tracks), static_cast<unsigned long long>(census.denseTracks),
                static_cast<unsigned long long>(census.keys), static_cast<unsigned long long>(census.keysExact),
                static_cast<unsigned long long>(census.keysReduced),
                static_cast<unsigned long long>(census.keysReducedFrom), census.nodesRemoved, census.meshesMerged,
                census.meshesBefore,
                census.slotsMerged, std::chrono::duration<f64>(std::chrono::steady_clock::now() - started).count());
}

