// ============================================================================
// The colour themes (ui/color_theme.h): each one's colours stay apart for the
// eye it is for.
//
// A theme for a kind of colour blindness is only that if its colours still
// differ once that eye has had its way with them. So each is put through a
// simulation of its eye -- Machado, Oliveira and Fernandes (2009), severity 1,
// in linear RGB -- and the simulated colours are measured against each other
// in CIEDE2000. The floors are what the palettes were picked to clear;
// Traditional's own distances for those eyes are what each one has to beat.
//
// Device-free.
// ============================================================================

#include "ui/color_theme.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <initializer_list>
#include <iterator>
#include <string>
#include <utility>

using namespace whiteout;
using namespace whiteout::flakes;
using ui::ColorTheme;
using ui::Rgba;

namespace {

enum class Eye { Full, Protan, Deutan, Tritan };

constexpr f64 kMachado[4][3][3] = {
    {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}},
    {{0.152286, 1.052583, -0.204868}, {0.114503, 0.786281, 0.099216}, {-0.003882, -0.048116, 1.051998}},
    {{0.367322, 0.860646, -0.227968}, {0.280085, 0.672501, 0.047413}, {-0.011820, 0.042940, 0.968881}},
    {{1.255528, -0.076749, -0.178779}, {-0.078411, 0.930809, 0.147602}, {0.004733, 0.691367, 0.303900}},
};

struct Lab {
    f64 l, a, b;
};

/// @p c as @p eye sees it, in CIE L*a*b* (D65).
Lab Seen(const Rgba& c, Eye eye) {
    const auto linear = [](f64 v) { return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); };
    const f64 in[3] = {linear(c.r), linear(c.g), linear(c.b)};
    f64 rgb[3];
    for (i32 r = 0; r < 3; ++r) {
        const auto& row = kMachado[static_cast<i32>(eye)][r];
        rgb[r] = std::clamp(row[0] * in[0] + row[1] * in[1] + row[2] * in[2], 0.0, 1.0);
    }
    const f64 x = (0.4124564 * rgb[0] + 0.3575761 * rgb[1] + 0.1804375 * rgb[2]) / 0.95047;
    const f64 y = 0.2126729 * rgb[0] + 0.7151522 * rgb[1] + 0.0721750 * rgb[2];
    const f64 z = (0.0193339 * rgb[0] + 0.1191920 * rgb[1] + 0.9503041 * rgb[2]) / 1.08883;
    const auto f = [](f64 t) { return t > 0.008856 ? std::cbrt(t) : 7.787 * t + 16.0 / 116.0; };
    return {116.0 * f(y) - 16.0, 500.0 * (f(x) - f(y)), 200.0 * (f(y) - f(z))};
}

/// CIEDE2000.
f64 Apart(const Lab& p, const Lab& q) {
    constexpr f64 kPi = 3.14159265358979323846;
    const auto deg = [&](f64 rad) { return rad * 180.0 / kPi; };
    const auto rad = [&](f64 d) { return d * kPi / 180.0; };
    const f64 c1 = std::hypot(p.a, p.b);
    const f64 c2 = std::hypot(q.a, q.b);
    const f64 cm7 = std::pow((c1 + c2) / 2.0, 7.0);
    const f64 g = 0.5 * (1.0 - std::sqrt(cm7 / (cm7 + std::pow(25.0, 7.0))));
    const f64 a1 = (1.0 + g) * p.a;
    const f64 a2 = (1.0 + g) * q.a;
    const f64 cp1 = std::hypot(a1, p.b);
    const f64 cp2 = std::hypot(a2, q.b);
    const auto hue = [&](f64 b, f64 a) {
        const f64 h = deg(std::atan2(b, a));
        return h < 0.0 ? h + 360.0 : h;
    };
    const f64 h1 = hue(p.b, a1);
    const f64 h2 = hue(q.b, a2);
    const bool grey = cp1 * cp2 == 0.0;
    f64 dh = 0.0;
    if (!grey)
        dh = std::abs(h2 - h1) <= 180.0 ? h2 - h1 : (h2 - h1 > 180.0 ? h2 - h1 - 360.0 : h2 - h1 + 360.0);
    const f64 dL = q.l - p.l;
    const f64 dC = cp2 - cp1;
    const f64 dH = 2.0 * std::sqrt(cp1 * cp2) * std::sin(rad(dh / 2.0));
    const f64 lm = (p.l + q.l) / 2.0;
    const f64 cm = (cp1 + cp2) / 2.0;
    f64 hm = h1 + h2;
    if (!grey)
        hm = std::abs(h1 - h2) <= 180.0 ? (h1 + h2) / 2.0 : (h1 + h2 < 360.0 ? (h1 + h2 + 360.0) / 2.0 : (h1 + h2 - 360.0) / 2.0);
    const f64 t = 1.0 - 0.17 * std::cos(rad(hm - 30.0)) + 0.24 * std::cos(rad(2.0 * hm)) +
                  0.32 * std::cos(rad(3.0 * hm + 6.0)) - 0.20 * std::cos(rad(4.0 * hm - 63.0));
    const f64 turn = 30.0 * std::exp(-std::pow((hm - 275.0) / 25.0, 2.0));
    const f64 cm7p = std::pow(cm, 7.0);
    const f64 rc = 2.0 * std::sqrt(cm7p / (cm7p + std::pow(25.0, 7.0)));
    const f64 sl = 1.0 + 0.015 * std::pow(lm - 50.0, 2.0) / std::sqrt(20.0 + std::pow(lm - 50.0, 2.0));
    const f64 sc = 1.0 + 0.045 * cm;
    const f64 sh = 1.0 + 0.015 * cm * t;
    const f64 rt = -std::sin(rad(2.0 * turn)) * rc;
    return std::sqrt(std::pow(dL / sl, 2.0) + std::pow(dC / sc, 2.0) + std::pow(dH / sh, 2.0) +
                     rt * (dC / sc) * (dH / sh));
}

/// The closest two of a theme's three key colours, as @p eye sees them.
f64 ClosestKeys(ColorTheme theme, Eye eye) {
    const ui::ThemeColors& c = ui::ColorsOf(theme);
    const Lab t = Seen(c.translation, eye);
    const Lab r = Seen(c.rotation, eye);
    const Lab s = Seen(c.scale, eye);
    return std::min({Apart(t, r), Apart(r, s), Apart(t, s)});
}

f64 MarksApart(ColorTheme theme, Eye eye) {
    const ui::ThemeColors& c = ui::ColorsOf(theme);
    return Apart(Seen(c.selected, eye), Seen(c.hovered, eye));
}

/// The timeline's keys band, near enough: what a key is drawn on.
constexpr Rgba kGround = {17.0f / 255.0f, 24.0f / 255.0f, 27.0f / 255.0f, 1.0f};

struct For {
    ColorTheme theme;
    Eye eye;
};
/// Each theme and the eye it is for.
constexpr std::array<For, 9> kFor = {{{ColorTheme::Aurora, Eye::Full},
                                      {ColorTheme::Traditional, Eye::Full},
                                      {ColorTheme::Columbine, Eye::Full},
                                      {ColorTheme::Blossom, Eye::Full},
                                      {ColorTheme::Lotus, Eye::Full},
                                      {ColorTheme::Ember, Eye::Full},
                                      {ColorTheme::Daybreak, Eye::Protan},
                                      {ColorTheme::Canyon, Eye::Deutan},
                                      {ColorTheme::Coral, Eye::Tritan}}};
static_assert(kFor.size() == std::size(ui::kColorThemes));

} // namespace

TEST_CASE("the measure is the published one", "[theme]") {
    // Sharma, Wu and Dalal's CIEDE2000 test pairs.
    CHECK(std::abs(Apart({50.0, 2.6772, -79.7751}, {50.0, 0.0, -82.7485}) - 2.0425) < 1e-3);
    CHECK(std::abs(Apart({50.0, 2.5, 0.0}, {73.0, 25.0, -18.0}) - 27.1492) < 1e-3);
    CHECK(std::abs(Apart({60.2574, -34.0099, 36.2677}, {60.4626, -34.1751, 39.4387}) - 1.2644) < 1e-3);
    // White is L* 100 with no colour to it, for every eye.
    for (const Eye eye : {Eye::Full, Eye::Protan, Eye::Deutan, Eye::Tritan}) {
        const Lab white = Seen({1.0f, 1.0f, 1.0f, 1.0f}, eye);
        CHECK(std::abs(white.l - 100.0) < 0.5);
        CHECK(std::hypot(white.a, white.b) < 1.5);
    }
}

TEST_CASE("each theme keeps its three key colours apart for the eye it is for", "[theme]") {
    for (const For& f : kFor) {
        CAPTURE(ui::ColorThemeKey(f.theme));
        CHECK(ClosestKeys(f.theme, f.eye) >= 30.0);
    }
    // Which is what the old colours did not do: red against green for a
    // deuteranope, green against blue for a tritanope.
    CHECK(ClosestKeys(ColorTheme::Traditional, Eye::Deutan) < 15.0);
    CHECK(ClosestKeys(ColorTheme::Traditional, Eye::Tritan) < 20.0);
    for (const For& f : kFor)
        if (f.eye != Eye::Full) {
            CAPTURE(ui::ColorThemeKey(f.theme));
            CHECK(ClosestKeys(f.theme, f.eye) > ClosestKeys(ColorTheme::Traditional, f.eye));
            // And nobody with full colour vision loses by wearing it.
            CHECK(ClosestKeys(f.theme, Eye::Full) >= 30.0);
        }
}

TEST_CASE("a selection and a hover part for the eye the theme is for", "[theme]") {
    for (const For& f : kFor) {
        CAPTURE(ui::ColorThemeKey(f.theme));
        // The orange and the yellow the viewer had are 25 apart, which was
        // enough; the themes for an eye that has lost a hue want it twice over.
        CHECK(MarksApart(f.theme, f.eye) >= (f.eye == Eye::Full ? 24.0 : 45.0));
    }
    for (const Eye eye : {Eye::Protan, Eye::Deutan})
        CHECK(MarksApart(ColorTheme::Traditional, eye) < 20.0);
}

TEST_CASE("every key colour reads on the timeline's ground", "[theme]") {
    for (const For& f : kFor) {
        CAPTURE(ui::ColorThemeKey(f.theme));
        const ui::ThemeColors& c = ui::ColorsOf(f.theme);
        const Lab ground = Seen(kGround, f.eye);
        for (const Rgba* colour : {&c.translation, &c.rotation, &c.scale})
            CHECK(Apart(Seen(*colour, f.eye), ground) >= 40.0);
    }
    // Daybreak's reason: Canyon's vermilion, which a deuteranope sees at full
    // brightness, goes dark for a protanope.
    const Lab ground = Seen(kGround, Eye::Protan);
    CHECK(Apart(Seen(ui::ColorsOf(ColorTheme::Canyon).rotation, Eye::Protan), ground) <
          Apart(Seen(ui::ColorsOf(ColorTheme::Daybreak).rotation, Eye::Protan), ground) - 5.0);
}

/// The closest that any of @p colours comes to any other, as @p eye sees them.
f64 Closest(std::initializer_list<const Rgba*> colours, Eye eye) {
    f64 closest = 1e9;
    for (auto a = colours.begin(); a != colours.end(); ++a)
        for (auto b = a + 1; b != colours.end(); ++b)
            closest = std::min(closest, Apart(Seen(**a, eye), Seen(**b, eye)));
    return closest;
}

/// The closest @p one comes to any of @p others.
f64 ClosestTo(const Rgba& one, std::initializer_list<const Rgba*> others, Eye eye) {
    f64 closest = 1e9;
    for (const Rgba* other : others)
        closest = std::min(closest, Apart(Seen(one, eye), Seen(*other, eye)));
    return closest;
}

/// The widest gap between two colours' channels, of 255: the node gate's own
/// measure (tests/node_shapes_test.cpp), and @p scale the dimming Rest applies.
i32 ChannelsApart(const Rgba& a, const Rgba& b, f32 scaleA = 1.0f, f32 scaleB = 1.0f) {
    const auto byte = [](f32 v, f32 scale) { return static_cast<i32>(std::lround(v * 255.0f) * scale); };
    return std::max({std::abs(byte(a.r, scaleA) - byte(b.r, scaleB)), std::abs(byte(a.g, scaleA) - byte(b.g, scaleB)),
                     std::abs(byte(a.b, scaleA) - byte(b.b, scaleB))});
}

TEST_CASE("the gizmo's axes part for the eye the theme is for and the handle in hand from all three", "[theme]") {
    // An idle handle of a tool: the grey-white the one in hand must not be.
    constexpr Rgba kIdle = {226.0f / 255.0f, 232.0f / 255.0f, 244.0f / 255.0f, 1.0f};
    for (const For& f : kFor) {
        CAPTURE(ui::ColorThemeKey(f.theme));
        const ui::ThemeColors& c = ui::ColorsOf(f.theme);
        for (const Eye eye : {f.eye, Eye::Full}) {
            CHECK(Closest({&c.axis[0], &c.axis[1], &c.axis[2]}, eye) >= 30.0);
            // The three axes span what an eye that has lost a hue tells apart,
            // so the fourth colour is nearer than they are to each other. It
            // is drawn heavier as well.
            CHECK(ClosestTo(c.active, {&c.axis[0], &c.axis[1], &c.axis[2], &kIdle}, eye) >= 20.0);
        }
    }
    // Red against green again, on the gizmo the viewer had.
    const ui::ThemeColors& old = ui::ColorsOf(ColorTheme::Traditional);
    CHECK(Closest({&old.axis[0], &old.axis[1], &old.axis[2]}, Eye::Deutan) < 20.0);
}

TEST_CASE("an icon's three marks part from each other and from the ink beside them", "[theme]") {
    // The interface's text, dark and light: what the rest of an icon is.
    constexpr Rgba kPaleInk = {242.0f / 255.0f, 244.0f / 255.0f, 249.0f / 255.0f, 1.0f};
    constexpr Rgba kDarkInk = {31.0f / 255.0f, 42.0f / 255.0f, 51.0f / 255.0f, 1.0f};
    for (const For& f : kFor) {
        CAPTURE(ui::ColorThemeKey(f.theme));
        const ui::ThemeColors& c = ui::ColorsOf(f.theme);
        for (const auto& [marks, ink] : {std::pair{&c.marksOnDark, &kPaleInk}, std::pair{&c.marksOnPale, &kDarkInk}}) {
            CAPTURE(ink == &kDarkInk);
            const auto all = {&marks->add, &marks->adjust, &marks->remove};
            // On a pale ground the three made for colour blindness give up some
            // of what parts their marks, for a third colour that is not so dark
            // it looks like the ink.
            const bool brighter = ink == &kDarkInk && f.eye != Eye::Full;
            CHECK(Closest(all, f.eye) >= (brighter ? 17.0 : 24.5));
            CHECK(ClosestTo(*ink, all, f.eye) >= 19.5);
        }
        // Move, Rotate and Scale are three commands beside each other.
        const auto& t = c.transformMark;
        CHECK((t[0] != t[1] && t[1] != t[2] && t[0] != t[2]));
    }
}

TEST_CASE("a node's states part from the rig's three kinds", "[theme]") {
    for (const For& f : kFor) {
        CAPTURE(ui::ColorThemeKey(f.theme));
        const ui::NodeColors& n = ui::ColorsOf(f.theme).nodes;
        for (const Eye eye : {f.eye, Eye::Full}) {
            // A bone, a helper and an attachment are most of any rig.
            CHECK(Closest({&n.bone, &n.helper, &n.attachment}, eye) >= 18.0);
            CHECK(ClosestTo(n.selected, {&n.bone, &n.helper, &n.attachment}, eye) >= 19.0);
            CHECK(ClosestTo(n.hovered, {&n.bone, &n.helper, &n.attachment}, eye) >= 19.0);
            CHECK(ClosestTo(n.selectedHovered, {&n.bone, &n.helper, &n.attachment}, eye) >= 17.0);
        }
        // A selection and a hover as far apart as a mesh's are.
        CHECK(Apart(Seen(n.selected, f.eye), Seen(n.hovered, f.eye)) >= (f.eye == Eye::Full ? 24.0 : 45.0));
    }
}

TEST_CASE("no two kinds of node share an ink in any theme", "[theme]") {
    // The node gate's rule (EDIT_MODE_READABILITY_DESIGN.md §1), held for every
    // theme's table and not only the one the edit layer starts with.
    for (const ColorTheme theme : ui::kColorThemes) {
        CAPTURE(ui::ColorThemeKey(theme));
        const ui::NodeColors& n = ui::ColorsOf(theme).nodes;
        const Rgba* kinds[] = {&n.bone,   &n.helper, &n.attachment, &n.light,     &n.camera,
                               &n.emitter, &n.ribbon, &n.event,      &n.collision};
        for (usize a = 0; a < std::size(kinds); ++a)
            for (usize b = a + 1; b < std::size(kinds); ++b) {
                CAPTURE(a, b);
                CHECK(ChannelsApart(*kinds[a], *kinds[b]) >= 24);
            }
        // Frozen is scenery: not a kind standing back at Rest.
        for (const Rgba* kind : kinds)
            CHECK(ChannelsApart(n.frozen, *kind, 1.0f, 0.55f) >= 15);
        const Rgba* states[] = {&n.selected, &n.hovered, &n.selectedHovered, &n.frozen};
        for (usize a = 0; a < std::size(states); ++a)
            for (usize b = a + 1; b < std::size(states); ++b)
                CHECK(ChannelsApart(*states[a], *states[b]) >= 24);
    }
}

TEST_CASE("Traditional is the colours the viewer had", "[theme]") {
    const ui::ThemeColors& c = ui::ColorsOf(ColorTheme::Traditional);
    CHECK((c.translation.r == 0.90f && c.translation.g == 0.25f && c.translation.b == 0.22f));
    CHECK((c.rotation.r == 0.30f && c.rotation.g == 0.80f && c.rotation.b == 0.30f));
    CHECK((c.scale.r == 0.30f && c.scale.g == 0.50f && c.scale.b == 0.95f));
    // The renderer's own selection and hover (core::MeshOverlayColors).
    CHECK((c.selected.r == 1.0f && c.selected.g == 0.55f && c.selected.b == 0.1f));
    CHECK((c.hovered.r == 1.0f && c.hovered.g == 0.85f && c.hovered.b == 0.35f));
    // Packed r | g << 8 | b << 16, as the renderer takes it.
    CHECK(ui::PackRgb(c.selected) == (0xFFu | (140u << 8) | (26u << 16)));
    // The gizmo's softer three and its yellow, and the wheel left the chrome's.
    CHECK(ui::PackRgb(c.axis[0]) == (226u | (92u << 8) | (92u << 16)));
    CHECK(ui::PackRgb(c.axis[1]) == (112u | (204u << 8) | (116u << 16)));
    CHECK(ui::PackRgb(c.axis[2]) == (104u | (150u << 8) | (236u << 16)));
    CHECK(ui::PackRgb(c.active) == (255u | (214u << 8) | (92u << 16)));
    CHECK(c.accent.a == 0.0f);
    // The nodes' inks (edit::NodeInks' own defaults, which its gate holds).
    CHECK(ui::PackRgb(c.nodes.bone) == (205u | (207u << 8) | (216u << 16)));
    CHECK(ui::PackRgb(c.nodes.helper) == (158u | (148u << 8) | (138u << 16)));
    CHECK(ui::PackRgb(c.nodes.attachment) == (92u | (210u << 8) | (226u << 16)));
    CHECK(ui::PackRgb(c.nodes.selected) == (255u | (150u << 8) | (40u << 16)));
    CHECK(ui::PackRgb(c.nodes.hovered) == (255u | (242u << 8) | (170u << 16)));
    CHECK(ui::PackRgb(c.nodes.selectedHovered) == (255u | (194u << 8) | (96u << 16)));
    // Every other theme lights the wheel in a colour of its own.
    for (const ColorTheme theme : ui::kColorThemes)
        if (theme != ColorTheme::Traditional)
            CHECK(ui::ColorsOf(theme).accent.a == 1.0f);
}

TEST_CASE("a theme is named by its key and an unknown key is no theme", "[theme]") {
    for (const ColorTheme theme : ui::kColorThemes) {
        const std::string key = ui::ColorThemeKey(theme);
        CHECK_FALSE(key.empty());
        REQUIRE(ui::ColorThemeFromKey(key).has_value());
        CHECK(*ui::ColorThemeFromKey(key) == theme);
    }
    CHECK_FALSE(ui::ColorThemeFromKey("").has_value());
    CHECK_FALSE(ui::ColorThemeFromKey("Aurora").has_value());
    CHECK_FALSE(ui::ColorThemeFromKey("sunset").has_value());
    // A settings file up to 4.0.0 calls the deuteranopia theme `ember`: it
    // must not find the fire, whose red and orange are what that eye confuses.
    CHECK(ui::ColorThemeFromKey("ember") == ColorTheme::Canyon);

    // Aurora until another is worn.
    CHECK(ui::ActiveColorTheme() == ColorTheme::Aurora);
    ui::SetColorTheme(ColorTheme::Ember);
    CHECK(&ui::Colors() == &ui::ColorsOf(ColorTheme::Ember));
    ui::SetColorTheme(ColorTheme::Aurora);
}

TEST_CASE("a letter on a key colour takes the ink that reads on it", "[theme]") {
    CHECK(ui::ReadsDarkOn({1.0f, 1.0f, 1.0f, 1.0f}));
    CHECK_FALSE(ui::ReadsDarkOn({0.0f, 0.0f, 0.0f, 1.0f}));
    // Aurora's three are light, and so is a pale yellow; a crimson is not, and
    // nor is a full blue.
    const ui::ThemeColors& aurora = ui::ColorsOf(ColorTheme::Aurora);
    CHECK(ui::ReadsDarkOn(aurora.translation));
    CHECK(ui::ReadsDarkOn(aurora.rotation));
    CHECK(ui::ReadsDarkOn(aurora.scale));
    CHECK(ui::ReadsDarkOn(ui::ColorsOf(ColorTheme::Daybreak).scale));
    CHECK_FALSE(ui::ReadsDarkOn(ui::ColorsOf(ColorTheme::Coral).translation));
    CHECK_FALSE(ui::ReadsDarkOn({0.0f, 0.0f, 1.0f, 1.0f}));
}
