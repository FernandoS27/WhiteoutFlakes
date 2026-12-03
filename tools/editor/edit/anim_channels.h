#pragma once

// ============================================================================
// The tracks an owner can animate (EDIT_MODE_CURVE_EDITOR_DESIGN.md §1.2): a
// node's, a material layer's and its features', and a geoset's, whether or not
// anything keys them yet — and the join from each to its channel.
//
// The table is exactly what `toMdx` writes to a track, with the value type
// `fromMdx` gives the same track; C2 holds it to both. Device-free.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>

#include <optional>
#include <string>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

inline constexpr u32 kNoChannel = wem::kInvalidIndex;

/// One row of §1.2: a track an owner can animate, keyed or not.
struct TrackRow {
    wem::TrackTarget target;
    wem::geom::AttrType type = wem::geom::AttrType::F32; ///< What `fromMdx` gives the same MDX track.
    const char* nameKey = "";    ///< i18n: the Nodes inspector's own key where it has one.
    /// What it belongs to, named by the document rather than a key — a
    /// constraint and its source — shown ahead of `nameKey`'s text.
    std::string label;
    /// What it belongs to, by key -- the field a wave drives -- shown ahead of
    /// `nameKey`'s text, after `label`.
    const char* ofKey = "";
    const char* sectionKey = ""; ///< The panel's and the tree's heading.
    u32 channel = kNoChannel;    ///< The channel's id once it exists.
};

/// @p node's rows, in the order the right panel lists them: its transform, its
/// visibility where its kind has one, its kind's own, and the constraints that
/// drive it — each one's weight, and each source's weight or, on a Link, its
/// Enabled.
std::vector<TrackRow> NodeTracks(const wem::Document& document, u32 model, u32 node);

/// The rows of @p profile's material at @p slot, layer by layer: Alpha, Texture,
/// Emissive gain where the layer holds one, then its Fresnel and its texture
/// animation where it has those features.
std::vector<TrackRow> MaterialTracks(const wem::Document& document, u32 model, wem::ProfileId profile,
                                     u32 slot);

/// @p mesh's rows: the Alpha and Colour of every geoset it becomes (C7).
std::vector<TrackRow> GeosetTracks(const wem::Document& document, u32 model, u32 mesh);

/// @p record's switch rows (EDIT_MODE_PHYSICS_BAKE_DESIGN.md §5.3): a body's
/// Dynamic and Blend, a rig's Ragdoll now and Blend, a cloth's Active.
std::vector<TrackRow> PhysicsTracks(const wem::Document& document, u32 model, u32 record);

/// The IK group (EDIT_MODE_LIMB_IK_DESIGN.md §3.2) listed under each joint an
/// IK stage drives and under its goal and pole: the stage's weight, the goal's
/// move and turn, the pole's move, but for @p node's own. A row's target is
/// another node's: read the target, never the node it is listed under.
std::vector<TrackRow> IkTracks(const wem::Document& document, u32 model, u32 node);

/// The nodes `IkTracks` lists under @p node: the goal and pole of each IK
/// stage @p node is a joint or a control of, @p node aside.
std::vector<u32> IkGroupNodes(const wem::Document& document, u32 model, u32 node);

/// Every row of @p model: its nodes', its IK stages' weights, every material
/// set's, its meshes' and its physics records'.
std::vector<TrackRow> AllTracks(const wem::Document& document, u32 model);

/// The channel an events row names, which no channel carries: an event node's
/// firing times are not a channel but the clips' `ClipEvent`s at the node
/// (MDX KEVT), keys with no value (CURVE §4.11).
inline constexpr wem::Channel kEventsChannel = wem::Channel::Count;

/// Whether @p target is an events row's.
bool IsEventsTarget(const wem::TrackTarget& target);

/// @p node's events row: an event object's, or any node's that a clip fires an
/// event at. Not among `NodeTracks`, which are channels alone.
std::optional<TrackRow> EventTrack(const wem::Document& document, u32 model, u32 node);

/// The channels no row claims: listed under Other (§9.1), so nothing is hidden —
/// but a PopcornFX emitter's visibility, which the game never reads.
std::vector<u32> UnlistedChannels(const wem::Document& document, u32 model);

/// Whether two targets name the same track: kind, owner, `sub` and channel.
bool SameTarget(const wem::TrackTarget& a, const wem::TrackTarget& b);

/// The channel animating @p target, or null.
const wem::AnimChannel* FindChannel(const wem::Model& model, const wem::TrackTarget& target);

/// @p target's row, found among its owner's rows alone, or nothing for a
/// target no row names (an Other channel).
std::optional<TrackRow> RowOf(const wem::Document& document, u32 model, const wem::TrackTarget& target);

/// @p channel's row: its target's, or, for a channel no row names, one made
/// of the channel itself, named by `DescribeTarget` and sectioned as Other.
TrackRow RowOfChannel(const wem::Document& document, u32 model, const wem::AnimChannel& channel);

/// A target no row names, spelled out for the Other group.
std::string DescribeTarget(const wem::TrackTarget& target);

/// The clips of a model that key one channel, and how many keys each holds.
struct ChannelKeying {
    struct Clip {
        u32 clip = 0;
        u32 keys = 0;
    };
    /// Animations with a key inside their own window, in clip order.
    std::vector<Clip> animations;
    /// Global loops with any key, listed apart: they play under every animation.
    std::vector<Clip> loops;

    u32 Keys() const;
    bool Keyed() const {
        return !animations.empty() || !loops.empty();
    }
};

/// The clips of @p model keying @p channel, in any container. A key counts only
/// inside its clip's window, so an imported clip's bracket keys, which belong to
/// its neighbours, never count it.
ChannelKeying ClipsKeying(const wem::Document& document, u32 model, u32 channel);

} // namespace whiteout::flakes::edit
