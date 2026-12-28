#pragma once

// What the game's own programs for a material (io/ow/ow_game_program.h) read
// besides its textures, as their registers hold it: the material's constants by
// name, the camera, the object, the bones, and the values the running game sets
// (specs/OVERWATCH_MATERIAL_PLAN.md M6). Free of the device.
//
// The game's space is metres, Y up, facing +Z; its view has X to the left and Z
// away from the eye. The vertices stay in the renderer's axes, which its programs
// never notice: they read a place of an object only through the object's matrix.

#include "whiteout/flakes/types.h"

#include <array>
#include <span>
#include <vector>

namespace whiteout::models::ow {
struct MaterialData;
struct ShaderReflection;
}

namespace whiteout::flakes::renderer::profiles::overwatch {

/// The registers of what is not the material's.
inline constexpr u32 kOwGameObjectReg = 7;
inline constexpr u32 kOwGameCameraReg = 9;
inline constexpr u32 kOwGameFrameReg = 10;
inline constexpr u32 kOwGameBonesReg = 37;   ///< A buffer.
inline constexpr u32 kOwGameRuntimeReg = 14; ///< A buffer.

inline constexpr u32 kOwGameConstantRegs = 14;

/// Constant buffers by register, as bytes; an empty one reads zeros.
using OwGameBlocks = std::array<std::vector<u8>, kOwGameConstantRegs>;

/// @brief What a program that reads @p reads finds of @p data. With @p ready the
///        buffers the material brings whole too, which are the pixel program's.
OwGameBlocks OwGameMaterialBlocks(const models::ow::ShaderReflection& reads, const models::ow::MaterialData& data,
                                  bool ready);

/// @brief The rows of @ref kOwGameRuntimeReg for a material, each value at rest:
///        what the game leaves it at on a thing nothing happens to.
std::vector<Vector4f> OwGameRuntimeRows(const models::ow::MaterialData& data);

struct OwGameView {
    Matrix44f view;       ///< The renderer's, looking down -Z,
    Matrix44f projection; ///< and its projection.
    f32 unitsPerMetre = 1.0f;
    f32 seconds = 0.0f;
    Vector3f toSun{0.0f, 0.0f, 1.0f}; ///< In the renderer's world.
    Vector3f sun{1.0f, 1.0f, 1.0f};
};

struct alignas(16) OwGameCamera {
    std::array<Vector4f, 64> rows{};
};
struct alignas(16) OwGameFrame {
    std::array<Vector4f, 96> rows{};
};
struct alignas(16) OwGameObject {
    std::array<Vector4f, 32> rows{};
};

OwGameCamera BuildOwGameCamera(const OwGameView& view);
OwGameFrame BuildOwGameFrame(const OwGameView& view);
/// @p world takes the vertices, in metres and the renderer's axes, to its world.
OwGameObject BuildOwGameObject(const OwGameView& view, const Matrix44f& world);

/// @brief @p bone's three rows of @ref kOwGameBonesReg.
std::array<Vector4f, 3> OwGameBone(const Matrix44f& bone);

} // namespace whiteout::flakes::renderer::profiles::overwatch
