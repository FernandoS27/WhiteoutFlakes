#pragma once

// ============================================================================
// The pictures a grid's cells show, on the device by a number of their owner's.
// A cell asks for its picture every frame it is drawn. One that is not there
// is asked of the owner, whose answer goes up a few a frame. What nothing has
// drawn for longest goes when there are too many.
// ============================================================================

#include "ui/icon_grid.h"
#include "whiteout/flakes/types.h"

#include <deque>
#include <unordered_map>
#include <vector>

namespace whiteout::flakes::renderer {
class RenderService;
}

namespace whiteout::flakes::ui {

class IconCache {
public:
    explicit IconCache(renderer::RenderService& service) : service_(service) {}
    ~IconCache() {
        Release();
    }
    IconCache(const IconCache&) = delete;
    IconCache& operator=(const IconCache&) = delete;

    /// Picture @p number, without a size until it is there; 0 names none.
    GridPicture Find(u32 number);
    /// Picture @p number as RGBA in sRGB; no pixels when there is no such one.
    void Put(u32 number, i32 width, i32 height, std::vector<u8> pixels);

    /// The frame's last Find is done: some of what was put goes up, and what
    /// is over the cap goes. Returns the numbers that were missed, in the
    /// order they were asked for.
    const std::vector<u32>& EndFrame();
    /// Whether the last frame still missed any.
    bool Waiting() const {
        return !missed_.empty();
    }
    /// Every picture off the device, before it goes.
    void Release();

private:
    struct Entry {
        GridPicture picture;
        u64 drawn = 0; ///< The last frame that asked for it
        bool here = false;
    };
    struct Pending {
        u32 number;
        i32 width, height;
        std::vector<u8> pixels;
    };
    void Upload(Pending& pending);
    void Trim();

    renderer::RenderService& service_;
    std::unordered_map<u32, Entry> entries_;
    std::deque<Pending> pending_;
    std::vector<u32> asked_, missed_;
    u64 frame_ = 0;
};

} // namespace whiteout::flakes::ui
