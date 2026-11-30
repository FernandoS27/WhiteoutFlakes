#pragma once

// The Normals workspace's ribbon groups (EDIT_MODE_NORMALS_DESIGN.md §6.1),
// ordered by use -- Select, Smooth, Normals, Tangents, Check -- so a narrow
// window folds Check and Tangents first. Each button runs the command its key
// runs, through the overlay, and its tooltip names the key.

namespace whiteout::flakes {

struct UiContext;
class NormalsOverlay;

class NormalsRibbon {
public:
    NormalsRibbon(UiContext& ctx, NormalsOverlay& overlay);

    void Build();

private:
    void BuildSelect();
    void BuildSmooth();
    void BuildNormals();
    void BuildTangents();
    void BuildCheck();

    UiContext& ctx_;
    NormalsOverlay& overlay_;
};

} // namespace whiteout::flakes
