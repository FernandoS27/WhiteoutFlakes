#include "app/reference_images.h"

#include "documents/document_manager.h"
#include "edit/edit_session.h"
#include "edit/reference_edit.h"
#include "gfx/gfx.h"
#include "renderer/camera.h"
#include "renderer/model/model_source_utils.h"
#include "renderer/render_pipeline.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "renderer/scene_overlay.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>

namespace whiteout::flakes {

namespace {

/// The longest side a picture is kept at on the device; past it, it is halved
/// until it fits. A region is still measured in the file's own pixels.
constexpr i32 kLongestSide = 8192;

/// One level down, each texel the mean of the two-by-two it covers: an odd
/// edge's last column or row is averaged with itself.
void Halve(const std::vector<u8>& from, i32 w, i32 h, std::vector<u8>& to, i32& nw, i32& nh) {
    nw = std::max(1, w / 2);
    nh = std::max(1, h / 2);
    to.assign(static_cast<usize>(nw) * nh * 4, 0);
    for (i32 y = 0; y < nh; ++y)
        for (i32 x = 0; x < nw; ++x) {
            const i32 x0 = std::min(2 * x, w - 1), x1 = std::min(2 * x + 1, w - 1);
            const i32 y0 = std::min(2 * y, h - 1), y1 = std::min(2 * y + 1, h - 1);
            for (i32 c = 0; c < 4; ++c) {
                const auto at = [&](i32 px, i32 py) { return from[(static_cast<usize>(py) * w + px) * 4 + c]; };
                const u32 sum = at(x0, y0) + at(x1, y0) + at(x0, y1) + at(x1, y1);
                to[(static_cast<usize>(y) * nw + x) * 4 + c] = static_cast<u8>((sum + 2) / 4);
            }
        }
}

std::string LowerExtension(const std::filesystem::path& file) {
    std::string ext = io::PathToUtf8(file.extension());
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return ext;
}

/// The planes of @p state's tab: its buffer's, or its own.
edit::ReferenceSetup& SetupOf(DocumentState& state) {
    return state.edit ? state.edit->Document().references : *state.references;
}

} // namespace

ReferenceImages::ReferenceImages(renderer::RenderService& service, DocumentManager& documents)
    : service_(service), documents_(documents) {}

edit::ReferenceSetup& ReferenceImages::Setup() {
    return SetupOf(documents_.ActiveState());
}

bool ReferenceImages::Kept() const {
    return documents_.ActiveState().edit != nullptr;
}

std::filesystem::path ReferenceImages::SaveFolder() const {
    const DocumentState& state = documents_.ActiveState();
    return state.edit ? state.edit->SavePath().parent_path() : std::filesystem::path();
}

void ReferenceImages::Changed(const edit::ReferenceSetup& before) {
    Setup().stated = true;
    edit::EditSession* session = documents_.ActiveState().edit.get();
    if (!session || session->HostToken() == this)
        return;
    edit::EditSession::HostGesture gesture;
    gesture.apply = [before](edit::EditSession& s) {
        s.Commit(edit::ReferenceEdit{before, s.Document().references});
    };
    gesture.cancel = [before](edit::EditSession& s) { s.Document().references = before; };
    gesture.token = this;
    session->BeginHostGesture(std::move(gesture));
}

void ReferenceImages::EndChange() {
    // Any tab's: a key may have switched them under the drag.
    for (i32 i = 0; i < documents_.Count(); ++i)
        if (edit::EditSession* session = documents_.At(i)->state.edit.get(); session && session->HostToken() == this)
            session->ApplyHost();
}

const ReferenceImages::Picture& ReferenceImages::Load(const std::string& path) {
    for (const std::unique_ptr<Picture>& picture : pictures_)
        if (picture->path == path)
            return *picture;
    pictures_.push_back(std::make_unique<Picture>());
    Picture& picture = *pictures_.back();
    picture.path = path;
    Read(picture);
    return picture;
}

void ReferenceImages::Reload(const std::string& path) {
    for (const std::unique_ptr<Picture>& picture : pictures_)
        if (picture->path == path) {
            if (auto* gfx = service_.Pipeline().Gfx())
                gfx->WaitIdle();
            Drop(*picture);
            Read(*picture);
        }
}

void ReferenceImages::Read(Picture& picture) {
    picture.error.clear();
    picture.width = picture.height = 0;
    const std::filesystem::path file = io::FsPathFromUtf8(picture.path);
    // A path from a folder nobody knows, in a `.wem` out of a storage, is not
    // one from the viewer's.
    std::ifstream in;
    if (file.is_absolute())
        in.open(file, std::ios::binary);
    if (!in.is_open()) {
        picture.error = "refplane.error.open";
        return;
    }
    const std::vector<u8> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::vector<u8> pixels;
    i32 w = 0, h = 0;
    if (!renderer::model::DecodeToRGBA8(bytes, LowerExtension(file), pixels, w, h) || w <= 0 || h <= 0) {
        picture.error = "refplane.error.decode";
        return;
    }
    picture.width = w;
    picture.height = h;
    while (std::max(w, h) > kLongestSide) {
        std::vector<u8> smaller;
        Halve(pixels, w, h, smaller, w, h);
        pixels.swap(smaller);
    }

    // The full chain, so a sheet seen from far off does not shimmer.
    std::vector<u8> chain = pixels;
    i32 levels = 1;
    for (i32 lw = w, lh = h; lw > 1 || lh > 1; ++levels) {
        std::vector<u8> next;
        Halve(pixels, lw, lh, next, lw, lh);
        chain.insert(chain.end(), next.begin(), next.end());
        pixels.swap(next);
    }

    gfx::IGFXDevice* gfx = service_.Pipeline().Gfx();
    if (!gfx) {
        picture.error = "refplane.error.upload";
        return;
    }
    gfx::TextureDesc desc;
    desc.width = w;
    desc.height = h;
    desc.mipLevels = levels;
    // As the thumbnails are: sampled linear by the scene's pass and by the
    // interface's, which shows it in the window.
    desc.format = gfx::Format::R8G8B8A8_UNORM_SRGB;
    desc.usage = gfx::TextureUsage::ShaderResource;
    picture.texture = gfx->CreateTexture(desc, chain.data());
    if (picture.texture == gfx::TextureHandle::Invalid)
        picture.error = "refplane.error.upload";
}

void ReferenceImages::Drop(Picture& picture) {
    if (picture.texture != gfx::TextureHandle::Invalid)
        if (auto* gfx = service_.Pipeline().Gfx())
            gfx->Destroy(picture.texture);
    picture.texture = gfx::TextureHandle::Invalid;
}

void ReferenceImages::Refit() {
    edit::ReferenceSetup& setup = Setup();
    for (edit::ReferencePlane& plane : setup.planes) {
        if (!plane.fitBox || plane.image.empty())
            continue;
        const Picture& picture = Load(plane.image);
        if (picture.width > 0 && picture.height > 0)
            edit::FitToObject(plane, setup.object, picture.width, picture.height);
    }
}

void ReferenceImages::Publish(renderer::SceneId scene, bool shown) {
    edit::ReferenceSetup& setup = Setup();
    // No edit of the user's: nothing to undo, nor to save the model for.
    if (!setup.stated && old_.stated)
        setup = old_;

    // What no tab's plane names any more, once nothing can still be drawing
    // it; one of a tab behind stays, to be there when it comes back.
    const auto named = [&](const std::string& path) {
        const auto names = [&](const edit::ReferencePlane& plane) { return plane.image == path; };
        if (std::ranges::any_of(setup.planes, names))
            return true;
        for (i32 i = 0; i < documents_.Count(); ++i)
            if (std::ranges::any_of(SetupOf(documents_.At(i)->state).planes, names))
                return true;
        return false;
    };
    bool stale = false;
    for (const std::unique_ptr<Picture>& picture : pictures_) {
        picture->unnamed = named(picture->path) ? 0 : picture->unnamed + 1;
        stale = stale || picture->unnamed >= 2;
    }
    if (stale) {
        if (auto* gfx = service_.Pipeline().Gfx())
            gfx->WaitIdle();
        for (const std::unique_ptr<Picture>& picture : pictures_)
            if (picture->unnamed >= 2)
                Drop(*picture);
        std::erase_if(pictures_, [](const std::unique_ptr<Picture>& picture) { return picture->unnamed >= 2; });
    }

    service_.SceneAt(lastScene_).Overlay().ClearImages();
    renderer::SceneManager& target = service_.SceneAt(scene);
    target.Overlay().ClearImages();
    lastScene_ = scene;
    // A run that applies the view before the device is up reads nothing yet.
    if (!shown || !service_.Pipeline().Gfx())
        return;

    Refit();
    const renderer::Camera& camera = target.Camera();
    const Vector3f eye = camera.GetSource();
    const Vector3f forward = camera.GetTarget() - eye;
    for (const edit::ReferencePlane& plane : setup.planes) {
        if (!plane.shown || plane.image.empty())
            continue;
        const Picture& picture = Load(plane.image);
        if (picture.texture == gfx::TextureHandle::Invalid)
            continue;
        const edit::ReferenceQuad quad = edit::QuadOf(plane, picture.width, picture.height);
        if (!edit::FacesEye(quad, eye, forward, camera.IsOrthographic()))
            continue;
        renderer::OverlayImage image;
        image.texture = picture.texture;
        for (u32 i = 0; i < 4; ++i) {
            image.corners[i] = quad.corners[i];
            image.uv[i] = quad.uv[i];
            image.grid[i] = quad.grid[i];
        }
        image.opacity = plane.opacity;
        image.depth = plane.draw == edit::ReferenceDraw::Over    ? renderer::OverlayDepth::Always
                      : plane.draw == edit::ReferenceDraw::Scene ? renderer::OverlayDepth::Front
                                                                 : renderer::OverlayDepth::Behind;
        if (plane.grid) {
            image.gridColor = {plane.gridColor.x, plane.gridColor.y, plane.gridColor.z, plane.gridColor.w};
            image.gridMajor = plane.gridMajor;
        }
        target.Overlay().AddImage(image);
    }
}

void ReferenceImages::Release() {
    if (pictures_.empty())
        return;
    service_.SceneAt(lastScene_).Overlay().ClearImages();
    if (auto* gfx = service_.Pipeline().Gfx())
        gfx->WaitIdle();
    for (const std::unique_ptr<Picture>& picture : pictures_)
        Drop(*picture);
    pictures_.clear();
}

} // namespace whiteout::flakes
