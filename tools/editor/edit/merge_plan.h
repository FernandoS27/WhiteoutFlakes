#pragma once

// ============================================================================
// The Scene Merger's options (EDIT_MODE_SCENE_MERGER_DESIGN.md §9, §10): what
// the Merge Options window edits, the defaults it opens on, what it shows
// before the merge, and the merge itself.
//
// A plan is data. Our nodes, clips and slots are named, because the window is
// not modal and the model can change under it; the donor's are indices into
// the donor the window holds, which does not. Each choice says whether it is
// still the default, so a change of intent re-derives only what the hand left.
//
// One function resolves the visibility grid: the Visibility tab draws it, the
// merge writes it, and the Result preview runs the merge.
// ============================================================================

#include "edit/anim_transfer.h"
#include "edit/workshop_donor.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/scene_ops.h>
#include <whiteout/models/wem/skinning/mirror.h>

#include <map>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

namespace whiteout::flakes::edit {

struct SceneImageEdit; // scene_edits.h

/// What the merge brings, as a whole (§9.2): the defaults it governs.
enum class MergeIntent : u8 {
    Everything,     ///< Parts and animations.
    AnimationsOnly, ///< The donor's motion on our rig: Anim Transfer's case.
    PartsOnly,      ///< Every node and mesh, its global loops only.
};

/// How an `Into` bone or helper of the donor moves ours (§9.3.1).
enum class MergeMotion : u8 {
    Transfer, ///< Retargeted by the Anim Transfer bake.
    Pair,     ///< Its keys copied verbatim.
    None,     ///< Ours keeps its own.
};

/// What a use of a donor clip becomes (§9.4).
enum class ClipBecomes : u8 { New, Into, Skip };
/// The Animations tab's presets: what every row starts as.
enum class ClipPreset : u8 {
    StretchAndAdd, ///< Same-named into ours, stretched; the rest new.
    StretchOnly,   ///< Same-named into ours, stretched; the rest left behind.
    None,          ///< Every clip left behind.
};
enum class ClipFit : u8 {
    Stretch, ///< The donor's span over ours.
    AsIs,    ///< Its own times, from an offset; what runs past ours is cut.
};

/// A cell of the visibility grid (§9.5). `Policy` is a cell no override names.
enum class VisState : u8 { Policy, Own, Shown, Hidden, Follow };
enum class DonorVisPolicy : u8 {
    OwnClipsOnly, ///< Own where a donor clip lands, hidden elsewhere; shown if it brings none.
    Shown,
    Hidden,
};
enum class OursVisPolicy : u8 {
    AsInStand, ///< Held as our Stand shows it at its first frame.
    Shown,
    Hidden,
};

// Their names, as `scene_edit merge`'s plan reads and writes them.
inline const char* ToString(MergeIntent v) {
    constexpr const char* kNames[] = {"everything", "animations_only", "parts_only"};
    return static_cast<u32>(v) < 3 ? kNames[static_cast<u32>(v)] : "?";
}
inline const char* ToString(MergeMotion v) {
    constexpr const char* kNames[] = {"transfer", "pair", "none"};
    return static_cast<u32>(v) < 3 ? kNames[static_cast<u32>(v)] : "?";
}
inline const char* ToString(ClipBecomes v) {
    constexpr const char* kNames[] = {"new", "into", "skip"};
    return static_cast<u32>(v) < 3 ? kNames[static_cast<u32>(v)] : "?";
}
inline const char* ToString(ClipPreset v) {
    constexpr const char* kNames[] = {"stretch_and_add", "stretch_only", "none"};
    return static_cast<u32>(v) < 3 ? kNames[static_cast<u32>(v)] : "?";
}
inline const char* ToString(ClipFit v) {
    constexpr const char* kNames[] = {"stretch", "as_is"};
    return static_cast<u32>(v) < 2 ? kNames[static_cast<u32>(v)] : "?";
}
inline const char* ToString(DonorVisPolicy v) {
    constexpr const char* kNames[] = {"own_clips_only", "shown", "hidden"};
    return static_cast<u32>(v) < 3 ? kNames[static_cast<u32>(v)] : "?";
}
inline const char* ToString(OursVisPolicy v) {
    constexpr const char* kNames[] = {"as_in_stand", "shown", "hidden"};
    return static_cast<u32>(v) < 3 ? kNames[static_cast<u32>(v)] : "?";
}

struct MergeNodeChoice {
    wem::MergeNodeAction action = wem::MergeNodeAction::Add;
    /// Our node an `Into` becomes, by name.
    std::string into;
    /// Our node it hangs from, by name; empty keeps its own (a root: the group).
    std::string parent;
    MergeMotion motion = MergeMotion::Transfer;
    bool keepName = false;
    /// A camera's Add as helper.
    bool asHelper = false;
    /// Why a default `Into` was chosen: the equivalence's tier.
    NodeMatch tier = NodeMatch::None;
    bool byDefault = true;

    template <class V>
    void reflect(V& v) {
        v.field("action", action);
        v.field("into", into);
        v.field("parent", parent);
        v.field("motion", motion);
        v.field("keepName", keepName);
        v.field("asHelper", asHelper);
        v.field("byDefault", byDefault);
    }
};

struct MergeMeshChoice {
    bool bring = true;
    bool byDefault = true;

    template <class V>
    void reflect(V& v) {
        v.field("bring", bring);
        v.field("byDefault", byDefault);
    }
};

struct MergeSlotChoice {
    /// The slot of ours its sections draw with, by name; empty brings its own.
    std::string into;
    bool byDefault = true;

    template <class V>
    void reflect(V& v) {
        v.field("into", into);
        v.field("byDefault", byDefault);
    }
};

/// One use of a donor clip: a row of the Animations tab. A clip can be used
/// twice ("Duplicate row").
struct MergeClipUse {
    u32 donorClip = wem::kInvalidIndex; ///< Donor document index.
    ClipBecomes becomes = ClipBecomes::New;
    /// New: its name in ours.
    std::string name;
    /// Into: our clip, by name.
    std::string into;
    ClipFit fit = ClipFit::Stretch;
    /// As is: where the donor's first frame lands in ours, in seconds.
    f32 offset = 0.0f;
    bool reverse = false;
    bool mirror = false;
    wem::skinning::MirrorAxis axis = wem::skinning::MirrorAxis::Y;
    bool byDefault = true;

    template <class V>
    void reflect(V& v) {
        v.field("donorClip", donorClip);
        v.field("becomes", becomes);
        v.field("name", name);
        v.field("into", into);
        v.field("fit", fit);
        v.field("offset", offset);
        v.field("reverse", reverse);
        v.field("mirror", mirror);
        v.field("axis", axis);
        v.field("byDefault", byDefault);
    }
};

/// A row of the visibility grid: a mesh or a node with a visibility, ours or
/// the donor's, by its index in its own model.
struct VisKey {
    bool donor = false;
    bool mesh = false;
    u32 index = wem::kInvalidIndex;
    auto operator<=>(const VisKey&) const = default;
};

/// A column: one of our clips, by index, or a use that lands as a new clip.
struct VisColumn {
    bool isNew = false;
    u32 index = wem::kInvalidIndex;
    auto operator<=>(const VisColumn&) const = default;
};

struct VisOverride {
    VisState state = VisState::Policy;
    VisKey follow;
};

struct MergePlan {
    MergeIntent intent = MergeIntent::Everything;
    /// The group's helper, and the prefix of every name added.
    std::string group;
    /// Our node the group's helper hangs from, by name; empty for the origin.
    std::string attachTo;
    bool matchUnits = true;
    /// Skip a bone or helper nothing brought uses.
    bool skipUnused = true;
    /// Remove our animations no donor clip lands on (Anim Transfer's Replace).
    bool clearUnfed = false;
    /// What the clips the hand left default to (Parts only leaves them all).
    ClipPreset clipPreset = ClipPreset::StretchAndAdd;
    wem::ProfileId profile = wem::ProfileId::Wc3Reforged;
    /// The equivalence's hand picks, Anim Transfer's shape: our node's name,
    /// the donor node that drives it.
    std::vector<std::pair<std::string, u32>> manual;
    /// The bake's settings for Transfer motion.
    AnimTransferOptions transfer;
    std::vector<MergeNodeChoice> nodes;   ///< Per donor node.
    std::vector<MergeMeshChoice> meshes;  ///< Per donor mesh.
    std::vector<MergeSlotChoice> slots;   ///< Per donor material slot.
    std::vector<MergeClipUse> clips;      ///< The uses, in the tab's order.
    std::vector<u8> loops;                ///< Per donor document clip: a global loop brought.
    DonorVisPolicy donorInOurs = DonorVisPolicy::OwnClipsOnly;
    OursVisPolicy oursInDonor = OursVisPolicy::AsInStand;
    std::map<std::pair<VisKey, VisColumn>, VisOverride> overrides;

    /// What an agent reads and patches (MCP_NEXT_PLAN.md 5.8): every choice but
    /// the hand picks, the bake's settings and the visibility overrides.
    template <class V>
    void reflect(V& v) {
        v.field("intent", intent);
        v.field("group", group);
        v.field("attachTo", attachTo);
        v.field("matchUnits", matchUnits);
        v.field("skipUnused", skipUnused);
        v.field("clearUnfed", clearUnfed);
        v.field("clipPreset", clipPreset);
        v.field("profile", profile);
        v.field("nodes", nodes);
        v.field("meshes", meshes);
        v.field("slots", slots);
        v.field("clips", clips);
        v.field("donorInOurs", donorInOurs);
        v.field("oursInDonor", oursInDonor);
    }
};

/// The plan @p intent opens on for @p donor's model @p from merged into our
/// @p model (§9.3-§9.5). @p keep, when given, is a plan whose hand-made
/// choices stay.
MergePlan DefaultMergePlan(const wem::Document& ours, u32 model, const DonorModel& donor, MergeIntent intent,
                           const MergePlan* keep = nullptr);

/// Every animation row of @p plan set again by @p preset, hand choices
/// included, one row per donor clip (all left behind under Parts only); the
/// global loops stay as they are.
void ApplyClipPreset(const wem::Document& ours, u32 model, const DonorModel& donor, MergePlan& plan,
                     ClipPreset preset);

/// Our node named @p name in @p model, or `kInvalidNode`.
u32 OurNodeNamed(const wem::Model& model, const std::string& name);
/// Our clip of @p model named @p name, or `kInvalidIndex`.
u32 OurClipNamed(const wem::Document& document, u32 model, const std::string& name);

// ---- The visibility grid (§9.5) -------------------------------------------------

struct VisRow {
    VisKey key;
    std::string name;
    wem::NodeKind kind = wem::NodeKind::Helper; ///< For a node row.
    /// Why its cells cannot be set: a global loop drives it. Null when they can.
    const char* disabled = nullptr;
    std::string loop;
};

struct VisCell {
    VisState state = VisState::Own; ///< Never `Policy`: what the cell resolves to.
    bool overridden = false;
    VisKey follow;
};

struct VisibilityGrid {
    std::vector<VisRow> rows;
    std::vector<VisColumn> columns;
    std::vector<std::string> columnNames;
    /// Per column, whether a donor clip lands in it (our clip, an Into).
    std::vector<u8> fed;
    std::vector<VisCell> cells; ///< Row-major.

    const VisCell& at(u32 row, u32 column) const {
        return cells[row * columns.size() + column];
    }
};

/// What @p plan shows: our meshes and visible nodes, then the donor's it
/// brings; our animations, then the uses landing as new clips.
VisibilityGrid ResolveVisibility(const wem::Document& ours, u32 model, const DonorModel& donor,
                                 const MergePlan& plan);

// ---- Before the merge (§9.6) ------------------------------------------------------

enum class MergeWarningKind : u8 {
    Stale,       ///< A name of ours the plan holds is gone.
    PairBind,    ///< A pair whose binds differ: verbatim keys point elsewhere.
    Overwrites,  ///< Our motion replaced in a clip of ours.
    Conflict,    ///< Two uses land on one clip of ours and both move our nodes.
    Cut,         ///< As is runs past our clip's end.
    LoopDriven,  ///< Visibility a loop drives.
    ByName,      ///< An attachment or event merged into ours by name.
    Portrait,    ///< A camera becomes the model's portrait camera.
    Refused,     ///< The materials cannot be merged.
    /// StarCraft II and Heroes (EDIT_MODE_SC2_SCENE_TOOLS_DESIGN.md §5.4):
    EmittersAsHelpers, ///< Warcraft III emitters arrive as helpers; `amount` of them.
    MaddConverted,     ///< Heroes materials become standard ones; `amount` of them.
    PhysicsCarried,    ///< Its physics, game stages and track sets come too.
    PhysicsLeft,       ///< Its physics and pose stages stay behind.
    RigMismatch,       ///< The two rigs differ: refused.
};

struct MergeWarning {
    MergeWarningKind kind = MergeWarningKind::Stale;
    /// The row: a donor node, a use or a row of the grid, as @ref kind says.
    u32 row = wem::kInvalidIndex;
    std::string name;
    f32 amount = 0.0f;
    bool use = false; ///< Stale: @ref row is a use's, not a node's.
};

struct MergeReview {
    u32 nodesAdded = 0;
    u32 nodesInto = 0;
    u32 nodesSkipped = 0;
    u32 meshes = 0;
    u32 clipsNew = 0;
    u32 clipsInto = 0;
    u32 clipsSkipped = 0;
    u32 loops = 0;
    /// Cells the policies set, and the overrides.
    u32 hiddenByPolicy = 0;
    u32 overrides = 0;
    std::vector<MergeWarning> warnings;
    bool refused = false;
};

MergeReview ReviewMergePlan(const wem::Document& ours, u32 model, const DonorModel& donor, const MergePlan& plan);

// ---- The merge (§10.3) --------------------------------------------------------------

struct MergeOutcome {
    bool ok = false;
    /// A localisation key when nothing was merged.
    const char* refusal = nullptr;
    wem::MergeResult parts;
    /// Per use: the clip of ours it landed on, or `kInvalidIndex`.
    std::vector<u32> landed;
    u32 transferredKeys = 0;
    u32 visibilityKeys = 0;
    u32 removed = 0;
    /// Heroes materials made standard on the way into a StarCraft II model.
    u32 maddConverted = 0;
};

/// @p plan run on @p ours: every step of §10.3, the visibility last. With
/// @p onlyUse, the one use the Result preview plays and no other.
MergeOutcome ApplyMergePlanTo(wem::Document& ours, u32 model, const DonorModel& donor, const MergePlan& plan,
                              std::optional<u32> onlyUse = std::nullopt);

/// The same as one journal entry: an image of the whole document either side.
SceneImageEdit ApplyMergePlan(wem::Document& document, u32 model, const DonorModel& donor, const MergePlan& plan,
                              MergeOutcome* outcome = nullptr);

} // namespace whiteout::flakes::edit
