#include "edit/fracture_draft.h"

#include "edit/physics_forces.h"
#include "edit/physics_wire.h"
#include "edit/work_time.h"

#include <whiteout/models/wem/anim/animator.h>
#include <whiteout/models/wem/anim/stages.h>
#include <whiteout/models/wem/diagnostics.h>
#include <whiteout/models/wem/physics/bake.h>
#include <whiteout/models/wem/geometry/repair.h>
#include <whiteout/models/wem/geometry/triangulation.h>
#include <whiteout/models/wem/meshes/remove.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <map>
#include <utility>

namespace whiteout::flakes::edit {

namespace {

namespace geom = wem::geom;
namespace fr = wem::geom::fracture;

constexpr u32 kNone = ~0u;
constexpr u32 kShades = 6;

f32 Distance2(const Vector3f& a, const Vector3f& b) {
    const Vector3f d = a - b;
    return d.dot(d);
}

/// The faces @p faces of @p source (with connectivity) as a mesh of their own:
/// every layer, the skin, the sections and the stored rows carried.
wem::Mesh ExtractFaces(const wem::Mesh& source, std::span<const u32> faces) {
    const geom::Topology& topology = source.topology();
    std::vector<u32> newVertex(source.vertexCount(), kNone);
    std::vector<u32> oldVertex;
    std::vector<std::vector<geom::HalfedgeId>> loops;
    geom::FaceSet set;
    std::vector<u32> loop;
    for (const u32 f : faces) {
        loop.clear();
        loops.emplace_back();
        const geom::HalfedgeId first = topology.halfedge(geom::FaceId(f));
        geom::HalfedgeId h = first;
        do {
            const u32 v = topology.from(h).value();
            if (newVertex[v] == kNone) {
                newVertex[v] = static_cast<u32>(oldVertex.size());
                oldVertex.push_back(v);
            }
            loop.push_back(newVertex[v]);
            loops.back().push_back(h);
            h = topology.next(h);
        } while (h != first);
        set.addFace(loop);
    }
    set.vertexCount = static_cast<u32>(oldVertex.size());
    geom::RepairResult repaired = geom::Repair(set);
    oldVertex.resize(repaired.faces.vertexCount);
    for (const geom::VertexSplit& split : repaired.log.splits)
        if (split.created < oldVertex.size() && split.original < oldVertex.size())
            oldVertex[split.created] = oldVertex[split.original];
    std::vector<u32> survivor;
    {
        std::size_t dropped = 0;
        for (u32 f = 0; f < faces.size(); ++f) {
            if (dropped < repaired.log.droppedFaces.size() && repaired.log.droppedFaces[dropped].index == f) {
                ++dropped;
                continue;
            }
            survivor.push_back(f);
        }
    }

    wem::Mesh out;
    out.name = source.name;
    out.lodLevel = source.lodLevel;
    out.sections = source.sections;
    out.setFaceSet(repaired.faces);
    if (!out.ensureConnectivity().ok())
        return wem::Mesh{};
    for (const geom::AttrLayer& layer : source.attributes.layers())
        out.attributes.create(layer.name, layer.domain, layer.type, layer.storage);
    const auto copy = [](const geom::AttrLayer& s, geom::AttrLayer& o, u32 from, u32 to) {
        const u32 stride = geom::AttrTypeSize(s.type);
        if ((from + 1) * static_cast<std::size_t>(stride) <= s.data.size() &&
            (to + 1) * static_cast<std::size_t>(stride) <= o.data.size())
            std::memcpy(o.data.write().data() + static_cast<std::size_t>(to) * stride,
                        s.data.data() + static_cast<std::size_t>(from) * stride, stride);
    };
    const geom::Topology& built = std::as_const(out).topology();
    for (const geom::AttrLayer& layer : source.attributes.layers()) {
        geom::AttrLayer* target = out.attributes.layer(layer.name, layer.domain);
        if (target == nullptr)
            continue;
        switch (layer.domain) {
        case geom::Domain::Vertex:
            for (u32 v = 0; v < oldVertex.size(); ++v)
                copy(layer, *target, oldVertex[v], v);
            break;
        case geom::Domain::Face:
            for (u32 f = 0; f < survivor.size(); ++f)
                copy(layer, *target, faces[survivor[f]], f);
            break;
        case geom::Domain::Halfedge:
        case geom::Domain::Edge:
            for (u32 f = 0; f < survivor.size(); ++f) {
                geom::HalfedgeId h = built.halfedge(geom::FaceId(f));
                for (const geom::HalfedgeId from : loops[survivor[f]]) {
                    if (layer.domain == geom::Domain::Halfedge)
                        copy(layer, *target, from.value(), h.value());
                    else
                        copy(layer, *target, geom::Topology::edge(from).value(), geom::Topology::edge(h).value());
                    h = built.next(h);
                }
            }
            break;
        case geom::Domain::Mesh:
            target->data = layer.data;
            break;
        default:
            break;
        }
    }
    if (!source.skin.empty()) {
        out.skin.offsets.assign(1, 0);
        for (const u32 v : oldVertex)
            out.skin.appendVertex(v < source.skin.vertexCount() ? source.skin.forVertex(v)
                                                                : std::span<const geom::Influence>{});
    }
    // The rows the faces were drawn as, in the new numbering.
    if (!source.triangulation.empty()) {
        geom::FaceTriangulationBuilder rows(static_cast<u32>(survivor.size()));
        std::vector<u32> row;
        bool any = false;
        for (u32 f = 0; f < survivor.size(); ++f) {
            const auto stored = source.triangulation.row(faces[survivor[f]]);
            if (stored.empty())
                continue;
            row.clear();
            for (const u32 v : stored)
                row.push_back(v < newVertex.size() ? newVertex[v] : kNone);
            if (std::find(row.begin(), row.end(), kNone) == row.end()) {
                rows.set(f, row);
                any = true;
            }
        }
        if (any)
            out.triangulation = rows.build();
    }
    out.invalidateConnectivity();
    out.recomputeBounds();
    return out;
}

/// The display copy: each made mesh replaced by one mesh per piece.
void SplitPieces(FractureDraft& draft) {
    wem::Model& model = draft.display.models[draft.model];
    const u32 count = static_cast<u32>(draft.result.pieces.size());
    // By its bone, or with the skeleton cut by any bone of its own.
    const std::vector<u32> pieceOf = fr::PieceOfNode(draft.result, model.nodes.size());
    std::vector<u8> drop(model.meshes.size(), 0);
    std::vector<wem::Mesh> added;
    std::vector<u32> addedPiece;
    std::vector<u32> addedSource;
    for (u32 i = 0; i < draft.result.made.size(); ++i) {
        const u32 t = draft.result.made[i];
        if (t >= model.meshes.size() || drop[t] != 0)
            continue;
        // An outside mesh is its target's own; an inside mesh stands for it too.
        const u32 target = i / 2 < draft.spec.targets.size() ? draft.spec.targets[i / 2].mesh : kNone;
        wem::Mesh source = model.meshes[t];
        source.invalidateConnectivity();
        if (!source.ensureConnectivity().ok())
            continue;
        const geom::FaceSet& set = source.faceSet();
        std::vector<std::vector<u32>> faces(count);
        u32 corner = 0;
        for (u32 f = 0; f < set.faceCount(); ++f) {
            const u32 v = set.cornerVertex[corner];
            corner += set.faceValence[f];
            if (v >= source.skin.vertexCount() || source.skin.forVertex(v).empty())
                continue;
            const u32 bone = source.skin.forVertex(v).front().bone;
            if (bone < pieceOf.size() && pieceOf[bone] < count)
                faces[pieceOf[bone]].push_back(f);
        }
        for (u32 p = 0; p < count; ++p) {
            if (faces[p].empty())
                continue;
            wem::Mesh piece = ExtractFaces(source, faces[p]);
            if (piece.faceCount() == 0)
                continue;
            piece.name = source.name + " #" + std::to_string(p + 1);
            added.push_back(std::move(piece));
            addedPiece.push_back(p);
            addedSource.push_back(target);
        }
        drop[t] = 1;
    }
    // What stays keeps its own index, but for the whole meshes the break hid.
    for (u32 m = 0; m < drop.size(); ++m) {
        if (drop[m] != 0)
            continue;
        const bool whole = std::find(draft.result.sources.begin(), draft.result.sources.end(), m) !=
                           draft.result.sources.end();
        draft.sourceOfMesh.push_back(whole ? kNone : m);
    }
    wem::Diagnostics ignored;
    wem::RemoveMeshes(draft.display, draft.model, drop, ignored);
    draft.pieceOfMesh.assign(model.meshes.size(), kNone);
    draft.meshesOfPiece.assign(count, {});
    for (std::size_t i = 0; i < added.size(); ++i) {
        draft.meshesOfPiece[addedPiece[i]].push_back(static_cast<u32>(model.meshes.size()));
        draft.pieceOfMesh.push_back(addedPiece[i]);
        draft.sourceOfMesh.push_back(addedSource[i]);
        model.meshes.push_back(std::move(added[i]));
    }
}

/// The cracks: an outside edge two pieces share. The cut makes both sides'
/// points from one key, so they meet bit for bit.
void FindCracks(FractureDraft& draft) {
    const wem::Model& model = draft.display.models[draft.model];
    using Skin = std::array<geom::Influence, 4>;
    struct Side {
        u32 piece;
        Vector3f a, b;
        Skin skinA{}, skinB{};
    };
    const bool skinned = draft.spec.cutSkeleton;
    const auto skinOf = [](const wem::Mesh& mesh, u32 v) {
        Skin skin{};
        if (v < mesh.skin.vertexCount()) {
            const auto list = mesh.skin.forVertex(v);
            for (std::size_t k = 0; k < list.size() && k < skin.size(); ++k)
                skin[k] = list[k];
        }
        return skin;
    };
    std::map<std::array<u32, 6>, std::vector<Side>> edges;
    for (u32 m = 0; m < draft.pieceOfMesh.size() && m < model.meshes.size(); ++m) {
        const u32 piece = draft.pieceOfMesh[m];
        if (piece == kNone)
            continue;
        const wem::Mesh& mesh = model.meshes[m];
        const auto positions = mesh.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        const auto made = mesh.attributes.get<const u8>(geom::names::kFractureMade, geom::Domain::Face);
        const geom::FaceSet& set = mesh.faceSet();
        u32 corner = 0;
        for (u32 f = 0; f < set.faceCount(); ++f) {
            const u32 n = set.faceValence[f];
            if (f >= made.size() || made[f] == 0) {
                for (u32 k = 0; k < n; ++k) {
                    const u32 a = set.cornerVertex[corner + k];
                    const u32 b = set.cornerVertex[corner + (k + 1) % n];
                    if (a >= positions.size() || b >= positions.size())
                        continue;
                    std::array<u32, 6> key;
                    std::memcpy(key.data(), &positions[a], sizeof(Vector3f));
                    std::memcpy(key.data() + 3, &positions[b], sizeof(Vector3f));
                    if (std::lexicographical_compare(key.begin() + 3, key.end(), key.begin(), key.begin() + 3))
                        std::rotate(key.begin(), key.begin() + 3, key.end());
                    Side side{piece, positions[a], positions[b]};
                    if (skinned) {
                        side.skinA = skinOf(mesh, a);
                        side.skinB = skinOf(mesh, b);
                    }
                    edges[key].push_back(side);
                }
            }
            corner += n;
        }
    }
    for (const auto& [key, sides] : edges) {
        for (std::size_t i = 0; i < sides.size(); ++i) {
            bool seen = false, other = false;
            for (std::size_t j = 0; j < sides.size(); ++j) {
                seen = seen || (j < i && sides[j].piece == sides[i].piece);
                other = other || sides[j].piece != sides[i].piece;
            }
            if (seen || !other)
                continue;
            draft.cracks.push_back(sides[i].a);
            draft.cracks.push_back(sides[i].b);
            draft.crackPiece.push_back(sides[i].piece);
            if (skinned) {
                draft.crackSkin.push_back(sides[i].skinA);
                draft.crackSkin.push_back(sides[i].skinB);
            }
        }
    }
}

/// Each piece's lowest point, over its display meshes.
void PieceLows(FractureDraft& draft) {
    const wem::Model& model = draft.display.models[draft.model];
    draft.pieceLow.assign(draft.result.pieces.size(), 1e30f);
    for (u32 m = 0; m < draft.pieceOfMesh.size() && m < model.meshes.size(); ++m) {
        const u32 p = draft.pieceOfMesh[m];
        if (p == kNone)
            continue;
        for (const Vector3f& q :
             model.meshes[m].attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex))
            draft.pieceLow[p] = std::min(draft.pieceLow[p], q.z);
    }
}

/// Six shades over the pieces, a neighbour's never repeated where it can be
/// helped: greedy, in piece order (§7.2).
std::vector<u8> Shades(const fr::FractureResult& result) {
    const u32 count = static_cast<u32>(result.pieces.size());
    std::vector<std::vector<u32>> next(count);
    for (const fr::PieceLink& link : result.links)
        if (link.a < count && link.b < count) {
            next[link.a].push_back(link.b);
            next[link.b].push_back(link.a);
        }
    std::vector<u8> shade(count, 0);
    for (u32 p = 0; p < count; ++p) {
        std::array<bool, kShades> taken{};
        for (const u32 q : next[p])
            if (q < p)
                taken[shade[q]] = true;
        u8 pick = static_cast<u8>(p % kShades);
        for (u8 s = 0; s < kShades; ++s)
            if (!taken[s]) {
                pick = s;
                break;
            }
        shade[p] = pick;
    }
    return shade;
}

} // namespace

bool FractureSettings::SameBreak(const FractureSettings& o) const {
    // What places the cells: the seeds' draw, which the centre moves only where
    // pieces are smaller near it, or the planes.
    const bool centre = nearBlast <= 0.0f ||
                        (blastSet == o.blastSet && blastCentre == o.blastCentre && blastRadius == o.blastRadius);
    // *Slices* do not read *Smallest*: a plane placed by hand cuts what it
    // crosses, however little that is.
    const bool cells = method != 0 ? planes == o.planes && cutSkeleton == o.cutSkeleton
                                   : total == o.total && nearBlast == o.nearBlast && centre && even == o.even &&
                                         grain == o.grain && stretch == o.stretch && smallest == o.smallest;
    return name == o.name && targets == o.targets && method == o.method && cells && seed == o.seed &&
           openParts == o.openParts && thickness == o.thickness && inside == o.inside &&
           filling == o.filling && fillingTexture == o.fillingTexture && fillingUvs == o.fillingUvs &&
           mapSize == o.mapSize && uvScale == o.uvScale && keepWhole == o.keepWhole &&
           // The whole mesh drawn before the start is kept whatever `keepWhole` says.
           before == o.before;
}

void DefaultBlast(const Vector3f& low, const Vector3f& high, Vector3f& centre, f32& radius) {
    centre = Vector3f((low.x + high.x) * 0.5f, (low.y + high.y) * 0.5f, low.z + 0.3f * (high.z - low.z));
    radius = 1.5f * (high - low).length() * 0.5f;
}

bool BlastOf(const wem::Document& document, u32 model, const FractureSettings& settings, const FractureDraft* draft,
             Vector3f& centre, f32& radius) {
    if (settings.blastSet) {
        centre = settings.blastCentre;
        radius = settings.blastRadius;
        return true;
    }
    Vector3f low, high;
    if (draft && draft->model == model && draft->settings.targets == settings.targets) {
        low = draft->low;
        high = draft->high;
    } else if (!TargetBox(document, model, settings, low, high)) {
        return false;
    }
    DefaultBlast(low, high, centre, radius);
    return true;
}

bool TargetBox(const wem::Document& document, u32 model, const FractureSettings& settings, Vector3f& low,
               Vector3f& high) {
    if (model >= document.models.size())
        return false;
    const wem::Model& owner = document.models[model];
    bool any = false;
    for (const FractureTargetRow& row : settings.targets) {
        if (row.mesh >= owner.meshes.size())
            continue;
        for (const Vector3f& p : owner.meshes[row.mesh].attributes.get<Vector3f>(geom::names::kPosition,
                                                                                geom::Domain::Vertex)) {
            low = any ? Vector3f(std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)) : p;
            high = any ? Vector3f(std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)) : p;
            any = true;
        }
    }
    return any;
}

std::shared_ptr<FractureDraft> MakeFractureDraft(const wem::Document& document, u32 model,
                                                 const FractureSettings& settings, u64 generation, u32 revision,
                                                 const FractureDraft* previous) {
    const auto started = std::chrono::steady_clock::now();
    auto draft = std::make_shared<FractureDraft>();
    draft->generation = generation;
    draft->revision = revision;
    draft->model = model;
    draft->settings = settings;
    if (!TargetBox(document, model, settings, draft->low, draft->high)) {
        draft->result.refusal = fr::Refusal::Missing;
        return draft;
    }
    Vector3f centre = settings.blastCentre;
    f32 radius = settings.blastRadius;
    if (!settings.blastSet)
        DefaultBlast(draft->low, draft->high, centre, radius);

    fr::FractureSpec& spec = draft->spec;
    spec.name = settings.name;
    for (const FractureTargetRow& row : settings.targets)
        spec.targets.push_back({row.mesh, row.pieces});
    spec.seed = settings.seed;
    spec.nearBlast = settings.nearBlast;
    spec.blastCentre = centre;
    spec.blastRadius = radius;
    spec.even = settings.even;
    spec.grain = static_cast<fr::Grain>(std::min<u8>(settings.grain, 3));
    spec.stretch = settings.stretch;
    // A plane placed by hand cuts what it crosses, however little that is.
    spec.smallest = settings.method != 0 ? 0.0f : settings.smallest;
    spec.openParts = settings.openParts != 0 ? fr::OpenParts::Thicken : fr::OpenParts::Solid;
    spec.thickness = settings.thickness;
    spec.inside = settings.inside;
    spec.uvScale = settings.uvScale;
    // The whole meshes are what draws before the start, so they are kept.
    const bool wholeBefore = WholeBefore(document, model, settings);
    spec.keepWhole = settings.keepWhole || wholeBefore;
    spec.method = settings.method != 0 ? fr::Method::Slices : fr::Method::Fracture;
    spec.total = settings.total;
    for (const FracturePlane& plane : settings.planes)
        spec.planes.push_back(SliceOf(plane));
    spec.cutSkeleton = settings.SkeletonCut();
    // With no plane there is nothing to cut along.
    if (settings.method != 0 && settings.planes.empty()) {
        draft->result.refusal = fr::Refusal::NoPieces;
        return draft;
    }
    spec.fillingUvs = settings.fillingUvs != 0 ? fr::FillingUvs::Square : fr::FillingUvs::Tiled;
    spec.mapSize = settings.mapSize;
    const bool keep = previous && previous->revision == revision && previous->model == model &&
                      previous->result.ok() && previous->settings.SameBreak(settings);
    if (keep) {
        draft->broken = previous->broken;
        draft->result = previous->result;
        draft->fillingMade = previous->fillingMade;
        spec.inside = previous->spec.inside;
    } else {
        draft->broken = document;
        // The filling's own material, made in the draft: Create writes both.
        if (settings.filling != 0) {
            const u32 slot = MakeFillingMaterial(draft->broken, model, settings);
            draft->fillingMade = slot != wem::kInvalidIndex;
            spec.inside = slot;
        }
        draft->result = fr::BreakModel(draft->broken, model, spec);
        if (!draft->result.ok())
            return draft;
    }
    draft->document = draft->broken;

    // Static by place: a piece is static when the seed nearest its centroid
    // was (§7.3). The same break gives its own seeds back, which say exactly.
    const u32 count = static_cast<u32>(draft->result.pieces.size());
    draft->statics.assign(count, 0);
    const auto among = [](const std::vector<Vector3f>& places, const std::vector<Vector3f>& own) {
        return std::any_of(own.begin(), own.end(), [&](const Vector3f& q) {
            return std::find(places.begin(), places.end(), q) != places.end();
        });
    };
    for (u32 p = 0; p < count; ++p) {
        const fr::FracturePiece& piece = draft->result.pieces[p];
        // Its places as `KeepStaticPlaces` wrote them.
        const std::vector<Vector3f> own = PiecePlaces(draft->result, p, settings.method != 0);
        const bool fixed = among(settings.staticPlaces, own);
        if (fixed || among(settings.freePlaces, own)) {
            draft->statics[p] = fixed ? 1 : 0;
            continue;
        }
        const Vector3f c = piece.centroid;
        f32 still = 1e30f;
        f32 free = 1e30f;
        for (const Vector3f& s : settings.staticPlaces)
            still = std::min(still, Distance2(c, s));
        for (const Vector3f& s : settings.freePlaces)
            free = std::min(free, Distance2(c, s));
        draft->statics[p] = !settings.staticPlaces.empty() && still <= free ? 1 : 0;
    }
    FracturePhysics& physics = draft->physics;
    physics.name = draft->result.helper != wem::kInvalidNode && draft->result.helper < draft->document.models[model].nodes.size()
                       ? draft->document.models[model].nodes.nodes[draft->result.helper].name
                       : (settings.name.empty() ? std::string("Fracture") : settings.name);
    physics.material = settings.material;
    physics.hullPoints = settings.hullPoints;
    physics.splitHollow = settings.splitHollow;
    physics.statics = draft->statics;
    physics.centre = centre;
    physics.radius = radius;
    physics.strength = settings.strength;
    physics.length = settings.length;
    physics.clip = settings.clip;
    physics.at = settings.at;
    physics.timeScale = settings.timeScale;
    physics.clipSeconds = settings.clipSeconds;
    physics.decayFollows = settings.decayFollows;
    physics.push = settings.push;
    physics.release = settings.release;
    physics.over = settings.over;
    physics.loosen = settings.loosen;
    physics.before = settings.before;
    physics.wholeBefore = wholeBefore;
    physics.cutRagdoll = settings.SkeletonCut() && settings.cutRagdoll;
    // Its own material: the one this draft made, or the opened fracture's.
    physics.fillingMade = draft->fillingMade || (settings.filling == 0 && settings.insideMade);
    draft->made = BuildFracturePhysics(draft->document, model, spec, draft->result, physics);

    draft->display = draft->document;
    // The tool draws the pieces, whatever the model draws before its start:
    // their gate off, and the whole meshes out of every profile again.
    if (draft->made.piecesGate != wem::kInvalidNode) {
        wem::Model& shown = draft->display.models[model];
        const auto ungate = [](wem::MeshSection& section) {
            std::erase_if(section.native.entries,
                          [](const auto& entry) { return entry.name == wem::kSectionVisibilityNode; });
        };
        for (const u32 mesh : draft->result.made)
            if (mesh < shown.meshes.size())
                std::for_each(shown.meshes[mesh].sections.begin(), shown.meshes[mesh].sections.end(), ungate);
        for (const u32 mesh : draft->result.sources)
            if (mesh < shown.meshes.size())
                for (wem::MeshSection& section : shown.meshes[mesh].sections) {
                    ungate(section);
                    section.profiles = 0;
                }
    }
    SplitPieces(*draft);
    FindCracks(*draft);
    PieceLows(*draft);
    draft->shade = Shades(draft->result);
    draft->seconds = static_cast<f32>(WorkSeconds(started));
    return draft;
}

void KeepStaticPlaces(const FractureDraft& draft, const std::vector<u8>& statics, FractureSettings& settings) {
    settings.staticPlaces.clear();
    settings.freePlaces.clear();
    for (u32 p = 0; p < draft.result.pieces.size(); ++p) {
        std::vector<Vector3f>& into = p < statics.size() && statics[p] != 0 ? settings.staticPlaces : settings.freePlaces;
        for (const Vector3f& place : PiecePlaces(draft.result, p, draft.settings.method != 0))
            into.push_back(place);
    }
    // All dynamic is the default, and needs no places.
    if (settings.staticPlaces.empty())
        settings.freePlaces.clear();
}

std::vector<u8> ApplyStayRule(const FractureDraft& draft, std::vector<u8> statics, StayRule rule, f32 height,
                              const Vector3f& centre, f32 radius) {
    const u32 count = static_cast<u32>(draft.result.pieces.size());
    statics.resize(count, 0);
    const f32 tall = draft.high.z - draft.low.z;
    for (u32 p = 0; p < count; ++p) {
        const f32 low = p < draft.pieceLow.size() ? draft.pieceLow[p] : 0.0f;
        switch (rule) {
        case StayRule::Below:
            statics[p] = statics[p] != 0 || low < height ? 1 : 0;
            break;
        case StayRule::OutsideBlast: {
            const Vector3f d = draft.result.pieces[p].centroid - centre;
            if (d.dot(d) > radius * radius)
                statics[p] = 1;
            break;
        }
        case StayRule::Ground:
            // The grid is z = 0.
            if (std::abs(low) <= 0.01f * tall)
                statics[p] = 1;
            break;
        case StayRule::AllDynamic:
            statics[p] = 0;
            break;
        case StayRule::Invert:
            statics[p] = statics[p] != 0 ? 0 : 1;
            break;
        }
    }
    return statics;
}

void PoseFractureRun(const FractureDraft& draft, const wem::BakeRun& run, f32 seconds, wem::Pose& pose) {
    const wem::Animator animator(draft.document, draft.model);
    RecordedStepPose(draft.document, draft.model, animator, run, run.stepAt(seconds), pose);
}

FractureReadout ReadFractureRun(const FractureDraft& draft, const wem::BakeRun& run, const Vector3f& centre,
                                f32 radius) {
    FractureReadout out;
    if (run.clip >= draft.document.clips.size() || run.recorded() == 0)
        return out;
    out.clipEnd = draft.document.clips[run.clip].duration;
    // The engine's sleep thresholds, in model units.
    const f32 metre = wem::UnitsPerMetre(wem::GameOf(draft.document.defaultProfile));
    const f32 still = 0.05f * metre;
    constexpr f32 kStillTurn = 5.0f * 3.14159265f / 180.0f;
    const u32 count = static_cast<u32>(draft.result.pieces.size());
    const u32 from = run.stepAt(std::max(draft.settings.at, 0.0f));
    // The clip's end, not a post-roll past it.
    const u32 last = std::min(run.first + run.steps, run.recorded() - 1);
    const wem::Animator animator(draft.document, draft.model);
    wem::Pose pose;
    std::vector<Vector3f> was(count);
    std::vector<Matrix44f> turned(count);
    std::vector<u8> moving(count, 0);
    u32 lastMoving = from;
    const f32 dt = run.dt > 0.0f ? run.dt : 1.0f / 60.0f;
    for (u32 step = from; step <= last; ++step) {
        RecordedStepPose(draft.document, draft.model, animator, run, step, pose);
        for (u32 p = 0; p < count; ++p) {
            const fr::FracturePiece& piece = draft.result.pieces[p];
            if ((p < draft.statics.size() && draft.statics[p] != 0) || piece.node >= pose.skinning.size())
                continue;
            const Matrix44f& skin = pose.skinning[piece.node];
            const Vector3f at = transform_point(piece.centroid, skin);
            if (step > from) {
                // The turn between steps, from the trace of R_before^T R_now.
                f32 trace = 0.0f;
                for (u32 i = 0; i < 3; ++i)
                    for (u32 j = 0; j < 3; ++j)
                        trace += turned[p].data[i][j] * skin.data[i][j];
                const f32 turn = std::acos(std::clamp((trace - 1.0f) * 0.5f, -1.0f, 1.0f));
                const bool now = (at - was[p]).length() / dt > still || turn / dt > kStillTurn;
                moving[p] = now ? 1 : 0;
                if (now)
                    lastMoving = step;
            }
            was[p] = at;
            turned[p] = skin;
        }
    }
    const f32 tall = draft.high.z - draft.low.z;
    for (u32 p = 0; p < count; ++p) {
        if (p < draft.statics.size() && draft.statics[p] != 0)
            continue;
        out.movingAtEnd += moving[p];
        // Under the grid by more than a hundredth of the targets, having
        // started above it.
        if (draft.result.pieces[p].centroid.z >= 0.0f && was[p].z < -0.01f * tall)
            ++out.belowFloor;
        if ((was[p] - centre).length() > 3.0f * radius)
            ++out.flewFar;
    }
    if (out.movingAtEnd == 0) {
        const i32 clipStep = static_cast<i32>(std::min(lastMoving + 1, last));
        out.settledAt = clipStep < static_cast<i32>(run.times.size()) ? std::max(run.times[clipStep], 0.0f) : 0.0f;
    }
    return out;
}

Vector3f PieceColour(u8 shade, bool fixed) {
    // Lighter and darker steps of the one hue, so neighbours read apart.
    static constexpr std::array<f32, kShades> kSteps = {1.0f, 0.72f, 1.22f, 0.86f, 0.6f, 1.1f};
    const u32 base = fixed ? wire::kStatic : wire::kDynamic;
    const f32 k = kSteps[shade % kShades];
    const auto channel = [&](u32 shift) {
        return std::min(1.0f, static_cast<f32>((base >> shift) & 0xFFu) / 255.0f * k);
    };
    return Vector3f(channel(0), channel(8), channel(16));
}

Vector3f ReleaseColour(f32 share, u8 shade) {
    static constexpr std::array<f32, kShades> kSteps = {1.0f, 0.86f, 1.1f, 0.93f, 0.8f, 1.05f};
    const f32 t = std::clamp(share, 0.0f, 1.0f);
    const f32 k = kSteps[shade % kShades];
    const Vector3f first{1.0f, 0.86f, 0.22f};
    const Vector3f last{0.62f, 0.1f, 0.2f};
    const Vector3f c = first + (last - first) * t;
    return Vector3f(std::min(1.0f, c.x * k), std::min(1.0f, c.y * k), std::min(1.0f, c.z * k));
}

// ---- The worker -------------------------------------------------------------

FractureWorker::~FractureWorker() {
    Join();
}

void FractureWorker::Join() {
    if (thread_.joinable())
        thread_.join();
}

void FractureWorker::Start(std::unique_ptr<Wish> wish) {
    Join();
    running_ = true;
    done_ = false;
    made_.reset();
    // The wish moves into the thread, which owns it until it is done.
    wish->previous = draft_;
    thread_ = std::thread([this, owned = std::shared_ptr<Wish>(std::move(wish))] {
        made_ = MakeFractureDraft(owned->document, owned->model, owned->settings, owned->generation,
                                  owned->revision, owned->previous.get());
        done_ = true;
    });
}

void FractureWorker::Want(const wem::Document& document, u32 model, const FractureSettings& settings,
                          u64 generation, u32 revision) {
    auto wish = std::make_unique<Wish>();
    wish->document = document;
    wish->model = model;
    wish->settings = settings;
    wish->generation = generation;
    wish->revision = revision;
    if (running_) {
        pending_ = std::move(wish);
        return;
    }
    Start(std::move(wish));
}

bool FractureWorker::Poll() {
    if (!running_ || !done_)
        return false;
    Join();
    running_ = false;
    const bool landed = made_ != nullptr;
    if (landed)
        draft_ = std::move(made_);
    if (pending_)
        Start(std::move(pending_));
    return landed;
}

void FractureWorker::Wait() {
    Join();
}

bool FractureWorker::Running() const {
    return running_;
}

void FractureWorker::Clear() {
    pending_.reset();
    Join();
    running_ = false;
    made_.reset();
    draft_.reset();
}

} // namespace whiteout::flakes::edit
