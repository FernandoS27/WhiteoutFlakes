#pragma once

// ============================================================================
// Models built in code for the Workshop's scene tests (scene_tools_test,
// merge_plan_test): an `.mdx` model assembled from tracks, nodes and geosets,
// read in and written out as the app does, and the sampler's skinned points.
// ============================================================================

#include "edit/anim_sample.h"

#include <whiteout/models/mdx/structures.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/rigging/detect.h>
#include <whiteout/models/wem/scene_ops.h>
#include <whiteout/models/wem/writer.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;

namespace scene_fixtures {

template <class T>
mdx::Track<T> MakeTrack(std::vector<u32> times, std::vector<T> keys, u32 global = 0xFFFFFFFFu) {
    mdx::Track<T> track;
    track.isUsed = true;
    track.interpolationType = mdx::InterpolationType::Linear;
    track.keyCount = times.size();
    track.timestamps = std::move(times);
    track.keys_data = std::move(keys);
    track.globalSequenceId = global;
    return track;
}

inline mdx::Node MakeNode(const std::string& name, u32 id, u32 parent) {
    mdx::Node node;
    node.name = name;
    node.objectId = id;
    node.parentId = parent;
    return node;
}

/// One geoset of @p positions, each bound to the bone of @p bones (object ids)
/// at the same index, fanned into triangles.
inline mdx::Geoset Geoset(const std::string& name, const std::vector<Vector3f>& positions, const std::vector<u32>& bones,
                   u32 material) {
    mdx::Geoset geoset;
    geoset.lodName = name;
    geoset.vertexPositions = positions;
    std::vector<Vector2f> uv;
    for (usize v = 0; v < positions.size(); ++v) {
        geoset.vertexNormals.push_back(Vector3f{0, 0.6f, 0.8f});
        uv.push_back(Vector2f{static_cast<f32>(v) * 0.1f, 0.5f});
    }
    geoset.textureCoordinateSets.push_back(uv);
    for (u16 v = 1; v + 1 < positions.size(); ++v)
        geoset.faces.insert(geoset.faces.end(), {0, v, static_cast<u16>(v + 1)});
    std::vector<u32> distinct = bones;
    std::sort(distinct.begin(), distinct.end());
    distinct.erase(std::unique(distinct.begin(), distinct.end()), distinct.end());
    for (const u32 bone : distinct) {
        geoset.matrixGroups.push_back(1);
        geoset.matrixIndices.push_back(bone);
    }
    for (const u32 bone : bones)
        geoset.vertexGroups.push_back(static_cast<u8>(std::find(distinct.begin(), distinct.end(), bone) - distinct.begin()));
    geoset.materialId = material;
    return geoset;
}

inline void Texture(mdx::Model& model, const std::string& file) {
    mdx::Texture texture;
    texture.fileName = file;
    model.textures.push_back(texture);
    mdx::Material material;
    mdx::Layer layer;
    layer.filterMode = mdx::Layer::FilterMode::None;
    layer.textureId = static_cast<u32>(model.textures.size() - 1);
    layer.textureAnimationId = 0xFFFFFFFF;
    material.layers.push_back(layer);
    model.materials.push_back(material);
}

inline wem::Document Import(const mdx::Model& model) {
    wem::MdxConverter converter;
    wem::Result<wem::Document> result = converter.fromMdx(model);
    REQUIRE(result.ok());
    wem::Document document = std::move(*result.value);
    for (wem::Model& m : document.models)
        wem::EnsureRig(m);
    return document;
}

inline mdx::Model Export(const wem::Document& document) {
    wem::MdxConverter converter;
    wem::Result<mdx::Model> result = converter.toMdx(document, document.defaultProfile);
    REQUIRE(result.ok());
    return std::move(*result.value);
}

inline std::vector<u8> Bytes(const wem::Document& document) {
    wem::Writer writer;
    return writer.write(document);
}

inline u32 NodeNamed(const wem::Model& model, const std::string& name) {
    for (u32 n = 0; n < model.nodes.size(); ++n)
        if (model.nodes.nodes[n].name == name)
            return n;
    FAIL("no node named " << name);
    return wem::kInvalidNode;
}

inline u32 ClipNamed(const wem::Document& document, const std::string& name) {
    for (u32 c = 0; c < document.clips.size(); ++c)
        if (document.clips[c].name == name)
            return c;
    FAIL("no clip named " << name);
    return wem::kInvalidIndex;
}

/// Every vertex of every mesh, skinned by the sampler at @p when.
inline std::vector<Vector3f> Skinned(const wem::Document& document, const edit::PoseTime& when) {
    const std::vector<Matrix44f> skin = edit::PoseAt(document, 0, when);
    std::vector<Vector3f> out;
    for (const wem::Mesh& mesh : document.models[0].meshes) {
        const std::span<const Vector3f> positions =
            mesh.attributes.get<const Vector3f>(wem::geom::names::kPosition, wem::geom::Domain::Vertex);
        const std::vector<u32> owners = wem::VertexOwners(mesh);
        for (u32 v = 0; v < positions.size(); ++v) {
            Vector3f sum{0, 0, 0};
            f32 total = 0.0f;
            if (!mesh.skin.empty() && v < mesh.skin.vertexCount() && !mesh.skin.forVertex(v).empty()) {
                for (const wem::geom::Influence& influence : mesh.skin.forVertex(v)) {
                    sum = sum + transform_point(positions[v], skin[influence.bone]) * influence.weight;
                    total += influence.weight;
                }
                out.push_back(sum * (1.0f / total));
            } else {
                out.push_back(owners[v] < skin.size() ? transform_point(positions[v], skin[owners[v]]) : positions[v]);
            }
        }
    }
    return out;
}

inline bool Near(const Vector3f& a, const Vector3f& b, f32 tolerance) {
    return std::abs(a.x - b.x) <= tolerance && std::abs(a.y - b.y) <= tolerance && std::abs(a.z - b.z) <= tolerance;
}

} // namespace scene_fixtures
