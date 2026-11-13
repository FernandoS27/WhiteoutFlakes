#include "mcp/agent_render.h"

#include "mcp/canvas.h"
#include "thumbnail_framing.h"

#include "renderer/camera.h"
#include "renderer/model/model_instance.h"
#include "renderer/render_pipeline.h"
#include "renderer/render_service.h"
#include "renderer/render_settings.h"
#include "renderer/scene_manager.h"
#include "renderer/viewport.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace whiteout::flakes::mcp {

namespace {

/// A narrow lens reads closer to orthographic, which is what an agent judging
/// proportions from a picture needs.
constexpr f32 kFovVertical = 0.5235988f; // 30 degrees
/// The share of the tile the framed box may fill.
constexpr f32 kFill = 0.86f;
/// The sheet's backdrop, a neutral grey either shading reads against.
constexpr u8 kBackground[3] = {58, 60, 66};
constexpr i32 kLabelScale = 2;

struct NamedView {
    const char* name;
    Vector3f direction; ///< From the target towards the eye, document space.
};

constexpr NamedView kNamedViews[] = {
    {"front", {1, 0, 0}}, {"back", {-1, 0, 0}}, {"left", {0, 1, 0}},          {"right", {0, -1, 0}},
    {"top", {0, 0, 1}},   {"bottom", {0, 0, -1}}, {"iso", {0.57735f, 0.57735f, 0.57735f}},
};

Vector3f Normalised(const Vector3f& v, const Vector3f& fallback) {
    const f32 length = v.length();
    return length > 1e-8f ? v * (1.0f / length) : fallback;
}

/// The direct camera's own basis (Camera::ComputeUpFromLookDirection), so the
/// fit and the triad agree with the picture.
void ViewBasis(const Vector3f& forward, Vector3f& right, Vector3f& up) {
    right = ::whiteout::cross(forward, Vector3f{0, 0, 1});
    if (right.length_squared() < 1e-6f)
        right = ::whiteout::cross(forward, Vector3f{1, 0, 0});
    right = Normalised(right, Vector3f{1, 0, 0});
    up = Normalised(::whiteout::cross(right, forward), Vector3f{0, 0, 1});
}

/// @p overlay over one tile: the camera's own projection, faces turned away
/// left out, and nothing drawn outside the tile.
void DrawOverlay(Canvas& canvas, const SheetOverlay& overlay, const Matrix44f& toWorld, const Vector3f& eye,
                 const Vector3f& forward, const Vector3f& right, const Vector3f& up, f32 tanHalf, i32 x0, i32 y0,
                 i32 tile) {
    const auto colour = [](u32 rgb, u8 (&out)[3]) {
        out[0] = static_cast<u8>((rgb >> 16) & 0xFF);
        out[1] = static_cast<u8>((rgb >> 8) & 0xFF);
        out[2] = static_cast<u8>(rgb & 0xFF);
    };
    u8 kPick[3];
    const f32 half = 0.5f * static_cast<f32>(tile);
    const auto project = [&](const Vector3f& document, Vector2f& out) {
        const Vector3f d = transform_point(document, toWorld) - eye;
        const f32 z = d.dot(forward);
        if (z <= 1e-4f)
            return false;
        out = Vector2f{static_cast<f32>(x0) + half + d.dot(right) / (z * tanHalf) * half,
                       static_cast<f32>(y0) + half - d.dot(up) / (z * tanHalf) * half};
        return true;
    };
    const auto facing = [&](const Vector3f& document, const Vector3f& normal) {
        if (normal.length_squared() <= 0.0f)
            return true;
        return transform_normal(normal, toWorld).dot(eye - transform_point(document, toWorld)) > 0.0f;
    };
    const auto inside = [&](const Vector2f& p) {
        return p.x >= static_cast<f32>(x0) && p.y >= static_cast<f32>(y0) && p.x < static_cast<f32>(x0 + tile) &&
               p.y < static_cast<f32>(y0 + tile);
    };
    // A segment cut to the tile (Liang-Barsky): a trail or a long edge that
    // leaves the tile still shows the part inside it.
    const auto clipped = [&](Vector2f& a, Vector2f& b) {
        const f32 lo[2] = {static_cast<f32>(x0), static_cast<f32>(y0)};
        const f32 hi[2] = {static_cast<f32>(x0 + tile) - 0.01f, static_cast<f32>(y0 + tile) - 0.01f};
        const f32 d[2] = {b.x - a.x, b.y - a.y};
        const f32 p0[2] = {a.x, a.y};
        f32 t0 = 0.0f;
        f32 t1 = 1.0f;
        for (int k = 0; k < 2; ++k) {
            if (std::abs(d[k]) < 1e-6f) {
                if (p0[k] < lo[k] || p0[k] > hi[k])
                    return false;
                continue;
            }
            f32 ta = (lo[k] - p0[k]) / d[k];
            f32 tb = (hi[k] - p0[k]) / d[k];
            if (ta > tb)
                std::swap(ta, tb);
            t0 = (std::max)(t0, ta);
            t1 = (std::min)(t1, tb);
            if (t0 > t1)
                return false;
        }
        const Vector2f from = a;
        a = Vector2f{from.x + d[0] * t0, from.y + d[1] * t0};
        b = Vector2f{from.x + d[0] * t1, from.y + d[1] * t1};
        return true;
    };
    for (const SheetOverlay::Face& face : overlay.faces) {
        if (face.points.size() < 3 || !facing(face.points[0], face.normal))
            continue;
        std::vector<Vector2f> drawn;
        for (const Vector3f& p : face.points) {
            Vector2f at;
            if (!project(p, at))
                break;
            drawn.push_back(at);
        }
        if (drawn.size() != face.points.size())
            continue;
        colour(face.rgb, kPick);
        canvas.FanPixels(drawn, [&](i32 x, i32 y) {
            if (x >= x0 && y >= y0 && x < x0 + tile && y < y0 + tile)
                canvas.Blend(x, y, kPick, 0.45f);
        });
        for (usize i = 0; i < drawn.size(); ++i) {
            Vector2f a = drawn[i];
            Vector2f b = drawn[(i + 1) % drawn.size()];
            if (clipped(a, b))
                canvas.Line(a.x, a.y, b.x, b.y, 1, kPick);
        }
    }
    for (const SheetOverlay::Edge& edge : overlay.edges) {
        Vector2f a;
        Vector2f b;
        colour(edge.rgb, kPick);
        if (facing(edge.a, edge.normal) && project(edge.a, a) && project(edge.b, b) && clipped(a, b))
            canvas.Line(a.x, a.y, b.x, b.y, edge.width, kPick);
    }
    for (const SheetOverlay::Point& point : overlay.points) {
        Vector2f at;
        colour(point.rgb, kPick);
        if (facing(point.at, point.normal) && project(point.at, at) && inside(at))
            canvas.Fill(static_cast<i32>(at.x) - 3, static_cast<i32>(at.y) - 3, 7, 7, kPick);
    }
    for (const SheetOverlay::Label& label : overlay.labels) {
        Vector2f at;
        colour(label.rgb, kPick);
        if (project(label.at, at) && inside(at))
            canvas.Text(static_cast<i32>(at.x) + 4, static_cast<i32>(at.y) - 10, label.text, 1, kPick);
    }
}

DebugView ViewOf(AgentShading shading) {
    switch (shading) {
    case AgentShading::Clay:
        // The viewport bar's Clay, so the word is one picture: lit grey, which
        // does not saturate under Warcraft III's SD rig as white does.
        return DebugView::LightingGrey;
    case AgentShading::Wire:
        return DebugView::WireframeWhite;
    case AgentShading::Normals:
        return DebugView::Normal;
    case AgentShading::UvChecker:
        return DebugView::UvChecker;
    default:
        return DebugView::Off;
    }
}

} // namespace

bool IsNamedView(const std::string& name) {
    for (const NamedView& v : kNamedViews)
        if (name == v.name)
            return true;
    return false;
}

AgentRenderer::AgentRenderer(renderer::RenderService& service) : service_(service) {}

AgentRenderer::~AgentRenderer() {
    Release();
}

void AgentRenderer::Release() {
    if (!target_)
        return;
    if (auto* gfx = service_.Pipeline().Gfx())
        gfx->WaitIdle();
    service_.Pipeline().DestroyTarget(target_);
    target_ = 0;
    size_ = 0;
}

bool AgentRenderer::EnsureTarget(i32 size) {
    const gfx::Format format = service_.Pipeline().CompositeColorFormat();
    if (target_ && size_ == size && format_ == static_cast<u32>(format))
        return true;
    Release();
    target_ = service_.Pipeline().CreateOffscreenTarget(size, size, format);
    size_ = target_ ? size : 0;
    format_ = static_cast<u32>(format);
    return target_ != 0;
}

Sheet AgentRenderer::Render(const SheetRequest& request) {
    Sheet sheet;
    if (!service_.Pipeline().IsDeviceReady()) {
        sheet.error = "the renderer has no device";
        return sheet;
    }
    renderer::SceneManager& scene = service_.SceneAt(request.scene);
    renderer::model::Actor* actor = scene.Actors().Find(request.actor);
    if (!actor) {
        sheet.error = "the active document has nothing on screen to render";
        return sheet;
    }
    const usize count = request.views.size();
    if (count == 0) {
        sheet.error = "no views";
        return sheet;
    }

    // The document's space to the world, and back for what the result reports.
    const Matrix44f toWorld = actor->ScaledWorldTransform();
    const Matrix44f toDocument = Matrix44f::inverse(toWorld);

    Vector3f lo{-50, -50, 0};
    Vector3f hi{50, 50, 100};
    if (request.frame) {
        // All eight corners: the drawn transform may swap which is the minimum.
        bool first = true;
        for (int i = 0; i < 8; ++i) {
            const Vector3f c{(i & 1) ? request.frame->second.x : request.frame->first.x,
                             (i & 2) ? request.frame->second.y : request.frame->first.y,
                             (i & 4) ? request.frame->second.z : request.frame->first.z};
            const Vector3f w = transform_point(c, toWorld);
            lo = first ? w : Vector3f{(std::min)(lo.x, w.x), (std::min)(lo.y, w.y), (std::min)(lo.z, w.z)};
            hi = first ? w : Vector3f{(std::max)(hi.x, w.x), (std::max)(hi.y, w.y), (std::max)(hi.z, w.z)};
            first = false;
        }
    } else if (const ModelBounds box = tools::WorldFramingBox(actor, actor->animation.ActiveSequenceIndex());
               box.valid) {
        lo = box.min;
        hi = box.max;
    }
    const Vector3f centre = (lo + hi) * 0.5f;
    const f32 radius = (std::max)(0.5f * (hi - lo).length(), 1e-3f);

    const i32 columns = request.columns > 0 ? (std::min)(request.columns, static_cast<i32>(count))
                                            : static_cast<i32>(std::ceil(std::sqrt(static_cast<f32>(count))));
    const i32 rows = static_cast<i32>((count + static_cast<usize>(columns) - 1) / static_cast<usize>(columns));
    const i32 tile = (std::max)(64, request.longEdge / (std::max)(columns, rows));
    sheet.columns = columns;
    sheet.rows = rows;
    sheet.tile = tile;
    sheet.width = tile * columns;
    sheet.height = tile * rows;

    service_.SetActiveScene(request.scene);
    if (!EnsureTarget(tile)) {
        sheet.error = "cannot create a " + std::to_string(tile) + " px offscreen target";
        return sheet;
    }

    // The guard, as the material preview pool's: the look state is global.
    renderer::RenderSettings& settings = service_.Settings();
    const DebugView savedView = settings.GetDebugView();
    const DisplayFlags savedFlags = settings.GetDisplayFlags();
    const u32 savedBackground = settings.BackgroundColorRaw();
    DisplayFlags flags = savedFlags;
    flags.showGrid = false;
    settings.SetDisplayFlags(flags);
    settings.SetDebugView(ViewOf(request.shading));
    settings.SetBackgroundColor(kBackground[0], kBackground[1], kBackground[2]);
    // The overlay holds the host's bone shapes, sized for the user's camera.
    const renderer::SceneOverlay savedOverlay = scene.Overlay();
    scene.Overlay().Clear();

    Canvas canvas(sheet.width, sheet.height, kBackground);

    const f32 tanHalf = std::tan(0.5f * kFovVertical);
    std::vector<u8> rgba;
    for (usize i = 0; i < count; ++i) {
        const ViewSpec& view = request.views[i];
        if (request.prepareTile)
            request.prepareTile(i);
        Vector3f eye;
        Vector3f target;
        if (!view.name.empty()) {
            Vector3f direction{1, 0, 0};
            for (const NamedView& named : kNamedViews)
                if (view.name == named.name)
                    direction = named.direction;
            const Vector3f toEye = Normalised(transform_normal(direction, toWorld), Vector3f{1, 0, 0});
            Vector3f right;
            Vector3f up;
            ViewBasis(toEye * -1.0f, right, up);
            const f32 distance =
                (std::max)(tools::FitDistance(lo, hi, toEye * -1.0f, right, up, tanHalf * kFill, tanHalf * kFill), radius);
            target = centre;
            eye = centre + toEye * distance;
        } else {
            eye = transform_point(view.eye, toWorld);
            target = transform_point(view.target, toWorld);
        }
        // One render of the tile from @p eye, read back into rgba.
        const auto shoot = [&](const Vector3f& from, const Vector3f& at) {
            renderer::Camera camera;
            camera.SetDirectPose(from, at);
            camera.SetFovVertical(kFovVertical);
            const f32 reach = (from - centre).length() + radius;
            const f32 farZ = (std::max)(renderer::Camera::kDefaultFarZ, 4.0f * reach);
            camera.SetClip(farZ * (renderer::Camera::kDefaultNearZ / renderer::Camera::kDefaultFarZ), farZ);
            renderer::Viewport viewport;
            viewport.scene = request.scene;
            viewport.target = target_;
            viewport.camera = &camera;
            viewport.drawImGui = false;
            service_.Pipeline().RenderViewport(viewport);
            service_.Pipeline().Present(target_);
            i32 w = 0;
            i32 h = 0;
            return service_.Pipeline().ReadbackTarget(target_, rgba, w, h) && w == tile && h == tile &&
                   rgba.size() >= static_cast<usize>(tile) * static_cast<usize>(tile) * 4;
        };
        const auto differs = [&](usize at) {
            return std::abs(rgba[at] - kBackground[0]) + std::abs(rgba[at + 1] - kBackground[1]) +
                       std::abs(rgba[at + 2] - kBackground[2]) >
                   12;
        };

        Vector3f forward = Normalised(target - eye, Vector3f{-1, 0, 0});
        Vector3f right;
        Vector3f up;
        ViewBasis(forward, right, up);
        bool read = shoot(eye, target);
        // A named view is fitted once more to what it drew: a file's extents
        // are generous, and a glow or a death pose makes them more so.
        if (read && !view.name.empty() && request.refit) {
            i32 minX = tile, minY = tile, maxX = -1, maxY = -1;
            for (i32 y = 0; y < tile; ++y)
                for (i32 x = 0; x < tile; ++x)
                    if (differs((static_cast<usize>(y) * static_cast<usize>(tile) + static_cast<usize>(x)) * 4)) {
                        minX = (std::min)(minX, x);
                        maxX = (std::max)(maxX, x);
                        minY = (std::min)(minY, y);
                        maxY = (std::max)(maxY, y);
                    }
            if (maxX >= minX) {
                const f32 half = 0.5f * static_cast<f32>(tile);
                const f32 extent = static_cast<f32>((std::max)(maxX - minX, maxY - minY) + 1) / static_cast<f32>(tile);
                const f32 cx = (0.5f * static_cast<f32>(minX + maxX) - half) / half;
                const f32 cy = (0.5f * static_cast<f32>(minY + maxY) - half) / half;
                if (extent < 0.75f * kFill || std::abs(cx) > 0.08f || std::abs(cy) > 0.08f) {
                    const f32 distance = (target - eye).length();
                    const f32 seen = distance * tanHalf; // half the view at the target's depth
                    target = target + right * (cx * seen) - up * (cy * seen);
                    const f32 fitted = distance * (std::max)(extent, 0.05f) / kFill;
                    eye = target - forward * fitted;
                    read = shoot(eye, target);
                }
            }
        }

        const i32 x0 = static_cast<i32>(i % static_cast<usize>(columns)) * tile;
        const i32 y0 = static_cast<i32>(i / static_cast<usize>(columns)) * tile;
        usize covered = 0;
        if (read) {
            for (i32 y = 0; y < tile; ++y) {
                u8* dst = &canvas.rgba[(static_cast<usize>(y0 + y) * static_cast<usize>(sheet.width) +
                                        static_cast<usize>(x0)) * 4];
                const u8* src = &rgba[static_cast<usize>(y) * static_cast<usize>(tile) * 4];
                std::memcpy(dst, src, static_cast<usize>(tile) * 4);
                for (i32 x = 0; x < tile; ++x) {
                    // The capture's alpha is the scene target's, not coverage.
                    dst[x * 4 + 3] = 255;
                    covered += differs((static_cast<usize>(y) * static_cast<usize>(tile) + static_cast<usize>(x)) * 4)
                                   ? 1
                                   : 0;
                }
            }
        } else if (sheet.error.empty()) {
            sheet.error = "the readback failed on this backend";
        }
        sheet.coverage.push_back(static_cast<f32>(covered) / static_cast<f32>(tile * tile));
        if (read && !request.overlay.Empty())
            DrawOverlay(canvas, request.overlay, toWorld, eye, forward, right, up, tanHalf, x0, y0, tile);
        if (read && i < request.tileOverlays.size())
            DrawOverlay(canvas, request.tileOverlays[i], toWorld, eye, forward, right, up, tanHalf, x0, y0, tile);

        // The document's axes as this camera sees them, in the tile's corner.
        static constexpr u8 kAxis[3][3] = {{235, 70, 70}, {90, 210, 90}, {90, 140, 255}};
        static constexpr const char* kAxisName[3] = {"X", "Y", "Z"};
        const f32 cx = static_cast<f32>(x0 + 42);
        const f32 cy = static_cast<f32>(y0 + tile - 42);
        for (int a = 0; a < 3; ++a) {
            Vector3f axis{0, 0, 0};
            axis.data[static_cast<usize>(a)] = 1.0f;
            const Vector3f d = Normalised(transform_normal(axis, toWorld), axis);
            const f32 sx = d.dot(right) * 30.0f;
            const f32 sy = -d.dot(up) * 30.0f;
            canvas.Line(cx, cy, cx + sx, cy + sy, 3, kAxis[a]);
            canvas.Text(static_cast<i32>(cx + sx * 1.3f) - 5, static_cast<i32>(cy + sy * 1.3f) - 7, kAxisName[a], 2,
                        kAxis[a]);
        }
        static constexpr u8 kWhite[3] = {240, 240, 240};
        const std::string label = view.label.empty() ? view.name : view.label;
        canvas.Text(x0 + 10, y0 + 10, label, kLabelScale, kWhite);
        // A seam between tiles.
        static constexpr u8 kSeam[3] = {20, 20, 22};
        canvas.Fill(x0, y0, tile, 1, kSeam);
        canvas.Fill(x0, y0, 1, tile, kSeam);

        SheetTile out;
        out.label = label;
        out.eye = transform_point(eye, toDocument);
        out.target = transform_point(target, toDocument);
        out.up = Normalised(transform_normal(up, toDocument), Vector3f{0, 0, 1});
        out.fovDeg = kFovVertical * 57.29578f;
        sheet.tiles.push_back(out);
    }

    scene.Overlay() = savedOverlay;
    settings.SetDebugView(savedView);
    settings.SetDisplayFlags(savedFlags);
    settings.SetBackgroundColor(static_cast<u8>(savedBackground & 0xFF), static_cast<u8>((savedBackground >> 8) & 0xFF),
                                static_cast<u8>((savedBackground >> 16) & 0xFF));
    if (!sheet.error.empty())
        return sheet;

    sheet.png = canvas.Png();
    if (sheet.png.empty())
        sheet.error = "the PNG encoder failed";
    sheet.rgba = std::move(canvas.rgba);
    return sheet;
}

Sheet SideBySide(const Sheet& left, const Sheet& right, bool below) {
    constexpr i32 kGap = 8;
    static constexpr u8 kSeam[3] = {20, 20, 22};
    Sheet out;
    out.width = below ? (std::max)(left.width, right.width) : left.width + kGap + right.width;
    out.height = below ? left.height + kGap + right.height : (std::max)(left.height, right.height);
    out.tile = left.tile;
    out.columns = below ? (std::max)(left.columns, right.columns) : left.columns + right.columns;
    out.rows = below ? left.rows + right.rows : (std::max)(left.rows, right.rows);
    Canvas canvas(out.width, out.height, kBackground);
    if (below)
        canvas.Fill(0, left.height, out.width, kGap, kSeam);
    else
        canvas.Fill(left.width, 0, kGap, out.height, kSeam);
    const auto paste = [&](const Sheet& sheet, i32 x0, i32 y0) {
        if (sheet.rgba.size() < static_cast<usize>(sheet.width) * static_cast<usize>(sheet.height) * 4)
            return;
        for (i32 y = 0; y < sheet.height; ++y)
            std::memcpy(&canvas.rgba[(static_cast<usize>(y0 + y) * static_cast<usize>(out.width) + static_cast<usize>(x0)) * 4],
                        &sheet.rgba[static_cast<usize>(y) * static_cast<usize>(sheet.width) * 4],
                        static_cast<usize>(sheet.width) * 4);
    };
    paste(left, 0, 0);
    paste(right, below ? 0 : left.width + kGap, below ? left.height + kGap : 0);
    const auto take = [&](const Sheet& half, i32 row) {
        for (i32 col = 0; col < half.columns; ++col) {
            const usize at = static_cast<usize>(row * half.columns + col);
            if (at < half.tiles.size()) {
                out.tiles.push_back(half.tiles[at]);
                out.coverage.push_back(at < half.coverage.size() ? half.coverage[at] : 0.0f);
            }
        }
    };
    if (below) {
        for (i32 row = 0; row < left.rows; ++row)
            take(left, row);
        for (i32 row = 0; row < right.rows; ++row)
            take(right, row);
    } else {
        for (i32 row = 0; row < out.rows; ++row) {
            take(left, row);
            take(right, row);
        }
    }
    out.png = canvas.Png();
    if (out.png.empty())
        out.error = "the PNG encoder failed";
    return out;
}

} // namespace whiteout::flakes::mcp
