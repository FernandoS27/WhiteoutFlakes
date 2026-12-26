#pragma once

// ============================================================================
// The force fields (`FOR_`) that push a StarCraft II emitter's particles, as
// its effect is told of them (SC2_CORN_EXPORT_DESIGN.md §5.7).
//
// An effect knows its own node alone, so a field reaches it as values: the
// field's origin and axes in that node's frame, its strength and its size.
// What of them stands still is a constant in the code; what moves takes a lane
// or the clock, as the properties of the emitter do.
// ============================================================================

#include "sc2_corn_lanes.h"

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/anim/pose.h>
#include <whiteout/models/wem/document.h>

#include <array>
#include <map>
#include <memory>
#include <vector>

namespace whiteout::flakes {

/// What a field is, and which made properties tell the rest.
struct Sc2CornField {
    /// `renderer::sc2::ForceKind` and `ForceVolume`.
    u32 kind = 0;
    u32 volume = 0;
    bool falloff = false;
    bool heightGradient = false;
    bool unbounded = false;
    /// Its number in the plan, the emitter's children's counted in.
    u32 slot = 0;
};

/// The values of a field: three floats each up to its axes, then one each.
inline constexpr u32 kSc2FieldOrigin = 0;
inline constexpr u32 kSc2FieldAxisX = 1;
inline constexpr u32 kSc2FieldAxisY = 2;
inline constexpr u32 kSc2FieldAxisZ = 3;
inline constexpr u32 kSc2FieldStrength = 4;
inline constexpr u32 kSc2FieldWidth = 5;
inline constexpr u32 kSc2FieldHeight = 6;
inline constexpr u32 kSc2FieldLength = 7;
inline constexpr u32 kSc2FieldValues = 8;

/// The made property of value @p value of @p field.
constexpr Sc2CornProperty Sc2CornFieldValue(const Sc2CornField& field, u32 value) {
    return Sc2CornMadeProperty(kSc2CornFieldMade + field.slot * kSc2FieldValues + value);
}

/// One node of the source against another, or against the model where there is
/// no other: `M = node · inverse(against)`, in StarCraft II's units, at a time
/// of a staged clip.
class Sc2NodeFrames {
public:
    /// @p sourceOf is the source's clip of each staged one; @p own turns what
    /// is asked for in the node's frame.
    Sc2NodeFrames(const ::whiteout::models::wem::Document& source, u32 model, u32 against, u32 node,
                  const std::vector<u32>& sourceOf, const Matrix44f& own = Matrix44f::identity());
    Sc2NodeFrames(const Sc2NodeFrames&) = delete;
    Sc2NodeFrames& operator=(const Sc2NodeFrames&) = delete;

    /// Its three axes and its origin.
    std::array<Vector3f, 4> RowsAt(u32 stagedClip, f32 t);
    /// The clip's own key times, and 30 Hz between them.
    void Times(u32 stagedClip, std::vector<f32>& times);

    /// What the rows are at rest, and which of them move over the sequences of
    /// @p staged.
    struct Motion {
        std::array<Vector3f, 4> rows{Vector3f{1, 0, 0}, Vector3f{0, 1, 0}, Vector3f{0, 0, 1}, Vector3f{0, 0, 0}};
        std::array<bool, 4> moves{};
    };
    Motion Over(const ::whiteout::models::wem::Document& staged);

private:
    const ::whiteout::models::wem::ClipPose* Pose(u32 stagedClip);

    const ::whiteout::models::wem::Document& source_;
    u32 model_;
    u32 against_;
    u32 node_;
    const std::vector<u32>& sourceOf_;
    Matrix44f own_;
    std::map<u32, std::unique_ptr<::whiteout::models::wem::ClipPose>> poses_;
};

/// The fields one emitter feels, and what an effect needs to know of them.
class Sc2FieldPlanner {
public:
    Sc2FieldPlanner(const ::whiteout::models::wem::Document& source, const ::whiteout::models::wem::Document& staged,
                    u32 model, const std::vector<u32>& sourceOf)
        : source_(source), staged_(staged), model_(model), sourceOf_(sourceOf) {}

    /// The fields of the source's model that push an emitter of the channels
    /// @p forces and @p fallback (`Sc2ParticleEmitterConfig`), in the order the
    /// game takes them, for an effect that rides source node @p rider, or that
    /// stands in the model with the model's origin at @p origin. Their values
    /// join @p made. This planner outlives the plan made of them.
    std::vector<Sc2CornField> Plan(u32 forces, u32 fallback, u32 rider, const Vector3f& origin,
                                   std::vector<Sc2CornMadeSource>& made);

private:
    const ::whiteout::models::wem::Document& source_;
    const ::whiteout::models::wem::Document& staged_;
    u32 model_;
    const std::vector<u32>& sourceOf_;
    u32 slots_ = 0;
    std::vector<std::unique_ptr<Sc2NodeFrames>> frames_;
};

} // namespace whiteout::flakes
