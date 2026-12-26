#pragma once

// ============================================================================
// A game's model file as the bones a face binds to (bind_model.h): each node in
// its game's own axes and unit, framed where the mesh is bound to it. What a
// face written beside an exported model is carried from and to.
// ============================================================================

#include "face/bind_model.h"

namespace whiteout::mdx {
struct Model;
}
#if WDX_ENABLE_M3
namespace whiteout::m3 {
struct Model;
}
#endif

namespace whiteout::flakes::face {

/// The nodes of a Warcraft III model in object-id order, framed as `BPOS`
/// frames them: the identity at the pivot where it states none.
BindModel Warcraft3Frames(const mdx::Model& model);

#if WDX_ENABLE_M3
/// The bones of a StarCraft II model, framed by the inverse of `IREF`, which is
/// where the mesh is bound and what an export writes as the bind. The BONE
/// values are another pose, often far from it: they are `unkeyed` here.
BindModel StarCraft2Frames(const m3::Model& model);
#endif

} // namespace whiteout::flakes::face
