#pragma once

// ============================================================================
// Preview's wardrobe for a Diablo II Resurrected player character
// (features/wardrobe.h). Four places show: head, body armour and the hands.
//
// An item is geometry the character is put together with, so one takes the old
// one's place once it is read, as Diablo IV's do; an armour, a colour and a
// stance are told to the character that is there. A monster or a mercenary has
// the Parts popup instead (features/d2r_parts.h).
//
// Abstract so a build without Diablo II Resurrected has no implementation to
// link: MakeD2rWardrobe returns null there.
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

class D2rParts;
class DocumentLoader;
class DocumentManager;
class PlaybackController;

class D2rWardrobe : public Wardrobe {
public:
    /// The Diablo II Resurrected profile's install settings are being
    /// re-applied: what was read is of the old install.
    virtual void OnProfileApplying() = 0;
};

/// Null without Diablo II Resurrected support. @p parts, which plays the
/// character's clips, outlives it.
std::unique_ptr<D2rWardrobe> MakeD2rWardrobe(renderer::RenderService& service, io::LoadTaskRunner& tasks,
                                             DocumentManager& documents, PlaybackController& playback,
                                             DocumentLoader& loader, D2rParts* parts);

} // namespace whiteout::flakes
