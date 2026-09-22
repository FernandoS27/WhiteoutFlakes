#include "edit/skin_view.h"

#include <whiteout/models/wem/nodes/node.h>
#include <whiteout/models/wem/profile.h>
#include <whiteout/models/wem/skinning/deform.h>
#include <whiteout/models/wem/skinning/points.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <limits>

namespace whiteout::flakes::edit {

namespace {

namespace skinning = ::whiteout::models::wem::skinning;

/// §4.2's tolerances, stated once.
constexpr f32 kNormalTolerance = 1e-3f;
constexpr f32 kWrittenTolerance = 2.0f / 255.0f;
constexpr f32 kRowDiffers = 0.5f / 255.0f;

void SortUnique(std::vector<u32>& values) {
    std::sort(values.begin(), values.end());
    values.erase(std::unique(values.begin(), values.end()), values.end());
}

} // namespace

// ---- What the file holds ----------------------------------------------------

namespace {

/// What `writtenSkin` reads of the skeleton: each node's parent and kind, and
/// its bind -- the fold past four lanes walks the parents and measures to the
/// pivots, and the kind decides what the file writes at all. A reparent in
/// Nodes, or its undo, moves the written skin without touching a weight.
u64 SkeletonPrint(const wem::NodeTree& nodes) {
    u64 print = 0xcbf29ce484222325ull;
    const auto mix = [&](u64 value) { print = (print ^ value) * 0x100000001B3ull; };
    mix(nodes.size());
    for (u32 n = 0; n < nodes.size(); ++n) {
        mix(nodes.nodes[n].parent);
        mix(static_cast<u64>(nodes.nodes[n].kind));
        const Matrix44f bind = nodes.inverseBindMatrix(n);
        for (i32 r = 0; r < 4; ++r) {
            for (i32 c = 0; c < 4; ++c) {
                u32 bits = 0;
                std::memcpy(&bits, &bind.data[r][c], sizeof(bits));
                mix(bits);
            }
        }
    }
    return print;
}

/// Everything `writtenSkin` reads that a weight edit or a pin can move: the
/// binding, and the `classicBones` layer -- and @p skeleton, `SkeletonPrint`'s
/// answer for the model.
///
/// NOT the faces or the sections, which decide which geoset a vertex lands in.
/// Those move only through a merge or a split, and both bump the mesh
/// numbering, which invalidates the whole reading above this.
u64 SkinPrint(const wem::Mesh& mesh, u64 skeleton) {
    u64 print = 0xcbf29ce484222325ull;
    const auto mix = [&](u64 value) { print = (print ^ value) * 0x100000001B3ull; };
    mix(skeleton);
    mix(mesh.skin.offsets.size());
    mix(mesh.skin.influences.size());
    for (const wem::geom::Influence& influence : mesh.skin.influences) {
        u32 bits = 0;
        std::memcpy(&bits, &influence.weight, sizeof(bits));
        mix((static_cast<u64>(influence.bone) << 32) | bits);
    }
    const std::span<const u16> pins =
        mesh.attributes.get<u16>(wem::geom::names::kClassicBones, wem::geom::Domain::Vertex);
    mix(pins.size());
    for (const u16 pin : pins)
        mix(pin);
    return print;
}

} // namespace

// ---- The classic file (§12.6) --------------------------------------------------

bool ClassicPoints::Any() const {
    for (const std::vector<u32>& mesh : meshes) {
        if (!mesh.empty())
            return true;
    }
    return false;
}

ClassicSummary SummariseClassic(const wem::Model& model, const WrittenSkins& classic) {
    ClassicSummary out;
    if (!classic.classic)
        return out; // A Reforged reading has no groups to count.
    for (u32 m = 0; m < model.meshes.size() && m < classic.meshes.size(); ++m) {
        for (const wem::WrittenGeosetSkin& geoset : classic.meshes[m].geosets) {
            const wem::skinning::ClassicSkin& groups = geoset.classic;
            if (groups.groups.empty())
                continue;
            out.groups.push_back(static_cast<u32>(groups.groups.size()));
            out.snapped += groups.snapped;
            out.merged += groups.merged;
            out.overflowing += groups.pinsOverflow ? 1u : 0u;
        }
    }
    // Fullest first: the geoset nearest the 256 limit is the one worth seeing.
    std::sort(out.groups.begin(), out.groups.end(), std::greater<u32>());
    for (const wem::Mesh& mesh : model.meshes) {
        const std::span<const u16> pins =
            mesh.attributes.get<const u16>(wem::geom::names::kClassicBones, wem::geom::Domain::Vertex);
        for (const u16 pin : pins)
            out.pinned += pin != 0 ? 1u : 0u;
    }
    return out;
}

ClassicPoints MergedPoints(const wem::Model& model, const WrittenSkins& classic) {
    ClassicPoints out;
    out.meshes.assign(model.meshes.size(), {});
    if (!classic.classic)
        return out;
    for (u32 m = 0; m < model.meshes.size() && m < classic.meshes.size(); ++m) {
        std::vector<u32>& found = out.meshes[m];
        for (const wem::WrittenGeosetSkin& geoset : classic.meshes[m].geosets) {
            // The quantizer counts in GEOSET vertices; `vertices` is the way
            // back to the WEM ones (§12.4).
            for (const u32 vertex : geoset.classic.mergedVertices)
                if (vertex < geoset.vertices.size())
                    found.push_back(geoset.vertices[vertex]);
        }
        std::sort(found.begin(), found.end());
        found.erase(std::unique(found.begin(), found.end()), found.end());
    }
    return out;
}

ClassicPoints PinnedPoints(const wem::Model& model) {
    ClassicPoints out;
    out.meshes.assign(model.meshes.size(), {});
    for (u32 m = 0; m < model.meshes.size(); ++m) {
        const std::span<const u16> pins = model.meshes[m].attributes.get<const u16>(
            wem::geom::names::kClassicBones, wem::geom::Domain::Vertex);
        for (u32 v = 0; v < pins.size(); ++v)
            if (pins[v] != 0)
                out.meshes[m].push_back(v);
    }
    return out;
}

f32 DefaultClassicTolerance(const wem::Model& model) {
    // 0.5 % of the bounding diagonal, so the number means the same thing on a
    // footman and on a battleship (§12.6).
    Vector3f lo{std::numeric_limits<f32>::max(), std::numeric_limits<f32>::max(),
                std::numeric_limits<f32>::max()};
    Vector3f hi{-std::numeric_limits<f32>::max(), -std::numeric_limits<f32>::max(),
                -std::numeric_limits<f32>::max()};
    bool any = false;
    for (const wem::Mesh& mesh : model.meshes) {
        const std::span<const Vector3f> positions = mesh.attributes.get<const Vector3f>(
            wem::geom::names::kPosition, wem::geom::Domain::Vertex);
        for (const Vector3f& at : positions) {
            any = true;
            lo = Vector3f{std::min(lo.x, at.x), std::min(lo.y, at.y), std::min(lo.z, at.z)};
            hi = Vector3f{std::max(hi.x, at.x), std::max(hi.y, at.y), std::max(hi.z, at.z)};
        }
    }
    return any ? std::max((hi - lo).length() * 0.005f, 1e-5f) : 0.0f;
}

f32 WorstClassicDisplacement(const wem::Model& model, const WrittenSkins& classic,
                             std::span<const Matrix44f> skin) {
    if (skin.empty() || !classic.classic)
        return 0.0f;
    f32 worst = 0.0f;
    for (u32 m = 0; m < model.meshes.size() && m < classic.meshes.size(); ++m) {
        const wem::Mesh& mesh = model.meshes[m];
        const u32 count = static_cast<u32>(
            mesh.attributes
                .get<const Vector3f>(wem::geom::names::kPosition, wem::geom::Domain::Vertex)
                .size());
        if (count == 0)
            continue;
        std::vector<std::vector<wem::geom::Influence>> written(count);
        for (u32 v = 0; v < count; ++v)
            for (const wem::WrittenInfluence& one : WrittenOf(classic.meshes[m], v))
                written[v].push_back({one.node, one.weight});
        const std::vector<Vector3f> byWeights = wem::skinning::DeformMesh(mesh, skin);
        const std::vector<Vector3f> byGroups = wem::skinning::DeformMesh(mesh, skin, written);
        for (u32 v = 0; v < count && v < byWeights.size() && v < byGroups.size(); ++v)
            worst = std::max(worst, (byWeights[v] - byGroups[v]).length());
    }
    return worst;
}

ClassicPoints TolerancePoints(const wem::Model& model, const WrittenSkins& classic,
                              std::span<const Matrix44f> skin,
                              std::span<const wem::skinning::PointTable> points, f32 tolerance) {
    ClassicPoints out;
    out.meshes.assign(model.meshes.size(), {});
    // At rest every skin matrix is the identity, so the two answers are the
    // same point and the set is empty. The caller says so in words (§12.6).
    if (skin.empty() || !classic.classic || tolerance <= 0.0f)
        return out;
    for (u32 m = 0; m < model.meshes.size() && m < classic.meshes.size(); ++m) {
        const wem::Mesh& mesh = model.meshes[m];
        const u32 count = static_cast<u32>(
            mesh.attributes
                .get<const Vector3f>(wem::geom::names::kPosition, wem::geom::Domain::Vertex)
                .size());
        if (count == 0)
            continue;
        // What the classic file binds, per WEM vertex.
        std::vector<std::vector<wem::geom::Influence>> written(count);
        for (u32 v = 0; v < count; ++v)
            for (const wem::WrittenInfluence& one : WrittenOf(classic.meshes[m], v))
                written[v].push_back({one.node, one.weight});

        // The same pose twice: the document's weights, and the classic group.
        const std::vector<Vector3f> byWeights = wem::skinning::DeformMesh(mesh, skin);
        const std::vector<Vector3f> byGroups = wem::skinning::DeformMesh(mesh, skin, written);
        std::vector<u32>& found = out.meshes[m];
        for (u32 v = 0; v < count && v < byWeights.size() && v < byGroups.size(); ++v)
            if ((byWeights[v] - byGroups[v]).length() > tolerance)
                found.push_back(v);
        // Written whole, like everything else here: a point's members move
        // together (§3.2).
        if (m < points.size() && !found.empty()) {
            std::vector<u32> whole;
            for (const u32 vertex : found) {
                const u32 point = points[m].pointOfVertex(vertex);
                if (point == wem::kInvalidIndex)
                    continue;
                for (const u32 member : points[m].membersOf(point))
                    whole.push_back(member);
            }
            std::sort(whole.begin(), whole.end());
            whole.erase(std::unique(whole.begin(), whole.end()), whole.end());
            found = std::move(whole);
        }
    }
    return out;
}

WrittenSkins ReadWrittenSkins(const wem::Document& document, u32 model, wem::ProfileId profile,
                              std::optional<wem::ProfileId> skinAs) {
    WrittenSkins out;
    RefreshWrittenSkins(out, document, model, profile, skinAs);
    return out;
}

void RefreshWrittenSkins(WrittenSkins& skins, const wem::Document& document, u32 model,
                         wem::ProfileId profile, std::optional<wem::ProfileId> skinAs) {
    if (model >= document.models.size()) {
        skins = {};
        return;
    }
    const bool classic = skinAs.value_or(profile) == wem::ProfileId::Wc3Classic;
    const std::vector<wem::Mesh>& meshes = document.models[model].meshes;
    // What was there is only reusable at the same profile: `classic` is what
    // says which file it is a reading OF.
    if (skins.classic != classic || skins.meshes.size() != meshes.size() ||
        skins.prints.size() != meshes.size()) {
        skins.meshes.assign(meshes.size(), wem::WrittenSkin{});
        skins.prints.assign(meshes.size(), ~0ull);
    }
    skins.classic = classic;

    static const wem::MdxConverter converter;
    const u64 skeleton = SkeletonPrint(document.models[model].nodes);
    for (u32 mesh = 0; mesh < meshes.size(); ++mesh) {
        const u64 print = SkinPrint(meshes[mesh], skeleton);
        if (skins.prints[mesh] == print)
            continue;
        skins.prints[mesh] = print;
        skins.meshes[mesh] = converter.writtenSkin(document, model, profile, mesh, skinAs);
    }
}

std::span<const wem::WrittenInfluence> WrittenOf(const wem::WrittenSkin& written, u32 vertex) {
    for (const wem::WrittenGeosetSkin& geoset : written.geosets) {
        for (usize v = 0; v < geoset.vertices.size(); ++v) {
            if (geoset.vertices[v] != vertex)
                continue;
            return v < geoset.influences.size()
                       ? std::span<const wem::WrittenInfluence>(geoset.influences[v])
                       : std::span<const wem::WrittenInfluence>{};
        }
    }
    return {};
}

// ---- Where a vertex is on screen --------------------------------------------

SkinElementMap BuildSkinElementMap(const std::vector<std::vector<u32>>& geosetsOfMesh,
                                   const std::vector<std::vector<u32>>& geosetVertices,
                                   std::span<const u32> vertexCounts) {
    SkinElementMap map;
    map.meshes.resize(geosetsOfMesh.size());
    for (u32 mesh = 0; mesh < geosetsOfMesh.size(); ++mesh) {
        const u32 count = mesh < vertexCounts.size() ? vertexCounts[mesh] : 0;
        SkinElementMap::MeshEntries& entries = map.meshes[mesh];
        // Counted first, then filled: one pass each rather than a vector per
        // vertex for a mesh with tens of thousands of them.
        std::vector<u32> per(count + 1, 0);
        for (const u32 geoset : geosetsOfMesh[mesh]) {
            if (geoset >= geosetVertices.size())
                continue;
            for (const u32 vertex : geosetVertices[geoset])
                if (vertex < count)
                    ++per[vertex + 1];
        }
        entries.offsets.assign(count + 1, 0);
        for (u32 v = 0; v < count; ++v)
            entries.offsets[v + 1] = entries.offsets[v] + per[v + 1];
        const u32 total = count == 0 ? 0 : entries.offsets[count];
        entries.geoset.assign(total, -1);
        entries.element.assign(total, 0);
        std::vector<u32> at(entries.offsets.begin(), entries.offsets.end());
        for (const u32 geoset : geosetsOfMesh[mesh]) {
            if (geoset >= geosetVertices.size())
                continue;
            const std::vector<u32>& vertices = geosetVertices[geoset];
            for (u32 element = 0; element < vertices.size(); ++element) {
                const u32 vertex = vertices[element];
                if (vertex >= count)
                    continue;
                const u32 slot = at[vertex]++;
                entries.geoset[slot] = static_cast<i32>(geoset);
                entries.element[slot] = element;
            }
        }
    }
    return map;
}

std::vector<GeosetElements> ElementsOf(const SkinElementMap& map, u32 mesh,
                                       std::span<const u32> vertices) {
    std::vector<GeosetElements> out;
    if (mesh >= map.meshes.size())
        return out;
    const SkinElementMap::MeshEntries& entries = map.meshes[mesh];
    for (const u32 vertex : vertices) {
        if (vertex + 1 >= entries.offsets.size())
            continue;
        for (u32 at = entries.offsets[vertex]; at < entries.offsets[vertex + 1]; ++at) {
            const i32 geoset = entries.geoset[at];
            auto row = std::find_if(out.begin(), out.end(),
                                    [&](const GeosetElements& g) { return g.geoset == geoset; });
            if (row == out.end()) {
                out.push_back({geoset, {}});
                row = out.end() - 1;
            }
            row->elements.push_back(entries.element[at]);
        }
    }
    for (GeosetElements& row : out)
        SortUnique(row.elements);
    std::sort(out.begin(), out.end(),
              [](const GeosetElements& a, const GeosetElements& b) { return a.geoset < b.geoset; });
    return out;
}

// ---- What is wrong with them ------------------------------------------------

std::vector<u32> SkinProblems::VerticesOf(u32 mesh, u8 kinds) const {
    std::vector<u32> out;
    if (mesh >= meshes.size())
        return out;
    const std::vector<u8>& flags = meshes[mesh];
    for (u32 v = 0; v < flags.size(); ++v)
        if ((flags[v] & kinds) != 0)
            out.push_back(v);
    return out;
}

SkinProblems FindSkinProblems(const wem::Model& model, wem::ProfileId profile,
                              const WrittenSkins& written,
                              std::span<const skinning::PointTable> points,
                              const WrittenSkins* classic) {
    SkinProblems out;
    const u32 limit = wem::Profile(profile).maxBoneInfluences;
    out.meshes.resize(model.meshes.size());
    for (u32 m = 0; m < model.meshes.size(); ++m) {
        const wem::Mesh& mesh = model.meshes[m];
        const std::span<const Vector3f> positions = mesh.attributes.get<const Vector3f>(
            wem::geom::names::kPosition, wem::geom::Domain::Vertex);
        const u32 count = static_cast<u32>(positions.size());
        std::vector<u8>& flags = out.meshes[m];
        flags.assign(count, 0);
        if (count == 0)
            continue;

        // The file's side, gathered per vertex once: `WrittenOf` walks every
        // geoset, and a mesh has tens of thousands of vertices.
        std::vector<std::span<const wem::WrittenInfluence>> file(count);
        // And whether the file holds the vertex AT ALL. A vertex no face uses
        // is in no geoset, so the file says nothing about it — which is not the
        // same as the file saying something different, and flagging it as a
        // difference would light up every unreferenced vertex in a mesh.
        std::vector<u8> inFile(count, 0);
        // And where what the file holds is INVENTED: a vertex that bound nothing
        // is written to one bone (both encodings name a bone for every vertex
        // of a skinned geoset), which is still a vertex nothing skins.
        std::vector<u8> invented(count, 0);
        if (m < written.meshes.size()) {
            for (const wem::WrittenGeosetSkin& geoset : written.meshes[m].geosets) {
                for (usize v = 0; v < geoset.vertices.size() && v < geoset.influences.size(); ++v) {
                    const u32 vertex = geoset.vertices[v];
                    if (vertex >= count)
                        continue;
                    if (file[vertex].empty())
                        file[vertex] = geoset.influences[v];
                    inFile[vertex] = 1;
                }
                for (const u32 v : geoset.unbound) {
                    if (v < geoset.vertices.size() && geoset.vertices[v] < count)
                        invented[geoset.vertices[v]] = 1;
                }
            }
        }

        for (u32 v = 0; v < count; ++v) {
            u8 kinds = 0;
            const std::span<const wem::geom::Influence> own =
                mesh.skin.empty() || v >= mesh.skin.vertexCount()
                    ? std::span<const wem::geom::Influence>{}
                    : mesh.skin.forVertex(v);
            f32 total = 0.0f;
            u32 named = 0;
            for (const wem::geom::Influence& influence : own) {
                if (influence.weight <= 0.0f)
                    continue;
                ++named;
                total += influence.weight;
                const bool bone = influence.bone < model.nodes.nodes.size() &&
                                  model.nodes.nodes[influence.bone].kind == wem::NodeKind::Bone;
                if (!bone)
                    kinds |= kSkinProblemNonBone;
            }
            // Unskinned means nothing moves it. A vertex of a rigid section
            // binds nothing and is still skinned — the file writes its
            // section's node for it (WEM_DESIGN §5.6) — so the file's side has
            // to be asked too.
            if (named == 0 && (file[v].empty() || invented[v] != 0))
                kinds |= kSkinProblemUnskinned;
            if (named != 0 && std::abs(total - 1.0f) > kNormalTolerance)
                kinds |= kSkinProblemUnnormalised;
            if (named > limit)
                kinds |= kSkinProblemOverLimit;
            // What the file holds against what the document says. The classic
            // snap is a whole encoding away from the document's floats, and
            // measuring it as a difference would flag every classic vertex;
            // §12.6's tolerance is the measure there, and it is SK3's.
            if (!written.classic && named != 0 && inFile[v] != 0) {
                for (const wem::geom::Influence& influence : own) {
                    if (influence.weight <= 0.0f)
                        continue;
                    f32 wrote = 0.0f;
                    for (const wem::WrittenInfluence& w : file[v])
                        if (w.node == influence.bone)
                            wrote += w.weight;
                    if (std::abs(wrote - influence.weight) > kWrittenTolerance) {
                        kinds |= kSkinProblemWrittenDiffers;
                        break;
                    }
                }
            }
            flags[v] = kinds;
        }

        // The seam kind is a point's, not a vertex's (§3.2): every member of a
        // disagreeing point carries it.
        if (m < points.size()) {
            for (const u32 point : skinning::DisagreeingPoints(mesh, points[m]))
                for (const u32 vertex : points[m].membersOf(point))
                    if (vertex < count)
                        flags[vertex] |= kSkinProblemPointDisagrees;
        }
        // The classic file's own kind: the 256-group limit moved this vertex's
        // group, so the file binds it to bones its weights did not choose
        // (§12.6). Read off the CLASSIC reading, which is a second export in a
        // Reforged session and the same object in a classic one.
        if (classic && classic->classic && m < classic->meshes.size()) {
            for (const wem::WrittenGeosetSkin& geoset : classic->meshes[m].geosets) {
                for (const u32 vertex : geoset.classic.mergedVertices) {
                    if (vertex < geoset.vertices.size() && geoset.vertices[vertex] < count)
                        flags[geoset.vertices[vertex]] |= kSkinProblemClassicMerged;
                }
            }
        }
    }

    // The counts are per POINT, which is what the panel's buttons select.
    for (u32 m = 0; m < out.meshes.size(); ++m) {
        const std::vector<u8>& flags = out.meshes[m];
        const skinning::PointTable* table = m < points.size() ? &points[m] : nullptr;
        std::vector<u8> seen(table ? table->pointCount : 0, 0);
        for (u32 v = 0; v < flags.size(); ++v) {
            if (flags[v] == 0)
                continue;
            ++out.flaggedVertices;
            const u32 point = table ? table->pointOfVertex(v) : wem::kInvalidIndex;
            for (u32 k = 0; k < kSkinProblemKinds; ++k) {
                if ((flags[v] & SkinProblemBit(k)) == 0)
                    continue;
                if (point == wem::kInvalidIndex) {
                    ++out.points[k];
                    continue;
                }
                const u8 bit = SkinProblemBit(k);
                if ((seen[point] & bit) == 0) {
                    seen[point] = static_cast<u8>(seen[point] | bit);
                    ++out.points[k];
                }
            }
        }
    }
    return out;
}

// ---- The weight table --------------------------------------------------------

namespace {

/// The points @p vertices of @p mesh belong to, each with the member that
/// speaks for it. A mesh with no table falls back to the vertices themselves,
/// which is what a mesh of one vertex per point would give anyway.
std::vector<u32> SpeakersOf(const skinning::PointTable* table,
                            const std::vector<u32>& vertices) {
    if (!table || table->pointCount == 0)
        return vertices;
    std::vector<u32> speakers;
    speakers.reserve(vertices.size());
    for (const u32 vertex : vertices) {
        const u32 point = table->pointOfVertex(vertex);
        if (point == wem::kInvalidIndex)
            continue;
        const std::span<const u32> members = table->membersOf(point);
        if (!members.empty() && members.front() == vertex)
            speakers.push_back(vertex);
    }
    return speakers;
}

} // namespace

usize SelectedPointCount(const SkinSelection& selection,
                         std::span<const skinning::PointTable> points) {
    usize count = 0;
    for (u32 m = 0; m < selection.meshes.size(); ++m) {
        const std::vector<u32>& items = selection.meshes[m].Items();
        if (items.empty())
            continue;
        count += SpeakersOf(m < points.size() ? &points[m] : nullptr, items).size();
    }
    return count;
}

std::vector<SkinWeightRow> SkinWeightRows(const wem::Model& model, const SkinSelection& selection,
                                          const WrittenSkins& written,
                                          std::span<const skinning::PointTable> points) {
    struct Accumulator {
        u32 node = 0;
        f32 sum = 0.0f;
        f32 low = 1.0f;
        f32 high = 0.0f;
        f32 writtenSum = 0.0f;
        u32 points = 0;
    };
    std::vector<Accumulator> rows;
    u32 pointsSeen = 0;

    for (u32 m = 0; m < selection.meshes.size() && m < model.meshes.size(); ++m) {
        const IndexSelection& picks = selection.meshes[m];
        if (picks.Empty())
            continue;
        const wem::Mesh& mesh = model.meshes[m];
        // Per vertex, what the file holds, gathered once for the whole mesh.
        const u32 count = mesh.skin.vertexCount();
        std::vector<std::span<const wem::WrittenInfluence>> file(count);
        if (m < written.meshes.size()) {
            for (const wem::WrittenGeosetSkin& geoset : written.meshes[m].geosets)
                for (usize v = 0; v < geoset.vertices.size() && v < geoset.influences.size(); ++v)
                    if (geoset.vertices[v] < count && file[geoset.vertices[v]].empty())
                        file[geoset.vertices[v]] = geoset.influences[v];
        }
        for (const u32 vertex : SpeakersOf(m < points.size() ? &points[m] : nullptr,
                                           picks.Items())) {
            if (vertex >= count)
                continue;
            ++pointsSeen;
            const auto row = [&](u32 node) -> Accumulator& {
                for (Accumulator& a : rows)
                    if (a.node == node)
                        return a;
                rows.push_back(Accumulator{node, 0.0f, 1.0f, 0.0f, 0.0f, 0});
                return rows.back();
            };
            for (const wem::geom::Influence& influence : mesh.skin.forVertex(vertex)) {
                if (influence.weight <= 0.0f)
                    continue;
                Accumulator& a = row(influence.bone);
                a.sum += influence.weight;
                a.low = std::min(a.low, influence.weight);
                a.high = std::max(a.high, influence.weight);
                ++a.points;
            }
            for (const wem::WrittenInfluence& w : file[vertex])
                row(w.node).writtenSum += w.weight;
        }
    }

    std::vector<SkinWeightRow> out;
    out.reserve(rows.size());
    for (const Accumulator& a : rows) {
        SkinWeightRow row;
        row.node = a.node;
        row.points = a.points;
        // A bone some selected vertices do not name is mixed at 0: that is what
        // the "—" in the table means (§5.3).
        const u32 over = std::max(pointsSeen, 1u);
        row.value = a.sum / static_cast<f32>(over);
        row.low = a.points < pointsSeen ? 0.0f : a.low;
        row.high = a.high;
        row.mixed = a.points != pointsSeen || std::abs(row.high - row.low) > 1e-4f;
        row.written = a.writtenSum / static_cast<f32>(over);
        row.differs = std::abs(row.written - row.value) > kRowDiffers;
        out.push_back(row);
    }
    std::sort(out.begin(), out.end(), [](const SkinWeightRow& a, const SkinWeightRow& b) {
        if (a.value != b.value)
            return a.value > b.value;
        return a.node < b.node;
    });
    return out;
}

// ---- What the frame derives --------------------------------------------------

void SkinFrameState::Clear() {
    *this = SkinFrameState{};
}

bool SkinFrameState::Refresh(const EditSession& session,
                             const std::vector<std::vector<u32>>& geosetsOfMesh,
                             const std::vector<std::vector<u32>>& geosetVertices, u32 mapRevision,
                             std::optional<wem::ProfileId> skinAs, bool wantClassic) {
    const u32 wants = skinAs ? static_cast<u32>(*skinAs) : ~0u;
    if (built_ && generation_ == session.Generation() && numbering_ == session.MeshNumbering() &&
        map_ == mapRevision && skinAs_ == wants && classic_ == wantClassic)
        return false;
    classic_ = wantClassic;
    generation_ = session.Generation();
    numbering_ = session.MeshNumbering();
    map_ = mapRevision;
    skinAs_ = wants;
    built_ = true;

    const wem::Document& document = session.Document();
    const u32 index = session.ModelIndex();
    if (index >= document.models.size()) {
        written = {};
        written.prints.clear();
        problems = {};
        elements = {};
        pointsPerBone.clear();
        return true;
    }
    const wem::Model& model = document.models[index];
    const std::span<const skinning::PointTable> points = session.AllPoints();

    RefreshWrittenSkins(written, document, index, session.DrawnProfile(), skinAs);
    written.generation = generation_;
    // The second reading, for the Classic section (§12.6). Skipped where
    // `written` IS the classic one, and where the document carries no classic
    // profile at all, because then there is nothing to check against (C28).
    if (wantClassic && !written.classic) {
        RefreshWrittenSkins(classicOnly, document, index, session.DrawnProfile(),
                            wem::ProfileId::Wc3Classic);
        classicOnly.generation = generation_;
    } else if (!wantClassic) {
        classicOnly = {};
        classicOnly.prints.clear();
    }
    problems = FindSkinProblems(model, session.DrawnProfile(), written, points, &Classic());

    std::vector<u32> counts;
    counts.reserve(model.meshes.size());
    for (const wem::Mesh& mesh : model.meshes)
        counts.push_back(static_cast<u32>(
            mesh.attributes.get<const Vector3f>(wem::geom::names::kPosition, wem::geom::Domain::Vertex)
                .size()));
    elements = BuildSkinElementMap(geosetsOfMesh, geosetVertices, counts);

    // How many points each bone moves, counted once per point (§5.2). Walked
    // by point rather than by vertex: a point's members are not adjacent, so a
    // running stamp over the vertex order would count the same point twice.
    pointsPerBone.assign(model.nodes.nodes.size(), 0);
    std::vector<u32> stamp(pointsPerBone.size(), wem::kInvalidIndex);
    u32 pointId = 0;
    for (u32 m = 0; m < model.meshes.size(); ++m) {
        const wem::Mesh& mesh = model.meshes[m];
        if (mesh.skin.empty())
            continue;
        const skinning::PointTable* table = m < points.size() ? &points[m] : nullptr;
        const u32 count = table ? table->pointCount : mesh.skin.vertexCount();
        for (u32 p = 0; p < count; ++p, ++pointId) {
            const std::span<const u32> members =
                table ? table->membersOf(p) : std::span<const u32>(&p, 1);
            for (const u32 vertex : members) {
                if (vertex >= mesh.skin.vertexCount())
                    continue;
                for (const wem::geom::Influence& influence : mesh.skin.forVertex(vertex)) {
                    if (influence.weight <= 0.0f || influence.bone >= pointsPerBone.size())
                        continue;
                    if (stamp[influence.bone] == pointId)
                        continue;
                    stamp[influence.bone] = pointId;
                    ++pointsPerBone[influence.bone];
                }
            }
        }
    }
    return true;
}

} // namespace whiteout::flakes::edit
