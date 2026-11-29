#pragma once

// ============================================================================
// A light control rig over animations that already exist
// (EDIT_MODE_ANIMATION_NEXT_PLAN.md K3): a limb stage's goal fitted to what a
// clip shows, so putting IK on a limb moves nothing; baked back to plain
// rotation keys; snapped and switched at one time. Device-free; each verb one
// journal entry.
// ============================================================================

#include "edit/anim_entries.h"
#include "edit/pose_stage_edits.h"

#include <span>
#include <vector>

namespace whiteout::flakes::edit {

/// How a fit seeds a goal's keys.
enum class FitKeys : u8 {
    /// Where the limb's joints and every joint above them are keyed.
    AsAnimation,
    /// Both ends, then a key wherever the stage parts from the animation, until
    /// it plays within the tolerance: a baked clip's limb as a handful of keys.
    Fewest,
};

struct FitOptions {
    FitKeys keys = FitKeys::Fewest;
    /// The largest miss a fit or a bake leaves, as a share of the rig's height:
    /// 0.1 %, as a crossing's.
    f32 tolerance = 0.001f;
};

/// What a fit or a bake left in one clip: the worst distance, over a sample
/// every 33 ms, between where the animation has the End and the Lower and where
/// they stand once the result plays (the End's counting every node it carries,
/// the Lower's the rest of the limb's; each one's turn counted as the distance
/// a point a tenth of its bone's length off it moves, the End's where the goal
/// turns it); and the keys it wrote.
struct IkReport {
    u32 clip = wem::kInvalidIndex;
    f32 endMiss = 0.0f;
    f32 lowerMiss = 0.0f;
    u32 keys = 0;
};

/// The limb stages of @p model a node belongs to: the stages driving it as a
/// limb, or reading it as their goal or pole.
std::vector<u32> IkStagesOf(const wem::Document& document, u32 model, u32 node);

/// Fit: each of @p stages' goals (and poles) keyed in each of @p clips so the
/// stage plays what the clip shows there. Each clip is read with the fitted
/// stages off and every other stage on. The goal stands at the End, turned as
/// it with `orient`; the pole at the Lower, pushed out from the Upper-to-End
/// line by half the limb's length. Global loops are never fitted. One entry.
AnimEdit FitIkGoals(wem::Document& document, u32 model, std::span<const u32> stages, std::span<const u32> clips,
                    const FitOptions& options, std::vector<IkReport>* report = nullptr);

/// Bake: in each of @p clips, every joint @p stages drive keyed with the turn
/// the stage gives it, at the goal's and the limb's key times and wherever the
/// bake parts from the stage, then the stage's weight keyed to 0 there, so the
/// keys play. The stage and its goal stay. One entry.
AnimEdit BakeIkToBones(wem::Document& document, u32 model, std::span<const u32> stages,
                       std::span<const u32> clips, const FitOptions& options,
                       std::vector<IkReport>* report = nullptr);

/// At one time: the goal (and pole) keyed where the limb is, @p toGoal; or the
/// limb keyed where the stage puts it.
AnimEdit SnapIk(wem::Document& document, u32 model, u32 stage, u32 clip, u32 ms, bool toGoal);

/// IK on or off from @p ms: the snap that hides the change, then the weight
/// stepped across one millisecond, the key before holding the old value.
AnimEdit SwitchIk(wem::Document& document, u32 model, u32 stage, u32 clip, u32 ms, bool on);

/// @p stage's weight in @p clip at @p ms: 1 where nothing keys it.
f32 IkWeightAt(const wem::Document& document, u32 model, u32 stage, u32 clip, u32 ms);

/// With no entry: @p stage's goal keyed at @p ms of @p clip so the stage puts
/// its End at @p place, turned to @p endTurn where the stage has `orient`.
void KeyGoalAt(wem::Document& document, u32 model, u32 stage, u32 clip, u32 ms, const Vector3f& place,
               const Quaternion& endTurn);

} // namespace whiteout::flakes::edit
