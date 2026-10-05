#include "edit/fracture_edits.h"

#include "edit/node_edits.h"
#include "edit/physics_edits.h"
#include "edit/physics_fit.h"
#include "edit/physics_forces.h"
#include "edit/physics_simulate.h"
#include "edit/physics_tune.h"

#include <whiteout/models/m3/physics_cook.h>
#include <whiteout/models/wem/anim/track_read.h>
#include <whiteout/models/wem/geometry/fracture/cells.h>
#include <whiteout/models/wem/geometry/fracture/seeds.h>
#include <whiteout/models/wem/geometry/hull.h>
#include <whiteout/models/wem/meshes/remove.h>
#include <whiteout/models/wem/physics/bake.h>
#include <whiteout/models/wem/physics/crossing.h>
#include <whiteout/models/wem/physics/switches.h>
#include <whiteout/models/wem/physics/references.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <map>

namespace whiteout::flakes::edit {

namespace {

namespace geom = wem::geom;
namespace fr = wem::geom::fracture;

/// The engine's polytope margin (Snowball `polytope.h`), metres.
constexpr f32 kMarginMetres = 0.01f;
/// A piece whose hull holds more than this share of its volume is split (§9.3).
constexpr f64 kHollow = 1.5;
constexpr u32 kMostHulls = 4;
/// The blast clip Create adds when the model has no Death (§8.2).
constexpr f32 kDeathSeconds = 3.0f;

Matrix44f At(const Vector3f& origin) {
    Matrix44f m = Matrix44f::identity();
    m.data[3][0] = origin.x;
    m.data[3][1] = origin.y;
    m.data[3][2] = origin.z;
    return m;
}

struct Hull {
    std::vector<Vector3f> points;
    f64 volume = 0.0;
};

/// The hull of at most @p budget of @p points, its planes moved in by
/// @p margin when it is thick enough to keep a volume.
Hull HullOf(std::span<const Vector3f> points, u32 budget, f32 margin) {
    Hull out;
    out.points = geom::HullWithin(points, std::max<u32>(budget, 4));
    std::vector<std::array<u32, 3>> triangles;
    if (!m3::HullTriangles(out.points, triangles))
        return out;
    const Vector3f middle = fit::MeanOf(out.points);
    std::vector<fr::HalfSpace> planes;
    Vector3d low(1e30, 1e30, 1e30), high(-1e30, -1e30, -1e30);
    for (const Vector3f& p : out.points) {
        low = Vector3d(std::min<f64>(low.x, p.x), std::min<f64>(low.y, p.y), std::min<f64>(low.z, p.z));
        high = Vector3d(std::max<f64>(high.x, p.x), std::max<f64>(high.y, p.y), std::max<f64>(high.z, p.z));
    }
    for (const std::array<u32, 3>& t : triangles) {
        const Vector3d a(out.points[t[0]].x, out.points[t[0]].y, out.points[t[0]].z);
        const Vector3d b(out.points[t[1]].x, out.points[t[1]].y, out.points[t[1]].z);
        const Vector3d c(out.points[t[2]].x, out.points[t[2]].y, out.points[t[2]].z);
        Vector3d n = cross(b - a, c - a);
        const f64 length = std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z);
        if (!(length > 0.0))
            continue;
        n = n * (1.0 / length);
        fr::HalfSpace plane{n, n.x * a.x + n.y * a.y + n.z * a.z};
        // Outward: the hull's middle on the inside.
        if (plane.distance(Vector3d(middle.x, middle.y, middle.z)) > 0.0) {
            plane.normal = n * -1.0;
            plane.offset = -plane.offset;
        }
        planes.push_back(plane);
    }
    // Its volume, by its triangles round the middle.
    for (const std::array<u32, 3>& t : triangles) {
        const Vector3f a = out.points[t[0]] - middle;
        const Vector3f b = out.points[t[1]] - middle;
        const Vector3f c = out.points[t[2]] - middle;
        out.volume += std::abs(static_cast<f64>(a.dot(cross(b, c)))) / 6.0;
    }
    if (margin > 0.0f) {
        const Vector3d grow(1.0, 1.0, 1.0);
        const std::vector<Vector3d> inset = fr::InsetConvex(planes, margin, low - grow, high + grow);
        if (inset.size() >= 4) {
            out.points.clear();
            for (const Vector3d& p : inset)
                out.points.push_back(Vector3f(static_cast<f32>(p.x), static_cast<f32>(p.y), static_cast<f32>(p.z)));
        }
    }
    return out;
}

/// @p points split into @p k clusters by k-means from far-apart starts.
std::vector<std::vector<Vector3f>> Clusters(std::span<const Vector3f> points, u32 k) {
    std::vector<Vector3f> centres;
    const Vector3f mean = fit::MeanOf(points);
    // The first start is the point farthest from the mean, each next the
    // point farthest from the starts so far.
    Vector3f far = points.front();
    for (const Vector3f& p : points)
        if ((p - mean).length() > (far - mean).length())
            far = p;
    centres.push_back(far);
    while (centres.size() < k) {
        Vector3f next = points.front();
        f32 best = -1.0f;
        for (const Vector3f& p : points) {
            f32 nearest = 1e30f;
            for (const Vector3f& c : centres)
                nearest = std::min(nearest, (p - c).length());
            if (nearest > best) {
                best = nearest;
                next = p;
            }
        }
        centres.push_back(next);
    }
    std::vector<std::vector<Vector3f>> out(k);
    for (u32 round = 0; round < 6; ++round) {
        for (auto& cluster : out)
            cluster.clear();
        for (const Vector3f& p : points) {
            u32 best = 0;
            for (u32 c = 1; c < k; ++c)
                if ((p - centres[c]).length() < (p - centres[best]).length())
                    best = c;
            out[best].push_back(p);
        }
        for (u32 c = 0; c < k; ++c)
            if (!out[c].empty())
                centres[c] = fit::MeanOf(out[c]);
    }
    return out;
}

wem::PhysicsShape HullShape(const Hull& hull, const Matrix44f& toNode) {
    wem::PhysicsShape shape;
    shape.kind = wem::PhysicsShapeKind::ConvexHull;
    const Vector3f middle = fit::MeanOf(hull.points);
    shape.transform = At(middle) * toNode;
    for (const Vector3f& p : hull.points)
        shape.points.push_back(p - middle);
    return shape;
}

} // namespace

f32 PolytopeMargin(const wem::Document& document) {
    // Metres per unit is 9.8 over the game's gravity, as the host scales.
    const f32 gravity = OneG(document);
    return gravity > 0.0f ? kMarginMetres * gravity / 9.8f : kMarginMetres;
}

u8 FreeLocalChannel(const wem::Model& model) {
    u32 used = 0;
    for (const wem::Node& node : model.nodes.nodes)
        if (const auto* field = std::get_if<wem::ForceFieldPayload>(&node.payload))
            used |= field->channels;
    for (u8 bit = 0; bit < kLocalChannels; ++bit)
        if ((used & (1u << bit)) == 0)
            return bit;
    return 0;
}

std::vector<u32> FractureBodies(wem::Document& document, u32 model, const fr::FractureResult& broken,
                                const FracturePhysics& physics, u8 channel) {
    std::vector<u32> ids;
    if (model >= document.models.size())
        return ids;
    wem::Model& owner = document.models[model];
    // Each piece's points: the vertices bound to its bone.
    std::map<u32, u32> pieceOf;
    for (u32 p = 0; p < broken.pieces.size(); ++p)
        pieceOf[broken.pieces[p].node] = p;
    std::vector<std::vector<Vector3f>> points(broken.pieces.size());
    for (const u32 mesh : broken.made) {
        if (mesh >= owner.meshes.size())
            continue;
        const wem::Mesh& m = owner.meshes[mesh];
        const auto positions = m.attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        for (u32 v = 0; v < positions.size() && v < m.skin.vertexCount(); ++v) {
            const auto list = m.skin.forVertex(v);
            if (list.empty())
                continue;
            const auto found = pieceOf.find(list.front().bone);
            if (found != pieceOf.end())
                points[found->second].push_back(positions[v]);
        }
    }
    const f32 margin = PolytopeMargin(document);
    const u32 channels = (1u << channel) | (1u << (kFirstWorldChannel + kExplosionChannel));
    for (u32 p = 0; p < broken.pieces.size(); ++p) {
        const fr::FracturePiece& piece = broken.pieces[p];
        if (points[p].size() < 4 || piece.node >= owner.nodes.size()) {
            ids.push_back(0);
            continue;
        }
        const Matrix44f toNode = wem::AffineInverse(fit::NodeFrame(owner.nodes, piece.node));
        std::vector<Hull> hulls{HullOf(points[p], physics.hullPoints, margin)};
        // A hollow piece, an arch's corner or an L, is held by up to four hulls.
        if (physics.splitHollow && piece.solid && piece.volume > 0.0f &&
            hulls.front().volume > kHollow * piece.volume) {
            for (u32 k = 2; k <= kMostHulls; ++k) {
                std::vector<Hull> split;
                f64 total = 0.0;
                for (const std::vector<Vector3f>& cluster : Clusters(points[p], k)) {
                    if (cluster.size() < 4)
                        continue;
                    split.push_back(HullOf(cluster, physics.hullPoints, margin));
                    total += split.back().volume;
                }
                if (split.size() < 2)
                    break;
                hulls = std::move(split);
                if (total <= kHollow * piece.volume)
                    break;
            }
        }
        wem::PhysicsBody body = fit::NewBody(owner.physics, piece.node, HullShape(hulls.front(), toNode));
        for (std::size_t h = 1; h < hulls.size(); ++h)
            body.shapes.push_back(HullShape(hulls[h], toNode));
        ApplyPreset(body, physics.material);
        SetBodyState(body, BodyState::Follows);
        body.exemptFromRagdoll = p < physics.statics.size() && physics.statics[p] != 0;
        body.forceChannels = channels;
        if (!body.sc2)
            body.sc2 = wem::Sc2BodyExtension{};
        body.sc2->stackable = true;
        ids.push_back(body.id);
        owner.physics.bodies.push_back(std::move(body));
    }
    return ids;
}

u32 FractureRig(wem::Document& document, u32 model, std::span<const u32> bodies, const std::string& name) {
    if (model >= document.models.size())
        return 0;
    wem::PhysicsSet& physics = document.models[model].physics;
    wem::PhysicsRig rig;
    rig.id = physics.allocateId();
    rig.name = name;
    rig.start = wem::RigStart::Animated;
    for (const u32 id : bodies)
        if (id != 0)
            rig.bodies.push_back(id);
    physics.rigs.push_back(rig);
    return rig.id;
}

u32 FractureField(wem::Document& document, u32 model, const FracturePhysics& physics, u8 channel) {
    if (model >= document.models.size())
        return wem::kInvalidNode;
    wem::ForceFieldPayload field = NewForceField(wem::ForceKind::Radial, wem::ForceVolume::Sphere, 0.0f);
    field.falloff = true;
    field.channels = 1u << channel;
    field.width = physics.radius;
    field.height = physics.radius;
    field.length = physics.radius;
    field.transform = At(physics.centre);
    u32 made = wem::kInvalidNode;
    AddForceField(document, model, wem::kInvalidNode, field, &made);
    if (made != wem::kInvalidNode) {
        wem::NodeTree& tree = document.models[model].nodes;
        const std::string name = physics.name + "_Blast";
        const bool taken = std::any_of(tree.nodes.begin(), tree.nodes.end(),
                                       [&](const wem::Node& node) { return node.name == name; });
        tree.nodes[made].name = taken ? UniqueNodeName(tree, name) : name;
    }
    return made;
}

u32 FractureClip(wem::Document& document, u32 model, const FracturePhysics& physics, bool* made) {
    if (made != nullptr)
        *made = false;
    u32 found = wem::kInvalidIndex;
    if (physics.clip < document.clips.size() && document.clips[physics.clip].model == model)
        found = physics.clip;
    for (u32 c = 0; c < document.clips.size() && found == wem::kInvalidIndex; ++c)
        if (document.clips[c].model == model && wem::IsDeathClipName(document.clips[c].name))
            found = c;
    if (found == wem::kInvalidIndex) {
        wem::Clip clip;
        clip.name = "Death";
        clip.model = model;
        clip.duration = kDeathSeconds;
        clip.containers.emplace_back();
        clip.containers.back().name = "Death";
        document.clips.push_back(std::move(clip));
        if (made != nullptr)
            *made = true;
        found = static_cast<u32>(document.clips.size() - 1);
    }
    if (physics.clipSeconds > document.clips[found].duration)
        document.clips[found].duration = physics.clipSeconds;
    return found;
}

void FractureKeys(wem::Document& document, u32 model, u32 clip, u32 rig, u32 field,
                  const FracturePhysics& physics) {
    if (model >= document.models.size() || clip >= document.clips.size())
        return;
    const u32 end = wem::ClipMs(document.clips[clip]);
    const u32 at = std::min(end, static_cast<u32>(std::lround(std::max(physics.at, 0.0f) * 1000.0f)));
    // The rig drops at the blast and stays down to the clip's end.
    SwitchRow row;
    row.kind = SwitchRow::Kind::Rig;
    row.record = rig;
    WriteSpans(document, model, clip, row, OnFrom({}, at, end));
    // The pulse holds the strength its keys say; at rest it pushes nothing.
    wem::NodeTree& tree = document.models[model].nodes;
    if (field < tree.size())
        if (auto* payload = std::get_if<wem::ForceFieldPayload>(&tree.nodes[field].payload)) {
            payload->strength = physics.strength * OneG(document);
            const u32 length = std::max(1u, static_cast<u32>(std::lround(physics.length * 1000.0f)));
            WriteFieldSpans(document, model, clip, field, {FieldSpan{at, std::min(at + length, end), 1, 1}});
            std::get<wem::ForceFieldPayload>(tree.nodes[field].payload).strength = 0.0f;
        }
    // Set up for the bake, unless the clip already says how.
    wem::Clip& played = document.clips[clip];
    if (!played.physics) {
        wem::ClipPhysics settings;
        settings.plays = wem::BakePlays::Once;
        settings.comesFrom = wem::BakeFrom::Auto;
        settings.floor = wem::BakeFloor::Grid;
        settings.stepRate = 60;
        played.physics = settings;
    }
    // Debris stays down in the Decay clips: they come from the blast's.
    if (physics.decayFollows) {
        const std::string from = played.name;
        for (wem::Clip& other : document.clips) {
            if (other.model != model || &other == &played || !wem::IsDecayClipName(other.name))
                continue;
            if (!other.physics)
                other.physics.emplace();
            other.physics->comesFrom = wem::BakeFrom::Clip;
            other.physics->comesFromClip = from;
        }
    }
}

std::vector<u32> FractureBakeClips(const wem::Document& document, u32 model, u32 clip) {
    if (clip >= document.clips.size())
        return {};
    std::vector<u32> clips = {clip};
    for (u32 c = 0; c < document.clips.size(); ++c) {
        const wem::Clip& other = document.clips[c];
        if (c != clip && other.model == model && other.physics && other.physics->comesFrom == wem::BakeFrom::Clip &&
            other.physics->comesFromClip == document.clips[clip].name)
            clips.push_back(c);
    }
    return wem::BakeOrder(document, std::move(clips));
}

u32 FractureOfMesh(const wem::Model& model, u32 mesh) {
    for (u32 r = 0; r < model.physics.rigs.size(); ++r) {
        const std::optional<wem::FractureRecipe>& recipe = model.physics.rigs[r].fracture;
        if (recipe && (std::find(recipe->made.begin(), recipe->made.end(), mesh) != recipe->made.end() ||
                       std::find(recipe->sources.begin(), recipe->sources.end(), mesh) != recipe->sources.end()))
            return r;
    }
    return wem::kInvalidIndex;
}

u32 FractureOfNode(const wem::Model& model, u32 node) {
    for (u32 r = 0; r < model.physics.rigs.size(); ++r) {
        const wem::PhysicsRig& rig = model.physics.rigs[r];
        if (!rig.fracture)
            continue;
        if (rig.fracture->helper == node || rig.fracture->field == node)
            return r;
        for (const wem::PhysicsBody& body : model.physics.bodies)
            if (body.node == node && std::find(rig.bodies.begin(), rig.bodies.end(), body.id) != rig.bodies.end())
                return r;
    }
    return wem::kInvalidIndex;
}

bool Unfracture(wem::Document& document, u32 model, u32 rig) {
    if (model >= document.models.size() || rig >= document.models[model].physics.rigs.size() ||
        !document.models[model].physics.rigs[rig].fracture)
        return false;
    // A copy: what follows renumbers the records, nodes and meshes it names.
    const wem::PhysicsRig made = document.models[model].physics.rigs[rig];
    const wem::FractureRecipe& recipe = *made.fracture;
    SwitchRow row;
    row.kind = SwitchRow::Kind::Rig;
    row.record = made.id;

    // The blast's keys out of every clip they are in, and what those clips
    // baked undone, with the Decay clips that came from them.
    for (u32 c = 0; c < document.clips.size(); ++c) {
        if (document.clips[c].model != model)
            continue;
        bool rigKeyed = false;
        bool fieldKeyed = false;
        KeyedSpans(document, model, c, row, &rigKeyed);
        if (recipe.field < document.models[model].nodes.size())
            KeyedFieldSpans(document, model, c, recipe.field, &fieldKeyed);
        if (!rigKeyed && !fieldKeyed)
            continue;
        for (const u32 baked : FractureBakeClips(document, model, c))
            if (document.clips[baked].physics && document.clips[baked].physics->baked)
                wem::UnbakeClip(document, baked);
        if (rigKeyed)
            ClearSpans(document, model, c, row);
        if (fieldKeyed)
            ClearFieldSpans(document, model, c, recipe.field);
    }

    // Each target back in its own place: its whole mesh, or its pieces rejoined.
    wem::Model& owner = document.models[model];
    std::vector<u8> drop(owner.meshes.size(), 0);
    for (u32 t = 0; t * 2 + 1 < recipe.made.size(); ++t) {
        const u32 outside = recipe.made[t * 2];
        const u32 inside = recipe.made[t * 2 + 1];
        const u32 whole = t < recipe.sources.size() ? recipe.sources[t] : wem::kInvalidIndex;
        if (outside >= owner.meshes.size())
            continue;
        if (recipe.keepWhole && whole < owner.meshes.size()) {
            fr::RestoreSource(owner.meshes[whole], owner.meshes[outside]);
            owner.meshes[outside] = owner.meshes[whole];
            drop[whole] = 1;
        } else {
            fr::RejoinPieces(owner.meshes[outside], recipe.skinNodes);
        }
        if (inside < owner.meshes.size() && inside != outside)
            drop[inside] = 1;
    }

    // What it made: the bodies' bones, the helper and the field, after the
    // rejoin has read the skin's nodes.
    std::vector<u32> nodes;
    std::vector<u32> records = {made.id};
    for (const wem::PhysicsBody& body : owner.physics.bodies)
        if (std::find(made.bodies.begin(), made.bodies.end(), body.id) != made.bodies.end()) {
            records.push_back(body.id);
            nodes.push_back(body.node);
        }
    for (const u32 node : {recipe.helper, recipe.field})
        if (node < owner.nodes.size())
            nodes.push_back(node);
    std::sort(nodes.begin(), nodes.end());
    nodes.erase(std::unique(nodes.begin(), nodes.end()), nodes.end());
    RemoveRecords(document, model, records);
    wem::Diagnostics ignored;
    wem::RemoveMeshes(document, model, drop, ignored);
    RemoveNodes(document, model, nodes);
    return true;
}

FractureSettings SettingsOfFracture(const wem::Document& document, u32 model, u32 rig) {
    FractureSettings out;
    if (model >= document.models.size() || rig >= document.models[model].physics.rigs.size() ||
        !document.models[model].physics.rigs[rig].fracture)
        return out;
    const wem::Model& owner = document.models[model];
    const wem::PhysicsRig& made = owner.physics.rigs[rig];
    const wem::FractureRecipe& recipe = *made.fracture;
    out.name = made.name;
    // `Unfracture` puts each target back at its outside's index.
    for (u32 t = 0; t * 2 < recipe.made.size(); ++t)
        out.targets.push_back({recipe.made[t * 2], t < recipe.pieces.size() ? recipe.pieces[t] : u16{16}});
    out.seed = recipe.seed;
    out.nearBlast = recipe.nearBlast;
    out.even = recipe.even;
    out.grain = recipe.grain;
    out.stretch = recipe.stretch;
    out.smallest = recipe.smallest;
    out.openParts = recipe.openParts;
    out.thickness = recipe.thickness;
    out.inside = recipe.inside;
    out.uvScale = recipe.uvScale;
    out.keepWhole = recipe.keepWhole;
    out.material = recipe.material;
    out.hullPoints = recipe.hullPoints;
    out.splitHollow = recipe.splitHollow;
    // The static pieces' seeds, the rest free (§7.3).
    out.staticPlaces = recipe.statics;
    for (const Vector3f& seed : recipe.seeds)
        if (std::find(recipe.statics.begin(), recipe.statics.end(), seed) == recipe.statics.end())
            out.freePlaces.push_back(seed);
    if (out.staticPlaces.empty())
        out.freePlaces.clear();
    // The blast, from its field and the clip its pulse is keyed in.
    const u32 field = recipe.field;
    const auto* payload = field < owner.nodes.size()
                              ? std::get_if<wem::ForceFieldPayload>(&owner.nodes.nodes[field].payload)
                              : nullptr;
    if (payload == nullptr)
        return out;
    out.blastSet = true;
    // Where the field stands at rest, which its node holds, not its payload.
    const Matrix44f frame = ForceFrame(owner, field, {});
    out.blastCentre = Vector3f(frame.data[3][0], frame.data[3][1], frame.data[3][2]);
    out.blastRadius = payload->width;
    const f32 g = OneG(document);
    for (u32 c = 0; c < document.clips.size(); ++c) {
        if (document.clips[c].model != model)
            continue;
        bool keyed = false;
        const std::vector<FieldSpan> spans = KeyedFieldSpans(document, model, c, field, &keyed);
        if (!keyed || spans.empty())
            continue;
        out.clip = c;
        out.at = static_cast<f32>(spans.front().startMs) / 1000.0f;
        out.length = static_cast<f32>(spans.front().endMs - spans.front().startMs) / 1000.0f;
        out.strength = g > 0.0f ? std::abs(FieldPeak(document, model, c, field)) / g : out.strength;
        out.decayFollows = FractureBakeClips(document, model, c).size() > 1;
        break;
    }
    return out;
}

FracturePhysicsMade BuildFracturePhysics(wem::Document& document, u32 model, const fr::FractureSpec& spec,
                                         const fr::FractureResult& broken, const FracturePhysics& physics) {
    FracturePhysicsMade made;
    if (model >= document.models.size() || !broken.ok())
        return made;
    made.channel = FreeLocalChannel(document.models[model]);
    made.bodies = FractureBodies(document, model, broken, physics, made.channel);
    made.rig = FractureRig(document, model, made.bodies, physics.name);
    made.field = FractureField(document, model, physics, made.channel);
    made.clip = FractureClip(document, model, physics, &made.clipMade);
    FractureKeys(document, model, made.clip, made.rig, made.field, physics);

    // The recipe, so the fracture can be broken again or put back (§13.1).
    wem::FractureRecipe recipe;
    recipe.keepWhole = spec.keepWhole;
    recipe.sources = broken.sources;
    recipe.made = broken.made;
    for (const fr::FractureTarget& target : spec.targets)
        recipe.pieces.push_back(target.pieces);
    recipe.skinNodes = broken.skinNodes;
    recipe.seed = spec.seed;
    recipe.nearBlast = spec.nearBlast;
    recipe.even = spec.even;
    recipe.grain = static_cast<u8>(spec.grain);
    recipe.stretch = spec.stretch;
    recipe.smallest = spec.smallest;
    recipe.openParts = static_cast<u8>(spec.openParts);
    recipe.thickness = spec.thickness;
    recipe.inside = spec.inside;
    recipe.uvScale = spec.uvScale;
    recipe.hullPoints = static_cast<u8>(std::clamp<u32>(physics.hullPoints, 4, 64));
    recipe.splitHollow = physics.splitHollow;
    recipe.material = physics.material;
    recipe.helper = broken.helper;
    recipe.field = made.field;
    recipe.channel = made.channel;
    recipe.seeds = broken.seeds;
    // Static pieces are kept as their seeds' places (§7.3).
    for (u32 p = 0; p < broken.pieces.size() && p < physics.statics.size(); ++p)
        if (physics.statics[p] != 0)
            for (const u32 cell : broken.pieces[p].cells)
                if (cell < broken.seeds.size())
                    recipe.statics.push_back(broken.seeds[cell]);
    for (wem::PhysicsRig& rig : document.models[model].physics.rigs)
        if (rig.id == made.rig)
            rig.fracture = std::move(recipe);
    return made;
}

} // namespace whiteout::flakes::edit
