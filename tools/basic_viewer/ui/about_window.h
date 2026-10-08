#pragma once

// ============================================================================
// Help ▸ About: what this build is -- its version, the backend and the device
// it draws with -- whose it is and under what licence, and the third-party
// components in it. THIRD-PARTY.md is the record, with the licence texts; the
// list here is its summary table, cut to what this build of the viewer links.
// ============================================================================

#include "whiteout/flakes/types.h"

namespace whiteout::flakes {

struct UiContext;

class AboutWindow {
public:
    explicit AboutWindow(UiContext& ctx) : ctx_(ctx) {}

    void Open() {
        open_ = true;
    }
    void Build();

private:
    void BuildVersion();
    void BuildCredits(f32 width);

    UiContext& ctx_;
    bool open_ = false;
};

} // namespace whiteout::flakes
