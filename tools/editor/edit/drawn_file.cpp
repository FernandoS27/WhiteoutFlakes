#include "edit/drawn_file.h"

#include "documents/workspace_traits.h"
#include "edit/edit_session.h"
#include "edit/element_edits.h"
#include "edit/element_view.h"
#include "edit/pose_feed.h"
#include "io/mdx_model_adapter.h"
#include "renderer/model/model_instance.h"
#include "renderer/render_service.h"
#include "whiteout/flakes/pose_request.h"
#if WDX_ENABLE_M3
#include "io/m3/m3_model_adapter.h"
#endif

#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/geometry/render_view.h>
#include <whiteout/models/wem/geometry/triangulation.h>
#include <whiteout/models/wem/reflect_bytes.h>

#include <cctype>
#include <cstring>
#include <string_view>

// Two arms. The `.mdx` actor is what `toMdx` wrote, and its adapter keeps that
// conversion's `MdxExportMap`; the `.m3` actor is what `toM3` wrote, with its
// `M3ExportMap`: a drawn geoset is a region, or one composite pass over it, as
// `EmittedRegions` lists them.

namespace whiteout::flakes::edit {

namespace {

/// Per node, the bone it is drawn by when that bone is its own: a node that
/// rides an ancestor's bone has nothing of its own to move.
std::vector<u32> M3Handles(const wem::Document& document, u32 model, const wem::M3ExportMap& map) {
    if (model >= document.models.size())
        return {};
    const wem::NodeTree& tree = document.models[model].nodes;
    std::vector<u32> out(tree.size(), wem::kInvalidIndex);
    for (u32 n = 0; n < tree.size() && n < map.nodeBone.size(); ++n) {
        const u32 bone = map.nodeBone[n];
        const u32 parent = tree.nodes[n].parent;
        if (bone != wem::kInvalidIndex && (parent >= map.nodeBone.size() || map.nodeBone[parent] != bone))
            out[n] = bone;
    }
    return out;
}

/// Per mesh, its drawn parts as `MdxExportMap::geosetsOfMesh` lists a mesh's:
/// each section's first, in section order, then the rest -- a split region's
/// further pieces and a composite's further passes.
std::vector<std::vector<u32>> M3Parts(const wem::Document& document, u32 model, const wem::M3ExportMap& map,
                                      std::span<const u32> regions) {
    if (model >= document.models.size())
        return {};
    const wem::Model& source = document.models[model];
    std::vector<std::vector<u32>> firsts(source.meshes.size());
    std::vector<std::vector<u32>> rest(source.meshes.size());
    for (u32 m = 0; m < source.meshes.size(); ++m)
        firsts[m].assign(source.meshes[m].sections.size(), wem::kInvalidIndex);
    for (u32 part = 0; part < regions.size(); ++part) {
        const u32 region = regions[part];
        if (region >= map.regionMesh.size())
            continue;
        const u32 mesh = map.regionMesh[region];
        const u32 section = map.regionSection[region];
        if (mesh >= firsts.size())
            continue;
        if (section < firsts[mesh].size() && firsts[mesh][section] == wem::kInvalidIndex)
            firsts[mesh][section] = part;
        else
            rest[mesh].push_back(part);
    }
    std::vector<std::vector<u32>> parts(source.meshes.size());
    for (u32 m = 0; m < parts.size(); ++m) {
        for (const u32 part : firsts[m])
            if (part != wem::kInvalidIndex)
                parts[m].push_back(part);
        parts[m].insert(parts[m].end(), rest[m].begin(), rest[m].end());
    }
    return parts;
}

/// A layer a live write carries, which the render view comparison judges.
bool LiveLayer(const std::string& name) {
    namespace names = wem::geom::names;
    if (name == names::kPosition || name == names::kNormal || name == names::kTangent)
        return true;
    return name.size() > 2 && name.starts_with("uv") &&
           std::all_of(name.begin() + 2, name.end(), [](char c) { return std::isdigit(static_cast<unsigned char>(c)); });
}

/// The layers of @p mesh a file is written from: all but the marks a UV edit
/// leaves beside the UVs, which every one of them moves.
std::vector<const wem::geom::AttrLayer*> FileLayers(const wem::Mesh& mesh) {
    std::vector<const wem::geom::AttrLayer*> out;
    for (const wem::geom::AttrLayer& layer : mesh.attributes.layers())
        if (!wem::geom::names::IsUvMark(layer.name))
            out.push_back(&layer);
    return out;
}

/// Everything of @p a and @p b a file is written from but the live layers'
/// values, equal: their face sets, every other layer, the skin and the sections
/// (whose bounds are derived).
bool SameButLive(const wem::Mesh& a, const wem::Mesh& b) {
    using wem::geom::Domain;
    if (a.lodLevel != b.lodLevel || !wem::SameReflected(a.faceSet(), b.faceSet()))
        return false;
    for (const Domain domain : {Domain::Vertex, Domain::Halfedge, Domain::Edge, Domain::Face, Domain::Mesh})
        if (a.attributes.domainCount(domain) != b.attributes.domainCount(domain))
            return false;
    const std::vector<const wem::geom::AttrLayer*> la = FileLayers(a);
    const std::vector<const wem::geom::AttrLayer*> lb = FileLayers(b);
    if (la.size() != lb.size())
        return false;
    for (usize i = 0; i < la.size(); ++i) {
        if (la[i]->name != lb[i]->name || la[i]->domain != lb[i]->domain || la[i]->type != lb[i]->type)
            return false;
        if (!LiveLayer(la[i]->name) && la[i]->data != lb[i]->data)
            return false;
    }
    if (!wem::SameReflected(a.skin, b.skin) || !wem::SameReflected(a.sc2Bounds, b.sc2Bounds) ||
        a.sections.size() != b.sections.size())
        return false;
    for (usize s = 0; s < a.sections.size(); ++s) {
        wem::MeshSection x = a.sections[s];
        wem::MeshSection y = b.sections[s];
        x.bounds = y.bounds;
        if (!wem::SameReflected(x, y))
            return false;
    }
    return true;
}

/// `DrawnElementsStand`'s render views compared where a value moved, and
/// nowhere else: the merge groups whose corners took other values must still
/// share drawn vertices as they did, and the polygons round them, or whose
/// stored cut changed, must still cut into the same triangles. The rest of the
/// view is the same by construction, its corners' keys and the face set being
/// one (`SameButLive`). None where the two cannot share one numbering of
/// their corners, a lazily deleted face's mesh: the views are built whole then.
std::optional<bool> SameViewWhereMoved(const wem::Mesh& from, const wem::Mesh& to,
                                       const wem::geom::RenderMeshDesc& desc) {
    namespace geom = wem::geom;
    if (!to.hasConnectivity())
        return std::nullopt;
    const geom::Topology& topology = to.topology();
    if (topology.hasDeleted() || (from.hasConnectivity() && from.topology().hasDeleted()))
        return std::nullopt;
    // The layers the view keys a corner by, each resolved as it resolves them.
    struct Keyed {
        const geom::AttrLayer* from = nullptr;
        const geom::AttrLayer* to = nullptr;
        bool corner = true;
        usize stride = 0;
    };
    std::vector<Keyed> keyed;
    for (const geom::AttrRequest& request : desc.attributes) {
        Keyed k{from.attributes.layer(request.name, geom::Domain::Halfedge),
                to.attributes.layer(request.name, geom::Domain::Halfedge), true, 0};
        if (!k.from && !k.to) {
            k = {from.attributes.layer(request.name, geom::Domain::Vertex),
                 to.attributes.layer(request.name, geom::Domain::Vertex), false, 0};
        }
        if (!k.from && !k.to)
            continue;
        if (!k.from || !k.to || k.from->type != k.to->type || k.from->data.size() != k.to->data.size())
            return false;
        k.stride = geom::AttrTypeSize(k.from->type);
        keyed.push_back(k);
    }
    // Every vertex a moved value is at.
    const u32 vertexCount = topology.vertexCount();
    std::vector<u8> touched(vertexCount, 0);
    for (const Keyed& k : keyed) {
        if (k.stride == 0 || k.from->data == k.to->data)
            continue;
        const usize count = k.from->data.size() / k.stride;
        for (usize e = 0; e < count; ++e) {
            if (std::memcmp(k.from->data.data() + e * k.stride, k.to->data.data() + e * k.stride, k.stride) == 0)
                continue;
            const u32 v = k.corner ? topology.from(geom::HalfedgeId(static_cast<u32>(e))).value() : static_cast<u32>(e);
            if (v < vertexCount)
                touched[v] = 1;
        }
    }
    // Their merge groups, whole: what the view joins corners within.
    const auto groupOf = to.attributes.get<const u32>(geom::names::kMergeGroup, geom::Domain::Vertex);
    const auto group = [&](u32 v) { return v < groupOf.size() ? groupOf[v] : v; };
    std::vector<u32> groups;
    for (u32 v = 0; v < vertexCount; ++v)
        if (touched[v] != 0)
            groups.push_back(group(v));
    std::sort(groups.begin(), groups.end());
    groups.erase(std::unique(groups.begin(), groups.end()), groups.end());
    std::vector<std::vector<u32>> members(groups.size());
    for (u32 v = 0; v < vertexCount && !groups.empty(); ++v) {
        const auto at = std::lower_bound(groups.begin(), groups.end(), group(v));
        if (at != groups.end() && *at == group(v))
            members[static_cast<usize>(at - groups.begin())].push_back(v);
    }
    // Two corners of a group share a drawn vertex before exactly when they do after.
    const auto key = [&](bool after, geom::HalfedgeId h, u32 v, std::vector<u8>& out) {
        out.clear();
        for (const Keyed& k : keyed) {
            const geom::AttrLayer& layer = after ? *k.to : *k.from;
            const usize element = k.corner ? h.index() : v;
            const usize base = element * k.stride;
            if (base + k.stride <= layer.data.size())
                out.insert(out.end(), layer.data.begin() + base, layer.data.begin() + base + k.stride);
            else
                out.insert(out.end(), k.stride, u8{0});
        }
    };
    std::vector<std::pair<geom::HalfedgeId, u32>> corners;
    std::vector<std::vector<u8>> before;
    std::vector<std::vector<u8>> after;
    for (const std::vector<u32>& vertices : members) {
        corners.clear();
        for (const u32 v : vertices)
            for (const geom::HalfedgeId h : topology.voh(geom::VertexId(v)))
                if (!topology.isBoundary(h))
                    corners.emplace_back(h, v);
        before.resize(corners.size());
        after.resize(corners.size());
        for (usize c = 0; c < corners.size(); ++c) {
            key(false, corners[c].first, corners[c].second, before[c]);
            key(true, corners[c].first, corners[c].second, after[c]);
        }
        for (usize a = 0; a < corners.size(); ++a)
            for (usize b = a + 1; b < corners.size(); ++b)
                if ((before[a] == before[b]) != (after[a] == after[b]))
                    return false;
    }
    // The cut of every polygon round a moved point, or whose stored cut changed.
    const auto positionsFrom = from.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    const auto positionsTo = to.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    std::vector<u32> loop;
    std::vector<u32> cutFrom;
    std::vector<u32> cutTo;
    for (u32 f = 0; f < topology.faceCount(); ++f) {
        loop.clear();
        bool moved = false;
        for (const geom::HalfedgeId h : topology.fh(geom::FaceId(f))) {
            const u32 v = topology.from(h).value();
            loop.push_back(v);
            moved = moved || (v < vertexCount && touched[v] != 0);
        }
        if (loop.size() < 4)
            continue;
        const std::span<const u32> rowFrom = from.triangulation.row(f);
        const std::span<const u32> rowTo = to.triangulation.row(f);
        if (!moved && std::equal(rowFrom.begin(), rowFrom.end(), rowTo.begin(), rowTo.end()))
            continue;
        cutFrom.clear();
        cutTo.clear();
        geom::TriangulateFace(loop, positionsFrom, rowFrom, cutFrom);
        geom::TriangulateFace(loop, positionsTo, rowTo, cutTo);
        if (cutFrom != cutTo)
            return false;
    }
    return true;
}

} // namespace

bool MeshFeedsTheSpawn(const wem::Model& model, u32 mesh) {
    if (mesh >= model.meshes.size())
        return true;
    for (const wem::MeshSection& section : model.meshes[mesh].sections)
        if (wem::hasFlag(section.flags, wem::SectionFlags::ClothSimulated) ||
            wem::hasFlag(section.flags, wem::SectionFlags::ClothInfluenced))
            return true;
    const auto soft = model.meshes[mesh].attributes.get<const u32>(wem::geom::names::kSoftBody,
                                                                     wem::geom::Domain::Vertex);
    if (std::any_of(soft.begin(), soft.end(), [](u32 body) { return body != 0; }))
        return true;
    for (const wem::Node& node : model.nodes.nodes) {
        const auto* emitter = std::get_if<wem::Sc2ParticleEmitterPayload>(&node.payload);
        if (emitter && emitter->emitterShape == wem::Sc2EmitterShape::Mesh &&
            std::any_of(emitter->shapeSections.begin(), emitter->shapeSections.end(),
                        [mesh](u32 entry) { return wem::Sc2ShapeSectionMesh(entry) == mesh; }))
            return true;
    }
    return false;
}

DrawnFile::DrawnFile() = default;
DrawnFile::DrawnFile(DrawnFile&&) noexcept = default;
DrawnFile& DrawnFile::operator=(DrawnFile&&) noexcept = default;
DrawnFile::~DrawnFile() = default;

bool DrawnFile::Live(LiveKind kind) const {
    // An `.mdx` actor takes every live write the editor has; an `.m3` one its
    // geometry (EDIT_MODE_LIVE_GEOMETRY_DESIGN.md §4.2) and the soft bodies'
    // deforms, and the rest shows through the rebuild
    // (EDIT_MODE_SC2_PROFILE_PLAN.md S3.5).
    return arm_ == DrawnArm::Mdx || kind == LiveKind::Geometry || kind == LiveKind::SoftDeforms;
}

void DrawnFile::ToDrawnBasis(std::span<Vector3f> vectors) const {
    if (arm_ != DrawnArm::M3)
        return;
    for (Vector3f& v : vectors)
        v = wem::M3VertexBasis(v);
}

bool DrawnFile::WriteGeometry(renderer::RenderService& service, u32 actor, u32 mesh, u32 part, const wem::Mesh& from,
                              u32 secondSet) const {
    const ElementsOf elements = Writes(mesh, from) ? Elements(mesh, part, from) : nullptr;
    if (!elements)
        return false;
    const wem::DrawnElements& drawn = *elements;
    if (arm_ == DrawnArm::Mdx) {
        const LiveSpans spans = FillLiveSpans(from, drawn, secondSet);
        return service.SetGeosetGeometry(actor, static_cast<i32>(part), spans.positions, spans.normals,
                                         spans.tangents, spans.uvs, spans.uvs1);
    }
    // The record `toM3` wrote: SC2's basis, and every set it holds.
    constexpr u32 kSets = 5;
    LiveSpans spans = FillEverySet(from, drawn, kSets);
    for (Vector3f& p : spans.positions)
        p = wem::M3VertexBasis(p);
    for (Vector3f& n : spans.normals)
        n = wem::M3VertexBasis(n);
    for (Vector4f& t : spans.tangents) {
        const Vector3f axis = wem::M3VertexBasis(Vector3f{t.x, t.y, t.z});
        t = Vector4f{axis.x, axis.y, axis.z, t.w};
    }
    renderer::RenderService::GeosetVertices vertices{spans.positions, spans.normals, spans.tangents,
                                                     {spans.uvs, spans.uvs1}};
    for (usize k = 0; k < spans.laterUvs.size() && k + 2 < vertices.uvs.size(); ++k)
        vertices.uvs[k + 2] = spans.laterUvs[k];
    return service.SetGeosetGeometry(actor, static_cast<i32>(part), vertices);
}

bool DrawnFile::WriteMesh(renderer::RenderService& service, u32 actor, u32 mesh, const wem::Mesh& from,
                          u32 secondSet) const {
    return mesh < parts_.size() && std::all_of(parts_[mesh].begin(), parts_[mesh].end(), [&](u32 part) {
               return WriteGeometry(service, actor, mesh, part, from, secondSet);
           });
}

std::shared_ptr<const wem::M3ExportMap> DrawnFile::M3Map(const wem::Document& document,
                                                         wem::ProfileId profile) const {
    if (m3_)
        return m3_;
    return std::make_shared<const wem::M3ExportMap>(wem::M3ExportMapOf(document, profile));
}

i32 DrawnFile::RendererNode(const renderer::model::Actor& actor, u32 node) const {
    if (node == wem::kInvalidNode || node >= nodes_.size())
        return -1;
    const u32 handle = nodes_[node];
    if (handle == wem::kInvalidIndex)
        return -1;
    // An `.m3` actor's hierarchy is its BONE array.
    if (arm_ == DrawnArm::M3)
        return static_cast<i32>(handle);
    // A renderer hierarchy index is a node's place in the bones-then-helpers
    // order, which is NOT its objectId: the adapter holds the way across.
    const auto* adapter = dynamic_cast<const io::MdxModelAdapter*>(actor.animation.Source().get());
    return adapter ? adapter->Hierarchy().ObjectIdToNodeIndex(static_cast<i32>(handle)) : -1;
}

std::vector<i32> DrawnFile::Targets(const renderer::model::Actor& actor) const {
    std::vector<i32> targets(nodes_.size(), -1);
    for (u32 n = 0; n < targets.size(); ++n)
        targets[n] = RendererNode(actor, n);
    return targets;
}

std::vector<NodeOverride> DrawnFile::PoseOverrides(const wem::Document& document, u32 model, const NodePose& pose,
                                                   std::span<const i32> targets, bool bodies) const {
    if (arm_ == DrawnArm::M3)
        return M3PoseOverrides(document, model, pose, targets, bodies);
    return MdxPoseOverrides(document, model, pose, targets);
}

const DrawnFile::Numbered* DrawnFile::In(u32 mesh, const wem::Mesh& as) const {
    for (const std::vector<Numbered>* numbering : {&drawn_, &prepared_})
        if (mesh < numbering->size() && !(*numbering)[mesh].parts.empty() && SameNumbering((*numbering)[mesh].mesh, as))
            return &(*numbering)[mesh];
    return nullptr;
}

DrawnFile::ElementsOf DrawnFile::Elements(u32 mesh, u32 part, const wem::Mesh& as) const {
    const Numbered* numbered = In(mesh, as);
    if (!numbered)
        return nullptr;
    const auto at = std::find(parts_[mesh].begin(), parts_[mesh].end(), part);
    const usize k = static_cast<usize>(at - parts_[mesh].begin());
    return k < numbered->parts.size() ? numbered->parts[k] : nullptr;
}

bool DrawnFile::IsOf(u32 mesh, const wem::Mesh& as) const {
    return mesh < drawn_.size() && In(mesh, as) == &drawn_[mesh];
}

bool DrawnFile::Reads(u32 mesh, const wem::Mesh& as) const {
    return In(mesh, as) != nullptr;
}

bool DrawnFile::Writes(u32 mesh, const wem::Mesh& as) const {
    const Numbered* numbered = In(mesh, as);
    return numbered && numbered->whole;
}

void DrawnFile::FollowPrepared(u32 mesh, const wem::Mesh& source, const wem::Mesh& copy,
                               const wem::geom::PrepareReport& report) {
    if (!IsOf(mesh, source) || Reads(mesh, copy))
        return;
    prepared_.resize(drawn_.size());
    Numbered& to = prepared_[mesh];
    to = {copy, {}, true};
    for (const ElementsOf& elements : drawn_[mesh].parts) {
        PreparedElements made = AsPrepared(*elements, copy, report);
        to.whole = to.whole && made.whole;
        to.parts.push_back(std::move(made.drawn));
    }
}

std::vector<std::vector<u32>> DrawnFile::Vertices(const wem::Model& model) const {
    std::vector<std::vector<u32>> out;
    for (u32 m = 0; m < parts_.size() && m < model.meshes.size(); ++m) {
        const Numbered* numbered = In(m, model.meshes[m]);
        for (usize k = 0; k < parts_[m].size(); ++k) {
            const u32 part = parts_[m][k];
            out.resize(std::max<usize>(out.size(), part + 1));
            if (numbered)
                out[part] = numbered->parts[k]->vertices;
        }
    }
    return out;
}

void DrawnFile::Map(const wem::Document& document, u32 model, wem::ProfileId profile,
                    const renderer::model::Actor* actor, const wem::Document* staged) {
    MapSource(document, model, profile, actor ? actor->animation.Source().get() : nullptr, staged);
}

void DrawnFile::MapSource(const wem::Document& document, u32 model, wem::ProfileId profile,
                          const renderer::model::IAnimationSource* source, const wem::Document* staged) {
    const u32 serial = serial_;
    const u32 numbering = nodeNumbering_;
    *this = {};
    serial_ = serial + 1;
    nodeNumbering_ = numbering;
    if (model >= document.models.size())
        return;
    const wem::Model& numbered = document.models[model];
    const wem::Document& drawn = staged ? *staged : document;
    // Once `parts_` is filled: a mesh the actor kept no elements of has none.
    const auto drawnFrom = [&](const auto& elementsOf) {
        if (model >= drawn.models.size())
            return;
        const std::vector<wem::Mesh>& meshes = drawn.models[model].meshes;
        drawn_.resize(parts_.size());
        for (usize m = 0; m < parts_.size() && m < meshes.size(); ++m) {
            std::vector<ElementsOf> elements;
            for (const u32 part : parts_[m])
                if (ElementsOf of = elementsOf(part))
                    elements.push_back(std::move(of));
            if (!elements.empty() && elements.size() == parts_[m].size())
                drawn_[m] = {meshes[m], std::move(elements), true};
        }
    };
    if (!wem::IsStarCraft(profile)) {
        arm_ = DrawnArm::Mdx;
        // The first model is what the export writes, and a view that adds
        // meshes, a preview level's, adds them after the document's.
        const auto* adapter = dynamic_cast<const io::MdxModelAdapter*>(source);
        const std::shared_ptr<const wem::MdxExportMap> map = adapter && model == 0 ? adapter->DrawnMap() : nullptr;
        if (map && map->geosetsOfMesh.size() >= numbered.meshes.size()) {
            const auto count = static_cast<std::ptrdiff_t>(numbered.meshes.size());
            parts_.assign(map->geosetsOfMesh.begin(), map->geosetsOfMesh.begin() + count);
            partSections_.assign(map->sectionsOfMesh.begin(), map->sectionsOfMesh.begin() + count);
            drawnFrom([&](u32 part) {
                return part < map->geosetElements.size() ? ElementsOf(map, &map->geosetElements[part]) : nullptr;
            });
        } else {
            wem::MdxExportMap made = wem::MdxExportMapOf(document, model, profile);
            parts_ = std::move(made.geosetsOfMesh);
            partSections_ = std::move(made.sectionsOfMesh);
        }
        MapNodes(document, model, profile);
        return;
    }
    arm_ = DrawnArm::M3;
#if WDX_ENABLE_M3
    const auto* adapter = dynamic_cast<const io::M3ModelAdapter*>(source);
    if (adapter && adapter->DrawnMap()) {
        m3_ = adapter->DrawnMap();
        for (const std::size_t region : adapter->EmittedRegions())
            m3Regions_.push_back(static_cast<u32>(region));
    }
#else
    (void)source;
#endif
    if (!m3_)
        m3_ = M3Map(document, profile);
    parts_ = M3Parts(document, model, *m3_, m3Regions_);
    partSections_.assign(parts_.size(), {});
    for (usize m = 0; m < parts_.size(); ++m)
        for (const u32 part : parts_[m])
            partSections_[m].push_back(part < m3Regions_.size() && m3Regions_[part] < m3_->regionSection.size()
                                           ? m3_->regionSection[m3Regions_[part]]
                                           : wem::kInvalidIndex);
    drawnFrom([&](u32 part) {
        const u32 region = part < m3Regions_.size() ? m3Regions_[part] : wem::kInvalidIndex;
        return region < m3_->regionElements.size() ? ElementsOf(m3_, &m3_->regionElements[region]) : nullptr;
    });
    MapNodes(document, model, profile);
}

void DrawnFile::Land(DrawnFile built) {
    const u32 serial = serial_;
    *this = std::move(built);
    serial_ = serial + 1;
}

bool DrawnFile::SameParts(const DrawnFile& redrawn, std::span<const u32> meshes) const {
    if (arm_ != redrawn.arm_)
        return false;
    // An `.m3`'s regions are numbered across its meshes.
    if (arm_ == DrawnArm::M3)
        return parts_ == redrawn.parts_ && m3Regions_ == redrawn.m3Regions_;
    return std::all_of(meshes.begin(), meshes.end(), [&](u32 mesh) {
        return mesh < partSections_.size() && mesh < redrawn.partSections_.size() &&
               partSections_[mesh] == redrawn.partSections_[mesh];
    });
}

void DrawnFile::LandMeshes(const DrawnFile& redrawn, std::span<const u32> meshes) {
    ++serial_;
    // An `.m3` is converted whole: the meshes that stay are in it as they are drawn.
    if (arm_ == DrawnArm::M3)
        m3_ = redrawn.m3_;
    drawn_.resize(parts_.size());
    prepared_.resize(parts_.size());
    for (const u32 mesh : meshes) {
        drawn_[mesh] = mesh < redrawn.drawn_.size() ? redrawn.drawn_[mesh] : Numbered{};
        prepared_[mesh] = {};
    }
}

void DrawnFile::MapNodes(const wem::Document& document, u32 model, wem::ProfileId profile) {
    if (wem::IsStarCraft(profile))
        nodes_ = M3Handles(document, model, *M3Map(document, profile));
    else
        nodes_ = model < document.models.size() ? wem::MdxObjectIdsOf(document.models[model].nodes, profile)
                                                : std::vector<u32>{};
}

std::vector<u32> DrawnFile::Sequences(const wem::Document& document, u32 model, wem::ProfileId profile) const {
    if (wem::IsStarCraft(profile))
        return M3Map(document, profile)->clipSequence;
    return wem::MdxClipSequencesOf(document, model);
}

i32 DrawnFile::Sequence(const wem::Document& document, u32 model, wem::ProfileId profile, u32 clip) const {
    const std::vector<u32> sequences = Sequences(document, model, profile);
    return clip < sequences.size() && sequences[clip] != wem::kInvalidIndex ? static_cast<i32>(sequences[clip]) : -1;
}

wem::WrittenSkin DrawnFile::WrittenSkin(const wem::Document& document, u32 model, wem::ProfileId profile, u32 mesh,
                                        std::optional<wem::ProfileId> skinAs) const {
    // An `.m3`'s is its regions' as `toM3` wrote them, one per drawn part: a
    // composite's passes repeat their region's.
    if (wem::IsStarCraft(profile)) {
        wem::WrittenSkin out;
        if (!m3_ || mesh >= parts_.size())
            return out;
        for (const u32 part : parts_[mesh])
            if (part < m3Regions_.size() && m3Regions_[part] < m3_->regionSkin.size())
                out.geosets.push_back(m3_->regionSkin[m3Regions_[part]]);
        return out;
    }
    static const wem::MdxConverter converter;
    return converter.writtenSkin(document, model, profile, mesh, skinAs);
}

void DrawnFile::Clear() {
    const u32 serial = serial_;
    *this = {};
    serial_ = serial + 1;
}

bool DrawnElementsStand(const wem::Model& model, u32 mesh, wem::ProfileId profile, std::optional<u32> secondUvSet,
                        const wem::Mesh& from, const wem::Mesh& to) {
    if (MeshFeedsTheSpawn(model, mesh) || !SameButLive(from, to))
        return false;
    // The render view the export cuts the drawn parts from, of each: the same
    // vertices of the same corners and the same triangles is the same file but
    // for the values in its records.
    const bool m3 = wem::IsStarCraft(profile);
    const wem::geom::RenderMeshDesc descFrom =
        m3 ? wem::M3RegionRenderDesc(model, profile) : wem::MdxGeosetRenderDesc(from, profile, secondUvSet);
    const wem::geom::RenderMeshDesc descTo = m3 ? descFrom : wem::MdxGeosetRenderDesc(to, profile, secondUvSet);
    if (descFrom.attributes.size() != descTo.attributes.size())
        return false;
    for (usize i = 0; i < descFrom.attributes.size(); ++i)
        if (descFrom.attributes[i].name != descTo.attributes[i].name)
            return false;
    if (const std::optional<bool> local = SameViewWhereMoved(from, to, descFrom))
        return *local;
    const wem::geom::RenderMesh a = wem::geom::BuildRenderMesh(from, descFrom);
    const wem::geom::RenderMesh b = wem::geom::BuildRenderMesh(to, descTo);
    if (a.vertexToWemVertex != b.vertexToWemVertex || a.indices != b.indices || a.triangleFace != b.triangleFace ||
        a.ranges.size() != b.ranges.size() || a.vertexToWemHalfedge.size() != b.vertexToWemHalfedge.size())
        return false;
    for (usize i = 0; i < a.vertexToWemHalfedge.size(); ++i)
        if (a.vertexToWemHalfedge[i] != b.vertexToWemHalfedge[i])
            return false;
    for (usize r = 0; r < a.ranges.size(); ++r)
        if (a.ranges[r].section != b.ranges[r].section || a.ranges[r].materialSlot != b.ranges[r].materialSlot ||
            a.ranges[r].firstIndex != b.ranges[r].firstIndex || a.ranges[r].indexCount != b.ranges[r].indexCount)
            return false;
    return true;
}

const wem::Mesh* AsDrawn(DrawnFile& drawn, const PreparedMesh* view, DrawnAs wants, u32 index,
                         const wem::Mesh& mesh) {
    if (drawn.IsOf(index, mesh))
        return &mesh;
    if (wants == DrawnAs::Exactly || !view || !view->origin)
        return nullptr;
    drawn.FollowPrepared(index, view->origin->source, view->origin->copy, view->origin->report);
    if (drawn.Writes(index, mesh))
        return &mesh;
    const wem::Mesh* copy = wants == DrawnAs::Either ? view->PreparedOf(mesh) : nullptr;
    return copy && drawn.Writes(index, *copy) ? copy : nullptr;
}

bool ActorStands(DrawnFile& drawn, const PreparedMesh* view, DrawnAs wants, const wem::Model& model, u32 index,
                 wem::ProfileId profile, std::optional<u32> secondUvSet, const wem::Mesh& from, const wem::Mesh& to) {
    const auto prepared = [view](const wem::Mesh& mesh) -> const wem::Mesh& {
        const wem::Mesh* copy = view ? view->PreparedOf(mesh) : nullptr;
        return copy ? *copy : mesh;
    };
    return AsDrawn(drawn, view, wants, index, to) &&
           DrawnElementsStand(model, index, profile, secondUvSet, prepared(from), prepared(to));
}

u32 M3DrawnEmitter(const wem::M3ExportMap* map, u32 node) {
    return map && node < map->nodeEmitter.size() ? map->nodeEmitter[node] : wem::kInvalidIndex;
}

bool WritesLevelLadder(wem::ProfileId profile) {
    return !wem::IsStarCraft(profile);
}

bool ConvertsOffFrame(wem::ProfileId profile) {
    const char* format = wem::Profile(profile).formatId;
    return format && (std::string_view(format) == "mdx" || std::string_view(format) == "m3");
}

bool ConvertsMeshesAlone(wem::ProfileId profile) {
    return !wem::IsStarCraft(profile);
}

} // namespace whiteout::flakes::edit
