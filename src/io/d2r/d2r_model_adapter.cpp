#include "io/d2r/d2r_model_adapter.h"

#include "io/d2r/d2r_animation.h"
#include "io/d2r/d2r_asset_cache.h"
#include "io/d2r/d2r_outfit.h"
#include "io/d2r/d2r_paths.h"
#include "io/d2r/d2r_unit_layout.h"

#include <whiteout/models/d2r/item_colour.h>
#include <whiteout/models/d2r/model.h>
#include <whiteout/models/d2r/skeleton.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace whiteout::flakes::io {

namespace d2r = ::whiteout::models::d2r;
using renderer::model::FrameState;
using renderer::model::MeshData;
using renderer::model::SequenceInfo;
using renderer::model::SkeletonData;
using renderer::model::SkinWeightData;
using renderer::model::TextureData;
using renderer::model::VertexAttribute;
using renderer::model::VertexSemantic;

namespace {

struct D2rVertex {
    Vector3f position;
    Vector3f normal;
    Vector2f uv;
    Vector4f tangent; // .w the bitangent sign
};
static_assert(sizeof(D2rVertex) == 48, "DescribeD2rVertex offsets assume a 48-byte record");

// The cyclic permutation (x, y, z) -> (z, x, y): Maya's +Z forward lands on +X,
// its +X left on +Y and its +Y up on +Z. A proper rotation, so it keeps the
// tangent frame's handedness and its inverse is its transpose.
Vector3f ToRenderer(const Vector3f& v) {
    return {v.z, v.x, v.y};
}

Matrix44f InverseWorldOf(const d2r::Bone& bone) {
    Matrix44f m;
    std::memcpy(&m.data[0][0], bone.inverseWorld.data(), sizeof(f32) * 16);
    return m;
}

// Row vectors: v * m.
Vector3f TransformPoint(const Matrix44f& m, const Vector3f& v) {
    return {v.x * m.data[0][0] + v.y * m.data[1][0] + v.z * m.data[2][0] + m.data[3][0],
            v.x * m.data[0][1] + v.y * m.data[1][1] + v.z * m.data[2][1] + m.data[3][1],
            v.x * m.data[0][2] + v.y * m.data[1][2] + v.z * m.data[2][2] + m.data[3][2]};
}

void Grow(::whiteout::flakes::ModelBounds& b, const Vector3f& q) {
    if (!b.valid) {
        b.min = b.max = q;
        b.valid = true;
        return;
    }
    b.min = {std::min(b.min.x, q.x), std::min(b.min.y, q.y), std::min(b.min.z, q.z)};
    b.max = {std::max(b.max.x, q.x), std::max(b.max.y, q.y), std::max(b.max.z, q.z)};
}

bool SameIgnoringCase(std::string_view a, std::string_view b) {
    if (a.size() != b.size())
        return false;
    for (usize i = 0; i < a.size(); ++i)
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i])))
            return false;
    return true;
}

// The vertices @p group's triangles use, in first-use order, and (when asked)
// its indices into that list. A mesh's groups share its vertices; each geoset
// keeps only its own, so a part split over several materials is not uploaded
// once per material. GetMeshes and GetSkinWeights both walk it, so vertex k is
// the same vertex in both.
std::vector<u32> CompactGroup(const d2r::Mesh& mesh, const d2r::TriangleGroup& group,
                              std::vector<u32>* indices) {
    std::vector<i32> remap(mesh.positions.size(), -1);
    std::vector<u32> used;
    const usize first = static_cast<usize>(group.firstTriangle) * 3;
    const usize end =
        std::min(mesh.indices.size(), first + static_cast<usize>(group.triangleCount) * 3);
    for (usize i = first; i + 3 <= end; i += 3) {
        const u32 tri[3] = {mesh.indices[i], mesh.indices[i + 1], mesh.indices[i + 2]};
        if (tri[0] >= remap.size() || tri[1] >= remap.size() || tri[2] >= remap.size())
            continue;
        for (const u32 v : tri) {
            if (remap[v] < 0) {
                remap[v] = static_cast<i32>(used.size());
                used.push_back(v);
            }
            if (indices)
                indices->push_back(static_cast<u32>(remap[v]));
        }
    }
    return used;
}

} // namespace

std::vector<VertexAttribute> DescribeD2rVertex() {
    return {
        {VertexSemantic::Position, 0, gfx::Format::R32G32B32_FLOAT, 0},
        {VertexSemantic::Normal, 0, gfx::Format::R32G32B32_FLOAT, 12},
        {VertexSemantic::TexCoord, 0, gfx::Format::R32G32_FLOAT, 24},
        {VertexSemantic::Tangent, 0, gfx::Format::R32G32B32A32_FLOAT, 32},
    };
}

Matrix44f D2rModelAdapter::MayaToRenderer() {
    Matrix44f m = Matrix44f::zero();
    m.data[0][1] = 1.0f; // x -> y
    m.data[1][2] = 1.0f; // y -> z
    m.data[2][0] = 1.0f; // z -> x
    m.data[3][3] = 1.0f;
    return m;
}

std::shared_ptr<D2rModelAdapter> D2rModelAdapter::LoadModel(const ContentRef& ref,
                                                            std::span<const u8> bytes,
                                                            D2rAssetCache& cache) {
    auto model = cache.AdoptModel(ref.path, bytes);
    if (!model)
        return nullptr;
    if (model->meshes.empty()) {
        std::fprintf(stderr, "[d2r] '%s' has no meshes at LOD %u\n", ref.Describe().c_str(),
                     model->lodLevel);
        return nullptr;
    }
    std::vector<Part> parts;
    parts.push_back({ref.path, std::move(model)});
    auto adapter = std::make_shared<D2rModelAdapter>(std::move(parts));
    adapter->LoadHairTables(cache);
    return adapter;
}

D2rModelAdapter::D2rModelAdapter(std::vector<Part> parts,
                                 std::shared_ptr<const d2r::Skeleton> unitSkeleton,
                                 std::vector<Graft> grafts, const Matrix44f& rootTransform)
    : parts_(std::move(parts)), grafts_(std::move(grafts)) {
    BuildNodes(unitSkeleton.get(), rootTransform);
    BuildGeosets();
}

D2rModelAdapter::~D2rModelAdapter() = default;

i32 D2rModelAdapter::NodeOf(std::string_view bone, i32 graft, bool anyCase) const {
    for (usize n = 1; n < nodes_.size(); ++n)
        if (nodes_[n].graft == graft && nodes_[n].name == bone)
            return static_cast<i32>(n);
    if (anyCase)
        for (usize n = 1; n < nodes_.size(); ++n)
            if (nodes_[n].graft == graft && SameIgnoringCase(nodes_[n].name, bone))
                return static_cast<i32>(n);
    return -1;
}

void D2rModelAdapter::BuildNodes(const d2r::Skeleton* unitSkeleton,
                                 const Matrix44f& rootTransform) {
    const Matrix44f basis = MayaToRenderer();
    const Matrix44f basisInverse = basis.transpose();

    nodes_.clear();
    bonesToRoot_ = 0;
    unresolvedBones_ = 0;
    // Maya's origin, as every bone's inverse bind sees it: a mesh that binds
    // no bone rides this node and must stay where its vertices already are.
    // The unit's own transform sits here, so everything below takes it.
    Node root;
    root.name = "d2r_basis";
    root.localBind = rootTransform * basis;
    root.inverseBind = basisInverse;
    nodes_.push_back(std::move(root));

    // Bind worlds in renderer space, kept beside the nodes to derive locals.
    std::vector<Matrix44f> worlds{nodes_[0].localBind};
    // A skeleton's bones under @p anchor, sharing by name the nodes @p graft
    // already has. Returns the node of its first bone.
    const auto add = [&](const d2r::Skeleton& skeleton, i32 graft, i32 anchor, bool anyCase) {
        std::vector<i32> nodeOfBone(skeleton.bones.size(), -1);
        for (usize b = 0; b < skeleton.bones.size(); ++b) {
            const d2r::Bone& bone = skeleton.bones[b];
            if (const i32 have = NodeOf(bone.name, graft, anyCase); have >= 0) {
                nodeOfBone[b] = have;
                continue;
            }
            Node node;
            node.name = bone.name;
            node.graft = graft;
            // Parents come first in every shipped skeleton; a root, or a bone
            // whose parent is missing, hangs under the anchor.
            node.parent = (bone.parent >= 0 && static_cast<usize>(bone.parent) < b)
                              ? nodeOfBone[static_cast<usize>(bone.parent)]
                              : anchor;
            if (node.parent < 0)
                node.parent = anchor;
            const Matrix44f inverseWorld = InverseWorldOf(bone);
            node.inverseBind = basisInverse * inverseWorld;
            const Matrix44f world =
                Matrix44f::inverse(inverseWorld) * worlds[static_cast<usize>(anchor)];
            node.localBind = world * Matrix44f::inverse(worlds[static_cast<usize>(node.parent)]);
            nodeOfBone[b] = static_cast<i32>(nodes_.size());
            nodes_.push_back(std::move(node));
            worlds.push_back(world);
        }
        return nodeOfBone.empty() ? -1 : nodeOfBone[0];
    };

    // Per graft (-1 the unit): its anchor node, and the first bone of the
    // skeleton its meshes bind to, when they bind to one skeleton alone.
    std::vector<i32> anchorOf(grafts_.size() + 1, 0);
    std::vector<i32> firstBoneOf(grafts_.size() + 1, -1);
    if (unitSkeleton) {
        firstBoneOf[0] = add(*unitSkeleton, -1, 0, false);
    } else {
        // A lone model, or a unit whose skeleton is not shipped: the parts'
        // own skeletons, merged by name.
        for (const Part& part : parts_)
            if (part.model && part.graft < 0)
                add(part.model->skeleton, -1, 0, true);
    }
    for (usize g = 0; g < grafts_.size(); ++g) {
        const Graft& graft = grafts_[g];
        // D2R matches the bone exactly; seven shipped attachments spell it in
        // another case, and one names a bone no skeleton has, which leaves the
        // item at the unit's origin (D2R_MODELS_PLAN.md §10, P4 done).
        i32 bone = graft.bone.empty() ? -1 : NodeOf(graft.bone, -1, true);
        if (bone < 0) {
            if (!graft.bone.empty())
                std::fprintf(stderr,
                             "[d2r] '%s' attaches to bone '%s', which the unit does not have\n",
                             graft.name.c_str(), graft.bone.c_str());
            bone = 0;
        }
        Node node;
        node.name = graft.name.empty() ? std::string("d2r_graft") : graft.name;
        node.parent = bone;
        node.graft = static_cast<i32>(g);
        // The graft's vertices are in its own Maya space, which the basis
        // folded into them maps out of; the transform then places them.
        node.inverseBind = basisInverse;
        node.localBind = graft.transform;
        const i32 anchor = static_cast<i32>(nodes_.size());
        const Matrix44f world = graft.transform * worlds[static_cast<usize>(bone)];
        nodes_.push_back(std::move(node));
        worlds.push_back(world);
        anchorOf[g + 1] = anchor;
        if (graft.skeleton) {
            firstBoneOf[g + 1] = add(*graft.skeleton, static_cast<i32>(g), anchor, false);
        } else {
            for (const Part& part : parts_)
                if (part.model && part.graft == static_cast<i32>(g))
                    add(part.model->skeleton, static_cast<i32>(g), anchor, false);
        }
    }

    bindPalette_.resize(nodes_.size());
    for (usize n = 0; n < nodes_.size(); ++n)
        bindPalette_[n] = nodes_[n].inverseBind * worlds[n];

    meshBones_.assign(parts_.size(), {});
    rigidNode_.assign(parts_.size(), 0);
    for (usize p = 0; p < parts_.size(); ++p) {
        if (!parts_[p].model)
            continue;
        const i32 graft = parts_[p].graft;
        const usize slot = static_cast<usize>(graft + 1);
        rigidNode_[p] = anchorOf[slot];
        // Bound to one skeleton (the unit's, or an item's own), a bone that
        // skeleton lacks takes its first bone, as Granny's failed lookup
        // leaves the binding. Merged part skeletons have every bone.
        const i32 first = firstBoneOf[slot];
        const bool merged = graft < 0 ? unitSkeleton == nullptr
                                      : grafts_[static_cast<usize>(graft)].skeleton == nullptr;
        const auto& meshes = parts_[p].model->meshes;
        meshBones_[p].resize(meshes.size());
        for (usize m = 0; m < meshes.size(); ++m) {
            auto& bones = meshBones_[p][m];
            for (const std::string& name : meshes[m].boneNames) {
                i32 node = NodeOf(name, graft, merged);
                if (node < 0 && !merged && first >= 0) {
                    node = first;
                    // Counted for the unit's own parts: an item's model bone is
                    // never in its `dropped_items` skeleton, and binds to its root.
                    bonesToRoot_ += graft < 0 ? 1 : 0;
                }
                if (node < 0) {
                    std::fprintf(stderr,
                                 "[d2r] '%s': mesh '%s' binds bone '%s', which no skeleton has\n",
                                 parts_[p].path.c_str(), meshes[m].name.c_str(), name.c_str());
                    ++unresolvedBones_;
                    node = rigidNode_[p];
                }
                bones.push_back(node);
            }
        }
    }
}

i32 D2rModelAdapter::TextureFor(const std::string& gamePath, bool linear) {
    const std::string key = D2rGamePathKey(gamePath);
    for (usize i = 0; i < textures_.size(); ++i)
        if (textures_[i].key == key)
            return static_cast<i32>(i);
    textures_.push_back({key, linear});
    return static_cast<i32>(textures_.size() - 1);
}

void D2rModelAdapter::InfluenceOf(usize p, usize m, u32 v, i32 (&nodes)[4],
                                  f32 (&weights)[4]) const {
    const d2r::Mesh& mesh = parts_[p].model->meshes[m];
    const auto& bones = meshBones_[p][m];
    for (int lane = 0; lane < 4; ++lane) {
        nodes[lane] = 0;
        weights[lane] = 0.0f;
    }
    const bool skinned = !mesh.boneIndices.empty() && !bones.empty();
    if (!skinned || v >= mesh.boneIndices.size() || v >= mesh.boneWeights.size()) {
        // A rigid mesh, or one whose only binding is one bone, follows that
        // bone; one that names none rides its part's anchor.
        nodes[0] = bones.empty() ? rigidNode_[p] : bones[0];
        weights[0] = 1.0f;
        return;
    }
    const auto& idx = mesh.boneIndices[v];
    const Vector4f& w = mesh.boneWeights[v];
    const f32 lanes[4] = {w.x, w.y, w.z, w.w};
    for (int lane = 0; lane < 4; ++lane) {
        const bool live = idx[lane] < bones.size() && lanes[lane] > 0.0f;
        nodes[lane] = live ? bones[idx[lane]] : 0;
        weights[lane] = live ? lanes[lane] : 0.0f;
    }
}

void D2rModelAdapter::BuildGeosets() {
    geosets_.clear();
    maps_.clear();
    textures_.clear();
    geosetBounds_.clear();
    for (usize p = 0; p < parts_.size(); ++p) {
        const d2r::ModelFile* model = parts_[p].model.get();
        if (!model)
            continue;
        for (usize m = 0; m < model->meshes.size(); ++m) {
            const d2r::Mesh& mesh = model->meshes[m];
            for (usize g = 0; g < mesh.groups.size(); ++g) {
                const d2r::TriangleGroup& group = mesh.groups[g];
                if (group.triangleCount == 0)
                    continue;
                Geoset geoset{static_cast<u32>(p), static_cast<u32>(m), static_cast<u32>(g)};
                if (group.material < mesh.materials.size() &&
                    mesh.materials[group.material] < model->materials.size())
                    geoset.material = mesh.materials[group.material];
                geosets_.push_back(geoset);

                GeosetMaps maps;
                if (geoset.material != ~0u) {
                    const d2r::Material& material = model->materials[geoset.material];
                    if (const std::string* t = material.texture("AlbedoTexture"))
                        maps.albedo = TextureFor(*t, false);
                    if (const std::string* t = material.texture("NormalTexture"))
                        maps.normal = TextureFor(*t, true);
                    if (const std::string* t = material.texture("ORMTexture"))
                        maps.orm = TextureFor(*t, true);
                    if (material.technique == d2r::Technique::StandardHair) {
                        if (const std::string* t = material.texture("HRTTexture"))
                            maps.hrt = TextureFor(*t, true);
                        if (const std::string* t = material.texture("FlowTexture"))
                            maps.flow = TextureFor(*t, true);
                    }
                }
                maps_.push_back(maps);

                // Where each vertex is drawn at bind: an item's are stored in
                // its own space and placed by its graft.
                ::whiteout::flakes::ModelBounds box;
                for (const u32 v : CompactGroup(mesh, group, nullptr)) {
                    i32 nodes[4];
                    f32 weights[4];
                    InfluenceOf(p, m, v, nodes, weights);
                    const Vector3f q = ToRenderer(mesh.positions[v]);
                    Vector3f s{0, 0, 0};
                    f32 total = 0.0f;
                    for (int lane = 0; lane < 4; ++lane) {
                        if (weights[lane] <= 0.0f)
                            continue;
                        const Vector3f t =
                            TransformPoint(bindPalette_[static_cast<usize>(nodes[lane])], q);
                        s = {s.x + t.x * weights[lane], s.y + t.y * weights[lane],
                             s.z + t.z * weights[lane]};
                        total += weights[lane];
                    }
                    Grow(box, total > 0.0f ? Vector3f{s.x / total, s.y / total, s.z / total} : q);
                }
                geosetBounds_.push_back(box);
            }
        }
    }
}

const d2r::Material* D2rModelAdapter::MaterialOf(usize g) const {
    if (g >= geosets_.size() || geosets_[g].material == ~0u)
        return nullptr;
    const d2r::ModelFile* model = parts_[geosets_[g].part].model.get();
    return model ? &model->materials[geosets_[g].material] : nullptr;
}

D2rModelAdapter::GeosetMaps D2rModelAdapter::MapsOf(usize g) const {
    return g < maps_.size() ? maps_[g] : GeosetMaps{};
}

void D2rModelAdapter::LoadHairTables(D2rAssetCache& cache) {
    for (usize g = 0; g < maps_.size(); ++g) {
        const d2r::Material* m = MaterialOf(g);
        if (!m || m->technique != d2r::Technique::StandardHair)
            continue;
        // SelfShadowing is 1 where the material leaves it out, as in the game.
        if (const std::string* path = m->string("ReflectanceTexture"))
            maps_[g].hairTable = cache.HairTable(*path, m->scalar("SelfShadowing").value_or(1.0f));
    }
}

void D2rModelAdapter::LoadItemColours(D2rAssetCache& cache) {
    itemTransforms_ = cache.ItemTransforms();
    if (!itemTransforms_)
        return;
    for (usize g = 0; g < maps_.size(); ++g)
        if (const d2r::Material* material = MaterialOf(g))
            if (const std::string* t = material->texture("MaskTexture"))
                maps_[g].mask = TextureFor(*t, true);
}

const d2r::ColorTransform* D2rModelAdapter::TintOf(usize g) const {
    if (!outfit_ || !itemTransforms_ || !layout_ || g >= geosets_.size() || geosets_[g].part >= layout_->parts.size())
        return nullptr;
    const D2rUnitLayout::Part& part = layout_->parts[geosets_[g].part];
    if (part.kind == D2rUnitLayout::PartKind::Base)
        return nullptr;
    const auto it = outfit_->tints.find(part.location >= 0 ? part.location : kD2rBodyLocation);
    return it != outfit_->tints.end() ? itemTransforms_->find(it->second.materialClass, it->second.colour) : nullptr;
}

const std::string& D2rModelAdapter::NodeName(usize n) const {
    static const std::string kNone;
    return n < nodes_.size() ? nodes_[n].name : kNone;
}

const Matrix44f& D2rModelAdapter::NodeLocalBind(usize n) const {
    static const Matrix44f kIdentity = Matrix44f::identity();
    return n < nodes_.size() ? nodes_[n].localBind : kIdentity;
}

const Matrix44f& D2rModelAdapter::BindPalette(usize n) const {
    static const Matrix44f kIdentity = Matrix44f::identity();
    return n < bindPalette_.size() ? bindPalette_[n] : kIdentity;
}

// ---------------------------------------------------------------------------
// Geometry
// ---------------------------------------------------------------------------

std::vector<MeshData> D2rModelAdapter::GetMeshes() {
    std::vector<MeshData> out;
    out.reserve(geosets_.size());
    const auto attrs = DescribeD2rVertex();
    for (usize gi = 0; gi < geosets_.size(); ++gi) {
        const Geoset& geoset = geosets_[gi];
        const d2r::Mesh& mesh = parts_[geoset.part].model->meshes[geoset.mesh];

        MeshData md;
        md.geosetId = static_cast<i32>(gi);
        md.materialId = static_cast<i32>(gi);
        md.lod = 0;
        md.baked.stride = sizeof(D2rVertex);
        md.baked.attributes = attrs;
        const std::vector<u32> used = CompactGroup(mesh, mesh.groups[geoset.group], &md.indices);

        md.positions.reserve(used.size());
        md.baked.data.resize(used.size() * sizeof(D2rVertex));
        auto* dst = reinterpret_cast<D2rVertex*>(md.baked.data.data());
        for (usize k = 0; k < used.size(); ++k) {
            const u32 v = used[k];
            D2rVertex& d = dst[k];
            d.position = ToRenderer(mesh.positions[v]);
            d.normal = v < mesh.normals.size() ? ToRenderer(mesh.normals[v]) : Vector3f{0, 0, 1};
            // As stored: D2R's vertex program hands the UV to the sampler
            // untouched, and its textures are uploaded in file order, as ours are.
            d.uv = v < mesh.uvs.size() ? mesh.uvs[v] : Vector2f{0, 0};
            if (v < mesh.tangents.size()) {
                const Vector4f& t = mesh.tangents[v];
                const Vector3f r = ToRenderer({t.x, t.y, t.z});
                d.tangent = {r.x, r.y, r.z, t.w < 0.0f ? -1.0f : 1.0f};
            } else {
                d.tangent = {1, 0, 0, 1};
            }
            md.positions.push_back(d.position);
        }
        out.push_back(std::move(md));
    }
    return out;
}

::whiteout::flakes::ModelBounds D2rModelAdapter::GetBounds() {
    ::whiteout::flakes::ModelBounds bounds;
    // Every geoset when none is shown: two units' only model is on a layer
    // they never show (`willowisp1`, `izualghost`: their particles are them),
    // and the view still needs somewhere to look.
    for (const bool shownOnly : {true, false}) {
        for (usize g = 0; g < geosetBounds_.size(); ++g) {
            // An effect's copy frames nothing: Tyrael's wings are three times
            // his width, and the view is of him.
            if ((shownOnly && g < geosetHidden_.size() && geosetHidden_[g]) ||
                !geosetBounds_[g].valid || geosets_[g].fxEffect >= 0)
                continue;
            Grow(bounds, geosetBounds_[g].min);
            Grow(bounds, geosetBounds_[g].max);
        }
        if (bounds.valid)
            break;
    }
    // Effects alone cover nothing until they play: about a person's size around
    // each, where Diablo II Resurrected's units are.
    if (geosets_.empty()) {
        constexpr f32 kReach = 5.0f;
        for (const auto& effect : Evaluate(PoseRequest{}).cornStates) {
            const auto& at = effect.transform.data[3];
            Grow(bounds, {at[0] - kReach, at[1] - kReach, at[2] - kReach});
            Grow(bounds, {at[0] + kReach, at[1] + kReach, at[2] + kReach});
        }
    }
    return bounds;
}

::whiteout::flakes::ModelBounds D2rModelAdapter::GetFramingBounds(i32 sequence) {
    if (!animation_ || sequence < 0 || static_cast<usize>(sequence) >= animation_->Sequences().size())
        return GetBounds();
    const ClipRef play{.sequence = sequence};
    PoseRequest req;
    req.clips = std::span<const ClipRef>(&play, 1);
    const FrameState fs = Evaluate(req);
    std::vector<Matrix44f> palette(nodes_.size());
    for (usize n = 0; n < nodes_.size(); ++n)
        palette[n] = nodes_[n].inverseBind * fs.boneWorldMatrices[n];

    ::whiteout::flakes::ModelBounds bounds;
    for (usize g = 0; g < geosets_.size(); ++g) {
        if ((g < geosetHidden_.size() && geosetHidden_[g]) || geosets_[g].fxEffect >= 0)
            continue;
        const Geoset& geoset = geosets_[g];
        const d2r::Mesh& mesh = parts_[geoset.part].model->meshes[geoset.mesh];
        for (const u32 v : CompactGroup(mesh, mesh.groups[geoset.group], nullptr)) {
            i32 nodes[4];
            f32 weights[4];
            InfluenceOf(geoset.part, geoset.mesh, v, nodes, weights);
            const Vector3f q = ToRenderer(mesh.positions[v]);
            Vector3f s{0, 0, 0};
            f32 total = 0.0f;
            for (int lane = 0; lane < 4; ++lane) {
                if (weights[lane] <= 0.0f)
                    continue;
                const Vector3f t = TransformPoint(palette[static_cast<usize>(nodes[lane])], q);
                s = {s.x + t.x * weights[lane], s.y + t.y * weights[lane], s.z + t.z * weights[lane]};
                total += weights[lane];
            }
            Grow(bounds, total > 0.0f ? Vector3f{s.x / total, s.y / total, s.z / total} : q);
        }
    }
    return bounds.valid ? bounds : GetBounds();
}

// ---------------------------------------------------------------------------
// Textures
// ---------------------------------------------------------------------------

std::vector<TextureData> D2rModelAdapter::GetTextures() {
    std::vector<TextureData> out;
    out.reserve(textures_.size());
    for (usize i = 0; i < textures_.size(); ++i) {
        TextureData td;
        td.textureId = static_cast<i32>(i);
        td.replaceableId = 0;
        td.width = 0;
        td.height = 0;
        td.linearData = textures_[i].linear;
        // A path, which is what the staging route reads when the key has no
        // leading '#'. Lower case so two spellings of one file share a slot.
        td.sharedKey = D2rCascPath(textures_[i].key);
        out.push_back(std::move(td));
    }
    return out;
}

// ---------------------------------------------------------------------------
// Skeleton and skinning
// ---------------------------------------------------------------------------

SkeletonData D2rModelAdapter::GetSkeleton() {
    SkeletonData sk;
    sk.nodeCount = static_cast<i32>(nodes_.size());
    sk.nodeParents.reserve(nodes_.size());
    sk.inverseBindMatrices.reserve(nodes_.size());
    sk.billboardFlags.assign(nodes_.size(), 0u);
    for (const Node& node : nodes_) {
        sk.nodeParents.push_back(node.parent);
        sk.inverseBindMatrices.push_back(node.inverseBind);
    }
    return sk;
}

std::vector<SkinWeightData> D2rModelAdapter::GetSkinWeights() {
    std::vector<SkinWeightData> out;
    out.reserve(geosets_.size());
    for (usize gi = 0; gi < geosets_.size(); ++gi) {
        const Geoset& geoset = geosets_[gi];
        const d2r::Mesh& mesh = parts_[geoset.part].model->meshes[geoset.mesh];

        SkinWeightData sw;
        sw.geosetId = static_cast<i32>(gi);
        sw.globalVertexIndices = true;
        const std::vector<u32> used = CompactGroup(mesh, mesh.groups[geoset.group], nullptr);

        sw.influences.resize(used.size());
        for (usize k = 0; k < used.size(); ++k) {
            auto& inf = sw.influences[k];
            i32 nodes[4];
            f32 weights[4];
            InfluenceOf(geoset.part, geoset.mesh, used[k], nodes, weights);
            for (int lane = 0; lane < 4; ++lane) {
                inf.boneIdx[lane] = nodes[lane];
                inf.weight[lane] = weights[lane];
            }
        }
        out.push_back(std::move(sw));
    }
    return out;
}

// ---------------------------------------------------------------------------
// Animation
// ---------------------------------------------------------------------------

void D2rModelAdapter::SetAnimation(std::shared_ptr<D2rAnimation> animation,
                                   const d2r::Skeleton& skeleton) {
    animation_ = std::move(animation);
    animNodes_.clear();
    for (const d2r::Bone& bone : skeleton.bones)
        animNodes_.push_back(NodeOf(bone.name, -1, false));
}

std::vector<SequenceInfo> D2rModelAdapter::GetSequences() const {
    if (animation_ && !animation_->Sequences().empty())
        return animation_->SequenceTable();
    // Nothing to play still gives the actor a clock.
    SequenceInfo s;
    s.name = "Bind";
    s.startMs = 0;
    s.endMs = 1000;
    return {std::move(s)};
}

TransitionPolicy D2rModelAdapter::DefaultTransition() const {
    return animation_ && !animation_->Sequences().empty() ? animation_->Transitions()
                                                          : TransitionPolicy{};
}

i32 D2rModelAdapter::RestSequence() const {
    return animation_ ? animation_->Rest() : -1;
}

std::vector<Matrix44f> D2rModelAdapter::PoseLocals(const PoseRequest& req) const {
    // The unit's own bones take the sampled locals (Maya space under the
    // basis, as their bind locals are); the basis keeps the unit's root
    // transform, and grafts keep their bind locals and follow their bones.
    std::vector<Matrix44f> locals(nodes_.size());
    for (usize i = 0; i < nodes_.size(); ++i)
        locals[i] = nodes_[i].localBind;
    std::vector<d2r::BoneTransform> pose;
    if (animation_ && animation_->Pose(req, pose))
        for (usize b = 0; b < pose.size() && b < animNodes_.size(); ++b)
            if (animNodes_[b] > 0)
                locals[static_cast<usize>(animNodes_[b])] = D2rLocalMatrix(pose[b]);
    return locals;
}

void D2rModelAdapter::SetEffects(std::vector<Effect> effects) {
    effects_ = std::move(effects);
    // An object effect draws its model again with its own material (the
    // game's ModelInstanceTracking): a copy of every geoset of that part, which
    // the shading draws only through the effect.
    std::erase_if(geosets_, [](const Geoset& g) { return g.fxEffect >= 0; });
    const usize own = geosets_.size();
    maps_.resize(own);
    geosetBounds_.resize(own);
    for (usize e = 0; e < effects_.size(); ++e) {
        if (effects_[e].part < 0)
            continue;
        for (usize g = 0; g < own; ++g) {
            if (static_cast<i32>(geosets_[g].part) != effects_[e].part)
                continue;
            Geoset copy = geosets_[g];
            copy.fxEffect = static_cast<i32>(e);
            geosets_.push_back(copy);
            maps_.push_back(maps_[g]);
            geosetBounds_.push_back(geosetBounds_[g]);
        }
    }
    for (Effect& e : effects_) {
        e.node = 0;
        if (!e.bone.empty()) {
            // Exactly, as D2R finds bones, then ignoring case; one neither
            // finds stays at its graft or the unit's origin.
            if (const i32 n = NodeOf(e.bone, e.graft, true); n >= 0) {
                e.node = n;
                continue;
            }
        }
        if (e.graft >= 0)
            for (usize n = 1; n < nodes_.size(); ++n)
                if (nodes_[n].graft == e.graft) {
                    e.node = static_cast<i32>(n);
                    break;
                }
    }
}

std::vector<renderer::model::CornEmitterInit> D2rModelAdapter::GetCornEmitterInits() {
    std::vector<renderer::model::CornEmitterInit> out;
    out.reserve(effects_.size());
    for (usize i = 0; i < effects_.size(); ++i) {
        renderer::model::CornEmitterInit c;
        c.emitterId = static_cast<i32>(i);
        c.pkbPath = D2rCascPath(effects_[i].path);
        c.defaultEmissionRate = 1.0f;
        c.defaultLifeSpan = 1.0f;
        c.defaultSpeed = 1.0f;
        // Authored in Maya's axes and the game's units, as the models are.
        c.hasSimAxes = true;
        c.simAxes = MayaToRenderer();
        c.triggered = !effects_[i].timeline.empty();
        c.triggerFollows = effects_[i].follows;
        out.push_back(std::move(c));
    }
    return out;
}

FrameState D2rModelAdapter::Evaluate(const PoseRequest& req) const {
    FrameState fs;
    const std::vector<Matrix44f> locals = PoseLocals(req);
    // Parents first, so one forward walk composes the pose.
    fs.boneWorldMatrices.assign(nodes_.size(), Matrix44f::identity());
    for (usize i = 0; i < nodes_.size(); ++i) {
        const i32 p = nodes_[i].parent;
        fs.boneWorldMatrices[i] = (p >= 0 && static_cast<usize>(p) < i)
                                      ? locals[i] * fs.boneWorldMatrices[static_cast<usize>(p)]
                                      : locals[i];
    }
    if (!geosetHidden_.empty()) {
        fs.geosetHidden.assign(geosets_.size(), 0);
        for (usize g = 0; g < geosets_.size() && g < geosetHidden_.size(); ++g)
            fs.geosetHidden[g] = geosetHidden_[g] != 0 ? 1 : 0;
    }

    if (!effects_.empty()) {
        // The game tells a unit's effects which mode the unit is in
        // (`MonsterState`, an int): the state playing most.
        i32 sequence = -1;
        f32 weight = -1.0f;
        for (const auto& clip : req.clips)
            if (clip.weight > weight) {
                weight = clip.weight;
                sequence = clip.sequence;
            }
        const i32 mode = animation_ ? animation_->ModeOf(sequence) : 1;
        Vector4f modeBits{0, 0, 0, 0};
        std::memcpy(&modeBits.x, &mode, sizeof(mode));

        // The timelines the playing clips read, for the effects they spawn.
        std::vector<std::pair<std::string, const ClipRef*>> playing;
        if (animation_)
            for (const auto& clip : req.clips)
                if (clip.weight > 0.0f)
                    if (std::string key = animation_->TimelineKey(clip.sequence); !key.empty())
                        playing.emplace_back(std::move(key), &clip);

        fs.cornStates.resize(effects_.size());
        for (usize i = 0; i < effects_.size(); ++i) {
            const Effect& e = effects_[i];
            const usize node = static_cast<usize>(e.node) < nodes_.size() ? static_cast<usize>(e.node) : 0;
            Matrix44f m = e.local * fs.boneWorldMatrices[node] * req.world;
            // The node's turn and place; its scale stays out of the simulation,
            // as the game's effect instances take none.
            for (i32 r = 0; r < 3; ++r) {
                const f32 len = std::sqrt(m.data[r][0] * m.data[r][0] + m.data[r][1] * m.data[r][1] +
                                          m.data[r][2] * m.data[r][2]);
                if (len > 1e-6f)
                    for (i32 c = 0; c < 3; ++c)
                        m.data[r][c] /= len;
            }
            auto& cs = fs.cornStates[i];
            cs.emitterId = static_cast<i32>(i);
            cs.transform = m;
            cs.scale = 1.0f;
            cs.visibility = i < effectHidden_.size() && effectHidden_[i] ? 0.0f : 1.0f;
            cs.attributes = {{"MonsterState", modeBits}};
            if (!e.timeline.empty()) {
                // How many times the heaviest clip reading its timeline has
                // passed the event: each new count spawns it again.
                const ClipRef* by = nullptr;
                for (const auto& [key, clip] : playing)
                    if (key == e.timeline && (!by || clip->weight > by->weight))
                        by = clip;
                if (by && by->elapsedMs >= e.eventMs) {
                    const i32 period = std::max(animation_->DurationMs(by->sequence), 1);
                    cs.trigger = by->loop ? static_cast<u32>((by->elapsedMs - e.eventMs) / period) + 1u : 1u;
                }
            }
        }
    }
    return fs;
}

} // namespace whiteout::flakes::io
