#pragma once

// ============================================================================
// Diablo IV cloth: `dmCloth` itself, which is what `snowball::Cloth`
// re-implements, so nothing here is a translation. A sub-object's cooked block
// (`ptClothData`) is the asset `DmCloth_Create` takes, field for field, and
// the Cloth SNO its look names is the parameter block
// (`ClothHost_ParamsFromDef`). What this file adds is the host,
// `ClothHost_Update` (3.3.0 0x140DC0D30): the bones in, the gust that blows
// the cloth's own wind, one step a frame on a clamped dt, the settle before
// the first one, and the readback that poses the cloth bones
// (D4_PHYSICS_PLAN.md §4).
//
// The viewer has no world: the cloth runs in model space, with no world
// wind, no nearby objects and no ground, as the SC2 stage does.
// Compiled only under WDX_ENABLE_PHYSICS.
// ============================================================================

#include "whiteout/flakes/pose_stage.h"

#include "snowball/cloth.h"

#include <memory>
#include <span>
#include <utility>
#include <vector>

namespace whiteout::sno::d4 {
struct Appearance;
struct Cloth;
struct ClothData;
struct CollisionCapsule;
} // namespace whiteout::sno::d4

namespace whiteout::flakes::renderer::profiles::diablo4 {

/// @brief One cloth a sub-object carries, ready for `snowball::Cloth::Create`.
struct D4ClothPiece {
    ::snowball::ClothAsset asset;
    ::snowball::ClothParams params;
    /// Per bone of the cloth's appearance: the model-space bind it is created
    /// on (`BoneStructure.transform`), and the node it is.
    std::vector<::snowball::ClothSqt> bind;
    std::vector<i32> nodes;
    f32 capsuleFriction = 0.0f;
    f32 planeFriction = 0.0f;
    f32 planePush = 0.0f;
    /// The settle's steps, run in place of the first step.
    i32 relaxSteps = 0;
    bool perParticleBlend = false;
    /// The gust: the def's wind vector and its amplitude and frequency ranges.
    ::snowball::Vec4 selfWind{};
    f32 amplitudeMin = 0.75f, amplitudeMax = 1.25f;
    f32 frequencyMin = 0.5f, frequencyMax = 1.5f;
};

/// @brief Cook @p data, tuned by @p def, on @p app's skeleton, whose bone b is
///        node @p nodes[b]. With the def's flag 4, @p globalCapsules (the base
///        appearance's `ptGlobalComponentClothCapsules`) are added as the
///        game's `ClothHost_BuildAsset` adds them.
D4ClothPiece D4BuildClothPiece(const sno::d4::Appearance& app, const sno::d4::ClothData& data,
                               const sno::d4::Cloth& def,
                               std::span<const std::pair<sno::d4::CollisionCapsule, u32>> globalCapsules,
                               std::vector<i32> nodes);

/// @brief The per-frame host over every piece; null with none. Claims
///        nothing: the cloth bones it poses are ones no clip samples.
std::unique_ptr<animation::IPoseStage> CreateD4ClothStage(std::vector<D4ClothPiece> pieces);

} // namespace whiteout::flakes::renderer::profiles::diablo4
