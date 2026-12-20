#pragma once

// ============================================================================
// Face Lines: a browser of the line sets the Face group plays on the focus
// actor (FACE_PLAYER_DESIGN.md §8). This face's sets, or every set in the
// game's storage, searched by set, place, face and line; the lines of the one
// in use; and a set opened from disk.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <string>
#include <vector>

namespace whiteout::flakes {

class FacePreview;
struct UiContext;

class FaceLinesWindow {
public:
    explicit FaceLinesWindow(UiContext& ctx) : ctx_(ctx) {}

    bool IsOpen() const {
        return open_;
    }
    void SetOpen(bool open) {
        open_ = open;
    }
    void Build();
    /// The `--ui-shot` harness: every face's sets, narrowed to @p filter.
    void OpenForShot(const char* filter) {
        open_ = true;
        every_ = true;
        filter_ = filter;
    }

private:
    /// The rows for the filter as it stands, kept until it or the sets change.
    void Narrow(const FacePreview& face);
    void BuildSets(FacePreview& face, f32 height);
    void BuildLines(FacePreview& face, f32 height);
    void BuildFooter(FacePreview& face);

    UiContext& ctx_;
    bool open_ = false;
    std::string filter_;
    /// Every face's sets, not this one's alone.
    bool every_ = false;

    std::vector<i32> shown_;
    std::string shownFilter_;
    bool shownEvery_ = false;
    u64 shownSerial_ = 0;
    /// The set the table last scrolled to: one chosen elsewhere comes into view.
    std::string scrolledTo_;
};

} // namespace whiteout::flakes
