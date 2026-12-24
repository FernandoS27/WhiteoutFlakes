// ============================================================================
// What a person can type into a number field (tools/common/number_fields.h):
// `nan`, `inf` and a number too large never reach the value, a whole number
// reads `1e9` and `2.5`, and zero prints without a minus. Each kind of
// field is entered as a person enters it, by Ctrl+click or a click, typed in
// and left with Enter, over a real ImGui context with no device behind it.
//
// And no host's UI goes around those fields: a scan of tools/ finds every
// direct call.
// ============================================================================

#include "color_pack.h"
#include "number_fields.h"

#include <catch2/catch_test_macros.hpp>
#include <imgui.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <limits>
#include <string>
#include <string_view>

using namespace whiteout::flakes;
namespace fs = std::filesystem;

namespace {

struct Screen {
    bool changed = false; ///< Any frame's answer.
    std::string shown;    ///< What the field drew last, off the window's text.

    Screen() {
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.DisplaySize = ImVec2(800.0f, 600.0f);
        io.DeltaTime = 1.0f / 60.0f;
        io.ConfigInputTrickleEventQueue = false;
        unsigned char* pixels = nullptr;
        int w = 0;
        int h = 0;
        io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
    }
    ~Screen() {
        ImGui::DestroyContext();
    }

    void Frame(const std::function<bool()>& field) {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(400.0f, 200.0f));
        ImGui::Begin("w", nullptr, ImGuiWindowFlags_NoDecoration);
        ImGui::SetNextItemWidth(200.0f);
        changed = field() || changed;
        ImGui::End();
        ImGui::Render();
    }

    /// @p text typed into the field's first number and entered.
    bool Type(const std::function<bool()>& field, const char* text) {
        ImGuiIO& io = ImGui::GetIO();
        changed = false;
        Frame(field);
        io.AddMousePosEvent(20.0f, 18.0f);
        Frame(field);
        io.AddKeyEvent(ImGuiMod_Ctrl, true);
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
        Frame(field);
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
        io.AddKeyEvent(ImGuiMod_Ctrl, false);
        Frame(field);
        // What is there is selected on entry in a drag or a slider, and by
        // Ctrl+A in an input.
        io.AddKeyEvent(ImGuiMod_Ctrl, true);
        io.AddKeyEvent(ImGuiKey_A, true);
        Frame(field);
        io.AddKeyEvent(ImGuiKey_A, false);
        io.AddKeyEvent(ImGuiMod_Ctrl, false);
        Frame(field);
        REQUIRE(ImGui::GetIO().WantTextInput);
        for (const char* c = text; *c; ++c) {
            io.AddInputCharacter(static_cast<unsigned char>(*c));
            Frame(field);
        }
        io.AddKeyEvent(ImGuiKey_Enter, true);
        Frame(field);
        io.AddKeyEvent(ImGuiKey_Enter, false);
        Frame(field);
        io.AddMousePosEvent(700.0f, 500.0f);
        Frame(field);
        return changed;
    }
};

std::string ReadText(const fs::path& path) {
    std::ifstream f(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}

} // namespace

TEST_CASE("A field of decimal numbers keeps its value against what is no number") {
    std::array<f32, 4> v{};
    const struct {
        const char* name;
        std::function<bool()> field;
    } kinds[] = {
        {"DragFloat", [&] { return ui::DragFloat("##f", v.data(), 0.1f); }},
        {"DragFloat clamped",
         [&] {
             return ui::DragFloat("##f", v.data(), 0.1f, 0.0f, 8.0f, "%.2f",
                                  ImGuiSliderFlags_AlwaysClamp);
         }},
        {"DragFloat2", [&] { return ui::DragFloat2("##f", v.data(), 0.1f); }},
        {"DragFloat3", [&] { return ui::DragFloat3("##f", v.data(), 0.1f); }},
        {"DragScalarN",
         [&] { return ui::DragScalarN("##f", ImGuiDataType_Float, v.data(), 4, 0.1f); }},
        {"SliderFloat", [&] { return ui::SliderFloat("##f", v.data(), 0.0f, 8.0f); }},
        {"InputFloat", [&] { return ui::InputFloat("##f", v.data()); }},
        {"InputFloat3", [&] { return ui::InputFloat3("##f", v.data()); }},
        {"ColorEdit4",
         [&] {
             return ui::ColorEdit4("##f", v.data(),
                                   ImGuiColorEditFlags_Float | ImGuiColorEditFlags_NoOptions);
         }},
    };
    for (const auto& kind : kinds) {
        const bool holds = std::string_view(kind.name) == "DragFloat clamped"; // To 0..8.
        const struct {
            const char* text;
            f32 value;
        } typed[] = {{"nan", 0.5f}, {"inf", 0.5f},  {"-inf", 0.5f},
                     {"x", 0.5f},   {"-NAN", 0.5f}, {"1e40", holds ? 8.0f : 1e4f},
                     {"", 0.5f}};
        for (const auto& [text, value] : typed) {
            Screen screen;
            v = {0.5f, 0.25f, 0.125f, 1.0f};
            INFO(kind.name << " '" << text << "'");
            CHECK(screen.Type(kind.field, text) == (value != 0.5f));
            CHECK(v == std::array<f32, 4>{value, 0.25f, 0.125f, 1.0f});
        }
        Screen screen;
        v = {0.5f, 0.25f, 0.125f, 1.0f};
        INFO(kind.name);
        CHECK(screen.Type(kind.field, "0.75"));
        CHECK(v == std::array<f32, 4>{0.75f, 0.25f, 0.125f, 1.0f});
    }
    // An angle is held in radians.
    f32 radians = 0.5f;
    const auto angle = [&] { return ui::SliderAngle("##f", &radians, 0.0f, 90.0f); };
    {
        Screen screen;
        CHECK_FALSE(screen.Type(angle, "nan"));
        CHECK(radians == 0.5f);
    }
    Screen screen;
    CHECK(screen.Type(angle, "90"));
    CHECK(std::abs(radians - 1.5707964f) < 1e-5f);
}

TEST_CASE("A field that answers on Enter alone says nothing of what is no number") {
    f32 v = 2.0f;
    i32 n = 2;
    const auto decimal = [&] {
        f32 typed = v;
        if (!ui::InputFloat("##f", &typed, 0.0f, 0.0f, "%.3f",
                            ImGuiInputTextFlags_EnterReturnsTrue))
            return false;
        v = typed;
        return true;
    };
    const auto whole = [&] {
        i32 typed = n;
        if (!ui::InputInt("##f", &typed, 0, 0, ImGuiInputTextFlags_EnterReturnsTrue))
            return false;
        n = typed;
        return true;
    };
    for (const char* text : {"nan", "inf"}) {
        Screen screen;
        screen.Type(decimal, text);
        screen.Type(whole, text);
        CHECK(v == 2.0f);
        CHECK(n == 2);
    }
    Screen screen;
    CHECK(screen.Type(decimal, "3.5"));
    CHECK(v == 3.5f);
    CHECK(screen.Type(whole, "1e3"));
    CHECK(n == 1000);
}

TEST_CASE("A whole number is read as a person writes one") {
    i32 v[3] = {};
    const struct {
        const char* name;
        bool holds; ///< To 0..5000 whatever is typed.
        std::function<bool()> field;
    } kinds[] = {
        {"DragInt", false, [&] { return ui::DragInt("##i", v); }},
        {"DragInt clamped", true,
         [&] {
             return ui::DragInt("##i", v, 1.0f, 0, 5000, "%d ms", ImGuiSliderFlags_AlwaysClamp);
         }},
        {"SliderInt", false, [&] { return ui::SliderInt("##i", v, 0, 5000); }},
        {"SliderInt clamped", true,
         [&] { return ui::SliderInt("##i", v, 0, 5000, "%d", ImGuiSliderFlags_AlwaysClamp); }},
        {"SliderInt3", false, [&] { return ui::SliderInt3("##i", v, 0, 5000); }},
        {"InputInt", false, [&] { return ui::InputInt("##i", v, 0, 0); }},
        {"InputInt with steps", false, [&] { return ui::InputInt("##i", v); }},
    };
    const struct {
        const char* text;
        i32 value;
    } typed[] = {{"1e3", 1000},       {"2.5", 3},  {"-4", -4},
                 {"1e9", 1000000000}, {"12", 12},  {"99999999999", std::numeric_limits<i32>::max()},
                 {"nan", 7},          {"-inf", 7}, {"", 7}};
    for (const auto& kind : kinds) {
        for (const auto& [text, value] : typed) {
            Screen screen;
            v[0] = 7;
            v[1] = v[2] = 5;
            INFO(kind.name << " '" << text << "'");
            const i32 want = kind.holds ? std::clamp(value, 0, 5000) : value;
            CHECK(screen.Type(kind.field, text) == (want != 7));
            CHECK(v[0] == want);
            CHECK(v[1] == 5);
        }
    }
    // The other widths hold what fits in them.
    u8 small = 3;
    {
        Screen screen;
        CHECK(screen.Type([&] { return ui::DragScalar("##i", ImGuiDataType_U8, &small); }, "300"));
        CHECK(small == 255);
    }
    u32 id = 3;
    {
        Screen screen;
        CHECK(screen.Type([&] { return ui::InputScalar("##i", ImGuiDataType_U32, &id); },
                          "4294967295"));
        CHECK(id == 4294967295u);
    }
    // A flag word stays in hex.
    Screen screen;
    CHECK(screen.Type(
        [&] {
            return ui::InputScalar("##i", ImGuiDataType_U32, &id, nullptr, nullptr, "%08X",
                                   ImGuiInputTextFlags_CharsHexadecimal);
        },
        "1F"));
    CHECK(id == 0x1Fu);
}

TEST_CASE("Text is read as the fields read it") {
    i32 n = 7;
    CHECK(ui::ReadNumber("1e3", ImGuiDataType_S32, &n, "%d"));
    CHECK(n == 1000);
    CHECK(ui::ReadNumber("1000", ImGuiDataType_S32, &n, "%d"));
    CHECK_FALSE(ui::ReadNumber("nan", ImGuiDataType_S32, &n, "%d"));
    CHECK_FALSE(ui::ReadNumber("", ImGuiDataType_S32, &n, "%d"));
    CHECK(n == 1000);
    u32 flags = 0x1F;
    CHECK(ui::ReadNumber("1F", ImGuiDataType_U32, &flags, "%08X"));
    CHECK_FALSE(ui::ReadNumber("zz", ImGuiDataType_U32, &flags, "%08X"));
    CHECK(flags == 0x1Fu);
    f32 f = 2.0f;
    CHECK_FALSE(ui::ReadNumber("1e40", ImGuiDataType_Float, &f));
    CHECK(f == 2.0f);
}

TEST_CASE("A drag that ends at zero prints no minus and leaves the value alone") {
    // What the field is handed is what shows: a tiny negative stays in the
    // caller's hands, and entering the text unchanged writes nothing.
    f32 v = -0.0001f;
    Screen screen;
    CHECK_FALSE(screen.Type([&] { return ui::DragFloat("##f", &v); }, "0.000"));
    CHECK(v == -0.0001f);
}

TEST_CASE("A colour channel typed out of range is held") {
    const f32 typed[3] = {-7.0f / 255.0f, 2.0f, 0.5f};
    const tools::Rgb8 held = tools::FromUnitRgbTruncated(typed);
    CHECK(held.r == 0);
    CHECK(held.g == 255);
    CHECK(held.b == 127);
}

TEST_CASE("No host's UI takes a number around the checked fields") {
    std::size_t files = 0;
    std::string found;
    for (const auto& entry : fs::recursive_directory_iterator(WDX_TOOLS_DIR)) {
        const std::string ext = entry.path().extension().string();
        if (!entry.is_regular_file() ||
            (ext != ".cpp" && ext != ".h" && ext != ".mm" && ext != ".inl"))
            continue;
        const std::string where = fs::relative(entry.path(), WDX_TOOLS_DIR).generic_string();
        if (where == "common/number_fields.cpp")
            continue;
        ++files;
        const std::string text = ReadText(entry.path());
        for (const std::string_view family :
             {"ImGui::DragFloat", "ImGui::DragInt", "ImGui::DragScalar", "ImGui::SliderFloat",
              "ImGui::SliderInt", "ImGui::SliderAngle", "ImGui::SliderScalar", "ImGui::VSlider",
              "ImGui::InputFloat", "ImGui::InputInt", "ImGui::InputDouble", "ImGui::InputScalar",
              "ImGui::ColorEdit", "ImGui::ColorPicker"}) {
            for (std::size_t at = text.find(family); at != std::string::npos;
                 at = text.find(family, at + 1)) {
                const std::size_t open = text.find_first_not_of(
                    "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789",
                    at + family.size());
                if (open == std::string::npos || text[open] != '(')
                    continue;
                const auto line =
                    1 +
                    std::count(text.begin(), text.begin() + static_cast<std::ptrdiff_t>(at), '\n');
                found +=
                    where + ":" + std::to_string(line) + ": " + text.substr(at, open - at) + "\n";
            }
        }
    }
    REQUIRE(files > 100);
    INFO("use the ones of tools/common/number_fields.h:\n" << found);
    CHECK(found.empty());
}
