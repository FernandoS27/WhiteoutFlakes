#pragma once

// ============================================================================
// The Workshop's Anim Layers (ui/workspaces/workshop/anim_layers/anim_layers_editor.h): a main animation with
// other animations laid over it, each over some of its tracks and at a weight
// keyed over time, baked into one new animation. What the StarCraft II
// Cutscene Editor's animation layers play, as a clip any game can carry.
//
// A layer overrides. On each channel it lays, the value below it moves toward
// the layer's by the weight: a straight line, the short arc for a rotation,
// and a switch at one half for what has no half-way (an integer, a
// visibility, a Link source's Enabled). Layers lay bottom first. A channel the
// layer's clip does not key is left to the ones below, so a layer is the
// motion it has. This is not the `Animator`'s priority budget: its smoothstep
// would bend every weight the curve says, and an opaque layer would put the
// whole body at rest.
//
// The model's constraints run on the output as on any animation: what keys
// them is laid like every other track, and a Link replays its switches along
// the output from its start, wherever the main or a layer makes one. The view
// and the baked clip play the same.
//
// Session state, as the Anim Transfer's settings are: only the bake is an edit.
// The layer strip (ui/workspaces/workshop/anim_layers/layer_strip.h) draws each layer as a bar on the output.
// ============================================================================

#include "edit/anim_entries.h"
#include "edit/anim_sample.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/anim/animator.h>
#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/skinning/mirror.h>

#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace whiteout::flakes::edit {

class EditSession;   // edit_session.h
class IndexFollower; // index_follower.h

/// Which of a layer's clip's tracks it lays.
struct LayerTracks {
    enum class Kind : u8 { All, TrackSet, Container };
    Kind kind = Kind::All;
    /// The model's track set, or the clip's container.
    u32 index = 0;
    bool operator==(const LayerTracks&) const = default;
};

/// Where a clip plays on the output: the Cutscene Editor's bar. From the bar's
/// start the clip runs at `1 / scale` of its speed; at each cycle's end it
/// starts again, or holds its last frame; reversed, it runs backwards; mirrored,
/// every node's motion lands on its mirror (the Skin workspace's pairing,
/// reflected as Create Key mirrors a pose). Outside the bar it plays nothing.
struct LayerBar {
    i32 startMs = 0;
    /// The bar's length on the output; 0 is one cycle.
    u32 lengthMs = 0;
    /// One cycle's length over the clip's: 2 plays it at half speed.
    f32 scale = 1.0f;
    bool repeat = true;
    bool reversed = false;
    bool mirrored = false;
    /// StarCraft II's blend in and out: eased up from nothing over the bar's
    /// first milliseconds and back down over its last, on top of the weight.
    u32 blendInMs = 0;
    u32 blendOutMs = 0;
};

/// One animation laid over the ones below it.
struct AnimLayer {
    /// A `Document::clips` index, and its name, which finds it again when the
    /// clips renumber.
    u32 clip = wem::kInvalidIndex;
    std::string name;
    LayerBar bar;
    LayerTracks tracks;
    /// Off, it lays nothing and keeps its settings.
    bool enabled = true;
    /// The weight over the output's time, 0 to 1: one float a key, times in
    /// seconds, read as a track is (`WeightCurve`). No key is a weight of 1.
    wem::SubTrack weight;
};

/// The main animation and what is laid over it.
struct AnimLayering {
    /// The base: every track at full weight inside its bar, and the model's
    /// rest outside it. Its `tracks`, `enabled` and `weight` are not read.
    AnimLayer main;
    /// The output's length in milliseconds; 0 reaches the end of the last bar.
    u32 lengthMs = 0;
    std::vector<AnimLayer> layers; ///< Bottom first.
    /// What a mirrored bar reflects across: the Skin workspace's axis.
    wem::skinning::MirrorAxis mirrorAxis = wem::skinning::MirrorAxis::Y;
};

/// Whether @p a and @p b lay the same animations the same way.
bool SameLayering(const AnimLayering& a, const AnimLayering& b);

/// @p index while it still names @p name among @p model's clips, else the
/// first of them with that name; `kInvalidIndex` when gone.
u32 LayerClipOf(const wem::Document& document, u32 model, u32 index, const std::string& name);

/// The main's and every layer's clip found again by name (`LayerClipOf`).
void ResolveLayering(const wem::Document& document, u32 model, AnimLayering& layering);

/// The same after the model moved: each clip's number followed through a
/// removal, a reordering, a rename and the undo of any, and its name taken from
/// the clip as it is now. A clip that is gone keeps its name, which finds it
/// again if it comes back.
void FollowLayering(IndexFollower& follower, const EditSession& session, AnimLayering& layering);

/// Layer @p at taken out, with the picked row @p selected (-1 the main) left on
/// the layer it was on, or on the next one down when that is the one that went.
void RemoveLayer(AnimLayering& layering, i32& selected, usize at);
/// A copy of layer @p at laid right over it, and picked.
void DuplicateLayer(AnimLayering& layering, i32& selected, usize at);
/// Layer @p at a place earlier (@p by -1) or later (1), its row still picked if
/// it was. False at either end.
bool MoveLayer(AnimLayering& layering, i32& selected, usize at, i32 by);

/// Whether the main or a layer plays @p clip.
bool LayersUse(const AnimLayering& layering, u32 clip);

/// Whether @p clip can be laid or be the main: one of @p model's animations.
/// A global loop runs on the world clock under whatever plays, as it will
/// under the output.
bool IsLayerSource(const wem::Document& document, u32 model, u32 clip);

/// A layer of @p clip as the list adds one: one cycle from 0, repeating when
/// the clip loops, at full weight.
AnimLayer NewLayer(const wem::Document& document, u32 clip);

// ---- Bars (`LayerBar`) ---------------------------------------------------------------

/// @p scale kept to what a bar may be rescaled to: a twentieth to twenty times.
f32 ClampedScale(f32 scale);
/// One cycle of @p bar on the output: @p clipMs times its scale, at least 1.
f64 CycleMs(const LayerBar& bar, u32 clipMs);
/// The bar's length on the output, at least 1.
u32 BarMs(const LayerBar& bar, u32 clipMs);
i64 BarEndMs(const LayerBar& bar, u32 clipMs);
/// Where in its clip @p bar is at @p ms of the output, in milliseconds of the
/// clip; nothing outside `[start, end]`. A cycle's last instant is the clip's
/// last frame, not the next cycle's first.
std::optional<f64> BarClipMs(const LayerBar& bar, u32 clipMs, f64 ms);
/// Every output time @p bar reaches @p keyMs of its clip, in `[0, lengthMs]`.
std::vector<f64> BarTimesOf(const LayerBar& bar, u32 clipMs, f64 keyMs, u32 lengthMs);
/// The blend envelope at @p ms: 0 outside the bar, eased up over blend in and
/// down over blend out, 1 between.
f32 BarBlendAt(const LayerBar& bar, u32 clipMs, f64 ms);

/// How strongly @p layer lays at @p ms of the output: its weight times its
/// bar's blend, 0 while it is off or names no clip.
f32 LayerStrengthAt(const wem::Document& document, const AnimLayer& layer, f64 ms);

/// The output's length in milliseconds: @ref AnimLayering::lengthMs, or where
/// the last bar ends; 0 without a main. At most `kLongestClipMs`, or the main's
/// own length when that is longer.
u32 LayeringMs(const wem::Document& document, const AnimLayering& layering);

/// Where the main is in its own clip at @p ms of the output; nothing outside
/// its bar.
std::optional<f64> MainClipMsAt(const wem::Document& document, const AnimLayering& layering, f64 ms);

/// @p clip's tracks a layer may lay, as the list names them: every one, each
/// track set of @p model, and each container when there is more than one.
std::vector<LayerTracks> LayerTrackChoices(const wem::Document& document, u32 model, u32 clip);

/// One channel a layer lays: onto `channel`, from `source` (the same channel,
/// or its mirror's for a mirrored bar), both indices into the model's table;
/// `track` is the sub-track read for a layer of one container, null otherwise.
struct LaidChannel {
    u32 channel = 0;
    u32 source = 0;
    const wem::SubTrack* track = nullptr;
};

/// The channels @p layer lays: those its tracks name that its clip keys where
/// its rule reads them, carried onto their mirrors for a mirrored bar (and
/// named by the tracks as they land). Empty for a layer that is off or names
/// no clip.
std::vector<LaidChannel> LaidChannels(const wem::Document& document, u32 model, const AnimLayer& layer,
                                      wem::skinning::MirrorAxis axis = wem::skinning::MirrorAxis::Y);

// ---- The weight (`AnimLayer::weight`) ---------------------------------------------

/// How the weight runs from one key to the next: a straight line, eased in and
/// out of every key (Hermite with flat tangents, so it never overshoots), or
/// held until the next.
enum class WeightCurve : u8 { Linear, Ease, Step };

struct WeightKey {
    u32 ms = 0;
    f32 value = 1.0f;
};

WeightCurve WeightCurveOf(const wem::SubTrack& weight);
std::vector<WeightKey> WeightKeys(const wem::SubTrack& weight);
/// @p keys written into @p weight as @p curve plays them: sorted, one a
/// millisecond (the last of a tie wins), each clamped to `[0, 1]`.
void SetWeightKeys(wem::SubTrack& weight, std::vector<WeightKey> keys, WeightCurve curve);
/// A new layer's weight: 1 from the start, one key to drag.
wem::SubTrack DefaultWeight();
/// @p weight at @p ms of the output, in `[0, 1]`: the first key's value before
/// it and the last's after it.
f32 LayerWeightAt(const wem::SubTrack& weight, f32 ms);

// ---- The layered pose --------------------------------------------------------------

/// Where the output keys one Link source's Enabled, and which of those keys
/// read apart from the millisecond before: the switches a Link replays.
struct LayerSwitch {
    std::vector<i32> keys;
    std::vector<i32> changes;
};

/// What a view keeps of a layering from one pose to the next
/// (edit/anim_layers_cache.h).
struct LayerPoseCache;

/**
 * @brief The output's pose at any time: the main's, with each layer laid.
 *
 * A cursor over the document, like the `Animator` it holds: it must not
 * outlive the document or an edit, or the layering it was made from.
 */
class LayerMixer {
public:
    /// With @p cache, what it finds of the Links' switches is found once for
    /// every mixer made over it.
    LayerMixer(const wem::Document& document, u32 model, const AnimLayering& layering,
               LayerPoseCache* cache = nullptr);

    /// No main animation.
    bool empty() const {
        return main_.clip == wem::kInvalidIndex;
    }
    u32 LengthMs() const {
        return lengthMs_;
    }
    const wem::Animator& Animator() const {
        return animator_;
    }

    /// Every channel's value at @p ms of the output, and the nodes' local
    /// transforms. @p nodesOnly as `Animator::sample` takes it. With
    /// @p globals the model's global loops run under the main on the output's
    /// clock, as a game plays them under the baked clip; the bake leaves them
    /// out, since they are not its to key.
    void Sample(u32 ms, wem::Pose& out, bool nodesOnly, bool globals) const;

    /// Each channel the main or a layer keys, by id, and the output times a
    /// key of it is reached, a bar starts, ends or blends, or a weight is
    /// keyed: where a bake keys it before refining. A Link source's Enabled
    /// also at each millisecond it steps on and the one before, wherever a
    /// bar's pace puts that.
    std::map<u32, std::set<i32>> Seeds() const;

    /// The output's times up to @p ms, in seconds and ascending, where the
    /// baked clip keys a change of any of @p channels, by id, each a Link
    /// source's Enabled: the switches a Link replays (`wem::StageTimeline`).
    std::vector<f32> SwitchTimes(std::span<const u32> channels, u32 ms) const;

private:
    struct Laid {
        u32 channel = 0; ///< Index in the model's table: where it lands.
        u32 source = 0;  ///< And what is read.
        /// The sub-track read, for a layer of one container; else the clip
        /// is sampled whole.
        const wem::SubTrack* track = nullptr;
        bool held = false;
    };
    struct Layer {
        const AnimLayer* source = nullptr;
        u32 clip = wem::kInvalidIndex;
        u32 clipMs = 0;
        bool container = false;
        std::vector<Laid> channels;
    };

    /// The main alone at @p ms, or no play outside its bar.
    wem::Mix MainMix(u32 ms, bool globals) const;
    /// `Sample`, of the channels @p only marks alone where it is given.
    void SampleOnly(u32 ms, wem::Pose& out, bool nodesOnly, bool globals, const std::vector<u8>* only) const;
    /// `Seeds` before the switches are found, of the channels @p only marks
    /// alone where it is given.
    std::map<u32, std::set<i32>> KeySeeds(const std::vector<u8>* only) const;
    /// Every Link source's Enabled the output keys, by id; found once.
    const std::map<u32, LayerSwitch>& Switches() const;
    /// @p value of channel @p source as it lands on its mirror.
    std::vector<u8> Reflected(u32 source, const std::vector<u8>& value) const;

    const wem::Document& document_;
    u32 model_ = wem::kInvalidIndex;
    wem::Animator animator_;
    Layer main_;
    u32 lengthMs_ = 0;
    std::vector<Layer> layers_;
    /// Per channel, where its value lands on a mirrored bar, and what landing
    /// there does to it (`MirroredTransform` on its kind, or nothing).
    std::vector<u32> mirrorOf_;
    std::vector<u8> reflect_;
    std::vector<std::optional<wem::Transform>> reflectFrames_;
    wem::skinning::MirrorAxis axis_ = wem::skinning::MirrorAxis::Y;
    /// The switches, in the caller's cache or this mixer's own.
    std::optional<std::map<u32, LayerSwitch>>* switches_ = nullptr;
    mutable std::optional<std::map<u32, LayerSwitch>> own_;
};

/// The layered pose at @p ms for the viewport, as `PoseNodes` makes one: the
/// global loops under it and the model's constraints run on it, a Link's
/// switches read along the output. @p cache is what the caller keeps from one
/// pose of the same layering to the next.
NodePose PoseLayers(const wem::Document& document, u32 model, const AnimLayering& layering, u32 ms,
                    LayerPoseCache* cache = nullptr);

/// Why a bake did nothing, as a catalog key; null when it made a clip.
const char* LayerBakeRefusal(const wem::Document& document, u32 model, const AnimLayering& layering,
                             const std::string& name);

/// The output as a new animation named @p name, appended: every channel the
/// main or a layer keys, keyed where they do and refined until the one track
/// plays what the layers do; the main's flags, native fields and extent; its
/// events, and each layer's where it lays at least one half, each where its
/// bar reaches it. A Link source's Enabled is keyed held, one key a change, as
/// the editor keys one. Read by the main profile's rule. One undo entry; empty
/// when refused.
ClipAddEdit BakeLayers(wem::Document& document, u32 model, const AnimLayering& layering, const std::string& name);

} // namespace whiteout::flakes::edit
