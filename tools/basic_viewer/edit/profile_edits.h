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
#include <utility>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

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
    /// clip of another rule (WEM_ANIMATION_RUNTIME_DESIGN.md §3.7): the clips
    /// are then kept whole on both sides, and put back before the axis state,
    /// whose material tracks go back by their places in them.
    bool converts = false;
    std::vector<wem::Clip> clipsBefore, clipsAfter;

    bool empty() const {
        return op == ProfileOp::None;
    }
};

// ---- The commands -------------------------------------------------------------------

/// Add: @p profile's set derived from @p from's in every model, drawn by every
/// section @p from draws, and declared. @p report receives what the derive
/// cost: it is always lossy, and a derive with forty notes is still a success.
/// Empty when refused.
ProfileEdit AddProfile(wem::Document& document, wem::ProfileId profile, wem::ProfileId from,
                       wem::ProfileId active, wem::Diagnostics* report = nullptr);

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
/// profile, and when that moves the document to another game every clip of
/// another rule converts (`wem::ConvertClips`) in the same entry. What Make
/// Active does once it has said yes, and what StarCraft II editing will offer.
ProfileEdit MakeMainProfile(wem::Document& document, wem::ProfileId profile, wem::ProfileId active,
                            wem::Diagnostics* report = nullptr);

void Undo(wem::Document& document, const ProfileEdit& edit, u32 model);
void Redo(wem::Document& document, const ProfileEdit& edit, u32 model);

// ---- The view ---------------------------------------------------------------------

/// Make @p document — a scratch copy, never the buffer — drawable as
/// `DrawnProfile(active)`. A no-op for a Warcraft III profile. For `Generic`
/// the Reforged set is derived afresh from Generic's, over any Reforged set the
/// document carries beside it: the picture is of the set being edited, not of
/// another one that happens to be there. False when the derive failed.
bool StageDrawnSet(wem::Document& document, wem::ProfileId active,
                   wem::Diagnostics* report = nullptr);

} // namespace whiteout::flakes::edit
