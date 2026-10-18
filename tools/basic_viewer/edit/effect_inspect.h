#pragma once

// ============================================================================
// What the Effects lenses draw from the runtime's particles
// (EDIT_MODE_EFFECTS_DESIGN.md §6): device-free, so the tests hold it against
// the sim itself.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <deque>
#include <unordered_map>
#include <vector>

namespace whiteout::flakes::edit {

/// One particle's flight, back-projected from where it is now (§6.1): its
/// launch point and velocity. A Warcraft III birth takes a sub-step age at
/// the raw spawn point, so the back-projected birth lies up to one step's
/// travel beyond the true one.
struct Flightline {
    Vector3f birth{0, 0, 0};
    Vector3f launch{0, 0, 0};
};

/// From position @p p, velocity @p v and age @p age, under @p gravity along
/// −@p zG (the particles' own frame's up).
Flightline BackProject(const Vector3f& p, const Vector3f& v, f32 age, f32 gravity, const Vector3f& zG);

/// Where @p line is @p t seconds after its birth.
Vector3f FlightlineAt(const Flightline& line, f32 gravity, const Vector3f& zG, f32 t);

/// The Age lens's colour (§6.1): start, middle and end of a life on a
/// three-stop ramp unlike any kind's ink, @p middle the segment's middle time.
Vector4f AgeColour(f32 age, f32 lifespan, f32 middle);

/// The colour of a PopcornFX effect's layer @p layer: the Points lens draws in
/// it and the panel's layer list is its legend (§7.6).
Vector4f LayerColour(u32 layer);

/// The box every particle touched over a window of time: each frame's box,
/// kept while it is younger than the window.
class BoundsWindow {
public:
    void Add(f64 now, const Vector3f& lo, const Vector3f& hi);
    /// Frames older than @p span seconds go.
    void Trim(f64 now, f64 span);
    void Clear() {
        frames_.clear();
    }
    /// The union of what is kept; false when nothing is.
    bool Union(Vector3f& lo, Vector3f& hi) const;

private:
    struct Frame {
        f64 time;
        Vector3f lo;
        Vector3f hi;
    };
    std::deque<Frame> frames_;
};

/// The Paths lens's memory for a StarCraft II system off the closed form
/// (EDIT_MODE_SC2_EFFECTS_PLAN.md X1): where each particle has been seen
/// while the lens is on, by the key the inspection gives it. A read is
/// `Begin`, a `See` per live particle, `End`; a particle a read missed has
/// died and goes.
class SeenPaths {
public:
    /// The points a track keeps, its oldest dropped first.
    static constexpr usize kMaxPoints = 600;

    void Begin();
    void See(u64 key, const Vector3f& at);
    void End();
    void Clear() {
        tracks_.clear();
    }
    /// Where the particle @p key has been, oldest first; null for none seen.
    const std::vector<Vector3f>* Of(u64 key) const;

private:
    struct Track {
        std::vector<Vector3f> points;
        bool seen = false;
    };
    std::unordered_map<u64, Track> tracks_;
};

} // namespace whiteout::flakes::edit
