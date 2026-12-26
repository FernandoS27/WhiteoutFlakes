#include "edit/hidden_faces.h"

#include "edit/edit_session.h"
#include "edit/element_view.h"

#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/bvh.h>
#include <whiteout/models/wem/geometry/mesh.h>
#include <whiteout/models/wem/geometry/topology.h>
#include <whiteout/models/wem/geometry/triangulation.h>
#include <whiteout/models/wem/model.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <iterator>
#include <unordered_map>

namespace whiteout::flakes::edit {

namespace geom = ::whiteout::models::wem::geom;

namespace {

/// The states kept for Undo and Redo, and the deleted meshes'.
constexpr usize kStatesKept = 64;

bool AnySet(std::span<const u8> faces) {
    return std::any_of(faces.begin(), faces.end(), [](u8 hidden) { return hidden != 0; });
}

/// A mesh's faces as loops of vertices. A deleted face has none.
struct Loops {
    std::vector<u32> first{0};
    std::vector<u32> corners;
    std::vector<Vector3f> at;

    u32 FaceCount() const {
        return static_cast<u32>(first.size() - 1);
    }
    std::span<const u32> Of(u32 face) const {
        return std::span<const u32>(corners).subspan(first[face], first[face + 1] - first[face]);
    }
};

Loops LoopsOf(const wem::Mesh& mesh) {
    Loops loops;
    if (!mesh.hasConnectivity()) {
        // Numbered as building it numbers them, which is how its view was.
        wem::Mesh built = mesh;
        return built.ensureConnectivity().ok() ? LoopsOf(built) : loops;
    }
    const auto at = mesh.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    loops.at.assign(at.begin(), at.end());
    const geom::Topology& topology = mesh.topology();
    loops.first.reserve(static_cast<usize>(topology.faceCount()) + 1);
    for (u32 f = 0; f < topology.faceCount(); ++f) {
        if (!topology.isDeleted(geom::FaceId(f)))
            for (const geom::HalfedgeId h : topology.fh(geom::FaceId(f)))
                loops.corners.push_back(topology.from(h).value());
        loops.first.push_back(static_cast<u32>(loops.corners.size()));
    }
    return loops;
}

/// Whether every face is of the vertices it was of, whichever way round: only
/// positions moved, or faces were flipped.
bool SameFaces(const Loops& a, const Loops& b) {
    if (a.first != b.first || a.at.size() != b.at.size())
        return false;
    if (a.corners == b.corners)
        return true;
    std::vector<u32> x, y;
    for (u32 f = 0; f < a.FaceCount(); ++f) {
        x.assign(a.Of(f).begin(), a.Of(f).end());
        y.assign(b.Of(f).begin(), b.Of(f).end());
        std::sort(x.begin(), x.end());
        std::sort(y.begin(), y.end());
        if (x != y)
            return false;
    }
    return true;
}

u64 Mix(u64 h) {
    h += 0x9E3779B97F4A7C15ull;
    h = (h ^ (h >> 30)) * 0xBF58476D1CE4E5B9ull;
    h = (h ^ (h >> 27)) * 0x94D049BB133111EBull;
    return h ^ (h >> 31);
}

/// Per vertex, its place, to the bit: what a tool left alone did not move.
std::vector<u64> PlaceKeys(const Loops& loops) {
    std::vector<u64> keys(loops.at.size());
    for (usize v = 0; v < keys.size(); ++v)
        for (const f32 c : loops.at[v].data)
            keys[v] = Mix(keys[v] ^ std::bit_cast<u32>(c == 0.0f ? 0.0f : c)); // -0 is 0
    return keys;
}

/// The side from corner @p k of @p loop on, by its places and the way it runs,
/// which is the other way in the face across it.
u64 SideKey(std::span<const u32> loop, usize k, const std::vector<u64>& places) {
    return Mix(places[loop[k]] ^ Mix(places[loop[(k + 1) % loop.size()]]));
}

/// The same from whichever corner the loop is told.
u64 FaceKey(std::span<const u32> loop, const std::vector<u64>& places) {
    u64 key = loop.size();
    for (usize k = 0; k < loop.size(); ++k)
        key += SideKey(loop, k, places);
    return key;
}

/// Face @p face's triangles into @p cut, by vertex.
void CutFace(const Loops& loops, u32 face, std::vector<u32>& cut) {
    cut.clear();
    const std::span<const u32> loop = loops.Of(face);
    geom::TriangulateFace(loop, loops.at, {}, cut);
    for (u32& corner : cut)
        corner = loop[corner];
}

/// Faces as triangles, to ask how near a point is to them.
struct Surface {
    std::vector<Vector3f> at;
    std::vector<u32> triangles;
    geom::TriangleBvh tree;

    void Add(const Loops& loops, u32 face, std::vector<u32>& cut) {
        CutFace(loops, face, cut);
        for (const u32 v : cut) {
            triangles.push_back(static_cast<u32>(at.size()));
            at.push_back(loops.at[v]);
        }
    }
    void Build() {
        if (!triangles.empty())
            tree.build(triangles, at);
    }
    geom::PointHit Nearest(const Vector3f& to, f32 within) const {
        return tree.empty() ? geom::PointHit{} : tree.closestPoint(to, within);
    }
};

/// Whether face @p face lies on @p hidden rather than on @p shown, by the
/// middles of its triangles: three quarters of it, so that one across the
/// border of the two is shown.
bool LiesOn(const Loops& loops, u32 face, const Surface& hidden, const Surface& shown, std::vector<u32>& cut) {
    CutFace(loops, face, cut);
    const auto areaOf = [&](usize t) {
        const Vector3f a = loops.at[cut[t]];
        return cross(loops.at[cut[t + 1]] - a, loops.at[cut[t + 2]] - a).length() * 0.5f;
    };
    f32 whole = 0.0f;
    for (usize t = 0; t + 2 < cut.size(); t += 3)
        whole += areaOf(t);
    if (!(whole > 0.0f))
        return false;
    const f32 size = std::sqrt(whole);
    f32 covered = 0.0f;
    for (usize t = 0; t + 2 < cut.size(); t += 3) {
        const Vector3f middle = (loops.at[cut[t]] + loops.at[cut[t + 1]] + loops.at[cut[t + 2]]) * (1.0f / 3.0f);
        const geom::PointHit on = hidden.Nearest(middle, size * 0.5f);
        if (!on.hit())
            continue;
        const geom::PointHit off = shown.Nearest(middle, size * 0.5f);
        if (!off.hit() || on.distance + size * 1e-3f < off.distance)
            covered += areaOf(t);
    }
    return covered >= whole * 0.75f;
}

const std::vector<u8>* FacesAt(const HiddenFaces::Row& row, const wem::Mesh* mesh) {
    if (row.from.size() == 1 && row.from.front().of.get() == mesh)
        return &row.from.front().faces;
    for (const auto& [of, faces] : row.before)
        if (of.lock().get() == mesh)
            return &faces;
    return nullptr;
}

/// @p row's `from` is @p now from here on.
void Settle(HiddenFaces::Row& row, std::shared_ptr<const wem::Mesh> now, std::vector<u8> faces) {
    if (row.from.size() == 1 && row.from.front().of != now) {
        const HiddenFaces::Source& was = row.from.front();
        std::erase_if(row.before, [&](const auto& state) {
            const std::shared_ptr<const wem::Mesh> of = state.first.lock();
            return !of || of == was.of || of == now;
        });
        if (row.before.size() >= kStatesKept)
            row.before.erase(row.before.begin());
        row.before.emplace_back(was.of, was.faces);
    }
    row.from.clear();
    row.from.push_back({std::move(now), std::move(faces)});
    row.placesOnly = false;
    row.settled = true;
}

/// The one of @p row's parts that @p mesh is, face for face and place for
/// place: a merge taken back, whose meshes may lie on each other.
const std::vector<u8>* FacesOfPart(const HiddenFaces::Row& row, const wem::Mesh& mesh) {
    if (row.parts.empty())
        return nullptr;
    const Loops now = LoopsOf(mesh);
    for (auto part = row.parts.rbegin(); part != row.parts.rend(); ++part) {
        const Loops was = LoopsOf(*part->of);
        if (was.at == now.at && SameFaces(was, now))
            return &part->faces;
    }
    return nullptr;
}

std::shared_ptr<const wem::Mesh> StateOf(EditSession& session, u32 mesh, const PreparedMesh& view) {
    return view.copy ? view.copy : session.ShareMesh(mesh);
}

void ReadAt(HiddenFaces::Row& row, const PreparedMesh& view) {
    row.topology = view.key.topology;
    row.positions = view.key.positions;
    row.copy = view.copy.get();
}

} // namespace

bool HiddenFaces::Any() const {
    return std::any_of(meshes.begin(), meshes.end(), [](const Row& row) { return !row.faces.empty(); });
}

std::vector<u8> CarryHiddenFaces(std::span<const HiddenFaces::Source> from, const wem::Mesh& to, bool placesOnly) {
    if (std::none_of(from.begin(), from.end(), [](const HiddenFaces::Source& s) { return s.of && AnySet(s.faces); }))
        return {};
    std::vector<Loops> was;
    for (const HiddenFaces::Source& source : from)
        was.push_back(source.of ? LoopsOf(*source.of) : Loops{});
    const Loops now = LoopsOf(to);
    if (from.size() == 1 && !placesOnly && SameFaces(was.front(), now))
        return from.front().faces;

    struct Face {
        u64 key = 0;
        u32 source = 0;
        u32 face = 0;
        bool left = true; ///< In no face's place on the other side.
    };
    const auto facesOf = [](const Loops& loops, const std::vector<u64>& places, u32 source, std::vector<Face>& out) {
        for (u32 f = 0; f < loops.FaceCount(); ++f)
            if (!loops.Of(f).empty())
                out.push_back({FaceKey(loops.Of(f), places), source, f});
    };
    std::vector<Face> olds, news;
    std::vector<std::vector<u64>> oldPlaces;
    for (u32 s = 0; s < was.size(); ++s) {
        oldPlaces.push_back(PlaceKeys(was[s]));
        facesOf(was[s], oldPlaces.back(), s, olds);
    }
    const std::vector<u64> places = PlaceKeys(now);
    facesOf(now, places, 0, news);
    // Two in one place are paired in order. The sort keeps it.
    const auto byKey = [](const Face& a, const Face& b) { return a.key < b.key; };
    std::stable_sort(olds.begin(), olds.end(), byKey);
    std::stable_sort(news.begin(), news.end(), byKey);
    const auto hiddenIn = [&](const Face& old) {
        const std::vector<u8>& faces = from[old.source].faces;
        return old.face < faces.size() && faces[old.face] != 0;
    };

    std::vector<u8> out(now.FaceCount(), 0);
    for (usize o = 0, n = 0; o < olds.size() && n < news.size();) {
        if (olds[o].key != news[n].key) {
            ++(olds[o].key < news[n].key ? o : n);
            continue;
        }
        out[news[n].face] = hiddenIn(olds[o]) ? 1 : 0;
        olds[o++].left = news[n++].left = false;
    }
    const bool lost =
        std::any_of(olds.begin(), olds.end(), [&](const Face& old) { return old.left && hiddenIn(old); });
    if (lost && !placesOnly) {
        // Which way the faces that are gone went, by the sides they had.
        constexpr u8 kHidden = 1, kShown = 2;
        std::unordered_map<u64, u8> sides;
        Surface hidden, shown;
        std::vector<u32> cut;
        for (const Face& old : olds) {
            if (!old.left)
                continue;
            const bool gone = hiddenIn(old);
            const std::span<const u32> loop = was[old.source].Of(old.face);
            for (usize k = 0; k < loop.size(); ++k)
                sides[SideKey(loop, k, oldPlaces[old.source])] |= gone ? kHidden : kShown;
            (gone ? hidden : shown).Add(was[old.source], old.face, cut);
        }
        hidden.Build();
        shown.Build();
        for (const Face& made : news) {
            if (!made.left)
                continue;
            const std::span<const u32> loop = now.Of(made.face);
            u8 kept = 0;
            for (usize k = 0; k < loop.size(); ++k)
                if (const auto side = sides.find(SideKey(loop, k, places)); side != sides.end())
                    kept |= side->second;
            out[made.face] = kept == kHidden || (kept == 0 && LiesOn(now, made.face, hidden, shown, cut)) ? 1 : 0;
        }
    }
    return AnySet(out) ? out : std::vector<u8>{};
}

void SetHiddenFaces(EditSession& session, u32 mesh, const PreparedMesh& view, std::vector<u8> faces) {
    HiddenFaces& hidden = session.State<HiddenFaces>();
    if (hidden.meshes.size() <= mesh)
        hidden.meshes.resize(static_cast<usize>(mesh) + 1);
    HiddenFaces::Row& row = hidden.meshes[mesh];
    if (!AnySet(faces))
        faces.clear();
    // The states before had the set that was: an undo reads this one instead.
    row = {};
    row.faces = faces;
    ReadAt(row, view);
    Settle(row, StateOf(session, mesh, view), std::move(faces));
    ++hidden.serial;
}

bool ShowHiddenFaces(EditSession& session) {
    HiddenFaces& hidden = session.State<HiddenFaces>();
    const bool any = hidden.Any();
    hidden.meshes.clear();
    hidden.gone.clear();
    hidden.serial += any ? 1u : 0u;
    return any;
}

void FollowHiddenFaces(EditSession& session) {
    HiddenFaces& hidden = session.State<HiddenFaces>();
    const ElementViews* views = session.ElementCache().Get<ElementViews>();
    if (hidden.meshes.empty() || !views || views->meshNumbering != session.MeshNumbering())
        return;
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const bool live = session.HasLive();
    for (u32 m = 0; m < hidden.meshes.size() && m < model.meshes.size(); ++m) {
        HiddenFaces::Row& row = hidden.meshes[m];
        const PreparedMesh* view = views->Of(m);
        if (row.from.empty() || !view || view->key.topology != session.TopologyNumbering(m))
            continue;
        const bool renumbered = row.topology != view->key.topology || row.copy != view->copy.get();
        const bool moved = row.positions != view->key.positions;
        if (!renumbered && !moved && (live || row.settled))
            continue;
        std::vector<u8> faces = row.faces;
        const auto carry = [&] {
            if (renumbered)
                faces = CarryHiddenFaces(row.from, view->View(model, m), row.placesOnly);
        };
        if (live) {
            carry();
            row.settled = false;
        } else {
            std::shared_ptr<const wem::Mesh> now = StateOf(session, m, *view);
            const std::vector<u8>* had = FacesAt(row, now.get());
            if (!had && renumbered)
                had = FacesOfPart(row, view->View(model, m));
            if (had)
                faces = *had;
            else
                carry();
            Settle(row, std::move(now), faces);
        }
        ReadAt(row, *view);
        if (faces != row.faces) {
            row.faces = std::move(faces);
            ++hidden.serial;
        }
    }
}

void FollowHiddenMeshes(HiddenFaces& hidden, std::span<const u32> through, u32 count, u32 changed, bool restored) {
    if (hidden.meshes.empty() && hidden.gone.empty())
        return;
    std::vector<HiddenFaces::Row> rows(count);
    std::vector<u8> held(count, 0);
    std::vector<HiddenFaces::Source> left;
    for (u32 from = 0; from < through.size(); ++from) {
        HiddenFaces::Row row = from < hidden.meshes.size() ? std::move(hidden.meshes[from]) : HiddenFaces::Row{};
        if (through[from] < count) {
            held[through[from]] = 1;
            rows[through[from]] = std::move(row);
        } else {
            std::move(row.from.begin(), row.from.end(), std::back_inserter(left));
        }
    }
    // A mesh new to the list has the places of `of`'s faces, or none of them.
    const auto give = [&](const std::vector<HiddenFaces::Source>& of) {
        for (u32 m = 0; m < count; ++m)
            if (!held[m] && !of.empty()) {
                rows[m].from = of;
                rows[m].placesOnly = true;
                if (changed < count)
                    rows[m].parts = rows[changed].parts;
            }
    };
    if (changed < count) {
        HiddenFaces::Row& merged = rows[changed];
        std::move(left.begin(), left.end(), std::back_inserter(merged.from));
        merged.topology = ~0u;
        merged.settled = false;
        if (count < through.size())
            for (const HiddenFaces::Source& part : merged.from) {
                if (!part.of)
                    continue;
                std::erase_if(merged.parts, [&](const HiddenFaces::Source& was) { return was.of == part.of; });
                merged.parts.push_back(part);
            }
        if (merged.parts.size() > kStatesKept)
            merged.parts.erase(merged.parts.begin(), merged.parts.end() - kStatesKept);
        give(merged.from);
    } else if (restored) {
        give(hidden.gone);
    } else {
        std::move(left.begin(), left.end(), std::back_inserter(hidden.gone));
        if (hidden.gone.size() > kStatesKept)
            hidden.gone.erase(hidden.gone.begin(), hidden.gone.end() - kStatesKept);
    }
    hidden.meshes = std::move(rows);
    ++hidden.serial;
}

} // namespace whiteout::flakes::edit
