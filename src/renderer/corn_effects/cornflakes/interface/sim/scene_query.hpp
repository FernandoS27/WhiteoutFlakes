#pragma once

// Local fix (CORN_SC2_BUGS_HANDOFF.md B3): what `scene.intersect` asks the
// host. A ray in sim units from `origin` along `dir`; the host answers the
// surface normal and the distance along the ray in lengths of `dir`. As in the
// game, a hit counts only short of `length` (`scene.intersect`'s CPU binding),
// so a length-0 ray never hits, and the terrain is traced one length of `dir`
// out (`CWorldFrameWar3::ParticleRaycast`).

#include <cornflakes/interface/core/types.hpp>

#include <array>

namespace whiteout::cornflakes {

class ISceneQuery {
public:
    ISceneQuery() = default;
    virtual ~ISceneQuery() = default;
    ISceneQuery(const ISceneQuery&) = delete;
    ISceneQuery& operator=(const ISceneQuery&) = delete;

    /// True with @p normal and @p t set on a hit within the ray.
    virtual bool intersect(const std::array<f32, 3>& origin, const std::array<f32, 3>& dir, f32 length, u32 filter,
                           std::array<f32, 3>& normal, f32& t) const = 0;
};

/// The ground as one horizontal plane at height `z`, facing up.
class PlaneSceneQuery final : public ISceneQuery {
public:
    explicit PlaneSceneQuery(f32 z = 0.0F) : z_(z) {}

    bool intersect(const std::array<f32, 3>& origin, const std::array<f32, 3>& dir, f32 length, u32,
                   std::array<f32, 3>& normal, f32& t) const override {
        if (dir[2] == 0.0F)
            return false;
        const f32 hit = (z_ - origin[2]) / dir[2];
        if (!(hit >= 0.0F) || hit > 1.0F || !(hit < length))
            return false;
        normal = {0.0F, 0.0F, 1.0F};
        t = hit;
        return true;
    }

private:
    f32 z_;
};

}
