// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

// Deliver (PRINT_EXPORT_DESIGN.md §11, D2): the placed surface as the print
// solid, a `Generic` document in centimetres on WEM's own axes, with the
// colour the delivery asks for. The writers apply millimetres and the frame.

#include "print_atlas.h"
#include "print_colour.h"
#include "print_draft.h"
#include "print_thumbnail.h"

#include <whiteout/models/wem/geometry/kernel.h>
#include <whiteout/models/wem/interchange.h>
#include <whiteout/models/wem/threemf_converter.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <unordered_map>

namespace whiteout::flakes::print {

namespace {

/// One printed millimetre in the solid's centimetres.
constexpr f32 kCentimetresPerMillimetre = 0.1f;
/// The 3MF thumbnail's side, in pixels (§13).
constexpr u32 kThumbnailSize = 256;

/// The texture delivery: an atlas over @p mesh, painted part by part. False
/// when it could not be laid out; the solid then goes out uncoloured.
bool PaintAtlas(PrintDraft& draft, wem::Mesh& mesh) {
    const PrintExportOptions& options = draft.request.options;
    const std::span<const u32> partLayer = mesh.attributes.get<const u32>("print.part", wem::geom::Domain::Face);
    const std::vector<u32> partOf(partLayer.begin(), partLayer.end());

    std::vector<PrintTextures> textures = TexturesOf(draft);
    std::vector<std::optional<MaterialColour>> colours(draft.parts.size());
    for (u32 i = 0; i < draft.parts.size(); ++i)
        if (draft.parts[i].prints)
            colours[i].emplace(PartColour(draft, i, textures));
    const MaterialColour base(kPrintBaseColour);
    const FaceColour colour = [&](u32 face, std::span<const Vector2f> uv, const Vector4f& tint) {
        const u32 part = face < partOf.size() ? partOf[face] : gp::kNoPart;
        if (part < colours.size() && colours[part])
            return colours[part]->at(uv, tint);
        return base.at(uv, Vector4f{1.0f, 1.0f, 1.0f, 1.0f});
    };
    const u32 resolution = std::clamp(options.atlasSize, 64u, 8192u);
    std::optional<PrintAtlas> atlas =
        BakePrintAtlas(mesh, resolution, 1.0f / kCentimetresPerMillimetre, colour);
    if (!atlas) {
        draft.report.diagnostics.warn(wem::DiagCode::Unspecified,
                                      "the colour picture could not be laid out; the solid goes out uncoloured");
        return false;
    }
    draft.report.texelsPerMm = atlas->texelsPerMm;
    char line[160];
    std::snprintf(line, sizeof(line), "colour: %u islands on %u x %u, %.1f texels a millimetre", atlas->islands,
                  resolution, resolution, static_cast<double>(atlas->texelsPerMm));
    std::string note = line;
    if (atlas->charted != 0)
        note += ", " + std::to_string(atlas->charted) + " face(s) charted from their shape";
    draft.report.diagnostics.info(wem::DiagCode::Unspecified, note);
    draft.atlas = std::move(atlas->image);
    draft.atlasMean = atlas->mean;
    return true;
}

f32 Length(const Vector3f& v) {
    return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
}

/// What `MendFlatFaces` did.
struct Mended {
    u32 turned = 0;
    u32 collapsed = 0;
    u32 left = 0;
};

/// The mesh build drops a face whose height over its longest edge is a few
/// float steps of the model's reach, and leaves its hole. A face that close,
/// its third point inside its longest edge (a cap), is turned with the
/// neighbour across that edge: the two faces become two others on the same
/// four points, so the solid stays closed. Every value comes from the
/// neighbour, the cap having no area. A face the turn cannot mend has its
/// shortest edge, a few microns, collapsed to one point, where that keeps every
/// edge between two faces.
Mended MendFlatFaces(gp::Surface& s) {
    Mended mended;
    f32 reach = 0.0f;
    for (const Vector3f& p : s.points)
        reach = std::max({reach, std::fabs(p.x), std::fabs(p.y), std::fabs(p.z)});
    // Four times the build's own slack.
    constexpr f32 kSteps = 16.0f * std::numeric_limits<f32>::epsilon();
    const auto flat = [&](const std::array<u32, 3>& t, u32* longestAt) {
        f32 longest = 0.0f;
        for (u32 k = 0; k < 3; ++k)
            if (const f32 l = Length(s.points[t[(k + 1) % 3]] - s.points[t[k]]); l > longest) {
                longest = l;
                if (longestAt)
                    *longestAt = k;
            }
        const Vector3f a = s.points[t[1]] - s.points[t[0]];
        const Vector3f b = s.points[t[2]] - s.points[t[0]];
        const Vector3f n{a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
        return Length(n) <= longest * kSteps * std::max(reach, longest);
    };
    std::unordered_map<u64, u32> faceOf;
    const auto key = [](u32 from, u32 to) { return (static_cast<u64>(from) << 32) | to; };
    for (u32 t = 0; t < s.triangleCount(); ++t)
        for (u32 k = 0; k < 3; ++k)
            faceOf[key(s.triangles[t][k], s.triangles[t][(k + 1) % 3])] = t;

    for (u32 c = 0; c < s.triangleCount(); ++c) {
        u32 k = 0;
        if (!flat(s.triangles[c], &k))
            continue;
        const u32 u = s.triangles[c][k];
        const u32 v = s.triangles[c][(k + 1) % 3];
        const u32 m = s.triangles[c][(k + 2) % 3];
        const Vector3f along = s.points[v] - s.points[u];
        const f32 t = (along.x * (s.points[m].x - s.points[u].x) + along.y * (s.points[m].y - s.points[u].y) +
                       along.z * (s.points[m].z - s.points[u].z)) /
                      std::max(along.x * along.x + along.y * along.y + along.z * along.z, 1e-30f);
        const auto found = faceOf.find(key(v, u));
        if (!(t > 0.0f && t < 1.0f) || found == faceOf.end() || found->second == c)
            continue;
        const u32 n = found->second;
        u32 j = 0;
        while (j < 3 && !(s.triangles[n][j] == v && s.triangles[n][(j + 1) % 3] == u))
            ++j;
        if (j == 3)
            continue;
        const u32 x = s.triangles[n][(j + 2) % 3];
        const std::array<u32, 3> first{m, u, x};
        const std::array<u32, 3> second{m, x, v};
        if (x == m || flat(first, nullptr) || flat(second, nullptr))
            continue;
        // The corners as the neighbour's barycentrics: u, v and x are its own,
        // m lies on its edge v-u.
        std::array<f32, 3> bu{}, bv{}, bx{}, bm{};
        bv[j] = 1.0f;
        bu[(j + 1) % 3] = 1.0f;
        bx[(j + 2) % 3] = 1.0f;
        bm[j] = 1.0f - t;
        bm[(j + 1) % 3] = t;
        const auto mixed = [&](const auto& values, const std::array<f32, 3>& w) {
            auto out = values[n * 3] * w[0] + values[n * 3 + 1] * w[1] + values[n * 3 + 2] * w[2];
            return out;
        };
        const std::array<std::array<f32, 3>, 3> firstW{bm, bu, bx};
        const std::array<std::array<f32, 3>, 3> secondW{bm, bx, bv};
        std::array<std::array<Vector2f, 6>, gp::kUvSets> uv{};
        for (u32 set = 0; set < gp::kUvSets; ++set)
            if (s.hasUv(set))
                for (u32 i = 0; i < 3; ++i) {
                    uv[set][i] = mixed(s.uv[set], firstW[i]);
                    uv[set][3 + i] = mixed(s.uv[set], secondW[i]);
                }
        std::array<std::array<u8, 4>, 6> colour{};
        if (!s.colour.empty())
            for (u32 i = 0; i < 6; ++i) {
                const std::array<f32, 3>& w = i < 3 ? firstW[i] : secondW[i - 3];
                for (u32 ch = 0; ch < 4; ++ch)
                    colour[i][ch] = static_cast<u8>(std::lround(std::clamp(
                        s.colour[n * 3][ch] * w[0] + s.colour[n * 3 + 1][ch] * w[1] + s.colour[n * 3 + 2][ch] * w[2], 0.0f,
                        255.0f)));
            }
        std::array<Vector3f, 6> normal{};
        if (!s.normal.empty())
            for (u32 i = 0; i < 6; ++i) {
                const Vector3f nn = mixed(s.normal, i < 3 ? firstW[i] : secondW[i - 3]);
                const f32 l = Length(nn);
                normal[i] = l > 0.0f ? nn * (1.0f / l) : nn;
            }

        for (u32 i = 0; i < 3; ++i) {
            faceOf.erase(key(s.triangles[c][i], s.triangles[c][(i + 1) % 3]));
            faceOf.erase(key(s.triangles[n][i], s.triangles[n][(i + 1) % 3]));
        }
        s.triangles[c] = first;
        s.triangles[n] = second;
        s.part[c] = s.part[n];
        s.made[c] = s.made[n];
        for (u32 i = 0; i < 3; ++i) {
            for (u32 set = 0; set < gp::kUvSets; ++set)
                if (s.hasUv(set)) {
                    s.uv[set][c * 3 + i] = uv[set][i];
                    s.uv[set][n * 3 + i] = uv[set][3 + i];
                }
            if (!s.colour.empty()) {
                s.colour[c * 3 + i] = colour[i];
                s.colour[n * 3 + i] = colour[3 + i];
            }
            if (!s.normal.empty()) {
                s.normal[c * 3 + i] = normal[i];
                s.normal[n * 3 + i] = normal[3 + i];
            }
            faceOf[key(first[i], first[(i + 1) % 3])] = c;
            faceOf[key(second[i], second[(i + 1) % 3])] = n;
        }
        ++mended.turned;
    }

    // What no turn mended: its shortest edge collapsed, b into a, when a and b
    // share no neighbour but the third points of the two faces on that edge.
    constexpr f32 kMostMoveMm = 0.05f;
    std::vector<std::vector<u32>> facesOf(s.points.size());
    for (u32 t = 0; t < s.triangleCount(); ++t)
        for (const u32 p : s.triangles[t])
            facesOf[p].push_back(t);
    std::vector<u8> keep(s.triangleCount(), 1);
    const auto ring = [&](u32 p, u32 other) {
        std::vector<u32> out;
        for (const u32 f : facesOf[p])
            if (keep[f])
                for (const u32 q : s.triangles[f])
                    if (q != p && q != other)
                        out.push_back(q);
        std::sort(out.begin(), out.end());
        out.erase(std::unique(out.begin(), out.end()), out.end());
        return out;
    };
    const auto has = [&](u32 f, u32 p) {
        return s.triangles[f][0] == p || s.triangles[f][1] == p || s.triangles[f][2] == p;
    };
    for (u32 c = 0; c < s.triangleCount(); ++c) {
        if (!keep[c] || !flat(s.triangles[c], nullptr))
            continue;
        u32 k = 0;
        f32 shortest = std::numeric_limits<f32>::max();
        for (u32 i = 0; i < 3; ++i)
            if (const f32 l = Length(s.points[s.triangles[c][(i + 1) % 3]] - s.points[s.triangles[c][i]]); l < shortest) {
                shortest = l;
                k = i;
            }
        const u32 a = s.triangles[c][k];
        const u32 b = s.triangles[c][(k + 1) % 3];
        std::vector<u32> opposite;
        for (const u32 f : facesOf[a])
            if (keep[f] && has(f, b))
                for (const u32 q : s.triangles[f])
                    if (q != a && q != b)
                        opposite.push_back(q);
        std::sort(opposite.begin(), opposite.end());
        std::vector<u32> common;
        const std::vector<u32> ra = ring(a, b);
        const std::vector<u32> rb = ring(b, a);
        std::set_intersection(ra.begin(), ra.end(), rb.begin(), rb.end(), std::back_inserter(common));
        if (shortest > kMostMoveMm || opposite.size() != 2 || opposite[0] == opposite[1] || common != opposite) {
            ++mended.left;
            continue;
        }
        for (const u32 f : facesOf[b]) {
            if (!keep[f])
                continue;
            if (has(f, a)) {
                keep[f] = 0;
                continue;
            }
            for (u32& q : s.triangles[f])
                if (q == b)
                    q = a;
            facesOf[a].push_back(f);
        }
        facesOf[b].clear();
        ++mended.collapsed;
    }
    if (mended.collapsed != 0) {
        s.keepTriangles(keep);
        s.dropUnusedPoints();
    }
    return mended;
}

} // namespace

bool DeliverForPrint(PrintDraft& draft) {
    const wem::Document& source = *draft.staged.document;
    const wem::AxisBasis frame = wem::AxisBasis::FromPreset(wem::AxisPreset::ZUpMax);

    gp::Surface surface = draft.surface;
    const PrintDelivery delivery = draft.request.options.colour;
    if (const Mended mended = MendFlatFaces(surface); mended.turned + mended.collapsed + mended.left != 0) {
        char line[200];
        std::snprintf(line, sizeof(line), "%u face(s) with no area mended: %u turned with a neighbour, %u collapsed",
                      mended.turned + mended.collapsed, mended.turned, mended.collapsed);
        std::string note = line;
        if (mended.left != 0)
            note += "; " + std::to_string(mended.left) + " left, each at most a pinhole the slicer's repair closes";
        draft.report.diagnostics.info(wem::DiagCode::Unspecified, note);
    }
    // Split and painted in millimetres, where the colour detail is measured.
    std::vector<u32> filamentOf;
    if (delivery == PrintDelivery::VertexColours)
        PaintCorners(draft, surface);
    else if (delivery == PrintDelivery::Filaments)
        PaintFilaments(draft, surface, filamentOf);
    else if (delivery == PrintDelivery::Bodies)
        draft.report.diagnostics.warn(wem::DiagCode::Unspecified,
                                      "the bodies delivery is not built yet; the solid goes out in one colour");
    for (Vector3f& p : surface.points)
        p = frame.fromFile(p) * kCentimetresPerMillimetre;
    for (Vector3f& n : surface.normal)
        n = frame.fromFile(n);

    wem::Document document;
    document.declare(wem::ProfileId::Generic);
    document.defaultProfile = wem::ProfileId::Generic;
    document.name = source.name;

    wem::Model model;
    model.name = source.models.empty() || source.models.front().name.empty() ? source.name
                                                                             : source.models.front().name;
    model.nodes.rig = wem::RigConvention::ExplicitBind;

    wem::Mesh mesh = gp::ToMesh(surface);
    // A delivery's split adds faces; the summary counts the ones written.
    draft.report.check.triangles =
        static_cast<u32>(surface.triangleCount() - std::min<usize>(mesh.repairLog.droppedFaces.size(), surface.triangleCount()));
    const bool painted = delivery == PrintDelivery::Texture && PaintAtlas(draft, mesh);
    // The vertex colour is the print colour only where a delivery made it so;
    // the model's own tint is already in the picture, or in nothing printed.
    const bool cornerColours = delivery == PrintDelivery::VertexColours || delivery == PrintDelivery::Filaments;
    if (!cornerColours)
        mesh.attributes.remove(wem::geom::names::color(0), wem::geom::Domain::Halfedge);
    if (delivery == PrintDelivery::Filaments) {
        // Each face the mesh kept, in order, is the surface's face of that rank.
        std::vector<u8> dropped(surface.triangleCount(), 0);
        for (const wem::geom::FaceRecord& record : mesh.repairLog.droppedFaces)
            if (record.index < dropped.size())
                dropped[record.index] = 1;
        const std::span<u32> filament =
            mesh.attributes.getOrCreate<u32>(wem::kPrintFilamentLayer, wem::geom::Domain::Face, wem::geom::AttrType::U32);
        usize f = 0;
        for (u32 t = 0; t < surface.triangleCount() && f < filament.size(); ++t)
            if (!dropped[t])
                filament[f++] = filamentOf[t];
    }

    wem::ProfileMaterialSet set;
    set.profile = wem::ProfileId::Generic;
    set.looks = wem::LookTable::Single();
    wem::Material material;
    material.name = "print";
    if (painted) {
        wem::TextureRef picture;
        picture.path = (model.name.empty() ? std::string("print") : model.name) + "_colour.png";
        document.textures.push_back(std::move(picture));
        material.InitCommon().setKind(wem::MaterialKind::PBRDeferred);
        wem::PbrDeferredBody& body = *material.MutableCommon().pbr();
        wem::TextureInput input;
        input.texture = 0;
        input.wrapU = wem::WrapMode::Clamp;
        input.wrapV = wem::WrapMode::Clamp;
        body.set(wem::PbrSlot::BaseColor, input);
        // A print has no reflection to be seen by (§7).
        body.metallicFactor = 0.0f;
        body.roughnessFactor = 1.0f;
    } else {
        material.InitCommon().setKind(wem::MaterialKind::LegacyDeferred);
    }
    set.materials.push_back(std::move(material));
    const u32 slot = model.addSlot("print");

    if (!mesh.sections.empty())
        mesh.sections.front().materialSlot = slot;
    wem::geom::RecomputeNormals(mesh);
    mesh.name = model.name.empty() ? "print" : model.name;
    mesh.recomputeBounds();
    draft.thumbnail = RenderPrintThumbnail(mesh, draft.atlas ? &*draft.atlas : nullptr, kThumbnailSize);
    model.bounds = mesh.bounds;
    model.meshes.push_back(std::move(mesh));

    set.resizeBindings(model.materialSlots.size());
    set.slotBindings[slot].byLook[0] = 0;
    model.profileSets.push_back(std::move(set));
    document.bounds = model.bounds;
    document.models.push_back(std::move(model));
    draft.solid = std::move(document);
    return true;
}

} // namespace whiteout::flakes::print
