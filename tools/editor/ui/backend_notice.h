#pragma once

// ============================================================================
// What the viewer says when the graphics backend in Preferences did not work
// and it opened on another: which one it uses instead, and that the choice is
// kept. Once for each such pair, not at every launch.
// ============================================================================

#include "whiteout/flakes/gfx_types.h"
#include "whiteout/flakes/types.h"

namespace whiteout::flakes {

class ViewerUI;
struct UiContext;

class BackendNotice {
public:
    explicit BackendNotice(UiContext& ctx) : ctx_(ctx) {}

    /// Open when the device is not the @p chosen one and the user has not been
    /// told of that before.
    void OpenAtLaunch(gfx::GfxApi chosen);
    void Build();

private:
    UiContext& ctx_;
    gfx::GfxApi chosen_ = gfx::GfxApi::D3D12;
    bool open_ = false;
};

/// @p ui's notice at an interactive launch, for a caller that needs no more of it.
void OpenBackendNoticeAtLaunch(ViewerUI& ui, gfx::GfxApi chosen);

} // namespace whiteout::flakes
