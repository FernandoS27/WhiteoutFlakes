// ============================================================================
// G-S3a (EDIT_MODE_SC2_PROFILE_PLAN.md S3a): a shipped .m3 entered as Edit
// Mode enters it, saved as .wem, read back and exported as Export writes it,
// comes out as the census says it must and keeps every rule of the game's
// editor.
//
// Hidden, by hand, against the installs. The entry is the viewer's: the model
// loaded as the viewer loads it (`M3ModelAdapter`, with the `.m3a` files the
// game's data names attached) and converted through `ExportModelToWem` with
// the storage's game, unoptimized. WDX_SC2_ENTRY_GAME
// is `sc2` (the default) or `heroes`. WDX_SC2_ENTRY_OUT names a folder each
// model's .wem and .m3 are written to, side by side, for the draw arm: the
// .wem drawn as its game and the .m3 traced against it; and the shipped file
// as <name>.shipped.m3, which G-S3b drags keys on.
//
// And S4's material gate on each: a new alpha channel on a Standard
// material's diffuse, exported, plays in the adapter that draws the file; and
// under Heroes every MADD's restore, one converted to Standard and exported.
//
// It also builds the view as a rebuild does (`BuildWemSource`, all but the
// GPU upload), prints its time for G-S3c, and checks that every geoset the
// view draws is a region of the drawn map (S3.2). On that view, G-S3e: each
// clip's palette posed by the feed (`M3PoseOverrides` from the Animator) is
// the palette the adapter plays by itself.
//
// And S6's gate, on the document as Edit Mode holds it: one key on a clip kept
// as authored changes the export by that key alone; a key into its second
// container comes back there; `clip_sc2` sets the SEQS flags both ways; a
// camera's rotation key exports on its bone; each `.m3a` clip names its file.
// And S4.11 and S4.3, built with S6: the TVAnim tool's own gesture on that
// diffuse plays in the exported file as the tool's matrix, and a key on its
// RGB add, a track the import never made, reaches the layer's AnimRef.
// ============================================================================

#include "edit/anim_channels.h"
#include "edit/anim_edits.h"
#include "edit/anim_sample.h"
#include "edit/commands/command_registry.h"
#include "edit/drawn_file.h"
#include "edit/edit_session.h"
#include "edit/material_edits.h"
#include "edit/pose_feed.h"
#include "edit/tvanim.h"
#include "io/file_content_provider.h"
#include "io/m3/m3_model_adapter.h"
#include "io/wem/wem_export.h"
#include "io/wem/wem_import.h"
#include "renderer/profiles/sc2_heroes/sc2_model_catalog.h"
#include "whiteout/flakes/util/path_utf8.h"

#include "m3_carry_compare.h"

#include <whiteout/models/m3/engine_compat.h>
#include <whiteout/models/m3/parser.h>
#include <whiteout/models/m3/writer.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/nodes/tree.h>
#include <whiteout/models/wem/parser.h>
#include <whiteout/models/wem/writer.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
using namespace m3carry;
namespace wem = ::whiteout::models::wem;

namespace {

/// How a model on the list is found: by its file's name, or as the first file
/// that holds a record the gate must see.
enum class Find : u8 { Name, Billboard, Turret, Camera, Kept };

struct Wanted {
    const char* label;
    std::vector<std::string> names; ///< Lowercase file names, the first found wins.
    Find find = Find::Name;
};

std::string BaseName(const std::string& path) {
    const usize at = path.find_last_of("\\/:");
    return Lower(at == std::string::npos ? path : path.substr(at + 1));
}

bool Holds(const m3::Model& model, Find find) {
    if (find == Find::Camera)
        return !model.cameras.empty() && !model.sequences.empty();
    // A sequence two of whose STCs key one channel: the import keeps it as
    // authored (S1.2).
    if (find == Find::Kept) {
        for (const m3::AnimationGroup& group : model.animationGroups) {
            std::set<u32> seen;
            for (const u32 stc : group.subtrackIndices)
                if (stc < model.subTrackCollections.size())
                    for (const u32 id : model.subTrackCollections[stc].animIds)
                        if (!seen.insert(id).second)
                            return true;
        }
        return false;
    }
    return find == Find::Billboard ? !model.billboardBehaviors.empty() : !model.turretBehaviors.empty();
}

template <class T>
std::vector<u8> BytesOf(const T& value) {
    std::vector<u8> bytes(sizeof(T));
    std::memcpy(bytes.data(), &value, sizeof(T));
    return bytes;
}

/// The container of @p clip that keys @p node's @p channel, or -1.
i32 Holder(const wem::Document& document, const wem::Clip& clip, u32 node, wem::Channel channel) {
    for (usize k = 0; k < clip.containers.size(); ++k)
        for (const wem::SubTrack& track : clip.containers[k].subTracks)
            if (const wem::AnimChannel* c = document.models[0].animChannels.find(track.channel);
                c && c->target.kind == wem::TrackTarget::Kind::Node && c->target.node == node &&
                c->target.channel == channel)
                return static_cast<i32>(k);
    return -1;
}

} // namespace

TEST_CASE("a shipped .m3 entered, saved and exported is the file it was", "[.sc2-entry]") {
    const bool heroes = Lower(Env("WDX_SC2_ENTRY_GAME")) == "heroes";
    const std::string outDir = Env("WDX_SC2_ENTRY_OUT");

    io::FileContentProvider provider;
    provider.SetGame(ProductId::Sc2);
    const std::string root = heroes ? provider.HotsPath() : provider.GamePath(ProductId::Sc2);
    REQUIRE(!root.empty());
    provider.SetInstallPath(root);
    provider.SetHotsInstallPath(root);
    REQUIRE(provider.HasCasc());

    // The plan's list (S3a gate): the split body, the plain ones, IK, a turret
    // and a billboard; for Heroes a MADD hero, a turret and a cloth hero.
    const std::vector<Wanted> wanted =
        heroes ? std::vector<Wanted>{{"Brightwing", {"storm_hero_brightwing_base.m3"}},
                                     {"a turret model", {}, Find::Turret},
                                     {"Jaina", {"storm_hero_jaina_base.m3"}},
                                     {"a camera model", {}, Find::Camera},
                                     {"a kept clip", {}, Find::Kept}}
               : std::vector<Wanted>{{"Marine", {"marine.m3"}},
                                     {"Zergling", {"zergling.m3"}},
                                     {"Thor", {"thor.m3"}},
                                     {"Colossus", {"colossus.m3"}},
                                     {"Siege Tank", {"siegetank.m3"}},
                                     {"a billboard model", {}, Find::Billboard},
                                     {"a camera model", {}, Find::Camera},
                                     {"a kept clip", {}, Find::Kept}};

    std::vector<std::string> models;
    for (const std::string& path : provider.ListFiles("", true))
        if (Lower(path).ends_with(".m3"))
            models.push_back(path);
    std::sort(models.begin(), models.end());
    std::printf("[entry] %zu .m3 files (%s)\n", models.size(), heroes ? "heroes" : "sc2");
    renderer::profiles::sc2_heroes::Sc2ModelCatalog catalog;
    catalog.SetContentProvider(&provider);
    catalog.Prewarm();

    const wem::ProfileId profile = heroes ? wem::ProfileId::Heroes : wem::ProfileId::Sc2;
    const m3::Engine engine = heroes ? m3::Engine::HeroesOfTheStorm : m3::Engine::StarCraft2;
    for (const Wanted& want : wanted) {
        INFO(want.label);
        std::string path;
        std::shared_ptr<io::M3ModelAdapter> adapter;
        std::vector<u8> bytes;
        for (const std::string& candidate : models) {
            if (want.find == Find::Name &&
                std::find(want.names.begin(), want.names.end(), BaseName(candidate)) == want.names.end())
                continue;
            const std::optional<std::vector<u8>> read = provider.ReadFile(candidate);
            if (!read || read->size() < 16)
                continue;
            if (want.find != Find::Name) {
                m3::Parser probe;
                if (!Holds(probe.parse(std::span<const u8>(read->data(), read->size())), want.find))
                    continue;
            }
            adapter = io::M3ModelAdapter::Load(ContentRef::FromPath(candidate),
                                               std::span<const u8>(read->data(), read->size()));
            if (!adapter)
                continue;
            path = candidate;
            bytes = *read;
            break;
        }
        REQUIRE(adapter);
        const usize attached = catalog.Apply(*adapter, ContentRef::FromPath(path));
        std::vector<m3::Model> externals;
        for (usize i = 0; i < adapter->AttachedAnimations().size(); ++i)
            if (const m3::Model* external = adapter->AttachedAnimationModel(i))
                externals.push_back(*external);
        std::printf("[entry] %s: %s, %zu animation file(s)\n", want.label, path.c_str(), attached);
        m3::Parser parser;
        const m3::Model original = parser.parse(std::span<const u8>(bytes.data(), bytes.size()));

        // Entered as EditService::Enter converts a shipped file.
        io::WemExportOptions options;
        options.documentName = BaseName(path).substr(0, BaseName(path).size() - 3);
        options.m3Profile = profile;
        options.m3ForEditing = true;
        io::WemExportResult entered = io::ExportModelToWem(*adapter, &provider, options);
        REQUIRE(entered.ok());
        wem::Document document = std::move(*entered.document);
        CHECK(document.defaultProfile == profile);
        REQUIRE_FALSE(document.models.empty());
        CHECK(document.models.front().nodes.rig == wem::RigConvention::ExplicitBind);
        for (wem::Model& model : document.models) {
            wem::SeedBindFrames(model.nodes);
            wem::FoldPivotRotations(model.nodes);
        }

        // The view a rebuild builds, three times: the median is G-S3c's number.
        {
            io::WemDocument view;
            view.document = document;
            view.name = options.documentName;
            io::WemMdxOptions mdx;
            mdx.expandSoft = false;
            std::vector<f64> took;
            io::WemSourceResult built;
            for (int run = 0; run < 3; ++run) {
                const auto from = std::chrono::steady_clock::now();
                built = io::BuildWemSource(view, profile, {}, &provider, nullptr, mdx, /*oneSet=*/false);
                took.push_back(std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - from).count());
                REQUIRE(built.ok());
            }
            std::sort(took.begin(), took.end());
            std::printf("[entry] %s: the view builds in %.1f ms (median of 3)\n", want.label, took[1]);
            const auto* drawn = dynamic_cast<const io::M3ModelAdapter*>(built.source.get());
            REQUIRE(drawn != nullptr);
            REQUIRE(built.m3Map);
            REQUIRE(drawn->DrawnMap() == built.m3Map);
            const wem::M3ExportMap& map = *built.m3Map;
            const std::vector<m3::MeshDivision>& divisions = drawn->SourceModel().divisions;
            REQUIRE_FALSE(divisions.empty());
            CHECK(map.regionElements.size() == divisions.front().regions.size());
            for (const std::size_t region : drawn->EmittedRegions()) {
                REQUIRE(region < map.regionElements.size());
                CHECK(map.regionElements[region].vertices.size() == divisions.front().regions[region].vertexCount);
                CHECK(map.regionMesh[region] < document.models.front().meshes.size());
            }

            // G-S3e: five moments of every clip the view plays, the adapter
            // alone and then fed, as `EditService` feeds a paused playhead.
            edit::DrawnFile file;
            file.MapNodes(document, 0, profile);
            std::vector<i32> targets(file.NodeHandles().size(), -1);
            for (usize n = 0; n < targets.size(); ++n)
                if (file.NodeHandles()[n] != wem::kInvalidIndex)
                    targets[n] = static_cast<i32>(file.NodeHandles()[n]);
            const std::vector<u32> sequences = file.Sequences(document, 0, profile);
            const usize bones = drawn->SourceModel().bones.size();
            const wem::NodeTree& tree = document.models.front().nodes;
            std::vector<i32> nodeOf(bones, -1);
            for (usize n = 0; n < targets.size(); ++n)
                if (targets[n] >= 0 && static_cast<usize>(targets[n]) < bones)
                    nodeOf[static_cast<usize>(targets[n])] = static_cast<i32>(n);
            f32 worst = 0.0f;
            std::string at;
            usize posed = 0, fed = 0, listed = 0;
            for (u32 c = 0; c < sequences.size(); ++c) {
                if (sequences[c] == wem::kInvalidIndex)
                    continue;
                const u32 duration = static_cast<u32>(std::max(document.clips[c].duration, 0.0f) * 1000.0f);
                for (u32 step = 0; step < 5; ++step) {
                    const u32 ms = duration > 0 ? (duration - 1) * step / 4 : 0;
                    ClipRef clip;
                    clip.sequence = static_cast<i32>(sequences[c]);
                    clip.timeMs = static_cast<i32>(ms);
                    clip.elapsedMs = static_cast<i32>(ms);
                    clip.loop = document.clips[c].looping;
                    PoseRequest request;
                    request.clips = std::span<const ClipRef>(&clip, 1);
                    const renderer::model::FrameState own = drawn->Evaluate(request);
                    const edit::NodePose pose =
                        edit::PoseNodes(document, 0, edit::PoseTime{c, ms, static_cast<i32>(ms)});
                    const std::vector<NodeOverride> overrides = edit::M3PoseOverrides(document, 0, pose, targets);
                    request.overrides = overrides;
                    const renderer::model::FrameState shown = drawn->Evaluate(request);
                    REQUIRE(own.boneWorldMatrices.size() >= bones);
                    REQUIRE(shown.boneWorldMatrices.size() >= bones);
                    ++posed;
                    fed += overrides.size();
                    std::vector<u8> overridden(bones, 0);
                    for (const NodeOverride& o : overrides)
                        if (o.node >= 0 && static_cast<usize>(o.node) < bones)
                            overridden[static_cast<usize>(o.node)] = 1;
                    for (usize b = 0; b < bones; ++b) {
                        const Matrix44f& a = own.boneWorldMatrices[b];
                        const Matrix44f& s = shown.boneWorldMatrices[b];
                        f32 boneOff = 0.0f;
                        for (int r = 0; r < 4; ++r)
                            for (int k = 0; k < 4; ++k)
                                boneOff = std::max(boneOff, std::abs(s.data[r][k] - a.data[r][k]) /
                                                                std::max(1.0f, std::abs(a.data[r][k])));
                        if (boneOff > worst) {
                            worst = boneOff;
                            at = document.clips[c].name + " " + std::to_string(ms) + " ms, bone " +
                                 drawn->SourceModel().bones[b].name;
                        }
                        // The first bones it disagrees on, with what drives them.
                        if (boneOff >= 1e-4f && listed < 12) {
                            ++listed;
                            const i32 node = nodeOf[b];
                            const auto len = [](const Matrix44f& m, int r) {
                                return Vector3f{m.data[r][0], m.data[r][1], m.data[r][2]}.length();
                            };
                            std::printf("[feed]   %s %u ms: %s, %s%s, off %.2e, at (%.3f %.3f %.3f) not (%.3f %.3f "
                                        "%.3f), scale (%.3f %.3f %.3f) not (%.3f %.3f %.3f)\n",
                                        document.clips[c].name.c_str(), ms, drawn->SourceModel().bones[b].name.c_str(),
                                        node >= 0 ? tree.nodes[static_cast<usize>(node)].name.c_str() : "no node",
                                        overridden[b] ? " (fed)" : "", boneOff, s.data[3][0], s.data[3][1],
                                        s.data[3][2], a.data[3][0], a.data[3][1], a.data[3][2], len(s, 0), len(s, 1),
                                        len(s, 2), len(a, 0), len(a, 1), len(a, 2));
                        }
                    }
                }
            }
            std::printf("[feed] %s: %zu poses, %zu overrides, worst %.2e (%s)\n", want.label, posed, fed, worst,
                        at.c_str());
            CHECK(posed > 0);
            CHECK(worst < 1e-4f);
        }

        // Saved, read back, exported as Export writes it.
        const std::vector<u8> saved = wem::Writer().write(document);
        std::optional<wem::Document> reread = wem::Parser().parse(std::span<const u8>(saved.data(), saved.size()));
        REQUIRE(reread);
        io::M3ExportOptions exportOptions;
        exportOptions.profile = profile;
        const io::M3ExportResult exported = io::ConvertWemToM3(*reread, exportOptions);
        REQUIRE(exported.ok());
        const std::vector<u8> written = m3::Writer().write(*exported.model);
        m3::Parser backParser;
        const m3::Model back = backParser.parse(std::span<const u8>(written.data(), written.size()));
        CHECK(back.getVersion() == (heroes ? 30 : 29));

        if (!outDir.empty()) {
            const std::filesystem::path folder = io::FsPathFromUtf8(outDir);
            std::filesystem::create_directories(folder);
            const std::string stem = options.documentName;
            std::ofstream(folder / io::FsPathFromUtf8(stem + ".wem"), std::ios::binary)
                .write(reinterpret_cast<const char*>(saved.data()), static_cast<std::streamsize>(saved.size()));
            std::ofstream(folder / io::FsPathFromUtf8(stem + ".m3"), std::ios::binary)
                .write(reinterpret_cast<const char*>(written.data()), static_cast<std::streamsize>(written.size()));
            // And the shipped file, for G-S3b's drags.
            std::ofstream(folder / io::FsPathFromUtf8(stem + ".shipped.m3"), std::ios::binary)
                .write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        }

        // The census's comparison, every claimed kind the same; and the
        // editor's rules, none broken that the shipped file keeps.
        const m3::Model expected = Expected(original, externals);
        for (usize k = 0; k < static_cast<usize>(Kind::Count); ++k) {
            const Kind kind = static_cast<Kind>(k);
            if (kind == Kind::Rules || std::find(kClaimed.begin(), kClaimed.end(), kind) == kClaimed.end())
                continue;
            std::string was, now;
            if (kind == Kind::M3a) {
                // Each attached file's containers, as the census reads them.
                std::map<std::string, usize> seenBack;
                for (const m3::Sequence& sequence : original.sequences)
                    ++seenBack[sequence.name];
                for (const m3::Model& external : externals) {
                    std::vector<std::string> names;
                    for (const m3::Sequence& sequence : external.sequences)
                        names.push_back(sequence.name);
                    std::map<std::string, usize> seenOwn;
                    was += LayoutOf(external, names, seenOwn);
                    now += LayoutOf(back, names, seenBack);
                }
            } else {
                was = Signature(expected, kind, original.sequences.size(), original);
                now = Signature(back, kind, original.sequences.size(), original);
            }
            const Verdict verdict = Compare(was, now);
            if (verdict != Verdict::Absent && verdict != Verdict::Same)
                std::printf("[entry] %s %s %s\n%s\n", want.label, kKindNames[k],
                            kVerdictNames[static_cast<usize>(verdict)], FirstDifference(was, now).c_str());
            CAPTURE(kKindNames[k]);
            CHECK((verdict == Verdict::Absent || verdict == Verdict::Same));
        }
        std::vector<std::string> shipped;
        for (const m3::EditorRuleFailure& failure : m3::CheckEditorRules(original, engine))
            shipped.push_back(failure.message);
        const auto keepsTheRules = [&](const m3::Model& model) {
            for (const m3::EditorRuleFailure& failure : m3::CheckEditorRules(model, engine)) {
                if (std::find(shipped.begin(), shipped.end(), failure.message) != shipped.end())
                    continue;
                CAPTURE(failure.rule, failure.message);
                CHECK(false);
            }
        };
        keepsTheRules(*exported.model);

        // S4: a new alpha channel on the first Standard material's diffuse,
        // 1 at the start of the first clip and 0 from half way, plays in the
        // file.
        const wem::ProfileMaterialSet* set = reread->models[0].setFor(profile);
        u32 standardSlot = wem::kInvalidIndex;
        for (u32 s = 0; set && s < set->slotBindings.size() && standardSlot == wem::kInvalidIndex; ++s) {
            const u32 bound = set->slotBindings[s].byLook.empty() ? wem::kInvalidIndex : set->slotBindings[s].byLook[0];
            const auto* block =
                bound < set->materials.size() ? std::get_if<wem::native::M3Material>(&set->materials[bound].Native())
                                              : nullptr;
            const auto* standard = block ? std::get_if<wem::native::M3Standard>(&block->body) : nullptr;
            // A diffuse the game draws: an empty layer takes no channel.
            if (standard && standard->diffuseLayer && standard->diffuseLayer->mapAlpha.flags == 0 &&
                (standard->diffuseLayer->texturePath.c_str()[0] != '\0' ||
                 (static_cast<u32>(standard->diffuseLayer->flags) &
                  static_cast<u32>(wem::native::M3TextureLayerFlag::Color)) != 0))
                standardSlot = s;
        }
        if (standardSlot != wem::kInvalidIndex && !reread->clips.empty()) {
            wem::Document keyed = *reread;
            wem::Model& target = keyed.models[0];
            wem::AnimChannel channel;
            channel.id = target.animChannels.nextFreeId();
            channel.target.kind = wem::TrackTarget::Kind::MaterialLayer;
            channel.target.material.profile = profile;
            channel.target.material.slot = standardSlot;
            channel.target.sub = 0; // the diffuse, first of the stack
            channel.target.channel = wem::Channel::Alpha;
            channel.valueType = wem::geom::AttrType::F32;
            target.animChannels.add(channel);
            u32 clip = 0;
            while (clip < keyed.clips.size() && (keyed.clips[clip].model != 0 || keyed.clips[clip].duration <= 0.1f))
                ++clip;
            REQUIRE(clip < keyed.clips.size());
            // To the clip's end, as the editor keys a first key: a StarCraft
            // track loops at its own last one.
            const f32 half = keyed.clips[clip].duration * 0.5f;
            wem::SubTrack track;
            track.channel = channel.id;
            track.times = {0.0f, half, keyed.clips[clip].duration};
            for (const f32 alpha : {1.0f, 0.0f, 0.0f}) {
                const u8* raw = reinterpret_cast<const u8*>(&alpha);
                track.values.insert(track.values.end(), raw, raw + sizeof(alpha));
            }
            keyed.clips[clip].containers.front().subTracks.push_back(track);
            const io::M3ExportResult animated = io::ConvertWemToM3(keyed, exportOptions);
            REQUIRE(animated.ok());
            keepsTheRules(*animated.model);
            const std::vector<u8> file = m3::Writer().write(*animated.model);
            const std::shared_ptr<io::M3ModelAdapter> drawn =
                io::M3ModelAdapter::Load(ContentRef::FromPath("keyed.m3"), std::span<const u8>(file.data(), file.size()));
            REQUIRE(drawn);
            const u32 sequence = wem::M3ExportMapOf(keyed, profile).clipSequence[clip];
            REQUIRE(animated.model->materialMaps[standardSlot].materialType == m3::MaterialType::Standard);
            const i32 diffuse = io::M3UvTransformId(animated.model->materialMaps[standardSlot].materialIndex,
                                                    io::M3LayerSlot::Diffuse);
            const auto alphaAt = [&](f32 seconds) {
                ClipRef ref;
                ref.sequence = static_cast<i32>(sequence);
                ref.timeMs = static_cast<i32>(seconds * 1000.0f);
                ref.elapsedMs = ref.timeMs;
                PoseRequest request;
                request.clips = std::span<const ClipRef>(&ref, 1);
                const renderer::model::FrameState fs = drawn->Evaluate(request);
                for (const auto& entry : fs.layerMapAlphas)
                    if (entry.layerId == diffuse)
                        return entry.alpha;
                return -1.0f;
            };
            const f32 start = alphaAt(0.0f);
            const f32 middle = alphaAt(half);
            std::printf("[s4] %s: a new diffuse alpha on '%s' reads %.2f at the start and %.2f half way\n", want.label,
                        reread->models[0].materialSlots[standardSlot].c_str(), static_cast<double>(start),
                        static_cast<double>(middle));
            if (start < 0.0f) {
                // Where the new alpha went, when the file does not play it.
                const m3::Model& file3 = *animated.model;
                const m3::StandardMaterial& material =
                    file3.standardMaterials[file3.materialMaps[standardSlot].materialIndex];
                const u32 id = material.diffuseLayer ? material.diffuseLayer->mapAlpha.animId : 0;
                usize listed = 0, ours = 0;
                for (usize k = 0; k < file3.subTrackCollections.size(); ++k) {
                    const std::vector<u32>& ids = file3.subTrackCollections[k].animIds;
                    if (std::find(ids.begin(), ids.end(), id) == ids.end())
                        continue;
                    ++listed;
                    const std::vector<u32>& group = file3.animationGroups[sequence].subtrackIndices;
                    ours += std::find(group.begin(), group.end(), static_cast<u32>(k)) != group.end();
                }
                std::printf("[s4] %s: clip '%s' (flags %#x, %zu containers) is sequence %u '%s' (flags %#x); the "
                            "alpha's id %#x is in %zu STC(s), %zu of that sequence's\n",
                            want.label, keyed.clips[clip].name.c_str(), static_cast<u32>(keyed.clips[clip].flags),
                            keyed.clips[clip].containers.size(), sequence, file3.sequences[sequence].name.c_str(),
                            static_cast<u32>(file3.sequences[sequence].flags), id, listed, ours);
            }
            CHECK(start > 0.9f);
            CHECK(middle < 0.1f);
        }

        // S4.11: a texture animation added on that diffuse and dragged through
        // the tool's own gesture (moved, turned and scaled at once) plays in the
        // exported file as the matrix the tool draws.
        if (standardSlot != wem::kInvalidIndex && !reread->clips.empty()) {
            wem::Document tv = *reread;
            const edit::TvGame* game = edit::TvGameOf(profile);
            REQUIRE(game != nullptr);
            const std::vector<edit::TvLayer> layers = game->layers(tv, 0, profile, standardSlot);
            REQUIRE_FALSE(layers.empty());
            const u32 ordinal = layers.front().ordinal;
            // Added where the import made none.
            if (!edit::ResolveTvSubject(tv, 0, *game, profile, standardSlot, ordinal).HasFeature())
                REQUIRE_FALSE(edit::AddTextureAnimation(tv, 0, profile, standardSlot, ordinal).empty());
            const edit::TvSubject subject = edit::ResolveTvSubject(tv, 0, *game, profile, standardSlot, ordinal);
            REQUIRE(subject.HasFeature());
            u32 clip = 0;
            while (clip < tv.clips.size() && (tv.clips[clip].model != 0 || tv.clips[clip].duration <= 0.1f))
                ++clip;
            REQUIRE(clip < tv.clips.size());
            const u32 ms = edit::Milliseconds(tv.clips[clip].duration * 0.5f);
            edit::TvGesture gesture;
            const u8 tracks = edit::TvBit(edit::TvTrack::Translation) | edit::TvBit(edit::TvTrack::Rotation) |
                              edit::TvBit(edit::TvTrack::Scale);
            REQUIRE(edit::BeginTvGesture(tv, 0, *game, subject, clip, edit::PoseTime{clip, ms, static_cast<i32>(ms)}, ms,
                                         tracks, gesture)
                        .ok());
            const edit::TvValues values =
                game->scale(game->turn(game->move(gesture.press, Vector2f{0.2f, -0.1f}), 0.6f, game->centre()),
                            Vector2f{1.5f, 0.8f}, game->centre());
            edit::TrackTvGesture(tv, 0, *game, gesture, values, 0.6f);
            REQUIRE_FALSE(edit::EndTvGesture(tv, 0, gesture).empty());

            const io::M3ExportResult moved = io::ConvertWemToM3(tv, exportOptions);
            REQUIRE(moved.ok());
            keepsTheRules(*moved.model);
            const std::vector<u8> file = m3::Writer().write(*moved.model);
            const std::shared_ptr<io::M3ModelAdapter> drawn =
                io::M3ModelAdapter::Load(ContentRef::FromPath("tv.m3"), std::span<const u8>(file.data(), file.size()));
            REQUIRE(drawn);
            ClipRef ref;
            ref.sequence = static_cast<i32>(wem::M3ExportMapOf(tv, profile).clipSequence[clip]);
            ref.timeMs = static_cast<i32>(ms);
            ref.elapsedMs = ref.timeMs;
            PoseRequest request;
            request.clips = std::span<const ClipRef>(&ref, 1);
            const renderer::model::FrameState fs = drawn->Evaluate(request);
            const i32 id = io::M3UvTransformId(moved.model->materialMaps[standardSlot].materialIndex,
                                               io::M3LayerSlot::Diffuse);
            const wem::Matrix3x2f tool = game->matrix(values);
            f32 off = -1.0f;
            for (const auto& entry : fs.texAnimMatrices)
                if (entry.textureAnimId == id) {
                    off = 0.0f;
                    for (int c = 0; c < 3; ++c) {
                        const int at = c == 2 ? 3 : c;
                        off = std::max(off, std::abs(entry.row0[at] - tool.m[0][c]));
                        off = std::max(off, std::abs(entry.row1[at] - tool.m[1][c]));
                    }
                }
            std::printf("[s4.11] %s: a TVAnim drag on '%s' at %u ms of '%s' plays %s (off %.2e)\n", want.label,
                        tv.models[0].materialSlots[standardSlot].c_str(), ms, tv.clips[clip].name.c_str(),
                        off >= 0.0f ? "in the file" : "nowhere", static_cast<double>(off));
            CHECK(off >= 0.0f);
            CHECK(off < 1e-4f);
        }

        // S4.3: the layer's RGB add, keyed through the row the curve editor
        // lists, is the AnimRef the clip's container names.
        if (standardSlot != wem::kInvalidIndex && !reread->clips.empty()) {
            wem::Document added = *reread;
            const std::vector<edit::TrackRow> rows = edit::MaterialTracks(added, 0, profile, standardSlot);
            const auto row = std::find_if(rows.begin(), rows.end(), [](const edit::TrackRow& r) {
                return r.target.channel == wem::Channel::ColorAdd && r.target.sub == 0;
            });
            REQUIRE(row != rows.end());
            u32 clip = 0;
            while (clip < added.clips.size() && (added.clips[clip].model != 0 || added.clips[clip].duration <= 0.1f))
                ++clip;
            REQUIRE(clip < added.clips.size());
            REQUIRE(edit::CanKeyTrack(added, 0, clip, row->target).ok());
            const f32 rest = 0.0f, lit = 0.6f;
            edit::WriteTrackKey(added, 0, clip, row->target, row->type, edit::Milliseconds(added.clips[clip].duration * 0.5f),
                                BytesOf(lit), BytesOf(rest));
            const io::M3ExportResult out = io::ConvertWemToM3(added, exportOptions);
            REQUIRE(out.ok());
            keepsTheRules(*out.model);
            const m3::StandardMaterial& material =
                out.model->standardMaterials[out.model->materialMaps[standardSlot].materialIndex];
            REQUIRE(material.diffuseLayer.has_value());
            const u32 id = material.diffuseLayer->rgbAdd.animId;
            const u32 sequence = wem::M3ExportMapOf(added, profile).clipSequence[clip];
            bool named = false;
            for (const u32 stc : out.model->animationGroups[sequence].subtrackIndices)
                for (const u32 listed : out.model->subTrackCollections[stc].animIds)
                    named |= id != 0 && listed == id;
            std::printf("[s4.3] %s: an RGB add key on '%s' in '%s' %s\n", want.label,
                        added.models[0].materialSlots[standardSlot].c_str(), added.clips[clip].name.c_str(),
                        named ? "is in its container" : "is missing");
            CHECK(named);
        }

        // S4.9: every MADD's restore, as the view draws it, and the first one
        // that restores converted and exported.
        if (set) {
            u32 exact = 0, approximated = 0, refused = 0;
            u32 convert = wem::kInvalidIndex;
            for (u32 m = 0; m < set->materials.size(); ++m) {
                const auto* block = std::get_if<wem::native::M3Material>(&set->materials[m].Native());
                if (!block || !std::holds_alternative<wem::native::M3DataDriven>(block->body))
                    continue;
                const edit::MaddRestore restore = edit::RestoreMadd(*block);
                exact += restore.state == edit::MaddRestore::State::Exact;
                approximated += restore.state == edit::MaddRestore::State::Approximated;
                refused += restore.state == edit::MaddRestore::State::Refused;
                if (restore.state != edit::MaddRestore::State::Refused && convert == wem::kInvalidIndex)
                    convert = m;
            }
            if (exact + approximated + refused > 0)
                std::printf("[s4] %s: MADD restores %u exact, %u approximated, %u refused\n", want.label, exact,
                            approximated, refused);
            if (convert != wem::kInvalidIndex) {
                wem::Document converted = *reread;
                std::string why;
                const edit::MaterialValueEdit made = edit::ConvertMaddToStandard(converted, 0, profile, convert, &why);
                CAPTURE(why);
                REQUIRE_FALSE(made.empty());
                const io::M3ExportResult standard = io::ConvertWemToM3(converted, exportOptions);
                REQUIRE(standard.ok());
                CHECK(standard.model->standardMaterials.size() > exported.model->standardMaterials.size());
                CHECK(standard.model->dataDrivenMaterials.size() < exported.model->dataDrivenMaterials.size());
                keepsTheRules(*standard.model);
            }
        }

        // S6, on the document as Edit Mode holds it.
        edit::EditSession session(wem::Document(*reread), profile);
        wem::Document& doc = session.Document();
        const wem::NodeTree& nodes = doc.models[0].nodes;
        const auto exportNow = [&] {
            const io::M3ExportResult out = io::ConvertWemToM3(doc, exportOptions);
            REQUIRE(out.ok());
            keepsTheRules(*out.model);
            return m3::Writer().write(*out.model);
        };
        const auto parsed = [](const std::vector<u8>& file) {
            m3::Parser parser;
            return parser.parse(std::span<const u8>(file.data(), file.size()));
        };

        // S6.7: each clip an .m3a supplied names its file.
        if (attached > 0) {
            usize named = 0;
            for (const wem::Clip& clip : doc.clips)
                named += clip.native.value("external", 0) != 0 && !clip.native.text("external").empty();
            std::printf("[s6] %s: %zu clip(s) name their .m3a\n", want.label, named);
            CHECK(named > 0);
        }

        // S6.1: a split clip, folded into its sets, and a rotation one of its
        // sets keys at three keys or more.
        u32 split = wem::kInvalidIndex, turned = wem::kInvalidIndex, turnedChannel = 0;
        for (u32 c = 0; c < doc.clips.size() && split == wem::kInvalidIndex; ++c) {
            if (doc.clips[c].model != 0 || doc.clips[c].trackSets.empty() || doc.clips[c].containers.size() != 1)
                continue;
            for (const wem::SubTrack& track : doc.clips[c].containers[0].subTracks) {
                const wem::AnimChannel* channel = doc.models[0].animChannels.find(track.channel);
                bool inSet = false;
                for (const wem::ClipTrackSet& use : doc.clips[c].trackSets)
                    inSet |= use.set < doc.models[0].trackSets.size() &&
                             doc.models[0].trackSets[use.set].contains(track.channel);
                if (inSet && channel && channel->target.kind == wem::TrackTarget::Kind::Node &&
                    channel->target.channel == wem::Channel::Rotation && track.times.size() >= 3 &&
                    track.values.size() >= 3 * sizeof(Quaternion)) {
                    split = c;
                    turned = channel->target.node;
                    turnedChannel = channel->id;
                    break;
                }
            }
        }
        if (split != wem::kInvalidIndex) {
            const std::vector<u8> before = exportNow();
            const wem::SubTrack& track = *doc.clips[split].containers[0].find(turnedChannel);
            const u32 ms = edit::Milliseconds(track.times[1]);
            Quaternion was;
            std::memcpy(&was, track.values.data() + sizeof(Quaternion), sizeof(Quaternion));
            const Quaternion now = was * Quaternion::from_axis_angle(Vector3f{0, 0, 1}, 0.25f);
            REQUIRE(edit::CanKey(doc, 0, split, turned, edit::kTrsRotation).ok());
            edit::WriteKey(doc, 0, split, turned, edit::kTrsRotation, ms, BytesOf(now), BytesOf(was));
            const std::vector<u8> after = exportNow();
            usize differ = 0, first = after.size(), last = 0;
            if (after.size() == before.size())
                for (usize i = 0; i < after.size(); ++i)
                    if (after[i] != before[i]) {
                        ++differ;
                        first = std::min(first, i);
                        last = i;
                    }
            std::printf("[s6] %s: one key on '%s' at %u ms of '%s' (%zu sets): %zu vs %zu bytes, %zu differ over %zu\n",
                        want.label, nodes.nodes[turned].name.c_str(), ms, doc.clips[split].name.c_str(),
                        doc.clips[split].trackSets.size(), after.size(), before.size(), differ,
                        differ ? last - first + 1 : 0);
            CHECK(after.size() == before.size());
            CHECK(differ > 0);
            CHECK(last - first < sizeof(Quaternion));
        }

        // S6.3: a channel a clip kept as authored keys nowhere, keyed into its
        // second container, comes back there.
        u32 kept = wem::kInvalidIndex;
        for (u32 c = 0; c < doc.clips.size() && kept == wem::kInvalidIndex; ++c)
            if (doc.clips[c].model == 0 && doc.clips[c].containers.size() >= 2 && doc.clips[c].duration > 0.1f)
                kept = c;
        if (kept != wem::kInvalidIndex) {
            const u32 ms = edit::Milliseconds(doc.clips[kept].duration * 0.5f);
            u32 scaled = wem::kInvalidIndex;
            for (u32 n = 0; n < nodes.size() && scaled == wem::kInvalidIndex; ++n)
                if (nodes.nodes[n].kind == wem::NodeKind::Bone && Holder(doc, doc.clips[kept], n, wem::Channel::Scale) < 0 &&
                    edit::CanKey(doc, 0, kept, n, edit::kTrsScale).ok())
                    scaled = n;
            REQUIRE(scaled != wem::kInvalidIndex);
            edit::WriteKey(doc, 0, kept, scaled, edit::kTrsScale, ms, BytesOf(Vector3f{1.2f, 1.2f, 1.2f}),
                           BytesOf(Vector3f{1, 1, 1}), false, 1);
            CHECK(Holder(doc, doc.clips[kept], scaled, wem::Channel::Scale) == 1);
            const std::vector<u8> layered = exportNow();
            const std::shared_ptr<io::M3ModelAdapter> again = io::M3ModelAdapter::Load(
                ContentRef::FromPath("layered.m3"), std::span<const u8>(layered.data(), layered.size()));
            REQUIRE(again);
            io::WemExportResult reentered = io::ExportModelToWem(*again, &provider, options);
            REQUIRE(reentered.ok());
            const wem::Document& back2 = *reentered.document;
            u32 clipBack = wem::kInvalidIndex, nodeBack = wem::kInvalidIndex;
            for (u32 c = 0; c < back2.clips.size(); ++c)
                if (back2.clips[c].name == doc.clips[kept].name)
                    clipBack = c;
            for (u32 n = 0; n < back2.models[0].nodes.size(); ++n)
                if (back2.models[0].nodes.nodes[n].name == nodes.nodes[scaled].name)
                    nodeBack = n;
            REQUIRE(clipBack != wem::kInvalidIndex);
            REQUIRE(nodeBack != wem::kInvalidIndex);
            const i32 holder = Holder(back2, back2.clips[clipBack], nodeBack, wem::Channel::Scale);
            std::printf("[s6] %s: '%s' scale keyed into '%s' of '%s', back in container %d '%s'\n", want.label,
                        nodes.nodes[scaled].name.c_str(), doc.clips[kept].containers[1].name.c_str(),
                        doc.clips[kept].name.c_str(), holder,
                        holder >= 0 ? back2.clips[clipBack].containers[static_cast<usize>(holder)].name.c_str() : "-");
            REQUIRE(holder >= 0);
            CHECK(back2.clips[clipBack].containers[static_cast<usize>(holder)].name ==
                  doc.clips[kept].containers[1].name);
        }

        // S6.4: the SEQS flags through the dialog's command, both ways, on
        // the first clip.
        u32 flagged = wem::kInvalidIndex;
        for (u32 c = 0; c < doc.clips.size() && flagged == wem::kInvalidIndex; ++c)
            if (doc.clips[c].model == 0 && !wem::hasFlag(doc.clips[c].flags, wem::ClipFlags::AutoPlay))
                flagged = c;
        if (flagged != wem::kInvalidIndex) {
            const edit::commands::CommandSpec* spec = edit::commands::Registry().Get("clip_sc2");
            REQUIRE(spec != nullptr);
            edit::commands::CommandContext context{session};
            const std::string handle = session.Handles().HandleOf(edit::HandleKind::Clip, flagged);
            const u32 sequence = wem::M3ExportMapOf(doc, profile).clipSequence[flagged];
            const auto flagsAfter = [&](bool on) {
                const std::string text = std::string(R"({"clip":")") + handle + R"(","always_global":)" +
                                         (on ? "true" : "false") + R"(,"global_in_previewer":)" +
                                         (on ? "true" : "false") + "}";
                const edit::commands::json::ParseResult args = edit::commands::json::Parse(text);
                REQUIRE(args.ok());
                const edit::commands::CommandResult result = spec->run(context, *args.value);
                CAPTURE(result.error);
                REQUIRE(result.ok);
                const m3::Model out = parsed(exportNow());
                REQUIRE(sequence < out.sequences.size());
                return static_cast<u32>(out.sequences[sequence].flags);
            };
            const u32 set = flagsAfter(true);
            const u32 cleared = flagsAfter(false);
            std::printf("[s6] %s: SEQS flags of '%s' %#x set, %#x cleared\n", want.label,
                        doc.clips[flagged].name.c_str(), set, cleared);
            CHECK((set & 0xAu) == 0xAu);
            CHECK((cleared & 0xAu) == 0u);
        }

        // S6.6: a camera's rotation key exports on the bone CAM_ rides.
        u32 camera = wem::kInvalidIndex;
        for (u32 n = 0; n < nodes.size() && camera == wem::kInvalidIndex; ++n)
            if (nodes.nodes[n].kind == wem::NodeKind::Camera)
                camera = n;
        if (camera != wem::kInvalidIndex) {
            u32 clip = wem::kInvalidIndex;
            for (u32 c = 0; c < doc.clips.size(); ++c) {
                if (doc.clips[c].model != 0 || doc.clips[c].duration <= 0.1f)
                    continue;
                if (clip == wem::kInvalidIndex || Holder(doc, doc.clips[c], camera, wem::Channel::Rotation) < 0)
                    clip = c;
                if (Holder(doc, doc.clips[c], camera, wem::Channel::Rotation) < 0)
                    break;
            }
            REQUIRE(clip != wem::kInvalidIndex);
            const bool keyedBefore = Holder(doc, doc.clips[clip], camera, wem::Channel::Rotation) >= 0;
            REQUIRE(edit::CanKey(doc, 0, clip, camera, edit::kTrsRotation).ok());
            const u32 ms = edit::Milliseconds(doc.clips[clip].duration * 0.5f);
            edit::WriteKey(doc, 0, clip, camera, edit::kTrsRotation, ms,
                           BytesOf(Quaternion::from_axis_angle(Vector3f{0, 0, 1}, 0.5f)), BytesOf(Quaternion{0, 0, 0, 1}));
            CHECK(Holder(doc, doc.clips[clip], camera, wem::Channel::Rotation) >= 0);
            const m3::Model out = parsed(exportNow());
            const wem::M3ExportMap map = wem::M3ExportMapOf(doc, profile);
            REQUIRE(camera < map.nodeBone.size());
            const u32 bone = map.nodeBone[camera];
            REQUIRE(bone < out.bones.size());
            // The record rides the bone the key moves.
            bool rides = false;
            for (const m3::Camera& cam : out.cameras)
                rides |= std::string(cam.name.c_str()) == nodes.nodes[camera].name && cam.boneIndex == bone;
            const u32 sequence = map.clipSequence[clip];
            REQUIRE(sequence < out.animationGroups.size());
            bool inClip = false;
            for (const u32 stc : out.animationGroups[sequence].subtrackIndices)
                if (stc < out.subTrackCollections.size())
                    for (const u32 id : out.subTrackCollections[stc].animIds)
                        inClip |= out.bones[bone].rotation.isAnimated() && id == out.bones[bone].rotation.animId;
            std::printf("[s6] %s: camera '%s' on bone '%s', a rotation key in '%s' (%s before): %s\n", want.label,
                        nodes.nodes[camera].name.c_str(), out.bones[bone].name.c_str(), doc.clips[clip].name.c_str(),
                        keyedBefore ? "keyed" : "unkeyed", inClip ? "in its STC" : "missing");
            CHECK(rides);
            CHECK(inClip);
        }
    }
}
