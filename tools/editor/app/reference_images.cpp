#include "app/reference_images.h"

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

} // namespace

ReferenceImages::ReferenceImages(renderer::RenderService& service) : service_(service) {}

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
    std::ifstream in(file, std::ios::binary);
    if (!in) {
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
    for (edit::ReferencePlane& plane : planes_) {
        if (!plane.fitBox || plane.image.empty())
            continue;
        const Picture& picture = Load(plane.image);
        if (picture.width > 0 && picture.height > 0)
            edit::FitToObject(plane, object_, picture.width, picture.height);
    }
}

void ReferenceImages::Publish(renderer::SceneId scene, bool shown) {
    // What no plane names any more, once nothing can still be drawing it.
    bool stale = false;
    for (const std::unique_ptr<Picture>& picture : pictures_) {
        const bool named = std::any_of(planes_.begin(), planes_.end(),
                                       [&](const edit::ReferencePlane& plane) { return plane.image == picture->path; });
        picture->unnamed = named ? 0 : picture->unnamed + 1;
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
    for (const edit::ReferencePlane& plane : planes_) {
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
            image.gridColor = {plane.gridColor[0], plane.gridColor[1], plane.gridColor[2], plane.gridColor[3]};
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
