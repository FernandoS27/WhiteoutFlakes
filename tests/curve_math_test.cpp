// ============================================================================
// C5 — the curve graph's arithmetic (EDIT_MODE_CURVE_EDITOR_DESIGN.md §4, §5.4,
// §16).
//
// The graph is drawn by tools/common/imgui_curves, which keeps every sum it
// does in the `curves` namespace so it can be held here without a window: time
// and value to a pixel and back, the value axis's 1-2-5 ladder, Normalize and
// its inverse, where a handle sits, zooming about a point, framing, and which
// dot or curve a pointer lands on.
//
// Device-free: no ImGui context is made; the arithmetic never asks for one.
// ============================================================================

#include "imgui_curves.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>

using namespace whiteout;
using namespace whiteout::flakes;
namespace cv = whiteout::flakes::tools::curves;

namespace {

cv::View AView() {
    cv::View view;
    view.x0 = 100.0f;
    view.x1 = 1300.0f;
    view.y0 = 50.0f;
    view.y1 = 450.0f;
    view.t0 = -250.0;
    view.t1 = 2250.0;
    view.v0 = -90.0;
    view.v1 = 270.0;
    return view;
}

} // namespace

TEST_CASE("a time and a value go to a pixel and back", "[curves][c5]") {
    const cv::View view = AView();
    CHECK(cv::TimeToX(view, view.t0) == Catch::Approx(view.x0));
    CHECK(cv::TimeToX(view, view.t1) == Catch::Approx(view.x1));
    // The bottom is v0 and the top v1, as a graph reads.
    CHECK(cv::ValueToY(view, view.v0) == Catch::Approx(view.y1));
    CHECK(cv::ValueToY(view, view.v1) == Catch::Approx(view.y0));
    for (const f64 ms : {-250.0, 0.0, 17.0, 999.5, 2250.0, 4000.0})
        CHECK(cv::XToTime(view, cv::TimeToX(view, ms)) == Catch::Approx(ms).margin(0.05));
    for (const f64 v : {-90.0, -1.5, 0.0, 0.001, 42.0, 270.0, 1000.0})
        CHECK(cv::YToValue(view, cv::ValueToY(view, v)) == Catch::Approx(v).margin(0.01));
    // A degenerate view stays finite.
    cv::View flat = view;
    flat.v1 = flat.v0;
    CHECK(std::isfinite(cv::ValueToY(flat, 3.0)));
    CHECK(std::isfinite(cv::YToValue(flat, 200.0)));
}

TEST_CASE("the value ladder is one two or five and leaves the spacing asked for", "[curves][c5]") {
    cv::View view = AView();
    for (f64 range = 1e-3; range <= 1e4 * 1.0001; range *= 1.37) {
        view.v0 = -range * 0.25;
        view.v1 = range * 0.75;
        const f64 step = cv::ValueStep(view, 24.0f);
        const f64 mantissa = step / std::pow(10.0, std::floor(std::log10(step) + 1e-9));
        INFO("range " << range << " step " << step);
        CHECK((std::abs(mantissa - 1.0) < 1e-6 || std::abs(mantissa - 2.0) < 1e-6 || std::abs(mantissa - 5.0) < 1e-6));
        const f64 px = std::abs(cv::ValueToY(view, 0.0) - cv::ValueToY(view, step));
        CHECK(px >= 24.0 - 1e-3);
        // The smallest such step: the one below it would crowd the labels.
        const f64 below = mantissa < 1.5 ? step / 2.0 : (mantissa < 3.0 ? step / 2.0 : step * 2.0 / 5.0);
        CHECK(std::abs(cv::ValueToY(view, 0.0) - cv::ValueToY(view, below)) < 24.0);
    }
}

TEST_CASE("normalizing fills minus one to one and comes back", "[curves][c5]") {
    const cv::Normal normal = cv::NormalOf(0.0, 40.0);
    CHECK(cv::ToNormal(normal, 0.0) == Catch::Approx(-1.0));
    CHECK(cv::ToNormal(normal, 40.0) == Catch::Approx(1.0));
    CHECK(cv::ToNormal(normal, 20.0) == Catch::Approx(0.0).margin(1e-12));
    for (const f64 v : {-3.0, 0.0, 0.25, 12.0, 40.0, 55.0})
        CHECK(cv::FromNormal(normal, cv::ToNormal(normal, v)) == Catch::Approx(v));
    // A flat curve goes onto 0, and back to its value.
    const cv::Normal flat = cv::NormalOf(0.7, 0.7);
    CHECK(cv::ToNormal(flat, 0.7) == Catch::Approx(0.0).margin(1e-12));
    CHECK(cv::FromNormal(flat, 0.0) == Catch::Approx(0.7));
    CHECK(cv::FromNormal(flat, cv::ToNormal(flat, 1.2)) == Catch::Approx(1.2));
}

TEST_CASE("a handle sits a third of the way along its span", "[curves][c5]") {
    CHECK(cv::HandleMs(300.0, 600.0, true) == Catch::Approx(500.0));
    CHECK(cv::HandleMs(300.0, 150.0, false) == Catch::Approx(250.0));
    CHECK(cv::HandleMs(0.0, 0.0, true) == Catch::Approx(0.0));
}

TEST_CASE("zooming about a point leaves that point where it was", "[curves][c5]") {
    for (const f64 factor : {0.5, 0.85, 1.0 / 0.85, 3.0}) {
        cv::View view = AView();
        const f32 x = 437.0f;
        const f32 y = 123.0f;
        const f64 ms = cv::XToTime(view, x);
        const f64 v = cv::YToValue(view, y);
        cv::ZoomTime(view, ms, factor);
        cv::ZoomValue(view, v, factor);
        CHECK(cv::TimeToX(view, ms) == Catch::Approx(x).margin(1e-3));
        CHECK(cv::ValueToY(view, v) == Catch::Approx(y).margin(1e-3));
        CHECK(view.t1 - view.t0 == Catch::Approx(2500.0 * factor));
        CHECK(view.v1 - view.v0 == Catch::Approx(360.0 * factor));
    }
}

TEST_CASE("a pan moves what was under the pointer with it", "[curves][c5]") {
    cv::View view = AView();
    const f64 ms = cv::XToTime(view, 500.0f);
    const f64 v = cv::YToValue(view, 300.0f);
    cv::Pan(view, 40.0f, -25.0f);
    CHECK(cv::TimeToX(view, ms) == Catch::Approx(540.0f).margin(1e-3));
    CHECK(cv::ValueToY(view, v) == Catch::Approx(275.0f).margin(1e-3));
}

TEST_CASE("framing puts the range inside the view with its margin", "[curves][c5]") {
    cv::View view = AView();
    cv::Fit(view, 0.0, 2000.0, -1.0, 3.0, 0.05f);
    CHECK(view.t0 == Catch::Approx(-100.0));
    CHECK(view.t1 == Catch::Approx(2100.0));
    CHECK(view.v0 == Catch::Approx(-1.2));
    CHECK(view.v1 == Catch::Approx(3.2));
    // A flat curve is opened out rather than filling the graph with one line.
    cv::Fit(view, 0.0, 1000.0, 5.0, 5.0, 0.05f);
    CHECK(view.v0 < 5.0);
    CHECK(view.v1 > 5.0);
    CHECK(view.v1 - view.v0 > 1.0);
}

TEST_CASE("the pointer lands on the nearest dot and near a curve", "[curves][c5]") {
    const std::array<ImVec2, 4> dots{ImVec2(100, 100), ImVec2(110, 100), ImVec2(300, 200), ImVec2(300, 206)};
    CHECK(cv::Nearest(dots, ImVec2(104, 101), 7.0f) == 0);
    CHECK(cv::Nearest(dots, ImVec2(107, 100), 7.0f) == 1);
    CHECK(cv::Nearest(dots, ImVec2(301, 205), 7.0f) == 3);
    CHECK(cv::Nearest(dots, ImVec2(200, 150), 7.0f) == -1);
    // A handle is a dot too, and one exactly on the radius takes the pointer.
    const std::array<ImVec2, 1> handle{ImVec2(50, 50)};
    CHECK(cv::Nearest(handle, ImVec2(57, 50), 7.0f) == 0);
    CHECK(cv::Nearest(handle, ImVec2(57.5f, 50), 7.0f) == -1);

    const std::array<ImVec2, 3> line{ImVec2(0, 0), ImVec2(100, 0), ImVec2(100, 100)};
    CHECK(cv::DistanceToPolyline(line, ImVec2(50, 4)) == Catch::Approx(4.0f));
    CHECK(cv::DistanceToPolyline(line, ImVec2(103, 50)) == Catch::Approx(3.0f));
    CHECK(cv::DistanceToPolyline(line, ImVec2(-3, -4)) == Catch::Approx(5.0f));
    CHECK(cv::DistanceToPolyline(std::span<const ImVec2>(), ImVec2(0, 0)) > 1e6f);
}
