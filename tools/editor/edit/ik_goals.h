#pragma once

// ============================================================================
// A light control rig over animations that already exist
// (EDIT_MODE_ANIMATION_NEXT_PLAN.md K3): an IK stage's goal fitted to what a
// clip shows, so putting IK on a limb moves nothing; baked back to plain
// rotation keys; snapped at one time; and its weight, the IK/FK switch, keyed
// with the matching that keeps the limb still (EDIT_MODE_LIMB_IK_DESIGN.md
// §3). Device-free; each verb one journal entry.
// ============================================================================

#include "edit/anim_entries.h"
#include "edit/anim_sample.h"
#include "edit/pose_stage_edits.h"

#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace whiteout::flakes::edit {

class EditSession; // edit_session.h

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
/// every 33 ms (and, for a fit, at every key of the limb and of what is above
/// it), between where the animation has the End and the Lower and where
/// they stand once the result plays (the End's counting every node it carries,
/// the Lower's the rest of the limb's; each one's turn counted as the distance
/// a point a tenth of its bone's length off it moves, the End's where the goal
/// turns it, and an Aim's End's as a point a tenth of the rig's height off
/// it); and the keys it wrote.
struct IkReport {
    u32 clip = wem::kInvalidIndex;
    f32 endMiss = 0.0f;
    f32 lowerMiss = 0.0f;
    u32 keys = 0;
};

/// The IK stages of @p model a node belongs to: the stages driving it in their
/// chain, or reading it as their goal or pole.
std::vector<u32> IkStagesOf(const wem::Document& document, u32 model, u32 node);

/// Fit: each of @p stages' goals (and poles) keyed in each of @p clips so the
/// stage plays what the clip shows there. Each clip is read with the fitted
/// stages off and every other stage on. The goal stands at the End, turned as
/// it with `orient`; the pole at the Lower, pushed out from the Upper-to-End
/// line by half the limb's length. Where the stage rests off and the clip keys
/// no weight, its weight is keyed on there. Global loops are never fitted. One
/// entry.
AnimEdit FitIkGoals(wem::Document& document, u32 model, std::span<const u32> stages, std::span<const u32> clips,
                    const FitOptions& options, std::vector<IkReport>* report = nullptr);

/// @p stage of an older file made to face its pole one way in every pose
/// (`PoseStage::steadyFacing`), before a fit over @p fitted keys that pole again.
/// Empty where it does already, or where IK is on in an animation the fit
/// leaves alone: its pole, keyed for the other reading, would turn the limb
/// over there.
StageEdit FaceSteadily(wem::Document& document, u32 model, u32 stage, std::span<const u32> fitted);

/// Bake: in each of @p clips, every node @p stages write (the chain and the
/// twist bones it turns) keyed with the turn the stage gives it, at the goal's and the limb's key times and wherever the
/// bake parts from the stage, then the stage's weight keyed to 0 there, so the
/// keys play. Only where the weight is above 0 (EDIT_MODE_LIMB_IK_DESIGN.md
/// §5.4): a clip IK is off in throughout is left as it is, and a stretch
/// where it is off keeps its own keys, pinned at its edges. The stage and its
/// goal stay. One entry.
AnimEdit BakeIkToBones(wem::Document& document, u32 model, std::span<const u32> stages,
                       std::span<const u32> clips, const FitOptions& options,
                       std::vector<IkReport>* report = nullptr);

/// At one time: the goal (and pole) keyed where the limb is, @p toGoal; or the
/// limb keyed where the stage puts it.
AnimEdit SnapIk(wem::Document& document, u32 model, u32 stage, u32 clip, u32 ms, bool toGoal);

/**
 * @brief @p stage's weight keyed to @p value at @p ms of @p clip, the limb
 *        still there (EDIT_MODE_LIMB_IK_DESIGN.md §3.3).
 *
 * With @p step, the key before holds the old value one millisecond earlier: an
 * instant switch. With @p match, the side that does not show the pose at the
 * time is keyed to it: the goal and pole where the weight is now above 0, every
 * node the stage writes (its twist bones too) where it is now below 1. Entering
 * IK refits the goal over every part of the stretch around the time where IK
 * was off, replacing a goal key left there. Where the solver cannot show the
 * pose, @p report says how far it misses at the time. One entry.
 */
AnimEdit SetIkWeight(wem::Document& document, u32 model, u32 stage, u32 clip, u32 ms, f32 value, bool step,
                     bool match = true, IkReport* report = nullptr);

/// IK on or off from @p ms: `SetIkWeight` as a step, matched.
AnimEdit SwitchIk(wem::Document& document, u32 model, u32 stage, u32 clip, u32 ms, bool on);

/// @p stage's weight in @p clip at @p ms; its `restWeight` where nothing keys
/// it, and outside an animation.
f32 IkWeightAt(const wem::Document& document, u32 model, u32 stage, u32 clip, u32 ms);

/// With no entry: @p stage's goal keyed at @p ms of @p clip so the stage puts
/// its End at @p place, turned to @p endTurn where the stage has `orient`.
void KeyGoalAt(wem::Document& document, u32 model, u32 stage, u32 clip, u32 ms, const Vector3f& place,
               const Quaternion& endTurn);

/// With no entry: @p node, a control of an IK stage, keyed at @p ms of @p clip
/// to stand at @p place and turned to @p turn, each where given; read from its
/// own track, the stages that read it off.
void KeyControlAt(wem::Document& document, u32 model, u32 clip, u32 node, u32 ms,
                  const std::optional<Vector3f>& place, const std::optional<Quaternion>& turn);

/// With no entry: every node @p stage writes keyed at @p ms of @p clip with the
/// turn @p staged has it at, parents first; one turned so already keeps its
/// keys. The caller holds the stage off meanwhile.
void KeyIkChainAt(wem::Document& document, u32 model, u32 stage, u32 clip, u32 ms, const NodePose& staged);

/// With no entry: every control of @p stage keyed at @p ms of @p clip where it
/// stands with the chain as @p shown has it (`wem::IkControlsFor`).
void KeyIkControlsAt(wem::Document& document, u32 model, u32 stage, u32 clip, u32 ms, const NodePose& shown);

/// What plays at @p when with @p stage's weight held at @p weight through the
/// clip: 0 shows its chain's own keys, 1 the IK alone.
NodePose PoseAtIkWeight(wem::Document& document, u32 model, u32 stage, const PoseTime& when, f32 weight);

/// The animations where @p stage's weight is above 0 anywhere.
std::vector<u32> IkOnClips(const wem::Document& document, u32 model, u32 stage);

/// *Remove IK* (EDIT_MODE_LIMB_IK_DESIGN.md §5.4): @p stage baked into the keys
/// of what it writes wherever IK is on (`BakeIkToBones`), then the stage, its
/// weight keys and the controls the editor made gone. Nothing moves. One undo
/// step, named @p label. False for no IK stage.
bool RemoveIk(EditSession& session, u32 stage, const char* label, const FitOptions& options = {},
              std::vector<IkReport>* report = nullptr);

/// *Use the IK/FK switch* (§5.5), for a stage a file already holds: its
/// `restWeight` to 0, and its weight keyed to 1 in each animation that keys
/// a control of its and no weight, so those play as before; the rest play
/// their own keys. One undo step. False for a stage already resting off.
bool UseIkSwitch(EditSession& session, u32 stage, const char* label);

/// *Add pole* (§5.1): `AddIkPole`, the limb's keys taking what plays in every
/// animation IK is on in and the pole (and goal) fitted to them, so nothing
/// moves, a goal moved by hand included. One undo step.
bool AddIkPoleFitted(EditSession& session, u32 stage, const char* poleName, const char* label);

/// *Add IK* with *Turn on in every animation* (EDIT_MODE_IK_SOLVERS_DESIGN.md
/// §20): `AddIk`, then the new stage fitted in each of @p clips
/// (`FitIkGoals`), its weight keyed on there, so each plays as it did with IK
/// driving the chain. One undo step, named @p label. The new stage; none where
/// `AddIk` makes none.
std::optional<u32> AddIkFitted(EditSession& session, const IkSetup& setup, std::span<const u32> clips,
                               const char* goalName, const char* poleName, const char* label,
                               const FitOptions& options = {}, std::vector<IkReport>* report = nullptr);

/**
 * @brief *Chain from* (EDIT_MODE_LIMB_IK_DESIGN.md §6.1): @p stage's chain run
 *        from @p top down to its End (`IkChainFrom`).
 *
 * Wherever IK is on, what it plays is baked into the keys first, so the refit
 * that follows has the End play as it did; the knee may stand elsewhere, and
 * @p report says how far, per animation. The weight keys stay as they were,
 * the channel moving to the new top; each joint keeps its stiffness; the
 * controls' rests follow the new chain. A control that holds a joint keeps
 * it where the new chain has it between its ends; else they are spread along
 * the new chain, one made named with @p goalName as *Add IK* names it. One
 * undo step. False for a top `IkChainTops` does not list, or the chain the
 * stage has.
 */
bool SetIkChain(EditSession& session, u32 stage, u32 top, const char* goalName, const char* label,
                std::vector<IkReport>* report = nullptr);

/// @p stage solved as @p kind (§7), with nothing moving wherever IK is on, as
/// `SetIkChain` does: a kind that reads a pole gets one named @p poleName, a
/// Chain of three bones or more a control for every two, named with
/// @p goalName as *Add IK* names them, and a control the editor made that the
/// kind does not read goes. False for a kind that is no IK, takes another
/// chain length, is the stage's already, or looks at its goal where the other
/// reaches it (an Aim is no other kind).
bool SetIkKind(EditSession& session, u32 stage, wem::StageKind kind, const char* poleName, const char* goalName,
               const char* label, std::vector<IkReport>* report = nullptr);

/// *Controls* (EDIT_MODE_IK_SOLVERS_DESIGN.md §4.5): @p stage's controls that
/// hold a joint made one per entry of @p holds (`SetIkHolds`), with nothing
/// moving wherever IK is on, as `SetIkChain` does. False for a kind that reads
/// none, holds it cannot take, or the ones it has.
bool SetIkControls(EditSession& session, u32 stage, std::span<const u32> holds, const char* goalName,
                   const char* label, std::vector<IkReport>* report = nullptr);

/**
 * @brief *Turn the end with the goal* and *Turn the goal along the curve*
 *        (EDIT_MODE_IK_SOLVERS_DESIGN.md §15.1, §15.2): @p stage's `orient`
 *        and, on a Spline, its `alongCurve`.
 *
 * Where the goal's own turn comes to turn the End, the goal is keyed with the
 * turn the End plays, in every animation IK is on in: at both ends, beside
 * each key of its place, and wherever the End would still stray, so nothing
 * moves. Its older turn keys there go. A goal that stops turning the End, or
 * takes its turn from the curve, keys nothing: the End goes to what turns it
 * now. @p report says what each fit left. One undo step. False for a kind
 * whose End takes no turn, or what the stage has already.
 */
bool SetIkEndTurn(EditSession& session, u32 stage, bool withGoal, bool alongCurve, const char* label,
                  std::vector<IkReport>* report = nullptr);

/// Switches @p stages of a model off for as long as it lives, then back as
/// they were: what the keys play with no IK on.
class StagesOff {
public:
    StagesOff(wem::Document& document, u32 model, std::span<const u32> stages);
    ~StagesOff();
    StagesOff(const StagesOff&) = delete;
    StagesOff& operator=(const StagesOff&) = delete;

private:
    wem::Document& document_;
    u32 model_;
    std::vector<std::pair<u32, bool>> kept_;
};

} // namespace whiteout::flakes::edit
