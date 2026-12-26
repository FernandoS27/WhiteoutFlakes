#pragma once

// ============================================================================
// The Profiles workspace's edits: add a profile's material set, derived from one
// the document carries; delete one; make one the profile the session edits and
// draws; and convert a Reforged set to a Definitive one or back — each as one
// journal entry and its exact inverse.
//
// Device-free and UI-free, as material_edits.h is. The operations are WEM's own
// (`DeriveProfile`, `RemoveProfileSet`, `RenameProfile`) plus the two things
// none does: a derived set is drawn by every section its source draws, and a
// deleted set takes the material channels that animate it, and their keys,
// with it.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/anim/channel.h>
#include <whiteout/models/wem/anim/clip.h>
#include <whiteout/models/wem/diagnostics.h>
#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/profile.h>

#include <array>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

class EditSession;

/// The profiles the workspace offers, in the order its list shows them: the
/// Warcraft III profiles the editor edits, the two HD ones together, then
/// `Generic`, the neutral set a document can carry for glTF and every other
/// reader, then StarCraft II and Heroes.
inline constexpr std::array<wem::ProfileId, 6> kWorkspaceProfiles = {
    wem::ProfileId::Wc3Reforged, wem::ProfileId::Wc3Definitive, wem::ProfileId::Wc3Classic,
    wem::ProfileId::Generic,     wem::ProfileId::Sc2,           wem::ProfileId::Heroes};

bool WorkspaceProfile(wem::ProfileId profile);

/// Why a profile command is refused, or `None`.
enum class ProfileRefusal : u8 {
    None,
    /// Not one of `kWorkspaceProfiles`.
    OutOfScope,
    /// Add: the document carries it already.
    Carried,
    /// Delete, Make Active: the document does not carry it.
    NotCarried,
    /// Add: the profile to derive from is not carried.
    NoSource,
    /// Delete: it is the profile being edited.
    Active,
    /// Make Active: it already is.
    AlreadyActive,
    /// Make Active: EDIT_MODE §1.1 will not edit it — the document has no
    /// model, or a rig the view would have to retarget.
    NotEditable,
    /// Convert: the document carries no set of the same shading to rename.
    NoTwin,
};

/// The i18n key that says why; empty for `None`.
const char* ProfileRefusalKey(ProfileRefusal refusal);

/// The i18n key of a workspace profile's name.
const char* ProfileNameKey(wem::ProfileId profile);

ProfileRefusal CanAddProfile(const wem::Document& document, wem::ProfileId profile,
                             wem::ProfileId from);
ProfileRefusal CanRemoveProfile(const wem::Document& document, wem::ProfileId profile,
                                wem::ProfileId active);
ProfileRefusal CanActivateProfile(const wem::Document& document, wem::ProfileId profile,
                                  wem::ProfileId active);
ProfileRefusal CanConvertProfile(const wem::Document& document, wem::ProfileId profile);

/// The carried profile Convert would rename to @p profile: Reforged for
/// Definitive and Definitive for Reforged, which hold the same materials and
/// differ in the art tier they are read from; StarCraft II for Heroes and back,
/// one model for the other game (EDIT_MODE_SC2_PROFILE_PLAN.md S3.4).
/// `ProfileId::Count` for any other, and when that one is not carried.
wem::ProfileId ConvertSource(const wem::Document& document, wem::ProfileId profile);

/// One row of the workspace's list.
struct ProfileRow {
    wem::ProfileId profile = wem::ProfileId::Generic;
    bool carried = false;
    bool active = false;
    /// The document opens as it (`Document::defaultProfile`).
    bool isDefault = false;
    /// In the edited model's set.
    u32 materials = 0;
    /// The edited model's sections that draw in it.
    u32 sections = 0;
    /// The material channels that animate its set.
    u32 channels = 0;
};
std::vector<ProfileRow> ProfileRows(const wem::Document& document, u32 model, wem::ProfileId active);

// ---- The journal's entry ----------------------------------------------------------

/// Everything the three commands write, per model, captured whole: the sets,
/// every section's and node's profile mask and the channel table. A clip is mostly node
/// keys none of them touch, so of the sub-tracks only the material ones are
/// kept, each at its place in its container.
struct ProfileAxisState {
    struct Tracks {
        u32 clip = 0;
        u32 container = 0;
        std::vector<std::pair<u32, wem::SubTrack>> tracks; ///< Index in the container, the track.
    };
    struct ModelState {
        std::vector<wem::ProfileMaterialSet> sets;
        std::vector<std::vector<wem::ProfileMask>> masks; ///< Per mesh, per section.
        std::vector<wem::ProfileMask> nodeMasks;           ///< Per node.
        wem::AnimChannelTable channels;
    };
    std::vector<wem::ProfileId> profiles;
    wem::ProfileId defaultProfile = wem::ProfileId::Generic;
    wem::ProfileId assetProfile = wem::ProfileId::Count;
    /// Empty for Make Active, which writes no model.
    std::vector<ModelState> models;
    std::vector<Tracks> tracks;
};

enum class ProfileOp : u8 { None, Add, Remove, Activate, Convert };

struct ProfileEdit {
    ProfileOp op = ProfileOp::None;
    wem::ProfileId profile = wem::ProfileId::Generic;
    /// The session's profile either side of the step: what Make Active moves,
    /// and what Add and Delete leave where it was.
    wem::ProfileId activeBefore = wem::ProfileId::Generic;
    wem::ProfileId activeAfter = wem::ProfileId::Generic;
    ProfileAxisState before, after;
    /// Whether the main profile moved to another game, which converts every
    /// clip of another rule (WEM_ANIMATION_RUNTIME_DESIGN.md §3.7) and states
    /// every length in the new game's units.
    bool converts = false;
    /// The factor that move restated every length by; 1 for any other step.
    f32 rescale = 1.0f;
    /// Whether that move restated an explicit-bind rig with pivots, and
    /// whether the restatement inserted helpers, which moves node numbers.
    bool restatesRig = false;
    bool renumbersNodes = false;
    /// The whole document either side of a step that crosses games: a move
    /// of the main profile, or a set added from the other game's. A rescale
    /// run backwards would not come back byte-identical in float32
    /// (`SceneImageEdit`'s reason), and a crossing writes textures and
    /// channels the axis state does not hold. Null for every other step.
    std::shared_ptr<const wem::Document> imageBefore, imageAfter;

    bool empty() const {
        return op == ProfileOp::None;
    }
};

// ---- The commands -------------------------------------------------------------------

/// What a set added from the other game's makes, as the export's dialog asks
/// it: the baked maps; into Warcraft III HD the particle systems built as
/// PopcornFX; into StarCraft the model's effects as the `.m3` export makes them.
struct CrossingChoices {
    bool textures = true;
    /// Into StarCraft: the emitters and ribbons crossed.
    bool particles = true;
    /// Into StarCraft, with them: the PopcornFX effects fitted too.
    bool popcorn = true;
    /// Into StarCraft: the `.m3` export's `ChildModels` and `EventObjects`, by
    /// value (Particles each).
    u8 childModels = 1;
    u8 eventObjects = 1;
};

/// What makes one game's set out of the other's beyond the derive: the
/// export's own material crossing, which the host owns, since it bakes maps
/// and writes them beside the model (`CrossMaterialsToSc2`,
/// `CrossMaterialsToWc3`), and into Warcraft III HD its PopcornFX
/// (`AddSc2CornTwins`). False when it made nothing: a StarCraft set then
/// takes the blocks its derived materials export as, and a Warcraft III one
/// stays as derived, crossed by its export.
/// Given the set's profile, then the one it was derived from.
using MaterialCrossing = std::function<bool(wem::Document&, wem::ProfileId, wem::ProfileId, const CrossingChoices&,
                                            wem::Diagnostics&)>;

/// Whether a game's set of @p profile added from @p from starts at the
/// metallic-roughness materials no game's set holds (Diablo IV's, Overwatch's,
/// a `.glb`'s): @ref MaterialCrossing then makes its maps as the export does.
bool CrossesPbr(const wem::Document& document, wem::ProfileId profile, wem::ProfileId from);

/// Add: @p profile's set derived from @p from's in every model, drawn by every
/// section @p from draws, and declared. @p report receives what the derive
/// cost: it is always lossy, and a derive with forty notes is still a success.
/// A set added from the other game's holds none of that game's own node kinds
/// (`wem::CarriesNodeKind`): a Warcraft III emitter is not a StarCraft II node
/// until an export crosses it. A set added from the other game's goes through
/// @p crossing with @p choices; a StarCraft one is then edited through its
/// `.m3` blocks. Empty when refused.
ProfileEdit AddProfile(wem::Document& document, wem::ProfileId profile, wem::ProfileId from,
                       wem::ProfileId active, wem::Diagnostics* report = nullptr,
                       const MaterialCrossing* crossing = nullptr, const CrossingChoices& choices = {});

/// The host's half of the commands, in the session's slot (`EditSession::State`)
/// so the workspace and the command registry run the same one.
struct ProfileHooks {
    MaterialCrossing crossing;
};

/// Delete: @p profile's set gone from every model, with its bit on every
/// section and every channel that animated it, and the profile undeclared. The
/// document's default moves to @p active when it was the one deleted.
ProfileEdit RemoveProfile(wem::Document& document, wem::ProfileId profile, wem::ProfileId active,
                          wem::Diagnostics* report = nullptr);

/// Make Active: the session edits and draws @p profile, and the document names
/// it its default, so a saved `.wem` opens as what was being edited.
ProfileEdit ActivateProfile(wem::Document& document, wem::ProfileId profile, wem::ProfileId active,
                            wem::Diagnostics* report = nullptr);

/// Convert: `ConvertSource`'s set becomes @p profile's, in place and whole
/// (`wem::RenameProfile`): its materials, the nodes and sections in it and the
/// channels that animate it. Nothing is derived. The session follows when the
/// renamed profile was the one it edits. @p report receives what the other
/// game's file will not hold: Heroes' `MAT_` has no HDR environment terms, and
/// StarCraft II's export converts or refuses a `MADD`.
ProfileEdit ConvertProfile(wem::Document& document, wem::ProfileId profile, wem::ProfileId active,
                           wem::Diagnostics* report = nullptr);

/// Make Active without the workspace's refusals: @p profile becomes the main
/// profile, and when that moves the document to another game, in the same
/// entry, an explicit-bind rig is restated with pivots where @p profile edits
/// those (`wem::RetargetSkeleton`, as an export stages it), every clip of
/// another rule converts (`wem::ConvertClips`) and every length is restated in
/// the new game's units (`wem::RescaleDocument`). The textures stay where they
/// were read from (`Document::assetProfile`). Empty when the rig would not
/// restate.
ProfileEdit MakeMainProfile(wem::Document& document, wem::ProfileId profile, wem::ProfileId active,
                            wem::Diagnostics* report = nullptr);

/// Whether making @p profile the main profile restates @p document's rig: a
/// move to another game, one that edits pivots, of an explicit-bind rig. The
/// other way keeps the pivots, which StarCraft II edits as they are (D2).
bool MoveRestatesRig(const wem::Document& document, wem::ProfileId profile);

void Undo(wem::Document& document, const ProfileEdit& edit, u32 model);
void Redo(wem::Document& document, const ProfileEdit& edit, u32 model);

/// The journal cursor before the Make Active that moved the document from
/// @p profile to another game, when that is the last step applied (selections
/// aside): making @p profile active again is then its undo, which gives every
/// clip and length back exactly where a conversion back would not (§3.7).
/// `kNoMove` otherwise.
inline constexpr usize kNoMove = ~usize{0};
usize CursorBeforeMove(const EditSession& session, wem::ProfileId profile);

// ---- The view ---------------------------------------------------------------------

/// Make @p document — a scratch copy, never the buffer — drawable as
/// `DrawnProfile(active)`. A no-op for a Warcraft III profile. For `Generic`
/// the Reforged set is derived afresh from Generic's, over any Reforged set the
/// document carries beside it: the picture is of the set being edited, not of
/// another one that happens to be there. False when the derive failed.
bool StageDrawnSet(wem::Document& document, wem::ProfileId active,
                   wem::Diagnostics* report = nullptr);

} // namespace whiteout::flakes::edit
