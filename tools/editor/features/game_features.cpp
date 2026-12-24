#include "features/game_features.h"

namespace whiteout::flakes {

// A compiled-out feature has no implementation file in the build (CMake lists
// each under its flag), so its factory is defined here instead and makes nothing.
#if !WDX_ENABLE_M2
std::unique_ptr<WowAppearance> MakeWowAppearance(renderer::RenderService&, DocumentManager&, DocumentLoader&) {
    return nullptr;
}
#endif
#if !WDX_ENABLE_D3
std::unique_ptr<D3Wardrobe> MakeD3Wardrobe(renderer::RenderService&, io::LoadTaskRunner&, DocumentManager&,
                                           DocumentLoader&) {
    return nullptr;
}
#endif
#if !WDX_ENABLE_D2R
std::unique_ptr<D2rParts> MakeD2rParts(renderer::RenderService&, DocumentManager&, DocumentLoader&,
                                       PlaybackController&) {
    return nullptr;
}
#endif
#if !WDX_ENABLE_OVERWATCH
std::unique_ptr<OwParts> MakeOwParts(renderer::RenderService&, DocumentManager&) {
    return nullptr;
}
#endif
#if !WDX_ENABLE_D4
std::unique_ptr<D4Actor> MakeD4Actor(renderer::RenderService&, DocumentManager&, PlaybackController&) {
    return nullptr;
}
std::unique_ptr<D4Wardrobe> MakeD4Wardrobe(renderer::RenderService&, io::LoadTaskRunner&, DocumentManager&,
                                           PlaybackController&, DocumentLoader&) {
    return nullptr;
}
#endif
#if !WDX_ENABLE_M3
std::unique_ptr<Sc2AnimationFiles> MakeSc2AnimationFiles(renderer::RenderService&, DocumentManager&,
                                                         PlaybackController&) {
    return nullptr;
}
#endif
#if !WDX_HAVE_FACE
std::unique_ptr<FacePreview> MakeFacePreview(renderer::RenderService&, io::LoadTaskRunner&, DocumentManager&,
                                             PlaybackController&, Sc2AnimationFiles*) {
    return nullptr;
}
#endif

GameFeatures::GameFeatures(renderer::RenderService& service, io::LoadTaskRunner& tasks, DocumentManager& documents,
                           PlaybackController& playback, DocumentLoader& loader)
    : wow_(MakeWowAppearance(service, documents, loader)),
      d3_(MakeD3Wardrobe(service, tasks, documents, loader)),
      sc2_(MakeSc2AnimationFiles(service, documents, playback)),
      d2r_(MakeD2rParts(service, documents, loader, playback)),
      ow_(MakeOwParts(service, documents)),
      d4_(MakeD4Actor(service, documents, playback)),
      d4Outfit_(MakeD4Wardrobe(service, tasks, documents, playback, loader)),
      face_(MakeFacePreview(service, tasks, documents, playback, sc2_.get())) {}

void GameFeatures::Update() {
    if (d4Outfit_)
        d4Outfit_->Update();
}

} // namespace whiteout::flakes
