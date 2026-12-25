#pragma once

// The layout as the UV window draws it (EDIT_MODE_UV_DESIGN.md §10.2): each
// mesh's faces, edges and dots, kept on the card as flat layers
// (renderer/imgui/flat_layer.h). The points go there when the UVs change and an
// element's mark when its state does, so moving and zooming the canvas costs
// nothing a mesh. What a hover repaints is a list of elements over them.

#include "edit/uv_pick.h"
#include "edit/uv_state.h"
#include "renderer/imgui/flat_layer.h"

#include <imgui.h>

#include <map>
#include <optional>
#include <span>
#include <vector>

namespace whiteout::flakes::renderer {
class RenderService;
}

namespace whiteout::flakes::ui {
struct UvCanvas;
}

namespace whiteout::flakes {

class UvLayoutView {
public:
    explicit UvLayoutView(renderer::RenderService& service) : service_(service) {}
    ~UvLayoutView();
    UvLayoutView(const UvLayoutView&) = delete;
    UvLayoutView& operator=(const UvLayoutView&) = delete;

    /// One mesh, as the window shows it this frame.
    struct Mesh {
        const edit::UvPickTarget& target;
        const ::whiteout::models::wem::Mesh& view;
        const edit::UvSelection* picks = nullptr;
        /// Moves with every change of the picks.
        u64 selection = 0;
        const edit::UvViewOptions& options;
        /// The island the 3D view's pointer is over, repainted here (R§6.3).
        u32 viewIsland = ::whiteout::models::wem::kInvalidIndex;
        /// Isolate's islands (§4.2), or empty for all of them.
        std::span<const u8> shown;
    };

    /// Before a frame's meshes: a mesh the last frame did not draw goes.
    void Begin();
    void Draw(ImDrawList* dl, const ui::UvCanvas& canvas, const Mesh& mesh);
    /// @p elements of @p target, drawn this frame, repainted as hovered at
    /// @p level, in a pick's own spelling (`edit::UvPickResult`). @p kept, when
    /// not 0, is what the caller numbers them by: the same number as last frame is
    /// the same elements, and nothing is listed or sent again.
    void Hover(ImDrawList* dl, const ui::UvCanvas& canvas, const edit::UvPickTarget& target,
               const ::whiteout::models::wem::Mesh& view, edit::UvLevel level, std::span<const u32> elements,
               u64 kept = 0);
    /// Every face of @p target, repainted as hovered.
    void HoverMesh(ImDrawList* dl, const ui::UvCanvas& canvas, const edit::UvPickTarget& target);
    /// After the last of them.
    void End();
    /// Everything goes: the window is not shown.
    void Clear();

private:
    /// What a kind's marks were made from.
    struct MarksOf {
        u64 target = 0;
        u64 selection = 0;
        edit::UvLevel level = edit::UvLevel::Vertex;
        bool stretch = false;
        f32 threshold = 0.0f;
        u32 viewIsland = 0;
        std::vector<u8> shown;
        bool operator==(const MarksOf&) const = default;
    };
    /// A stack's count at its lead island's centre (EDIT_MODE_UV_AUDIT.md S2).
    struct Stack {
        Vector2f low{0, 0};
        Vector2f high{0, 0};
        u32 members = 0;
        u32 taken = 0;
    };
    struct Layer {
        /// The target its points were sent from, and the one its numbering was:
        /// a drag moves the points and leaves that.
        u64 target = 0;
        u64 made = 0;
        bool drawn = false;
        renderer::dear_imgui::FlatArray points;
        renderer::dear_imgui::FlatArray triangles;
        renderer::dear_imgui::FlatArray edges;
        /// Per face, its first triangle, and one past the last.
        std::vector<u32> triangleOf;
        renderer::dear_imgui::FlatArray faceMarks;
        renderer::dear_imgui::FlatArray edgeMarks;
        renderer::dear_imgui::FlatArray dotMarks;
        renderer::dear_imgui::FlatArray pinMarks;
        std::optional<MarksOf> facesMarked;
        std::optional<MarksOf> edgesMarked;
        std::optional<MarksOf> dotsMarked;
        std::optional<MarksOf> pinsMarked;
        std::optional<MarksOf> stacksCounted;
        std::vector<Stack> stacks;
    };

    void Send(gfx::IGFXDevice& device, Layer& layer, const edit::UvPickTarget& target);
    void MarkFaces(gfx::IGFXDevice& device, Layer& layer, const Mesh& mesh);
    void MarkEdges(gfx::IGFXDevice& device, Layer& layer, const Mesh& mesh);
    void MarkDots(gfx::IGFXDevice& device, Layer& layer, const Mesh& mesh);
    void MarkPins(gfx::IGFXDevice& device, Layer& layer, const Mesh& mesh);
    void CountStacks(Layer& layer, const Mesh& mesh);
    void DrawStacks(ImDrawList* dl, const ui::UvCanvas& canvas, const Layer& layer) const;
    void Release(Layer& layer);
    Layer* Drawn(const edit::UvPickTarget& target);
    /// A hover's elements as numbers into its layer's arrays, on the card.
    struct Listed {
        /// One kind's: its first number and how many.
        struct Run {
            u32 first = 0;
            u32 count = 0;
        };
        renderer::dear_imgui::FlatArray array;
        std::vector<u32> numbers;
        bool changed = false;
    };
    struct Runs {
        Listed::Run triangles;
        Listed::Run lines;
        Listed::Run dots;
    };
    Runs List(Listed& into, const Layer& layer, const edit::UvPickTarget& target,
              const ::whiteout::models::wem::Mesh& view, edit::UvLevel level, std::span<const u32> elements) const;

    renderer::RenderService& service_;
    std::map<u32, Layer> layers_; ///< By mesh.
    /// The hover the caller numbers, and every other one of this frame.
    Listed kept_;
    u64 keptOf_ = 0;
    Runs keptRuns_;
    Listed listed_;
    /// Scratch of the marks being made.
    std::vector<u32> marks_;
};

} // namespace whiteout::flakes
