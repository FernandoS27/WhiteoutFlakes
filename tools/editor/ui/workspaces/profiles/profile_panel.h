#pragma once

// ============================================================================
// The Profiles workspace's right-edge panel: the three profiles the editor
// offers, which of them the model carries and which one it is edited as, and
// the selected one's facts and commands. The ribbon's Profiles group runs the
// same commands on the same row.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/profile.h>

namespace whiteout::flakes {

struct UiContext;

namespace edit {
class EditSession;
}

class ProfilePanel {
public:
    explicit ProfilePanel(UiContext& ctx);

    void Build();

    /// The row the commands act on: the one picked, or the active profile until
    /// one is.
    ::whiteout::models::wem::ProfileId Selected(const edit::EditSession& session) const;
    /// What Add derives from: the one picked in the panel while the model still
    /// carries it, and the active profile otherwise.
    ::whiteout::models::wem::ProfileId DeriveSource(const edit::EditSession& session) const;
    void Select(::whiteout::models::wem::ProfileId profile) {
        selected_ = profile;
    }
    /// Add @p profile derived from @p from. Where the crossing bakes it first
    /// asks, as the export's dialog does: into Warcraft III HD from StarCraft,
    /// whether to bake the maps and build the particles as PopcornFX; into
    /// StarCraft from Warcraft III, whether to bake the maps.
    void RequestAdd(::whiteout::models::wem::ProfileId profile, ::whiteout::models::wem::ProfileId from);

private:
    void BuildList(edit::EditSession& session);
    void BuildDetails(edit::EditSession& session);
    /// What the selected profile leaves out: each mesh and node with the arrow
    /// that shows it and the button that adds it.
    void BuildLeftOut(edit::EditSession& session);
    void BuildCrossPopup(edit::EditSession& session);

    UiContext& ctx_;
    ::whiteout::models::wem::ProfileId selected_ = ::whiteout::models::wem::ProfileId::Count;
    ::whiteout::models::wem::ProfileId from_ = ::whiteout::models::wem::ProfileId::Count;
    // The Add the popup asks about, and its answers so far.
    bool crossRequested_ = false;
    ::whiteout::models::wem::ProfileId crossProfile_ = ::whiteout::models::wem::ProfileId::Count;
    ::whiteout::models::wem::ProfileId crossFrom_ = ::whiteout::models::wem::ProfileId::Count;
    bool crossTextures_ = true;
    bool crossParticles_ = true;
    // StarCraft from Warcraft III: the PopcornFX fit, and the `.m3` export's
    // `ChildModels` and `EventObjects` by value, as Settings keeps them.
    bool crossPopcorn_ = true;
    int crossChildren_ = 2;
    int crossEvents_ = 1;
    // An Add that writes beside a model with no folder: made once the Save it
    // asked for has given the model one, dropped when the Save was cancelled.
    bool addAfterSave_ = false;
    bool savedTextures_ = false;
    bool savedParticles_ = false;
    bool savedPopcorn_ = false;
    int savedChildren_ = 0;
    int savedEvents_ = 0;
};

} // namespace whiteout::flakes
