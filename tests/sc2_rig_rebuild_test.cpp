// EDIT_MODE_SC2_RIG_REBUILD_PLAN.md R2-R4 on shipped units, read from the
// StarCraft II storage: each limb a 3ds Max IK chain held is relinked with no
// frame moving, named so Auto IK bends it, and given a goal that plays the
// clips that held it, while the clips that let go play their own keys.
// Hidden (`[.sc2-rebuild]`): it needs the game installed.

#include "edit/anim_sample.h"
#include "edit/auto_ik.h"
#include "edit/anim_entries.h"
#include "edit/commands/command_registry.h"
#include "edit/curve_fit_tool.h"
#include "edit/edit_session.h"
#include "edit/drawn_file.h"
#include "edit/ik_goals.h"
#include "edit/ik_rebuild.h"
#include "edit/pose_feed.h"
#include "edit/sc2_entry.h"
#include "io/file_content_provider.h"
#include "io/m3/m3_model_adapter.h"
#include "io/wem/wem_export.h"
#include "io/wem/wem_import.h"
#include "renderer/profiles/sc2_heroes/sc2_model_catalog.h"
#include "settings_ini.h"

#include <whiteout/models/m3/parser.h>
#include <whiteout/models/m3/writer.h>
#include <whiteout/models/wem/anim/animator.h>
#include <whiteout/models/wem/anim/curve_fit.h>
#include <whiteout/models/wem/anim/key_exact.h>
#include <whiteout/models/wem/anim/key_reduce.h>
#include <whiteout/models/wem/anim/track_read.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/nodes/tree.h>
#include <whiteout/models/wem/parser.h>
#include <whiteout/models/wem/reflect_bytes.h>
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

TEST_CASE("StarCraft II units enter Edit Mode posed as Preview plays them", "[.sc2-entry-pose]") {
    // The unit loaded as the viewer loads it (its `.m3a` files attached),
    // entered as Edit Mode enters it, without the window's choices and with
    // its defaults, and shown as Edit Mode shows it: the drawn file playing by
    // itself (what Save and Export write), and fed the document's pose. Every
    // bone the shipped file has stands where Preview stands it, five moments
    // of every clip. A clip that leaves a bone unkeyed plays its BONE value,
    // not the T-pose.
    io::FileContentProvider provider;
    provider.SetGame(ProductId::Sc2);
    if (!provider.HasCasc())
        SKIP("no StarCraft II install");
    std::vector<std::string> names = {"marauder", "marine", "ghost", "zealot", "thor"};
    if (const char* only = std::getenv("WDX_SC2_UNITS"))
        std::erase_if(names, [&](const std::string& n) { return ("," + std::string(only) + ",").find("," + n + ",") == std::string::npos; });
    renderer::profiles::sc2_heroes::Sc2ModelCatalog catalog;
    catalog.SetContentProvider(&provider);
    catalog.Prewarm();
    const std::map<std::string, std::string> paths = UnitPaths(provider, names);
    const wem::ProfileId profile = wem::ProfileId::Sc2;
    // A name read from the file keeps its terminator.
    const auto bare = [](std::string text) {
        while (!text.empty() && text.back() == '\0')
            text.pop_back();
        return text;
    };
    for (const std::string& name : names) {
        INFO(name);
        REQUIRE(paths.contains(name));
        const std::optional<std::vector<u8>> bytes = provider.ReadFile(paths.at(name));
        REQUIRE(bytes);
        const std::shared_ptr<io::M3ModelAdapter> shipped =
            io::M3ModelAdapter::Load(ContentRef::FromPath(paths.at(name)), std::span<const u8>(bytes->data(), bytes->size()));
        REQUIRE(shipped);
        catalog.Apply(*shipped, ContentRef::FromPath(paths.at(name)));
        io::WemExportOptions options;
        options.documentName = name;
        options.m3Profile = profile;
        options.m3ForEditing = true;
        const io::WemExportResult entered = io::ExportModelToWem(*shipped, &provider, options);
        REQUIRE(entered.ok());
        std::map<std::string, i32> sequenceOf;
        const auto sequences = shipped->GetSequences();
        for (usize s = 0; s < sequences.size(); ++s)
            sequenceOf.emplace(bare(sequences[s].name), static_cast<i32>(s));
        std::map<std::string, usize> boneOf;
        for (usize b = 0; b < shipped->SourceModel().bones.size(); ++b)
            boneOf.emplace(bare(shipped->SourceModel().bones[b].name), b);

        for (const bool prepared : {false, true}) {
            wem::Document document = *entered.document;
            i64 keys = 0;
            if (prepared) {
                const edit::Sc2EntryReport report = edit::PrepareSc2Entry(document, 0, Sc2EntryChoices{});
                keys = static_cast<i64>(report.keysAfter) - static_cast<i64>(report.keysBefore);
            }
            document.defaultProfile = profile;
            for (wem::Model& model : document.models) {
                wem::SeedBindFrames(model.nodes);
                wem::FoldPivotRotations(model.nodes);
            }
            const f32 height = edit::RigHeight(document.models[0].nodes);
            io::WemDocument view;
            view.document = document;
            view.name = name;
            io::WemMdxOptions mdx;
            mdx.expandSoft = false;
            const io::WemSourceResult built = io::BuildWemSource(view, profile, {}, &provider, nullptr, mdx, false);
            REQUIRE(built.ok());
            const auto* drawn = dynamic_cast<const io::M3ModelAdapter*>(built.source.get());
            REQUIRE(drawn != nullptr);
            edit::DrawnFile file;
            file.MapNodes(document, 0, profile);
            std::vector<i32> targets(file.NodeHandles().size(), -1);
            for (usize n = 0; n < targets.size(); ++n)
                if (file.NodeHandles()[n] != wem::kInvalidIndex)
                    targets[n] = static_cast<i32>(file.NodeHandles()[n]);
            const std::vector<u32> drawnSequence = file.Sequences(document, 0, profile);

            // Each bone's farthest from Preview's, playing by itself and fed.
            std::map<std::string, std::pair<f32, std::string>> ownBy, fedBy;
            usize compared = 0;
            for (u32 c = 0; c < document.clips.size(); ++c) {
                const wem::Clip& clip = document.clips[c];
                if (clip.model != 0 || c >= drawnSequence.size() || drawnSequence[c] == wem::kInvalidIndex ||
                    !sequenceOf.contains(clip.name))
                    continue;
                const u32 duration = wem::ClipMs(clip);
                for (u32 step = 0; step < 5; ++step) {
                    const u32 ms = duration > 0 ? (duration - 1) * step / 4 : 0;
                    const auto at = [&](i32 sequence) {
                        ClipRef ref;
                        ref.sequence = sequence;
                        ref.timeMs = ref.elapsedMs = static_cast<i32>(ms);
                        ref.loop = clip.looping;
                        return ref;
                    };
                    const ClipRef preview = at(sequenceOf.at(clip.name));
                    PoseRequest request;
                    request.clips = std::span<const ClipRef>(&preview, 1);
                    const renderer::model::FrameState want = shipped->Evaluate(request);
                    const ClipRef drawnClip = at(static_cast<i32>(drawnSequence[c]));
                    request.clips = std::span<const ClipRef>(&drawnClip, 1);
                    const renderer::model::FrameState own = drawn->Evaluate(request);
                    const edit::NodePose pose = edit::PoseNodes(document, 0, edit::PoseTime{c, ms, static_cast<i32>(ms)});
                    const std::vector<NodeOverride> overrides = edit::M3PoseOverrides(document, 0, pose, targets);
                    request.overrides = overrides;
                    const renderer::model::FrameState fed = drawn->Evaluate(request);
                    for (usize b = 0; b < drawn->SourceModel().bones.size(); ++b) {
                        const std::string bone = bare(drawn->SourceModel().bones[b].name);
                        if (!boneOf.contains(bone) || b >= own.boneWorldMatrices.size() || b >= fed.boneWorldMatrices.size() ||
                            boneOf.at(bone) >= want.boneWorldMatrices.size())
                            continue;
                        ++compared;
                        const Vector3f there = OriginOf(want.boneWorldMatrices[boneOf.at(bone)]);
                        const std::string where = bone + " in '" + clip.name + "' at " + std::to_string(ms) + " ms";
                        const f32 dOwn = (OriginOf(own.boneWorldMatrices[b]) - there).length();
                        const f32 dFed = (OriginOf(fed.boneWorldMatrices[b]) - there).length();
                        if (dOwn > ownBy[bone].first)
                            ownBy[bone] = {dOwn, where};
                        if (dFed > fedBy[bone].first)
                            fedBy[bone] = {dFed, where};
                    }
                }
            }
            // The bones past 0.1 % of the height, farthest first.
            const auto off = [&](const std::map<std::string, std::pair<f32, std::string>>& by, f32& worst) {
                std::vector<std::pair<f32, std::string>> ranked;
                for (const auto& [bone, far] : by) {
                    worst = std::max(worst, far.first);
                    if (far.first > 1e-3f * height)
                        ranked.push_back(far);
                }
                std::sort(ranked.rbegin(), ranked.rend());
                std::ostringstream out;
                out << ranked.size() << " bone(s) off";
                for (usize i = 0; i < ranked.size() && i < 6; ++i)
                    out << "\n      " << ranked[i].first << " " << ranked[i].second;
                return out.str();
            };
            f32 worstOwn = 0.0f, worstFed = 0.0f;
            const std::string ownSaid = off(ownBy, worstOwn);
            const std::string fedSaid = off(fedBy, worstFed);
            WARN(name << (prepared ? ", prepared (keys " + std::to_string(keys) + ")" : ", as entered") << ": "
                      << compared << " bones compared, height " << height << "; the drawn file within " << worstOwn
                      << ", " << ownSaid << "; fed within " << worstFed << ", " << fedSaid);
            CHECK(compared > 0);
            CHECK(worstOwn < 1e-3f * height);
            CHECK(worstFed < 1e-3f * height);
        }
    }
}

namespace {

usize CurveTracks(const wem::Document& document) {
    usize n = 0;
    for (const wem::Clip& clip : document.clips)
        for (const wem::SubTrackContainer& container : clip.containers)
            for (const wem::SubTrack& track : container.subTracks)
                n += track.interp == wem::Interpolation::Hermite || track.interp == wem::Interpolation::Bezier ? 1 : 0;
    return n;
}

/// The run the viewer starts once a model is entered (`FitCurvesAfterEntry`):
/// on a copy, at the tool's saved settings, applied as one step.
wem::CurveFitReport FitAfterEntry(edit::EditSession& session) {
    edit::CurveFitRun run;
    wem::Document copy = session.Document();
    const wem::CurveFitOptions options =
        edit::CurveFitOptionsOf(session.State<edit::CurveFitSettings>(), edit::CurveFitState{}, copy, 0, {});
    run.clips = options.clips;
    run.height = wem::ModelHeight(copy.models[0]);
    run.report = wem::FitCurves(copy, 0, options);
    if (run.report.tracksLifted > 0) {
        run.fitted = std::make_shared<const wem::Document>(std::move(copy));
        session.Commit(edit::ApplyCurveFit(session.Document(), 0, run));
    }
    return run.report;
}

/// SC2_CURVE_LIFT_DESIGN.md §8.3's two orders: the reduction at 0.1 % then the
/// lift, as the entry runs them with both ticked, or the lift then the
/// reduction of what stayed linear. The keys each leaves.
std::pair<u64, u64> TwoOrders(const wem::Document& base) {
    const wem::CurveFitOptions lift =
        edit::CurveFitOptionsOf(edit::CurveFitSettings{}, edit::CurveFitState{}, base, 0, {});
    wem::Document first = base;
    wem::ReduceKeys(first, 0, wem::KeyReduceOptions{});
    wem::FitCurves(first, 0, lift);
    wem::Document second = base;
    wem::FitCurves(second, 0, lift);
    wem::KeyReduceOptions lines;
    for (u32 c = 0; c < second.clips.size(); ++c) {
        wem::ClipChannels scope{c, {}};
        for (const wem::SubTrackContainer& container : second.clips[c].containers)
            for (const wem::SubTrack& track : container.subTracks)
                if (track.interp == wem::Interpolation::Linear || track.interp == wem::Interpolation::Slerp)
                    scope.channels.push_back(track.channel);
        if (second.clips[c].model == 0 && !scope.channels.empty()) {
            lines.clips.push_back(c);
            lines.clipChannels.push_back(std::move(scope));
        }
    }
    if (!lines.clips.empty())
        wem::ReduceKeys(second, 0, lines);
    return {wem::CountKeys(first, 0), wem::CountKeys(second, 0)};
}

} // namespace

// SC2_CURVE_LIFT_DESIGN.md §12 B6, on the Ghost: Fit Curves after its entry
// lifts it in one undo step, and the rebuild's Fit curves tick lifts its
// rebuilt limbs inside the rebuild's step; both timed once. Then the two
// orders of reduce and lift, on the Ghost and the zergling sample.
TEST_CASE("StarCraft II: Fit Curves after an entry and after a rebuild", "[.sc2-fit-entry]") {
    io::FileContentProvider provider;
    provider.SetGame(ProductId::Sc2);
    if (!provider.HasCasc())
        SKIP("no StarCraft II install");
    const std::map<std::string, std::string> paths = UnitPaths(provider, {"ghost"});
    REQUIRE(paths.contains("ghost"));
    std::optional<wem::Document> loaded = Load(provider, paths.at("ghost"));
    REQUIRE(loaded);
    Sc2EntryChoices choices;
    choices.fitCurves = true;
    edit::PrepareSc2Entry(*loaded, 0, choices);
    const wem::Document entered = *loaded;
    edit::EditSession session(std::move(*loaded), wem::ProfileId::Sc2);
    const std::vector<u8> enteredBytes = wem::ReflectBytes(session.Document());
    const u64 keys = wem::CountKeys(session.Document(), 0);

    auto start = std::chrono::steady_clock::now();
    const wem::CurveFitReport fit = FitAfterEntry(session);
    WARN("ghost after its entry: " << fit.tracksLifted << " tracks lifted, keys " << keys << " -> "
                                   << wem::CountKeys(session.Document(), 0) << ", in " << MsSince(start) << " ms");
    CHECK(fit.tracksLifted > 0);
    CHECK(wem::CountKeys(session.Document(), 0) < keys);
    REQUIRE(session.Undo());
    CHECK(wem::ReflectBytes(session.Document()) == enteredBytes);

    // The rebuild's tick, on the Ghost entered without its own rebuild: an
    // entry's leaves Pose Stages' button no limb to find.
    std::optional<wem::Document> unrebuilt = Load(provider, paths.at("ghost"));
    REQUIRE(unrebuilt);
    Sc2EntryChoices plain;
    plain.rebuildLimbs = false;
    edit::PrepareSc2Entry(*unrebuilt, 0, plain);
    edit::EditSession limbs(std::move(*unrebuilt), wem::ProfileId::Sc2);
    const std::vector<u8> limbsBytes = wem::ReflectBytes(limbs.Document());
    const edit::commands::CommandSpec* spec = edit::commands::Registry().Get("rig_rebuild_ik");
    REQUIRE(spec != nullptr);
    edit::commands::CommandContext context{limbs};
    const edit::commands::json::ParseResult args = edit::commands::json::Parse(R"({"fit_curves":true})");
    REQUIRE(args.ok());
    const usize curves = CurveTracks(limbs.Document());
    start = std::chrono::steady_clock::now();
    const edit::commands::CommandResult rebuilt = spec->run(context, *args.value);
    CAPTURE(rebuilt.error);
    REQUIRE(rebuilt.ok);
    WARN("ghost rebuilt with Fit curves: " << rebuilt.text << " (" << CurveTracks(limbs.Document()) - curves
                                           << " tracks lifted) in " << MsSince(start) << " ms");
    CHECK(CurveTracks(limbs.Document()) > curves);
    REQUIRE(limbs.Undo());
    CHECK(wem::ReflectBytes(limbs.Document()) == limbsBytes);
    {
        // The rebuild alone, for the fit's share of the time above.
        std::optional<wem::Document> again = Load(provider, paths.at("ghost"));
        REQUIRE(again);
        edit::PrepareSc2Entry(*again, 0, plain);
        edit::EditSession bare(std::move(*again), wem::ProfileId::Sc2);
        edit::commands::CommandContext alone{bare};
        const edit::commands::json::ParseResult none = edit::commands::json::Parse("{}");
        REQUIRE(none.ok());
        start = std::chrono::steady_clock::now();
        REQUIRE(spec->run(alone, *none.value).ok);
        WARN("ghost rebuilt without Fit curves in " << MsSince(start) << " ms");
    }

    // The order stands unless the other keeps a tenth fewer keys.
    std::optional<wem::Document> zergling =
        wem::Parser().parse(std::string(WDX_SOURCE_DIR) + "/resources/samples/zergling_rigged.wem");
    REQUIRE(zergling);
    for (const auto& [name, document] : {std::pair<const char*, const wem::Document*>{"ghost", &entered},
                                         std::pair<const char*, const wem::Document*>{"zergling", &*zergling}}) {
        const auto [reduceFirst, liftFirst] = TwoOrders(*document);
        WARN(name << ": " << wem::CountKeys(*document, 0) << " keys; reduced then lifted " << reduceFirst
                  << ", lifted then reduced " << liftFirst);
    }
}
