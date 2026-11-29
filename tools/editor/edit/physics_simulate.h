#pragma once

// ============================================================================
// Physics ▸ Simulate (EDIT_MODE_PHYSICS_BAKE_DESIGN.md §3, §5, §6): a clip
// played with its physics, from a recording a worker makes of it, and a strip
// of rows that draws which bodies the simulation owns when.
//
// The rows read the switch rule (`wem::SwitchReader`) straight from the keys,
// so an edit shows at once; the pose reads the recording, which is made again
// once an edit is released. Device-free: the strip and the host read this.
// ============================================================================

#include "edit/anim_entries.h"
#include "edit/physics_select.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/physics/bake.h>
#include <whiteout/models/wem/physics/switches.h>

#include <atomic>
#include <functional>
#include <memory>
#include <span>
#include <thread>
#include <vector>

namespace whiteout::models::wem {
struct SoftModesCache;
struct SoftRun;
} // namespace whiteout::models::wem

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

struct PhysicsViewOptions;

/// Simulate's own transport (§5.1). Its playhead runs 0 to the clip's length,
/// and is the timeline's too.
struct SimulateView {
    i32 ms = 0;
    bool playing = false;
    f32 speed = 1.0f; ///< 1, ½ or ¼, the Test's.
    /// The strip's lanes, as its top edge was dragged to; 0, as many as it
    /// has (§5.1).
    u32 rows = 0;
    /// *Show ▾ Baked keys*: a baked clip as its keys play, not as a Rebake
    /// would write it (§8.4).
    bool showBaked = false;
    /// The rigs whose members the strip folds away, by id.
    std::vector<u32> folded;
    bool forcesFolded = false;
    bool worldFolded = false;
};

/// Every body's state across a clip, the rule read step by step as the run
/// reads it: what the strip's rows are drawn from.
struct ClipSwitches {
    u32 clip = wem::kInvalidIndex;
    u32 stepMs = 16;
    u32 steps = 0; ///< Samples, 0 .. the clip's end.
    u32 bodies = 0;
    u32 rigs = 0;
    std::vector<wem::BodySwitch> states; ///< steps × bodies
    std::vector<u8> dropped;             ///< steps × rigs
    std::vector<u8> rigKeyed;            ///< per rig: the clip keys its drop
    std::vector<u8> bodyKeyed;           ///< per body: the clip keys its switch
};
ClipSwitches SampleSwitches(const wem::Document& document, u32 model, u32 clip, u32 stepMs = 16);

/// A stretch of a row where its state is not its default (§5.3).
struct SwitchSpan {
    u32 startMs = 0;
    u32 endMs = 0;
    wem::SwitchWhy why = wem::SwitchWhy::Rest;
    /// From the rule's default rather than this clip's keys: drawn dashed.
    bool derived = false;
    /// Where it is handed back (Blend below 1): its start, or the end when none.
    u32 blendFromMs = 0;
};
/// Where body @p body is owned by the simulation, by why.
std::vector<SwitchSpan> BodySpans(const ClipSwitches& switches, u32 body);
/// Where *Ignore ragdoll start* keeps body @p body still while its rig is
/// dropped.
std::vector<SwitchSpan> ExemptSpans(const ClipSwitches& switches, u32 body);
/// Where rig @p rig (an index into the model's rigs) is dropped.
std::vector<SwitchSpan> RigSpans(const ClipSwitches& switches, u32 rig);
/// Where force field node @p node pushes (its strength not 0), and its strength
/// over the clip as (ms, share of its peak) points.
std::vector<SwitchSpan> FieldSpans(const wem::Document& document, u32 model, u32 clip, u32 node,
                                   std::vector<std::pair<f32, f32>>* curve = nullptr);

/// A span's label, by why it is there: a catalog key.
const char* SwitchLabelKey(wem::SwitchWhy why, bool rig);
/// Why a body is in @p state: *Dynamic: its ragdoll is dropped here*, and
/// the like (§5.6). A catalog key.
const char* SwitchWhyKey(const wem::BodySwitch& state);
/// Why a rig is dropped: its own *Ragdoll now* key, or the *On death* default.
const char* RigWhyKey(bool keyed);

/// One row of the strip (§5.2).
struct SimulateRow {
    enum class Kind : u8 {
        RigHeader,
        Rig,
        Member,
        LooseHeader,
        Loose,
        ForcesHeader,
        Field,
        WorldHeader,
        World,
        ClothHeader,
        Cloth,
        // The soft bodies' (EDIT_MODE_SOFTBODY_DESIGN.md §15): where each one's
        // effects act in the clip. Read here; placed in the Soft Body tool.
        SoftHeader,
        Soft,
    };
    Kind kind = Kind::Rig;
    u32 record = 0;               ///< Rig, body, cloth or soft body id.
    u32 index = wem::kInvalidIndex; ///< Rig, body, cloth or soft body index; field node; world force.
};

/// A stretch of a clip in which an effect of a soft body acts: what a *Soft
/// bodies* row draws.
struct SoftRowSpan {
    u32 effect = 0; ///< Its id in its body.
    u32 startMs = 0;
    u32 endMs = 0;
    u32 easeInMs = 0;
    u32 easeOutMs = 0;
    /// On *In every animation* with no span of its own here: the whole clip.
    bool everywhere = false;
    bool operator==(const SoftRowSpan&) const = default;
};
/// Soft body @p body's spans in @p clip, effect after effect in the order they
/// run: each span placed there, or the whole clip for an effect that is on in
/// every animation and places none. An effect that is off has none.
std::vector<SoftRowSpan> SoftRowSpans(const wem::Document& document, u32 model, u32 clip, u32 body);
/// The strip's rows for @p clip, as the view's folds and hiding leave them.
std::vector<SimulateRow> SimulateRows(const wem::Document& document, u32 model, u32 clip,
                                      const PhysicsViewOptions& view);

// ---- Span edits (§5.3) ----------------------------------------------------------

/// A row whose spans are its own keys: a body's switch, a rig's drop, or a
/// cloth's *Active* (EDIT_MODE_PHYSICS_CLOTH_DESIGN.md §9.4), which hands
/// nothing back.
struct SwitchRow {
    enum class Kind : u8 { Body, Rig, Cloth } kind = Kind::Body;
    u32 record = 0; ///< Body, rig or cloth id.
    bool operator==(const SwitchRow&) const = default;
};

/// One stretch a row is on: from its key on to its key off, or the clip's end;
/// handed back to the animation from @ref blendFromMs, its end when it is not.
struct KeyedSpan {
    u32 startMs = 0;
    u32 endMs = 0;
    u32 blendFromMs = 0;
    bool operator==(const KeyedSpan&) const = default;
};

/// Whether @p row can be keyed: any rig, and a body neither Static nor
/// Inherit, whose state is its ancestor's (§5.2).
bool Keyable(const wem::Model& model, const SwitchRow& row);

/// @p row's spans in @p clip, as its keys say or, with none, as its default
/// plays; @p keyed says which.
std::vector<KeyedSpan> KeyedSpans(const wem::Document& document, u32 model, u32 clip, const SwitchRow& row,
                                  bool* keyed = nullptr);

/// @p keys, each a time in milliseconds and a value, as F32 channel
/// @p channel's whole track in @p clip: where it plays already, or in
/// container 0.
void SetTrack(wem::Clip& clip, u32 channel, wem::Interpolation interp, const std::vector<std::pair<u32, f32>>& keys);
/// @p channel's track taken out of @p clip.
void DropTrack(wem::Clip& clip, u32 channel);

/// @p spans written over @p row's keys in @p clip: one at 0 holding the value
/// there, so no game's edge rule decides it, and one at each edge, spans that
/// touch merged. A handed-back span also keys Blend: 1 at its handle, 0 at its
/// end and 1 a step later. The channels are added when missing.
void WriteSpans(wem::Document& document, u32 model, u32 clip, const SwitchRow& row, std::vector<KeyedSpan> spans);
/// @p row's keys in @p clip removed: its default plays again.
void ClearSpans(wem::Document& document, u32 model, u32 clip, const SwitchRow& row);

/// The clip fracture @p rig (an index into the model's rigs) starts in: where
/// its rig's drop, its field's pulse or, for a staggered release, a piece's own
/// switch is keyed (EDIT_MODE_FRACTURE_NEXT_DESIGN.md §4.2). `kInvalidIndex`
/// with none, or when @p rig is no fracture.
u32 FractureStartClip(const wem::Document& document, u32 model, u32 rig);

/// The menus' verbs on a span list (§5.3): on from @p ms to @p endMs; off
/// from @p ms, handed back over the @p blendMs before it.
std::vector<KeyedSpan> OnFrom(std::vector<KeyedSpan> spans, u32 ms, u32 endMs);
std::vector<KeyedSpan> OffFrom(std::vector<KeyedSpan> spans, u32 ms, u32 blendMs);

/// A force field's stretch on (§4.6): from its start, up to its strength over
/// @ref rampInMs, and down over @ref rampOutMs to its end.
struct FieldSpan {
    u32 startMs = 0;
    u32 endMs = 0;
    u32 rampInMs = 0;
    u32 rampOutMs = 0;
    bool operator==(const FieldSpan&) const = default;
};

/// Field node @p node's spans in @p clip, from its Strength keys or, with none,
/// its rest strength.
std::vector<FieldSpan> KeyedFieldSpans(const wem::Document& document, u32 model, u32 clip, u32 node,
                                       bool* keyed = nullptr);
/// @p spans written as @p node's Strength keys in @p clip, each at the
/// strength it holds: its rest one, or the keys' peak where that is 0. A step
/// is a frame's ramp.
void WriteFieldSpans(wem::Document& document, u32 model, u32 clip, u32 node, std::vector<FieldSpan> spans);
/// @p node's Strength keys in @p clip removed: its rest strength plays again.
void ClearFieldSpans(wem::Document& document, u32 model, u32 clip, u32 node);
/// What field node @p node pushes with in @p clip: its rest strength, or, at
/// rest 0, its Strength keys' peak. 0 when it is no field.
f32 FieldPeak(const wem::Document& document, u32 model, u32 clip, u32 node);
/// *On from here*, *Off from here* and *Pulse* (§4.6).
std::vector<FieldSpan> FieldOnFrom(std::vector<FieldSpan> spans, u32 ms, u32 endMs);
std::vector<FieldSpan> FieldOffFrom(std::vector<FieldSpan> spans, u32 ms);
std::vector<FieldSpan> FieldPulse(std::vector<FieldSpan> spans, u32 ms, u32 endMs);

/// A wind of a second or a blast added to @p clip's bake at @p ms (§4.7), on
/// its kind's World channel. Returns its index.
u32 AddWorldForce(wem::Document& document, u32 clip, wem::BakeWorldForce::Kind kind, u32 ms);

/// @p write run on @p clips as one journal entry: captured, each clip detached
/// from its imported window first as every key edit is (unless @p detach is
/// off), set up for the bake if it was not (§8.1), then diffed.
AnimEdit SpanEdit(wem::Document& document, u32 model, std::vector<u32> clips, const std::function<void()>& write,
                  bool detach = true);

// ---- Baking (§8) ---------------------------------------------------------------

/// @p model's clips set up for the bake: those with settings.
std::vector<u32> SetUpClips(const wem::Document& document, u32 model);
/// @p clip's settings as @p settings, its record kept: one entry.
AnimEdit SetClipPhysics(wem::Document& document, u32 model, u32 clip, const wem::ClipPhysics& settings);
/// *Apply these settings to…* (§8.1): @p from's match, accuracy, rates, floor
/// and preheat onto each of @p to, which keep their own plays, chain, travel,
/// world and record.
AnimEdit ApplyClipPhysics(wem::Document& document, u32 model, u32 from, std::span<const u32> to);
/// *Unbake* (§8.4): the clip's source put back. Its channels stay; the
/// journal drops the ones it appended on an undo of the bake.
AnimEdit UnbakeEdit(wem::Document& document, u32 model, u32 clip);

/// The clips *Ragdoll now in every Death clip* keys: @p model's Death, Decay
/// and Dissipate clips.
std::vector<u32> DeathClips(const wem::Document& document, u32 model);

/// The blend-out *Follows from here* and *Stop from here* give (§5.3).
inline constexpr u32 kSwitchBlendMs = 250;

/// K and the ribbon's Switch (§5.3): on, off, or whichever it is not at the
/// playhead.
enum class SwitchVerb : u8 { Toggle, On, Off };
/// Which picks a switch acts on.
enum SwitchPicked : u8 { kSwitchBodies = 1u << 0, kSwitchRigs = 1u << 1, kSwitchBoth = kSwitchBodies | kSwitchRigs };
/// @p verb at @p ms on each picked body that can be keyed, and each picked
/// rig, as @p which lets through: *Dynamic* or *Ragdoll now* from there, or
/// *Follows* or *Stop* from there with `kSwitchBlendMs` of blend-out. One
/// entry; empty when nothing picked can switch.
AnimEdit SwitchPicks(wem::Document& document, u32 model, u32 clip, const PhysicsSelection& picks, u32 ms,
                     SwitchVerb verb, u8 which = kSwitchBoth);
/// Delete in Simulate (§5.3): the picked spans and world forces, never a
/// record.
AnimEdit DeleteSpans(wem::Document& document, u32 model, u32 clip, std::span<const SpanPick> spans);

/// How a row or a force field plays over a clip: off throughout, on
/// throughout, or on for part of it.
enum class WholeClip : u8 { Off, On, Part };
WholeClip WholeClipOf(const wem::Document& document, u32 model, u32 clip, const SwitchRow& row);
WholeClip FieldWholeClipOf(const wem::Document& document, u32 model, u32 clip, u32 node);

/// A clip to turn the targets on or off in, for the whole of it.
struct ClipSwitch {
    u32 clip = 0;
    bool on = false;
};
/// *Dynamic in every animation*, *On in every animation* and the like, and
/// *Choose animations…* (§5.3): @p switches on each of @p rows that can be
/// keyed and each force field node of @p fields, as one entry. A target that
/// is already so over the whole of a clip is left as it plays there; empty
/// when every one is.
AnimEdit SwitchWholeClips(wem::Document& document, u32 model, std::span<const ClipSwitch> switches,
                          std::span<const SwitchRow> rows, std::span<const u32> fields);

/// Bake and *Bake all* (§8.5) on a worker of their own: every clip run and
/// baked in order on a copy of the document, which the host applies as one
/// entry once it is done, when none of the clips' inputs changed meanwhile.
class BakeWorker {
public:
    BakeWorker() = default;
    ~BakeWorker();
    BakeWorker(const BakeWorker&) = delete;
    BakeWorker& operator=(const BakeWorker&) = delete;

    /// @p clips of @p model, in `BakeOrder`; @p reuse is a recording to use
    /// for its clip when its inputs still hold (§8.4).
    void Start(const wem::Document& document, u32 model, std::vector<u32> clips, u64 session,
               std::shared_ptr<const wem::BakeRun> reuse);
    bool Running() const {
        return job_ != nullptr;
    }
    /// The session it bakes for, 0 when idle.
    u64 Session() const {
        return job_ ? job_->session : 0;
    }
    /// The share done, 0 to 1: clips done, and the run in hand's steps.
    f32 Progress() const;
    /// The run has ended: `Poll` answers now.
    bool Done() const {
        return job_ && job_->done.load();
    }
    void Cancel();

    /// A finished bake's entry, once, on the host thread: empty while running
    /// or after a refusal, whose catalog key @p refused then holds.
    struct Outcome {
        bool done = false;
        u64 session = 0;
        AnimEdit edit;
        std::vector<wem::BakeReport> reports;
        const char* refused = nullptr;
        std::string error;
    };
    Outcome Poll(wem::Document& document);

private:
    struct Job {
        wem::Document document;
        u32 model = 0;
        u64 session = 0;
        std::vector<u32> clips;
        std::vector<u64> inputs;
        std::shared_ptr<const wem::BakeRun> reuse;
        std::atomic<bool> cancel{false};
        std::atomic<bool> done{false};
        std::atomic<u32> finished{0};
        wem::BakeProgress progress;
        std::vector<wem::BakeReport> reports;
        std::string error;
    };
    void Stop();

    std::shared_ptr<Job> job_;
    std::thread thread_;
};

/// The soft pass over a recording (soft design §10, §11.1): every soft body of
/// the clip's model stepped over the clip's own steps of @p run, on the poses
/// Simulate shows there, so what swings swings on a ragdoll's fall. One entry a
/// soft body, in the set's order; one with no effect, or that never moves, has
/// no lumps. @p cancel stops it between bodies; @p modes may be null.
std::vector<wem::SoftRun> SoftOverRecording(const wem::Document& document, const wem::BakeRun& run,
                                            const std::atomic<bool>* cancel = nullptr,
                                            wem::SoftModesCache* modes = nullptr);

/// Every lump's departure at @p step of @p run as @p soft holds it, body after
/// body in @p model's order: what `wem::SoftDeformer::palette` takes. A body
/// whose entry is not of its lumps as they now are is at rest. Empty when no
/// body has one.
std::vector<wem::Transform> SoftRecordedDepartures(const wem::Document& document, u32 model, const wem::BakeRun& run,
                                                   std::span<const wem::SoftRun> soft, u32 step);

/// The recording of a clip (§6), made on a worker of its own, one at a time: a
/// new one asked for cancels the one running. The worker runs on a copy whose
/// meshes are emptied but a cloth's and a soft body's, the only ones a run
/// reads.
class SimulateRecorder {
public:
    SimulateRecorder() = default;
    ~SimulateRecorder();
    SimulateRecorder(const SimulateRecorder&) = delete;
    SimulateRecorder& operator=(const SimulateRecorder&) = delete;

    /// @p clip of @p document, for session @p session: nothing when the
    /// recording held or running is already of these inputs. With @p soft the
    /// soft pass runs over the recording once it is made (`SoftOverRecording`).
    void Want(const wem::Document& document, u32 model, u32 clip, u64 session, bool soft = false);
    /// Collects a finished run. Host thread, once a frame.
    void Poll();
    /// Blocks until the run in flight is done, and collects it: the shots'.
    void Wait();
    /// The newest finished recording of the session's clip, or null.
    const wem::BakeRun* Recording() const {
        return recording_.get();
    }
    std::shared_ptr<const wem::BakeRun> Shared() const {
        return recording_;
    }
    /// The soft bodies at @p step of the recording held, as
    /// `SoftRecordedDepartures` gives them; empty when it was not asked for
    /// with them, or none moves.
    std::vector<wem::Transform> SoftDepartures(const wem::Document& document, u32 model, u32 step) const;
    bool Running() const {
        return job_ != nullptr;
    }
    /// The running one's share done, 0 to 1.
    f32 Progress() const;
    /// The recording held is not of the inputs last asked for.
    bool OutOfDate() const {
        return recording_ != nullptr && recording_->inputs != wanted_;
    }
    /// Drop everything: another session, or the workspace left.
    void Clear();

private:
    struct Job {
        wem::Document document;
        u32 clip = wem::kInvalidIndex;
        u64 inputs = 0;
        std::atomic<bool> cancel{false};
        std::atomic<bool> done{false};
        wem::BakeProgress progress;
        wem::BakeRun run;
        std::shared_ptr<std::vector<wem::SoftRun>> soft;
    };
    void Stop();

    std::shared_ptr<Job> job_;
    std::thread thread_;
    std::shared_ptr<const wem::BakeRun> recording_;
    std::shared_ptr<const std::vector<wem::SoftRun>> soft_;
    /// The bodies' ways of swinging, kept from one recording to the next: read
    /// by the worker alone, and only one runs at a time.
    std::shared_ptr<wem::SoftModesCache> modes_;
    bool withSoft_ = false;
    u64 wanted_ = 0;
    u32 clip_ = wem::kInvalidIndex;
    u64 session_ = 0;
};

} // namespace whiteout::flakes::edit
