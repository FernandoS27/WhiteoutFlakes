#include "ui/about_window.h"

#include "app/viewer_app.h"
#include "backend_names.h"
#include "export/lod_simplify.h"
#include "export/retopo_quantize.h"
#include "export/uv_charts.h"
#include "gfx/gfx.h"
#include "imgui_app_icon.h"
#include "imgui_window_chrome.h"
#include "localization.h"
#include "renderer/render_pipeline.h"
#include "renderer/render_service.h"
#include "ui/ui_context.h"
#include "wdx_version.h"

#include <imgui.h>

#include <cstdio>
#include <string>
#include <string_view>

namespace whiteout::flakes {

namespace {

constexpr const char* kName = "WhiteoutFlakes";
// LICENSE's own line: a notice is not translated.
constexpr const char* kCopyright = "Copyright (c) 2026, Fernando Sahmkow";
constexpr const char* kRepository = "https://github.com/FernandoS27/WhiteoutFlakes";
constexpr const char* kNotices = "https://github.com/FernandoS27/WhiteoutFlakes/blob/main/THIRD-PARTY.md";

struct Credit {
    const char* name;
    const char* license;
    /// Asked of the library that links it, where the macro is private to that
    /// library. Null when the row's own `#if` settles it.
    bool (*built)() = nullptr;
};

// THIRD-PARTY.md's summary table, less what the viewer never links (the web
// viewer's server, the tests). A dependency added there is added here.
const Credit kCredits[] = {
    {"Dear ImGui", "MIT"},
    {"GLFW", "zlib"},
    {"Native File Dialog Extended", "zlib"},
    {"cubeb", "ISC"},
    {"Speex resampler", "BSD-3-Clause"},
    {"dr_libs", "Unlicense / MIT-0"},
    {"stb_vorbis", "MIT / Unlicense"},
    {"zlib-ng", "zlib"},
#if WDX_HAS_VULKAN
    {"Vulkan Memory Allocator", "MIT"},
#endif
#if defined(WDX_HAVE_WEBP)
    {"libwebp", "BSD-3-Clause"},
#endif
    {"meshoptimizer", "MIT", &LodSimplifierAvailable},
    {"xatlas", "MIT", &ShapeChartsAvailable},
    {"libSatsuma", "MIT", &RetopoQuantizerAvailable},
    {"LEMON", "BSL-1.0", &RetopoQuantizerAvailable},
    {"libTimekeeper", "MIT", &RetopoQuantizerAvailable},
#if WDX_HAVE_MCP
    {"cpp-httplib", "MIT"},
#endif
#if WDX_HAVE_LUA
    {"Lua", "MIT"},
#endif
#if defined(TRACY_ENABLE)
    {"Tracy Profiler", "BSD-3-Clause"},
#endif
#if WDX_HAS_WEBGPU
    {"Dawn", "BSD-3-Clause"},
#endif
    {"Noto Sans SC / KR", "OFL-1.1"},
};

const char* T(const char* key) {
    return i18n::tr(key);
}

/// @p key's text with the key as its ImGui id.
std::string Id(const char* key) {
    return std::string(T(key)) + "###" + key;
}

/// __DATE__ ("Oct  8 2026") as 2026-10-08, which reads the same in every
/// language. The day this file was compiled: the build's day in a release.
std::string BuildDate() {
    constexpr std::string_view kMonths = "JanFebMarAprMayJunJulAugSepOctNovDec";
    constexpr std::string_view kDate = __DATE__;
    const int month = static_cast<int>(kMonths.find(kDate.substr(0, 3)) / 3) + 1;
    char iso[16];
    std::snprintf(iso, sizeof(iso), "%.4s-%02d-%c%c", kDate.data() + 7, month, kDate[4] == ' ' ? '0' : kDate[4],
                  kDate[5]);
    return iso;
}

/// The build on one line, in English whatever the catalog: it is read by
/// whoever takes the bug report.
std::string Report(const gfx::IGFXDevice* device, const std::string& built) {
    std::string line = std::string(kName) + " " + WDX_VERSION + " (built " + built + ")";
    if (device) {
        line += ", ";
        line += tools::BackendNameOf(device->GetApi()).label;
        line += ", ";
        line += device->GetDeviceName();
    }
    return line;
}

void Row(const char* label, const char* value) {
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    ImGui::TextDisabled("%s", label);
    ImGui::TableNextColumn();
    ImGui::TextUnformatted(value);
}

/// A link opened by the platform's shell. Its tooltip is the address, which
/// needs no translating; ImGui's own TextLinkOpenURL says "Open" in English.
void Link(const char* key, const char* url) {
    if (ImGui::TextLink(Id(key).c_str())) {
        const ImGuiPlatformIO& platform = ImGui::GetPlatformIO();
        if (platform.Platform_OpenInShellFn)
            platform.Platform_OpenInShellFn(ImGui::GetCurrentContext(), url);
    }
    ImGui::SetItemTooltip("%s", url);
}

} // namespace

void AboutWindow::Build() {
    if (!open_)
        return;
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
    const std::string title = std::string(T("about.title")) + "###about";
    if (!ui::BeginToolWindow(title.c_str(), &open_, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::End();
        return;
    }
    // Wrapped at a fixed width: the window sizes itself to what it holds.
    const f32 wrap = ImGui::GetFontSize() * 30.0f;

    // The icon out of the font atlas, as the ribbon's application tile wears it.
    ImVec2 uv0, uv1;
    if (ui::AppIconUV(&uv0, &uv1)) {
        const f32 side = ImGui::GetTextLineHeightWithSpacing() * 2.0f;
        ImGui::Image(ImGui::GetIO().Fonts->TexRef, ImVec2(side, side), uv0, uv1);
        ImGui::SameLine();
    }
    ImGui::BeginGroup();
    ImGui::TextUnformatted(kName);
    ImGui::PushTextWrapPos(wrap);
    ImGui::TextDisabled("%s", T("about.tagline"));
    ImGui::PopTextWrapPos();
    ImGui::EndGroup();

    ImGui::Separator();
    BuildVersion();

    ImGui::Separator();
    ImGui::TextUnformatted(kCopyright);
    ImGui::PushTextWrapPos(wrap);
    ImGui::TextUnformatted(T("about.license"));
    ImGui::PopTextWrapPos();
    Link("about.source", kRepository);

    BuildCredits(wrap - ImGui::GetCursorPosX());

    ImGui::Separator();
    ImGui::PushTextWrapPos(wrap);
    ImGui::TextDisabled("%s", T("about.disclaimer"));
    ImGui::PopTextWrapPos();
    ImGui::End();
}

void AboutWindow::BuildVersion() {
    const gfx::IGFXDevice* device = ctx_.app.Service().Pipeline().Gfx();
    const std::string built = BuildDate();
    if (ImGui::BeginTable("##build", 2, ImGuiTableFlags_SizingFixedFit)) {
        Row(T("about.version"), WDX_VERSION);
        Row(T("about.built"), built.c_str());
        if (device) {
            Row(T("settings.general.backend"), tools::BackendNameOf(device->GetApi()).label.data());
            Row(T("settings.general.device"), device->GetDeviceName());
        }
        ImGui::EndTable();
    }
    if (ImGui::SmallButton(Id("about.copy").c_str()))
        ImGui::SetClipboardText(Report(device, built).c_str());
}

void AboutWindow::BuildCredits(f32 width) {
    ImGui::SeparatorText(T("about.third_party"));
    // A fixed height and a scroll bar: the list is as long as the build is rich.
    const f32 height = ImGui::GetTextLineHeightWithSpacing() * 8.0f;
    if (ImGui::BeginChild("##credits", ImVec2(width, height), ImGuiChildFlags_Borders)) {
        if (ImGui::BeginTable("##components", 2, ImGuiTableFlags_SizingStretchProp)) {
            for (const Credit& credit : kCredits) {
                if (credit.built && !credit.built())
                    continue;
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(credit.name);
                ImGui::TableNextColumn();
                ImGui::TextDisabled("%s", credit.license);
            }
            ImGui::EndTable();
        }
    }
    ImGui::EndChild();
    Link("about.notices", kNotices);
}

} // namespace whiteout::flakes
