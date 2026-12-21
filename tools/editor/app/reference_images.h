#pragma once

// ============================================================================
// The reference planes the viewer draws (edit/reference_planes.h): the list,
// each picture they name read once and kept on the device, and what of them
// the main view shows, handed to its scene's overlay once a frame.
// ============================================================================

#include "edit/reference_planes.h"

#include <memory>
#include <string>
#include <vector>

namespace whiteout::flakes::gfx {
enum class TextureHandle : u64;
}

namespace whiteout::flakes::renderer {
class RenderService;
using SceneId = u32; // as render_service.h has it
} // namespace whiteout::flakes::renderer

namespace whiteout::flakes {

class ReferenceImages {
public:
    explicit ReferenceImages(renderer::RenderService& service);

    std::vector<edit::ReferencePlane>& Planes() {
        return planes_;
    }
    const std::vector<edit::ReferencePlane>& Planes() const {
        return planes_;
    }
    /// The object the planes sized by their boxes share.
    edit::ReferenceObject& Object() {
        return object_;
    }
    /// Every plane sized by its box set by it again, after the box, the
    /// object or the picture changed.
    void Refit();

    /// A picture as read: its size in the file's pixels, which a region is
    /// measured in, and why it could not be read.
    struct Picture {
        std::string path;
        gfx::TextureHandle texture{};
        i32 width = 0;
        i32 height = 0;
        std::string error;
        /// Publishes in a row no plane named it: it goes at the second, once
        /// no frame's interface can still be drawing it.
        u32 unnamed = 0;
    };
    /// @p path's picture, read the first time it is asked for.
    const Picture& Load(const std::string& path);
    /// Read again from disk, for a sheet changed since.
    void Reload(const std::string& path);

    /// The planes @p shown lets the view draw, into @p scene's overlay; the
    /// scene they were last put in loses them.
    void Publish(renderer::SceneId scene, bool shown);
    /// Every picture off the device, before it goes.
    void Release();

private:
    void Read(Picture& picture);
    void Drop(Picture& picture);

    renderer::RenderService& service_;
    std::vector<edit::ReferencePlane> planes_;
    edit::ReferenceObject object_;
    /// Each where it was made: a caller holds one across a frame.
    std::vector<std::unique_ptr<Picture>> pictures_;
    renderer::SceneId lastScene_ = 0;
};

} // namespace whiteout::flakes
