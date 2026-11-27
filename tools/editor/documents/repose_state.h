#pragma once

// ============================================================================
// Reposing's per-document state (EDIT_MODE_REPOSING_DESIGN.md): the pending pose's
// options and report, and the T-Pose tool inside it.
//
// `DocumentState::repose` points at one; a file includes this to read it.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/profile.h>
#include <whiteout/models/wem/rigging/rebind.h>
#include <whiteout/models/wem/rigging/tpose.h>
#include <optional>
#include <string>
#include <vector>

namespace whiteout::flakes {

/// The T-Pose tool inside Reposing (EDIT_MODE_REPOSING_DESIGN.md §6.1): the
/// solver's rules, its twin, its last solve and what it scored. The pose the
/// solve writes is the pending repose, on the document.
struct TPoseTool {
    /// Every rule on, the spine and head and the fingers among them
    /// (EDIT_MODE_TPOSE_NEXT_PLAN.md Q2, Q3). The canon is HD's relaxed A
    /// (R§2); a strict T is one button away.
    ::whiteout::models::wem::TPoseRules rules;
    /// The pose measured against the twin, or the canon where there is none
    /// (`MeasureTPose`): what the panel lists as still off. Taken by a solve,
    /// and once taken measured again whenever what it read moved (`scoredAt`).
    std::optional<::whiteout::models::wem::TPoseScore> score;
    /// The last solve, for the panel's rows. The turns themselves are in the
    /// document.
    ::whiteout::models::wem::TPoseResult solved;
    /// What @ref solved was solved on. The rows name nodes and describe one
    /// solve, so a journal step or a renumbering drops them
    /// (`EditService::RefreshTPoseTool`).
    struct SolvedAt {
        u64 session = ~0ull;
        u32 steps = ~0u;
        u32 numbering = ~0u;
        bool operator==(const SolvedAt&) const = default;
    };
    SolvedAt solvedAt;
    /// What @ref score was measured on: the pose, the rules and the twin.
    struct ScoredAt {
        u64 session = ~0ull;
        u32 revision = ~0u;
        u32 steps = ~0u;
        ::whiteout::models::wem::TPoseRules rules;
        u32 twin = ~0u;
        bool operator==(const ScoredAt&) const = default;
    };
    ScoredAt scoredAt;
    /// Moved whenever @ref twin does.
    u32 twinSerial = 0;
    /// R§3.0: the HD twin of a DE unit, read at its bind — the bone directions
    /// the solve takes as targets for every role the twin has. Found by key
    /// from the install once per document (`EditService::FindTPoseTwin`), or
    /// picked from disk; the state is the document's, so it goes with it.
    std::optional<::whiteout::models::wem::RigDirections> twin;
    /// What the panel calls it: "hd footman", or the file picked.
    std::string twinName;
    enum class TwinFrom : u8 { None, Install, Picked, Itself };
    TwinFrom twinFrom = TwinFrom::None;
    /// The key the install lookup last ran for, so it runs once.
    std::string twinLookedUpFor;
};

/// What the Nodes workspace's Reposing mode is showing about this document's
/// pending repose (EDIT_MODE_REPOSING_DESIGN.md §3-§6). Viewer state, never
/// saved: the pose ITSELF is the document's (`Model::tPose`).
///
/// Per document, for the reason `DocumentState::edit` is: the rules, the rows
/// and the report all describe ONE model, and a footman's report shown over a
/// paladin is a different model's answer. Held here rather than on the service
/// so that switching tabs switches them together with everything else.
struct ReposeState {
    /// Armed: every gesture writes the pose, and the mesh wears it.
    bool open = false;
    /// Space held while armed: the rest shown for comparison and no gesture
    /// taken. Set every frame by the key, never stored.
    bool comparing = false;
    /// A limb, or a node moved or turned freely, takes its mirror partner along
    /// (§4); a chain and the Body have none. Off until asked for, so a drag
    /// here moves what the same drag moves in Animations.
    bool mirrorDrag = false;
    /// The T-pose design's Q3: whether "Make this the rest pose" also puts the
    /// figure on the grid. A switch beside the report, off.
    bool snapToGrid = false;
    /// D§5.5: fit each vertex to the frames instead of skinning it once.
    /// Off, because it moves the rest mesh itself by up to 4% of the model.
    bool favourAnimations = false;
    /// Q3, §5.3: the clips play as before (off), or take the change and play
    /// the pose too. One choice per press.
    bool takeTheChange = false;
    /// What "Make this the rest pose" would do, shown before it runs: a dry
    /// run, empty while the pose moves nothing (`EditService::RefreshReposeReport`).
    std::optional<::whiteout::models::wem::RebindResult> report;
    /// What the report was run against: the session, its revision and step
    /// serial, and the options that change a re-bind. A mismatch runs it
    /// again; nothing else does.
    struct ReportKey {
        u64 session = ~0ull;
        u32 revision = ~0u;
        u32 steps = ~0u;
        bool grid = false;
        bool favour = false;
        bool carry = false;
        bool operator==(const ReportKey&) const = default;
    };
    ReportKey reportKey;
    /// A dry run is on the task thread: the panel says so in the report's place.
    bool measuring = false;
    /// A gesture is live: it writes the pose every frame and commits at its
    /// end, so no dry run copies it half-way. Set by the Nodes overlay.
    bool gesturing = false;
    /// From a clip (§6.2): the clip and the millisecond the panel points at,
    /// and the nodes the last take left at their rest scale. The pick is of the
    /// buffer's clip numbering at @ref clipNumbering, and dropped when it moves.
    u32 clip = ::whiteout::models::wem::kInvalidIndex;
    u32 clipMs = 0;
    u32 clipNumbering = 0;
    std::vector<u32> clipScaled;
    /// The T-Pose tool's own state.
    TPoseTool tpose;
};

} // namespace whiteout::flakes
