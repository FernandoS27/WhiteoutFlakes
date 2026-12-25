#pragma once

// ============================================================================
// The per-game features the viewer offers on top of a loaded model. Each is
// null when its format is compiled out, so a caller asks for the module —
// `if (auto* d3 = features.D3())` — instead of calling a stub that answers
// "no". game_features.cpp is the only C++ file in app/, documents/, features/
// and ui/ that tests a WDX_ENABLE_* flag.
// ============================================================================

#include "features/d2r_parts.h"
#include "features/d2r_wardrobe.h"
#include "features/d3_wardrobe.h"
#include "features/d4_actor.h"
#include "features/d4_wardrobe.h"
#include "features/face_preview.h"
#include "features/ow_parts.h"
#include "features/sc2_animation_files.h"
#include "features/wow_appearance.h"
#include "features/wow_wardrobe.h"

#include <array>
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

class GameFeatures {
public:
    GameFeatures(renderer::RenderService& service, io::LoadTaskRunner& tasks, DocumentManager& documents,
                 PlaybackController& playback, DocumentLoader& loader);

    /// Once a frame, before the interface is built and the scene ticked.
    void Update();

    WowAppearance* Wow() const {
        return wow_.get();
    }
    WowWardrobe* WowOutfit() const {
        return wowOutfit_.get();
    }
    D3Wardrobe* D3() const {
        return d3_.get();
    }
    Sc2AnimationFiles* Sc2() const {
        return sc2_.get();
    }
    D2rParts* D2r() const {
        return d2r_.get();
    }
    D2rWardrobe* D2rOutfit() const {
        return d2rOutfit_.get();
    }
    OwParts* Ow() const {
        return ow_.get();
    }
    D4Actor* D4() const {
        return d4_.get();
    }
    D4Wardrobe* D4Outfit() const {
        return d4Outfit_.get();
    }
    /// The games', each null where it is compiled out.
    std::array<Wardrobe*, 4> Wardrobes() const;
    /// The one whose player or mount the active tab shows; null for any other
    /// model.
    Wardrobe* Dressing() const;
    /// Warcraft III's and StarCraft II's faces; null without FrostFace.
    FacePreview* Face() const {
        return face_.get();
    }

private:
    std::unique_ptr<WowAppearance> wow_;
    std::unique_ptr<WowWardrobe> wowOutfit_;
    std::unique_ptr<D3Wardrobe> d3_;
    std::unique_ptr<Sc2AnimationFiles> sc2_;
    std::unique_ptr<D2rParts> d2r_;
    // After d2r_, which it asks for another clip.
    std::unique_ptr<D2rWardrobe> d2rOutfit_;
    std::unique_ptr<OwParts> ow_;
    std::unique_ptr<D4Actor> d4_;
    std::unique_ptr<D4Wardrobe> d4Outfit_;
    // After sc2_, which it asks for a model's face rig.
    std::unique_ptr<FacePreview> face_;
};

} // namespace whiteout::flakes
