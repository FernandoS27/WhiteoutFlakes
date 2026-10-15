#include "edit/drawn_file.h"

#include "edit/edit_session.h"
#include "edit/pose_feed.h"
#include "io/mdx_model_adapter.h"
#include "renderer/model/model_instance.h"
#include "whiteout/flakes/pose_request.h"

#include <whiteout/models/wem/converters.h>

// The `.mdx` arm is the only one: the actor is what `toMdx` wrote, so every way
// across is `MdxExportMapOf`'s numbering. The M3 arm is S3a's.

namespace whiteout::flakes::edit {

DrawnFile::DrawnFile() = default;
DrawnFile::DrawnFile(DrawnFile&&) noexcept = default;
DrawnFile& DrawnFile::operator=(DrawnFile&&) noexcept = default;
DrawnFile::~DrawnFile() = default;

bool DrawnFile::Live(LiveKind) const {
    // An `.mdx` actor takes every live write the editor has.
    return true;
}

i32 DrawnFile::RendererNode(const renderer::model::Actor& actor, u32 node) const {
    // A renderer hierarchy index is a node's place in the bones-then-helpers
    // order, which is NOT its objectId: the adapter holds the way across.
    if (node == wem::kInvalidNode || node >= nodes_.size())
        return -1;
    const u32 objectId = nodes_[node];
    if (objectId == wem::kInvalidIndex)
        return -1;
    const auto* adapter = dynamic_cast<const io::MdxModelAdapter*>(actor.animation.Source().get());
    return adapter ? adapter->Hierarchy().ObjectIdToNodeIndex(static_cast<i32>(objectId)) : -1;
}

std::vector<i32> DrawnFile::Targets(const renderer::model::Actor& actor) const {
    std::vector<i32> targets(nodes_.size(), -1);
    for (u32 n = 0; n < targets.size(); ++n)
        targets[n] = RendererNode(actor, n);
    return targets;
}

std::vector<NodeOverride> DrawnFile::PoseOverrides(const wem::Document& document, u32 model, const NodePose& pose,
                                                   std::span<const i32> targets) const {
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

void DrawnFile::Map(const wem::Document& document, u32 model, wem::ProfileId profile) {
    wem::MdxExportMap map = wem::MdxExportMapOf(document, model, profile);
    parts_ = std::move(map.geosetsOfMesh);
    nodes_ = std::move(map.nodeObjectId);
}

void DrawnFile::MapNodes(const wem::Document& document, u32 model, wem::ProfileId profile) {
    nodes_ = wem::MdxExportMapOf(document, model, profile).nodeObjectId;
}

void DrawnFile::MapVertices(const wem::Document& document, u32 model, wem::ProfileId profile) {
    vertices_ = VerticesOf(document, model, profile);
}

void DrawnFile::MapElements(const wem::Document& document, u32 model, wem::ProfileId profile,
                            std::optional<u32> secondUvSet) {
    elements_ = wem::MdxGeosetElements(document, model, profile, secondUvSet);
}

std::vector<u32> DrawnFile::Sequences(const wem::Document& document, u32 model, wem::ProfileId profile) const {
    return wem::MdxExportMapOf(document, model, profile).clipSequence;
}

i32 DrawnFile::Sequence(const wem::Document& document, u32 model, wem::ProfileId profile, u32 clip) const {
    const std::vector<u32> sequences = Sequences(document, model, profile);
    return clip < sequences.size() && sequences[clip] != wem::kInvalidIndex ? static_cast<i32>(sequences[clip]) : -1;
}

std::vector<wem::DrawnElements> DrawnFile::ElementsOf(const wem::Document& document, u32 model,
                                                      wem::ProfileId profile) const {
    return wem::MdxGeosetElements(document, model, profile);
}

std::vector<std::vector<u32>> DrawnFile::VerticesOf(const wem::Document& document, u32 model,
                                                    wem::ProfileId profile) const {
    return wem::MdxGeosetVertices(document, model, profile);
}

wem::WrittenSkin DrawnFile::WrittenSkin(const wem::Document& document, u32 model, wem::ProfileId profile, u32 mesh,
                                        std::optional<wem::ProfileId> skinAs) const {
    static const wem::MdxConverter converter;
    return converter.writtenSkin(document, model, profile, mesh, skinAs);
}

void DrawnFile::Clear() {
    parts_.clear();
    nodes_.clear();
    vertices_.clear();
    elements_.clear();
    ++elementsSerial_;
}

} // namespace whiteout::flakes::edit
