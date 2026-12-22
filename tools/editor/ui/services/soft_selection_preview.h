#pragma once

// ============================================================================
// The soft selection's preview (EDIT_MODE_MODELLING_DESIGN.md §5.8): what a
// transform of the selection would take with it, as the renderer's overlay
// colours it on the faces, edges and dots.
//
// Weighed by the calls a move is (edit/soft_selection.h), again only when the
// selection, the shape or a setting moved, and through a drag by the field the
// drag itself holds. The element overlay owns one and says when it shows.
// ============================================================================

#include "edit/soft_selection.h"
#include "whiteout/flakes/types.h"

#include <memory>
#include <vector>

namespace whiteout::flakes::renderer {
class RenderService;
}

namespace whiteout::flakes::edit {
struct ElementViews;
struct MoveDrag;
}

namespace whiteout::flakes::ui {

class SoftSelectionPreview {
public:
    /// Brought to @p scope's selection at @p level and the session's setting.
    /// @p drag is the move in flight, or null; @p hidden moves whenever what is
    /// hidden does. Nothing is shown unless @p shown.
    void Update(const edit::ElementScope& scope, edit::MeshLevel level, const edit::MoveDrag* drag, u32 hidden,
                bool shown);
    /// The weights onto the geosets of @p views' maps, made at @p maps: only
    /// what changed since the last call.
    void Publish(renderer::RenderService& service, u32 actor, const edit::ElementViews& views, u32 maps);
    /// They come off @p actor, and the next `Publish` sends all of them.
    void Unpublish(renderer::RenderService& service, u32 actor);

    /// Whether @p mesh has any weight to show.
    bool On(u32 mesh) const {
        return mesh < weights_.size() && !weights_[mesh].empty();
    }
    /// Points a move would take besides the selection's.
    u32 Reached() const {
        return reached_;
    }

private:
    std::vector<u64> KeyOf(const edit::ElementScope& scope, edit::MeshLevel level, u32 hidden, bool across) const;
    void Drop();

    std::shared_ptr<const edit::SoftField> field_;
    std::vector<u64> key_; ///< What `field_` was made of; empty for a drag's.
    edit::SoftSelection by_; ///< What `weights_` was weighed by.
    std::vector<std::vector<f32>> weights_; ///< Per mesh, per vertex of its view; empty for none.
    u32 reached_ = 0;
    u32 serial_ = 0; ///< Moves with `weights_`.
    u32 sentSerial_ = ~0u;
    u32 sentMaps_ = ~0u;
    std::vector<i32> sent_; ///< The geosets holding any.
};

} // namespace whiteout::flakes::ui
