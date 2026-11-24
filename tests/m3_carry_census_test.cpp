// ============================================================================
// The carry census (EDIT_MODE_SC2_PROFILE_PLAN.md S0.1): what a shipped .m3
// keeps on its way through WEM and back out, written as Export writes it.
//
// Hidden, by hand, against the installs: every .m3 of one game's storage is
// parsed, imported with that game's profile, saved as .wem and read back, then
// exported at the version the game reads (29 or 30) and parsed again. Each
// kind of record is compared, original against export, and counted as same,
// differs, lost or gained. A kind a phase has claimed (`kClaimed`) fails the
// case when it is not the same.
//
// WDX_M3_CARRY_GAME is `sc2` (the default) or `heroes`. WDX_M3_CARRY_LIMIT
// caps the models read, WDX_M3_CARRY_FILTER keeps paths containing it,
// WDX_M3_CARRY_SHARD (`i/n`) reads every n-th from the i-th, WDX_M3_CARRY_OUT
// names a CSV of one row per file and kind, and WDX_M3_CARRY_DUMP=<kind>
// prints that kind's records for every file that has them (S1.0's leads);
// `events` prints every shipped event key, `.m3a` files too, and skips the trip.
// WDX_M3_CARRY_RESET=1 writes every material's block back unchanged through
// `setMaterialBlock` before the export (S4's census arm): the claimed
// material kinds must still come back the same. WDX_M3_CARRY_EDIT=1 changes
// one field of every record of each kind S7's forms edit, where those forms
// write it, and the same field of the expected file (S7's census arm): only
// that field may differ from the shipped one. WDX_M3_CARRY_EDITING=1 imports
// laid out as Edit Mode enters (`wem::M3ImportOptions`): the claimed kinds must
// still come back the same. WDX_M3_CARRY_RESCALE=<factor> rescales each
// imported document (`wem::RescaleDocument`), exports it, imports the export
// and says, per record field, what each value was multiplied by
// (EDIT_MODE_SC2_SCENE_TOOLS_DESIGN.md §6): the fields that move must be the
// length table's, a length by the factor, a squared one by its square.
// ============================================================================

#include "io/file_content_provider.h"
#include "io/wem/wem_export.h"
#include "renderer/profiles/sc2_heroes/sc2_model_catalog.h"

#include "m3_carry_compare.h"

#include <whiteout/models/m3/engine_compat.h>
#include <whiteout/models/m3/parser.h>
#include <whiteout/models/m3/writer.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/parser.h>
#include <whiteout/models/wem/retarget.h>
#include <whiteout/models/wem/writer.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;

namespace {

using namespace m3carry;

struct Totals {
    std::array<std::array<u32, static_cast<usize>(Verdict::Count)>, static_cast<usize>(Kind::Count)> counts{};
    u32 files = 0, unread = 0, failed = 0;
};

/// The chunks of an MD34 file that hold a 4-aligned copy of @p id, past the
/// id lists themselves (`U32_`): which record an animId belongs to.
std::string OwnersOf(const std::vector<u8>& bytes, u32 id) {
    const auto word = [&](usize at) {
        u32 v = 0;
        if (at + 4 <= bytes.size())
            std::memcpy(&v, bytes.data() + at, 4);
        return v;
    };
    struct Entry {
        u32 offset;
        std::string tag;
    };
    std::vector<Entry> entries;
    const u32 indexOffset = word(4), indexCount = word(8);
    for (u32 i = 0; i < indexCount; ++i) {
        const usize at = indexOffset + 16ull * i;
        if (at + 16 > bytes.size())
            break;
        std::string tag(reinterpret_cast<const char*>(bytes.data() + at), 4);
        std::reverse(tag.begin(), tag.end());
        entries.push_back({word(at + 4), tag});
    }
    std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) { return a.offset < b.offset; });
    std::map<std::string, u32> found;
    for (usize at = 0; at + 4 <= std::min<usize>(bytes.size(), indexOffset); at += 4) {
        if (word(at) != id)
            continue;
        auto it = std::upper_bound(entries.begin(), entries.end(), static_cast<u32>(at),
                                   [](u32 v, const Entry& e) { return v < e.offset; });
        if (it == entries.begin())
            continue;
        const std::string& tag = std::prev(it)->tag;
        if (tag != "U32_")
            ++found[tag];
    }
    std::string out;
    for (const auto& [tag, count] : found)
        out += (out.empty() ? "" : ",") + tag + (count > 1 ? "x" + std::to_string(count) : "");
    return out.empty() ? "?" : out;
}

/// Every float a mirror or a payload holds, by field path, through its own
/// `reflect`; list indices are kept, for pairing, and dropped for the tally.
struct Flatten {
    std::string prefix;
    std::map<std::string, f64>& out;

    template <class U>
    Flatten& field(const char* name, U& value) {
        visit(name, value);
        return *this;
    }
    template <class U, class F>
    Flatten& fieldOr(const char* name, U& value, F&&) {
        visit(name, value);
        return *this;
    }
    template <class U>
    Flatten& optional(const char* name, std::optional<U>& value) {
        if (value)
            visit(name, *value);
        return *this;
    }
    template <class U>
    Flatten& inlineList(const char* name, std::vector<U>& values) {
        for (usize i = 0; i < values.size(); ++i)
            visit((std::string(name) + "[" + std::to_string(i) + "]").c_str(), values[i]);
        return *this;
    }
    Flatten& since(u32) {
        return *this;
    }

    template <class U>
    void visit(const char* name, U& value) {
        const std::string at = prefix + name;
        if constexpr (std::is_same_v<U, f32>) {
            out[at] = value;
        } else if constexpr (std::is_same_v<U, Vector2f>) {
            out[at + ".x"] = value.x;
            out[at + ".y"] = value.y;
        } else if constexpr (std::is_same_v<U, Vector3f>) {
            out[at + ".x"] = value.x;
            out[at + ".y"] = value.y;
            out[at + ".z"] = value.z;
        } else if constexpr (std::is_same_v<U, Matrix44f>) {
            for (int r = 0; r < 4; ++r)
                for (int c = 0; c < 4; ++c)
                    out[at + "." + std::to_string(r) + std::to_string(c)] = value.data[r][c];
        } else if constexpr (requires(Flatten& f) { value.reflect(f); }) {
            Flatten inner{at + ".", out};
            value.reflect(inner);
        }
    }
};

/// The StarCraft II records of @p document as `record|field -> value`.
std::map<std::string, f64> RecordFields(wem::Document& document) {
    std::map<std::string, f64> out;
    wem::Model& model = document.models[0];
    const auto take = [&](const std::string& record, auto& value) {
        Flatten flatten{record + "|", out};
        flatten.visit("", value);
    };
    for (wem::Node& node : model.nodes.nodes) {
        const std::string& name = node.name;
        if (auto* light = std::get_if<wem::LightPayload>(&node.payload); light && light->sc2)
            take("LITE:" + name, *light->sc2);
        else if (auto* camera = std::get_if<wem::CameraPayload>(&node.payload); camera && camera->sc2)
            take("CAM_:" + name, *camera->sc2);
        else if (auto* projector = std::get_if<wem::ProjectorPayload>(&node.payload))
            take("PROJ:" + name, projector->record);
        else if (auto* hit = std::get_if<wem::CollisionPayload>(&node.payload); hit && hit->shape.sc2)
            take("SSGS:" + name, *hit->shape.sc2);
        else if (auto* attachment = std::get_if<wem::AttachmentPayload>(&node.payload))
            for (usize v = 0; v < attachment->sc2Volumes.size(); ++v)
                take("ATVL:" + name + "#" + std::to_string(v), attachment->sc2Volumes[v]);
        else if (auto* particle = std::get_if<wem::Sc2ParticleEmitterPayload>(&node.payload))
            take("PAR_:" + name, *particle);
        else if (auto* ribbon = std::get_if<wem::Sc2RibbonEmitterPayload>(&node.payload))
            take("RIB_:" + name, *ribbon);
        else if (auto* force = std::get_if<wem::ForceFieldPayload>(&node.payload))
            take("FOR_:" + name, *force);
        else if (auto* warp = std::get_if<wem::VertexWarpPayload>(&node.payload))
            take("WRP_:" + name, *warp);
        if (node.sc2ShadowBox)
            take("SHBX:" + name, *node.sc2ShadowBox);
    }
    for (usize m = 0; m < model.meshes.size(); ++m)
        for (usize b = 0; b < model.meshes[m].sc2Bounds.size(); ++b)
            take("MSEC:" + std::to_string(m) + "#" + std::to_string(b), model.meshes[m].sc2Bounds[b]);
    for (usize s = 0; s < model.poseStages.size(); ++s) {
        if (model.poseStages[s].legIk)
            take("IKJT:" + std::to_string(s), *model.poseStages[s].legIk);
        if (model.poseStages[s].turret)
            take("PATU:" + std::to_string(s), *model.poseStages[s].turret);
    }
    for (wem::ProfileMaterialSet& set : model.profileSets)
        for (usize m = 0; m < set.materials.size(); ++m)
            if (const auto* block = std::get_if<wem::native::M3Material>(&set.materials[m].Native())) {
                wem::native::M3Material copy = *block;
                std::visit([&](auto& body) { take("MAT:" + std::to_string(m), body); }, copy.body);
            }
    for (wem::Clip& clip : document.clips)
        if (clip.model == 0 && !wem::IsGlobalLoop(clip)) {
            f32 speed = wem::ClipMoveSpeed(clip);
            take("SEQS:" + clip.name, speed);
        }
    return out;
}

/// What each field was multiplied by, over every record and file.
struct RatioTally {
    std::map<std::string, std::map<std::string, u32>> byField;

    void Add(const std::map<std::string, f64>& was, const std::map<std::string, f64>& now, f64 factor) {
        for (const auto& [key, a] : was) {
            const auto found = now.find(key);
            if (found == now.end())
                continue;
            const f64 b = found->second;
            std::string field = key.substr(0, key.find(':')) + "." + key.substr(key.find('|') + 1);
            // A list's elements are one field.
            for (usize open = field.find('['); open != std::string::npos; open = field.find('[', open + 1)) {
                const usize close = field.find(']', open);
                if (close == std::string::npos)
                    break;
                field.erase(open + 1, close - open - 1);
            }
            ++byField[field][Ratio(a, b, factor)];
        }
    }

    static std::string Ratio(f64 a, f64 b, f64 factor) {
        const auto near = [](f64 x, f64 y) { return std::abs(x - y) <= 1e-4 * std::max({1.0, std::abs(x), std::abs(y)}); };
        // Rounding noise beside a zero is a zero, whatever its ratio.
        if (std::abs(a) < 1e-4 && std::abs(b) < 1e-4)
            return "0";
        if (near(b, a))
            return "1";
        for (const int power : {1, 2, -1, -2, 3})
            if (near(b, a * std::pow(factor, power)))
                return "k^" + std::to_string(power);
        return "other";
    }
};

std::vector<u32> AllIds(const m3::Model& model) {
    std::vector<u32> ids;
    for (const m3::SubTrackContainer& stc : model.subTrackCollections)
        ids.insert(ids.end(), stc.animIds.begin(), stc.animIds.end());
    std::sort(ids.begin(), ids.end());
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
    return ids;
}

} // namespace

/// S7's arm: one field of every record of each kind the setup forms edit,
/// changed in the document where the forms change it and in @p expected.
/// Counts the records changed by kind into @p edited.
void EditOneField(wem::Document& document, m3::Model& expected, std::map<std::string, u32>& edited) {
    for (wem::Node& node : document.models[0].nodes.nodes) {
        for (wem::Sc2Billboard& billboard : node.sc2Billboards) {
            billboard.cameraLookAt = !billboard.cameraLookAt;
            ++edited["bbsc"];
        }
        if (node.sc2ShadowBox) {
            node.sc2ShadowBox->height.initValue += 0.5f;
            ++edited["shbx"];
        }
        if (auto* shape = std::get_if<wem::CollisionPayload>(&node.payload);
            shape && shape->shape.hitTest == wem::Sc2HitTest::Fuzzy && shape->shape.sc2) {
            shape->shape.sc2->sizeZ += 0.5f;
            ++edited["ssgs"];
        }
        if (auto* attach = std::get_if<wem::AttachmentPayload>(&node.payload))
            for (wem::native::M3AttachmentVolume& volume : attach->sc2Volumes) {
                volume.sizeZ += 0.5f;
                ++edited["atvl"];
            }
        if (auto* projector = std::get_if<wem::ProjectorPayload>(&node.payload)) {
            projector->record.boxOffsetZTop.initValue += 0.5f;
            ++edited["proj"];
        }
        if (auto* light = std::get_if<wem::LightPayload>(&node.payload); light && light->sc2) {
            light->sc2->shadowLodCut += 1;
            ++edited["lite"];
        }
        if (auto* camera = std::get_if<wem::CameraPayload>(&node.payload); camera && camera->sc2) {
            camera->sc2->shadowClipDistance.initValue += 1.0f;
            ++edited["cam_"];
        }
    }
    for (wem::PoseStage& stage : document.models[0].poseStages) {
        if (stage.turret) {
            stage.turret->yawMax += 0.125f;
            ++edited["patu"];
        }
        if (stage.legIk) {
            stage.legIk->maxSpeed += 0.125f;
            ++edited["ikjt"];
        }
    }
    // The Physics workspace's (EDIT_MODE_SC2_PHYSICS_PLAN.md S8f): a body's
    // friction, a joint's limit and a cloth's stiffness.
    wem::PhysicsSet& physics = document.models[0].physics;
    for (wem::PhysicsBody& body : physics.bodies) {
        for (wem::PhysicsShape& shape : body.shapes)
            shape.material.friction += 0.125f;
        ++edited["phrb"];
    }
    for (wem::PhysicsJoint& joint : physics.joints) {
        joint.upper += 0.125f;
        ++edited["phyj"];
    }
    for (wem::Cloth& cloth : physics.cloths) {
        cloth.stretchStiffness += 0.125f;
        ++edited["phcl"];
    }
    for (m3::RigidBody& body : expected.rigidBodies)
        body.friction += 0.125f;
    for (m3::PhysicsJoint& joint : expected.physicsJoints)
        joint.limitMax += 0.125f;
    // A collider source, or a cage on no region, is no cloth of the import's.
    const usize regions = expected.divisions.empty() ? 0 : expected.divisions[0].regions.size();
    for (m3::ClothPhysics& cloth : expected.clothPhysics)
        if (!cloth.simEnabled.empty() && cloth.cageRegion < regions)
            cloth.stretchStiffness += 0.125f;
    for (m3::BillboardBehavior& billboard : expected.billboardBehaviors)
        billboard.cameraLookAt = billboard.cameraLookAt ? 0 : 1;
    for (m3::ShadowBox& box : expected.shadowBoxes)
        box.height.initValue += 0.5f;
    for (m3::HitTestShape& shape : expected.fuzzyHitTestObjects)
        shape.sizeZ += 0.5f;
    for (m3::AttachmentVolume& volume : expected.attachmentVolumes)
        volume.sizeZ += 0.5f;
    for (m3::Projector& projector : expected.projections)
        projector.boxOffsetZTop.initValue += 0.5f;
    for (m3::Light& light : expected.lights)
        light.shadowLodCut += 1;
    for (m3::Camera& camera : expected.cameras)
        camera.shadowClipDistance.initValue += 1.0f;
    for (m3::TurretBehavior& turret : expected.turretBehaviors)
        turret.yawMax += 0.125f;
    for (m3::IKJoint& joint : expected.ikJoints)
        joint.maxSpeed += 0.125f;
}

TEST_CASE("a shipped .m3 comes back out of WEM as it went in", "[.m3-carry]") {
    const bool heroes = Lower(Env("WDX_M3_CARRY_GAME")) == "heroes";
    const u32 limit = Env("WDX_M3_CARRY_LIMIT").empty() ? ~0u : std::atoi(Env("WDX_M3_CARRY_LIMIT").c_str());
    const std::string filter = Lower(Env("WDX_M3_CARRY_FILTER"));
    const std::string dump = Lower(Env("WDX_M3_CARRY_DUMP"));
    const bool reset = Env("WDX_M3_CARRY_RESET") == "1";
    const bool editOne = Env("WDX_M3_CARRY_EDIT") == "1";
    const f32 rescaleBy = Env("WDX_M3_CARRY_RESCALE").empty() ? 0.0f
                                                              : static_cast<f32>(std::atof(Env("WDX_M3_CARRY_RESCALE").c_str()));
    RatioTally ratios;
    // EDIT_MODE_SC2_EFFECTS_PLAN.md X0 L6's dry run: every shipped system whose
    // stored local fallback is not its local mask over the model's own field
    // channels, and every one whose world fallback is not its world mask.
    const bool derive = Env("WDX_M3_CARRY_DERIVE") == "1";
    u32 derivedSystems = 0, derivedLocalMisses = 0, derivedWorldDiffers = 0;
    wem::M3ImportOptions layout;
    layout.foldRecordBones = layout.splitByMaterial = Env("WDX_M3_CARRY_EDITING") == "1";
    std::map<std::string, u32> edited;
    u32 shard = 0, shards = 1;
    if (const std::string named = Env("WDX_M3_CARRY_SHARD"); !named.empty())
        std::sscanf(named.c_str(), "%u/%u", &shard, &shards);
    shards = std::max(shards, 1u);

    // One game's root alone: both slots name it, and the builder keeps one.
    io::FileContentProvider provider;
    provider.SetGame(ProductId::Sc2);
    const std::string root = heroes ? provider.HotsPath() : provider.GamePath(ProductId::Sc2);
    REQUIRE(!root.empty());
    provider.SetInstallPath(root);
    provider.SetHotsInstallPath(root);
    REQUIRE(provider.HasCasc());
    for (const std::string& open : provider.OpenCascRoots())
        std::printf("[carry] storage %s\n", open.c_str());

    // WDX_M3_CARRY_LIST names a file of paths, one a line: a rerun of the
    // rows a CSV reported.
    std::vector<std::string> listed;
    if (const std::string list = Env("WDX_M3_CARRY_LIST"); !list.empty()) {
        if (std::FILE* in = std::fopen(list.c_str(), "rb")) {
            char line[1024];
            while (std::fgets(line, sizeof line, in)) {
                std::string path = line;
                while (!path.empty() && (path.back() == '\n' || path.back() == '\r'))
                    path.pop_back();
                if (!path.empty())
                    listed.push_back(Lower(path));
            }
            std::fclose(in);
        }
    }
    std::vector<std::string> paths;
    u32 candidate = 0;
    for (const std::string& path : provider.ListFiles("", true)) {
        if (!listed.empty() && std::find(listed.begin(), listed.end(), Lower(path)) == listed.end())
            continue;
        const std::string lower = Lower(path);
        const bool external = dump == "events" && lower.size() > 4 && lower.compare(lower.size() - 4, 4, ".m3a") == 0;
        if (lower.size() < 3 || (lower.compare(lower.size() - 3, 3, ".m3") != 0 && !external) ||
            (!filter.empty() && lower.find(filter) == std::string::npos))
            continue;
        if (candidate++ % shards == shard && paths.size() < limit)
            paths.push_back(path);
    }
    std::printf("[carry] %zu .m3 files (%s)\n", paths.size(), heroes ? "heroes" : "sc2");
    // `events`: the `.m3a` files in each folder.
    std::map<std::string, std::vector<std::string>> siblings;
    for (const std::string& path : paths)
        if (Lower(path).compare(Lower(path).size() - 1, 1, "a") == 0)
            siblings[path.substr(0, path.find_last_of('/') + 1)].push_back(path);

    renderer::profiles::sc2_heroes::Sc2ModelCatalog catalog;
    catalog.SetContentProvider(&provider);
    catalog.Prewarm();
    std::printf("[carry] the game data names animation files for %zu models\n", catalog.ModelCount());

    std::FILE* csv = nullptr;
    if (const std::string out = Env("WDX_M3_CARRY_OUT"); !out.empty()) {
        csv = std::fopen(out.c_str(), "wb");
        if (csv)
            std::fprintf(csv, "path,kind,verdict\n");
    }

    const wem::ProfileId profile = heroes ? wem::ProfileId::Heroes : wem::ProfileId::Sc2;
    const u32 version = heroes ? 30u : 29u;
    const wem::M3Converter converter;
    Totals totals;
    // How often the import declares each of S4.3's channels: a census of zero
    // would say nothing about them.
    std::map<std::string, u32> declared;
    std::map<std::string, u32> failures;
    const auto started = std::chrono::steady_clock::now();
    for (const std::string& path : paths) {
        const std::optional<std::vector<u8>> bytes = provider.ReadFile(path);
        if (!bytes || bytes->size() < 16) {
            ++totals.unread;
            continue;
        }
        m3::Parser parser;
        const m3::Model original = parser.parse(std::span<const u8>(bytes->data(), bytes->size()));
        if (original.getVersion() <= 0) {
            ++totals.unread;
            continue;
        }

        // `events`: every event key as shipped, `.m3a` files too, one tab-separated
        // line each, with no round trip: path, sequence, container, ms, name, type,
        // option, extra, rtt, unknown, bone, its name, its child count, the
        // attachment on it, and the transform (`I` when identity).
        if (dump == "events") {
            const auto text = [](std::string s) {
                while (!s.empty() && s.back() == '\0')
                    s.pop_back();
                return s;
            };
            std::vector<u32> children(original.bones.size(), 0);
            for (const m3::Bone& bone : original.bones)
                if (bone.parentIndex < children.size())
                    ++children[bone.parentIndex];
            for (usize s = 0; s < original.sequences.size(); ++s)
                for (const m3::SubTrackContainer* stc : ContainersOf(original, s))
                    for (const m3::AnimBlock<m3::Event>& block : stc->sdev)
                        for (usize k = 0; k < block.keys.size() && k < block.timestamps.size(); ++k) {
                            const m3::Event& e = block.keys[k];
                            std::string matrix;
                            bool identity = true;
                            for (int r = 0; r < 4; ++r)
                                for (int c = 0; c < 4; ++c) {
                                    identity = identity && e.transform.data[r][c] == (r == c ? 1.0f : 0.0f);
                                    matrix += (matrix.empty() ? "" : ",") + std::to_string(e.transform.data[r][c]);
                                }
                            // Beside it, the bone's inverse bind (IREF), to say what it is.
                            if (!identity && e.boneIndex < original.initialReference.size())
                                for (int r = 0; r < 4; ++r)
                                    for (int c = 0; c < 4; ++c)
                                        matrix += (r + c == 0 ? "|" : ",") +
                                                  std::to_string(original.initialReference[e.boneIndex].matrix.data[r][c]);
                            std::string attachment;
                            for (const m3::AttachmentPoint& point : original.attachmentPoints)
                                if (point.boneIndex == e.boneIndex)
                                    attachment = text(point.name);
                            std::printf("[evt]\t%s\t%s\t%s\t%d\t%s\t%u\t%s\t%u\t%u\t%08x\t%u\t%s\t%u\t%s\t%s\n",
                                        path.c_str(), text(original.sequences[s].name).c_str(), text(stc->name).c_str(),
                                        static_cast<int>(block.timestamps[k]), text(e.name).c_str(), e.eventType,
                                        text(e.optionString).c_str(), e.extraParameter, e.rttChannelIndex, e.unknown,
                                        e.boneIndex, text(BoneName(original, e.boneIndex)).c_str(),
                                        e.boneIndex < children.size() ? children[e.boneIndex] : 0u, attachment.c_str(),
                                        identity ? "I" : matrix.c_str());
                        }
            // The keys of every `.m3a` in the model's folder: the bone each names
            // in the `.m3a`, and in the model at that index and by that name.
            const std::string folder = path.substr(0, path.find_last_of('/') + 1);
            for (const std::string& external : siblings[folder]) {
                if (Lower(path).size() < 4 || Lower(path).compare(Lower(path).size() - 3, 3, ".m3") != 0)
                    break;
                const auto anim = provider.ReadFile(external);
                if (!anim || anim->empty())
                    continue;
                m3::Parser animParser;
                const m3::Model m3a = animParser.parse(std::span<const u8>(anim->data(), anim->size()));
                for (const m3::SubTrackContainer& stc : m3a.subTrackCollections)
                    for (const m3::AnimBlock<m3::Event>& block : stc.sdev)
                        for (const m3::Event& e : block.keys) {
                            if (e.boneIndex == 0xFFFFu)
                                continue;
                            const std::string named = text(BoneName(m3a, e.boneIndex));
                            int byName = -1;
                            for (usize b = 0; b < original.bones.size(); ++b)
                                if (text(original.bones[b].name) == named)
                                    byName = static_cast<int>(b);
                            std::printf("[evta]\t%s\t%s\t%s\t%u\t%s\t%s\t%d\n", path.c_str(), external.c_str(),
                                        text(e.name).c_str(), e.boneIndex, named.c_str(),
                                        text(BoneName(original, e.boneIndex)).c_str(), byName);
                        }
            }
            ++totals.files;
            continue;
        }

        if (derive) {
            u32 fields = 0;
            for (const m3::Force& force : original.forces)
                fields |= force.localChannels;
            const auto check = [&](const char* record, usize index, u16 local, u16 world, u16 localFallback,
                                   u16 worldFallback) {
                ++derivedSystems;
                const u16 derived = static_cast<u16>(local & fields);
                if (derived != localFallback) {
                    ++derivedLocalMisses;
                    std::printf("[carry] derive-local %s %s %zu: local %04x fields %04x derives %04x, stored %04x\n",
                                path.c_str(), record, index, local, fields, derived, localFallback);
                }
                if (world != worldFallback) {
                    ++derivedWorldDiffers;
                    std::printf("[carry] derive-world %s %s %zu: world %04x, stored fallback %04x\n", path.c_str(),
                                record, index, world, worldFallback);
                }
            };
            for (usize i = 0; i < original.particleEmitters.size(); ++i) {
                const m3::ParticleEmitter& p = original.particleEmitters[i];
                check("PAR_", i, p.localForces, p.worldForces, p.localForcesFallback, p.worldForcesFallback);
            }
            for (usize i = 0; i < original.ribbonEmitters.size(); ++i) {
                const m3::RibbonEmitter& r = original.ribbonEmitters[i];
                check("RIB_", i, r.localForces, r.worldForces, r.localForcesFallback, r.worldForcesFallback);
            }
        }

        // The import, as `ExportModelToWem` makes it: the storage's profile and
        // the animation files the game's data names for this model.
        wem::Result<wem::Document> imported = converter.fromM3(original, profile, layout);
        if (!imported.ok()) {
            ++failures["import"];
            ++totals.failed;
            continue;
        }
        wem::Document document = imported.take();
        for (const wem::AnimChannel& channel : document.models[0].animChannels.channels)
            if (channel.target.channel >= wem::Channel::ColorAdd && channel.target.channel < wem::Channel::Count)
                ++declared[wem::ToString(channel.target.channel)];
        std::vector<m3::Model> externals;
        for (const std::string& external : catalog.AnimationsFor(ContentRef::FromPath(path))) {
            if (const auto anim = provider.ReadFile(external); anim && !anim->empty()) {
                m3::Parser animParser;
                externals.push_back(animParser.parse(std::span<const u8>(anim->data(), anim->size())));
                (void)converter.mergeAnimation(document, 0, externals.back());
            }
        }

        if (reset) {
            const wem::ProfileMaterialSet* set = document.models[0].setFor(profile);
            for (u32 m = 0; set && m < set->materials.size(); ++m) {
                const auto* block = std::get_if<wem::native::M3Material>(&set->materials[m].Native());
                if (block && !converter.setMaterialBlock(document, {0, profile, m, *block}).ok)
                    ++failures["material reset"];
            }
        }

        m3::Model expected = Expected(original, externals);
        if (editOne)
            EditOneField(document, expected, edited);

        if (rescaleBy > 0.0f) {
            wem::Document scaled = document;
            if (!wem::RescaleDocument(scaled, rescaleBy).ok) {
                ++failures["rescale"];
                continue;
            }
            io::M3ExportOptions options;
            options.profile = profile;
            const io::M3ExportResult exported = io::ConvertWemToM3(scaled, options);
            if (!exported.ok()) {
                ++failures["rescale export: " + exported.error];
                continue;
            }
            const std::vector<u8> written = m3::Writer().write(*exported.model);
            m3::Parser backParser;
            const m3::Model back = backParser.parse(std::span<const u8>(written.data(), written.size()));
            wem::Result<wem::Document> again = converter.fromM3(back, profile, layout);
            if (!again.ok()) {
                ++failures["rescale reimport"];
                continue;
            }
            wem::Document reread = again.take();
            ratios.Add(RecordFields(document), RecordFields(reread), rescaleBy);
            ++totals.files;
            continue;
        }

        // Saved, read back, and exported as Export writes it.
        const std::vector<u8> saved = wem::Writer().write(document);
        std::optional<wem::Document> reread = wem::Parser().parse(std::span<const u8>(saved.data(), saved.size()));
        if (!reread) {
            ++failures["wem read"];
            ++totals.failed;
            continue;
        }
        io::M3ExportOptions options;
        options.profile = profile;
        const io::M3ExportResult exported = io::ConvertWemToM3(*reread, options);
        if (!exported.ok()) {
            ++failures["export: " + exported.error];
            ++totals.failed;
            continue;
        }
        const std::vector<u8> written = m3::Writer().write(*exported.model);
        m3::Parser backParser;
        const m3::Model back = backParser.parse(std::span<const u8>(written.data(), written.size()));
        if (back.getVersion() != static_cast<i32>(version))
            ++failures["export version"];
        ++totals.files;
        // `raw:TAG[:n]`: each TAG chunk of the shipped file as words, n per line
        // (S1.0's leads read records the parser may have the layout of wrong).
        if (dump.rfind("raw:", 0) == 0 && dump.size() >= 8) {
            std::string tag = dump.substr(4, 4);
            for (char& c : tag)
                c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
            const u32 perLine = dump.size() > 9 ? std::max(1, std::atoi(dump.c_str() + 9)) : 8;
            const auto word = [&](usize at) {
                u32 v = 0;
                if (at + 4 <= bytes->size())
                    std::memcpy(&v, bytes->data() + at, 4);
                return v;
            };
            const u32 indexOffset = word(4), indexCount = word(8);
            std::vector<std::pair<u32, u32>> offsets;
            for (u32 i = 0; i < indexCount; ++i)
                offsets.push_back({word(indexOffset + 16ull * i + 4), i});
            std::sort(offsets.begin(), offsets.end());
            for (u32 i = 0; i < indexCount; ++i) {
                const usize at = indexOffset + 16ull * i;
                std::string name(reinterpret_cast<const char*>(bytes->data() + at), 4);
                std::reverse(name.begin(), name.end());
                if (name != tag)
                    continue;
                const u32 offset = word(at + 4), count = word(at + 8), version = word(at + 12);
                u32 end = indexOffset;
                for (const auto& [o, index] : offsets)
                    if (o > offset) {
                        end = o;
                        break;
                    }
                std::printf("[carry] raw %s %s v%u x%u (%u bytes)\n", tag.c_str(), path.c_str(), version, count,
                            end - offset);
                for (u32 w = 0; offset + 4ull * w < end; ++w) {
                    if (w % perLine == 0)
                        std::printf("%s  %4u:", w ? "\n" : "", w);
                    std::printf(" %08x", word(offset + 4ull * w));
                }
                std::printf("\n");
            }
        }
        if (dump == "turret" && (!original.turretBehaviors.empty() || !original.ikJoints.empty())) {
            std::printf("[carry] turret %s\n", path.c_str());
            for (const m3::TurretBehavior& t : original.turretBehaviors)
                std::printf("    PATU bone %u %s main %u group %u yaw %u %.3f %.3f %.3f pitch %u %.3f %.3f %.3f u %.3f "
                            "%.3f off %.3f %.3f %.3f v%d\n",
                            t.boneIndex, BoneName(original, t.boneIndex).c_str(), t.useAsMainTurret, t.turretGroupId,
                            t.yawLimited, t.yawMin, t.yawMax, t.yawWeight, t.pitchLimited, t.pitchMin, t.pitchMax,
                            t.pitchWeight, t.unknown3, t.unknown4, t.mainBoneOffset.x, t.mainBoneOffset.y,
                            t.mainBoneOffset.z, t.getVersion());
            // The frame CTurretSolver aims in: forward, side and up rows, and
            // the rest and correction quaternions PreSolve composes.
            for (const m3::TurretBehavior& t : original.turretBehaviors) {
                const Matrix44f& m = t.transform;
                std::printf("      rows F %.3f %.3f %.3f | S %.3f %.3f %.3f | U %.3f %.3f %.3f | T %.3f %.3f %.3f  "
                            "A %.3f %.3f %.3f %.3f  B %.3f %.3f %.3f %.3f\n",
                            m.data[0][0], m.data[0][1], m.data[0][2], m.data[1][0], m.data[1][1], m.data[1][2],
                            m.data[2][0], m.data[2][1], m.data[2][2], m.data[3][0], m.data[3][1], m.data[3][2],
                            t.unknown1.x, t.unknown1.y, t.unknown1.z, t.unknown1.w, t.unknown2.x, t.unknown2.y,
                            t.unknown2.z, t.unknown2.w);
            }
            for (const m3::TriggerData& g : original.triggerData) {
                std::string list;
                for (u32 i : g.dataIndices)
                    list += " " + std::to_string(i);
                std::printf("    TRGD '%s' [%s ]\n", g.name.c_str(), list.c_str());
            }
            for (const m3::IKJoint& j : original.ikJoints)
                std::printf("    IKJT %u %s -> %u %s up %.3f down %.3f speed %.3f goal %.3f deps %zu\n", j.boneIndex1,
                            BoneName(original, j.boneIndex1).c_str(), j.boneIndex2,
                            BoneName(original, j.boneIndex2).c_str(), j.raycastUp, j.raycastDown, j.maxSpeed,
                            j.goalThreshold, j.dependents.size());
        }
        if (dump == "ssgs-fields") {
            for (const m3::Model* m : {&original, &back}) {
                std::printf("[carry] ssgs %s %s fuzzy %zu\n", m == &original ? "was" : "now", path.c_str(),
                            m->fuzzyHitTestObjects.size());
                const auto row = [&](const m3::HitTestShape& h) {
                    std::printf("    type %u bone %u size %.3f %.3f %.3f t %.3f %.3f %.3f verts %zu faces %zu v%d\n",
                                static_cast<u32>(h.shapeType), h.boneIndex, h.sizeX, h.sizeY, h.sizeZ,
                                h.transform.data[3][0], h.transform.data[3][1], h.transform.data[3][2],
                                h.vertexPositions.size(), h.faceIndices.size(), h.getVersion());
                };
                row(m->tightHitTestObject);
                for (const m3::HitTestShape& h : m->fuzzyHitTestObjects)
                    row(h);
            }
        }
        if (dump == "msec-fields") {
            for (const m3::Model* m : {&original, &back}) {
                std::printf("[carry] msec %s %s\n", m == &original ? "was" : "now", path.c_str());
                for (const m3::MeshDivision& d : m->divisions)
                    for (const m3::MeshSection& s : d.msec)
                        std::printf("    node %u [%u/%x id %08x u%d] min %.3f %.3f %.3f max %.3f %.3f %.3f r %.3f | null "
                                    "%.3f %.3f %.3f %.3f\n",
                                    s.nodeIndex, s.bounds.interpType, s.bounds.flags, s.bounds.animId, s.bounds.unused,
                                    s.bounds.initValue.min.x, s.bounds.initValue.min.y, s.bounds.initValue.min.z,
                                    s.bounds.initValue.max.x, s.bounds.initValue.max.y, s.bounds.initValue.max.z,
                                    s.bounds.initValue.radius, s.bounds.nullValue.min.x, s.bounds.nullValue.max.x,
                                    s.bounds.nullValue.max.z, s.bounds.nullValue.radius);
            }
        }
        if (dump == "lite-fields" && !original.lights.empty()) {
            const auto ref3 = [](const m3::AnimRef<Vector3f>& r) {
                char b[128];
                std::snprintf(b, sizeof b, "[%u/%x id %08x %.3f %.3f %.3f | %.3f %.3f %.3f u%d]", r.interpType, r.flags,
                              r.animId, r.initValue.x, r.initValue.y, r.initValue.z, r.nullValue.x, r.nullValue.y,
                              r.nullValue.z, r.unused);
                return std::string(b);
            };
            const auto ref1 = [](const m3::AnimRef<f32>& r) {
                char b[96];
                std::snprintf(b, sizeof b, "[%u/%x id %08x %.3f | %.3f u%d]", r.interpType, r.flags, r.animId,
                              r.initValue, r.nullValue, r.unused);
                return std::string(b);
            };
            for (const m3::Model* m : {&original, &back}) {
                std::printf("[carry] lite %s %s\n", m == &original ? "was" : "now", path.c_str());
                for (const m3::Light& l : m->lights)
                    std::printf("    type %u bone %u flags %x lod %u/%u end %.3f v%d\n      diff %s int %s\n      spec %s "
                                "smul %s\n      decay %s start %s hot %s fall %s\n",
                                static_cast<u32>(l.lightType), l.boneIndex, static_cast<u32>(l.flags), l.lodCut,
                                l.shadowLodCut, l.attenuationEnd, l.getVersion(), ref3(l.diffuseColor).c_str(),
                                ref1(l.intensityMultiplier).c_str(), ref3(l.specularColor).c_str(),
                                ref1(l.specularMultiplier).c_str(), ref1(l.decay).c_str(),
                                ref1(l.attenuationStart).c_str(), ref1(l.hotSpot).c_str(), ref1(l.falloff).c_str());
            }
        }
        if (dump == "att-fields" && !original.attachmentPoints.empty()) {
            for (const m3::Model* m : {&original, &back}) {
                std::printf("[carry] att %s %s addons %zu\n", m == &original ? "was" : "now", path.c_str(),
                            m->attachmentPointAddons.size());
                for (const m3::AttachmentPoint& a : m->attachmentPoints)
                    std::printf("    %08x %-28s bone %u %s v%d\n", a.unknown, a.name.c_str(), a.boneIndex,
                                BoneName(*m, a.boneIndex).c_str(), a.getVersion());
            }
        }
        // A material's first differing word, by name: which field moved.
        if (dump == "mat-words") {
            for (const m3::StandardMaterial& was : original.standardMaterials)
                for (const m3::StandardMaterial& now : back.standardMaterials) {
                    if (now.name != was.name)
                        continue;
                    const std::vector<u8> a = AloneBytes([&](m3::Model& m) { m.standardMaterials = {was}; });
                    const std::vector<u8> b = AloneBytes([&](m3::Model& m) { m.standardMaterials = {now}; });
                    if (a == b)
                        break;
                    usize at = 0;
                    while (at < a.size() && at < b.size() && a[at] == b[at])
                        ++at;
                    at &= ~usize(3);
                    const auto word = [](const std::vector<u8>& v, usize i) {
                        u32 w = 0;
                        if (i + 4 <= v.size())
                            std::memcpy(&w, v.data() + i, 4);
                        return w;
                    };
                    std::printf("[carry] mat-words %s '%s' v%d/%d sizes %zu/%zu at %zu: %08x %08x %08x | %08x %08x %08x\n",
                                path.c_str(), was.name.c_str(), was.getVersion(), now.getVersion(), a.size(), b.size(),
                                at, word(a, at), word(a, at + 4), word(a, at + 8), word(b, at), word(b, at + 4),
                                word(b, at + 8));
                    break;
                }
        }
        if (dump == "bbsc-fields" && !original.billboardBehaviors.empty()) {
            for (const m3::Model* m : {&original, &back}) {
                std::printf("[carry] bbsc %s %s\n", m == &original ? "was" : "now", path.c_str());
                for (const m3::BillboardBehavior& b : m->billboardBehaviors)
                    std::printf("    bone %u %s type %u look %u up %.3f %.3f %.3f %.3f fwd %.3f %.3f %.3f %.3f deps %zu "
                                "v%d\n",
                                b.boneIndex, BoneName(*m, b.boneIndex).c_str(), b.billboardType, b.cameraLookAt,
                                b.up.x, b.up.y, b.up.z, b.up.w, b.forward.x, b.forward.y, b.forward.z, b.forward.w,
                                b.dependents.size(), b.getVersion());
            }
        }
        // The rare records, and which MATM type names a volume noise material.
        if (dump == "rare" && (!original.volumeNoiseMaterials.empty() || !original.hairMaterials.empty() ||
                               !original.viewVolumes.empty() || !original.trailingModels.empty())) {
            std::string types;
            for (const m3::MaterialMap& map : original.materialMaps)
                types += " " + std::to_string(static_cast<u32>(map.materialType)) + ":" +
                         std::to_string(map.materialIndex);
            std::printf("[carry] rare %s VON_ %zu HAI_ %zu VVOL %zu TMD_ %zu MATM%s\n", path.c_str(),
                        original.volumeNoiseMaterials.size(), original.hairMaterials.size(),
                        original.viewVolumes.size(), original.trailingModels.size(), types.c_str());
        }
        // How a volume ties to its attachment, and whether a carrier record
        // has an offset of its own off its bone (S1.0).
        if (dump == "atvl" && !original.attachmentVolumes.empty())
            for (const m3::Model* m : {&original, &back}) {
                const m3::Model& model = *m;
                std::printf("[carry] atvl %s %s\n", m == &original ? "was" : "now", path.c_str());
                for (const m3::AttachmentPoint& point : model.attachmentPoints)
                    std::printf("    ATT_ %-24s bone %u %s\n", point.name.c_str(), point.boneIndex,
                                BoneName(model, point.boneIndex).c_str());
                for (usize v = 0; v < model.attachmentVolumes.size(); ++v) {
                    const m3::AttachmentVolume& volume = model.attachmentVolumes[v];
                    std::printf("    ATVL bone1 %u bone2 %u bone %u (%s) shape %u size %.3f %.3f %.3f t %.3f %.3f "
                                "%.3f addon %u/%u\n",
                                volume.bone1, volume.bone2, volume.boneIndex, BoneName(model, volume.boneIndex).c_str(),
                                static_cast<u32>(volume.shapeType), volume.sizeX, volume.sizeY, volume.sizeZ,
                                volume.transform.data[3][0], volume.transform.data[3][1], volume.transform.data[3][2],
                                v < model.attachmentVolumesAddon0.size() ? model.attachmentVolumesAddon0[v] : 0xFFFFu,
                                v < model.attachmentVolumesAddon1.size() ? model.attachmentVolumesAddon1[v] : 0xFFFFu);
                }
            }
        if (dump == "regn") {
            for (const m3::Model* m : {&original, &back})
                for (const m3::MeshDivision& division : m->divisions)
                    for (const m3::Region& region : division.regions) {
                        std::string palette;
                        for (u32 i = 0; i < region.boneLookupCount && region.firstBoneLookup + i < m->boneLookup.size();
                             ++i)
                            palette += " " + BoneName(*m, m->boneLookup[region.firstBoneLookup + i]).substr(0, 40);
                        std::erase(palette, '\0');
                        const auto bi = m->vertices.getBoneIndices();
                        const auto bw = m->vertices.getBoneWeights();
                        for (u32 v = region.firstVertex; v < region.firstVertex + std::min(region.vertexCount, 2u) &&
                                                         v < bi.size() && v < bw.size();
                             ++v)
                            palette += " [" + std::to_string(bi[v][0]) + "," + std::to_string(bi[v][1]) + " w" +
                                       std::to_string(bw[v][0]) + "," + std::to_string(bw[v][1]) + "]";
                        std::printf("[carry] regn %s verts %u+%u faces %u+%u pairs %u lookup %u+%u:%s\n",
                                    m == &original ? "was" : "now", region.firstVertex, region.vertexCount,
                                    region.firstIndex, region.indexCount, region.boneWeightPairs,
                                    region.firstBoneLookup, region.boneLookupCount, palette.c_str());
                    }
            const std::vector<std::array<u8, 4>> indices = original.vertices.getBoneIndices();
            const std::vector<std::array<u8, 4>> weights = original.vertices.getBoneWeights();
            for (const m3::MeshDivision& division : original.divisions)
                for (const m3::Region& region : division.regions) {
                    u32 outside = 0, heaviest = 0;
                    for (u32 v = region.firstVertex; v < region.firstVertex + region.vertexCount && v < indices.size();
                         ++v)
                        for (int k = 0; k < 4; ++k)
                            if (weights[v][k] > 0 && indices[v][k] >= region.boneLookupCount) {
                                ++outside;
                                heaviest = std::max<u32>(heaviest, weights[v][k]);
                            }
                    u32 lowest = ~0u, highest = 0;
                    for (u32 i = region.firstIndex; i < region.firstIndex + region.indexCount && i < division.faces.size();
                         ++i) {
                        lowest = std::min<u32>(lowest, division.faces[i]);
                        highest = std::max<u32>(highest, division.faces[i]);
                    }
                    std::printf("[carry] regn %s: verts %u+%u, faces %u+%u naming %u..%u, %u bones from %u, pairs %u/%u, "
                                "%u weights past the window (heaviest %u/255)\n",
                                path.c_str(), region.firstVertex, region.vertexCount, region.firstIndex,
                                region.indexCount, lowest, highest, region.boneLookupCount, region.firstBoneLookup,
                                region.boneWeightPairs, region.boneIndexPairs, outside, heaviest);
                }
        }
        if (dump == "bones") {
            const auto describe = [](const m3::Model& m) {
                std::string out = "model flags " + std::to_string(static_cast<u32>(m.flags)) + "\n";
                for (const m3::Bone& b : m.bones) {
                    char line[256];
                    std::snprintf(line, sizeof line, "    %-28s %6x  p %08x/%x r %08x/%x s %08x/%x v %08x/%x\n",
                                  b.name.c_str(), static_cast<u32>(b.flags), b.position.animId, b.position.flags,
                                  b.rotation.animId, b.rotation.flags, b.scale.animId, b.scale.flags,
                                  b.visibility.animId, b.visibility.flags);
                    out += line;
                }
                return out;
            };
            std::printf("[carry] bones %s\n  was: %s  now: %s", path.c_str(), describe(original).c_str(),
                        describe(back).c_str());
        }
        if (dump == "info") {
            const auto describe = [](const m3::Model& m) {
                std::string out = "v" + std::to_string(m.getVersion()) + " bones " + std::to_string(m.bones.size()) +
                                  " verts " + std::to_string(m.vertices.data.size()) + " div";
                for (const m3::MeshDivision& d : m.divisions)
                    out += " [faces " + std::to_string(d.faces.size()) + " regn " + std::to_string(d.regions.size()) +
                           " bat " + std::to_string(d.batches.size()) + " msec " + std::to_string(d.msec.size()) + "]";
                out += " mats " + std::to_string(m.materialMaps.size()) + " proj " +
                       std::to_string(m.projections.size()) + " seqs " + std::to_string(m.sequences.size()) +
                       " stc " + std::to_string(m.subTrackCollections.size());
                return out;
            };
            std::printf("[carry] info %s\n  was: %s\n  now: %s\n", path.c_str(), describe(original).c_str(),
                        describe(back).c_str());
        }

        // The rules the export breaks that the shipped file did not: a name
        // the shipped file already cut short is the game's own.
        const m3::Engine engine = heroes ? m3::Engine::HeroesOfTheStorm : m3::Engine::StarCraft2;
        std::vector<m3::EditorRuleFailure> broken = m3::CheckEditorRules(*exported.model, engine);
        {
            std::vector<std::string> shipped;
            for (const m3::EditorRuleFailure& failure : m3::CheckEditorRules(original, engine))
                shipped.push_back(failure.message);
            std::erase_if(broken, [&](const m3::EditorRuleFailure& failure) {
                return std::find(shipped.begin(), shipped.end(), failure.message) != shipped.end();
            });
        }
        for (usize k = 0; k < static_cast<usize>(Kind::Count); ++k) {
            const Kind kind = static_cast<Kind>(k);
            std::string was, now;
            if (kind == Kind::M3a) {
                // The model's own sequences come first in the export.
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
            } else if (kind == Kind::Rules) {
                was = "clean";
                now = "clean";
                for (const m3::EditorRuleFailure& failure : broken)
                    now += "|" + failure.rule + ": " + failure.message + "\n";
            } else {
                was = Signature(expected, kind, original.sequences.size(), original, &back);
                now = Signature(back, kind, original.sequences.size(), original, &back);
            }
            const Verdict verdict = Compare(was, now);
            ++totals.counts[k][static_cast<usize>(verdict)];
            if (csv && verdict != Verdict::Absent)
                std::fprintf(csv, "%s,%s,%s\n", path.c_str(), kKindNames[k], kVerdictNames[static_cast<usize>(verdict)]);
            if (dump == std::string(kKindNames[k]) + "-full" && verdict != Verdict::Absent &&
                verdict != Verdict::Same)
                std::printf("[carry] %s %s\n--- was\n%s\n--- now\n%s\n", kKindNames[k], path.c_str(), was.c_str(),
                            now.c_str());
            if (dump == kKindNames[k] && verdict != Verdict::Absent && verdict != Verdict::Same) {
                std::printf("[carry] %s %s %s\n%s\n", kKindNames[k], kVerdictNames[static_cast<usize>(verdict)],
                            path.c_str(), FirstDifference(was, now).c_str());
                if (kind == Kind::Ids) {
                    const std::vector<u32> before = AllIds(original), after = AllIds(back);
                    for (u32 id : before)
                        if (!std::binary_search(after.begin(), after.end(), id))
                            std::printf("  lost  %08x %s\n", id, OwnersOf(*bytes, id).c_str());
                    for (u32 id : after)
                        if (!std::binary_search(before.begin(), before.end(), id))
                            std::printf("  gained %08x %s\n", id, OwnersOf(written, id).c_str());
                }
            }
            const bool claimed = std::find(kClaimed.begin(), kClaimed.end(), kind) != kClaimed.end();
            if (claimed && verdict != Verdict::Absent && verdict != Verdict::Same) {
                CAPTURE(path, kKindNames[k], kVerdictNames[static_cast<usize>(verdict)]);
                CHECK(verdict == Verdict::Same);
            }
        }
    }
    if (csv)
        std::fclose(csv);

    const f64 seconds =
        std::chrono::duration<f64>(std::chrono::steady_clock::now() - started).count();
    std::printf("[carry] %u files in %.1f s (%.1f ms each), %u unread, %u failed\n", totals.files, seconds,
                totals.files ? 1000.0 * seconds / totals.files : 0.0, totals.unread, totals.failed);
    for (const auto& [why, count] : failures)
        std::printf("[carry]   failed: %s x%u\n", why.c_str(), count);
    for (const auto& [channel, count] : declared)
        std::printf("[carry]   declared: %s x%u\n", channel.c_str(), count);
    for (const auto& [kind, count] : edited)
        std::printf("[carry]   edited: %s x%u\n", kind.c_str(), count);
    // Every field a value of moved in, with how each moved.
    for (const auto& [field, counts] : ratios.byField) {
        if (counts.size() == 1 && (counts.count("1") || counts.count("0")))
            continue;
        std::string line;
        for (const auto& [ratio, count] : counts)
            line += " " + ratio + "x" + std::to_string(count);
        std::printf("[carry] rescale %-60s%s\n", field.c_str(), line.c_str());
    }
    if (derive)
        std::printf("[carry] derive: %u systems, %u whose local fallback is not the derivation, %u whose world "
                    "fallback is not the world mask\n",
                    derivedSystems, derivedLocalMisses, derivedWorldDiffers);
    std::printf("[carry] %-5s %8s %8s %8s %8s\n", "kind", "same", "differs", "lost", "gained");
    for (usize k = 0; k < static_cast<usize>(Kind::Count); ++k) {
        const auto& row = totals.counts[k];
        std::printf("[carry] %-5s %8u %8u %8u %8u\n", kKindNames[k], row[static_cast<usize>(Verdict::Same)],
                    row[static_cast<usize>(Verdict::Differs)], row[static_cast<usize>(Verdict::Lost)],
                    row[static_cast<usize>(Verdict::Gained)]);
    }
    REQUIRE(totals.files > 0);
}

/// EDIT_MODE_SC2_EFFECTS_PLAN.md §0.6: the SC2 effects gates' sample models,
/// written out of the storage as files (the check and the shots open files),
/// with the animations each one's effects emit in. WDX_SC2_SAMPLES_OUT names
/// the folder, `sc2-samples` under the working directory by default.
TEST_CASE("the SC2 effects samples come out of the storage", "[.sc2-effect-samples]") {
    struct Sample {
        const char* name;
        const char* file;
    };
    static constexpr Sample kSamples[] = {
        {"tychus", "marinetychus.m3"},
        {"dropship", "specialopsdropship.m3"},
        {"odin", "odinwrecked.m3"},
        // bubba's trails lay in none of its clips: swapped (plan §20, X8).
        {"geyser", "vespenegeyser.m3"},
        {"pistol", "ipistolad.m3"},
        {"smoke", "sm_terran07fx_smoke.m3"},
        {"corruptor", "corruptor_stetmann_coop.m3"},
        {"terran12", "sm_terran12fx.m3"},
        {"frigate", "protossfrigate.m3"},
        {"burrow", "lurker_stetmann_coop_burrowcharge.m3"},
        {"kerrigan", "smx1_kerriganupgradebackground.m3"},
        {"beam", "disruptorbeam.m3"},
        {"arcs", "electrical_arcs_protoss.m3"},
        {"crystal", "zeratulcrystalcharge.m3"},
        {"droppod", "smx1_droppodkorhalset.m3"},
        {"adjutant", "smx1_zergadjutant.m3"},
        // sm_terran17fx's collision children launch up with no gravity and
        // never land on the stage's ground: swapped (plan §20, X7).
        {"collide", "vipertongue.m3"},
        {"terran17", "sm_terran17fx.m3"},
        {"noise", "sm_terran05fx.m3"},
        {"forces", "sm_terran06cfx.m3"},
        // X8b's: a trail whose wave gets under four segments a cycle.
        {"coarse", "war3_levelupcaster.m3"},
    };
    std::string out = Env("WDX_SC2_SAMPLES_OUT");
    if (out.empty())
        out = "sc2-samples";
    std::filesystem::create_directories(out);

    io::FileContentProvider provider;
    provider.SetGame(ProductId::Sc2);
    const std::string root = provider.GamePath(ProductId::Sc2);
    REQUIRE(!root.empty());
    provider.SetInstallPath(root);
    provider.SetHotsInstallPath(root);
    REQUIRE(provider.HasCasc());

    std::map<std::string, std::string> found;
    for (const std::string& path : provider.ListFiles("", true)) {
        const std::string lower = Lower(path);
        const usize slash = lower.find_last_of("/\\");
        const std::string base = slash == std::string::npos ? lower : lower.substr(slash + 1);
        for (const Sample& sample : kSamples)
            if (base == sample.file && found.count(sample.file) == 0)
                found[sample.file] = path;
    }

    u32 written = 0;
    for (const Sample& sample : kSamples) {
        const auto at = found.find(sample.file);
        if (at == found.end()) {
            std::printf("[samples] %-9s %s: not in the storage\n", sample.name, sample.file);
            continue;
        }
        const std::optional<std::vector<u8>> bytes = provider.ReadFile(at->second);
        if (!bytes || bytes->empty()) {
            std::printf("[samples] %-9s %s: unread\n", sample.name, at->second.c_str());
            continue;
        }
        const std::string target = out + "/" + sample.file;
        if (std::FILE* file = std::fopen(target.c_str(), "wb")) {
            std::fwrite(bytes->data(), 1, bytes->size(), file);
            std::fclose(file);
            ++written;
        }
        m3::Parser parser;
        const m3::Model model = parser.parse(std::span<const u8>(bytes->data(), bytes->size()));
        // The animations whose containers key a system's emission, which is
        // the check's pick; "rest" when nothing keys it.
        const auto keyedIn = [&](std::initializer_list<u32> ids) {
            std::string names;
            for (usize s = 0; s < model.sequences.size(); ++s) {
                bool keyed = false;
                for (const m3::SubTrackContainer* stc : ContainersOf(model, s))
                    for (u32 id : ids)
                        keyed = keyed || (id != 0 && std::find(stc->animIds.begin(), stc->animIds.end(), id) !=
                                                         stc->animIds.end());
                if (keyed)
                    names += (names.empty() ? "" : ", ") + model.sequences[s].name;
            }
            return names.empty() ? std::string("rest") : names;
        };
        std::printf("[samples] %-9s %s (%zu PAR_, %zu PARC, %zu RIB_)\n", sample.name, at->second.c_str(),
                    model.particleEmitters.size(), model.particleEmitterCopies.size(), model.ribbonEmitters.size());
        for (usize i = 0; i < model.particleEmitters.size(); ++i) {
            const m3::ParticleEmitter& p = model.particleEmitters[i];
            std::printf("    PAR_ %zu %s: %s\n", i, BoneName(model, p.boneIndex).c_str(),
                        keyedIn({p.emissionRate.animId, p.squirtAmount.animId}).c_str());
        }
        for (usize i = 0; i < model.particleEmitterCopies.size(); ++i) {
            const m3::ParticleEmitterCopy& c = model.particleEmitterCopies[i];
            std::printf("    PARC %zu %s: %s\n", i, BoneName(model, c.boneIndex).c_str(),
                        keyedIn({c.emissionRate.animId, c.squirtAmount.animId}).c_str());
        }
        for (usize i = 0; i < model.ribbonEmitters.size(); ++i) {
            const m3::RibbonEmitter& r = model.ribbonEmitters[i];
            std::printf("    RIB_ %zu %s%s: %s\n", i, BoneName(model, r.boneIndex).c_str(),
                        r.splineRibbons.empty() ? "" : " (spline)", keyedIn({r.active.animId}).c_str());
        }
    }
    std::printf("[samples] %u of %zu written to %s\n", written, std::size(kSamples), out.c_str());
    CHECK(written == std::size(kSamples));
}
