#pragma once

// The Normals workspace's panel (EDIT_MODE_NORMALS_DESIGN.md §6.2), top down in
// order of use: what just happened, what is wrong, the verbs, a whole-model
// start, then the four jobs as cards with their status on the row.

namespace whiteout::flakes {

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

    UiContext& ctx_;
    NormalsOverlay& overlay_;
    bool open_[4] = {true, false, false, false};
};

} // namespace whiteout::flakes
