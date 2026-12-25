#pragma once

// ============================================================================
// Preview's wardrobe for a Diablo III player character (features/wardrobe.h),
// and its ragdoll.
//
// A `.app` ships every armour variant at once for the game to pick between, and
// a helm, shoulders and weapons are models of their own on its bones, so a
// change restyles the actor where it stands. The looks are io::D3ItemRegistry's,
// by the game's own transmog rule (D3WardrobeCatalog); a storage without its
// tables has the meshes of the character to choose from instead (Options).
//
// Abstract so a build without `.acr` support has no implementation to link:
// MakeD3Wardrobe returns null there.
// ============================================================================

#include "features/wardrobe.h"

#include <memory>

namespace whiteout::flakes::io {
class LoadTaskRunner;
}
namespace whiteout::flakes::renderer {
class RenderService;
}

namespace whiteout::flakes {

class DocumentLoader;
class DocumentManager;
class PlaybackController;

class D3Wardrobe : public Wardrobe {
public:
    /// The Diablo III profile's install settings are being re-applied: what was
    /// read is of the old install.
    virtual void OnProfileApplying() = 0;

    // ---- Ragdoll ----
    //
    // D3 has no model-level "collapse now": the client builds the rig on a
    // gameplay event and stops the actor animating in the same call. Nothing in
    // a model file carries that event, so the host supplies it.
    /// Whether the focus actor has a rig that could collapse at all.
    virtual bool HasRagdoll() const = 0;
    virtual bool Ragdoll() const = 0;
    virtual void SetRagdoll(bool on) = 0;
};

/// Null without `.acr` support.
std::unique_ptr<D3Wardrobe> MakeD3Wardrobe(renderer::RenderService& service, io::LoadTaskRunner& tasks,
                                           DocumentManager& documents, PlaybackController& playback,
                                           DocumentLoader& loader);

} // namespace whiteout::flakes
