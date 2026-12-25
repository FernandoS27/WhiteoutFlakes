#include "ui/workspaces/uv/uv_layout_view.h"

#include "renderer/render_pipeline.h"
#include "renderer/render_service.h"
#include "ui/color_theme.h"
#include "ui/uv_canvas.h"

#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/uv/flatten.h>
#include <whiteout/models/wem/geometry/uv/layout.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>

namespace whiteout::flakes {

namespace {

namespace geom = ::whiteout::models::wem::geom;
namespace uv = ::whiteout::models::wem::geom::uv;
namespace wem = ::whiteout::models::wem;

using renderer::dear_imgui::DrawFlat;
using renderer::dear_imgui::FlatInk;
using renderer::dear_imgui::FlatKind;
using renderer::dear_imgui::FlatShape;
using renderer::dear_imgui::FlatView;

// The element display's two colours (§10.1): a selection and a hover repaint
// the element itself, in the theme's colours for them (ui/color_theme.h), which
// are the 3D view's.
ImU32 Themed(const ui::Rgba& c, int alpha) {
    return IM_COL32(static_cast<int>(c.r * 255.0f + 0.5f), static_cast<int>(c.g * 255.0f + 0.5f),
                    static_cast<int>(c.b * 255.0f + 0.5f), alpha);
}
ImU32 SelectedInk() {
    return Themed(ui::Colors().selected, 255);
}
ImU32 HoveredInk() {
    return Themed(ui::Colors().hovered, 255);
}
ImU32 SelectedFill() {
    return Themed(ui::Colors().selected, 70);
}
ImU32 HoveredFill() {
    return Themed(ui::Colors().hovered, 60);
}

constexpr ImU32 kCage = IM_COL32(170, 190, 220, 210);
constexpr ImU32 kFaceFill = IM_COL32(120, 160, 220, 34);
/// A touched island (R§4.1): the same fill, warmer.
constexpr ImU32 kTouchedFill = IM_COL32(220, 170, 110, 40);
/// A locked island's hatch (R§4.2).
constexpr ImU32 kHatch = IM_COL32(200, 205, 215, 90);
constexpr ImU32 kSeam = IM_COL32(235, 80, 70, 255);
constexpr ImU32 kPin = IM_COL32(230, 40, 40, 255);
/// A stack's count (EDIT_MODE_UV_AUDIT.md S2): read, not a selection.
constexpr ImU32 kStackCount = IM_COL32(235, 238, 245, 230);
constexpr f32 kDash = 6.0f;

/// The marks' inks, in the order each draw lists them; 0 draws nothing.
enum FaceInk : u32 { kFacePlain = 1, kFaceTouched, kFaceUnderView, kFaceSelected, kFaceStretch };
enum EdgeInk : u32 { kEdgeCage = 1, kEdgeBorder, kEdgeCut, kEdgeMark, kEdgeSelected };
enum DotInk : u32 { kDotCage = 1, kDotSelected };

/// Stretch 1 is isometric; the heat reaches full red at the panel's threshold.
ImU32 Heat(f32 stretch, f32 threshold) {
    const f32 t = std::clamp((stretch - 1.0f) / std::max(threshold - 1.0f, 1e-3f), 0.0f, 1.0f);
    return IM_COL32(static_cast<int>(60 + 195 * t), static_cast<int>(120 * (1.0f - t) + 40), 60, 90);
}
constexpr int kHeatAlpha = 90;

FlatView ViewOf(const ui::UvCanvas& canvas) {
    const ImVec2 origin = canvas.ToScreen(Vector2f{0.0f, 0.0f});
    return {origin.x, origin.y, canvas.zoom, canvas.zoom};
}

bool Hidden(std::span<const u8> shown, u32 island) {
    return !shown.empty() && (island >= shown.size() || !shown[island]);
}

/// The UV edge @p side names, or none.
u32 EdgeOfSide(const edit::UvPickTarget& target, const geom::Topology& topology, u32 side) {
    if (side >= topology.halfedgeCount())
        return wem::kInvalidIndex;
    const geom::FaceId face = topology.face(geom::HalfedgeId(side));
    if (!face.valid() || face.value() + 1 >= target.faceOffsets.size())
        return wem::kInvalidIndex;
    for (u32 i = target.faceOffsets[face.value()]; i < target.faceOffsets[face.value() + 1]; ++i)
        if (const u32 e = target.faceEdges[i]; e < target.edgeHalfedge.size() && target.edgeHalfedge[e] == side)
            return e;
    return wem::kInvalidIndex;
}

} // namespace

// ---- What is kept -------------------------------------------------------------

UvLayoutView::~UvLayoutView() {
    Clear();
}

void UvLayoutView::Release(Layer& layer) {
    if (gfx::IGFXDevice* device = service_.Pipeline().Gfx())
        for (renderer::dear_imgui::FlatArray* array :
             {&layer.points, &layer.triangles, &layer.edges, &layer.faceMarks, &layer.edgeMarks, &layer.dotMarks,
              &layer.pinMarks})
            array->Release(*device);
}

void UvLayoutView::Clear() {
    if (layers_.empty())
        return;
    for (auto& [mesh, layer] : layers_)
        Release(layer);
    layers_.clear();
    if (gfx::IGFXDevice* device = service_.Pipeline().Gfx()) {
        kept_.array.Release(*device);
        listed_.array.Release(*device);
    }
    kept_.numbers = {};
    listed_.numbers = {};
    keptOf_ = 0;
    marks_ = {};
}

void UvLayoutView::Begin() {
    for (auto it = layers_.begin(); it != layers_.end();) {
        if (!it->second.drawn) {
            Release(it->second);
            it = layers_.erase(it);
            continue;
        }
        it->second.drawn = false;
        ++it;
    }
    listed_.numbers.clear();
}

void UvLayoutView::End() {
    gfx::IGFXDevice* device = service_.Pipeline().Gfx();
    for (Listed* listed : {&kept_, &listed_})
        if (device && std::exchange(listed->changed, false))
            listed->array.Rewrite<u32>(*device, listed->numbers);
}

UvLayoutView::Layer* UvLayoutView::Drawn(const edit::UvPickTarget& target) {
    const auto it = layers_.find(target.mesh);
    return it != layers_.end() && it->second.drawn ? &it->second : nullptr;
}

// ---- A mesh -------------------------------------------------------------------

void UvLayoutView::Draw(ImDrawList* dl, const ui::UvCanvas& canvas, const Mesh& mesh) {
    gfx::IGFXDevice* device = service_.Pipeline().Gfx();
    if (!device)
        return;
    Layer& layer = layers_[mesh.target.mesh];
    layer.drawn = true;
    if (layer.target != mesh.target.serial)
        Send(*device, layer, mesh.target);

    const edit::UvViewOptions& options = mesh.options;
    const FlatView view = ViewOf(canvas);
    // Every kind's marks say what they were made from, and what they do not
    // depend on stays out of it: a drag moves the points alone.
    MarksOf from;
    from.target = mesh.target.made;
    from.shown.assign(mesh.shown.begin(), mesh.shown.end());
    const auto marked = [&](std::optional<MarksOf>& have, bool holdsSelection, auto&& make) {
        MarksOf want = from;
        want.selection = holdsSelection && mesh.picks ? mesh.selection + 1 : 0;
        want.level = options.level;
        if (&have == &layer.facesMarked) {
            want.stretch = options.stretch;
            want.threshold = options.stretch ? options.stretchThreshold : 0.0f;
            want.viewIsland = mesh.viewIsland;
        }
        if (want.stretch || &have == &layer.stacksCounted)
            want.target = mesh.target.serial;
        if (have == want)
            return;
        make();
        have = std::move(want);
    };
    const bool byFace = options.level == edit::UvLevel::Face || options.level == edit::UvLevel::Island;
    marked(layer.facesMarked, byFace, [&] { MarkFaces(*device, layer, mesh); });
    marked(layer.edgesMarked, options.level == edit::UvLevel::Edge, [&] { MarkEdges(*device, layer, mesh); });
    marked(layer.dotsMarked, options.level == edit::UvLevel::Vertex, [&] { MarkDots(*device, layer, mesh); });
    marked(layer.pinsMarked, false, [&] { MarkPins(*device, layer, mesh); });
    marked(layer.stacksCounted, true, [&] { CountStacks(layer, mesh); });

    const FlatInk faces[] = {{kFaceFill},
                             {kTouchedFill},
                             {HoveredFill()},
                             {SelectedFill()},
                             {.color = IM_COL32(0, 0, 0, kHeatAlpha), .ownColor = true}};
    DrawFlat(dl, {&layer.points, &layer.triangles, FlatKind::Triangles}, view, layer.faceMarks, faces, kHatch);
    const FlatInk edges[] = {{kCage, 1.0f}, {kCage, 1.5f}, {kSeam, 2.0f}, {kSeam, 2.0f, kDash}, {SelectedInk(), 2.5f}};
    DrawFlat(dl, {&layer.points, &layer.edges, FlatKind::Lines}, view, layer.edgeMarks, edges);
    const FlatInk dots[] = {{kCage, 2.0f}, {SelectedInk(), 4.0f}};
    DrawFlat(dl, {&layer.points, nullptr, FlatKind::Dots}, view, layer.dotMarks, dots);
    const FlatInk pins[] = {{kPin, 3.5f}};
    DrawFlat(dl, {&layer.points, nullptr, FlatKind::Dots}, view, layer.pinMarks, pins);
    DrawStacks(dl, canvas, layer);
}

void UvLayoutView::Send(gfx::IGFXDevice& device, Layer& layer, const edit::UvPickTarget& target) {
    layer.points.Rewrite<Vector2f>(device, target.wedgeUv);
    layer.target = target.serial;
    if (layer.made == target.made)
        return;
    layer.made = target.made;
    const u32 faces = target.faceOffsets.empty() ? 0 : static_cast<u32>(target.faceOffsets.size() - 1);
    layer.triangleOf.assign(static_cast<usize>(faces) + 1, 0);
    std::vector<u32> triangles;
    triangles.reserve(target.faceWedges.size() * 3);
    for (u32 f = 0; f < faces; ++f) {
        const u32 begin = target.faceOffsets[f];
        for (u32 i = begin + 1; i + 1 < target.faceOffsets[f + 1]; ++i)
            triangles.insert(triangles.end(),
                             {target.faceWedges[begin], target.faceWedges[i], target.faceWedges[i + 1]});
        layer.triangleOf[f + 1] = static_cast<u32>(triangles.size() / 3);
    }
    layer.triangles.Set<u32>(device, triangles);
    layer.edges.Set<u32>(device, target.edgeWedges);
}

void UvLayoutView::MarkFaces(gfx::IGFXDevice& device, Layer& layer, const Mesh& mesh) {
    // Filled faintly, selected ones in the selection's colour, or the stretch
    // heat; a locked island hatched, a repaint of it rather than a badge
    // beside it.
    const edit::UvPickTarget& target = mesh.target;
    const u32 set = mesh.options.set;
    const bool byFace = mesh.options.level == edit::UvLevel::Face || mesh.options.level == edit::UvLevel::Island;
    const std::span<const u8> pins =
        mesh.view.attributes.get<const u8>(geom::names::uvPin(set), geom::Domain::Halfedge);
    const std::span<const u8> free = mesh.view.attributes.get<const u8>(geom::names::uvFree(set), geom::Domain::Face);
    std::vector<f32> stretch;
    if (mesh.options.stretch)
        stretch = uv::FaceStretch(mesh.view, target.islands, set);
    std::vector<u8> locked(target.islands.count, 0);
    if (!pins.empty())
        for (u32 island = 0; island < target.islands.count; ++island)
            locked[island] = uv::IslandIsPinned(mesh.view, target.islands, island, set) ? 1 : 0;

    marks_.assign(layer.triangles.Count() / 3, 0);
    for (u32 f = 0; f + 1 < layer.triangleOf.size(); ++f) {
        const u32 island = target.islands.islandOf(f);
        if (Hidden(mesh.shown, island))
            continue;
        u32 mark = f < free.size() && free[f] != 0 ? kFaceTouched : kFacePlain;
        if (f < stretch.size())
            mark = renderer::dear_imgui::FlatOwnColour(kFaceStretch, Heat(stretch[f], mesh.options.stretchThreshold));
        if (island != wem::kInvalidIndex && island == mesh.viewIsland)
            mark = kFaceUnderView;
        if (byFace && mesh.picks && mesh.picks->faces.Contains(f))
            mark = kFaceSelected;
        if (island < locked.size() && locked[island] != 0)
            mark |= renderer::dear_imgui::kFlatHatched;
        std::fill(marks_.begin() + layer.triangleOf[f], marks_.begin() + layer.triangleOf[f + 1], mark);
    }
    layer.faceMarks.Rewrite<u32>(device, marks_);
}

void UvLayoutView::MarkEdges(gfx::IGFXDevice& device, Layer& layer, const Mesh& mesh) {
    // The cage, a cut in the seam colour, a mark no solve has opened yet dashed
    // in it (U4) -- one that cuts nothing, a slit touching no border, too -- a
    // selected edge in the selection's colour.
    const edit::UvPickTarget& target = mesh.target;
    const geom::Topology& topology = mesh.view.topology();
    marks_.assign(target.edgeHalfedge.size(), 0);
    for (u32 e = 0; e < marks_.size(); ++e) {
        const geom::HalfedgeId side(target.edgeHalfedge[e]);
        if (Hidden(mesh.shown, target.islands.islandOf(topology.face(side).value())))
            continue;
        const u8 state = target.EdgeStateOf(geom::Topology::edge(side).value());
        const bool mark = (state & edit::UvPickTarget::kEdgeMarked) &&
                          !(state & (edit::UvPickTarget::kEdgeCut | edit::UvPickTarget::kEdgeBorder));
        if (mesh.options.level == edit::UvLevel::Edge && mesh.picks && mesh.picks->edges.Contains(side.value()))
            marks_[e] = kEdgeSelected;
        else if ((state & edit::UvPickTarget::kEdgePending) || mark)
            marks_[e] = kEdgeMark;
        else if (state & edit::UvPickTarget::kEdgeCut)
            marks_[e] = kEdgeCut;
        else
            marks_[e] = (state & edit::UvPickTarget::kEdgeBorder) ? kEdgeBorder : kEdgeCage;
    }
    layer.edgeMarks.Rewrite<u32>(device, marks_);
}

void UvLayoutView::MarkDots(gfx::IGFXDevice& device, Layer& layer, const Mesh& mesh) {
    // One dot per wedge, at the Vertex level alone.
    const uv::UvIslands& islands = mesh.target.islands;
    marks_.clear();
    if (mesh.options.level == edit::UvLevel::Vertex) {
        marks_.assign(mesh.target.wedgeUv.size(), 0);
        for (u32 w = 0; w < marks_.size(); ++w)
            if (!Hidden(mesh.shown, w < islands.wedgeIsland.size() ? islands.wedgeIsland[w] : wem::kInvalidIndex))
                marks_[w] = kDotCage;
        if (mesh.picks)
            for (const u32 c : mesh.picks->corners.Items())
                if (const u32 w = islands.wedgeOf(geom::HalfedgeId(c)); w < marks_.size() && marks_[w] != 0)
                    marks_[w] = kDotSelected;
    }
    layer.dotMarks.Rewrite<u32>(device, marks_);
}

void UvLayoutView::MarkPins(gfx::IGFXDevice& device, Layer& layer, const Mesh& mesh) {
    const uv::UvIslands& islands = mesh.target.islands;
    const std::span<const u8> pins =
        mesh.view.attributes.get<const u8>(geom::names::uvPin(mesh.options.set), geom::Domain::Halfedge);
    marks_.clear();
    for (u32 c = 0; c < pins.size(); ++c) {
        if (pins[c] == 0)
            continue;
        const u32 w = islands.wedgeOf(geom::HalfedgeId(c));
        if (w >= mesh.target.wedgeUv.size() ||
            Hidden(mesh.shown, w < islands.wedgeIsland.size() ? islands.wedgeIsland[w] : wem::kInvalidIndex))
            continue;
        marks_.resize(mesh.target.wedgeUv.size(), 0);
        marks_[w] = 1;
    }
    layer.pinMarks.Rewrite<u32>(device, marks_);
}

// ---- Stacks -------------------------------------------------------------------

void UvLayoutView::CountStacks(Layer& layer, const Mesh& mesh) {
    // How many twins a stack has, or how many the selection holds while it
    // holds only some. A count, not a mark: the selection still repaints the
    // faces.
    const edit::UvPickTarget& target = mesh.target;
    const u32 count = target.islands.count;
    std::vector<u32> members(count, 0);
    for (u32 i = 0; i < count; ++i)
        if (i < target.stackOf.size())
            ++members[target.stackOf[i]];
    layer.stacks.clear();
    if (std::none_of(members.begin(), members.end(), [](u32 n) { return n >= 2; }))
        return;
    std::vector<u8> held(count, 0);
    if (mesh.picks) {
        const geom::Topology& topology = mesh.view.topology();
        const auto hold = [&](geom::FaceId f) {
            if (const u32 island = f.valid() ? target.islands.islandOf(f.value()) : wem::kInvalidIndex;
                island < count)
                held[island] = 1;
        };
        const edit::UvLevel level = mesh.options.level;
        if (level == edit::UvLevel::Face || level == edit::UvLevel::Island) {
            for (const u32 f : mesh.picks->faces.Items())
                hold(geom::FaceId(f));
        } else {
            for (const u32 h : mesh.picks->At(level).Items())
                if (h < topology.halfedgeCount())
                    hold(topology.face(geom::HalfedgeId(h)));
        }
    }
    std::vector<u32> taken(count, 0);
    for (u32 i = 0; i < count; ++i)
        if (i < target.stackOf.size() && held[i])
            ++taken[target.stackOf[i]];
    for (u32 lead = 0; lead < count; ++lead) {
        if (members[lead] < 2 || Hidden(mesh.shown, lead))
            continue;
        Stack stack{{1e30f, 1e30f}, {-1e30f, -1e30f}, members[lead], taken[lead]};
        for (const u32 f : target.islands.facesOf(lead))
            for (u32 i = target.faceOffsets[f]; i < target.faceOffsets[f + 1]; ++i) {
                const Vector2f& p = target.wedgeUv[target.faceWedges[i]];
                stack.low = {std::min(stack.low.x, p.x), std::min(stack.low.y, p.y)};
                stack.high = {std::max(stack.high.x, p.x), std::max(stack.high.y, p.y)};
            }
        layer.stacks.push_back(stack);
    }
}

void UvLayoutView::DrawStacks(ImDrawList* dl, const ui::UvCanvas& canvas, const Layer& layer) const {
    for (const Stack& stack : layer.stacks) {
        const ImVec2 a = canvas.ToScreen(stack.low);
        const ImVec2 b = canvas.ToScreen(stack.high);
        // Only where the island is big enough on screen to carry it.
        if (std::abs(b.x - a.x) < 24.0f || std::abs(b.y - a.y) < 16.0f)
            continue;
        char text[32];
        if (stack.taken == 0 || stack.taken == stack.members)
            std::snprintf(text, sizeof(text), "\xC3\x97%u", stack.members);
        else
            std::snprintf(text, sizeof(text), "%u/%u", stack.taken, stack.members);
        const ImVec2 size = ImGui::CalcTextSize(text);
        const ImVec2 at((a.x + b.x - size.x) * 0.5f, (a.y + b.y - size.y) * 0.5f);
        dl->AddText(ImVec2(at.x + 1.0f, at.y + 1.0f), IM_COL32(0, 0, 0, 160), text);
        dl->AddText(at, kStackCount, text);
    }
}

// ---- The hover ----------------------------------------------------------------

void UvLayoutView::HoverMesh(ImDrawList* dl, const ui::UvCanvas& canvas, const edit::UvPickTarget& target) {
    if (const Layer* layer = Drawn(target))
        DrawFlat(dl, {&layer->points, &layer->triangles, FlatKind::Triangles}, ViewOf(canvas), {HoveredFill()});
}

UvLayoutView::Runs UvLayoutView::List(Listed& into, const Layer& layer, const edit::UvPickTarget& target,
                                      const wem::Mesh& view, edit::UvLevel level,
                                      std::span<const u32> elements) const {
    const geom::Topology& topology = view.topology();
    std::vector<u32>& numbers = into.numbers;
    into.changed = true;
    Runs runs;
    const auto list = [&](Listed::Run& run, auto&& add) {
        run.first = static_cast<u32>(numbers.size());
        add();
        run.count = static_cast<u32>(numbers.size()) - run.first;
    };
    const auto sidesOf = [&](u32 f, auto&& each) {
        if (f + 1 < target.faceOffsets.size())
            for (u32 i = target.faceOffsets[f]; i < target.faceOffsets[f + 1]; ++i)
                if (const u32 e = target.faceEdges[i]; e < target.edgeHalfedge.size())
                    each(e);
    };
    switch (level) {
    case edit::UvLevel::Vertex:
        list(runs.dots, [&] {
            u32 last = wem::kInvalidIndex;
            for (const u32 c : elements)
                if (const u32 w = target.islands.wedgeOf(geom::HalfedgeId(c));
                    w < target.wedgeUv.size() && w != last)
                    numbers.push_back(last = w);
        });
        break;
    case edit::UvLevel::Edge:
        list(runs.lines, [&] {
            for (const u32 side : elements)
                if (const u32 e = EdgeOfSide(target, topology, side); e != wem::kInvalidIndex)
                    numbers.push_back(e);
        });
        break;
    case edit::UvLevel::Island:
        // A tint and the line round it, as the 3D view has it: every edge of a
        // dense island would be a solid block.
        list(runs.triangles, [&] {
            for (const u32 f : elements)
                if (f + 1 < layer.triangleOf.size())
                    for (u32 t = layer.triangleOf[f]; t < layer.triangleOf[f + 1]; ++t)
                        numbers.push_back(t);
        });
        list(runs.lines, [&] {
            for (const u32 f : elements)
                sidesOf(f, [&](u32 e) {
                    const geom::HalfedgeId side(target.edgeHalfedge[e]);
                    if (target.EdgeStateOf(geom::Topology::edge(side).value()) &
                        (edit::UvPickTarget::kEdgeCut | edit::UvPickTarget::kEdgeBorder))
                        numbers.push_back(e);
                });
        });
        break;
    default:
        list(runs.lines, [&] {
            for (const u32 f : elements)
                sidesOf(f, [&](u32 e) { numbers.push_back(e); });
        });
        break;
    }
    return runs;
}

void UvLayoutView::Hover(ImDrawList* dl, const ui::UvCanvas& canvas, const edit::UvPickTarget& target,
                         const wem::Mesh& view, edit::UvLevel level, std::span<const u32> elements, u64 kept) {
    const Layer* layer = Drawn(target);
    if (!layer || !view.hasConnectivity())
        return;
    Listed& from = kept != 0 ? kept_ : listed_;
    Runs runs = keptRuns_;
    if (kept == 0) {
        runs = List(from, *layer, target, view, level, elements);
    } else if (kept != keptOf_) {
        from.numbers.clear();
        runs = keptRuns_ = List(from, *layer, target, view, level, elements);
        keptOf_ = kept;
    }
    const FlatView at = ViewOf(canvas);
    const auto draw = [&](const FlatShape& shape, const Listed::Run& run, const FlatInk& ink) {
        if (run.count != 0)
            DrawFlat(dl, shape, at, from.array, run.first, run.count, ink);
    };
    draw({&layer->points, &layer->triangles, FlatKind::Triangles}, runs.triangles, {HoveredFill()});
    draw({&layer->points, &layer->edges, FlatKind::Lines}, runs.lines,
         {HoveredInk(), level == edit::UvLevel::Edge ? 2.5f : 2.0f});
    draw({&layer->points, nullptr, FlatKind::Dots}, runs.dots, {.color = HoveredInk(), .size = 5.5f, .ring = 2.0f});
}

} // namespace whiteout::flakes
