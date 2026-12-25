#pragma once

// ============================================================================
// The reference planes the viewer draws (edit/reference_planes.h): the active
// tab's, from its document or the tab itself, each picture they name read once
// and kept on the device, and what of them the main view shows, handed to its
// scene's overlay once a frame.
// ============================================================================

#include "edit/reference_planes.h"

#include <filesystem>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace whiteout::flakes::gfx {
enum class TextureHandle : u64;
}

namespace whiteout::flakes::renderer {
class RenderService;
using SceneId = u32; // as render_service.h has it
} // namespace whiteout::flakes::renderer

namespace whiteout::flakes {

class DocumentManager;

class ReferenceImages {
public:
    ReferenceImages(renderer::RenderService& service, DocumentManager& documents);

    /// The active tab's planes: its edit buffer's, which Save writes, or the
    /// tab's own while it has none.
    edit::ReferenceSetup& Setup();
    std::vector<edit::ReferencePlane>& Planes() {
        return Setup().planes;
    }
    /// The object the planes sized by their boxes share.
    edit::ReferenceObject& Object() {
        return Setup().object;
    }
    /// Whether the active tab has an edit buffer to keep them in.
    bool Kept() const;
    /// The folder of the `.wem` the active tab saves to; empty with none yet.
    std::filesystem::path SaveFolder() const;

    /// The planes the settings file still holds, which a tab that states none
    /// of its own opens with, and saves as its own.
    void SetOld(edit::ReferenceSetup old) {
        old_ = std::move(old);
    }
    bool HasOld() const {
        return old_.stated;
    }

    /// `Setup` was written, and stood as @p before: from here to `EndChange`
    /// is one undo step of the buffer that holds it.
    void Changed(const edit::ReferenceSetup& before);
    /// The step journalled; nothing with none open.
    void EndChange();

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
        /// Publishes in a row no tab's plane named it: it goes at the second,
        /// once no frame's interface can still be drawing it.
        u32 unnamed = 0;
    };
    /// @p path's picture, read the first time it is asked for.
    const Picture& Load(const std::string& path);
    /// Read again from disk, for a sheet changed since.
    void Reload(const std::string& path);

    /// The active tab's planes, those @p shown lets the view draw, into
    /// @p scene's overlay; the scene they were last put in loses them.
    void Publish(renderer::SceneId scene, bool shown);
    /// Every picture off the device, before it goes.
    void Release();

private:
    void Read(Picture& picture);
    void Drop(Picture& picture);

    renderer::RenderService& service_;
    DocumentManager& documents_;
    edit::ReferenceSetup old_;
    /// Each where it was made: a caller holds one across a frame.
    std::vector<std::unique_ptr<Picture>> pictures_;
    renderer::SceneId lastScene_ = 0;
};

} // namespace whiteout::flakes
