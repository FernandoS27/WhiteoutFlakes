#include "renderer/profiles/diablo4/d4_actor_appearance.h"

#include <whiteout/sno/d4/player.h>

namespace whiteout::flakes::renderer::profiles::diablo4 {

D4ActorAppearance D4ActorAppearance::Off() {
    D4ActorAppearance a;
    a.dye.fill(Vector4f{0.0f, 0.0f, 0.0f, 1.0f});
    a.dye[0].w = 0.0f;
    return a;
}

D4ActorAppearance D4ActorAppearance::FromDye(const sno::d4::Dye& dye) {
    D4ActorAppearance a;
    a.dye = dye.colors;
    a.roughness[0] = {dye.roughness[0], dye.roughness[1], dye.roughness[2], dye.roughness[3]};
    a.roughness[1] = {dye.roughness[4], dye.roughness[5], dye.roughness[6], dye.roughness[7]};
    return a;
}

} // namespace whiteout::flakes::renderer::profiles::diablo4
