#include "ui/uv_canvas.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "imgui_zoom_wheel.h"
#include "texture_thumbnail_cache.h"
#include "ui/ui_context.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::ui {

namespace {

constexpr ImU32 kTile = IM_COL32(255, 255, 255, 130);
constexpr ImU32 kCanvas = IM_COL32(28, 30, 34, 255);
constexpr ImU32 kCheckerDark = IM_COL32(70, 70, 76, 255);
constexpr ImU32 kCheckerLight = IM_COL32(110, 110, 118, 255);

} // namespace

void UvCanvas::Fit(const Vector2f& low, const Vector2f& high) {
    const f32 w = std::max(high.x - low.x, 1e-3f);
    const f32 h = std::max(high.y - low.y, 1e-3f);
    zoom = std::min(size.x / w, size.y / h) * 0.85f;
    pan = Vector2f{(low.x + high.x) * 0.5f - size.x * 0.5f / zoom, (low.y + high.y) * 0.5f - size.y * 0.5f / zoom};
}

void UvCanvas::Navigate(bool hovered, bool active, f32 least, f32 most) {
    const ImGuiIO& io = ImGui::GetIO();
    if (hovered && io.MouseWheel != 0.0f) {
        const Vector2f at = ToUv(io.MousePos);
        zoom = std::clamp(zoom * std::pow(1.2f, ZoomWheel()), least, most);
        pan = Vector2f{at.x - (io.MousePos.x - origin.x) / zoom, at.y - (io.MousePos.y - origin.y) / zoom};
    }
    if (active && ImGui::IsMouseDragging(ImGuiMouseButton_Middle)) {
        pan = Vector2f{pan.x - io.MouseDelta.x / zoom, pan.y - io.MouseDelta.y / zoom};
    }
}

void UvCanvas::Begin(ImDrawList* dl) const {
    dl->PushClipRect(origin, Max(), true);
    dl->AddRectFilled(origin, Max(), kCanvas);
}

void UvCanvas::End(ImDrawList* dl) const {
    dl->PopClipRect();
}

void UvCanvas::DrawTile(ImDrawList* dl) const {
    dl->AddRect(ToScreen(Vector2f{0, 0}), ToScreen(Vector2f{1, 1}), kTile, 0.0f, 0, 1.5f);
}

void DashedLine(ImDrawList* dl, ImVec2 a, ImVec2 b, ImU32 colour, f32 thickness, f32 dash) {
    const f32 dx = b.x - a.x;
    const f32 dy = b.y - a.y;
    const f32 length = std::sqrt(dx * dx + dy * dy);
    if (length < 1e-3f)
        return;
    const u32 pieces = std::max(1u, static_cast<u32>(length / dash));
    for (u32 i = 0; i < pieces; i += 2) {
        const f32 t0 = static_cast<f32>(i) / static_cast<f32>(pieces);
        const f32 t1 = std::min(1.0f, static_cast<f32>(i + 1) / static_cast<f32>(pieces));
        dl->AddLine(ImVec2(a.x + dx * t0, a.y + dy * t0), ImVec2(a.x + dx * t1, a.y + dy * t1), colour, thickness);
    }
}

UvImageBackdrop::UvImageBackdrop() = default;
UvImageBackdrop::~UvImageBackdrop() = default;

void UvImageBackdrop::EndFrame() {
    if (cache_)
        cache_->EndFrame();
}

u32 UvImageBackdrop::Draw(ImDrawList* dl, const UvCanvas& canvas, UiContext& ctx, const UvBackdropImage& image,
                     bool checker) {
    const auto drawChecker = [&]() {
        constexpr u32 kCells = 8;
        for (u32 y = 0; y < kCells; ++y)
            for (u32 x = 0; x < kCells; ++x) {
                const Vector2f a{static_cast<f32>(x) / kCells, static_cast<f32>(y) / kCells};
                const Vector2f b{static_cast<f32>(x + 1) / kCells, static_cast<f32>(y + 1) / kCells};
                dl->AddRectFilled(canvas.ToScreen(a), canvas.ToScreen(b), ((x + y) & 1) ? kCheckerLight : kCheckerDark);
            }
        return 0u;
    };
    // A replaceable texture (team colour) or none draws the checker (§10.1).
    if (checker || image.path.empty() || image.replaceable)
        return drawChecker();
    const Document* doc = ctx.app.Documents().Active();
    if (!doc || !doc->provider)
        return drawChecker();
    if (!cache_ || cacheProvider_ != doc->provider.get()) {
        cache_ = std::make_unique<tools::TextureThumbnailCache>(ctx.app.Service(), doc->provider, 8, 4096);
        cacheProvider_ = doc->provider.get();
    }
    const std::uint64_t frame = static_cast<std::uint64_t>(ImGui::GetFrameCount());
    const tools::TextureThumbnail& thumbnail = cache_->Acquire(image.path, frame);
    if (!thumbnail.ok)
        return drawChecker();
    const ImTextureID texture = static_cast<ImTextureID>(static_cast<std::uint64_t>(thumbnail.texture));
    // Tiled where the wrap bits say so, over what the canvas shows, a few
    // tiles at most either way.
    const Vector2f low = canvas.ToUv(canvas.origin);
    const Vector2f high = canvas.ToUv(canvas.Max());
    const i32 u0 = image.wrapU ? std::max(-3, static_cast<i32>(std::floor(low.x))) : 0;
    const i32 u1 = image.wrapU ? std::min(3, static_cast<i32>(std::ceil(high.x)) - 1) : 0;
    const i32 v0 = image.wrapV ? std::max(-3, static_cast<i32>(std::floor(low.y))) : 0;
    const i32 v1 = image.wrapV ? std::min(3, static_cast<i32>(std::ceil(high.y)) - 1) : 0;
    for (i32 v = v0; v <= v1; ++v)
        for (i32 u = u0; u <= u1; ++u)
            dl->AddImage(texture, canvas.ToScreen(Vector2f{static_cast<f32>(u), static_cast<f32>(v)}),
                         canvas.ToScreen(Vector2f{static_cast<f32>(u + 1), static_cast<f32>(v + 1)}), ImVec2(0, 0),
                         ImVec2(1, 1), (u == 0 && v == 0) ? IM_COL32_WHITE : IM_COL32(255, 255, 255, 120));
    return static_cast<u32>(std::max(thumbnail.width, thumbnail.height));
}

} // namespace whiteout::flakes::ui
