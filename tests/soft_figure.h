#pragma once

// The figure the Soft Body tests share: a tube on a chain of three bones and a
// rigid box beside it.

#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/geometry/builder.h>
#include <whiteout/models/wem/physics/soft_region.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace soft_fixture {

namespace wem = ::whiteout::models::wem;
using ::whiteout::f32;
using ::whiteout::u32;
using ::whiteout::Vector3f;

/// A tube along +Z, six long and one in radius, on bones "b0", "b1" and "b2"
/// two apart, each point blended between the two nearest (mesh "tube",
/// material "skin"); a unit box beside it, rigid on the middle bone (mesh
/// "box", material "armour"). Two clips, "Stand" and "Walk", a second each,
/// that turn the upper bones.
inline wem::Document Figure() {
    namespace geom = wem::geom;
    wem::Document document;
    document.declare(wem::ProfileId::Wc3Reforged);
    document.defaultProfile = wem::ProfileId::Wc3Reforged;
    wem::Model& model = document.models.emplace_back();
    model.materialSlots = {"skin", "armour"};
    for (u32 b = 0; b < 3; ++b) {
        wem::Node bone;
        bone.name = "b" + std::to_string(b);
        bone.kind = wem::NodeKind::Bone;
        bone.resetPayloadForKind();
        bone.parent = b == 0 ? wem::kInvalidNode : b - 1;
        bone.pivot = Vector3f{0, 0, 2.0f * static_cast<f32>(b)};
        bone.local.translation = b == 0 ? bone.pivot : Vector3f{0, 0, 2.0f};
        model.nodes.add(std::move(bone));
    }
    geom::MeshBuilder tube;
    wem::MeshSection skin;
    skin.name = "tube";
    skin.materialSlot = 0;
    tube.addSection(std::move(skin));
    const u32 rings = 19, segments = 12;
    std::vector<std::vector<geom::VertexId>> ring(rings);
    const auto bind = [&](geom::VertexId vertex, f32 z) {
        const u32 low = std::min<u32>(static_cast<u32>(z / 2.0f), 1);
        const f32 t = std::clamp(z / 2.0f - static_cast<f32>(low), 0.0f, 1.0f);
        if (t < 1.0f)
            tube.addInfluence(vertex, low, 1.0f - t);
        if (t > 0.0f)
            tube.addInfluence(vertex, low + 1, t);
    };
    for (u32 r = 0; r < rings; ++r) {
        const f32 z = 6.0f * static_cast<f32>(r) / static_cast<f32>(rings - 1);
        for (u32 s = 0; s < segments; ++s) {
            const f32 angle = 6.2831853f * static_cast<f32>(s) / static_cast<f32>(segments);
            ring[r].push_back(tube.addVertex(Vector3f{std::cos(angle), std::sin(angle), z}));
            bind(ring[r].back(), z);
        }
    }
    for (u32 s = 0; s < segments; ++s) {
        const u32 n = (s + 1) % segments;
        for (u32 r = 0; r + 1 < rings; ++r) {
            tube.addTriangle(ring[r][s], ring[r][n], ring[r + 1][n]);
            tube.addTriangle(ring[r][s], ring[r + 1][n], ring[r + 1][s]);
        }
    }
    model.meshes.push_back(tube.build().mesh);
    model.meshes.back().name = "tube";

    geom::MeshBuilder box;
    wem::MeshSection armour;
    armour.name = "box";
    armour.materialSlot = 1;
    box.addSection(std::move(armour));
    std::vector<geom::VertexId> corners;
    for (u32 c = 0; c < 8; ++c) {
        corners.push_back(box.addVertex(Vector3f{3.0f + ((c & 1) ? 1.0f : 0.0f), (c & 2) ? 1.0f : 0.0f,
                                                 2.0f + ((c & 4) ? 1.0f : 0.0f)}));
        box.addInfluence(corners.back(), 1, 1.0f);
    }
    static const u32 kFaces[12][3] = {{0, 2, 3}, {0, 3, 1}, {4, 5, 7}, {4, 7, 6}, {0, 1, 5}, {0, 5, 4},
                                      {2, 6, 7}, {2, 7, 3}, {0, 4, 6}, {0, 6, 2}, {1, 3, 7}, {1, 7, 5}};
    for (const auto& face : kFaces)
        box.addTriangle(corners[face[0]], corners[face[1]], corners[face[2]]);
    model.meshes.push_back(box.build().mesh);
    model.meshes.back().name = "box";

    // The upper bones turn in both clips.
    u32 channels[2] = {0, 0};
    for (u32 b = 1; b < 3; ++b) {
        wem::AnimChannel channel;
        channel.id = model.animChannels.nextFreeId();
        channel.target.kind = wem::TrackTarget::Kind::Node;
        channel.target.node = b;
        channel.target.channel = wem::Channel::Rotation;
        channel.valueType = geom::AttrType::Quat;
        channels[b - 1] = model.animChannels.add(channel);
    }
    for (const char* name : {"Stand", "Walk"}) {
        wem::Clip clip;
        clip.name = name;
        clip.model = 0;
        clip.duration = 1.0f;
        clip.looping = true;
        clip.containers.emplace_back();
        for (u32 b = 0; b < 2; ++b) {
            wem::SubTrack track;
            track.channel = channels[b];
            track.interp = wem::Interpolation::Linear;
            track.times = {0.0f, 0.5f, 1.0f};
            for (const f32 angle : {0.0f, b == 0 ? 0.5f : -0.4f, 0.0f}) {
                const ::whiteout::Quaternion q =
                    ::whiteout::Quaternion::from_axis_angle(b == 0 ? Vector3f{1, 0, 0} : Vector3f{0, 1, 0}, angle);
                const ::whiteout::u8* at = reinterpret_cast<const ::whiteout::u8*>(&q);
                track.values.insert(track.values.end(), at, at + sizeof q);
            }
            clip.containers.front().subTracks.push_back(std::move(track));
        }
        document.clips.push_back(std::move(clip));
    }
    return document;
}

/// The tube's points above z = 1.
inline std::vector<wem::SoftMeshPoints> Upper(const wem::Model& model) {
    wem::SoftMeshPoints part;
    part.mesh = 0;
    const auto positions =
        model.meshes[0].attributes.get<Vector3f>(wem::geom::names::kPosition, wem::geom::Domain::Vertex);
    for (u32 v = 0; v < positions.size(); ++v)
        if (positions[v].z >= 1.0f - 1e-4f)
            part.vertices.push_back(v);
    return {part};
}

} // namespace soft_fixture
