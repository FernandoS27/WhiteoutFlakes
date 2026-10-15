#include "edit/drawn_file.h"

#include "edit/edit_session.h"
#include "edit/pose_feed.h"
#include "io/mdx_model_adapter.h"
#include "renderer/model/model_instance.h"
#include "whiteout/flakes/pose_request.h"
#if WDX_ENABLE_M3
#include "io/m3/m3_model_adapter.h"
#endif

#include <whiteout/models/wem/converters.h>

// Two arms. The `.mdx` actor is what `toMdx` wrote, so every way across is
// `MdxExportMapOf`'s numbering. The `.m3` actor is what `toM3` wrote, and its
// adapter keeps that conversion's `M3ExportMap`: a drawn geoset is a region,
// or one composite pass over it, as `EmittedRegions` lists them.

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

std::vector<wem::DrawnElements> M3Elements(const wem::M3ExportMap& map, std::span<const u32> regions) {
    std::vector<wem::DrawnElements> out;
    out.reserve(regions.size());
    for (const u32 region : regions)
        out.push_back(region < map.regionElements.size() ? map.regionElements[region] : wem::DrawnElements{});
    return out;
}

} // namespace

DrawnFile::DrawnFile() = default;
DrawnFile::DrawnFile(DrawnFile&&) noexcept = default;
DrawnFile& DrawnFile::operator=(DrawnFile&&) noexcept = default;
DrawnFile::~DrawnFile() = default;

bool DrawnFile::Live(LiveKind) const {
    // An `.mdx` actor takes every live write the editor has; an `.m3` one none
    // yet, so its edits show through the rebuild (EDIT_MODE_SC2_PROFILE_PLAN.md
    // S3.5).
    return arm_ == DrawnArm::Mdx;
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
                                                   std::span<const i32> targets) const {
    if (arm_ == DrawnArm::M3)
        return M3PoseOverrides(document, model, pose, targets);
    return MdxPoseOverrides(document, model, pose, targets);
}

void DrawnFile::ClearElements() {
    elements_.clear();
}

void DrawnFile::StampElements(const EditSession& session) {
    elementsMeshNumbering_ = session.MeshNumbering();
    const u32 meshes = static_cast<u32>(session.Document().models[session.ModelIndex()].meshes.size());
    elementsTopology_.resize(meshes);
    for (u32 m = 0; m < meshes; ++m)
        elementsTopology_[m] = session.TopologyNumbering(m);
}

void DrawnFile::Map(const wem::Document& document, u32 model, wem::ProfileId profile,
                    const renderer::model::Actor* actor) {
    m3_.reset();
    m3Regions_.clear();
    if (!wem::IsStarCraft(profile)) {
        arm_ = DrawnArm::Mdx;
        wem::MdxExportMap map = wem::MdxExportMapOf(document, model, profile);
        parts_ = std::move(map.geosetsOfMesh);
        nodes_ = std::move(map.nodeObjectId);
        return;
    }
    arm_ = DrawnArm::M3;
#if WDX_ENABLE_M3
    const auto* adapter = actor ? dynamic_cast<const io::M3ModelAdapter*>(actor->animation.Source().get()) : nullptr;
    if (adapter && adapter->DrawnMap()) {
        m3_ = adapter->DrawnMap();
        for (const std::size_t region : adapter->EmittedRegions())
            m3Regions_.push_back(static_cast<u32>(region));
    }
#else
    (void)actor;
#endif
    if (!m3_)
        m3_ = M3Map(document, profile);
    parts_ = M3Parts(document, model, *m3_, m3Regions_);
    nodes_ = M3Handles(document, model, *m3_);
}

void DrawnFile::AdoptArm(const DrawnFile& built) {
    arm_ = built.arm_;
    m3_ = built.m3_;
    m3Regions_ = built.m3Regions_;
}

void DrawnFile::MapNodes(const wem::Document& document, u32 model, wem::ProfileId profile) {
    if (wem::IsStarCraft(profile)) {
        nodes_ = M3Handles(document, model, *M3Map(document, profile));
        return;
    }
    nodes_ = wem::MdxExportMapOf(document, model, profile).nodeObjectId;
}

void DrawnFile::MapVertices(const wem::Document& document, u32 model, wem::ProfileId profile) {
    vertices_ = VerticesOf(document, model, profile);
}

void DrawnFile::MapElements(const wem::Document& document, u32 model, wem::ProfileId profile,
                            std::optional<u32> secondUvSet) {
    if (wem::IsStarCraft(profile)) {
        elements_ = ElementsOf(document, model, profile);
        return;
    }
    elements_ = wem::MdxGeosetElements(document, model, profile, secondUvSet);
}

std::vector<u32> DrawnFile::Sequences(const wem::Document& document, u32 model, wem::ProfileId profile) const {
    if (wem::IsStarCraft(profile))
        return M3Map(document, profile)->clipSequence;
    return wem::MdxExportMapOf(document, model, profile).clipSequence;
}

i32 DrawnFile::Sequence(const wem::Document& document, u32 model, wem::ProfileId profile, u32 clip) const {
    const std::vector<u32> sequences = Sequences(document, model, profile);
    return clip < sequences.size() && sequences[clip] != wem::kInvalidIndex ? static_cast<i32>(sequences[clip]) : -1;
}

std::vector<wem::DrawnElements> DrawnFile::ElementsOf(const wem::Document& document, u32 model,
                                                      wem::ProfileId profile) const {
    if (wem::IsStarCraft(profile))
        return m3_ ? M3Elements(*m3_, m3Regions_) : std::vector<wem::DrawnElements>{};
    return wem::MdxGeosetElements(document, model, profile);
}

std::vector<std::vector<u32>> DrawnFile::VerticesOf(const wem::Document& document, u32 model,
                                                    wem::ProfileId profile) const {
    if (wem::IsStarCraft(profile)) {
        std::vector<std::vector<u32>> out;
        for (wem::DrawnElements& drawn : ElementsOf(document, model, profile))
            out.push_back(std::move(drawn.vertices));
        return out;
    }
    return wem::MdxGeosetVertices(document, model, profile);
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
    parts_.clear();
    nodes_.clear();
    vertices_.clear();
    elements_.clear();
    m3_.reset();
    m3Regions_.clear();
    ++elementsSerial_;
}

u32 M3DrawnEmitter(const wem::M3ExportMap* map, u32 node) {
    return map && node < map->nodeEmitter.size() ? map->nodeEmitter[node] : wem::kInvalidIndex;
}

} // namespace whiteout::flakes::edit
