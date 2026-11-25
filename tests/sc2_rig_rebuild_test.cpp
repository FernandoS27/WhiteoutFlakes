// EDIT_MODE_SC2_RIG_REBUILD_PLAN.md R2-R4 on shipped units, read from the
// StarCraft II storage: each limb a 3ds Max IK chain held is relinked with no
// frame moving, named so Auto IK bends it, and given a goal that plays the
// clips that held it, while the clips that let go play their own keys.
// Hidden (`[.sc2-rebuild]`): it needs the game installed.

#include "edit/anim_sample.h"
#include "edit/auto_ik.h"
#include "edit/ik_goals.h"
#include "edit/ik_rebuild.h"
#include "edit/sc2_entry.h"
#include "io/file_content_provider.h"
#include "io/wem/wem_export.h"
#include "settings_ini.h"

#include <whiteout/models/m3/parser.h>
#include <whiteout/models/m3/writer.h>
#include <whiteout/models/wem/anim/animator.h>
#include <whiteout/models/wem/anim/key_exact.h>
#include <whiteout/models/wem/anim/key_reduce.h>
#include <whiteout/models/wem/anim/track_read.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/rigging/detect.h>
#include <whiteout/models/wem/rigging/ik_joints.h>
#include <whiteout/models/wem/rigging/limbs.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <map>
#include <optional>
#include <set>
#include <sstream>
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

/// Each unit's `.m3` in the base assets, by its name.
std::map<std::string, std::string> UnitPaths(io::FileContentProvider& provider, const std::vector<std::string>& names) {
    std::map<std::string, std::string> out;
    for (const std::string& path : provider.ListFiles("", true)) {
        const std::string low = Lower(path);
        if (low.find("base.sc2assets/assets/units/") == std::string::npos)
            continue;
        for (const std::string& name : names)
            if (low.size() > name.size() + 4 && low.ends_with("/" + name + ".m3") &&
                (!out.contains(name) || low.find("liberty.sc2mod") != std::string::npos))
                out[name] = path;
    }
    return out;
}

/// The model as Edit Mode lays a shipped `.m3` out.
std::optional<wem::Document> Load(io::FileContentProvider& provider, const std::string& path) {
    const std::optional<std::vector<u8>> bytes = provider.ReadFile(path);
    if (!bytes || bytes->empty())
        return std::nullopt;
    const m3::Model parsed = m3::Parser().parse(std::span<const u8>(bytes->data(), bytes->size()));
    wem::M3ImportOptions layout;
    layout.foldRecordBones = layout.splitByMaterial = true;
    wem::Result<wem::Document> imported = wem::M3Converter{}.fromM3(parsed, wem::ProfileId::Count, layout);
    if (!imported.ok() || !imported.value)
        return std::nullopt;
    wem::Document document = std::move(*imported.value);
    for (wem::Model& model : document.models)
        wem::EnsureRig(model);
    return document;
}

Vector3f OriginOf(const Matrix44f& m) {
    return Vector3f{m.data[3][0], m.data[3][1], m.data[3][2]};
}

/// Every node's frame every 33 ms of each clip, the stages played.
std::map<std::pair<u32, u32>, std::vector<Matrix44f>> Frames(const wem::Document& document) {
    std::map<std::pair<u32, u32>, std::vector<Matrix44f>> out;
    for (u32 c = 0; c < document.clips.size(); ++c) {
        if (document.clips[c].model != 0 || wem::IsGlobalLoop(document.clips[c]))
            continue;
        const u32 duration = wem::ClipMs(document.clips[c]);
        for (u32 t = 0; t <= duration; t += 33)
            out[{c, t}] = edit::PoseNodes(document, 0, edit::PoseTime{c, t, static_cast<i32>(t)}).frame;
    }
    return out;
}

/// @p document exported as `.m3`, read back as Edit Mode reads one, and played
/// against @p shipped every 33 ms of each clip: the farthest any bone the
/// shipped file has stands from where it stood, where, and the keys read back.
struct RoundTrip {
    f32 worst = 0.0f;
    std::string at;
    u64 keys = 0;
    bool ok = false;
};

/// With @p reduceKeys, the export's own Reduce keys at its default, 0.1 % of
/// the height.
RoundTrip ExportAndPlay(const wem::Document& document, const wem::Document& shipped, bool reduceKeys = false) {
    RoundTrip out;
    io::M3ExportOptions exportOptions;
    exportOptions.profile = wem::ProfileId::Sc2;
    if (reduceKeys)
        exportOptions.reduceKeys = wem::KeyReduceOptions{};
    const io::M3ExportResult exported = io::ConvertWemToM3(document, exportOptions);
    if (!exported.ok())
        return out;
    const std::vector<u8> file = m3::Writer().write(*exported.model);
    const m3::Model parsedBack = m3::Parser().parse(std::span<const u8>(file.data(), file.size()));
    wem::M3ImportOptions layout;
    layout.foldRecordBones = layout.splitByMaterial = true;
    wem::Result<wem::Document> back = wem::M3Converter{}.fromM3(parsedBack, wem::ProfileId::Count, layout);
    if (!back.ok() || !back.value)
        return out;
    out.ok = true;
    std::map<std::string, u32> backIndex;
    for (u32 n = 0; n < back.value->models[0].nodes.size(); ++n)
        backIndex.emplace(back.value->models[0].nodes.nodes[n].name, n);
    std::map<std::string, u32> backClip;
    for (u32 c = 0; c < back.value->clips.size(); ++c)
        backClip.emplace(back.value->clips[c].name, c);
    const wem::Animator was(shipped, 0);
    const wem::Animator now(*back.value, 0);
    const wem::NodeTree& tree0 = shipped.models[0].nodes;
    for (u32 c = 0; c < shipped.clips.size(); ++c) {
        const wem::Clip& clip = shipped.clips[c];
        if (clip.model != 0 || wem::IsGlobalLoop(clip) || !backClip.contains(clip.name))
            continue;
        for (u32 t = 0; t <= wem::ClipMs(clip); t += 33) {
            wem::Mix a, b;
            a.globals = b.globals = false;
            a.plays.push_back(wem::Play{c, t / 1000.0f, 1.0f, false});
            b.plays.push_back(wem::Play{backClip.at(clip.name), t / 1000.0f, 1.0f, false});
            wem::Pose pa, pb;
            was.evaluate(a, pa);
            now.evaluate(b, pb);
            for (u32 n = 0; n < tree0.size(); ++n) {
                if (tree0.nodes[n].kind != wem::NodeKind::Bone || !backIndex.contains(tree0.nodes[n].name))
                    continue;
                const f32 d = (OriginOf(pa.frame[n]) - OriginOf(pb.frame[backIndex.at(tree0.nodes[n].name)])).length();
                if (d > out.worst) {
                    out.worst = d;
                    out.at = tree0.nodes[n].name + " in '" + clip.name + "' at " + std::to_string(t) + " ms";
                }
            }
        }
    }
    out.keys = wem::CountKeys(*back.value, 0);
    return out;
}

f64 MsSince(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - start).count();
}

} // namespace

TEST_CASE("StarCraft II units' Max IK limbs are rebuilt with no frame moving", "[.sc2-rebuild]") {
    io::FileContentProvider provider;
    provider.SetGame(ProductId::Sc2);
    if (!provider.HasCasc())
        SKIP("no StarCraft II install");
    std::vector<std::string> names = {"zealot", "ghost", "nova", "kerrigan", "thor", "goliath"};
    // WDX_SC2_UNITS=ghost,nova runs those alone.
    if (const char* only = std::getenv("WDX_SC2_UNITS"))
        std::erase_if(names, [&](const std::string& n) { return ("," + std::string(only) + ",").find("," + n + ",") == std::string::npos; });
    const std::map<std::string, std::string> paths = UnitPaths(provider, names);
    for (const std::string& name : names) {
        INFO(name);
        REQUIRE(paths.contains(name));
        std::optional<wem::Document> loaded = Load(provider, paths.at(name));
        REQUIRE(loaded);
        wem::Document& document = *loaded;
        const f32 height = edit::RigHeight(document.models[0].nodes);

        auto start = std::chrono::steady_clock::now();
        std::vector<wem::IkJoint> joints = edit::OfferedIkJoints(document, 0);
        const f64 findMs = MsSince(start);
        joints.erase(std::remove_if(joints.begin(), joints.end(), [](const wem::IkJoint& j) { return !j.chain; }),
                     joints.end());
        // The Zealot, the Ghost, Nova and Kerrigan are known Max IK rigs; the
        // others are looked at and reported.
        const bool known = name == "zealot" || name == "ghost" || name == "nova" || name == "kerrigan";
        if (joints.empty()) {
            CHECK_FALSE(known);
            WARN(name << ": no limb found");
            continue;
        }

        // Each End's clips held and its index, by name: a link may renumber.
        std::map<std::string, std::vector<u32>> heldOf;
        std::map<std::string, u32> indexOf;
        for (const wem::IkJoint& joint : joints)
            heldOf[document.models[0].nodes.nodes[joint.node].name] = joint.clips;
        for (u32 n = 0; n < document.models[0].nodes.size(); ++n)
            indexOf.emplace(document.models[0].nodes.nodes[n].name, n);
        const auto before = Frames(document);
        start = std::chrono::steady_clock::now();
        const edit::IkRebuildReport report = edit::RebuildIkLimbs(document, 0, joints);
        const f64 rebuildMs = MsSince(start);
        CHECK(report.rebuilt == joints.size());

        const wem::NodeTree& tree = document.models[0].nodes;
        std::ostringstream said;
        said << name << ": found in " << findMs << " ms, rebuilt in " << rebuildMs << " ms (relinks " << report.relinkMs
             << ", naming " << report.nameMs << ", stages and fits " << report.fitMs << "); height " << height;
        for (const edit::IkRebuiltLimb& limb : report.limbs) {
            said << "\n  " << limb.name << ": ";
            if (!limb.skipped.empty()) {
                said << "left (" << limb.skipped << ")";
                continue;
            }
            said << "shear " << limb.shear << ", drift " << limb.driftAtKeys << " at keys, " << limb.drift << " between, stage " << limb.stage
                 << (limb.dummyEnd ? ", End Max's dummy" : "")
                 << ", held " << limb.heldClips << " (" << limb.missed.size() << " past the bar) let go "
                 << limb.letGoClips << ", End miss " << limb.endMiss
                 << " Lower miss " << limb.lowerMiss;
            // Nothing drew elsewhere: at the keys and between them.
            // At its keys as close as keys can hold it under a parent scaled
            // unevenly; within 0.1 % of the height more between them.
            CHECK(limb.driftAtKeys <= limb.shear + 1e-5f * height);
            CHECK(limb.drift <= limb.shear + 1e-3f * height);
            // Named whole, and a press on the End reaches.
            const std::optional<wem::Limb> found = wem::LimbOf(tree, limb.end);
            REQUIRE(found);
            CHECK(found->upper != wem::kInvalidNode);
            CHECK(found->lower != wem::kInvalidNode);
            CHECK(edit::ActionOf(tree, limb.end, edit::TransformTool::Move) == edit::AutoIkAction::Reach);
            said << "; limb " << tree.nodes[found->upper].name << " > " << tree.nodes[found->lower].name
                 << (found->hock != wem::kInvalidNode ? " > " + tree.nodes[found->hock].name : std::string()) << " > "
                 << tree.nodes[found->end].name;
            said << "; fitted";
            for (const auto& [clip, miss] : limb.fitted)
                said << " '" << document.clips[clip].name << "' " << miss;
            said << "; missed";
            for (const edit::IkRebuiltLimb::Missed& m : limb.missed)
                said << " '" << document.clips[m.clip].name << "' End " << m.end << " Lower " << m.lower;
            CHECK(limb.stage != wem::kInvalidIndex);
            // Every clip the artist held plays from the goal, Walk too (Q5
            // lets go only what Max let go); one past the bar is a toe a few
            // tenths of a percent of the height off.
            if (heldOf.contains(limb.name))
                CHECK(limb.heldClips == heldOf.at(limb.name).size());
            CHECK(limb.endMiss < 4e-3f * height);
        }
        WARN(said.str());

        // A clip that let go of a goal plays as it did; one that held it plays
        // within the fit's tolerance.
        const auto after = Frames(document);
        for (const edit::IkRebuiltLimb& limb : report.limbs) {
            if (!limb.skipped.empty() || !heldOf.contains(limb.name))
                continue;
            const std::vector<u32>& held = heldOf.at(limb.name);
            const u32 was = indexOf.at(limb.name);
            f32 worstHeld = 0.0f, worstLetGo = 0.0f;
            std::pair<u32, u32> worstAt{0, 0};
            for (const auto& [at, frames] : after) {
                const f32 d = (OriginOf(frames[limb.end]) - OriginOf(before.at(at)[was])).length();
                const bool inHeld = std::find(held.begin(), held.end(), at.first) != held.end();
                if (inHeld && d > worstHeld)
                    worstAt = at;
                f32& worst = inHeld ? worstHeld : worstLetGo;
                worst = std::max(worst, d);
            }
            WARN(name << " " << limb.name << ": End played every 33 ms off by " << worstHeld << " in held clips ('"
                      << document.clips[worstAt.first].name << "' at " << worstAt.second << " ms), " << worstLetGo
                      << " in let-go ones");
            CHECK(worstHeld < 2e-3f * height);
            CHECK(worstLetGo < 1e-3f * height);
        }

        // R7: exported as `.m3`, read back as Edit Mode reads one, and played
        // against the shipped file, beside the same round trip of the model
        // as it entered: the rebuild adds no more than 0.2 % of the height to
        // what the round trip moves (the fit's 0.1 % and the relink's shear),
        // with the export's Reduce keys or without. Its keys: the limbs keyed
        // where their lines move, or, reduced, about as many as it shipped.
        std::optional<wem::Document> shipped = Load(provider, paths.at(name));
        REQUIRE(shipped);
        const RoundTrip asIs = ExportAndPlay(*shipped, *shipped);
        const RoundTrip rebuilt = ExportAndPlay(document, *shipped);
        const RoundTrip asIsReduced = ExportAndPlay(*shipped, *shipped, true);
        const RoundTrip rebuiltReduced = ExportAndPlay(document, *shipped, true);
        REQUIRE(asIs.ok);
        REQUIRE(rebuilt.ok);
        REQUIRE(asIsReduced.ok);
        REQUIRE(rebuiltReduced.ok);
        WARN(name << ": exported and read back as it entered, every shipped bone within " << asIs.worst << ", "
                  << asIs.keys << " keys; rebuilt, within " << rebuilt.worst << " (" << rebuilt.at << "), "
                  << rebuilt.keys << " keys; with the export's Reduce keys, " << asIsReduced.worst << " and "
                  << asIsReduced.keys << " keys as it entered, " << rebuiltReduced.worst << " and "
                  << rebuiltReduced.keys << " rebuilt");
        CHECK(rebuilt.worst < asIs.worst + 2e-3f * height);
        CHECK(rebuiltReduced.worst < asIsReduced.worst + 2e-3f * height);
        CHECK(static_cast<f64>(rebuilt.keys) < 3.5 * static_cast<f64>(asIs.keys));
        CHECK(static_cast<f64>(rebuiltReduced.keys) < 1.6 * static_cast<f64>(asIs.keys));
        {
            // R3 alone, relinked and named with no stage to bake: within
            // 0.1 % of the height.
            std::optional<wem::Document> plain = Load(provider, paths.at(name));
            REQUIRE(plain);
            std::vector<wem::IkJoint> again = edit::OfferedIkJoints(*plain, 0);
            std::erase_if(again, [](const wem::IkJoint& j) { return !j.chain; });
            edit::IkRebuildOptions noFit;
            noFit.fitGoals = false;
            edit::RebuildIkLimbs(*plain, 0, again, noFit);
            const RoundTrip relinked = ExportAndPlay(*plain, *shipped);
            WARN(name << ": relinked only, exported: within " << relinked.worst << " (" << relinked.at << "), "
                      << relinked.keys << " keys");
            CHECK(relinked.worst < 1e-3f * height);
        }
    }
}

TEST_CASE("StarCraft II units: what entering Edit Mode prepares", "[.sc2-dead-helpers]") {
    // Every unit model of the base assets prepared as the window's defaults
    // would, the limbs left out (they are the case above): Max's dead helpers
    // and the exact keys, counted. WDX_SC2_PREP_LIMIT caps the models.
    io::FileContentProvider provider;
    provider.SetGame(ProductId::Sc2);
    if (!provider.HasCasc())
        SKIP("no StarCraft II install");
    const u32 limit = std::getenv("WDX_SC2_PREP_LIMIT") ? std::atoi(std::getenv("WDX_SC2_PREP_LIMIT")) : ~0u;
    Sc2EntryChoices choices;
    choices.rebuildLimbs = false;
    u32 read = 0, withDead = 0, dead = 0, bodyHits = 0;
    u64 before = 0, after = 0;
    std::map<std::string, u32> shapes;
    for (const std::string& path : provider.ListFiles("", true)) {
        const std::string low = Lower(path);
        if (read >= limit || !low.ends_with(".m3") || low.find("base.sc2assets/assets/units/") == std::string::npos)
            continue;
        std::optional<wem::Document> loaded = Load(provider, path);
        if (!loaded)
            continue;
        ++read;
        // No rigid body of the file rides one: the physics an `.m3` runs
        // names its bones by index, and the import keeps every body.
        const std::vector<u32> found = edit::DeadHelperNodes(*loaded, 0);
        std::set<std::string> deadNames;
        for (const u32 n : found)
            deadNames.insert(loaded->models[0].nodes.nodes[n].name);
        if (const std::optional<std::vector<u8>> bytes = provider.ReadFile(path); bytes && !deadNames.empty()) {
            const m3::Model parsed = m3::Parser().parse(std::span<const u8>(bytes->data(), bytes->size()));
            for (const m3::RigidBody& body : parsed.rigidBodies)
                if (body.parentBoneIndex < parsed.bones.size() && deadNames.contains(parsed.bones[body.parentBoneIndex].name))
                    ++bodyHits;
        }
        for (const u32 n : found) {
            std::string shape;
            for (const char ch : loaded->models[0].nodes.nodes[n].name)
                if (!std::isdigit(static_cast<unsigned char>(ch)))
                    shape.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
            ++shapes[shape];
        }
        const edit::Sc2EntryReport report = edit::PrepareSc2Entry(*loaded, 0, choices);
        dead += report.helpersDropped;
        withDead += report.helpersDropped > 0;
        before += report.keysBefore;
        after += report.keysAfter;
    }
    std::vector<std::pair<u32, std::string>> ranked;
    for (const auto& [shape, count] : shapes)
        ranked.emplace_back(count, shape);
    std::sort(ranked.rbegin(), ranked.rend());
    std::ostringstream names;
    for (usize i = 0; i < ranked.size() && i < 15; ++i)
        names << (i ? ", " : "") << ranked[i].second << " " << ranked[i].first;
    WARN(read << " unit models: " << dead << " dead helper(s) in " << withDead << "; keys " << before << " -> " << after
              << " with them and the exact pass; most common: " << names.str());
    CHECK(bodyHits == 0);
}
