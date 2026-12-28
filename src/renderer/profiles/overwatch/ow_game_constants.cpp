#include "renderer/profiles/overwatch/ow_game_constants.h"

#include "io/ow/ow_graphs.h"
#include "io/ow/ow_material.h"
#include "io/ow/ow_space.h"

#include <whiteout/models/ow/material.h>
#include <whiteout/models/ow/shader.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <vector>

namespace whiteout::flakes::renderer::profiles::overwatch {

namespace ow = ::whiteout::models::ow;

namespace {

/// A program over the lit scene looks up what lies before it: over 0, the farther
/// goes, and 0 is as far as our depth says, which tests it already.
constexpr u32 kSceneDepthRow = 50;
/// Y and Z, the far and the near end of the fog's volume, which we leave empty.
constexpr u32 kFogEndsRow = 66;

/// The sun: toward it in the view, and in W how thick clouds are; its colour, and in W
/// how much of it haze shows.
constexpr u32 kToSunRow = 2;
constexpr u32 kSunRow = 4;
/// Of a sky's picture.
constexpr u32 kSkyBrightnessRow = 75;
/// Of what shines by itself, but for the materials that say it does not count for them.
constexpr u32 kOwnBrightnessRow = 5;

/// Into the game's view and back: its X is to the left, its Z away from the eye.
Matrix44f TurnView(Matrix44f m) {
    for (auto& row : m.data) {
        row[0] = -row[0];
        row[2] = -row[2];
    }
    return m;
}

/// @p m with what it yields in metres.
Matrix44f InMetres(Matrix44f m, f32 unitsPerMetre) {
    for (auto& row : m.data)
        for (i32 c = 0; c < 3; ++c)
            row[c] /= unitsPerMetre;
    return m;
}

template <usize N>
void Put(std::array<Vector4f, N>& rows, usize at, const Matrix44f& m) {
    for (usize r = 0; r < 4; ++r)
        rows[at + r] = {m.data[r][0], m.data[r][1], m.data[r][2], m.data[r][3]};
}

/// The renderer's world to the game's, in the renderer's units.
Matrix44f FromRenderer() {
    return io::OwBasisToRenderer().transpose();
}

} // namespace

OwGameBlocks OwGameMaterialBlocks(const ow::ShaderReflection& reads, const ow::MaterialData& data, bool ready) {
    OwGameBlocks out;
    if (ready)
        for (const ow::ConstantBlock& block : data.blocks)
            if (block.reg < out.size())
                out[block.reg] = block.bytes;
    for (const ow::ShaderReflection::Buffer& buffer : reads.buffers) {
        if (buffer.reg >= out.size() || buffer.reg == kOwGameObjectReg || buffer.reg == kOwGameCameraReg ||
            buffer.reg == kOwGameFrameReg)
            continue;
        std::vector<u8>& bytes = out[buffer.reg];
        for (const ow::ShaderReflection::Constant& c : buffer.constants) {
            if (bytes.size() < usize{c.offset} + c.size)
                bytes.resize(usize{c.offset} + c.size, 0);
            if (const std::vector<f32> set = io::OwConstantFor(data, reads, c.id); !set.empty())
                std::memcpy(bytes.data() + c.offset, set.data(),
                            std::min<usize>(c.size, set.size() * sizeof(f32)));
        }
    }
    return out;
}

std::vector<Vector4f> OwGameRuntimeRows(const ow::MaterialData& data) {
    std::vector<Vector4f> out;
    for (const ow::RuntimeValue& value : data.runtime) {
        if (out.size() <= value.index)
            out.resize(usize{value.index} + 1, Vector4f{0.0f, 0.0f, 0.0f, 0.0f});
        if (io::OwRestsAtOne(value.id))
            out[value.index] = {1.0f, 1.0f, 1.0f, 1.0f};
    }
    return out;
}

OwGameCamera BuildOwGameCamera(const OwGameView& v) {
    OwGameCamera out;
    // Over all by the units, so that the W of a place is its depth in metres.
    Matrix44f projection = v.projection;
    for (i32 c = 0; c < 4; ++c) {
        projection.data[0][c] = -projection.data[0][c];
        projection.data[2][c] = -projection.data[2][c];
        projection.data[3][c] /= v.unitsPerMetre;
    }
    Matrix44f view = TurnView(io::OwBasisToRenderer() * v.view);
    for (i32 c = 0; c < 3; ++c)
        view.data[3][c] /= v.unitsPerMetre;
    Put(out.rows, 0, projection);
    Put(out.rows, 4, view);
    Put(out.rows, 8, Matrix44f::inverse(view));
    out.rows[kSceneDepthRow].x = 1.0f;
    return out;
}

OwGameFrame BuildOwGameFrame(const OwGameView& v) {
    OwGameFrame out;
    out.rows[0].x = v.seconds;
    out.rows[kFogEndsRow].y = 1.0f;
    const Matrix44f view = TurnView(v.view);
    for (usize r = 0; r < 3; ++r)
        for (usize c = 0; c < 3; ++c)
            out.rows[kToSunRow].data[c] += v.toSun.data[r] * view.data[r][c];
    out.rows[kToSunRow].w = 1.0f;
    out.rows[kSunRow] = {v.sun.x, v.sun.y, v.sun.z, 1.0f};
    out.rows[kSkyBrightnessRow].x = 1.0f;
    out.rows[kOwnBrightnessRow].x = 1.0f;
    return out;
}

OwGameObject BuildOwGameObject(const OwGameView& v, const Matrix44f& world) {
    OwGameObject out;
    const Matrix44f toView = InMetres(TurnView(world * v.view), v.unitsPerMetre);
    const Matrix44f toWorld = InMetres(world * FromRenderer(), v.unitsPerMetre);
    Put(out.rows, 0, toView);
    const f32 scale = std::sqrt(toView.data[0][0] * toView.data[0][0] + toView.data[0][1] * toView.data[0][1] +
                                toView.data[0][2] * toView.data[0][2]);
    for (i32 r = 0; r < 3 && scale > 0.0f; ++r)
        out.rows[4 + r] = {toView.data[r][0] / scale, toView.data[r][1] / scale, toView.data[r][2] / scale, 0.0f};
    Put(out.rows, 8, toWorld);
    Put(out.rows, 16, Matrix44f::inverse(toWorld));
    out.rows[23].x = 1.0f; // How much there is of it, where it fades.
    return out;
}

std::array<Vector4f, 3> OwGameBone(const Matrix44f& bone) {
    std::array<Vector4f, 3> out;
    for (usize r = 0; r < 3; ++r)
        out[r] = {bone.data[r][0], bone.data[r][1], bone.data[r][2], bone.data[3][r]};
    return out;
}

} // namespace whiteout::flakes::renderer::profiles::overwatch
