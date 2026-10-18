// Debug views, the device-free half (DEBUG_VIEW_DESIGN.md): which passes a
// view keeps, which menu lists it, the integer the hosts persist, and the
// constant-buffer layout every debug shader reads.

#include <catch2/catch_test_macros.hpp>

#include "core/debug_view.h"
#include "renderer/render_settings.h"
#include "whiteout/flakes/enums.h"

#include <cstddef>

using namespace whiteout::flakes;
using renderer::RenderSettings;
using renderer::core::DebugFrame;
using renderer::core::DebugViewCbData;
using renderer::core::DebugViewKind;
using renderer::core::KindOf;
using renderer::core::ResolveDebugFrame;

namespace {

constexpr u8 kLastView = static_cast<u8>(DebugView::UvChecker2);

} // namespace

TEST_CASE("Off leaves every pass alone", "[debug_view]") {
    const DebugFrame f = ResolveDebugFrame(DebugView::Off);
    CHECK_FALSE(f.Active());
    CHECK_FALSE(f.debugSurfaces);
    CHECK(f.gtao);
    CHECK_FALSE(f.gtaoAoOnly);
    CHECK(f.deferredLights);
    CHECK(f.bloom);
    CHECK(f.dof);
    CHECK(f.refraction);
    CHECK(f.distortion);
    CHECK(f.tonemap);
    CHECK(f.effects);
}

TEST_CASE("A channel view keeps nothing that repaints colour", "[debug_view]") {
    for (DebugView v :
         {DebugView::Albedo, DebugView::Normal, DebugView::TextureMip, DebugView::LightCount,
          DebugView::Roughness, DebugView::Emissive, DebugView::VertexNormal, DebugView::Opacity}) {
        CAPTURE(static_cast<int>(v));
        const DebugFrame f = ResolveDebugFrame(v);
        CHECK(KindOf(v) == DebugViewKind::Channel);
        CHECK(f.debugSurfaces);
        CHECK_FALSE(f.gtao);
        CHECK_FALSE(f.deferredLights);
        CHECK_FALSE(f.bloom);
        CHECK_FALSE(f.dof);
        CHECK_FALSE(f.refraction);
        CHECK_FALSE(f.distortion);
        // The copy, so the channel reaches the screen as computed.
        CHECK_FALSE(f.tonemap);
        CHECK_FALSE(f.effects);
    }
}

TEST_CASE("A lighting view keeps the lights and the tonemap", "[debug_view]") {
    for (DebugView v : {DebugView::LightingWhite, DebugView::LightingGrey, DebugView::SpecularOnly,
                        DebugView::NoOrm}) {
        CAPTURE(static_cast<int>(v));
        const DebugFrame f = ResolveDebugFrame(v);
        CHECK(KindOf(v) == DebugViewKind::Lighting);
        CHECK(f.debugSurfaces);
        CHECK(f.deferredLights);
        CHECK(f.tonemap);
        // The debug programs write no G-buffer for GTAO to read.
        CHECK_FALSE(f.gtao);
        CHECK_FALSE(f.bloom);
        CHECK_FALSE(f.effects);
    }
}

TEST_CASE("A wireframe view keeps nothing that repaints colour", "[debug_view]") {
    for (DebugView v : {DebugView::Wireframe, DebugView::WireframeVertices,
                        DebugView::WireframeTeamColor, DebugView::SeeThrough}) {
        CAPTURE(static_cast<int>(v));
        const DebugFrame f = ResolveDebugFrame(v);
        CHECK(KindOf(v) == DebugViewKind::Wireframe);
        CHECK(f.Active());
        CHECK(f.overlay.Any());
        CHECK_FALSE(f.gtao);
        CHECK_FALSE(f.deferredLights);
        CHECK_FALSE(f.bloom);
        CHECK_FALSE(f.tonemap);
        CHECK_FALSE(f.effects);
    }
}

TEST_CASE("The white mesh is lit as the white lighting view, under its edges", "[debug_view]") {
    const DebugFrame f = ResolveDebugFrame(DebugView::WireframeWhite);
    CHECK(KindOf(DebugView::WireframeWhite) == DebugViewKind::Wireframe);
    CHECK(f.drawSurfaces);
    CHECK(f.debugSurfaces);
    CHECK(f.surfaceView == DebugView::LightingWhite);
    // What a lighting view keeps, because these surfaces are lit.
    CHECK(f.deferredLights);
    CHECK(f.tonemap);
    CHECK_FALSE(f.gtao);
    CHECK_FALSE(f.bloom);
    CHECK_FALSE(f.effects);
    CHECK(f.overlay.edges);
    CHECK(f.overlay.occluded);
    CHECK_FALSE(f.overlay.faces);
    CHECK_FALSE(f.overlay.vertices);
    const auto cb = renderer::core::MakeDebugViewCb(f, {}, 0, 0);
    CHECK(cb.view == static_cast<u32>(DebugView::LightingWhite));
}

TEST_CASE("The see-through mesh is the overlay's translucent faces alone", "[debug_view]") {
    const DebugFrame f = ResolveDebugFrame(DebugView::SeeThrough);
    CHECK_FALSE(f.drawSurfaces);
    CHECK_FALSE(f.debugSurfaces);
    CHECK(f.overlay.faces);
    CHECK(f.overlay.translucent);
    CHECK(f.overlay.shaded);
    // Nothing hidden: the far side shows through the near one.
    CHECK_FALSE(f.overlay.occluded);
    CHECK_FALSE(f.overlay.edges);
    CHECK_FALSE(f.overlay.vertices);
    // But of its own faces only the nearest blends: the layers never add up.
    CHECK(f.overlay.nearest);
    // Only the see-through faces blend or shade.
    for (u8 v = 0; v <= kLastView; ++v) {
        CAPTURE(int(v));
        if (static_cast<DebugView>(v) == DebugView::SeeThrough)
            continue;
        const DebugFrame other = ResolveDebugFrame(static_cast<DebugView>(v));
        CHECK_FALSE(other.overlay.translucent);
        CHECK_FALSE(other.overlay.nearest);
        CHECK_FALSE(other.overlay.shaded);
    }
}

TEST_CASE("Of the first three wireframes only the unshaded one draws surfaces", "[debug_view]") {
    const DebugFrame bare = ResolveDebugFrame(DebugView::Wireframe);
    CHECK_FALSE(bare.drawSurfaces);
    CHECK_FALSE(bare.debugSurfaces);
    CHECK_FALSE(bare.overlay.occluded);
    CHECK_FALSE(bare.overlay.vertices);
    CHECK_FALSE(bare.overlay.faces);

    const DebugFrame unshaded = ResolveDebugFrame(DebugView::WireframeVertices);
    CHECK(unshaded.drawSurfaces);
    CHECK(unshaded.debugSurfaces);
    CHECK(unshaded.surfaceView == DebugView::Albedo);
    CHECK(unshaded.overlay.vertices);
    CHECK(unshaded.overlay.occluded);
    CHECK_FALSE(unshaded.overlay.faces);
    // The surfaces' debug programs are told Albedo, not the wireframe value
    // they have no answer for.
    const auto cb = renderer::core::MakeDebugViewCb(unshaded, {}, 0, 0);
    CHECK(cb.view == static_cast<u32>(DebugView::Albedo));

    const DebugFrame team = ResolveDebugFrame(DebugView::WireframeTeamColor);
    CHECK_FALSE(team.drawSurfaces);
    CHECK(team.overlay.faces);
    CHECK(team.overlay.occluded);
    CHECK_FALSE(team.overlay.vertices);

    // Every other view draws its surfaces and no overlay.
    for (u8 v = 0; v < static_cast<u8>(DebugView::Wireframe); ++v) {
        CAPTURE(int(v));
        const DebugFrame f = ResolveDebugFrame(static_cast<DebugView>(v));
        CHECK(f.drawSurfaces);
        CHECK_FALSE(f.overlay.Any());
        CHECK(f.surfaceView == f.view);
    }
}

TEST_CASE("AO Only draws the real shaders under the GTAO factor", "[debug_view]") {
    const DebugFrame f = ResolveDebugFrame(DebugView::AoOnly);
    CHECK_FALSE(f.debugSurfaces);
    CHECK(f.gtao);
    CHECK(f.gtaoAoOnly);
    CHECK_FALSE(f.tonemap);
}

TEST_CASE("Each family lists exactly its views", "[debug_view]") {
    const auto pbr = DebugViewFamily::Pbr;
    const auto legacy = DebugViewFamily::Legacy;
    for (u8 v = 0; v <= kLastView; ++v) {
        CAPTURE(int(v));
        const auto view = static_cast<DebugView>(v);
        // Nothing the enum names is unreachable from both menus.
        CHECK((DebugViewInFamily(view, pbr) || DebugViewInFamily(view, legacy)));
    }
    CHECK(DebugViewInFamily(DebugView::Off, pbr));
    CHECK(DebugViewInFamily(DebugView::Off, legacy));
    CHECK(DebugViewInFamily(DebugView::Albedo, legacy));
    CHECK(DebugViewInFamily(DebugView::Emissive, legacy));
    CHECK_FALSE(DebugViewInFamily(DebugView::Roughness, legacy));
    CHECK_FALSE(DebugViewInFamily(DebugView::AoOnly, legacy));
    CHECK_FALSE(DebugViewInFamily(DebugView::TeamMask, legacy));
    CHECK_FALSE(DebugViewInFamily(DebugView::Specular, pbr));
    CHECK_FALSE(DebugViewInFamily(DebugView::Opacity, pbr));
    // Geometry has no family.
    for (DebugView v :
         {DebugView::Wireframe, DebugView::WireframeVertices, DebugView::WireframeTeamColor,
          DebugView::WireframeWhite, DebugView::SeeThrough}) {
        CHECK(DebugViewInFamily(v, pbr));
        CHECK(DebugViewInFamily(v, legacy));
    }
}

TEST_CASE("The old integer keeps its meaning and rejects the rest", "[debug_view]") {
    RenderSettings s;
    // 0-9 are the values HdDebugMode always had; ini files and the npm package
    // still send them.
    s.SetHdDebugMode(9);
    CHECK(s.GetDebugView() == DebugView::AoOnly);
    for (i32 v = 0; v <= kLastView; ++v) {
        s.SetHdDebugMode(v);
        CHECK(s.HdDebugMode() == v);
    }
    s.SetDebugView(DebugView::Gloss);
    s.SetHdDebugMode(kLastView + 1);
    CHECK(s.GetDebugView() == DebugView::Off);
    s.SetDebugView(DebugView::Gloss);
    s.SetHdDebugMode(-1);
    CHECK(s.GetDebugView() == DebugView::Off);
}

TEST_CASE("DebugViewCbData is DebugViewData's layout", "[debug_view]") {
    // shaders/debug_view.slang: uint4 ctl; float4 params.
    CHECK(sizeof(DebugViewCbData) == 32);
    CHECK(offsetof(DebugViewCbData, view) == 0);
    CHECK(offsetof(DebugViewCbData, targetFlags) == 4);
    CHECK(offsetof(DebugViewCbData, lightCount) == 8);
    CHECK(offsetof(DebugViewCbData, productFlags) == 12);
    CHECK(offsetof(DebugViewCbData, lightCountRedAt) == 16);

    DebugFrame f = ResolveDebugFrame(DebugView::Specular);
    renderer::core::DebugTargetInfo t;
    t.colorSamplesLinear = true;
    t.targetEncodesSrgb = true;
    const DebugViewCbData d = renderer::core::MakeDebugViewCb(f, t, 3, 7, 5.0f);
    CHECK(d.view == static_cast<u32>(DebugView::Specular));
    CHECK(d.targetFlags == 3u);
    CHECK(d.lightCount == 3u);
    CHECK(d.productFlags == 7u);
    CHECK(d.lightCountRedAt == 5.0f);
}

TEST_CASE("Marks add the marks style and change nothing else", "[debug_view]") {
    // G17 (EDIT_MODE_MESH_PLAN.md R1): a frame with marks up keeps every pass
    // its view keeps, so a selected mesh still looks like itself.
    for (u8 v = 0; v <= kLastView; ++v) {
        CAPTURE(int(v));
        const DebugView view = static_cast<DebugView>(v);
        const DebugFrame plain = ResolveDebugFrame(view);
        const DebugFrame marked = ResolveDebugFrame(view, true);
        CHECK_FALSE(plain.overlay.marks);
        CHECK(marked.overlay.marks);
        CHECK(marked.overlay.Any());
        CHECK(marked.view == plain.view);
        CHECK(marked.surfaceView == plain.surfaceView);
        CHECK(marked.debugSurfaces == plain.debugSurfaces);
        CHECK(marked.drawSurfaces == plain.drawSurfaces);
        CHECK(marked.overlay.faces == plain.overlay.faces);
        CHECK(marked.overlay.edges == plain.overlay.edges);
        CHECK(marked.overlay.vertices == plain.overlay.vertices);
        CHECK(marked.overlay.occluded == plain.overlay.occluded);
        CHECK(marked.overlay.translucent == plain.overlay.translucent);
        CHECK(marked.overlay.shaded == plain.overlay.shaded);
        CHECK(marked.gtao == plain.gtao);
        CHECK(marked.gtaoAoOnly == plain.gtaoAoOnly);
        CHECK(marked.deferredLights == plain.deferredLights);
        CHECK(marked.bloom == plain.bloom);
        CHECK(marked.dof == plain.dof);
        CHECK(marked.refraction == plain.refraction);
        CHECK(marked.distortion == plain.distortion);
        CHECK(marked.tonemap == plain.tonemap);
        CHECK(marked.effects == plain.effects);
        CHECK(marked.Active() == plain.Active());
        // Marks alone only where no wireframe style draws everything anyway.
        CHECK(marked.overlay.MarksOnly() == !plain.overlay.Any());
        // And no view but See-Through blends or shades its faces.
        if (view != DebugView::SeeThrough) {
            CHECK_FALSE(marked.overlay.translucent);
            CHECK_FALSE(marked.overlay.shaded);
        }
    }
}

TEST_CASE("a weight view adds its style and nothing else", "[debugview][skin]") {
    // The same seam the marks use (EDIT_MODE_SKIN_DESIGN.md §4.4): one more
    // style on the frame, and every other field where the view left it.
    for (i32 v = 0; v <= kLastView; ++v) {
        const DebugView view = static_cast<DebugView>(v);
        CAPTURE(v);
        const DebugFrame plain = ResolveDebugFrame(view);
        const DebugFrame weights = ResolveDebugFrame(view, false, true);
        CHECK(weights.overlay.weights);
        CHECK_FALSE(plain.overlay.weights);
        CHECK_FALSE(weights.overlay.marks);
        CHECK(weights.overlay.Any());
        CHECK(weights.view == plain.view);
        CHECK(weights.surfaceView == plain.surfaceView);
        CHECK(weights.debugSurfaces == plain.debugSurfaces);
        CHECK(weights.drawSurfaces == plain.drawSurfaces);
        CHECK(weights.overlay.faces == plain.overlay.faces);
        CHECK(weights.overlay.edges == plain.overlay.edges);
        CHECK(weights.overlay.vertices == plain.overlay.vertices);
        CHECK(weights.overlay.occluded == plain.overlay.occluded);
        CHECK(weights.overlay.translucent == plain.overlay.translucent);
        CHECK(weights.overlay.shaded == plain.overlay.shaded);
        CHECK(weights.gtao == plain.gtao);
        CHECK(weights.deferredLights == plain.deferredLights);
        CHECK(weights.bloom == plain.bloom);
        CHECK(weights.dof == plain.dof);
        CHECK(weights.tonemap == plain.tonemap);
        CHECK(weights.effects == plain.effects);
        // Both at once is both styles, and still nothing else.
        const DebugFrame both = ResolveDebugFrame(view, true, true);
        CHECK(both.overlay.marks);
        CHECK(both.overlay.weights);
        CHECK(both.tonemap == plain.tonemap);
    }
}

TEST_CASE("edges over a view add the edge style and drop no pass", "[debug_view][edges]") {
    // The viewport's Edges toggle (VIEWPORT_MENU_REDESIGN.md §12): one more
    // style on the frame, as marks and weights are. Over Off that is the real
    // frame with lines on it -- 3ds Max's Edged Faces.
    for (i32 v = 0; v <= kLastView; ++v) {
        const DebugView view = static_cast<DebugView>(v);
        CAPTURE(v);
        const DebugFrame plain = ResolveDebugFrame(view);
        const DebugFrame edged = ResolveDebugFrame(view, false, false, true);
        CHECK(edged.overlay.edges);
        CHECK(edged.overlay.Any());
        // Every geoset draws its edges, so no geoset is skipped as unmarked.
        CHECK_FALSE(edged.overlay.MarksOnly());
        CHECK(edged.view == plain.view);
        CHECK(edged.surfaceView == plain.surfaceView);
        CHECK(edged.debugSurfaces == plain.debugSurfaces);
        CHECK(edged.drawSurfaces == plain.drawSurfaces);
        CHECK(edged.overlay.faces == plain.overlay.faces);
        CHECK(edged.overlay.vertices == plain.overlay.vertices);
        CHECK(edged.overlay.translucent == plain.overlay.translucent);
        CHECK(edged.overlay.shaded == plain.overlay.shaded);
        CHECK(edged.gtao == plain.gtao);
        CHECK(edged.gtaoAoOnly == plain.gtaoAoOnly);
        CHECK(edged.deferredLights == plain.deferredLights);
        CHECK(edged.bloom == plain.bloom);
        CHECK(edged.dof == plain.dof);
        CHECK(edged.refraction == plain.refraction);
        CHECK(edged.distortion == plain.distortion);
        CHECK(edged.tonemap == plain.tonemap);
        CHECK(edged.effects == plain.effects);
        CHECK(edged.Active() == plain.Active());
        if (plain.overlay.edges) {
            // A view that already draws its edges keeps its own: colour and depth.
            CHECK_FALSE(edged.overlay.edgesOver);
            CHECK(edged.overlay.occluded == plain.overlay.occluded);
        } else {
            CHECK(edged.overlay.edgesOver);
            // Over drawn surfaces the far side hides; where the view draws
            // none, nothing does.
            CHECK(edged.overlay.occluded == plain.drawSurfaces);
        }
        // Off, the flag is not there at all.
        CHECK_FALSE(plain.overlay.edgesOver);
    }
}

TEST_CASE("Shaded with edges is the real frame, and See-Through with edges is the wireframe", "[debug_view][edges]") {
    const DebugFrame shaded = ResolveDebugFrame(DebugView::Off, false, false, true);
    CHECK_FALSE(shaded.Active());
    CHECK(shaded.drawSurfaces);
    CHECK_FALSE(shaded.debugSurfaces);
    CHECK(shaded.gtao);
    CHECK(shaded.deferredLights);
    CHECK(shaded.bloom);
    CHECK(shaded.dof);
    CHECK(shaded.refraction);
    CHECK(shaded.distortion);
    CHECK(shaded.tonemap);
    // Particles and ribbons still draw: edges alone hide nothing.
    CHECK(shaded.effects);
    CHECK(shaded.overlay.occluded);

    // Every edge, nothing hidden, the faces faint behind them.
    const DebugFrame wire = ResolveDebugFrame(DebugView::SeeThrough, false, false, true);
    CHECK(wire.overlay.edges);
    CHECK_FALSE(wire.overlay.occluded);
    CHECK(wire.overlay.faces);
    CHECK(wire.overlay.translucent);
    CHECK_FALSE(wire.drawSurfaces);

    // Clay with edges is lit, tonemapped grey under the wire.
    const DebugFrame clay = ResolveDebugFrame(DebugView::LightingGrey, false, false, true);
    CHECK(clay.tonemap);
    CHECK(clay.overlay.occluded);
    CHECK(clay.overlay.edgesOver);

    // With marks as well, both styles and still every pass.
    const DebugFrame both = ResolveDebugFrame(DebugView::Off, true, false, true);
    CHECK(both.overlay.marks);
    CHECK(both.overlay.edges);
    CHECK(both.effects);
    CHECK(both.tonemap);
}

TEST_CASE("vertices over a view add the dots and drop no pass", "[debug_view][edges]") {
    // The viewport's Vertices toggle: the dots, as Edges are the lines.
    for (i32 v = 0; v <= kLastView; ++v) {
        const DebugView view = static_cast<DebugView>(v);
        CAPTURE(v);
        const DebugFrame plain = ResolveDebugFrame(view);
        const DebugFrame dotted = ResolveDebugFrame(view, false, false, false, true);
        CHECK(dotted.overlay.vertices);
        CHECK_FALSE(dotted.overlay.MarksOnly());
        CHECK(dotted.overlay.verticesOver == !plain.overlay.vertices);
        CHECK(dotted.overlay.edges == plain.overlay.edges);
        CHECK_FALSE(dotted.overlay.edgesOver);
        CHECK(dotted.overlay.faces == plain.overlay.faces);
        CHECK(dotted.overlay.translucent == plain.overlay.translucent);
        CHECK(dotted.drawSurfaces == plain.drawSurfaces);
        CHECK(dotted.debugSurfaces == plain.debugSurfaces);
        CHECK(dotted.gtao == plain.gtao);
        CHECK(dotted.deferredLights == plain.deferredLights);
        CHECK(dotted.bloom == plain.bloom);
        CHECK(dotted.tonemap == plain.tonemap);
        CHECK(dotted.effects == plain.effects);
        CHECK(dotted.Active() == plain.Active());
        // A view whose overlay draws faces or edges keeps its own depth; over
        // any other, the far side hides where there are surfaces to hide it.
        if (plain.overlay.faces || plain.overlay.edges)
            CHECK(dotted.overlay.occluded == plain.overlay.occluded);
        else
            CHECK(dotted.overlay.occluded == plain.drawSurfaces);
        CHECK_FALSE(plain.overlay.verticesOver);
    }
    // Both toggles over See-Through: the wireframe with its points, all of them.
    const DebugFrame wire = ResolveDebugFrame(DebugView::SeeThrough, false, false, true, true);
    CHECK(wire.overlay.edges);
    CHECK(wire.overlay.vertices);
    CHECK_FALSE(wire.overlay.occluded);
    // And over Shaded, the real frame with both on its near side.
    const DebugFrame shaded = ResolveDebugFrame(DebugView::Off, false, false, true, true);
    CHECK_FALSE(shaded.Active());
    CHECK(shaded.overlay.occluded);
    CHECK(shaded.effects);
}
