#pragma once

// ============================================================================
// The agent's eyes (MCP_SERVER_PLAN.md M0.6): a document's scene rendered from
// agent cameras into an offscreen target, read back and composed on the CPU
// into one labelled contact sheet with an axis triad per tile. The user's
// camera, debug view, grid and overlay are put back exactly as they were.
//
// It follows the material preview pool's sequence: the target in
// CompositeColorFormat (so the readback bytes are already display bytes), the
// global look state saved and set around the pass, RenderViewport with
// drawImGui off, then Present to flush it.
//
// Every position here is in DOCUMENT space (+X forward, +Y left, +Z up) on the
// way in and on the way out; the actor's drawn transform maps it to the world.
// ============================================================================

#include "renderer/types.h"
#include "whiteout/flakes/display.h"
#include "whiteout/flakes/types.h"

#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace whiteout::flakes::renderer {
class RenderService;
using SceneId = u32;
} // namespace whiteout::flakes::renderer

namespace whiteout::flakes::mcp {

enum class AgentShading : u8 { Lit, Clay, Wire, Normals, UvChecker };

/// A named view (`front` .. `iso`) or, when @ref name is empty, a camera at
/// @ref eye looking at @ref target.
struct ViewSpec {
    std::string name;
    Vector3f eye{0, 0, 0};
    Vector3f target{0, 0, 0};
    std::string label;
};

/// What a render draws over each tile, in document space (M2.6): the
/// selection as it stands. A face, edge or point turned away from a tile's
/// camera is left out; nothing hides what lies behind another surface.
struct SheetOverlay {
    /// The selection's orange, and the bones' cyan.
    static constexpr u32 kPicked = 0xFF961E;
    static constexpr u32 kBone = 0x46D2F0;
    struct Face {
        std::vector<Vector3f> points;
        Vector3f normal{0, 0, 0};
        u32 rgb = kPicked;
    };
    struct Edge {
        Vector3f a{0, 0, 0};
        Vector3f b{0, 0, 0};
        Vector3f normal{0, 0, 0}; ///< Zero: always drawn.
        u32 rgb = kPicked;
        u8 width = 3; ///< Pixels: a wireframe's dense lines take 1.
    };
    struct Point {
        Vector3f at{0, 0, 0};
        Vector3f normal{0, 0, 0};
        u32 rgb = kPicked;
    };
    /// A few words where a point stands: a record's id and mass.
    struct Label {
        Vector3f at{0, 0, 0};
        std::string text;
        u32 rgb = kPicked;
    };
    std::vector<Face> faces;
    std::vector<Edge> edges;
    std::vector<Point> points;
    std::vector<Label> labels;

    bool Empty() const {
        return faces.empty() && edges.empty() && points.empty() && labels.empty();
    }
};

struct SheetRequest {
    renderer::SceneId scene = 0;
    u32 actor = 0;
    std::vector<ViewSpec> views;
    AgentShading shading = AgentShading::Lit;
    /// The sheet's long edge in pixels.
    i32 longEdge = 1536;
    /// A document-space box (min, max) the named views frame instead of the
    /// model's own.
    std::optional<std::pair<Vector3f, Vector3f>> frame;
    /// Fit each named view once more to what its tile drew. Off for a strip,
    /// whose tiles share one camera so motion reads as motion.
    bool refit = true;
    /// Tiles per row; 0 lays them out as square as they go. A row per clip
    /// sets it (MCP_NEXT_PLAN.md 9.3).
    i32 columns = 0;
    /// Before each tile renders: a pose, a time.
    std::function<void(usize tile)> prepareTile;
    SheetOverlay overlay;
    /// Per tile, drawn after @ref overlay: what moves with each tile's pose.
    std::vector<SheetOverlay> tileOverlays;
};

struct SheetTile {
    std::string label;
    Vector3f eye{0, 0, 0};
    Vector3f target{0, 0, 0};
    Vector3f up{0, 0, 1};
    f32 fovDeg = 0.0f;
};

struct Sheet {
    std::vector<u8> png;
    i32 width = 0;
    i32 height = 0;
    i32 columns = 0;
    i32 rows = 0;
    i32 tile = 0;
    std::vector<SheetTile> tiles;
    /// Why nothing was rendered; empty on success.
    std::string error;
    /// The share of each tile's pixels that differ from the background.
    std::vector<f32> coverage;
    /// The sheet's RGBA before encoding, for `SideBySide`.
    std::vector<u8> rgba;
};

/// @p left and @p right as one sheet, a seam between: a render beside the same
/// cameras' render of another document (9.4). Tiles are row-major across both.
/// @p below stacks @p right under @p left instead: a strip's rows.
Sheet SideBySide(const Sheet& left, const Sheet& right, bool below = false);

/// The named views, in the order `render`'s schema lists them.
bool IsNamedView(const std::string& name);

class AgentRenderer {
public:
    explicit AgentRenderer(renderer::RenderService& service);
    ~AgentRenderer();

    AgentRenderer(const AgentRenderer&) = delete;
    AgentRenderer& operator=(const AgentRenderer&) = delete;

    /// Main thread, in the frame's offscreen slot. Leaves the active scene on
    /// whatever RenderViewport set; the caller re-publishes the document's.
    Sheet Render(const SheetRequest& request);

    /// Drop the target while the device is still alive.
    void Release();

private:
    bool EnsureTarget(i32 size);

    renderer::RenderService& service_;
    RenderTargetId target_ = 0;
    i32 size_ = 0;
    u32 format_ = 0;
};

} // namespace whiteout::flakes::mcp
