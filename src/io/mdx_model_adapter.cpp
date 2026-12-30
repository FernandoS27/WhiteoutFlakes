#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include "mdx_model_adapter.h"
#include "renderer/model/model_source_utils.h"
#include "whiteout/flakes/content_provider.h"
#include "whiteout/flakes/types.h"
#include "whiteout/flakes/util/coordinate_system.h"
#include "whiteout/flakes/util/team_glow_data.h"
#include "whiteout/flakes/util/texture_image_usage.h"

namespace whiteout::flakes::io {

using namespace ::whiteout::flakes::renderer;
using namespace ::whiteout::flakes::renderer::model;
using namespace ::whiteout::flakes::renderer::effects;

using namespace whiteout;
using namespace whiteout::mdx;
namespace fs = std::filesystem;

namespace {

// What 3.0's cinematic player and campaign backdrops multiply a model camera's
// focalLength² / fStop by before GBuffer::ApplyDepthOfField (a field the player
// constructs as 0.5; 0.5 again when no player is up).
constexpr f32 kModelCameraFocusScale = 0.5f;

inline void swizPos(Vector3f& v) {
    v = {v.y, -v.x, v.z};
}
inline void swizScale(Vector3f& v) {
    v = {v.y, v.x, v.z};
}
inline void swizQuat(Quaternion& q) {
    q = {q.y, -q.x, q.z, q.w};
}
inline void swizTangent(Vector4f& t) {
    t = {t.y, -t.x, t.z, t.w};
}

bool IsShotName(std::string_view name) {
    return name.find("CAM_") != std::string_view::npos;
}

bool IsShotCamera(const whiteout::mdx::Camera& camera) {
    return IsShotName(camera.name);
}

// A `CCineCamera` states its field of view across a 16:9 frame and holds the
// vertical one that implies at every aspect (`SetupWorldProjection`).
f32 CineVerticalFov(f32 fov) {
    return 2.0f * std::atan(std::tan(0.5f * fov) / (16.0f / 9.0f));
}

// A plain `CCamera` never has its angle of attack or direction set, so its up
// is (0, -sin roll, cos roll) in model space wherever it looks: a roll about
// model X, which is the line of sight only for a camera looking down -X, as
// portraits do. Restated as the roll about the line of sight that frames the
// same, on the basis `renderer::Camera` rolls.
f32 PlainCameraRoll(const Vector3f& pos, const Vector3f& target, f32 roll) {
    if (roll == 0.0f)
        return 0.0f;
    Vector3f forward = target - pos;
    if (forward.length_squared() < 1e-8f)
        return roll;
    forward = forward.normalized();
    Vector3f right = cross(forward, Vector3f{0.0f, 0.0f, 1.0f});
    if (right.length_squared() < 1e-6f)
        right = cross(forward, Vector3f{1.0f, 0.0f, 0.0f});
    right = right.normalized();
    const Vector3f up = cross(right, forward).normalized();
    Vector3f plain{0.0f, -std::sin(roll), std::cos(roll)};
    if constexpr (kDefaultCoordSpace == CoordSpace::Max)
        swizPos(plain); // as the constructor turned the camera
    return std::atan2(-plain.dot(right), plain.dot(up));
}

// Some authoring tools leave the static EmissiveGain f32 as 0x7FC00000
// (canonical NaN) on layers the artist never touched. Clamp on load so HdPsCb.emissiveGain stays
// finite.
inline f32 SanitizeEmissiveGain(f32 v, i32 materialId, i32 layerIndex) {
    if (std::isfinite(v))
        return v;
    return 0.0f;
}

template <typename T, typename Fn>
void transformTrack(Track<T>& track, Fn fn) {
    if (!track.isUsed || track.keys_data.empty())
        return;
    if (isSmoothInterpolation(track.interpolationType)) {
        for (auto& k : track.tangentKeys()) {
            fn(k.value);
            fn(k.inTan);
            fn(k.outTan);
        }
    } else {
        // keys() returns span<T> directly (no .value wrapper after the
        // WhiteoutLib timestamps split).
        for (auto& v : track.keys()) {
            fn(v);
        }
    }
}

void transformNodeTracks(Node& n) {
    transformTrack(n.translationTracks, [](Vector3f& v) { swizPos(v); });
    transformTrack(n.rotationTracks, [](Quaternion& q) { swizQuat(q); });
    transformTrack(n.scalingTracks, [](Vector3f& v) { swizScale(v); });
}

void transformBindPose(std::array<f32, 12>& bp) {
    Vector3f r0{bp[0], bp[1], bp[2]};
    Vector3f r1{bp[3], bp[4], bp[5]};
    Vector3f r2{bp[6], bp[7], bp[8]};
    Vector3f t{bp[9], bp[10], bp[11]};

    bp[0] = r1.y;
    bp[1] = -r1.x;
    bp[2] = r1.z;
    bp[3] = -r0.y;
    bp[4] = r0.x;
    bp[5] = -r0.z;
    bp[6] = r2.y;
    bp[7] = -r2.x;
    bp[8] = r2.z;
    swizPos(t);
    bp[9] = t.x;
    bp[10] = t.y;
    bp[11] = t.z;
}

void TransformMdxModelToMaxCoords(whiteout::mdx::Model& m) {

    for (auto& gs : m.geosets) {
        for (auto& v : gs.vertexPositions)
            swizPos(v);
        for (auto& v : gs.vertexNormals)
            swizPos(v);
        for (auto& t : gs.tangents)
            swizTangent(t);
        swizPos(gs.extent.minimum);
        swizPos(gs.extent.maximum);
        for (auto& ext : gs.sequenceExtents) {
            swizPos(ext.minimum);
            swizPos(ext.maximum);
        }
    }

    for (auto& p : m.pivotPoints)
        swizPos(p);

    for (auto& s : m.sequences) {
        swizPos(s.extent.minimum);
        swizPos(s.extent.maximum);
    }
    swizPos(m.modelExtent.minimum);
    swizPos(m.modelExtent.maximum);

    auto transformAll = [](auto& arr) {
        for (auto& x : arr)
            transformNodeTracks(x.node);
    };
    transformAll(m.bones);
    transformAll(m.helpers);
    transformAll(m.attachments);
    transformAll(m.lights);
    transformAll(m.particleEmitters);
    transformAll(m.particleEmitters2);
    transformAll(m.ribbonEmitters);
    transformAll(m.eventObjects);
    transformAll(m.cornEmitters);
    for (auto& cs : m.collisionShapes) {
        transformNodeTracks(cs.node);
        for (auto& v : cs.vertices)
            swizPos(v);
    }

    for (auto& c : m.cameras) {
        swizPos(c.position);
        swizPos(c.targetPosition);
        transformTrack(c.positionTracks, [](Vector3f& v) { swizPos(v); });
        transformTrack(c.targetPositionTracks, [](Vector3f& v) { swizPos(v); });
    }

    for (auto& bp : m.bindPoses)
        transformBindPose(bp);
}

inline const Layer::SubTexture* FindDiffuseSubTexture(const std::vector<Layer::SubTexture>& subs) {
    if (subs.empty())
        return nullptr;
    for (const auto& s : subs)
        if (s.slot == Layer::SlotType::DiffuseMap)
            return &s;
    return &subs[0];
}

} // namespace

MdxModelAdapter::MdxModelAdapter(whiteout::mdx::Model model, fs::path basePath,
                                 IContentProvider* contentProvider)
    : model_(std::move(model)), basePath_(std::move(basePath)), resolver_(basePath_),
      contentProvider_(contentProvider) {

    if constexpr (kDefaultCoordSpace == CoordSpace::Max) {
        TransformMdxModelToMaxCoords(model_);
    }

    hierarchy_.Build(model_);
    CollectReplaceableEntries();

    const auto& nodes = hierarchy_.Nodes();
    boneGateGeoset_.assign(nodes.size(), -1);
    for (usize i = 0; i < nodes.size(); ++i) {
        if (nodes[i].source != HierarchyNode::Source::Bone)
            continue;
        const auto& bone = model_.bones[nodes[i].sourceIndex];
        if (bone.geosetId == whiteout::mdx::Bone::MULTIPLE_GEOSETS)
            continue;
        const whiteout::u32 gaId = bone.geosetAnimationId;
        if (gaId == whiteout::mdx::Bone::MULTIPLE_GEOSETS)
            continue;
        if (gaId >= model_.geosetAnimations.size())
            continue;
        const whiteout::u32 targetGeoset = model_.geosetAnimations[gaId].geosetId;
        if (targetGeoset >= model_.geosets.size())
            continue;
        boneGateGeoset_[i] = (i32)targetGeoset;
    }
}

std::vector<MeshData> MdxModelAdapter::GetMeshes() {
    std::vector<MeshData> result;
    result.reserve(model_.geosets.size());

    for (i32 i = 0; i < (i32)model_.geosets.size(); i++) {
        const auto& gs = model_.geosets[i];
        MeshData mesh;
        mesh.geosetId = i;
        mesh.materialId = (i32)gs.materialId;
        mesh.lod = gs.lod;
        mesh.deformable = std::find(deformable_.begin(), deformable_.end(), i) != deformable_.end();

        i32 vc = (i32)gs.vertexPositions.size();
        mesh.positions.resize(vc);
        mesh.normals.resize(vc);
        mesh.uvs.resize(vc);

        const bool hasTangents = (i32)gs.tangents.size() == vc;
        if (hasTangents)
            mesh.tangents.resize(vc);

        const bool hasUv1 =
            gs.textureCoordinateSets.size() >= 2 && (i32)gs.textureCoordinateSets[1].size() == vc;
        if (hasUv1)
            mesh.uvs1.resize(vc);

        for (i32 v = 0; v < vc; v++) {
            mesh.positions[v] = gs.vertexPositions[v];
            if (v < (i32)gs.vertexNormals.size())
                mesh.normals[v] = gs.vertexNormals[v];
            if (!gs.textureCoordinateSets.empty() && v < (i32)gs.textureCoordinateSets[0].size()) {
                mesh.uvs[v] = {gs.textureCoordinateSets[0][v].x, gs.textureCoordinateSets[0][v].y};
            }
            if (hasUv1) {
                mesh.uvs1[v] = {gs.textureCoordinateSets[1][v].x, gs.textureCoordinateSets[1][v].y};
            }
            if (hasTangents)
                mesh.tangents[v] = gs.tangents[v];
        }

        mesh.indices.assign(gs.faces.begin(), gs.faces.end());

        result.push_back(std::move(mesh));
    }
    return result;
}

void MdxModelAdapter::ReadMapsBySlot() {
    using Slot = Layer::SlotType;
    std::vector<bool> colour(model_.textures.size(), false);
    linear_.assign(model_.textures.size(), false);
    for (const auto& material : model_.materials)
        for (const auto& layer : material.layers)
            for (const auto& sub : layer.subTextures) {
                if (sub.textureId >= linear_.size())
                    continue;
                (sub.slot == Slot::NormalMap || sub.slot == Slot::ORMMap ? linear_ : colour)[sub.textureId] = true;
            }
    for (usize i = 0; i < linear_.size(); ++i)
        linear_[i] = linear_[i] && !colour[i];
}

namespace {

/// A replaceable texture that is a file, unlike the team's colour and glow.
bool FileBackedReplaceable(const whiteout::mdx::Model& model, usize textureId) {
    return textureId < model.textures.size() && model.textures[textureId].replaceableId >= 11;
}

/// The game reads three files for such a layer (`TextureCreateMultiTex`).
bool TakesReplaceableMaps(const Layer& layer) {
    const auto shader = static_cast<u32>(layer.shader);
    return (shader == 1 || shader == 25) && !layer.subTextures.empty();
}

constexpr ReplaceableMap kLayerMaps[] = {ReplaceableMap::Diffuse, ReplaceableMap::Normal, ReplaceableMap::Orm};

} // namespace

void MdxModelAdapter::CollectReplaceableEntries() {
    const auto use = [&](u32 textureId, ReplaceableMap map) {
        if (!FileBackedReplaceable(model_, textureId))
            return;
        bool drawn = false;
        i32 next = static_cast<i32>(model_.textures.size());
        for (const ReplaceableEntry& e : replaceableEntries_) {
            if (e.textureId == textureId && e.map == map)
                return;
            drawn = drawn || e.textureId == textureId;
            next = (std::max)(next, e.drawnId + 1);
        }
        replaceableEntries_.push_back({textureId, map, drawn ? next : static_cast<i32>(textureId)});
    };
    for (const auto& material : model_.materials)
        for (const auto& layer : material.layers) {
            if (!TakesReplaceableMaps(layer)) {
                use(layer.subTextures.empty() ? static_cast<u32>(layer.textureId) : layer.subTextures[0].textureId,
                    ReplaceableMap::Plain);
                continue;
            }
            for (usize i = 0; i < std::size(kLayerMaps) && i < layer.subTextures.size(); ++i)
                use(layer.subTextures[i].textureId, kLayerMaps[i]);
        }
}

i32 MdxModelAdapter::DrawnTexture(i32 textureId, ReplaceableMap map) const {
    for (const ReplaceableEntry& e : replaceableEntries_)
        if (static_cast<i32>(e.textureId) == textureId && e.map == map)
            return e.drawnId;
    return textureId;
}

std::vector<TextureData> MdxModelAdapter::GetTextures() {
    std::vector<TextureData> result;
    result.reserve(model_.textures.size());

    for (i32 i = 0; i < (i32)model_.textures.size(); i++) {
        const auto& tex = model_.textures[i];
        TextureData td;
        td.textureId = i;
        td.replaceableId = static_cast<i32>(tex.replaceableId);
        td.width = td.height = 0;

        if (tex.replaceableId != 0) {
            // Replaceable textures (team color, team glow, tileset, …)
            // are served by ReplaceableTextureManager at render time.
            // Nothing more to do here.
        } else if (!tex.fileName.empty()) {
            // File-backed: route through AssetManager. The adapter only
            // emits the normalised path; ModelLoader Acquires the slot
            // when staging the actor, and the host's needs-pump drives
            // the actual fetch+decode. No synchronous decode here, no
            // dependency on a pre-existing texture cache.
            td.sharedKey = NormalizeTextureKey(tex.fileName);
        } else {
            // Synthetic — the MDX has neither a file path nor a
            // replaceableId, just a magenta-ish 4x4 placeholder so the
            // material has something to bind. (Rare in WC3 content.)
            td.width = td.height = 4;
            td.pixels.assign(4 * 4 * 4, 255);
        }

        td.wrapFlags = static_cast<u32>(tex.flags) & 0x3;
        td.linearData = static_cast<usize>(i) < linear_.size() && linear_[i];
        if (FileBackedReplaceable(model_, static_cast<usize>(i)))
            td.replaceable = {ReplaceableMap::Plain, modelPath_, model_.modelName};
        result.push_back(std::move(td));
    }
    for (const ReplaceableEntry& e : replaceableEntries_) {
        if (static_cast<usize>(e.drawnId) >= result.size())
            result.push_back(result[e.textureId]);
        TextureData& td = result[static_cast<usize>(e.drawnId)];
        td.textureId = e.drawnId;
        td.replaceable.map = e.map;
        td.linearData = e.map == ReplaceableMap::Normal || e.map == ReplaceableMap::Orm;
    }
    return result;
}

i32 MdxModelAdapter::MapShadingFlags(Layer::ShadingFlag sf) const {
    using SF = Layer::ShadingFlag;
    const u32 s = (u32)sf;
    i32 flags = 0;
    if (hasFlag(s, SF::TwoSided))
        flags |= MAT_TWO_SIDED;
    if (hasFlag(s, SF::Unshaded))
        flags |= MAT_UNSHADED;
    if (hasFlag(s, SF::Unfogged))
        flags |= MAT_UNFOGGED;
    if (hasFlag(s, SF::NoDepthTest))
        flags |= MAT_NO_DEPTH_TEST;
    if (hasFlag(s, SF::NoDepthSet))
        flags |= MAT_NO_DEPTH_SET;
    if (hasFlag(s, SF::AmbientOcclusion))
        flags |= MAT_AMBIENT_OCCLUSION;
    if (hasFlag(s, SF::BackFacesForShadows))
        flags |= MAT_BACK_FACES_FOR_SHADOWS;
    return flags;
}

std::vector<MaterialData> MdxModelAdapter::GetMaterials() {
    std::vector<MaterialData> result;
    result.reserve(model_.materials.size());

    for (i32 i = 0; i < (i32)model_.materials.size(); i++) {
        const auto& mat = model_.materials[i];
        MaterialData md;
        md.materialId = i;
        md.priorityPlane = (i32)mat.priorityPlane;
        md.sortOrder = 0;

        for (i32 li = 0; li < (i32)mat.layers.size(); ++li) {
            const auto& layer = mat.layers[li];
            MaterialLayerData ld;
            ld.filterMode = MapFilterMode((i32)layer.filterMode);
            ld.alpha = layer.alpha;
            ld.flags = MapShadingFlags(layer.shadingFlags);
            // WC3 honours two-sided at the MATERIAL level (CMaterialShared::
            // twoSided ← Material::Flag::TwoSided), applied to every layer in
            // ModelRender.cpp's RenderGeosetLayers. The per-layer
            // ShadingFlag::TwoSided (0x10) is a separate bit; a material that
            // sets only the material-level flag (0x2) would otherwise cull its
            // back faces. Promote it onto each layer to match WC3.
            if (hasFlag((u32)mat.flags, whiteout::mdx::Material::Flag::TwoSided))
                ld.flags |= MAT_TWO_SIDED;
            ld.textureAnimationId =
                ((i32)layer.textureAnimationId < 0 ||
                 (i32)layer.textureAnimationId >= (i32)model_.textureAnimations.size())
                    ? -1
                    : (i32)layer.textureAnimationId;

            if (hasFlag((u32)layer.shadingFlags, Layer::ShadingFlag::SphereEnvMap)) {
                ld.coordId = -1;
            } else {
                ld.coordId = static_cast<i32>(layer.coordId);
            }

            ld.shaderId = static_cast<i32>(static_cast<whiteout::u32>(layer.shader));

            ld.emissiveGain = SanitizeEmissiveGain(layer.emissiveGain, i, li);
            ld.fresnelOpacity = layer.fresnelOpacity;
            ld.fresnelTeamColor = layer.fresnelTeamColor;
            ld.fresnelColor = {layer.fresnelColor.x, layer.fresnelColor.y, layer.fresnelColor.z};

            if (!layer.subTextures.empty()) {

                auto subAt = [&](usize pos) -> i32 {
                    return pos < layer.subTextures.size() ? (i32)layer.subTextures[pos].textureId
                                                          : -1;
                };
                ld.textureId = subAt(0);
                ld.normalMapId = subAt(1);
                ld.ormMapId = subAt(2);
                ld.emissiveMapId = subAt(3);
                if (TakesReplaceableMaps(layer)) {
                    ld.textureId = DrawnTexture(ld.textureId, ReplaceableMap::Diffuse);
                    ld.normalMapId = DrawnTexture(ld.normalMapId, ReplaceableMap::Normal);
                    ld.ormMapId = DrawnTexture(ld.ormMapId, ReplaceableMap::Orm);
                } else {
                    ld.textureId = DrawnTexture(ld.textureId, ReplaceableMap::Plain);
                }

                if (layer.subTextures.size() > 4) {
                    const i32 tex = (i32)layer.subTextures[4].textureId;
                    if (tex >= 0 && tex < (i32)model_.textures.size() &&
                        model_.textures[tex].replaceableId == 1) {
                        ld.teamColorMapId = kHdTeamColorActive;
                    } else {
                        ld.teamColorMapId = tex;
                    }
                }

            } else {
                ld.textureId = DrawnTexture((i32)layer.textureId, ReplaceableMap::Plain);
            }

            md.layers.push_back(ld);
        }
        result.push_back(std::move(md));
    }
    return result;
}

SkeletonData MdxModelAdapter::GetSkeleton() {
    SkeletonData sk;

    sk.nodeCount = hierarchy_.NodeCount();

    sk.inverseBindMatrices.assign(sk.nodeCount, Matrix44f::identity());

    sk.billboardFlags.assign(sk.nodeCount, 0);
    sk.nodePivots.assign(sk.nodeCount, Vector3f{0, 0, 0});
    sk.nodeParents.assign(sk.nodeCount, -1);
    const auto& nodes = hierarchy_.Nodes();
    using NF = whiteout::mdx::Node::NodeFlag;
    for (i32 i = 0; i < (i32)nodes.size(); i++) {
        const u32 nf = nodes[i].flags;
        sk.billboardFlags[i] =
            PackBillboardFlags(hasFlag(nf, NF::Billboarded), hasFlag(nf, NF::BillboardedLockX),
                               hasFlag(nf, NF::BillboardedLockY), hasFlag(nf, NF::BillboardedLockZ),
                               hasFlag(nf, NF::CameraAnchored));
        sk.nodePivots[i] = nodes[i].pivot;
        sk.nodeParents[i] = nodes[i].parentIdx;
    }

    // Names and bind frames, for a face rig (FACE_PLAYER_DESIGN.md §3).
    using Src = HierarchyNode::Source;
    const auto nodeOf = [&](const HierarchyNode& n) -> const whiteout::mdx::Node* {
        const auto at = [&](const auto& arr) -> const whiteout::mdx::Node* {
            return (n.sourceIndex >= 0 && static_cast<usize>(n.sourceIndex) < arr.size())
                       ? &arr[static_cast<usize>(n.sourceIndex)].node
                       : nullptr;
        };
        switch (n.source) {
        case Src::Bone: return at(model_.bones);
        case Src::Helper: return at(model_.helpers);
        case Src::ParticleEmitter: return at(model_.particleEmitters);
        case Src::ParticleEmitter2: return at(model_.particleEmitters2);
        case Src::RibbonEmitter: return at(model_.ribbonEmitters);
        case Src::CollisionShape: return at(model_.collisionShapes);
        case Src::Attachment: return at(model_.attachments);
        case Src::Light: return at(model_.lights);
        case Src::EventObject: return at(model_.eventObjects);
        case Src::CornEmitter: return at(model_.cornEmitters);
        case Src::Other: break;
        }
        return nullptr;
    };
    sk.nodeNames.resize(nodes.size());
    for (usize i = 0; i < nodes.size(); ++i)
        if (const auto* node = nodeOf(nodes[i]))
            sk.nodeNames[i] = node->name;
    if (!model_.faceEffects.empty())
        sk.faceRig = model_.faceEffects.front().path;
    if (!model_.bindPoses.empty()) {
        sk.nodeBinds.resize(nodes.size());
        for (usize i = 0; i < nodes.size(); ++i) {
            const auto id = static_cast<usize>(nodes[i].objectId);
            sk.nodeBinds[i] = id < model_.bindPoses.size() ? BindPose3x4ToMatrix44f(model_.bindPoses[id])
                                                           : Matrix44f::translation(nodes[i].pivot);
        }
    }

    return sk;
}

std::vector<SkinWeightData> MdxModelAdapter::GetSkinWeights() {
    std::vector<SkinWeightData> result;
    result.reserve(model_.geosets.size());

    auto resolveBoneIdx = [&](i32 matsValue) -> i32 {
        i32 nodeIdx = hierarchy_.BoneIndexToNodeIndex(matsValue);
        if (nodeIdx < 0)
            nodeIdx = hierarchy_.ObjectIdToNodeIndex(matsValue);
        return (nodeIdx >= 0) ? nodeIdx : 0;
    };

    constexpr i32 kMaxPaletteSlots = 256;

    for (i32 gi = 0; gi < (i32)model_.geosets.size(); gi++) {
        const auto& gs = model_.geosets[gi];
        i32 vc = (i32)gs.vertexPositions.size();
        SkinWeightData sw;
        sw.geosetId = gi;
        sw.influences.resize(vc);

        std::vector<i32> subset;
        std::unordered_map<i32, i32> globalToLocal;
        auto addToSubset = [&](i32 globalIdx) -> i32 {
            auto it = globalToLocal.find(globalIdx);
            if (it != globalToLocal.end())
                return it->second;
            i32 local = (i32)subset.size();
            subset.push_back(globalIdx);
            globalToLocal.emplace(globalIdx, local);
            return local;
        };

        if (!gs.skinData.empty()) {

            for (i32 v = 0; v < vc; v++) {
                i32 base = v * 8;
                if (base + 7 < (i32)gs.skinData.size()) {
                    for (i32 k = 0; k < 4; k++) {
                        u16 raw = gs.skinData[base + k];
                        i32 matsValue;
                        if (!gs.matrixIndices.empty() && raw < gs.matrixIndices.size())
                            matsValue = (i32)gs.matrixIndices[raw];
                        else
                            matsValue = (i32)raw;
                        i32 globalNode = resolveBoneIdx(matsValue);
                        i32 localSlot = addToSubset(globalNode);
                        sw.influences[v].boneIdx[k] = localSlot;
                        sw.influences[v].weight[k] = gs.skinData[base + 4 + k] / 255.0f;
                    }
                }
            }
        } else if (!gs.vertexGroups.empty() && !gs.matrixGroups.empty()) {

            std::vector<u32> groupStart(gs.matrixGroups.size() + 1, 0);
            for (i32 g = 0; g < (i32)gs.matrixGroups.size(); g++)
                groupStart[g + 1] = groupStart[g] + gs.matrixGroups[g];

            std::vector<i32> groupPseudoSlotGlobal(gs.matrixGroups.size(), -1);
            for (i32 g = 0; g < (i32)gs.matrixGroups.size(); g++) {
                u32 count = gs.matrixGroups[g];
                if (count > 4)
                    continue;
                u32 start = groupStart[g];
                u32 clamp = count > 4 ? 4 : count;
                for (u32 k = 0; k < clamp && (start + k) < gs.matrixIndices.size(); k++) {
                    i32 globalNode = resolveBoneIdx((i32)gs.matrixIndices[start + k]);
                    addToSubset(globalNode);
                }
            }

            for (i32 g = 0; g < (i32)gs.matrixGroups.size(); g++) {
                u32 count = gs.matrixGroups[g];
                if (count <= 4)
                    continue;
                i32 pseudoLocal = (i32)subset.size() + (i32)sw.groupAverages.size();
                if (pseudoLocal >= kMaxPaletteSlots) {
                    std::fprintf(stderr,
                                 "[GetSkinWeights] geoset %d group %d (N=%u) exceeds per-geoset"
                                 " palette cap (%d); falling back to 4-bone clamp\n",
                                 gi, g, count, kMaxPaletteSlots);
                    continue;
                }
                GroupAverageRecord rec;
                rec.pseudoSlot = pseudoLocal;
                rec.nodeIndices.reserve(count);
                u32 start = groupStart[g];
                for (u32 k = 0; k < count && (start + k) < gs.matrixIndices.size(); k++) {
                    i32 nodeIdx = resolveBoneIdx((i32)gs.matrixIndices[start + k]);
                    rec.nodeIndices.push_back(nodeIdx);
                }
                groupPseudoSlotGlobal[g] = pseudoLocal;
                sw.groupAverages.push_back(std::move(rec));
            }

            for (i32 v = 0; v < vc && v < (i32)gs.vertexGroups.size(); v++) {
                i32 groupId = gs.vertexGroups[v];
                if (groupId >= (i32)gs.matrixGroups.size())
                    continue;

                i32 pseudoLocal = groupPseudoSlotGlobal[groupId];
                if (pseudoLocal >= 0) {
                    sw.influences[v].boneIdx[0] = pseudoLocal;
                    sw.influences[v].weight[0] = 1.0f;
                } else {
                    u32 start = groupStart[groupId];
                    u32 count = gs.matrixGroups[groupId];
                    if (count > 4)
                        count = 4;
                    f32 w = (count > 0) ? 1.0f / (f32)count : 0.0f;
                    for (u32 k = 0; k < count && (start + k) < gs.matrixIndices.size(); k++) {
                        i32 globalNode = resolveBoneIdx((i32)gs.matrixIndices[start + k]);
                        auto it = globalToLocal.find(globalNode);
                        i32 localSlot =
                            (it != globalToLocal.end()) ? it->second : addToSubset(globalNode);
                        sw.influences[v].boneIdx[k] = localSlot;
                        sw.influences[v].weight[k] = w;
                    }
                }
            }
        }

        const i32 paletteSlotsUsed = (i32)subset.size() + (i32)sw.groupAverages.size();
        if (paletteSlotsUsed > kMaxPaletteSlots) {
            std::fprintf(stderr, "[GetSkinWeights] geoset %d needs %d palette slots (>%d)\n", gi,
                         paletteSlotsUsed, kMaxPaletteSlots);
        }

        sw.subsetNodeIndices = std::move(subset);
        result.push_back(std::move(sw));
    }
    return result;
}

i32 MdxModelAdapter::MapPE2FilterMode(u32 mdxMode) const {

    switch (mdxMode) {
    case 0:
        return FILTER_BLEND;
    case 1:
        return FILTER_ADDITIVE;
    case 2:
        return FILTER_MODULATE;
    case 3:
        return FILTER_MODULATE_2X;
    case 4:
        return FILTER_TRANSPARENT;
    default:
        return FILTER_BLEND;
    }
}

std::vector<ParticleEmitterConfig> MdxModelAdapter::GetParticleConfigs() {
    std::vector<ParticleEmitterConfig> result;
    result.reserve(model_.particleEmitters2.size());

    for (i32 i = 0; i < (i32)model_.particleEmitters2.size(); i++) {
        const auto& pe = model_.particleEmitters2[i];
        ParticleEmitterConfig cfg;
        cfg.textureId = (i32)pe.textureId;
        cfg.filterMode = MapPE2FilterMode(pe.filterMode);
        cfg.rows = (i32)pe.rows;
        cfg.cols = (i32)pe.columns;
        cfg.lifeSpan = pe.lifespan;
        cfg.squirt = (pe.squirt != 0);

        cfg.startColor = {pe.segmentColor[0].x, pe.segmentColor[0].y, pe.segmentColor[0].z};
        cfg.midColor = {pe.segmentColor[1].x, pe.segmentColor[1].y, pe.segmentColor[1].z};
        cfg.endColor = {pe.segmentColor[2].x, pe.segmentColor[2].y, pe.segmentColor[2].z};

        cfg.startAlpha = (f32)pe.segmentAlpha[0];
        cfg.midAlpha = (f32)pe.segmentAlpha[1];
        cfg.endAlpha = (f32)pe.segmentAlpha[2];

        cfg.startScale = pe.segmentScaling[0];
        cfg.midScale = pe.segmentScaling[1];
        cfg.endScale = pe.segmentScaling[2];
        cfg.midTime = pe.time;

        cfg.particleType = (i32)pe.headOrTail + 1;
        cfg.tailLength = pe.tailLength;

        cfg.headLifeStart = (i32)pe.headInterval[0];
        cfg.headLifeEnd = (i32)pe.headInterval[1];
        cfg.headLifeRepeat = (i32)pe.headInterval[2];
        cfg.headDecayStart = (i32)pe.headDecayInterval[0];
        cfg.headDecayEnd = (i32)pe.headDecayInterval[1];
        cfg.headDecayRepeat = (i32)pe.headDecayInterval[2];
        cfg.tailLifeStart = (i32)pe.tailInterval[0];
        cfg.tailLifeEnd = (i32)pe.tailInterval[1];
        cfg.tailLifeRepeat = (i32)pe.tailInterval[2];
        cfg.tailDecayStart = (i32)pe.tailDecayInterval[0];
        cfg.tailDecayEnd = (i32)pe.tailDecayInterval[1];
        cfg.tailDecayRepeat = (i32)pe.tailDecayInterval[2];

        const u32 nf = (u32)pe.node.flags;
        using NF = Node::NodeFlag;
        cfg.modelSpace = hasFlag(nf, NF::ModelSpace);
        cfg.xyQuad = hasFlag(nf, NF::XYQuad);
        cfg.sortZ = hasFlag(nf, NF::SortPrimitives);
        cfg.unshaded = hasFlag(nf, NF::Unshaded);
        cfg.lineEmitter = hasFlag(nf, NF::LineEmitter);
        cfg.unfogged = hasFlag(nf, NF::Unfogged);

        cfg.priorityPlane = (i32)pe.priorityPlane;
        cfg.replaceableId = (i32)pe.replaceableId;

        result.push_back(cfg);
    }
    return result;
}



std::vector<RibbonEmitterConfig> MdxModelAdapter::GetRibbonConfigs() {
    std::vector<RibbonEmitterConfig> result;
    result.reserve(model_.ribbonEmitters.size());

    for (i32 i = 0; i < (i32)model_.ribbonEmitters.size(); i++) {
        const auto& rb = model_.ribbonEmitters[i];
        RibbonEmitterConfig cfg;

        if (rb.materialId < (u32)model_.materials.size() &&
            !model_.materials[rb.materialId].layers.empty()) {
            const auto& mat = model_.materials[rb.materialId];
            const auto& layer = mat.layers[0];

            if (const auto* diffuse = FindDiffuseSubTexture(layer.subTextures))
                cfg.textureId = (i32)diffuse->textureId;
            else
                cfg.textureId = (i32)layer.textureId;

            cfg.filterMode = MapFilterMode((i32)layer.filterMode);

            const u32 sf = (u32)layer.shadingFlags;
            cfg.unshaded = hasFlag(sf, Layer::ShadingFlag::Unshaded);
            cfg.twoSided = hasFlag(sf, Layer::ShadingFlag::TwoSided);

            cfg.priorityPlane = (i32)mat.priorityPlane;
        }

        cfg.twoSided = true;

        cfg.rows = (i32)rb.rows;
        cfg.cols = (i32)rb.columns;
        cfg.emission = (f32)rb.emissionRate;
        cfg.life = rb.lifespan;
        cfg.gravity = rb.gravity;

        result.push_back(cfg);
    }
    return result;
}

std::vector<CollisionShapeData> MdxModelAdapter::GetCollisionShapes() {
    std::vector<CollisionShapeData> result;
    result.reserve(model_.collisionShapes.size());

    for (const auto& cs : model_.collisionShapes) {
        CollisionShapeData cd;
        cd.type = (i32)cs.type;
        cd.radius = cs.radius;
        if (cs.vertices.size() >= 1)
            cd.vertices[0] = cs.vertices[0];
        if (cs.vertices.size() >= 2)
            cd.vertices[1] = cs.vertices[1];

        if (cs.node.objectId < model_.pivotPoints.size())
            cd.pivot = model_.pivotPoints[cs.node.objectId];

        // CLID mixes two conventions, and CollisionShapeData exports only one
        // (vertices in the space its node matrix maps). A Sphere's lone vertex
        // is the centre in model space — the exporter writes the node's own
        // position there, so it always equals the pivot. Every other type
        // stores corner offsets *around* the pivot: across the corpus every
        // Box is authored as (±w, ±l, -h..0), which lands underground if read
        // as model space. So fold the pivot into the non-sphere types here and
        // consumers get one convention.
        if (cs.type != whiteout::mdx::CollisionShape::ShapeType::Sphere) {
            for (auto& v : cd.vertices) {
                v.x += cd.pivot.x;
                v.y += cd.pivot.y;
                v.z += cd.pivot.z;
            }
        }
        result.push_back(cd);
    }
    return result;
}

FrameState MdxModelAdapter::Evaluate(const ::whiteout::flakes::PoseRequest& req) const {
    // Unpacked into the names the sampler below already uses. This phase
    // changes the signature and nothing else, so the body stays as it was and
    // the byte-identical gate still means something.
    //
    // Everything but the node transforms follows the newest clip: the clips
    // after it are a sequence switch still blending, and Warcraft III blends
    // nothing else. `speed`, `mask` and `rootNode` have nowhere to go here — as
    // has `externallyDriven`. `overrides` does: the editor's live mesh during a
    // key drag replaces the dragged nodes' matrices (MdxHierarchy::Evaluate).
    const ::whiteout::flakes::ClipRef clip = req.PrimaryClip();
    const i32 sequenceIdx = clip.sequence;
    const i32 timeMs = clip.timeMs;
    const i32 globalTimeMs = req.globalTimeMs;
    const Matrix44f& worldTransform = req.world;

    // The billboards' camera, in the space the walk poses in. `req.view` is
    // `look_at_rh`, so the look is its third column negated; an identity view
    // is "no camera" (pose_request.h), and then the eye looks at the model.
    MdxBillboardCamera camera;
    {
        const Matrix44f inv = Matrix44f::inverse(worldTransform);
        camera.eye = whiteout::transform_point(req.cameraPos, inv);
        Vector3f forward{-req.view.data[0][2], -req.view.data[1][2], -req.view.data[2][2]};
        const Matrix44f identity = Matrix44f::identity();
        bool noCamera = true;
        for (i32 r = 0; r < 4; ++r)
            for (i32 c = 0; c < 4; ++c)
                noCamera = noCamera && req.view.data[r][c] == identity.data[r][c];
        if (noCamera)
            forward = Vector3f{worldTransform.data[3][0], worldTransform.data[3][1],
                               worldTransform.data[3][2]} -
                      req.cameraPos;
        forward = whiteout::transform_normal(forward, inv);
        camera.forward = forward.length() > 1e-6f ? forward.normalized() : Vector3f{-1, 0, 0};
        const Vector3f up = whiteout::transform_normal(Vector3f{0, 0, 1}, inv);
        camera.up = up.length() > 1e-6f ? up.normalized() : Vector3f{0, 0, 1};
    }

    i32 seqStart = 0, seqEnd = 0;
    if (sequenceIdx >= 0 && sequenceIdx < (i32)model_.sequences.size()) {
        seqStart = (i32)model_.sequences[sequenceIdx].intervalStart;
        seqEnd = (i32)model_.sequences[sequenceIdx].intervalEnd;
    }

    std::vector<MdxBlendClip> transition;
    if (req.clips.size() >= 2) {
        transition.reserve(req.clips.size());
        for (const auto& c : req.clips) {
            MdxBlendClip b;
            b.timeMs = c.timeMs;
            b.weight = c.weight;
            if (c.sequence >= 0 && c.sequence < (i32)model_.sequences.size()) {
                b.seqStart = (i32)model_.sequences[c.sequence].intervalStart;
                b.seqEnd = (i32)model_.sequences[c.sequence].intervalEnd;
            }
            transition.push_back(b);
        }
    }

    FrameState fs;

    std::vector<Matrix44f> boneWorld, allNodes;
    // A negative sequence is the bind pose (pose_request.h). MDX answers it by
    // sampling nothing rather than by sampling at t = 0: see MdxHierarchy.
    hierarchy_.Evaluate(timeMs, seqStart, seqEnd, model_.globalSequences, boneWorld, allNodes,
                        &camera, globalTimeMs, /*bindPose=*/sequenceIdx < 0, req.overrides,
                        transition, req.holdGlobalEnd);

    fs.boneWorldMatrices = std::move(allNodes);

    auto effectiveTime = [&](u32 gsId) -> std::tuple<i32, i32, i32> {
        const TrackTime at = GlobalSequenceTime(gsId, model_.globalSequences, timeMs, seqStart, seqEnd, globalTimeMs,
                                                req.holdGlobalEnd);
        return {at.time, at.start, at.end};
    };

    auto evalF32 = [&](const Track<f32>& tr, f32 def, bool forceNoInterp = false) {
        auto [t, s, e] = effectiveTime(tr.globalSequenceId);
        return EvaluateTrackF32(tr, t, s, e, def, forceNoInterp);
    };
    auto evalVec3 = [&](const Track<Vector3f>& tr, const Vector3f& def) {
        auto [t, s, e] = effectiveTime(tr.globalSequenceId);
        return EvaluateTrackVec3(tr, t, s, e, def);
    };
    auto evalVec4 = [&](const Track<Vector4f>& tr, const Vector4f& def) {
        auto [t, s, e] = effectiveTime(tr.globalSequenceId);
        return EvaluateTrackVec4(tr, t, s, e, def);
    };
    auto evalQuat = [&](const Track<Quaternion>& tr, const Quaternion& def) {
        auto [t, s, e] = effectiveTime(tr.globalSequenceId);
        return EvaluateTrackQuat(tr, t, s, e, def);
    };
    auto evalU32 = [&](const Track<u32>& tr, u32 def) {
        auto [t, s, e] = effectiveTime(tr.globalSequenceId);
        return EvaluateTrackU32(tr, t, s, e, def);
    };

    // A track keyed in some sequence but not in the one playing does not fall
    // back to its record's static value: Warcraft III writes the default its
    // caller passes (`InterpolateRetained`), which is 1 for an alpha or an
    // emissive gain, white for a fresnel colour, and 0 — black for a colour —
    // for a light's, an emitter's or a ribbon's values and a fresnel's opacity
    // and team colour (`SetLightValues`, `SetEmitterValues`, `SetEmitter2Values`,
    // `SetRibbonValues`, `AnimateAllMaterialLayers`, `SetGeosetColor`). A track
    // no sequence keys keeps the static. The bind pose is no sequence and reads
    // the record (EDIT_MODE_CURVE_EDITOR_DESIGN.md §7.1).
    const bool playing = sequenceIdx >= 0 && sequenceIdx < (i32)model_.sequences.size();
    auto restOf = [&](bool used, f32 keyedDefault, f32 staticValue) {
        return used && playing ? keyedDefault : staticValue;
    };
    // A keyed colour is stored blue first and its static beside it red first
    // (`SwapRedBlue`, mdx_anim.cpp); the fallback is handed in the keys' order.
    auto evalColour = [&](const Track<Vector3f>& tr, const Vector3f& staticRgb,
                          const Vector3f& keyedDefault) {
        if (!tr.isUsed)
            return staticRgb;
        const Vector3f fallback = playing ? keyedDefault : staticRgb;
        const Vector3f bgr = evalVec3(tr, {fallback.z, fallback.y, fallback.x});
        return Vector3f{bgr.z, bgr.y, bgr.x};
    };

    // The bind pose answers the surface's tracks with their static values
    // (EDIT_MODE_MESH_DESIGN.md Q3): a key at t = 0, a keyed geoset alpha and a
    // global sequence would each otherwise show through, because `restOf` only
    // picks the fallback. These twins are used for geosets (alpha, colour),
    // layers (alpha, fresnel, emissive, flipbooks with the HD sub-textures) and
    // texture animations, and nowhere else: emitters, lights, ribbons and
    // visibilities still evaluate at rest, as M2's bind pose leaves its lights,
    // ribbons and particles. The bone gate reads `geosetAlphas`, so a gated node
    // follows its geoset's static alpha at rest as well.
    const bool bindPose = sequenceIdx < 0;
    auto evalF32Rest = [&](const Track<f32>& tr, f32 def) {
        return bindPose ? def : evalF32(tr, def);
    };
    auto evalVec3Rest = [&](const Track<Vector3f>& tr, const Vector3f& def) {
        return bindPose ? def : evalVec3(tr, def);
    };
    auto evalQuatRest = [&](const Track<Quaternion>& tr, const Quaternion& def) {
        return bindPose ? def : evalQuat(tr, def);
    };
    auto evalU32Rest = [&](const Track<u32>& tr, u32 def) {
        return bindPose ? def : evalU32(tr, def);
    };
    auto evalColourRest = [&](const Track<Vector3f>& tr, const Vector3f& staticRgb,
                              const Vector3f& keyedDefault) {
        return bindPose ? staticRgb : evalColour(tr, staticRgb, keyedDefault);
    };

    auto nodeOf = [&](const Node& n) { return hierarchy_.ObjectIdToNodeIndex((i32)n.objectId); };

    i32 geosetCount = (i32)model_.geosets.size();
    fs.geosetAlphas.assign(geosetCount, 1.0f);
    fs.geosetColors.assign(geosetCount, Vector3f(1, 1, 1));

    for (const auto& ga : model_.geosetAnimations) {
        i32 gid = (i32)ga.geosetId;
        if (gid < 0 || gid >= geosetCount)
            continue;

        // Playing, a keyed alpha ignores the static one; at rest it is the answer.
        const f32 identity = bindPose ? ga.alpha : (ga.alphaTracks.isUsed ? 1.0f : ga.alpha);
        fs.geosetAlphas[gid] = evalF32Rest(ga.alphaTracks, identity);
        fs.geosetColors[gid] = evalColourRest(ga.colorTracks, ga.color, Vector3f{0, 0, 0});
    }

    const auto& hierNodes = hierarchy_.Nodes();
    std::vector<u8> nodeVisible(hierNodes.size(), 1);
    for (usize ni = 0; ni < hierNodes.size(); ++ni) {
        u8 vis = (hierNodes[ni].parentIdx < 0) ? u8{1} : nodeVisible[hierNodes[ni].parentIdx];
        const i32 gate = boneGateGeoset_[ni];
        if (vis && gate >= 0 && fs.geosetAlphas[gate] <= 0.0f)
            vis = 0;
        nodeVisible[ni] = vis;
    }
    auto gateByBoneAncestors = [&](i32 nodeIdx) -> f32 {
        return (nodeIdx >= 0 && nodeIdx < (i32)nodeVisible.size() && !nodeVisible[nodeIdx]) ? 0.0f
                                                                                            : 1.0f;
    };

    for (i32 mi = 0; mi < (i32)model_.materials.size(); mi++) {
        const auto& mat = model_.materials[mi];
        for (i32 li = 0; li < (i32)mat.layers.size(); li++) {
            const auto& layer = mat.layers[li];
            if (!layer.alphaTracks.isUsed)
                continue;
            FrameState::LayerAlphaState las;
            las.materialId = mi;
            las.layerIndex = li;
            las.alpha = evalF32Rest(layer.alphaTracks, restOf(true, 1.0f, layer.alpha));
            fs.layerAlphas.push_back(las);
        }
    }

    for (i32 mi = 0; mi < (i32)model_.materials.size(); mi++) {
        const auto& mat = model_.materials[mi];
        for (i32 li = 0; li < (i32)mat.layers.size(); li++) {
            const auto& layer = mat.layers[li];
            const bool anyAnim =
                layer.fresnelColorTracks.isUsed || layer.fresnelAlphaTracks.isUsed ||
                layer.fresnelTeamColorTracks.isUsed || layer.emissiveGainTracks.isUsed;
            if (!anyAnim)
                continue;

            FrameState::LayerFresnelState lfs;
            lfs.materialId = mi;
            lfs.layerIndex = li;
            lfs.fresnelColor =
                evalVec3Rest(layer.fresnelColorTracks, layer.fresnelColorTracks.isUsed && playing
                                                           ? Vector3f{1, 1, 1}
                                                           : layer.fresnelColor);
            lfs.fresnelOpacity =
                evalF32Rest(layer.fresnelAlphaTracks,
                            restOf(layer.fresnelAlphaTracks.isUsed, 0.0f, layer.fresnelOpacity));
            lfs.fresnelTeamColor = evalF32Rest(
                layer.fresnelTeamColorTracks,
                restOf(layer.fresnelTeamColorTracks.isUsed, 0.0f, layer.fresnelTeamColor));

            lfs.emissiveGain = SanitizeEmissiveGain(
                evalF32Rest(layer.emissiveGainTracks,
                            restOf(layer.emissiveGainTracks.isUsed, 1.0f, layer.emissiveGain)),
                mi, li);
            fs.layerFresnels.push_back(lfs);
        }
    }

    for (i32 mi = 0; mi < (i32)model_.materials.size(); mi++) {
        const auto& mat = model_.materials[mi];
        for (i32 li = 0; li < (i32)mat.layers.size(); li++) {
            const auto& layer = mat.layers[li];

            if (layer.textureIdTracks.isUsed) {
                FrameState::LayerTextureIdState lts;
                lts.materialId = mi;
                lts.layerIndex = li;
                lts.slot = FrameState::LayerTexSlot::Diffuse;
                lts.textureId = (i32)evalU32Rest(layer.textureIdTracks, layer.textureId);
                fs.layerTextureIds.push_back(lts);
                continue;
            }

            for (usize k = 0; k < layer.subTextures.size(); ++k) {
                const auto& sub = layer.subTextures[k];
                if (!sub.tracks.isUsed)
                    continue;
                FrameState::LayerTexSlot slot;
                switch (k) {
                case 0:
                    slot = FrameState::LayerTexSlot::Diffuse;
                    break;
                case 1:
                    slot = FrameState::LayerTexSlot::Normal;
                    break;
                case 2:
                    slot = FrameState::LayerTexSlot::ORM;
                    break;
                case 3:
                    slot = FrameState::LayerTexSlot::Emissive;
                    break;
                case 4:
                    slot = FrameState::LayerTexSlot::TeamColor;
                    break;
                default:
                    continue;
                }
                FrameState::LayerTextureIdState lts;
                lts.materialId = mi;
                lts.layerIndex = li;
                lts.slot = slot;
                lts.textureId = (i32)evalU32Rest(sub.tracks, sub.textureId);
                fs.layerTextureIds.push_back(lts);
            }
        }
    }

    fs.particleStates.resize(model_.particleEmitters2.size());
    const auto& nodes = hierarchy_.Nodes();

    auto worldOf = [&](i32 nodeIdx) -> Matrix44f {
        if (nodeIdx < 0 || nodeIdx >= (i32)fs.boneWorldMatrices.size())
            return Matrix44f::identity();
        const auto& piv = nodes[nodeIdx].pivot;
        Matrix44f pivotT = Matrix44f::translation({piv.x, piv.y, piv.z});
        return pivotT * fs.boneWorldMatrices[nodeIdx];
    };

    const Matrix44f kPE2SpawnFrameRotation = Matrix44f::rotation_z(1.5707963267948966f);

    for (i32 i = 0; i < (i32)model_.particleEmitters2.size(); i++) {
        const auto& pe = model_.particleEmitters2[i];
        auto& ps = fs.particleStates[i];
        const i32 nodeIdx = nodeOf(pe.node);

        ps.emitterId = i;

        ps.transform = kPE2SpawnFrameRotation * worldOf(nodeIdx) * worldTransform;

        const bool squirting = (pe.squirt != 0);
        ps.squirting = squirting;
        const auto prop = [&](const Track<f32>& tr, f32 staticValue, bool stepped = false) {
            return evalF32(tr, restOf(tr.isUsed, 0.0f, staticValue), stepped);
        };
        ps.emissionRate = prop(pe.emissionRateTracks, pe.emissionRate, squirting);
        ps.speed = prop(pe.speedTracks, pe.speed);
        ps.variation = prop(pe.variationTracks, pe.variation);

        ps.coneAngle = prop(pe.latitudeTracks, pe.latitude) * (3.14159265358979323846f / 180.0f);
        ps.gravity = prop(pe.gravityTracks, pe.gravity);
        ps.width = prop(pe.widthTracks, pe.width);
        ps.length = prop(pe.lengthTracks, pe.length);
        ps.visibility = evalF32(pe.visibilityTracks, 1.0f) * gateByBoneAncestors(nodeIdx);
    }

    for (i32 i = 0; i < (i32)model_.attachments.size(); i++) {
        const auto& att = model_.attachments[i];
        const i32 nodeIdx = nodeOf(att.node);
        const f32 vis = evalF32(att.visibilityTracks, 1.0f) * gateByBoneAncestors(nodeIdx);
        fs.attachmentStates.push_back({i, worldOf(nodeIdx) * worldTransform, vis});
    }

    for (i32 i = 0; i < (i32)model_.particleEmitters.size(); i++) {
        const auto& pe = model_.particleEmitters[i];
        const i32 nodeIdx = nodeOf(pe.node);

        FrameState::PE1FrameState ps;
        ps.emitterId = i;
        ps.transform = worldOf(nodeIdx) * worldTransform;
        const auto prop = [&](const Track<f32>& tr, f32 staticValue) {
            return evalF32(tr, restOf(tr.isUsed, 0.0f, staticValue));
        };
        ps.emissionRate = prop(pe.emissionRateTracks, pe.emissionRate);
        ps.speed = prop(pe.speedTracks, pe.initialVelocity);
        ps.latitude = prop(pe.latitudeTracks, pe.latitude);
        ps.longitude = prop(pe.longitudeTracks, pe.longitude);
        ps.gravity = prop(pe.gravityTracks, pe.gravity);
        ps.lifespan = prop(pe.lifespanTracks, pe.lifespan);
        ps.visibility = evalF32(pe.visibilityTracks, 1.0f) * gateByBoneAncestors(nodeIdx);
        fs.pe1States.push_back(ps);
    }

    // ---- CornEmitter (CornFx) per-frame state ---------------------
    // The corn fx host wrapper expects:
    //   1. World-space transform of the emitter node.
    //   2. Pre-strip scale extracted from row magnitudes (engine `m_scale`).
    //   3. The transform with the scale stripped (orthonormal rotation).
    //   4. A +π/2 Z-rotation to match the engine's MDX→corn fx spawn
    //      frame (treats the emitter node's local +Y as spawn-forward,
    //      same correction PE2 receives at spawn).
    // KPP* tracks: WhiteoutLib's parser routes them into mis-named fields:
    //   KPPA → `lifeSpanTracks`         (engine alphaKeys)
    //   KPPC → `colorTracks`            (engine colorKeys)
    //   KPPE → `emissionRateTracks`     (engine emissionRateKeys)
    //   KPPL → `lifeSpanVariationTracks`(engine lifespanKeys)
    //   KPPS → `speedTracks`            (engine speedKeys)
    //   KPPV → `visibilityTracks`       (parsed but engine never reads)
    fs.cornStates.resize(model_.cornEmitters.size());
    const Matrix44f kCornFxSpawnFrameRotation = Matrix44f::rotation_z(1.5707963267948966f);
    for (i32 i = 0; i < (i32)model_.cornEmitters.size(); ++i) {
        const auto& ce = model_.cornEmitters[i];
        auto& cs = fs.cornStates[i];
        const i32 nodeIdx = nodeOf(ce.node);

        Matrix44f baseM = worldOf(nodeIdx) * worldTransform;

        auto rowMag = [&](i32 r) {
            const f32 x = baseM.data[r][0];
            const f32 y = baseM.data[r][1];
            const f32 z = baseM.data[r][2];
            return std::sqrt(x * x + y * y + z * z);
        };
        const f32 sX = rowMag(0);
        const f32 sY = rowMag(1);
        const f32 sZ = rowMag(2);
        const f32 scale = (sX + sY + sZ) / 3.0f;

        auto normalizeRow = [&](i32 r, f32 mag) {
            if (mag > 1.0e-6f) {
                const f32 inv = 1.0f / mag;
                baseM.data[r][0] *= inv;
                baseM.data[r][1] *= inv;
                baseM.data[r][2] *= inv;
            }
        };
        normalizeRow(0, sX);
        normalizeRow(1, sY);
        normalizeRow(2, sZ);

        cs.emitterId = i;
        cs.transform = kCornFxSpawnFrameRotation * baseM;
        cs.scale = scale;
        // The current WhiteoutLib parses CornEmitter tracks into the
        // engine's actual semantic names (no more KPPL/KPPC mis-mapping):
        //   lifeSpanTracks     → KPPL particle lifespan
        //   emissionRateTracks → KPPE
        //   speedTracks        → KPPS
        //   colorTracks        → KPPC (keys blue first, as KRCO's are;
        //                              the static beside them red first)
        //   alphaTracks        → KPPA (folded into color.w for the
        //                              Game.ColorMultiplier attribute)
        // What `SetPopcornValues` (0x1403A11E0) writes: a KPPL/KPPE/KPPS track
        // keyed elsewhere but not in this sequence gives 1, a missing one leaves
        // the static; a KPPC so keyed gives black; alpha is 1 without KPPA
        // and when unkeyed, and the static alpha is never read. Nor is the
        // static colour ever seen: `ModelSetVertexColor` (0x1402D7420) writes
        // the unit's tint over it as the model is set (`SpriteSetArt`), and
        // the viewer has no tint.
        cs.lifeSpanMul =
            evalF32(ce.lifeSpanTracks, restOf(ce.lifeSpanTracks.isUsed, 1.0f, ce.lifeSpan));
        cs.emissionRateMul = evalF32(ce.emissionRateTracks,
                                     restOf(ce.emissionRateTracks.isUsed, 1.0f, ce.emissionRate));
        cs.speedMul = evalF32(ce.speedTracks, restOf(ce.speedTracks.isUsed, 1.0f, ce.speed));
        const Vector3f rgb = evalColour(ce.colorTracks, Vector3f{1, 1, 1}, Vector3f{0, 0, 0});
        cs.color = {rgb.x, rgb.y, rgb.z, evalF32(ce.alphaTracks, 1.0f)};
        cs.visibility = gateByBoneAncestors(nodeIdx);
    }

    fs.ribbonStates.resize(model_.ribbonEmitters.size());

    for (i32 i = 0; i < (i32)model_.ribbonEmitters.size(); i++) {
        const auto& rb = model_.ribbonEmitters[i];
        auto& rs = fs.ribbonStates[i];
        const i32 nodeIdx = nodeOf(rb.node);

        rs.emitterId = i;
        rs.transform = worldOf(nodeIdx) * worldTransform;
        rs.above = evalF32(rb.heightAboveTracks, restOf(rb.heightAboveTracks.isUsed, 0.0f, rb.heightAbove));
        rs.below = evalF32(rb.heightBelowTracks, restOf(rb.heightBelowTracks.isUsed, 0.0f, rb.heightBelow));
        rs.alpha = evalF32(rb.alphaTracks, restOf(rb.alphaTracks.isUsed, 0.0f, rb.alpha));
        rs.visibility = evalF32(rb.visibilityTracks, 1.0f) * gateByBoneAncestors(nodeIdx);
        rs.slot = (i32)evalU32(rb.textureSlotTracks,
                               rb.textureSlotTracks.isUsed && playing ? 0u : rb.textureSlot);
        rs.color = evalColour(rb.colorTracks, rb.color, Vector3f{0, 0, 0});
    }

    fs.lights.reserve(model_.lights.size());
    for (i32 i = 0; i < (i32)model_.lights.size(); ++i) {
        const auto& L = model_.lights[i];
        FrameState::LightState ls;
        ls.kind = (L.type == Light::LightType::Omni)          ? FrameState::LightKind::Omni
                  : (L.type == Light::LightType::Directional) ? FrameState::LightKind::Directional
                                                              : FrameState::LightKind::Ambient;

        const i32 lightNodeIdx = nodeOf(L.node);
        const f32 visibility =
            evalF32(L.visibilityTracks, 1.0f) * gateByBoneAncestors(lightNodeIdx);

        ls.enabled = visibility > 0.0f;
        if (!ls.enabled) {
            fs.lights.push_back(ls);
            continue;
        }

        const Vector3f color = evalColour(L.colorTracks, L.color, Vector3f{0, 0, 0});
        Vector3f ambColor = evalColour(L.ambientColorTracks, L.ambientColor, Vector3f{0, 0, 0});
        // SetLightColor clamps both colour tracks to 0..1; SetLightIntensity
        // floors both intensities at 0 (Engine/Source/Anim/Anim.cpp).
        auto sat = [](f32 v) { return std::clamp(v, 0.0f, 1.0f); };
        ambColor = {sat(ambColor.x), sat(ambColor.y), sat(ambColor.z)};

        f32 inten = std::max(
            0.0f, evalF32(L.intensityTracks, restOf(L.intensityTracks.isUsed, 0.0f, L.intensity)));
        f32 ambI = std::max(0.0f, evalF32(L.ambientIntensityTracks,
                                          restOf(L.ambientIntensityTracks.isUsed, 0.0f,
                                                 L.ambientIntensity)));
        ls.diffuse = {color.x * inten, color.y * inten, color.z * inten};
        ls.ambientColor = ambColor;
        ls.dirIntensity = inten;
        ls.ambIntensity = ambI;

        // Only Omni is positional. WC3's CreateLight_1 is
        // `if (type) EnvCreateLight() else EnvCreateOmniLight()`, so Ambient
        // (type 2) is a directional light, not a point light.
        Matrix44f world = worldOf(lightNodeIdx) * worldTransform;
        if (ls.kind == FrameState::LightKind::Omni) {
            ls.worldPos = whiteout::transform_point(Vector3f{0, 0, 0}, world);
        } else {
            ls.worldDir = whiteout::transform_normal(Vector3f{0, 0, -1}, world);
        }
        ls.attenStart = L.attenuationStart;
        ls.attenEnd = L.attenuationEnd;
        ls.quadraticFalloff = L.quadraticFalloff;
        ls.linearFalloff = L.linearFalloff;
        ls.damping = L.damping;
        ls.shadowIntensity = L.shadowIntensity;
        ls.shadowCasting = L.shadowCasting;
        ls.shadowCastingStart = L.shadowCastingStart;
        ls.shadowCastingEnd = L.shadowCastingEnd;
        // EnvSet field 13: a light whose node is named Key_ShadowCast claims a
        // point-shadow slot before any other caster.
        ls.shadowPriority = L.node.name.find("Key_ShadowCast") != std::string::npos;
        fs.lights.push_back(ls);
    }

    fs.collisionTransforms.resize(model_.collisionShapes.size());
    for (i32 i = 0; i < (i32)model_.collisionShapes.size(); i++) {
        const i32 nodeIdx = nodeOf(model_.collisionShapes[i].node);
        fs.collisionTransforms[i] = (nodeIdx >= 0 && nodeIdx < (i32)fs.boneWorldMatrices.size())
                                        ? fs.boneWorldMatrices[nodeIdx]
                                        : Matrix44f::identity();
    }

    for (i32 i = 0; i < (i32)model_.textureAnimations.size(); i++) {
        const auto& ta = model_.textureAnimations[i];

        Vector3f trans = evalVec3Rest(ta.translationTracks, {0, 0, 0});
        Vector3f scale = evalVec3Rest(ta.scalingTracks, {1, 1, 1});
        Quaternion rot = evalQuatRest(ta.rotationTracks, Quaternion(0, 0, 0, 1));

        // Faithful to WC3 Reforged AnimateTextureMap (Engine/Source/Anim/Anim.cpp):
        // rotate then scale about the texture centre (0.5,0.5), then translate,
        // all pre-multiplied — net  uv' = ((uv + T - 0.5) * S) * R + 0.5. As the
        // shader's column-vector matrix (u' = row0·(u,v,1)) that's A = R*S with
        // the translation carried through A. Rotation is CCW by the quaternion's
        // Z angle; scale rides A's columns (b←scale.y, d←scale.x). Prior code did
        // S*R and added T raw outside the pivot — wrong once scale is non-uniform
        // or a rotating layer also scrolls.
        const f32 ang = 2.0f * std::atan2(rot.z, rot.w);
        const f32 c = std::cos(ang), si = std::sin(ang);
        const f32 a = scale.x * c;
        const f32 b = -scale.y * si;
        const f32 d = scale.x * si;
        const f32 e = scale.y * c;
        const f32 px = trans.x - 0.5f, py = trans.y - 0.5f;
        const f32 cc = a * px + b * py + 0.5f;
        const f32 ff = d * px + e * py + 0.5f;

        FrameState::TexAnimMatrix tam{};
        tam.textureAnimId = i;
        tam.row0[0] = a;
        tam.row0[1] = b;
        tam.row0[2] = 0.0f;
        tam.row0[3] = cc;
        tam.row1[0] = d;
        tam.row1[1] = e;
        tam.row1[2] = 0.0f;
        tam.row1[3] = ff;
        fs.texAnimMatrices.push_back(tam);

        for (i32 mi = 0; mi < (i32)model_.materials.size(); mi++) {
            for (i32 li = 0; li < (i32)model_.materials[mi].layers.size(); li++) {
                const auto& layer = model_.materials[mi].layers[li];
                if ((i32)layer.textureAnimationId == i) {
                    FrameState::TexAnimState tas;
                    tas.materialId = mi;
                    tas.layerIndex = li;
                    tas.uOff = trans.x;
                    tas.vOff = trans.y;
                    tas.uTile = scale.x;
                    tas.vTile = scale.y;
                    tas.rotation = ang;
                    fs.texAnims.push_back(tas);
                    break;
                }
            }
        }
    }

    return fs;
}

std::vector<AttachmentConfig> MdxModelAdapter::GetAttachmentConfigs() {
    std::vector<AttachmentConfig> result;
    for (const auto& att : model_.attachments) {
        AttachmentConfig cfg;
        cfg.attachmentId = (i32)att.attachmentId;
        cfg.modelPath = att.path;
        result.push_back(cfg);
    }
    return result;
}

std::vector<PE1EmitterConfig> MdxModelAdapter::GetPE1Configs() {
    // One entry per particle emitter, including those with no spawn model.
    // FrameState::pe1States indexes the unfiltered list, so dropping entries
    // here would slide every later emitter's id and drive the wrong one — the
    // registration side skips empty paths instead, keeping the indices aligned.
    std::vector<PE1EmitterConfig> result;
    result.reserve(model_.particleEmitters.size());
    for (const auto& pe : model_.particleEmitters) {
        PE1EmitterConfig cfg;
        cfg.modelPath = pe.spawnModelFileName;
        cfg.lifespan = pe.lifespan;
        cfg.scale = 1.0f;
        result.push_back(cfg);
    }
    return result;
}

// CornFx (CornEmitter) per-emitter static config. The runtime hands
// each init off to CornEffectsService::AddCornEmitter which constructs a
// cornflakes EffectRuntime keyed by the resolved .pkb path. Per-frame
// values flow separately through FrameState::cornStates.
std::vector<CornEmitterInit> MdxModelAdapter::GetCornEmitterInits() {
    std::vector<CornEmitterInit> result;
    result.reserve(model_.cornEmitters.size());

    using namespace whiteout::mdx;
    // CornEffectsScaling flag bit on CornEmitter nodes (preview.exe
    // ILoadParticleEmittersCornEffects @ 0x7ff609b6ddf0).
    constexpr whiteout::u32 kCornFxScalingBit = 0x40000;

    for (i32 i = 0; i < (i32)model_.cornEmitters.size(); ++i) {
        const auto& ce = model_.cornEmitters[i];
        CornEmitterInit init;
        init.emitterId = i;
        init.pkbPath = ce.path;
        init.animVisibilityGuide = ce.animVisibilityGuide;
        init.defaultLifeSpan = ce.lifeSpan;
        init.defaultEmissionRate = ce.emissionRate;
        init.defaultSpeed = ce.speed;
        init.defaultColor = {1, 1, 1, 1}; // the unit's tint, never the static
        init.replaceableId = static_cast<i32>(ce.replaceableId);
        const whiteout::u32 nf = static_cast<whiteout::u32>(ce.node.flags);
        init.cornEffectsScaling = (nf & kCornFxScalingBit) != 0;
        result.push_back(std::move(init));
    }
    return result;
}

static EventObjectConfig::Kind DecodeEventKind(std::string_view name) {
    if (name.size() < 3)
        return EventObjectConfig::Kind::Unknown;
    auto eq = [&](const char* p) { return name[0] == p[0] && name[1] == p[1] && name[2] == p[2]; };
    if (eq("SPN"))
        return EventObjectConfig::Kind::SPN;
    if (eq("SPL"))
        return EventObjectConfig::Kind::SPL;
    if (eq("UBR"))
        return EventObjectConfig::Kind::UBR;
    if (eq("FPT"))
        return EventObjectConfig::Kind::FPT;
    if (eq("SND"))
        return EventObjectConfig::Kind::SND;
    return EventObjectConfig::Kind::Unknown;
}

std::vector<EventObjectConfig> MdxModelAdapter::GetEventObjects() {
    std::vector<EventObjectConfig> result;
    result.reserve(model_.eventObjects.size());
    for (const auto& ev : model_.eventObjects) {
        EventObjectConfig cfg;
        cfg.name = ev.node.name;
        cfg.kind = DecodeEventKind(cfg.name);

        if (cfg.name.size() >= 4) {
            std::string_view tail{cfg.name.data() + 4, cfg.name.size() - 4};

            while (!tail.empty() && (tail.back() == '\0' || tail.back() == ' '))
                tail.remove_suffix(1);
            cfg.id.assign(tail);
        }
        cfg.nodeIndex = hierarchy_.ObjectIdToNodeIndex((i32)ev.node.objectId);
        if (ev.node.objectId < model_.pivotPoints.size())
            cfg.pivot = model_.pivotPoints[ev.node.objectId];
        cfg.globalSequenceId = ev.globalSequenceId;
        cfg.eventTrackTimes = ev.eventTrackTimes;
        result.push_back(std::move(cfg));
    }
    return result;
}

std::vector<u32> MdxModelAdapter::GetGlobalSequences() {
    return std::vector<u32>(model_.globalSequences.begin(), model_.globalSequences.end());
}

std::vector<SequenceInfo> MdxModelAdapter::GetSequences() const {
    std::vector<SequenceInfo> result;
    result.reserve(model_.sequences.size());
    for (const auto& seq : model_.sequences) {
        const bool nonLoop = (seq.flags & whiteout::mdx::Sequence::Flag::NonLooping) !=
                             whiteout::mdx::Sequence::Flag::None;
        result.push_back({seq.name, (i32)seq.intervalStart, (i32)seq.intervalEnd, seq.moveSpeed,
                          seq.rarity, nonLoop});
    }
    return result;
}

namespace {

void GrowByExtent(::whiteout::flakes::ModelBounds& b, const whiteout::mdx::Extent& e) {
    // Degenerate / unset extents are common in the corpus and must not drag
    // the box to the origin.
    if (e.maximum.x <= e.minimum.x && e.maximum.y <= e.minimum.y && e.maximum.z <= e.minimum.z)
        return;
    if (!b.valid) {
        b.min = {e.minimum.x, e.minimum.y, e.minimum.z};
        b.max = {e.maximum.x, e.maximum.y, e.maximum.z};
        b.valid = true;
        return;
    }
    b.min.x = (std::min)(b.min.x, e.minimum.x);
    b.min.y = (std::min)(b.min.y, e.minimum.y);
    b.min.z = (std::min)(b.min.z, e.minimum.z);
    b.max.x = (std::max)(b.max.x, e.maximum.x);
    b.max.y = (std::max)(b.max.y, e.maximum.y);
    b.max.z = (std::max)(b.max.z, e.maximum.z);
}

} // namespace

::whiteout::flakes::ModelBounds MdxModelAdapter::GetBounds() {
    ::whiteout::flakes::ModelBounds b;
    auto consume = [&](const whiteout::mdx::Extent& e) { GrowByExtent(b, e); };
    auto excluded = [](std::string name) {
        for (char& c : name)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return name.find("death") != std::string::npos ||
               name.find("dissipate") != std::string::npos ||
               name.find("birth") != std::string::npos;
    };
    for (const auto& s : model_.sequences)
        if (!excluded(s.name))
            consume(s.extent);
    if (!b.valid)
        for (const auto& gs : model_.geosets)
            consume(gs.extent);
    if (!b.valid)
        consume(model_.modelExtent);
    return b;
}

::whiteout::flakes::ModelBounds MdxModelAdapter::GetFramingBounds(i32 sequence) {
    ::whiteout::flakes::ModelBounds b;
    if (sequence >= 0 && static_cast<std::size_t>(sequence) < model_.sequences.size())
        GrowByExtent(b, model_.sequences[static_cast<std::size_t>(sequence)].extent);
    if (!b.valid)
        for (const auto& gs : model_.geosets)
            GrowByExtent(b, gs.extent);
    if (!b.valid)
        GrowByExtent(b, model_.modelExtent);
    return b;
}

::whiteout::flakes::TransitionPolicy MdxModelAdapter::DefaultTransition() const {
    ::whiteout::flakes::TransitionPolicy p;
    // A zero blend time is the client's "no blending" (`SetSequence` hands
    // every node 0 ms), and 29 of the corpus's 4268 models carry one.
    p.crossFade = model_.blendTime > 0;
    p.style = ::whiteout::flakes::TransitionStyle::Snapshot;
    p.blendInMs = static_cast<i32>(model_.blendTime);
    p.blendOutMs = p.blendInMs;
    return p;
}

std::vector<CameraPreset> MdxModelAdapter::GetCameraPresets() {
    std::vector<CameraPreset> presets;
    const bool shots = std::any_of(model_.cameras.begin(), model_.cameras.end(), IsShotCamera);
    for (const auto& cam : model_.cameras) {
        const auto& pos = cam.position;
        const auto& tgt = cam.targetPosition;

        f32 dx = pos.x - tgt.x, dy = pos.y - tgt.y, dz = pos.z - tgt.z;
        f32 dist = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (dist < 0.01f)
            dist = 100.0f;
        f32 invD = 1.0f / dist;
        f32 pitch = std::asin(std::clamp(dz * invD, -1.0f, 1.0f));
        f32 yaw = std::atan2(dy * invD, dx * invD);

        // `MdlReadCameras`: a model with a `CAM_` camera keeps those alone, each
        // a `CCineCamera`; every other camera is a plain `CCamera`.
        const bool cine = shots && IsShotCamera(cam);

        CameraPreset cp;
        cp.name = cam.name;
        cp.position = pos;
        cp.target = tgt;
        cp.fovDiagonal = cam.fieldOfView;
        cp.fovVertical = cine ? CineVerticalFov(cam.fieldOfView) : 0.0f;
        cp.zNear = cam.nearClippingPlane;
        cp.zFar = cam.farClippingPlane;
        cp.staticRoll = 0.0f;
        cp.pitch = pitch;
        cp.yaw = yaw;
        cp.distance = dist;
        cp.isLive = false;

        const auto& sequences = model_.globalSequences;
        const auto sample = [](const auto& track, const CameraPresetClock& clock,
                               const std::vector<u32>& globalSequences) {
            return GlobalSequenceTime(track.globalSequenceId, globalSequences, clock.timeMs, clock.seqStart,
                                      clock.seqEnd, clock.globalTimeMs);
        };

        const bool animated = cam.positionTracks.isUsed || cam.targetPositionTracks.isUsed ||
                              cam.targetRotationTracks.isUsed;
        if (animated) {
            cp.animator = [posTracks = cam.positionTracks, tgtTracks = cam.targetPositionTracks,
                           rollTracks = cam.targetRotationTracks, pivot = pos, targetPivot = tgt, sequences,
                           sample, cine](Vector3f& outPos, Vector3f& outTgt, f32& outRoll,
                                         const CameraPresetClock& clock) {
                const Vector3f zero{0.0f, 0.0f, 0.0f};
                TrackTime at = sample(posTracks, clock, sequences);
                const Vector3f posDelta = EvaluateTrackVec3(posTracks, at.time, at.start, at.end, zero);
                at = sample(tgtTracks, clock, sequences);
                const Vector3f tgtDelta = EvaluateTrackVec3(tgtTracks, at.time, at.start, at.end, zero);
                outPos = {pivot.x + posDelta.x, pivot.y + posDelta.y, pivot.z + posDelta.z};
                outTgt = {targetPivot.x + tgtDelta.x, targetPivot.y + tgtDelta.y,
                          targetPivot.z + tgtDelta.z};
                at = sample(rollTracks, clock, sequences);
                const f32 roll = EvaluateTrackF32(rollTracks, at.time, at.start, at.end, 0.0f);
                outRoll = cine ? roll : PlainCameraRoll(outPos, outTgt, roll);
            };
        }

        if (cam.visibilityTracks.isUsed || cam.focusDistanceTracks.isUsed) {
            cp.lensAnimator = [visibility = cam.visibilityTracks, focus = cam.focusDistanceTracks,
                               focal = cam.focalLengthTracks, fStop = cam.fStopTracks, sequences,
                               sample](CameraPresetLens& lens, const CameraPresetClock& clock) {
                // `AnimateCamera`: a track with no key in the window has no value,
                // the focus is then 0, and the blur is set only where all three
                // have one.
                constexpr f32 kUnkeyed = std::numeric_limits<f32>::quiet_NaN();
                const auto value = [&](const auto& track, f32 unkeyed) {
                    const TrackTime at = sample(track, clock, sequences);
                    return EvaluateTrackF32(track, at.time, at.start, at.end, unkeyed);
                };
                lens.visible = value(visibility, 1.0f) != 0.0f;
                const f32 distance = value(focus, kUnkeyed);
                const f32 length = value(focal, kUnkeyed);
                const f32 stop = value(fStop, kUnkeyed);
                lens.focusDistance = std::isnan(distance) ? 0.0f : distance;
                lens.focusScale = std::isnan(distance) || std::isnan(length) || std::isnan(stop) || stop == 0.0f
                                      ? 0.0f
                                      : kModelCameraFocusScale * length * length / stop;
            };
        }

        presets.push_back(std::move(cp));
    }
    return presets;
}

bool MdxModelAdapter::PlaceCamera(usize index, const whiteout::mdx::Camera& values) {
    if (index >= model_.cameras.size())
        return false;
    whiteout::mdx::Camera& camera = model_.cameras[index];
    camera.name = values.name;
    camera.position = values.position;
    camera.targetPosition = values.targetPosition;
    camera.fieldOfView = values.fieldOfView;
    camera.nearClippingPlane = values.nearClippingPlane;
    camera.farClippingPlane = values.farClippingPlane;
    if constexpr (kDefaultCoordSpace == CoordSpace::Max) {
        // As the constructor turned the ones it was built with.
        swizPos(camera.position);
        swizPos(camera.targetPosition);
    }
    return true;
}

f32 CameraViewRoll(std::string_view name, const Vector3f& pos, const Vector3f& target, f32 roll) {
    return IsShotName(name) ? roll : PlainCameraRoll(pos, target, roll);
}

} // namespace whiteout::flakes::io
