#include "io/ow/ow_model_adapter.h"

#include "io/ow/ow_animation.h"
#include "io/ow/ow_game_program.h"
#include "io/ow/ow_material.h"
#include "io/ow/ow_paths.h"
#include "io/ow/ow_space.h"
#include "io/ow/ow_texture.h"
#include "whiteout/flakes/pose_stage.h"

#if WDX_HAS_PHYSICS
#include "renderer/profiles/overwatch/ow_cloth.h"
#include "renderer/profiles/overwatch/ow_physics.h"
#endif

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <set>

namespace whiteout::flakes::io {

using renderer::model::FrameState;
using renderer::model::MeshData;
using renderer::model::SequenceInfo;
using renderer::model::SkeletonData;
using renderer::model::SkinWeightData;
using renderer::model::TextureData;
using renderer::model::VertexAttribute;
using renderer::model::VertexSemantic;

namespace {

struct OwVertex {
    Vector3f position;
    Vector3f normal;
    Vector2f uv;
    Vector4f tangent;    // .w the bitangent sign
    Vector2f moreUvs[2]; // The second and third sets; the first where the mesh has none.
    std::array<u8, 4> color; // All zeros, as the game's shaders read a mesh that has none.
};
static_assert(sizeof(OwVertex) == 68, "DescribeOwVertex offsets assume a 68-byte record");
static_assert(ow::kMaxUvSets == 3);

void Grow(::whiteout::flakes::ModelBounds& b, const Vector3f& p) {
    if (!b.valid) {
        b.min = b.max = p;
        b.valid = true;
        return;
    }
    b.min = {std::min(b.min.x, p.x), std::min(b.min.y, p.y), std::min(b.min.z, p.z)};
    b.max = {std::max(b.max.x, p.x), std::max(b.max.y, p.y), std::max(b.max.z, p.z)};
}

void Grow(::whiteout::flakes::ModelBounds& b, const ::whiteout::flakes::ModelBounds& by) {
    if (by.valid) {
        Grow(b, by.min);
        Grow(b, by.max);
    }
}

void Collapse(Matrix44f& world) {
    for (int row = 0; row < 3; ++row)
        for (f32& v : world.data[row])
            v = 0.0f;
}

OwAssembly Alone(ow::Model model, std::vector<OwSurface> surfaces) {
    OwAssembly out;
    OwPiece& body = out.pieces.emplace_back();
    body.model = std::move(model);
    body.surfaces = std::move(surfaces);
    return out;
}

} // namespace

std::vector<VertexAttribute> DescribeOwVertex() {
    return {
        {VertexSemantic::Position, 0, gfx::Format::R32G32B32_FLOAT, 0},
        {VertexSemantic::Normal, 0, gfx::Format::R32G32B32_FLOAT, 12},
        {VertexSemantic::TexCoord, 0, gfx::Format::R32G32_FLOAT, 24},
        {VertexSemantic::Tangent, 0, gfx::Format::R32G32B32A32_FLOAT, 32},
        {VertexSemantic::TexCoord, 1, gfx::Format::R32G32B32A32_FLOAT, 48},
        {VertexSemantic::Color, 0, gfx::Format::R8G8B8A8_UNORM, 64},
    };
}

std::vector<std::vector<u32>> OwSplitByBones(std::span<const u32> indices,
                                             std::span<const OwInfluence> influences, usize limit) {
    std::vector<std::vector<u32>> parts(1);
    std::vector<i32> used; // sorted
    for (usize i = 0; i + 3 <= indices.size(); i += 3) {
        std::vector<i32> with = used;
        for (usize corner = 0; corner < 3; ++corner) {
            const OwInfluence& influence = influences[indices[i + corner]];
            for (int lane = 0; lane < 4; ++lane) {
                const auto at = std::lower_bound(with.begin(), with.end(), influence.nodes[lane]);
                if (at == with.end() || *at != influence.nodes[lane])
                    with.insert(at, influence.nodes[lane]);
            }
        }
        if (with.size() > limit && !parts.back().empty()) {
            // The triangle starts the next part, with its own nodes alone.
            parts.emplace_back();
            used.clear();
            i -= 3;
            continue;
        }
        used.swap(with);
        parts.back().insert(parts.back().end(), indices.begin() + static_cast<std::ptrdiff_t>(i),
                            indices.begin() + static_cast<std::ptrdiff_t>(i + 3));
    }
    return parts;
}

Matrix44f OwLocalMatrix(const ow::BoneTransform& t) {
    const Quaternion& q = t.rotation;
    const f32 xx = q.x * q.x, yy = q.y * q.y, zz = q.z * q.z;
    const f32 xy = q.x * q.y, xz = q.x * q.z, yz = q.y * q.z;
    const f32 wx = q.w * q.x, wy = q.w * q.y, wz = q.w * q.z;
    Matrix44f m = Matrix44f::identity();
    m.data[0][0] = t.scale.x * (1.0f - 2.0f * (yy + zz));
    m.data[0][1] = t.scale.x * (2.0f * (xy + wz));
    m.data[0][2] = t.scale.x * (2.0f * (xz - wy));
    m.data[1][0] = t.scale.y * (2.0f * (xy - wz));
    m.data[1][1] = t.scale.y * (1.0f - 2.0f * (xx + zz));
    m.data[1][2] = t.scale.y * (2.0f * (yz + wx));
    m.data[2][0] = t.scale.z * (2.0f * (xz + wy));
    m.data[2][1] = t.scale.z * (2.0f * (yz - wx));
    m.data[2][2] = t.scale.z * (1.0f - 2.0f * (xx + yy));
    m.data[3][0] = t.translation.x;
    m.data[3][1] = t.translation.y;
    m.data[3][2] = t.translation.z;
    return m;
}

std::shared_ptr<OwModelAdapter> OwModelAdapter::Load(const ContentRef& ref,
                                                     std::span<const u8> bytes,
                                                     OwAssetCache& cache) {
    std::optional<OwAssembly> assembly = OwAssemble(ref, bytes, cache);
    if (!assembly)
        return nullptr;
    auto out = std::make_shared<OwModelAdapter>(std::move(*assembly));
    bool any = false, unseen = false;
    for (usize g = 0; g < out->geosets_.size(); ++g) {
        any = any || out->Shown(g);
        unseen = unseen || out->SurfaceOf(g).left == OwSurface::Left::Unseen;
    }
    if (!any)
        std::fprintf(stderr, "[ow] '%s' shows nothing: %s\n", ref.Describe().c_str(),
                     unseen ? "the game only bumps into it" : "Flakes has no shader for it yet");
    return out;
}

OwModelAdapter::OwModelAdapter(ow::Model model, std::vector<Surface> surfaces)
    : OwModelAdapter(Alone(std::move(model), std::move(surfaces))) {}

OwModelAdapter::OwModelAdapter(OwAssembly assembly)
    : model_(assembly.model), look_(assembly.look), opened_(assembly.opened), skin_(assembly.skin),
      skinModel_(assembly.skinModel), locale_(std::move(assembly.locale)),
      pieces_(std::move(assembly.pieces)) {
    for (OwPiece& piece : pieces_)
        piece.surfaces.resize(std::max<usize>(piece.model.materialKeys.size(), 1));
    BuildNodes();
    BuildGeosets();
    FindProps();
}

OwModelAdapter::~OwModelAdapter() = default;

void OwModelAdapter::BuildNodes() {
    const auto add = [&](i32 parent, const Matrix44f& local, const Matrix44f& world) {
        parents_.push_back(parent);
        localBinds_.push_back(local);
        worldBinds_.push_back(world);
        inverseBinds_.push_back(Matrix44f::inverse(world));
        return static_cast<i32>(parents_.size() - 1);
    };
    const Matrix44f basis = OwBasisToRenderer();
    add(-1, basis, basis);
    for (const OwPiece& piece : pieces_) {
        PieceNodes& nodes = nodes_.emplace_back();
        if (nodes_.size() > 1) {
            const i32 parent = piece.bone + 1;
            const Matrix44f local = OwLocalMatrix(piece.place);
            nodes.root = add(parent, local, local * worldBinds_[static_cast<usize>(parent)]);
        }
        nodes.first = static_cast<i32>(parents_.size());
        for (const ow::Bone& bone : piece.model.skeleton.bones)
            add(bone.parent < 0 ? nodes.root : nodes.first + bone.parent, OwLocalMatrix(bone.local),
                OwLocalMatrix(bone.world) * worldBinds_[static_cast<usize>(nodes.root)]);
    }
}

std::vector<OwInfluence> OwModelAdapter::InfluencesOf(usize piece,
                                                      const ow::Submesh& submesh) const {
    const i32 bones = static_cast<i32>(pieces_[piece].model.skeleton.bones.size());
    const PieceNodes& nodes = nodes_[piece];
    std::vector<OwInfluence> out(submesh.positions.size());
    for (usize v = 0; v < out.size(); ++v) {
        OwInfluence& to = out[v];
        f32 total = 0.0f;
        if (v < submesh.influences.size()) {
            std::array<int, 8> lanes{0, 1, 2, 3, 4, 5, 6, 7};
            const ow::Influence& from = submesh.influences[v];
            std::partial_sort(lanes.begin(), lanes.begin() + 4, lanes.end(), [&](int a, int b) {
                return from.weights[a] != from.weights[b] ? from.weights[a] > from.weights[b]
                                                          : a < b;
            });
            for (int lane = 0; lane < 4; ++lane) {
                const i32 bone = from.bones[lanes[lane]];
                const f32 weight = from.weights[lanes[lane]];
                if (weight <= 0.0f || bone >= bones)
                    continue;
                to.nodes[lane] = nodes.first + bone;
                to.weights[lane] = weight;
                total += weight;
            }
        }
        if (total <= 0.0f) {
            // A rigid submesh follows the root bone.
            to = {};
            to.nodes[0] = bones > 0 ? nodes.first : nodes.root;
            to.weights[0] = total = 1.0f;
        }
        for (f32& weight : to.weights)
            weight /= total;
    }
    return out;
}

i32 OwModelAdapter::TextureFor(Guid guid, bool linear, Texture::Form form) {
    if (guid == 0)
        return -1;
    for (usize i = 0; i < textures_.size(); ++i)
        if (textures_[i].guid == guid && textures_[i].linear == linear && textures_[i].form == form)
            return static_cast<i32>(i);
    textures_.push_back({guid, linear, {}, form});
    return static_cast<i32>(textures_.size() - 1);
}

i32 OwModelAdapter::StackFor(const std::vector<Guid>& layers) {
    if (layers.empty())
        return -1;
    const auto at = std::ranges::find(textures_, layers, &Texture::stack);
    if (at != textures_.end())
        return static_cast<i32>(at - textures_.begin());
    textures_.push_back({0, true, layers});
    return static_cast<i32>(textures_.size() - 1);
}

std::vector<OwModelAdapter::GameMap> OwModelAdapter::GameMapsFor(const OwGameMaterial& game) {
    std::vector<GameMap> out;
    for (const OwGameCode* code : {&game.program->pixel, &game.program->vertex, &game.program->skinned})
        for (const ow::ShaderReflection::Texture& read : code->reads.textures) {
            if (read.reg && read.slot == ow::slots::kDetailArray) {
                out.push_back({*read.reg, StackFor(OwPatternStackOf(game.material->data, &code->reads).pictures)});
                continue;
            }
            const Guid guid = game.material->data.texture(read.slot);
            if (!read.reg || guid == 0 || std::ranges::find(out, *read.reg, &GameMap::reg) != out.end())
                continue;
            const bool numbers = read.slot == ow::slots::kPaletteIndex || read.slot == ow::slots::kTeamDyeIndex;
            // As the file says, sRGB or not: the game knows no slot either.
            out.push_back({*read.reg, read.shape == ow::ShaderReflection::Shape::Planes ? StackFor({guid})
                                      : read.shape == ow::ShaderReflection::Shape::Cube
                                          ? TextureFor(guid, false, Texture::Form::Cube)
                                      : numbers ? TextureFor(guid, true, Texture::Form::Numbers)
                                                : TextureFor(guid, false)});
        }
    return out;
}

void OwModelAdapter::BuildGeosets() {
    for (usize p = 0; p < pieces_.size(); ++p) {
        const OwPiece& piece = pieces_[p];
        const std::vector<ow::Submesh>& submeshes = piece.model.submeshes;
        PieceNodes& nodes = nodes_[p];
        const Matrix44f& place = worldBinds_[static_cast<usize>(nodes.root)];
        const auto surfaceOf = [&](const ow::Submesh& submesh) {
            return std::min<u32>(submesh.material, static_cast<u32>(piece.surfaces.size() - 1));
        };
        using Left = OwSurface::Left;
        const auto leftOf = [&](const ow::Submesh& submesh) {
            return piece.surfaces[surfaceOf(submesh)].left;
        };
        // A model of nothing but parts its look leaves out is still a model to see.
        const bool any = std::ranges::any_of(
            submeshes, [&](const ow::Submesh& s) { return leftOf(s) != Left::ByLook; });
        const auto kept = [&](const ow::Submesh& submesh) {
            return !submesh.indices.empty() && (!any || leftOf(submesh) != Left::ByLook);
        };
        const auto needs = [&](const ow::Submesh& submesh) {
            std::vector<u32> ids;
            for (usize i = 0; i < piece.model.partIds.size() && i < 64; ++i)
                if (submesh.parts != ow::Submesh::kNoPart && (submesh.neededParts >> i & 1) != 0)
                    ids.push_back(piece.model.partIds[i]);
            return ids;
        };
        nodes.influences.resize(submeshes.size());
        nodes.maps.resize(piece.surfaces.size());
        nodes.gameMaps.resize(piece.surfaces.size());
        nodes.graphMaps.resize(piece.surfaces.size());
        nodes.cubes.assign(piece.surfaces.size(), -1);
        std::vector<u8> mapped(piece.surfaces.size(), 0);
        const u32 whole = static_cast<u32>(parts_.size());
        parts_.push_back({.piece = static_cast<u32>(p), .shown = piece.shown, .name = piece.name});
        // With none of its parts shown a look says nothing of them.
        const u64 bits = piece.shownParts ? piece.model.partBits(*piece.shownParts) : ~u64{0};
        const bool asLook = std::ranges::any_of(submeshes, [&](const ow::Submesh& s) {
            return kept(s) && leftOf(s) != Left::Unseen && s.drawnWith(bits);
        });
        // In the model's order, so that a list of them does not depend on its mesh.
        std::map<u32, u32> partOf;
        std::set<u32> used;
        for (const ow::Submesh& submesh : submeshes)
            if (kept(submesh))
                for (const auto& ids : {piece.model.partsOf(submesh), needs(submesh)})
                    used.insert(ids.begin(), ids.end());
        for (usize i = 0; i < piece.model.partIds.size(); ++i) {
            const u32 id = piece.model.partIds[i];
            if (used.contains(id) &&
                partOf.try_emplace(id, static_cast<u32>(parts_.size())).second)
                parts_.push_back(
                    {.piece = static_cast<u32>(p),
                     .id = id,
                     .shown = !piece.shownParts || !asLook ||
                              std::ranges::find(*piece.shownParts, id) != piece.shownParts->end(),
                     .name = i < piece.partNames.size() ? piece.partNames[i] : std::string()});
        }
        std::map<Left, u32> partOfLeft;
        for (const Left left : {Left::Unseen, Left::NoShader})
            if (std::ranges::any_of(submeshes, [&](const ow::Submesh& s) {
                    return kept(s) && leftOf(s) == left;
                })) {
                partOfLeft.emplace(left, static_cast<u32>(parts_.size()));
                parts_.push_back({.piece = static_cast<u32>(p), .shown = false, .left = left});
            }
        for (usize s = 0; s < submeshes.size(); ++s) {
            const ow::Submesh& submesh = submeshes[s];
            const u32 surface = surfaceOf(submesh);
            if (!kept(submesh))
                continue;
            std::vector<u32> needed{whole}, anyOf;
            for (const u32 id : piece.model.partsOf(submesh))
                anyOf.push_back(partOf.at(id));
            for (const u32 id : needs(submesh))
                needed.push_back(partOf.at(id));
            if (const auto left = partOfLeft.find(leftOf(submesh)); left != partOfLeft.end())
                needed.push_back(left->second);
            nodes.influences[s] = InfluencesOf(p, submesh);
            for (const std::vector<u32>& split :
                 OwSplitByBones(submesh.indices, nodes.influences[s])) {
                Geoset geoset;
                geoset.piece = static_cast<u32>(p);
                geoset.submesh = static_cast<u32>(s);
                geoset.surface = surface;
                geoset.needed = needed;
                geoset.anyOf = anyOf;
                ::whiteout::flakes::ModelBounds bounds;
                std::vector<i32> remap(submesh.positions.size(), -1);
                for (const u32 v : split) {
                    if (remap[v] < 0) {
                        remap[v] = static_cast<i32>(geoset.vertices.size());
                        geoset.vertices.push_back(v);
                        Grow(bounds, OwTransformPoint(place, submesh.positions[v]));
                    }
                    geoset.indices.push_back(static_cast<u32>(remap[v]));
                }
                geosets_.push_back(std::move(geoset));
                geosetBounds_.push_back(bounds);
            }
            if (!mapped[surface]) {
                mapped[surface] = 1;
                const OwSurfaceDesc& desc = piece.surfaces[surface].desc;
                for (usize m = 0; m < desc.maps.size(); ++m)
                    nodes.maps[surface][m] =
                        m == OwSurfaceDesc::kDetail ? StackFor(desc.detailStack)
                        : m == OwSurfaceDesc::kTeamShares && desc.team.on
                            ? TextureFor(desc.maps[m].texture, true, Texture::Form::Pile)
                            : TextureFor(desc.maps[m].texture, !desc.maps[m].color);
                nodes.cubes[surface] = TextureFor(desc.ownLight.cube, false, Texture::Form::Cube);
                // As its file says, sRGB or not: a graph asks no slot what is in it.
                std::ranges::transform(desc.graph.maps, nodes.graphMaps[surface].begin(),
                                       [&](Guid map) { return TextureFor(map, false); });
                if (const auto& game = piece.surfaces[surface].game)
                    nodes.gameMaps[surface] = GameMapsFor(*game);
            }
        }
    }
}

void OwModelAdapter::SetPartShown(usize part, bool shown) {
    if (part < parts_.size())
        parts_[part].shown = shown;
}

u64 OwModelAdapter::ShownPartsOf(usize p) const {
    const OwPiece& piece = pieces_[p];
    u64 bits = piece.shownParts ? piece.model.partBits(*piece.shownParts) : ~u64{0};
    for (const Part& part : parts_)
        if (part.piece == p && part.id) {
            const u64 bit = piece.model.partBits(std::span(&*part.id, 1));
            bits = part.shown ? bits | bit : bits & ~bit;
        }
    return bits != 0 ? bits : ~u64{0};
}

std::vector<MeshData> OwModelAdapter::GetMeshes() {
    std::vector<MeshData> out;
    out.reserve(geosets_.size());
    const auto attributes = DescribeOwVertex();
    for (usize g = 0; g < geosets_.size(); ++g) {
        const Geoset& geoset = geosets_[g];
        const ow::Submesh& submesh = SubmeshOf(geoset);
        const Matrix44f& place = worldBinds_[static_cast<usize>(nodes_[geoset.piece].root)];
        const u8 placeUvSet = SurfaceOf(g).desc.placeUvSet;
        MeshData mesh;
        mesh.geosetId = static_cast<i32>(g);
        mesh.materialId = static_cast<i32>(g);
        mesh.lod = 0;
        mesh.indices = geoset.indices;
        mesh.baked.stride = sizeof(OwVertex);
        mesh.baked.attributes = attributes;
        mesh.baked.data.resize(geoset.vertices.size() * sizeof(OwVertex));
        auto* vertices = reinterpret_cast<OwVertex*>(mesh.baked.data.data());
        mesh.positions.reserve(geoset.vertices.size());
        for (usize k = 0; k < geoset.vertices.size(); ++k) {
            const u32 v = geoset.vertices[k];
            OwVertex& to = vertices[k];
            to.position = OwTransformPoint(place, submesh.positions[v]);
            to.normal = v < submesh.normals.size() ? OwTransformVector(place, submesh.normals[v])
                                                   : Vector3f{0, 0, 1};
            to.uv = v < submesh.uvs[0].size() ? submesh.uvs[0][v] : Vector2f{0, 0};
            for (usize set = 1; set < ow::kMaxUvSets; ++set)
                to.moreUvs[set - 1] = v < submesh.uvs[set].size() ? submesh.uvs[set][v] : to.uv;
            if (placeUvSet != 0) {
                const Vector3f at = OwFromRenderer(to.position);
                (placeUvSet == 1 ? to.uv : to.moreUvs[placeUvSet - 2]) = {at.x, at.z};
            }
            to.color = {};
            if (v < submesh.colors.size())
                for (usize c = 0; c < 4; ++c)
                    to.color[c] = static_cast<u8>(
                        std::lround(std::clamp(submesh.colors[v].data[c], 0.0f, 1.0f) * 255.0f));
            to.tangent = {1, 0, 0, 1};
            if (v < submesh.tangents.size()) {
                const Vector4f& t = submesh.tangents[v];
                const Vector3f turned = OwTransformVector(place, {t.x, t.y, t.z});
                to.tangent = {turned.x, turned.y, turned.z, t.w < 0.0f ? -1.0f : 1.0f};
            }
            mesh.positions.push_back(to.position);
        }
        out.push_back(std::move(mesh));
    }
    return out;
}

std::vector<TextureData> OwModelAdapter::GetTextures() {
    std::vector<TextureData> out;
    out.reserve(textures_.size());
    for (usize i = 0; i < textures_.size(); ++i) {
        TextureData texture;
        texture.textureId = static_cast<i32>(i);
        texture.replaceableId = 0;
        texture.width = 0;
        texture.height = 0;
        texture.linearData = textures_[i].linear;
        const Guid guid = textures_[i].guid;
        const Texture::Form form = textures_[i].form;
        texture.cubeMap = form == Texture::Form::Cube;
        texture.sharedKey = !textures_[i].stack.empty()      ? OwStackPath(textures_[i].stack)
                            : form == Texture::Form::Pile    ? OwPilePath(guid)
                            : form == Texture::Form::Numbers ? OwNumbersPath(guid)
                            : models::ow::assetType(guid) == models::ow::AssetType::LocalizedTexture
                                ? OwTextPath(guid, locale_)
                                : OwAssetPath(guid);
        out.push_back(std::move(texture));
    }
    return out;
}

SkeletonData OwModelAdapter::GetSkeleton() {
    SkeletonData out;
    out.nodeCount = static_cast<i32>(localBinds_.size());
    out.inverseBindMatrices = inverseBinds_;
    out.billboardFlags.assign(localBinds_.size(), 0u);
    out.nodeParents = parents_;
    return out;
}

std::vector<SkinWeightData> OwModelAdapter::GetSkinWeights() {
    std::vector<SkinWeightData> out;
    out.reserve(geosets_.size());
    for (usize g = 0; g < geosets_.size(); ++g) {
        const Geoset& geoset = geosets_[g];
        SkinWeightData skin;
        skin.geosetId = static_cast<i32>(g);
        skin.globalVertexIndices = true;
        skin.influences.resize(geoset.vertices.size());
        for (usize k = 0; k < geoset.vertices.size(); ++k) {
            const OwInfluence& from =
                nodes_[geoset.piece].influences[geoset.submesh][geoset.vertices[k]];
            for (int lane = 0; lane < 4; ++lane) {
                skin.influences[k].boneIdx[lane] = from.nodes[lane];
                skin.influences[k].weight[lane] = from.weights[lane];
            }
        }
        out.push_back(std::move(skin));
    }
    return out;
}

i32 OwModelAdapter::OnlyNodeOf(usize g) const {
    const Geoset& geoset = geosets_[g];
    const std::vector<OwInfluence>& influences = nodes_[geoset.piece].influences[geoset.submesh];
    const auto follows = [&](u32 v) { return influences[v].weights[1] == 0.0f ? influences[v].nodes[0] : -1; };
    if (geoset.vertices.empty())
        return -1;
    const i32 node = follows(geoset.vertices[0]);
    return std::ranges::all_of(geoset.vertices, [&](u32 v) { return follows(v) == node; }) ? node : -1;
}

::whiteout::flakes::ModelBounds OwModelAdapter::GetBounds() {
    ::whiteout::flakes::ModelBounds bounds;
    for (usize g = 0; g < geosets_.size(); ++g)
        if (Shown(g))
            Grow(bounds, geosetBounds_[g]);
    // With nothing to see, where it would be.
    if (!bounds.valid)
        for (const ::whiteout::flakes::ModelBounds& geoset : geosetBounds_)
            Grow(bounds, geoset);
    return bounds;
}

std::vector<Matrix44f> OwModelAdapter::PaletteOf(i32 sequence, i32 timeMs) const {
    const ClipRef play{.sequence = sequence, .timeMs = timeMs};
    PoseRequest req;
    req.clips = std::span<const ClipRef>(&play, 1);
    std::vector<Matrix44f> palette = Evaluate(req).boneWorldMatrices;
    for (usize n = 0; n < palette.size(); ++n)
        palette[n] = inverseBinds_[n] * palette[n];
    return palette;
}

::whiteout::flakes::ModelBounds
OwModelAdapter::PosedBounds(usize g, std::span<const Matrix44f> palette) const {
    const Geoset& geoset = geosets_[g];
    const ow::Submesh& submesh = SubmeshOf(geoset);
    const PieceNodes& nodes = nodes_[geoset.piece];
    const Matrix44f& place = worldBinds_[static_cast<usize>(nodes.root)];
    ::whiteout::flakes::ModelBounds bounds;
    for (const u32 v : geoset.vertices) {
        const OwInfluence& influence = nodes.influences[geoset.submesh][v];
        const Vector3f at = OwTransformPoint(place, submesh.positions[v]);
        Vector3f posed{0, 0, 0};
        for (int lane = 0; lane < 4; ++lane) {
            const f32 w = influence.weights[lane];
            if (w <= 0.0f)
                continue;
            const Vector3f p =
                OwTransformPoint(palette[static_cast<usize>(influence.nodes[lane])], at);
            posed = {posed.x + p.x * w, posed.y + p.y * w, posed.z + p.z * w};
        }
        Grow(bounds, posed);
    }
    return bounds;
}

::whiteout::flakes::ModelBounds OwModelAdapter::GetFramingBounds(i32 sequence) {
    const OwAnimation* animation = Animation();
    if (!animation || sequence < 0 ||
        static_cast<usize>(sequence) >= animation->Sequences().size())
        return GetBounds();
    const std::vector<Matrix44f> palette = PaletteOf(sequence, 0);
    ::whiteout::flakes::ModelBounds bounds;
    for (usize g = 0; g < geosets_.size(); ++g)
        if (Shown(g))
            Grow(bounds, PosedBounds(g, palette));
    return bounds.valid ? bounds : GetBounds();
}

void OwModelAdapter::FindProps() {
    constexpr f32 kAtOrigin = 0.3f; // metres
    // The body's nodes and all that is above them.
    std::vector<u8> body(parents_.size(), 0), used(parents_.size(), 0);
    for (const Geoset& geoset : geosets_) {
        if (geoset.piece != 0)
            continue;
        const bool prop = SubmeshOf(geoset).prop();
        for (const u32 v : geoset.vertices) {
            const OwInfluence& influence = nodes_[0].influences[geoset.submesh][v];
            for (int lane = 0; lane < 4; ++lane)
                if (influence.weights[lane] > 0.0f)
                    (prop ? used : body)[static_cast<usize>(influence.nodes[lane])] = 1;
        }
    }
    if (std::find(body.begin(), body.end(), u8{1}) == body.end())
        return;
    for (usize n = body.size(); n-- > 1;)
        if (body[n])
            body[static_cast<usize>(parents_[n])] = 1;
    const auto length = [](const auto& v) {
        return std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    };
    for (usize n = 1; n < used.size(); ++n) {
        if (!used[n] || body[n] || used[static_cast<usize>(parents_[n])])
            continue;
        usize hook = n;
        while (!body[static_cast<usize>(parents_[hook])])
            hook = static_cast<usize>(parents_[hook]);
        if (length(worldBinds_[n].data[3]) > kAtOrigin)
            continue;
        props_.push_back({static_cast<i32>(n), static_cast<i32>(hook),
                          length(localBinds_[hook].data[3]) > kAtOrigin});
    }
}

void OwModelAdapter::FindIdleProps(std::span<const Matrix44f> world, std::vector<u8>& away) const {
    constexpr f32 kUnturned = 0.9994f; // 2 degrees
    constexpr f32 kUnmoved = 0.5f;     // the whole of it may have gone down with the hips
    constexpr f32 kUnplaced = 0.001f;
    // How far @p a is from @p b, or -1 when it is turned from it.
    const auto between = [&](const Matrix44f& a, const Matrix44f& b) {
        f32 off = 0.0f;
        for (int row = 0; row < 3; ++row) {
            const auto& p = a.data[row];
            const auto& q = b.data[row];
            const f32 dot = p[0] * q[0] + p[1] * q[1] + p[2] * q[2];
            const f32 size = std::sqrt((p[0] * p[0] + p[1] * p[1] + p[2] * p[2]) *
                                       (q[0] * q[0] + q[1] * q[1] + q[2] * q[2]));
            if (dot < kUnturned * size)
                return -1.0f;
            const f32 d = a.data[3][row] - b.data[3][row];
            off += d * d;
        }
        return std::sqrt(off);
    };
    for (const Prop& prop : props_) {
        const usize node = static_cast<usize>(prop.node), hook = static_cast<usize>(prop.hook);
        const f32 fromBind = between(world[node], worldBinds_[node]);
        bool idle = fromBind >= 0.0f && fromBind < kUnmoved;
        if (!idle && prop.hookIsAway) {
            const Matrix44f& holder = world[static_cast<usize>(parents_[hook])];
            const f32 fromRest = between(world[hook], localBinds_[hook] * holder);
            idle = fromRest >= 0.0f && fromRest < kUnplaced;
        }
        if (idle)
            away[node] = 1;
    }
}

void OwModelAdapter::PutAwayProps(std::span<const ClipRef> plays,
                                  std::vector<Matrix44f>& world) const {
    std::vector<u8> away(world.size(), 0);
    if (plays.size() < 2) {
        FindIdleProps(world, away);
    } else {
        // Between a clip that holds a prop and one that does not, the prop would
        // fly from the hand to the origin. It is there once both hold it.
        std::vector<ow::BoneTransform> pose;
        std::vector<Matrix44f> alone;
        for (const ClipRef& play : plays) {
            if (!Animation()->Pose(std::span(&play, 1), pose))
                continue;
            alone = localBinds_;
            for (usize b = 0; b < pose.size(); ++b)
                alone[1 + b] = OwLocalMatrix(pose[b]);
            for (usize n = 1; n < alone.size(); ++n)
                alone[n] = alone[n] * alone[static_cast<usize>(parents_[n])];
            FindIdleProps(alone, away);
        }
    }
    for (usize n = 1; n < world.size(); ++n) {
        away[n] = away[n] || away[static_cast<usize>(parents_[n])];
        if (away[n])
            Collapse(world[n]);
    }
}

std::vector<SequenceInfo> OwModelAdapter::GetSequences() const {
    if (Animation())
        return Animation()->SequenceTable();
    // Nothing to play still gives the actor a clock.
    SequenceInfo bind;
    bind.name = "Bind";
    bind.startMs = 0;
    bind.endMs = 1000;
    return {std::move(bind)};
}

TransitionPolicy OwModelAdapter::DefaultTransition() const {
    TransitionPolicy policy;
    if (Animation()) {
        // As a switch in the game's blend trees that has no time of its own: 5 frames
        // of 30 a second.
        policy.crossFade = true;
        policy.style = TransitionStyle::TwoSlot;
        policy.blendInMs = 167;
        policy.blendOutMs = 0;
    }
    return policy;
}

i32 OwModelAdapter::RestSequence() const {
    return Animation() ? Animation()->Rest() : -1;
}

FrameState OwModelAdapter::Evaluate(const PoseRequest& req) const {
    FrameState state;
    std::vector<Matrix44f>& world = state.boneWorldMatrices;
    world = localBinds_;
    std::vector<ow::BoneTransform> pose;
    std::vector<ClipRef> plays;
    bool played = false; // else it is at its bind, which has every prop
    std::vector<usize> unplaced; // pieces beside the body that no clip puts there
    for (usize p = 0; p < pieces_.size(); ++p) {
        const OwAnimation* animation = pieces_[p].animation.get();
        if (!animation) {
            if (pieces_[p].beside)
                unplaced.push_back(p);
            continue;
        }
        plays.assign(req.clips.begin(), req.clips.end());
        if (p > 0)
            for (ClipRef& play : plays)
                play = Animation()->PlayOf(pieces_[p].identifier, *animation, play);
        // Like a prop, it is there once both clips of a blend have it.
        if (pieces_[p].beside && std::any_of(plays.begin(), plays.end(), [](const ClipRef& play) {
                return play.sequence == OwAnimation::kAtRest;
            }))
            unplaced.push_back(p);
        if (!animation->Pose(plays, pose))
            continue;
        played = played || p == 0;
        for (usize b = 0; b < pose.size(); ++b)
            world[static_cast<usize>(nodes_[p].first) + b] = OwLocalMatrix(pose[b]);
        if (pieces_[p].model.ragdoll.hasPartial())
            for (const u32 bone : animation->HeldBones(plays.front())) {
                state.heldNodes.resize(world.size(), 0);
                state.heldNodes[static_cast<usize>(nodes_[p].first) + bone] = 1;
            }
    }
    // Parents come first.
    for (usize n = 1; n < world.size(); ++n)
        world[n] = world[n] * world[static_cast<usize>(parents_[n])];
    if (played && !props_.empty())
        PutAwayProps(req.clips, world);
    if (played)
        for (const usize p : unplaced) {
            // To one point, or what lies between two bones would still show.
            const usize first = static_cast<usize>(nodes_[p].first);
            Matrix44f point = world[first - 1];
            Collapse(point);
            std::fill_n(world.begin() + static_cast<std::ptrdiff_t>(first),
                        pieces_[p].model.skeleton.bones.size(), point);
        }
    for (usize p = 0; p < pieces_.size(); ++p) {
        const std::vector<ow::Bone>& bones = pieces_[p].model.skeleton.bones;
        const usize first = static_cast<usize>(nodes_[p].first);
        for (usize b = 0; b < bones.size(); ++b) {
            const ow::ClothHold& hold = bones[b].hold;
            Matrix44f carried{};
            bool held = false;
            for (usize lane = 0; lane < hold.bones.size(); ++lane) {
                if (hold.weights[lane] <= 0.0f)
                    continue;
                const usize holder = first + hold.bones[lane];
                carried += inverseBinds_[holder] * world[holder] * hold.weights[lane];
                held = true;
            }
            if (held)
                world[first + b] = worldBinds_[first + b] * carried;
        }
    }
    if (std::any_of(parts_.begin(), parts_.end(), [](const Part& part) { return !part.shown; }))
        for (usize g = 0; g < geosets_.size(); ++g)
            state.geosetHidden.push_back(Shown(g) ? 0 : 1);
    return state;
}

bool OwModelAdapter::HasCloth() const {
#if WDX_HAS_PHYSICS
    return std::any_of(pieces_.begin(), pieces_.end(), [](const OwPiece& piece) {
        const auto settings = std::span(piece.cloth).first(std::min(piece.cloth.size(), piece.model.cloths.size()));
        return std::any_of(settings.begin(), settings.end(), [](const auto& s) { return s.has_value(); });
    });
#else
    return false;
#endif
}

void OwModelAdapter::CreatePoseStages(renderer::animation::PoseStageList& out) const {
#if WDX_HAS_PHYSICS
    // What an entity that leaves its rig off, or no entity, says nothing of: as most heroes.
    constexpr f32 kInheritedMotion = 0.82f;
    std::vector<renderer::profiles::overwatch::OwRigSource> rigs;
    for (usize p = 0; p < pieces_.size(); ++p) {
        const OwPiece& piece = pieces_[p];
        const usize first = static_cast<usize>(nodes_[p].first);
        const bool says = piece.ragdoll.mode != ow::RagdollMode::None;
        rigs.push_back(
            {.ragdoll = &piece.model.ragdoll,
             .skeleton = &piece.model.skeleton,
             .binds = std::span(worldBinds_).subspan(first, piece.model.skeleton.bones.size()),
             .firstNode = nodes_[p].first,
             .inheritedMotion = says ? piece.ragdoll.inheritedMotion : kInheritedMotion,
             .settleSeconds = says ? piece.ragdoll.settleSeconds : 0.0f,
             .shownParts = [this, p] { return ShownPartsOf(p); }});
    }
    // Before the cloth, some of which hangs from what swings.
    if (auto stage = renderer::profiles::overwatch::CreateOwPhysicsStage(std::move(rigs)))
        out.push_back(std::move(stage));
    std::vector<renderer::physics::ClothPiece> cloths;
    for (usize p = 0; p < pieces_.size(); ++p) {
        const OwPiece& piece = pieces_[p];
        const std::span binds = std::span(worldBinds_)
                                    .subspan(static_cast<usize>(nodes_[p].first),
                                             piece.model.skeleton.bones.size());
        for (usize c = 0; c < piece.model.cloths.size() && c < piece.cloth.size(); ++c)
            if (piece.cloth[c])
                cloths.push_back(renderer::profiles::overwatch::OwBuildClothPiece(
                    piece.model.cloths[c], *piece.cloth[c], binds, nodes_[p].first));
    }
    if (auto stage = renderer::physics::CreateCookedClothStage(std::move(cloths)))
        out.push_back(std::move(stage));
#else
    (void)out;
#endif
}

} // namespace whiteout::flakes::io
