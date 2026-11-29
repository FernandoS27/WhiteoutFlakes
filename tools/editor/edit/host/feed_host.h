#pragma once

// The pose feed's side of EditService (feed_host.cpp): the stages it runs, the test
// ground, and the cloths' geosets it poses.

#include "export/pose_stage_physics.h"
#include "edit/session_key.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/anim/stages.h>
#include <whiteout/models/wem/geometry/mesh.h>

#include <memory>
#include <vector>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;

struct FeedHost {
    /// The test ground as last installed in the render settings, so a frame
    /// that keeps it installs nothing (S7.4).
    bool groundInstalled = false;
    f32 groundHeight = 0.0f;
    f32 groundTilt = 0.0f;
    /// The pose feed's physics (WEM_ANIMATION_RUNTIME_DESIGN.md §5.2): one
    /// runner for the session, clip and edit generation it was made for, so
    /// every edit, undo and clip change starts it again.
    std::unique_ptr<::whiteout::models::wem::StageRunner> stages;
    u64 stagesSession = 0;
    u32 stagesGeneration = ~0u;
    u32 stagesClip = ~0u;
    /// What the host lends the stages: Snowball for a ragdoll.
    std::unique_ptr<StagePhysics> physics;
    ::whiteout::models::wem::StageHooks stageHooks;
    /// The geosets the cloths' faces draw, posed: what the actor's host
    /// deforms point into until the next frame.
    struct ClothGeoset {
        i32 geoset = -1;
        std::vector<Vector3f> positions;
        std::vector<Vector3f> normals;
    };
    std::vector<ClothGeoset> clothDraw;
    /// Per geoset of a cloth's faces, its vertices' WEM vertices and the
    /// corners their normals come from, as the edit actor was built.
    struct ClothMap {
        u32 mesh = 0;
        i32 geoset = -1;
        std::vector<u32> vertices;
        std::vector<wem::geom::HalfedgeId> corners;
    };
    edit::Keyed<std::vector<ClothMap>> clothMaps;
};

} // namespace whiteout::flakes
