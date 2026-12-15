// ============================================================================
// Wrapped right-to-left text (LANGUAGE_PACKS_DESIGN.md D20, LANGUAGE_PACKS_
// PLAN.md P7): a paragraph is broken in the order it is read and each line
// written back in drawn order, so a value that fits on one line draws as it
// did unbroken; the helper's item is as big as its measure says;
// and left-to-right text draws as ImGui's own wrapping drew it.
// ============================================================================

#include "catalog_rules.h"
#include "imgui_theme.h"
#include "localization.h"
#include "text_shaping.h"
#include "ui/text_layout.h"

#include <catch2/catch_test_macros.hpp>

#include <imgui.h>
#include <imgui_internal.h>

#include <cfloat>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

using namespace whiteout::flakes;
using shaping::Shaper;

namespace {

std::string U8(const char8_t* s) {
    return reinterpret_cast<const char*>(s);
}

std::size_t CodePoints(std::string_view s) {
    std::size_t n = 0;
    for (const char c : s)
        n += (static_cast<unsigned char>(c) & 0xC0) != 0x80;
    return n;
}

Shaper& Viewer() {
    Shaper& viewer = shaping::Viewer();
    if (!viewer.Loaded()) {
        REQUIRE(viewer.Load(WDX_FONTS_DIR));
        viewer.Prebake();
    }
    return viewer;
}

/// @p logical drawn right to left, broken at @p width letters: each piece is
/// as wide as the letters it was written with, so the breaks are counted by
/// hand. Each line must be drawn as that line alone would be, and read back
/// as written.
void Breaks(std::string_view logical, float width, const std::vector<std::string>& expected) {
    Shaper& shaper = Viewer();
    const auto letters = [&](std::string_view piece) {
        return static_cast<float>(CodePoints(shaper.Unshape(piece, true)));
    };
    const std::string drawn = shaper.Shape(logical, true);
    const std::vector<ui::BrokenLine> lines = ui::BreakLines(shaper, drawn, width, letters);
    INFO("width " << width);
    REQUIRE(lines.size() == expected.size());
    for (std::size_t i = 0; i < lines.size(); ++i) {
        INFO("line " << i);
        CHECK(lines[i].width == static_cast<float>(CodePoints(expected[i])));
        CHECK(shaper.Unshape(lines[i].text, true) == expected[i]);
        CHECK(lines[i].text == shaper.Shape(expected[i], true));
    }
}

} // namespace

TEST_CASE("A right-to-left paragraph breaks in the order it is read") {
    // Words of 4 3 11 2 6 2 4 3 1 4 letters: a Latin file name, a number.
    const std::string arabic = U8(u8"افتح ملف Footman.mdx من المجلد ثم اضغط حفظ 3 مرات");
    Breaks(arabic, 49.0f, {arabic});
    Breaks(arabic, 25.0f, {U8(u8"افتح ملف Footman.mdx من"), U8(u8"المجلد ثم اضغط حفظ 3 مرات")});
    Breaks(
        arabic, 12.0f,
        {U8(u8"افتح ملف"), "Footman.mdx", U8(u8"من المجلد ثم"), U8(u8"اضغط حفظ 3"), U8(u8"مرات")});
    // Narrower than the name, which then has a line to itself.
    Breaks(arabic, 8.0f,
           {U8(u8"افتح ملف"), "Footman.mdx", U8(u8"من"), U8(u8"المجلد"), U8(u8"ثم اضغط"),
            U8(u8"حفظ 3"), U8(u8"مرات")});

    // A left-to-right phrase breaks inside, its words still in their order.
    const std::string hebrew = U8(u8"לחץ על Export to MDX כדי לשמור");
    Breaks(hebrew, 12.0f, {U8(u8"לחץ על"), "Export to", U8(u8"MDX כדי"), U8(u8"לשמור")});
    Breaks(hebrew, 30.0f, {hebrew});

    // Each paragraph alone.
    Breaks(U8(u8"שורה ראשונה\nשורה שנייה"), 40.0f, {U8(u8"שורה ראשונה"), U8(u8"שורה שנייה")});
    Breaks(U8(u8"שורה ראשונה\n\nשורה"), 6.0f, {U8(u8"שורה"), U8(u8"ראשונה"), "", U8(u8"שורה")});

    // With no right-to-left letter, a line is read as it is drawn.
    Breaks("Footman.mdx and Arthas.mdx", 12.0f, {"Footman.mdx", "and", "Arthas.mdx"});
}

TEST_CASE("A value that fits on one line is drawn as it was before it was broken") {
    Shaper& shaper = Viewer();
    const auto letters = [](std::string_view piece) {
        return static_cast<float>(CodePoints(piece));
    };
    for (const char* code : {"ar", "he"}) {
        std::ifstream in(std::filesystem::path(WDX_TEST_LANG_DIR) / (std::string(code) + ".ini"),
                         std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(in)), {});
        const std::vector<i18n::CatalogLine> catalog = i18n::ParseCatalog(text);
        REQUIRE(!catalog.empty());
        for (const i18n::CatalogLine& line : catalog) {
            const std::string drawn = shaper.Shape(line.value, true);
            const std::vector<ui::BrokenLine> lines =
                ui::BreakLines(shaper, drawn, FLT_MAX, letters);
            INFO(code << " " << line.key);
            REQUIRE(lines.size() == 1);
            CHECK(lines[0].text == drawn);
        }
    }
}

namespace {

/// One ImGui context with the shaped glyphs in its atlas, and a frame that
/// draws one window, 400 pixels wide, with no padding.
struct Frame {
    ImGuiContext* ctx = ImGui::CreateContext();

    Frame() {
        ImGui::SetCurrentContext(ctx);
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.DisplaySize = ImVec2(1280.0f, 800.0f);
        io.DeltaTime = 1.0f / 60.0f;
        FontExtras extras;
        extras.catalogDirs = {WDX_LANG_DIR, WDX_TEST_LANG_DIR};
        extras.addSources = [dirs = extras.catalogDirs](float unitScale) {
            shaping::AddAtlasSource(WDX_FONTS_DIR, {}, dirs, unitScale);
        };
        ApplyImGuiDpiScale(1.0f, WDX_FONTS_DIR, extras);
        unsigned char* pixels = nullptr;
        int w = 0;
        int h = 0;
        io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
    }
    ~Frame() {
        ImGui::DestroyContext(ctx);
    }

    /// Runs @p draw in the window; what it drew, as vertices.
    template <class Draw>
    std::vector<ImDrawVert> Run(Draw&& draw) {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(400.0f, 600.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
        ImGui::Begin("text", nullptr,
                     ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                         ImGuiWindowFlags_NoSavedSettings);
        draw();
        const ImVector<ImDrawVert>& buffer = ImGui::GetWindowDrawList()->VtxBuffer;
        std::vector<ImDrawVert> vertices(buffer.begin(), buffer.end());
        ImGui::End();
        ImGui::PopStyleVar();
        ImGui::Render();
        return vertices;
    }
};

bool Same(const std::vector<ImDrawVert>& a, const std::vector<ImDrawVert>& b) {
    if (a.size() != b.size())
        return false;
    for (std::size_t i = 0; i < a.size(); ++i)
        if (a[i].pos.x != b[i].pos.x || a[i].pos.y != b[i].pos.y || a[i].uv.x != b[i].uv.x ||
            a[i].uv.y != b[i].uv.y || a[i].col != b[i].col)
            return false;
    return true;
}

} // namespace

TEST_CASE("Wrapped text is as big as its measure, and English wraps as ImGui wraps") {
    Viewer();
    Frame frame;
    i18n::Localizer& localizer = i18n::Localizer::instance();
    localizer.setShaping({&shaping::ShapeValue, &shaping::UnshapeText, &shaping::FirstStrongRtl});

    // An Arabic paragraph, in an Arabic interface: three lines or more.
    localizer.load(WDX_LANG_DIR, WDX_TEST_LANG_DIR, "ar");
    REQUIRE(localizer.rtl());
    const std::string lead = i18n::tr("welcome.look.lead");
    REQUIRE(shaping::Viewer().HasRtlGlyph(lead));
    for (const float wrap : {0.0f, 180.0f, 260.0f}) {
        INFO("wrap at " << wrap);
        ImVec2 item;
        ImVec2 measured;
        float lineHeight = 0.0f;
        frame.Run([&] {
            const float width = wrap == 0.0f ? ImGui::GetContentRegionAvail().x : wrap;
            measured = ui::MeasureWrapped(lead, width);
            ui::WrappedText(lead, wrap);
            item = ImGui::GetItemRectSize();
            lineHeight = ImGui::GetFontSize();
        });
        CHECK(item.x == measured.x);
        CHECK(item.y == measured.y);
        CHECK(item.y >= lineHeight * 2.0f);
        CHECK(item.x <= (wrap == 0.0f ? 400.0f : wrap));
    }
    // Broken again each frame it is drawn: timed.
    double us = 0.0;
    frame.Run([&] {
        const auto start = std::chrono::steady_clock::now();
        for (int i = 0; i < 1000; ++i)
            ui::MeasureWrapped(lead, 180.0f);
        us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start)
                 .count() /
             1000.0;
    });
    std::printf("a %zu-byte Arabic paragraph broken in %.1f us\n", lead.size(), us);

    // English, and the same paragraph in English letters, draw what
    // PushTextWrapPos and TextUnformatted drew, to the vertex.
    localizer.load(WDX_LANG_DIR, WDX_TEST_LANG_DIR, "en");
    REQUIRE_FALSE(localizer.rtl());
    for (const std::string& text : {std::string(i18n::tr("welcome.look.lead")), lead}) {
        for (const float wrap : {0.0f, 180.0f}) {
            const std::vector<ImDrawVert> imgui = frame.Run([&] {
                ImGui::PushTextWrapPos(wrap);
                ImGui::TextUnformatted(text.c_str());
                ImGui::PopTextWrapPos();
            });
            const std::vector<ImDrawVert> ours = frame.Run([&] { ui::WrappedText(text, wrap); });
            CHECK(!imgui.empty());
            CHECK(Same(imgui, ours));
        }
    }
}
