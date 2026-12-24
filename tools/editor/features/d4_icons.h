#pragma once

// ============================================================================
// The game's own icons, cut out of the atlases they ship in. An atlas can be
// 12,600 pixels wide for one screenful of icons, so what is kept is the cut
// frame, scaled to the size a cell needs. Decoding takes 2 to 50 ms and runs
// here, off the interface's thread; the interface uploads what comes back.
// ============================================================================

#include "features/d4_wardrobe_catalog.h"
#include "whiteout/flakes/types.h"

#include <condition_variable>
#include <memory>
#include <mutex>
#include <set>
#include <span>
#include <string>
#include <thread>
#include <vector>

namespace whiteout::flakes {

struct D4IconImage {
    u32 handle = 0;
    i32 width = 0, height = 0; ///< 0 when the image does not read
    std::vector<u8> pixels;    ///< RGBA, sRGB
};

/// @p handles' frames of the Texture named @p atlas, none larger than
/// @p maxEdge; one entry each, in order. Reads and decodes once.
std::vector<D4IconImage> CutD4Icons(const D4WardrobeCatalog& catalog, const D4WardrobeCatalog::ReadFn& read,
                                    const std::string& atlas, std::span<const u32> handles, i32 maxEdge);

/// Cuts what the screen asks for, an atlas at a time on a few threads.
class D4IconReader {
public:
    D4IconReader(std::shared_ptr<const D4WardrobeCatalog> catalog, D4WardrobeCatalog::ReadFn read, i32 maxEdge);
    ~D4IconReader();
    D4IconReader(const D4IconReader&) = delete;
    D4IconReader& operator=(const D4IconReader&) = delete;

    /// The icons on screen that are not there yet, the first ones first. It
    /// replaces the last ask: what scrolled away is not worth decoding.
    void Want(std::span<const u32> handles);
    /// What was cut since the last call. A handle comes back once, with no
    /// pixels when there is no such image.
    std::vector<D4IconImage> Take();

private:
    void Work();

    std::shared_ptr<const D4WardrobeCatalog> catalog_;
    D4WardrobeCatalog::ReadFn read_;
    i32 maxEdge_;
    std::mutex m_;
    std::condition_variable wake_;
    std::vector<u32> wanted_;
    std::set<i32> busy_; ///< The atlases being cut
    std::vector<D4IconImage> done_;
    bool stop_ = false;
    std::vector<std::thread> threads_;
};

} // namespace whiteout::flakes
