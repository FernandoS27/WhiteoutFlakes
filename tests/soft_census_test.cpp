// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

// G-S6 (EDIT_MODE_SOFTBODY_DESIGN.md §18, EDIT_MODE_SOFTBODY_PLAN.md §8): what a
// soft body's region is on shipped models, read from the installs. Hidden.
//
// SOFT_LIST names the list: a path a line, a tab, what the soft part is
// (`mesh:0,3`, `material:<slot>,<slot>` or `model`), and after another tab what
// the row must give (`rides=36 as=9 copied=27 area=39.2/50.1/4.7/6.0`). A
// Warcraft III path carries its storage (`war3.w3mod:_hd.w3mod:units\...` is the
// HD tier, `war3.w3mod:units\...` the classic one); a `.m2` or `.m3` path is bare.
// SOFT_DESCRIBE=1 prints each model's meshes and sections, to write a row from.
// SOFT_FIT=1 fits each row's body to the design's fields (24.3): how well its
// lumps follow a stretch, a flattening, a shear and two waves at the bind, a
// stretch on frames of its Walk and of an attack (the plan's P9), and what a
// fit costs.
// SOFT_FIND (hidden case `[.soft-census-find]`) lists the model paths of each
// install that contain one of its comma-separated words.
// SOFT_WRITE (hidden case `[.soft-census-write]`) writes models out as `.wem`,
// `path>out.wem` pairs joined by `;`: what the editor opens as Warcraft III to
// look at a creature of another game.

#include <catch2/catch_test_macros.hpp>

#include "io/file_content_provider.h"
#include "io/m2/m2_model_adapter.h"
#include "io/wem/wem_export.h"
#include "whiteout/flakes/content_ref.h"

#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/select.h>
#include <whiteout/models/wem/nodes/node.h>
#include <whiteout/models/wem/anim/animator.h>
#include <whiteout/models/wem/physics/soft_bake.h>
#include <whiteout/models/wem/physics/soft_fit.h>
#include <whiteout/models/wem/physics/soft_lumps.h>
#include <whiteout/models/wem/physics/soft_region.h>
#include <whiteout/models/wem/physics/soft_run.h>
#include <whiteout/models/wem/profile.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <tuple>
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

std::vector<std::string> Split(const std::string& text, char by) {
    std::vector<std::string> out;
    std::string part;
    std::istringstream in(text);
    while (std::getline(in, part, by))
        out.push_back(part);
    return out;
}

/// The installs, each opened on first use.
struct Installs {
    std::optional<io::FileContentProvider> wc3, wow, sc2;

    io::FileContentProvider* Of(ProductId product) {
        std::optional<io::FileContentProvider>& slot =
            product == ProductId::Wc3 ? wc3 : product == ProductId::Wow ? wow : sc2;
        if (!slot) {
            slot.emplace();
            slot->SetGame(product);
            if (product == ProductId::Wow) {
                slot->SetListfilePath("C:/Projects/WhiteoutLib/Corpus/community-listfile.csv");
                slot->SetTactKeyPath("C:/Projects/WhiteoutLib/Corpus/tactkeys.txt");
            }
        }
        return slot->HasCasc() ? &*slot : nullptr;
    }
};

const char* kHd = "war3.w3mod:_hd.w3mod:";
const char* kSd = "war3.w3mod:";

/// @p path read from its install, as the viewer reads it.
std::optional<wem::Document> ReadModel(const std::string& path, Installs& installs) {
    const std::string lower = Lower(path);
    if (lower.rfind(kSd, 0) == 0) {
        io::FileContentProvider* provider = installs.Of(ProductId::Wc3);
        if (!provider)
            return std::nullopt;
        const bool hd = lower.rfind(kHd, 0) == 0;
        provider->SetArtTier(hd ? Wc3ArtTier::Reforged : Wc3ArtTier::Classic);
        const std::optional<std::vector<u8>> bytes =
            provider->ReadFile(path.substr(std::string(hd ? kHd : kSd).size()));
        if (!bytes || bytes->empty())
            return std::nullopt;
        wem::Result<wem::Document> converted =
            wem::MdxConverter().importFromBytes(std::span<const u8>(bytes->data(), bytes->size()));
        if (!converted.ok() || !converted.value)
            return std::nullopt;
        return std::move(*converted.value);
    }
    if (EndsWith(lower, ".m3")) {
        io::FileContentProvider* provider = installs.Of(ProductId::Sc2);
        if (!provider)
            return std::nullopt;
        const std::optional<std::vector<u8>> bytes = provider->ReadFile(path);
        if (!bytes || bytes->empty())
            return std::nullopt;
        wem::Result<wem::Document> converted =
            wem::M3Converter{}.importFromBytes(std::span<const u8>(bytes->data(), bytes->size()));
        if (!converted.ok() || !converted.value)
            return std::nullopt;
        return std::move(*converted.value);
    }
    if (EndsWith(lower, ".m2")) {
        io::FileContentProvider* provider = installs.Of(ProductId::Wow);
        if (!provider)
            return std::nullopt;
        const std::optional<std::vector<u8>> bytes = provider->ReadFile(path);
        if (!bytes || bytes->empty())
            return std::nullopt;
        const std::shared_ptr<io::M2ModelAdapter> source =
            io::M2ModelAdapter::Load(ContentRef::FromPath(path), std::span<const u8>(bytes->data(), bytes->size()),
                                     provider, /*lazyAnimations=*/true);
        if (!source)
            return std::nullopt;
        io::WemExportResult exported = io::ExportModelToWem(*source, provider, io::WemExportOptions{});
        if (!exported.ok() || !exported.document)
            return std::nullopt;
        return std::move(*exported.document);
    }
    return std::nullopt;
}

std::string SlotName(const wem::Model& model, u32 slot) {
    return slot < model.materialSlots.size() ? model.materialSlots[slot] : std::string("-");
}

void Describe(const wem::Model& model) {
    for (u32 m = 0; m < model.meshes.size(); ++m) {
        const wem::Mesh& mesh = model.meshes[m];
        std::printf("    mesh %u '%s' lod %d: %u points, %u faces\n", m, mesh.name.c_str(),
                    static_cast<int>(mesh.lodLevel), mesh.vertexCount(), mesh.faceCount());
        for (u32 s = 0; s < mesh.sections.size(); ++s) {
            const std::vector<u32> faces = mesh.facesOfSection(s);
            const wem::SoftMeshPoints points = wem::SoftPointsOfFaces(model, m, faces);
            const wem::SoftMeshPoints part[] = {points};
            const wem::SoftCount count = wem::CountSoftRegion(model, part, 4);
            f32 volume = 0.0f;
            for (const wem::SoftShell& shell : count.shells)
                volume += shell.volume;
            std::printf("      section %u '%s' material %u '%s': %zu faces, %zu points, %zu bones, %zu shells, "
                        "volume %.3f, on 1/2/3/4 bones %.1f / %.1f / %.1f / %.1f\n",
                        s, mesh.sections[s].name.c_str(), mesh.sections[s].materialSlot,
                        SlotName(model, mesh.sections[s].materialSlot).c_str(), faces.size(), points.vertices.size(),
                        count.bones.size(), count.shells.size(), volume, 100 * count.byBones[0], 100 * count.byBones[1],
                        100 * count.byBones[2], 100 * count.byBones[3]);
        }
    }
}

/// One layer of the soft part: a mesh, or the faces of one material.
struct Layer {
    std::string label;
    wem::SoftMeshPoints points;
};

/// @p spec as the soft part's layers. False when it names nothing the model has.
bool Layers(const wem::Model& model, const std::string& spec, std::vector<Layer>& out) {
    if (spec == "model") {
        for (u32 m = 0; m < model.meshes.size(); ++m)
            out.push_back({"mesh " + std::to_string(m), wem::SoftPointsOfMesh(model, m)});
        return !out.empty();
    }
    const std::size_t colon = spec.find(':');
    if (colon == std::string::npos)
        return false;
    const std::string kind = spec.substr(0, colon);
    for (const std::string& name : Split(spec.substr(colon + 1), ',')) {
        if (kind == "mesh") {
            const u32 mesh = static_cast<u32>(std::strtoul(name.c_str(), nullptr, 10));
            if (mesh >= model.meshes.size())
                return false;
            out.push_back({"mesh " + name, wem::SoftPointsOfMesh(model, mesh)});
        } else if (kind == "material") {
            const u32 slot = model.slotIndex(name);
            if (slot == wem::kInvalidIndex)
                return false;
            bool any = false;
            for (u32 m = 0; m < model.meshes.size(); ++m) {
                const u32 slots[] = {slot};
                const wem::geom::ElementSet faces = wem::geom::FacesOfMaterials(model.meshes[m], slots);
                if (faces.faces.empty())
                    continue;
                out.push_back({"material " + name, wem::SoftPointsOfFaces(model, m, faces.faces)});
                any = true;
            }
            if (!any)
                return false;
        } else {
            return false;
        }
    }
    return !out.empty();
}

/// `key=value` words of a row's third field.
std::map<std::string, std::string> Expectations(const std::string& text) {
    std::map<std::string, std::string> out;
    for (const std::string& word : Split(text, ' ')) {
        const std::size_t eq = word.find('=');
        if (eq != std::string::npos)
            out[word.substr(0, eq)] = word.substr(eq + 1);
    }
    return out;
}

} // namespace

TEST_CASE("G-S6 soft body census: the regions' counts", "[.soft-census]") {
    const char* list = std::getenv("SOFT_LIST");
    REQUIRE(list != nullptr);
    std::ifstream in(list);
    REQUIRE(in.good());
    const bool describe = std::getenv("SOFT_DESCRIBE") != nullptr;
    Installs installs;
    std::string line;
    u32 tried = 0, unread = 0, unnamed = 0, wrong = 0;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.empty() || line[0] == '#')
            continue;
        const std::vector<std::string> fields = Split(line, '\t');
        const std::string& path = fields[0];
        const std::string spec = fields.size() > 1 ? fields[1] : std::string("model");
        ++tried;
        const std::optional<wem::Document> document = ReadModel(path, installs);
        if (!document || document->models.empty()) {
            std::printf("== %s\n    unreadable\n", path.c_str());
            ++unread;
            continue;
        }
        const wem::Model& model = document->models[0];
        u32 points = 0, faces = 0, bones = 0;
        for (const wem::Mesh& mesh : model.meshes) {
            points += mesh.vertexCount();
            faces += mesh.faceCount();
        }
        for (u32 n = 0; n < model.nodes.size(); ++n)
            bones += model.nodes.nodes[n].kind == wem::NodeKind::Bone ? 1 : 0;
        u32 clips = 0;
        for (const wem::Clip& clip : document->clips)
            clips += clip.model == 0 ? 1 : 0;
        std::printf("== %s\n    profile %s, %u meshes, %u points and %u faces, %u nodes of which %u bones, %u clips\n",
                    path.c_str(), wem::ToString(document->defaultProfile), static_cast<u32>(model.meshes.size()),
                    points, faces, model.nodes.size(), bones, clips);
        if (describe)
            Describe(model);

        std::vector<Layer> layers;
        if (!Layers(model, spec, layers)) {
            std::printf("    the soft part '%s' names nothing here\n", spec.c_str());
            ++unnamed;
            continue;
        }
        const u32 cap = wem::Profile(document->defaultProfile).maxBoneInfluences;
        std::vector<wem::SoftMeshPoints> region;
        for (const Layer& layer : layers) {
            const wem::SoftMeshPoints part[] = {layer.points};
            const wem::SoftCount count = wem::CountSoftRegion(model, part, cap);
            f32 volume = 0.0f;
            u32 closed = 0;
            for (const wem::SoftShell& shell : count.shells) {
                volume += shell.volume;
                closed += shell.closed ? 1 : 0;
            }
            std::printf("    layer %-22s %5u points %5u faces  %3zu bones  %3zu shells (%u closed)  volume %+.3f%s\n",
                        layer.label.c_str(), count.points, count.faces, count.bones.size(), count.shells.size(),
                        closed, volume, volume < 0.0f ? "  INSIDE OUT" : "");
            // Layers of one mesh are one part of the region.
            auto same = std::find_if(region.begin(), region.end(),
                                     [&](const wem::SoftMeshPoints& p) { return p.mesh == layer.points.mesh; });
            if (same == region.end()) {
                region.push_back(layer.points);
            } else {
                std::vector<u32> merged;
                std::set_union(same->vertices.begin(), same->vertices.end(), layer.points.vertices.begin(),
                               layer.points.vertices.end(), std::back_inserter(merged));
                same->vertices = std::move(merged);
            }
        }
        const wem::SoftCount count = wem::CountSoftRegion(model, region, cap);
        u32 ridden = 0, below = 0;
        for (const wem::SoftBoneCount& bone : count.bones) {
            ridden += (bone.outside || bone.outsideBelow) ? 1 : 0;
            below += (!bone.outside && !bone.outsideBelow && bone.skinBelow) ? 1 : 0;
        }
        std::printf("    the soft part: %u points, %u faces, under %u weights a point\n", count.points, count.faces, cap);
        std::printf("    its area on 1 / 2 / 3 / 4 bones   %.1f / %.1f / %.1f / %.1f %%\n", 100 * count.byBones[0],
                    100 * count.byBones[1], 100 * count.byBones[2], 100 * count.byBones[3]);
        std::printf("    bones it rides                    %zu\n", count.bones.size());
        std::printf("    the 5 largest carry               %.0f %%\n", 100 * count.largestShare(5));
        std::printf("    bones something else rides too    %u\n", ridden);
        std::printf("    with a skinned bone below, more   %u\n", below);
        std::printf("    as they are, and copied           %u and %u\n", count.asTheyAre(), count.copied());
        std::printf("    bones with no parent, of those    %u\n", count.parentless());

        // The body the proposal would make (design 6.2): a lump for every bone,
        // and the row's `detail` more on the surface. Made on a copy.
        const std::map<std::string, std::string> asked =
            fields.size() > 2 ? Expectations(fields[2]) : std::map<std::string, std::string>{};
        u32 madeAsTheyAre = 0, madeCopies = 0, madeSurface = 0;
        {
            wem::Document copy = *document;
            wem::Model& made = copy.models[0];
            wem::SoftBody body;
            body.id = made.physics.allocateId();
            body.name = "Soft";
            if (const auto it = asked.find("detail"); it != asked.end())
                body.detail = static_cast<u32>(std::strtoul(it->second.c_str(), nullptr, 10));
            // The fit's table is of a body that is soft throughout (design 24.3).
            const bool wholly = std::getenv("SOFT_FIT") != nullptr;
            const std::vector<std::vector<f32>> softness = wem::SoftBlendSoftness(made, region, 0.15f);
            for (std::size_t r = 0; r < region.size(); ++r) {
                wem::Mesh& mesh = made.meshes[region[r].mesh];
                body.meshes.push_back(region[r].mesh);
                const std::span<u32> bodyOf = mesh.attributes.getOrCreate<u32>(
                    wem::geom::names::kSoftBody, wem::geom::Domain::Vertex, wem::geom::AttrType::U32);
                const std::span<f32> soft = mesh.attributes.getOrCreate<f32>(
                    wem::geom::names::kSoftSoftness, wem::geom::Domain::Vertex, wem::geom::AttrType::F32);
                for (std::size_t k = 0; k < region[r].vertices.size(); ++k) {
                    bodyOf[region[r].vertices[k]] = body.id;
                    soft[region[r].vertices[k]] = wholly ? 1.0f : softness[r][k];
                }
            }
            made.physics.soft.push_back(body);
            const bool classic = document->defaultProfile == wem::ProfileId::Wc3Classic;
            const auto started = std::chrono::steady_clock::now();
            const wem::SoftMakeReport report = wem::MakeSoftLumps(made, made.physics.soft.back(), cap, classic);
            const f64 seconds = std::chrono::duration<f64>(std::chrono::steady_clock::now() - started).count();
            madeAsTheyAre = report.asTheyAre;
            madeCopies = report.copies;
            madeSurface = report.surface.made;
            const f32 size = wem::SoftRegionSize(made, region);
            // At rest the deform is the model's own skin.
            const wem::SoftDeformer deformer(made);
            const std::vector<Matrix44f> rest(made.nodes.size(), Matrix44f::identity());
            const std::vector<Matrix44f> palette = deformer.palette(rest, {});
            f32 worst = 0.0f;
            for (const u32 meshIndex : deformer.meshes()) {
                const std::vector<Vector3f> moved = deformer.positions(meshIndex, palette);
                const std::span<const Vector3f> own = made.meshes[meshIndex].attributes.get<Vector3f>(
                    wem::geom::names::kPosition, wem::geom::Domain::Vertex);
                for (std::size_t v = 0; v < own.size() && v < moved.size(); ++v)
                    worst = std::max(worst, (moved[v] - own[v]).length());
            }
            if (std::getenv("SOFT_FIT") != nullptr) {
                const wem::SoftRig rig(made, made.physics.soft.back().id);
                // The largest miss and the mean over the area, of the field's largest move.
                // A field takes a point, the body's base and its height; a wave
                // runs along the body's longest side instead, by @p along.
                const auto fitted = [&](const char* label, std::span<const Matrix44f> skin, bool reference,
                                        const std::function<Vector3f(const Vector3f&, f32, f32)>& field,
                                        bool along = false) {
                    std::vector<Vector3f> goal;
                    rig.carry(skin, goal);
                    Vector3f least = goal.empty() ? Vector3f{0, 0, 0} : goal[0], most = least;
                    for (const Vector3f& p : goal) {
                        least = Vector3f{std::min(least.x, p.x), std::min(least.y, p.y), std::min(least.z, p.z)};
                        most = Vector3f{std::max(most.x, p.x), std::max(most.y, p.y), std::max(most.z, p.z)};
                    }
                    const Vector3f side = most - least;
                    // The longest side as z, the next as x: the field is written for a standing body.
                    const int a = !along ? 2 : side.x >= side.y && side.x >= side.z ? 0 : side.y >= side.z ? 1 : 2;
                    const int b = (a + 1) % 3, c = (a + 2) % 3;
                    const auto part = [](const Vector3f& p, int axis) { return axis == 0 ? p.x : axis == 1 ? p.y : p.z; };
                    for (Vector3f& p : goal) {
                        const Vector3f moved = field(Vector3f{part(p, b), part(p, c), part(p, a)}, part(least, a),
                                                     std::max(part(side, a), 1e-6f));
                        f32 out[3];
                        out[b] = moved.x;
                        out[c] = moved.y;
                        out[a] = moved.z;
                        p = Vector3f{out[0], out[1], out[2]};
                    }
                    std::vector<wem::Transform> departures;
                    const auto began = std::chrono::steady_clock::now();
                    const wem::SoftFitReport quick = rig.fit(skin, goal, departures);
                    const f64 ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - began).count();
                    const f32 move = std::max(quick.largestMove, 1e-12f);
                    std::printf("    fit %-34s %5.1f %% / %4.1f %%   %6.2f ms", label, 100 * quick.worstMiss / move,
                                100 * quick.meanMiss / move, ms);
                    if (reference) {
                        const wem::SoftFitReport dense = rig.fit(skin, goal, departures, wem::SoftFitMethod::Dense);
                        std::printf("   (all at once: %5.1f %% / %4.1f %%)", 100 * dense.worstMiss / move,
                                    100 * dense.meanMiss / move);
                    }
                    std::printf("\n");
                };
                const auto stretch = [](const Vector3f& p, f32 low, f32) {
                    return Vector3f{p.x, p.y, low + (p.z - low) * 1.3f};
                };
                const std::vector<Matrix44f> bind(made.nodes.size(), Matrix44f::identity());
                std::printf("    fit: %u points, %u lumps\n", rig.pointCount(), rig.lumpCount());
                fitted("a 30 % stretch upward", bind, true, stretch);
                fitted("flattened to 30 %", bind, false,
                       [](const Vector3f& p, f32 low, f32) { return Vector3f{p.x, p.y, low + (p.z - low) * 0.3f}; });
                fitted("a shear by height", bind, true,
                       [](const Vector3f& p, f32 low, f32) { return Vector3f{p.x + 0.3f * (p.z - low), p.y, p.z}; });
                fitted("a wave as long as the body", bind, true, [](const Vector3f& p, f32 low, f32 tall) {
                    return Vector3f{p.x + 0.1f * tall * std::sin(6.2831853f * (p.z - low) / tall), p.y, p.z};
                }, true);
                fitted("a wave half as long", bind, false, [](const Vector3f& p, f32 low, f32 tall) {
                    return Vector3f{p.x + 0.1f * tall * std::sin(12.566371f * (p.z - low) / tall), p.y, p.z};
                }, true);
                // P9: the same stretch where the carriers have turned.
                const wem::Animator animator(copy, 0);
                for (const char* word : {"walk", "attack"}) {
                    for (u32 c = 0; c < copy.clips.size(); ++c) {
                        if (copy.clips[c].model != 0 || Lower(copy.clips[c].name).find(word) == std::string::npos ||
                            !(copy.clips[c].duration > 0.0f))
                            continue;
                        for (const f32 share : {0.25f, 0.5f, 0.75f}) {
                            wem::Mix mix;
                            mix.plays.push_back(wem::Play{c, copy.clips[c].duration * share, 1.0f, false});
                            wem::Pose pose;
                            animator.evaluate(mix, pose);
                            const std::string label =
                                "the stretch, " + copy.clips[c].name + " at " + std::to_string(static_cast<int>(share * 100)) + " %";
                            fitted(label.c_str(), pose.skinning, false, stretch);
                        }
                        break;
                    }
                }
            }
            if (std::getenv("SOFT_JIGGLE") != nullptr) {
                // S5: what a Jiggle costs on this body, and what it does on its clips.
                wem::SoftBody& soft = made.physics.soft.back();
                wem::SoftEffect jiggle = wem::DefaultSoftEffect(wem::SoftEffectKind::Jiggle);
                jiggle.id = soft.nextEffect++;
                jiggle.everywhere = true;
                soft.effects.push_back(jiggle);
                const auto since = [](std::chrono::steady_clock::time_point from) {
                    return std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - from).count();
                };
                wem::SoftModesCache cache;
                {
                    const wem::SoftRig rig(made, soft.id);
                    const wem::SoftVolume volume = wem::MakeSoftVolume(rig);
                    const auto began = std::chrono::steady_clock::now();
                    const wem::SoftModes& modes = cache.of(0, rig, volume, *soft.effects.back().jiggle);
                    std::printf("    jiggle: %u numbers, modes in %.0f ms; the tenth swings %.2f times as fast\n",
                                modes.count(), since(began), modes.count() > 9 ? std::sqrt(modes.stiffness[9]) : 0.0);
                }
                const wem::Animator animator(copy, 0);
                for (const char* word : {"stand", "walk", "attack", "death"}) {
                    for (u32 c = 0; c < copy.clips.size(); ++c) {
                        if (copy.clips[c].model != 0 || Lower(copy.clips[c].name).find(word) == std::string::npos ||
                            !(copy.clips[c].duration > 0.0f))
                            continue;
                        const f32 dt = 1.0f / 60.0f;
                        const u32 steps = std::max<u32>(1, static_cast<u32>(std::lround(copy.clips[c].duration / dt)));
                        const wem::SoftPoseAt poseAt = [&](f32 at, std::vector<Matrix44f>& skin) {
                            wem::Mix mix;
                            mix.plays.push_back(wem::Play{c, at, 1.0f, false});
                            wem::Pose pose;
                            animator.evaluate(mix, pose);
                            skin = std::move(pose.skinning);
                        };
                        auto began = std::chrono::steady_clock::now();
                        const wem::SoftGoalRun goal = wem::RunSoftGoal(copy, 0, soft.id, c, steps, dt, poseAt);
                        const f64 goalMs = since(began);
                        began = std::chrono::steady_clock::now();
                        const wem::SoftRun run = wem::SwingSoft(copy, 0, soft.id, goal, &cache);
                        const f64 swingMs = since(began);
                        f32 far = 0.0f;
                        for (const wem::Transform& t : run.departures)
                            far = std::max(far, t.translation.length());
                        if (std::getenv("SOFT_JIGGLE_WHY") != nullptr) {
                            // Where a push comes from: with no weight, and what drives the points.
                            const wem::SoftRig rig(made, soft.id);
                            wem::SoftJiggle light = *soft.effects.back().jiggle;
                            light.weight = 0.0f;
                            const wem::SoftModes& modes =
                                cache.of(0, rig, wem::MakeSoftVolume(rig), *soft.effects.back().jiggle);
                            const wem::SoftJiggleResult weightless =
                                wem::RunSoftJiggle(rig, modes, light, goal.drive, wem::SoftCeiling::None);
                            f32 jump = 0.0f, least = 1e30f, most = 0.0f;
                            const std::size_t count = rig.pointCount();
                            for (u32 i = 1; i < steps; ++i)
                                for (std::size_t p = 0; p < count; ++p)
                                    jump = std::max(jump, (goal.drive.driven[(i + 1) * count + p] -
                                                           goal.drive.driven[i * count + p] * 2.0f +
                                                           goal.drive.driven[(i - 1) * count + p])
                                                              .length());
                            for (const Matrix44f& carrier : goal.drive.carriers) {
                                const f32 row = Vector3f{carrier.data[0][0], carrier.data[0][1], carrier.data[0][2]}.length();
                                least = std::min(least, row);
                                most = std::max(most, row);
                            }
                            std::printf("      with no weight: push %.2f; the points' largest second difference %.4f of the "
                                        "size; carriers scale %.3f to %.3f\n",
                                        weightless.over, size > 0 ? jump / size : 0.0f, least, most);
                        }
                        std::printf("    jiggle %-12s %3u steps%s: goal %5.0f ms, swing %5.0f ms; a lump moves %.3f of the "
                                    "size; push %.2f of the limit, peak %.2f, seam %.1e, at end %.2f\n",
                                    copy.clips[c].name.c_str(), steps, copy.clips[c].looping ? " loop" : "     ", goalMs,
                                    swingMs, size > 0 ? far / size : 0.0f, run.swing.over, run.swing.peak, run.swing.seam,
                                    run.swing.atEnd);
                        break;
                    }
                }
                soft.effects.pop_back();
            }
            wem::Diagnostics diagnostics;
            const u32 nodes = made.nodes.size();
            const wem::SoftExpansion expanded = wem::ExpandSoftToBones(copy, document->defaultProfile, diagnostics);
            std::printf("    lumps: %u as they are, %u copies, %u on the surface (%u bones, reach %.0f %%)  %.2f s\n",
                        report.asTheyAre, report.copies, report.surface.made, report.surface.bones,
                        100 * report.surface.reach, seconds);
            std::printf("    lanes: %u points, %u all or none; they land within %.4f of the size; at rest within %.1e\n",
                        report.bind.points, report.bind.allOrNone, size > 0 ? report.bind.worstReturn / size : 0.0f,
                        size > 0 ? worst / size : 0.0f);
            std::printf("    a file: %u bones and %u more\n", bones, expanded.bones);
            if (worst > 1e-5f * size || expanded.bones != report.copies + report.surface.made ||
                copy.models[0].nodes.size() != nodes + expanded.bones) {
                std::printf("    WRONG the rest moved, or the bones made are not the lumps\n");
                ++wrong;
            }
        }

        if (fields.size() > 2) {
            const std::map<std::string, std::string> expect = Expectations(fields[2]);
            const auto number = [&](const char* key, u32 got) {
                const auto it = expect.find(key);
                if (it == expect.end())
                    return;
                const u32 want = static_cast<u32>(std::strtoul(it->second.c_str(), nullptr, 10));
                if (want != got) {
                    std::printf("    WRONG %s: %u, the row says %u\n", key, got, want);
                    ++wrong;
                }
            };
            number("rides", static_cast<u32>(count.bones.size()));
            number("as", count.asTheyAre());
            number("copied", count.copied());
            number("ridden", ridden);
            number("below", below);
            number("parentless", count.parentless());
            // The lumps the library makes are the count's.
            if (expect.count("as") != 0 && madeAsTheyAre != count.asTheyAre()) {
                std::printf("    WRONG %u bones made as they are, the count says %u\n", madeAsTheyAre, count.asTheyAre());
                ++wrong;
            }
            if (expect.count("copied") != 0 && madeCopies != count.copied()) {
                std::printf("    WRONG %u copies made, the count says %u\n", madeCopies, count.copied());
                ++wrong;
            }
            number("detail", madeSurface);
            if (const auto it = expect.find("area"); it != expect.end()) {
                const std::vector<std::string> shares = Split(it->second, '/');
                for (std::size_t k = 0; k < shares.size() && k < 4; ++k) {
                    const f32 want = std::strtof(shares[k].c_str(), nullptr);
                    // A percentage point (the plan's §2).
                    if (std::fabs(100 * count.byBones[k] - want) > 1.0f) {
                        std::printf("    WRONG area on %zu bones: %.1f, the row says %.1f\n", k + 1,
                                    100 * count.byBones[k], want);
                        ++wrong;
                    }
                }
            }
            if (const auto it = expect.find("top5"); it != expect.end()) {
                const f32 want = std::strtof(it->second.c_str(), nullptr);
                if (std::fabs(100 * count.largestShare(5) - want) > 1.0f) {
                    std::printf("    WRONG the 5 largest: %.1f, the row says %.1f\n", 100 * count.largestShare(5), want);
                    ++wrong;
                }
            }
        }
    }
    std::printf("tried %u, unread %u, soft part not found %u, rows wrong %u\n", tried, unread, unnamed, wrong);
    CHECK(tried > 0);
    CHECK(unread == 0);
    CHECK(unnamed == 0);
    CHECK(wrong == 0);
}

TEST_CASE("Soft body census: model paths by name", "[.soft-census-find]") {
    const char* find = std::getenv("SOFT_FIND");
    REQUIRE(find != nullptr);
    std::vector<std::string> words;
    for (const std::string& word : Split(find, ','))
        if (!word.empty())
            words.push_back(Lower(word));
    Installs installs;
    for (const auto& [product, extension, label] :
         {std::tuple{ProductId::Wc3, ".mdx", "wc3"}, std::tuple{ProductId::Wow, ".m2", "wow"},
          std::tuple{ProductId::Sc2, ".m3", "sc2"}}) {
        io::FileContentProvider* provider = installs.Of(product);
        if (!provider) {
            std::printf("[%s] no install\n", label);
            continue;
        }
        u32 found = 0;
        for (const std::string& path : provider->ListFiles("", true)) {
            const std::string lower = Lower(path);
            if (!EndsWith(lower, extension))
                continue;
            for (const std::string& word : words) {
                if (lower.find(word) != std::string::npos) {
                    std::printf("[%s] %s\n", label, path.c_str());
                    ++found;
                    break;
                }
            }
        }
        std::printf("[%s] %u paths\n", label, found);
    }
}

TEST_CASE("Soft body census: models written as .wem", "[.soft-census-write]") {
    const char* write = std::getenv("SOFT_WRITE");
    REQUIRE(write != nullptr);
    Installs installs;
    for (const std::string& pair : Split(write, ';')) {
        const std::vector<std::string> parts = Split(pair, '>');
        REQUIRE(parts.size() == 2);
        std::optional<wem::Document> document = ReadModel(parts[0], installs);
        INFO(parts[0]);
        REQUIRE(document.has_value());
        // Edit Mode is Warcraft III's: another game's model goes through its
        // file, in its units, as an export and a reopen would take it.
        if (document->defaultProfile != wem::ProfileId::Wc3Reforged &&
            document->defaultProfile != wem::ProfileId::Wc3Classic) {
            const io::MdxExportResult exported = io::ConvertWemToMdx(*document);
            INFO(exported.error);
            REQUIRE(exported.model.has_value());
            wem::Result<wem::Document> back = wem::MdxConverter().fromMdx(*exported.model);
            REQUIRE(back.ok());
            REQUIRE(back.value);
            document = std::move(*back.value);
        }
        CHECK(io::WriteWemDocument(*document, std::filesystem::path(parts[1])));
        std::printf("%s -> %s\n", parts[0].c_str(), parts[1].c_str());
    }
}
