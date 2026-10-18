// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

#pragma once

// ============================================================================
// The cloth host (EDIT_MODE_PHYSICS_CLOTH_DESIGN.md §9): a document's cloths
// run on Snowball's cloth, the solver StarCraft II's export plays, built from
// the WEM records themselves. Each cage becomes a cooked mesh -- its vertices
// the particles, pinned ones first; its own skin the anchors; the colliders on
// their nodes -- and is stepped the way `sc2_cloth.cpp` steps a `PHCL`: created
// at rest, warmed up fifty steps of 0.017 s with the first a teleport, then
// substepped at no more than 1/240 s with the bones walked from the last call's
// pose to this one. The drawn faces are skinned through the particles' frames,
// StarCraft II's own formula: the rest position taken off, the live frame put
// on, weighed by the bind lanes.
//
// Lengths are the document's: gravity, the attachment offsets and the wind are
// scaled from StarCraft II's metres by the game's own gravity.
//
// Engine-free above Snowball and UI-free. The layout never depends on
// WDX_HAS_SNOWBALL: without it the host builds nothing.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/physics/bake.h>

#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;

/// What the world does to the cloths over one call.
struct ClothWorld {
    /// The floor's height, as the Test's grid; none lets the cloth fall
    /// through. A StarCraft document's cloth meets none, as in the game.
    std::optional<f32> floor;
    /// The air's velocity, document units a second, which `windScale` weighs.
    Vector3f wind{0, 0, 0};
    /// Kicks this call: outward from @ref centre within @ref radius, by
    /// @ref strength (document units a second), which `explosionScale` weighs.
    struct Blast {
        Vector3f centre{0, 0, 0};
        f32 radius = 0.0f;
        f32 strength = 0.0f;
    };
    std::vector<Blast> blasts;
};

/// The air a wind of @p strength g blows a cloth with, @p time seconds into
/// it: along @p headingDegrees about +Z from +X and @p riseDegrees up, gusting
/// by @p gusts of it at @p gustSpeed waves a second, at five times its push
/// (@p oneG a g, the document's units) so the Test's 0.3 g moves a Medium cape
/// as visibly as it moves a ragdoll. The Test's and a bake's.
Vector3f ClothWindAt(f32 strength, f32 headingDegrees, f32 riseDegrees, f32 gusts, f32 gustSpeed, f32 time,
                     f32 oneG);

/// One cloth's state after a call.
struct ClothState {
    u32 cloth = 0; ///< The record's id.
    u32 mesh = 0;  ///< Its cage's mesh.
    /// Per particle: its cage vertex, its rest position and its frame now,
    /// model space (three basis rows and the origin: rest onto live).
    std::vector<u32> vertex;
    std::vector<Vector3f> rest;
    std::vector<Matrix44f> frames;
};

class ClothHost {
public:
    ClothHost();
    ~ClothHost();
    ClothHost(const ClothHost&) = delete;
    ClothHost& operator=(const ClothHost&) = delete;

    /// Every cloth of @p model cooked from its records; none is created until
    /// the first `Step`. False when there is none to run.
    bool Build(const wem::Document& document, u32 model);
    bool Empty() const;
    /// Every cloth forgotten.
    void Clear();

    /// The cloths carried to @p frames (every node's model-space frame) over
    /// @p dt. The first call creates them on the rest pose and warms them up
    /// on @p frames. With @p exact, one step of @p dt; else substeps of at most
    /// 1/240 s.
    void Step(std::span<const Matrix44f> frames, f32 dt, const ClothWorld& world, bool exact = false);

    /// Each cloth, after the last call.
    std::span<const ClothState> States() const;

    /// Each cloth where @p run recorded it at @p step (§9.5), for Simulate to
    /// draw: no step taken. False when the run recorded none.
    bool Load(const wem::BakeRun& run, u32 step);

    /// The drawn faces of every cloth whose @p active byte is set (per state,
    /// all when empty), skinned through its particles: per mesh, the moved
    /// vertices' positions and normals' rotations, model space. A vertex no
    /// lane binds is left out.
    struct Skinned {
        u32 mesh = 0;
        std::vector<u32> vertices;
        std::vector<Vector3f> positions;
        std::vector<Matrix44f> rotations;
    };
    std::vector<Skinned> Skin(const wem::Document& document, u32 model, std::span<const u8> active = {}) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace whiteout::flakes
