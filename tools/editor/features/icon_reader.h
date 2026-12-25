#pragma once

// ============================================================================
// The game's own icons for the wardrobe, cut out of the images they ship in. An
// atlas can be 12,600 pixels wide for one screenful of icons, so what is kept
// is the cut frame, scaled to the size a cell needs. Decoding takes 2 to 50 ms
// and runs here, off the interface's thread; the interface uploads what comes
// back.
// ============================================================================

#include "features/wardrobe.h"
#include "whiteout/flakes/types.h"

#include <condition_variable>
#include <functional>
#include <mutex>
#include <set>
#include <span>
#include <thread>
#include <vector>

namespace whiteout::flakes {

using IconImage = Wardrobe::IconImage;

/// The w x h pixels at (x, y) of a row-major RGBA image as wide as @p stride,
/// averaged down into @p out so that neither edge passes @p maxEdge.
void CutIcon(IconImage& out, std::span<const u8> src, i32 stride, i32 x, i32 y, i32 w, i32 h, i32 maxEdge);

/// Cuts what the screen asks for, an image of the game's at a time on a few
/// threads.
class IconReader {
public:
    /// The image icon @p handle is in, by a number of the game's; -1 for none.
    using SheetOf = std::function<i32(u32 handle)>;
    /// Those icons of one image, an entry each. Called on any of the threads.
    using Cut = std::function<std::vector<IconImage>(i32 sheet, std::span<const u32> handles)>;

    IconReader(SheetOf sheetOf, Cut cut);
    ~IconReader();
    IconReader(const IconReader&) = delete;
    IconReader& operator=(const IconReader&) = delete;

    /// The icons on screen that are not there yet, the first ones first. It
    /// replaces the last ask: what scrolled away is not worth decoding.
    void Want(std::span<const u32> handles);
    /// What was cut since the last call. A handle comes back once, with no
    /// pixels when there is no such image.
    std::vector<IconImage> Take();

private:
    void Work();

    SheetOf sheetOf_;
    Cut cut_;
    std::mutex m_;
    std::condition_variable wake_;
    std::vector<u32> wanted_;
    std::set<i32> busy_; ///< The images being cut
    std::vector<IconImage> done_;
    bool stop_ = false;
    std::vector<std::thread> threads_;
};

} // namespace whiteout::flakes
