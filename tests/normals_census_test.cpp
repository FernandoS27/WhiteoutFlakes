// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

// The Normals census (EDIT_MODE_NORMALS_PLAN.md P17): Warcraft III's own models
// read from the install, each re-shaded whole, re-tangented whole and smoothed
// by angle, against what its file holds. Hidden: it reads the install, one
// path a line from NORMALS_LIST (tests/data/normals_census.txt).

#include <catch2/catch_test_macros.hpp>

#include "io/file_content_provider.h"

#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/geometry/modelling.h>
#include <whiteout/models/wem/geometry/ops.h>
#include <whiteout/models/wem/geometry/shading.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <optional>
#include <string>
#include <vector>

using namespace whiteout;
using namespace whiteout::models::wem;

namespace {

constexpr f32 kDegrees = 57.29577951f;
constexpr f32 kAngles[] = {45.0f, 60.0f, 80.0f};

/// A `war3.w3mod/` path read from the install, at the tier its folder names.
std::optional<Document> ReadModel(const std::string& path, flakes::io::FileContentProvider& provider, bool& hd) {
    const std::size_t mod = path.find("war3.w3mod/");
    if (mod == std::string::npos)
        return std::nullopt;
    std::string inside = path.substr(mod + 11);
    hd = inside.rfind("_hd.w3mod/", 0) == 0;
    if (hd)
        inside = inside.substr(10);
    provider.SetArtTier(hd ? flakes::Wc3ArtTier::Reforged : flakes::Wc3ArtTier::Classic);
    const std::optional<std::vector<u8>> bytes = provider.ReadFile(inside);
    if (!bytes || bytes->empty())
        return std::nullopt;
    Result<Document> converted = MdxConverter().importFromBytes(std::span<const u8>(bytes->data(), bytes->size()));
    if (!converted.ok() || converted->models.empty())
        return std::nullopt;
    return std::move(*converted);
}

f32 Apart(const Vector3f& a, const Vector3f& b) {
    const f32 la = std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z);
    const f32 lb = std::sqrt(b.x * b.x + b.y * b.y + b.z * b.z);
    if (la <= 1e-12f || lb <= 1e-12f)
        return 0.0f;
    return std::acos(std::clamp((a.x * b.x + a.y * b.y + a.z * b.z) / (la * lb), -1.0f, 1.0f)) * kDegrees;
}

u32 Written(const Document& document) {
    u32 total = 0;
    for (const std::vector<u32>& geoset : MdxGeosetVertices(document, 0, document.defaultProfile))
        total += static_cast<u32>(geoset.size());
    return total;
}

std::vector<geom::FaceId> EveryFace(const Mesh& mesh) {
    std::vector<geom::FaceId> faces;
    for (u32 f = 0; f < mesh.topology().faceCount(); ++f)
        if (!mesh.topology().isDeleted(geom::FaceId(f)))
            faces.push_back(geom::FaceId(f));
    return faces;
}

/// The normals a mesh's corners hold at each vertex, counted once per value.
u64 Fans(const Mesh& mesh) {
    const auto normals = mesh.attributes.get<const Vector3f>(geom::names::kNormal, geom::Domain::Halfedge);
    const geom::Topology& topology = mesh.topology();
    u64 fans = 0;
    std::vector<Vector3f> seen;
    for (u32 v = 0; v < topology.vertexCount(); ++v) {
        if (topology.isDeleted(geom::VertexId(v)))
            continue;
        seen.clear();
        for (const geom::HalfedgeId h : topology.voh(geom::VertexId(v))) {
            if (topology.isBoundary(h) || h.index() >= normals.size())
                continue;
            const Vector3f& n = normals[h.index()];
            if (std::none_of(seen.begin(), seen.end(),
                             [&](const Vector3f& s) { return s.x == n.x && s.y == n.y && s.z == n.z; }))
                seen.push_back(n);
        }
        fans += seen.size();
    }
    return fans;
}

/// How far a mesh's corner normals are from @p file's, corner for corner.
struct Error {
    u64 corners = 0;
    f64 sum = 0.0;
    u64 over15 = 0;

    void add(const Mesh& made, const Mesh& file) {
        const auto a = made.attributes.get<const Vector3f>(geom::names::kNormal, geom::Domain::Halfedge);
        const auto b = file.attributes.get<const Vector3f>(geom::names::kNormal, geom::Domain::Halfedge);
        for (u32 f = 0; f < made.topology().faceCount(); ++f) {
            if (made.topology().isDeleted(geom::FaceId(f)))
                continue;
            for (const geom::HalfedgeId h : made.topology().fh(geom::FaceId(f))) {
                if (h.index() >= a.size() || h.index() >= b.size())
                    continue;
                const f32 off = Apart(a[h.index()], b[h.index()]);
                ++corners;
                sum += off;
                over15 += off > 15.0f ? 1 : 0;
            }
        }
    }
    f64 mean() const {
        return corners != 0 ? sum / static_cast<f64>(corners) : 0.0;
    }
    f64 share() const {
        return corners != 0 ? 100.0 * static_cast<f64>(over15) / static_cast<f64>(corners) : 0.0;
    }
};

struct Tally {
    u32 models = 0;
    // The file, and the same model re-shaded whole by its own hard edges.
    u64 fileVertices = 0;
    u64 reshadedVertices = 0;
    u32 grew = 0;
    f64 worstGrowth = 0.0;
    std::string worstModel;
    Error reshaded;
    u64 fileFans = 0;
    // Tangents rebuilt whole, against the file's.
    u64 tangents = 0;
    u64 sameSide = 0;
    u64 within1 = 0;
    // Adopted (the first write) and re-shaded whole by the fitted weighting,
    // across partners (N1).
    u32 weightings[geom::shading::kWeightingCount] = {0, 0, 0, 0};
    u32 unfitted = 0;
    u64 partnersHard = 0;
    u64 partnersSoft = 0;
    u64 adoptedVertices = 0;
    Error adopted;
    std::vector<f32> adoptedErrors;
    // Check's rows on the model as its file has it, adopted.
    u64 broken = 0;
    u64 seams = 0;
    u64 insideOut = 0;
    u32 insideOutModels = 0;
    u64 tangentsBroken = 0;
    u64 tangentsMirrored = 0;
    u64 faintHard = 0;
    u64 hardEdges = 0;
    u64 backwards = 0;
    u32 backwardsModels = 0;
    // Auto smooth at each angle.
    u64 edges = 0;
    u64 fileHard = 0;
    struct Angle {
        u64 right = 0;
        u64 falseHard = 0;
        u64 found = 0;
        u64 fans = 0;
        Error error;
    } at[std::size(kAngles)];
};

void Measure(const Document& source, bool hd, const std::string& name, Tally& tally) {
    ++tally.models;
    const u32 fileVertices = Written(source);

    // Tangents, on the meshes as the file has them: its own normals and UVs.
    if (hd) {
        for (Mesh mesh : source.models[0].meshes) {
            if (!mesh.attributes.has(geom::names::kTangent, geom::Domain::Halfedge) ||
                !mesh.ensureConnectivity().ok())
                continue;
            const auto stored =
                std::as_const(mesh).attributes.get<const Vector4f>(geom::names::kTangent, geom::Domain::Halfedge);
            const std::vector<Vector4f> file(stored.begin(), stored.end());
            geom::RecomputeTangents(mesh, 0);
            const auto made =
                std::as_const(mesh).attributes.get<const Vector4f>(geom::names::kTangent, geom::Domain::Halfedge);
            for (const geom::FaceId f : EveryFace(mesh))
                for (const geom::HalfedgeId h : std::as_const(mesh).topology().fh(f)) {
                    if (h.index() >= file.size() || h.index() >= made.size())
                        continue;
                    const Vector4f& a = file[h.index()];
                    const Vector4f& b = made[h.index()];
                    ++tally.tangents;
                    tally.sameSide += (a.w < 0.0f) == (b.w < 0.0f) ? 1 : 0;
                    tally.within1 += Apart(Vector3f{a.x, a.y, a.z}, Vector3f{b.x, b.y, b.z}) <= 1.0f ? 1 : 0;
                }
        }
    }

    // Welded, as a first edit leaves each mesh: the file's hard edges are flags.
    Document welded = source;
    for (Mesh& mesh : welded.models[0].meshes) {
        geom::PrepareForModelling(mesh);
        REQUIRE(mesh.ensureConnectivity().ok());
    }

    // Re-shaded whole, which is what moving every vertex does.
    Document shaded = welded;
    for (std::size_t m = 0; m < shaded.models[0].meshes.size(); ++m) {
        Mesh& mesh = shaded.models[0].meshes[m];
        const std::vector<geom::FaceId> faces = EveryFace(mesh);
        geom::RecomputeNormals(mesh, faces, geom::ShadingAngle(mesh));
        if (mesh.attributes.has(geom::names::kTangent, geom::Domain::Halfedge))
            geom::RecomputeTangents(mesh, faces, 0);
        tally.reshaded.add(mesh, welded.models[0].meshes[m]);
        tally.fileFans += Fans(welded.models[0].meshes[m]);
    }
    const u32 reshadedVertices = Written(shaded);
    tally.fileVertices += fileVertices;
    tally.reshadedVertices += reshadedVertices;
    if (reshadedVertices > fileVertices) {
        ++tally.grew;
        const f64 growth = static_cast<f64>(reshadedVertices) / static_cast<f64>(std::max(fileVertices, 1u));
        if (growth > tally.worstGrowth) {
            tally.worstGrowth = growth;
            tally.worstModel = name;
        }
    }
    std::printf("  %-58s %7u -> %7u vertices\n", name.c_str(), fileVertices, reshadedVertices);

    // The first write, then every automatic normal by the fitted weighting.
    {
        Document adopted = welded;
        std::vector<Mesh*> meshes;
        for (Mesh& mesh : adopted.models[0].meshes) {
            meshes.push_back(&mesh);
            if (!geom::shading::FitWeighting(mesh).fitted)
                ++tally.unfitted;
        }
        geom::shading::Surface surface(meshes);
        const geom::shading::AdoptReport report = geom::shading::Adopt(surface);
        tally.partnersHard += report.partnersHard;
        tally.partnersSoft += report.partnersSoft;
        for (const Mesh& mesh : adopted.models[0].meshes)
            ++tally.weightings[static_cast<u32>(geom::shading::WeightingOf(mesh))];
        const geom::shading::CheckReport check = geom::shading::CheckNormals(surface);
        tally.broken += check.broken.count;
        tally.seams += check.seams.count;
        tally.insideOut += check.insideOut.count;
        tally.insideOutModels += check.insideOut.count != 0 ? 1 : 0;
        tally.tangentsBroken += check.tangentsBroken.count;
        tally.tangentsMirrored += check.tangentsMirrored.count;
        tally.faintHard += check.faintHard.count;
        tally.hardEdges += geom::shading::GroupsOf(surface).hardEdges;
        tally.backwards += check.backwards.count;
        tally.backwardsModels += check.backwards.count != 0 ? 1 : 0;
        geom::shading::ReshadeAll(surface);
        for (std::size_t m = 0; m < adopted.models[0].meshes.size(); ++m) {
            const Mesh& made = adopted.models[0].meshes[m];
            const Mesh& file = welded.models[0].meshes[m];
            tally.adopted.add(made, file);
            const auto a = made.attributes.get<const Vector3f>(geom::names::kNormal, geom::Domain::Halfedge);
            const auto b = file.attributes.get<const Vector3f>(geom::names::kNormal, geom::Domain::Halfedge);
            for (const geom::FaceId f : EveryFace(made))
                for (const geom::HalfedgeId h : made.topology().fh(f))
                    if (h.index() < a.size() && h.index() < b.size())
                        tally.adoptedErrors.push_back(Apart(a[h.index()], b[h.index()]));
        }
        tally.adoptedVertices += Written(adopted);
    }

    // Auto smooth: each angle against the file's own hard and soft edges.
    for (const Mesh& file : welded.models[0].meshes) {
        const geom::Topology& topology = file.topology();
        const auto fileSharp = file.attributes.get<const u8>(geom::names::kSharp, geom::Domain::Edge);
        std::vector<u32> twoFaced;
        for (u32 e = 0; e < topology.edgeCount(); ++e) {
            const geom::HalfedgeId h = geom::Topology::halfedge(geom::EdgeId(e), 0);
            if (!topology.isDeleted(geom::EdgeId(e)) && topology.face(h).valid() &&
                topology.face(geom::Topology::opposite(h)).valid())
                twoFaced.push_back(e);
        }
        tally.edges += twoFaced.size();
        for (const u32 e : twoFaced)
            tally.fileHard += e < fileSharp.size() && fileSharp[e] != 0 ? 1 : 0;
        for (std::size_t i = 0; i < std::size(kAngles); ++i) {
            Mesh mesh = file;
            geom::MarkSharpByAngle(mesh, kAngles[i] / kDegrees);
            const auto sharp = std::as_const(mesh).attributes.get<const u8>(geom::names::kSharp, geom::Domain::Edge);
            for (const u32 e : twoFaced) {
                const bool was = e < fileSharp.size() && fileSharp[e] != 0;
                const bool now = e < sharp.size() && sharp[e] != 0;
                tally.at[i].right += was == now ? 1 : 0;
                tally.at[i].falseHard += now && !was ? 1 : 0;
                tally.at[i].found += now && was ? 1 : 0;
            }
            geom::RecomputeNormals(mesh, EveryFace(mesh), geom::ShadingAngle(mesh));
            tally.at[i].error.add(mesh, file);
            tally.at[i].fans += Fans(mesh);
        }
    }
}

f64 Percent(u64 part, u64 whole) {
    return whole != 0 ? 100.0 * static_cast<f64>(part) / static_cast<f64>(whole) : 0.0;
}

void Print(const char* label, const Tally& t) {
    std::printf("\n== %s: %u models\n", label, t.models);
    std::printf("   re-shaded whole: %llu -> %llu file vertices (%.3fx); %u models grew, the most %.3fx (%s)\n",
                static_cast<unsigned long long>(t.fileVertices), static_cast<unsigned long long>(t.reshadedVertices),
                static_cast<f64>(t.reshadedVertices) / static_cast<f64>(std::max<u64>(t.fileVertices, 1)), t.grew,
                t.worstGrowth, t.worstModel.c_str());
    std::printf("   re-shaded against the file's normals (even weighting): mean %.2f deg, %.2f%% over 15 deg\n",
                t.reshaded.mean(), t.reshaded.share());
    {
        std::vector<f32> errors = t.adoptedErrors;
        f32 median = 0.0f;
        if (!errors.empty()) {
            const auto middle = errors.begin() + static_cast<std::ptrdiff_t>(errors.size() / 2);
            std::nth_element(errors.begin(), middle, errors.end());
            median = *middle;
        }
        std::printf("   adopted, re-shaded by the fitted weighting across partners: mean %.2f deg, median %.3f deg, "
                    "%.2f%% over 15 deg; %llu file vertices\n",
                    t.adopted.mean(), median, t.adopted.share(), static_cast<unsigned long long>(t.adoptedVertices));
        std::printf("   weighting fitted per mesh: even %u, angle %u, area %u, area and angle %u (%u by the fallback)\n",
                    t.weightings[0], t.weightings[1], t.weightings[2], t.weightings[3], t.unfitted);
        std::printf("   partners across borders: %llu soft, %llu hard\n",
                    static_cast<unsigned long long>(t.partnersSoft), static_cast<unsigned long long>(t.partnersHard));
        std::printf("   check, as the file has it: broken %llu, seams %llu, inside out %llu polygons (%u models), "
                    "tangents broken %llu, mirrored wrong %llu (%.3f%%), faint hard edges %llu of %llu (%.1f%%), "
                    "backwards %llu (%u models)\n",
                    static_cast<unsigned long long>(t.broken), static_cast<unsigned long long>(t.seams),
                    static_cast<unsigned long long>(t.insideOut), t.insideOutModels,
                    static_cast<unsigned long long>(t.tangentsBroken), static_cast<unsigned long long>(t.tangentsMirrored),
                    Percent(t.tangentsMirrored, t.tangents), static_cast<unsigned long long>(t.faintHard),
                    static_cast<unsigned long long>(t.hardEdges), Percent(t.faintHard, t.hardEdges),
                    static_cast<unsigned long long>(t.backwards), t.backwardsModels);
    }
    if (t.tangents != 0)
        std::printf("   tangents rebuilt: %llu, same side %.2f%%, within 1 deg %.2f%%\n",
                    static_cast<unsigned long long>(t.tangents), Percent(t.sameSide, t.tangents),
                    Percent(t.within1, t.tangents));
    std::printf("   auto smooth over %llu two-face edges, %.1f%% hard in the file\n",
                static_cast<unsigned long long>(t.edges), Percent(t.fileHard, t.edges));
    std::printf("   angle   right  made hard  found   mean   >15 deg   fans\n");
    for (std::size_t i = 0; i < std::size(kAngles); ++i)
        std::printf("   %5.0f  %5.1f%%    %5.1f%%  %5.1f%%  %5.2f   %5.1f%%   %.2fx\n", kAngles[i],
                    Percent(t.at[i].right, t.edges), Percent(t.at[i].falseHard, t.edges),
                    Percent(t.at[i].found, t.fileHard), t.at[i].error.mean(), t.at[i].error.share(),
                    static_cast<f64>(t.at[i].fans) / static_cast<f64>(std::max<u64>(t.fileFans, 1)));
}

} // namespace

TEST_CASE("Normals census over Warcraft III's shipped models", "[.normals-census]") {
    const char* list = std::getenv("NORMALS_LIST");
    REQUIRE(list != nullptr);
    std::ifstream in(list);
    REQUIRE(in.good());
    flakes::io::FileContentProvider provider;
    provider.SetGame(flakes::ProductId::Wc3);
    REQUIRE(provider.HasCasc());

    Tally classic;
    Tally reforged;
    u32 tried = 0;
    u32 unread = 0;
    std::string path;
    while (std::getline(in, path)) {
        if (!path.empty() && path.back() == '\r')
            path.pop_back();
        if (path.empty() || path[0] == '#')
            continue;
        ++tried;
        bool hd = false;
        const std::optional<Document> source = ReadModel(path, provider, hd);
        if (!source) {
            ++unread;
            std::printf("  %-58s UNREADABLE\n", path.c_str());
            continue;
        }
        Measure(*source, hd, path.substr(path.find("war3.w3mod/") + 11), hd ? reforged : classic);
    }
    Print("Classic", classic);
    Print("Reforged", reforged);
    std::printf("\n%u paths, %u unreadable\n", tried, unread);

    // A path the install lacks is a failure, never a model quietly left out.
    CHECK(unread == 0);
    CHECK(classic.models == 28);
    CHECK(reforged.models == 28);

    // The bounds are what this census first measured (2026-10-09), with a
    // little room: EDIT_MODE_NORMALS_PLAN.md *As built* has the numbers.
    // GN1: a model re-shaded whole writes no more than its file. Three of the
    // 56 write a few more (the Classic archer 4.9 %): faces that touch at one
    // vertex and share its normal in the file are two fans here.
    CHECK(classic.reshadedVertices <= classic.fileVertices);
    CHECK(reforged.reshadedVertices <= reforged.fileVertices);
    CHECK(classic.worstGrowth <= 1.05);
    CHECK(reforged.worstGrowth <= 1.002);
    // GN6: the rebuilt tangents are the files'.
    CHECK(Percent(reforged.sameSide, reforged.tangents) >= 99.9);
    CHECK(Percent(reforged.within1, reforged.tangents) >= 99.5);
    // GN8: 80 degrees is right more often than 45 and 60, and closer.
    for (const Tally* t : {&classic, &reforged}) {
        CHECK(t->at[2].right > t->at[1].right);
        CHECK(t->at[1].right > t->at[0].right);
        CHECK(t->at[2].error.mean() < t->at[0].error.mean());
    }
    CHECK(Percent(classic.at[2].right, classic.edges) >= 79.0);
    CHECK(Percent(reforged.at[2].right, reforged.edges) >= 90.0);
    CHECK(classic.at[2].error.mean() <= 21.5);
    CHECK(reforged.at[2].error.mean() <= 14.5);

    // GN2: adopted and re-shaded whole, a model is its file to within the
    // weighting's fit: the design's 0.01 and 2.1 degrees in the median.
    const auto median = [](std::vector<f32> errors) {
        if (errors.empty())
            return 0.0f;
        const auto middle = errors.begin() + static_cast<std::ptrdiff_t>(errors.size() / 2);
        std::nth_element(errors.begin(), middle, errors.end());
        return *middle;
    };
    CHECK(median(classic.adoptedErrors) <= 0.01f);
    CHECK(median(reforged.adoptedErrors) <= 2.1f);
    CHECK(classic.adoptedVertices <= classic.fileVertices);
    CHECK(reforged.adoptedVertices <= reforged.fileVertices);
    // Classic models are an even mean and HD ones area and angle, by the fit.
    CHECK(classic.weightings[0] * 10 >= (classic.weightings[0] + classic.weightings[1] + classic.weightings[2] + classic.weightings[3]) * 8);
    CHECK(reforged.weightings[3] * 10 >= (reforged.weightings[0] + reforged.weightings[1] + reforged.weightings[2] + reforged.weightings[3]) * 7);
    // GN4: most borders between two meshes shade as one in the file, and the
    // first write keeps it so.
    for (const Tally* t : {&classic, &reforged}) {
        CHECK(t->partnersSoft > t->partnersHard);
        CHECK(t->partnersHard > 0);
    }
    // GN7: what Check says of the files themselves. The rows shipped models
    // never show are the warnings; faint hard edges and backward normals are
    // in nearly every one, so they are notes.
    for (const Tally* t : {&classic, &reforged}) {
        CHECK(t->seams == 0);
        CHECK(t->insideOut == 0);
        CHECK(t->backwardsModels >= 27);
        CHECK(t->faintHard > 0);
    }
    CHECK(classic.broken == 0);
    CHECK(reforged.broken <= 30);
    CHECK(reforged.tangentsBroken <= 98);
    CHECK(Percent(reforged.tangentsMirrored, reforged.tangents) < 0.05);
}
