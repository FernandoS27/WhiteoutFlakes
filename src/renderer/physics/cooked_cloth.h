#pragma once

// ============================================================================
// Cloth cooked for Domino (`dmCloth`), which is what `snowball::Cloth`
// re-implements: Diablo IV's and Overwatch's, whose files hold the asset
// `DmCloth_Create` takes. This file is the host, after Diablo IV's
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
#include <optional>
#include <vector>

namespace whiteout::flakes::renderer::physics {

/// @brief One cloth, ready for `snowball::Cloth::Create`.
struct ClothPiece {
    ::snowball::ClothAsset asset;
    ::snowball::ClothParams params;
    /// Per bone of the cloth's model: the model-space bind it is created on, and
    /// the node it is.
    std::vector<::snowball::ClothSqt> bind;
    std::vector<i32> nodes;
    /// In place of what the asset's own capsules and planes say.
    struct Contact {
        f32 capsuleFriction = 0.0f;
        f32 planeFriction = 0.0f;
        f32 planePush = 0.0f;
    };
    std::optional<Contact> contact;
    /// The settle's steps, run in place of the first step.
    i32 relaxSteps = 0;
    std::optional<f32> relaxDrag; ///< In place of the parameters' while it settles.
    bool perParticleBlend = false;
    /// The gust: the cloth's own wind and its amplitude and frequency ranges. An
    /// amplitude of 0 is a steady wind.
    ::snowball::Vec4 selfWind{};
    f32 amplitudeMin = 0.75f, amplitudeMax = 1.25f;
    f32 frequencyMin = 0.5f, frequencyMax = 1.5f;
};

/// @brief A bone as the host hands it the solver: its rotation, its position,
///        and its largest axis scale on every lane.
::snowball::ClothSqt ClothBone(const Matrix44f& world);

/// @brief The per-frame host over every piece; null with none. Claims
///        nothing: the cloth bones it poses are ones no clip samples.
std::unique_ptr<animation::IPoseStage> CreateCookedClothStage(std::vector<ClothPiece> pieces);

} // namespace whiteout::flakes::renderer::physics
