// ============================================================================
// EDIT_MODE_PHYSICS_MODES_PLAN.md's gates on shipped models. Hidden, by hand,
// against the installs (Warcraft III, StarCraft II, Heroes of the Storm); each
// case prints what it measured for the plan's As built.
//
//   [.physics-bone-fit]       G-M2b: W1's thirteen bodies, one at a time from
//                             the pelvis out and from the hands in, are the same
//                             shapes on a classic and a Reforged Warcraft III
//                             figure and a StarCraft II one; Jaina's swing trail
//                             is in no bone's cloud.
//   [.physics-cloth-shipped]  M3: the HD Footman's loincloth, two flaps on a
//                             belt, by an Alt+double-click on each flap; a
//                             shipped hero's cape opens on Feel with no recipe
//                             rows.
//   [.physics-whole-model]    M4 (W5): a hero from its .m3, *The whole model*
//                             lets go of every body but the Static and exempt
//                             ones; *Let go* leaves those that follow their
//                             animation on it.
//   [.physics-own-bodies]     M5: a joint, a Setup and an Auto ragdoll over
//                             bones of no shipped body each leave the hero's own
//                             bodies exporting as before (PHRB compared).
//   [.physics-worker-cost]    M6: the game line's worker and the Report's on
//                             Jaina: each run's time, and the copy the main
//                             thread pays for both.
//
// WDX_PHYSICS_MODES_SC2_FIGURE names the StarCraft II figure (marine.m3) and
// WDX_PHYSICS_MODES_HEROES the heroes tried for bodies, comma-separated;
// WDX_PHYSICS_MODES_OUT a folder each model opened is copied to, an .m3 also as
// the .wem Edit Mode holds.
// ============================================================================

#include "edit/physics_cloth.h"
#include "edit/physics_create.h"
#include "edit/physics_fit.h"
#include "edit/physics_game_line.h"
#include "edit/physics_modes.h"
#include "edit/physics_ragdoll.h"
#include "edit/physics_test.h"
#include "io/file_content_provider.h"
#include "io/m3/m3_model_adapter.h"
#include "io/wem/wem_export.h"
#include "renderer/profiles/sc2_heroes/sc2_model_catalog.h"

#include <whiteout/models/m3/parser.h>
#include <whiteout/models/wem/anim/rests.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/nodes/tree.h>
#include <whiteout/models/wem/physics/cloth_cage.h>
#include <whiteout/models/wem/rigging/detect.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <tuple>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
namespace geom = ::whiteout::models::wem::geom;

namespace {

std::string Lower(std::string text) {
    for (char& c : text)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

std::string BaseName(const std::string& path) {
    const usize at = path.find_last_of("\\/:");
    return Lower(at == std::string::npos ? path : path.substr(at + 1));
}

std::vector<std::string> Listed(const char* variable, const char* fallback) {
    const char* named = std::getenv(variable);
    std::stringstream stream(named && *named ? named : fallback);
    std::vector<std::string> out;
    for (std::string item; std::getline(stream, item, ',');)
        if (!item.empty())
            out.push_back(Lower(item));
    return out;
}

f64 MsSince(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - start).count();
}

/// A Warcraft III model from the storage at @p tier, rigged as Edit Mode
/// enters it.
std::optional<wem::Document> Wc3Model(Wc3ArtTier tier, const std::string& path) {
    io::FileContentProvider provider;
    provider.SetGame(ProductId::Wc3);
    if (!provider.HasCasc())
        return std::nullopt;
    provider.SetArtTier(tier);
    const std::optional<std::vector<u8>> bytes = provider.ReadFile(path);
    if (!bytes || bytes->empty())
        return std::nullopt;
    // A copy on disk, for a shot or a walk to open: `hd_footman.mdx`.
    if (const char* out = std::getenv("WDX_PHYSICS_MODES_OUT"); out && *out) {
        std::filesystem::create_directories(out);
        const std::string name = (tier == Wc3ArtTier::Classic ? "sd_" : "hd_") + BaseName(path);
        std::ofstream file(std::filesystem::path(out) / name, std::ios::binary);
        file.write(reinterpret_cast<const char*>(bytes->data()), static_cast<std::streamsize>(bytes->size()));
    }
    wem::Result<wem::Document> result =
        wem::MdxConverter{}.importFromBytes(std::span<const u8>(bytes->data(), bytes->size()));
    if (!result.ok() || !result.value)
        return std::nullopt;
    wem::Document document = std::move(*result.value);
    for (wem::Model& model : document.models)
        wem::EnsureRig(model);
    return document;
}

/// StarCraft II's and Heroes' storages, and their .m3 files by name.
struct M3Storage {
    io::FileContentProvider provider;
    renderer::profiles::sc2_heroes::Sc2ModelCatalog catalog;
    bool warmed = false;
    std::map<std::string, std::string> byName;

    M3Storage() {
        provider.SetGame(ProductId::Sc2);
        if (!provider.HasCasc())
            return;
        for (const std::string& path : provider.ListFiles("", true))
            if (Lower(path).ends_with(".m3"))
                byName.emplace(BaseName(path), path);
    }

    /// @p name entered as Edit Mode enters a shipped file: loaded as the viewer
    /// loads it, with the animation files the game's data names attached, and
    /// converted for editing.
    std::optional<wem::Document> Open(const std::string& name) {
        const auto found = byName.find(name);
        if (found == byName.end())
            return std::nullopt;
        const std::optional<std::vector<u8>> bytes = provider.ReadFile(found->second);
        if (!bytes || bytes->size() < 16)
            return std::nullopt;
        // A copy on disk, for a shot or a walk to open.
        if (const char* out = std::getenv("WDX_PHYSICS_MODES_OUT"); out && *out) {
            std::filesystem::create_directories(out);
            std::ofstream file(std::filesystem::path(out) / name, std::ios::binary);
            file.write(reinterpret_cast<const char*>(bytes->data()), static_cast<std::streamsize>(bytes->size()));
        }
        if (!warmed) {
            catalog.SetContentProvider(&provider);
            catalog.Prewarm();
            warmed = true;
        }
        const ContentRef ref = ContentRef::FromPath(found->second);
        const std::shared_ptr<io::M3ModelAdapter> adapter =
            io::M3ModelAdapter::Load(ref, std::span<const u8>(bytes->data(), bytes->size()));
        if (!adapter)
            return std::nullopt;
        catalog.Apply(*adapter, ref);
        io::WemExportOptions options;
        options.documentName = name.substr(0, name.size() - 3);
        options.m3Profile = name.rfind("storm_", 0) == 0 ? wem::ProfileId::Heroes : wem::ProfileId::Sc2;
        options.m3ForEditing = true;
        io::WemExportResult entered = io::ExportModelToWem(*adapter, &provider, options);
        if (!entered.ok())
            return std::nullopt;
        wem::Document document = std::move(*entered.document);
        for (wem::Model& each : document.models) {
            wem::SeedBindFrames(each.nodes);
            wem::FoldPivotRotations(each.nodes);
            wem::EnsureRig(each);
        }
        // And as Edit Mode holds it, its animation files' clips with it.
        if (const char* out = std::getenv("WDX_PHYSICS_MODES_OUT"); out && *out)
            io::WriteWemDocument(document, std::filesystem::path(out) / (options.documentName + ".wem"));
        return document;
    }
};

/// The first hero of WDX_PHYSICS_MODES_HEROES with at least @p least bodies.
std::optional<std::pair<std::string, wem::Document>> HeroWithBodies(M3Storage& storage, usize least) {
    for (const std::string& name :
         Listed("WDX_PHYSICS_MODES_HEROES", "storm_hero_jaina_base.m3,storm_hero_kaelthas_base.m3,"
                                            "storm_hero_kingleoric_base.m3,storm_hero_arthas_base.m3,"
                                            "storm_hero_raynor_base.m3,storm_hero_tychus_base.m3"))
        if (std::optional<wem::Document> document = storage.Open(name);
            document && !document->models.empty() && document->models[0].physics.bodies.size() >= least)
            return std::pair{name, std::move(*document)};
    return std::nullopt;
}

// ---- G-M2b ------------------------------------------------------------------

/// W1's thirteen bones, pelvis out: pelvis, chest, head, then each pair of
/// upper arms, forearms, thighs, shins and feet. Empty when the rig has not
/// all of them.
std::vector<u32> W1Bones(const wem::Model& model) {
    const wem::NodeTree& tree = model.nodes;
    // Of the nodes the role names, the one whose own skin is the most: a
    // Reforged head has a helper of the role beside its joint.
    const auto find = [&](wem::RigRole role, wem::RigLimb limb, wem::RigSide side) {
        u32 best = wem::kInvalidNode;
        usize most = 0;
        for (u32 n = 0; n < tree.size(); ++n) {
            const wem::NodeRig& rig = tree.nodes[n].rig;
            if (rig.role != role || (role != wem::RigRole::Head && (rig.limb != limb || rig.side != side)))
                continue;
            const usize cloud = edit::fit::BoneCloud(model, n, 0.25f).size();
            if (best == wem::kInvalidNode || cloud > most) {
                best = n;
                most = cloud;
            }
        }
        return best;
    };
    const auto ancestors = [&](u32 node) {
        std::vector<u32> out;
        for (u32 at = node < tree.size() ? tree.nodes[node].parent : wem::kInvalidNode, guard = 0;
             at < tree.size() && guard <= tree.size(); at = tree.nodes[at].parent, ++guard)
            out.push_back(at);
        return out;
    };
    // The nearest bone above both that is not a clavicle.
    const auto meet = [&](u32 a, u32 b) {
        const std::vector<u32> above = ancestors(b);
        for (const u32 at : ancestors(a))
            if (std::find(above.begin(), above.end(), at) != above.end() &&
                tree.nodes[at].rig.role != wem::RigRole::Clavicle)
                return at;
        return wem::kInvalidNode;
    };
    using R = wem::RigRole;
    const wem::RigLimb arm = wem::RigLimb::Arm, leg = wem::RigLimb::Leg;
    const wem::RigSide l = wem::RigSide::Left, r = wem::RigSide::Right;
    const u32 upperL = find(R::Upper, arm, l), upperR = find(R::Upper, arm, r);
    const u32 thighL = find(R::Upper, leg, l), thighR = find(R::Upper, leg, r);
    std::vector<u32> out = {meet(thighL, thighR),
                            meet(upperL, upperR),
                            find(R::Head, arm, l),
                            upperL,
                            upperR,
                            find(R::Lower, arm, l),
                            find(R::Lower, arm, r),
                            thighL,
                            thighR,
                            find(R::Lower, leg, l),
                            find(R::Lower, leg, r),
                            find(R::End, leg, l),
                            find(R::End, leg, r)};
    if (std::any_of(out.begin(), out.end(), [&](u32 n) { return n >= tree.size(); }))
        return {};
    return out;
}

/// The shapes on @p bones after a body is made on each in @p order, one entry
/// a bone, as Body's click makes them.
std::map<u32, std::vector<wem::PhysicsShape>> MadeOneAtATime(wem::Document document, std::span<const u32> order,
                                                             u32* made) {
    const edit::PhysicsCreateForm form;
    *made = 0;
    for (const u32 bone : order) {
        std::vector<u32> ids;
        edit::AddBoneBodies(document, 0, std::span<const u32>(&bone, 1), wem::PhysicsShapeKind::Capsule, 0.25f, 0.0f,
                            form, &ids);
        *made += document.models[0].physics.firstBodyOn(bone) != nullptr ? 1u : 0u;
    }
    std::map<u32, std::vector<wem::PhysicsShape>> out;
    for (const u32 bone : order)
        if (const wem::PhysicsBody* body = document.models[0].physics.firstBodyOn(bone))
            out[bone] = body->shapes;
    return out;
}

/// The largest difference between two shapes' numbers, or infinity when they
/// differ in kind or in count.
f32 ShapeDelta(const std::vector<wem::PhysicsShape>& a, const std::vector<wem::PhysicsShape>& b) {
    if (a.size() != b.size())
        return INFINITY;
    f32 worst = 0.0f;
    for (usize s = 0; s < a.size(); ++s) {
        if (a[s].kind != b[s].kind || a[s].points.size() != b[s].points.size())
            return INFINITY;
        for (int i = 0; i < 4; ++i)
            for (int j = 0; j < 4; ++j)
                worst = std::max(worst, std::abs(a[s].transform.data[i][j] - b[s].transform.data[i][j]));
        worst = std::max({worst, std::abs(a[s].radius - b[s].radius), std::abs(a[s].length - b[s].length),
                          (a[s].halfExtents - b[s].halfExtents).length()});
        for (usize p = 0; p < a[s].points.size(); ++p)
            worst = std::max(worst, (a[s].points[p] - b[s].points[p]).length());
    }
    return worst;
}

f32 HeightOf(const wem::Model& model) {
    f32 low = INFINITY, high = -INFINITY;
    for (const wem::Mesh& mesh : model.meshes)
        for (const Vector3f& v : mesh.attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex)) {
            low = std::min(low, v.z);
            high = std::max(high, v.z);
        }
    return high > low ? high - low : 1.0f;
}

} // namespace

TEST_CASE("G-M2b W1's bodies are the same in either order on three games' figures", "[.physics-bone-fit]") {
    M3Storage storage;
    struct Figure {
        const char* label;
        std::optional<wem::Document> document;
    };
    std::vector<Figure> figures;
    figures.push_back({"classic Footman", Wc3Model(Wc3ArtTier::Classic, "units\\human\\footman\\footman.mdx")});
    figures.push_back({"Reforged Footman", Wc3Model(Wc3ArtTier::Reforged, "units\\human\\footman\\footman.mdx")});
    const std::vector<std::string> sc2 = Listed("WDX_PHYSICS_MODES_SC2_FIGURE", "marine.m3");
    figures.push_back({"StarCraft II figure", storage.Open(sc2.front())});
    u32 compared = 0;
    for (Figure& figure : figures) {
        INFO(figure.label);
        REQUIRE(figure.document.has_value());
        const wem::Model& model = figure.document->models[0];
        const std::vector<u32> outward = W1Bones(model);
        if (outward.empty()) {
            std::string roles;
            for (u32 n = 0; n < model.nodes.size(); ++n)
                roles += model.nodes.nodes[n].name + ":" + std::to_string(static_cast<int>(model.nodes.nodes[n].rig.role)) +
                         " ";
            WARN(figure.label << " has not W1's thirteen bones: " << roles);
            FAIL("no W1 bones");
        }
        const std::vector<u32> inward(outward.rbegin(), outward.rend());
        u32 madeOut = 0, madeIn = 0;
        const auto start = std::chrono::steady_clock::now();
        const auto out = MadeOneAtATime(*figure.document, outward, &madeOut);
        const auto in = MadeOneAtATime(*figure.document, inward, &madeIn);
        const f32 height = HeightOf(model);
        f32 worst = 0.0f;
        for (const u32 bone : outward) {
            INFO(model.nodes.nodes[bone].name);
            REQUIRE(out.count(bone) == in.count(bone));
            if (out.count(bone) == 0)
                continue;
            const f32 delta = ShapeDelta(out.at(bone), in.at(bone));
            worst = std::max(worst, delta);
            CHECK(delta <= 1e-5f * height);
        }
        CHECK(madeOut == madeIn);
        CHECK(madeOut >= 11u);
        // A W1 bone with no cloud: what is round it.
        for (const u32 bone : outward) {
            if (!edit::fit::BoneCloud(model, bone, 0.25f).empty())
                continue;
            std::string near;
            for (u32 n = 0; n < model.nodes.size(); ++n)
                if (n == model.nodes.nodes[bone].parent || model.nodes.nodes[n].parent == bone ||
                    (model.nodes.nodes[bone].parent < model.nodes.size() &&
                     model.nodes.nodes[n].parent == model.nodes.nodes[bone].parent))
                    near += model.nodes.nodes[n].name + " r" + std::to_string(static_cast<int>(model.nodes.nodes[n].rig.role)) +
                            " k" + std::to_string(static_cast<int>(model.nodes.nodes[n].kind)) + " c" +
                            std::to_string(edit::fit::BoneCloud(model, n, 0.25f).size()) + "; ";
            WARN(figure.label << ": '" << model.nodes.nodes[bone].name << "' has no cloud; its parent, siblings and children: "
                              << near);
        }
        // A figure with no cloud at all: its tree, and what its skin says.
        if (madeOut == 0) {
            std::string tree;
            for (u32 n = 0; n < model.nodes.size(); ++n) {
                const wem::Node& node = model.nodes.nodes[n];
                tree += node.name + "<" +
                        (node.parent < model.nodes.size() ? model.nodes.nodes[node.parent].name : std::string("-")) +
                        " r" + std::to_string(static_cast<int>(node.rig.role)) + " k" +
                        std::to_string(static_cast<int>(node.kind)) + " c" +
                        std::to_string(edit::fit::BoneCloud(model, n, 0.25f).size()) + "; ";
            }
            WARN(figure.label << " tree: " << tree);
        }
        if (madeOut == 0)
            for (u32 m = 0; m < model.meshes.size(); ++m) {
                const wem::Mesh& mesh = model.meshes[m];
                std::string first;
                for (u32 v = 0; v < std::min<u32>(mesh.skin.vertexCount(), 3); ++v) {
                    first += " v" + std::to_string(v) + ":";
                    for (const geom::Influence& weight : mesh.skin.forVertex(v))
                        first += " " + (weight.bone < model.nodes.size() ? model.nodes.nodes[weight.bone].name : "?") +
                                 "=" + std::to_string(weight.weight);
                }
                WARN(figure.label << " mesh " << m << ": "
                                  << mesh.attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex).size()
                                  << " vertices, skin of " << mesh.skin.vertexCount() << ", "
                                  << mesh.sections.size() << " sections;" << first);
            }
        std::string names;
        for (const u32 bone : outward)
            names += "'" + model.nodes.nodes[bone].name + "' " +
                     std::to_string(edit::fit::BoneCloud(model, bone, 0.25f).size()) +
                     (out.count(bone) ? " " : " (none) ");
        WARN(figure.label << ": " << madeOut << " of 13 bodies made both ways, worst difference " << worst
                          << " of a figure " << height << " tall, " << MsSince(start) << " ms; bones " << names);
        ++compared;
    }
    CHECK(compared == 3u);

    // Jaina's swing trail: shown only while its node is, so in no cloud.
    std::optional<wem::Document> jaina = storage.Open("storm_hero_jaina_base.m3");
    REQUIRE(jaina.has_value());
    const wem::Model& model = jaina->models[0];
    u32 trailVertices = 0;
    std::set<u32> carriers;
    std::vector<Vector3f> trail;
    for (const wem::Mesh& mesh : model.meshes) {
        std::vector<u8> gated(mesh.sections.size(), 0);
        for (u32 s = 0; s < mesh.sections.size(); ++s) {
            const i64 gate = mesh.sections[s].native.value(wem::kSectionVisibilityNode, -1);
            if (gate >= 0 && gate != wem::kSectionAlwaysDrawn && gate < static_cast<i64>(model.nodes.size()) &&
                wem::VisibilityRest(model, static_cast<u32>(gate)) < 0.5f) {
                gated[s] = 1;
                WARN("Jaina: section " << s << " '" << mesh.sections[s].name << "' shows only with node "
                                       << model.nodes.nodes[gate].name);
            }
        }
        // A vertex every face of which is gated.
        const geom::FaceSet& faces = mesh.faceSet();
        const std::span<const u32> sections = mesh.faceSections();
        std::vector<u8> open(faces.vertexCount, 0), shut(faces.vertexCount, 0);
        for (std::size_t f = 0, corner = 0; f < faces.faceValence.size(); corner += faces.faceValence[f], ++f)
            for (u32 c = 0; c < faces.faceValence[f]; ++c) {
                const u32 v = faces.cornerVertex[corner + c];
                (f < sections.size() && sections[f] < gated.size() && gated[sections[f]] ? shut : open)[v] = 1;
            }
        const auto positions = mesh.attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        for (u32 v = 0; v < faces.vertexCount && v < positions.size(); ++v)
            if (shut[v] && !open[v]) {
                trail.push_back(positions[v]);
                ++trailVertices;
                if (v < mesh.skin.vertexCount())
                    for (const geom::Influence& weight : mesh.skin.forVertex(v))
                        if (weight.weight >= 0.25f)
                            carriers.insert(edit::fit::LimbBoneOf(model.nodes, weight.bone));
            }
    }
    REQUIRE(trailVertices > 0u);
    REQUIRE_FALSE(carriers.empty());
    const std::set<Vector3f, bool (*)(const Vector3f&, const Vector3f&)> trailSet(
        trail.begin(), trail.end(),
        +[](const Vector3f& a, const Vector3f& b) { return std::tie(a.x, a.y, a.z) < std::tie(b.x, b.y, b.z); });
    u32 inClouds = 0;
    for (u32 bone = 0; bone < model.nodes.size(); ++bone)
        for (const Vector3f& p : edit::fit::BoneCloud(model, bone, 0.25f))
            inClouds += trailSet.count(p) != 0 ? 1u : 0u;
    std::string named;
    for (const u32 bone : carriers)
        named += model.nodes.nodes[bone].name + " ";
    WARN("Jaina: " << trailVertices << " trail vertices, skinned to " << named << "; in a cloud: " << inClouds);
    CHECK(inClouds == 0u);
}

// ---- M3 ---------------------------------------------------------------------

TEST_CASE("M3 the HD Footman's loincloth by its flaps, and a shipped cape on Feel", "[.physics-cloth-shipped]") {
    std::optional<wem::Document> footman = Wc3Model(Wc3ArtTier::Reforged, "units\\human\\footman\\footman.mdx");
    REQUIRE(footman.has_value());
    const wem::Model& model = footman->models[0];
    std::vector<u32> loin;
    for (u32 n = 0; n < model.nodes.size(); ++n) {
        const std::string name = Lower(model.nodes.nodes[n].name);
        if (name.find("loin") != std::string::npos || name.find("skirt") != std::string::npos ||
            name.find("tabard") != std::string::npos)
            loin.push_back(n);
    }
    if (loin.empty()) {
        std::string names;
        for (const wem::Node& node : model.nodes.nodes)
            names += node.name + " ";
        WARN("the HD Footman's bones: " << names);
    }
    REQUIRE_FALSE(loin.empty());
    // Each chain's top bone: none of the others is above it. An Alt+click
    // takes its faces, an Alt+double-click its chain's (`BonesOfClick`).
    std::vector<u32> tops;
    for (const u32 n : loin) {
        bool under = false;
        for (u32 at = model.nodes.nodes[n].parent, guard = 0; at < model.nodes.size() && guard <= model.nodes.size();
             at = model.nodes.nodes[at].parent, ++guard)
            under |= std::find(loin.begin(), loin.end(), at) != loin.end();
        if (!under)
            tops.push_back(n);
    }
    std::string named;
    for (const u32 n : loin)
        named += model.nodes.nodes[n].name + " ";
    WARN("the HD Footman's loincloth bones: " << named);
    // The loincloth is a mesh of its own, two flaps on a belt: an
    // Alt+double-click on each flap's top takes that flap's faces of it and
    // none of the body's, and the two are every face its four bones carry by
    // half or more. The rest of its faces hang from the belt.
    std::vector<u32> flaps, flapBones;
    for (const u32 top : tops)
        if (Lower(model.nodes.nodes[top].name).find("loin") != std::string::npos) {
            flaps.push_back(top);
            for (const u32 bone : edit::BonesOfClick(model, top, true))
                flapBones.push_back(bone);
        }
    REQUIRE(flaps.size() == 2u);
    std::optional<u32> mesh;
    std::set<u32> both;
    for (const u32 top : flaps) {
        INFO(model.nodes.nodes[top].name);
        const std::vector<u32> chain = edit::BonesOfClick(model, top, true);
        const std::vector<u32> one = edit::BonesOfClick(model, top, false);
        u32 meshes = 0;
        for (u32 m = 0; m < model.meshes.size(); ++m) {
            const std::vector<u32> faces = wem::FacesByBone(model.meshes[m], chain);
            if (faces.empty())
                continue;
            ++meshes;
            CHECK((!mesh || *mesh == m));
            mesh = m;
            both.insert(faces.begin(), faces.end());
            WARN("an Alt+click on " << model.nodes.nodes[top].name << " takes "
                                    << wem::FacesByBone(model.meshes[m], one).size() << " faces of mesh " << m
                                    << ", an Alt+double-click (" << chain.size() << " bones) " << faces.size());
        }
        CHECK(meshes == 1u);
    }
    REQUIRE(mesh.has_value());
    const std::vector<u32> carried = wem::FacesByBone(model.meshes[*mesh], flapBones);
    CHECK(std::vector<u32>(both.begin(), both.end()) == carried);
    const usize total = model.meshes[*mesh].faceSet().faceValence.size();
    WARN("the loincloth's mesh " << *mesh << " has " << total << " faces: the two flaps take " << both.size()
                                 << ", the belt keeps " << total - both.size());

    // A shipped hero's cape: Feel, whatever was open last, and no recipe row.
    M3Storage storage;
    u32 capes = 0;
    for (const std::string& name :
         Listed("WDX_CLOTH_HOST_MODELS", "storm_hero_kaelthas_base.m3,storm_hero_kingleoric_base.m3,"
                                         "storm_hero_jaina_base.m3")) {
        std::optional<wem::Document> hero = storage.Open(name);
        if (!hero || hero->models[0].physics.cloths.empty())
            continue;
        INFO(name);
        const wem::Model& owner = hero->models[0];
        const wem::Cloth& cloth = owner.physics.cloths.front();
        CHECK_FALSE(cloth.recipe.has_value());
        CHECK(edit::StepOnEntry(owner, &cloth, std::nullopt) == edit::ClothStep::Feel);
        CHECK(edit::StepOnEntry(owner, &cloth, edit::ClothStep::Hang) == edit::ClothStep::Feel);
        const edit::ClothRows rows = edit::ClothRowsOf(cloth);
        CHECK_FALSE((rows.update || rows.threshold || rows.bones || rows.pinsByRule || rows.bakeInto ||
                     rows.simulationMesh || rows.remake || rows.rename));
        WARN(name << ": " << owner.physics.cloths.size() << " cloth(s), Feel on entry, no recipe row");
        ++capes;
    }
    CHECK(capes > 0u);
}

// ---- M4, W5 -----------------------------------------------------------------

TEST_CASE("W5 a hero's own bodies under The whole model and under Let go", "[.physics-whole-model]") {
    M3Storage storage;
    std::optional<std::pair<std::string, wem::Document>> hero = HeroWithBodies(storage, 2);
    REQUIRE(hero.has_value());
    const wem::Document& document = hero->second;
    const wem::PhysicsSet& physics = document.models[0].physics;
    INFO(hero->first);
    REQUIRE(physics.rigs.empty());

    const auto run = [&](edit::PhysicsTestOptions::Ragdolls ragdolls, edit::PhysicsTestRun& out) {
        edit::PhysicsTestOptions test;
        test.ragdolls = ragdolls;
        for (int i = 0; i < 60; ++i)
            out.Step(document, 0, test, 1.0f / 60.0f);
        REQUIRE(out.switches.size() == physics.bodies.size());
    };
    // The whole model: every body but a Static and an exempt one.
    edit::PhysicsTestRun whole;
    run(edit::PhysicsTestOptions::Ragdolls::WholeModel, whole);
    u32 let = 0, kept = 0;
    for (usize b = 0; b < physics.bodies.size(); ++b) {
        const wem::PhysicsBody& body = physics.bodies[b];
        INFO(document.models[0].nodes.nodes[body.node].name);
        const bool held = body.motion == wem::BodyMotion::Static || body.exemptFromRagdoll;
        CHECK(whole.switches[b].active == !held);
        (whole.switches[b].active ? let : kept) += 1;
    }
    // Let go: the bodies that follow their animation stay on it.
    edit::PhysicsTestRun letGo;
    run(edit::PhysicsTestOptions::Ragdolls::LetGo, letGo);
    const wem::Animator animator(document, 0);
    wem::Pose rest;
    animator.evaluate(wem::Mix{}, rest);
    u32 follow = 0, onAnimation = 0;
    for (usize b = 0; b < physics.bodies.size(); ++b) {
        const wem::PhysicsBody& body = physics.bodies[b];
        if (body.motion != wem::BodyMotion::Kinematic || body.simulates)
            continue;
        INFO(document.models[0].nodes.nodes[body.node].name);
        ++follow;
        CHECK_FALSE(letGo.switches[b].active);
        if (!letGo.pose.frame.empty() && body.node < letGo.pose.frame.size()) {
            f32 worst = 0.0f;
            for (int i = 0; i < 4; ++i)
                for (int j = 0; j < 4; ++j)
                    worst = std::max(worst, std::abs(letGo.pose.frame[body.node].data[i][j] -
                                                     rest.frame[body.node].data[i][j]));
            onAnimation += worst < 1e-3f * HeightOf(document.models[0]) ? 1u : 0u;
        } else {
            ++onAnimation;
        }
    }
    CHECK(onAnimation == follow);
    WARN(hero->first << ": " << physics.bodies.size() << " bodies; the whole model lets go of " << let
                     << " and keeps " << kept << " (Static or exempt); Let go leaves " << onAnimation << " of the "
                     << follow << " that follow on their animation");
}

// ---- M5 ---------------------------------------------------------------------

namespace {

/// Each PHRB record of @p file, as text, by its bone's name.
std::map<std::string, std::vector<std::string>> BodiesByBone(const m3::Model& file) {
    std::map<std::string, std::vector<std::string>> out;
    for (const m3::RigidBody& body : file.rigidBodies) {
        char line[512];
        std::snprintf(line, sizeof line, "type %u flags %u material %u %.6g %.6g %.6g %.6g %.6g %.6g forces %u %u "
                      "dynamic %d %u/%u %u %u",
                      body.simulationType, static_cast<u32>(body.flags), body.physicsType, body.density, body.friction,
                      body.restitution, body.linearDamping, body.angularDamping, body.inertiaScale, body.localForces,
                      body.worldForces, body.dynamicState.isAnimated() ? 1 : 0, body.dynamicState.initValue,
                      body.dynamicState.nullValue, body.dynamicState.flags, body.dynamicState.interpType);
        std::string text = line;
        for (const m3::PhysicsShape& shape : body.rigidBodyShape) {
            std::snprintf(line, sizeof line, " | shape %u %.5g %.5g %.5g points %zu", static_cast<u32>(shape.shapeType),
                          shape.shapeDimensions.x, shape.shapeDimensions.y, shape.shapeDimensions.z,
                          shape.sourcePoints.size());
            text += line;
            for (int i = 0; i < 4; ++i)
                for (int j = 0; j < 4; ++j) {
                    std::snprintf(line, sizeof line, " %.5g", shape.transform.data[i][j]);
                    text += line;
                }
        }
        const std::string bone = body.parentBoneIndex < file.bones.size() ? file.bones[body.parentBoneIndex].name : "?";
        out[bone].push_back(text);
    }
    return out;
}

std::map<std::string, std::vector<std::string>> Exported(const wem::Document& document) {
    io::M3ExportOptions options;
    options.profile = document.defaultProfile;
    const io::M3ExportResult result = io::ConvertWemToM3(document, options);
    REQUIRE(result.ok());
    return BodiesByBone(*result.model);
}

} // namespace

TEST_CASE("M5 a joint, a Setup and an Auto ragdoll leave a hero's own bodies exporting as before",
          "[.physics-own-bodies]") {
    M3Storage storage;
    std::optional<std::pair<std::string, wem::Document>> hero = HeroWithBodies(storage, 2);
    REQUIRE(hero.has_value());
    INFO(hero->first);
    const wem::Document shipped = std::move(hero->second);
    const wem::Model& model = shipped.models[0];
    std::set<std::string> own;
    std::vector<u32> ownNodes;
    for (const wem::PhysicsBody& body : model.physics.bodies) {
        own.insert(model.nodes.nodes[body.node].name);
        ownNodes.push_back(body.node);
    }
    const auto before = Exported(shipped);
    const auto same = [&](const wem::Document& edited, const char* what) {
        INFO(what);
        const auto after = Exported(edited);
        u32 compared = 0;
        for (const std::string& bone : own) {
            INFO(bone);
            REQUIRE(before.count(bone) == 1u);
            REQUIRE(after.count(bone) == 1u);
            CHECK(after.at(bone) == before.at(bone));
            ++compared;
        }
        return compared;
    };
    edit::PhysicsCreateForm form;
    form.target = edit::DefaultJoinTarget(shipped, 0);
    CHECK(form.target.kind == edit::PhysicsJoinTarget::Kind::None);

    // A joint between two of its own bodies, one above the other.
    {
        wem::Document document = shipped;
        const wem::PhysicsSet& physics = document.models[0].physics;
        const wem::NodeTree& tree = document.models[0].nodes;
        std::optional<std::pair<u32, u32>> pair;
        for (const wem::PhysicsBody& lower : physics.bodies)
            for (u32 at = tree.nodes[lower.node].parent, guard = 0; at < tree.size() && guard <= tree.size() && !pair;
                 at = tree.nodes[at].parent, ++guard)
                if (const wem::PhysicsBody* upper = physics.firstBodyOn(at))
                    pair = std::pair{upper->id, lower.id};
        // None above another: the first two, the first holding.
        if (!pair && physics.bodies.size() >= 2)
            pair = std::pair{physics.bodies[0].id, physics.bodies[1].id};
        REQUIRE(pair.has_value());
        std::vector<u32> made;
        REQUIRE_FALSE(edit::JoinBodies(document, 0, {edit::PhysicsPick::Kind::Body, pair->first},
                                       {edit::PhysicsPick::Kind::Body, pair->second}, form, &made)
                          .empty());
        CHECK(document.models[0].physics.rigs.empty());
        const u32 n = same(document, "a joint");
        WARN(hero->first << ": a joint between two of its bodies, " << n << " own bodies' records unchanged");
    }
    // A Hanging chain over bones of no body.
    {
        wem::Document document = shipped;
        const wem::NodeTree& tree = document.models[0].nodes;
        std::vector<u32> chain;
        for (u32 n = 0; n < tree.size() && chain.empty(); ++n) {
            if (document.models[0].physics.firstBodyOn(n) != nullptr ||
                edit::fit::BoneCloud(document.models[0], n, 0.25f).size() < 8)
                continue;
            for (u32 at = n; at < tree.size() && chain.size() < 3;) {
                chain.push_back(at);
                u32 next = wem::kInvalidNode;
                for (u32 c = 0; c < tree.size(); ++c)
                    if (tree.nodes[c].parent == at && document.models[0].physics.firstBodyOn(c) == nullptr &&
                        edit::fit::BoneCloud(document.models[0], c, 0.25f).size() >= 8) {
                        next = c;
                        break;
                    }
                at = next;
            }
            if (chain.size() < 2)
                chain.clear();
        }
        REQUIRE(chain.size() >= 2u);
        std::vector<u32> made;
        REQUIRE_FALSE(edit::MakeSetup(document, 0, chain, edit::SetupKind::HangingChain, form, "Chain", &made).empty());
        CHECK(document.models[0].physics.rigs.empty());
        const u32 n = same(document, "a Setup");
        WARN(hero->first << ": a Hanging chain on " << tree.nodes[chain.front()].name << " and " << chain.size() - 1
                         << " below, " << made.size() << " records made, " << n << " own bodies' records unchanged");
    }
    // Auto ragdoll over the figure's bones that carry none of its own.
    {
        wem::Document document = shipped;
        const wem::RagdollRecipe recipe;
        const std::vector<u32> figure = edit::SelectFigure(document.models[0], recipe);
        std::vector<u32> bones;
        for (const u32 bone : figure)
            if (std::find(ownNodes.begin(), ownNodes.end(), bone) == ownNodes.end())
                bones.push_back(bone);
        const edit::RagdollPlan whole = edit::PlanRagdoll(document, 0, 0, figure, recipe);
        const edit::RagdollPlan asked = edit::PlanRagdoll(document, 0, 0, bones, recipe);
        CHECK(asked.adopted == 0u);
        REQUIRE(bones.size() >= 2u);
        std::vector<u32> made;
        REQUIRE_FALSE(
            edit::BuildRagdoll(document, 0, bones, recipe, wem::RigStart::OnDeath, "Ragdoll", &made).empty());
        const u32 n = same(document, "an Auto ragdoll");
        WARN(hero->first << ": Auto ragdoll over the whole figure would adopt " << whole.adopted << "; over the "
                         << bones.size() << " bones of none adopts " << asked.adopted << ", " << n
                         << " own bodies' records unchanged");
    }
}

// ---- M6 ---------------------------------------------------------------------

TEST_CASE("M6 the workers' cost on Jaina", "[.physics-worker-cost]") {
    M3Storage storage;
    std::optional<wem::Document> jaina = storage.Open("storm_hero_jaina_base.m3");
    REQUIRE(jaina.has_value());
    const wem::Document& document = *jaina;
    // The copy each worker takes, on the main thread.
    f64 copy = 1e30;
    for (int i = 0; i < 5; ++i) {
        const auto start = std::chrono::steady_clock::now();
        const wem::Document taken = document;
        copy = std::min(copy, MsSince(start));
        CHECK(taken.models.size() == document.models.size());
    }
    const wem::Document taken = document;
    auto start = std::chrono::steady_clock::now();
    const edit::GameLine line = edit::GameLineOf(taken, 0, document.defaultProfile);
    const f64 game = MsSince(start);
    edit::PhysicsTestOptions test;
    start = std::chrono::steady_clock::now();
    const edit::TestMeasure measure = edit::MeasureTest(taken, 0, test, 5.0f);
    const f64 report = MsSince(start);
    WARN("Jaina: " << document.models[0].physics.bodies.size() << " bodies, "
                   << document.models[0].physics.cloths.size() << " cloth(s); the copy " << copy
                   << " ms on the main thread; the game line " << game << " ms (" << line.onFromStart << " on from the start, "
                   << line.letGoInDeath << " let go in Death, " << line.neverOn << " never, "
                   << line.exportChanges.size() << " export changes); the Report's 5 s run " << report << " ms"
                   << (measure.moved ? "" : " (nothing moved)"));
    CHECK(copy < 1000.0);
}
