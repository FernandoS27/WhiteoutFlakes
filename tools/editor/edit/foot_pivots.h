#pragma once

// ============================================================================
// Foot roll's pivots (EDIT_MODE_ANIMATION_NEXT_PLAN.md K6): where on the sole a
// planted foot turns about — its heel, its ball and its toe tip — found from
// the skin at rest and kept in the foot's own frame, so they ride the foot
// wherever a pose puts it. Device-free.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>

#include <map>
#include <optional>
#include <span>
#include <string>

namespace whiteout::flakes::edit {

enum class FootPivot : u8 { Heel, Ball, Toe };

/// The three points, in the End's frame at rest. None for a foot no vertex is
/// weighted to by half or more.
struct FootPivots {
    Vector3f heel{0, 0, 0};
    Vector3f ball{0, 0, 0};
    Vector3f toe{0, 0, 0};

    const Vector3f& at(FootPivot which) const {
        return which == FootPivot::Heel ? heel : which == FootPivot::Ball ? ball : toe;
    }
};

/// The pivots of the foot @p end of @p model (K6 step 1). Among the vertices
/// weighted half or more to the End and its Toe, at the lowest tenth of their
/// height: the rearmost and the foremost along the foot's line (ankle to Toe,
/// flat on the ground) are the heel and the toe tip; the ball is the Toe joint,
/// down on the sole, or 60 % of the way from heel to tip with no Toe.
std::optional<FootPivots> FootPivotsOf(const ::whiteout::models::wem::Document& document, u32 model, u32 end);

/// @p local, a point in the End's rest frame, where @p frames stand the End.
Vector3f PivotAt(const ::whiteout::models::wem::NodeTree& tree, std::span<const Matrix44f> frames, u32 end,
                 const Vector3f& local);

/// The Toe joint under @p end, or `kInvalidNode`.
u32 ToeOf(const ::whiteout::models::wem::NodeTree& tree, u32 end);

/// Per document, in a session slot (`EditSession::State`): which pivot each
/// foot rolls about, by its End's name, and each foot's pivots, found again
/// after a commit.
struct RollPivots {
    std::map<std::string, FootPivot> picked;
    u32 revision = ~0u;
    std::map<u32, std::optional<FootPivots>> found;

    const std::optional<FootPivots>& Of(const ::whiteout::models::wem::Document& document, u32 model, u32 end,
                                        u32 atRevision);
};

} // namespace whiteout::flakes::edit
