#pragma once

// The Normals workspace's panel (EDIT_MODE_NORMALS_DESIGN.md §6.2), top down in
// order of use: what just happened, then the four jobs as sections with their
// status on the row: what is wrong, smoothing, the normals, the tangents.

#include "edit/normal_edits.h"

#include <vector>

namespace whiteout::flakes {

namespace edit {
class EditSession;
struct NormalsViewOptions;
}
struct UiContext;
class NormalsOverlay;
namespace shots {
struct NormalsShots;
}

class NormalsPanel {
public:
    NormalsPanel(UiContext& ctx, NormalsOverlay& overlay);

    void Build();

private:
    friend struct shots::NormalsShots;

    void BuildHeader(edit::EditSession& session, const edit::NormalsStatus& status);
    void BuildCheck(edit::NormalsViewOptions& options, const std::vector<edit::NormalsProblem>& rows);
    void BuildSmooth(edit::NormalsViewOptions& options, const edit::NormalsStatus& status);
    void BuildNormals(edit::NormalsViewOptions& options, const edit::NormalsStatus& status);
    void BuildTangents(const edit::NormalsStatus& status, const std::vector<edit::NormalsProblem>& rows);

    UiContext& ctx_;
    NormalsOverlay& overlay_;
};

} // namespace whiteout::flakes
