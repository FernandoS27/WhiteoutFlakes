#include "ui/drag_select.h"

#include "ui/ui_metrics.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::ui {

void DragSelect::Press(ImVec2 at) {
    pressing_ = true;
    dragging_ = false;
    pressAt_ = at;
    lasso_.assign(1, at);
    polygon_.clear();
}

DragSelect::Step DragSelect::Track(ImVec2 mouse, bool down, bool lasso, ImDrawList* dl) {
    if (!pressing_)
        return Step::Idle;
    const f32 dx = mouse.x - pressAt_.x;
    const f32 dy = mouse.y - pressAt_.y;
    if (!dragging_ && std::sqrt(dx * dx + dy * dy) > kMarqueeThreshold)
        dragging_ = true;
    const ImVec2 lo(std::min(pressAt_.x, mouse.x), std::min(pressAt_.y, mouse.y));
    const ImVec2 hi(std::max(pressAt_.x, mouse.x), std::max(pressAt_.y, mouse.y));
    if (dragging_ && dl) {
        if (lasso) {
            const ImVec2& last = lasso_.back();
            if (std::hypot(mouse.x - last.x, mouse.y - last.y) > 2.0f)
                lasso_.push_back(mouse);
            dl->AddPolyline(lasso_.data(), static_cast<int>(lasso_.size()), MarqueeLine(), ImDrawFlags_Closed, 1.4f);
        } else {
            dl->AddRectFilled(lo, hi, MarqueeFill());
            dl->AddRect(lo, hi, MarqueeLine(), 0.0f, 0, 1.4f);
        }
    }
    if (down)
        return Step::Held;
    pressing_ = false;
    if (!dragging_) {
        lasso_.clear();
        return Step::Click;
    }
    dragging_ = false;
    if (lasso)
        polygon_ = lasso_;
    else
        polygon_ = {lo, ImVec2(hi.x, lo.y), hi, ImVec2(lo.x, hi.y)};
    lasso_.clear();
    return Step::Drag;
}

void DragSelect::Cancel() {
    pressing_ = dragging_ = false;
    lasso_.clear();
    polygon_.clear();
}

std::vector<Vector2f> PixelsToNdc(std::span<const ImVec2> pixels, ImVec2 origin, ImVec2 size) {
    std::vector<Vector2f> out;
    out.reserve(pixels.size());
    for (const ImVec2& p : pixels)
        out.push_back(Vector2f{((p.x - origin.x) / size.x) * 2.0f - 1.0f, 1.0f - ((p.y - origin.y) / size.y) * 2.0f});
    return out;
}

} // namespace whiteout::flakes::ui
