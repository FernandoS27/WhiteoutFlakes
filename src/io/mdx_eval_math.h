#pragma once

// ============================================================================
// The arithmetic `MdxHierarchy` poses a Warcraft III model with. It lives in
// WhiteoutLib now (`wem/anim/mdx_math.h`, `wem/anim/curves.h`) so the editor's
// sampler and the library's `Animator` read the renderer's own copy; this
// header keeps the renderer's names.
// ============================================================================

#include <whiteout/models/wem/anim/curves.h>
#include <whiteout/models/wem/anim/mdx_math.h>
#include "whiteout/flakes/types.h"

namespace whiteout::flakes::io {

using ::whiteout::models::wem::BezierInterp;
using ::whiteout::models::wem::ComposedNode;
using ::whiteout::models::wem::ComposeNode;
using ::whiteout::models::wem::FindBracket;
using ::whiteout::models::wem::FrameFromSkin;
using ::whiteout::models::wem::HermiteInterp;
using ::whiteout::models::wem::KeyBracket;
using ::whiteout::models::wem::kMdxDontInheritRotation;
using ::whiteout::models::wem::kMdxDontInheritScaling;
using ::whiteout::models::wem::kMdxDontInheritTranslation;
using ::whiteout::models::wem::SkinFromFrame;
using ::whiteout::models::wem::Wc3Slerp;
using ::whiteout::models::wem::Wc3Squad;

} // namespace whiteout::flakes::io
