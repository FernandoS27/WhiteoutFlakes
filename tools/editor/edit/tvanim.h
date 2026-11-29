#pragma once

// ============================================================================
// The TVAnim Editor's device-free half (EDIT_MODE_TVANIM_DESIGN.md §1.5-§1.7,
// §3, §5): a material layer's texture animation as a subject, its three tracks
// as the tool's own values, the gesture that keys them, and Remove.
//
// Game-neutral. What is one game's -- which ordinals stand for the layers of
// its file, the matrix the three values compose, the solve from a drag to
// values, in-between keys, Convert to Keys -- sits behind `TvGame`: Warcraft
// III's (tvanim_wc3.cpp) and StarCraft II's (tvanim_sc2.cpp). Nothing here
// rewrites a track out of the type its channel has: a key is coded by its
// channel.
// ============================================================================

#include "edit/anim_clip_read.h"
#include "edit/anim_entries.h"
#include "edit/anim_key_write.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/materials/common.h>

#include <array>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

class EditSession;
struct TimelineState;
struct TvConvertEdits; // edit/tvanim_edits.h

/// A texture animation's three tracks, in the order its rows list them. A
/// track's bit is the track bar's (`kTrsTranslation` and its two neighbours).
enum class TvTrack : u8 { Translation, Rotation, Scale };
inline constexpr u32 kTvTracks = 3;
inline constexpr u8 TvBit(TvTrack track) {
    return static_cast<u8>(1u << static_cast<u8>(track));
}
wem::Channel TvChannel(TvTrack track);

/// The three values in the tool's own terms, whatever a game's file spells
/// them as: U and V, one angle, U and V.
struct TvValues {
    Vector2f translation{0, 0};
    f32 angle = 0.0f; ///< Radians.
    Vector2f scale{1, 1};
    bool operator==(const TvValues&) const = default;
};
/// @p track's value of @p values as a key decodes: U and V, or the angle in x.
Vector2f TvComponent(const TvValues& values, TvTrack track);
void SetTvComponent(TvValues& values, TvTrack track, const Vector2f& value);

/// The box the gizmo stands round, in the canvas's UV: the set's own bounds as
/// the game's transform carries them, with the two axes its handles lie along.
struct TvBox {
    Vector2f centre{0.5f, 0.5f};
    Vector2f axisU{1, 0}; ///< Unit.
    Vector2f axisV{0, 1};
    Vector2f half{0.5f, 0.5f};
};

/// Why a layer is listed and not worked on (§3.3).
enum class TvRefusal : u8 {
    None,
    NoUvSet,  ///< It reads no UV set: a projection makes its own coordinates.
    OtherMap, ///< Another map of its layer holds the layer's texture animation.
};
/// The reason's catalogue key, or null.
const char* TvRefusalKey(TvRefusal refusal);

/// One layer the file will have for a material, and the ordinal that stands
/// for it (§1.5).
struct TvLayer {
    u32 layer = 0;
    u32 ordinal = wem::kInvalidIndex;
    TvRefusal refusal = TvRefusal::None;
    /// Another ordinal of the layer has a transform or a texture animation of
    /// its own, which the game does not play.
    bool otherMap = false;
};

/// A (slot, ordinal) resolved: what the window shows and the gesture writes.
struct TvSubject {
    wem::ProfileId profile = wem::ProfileId::Generic;
    u32 slot = wem::kInvalidIndex;
    u32 ordinal = wem::kInvalidIndex;
    u32 material = wem::kInvalidIndex; ///< In the profile set's `materials`.
    u32 layer = 0;                     ///< The file's layer the ordinal stands for.
    u32 feature = wem::kInvalidIndex;  ///< The `UvAnimation` feature's id, or none.
    /// The feature's three rows, each typed as its channel is, or as the game
    /// types a track the tool makes. Targets are meaningless without a feature.
    std::array<TrackRow, kTvTracks> rows;
    /// The meshes with a section bound to the slot, ascending.
    std::vector<u32> meshes;
    /// The UV set the ordinal reads, or none for a projection.
    std::optional<u32> uvSet;
    u32 texture = wem::kInvalidIndex; ///< -> `Document::textures`.
    bool wrapU = true;
    bool wrapV = true;
    /// The feature states a constant rate (§3.4): which tracks it drives, and
    /// whether it scales, which no key can say.
    bool rateScroll = false;
    bool rateTurn = false;
    bool rateScale = false;
    /// The layer's fixed transform has no form in the game's file (§1.6).
    bool unplayable = false;
    bool otherMap = false;
    TvRefusal refusal = TvRefusal::None;

    bool Valid() const {
        return material != wem::kInvalidIndex;
    }
    bool HasFeature() const {
        return feature != wem::kInvalidIndex;
    }
    /// A rate still drives @p track, so no key may (§3.4).
    bool RateDrives(TvTrack track) const {
        return track == TvTrack::Translation ? rateScroll : track == TvTrack::Rotation ? rateTurn : false;
    }
    bool AnyRate() const {
        return rateScroll || rateTurn || rateScale;
    }
};

/// One game's part (§1.7): a table of functions, chosen by the profile the
/// session edits.
struct TvGame {
    /// The layers @p profile's material at @p slot has in the file, each with
    /// the ordinal that stands for it.
    std::vector<TvLayer> (*layers)(const wem::Document& document, u32 model, wem::ProfileId profile, u32 slot);
    /// The type a track the tool makes takes: the game's own.
    wem::geom::AttrType (*trackType)(TvTrack track);
    /// One key of @p track stored as @p type, as the tool's value, and back.
    Vector2f (*decode)(TvTrack track, wem::geom::AttrType type, std::span<const u8> key);
    std::vector<u8> (*encode)(TvTrack track, wem::geom::AttrType type, const Vector2f& value);
    /// Whether a track of @p type holds tangents. The game's own spelling
    /// does; another game's is Linear or Don't Interpolate (§1.6).
    bool (*smooth)(TvTrack track, wem::geom::AttrType type);
    /// The affine the three values play: `uv' = M * (u, v, 1)`.
    wem::Matrix3x2f (*matrix)(const TvValues& values);
    /// A layer's fixed transform as the three values that play it, and
    /// whether it has no form in the game's file at all (a shear, here).
    TvValues (*fixed)(const wem::Matrix3x2f& fixed);
    bool (*unplayable)(const wem::Matrix3x2f& fixed);
    /// The point the game turns and scales about.
    Vector2f (*centre)();
    /// The gizmo's box for a set whose own bounds are @p low to @p high.
    TvBox (*box)(const TvValues& values, const Vector2f& low, const Vector2f& high);
    /// The solve (§5.3): the values after the drawn set is moved by @p delta,
    /// turned by @p radians about @p pivot, or scaled by @p factors along the
    /// box's axes about @p pivot. All in the canvas's UV.
    TvValues (*move)(const TvValues& values, const Vector2f& delta);
    TvValues (*turn)(const TvValues& values, f32 radians, const Vector2f& pivot);
    TvValues (*scale)(const TvValues& values, const Vector2f& factors, const Vector2f& pivot);
    /// How many spans a turn of @p radians between two keys of @p type has to
    /// be cut into for the game to play it as it was dragged (§5.4): 1 where
    /// it plays as it is.
    u32 (*turnSpans)(wem::geom::AttrType type, f32 radians);
    /// The widest turn the game plays between two keys of @p type the way it
    /// was keyed, in radians; 0 for no limit. What the next-key notice reads.
    f32 (*widestTurn)(wem::geom::AttrType type);
    /// The widest turn about @p pivot that two keys play as that turn (§5.4):
    /// between them the game turns about its own centre while the translation
    /// runs straight, so the set swings off the pivot, further the wider the
    /// span. In radians; 0 for no limit, which is the game's own centre.
    f32 (*widestTurnAbout)(const Vector2f& pivot);
    /// Convert to Keys (§3.4): @p subject's rate written as the keys the file
    /// would hold for it, on a global loop of its period, and the rate zeroed.
    /// The document is written; the entries are the caller's to journal.
    TvConvertEdits (*convert)(wem::Document& document, u32 model, const TvSubject& subject);
};

/// The part of the game @p profile's file is, or null where none is written:
/// the tool is offered where this answers.
const TvGame* TvGameOf(wem::ProfileId profile);
/// StarCraft II's and Heroes' part (tvanim_sc2.cpp).
const TvGame* StarCraftTvGame();

/// @p ordinal of @p profile's material at @p slot, resolved. Invalid when the
/// slot binds no material or the ordinal is past it.
TvSubject ResolveTvSubject(const wem::Document& document, u32 model, const TvGame& game, wem::ProfileId profile,
                           u32 slot, u32 ordinal);

/// The layer of @p slot's material that @p layers lists for @p ordinal, or null.
const TvLayer* FindTvLayer(std::span<const TvLayer> layers, u32 ordinal);

/// The set's own bounds: the UVs of @p subject's meshes in the set it reads,
/// as the meshes store them. The unit tile when no mesh wears the material.
void TvSetBounds(const wem::Document& document, u32 model, const TvSubject& subject, Vector2f& low, Vector2f& high);

/// The three values at @p when: each track sampled as the renderer plays it,
/// resting at the layer's fixed transform where nothing keys it (§1.6).
TvValues SampleTv(const wem::Document& document, u32 model, const TvGame& game, const TvSubject& subject,
                  const PoseTime& when);

/// Which tracks a gesture writes (§5.2): its own, and Translation with it when
/// a turn or a scale is about a point other than the game's centre.
enum class TvTool : u8 { Move, Rotate, Scale };
u8 TvTracksOf(const TvGame& game, TvTool tool, const Vector2f& pivot);

/// Whether @p subject's @p track may be keyed in @p clip now (§5.5):
/// `CanKeyTrack`'s answer.
KeyGate CanKeyTv(const wem::Document& document, u32 model, const TvSubject& subject, u32 clip, TvTrack track);

/// Why a gesture cannot start, asked before the handle is grabbed: a gizmo
/// that grabs and then refuses is worse than one that never grabs.
struct TvGate {
    enum class Why : u8 {
        None,
        NoTextureAnimation, ///< The layer has none, or is one the tool is not offered on.
        Rate,               ///< A constant rate still drives the track (§3.4).
        Key,                ///< The track cannot be keyed in the timeline's clip: @ref key says why.
    };
    Why why = Why::None;
    TvTrack track = TvTrack::Translation; ///< The track that refused.
    KeyGate key;
    bool ok() const {
        return why == Why::None;
    }
};
/// Whether a gesture writing @p tracks (`TvBit`s) may start on @p subject in
/// @p clip: every one of them has to be keyable, or none is written.
TvGate CanTvGesture(const wem::Document& document, u32 model, const TvSubject& subject, u32 clip, u8 tracks);

/// A gesture, from the press to the release (§5.5). Each frame writes over the
/// press's base, and the release is one entry.
struct TvGesture {
    bool open = false;
    TvSubject subject;
    KeyDrag keys;
    u32 ms = 0;
    /// Where the global loops stood on the press: a turn about a pivot reads
    /// the span behind the playhead (§5.4).
    i32 globalMs = 0;
    u8 tracks = 0; ///< `TvBit`s: what it writes.
    /// What the three tracks showed on the press, and each as a key of its
    /// track's type: what a first key away from 0 holds at 0.
    TvValues press;
    std::array<std::vector<u8>, kTvTracks> before;
    /// The rotation key before the playhead, which a turn is counted from
    /// (§5.4): its time and angle, and how far the press stood from it the way
    /// the game plays the span. A Don't Interpolate track counts nothing.
    bool hasPrevious = false;
    bool steppedTurn = false;
    u32 previousMs = 0;
    f32 previousAngle = 0.0f;
    f32 pressFromPrevious = 0.0f;
    /// The last frame's: what it wrote, the whole turn, and the in-between
    /// keys that went with it.
    TvValues written;
    f32 turned = 0.0f;
    u32 inBetweens = 0;
    bool moved = false;
};

/// Opens @p gesture on @p subject at @p ms of @p clip, the three tracks read
/// at @p when. Refused, and nothing opened, where `CanTvGesture` refuses.
TvGate BeginTvGesture(wem::Document& document, u32 model, const TvGame& game, const TvSubject& subject, u32 clip,
                      const PoseTime& when, u32 ms, u8 tracks, TvGesture& gesture);

/// One frame: the document back on the press's base, then @p values keyed at
/// the playhead on the gesture's tracks. @p turned is the whole turn since the
/// press, which the values' angle cannot say past half a circle; a turn the
/// game would play the short way gets in-between keys (§5.4). @p about is the
/// point a turn was made about where the gesture writes Translation with it:
/// the in-between keys are then on both tracks, and close enough together
/// that the game plays the turn about that point.
void TrackTvGesture(wem::Document& document, u32 model, const TvGame& game, TvGesture& gesture,
                    const TvValues& values, f32 turned, const Vector2f* about = nullptr);

/// The release: every track the gesture wrote, as one entry. A gesture that
/// ended where it began puts the press's state back and returns an empty one.
AnimEdit EndTvGesture(wem::Document& document, u32 model, TvGesture& gesture);
/// Esc: the document as it was before the press.
void CancelTvGesture(wem::Document& document, u32 model, TvGesture& gesture);

/// In-between keys from the rotation key before @p ms to the one at @p ms
/// (§8's button, for a span that grew after the gesture): none where the span
/// already plays as keyed. One entry.
AnimEdit AddTvInBetweens(wem::Document& document, u32 model, const TvGame& game, const TvSubject& subject, u32 clip,
                         u32 ms);
/// Whether the span from the rotation key at or before @p ms to the next one is
/// wider than the game plays as keyed (§5.4): what the notice asks. @p fromMs
/// and @p toMs receive the span's two keys.
bool TvShortWayAhead(const wem::Document& document, u32 model, const TvGame& game, const TvSubject& subject, u32 clip,
                     u32 ms, u32* fromMs = nullptr, u32* toMs = nullptr);

/// A texture animation's three tracks as the track bar's lanes (§6.3):
/// Translation, Rotation and Scale in Position's, Rotation's and Scale's.
std::vector<TrackLane> TvLanes(wem::ProfileId profile, u32 slot, u32 feature);
/// The same for the layer @p timeline's subject names, or empty while the bar
/// shows the nodes or that layer's texture animation is gone.
std::vector<TrackLane> TvLanesOf(const wem::Document& document, u32 model, wem::ProfileId profile,
                                 const TimelineState& timeline);
/// That layer resolved, for its name and for Set Key; without a feature while
/// the bar shows the nodes or the texture animation is gone.
TvSubject TvSubjectOf(const wem::Document& document, u32 model, const TvGame& game, wem::ProfileId profile,
                      const TimelineState& timeline);
/// Gives the track bar to @p subject's texture animation: the key selection
/// named another subject's columns, and is dropped when it changes hands.
void TakeTrackBar(TimelineState& timeline, const TvSubject& subject);
/// And back to the selected nodes.
void GiveTrackBarBack(TimelineState& timeline);

/// Set Key (§6.2): the three tracks keyed at @p ms of @p clip with the values
/// they show at @p when, which leaves the picture as it is. The @p filter's
/// tracks that can be keyed there; one entry.
AnimEdit SetTvKeys(wem::Document& document, u32 model, const TvGame& game, const TvSubject& subject, u32 clip,
                   const PoseTime& when, u32 ms, u8 filter);

/// The controller of a track that holds no tangents (§1.6): Don't Interpolate
/// or Linear in every clip that keys @p channel, as one entry. Nothing is
/// converted, since such a key is its value alone.
AnimEdit SetTvController(wem::Document& document, u32 model, u32 channel, bool stepped);

/// What Remove takes with it, for its question (§3.2).
struct TvRemoveEffect {
    u32 keys = 0;
    u32 clips = 0;
    bool rate = false;
};
TvRemoveEffect PreviewTvRemove(const wem::Document& document, u32 model, const TvSubject& subject);

/// Remove as one undo step named @p label, on @p session (its entries are
/// edit/tvanim_edits.h's). False when the layer has no texture animation.
bool CommitTvRemove(EditSession& session, const TvSubject& subject, const std::string& label);
/// Convert to Keys as one undo step. False when the layer states no rate.
bool CommitTvConvert(EditSession& session, const TvGame& game, const TvSubject& subject, const std::string& label);

} // namespace whiteout::flakes::edit
