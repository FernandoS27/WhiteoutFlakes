#pragma once

// TextureThumbnailCache — ThumbnailPool's counterpart for images.
//
// A model cell is a scene: load it, frame a camera, render it into a target
// every frame. A texture cell is none of that. The file already IS the picture,
// so a cell here is one decode and one GPU upload, and after that the same
// handle is handed back every frame for free. That difference is why this is a
// separate class rather than a branch inside ThumbnailPool: there is no scene,
// no target, no per-frame render, and nothing in the pool's machinery that
// would carry over except the LRU.
//
// The host's contract is the same shape and the same order:
//
//   BeginFrame(frameId)  — mark every entry not-yet-visible
//   Acquire(path, …)     — per visible cell; returns Invalid while it waits
//   EndFrame()           — spend this frame's decode budget on what was asked
//
// Acquire returning Invalid is normal and self-correcting: only kDecodeBudget
// files are decoded per frame, so scrolling a screenful of icons fills in over
// the next few frames instead of stalling one. The caller draws a placeholder
// meanwhile, exactly as it does for a model cell that is still loading.

#include "renderer/render_service.h"

#include "gfx/gfx.h"

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace whiteout::flakes::io {
class IContentProvider;
}

namespace whiteout::flakes::tools {

// What a thumbnail is kept under: its path, and who reads it where @p from is not
// the keeper's own provider. A kept one holds on to its provider, so no other can
// come to have the same address.
std::string ThumbnailKey(const std::string& path, const io::IContentProvider* from);

// What a decoded image turned out to be — for the caller's aspect-correct fit
// and for the preview pane's info line. Also the failure record: `ok` false
// with a `error` set is a file that will not be retried until the cache is
// cleared, which is what keeps a broken texture from being re-decoded every
// frame it is on screen.
struct TextureThumbnail {
    gfx::TextureHandle texture = gfx::TextureHandle::Invalid;
    int width = 0;
    int height = 0;
    int mips = 0; // the levels the FILE carries, not the upload
    bool hasAlpha = false;
    bool ok = false;
    std::string format; // source pixel format, e.g. "BLP1", "BC3" — for the UI
    std::string error;  // why it did not decode; empty when it did
};

// Which of the decoded image's channels a thumbnail shows. An ORM or a
// team-colour mask is illegible as RGB; each other view is one channel spread
// to grey, swizzled on the CPU before the upload (a separate entry per view,
// decoded on demand), so the host samples it like any other thumbnail.
enum class TextureChannel : std::uint8_t { Rgba, R, G, B, A };

class TextureThumbnailCache {
public:
    // @p maxEdge is the longest edge an image is stored at: a grid of cells
    // keeps the default, a preview pane asks for more.
    TextureThumbnailCache(renderer::RenderService& svc,
                          std::shared_ptr<io::IContentProvider> provider, int cap = 256,
                          int maxEdge = kDefaultMaxEdge);
    ~TextureThumbnailCache();

    TextureThumbnailCache(const TextureThumbnailCache&) = delete;
    TextureThumbnailCache& operator=(const TextureThumbnailCache&) = delete;

    void BeginFrame(std::uint64_t frameId);

    // Ask for @p archivePath's image and mark it visible this frame. Returns a
    // decoded entry, or one with `ok == false` and `error` empty while it is
    // still queued — the caller draws a placeholder for that. A decode that
    // FAILED comes back with `error` set, which a caller can show instead.
    // @p from as ThumbnailPool::Acquire has it.
    const TextureThumbnail& Acquire(const std::string& archivePath, std::uint64_t frameId,
                                    TextureChannel channel = TextureChannel::Rgba,
                                    const std::shared_ptr<io::IContentProvider>& from = {});

    // Decode up to kDecodeBudget of the files Acquire asked for this frame.
    // Runs after the UI has built its draw list, so the budget is spent on
    // what is actually on screen and in the order it was asked for.
    void EndFrame();

    // Drop every decoded image (on storage / folder change). Frees the GPU
    // textures, which is why it must run while the device is alive.
    void Clear();

    // Upper bound on decoded images kept. Past it the least-recently-visible
    // are released. Sized in ENTRIES rather than bytes because a thumbnail is
    // downsampled to a bounded edge before upload, so entries are the honest
    // unit.
    void SetCap(int cap);

    // Longest edge a thumbnail is stored at unless the host asks otherwise.
    // Terrain and UI sheets ship at 1024² and larger; uploading those whole
    // would spend a hundred megabytes to draw a 128px cell.
    static constexpr int kDefaultMaxEdge = 256;

private:
    struct Entry {
        std::string path;
        std::shared_ptr<io::IContentProvider> from; // null for the cache's own
        TextureChannel channel = TextureChannel::Rgba;
        TextureThumbnail info;
        std::uint64_t lastVisibleFrame = 0;
        // Frame this entry was last put on the decode queue, so one frame's
        // repeated Acquires (grid cell and preview pane can name the same
        // file) enqueue it once.
        std::uint64_t queuedFrame = 0;
        bool queued = true; // decoded entries clear it; a fresh one is waiting
    };

    void Decode(Entry& entry);
    void Trim();
    void Release(Entry& entry);

    // Files decoded per frame. A BLP is milliseconds, but a screenful of them
    // on the frame a folder opens is a visible hitch, and the grid fades in
    // over about that many frames anyway.
    static constexpr int kDecodeBudget = 6;

    renderer::RenderService& svc_;
    std::shared_ptr<io::IContentProvider> provider_;
    int cap_;
    int maxEdge_;
    std::unordered_map<std::string, Entry> entries_;
    std::vector<std::string> pending_; // this frame's Acquire misses, in order
    // Handed back from Acquire for an entry that has not been decoded yet, so
    // the caller always gets a reference it can read.
    TextureThumbnail placeholder_;
};

} // namespace whiteout::flakes::tools
